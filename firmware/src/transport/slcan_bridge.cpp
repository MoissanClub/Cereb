#include "slcan_bridge.h"

#include <Arduino.h>

#include "../motor/can_bitrate.h"
#include "../motor/can_bus.h"
#include "config.h"
#include "slcan.h"

namespace slcan_bridge {

namespace {

// Room for a short queue of frames: a PiPER sends about 1,000 command frames/s, and a frame
// that can't be queued in this long is answered with BEL rather than stalling the serial side.
// The wait covers two frames' wire time (an 8-byte frame is up to ~135 bits) on top of 2 ms:
// at 100k one frame is ~1.3 ms, and a 2 ms wait (2 FreeRTOS ticks, possibly just over 1 ms)
// rejected the 17th+ frame of a burst now and then.
constexpr uint32_t kSendTimeoutMs = 2;
// Frames handed to USB per loop() tick, so a busy bus can't starve the serial input.
constexpr int kMaxRxPerTick = 32;

slcan::LineReader g_reader;
uint32_t g_bitrate = 1000000;
bool g_open = false;
bool g_listen_only = false;
bool g_timestamps = false;
uint32_t g_last_activity_ms = 0;
uint32_t g_tx_rejected = 0;   // host frames refused: channel closed, listen-only, or queue full
uint32_t g_usb_dropped = 0;   // received frames dropped because the host wasn't reading
uint32_t g_bad_lines = 0;     // lines that parse as nothing: typing errors, or bytes lost on USB
CanStats g_last_status;       // counters at the previous F, for its "since last asked" flags

uint32_t sendTimeoutMs() { return kSendTimeoutMs + 2 * 135 * 1000 / g_bitrate; }

void reply(const char *text) { Serial.write(text, strlen(text)); }
void ok() { Serial.write(slcan::kOk); }
void error() { Serial.write(slcan::kError); }

bool open(bool listen_only) {
  if (g_open) return false;
  if (!can_bus::begin(g_bitrate, listen_only ? CanMode::kListenOnly : CanMode::kNormal)) return false;
  g_open = true;
  g_listen_only = listen_only;
  g_last_status = can_bus::stats();
  return true;
}

void close() {
  if (g_open) can_bus::end();
  g_open = false;
}

// Lawicel's F flags, each one "since the last F": bit 0 RX queue full, 1 TX queue full,
// 2 error warning, 3 data overrun, 5 error passive, 6 arbitration lost, 7 bus error.
uint8_t statusFlags() {
  CanStats s = can_bus::stats();
  uint8_t f = 0;
  if (s.rx_missed != g_last_status.rx_missed) f |= 0x01 | 0x08;
  if (s.rx_overrun != g_last_status.rx_overrun) f |= 0x08;
  if (s.tx_failed != g_last_status.tx_failed) f |= 0x02;
  if (s.tx_error_counter >= 96 || s.rx_error_counter >= 96) f |= 0x04;
  if (s.tx_error_counter >= 128 || s.rx_error_counter >= 128) f |= 0x20;
  if (s.arb_lost != g_last_status.arb_lost) f |= 0x40;
  if (s.bus_errors != g_last_status.bus_errors) f |= 0x80;
  g_last_status = s;
  return f;
}

void replyCounters() {
  CanStats s = can_bus::stats();
  char buf[384];
  snprintf(buf, sizeof(buf),
           "?{\"open\":%s,\"listen_only\":%s,\"bitrate\":%lu,\"state\":\"%s\",\"tx_frames\":%lu,"
           "\"rx_frames\":%lu,\"tx_rejected\":%lu,\"tx_failed\":%lu,\"rx_missed\":%lu,"
           "\"rx_overrun\":%lu,\"usb_dropped\":%lu,\"arb_lost\":%lu,\"bus_errors\":%lu,"
           "\"bus_off_count\":%lu,\"tec\":%lu,\"rec\":%lu,\"bad_lines\":%lu}\r",
           g_open ? "true" : "false", g_listen_only ? "true" : "false",
           static_cast<unsigned long>(g_bitrate), s.state, static_cast<unsigned long>(s.tx_frames),
           static_cast<unsigned long>(s.rx_frames), static_cast<unsigned long>(g_tx_rejected),
           static_cast<unsigned long>(s.tx_failed), static_cast<unsigned long>(s.rx_missed),
           static_cast<unsigned long>(s.rx_overrun), static_cast<unsigned long>(g_usb_dropped),
           static_cast<unsigned long>(s.arb_lost), static_cast<unsigned long>(s.bus_errors),
           static_cast<unsigned long>(s.bus_off_count),
           static_cast<unsigned long>(s.tx_error_counter),
           static_cast<unsigned long>(s.rx_error_counter), static_cast<unsigned long>(g_bad_lines));
  reply(buf);
}

void handle(const char *line, size_t len) {
  if (len == 1 && line[0] == '?') {
    replyCounters();
    return;
  }
  slcan::Command c = slcan::parseLine(line, len);
  char buf[16];
  switch (c.cmd) {
    case slcan::Cmd::kNone:
      return;  // slcand sends a few bare CRs to flush the line first
    case slcan::Cmd::kInvalid:
      g_bad_lines++;
      error();
      return;
    case slcan::Cmd::kBitrate:
      if (g_open || !can_bitrate::isSupported(c.bitrate)) return error();
      g_bitrate = c.bitrate;
      return ok();
    case slcan::Cmd::kOpen:
      return open(false) ? ok() : error();
    case slcan::Cmd::kListenOnly:
      return open(true) ? ok() : error();
    case slcan::Cmd::kClose:
      close();  // closing a closed channel is fine: slcand sends C before S and O
      return ok();
    case slcan::Cmd::kTransmit:
      if (!g_open || g_listen_only || !can_bus::send(c.frame, sendTimeoutMs())) {
        g_tx_rejected++;
        return error();
      }
      g_last_activity_ms = millis();
      reply(c.frame.extended ? "Z\r" : "z\r");
      return;
    case slcan::Cmd::kStatus:
      if (!g_open) return error();
      snprintf(buf, sizeof(buf), "F%02X\r", statusFlags());
      return reply(buf);
    case slcan::Cmd::kVersion:
      return reply("V0101\r");
    case slcan::Cmd::kSerial: {
      // The MAC's last two bytes, so two boards on one PC tell apart.
      uint64_t mac = ESP.getEfuseMac();
      snprintf(buf, sizeof(buf), "N%02X%02X\r", static_cast<unsigned>((mac >> 32) & 0xFF),
               static_cast<unsigned>((mac >> 40) & 0xFF));
      return reply(buf);
    }
    case slcan::Cmd::kTimestamp:
      if (g_open) return error();
      g_timestamps = c.timestamps;
      return ok();
  }
}

}  // namespace

void begin(uint32_t default_bitrate) {
  if (can_bitrate::isSupported(default_bitrate)) g_bitrate = default_bitrate;
}

void loop() {
  while (Serial.available()) {
    if (g_reader.push(static_cast<char>(Serial.read()))) handle(g_reader.line(), g_reader.length());
  }
  if (!g_open) return;
  can_bus::poll();
  CanFrame f;
  char text[slcan::kMaxFrameText];
  for (int i = 0; i < kMaxRxPerTick && can_bus::receive(f, 0); i++) {
    size_t n = slcan::formatFrame(f, g_timestamps, static_cast<uint16_t>(millis() % 60000), text);
    // Whole frames or nothing: a half-written line would corrupt the next one on the host.
    if (Serial.availableForWrite() < static_cast<int>(n)) {
      g_usb_dropped++;
      continue;
    }
    Serial.write(text, n);
    g_last_activity_ms = millis();
  }
}

uint32_t lastActivityMs() { return g_last_activity_ms; }

}  // namespace slcan_bridge
