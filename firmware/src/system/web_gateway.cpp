#include "web_gateway.h"

#include <ArduinoJson.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_wifi.h>

#include "build_info.h"
#include "dashboard_html.h"
#include "motor/bus_scan.h"
#include "motor/can_bitrate.h"
#include "motor/can_check.h"
#include "motor/rs485_check.h"
#include "motor/piper_watch.h"
#include "motor/action_tool.h"
#include "motor/teach_replay.h"
#include "motor/servo_tool.h"
#include "motor/uart_bus.h"
#include "ota.h"
#include "mesh/radio_channel.h"
#include "cereb_log.h"
#include "diagnostics.h"


void WebGateway::begin() {
  // The channel scan takes ~1.5 s. It runs in the background and update() brings the SoftAP up
  // when it finishes, so loop() -- and the BOOT-button mode selection -- runs from the start of
  // Configuration Mode instead of after the scan.
  startChannelScan();
  Log.println("[web_gateway] scanning WiFi channels in the background; BOOT button ready");

  server_.on("/", [this]() { handleRoot(); });
  server_.on("/api/status", [this]() { handleStatus(); });
  server_.on("/api/settings", HTTP_GET, [this]() { handleSettingsGet(); });
  server_.on("/api/settings", HTTP_POST, [this]() { handleSettingsPost(); });
  server_.on("/api/led", HTTP_POST, [this]() { handleLedPost(); });
  server_.on("/api/info", HTTP_GET, [this]() { handleInfo(); });
  server_.on("/api/diagnostics", HTTP_GET, [this]() { handleDiagnostics(); });
  server_.on("/api/diagnostics/clear", HTTP_POST, [this]() { handleDiagnosticsClear(); });
  server_.on("/api/coredump", HTTP_GET, [this]() { handleCoreDump(); });
  server_.on("/api/scan_bus", HTTP_POST, [this]() { handleScanBus(); });
  server_.on("/api/can_selftest", HTTP_POST, [this]() { handleCanSelfTest(); });
  server_.on("/api/can_listen", HTTP_POST, [this]() { handleCanListen(); });
  server_.on("/api/piper", HTTP_POST, [this]() { handlePiper(); });
  server_.on("/api/rs485_selftest", HTTP_POST, [this]() { handleRs485SelfTest(); });
  server_.on("/api/servo", HTTP_POST, [this]() { handleServo(); });
  server_.on("/api/action", HTTP_POST, [this]() { handleAction(); });
  server_.on("/api/teach", HTTP_POST, [this]() { handleTeach(); });
  server_.on("/api/teach/csv", HTTP_GET, [this]() { handleTeachCsv(); });
  server_.on("/api/teach/csv", HTTP_POST, [this]() { handleTeachUploadDone(); }, [this]() { handleTeachUpload(); });
  server_.on("/api/reboot", HTTP_POST, [this]() { handleReboot(); });
  server_.on("/api/ota", HTTP_POST, [this]() { handleOtaDone(); }, [this]() { handleOtaUpload(); });
}

// Active scan of 2.4 GHz only, 120 ms per channel: ~1.5 s. The SoftAP is always on 2.4 GHz,
// so that's the only band whose channels matter. A C5 otherwise scanned its 5 GHz channels too,
// up to 300 ms each: over 12 s, past kScanTimeoutMs, so it scanned twice and fell back to
// channel 6 after 24 s (2026-10-30). Probe responses come within ms, beacons every ~100 ms.
void WebGateway::startChannelScan() {
#if CEREB_HAS_5G
  esp_wifi_set_band_mode(WIFI_BAND_MODE_2G_ONLY);
#endif
  WiFi.scanNetworks(/*async=*/true, /*show_hidden=*/false, /*passive=*/false, /*max_ms_per_chan=*/120);
  scan_started_ms_ = millis();
}

void WebGateway::startSoftAp(int16_t scan_result) {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char ssid[32];
  snprintf(ssid, sizeof(ssid), "Cereb-%02X%02X", mac[4], mac[5]);
  WiFi.softAP(ssid, nullptr, quietestChannel(scan_result, /*avoid_channel_1=*/true));
  server_.begin();
  ap_up_ = true;
  Log.printf("[web_gateway] SoftAP '%s' up at %s\n", ssid, WiFi.softAPIP().toString().c_str());
}

void WebGateway::update() {
  if (!ap_up_) {
    // Waits for the scan's own done bit rather than polling WiFi.scanComplete(), which declares a
    // background scan failed once it has run 20 x the per-channel time (6 s) -- scans here
    // sometimes take longer. Once done, scanComplete() just returns the count.
    constexpr uint32_t kScanTimeoutMs = 12000;  // then give up and use the default channel
    bool done = WiFiGenericClass::getStatusBits() & WIFI_SCAN_DONE_BIT;
    if (!done && millis() - scan_started_ms_ < kScanTimeoutMs) return;
    int16_t n = done ? WiFi.scanComplete() : WIFI_SCAN_FAILED;
    if (n < 0 && !scan_retried_) {  // never finished: one more try
      scan_retried_ = true;
      WiFi.scanDelete();
      Log.println("[web_gateway] channel scan didn't finish -- retrying once");
      startChannelScan();
      return;
    }
    startSoftAp(n);
    return;
  }
  server_.handleClient();
  servo_tool::update();
  action_tool::update();
  teach_replay::update();
  piper_watch::update();
}

void WebGateway::handleRoot() {
  // Every board serves this at the same 192.168.4.1 -- never let a browser show a saved copy
  // from another board or an older firmware.
  server_.sendHeader("Cache-Control", "no-store");
  server_.send(200, "text/html", kDashboardHtml);
}

void WebGateway::setButtonSelection(const String &mode, const String &note) {
  button_mode_ = mode;
  button_note_ = note;
}

void WebGateway::handleStatus() {
  JsonDocument doc;
  // Visible proof-of-life for the dashboard (ticks every poll) -- otherwise a frozen page
  // (lost WiFi, a crashed board, a stale browser tab) looks identical to a live one, since
  // everything else here is static text once a board's state stops changing.
  doc["uptime_s"] = millis() / 1000;
  doc["button_mode"] = button_mode_;
  doc["button_note"] = button_note_;
  doc["mac"] = WiFi.macAddress();  // this unit's own MAC, usable as a stable arm ID

  String out;
  serializeJson(doc, out);
  server_.send(200, "application/json", out);
}

namespace {
const char *roleName(Role r) {
  switch (r) {
    case ROLE_LEADER:   return "LEADER";
    case ROLE_FOLLOWER: return "FOLLOWER";
    default:            return "AUTO";
  }
}
const char *deviceTypeName(DeviceType t) {
  switch (t) {
    case DEVICE_SO101_ARM: return "SO101_ARM";
    case DEVICE_LEAP_HAND: return "LEAP_HAND";
    case DEVICE_OTHER:     return "OTHER";
    default:               return "MOCK";
  }
}
const char *deviceRoleName(DeviceRole r) { return r == DEVICE_ROLE_HUB ? "HUB" : "NODE"; }
const char *nodeModeName(NodeWorkingMode m) {
  switch (m) {
    case NODE_MODE_WIRED:      return "WIRED";
    case NODE_MODE_WIRELESS:   return "WIRELESS";
    default:                   return "PAIRED";
  }
}
const char *hubModeName(HubMode m) {
  switch (m) {
    case HUB_MODE_MONITOR: return "MONITOR";
    case HUB_MODE_DONGLE:  return "DONGLE";
    case HUB_MODE_HOTSPOT: return "HOTSPOT";
    default:               return "BRIDGE";
  }
}
const char *motorBusName(MotorBus b) {
  switch (b) {
    case MOTOR_BUS_RS485: return "RS485";
    case MOTOR_BUS_CAN:   return "CAN";
    default:              return "TTL";
  }
}
}  // namespace

void WebGateway::fillSettings(JsonObject doc) {
  CerebSettings settings;
  loadSettings(settings);

  doc["mac"] = WiFi.macAddress();
  doc["configured"] = settings.configured;  // false until the first save: Save stays available
  doc["device_role"] = deviceRoleName(settings.device_role);
  doc["role_pinned"] = roleName(settings.role_pinned);
  doc["device_type"] = deviceTypeName(settings.device_type);
  doc["baud_rate"] = settings.baud_rate;
  doc["motor_bus"] = motorBusName(settings.motor_bus);
  doc["can_bitrate"] = settings.can_bitrate;
  doc["node_mode"] = nodeModeName(settings.node_mode);
  doc["hub_mode"] = hubModeName(settings.hub_mode);
  doc["group"] = settings.group;
  doc["channel"] = settings.channel;
  doc["wifi_band"] = settings.wifi_band == RADIO_BAND_5G ? "5G" : "2G";
  // The dongle's and the hotspot's networks. Passwords never leave the board.
  doc["dongle_ssid"] = settings.dongle_ssid;
  doc["dongle_pass_set"] = settings.dongle_pass[0] != 0;
  doc["dongle_band"] = settings.dongle_band == DONGLE_BAND_5G   ? "5G"
                       : settings.dongle_band == DONGLE_BAND_2G ? "2G"
                                                                : "AUTO";
  doc["hotspot_ssid"] = settings.hotspot_ssid;
  doc["hotspot_pass_set"] = settings.hotspot_pass[0] != 0;

}

void WebGateway::handleSettingsGet() {
  JsonDocument doc;
  fillSettings(doc.to<JsonObject>());
  String out;
  serializeJson(doc, out);
  server_.send(200, "application/json", out);
}

void WebGateway::handleScanBus() {
  if (!freeMotorBus()) return;
  // On the UART bus the form shows (TTL or RS-485), not necessarily the saved one.
  JsonDocument doc;
  bool rs485 = !deserializeJson(doc, server_.arg("plain")) && strcmp(doc["motor_bus"] | "TTL", "RS485") == 0;
  uart_bus::Kind saved = uart_bus::selected();
  uart_bus::select(rs485 ? uart_bus::Kind::kRs485 : uart_bus::Kind::kTtl);
  Log.printf("[web_gateway] scanning the %s motor bus (ping/read only)...\n",
                uart_bus::selected() == uart_bus::Kind::kRs485 ? "RS-485" : "TTL");
  String json = runBusScanJson();
  if (uart_bus::selected() == uart_bus::Kind::kRs485) uart_bus::releaseGates();
  uart_bus::select(saved);
  Log.printf("[web_gateway] scan done: %s\n", json.c_str());
  server_.send(200, "application/json", json);
}

// CAN checks (motor/can_check.h) at the bit rate the form shows, not the saved one.
uint32_t WebGateway::requestedCanBitrate() {
  JsonDocument doc;
  uint32_t bitrate = 1000000;
  if (!deserializeJson(doc, server_.arg("plain"))) bitrate = doc["can_bitrate"] | bitrate;
  return bitrate;
}

void WebGateway::handleCanSelfTest() {
  uint32_t bitrate = requestedCanBitrate();
  Log.printf("[web_gateway] CAN self-test at %lu bit/s...\n", static_cast<unsigned long>(bitrate));
  String json = runCanSelfTestJson(bitrate);
  Log.printf("[web_gateway] CAN self-test: %s\n", json.c_str());
  server_.send(200, "application/json", json);
}

void WebGateway::handleCanListen() {
  Log.println("[web_gateway] CAN listen, every bit rate (receive only)...");
  String json = runCanListenJson();
  Log.printf("[web_gateway] CAN listen: %s\n", json.c_str());
  server_.send(200, "application/json", json);
}

namespace {
// The tools that open the motor bus -- the servo test (motor/servo_tool.h), the LEAP Hand actions
// (motor/action_tool.h), teach and replay (motor/teach_replay.h) -- one at a time. One that is
// holding (torque on, or running) keeps the bus and the others are refused with the reason; one
// that isn't is closed before another starts. `except`: the tool asking.
enum class BusTool { kNone, kServo, kAction, kTeach };
const char *takeBus(BusTool except) {
  if (except != BusTool::kServo && servo_tool::holding()) return "a servo test is holding; release it first";
  if (except != BusTool::kAction && action_tool::holding()) return "an action is holding the hand; relax it first";
  if (except != BusTool::kTeach && teach_replay::holding()) return "teach and replay has the arm; stop or relax it first";
  if (except != BusTool::kServo) servo_tool::release();
  if (except != BusTool::kAction) action_tool::release();
  if (except != BusTool::kTeach) teach_replay::release();
  return nullptr;
}
// True if a request's JSON body names one of `keys` (a command, not just a status query).
bool hasCommand(const String &body, std::initializer_list<const char *> keys) {
  for (const char *k : keys)
    if (body.indexOf(String("\"") + k + "\"") >= 0) return true;
  return false;
}
String busError(const char *reason) { return String("{\"ok\":false,\"error\":\"") + reason + "\"}"; }
}  // namespace

// The scan and the RS-485 check restart the bus UART: refused (409) while a tool holds it.
bool WebGateway::freeMotorBus() {
  if (const char *reason = takeBus(BusTool::kNone)) {
    server_.send(409, "application/json", String("{\"error\":\"") + reason + "\"}");
    return false;
  }
  return true;
}

// Reboot without saving: a configured board starts Run Mode with its settings as they are (one
// never saved comes back here, so the page offers Save instead).
void WebGateway::handleReboot() {
  servo_tool::release();
  action_tool::release();
  teach_replay::release();
  Log.println("[web_gateway] reboot requested, settings unchanged");
  server_.send(200, "application/json", "{\"rebooting\":true}");
  // As in handleOtaDone(): close the connection and give the radio time to get the reply out.
  server_.client().stop();
  delay(1000);
  ESP.restart();
}

void WebGateway::handlePiper() {
  server_.sendHeader("Cache-Control", "no-store");
  server_.send(200, "application/json", piper_watch::handleJson(server_.arg("plain")));
}

void WebGateway::handleServo() {
  server_.sendHeader("Cache-Control", "no-store");
  if (const char *reason = takeBus(BusTool::kServo)) {
    server_.send(200, "application/json", busError(reason));
    return;
  }
  server_.send(200, "application/json", servo_tool::handleJson(server_.arg("plain")));
}

void WebGateway::handleAction() {
  server_.sendHeader("Cache-Control", "no-store");
  const String body = server_.arg("plain");
  // A status query ({}) leaves the bus to whoever has it; a command takes it.
  if (hasCommand(body, {"start", "check"})) {
    if (const char *reason = takeBus(BusTool::kAction)) {
      server_.send(200, "application/json", busError(reason));
      return;
    }
  }
  server_.send(200, "application/json", action_tool::handleJson(body));
}

void WebGateway::handleTeach() {
  server_.sendHeader("Cache-Control", "no-store");
  const String body = server_.arg("plain");
  if (hasCommand(body, {"record", "play"})) {
    if (const char *reason = takeBus(BusTool::kTeach)) {
      server_.send(200, "application/json", busError(reason));
      return;
    }
  }
  server_.send(200, "application/json", teach_replay::handleJson(body));
}

// A slot as CSV, sent in pieces as it's formatted (a 30 s recording is about 60 KB of text).
void WebGateway::handleTeachCsv() {
  int slot = server_.arg("slot").toInt();
  struct Out {
    WebServer *server;
    String buf;
  } out{&server_, String()};
  bool started = false;
  auto emit = [](const char *text, void *ctx) {
    Out *o = static_cast<Out *>(ctx);
    o->buf += text;
    if (o->buf.length() > 1024) {
      o->server->sendContent(o->buf);
      o->buf = "";
    }
  };
  server_.sendHeader("Cache-Control", "no-store");
  server_.sendHeader("Content-Disposition", "attachment; filename=\"cereb-teach-" + String(slot) + ".csv\"");
  server_.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server_.send(200, "text/csv", "");
  started = teach_replay::csv(slot, emit, &out);
  if (!started) out.buf = "# recording " + String(slot) + " is empty\n";
  if (out.buf.length()) server_.sendContent(out.buf);
  server_.sendContent("");  // end of the chunked reply
}

void WebGateway::handleTeachUpload() {
  HTTPUpload &up = server_.upload();
  if (up.status == UPLOAD_FILE_START) {
    const char *reason = takeBus(BusTool::kTeach);
    teach_replay::uploadBegin(reason ? 0 : server_.arg("slot").toInt());
  } else if (up.status == UPLOAD_FILE_WRITE) {
    teach_replay::uploadChunk(up.buf, up.currentSize);
  }
}

void WebGateway::handleTeachUploadDone() {
  String err = teach_replay::uploadEnd();
  server_.sendHeader("Cache-Control", "no-store");
  server_.send(200, "application/json", err.isEmpty() ? String("{\"ok\":true}") : busError(err.c_str()));
}

void WebGateway::handleRs485SelfTest() {
  if (!freeMotorBus()) return;
  Log.println("[web_gateway] RS-485 self-test...");
  String json = runRs485SelfTestJson(0);
  Log.printf("[web_gateway] RS-485 self-test: %s\n", json.c_str());
  server_.send(200, "application/json", json);
}

void WebGateway::handleSettingsPost() {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, server_.arg("plain"));
  if (err) {
    server_.send(400, "application/json", "{\"error\":\"invalid JSON\"}");
    return;
  }

  // Every named setting must be one of its listed names; a missing one takes its default. An
  // unknown name (a typo in a script's JSON, say) is refused with 400 and nothing is saved,
  // instead of quietly becoming the default.
  String bad;
  auto pick = [&](const char *key, const char *fallback,
                  std::initializer_list<std::pair<const char *, int>> names) {
    const char *value = doc[key] | fallback;
    for (const auto &n : names)
      if (strcmp(value, n.first) == 0) return n.second;
    if (bad.isEmpty()) {
      bad = String("{\"error\":\"unknown ") + key + " '" + value + "', expected one of:";
      for (const auto &n : names) bad += String(" ") + n.first;
      bad += "\"}";
    }
    return names.begin()->second;
  };

  CerebSettings settings;
  settings.device_role = static_cast<DeviceRole>(pick(
      "device_role", "NODE", {{"NODE", DEVICE_ROLE_NODE}, {"HUB", DEVICE_ROLE_HUB}}));
  settings.role_pinned = static_cast<Role>(pick(
      "role_pinned", "AUTO",
      {{"AUTO", ROLE_UNCONFIGURED}, {"LEADER", ROLE_LEADER}, {"FOLLOWER", ROLE_FOLLOWER}}));
  // Left out: MOCK in paired mode (as before OTHER existed), OTHER in the others.
  const char *mode_name = doc["node_mode"] | "PAIRED";
  settings.device_type = static_cast<DeviceType>(pick(
      "device_type", strcmp(mode_name, "PAIRED") == 0 ? "MOCK" : "OTHER",
      {{"MOCK", DEVICE_MOCK}, {"SO101_ARM", DEVICE_SO101_ARM}, {"LEAP_HAND", DEVICE_LEAP_HAND},
       {"OTHER", DEVICE_OTHER}}));

  settings.baud_rate = doc["baud_rate"] | 1000000;

  settings.node_mode = static_cast<NodeWorkingMode>(pick(
      "node_mode", "PAIRED",
      {{"WIRED", NODE_MODE_WIRED}, {"WIRELESS", NODE_MODE_WIRELESS}, {"PAIRED", NODE_MODE_PAIRED}}));
  settings.hub_mode = static_cast<HubMode>(pick(
      "hub_mode", "BRIDGE",
      {{"BRIDGE", HUB_MODE_BRIDGE}, {"MONITOR", HUB_MODE_MONITOR}, {"DONGLE", HUB_MODE_DONGLE},
       {"HOTSPOT", HUB_MODE_HOTSPOT}}));
  settings.motor_bus = static_cast<MotorBus>(pick(
      "motor_bus", "TTL", {{"TTL", MOTOR_BUS_TTL}, {"RS485", MOTOR_BUS_RS485}, {"CAN", MOTOR_BUS_CAN}}));
  settings.wifi_band = static_cast<RadioBand>(
      pick("wifi_band", "2G", {{"2G", RADIO_BAND_2G}, {"5G", RADIO_BAND_5G}}));
  if (!bad.isEmpty()) {
    server_.send(400, "application/json", bad);
    return;
  }

  // The motor bus only matters on a Node. RS-485 and CAN need a board that has them. RS-485 runs
  // in every mode, like TTL; CAN runs in wired and wireless mode, not yet paired
  // (docs/roadmap.md, docs/wireless-can.md). The BOOT button can still pick another mode later; node_mode.cpp then
  // leaves the bus idle and says why.
  settings.can_bitrate = doc["can_bitrate"] | 1000000;
  if (!can_bitrate::isSupported(settings.can_bitrate)) {
    String err = "{\"error\":\"can_bitrate must be one of:";
    for (size_t i = 0; i < can_bitrate::kSupportedCount; i++) err += String(" ") + can_bitrate::kSupported[i];
    server_.send(400, "application/json", err + "\"}");
    return;
  }
  if (settings.device_role == DEVICE_ROLE_NODE && settings.node_mode == NODE_MODE_PAIRED &&
      settings.device_type == DEVICE_OTHER) {
    server_.send(400, "application/json",
                 "{\"error\":\"device_type OTHER can't run paired mode: paired supports SO101_ARM so far\"}");
    return;
  }
  if (settings.device_role == DEVICE_ROLE_NODE) {
    const char *bus_error = nullptr;
    if (settings.motor_bus == MOTOR_BUS_RS485 && !CEREB_HAS_RS485)
      bus_error = "this board has no RS-485 bus";
    else if (settings.motor_bus == MOTOR_BUS_CAN && !CEREB_HAS_CAN)
      bus_error = "this board has no CAN bus";
    else if (settings.motor_bus == MOTOR_BUS_CAN && settings.node_mode != NODE_MODE_WIRED &&
             settings.node_mode != NODE_MODE_WIRELESS)
      bus_error = "CAN runs in WIRED and WIRELESS mode only for now";
    if (bus_error) {
      server_.send(400, "application/json", String("{\"error\":\"") + bus_error + "\"}");
      return;
    }
  }

  int group = doc["group"] | 0;
  if (group < 0 || group > 255) {
    server_.send(400, "application/json", "{\"error\":\"group must be 0-255\"}");
    return;
  }
  settings.group = static_cast<uint8_t>(group);

  if (settings.wifi_band == RADIO_BAND_5G && !CEREB_HAS_5G) {
    server_.send(400, "application/json",
                 "{\"error\":\"wifi_band 5G needs a dual-band board (ESP32-C5); this one is 2.4 GHz "
                 "only\"}");
    return;
  }

  int channel = doc["channel"] | 0;
  if (channel != 0 &&
      (channel < 0 || channel > 255 || !radioChannelValid(settings.wifi_band, channel))) {
    server_.send(400, "application/json",
                 settings.wifi_band == RADIO_BAND_5G
                     ? "{\"error\":\"channel must be 0 (auto), 36, 40, 44 or 48 on 5G\"}"
                     : "{\"error\":\"channel must be 0 (auto) or 1-11\"}");
    return;
  }
  settings.channel = static_cast<uint8_t>(channel);

  // The dongle's and the hotspot's networks (net/usb_wifi.h). A field left out keeps its saved
  // value: the dashboard never gets a password back to send again.
  CerebSettings saved;
  loadSettings(saved);
  auto text = [&](const char *key, const char *fallback) {
    return doc[key].is<const char *>() ? doc[key].as<const char *>() : fallback;
  };
  const char *dongle_ssid = text("dongle_ssid", saved.dongle_ssid);
  const char *dongle_pass = text("dongle_pass", saved.dongle_pass);
  const char *hotspot_ssid = text("hotspot_ssid", saved.hotspot_ssid);
  const char *hotspot_pass = text("hotspot_pass", saved.hotspot_pass);
  settings.dongle_band = static_cast<DongleBand>(pick(
      "dongle_band", saved.dongle_band == DONGLE_BAND_5G ? "5G" : saved.dongle_band == DONGLE_BAND_2G ? "2G" : "AUTO",
      {{"AUTO", DONGLE_BAND_AUTO}, {"2G", DONGLE_BAND_2G}, {"5G", DONGLE_BAND_5G}}));
  bool hub = settings.device_role == DEVICE_ROLE_HUB;
  const char *wifi_error = nullptr;
  if (strlen(dongle_ssid) > 32 || strlen(hotspot_ssid) > 32) wifi_error = "a network name is at most 32 characters";
  else if (strlen(dongle_pass) > 63 || strlen(hotspot_pass) > 63) wifi_error = "a password is at most 63 characters";
  else if (strlen(hotspot_pass) > 0 && strlen(hotspot_pass) < 8)
    wifi_error = "hotspot_pass must be empty (open network) or 8-63 characters";
  else if (hub && settings.hub_mode == HUB_MODE_DONGLE && strlen(dongle_ssid) == 0)
    wifi_error = "DONGLE mode needs dongle_ssid, the network to join";
  else if (settings.dongle_band == DONGLE_BAND_5G && !CEREB_HAS_5G)
    wifi_error = "dongle_band 5G needs a dual-band board (ESP32-C5)";
  if (!bad.isEmpty()) {
    server_.send(400, "application/json", bad);
    return;
  }
  if (wifi_error) {
    server_.send(400, "application/json", String("{\"error\":\"") + wifi_error + "\"}");
    return;
  }
  strlcpy(settings.dongle_ssid, dongle_ssid, sizeof(settings.dongle_ssid));
  strlcpy(settings.dongle_pass, dongle_pass, sizeof(settings.dongle_pass));
  strlcpy(settings.hotspot_ssid, hotspot_ssid, sizeof(settings.hotspot_ssid));
  strlcpy(settings.hotspot_pass, hotspot_pass, sizeof(settings.hotspot_pass));

  settings.configured = true;  // section 3.4: next boot enters Run Mode, not Configuration AP
                                // Mode, now that this unit has actually been set up once
  saveSettings(settings);
  diag::event("settings saved (dashboard)");
  diag::loop();  // write it before the restart
  servo_tool::release();  // Run Mode starts from the servo's own settings, torque off
  action_tool::release();
  teach_replay::release();
  server_.send(200, "application/json", "{\"saved\":true,\"rebooting\":true}");
  // As in handleOtaDone(): close the connection and give the radio time to get the reply out;
  // with only delay(200) the reply was lost about once in 20 saves (the save itself held).
  server_.client().stop();
  delay(1000);
  ESP.restart();
}

void WebGateway::handleLedPost() {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, server_.arg("plain"));
  if (err) {
    server_.send(400, "application/json", "{\"error\":\"invalid JSON\"}");
    return;
  }
  const char *mode_str = doc["mode"] | "default";
  if (strcmp(mode_str, "on") == 0) led_test_mode_ = LedTestMode::kOn;
  else if (strcmp(mode_str, "off") == 0) led_test_mode_ = LedTestMode::kOff;
  else if (strcmp(mode_str, "slow") == 0) led_test_mode_ = LedTestMode::kSlowBlink;
  else if (strcmp(mode_str, "fast") == 0) led_test_mode_ = LedTestMode::kFastBlink;
  else led_test_mode_ = LedTestMode::kDefault;
  server_.send(200, "application/json", "{\"ok\":true}");
}

void WebGateway::fillInfo(JsonObject doc) {
  doc["firmware_version"] = CEREB_FIRMWARE_VERSION;
  doc["hardware_version"] = CEREB_HARDWARE_VERSION;
  doc["board_id"] = CEREB_BOARD_ID;
#ifdef CEREB_BOARD_ID_OLD
  doc["board_id_old"] = CEREB_BOARD_ID_OLD;  // OTA also accepts images with this ID
#endif
  doc["board_name"] = CEREB_BOARD_NAME;
  doc["has_led"] = CEREB_HAS_STATUS_LED != 0;
  doc["has_can"] = CEREB_HAS_CAN != 0;
  doc["has_rs485"] = CEREB_HAS_RS485 != 0;
  doc["has_5g"] = CEREB_HAS_5G != 0;
  doc["protocol_version"] = CEREB_PROTOCOL_VERSION;
  doc["build_date"] = kBuildTime;
  doc["chip_model"] = ESP.getChipModel();
  doc["chip_revision"] = ESP.getChipRevision();
  doc["flash_mb"] = ESP.getFlashChipSize() / (1024 * 1024);
  doc["running_slot"] = otaRunningSlot();
  doc["trial"] = otaTrialPending();
  doc["mac"] = WiFi.macAddress();
  doc["image_marker"] = otaImageMarker();
  doc["elf_sha256"] = diag::runningElfSha256();
  doc["reset_reason"] = diag::resetReasonName();
  doc["boot_count"] = diag::bootCount();
  doc["unexpected_resets"] = diag::unexpectedResetCount();
}

void WebGateway::handleInfo() {
  JsonDocument doc;
  fillInfo(doc.to<JsonObject>());
  String out;
  serializeJson(doc, out);
  server_.send(200, "application/json", out);
}

// The diagnostics report (diagnostics.h): versions, settings (no passwords), counters, events and
// logs, as one JSON document for a user to download and send in.
String WebGateway::diagnosticsJson() {
  JsonDocument doc;
  doc["report"] = "cereb-diagnostics";
  doc["report_version"] = 1;
  fillInfo(doc["info"].to<JsonObject>());
  fillSettings(doc["settings"].to<JsonObject>());
  diag::fillReport(doc["diagnostics"].to<JsonObject>());
  String out;
  serializeJson(doc, out);
  return out;
}

void WebGateway::handleDiagnostics() {
  String out = diagnosticsJson();
  server_.sendHeader("Content-Disposition", "attachment; filename=\"cereb-diagnostics.json\"");
  server_.send(200, "application/json", out);
}

// The raw crash dump (diagnostics.h), streamed from flash: 404 when none is saved.
void WebGateway::handleCoreDump() {
  size_t size = diag::crashDumpSize();
  if (size == 0) {
    server_.send(404, "application/json", "{\"error\":\"no crash dump saved\"}");
    return;
  }
  server_.sendHeader("Content-Disposition", "attachment; filename=\"cereb-coredump.bin\"");
  server_.setContentLength(size);
  server_.send(200, "application/octet-stream", "");
  uint8_t buf[1024];
  for (size_t off = 0; off < size;) {
    size_t n = diag::crashDumpRead(off, buf, sizeof(buf));
    if (n == 0) break;
    server_.sendContent(reinterpret_cast<const char *>(buf), n);
    off += n;
  }
}

void WebGateway::handleDiagnosticsClear() {
  diag::clear();
  Log.println("[web_gateway] diagnostics cleared");
  server_.send(200, "application/json", "{\"cleared\":true}");
}

void WebGateway::handleOtaUpload() {
  HTTPUpload &up = server_.upload();
  if (up.status == UPLOAD_FILE_START) {
    ota_error_ = "";
    ota_bytes_ = 0;
    // The uploader names the image's board and hardware version (read from its
    // CEREB_IMAGE_MARKER); an image for another board would boot with the wrong pins.
    bool board_ok = server_.arg("board") == CEREB_BOARD_ID;
#ifdef CEREB_BOARD_ID_OLD
    board_ok = board_ok || server_.arg("board") == CEREB_BOARD_ID_OLD;  // the same board, renamed
#endif
    if (!board_ok || server_.arg("hw") != CEREB_HARDWARE_VERSION) {
      ota_error_ = "refused: image is for board '" + server_.arg("board") + "' hardware '" +
                   server_.arg("hw") + "', this is " CEREB_BOARD_ID " " CEREB_HARDWARE_VERSION;
      return;
    }
    Log.printf("[ota] receiving %s\n", up.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) ota_error_ = String("begin failed: ") + Update.errorString();
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!ota_error_.isEmpty()) return;
    if (Update.write(up.buf, up.currentSize) != up.currentSize) {
      ota_error_ = String("write failed: ") + Update.errorString();
      Update.abort();
    }
    ota_bytes_ += up.currentSize;
  } else if (up.status == UPLOAD_FILE_END) {
    if (!ota_error_.isEmpty()) return;
    // end(true) validates the whole image (header, chip type, checksum) before switching the
    // boot slot to it.
    if (!Update.end(true)) ota_error_ = String("image rejected: ") + Update.errorString();
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    ota_error_ = "upload aborted";
  }
}

void WebGateway::handleOtaDone() {
  if (!ota_error_.isEmpty() || ota_bytes_ == 0) {
    String msg = ota_error_.isEmpty() ? String("no firmware received") : ota_error_;
    Log.printf("[ota] %s\n", msg.c_str());
    diag::event("OTA upload refused: %s", msg.c_str());
    server_.send(400, "text/plain", msg);
    return;
  }
  Log.printf("[ota] %u bytes written, rebooting into the new image\n", ota_bytes_);
  diag::event("OTA upload: %u bytes written, rebooting into the new image", ota_bytes_);
  diag::loop();
  servo_tool::release();
  action_tool::release();
  teach_replay::release();
  server_.send(200, "text/plain", "updated (" + String(ota_bytes_) + " bytes), rebooting...");
  // send() only hands the reply to the TCP stack; close the connection and give the radio
  // time to get it out before the restart cuts it off (the reply was seen lost otherwise).
  server_.client().stop();
  delay(1000);
  ESP.restart();
}
