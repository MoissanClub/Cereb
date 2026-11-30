#include "rs485_check.h"

#include <ArduinoJson.h>

#include "config.h"
#include "uart_bus.h"

namespace {

constexpr uint32_t kSelfTestBauds[] = {57600, 115200, 1000000, 2000000, 3000000, 4000000};
constexpr size_t kPatternLen = 64;
constexpr uint8_t kRounds = 4;  // patterns sent per baud rate
constexpr size_t kListenCapacity = 2048;

// Every bit transition first (0x55 0xAA 0x00 0xFF 0x0F 0xF0), then 0x01, 0x02, ... A single
// 0xFF, never two in a row (see rs485_check.h).
void fillPattern(uint8_t *p) {
  const uint8_t head[] = {0x55, 0xAA, 0x00, 0xFF, 0x0F, 0xF0};
  for (size_t i = 0; i < kPatternLen; i++) p[i] = i < sizeof(head) ? head[i] : static_cast<uint8_t>(i - sizeof(head) + 1);
}

// A pattern and its reply both fit the UART's RX buffer, so nothing is lost while it is written.
void startUart(uint32_t baud) {
  uart_bus::select(uart_bus::Kind::kRs485);
  uart_bus::initGates();
  pinMode(PIN_MOTOR_BUS_RX, INPUT_PULLUP);  // as HalfDuplexBus does: idle-high while RO is off
  Serial1.setRxBufferSize(kListenCapacity);
  Serial1.begin(baud, SERIAL_8N1, PIN_MOTOR_BUS_RX, PIN_MOTOR_BUS_TX);
  delay(2);
  while (Serial1.available()) Serial1.read();
}

// Back to the saved motor bus, with every gate on its pull resistor.
void stopUart(uart_bus::Kind saved) {
  uart_bus::setTxGate(false);
  Serial1.end();
  uart_bus::releaseGates();
  uart_bus::select(saved);
}

String noRs485() {
  return "{\"ok\":false,\"error\":\"this board has no RS-485 bus\"}";
}

}  // namespace

String runRs485SelfTestJson(uint32_t baud) {
  if (!CEREB_HAS_RS485 || PIN_MOTOR_BUS_DIR < 0) return noRs485();
  JsonDocument doc;
  uint32_t start = millis();
  uart_bus::Kind saved = uart_bus::selected();
  uint8_t pattern[kPatternLen], echo[kPatternLen];
  fillPattern(pattern);

  bool all_ok = true, any_received = false, any_mismatched = false;
  JsonArray rates = doc["rates"].to<JsonArray>();
  for (uint32_t b : kSelfTestBauds) {
    if (baud && b != baud) continue;
    startUart(b);
    uart_bus::setRxGate(true);
    uart_bus::setTxGate(true);  // driver and receiver both on: a loopback through the transceiver
    // The pattern's wire time plus a margin for the UART's RX timeout to hand the bytes over.
    uint32_t wait_us = static_cast<uint32_t>(kPatternLen * 10ULL * 1000000ULL / b) + 5000;
    uint8_t sent = 0, received = 0, mismatched = 0;
    for (uint8_t r = 0; r < kRounds; r++) {
      Serial1.write(pattern, kPatternLen);
      Serial1.flush();
      sent++;
      size_t got = 0;
      uint32_t t0 = micros();
      while (got < kPatternLen && micros() - t0 < wait_us) {
        if (Serial1.available()) echo[got++] = static_cast<uint8_t>(Serial1.read());
      }
      if (got == kPatternLen) received++;
      if (got > 0 && (got != kPatternLen || memcmp(echo, pattern, kPatternLen) != 0)) mismatched++;
      delay(1);
    }
    stopUart(saved);

    bool ok = received == kRounds && mismatched == 0;
    all_ok = all_ok && ok;
    any_received = any_received || received > 0;
    any_mismatched = any_mismatched || mismatched > 0;
    JsonObject rate = rates.add<JsonObject>();
    rate["baud"] = b;
    rate["ok"] = ok;
    rate["sent"] = sent;
    rate["received"] = received;
    rate["mismatched"] = mismatched;
  }
  if (rates.size() == 0) {
    doc["ok"] = false;
    doc["error"] = "not a self-test baud rate (57600, 115200, 1000000, 2000000, 3000000, 4000000)";
  } else {
    doc["ok"] = all_ok;
    if (!all_ok) {
      doc["error"] = !any_received ? "nothing came back: check RS485_DE, RS485_RE_N, the SP3485 and UART_RX"
                     : any_mismatched ? "bytes came back changed: the TTL buffer may still drive UART_RX, "
                                        "or a baud rate is off"
                                      : "some patterns were lost";
    }
  }
  doc["ms"] = millis() - start;
  String out;
  serializeJson(doc, out);
  return out;
}

String runRs485ListenJson(uint32_t baud, uint32_t ms) {
  if (!CEREB_HAS_RS485 || PIN_MOTOR_BUS_DIR < 0) return noRs485();
  if (baud < 9600 || baud > 5000000) return "{\"ok\":false,\"error\":\"baud must be 9600-5000000\"}";
  JsonDocument doc;
  uart_bus::Kind saved = uart_bus::selected();
  static uint8_t heard[kListenCapacity];
  uint8_t pattern[kPatternLen];
  fillPattern(pattern);

  startUart(baud);  // receiver on, driver off: never drives A/B
  size_t n = 0;
  uint32_t start = millis();
  while (millis() - start < ms) {
    while (Serial1.available() && n < kListenCapacity) heard[n++] = static_cast<uint8_t>(Serial1.read());
    delay(1);  // let WiFi run: the RX buffer holds a whole window at 4 Mbit/s for well over 1 ms
  }
  stopUart(saved);

  size_t patterns = 0;
  for (size_t i = 0; i + kPatternLen <= n;) {
    if (memcmp(heard + i, pattern, kPatternLen) == 0) {
      patterns++;
      i += kPatternLen;
    } else {
      i++;
    }
  }
  doc["baud"] = baud;
  doc["ms"] = ms;
  doc["bytes"] = n;
  doc["patterns"] = patterns;
  String first;
  for (size_t i = 0; i < n && i < 16; i++) {
    char byte[4];
    snprintf(byte, sizeof(byte), i ? " %02x" : "%02x", heard[i]);
    first += byte;
  }
  doc["first"] = first;
  String out;
  serializeJson(doc, out);
  return out;
}
