#include "espnow_callbacks.h"

namespace {
EspNowRecvFn g_on_recv = nullptr;
EspNowSentFn g_on_sent = nullptr;

void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int data_len) {
  g_on_recv(info->src_addr, data, data_len);
}

void onSent(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  g_on_sent(info->des_addr, status);
}
}  // namespace

void espNowRegisterCallbacks(EspNowRecvFn on_recv, EspNowSentFn on_sent) {
  g_on_recv = on_recv;
  g_on_sent = on_sent;
  esp_now_register_recv_cb(onRecv);
  esp_now_register_send_cb(onSent);
}
