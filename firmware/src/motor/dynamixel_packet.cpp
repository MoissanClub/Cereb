#include "dynamixel_packet.h"

namespace dynamixel2 {

namespace {
constexpr size_t kFixedPrefix = 8;  // header(4) + id(1) + length(2) + instruction/error(1)
}  // namespace

uint16_t crc16(uint16_t crc_accum, const uint8_t *data, size_t len) {
  // Bit-wise equivalent of Robotis' published 256-entry update_crc() table (poly 0x8005,
  // MSB-first/direct, no reflection, no final XOR) -- see header comment for why this form,
  // specifically, was chosen (and what was tried and ruled out first).
  for (size_t i = 0; i < len; i++) {
    crc_accum = static_cast<uint16_t>(crc_accum ^ (static_cast<uint16_t>(data[i]) << 8));
    for (int bit = 0; bit < 8; bit++) {
      if (crc_accum & 0x8000) {
        crc_accum = static_cast<uint16_t>((crc_accum << 1) ^ 0x8005);
      } else {
        crc_accum = static_cast<uint16_t>(crc_accum << 1);
      }
    }
  }
  return crc_accum;
}

size_t stuff(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_capacity) {
  size_t out_len = 0;
  for (size_t i = 0; i < in_len; i++) {
    if (out_len >= out_capacity) return 0;
    out[out_len++] = in[i];
    if (i >= 2 && in[i - 2] == 0xFF && in[i - 1] == 0xFF && in[i] == 0xFD) {
      if (out_len >= out_capacity) return 0;
      out[out_len++] = 0xFD;
    }
  }
  return out_len;
}

size_t destuff(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_capacity) {
  size_t out_len = 0;
  size_t i = 0;
  while (i < in_len) {
    if (out_len >= out_capacity) return 0;
    out[out_len++] = in[i];
    if (out_len >= 3 && out[out_len - 3] == 0xFF && out[out_len - 2] == 0xFF &&
        out[out_len - 1] == 0xFD && i + 1 < in_len && in[i + 1] == 0xFD) {
      i += 2;  // original byte just written, plus the stuffing byte that follows it
      continue;
    }
    i += 1;
  }
  return out_len;
}

size_t buildInstructionPacket(uint8_t id, uint8_t instruction, const uint8_t *params,
                               size_t param_len, uint8_t *out, size_t out_capacity) {
  if (out_capacity < kFixedPrefix + 2) return 0;

  uint8_t *param_dst = out + kFixedPrefix;
  const size_t param_dst_capacity = out_capacity - kFixedPrefix - 2;  // reserve CRC's 2 bytes
  size_t stuffed_len = 0;
  if (param_len > 0) {
    stuffed_len = stuff(params, param_len, param_dst, param_dst_capacity);
    if (stuffed_len == 0) return 0;
  }

  const size_t crc_offset = kFixedPrefix + stuffed_len;
  if (crc_offset + 2 > out_capacity) return 0;

  out[0] = kHeader[0];
  out[1] = kHeader[1];
  out[2] = kHeader[2];
  out[3] = kHeader[3];
  out[4] = id;
  const uint16_t length_field = static_cast<uint16_t>(1 + stuffed_len + 2);
  out[5] = static_cast<uint8_t>(length_field & 0xFF);
  out[6] = static_cast<uint8_t>((length_field >> 8) & 0xFF);
  out[7] = instruction;
  // out[8 .. 8+stuffed_len-1] already holds the (possibly stuffed) params, written above.

  const uint16_t crc = crc16(0, out, crc_offset);
  out[crc_offset] = static_cast<uint8_t>(crc & 0xFF);
  out[crc_offset + 1] = static_cast<uint8_t>((crc >> 8) & 0xFF);
  return crc_offset + 2;
}

bool parseStatusPacket(const uint8_t *buf, size_t len, uint8_t *scratch, size_t scratch_capacity,
                       StatusReply &out) {
  // Status packet: header(4) id(1) length(2) instruction(1, always 0x55) error(1) params crc(2).
  // An earlier version had no instruction byte (it read 0x55 as the error and the real error as
  // the first param) and was only ever tested against packets built the same wrong way; real
  // servos (LEAP Hand XC330s) exposed it -- every read looked like a missing reply.
  constexpr size_t kStatusPrefix = 9;
  if (len < kStatusPrefix + 2) return false;
  if (buf[0] != kHeader[0] || buf[1] != kHeader[1] || buf[2] != kHeader[2] || buf[3] != kHeader[3]) {
    return false;
  }
  if (buf[7] != kStatusInstruction) return false;

  const uint16_t length_field =
      static_cast<uint16_t>(buf[5]) | static_cast<uint16_t>(static_cast<uint16_t>(buf[6]) << 8);
  if (length_field < 4) return false;  // must cover instruction(1) + error(1) + crc(2)
  const size_t stuffed_param_len = static_cast<size_t>(length_field) - 4;
  const size_t expected_total = kStatusPrefix + stuffed_param_len + 2;
  if (len != expected_total) return false;

  const uint16_t computed_crc = crc16(0, buf, kStatusPrefix + stuffed_param_len);
  const uint16_t received_crc = static_cast<uint16_t>(buf[expected_total - 2]) |
                                 static_cast<uint16_t>(static_cast<uint16_t>(buf[expected_total - 1]) << 8);
  if (computed_crc != received_crc) return false;

  out.id = buf[4];
  out.error = buf[8];

  if (stuffed_param_len == 0) {
    out.params = nullptr;
    out.param_len = 0;
    return true;
  }
  const size_t destuffed_len = destuff(&buf[9], stuffed_param_len, scratch, scratch_capacity);
  if (destuffed_len == 0) return false;
  out.params = scratch;
  out.param_len = destuffed_len;
  return true;
}

size_t buildSyncWritePacket(uint16_t addr, uint16_t data_len, const uint8_t *ids,
                            const int32_t *values, size_t count, uint8_t *out, size_t out_capacity) {
  constexpr size_t kMaxParams = 4 + 32 * 5;  // up to 32 motors x 4-byte values
  if (data_len > 4 || 4 + count * (1 + data_len) > kMaxParams) return 0;
  uint8_t params[kMaxParams];
  size_t n = 0;
  params[n++] = static_cast<uint8_t>(addr & 0xFF);
  params[n++] = static_cast<uint8_t>(addr >> 8);
  params[n++] = static_cast<uint8_t>(data_len & 0xFF);
  params[n++] = static_cast<uint8_t>(data_len >> 8);
  for (size_t i = 0; i < count; i++) {
    params[n++] = ids[i];
    uint32_t v = static_cast<uint32_t>(values[i]);
    for (uint16_t b = 0; b < data_len; b++) params[n++] = static_cast<uint8_t>((v >> (8 * b)) & 0xFF);
  }
  return buildInstructionPacket(0xFE, 0x83, params, n, out, out_capacity);
}

}  // namespace dynamixel2
