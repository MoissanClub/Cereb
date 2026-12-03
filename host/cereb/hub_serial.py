"""Python mirror of hub_firmware/include/serial_framing.h -- the Hub<->PC USB-serial framing
for Project Cereb (docs/architecture.md §3.4). Keep in sync with that file manually; this is a
second, independent implementation of the same wire format, not a shared library, since one
side is Arduino C++ and the other is a plain host-side script.

Also mirrors the config.h packet layouts the PC encodes or decodes (raw relay, read
subscriptions, CAN batches and control) and the Hub's PC-only messages.
"""

import struct

# Serial speed for a Hub's (or node's) USB port. The C3 boards' native USB ignores it; a
# USB-UART board (the Waveshare HAT's CH343) really runs at it -- firmware config.h's
# CEREB_HOST_SERIAL_BAUD.
HOST_SERIAL_BAUD = 921600

MAGIC0 = 0xC3
MAGIC1 = 0xEB
HEADER_LEN = 6  # magic(2) + msg_type(1) + node_index(1) + payload_len(2)
CHECKSUM_LEN = 2
NODE_INDEX_NONE = 0xFF

MSG_HUB_REGISTER_ACK = 0x32
MSG_HUB_RAW_RELAY = 0x35
MSG_HUB_READ_SUBSCRIBE = 0x36  # config.h: PC -> node, repeat a raw read and publish each reply
MSG_HUB_READ_PUBLISH = 0x37    # node -> PC (broadcast on the air): one published reply
MAX_READ_SUBSCRIPTIONS = 4
MSG_HUB_CAN_FRAMES = 0x39      # config.h: wireless CAN, frame batches both ways (docs/wireless-can.md)
MSG_HUB_CAN_CONTROL = 0x3A     # config.h: PC -> node request / node -> PC reply

# RawRelayStatus (config.h) -- the `ok` byte in a HubRawRelayPacket response.
RELAY_OK = 0
RELAY_ERR_TOO_LARGE = 1
RELAY_ERR_UNREACHABLE = 2  # sent by the Hub itself: no node with that index (stale node list)
RELAY_ERR_NAMES = {RELAY_ERR_TOO_LARGE: "request too large", RELAY_ERR_UNREACHABLE: "no such node"}

# kMaxRawRelayPayload (config.h) -- the raw-relay request/response data[] cap.
MAX_RAW_RELAY_PAYLOAD = 241

# PC<->Hub ping/pong (section 4.2.3) -- framing-layer only, never cross onto ESP-NOW, so these
# are deliberately not in config.h's MessageType enum. See serial_framing.h for the payload
# shapes: PING is 8 raw bytes (the PC's own timestamp, echoed back verbatim); PONG is that
# same 8 bytes followed by the Hub's 4-byte T2 and 4-byte T3 (both its own micros()).
FRAME_MSG_PC_PING = 0xE0
FRAME_MSG_PC_PONG = 0xE1

# PC<->Hub node-list query (section 3.4) -- also framing-layer only. QUERY has no payload;
# decode REPLY's payload with decode_node_list_reply() below.
FRAME_MSG_PC_NODE_LIST_QUERY = 0xE2
FRAME_MSG_PC_NODE_LIST_REPLY = 0xE3

# PC<->Hub info query: the Hub's mode, group, protocol, MAC and firmware, answered in bridge and
# monitor mode alike (serial_framing.h). QUERY has no payload; see decode_hub_info_reply().
FRAME_MSG_PC_HUB_INFO_QUERY = 0xE4
FRAME_MSG_PC_HUB_INFO_REPLY = 0xE5
HUB_MODE_NAMES = {0: "bridge", 1: "monitor"}

# PC<->Hub simulated congestion (serial_framing.h, firmware mesh/link_impairment.h). SET with an
# empty payload only reads the config; the Hub always replies with the config in force.
FRAME_MSG_PC_IMPAIR_SET = 0xE6
FRAME_MSG_PC_IMPAIR_REPLY = 0xE7

# Hub WiFi modes (firmware/src/net/usb_wifi.h): one IPv4 packet per frame, both ways, up to
# USB_WIFI_MAX_PACKET bytes; STATUS is the Hub's state as ASCII JSON, once a second.
FRAME_MSG_USB_WIFI_PACKET = 0xE8
FRAME_MSG_USB_WIFI_STATUS = 0xE9
USB_WIFI_MAX_PACKET = 1500

CEREB_PROTOCOL_VERSION = 4  # must match firmware/include/config.h
CEREB_MAX_JOINTS = 16

# PacketHeader: msg_type(B) protocol_version(B) group(B) timestamp_us(I). The PC always sends
# group 0: the Hub stamps its own group on everything it forwards to a node.
_HEADER_FMT = "<BBBI"
_HEADER_LEN = struct.calcsize(_HEADER_FMT)

def _checksum16(data: bytes) -> int:
    return sum(data) & 0xFFFF


def encode_frame(msg_type: int, node_index: int, payload: bytes) -> bytes:
    header = bytes([MAGIC0, MAGIC1, msg_type, node_index]) + struct.pack("<H", len(payload))
    csum = _checksum16(header[2:] + payload)
    return header + payload + struct.pack("<H", csum)


def encode_pc_ping(pc_t1_us: int) -> bytes:
    return struct.pack("<Q", pc_t1_us)


def decode_pc_pong(payload: bytes) -> dict:
    pc_t1_us, hub_t2_us, hub_t3_us = struct.unpack("<QII", payload)
    return {"pc_t1_us": pc_t1_us, "hub_t2_us": hub_t2_us, "hub_t3_us": hub_t3_us}


def measure_pc_hub_latency(ser, decoder: "FrameDecoder", timeout_s: float = 1.0) -> dict:
    """Blocking (up to timeout_s) PC<->Hub ping -- round_trip_us is a plain duration, valid
    regardless of clock epoch. offset_us uses the same ((T2-T1)+(T3-T4))/2 formula as every
    other clock-offset exchange in this project, but unlike the Node<->Node and Node<->Hub
    versions, it is NOT a small, wraparound-safe int32: the PC's own clock (time.perf_counter_ns())
    has an arbitrary, unrelated origin from the Hub's micros()-since-boot, so this offset can be
    an arbitrarily large number. It's only meaningful as a translation constant within this one
    script run (to map a future PC timestamp into the Hub's frame), never as an absolute
    cross-run quantity.

    IMPORTANT: reads one byte at a time (`ser.read(1)`), not a larger chunk size. pyserial's
    `read(size)` blocks for up to the port's configured timeout *waiting to accumulate `size`
    bytes*, returning early only once that many have actually arrived -- it does not mean
    "return as soon as anything is available." Requesting 256 bytes when a reply frame is only
    ~24 bytes made every measurement balloon to nearly the full configured timeout (reproduced
    at 100ms, 10ms, and 1ms timeout settings, each time landing just above the configured
    value) -- a bug in this test methodology, not a real latency. Reading 1 byte at a time
    avoids it entirely, since `size=1` is satisfied by the first byte that arrives.
    """
    import time

    pc_t1 = time.perf_counter_ns() // 1000
    ser.write(encode_frame(FRAME_MSG_PC_PING, NODE_INDEX_NONE, encode_pc_ping(pc_t1)))
    ser.flush()

    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        chunk = ser.read(1)
        if not chunk:
            continue
        for msg_type, _node_index, payload in decoder.feed(chunk):
            if msg_type != FRAME_MSG_PC_PONG:
                continue
            pc_t4 = time.perf_counter_ns() // 1000
            pong = decode_pc_pong(payload)
            if pong["pc_t1_us"] != pc_t1:
                continue  # a stale/mismatched reply -- keep waiting for ours
            t1, t2, t3, t4 = pc_t1, pong["hub_t2_us"], pong["hub_t3_us"], pc_t4
            return {
                "round_trip_us": (t4 - t1) - (t3 - t2),
                "offset_us": ((t2 - t1) + (t3 - t4)) // 2,
            }
    raise TimeoutError("no PC<->Hub pong received within timeout")


def decode_node_list_reply(payload: bytes) -> list:
    """Decodes a FRAME_MSG_PC_NODE_LIST_REPLY payload into a list of dicts, one per currently
    registered node: {"node_index", "mac", "device_type", "joint_count", "role"}. 10 bytes per
    node (serial_framing.h): index, MAC (6), device_type, joint_count, role."""
    count = payload[0]
    entries = []
    for i in range(count):
        offset = 1 + i * 10
        node_index = payload[offset]
        mac = payload[offset + 1 : offset + 7]
        device_type, joint_count, role = payload[offset + 7], payload[offset + 8], payload[offset + 9]
        entries.append({
            "node_index": node_index,
            "mac": ":".join(f"{b:02X}" for b in mac),
            "device_type": device_type,
            "joint_count": joint_count,
            "role": role,
        })
    return entries


# Mirrors config.h's DeviceType and Role enums, for printing node-list entries.
DEVICE_CAN_BUS = 0x10  # a wireless CAN node (config.h DeviceType)
DEVICE_TYPE_NAMES = {0x01: "SO101_ARM", 0x02: "LEAP_HAND", 0x03: "OTHER", DEVICE_CAN_BUS: "CAN_BUS",
                     0xFE: "MOCK"}
ROLE_NAMES = {0: "AUTO", 1: "LEADER", 2: "FOLLOWER"}


def describe_node(node: dict) -> str:
    """One-line human-readable summary of a decode_node_list_reply() entry."""
    type_name = DEVICE_TYPE_NAMES.get(node["device_type"], f"0x{node['device_type']:02X}")
    role_name = ROLE_NAMES.get(node["role"], f"0x{node['role']:02X}")
    return (f"node_index={node['node_index']}  mac={node['mac']}  arm={type_name}  "
            f"role={role_name}")


def query_node_list(ser, decoder: "FrameDecoder", timeout_s: float = 1.0) -> list:
    """Blocking (up to timeout_s) query of the Hub's current node registry -- works regardless
    of whether any node registered before or after this call, unlike watching for a live
    MSG_HUB_REGISTER_ACK event (which only fires at the moment a node actually registers)."""
    import time

    ser.write(encode_frame(FRAME_MSG_PC_NODE_LIST_QUERY, NODE_INDEX_NONE, b""))
    ser.flush()

    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        chunk = ser.read(1)
        if not chunk:
            continue
        for msg_type, _node_index, payload in decoder.feed(chunk):
            if msg_type != FRAME_MSG_PC_NODE_LIST_REPLY:
                continue
            return decode_node_list_reply(payload)
    raise TimeoutError("no node-list reply received within timeout")


RELAY_REQ_NO_ACK = 0x80  # request flag, config.h: no response frame for a no-reply instruction
RELAY_REQ_BROADCAST_OK = 0x40  # request flag, config.h: the Hub may send this goal write by broadcast


def encode_raw_relay_request(payload: bytes, seq: int = 0, no_ack: bool = False,
                             broadcast_ok: bool = False) -> bytes:
    """Builds a HubRawRelayPacket's on-wire bytes (header + ok(unused, 0) + data_len +
    payload) for a PC->node raw-relay request. Pass the result to encode_frame(MSG_HUB_RAW_RELAY,
    node_index, ...) to get the full framed bytes to write to the Hub's serial port.

    `seq` goes in the header's timestamp_us field, and the node echoes it back in its response
    (hub_client.cpp), so a caller that retries can tell which request a response answers."""
    data_len = len(payload)
    if data_len > MAX_RAW_RELAY_PAYLOAD:
        raise ValueError(f"{data_len}B exceeds the {MAX_RAW_RELAY_PAYLOAD}B raw-relay cap")
    flags = (RELAY_REQ_NO_ACK if no_ack else 0) | (RELAY_REQ_BROADCAST_OK if broadcast_ok else 0)
    return struct.pack("<BBBIBB", MSG_HUB_RAW_RELAY, CEREB_PROTOCOL_VERSION, 0, seq & 0xFFFFFFFF,
                       flags, data_len) + payload


# --- wireless CAN (docs/wireless-can.md; config.h HubCanFramesPacket / HubCanControlPacket,
# firmware/src/transport/can_batch.h). A frame here is a tuple (id, extended, rtr, data, ts_ms):
# data is the frame's bytes (for a remote frame, len(data) is the requested length), ts_ms the
# node's reception time in ms 0-59999 when the batch carries timestamps, else None.

CAN_BATCH_FIXED_LEN = 11  # PacketHeader (7) + seq (2) + count + flags
CAN_BATCH_MAX = 250
CAN_BATCH_FLAG_TIMESTAMPS = 0x01
CAN_RECORD_MAX = 15       # info + extended ID + timestamp + 8 data bytes

CAN_CTRL_QUERY, CAN_CTRL_OPEN, CAN_CTRL_CLOSE = 0, 1, 2
CAN_CTRL_LISTEN_ONLY = 0x01
CAN_CTRL_TIMESTAMPS = 0x02
CAN_CTRL_IS_OPEN = 0x80
CAN_STATE_NAMES = ["stopped", "running", "bus-off", "recovering"]
# config.h CanReplyCounter, in order.
CAN_COUNTER_NAMES = ["tx_frames", "rx_frames", "tx_failed", "rx_missed", "rx_overrun", "arb_lost",
                     "bus_errors", "bus_off_count", "tec", "rec",
                     "to_pc_batches", "to_pc_frames", "to_pc_dropped", "offline_dropped",
                     "from_pc_batches", "from_pc_frames", "from_pc_gaps", "tx_rejected", "tx_dropped"]


def can_record_len(frame, timestamps=False) -> int:
    can_id, ext, rtr, data = frame[:4]
    return 1 + (4 if ext else 2) + (2 if timestamps else 0) + (0 if rtr else len(data))


def encode_can_batch(seq: int, frames, timestamps: bool = False) -> bytes:
    """A HubCanFramesPacket's bytes (header + seq + count + flags + records), for
    encode_frame(MSG_HUB_CAN_FRAMES, node_index, ...). Raises ValueError past 250 bytes."""
    out = bytearray(struct.pack("<BBBIHBB", MSG_HUB_CAN_FRAMES, CEREB_PROTOCOL_VERSION, 0, 0,
                                seq & 0xFFFF, len(frames), CAN_BATCH_FLAG_TIMESTAMPS if timestamps else 0))
    for frame in frames:
        can_id, ext, rtr, data = frame[:4]
        ts = frame[4] if len(frame) > 4 and frame[4] is not None else 0
        out.append(min(len(data), 8) | (0x10 if ext else 0) | (0x20 if rtr else 0))
        out += struct.pack("<I" if ext else "<H", can_id)
        if timestamps:
            out += struct.pack("<H", ts)
        if not rtr:
            out += bytes(data[:8])
    if len(out) > CAN_BATCH_MAX:
        raise ValueError(f"CAN batch of {len(out)}B exceeds {CAN_BATCH_MAX}B")
    return bytes(out)


def decode_can_batch(payload: bytes):
    """(seq, frames) from a HubCanFramesPacket's bytes. A record that runs past the end (or
    has a length over 8) ends the list, as can_batch.h's Reader does."""
    if len(payload) < CAN_BATCH_FIXED_LEN:
        raise ValueError("CAN batch too short")
    seq, count, flags = struct.unpack_from("<HBB", payload, 7)
    timestamps = bool(flags & CAN_BATCH_FLAG_TIMESTAMPS)
    i, frames = CAN_BATCH_FIXED_LEN, []
    for _ in range(count):
        if i >= len(payload):
            break
        info = payload[i]
        n, ext, rtr = info & 0x0F, bool(info & 0x10), bool(info & 0x20)
        rec = 1 + (4 if ext else 2) + (2 if timestamps else 0) + (0 if rtr else n)
        if n > 8 or i + rec > len(payload):
            break
        can_id = struct.unpack_from("<I" if ext else "<H", payload, i + 1)[0] & (0x1FFFFFFF if ext else 0x7FF)
        j = i + (5 if ext else 3)
        ts = None
        if timestamps:
            ts = struct.unpack_from("<H", payload, j)[0]
            j += 2
        data = bytes(n) if rtr else bytes(payload[j:j + n])
        frames.append((can_id, ext, rtr, data, ts))
        i += rec
    return seq, frames


def encode_can_control(seq: int, op: int, bitrate: int = 0, listen_only: bool = False,
                       timestamps: bool = False) -> bytes:
    """A HubCanControlPacket's bytes; bitrate 0 = the node's saved can_bitrate."""
    flags = (CAN_CTRL_LISTEN_ONLY if listen_only else 0) | (CAN_CTRL_TIMESTAMPS if timestamps else 0)
    return struct.pack("<BBBIBBBI", MSG_HUB_CAN_CONTROL, CEREB_PROTOCOL_VERSION, 0, 0,
                       seq & 0xFF, op, flags, bitrate)


def decode_can_control_reply(payload: bytes) -> dict:
    seq, op, ok, flags, state, bitrate = struct.unpack_from("<BBBBBI", payload, 7)
    n = (len(payload) - 16) // 4
    counters = struct.unpack_from(f"<{n}I", payload, 16)
    reply = {"seq": seq, "op": op, "ok": bool(ok), "open": bool(flags & CAN_CTRL_IS_OPEN),
             "listen_only": bool(flags & CAN_CTRL_LISTEN_ONLY),
             "timestamps": bool(flags & CAN_CTRL_TIMESTAMPS),
             "state": CAN_STATE_NAMES[state] if state < len(CAN_STATE_NAMES) else str(state),
             "bitrate": bitrate}
    reply.update(zip(CAN_COUNTER_NAMES, counters))
    return reply


def decode_raw_relay_response(payload: bytes) -> dict:
    """Decodes a HubRawRelayPacket response's payload (as delivered by FrameDecoder.feed(),
    i.e. already stripped of the frame header/checksum) into its ok status, reply data, and
    the echoed request `seq` (see encode_raw_relay_request())."""
    seq = struct.unpack("<I", payload[3:7])[0]
    ok, data_len = payload[7], payload[8]
    return {"ok": ok, "data": bytes(payload[9 : 9 + data_len]), "seq": seq}


def decode_register_ack_payload(payload: bytes) -> dict:
    mac = payload[:6]
    device_type, joint_count = payload[6], payload[7]
    return {
        "mac": ":".join(f"{b:02X}" for b in mac),
        "device_type": device_type,
        "joint_count": joint_count,
    }


class FrameDecoder:
    """Buffer-based mirror of serial_framing.h's FrameDecoder -- not byte-identical in resync
    behavior (this one re-scans the whole buffer with bytes.find() rather than a byte-at-a-time
    state machine) but equivalent in outcome: same magic/checksum validation, same "advance
    past a bad match and keep looking" recovery."""

    def __init__(self, max_payload: int = 250):
        """max_payload: 250 for the Hub's own frames; usb_wifi's IP packets need 1500."""
        self._buf = bytearray()
        self._text = bytearray()  # bytes between frames: the Hub's own log lines
        self._max_payload = max_payload

    def clear(self):
        """Discards any partially-buffered, not-yet-complete frame. Callers doing discrete
        request/response round trips (e.g. the raw-relay bridge) should call this right before
        sending a new request, so a previous request's late/abandoned partial reply can't get
        concatenated with the new reply and misparsed as one frame."""
        self._buf.clear()

    def pop_text_lines(self) -> list:
        """Complete text lines the Hub printed between frames (its [status] lines etc.)."""
        lines = []
        while b"\n" in self._text:
            line, _, rest = bytes(self._text).partition(b"\n")
            self._text = bytearray(rest)
            text = line.decode("ascii", "replace").strip()
            if text.startswith("["):
                lines.append(text)
        if len(self._text) > 4096:
            self._text.clear()
        return lines

    def feed(self, data: bytes):
        self._buf.extend(data)
        frames = []
        while True:
            idx = self._buf.find(bytes([MAGIC0, MAGIC1]))
            if idx == -1:
                if len(self._buf) > 1:
                    self._text.extend(self._buf[:-1])
                    del self._buf[:-1]
                break
            if idx > 0:
                self._text.extend(self._buf[:idx])
                del self._buf[:idx]
            if len(self._buf) < HEADER_LEN:
                break
            msg_type = self._buf[2]
            node_index = self._buf[3]
            payload_len = struct.unpack("<H", self._buf[4:6])[0]
            if payload_len > self._max_payload:
                del self._buf[:1]  # implausible length -- false-positive magic match
                continue
            total_len = HEADER_LEN + payload_len + CHECKSUM_LEN
            if len(self._buf) < total_len:
                break  # wait for more bytes
            payload = bytes(self._buf[HEADER_LEN : HEADER_LEN + payload_len])
            received_csum = struct.unpack(
                "<H", self._buf[HEADER_LEN + payload_len : total_len]
            )[0]
            computed = _checksum16(
                bytes([msg_type, node_index]) + struct.pack("<H", payload_len) + payload
            )
            del self._buf[:total_len]
            if received_csum == computed:
                frames.append((msg_type, node_index, payload))
            # else: silently drop and keep scanning from what's left in the buffer
        return frames


def decode_hub_info_reply(payload: bytes) -> dict:
    """FRAME_MSG_PC_HUB_INFO_REPLY payload -> {"mode", "group", "protocol_version", "mac",
    "firmware_version"}; mode is "bridge" or "monitor"."""
    if len(payload) < 9:
        raise ValueError(f"hub info reply too short: {len(payload)}B")
    return {
        "mode": HUB_MODE_NAMES.get(payload[0], f"unknown({payload[0]})"),
        "group": payload[1],
        "protocol_version": payload[2],
        "mac": ":".join(f"{b:02X}" for b in payload[3:9]),
        "firmware_version": payload[9:].decode("ascii", "replace"),
    }


def query_hub_info(ser, decoder: "FrameDecoder", timeout_s: float = 10.0, resend_s: float = 0.5):
    """Asks the Hub what it is, resending every resend_s (opening the port resets a C3 Hub, which
    then takes a couple of seconds to boot). Returns decode_hub_info_reply()'s dict, or None if
    nothing answered within timeout_s. Other frames read meanwhile are dropped."""
    import time

    deadline = time.monotonic() + timeout_s
    next_send = 0.0
    while time.monotonic() < deadline:
        if time.monotonic() >= next_send:
            ser.write(encode_frame(FRAME_MSG_PC_HUB_INFO_QUERY, NODE_INDEX_NONE, b""))
            ser.flush()
            next_send = time.monotonic() + resend_s
        chunk = ser.read(1)
        if chunk and ser.in_waiting:
            chunk += ser.read(ser.in_waiting)
        for msg_type, _node_index, payload in decoder.feed(chunk) if chunk else ():
            if msg_type == FRAME_MSG_PC_HUB_INFO_REPLY:
                return decode_hub_info_reply(payload)
    return None


def describe_hub(info: dict) -> str:
    """One line for a Hub info dict: "47B0, bridge mode, group 0, firmware 0.5.0, protocol 4"."""
    return (f"{info['mac'].replace(':', '')[-4:]}, {info['mode']} mode, group {info['group']}, "
            f"firmware {info['firmware_version']}, protocol {info['protocol_version']}")


# BOOT presses that select each Hub mode in Configuration Mode (docs/guides/configuring.md).
_HUB_MODE_PRESSES = {"bridge": 1, "monitor": 2}


def check_hub_mode(info, port: str, want: str, tool: str) -> None:
    """Exits with a message saying how to switch if the Hub is in the wrong mode for `tool`.
    `info` None (no answer) only warns: the Hub may be booting or have older firmware."""
    import sys

    if info is None:
        print(f"[{tool}] WARNING: no answer from the Hub on {port} to the Hub info query -- it may "
              f"still be booting, run firmware without that query (0.5.0 or older), or not be a "
              f"Cereb Hub. Carrying on.", file=sys.stderr, flush=True)
        return
    if info["protocol_version"] != CEREB_PROTOCOL_VERSION:
        print(f"[{tool}] WARNING: the Hub speaks protocol {info['protocol_version']}, this tool "
              f"{CEREB_PROTOCOL_VERSION}", file=sys.stderr, flush=True)
    if info["mode"] == want:
        return
    presses = _HUB_MODE_PRESSES.get(want, 1)
    sys.exit(f"[{tool}] error: the Hub on {port} ({describe_hub(info)}) is in {info['mode']} mode; "
             f"{tool} needs {want} mode. Switch it on the Hub's dashboard, or with its BOOT button: "
             f"hold 3 s (Configuration Mode), press {presses}x ({want}), hold 2 s.")


# --- simulated congestion (docs/history/latency-improvement.md, "Layer 1") ---

IMPAIR_OFF = {"enabled": False, "service_ms": 0.0, "jitter_ms": 0.0, "retry_pct": 0,
              "max_retries": 0, "retry_ms": 0.0, "loss_pct": 0.0}


def parse_impair_spec(text: str) -> dict:
    """'off', or e.g. 'service=6 jitter=4 retry=30x8@2 loss=0.5' (ms, ms, % x count @ first
    backoff ms -- doubling per retry, % lost). Missing keys are 0. Raises ValueError."""
    text = text.strip()
    if text in ("off", "0", ""):
        return dict(IMPAIR_OFF)
    cfg = dict(IMPAIR_OFF, enabled=True)
    for item in text.replace(",", " ").split():
        key, _, value = item.partition("=")
        if key == "service":
            cfg["service_ms"] = float(value)
        elif key == "jitter":
            cfg["jitter_ms"] = float(value)
        elif key == "loss":
            cfg["loss_pct"] = float(value)
        elif key == "retry":
            pct, _, rest = value.partition("x")
            count, _, first = rest.partition("@")
            cfg["retry_pct"] = int(pct)
            cfg["max_retries"] = int(count or 1)
            cfg["retry_ms"] = float(first or 1)
        else:
            raise ValueError(f"unknown impairment key '{key}' (service, jitter, retry, loss)")
    for k, hi in (("service_ms", 65), ("jitter_ms", 65), ("retry_ms", 65), ("loss_pct", 100),
                  ("retry_pct", 100), ("max_retries", 10)):
        if not 0 <= cfg[k] <= hi:
            raise ValueError(f"{k} must be 0-{hi}")
    return cfg


def encode_impair(cfg: dict) -> bytes:
    return struct.pack("<BHHBBHHB", 1 if cfg["enabled"] else 0, round(cfg["service_ms"] * 1000),
                       round(cfg["jitter_ms"] * 1000), cfg["retry_pct"], cfg["max_retries"],
                       round(cfg["retry_ms"] * 1000), round(cfg["loss_pct"] * 10), 0)


def decode_impair(payload: bytes) -> dict:
    en, svc, jit, rpct, rmax, rus, loss, _ = struct.unpack("<BHHBBHHB", payload[:12])
    return {"enabled": bool(en), "service_ms": svc / 1000, "jitter_ms": jit / 1000,
            "retry_pct": rpct, "max_retries": rmax, "retry_ms": rus / 1000, "loss_pct": loss / 10}


def describe_impair(cfg: dict) -> str:
    if not cfg["enabled"]:
        return "off"
    return (f"service={cfg['service_ms']:g} jitter={cfg['jitter_ms']:g} "
            f"retry={cfg['retry_pct']}x{cfg['max_retries']}@{cfg['retry_ms']:g} loss={cfg['loss_pct']:g}")


# --- read subscriptions (docs/history/latency-improvement.md) ---

def encode_read_subscribe(sub_id: int, period_ms: int, request: bytes) -> bytes:
    """HubReadSubscribePacket (config.h): repeat `request` every period_ms, 0 cancels."""
    return struct.pack("<BBBIBHB", MSG_HUB_READ_SUBSCRIBE, CEREB_PROTOCOL_VERSION, 0, 0, sub_id,
                       period_ms, len(request)) + request


def decode_read_publish(payload: bytes) -> dict:
    """HubReadPublishPacket -> {"sub_id", "seq", "node_us", "data"}."""
    node_us = struct.unpack("<I", payload[3:7])[0]
    sub_seq, data_len = payload[7], payload[8]
    return {"sub_id": sub_seq >> 6, "seq": sub_seq & 0x3F, "node_us": node_us,
            "data": bytes(payload[9:9 + data_len])}
