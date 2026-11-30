// Project Cereb -- Feetech STS binary protocol packet encode/decode (docs/architecture.md
// §6.3). Deliberately dependency-free (no Arduino.h, no hardware access) so this logic can be
// exercised by a native host-side test (host/protocol_tests/) without the ESP32 toolchain or
// real hardware -- see motor_protocol_feetech.cpp for the half-duplex bus I/O that uses this.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace feetech {

constexpr uint8_t kHeader0 = 0xFF;
constexpr uint8_t kHeader1 = 0xFF;
constexpr size_t  kMaxParams = 16;  // generous for this project's actual usage (position/load
                                   // reads are a handful of bytes); not the protocol's own limit

enum Instruction : uint8_t {
  kPing  = 0x01,
  kRead  = 0x02,
  kWrite = 0x03,
  kSyncRead = 0x82,
  kSyncWrite = 0x83,
};

constexpr uint8_t kBroadcastId = 0xFE;

// Sum of [id, length, instruction, params...] (or [id, length, error, params...] on the reply
// side -- same formula either way), bitwise inverted, truncated to one byte. Matches every
// Feetech/SCS-style servo's documented checksum exactly.
uint8_t checksum(const uint8_t *data, size_t len);

// Builds a full instruction packet (header + id + length + instruction + params + checksum)
// into `out`. Returns the packet length, or 0 if out_capacity is too small.
size_t buildInstructionPacket(uint8_t id, uint8_t instruction, const uint8_t *params,
                               size_t param_len, uint8_t *out, size_t out_capacity);

struct StatusReply {
  uint8_t  id;
  uint8_t  error;
  const uint8_t *params;
  size_t   param_len;
};

// Parses a full status-packet reply (header + id + length + error + params + checksum)
// already sitting in `buf`. Validates header, length-vs-actual-size consistency, and
// checksum. `out.params` points into `buf` (no copy) -- `buf` must outlive `out`.
bool parseStatusPacket(const uint8_t *buf, size_t len, StatusReply &out);

// Total bytes a status-packet reply to an instruction with `expected_param_len` response
// parameters will be -- i.e. 6 + expected_param_len (header(2)+id(1)+length(1)+error(1)+
// checksum(1), plus however many parameter bytes the reply carries). A PING or WRITE ack
// carries 0 reply params; a READ reply carries as many as were requested.
constexpr size_t statusPacketLength(size_t expected_param_len) {
  return 6 + expected_param_len;
}

// Builds a SYNC_READ of `data_len` bytes at `addr` from `count` servos: params = addr, data_len,
// then the IDs. Every listed servo answers with its own status packet, in ID-list order -- see
// parseSyncReadReplies(). Same packet scservo_sdk's GroupSyncRead.txPacket() sends.
size_t buildSyncReadPacket(uint8_t addr, uint8_t data_len, const uint8_t *ids, size_t count,
                           uint8_t *out, size_t out_capacity);

// Builds a broadcast SYNC_WRITE of one register on `count` servos: params = addr, data_len, then
// per servo its ID and `data_len` (1 or 2) little-endian bytes of values[i]. No servo replies.
// Same packet scservo_sdk's GroupSyncWrite.txPacket() sends.
size_t buildSyncWritePacket(uint8_t addr, uint8_t data_len, const uint8_t *ids,
                            const uint16_t *values, size_t count, uint8_t *out, size_t out_capacity);

// Splits a SYNC_READ reply burst (`count` back-to-back status packets of 6 + data_len bytes each)
// into per-servo data. out_data[i] points at servo ids[i]'s `data_len` bytes inside `buf`.
// Returns false unless every servo's packet is present, in order, with a valid checksum.
// A servo's error flags (overload, overheat, voltage, ...) don't make its data invalid -- an
// STS3215 squeezing an object flags overload in every reply while it lasts -- so they are only
// OR-ed into *error_bits (if given), as scservo_sdk's GroupSyncRead also keeps such data.
bool parseSyncReadReplies(const uint8_t *buf, size_t len, const uint8_t *ids, size_t count,
                          uint8_t data_len, const uint8_t **out_data, uint8_t *error_bits = nullptr);

// STS sign-magnitude registers (lerobot tables.py STS_SMS_SERIES_ENCODINGS_TABLE): bit 15 for
// Present_Position / Present_Velocity / Goal_Position, bit 10 for Present_Load.
int32_t decodeSignMagnitude(uint16_t raw, uint8_t sign_bit);
uint16_t encodeSignMagnitude(int32_t value, uint8_t sign_bit);

}  // namespace feetech
