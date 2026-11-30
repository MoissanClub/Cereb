#pragma once

#include <Arduino.h>

#include "config.h"

// The board's button, read only after boot (board headers' PIN_BOOT_BUTTON). A board can also
// name a second button with PIN_BOOT_BUTTON_2; either one pressed counts as pressed. The C5
// build uses that for the XIAO's own BOOT button (GPIO28) next to the carrier's PAIR (GPIO9),
// so a bare XIAO ESP32-C5 has a button too. GPIO28 is the C5's boot strap: holding it across
// a reset enters download mode, so callers still restart only after the button is released.
inline void bootButtonBegin() {
  pinMode(PIN_BOOT_BUTTON, INPUT_PULLUP);  // button ties it to GND when pressed -- LOW = pressed
#ifdef PIN_BOOT_BUTTON_2
  pinMode(PIN_BOOT_BUTTON_2, INPUT_PULLUP);
#endif
}

inline bool bootButtonPressed() {
#ifdef PIN_BOOT_BUTTON_2
  if (digitalRead(PIN_BOOT_BUTTON_2) == LOW) return true;
#endif
  return digitalRead(PIN_BOOT_BUTTON) == LOW;
}
