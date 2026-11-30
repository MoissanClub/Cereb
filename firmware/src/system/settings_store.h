// Project Cereb -- persisted unit identity: device role, operating mode, arm type, and pinned
// Leader/Follower role (docs/architecture.md §6, "V2 Architecture"). Backed by NVS via the
// Arduino Preferences wrapper so all of it survives a reboot; set from the web dashboard
// (web_gateway.cpp's /api/settings), not compiled in.
#pragma once

#include "config.h"
#include "../mesh/radio_channel.h"

// V2 architecture (docs/architecture.md §6.5): one firmware image for both physical roles,
// selected here instead of by which of two separate PlatformIO projects got flashed.
enum DeviceRole : uint8_t {
  DEVICE_ROLE_NODE = 0,  // connected to a robot's motor bus
  DEVICE_ROLE_HUB  = 1,  // connected to the PC over USB
};

// Node-only, meaningful when device_role == DEVICE_ROLE_NODE.
enum NodeWorkingMode : uint8_t {
  // Transparent USB<->motor-bus passthrough (docs/architecture.md §3.1) -- a drop-in
  // replacement for a wired USB motor-controller dongle. No ESP-NOW at all.
  NODE_MODE_WIRED = 0,
  // The wireless equivalent of wired mode: the same opaque byte relay, but tunneled through a
  // Hub (MSG_HUB_RAW_RELAY) instead of a literal USB cable. No Leader/Follower pairing.
  NODE_MODE_WIRELESS = 1,
  // Direct Leader/Follower pairing (docs/architecture.md §5), lowest-latency node-to-node
  // link, independent of any Hub -- today's original Run Mode behavior. A Hub may optionally
  // be present in monitor mode to observe this traffic without participating in it.
  NODE_MODE_PAIRED = 2,
  // 3 was controller mode (a built-in LEAP Hand crawl), removed 2026-11-08: a board that saved
  // it loads as PAIRED (settings_store.cpp).
};

// Node-only: which of the board's motor buses the firmware uses (docs/roadmap.md, CAN bus
// support). One at a time; the others' transceivers stay idle on their pull resistors. A board
// offers only the buses it has (CEREB_HAS_CAN / CEREB_HAS_RS485 in its board header).
enum MotorBus : uint8_t {
  MOTOR_BUS_TTL   = 0,  // half-duplex TTL servo bus (Feetech, Dynamixel TTL) -- every board
  MOTOR_BUS_RS485 = 1,  // RS-485 through the SP3485: same protocols and modes as TTL (uart_bus.h)
  MOTOR_BUS_CAN   = 2,  // classic CAN through the chip's TWAI controller (motor/can_bus.h)
};

// Hub-only, meaningful when device_role == DEVICE_ROLE_HUB.
enum HubMode : uint8_t {
  // Today's original Hub behavior: registers nodes, relays torque-limit commands and raw
  // relay traffic, reports status telemetry to the PC.
  HUB_MODE_BRIDGE = 0,
  // Passive: never transmits anything over ESP-NOW. Uses WiFi promiscuous mode to observe
  // node-to-node traffic (which is unicast, so invisible to a normal ESP-NOW receive callback
  // on a third device) and reports what it decodes to the PC, for monitoring a paired-mode
  // pair without participating in or adding load to their link.
  HUB_MODE_MONITOR = 1,
  // The Hub as the PC's WiFi (net/usb_wifi.h, docs/guides/usb-wifi.md): IP packets over its USB
  // serial port, a network interface on the PC from host/cereb/tools/usb_wifi.py. No ESP-NOW.
  HUB_MODE_DONGLE = 2,   // joins dongle_ssid as a client; NAT between the PC and that network
  HUB_MODE_HOTSPOT = 3,  // runs its own access point hotspot_ssid; routes between it and the PC
};

enum DongleBand : uint8_t {
  DONGLE_BAND_AUTO = 0,
  DONGLE_BAND_2G = 1,
  DONGLE_BAND_5G = 2,
};

struct CerebSettings {
  DeviceRole device_role = DEVICE_ROLE_NODE;

  // Node-only fields below (ignored when device_role == DEVICE_ROLE_HUB).
  //
  // ROLE_UNCONFIGURED here means "Auto" -- negotiate via the pairing handshake's MAC
  // comparison (or defer to a peer's pinned role, see paired_mesh.cpp), same as today's
  // Phase 1 default. ROLE_LEADER/ROLE_FOLLOWER pin the role outright, skipping negotiation.
  // Meaningless outside node_mode == NODE_MODE_PAIRED.
  Role            role_pinned = ROLE_UNCONFIGURED;
  DeviceType      device_type = DEVICE_MOCK;
  NodeWorkingMode node_mode   = NODE_MODE_PAIRED;  // today's original default behavior

  // Motor-bus baud rate, used by Paired/Wired/Wireless alike (overrides whatever
  // applyDeviceTypeDefaults()/a persisted device-profile JSON would otherwise pick -- see
  // main.cpp's setup()). A dashboard dropdown, not inferred from device_type: different units
  // of the same device_type can legitimately run at different baud rates (e.g. a recalibrated
  // LeapHand), so this has to stay independently settable rather than hardcoded per type. The
  // dashboard suggests 1,000,000 for SO-101 and 4,000,000 for LeapHand (matching each device's
  // own documented default) only as a starting point when device_type changes.
  uint32_t baud_rate = 1000000;

  // Motor bus (MotorBus above) and, for CAN, its bit rate (can_bus.h's supported list; the
  // usual one for CAN arms is 1 Mbit/s). baud_rate above applies to the TTL bus only.
  MotorBus motor_bus = MOTOR_BUS_TTL;
  uint32_t can_bitrate = 1000000;

  // Hub-only field below (ignored when device_role == DEVICE_ROLE_NODE).
  HubMode hub_mode = HUB_MODE_BRIDGE;  // today's original (only) Hub behavior

  // Group number, Node and Hub alike: boards only pair with, register with or monitor boards of
  // the same group (PacketHeader.group), so several sets can work side by side. 0 by default.
  uint8_t group = 0;

  // Radio channel (mesh/radio_channel.h) for a board that owns its network -- a Hub, or a
  // paired-mode node pinned as Leader: 1-11 on 2.4 GHz, 36/40/44/48 on 5 GHz, or 0 = Auto (the
  // quietest channel by a scan at boot). Every other board finds the channel itself and
  // ignores this.
  uint8_t channel = 0;

  // WiFi band for ESP-NOW, every board (mesh/radio_channel.h): 2.4 GHz by default; 5 GHz only on
  // a dual-band chip (the ESP32-C5), and only works when every board of the network is on it.
  RadioBand wifi_band = RADIO_BAND_2G;

  // HUB_MODE_DONGLE: the network to join, and on which band (a dual-band board; Auto lets the
  // WiFi driver pick). HUB_MODE_HOTSPOT: the access point to run, on wifi_band/channel. Kept
  // apart, so switching between the two modes loses neither. An empty password: open network.
  char dongle_ssid[33] = "";
  char dongle_pass[65] = "";
  DongleBand dongle_band = DONGLE_BAND_AUTO;
  char hotspot_ssid[33] = "";
  char hotspot_pass[65] = "";

  // False until a user has actually saved settings once via POST /api/settings. Distinct from
  // "role_pinned == AUTO" -- that's a valid, deliberate choice *after* configuring, whereas
  // `configured == false` means this unit has never been configured at all and should boot
  // into Configuration AP Mode (today's always-on dashboard) rather than Run Mode (section
  // 3.4: no SoftAP/WebServer, ESP-NOW only). Needed because Preferences' own
  // getUChar(key, default) can't distinguish "key never written" from "written as the default
  // value" -- this flag is the thing that actually gets checked for that distinction.
  bool configured = false;
};

void loadSettings(CerebSettings &out);
void saveSettings(const CerebSettings &in);
