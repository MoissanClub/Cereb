// Project Cereb -- "Watch a PiPER" (dashboard Tools tab, Configuration Mode, Motor bus CAN): the
// AgileX PiPER's own feedback, decoded live. Receive only: the CAN driver runs listen-only, so it
// never transmits, not even an ACK. It can't enable, disable or move the arm, and it is safe on a
// live arm, also while piper_sdk drives it through another node.
//
// The arm streams its feedback on its own (docs/roadmap.md, "Testing on the PiPER"), formats as
// piper_sdk 0.6.2 decodes them, big-endian:
//   0x2A1        status: control mode, arm status, motion mode, teach, motion, error bits
//   0x2A5-0x2A7  joint angles, int32 0.001 deg, two joints per frame
//   0x2A8        gripper: int32 0.001 mm, int16 0.001 N*m, status bits
//   0x251-0x256  each joint motor, fast: speed int16 0.001 rad/s, current uint16 0.001 A
//   0x261-0x266  each joint driver, slow: voltage 0.1 V, driver and motor temperature, status bits
//
// Listen-only needs another node to ACK the arm's frames (piper_sdk's adapter, or a follower
// setup). With nothing else on the bus the arm repeats one frame (0x2A4) and the panel says so.
#pragma once

#include <Arduino.h>

namespace piper_watch {

// One /api/piper request: {"can_bitrate":N} opens (or keeps) the listener at that rate and
// returns what it has heard; {"release":true} closes it. See piper_watch.cpp for the answer.
String handleJson(const String &body);

// Every loop() tick in Configuration Mode: takes the received frames; closes after 5 s without a
// request.
void update();

// Stops the listener (another CAN check needs the driver). Safe when nothing is open.
void release();

}  // namespace piper_watch
