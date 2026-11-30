// Project Cereb -- V2 architecture, Node device-role operating modes (docs/architecture.md
// §6.5). Dispatches among wired/wireless/paired based on settings_store.h's NodeWorkingMode, called from main.cpp once in Run Mode.
#pragma once

#include "config.h"
#include "hub_client.h"
#include "../motor/motor_bus.h"
#include "../system/settings_store.h"
#include "paired_mesh.h"

struct NodeModeContext {
  const CerebSettings *settings;
  // Only constructed/begun by main.cpp for NODE_MODE_PAIRED -- wired/wireless are
  // protocol-agnostic by design and bypass MotorProtocol/device profiles entirely, owning the
  // raw motor bus directly instead. nullptr for every other mode.
  MotorProtocol *motor;
  PairedMesh    *mesh;
  HubClient     *hub;
  uint8_t        joint_count;      // 0 for wired/wireless
  uint32_t       motor_baud_rate;  // from the device profile, needed regardless of mode
  DeviceType     device_type;
};

// Call once from setup(), in Run Mode only, after the device profile has been loaded (cheap,
// no hardware side effects) but before constructing anything mode-specific -- this function
// owns that part.
void nodeModeSetup(const NodeModeContext &ctx);

// Call every loop() tick.
void nodeModeLoop();

// Feeds the shared LED's fast-vs-slow blink decision (main.cpp), the same role
// g_mesh.isPaired() played before this mode dispatch existed: true once this mode is
// "actively working" by its own definition (paired, for paired; registered, for wireless;
// recently relayed a byte, for wired).
bool nodeModeActive();
// Wireless mode: multi-servo reads re-read on the bus because the reply came back short.
uint32_t nodeModeShortReplies();
