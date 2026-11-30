#include "ota.h"

#include <esp_ota_ops.h>

#include "build_info.h"
#include "cereb_log.h"

namespace {
// Long enough to get through setup(), WiFi/ESP-NOW start-up and pairing attempts, short enough
// that a board being bench-tested is confirmed before anyone thinks to power-cycle it.
constexpr uint32_t kHealthyAfterMs = 15000;

// Kept in the image (used + referenced by otaImageMarker()) so the uploader can find it.
__attribute__((used)) const char kImageMarker[] = CEREB_IMAGE_MARKER;

bool g_trial = false;
}  // namespace

// Arduino-ESP32 confirms every new image straight after boot unless this returns true
// (esp32-hal-misc.c, a C function -- hence extern "C", or this never replaces it); otaLoop()
// confirms it instead, once the image has proven itself.
extern "C" bool verifyRollbackLater() { return true; }

void otaBootReport() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t state;
  g_trial = esp_ota_get_state_partition(running, &state) == ESP_OK &&
            state == ESP_OTA_IMG_PENDING_VERIFY;
  Log.printf("[ota] running %s%s\n", running->label,
                g_trial ? " -- new OTA image on trial, confirmed after 15s of normal running"
                        : "");
}

void otaLoop() {
  if (!g_trial || millis() < kHealthyAfterMs) return;
  g_trial = false;
  esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
  Log.printf("[ota] new image confirmed (%s)\n", err == ESP_OK ? "OK" : esp_err_to_name(err));
}

bool otaTrialPending() { return g_trial; }
const char *otaRunningSlot() { return esp_ota_get_running_partition()->label; }
const char *otaImageMarker() { return kImageMarker; }
