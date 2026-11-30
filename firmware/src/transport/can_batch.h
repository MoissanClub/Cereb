// Project Cereb -- CAN frames in batches for wireless CAN (docs/wireless-can.md, section 2): the
// records of config.h's HubCanFramesPacket. The node packs the frames it receives from the bus
// and unpacks the PC's; host/cereb/hub_serial.py does the same on the PC.
//
// Deliberately dependency-free (no Arduino.h) so firmware/test/run_native.sh checks it on the
// host. A packet is: PacketHeader (7 bytes, the sender's), seq (2, little-endian), count, flags,
// then the records. A record: an info byte (bits 0-3 length, bit 4 extended ID, bit 5 remote),
// the ID (2 bytes standard, 4 extended, little-endian), the timestamp (2 bytes, ms 0-59999) when
// flags has kFlagTimestamps, and the data (none for a remote frame).
#pragma once

#include <cstddef>
#include <cstdint>

#include "../motor/can_frame.h"

namespace can_batch {

constexpr size_t kHeaderLen = 7;  // sizeof(PacketHeader)
constexpr size_t kFixedLen = kHeaderLen + 4;
constexpr size_t kMaxPacket = 250;
constexpr uint8_t kFlagTimestamps = 0x01;
// The longest record: info + extended ID + timestamp + 8 bytes.
constexpr size_t kMaxRecord = 1 + 4 + 2 + 8;

size_t recordLength(const CanFrame &frame, bool timestamps);

// Packs frames into `buf` (kMaxPacket bytes). The header bytes are left for the caller.
class Writer {
 public:
  void begin(uint8_t *buf, uint16_t seq, bool timestamps);
  // False (and nothing written) when the frame doesn't fit.
  bool add(const CanFrame &frame, uint16_t timestamp_ms = 0);
  // True when no frame of any kind would fit any more.
  bool full() const { return len_ + kMaxRecord > kMaxPacket; }
  uint8_t count() const { return buf_ ? buf_[kHeaderLen + 2] : 0; }
  size_t length() const { return len_; }

 private:
  uint8_t *buf_ = nullptr;
  size_t len_ = 0;
  bool timestamps_ = false;
};

// Reads a received packet's frames. valid() is false for a packet too short for its header.
class Reader {
 public:
  Reader(const uint8_t *pkt, size_t len);
  bool valid() const { return valid_; }
  uint16_t seq() const { return seq_; }
  uint8_t count() const { return count_; }
  bool timestamps() const { return timestamps_; }
  // The next frame; false at the end, or at a record that runs past the packet or is malformed
  // (length over 8) -- the rest of the packet is then ignored.
  bool next(CanFrame &frame, uint16_t &timestamp_ms);

 private:
  const uint8_t *pkt_;
  size_t len_, pos_ = kFixedLen;
  bool valid_ = false, timestamps_ = false;
  uint16_t seq_ = 0;
  uint8_t count_ = 0, read_ = 0;
};

}  // namespace can_batch
