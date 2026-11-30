#pragma once

// The Hub as the PC's WiFi (docs/guides/usb-wifi.md). In HUB_MODE_DONGLE and HUB_MODE_HOTSPOT
// the Hub's USB serial port carries the PC's IPv4 packets (serial_framing.h's
// kFrameMsgUsbWifiPacket); host/cereb/tools/usb_wifi.py turns them into a network interface
// (tun on Linux, utun on macOS). The Hub's end is an lwIP interface, 10.77.0.1, with the PC at
// 10.77.0.2:
// - dongle: joins settings.dongle_ssid as a client (2.4 or 5 GHz) and NATs the PC's packets onto
//   it, so that network sees only the Hub;
// - hotspot: runs the access point settings.hotspot_ssid at 192.168.77.1/24 (DHCP for its clients)
//   and routes between it and the PC, which can share its own internet.
// No ESP-NOW runs in these modes.

#include "../system/settings_store.h"

namespace usb_wifi {

bool handles(HubMode mode);  // DONGLE or HOTSPOT

// The USB link (main.cpp calls linkBegin() at boot, instead of Serial.begin(), when the saved
// mode is one of these): raw reads and writes, and printf for status text between frames.
void linkBegin();
int linkRead(uint8_t *buf, size_t cap);
bool linkWrite(const uint8_t *buf, size_t len);
void linkPrintf(const char *fmt, ...);
void setup(const CerebSettings &settings);
void loop();
bool active();  // the PC's helper sent a packet in the last second
void printStatus();

}  // namespace usb_wifi
