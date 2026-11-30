// Native (host-compiled, no Arduino/ESP32 toolchain, no real hardware) test of
// firmware/src/motor/can_bitrate.h -- the supported CAN bit rates and slcan's "Sn" codes -- and
// firmware/src/transport/slcan.{h,cpp}, the slcan line reader, command parser and frame
// formatter (docs/roadmap.md, CAN bus support). The TWAI driver itself needs a board: the
// dashboard's CAN self-test (motor/can_check.h) covers that.
//
// Build and run: firmware/test/run_native.sh.

#include <cstdio>
#include <cstring>
#include <string>

#include "can_bitrate.h"
#include "slcan.h"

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

void testSupported() {
  expect(can_bitrate::isSupported(1000000), "1 Mbit/s is supported");
  expect(can_bitrate::isSupported(500000), "500 kbit/s is supported");
  expect(can_bitrate::isSupported(125000), "125 kbit/s is supported");
  expect(!can_bitrate::isSupported(0), "0 is not a bit rate");
  expect(!can_bitrate::isSupported(50000), "50 kbit/s is not supported");
  expect(!can_bitrate::isSupported(2000000), "2 Mbit/s (a CAN FD data rate) is not supported");
  expect(can_bitrate::kSupportedCount == 6, "six supported rates");
  bool ascending = true;
  for (size_t i = 1; i < can_bitrate::kSupportedCount; i++)
    ascending = ascending && can_bitrate::kSupported[i - 1] < can_bitrate::kSupported[i];
  expect(ascending, "supported rates are listed lowest first (can_check.cpp walks them backwards)");
}

void testSlcanCodes() {
  // The slcan (Lawicel) table: S0 10k ... S8 1M.
  const uint32_t expected[] = {10000, 20000, 50000, 100000, 125000, 250000, 500000, 800000, 1000000};
  bool all = true;
  for (char c = '0'; c <= '8'; c++) all = all && can_bitrate::fromSlcanCode(c) == expected[c - '0'];
  expect(all, "S0..S8 map to 10k, 20k, 50k, 100k, 125k, 250k, 500k, 800k, 1M");
  expect(can_bitrate::fromSlcanCode('9') == 0, "S9 is not a code");
  expect(can_bitrate::fromSlcanCode('a') == 0, "Sa is not a code");
  expect(can_bitrate::fromSlcanCode('/') == 0, "the character before '0' is not a code");
  bool every_supported_has_code = true;
  for (size_t i = 0; i < can_bitrate::kSupportedCount; i++) {
    bool found = false;
    for (char c = '0'; c <= '8'; c++) found = found || can_bitrate::fromSlcanCode(c) == can_bitrate::kSupported[i];
    every_supported_has_code = every_supported_has_code && found;
  }
  expect(every_supported_has_code, "every supported rate has an slcan code");
}

slcan::Command parse(const char *line) { return slcan::parseLine(line, std::strlen(line)); }

std::string format(const CanFrame &f, bool ts = false, uint16_t ms = 0) {
  char out[slcan::kMaxFrameText];
  size_t n = slcan::formatFrame(f, ts, ms, out);
  return std::string(out, n);
}

bool sameFrame(const CanFrame &a, const CanFrame &b) {
  return a.id == b.id && a.extended == b.extended && a.rtr == b.rtr && a.len == b.len &&
         (a.rtr || std::memcmp(a.data, b.data, a.len) == 0);
}

void testSlcanParse() {
  slcan::Command c = parse("t1232AABB");
  expect(c.cmd == slcan::Cmd::kTransmit && c.frame.id == 0x123 && !c.frame.extended && !c.frame.rtr &&
             c.frame.len == 2 && c.frame.data[0] == 0xAA && c.frame.data[1] == 0xBB,
         "t1232AABB: standard frame 0x123, 2 bytes AA BB");
  c = parse("T1ABCDEF08000102030405060F");
  expect(c.cmd == slcan::Cmd::kTransmit && c.frame.id == 0x1ABCDEF0 && c.frame.extended && c.frame.len == 8 &&
             c.frame.data[0] == 0x00 && c.frame.data[7] == 0x0F,
         "T...8: extended frame, 8 bytes");
  c = parse("t7ff0");
  expect(c.cmd == slcan::Cmd::kTransmit && c.frame.id == 0x7FF && c.frame.len == 0, "t7ff0: lower-case hex, empty frame");
  c = parse("r1004");
  expect(c.cmd == slcan::Cmd::kTransmit && c.frame.rtr && !c.frame.extended && c.frame.len == 4, "r1004: standard RTR asking for 4 bytes");
  c = parse("R000000018");
  expect(c.cmd == slcan::Cmd::kTransmit && c.frame.rtr && c.frame.extended && c.frame.id == 1 && c.frame.len == 8,
         "R000000018: extended RTR");

  expect(parse("t800").cmd == slcan::Cmd::kInvalid, "standard ID above 0x7FF is refused");
  expect(parse("T200000000").cmd == slcan::Cmd::kInvalid, "extended ID above 0x1FFFFFFF is refused");
  expect(parse("t1239").cmd == slcan::Cmd::kInvalid, "length 9 is refused");
  expect(parse("t1232AA").cmd == slcan::Cmd::kInvalid, "too few data digits are refused");
  expect(parse("t1232AABBCC").cmd == slcan::Cmd::kInvalid, "too many data digits are refused");
  expect(parse("t1231GG").cmd == slcan::Cmd::kInvalid, "non-hex data is refused");
  expect(parse("t12").cmd == slcan::Cmd::kInvalid, "a truncated frame is refused");
  expect(parse("r10040011").cmd == slcan::Cmd::kInvalid, "an RTR frame with data is refused");

  c = parse("S8");
  expect(c.cmd == slcan::Cmd::kBitrate && c.bitrate == 1000000, "S8 = 1 Mbit/s");
  c = parse("S4");
  expect(c.cmd == slcan::Cmd::kBitrate && c.bitrate == 125000, "S4 = 125 kbit/s");
  expect(parse("S9").cmd == slcan::Cmd::kInvalid, "S9 is refused");
  expect(parse("S").cmd == slcan::Cmd::kInvalid, "S with no code is refused");
  expect(parse("O").cmd == slcan::Cmd::kOpen && parse("L").cmd == slcan::Cmd::kListenOnly &&
             parse("C").cmd == slcan::Cmd::kClose,
         "O, L, C");
  expect(parse("F").cmd == slcan::Cmd::kStatus && parse("V").cmd == slcan::Cmd::kVersion &&
             parse("N").cmd == slcan::Cmd::kSerial,
         "F, V, N");
  expect(parse("Z1").cmd == slcan::Cmd::kTimestamp && parse("Z1").timestamps && !parse("Z0").timestamps,
         "Z1 / Z0 timestamps on / off");
  expect(parse("Z2").cmd == slcan::Cmd::kInvalid, "Z2 is refused");
  expect(parse("Ox").cmd == slcan::Cmd::kInvalid, "O with trailing text is refused");
  expect(parse("x").cmd == slcan::Cmd::kInvalid, "an unknown command is refused");
  expect(parse("").cmd == slcan::Cmd::kNone, "an empty line is no command (no reply)");
}

void testSlcanFormat() {
  CanFrame f;
  f.id = 0x123;
  f.len = 2;
  f.data[0] = 0xAA;
  f.data[1] = 0x0B;
  expect(format(f) == "t1232AA0B\r", "standard frame formats as t1232AA0B CR (upper-case hex)");
  expect(format(f, true, 1234) == "t1232AA0B04D2\r", "with timestamp 1234 ms: ...04D2");
  expect(format(f, true, 60001) == "t1232AA0B0001\r", "timestamps wrap at 60000 ms");
  CanFrame e;
  e.id = 0x1ABCDEF0;
  e.extended = true;
  e.len = 0;
  expect(format(e) == "T1ABCDEF00\r", "extended empty frame");
  CanFrame r;
  r.id = 0x7FF;
  r.rtr = true;
  r.len = 8;
  expect(format(r) == "r7FF8\r", "standard RTR: no data digits");
  CanFrame full;
  full.id = 0x1FFFFFFF;
  full.extended = true;
  full.len = 8;
  for (int i = 0; i < 8; i++) full.data[i] = 0xFF;
  std::string longest = format(full, true, 59999);
  expect(longest.size() <= slcan::kMaxFrameText, "the longest frame with a timestamp fits kMaxFrameText");

  // Round trip: everything formatted parses back to the same frame.
  bool all = true;
  for (int n = 0; n < 200; n++) {
    CanFrame a;
    a.extended = n % 2;
    a.rtr = n % 7 == 0;
    a.id = a.extended ? (0x1FFFFFFFu - n * 104729u) & 0x1FFFFFFF : (n * 37u) & 0x7FF;
    a.len = n % 9;
    for (int i = 0; i < 8; i++) a.data[i] = static_cast<uint8_t>(n * 31 + i * 17);
    std::string text = format(a);
    slcan::Command c = slcan::parseLine(text.data(), text.size() - 1);  // without the CR
    all = all && c.cmd == slcan::Cmd::kTransmit && sameFrame(a, c.frame);
  }
  expect(all, "200 frames (standard, extended, RTR, 0-8 bytes) survive format -> parse");
}

void testLineReader() {
  slcan::LineReader r;
  const char *input = "\r\rS8\rO\r";
  std::string lines;
  for (const char *p = input; *p; p++)
    if (r.push(*p)) lines += std::string("[") + std::string(r.line(), r.length()) + "]";
  expect(lines == "[][][S8][O]", "slcand's start-up \"\\r\\rS8\\rO\\r\" splits into two empty lines, S8, O");

  slcan::LineReader crlf;
  lines.clear();
  for (const char *p = "C\r\nV\n"; *p; p++)
    if (crlf.push(*p)) lines += std::string("[") + std::string(crlf.line(), crlf.length()) + "]";
  expect(lines == "[C][][V]", "CR LF ends a line (LF then ends an empty one) and LF alone ends one");

  slcan::LineReader longline;
  bool done = false;
  for (int i = 0; i < 40; i++) done = longline.push('t');
  done = longline.push('\r');
  expect(done && longline.length() > slcan::kMaxLine &&
             slcan::parseLine(longline.line(), longline.length()).cmd == slcan::Cmd::kInvalid,
         "a line longer than kMaxLine is one invalid command, not two");
  bool next = false;
  for (const char *p = "O\r"; *p; p++) next = longline.push(*p);
  expect(next && longline.length() == 1 && longline.line()[0] == 'O', "the line after an overflow reads normally");
}

}  // namespace

int main() {
  testSupported();
  testSlcanCodes();
  testSlcanParse();
  testSlcanFormat();
  testLineReader();
  std::printf("\n%s (%d failures)\n", g_failures == 0 ? "ALL PASSED" : "SOME FAILED", g_failures);
  return g_failures == 0 ? 0 : 1;
}
