// Project Cereb -- the LEAP Hand crawl gait, for the dashboard's Actions (action_tool.h).
//
// Index, Middle and Ring act as three legs, either in lockstep (sync) or 1/3 of a cycle apart
// (wave gait, one leg swinging at a time); the thumb is held as a fixed kickstand. A port of the
// project author's leap_hand_walk.py (`--mode walk`, with or without `--sync`; Apache-2.0, in
// their LEAP_Hand_API fork: https://github.com/jrklab/LEAP_Hand_API/blob/leaphand_bringup/python/leap_hand_walk.py).
// host/tests/reference/compare_leap_crawl.py checks this file against it
// tick for tick when that script is present.
//
// Deliberately dependency-free (no Arduino.h), like motor/feetech_packet.h, so it compiles and
// runs natively for that comparison and for firmware/test/native/sim_leap_crawl.cpp.
#pragma once

#include <cstdint>

namespace leap_crawl {

constexpr int kJoints = 16;  // Dynamixel IDs 0-15: Index 0-3, Middle 4-7, Ring 8-11, Thumb 12-15

// Angles in "allegro" degrees: 0 is the open hand, positive curls a joint closed. The hand's own
// servo angle is that plus pi (allegroDegToRealRad()).
constexpr float kHipMinDeg = -5.0f;      // reaching forward: start of stance, end of swing
constexpr float kHipMaxDeg = 110.0f;     // curled back: end of stance, start of swing
constexpr float kKneeStanceDeg = 10.0f;  // extended, foot planted
constexpr float kKneeSwingDeg = 55.0f;   // flexed, foot lifted
constexpr float kAnkleDeg = 20.0f;       // fixed DIP curl
// Thumb kickstand: Side, Forward, PIP, DIP. leap_hand_walk.py asks for -75.3 on the PIP, past
// where the hand's PIP joint stops (about -68.75); this is what the joint actually reaches.
constexpr float kThumbPoseDeg[4] = {91.1f, -23.5f, -68.7549f, -68.5f};
constexpr float kDutyFactor = 2.0f / 3.0f;
constexpr float kMaxSlewDegPerS = 400.0f;
// Seconds per gait cycle (leap_hand_walk.py --cycle-period 1). At 1 s the hip's swing-back
// would need up to ~540 deg/s, so kMaxSlewDegPerS clips the fastest part of each swing.
constexpr float kCyclePeriodS = 1.0f;
constexpr float kControlHz = 50.0f;

// The full 16-joint pose in allegro degrees at `global_phase` (cycles; wraps).
//   synchronized=false: wave gait, legs 1/3 of a cycle apart.
//   synchronized=true: all three legs stance and swing together.
void poseDeg(float global_phase, bool synchronized, float out_deg[kJoints]);

// All three legs planted forward, thumb at its kickstand: how a run ends.
void standPoseDeg(float out_deg[kJoints]);

// Allegro degrees -> the hand's servo radians (+pi), clipped to the gait's own envelope
// (kEnvelopeMarginDeg around what the gait commands), so a bug can't send a joint anywhere the
// gait never goes.
constexpr float kEnvelopeMarginDeg = 10.0f;
void allegroDegToRealRad(const float deg[kJoints], float out_rad[kJoints]);

// The open hand, in servo radians: every joint at pi, the side joints (0, 4, 8) at 3.14. Where
// the start ramp goes before the gait begins.
void openPoseRealRad(float out_rad[kJoints]);

// Servo radians <-> Dynamixel position ticks (4096 per turn).
int32_t radToTicks(float rad);
float ticksToRad(int32_t ticks);

// Moves `current` toward `target`, at most `max_step` per joint.
void slewLimit(float current[kJoints], const float target[kJoints], float max_step);

}  // namespace leap_crawl
