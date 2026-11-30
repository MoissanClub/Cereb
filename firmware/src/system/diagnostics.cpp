#include "diagnostics.h"

#include <LittleFS.h>
#include <esp_app_desc.h>
#include <esp_attr.h>
#include <esp_core_dump.h>
#include <esp_flash.h>
#include <esp_memory_utils.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>

#include <cstdarg>
#include <cstring>

#include "cereb_log.h"

CerebLog Log;

namespace {

// ---- text log ring, in RTC memory (survives crash, watchdog and software resets) ----

constexpr uint32_t kRingSize = 4096;
constexpr uint32_t kRingMagic = 0x43524C47;  // "CRLG"

struct RtcRing {
  uint32_t magic;
  uint32_t head;  // next write position
  uint32_t used;  // bytes held, up to kRingSize
  uint32_t check; // magic ^ head ^ used: RTC memory holds garbage after a power-on
  char buf[kRingSize];
};
RTC_NOINIT_ATTR RtcRing g_ring;
portMUX_TYPE g_ring_mux = portMUX_INITIALIZER_UNLOCKED;
bool g_ring_ready = false;

bool ringValid() {
  return g_ring.magic == kRingMagic && g_ring.head < kRingSize && g_ring.used <= kRingSize &&
         g_ring.check == (g_ring.magic ^ g_ring.head ^ g_ring.used);
}

void ringReset() {
  g_ring.head = 0;
  g_ring.used = 0;
  g_ring.magic = kRingMagic;
  g_ring.check = g_ring.magic ^ g_ring.head ^ g_ring.used;
}

void ringAppend(const uint8_t *data, size_t len) {
  if (!g_ring_ready) return;
  portENTER_CRITICAL_SAFE(&g_ring_mux);
  for (size_t i = 0; i < len; i++) {
    g_ring.buf[g_ring.head] = static_cast<char>(data[i]);
    g_ring.head = (g_ring.head + 1) % kRingSize;
  }
  g_ring.used = g_ring.used + len > kRingSize ? kRingSize : g_ring.used + len;
  g_ring.check = g_ring.magic ^ g_ring.head ^ g_ring.used;
  portEXIT_CRITICAL_SAFE(&g_ring_mux);
}

// The ring's contents in order, oldest first.
String ringText() {
  String out;
  if (!ringValid()) return out;
  out.reserve(g_ring.used + 1);
  portENTER_CRITICAL_SAFE(&g_ring_mux);
  uint32_t start = (g_ring.head + kRingSize - g_ring.used) % kRingSize;
  uint32_t used = g_ring.used;
  portEXIT_CRITICAL_SAFE(&g_ring_mux);
  for (uint32_t i = 0; i < used; i++) {
    char c = g_ring.buf[(start + i) % kRingSize];
    if (c == '\r') continue;
    out += (c == '\n' || (c >= 0x20 && c < 0x7F)) ? c : '?';
  }
  return out;
}

// ---- persistent state and files on LittleFS ----

constexpr const char *kDir = "/diag";
constexpr const char *kStateFile = "/diag/state.bin";
constexpr const char *kEventsFile = "/diag/events.txt";
constexpr const char *kEventsOldFile = "/diag/events.old.txt";
constexpr const char *kCrashFile = "/diag/crash.txt";
constexpr size_t kEventsMaxBytes = 3072;  // then events.txt becomes events.old.txt
constexpr uint8_t kMaxEventsPerBoot = 24;
constexpr uint32_t kStateMagic = 0x43445354;  // "CDST"

struct State {
  uint32_t magic = kStateMagic;
  uint32_t boots = 0;
  uint32_t unexpected = 0;
  uint8_t rejected_sha[8] = {0};  // the last OTA image rolled back, already reported
};

State g_state;
bool g_fs = false;
esp_reset_reason_t g_reason = ESP_RST_UNKNOWN;
bool g_unexpected = false;
String g_prev_log;  // the previous run's log, from RTC memory (empty after a power-on)

// Queued events (event() may run in any task; flash writes happen in loop()).
constexpr uint8_t kQueue = 8;
constexpr size_t kLine = 96;
char g_queue[kQueue][kLine];
uint8_t g_queued = 0;
uint8_t g_written = 0;
uint8_t g_dropped = 0;
uint32_t g_hashes[kMaxEventsPerBoot];
uint8_t g_hash_count = 0;
portMUX_TYPE g_queue_mux = portMUX_INITIALIZER_UNLOCKED;

uint32_t hashText(const char *s) {
  uint32_t h = 2166136261u;  // FNV-1a
  for (; *s; s++) h = (h ^ static_cast<uint8_t>(*s)) * 16777619u;
  return h;
}

void saveState() {
  if (!g_fs) return;
  File f = LittleFS.open(kStateFile, "w");
  if (f) {
    f.write(reinterpret_cast<const uint8_t *>(&g_state), sizeof(g_state));
    f.close();
  }
}

void appendEventLine(const char *text) {
  if (!g_fs) return;
  File cur = LittleFS.open(kEventsFile, "r");
  size_t size = cur ? cur.size() : 0;
  if (cur) cur.close();
  if (size > kEventsMaxBytes) {
    LittleFS.remove(kEventsOldFile);
    LittleFS.rename(kEventsFile, kEventsOldFile);
  }
  File f = LittleFS.open(kEventsFile, "a");
  if (!f) return;
  f.printf("boot %lu, %lu.%lu s: %s\n", static_cast<unsigned long>(g_state.boots),
           static_cast<unsigned long>(millis() / 1000), static_cast<unsigned long>(millis() / 100 % 10),
           text);
  f.close();
}

String readFile(const char *path) {
  String out;
  if (!g_fs) return out;
  File f = LittleFS.open(path, "r");
  if (!f) return out;
  out = f.readString();
  f.close();
  return out;
}

void addLines(JsonArray arr, const String &text) {
  int start = 0;
  while (start < static_cast<int>(text.length())) {
    int nl = text.indexOf('\n', start);
    if (nl < 0) nl = text.length();
    if (nl > start) arr.add(text.substring(start, nl));
    start = nl + 1;
  }
}

const char *reasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:   return "POWERON";
    case ESP_RST_EXT:       return "EXTERNAL";
    case ESP_RST_SW:        return "SOFTWARE";
    case ESP_RST_PANIC:     return "PANIC";
    case ESP_RST_INT_WDT:   return "INTERRUPT_WATCHDOG";
    case ESP_RST_TASK_WDT:  return "TASK_WATCHDOG";
    case ESP_RST_WDT:       return "RTC_WATCHDOG";  // also esptool's reset after a USB flash (C5)
    case ESP_RST_DEEPSLEEP: return "DEEP_SLEEP";
    case ESP_RST_BROWNOUT:  return "BROWNOUT";
    case ESP_RST_SDIO:      return "SDIO";
    case ESP_RST_USB:       return "USB";
    case ESP_RST_JTAG:      return "JTAG";
    case ESP_RST_EFUSE:     return "EFUSE";
    case ESP_RST_PWR_GLITCH: return "POWER_GLITCH";
    case ESP_RST_CPU_LOCKUP: return "CPU_LOCKUP";
    default:                return "UNKNOWN";
  }
}

// Crash, hang (task or interrupt watchdog) or supply trouble. Not ESP_RST_WDT (the RTC
// watchdog): esptool resets a C5 that way after every USB flash, so it would count each flash.
bool isUnexpected(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH:
    case ESP_RST_CPU_LOCKUP:
      return true;
    default:
      return false;
  }
}

// Reports an OTA image the bootloader rolled back, once per image.
void checkRollback() {
  const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
  if (!bad) return;
  esp_app_desc_t desc;
  if (esp_ota_get_partition_description(bad, &desc) != ESP_OK) return;
  if (memcmp(desc.app_elf_sha256, g_state.rejected_sha, sizeof(g_state.rejected_sha)) == 0) return;
  memcpy(g_state.rejected_sha, desc.app_elf_sha256, sizeof(g_state.rejected_sha));
  saveState();
  diag::event("OTA rollback: the new image in %s (built %s %s) didn't run 15 s; back on %s",
              bad->label, desc.date, desc.time, esp_ota_get_running_partition()->label);
}

String hex32(uint32_t v) {
  char b[11];
  snprintf(b, sizeof(b), "0x%08lx", static_cast<unsigned long>(v));
  return String(b);
}

// The crash dump ESP-IDF writes to the coredump partition on a panic (ELF format, CRC checked).
// Summary only: the full dump is read with diag::crashDumpRead() and decoded on a PC.
bool crashDumpSummary(esp_core_dump_summary_t *sum) {
  return esp_core_dump_image_check() == ESP_OK && esp_core_dump_get_summary(sum) == ESP_OK;
}

}  // namespace

// ---- CerebLog ----

size_t CerebLog::write(uint8_t c) { return write(&c, 1); }

size_t CerebLog::write(const uint8_t *buf, size_t len) {
  size_t n = Serial.write(buf, len);
  ringAppend(buf, len);
  return n;
}

namespace diag {

void beginEarly() {
  g_reason = esp_reset_reason();
  g_unexpected = isUnexpected(g_reason);
  if (g_reason != ESP_RST_POWERON && ringValid()) g_prev_log = ringText();
  ringReset();
  g_ring_ready = true;
}

void begin() {
  g_fs = LittleFS.begin(true);  // true = format if it won't mount (first use)
  if (!g_fs) {
    Log.println("[diag] LittleFS mount failed -- no event log this boot");
    return;
  }
  if (!LittleFS.exists(kDir)) LittleFS.mkdir(kDir);
  File f = LittleFS.open(kStateFile, "r");
  State loaded;
  if (f && f.read(reinterpret_cast<uint8_t *>(&loaded), sizeof(loaded)) == sizeof(loaded) &&
      loaded.magic == kStateMagic)
    g_state = loaded;
  if (f) f.close();
  g_state.boots++;
  if (g_unexpected) g_state.unexpected++;
  saveState();

  if (g_unexpected && !g_prev_log.isEmpty()) {
    File c = LittleFS.open(kCrashFile, "w");
    if (c) {
      c.printf("Log before the %s reset that started boot %lu:\n", reasonName(g_reason),
               static_cast<unsigned long>(g_state.boots));
      c.print(g_prev_log);
      c.close();
    }
  }
  Log.printf("[diag] boot %lu, reset reason %s%s\n", static_cast<unsigned long>(g_state.boots),
             reasonName(g_reason),
             g_unexpected ? " -- the previous run ended unexpectedly; its last log is saved" : "");
  event("boot: reset reason %s, firmware " CEREB_FIRMWARE_VERSION ", %s",
        reasonName(g_reason), esp_ota_get_running_partition()->label);
  checkRollback();
  if (g_unexpected) {
    auto *sum = static_cast<esp_core_dump_summary_t *>(calloc(1, sizeof(esp_core_dump_summary_t)));
    if (sum && crashDumpSummary(sum))
      event("crash dump saved: task %.16s, PC 0x%08lx", sum->exc_task, static_cast<unsigned long>(sum->exc_pc));
    free(sum);
  }
  loop();  // write these now: setup() can take seconds before loop() first runs
}

void loop() {
  while (true) {
    char line[kLine];
    bool have = false;
    portENTER_CRITICAL(&g_queue_mux);
    if (g_queued > 0) {
      memcpy(line, g_queue[0], kLine);
      memmove(g_queue[0], g_queue[1], (g_queued - 1) * kLine);
      g_queued--;
      have = true;
    }
    portEXIT_CRITICAL(&g_queue_mux);
    if (!have) break;
    appendEventLine(line);
  }
}

void event(const char *fmt, ...) {
  char line[kLine];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  uint32_t h = hashText(line);
  portENTER_CRITICAL_SAFE(&g_queue_mux);
  bool seen = false;
  for (uint8_t i = 0; i < g_hash_count; i++) seen = seen || g_hashes[i] == h;
  if (!seen) {
    if (g_written >= kMaxEventsPerBoot || g_queued >= kQueue) {
      g_dropped++;
    } else {
      g_hashes[g_hash_count++] = h;
      g_written++;
      memcpy(g_queue[g_queued++], line, kLine);
      if (g_written == kMaxEventsPerBoot)
        snprintf(g_queue[g_queued - 1] + strlen(line), kLine - strlen(line), " (event limit for this boot)");
    }
  }
  portEXIT_CRITICAL_SAFE(&g_queue_mux);
}

const char *resetReasonName() { return reasonName(g_reason); }
bool lastRunUnexpected() { return g_unexpected; }
uint32_t bootCount() { return g_state.boots; }
uint32_t unexpectedResetCount() { return g_state.unexpected; }

void fillReport(JsonObject out) {
  out["boot_count"] = g_state.boots;
  out["unexpected_resets"] = g_state.unexpected;
  out["reset_reason"] = reasonName(g_reason);
  out["previous_run_unexpected"] = g_unexpected;
  out["uptime_s"] = millis() / 1000;
  out["free_heap"] = ESP.getFreeHeap();
  out["min_free_heap"] = ESP.getMinFreeHeap();
  out["storage_ok"] = g_fs;
  out["events_not_saved_this_boot"] = g_dropped;
  JsonArray events = out["events"].to<JsonArray>();
  addLines(events, readFile(kEventsOldFile));
  addLines(events, readFile(kEventsFile));
  JsonArray crash = out["last_unexpected_reset_log"].to<JsonArray>();
  addLines(crash, readFile(kCrashFile));
  JsonArray log = out["log"].to<JsonArray>();
  addLines(log, ringText());
  fillCrashDump(out);
}

void fillCrashDump(JsonObject out) {
  size_t addr = 0, size = 0;
  if (esp_core_dump_image_check() != ESP_OK || esp_core_dump_image_get(&addr, &size) != ESP_OK) {
    out["crash_dump"] = nullptr;  // none saved (or erased)
    return;
  }
  JsonObject cd = out["crash_dump"].to<JsonObject>();
  cd["size"] = size;
  char reason[200];
  if (esp_core_dump_get_panic_reason(reason, sizeof(reason)) == ESP_OK) cd["panic_reason"] = reason;
  auto *sum = static_cast<esp_core_dump_summary_t *>(calloc(1, sizeof(esp_core_dump_summary_t)));
  if (sum && crashDumpSummary(sum)) {
    cd["task"] = sum->exc_task;
    cd["pc"] = hex32(sum->exc_pc);
    cd["elf_sha256"] = reinterpret_cast<const char *>(sum->app_elf_sha256);
#if defined(__XTENSA__)
    cd["exc_cause"] = sum->ex_info.exc_cause;
    cd["exc_vaddr"] = hex32(sum->ex_info.exc_vaddr);
    JsonArray bt = cd["backtrace"].to<JsonArray>();
    for (uint32_t i = 0; i < sum->exc_bt_info.depth && i < 16; i++) bt.add(hex32(sum->exc_bt_info.bt[i]));
    cd["backtrace_corrupted"] = sum->exc_bt_info.corrupted;
#else
    // RISC-V: no backtrace in the summary. ra is the caller; code addresses found on the crashing
    // task's stack are likely return addresses (decode them with addr2line; the full dump with
    // esp-coredump gives the exact backtrace).
    cd["ra"] = hex32(sum->ex_info.ra);
    cd["sp"] = hex32(sum->ex_info.sp);
    cd["mcause"] = hex32(sum->ex_info.mcause);
    cd["mtval"] = hex32(sum->ex_info.mtval);
    JsonArray cand = cd["stack_code_addresses"].to<JsonArray>();
    uint32_t words = sum->exc_bt_info.dump_size / 4;
    uint8_t found = 0;
    for (uint32_t i = 0; i < words && found < 24; i++) {
      uint32_t w;
      memcpy(&w, sum->exc_bt_info.stackdump + i * 4, 4);
      if (esp_ptr_executable(reinterpret_cast<void *>(w))) {
        cand.add(hex32(w));
        found++;
      }
    }
#endif
  }
  free(sum);
}

size_t crashDumpSize() {
  size_t addr = 0, size = 0;
  if (esp_core_dump_image_check() != ESP_OK || esp_core_dump_image_get(&addr, &size) != ESP_OK) return 0;
  return size;
}

size_t crashDumpRead(size_t offset, uint8_t *buf, size_t len) {
  size_t addr = 0, size = 0;
  if (esp_core_dump_image_get(&addr, &size) != ESP_OK || offset >= size) return 0;
  if (len > size - offset) len = size - offset;
  return esp_flash_read(nullptr, buf, addr + offset, len) == ESP_OK ? len : 0;
}

String runningElfSha256() {
  char sha[65] = {0};
  esp_app_get_elf_sha256(sha, sizeof(sha));
  return String(sha);
}

void clear() {
  esp_core_dump_image_erase();
  if (!g_fs) return;
  LittleFS.remove(kEventsFile);
  LittleFS.remove(kEventsOldFile);
  LittleFS.remove(kCrashFile);
  State fresh;
  fresh.boots = 1;
  memcpy(fresh.rejected_sha, g_state.rejected_sha, sizeof(fresh.rejected_sha));
  g_state = fresh;
  saveState();
}

}  // namespace diag
