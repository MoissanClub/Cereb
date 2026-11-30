#include "slcan.h"

#include "../motor/can_bitrate.h"

namespace slcan {

namespace {

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// Reads `digits` hex characters at `p` into out. False on any non-hex character.
bool parseHex(const char *p, size_t digits, uint32_t &out) {
  out = 0;
  for (size_t i = 0; i < digits; i++) {
    int v = hexValue(p[i]);
    if (v < 0) return false;
    out = out << 4 | static_cast<uint32_t>(v);
  }
  return true;
}

const char kHex[] = "0123456789ABCDEF";

char *putHex(char *p, uint32_t value, size_t digits) {
  for (size_t i = digits; i-- > 0;) {
    p[i] = kHex[value & 0xF];
    value >>= 4;
  }
  return p + digits;
}

Command parseFrame(const char *line, size_t len) {
  Command bad;
  bad.cmd = Cmd::kInvalid;
  char kind = line[0];
  bool extended = kind == 'T' || kind == 'R';
  bool rtr = kind == 'r' || kind == 'R';
  size_t id_digits = extended ? 8 : 3;
  if (len < 1 + id_digits + 1) return bad;

  uint32_t id, dlc;
  if (!parseHex(line + 1, id_digits, id) || id > (extended ? 0x1FFFFFFFu : 0x7FFu)) return bad;
  if (!parseHex(line + 1 + id_digits, 1, dlc) || dlc > 8) return bad;
  size_t data_digits = rtr ? 0 : dlc * 2;
  if (len != 1 + id_digits + 1 + data_digits) return bad;

  Command c;
  c.cmd = Cmd::kTransmit;
  c.frame.id = id;
  c.frame.extended = extended;
  c.frame.rtr = rtr;
  c.frame.len = static_cast<uint8_t>(dlc);
  for (size_t i = 0; i < data_digits / 2; i++) {
    uint32_t byte;
    if (!parseHex(line + 1 + id_digits + 1 + 2 * i, 2, byte)) return bad;
    c.frame.data[i] = static_cast<uint8_t>(byte);
  }
  return c;
}

}  // namespace

Command parseLine(const char *line, size_t len) {
  Command c;
  if (len == 0) return c;  // kNone
  c.cmd = Cmd::kInvalid;
  if (len > kMaxLine) return c;
  switch (line[0]) {
    case 't': case 'T': case 'r': case 'R':
      return parseFrame(line, len);
    case 'S':
      if (len == 2) {
        c.bitrate = can_bitrate::fromSlcanCode(line[1]);
        if (c.bitrate) c.cmd = Cmd::kBitrate;
      }
      return c;
    case 'Z':
      if (len == 2 && (line[1] == '0' || line[1] == '1')) {
        c.cmd = Cmd::kTimestamp;
        c.timestamps = line[1] == '1';
      }
      return c;
    case 'O': if (len == 1) c.cmd = Cmd::kOpen; return c;
    case 'L': if (len == 1) c.cmd = Cmd::kListenOnly; return c;
    case 'C': if (len == 1) c.cmd = Cmd::kClose; return c;
    case 'F': if (len == 1) c.cmd = Cmd::kStatus; return c;
    case 'V': if (len == 1) c.cmd = Cmd::kVersion; return c;
    case 'N': if (len == 1) c.cmd = Cmd::kSerial; return c;
    default:
      return c;
  }
}

size_t formatFrame(const CanFrame &frame, bool with_timestamp, uint16_t timestamp_ms, char *out) {
  char *p = out;
  *p++ = frame.extended ? (frame.rtr ? 'R' : 'T') : (frame.rtr ? 'r' : 't');
  p = putHex(p, frame.id & (frame.extended ? 0x1FFFFFFFu : 0x7FFu), frame.extended ? 8 : 3);
  uint8_t len = frame.len > 8 ? 8 : frame.len;
  *p++ = kHex[len];
  if (!frame.rtr)
    for (uint8_t i = 0; i < len; i++) p = putHex(p, frame.data[i], 2);
  if (with_timestamp) p = putHex(p, timestamp_ms % 60000, 4);
  *p++ = '\r';
  return static_cast<size_t>(p - out);
}

bool LineReader::push(char c) {
  if (done_) {
    len_ = 0;
    overflowed_ = false;
    done_ = false;
  }
  if (c == '\r' || c == '\n') {
    buf_[len_] = '\0';
    done_ = true;
    return true;
  }
  if (len_ < kMaxLine) {
    buf_[len_++] = c;
  } else {
    overflowed_ = true;
  }
  return false;
}

}  // namespace slcan
