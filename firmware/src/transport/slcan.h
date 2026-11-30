// Project Cereb -- slcan (the Lawicel CAN-over-serial ASCII protocol) for wired CAN mode
// (docs/roadmap.md, CAN bus support, phase 1). The C3's USB can only be a serial port, not a
// gs_usb CAN adapter, so on the USB side Cereb speaks slcan: Linux's slcand turns the port into a
// SocketCAN interface (can0), and python-can talks to it directly.
//
// Deliberately dependency-free (no Arduino.h, no hardware access) so it is checked on the host by
// firmware/test/run_native.sh; the wired-mode loop that feeds it bytes and the CAN driver is
// elsewhere.
//
// Host -> Cereb, one command per line, ended by CR (LF accepted too):
//   Sn          bit rate, n = 0..8 (10k 20k 50k 100k 125k 250k 500k 800k 1M); only while closed
//   O / L / C   open the channel / open it listen-only / close it
//   tiiildd..   send a standard frame: 3 hex digits of ID, 1 digit of length 0-8, 2 hex per byte
//   Tiiiiiiiildd..  the same with an extended (8 hex digit, 29-bit) ID
//   riiil / Riiiiiiiil  a remote (RTR) frame, no data
//   F           status flags; V version; N serial number; Z0 / Z1 timestamps off / on
// Cereb -> host: CR for OK, BEL for an error; "z" / "Z" + CR after a frame is queued (Lawicel);
// "Fxx", "Vxxxx", "Nxxxx" + CR for the queries; and every received frame in the t/T/r/R format
// above, with 4 hex digits of milliseconds (0-59999) appended while timestamps are on.
// Classic CAN only: there is no CAN FD in slcan as Linux implements it.
#pragma once

#include <cstddef>
#include <cstdint>

#include "../motor/can_frame.h"

namespace slcan {

// Longest command: "T" + 8 ID + 1 length + 16 data = 26 characters. A received frame with a
// timestamp is 30 + CR; kMaxFrameText leaves room for it.
constexpr size_t kMaxLine = 32;
constexpr size_t kMaxFrameText = 32;

constexpr char kOk = '\r';
constexpr char kError = '\a';

enum class Cmd : uint8_t {
  kNone,       // empty line: no reply (slcand sends a few CRs to flush the line first)
  kInvalid,    // anything malformed or unknown: reply kError
  kBitrate,    // Sn: Command::bitrate (0 for a code that isn't 0-8)
  kOpen,       // O
  kListenOnly, // L
  kClose,      // C
  kTransmit,   // t T r R: Command::frame
  kStatus,     // F
  kVersion,    // V
  kSerial,     // N
  kTimestamp,  // Z0 / Z1: Command::timestamps
};

struct Command {
  Cmd cmd = Cmd::kNone;
  uint32_t bitrate = 0;
  bool timestamps = false;
  CanFrame frame;
};

// Parses one line, without its CR/LF.
Command parseLine(const char *line, size_t len);

// Writes `frame` in the t/T/r/R format, then the timestamp when with_timestamp, then CR, into
// out (at least kMaxFrameText bytes). Returns the number of characters written.
size_t formatFrame(const CanFrame &frame, bool with_timestamp, uint16_t timestamp_ms, char *out);

// Assembles bytes from the serial port into lines. push() returns true when a line is complete;
// line()/length() are valid until the next push(). A line longer than kMaxLine is kept as
// "overflowed" and parses as invalid, rather than being cut into two commands.
class LineReader {
 public:
  bool push(char c);
  const char *line() const { return buf_; }
  size_t length() const { return overflowed_ ? kMaxLine + 1 : len_; }

 private:
  char buf_[kMaxLine + 1] = {0};
  size_t len_ = 0;
  bool overflowed_ = false;
  bool done_ = false;  // the previous push() completed a line: start a new one
};

}  // namespace slcan
