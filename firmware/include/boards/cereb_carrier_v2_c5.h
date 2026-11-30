// Project Cereb -- the Cereb carrier board, hardware v2, with a Seeed XIAO ESP32-C5 in place of
// the XIAO ESP32-C3 ([env:cereb-carrier-v2-c5]). Same carrier and nets as cereb_carrier_v2_c3.h;
// only the module differs, so the same XIAO pins land on different GPIOs. The C5 is dual-band:
// ESP-NOW can run on 2.4 GHz or 5 GHz (settings "wifi_band", mesh/radio_channel.h).
//
// XIAO pin -> GPIO (Seeed's XIAO ESP32-C5 pin map) -> v2 net:
//   D0 GPIO1  CAN_TX      D4 GPIO23 RS485_DE    D8  GPIO8  STATUS_LED
//   D1 GPIO0  CAN_RX      D5 GPIO24 TTL_TXEN    D9  GPIO9  PAIR_BTN (SW1)
//   D2 GPIO25 VOLT_SENSE  D6 GPIO11 UART_TX     D10 GPIO10 TTL_RXEN
//   D3 GPIO7  RS485_RE_N  D7 GPIO12 UART_RX
//
// Differences from the C3 that matter on this carrier:
// - SW1 "PAIR" (D9) is a plain GPIO here, not the chip's boot strap: the C5's BOOT is GPIO28,
//   the XIAO's own BOOT button, which isn't on the header. So holding PAIR across a reset is
//   harmless on the C5, and the XIAO's BOOT button is the one that enters download mode. The
//   firmware reads both buttons after boot as one (PIN_BOOT_BUTTON_2 below). GPIO9
//   has no pull-up on the module or the carrier; main.cpp's INPUT_PULLUP provides it.
// - VOLT_SENSE lands on GPIO25, which has no ADC on the C5 (ADC1 is GPIO1-6): input-voltage
//   sense can't work with this module. GPIO25 is also a strapping pin (SDIO sampling edge,
//   floating by default); the divider's level there only matters for SDIO boot, never used.
// - RS485_RE_N lands on GPIO7, a strapping pin (JTAG signal source, only consulted when an
//   eFuse asks for it); R11's 10k pull-up gives it a defined level at reset either way.
// - The C5's other strapping pins (GPIO2, GPIO3, GPIO26-28) aren't on the header. GPIO27 is the
//   XIAO's yellow user LED and GPIO26 its battery-sense enable; neither is used here.
//
// Pull resistors, bus sharing and LED wiring are the carrier's, unchanged: see
// cereb_carrier_v2_c3.h.
#pragma once

#define CEREB_BOARD_ID   "cereb-carrier-v2-c5"
#define CEREB_BOARD_NAME "Cereb carrier v2 (XIAO ESP32-C5)"

#define CEREB_HARDWARE_VERSION_DEFAULT "v2"
#define CEREB_NATIVE_USB 1  // Serial is the C5's own USB-Serial-JTAG: its baud rate is ignored
// U3 SN65HVD230 on PIN_CAN_TX/PIN_CAN_RX (classic CAN, up to 1 Mbit/s; motor/can_bus.h).
#define CEREB_HAS_CAN   1
#define CEREB_HAS_RS485 1  // U2 SP3485, sharing UART_TX/UART_RX with the TTL bus

// TTL half-duplex bus: same 74AHC126 gating as the C3 build of this carrier.
#define PIN_MOTOR_BUS_DIR       24  // TTL_TXEN -> U1 pin 1 (1OE), TX gate
#define PIN_MOTOR_BUS_TX        11  // UART_TX  -> U1 pin 2 (1A); also U2 DI
#define PIN_MOTOR_BUS_RX_ENABLE 10  // TTL_RXEN -> U1 pin 4 (2OE), RX gate
#define PIN_MOTOR_BUS_RX        12  // UART_RX  <- U1 pin 6 (2Y); also U2 RO (10k pull-up R14)

// RS-485 (U2): when the settings' motor bus is RS-485 (motor/uart_bus.h). CAN (U3): when the
// settings' motor bus is CAN (see CEREB_HAS_CAN above); GPIO1/GPIO0 aren't strapping pins here.
#define PIN_RS485_RE_N 7
#define PIN_RS485_DE   23
#define PIN_CAN_TX 1
#define PIN_CAN_RX 0

// Input-voltage sense: wired to GPIO25, which has no ADC on the C5 (see above). -1 = not
// available on this module.
#define PIN_VOLT_SENSE -1

// Onboard red LED D2: GPIO8 -> LED cathode, anode to 3.3 V through R16 1k: active LOW.
#define PIN_STATUS_LED 8
#define PIN_STATUS_LED_ACTIVE_LOW 1
#ifndef CEREB_HAS_STATUS_LED
#define CEREB_HAS_STATUS_LED 1
#endif

// SW1 "PAIR" on D9. Unlike the C3 build it isn't the boot strap (see above), but the firmware
// treats it the same way: read only after boot.
#define PIN_BOOT_BUTTON 9
// The XIAO's own BOOT button (GPIO28, the boot strap; pulled up on the module) does the same,
// so a bare XIAO ESP32-C5 off the carrier has a button too (system/boot_button.h).
#define PIN_BOOT_BUTTON_2 28
