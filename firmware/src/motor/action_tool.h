// Project Cereb -- Actions (dashboard Tools tab, Configuration Mode): built-in programs a node
// runs on its own robot, started and stopped from the page. Each action belongs to one Arm type
// (device_type); the page lists only those for the Arm type picked on Setup. So far: the LEAP
// Hand crawl, in two gaits (leap_crawl_gait.h).
//
// A run: set the motors up (current-based position mode, gains, current limit; each goal set to
// where the motor is before torque comes on, so nothing jumps), ramp to the open hand, crawl for
// 30 s, then move to a standing pose and hold it with torque on. Nothing moves until Start.
//
// While a run is going, the page asks for the state about twice a second. If it stops asking for
// 1.5 s (phone locked, WiFi gone), the run ends as Stop would: the hand stands and holds. Relax
// turns torque off; so does leaving Configuration Mode (release()).
//
// Dynamixel Protocol 2.0 on the TTL or RS-485 bus, at the action's own baud rate (the LEAP
// Hand's 4,000,000), whatever the Setup tab's Baud rate. Not for CAN.
#pragma once

#include <Arduino.h>

namespace action_tool {

// Handles one /api/action request (JSON body, see web_gateway.cpp) and returns the JSON answer.
String handleJson(const String &body);

// USB serial in Configuration Mode: "action crawl|wave|stop|relax|check|status". A run started
// here isn't watched by the 1.5 s timeout. Prints its own answer.
void handleSerial(const String &args, bool rs485);

// Every loop() tick in Configuration Mode: the run's next step and the 1.5 s watch.
void update();

// Torque off, bus closed. Safe to call when nothing is open.
void release();

// True while the action has the motor bus with torque on (running or holding): the bus scan and
// the servo test must not take the bus then.
bool holding();

}  // namespace action_tool
