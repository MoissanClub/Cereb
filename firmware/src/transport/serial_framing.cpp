#include "serial_framing.h"

namespace {
uint16_t checksumOver(const uint8_t *bytes, size_t len) {
  uint16_t sum = 0;
  for (size_t i = 0; i < len; i++) sum = static_cast<uint16_t>(sum + bytes[i]);
  return sum;
}
}  // namespace

void writeFrame(Stream &out, uint8_t msg_type, uint8_t node_index, const uint8_t *payload,
                 uint16_t payload_len) {
  uint8_t header[kFrameHeaderLen] = {
      kFrameMagic0, kFrameMagic1, msg_type, node_index,
      static_cast<uint8_t>(payload_len & 0xFF), static_cast<uint8_t>(payload_len >> 8)};

  uint16_t checksum = checksumOver(&header[2], kFrameHeaderLen - 2);  // msg_type..len, no magic
  checksum = static_cast<uint16_t>(checksum + checksumOver(payload, payload_len));

  out.write(header, kFrameHeaderLen);
  if (payload_len > 0) out.write(payload, payload_len);
  uint8_t checksum_bytes[kFrameChecksumLen] = {static_cast<uint8_t>(checksum & 0xFF),
                                                static_cast<uint8_t>(checksum >> 8)};
  out.write(checksum_bytes, kFrameChecksumLen);
}

size_t encodeFrame(uint8_t *out, size_t capacity, uint8_t msg_type, uint8_t node_index,
                   const uint8_t *payload, uint16_t payload_len) {
  size_t total = kFrameHeaderLen + payload_len + kFrameChecksumLen;
  if (total > capacity) return 0;
  out[0] = kFrameMagic0;
  out[1] = kFrameMagic1;
  out[2] = msg_type;
  out[3] = node_index;
  out[4] = static_cast<uint8_t>(payload_len & 0xFF);
  out[5] = static_cast<uint8_t>(payload_len >> 8);
  if (payload_len > 0) memcpy(out + kFrameHeaderLen, payload, payload_len);
  uint16_t checksum = checksumOver(out + 2, kFrameHeaderLen - 2 + payload_len);
  out[total - 2] = static_cast<uint8_t>(checksum & 0xFF);
  out[total - 1] = static_cast<uint8_t>(checksum >> 8);
  return total;
}

void FrameDecoder::resync() {
  state_ = State::kSyncMagic0;
  header_filled_ = 0;
  payload_filled_ = 0;
  checksum_filled_ = 0;
}

void FrameDecoder::tick() {
  // Only a stuck *mid-frame* parse needs rescuing -- sitting in kSyncMagic0 with nothing
  // arriving is the normal idle state, not stuck.
  if (state_ == State::kSyncMagic0) return;
  if (millis() - last_byte_ms_ < kStaleFrameTimeoutMs) return;
  resync();
}

bool FrameDecoder::update(uint8_t byte) {
  last_byte_ms_ = millis();
  switch (state_) {
    case State::kSyncMagic0:
      if (byte == kFrameMagic0) state_ = State::kSyncMagic1;
      return false;

    case State::kSyncMagic1:
      if (byte == kFrameMagic1) {
        state_ = State::kHeader;
        header_filled_ = 0;
      } else if (byte != kFrameMagic0) {
        state_ = State::kSyncMagic0;
      }
      // else: byte == kFrameMagic0 again -- stay here, it might be the real start of magic
      return false;

    case State::kHeader: {
      header_buf_[header_filled_++] = byte;
      if (header_filled_ < kFrameHeaderLen - 2) return false;  // still collecting type/index/len
      msg_type_ = header_buf_[0];
      node_index_ = header_buf_[1];
      payload_len_ = static_cast<uint16_t>(header_buf_[2] | (header_buf_[3] << 8));
      if (payload_len_ > kMaxFramePayload) {
        resync();  // implausible length -- this wasn't a real frame start
        return false;
      }
      payload_filled_ = 0;
      state_ = payload_len_ > 0 ? State::kPayload : State::kChecksum;
      return false;
    }

    case State::kPayload:
      payload_[payload_filled_++] = byte;
      if (payload_filled_ < payload_len_) return false;
      state_ = State::kChecksum;
      checksum_filled_ = 0;
      return false;

    case State::kChecksum: {
      checksum_buf_[checksum_filled_++] = byte;
      if (checksum_filled_ < kFrameChecksumLen) return false;

      uint16_t received = static_cast<uint16_t>(checksum_buf_[0] | (checksum_buf_[1] << 8));
      uint8_t header_for_checksum[4] = {msg_type_, node_index_,
                                         static_cast<uint8_t>(payload_len_ & 0xFF),
                                         static_cast<uint8_t>(payload_len_ >> 8)};
      uint16_t computed = checksumOver(header_for_checksum, sizeof(header_for_checksum));
      computed = static_cast<uint16_t>(computed + checksumOver(payload_, payload_len_));

      resync();  // always re-arm for the next frame, whether this one validated or not
      return received == computed;
    }
  }
  return false;  // unreachable, silences a compiler warning on some toolchains
}
