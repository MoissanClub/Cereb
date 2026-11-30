# Wire protocol

What Cereb boards send each other over ESP-NOW, and what a Hub and the PC send over USB.
**`firmware/include/config.h` is the source of truth**: it holds every packet struct with comments
on each field. This page is the map; `tools/check_protocol_doc.py` (run by `tools/check.sh`)
fails when a message type or packet struct in config.h is missing here.

**Protocol version: 4**

- **History:** 2 normalized the paired-mode pose and added per-joint feedback; 3 made load and
  speed signed; 4 added `PacketHeader.group`. Later additions that older boards tolerate came
  without a version change: the channel byte at the end of `BeaconPacket` and
  `HubAnnouncePacket`, and the request flags in `HubRawRelayPacket.ok`.
- **Compatibility:** boards drop packets of another protocol version, so update every board
  together when it changes; the [CHANGELOG](../CHANGELOG.md) says when.

## 4. Radio packets (ESP-NOW)

All structs are packed (`#pragma pack(1)`), little-endian, and at most 250 bytes (ESP-NOW's
limit). Every packet starts with a `PacketHeader`:

| Field | Size | Meaning |
|---|---|---|
| `msg_type` | 1 | `MessageType`, below |
| `protocol_version` | 1 | `CEREB_PROTOCOL_VERSION`; receivers drop other versions |
| `group` | 1 | the sender's group (setting `group`, 0-255); receivers drop other groups |
| `timestamp_us` | 4 | the sender's microsecond clock when built (wraps every ~72 min); a raw relay uses it for the PC's request sequence number |

### Message types

"B" means broadcast (no acknowledgement, no retries), "U" unicast (ESP-NOW acknowledges and
retries).

| Type | Value | Struct | Sent | Used for |
|---|---|---|---|---|
| `MSG_HEARTBEAT` | 0x01 | `HeartbeatPacket` | U, paired peers, every 1 s | liveness and clock sync (architecture §4.2) |
| `MSG_PAIRED_POSE` | 0x02 | `PairedPosePacket` | B, leader, 50 Hz | joint positions, normalized hundredths; sent truncated to the joint count (23 bytes for an SO-101) |
| `MSG_PAIRED_FEEDBACK` | 0x03 | `PairedFeedbackPacket` (`PairedJointState` per joint) | B, follower, 50 Hz | per joint position, signed load, signed speed (47 bytes for an SO-101) |
| `MSG_PAIR_DISCOVERY` | 0x20 | `BeaconPacket` | B, unpaired node, every 500 ms | pinned role, device type, MAC, channel (architecture §5) |
| `MSG_PAIR_BIND` | 0x22 | `BeaconPacket` | U, initiator, every 500 ms until confirmed | pairing request |
| `MSG_PAIR_CONFIRM` | 0x23 | `BeaconPacket` | U, the other side | pairing accepted |
| `MSG_HUB_ANNOUNCE` | 0x30 | `HubAnnouncePacket` | B, bridge Hub, every 1 s | the Hub is here, on this channel |
| `MSG_HUB_REGISTER` | 0x31 | `HubRegisterPacket` | U, node | device type, joint count, name, pinned role |
| `MSG_HUB_REGISTER_ACK` | 0x32 | `HubRegisterAckPacket` | U, Hub | the node's index (0-7, per Hub boot) |
| `MSG_HUB_HEARTBEAT` | 0x34 | `HeartbeatPacket` | U, node and Hub, every 2 s | liveness and clock sync, node to Hub |
| `MSG_HUB_RAW_RELAY` | 0x35 | `HubRawRelayPacket` | U, both ways | one host instruction to the node's bus, and the reply (up to 241 bytes) |
| `MSG_HUB_READ_SUBSCRIBE` | 0x36 | `HubReadSubscribePacket` | U, PC to node | repeat this read every `period_ms` (0 cancels); lapses after 3 s unless renewed |
| `MSG_HUB_READ_PUBLISH` | 0x37 | `HubReadPublishPacket` | B, node | one reply of a subscribed read |
| `MSG_HUB_GOAL_BROADCAST` | 0x38 | `HubGoalBroadcastPacket` | B, Hub | a goal write for the node with `target`'s MAC; only a newer `seq` is applied |
| `MSG_HUB_CAN_FRAMES` | 0x39 | `HubCanFramesPacket` | U, both ways | a batch of CAN frames (format in `transport/can_batch.h`) |
| `MSG_HUB_CAN_CONTROL` | 0x3A | `HubCanControlPacket`, reply `HubCanControlReply` | U | open, close or query a node's CAN channel; the reply has its state and counters |

**Reserved numbers,** left unassigned: 0x04 (a torque-limit command) and 0x33 (a node's status
to its Hub), removed on 2026-11-29 because nothing could deliver them; 0x10-0x13 (calibration
read/write), 0x21 (pair offer) and 0xFF (emergency stop), reserved by the original spec and never
used.

### Notes per packet

- **Raw relay `ok` byte:** in a reply, a `RawRelayStatus`: `RELAY_OK`, `RELAY_ERR_TOO_LARGE`
  (from the node), or `RELAY_ERR_UNREACHABLE` (from the Hub itself, at once, for a node index it
  doesn't have). No servo answering is not an error: the reply is OK with no data. In a request,
  flags: `RELAY_REQ_NO_ACK` (0x80, no reply wanted for an instruction no servo answers) and
  `RELAY_REQ_BROADCAST_OK` (0x40, the Hub may send this goal write as a `MSG_HUB_GOAL_BROADCAST`).
- **Read publish:** `sub_seq` is `sub_id << 6` plus a 6-bit sequence number, so gaps show lost
  publishes; `timestamp_us` is when the node read its bus.
- **CAN frames:** `seq` counts batches per node and direction; per frame an info byte (length,
  extended, remote), the ID (2 or 4 bytes), an optional 2-byte timestamp (node to PC, as slcan's
  Z1) and the data. Details: [wireless-can.md](wireless-can.md).
- **Beacon and announce channel byte:** a node still looking for its leader or Hub moves to the
  channel it reads there; packets from older firmware without it are accepted.

## USB framing (Hub and PC)

`firmware/src/transport/serial_framing.h` and `host/cereb/hub_serial.py`:

| Bytes | Field |
|---|---|
| 2 | magic `C3 EB` |
| 1 | type: a radio `MessageType` above, or a PC-only type below |
| 1 | node index (0xFF: none, or a monitor capture) |
| 2 | payload length, little-endian (at most 250; 1,500 for USB WiFi packets) |
| n | payload: for radio types, the ESP-NOW packet |
| 2 | 16-bit wrapping sum of type through payload, little-endian |

No escaping: the receiver resynchronizes on the magic bytes and drops a frame left unfinished for
200 ms. The firmware's log lines (`[...]`) travel on the same port between frames, and the host
library separates them.

PC-only types (never on the radio, so they don't change the protocol version):

| Type | Value | Payload |
|---|---|---|
| ping / pong | 0xE0 / 0xE1 | the PC's 8-byte time; the pong adds the Hub's receive and send times |
| node list query / reply | 0xE2 / 0xE3 | count, then per node: index, MAC, device type, joint count, role (bridge mode) |
| Hub info query / reply | 0xE4 / 0xE5 | mode, group, protocol version, MAC, firmware version |
| congestion simulation set / reply | 0xE6 / 0xE7 | 12 bytes (`mesh/link_impairment.h`), for tests |
| USB WiFi packet | 0xE8 | one IPv4 packet (`dongle`, `hotspot`) |
| USB WiFi status | 0xE9 | a JSON status line, once a second |

## Serial in other modes

- **Wired mode:** the USB port is the motor bus itself (or slcan for CAN), no framing.
- **Configuration Mode:** plain text commands on USB (`report`, `scan`, `cantest`, ...;
  [guides/configuring.md](guides/configuring.md)); the dashboard's API is HTTP
  (architecture §3.3).
