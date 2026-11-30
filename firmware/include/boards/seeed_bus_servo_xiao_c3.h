// Project Cereb -- Seeed Studio "Bus Servo Driver Board for XIAO" (SKU 105990190, schematic rev
// v1.0 2025-02-07) with a XIAO ESP32-C3 ([env:seeed-bus-servo-xiao-c3]). TTL bus only.
//
// The board, per Seeed's schematic (202004237_Servo_Driver_Board_for_Seeed_Studio_XIAO_SCH):
// - Bus TX is XIAO D6, RX is D7 (the same XIAO pins as the Cereb carrier v2).
// - The bus switches direction by itself, like the Waveshare HAT: PNP Q1 turns TXEN on while TX
//   is low, so U4 (74LVC1G126) drives a 0 onto the bus; a 1 or idle releases it to R10's 10k
//   pull-up. While TXEN is on, U5 (74LVC1G125) is off and R6 holds RX high, so our own bytes
//   don't come back. No direction or RX-gate GPIO: PIN_... = -1, as on the HAT.
// - The bus has 470 pF to ground (C19) and only a 10k pull-up for the high level: check 1 Mbit/s
//   with a wired-mode ping/read loop on new hardware.
// - Servo power: 5-12 V on the screw terminal J1, straight to the servo connector J5; a
//   TPS54302 makes 5 V for the XIAO from it.
// - Its own CH343P USB-UART (for use without a XIAO) reaches D6/D7 through solder jumpers JP1 and
//   JP2: they must be open with a XIAO fitted, or the CH343P drives TX too.
// - No RS-485, CAN, LED or button of its own; the XIAO's other pins go to unfitted headers.
//
// XIAO ESP32-C3: D6 = GPIO21, D7 = GPIO20. No user LED (its only LED is the charger's). BOOT is
// GPIO9, the boot strap: read only once the app runs (system/boot_button.h).
#pragma once

#define CEREB_BOARD_ID   "seeed-bus-servo-xiao-c3"
#define CEREB_BOARD_NAME "Seeed Bus Servo Driver Board (XIAO ESP32-C3)"
#define CEREB_HARDWARE_VERSION_DEFAULT "v1"
#define CEREB_NATIVE_USB 1  // Serial is the C3's own USB-Serial-JTAG: its baud rate is ignored
#define CEREB_HAS_CAN   0
#define CEREB_HAS_RS485 0

#define PIN_MOTOR_BUS_DIR       -1  // automatic (Q1 from the TX line itself)
#define PIN_MOTOR_BUS_TX        21  // D6 -> U4 A (through R13 51R)
#define PIN_MOTOR_BUS_RX_ENABLE -1  // automatic (U5 gated by TXEN)
#define PIN_MOTOR_BUS_RX        20  // D7 <- U5 Y (through R11 100R), 10k pull-up R6

#define PIN_STATUS_LED -1
#define PIN_STATUS_LED_ACTIVE_LOW 1
#define CEREB_HAS_STATUS_LED 0  // dashboard hides its LED controls

#define PIN_BOOT_BUTTON 9  // the XIAO's BOOT button
