// Project Cereb -- Teach and replay (dashboard Tools tab, Actions, Configuration Mode): an SO-101
// arm records a motion moved by hand, then plays it back.
//
// - Record: torque off, the arm's pose read 50 times a second, up to 30 s, into one of 3 slots
//   kept on flash (LittleFS, /teach/N.bin). Poses are lerobot-normalized (arm_calibration.h),
//   so a recording made on one arm plays on another with its own calibration.
// - Play (once or in a loop): set up like lerobot's SO follower (So101Arm::engage(): goal =
//   present position before torque), move to the first pose at the follower's soft-start speed,
//   then play at the recorded speed, and hold the last pose. A loop goes back to the first pose
//   the same gentle way.
// - Watched like the other tools: if the page stops asking for 1.5 s, a recording stops (and is
//   saved) and a replay stops and holds. Relax turns torque off; so does leaving Configuration
//   Mode (release()).
// - Download / upload a slot as CSV: a header, then one row per frame, 50 a second, of the six
//   normalized joints (shoulder_pan .. wrist_roll -100..100, gripper 0..100).
//
// The SO-101's IDs 1-6 at 1,000,000 baud, TTL or RS-485. Needs the arm calibrated with lerobot
// (the range in each servo's position limits).
#pragma once

#include <Arduino.h>

namespace teach_replay {

constexpr int kSlots = 3;

// Handles one /api/teach request (JSON body, see web_gateway.cpp) and returns the JSON answer.
String handleJson(const String &body);

// GET /api/teach/csv?slot=N: calls `emit` with the slot's CSV, a piece at a time. False if the
// slot is empty or out of range.
bool csv(int slot, void (*emit)(const char *text, void *ctx), void *ctx);

// POST /api/teach/csv?slot=N, as a file upload: begin, the file's bytes in pieces, end. end()
// saves it to the slot and returns "" or the error.
void uploadBegin(int slot);
void uploadChunk(const uint8_t *data, size_t len);
String uploadEnd();

// Every loop() tick in Configuration Mode: the next frame, and the 1.5 s watch.
void update();

// Torque off, bus closed, buffer freed. Safe to call when nothing is open.
void release();

// True while it has the motor bus (recording, replaying or holding with torque on): the scan,
// the servo test and the other actions must not take the bus then.
bool holding();

}  // namespace teach_replay
