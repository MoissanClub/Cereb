#include "radio_channel.h"

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#include "config.h"
#include "cereb_log.h"

namespace {
constexpr uint8_t k5GChannels[] = {36, 40, 44, 48};
RadioBand g_band = RADIO_BAND_2G;
uint8_t g_channel = 1;

uint8_t firstChannel(RadioBand band) { return band == RADIO_BAND_5G ? k5GChannels[0] : 1; }

// The band's channel after `channel`, wrapping around.
uint8_t nextChannel(RadioBand band, uint8_t channel) {
  if (band == RADIO_BAND_2G) return channel % kMaxRadioChannel + 1;
  constexpr size_t n = sizeof(k5GChannels);
  for (size_t i = 0; i < n; i++) {
    if (k5GChannels[i] == channel) return k5GChannels[(i + 1) % n];
  }
  return k5GChannels[0];
}

// 5 GHz: the four candidate channels are 20 MHz apart and don't overlap, so (unlike 2.4 GHz)
// each is scored by the access points on that exact channel. A 40/80 MHz access point reports
// only its primary channel, so a wide one may still cover a neighbour; the scan can't see that.
uint8_t quietest5GChannel(int16_t n) {
  if (n <= 0) {
    Log.println("[radio] 5 GHz scan found nothing (or failed) -- channel 36");
    WiFi.scanDelete();
    return k5GChannels[0];
  }
  uint16_t count[sizeof(k5GChannels)] = {0};
  for (int16_t i = 0; i < n; i++) {
    uint8_t ch = static_cast<uint8_t>(WiFi.channel(i));
    for (size_t c = 0; c < sizeof(k5GChannels); c++) {
      if (k5GChannels[c] == ch) count[c]++;
    }
  }
  WiFi.scanDelete();
  size_t best = 0;
  for (size_t c = 1; c < sizeof(k5GChannels); c++) {
    if (count[c] < count[best]) best = c;
  }
  Log.printf("[radio] scanned %d nearby network(s); quietest 5 GHz channel %u (%u on it)\n", n,
                k5GChannels[best], count[best]);
  return k5GChannels[best];
}

// Puts the radio on `band`. Dual-band chips only; the band survives later WiFi.mode() calls on
// the same mode, but radioSetChannel() checks it anyway, so a channel is never set on the
// wrong band.
void applyBand(RadioBand band) {
#if CEREB_HAS_5G
  wifi_band_mode_t want = band == RADIO_BAND_5G ? WIFI_BAND_MODE_5G_ONLY : WIFI_BAND_MODE_2G_ONLY;
  wifi_band_mode_t have;
  if (esp_wifi_get_band_mode(&have) == ESP_OK && have == want) return;
  esp_err_t err = esp_wifi_set_band_mode(want);
  if (err != ESP_OK) {
    Log.printf("[radio] esp_wifi_set_band_mode(%s) failed: %s\n", radioBandName(band),
                  esp_err_to_name(err));
  }
#else
  (void)band;
#endif
}
}  // namespace

const char *radioBandName(RadioBand band) { return band == RADIO_BAND_5G ? "5 GHz" : "2.4 GHz"; }

bool radioChannelValid(RadioBand band, uint8_t channel) {
  if (band == RADIO_BAND_2G) return channel >= 1 && channel <= kMaxRadioChannel;
  for (uint8_t c : k5GChannels) {
    if (c == channel) return true;
  }
  return false;
}

// Configuration Mode's dashboard SoftAP doesn't need to share Run Mode's fixed ESP-NOW channel
// 1 (no ESP-NOW runs during configuration at all -- see main.cpp), and channel 1 is a *known*
// contention source regardless of what a scan sees: every other Cereb board in Run Mode runs
// no AP at all (STA/ESP-NOW only), so their channel-1 traffic is completely invisible to
// WiFi.scanNetworks() -- it never shows up as a scannable network to avoid. Channel 1 is
// therefore excluded outright rather than trusted to the scan, which can only ever see *other*
// ordinary access points (ambient home/office WiFi, or another Cereb board's own Configuration
// Mode SoftAP).
//
// Among the remaining candidates, picking by exact-channel AP count alone isn't enough either:
// 2.4GHz channels are spaced 5MHz apart but each occupies ~20-22MHz, so adjacent channels
// overlap substantially in practice (confirmed on hardware -- an earlier version of this
// function that ignored this picked channel 2, right next to the fleet's channel 1 traffic,
// and still saw occasional multi-second stalls, just fewer than staying on channel 1 itself).
// Scoring each candidate by the AP count summed over a +/-2 channel window accounts for that
// bleed instead of only looking at the exact channel number.
// `n` is the finished scan's result count (WiFi.scanComplete()); negative means it failed.
uint8_t quietestChannel(int16_t n, bool avoid_channel_1) {
  constexpr uint8_t kMinChannel = 1;
  constexpr uint8_t kMaxChannel = 11;  // stop at 11, not 13, to stay valid under every
                                       // regulatory domain without needing to know which
                                       // one applies here
  // +/- channels considered as spectrally overlapping. 4, not 2 -- each 2.4GHz channel occupies
  // ~22MHz of actual signal while channels are only 5MHz apart, so real non-overlap needs ~5
  // channels of separation (the classic 1/6/11 trio); +/-2 was confirmed on hardware to still
  // pick something only 2-3 channels from 1 (e.g. channel 4), which still measurably overlapped
  // it rather than truly clearing it.
  constexpr uint8_t kOverlapWindow = 4;
  uint16_t count[kMaxChannel + 1] = {0};  // index by channel number; count[0] unused

  if (n <= 0) {
    Log.println("[radio] channel scan found nothing (or failed) -- defaulting to "
                   "channel 6 (away from the fleet's fixed channel 1)");
    WiFi.scanDelete();
    return 6;
  }
  for (int16_t i = 0; i < n; i++) {
    uint8_t ch = static_cast<uint8_t>(WiFi.channel(i));
    if (ch >= kMinChannel && ch <= kMaxChannel) count[ch]++;
  }
  WiFi.scanDelete();

  // Channel 1 itself is invisible to the scan above (see this function's own comment) but is
  // a real, known contention source whenever any other Cereb board is in Run Mode -- a
  // synthetic weight here lets the overlap window below naturally push the choice away from
  // channel 1's *vicinity*, not just away from the literal channel-1 candidate. Without this,
  // an ambient scan with nothing on channels 1-4 would still happily pick channel 2 or 3 --
  // confirmed on hardware: channel 2 (right next to 1) measurably reduced stalls versus
  // staying on 1, but didn't eliminate them, consistent with 2.4GHz channels 5MHz apart still
  // overlapping substantially within ~20-22MHz of actual signal bandwidth.
  constexpr uint16_t kChannel1SyntheticWeight = 50;  // comfortably above any real ambient count
  if (avoid_channel_1) count[kMinChannel] += kChannel1SyntheticWeight;

  uint8_t best = 0;
  uint32_t best_score = UINT32_MAX;
  for (uint8_t ch = avoid_channel_1 ? kMinChannel + 1 : kMinChannel; ch <= kMaxChannel; ch++) {
    uint32_t score = 0;
    uint8_t lo = (ch > kOverlapWindow) ? ch - kOverlapWindow : kMinChannel;
    uint8_t hi = (ch + kOverlapWindow <= kMaxChannel) ? ch + kOverlapWindow : kMaxChannel;
    for (uint8_t w = lo; w <= hi; w++) score += count[w];
    if (score < best_score) {
      best_score = score;
      best = ch;
    }
  }
  Log.printf("[radio] scanned %d nearby network(s); quietest channel %u (overlap-weighted score %u%s)\n",
                n, best, best_score, avoid_channel_1 ? ", channel 1 excluded" : "");
  return best;
}

uint8_t scanForQuietestChannel() {
  int16_t n = WiFi.scanNetworks();
  if (g_band == RADIO_BAND_5G) return quietest5GChannel(n);
  return quietestChannel(n, /*avoid_channel_1=*/false);
}

void radioBegin(RadioBand band) {
  if (band == RADIO_BAND_5G && !CEREB_HAS_5G) {
    Log.println("[radio] 5 GHz set, but this chip is 2.4 GHz only -- using 2.4 GHz");
    band = RADIO_BAND_2G;
  }
  g_band = band;
  applyBand(band);
  Log.printf("[radio] band %s\n", radioBandName(band));
  radioSetChannel(firstChannel(band));
}

RadioBand radioBand() { return g_band; }

void radioSetChannel(uint8_t channel) {
  if (!radioChannelValid(g_band, channel)) channel = firstChannel(g_band);
  applyBand(g_band);
  esp_err_t err = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  if (err != ESP_OK) {
    Log.printf("[radio] esp_wifi_set_channel(%u) failed: %s\n", channel, esp_err_to_name(err));
  }
  g_channel = channel;
}

// The radio's actual channel, read back (not just the one asked for).
uint8_t radioChannel() {
  uint8_t primary = 0;
  wifi_second_chan_t second;
  if (esp_wifi_get_channel(&primary, &second) == ESP_OK && primary) return primary;
  return g_channel;
}

bool radioFollowOwner(uint8_t owner_channel, const char *what) {
  uint8_t current = radioChannel();
  if (!radioChannelValid(g_band, owner_channel) || owner_channel == current) return false;
  Log.printf("[radio] heard the %s from channel %u; it is on channel %u -- moving there\n", what,
                current, owner_channel);
  radioSetChannel(owner_channel);
  return true;
}

uint8_t ownerChannel(uint8_t setting) {
  if (radioChannelValid(g_band, setting)) {
    Log.printf("[radio] channel %u (set)\n", setting);
    return setting;
  }
  uint8_t channel = scanForQuietestChannel();
  Log.printf("[radio] channel %u (auto)\n", channel);
  return channel;
}

namespace {
wifi_phy_rate_t espNowRate() {
  return g_band == RADIO_BAND_5G ? CEREB_ESPNOW_PHY_RATE_5G : CEREB_ESPNOW_PHY_RATE;
}
}  // namespace

void radioSetEspNowRate(const char *log_tag) {
  Log.printf("[%s] ESP-NOW rate %d, set per peer\n", log_tag, static_cast<int>(espNowRate()));
}

void radioSetPeerRate(const uint8_t *mac) {
  // The PHY mode has to match the rate: 802.11b for 1 Mbps, 802.11a (5 GHz) or g for OFDM ones.
  esp_now_rate_config_t config = {};
  config.rate = espNowRate();
  config.phymode = config.rate <= WIFI_PHY_RATE_11M_S  // 1, 2, 5.5, 11 Mbps
                       ? WIFI_PHY_MODE_11B
                       : (g_band == RADIO_BAND_5G ? WIFI_PHY_MODE_11A : WIFI_PHY_MODE_11G);
  esp_err_t err = esp_now_set_peer_rate_config(mac, &config);
  if (err != ESP_OK) {
    Log.printf("[radio] ESP-NOW rate %d for %02X:%02X:%02X:%02X:%02X:%02X -> %s\n",
                  static_cast<int>(config.rate), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                  esp_err_to_name(err));
  }
}

void ChannelHopper::begin(uint32_t dwell_ms, const char *what) {
  dwell_ms_ = dwell_ms;
  what_ = what;
  last_hop_ms_ = millis();
  channel_ = radioChannel();
  Log.printf("[radio] looking for the %s, channel %u of %s, %lu ms each\n", what_,
                radioChannel(), g_band == RADIO_BAND_5G ? "36-48 (5 GHz)" : "1-11",
                static_cast<unsigned long>(dwell_ms_));
}

void ChannelHopper::update(bool stay) {
  uint32_t now = millis();
  if (radioChannel() != channel_) {  // moved to the owner's channel: give it a full dwell there
    channel_ = radioChannel();
    last_hop_ms_ = now;
  }
  if (stay) {
    if (!was_staying_) Log.printf("[radio] found the %s on channel %u\n", what_, radioChannel());
    was_staying_ = true;
    last_hop_ms_ = now;
    return;
  }
  if (was_staying_) {
    was_staying_ = false;
    Log.printf("[radio] lost the %s -- looking on every channel again\n", what_);
  }
  if (now - last_hop_ms_ < dwell_ms_) return;
  last_hop_ms_ = now;
  radioSetChannel(nextChannel(g_band, radioChannel()));
  channel_ = radioChannel();
}
