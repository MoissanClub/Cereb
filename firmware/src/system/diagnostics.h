// Project Cereb -- diagnostics kept on the board, for a report a user can send in
// (docs/guides/troubleshooting.md, "Diagnostics report").
//
// - Reset reason, boot counter and unexpected-reset counter (crash, watchdog, brown-out).
// - The text log (cereb_log.h): a ring buffer in RTC memory survives a crash or watchdog reset;
//   after an unexpected reset its contents (the end of the run that failed) are saved to flash.
// - An event log in flash: a few important events per boot (reset, OTA, settings saved, paired,
//   arm not ready...), kept through power cuts. Small and rate-limited, to spare the flash.
//
// Stored on LittleFS (the spiffs partition) under /diag, not NVS: NVS is 20 KB and shared with
// the WiFi driver. There is no real-time clock: events carry the boot number and the time since
// that boot.
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

namespace diag {

// First thing in setup(), before anything prints: reads the reset reason and takes the previous
// run's log out of RTC memory.
void beginEarly();

// Once settings are loaded: mounts LittleFS, counts the boot, saves the previous run's log if
// it ended unexpectedly, notes an OTA rollback, and records the boot event.
void begin();

// Every loop() iteration: writes queued events to flash (never from a callback).
void loop();

// Queues one event line for the flash event log (printf-style, up to ~90 characters). Safe from
// any task. Not printed: call sites print their own message. A line already recorded this boot
// is skipped, and at most kMaxEventsPerBoot are written per boot.
void event(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

const char *resetReasonName();  // why this boot happened, e.g. "PANIC", "POWERON"
bool lastRunUnexpected();       // the previous run ended in a crash, watchdog or brown-out
uint32_t bootCount();           // boots counted since the log was first used (or cleared)
uint32_t unexpectedResetCount();

// The diagnostics section of the report: counters, reset reason, events, the saved log of the
// last unexpected reset, and this run's log so far.
void fillReport(JsonObject out);

// The crash dump section of the report (also part of fillReport): null when none is saved. ESP-IDF
// writes the dump to the coredump partition on a panic or watchdog; the next crash overwrites it.
void fillCrashDump(JsonObject out);

// The raw crash dump (ELF core, decoded on a PC with esp-coredump and the matching firmware.elf):
// its size (0 = none), and a read of len bytes from offset. For /api/coredump and USB serial.
size_t crashDumpSize();
size_t crashDumpRead(size_t offset, uint8_t *buf, size_t len);

// SHA-256 of the running firmware's ELF file, as hex: matches it to the right firmware.elf.
String runningElfSha256();

// Erases the event log, the saved crash log, the counters and the crash dump.
void clear();

}  // namespace diag
