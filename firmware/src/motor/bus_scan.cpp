#include "bus_scan.h"

#include "dynamixel_packet.h"
#include "feetech_packet.h"
#include "half_duplex_bus.h"

namespace {

constexpr size_t kMaxFound = 40;
constexpr uint8_t kLastId = 252;  // 253 is reserved in Protocol 2.0, 254 is broadcast

// Baud rates tried per family, most likely first: Feetech STS (SO-101: 1M), Dynamixel X
// (LEAP Hand: 4M; factory default 57,600).
constexpr uint32_t kFeetechBauds[] = {1000000, 500000, 115200, 57600};
constexpr uint32_t kDynamixelBauds[] = {4000000, 3000000, 2000000, 1000000, 57600};

// Feetech STS registers: model number (2 bytes at 3), present voltage (1 byte at 62, 0.1 V).
constexpr uint8_t kFtAddrModel = 3;
constexpr uint8_t kFtAddrVoltage = 62;
// Dynamixel X-series: present input voltage (2 bytes at 144, 0.1 V). Ping replies carry the model.
constexpr uint16_t kDxlAddrVoltage = 144;

HalfDuplexBus g_bus;

struct Timing {
  uint32_t first_byte_us, overall_us, gap_us;
};

// Generous for a servo's return delay (Dynamixel default 500us) plus the reply's wire time.
Timing timingFor(uint32_t baud, size_t reply_len) {
  uint32_t byte_us = 10000000UL / baud + 1;
  Timing t;
  t.first_byte_us = 900 + 4 * byte_us;
  t.overall_us = t.first_byte_us + (reply_len + 4) * byte_us + 300;
  t.gap_us = 3 * byte_us + 100;
  return t;
}

bool feetechRead(uint8_t id, uint8_t addr, uint8_t len, uint32_t baud, uint8_t *out) {
  uint8_t params[2] = {addr, len};
  uint8_t req[16], reply[32];
  size_t n = feetech::buildInstructionPacket(id, feetech::kRead, params, 2, req, sizeof(req));
  Timing t = timingFor(baud, feetech::statusPacketLength(len));
  size_t got = g_bus.transactVariable(req, n, reply, sizeof(reply), t.overall_us, t.gap_us,
                                      t.first_byte_us);
  feetech::StatusReply r;
  if (!feetech::parseStatusPacket(reply, got, r) || r.id != id || r.param_len != len) return false;
  memcpy(out, r.params, len);
  return true;
}

bool feetechPing(uint8_t id, uint32_t baud) {
  uint8_t req[16], reply[32];
  size_t n = feetech::buildInstructionPacket(id, feetech::kPing, nullptr, 0, req, sizeof(req));
  Timing t = timingFor(baud, feetech::statusPacketLength(0));
  size_t got = g_bus.transactVariable(req, n, reply, sizeof(reply), t.overall_us, t.gap_us,
                                      t.first_byte_us);
  feetech::StatusReply r;
  return feetech::parseStatusPacket(reply, got, r) && r.id == id;
}

// Protocol 2.0 transaction: returns the reply's params (copied to out, up to cap).
bool dxlTransact(uint8_t id, uint8_t inst, const uint8_t *params, size_t plen, uint32_t baud,
                 uint8_t *out, size_t want) {
  uint8_t req[32], reply[48], scratch[48];
  size_t n = dynamixel2::buildInstructionPacket(id, inst, params, plen, req, sizeof(req));
  Timing t = timingFor(baud, 11 + want);
  size_t got = g_bus.transactVariable(req, n, reply, sizeof(reply), t.overall_us, t.gap_us,
                                      t.first_byte_us);
  dynamixel2::StatusReply r;
  if (!dynamixel2::parseStatusPacket(reply, got, scratch, sizeof(scratch), r) || r.id != id ||
      r.param_len < want)
    return false;
  memcpy(out, r.params, want);
  return true;
}

const char *modelName(const char *protocol, uint16_t model) {
  if (strcmp(protocol, "FEETECH") == 0) {
    switch (model) {
      case 777: return "STS3215";
      default:  return "";
    }
  }
  switch (model) {
    case 1190: return "XL330-M077";
    case 1200: return "XL330-M288";
    case 1210: return "XC330-T181";
    case 1220: return "XC330-T288";
    case 1230: return "XC330-M181";
    case 1240: return "XC330-M288";
    case 1060: return "XL430-W250";
    case 1020: return "XM430-W350";
    default:   return "";
  }
}

size_t sweep(const char *protocol, uint32_t baud, BusScanServo *found, size_t count) {
  bool feetech = strcmp(protocol, "FEETECH") == 0;
  g_bus.begin(baud);
  delay(5);
  for (uint16_t id = 0; id <= kLastId && count < kMaxFound; id++) {
    BusScanServo s{protocol, baud, static_cast<uint8_t>(id), 0, 0};
    bool alive = false;
    if (feetech) {
      alive = feetechPing(s.id, baud);
      uint8_t b[2];
      if (alive && feetechRead(s.id, kFtAddrModel, 2, baud, b)) s.model = b[0] | (b[1] << 8);
      if (alive && feetechRead(s.id, kFtAddrVoltage, 1, baud, b)) s.voltage_dv = b[0];
    } else {
      uint8_t ping[3];
      alive = dxlTransact(s.id, 0x01, nullptr, 0, baud, ping, 3);
      if (alive) s.model = ping[0] | (ping[1] << 8);
      uint8_t params[4] = {kDxlAddrVoltage & 0xFF, kDxlAddrVoltage >> 8, 2, 0};
      uint8_t v[2];
      if (alive && dxlTransact(s.id, 0x02, params, 4, baud, v, 2)) s.voltage_dv = v[0] | (v[1] << 8);
    }
    if (alive) found[count++] = s;
    if (id % 8 == 7) vTaskDelay(1);  // let WiFi and the idle task run during the long scan
  }
  g_bus.end();
  return count;
}

}  // namespace

String runBusScanJson() {
  static BusScanServo found[kMaxFound];
  size_t count = 0;
  uint32_t start = millis();
  String scanned;
  for (uint32_t b : kFeetechBauds) {
    count = sweep("FEETECH", b, found, count);
    scanned += String(scanned.isEmpty() ? "" : ",") + "{\"protocol\":\"FEETECH\",\"baud_rate\":" + b + "}";
  }
  for (uint32_t b : kDynamixelBauds) {
    count = sweep("DYNAMIXEL_P2", b, found, count);
    scanned += ",{\"protocol\":\"DYNAMIXEL_P2\",\"baud_rate\":" + String(b) + "}";
  }

  String out = "{\"found\":[";
  for (size_t i = 0; i < count; i++) {
    const BusScanServo &s = found[i];
    char item[200];
    snprintf(item, sizeof(item),
             "%s{\"protocol\":\"%s\",\"baud_rate\":%lu,\"id\":%u,\"model\":%u,\"model_name\":\"%s\","
             "\"voltage\":%u.%u}",
             i ? "," : "", s.protocol, static_cast<unsigned long>(s.baud_rate), s.id, s.model,
             modelName(s.protocol, s.model), s.voltage_dv / 10, s.voltage_dv % 10);
    out += item;
  }
  out += "],\"scanned\":[" + scanned + "],\"ms\":" + String(millis() - start) + ",\"suggested\":";

  // Suggest an arm type only for the two robots this firmware drives: an SO-101 (6 Feetech
  // servos, IDs 1-6, one baud rate) or a LEAP Hand (16 Dynamixels, one baud rate).
  const char *type = nullptr;
  uint32_t baud = count ? found[0].baud_rate : 0;
  bool one_family = count > 0;
  for (size_t i = 0; i < count; i++)
    if (found[i].baud_rate != baud || strcmp(found[i].protocol, found[0].protocol) != 0)
      one_family = false;
  if (one_family && strcmp(found[0].protocol, "FEETECH") == 0 && count == 6) {
    bool ids_1_to_6 = true;
    for (size_t i = 0; i < count; i++) ids_1_to_6 &= found[i].id == i + 1;
    if (ids_1_to_6) type = "SO101_ARM";
  } else if (one_family && strcmp(found[0].protocol, "DYNAMIXEL_P2") == 0 && count == 16) {
    type = "LEAP_HAND";
  }
  if (type) out += String("{\"device_type\":\"") + type + "\",\"baud_rate\":" + baud + "}";
  else out += "null";
  out += "}";
  return out;
}
