// Project Cereb -- Seeed Studio "Bus Servo Driver Board for XIAO" with a XIAO ESP32-C5
// ([env:seeed-bus-servo-xiao-c5]). TTL bus only. The board itself is described in
// seeed_bus_servo_xiao_c3.h; only the module differs. The C5 is dual-band: ESP-NOW on 2.4 or
// 5 GHz (settings "wifi_band", mesh/radio_channel.h).
//
// XIAO ESP32-C5: D6 = GPIO11, D7 = GPIO12 (as on cereb_carrier_v2_c5.h).
// - LED: the XIAO's yellow user LED on GPIO27. GPIO27 is a strapping pin that must be high at
//   reset, so the LED is wired from 3.3 V to the pin (active LOW, its path the pull-up), like the
//   v3 carrier's STATUS LED. Not yet checked on hardware.
// - Button: the XIAO's BOOT button, GPIO28 (the boot strap; pulled up on the module): read only
//   once the app runs, and never restart while it's held (system/boot_button.h).
#pragma once

#define CEREB_BOARD_ID   "seeed-bus-servo-xiao-c5"
#define CEREB_BOARD_NAME "Seeed Bus Servo Driver Board (XIAO ESP32-C5)"
#define CEREB_HARDWARE_VERSION_DEFAULT "v1"
#define CEREB_NATIVE_USB 1  // Serial is the C5's own USB-Serial-JTAG: its baud rate is ignored
#define CEREB_HAS_CAN   0
#define CEREB_HAS_RS485 0

#define PIN_MOTOR_BUS_DIR       -1  // automatic (Q1 from the TX line itself)
#define PIN_MOTOR_BUS_TX        11  // D6 -> U4 A (through R13 51R)
#define PIN_MOTOR_BUS_RX_ENABLE -1  // automatic (U5 gated by TXEN)
#define PIN_MOTOR_BUS_RX        12  // D7 <- U5 Y (through R11 100R), 10k pull-up R6

#define PIN_STATUS_LED 27
#define PIN_STATUS_LED_ACTIVE_LOW 1
#ifndef CEREB_HAS_STATUS_LED
#define CEREB_HAS_STATUS_LED 1
#endif

#define PIN_BOOT_BUTTON 28  // the XIAO's BOOT button
