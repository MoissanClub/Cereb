// Project Cereb -- shared pin definitions, constants, and wire-protocol packet structures.
// See ../../docs/ (boards.md §2, protocol.md §4, architecture.md §6) for the design this implements.
#pragma once

#include <Arduino.h>

// -----------------------------------------------------------------------------------------
// Board (docs/boards.md §2.3): pins and features per board, one header each in
// include/boards/, chosen by platformio.ini's env through a CEREB_BOARD_* build flag.
// Each defines CEREB_BOARD_ID/_NAME, CEREB_HARDWARE_VERSION_DEFAULT, CEREB_NATIVE_USB,
// PIN_MOTOR_BUS_TX/_RX, PIN_MOTOR_BUS_DIR/_RX_ENABLE (-1: the board switches the bus by
// itself), PIN_STATUS_LED (-1: none), PIN_BOOT_BUTTON, and CEREB_HAS_CAN / CEREB_HAS_RS485 (1 when
// the board has that motor bus; a CAN board also defines PIN_CAN_TX/_RX).
// -----------------------------------------------------------------------------------------
#if defined(CEREB_BOARD_WS_BUS_SERVO_HAT_A)
#include "boards/ws_bus_servo_hat_a.h"
#elif defined(CEREB_BOARD_SEEED_BUS_SERVO_XIAO_C5)
#include "boards/seeed_bus_servo_xiao_c5.h"
#elif defined(CEREB_BOARD_SEEED_BUS_SERVO_XIAO_C3)
#include "boards/seeed_bus_servo_xiao_c3.h"
#elif defined(CEREB_BOARD_CEREB_CARRIER_V2_C5)
#include "boards/cereb_carrier_v2_c5.h"
#elif defined(CEREB_BOARD_CEREB_CARRIER_V2_C3)
#include "boards/cereb_carrier_v2_c3.h"
#else
#error "No board selected: build one of platformio.ini's envs (each sets a CEREB_BOARD_* flag)"
#endif

// Serial's baud rate. Ignored on native-USB boards (the C3s); on a USB-UART board (the HAT's
// CH343) it is the real wire speed, so host tools open the Hub/node port at this rate.
#define CEREB_HOST_SERIAL_BAUD 921600

// -----------------------------------------------------------------------------------------
// Wire Protocol Version (docs/protocol.md §4)
// -----------------------------------------------------------------------------------------
#define CEREB_PROTOCOL_VERSION 4  // 2: normalized paired-mode pose, per-joint feedback; 3: signed load/speed;
                                  // 4: PacketHeader.group

// ESP-NOW transmit rate on 2.4 GHz (a wifi_phy_rate_t, set per peer after esp_now_init()):
// 6 Mbps OFDM, ~0.35 ms on air for 250 bytes against ~2.2 ms at 1 Mbps 802.11b. 1 Mbps (ESP-IDF's
// own default, until 2026-10-29) is ~8 dB more sensitive but can't carry a CAN arm: PiPER's
// traffic got 61% through with 300 ms round trips, 6 Mbps 100% with ~1 ms (radio probe,
// docs/history/measurements.md). Against outside interference bursts the two did about the same
// (2026-10-17). Receivers take any rate. Build with -D CEREB_ESPNOW_PHY_RATE=WIFI_PHY_RATE_1M_L
// for the longer range.
#ifndef CEREB_ESPNOW_PHY_RATE
#define CEREB_ESPNOW_PHY_RATE WIFI_PHY_RATE_6M
#endif
// The same on 5 GHz (dual-band boards, settings "wifi_band"): 6 Mbps OFDM, the band's lowest and
// most sensitive rate (802.11b's 1 Mbps doesn't exist there).
#ifndef CEREB_ESPNOW_PHY_RATE_5G
#define CEREB_ESPNOW_PHY_RATE_5G WIFI_PHY_RATE_6M
#endif

#pragma pack(push, 1)

enum MessageType : uint8_t {
  MSG_HEARTBEAT        = 0x01,
  MSG_PAIRED_POSE      = 0x02,
  MSG_PAIRED_FEEDBACK  = 0x03,  // Follower -> Leader, 50 Hz: per joint position, load, speed
  // 0x04 was a torque-limit command for a paired leader, and 0x33 a node's status for a Hub;
  // nothing could send or receive them in practice and they were removed (2026-11-29). 0x10-0x13
  // (calibration read/write) and 0x21 (pair offer) were reserved by the original spec and never
  // used. Don't reuse any of them.
  MSG_PAIR_DISCOVERY   = 0x20,
  MSG_PAIR_BIND        = 0x22,
  MSG_PAIR_CONFIRM     = 0x23,
  // Hub Bridge (docs/architecture.md §3.4) -- a third, independent ESP-NOW relationship a
  // node maintains alongside its (unchanged) leader-follower pairing above. Hub broadcasts
  // ANNOUNCE; a Run Mode node REGISTERs; Hub replies REGISTER_ACK with an assigned index.
  MSG_HUB_ANNOUNCE     = 0x30,
  MSG_HUB_REGISTER     = 0x31,
  MSG_HUB_REGISTER_ACK = 0x32,
  MSG_HUB_HEARTBEAT    = 0x34,  // Node <-> Hub clock-offset exchange (section 4.2.3) -- reuses
                                // HeartbeatPacket's layout and the exact T1-T4 math from the
                                // existing node-to-node heartbeat (section 4.2), just between
                                // a different pair of clocks. A distinct msg_type (not
                                // MSG_HEARTBEAT) so PairedMesh's own node-to-node heartbeat
                                // handling and HubClient's handling can never collide.
  // V2 architecture, "wireless" node mode (docs/architecture.md §3.4 / 6.5) -- a node in
  // wireless mode has no Leader/Follower pairing at all; it's a transparent PC<->Hub<->Node
  // tunnel straight onto the node's own motor bus, same opaque-byte-relay principle as "wired"
  // mode's direct USB<->motor-bus passthrough, just with the Hub<->ESP-NOW hop in between.
  // Reused verbatim in both directions (PC->node request, node->PC response) -- the direction
  // is implied by which side sends it.
  MSG_HUB_RAW_RELAY   = 0x35,
  // Read subscriptions (docs/history/latency-improvement.md): instead of being asked for the same read
  // every 33 ms, a node repeats it on its own bus and broadcasts each reply.
  MSG_HUB_READ_SUBSCRIBE = 0x36,  // PC -> node via the Hub (unicast, reliable)
  MSG_HUB_READ_PUBLISH   = 0x37,  // node -> Hub, broadcast: no MAC ACK, no retries
  MSG_HUB_GOAL_BROADCAST = 0x38,  // Hub -> node, broadcast: one goal write, newest wins
  // Wireless CAN (docs/wireless-can.md): a node's CAN bus through the Hub, frames in batches.
  MSG_HUB_CAN_FRAMES   = 0x39,  // both ways, unicast: HubCanFramesPacket
  MSG_HUB_CAN_CONTROL  = 0x3A,  // PC -> node request, node -> PC reply: HubCanControlPacket/_Reply
  // 0xFF was reserved for an emergency stop that was never built (docs/roadmap.md); don't reuse it.
};

// Open-ended registry (docs/architecture.md §6.1) -- add new entries here, nowhere else,
// when a new device is brought up (plus its corresponding profile JSON, section 6.2).
enum DeviceType : uint8_t {
  DEVICE_SO101_ARM = 0x01,  // Feetech STS3215, 6 DOF
  DEVICE_LEAP_HAND = 0x02,  // Dynamixel XC330, 16 DOF
  DEVICE_OTHER     = 0x03,  // any other robot (wired and wireless modes relay any servo bus): a
                            // label for the node list; not runnable in paired mode
  DEVICE_CAN_BUS   = 0x10,  // a node relaying its CAN bus (wireless CAN), whatever arm is on it:
                            // reported in MSG_HUB_REGISTER so the PC bridge offers slcan for it
  DEVICE_MOCK      = 0xFE,  // Phase 1 bring-up target, no real motors (not part of the spec's
                            // production registry -- used only for firmware development before
                            // the AHC126 buffer ICs arrive, see docs/history/bring-up-notes.md §7)
};

enum MotorProtocolType : uint8_t {
  PROTOCOL_DYNAMIXEL_P2 = 0x01,
  PROTOCOL_FEETECH_STS  = 0x02,
  PROTOCOL_MOCK         = 0xFE,  // Phase 1 stand-in, see MotorProtocolType note above
};

enum Role : uint8_t {
  ROLE_UNCONFIGURED = 0,
  ROLE_LEADER       = 1,
  ROLE_FOLLOWER     = 2,
};

#define CEREB_MAX_JOINTS 16

// Shared by every packet below (embedded as the first member -- #pragma pack(1) gives the
// identical byte layout as if the fields were written out flat).
// This board's group number (settings_store.h CerebSettings::group), set at boot. Every packet
// sent carries it in PacketHeader.group; every receive path drops packets from another group.
extern uint8_t g_cereb_group;

struct PacketHeader {
  uint8_t  msg_type;
  uint8_t  protocol_version;
  uint8_t  group;         // Sender's group number (settings "group", 0-255). Boards only accept
                          // packets from their own group, so several Hub/node sets can share
                          // the air without pairing or registering across sets.
  uint32_t timestamp_us;  // Sender's local esp_timer_get_time() at construction (monotonic
                          // microsecond counter, NOT wall-clock). Wraps every ~71.6 min --
                          // compare via subtraction/delta, same convention as sequence_id.
};

// Leader -> Follower pose, 50Hz. Positions are lerobot-normalized joint values
// (paired/arm_calibration.h: -100..100, gripper 0..100) in hundredths, so they mean the same on
// both arms whatever each arm's calibrated range. Sent truncated to joint_count entries:
// kPairedPoseHeaderLen + joint_count * 2 bytes (23 for an SO-101).
struct PairedPosePacket {
  PacketHeader header;  // header.msg_type = MSG_PAIRED_POSE
  uint32_t sequence_id;
  uint8_t  joint_count;
  int16_t  positions[CEREB_MAX_JOINTS];
};
constexpr size_t kPairedPoseHeaderLen = sizeof(PacketHeader) + 4 + 1;

// Follower -> Leader state, 50Hz: per joint its present position (normalized hundredths, as
// above) and signed load and speed in raw servo units -- the sign is the direction (Feetech:
// Present_Load -1000..1000 in 0.1% of max torque, Present_Velocity in position steps/s).
// Interleaved per joint so it can be sent truncated: kPairedFeedbackHeaderLen + joint_count * 6
// bytes (47 for an SO-101). The leader caches load/speed magnitudes for Host-PC torque feedback
// (section 4.1), which works on magnitudes.
struct PairedJointState {
  int16_t position;
  int16_t load;
  int16_t speed;
};
struct PairedFeedbackPacket {
  PacketHeader header;  // header.msg_type = MSG_PAIRED_FEEDBACK
  uint32_t sequence_id;
  uint8_t  joint_count;
  PairedJointState joints[CEREB_MAX_JOINTS];
};
constexpr size_t kPairedFeedbackHeaderLen = sizeof(PacketHeader) + 4 + 1;

// Device Beacon / Discovery Frame
struct BeaconPacket {
  PacketHeader header;  // header.msg_type = MSG_PAIR_DISCOVERY
  uint8_t  role;        // Role enum value
  uint8_t  device_type;
  uint8_t  mac[6];
  int8_t   rssi;
  char     device_name[16];
  bool     is_paired;
  uint8_t  channel;     // the sender's radio channel. Neighbouring channels overlap, so a board
                        // still looking for its leader can hear it from the next channel over:
                        // it moves here before pairing. Added later without a version bump:
                        // older firmware sends the packet without it (kBeaconLenNoChannel).
};
constexpr size_t kBeaconLenNoChannel = sizeof(BeaconPacket) - 1;

// Heartbeat / Clock-Sync Packet (docs/architecture.md §4.2). Doubles as liveness ping and
// the periodic round-trip clock-offset exchange.
struct HeartbeatPacket {
  PacketHeader header;  // header.timestamp_us = T1 (fresh ping) or T3 (a reply)
  uint32_t     peer_receive_timestamp_us;  // T2, 0 if unsolicited
  uint32_t     echo_timestamp_us;          // echoes the original T1, 0 if unsolicited
};

// Hub Bridge packets (docs/architecture.md §3.4). ANNOUNCE is a broadcast beacon a Run Mode
// node listens for; it carries the Hub's channel, as BeaconPacket does (older Hubs send the
// header alone).
struct HubAnnouncePacket {
  PacketHeader header;  // msg_type = MSG_HUB_ANNOUNCE
  uint8_t  channel;     // the Hub's radio channel
};

struct HubRegisterPacket {
  PacketHeader header;  // msg_type = MSG_HUB_REGISTER
  uint8_t  device_type;
  uint8_t  joint_count;
  char     device_name[16];
  uint8_t  role;        // Role: the node's pinned Leader/Follower setting (ROLE_UNCONFIGURED =
                        // Auto), so the PC can tell arms apart via the Hub's node list.
  // Sender's MAC is read from ESP-NOW's own mac_addr callback parameter -- not duplicated here.
};

struct HubRegisterAckPacket {
  PacketHeader header;  // msg_type = MSG_HUB_REGISTER_ACK
  uint8_t  node_index;  // Hub-assigned, 0-based; stable for this Hub boot session only
};

// V2 "wireless" node mode (docs/architecture.md §6.5): an opaque byte relay between PC<->Hub
// and a node's own motor bus, carrying whatever protocol (Feetech, Dynamixel, anything else)
// the host side already speaks -- this layer never parses it. Capacity is ESP-NOW's own
// 250-byte ceiling minus this struct's own header/status/length overhead; `ok` signals
// success/failure explicitly (too-large, unreachable node, bus timeout) rather than letting a
// rejected request look like a silent drop or a plain timeout. Unfragmented by design (no real
// host SDK traffic existed to test against when this was built) -- validated since against
// REAL SO-101 (STS3215) sync_write/sync_read packets generated by lerobot's actual
// feetech-servo-sdk (host/test_so101_raw_relay.py): sync_write(Goal_Position, 6 servos)=26B,
// sync_write(Position+Time+Velocity, 6 servos)=50B, sync_read request=14B -- all comfortably
// under this cap, so fragmentation isn't needed for this arm's actual command traffic.
constexpr size_t kMaxRawRelayPayload = 250 - sizeof(PacketHeader) - 2;  // -1 ok, -1 data_len

// No servo answering is not an error here: the node returns RELAY_OK with no data, as a wired
// adapter would deliver nothing, and the host's SDK reports its own timeout.
enum RawRelayStatus : uint8_t {
  RELAY_OK               = 0,
  RELAY_ERR_TOO_LARGE    = 1,  // request exceeds kMaxRawRelayPayload -- rejected by the node
  RELAY_ERR_UNREACHABLE  = 2,  // target node_index not registered with the Hub -- answered by
                               // the Hub itself, at once
  // 3 was RELAY_ERR_BUS_TIMEOUT, defined but never sent; don't reuse it.
};

// Set in a PC->node request's `ok` byte: "no acknowledgement wanted". For an instruction no
// servo answers (a broadcast write), the node then sends no response frame at all. The PC sends
// such writes without waiting (docs/history/latency-improvement.md), so an acknowledgement would only
// take airtime from the replies that matter. Ignored for anything a servo answers. Older nodes
// ignore the flag (and acknowledge); older PCs never set it.
constexpr uint8_t RELAY_REQ_NO_ACK = 0x80;
// Also in a request's `ok` byte: the PC allows the Hub to send this goal write by broadcast
// (MSG_HUB_GOAL_BROADCAST) -- no MAC ACK, no retries, a lost one replaced by the next. Only
// honored for a replaceable goal write (servo_packet_kind.h) also marked RELAY_REQ_NO_ACK.
constexpr uint8_t RELAY_REQ_BROADCAST_OK = 0x40;

// Read subscriptions (MSG_HUB_READ_SUBSCRIBE / _PUBLISH). A node holds up to
// kMaxReadSubscriptions; one lapses after kReadSubscriptionLifetimeMs unless the PC re-sends it.
constexpr uint8_t  kMaxReadSubscriptions = 4;
constexpr uint32_t kReadSubscriptionLifetimeMs = 3000;

// PC -> node: repeat `data` (a raw servo read) on the bus every period_ms and publish each
// reply; period_ms 0 cancels subscription `sub_id`.
struct HubReadSubscribePacket {
  PacketHeader header;
  uint8_t  sub_id;     // 0..kMaxReadSubscriptions-1
  uint16_t period_ms;
  uint8_t  data_len;
  uint8_t  data[250 - sizeof(PacketHeader) - 4];
};

// node -> Hub, broadcast: one reply. header.timestamp_us = when the node read the bus.
// sub_seq = sub_id << 6 | a 6-bit sequence number (gaps show lost publishes).
struct HubReadPublishPacket {
  PacketHeader header;
  uint8_t  sub_seq;
  uint8_t  data_len;
  uint8_t  data[250 - sizeof(PacketHeader) - 2];
};

// Hub -> node, broadcast: a goal write for one node. `target` is that node's MAC (every other
// node ignores the frame); `seq` counts up per node, and a node applies only a goal newer than
// the last one it applied -- a repeat or a late frame is dropped.
struct HubGoalBroadcastPacket {
  PacketHeader header;
  uint8_t  target[6];
  uint16_t seq;
  uint8_t  data_len;
  uint8_t  data[250 - sizeof(PacketHeader) - 9];
};

struct HubRawRelayPacket {
  PacketHeader header;  // msg_type = MSG_HUB_RAW_RELAY. header.timestamp_us carries a PC-chosen
                        // request sequence number, echoed unchanged in the node's response so
                        // the PC can match responses to (possibly retried) requests.
  uint8_t  ok;          // RawRelayStatus value -- always RELAY_OK on a PC->node request; a
                        // node->PC response sets it to the actual outcome.
  uint8_t  data_len;
  uint8_t  data[kMaxRawRelayPayload];
};

// Wireless CAN (docs/wireless-can.md, section 2): CAN frames in batches, the same layout both
// ways. `records` is packed by transport/can_batch.h (which holds the format and the size limits):
// per frame an info byte (bits 0-3 length, bit 4 extended ID, bit 5 remote), the ID (2 bytes
// standard, 4 extended, little-endian), a 2-byte timestamp when flags bit 0 is set (node -> PC
// only: milliseconds 0-59999 at reception, as slcan's Z1) and the data bytes.
struct HubCanFramesPacket {
  PacketHeader header;  // msg_type = MSG_HUB_CAN_FRAMES
  uint16_t seq;         // per node and direction, +1 per batch: gaps are lost batches
  uint8_t  count;       // frames in records
  uint8_t  flags;       // bit 0: each record carries a timestamp
  uint8_t  records[250 - sizeof(PacketHeader) - 4];
};

enum CanControlOp : uint8_t {
  CAN_CTRL_QUERY = 0,  // reply with the counters, change nothing
  CAN_CTRL_OPEN  = 1,  // open (or reopen with new settings) the channel
  CAN_CTRL_CLOSE = 2,  // close it; closing a closed channel is fine
};
constexpr uint8_t CAN_CTRL_LISTEN_ONLY = 0x01;  // HubCanControlPacket.flags, with OPEN
constexpr uint8_t CAN_CTRL_TIMESTAMPS  = 0x02;  // node -> PC frames carry timestamps

// PC -> node. The PC resends a request until a reply with its seq arrives, so every op is safe
// to repeat.
struct HubCanControlPacket {
  PacketHeader header;  // msg_type = MSG_HUB_CAN_CONTROL
  uint8_t  seq;
  uint8_t  op;          // CanControlOp
  uint8_t  flags;       // CAN_CTRL_LISTEN_ONLY | CAN_CTRL_TIMESTAMPS, with OPEN
  uint32_t bitrate;     // with OPEN; 0 = the node's saved can_bitrate
};

// Node -> PC: the reply to every request, with the channel's state and the node's counters.
enum CanReplyCounter : uint8_t {
  // can_bus.h's CanStats
  CAN_CNT_TX_FRAMES, CAN_CNT_RX_FRAMES, CAN_CNT_TX_FAILED, CAN_CNT_RX_MISSED, CAN_CNT_RX_OVERRUN,
  CAN_CNT_ARB_LOST, CAN_CNT_BUS_ERRORS, CAN_CNT_BUS_OFF_COUNT, CAN_CNT_TEC, CAN_CNT_REC,
  // the radio side
  CAN_CNT_TO_PC_BATCHES,     // batches sent to the Hub
  CAN_CNT_TO_PC_FRAMES,      // frames in them
  CAN_CNT_TO_PC_DROPPED,     // frames dropped: the send queue full or too old (kCanMaxQueueAgeMs)
  CAN_CNT_OFFLINE_DROPPED,   // frames from the bus dropped while no Hub was registered
  CAN_CNT_FROM_PC_BATCHES,   // batches received from the PC
  CAN_CNT_FROM_PC_FRAMES,
  CAN_CNT_FROM_PC_GAPS,      // batches missing from the PC's sequence
  CAN_CNT_TX_REJECTED,       // PC frames refused: channel closed or listen-only
  CAN_CNT_TX_DROPPED,        // PC frames dropped: the node's TX queue full
  CAN_CNT_COUNT
};
enum CanBusStateCode : uint8_t { CAN_STATE_STOPPED, CAN_STATE_RUNNING, CAN_STATE_BUS_OFF, CAN_STATE_RECOVERING };

struct HubCanControlReply {
  PacketHeader header;  // msg_type = MSG_HUB_CAN_CONTROL
  uint8_t  seq;         // the request's
  uint8_t  op;          // the request's
  uint8_t  ok;          // 1 = done (an OPEN can fail: unsupported bit rate, driver error)
  uint8_t  flags;       // as the request's, for the channel now; bit 7: open
  uint8_t  state;       // CanBusStateCode
  uint32_t bitrate;     // the channel's (or, closed, the default)
  uint32_t counters[CAN_CNT_COUNT];
};
constexpr uint8_t CAN_CTRL_IS_OPEN = 0x80;

#pragma pack(pop)
