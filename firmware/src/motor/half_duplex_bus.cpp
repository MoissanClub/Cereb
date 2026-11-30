#include "half_duplex_bus.h"

#include "config.h"
#include "hal/uart_ll.h"
#include "uart_bus.h"

bool HalfDuplexBus::begin(uint32_t baud_rate) {
  // DIR is a plain digitalWrite() output here, deliberately NOT Serial1's hardware RTS line
  // (unlike node_mode.cpp's wired::begin(), which does use it -- see that function's comment).
  // UART_MODE_RS485_HALF_DUPLEX was tried here too and caused a reproducible bug: a
  // directly-addressed instruction (ping, or any single-ID read) to a real servo intermittently
  // lost the reply's first 1-2 bytes -- byte-exact and repeatable (e.g. "ff ff 06 02 00 f7"
  // arriving as "06 02 00 f7" or "ff 06 02 00 f7"), confirmed independent of polling delay (a
  // 2ms delay before listening made no difference, ruling out a software timing race) and
  // independent of this class's own timeout/quiet-gap logic. Broadcast/sync instructions never
  // showed it. wired::loop() uses the identical RX_ENABLE gating and the same hardware RTS mode
  // without this problem, so the distinguishing factor is this class's write pattern: a single
  // serial_->write(request, request_len) call versus wired::loop()'s byte-by-byte drain loop.
  // Root cause within the UART/RS485 hardware FSM not fully understood; reverting this class to
  // software DIR (the pre-RTS design, already proven reliable for this exact write pattern) was
  // the fastest, most robust fix given how direct and reproducible the A/B result was -- 0/20
  // correct with hardware RTS, 20/20 correct with software DIR, instantly, no other change.
  // A board that switches the bus direction itself (PIN_MOTOR_BUS_DIR -1, the Waveshare HAT,
  // include/boards/ws_bus_servo_hat_a.h) has neither pin.
  // The gates are the selected bus's (uart_bus.h): the 74AHC126's for TTL, the SP3485's DE/RE_N
  // for RS-485. Either way the RX gate is open by default and closed only while sending.
  uart_bus::initGates();
  return beginUart(baud_rate);
}

void HalfDuplexBus::end() {
  if (!serial_) return;
  serial_->end();
  serial_ = nullptr;
}

bool HalfDuplexBus::beginUart(uint32_t baud_rate) {
  // Every transmission now genuinely disables the 74AHC126's RX gate (Hi-Z output), so the
  // ESP32's RX input floats for that window -- a classic noise antenna. A pull-up holds it at
  // UART's correct idle-high level instead. Must be set before Serial1.begin() -- the pad's
  // pull-up setting persists after the pin is also assigned the UART RX function.
  pinMode(PIN_MOTOR_BUS_RX, INPUT_PULLUP);
  serial_ = &Serial1;
  serial_->begin(baud_rate, SERIAL_8N1, PIN_MOTOR_BUS_RX, PIN_MOTOR_BUS_TX);
  return true;
}

// Sends `data` with the bus gates switched around it, and turns the bus around (DIR low, RX
// gate open) the moment the UART's last stop bit is out. A servo starts replying ~10-15us
// after the request's last stop bit, so the turnaround must never be later than that.
//
// None of the softer options held up on hardware in wireless mode:
// - Serial1.flush() waits on a semaphore given from the TX-done ISR and can return tens of
//   microseconds late.
// - Busy-polling the UART idle flag with interrupts enabled loses whenever a WiFi/USB ISR on
//   this single core lands near the end of the transmission: TX finishes during the ISR, and
//   the RX gate opens late.
// Both kept the RX gate closed over the start of the reply: the "first 1-2 reply bytes lost"
// bug (docs/architecture.md §6.5), seen in wireless mode as sync_read replies missing servo 1's
// leading bytes, which fails lerobot calibration.
//
// So the request's final kMaskedTailBytes (all of it for typical 6-50 byte motor commands) go
// straight into the hardware TX FIFO with interrupts masked. Interrupts stay masked until DIR
// is low and RX is open. Only plain register writes and GPIO writes run in that window, no
// driver/RTOS calls. It lasts the tail's wire time, <= kMaskedTailBytes x 10us at 1Mbaud.
// Any longer head goes through the normal driver write() first. If an ISR lets the FIFO drain
// before the tail is appended, that only puts a gap mid-packet, which servos tolerate (tested:
// 1ms gaps).
//
// On a board that switches direction itself there is nothing to turn around: the request is
// just written, and the call returns once its last stop bit is out, as on the other boards.
void HalfDuplexBus::sendRequest(const uint8_t *data, size_t len) {
  constexpr size_t kMaskedTailBytes = 64;
  uart_dev_t *hw = UART_LL_GET_HW(1);  // Serial1 is UART1

  if (kBoardSwitchesDirection) {
    serial_->write(data, len);
    while (hw->status.txfifo_cnt > 0 || !uart_ll_is_tx_idle(hw)) {
    }
    return;
  }

  uart_bus::setRxGate(false);  // disable RX first -- no echo of what we send
  uart_bus::setTxGate(true);

  size_t head = len > kMaskedTailBytes ? len - kMaskedTailBytes : 0;
  if (head > 0) {
    serial_->write(data, head);
    while (hw->status.txfifo_cnt > 2) {  // let the head drain, so the masked wait stays short
    }
  }

  portENTER_CRITICAL(&turnaround_mux_);
  for (size_t i = head; i < len;) {
    uint32_t space = uart_ll_get_txfifo_len(hw);
    if (space == 0) continue;
    uint32_t n = space < len - i ? space : static_cast<uint32_t>(len - i);
    uart_ll_write_txfifo(hw, data + i, n);
    i += n;
  }
  while (!uart_ll_is_tx_idle(hw)) {
  }
  uart_bus::setTxGate(false);
  uart_bus::setRxGate(true);  // now safe to listen for the real reply
  portEXIT_CRITICAL(&turnaround_mux_);
}

void HalfDuplexBus::send(const uint8_t *request, size_t request_len) {
  if (!serial_) return;  // begin() was never called
  sendRequest(request, request_len);
}

bool HalfDuplexBus::transact(const uint8_t *request, size_t request_len, uint8_t *out_response,
                              size_t response_len, uint32_t timeout_us) {
  if (!serial_) return false;  // begin() was never called
  // Drop anything left over from an earlier failed/aborted transaction so it can't be
  // misread as part of this one.
  while (serial_->available()) serial_->read();

  sendRequest(request, request_len);

  size_t received = 0;
  uint32_t start_us = micros();
  while (micros() - start_us < timeout_us) {
    if (!serial_->available()) continue;
    out_response[received++] = static_cast<uint8_t>(serial_->read());
    if (received == response_len) return true;
  }
  return false;
}

size_t HalfDuplexBus::transactVariable(const uint8_t *request, size_t request_len,
                                       uint8_t *out_response, size_t out_capacity,
                                       uint32_t overall_timeout_us, uint32_t quiet_gap_us,
                                       uint32_t first_byte_timeout_us,
                                       ReplyCompleteFn is_complete, void *ctx) {
  if (!serial_) return 0;  // begin() was never called
  while (serial_->available()) serial_->read();

  sendRequest(request, request_len);

  size_t received = 0;
  uint32_t start_us = micros();
  uint32_t last_byte_us = start_us;
  while (micros() - start_us < overall_timeout_us) {
    if (!serial_->available()) {
      if (received > 0 && micros() - last_byte_us >= quiet_gap_us) return received;
      if (received == 0 && micros() - start_us >= first_byte_timeout_us) return 0;
      continue;
    }
    out_response[received] = static_cast<uint8_t>(serial_->read());
    last_byte_us = micros();
    received++;
    if (received == out_capacity) return received;
    if (is_complete && is_complete(out_response, received, ctx)) return received;
  }
  return received;
}
