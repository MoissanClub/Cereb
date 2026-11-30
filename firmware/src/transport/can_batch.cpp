#include "can_batch.h"

namespace can_batch {

namespace {
constexpr uint8_t kInfoLenMask = 0x0F;
constexpr uint8_t kInfoExtended = 0x10;
constexpr uint8_t kInfoRemote = 0x20;
}  // namespace

size_t recordLength(const CanFrame &frame, bool timestamps) {
  return 1 + (frame.extended ? 4 : 2) + (timestamps ? 2 : 0) + (frame.rtr ? 0 : frame.len);
}

void Writer::begin(uint8_t *buf, uint16_t seq, bool timestamps) {
  buf_ = buf;
  timestamps_ = timestamps;
  buf_[kHeaderLen] = static_cast<uint8_t>(seq);
  buf_[kHeaderLen + 1] = static_cast<uint8_t>(seq >> 8);
  buf_[kHeaderLen + 2] = 0;
  buf_[kHeaderLen + 3] = timestamps ? kFlagTimestamps : 0;
  len_ = kFixedLen;
}

bool Writer::add(const CanFrame &frame, uint16_t timestamp_ms) {
  uint8_t len = frame.len > 8 ? 8 : frame.len;
  CanFrame f = frame;
  f.len = len;
  if (!buf_ || len_ + recordLength(f, timestamps_) > kMaxPacket || count() == 255) return false;
  uint8_t *p = buf_ + len_;
  *p++ = static_cast<uint8_t>(len | (frame.extended ? kInfoExtended : 0) | (frame.rtr ? kInfoRemote : 0));
  for (int i = 0; i < (frame.extended ? 4 : 2); i++) *p++ = static_cast<uint8_t>(frame.id >> (8 * i));
  if (timestamps_) {
    *p++ = static_cast<uint8_t>(timestamp_ms);
    *p++ = static_cast<uint8_t>(timestamp_ms >> 8);
  }
  if (!frame.rtr) {
    for (uint8_t i = 0; i < len; i++) *p++ = frame.data[i];
  }
  len_ = static_cast<size_t>(p - buf_);
  buf_[kHeaderLen + 2]++;
  return true;
}

Reader::Reader(const uint8_t *pkt, size_t len) : pkt_(pkt), len_(len) {
  if (len < kFixedLen) return;
  valid_ = true;
  seq_ = static_cast<uint16_t>(pkt[kHeaderLen] | (pkt[kHeaderLen + 1] << 8));
  count_ = pkt[kHeaderLen + 2];
  timestamps_ = pkt[kHeaderLen + 3] & kFlagTimestamps;
}

bool Reader::next(CanFrame &frame, uint16_t &timestamp_ms) {
  if (!valid_ || read_ >= count_ || pos_ >= len_) return false;
  uint8_t info = pkt_[pos_];
  CanFrame f;
  f.len = info & kInfoLenMask;
  f.extended = info & kInfoExtended;
  f.rtr = info & kInfoRemote;
  if (f.len > 8 || pos_ + recordLength(f, timestamps_) > len_) {
    read_ = count_;
    return false;
  }
  const uint8_t *p = pkt_ + pos_ + 1;
  int id_len = f.extended ? 4 : 2;
  for (int i = 0; i < id_len; i++) f.id |= static_cast<uint32_t>(*p++) << (8 * i);
  f.id &= f.extended ? 0x1FFFFFFF : 0x7FF;
  timestamp_ms = 0;
  if (timestamps_) {
    timestamp_ms = static_cast<uint16_t>(p[0] | (p[1] << 8));
    p += 2;
  }
  if (!f.rtr) {
    for (uint8_t i = 0; i < f.len; i++) f.data[i] = *p++;
  }
  pos_ += recordLength(f, timestamps_);
  read_++;
  frame = f;
  return true;
}

}  // namespace can_batch
