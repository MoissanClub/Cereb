#include "piper_watch.h"

#include <ArduinoJson.h>

#include "can_bus.h"
#include "cereb_log.h"

namespace piper_watch {
namespace {

constexpr uint32_t kIdleCloseMs = 5000;
constexpr uint32_t kMaxFramesPerUpdate = 128;  // twice the driver's RX queue

struct Joint {
  int32_t angle_mdeg = 0;  uint32_t angle_ms = 0;  bool angle = false;
  int16_t speed_mrad_s = 0;
  uint16_t current_ma = 0;  uint32_t fast_ms = 0;  bool fast = false;
  uint16_t volt_dv = 0;
  int16_t driver_c = 0;
  int8_t motor_c = 0;
  uint8_t driver_flags = 0;  uint32_t slow_ms = 0;  bool slow = false;
};

struct State {
  bool open = false;
  uint32_t bitrate = 0;
  uint32_t opened_ms = 0;
  uint32_t last_request_ms = 0;
  uint32_t frames = 0;        // every frame since open
  uint32_t piper_frames = 0;  // the IDs below
  uint32_t last_frame_ms = 0;
  uint32_t last_id = 0;
  uint32_t same_id_run = 0;   // frames in a row with one ID (0x2A4 alone: nothing ACKs)
  uint32_t rate_start_ms = 0, rate_frames = 0, rate_fps = 0;

  bool status = false;  uint32_t status_ms = 0;
  uint8_t ctrl_mode = 0, arm_status = 0, mode_feed = 0, teach = 0, motion = 0;
  uint8_t limit_bits = 0, comm_bits = 0;

  Joint joints[6];

  bool gripper = false;  uint32_t gripper_ms = 0;
  int32_t gripper_um = 0;
  int16_t gripper_mnm = 0;
  uint8_t gripper_flags = 0;
};

State g;

int32_t be32(const uint8_t *p) {
  return static_cast<int32_t>((uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]);
}
uint16_t be16(const uint8_t *p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

void decode(const CanFrame &f, uint32_t now) {
  if (f.extended || f.rtr || f.len < 8) return;
  const uint8_t *d = f.data;
  uint32_t id = f.id;
  if (id == 0x2A1) {
    g.status = true;
    g.status_ms = now;
    g.ctrl_mode = d[0];
    g.arm_status = d[1];
    g.mode_feed = d[2];
    g.teach = d[3];
    g.motion = d[4];
    g.limit_bits = d[6];
    g.comm_bits = d[7];
  } else if (id >= 0x2A5 && id <= 0x2A7) {
    for (int k = 0; k < 2; k++) {
      Joint &j = g.joints[(id - 0x2A5) * 2 + k];
      j.angle = true;
      j.angle_ms = now;
      j.angle_mdeg = be32(d + 4 * k);
    }
  } else if (id == 0x2A8) {
    g.gripper = true;
    g.gripper_ms = now;
    g.gripper_um = be32(d);
    g.gripper_mnm = static_cast<int16_t>(be16(d + 4));
    g.gripper_flags = d[6];
  } else if (id >= 0x251 && id <= 0x256) {
    Joint &j = g.joints[id - 0x251];
    j.fast = true;
    j.fast_ms = now;
    j.speed_mrad_s = static_cast<int16_t>(be16(d));
    j.current_ma = be16(d + 2);
  } else if (id >= 0x261 && id <= 0x266) {
    Joint &j = g.joints[id - 0x261];
    j.slow = true;
    j.slow_ms = now;
    j.volt_dv = be16(d);
    j.driver_c = static_cast<int16_t>(be16(d + 2));
    j.motor_c = static_cast<int8_t>(d[4]);
    j.driver_flags = d[5];
  } else {
    return;
  }
  g.piper_frames++;
}

bool openAt(uint32_t bitrate) {
  release();
  if (!can_bus::begin(bitrate, CanMode::kListenOnly)) return false;
  g = State();
  g.open = true;
  g.bitrate = bitrate;
  g.opened_ms = g.rate_start_ms = millis();
  Log.printf("[piper_watch] listening at %lu bit/s (receive only)\n", static_cast<unsigned long>(bitrate));
  return true;
}

// Milliseconds since `ms`, or -1 when never seen: the page greys out stale values.
int32_t age(bool seen, uint32_t ms, uint32_t now) { return seen ? static_cast<int32_t>(now - ms) : -1; }

}  // namespace

void release() {
  if (!g.open) return;
  can_bus::end();
  g.open = false;
  Log.printf("[piper_watch] closed after %lu frames\n", static_cast<unsigned long>(g.frames));
}

void update() {
  if (!g.open) return;
  uint32_t now = millis();
  if (now - g.last_request_ms > kIdleCloseMs) {
    release();
    return;
  }
  can_bus::poll();
  CanFrame f;
  for (uint32_t n = 0; n < kMaxFramesPerUpdate && can_bus::receive(f, 0); n++) {
    g.frames++;
    g.rate_frames++;
    g.last_frame_ms = now;
    g.same_id_run = f.id == g.last_id ? g.same_id_run + 1 : 1;
    g.last_id = f.id;
    decode(f, now);
  }
  if (now - g.rate_start_ms >= 1000) {
    g.rate_fps = g.rate_frames * 1000 / (now - g.rate_start_ms);
    g.rate_frames = 0;
    g.rate_start_ms = now;
  }
}

// {"ok":true,"bitrate":N,"open_ms":N,"frames":N,"piper_frames":N,"fps":N,"last_frame_ms":N|-1,
//  "repeating_id":N (only while one ID repeats: nothing ACKs),"bus_errors":N,"rx_missed":N,
//  "status":{"age_ms","ctrl_mode","arm_status","mode_feed","teach","motion","limit_bits","comm_bits"} or null,
//  "joints":[{"deg","angle_age_ms","speed_rad_s","current_a","fast_age_ms","volt","driver_c","motor_c",
//             "flags","slow_age_ms"} x6] (a field is absent until heard),
//  "gripper":{"mm","nm","flags","age_ms"} or null}
// or {"ok":false,"error":"..."}.
String handleJson(const String &body) {
  JsonDocument req, doc;
  String out;
  deserializeJson(req, body);
  if (req["release"] | false) {
    release();
    doc["ok"] = true;
    doc["released"] = true;
    serializeJson(doc, out);
    return out;
  }
  uint32_t bitrate = req["can_bitrate"] | 1000000u;
  if (!g.open || g.bitrate != bitrate) {
    if (!openAt(bitrate)) {
      doc["ok"] = false;
      doc["error"] = "CAN driver did not start (no CAN on this board, or an unsupported bit rate)";
      serializeJson(doc, out);
      return out;
    }
  }
  update();  // the frames queued since the last loop() tick
  uint32_t now = millis();
  g.last_request_ms = now;

  CanStats stats = can_bus::stats();
  doc["ok"] = true;
  doc["bitrate"] = g.bitrate;
  doc["open_ms"] = now - g.opened_ms;
  doc["frames"] = g.frames;
  doc["piper_frames"] = g.piper_frames;
  doc["fps"] = g.rate_fps;
  doc["last_frame_ms"] = age(g.frames > 0, g.last_frame_ms, now);
  if (g.same_id_run >= 50) doc["repeating_id"] = g.last_id;
  doc["bus_errors"] = stats.bus_errors;
  doc["rx_missed"] = stats.rx_missed;

  if (g.status) {
    JsonObject s = doc["status"].to<JsonObject>();
    s["age_ms"] = now - g.status_ms;
    s["ctrl_mode"] = g.ctrl_mode;
    s["arm_status"] = g.arm_status;
    s["mode_feed"] = g.mode_feed;
    s["teach"] = g.teach;
    s["motion"] = g.motion;
    s["limit_bits"] = g.limit_bits;
    s["comm_bits"] = g.comm_bits;
  } else {
    doc["status"] = nullptr;
  }

  JsonArray joints = doc["joints"].to<JsonArray>();
  for (const Joint &j : g.joints) {
    JsonObject o = joints.add<JsonObject>();
    if (j.angle) {
      o["deg"] = j.angle_mdeg / 1000.0;
      o["angle_age_ms"] = now - j.angle_ms;
    }
    if (j.fast) {
      o["speed_rad_s"] = j.speed_mrad_s / 1000.0;
      o["current_a"] = j.current_ma / 1000.0;
      o["fast_age_ms"] = now - j.fast_ms;
    }
    if (j.slow) {
      o["volt"] = j.volt_dv / 10.0;
      o["driver_c"] = j.driver_c;
      o["motor_c"] = j.motor_c;
      o["flags"] = j.driver_flags;
      o["slow_age_ms"] = now - j.slow_ms;
    }
  }

  if (g.gripper) {
    JsonObject o = doc["gripper"].to<JsonObject>();
    o["mm"] = g.gripper_um / 1000.0;
    o["nm"] = g.gripper_mnm / 1000.0;
    o["flags"] = g.gripper_flags;
    o["age_ms"] = now - g.gripper_ms;
  } else {
    doc["gripper"] = nullptr;
  }
  serializeJson(doc, out);
  return out;
}

}  // namespace piper_watch
