// Project Cereb -- shared firmware entry point for both Hub and Node device roles (V2
// architecture, docs/architecture.md §6.5: one firmware image, device role and operating mode
// selected via Configuration AP Mode instead of which of two separate PlatformIO projects got
// flashed). Brings up the WiFi radio on a fixed channel, then either a Configuration AP Mode
// dashboard (first boot, or not yet configured) or Run Mode (configured, no SoftAP/WebServer
// at all -- section 3.4: a WebServer running during normal operation can block this
// single-core chip's loop() long enough to stall real-time ESP-NOW processing, measured in
// section 4.2.2), dispatching into hub_mode.h or node_mode.h based on settings_store.h's
// CerebSettings.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <nvs_flash.h>

#include "build_info.h"
#include "motor/bus_scan.h"
#include "motor/rs485_check.h"
#include "motor/action_tool.h"
#include "motor/teach_replay.h"
#include "motor/servo_tool.h"
#include "motor/uart_bus.h"
#include "motor/can_check.h"
#include "config.h"
#include "motor/device_profile.h"
#include "mesh/hub_client.h"
#include "mesh/radio_channel.h"
#include "mesh/hub_mode.h"
#include "mesh/wireless_can.h"
#include "net/usb_wifi.h"
#include "motor/motor_bus.h"
#include "mesh/node_mode.h"
#include "system/settings_store.h"
#include "mesh/paired_mesh.h"
#include "system/boot_button.h"
#include "system/ota.h"
#include "system/web_gateway.h"
#include "cereb_log.h"
#include "system/diagnostics.h"
#include <mbedtls/base64.h>

static CerebSettings  g_settings;
uint8_t g_cereb_group = 0;  // config.h; from g_settings.group at boot
static DeviceProfile  g_profile;
static PairedMesh     g_mesh;
static WebGateway     g_web;
static HubClient      g_hub;
static bool           g_run_mode = false;

// Survives a software ESP.restart() (cleared only on a true power-on/brownout reset) --
// RTC_NOINIT_ATTR is the standard ESP32 pattern for "why am I rebooting" markers that need to
// cross exactly one deliberate restart without a flash write. Holds garbage on a real power-on,
// so it's only ever trusted when it matches kForceConfigMagic exactly.
RTC_NOINIT_ATTR static uint32_t g_force_config_marker;
// A Hub in DONGLE/HOTSPOT mode on native USB: its port belongs to usb_wifi's driver from boot,
// and Serial is never started (net/usb_wifi.cpp says why).
static bool g_usb_wifi_port = false;
constexpr uint32_t kForceConfigMagic = 0xCEBB0071;  // "CEreb BB(utton)00 71" -- arbitrary, just
                                                     // needs to be improbable as random RTC
                                                     // memory garbage after a power-on reset
// Set by checkConfigButton() before its restart into Run Mode: that one boot skips the 2s
// escape-hatch window, so a press right after the reboot can't send it straight back into
// Configuration Mode.
constexpr uint32_t kForceRunMagic = 0xCEBB0072;

namespace {
constexpr uint32_t kButtonLongPressMs = 3000;

// Run Mode has no HTTP dashboard to flip `configured` back off from, so this is the escape
// hatch (docs/architecture.md §3.4 point 4): a brief window at boot, checked over the native
// USB serial already used for logging (type 'config' + Enter) AND the BOOT button
// (PIN_BOOT_BUTTON, config.h) -- safe to read here specifically because by the time this runs,
// the chip's brief post-reset boot-mode sampling window has long since passed; holding the
// button DURING an actual reset instead would risk dropping into download mode (see
// config.h's comment on PIN_BOOT_BUTTON for why). Doesn't touch NVS -- just skips Run Mode for
// this boot; saving settings again via the dashboard is what makes a Configuration Mode choice
// persist past the next reboot. Shared by both device roles.
bool checkReconfigureEscapeHatch() {
  constexpr uint32_t kWindowMs = 2000;
  Log.printf("[main] configured; type 'config' + Enter, or press and hold the BOOT button, "
                "within %lus to re-enter Configuration AP Mode for this boot...\n",
                kWindowMs / 1000);
  if (g_usb_wifi_port)
    usb_wifi::linkPrintf("[main] configured; type 'config' + Enter, or press and hold the BOOT button, "
                         "within %lus to re-enter Configuration AP Mode for this boot...\n",
                         static_cast<unsigned long>(kWindowMs / 1000));
  String line;
  uint32_t start = millis();
  while (millis() - start < kWindowMs) {
    if (bootButtonPressed()) return true;
    uint8_t c;
    while (g_usb_wifi_port ? usb_wifi::linkRead(&c, 1) == 1 : (Serial.available() && (c = Serial.read(), true))) {
      if (c == '\n' || c == '\r') {
        if (line == "config") return true;
        line = "";
      } else {
        line += static_cast<char>(c);  // not uint8_t: String would append its number
      }
    }
  }
  return false;
}

// Run Mode only (Configuration Mode already has the dashboard for this) -- holding the BOOT
// button for kButtonLongPressMs reboots straight back into Configuration Mode, no serial
// connection needed. Waits for the button to be released BEFORE calling ESP.restart(): never
// trigger a reset while GPIO9 is still held low, or the chip drops into download mode instead
// of rebooting normally (same hazard as above, this time self-inflicted if not careful).
// Shared by both device roles.
void checkButtonLongPress() {
  static uint32_t press_start_ms = 0;
  if (!bootButtonPressed()) {
    press_start_ms = 0;
    return;
  }
  if (press_start_ms == 0) {
    press_start_ms = millis();
    return;
  }
  if (millis() - press_start_ms < kButtonLongPressMs) return;

  Log.println("[main] BOOT button held -- release it, then rebooting into Configuration "
                  "AP Mode...");
  while (bootButtonPressed()) delay(10);  // wait for release, see comment above
  g_force_config_marker = kForceConfigMagic;
  delay(50);  // let the Serial.println above actually flush before the restart
  ESP.restart();
}

// Run modes in the BOOT button's selection order (checkConfigButton()); a mode's position in
// its list is also its LED blink code.
struct ModeName { const char *name; uint8_t value; };
constexpr ModeName kNodeModes[] = {{"WIRED", NODE_MODE_WIRED},
                                   {"WIRELESS", NODE_MODE_WIRELESS},
                                   {"PAIRED", NODE_MODE_PAIRED}};
constexpr ModeName kHubModes[] = {{"BRIDGE", HUB_MODE_BRIDGE},
                                  {"MONITOR", HUB_MODE_MONITOR},
                                  {"DONGLE", HUB_MODE_DONGLE},
                                  {"HOTSPOT", HUB_MODE_HOTSPOT}};

// Mode blink code (docs/guides/configuring.md): the LED goes dark, blinks N times for the Nth
// mode, and stays dark a moment before the normal pattern resumes. Played after each selecting
// BOOT press in Configuration Mode and once when Run Mode starts, so the mode can be read off a
// board with no serial or dashboard. Overrides loop()'s normal LED pattern while it plays.
uint8_t g_led_code = 0;  // blinks still to show; 0 = none playing
uint32_t g_led_code_start_ms = 0;

void playLedCode(uint8_t blinks) {
  g_led_code = blinks;
  g_led_code_start_ms = millis();
}

// True while a code is playing, with *on set to the LED's state at `now`.
bool ledCodeState(uint32_t now, bool *on) {
  constexpr uint32_t kLeadMs = 600, kOnMs = 250, kOffMs = 350, kTailMs = 800;
  if (g_led_code == 0) return false;
  uint32_t t = now - g_led_code_start_ms;
  uint32_t body = g_led_code * (kOnMs + kOffMs);
  if (t >= kLeadMs + body + kTailMs) {
    g_led_code = 0;
    return false;
  }
  *on = t >= kLeadMs && t < kLeadMs + body && (t - kLeadMs) % (kOnMs + kOffMs) < kOnMs;
  return true;
}

// 1-based position of `mode` in `modes`, i.e. its blink code; 0 if it isn't listed.
template <size_t N>
uint8_t modeBlinkCode(const ModeName (&modes)[N], uint8_t mode) {
  for (size_t i = 0; i < N; i++) {
    if (modes[i].value == mode) return i + 1;
  }
  return 0;
}
}  // namespace

void setup() {
  diag::beginEarly();  // before anything prints: takes the previous run's log out of RTC memory
  loadSettings(g_settings);  // first: it decides who gets the USB port
  g_usb_wifi_port = CEREB_NATIVE_USB && g_settings.configured && g_settings.device_role == DEVICE_ROLE_HUB &&
                    usb_wifi::handles(g_settings.hub_mode) && g_force_config_marker != kForceConfigMagic;
  if (g_usb_wifi_port) usb_wifi::linkBegin();
  // Must be called before Serial.begin() to take effect (Arduino-ESP32's HWCDC::begin() only
  // sizes the RX ring buffer itself if nothing already has). Arduino-ESP32's own default is
  // 256 bytes -- confirmed on hardware to silently truncate a full-size HubRawRelayPacket
  // frame (258 bytes: 250-byte payload, docs/architecture.md §6.5, plus serial_framing.h's
  // 8-byte header+checksum overhead), permanently wedging FrameDecoder's parse state until
  // FrameDecoder::tick()'s stale-frame timeout was added to recover from exactly this. Sized
  // with real headroom above that one worst case, not just barely over it.
  //
  // 8 KB on native USB: the USB serial driver drops the rest of a 64-byte USB packet when this
  // is full, and the PC has already been told it arrived. In wired CAN mode at 3,040 frames/s
  // from the PC (a fake PiPER on the board, 2026-10-29), a few ms of loop() waiting for the CAN
  // controller overran 512 bytes; a frame line cut down to its last hex digit "C" then read as
  // slcan's close command, and the channel closed mid-run.
#if CEREB_NATIVE_USB
  Serial.setRxBufferSize(8192);
#else
  Serial.setRxBufferSize(512);
#endif
#if CEREB_NATIVE_USB
  // Room for a long reply (the bus scan's JSON) in one go while the host reads; see
  // setTxTimeoutMs() below for when it doesn't.
  Serial.setTxBufferSize(4096);
#endif
  if (!g_usb_wifi_port) Serial.begin(CEREB_HOST_SERIAL_BAUD);
  if (PIN_STATUS_LED >= 0) pinMode(PIN_STATUS_LED, OUTPUT);
  bootButtonBegin();
  delay(500);  // let the USB CDC serial connection settle before printing
  Log.println();
  Log.println("Cereb firmware " CEREB_FIRMWARE_VERSION " booting...");
  Log.print("Board: " CEREB_BOARD_NAME ", hardware " CEREB_HARDWARE_VERSION
                 ", protocol " CEREB_STR(CEREB_PROTOCOL_VERSION) ", built ");
  Log.println(kBuildTime);
  otaBootReport();
#ifdef CEREB_OTA_CRASH_TEST
  // Rollback test image only (README "Firmware updates"): crash on every boot, so the
  // bootloader must return to the previous image.
  Log.println("[ota] CEREB_OTA_CRASH_TEST build -- crashing on purpose");
  delay(100);
  abort();
#endif
  Log.printf("Chip: %s, %d cores, %dMHz\n", ESP.getChipModel(), ESP.getChipCores(), ESP.getCpuFreqMHz());

  // Diagnostic: default.csv's NVS partition is only 20KB (0x5000), shared between our own
  // "cereb" settings namespace and the WiFi driver's own default flash-persisted state (we
  // never call WiFi.persistent(false), so every WiFi.mode()/disconnect() call writes here too)
  // -- added while investigating why repeated plain reflashes (not full chip erases) correlated
  // with unreliable ESP-NOW pairing. See README.md / docs/architecture.md for what this found.
  nvs_stats_t nvs_stats;
  if (nvs_get_stats(nullptr, &nvs_stats) == ESP_OK) {
    Log.printf("[main] NVS: used=%u free=%u total=%u namespaces=%u\n", nvs_stats.used_entries,
                  nvs_stats.free_entries, nvs_stats.total_entries, nvs_stats.namespace_count);
  }

  loadSettings(g_settings);
  Log.printf("[main] settings: device_role=%u configured=%u device_type=%u role_pinned=%u "
                "node_mode=%u hub_mode=%u group=%u motor_bus=%u can_bitrate=%lu\n",
                g_settings.device_role, g_settings.configured, g_settings.device_type,
                g_settings.role_pinned, g_settings.node_mode, g_settings.hub_mode, g_settings.group,
                g_settings.motor_bus, static_cast<unsigned long>(g_settings.can_bitrate));
  g_cereb_group = g_settings.group;
  diag::begin();  // reset reason, boot count, saved crash log, event log (diagnostics.h)
  // TTL or RS-485 for every UART motor bus user below (motor/uart_bus.h); CAN leaves it on TTL,
  // which no mode then starts (node_mode.cpp).
  if (g_settings.motor_bus == MOTOR_BUS_RS485 && !uart_bus::select(uart_bus::Kind::kRs485))
    Log.println("[main] motor bus RS-485 saved, but this board has none -- using TTL");
  // TEMP: print the actual compiled-in motor-bus pin numbers, so a flash can be directly
  // verified against the board's real wiring instead of just trusted. Remove once the pin
  // mapping is stable and no longer under active bring-up.
  Log.printf("[main] motor bus pins: DIR=%d RX_ENABLE=%d TX=%d RX=%d%s\n", PIN_MOTOR_BUS_DIR,
                PIN_MOTOR_BUS_RX_ENABLE, PIN_MOTOR_BUS_TX, PIN_MOTOR_BUS_RX,
                PIN_MOTOR_BUS_DIR < 0 ? " (direction switched by the board itself)" : "");
#if CEREB_HAS_RS485
  Log.printf("[main] RS-485 pins: DE=%d RE_N=%d%s\n", PIN_RS485_DE, PIN_RS485_RE_N,
                uart_bus::selected() == uart_bus::Kind::kRs485 ? " (selected)" : "");
#endif

  // checkButtonLongPress() (Run Mode's loop()) sets this immediately before its own
  // ESP.restart() -- consume it here, once, so this specific reboot forces Configuration Mode
  // without the user needing to repeat the button gesture a second time right after.
  bool button_forced_config = (g_force_config_marker == kForceConfigMagic);
  bool button_forced_run = (g_force_config_marker == kForceRunMagic);
  g_force_config_marker = 0;
  if (button_forced_config) {
    Log.println("[main] rebooted into Configuration AP Mode (BOOT button held, or 'config' on USB)");
  }

  if (button_forced_run) {
    Log.println("[main] rebooted via BOOT button in Configuration Mode -- straight into Run Mode");
  }
  g_run_mode = g_settings.configured && !button_forced_config &&
               (button_forced_run || !checkReconfigureEscapeHatch());
  // Configuration Mode needs Serial, which a DONGLE/HOTSPOT Hub never started: reboot into it.
  if (!g_run_mode && g_usb_wifi_port) {
    g_force_config_marker = kForceConfigMagic;
    ESP.restart();
  }

  // AP-only in Configuration Mode: no ESP-NOW/pairing runs there (see the dropped
  // g_mesh.begin() call below), so no STA interface is needed -- just the dashboard's AP.
  // STA-only in Run Mode: no dashboard, so no AP needed at all (section 3.4). Previously this
  // was WIFI_AP_STA with g_mesh.begin() also called in Configuration Mode so ESP-NOW could
  // pair while configuring -- but the dashboard's own debug JSON dump that showed pairing
  // status was removed, so nothing displayed there actually needs it anymore, and
  // concurrent-mode airtime-sharing between the AP and STA roles on this chip's single radio
  // was making both SoftAP association and the dashboard's own HTTP responses noticeably
  // sluggish. AP-only removes that contention entirely.
  WiFi.mode(g_run_mode ? WIFI_STA : WIFI_AP);
  WiFi.disconnect();
  // Modem-sleep power saving (on by default) periodically powers down the radio between
  // beacon intervals, which is invisible to ESP-NOW's own retry logic but adds huge,
  // wildly-variable latency (measured: HTTP requests occasionally stalling 1-2.5 SECONDS)
  // to anything that has to wait for the radio to wake up first, like the SoftAP's HTTP
  // server. Phase 1 has no battery to save here, so disable it outright.
  WiFi.setSleep(false);
  // Run Mode only: ESP-NOW's fixed-channel safety interlock (docs/architecture.md §5) needs
  // every unit on the same channel. Configuration Mode runs no ESP-NOW at all anymore (see the
  // comment above), so it isn't bound by that -- and forcing it onto the same channel 1 that
  // every *other* live board's Run-Mode ESP-NOW traffic uses was a real, measured cause of
  // SoftAP/dashboard stalls (confirmed on hardware: isolating a single board from the other two
  // eliminated the stalls almost entirely). web_gateway.cpp's begin() picks its own channel for
  // the dashboard's SoftAP instead, based on a live scan.
  // Run Mode starts on the set band's first channel; each mode then takes or looks for its
  // network's channel (mesh/radio_channel.h).
  if (g_run_mode) radioBegin(g_settings.wifi_band);

  if (!g_run_mode) {
    // No ESP-NOW and no motor bus here: the dashboard's tools open the bus themselves when asked
    // (motor/bus_scan.h, servo_tool.h). Starting a real MotorProtocol here once kept the SoftAP
    // from coming up on a C3 (HalfDuplexBus::begin(), docs/history/measurements.md).
    Log.println("[main] Configuration AP Mode");
    g_web.begin();
    return;
  }

  if (g_settings.device_role == DEVICE_ROLE_HUB) {
    Log.println("[main] Run Mode: Hub, no SoftAP/WebServer");
    if (usb_wifi::handles(g_settings.hub_mode)) usb_wifi::setup(g_settings);
    else hubModeSetup(g_settings.hub_mode, g_settings.channel);
    playLedCode(modeBlinkCode(kHubModes, g_settings.hub_mode));
    return;
  }

  Log.println("[main] Run Mode: Node, no SoftAP/WebServer");
  if (!loadDeviceProfile(profileNameForDeviceType(g_settings.device_type), g_profile)) {
    Log.println("No profile JSON yet for this device type -- using in-memory defaults");
    applyDeviceTypeDefaults(g_settings.device_type, g_profile);
  }
  // The dashboard's own Baud Rate setting always wins over whatever device_type's defaults or a
  // persisted profile JSON picked -- see settings_store.h's baud_rate comment for why this has
  // to be independently settable rather than inferred from device_type alone.
  g_profile.baud_rate = g_settings.baud_rate;
  // Only paired mode needs the structured, profile-aware MotorProtocol -- wired/wireless are
  // protocol-agnostic by design (node_mode.cpp) and own the raw motor bus directly instead,
  // bypassing MotorProtocol/device profiles entirely.
  MotorProtocol *node_motor = nullptr;
  uint8_t joint_count = 0;
  // Paired mode builds its own PairedArm (node_mode.cpp), so nothing here needs a
  // MotorProtocol any more; it stays for Configuration Mode's mock preview only.
  NodeModeContext ctx = {&g_settings,  node_motor,         &g_mesh, &g_hub,
                         joint_count, g_profile.baud_rate, g_profile.device_type};
  nodeModeSetup(ctx);
  playLedCode(modeBlinkCode(kNodeModes, g_settings.node_mode));
}

// Configuration Mode's BOOT button (docs/guides/configuring.md): each short press selects the
// next run mode -- the first press always wired (a Hub: bridge), so N presses pick the Nth mode,
// and the LED blinks N times to confirm it -- and a hold of 2 s or more, on release, saves the selection and
// reboots into Run Mode. A hold with nothing selected reboots into Run Mode unchanged. A board
// never configured on the dashboard refuses: its robot is still only the default. Only the
// mode changes; everything else stays as the dashboard set it. Acts on release, so the board
// never restarts with BOOT held (that would enter the ROM download mode).
void checkConfigButton() {
  constexpr uint32_t kShortPressMaxMs = 1000;
  constexpr uint32_t kHoldMs = 2000;
  static uint32_t press_start_ms = 0;
  static bool hold_announced = false;
  static int selected = -1;

  bool hub = g_settings.device_role == DEVICE_ROLE_HUB;
  int count = hub ? sizeof(kHubModes) / sizeof(kHubModes[0]) : sizeof(kNodeModes) / sizeof(kNodeModes[0]);
  auto name = [&](int i) { return hub ? kHubModes[i].name : kNodeModes[i].name; };
  String selected_name = selected < 0 ? String() : String(name(selected));

  uint32_t now = millis();
  if (bootButtonPressed()) {
    if (press_start_ms == 0) {
      press_start_ms = now;
      hold_announced = false;
    }
    if (!hold_announced && now - press_start_ms >= kHoldMs) {
      hold_announced = true;
      String note = !g_settings.configured
                        ? String("not configured yet -- set the robot on the dashboard and save first")
                    : selected < 0 ? String("release to leave Configuration Mode unchanged")
                                   : "release to save " + selected_name + " and start it";
      Log.printf("[main] BOOT held 2s: %s\n", note.c_str());
      g_web.setButtonSelection(selected_name, note);
    }
    return;
  }
  if (press_start_ms == 0) return;
  uint32_t held = now - press_start_ms;
  press_start_ms = 0;
  if (held < 50) return;  // contact bounce

  if (held < kShortPressMaxMs) {
    selected = (selected + 1) % count;
    selected_name = name(selected);
    Log.printf("[main] BOOT: selected %s (%d of %d) -- hold BOOT 2s to save and start it\n",
                  selected_name.c_str(), selected + 1, count);
    g_web.setButtonSelection(selected_name, String());
    playLedCode(selected + 1);
    return;
  }
  if (held < kHoldMs) {
    Log.println("[main] BOOT: held 1-2s -- ignored (short press: select, hold 2s: save)");
    return;
  }
  if (!g_settings.configured) {
    Log.println("[main] BOOT: not saved -- this board was never configured; set the robot "
                   "on the dashboard and save first");
    g_web.setButtonSelection(selected_name, String());
    return;
  }
  if (selected >= 0) {
    CerebSettings settings;
    loadSettings(settings);
    if (hub) settings.hub_mode = static_cast<HubMode>(kHubModes[selected].value);
    else settings.node_mode = static_cast<NodeWorkingMode>(kNodeModes[selected].value);
    saveSettings(settings);
    Log.printf("[main] BOOT: saved %s -- rebooting into Run Mode\n", selected_name.c_str());
  } else {
    Log.println("[main] BOOT: nothing selected -- rebooting into Run Mode unchanged");
  }
  servo_tool::release();  // Run Mode starts from the servo's own settings, torque off
  action_tool::release();
  teach_replay::release();
  g_force_config_marker = kForceRunMagic;
  delay(50);  // let the message flush
  ESP.restart();
}

// Configuration Mode's USB serial commands, each printing the dashboard's JSON -- handy without
// WiFi: "scan" runs the motor bus scan on the saved UART bus, TTL or RS-485 (motor/bus_scan.h,
// pings and reads only); "cantest" the CAN self-test at the saved CAN bit rate and "canlisten"
// the listen-only pass over every bit rate (motor/can_check.h); "rs485test [baud]" the RS-485
// loopback self-test, at every baud rate or one, and "rs485listen <baud> [ms]" a receive-only
// window (motor/rs485_check.h, default 500 ms).
void checkConfigSerial() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c != '\n' && c != '\r') {
      if (line.length() < 32) line += c;
      continue;
    }
    if (line == "report") {
      // The diagnostics report (the dashboard's Download diagnostics), one JSON line.
      Log.println("[main] diagnostics report:");
      Serial.println(g_web.diagnosticsJson());
#ifdef CEREB_DIAG_CRASH_TEST
    } else if (line == "crash") {
      // Diagnostics test build only: crash on purpose, to check that the next boot saves this log.
      Log.println("[main] crash test: abort() now");
      delay(100);
      abort();
#endif
    } else if (line == "coredump") {
      // The raw crash dump as base64 between two marker lines (cereb-report fetch decodes it).
      size_t size = diag::crashDumpSize();
      Serial.printf("[main] coredump begin %u\n", static_cast<unsigned>(size));
      uint8_t raw[57];
      unsigned char b64[80];
      for (size_t off = 0; off < size;) {
        size_t n = diag::crashDumpRead(off, raw, sizeof(raw));
        if (n == 0) break;
        size_t olen = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &olen, raw, n);
        Serial.write(b64, olen);
        Serial.write('\n');
        off += n;
      }
      Serial.println("[main] coredump end");
    } else if (line == "diagclear") {
      diag::clear();
      Log.println("[main] diagnostics cleared (events, saved crash log, crash dump, counters)");
    } else if (line == "action" || line.startsWith("action ")) {
      if (servo_tool::holding() || teach_replay::holding()) {
        Log.println("[main] action: a servo test or teach and replay holds the bus; release it first");
      } else {
        servo_tool::release();
        teach_replay::release();
        action_tool::handleSerial(line.length() > 7 ? line.substring(7) : String("status"),
                                  g_settings.motor_bus == MOTOR_BUS_RS485);
      }
    } else if (line == "scan") {
      if (servo_tool::holding() || action_tool::holding() || teach_replay::holding()) {
        Log.println("[main] scan: a servo test or an action holds the bus; release it first");
        line = "";
        continue;
      }
      servo_tool::release();
      action_tool::release();
      teach_replay::release();
      Log.println("[main] scanning the motor bus (ping/read only)...");
      Log.printf("[main] scan: %s\n", runBusScanJson().c_str());
    } else if (line == "cantest") {
      Log.printf("[main] CAN self-test at %lu bit/s...\n", static_cast<unsigned long>(g_settings.can_bitrate));
      Log.printf("[main] cantest: %s\n", runCanSelfTestJson(g_settings.can_bitrate).c_str());
    } else if (line == "canlisten") {
      Log.println("[main] CAN listen, every bit rate (receive only)...");
      Log.printf("[main] canlisten: %s\n", runCanListenJson().c_str());
    } else if (CEREB_HAS_RS485 && (line == "rs485test" || line.startsWith("rs485test "))) {
      uint32_t baud = line.length() > 10 ? strtoul(line.c_str() + 10, nullptr, 10) : 0;
      Log.println("[main] RS-485 self-test (driver and receiver on, loopback)...");
      Log.printf("[main] rs485test: %s\n", runRs485SelfTestJson(baud).c_str());
    } else if (CEREB_HAS_RS485 && line.startsWith("rs485listen ")) {
      char *rest = nullptr;
      uint32_t baud = strtoul(line.c_str() + 12, &rest, 10);
      uint32_t ms = rest ? strtoul(rest, nullptr, 10) : 0;
      if (ms == 0 || ms > 5000) ms = 500;
      Log.printf("[main] RS-485 listen at %lu baud for %lu ms (receive only)...\n",
                    static_cast<unsigned long>(baud), static_cast<unsigned long>(ms));
      Log.printf("[main] rs485listen: %s\n", runRs485ListenJson(baud, ms).c_str());
    } else if (!line.isEmpty()) {
      Log.printf("[main] Configuration Mode commands: report, coredump, diagclear, scan, action%s%s\n",
                    CEREB_HAS_CAN ? ", cantest, canlisten" : "",
                    CEREB_HAS_RS485 ? ", rs485test [baud], rs485listen <baud> [ms]" : "");
    }
    // Push the reply out now: a script waits for it. (On Arduino-ESP32 2.0.17 the C3's USB
    // serial sometimes held the end of a write until the host sent again.)
    Serial.flush();
    line = "";
  }
}

// A node's USB serial log is for whoever happens to watch it. On a PC's USB port that nobody has
// open, Arduino-ESP32 3.x's native USB serial treats the full TX buffer as host backpressure and
// waits up to 20 x the TX timeout (2 s by default) per write: every status line stalled loop(),
// so wireless-mode relays timed out. But a zero timeout cuts long replies short even while the
// host reads (rs485test's JSON came out 64-178 of 429 bytes). So a node switches by how full the
// 4 KB TX buffer is: nearly full means nobody is reading -- drop instead of waiting; otherwise
// keep the default and every reply goes out whole. A Hub keeps the default: its PC link is always
// read, and dropping would cut its frames.
void updateUsbTxTimeout() {
#if CEREB_NATIVE_USB
  if (g_settings.device_role != DEVICE_ROLE_NODE) return;
  static bool unread = false;
  bool now_unread = Serial.availableForWrite() < 1024;
  if (now_unread != unread) {
    unread = now_unread;
    Serial.setTxTimeoutMs(unread ? 0 : 100);
  }
#endif
}

void loop() {
  otaLoop();
  diag::loop();
  updateUsbTxTimeout();
  if (!g_run_mode) {
    // g_mesh.update() deliberately not called here -- g_mesh.begin() isn't called in
    // Configuration Mode either (see setup()'s comment), so esp_now_init() never ran; calling
    // update() anyway would still try to broadcastBeacon() via esp_now_send() on an
    // uninitialized ESP-NOW driver every kBeaconIntervalMs, spamming "esp now not init!" and
    // -- found on hardware -- destabilizing the SoftAP enough to break its own DHCP server.
    g_web.update();
    checkConfigSerial();
    checkConfigButton();
  } else if (g_settings.device_role == DEVICE_ROLE_HUB) {
    if (usb_wifi::handles(g_settings.hub_mode)) usb_wifi::loop();
    else hubModeLoop();
    checkButtonLongPress();  // Configuration Mode doesn't need this -- the dashboard is
                             // already the way to change settings there
  } else {
    nodeModeLoop();
    checkButtonLongPress();
  }

  static uint32_t last_blink_ms = 0;
  static uint32_t last_status_ms = 0;
  uint32_t now = millis();

  // Only one of the board's two LEDs is actually controllable -- the other is a fixed
  // power-indicator hardwired to 3.3V, not connected to any GPIO. So Configuration Mode and
  // Run Mode's activity status share this single LED: solid ON unambiguously means
  // Configuration Mode (go find the dashboard), distinct from Run Mode's blink pattern (slow
  // while idle/waiting, fast once actively working -- meaning depends on device role/mode,
  // see hubModeActive()/nodeModeActive()).
  //
  // PIN_STATUS_LED is active-LOW on the C3 boards (confirmed on hardware across all three
  // units) -- LOW lights it, HIGH turns it off. led_on below tracks the LOGICAL lit/unlit
  // state; writeLed() is the only place that translates that into the physical level. A board
  // without a GPIO-driven LED (PIN_STATUS_LED -1, the Waveshare HAT) just skips it.
  static bool led_on = false;
  auto writeLed = [](bool on) {
    if (PIN_STATUS_LED < 0) return;
    digitalWrite(PIN_STATUS_LED, on == (PIN_STATUS_LED_ACTIVE_LOW == 0) ? HIGH : LOW);
  };
  bool code_on = false;
  if (ledCodeState(now, &code_on)) {
    led_on = code_on;
    writeLed(led_on);
  } else if (!g_run_mode) {
    // Configuration Mode's own LED-identification aid (web_gateway.h's LedTestMode): with
    // several boards' SoftAPs all named "Cereb-XXXX", distinguishable only by MAC suffix,
    // there was no quick way to visually match a dashboard connection to a physical board --
    // POST /api/led drives this board's LED on demand to do exactly that. Never persisted,
    // never consulted outside Configuration Mode.
    switch (g_web.ledTestMode()) {
      case LedTestMode::kOn:
        led_on = true;
        writeLed(led_on);
        break;
      case LedTestMode::kOff:
        led_on = false;
        writeLed(led_on);
        break;
      case LedTestMode::kSlowBlink:
      case LedTestMode::kFastBlink: {
        uint32_t test_period = g_web.ledTestMode() == LedTestMode::kFastBlink ? 100 : 500;
        if (now - last_blink_ms >= test_period) {
          last_blink_ms = now;
          led_on = !led_on;
          writeLed(led_on);
        }
        break;
      }
      case LedTestMode::kDefault:
      default:
        led_on = true;
        writeLed(led_on);
        break;
    }
  } else {
    bool active = g_settings.device_role != DEVICE_ROLE_HUB ? nodeModeActive()
                  : usb_wifi::handles(g_settings.hub_mode) ? usb_wifi::active()
                                                           : hubModeActive();
    uint32_t blink_period = active ? 100 : 500;
    if (now - last_blink_ms >= blink_period) {
      last_blink_ms = now;
      led_on = !led_on;
      writeLed(led_on);
    }
  }

  if (g_run_mode && now - last_status_ms >= 2000) {
    last_status_ms = now;
    if (g_settings.device_role == DEVICE_ROLE_HUB && usb_wifi::handles(g_settings.hub_mode)) {
      usb_wifi::printStatus();
    } else if (g_settings.device_role == DEVICE_ROLE_HUB) {
      uint32_t usb_max_us, usb_slow;
      hubModeTakeUsbWriteStats(&usb_max_us, &usb_slow);
      Log.printf("[status] hub, group %u, channel %u, mode=%s, active=%u, other-group packets %lu, "
                    "usb write max %lu us, >10ms %lu\n",
                    g_cereb_group, radioChannel(), g_settings.hub_mode == HUB_MODE_BRIDGE ? "bridge" : "monitor",
                    hubModeActive(), static_cast<unsigned long>(hubModeOtherGroupPackets()),
                    static_cast<unsigned long>(usb_max_us), static_cast<unsigned long>(usb_slow));
      char tx[240];
      hubModeTxSummary(tx, sizeof(tx));
      if (g_settings.hub_mode == HUB_MODE_BRIDGE) Log.printf("[status] hub %s\n", tx);
      char impair[240];
      if (hubModeImpairmentSummary(impair, sizeof(impair))) Log.printf("[status] hub %s\n", impair);
    } else {
      switch (g_settings.node_mode) {
        case NODE_MODE_PAIRED:
          if (g_mesh.isPaired()) {
            g_mesh.printStatus();
          } else {
            Log.printf("[status] group %u, channel %u, unpaired, beaconing... (other-group packets %lu)\n",
                          g_cereb_group, radioChannel(), static_cast<unsigned long>(g_mesh.otherGroupPackets()));
          }
          break;
        case NODE_MODE_WIRELESS:
          Log.printf("[status] group %u, channel %u, wireless, hub=%s, hub_clock_offset_us=%ld, hub_round_trip_us=%ld, "
                        "short replies re-read %lu, queued goal writes replaced %lu, dropped %lu, "
                        "read subscriptions %u (published %lu), goal broadcasts applied %lu (stale %lu)\n",
                        g_cereb_group, radioChannel(), g_hub.isRegistered() ? "registered" : "searching",
                        static_cast<long>(g_hub.hubClockOffsetUs()),
                        static_cast<long>(g_hub.hubRoundTripUs()),
                        static_cast<unsigned long>(nodeModeShortReplies()),
                        static_cast<unsigned long>(g_hub.relayReplaced()),
                        static_cast<unsigned long>(g_hub.relayDropped()), g_hub.readSubscriptions(),
                        static_cast<unsigned long>(g_hub.readsPublished()),
                        static_cast<unsigned long>(g_hub.goalsApplied()),
                        static_cast<unsigned long>(g_hub.goalsStale()));
          if (g_settings.motor_bus == MOTOR_BUS_CAN) wireless_can::printStatus();
          break;
        case NODE_MODE_WIRED:
          // Deliberately prints nothing: unlike every other mode, `wired` mode's Serial is a
          // pure, transparent byte pipe to the motor bus (node_mode.cpp's wired::loop()) --
          // splicing a status line into it here would corrupt whatever real motor-protocol
          // bytes happen to be in flight at that exact moment, mid-transaction, since the host
          // SDK on the other end expects a clean byte stream with no side-channel text mixed
          // in. nodeModeActive() (the LED's own liveness signal) already tracks activity
          // without touching Serial.
          break;
      }
    }
  }
}
