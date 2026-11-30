// can_bus.h on ESP-IDF's esp_twai driver. The driver hands received frames to an interrupt
// callback rather than a queue, so this keeps its own RX queue; bus-off and errors also arrive as
// callbacks; and transmit takes a pointer to the frame, which must stay valid until it's sent.
#include "can_bus.h"

#include "can_bitrate.h"
#include "config.h"

#if CEREB_HAS_CAN

#include <esp_twai.h>
#include <esp_twai_onchip.h>
#include <freertos/queue.h>
#include "../system/diagnostics.h"

namespace can_bus {

namespace {
constexpr uint32_t kTxQueueDepth = 16;
constexpr UBaseType_t kRxQueueDepth = 64;  // as can_bus.cpp: a whole arm replying at once
// Frames handed to twai_node_transmit(), reused round-robin. Twice the queue depth, so a slot is
// only reused once 2 x kTxQueueDepth - 1 later frames were accepted -- by then it has left the
// queue and the controller's TX buffers.
constexpr uint32_t kTxSlots = 2 * kTxQueueDepth;

twai_node_handle_t g_node = nullptr;
QueueHandle_t g_rx_queue = nullptr;
bool g_running = false;
twai_frame_t g_tx_frame[kTxSlots];
uint8_t g_tx_data[kTxSlots][8];
uint32_t g_tx_next = 0;
uint32_t g_tx_frames = 0;
uint32_t g_rx_frames = 0;
uint32_t g_bus_off_count = 0;
// Written by the driver's callbacks (interrupt context).
volatile uint32_t g_tx_failed = 0;
volatile uint32_t g_rx_missed = 0;
volatile uint32_t g_arb_lost = 0;
volatile bool g_bus_off = false;    // went bus-off; poll() starts recovery
volatile bool g_recovering = false;

bool onRxDone(twai_node_handle_t node, const twai_rx_done_event_data_t *, void *) {
  uint8_t data[8];
  twai_frame_t rx = {};
  rx.buffer = data;
  rx.buffer_len = sizeof(data);
  if (twai_node_receive_from_isr(node, &rx) != ESP_OK) return false;
  CanFrame f;
  f.id = rx.header.id;
  f.extended = rx.header.ide;
  f.rtr = rx.header.rtr;
  f.len = rx.header.dlc > 8 ? 8 : rx.header.dlc;
  if (!f.rtr) memcpy(f.data, data, f.len);
  BaseType_t woken = pdFALSE;
  if (xQueueSendFromISR(g_rx_queue, &f, &woken) != pdTRUE) g_rx_missed = g_rx_missed + 1;
  return woken == pdTRUE;
}

bool onTxDone(twai_node_handle_t, const twai_tx_done_event_data_t *edata, void *) {
  if (!edata->is_tx_success) g_tx_failed = g_tx_failed + 1;
  return false;
}

bool onStateChange(twai_node_handle_t, const twai_state_change_event_data_t *edata, void *) {
  if (edata->new_sta == TWAI_ERROR_BUS_OFF) g_bus_off = true;
  if (edata->new_sta == TWAI_ERROR_ACTIVE) g_recovering = false;
  return false;
}

bool onError(twai_node_handle_t, const twai_error_event_data_t *edata, void *) {
  if (edata->err_flags.arb_lost) g_arb_lost = g_arb_lost + 1;
  return false;
}

// After the driver lets go: CAN_TX back to an input, so the transceiver sits recessive.
void releasePins() {
  pinMode(PIN_CAN_TX, INPUT);
  pinMode(PIN_CAN_RX, INPUT);
}
}  // namespace

bool begin(uint32_t bitrate, CanMode mode) {
  if (g_running) end();
  if (!can_bitrate::isSupported(bitrate)) return false;
  if (!g_rx_queue) g_rx_queue = xQueueCreate(kRxQueueDepth, sizeof(CanFrame));
  if (!g_rx_queue) return false;
  xQueueReset(g_rx_queue);

  twai_onchip_node_config_t config = {};
  config.io_cfg.tx = static_cast<gpio_num_t>(PIN_CAN_TX);
  config.io_cfg.rx = static_cast<gpio_num_t>(PIN_CAN_RX);
  config.io_cfg.quanta_clk_out = GPIO_NUM_NC;
  config.io_cfg.bus_off_indicator = GPIO_NUM_NC;
  config.bit_timing.bitrate = bitrate;
  config.bit_timing.sp_permill = 800;  // sampled at 80%, ESP-IDF's usual 1 Mbit/s timing
  config.fail_retry_cnt = -1;          // retransmit until sent (CAN's own behaviour)
  config.tx_queue_depth = kTxQueueDepth;
  // Self-test: no ACK needed, and the controller takes its own frames back -- the node's mode,
  // not a per-frame flag (send()'s self_receive is kept for callers' clarity).
  config.flags.enable_self_test = mode == CanMode::kSelfTest;
  config.flags.enable_loopback = mode == CanMode::kSelfTest;
  config.flags.enable_listen_only = mode == CanMode::kListenOnly;

  if (twai_new_node_onchip(&config, &g_node) != ESP_OK) {
    g_node = nullptr;
    releasePins();
    return false;
  }
  twai_event_callbacks_t callbacks = {};
  callbacks.on_tx_done = onTxDone;
  callbacks.on_rx_done = onRxDone;
  callbacks.on_state_change = onStateChange;
  callbacks.on_error = onError;
  if (twai_node_register_event_callbacks(g_node, &callbacks, nullptr) != ESP_OK ||
      twai_node_enable(g_node) != ESP_OK) {
    twai_node_delete(g_node);
    g_node = nullptr;
    releasePins();
    return false;
  }
  g_tx_frames = g_rx_frames = g_bus_off_count = 0;
  g_tx_failed = g_rx_missed = g_arb_lost = 0;
  g_bus_off = g_recovering = false;
  g_running = true;
  return true;
}

void end() {
  if (!g_running) return;
  // The driver's interrupt hands event-group updates to FreeRTOS's timer task, which applies
  // them later; twai_node_delete() frees that event group. Deleting right after the last frame
  // (a self-test's end) let the timer task write to freed memory and panic (C3, ESP-IDF 5.5). So:
  // let transmissions finish, stop the interrupts, and give the timer task (priority 1, as
  // loop()'s) time to run its queue before deleting.
  twai_node_transmit_wait_all_done(g_node, 50);
  twai_node_disable(g_node);
  delay(5);
  twai_node_delete(g_node);
  g_node = nullptr;
  releasePins();
  g_running = false;
}

bool running() { return g_running; }

bool send(const CanFrame &frame, uint32_t timeout_ms, bool self_receive) {
  (void)self_receive;  // the node's mode decides (begin())
  if (!g_running || frame.len > 8) return false;
  uint32_t slot = g_tx_next;
  twai_frame_t &tx = g_tx_frame[slot];
  tx = {};
  tx.header.id = frame.id;
  tx.header.ide = frame.extended;
  tx.header.rtr = frame.rtr;
  tx.header.dlc = frame.len;
  if (!frame.rtr) {
    memcpy(g_tx_data[slot], frame.data, frame.len);
    tx.buffer = g_tx_data[slot];
    tx.buffer_len = frame.len;
  }
  if (twai_node_transmit(g_node, &tx, static_cast<int>(timeout_ms)) != ESP_OK) return false;
  g_tx_next = (slot + 1) % kTxSlots;
  g_tx_frames++;
  return true;
}

bool receive(CanFrame &frame, uint32_t timeout_ms) {
  if (!g_running) return false;
  if (xQueueReceive(g_rx_queue, &frame, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return false;
  g_rx_frames++;
  return true;
}

void poll() {
  if (!g_running || !g_bus_off) return;
  // TEC passed 255 (e.g. transmitting with nothing to ACK, or a shorted bus). Recovery waits for
  // 128 x 11 recessive bits; the node then goes back to error-active by itself.
  g_bus_off = false;
  g_bus_off_count++;
  diag::event("CAN bus-off (%lu so far), recovering", static_cast<unsigned long>(g_bus_off_count));
  g_recovering = true;
  twai_node_recover(g_node);
}

CanStats stats() {
  CanStats s;
  s.tx_frames = g_tx_frames;
  s.rx_frames = g_rx_frames;
  s.bus_off_count = g_bus_off_count;
  twai_node_status_t status;
  twai_node_record_t record;
  if (g_running && twai_node_get_info(g_node, &status, &record) == ESP_OK) {
    s.state = status.state != TWAI_ERROR_BUS_OFF ? "running"
              : g_recovering                      ? "recovering"
                                                  : "bus-off";
    s.tx_failed = g_tx_failed;
    s.rx_missed = g_rx_missed;
    s.rx_overrun = 0;  // not reported by esp_twai
    s.arb_lost = g_arb_lost;
    s.bus_errors = record.bus_err_num;
    s.tx_error_counter = status.tx_error_count;
    s.rx_error_counter = status.rx_error_count;
  }
  return s;
}

}  // namespace can_bus

#else  // no CAN on this board: begin() fails and nothing touches a pin

namespace can_bus {
bool begin(uint32_t, CanMode) { return false; }
void end() {}
bool running() { return false; }
bool send(const CanFrame &, uint32_t, bool) { return false; }
bool receive(CanFrame &, uint32_t) { return false; }
void poll() {}
CanStats stats() { return CanStats(); }
}  // namespace can_bus

#endif  // CEREB_HAS_CAN
