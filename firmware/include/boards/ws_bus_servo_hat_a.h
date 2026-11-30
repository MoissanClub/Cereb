// Project Cereb -- Waveshare Bus Servo Driver HAT (A) ([env:ws-bus-servo-hat-a]): an
// ESP32-WROOM-32 (the original dual-core ESP32) with its own servo bus circuit, per Waveshare's
// schematic (Bus_Servo_Driver_HAT_(A)_Sch.pdf).
//
// - Bus TX is IO19, RX is IO18, through switch SW1 (ESP32 position; the other position hands the
//   bus to the HAT's second USB-C port and its own CH343 instead).
// - The bus switches direction by itself: a transistor (Q1, Q2 for RS485) turns TXEN on while
//   TX is low, so a 0 bit drives the bus and a 1 bit or idle releases it to its 10k pull-up.
//   While TXEN is on the receive buffer is off, so our own bytes don't come back. No direction
//   or RX-gate GPIO exists: HalfDuplexBus and wired mode skip that part (PIN_... = -1).
// - TX drives the TTL and the RS485 transceivers at once; RX is the AND of both receivers.
// - Serial is UART0 through a CH343 USB-UART, not native USB: its baud rate is the real wire
//   speed, so the PC must open the port at the same rate (CEREB_HOST_SERIAL_BAUD, and in wired
//   mode the motor baud rate -- see node_mode.cpp).
// - No GPIO-driven LED (LED1/LED2 show RS485 traffic, LED3 is power). BOOT is GPIO0.
// - Servo power is the HAT's input voltage, passed straight through to the servos.
#pragma once

#define CEREB_BOARD_ID   "ws-bus-servo-hat-a"
#define CEREB_BOARD_NAME "Waveshare Bus Servo Driver HAT (A)"
#define CEREB_HARDWARE_VERSION_DEFAULT "A"
#define CEREB_NATIVE_USB 0
#define CEREB_HAS_CAN   0
#define CEREB_HAS_RS485 0  // the HAT's RS485 side is driven from the same TX line as TTL, not selectable

#define PIN_MOTOR_BUS_DIR       -1  // automatic (Q1/Q2 from the TX line itself)
#define PIN_MOTOR_BUS_TX        19
#define PIN_MOTOR_BUS_RX_ENABLE -1  // automatic (U6 gated by TXEN)
#define PIN_MOTOR_BUS_RX        18

#define PIN_STATUS_LED -1
#define PIN_STATUS_LED_ACTIVE_LOW 1
#define CEREB_HAS_STATUS_LED 0  // dashboard hides its LED controls

// The ESP32's BOOT strapping pin -- same "only read once the app is running" rule as GPIO9 on
// the C3 (cereb_carrier_v2_c3.h).
#define PIN_BOOT_BUTTON 0
