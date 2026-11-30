#!/usr/bin/env python3
"""Transparent serial-port bridge for Project Cereb's wireless mode (docs/architecture.md §6.5),
so lerobot's existing motor-bus code (FeetechMotorsBus/DynamixelMotorsBus, lerobot-calibrate,
lerobot-teleoperate, etc.) can talk to wireless-mode Nodes through a Hub without any lerobot
code changes.

Why this is needed: lerobot's PortHandler/MotorsBus code opens a plain serial port and writes
raw Feetech/Dynamixel protocol bytes directly to it -- that's exactly what wired mode is (a
transparent USB<->motor-bus byte relay), but wireless mode's PC<->Hub link speaks a framed
protocol instead (serial_framing.h / hub_serial.py: magic bytes, msg_type, node_index,
length-prefixed payload, checksum). That framing is structurally required, not incidental --
USB-CDC is a byte *stream* with no message boundaries, while ESP-NOW is *packet*-based, so
something has to mark "this is one complete request" when crossing from one to the other.

This script is that something. For every node registered with the Hub it opens a
pseudo-terminal (PTY) that looks like a plain serial port to any program that opens it, and
translates each instruction packet written to it into a MSG_HUB_RAW_RELAY request/response
round trip through the Hub to that node. One process serves all nodes over the Hub's single
USB serial port (the C3 can only expose one, docs/architecture.md §3.4), so e.g. a leader and a
follower arm work at the same time.

Usage:
    cereb-wireless-bridge [--hub-port PORT|MAC] [--node-index N ...]

It prints one line per node, e.g.:
    [bridge] node_index=0  mac=B0:A6:04:06:65:E0  arm=SO101_ARM  role=LEADER    -> /dev/pts/4  (/tmp/cereb/leader-65E0)
    [bridge] node_index=1  mac=B0:A6:04:06:EE:BC  arm=SO101_ARM  role=FOLLOWER  -> /dev/pts/5  (/tmp/cereb/follower-EEBC)

Point lerobot at either path. The /tmp/cereb/<role>-<last 4 MAC digits> symlinks stay the same
across bridge restarts, unlike /dev/pts/N:
    lerobot-teleoperate --teleop.type=so101_leader --teleop.port=/tmp/cereb/leader-65E0 ... \\
                        --robot.type=so101_follower --robot.port=/tmp/cereb/follower-EEBC ...

By default every registered node is bridged, including nodes that register after the bridge
starts (the Hub's node list is re-polled every few seconds). --node-index limits it to the
given indices.
"""
import argparse
import collections
import os
import pty
import select
import signal
import stat
import sys
import threading
import time

import serial

from cereb.ports import HUB_PORT_HELP, resolve_hub_port

from cereb.hub_serial import MAX_READ_SUBSCRIPTIONS, MSG_HUB_READ_PUBLISH, MSG_HUB_READ_SUBSCRIBE, \
    decode_read_publish, encode_read_subscribe
from cereb.hub_serial import FRAME_MSG_PC_IMPAIR_REPLY, FRAME_MSG_PC_IMPAIR_SET, decode_impair, \
    describe_impair, encode_impair, parse_impair_spec
from cereb.hub_serial import DEVICE_CAN_BUS, MSG_HUB_CAN_CONTROL, MSG_HUB_CAN_FRAMES
from cereb.wireless_can import CanNodePort
from cereb.hub_serial import HOST_SERIAL_BAUD, FRAME_MSG_PC_HUB_INFO_QUERY, FRAME_MSG_PC_HUB_INFO_REPLY, \
    check_hub_mode, decode_hub_info_reply, describe_hub, FRAME_MSG_PC_NODE_LIST_QUERY, FRAME_MSG_PC_NODE_LIST_REPLY, \
    MAX_RAW_RELAY_PAYLOAD, MSG_HUB_RAW_RELAY, NODE_INDEX_NONE, RELAY_ERR_NAMES, \
    RELAY_ERR_UNREACHABLE, RELAY_OK, ROLE_NAMES, \
    FrameDecoder, decode_node_list_reply, decode_raw_relay_response, describe_node, encode_frame, \
    encode_raw_relay_request

NODE_POLL_INTERVAL_S = 5.0
SUMMARY_INTERVAL_S = 60.0


def split_packets(buf):
    """Splits bytes read from a PTY into individual motor-bus instruction packets. Returns
    (packets, leftover): leftover is an incomplete trailing packet to prepend to the next read.

    The SDK normally writes one packet per transaction, but if a relay is slow it times out and
    writes the next request while the bridge is still busy. Several requests then arrive in a
    single PTY read. Relaying them glued together breaks both the node (one bus write with
    several instructions) and the 241-byte relay cap (this used to crash the bridge with
    "406B exceeds the 242B raw-relay cap"). Recognizes Feetech STS / Dynamixel 1.0
    (FF FF ID LEN ...) and Dynamixel 2.0 (FF FF FD 00 ID LEN_L LEN_H ...). Bytes before a header
    are dropped as noise."""
    packets = []
    i = 0
    while True:
        start = buf.find(b"\xff\xff", i)
        if start == -1:
            return packets, b""
        if len(buf) - start < 4:
            return packets, buf[start:]
        if buf[start + 2] == 0xFD and len(buf) - start >= 4 and buf[start + 3] == 0x00:
            if len(buf) - start < 7:
                return packets, buf[start:]
            total = 7 + (buf[start + 5] | (buf[start + 6] << 8))  # Dynamixel 2.0
        elif buf[start + 2] == 0xFF:
            i = start + 1  # FF FF FF: realign on the next byte
            continue
        else:
            total = 4 + buf[start + 3]  # Feetech STS / Dynamixel 1.0
        if len(buf) - start < total:
            return packets, buf[start:]
        packets.append(buf[start:start + total])
        i = start + total


def expects_reply(request):
    """False for broadcast (ID 0xFE) instructions no servo answers (sync_write, broadcast write,
    action...). Mirrors node_mode.cpp's expectsReply(): the node answers these immediately with
    an empty reply, and the motor SDK expects none."""
    if len(request) >= 8 and request[2] == 0xFD and request[3] == 0x00:
        servo_id, instr = request[4], request[7]  # Dynamixel 2.0
    elif len(request) >= 5:
        servo_id, instr = request[2], request[4]  # Feetech STS / Dynamixel 1.0
    else:
        return True
    return servo_id != 0xFE or instr in (0x01, 0x82, 0x8A, 0x92)


def is_read_like(request):
    """True for instructions that only read (ping, read, sync/fast-sync/bulk read). Only these
    are safe to retry: resending a write to a servo still busy committing the previous EEPROM
    write restarts that commit and delays every reply after it."""
    if len(request) >= 8 and request[2] == 0xFD and request[3] == 0x00:
        instr = request[7]  # Dynamixel 2.0
    elif len(request) >= 5:
        instr = request[4]  # Feetech STS / Dynamixel 1.0
    else:
        return False
    return instr in (0x01, 0x02, 0x82, 0x8A, 0x92)


def replaceable_write_key(request):
    """(protocol, instruction, start address) of a write to the broadcast servo ID (0xFE: a
    broadcast write 0x03 or sync_write 0x83) -- the kind a newer one makes obsolete when it is
    repeated as a stream -- else None. Mirrors firmware motor/servo_packet_kind.h."""
    if len(request) >= 10 and request[2] == 0xFD and request[3] == 0x00:  # Dynamixel 2.0
        if request[4] == 0xFE and request[7] in (0x03, 0x83):
            return (2, request[7], request[8] | request[9] << 8)
        return None
    if len(request) >= 7 and request[2] == 0xFE and request[4] in (0x03, 0x83):  # Feetech / DXL 1.0
        return (1, request[4], request[5])
    return None


def replying_servo_count(request):
    """How many servos answer `request`, one after another: the IDs in a sync, fast-sync or bulk
    read, 16 for a broadcast ping (unknown, so a LEAP Hand's worth), otherwise 1."""
    if len(request) >= 8 and request[2] == 0xFD and request[3] == 0x00:  # Dynamixel 2.0
        servo_id, instr = request[4], request[7]
        params = (request[5] | request[6] << 8) - 3  # length counts instruction + CRC(2)
        if instr in (0x82, 0x8A):
            return max(1, params - 4)  # address(2) + data length(2), then one byte per ID
        if instr == 0x92:
            return max(1, params // 5)  # per servo: ID + address(2) + length(2)
    elif len(request) >= 5:  # Feetech STS / Dynamixel 1.0
        servo_id, instr = request[2], request[4]
        params = request[3] - 2  # length counts instruction + checksum
        if instr == 0x82:
            return max(1, params - 2)  # address + data length, then one byte per ID
        if instr == 0x92:
            return max(1, (params - 1) // 3)  # 0x00, then per servo: length + ID + address
    else:
        return 1
    return 16 if servo_id == 0xFE and instr == 0x01 else 1


class HubLink:
    """Owns the Hub's serial port. One reader thread decodes every incoming frame and hands
    each response to whoever is waiting for it: relay responses by (node_index, sequence
    number), node-list replies to query_nodes(). Any number of threads may relay at once."""

    def __init__(self, port, verbose=False, baud=HOST_SERIAL_BAUD, hub_log=False):
        self._verbose = verbose
        self._hub_log = hub_log
        # Per node: relays, retried, slow (answered by an earlier attempt's late response),
        # lost (a response that never arrived), failed (no response on any attempt: the motor
        # SDK sees an error). See summary().
        self.stats = collections.defaultdict(collections.Counter)
        # timeout bounds read(1) in the reader thread, so it notices close() promptly.
        self._ser = serial.Serial(port, baud, timeout=0.05)
        self._ser.reset_input_buffer()
        self._decoder = FrameDecoder()
        self._write_lock = threading.Lock()
        self._lock = threading.Lock()
        self._next_seq = 0
        self._waiters = {}  # (node_index, seq) -> [threading.Event, reply-or-None]
        # Every attempt sent in the last few seconds: (node_index, seq) -> send time. An attempt
        # still unanswered after 2s is counted as lost (see _count_lost()). On the bench, most
        # retries turned out to be slow responses (15-25ms) rather than lost ones.
        self._sent_at = {}
        self._last_prune = time.monotonic()
        self._node_list_event = threading.Event()
        self._node_list = None
        # Set when the Hub answers "no such node" (its node list changed, e.g. it rebooted): the
        # main loop re-reads the node list at once instead of at the next 5 s poll.
        self.node_list_stale = threading.Event()
        self._hub_info_event = threading.Event()
        self._hub_info = None
        self._impair_event = threading.Event()
        self._impair = None
        self.served_age_ms = collections.defaultdict(list)  # per node, this summary window
        # Read subscriptions: (node_index, sub_id) -> (data, received monotonic, seq)
        self._published = {}
        self._pub_seq = {}
        self._can_handlers = {}  # node_index -> CanNodePort.on_hub (wireless CAN)
        self._running = True
        self._reader = threading.Thread(target=self._read_loop, daemon=True)
        self._reader.start()

    def close(self):
        self._running = False
        self._reader.join(timeout=1.0)
        self._ser.close()

    def _write(self, frame):
        with self._write_lock:
            self._ser.write(frame)
            self._ser.flush()

    def send_frame(self, msg_type, node_index, payload):
        """One framed message to the Hub, no reply awaited (wireless CAN)."""
        self._write(encode_frame(msg_type, node_index, payload))

    def register_can_handler(self, node_index, handler):
        """handler(msg_type, payload) gets the node's MSG_HUB_CAN_FRAMES / _CONTROL frames, on
        the reader thread; None removes it."""
        if handler is None:
            self._can_handlers.pop(node_index, None)
        else:
            self._can_handlers[node_index] = handler

    def _read_loop(self):
        while self._running:
            try:
                chunk = self._ser.read(1)
                if chunk and self._ser.in_waiting:
                    chunk += self._ser.read(self._ser.in_waiting)
            except (serial.SerialException, OSError, TypeError):
                if self._running:
                    print("[bridge] Hub serial port error -- exiting", file=sys.stderr)
                    os._exit(1)
                return
            if not chunk:
                continue
            frames = self._decoder.feed(chunk)
            for line in self._decoder.pop_text_lines():
                if self._hub_log:
                    print(f"[hub] {line}", flush=True)
            for msg_type, node_index, payload in frames:
                if msg_type == MSG_HUB_RAW_RELAY:
                    result = decode_raw_relay_response(payload)
                    key = (node_index, result["seq"])
                    with self._lock:
                        waiter = self._waiters.get(key)
                        sent_at = self._sent_at.pop(key, None)
                    if waiter is not None:
                        waiter[1] = result
                        waiter[0].set()
                    elif sent_at is not None and self._verbose:
                        # The request was already answered by another attempt (or gave up).
                        print(f"[bridge] node {node_index}: extra response "
                              f"{(time.monotonic() - sent_at) * 1e3:.0f}ms after its attempt",
                              file=sys.stderr)
                elif msg_type == MSG_HUB_READ_PUBLISH:
                    pub = decode_read_publish(payload)
                    key = (node_index, pub["sub_id"])
                    last = self._pub_seq.get(key)
                    if last is not None:
                        gap = (pub["seq"] - last) & 0x3F
                        if gap > 1:
                            self.stats[node_index]["pub_missed"] += gap - 1
                    self._pub_seq[key] = pub["seq"]
                    self._published[key] = (pub["data"], time.monotonic(), pub["seq"])
                    self.stats[node_index]["published"] += 1
                elif msg_type in (MSG_HUB_CAN_FRAMES, MSG_HUB_CAN_CONTROL):
                    handler = self._can_handlers.get(node_index)
                    if handler is not None:
                        handler(msg_type, payload)
                elif msg_type == FRAME_MSG_PC_IMPAIR_REPLY:
                    self._impair = decode_impair(payload)
                    self._impair_event.set()
                elif msg_type == FRAME_MSG_PC_HUB_INFO_REPLY:
                    self._hub_info = decode_hub_info_reply(payload)
                    self._hub_info_event.set()
                elif msg_type == FRAME_MSG_PC_NODE_LIST_REPLY:
                    self._node_list = decode_node_list_reply(payload)
                    self._node_list_event.set()
            self._count_lost()

    def _count_lost(self, max_age_s=2.0):
        """Counts attempts whose response still hasn't arrived after max_age_s: truly lost."""
        now = time.monotonic()
        if now - self._last_prune < 1.0:
            return
        self._last_prune = now
        with self._lock:
            lost = [k for k, t in self._sent_at.items() if now - t > max_age_s]
            for k in lost:
                del self._sent_at[k]
        for node_index, _seq in lost:
            self.stats[node_index]["lost"] += 1
            if self._verbose:
                print(f"[bridge] node {node_index}: response never arrived (lost, not late)",
                      file=sys.stderr)

    def summary(self):
        """One line per node with activity, e.g. 'node 0: 19637 relays, 105 slow, 3 lost, ...'."""
        lines = []
        for node_index in sorted(self.stats):
            c = self.stats[node_index]
            served = sorted(self.served_age_ms.pop(node_index, []))
            ages = (f" (age p50 {served[len(served) // 2]:.0f} p99 {served[int(len(served) * .99)]:.0f} "
                    f"max {served[-1]:.0f} ms)" if served else "")
            lines.append(f"node {node_index}: {c['relays']} relays, {c['retried']} retried "
                         f"({c['slow']} slow, {c['lost']} lost), {c['failed']} failed, "
                         f"{c['stale']} stale replies dropped; no-reply writes: {c['writes']} sent "
                         f"without waiting (streams), {c['oneoff_writes']} one-off waited for, "
                         f"{c['unconfirmed']} unconfirmed"
                         + (f"; streamed reads: {c['stream_hits']} answered from the stream{ages}, "
                            f"{c['stream_stale']} too old (relayed instead), {c['published']} "
                            f"published, {c['pub_missed']} lost on the air"
                            if c['published'] or c['stream_hits'] else ""))
        return lines

    def query_hub_info(self, timeout_s=10.0, resend_s=0.5):
        """The Hub's mode, group, firmware (hub_serial.decode_hub_info_reply()), or None if it
        didn't answer; resent while a just-reset Hub boots."""
        deadline = time.monotonic() + timeout_s
        self._hub_info_event.clear()
        while time.monotonic() < deadline:
            self._write(encode_frame(FRAME_MSG_PC_HUB_INFO_QUERY, NODE_INDEX_NONE, b""))
            if self._hub_info_event.wait(min(resend_s, max(0.0, deadline - time.monotonic()))):
                return self._hub_info
        return None

    def impairment(self, cfg=None, timeout_s=1.0):
        """Sets the Hub's simulated congestion (a parse_impair_spec() dict), or with None only
        reads it. Returns the config the Hub reports in force, or None if it didn't answer
        (firmware without simulated congestion)."""
        self._impair_event.clear()
        payload = encode_impair(cfg) if cfg is not None else b""
        self._write(encode_frame(FRAME_MSG_PC_IMPAIR_SET, NODE_INDEX_NONE, payload))
        return self._impair if self._impair_event.wait(timeout_s) else None

    def query_nodes(self, timeout_s=1.0):
        """The Hub's current node registry (see hub_serial.decode_node_list_reply()), or None
        if the Hub didn't answer."""
        self._node_list_event.clear()
        self._write(encode_frame(FRAME_MSG_PC_NODE_LIST_QUERY, NODE_INDEX_NONE, b""))
        if not self._node_list_event.wait(timeout_s):
            return None
        return self._node_list

    def subscribe(self, node_index, sub_id, period_ms, request):
        """Asks the node to repeat `request` every period_ms and publish each reply (0
        cancels). Renewed by re-sending; lapses on the node after a few seconds otherwise."""
        self._write(encode_frame(MSG_HUB_READ_SUBSCRIBE, node_index,
                                 encode_read_subscribe(sub_id, period_ms, request)))
        if period_ms == 0:
            self._published.pop((node_index, sub_id), None)

    def latest(self, node_index, sub_id):
        """(data, age_s) of the newest published reply, or None."""
        got = self._published.get((node_index, sub_id))
        return (got[0], time.monotonic() - got[1]) if got else None

    broadcast_writes = True  # main() sets it from --no-broadcast-writes

    def send_nowait(self, node_index, request):
        """Sends a request no servo answers (a broadcast write) and returns at once, asking the
        node for no acknowledgement (RELAY_REQ_NO_ACK). Waiting for one would cap the
        write rate at one per round trip: on a congested channel that is slower than a 100 Hz
        control loop, and the surplus piles up in the PTY -- growing lag
        (docs/history/latency-improvement.md)."""
        if len(request) > MAX_RAW_RELAY_PAYLOAD:
            return
        with self._lock:
            self._next_seq = (self._next_seq + 1) & 0xFFFFFFFF
            seq = self._next_seq
        self.stats[node_index]["relays"] += 1
        self.stats[node_index]["writes"] += 1
        # No acknowledgement asked for: it would only take airtime from replies that matter.
        # (A node older than RELAY_REQ_NO_ACK still sends one; it's ignored.)
        self._write(encode_frame(MSG_HUB_RAW_RELAY, node_index,
                                 encode_raw_relay_request(request, seq, no_ack=True,
                                                          broadcast_ok=self.broadcast_writes)))

    def relay(self, node_index, request, attempt_timeout_s, attempts, reply_expected=True):
        """Sends one instruction packet to a node and returns its reply bytes (empty if the
        instruction legitimately has no reply, e.g. a sync_write -- that's not an error).

        The node answers every request with a response frame, including no-reply instructions,
        and echoes the request's sequence number in it. No matching frame therefore means a
        frame was lost or delayed in transit. Retries up to `attempts` times with a fresh
        sequence number each time. A late response to an earlier attempt of this request is
        still accepted; a response to any other request can never be mistaken for this one's.
        """
        if len(request) > MAX_RAW_RELAY_PAYLOAD:
            print(f"[bridge] node {node_index}: dropping {len(request)}B request: exceeds the "
                  f"{MAX_RAW_RELAY_PAYLOAD}B raw-relay cap", file=sys.stderr)
            return b""
        event = threading.Event()
        waiter = [event, None]
        keys = []
        stats = self.stats[node_index]
        stats["relays"] += 1
        try:
            for attempt in range(attempts):
                with self._lock:
                    self._next_seq = (self._next_seq + 1) & 0xFFFFFFFF
                    key = (node_index, self._next_seq)
                    self._waiters[key] = waiter
                    self._sent_at[key] = time.monotonic()
                keys.append(key)
                self._write(encode_frame(MSG_HUB_RAW_RELAY, node_index,
                                         encode_raw_relay_request(request, key[1])))
                if event.wait(attempt_timeout_s):
                    result = waiter[1]
                    if result["seq"] != key[1]:
                        stats["slow"] += 1  # an earlier attempt's response, just late
                    if result["ok"] != RELAY_OK:
                        why = RELAY_ERR_NAMES.get(result["ok"], f"code {result['ok']}")
                        print(f"[bridge] node {node_index}: relay error ({why}) for a "
                              f"{len(request)}B request", file=sys.stderr)
                        if result["ok"] == RELAY_ERR_UNREACHABLE:
                            self.node_list_stale.set()
                        return b""
                    return result["data"]
                if attempt + 1 < attempts:
                    if attempt == 0:
                        stats["retried"] += 1
                    if self._verbose:
                        print(f"[bridge] node {node_index}: no response frame for a "
                              f"{len(request)}B request, retrying", file=sys.stderr)
            if not reply_expected:
                # e.g. a sync_write: the SDK expects no reply, so it sees no error either way. The
                # write may or may not have reached the bus; the next loop's write supersedes it.
                stats["unconfirmed"] += 1
                if self._verbose:
                    print(f"[bridge] node {node_index}: no-reply write unconfirmed: "
                          f"{request.hex(' ')}", file=sys.stderr)
                return b""
            stats["failed"] += 1
            # Always reported: this is the one the motor SDK sees ("There is no status packet!").
            print(f"[bridge] node {node_index}: FAILED -- no response frame after {attempts} "
                  f"attempt(s) for {request.hex(' ')}", file=sys.stderr)
            return b""
        finally:
            with self._lock:
                for key in keys:
                    self._waiters.pop(key, None)


class NodePort:
    """One PTY bridged to one registered node, served by its own thread, so each node's
    requests run independently of the others (e.g. a slow EEPROM write on one arm doesn't hold
    up the other)."""

    def __init__(self, link, node, args):
        self.link = link
        self.node = node
        self.index = node["node_index"]
        self.args = args
        self.master_fd, self.slave_fd = pty.openpty()
        self.slave_name = os.ttyname(self.slave_fd)
        self.link_path = None
        if args.link_dir:
            role = ROLE_NAMES.get(node["role"], "node").lower()
            name = f"{role}-{node['mac'].replace(':', '')[-4:]}"
            os.makedirs(args.link_dir, exist_ok=True)
            self.link_path = os.path.join(args.link_dir, name)
            if os.path.islink(self.link_path) or os.path.exists(self.link_path):
                os.remove(self.link_path)
            os.symlink(self.slave_name, self.link_path)
        # Read subscriptions (docs/history/latency-improvement.md): request bytes -> dict(sub_id,
        # period_ms, used, renewed); recent request times, to spot a read repeated at a rate.
        self._subs = {}
        self._recent = collections.defaultdict(collections.deque)
        # Write streams: write key -> recent send times; keys currently treated as a stream.
        self._write_times = collections.defaultdict(collections.deque)
        self._write_streams = {}  # key -> last time seen
        self._running = True
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    # A read seen this often, this regularly, gets subscribed.
    _SUB_MIN_REPEATS = 3
    _SUB_WINDOW_S = 1.5
    _SUB_IDLE_S = 3.0     # unsubscribe after this long unused
    _SUB_RENEW_S = 1.0    # re-send the subscription (the node lets it lapse after 3 s)

    def _stream_answer(self, request):
        """The newest published reply for `request` if it is subscribed and fresh enough,
        else None. Subscribes a read the client keeps repeating at a steady rate."""
        args = self.args
        now = time.monotonic()
        sub = self._subs.get(request)
        if sub is None:
            times = self._recent[request]
            times.append(now)
            while times and now - times[0] > self._SUB_WINDOW_S:
                times.popleft()
            if len(times) < self._SUB_MIN_REPEATS or len(self._subs) >= MAX_READ_SUBSCRIPTIONS:
                return None
            gaps = sorted(b - a for a, b in zip(times, list(times)[1:]))
            period_ms = args.stream_period_ms or int(min(100, max(10, gaps[len(gaps) // 2] * 1000)))
            used = {s["sub_id"] for s in self._subs.values()}
            sub_id = next(i for i in range(MAX_READ_SUBSCRIPTIONS) if i not in used)
            self._subs[request] = sub = {"sub_id": sub_id, "period_ms": period_ms, "used": now,
                                         "renewed": now, "times": collections.deque(maxlen=64)}
            self.link.subscribe(self.index, sub_id, period_ms, request)
            print(f"[bridge] node {self.index}: streaming a repeated {len(request)}B read every "
                  f"{period_ms} ms (subscription {sub_id})", flush=True)
            return None
        sub["used"] = now
        sub["times"].append(now)
        got = self.link.latest(self.index, sub["sub_id"])
        # Default: 4 periods, at least 100 ms. When a few publishes in a row are lost (a burst of
        # congestion), a slightly older reply beats relaying the read -- which is slow and can
        # fail on the same congested channel, and lerobot stops on one failed read.
        max_age = (args.stream_max_age_ms or max(4 * sub["period_ms"], 100)) / 1000
        if got is None or got[1] > max_age:
            self.link.stats[self.index]["stream_stale"] += 1
            return None
        self.link.stats[self.index]["stream_hits"] += 1
        self.link.served_age_ms[self.index].append(got[1] * 1000)
        return got[0]

    def _is_write_stream(self, request):
        """True for a broadcast-ID write whose instruction and start address the client is
        repeating at a steady rate (3 times within 1.5 s, like a read becomes a subscription) --
        e.g. lerobot's Goal_Position sync_write every loop. One-off writes (lerobot's configure():
        torque, operating mode, gains, lock) are not, so they go reliably."""
        key = replaceable_write_key(request)
        if key is None:
            return False
        now = time.monotonic()
        if key in self._write_streams:
            self._write_streams[key] = now
            return True
        times = self._write_times[key]
        times.append(now)
        while times and now - times[0] > self._SUB_WINDOW_S:
            times.popleft()
        if len(times) >= self._SUB_MIN_REPEATS:
            self._write_streams[key] = now
            del self._write_times[key]
            return True
        return False

    def _maintain_subscriptions(self):
        now = time.monotonic()
        for key, last in list(self._write_streams.items()):
            if now - last > self._SUB_IDLE_S:
                del self._write_streams[key]
        for request, sub in list(self._subs.items()):
            if now - sub["used"] > self._SUB_IDLE_S:
                self.link.subscribe(self.index, sub["sub_id"], 0, request)
                del self._subs[request]
                print(f"[bridge] node {self.index}: subscription {sub['sub_id']} ended (unused)",
                      flush=True)
            elif now - sub["renewed"] > self._SUB_RENEW_S:
                # Follow the client's actual rate: the first reads (e.g. while lerobot connects)
                # come slower than its control loop, and a period fixed then was too long --
                # 25-44 ms streams for a 60 Hz loop.
                times = [t for t in sub["times"] if now - t <= self._SUB_RENEW_S * 2]
                if not self.args.stream_period_ms and len(times) >= 5:
                    gaps = sorted(b - a for a, b in zip(times, times[1:]))
                    want = int(min(100, max(10, gaps[len(gaps) // 2] * 1000)))
                    if abs(want - sub["period_ms"]) > 0.2 * sub["period_ms"]:
                        print(f"[bridge] node {self.index}: subscription {sub['sub_id']} now every "
                              f"{want} ms (was {sub['period_ms']})", flush=True)
                        sub["period_ms"] = want
                self.link.subscribe(self.index, sub["sub_id"], sub["period_ms"], request)
                sub["renewed"] = now

    def describe(self):
        where = f"{self.slave_name}" + (f"  ({self.link_path})" if self.link_path else "")
        return f"{describe_node(self.node)}  -> {where}"

    def close(self):
        self._running = False
        self._thread.join(timeout=1.0)
        if self.link_path and os.path.islink(self.link_path):
            os.remove(self.link_path)
        os.close(self.master_fd)
        os.close(self.slave_fd)

    def _serve(self):
        args = self.args
        pending = b""
        while self._running:
            readable, _, _ = select.select([self.master_fd], [], [], 0.2)
            self._maintain_subscriptions()
            if not readable:
                continue
            try:
                chunk = os.read(self.master_fd, 4096)
            except OSError:
                continue  # transient (e.g. the client closed its end); keep the PTY available
            packets, pending = split_packets(pending + chunk)
            for request in packets:
                reply_expected = expects_reply(request)
                if args.stream and reply_expected and is_read_like(request):
                    streamed = self._stream_answer(request)
                    if streamed is not None:
                        os.write(self.master_fd, streamed)
                        continue
                if is_read_like(request):
                    # Servos answer a multi-servo read one after another, ~0.5ms each (measured:
                    # 16 XL330s 14-22ms, 6 STS3215s ~8ms). Retrying before the reply can arrive
                    # only queues a duplicate read on the node's bus and delays what follows.
                    extra = max(0, replying_servo_count(request) - 6) * args.per_servo_timeout
                    timeout, attempts = args.timeout + extra, args.attempts
                elif not reply_expected:
                    if not args.wait_writes and self._is_write_stream(request):
                        # A stream: no wait, no acknowledgement, broadcast, newest wins.
                        self.link.send_nowait(self.index, request)
                        continue
                    # A one-off write (or --wait-writes): unicast with radio retries, and wait
                    # for the node's acknowledgement; resent once if none comes (a register
                    # write, so writing it twice is harmless). Up to --write-timeout per try: a
                    # servo still saving an earlier EEPROM write answers late.
                    self.link.stats[self.index]["oneoff_writes"] += 1
                    timeout, attempts = args.write_timeout, 2
                else:
                    timeout, attempts = args.write_timeout, 1
                t0 = time.monotonic()
                reply = self.link.relay(self.index, request, timeout, attempts, reply_expected)
                if args.verbose:
                    print(f"[bridge] node {self.index} {(time.monotonic() - t0) * 1e3:6.1f}ms  "
                          f"req {request.hex(' ')}  -> {len(reply)}B {reply.hex(' ')}",
                          file=sys.stderr)
                if reply:
                    # The client already sent its next request: it gave up on this one (the
                    # relay ran past its reply timeout), so this reply would be taken as the
                    # answer to the new request -- and every read after it would be one request
                    # behind. Drop it. (Reading unread bytes back off the PTY instead races with
                    # a client already waiting in select(): it wakes, finds nothing, and pyserial
                    # raises "device reports readiness to read but returned no data".)
                    if select.select([self.master_fd], [], [], 0)[0]:
                        self.link.stats[self.index]["stale"] += 1
                        continue
                    os.write(self.master_fd, reply)


CAN_PORTS = {}  # node_index -> CanNodePort, for the control commands


def handle_command(link, line):
    """One control command, typed into the bridge's terminal or written to <link-dir>/control:
    'impair <spec>' / 'impair off' / 'impair' (show) -- see hub_serial.parse_impair_spec() --
    or 'stats' (the summary lines, now)."""
    words = line.strip().split(None, 1)
    if not words:
        return
    if words[0] == "stats":
        for summary in link.summary():
            print(f"[bridge] {summary}", flush=True)
        for port in CAN_PORTS.values():
            print(f"[bridge] {port.summary()}", flush=True)
        return
    if words[0] == "canlinger":  # wireless CAN batching, see CanNodePort._send_at()
        try:
            ms = float(words[1])
        except (IndexError, ValueError):
            print("[bridge] canlinger <ms>", flush=True)
            return
        for port in CAN_PORTS.values():
            port.linger_s = ms / 1000
        print(f"[bridge] wireless CAN: a batch goes {ms:g} ms after its last frame", flush=True)
        return
    if words[0] != "impair":
        print(f"[bridge] unknown command '{words[0]}' (impair <spec> | impair off | impair | stats | "
              "canlinger <ms>)", flush=True)
        return
    try:
        cfg = parse_impair_spec(words[1]) if len(words) > 1 else None
    except ValueError as e:
        print(f"[bridge] impair: {e}", flush=True)
        return
    now = link.impairment(cfg)
    if now is None:
        print("[bridge] impair: no answer from the Hub (firmware without simulated congestion?)", flush=True)
    else:
        print(f"[bridge] Hub simulated congestion: {describe_impair(now)}", flush=True)


def start_control(link, link_dir):
    """Reads control commands from the terminal (when there is one) and from a FIFO
    <link_dir>/control, e.g. `echo "impair service=6 jitter=4" > /tmp/cereb/control`."""
    def from_stdin():
        for line in sys.stdin:
            handle_command(link, line)

    def from_fifo(path):
        while True:
            with open(path) as fifo:  # blocks until a writer opens it
                for line in fifo:
                    handle_command(link, line)

    if sys.stdin and sys.stdin.isatty():
        threading.Thread(target=from_stdin, daemon=True).start()
    if link_dir:
        os.makedirs(link_dir, exist_ok=True)
        path = os.path.join(link_dir, "control")
        if os.path.exists(path) and not stat.S_ISFIFO(os.stat(path).st_mode):
            os.remove(path)
        if not os.path.exists(path):
            os.mkfifo(path)
        threading.Thread(target=from_fifo, args=(path,), daemon=True).start()
        return path
    return None


def sync_ports(link, ports, args, quiet_if_unchanged):
    """Creates a NodePort for every registered node (within --node-index, if given) that
    doesn't have one yet. Returns False if the Hub didn't answer the node-list query."""
    nodes = link.query_nodes()
    if nodes is None:
        return False
    for node in nodes:
        index = node["node_index"]
        if args.node_index and index not in args.node_index:
            continue
        if index in ports:
            continue
        if node["device_type"] == DEVICE_CAN_BUS:
            ports[index] = CanNodePort(link, node, args)  # wireless CAN: slcan (docs/wireless-can.md)
            CAN_PORTS[index] = ports[index]
        else:
            ports[index] = NodePort(link, node, args)
        print(f"[bridge] {ports[index].describe()}", flush=True)
    if not quiet_if_unchanged and not ports:
        print("[bridge] no nodes registered yet -- waiting for nodes to register", flush=True)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--hub-port", help=HUB_PORT_HELP)
    parser.add_argument("--baud", type=int, default=HOST_SERIAL_BAUD, help="Hub USB serial speed (default %(default)s)")
    parser.add_argument("--node-index", type=int, action="append",
                         help="Only bridge this registered node index (repeatable). Default: "
                              "every registered node, including ones that register later.")
    parser.add_argument("--link-dir", default="/tmp/cereb",
                         help="Directory for stable <role>-<MAC suffix> symlinks to each PTY "
                              "(default: /tmp/cereb; pass '' to disable)")
    parser.add_argument("--timeout", type=float, default=0.015,
                         help="Per-attempt relay timeout in seconds for read-type requests "
                              "(default: 0.015: 3 attempts fit inside lerobot's ~50ms reply "
                              "timeout; the raw Feetech SDK allows ~34ms, i.e. 2 attempts)")
    parser.add_argument("--no-broadcast-writes", dest="broadcast_writes", action="store_false",
                         help="Don't let the Hub send repeated goal writes by broadcast (no MAC ACK, no "
                              "retries, newest wins); send them unicast like other requests.")
    parser.add_argument("--no-stream", dest="stream", action="store_false",
                         help="Don't subscribe to repeated reads (answer every read by relaying it).")
    parser.add_argument("--stream-period-ms", type=int, default=0,
                         help="Period for streamed reads (default: the client's own read interval, 10-100 ms)")
    parser.add_argument("--stream-max-age-ms", type=int, default=0,
                         help="Oldest streamed reply still served (default: 4 x the period, at least "
                              "100 ms); older -> the read is relayed")
    parser.add_argument("--wait-writes", action="store_true",
                         help="Wait for the node's acknowledgement of each no-reply write (broadcast "
                              "write / sync_write) before the next request, as before 2026-10-18. "
                              "Default: send them without waiting -- for comparisons only.")
    parser.add_argument("--impair", metavar="SPEC",
                         help="Simulated congestion on the Hub's relay traffic, for testing: e.g. "
                              "'service=6 jitter=4 retry=30x8@2 loss=0.5' (ms, ms, %% x count @ first "
                              "backoff ms, %% lost) or 'off'. Change it while running by typing "
                              "'impair <spec>' here or writing it to <link-dir>/control.")
    parser.add_argument("--can-linger-ms", type=float, default=0.3,
                         help="Wireless CAN: send a batch of frames this long after its last frame "
                              "(at most 1 ms after its first), so a control cycle's frames go together "
                              "(default: 0.3; 0 = as soon as the PTY is drained). Change it while "
                              "running with 'canlinger <ms>'.")
    parser.add_argument("--hub-log", action="store_true",
                         help="Print the Hub's own log lines ([status] every 2 s, etc.)")
    parser.add_argument("--per-servo-timeout", type=float, default=0.0007,
                         help="Added to --timeout for each servo past 6 that answers a read "
                              "(sync/bulk read), since they reply one after another (default: "
                              "0.0007, so 22ms for a 16-servo LEAP Hand read)")
    parser.add_argument("--attempts", type=int, default=3,
                         help="Relay attempts per read-type request when no matching response "
                              "frame arrives (default: 3)")
    parser.add_argument("--write-timeout", type=float, default=0.048,
                         help="Relay timeout in seconds for write-type requests, which are never "
                              "retried (default: 0.048). A servo still committing an earlier "
                              "EEPROM write answers up to ~48ms later (measured round trip), so "
                              "this must stay above the node's 45ms reply wait and under "
                              "lerobot's own ~50ms reply timeout.")
    parser.add_argument("--verbose", action="store_true",
                         help="Log every relayed request with its node, round-trip time and "
                              "reply, plus each retry and lost frame. Without it, only failures "
                              "the motor SDK will see are logged, plus a per-node summary line "
                              "every 60s and at exit.")
    args = parser.parse_args()

    # Clean up (PTYs, /tmp/cereb symlinks) on `kill`/SIGTERM the same way as on Ctrl+C.
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))

    args.hub_port = resolve_hub_port(args.hub_port)
    link = HubLink(args.hub_port, verbose=args.verbose, baud=args.baud, hub_log=args.hub_log)
    link.broadcast_writes = args.broadcast_writes
    ports = {}
    info = link.query_hub_info()
    print(f"[bridge] Hub: {args.hub_port}" + (f" ({describe_hub(info)})" if info else ""), flush=True)
    try:
        check_hub_mode(info, args.hub_port, "bridge", "cereb-wireless-bridge")
        control = start_control(link, args.link_dir)
        if control:
            print(f"[bridge] control commands: type here, or write to {control}", flush=True)
        # Always set at startup: the Hub keeps a setting in RAM across bridge restarts, so a
        # forgotten test setting would otherwise linger. Off unless --impair asks for it.
        handle_command(link, f"impair {args.impair or 'off'}")
        if not sync_ports(link, ports, args, quiet_if_unchanged=False):
            print("[bridge] WARNING: no node-list reply from the Hub -- will keep trying.", flush=True)
        if args.node_index:
            missing = [i for i in args.node_index if i not in ports]
            if missing:
                print(f"[bridge] WARNING: node_index {missing} not registered yet -- will bridge "
                      f"it if it registers", flush=True)
        print("[bridge] Leave this process running. Ctrl+C to stop.", flush=True)
        last_summary = time.monotonic()
        while True:
            if link.node_list_stale.wait(NODE_POLL_INTERVAL_S):
                time.sleep(0.5)  # at most two re-reads a second while requests keep failing
            link.node_list_stale.clear()
            sync_ports(link, ports, args, quiet_if_unchanged=True)
            if time.monotonic() - last_summary >= SUMMARY_INTERVAL_S:
                last_summary = time.monotonic()
                for line in link.summary():
                    print(f"[bridge] {line}", flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        for line in link.summary():
            print(f"[bridge] {line}", flush=True)
        for port in ports.values():
            port.close()
        link.close()


if __name__ == "__main__":
    main()
