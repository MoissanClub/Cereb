#include "node_registry.h"

#include <string.h>

uint8_t NodeRegistry::registerNode(const uint8_t *mac, uint8_t device_type, uint8_t joint_count,
                                   uint8_t role) {
  uint8_t result = kNodeNotFound;
  portENTER_CRITICAL(&mux_);
  for (uint8_t i = 0; i < kMaxRegisteredNodes; i++) {
    if (nodes_[i].in_use && memcmp(nodes_[i].mac, mac, 6) == 0) {
      nodes_[i].device_type = device_type;
      nodes_[i].joint_count = joint_count;
      nodes_[i].role = role;
      nodes_[i].last_seen_ms = millis();
      result = i;
      break;
    }
  }
  if (result == kNodeNotFound) {
    for (uint8_t i = 0; i < kMaxRegisteredNodes; i++) {
      if (!nodes_[i].in_use) {
        nodes_[i].in_use = true;
        memcpy(nodes_[i].mac, mac, 6);
        nodes_[i].device_type = device_type;
        nodes_[i].joint_count = joint_count;
        nodes_[i].role = role;
        nodes_[i].last_seen_ms = millis();
        result = i;
        break;
      }
    }
  }
  portEXIT_CRITICAL(&mux_);
  return result;
}

void NodeRegistry::touch(const uint8_t *mac) {
  portENTER_CRITICAL(&mux_);
  for (uint8_t i = 0; i < kMaxRegisteredNodes; i++) {
    if (nodes_[i].in_use && memcmp(nodes_[i].mac, mac, 6) == 0) {
      nodes_[i].last_seen_ms = millis();
      break;
    }
  }
  portEXIT_CRITICAL(&mux_);
}

void NodeRegistry::pruneStale(uint32_t timeout_ms) {
  // now must be read AFTER acquiring the lock, not before -- touch() (called from the ESP-NOW
  // receive callback's task context) writes last_seen_ms under this same mux_, so reading now
  // first left a window where touch() could land in between, making last_seen_ms newer than
  // the already-captured now and wrapping the subtraction below to ~UINT32_MAX, pruning a node
  // instantly regardless of real traffic. Same bug class PairedMesh::checkPeerTimeout()'s own
  // comment already documents and fixes by reading the stored value first -- confirmed on
  // hardware here too (every real prune logged gap=4294967295ms, the wraparound signature, not
  // a plausible few-second contention gap). Capturing now here, after the lock, instead of
  // before it, removes the window entirely: nothing can write last_seen_ms while this holds
  // mux_ (ESP32-C3 is single-core, so a critical section excludes the callback outright).
  portENTER_CRITICAL(&mux_);
  uint32_t now = millis();
  for (uint8_t i = 0; i < kMaxRegisteredNodes; i++) {
    if (nodes_[i].in_use && now - nodes_[i].last_seen_ms >= timeout_ms) {
      nodes_[i] = RegisteredNode();
    }
  }
  portEXIT_CRITICAL(&mux_);
}

uint8_t NodeRegistry::indexForMac(const uint8_t *mac) const {
  uint8_t result = kNodeNotFound;
  portENTER_CRITICAL(&mux_);
  for (uint8_t i = 0; i < kMaxRegisteredNodes; i++) {
    if (nodes_[i].in_use && memcmp(nodes_[i].mac, mac, 6) == 0) {
      result = i;
      break;
    }
  }
  portEXIT_CRITICAL(&mux_);
  return result;
}

bool NodeRegistry::macForIndex(uint8_t index, uint8_t *out_mac) const {
  bool found = false;
  portENTER_CRITICAL(&mux_);
  if (index < kMaxRegisteredNodes && nodes_[index].in_use) {
    memcpy(out_mac, nodes_[index].mac, 6);
    found = true;
  }
  portEXIT_CRITICAL(&mux_);
  return found;
}

bool NodeRegistry::getEntry(uint8_t index, RegisteredNode *out) const {
  bool found = false;
  portENTER_CRITICAL(&mux_);
  if (index < kMaxRegisteredNodes && nodes_[index].in_use) {
    *out = nodes_[index];
    found = true;
  }
  portEXIT_CRITICAL(&mux_);
  return found;
}

uint8_t NodeRegistry::count() const {
  uint8_t n = 0;
  portENTER_CRITICAL(&mux_);
  for (uint8_t i = 0; i < kMaxRegisteredNodes; i++) {
    if (nodes_[i].in_use) n++;
  }
  portEXIT_CRITICAL(&mux_);
  return n;
}
