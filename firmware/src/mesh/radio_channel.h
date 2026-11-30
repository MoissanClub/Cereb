// Project Cereb -- which band and channel ESP-NOW runs on (docs/guides/configuring.md, "Radio
// channel" and "WiFi band"). The board that owns a network picks the channel: a Hub, or a
// paired-mode node pinned as Leader -- a fixed channel from the settings, or with "Auto" the
// quietest one by a WiFi scan at boot. Every other board finds it by hopping through the
// band's channels until it hears its Hub or leader (ChannelHopper), so a node can't end up on
// a different channel from its network. The band itself is a setting on every board: boards
// only hear each other on the same band.
#pragma once

#include <Arduino.h>
#include <esp_wifi_types.h>
#include <soc/soc_caps.h>

#include <cstdint>

// Dual-band chips (the ESP32-C5) can run ESP-NOW on 5 GHz; every other chip is 2.4 GHz only.
#if defined(SOC_WIFI_SUPPORT_5G) && SOC_WIFI_SUPPORT_5G
#define CEREB_HAS_5G 1
#else
#define CEREB_HAS_5G 0
#endif

// Settings value (settings "wifi_band"). Not ESP-IDF's WIFI_BAND_2G/5G, which IDF 5 defines
// with other values.
enum RadioBand : uint8_t {
  RADIO_BAND_2G = 0,  // 2.4 GHz, channels 1-11: every board, and the default
  RADIO_BAND_5G = 1,  // 5 GHz, channels 36/40/44/48: dual-band boards only
};

constexpr uint8_t kMaxRadioChannel = 11;  // 2.4 GHz: valid under every regulatory domain

const char *radioBandName(RadioBand band);  // "2.4 GHz" / "5 GHz"

// Whether `channel` is one this firmware uses on `band`: 1-11 on 2.4 GHz; on 5 GHz the four
// UNII-1 channels 36-48, the ones allowed nearly everywhere without radar detection (DFS).
bool radioChannelValid(RadioBand band, uint8_t channel);

// Quietest 2.4 GHz channel for a finished WiFi scan with `n` results (WiFi.scanComplete();
// negative or zero falls back to 6), weighting each channel by the access points on it and its
// neighbours. `avoid_channel_1` keeps away from channel 1 (the Configuration Mode SoftAP, see
// web_gateway).
uint8_t quietestChannel(int16_t n, bool avoid_channel_1);

// Blocking scan (~4-9 s) of the current band, then its quietest channel; Run Mode, before
// ESP-NOW starts.
uint8_t scanForQuietestChannel();

// Run Mode, once, after WiFi.mode(WIFI_STA): selects `band` (a 2.4 GHz-only chip ignores 5 GHz
// and stays on 2.4) and starts on its first channel.
void radioBegin(RadioBand band);
RadioBand radioBand();

// A channel not valid on the current band falls back to the band's first channel.
void radioSetChannel(uint8_t channel);
uint8_t radioChannel();

// For a board that doesn't own the channel, on hearing its owner (`what`, e.g. "leader") say
// which channel it is on: neighbouring channels overlap, so the owner can be heard from the next
// channel over, where packets get lost. Moves there and returns true if that's not this one --
// the caller then waits for the owner's next packet on the right channel. 0 (an owner on older
// firmware that doesn't say) or a channel not on this board's band: stays, returns false.
bool radioFollowOwner(uint8_t owner_channel, const char *what);

// Settings value -> the channel an owner uses: a valid channel as set, 0 ("Auto") scans for the
// quietest.
uint8_t ownerChannel(uint8_t setting);

// ESP-NOW's transmit rate for the current band (config.h; 6 Mbps OFDM on both by default).
// Call after esp_now_init(); prints the rate, which
// radioSetPeerRate() then sets on each peer.
void radioSetEspNowRate(const char *log_tag);

// Call after each esp_now_add_peer(): sets that peer's rate (esp_now_set_peer_rate_config).
// ESP-IDF 5's one-call setting (esp_wifi_config_espnow_rate) is deprecated and fails on a Wi-Fi 6
// chip like the C5.
void radioSetPeerRate(const uint8_t *mac);

// For a board that doesn't own the channel: while not linked, steps to the band's next channel
// every `dwell_ms`; once linked (or mid-handshake), stays. After losing the link it starts
// hopping again from the channel it was on. A move made elsewhere (radioFollowOwner()) restarts
// the dwell.
class ChannelHopper {
 public:
  void begin(uint32_t dwell_ms, const char *what);
  void update(bool stay);

 private:
  uint32_t dwell_ms_ = 1000;
  uint32_t last_hop_ms_ = 0;
  uint8_t channel_ = 0;  // where this hopper last put (or found) the radio
  bool was_staying_ = false;
  const char *what_ = "peer";
};
