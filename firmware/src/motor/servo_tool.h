// Project Cereb -- "Test a servo" (dashboard Tools tab, Configuration Mode): watch one servo's
// position, load, speed, voltage and temperature, and move it with a slider.
//
// One servo at a time, picked from the scan's results (protocol, baud rate, ID). Torque starts
// off, so turning the joint by hand writes nothing. Turning torque on first sets the goal to the
// present position, so nothing jumps; goals are clamped to the servo's own position limits and
// move at the speed limit the page sets, under its torque limit (Feetech).
//
// If the page stops asking for 1.5 s (phone locked, WiFi gone) while torque is on, the servo
// stops where it is and keeps holding: letting go would drop a raised arm. Releasing (the page's
// button, closing the card, or any reboot out of Configuration Mode) turns torque off and puts
// back the speed and torque limits it found, so Run Mode starts from the servo's own settings.
//
// Feetech STS (SO-101's STS3215) and Dynamixel X (Protocol 2.0, position mode). Not for CAN.
#pragma once

#include <Arduino.h>

namespace servo_tool {

// Handles one /api/servo request (JSON body, see web_gateway.cpp) and returns the JSON answer:
// {"ok":true, state...} or {"ok":false,"error":"..."}.
String handleJson(const String &body);

// Every loop() tick in Configuration Mode: the 1.5 s hold.
void update();

// Torque off, limits restored, bus closed. Safe to call when nothing is open.
void release();

// True while a servo is open with torque on (the bus scan must not take the bus then).
bool holding();

}  // namespace servo_tool
