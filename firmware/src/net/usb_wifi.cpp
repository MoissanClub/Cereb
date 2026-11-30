#include "usb_wifi.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>
#include <stdarg.h>
#if CEREB_NATIVE_USB
#include "driver/usb_serial_jtag.h"
#endif

#include "lwip/ip4_addr.h"
#include "lwip/lwip_napt.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"

#include "../mesh/radio_channel.h"
#include "../transport/serial_framing.h"

namespace usb_wifi {

namespace {

// Dongle: why the last join attempt failed (wifi_err_reason_t), from the WiFi event task; 0 when
// none yet. In the status line and JSON, so a join that never completes says why.
volatile uint8_t g_sta_reason = 0;

// The USB link's point-to-point addresses (the PC's helper uses the same) and the hotspot's
// network. 1400 leaves room under the PC's own 1500 for nothing to need fragmenting: the Hub's
// lwIP doesn't reassemble IPv4 fragments.
constexpr uint8_t kUsbIp[4] = {10, 77, 0, 1};
constexpr uint8_t kPcIp[4] = {10, 77, 0, 2};
constexpr uint8_t kApIp[4] = {192, 168, 77, 1};
constexpr uint16_t kMtu = 1400;
constexpr size_t kTxRingBytes = 32 * 1024;  // packets for the PC, waiting for USB

HubMode g_mode = HUB_MODE_DONGLE;
char g_ssid[33] = "";
uint8_t g_ap_channel = 0;

struct netif g_netif;
RingbufHandle_t g_tx_ring = nullptr;
// PC -> Hub frames (serial_framing.h's format), parsed a buffer at a time: FrameDecoder's
// byte-at-a-time update(), which also reads the clock per byte, couldn't keep up with ~1 MB/s
// on this single core (measured: 45% of the PC's packets lost before decoding).
struct BulkDecoder {
  enum State : uint8_t { kMagic0, kMagic1, kHeader, kPayload, kChecksum } state = kMagic0;
  uint8_t header[4];  // msg_type, node_index, len lo, len hi
  uint8_t checksum[2];
  size_t filled = 0;
  uint16_t len = 0, sum = 0;
  uint8_t payload[kUsbWifiMaxPacket];
  uint32_t last_ms = 0;
  uint32_t bad = 0;  // frames with a bad length or checksum

  // Calls on_frame(msg_type, payload, len) for each complete, valid frame in data[0..n).
  template <typename F>
  void feed(const uint8_t *data, size_t n, F on_frame) {
    uint32_t now = millis();
    if (state != kMagic0 && now - last_ms > 200) state = kMagic0;  // a frame that stalled
    last_ms = now;
    size_t i = 0;
    while (i < n) {
      switch (state) {
        case kMagic0: {
          const void *m = memchr(data + i, kFrameMagic0, n - i);
          if (!m) return;
          i = static_cast<const uint8_t *>(m) - data + 1;
          state = kMagic1;
          break;
        }
        case kMagic1:
          state = data[i] == kFrameMagic1 ? kHeader : (data[i] == kFrameMagic0 ? kMagic1 : kMagic0);
          filled = 0;
          i++;
          break;
        case kHeader:
          header[filled++] = data[i++];
          if (filled == 4) {
            len = static_cast<uint16_t>(header[2] | (header[3] << 8));
            if (len > sizeof(payload)) {
              bad++;
              state = kMagic0;
              break;
            }
            sum = static_cast<uint16_t>(header[0] + header[1] + header[2] + header[3]);
            filled = 0;
            state = len ? kPayload : kChecksum;
          }
          break;
        case kPayload: {
          size_t take = min(static_cast<size_t>(len) - filled, n - i);
          memcpy(payload + filled, data + i, take);
          for (size_t k = 0; k < take; k++) sum = static_cast<uint16_t>(sum + data[i + k]);
          filled += take;
          i += take;
          if (filled == len) {
            filled = 0;
            state = kChecksum;
          }
          break;
        }
        case kChecksum:
          checksum[filled++] = data[i++];
          if (filled == 2) {
            state = kMagic0;
            if (static_cast<uint16_t>(checksum[0] | (checksum[1] << 8)) == sum) on_frame(header[0], payload, len);
            else bad++;
          }
          break;
      }
    }
  }
};
BulkDecoder g_decoder;

uint8_t g_tx_frame[kUsbWifiMaxPacket + kFrameHeaderLen + kFrameChecksumLen];
size_t g_tx_frame_len = 0;  // a frame the USB driver had no room for yet; sent first

uint32_t g_to_pc = 0, g_to_pc_dropped = 0, g_from_pc = 0, g_from_pc_dropped = 0;
uint32_t g_last_pc_ms = 0;
bool g_pc_seen = false;

// lwIP (tcpip thread) -> loop(): a packet routed to the PC. Copied into the ring buffer, never
// written to Serial from here: loop() is the only writer (serial_framing.h).
err_t usbOutput(struct netif *, struct pbuf *p, const ip4_addr_t *) {
  void *slot = nullptr;
  if (p->tot_len > kUsbWifiMaxPacket ||
      xRingbufferSendAcquire(g_tx_ring, &slot, p->tot_len, 0) != pdTRUE) {
    g_to_pc_dropped++;
    return ERR_OK;
  }
  pbuf_copy_partial(p, slot, p->tot_len, 0);
  xRingbufferSendComplete(g_tx_ring, slot);
  return ERR_OK;
}

#if LWIP_IPV6
err_t usbOutputIp6(struct netif *, struct pbuf *, const ip6_addr_t *) { return ERR_OK; }  // IPv4 only
#endif

err_t usbNetifInit(struct netif *n) {
  n->name[0] = 'u';
  n->name[1] = 's';
  n->output = usbOutput;
#if LWIP_IPV6
  n->output_ip6 = usbOutputIp6;
#endif
  n->mtu = kMtu;
  n->flags = NETIF_FLAG_LINK_UP;  // point-to-point: no ARP, no broadcast
  return ERR_OK;
}

void addUsbNetif(bool napt, bool default_route) {
  ip4_addr_t ip, mask, gw;
  IP4_ADDR(&ip, kUsbIp[0], kUsbIp[1], kUsbIp[2], kUsbIp[3]);
  IP4_ADDR(&mask, 255, 255, 255, 0);
  IP4_ADDR(&gw, kPcIp[0], kPcIp[1], kPcIp[2], kPcIp[3]);
  LOCK_TCPIP_CORE();
  netif_add(&g_netif, &ip, &mask, &gw, nullptr, usbNetifInit, tcpip_input);
  netif_set_up(&g_netif);
  // Dongle: what comes in from the PC leaves on WiFi with the Hub's own address.
  if (napt) ip_napt_enable_netif(&g_netif, 1);
  if (default_route) netif_set_default(&g_netif);
  UNLOCK_TCPIP_CORE();
}

}  // namespace

// The USB link. On the C3/C5's own USB-Serial-JTAG, Arduino's Serial (HWCDC) moves received
// bytes through a FreeRTOS queue one byte at a time, and drops the rest of a 64-byte USB packet
// once that queue is full: at a few Mbit/s from the PC that lost most packets (measured: 4
// parallel 1,400-byte ping streams, 94% lost). In these modes main.cpp never starts Serial, and
// the port goes to ESP-IDF's usb_serial_jtag driver, which buffers in bulk. (Ending Serial later
// doesn't work: its deinit drives D-/D+ low and the board drops off USB.)
#if CEREB_NATIVE_USB
constexpr size_t kUsbRxBytes = 32 * 1024;
constexpr size_t kUsbTxBytes = 16 * 1024;
static bool g_link_up = false;

void linkBegin() {
  if (g_link_up) return;
  usb_serial_jtag_driver_config_t config = {.tx_buffer_size = kUsbTxBytes, .rx_buffer_size = kUsbRxBytes};
  g_link_up = usb_serial_jtag_driver_install(&config) == ESP_OK;
}
int linkRead(uint8_t *buf, size_t cap) { return g_link_up ? usb_serial_jtag_read_bytes(buf, cap, 0) : 0; }
// All or nothing: the driver's ring buffer takes the whole frame or none of it.
bool linkWrite(const uint8_t *buf, size_t len) {
  return g_link_up && usb_serial_jtag_write_bytes(buf, len, 0) == static_cast<int>(len);
}
#else
void linkBegin() {}
int linkRead(uint8_t *buf, size_t cap) {
  int n = Serial.available();
  return n > 0 ? Serial.read(buf, min(cap, static_cast<size_t>(n))) : 0;
}
bool linkWrite(const uint8_t *buf, size_t len) {
  if (Serial.availableForWrite() < static_cast<int>(len)) return false;
  Serial.write(buf, len);
  return true;
}
#endif

void linkPrintf(const char *fmt, ...) {
  char line[256];
  va_list args;
  va_start(args, fmt);
  int n = vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  if (n > 0) linkWrite(reinterpret_cast<const uint8_t *>(line), min(static_cast<size_t>(n), sizeof(line) - 1));
}

namespace {

// One frame to the PC; false if the USB driver has no room for it now.
bool sendFrame(uint8_t msg_type, const uint8_t *payload, size_t len) {
  size_t n = encodeFrame(g_tx_frame, sizeof(g_tx_frame), msg_type, kNodeIndexNone, payload, len);
  if (n == 0) return true;  // can't happen: payloads are at most kUsbWifiMaxPacket
  if (linkWrite(g_tx_frame, n)) return true;
  g_tx_frame_len = n;
  return false;
}

// PC -> lwIP: one IPv4 packet from the helper.
void handlePacket(const uint8_t *data, uint16_t len) {
  g_last_pc_ms = millis();
  g_pc_seen = true;
  if (len < 20 || (data[0] >> 4) != 4) {  // IPv4 only
    g_from_pc_dropped++;
    return;
  }
  // PBUF_LINK, not PBUF_RAW: a packet forwarded onto WiFi gets its Ethernet header added in
  // front, and without that headroom lwIP drops it (packets for the Hub itself still worked).
  struct pbuf *p = pbuf_alloc(PBUF_LINK, len, PBUF_RAM);
  if (p == nullptr) {
    g_from_pc_dropped++;
    return;
  }
  memcpy(p->payload, data, len);
  if (g_netif.input(p, &g_netif) != ERR_OK) {
    pbuf_free(p);
    g_from_pc_dropped++;
    return;
  }
  g_from_pc++;
}

String ipString(const IPAddress &ip) { return ip.toString(); }

// Once a second, for the PC's helper: what it needs for its routes, and the counters.
void sendStatus() {
  char json[400];
  if (g_mode == HUB_MODE_DONGLE) {
    bool up = WiFi.status() == WL_CONNECTED;
    snprintf(json, sizeof(json),
             "{\"mode\":\"dongle\",\"ssid\":\"%s\",\"wifi\":\"%s\",\"ip\":\"%s\",\"mask\":\"%s\","
             "\"gw\":\"%s\",\"rssi\":%d,\"channel\":%d,\"mtu\":%u,\"to_pc\":%lu,"
             "\"to_pc_dropped\":%lu,\"from_pc\":%lu,\"from_pc_dropped\":%lu,\"reason\":%u}",
             g_ssid, up ? "connected" : "connecting", up ? ipString(WiFi.localIP()).c_str() : "",
             up ? ipString(WiFi.subnetMask()).c_str() : "",
             up ? ipString(WiFi.gatewayIP()).c_str() : "", up ? WiFi.RSSI() : 0,
             up ? WiFi.channel() : 0, kMtu, static_cast<unsigned long>(g_to_pc),
             static_cast<unsigned long>(g_to_pc_dropped), static_cast<unsigned long>(g_from_pc),
             static_cast<unsigned long>(g_from_pc_dropped), up ? 0u : static_cast<unsigned>(g_sta_reason));
  } else {
    snprintf(json, sizeof(json),
             "{\"mode\":\"hotspot\",\"ssid\":\"%s\",\"wifi\":\"up\",\"ip\":\"%u.%u.%u.%u\","
             "\"mask\":\"255.255.255.0\",\"channel\":%u,\"clients\":%u,\"mtu\":%u,\"to_pc\":%lu,"
             "\"to_pc_dropped\":%lu,\"from_pc\":%lu,\"from_pc_dropped\":%lu}",
             g_ssid, kApIp[0], kApIp[1], kApIp[2], kApIp[3], g_ap_channel,
             WiFi.softAPgetStationNum(), kMtu, static_cast<unsigned long>(g_to_pc),
             static_cast<unsigned long>(g_to_pc_dropped), static_cast<unsigned long>(g_from_pc),
             static_cast<unsigned long>(g_from_pc_dropped));
  }
  if (g_tx_frame_len == 0) sendFrame(kFrameMsgUsbWifiStatus, reinterpret_cast<const uint8_t *>(json), strlen(json));
}

}  // namespace

bool handles(HubMode mode) { return mode == HUB_MODE_DONGLE || mode == HUB_MODE_HOTSPOT; }

void setup(const CerebSettings &settings) {
  g_mode = settings.hub_mode;
  g_tx_ring = xRingbufferCreate(kTxRingBytes, RINGBUF_TYPE_NOSPLIT);
  linkBegin();
  bool dongle = g_mode == HUB_MODE_DONGLE;
  strlcpy(g_ssid, dongle ? settings.dongle_ssid : settings.hotspot_ssid, sizeof(g_ssid));
  const char *saved_pass = dongle ? settings.dongle_pass : settings.hotspot_pass;
  const char *pass = saved_pass[0] ? saved_pass : nullptr;

  if (g_mode == HUB_MODE_DONGLE) {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
#if CEREB_HAS_5G
    esp_wifi_set_band_mode(settings.dongle_band == DONGLE_BAND_5G   ? WIFI_BAND_MODE_5G_ONLY
                           : settings.dongle_band == DONGLE_BAND_2G ? WIFI_BAND_MODE_2G_ONLY
                                                                    : WIFI_BAND_MODE_AUTO);
#endif
    WiFi.setAutoReconnect(true);
    // With a password, Arduino joins only WPA2 or better and skips anything older as reason 211
    // (NO_AP_FOUND_IN_AUTHMODE_THRESHOLD). Robot hotspots can still be WPA (TKIP) or WEP
    // (LeKiwi-RoboNet, 2026-11-06), so accept those too; an open network needs an empty password.
    if (pass) WiFi.setMinSecurity(WIFI_AUTH_WEP);
    WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) { g_sta_reason = info.wifi_sta_disconnected.reason; },
                 ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    WiFi.begin(g_ssid, pass);
    addUsbNetif(/*napt=*/true, /*default_route=*/false);
    linkPrintf("[usb_wifi] dongle: joining '%s'; PC link %u.%u.%u.%u <-> %u.%u.%u.%u\n", g_ssid,
                  kUsbIp[0], kUsbIp[1], kUsbIp[2], kUsbIp[3], kPcIp[0], kPcIp[1], kPcIp[2], kPcIp[3]);
    return;
  }

  // Hotspot: an empty name falls back to Cereb-net-XXXX (the MAC's last four hex digits).
  if (!g_ssid[0]) {
    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(g_ssid, sizeof(g_ssid), "Cereb-net-%02X%02X", mac[4], mac[5]);
  }
  bool five = settings.wifi_band == RADIO_BAND_5G && CEREB_HAS_5G;
  g_ap_channel = radioChannelValid(settings.wifi_band, settings.channel) ? settings.channel
                                                                         : (five ? 36 : 6);
  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
#if CEREB_HAS_5G
  esp_wifi_set_band_mode(five ? WIFI_BAND_MODE_5G_ONLY : WIFI_BAND_MODE_2G_ONLY);
#endif
  IPAddress ap(kApIp[0], kApIp[1], kApIp[2], kApIp[3]);
  // Clients get 192.168.77.2 onwards, the Hub as their router, and a public DNS server: names
  // resolve once the PC shares its internet (usb_wifi.py --share-internet).
  WiFi.softAPConfig(ap, ap, IPAddress(255, 255, 255, 0), IPAddress(192, 168, 77, 2),
                    IPAddress(1, 1, 1, 1));
  bool ok = WiFi.softAP(g_ssid, pass, g_ap_channel, 0, 8);
  // Everything not on the hotspot or the USB link goes to the PC.
  addUsbNetif(/*napt=*/false, /*default_route=*/true);
  linkPrintf("[usb_wifi] hotspot '%s' %s on channel %u (%s), %u.%u.%u.%u/24; PC link %u.%u.%u.%u <-> %u.%u.%u.%u\n",
                g_ssid, ok ? "up" : "FAILED", g_ap_channel, five ? "5 GHz" : "2.4 GHz", kApIp[0],
                kApIp[1], kApIp[2], kApIp[3], kUsbIp[0], kUsbIp[1], kUsbIp[2], kUsbIp[3], kPcIp[0],
                kPcIp[1], kPcIp[2], kPcIp[3]);
}

void loop() {
  // PC -> Hub: frames from the helper.
  static uint8_t buf[1024];
  for (int rounds = 0; rounds < 64; rounds++) {  // up to 64 KB a pass: everything waiting
    int n = linkRead(buf, sizeof(buf));
    if (n <= 0) break;
    g_decoder.feed(buf, n, [](uint8_t type, const uint8_t *payload, uint16_t len) {
      if (type == kFrameMsgUsbWifiPacket) handlePacket(payload, len);
    });
  }

  // Hub -> PC: whole frames only, so a full USB buffer never cuts one in half; a frame that
  // didn't fit waits in g_tx_frame and goes first next time.
  if (g_tx_frame_len > 0) {
    if (linkWrite(g_tx_frame, g_tx_frame_len)) {
      g_tx_frame_len = 0;
      g_to_pc++;
    }
  }
  for (int sent = 0; sent < 32 && g_tx_frame_len == 0; sent++) {
    size_t len = 0;
    void *item = xRingbufferReceive(g_tx_ring, &len, 0);
    if (item == nullptr) break;
    bool ok = sendFrame(kFrameMsgUsbWifiPacket, static_cast<const uint8_t *>(item), len);
    vRingbufferReturnItem(g_tx_ring, item);
    if (ok) g_to_pc++;
  }

  // The hotspot's routes: the WiFi driver can make the access point the default interface
  // again; the PC must stay the way out.
  if (g_mode == HUB_MODE_HOTSPOT && netif_default != &g_netif) {
    LOCK_TCPIP_CORE();
    netif_set_default(&g_netif);
    UNLOCK_TCPIP_CORE();
  }

  static uint32_t last_status_ms = 0;
  if (millis() - last_status_ms >= 1000) {
    last_status_ms = millis();
    sendStatus();
  }
}

bool active() { return g_pc_seen && millis() - g_last_pc_ms < 1000; }

void printStatus() {
  if (g_mode == HUB_MODE_DONGLE) {
    bool up = WiFi.status() == WL_CONNECTED;
    char why[80] = "";
    if (!up && g_sta_reason)
      snprintf(why, sizeof(why), "(last attempt: reason %u, %s)", g_sta_reason,
               WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(g_sta_reason)));
    linkPrintf("[status] hub, dongle, '%s' %s %s, PC packets in %lu (dropped %lu, bad frames %lu), out %lu (dropped %lu)\n",
                  g_ssid, up ? "connected" : "connecting", up ? WiFi.localIP().toString().c_str() : why,
                  static_cast<unsigned long>(g_from_pc), static_cast<unsigned long>(g_from_pc_dropped),
                  static_cast<unsigned long>(g_decoder.bad), static_cast<unsigned long>(g_to_pc),
                  static_cast<unsigned long>(g_to_pc_dropped));
  } else {
    linkPrintf("[status] hub, hotspot '%s', channel %u, %u clients, PC packets in %lu (dropped %lu, bad frames %lu), out %lu (dropped %lu)\n",
                  g_ssid, g_ap_channel, WiFi.softAPgetStationNum(),
                  static_cast<unsigned long>(g_from_pc), static_cast<unsigned long>(g_from_pc_dropped),
                  static_cast<unsigned long>(g_decoder.bad), static_cast<unsigned long>(g_to_pc),
                  static_cast<unsigned long>(g_to_pc_dropped));
  }
}

}  // namespace usb_wifi
