#include "can_check.h"

#include <ArduinoJson.h>

#include "can_bitrate.h"
#include "can_bus.h"
#include "piper_watch.h"

namespace {

constexpr uint8_t kSelfTestFrames = 8;
constexpr uint32_t kSelfTestReplyMs = 50;
constexpr uint32_t kListenMsPerRate = 400;
constexpr size_t kMaxIdsPerRate = 24;

// Alternates a standard and an extended frame, each with a different length and data, so a
// stuck bit, a length or an ID-format mix-up shows as a mismatch.
CanFrame selfTestFrame(uint8_t n) {
  CanFrame f;
  f.extended = n % 2 == 1;
  f.id = f.extended ? 0x1FFFFFF0u + n : 0x7FFu;
  f.len = n == 0 ? 0 : n + 1;  // 0, 2, 3, ... 8: both the empty and the full frame
  for (uint8_t i = 0; i < f.len; i++) f.data[i] = static_cast<uint8_t>(0xA5 ^ (n * 16 + i));
  return f;
}

bool sameFrame(const CanFrame &a, const CanFrame &b) {
  return a.id == b.id && a.extended == b.extended && a.rtr == b.rtr && a.len == b.len &&
         memcmp(a.data, b.data, a.len) == 0;
}

void addStats(JsonObject out, const CanStats &s) {
  out["state"] = s.state;
  out["tx_failed"] = s.tx_failed;
  out["bus_errors"] = s.bus_errors;
  out["bus_off_count"] = s.bus_off_count;
  out["tx_error_counter"] = s.tx_error_counter;
  out["rx_error_counter"] = s.rx_error_counter;
}

}  // namespace

String runCanSelfTestJson(uint32_t bitrate) {
  piper_watch::release();  // one driver: these checks take it over
  JsonDocument doc;
  uint32_t start = millis();
  doc["bitrate"] = bitrate;
  if (!can_bus::begin(bitrate, CanMode::kSelfTest)) {
    doc["ok"] = false;
    doc["error"] = "CAN driver did not start (no CAN on this board, or an unsupported bit rate)";
    String out;
    serializeJson(doc, out);
    return out;
  }

  uint8_t sent = 0, received = 0, mismatched = 0;
  for (uint8_t n = 0; n < kSelfTestFrames; n++) {
    CanFrame tx = selfTestFrame(n);
    if (!can_bus::send(tx, 20, /*self_receive=*/true)) continue;
    sent++;
    CanFrame rx;
    if (!can_bus::receive(rx, kSelfTestReplyMs)) continue;
    received++;
    if (!sameFrame(tx, rx)) mismatched++;
  }
  CanStats stats = can_bus::stats();
  can_bus::end();

  bool ok = sent == kSelfTestFrames && received == kSelfTestFrames && mismatched == 0;
  doc["ok"] = ok;
  doc["sent"] = sent;
  doc["received"] = received;
  doc["mismatched"] = mismatched;
  doc["ms"] = millis() - start;
  if (!ok) {
    doc["error"] = received == 0 ? "no frame came back: check the transceiver, CAN_RX and its supply"
                   : mismatched ? "frames came back changed: check for noise or a wiring fault"
                                : "some frames were lost";
  }
  addStats(doc["stats"].to<JsonObject>(), stats);
  String out;
  serializeJson(doc, out);
  return out;
}

String runCanListenJson() {
  piper_watch::release();
  JsonDocument doc;
  uint32_t start = millis();
  JsonArray rates = doc["rates"].to<JsonArray>();
  uint32_t detected = 0, detected_frames = 0;

  // Highest first: 1 Mbit/s is by far the most likely for an arm.
  for (size_t r = can_bitrate::kSupportedCount; r-- > 0;) {
    uint32_t bitrate = can_bitrate::kSupported[r];
    JsonObject rate = rates.add<JsonObject>();
    rate["bitrate"] = bitrate;
    if (!can_bus::begin(bitrate, CanMode::kListenOnly)) {
      rate["error"] = "CAN driver did not start";
      continue;
    }
    struct Seen { uint32_t id; bool extended; uint32_t count; };
    Seen seen[kMaxIdsPerRate];
    size_t seen_count = 0;
    uint32_t frames = 0;
    uint32_t until = millis() + kListenMsPerRate;
    while (static_cast<int32_t>(until - millis()) > 0) {
      CanFrame f;
      if (!can_bus::receive(f, 10)) continue;
      frames++;
      size_t i = 0;
      while (i < seen_count && !(seen[i].id == f.id && seen[i].extended == f.extended)) i++;
      if (i < seen_count) {
        seen[i].count++;
      } else if (seen_count < kMaxIdsPerRate) {
        seen[seen_count++] = {f.id, f.extended, 1};
      }
    }
    CanStats stats = can_bus::stats();
    can_bus::end();

    rate["frames"] = frames;
    rate["bus_errors"] = stats.bus_errors;
    JsonArray ids = rate["ids"].to<JsonArray>();
    for (size_t i = 0; i < seen_count; i++) {
      JsonObject id = ids.add<JsonObject>();
      id["id"] = seen[i].id;
      id["extended"] = seen[i].extended;
      id["count"] = seen[i].count;
    }
    if (frames > detected_frames) {
      detected_frames = frames;
      detected = bitrate;
    }
  }

  if (detected) doc["detected_bitrate"] = detected;
  else doc["detected_bitrate"] = nullptr;
  doc["ms"] = millis() - start;
  String out;
  serializeJson(doc, out);
  return out;
}
