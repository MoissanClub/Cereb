// Feetech STS binary protocol over the shared half-duplex bus (docs/architecture.md §6.3).
// Packet framing/checksum logic lives in feetech_packet.h/.cpp (hardware-independent,
// natively tested -- see host/protocol_tests/test_packets.cpp); this file is just the
// register map plus HalfDuplexBus transactions, neither of which has been exercised against a
// real STS3215 yet (Phase 2 blocked on the AHC126 buffer IC, docs/history/bring-up-notes.md §7).
//
// Register addresses match the TODOs this file replaced (sourced from the common STS3215
// memory table) -- NOT cross-checked against the official Feetech memory-table document, so
// treat these as a best-effort starting point to verify once hardware/datasheet access allows,
// not an authoritative transcription.
#include "motor_protocol_feetech.h"

#include "feetech_packet.h"
#include "half_duplex_bus.h"

namespace {
constexpr uint8_t  kAddrTorqueEnable   = 40;  // 1 byte
constexpr uint8_t  kAddrGoalPosition   = 42;  // 2 bytes, little-endian
constexpr uint8_t  kAddrTorqueLimit    = 48;  // 2 bytes, little-endian
constexpr uint8_t  kAddrPresentSpeed   = 58;  // 2 bytes -- read together with Present_Load
                                              // below in one transaction (contiguous addresses)
constexpr uint8_t  kAddrPresentLoad    = 60;  // 2 bytes
constexpr uint8_t  kAddrPresentPosition = 56; // 2 bytes

// Both the DIR-toggle bus turnaround and the servo's own processing time are unmeasured
// against real hardware -- 10ms is a generous placeholder (STS3215's own documented response
// delay is on the order of a few hundred microseconds), picked to fail safe (a real non-
// responding motor reads as "false" well within one control-loop tick) rather than to be
// tight. Revisit once real timing is measurable.
constexpr uint32_t kResponseTimeoutUs = 10000;

HalfDuplexBus g_bus;

bool transactAndParse(uint8_t id, uint8_t instruction, const uint8_t *params, size_t param_len,
                       size_t expected_reply_param_len, feetech::StatusReply &out_reply,
                       uint8_t *reply_buf, size_t reply_buf_capacity) {
  uint8_t request[16];
  size_t request_len =
      feetech::buildInstructionPacket(id, instruction, params, param_len, request, sizeof(request));
  if (request_len == 0) return false;

  const size_t response_len = feetech::statusPacketLength(expected_reply_param_len);
  if (response_len > reply_buf_capacity) return false;

  if (!g_bus.transact(request, request_len, reply_buf, response_len, kResponseTimeoutUs)) {
    return false;
  }
  return feetech::parseStatusPacket(reply_buf, response_len, out_reply) && out_reply.id == id;
}
}  // namespace

bool FeetechSTSProtocol::begin(uint32_t baud_rate) {
  return g_bus.begin(baud_rate);
}

bool FeetechSTSProtocol::ping(uint8_t motor_id) {
  uint8_t reply_buf[8];
  feetech::StatusReply reply;
  return transactAndParse(motor_id, feetech::kPing, nullptr, 0, 0, reply, reply_buf,
                           sizeof(reply_buf));
}

bool FeetechSTSProtocol::readPosition(uint8_t motor_id, int16_t &out_position) {
  uint8_t params[] = {kAddrPresentPosition, 2};
  uint8_t reply_buf[10];
  feetech::StatusReply reply;
  if (!transactAndParse(motor_id, feetech::kRead, params, sizeof(params), 2, reply, reply_buf,
                        sizeof(reply_buf))) {
    out_position = 0;
    return false;
  }
  out_position = static_cast<int16_t>(reply.params[0] | (reply.params[1] << 8));
  return true;
}

bool FeetechSTSProtocol::writePosition(uint8_t motor_id, int16_t position) {
  uint8_t params[] = {kAddrGoalPosition, static_cast<uint8_t>(position & 0xFF),
                      static_cast<uint8_t>((position >> 8) & 0xFF)};
  uint8_t reply_buf[8];
  feetech::StatusReply reply;
  return transactAndParse(motor_id, feetech::kWrite, params, sizeof(params), 0, reply, reply_buf,
                           sizeof(reply_buf));
}

bool FeetechSTSProtocol::setTorqueEnabled(uint8_t motor_id, bool enable) {
  uint8_t params[] = {kAddrTorqueEnable, static_cast<uint8_t>(enable ? 1 : 0)};
  uint8_t reply_buf[8];
  feetech::StatusReply reply;
  return transactAndParse(motor_id, feetech::kWrite, params, sizeof(params), 0, reply, reply_buf,
                           sizeof(reply_buf));
}

bool FeetechSTSProtocol::readLoad(uint8_t motor_id, uint16_t &out_load, uint16_t &out_speed) {
  // One READ spanning Present_Speed(58)+Present_Load(60), 4 bytes, instead of two round trips.
  uint8_t params[] = {kAddrPresentSpeed, 4};
  uint8_t reply_buf[12];
  feetech::StatusReply reply;
  if (!transactAndParse(motor_id, feetech::kRead, params, sizeof(params), 4, reply, reply_buf,
                        sizeof(reply_buf))) {
    out_load = 0;
    out_speed = 0;
    return false;
  }
  out_speed = static_cast<uint16_t>(reply.params[0] | (reply.params[1] << 8));
  out_load = static_cast<uint16_t>(reply.params[2] | (reply.params[3] << 8));
  return true;
}

bool FeetechSTSProtocol::setTorqueLimit(uint8_t motor_id, uint16_t limit) {
  uint8_t params[] = {kAddrTorqueLimit, static_cast<uint8_t>(limit & 0xFF),
                      static_cast<uint8_t>((limit >> 8) & 0xFF)};
  uint8_t reply_buf[8];
  feetech::StatusReply reply;
  return transactAndParse(motor_id, feetech::kWrite, params, sizeof(params), 0, reply, reply_buf,
                           sizeof(reply_buf));
}
