// Project Cereb -- over-the-air firmware updates (docs/architecture.md §6.6).
//
// An image is uploaded to the Configuration AP Mode dashboard (web_gateway.cpp's /api/ota) and
// written into the spare app slot (default.csv's app0/app1); the board then boots it on trial.
// The bootloader keeps it only once otaLoop() has seen it run for kHealthyAfterMs: a new image
// that crashes (reboot loop) before then is rolled back to the previous one on the next reset;
// one that hangs is rolled back at the next power cycle or reset. A USB-flashed image is never on trial.
#pragma once

#include <Arduino.h>

// Call once early in setup(): prints the running slot and whether this boot is a trial.
void otaBootReport();

// Call every loop() iteration: confirms a trial image once it has run long enough.
void otaLoop();

bool otaTrialPending();          // this boot is an unconfirmed OTA image
const char *otaRunningSlot();    // "app0" / "app1"
const char *otaImageMarker();    // build_info.h's CEREB_IMAGE_MARKER, kept in the image
