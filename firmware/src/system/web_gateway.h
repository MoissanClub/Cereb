// Project Cereb -- SoftAP + embedded web dashboard (docs/architecture.md §§ 3.2, 3.3, 6.4).
//
// Configuration Mode only: the board's own open SoftAP, the dashboard and its JSON API. No
// radio (ESP-NOW) runs here.
#pragma once

#include <ArduinoJson.h>
#include <WebServer.h>

#include "settings_store.h"

// Configuration Mode's LED is otherwise always solid on (main.cpp) -- with several boards'
// SoftAPs all named "Cereb-XXXX" and only distinguishable by MAC suffix, there was no quick way
// to tell *which physical board* a given dashboard connection was actually talking to. A live,
// non-persisted LED test pattern (POST /api/led) lets a user drive one board's LED on demand to
// visually match it to the browser tab/SoftAP they're looking at. Never saved to NVS and never
// consulted in Run Mode -- purely a Configuration Mode identification aid.
enum class LedTestMode { kDefault, kOn, kOff, kSlowBlink, kFastBlink };

class WebGateway {
 public:
  void begin();
  void update();  // call every loop() tick -- services pending HTTP requests

  // Configuration Mode's BOOT-button selection (main.cpp's checkConfigButton()), shown on the
  // dashboard via /api/status: e.g. "WIRELESS", or with a note once the hold is long enough.
  // Empty when nothing is selected.
  void setButtonSelection(const String &mode, const String &note);

  LedTestMode ledTestMode() const { return led_test_mode_; }

  // The diagnostics report (system/diagnostics.h) as JSON: also the USB serial "report" command.
  String diagnosticsJson();

 private:
  void handleRoot();
  void handleStatus();
  void handleSettingsGet();
  void handleSettingsPost();  // saves to NVS then ESP.restart() -- settings take effect on
                              // the next boot rather than trying to re-init mesh/profile live
  void handleLedPost();  // see LedTestMode's comment above
  void handleScanBus();  // motor/bus_scan.h: pings and reads only, blocks ~4s
  // CAN checks (motor/can_check.h): self-test of this board alone, and listen-only at every
  // bit rate. Block up to ~3 s.
  void handleCanSelfTest();
  void handleCanListen();
  void handleReboot();   // reboots without saving (into Run Mode when configured)
  void handlePiper();    // motor/piper_watch.h: a PiPER's feedback, receive only
  void handleServo();    // motor/servo_tool.h: one servo's readings, torque and goal
  void handleAction();   // motor/action_tool.h: built-in actions (the LEAP Hand crawl)
  void handleTeach();    // motor/teach_replay.h: SO-101 teach and replay
  void handleTeachCsv();         // GET /api/teach/csv?slot=N: a recording as CSV
  void handleTeachUpload();      // POST /api/teach/csv?slot=N: a CSV file, in pieces
  void handleTeachUploadDone();
  bool freeMotorBus();   // false (409 sent) while the servo test holds a servo
  void handleRs485SelfTest();  // motor/rs485_check.h: loopback at every baud rate, ~0.1 s
  uint32_t requestedCanBitrate();
  void fillInfo(JsonObject doc);      // /api/info's fields, also in the diagnostics report
  void fillSettings(JsonObject doc);  // /api/settings' fields (no passwords), likewise
  void handleDiagnostics();       // GET /api/diagnostics: the report, as a download
  void handleDiagnosticsClear();  // POST /api/diagnostics/clear
  void handleCoreDump();          // GET /api/coredump: the raw crash dump, if any
  void handleInfo();     // firmware/hardware/board versions (build_info.h)
  // Firmware update (ota.h): handleOtaUpload() streams the multipart upload into the spare app
  // slot; handleOtaDone() answers and, on success, reboots into the new image.
  void handleOtaUpload();
  void handleOtaDone();

  WebServer      server_{80};
  LedTestMode    led_test_mode_ = LedTestMode::kDefault;
  // Configuration Mode's SoftAP comes up once the background channel scan finishes (update()).
  void startChannelScan();
  void startSoftAp(int16_t scan_result);
  bool           scan_retried_ = false;
  bool           ap_up_ = false;
  uint32_t       scan_started_ms_ = 0;
  String         button_mode_;
  String         button_note_;
  String         ota_error_;  // empty while the current upload is good
  size_t         ota_bytes_ = 0;
};
