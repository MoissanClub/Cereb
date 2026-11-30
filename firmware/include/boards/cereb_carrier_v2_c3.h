// Project Cereb -- the Cereb carrier board, hardware v2 ([env:cereb-carrier-v2-c3]): a Seeed XIAO
// ESP32-C3 soldered onto a 4-layer carrier with three motor buses (half-duplex TTL through a
// 74AHC126, RS-485 through an SP3485, CAN through an SN65HVD230), a 6-48 V input and an onboard
// status LED. KiCad sources and spec: hardware/carrier-v2/. Pins below come from that board's
// netlist (hardware/carrier-v2/tools/design.py, MOD1). (Carrier v1 was a hand-wired breadboard
// prototype of the TTL circuit, docs/boards.md section 2; its builds were removed 2026-11-29.)
//
// XIAO pin -> GPIO -> v2 net:
//   D0 GPIO2  CAN_TX      D4 GPIO6  RS485_DE    D8  GPIO8  STATUS_LED
//   D1 GPIO3  CAN_RX      D5 GPIO7  TTL_TXEN    D9  GPIO9  PAIR_BTN (SW1, also the XIAO's BOOT)
//   D2 GPIO4  VOLT_SENSE  D6 GPIO21 UART_TX     D10 GPIO10 TTL_RXEN
//   D3 GPIO5  RS485_RE_N  D7 GPIO20 UART_RX
//
// UART_TX/UART_RX are shared by the TTL buffer (U1) and the RS-485 transceiver (U2): only one
// bus may drive UART_RX at a time. The board's pull resistors default to TTL with RS-485 off
// (RS485_RE_N pulled up = receiver off, RS485_DE pulled down = driver off; TTL_TXEN/TTL_RXEN
// pulled down = both 74AHC126 gates off until firmware drives them). The settings' motor bus
// (settings_store.h MotorBus) picks the bus the firmware uses; it leaves the others' pins alone,
// so the pull resistors keep those buses idle. motor/uart_bus.h switches between TTL and RS-485.
#pragma once

#define CEREB_BOARD_ID   "cereb-carrier-v2-c3"
// The ID before 2026-11-29 (build "cereb-carrier-v2"): OTA still accepts its images, so this
// board can go back to an older release.
#define CEREB_BOARD_ID_OLD "cereb-carrier-v2"
#define CEREB_BOARD_NAME "Cereb carrier v2 (XIAO ESP32-C3)"

#define CEREB_HARDWARE_VERSION_DEFAULT "v2"
#define CEREB_NATIVE_USB 1  // Serial is the C3's own USB-Serial-JTAG: its baud rate is ignored
#define CEREB_HAS_CAN   1  // U3 SN65HVD230 on PIN_CAN_TX/PIN_CAN_RX (classic CAN, up to 1 Mbit/s)
#define CEREB_HAS_RS485 1  // U2 SP3485, sharing UART_TX/UART_RX with the TTL bus

// TTL half-duplex bus through the 74AHC126 (U1). Its two gates are driven separately:
// - TX gate (1OE, PIN_MOTOR_BUS_DIR): wired mode (node_mode.cpp, wired::begin()) binds it to
//   Serial1's hardware RTS line in RS-485 half-duplex mode, so the UART switches it itself, in
//   step with its TX shift register. HalfDuplexBus (wireless relay, paired mode) uses a plain
//   digitalWrite() instead: hardware RTS corrupted replies with that class's single-shot
//   write pattern (HalfDuplexBus::begin() has the A/B-tested finding).
// - RX gate (2OE, PIN_MOTOR_BUS_RX_ENABLE) is off while transmitting, so our own bytes never
//   echo back. An always-on receiver did echo them, and discarding exactly the request's bytes
//   proved fragile under rapid back-to-back requests (a GUI polling positions): a new request
//   caught mid-discard misaligned every reply after it.
#define PIN_MOTOR_BUS_DIR       7   // TTL_TXEN -> U1 pin 1 (1OE), TX gate
#define PIN_MOTOR_BUS_TX        21  // UART_TX  -> U1 pin 2 (1A); also U2 DI
#define PIN_MOTOR_BUS_RX_ENABLE 10  // TTL_RXEN -> U1 pin 4 (2OE), RX gate
#define PIN_MOTOR_BUS_RX        20  // UART_RX  <- U1 pin 6 (2Y); also U2 RO (10k pull-up R14)

// RS-485 (U2, SP3485EN): shares UART_TX/UART_RX with the TTL bus (motor/uart_bus.h).
#define PIN_RS485_RE_N 5  // receiver enable, active LOW (10k pull-up R11: receiver off by default)
#define PIN_RS485_DE   6  // driver enable, active HIGH (10k pull-down R12: driver off by default)

// CAN (U3, SN65HVD230) on the C3's TWAI controller (motor/can_bus.h). GPIO2 is a strapping pin
// and must be HIGH at reset; R10 (10k to 3.3 V) holds it there, which is also the transceiver's
// recessive TX level. Firmware leaves GPIO2 alone until the CAN driver starts, so a low on
// CAN_TX never reaches the bus before then.
#define PIN_CAN_TX 2
#define PIN_CAN_RX 3

// Input-voltage sense: V_RAW through R1 100k / R2 4.7k (1%), filtered by C2 100nF. 48 V in is
// about 2.15 V at the pin, within the ADC's range at 11 dB attenuation. Not used by firmware yet.
#define PIN_VOLT_SENSE 4
#define VOLT_SENSE_DIVIDER ((100.0f + 4.7f) / 4.7f)

// Onboard red LED D2: GPIO8 -> LED cathode, anode to 3.3 V through R16 1k, so it's active LOW
// (as main.cpp's writeLed() assumes). The LED and resistor also hold GPIO8, a strapping pin, HIGH
// at reset, as the ROM requires.
#define PIN_STATUS_LED 8
#define PIN_STATUS_LED_ACTIVE_LOW 1
#ifndef CEREB_HAS_STATUS_LED
#define CEREB_HAS_STATUS_LED 1
#endif

// SW1 "PAIR" and the XIAO's own BOOT button both pull GPIO9 to GND. GPIO9 is also the C3's
// boot-mode strapping pin: the ROM samples it for a few ms after any reset (EN, power-on or
// ESP.restart()), and LOW then means download mode instead of the firmware. So it's read only
// once the app is running, and the firmware never restarts while it's held (main.cpp,
// docs/architecture.md section 3.4 point 4).
#define PIN_BOOT_BUTTON 9
