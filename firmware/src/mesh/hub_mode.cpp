#include "hub_mode.h"

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>

#include "build_info.h"
#include "config.h"
#include "espnow_callbacks.h"
#include "link_impairment.h"
#include "../motor/servo_packet_kind.h"
#include "node_registry.h"
#include "radio_channel.h"
#include "../transport/serial_framing.h"
#include "cereb_log.h"

namespace {

HubMode g_mode = HUB_MODE_BRIDGE;
uint8_t g_channel_setting = 0;  // CerebSettings::channel, see radio_channel.h

// --- bridge mode: today's original Hub behavior (moved here verbatim from the pre-V2
// hub_firmware/src/main.cpp), extended with MSG_HUB_RAW_RELAY handling for wireless-mode
// nodes (docs/architecture.md §6.5). ---
// Packets dropped because they came from another group (PacketHeader.group), bridge and
// monitor alike, for the status line.
volatile uint32_t g_other_group_rx = 0;

// Time spent handing frames to USB serial in bridge mode, for the status line: the longest
// write+flush, and how many took over 10 ms, since the last status line. A USB write blocks for
// up to the core's TX timeout (100 ms) when the PC isn't taking data, and nothing reaches any
// node meanwhile.
uint32_t g_usb_write_max_us = 0;
uint32_t g_usb_write_slow = 0;

// kFrameMsgPcHubInfoQuery's reply (serial_framing.h), the same in both modes.
void sendHubInfo() {
  uint8_t reply[9 + 24];
  reply[0] = static_cast<uint8_t>(g_mode);
  reply[1] = g_cereb_group;
  reply[2] = CEREB_PROTOCOL_VERSION;
  WiFi.macAddress(reply + 3);
  size_t fw_len = strnlen(CEREB_FIRMWARE_VERSION, 24);
  memcpy(reply + 9, CEREB_FIRMWARE_VERSION, fw_len);
  writeFrame(Serial, kFrameMsgPcHubInfoReply, kNodeIndexNone, reply,
             static_cast<uint16_t>(9 + fw_len));
  Serial.flush();
}

namespace bridge {

// Contention fix (section 4.2.3): broadcasting every 1s *forever*, even once every expected
// node is already registered, was pure waste. Discovery only needs to happen once per node at
// boot; once at least one is registered, slow down substantially.
constexpr uint32_t kAnnounceIntervalMsEmpty = 1000;
// 1 s even with nodes registered: a node looking for the Hub listens on each channel in turn
// (radio_channel.h) and has to hear an announce within its dwell there.
constexpr uint32_t kAnnounceIntervalMsSettled = 1000;
constexpr uint8_t  kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// 6s, 3x the node's 2 s Hub heartbeat -- see node_registry pruneStale()'s own header
// comment for the full history (a prior 3000ms value misfired on a pure lock-ordering bug, not
// a tuning problem; left at 6000 afterward as a reasonable contention margin regardless).
constexpr uint32_t kNodeStaleTimeoutMs = 6000;

NodeRegistry   g_registry;
FrameDecoder   g_decoder;
QueueHandle_t  g_rx_queue = nullptr;
uint32_t       g_last_announce_ms = 0;
uint32_t       g_rx_queue_full = 0;  // node packets lost because loop() hadn't taken the last 32

struct HubRxEvent {
  uint8_t  msg_type;
  uint8_t  node_index;
  uint16_t payload_len;
  uint8_t  payload[kMaxFramePayload];
};

// Simulated congestion on relay traffic (link_impairment.h): PC -> node frames on the way out,
// node -> PC relay replies on the way in. Registration, heartbeats and announces are left alone
// so nodes stay registered during a test.
ImpairmentConfig g_impair;
ImpairedLink     g_impair_out;
ImpairedLink     g_impair_in;
ImpairedLink     g_impair_pub;  // node publishes: broadcast, so no retries (see loop())
size_t           g_written = 0;  // bytes written to USB this loop pass (see loop()'s padding)

void onDataSent(const uint8_t *mac, esp_now_send_status_t);

void sendOutNow(const uint8_t *mac, const uint8_t *data, uint16_t len, uint8_t) {
  // A send the radio refuses (e.g. its queue full) gets no send callback: free its node (or the
  // broadcast slot) now, as the callback would have.
  if (esp_now_send(mac, data, len) != ESP_OK) onDataSent(mac, ESP_NOW_SEND_FAIL);
}

void writePubNow(const uint8_t *, const uint8_t *data, uint16_t len, uint8_t node_index) {
  writeFrame(Serial, MSG_HUB_READ_PUBLISH, node_index, data, len);
  g_written += kFrameHeaderLen + len + kFrameChecksumLen;
}

void writeInNow(const uint8_t *, const uint8_t *data, uint16_t len, uint8_t node_index) {
  writeFrame(Serial, MSG_HUB_RAW_RELAY, node_index, data, len);
  g_written += kFrameHeaderLen + len + kFrameChecksumLen;
}

// Sends a packet the PC built on to a node, stamped with this Hub's group: the PC side doesn't
// know the group, the Hub's setting is the one that counts.
void sendFromPc(const uint8_t *mac, const uint8_t *payload, uint16_t payload_len) {
  uint8_t pkt[250];
  if (payload_len > sizeof(pkt)) return;
  memcpy(pkt, payload, payload_len);
  reinterpret_cast<PacketHeader *>(pkt)->group = g_cereb_group;
  if (g_impair.enabled) g_impair_out.push(g_impair, mac, pkt, payload_len, 0);
  else esp_now_send(mac, pkt, payload_len);
}

// --- per-node send scheduling (docs/history/latency-improvement.md, items 1 and 2) ---
// One relay frame on the air per node at a time: the next waits until ESP-NOW's send callback
// says the previous one is done (acknowledged, or given up after the MAC's retries). On a
// congested channel that keeps the queue here, where it can be managed, instead of in the
// radio's TX queue, where a frame stuck in retries delays everything behind it. A newer goal
// write replaces a waiting one of the same kind (servo_packet_kind.h): the old goal is stale.
struct NodeTx {
  struct Item {
    uint16_t len;
    bool     replaceable;
    bool     bcast;  // send as MSG_HUB_GOAL_BROADCAST (the PC allowed it)
    uint32_t key;
    uint8_t  data[250];
  };
  static constexpr uint8_t kLen = 6;
  uint8_t       mac[6];
  volatile bool in_flight = false;
  uint32_t      sent_ms = 0;
  Item          q[kLen];
  uint8_t       head = 0, count = 0;
  // Broadcast goals: per-node sequence, and the last one sent, repeated if the stream pauses.
  uint16_t      goal_seq = 0;
  uint8_t       last_goal[250];
  uint16_t      last_goal_len = 0;
  uint32_t      last_goal_ms = 0;
  uint8_t       repeats_left = 0;
};
NodeTx   g_tx[kMaxRegisteredNodes];
uint32_t g_tx_replaced = 0, g_tx_dropped = 0, g_tx_stuck = 0;
// One broadcast goal on the air at a time (any node): its send callback carries the broadcast
// address, not a node's, so they can't be told apart -- and keeping one keeps the radio's TX
// queue from filling with goals that would be stale by the time they go out.
volatile bool g_bcast_in_flight = false;
uint32_t      g_bcast_sent_ms = 0;
uint32_t      g_goal_broadcasts = 0, g_goal_repeats = 0, g_bcast_stuck = 0;
const uint8_t kBroadcastAddr[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
// A goal not followed by a newer one within this long is sent again, up to kGoalRepeats times,
// so a lost final goal still arrives (the node drops a repeat it already has).
constexpr uint32_t kGoalRepeatMs = 50;
constexpr uint8_t  kGoalRepeats = 2;
uint8_t  g_tx_max_depth = 0;

// ESP-NOW send callback (WiFi task): frees the node whose frame just finished.
void onDataSent(const uint8_t *mac, esp_now_send_status_t) {
  if (memcmp(mac, kBroadcastAddr, 6) == 0) {
    g_bcast_in_flight = false;
    return;
  }
  for (NodeTx &t : g_tx) {
    if (t.in_flight && memcmp(t.mac, mac, 6) == 0) t.in_flight = false;
  }
}

void queueForNode(uint8_t node_index, const uint8_t *mac, const uint8_t *pkt, uint16_t len,
                  bool is_raw_relay = true, bool bcast = false) {
  if (node_index >= kMaxRegisteredNodes || len > sizeof(NodeTx::Item::data)) return;
  NodeTx &t = g_tx[node_index];
  memcpy(t.mac, mac, 6);
  NodeTx::Item item;
  item.len = len;
  memcpy(item.data, pkt, len);
  // The servo packet inside the HubRawRelayPacket: after the header, ok and data_len bytes.
  const size_t off = sizeof(PacketHeader) + 2;
  item.replaceable =
      is_raw_relay && len > off && replaceableWriteKey(pkt + off, pkt[off - 1], &item.key);
  item.bcast = bcast && item.replaceable;
  if (item.replaceable) {
    for (uint8_t i = 0; i < t.count; i++) {
      NodeTx::Item &q = t.q[(t.head + i) % NodeTx::kLen];
      if (q.replaceable && q.key == item.key) {
        q = item;
        g_tx_replaced++;
        return;
      }
    }
  }
  if (t.count == NodeTx::kLen) {  // full: drop the oldest goal write, else the oldest frame
    uint8_t victim = 0;
    for (uint8_t i = 0; i < t.count; i++) {
      if (t.q[(t.head + i) % NodeTx::kLen].replaceable) {
        victim = i;
        break;
      }
    }
    for (uint8_t i = victim; i + 1 < t.count; i++) {
      t.q[(t.head + i) % NodeTx::kLen] = t.q[(t.head + i + 1) % NodeTx::kLen];
    }
    t.count--;
    g_tx_dropped++;
  }
  // Anything that isn't a replaceable goal write (a read above all) goes ahead of waiting goal
  // writes, keeping its order among the others: it shouldn't wait behind a goal that a newer
  // one will replace anyway, and reading positions doesn't depend on a goal not yet sent.
  uint8_t pos = t.count;
  if (!item.replaceable) {
    while (pos > 0 && t.q[(t.head + pos - 1) % NodeTx::kLen].replaceable) {
      t.q[(t.head + pos) % NodeTx::kLen] = t.q[(t.head + pos - 1) % NodeTx::kLen];
      pos--;
    }
  }
  t.q[(t.head + pos) % NodeTx::kLen] = item;
  t.count++;
  if (t.count > g_tx_max_depth) g_tx_max_depth = t.count;
}

// Puts one goal broadcast on the air (or through the simulated congestion, as a broadcast: no
// retries -- a frame that would have needed one is lost instead).
bool sendGoalBroadcast(const uint8_t *pkt, uint16_t len) {
  g_bcast_in_flight = true;
  g_bcast_sent_ms = millis();
  bool sent;
  if (g_impair.enabled) {
    ImpairmentConfig b = g_impair;
    b.loss_permille = static_cast<uint16_t>(b.loss_permille + b.retry_pct * 10);
    b.max_retries = 0;
    sent = g_impair_out.push(b, kBroadcastAddr, pkt, len, 0);
  } else {
    sent = esp_now_send(kBroadcastAddr, pkt, len) == ESP_OK;
  }
  if (!sent) g_bcast_in_flight = false;
  return sent;
}

// A queued raw-relay goal write -> the broadcast packet for node `t` (next sequence number).
uint16_t buildGoalBroadcast(NodeTx &t, const NodeTx::Item &item, uint8_t *out) {
  HubGoalBroadcastPacket b = {};
  memcpy(&b.header, item.data, sizeof(PacketHeader));
  b.header.msg_type = MSG_HUB_GOAL_BROADCAST;
  memcpy(b.target, t.mac, 6);
  b.seq = ++t.goal_seq;
  const size_t off = sizeof(PacketHeader) + 2;
  uint8_t n = item.data[off - 1];
  if (n > sizeof(b.data)) n = sizeof(b.data);
  b.data_len = n;
  memcpy(b.data, item.data + off, n);
  uint16_t len = static_cast<uint16_t>(sizeof(PacketHeader) + 9 + n);
  memcpy(out, &b, len);
  return len;
}

// loop(): starts the next frame for every node that has nothing on the air.
void pumpNodeTx() {
  constexpr uint32_t kStuckMs = 150;  // a send callback should never take this long; don't wedge
  uint32_t now = millis();
  for (NodeTx &t : g_tx) {
    if (t.in_flight && now - t.sent_ms > kStuckMs) {
      t.in_flight = false;
      g_tx_stuck++;
    }
    // A broadcast is 1-3 ms on air, but about 1 in 100 never gets its send callback (seen on
    // a quiet channel too; cause not found), so don't hold the next goal for long.
    constexpr uint32_t kBcastStuckMs = 20;
    if (g_bcast_in_flight && now - g_bcast_sent_ms > kBcastStuckMs) {
      g_bcast_in_flight = false;
      g_bcast_stuck++;
    }
    // The stream paused after a goal: send that goal again (same sequence number).
    if (t.count == 0 && t.repeats_left && !g_bcast_in_flight && now - t.last_goal_ms >= kGoalRepeatMs) {
      t.repeats_left--;
      t.last_goal_ms = now;
      sendGoalBroadcast(t.last_goal, t.last_goal_len);
      g_goal_repeats++;
      continue;
    }
    if (t.in_flight || t.count == 0) continue;
    if (t.q[t.head].bcast) {
      if (g_bcast_in_flight) continue;  // one broadcast goal on the air at a time
      NodeTx::Item &item = t.q[t.head];
      t.last_goal_len = buildGoalBroadcast(t, item, t.last_goal);
      t.head = (t.head + 1) % NodeTx::kLen;
      t.count--;
      t.last_goal_ms = now;
      t.repeats_left = kGoalRepeats;
      sendGoalBroadcast(t.last_goal, t.last_goal_len);
      g_goal_broadcasts++;
      continue;
    }
    NodeTx::Item &item = t.q[t.head];
    t.head = (t.head + 1) % NodeTx::kLen;
    t.count--;
    t.in_flight = true;
    t.sent_ms = now;
    bool sent = g_impair.enabled ? g_impair_out.push(g_impair, t.mac, item.data, item.len, 0)
                                 : esp_now_send(t.mac, item.data, item.len) == ESP_OK;
    if (!sent) t.in_flight = false;  // lost before the air (simulated loss, or a send error)
  }
}

void sendImpairReply() {
  uint8_t r[kImpairPayloadLen] = {};
  r[0] = g_impair.enabled;
  memcpy(r + 1, &g_impair.service_us, 2);
  memcpy(r + 3, &g_impair.jitter_us, 2);
  r[5] = g_impair.retry_pct;
  r[6] = g_impair.max_retries;
  memcpy(r + 7, &g_impair.retry_us, 2);
  memcpy(r + 9, &g_impair.loss_permille, 2);
  writeFrame(Serial, kFrameMsgPcImpairReply, kNodeIndexNone, r, sizeof(r));
  Serial.flush();
}

void handleImpairSet(const uint8_t *p, uint16_t len) {
  if (len == kImpairPayloadLen) {
    bool was = g_impair.enabled;
    ImpairmentConfig c;
    c.enabled = p[0] != 0;
    memcpy(&c.service_us, p + 1, 2);
    memcpy(&c.jitter_us, p + 3, 2);
    c.retry_pct = p[5] > 100 ? 100 : p[5];
    c.max_retries = p[6] > 10 ? 10 : p[6];
    memcpy(&c.retry_us, p + 7, 2);
    memcpy(&c.loss_permille, p + 9, 2);
    g_impair = c;
    if (was && !c.enabled) {  // turning it off: deliver what's still queued, now
      g_impair_out.clear();
      g_impair_in.clear();
      g_impair_pub.clear();
    }
    Log.printf("[hub] impairment %s: service %u us +0..%u, retry %u%% x%u from %u us, "
                  "loss %u/1000\n", c.enabled ? "ON" : "off", c.service_us, c.jitter_us,
                  c.retry_pct, c.max_retries, c.retry_us, c.loss_permille);
  }
  sendImpairReply();
}

void addPeerIfNeeded(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;  // the radio's current channel, which radio_channel.h moves
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
  radioSetPeerRate(peer.peer_addr);
}

// Runs in the ESP-NOW task's context, not loop()'s -- must stay fast and non-blocking.
void onDataRecv(const uint8_t *mac_addr, const uint8_t *data, int data_len) {
  if (data_len < static_cast<int>(sizeof(PacketHeader))) return;
  PacketHeader header;
  memcpy(&header, data, sizeof(header));
  if (header.protocol_version != CEREB_PROTOCOL_VERSION) return;
  if (header.group != g_cereb_group) {  // a node of another group: never registered or served
    g_other_group_rx++;
    return;
  }

  if (header.msg_type == MSG_HUB_REGISTER) {
    if (data_len < static_cast<int>(sizeof(HubRegisterPacket))) return;
    HubRegisterPacket pkt;
    memcpy(&pkt, data, sizeof(pkt));

    uint8_t node_index = g_registry.registerNode(mac_addr, pkt.device_type, pkt.joint_count,
                                                 pkt.role);
    if (node_index == kNodeNotFound) return;  // registry full
    addPeerIfNeeded(mac_addr);

    HubRegisterAckPacket ack = {};
    ack.header.msg_type = MSG_HUB_REGISTER_ACK;
    ack.header.protocol_version = CEREB_PROTOCOL_VERSION;
    ack.header.group = g_cereb_group;
    ack.header.timestamp_us = micros();
    ack.node_index = node_index;
    esp_now_send(mac_addr, reinterpret_cast<const uint8_t *>(&ack), sizeof(ack));

    HubRxEvent event = {};
    event.msg_type = MSG_HUB_REGISTER_ACK;
    event.node_index = node_index;
    memcpy(event.payload, mac_addr, 6);
    event.payload[6] = pkt.device_type;
    event.payload[7] = pkt.joint_count;
    event.payload_len = 8;
    xQueueSend(g_rx_queue, &event, 0);
    return;
  }

  if (header.msg_type == MSG_HUB_RAW_RELAY) {
    // V2 wireless mode (section 6.5): a node's response to a relayed request. Forwarded to
    // the PC verbatim -- the Hub doesn't interpret the payload, just routes it.
    if (data_len < static_cast<int>(sizeof(PacketHeader)) + 2) return;
    uint8_t node_index = g_registry.indexForMac(mac_addr);
    if (node_index == kNodeNotFound) return;
    g_registry.touch(mac_addr);

    HubRxEvent event = {};
    event.msg_type = MSG_HUB_RAW_RELAY;
    event.node_index = node_index;
    event.payload_len = static_cast<uint16_t>(data_len);
    memcpy(event.payload, data, data_len);
    xQueueSend(g_rx_queue, &event, 0);
    return;
  }

  // A node's broadcast read reply, or wireless CAN (docs/wireless-can.md): frames from its bus
  // and replies to the PC's control requests. Forwarded to the PC as they are.
  if (header.msg_type == MSG_HUB_READ_PUBLISH || header.msg_type == MSG_HUB_CAN_FRAMES ||
      header.msg_type == MSG_HUB_CAN_CONTROL) {
    uint8_t node_index = g_registry.indexForMac(mac_addr);
    if (node_index == kNodeNotFound) return;
    g_registry.touch(mac_addr);
    HubRxEvent event = {};
    event.msg_type = header.msg_type;
    event.node_index = node_index;
    event.payload_len = static_cast<uint16_t>(data_len);
    memcpy(event.payload, data, data_len);
    if (xQueueSend(g_rx_queue, &event, 0) != pdTRUE) g_rx_queue_full++;
    return;
  }

  if (header.msg_type == MSG_HUB_HEARTBEAT) {
    // Registry-aware on purpose: replying unconditionally here was a real split-brain bug
    // (see node_registry.cpp's pruneStale() comment) -- a pruned node kept getting replies
    // regardless, which kept its own liveness timeout satisfied forever. Checking the
    // registry closes the loop both ways and makes heartbeat traffic itself count as a
    // liveness signal too.
    if (g_registry.indexForMac(mac_addr) == kNodeNotFound) return;
    g_registry.touch(mac_addr);
    if (data_len < static_cast<int>(sizeof(HeartbeatPacket))) return;
    HeartbeatPacket ping;
    memcpy(&ping, data, sizeof(ping));
    uint32_t t2 = micros();
    HeartbeatPacket reply = {};
    reply.header.msg_type = MSG_HUB_HEARTBEAT;
    reply.header.protocol_version = CEREB_PROTOCOL_VERSION;
    reply.header.group = g_cereb_group;
    reply.header.timestamp_us = micros();  // T3
    reply.peer_receive_timestamp_us = t2;  // T2
    reply.echo_timestamp_us = ping.header.timestamp_us;  // T1, echoed back
    esp_now_send(mac_addr, reinterpret_cast<const uint8_t *>(&reply), sizeof(reply));
    return;
  }

  // Anything else is node-to-node traffic that was never addressed to the Hub in the first
  // place -- this callback only fires for packets actually sent to our own MAC.
}

void broadcastAnnounce() {
  addPeerIfNeeded(kBroadcastMac);
  HubAnnouncePacket pkt = {};
  pkt.header.msg_type = MSG_HUB_ANNOUNCE;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.channel = radioChannel();
  esp_now_send(kBroadcastMac, reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void handleFrameFromPC(uint8_t msg_type, uint8_t node_index, const uint8_t *payload,
                        uint16_t payload_len) {
  if (msg_type == kFrameMsgPcImpairSet) {
    handleImpairSet(payload, payload_len);
    return;
  }
  if (msg_type == kFrameMsgPcPing) {
    if (payload_len != 8) return;
    uint8_t pong[16];
    memcpy(pong, payload, 8);
    uint32_t t2 = micros();
    uint32_t t3 = micros();
    memcpy(pong + 8, &t2, 4);
    memcpy(pong + 12, &t3, 4);
    writeFrame(Serial, kFrameMsgPcPong, kNodeIndexNone, pong, sizeof(pong));
    Serial.flush();
    return;
  }
  if (msg_type == kFrameMsgPcHubInfoQuery) {
    sendHubInfo();
    return;
  }
  if (msg_type == kFrameMsgPcNodeListQuery) {
    // Per node: index, MAC (6), device_type, joint_count, role -- 10 bytes.
    uint8_t reply[1 + kMaxRegisteredNodes * 10];
    uint8_t count = 0;
    uint8_t *cursor = reply + 1;
    for (uint8_t i = 0; i < kMaxRegisteredNodes; i++) {
      RegisteredNode entry;
      if (!g_registry.getEntry(i, &entry)) continue;
      *cursor++ = i;
      memcpy(cursor, entry.mac, 6);
      cursor += 6;
      *cursor++ = entry.device_type;
      *cursor++ = entry.joint_count;
      *cursor++ = entry.role;
      count++;
    }
    reply[0] = count;
    writeFrame(Serial, kFrameMsgPcNodeListReply, kNodeIndexNone, reply,
              static_cast<uint16_t>(1 + count * 10));
    Serial.flush();
    return;
  }
  if (msg_type == MSG_HUB_READ_SUBSCRIBE || msg_type == MSG_HUB_CAN_FRAMES ||
      msg_type == MSG_HUB_CAN_CONTROL) {
    // Wireless CAN's frames and control requests go the same way as a subscription: unicast with
    // MAC retries, one frame on the air per node at a time, never replaced by a newer one.
    uint8_t mac[6];
    if (payload_len < sizeof(PacketHeader) + 4 || payload_len > 250 ||
        !g_registry.macForIndex(node_index, mac)) {
      return;
    }
    uint8_t pkt[250];
    memcpy(pkt, payload, payload_len);
    reinterpret_cast<PacketHeader *>(pkt)->group = g_cereb_group;
    queueForNode(node_index, mac, pkt, payload_len, /*is_raw_relay=*/false);
    pumpNodeTx();
    return;
  }
  if (msg_type == MSG_HUB_RAW_RELAY) {
    // V2 wireless mode (section 6.5): forwarded verbatim -- the
    // Hub doesn't parse or validate the relay payload itself, the target node does (and
    // reports RELAY_ERR_TOO_LARGE back through this same path if it doesn't fit).
    if (payload_len < sizeof(PacketHeader) + 2) {
      Log.printf("[hub] bad HubRawRelayPacket length: %u\n", payload_len);
      return;
    }
    uint8_t mac[6];
    if (!g_registry.macForIndex(node_index, mac)) {
      // No such node (it went quiet and was forgotten, or this Hub rebooted and the PC's node
      // list is stale): say so at once, echoing the request's seq, instead of letting the PC
      // wait out its timeouts and retries for a reply that can't come. Not for a no-ack write,
      // whose sender doesn't wait.
      Log.printf("[hub] raw_relay for unknown node_index=%u\n", node_index);
      if (!(payload[sizeof(PacketHeader)] & RELAY_REQ_NO_ACK)) {
        uint8_t reply[sizeof(PacketHeader) + 2];
        memcpy(reply, payload, sizeof(PacketHeader));  // timestamp_us holds the PC's seq
        reply[sizeof(PacketHeader)] = RELAY_ERR_UNREACHABLE;
        reply[sizeof(PacketHeader) + 1] = 0;
        writeFrame(Serial, MSG_HUB_RAW_RELAY, node_index, reply, sizeof(reply));
        Serial.flush();
      }
      return;
    }
    uint8_t pkt[250];
    if (payload_len > sizeof(pkt)) return;
    memcpy(pkt, payload, payload_len);
    reinterpret_cast<PacketHeader *>(pkt)->group = g_cereb_group;
    uint8_t flags = pkt[sizeof(PacketHeader)];
    bool bcast = (flags & RELAY_REQ_NO_ACK) && (flags & RELAY_REQ_BROADCAST_OK);
    queueForNode(node_index, mac, pkt, payload_len, /*is_raw_relay=*/true, bcast);
    pumpNodeTx();  // send now if the node is idle -- don't wait for the next loop() pass
    return;
  }
  Log.printf("[hub] unexpected frame from PC: msg_type=0x%02X\n", msg_type);
}

void setup() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.setSleep(false);
  radioSetChannel(ownerChannel(g_channel_setting));  // the Hub owns its network's channel

  // 32: a wireless CAN node sends ~200-400 batches/s (docs/wireless-can.md).
  g_rx_queue = xQueueCreate(32, sizeof(HubRxEvent));

  if (esp_now_init() != ESP_OK) {
    Log.println("[hub] esp_now_init failed");
    return;
  }
  espNowRegisterCallbacks(onDataRecv, onDataSent);
  radioSetEspNowRate("hub");

  Log.print("[hub] own MAC: ");
  Log.println(WiFi.macAddress());
  Log.println("[hub] bridge mode: broadcasting announce, waiting for nodes to register...");
}

void loop() {
  uint32_t now = millis();
  g_registry.pruneStale(kNodeStaleTimeoutMs);
  uint32_t announce_interval =
      g_registry.count() > 0 ? kAnnounceIntervalMsSettled : kAnnounceIntervalMsEmpty;
  if (now - g_last_announce_ms >= announce_interval) {
    g_last_announce_ms = now;
    broadcastAnnounce();
  }

  g_impair_out.release(sendOutNow);
  pumpNodeTx();

  HubRxEvent event;
  g_written = 0;
  uint32_t write_start_us = micros();
  while (xQueueReceive(g_rx_queue, &event, 0) == pdTRUE) {
    if (g_impair.enabled && event.msg_type == MSG_HUB_READ_PUBLISH) {
      // A broadcast gets no MAC retries: a frame that would have needed one is lost instead.
      static const uint8_t kNoMac[6] = {};
      ImpairmentConfig bcast = g_impair;
      bcast.loss_permille = static_cast<uint16_t>(bcast.loss_permille + bcast.retry_pct * 10);
      bcast.max_retries = 0;
      g_impair_pub.push(bcast, kNoMac, event.payload, event.payload_len, event.node_index);
      continue;
    }
    if (g_impair.enabled && event.msg_type == MSG_HUB_RAW_RELAY) {
      static const uint8_t kNoMac[6] = {};
      g_impair_in.push(g_impair, kNoMac, event.payload, event.payload_len, event.node_index);
      continue;
    }
    writeFrame(Serial, event.msg_type, event.node_index, event.payload, event.payload_len);
    g_written += kFrameHeaderLen + event.payload_len + kFrameChecksumLen;
  }
  g_impair_in.release(writeInNow);
  g_impair_pub.release(writePubNow);
  size_t written = g_written;
  if (written > 0) {
    // A burst that ends on an exact 64-byte USB full-speed packet boundary has no short packet
    // to terminate the transfer, so the host's CDC driver holds it until more data arrives.
    // That delivered e.g. every 6-servo x 2-byte sync_read response (8 + 56 = 64 bytes) one
    // request late. A single padding byte ends the transfer; the PC's FrameDecoder skips
    // non-magic bytes between frames.
    if (written % 64 == 0) Serial.write('\n');
    Serial.flush();
    uint32_t took_us = micros() - write_start_us;
    if (took_us > g_usb_write_max_us) g_usb_write_max_us = took_us;
    if (took_us > 10000) g_usb_write_slow++;
  }

  while (Serial.available()) {
    if (g_decoder.update(static_cast<uint8_t>(Serial.read()))) {
      handleFrameFromPC(g_decoder.msgType(), g_decoder.nodeIndex(), g_decoder.payload(),
                        g_decoder.payloadLen());
    }
  }
  g_decoder.tick();  // recovers from a stuck mid-frame parse -- see FrameDecoder's own comment
}

bool active() { return g_registry.count() > 0; }

}  // namespace bridge

// --- monitor mode: passive, promiscuous-mode observation of node-to-node ESP-NOW traffic
// (docs/architecture.md §6.5). Node-to-node PairedPosePacket/PairedFeedbackPacket traffic is
// unicast between the two nodes, never addressed to this device -- ESP-NOW's own receive
// callback only fires for packets addressed to us (or broadcast), so a third device can't see
// someone else's unicast traffic through it. Promiscuous mode taps the raw 802.11 frames
// instead and manually extracts the ESP-NOW payload from inside them.
//
// HIGHEST-UNCERTAINTY PART OF THIS WHOLE FEATURE, FLAGGED EXPLICITLY: the exact byte layout
// parsed below (802.11 management/action frame header, Espressif's vendor-specific element
// wrapping the actual ESP-NOW payload) is reconstructed from general knowledge of how ESP-NOW
// is implemented on top of 802.11 vendor action frames, NOT verified against a real packet
// capture or real hardware -- there is no way to bench-test this without two nodes actively
// exchanging paired-mode traffic plus a reference capture (e.g. Wireshark) to confirm the offsets
// byte-for-byte. Bounds-checked throughout so a wrong offset fails safe (nothing detected,
// never a crash or garbage output) rather than silently misbehaving. This is the first thing
// to verify once real hardware is available to generate real traffic to observe.
namespace monitor {

// Espressif's registered OUI, used both in the 802.11 vendor-specific action frame's fixed
// fields and again inside the vendor-specific information element that wraps the actual
// ESP-NOW payload.
constexpr uint8_t kEspressifOui[3] = {0x18, 0xFE, 0x34};
constexpr uint8_t k80211HeaderLen = 24;  // frame control, duration, addr1/2/3, seq ctrl
constexpr uint8_t kVendorActionFixedLen = 1 + 3 + 4;  // category(1) + OUI(3) + random(4)
constexpr uint8_t kVendorIeFixedLen = 1 + 1 + 3 + 1 + 1;  // tag(1)+len(1)+OUI(3)+type(1)+ver(1)
constexpr uint8_t kVendorSpecificCategory = 0x7F;
constexpr uint8_t kVendorIeTag = 0xDD;

// Both set from the WiFi task (promiscuousRxCb()), read from loop().
volatile uint32_t last_traffic_ms = 0;
volatile uint32_t g_rx_count = 0;  // the group's packets captured, for the channel probe below
FrameDecoder g_decoder;  // PC->Hub only -- see loop()'s PC ping/pong handling below

void reportToPc(const uint8_t *mac, const uint8_t *payload, size_t payload_len) {
  if (payload_len < sizeof(PacketHeader)) return;
  PacketHeader header;
  memcpy(&header, payload, sizeof(header));
  if (header.protocol_version != CEREB_PROTOCOL_VERSION) return;
  if (header.group != g_cereb_group) {  // another group's paired-mode pair
    g_other_group_rx++;
    return;
  }
  // Only the traffic sniffing was actually asked for -- node-to-node paired-mode/pairing messages,
  // not our own Hub-relationship ones (which, in monitor mode, don't exist anyway since this
  // mode never sends anything and never registers a node).
  last_traffic_ms = millis();
  g_rx_count++;
  writeFrame(Serial, header.msg_type, kNodeIndexNone, payload,
            static_cast<uint16_t>(payload_len > kMaxFramePayload ? kMaxFramePayload : payload_len));
  (void)mac;  // not yet surfaced to the PC -- payload's own sender info (e.g. BeaconPacket.mac)
             // covers the common cases; revisit if raw-MAC visibility proves useful later
}

void IRAM_ATTR promiscuousRxCb(void *buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT) return;
  auto *pkt = static_cast<wifi_promiscuous_pkt_t *>(buf);
  const uint8_t *frame = pkt->payload;
  const int len = pkt->rx_ctrl.sig_len;

  if (len < k80211HeaderLen + kVendorActionFixedLen + kVendorIeFixedLen) return;

  const uint8_t *body = frame + k80211HeaderLen;
  const int body_len = len - k80211HeaderLen;

  if (body[0] != kVendorSpecificCategory) return;  // not a vendor-specific action frame
  if (memcmp(&body[1], kEspressifOui, 3) != 0) return;  // not Espressif's OUI

  const uint8_t *ie = body + kVendorActionFixedLen;
  const int ie_remaining = body_len - kVendorActionFixedLen;
  if (ie_remaining < kVendorIeFixedLen) return;
  if (ie[0] != kVendorIeTag) return;
  if (memcmp(&ie[2], kEspressifOui, 3) != 0) return;

  const uint8_t ie_len = ie[1];  // covers OUI(3)+type(1)+ver(1)+payload, not tag/len themselves
  if (ie_len < 5) return;
  const size_t espnow_payload_len = static_cast<size_t>(ie_len) - 5;
  if (ie_remaining < 2 + ie_len) return;  // declared length must actually fit in what we got

  const uint8_t *espnow_payload = ie + kVendorIeFixedLen;
  const uint8_t *sender_mac = frame + 10;  // 802.11 addr2 (transmitter), offset 10-15

  reportToPc(sender_mac, espnow_payload, espnow_payload_len);
}

ChannelHopper g_hopper;

// Auto: the first channel the pair is heard on needn't be theirs -- a node close to the Hub is
// heard several channels away (on the bench: follower on 6 heard on 2, ~60% of its feedback, and
// none of the leader's poses), and poses and feedback don't say which channel they're on
// (unlike pairing packets and Hub announces, radio_channel.h). So before settling, listen
// kProbeMs on every channel and stay on the one with the most packets once two probes in a row
// agree (~9 s): a probe that spans the pair finishing pairing sees only pairing packets on the
// channels it tried first and the stream, leaking from a nearby node, on a later one.
constexpr uint32_t kProbeMs = 400;
// Fewer than this on the best channel (e.g. only the pair's pairing packets, 2/s): probe again.
constexpr uint32_t kProbeMinPackets = 4;
bool     g_settled = false;
bool     g_probing = false;
uint8_t  g_last_best = 0;  // the previous probe's busiest channel, 0 = none yet
// Channel numbers to try on either band: 1-11 on 2.4 GHz, 36-48 on 5 GHz (radioChannelValid()).
constexpr uint8_t kHighestChannel = 48;
uint8_t  g_probe_channel[kMaxRadioChannel];  // 2.4 GHz has the most channels
uint32_t g_probe_count[kMaxRadioChannel];
uint8_t  g_probe_n = 0, g_probe_i = 0;
uint32_t g_probe_start_ms = 0, g_probe_base = 0;

void probeChannel(uint8_t i) {
  g_probe_i = i;
  radioSetChannel(g_probe_channel[i]);
  g_probe_base = g_rx_count;
  g_probe_start_ms = millis();
}

void startProbe() {
  uint8_t heard = radioChannel();
  g_probe_n = 0;
  g_probe_channel[g_probe_n++] = heard;  // first, so a tie keeps it
  for (uint8_t ch = 1; ch <= kHighestChannel; ch++) {
    if (ch != heard && radioChannelValid(radioBand(), ch)) g_probe_channel[g_probe_n++] = ch;
  }
  g_probing = true;
  probeChannel(0);
}

void updateProbe() {
  if (millis() - g_probe_start_ms < kProbeMs) return;
  g_probe_count[g_probe_i] = g_rx_count - g_probe_base;
  if (g_probe_i + 1 < g_probe_n) {
    probeChannel(g_probe_i + 1);
    return;
  }
  uint8_t best = 0;
  for (uint8_t i = 1; i < g_probe_n; i++) {
    if (g_probe_count[i] > g_probe_count[best]) best = i;
  }
  g_probing = false;
  if (g_probe_count[best] < kProbeMinPackets) {  // too little to tell yet
    g_last_best = 0;
    return;
  }
  bool agreed = g_probe_channel[best] == g_last_best;
  g_last_best = agreed ? 0 : g_probe_channel[best];
  Log.printf("[radio] pair heard on channel %u; packets in %lu ms:", g_probe_channel[0],
                static_cast<unsigned long>(kProbeMs));
  for (uint8_t ch = 1; ch <= kHighestChannel; ch++) {
    for (uint8_t i = 0; i < g_probe_n; i++) {
      if (g_probe_channel[i] == ch) Log.printf(" ch%u %lu", ch, static_cast<unsigned long>(g_probe_count[i]));
    }
  }
  if (!agreed) {
    Log.printf(" -- busiest %u, checking again\n", g_probe_channel[best]);
    // Back to the busiest channel for the next round, counting it as heard just now: left on
    // the last channel probed, a pair at the edge of the band (only channels 1-2 hear it) was
    // silent for more than the 3 s grace, which wiped g_last_best before every round.
    radioSetChannel(g_probe_channel[best]);
    last_traffic_ms = millis();
    return;
  }
  Log.printf(" -- staying on %u\n", g_probe_channel[best]);
  radioSetChannel(g_probe_channel[best]);
  last_traffic_ms = millis();
  g_settled = true;
}

void setup() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  // A set channel is listened to as is; Auto hops until it hears its group's paired-mode
  // traffic (the pair's Leader owns that channel).
  if (radioChannelValid(radioBand(), g_channel_setting)) {
    radioSetChannel(g_channel_setting);
  } else {
    radioSetChannel(0);  // the band's first channel
    g_hopper.begin(700, "paired-mode pair");
  }

  wifi_promiscuous_filter_t filter = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
  esp_wifi_set_promiscuous_filter(&filter);
  esp_wifi_set_promiscuous_rx_cb(&promiscuousRxCb);
  esp_wifi_set_promiscuous(true);

  Log.println("[hub] monitor mode: passive, promiscuous capture -- never transmits");
}

void loop() {
  // Auto stays while its group's traffic is coming in (3 s grace for a pause), otherwise hops;
  // on first hearing it, it compares the neighbouring channels first.
  if (g_channel_setting == 0) {
    // The timestamp before millis(): read the other way round, a packet captured in between makes
    // it newer than "now", and the unsigned difference looks like a 49-day silence.
    uint32_t last = last_traffic_ms;
    bool hearing = last && millis() - last < 3000;
    if (g_probing) {
      updateProbe();
    } else if (hearing && !g_settled) {
      startProbe();
    } else {
      if (!hearing) {
        g_settled = false;
        g_last_best = 0;
      }
      g_hopper.update(hearing);
    }
  }

  // Capture itself happens in promiscuousRxCb() (ESP-IDF's WiFi task context, not loop()'s) --
  // reportToPc() calls Serial directly from there. Fine for this project's existing
  // concurrency posture (native USB-CDC Serial writes are already used from non-loop()
  // contexts elsewhere, e.g. bridge mode's ESP-NOW receive callback queuing), but unlike
  // bridge mode's own callback this isn't funneled through a queue first -- acceptable for a
  // passive, best-effort monitoring feature where an occasional dropped/interleaved write
  // matters far less than it would for command/control traffic.
  //
  // PC<->Hub ping/pong (section 4.2.3) and the Hub info query still answered here, purely at the USB-serial layer --
  // this never touches ESP-NOW/the radio, so it doesn't compromise "never transmits" above,
  // and it's the only way to confirm the serial link itself is alive in monitor mode (there's
  // otherwise no reply of any kind if no node traffic happens to be in the air yet).
  while (Serial.available()) {
    if (!g_decoder.update(static_cast<uint8_t>(Serial.read()))) continue;
    if (g_decoder.msgType() == kFrameMsgPcHubInfoQuery) {
      sendHubInfo();
      continue;
    }
    if (g_decoder.msgType() != kFrameMsgPcPing || g_decoder.payloadLen() != 8) continue;
    uint8_t pong[16];
    memcpy(pong, g_decoder.payload(), 8);
    uint32_t t2 = micros();
    uint32_t t3 = micros();
    memcpy(pong + 8, &t2, 4);
    memcpy(pong + 12, &t3, 4);
    writeFrame(Serial, kFrameMsgPcPong, kNodeIndexNone, pong, sizeof(pong));
    Serial.flush();
  }
  g_decoder.tick();  // recovers from a stuck mid-frame parse -- see FrameDecoder's own comment
}

bool active() {
  uint32_t last = last_traffic_ms;  // before millis(), see loop()
  return millis() - last < 1000;
}

}  // namespace monitor

}  // namespace

void hubModeSetup(HubMode mode, uint8_t channel_setting) {
  g_mode = mode;
  g_channel_setting = channel_setting;
  switch (g_mode) {
    case HUB_MODE_BRIDGE:
      bridge::setup();
      break;
    case HUB_MODE_MONITOR:
      monitor::setup();
      break;
  }
}

void hubModeLoop() {
  switch (g_mode) {
    case HUB_MODE_BRIDGE:
      bridge::loop();
      break;
    case HUB_MODE_MONITOR:
      monitor::loop();
      break;
  }
}

bool hubModeActive() {
  switch (g_mode) {
    case HUB_MODE_BRIDGE:
      return bridge::active();
    case HUB_MODE_MONITOR:
      return monitor::active();
    default:
      return false;
  }
}

uint32_t hubModeOtherGroupPackets() { return g_other_group_rx; }

void hubModeTakeUsbWriteStats(uint32_t *max_us, uint32_t *slow) {
  *max_us = g_usb_write_max_us;
  *slow = g_usb_write_slow;
  g_usb_write_max_us = 0;
  g_usb_write_slow = 0;
}

bool hubModeImpairmentSummary(char *buf, size_t len) {
  if (!bridge::g_impair.enabled) return false;
  ImpairedLink::Stats o = bridge::g_impair_out.takeStats(), i = bridge::g_impair_in.takeStats();
  snprintf(buf, len,
           "impairment ON -- to nodes: %lu frames, queue max %u, delay max %lu ms, lost %lu, "
           "overflow %lu; from nodes: %lu frames, queue max %u, delay max %lu ms, lost %lu, "
           "overflow %lu",
           static_cast<unsigned long>(o.frames), o.max_depth,
           static_cast<unsigned long>(o.max_delay_us / 1000), static_cast<unsigned long>(o.lost),
           static_cast<unsigned long>(o.overflow), static_cast<unsigned long>(i.frames),
           i.max_depth, static_cast<unsigned long>(i.max_delay_us / 1000),
           static_cast<unsigned long>(i.lost), static_cast<unsigned long>(i.overflow));
  return true;
}

void hubModeTxSummary(char *buf, size_t len) {
  snprintf(buf, len, "relay tx queue max %u, goal writes replaced %lu, dropped %lu, stuck %lu, "
           "goal broadcasts %lu (+%lu repeats, %lu stuck), node packets lost (rx queue full) %lu",
           bridge::g_tx_max_depth, static_cast<unsigned long>(bridge::g_tx_replaced),
           static_cast<unsigned long>(bridge::g_tx_dropped),
           static_cast<unsigned long>(bridge::g_tx_stuck),
           static_cast<unsigned long>(bridge::g_goal_broadcasts),
           static_cast<unsigned long>(bridge::g_goal_repeats),
           static_cast<unsigned long>(bridge::g_bcast_stuck),
           static_cast<unsigned long>(bridge::g_rx_queue_full));
  bridge::g_tx_max_depth = 0;
}
