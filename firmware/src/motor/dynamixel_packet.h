// Project Cereb -- Dynamixel Protocol 2.0 packet encode/decode (docs/architecture.md §6.3).
// Deliberately dependency-free (no Arduino.h, no hardware access) so this logic can be
// exercised by a native host-side test (host/protocol_tests/) without the ESP32 toolchain or
// real hardware -- see motor_protocol_dynamixel.cpp for the half-duplex bus I/O that uses this.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace dynamixel2 {

// 0xFF 0xFF 0xFD 0x00 -- the fourth byte is a fixed "Reserved" field, not a length/ID byte.
constexpr uint8_t kHeader[4] = {0xFF, 0xFF, 0xFD, 0x00};

constexpr uint8_t kStatusInstruction = 0x55;  // instruction byte of every status (reply) packet

enum Instruction : uint8_t {
  kPing  = 0x01,
  kRead  = 0x02,
  kWrite = 0x03,
};

// Robotis' published update_crc() algorithm (e-Manual "Protocol 2.0: CRC"), computed here via
// the equivalent bit-wise form (poly 0x8005, MSB-first/direct, no reflection, init as given,
// no final xor) instead of transcribing their 256-entry table by hand -- same result, lower
// transcription risk. A first attempt at the more commonly-seen *reflected* form of 0x8005
// (0xA001, LSB-first -- i.e. plain CRC-16/ARC) was tried first and confirmed WRONG against
// Robotis' own published example packet (produced 0xDA65 instead of the documented 0x4E19);
// this MSB-first direct form was confirmed correct against that same example, see the native
// test (firmware/test/native/test_packets.cpp).
uint16_t crc16(uint16_t crc_accum, const uint8_t *data, size_t len);

// Protocol 2.0 byte-stuffing (e-Manual "Protocol 2.0: Packet"): wherever the Instruction+
// Parameters span contains the header's first three bytes, FF FF FD, a stuffing byte (FD) is
// inserted after them, giving FF FF FD FD, so a receiver scanning for the header can never take
// packet *contents* for the start of a new packet. The Length field and the CRC cover the stuffed
// bytes. Stuffing only the parameters is equivalent: the instruction byte (and a status packet's
// error byte, at most 0x87) is never FF, so the pattern can't start before them.
// Fixed 2026-11-10: this used FF FD FD, so values containing FF FF FD went out unstuffed (a
// servo would see a new header mid-packet) and replies with stuffing were misread. Returns the
// stuffed length, or 0 if out_capacity is too small. out may alias in if no stuffing is needed
// and in == out (caller's choice); this implementation always writes to out via a forward scan
// and is safe to call with out == in only when out_capacity == in_len (no insertions possible
// in that exact-fit case) -- callers here always provide headroom instead.
size_t stuff(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_capacity);

// Inverse of stuff() -- removes the stuffing FD after any FF FF FD (FF FF FD FD -> FF FF FD). Returns the
// destuffed length, or 0 if out_capacity is too small.
size_t destuff(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_capacity);

// Builds a full instruction packet (header + id + length(2) + instruction + params + CRC(2)),
// applying byte-stuffing to the instruction+params span as needed, into `out`. Returns the
// packet length, or 0 if out_capacity is too small (sized for the worst case: every byte of
// params needing a stuffing byte).
size_t buildInstructionPacket(uint8_t id, uint8_t instruction, const uint8_t *params,
                               size_t param_len, uint8_t *out, size_t out_capacity);

// Builds a broadcast SYNC_WRITE (instruction 0x83, ID 0xFE) of one register on `count` motors:
// params = addr(2) data_len(2), then per motor its ID followed by `data_len` little-endian bytes
// of values[i]. Same packet dynamixel_sdk's GroupSyncWrite.txPacket() sends. Returns the packet
// length, or 0 if it doesn't fit (or data_len > 4).
size_t buildSyncWritePacket(uint16_t addr, uint16_t data_len, const uint8_t *ids,
                            const int32_t *values, size_t count, uint8_t *out, size_t out_capacity);

struct StatusReply {
  uint8_t  id;
  uint8_t  error;
  const uint8_t *params;  // points into a caller-provided destuff scratch buffer
  size_t   param_len;
};

// Parses a full status-packet reply already sitting in `buf` (length `len`). Destuffs into
// `scratch` (out.params points into it, so `scratch` must outlive `out`) before validating
// length-vs-actual-size and CRC.
bool parseStatusPacket(const uint8_t *buf, size_t len, uint8_t *scratch, size_t scratch_capacity,
                       StatusReply &out);

}  // namespace dynamixel2
