// Project Cereb -- what a raw servo instruction packet is, for the protocol-agnostic relay
// (wireless mode's node, and the Hub's per-node send scheduling). Header-only, no Arduino.
#pragma once

#include <cstddef>
#include <cstdint>

// Whether a servo will answer `request` at all. The relay is otherwise protocol-agnostic, but
// it must not sit out the full reply timeout for instructions nobody answers: lerobot reads
// straight after a broadcast sync_write, and a 20ms wait there made that read miss the SDK's
// reply timeout. A plain "no first byte within N ms" cutoff doesn't work either: a unicast
// EEPROM write (e.g. lerobot calibration's Homing_Offset) is answered only after the servo has
// saved it, which takes longer.
//
// Feetech STS / Dynamixel 1.0: FF FF ID LEN INSTR ...   Dynamixel 2.0: FF FF FD 00 ID LEN_L
// LEN_H INSTR ... A unicast ID always gets a status reply. Broadcast ID 0xFE gets none, except
// for the read-type broadcasts where every addressed servo replies: ping (0x01), sync read
// (0x82), fast sync read (0x8A, Dynamixel 2.0) and bulk read (0x92). Unrecognized framing is
// treated as expecting a reply, i.e. the old full-timeout behavior.
inline bool expectsReply(const uint8_t *request, size_t len) {
  if (len < 5 || request[0] != 0xFF || request[1] != 0xFF) return true;
  uint8_t id, instr;
  if (request[2] == 0xFD && request[3] == 0x00) {
    if (len < 8) return true;
    id = request[4];
    instr = request[7];
  } else {
    id = request[2];
    instr = request[4];
  }
  if (id != 0xFE) return true;
  return instr == 0x01 || instr == 0x82 || instr == 0x8A || instr == 0x92;
}

// A goal-style write a newer one of the same kind makes obsolete: a broadcast write (0x03) or
// sync_write (0x83), no reply expected. Returns true and sets `key` (protocol, instruction,
// start address) when `request` is one; two requests with the same key write the same
// registers, so only the newest needs to reach the servos.
inline bool replaceableWriteKey(const uint8_t *request, size_t len, uint32_t *key) {
  if (len < 7 || request[0] != 0xFF || request[1] != 0xFF) return false;
  if (request[2] == 0xFD && request[3] == 0x00) {  // Dynamixel 2.0: address is 2 bytes
    if (len < 10 || request[4] != 0xFE) return false;
    uint8_t instr = request[7];
    if (instr != 0x03 && instr != 0x83) return false;
    *key = (2u << 24) | (static_cast<uint32_t>(instr) << 16) | request[8] | (request[9] << 8);
    return true;
  }
  if (request[2] != 0xFE) return false;  // Feetech STS / Dynamixel 1.0
  uint8_t instr = request[4];
  if (instr != 0x03 && instr != 0x83) return false;
  *key = (1u << 24) | (static_cast<uint32_t>(instr) << 16) | request[5];
  return true;
}
