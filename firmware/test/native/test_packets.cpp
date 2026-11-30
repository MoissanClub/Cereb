// Native (host-compiled, no Arduino/ESP32 toolchain, no real hardware) test of
// firmware/src/feetech_packet.{h,cpp} and firmware/src/dynamixel_packet.{h,cpp} -- the parts
// of each motor protocol that are pure byte-level encode/decode logic, independent of the
// half-duplex UART I/O that actually needs real hardware to validate. See docs/architecture.md
// section 6.3/7 for what this test does and does not prove.
//
// Build and run: firmware/test/run_native.sh (or tools/check.sh, which runs every test).

#include <cstdio>
#include <cstring>

#include "dynamixel_packet.h"
#include "feetech_packet.h"

namespace {

int g_failures = 0;

void expect(bool cond, const char *what) {
  if (!cond) {
    std::printf("FAIL: %s\n", what);
    g_failures++;
  } else {
    std::printf("ok:   %s\n", what);
  }
}

void hexPrint(const char *label, const uint8_t *data, size_t len) {
  std::printf("  %s:", label);
  for (size_t i = 0; i < len; i++) std::printf(" %02X", data[i]);
  std::printf("\n");
}

// --- Feetech STS ---------------------------------------------------------------------------

uint8_t independentFeetechChecksum(const uint8_t *data, size_t len) {
  // Deliberately re-implemented from scratch here, separately from feetech_packet.cpp's
  // checksum(), as a cross-check -- both independently coding the documented formula
  // (sum then invert) agreeing is real evidence, even without an external golden vector.
  unsigned sum = 0;
  for (size_t i = 0; i < len; i++) sum += data[i];
  return static_cast<uint8_t>(0xFF - (sum & 0xFF));  // ~x == 0xFF - x for a uint8_t, bitwise same
}

void testFeetech() {
  std::printf("\n=== Feetech STS ===\n");

  // PING, id=1, no params.
  {
    uint8_t packet[16];
    size_t len = feetech::buildInstructionPacket(1, feetech::kPing, nullptr, 0, packet, sizeof(packet));
    hexPrint("PING packet", packet, len);
    expect(len == 6, "PING packet is 6 bytes (header+id+length+instr+checksum)");
    expect(packet[0] == 0xFF && packet[1] == 0xFF, "PING header is FF FF");
    expect(packet[2] == 1, "PING id field is 1");
    expect(packet[3] == 2, "PING length field is 2 (instr+checksum)");
    expect(packet[4] == feetech::kPing, "PING instruction byte is kPing");
    uint8_t expected_csum = independentFeetechChecksum(&packet[2], 3);
    expect(packet[5] == expected_csum, "PING checksum matches independent re-implementation");
  }

  // WRITE Goal_Position(addr 42), id=1, position=1234 (0x04D2), little-endian 2-byte param.
  {
    uint8_t params[] = {42, 0xD2, 0x04};
    uint8_t packet[16];
    size_t len = feetech::buildInstructionPacket(1, feetech::kWrite, params, sizeof(params),
                                                  packet, sizeof(packet));
    hexPrint("WRITE Goal_Position packet", packet, len);
    expect(len == 9, "WRITE packet is 9 bytes (6 + 3 params)");
    uint8_t expected_csum = independentFeetechChecksum(&packet[2], 3 + sizeof(params));
    expect(packet[8] == expected_csum, "WRITE checksum matches independent re-implementation");
  }

  // Round-trip a status (reply) packet: id=1, error=0, 2 param bytes (a fake Present_Position
  // reading of 0x1234), and confirm parseStatusPacket() recovers everything correctly and
  // rejects a corrupted copy.
  {
    uint8_t status[] = {0xFF, 0xFF, 0x01, 0x04, 0x00, 0x34, 0x12, 0x00};
    status[7] = independentFeetechChecksum(&status[2], 3 + 2);
    feetech::StatusReply reply;
    bool ok = feetech::parseStatusPacket(status, sizeof(status), reply);
    expect(ok, "status packet with correct checksum parses successfully");
    expect(ok && reply.id == 1, "status packet id recovered correctly");
    expect(ok && reply.error == 0, "status packet error recovered correctly");
    expect(ok && reply.param_len == 2, "status packet param_len recovered correctly");
    expect(ok && reply.params[0] == 0x34 && reply.params[1] == 0x12,
           "status packet param bytes recovered correctly");

    uint8_t corrupted[sizeof(status)];
    std::memcpy(corrupted, status, sizeof(status));
    corrupted[5] ^= 0x01;  // flip a bit in a param byte, checksum now stale
    feetech::StatusReply bad_reply;
    bool should_fail = feetech::parseStatusPacket(corrupted, sizeof(corrupted), bad_reply);
    expect(!should_fail, "status packet with corrupted payload is rejected by checksum check");
  }

  // SYNC_READ reply burst from ids 1 and 6, 2 data bytes each; id 6 flags overload (0x20), as an
  // STS3215 does in every reply while squeezing an object. Its data must still be used -- only
  // reported -- or the whole arm looks silent for as long as the grip lasts.
  {
    const uint8_t ids[] = {1, 6};
    uint8_t burst[16] = {0xFF, 0xFF, 0x01, 0x04, 0x00, 0x34, 0x12, 0x00,
                         0xFF, 0xFF, 0x06, 0x04, 0x20, 0xC8, 0x06, 0x00};
    burst[7] = independentFeetechChecksum(&burst[2], 5);
    burst[15] = independentFeetechChecksum(&burst[10], 5);
    const uint8_t *data[2];
    uint8_t errors = 0;
    bool ok = feetech::parseSyncReadReplies(burst, sizeof(burst), ids, 2, 2, data, &errors);
    expect(ok, "sync read reply with an overload-flagged servo still parses");
    expect(ok && errors == 0x20, "sync read reports the overload flag");
    expect(ok && data[1][0] == 0xC8 && data[1][1] == 0x06, "flagged servo's data recovered");

    uint8_t corrupted[sizeof(burst)];
    std::memcpy(corrupted, burst, sizeof(burst));
    corrupted[13] ^= 0x01;
    expect(!feetech::parseSyncReadReplies(corrupted, sizeof(corrupted), ids, 2, 2, data),
           "sync read reply with a corrupted packet is rejected");
    const uint8_t wrong_ids[] = {1, 5};
    expect(!feetech::parseSyncReadReplies(burst, sizeof(burst), wrong_ids, 2, 2, data),
           "sync read reply from an unexpected id is rejected");
  }
}

// --- Dynamixel Protocol 2.0 ------------------------------------------------------------------

void testDynamixel() {
  std::printf("\n=== Dynamixel Protocol 2.0 ===\n");

  // Published example from Robotis' own Protocol 2.0 documentation: a PING instruction packet
  // to ID 1 is FF FF FD 00 01 03 00 01 19 4E. This is the one real external check in this
  // suite (everything else here is internal-consistency / round-trip checking) -- if this
  // fails, the CRC algorithm choice (bit-wise form of update_crc(), poly 0xA001 reflected) is
  // wrong and needs reconsidering before trusting anything else in this file.
  {
    uint8_t packet[16];
    size_t len = dynamixel2::buildInstructionPacket(1, dynamixel2::kPing, nullptr, 0, packet,
                                                     sizeof(packet));
    hexPrint("PING packet", packet, len);
    const uint8_t expected[] = {0xFF, 0xFF, 0xFD, 0x00, 0x01, 0x03, 0x00, 0x01, 0x19, 0x4E};
    expect(len == sizeof(expected), "PING packet length matches Robotis' published example");
    bool bytes_match = len == sizeof(expected) && std::memcmp(packet, expected, len) == 0;
    expect(bytes_match, "PING packet bytes match Robotis' published example EXACTLY");
  }

  // Round-trip a WRITE instruction (Goal_Position=116, 4-byte little-endian value 1000), then
  // parse it back as if it were a status reply, confirming the CRC placement and recovery
  // logic agree with the builder.
  {
    uint8_t params[] = {116, 0, 0, 0, 0xE8, 0x03, 0, 0};  // addr(2 LE) + value(4 LE) = 1000
    uint8_t packet[32];
    size_t len = dynamixel2::buildInstructionPacket(1, dynamixel2::kWrite, params, sizeof(params),
                                                      packet, sizeof(packet));
    hexPrint("WRITE Goal_Position packet", packet, len);
    expect(len == 8 + sizeof(params) + 2, "WRITE packet length is header+id+length+instr+params+crc");

    // Build a status reply carrying the same params by hand -- header, id, length (instruction
    // + error + params + crc), instruction 0x55, error 0, params, CRC -- independently of
    // buildInstructionPacket().
    uint8_t status[32];
    const uint8_t prefix[] = {0xFF, 0xFF, 0xFD, 0x00, 0x01,
                              static_cast<uint8_t>(sizeof(params) + 4), 0x00, 0x55, 0x00};
    std::memcpy(status, prefix, sizeof(prefix));
    std::memcpy(status + sizeof(prefix), params, sizeof(params));
    len = sizeof(prefix) + sizeof(params) + 2;
    uint16_t crc = dynamixel2::crc16(0, status, len - 2);
    status[len - 2] = static_cast<uint8_t>(crc & 0xFF);
    status[len - 1] = static_cast<uint8_t>((crc >> 8) & 0xFF);

    dynamixel2::StatusReply reply;
    uint8_t scratch[32];
    bool ok = dynamixel2::parseStatusPacket(status, len, scratch, sizeof(scratch), reply);
    expect(ok, "status packet parses successfully");
    expect(ok && reply.id == 1, "status packet id recovered correctly");
    expect(ok && reply.error == 0, "status packet error recovered correctly");
    expect(ok && reply.param_len == sizeof(params), "status packet param_len recovered correctly");
    bool params_match = ok && reply.param_len == sizeof(params) &&
                         std::memcmp(reply.params, params, sizeof(params)) == 0;
    expect(params_match, "status packet params recovered correctly");

    uint8_t corrupted[32];
    std::memcpy(corrupted, status, len);
    corrupted[11] ^= 0x01;
    dynamixel2::StatusReply bad_reply;
    bool should_fail = dynamixel2::parseStatusPacket(corrupted, len, scratch, sizeof(scratch), bad_reply);
    expect(!should_fail, "status packet with corrupted payload is rejected by CRC check");
  }

  // Robotis' own published example: the status reply to a PING of ID 1 (model number 1030,
  // firmware 38), e-Manual "Protocol 2.0" Ping example. A real servo's bytes, not ours.
  {
    const uint8_t status[] = {0xFF, 0xFF, 0xFD, 0x00, 0x01, 0x07, 0x00, 0x55, 0x00,
                              0x06, 0x04, 0x26, 0x65, 0x5D};
    dynamixel2::StatusReply reply;
    uint8_t scratch[16];
    bool ok = dynamixel2::parseStatusPacket(status, sizeof(status), scratch, sizeof(scratch), reply);
    expect(ok, "Robotis example ping status packet parses (CRC 0x5D65)");
    expect(ok && reply.id == 1 && reply.error == 0 && reply.param_len == 3 &&
               reply.params[0] == 0x06 && reply.params[1] == 0x04 && reply.params[2] == 0x26,
           "Robotis example ping status: id 1, error 0, model 0x0406, firmware 0x26");
  }

  // Byte-stuffing (FF FF FD -> FF FF FD FD). Real payloads (small positions and currents) rarely
  // contain the pattern, so these synthetic cases are what checks it at all. The expected packets
  // come from host/cereb/tools/fake_dynamixel.py's packet(), an independent implementation.
  {
    const uint8_t payload[] = {0x01, 0xFF, 0xFF, 0xFD, 0x02};
    uint8_t stuffed[16];
    size_t stuffed_len = dynamixel2::stuff(payload, sizeof(payload), stuffed, sizeof(stuffed));
    hexPrint("stuffed payload", stuffed, stuffed_len);
    const uint8_t expected_stuffed[] = {0x01, 0xFF, 0xFF, 0xFD, 0xFD, 0x02};
    expect(stuffed_len == sizeof(expected_stuffed) &&
               std::memcmp(stuffed, expected_stuffed, stuffed_len) == 0,
           "FF FF FD gets a stuffing FD (FF FF FD FD)");

    uint8_t destuffed[16];
    size_t destuffed_len = dynamixel2::destuff(stuffed, stuffed_len, destuffed, sizeof(destuffed));
    expect(destuffed_len == sizeof(payload) && std::memcmp(destuffed, payload, sizeof(payload)) == 0,
           "destuffing recovers the exact original bytes");
  }
  {
    // Near misses are left alone: FF FD FD (the old, wrong pattern), FF FF FE, FD FF FF.
    const uint8_t payload[] = {0xFF, 0xFD, 0xFD, 0x00, 0xFF, 0xFF, 0xFE, 0xFD, 0xFF, 0xFF};
    uint8_t out[32];
    size_t n = dynamixel2::stuff(payload, sizeof(payload), out, sizeof(out));
    expect(n == sizeof(payload) && std::memcmp(out, payload, n) == 0,
           "no stuffing without FF FF FD (FF FD FD, FF FF FE, trailing FF FF)");
    uint8_t back[32];
    size_t m = dynamixel2::destuff(out, n, back, sizeof(back));
    expect(m == sizeof(payload) && std::memcmp(back, payload, m) == 0,
           "destuffing leaves unstuffed bytes alone");
  }
  {
    // Every FD after FF FF FD is stuffed once: FF FF FD FD (data) -> FF FF FD FD FD; and two
    // patterns in a row each get one.
    const uint8_t payload[] = {0xFF, 0xFF, 0xFD, 0xFD, 0xFF, 0xFF, 0xFD};
    const uint8_t expected[] = {0xFF, 0xFF, 0xFD, 0xFD, 0xFD, 0xFF, 0xFF, 0xFD, 0xFD};
    uint8_t out[32];
    size_t n = dynamixel2::stuff(payload, sizeof(payload), out, sizeof(out));
    hexPrint("stuffed twice", out, n);
    expect(n == sizeof(expected) && std::memcmp(out, expected, n) == 0,
           "data FD after FF FF FD, and two patterns, each stuffed once");
    uint8_t back[32];
    size_t m = dynamixel2::destuff(out, n, back, sizeof(back));
    expect(m == sizeof(payload) && std::memcmp(back, payload, m) == 0,
           "and destuff back to the original");
  }
  {
    // A sync write whose goal value is 0x00FDFFFF (little-endian FF FF FD 00): the Length field
    // and the CRC cover the stuffing byte.
    const uint8_t ids[] = {1};
    const int32_t values[] = {0x00FDFFFF};
    uint8_t pkt[64];
    size_t n = dynamixel2::buildSyncWritePacket(116, 4, ids, values, 1, pkt, sizeof(pkt));
    hexPrint("sync write, stuffed", pkt, n);
    const uint8_t expected[] = {0xFF, 0xFF, 0xFD, 0x00, 0xFE, 0x0D, 0x00, 0x83, 0x74, 0x00,
                                0x04, 0x00, 0x01, 0xFF, 0xFF, 0xFD, 0xFD, 0x00, 0x62, 0x86};
    expect(n == sizeof(expected) && std::memcmp(pkt, expected, n) == 0,
           "sync write with FF FF FD in a value: stuffed, Length 13, CRC 0x8662");
  }
  {
    // A status reply carrying FF FF FD 00 (stuffed on the wire) parses to the original bytes.
    const uint8_t status[] = {0xFF, 0xFF, 0xFD, 0x00, 0x01, 0x09, 0x00, 0x55, 0x00,
                              0xFF, 0xFF, 0xFD, 0xFD, 0x00, 0xD8, 0x9C};
    uint8_t scratch[16];
    dynamixel2::StatusReply reply{};
    bool ok = dynamixel2::parseStatusPacket(status, sizeof(status), scratch, sizeof(scratch), reply);
    expect(ok && reply.id == 1 && reply.error == 0 && reply.param_len == 4 &&
               reply.params[0] == 0xFF && reply.params[1] == 0xFF && reply.params[2] == 0xFD &&
               reply.params[3] == 0x00,
           "stuffed status reply parses to FF FF FD 00");
  }
}

}  // namespace

int main() {
  testFeetech();
  testDynamixel();
  std::printf("\n%s (%d failures)\n", g_failures == 0 ? "ALL PASSED" : "SOME FAILED", g_failures);
  return g_failures == 0 ? 0 : 1;
}
