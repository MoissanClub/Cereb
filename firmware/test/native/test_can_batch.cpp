// Native test of firmware/src/transport/can_batch.{h,cpp}: wireless CAN's frame batches
// (docs/wireless-can.md, section 2). The golden packet below is also checked by
// host/tests/test_wireless_can.py, so the node and the PC bridge agree byte for byte.
//
// Build and run: firmware/test/run_native.sh.

#include <cstdio>
#include <cstring>

#include "can_batch.h"

namespace {

int g_failures = 0;

void expect(bool cond, const char *what) {
  if (!cond) {
    std::printf("FAIL: %s\n", what);
    g_failures++;
  } else {
    std::printf("ok:   %s\n", what);
  }
}

CanFrame frame(uint32_t id, bool ext, bool rtr, uint8_t len, const uint8_t *data) {
  CanFrame f;
  f.id = id;
  f.extended = ext;
  f.rtr = rtr;
  f.len = len;
  if (data) memcpy(f.data, data, len);
  return f;
}

// seq 0x0102, timestamps on: a standard 8-byte frame, an extended 2-byte frame, a remote frame.
const uint8_t kGolden[] = {
    0, 0, 0, 0, 0, 0, 0,                                  // PacketHeader (the sender's)
    0x02, 0x01, 3, 0x01,                                  // seq, count, flags
    0x08, 0xA1, 0x02, 0x34, 0x12, 1, 2, 3, 4, 5, 6, 7, 8,  // t2A1, ts 0x1234
    0x12, 0x78, 0x56, 0x34, 0x12, 0x5F, 0xEA, 0xAA, 0xBB,  // T12345678, ts 59999
    0x24, 0xFF, 0x07, 0x00, 0x00,                          // r7FF len 4, ts 0
};

void testGolden() {
  uint8_t buf[can_batch::kMaxPacket] = {0};
  can_batch::Writer w;
  w.begin(buf, 0x0102, true);
  const uint8_t d8[] = {1, 2, 3, 4, 5, 6, 7, 8}, d2[] = {0xAA, 0xBB};
  expect(w.add(frame(0x2A1, false, false, 8, d8), 0x1234), "add a standard frame");
  expect(w.add(frame(0x12345678, true, false, 2, d2), 59999), "add an extended frame");
  expect(w.add(frame(0x7FF, false, true, 4, nullptr), 0), "add a remote frame");
  expect(w.count() == 3, "count 3");
  expect(w.length() == sizeof(kGolden) && memcmp(buf, kGolden, sizeof(kGolden)) == 0,
         "packet matches the golden bytes");

  can_batch::Reader r(kGolden, sizeof(kGolden));
  CanFrame f;
  uint16_t ts = 0;
  expect(r.valid() && r.seq() == 0x0102 && r.count() == 3 && r.timestamps(), "reader: header");
  expect(r.next(f, ts) && f.id == 0x2A1 && !f.extended && !f.rtr && f.len == 8 &&
             memcmp(f.data, d8, 8) == 0 && ts == 0x1234, "reader: standard frame");
  expect(r.next(f, ts) && f.id == 0x12345678 && f.extended && f.len == 2 &&
             memcmp(f.data, d2, 2) == 0 && ts == 59999, "reader: extended frame");
  expect(r.next(f, ts) && f.id == 0x7FF && f.rtr && f.len == 4 && ts == 0, "reader: remote frame");
  expect(!r.next(f, ts), "reader: end");
}

void testCapacity() {
  uint8_t buf[can_batch::kMaxPacket];
  can_batch::Writer w;
  const uint8_t d8[8] = {0};
  w.begin(buf, 0, false);
  int n = 0;
  while (w.add(frame(0x251, false, false, 8, d8))) n++;
  expect(n == 21, "21 standard 8-byte frames fit without timestamps");
  expect(w.length() <= can_batch::kMaxPacket && w.full(), "within 250 bytes, and full");
  w.begin(buf, 0, true);
  n = 0;
  while (w.add(frame(0x251, false, false, 8, d8))) n++;
  expect(n == 18, "18 with timestamps");
  w.begin(buf, 0, false);
  expect(!w.full(), "an empty batch isn't full");
}

void testMalformed() {
  uint8_t pkt[sizeof(kGolden)];
  memcpy(pkt, kGolden, sizeof(pkt));
  CanFrame f;
  uint16_t ts;
  can_batch::Reader shortr(pkt, can_batch::kFixedLen - 1);
  expect(!shortr.valid() && !shortr.next(f, ts), "too short for the header: invalid");
  can_batch::Reader cut(pkt, sizeof(pkt) - 3);
  int n = 0;
  while (cut.next(f, ts)) n++;
  expect(n == 2, "a record cut off by the packet's end is dropped, the ones before it kept");
  pkt[can_batch::kFixedLen] = 0x0F;  // length 15
  can_batch::Reader bad(pkt, sizeof(pkt));
  expect(!bad.next(f, ts), "a record with length over 8 stops the reader");
  memcpy(pkt, kGolden, sizeof(pkt));
  pkt[can_batch::kHeaderLen + 2] = 1;  // count 1 of 3
  can_batch::Reader one(pkt, sizeof(pkt));
  n = 0;
  while (one.next(f, ts)) n++;
  expect(n == 1, "the reader stops at count");
}

}  // namespace

int main() {
  testGolden();
  testCapacity();
  testMalformed();
  std::printf("\n%s (%d failures)\n", g_failures == 0 ? "ALL PASSED" : "SOME FAILED", g_failures);
  return g_failures == 0 ? 0 : 1;
}
