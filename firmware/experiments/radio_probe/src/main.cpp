// Radio probe: ESP-NOW throughput, loss and latency between two boards (platformio.ini here).
//
// Both boards stream packets to each other at once, as wireless CAN would: the "node" sends
// feedback batches, the "hub" command batches plus small pings that the node echoes at once.
// Each board counts what it sent, what the radio confirmed, and what it received; the hub also
// keeps the ping round trips. host/experiments/radio_probe.py drives both and sweeps the
// settings.
//
// USB serial commands (one per line), replies on lines starting "R ":
//   mac                                  -> R {"mac":"AA:BB:..."}
//   cfg <2|5> <channel> <rate>           band, channel and transmit rate (1M 2M 5M 11M 6M 9M 12M
//                                        18M 24M 36M 48M 54M MCS0..MCS7) -> R {"ok":...}
//   peer <mac>                           the other board -> R {"ok":...}
//   bcast <0|1>                          1: stream packets go to broadcast (no ACK, no retry), as
//                                        paired mode's poses and feedback do; pings stay unicast
//   run <hub|node> <pps> <bytes> <ping_hz> <ms>
//                                        stream <pps> packets of <bytes> for <ms>; a hub also
//                                        pings at <ping_hz> -> R {counts...} at the end
//
// Only packets from the peer count, so a third board can load the channel: "peer
// ff:ff:ff:ff:ff:ff" and "run node <pps> <bytes> 0 <ms>" broadcasts at a fixed rate (no ACKs, so
// no retries: the load is what it sends). The receiver also reports the longest silence between
// stream packets and how many silences passed 50 and 100 ms.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <soc/soc_caps.h>

#include <algorithm>

namespace {

struct __attribute__((packed)) Header {
  uint8_t kind;  // 'S' stream, 'P' ping, 'Q' pong (a ping echoed)
  uint8_t pad[3];
  uint32_t seq;
  uint32_t t_us;  // the pinger's micros() when sent, echoed back unchanged
};

constexpr size_t kMaxRtt = 4000;

uint8_t g_peer[6] = {};
bool g_have_peer = false;
const uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
bool g_bcast = false;
wifi_phy_rate_t g_rate = WIFI_PHY_RATE_1M_L;
bool g_5g = false;
size_t g_max_len = ESP_NOW_MAX_DATA_LEN;

volatile uint32_t g_tx_ok = 0, g_tx_fail = 0;      // send callback: acknowledged or not
volatile uint32_t g_rx_stream = 0, g_rx_max_seq = 0, g_rx_bytes = 0, g_rx_dup = 0;
volatile int64_t g_rx_last_seq = -1;
volatile uint32_t g_rx_pings = 0, g_rx_pongs = 0, g_rx_other = 0;
volatile uint32_t g_rx_last_us = 0, g_rx_max_gap_us = 0, g_rx_gaps_50 = 0, g_rx_gaps_100 = 0;
volatile uint32_t g_rtt[kMaxRtt];
volatile uint32_t g_rtt_n = 0;
// Pings to echo, from the receive callback to loop(): sending from the radio's task is avoided.
constexpr uint32_t kEchoRing = 32;
Header g_echo[kEchoRing];
volatile uint32_t g_echo_head = 0, g_echo_tail = 0;

void onSent(const esp_now_send_info_t *, esp_now_send_status_t status) {
  if (status == ESP_NOW_SEND_SUCCESS) g_tx_ok = g_tx_ok + 1;
  else g_tx_fail = g_tx_fail + 1;
}

void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len < static_cast<int>(sizeof(Header))) return;
  if (!g_have_peer || memcmp(info->src_addr, g_peer, 6) != 0) {
    g_rx_other = g_rx_other + 1;
    return;
  }
  Header h;
  memcpy(&h, data, sizeof(h));
  if (h.kind == 'S') {
    // A unicast retry whose first copy got through (its ACK was lost) arrives twice.
    if (static_cast<int64_t>(h.seq) == g_rx_last_seq) {
      g_rx_dup = g_rx_dup + 1;
      return;
    }
    g_rx_last_seq = h.seq;
    uint32_t now = micros();
    if (g_rx_last_us) {
      uint32_t gap = now - g_rx_last_us;
      if (gap > g_rx_max_gap_us) g_rx_max_gap_us = gap;
      if (gap > 50000) g_rx_gaps_50 = g_rx_gaps_50 + 1;
      if (gap > 100000) g_rx_gaps_100 = g_rx_gaps_100 + 1;
    }
    g_rx_last_us = now;
    g_rx_stream = g_rx_stream + 1;
    g_rx_bytes = g_rx_bytes + len;
    if (h.seq > g_rx_max_seq) g_rx_max_seq = h.seq;
  } else if (h.kind == 'P') {
    g_rx_pings = g_rx_pings + 1;
    uint32_t next = (g_echo_head + 1) % kEchoRing;
    if (next != g_echo_tail) {
      g_echo[g_echo_head] = h;
      g_echo_head = next;
    }
  } else if (h.kind == 'Q') {
    g_rx_pongs = g_rx_pongs + 1;
    uint32_t n = g_rtt_n;
    if (n < kMaxRtt) {
      g_rtt[n] = micros() - h.t_us;
      g_rtt_n = n + 1;
    }
  }
}

struct RateName {
  const char *name;
  wifi_phy_rate_t rate;
};
constexpr RateName kRates[] = {
    {"1M", WIFI_PHY_RATE_1M_L},   {"2M", WIFI_PHY_RATE_2M_L},   {"5M", WIFI_PHY_RATE_5M_L},
    {"11M", WIFI_PHY_RATE_11M_L}, {"6M", WIFI_PHY_RATE_6M},     {"9M", WIFI_PHY_RATE_9M},
    {"12M", WIFI_PHY_RATE_12M},   {"18M", WIFI_PHY_RATE_18M},   {"24M", WIFI_PHY_RATE_24M},
    {"36M", WIFI_PHY_RATE_36M},   {"48M", WIFI_PHY_RATE_48M},   {"54M", WIFI_PHY_RATE_54M},
    {"MCS0", WIFI_PHY_RATE_MCS0_LGI}, {"MCS1", WIFI_PHY_RATE_MCS1_LGI},
    {"MCS2", WIFI_PHY_RATE_MCS2_LGI}, {"MCS3", WIFI_PHY_RATE_MCS3_LGI},
    {"MCS4", WIFI_PHY_RATE_MCS4_LGI}, {"MCS5", WIFI_PHY_RATE_MCS5_LGI},
    {"MCS6", WIFI_PHY_RATE_MCS6_LGI}, {"MCS7", WIFI_PHY_RATE_MCS7_LGI},
};

bool parseRate(const String &s, wifi_phy_rate_t &out) {
  for (const auto &r : kRates) {
    if (s.equalsIgnoreCase(r.name)) {
      out = r.rate;
      return true;
    }
  }
  return false;
}

esp_err_t applyPeerRate(const uint8_t *mac = g_peer) {
  esp_now_rate_config_t config = {};
  config.rate = g_rate;
  if (g_rate <= WIFI_PHY_RATE_11M_S) config.phymode = WIFI_PHY_MODE_11B;
  else if (g_rate >= WIFI_PHY_RATE_MCS0_LGI) config.phymode = WIFI_PHY_MODE_HT20;
  else config.phymode = g_5g ? WIFI_PHY_MODE_11A : WIFI_PHY_MODE_11G;
  return esp_now_set_peer_rate_config(mac, &config);
}

bool parseMac(const String &s, uint8_t *mac) {
  unsigned v[6];
  if (sscanf(s.c_str(), "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
  for (int i = 0; i < 6; i++) mac[i] = static_cast<uint8_t>(v[i]);
  return true;
}

void reply(const String &json) { Serial.println("R " + json); }

void cmdCfg(int band, int channel, const String &rate) {
  wifi_phy_rate_t r;
  if (!parseRate(rate, r)) return reply("{\"ok\":false,\"error\":\"unknown rate\"}");
#if SOC_WIFI_SUPPORT_5G
  esp_err_t err = esp_wifi_set_band_mode(band == 5 ? WIFI_BAND_MODE_5G_ONLY : WIFI_BAND_MODE_2G_ONLY);
  if (err != ESP_OK) return reply(String("{\"ok\":false,\"error\":\"band: ") + esp_err_to_name(err) + "\"}");
#else
  if (band == 5) return reply("{\"ok\":false,\"error\":\"no 5 GHz on this chip\"}");
#endif
  g_5g = band == 5;
  if (g_5g && r <= WIFI_PHY_RATE_11M_S) return reply("{\"ok\":false,\"error\":\"no 802.11b rates on 5 GHz\"}");
  esp_err_t err2 = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  if (err2 != ESP_OK) return reply(String("{\"ok\":false,\"error\":\"channel: ") + esp_err_to_name(err2) + "\"}");
  g_rate = r;
  esp_err_t err3 = g_have_peer ? applyPeerRate() : ESP_OK;
  if (err3 == ESP_OK && esp_now_is_peer_exist(kBroadcast) && memcmp(g_peer, kBroadcast, 6) != 0)
    err3 = applyPeerRate(kBroadcast);
  reply(String("{\"ok\":") + (err3 == ESP_OK ? "true" : "false") + ",\"band\":" + band + ",\"channel\":" + channel +
        ",\"rate\":\"" + rate + "\",\"max_len\":" + g_max_len + "}");
}

void cmdPeer(const String &mac) {
  if (!parseMac(mac, g_peer)) return reply("{\"ok\":false,\"error\":\"bad mac\"}");
  if (esp_now_is_peer_exist(g_peer)) esp_now_del_peer(g_peer);
  esp_now_peer_info_t info = {};
  memcpy(info.peer_addr, g_peer, 6);
  info.channel = 0;  // the current one
  info.ifidx = WIFI_IF_STA;
  info.encrypt = false;
  esp_err_t err = esp_now_add_peer(&info);
  g_have_peer = err == ESP_OK;
  if (g_have_peer) err = applyPeerRate();
  // The broadcast address as a second peer, for "bcast 1", at the same rate.
  if (err == ESP_OK && memcmp(g_peer, kBroadcast, 6) != 0) {
    if (!esp_now_is_peer_exist(kBroadcast)) {
      esp_now_peer_info_t b = {};
      memcpy(b.peer_addr, kBroadcast, 6);
      b.ifidx = WIFI_IF_STA;
      err = esp_now_add_peer(&b);
    }
    if (err == ESP_OK) err = applyPeerRate(kBroadcast);
  }
  reply(String("{\"ok\":") + (err == ESP_OK ? "true" : "false") + "}");
}

void sendPacket(uint8_t kind, uint32_t seq, uint32_t t_us, size_t bytes, uint32_t &nomem) {
  static uint8_t buf[1500];
  Header h = {kind, {0, 0, 0}, seq, t_us};
  memcpy(buf, &h, sizeof(h));
  if (esp_now_send(kind == 'S' && g_bcast ? kBroadcast : g_peer, buf, bytes) != ESP_OK) nomem++;
}

void cmdRun(bool hub, uint32_t pps, size_t bytes, uint32_t ping_hz, uint32_t ms) {
  if (!g_have_peer) return reply("{\"ok\":false,\"error\":\"no peer\"}");
  if (bytes < sizeof(Header)) bytes = sizeof(Header);
  if (bytes > g_max_len) bytes = g_max_len;
  g_tx_ok = g_tx_fail = 0;
  g_rx_stream = g_rx_max_seq = g_rx_bytes = g_rx_pings = g_rx_pongs = g_rx_other = 0;
  g_rx_last_us = g_rx_max_gap_us = g_rx_gaps_50 = g_rx_gaps_100 = g_rx_dup = 0;
  g_rx_last_seq = -1;
  g_rtt_n = 0;
  g_echo_head = g_echo_tail = 0;
  uint32_t sent = 0, pings = 0, pongs_sent = 0, nomem = 0, late = 0;
  uint32_t period = pps ? 1000000UL / pps : 0, ping_period = ping_hz ? 1000000UL / ping_hz : 0;
  // The node's stream runs half a period behind: both boards start within a few ms of each
  // other, and two 50/s streams in step collide (no retry for broadcast).
  uint32_t start = micros(), next = start + (hub ? 0 : period / 2), next_ping = start + 500;
  while (micros() - start < ms * 1000UL) {
    uint32_t now = micros();
    if (period && static_cast<int32_t>(now - next) >= 0) {
      sendPacket('S', sent++, now, bytes, nomem);
      next += period;
      if (static_cast<int32_t>(micros() - next) > static_cast<int32_t>(10 * period)) {
        next = micros();  // fell far behind: skip, don't burst
        late++;
      }
    }
    if (hub && ping_period && static_cast<int32_t>(now - next_ping) >= 0) {
      sendPacket('P', pings++, micros(), sizeof(Header), nomem);
      next_ping += ping_period;
    }
    while (g_echo_tail != g_echo_head) {
      Header h = g_echo[g_echo_tail];
      g_echo_tail = (g_echo_tail + 1) % kEchoRing;
      sendPacket('Q', h.seq, h.t_us, sizeof(Header), nomem);
      pongs_sent++;
    }
  }
  delay(100);  // last callbacks and in-flight packets
  // Round trips: sort a copy for percentiles.
  uint32_t n = g_rtt_n;
  static uint32_t rtt[kMaxRtt];
  for (uint32_t i = 0; i < n; i++) rtt[i] = g_rtt[i];
  std::sort(rtt, rtt + n);
  auto pct = [&](float p) { return n ? rtt[static_cast<uint32_t>(p * (n - 1))] : 0; };
  char out[640];
  snprintf(out, sizeof(out),
           "{\"ok\":true,\"role\":\"%s\",\"sent\":%lu,\"tx_ok\":%lu,\"tx_fail\":%lu,\"nomem\":%lu,\"late\":%lu,"
           "\"rx_stream\":%lu,\"rx_max_seq\":%lu,\"rx_bytes\":%lu,\"pings\":%lu,\"rx_pings\":%lu,"
           "\"pongs_sent\":%lu,\"rx_pongs\":%lu,\"rtt_us\":{\"n\":%lu,\"min\":%lu,\"p50\":%lu,\"p90\":%lu,"
           "\"p99\":%lu,\"max\":%lu},\"rx_other\":%lu,\"max_gap_us\":%lu,\"gaps_50ms\":%lu,\"gaps_100ms\":%lu,\"rx_dup\":%lu}",
           hub ? "hub" : "node", (unsigned long)sent, (unsigned long)g_tx_ok, (unsigned long)g_tx_fail,
           (unsigned long)nomem, (unsigned long)late, (unsigned long)g_rx_stream, (unsigned long)g_rx_max_seq,
           (unsigned long)g_rx_bytes, (unsigned long)pings, (unsigned long)g_rx_pings, (unsigned long)pongs_sent,
           (unsigned long)g_rx_pongs, (unsigned long)n, (unsigned long)(n ? rtt[0] : 0), (unsigned long)pct(0.5f),
           (unsigned long)pct(0.9f), (unsigned long)pct(0.99f), (unsigned long)(n ? rtt[n - 1] : 0),
           (unsigned long)g_rx_other, (unsigned long)g_rx_max_gap_us, (unsigned long)g_rx_gaps_50,
           (unsigned long)g_rx_gaps_100, (unsigned long)g_rx_dup);
  reply(out);
}

void handle(String line) {
  line.trim();
  if (line.isEmpty()) return;
  char w[5][24] = {};
  int k = sscanf(line.c_str(), "%23s %23s %23s %23s %23s", w[0], w[1], w[2], w[3], w[4]);
  String cmd = w[0];
  if (cmd == "mac") {
    reply("{\"mac\":\"" + WiFi.macAddress() + "\"}");
  } else if (cmd == "cfg" && k == 4) {
    cmdCfg(atoi(w[1]), atoi(w[2]), w[3]);
  } else if (cmd == "peer" && k == 2) {
    cmdPeer(w[1]);
  } else if (cmd == "bcast" && k == 2) {
    g_bcast = atoi(w[1]) != 0;
    reply(String("{\"ok\":true,\"bcast\":") + (g_bcast ? "true" : "false") + "}");
  } else if (cmd == "run") {
    unsigned long pps, bytes, ping_hz, ms;
    char role[8];
    if (sscanf(line.c_str(), "run %7s %lu %lu %lu %lu", role, &pps, &bytes, &ping_hz, &ms) != 5)
      return reply("{\"ok\":false,\"error\":\"run <hub|node> <pps> <bytes> <ping_hz> <ms>\"}");
    cmdRun(strcmp(role, "hub") == 0, pps, bytes, ping_hz, ms);
  } else {
    reply("{\"ok\":false,\"error\":\"unknown command\"}");
  }
}

}  // namespace

void setup() {
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_now_init();
  uint32_t version = 0;
  if (esp_now_get_version(&version) == ESP_OK && version >= 2) g_max_len = ESP_NOW_MAX_DATA_LEN_V2;
  esp_now_register_send_cb(onSent);
  esp_now_register_recv_cb(onRecv);
  Serial.printf("radio probe ready, ESP-NOW v%lu, max %u bytes\n", (unsigned long)version, (unsigned)g_max_len);
}

void loop() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      handle(line);
      line = "";
    } else if (line.length() < 80) {
      line += c;
    }
  }
}
