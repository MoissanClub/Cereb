#include "link_impairment.h"

#include <esp_random.h>
#include <string.h>

namespace {
uint32_t randBelow(uint32_t n) { return n ? esp_random() % n : 0; }
}  // namespace

bool ImpairedLink::push(const ImpairmentConfig &cfg, const uint8_t *mac, const uint8_t *data,
                        uint16_t len, uint8_t tag) {
  stats_.frames++;
  if (randBelow(1000) < cfg.loss_permille) {
    stats_.lost++;
    return false;
  }
  if (count_ == kSlots || len > sizeof(frames_[0].data)) {  // a full TX queue refuses frames
    stats_.overflow++;
    return false;
  }
  uint32_t service = cfg.service_us + randBelow(cfg.jitter_us + 1u);
  uint32_t backoff = cfg.retry_us;
  for (uint8_t i = 0; i < cfg.max_retries && randBelow(100) < cfg.retry_pct; i++) {
    service += backoff;
    backoff *= 2;
  }
  uint32_t now = micros();
  // The link serves one frame at a time: this one starts when the previous one is done.
  uint32_t start = static_cast<int32_t>(busy_until_us_ - now) > 0 ? busy_until_us_ : now;
  busy_until_us_ = start + service;

  Frame &f = frames_[(head_ + count_) % kSlots];
  f.due_us = busy_until_us_;
  f.queued_us = now;
  f.len = len;
  f.tag = tag;
  memcpy(f.mac, mac, 6);
  memcpy(f.data, data, len);
  count_++;
  if (count_ > stats_.max_depth) stats_.max_depth = static_cast<uint16_t>(count_);
  return true;
}

void ImpairedLink::release(SendFn send) {
  uint32_t now = micros();
  while (count_ && static_cast<int32_t>(now - frames_[head_].due_us) >= 0) {
    Frame &f = frames_[head_];
    uint32_t delay = now - f.queued_us;
    if (delay > stats_.max_delay_us) stats_.max_delay_us = delay;
    send(f.mac, f.data, f.len, f.tag);
    head_ = (head_ + 1) % kSlots;
    count_--;
  }
}

void ImpairedLink::clear() {
  head_ = count_ = 0;
  busy_until_us_ = 0;
}

ImpairedLink::Stats ImpairedLink::takeStats() {
  Stats s = stats_;
  stats_ = Stats();
  return s;
}
