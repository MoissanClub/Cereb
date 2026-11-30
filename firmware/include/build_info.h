// Project Cereb -- what this firmware image is and what it was built for. Shown at boot, on
// the dashboard (/api/info) and checked by OTA updates (web_gateway.cpp's /api/ota).
//
// A firmware image carries the same facts as a plain-text marker (kImageMarker below) that
// host/ota_update.py and the dashboard's upload page find in the .bin before uploading; the
// board refuses an image whose board or hardware version differs from its own.
#pragma once

#include "config.h"

#ifndef CEREB_FIRMWARE_VERSION
#define CEREB_FIRMWARE_VERSION "dev"
#endif

// Board revision: the board's own, set as the default by each board header ("v2" for the Cereb
// carrier v2, "v1" for Seeed's bus servo board, "A" for the Waveshare HAT); override it with a build flag
// (-D CEREB_HARDWARE_VERSION=\"v2\") when a new revision needs its own image. The board itself
// (CEREB_BOARD_ID/_NAME) comes from include/boards/, via config.h.
#ifndef CEREB_HARDWARE_VERSION
#define CEREB_HARDWARE_VERSION CEREB_HARDWARE_VERSION_DEFAULT
#endif

#define CEREB_STR_(x) #x
#define CEREB_STR(x) CEREB_STR_(x)

// Searchable in the .bin: "CEREB-IMAGE;board=...;hw=...;fw=...;proto=...;" -- keep the format
// in step with host/ota_update.py and the dashboard's upload script.
#define CEREB_IMAGE_MARKER                                                       \
  "CEREB-IMAGE;board=" CEREB_BOARD_ID ";hw=" CEREB_HARDWARE_VERSION             \
  ";fw=" CEREB_FIRMWARE_VERSION ";proto=" CEREB_STR(CEREB_PROTOCOL_VERSION) ";"

// When this image was built, "YYYY-MM-DD HH:MM:SS" local time. version.py writes it into
// src/system/build_time.cpp (not in git) at the start of every build, so it changes on every build
// even when only some files are recompiled -- unlike __DATE__/__TIME__, which keep the time
// their own file was last compiled.
extern const char kBuildTime[];
