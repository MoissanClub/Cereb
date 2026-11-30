// Project Cereb -- V2 architecture, Hub device-role operating modes (docs/architecture.md
// §6.5). Dispatches between bridge (today's original Hub behavior) and monitor (new: passive,
// promiscuous-mode observation) based on settings_store.h's HubMode.
#pragma once

#include "../system/settings_store.h"

// Call once from setup(), in Run Mode only.
void hubModeSetup(HubMode mode, uint8_t channel_setting);

// Call every loop() tick.
void hubModeLoop();

// Feeds the shared LED's solid-vs-blink decision (main.cpp): true once this mode considers
// itself "actively working" -- at least one node registered, for bridge; node traffic
// observed recently, for monitor. Same solid/blink visual language as a node's own LED.
bool hubModeActive();

// Packets dropped because they came from another group (PacketHeader.group).
uint32_t hubModeOtherGroupPackets();

// Bridge mode: longest USB write+flush (us) and writes over 10 ms since the last call; resets both.
void hubModeTakeUsbWriteStats(uint32_t *max_us, uint32_t *slow);

// Bridge mode, simulated congestion on (link_impairment.h): fills `buf` with its stats since the
// last call and returns true; false (buf untouched) while it's off.
bool hubModeImpairmentSummary(char *buf, size_t len);

// Bridge mode: per-node relay send scheduling since the last call (deepest per-node queue resets).
void hubModeTxSummary(char *buf, size_t len);
