#include "teach_replay.h"

#include <ArduinoJson.h>
#include <LittleFS.h>

#include "cereb_log.h"
#include "uart_bus.h"
#include "../paired/arm_calibration.h"
#include "../paired/so101_arm.h"

namespace teach_replay {
namespace {

constexpr int kJoints = So101Arm::kJoints;
constexpr int kHz = 50;
constexpr uint32_t kPeriodMs = 1000 / kHz;
constexpr int kMaxSeconds = 30;
constexpr int kMaxFrames = kMaxSeconds * kHz;
constexpr uint32_t kBaud = 1000000;   // the SO-101's bus rate, whatever Setup says
constexpr uint32_t kWatchMs = 1500;
constexpr char kDir[] = "/teach";
const char *const kJointNames[kJoints] = {"shoulder_pan", "shoulder_lift", "elbow_flex",
                                          "wrist_flex", "wrist_roll", "gripper"};

// On flash: this header, then frames x kJoints int16 (arm_calibration::toWire, hundredths).
struct FileHeader {
  char magic[4];  // "CTR1"
  uint8_t joints;
  uint8_t hz;
  uint16_t frames;
};

enum class State : uint8_t { kIdle, kRecording, kToStart, kPlaying, kHolding };

const char *stateName(State s) {
  switch (s) {
    case State::kRecording: return "recording";
    case State::kToStart:   return "to_start";
    case State::kPlaying:   return "playing";
    case State::kHolding:   return "holding";
    default:                return "idle";
  }
}

So101Arm g_arm;
bool g_open = false;      // the bus is ours
bool g_engaged = false;   // torque on, set up as a follower
uart_bus::Kind g_saved_bus = uart_bus::Kind::kTtl;
int16_t *g_buf = nullptr;  // kMaxFrames x kJoints
uint16_t g_frames = 0;
int g_loaded = 0;          // the slot g_buf holds (0: none)
int g_slot = 1;            // the slot being recorded or played
State g_state = State::kIdle;
bool g_loop = false;
bool g_watched = false;
uint32_t g_last_request_ms = 0;
uint32_t g_t0 = 0, g_next_ms = 0;
uint16_t g_frame = 0;
String g_error;

String path(int slot) { return String(kDir) + "/" + slot + ".bin"; }

bool allocate() {
  if (!g_buf) g_buf = static_cast<int16_t *>(malloc(sizeof(int16_t) * kMaxFrames * kJoints));
  return g_buf != nullptr;
}

void enterState(State s) {
  g_state = s;
  g_t0 = millis();
  g_next_ms = g_t0;
  Log.printf("[teach] %s\n", stateName(s));
}

String openArm(bool rs485) {
  if (g_open) return String();
  g_saved_bus = uart_bus::selected();
  uart_bus::select(rs485 ? uart_bus::Kind::kRs485 : uart_bus::Kind::kTtl);
  g_open = true;
  if (!g_arm.begin(kBaud)) {
    g_arm.end();
    if (uart_bus::selected() == uart_bus::Kind::kRs485) uart_bus::releaseGates();
    uart_bus::select(g_saved_bus);
    g_open = false;
    return "the arm didn't answer, or a joint isn't calibrated: check its power and cable, and "
           "calibrate it with lerobot first";
  }
  return String();
}

void closeArm() {
  if (!g_open) return;
  g_arm.end();
  if (uart_bus::selected() == uart_bus::Kind::kRs485) uart_bus::releaseGates();
  uart_bus::select(g_saved_bus);
  g_open = false;
  g_engaged = false;
}

// --- slots on flash ----------------------------------------------------------------------

bool mountFs() {
  if (!LittleFS.begin(true)) return false;
  if (!LittleFS.exists(kDir)) LittleFS.mkdir(kDir);
  return true;
}

// Seconds recorded in a slot, or -1 if empty.
float slotSeconds(int slot) {
  if (!mountFs()) return -1;
  File f = LittleFS.open(path(slot), "r");
  if (!f) return -1;
  FileHeader h;
  bool ok = f.read(reinterpret_cast<uint8_t *>(&h), sizeof(h)) == sizeof(h) &&
            memcmp(h.magic, "CTR1", 4) == 0 && h.frames > 0;
  f.close();
  return ok ? static_cast<float>(h.frames) / h.hz : -1;
}

bool saveSlot(int slot) {
  if (!mountFs() || g_frames == 0) return false;
  File f = LittleFS.open(path(slot), "w");
  if (!f) return false;
  FileHeader h = {{'C', 'T', 'R', '1'}, kJoints, kHz, g_frames};
  size_t bytes = sizeof(int16_t) * g_frames * kJoints;
  bool ok = f.write(reinterpret_cast<const uint8_t *>(&h), sizeof(h)) == sizeof(h) &&
            f.write(reinterpret_cast<const uint8_t *>(g_buf), bytes) == bytes;
  f.close();
  if (!ok) LittleFS.remove(path(slot));
  else g_loaded = slot;
  Log.printf("[teach] slot %d: %s %u frames\n", slot, ok ? "saved" : "couldn't save", g_frames);
  return ok;
}

bool loadSlot(int slot) {
  if (g_loaded == slot && g_frames > 0) return true;
  if (!allocate() || !mountFs()) return false;
  File f = LittleFS.open(path(slot), "r");
  if (!f) return false;
  FileHeader h;
  bool ok = f.read(reinterpret_cast<uint8_t *>(&h), sizeof(h)) == sizeof(h) &&
            memcmp(h.magic, "CTR1", 4) == 0 && h.joints == kJoints && h.hz == kHz &&
            h.frames > 0 && h.frames <= kMaxFrames;
  size_t bytes = sizeof(int16_t) * (ok ? h.frames : 0) * kJoints;
  ok = ok && f.read(reinterpret_cast<uint8_t *>(g_buf), bytes) == bytes;
  f.close();
  g_frames = ok ? h.frames : 0;
  g_loaded = ok ? slot : 0;
  return ok;
}

// --- recording and playing ---------------------------------------------------------------

String record(int slot, bool rs485, bool watched) {
  if (g_state != State::kIdle && g_state != State::kHolding) return "stop first";
  if (!allocate()) return "not enough memory for a recording";
  String err = openArm(rs485);
  if (!err.isEmpty()) return err;
  g_arm.makePassive();  // torque off: move the arm by hand
  g_engaged = false;
  g_slot = slot;
  g_frames = 0;
  g_loaded = 0;
  g_watched = watched;
  enterState(State::kRecording);
  return String();
}

void finishRecording() {
  enterState(State::kIdle);
  if (g_frames == 0) return;
  if (!saveSlot(g_slot)) g_error = "couldn't save the recording to flash";
}

String play(int slot, bool loop, bool rs485, bool watched) {
  if (g_state == State::kRecording || g_state == State::kToStart || g_state == State::kPlaying)
    return "stop first";
  if (!loadSlot(slot)) return "recording " + String(slot) + " is empty";
  String err = openArm(rs485);
  if (!err.isEmpty()) return err;
  if (!g_engaged) {
    if (!g_arm.engage()) {
      closeArm();
      return "couldn't set up the arm (no answer reading its positions)";
    }
    g_engaged = true;
  } else {
    g_arm.restartSoftStart();
  }
  g_slot = slot;
  g_loop = loop;
  g_watched = watched;
  g_frame = 0;
  enterState(State::kToStart);
  return String();
}

void stop() {
  if (g_state == State::kRecording) finishRecording();
  else if (g_state == State::kToStart || g_state == State::kPlaying) enterState(State::kHolding);
}

void relax() {
  if (g_state == State::kRecording) finishRecording();
  if (g_open) {
    g_arm.makePassive();
    Log.println("[teach] torque off on all joints");
  }
  closeArm();
  if (g_state != State::kIdle) enterState(State::kIdle);
}

void frameGoal(uint16_t frame) {
  float pose[kJoints];
  for (int j = 0; j < kJoints; j++) pose[j] = arm_calibration::fromWire(g_buf[frame * kJoints + j]);
  g_arm.writeGoal(pose);
}

void step() {
  uint32_t now = millis();
  if (g_state != State::kRecording && g_state != State::kToStart && g_state != State::kPlaying) return;
  if (static_cast<int32_t>(now - g_next_ms) < 0) return;
  g_next_ms += kPeriodMs;
  if (static_cast<int32_t>(now - g_next_ms) > static_cast<int32_t>(4 * kPeriodMs)) g_next_ms = now;  // after a long page send

  if (g_state == State::kRecording) {
    float pose[kJoints];
    if (!g_arm.readPose(pose)) return;  // a missed read: the frame comes next tick
    for (int j = 0; j < kJoints; j++) g_buf[g_frames * kJoints + j] = arm_calibration::toWire(pose[j]);
    if (++g_frames >= kMaxFrames) finishRecording();
    return;
  }
  if (g_state == State::kToStart) {
    frameGoal(0);
    if (!g_arm.softStarting()) {
      g_frame = 0;
      enterState(State::kPlaying);
    }
    return;
  }
  frameGoal(g_frame);  // kPlaying
  if (++g_frame >= g_frames) {
    if (g_loop) {
      g_arm.restartSoftStart();
      enterState(State::kToStart);
    } else {
      enterState(State::kHolding);
      Log.println("[teach] done: holding the last pose, torque on. Relax turns it off.");
    }
  }
}

bool active() {
  return g_state == State::kRecording || g_state == State::kToStart || g_state == State::kPlaying;
}

// --- CSV upload ----------------------------------------------------------------------------

int g_up_slot = 0;
String g_up_error;
char g_up_line[160];
size_t g_up_len = 0;

void uploadLine() {
  g_up_line[g_up_len] = '\0';
  g_up_len = 0;
  const char *p = g_up_line;
  while (*p == ' ' || *p == '\t') p++;
  if (*p == '\0' || *p == '#' || !g_up_error.isEmpty()) return;
  if ((*p < '0' || *p > '9') && *p != '-' && *p != '+' && *p != '.') return;  // the column names
  float v[kJoints + 1];
  int n = 0;
  char *end;
  while (n < kJoints + 1) {
    v[n] = strtof(p, &end);
    if (end == p) break;
    n++;
    p = end;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ',') break;
    p++;
  }
  if (n != kJoints && n != kJoints + 1) {
    g_up_error = "each row needs " + String(kJoints) + " joint values (or a time and " +
                 String(kJoints) + ")";
    return;
  }
  if (g_frames >= kMaxFrames) {
    g_up_error = "longer than " + String(kMaxSeconds) + " s";
    return;
  }
  const float *joints = v + (n - kJoints);  // a first time column is skipped
  for (int j = 0; j < kJoints; j++) {
    float lo = j == kJoints - 1 ? 0.0f : -100.0f, x = joints[j];
    x = x < lo ? lo : (x > 100.0f ? 100.0f : x);
    g_buf[g_frames * kJoints + j] = arm_calibration::toWire(x);
  }
  g_frames++;
}

void fail(JsonDocument &doc, const String &err) {
  doc["ok"] = false;
  doc["error"] = err;
}

}  // namespace

String handleJson(const String &body) {
  JsonDocument req, doc;
  doc["ok"] = true;
  if (deserializeJson(req, body)) {
    fail(doc, "invalid JSON");
  } else {
    g_last_request_ms = millis();
    bool rs485 = strcmp(req["motor_bus"] | "TTL", "RS485") == 0;
    int slot = req["slot"] | 1;
    String err;
    if (slot < 1 || slot > kSlots) err = "slot must be 1-" + String(kSlots);
    else if (req["record"] | false) err = record(slot, rs485, true);
    else if (req["play"] | false) err = play(slot, req["loop"] | false, rs485, true);
    else if (req["stop"] | false) stop();
    else if (req["relax"] | false) relax();
    else if (req["delete"] | false) {
      if (active() && g_slot == slot) err = "stop first";
      else if (mountFs()) {
        LittleFS.remove(path(slot));
        if (g_loaded == slot) g_loaded = 0;
      }
    }
    if (!err.isEmpty()) fail(doc, err);
  }
  doc["state"] = stateName(g_state);
  doc["slot"] = g_slot;
  if (g_state == State::kRecording) {
    doc["elapsed_s"] = g_frames / static_cast<float>(kHz);
    doc["max_s"] = kMaxSeconds;
  } else if (g_state == State::kPlaying) {
    doc["elapsed_s"] = g_frame / static_cast<float>(kHz);
    doc["duration_s"] = g_frames / static_cast<float>(kHz);
  }
  if (g_state == State::kPlaying || g_state == State::kToStart) doc["loop"] = g_loop;
  JsonArray slots = doc["slots"].to<JsonArray>();
  for (int s = 1; s <= kSlots; s++) {
    float sec = (g_state == State::kRecording && s == g_slot) ? -1 : slotSeconds(s);
    if (sec < 0) slots.add(nullptr);
    else slots.add(roundf(sec * 10) / 10);
  }
  if (!g_error.isEmpty() && doc["error"].isNull()) {
    doc["error"] = g_error;
    g_error = "";
  }
  String out;
  serializeJson(doc, out);
  return out;
}

bool csv(int slot, void (*emit)(const char *text, void *ctx), void *ctx) {
  if (slot < 1 || slot > kSlots || active() || !loadSlot(slot)) return false;
  char line[96];
  snprintf(line, sizeof(line), "# cereb teach and replay, SO-101 arm, %d frames a second, "
           "lerobot-normalized\nt", kHz);
  emit(line, ctx);
  for (int j = 0; j < kJoints; j++) {
    snprintf(line, sizeof(line), ",%s", kJointNames[j]);
    emit(line, ctx);
  }
  emit("\n", ctx);
  for (uint16_t f = 0; f < g_frames; f++) {
    int n = snprintf(line, sizeof(line), "%.2f", f / static_cast<float>(kHz));
    for (int j = 0; j < kJoints && n < static_cast<int>(sizeof(line)) - 12; j++)
      n += snprintf(line + n, sizeof(line) - n, ",%.2f", arm_calibration::fromWire(g_buf[f * kJoints + j]));
    snprintf(line + n, sizeof(line) - n, "\n");
    emit(line, ctx);
  }
  return true;
}

void uploadBegin(int slot) {
  g_up_slot = slot;
  g_up_error = "";
  g_up_len = 0;
  if (slot < 1 || slot > kSlots) g_up_error = "slot must be 1-" + String(kSlots);
  else if (active()) g_up_error = "stop first";
  else if (!allocate()) g_up_error = "not enough memory";
  if (!g_up_error.isEmpty()) return;  // leave a loaded recording alone
  g_frames = 0;
  g_loaded = 0;
}

void uploadChunk(const uint8_t *data, size_t len) {
  if (!g_up_error.isEmpty()) return;
  for (size_t i = 0; i < len && g_up_error.isEmpty(); i++) {
    char c = static_cast<char>(data[i]);
    if (c == '\n' || c == '\r') {
      uploadLine();
    } else if (g_up_len < sizeof(g_up_line) - 1) {
      g_up_line[g_up_len++] = c;
    } else {
      g_up_error = "a line is too long: not a teach and replay CSV";
    }
  }
}

String uploadEnd() {
  if (!g_up_error.isEmpty()) return g_up_error;  // refused at the start: nothing was touched
  if (g_up_len) uploadLine();
  if (g_up_error.isEmpty() && g_frames == 0) g_up_error = "no frames in the file";
  if (g_up_error.isEmpty() && !saveSlot(g_up_slot)) g_up_error = "couldn't save it to flash";
  if (!g_up_error.isEmpty()) {
    g_frames = 0;
    g_loaded = 0;
  }
  return g_up_error;
}

void update() {
  if (!g_open) return;
  if (g_watched && active() && millis() - g_last_request_ms > kWatchMs) {
    Log.printf("[teach] no request for %lu ms: stopping\n", static_cast<unsigned long>(kWatchMs));
    stop();
  }
  step();
}

void release() {
  relax();
  free(g_buf);
  g_buf = nullptr;
  g_frames = 0;
  g_loaded = 0;
}

bool holding() { return g_open && (active() || g_engaged); }

}  // namespace teach_replay
