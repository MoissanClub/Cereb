// Project Cereb -- ESP-NOW peer discovery, pairing, pose streaming, and heartbeat-based
// clock-offset tracking (docs/architecture.md §§ 3.2, 4.2, 5). Drives a PairedArm (the SO-101,
// or the mock arm for tests with two bare boards).
//
// Roles: a node's pinned role (settings "role_pinned", saved in NVS) decides who leads; two
// Auto nodes settle it by MAC comparison, the lower MAC leading. The spec's pair button,
// RSSI threshold and web pairing were never built: the pinned role and the group number are
// the pairing controls. The MSG_PAIR_BIND / MSG_PAIR_CONFIRM handshake binds the two MACs.
#pragma once

#include <esp_now.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "config.h"
#include "../paired/paired_arm.h"

class HubClient;  // see hub_client.h -- an independent ESP-NOW relationship (section 3.4),
                  // deliberately decoupled from the leader-follower pairing below

class PairedMesh {
 public:
  // Call once from setup(), after the radio is up in Run Mode (WiFi.mode(WIFI_STA),
  // radioBegin(), on its channel): ESP-NOW runs on that channel (docs/architecture.md §4.3).
  // pinned_role: ROLE_UNCONFIGURED means "Auto" (today's MAC-comparison negotiation, or defer
  // to a peer's pinned role if it announces one); ROLE_LEADER/ROLE_FOLLOWER skip negotiation
  // entirely, per the web-UI-settable override in settings_store.h.
  // `arm` may be null (wireless mode: ESP-NOW transport only, no paired peer).
  bool begin(PairedArm *arm, DeviceType device_type, Role pinned_role);

  // Call every loop() tick. Non-blocking.
  void update();

  Role role() const { return role_; }
  bool isPaired() const { return paired_; }
  // A peer is being bound but the handshake hasn't finished (radio_channel.h stays put meanwhile).
  bool pairingInProgress() const { return peer_added_ && !paired_; }
  const uint8_t *peerMac() const { return peer_mac_; }
  uint8_t jointCount() const { return joint_count_; }
  int32_t clockOffsetUs() const { return clock_offset_us_; }
  // Most recent ESP-NOW round-trip time to our peer, network-only (peer's own turnaround
  // subtracted out) -- derived from the same heartbeat exchange as clockOffsetUs(), updated
  // on the same ~1Hz cadence.
  int32_t roundTripUs() const { return round_trip_us_; }

  // Latest follower present positions (normalized hundredths), from the same feedback packets.
  const int16_t *feedbackPosition() const { return feedback_position_; }

  // One-line paired-mode summary (role, pairing, stream counts, follower soft start) for [status],
  // and the arm's read-only diagnostics for the "check" serial command.
  void printStatus();
  void printCheck() { if (arm_) arm_->printCheck(); }

  // HubClient gets first look at every received packet (set from main.cpp after both are
  // constructed) since ESP-NOW only allows one registered receive callback process-wide --
  // this is that single dispatch point, not a second callback registration.
  void setHubClient(HubClient *hub_client) { hub_client_ = hub_client; }

  // V2's "wireless" node mode (settings_store.h's NODE_MODE_WIRELESS) needs this class purely
  // as ESP-NOW transport (esp_now_init() + the one process-wide receive callback, so
  // HubClient's traffic has somewhere to arrive) with none of the Leader/Follower pairing
  // state machine -- there's no peer to pair with in that mode at all. Defaults to true
  // (today's only behavior); set false before begin() to suppress beaconing/bind/confirm
  // entirely while still dispatching to hub_client_.
  void setPairingEnabled(bool enabled) { pairing_enabled_ = enabled; }

  // micros() at which the packet now being handled arrived (for HubClient's heartbeat timing).
  uint32_t currentRxUs() const { return rx_us_; }
  uint32_t otherGroupPackets() const { return other_group_rx_; }

 private:
  // The ESP-NOW receive callback runs in the WiFi task -- on the dual-core ESP32 (the Waveshare
  // HAT) in parallel with loop(), on the C3 preempting it. It only copies each packet into
  // rx_queue_; update() drains the queue and handles every packet from loop() context, so
  // pairing/registration state, the arm and the bus are only ever touched from there.
  static void onDataRecvTrampoline(const uint8_t *mac_addr, const uint8_t *data, int data_len);
  static void onDataSentTrampoline(const uint8_t *mac_addr, esp_now_send_status_t status);

  // Pose and feedback stream as broadcasts (no MAC ACK, no retries: a lost frame is replaced by
  // the next one 20 ms later), one on the air at a time -- a tick whose previous frame is still
  // being sent skips its frame rather than queueing a stale one (docs/history/latency-improvement.md).
  bool streamSlotFree();
  void streamSent();
  volatile bool stream_in_flight_ = false;
  uint32_t      stream_sent_ms_ = 0;
  uint32_t      stream_skipped_ = 0;
  // Follower: drop a pose older than one already received (sequence_id).
  bool          have_pose_seq_ = false;
  uint32_t      last_pose_seq_ = 0;
  uint32_t      poses_stale_ = 0;
  // Follower: a pose's arrival (radio callback) to its servo write done, since the last status line.
  uint32_t      apply_us_sum_ = 0, apply_us_max_ = 0, apply_count_ = 0;
  void drainReceivedPackets();
  void handleReceivedPacket(const uint8_t *mac_addr, const uint8_t *data, int data_len);
  // True if we should be the one sending MSG_PAIR_BIND to a peer that announced
  // peer_announced_role in its beacon; false if we should instead wait for its bind. Returns
  // false (and logs) on a pin/pin conflict (both sides pinned to the same role) too --
  // callers must separately check isPinConflict() to tell "wait" from "conflict, don't pair".
  bool shouldInitiatePairing(Role peer_announced_role, const uint8_t *peer_mac) const;
  bool isPinConflict(Role peer_announced_role) const;
  // Falls back to UNPAIRED if no packet has arrived from peer_mac_ in kPeerTimeoutMs -- a
  // paired unit otherwise has no way to notice its peer rebooted (section 5's documented
  // Phase 1 gap), since nothing else ever clears paired_ once set.
  void checkPeerTimeout();
  // Shared reset logic for checkPeerTimeout() and the immediate-reaction path in
  // handleReceivedPacket() (a current peer beaconing as unconfigured, i.e. it just rebooted).
  void unpairDueToPeerLoss(const char *reason);
  void giveUpBinding();  // no CONFIRM within kBindTimeoutMs
  // Critical-section-guarded accessors for last_peer_rx_ms_ -- see that member's comment for
  // why a plain read/write isn't safe across the ESP-NOW callback and update()'s task contexts.
  void markPeerRxNow();
  uint32_t lastPeerRxMs();

  void broadcastBeacon();
  void addPeerIfNeeded(const uint8_t *mac);
  void sendPairBind(const uint8_t *mac);
  void sendPairConfirm(const uint8_t *mac);
  void sendPose();
  void sendHeartbeatPing();
  void sendHeartbeatReply(const uint8_t *mac, uint32_t origin_ts, uint32_t peer_recv_ts);
  void applyHeartbeatOffset(uint32_t t1_echoed, uint32_t t2_peer_recv, uint32_t t3_peer_send);

  static PairedMesh *instance_;  // ESP-NOW's C-style callback has no user-data pointer in
                                 // this framework version, so this is the standard
                                 // single-instance trampoline pattern.

  // Pose/feedback streams and the arm side of pairing (docs/architecture.md §6.5), all from
  // update() in loop() context: the receive callback only records what arrived.
  void setUpArmForRole();
  bool applyNewPose();  // true if it wrote a pose
  void followerTick();

  PairedArm *arm_ = nullptr;
  // Set when pairing completes, handled further down update(): a leader goes
  // passive (torque off), a follower engages (goal = present, torque on, soft start). A peer loss
  // changes nothing on the arm -- a follower holds its last position.
  volatile bool role_setup_pending_ = false;
  bool arm_engaged_ = false;
  uint32_t last_arm_retry_ms_ = 0;
  uint32_t consecutive_arm_errors_ = 0;
  uint32_t last_feedback_rx_ms_ = 0;  // leader: when feedback last arrived
  void checkArm(uint32_t now_ms);
  void countArmResult(bool ok);
  // Latest leader pose (normalized hundredths), written by handleReceivedPacket().
  int16_t  target_[CEREB_MAX_JOINTS] = {0};
  uint8_t  target_joints_ = 0;
  bool     target_new_ = false;
  portMUX_TYPE target_mux_ = portMUX_INITIALIZER_UNLOCKED;
  uint32_t poses_sent_ = 0, poses_received_ = 0, feedback_sent_ = 0, feedback_received_ = 0;
  uint32_t arm_errors_ = 0;
  uint8_t        joint_count_ = 0;
  DeviceType     device_type_ = DEVICE_MOCK;

  Role    role_ = ROLE_UNCONFIGURED;
  Role    pinned_role_ = ROLE_UNCONFIGURED;  // ROLE_UNCONFIGURED = Auto, see begin()
  bool    pairing_enabled_ = true;  // see setPairingEnabled()
  bool    paired_ = false;
  uint8_t peer_mac_[6] = {0};
  bool    peer_added_ = false;
  bool    logged_pin_conflict_ = false;  // rate-limit the pin-conflict log line

  uint32_t sequence_id_ = 0;
  uint32_t feedback_sequence_id_ = 0;  // separate counter -- a distinct stream from pose
  int32_t  clock_offset_us_ = 0;  // Our clock minus the peer's, learned via heartbeat (section 4.2)
  int32_t  round_trip_us_ = 0;    // Latest arm-to-arm ESP-NOW round-trip time, see roundTripUs()

  uint32_t last_beacon_ms_ = 0;
  uint32_t bind_started_ms_ = 0;      // the first MSG_PAIR_BIND to peer_mac_ (kBindTimeoutMs)
  uint32_t last_bind_resend_ms_ = 0;  // MSG_PAIR_BIND has no ack/retry of its own -- resend on
                                      // the same cadence as beaconing until CONFIRM arrives
  uint32_t last_pose_ms_ = 0;
  uint32_t last_feedback_ms_ = 0;
  uint32_t last_heartbeat_ms_ = 0;
  uint32_t last_heartbeat_sent_ts_us_ = 0;  // T1 of the most recent outstanding ping

  // Last time ANY packet arrived from peer_mac_ while paired, set fresh the instant pairing
  // completes (see checkPeerTimeout()). Written from the ESP-NOW receive callback's task
  // context, read from update()'s (loop()'s) task context -- a plain read-then-subtract here
  // was a real, confirmed bug: the receive-callback task can preempt between the "read
  // millis()" and "read last_peer_rx_ms_" halves of that expression (even on this single
  // core -- FreeRTOS preemption isn't a multi-core-only concern) and update
  // last_peer_rx_ms_ to something newer in between, making the computed delta go negative and
  // wrap to ~UINT32_MAX, which instantly exceeds kPeerTimeoutMs and fires a false disconnect --
  // reproduced on the bench via added Serial.printf instrumentation, worse under heavier
  // traffic (more packets = more chances to land in the race window), which is exactly what
  // made this surface once the Hub (section 3.4) added more traffic. Fixed with a critical
  // section around every read and write, same portMUX_TYPE pattern as hub_firmware's
  // NodeRegistry.
  uint32_t last_peer_rx_ms_ = 0;
  portMUX_TYPE last_peer_rx_mux_ = portMUX_INITIALIZER_UNLOCKED;

  int16_t  feedback_position_[CEREB_MAX_JOINTS] = {0};

  HubClient *hub_client_ = nullptr;

  struct RxEvent {
    uint8_t  mac[6];
    uint8_t  len;
    uint32_t rx_us;  // micros() in the callback: heartbeat timing must not include queueing
    uint8_t  data[250];  // ESP_NOW_MAX_DATA_LEN
  };
  QueueHandle_t rx_queue_ = nullptr;
  uint32_t      rx_us_ = 0;  // rx_us of the packet being handled, see currentRxUs()
  volatile uint32_t rx_dropped_ = 0;  // queue full (counted like radio loss)
  volatile uint32_t other_group_rx_ = 0;  // packets from another group (PacketHeader.group), dropped
};
