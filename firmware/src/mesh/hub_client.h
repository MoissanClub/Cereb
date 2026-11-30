// Project Cereb -- a node's registration with an optional ESP-NOW Hub (docs/architecture.md
// §3.4). Deliberately independent of PairedMesh's leader-follower pairing: a
// Hub outage can't affect leader-follower pairing state, and vice versa, because they're tracked
// entirely separately (own peer MAC, own registration state, own message types).
//
// Only relevant once a node is configured and running in Run Mode (no SoftAP/WebServer) --
// see main.cpp and settings_store.h's `configured` flag.
#pragma once

#include "config.h"

class PairedMesh;

// V2's "wireless" node mode (docs/architecture.md §6.5) -- an opaque byte relay onto this
// node's own motor bus. HubClient owns the registration/liveness plumbing and the
// MSG_HUB_RAW_RELAY dispatch; the actual bus I/O is delegated here so HubClient doesn't need
// to know about HalfDuplexBus, mirroring how it already doesn't know which MotorProtocol is
// active for status telemetry.
class RawRelayHandler {
 public:
  virtual ~RawRelayHandler() = default;
  // Performs the actual bus transaction for `request` (length request_len). Writes the result
  // into `out_response` (capacity out_capacity) and returns the response length. A request
  // with no reply (not all instructions have one) legitimately returns 0.
  virtual size_t transact(const uint8_t *request, size_t request_len, uint8_t *out_response,
                           size_t out_capacity) = 0;
};

// Wireless CAN (docs/wireless-can.md): the node's CAN channel, reached through the Hub. HubClient
// hands it the Hub's MSG_HUB_CAN_FRAMES / MSG_HUB_CAN_CONTROL packets (loop() context, from
// PairedMesh's receive queue); it sends its own through sendToHub().
class CanRelayHandler {
 public:
  virtual ~CanRelayHandler() = default;
  virtual void onCanFrames(const uint8_t *data, size_t len) = 0;
  virtual void onCanControl(const uint8_t *data, size_t len) = 0;
};

class HubClient {
 public:
  // Call once from setup(), after PairedMesh::begin() -- registration re-sends ride the same
  // 500ms cadence pattern paired_mesh.cpp uses for its own pairing retries.
  void begin(PairedMesh *mesh, uint8_t joint_count, DeviceType device_type, Role role);

  // Call every loop() tick. Non-blocking.
  void update();

  // Called from PairedMesh::handleReceivedPacket() for every received packet, regardless of
  // msg_type -- this is the single ESP-NOW receive callback dispatch point (section 3.4's
  // header comment on why), not a second callback registration. Ignores anything not
  // addressed from our registered Hub MAC (or not yet registered) and not Hub-relevant.
  void handlePacket(const uint8_t *mac_addr, uint8_t msg_type, const uint8_t *data, int data_len);

  bool isRegistered() const { return registered_; }
  // Heard a Hub and asked to register in the last second (radio_channel.h stays put meanwhile).
  bool registering() const { return !registered_ && last_register_sent_ms_ && millis() - last_register_sent_ms_ < 1000; }
  const uint8_t *hubMac() const { return hub_mac_; }

  // V2 wireless mode only -- see RawRelayHandler's comment. Not owned by HubClient.
  void setRawRelayHandler(RawRelayHandler *handler) { raw_relay_handler_ = handler; }
  // Wireless CAN only. Not owned by HubClient.
  void setCanRelayHandler(CanRelayHandler *handler) { can_handler_ = handler; }
  // Unicast to the registered Hub; false when not registered or the radio refused it (its queue
  // full: try again later).
  bool sendToHub(const uint8_t *data, size_t len);

  // Node<->Hub clock-offset exchange (section 4.2.3), same T1-T4 math as PairedMesh's
  // node-to-node heartbeat (section 4.2) applied to a different pair of clocks. 0 before the
  // first exchange completes.
  int32_t hubClockOffsetUs() const { return hub_clock_offset_us_; }
  int32_t hubRoundTripUs() const { return hub_round_trip_us_; }

 private:
  void sendRegister(const uint8_t *hub_mac);
  void sendHubHeartbeatPing();
  void applyHubHeartbeatOffset(uint32_t t1_echoed, uint32_t t2_hub_recv, uint32_t t3_hub_send);
  void addHubPeerIfNeeded(const uint8_t *mac);

  // Mirrors PairedMesh::checkPeerTimeout()/unpairDueToPeerLoss(): without this, a node that
  // already registered has no way to notice its Hub rebooted (same MAC, but its in-RAM
  // NodeRegistry is gone) and would otherwise stay stuck believing it's registered forever,
  // never re-sending MSG_HUB_REGISTER because it ignores further ANNOUNCE/REGISTER_ACK once
  // registered_ is set. Confirmed on hardware: reflashing just the Hub while nodes kept
  // running reproduced exactly this stuck state.
  void checkHubTimeout();
  void unregisterDueToHubLoss(const char *reason);
  void markHubReplyNow();
  uint32_t lastHubReplyMs();

  PairedMesh    *mesh_ = nullptr;
  uint8_t        joint_count_ = 0;
  DeviceType     device_type_ = DEVICE_MOCK;
  Role           role_ = ROLE_UNCONFIGURED;  // reported in MSG_HUB_REGISTER, informational

  bool    registered_ = false;
  uint8_t hub_mac_[6] = {0};
  uint8_t node_index_ = 0;  // Hub-assigned, informational only -- the node never needs its own
                           // index for anything, the Hub is the one that uses it for routing

  uint32_t last_register_sent_ms_ = 0;  // MSG_HUB_REGISTER has no ack/retry of its own either
                                        // (same rationale as MSG_PAIR_BIND's resend) -- resent
                                        // on every ANNOUNCE heard until REGISTER_ACK arrives

  uint32_t last_hub_heartbeat_ms_ = 0;
  uint32_t last_hub_heartbeat_sent_ts_us_ = 0;  // T1 of the most recent outstanding ping
  int32_t  hub_clock_offset_us_ = 0;
  int32_t  hub_round_trip_us_ = 0;

  // Written from the ESP-NOW receive callback's task context (handlePacket(), via
  // markHubReplyNow()), read from loop()'s task context (checkHubTimeout()) -- same
  // cross-context hazard PairedMesh::last_peer_rx_ms_ has, same critical-section fix.
  uint32_t      last_hub_reply_ms_ = 0;
  portMUX_TYPE  last_hub_reply_mux_ = portMUX_INITIALIZER_UNLOCKED;

  RawRelayHandler *raw_relay_handler_ = nullptr;  // V2 wireless mode, see setRawRelayHandler()
  CanRelayHandler *can_handler_ = nullptr;        // wireless CAN, see setCanRelayHandler()

  // MSG_HUB_RAW_RELAY requests are only copied here by handlePacket() (ESP-NOW receive
  // callback, WiFi task context). update() (loop() context) runs the bus transaction and sends
  // the response. A transaction blocks for several ms (a 6-servo sync_read reply alone is
  // ~2.3ms plus the relay's 2ms quiet gap, and up to 45ms for a slow EEPROM write). Espressif's
  // guidance is to keep the receive callback, which blocks the WiFi task, short. Moving the
  // transaction here made no measurable difference to relay frame loss (that was the Hub's
  // 64-byte USB stall, docs/architecture.md §6.5), but it is the correct structure.
  //
  // A short queue, handled in order: the PC no longer waits for a write's acknowledgement before
  // sending the next request, so a read can arrive while a write is still waiting. A newer
  // goal write replaces a waiting one of the same kind (servo_packet_kind.h) -- the old goal is
  // stale; when full, the oldest such write goes first, else the oldest request.
  void processPendingRawRelay();
  void queueRawRelay(const uint8_t *data, size_t len);
  static constexpr size_t kRelayQueueLen = 4;
  HubRawRelayPacket relay_queue_[kRelayQueueLen] = {};
  size_t            relay_head_ = 0, relay_count_ = 0;
  uint32_t          relay_replaced_ = 0, relay_dropped_ = 0;
  portMUX_TYPE      pending_relay_mux_ = portMUX_INITIALIZER_UNLOCKED;

 public:
  // Waiting goal writes replaced by newer ones / requests dropped from a full queue.
  uint32_t relayReplaced() const { return relay_replaced_; }
  uint32_t relayDropped() const { return relay_dropped_; }
  // Read subscriptions running now, and replies published since boot.
  uint8_t  readSubscriptions() const;
  uint32_t readsPublished() const { return reads_published_; }
  // Broadcast goal writes (MSG_HUB_GOAL_BROADCAST): applied, and dropped as not newer.
  uint32_t goalsApplied() const { return goals_applied_; }
  uint32_t goalsStale() const { return goals_stale_; }

 private:
  // Read subscriptions (MSG_HUB_READ_SUBSCRIBE): set by handlePacket() (receive callback), run
  // by update() -- the same raw read on the bus every period, each reply broadcast.
  struct ReadSubscription {
    bool     active = false;
    uint16_t period_ms = 0;
    uint32_t renewed_ms = 0;
    uint32_t last_run_ms = 0;
    uint8_t  seq = 0;
    uint8_t  len = 0;
    uint8_t  request[240];
  };
  void storeReadSubscription(const uint8_t *data, size_t len);
  void runReadSubscriptions();
  ReadSubscription subs_[kMaxReadSubscriptions];
  uint32_t         reads_published_ = 0;
  void             acceptGoalBroadcast(const uint8_t *data, size_t len);
  bool             have_goal_seq_ = false;
  uint16_t         last_goal_seq_ = 0;
  uint32_t         goals_applied_ = 0, goals_stale_ = 0;
};
