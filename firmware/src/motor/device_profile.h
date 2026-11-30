// Project Cereb -- data-driven device profile loader (docs/architecture.md §6.2). Adding a
// new device that uses an already-supported motor protocol is: write a new profile JSON
// under data/profiles/, flash nothing.
#pragma once

#include "config.h"
#include "motor_bus.h"

struct DeviceProfile {
  DeviceType         device_type = DEVICE_MOCK;
  char               device_name[32] = {0};
  MotorProtocolType  motor_protocol = PROTOCOL_MOCK;
  uint32_t           baud_rate = 1000000;
  uint16_t           motor_rail_voltage_mv = 5000;
  uint8_t            joint_count = 0;
  uint8_t            motor_ids[CEREB_MAX_JOINTS] = {0};
  int16_t            zero_offsets[CEREB_MAX_JOINTS] = {0};
  int16_t            min_limits[CEREB_MAX_JOINTS] = {0};
  int16_t            max_limits[CEREB_MAX_JOINTS] = {0};
  uint8_t            polarity_flags[CEREB_MAX_JOINTS] = {0};
};

// Loads /profiles/<profile_name>.json from LittleFS into `out`. Returns false (and leaves
// `out` at its safe all-mock defaults) if the file is missing or fails to parse -- this
// deliberately never silently selects a real motor protocol on a parse failure.
bool loadDeviceProfile(const char *profile_name, DeviceProfile &out);

// Profile filename (without .json) to try loading for a device type selected via the web
// dashboard / settings_store.h, e.g. DEVICE_SO101_ARM -> "so101".
const char *profileNameForDeviceType(DeviceType type);

// Safe defaults to fall back to when `type` has no profile JSON on LittleFS yet (expected for
// SO-101/Leap Hand until their calibration profiles are written -- docs/history/bring-up-notes.md §7
// Phase 2). Keeps the user's arm-type selection meaningful and persisted even before a real
// profile exists, while motor_protocol stays whatever that type's still-stub MotorProtocol is.
void applyDeviceTypeDefaults(DeviceType type, DeviceProfile &out);

// Convenience: createMotorProtocol() using the profile's motor_protocol field.
MotorProtocol *createMotorProtocolFromProfile(const DeviceProfile &profile);
