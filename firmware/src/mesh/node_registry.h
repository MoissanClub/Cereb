// Project Cereb -- Hub's MAC<->node_index table (docs/architecture.md §3.4). Registration
// (writes) happens from the ESP-NOW receive callback's task context; outbound command routing
// (reads, to resolve a PC-supplied node_index back to a MAC) happens from loop(). Both touch
// the same table from different FreeRTOS task contexts, so every access goes through a short
// critical section (portMUX_TYPE) -- cheap, and removes any doubt about torn reads/writes
// without pulling in a full mutex for what's a handful of byte compares.
#pragma once

#include <Arduino.h>

constexpr uint8_t kMaxRegisteredNodes = 8;  // generous headroom over bimanual's 4 (section 3.4)
constexpr uint8_t kNodeNotFound = 0xFF;

struct RegisteredNode {
  bool    in_use = false;
  uint8_t mac[6] = {0};
  uint8_t device_type = 0;
  uint8_t joint_count = 0;
  uint8_t role = 0;  // Role reported at registration (pinned Leader/Follower, 0 = Auto)
  uint32_t last_seen_ms = 0;
};

class NodeRegistry {
 public:
  // Returns the node's index (assigning a new one if this MAC hasn't registered yet, or
  // reusing its existing slot if it has -- e.g. after a node reboot and re-registration).
  // Returns kNodeNotFound if the table is full.
  uint8_t registerNode(const uint8_t *mac, uint8_t device_type, uint8_t joint_count,
                       uint8_t role);

  // Updates last_seen_ms for liveness tracking -- call whenever any packet arrives from a
  // known node, not just registration (mirrors paired_mesh.cpp's checkPeerTimeout() pattern).
  void touch(const uint8_t *mac);

  // Clears any node whose last_seen_ms is older than timeout_ms -- without this, count() (and
  // therefore the LED connection indicator and the ANNOUNCE throttling, both of which read it)
  // would stay elevated forever after a node disconnects, since in_use otherwise never gets
  // cleared once set. Call periodically from loop().
  void pruneStale(uint32_t timeout_ms);

  uint8_t indexForMac(const uint8_t *mac) const;
  bool macForIndex(uint8_t index, uint8_t *out_mac) const;

  // Number of currently-registered nodes -- used to throttle ANNOUNCE broadcasts once there's
  // nothing left to discover (section 4.2.3's contention fix).
  uint8_t count() const;

  // Copies the full entry at a given slot index (mac, device_type, joint_count, role) -- for a PC
  // querying the Hub's current registry on demand (section 3.4), rather than only ever
  // learning about a node at the moment it happens to register. Returns false (*out untouched)
  // if that slot isn't in use.
  bool getEntry(uint8_t index, RegisteredNode *out) const;

 private:
  RegisteredNode nodes_[kMaxRegisteredNodes];
  mutable portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};
