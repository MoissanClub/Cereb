// Project Cereb -- simulated radio congestion on the Hub's relay traffic, for testing
// (docs/history/latency-improvement.md, "Layer 1"). Off unless the PC turns it on; RAM only, so a reboot
// always clears it.
//
// Not a fixed delay: frames queue in order before "going on air", each taking a service time --
// base + random jitter + random MAC-style retries (each with some chance, each doubling the
// backoff) -- and a share is lost. When frames arrive faster than the link serves them, the
// queue and the delay grow by themselves, as on a congested channel (bufferbloat).
#pragma once

#include <Arduino.h>

#include <cstddef>
#include <cstdint>

struct ImpairmentConfig {
  bool     enabled = false;
  uint16_t service_us = 0;    // per frame, base
  uint16_t jitter_us = 0;     // + uniform 0..jitter
  uint8_t  retry_pct = 0;     // chance of each retry
  uint8_t  max_retries = 0;
  uint16_t retry_us = 0;      // first retry's backoff; doubles per retry
  uint16_t loss_permille = 0; // frames dropped outright
};

class ImpairedLink {
 public:
  using SendFn = void (*)(const uint8_t *mac, const uint8_t *data, uint16_t len, uint8_t tag);

  // Queues a frame and returns true, or drops it (loss, or queue full) and returns false. `tag`
  // is passed back on release.
  bool push(const ImpairmentConfig &cfg, const uint8_t *mac, const uint8_t *data, uint16_t len,
            uint8_t tag);
  // Hands every frame whose time has come to `send`, in order.
  void release(SendFn send);
  void clear();

  // Since the last takeStats(): deepest queue, longest added delay, frames lost / overflowed.
  struct Stats {
    uint16_t max_depth = 0;
    uint32_t max_delay_us = 0;
    uint32_t lost = 0;
    uint32_t overflow = 0;
    uint32_t frames = 0;
  };
  Stats takeStats();

 private:
  static constexpr size_t kSlots = 32;
  struct Frame {
    uint32_t due_us;
    uint32_t queued_us;
    uint16_t len;
    uint8_t  tag;
    uint8_t  mac[6];
    uint8_t  data[250];
  };
  Frame    frames_[kSlots];
  size_t   head_ = 0, count_ = 0;
  uint32_t busy_until_us_ = 0;
  Stats    stats_;
};
