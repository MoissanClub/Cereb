// Project Cereb -- registers ESP-NOW's receive and send callbacks in the one shape this firmware
// uses (the peer's MAC). ESP-IDF 5.5 passes esp_now_recv_info_t on receive and
// esp_now_send_info_t on send; the handlers only need the address. Only one module owns ESP-NOW
// at a time (paired_mesh or hub_mode), so registering again replaces the callbacks.
#pragma once

#include <esp_now.h>

#include <cstdint>

using EspNowRecvFn = void (*)(const uint8_t *mac, const uint8_t *data, int data_len);
using EspNowSentFn = void (*)(const uint8_t *mac, esp_now_send_status_t status);

void espNowRegisterCallbacks(EspNowRecvFn on_recv, EspNowSentFn on_sent);
