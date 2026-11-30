"""A Cereb in wired CAN mode, spoken to in slcan directly over pyserial, for the hardware tests
here (test_can_slcan.py). No slcand or python-can needed, so it runs on Linux, macOS and Windows.

The board must already be in Run Mode with Motor bus CAN and Mode Wired (dashboard, Save & Reboot);
firmware/src/transport/slcan_bridge.h has the commands, including Cereb's own "?" (counters).
"""

import json
import queue
import re
import threading
import time

import serial

OK, BEL = b"\r", b"\a"
SLCAN_CODE = {100000: "3", 125000: "4", 250000: "5", 500000: "6", 800000: "7", 1000000: "8"}


def frame_text(can_id, data=b"", extended=False, rtr=False, dlc=None):
    kind = ("R" if rtr else "T") if extended else ("r" if rtr else "t")
    n = len(data) if dlc is None else dlc
    return f"{kind}{can_id:0{8 if extended else 3}X}{n:X}" + ("" if rtr else data.hex().upper())


def parse_frame(line):
    """(id, data, extended, rtr, dlc, timestamp or None) from a received t/T/r/R line."""
    kind = line[0]
    extended, rtr = kind in "TR", kind in "rR"
    k = 9 if extended else 4
    can_id, dlc = int(line[1:k], 16), int(line[k], 16)
    data = b"" if rtr else bytes.fromhex(line[k + 1:k + 1 + 2 * dlc])
    rest = line[k + 1 + (0 if rtr else 2 * dlc):]
    return can_id, data, extended, rtr, dlc, int(rest, 16) if rest else None


class SlcanBoard:
    """Reads in a thread: frames go to `frames` as (host receive time, frame tuple), everything
    else (OK, BEL, replies) to `replies`. Transmit acknowledgements ("z"/"Z") are only counted."""

    def __init__(self, port):
        self.port = port
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = 115200  # native USB: ignored
        self.ser.timeout = 0.05
        # DTR/RTS left as the port opens them (both high): setting them low first passes through
        # DTR low + RTS high, the C3/C5's USB reset, which also wiped the counters `?` reports.
        self.ser.open()
        self.frames = queue.Queue()
        self.replies = queue.Queue()
        self.acks = self.errors = 0
        self.write_lock = threading.Lock()
        self.stop = threading.Event()
        self._wait_for_boot()
        self.thread = threading.Thread(target=self._reader, daemon=True)
        self.thread.start()
        self.write(b"\r\r\r")  # as slcand does: end whatever half line is pending
        time.sleep(0.1)
        self.drain_replies()

    def _wait_for_boot(self, timeout=12.0):
        """A board that was just reset (flashed, settings saved, or a port opened with DTR/RTS
        low) answers slcan ~3-5 s later, after its boot log. Ask for the version until it
        does; a board already running answers at once."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.ser.write(b"\rV\r")
            end = time.monotonic() + 0.5
            buf = b""
            while time.monotonic() < end:
                buf += self.ser.read(4096)
                if re.search(rb"V[0-9A-F]{4}\r", buf):
                    time.sleep(0.1)
                    self.ser.reset_input_buffer()
                    return
        raise RuntimeError(f"{self.port}: no slcan reply within {timeout:.0f} s -- is it in wired CAN mode?")

    def _reader(self):
        line = bytearray()
        while not self.stop.is_set():
            for b in self.ser.read(self.ser.in_waiting or 1):
                if b == 0x07:
                    self.errors += 1
                    self.replies.put("\a")
                elif b == 0x0D:
                    text = line.decode(errors="replace")
                    line.clear()
                    if text[:1] in ("t", "T", "r", "R"):
                        try:
                            self.frames.put((time.perf_counter(), parse_frame(text)))
                        except (ValueError, IndexError):
                            self.replies.put(text)  # a log line that happens to start with t
                    elif text in ("z", "Z"):
                        self.acks += 1
                    else:
                        self.replies.put(text)
                elif b != 0x0A:
                    line.append(b)

    def write(self, data):
        with self.write_lock:
            self.ser.write(data)

    def drain_replies(self):
        while not self.replies.empty():
            self.replies.get_nowait()

    def drain_frames(self):
        out = []
        while not self.frames.empty():
            out.append(self.frames.get_nowait())
        return out

    def command(self, text, timeout=1.0):
        """Sends one command; returns its reply: "" for OK, "\\a" for an error, else the text."""
        self.drain_replies()
        self.write(text.encode() + b"\r")
        try:
            return self.replies.get(timeout=timeout)
        except queue.Empty:
            raise RuntimeError(f"{self.port}: no reply to {text!r} -- is it in wired CAN mode?")

    def counters(self):
        r = self.command("?")
        if not r.startswith("?{"):
            raise RuntimeError(f"{self.port}: '?' replied {r!r} -- older firmware?")
        return json.loads(r[1:])

    def open(self, bitrate=1000000, listen_only=False):
        self.command("C")
        if self.command("S" + SLCAN_CODE[bitrate]) != "":
            raise RuntimeError(f"{self.port}: bit rate {bitrate} refused")
        if self.command("L" if listen_only else "O") != "":
            raise RuntimeError(f"{self.port}: open refused")

    def send(self, can_id, data=b"", extended=False, rtr=False, dlc=None):
        self.write(frame_text(can_id, data, extended, rtr, dlc).encode() + b"\r")

    def close(self, close_channel=True):
        if close_channel:
            try:
                self.command("C")
            except RuntimeError:
                pass
        self.stop.set()
        self.thread.join(timeout=1)
        self.ser.close()
