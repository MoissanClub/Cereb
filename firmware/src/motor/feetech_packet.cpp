#include "feetech_packet.h"

namespace feetech {

uint8_t checksum(const uint8_t *data, size_t len) {
  uint32_t sum = 0;
  for (size_t i = 0; i < len; i++) sum += data[i];
  return static_cast<uint8_t>(~sum);
}

size_t buildInstructionPacket(uint8_t id, uint8_t instruction, const uint8_t *params,
                               size_t param_len, uint8_t *out, size_t out_capacity) {
  const size_t total_len = 6 + param_len;  // header(2)+id(1)+length(1)+instr(1)+params+csum(1)
  if (out_capacity < total_len) return 0;

  const uint8_t length_field = static_cast<uint8_t>(param_len + 2);  // instr(1) + checksum(1)

  out[0] = kHeader0;
  out[1] = kHeader1;
  out[2] = id;
  out[3] = length_field;
  out[4] = instruction;
  for (size_t i = 0; i < param_len; i++) out[5 + i] = params[i];

  // Checksum covers id, length, instruction, params -- everything after the header, before
  // the checksum byte itself.
  out[5 + param_len] = checksum(&out[2], 3 + param_len);
  return total_len;
}

bool parseStatusPacket(const uint8_t *buf, size_t len, StatusReply &out) {
  if (len < 6) return false;
  if (buf[0] != kHeader0 || buf[1] != kHeader1) return false;

  const uint8_t length_field = buf[3];
  if (length_field < 2) return false;  // must at least cover error(1) + checksum(1)
  const size_t param_len = static_cast<size_t>(length_field) - 2;
  const size_t expected_total = 6 + param_len;
  if (len != expected_total) return false;

  const uint8_t computed = checksum(&buf[2], 3 + param_len);
  if (computed != buf[expected_total - 1]) return false;

  out.id = buf[2];
  out.error = buf[4];
  out.params = &buf[5];
  out.param_len = param_len;
  return true;
}

size_t buildSyncReadPacket(uint8_t addr, uint8_t data_len, const uint8_t *ids, size_t count,
                           uint8_t *out, size_t out_capacity) {
  uint8_t params[2 + 32];
  if (count > 32) return 0;
  params[0] = addr;
  params[1] = data_len;
  for (size_t i = 0; i < count; i++) params[2 + i] = ids[i];
  return buildInstructionPacket(kBroadcastId, kSyncRead, params, 2 + count, out, out_capacity);
}

size_t buildSyncWritePacket(uint8_t addr, uint8_t data_len, const uint8_t *ids,
                            const uint16_t *values, size_t count, uint8_t *out, size_t out_capacity) {
  uint8_t params[2 + 32 * 3];
  if (count > 32 || data_len < 1 || data_len > 2) return 0;
  size_t n = 0;
  params[n++] = addr;
  params[n++] = data_len;
  for (size_t i = 0; i < count; i++) {
    params[n++] = ids[i];
    params[n++] = static_cast<uint8_t>(values[i] & 0xFF);
    if (data_len == 2) params[n++] = static_cast<uint8_t>(values[i] >> 8);
  }
  return buildInstructionPacket(kBroadcastId, kSyncWrite, params, n, out, out_capacity);
}

bool parseSyncReadReplies(const uint8_t *buf, size_t len, const uint8_t *ids, size_t count,
                          uint8_t data_len, const uint8_t **out_data, uint8_t *error_bits) {
  const size_t each = 6 + data_len;
  if (len < each * count) return false;
  uint8_t errors = 0;
  for (size_t i = 0; i < count; i++) {
    StatusReply reply;
    if (!parseStatusPacket(buf + i * each, each, reply)) return false;
    if (reply.id != ids[i] || reply.param_len != data_len) return false;
    errors |= reply.error;
    out_data[i] = reply.params;
  }
  if (error_bits) *error_bits |= errors;
  return true;
}

int32_t decodeSignMagnitude(uint16_t raw, uint8_t sign_bit) {
  const uint16_t magnitude = raw & static_cast<uint16_t>((1u << sign_bit) - 1);
  return (raw >> sign_bit) & 1 ? -static_cast<int32_t>(magnitude) : static_cast<int32_t>(magnitude);
}

uint16_t encodeSignMagnitude(int32_t value, uint8_t sign_bit) {
  const uint32_t max_magnitude = (1u << sign_bit) - 1;
  uint32_t magnitude = static_cast<uint32_t>(value < 0 ? -value : value);
  if (magnitude > max_magnitude) magnitude = max_magnitude;
  return static_cast<uint16_t>(value < 0 ? (magnitude | (1u << sign_bit)) : magnitude);
}

}  // namespace feetech
