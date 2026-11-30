// Project Cereb -- Hub<->PC USB-serial framing (docs/architecture.md §3.4). USB-CDC serial is
// a raw byte stream with no built-in message boundaries, unlike ESP-NOW's own packet framing
// -- this is that missing layer, used only on this link (nodes never see it; ESP-NOW packets
// cross the Hub<->Node link exactly as defined in config.h, unframed).
//
// Frame layout (little-endian):
//   [0]   kMagic0
//   [1]   kMagic1
//   [2]   msg_type      (config.h's MessageType enum)
//   [3]   node_index    (0-based, Hub-assigned; 0xFF = not node-specific, e.g. a REGISTER_ACK
//                         announcement meant for the PC itself rather than routed to a node)
//   [4-5] payload_len   (uint16_t, little-endian; payload is the matching config.h packet
//                         struct, copied verbatim -- the framing never re-encodes it)
//   [6..] payload_len bytes of payload
//   [..]  checksum      (uint16_t, little-endian; defined below)
//
// Checksum is deliberately simple (not CRC16): a 16-bit wrapping sum over every byte from
// msg_type through the end of payload (NOT the magic bytes). This is a same-box USB link, not
// a wireless one -- random bit errors are not the threat model here. What the checksum is
// actually for is false-positive rejection: the magic bytes are chosen to be unlikely inside
// printable ASCII debug text (so plain Serial.print() logging can coexist on the same wire
// without a dedicated "binary mode" switch), and an accidental magic-byte match in the middle
// of log text is vanishingly unlikely to also produce a matching checksum over whatever
// follows it. On any validation failure (bad length, checksum mismatch), the reader resyncs by
// resetting to a fresh magic-byte search starting from the next incoming byte -- never by
// trusting the claimed payload length to know where to resume, since that length came from a
// possibly-bogus match in the first place. This is a byte-at-a-time streaming decoder with no
// lookback buffer, so a real frame whose magic bytes happened to fall inside an
// already-discarded, wrongly-matched attempt would be missed -- an accepted simplification for
// Phase 1 given how rare a false-positive magic match is expected to be in practice.
#pragma once

#include <Arduino.h>

constexpr uint8_t kFrameMagic0 = 0xC3;
constexpr uint8_t kFrameMagic1 = 0xEB;
constexpr uint8_t kNodeIndexNone = 0xFF;
constexpr size_t  kFrameHeaderLen = 6;   // magic(2) + msg_type(1) + node_index(1) + len(2)
constexpr size_t  kFrameChecksumLen = 2;
constexpr size_t  kMaxFramePayload = 250;  // matches ESP-NOW's own payload ceiling

// PC<->Hub clock-offset/latency exchange (docs/history/measurements.md §4.2.3). Framing-layer-only
// msg_type values -- these never cross onto ESP-NOW, so they're deliberately outside config.h's
// MessageType enum rather than added to it. node_index is kNodeIndexNone for both (not
// addressed to any node). Payload: PING carries the PC's own 8-byte timestamp (its own clock,
// arbitrary units -- the Hub never interprets it, just echoes it back); PONG carries that same
// 8 bytes followed by the Hub's 4-byte T2 (receive) and 4-byte T3 (send), both micros().
constexpr uint8_t kFrameMsgPcPing = 0xE0;
constexpr uint8_t kFrameMsgPcPong = 0xE1;

// PC<->Hub node-list query (docs/architecture.md §3.4). Framing-layer-only, same rationale as
// PING/PONG above -- a PC asking "what's currently in your registry" is purely a Hub-local
// question, never needs to cross onto ESP-NOW. Lets a PC discover each registered node's index
// on demand instead of only ever learning it at the moment that node happens to register (which
// it may have done well before the PC connected or started listening). QUERY has no payload;
// REPLY's payload is `count(1 byte)` followed by `count` entries of
// `node_index(1) + mac(6) + device_type(1) + joint_count(1) + role(1)` = 10 bytes each.
constexpr uint8_t kFrameMsgPcNodeListQuery = 0xE2;
constexpr uint8_t kFrameMsgPcNodeListReply = 0xE3;

// PC<->Hub info query: what this Hub is, answered in bridge AND monitor mode (unlike the node
// list, which only a bridge Hub has), so a host tool can tell a Hub in the wrong mode from one
// that isn't answering at all. QUERY has no payload; REPLY's payload is
// `hub_mode(1: 0 bridge, 1 monitor) + group(1) + protocol_version(1) + mac(6)` followed by the
// firmware version as ASCII (no terminator).
constexpr uint8_t kFrameMsgPcHubInfoQuery = 0xE4;
constexpr uint8_t kFrameMsgPcHubInfoReply = 0xE5;

// PC<->Hub simulated congestion (mesh/link_impairment.h; docs/history/latency-improvement.md). SET's
// payload is the 12-byte config below, or empty to only read it; the Hub always replies with
// the config now in force, same layout:
// `enabled(1) service_us(2) jitter_us(2) retry_pct(1) max_retries(1) retry_us(2) loss_permille(2)
// reserved(1)`, little-endian.
constexpr uint8_t kFrameMsgPcImpairSet = 0xE6;
constexpr uint8_t kFrameMsgPcImpairReply = 0xE7;
constexpr size_t  kImpairPayloadLen = 12;

// Hub WiFi modes (net/usb_wifi.h): the PC's IP packets, both ways. Payload: one IPv4 packet,
// up to kUsbWifiMaxPacket bytes (larger than kMaxFramePayload, so net/usb_wifi.cpp parses
// these frames itself). STATUS (Hub -> PC, once a second): the link's state as ASCII JSON.
constexpr uint8_t kFrameMsgUsbWifiPacket = 0xE8;
constexpr uint8_t kFrameMsgUsbWifiStatus = 0xE9;
constexpr size_t  kUsbWifiMaxPacket = 1500;

// Writes one complete frame to `out` in a single call -- callers must not interleave partial
// writes from another context (section 3.4's concurrency note: all actual Serial writes
// happen from loop(), never from the ESP-NOW receive callback directly).
void writeFrame(Stream &out, uint8_t msg_type, uint8_t node_index, const uint8_t *payload,
                uint16_t payload_len);

// The same frame built into `out` (for a writer that isn't a Stream, e.g. net/usb_wifi.cpp's).
// Returns its length, or 0 if it doesn't fit in `capacity`.
size_t encodeFrame(uint8_t *out, size_t capacity, uint8_t msg_type, uint8_t node_index,
                   const uint8_t *payload, uint16_t payload_len);

// Incremental, resync-capable frame decoder. Feed it bytes one at a time (from Serial.read())
// via update(); it returns true exactly when a complete, checksum-valid frame is ready, and
// the decoded fields are then readable via the accessors below until the next update() call
// that completes a new frame.
class FrameDecoder {
 public:
  // Call once per loop() iteration, even when there's nothing to feed update() this tick --
  // this is what notices a stuck mid-frame parse and recovers from it (see the stale-timeout
  // comment on state_/last_byte_ms_ below). A plain update()-only caller that never calls this
  // would stay vulnerable to the exact bug this was added to fix.
  void tick();
  bool update(uint8_t byte);

  uint8_t msgType() const { return msg_type_; }
  uint8_t nodeIndex() const { return node_index_; }
  const uint8_t *payload() const { return payload_; }
  uint16_t payloadLen() const { return payload_len_; }

 private:
  enum class State { kSyncMagic0, kSyncMagic1, kHeader, kPayload, kChecksum };

  void resync();  // reset to State::kSyncMagic0, discarding whatever was buffered so far

  State   state_ = State::kSyncMagic0;
  uint8_t header_buf_[kFrameHeaderLen] = {0};
  size_t  header_filled_ = 0;
  uint8_t msg_type_ = 0;
  uint8_t node_index_ = 0;
  uint16_t payload_len_ = 0;
  uint8_t payload_[kMaxFramePayload] = {0};
  size_t  payload_filled_ = 0;
  uint8_t checksum_buf_[kFrameChecksumLen] = {0};
  size_t  checksum_filled_ = 0;

  // Real bug, found and fixed during the V2 raw-relay work: a frame that starts arriving but
  // never fully completes (the sender stops partway, or -- confirmed on hardware -- the native
  // USB-CDC peripheral's own RX buffer truncates a large single burst write before the
  // firmware's loop() can drain it) left this decoder stuck mid-kHeader/kPayload/kChecksum
  // *forever* -- resync() is only ever called from within update() itself (on a bad magic-byte
  // match or an implausible declared length), so with no more bytes arriving there was nothing
  // to trigger it. The NEXT unrelated frame's bytes would then get silently absorbed into the
  // old, abandoned parse instead of starting fresh, corrupting it too. last_byte_ms_ +
  // kStaleFrameTimeoutMs give tick() something to notice and recover from even when no further
  // bytes ever arrive.
  uint32_t last_byte_ms_ = 0;
  static constexpr uint32_t kStaleFrameTimeoutMs = 200;  // generous for a same-box USB link
};
