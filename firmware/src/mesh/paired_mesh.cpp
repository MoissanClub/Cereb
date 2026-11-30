#include "paired_mesh.h"
#include "espnow_callbacks.h"
#include "radio_channel.h"

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

#include "hub_client.h"
#include "../paired/arm_calibration.h"
#include "cereb_log.h"
#include "../system/diagnostics.h"

namespace {
constexpr uint32_t kBeaconIntervalMs = 500;
constexpr uint32_t kPoseIntervalMs = 20;     // 50Hz
constexpr uint32_t kFeedbackIntervalMs = 20;  // 50Hz, Follower -> Leader: position, load, speed
constexpr uint32_t kHeartbeatIntervalMs = 1000;
// Both sides ping every kHeartbeatIntervalMs regardless of role, so this is the liveness
// signal a paired unit uses to notice its peer disappeared (rebooted, powered off, out of
// range). Widened from 3.5x to 6x (docs/history/measurements.md §4.2.3): with a Hub registered, each
// node also carries registration/status/heartbeat traffic sharing the same channel and core,
// which was observed triggering this timeout as a false positive (sustained congestion, not an
// actual peer loss) more often than with no Hub present. The extra margin trades a slightly
// slower reaction to a genuine peer loss for not misfiring under that added load.
constexpr uint32_t kPeerTimeoutMs = 6000;
// The initiator resends MSG_PAIR_BIND every kBeaconIntervalMs; without a CONFIRM for this long
// (6 binds) it gives the peer up and beacons again. Before, it kept binding a peer that had gone
// (powered off, out of range, paired elsewhere) forever, and a hopping node stayed parked.
constexpr uint32_t kBindTimeoutMs = 3000;
constexpr uint8_t  kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
// Packets waiting for update(). Paired mode brings ~150/s (pose or feedback, heartbeats, beacons,
// Hub traffic); update() runs every loop() pass, but a wireless-mode relay transaction can
// block loop() for up to 45ms (node_mode.cpp).
constexpr UBaseType_t kRxQueueDepth = 24;

// BeaconPacket.channel of a DISCOVERY/BIND/CONFIRM, or 0 from older firmware that doesn't send it.
uint8_t beaconChannel(const uint8_t *data, int data_len) {
  return data_len >= static_cast<int>(sizeof(BeaconPacket)) ? data[offsetof(BeaconPacket, channel)] : 0;
}
}  // namespace

PairedMesh *PairedMesh::instance_ = nullptr;

bool PairedMesh::begin(PairedArm *arm, DeviceType device_type, Role pinned_role) {
  arm_ = arm;
  joint_count_ = arm ? arm->jointCount() : 0;
  if (joint_count_ > CEREB_MAX_JOINTS) joint_count_ = CEREB_MAX_JOINTS;
  device_type_ = device_type;
  pinned_role_ = pinned_role;
  instance_ = this;

  if (pinned_role_ != ROLE_UNCONFIGURED) {
    Log.printf("[paired_mesh] role pinned via settings: %s\n",
                  pinned_role_ == ROLE_LEADER ? "LEADER" : "FOLLOWER");
  }

  if (esp_now_init() != ESP_OK) {
    Log.println("[paired_mesh] esp_now_init failed");
    return false;
  }
  radioSetEspNowRate("paired_mesh");
  rx_queue_ = xQueueCreate(kRxQueueDepth, sizeof(RxEvent));
  espNowRegisterCallbacks(onDataRecvTrampoline, onDataSentTrampoline);

  Log.print("[paired_mesh] own MAC: ");
  Log.println(WiFi.macAddress());
  Log.println("[paired_mesh] beaconing for a peer...");
  return true;
}

void PairedMesh::update() {
  drainReceivedPackets();
  if (!pairing_enabled_) return;  // wireless mode: transport only, see setPairingEnabled()

  if (paired_) checkPeerTimeout();  // may flip paired_ back to false below

  uint32_t now_ms = millis();
  checkArm(now_ms);

  if (!paired_) {
    if (now_ms - last_beacon_ms_ >= kBeaconIntervalMs) {
      last_beacon_ms_ = now_ms;
      broadcastBeacon();
    }
    if (peer_added_ && now_ms - bind_started_ms_ >= kBindTimeoutMs) {
      giveUpBinding();
    } else if (peer_added_ && now_ms - last_bind_resend_ms_ >= kBeaconIntervalMs) {
      last_bind_resend_ms_ = now_ms;
      sendPairBind(peer_mac_);
    }
    return;
  }

  if (role_setup_pending_) {
    role_setup_pending_ = false;
    setUpArmForRole();
  }

  if (role_ == ROLE_LEADER && now_ms - last_pose_ms_ >= kPoseIntervalMs) {
    last_pose_ms_ = now_ms;
    sendPose();
  }

  if (role_ == ROLE_FOLLOWER && now_ms - last_feedback_ms_ >= kFeedbackIntervalMs) {
    last_feedback_ms_ = now_ms;
    followerTick();
  }

  if (now_ms - last_heartbeat_ms_ >= kHeartbeatIntervalMs) {
    last_heartbeat_ms_ = now_ms;
    sendHeartbeatPing();
  }
}

void PairedMesh::unpairDueToPeerLoss(const char *reason) {
  Log.printf("[paired_mesh] %s -- unpairing, will renegotiate\n", reason);
  diag::event("paired: %s -- unpaired", reason);
  esp_now_del_peer(peer_mac_);
  paired_ = false;
  have_pose_seq_ = false;  // a new or restarted leader counts from 0 again
  role_ = ROLE_UNCONFIGURED;
  peer_added_ = false;
  logged_pin_conflict_ = false;  // allow the conflict line to log again if it recurs
  // The arm is left alone: a follower holds its last position (torque on), a leader stays
  // passive. Re-pairing runs setUpArmForRole() again, i.e. a fresh soft start.
  arm_engaged_ = false;
  portENTER_CRITICAL(&target_mux_);
  target_new_ = false;
  portEXIT_CRITICAL(&target_mux_);
  memset(peer_mac_, 0, sizeof(peer_mac_));
}

void PairedMesh::giveUpBinding() {
  char mac[18];
  snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", peer_mac_[0], peer_mac_[1],
           peer_mac_[2], peer_mac_[3], peer_mac_[4], peer_mac_[5]);
  Log.printf("[paired_mesh] no confirm from %s in %lu ms -- giving up, beaconing again\n", mac,
             static_cast<unsigned long>(kBindTimeoutMs));
  diag::event("paired: no confirm from %s, gave up", mac);
  esp_now_del_peer(peer_mac_);
  peer_added_ = false;
  memset(peer_mac_, 0, sizeof(peer_mac_));
}

void PairedMesh::markPeerRxNow() {
  portENTER_CRITICAL(&last_peer_rx_mux_);
  last_peer_rx_ms_ = millis();
  portEXIT_CRITICAL(&last_peer_rx_mux_);
}

uint32_t PairedMesh::lastPeerRxMs() {
  portENTER_CRITICAL(&last_peer_rx_mux_);
  uint32_t v = last_peer_rx_ms_;
  portEXIT_CRITICAL(&last_peer_rx_mux_);
  return v;
}

void PairedMesh::checkPeerTimeout() {
  // Order matters, not just atomicity: read the stored timestamp FIRST, then millis() SECOND.
  // Reversed, this was the actual bug -- if millis() is read first and a newer write to
  // last_peer_rx_ms_ lands before the second read (the ESP-NOW callback's task can preempt
  // here at any point), the "last received" timestamp ends up *after* the "now" snapshot,
  // and the subtraction wraps to ~UINT32_MAX, instantly exceeding kPeerTimeoutMs. Reading the
  // stored value first guarantees any such race can only make it look older, never newer, than
  // a millis() taken afterward -- time only moves forward.
  uint32_t last_rx = lastPeerRxMs();
  uint32_t now = millis();
  if (now - last_rx < kPeerTimeoutMs) return;
  unpairDueToPeerLoss("peer liveness timeout");
}

// Frees the stream slot once a broadcast has gone out (WiFi task context).
void PairedMesh::onDataSentTrampoline(const uint8_t *mac_addr, esp_now_send_status_t) {
  PairedMesh *self = instance_;
  if (self && memcmp(mac_addr, kBroadcastMac, 6) == 0) self->stream_in_flight_ = false;
}

bool PairedMesh::streamSlotFree() {
  // About 1 in 100 broadcasts never gets its send callback (docs/history/latency-improvement.md, step
  // 3): free the slot after 20 ms regardless.
  if (stream_in_flight_ && millis() - stream_sent_ms_ < 20) {
    stream_skipped_++;
    return false;
  }
  return true;
}

void PairedMesh::streamSent() {
  stream_in_flight_ = true;
  stream_sent_ms_ = millis();
}

void PairedMesh::onDataRecvTrampoline(const uint8_t *mac_addr, const uint8_t *data, int data_len) {
  PairedMesh *self = instance_;
  if (!self || !self->rx_queue_ || data_len < static_cast<int>(sizeof(PacketHeader))) return;
  // Sort here, not in loop(): the queue is short, and another group's (or any other ESP-NOW
  // sender's) flood would fill it ahead of our own packets (docs/history/measurements.md,
  // "Congested channel").
  PacketHeader header;
  memcpy(&header, data, sizeof(header));
  if (header.protocol_version != CEREB_PROTOCOL_VERSION) return;  // ignore unknown versions
  if (header.group != g_cereb_group) {  // another set of boards sharing the air
    self->other_group_rx_++;
    return;
  }
  RxEvent event;
  event.rx_us = micros();
  memcpy(event.mac, mac_addr, 6);
  event.len = static_cast<uint8_t>(data_len < static_cast<int>(sizeof(event.data)) ? data_len
                                                                                  : sizeof(event.data));
  memcpy(event.data, data, event.len);
  if (xQueueSend(self->rx_queue_, &event, 0) != pdTRUE) self->rx_dropped_++;
}

void PairedMesh::drainReceivedPackets() {
  if (!rx_queue_) return;
  RxEvent event;
  // Bounded, so a flood can't hold loop() here; what's left waits for the next pass.
  for (UBaseType_t i = 0; i < kRxQueueDepth && xQueueReceive(rx_queue_, &event, 0) == pdTRUE; i++) {
    rx_us_ = event.rx_us;
    handleReceivedPacket(event.mac, event.data, event.len);
  }
}

void PairedMesh::addPeerIfNeeded(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;  // the radio's current channel, which radio_channel.h moves
  // ESP-NOW rides the STA interface on both units even though each also hosts its own
  // SoftAP in this Phase 1 increment (web_gateway.h's documented simplification) -- WIFI_IF_STA
  // is correct here regardless. Revisit once only the confirmed Leader hosts the *shared*
  // SoftAP (section 3.2's actual target); that's a separate change from this interface choice.
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
  radioSetPeerRate(peer.peer_addr);
}

void PairedMesh::broadcastBeacon() {
  addPeerIfNeeded(kBroadcastMac);  // ESP-NOW requires the broadcast address registered too
  BeaconPacket pkt = {};
  pkt.header.msg_type = MSG_PAIR_DISCOVERY;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.role = pinned_role_;  // ROLE_UNCONFIGURED unless a role is pinned via settings_store
  pkt.device_type = device_type_;
  WiFi.macAddress(pkt.mac);
  pkt.rssi = 0;
  strlcpy(pkt.device_name, "cereb", sizeof(pkt.device_name));
  pkt.is_paired = false;
  pkt.channel = radioChannel();
  esp_now_send(kBroadcastMac, reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void PairedMesh::sendPairBind(const uint8_t *mac) {
  // Reuses BeaconPacket's layout (same fields needed) with a different msg_type -- see
  // docs/protocol.md §4 on BeaconPacket; no separate struct defined for BIND/CONFIRM.
  BeaconPacket pkt = {};
  pkt.header.msg_type = MSG_PAIR_BIND;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.role = ROLE_LEADER;  // what we're proposing to become
  pkt.device_type = device_type_;
  WiFi.macAddress(pkt.mac);
  pkt.rssi = 0;
  strlcpy(pkt.device_name, "cereb", sizeof(pkt.device_name));
  pkt.is_paired = false;
  pkt.channel = radioChannel();
  esp_now_send(mac, reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void PairedMesh::sendPairConfirm(const uint8_t *mac) {
  BeaconPacket pkt = {};
  pkt.header.msg_type = MSG_PAIR_CONFIRM;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.role = ROLE_FOLLOWER;
  pkt.device_type = device_type_;
  WiFi.macAddress(pkt.mac);
  pkt.rssi = 0;
  strlcpy(pkt.device_name, "cereb", sizeof(pkt.device_name));
  pkt.is_paired = true;
  pkt.channel = radioChannel();
  esp_now_send(mac, reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

// An arm that isn't ready (no servo power at boot, or it stopped answering mid-run) is read again
// every kArmRetryMs, on a leader and a follower alike; once it answers, a paired node sets it up
// for its role as at pairing: a leader goes passive, a follower engages with a soft start.
constexpr uint32_t kArmRetryMs = 2000;
// Consecutive failed arm reads (50/s) before the arm counts as lost: 0.5 s.
constexpr uint32_t kArmLostErrors = 25;

void PairedMesh::checkArm(uint32_t now_ms) {
  if (!arm_ || now_ms - last_arm_retry_ms_ < kArmRetryMs) return;
  if (arm_->ready()) {
    // A paired arm that answers but isn't engaged: setting it up failed part-way (a follower's
    // engage() couldn't read positions). Nothing else would try again while the leader streams.
    if (paired_ && !role_setup_pending_ && !arm_engaged_) {
      last_arm_retry_ms_ = now_ms;
      Log.println("[paired_mesh] the arm isn't set up for its role -- trying again");
      setUpArmForRole();
    }
    return;
  }
  last_arm_retry_ms_ = now_ms;
  if (!arm_->retry()) return;
  Log.println("[paired_mesh] the arm answers now");
  consecutive_arm_errors_ = 0;
  if (paired_) setUpArmForRole();
}

void PairedMesh::countArmResult(bool ok) {
  if (ok) {
    consecutive_arm_errors_ = 0;
    return;
  }
  arm_errors_++;
  if (++consecutive_arm_errors_ < kArmLostErrors) return;
  Log.println("[paired_mesh] the arm stopped answering -- not streaming, retrying every 2 s");
  diag::event("paired: the arm stopped answering (%lu arm errors so far)",
              static_cast<unsigned long>(arm_errors_));
  arm_engaged_ = false;
  arm_->markLost();
  consecutive_arm_errors_ = 0;
}

void PairedMesh::setUpArmForRole() {
  have_pose_seq_ = false;  // paired just now: take the leader's sequence from here
  last_feedback_rx_ms_ = millis();  // the leader's "no feedback for Ns" counts from pairing
  if (!arm_ || !arm_->ready()) {
    Log.println("[paired_mesh] paired, but the arm isn't ready -- not streaming; retrying "
                   "every 2 s (see 'check')");
    return;
  }
  arm_engaged_ = role_ == ROLE_LEADER ? arm_->makePassive() : arm_->engage();
}

void PairedMesh::sendPose() {
  if (!arm_engaged_) return;
  if (!streamSlotFree()) return;  // the previous pose is still going out
  float normalized[CEREB_MAX_JOINTS];
  if (!arm_->readPose(normalized)) {
    countArmResult(false);
    return;  // skip this tick; the follower holds its last goal
  }
  countArmResult(true);
  PairedPosePacket pkt = {};
  pkt.header.msg_type = MSG_PAIRED_POSE;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.sequence_id = sequence_id_++;
  pkt.joint_count = joint_count_;
  for (uint8_t i = 0; i < joint_count_; i++) pkt.positions[i] = arm_calibration::toWire(normalized[i]);
  streamSent();
  // Broadcast: the follower takes poses only from its paired leader's MAC (the sender address).
  esp_now_send(kBroadcastMac, reinterpret_cast<const uint8_t *>(&pkt),
               kPairedPoseHeaderLen + joint_count_ * sizeof(int16_t));
  poses_sent_++;
}

// Follower: write the newest leader pose to the servos, if one arrived since the last write.
// Called as each pose is handled (from loop(), via the rx queue), so a pose reaches the servos
// within about a millisecond rather than waiting up to 20 ms for the next followerTick().
bool PairedMesh::applyNewPose() {
  if (!arm_engaged_) return false;
  int16_t target[CEREB_MAX_JOINTS];
  bool have_new = false;
  portENTER_CRITICAL(&target_mux_);
  if (target_new_ && target_joints_ == joint_count_) {
    memcpy(target, target_, sizeof(target));
    have_new = true;
  }
  target_new_ = false;
  portEXIT_CRITICAL(&target_mux_);
  if (have_new) {
    float normalized[CEREB_MAX_JOINTS];
    for (uint8_t i = 0; i < joint_count_; i++) normalized[i] = arm_calibration::fromWire(target[i]);
    arm_->writeGoal(normalized);
  }
  return have_new;
}

// Follower, every kFeedbackIntervalMs: apply a pose not yet written (applyNewPose() normally
// already has), then report present position/load/speed back.
void PairedMesh::followerTick() {
  if (!arm_engaged_) return;
  applyNewPose();

  if (!streamSlotFree()) return;  // the previous feedback is still going out: skip this one
  float position[CEREB_MAX_JOINTS];
  int16_t load[CEREB_MAX_JOINTS], speed[CEREB_MAX_JOINTS];
  if (!arm_->readState(position, load, speed)) {
    countArmResult(false);
    return;
  }
  countArmResult(true);
  PairedFeedbackPacket pkt = {};
  pkt.header.msg_type = MSG_PAIRED_FEEDBACK;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.sequence_id = feedback_sequence_id_++;
  pkt.joint_count = joint_count_;
  for (uint8_t i = 0; i < joint_count_; i++) {
    pkt.joints[i].position = arm_calibration::toWire(position[i]);
    pkt.joints[i].load = load[i];
    pkt.joints[i].speed = speed[i];
  }
  streamSent();
  esp_now_send(kBroadcastMac, reinterpret_cast<const uint8_t *>(&pkt),
               kPairedFeedbackHeaderLen + joint_count_ * sizeof(PairedJointState));
  feedback_sent_++;
}

void PairedMesh::printStatus() {
  if (!paired_) return;  // main.cpp prints the unpaired line itself
  // What's wrong when nothing streams: this node's own arm, or (leader) the follower's side.
  char note[64] = "";
  uint32_t quiet_s = (millis() - last_feedback_rx_ms_) / 1000;
  if (arm_ && !arm_->ready()) {
    strlcpy(note, " (arm not ready, retrying)", sizeof(note));
  } else if (role_ == ROLE_LEADER && quiet_s >= 2) {
    snprintf(note, sizeof(note), " (no feedback for %lus -- follower arm not ready?)",
             static_cast<unsigned long>(quiet_s));
  }
  // Servo error flags since the last status line (STS status byte; bit 5 = overload, e.g. the
  // gripper squeezing an object). Informational: the replies' data is still used.
  char flags[48] = "";
  if (uint8_t e = arm_ ? arm_->takeServoErrors() : 0) {
    snprintf(flags, sizeof(flags), ", servo flags 0x%02X%s", e, (e & 0x20) ? " (overload)" : "");
  }
  if (role_ == ROLE_LEADER) {
    Log.printf("[status] group %u, channel %u, paired leader%s: poses sent %lu, feedback received %lu, arm errors %lu, "
                  "rx queue drops %lu, round_trip_us=%ld, poses skipped (radio busy) %lu%s\n", g_cereb_group, radioChannel(), note, static_cast<unsigned long>(poses_sent_),
                  static_cast<unsigned long>(feedback_received_),
                  static_cast<unsigned long>(arm_errors_), static_cast<unsigned long>(rx_dropped_),
                  static_cast<long>(round_trip_us_), static_cast<unsigned long>(stream_skipped_), flags);
  } else {
    Log.printf("[status] group %u, channel %u, paired follower%s%s: poses received %lu, feedback sent %lu, arm errors "
                  "%lu, rx queue drops %lu, round_trip_us=%ld, stale poses dropped %lu, feedback skipped "
                  "(radio busy) %lu, pose to servo avg %lu us max %lu us%s\n",
                  g_cereb_group, radioChannel(), arm_ && arm_->softStarting() ? " (soft start)" : "", note,
                  static_cast<unsigned long>(poses_received_),
                  static_cast<unsigned long>(feedback_sent_),
                  static_cast<unsigned long>(arm_errors_), static_cast<unsigned long>(rx_dropped_),
                  static_cast<long>(round_trip_us_), static_cast<unsigned long>(poses_stale_),
                  static_cast<unsigned long>(stream_skipped_),
                  static_cast<unsigned long>(apply_count_ ? apply_us_sum_ / apply_count_ : 0),
                  static_cast<unsigned long>(apply_us_max_), flags);
    apply_us_sum_ = apply_us_max_ = apply_count_ = 0;
  }
}

void PairedMesh::sendHeartbeatPing() {
  if (!paired_) return;
  HeartbeatPacket pkt = {};
  pkt.header.msg_type = MSG_HEARTBEAT;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();
  pkt.peer_receive_timestamp_us = 0;
  pkt.echo_timestamp_us = 0;
  last_heartbeat_sent_ts_us_ = pkt.header.timestamp_us;
  esp_now_send(peer_mac_, reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void PairedMesh::sendHeartbeatReply(const uint8_t *mac, uint32_t origin_ts, uint32_t peer_recv_ts) {
  HeartbeatPacket pkt = {};
  pkt.header.msg_type = MSG_HEARTBEAT;
  pkt.header.protocol_version = CEREB_PROTOCOL_VERSION;
  pkt.header.group = g_cereb_group;
  pkt.header.timestamp_us = micros();  // T3
  pkt.peer_receive_timestamp_us = peer_recv_ts;  // T2
  pkt.echo_timestamp_us = origin_ts;  // T1, echoed back
  esp_now_send(mac, reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void PairedMesh::applyHeartbeatOffset(uint32_t t1_echoed, uint32_t t2_peer_recv, uint32_t t3_peer_send) {
  // Standard 4-timestamp round-trip (docs/architecture.md §4.2): offset = ((T2-T1)+(T3-T4))/2.
  // Subtractions are done in uint32_t then cast to int32_t so a timestamp_us wraparound
  // (every ~71.6 min) still produces the correct signed delta.
  uint32_t t4 = rx_us_;  // our local receive time of this reply (in the callback)
  int32_t a = static_cast<int32_t>(t2_peer_recv - t1_echoed);
  int32_t b = static_cast<int32_t>(t3_peer_send - t4);
  clock_offset_us_ = (a + b) / 2;

  // Round-trip network time only, with the peer's own turnaround (T3-T2) subtracted back out
  // -- (T4-T1) is a duration measured entirely in our own clock, (T3-T2) entirely in the
  // peer's, so subtracting them is valid regardless of the clock offset between the two
  // (only relies on both clocks ticking at the same rate over a ~1ms window, which holds).
  int32_t total = static_cast<int32_t>(t4 - t1_echoed);
  int32_t peer_turnaround = static_cast<int32_t>(t3_peer_send - t2_peer_recv);
  round_trip_us_ = total - peer_turnaround;
}

bool PairedMesh::isPinConflict(Role peer_announced_role) const {
  return pinned_role_ != ROLE_UNCONFIGURED && peer_announced_role == pinned_role_;
}

bool PairedMesh::shouldInitiatePairing(Role peer_announced_role, const uint8_t *peer_mac) const {
  // Whichever side is pinned decides direction outright, taking priority over MAC comparison
  // (docs/architecture.md §5): a pinned LEADER always initiates, a pinned FOLLOWER always
  // waits. If I'm Auto but the peer announced a pinned role, I take the complementary role
  // for this session without saving it (only a user's explicit pin via settings_store
  // persists). Only when BOTH sides are Auto do we fall back to the MAC-comparison stand-in
  // for the spec's real button/RSSI/Web-UI pairing trigger.
  if (pinned_role_ == ROLE_LEADER) return true;
  if (pinned_role_ == ROLE_FOLLOWER) return false;
  if (peer_announced_role == ROLE_FOLLOWER) return true;
  if (peer_announced_role == ROLE_LEADER) return false;

  uint8_t my_mac[6];
  WiFi.macAddress(my_mac);
  return memcmp(my_mac, peer_mac, 6) < 0;
}

void PairedMesh::handleReceivedPacket(const uint8_t *mac_addr, const uint8_t *data, int data_len) {
  // Version and group were checked in onDataRecvTrampoline().
  if (data_len < static_cast<int>(sizeof(PacketHeader))) return;
  PacketHeader header;
  memcpy(&header, data, sizeof(header));

  // The Hub relationship (section 3.4) is independent of leader-follower pairing below and ESP-NOW
  // only allows one registered receive callback process-wide, so HubClient gets first look at
  // every packet here rather than a second callback registration. It ignores anything not
  // addressed from its own Hub MAC or not a Hub-relevant msg_type.
  if (hub_client_) hub_client_->handlePacket(mac_addr, header.msg_type, data, data_len);

  // Wireless mode (setPairingEnabled(false)): this class is pure ESP-NOW transport for
  // HubClient above, nothing below here (pairing handshake, pose/feedback/heartbeat) is
  // relevant -- there's no paired peer in this mode at all.
  if (!pairing_enabled_) return;

  // Liveness signal for checkPeerTimeout(): any packet from the paired peer counts EXCEPT
  // pairing-handshake messages -- a DISCOVERY/BIND/CONFIRM from our own peer_mac_ means the
  // *peer* no longer considers itself paired (e.g. it just rebooted), which is the opposite
  // of liveness evidence. Treating it as "alive" here was a real bug: a peer that reboots and
  // immediately starts re-beaconing would refresh this timestamp forever, so the survivor's
  // timeout never fired and it stayed stuck believing it was still paired indefinitely.
  bool is_pairing_handshake_msg = header.msg_type == MSG_PAIR_DISCOVERY ||
                                   header.msg_type == MSG_PAIR_BIND ||
                                   header.msg_type == MSG_PAIR_CONFIRM;
  if (paired_ && !is_pairing_handshake_msg && memcmp(mac_addr, peer_mac_, 6) == 0) {
    markPeerRxNow();
  }

  switch (header.msg_type) {
    case MSG_PAIR_DISCOVERY: {
      // Deliberately NOT reacting immediately to a from-peer_mac_ discovery packet here even
      // though it looks like strong "my peer rebooted" evidence: a discovery broadcast the
      // peer sent moments *before* our pairing handshake completed can still arrive after we
      // already consider ourselves paired (ordinary network reordering/delay, not a bug on
      // its own), and reacting to that stray packet would immediately undo the pairing that
      // had just succeeded -- a real flapping loop hit while testing this. checkPeerTimeout()'s
      // 6 s window (kPeerTimeoutMs) is slower but race-free: it only fires on a sustained absence of
      // actual session traffic (heartbeat/pose/feedback), not a single ambiguous packet.
      if (paired_ || data_len < static_cast<int>(kBeaconLenNoChannel)) break;
      BeaconPacket pkt = {};
      memcpy(&pkt, data, data_len < static_cast<int>(sizeof(pkt)) ? data_len : sizeof(pkt));
      if (pkt.is_paired) break;  // defensive: an already-paired peer shouldn't be beaconing

      Role peer_role = static_cast<Role>(pkt.role);
      if (isPinConflict(peer_role)) {
        if (!logged_pin_conflict_) {
          Log.printf("[paired_mesh] pin conflict: both sides pinned to role %u, not pairing\n",
                        peer_role);
          logged_pin_conflict_ = true;
        }
        break;
      }
      // A pinned leader owns the channel: if it's heard from the next channel over, go to its
      // channel first, or the pair would run where packets get lost.
      if (peer_role == ROLE_LEADER && radioFollowOwner(pkt.channel, "leader")) break;

      if (shouldInitiatePairing(peer_role, mac_addr) && !peer_added_) {
        addPeerIfNeeded(mac_addr);
        memcpy(peer_mac_, mac_addr, 6);
        peer_added_ = true;
        bind_started_ms_ = millis();
        last_bind_resend_ms_ = bind_started_ms_;
        sendPairBind(mac_addr);
      }
      // else: we wait for MSG_PAIR_BIND from the initiating side.
      break;
    }
    case MSG_PAIR_BIND: {
      if (paired_ || pinned_role_ == ROLE_LEADER) break;  // pinned Leader never accepts a bind
      // Pair on the binding side's channel (it stays put while it binds); it resends the bind.
      if (radioFollowOwner(beaconChannel(data, data_len), "leader")) break;
      addPeerIfNeeded(mac_addr);
      memcpy(peer_mac_, mac_addr, 6);
      role_ = ROLE_FOLLOWER;
      paired_ = true;
      role_setup_pending_ = true;
      markPeerRxNow();
      Log.println("[paired_mesh] Paired as FOLLOWER");
      diag::event("paired as FOLLOWER");
      sendPairConfirm(mac_addr);
      break;
    }
    case MSG_PAIR_CONFIRM: {
      if (paired_ || !peer_added_ || memcmp(peer_mac_, mac_addr, 6) != 0) break;
      if (pinned_role_ == ROLE_FOLLOWER) break;  // pinned Follower never accepts a confirm
      role_ = ROLE_LEADER;
      paired_ = true;
      role_setup_pending_ = true;
      markPeerRxNow();
      Log.println("[paired_mesh] Paired as LEADER");
      diag::event("paired as LEADER");
      break;
    }
    case MSG_PAIRED_POSE: {
      if (!paired_ || role_ != ROLE_FOLLOWER) break;
      if (memcmp(peer_mac_, mac_addr, 6) != 0) break;
      if (data_len < static_cast<int>(kPairedPoseHeaderLen)) break;
      uint32_t seq;
      memcpy(&seq, data + sizeof(PacketHeader), 4);
      if (have_pose_seq_ && static_cast<int32_t>(seq - last_pose_seq_) <= 0) {
        poses_stale_++;  // older than one already received: the follower has a newer goal
        break;
      }
      have_pose_seq_ = true;
      last_pose_seq_ = seq;
      const uint8_t count = data[kPairedPoseHeaderLen - 1];
      if (count > CEREB_MAX_JOINTS ||
          data_len < static_cast<int>(kPairedPoseHeaderLen + count * sizeof(int16_t))) {
        break;
      }
      // This runs from loop() (drainReceivedPackets()), not the ESP-NOW callback, so the bus
      // write can happen right here.
      portENTER_CRITICAL(&target_mux_);
      memcpy(target_, data + kPairedPoseHeaderLen, count * sizeof(int16_t));
      target_joints_ = count;
      target_new_ = true;
      portEXIT_CRITICAL(&target_mux_);
      poses_received_++;
      if (applyNewPose()) {
        uint32_t us = micros() - rx_us_;  // from this pose's arrival in the ESP-NOW callback
        apply_us_sum_ += us;
        apply_count_++;
        if (us > apply_us_max_) apply_us_max_ = us;
      }
      break;
    }
    case MSG_PAIRED_FEEDBACK: {
      // The Leader keeps the follower's positions and counts the packets; load and speed are
      // carried for torque feedback, which isn't built yet (docs/architecture.md §4.1).
      if (!paired_ || role_ != ROLE_LEADER) break;
      if (memcmp(peer_mac_, mac_addr, 6) != 0) break;
      if (data_len < static_cast<int>(kPairedFeedbackHeaderLen)) break;
      const uint8_t count = data[kPairedFeedbackHeaderLen - 1];
      if (count > CEREB_MAX_JOINTS ||
          data_len < static_cast<int>(kPairedFeedbackHeaderLen + count * sizeof(PairedJointState))) {
        break;
      }
      PairedJointState joints[CEREB_MAX_JOINTS];
      memcpy(joints, data + kPairedFeedbackHeaderLen, count * sizeof(PairedJointState));
      for (uint8_t i = 0; i < count && i < joint_count_; i++) {
        feedback_position_[i] = joints[i].position;
      }
      feedback_received_++;
      last_feedback_rx_ms_ = millis();
      break;
    }
    case MSG_HEARTBEAT: {
      if (!paired_ || memcmp(peer_mac_, mac_addr, 6) != 0) break;
      if (data_len < static_cast<int>(sizeof(HeartbeatPacket))) break;
      HeartbeatPacket pkt;
      memcpy(&pkt, data, sizeof(pkt));
      uint32_t now = rx_us_;  // when it arrived, not when loop() got to it
      if (pkt.echo_timestamp_us == 0 && pkt.peer_receive_timestamp_us == 0) {
        sendHeartbeatReply(mac_addr, pkt.header.timestamp_us, now);
      } else {
        applyHeartbeatOffset(pkt.echo_timestamp_us, pkt.peer_receive_timestamp_us, pkt.header.timestamp_us);
      }
      break;
    }
    default:
      break;
  }
}
