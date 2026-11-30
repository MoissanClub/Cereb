"""Wireless CAN on the PC (docs/wireless-can.md, section 1): cereb-wireless-bridge gives each
wireless CAN node a PTY that speaks slcan, the way it gives a servo node a PTY that speaks
Feetech/Dynamixel. Attach it as a SocketCAN interface with
    sudo tools/slcan_up.sh /tmp/cereb/can-BBA8 can_left
or open it with python-can's slcan interface (slower: python-can reads a byte at a time).

The PTY speaks what a Cereb in wired CAN mode speaks (firmware/src/transport/slcan.h):
  Sn, O, L, C, F, V, N, Z0/Z1, frames t/T/r/R, and Cereb's "?" (counters as JSON).
Bit rate, open/close and timestamps go to the node as MSG_HUB_CAN_CONTROL requests, resent until
the node answers. Frames go in MSG_HUB_CAN_FRAMES batches: a batch is sent 0.3 ms after its
last frame (at most 1 ms after its first), so one control cycle's frames, written one by one by
kernel slcan, go together; or when it is full (docs/wireless-can.md, section 4).
"""
import json
import os
import pty
import select
import threading
import time
import tty

from cereb.hub_serial import (CAN_BATCH_FIXED_LEN, CAN_BATCH_MAX, CAN_RECORD_MAX, CAN_CTRL_CLOSE, CAN_CTRL_OPEN,
                              CAN_CTRL_QUERY, MSG_HUB_CAN_CONTROL, MSG_HUB_CAN_FRAMES,
                              can_record_len, decode_can_batch, decode_can_control_reply,
                              encode_can_batch, encode_can_control)

# slcan's S0-S8 (slcan.h) and the rates the node's CAN driver takes (can_bitrate.h).
SLCAN_BITRATES = [10000, 20000, 50000, 100000, 125000, 250000, 500000, 800000, 1000000]
SUPPORTED_BITRATES = {100000, 125000, 250000, 500000, 800000, 1000000}
OK, ERROR = b"\r", b"\a"
# PTY output not yet taken by the reader (slcand, or nobody): beyond this, new lines are dropped
# whole and counted, so a PTY nobody reads never blocks the Hub's reader thread.
MAX_PENDING_OUT = 16384
CONTROL_ATTEMPTS = 5
# A batch to the node goes DEFAULT_LINGER_MS after its last frame, at most MAX_WAIT_MS after its
# first (_send_at()): piper_sdk's five commands per cycle reach the PTY one by one, and sent as
# they came they made ~3.4 radio packets per cycle and lost 0.5% of them (docs/wireless-can.md).
DEFAULT_LINGER_MS = 0.3
MAX_WAIT_MS = 1.0
CONTROL_TIMEOUT_S = 0.1


def parse_frame(line: bytes):
    """(id, extended, rtr, data) for a t/T/r/R line, None for anything else or malformed."""
    kind = line[:1]
    if kind not in (b"t", b"T", b"r", b"R"):
        return None
    ext, rtr = kind in (b"T", b"R"), kind in (b"r", b"R")
    n = 8 if ext else 3
    try:
        can_id = int(line[1:1 + n], 16)
        dlc = int(line[1 + n:2 + n], 16)
        if dlc > 8 or len(line) < 2 + n or can_id > (0x1FFFFFFF if ext else 0x7FF):
            return None
        if rtr:
            return (can_id, ext, True, bytes(dlc)) if len(line) == 2 + n else None
        hexdata = line[2 + n:]
        if len(hexdata) != 2 * dlc:
            return None
        return can_id, ext, False, bytes.fromhex(hexdata.decode())
    except ValueError:
        return None


def format_frame(frame) -> bytes:
    """A frame from decode_can_batch() in slcan's format, with its timestamp when it has one."""
    can_id, ext, rtr, data, ts = frame
    kind = (b"R" if rtr else b"T") if ext else (b"r" if rtr else b"t")
    out = kind + (b"%08X" if ext else b"%03X") % can_id + b"%d" % len(data)
    if not rtr:
        out += data.hex().upper().encode()
    if ts is not None:
        out += b"%04X" % ts
    return out + b"\r"


class CanNodePort:
    """One PTY speaking slcan, bridged to one wireless CAN node. A thread serves the PTY; frames
    and control replies from the node arrive on HubLink's reader thread (on_hub())."""

    def __init__(self, link, node, args):
        self.link = link
        self.node = node
        self.index = node["node_index"]
        self.args = args
        self.master_fd, self.slave_fd = pty.openpty()
        tty.setraw(self.slave_fd)
        os.set_blocking(self.master_fd, False)
        self.slave_name = os.ttyname(self.slave_fd)
        self.link_path = None
        if getattr(args, "link_dir", None):
            os.makedirs(args.link_dir, exist_ok=True)
            self.link_path = os.path.join(args.link_dir, f"can-{node['mac'].replace(':', '')[-4:]}")
            if os.path.lexists(self.link_path):
                os.remove(self.link_path)
            os.symlink(self.slave_name, self.link_path)
        # The channel as slcan sees it; S and Z only while closed, as on a wired Cereb.
        self.bitrate = 0  # 0 = the node's saved can_bitrate
        self.listen_only = False
        self.timestamps = False
        self.is_open = False
        self.counts = {"frames_to_node": 0, "batches_to_node": 0, "frames_from_node": 0,
                       "batches_from_node": 0, "gaps_from_node": 0, "stale_from_node": 0,
                       "pty_dropped": 0, "rejected_closed": 0}
        self._seq_to_node = 0
        self._last_seq_from_node = None
        self._out = b""
        self._out_lock = threading.Lock()
        self._ctrl_lock = threading.Lock()
        self._ctrl_seq = 0
        self._ctrl_event = threading.Event()
        self._ctrl_reply = None
        # Batching (see _send_at()); adjustable while running (the bridge's "canlinger" command).
        self.linger_s = getattr(args, "can_linger_ms", DEFAULT_LINGER_MS) / 1000
        self.max_wait_s = MAX_WAIT_MS / 1000
        self._running = True
        link.register_can_handler(self.index, self.on_hub)
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    def summary(self):
        c = self.counts
        return (f"node {self.index} CAN {'open' if self.is_open else 'closed'}, linger "
                f"{self.linger_s * 1000:g} ms: to node {c['frames_to_node']} frames in {c['batches_to_node']} "
                f"batches; from node {c['frames_from_node']} in {c['batches_from_node']}, gaps "
                f"{c['gaps_from_node']}, stale {c['stale_from_node']}, PTY dropped {c['pty_dropped']}, "
                f"refused (closed) {c['rejected_closed']}")

    def describe(self):
        return (f"node_index={self.index}  mac={self.node['mac']}  CAN  -> {self.slave_name}"
                + (f"  ({self.link_path})" if self.link_path else "")
                + "  (slcan: sudo tools/slcan_up.sh PATH can0)")

    def close(self):
        self._running = False
        self.link.register_can_handler(self.index, None)
        self._thread.join(timeout=1.0)
        if self.link_path and os.path.islink(self.link_path):
            os.remove(self.link_path)
        os.close(self.master_fd)
        os.close(self.slave_fd)

    # --- node -> PTY (HubLink's reader thread) ---

    def on_hub(self, msg_type, payload):
        if msg_type == MSG_HUB_CAN_FRAMES:
            try:
                seq, frames = decode_can_batch(payload)
            except ValueError:
                return
            last = self._last_seq_from_node
            if last is not None:
                step = (seq - last) & 0xFFFF
                if step == 0 or step > 0xFFFF - 1000:  # a repeat or an older batch
                    self.counts["stale_from_node"] += 1
                    return
                if step < 1000:
                    self.counts["gaps_from_node"] += step - 1
            self._last_seq_from_node = seq
            self.counts["batches_from_node"] += 1
            self.counts["frames_from_node"] += len(frames)
            if self.is_open:
                self._write(b"".join(format_frame(f) for f in frames), len(frames))
        elif msg_type == MSG_HUB_CAN_CONTROL:
            reply = decode_can_control_reply(payload)
            if reply["seq"] == self._ctrl_seq:
                self._ctrl_reply = reply
                self._ctrl_event.set()

    def _write(self, data, frames=0):
        """Non-blocking: what the PTY won't take now waits in _out (flushed by _serve()); past
        MAX_PENDING_OUT, `data` is dropped whole."""
        with self._out_lock:
            if len(self._out) + len(data) > MAX_PENDING_OUT:
                self.counts["pty_dropped"] += frames
                data = b""
            buf = self._out + data
            try:
                n = os.write(self.master_fd, buf) if buf else 0
            except (BlockingIOError, OSError):
                n = 0
            self._out = buf[n:]

    # --- control requests ---

    def control(self, op, **kw):
        """Sends a MSG_HUB_CAN_CONTROL request until the node answers; the reply, or None."""
        with self._ctrl_lock:
            self._ctrl_seq = (self._ctrl_seq + 1) & 0xFF
            self._ctrl_event.clear()
            self._ctrl_reply = None
            request = encode_can_control(self._ctrl_seq, op, **kw)
            for _ in range(CONTROL_ATTEMPTS):
                self.link.send_frame(MSG_HUB_CAN_CONTROL, self.index, request)
                if self._ctrl_event.wait(CONTROL_TIMEOUT_S):
                    return self._ctrl_reply
            return None

    # --- PTY -> node ---

    def _send_batch(self, frames):
        if not frames:
            return
        self.link.send_frame(MSG_HUB_CAN_FRAMES, self.index, encode_can_batch(self._seq_to_node, frames))
        self._seq_to_node = (self._seq_to_node + 1) & 0xFFFF
        self.counts["batches_to_node"] += 1
        self.counts["frames_to_node"] += len(frames)

    def _command(self, line):
        """Reply bytes for one non-frame slcan line."""
        c = line[:1]
        if line == b"?":
            return self._counters()
        if c == b"S" and len(line) == 2 and line[1:2].isdigit() and int(line[1:2]) < len(SLCAN_BITRATES):
            rate = SLCAN_BITRATES[int(line[1:2])]
            if self.is_open or rate not in SUPPORTED_BITRATES:
                return ERROR
            self.bitrate = rate
            return OK
        if line in (b"O", b"L"):
            listen = line == b"L"
            reply = self.control(CAN_CTRL_OPEN, bitrate=self.bitrate, listen_only=listen,
                                 timestamps=self.timestamps)
            if not reply or not reply["ok"]:
                return ERROR
            self.is_open, self.listen_only = True, listen
            return OK
        if line == b"C":
            self.is_open = False  # first: frames still arriving aren't passed on
            self.control(CAN_CTRL_CLOSE)
            return OK
        if line in (b"Z0", b"Z1"):
            if self.is_open:
                return ERROR
            self.timestamps = line == b"Z1"
            return OK
        if line == b"F":
            return b"F00\r" if self.is_open else ERROR
        if line == b"V":
            return b"V0101\r"
        if line == b"N":
            return b"N" + self.node["mac"].replace(":", "")[-4:].upper().encode() + b"\r"
        return ERROR

    def _counters(self):
        node = self.control(CAN_CTRL_QUERY)
        out = {"open": self.is_open, "listen_only": self.listen_only, "bridge": dict(self.counts),
               "node": node}
        return b"?" + json.dumps(out, separators=(",", ":")).encode() + b"\r"

    def _read_available(self):
        """Everything the PTY holds now (b"" if nothing)."""
        data = b""
        while len(data) < 262144:
            try:
                chunk = os.read(self.master_fd, 65536)
            except (BlockingIOError, InterruptedError):
                break
            except OSError:  # EIO: nobody has the PTY open
                time.sleep(0.01)
                break
            if not chunk:
                break
            data += chunk
        return data

    def _serve(self):
        pending = b""
        batch, size, first, last = [], CAN_BATCH_FIXED_LEN, 0.0, 0.0
        while self._running:
            with self._out_lock:
                waiting_out = bool(self._out)
            timeout = 0.2
            if batch:  # wait for more of this cycle, up to the linger after the last frame
                timeout = max(0.0, self._send_at(first, last) - time.monotonic())
            try:
                readable, _, _ = select.select([self.master_fd], [self.master_fd] if waiting_out else [], [], timeout)
            except (OSError, ValueError):
                return
            if waiting_out:
                self._write(b"")
            if readable:
                lines = (pending + self._read_available()).replace(b"\n", b"\r").split(b"\r")
                pending = lines.pop()
                now = time.monotonic()
                replies = b""
                for line in lines:
                    if not line:
                        continue
                    frame = parse_frame(line)
                    if frame is None:
                        if line[:1] in (b"t", b"T", b"r", b"R"):
                            replies += ERROR
                            continue
                        self._send_batch(batch)  # a command applies after the frames before it
                        batch, size = [], CAN_BATCH_FIXED_LEN
                        self._write(replies + self._command(line))
                        replies = b""
                        continue
                    if not self.is_open or self.listen_only:
                        self.counts["rejected_closed"] += 1
                        replies += ERROR
                        continue
                    rec = can_record_len(frame)
                    if size + rec > CAN_BATCH_MAX:
                        self._send_batch(batch)
                        batch, size = [], CAN_BATCH_FIXED_LEN
                    if not batch:
                        first = now
                    batch.append(frame)
                    size += rec
                    last = now
                    replies += b"Z\r" if frame[1] else b"z\r"
                if replies:
                    self._write(replies)
            if batch and (time.monotonic() >= self._send_at(first, last) or size + CAN_RECORD_MAX > CAN_BATCH_MAX):
                self._send_batch(batch)
                batch, size = [], CAN_BATCH_FIXED_LEN

    def _send_at(self, first, last):
        """When the batch goes: `linger_s` after its last frame (more of the same control cycle
        may follow: kernel slcan writes each frame as the program sends it), at most
        `max_wait_s` after its first. linger_s 0: as soon as the PTY is drained."""
        return min(last + self.linger_s, first + self.max_wait_s)
