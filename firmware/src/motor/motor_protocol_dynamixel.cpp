// Dynamixel Protocol 2.0 over the shared half-duplex bus (docs/architecture.md §6.3). Packet
// framing/CRC/byte-stuffing logic lives in dynamixel_packet.h/.cpp (hardware-independent,
// natively tested -- see host/protocol_tests/test_packets.cpp); this file is just the register
// map plus HalfDuplexBus transactions. The packet code and HalfDuplexBus are validated on a real
// LEAP Hand (XC330s, 4Mbaud) through the since-removed controller mode; this class's own register map is not
// (paired mode with a LEAP Hand hasn't been run yet, docs/history/bring-up-notes.md §7).
//
// Register addresses match the TODOs this file replaced (sourced from the common X-series
// control table) -- NOT cross-checked against the official Dynamixel e-Manual, so treat these
// as a best-effort starting point to verify once hardware/datasheet access allows, not an
// authoritative transcription.
//
// Known, deliberately-unresolved unit mismatch: MotorProtocol::setTorqueLimit()'s own
// documented convention is "0-1000 range, Feetech/Dynamixel convention" -- true for Feetech's
// Torque_Limit (a genuine 0-1000 per-mille register), but Dynamixel's analogous register
// (Goal_Current) is in raw current-control units (motor-specific mA-per-count), not 0-1000.
// Converting correctly needs a per-motor max-current constant this project doesn't have a
// field for yet. This file passes `limit` straight through unconverted rather than guessing a
// scaling factor -- flagged here instead of silently shipping a wrong-but-plausible-looking
// conversion; revisit once real hardware (and a reason to pick a specific scaling) exists.
#include "motor_protocol_dynamixel.h"

#include "dynamixel_packet.h"
#include "half_duplex_bus.h"

namespace {
constexpr uint16_t kAddrTorqueEnable    = 64;   // 1 byte
constexpr uint16_t kAddrGoalCurrent     = 102;  // 2 bytes, little-endian -- see file header note
constexpr uint16_t kAddrGoalPosition    = 116;  // 4 bytes, little-endian, signed
constexpr uint16_t kAddrPresentCurrent  = 126;  // 2 bytes -- read together with
                                                // Present_Velocity below (contiguous addresses)
constexpr uint16_t kAddrPresentVelocity = 128;  // 4 bytes, signed
constexpr uint16_t kAddrPresentPosition = 132;  // 4 bytes, signed

// See motor_protocol_feetech.cpp's identical constant for why 10ms -- same reasoning, no
// Dynamixel-specific timing measured either.
constexpr uint32_t kResponseTimeoutUs = 10000;

HalfDuplexBus g_bus;

bool transactAndParse(uint8_t id, uint8_t instruction, const uint8_t *params, size_t param_len,
                       size_t expected_reply_param_len, dynamixel2::StatusReply &out_reply,
                       uint8_t *reply_buf, size_t reply_buf_capacity, uint8_t *scratch,
                       size_t scratch_capacity) {
  uint8_t request[24];
  size_t request_len = dynamixel2::buildInstructionPacket(id, instruction, params, param_len,
                                                           request, sizeof(request));
  if (request_len == 0) return false;

  // Status replies use the same header+id+length+error+params+crc shape as instruction
  // packets, with no byte-stuffing possible on a zero- or small-param reply from this
  // project's own register set -- but size reply_buf generously and let buildInstructionPacket
  // / parseStatusPacket reject anything that doesn't fit rather than assuming no stuffing ever.
  // header(4) id length(2) instruction(0x55) error, params, crc(2)
  const size_t response_len = 9 + expected_reply_param_len + 2;
  if (response_len > reply_buf_capacity) return false;

  if (!g_bus.transact(request, request_len, reply_buf, response_len, kResponseTimeoutUs)) {
    return false;
  }
  return dynamixel2::parseStatusPacket(reply_buf, response_len, scratch, scratch_capacity,
                                       out_reply) &&
         out_reply.id == id;
}

// Little-endian param helpers -- Dynamixel READ params are [addr_lo, addr_hi, len_lo, len_hi].
void appendReadParams(uint8_t *params, uint16_t addr, uint16_t length) {
  params[0] = static_cast<uint8_t>(addr & 0xFF);
  params[1] = static_cast<uint8_t>((addr >> 8) & 0xFF);
  params[2] = static_cast<uint8_t>(length & 0xFF);
  params[3] = static_cast<uint8_t>((length >> 8) & 0xFF);
}
}  // namespace

bool DynamixelP2Protocol::begin(uint32_t baud_rate) {
  return g_bus.begin(baud_rate);
}

bool DynamixelP2Protocol::ping(uint8_t motor_id) {
  uint8_t reply_buf[16];
  uint8_t scratch[16];
  dynamixel2::StatusReply reply;
  return transactAndParse(motor_id, dynamixel2::kPing, nullptr, 0, 0, reply, reply_buf,
                           sizeof(reply_buf), scratch, sizeof(scratch));
}

bool DynamixelP2Protocol::readPosition(uint8_t motor_id, int16_t &out_position) {
  uint8_t params[4];
  appendReadParams(params, kAddrPresentPosition, 4);
  uint8_t reply_buf[18];
  uint8_t scratch[16];
  dynamixel2::StatusReply reply;
  if (!transactAndParse(motor_id, dynamixel2::kRead, params, sizeof(params), 4, reply, reply_buf,
                        sizeof(reply_buf), scratch, sizeof(scratch))) {
    out_position = 0;
    return false;
  }
  int32_t raw = static_cast<int32_t>(reply.params[0] | (reply.params[1] << 8) |
                                     (reply.params[2] << 16) | (reply.params[3] << 24));
  out_position = static_cast<int16_t>(raw);  // narrowing, see motor_bus.h's int16_t convention
  return true;
}

bool DynamixelP2Protocol::writePosition(uint8_t motor_id, int16_t position) {
  int32_t value = position;
  uint8_t params[] = {
      static_cast<uint8_t>(kAddrGoalPosition & 0xFF), static_cast<uint8_t>((kAddrGoalPosition >> 8) & 0xFF),
      static_cast<uint8_t>(value & 0xFF),        static_cast<uint8_t>((value >> 8) & 0xFF),
      static_cast<uint8_t>((value >> 16) & 0xFF), static_cast<uint8_t>((value >> 24) & 0xFF)};
  uint8_t reply_buf[16];
  uint8_t scratch[16];
  dynamixel2::StatusReply reply;
  return transactAndParse(motor_id, dynamixel2::kWrite, params, sizeof(params), 0, reply,
                           reply_buf, sizeof(reply_buf), scratch, sizeof(scratch));
}

bool DynamixelP2Protocol::setTorqueEnabled(uint8_t motor_id, bool enable) {
  uint8_t params[] = {static_cast<uint8_t>(kAddrTorqueEnable & 0xFF),
                      static_cast<uint8_t>((kAddrTorqueEnable >> 8) & 0xFF),
                      static_cast<uint8_t>(enable ? 1 : 0)};
  uint8_t reply_buf[16];
  uint8_t scratch[16];
  dynamixel2::StatusReply reply;
  return transactAndParse(motor_id, dynamixel2::kWrite, params, sizeof(params), 0, reply,
                           reply_buf, sizeof(reply_buf), scratch, sizeof(scratch));
}

bool DynamixelP2Protocol::readLoad(uint8_t motor_id, uint16_t &out_load, uint16_t &out_speed) {
  // One READ spanning Present_Current(126)+Present_Velocity(128), 6 bytes, instead of two
  // round trips (the two registers are contiguous).
  uint8_t params[4];
  appendReadParams(params, kAddrPresentCurrent, 6);
  uint8_t reply_buf[20];
  uint8_t scratch[16];
  dynamixel2::StatusReply reply;
  if (!transactAndParse(motor_id, dynamixel2::kRead, params, sizeof(params), 6, reply, reply_buf,
                        sizeof(reply_buf), scratch, sizeof(scratch))) {
    out_load = 0;
    out_speed = 0;
    return false;
  }
  out_load = static_cast<uint16_t>(reply.params[0] | (reply.params[1] << 8));
  int32_t velocity = static_cast<int32_t>(reply.params[2] | (reply.params[3] << 8) |
                                          (reply.params[4] << 16) | (reply.params[5] << 24));
  out_speed = static_cast<uint16_t>(velocity);  // narrowing, see motor_bus.h's uint16_t convention
  return true;
}

bool DynamixelP2Protocol::setTorqueLimit(uint8_t motor_id, uint16_t limit) {
  // See file header note: passed through unconverted, not a validated 0-1000-to-raw-current
  // scaling.
  uint8_t params[] = {static_cast<uint8_t>(kAddrGoalCurrent & 0xFF),
                      static_cast<uint8_t>((kAddrGoalCurrent >> 8) & 0xFF),
                      static_cast<uint8_t>(limit & 0xFF), static_cast<uint8_t>((limit >> 8) & 0xFF)};
  uint8_t reply_buf[16];
  uint8_t scratch[16];
  dynamixel2::StatusReply reply;
  return transactAndParse(motor_id, dynamixel2::kWrite, params, sizeof(params), 0, reply,
                           reply_buf, sizeof(reply_buf), scratch, sizeof(scratch));
}
