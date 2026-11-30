#include "hub_client.h"
#include "../motor/servo_packet_kind.h"

#include <WiFi.h>
#include <esp_now.h>
#include <string.h>

#include "paired_mesh.h"
#include "radio_channel.h"
#include "cereb_log.h"

namespace {
constexpr uint32_t kRegisterRetryIntervalMs = 500;  // matches paired_mesh.cpp's bind-resend cadence
// 2s, not 1s -- further contention reduction (section 4.2.3): this is a diagnostic/sync value,
// not latency-critical, so there's no real cost to halving its rate.
constexpr uint32_t kHubHeartbeatIntervalMs = 2000;
// 8s, 4x the heartbeat interval -- generous on purpose, same contention concern as
// kHubHeartbeatIntervalMs above (a missed reply or two under
// load shouldn't flap registered_ back to false).
constexpr uint32_t kHubTimeoutMs = 8000;
}  // namespace

void HubClient::begin(PairedMesh *mesh, uint8_t joint_count, DeviceType device_type, Role role) {
  mesh_ = mesh;
  joint_count_ = joint_count > CEREB_MAX_JOINTS ? CEREB_MAX_JOINTS : joint_count;
  device_type_ = device_type;
  role_ = role;
}

void HubClient::update() {
  if (registered_) checkHubTimeout();  // may flip registered_ back to false below
  if (!registered_) return;
  processPendingRawRelay();
  runReadSubscriptions();
  if (millis() - last_hub_heartbeat_ms_ >= kHubHeartbeatIntervalMs) {
    last_hub_heartbeat_ms_ = millis();
    sendHubHeartbeatPing();
  }
}

// ESP-NOW receive callback context: copy only, under the lock.
void HubClient::queueRawRelay(const uint8_t *data, size_t len) {
  HubRawRelayPacket pkt = {};
  memcpy(&pkt, data, len < sizeof(pkt) ? len : sizeof(pkt));
  if (pkt.data_len > kMaxRawRelayPayload) pkt.data_len = kMaxRawRelayPayload;
  uint32_t key = 0;
  bool replaceable = replaceableWriteKey(pkt.data, pkt.data_len, &key);

  portENTER_CRITICAL(&pending_relay_mux_);
  bool done = false;
  if (replaceable) {  // a waiting write of the same kind is stale: overwrite it in place
    for (size_t i = 0; i < relay_count_ && !done; i++) {
      HubRawRelayPacket &q = relay_queue_[(relay_head_ + i) % kRelayQueueLen];
      uint32_t qkey;
      if (replaceableWriteKey(q.data, q.data_len, &qkey) && qkey == key) {
        q = pkt;
        relay_replaced_++;
        done = true;
      }
    }
  }
  if (!done && relay_count_ == kRelayQueueLen) {  // full: drop the oldest goal write, else oldest
    size_t victim = 0;
    for (size_t i = 0; i < relay_count_; i++) {
      HubRawRelayPacket &q = relay_queue_[(relay_head_ + i) % kRelayQueueLen];
      uint32_t qkey;
      if (replaceableWriteKey(q.data, q.data_len, &qkey)) {
        victim = i;
        break;
      }
    }
    for (size_t i = victim; i + 1 < relay_count_; i++) {
      relay_queue_[(relay_head_ + i) % kRelayQueueLen] =
          relay_queue_[(relay_head_ + i + 1) % kRelayQueueLen];
    }
    relay_count_--;
    relay_dropped_++;
  }
  if (!done) {
    relay_queue_[(relay_head_ + relay_count_) % kRelayQueueLen] = pkt;
    relay_count_++;
  }
  portEXIT_CRITICAL(&pending_relay_mux_);
}

// Receive callback context. A goal broadcast for this node, newer than the last applied one,
// joins the relay queue as a no-acknowledgement write (where a newer goal also replaces a
// waiting one). Older, repeated or late frames are dropped: the servos already have a newer goal.
void HubClient::acceptGoalBroadcast(const uint8_t *data, size_t len) {
  constexpr size_t kFixed = sizeof(PacketHeader) + 9;
  if (len < kFixed) return;
  HubGoalBroadcastPacket pkt = {};
  memcpy(&pkt, data, len < sizeof(pkt) ? len : sizeof(pkt));
  uint8_t own[6];
  WiFi.macAddress(own);
  if (memcmp(pkt.target, own, 6) != 0) return;  // another node's goal
  if (pkt.data_len == 0 || pkt.data_len + kFixed > len) return;
  if (have_goal_seq_ && static_cast<int16_t>(pkt.seq - last_goal_seq_) <= 0) {
    goals_stale_++;
    return;
  }
  have_goal_seq_ = true;
  last_goal_seq_ = pkt.seq;
  goals_applied_++;
  HubRawRelayPacket relay = {};
  relay.header = pkt.header;
  relay.header.msg_type = MSG_HUB_RAW_RELAY;
  relay.ok = RELAY_REQ_NO_ACK;
  relay.data_len = pkt.data_len;
  memcpy(relay.data, pkt.data, pkt.data_len);
  queueRawRelay(reinterpret_cast<const uint8_t *>(&relay), sizeof(PacketHeader) + 2 + pkt.data_len);
}

// Receive callback context: copy only, under the lock.
void HubClient::storeReadSubscription(const uint8_t *data, size_t len) {
  constexpr size_t kFixed = sizeof(PacketHeader) + 4;  // sub_id, period_ms, data_len
  if (len < kFixed) return;
  HubReadSubscribePacket pkt = {};
  memcpy(&pkt, data, len < sizeof(pkt) ? len : sizeof(pkt));
  if (pkt.sub_id >= kMaxReadSubscriptions) return;
  if (pkt.data_len > sizeof(ReadSubscription::request) || pkt.data_len + kFixed > len) return;
  portENTER_CRITICAL(&pending_relay_mux_);
  ReadSubscription &s = subs_[pkt.sub_id];
  bool was = s.active;
  s.active = pkt.period_ms > 0 && pkt.data_len > 0;
  s.period_ms = pkt.period_ms;
  s.renewed_ms = millis();
  s.len = pkt.data_len;
  memcpy(s.request, pkt.data, pkt.data_len);
  if (!was) s.last_run_ms = 0;
  portEXIT_CRITICAL(&pending_relay_mux_);
}

uint8_t HubClient::readSubscriptions() const {
  uint8_t n = 0;
  for (const ReadSubscription &s : subs_) n += s.active;
  return n;
}

// loop() context: run every subscription that is due and broadcast its reply. Broadcast: no MAC
// acknowledgement and no retries, so a lost reply costs one period, not a queue of retries --
// the next one replaces it. A subscription the PC stops renewing lapses.
void HubClient::runReadSubscriptions() {
  if (!raw_relay_handler_) return;
  static const uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  for (uint8_t id = 0; id < kMaxReadSubscriptions; id++) {
    ReadSubscription s;
    portENTER_CRITICAL(&pending_relay_mux_);
    ReadSubscription &live = subs_[id];
    uint32_t now = millis();
    if (live.active && now - live.renewed_ms > kReadSubscriptionLifetimeMs) live.active = false;
    bool due = live.active && (live.last_run_ms == 0 || now - live.last_run_ms >= live.period_ms);
    if (due) {
      live.last_run_ms = now;
      live.seq = (live.seq + 1) & 0x3F;
      s = live;
    }
    portEXIT_CRITICAL(&pending_relay_mux_);
    if (!due) continue;

    HubReadPublishPacket pkt = {};
    pkt.header.msg_type = MSG_HUB_READ_PUBLISH;
    pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
    pkt.header.group = g_cereb_group;
    pkt.header.timestamp_us = micros();
    pkt.sub_seq = static_cast<uint8_t>(id << 6 | s.seq);
    size_t n = raw_relay_handler_->transact(s.request, s.len, pkt.data, sizeof(pkt.data));
    if (n == 0) continue;  // no reply on the bus this time: publish nothing
    pkt.data_len = static_cast<uint8_t>(n);
    if (!esp_now_is_peer_exist(kBroadcast)) {
      esp_now_peer_info_t peer = {};
      memcpy(peer.peer_addr, kBroadcast, 6);
      peer.channel = 0;
      peer.ifidx = WIFI_IF_STA;
      esp_now_add_peer(&peer);
      radioSetPeerRate(peer.peer_addr);
    }
    esp_now_send(kBroadcast, reinterpret_cast<const uint8_t *>(&pkt), sizeof(PacketHeader) + 2 + n);
    reads_published_++;
  }
}

void HubClient::processPendingRawRelay() {
  HubRawRelayPacket request;
  portENTER_CRITICAL(&pending_relay_mux_);
  bool have = relay_count_ > 0;
  if (have) {
    request = relay_queue_[relay_head_];
    relay_head_ = (relay_head_ + 1) % kRelayQueueLen;
    relay_count_--;
  }
  portEXIT_CRITICAL(&pending_relay_mux_);
  if (!have || !raw_relay_handler_) return;

  HubRawRelayPacket response = {};
  response.header.msg_type = MSG_HUB_RAW_RELAY;
  response.header.protocol_version = CEREB_PROTOCOL_VERSION;
  response.header.group = g_cereb_group;
  if (request.data_len > kMaxRawRelayPayload) {
    response.ok = RELAY_ERR_TOO_LARGE;
    response.data_len = 0;
  } else {
    size_t reply_len = raw_relay_handler_->transact(request.data, request.data_len,
                                                     response.data, sizeof(response.data));
    response.ok = RELAY_OK;
    response.data_len = static_cast<uint8_t>(reply_len);
    if ((request.ok & RELAY_REQ_NO_ACK) && !expectsReply(request.data, request.data_len)) return;
  }
  // Echo the request's timestamp_us instead of stamping our own: the PC uses that field as a
  // request sequence number (hub_serial.encode_raw_relay_request()). Without it, a retried
  // request's late response could be mistaken for the reply to the PC's *next* request.
  response.header.timestamp_us = request.header.timestamp_us;
  // Send only the header + ok + data_len + actual reply bytes -- not the full fixed-size
  // struct -- so a typical small motor-bus reply doesn't pay the cost of transiting the Hub's
  // USB-Serial-JTAG link at the full 250-byte ceiling's size every time (docs/history/measurements.md
  // §4.2.3: that padding, not ESP-NOW itself, was the dominant raw-relay round-trip cost).
  size_t send_len = sizeof(PacketHeader) + 2 + response.data_len;
  esp_now_send(hub_mac_, reinterpret_cast<const uint8_t *>(&response), send_len);
}

bool HubClient::sendToHub(const uint8_t *data, size_t len) {
  if (!registered_) return false;
  return esp_now_send(hub_mac_, data, len) == ESP_OK;
}

void HubClient::unregisterDueToHubLoss(const char *reason) {
  Log.printf("[hub_client] %s -- unregistering, will re-register\n", reason);
  esp_now_del_peer(hub_mac_);
  registered_ = false;
  node_index_ = 0;
  last_register_sent_ms_ = 0;  // allow an immediate re-register on the next ANNOUNCE heard
  memset(hub_mac_, 0, sizeof(hub_mac_));
}

void HubClient::markHubReplyNow() {
  portENTER_CRITICAL(&last_hub_reply_mux_);
  last_hub_reply_ms_ = millis();
  portEXIT_CRITICAL(&last_hub_reply_mux_);
}

uint32_t HubClient::lastHubReplyMs() {
  portENTER_CRITICAL(&last_hub_reply_mux_);
  uint32_t v = last_hub_reply_ms_;
  portEXIT_CRITICAL(&last_hub_reply_mux_);
  return v;
}

void HubClient::checkHubTimeout() {
  // Same read-stored-value-first ordering as PairedMesh::checkPeerTimeout(), for the same
  // reason -- see that function's comment.
  uint32_t last_reply = lastHubReplyMs();
  uint32_t now = millis();
  if (now - last_reply < kHubTimeoutMs) return;
  unregisterDueToHubLoss("Hub liveness timeout");
}

void HubClient::addHubPeerIfNeeded(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;  // the radio's current channel, which radio_channel.h moves
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
  radioSetPeerRate(peer.peer_addr);
}

void HubClient::sendRegister(const uint8_t *hub_mac) {
  addHubPeerIfNeeded(hub_mac);
  HubRegisterPacket pkt = {};
  pkt.header.msg_type = MSG_HUB_REGISTER;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.device_type = device_type_;
  pkt.joint_count = joint_count_;
  strlcpy(pkt.device_name, "cereb", sizeof(pkt.device_name));
  pkt.role = role_;
  esp_now_send(hub_mac, reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void HubClient::sendHubHeartbeatPing() {
  HeartbeatPacket pkt = {};
  pkt.header.msg_type = MSG_HUB_HEARTBEAT;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.peer_receive_timestamp_us = 0;
  pkt.echo_timestamp_us = 0;
  last_hub_heartbeat_sent_ts_us_ = pkt.header.timestamp_us;
  esp_now_send(hub_mac_, reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void HubClient::applyHubHeartbeatOffset(uint32_t t1_echoed, uint32_t t2_hub_recv,
                                         uint32_t t3_hub_send) {
  // Identical math to PairedMesh::applyHeartbeatOffset() (section 4.2), just between this
  // node's clock and the Hub's instead of two nodes' clocks. T4 is when the reply arrived in
  // the receive callback (packets are handled later, from PairedMesh's queue in loop()).
  uint32_t t4 = mesh_->currentRxUs();
  int32_t a = static_cast<int32_t>(t2_hub_recv - t1_echoed);
  int32_t b = static_cast<int32_t>(t3_hub_send - t4);
  hub_clock_offset_us_ = (a + b) / 2;

  int32_t total = static_cast<int32_t>(t4 - t1_echoed);
  int32_t hub_turnaround = static_cast<int32_t>(t3_hub_send - t2_hub_recv);
  hub_round_trip_us_ = total - hub_turnaround;
}

void HubClient::handlePacket(const uint8_t *mac_addr, uint8_t msg_type, const uint8_t *data,
                              int data_len) {
  switch (msg_type) {
    case MSG_HUB_ANNOUNCE: {
      if (registered_) break;  // already have a Hub; ignore further announces
      // Heard from the next channel over: register on the Hub's own channel (radio_channel.h).
      if (data_len >= static_cast<int>(sizeof(HubAnnouncePacket)) &&
          radioFollowOwner(data[offsetof(HubAnnouncePacket, channel)], "Hub")) {
        break;
      }
      if (millis() - last_register_sent_ms_ < kRegisterRetryIntervalMs) break;
      last_register_sent_ms_ = millis();
      sendRegister(mac_addr);
      break;
    }
    case MSG_HUB_REGISTER_ACK: {
      if (registered_) break;
      if (data_len < static_cast<int>(sizeof(HubRegisterAckPacket))) break;
      HubRegisterAckPacket pkt;
      memcpy(&pkt, data, sizeof(pkt));
      memcpy(hub_mac_, mac_addr, 6);
      node_index_ = pkt.node_index;
      registered_ = true;
      markHubReplyNow();  // starts the liveness window now, not just on the first heartbeat
                          // reply -- kHubHeartbeatIntervalMs alone would otherwise leave an
                          // up-to-2s gap where a timeout could fire before any reply is due
      Log.printf("[hub_client] registered with Hub, assigned index %u\n", node_index_);
      break;
    }
    case MSG_HUB_HEARTBEAT: {
      // Always a reply: this node is the only side that ever initiates (sendHubHeartbeatPing()
      // from update()), the Hub only ever replies, so there's no "fresh ping" case to handle
      // here the way PairedMesh's node-to-node heartbeat has to.
      if (!registered_ || memcmp(mac_addr, hub_mac_, 6) != 0) break;
      if (data_len < static_cast<int>(sizeof(HeartbeatPacket))) break;
      markHubReplyNow();
      HeartbeatPacket pkt;
      memcpy(&pkt, data, sizeof(pkt));
      applyHubHeartbeatOffset(pkt.echo_timestamp_us, pkt.peer_receive_timestamp_us,
                               pkt.header.timestamp_us);
      break;
    }
    case MSG_HUB_GOAL_BROADCAST: {
      if (!registered_ || memcmp(mac_addr, hub_mac_, 6) != 0) break;
      if (!raw_relay_handler_) break;  // wireless mode only
      acceptGoalBroadcast(data, static_cast<size_t>(data_len));
      break;
    }
    case MSG_HUB_READ_SUBSCRIBE: {
      if (!registered_ || memcmp(mac_addr, hub_mac_, 6) != 0) break;
      if (!raw_relay_handler_) break;  // wireless mode only
      storeReadSubscription(data, static_cast<size_t>(data_len));
      break;
    }
    case MSG_HUB_RAW_RELAY: {
      // V2 wireless mode (docs/architecture.md §6.5). Only ever arrives as a PC->node
      // request (a node never originates one to itself) -- the Hub is the sender here, same
      // liveness/MAC checks as the other Hub-originated messages above.
      if (!registered_ || memcmp(mac_addr, hub_mac_, 6) != 0) break;
      if (data_len < static_cast<int>(sizeof(PacketHeader)) + 2) break;
      if (!raw_relay_handler_) break;  // not in wireless mode -- nothing owns the bus
      // Defer the bus transaction to loop() -- see relay_queue_'s comment in hub_client.h.
      queueRawRelay(data, static_cast<size_t>(data_len));
      break;
    }
    case MSG_HUB_CAN_FRAMES:
    case MSG_HUB_CAN_CONTROL: {
      if (!registered_ || memcmp(mac_addr, hub_mac_, 6) != 0) break;
      if (!can_handler_) break;  // wireless CAN only
      if (msg_type == MSG_HUB_CAN_FRAMES) can_handler_->onCanFrames(data, static_cast<size_t>(data_len));
      else can_handler_->onCanControl(data, static_cast<size_t>(data_len));
      break;
    }
    default:
      break;  // not a Hub-relevant message type
  }
}
