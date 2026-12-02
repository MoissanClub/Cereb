#include "settings_store.h"

#include <Preferences.h>

namespace {
constexpr const char *kNamespace = "cereb";
}  // namespace

void loadSettings(CerebSettings &out) {
  Preferences prefs;
  prefs.begin(kNamespace, true);  // read-only
  out.device_role = static_cast<DeviceRole>(prefs.getUChar("devrole", DEVICE_ROLE_NODE));
  out.role_pinned = static_cast<Role>(prefs.getUChar("role", ROLE_UNCONFIGURED));
  out.device_type = static_cast<DeviceType>(prefs.getUChar("devtype", DEVICE_MOCK));
  out.node_mode = static_cast<NodeWorkingMode>(prefs.getUChar("nodemode", NODE_MODE_PAIRED));
  // Mock (no motors) only means something in paired mode; elsewhere it was just the default.
  if (out.device_type == DEVICE_MOCK && out.node_mode != NODE_MODE_PAIRED) out.device_type = DEVICE_OTHER;
  if (out.node_mode > NODE_MODE_PAIRED) out.node_mode = NODE_MODE_PAIRED;  // 3: controller, removed
  out.hub_mode = static_cast<HubMode>(prefs.getUChar("hubmode", HUB_MODE_BRIDGE));
  out.baud_rate = prefs.getUInt("baud", 1000000);
  out.motor_bus = static_cast<MotorBus>(prefs.getUChar("motorbus", MOTOR_BUS_TTL));
  out.can_bitrate = prefs.getUInt("canrate", 1000000);
  out.group = prefs.getUChar("group", 0);
  out.channel = prefs.getUChar("channel", 0);
  out.wifi_band = static_cast<RadioBand>(prefs.getUChar("band", RADIO_BAND_2G));
  // isKey() first: a missing string key would log an error on every boot.
  auto str = [&](const char *key, char *out, size_t len) {
    if (prefs.isKey(key)) prefs.getString(key, out, len);
  };
  str("dongssid", out.dongle_ssid, sizeof(out.dongle_ssid));
  str("dongpass", out.dongle_pass, sizeof(out.dongle_pass));
  out.dongle_band = static_cast<DongleBand>(prefs.getUChar("dongband", DONGLE_BAND_AUTO));
  str("hotssid", out.hotspot_ssid, sizeof(out.hotspot_ssid));
  str("hotpass", out.hotspot_pass, sizeof(out.hotspot_pass));
  out.configured = prefs.getBool("configured", false);
  prefs.end();
}

void saveSettings(const CerebSettings &in) {
  Preferences prefs;
  prefs.begin(kNamespace, false);  // read-write
  prefs.putUChar("devrole", in.device_role);
  prefs.putUChar("role", in.role_pinned);
  prefs.putUChar("devtype", in.device_type);
  prefs.putUChar("nodemode", in.node_mode);
  prefs.putUChar("hubmode", in.hub_mode);
  prefs.putUInt("baud", in.baud_rate);
  prefs.putUChar("motorbus", in.motor_bus);
  prefs.putUInt("canrate", in.can_bitrate);
  prefs.putUChar("group", in.group);
  prefs.putUChar("channel", in.channel);
  prefs.putUChar("band", in.wifi_band);
  prefs.putString("dongssid", in.dongle_ssid);
  prefs.putString("dongpass", in.dongle_pass);
  prefs.putUChar("dongband", in.dongle_band);
  prefs.putString("hotssid", in.hotspot_ssid);
  prefs.putString("hotpass", in.hotspot_pass);
  prefs.putBool("configured", in.configured);
  prefs.end();
}
