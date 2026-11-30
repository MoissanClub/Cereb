#include "wireless_can.h"

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "hub_client.h"
#include "../motor/can_bitrate.h"
#include "../motor/can_bus.h"
#include "../transport/can_batch.h"
#include "cereb_log.h"

static_assert(offsetof(HubCanFramesPacket, records) == can_batch::kFixedLen,
              "HubCanFramesPacket and can_batch.h disagree on the header");
static_assert(sizeof(HubCanFramesPacket) == can_batch::kMaxPacket, "a batch is one ESP-NOW packet");

namespace wireless_can {

namespace {

// A batch of frames from the bus goes out this long after its first frame, unless it fills
// first. PiPER sends its feedback in bursts once per 5 ms cycle (to be confirmed on the arm,
// docs/wireless-can.md section 4): 1 ms collects a burst into one or two packets.
#ifndef CEREB_CAN_BATCH_WINDOW_US
#define CEREB_CAN_BATCH_WINDOW_US 1000
#endif
constexpr uint32_t kCanBatchWindowUs = CEREB_CAN_BATCH_WINDOW_US;
// Batches waiting for the radio: about 20 ms of PiPER feedback. Older ones are dropped.
constexpr uint8_t  kOutQueueLen = 4;
constexpr uint32_t kCanMaxQueueAgeMs = 20;
// PC frames waiting for the CAN controller's own queue (16): a few PC batches' worth.
constexpr uint8_t  kTxQueueLen = 48;
// Frames taken from the bus per loop() tick, so a busy bus can't starve the radio side.
constexpr int      kMaxRxPerTick = 32;

HubClient *g_hub = nullptr;
uint32_t g_default_bitrate = 1000000;
uint32_t g_bitrate = 1000000;
bool g_open = false;
bool g_listen_only = false;
bool g_timestamps = false;
uint32_t g_last_activity_ms = 0;
uint32_t g_cnt[CAN_CNT_COUNT] = {0};  // the radio-side counters (the CanStats ones stay zero here)

// The batch being filled, and the ones ready to send.
uint8_t g_cur[can_batch::kMaxPacket];
can_batch::Writer g_writer;
uint32_t g_cur_first_us = 0;
uint16_t g_to_pc_seq = 0;
struct OutBatch {
  uint8_t  buf[can_batch::kMaxPacket];
  uint16_t len;
  uint8_t  count;
  uint32_t made_ms;
};
OutBatch g_out[kOutQueueLen];
uint8_t g_out_head = 0, g_out_count = 0;

CanFrame g_tx[kTxQueueLen];
uint8_t g_tx_head = 0, g_tx_count = 0;

bool g_have_pc_seq = false;
uint16_t g_last_pc_seq = 0;

void startBatch() { g_writer.begin(g_cur, g_to_pc_seq, g_timestamps); }

// The batch being filled -> the send queue (dropping the oldest waiting batch when full).
void finishBatch() {
  if (g_writer.count() == 0) return;
  if (g_out_count == kOutQueueLen) {
    g_cnt[CAN_CNT_TO_PC_DROPPED] += g_out[g_out_head].count;
    g_out_head = (g_out_head + 1) % kOutQueueLen;
    g_out_count--;
  }
  OutBatch &b = g_out[(g_out_head + g_out_count) % kOutQueueLen];
  PacketHeader h = {};
  h.msg_type = MSG_HUB_CAN_FRAMES;
  h.protocol_version = CEREB_PROTOCOL_VERSION;
  h.group = g_cereb_group;
  h.timestamp_us = micros();
  memcpy(g_cur, &h, sizeof(h));
  memcpy(b.buf, g_cur, g_writer.length());
  b.len = static_cast<uint16_t>(g_writer.length());
  b.count = g_writer.count();
  b.made_ms = millis();
  g_out_count++;
  g_to_pc_seq++;
  startBatch();
}

// Sends what the radio will take; drops batches that waited too long.
void pumpOut() {
  while (g_out_count) {
    OutBatch &b = g_out[g_out_head];
    if (millis() - b.made_ms > kCanMaxQueueAgeMs) {
      g_cnt[CAN_CNT_TO_PC_DROPPED] += b.count;
    } else if (g_hub->sendToHub(b.buf, b.len)) {
      g_cnt[CAN_CNT_TO_PC_BATCHES]++;
      g_cnt[CAN_CNT_TO_PC_FRAMES] += b.count;
    } else {
      return;  // the radio's queue is full: try again next tick
    }
    g_out_head = (g_out_head + 1) % kOutQueueLen;
    g_out_count--;
  }
}

// PC frames -> the CAN controller, as far as its queue takes them.
void pumpTx() {
  while (g_tx_count && can_bus::send(g_tx[g_tx_head], 0)) {
    g_tx_head = (g_tx_head + 1) % kTxQueueLen;
    g_tx_count--;
    g_last_activity_ms = millis();
  }
}

void closeChannel() {
  if (g_open) can_bus::end();
  g_open = false;
  g_tx_count = 0;
  g_out_count = 0;
  startBatch();
}

bool openChannel(uint32_t bitrate, bool listen_only, bool timestamps) {
  if (!can_bitrate::isSupported(bitrate)) return false;
  if (g_open && bitrate == g_bitrate && listen_only == g_listen_only && timestamps == g_timestamps) {
    return true;  // a repeated request (the PC resends until it hears the reply)
  }
  closeChannel();
  if (!can_bus::begin(bitrate, listen_only ? CanMode::kListenOnly : CanMode::kNormal)) return false;
  g_open = true;
  g_bitrate = bitrate;
  g_listen_only = listen_only;
  g_timestamps = timestamps;
  startBatch();
  return true;
}

uint8_t stateCode(const char *state) {
  if (strcmp(state, "running") == 0) return CAN_STATE_RUNNING;
  if (strcmp(state, "bus-off") == 0) return CAN_STATE_BUS_OFF;
  if (strcmp(state, "recovering") == 0) return CAN_STATE_RECOVERING;
  return CAN_STATE_STOPPED;
}

void sendReply(uint8_t seq, uint8_t op, bool ok) {
  HubCanControlReply r = {};
  r.header.msg_type = MSG_HUB_CAN_CONTROL;
  r.header.protocol_version = CEREB_PROTOCOL_VERSION;
  r.header.group = g_cereb_group;
  r.header.timestamp_us = micros();
  r.seq = seq;
  r.op = op;
  r.ok = ok;
  r.flags = static_cast<uint8_t>((g_open ? CAN_CTRL_IS_OPEN : 0) |
                                 (g_listen_only ? CAN_CTRL_LISTEN_ONLY : 0) |
                                 (g_timestamps ? CAN_CTRL_TIMESTAMPS : 0));
  CanStats s = can_bus::stats();
  r.state = stateCode(s.state);
  r.bitrate = g_open ? g_bitrate : g_default_bitrate;
  memcpy(r.counters, g_cnt, sizeof(r.counters));
  r.counters[CAN_CNT_TX_FRAMES] = s.tx_frames;
  r.counters[CAN_CNT_RX_FRAMES] = s.rx_frames;
  r.counters[CAN_CNT_TX_FAILED] = s.tx_failed;
  r.counters[CAN_CNT_RX_MISSED] = s.rx_missed;
  r.counters[CAN_CNT_RX_OVERRUN] = s.rx_overrun;
  r.counters[CAN_CNT_ARB_LOST] = s.arb_lost;
  r.counters[CAN_CNT_BUS_ERRORS] = s.bus_errors;
  r.counters[CAN_CNT_BUS_OFF_COUNT] = s.bus_off_count;
  r.counters[CAN_CNT_TEC] = s.tx_error_counter;
  r.counters[CAN_CNT_REC] = s.rx_error_counter;
  g_hub->sendToHub(reinterpret_cast<const uint8_t *>(&r), sizeof(r));
}

class Handler : public CanRelayHandler {
 public:
  void onCanFrames(const uint8_t *data, size_t len) override {
    can_batch::Reader r(data, len);
    if (!r.valid()) return;
    // A batch older than the last one (a replay after a channel hop) is dropped; a big jump
    // back is a restarted bridge, counting from 0 again.
    int16_t step = static_cast<int16_t>(r.seq() - g_last_pc_seq);
    if (g_have_pc_seq && step <= 0 && step > -1000) return;
    if (g_have_pc_seq && step > 1 && step < 1000) g_cnt[CAN_CNT_FROM_PC_GAPS] += step - 1;
    g_have_pc_seq = true;
    g_last_pc_seq = r.seq();
    g_cnt[CAN_CNT_FROM_PC_BATCHES]++;
    CanFrame f;
    uint16_t ts;
    while (r.next(f, ts)) {
      g_cnt[CAN_CNT_FROM_PC_FRAMES]++;
      if (!g_open || g_listen_only) {
        g_cnt[CAN_CNT_TX_REJECTED]++;
        continue;
      }
      if (g_tx_count == kTxQueueLen) {  // full: the oldest frame goes
        g_tx_head = (g_tx_head + 1) % kTxQueueLen;
        g_tx_count--;
        g_cnt[CAN_CNT_TX_DROPPED]++;
      }
      g_tx[(g_tx_head + g_tx_count) % kTxQueueLen] = f;
      g_tx_count++;
    }
    pumpTx();
  }

  void onCanControl(const uint8_t *data, size_t len) override {
    if (len < sizeof(HubCanControlPacket)) return;
    HubCanControlPacket p;
    memcpy(&p, data, sizeof(p));
    bool ok = true;
    if (p.op == CAN_CTRL_OPEN) {
      g_have_pc_seq = false;  // a new session: the PC's batches count from wherever it starts
      ok = openChannel(p.bitrate ? p.bitrate : g_default_bitrate, p.flags & CAN_CTRL_LISTEN_ONLY,
                       p.flags & CAN_CTRL_TIMESTAMPS);
      Log.printf("[wireless_can] open %lu bit/s%s%s: %s\n", static_cast<unsigned long>(g_bitrate),
                    g_listen_only ? ", listen-only" : "", g_timestamps ? ", timestamps" : "",
                    ok ? "ok" : "FAILED");
    } else if (p.op == CAN_CTRL_CLOSE) {
      if (g_open) Log.println("[wireless_can] closed");
      closeChannel();
    } else if (p.op != CAN_CTRL_QUERY) {
      ok = false;
    }
    sendReply(p.seq, p.op, ok);
  }
};
Handler g_handler;

}  // namespace

void begin(HubClient *hub, uint32_t default_bitrate) {
  g_hub = hub;
  if (can_bitrate::isSupported(default_bitrate)) g_default_bitrate = default_bitrate;
  g_bitrate = g_default_bitrate;
  startBatch();
  hub->setCanRelayHandler(&g_handler);
}

void loop() {
  if (!g_open) return;
  can_bus::poll();
  pumpTx();
  CanFrame f;
  bool online = g_hub->isRegistered();
  for (int i = 0; i < kMaxRxPerTick && can_bus::receive(f, 0); i++) {
    g_last_activity_ms = millis();
    if (!online) {
      g_cnt[CAN_CNT_OFFLINE_DROPPED]++;
      continue;
    }
    uint16_t ts = static_cast<uint16_t>(millis() % 60000);
    if (g_writer.count() == 0) g_cur_first_us = micros();
    if (!g_writer.add(f, ts)) {  // no room: this batch goes, the frame starts the next
      finishBatch();
      g_cur_first_us = micros();
      g_writer.add(f, ts);
    }
    if (g_writer.full()) finishBatch();
  }
  if (g_writer.count() && micros() - g_cur_first_us >= kCanBatchWindowUs) finishBatch();
  if (!online) {
    g_out_count = 0;
    startBatch();
    return;
  }
  pumpOut();
}

uint32_t lastActivityMs() { return g_last_activity_ms; }

void printStatus() {
  CanStats s = can_bus::stats();
  Log.printf("[wireless_can] %s %lu bit/s, bus %s; to PC %lu frames in %lu batches, %lu dropped, "
                "%lu offline; from PC %lu frames in %lu batches, %lu gaps, %lu rejected, %lu dropped; "
                "bus tx_failed %lu rx_missed %lu bus_off %lu\n",
                g_open ? (g_listen_only ? "open (listen-only)" : "open") : "closed",
                static_cast<unsigned long>(g_open ? g_bitrate : g_default_bitrate), s.state,
                static_cast<unsigned long>(g_cnt[CAN_CNT_TO_PC_FRAMES]),
                static_cast<unsigned long>(g_cnt[CAN_CNT_TO_PC_BATCHES]),
                static_cast<unsigned long>(g_cnt[CAN_CNT_TO_PC_DROPPED]),
                static_cast<unsigned long>(g_cnt[CAN_CNT_OFFLINE_DROPPED]),
                static_cast<unsigned long>(g_cnt[CAN_CNT_FROM_PC_FRAMES]),
                static_cast<unsigned long>(g_cnt[CAN_CNT_FROM_PC_BATCHES]),
                static_cast<unsigned long>(g_cnt[CAN_CNT_FROM_PC_GAPS]),
                static_cast<unsigned long>(g_cnt[CAN_CNT_TX_REJECTED]),
                static_cast<unsigned long>(g_cnt[CAN_CNT_TX_DROPPED]),
                static_cast<unsigned long>(s.tx_failed), static_cast<unsigned long>(s.rx_missed),
                static_cast<unsigned long>(s.bus_off_count));
}

}  // namespace wireless_can
