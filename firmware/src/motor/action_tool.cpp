#include "action_tool.h"

#include <ArduinoJson.h>

#include "cereb_log.h"
#include "dynamixel_packet.h"
#include "half_duplex_bus.h"
#include "leap_crawl_gait.h"
#include "uart_bus.h"

namespace action_tool {
namespace {

using leap_crawl::kJoints;

// Dynamixel X-series control table.
constexpr uint16_t kAddrOperatingMode = 11;        // 1 byte, EEPROM: writable only with torque off
constexpr uint16_t kAddrTorqueEnable = 64;         // 1 byte
constexpr uint16_t kAddrHardwareErrorStatus = 70;  // 1 byte: overload, overheat, ...
constexpr uint16_t kAddrPositionDGain = 80;        // 2 bytes
constexpr uint16_t kAddrPositionIGain = 82;        // 2 bytes
constexpr uint16_t kAddrPositionPGain = 84;        // 2 bytes
constexpr uint16_t kAddrGoalCurrent = 102;         // 2 bytes
constexpr uint16_t kAddrGoalPosition = 116;        // 4 bytes
constexpr uint16_t kAddrPresentPosition = 132;     // 4 bytes

// The LEAP Hand's recommended motor settings (https://github.com/leap-hand/LEAP_Hand_API):
// current-based position mode, so a joint pushing against something is held at the current
// limit instead of straining; P 600, I 0, D 200, three quarters of P and D on the side joints;
// 350 mA, the limit for the lite hand's motors.
constexpr uint8_t kCurrentBasedPositionMode = 5;
constexpr uint16_t kPGain = 600, kIGain = 0, kDGain = 200, kCurrentLimitMa = 350;
constexpr uint8_t kSideJoints[] = {0, 4, 8};

constexpr uint32_t kCrawlDurationMs = 30000;
constexpr uint32_t kStandDurationMs = 1500;
constexpr int kRampSteps = 32;
constexpr uint32_t kRampStepIntervalMs = 30;
constexpr uint32_t kControlPeriodMs = static_cast<uint32_t>(1000.0f / leap_crawl::kControlHz);
constexpr uint32_t kWatchMs = 1500;  // a watched run with no request this long stops

struct Action {
  const char *id;
  const char *arm;    // the Setup tab's Arm type it's for (device_type)
  const char *robot;  // the same, for people
  const char *name;
  uint32_t baud;      // the robot's bus rate: an action brings its own, whatever Setup says
  bool synchronized;
  const char *panel;  // run by another module with its own controls on the page (nullptr: here)
};
constexpr uint32_t kLeapBaud = 4000000;
constexpr Action kActions[] = {
    {"LEAP_CRAWL", "LEAP_HAND", "LEAP Hand", "Crawl, legs together", kLeapBaud, true, nullptr},
    {"LEAP_CRAWL_WAVE", "LEAP_HAND", "LEAP Hand", "Crawl, one leg at a time", kLeapBaud, false, nullptr},
    // motor/teach_replay.h, /api/teach
    {"SO101_TEACH", "SO101_ARM", "SO-101 arm", "Teach and replay", 1000000, false, "teach"},
};

enum class State : uint8_t { kIdle, kRamp, kCrawl, kStand, kHolding, kError };

const char *stateName(State s) {
  switch (s) {
    case State::kIdle:    return "idle";
    case State::kRamp:    return "ramp";
    case State::kCrawl:   return "crawl";
    case State::kStand:   return "stand";
    case State::kHolding: return "holding";
    default:              return "error";
  }
}

HalfDuplexBus g_bus;
bool g_open = false;
uart_bus::Kind g_saved_bus = uart_bus::Kind::kTtl;
const Action *g_action = nullptr;
State g_state = State::kIdle;
String g_error;
bool g_watched = false;  // started from the page: stop if it stops asking
uint32_t g_last_request_ms = 0;
uint32_t g_state_start_ms = 0;
uint32_t g_last_step_ms = 0;
int g_ramp_step = 0;
float g_pos[kJoints];  // last commanded position, servo radians
float g_ramp_delta[kJoints];

void enterState(State s) {
  g_state = s;
  g_state_start_ms = millis();
  g_last_step_ms = g_state_start_ms;
  Log.printf("[action] %s\n", stateName(s));
}

bool running() {
  return g_state == State::kRamp || g_state == State::kCrawl || g_state == State::kStand;
}

void openBus(uint32_t baud, bool rs485) {
  if (g_open) return;
  g_saved_bus = uart_bus::selected();
  uart_bus::select(rs485 ? uart_bus::Kind::kRs485 : uart_bus::Kind::kTtl);
  g_bus.begin(baud);
  delay(5);
  g_open = true;
}

void closeBus() {
  if (!g_open) return;
  g_bus.end();
  if (uart_bus::selected() == uart_bus::Kind::kRs485) uart_bus::releaseGates();
  uart_bus::select(g_saved_bus);
  g_open = false;
}

// --- Dynamixel Protocol 2.0 ------------------------------------------------------------------

// Broadcast sync_write of one register, `len` bytes per motor. No servo replies.
void syncWrite(uint16_t addr, uint8_t len, const uint8_t *ids, const int32_t *values, int count) {
  uint8_t packet[10 + (4 + kJoints * 5) * 2];  // worst case: every parameter byte stuffed
  size_t n = dynamixel2::buildSyncWritePacket(addr, len, ids, values, count, packet, sizeof(packet));
  if (n > 0) g_bus.send(packet, n);
}

void syncWriteAll(uint16_t addr, uint8_t len, int32_t value) {
  uint8_t ids[kJoints];
  int32_t values[kJoints];
  for (int i = 0; i < kJoints; i++) {
    ids[i] = static_cast<uint8_t>(i);
    values[i] = value;
  }
  syncWrite(addr, len, ids, values, kJoints);
}

void syncWriteSide(uint16_t addr, uint8_t len, int32_t value) {
  int32_t values[3] = {value, value, value};
  syncWrite(addr, len, kSideJoints, values, 3);
}

void writeGoalPositions(const float rad[kJoints]) {
  uint8_t ids[kJoints];
  int32_t ticks[kJoints];
  for (int i = 0; i < kJoints; i++) {
    ids[i] = static_cast<uint8_t>(i);
    ticks[i] = leap_crawl::radToTicks(rad[i]);
  }
  syncWrite(kAddrGoalPosition, 4, ids, ticks, kJoints);
}

// Reads `len` (1-4) bytes at `addr` from one motor, little-endian; three tries.
bool readRegister(uint8_t id, uint16_t addr, uint8_t len, int32_t &out_value) {
  const uint8_t params[4] = {static_cast<uint8_t>(addr & 0xFF), static_cast<uint8_t>(addr >> 8), len, 0};
  uint8_t request[24];
  size_t request_len =
      dynamixel2::buildInstructionPacket(id, dynamixel2::kRead, params, sizeof(params), request, sizeof(request));
  const size_t reply_len = 11 + len;  // header(4) id len(2) instr err + data + crc(2)
  for (int attempt = 0; attempt < 3; attempt++) {
    uint8_t reply[16], scratch[16];
    if (!g_bus.transact(request, request_len, reply, reply_len, 10000)) continue;
    dynamixel2::StatusReply status;
    if (!dynamixel2::parseStatusPacket(reply, reply_len, scratch, sizeof(scratch), status) ||
        status.id != id || status.param_len != len) {
      continue;
    }
    uint32_t v = 0;
    for (uint8_t b = 0; b < len; b++) v |= static_cast<uint32_t>(status.params[b]) << (8 * b);
    out_value = static_cast<int32_t>(v);
    return true;
  }
  return false;
}

// Mode, goals, torque, gains, current limit; then the ramp from where the hand is now. Empty on
// success; otherwise the error, with torque off: never move a hand we can't fully see.
String configureMotors() {
  syncWriteAll(kAddrTorqueEnable, 1, 0);  // the operating mode can't change with torque on
  syncWriteAll(kAddrOperatingMode, 1, kCurrentBasedPositionMode);
  delay(20);  // EEPROM write: let the servos finish
  int32_t ticks[kJoints];
  for (int i = 0; i < kJoints; i++) {
    if (!readRegister(static_cast<uint8_t>(i), kAddrPresentPosition, 4, ticks[i])) {
      return "motor " + String(i) + " didn't answer: check the hand's power, its cable and the "
             "baud rate (LEAP Hand: 4,000,000)";
    }
  }
  // Goal = where each motor is now, before torque comes on: a goal left from earlier use (0
  // after a power cycle) would make that joint jump.
  uint8_t ids[kJoints];
  for (int i = 0; i < kJoints; i++) ids[i] = static_cast<uint8_t>(i);
  syncWrite(kAddrGoalPosition, 4, ids, ticks, kJoints);
  syncWriteAll(kAddrTorqueEnable, 1, 1);
  syncWriteAll(kAddrPositionPGain, 2, kPGain);
  syncWriteSide(kAddrPositionPGain, 2, kPGain * 3 / 4);
  syncWriteAll(kAddrPositionIGain, 2, kIGain);
  syncWriteAll(kAddrPositionDGain, 2, kDGain);
  syncWriteSide(kAddrPositionDGain, 2, kDGain * 3 / 4);
  syncWriteAll(kAddrGoalCurrent, 2, kCurrentLimitMa);

  float open[kJoints];
  leap_crawl::openPoseRealRad(open);
  for (int i = 0; i < kJoints; i++) {
    g_pos[i] = leap_crawl::ticksToRad(ticks[i]);
    g_ramp_delta[i] = (open[i] - g_pos[i]) / kRampSteps;
  }
  return String();
}

const Action *findAction(const char *id) {
  for (const Action &a : kActions)
    if (strcmp(a.id, id) == 0) return &a;
  return nullptr;
}

// `arm`: the Arm type the page has picked (nullptr: don't check, as on USB serial).
String start(const char *id, const char *arm, bool rs485, bool watched) {
  const Action *a = findAction(id);
  if (!a) return String("no action ") + id;
  if (arm && strcmp(arm, a->arm) != 0) return String("this action is for the ") + a->robot;
  if (a->panel) return String(a->name) + " has its own controls (/api/teach)";
  if (running()) return "an action is running; stop it first";
  if (g_open && g_state == State::kHolding) {  // already set up and holding: just go again
    g_action = a;
  } else {
    closeBus();
    openBus(a->baud, rs485);
    g_action = a;
    String err = configureMotors();
    if (!err.isEmpty()) {
      syncWriteAll(kAddrTorqueEnable, 1, 0);
      closeBus();
      g_error = err;
      enterState(State::kError);
      Log.printf("[action] %s\n", err.c_str());
      return err;
    }
  }
  g_error = "";
  g_watched = watched;
  g_last_request_ms = millis();
  g_ramp_step = 0;
  Log.printf("[action] %s: ramp open, crawl %lus, stand\n", a->id,
             static_cast<unsigned long>(kCrawlDurationMs / 1000));
  if (g_state == State::kHolding) {
    // Already holding the standing pose: no ramp, straight into the gait from here.
    enterState(State::kCrawl);
  } else {
    enterState(State::kRamp);
  }
  return String();
}

void stop() {
  if (g_state == State::kRamp || g_state == State::kCrawl) enterState(State::kStand);
}

void relax() {
  if (g_open) {
    syncWriteAll(kAddrTorqueEnable, 1, 0);
    Log.println("[action] torque off on all motors");
  }
  closeBus();
  g_error = "";
  if (g_state != State::kIdle) enterState(State::kIdle);
}

// Every motor's position, goal, torque and hardware error, changing nothing.
void check(JsonArray motors, uint32_t baud, bool rs485) {
  bool was_open = g_open;
  openBus(baud, rs485);
  for (int i = 0; i < kJoints; i++) {
    JsonObject m = motors.add<JsonObject>();
    m["id"] = i;
    int32_t ticks;
    if (!readRegister(static_cast<uint8_t>(i), kAddrPresentPosition, 4, ticks)) {
      m["ok"] = false;
      continue;
    }
    m["ok"] = true;
    m["deg"] = static_cast<int>(lroundf((leap_crawl::ticksToRad(ticks) - 3.14159f) * (180.0f / 3.14159265f)));
    int32_t torque = -1, hw_error = -1;
    readRegister(static_cast<uint8_t>(i), kAddrTorqueEnable, 1, torque);
    readRegister(static_cast<uint8_t>(i), kAddrHardwareErrorStatus, 1, hw_error);
    m["torque"] = torque == 1;
    if (hw_error > 0) m["hw_error"] = hw_error;
  }
  if (!was_open) closeBus();
}

float maxStep() {
  return leap_crawl::kMaxSlewDegPerS * (3.14159265358979f / 180.0f) / leap_crawl::kControlHz;
}

void step() {
  uint32_t now = millis();
  switch (g_state) {
    case State::kRamp:
      if (now - g_last_step_ms < kRampStepIntervalMs) return;
      g_last_step_ms += kRampStepIntervalMs;
      for (int i = 0; i < kJoints; i++) g_pos[i] += g_ramp_delta[i];
      writeGoalPositions(g_pos);
      if (++g_ramp_step >= kRampSteps) enterState(State::kCrawl);
      return;
    case State::kCrawl: {
      if (now - g_last_step_ms < kControlPeriodMs) return;
      g_last_step_ms += kControlPeriodMs;
      if (now - g_last_step_ms > 4 * kControlPeriodMs) g_last_step_ms = now;  // a long page send: don't race to catch up
      uint32_t elapsed = now - g_state_start_ms;
      if (elapsed >= kCrawlDurationMs) {
        enterState(State::kStand);
        return;
      }
      float deg[kJoints], target[kJoints];
      leap_crawl::poseDeg((elapsed / 1000.0f) / leap_crawl::kCyclePeriodS, g_action->synchronized, deg);
      leap_crawl::allegroDegToRealRad(deg, target);
      leap_crawl::slewLimit(g_pos, target, maxStep());
      writeGoalPositions(g_pos);
      return;
    }
    case State::kStand: {
      if (now - g_last_step_ms < kControlPeriodMs) return;
      g_last_step_ms += kControlPeriodMs;
      if (now - g_last_step_ms > 4 * kControlPeriodMs) g_last_step_ms = now;
      float deg[kJoints], target[kJoints];
      leap_crawl::standPoseDeg(deg);
      leap_crawl::allegroDegToRealRad(deg, target);
      leap_crawl::slewLimit(g_pos, target, maxStep());
      writeGoalPositions(g_pos);
      if (now - g_state_start_ms >= kStandDurationMs) {
        enterState(State::kHolding);
        Log.println("[action] done: holding the standing pose, torque on. Relax turns it off.");
      }
      return;
    }
    default:
      return;
  }
}

void stateInto(JsonDocument &doc) {
  doc["state"] = stateName(g_state);
  if (g_action) doc["action"] = g_action->id;
  if (g_state == State::kCrawl) {
    doc["elapsed_s"] = (millis() - g_state_start_ms) / 1000;
    doc["duration_s"] = kCrawlDurationMs / 1000;
  }
  if (!g_error.isEmpty()) doc["error"] = g_error;
}

String answer(JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  return out;
}

}  // namespace

String handleJson(const String &body) {
  JsonDocument req, doc;
  if (deserializeJson(req, body)) {
    doc["ok"] = false;
    doc["error"] = "invalid JSON";
    return answer(doc);
  }
  g_last_request_ms = millis();
  uint32_t baud = req["baud_rate"] | kLeapBaud;  // for Check
  bool rs485 = strcmp(req["motor_bus"] | "TTL", "RS485") == 0;
  String err;
  if (!req["start"].isNull()) err = start(req["start"] | "", req["arm"].isNull() ? nullptr : (req["arm"] | ""), rs485,
                /*watched=*/true);
  else if (req["stop"] | false) stop();
  else if (req["relax"] | false) relax();
  else if (req["check"] | false) {
    if (running()) err = "an action is running; stop it first";
    else check(doc["motors"].to<JsonArray>(), baud, rs485);
  }
  doc["ok"] = err.isEmpty();
  if (!err.isEmpty()) doc["error"] = err;
  JsonArray list = doc["actions"].to<JsonArray>();
  for (const Action &a : kActions) {
    JsonObject o = list.add<JsonObject>();
    o["id"] = a.id;
    o["arm"] = a.arm;
    o["robot"] = a.robot;
    o["name"] = a.name;
    if (a.panel) o["panel"] = a.panel;
  }
  stateInto(doc);
  if (!err.isEmpty()) doc["error"] = err;
  return answer(doc);
}

void handleSerial(const String &args, bool rs485) {
  String err;
  if (args == "crawl") err = start("LEAP_CRAWL", nullptr, rs485, false);
  else if (args == "wave") err = start("LEAP_CRAWL_WAVE", nullptr, rs485, false);
  else if (args == "stop") stop();
  else if (args == "relax") relax();
  else if (args == "check") {
    if (running()) {
      err = "an action is running; stop it first";
    } else {
      JsonDocument doc;
      check(doc["motors"].to<JsonArray>(), kLeapBaud, rs485);
      Log.printf("[action] check: %s\n", answer(doc).c_str());
    }
  } else if (args != "status") {
    Log.println("[action] commands: action crawl | wave | stop | relax | check | status");
    return;
  }
  if (!err.isEmpty()) Log.printf("[action] %s\n", err.c_str());
  JsonDocument doc;
  stateInto(doc);
  Log.printf("[action] %s\n", answer(doc).c_str());
}

void update() {
  if (!g_open) return;
  if (g_watched && running() && g_state != State::kStand && millis() - g_last_request_ms > kWatchMs) {
    Log.printf("[action] no request for %lu ms: stopping\n", static_cast<unsigned long>(kWatchMs));
    stop();
  }
  step();
}

void release() { relax(); }

bool holding() { return g_open && (running() || g_state == State::kHolding); }

}  // namespace action_tool
