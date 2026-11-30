#include "servo_tool.h"

#include <ArduinoJson.h>

#include "dynamixel_packet.h"
#include "feetech_packet.h"
#include "half_duplex_bus.h"
#include "uart_bus.h"
#include "cereb_log.h"

namespace servo_tool {
namespace {

constexpr uint32_t kHoldAfterMs = 1500;    // no request this long with torque on: stop and hold
constexpr uint32_t kCloseIdleMs = 10000;   // no request this long with torque off: close the bus
constexpr int32_t kStepsPerRev = 4096;     // STS3215 and Dynamixel X alike

// Feetech STS (the SO-101's STS3215; addresses as in so101_arm.cpp).
constexpr uint8_t kFtMinPositionLimit = 9;  // 2 bytes, then Max_Position_Limit at 11
constexpr uint8_t kFtOperatingMode = 33;    // 0 = position
constexpr uint8_t kFtTorqueEnable = 40;     // RAM from here: 40 torque, 41 acceleration,
constexpr uint8_t kFtGoalPosition = 42;     // 42 goal position, 44 goal time, 46 goal speed
constexpr uint8_t kFtGoalSpeed = 46;        // (steps/s, 0 = full speed),
constexpr uint8_t kFtTorqueLimit = 48;      // 48 torque limit (0.1%)
constexpr uint8_t kFtPresent = 56;          // 56 position, 58 speed, 60 load, 62 voltage, 63 temp,
constexpr uint8_t kFtPresentLen = 15;       // 66 moving, 69 current (6.5 mA)

// Dynamixel X, Protocol 2.0.
constexpr uint16_t kDxlOperatingMode = 11;    // 3 = position
constexpr uint16_t kDxlMaxPositionLimit = 48; // 4 bytes, then Min_Position_Limit at 52
constexpr uint16_t kDxlTorqueEnable = 64;
constexpr uint16_t kDxlProfileVelocity = 112; // 4 bytes, 0.229 rpm, 0 = full speed
constexpr uint16_t kDxlGoalPosition = 116;    // 4 bytes
constexpr uint16_t kDxlPresent = 122;         // 122 moving, 126 current or load, 128 velocity,
constexpr uint8_t kDxlPresentLen = 25;        // 132 position, 144 voltage, 146 temp

HalfDuplexBus g_bus;

struct Session {
  bool open = false;
  bool feetech = true;
  uint32_t baud = 0;
  uint8_t id = 0;
  uint16_t model = 0;
  uart_bus::Kind saved_bus = uart_bus::Kind::kTtl;
  int32_t min = 0, max = kStepsPerRev - 1;
  bool torque = false;
  bool held = false;          // the 1.5 s hold stopped it
  int32_t goal = 0;
  uint16_t speed_dps = 30;    // the page's speed limit, degrees/s (0 = full speed)
  uint16_t torque_pct = 30;   // the page's torque limit (Feetech)
  uint16_t orig_speed = 0;    // speed and torque limits found at open, put back on release
  uint16_t orig_torque = 1000;
  uint32_t orig_dxl_velocity = 0;
  uint32_t last_ms = 0;
};
Session s;

struct Timing {
  uint32_t first_byte_us, overall_us, gap_us;
};

// As bus_scan.cpp: room for the servo's return delay plus the reply's wire time.
Timing timingFor(uint32_t baud, size_t reply_len) {
  uint32_t byte_us = 10000000UL / baud + 1;
  Timing t;
  t.first_byte_us = 900 + 4 * byte_us;
  t.overall_us = t.first_byte_us + (reply_len + 4) * byte_us + 300;
  t.gap_us = 3 * byte_us + 100;
  return t;
}

bool ftTransact(uint8_t inst, const uint8_t *params, size_t plen, uint8_t *out, uint8_t want) {
  uint8_t req[24], reply[40];
  size_t n = feetech::buildInstructionPacket(s.id, inst, params, plen, req, sizeof(req));
  Timing t = timingFor(s.baud, feetech::statusPacketLength(want));
  size_t got = g_bus.transactVariable(req, n, reply, sizeof(reply), t.overall_us, t.gap_us,
                                      t.first_byte_us);
  feetech::StatusReply r;
  if (!feetech::parseStatusPacket(reply, got, r) || r.id != s.id || r.param_len != want) return false;
  if (want) memcpy(out, r.params, want);
  return true;
}

bool ftRead(uint8_t addr, uint8_t len, uint8_t *out) {
  uint8_t p[2] = {addr, len};
  return ftTransact(feetech::kRead, p, 2, out, len);
}

bool ftWrite(uint8_t addr, const uint8_t *data, uint8_t len) {
  uint8_t p[16];
  p[0] = addr;
  memcpy(p + 1, data, len);
  return ftTransact(feetech::kWrite, p, len + 1, nullptr, 0);
}

bool ftWrite8(uint8_t addr, uint8_t v) { return ftWrite(addr, &v, 1); }

bool ftWrite16(uint8_t addr, uint16_t v) {
  uint8_t d[2] = {static_cast<uint8_t>(v & 0xFF), static_cast<uint8_t>(v >> 8)};
  return ftWrite(addr, d, 2);
}

bool dxlTransact(uint8_t inst, const uint8_t *params, size_t plen, uint8_t *out, size_t want) {
  uint8_t req[32], reply[64], scratch[64];
  size_t n = dynamixel2::buildInstructionPacket(s.id, inst, params, plen, req, sizeof(req));
  Timing t = timingFor(s.baud, 11 + want);
  size_t got = g_bus.transactVariable(req, n, reply, sizeof(reply), t.overall_us, t.gap_us,
                                      t.first_byte_us);
  dynamixel2::StatusReply r;
  if (!dynamixel2::parseStatusPacket(reply, got, scratch, sizeof(scratch), r) || r.id != s.id ||
      r.param_len < want)
    return false;
  if (want) memcpy(out, r.params, want);
  return true;
}

bool dxlRead(uint16_t addr, uint8_t len, uint8_t *out) {
  uint8_t p[4] = {static_cast<uint8_t>(addr & 0xFF), static_cast<uint8_t>(addr >> 8), len, 0};
  return dxlTransact(dynamixel2::kRead, p, 4, out, len);
}

bool dxlWrite(uint16_t addr, uint32_t v, uint8_t len) {
  uint8_t p[6] = {static_cast<uint8_t>(addr & 0xFF), static_cast<uint8_t>(addr >> 8)};
  for (uint8_t i = 0; i < len; i++) p[2 + i] = static_cast<uint8_t>(v >> (8 * i));
  return dxlTransact(dynamixel2::kWrite, p, 2 + len, nullptr, 0);
}

uint16_t u16(const uint8_t *b) { return b[0] | (b[1] << 8); }
int32_t i32(const uint8_t *b) { return static_cast<int32_t>(b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24)); }
// Feetech signs with one magnitude bit: bit 15 for position and speed, bit 10 for load.
int32_t signMag(uint16_t v, int bit) { return v & (1u << bit) ? -static_cast<int32_t>(v & ((1u << bit) - 1)) : v; }

int32_t clampGoal(int32_t g) { return g < s.min ? s.min : (g > s.max ? s.max : g); }

bool readPosition(int32_t &pos) {
  uint8_t b[4];
  if (s.feetech) {
    if (!ftRead(kFtPresent, 2, b)) return false;
    pos = signMag(u16(b), 15);
  } else {
    if (!dxlRead(kDxlPresent + 10, 4, b)) return false;
    pos = i32(b);
  }
  return true;
}

// Goal and speed together; on a Feetech, writing the goal also turns torque on, so only ever
// called with torque wanted on.
bool writeGoal(int32_t goal) {
  s.goal = clampGoal(goal);
  if (s.feetech) {
    uint16_t speed = static_cast<uint16_t>(static_cast<uint32_t>(s.speed_dps) * kStepsPerRev / 360);
    uint8_t d[6] = {static_cast<uint8_t>(s.goal & 0xFF), static_cast<uint8_t>(s.goal >> 8), 0, 0,
                    static_cast<uint8_t>(speed & 0xFF), static_cast<uint8_t>(speed >> 8)};
    return ftWrite(kFtGoalPosition, d, sizeof(d));
  }
  uint32_t velocity = s.speed_dps ? (s.speed_dps * 1000UL + 687) / 1374 : 0;  // 0.229 rpm = 1.374 deg/s
  if (velocity == 0 && s.speed_dps) velocity = 1;
  return dxlWrite(kDxlProfileVelocity, velocity, 4) && dxlWrite(kDxlGoalPosition, s.goal, 4);
}

bool setTorque(bool on) {
  if (!on) {
    s.torque = false;
    return s.feetech ? ftWrite8(kFtTorqueEnable, 0) : dxlWrite(kDxlTorqueEnable, 0, 1);
  }
  // Goal = present position first, so nothing jumps (after a power cycle the goal register
  // holds 0).
  int32_t pos;
  if (!readPosition(pos)) return false;
  if (s.feetech) {
    if (!ftWrite16(kFtTorqueLimit, s.torque_pct * 10)) return false;
    if (!writeGoal(pos)) return false;
    if (!ftWrite8(kFtTorqueEnable, 1)) return false;
  } else {
    if (!writeGoal(pos)) return false;
    if (!dxlWrite(kDxlTorqueEnable, 1, 1)) return false;
  }
  s.torque = true;
  return true;
}

void closeSession() {
  if (!s.open) return;
  if (s.feetech) {
    ftWrite8(kFtTorqueEnable, 0);
    ftWrite16(kFtGoalSpeed, s.orig_speed);
    ftWrite16(kFtTorqueLimit, s.orig_torque);
  } else {
    dxlWrite(kDxlTorqueEnable, 0, 1);
    dxlWrite(kDxlProfileVelocity, s.orig_dxl_velocity, 4);
  }
  g_bus.end();
  if (uart_bus::selected() == uart_bus::Kind::kRs485) uart_bus::releaseGates();
  uart_bus::select(s.saved_bus);
  Log.printf("[servo_tool] servo %u released: torque off, limits restored\n", s.id);
  s.open = false;
  s.torque = false;
}

// Opens the servo named in the request: reads its mode, limits, and the speed and torque limits
// to put back later. Empty string on success, else the error.
String openSession(bool feetech, uint32_t baud, uint8_t id, bool rs485) {
  s = Session();
  s.feetech = feetech;
  s.baud = baud;
  s.id = id;
  s.saved_bus = uart_bus::selected();
  uart_bus::select(rs485 ? uart_bus::Kind::kRs485 : uart_bus::Kind::kTtl);
  g_bus.begin(baud);
  delay(5);
  s.open = true;
  uint8_t b[16];
  String err;
  if (feetech) {
    if (!ftRead(3, 2, b)) err = "no answer from servo " + String(id);
    else s.model = u16(b);
    if (err.isEmpty() && ftRead(kFtOperatingMode, 1, b) && b[0] != 0)
      err = "servo " + String(id) + " is not in position mode (mode " + String(b[0]) + ")";
    if (err.isEmpty() && ftRead(kFtMinPositionLimit, 4, b) && u16(b + 2) > u16(b)) {
      s.min = u16(b);
      s.max = u16(b + 2);
    }
    if (err.isEmpty() && ftRead(kFtTorqueEnable, 10, b)) {
      s.torque = b[0] != 0;
      s.orig_speed = u16(b + 6);
      s.orig_torque = u16(b + 8);
    } else if (err.isEmpty()) {
      err = "couldn't read servo " + String(id) + "'s settings";
    }
  } else {
    uint8_t ping[3];
    if (!dxlTransact(dynamixel2::kPing, nullptr, 0, ping, 3)) err = "no answer from servo " + String(id);
    else s.model = ping[0] | (ping[1] << 8);
    if (err.isEmpty() && dxlRead(kDxlOperatingMode, 1, b) && b[0] != 3)
      err = "servo " + String(id) + " is not in position mode (mode " + String(b[0]) + ")";
    if (err.isEmpty() && dxlRead(kDxlMaxPositionLimit, 8, b) && i32(b) > i32(b + 4)) {
      s.max = i32(b);
      s.min = i32(b + 4);
    }
    if (err.isEmpty() && dxlRead(kDxlTorqueEnable, 1, b) && dxlRead(kDxlProfileVelocity, 4, b + 1)) {
      s.torque = b[0] != 0;
      s.orig_dxl_velocity = static_cast<uint32_t>(i32(b + 1));
    } else if (err.isEmpty()) {
      err = "couldn't read servo " + String(id) + "'s settings";
    }
  }
  // Torque already on (lerobot left it so): take over holding where it is, under the torque limit
  // it already had, since a lower one could let a loaded joint sag.
  if (err.isEmpty() && s.torque) {
    s.torque_pct = constrain(s.orig_torque / 10, 5, 100);
    if (!setTorque(true)) err = "couldn't take over servo " + String(id);
  }
  if (!err.isEmpty()) {
    // Nothing was changed yet but a held servo's goal, which setTorque() set to where it was.
    g_bus.end();
    if (uart_bus::selected() == uart_bus::Kind::kRs485) uart_bus::releaseGates();
    uart_bus::select(s.saved_bus);
    s.open = false;
    return err;
  }
  Log.printf("[servo_tool] servo %u open (%s, %lu baud, model %u, limits %ld-%ld, torque %s)\n",
                id, feetech ? "Feetech" : "Dynamixel", static_cast<unsigned long>(baud), s.model,
                static_cast<long>(s.min), static_cast<long>(s.max), s.torque ? "on" : "off");
  return String();
}

// The servo's present state into doc. False if it didn't answer.
bool readState(JsonDocument &doc) {
  uint8_t b[32];
  if (s.feetech) {
    if (!ftRead(kFtPresent, kFtPresentLen, b)) return false;
    doc["position"] = signMag(u16(b), 15);
    doc["speed_dps"] = signMag(u16(b + 2), 15) * 360 / kStepsPerRev;
    doc["load_pct"] = signMag(u16(b + 4), 10) / 10.0;
    doc["voltage"] = b[6] / 10.0;
    doc["temp_c"] = b[7];
    doc["moving"] = b[10] != 0;
    doc["current_ma"] = static_cast<int32_t>(signMag(u16(b + 13), 15) * 6.5f);
  } else {
    if (!dxlRead(kDxlPresent, kDxlPresentLen, b)) return false;
    int16_t cur = static_cast<int16_t>(u16(b + 4));
    // Register 126 is Present_Load (0.1%) on the XL430, Present_Current elsewhere (XM430 2.69 mA).
    if (s.model == 1060) doc["load_pct"] = cur / 10.0;
    else doc["current_ma"] = static_cast<int32_t>(cur * (s.model == 1020 ? 2.69f : 1.0f));
    doc["speed_dps"] = static_cast<int32_t>(i32(b + 6) * 1.374f);
    doc["position"] = i32(b + 10);
    doc["voltage"] = u16(b + 22) / 10.0;
    doc["temp_c"] = b[24];
    doc["moving"] = b[0] != 0;
  }
  return true;
}

String fail(const String &error) {
  JsonDocument doc;
  doc["ok"] = false;
  doc["error"] = error;
  String out;
  serializeJson(doc, out);
  return out;
}

}  // namespace

String handleJson(const String &body) {
  JsonDocument req;
  if (deserializeJson(req, body)) return fail("invalid JSON");
  if (req["release"] | false) {
    closeSession();
    return "{\"ok\":true,\"released\":true}";
  }
  bool feetech = strcmp(req["protocol"] | "FEETECH", "DYNAMIXEL_P2") != 0;
  uint32_t baud = req["baud_rate"] | 1000000UL;
  uint8_t id = req["id"] | 1;
  bool rs485 = strcmp(req["motor_bus"] | "TTL", "RS485") == 0;

  if (s.open && (s.feetech != feetech || s.baud != baud || s.id != id)) {
    if (s.torque) return fail("servo " + String(s.id) + " is holding; release it first");
    closeSession();
  }
  if (!s.open) {
    String err = openSession(feetech, baud, id, rs485);
    if (!err.isEmpty()) return fail(err);
  }
  s.last_ms = millis();

  bool limits_changed = false;
  if (!req["speed_dps"].isNull()) {
    s.speed_dps = constrain(req["speed_dps"].as<int>(), 0, 1000);
    limits_changed = true;
  }
  if (!req["torque_limit"].isNull()) {
    s.torque_pct = constrain(req["torque_limit"].as<int>(), 5, 100);
    if (s.torque && s.feetech && !ftWrite16(kFtTorqueLimit, s.torque_pct * 10))
      return fail("servo " + String(id) + " didn't take the torque limit");
  }
  if (!req["torque"].isNull()) {
    bool on = req["torque"].as<bool>();
    if (on != s.torque && !setTorque(on))
      return fail(String("couldn't turn torque ") + (on ? "on" : "off") + " on servo " + String(id));
    s.held = false;
  }
  if (!req["goal"].isNull() && s.torque) {
    if (!writeGoal(req["goal"].as<int32_t>())) return fail("servo " + String(id) + " didn't take the goal");
    s.held = false;
  } else if (limits_changed && s.torque && !writeGoal(s.goal)) {
    return fail("servo " + String(id) + " didn't take the speed limit");
  }

  JsonDocument doc;
  doc["ok"] = true;
  if (!readState(doc)) return fail("no answer from servo " + String(id));
  doc["id"] = id;
  doc["model"] = s.model;
  doc["torque"] = s.torque;
  doc["goal"] = s.goal;
  doc["min"] = s.min;
  doc["max"] = s.max;
  doc["steps_per_rev"] = kStepsPerRev;
  doc["speed_limit_dps"] = s.speed_dps;
  if (s.feetech) doc["torque_limit"] = s.torque_pct;
  doc["held"] = s.held;
  String out;
  serializeJson(doc, out);
  return out;
}

void update() {
  if (!s.open) return;
  uint32_t idle = millis() - s.last_ms;
  if (s.torque && !s.held && idle > kHoldAfterMs) {
    // Stop where it is and keep holding; letting go would drop a raised arm.
    int32_t pos;
    if (readPosition(pos)) writeGoal(pos);
    s.held = true;
    Log.printf("[servo_tool] no request for %lu ms: servo %u holding at %ld\n",
                  static_cast<unsigned long>(idle), s.id, static_cast<long>(s.goal));
  } else if (!s.torque && idle > kCloseIdleMs) {
    closeSession();
  }
}

void release() { closeSession(); }

bool holding() { return s.open && s.torque; }

}  // namespace servo_tool
