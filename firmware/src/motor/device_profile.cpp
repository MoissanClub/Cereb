#include "device_profile.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include "cereb_log.h"

static MotorProtocolType parseMotorProtocolName(const char *name) {
  if (strcmp(name, "DYNAMIXEL_P2") == 0) return PROTOCOL_DYNAMIXEL_P2;
  if (strcmp(name, "FEETECH_STS") == 0) return PROTOCOL_FEETECH_STS;
  return PROTOCOL_MOCK;  // fail-safe default: never silently select a real motor protocol
}

bool loadDeviceProfile(const char *profile_name, DeviceProfile &out) {
  out = DeviceProfile();  // reset to safe all-mock defaults before attempting to load

  if (!LittleFS.begin(true)) {  // true = format if mount fails (expected on first boot)
    Log.println("[device_profile] LittleFS mount failed");
    return false;
  }

  char path[48];
  snprintf(path, sizeof(path), "/profiles/%s.json", profile_name);
  File f = LittleFS.open(path, "r");
  if (!f) {
    Log.printf("[device_profile] profile not found: %s\n", path);
    return false;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    Log.printf("[device_profile] JSON parse error in %s: %s\n", path, err.c_str());
    return false;
  }

  out.device_type = static_cast<DeviceType>(doc["device_type"].as<uint8_t>());
  strlcpy(out.device_name, doc["device_name"] | "unnamed", sizeof(out.device_name));
  out.motor_protocol = parseMotorProtocolName(doc["motor_protocol"] | "MOCK");
  out.baud_rate = doc["baud_rate"] | 1000000;
  out.motor_rail_voltage_mv = doc["motor_rail_voltage_mv"] | 5000;

  uint8_t joint_count = doc["joint_count"] | 0;
  out.joint_count = joint_count > CEREB_MAX_JOINTS ? CEREB_MAX_JOINTS : joint_count;

  JsonArrayConst motor_ids = doc["motor_ids"];
  JsonArrayConst zero_offsets = doc["zero_offsets"];
  JsonArrayConst min_limits = doc["min_limits"];
  JsonArrayConst max_limits = doc["max_limits"];
  JsonArrayConst polarity_flags = doc["polarity_flags"];
  for (uint8_t i = 0; i < out.joint_count; i++) {
    out.motor_ids[i] = i < motor_ids.size() ? motor_ids[i].as<uint8_t>() : i;
    out.zero_offsets[i] = i < zero_offsets.size() ? zero_offsets[i].as<int16_t>() : 0;
    out.min_limits[i] = i < min_limits.size() ? min_limits[i].as<int16_t>() : -2048;
    out.max_limits[i] = i < max_limits.size() ? max_limits[i].as<int16_t>() : 2048;
    out.polarity_flags[i] = i < polarity_flags.size() ? polarity_flags[i].as<uint8_t>() : 0;
  }

  Log.printf("[device_profile] loaded '%s': device_type=%u protocol=%u joints=%u\n",
                out.device_name, out.device_type, out.motor_protocol, out.joint_count);
  return true;
}

MotorProtocol *createMotorProtocolFromProfile(const DeviceProfile &profile) {
  return createMotorProtocol(profile.motor_protocol);
}

const char *profileNameForDeviceType(DeviceType type) {
  switch (type) {
    case DEVICE_SO101_ARM: return "so101";
    case DEVICE_LEAP_HAND: return "leaphand";
    default:               return "mock6";
  }
}

void applyDeviceTypeDefaults(DeviceType type, DeviceProfile &out) {
  out = DeviceProfile();
  out.device_type = type;
  switch (type) {
    case DEVICE_SO101_ARM:
      strlcpy(out.device_name, "so101-default", sizeof(out.device_name));
      out.motor_protocol = PROTOCOL_FEETECH_STS;
      out.joint_count = 6;
      break;
    case DEVICE_LEAP_HAND:
      strlcpy(out.device_name, "leaphand-default", sizeof(out.device_name));
      out.motor_protocol = PROTOCOL_DYNAMIXEL_P2;
      out.joint_count = 16;
      // Matches the official LEAP Hand API's own DynamixelClient baud rate (leap-hand/LEAP_Hand_API,
      // python/main.py) -- not the DeviceProfile default of 1000000 used for SO-101/STS3215.
      out.baud_rate = 4000000;
      break;
    default:
      strlcpy(out.device_name, "mock-default", sizeof(out.device_name));
      out.motor_protocol = PROTOCOL_MOCK;
      out.joint_count = 6;
      break;
  }
  for (uint8_t i = 0; i < out.joint_count; i++) {
    out.motor_ids[i] = i;
    out.min_limits[i] = -2048;
    out.max_limits[i] = 2048;
  }
}
