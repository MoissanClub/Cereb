#include "node_mode.h"
#include "radio_channel.h"
#include "../motor/servo_packet_kind.h"

#include <WiFi.h>

#include "../paired/mock_arm.h"
#include "../paired/so101_arm.h"
#include "../motor/half_duplex_bus.h"
#include "../motor/uart_bus.h"
#include "../transport/slcan_bridge.h"
#include "wireless_can.h"
#include "cereb_log.h"
#include "../system/diagnostics.h"

namespace {

NodeWorkingMode g_mode = NODE_MODE_PAIRED;
PairedMesh *g_mesh = nullptr;
HubClient  *g_hub = nullptr;
bool g_bus_idle = false;  // a motor bus no mode drives yet is selected: run nothing (nodeModeSetup)
bool g_wired_can = false; // wired mode on the CAN bus: slcan over USB (slcan_bridge.h)
bool g_wireless_can = false; // wireless mode on the CAN bus: through the Hub (wireless_can.h)

// --- wired mode: transparent USB<->motor-bus byte relay, no ESP-NOW/WiFi at all (docs/architecture.md
// section 3.1 / 6.5). Direction is inferred from which side currently has bytes pending, same
// pattern a typical USB-to-RS485 auto-direction adapter uses. Validated on hardware (breadboard
// bring-up, real STS3215 via the real scservo_sdk and a live GUI).
namespace wired {
uint32_t last_activity_ms = 0;
uint32_t g_quiet_us = 100;  // see forwardReply()

// The host's request goes out to the bus in one write.
void forwardRequest() {
  uint8_t buf[256];
  while (Serial.available()) {
    size_t n = Serial.read(buf, min(static_cast<size_t>(Serial.available()), sizeof(buf)));
    Serial1.write(buf, n);
  }
}

// The bus's reply goes to the host in one USB write, once the bus has been quiet for g_quiet_us.
// Writing it byte by byte split it over several USB packets: HWCDC sends what it has queued
// each time a write arms its interrupt, so an 8-byte STS3215 reply arrived as 3+2+1+1+1 and the
// like in 2 of 3 reads (2026-11-29). Programs that read a reply field by field with one wait
// each -- Feetech's FT_SCServo_Debug GUI does -- then got a short read and failed (-1), while a
// USB-UART adapter (URT-1) delivers the reply whole.
void forwardReply() {
  uint8_t buf[256];
  size_t len = 0;
  uint32_t quiet_since = micros();
  while (len < sizeof(buf)) {
    int avail = Serial1.available();
    if (avail > 0) {
      len += Serial1.read(buf + len, min(static_cast<size_t>(avail), sizeof(buf) - len));
      quiet_since = micros();
    } else if (micros() - quiet_since >= g_quiet_us) {
      break;
    }
  }
  Serial.write(buf, len);
}

// The board switches the bus direction itself (the Waveshare HAT, config.h): no DIR/RX gate.
constexpr bool kBoardSwitchesDirection = PIN_MOTOR_BUS_DIR < 0;

void begin(uint32_t baud_rate) {
  // Longer than the UART driver's RX timeout (2 characters) between the pieces it hands over,
  // plus room for interrupt latency: 80 us at 1 Mbaud, 310 us at 115,200.
  g_quiet_us = 30 * 1000000 / baud_rate + 50;
  // On a USB-UART board (the HAT's CH343) the PC side runs at whatever baud rate the host
  // program opened the port with -- lerobot and the motor SDKs open it at the motor baud rate --
  // and the ESP32 can't see that rate, so the link to the PC runs at the motor baud rate too.
  // Native-USB boards (the C3s) ignore the rate either way.
#if !CEREB_NATIVE_USB
  Log.printf("[node_mode] wired: USB serial now at the motor baud rate, %lu\n",
                static_cast<unsigned long>(baud_rate));
  Serial.flush();
  Serial.updateBaudRate(baud_rate);
#endif
  if (kBoardSwitchesDirection) {
    Serial1.begin(baud_rate, SERIAL_8N1, PIN_MOTOR_BUS_RX, PIN_MOTOR_BUS_TX);
    return;
  }
  // PIN_MOTOR_BUS_DIR (1OE/TX-gate enable) is bound to Serial1's hardware RTS line below instead
  // of a plain digitalWrite() output -- the UART peripheral toggles it itself, in silicon, exactly
  // in sync with its TX shift register's busy/idle state. See config.h's PIN_MOTOR_BUS_DIR and
  // half_duplex_bus.cpp's begin() comments.
  // The selected bus's gates (uart_bus.h): TTL's 74AHC126, or the SP3485 for RS-485, where DE
  // is the transmit gate on RTS and RE_N the RX gate. RX gate enabled by default -- see
  // config.h's PIN_MOTOR_BUS_RX_ENABLE comment: gating RX off only while transmitting removes
  // the self-echo that used to require discard logic here.
  uart_bus::initGates();
  // Every transmission now genuinely disables the 74AHC126's RX gate (Hi-Z output), unlike the
  // old always-on-RX design where this pin was always actively driven -- so the ESP32's RX
  // input floats for the duration of each transmission, a classic noise antenna that can
  // confuse the UART's reception (same root cause this project already found once for a
  // different always-floating case, docs/history/measurements.md §4.2.3). A pull-up holds it at UART's
  // correct idle-high level during that disabled window instead. Must be set before
  // Serial1.begin() -- the pad's pull-up setting persists after the pin is also assigned the
  // UART RX function via the GPIO matrix.
  pinMode(PIN_MOTOR_BUS_RX, INPUT_PULLUP);
  Serial1.begin(baud_rate, SERIAL_8N1, PIN_MOTOR_BUS_RX, PIN_MOTOR_BUS_TX);
  Serial1.setPins(PIN_MOTOR_BUS_RX, PIN_MOTOR_BUS_TX, -1, uart_bus::txGatePin());
  Serial1.setMode(UART_MODE_RS485_HALF_DUPLEX);
}

void loop() {
  if (kBoardSwitchesDirection) {
    bool moved = false;
    if (Serial.available()) { forwardRequest(); moved = true; }
    if (Serial1.available()) { forwardReply(); moved = true; }
    if (moved) last_activity_ms = millis();
    return;
  }
  if (Serial.available()) {
    uart_bus::setRxGate(false);  // disable RX before driving the bus
    forwardRequest();
    // Flip back to listening immediately -- no post-burst quiet-gap delay. An earlier version
    // waited kQuietGapUs (2ms) of host-side silence before re-enabling RX, reasoning that more
    // host bytes might still be coming; confirmed on hardware this was a real bug, not just
    // overly cautious: a real STS3215 replies in as little as ~10-15us, so that 2ms wait meant
    // RX was still disabled for a hundred-plus times longer than the reply takes to arrive and
    // finish, missing it completely on every single transaction, identically on two different
    // boards. Small single-instruction command packets (Feetech/Dynamixel, and the sync_write
    // frames validated earlier this project) arrive from the host in one USB-CDC delivery, so
    // there's nothing to wait for here -- Serial1.flush() already gives a hardware-confirmed
    // "fully sent" signal (DIR itself is now hardware-timed via RTS, see begin() above; flush()
    // here is only to know when it's safe for us to re-enable RX_ENABLE), matching the pattern
    // HalfDuplexBus::transact() already used correctly (it never had this bug, since it knows
    // the request length upfront).
    Serial1.flush();
    uart_bus::setRxGate(true);  // now safe to listen for the real reply -- no echo to discard
    last_activity_ms = millis();
    return;
  }
  if (Serial1.available()) {
    forwardReply();
    last_activity_ms = millis();
  }
}
}  // namespace wired

// --- paired mode: direct Leader/Follower pairing (PairedMesh) driving a real arm through a
// PairedArm (docs/architecture.md §6.5). The role is decided by pairing; PairedMesh then puts the
// arm in leader (passive) or follower (engaged) mode.
namespace paired {
So101Arm g_so101;
MockArm  g_mock;
// A node pinned as Leader owns the pair's channel; the follower, or a node whose role is still
// to be negotiated, looks for it (radio_channel.h).
bool          g_owns_channel = false;
ChannelHopper g_hopper;

void begin(const NodeModeContext &ctx) {
  PairedArm *arm = nullptr;
  switch (ctx.device_type) {
    case DEVICE_SO101_ARM: arm = &g_so101; break;
    case DEVICE_MOCK:      arm = &g_mock; break;
    default:
      Log.println("[node_mode] paired: only SO-101 (and Mock) arms are supported so far -- "
                     "pairing without an arm");
      break;
  }
  if (arm && !arm->begin(ctx.motor_baud_rate)) {
    diag::event("paired: arm not ready at boot (see the log for why)");
    Log.println("[node_mode] paired: arm not ready -- will pair but not stream; fix it and "
                   "reboot, or type 'check'");
  }
  g_owns_channel = ctx.settings->role_pinned == ROLE_LEADER;
  if (g_owns_channel) {
    radioSetChannel(ownerChannel(ctx.settings->channel));
  } else {
    // Two Auto-role nodes both hop; a dwell time from the MAC differs between them, so their
    // visits to each channel eventually line up.
    uint8_t mac[6];
    WiFi.macAddress(mac);
    uint32_t dwell = ctx.settings->role_pinned == ROLE_FOLLOWER ? 700 : 600 + (mac[5] % 5) * 130;
    g_hopper.begin(dwell, "leader");
  }
  g_mesh->begin(arm, ctx.device_type, ctx.settings->role_pinned);
}

// USB serial commands (one per line): check (read-only arm diagnostics), status.
void checkSerial() {
  static char line[16];
  static size_t len = 0;
  while (Serial.available()) {
    char c = static_cast<char>(Serial.read());
    if (c != '\n' && c != '\r') {
      if (len < sizeof(line) - 1) line[len++] = c;
      continue;
    }
    if (len == 0) continue;
    line[len] = '\0';
    len = 0;
    if (strcmp(line, "check") == 0) g_mesh->printCheck();
    else if (strcmp(line, "status") == 0) g_mesh->printStatus();
    else Log.printf("[node_mode] unknown command '%s' (check, status)\n", line);
  }
}
}  // namespace paired

// --- wireless mode: the same relay principle as wired, tunneled through a Hub over ESP-NOW
// instead of a literal USB cable (docs/architecture.md §6.5). No Leader/Follower pairing.
namespace wireless {
// Long enough for a servo still committing an earlier EEPROM write to flash: an STS3215 then
// answers a value-changing EEPROM write only after ~36-42ms (measured: 42-48ms relay round
// trip for lerobot calibration's Homing_Offset writes). Kept inside lerobot's own ~50ms reply
// timeout (lerobot patches the Feetech SDK's packet timeout, feetech.py), minus ~5ms of
// relay overhead.
constexpr uint32_t kOverallTimeoutUs = 45000;
constexpr uint32_t kQuietGapUs = 2000;         // matches wired mode's burst-end heuristic
// When the reply's size is known (expectedStatusPackets() > 0) the relay returns as soon as that
// many status packets are in, instead of waiting out the quiet gap (~2 ms saved per reply).
//
// A multi-servo read whose reply comes back short is read once more on the bus before
// answering. In a Dynamixel sync read each servo answers after hearing the previous one's
// reply; now and then one misses it and the chain stops there (LEAP Hand, 16 XL330s at 4 Mbaud:
// ~2% of reads cut short after 2-14 servos, at random ones; a longer quiet gap didn't help, the
// rest never answers). The SDK would see that as "There is no status packet!". Read
// instructions only: resending a write could repeat it.
bool isReadInstruction(const uint8_t *request, size_t len) {
  if (len < 5 || request[0] != 0xFF || request[1] != 0xFF) return false;
  uint8_t instr;
  if (request[2] == 0xFD && request[3] == 0x00) {
    if (len < 8) return false;
    instr = request[7];
  } else {
    instr = request[4];
  }
  return instr == 0x01 || instr == 0x02 || instr == 0x82 || instr == 0x8A || instr == 0x92;
}

// How many status packets answer `request`: 1 for a unicast instruction, one per listed ID for
// a sync, fast-sync or bulk read; 0 when unknown (a broadcast ping, unrecognized framing) or none.
size_t expectedStatusPackets(const uint8_t *request, size_t len) {
  if (len < 5 || request[0] != 0xFF || request[1] != 0xFF) return 0;
  if (request[2] == 0xFD && request[3] == 0x00) {  // Dynamixel 2.0
    if (len < 8) return 0;
    uint8_t id = request[4], instr = request[7];
    int params = (request[5] | (request[6] << 8)) - 3;  // length counts instruction + CRC(2)
    if (id != 0xFE) return 1;
    if (instr == 0x82 || instr == 0x8A) return params > 4 ? params - 4 : 0;
    if (instr == 0x92) return params / 5;
    return 0;
  }
  uint8_t id = request[2], instr = request[4];  // Feetech STS / Dynamixel 1.0
  int params = request[3] - 2;                   // length counts instruction + checksum
  if (id != 0xFE) return 1;
  if (instr == 0x82) return params > 2 ? params - 2 : 0;
  if (instr == 0x92) return params > 1 ? (params - 1) / 3 : 0;
  return 0;
}

// True once `buf` holds `*ctx` whole status packets (either framing; the packet length comes
// from each header). Anything that doesn't parse leaves it to the quiet gap.
bool statusPacketsComplete(const uint8_t *buf, size_t len, void *ctx) {
  size_t want = *static_cast<size_t *>(ctx), got = 0, i = 0;
  while (got < want) {
    if (i + 4 > len || buf[i] != 0xFF || buf[i + 1] != 0xFF) return false;
    size_t packet_len;
    if (buf[i + 2] == 0xFD && buf[i + 3] == 0x00) {
      if (i + 7 > len) return false;
      packet_len = 7 + (buf[i + 5] | (buf[i + 6] << 8));
    } else {
      packet_len = 4 + buf[i + 3];
    }
    if (i + packet_len > len) return false;
    i += packet_len;
    got++;
  }
  return true;
}

HalfDuplexBus g_bus;
ChannelHopper g_hopper;  // finds the Hub's channel (radio_channel.h)
uint32_t      last_activity_ms = 0;
uint32_t      short_replies = 0;  // multi-servo reads re-read for a short reply (status line)

class NodeRawRelay : public RawRelayHandler {
 public:
  size_t transact(const uint8_t *request, size_t request_len, uint8_t *out_response,
                   size_t out_capacity) override {
    uint32_t first_byte_timeout_us = expectsReply(request, request_len) ? kOverallTimeoutUs : 0;
    size_t expected = first_byte_timeout_us ? expectedStatusPackets(request, request_len) : 0;
    size_t n = g_bus.transactVariable(request, request_len, out_response, out_capacity,
                                      kOverallTimeoutUs, kQuietGapUs, first_byte_timeout_us,
                                      expected ? statusPacketsComplete : nullptr, &expected);
    if (expected > 1 && n > 0 && !statusPacketsComplete(out_response, n, &expected) &&
        isReadInstruction(request, request_len)) {
      short_replies++;
      n = g_bus.transactVariable(request, request_len, out_response, out_capacity,
                                 kOverallTimeoutUs, kQuietGapUs, first_byte_timeout_us,
                                 statusPacketsComplete, &expected);
    }
    if (n > 0) last_activity_ms = millis();  // a real reply, not just an attempt (see below)
    return n;
  }
};
NodeRawRelay g_relay;

// UART bring-up was previously skipped here (docs/history/measurements.md §4.2.3 / 7): with nothing
// physically attached, PIN_MOTOR_BUS_RX floated, and a floating high-speed UART RX input acted
// as a noise antenna that measurably destabilized WiFi/ESP-NOW's own Hub heartbeat on this
// single-core chip; an internal pull-up measurably helped but did not fully fix it. That
// rationale no longer applies now that a real AHC126 circuit is wired up (proven reliable in
// wired mode: HalfDuplexBus::begin() already sets PIN_MOTOR_BUS_RX to INPUT_PULLUP and drives
// DIR via hardware RTS, so RX is never actually left floating) -- re-enabled for real testing
// with a node on the leader arm. If WiFi/ESP-NOW destabilizes again with real traffic on the
// bus, that's a new, separate finding to root-cause, not a reason to assume this revert was
// wrong.
void begin(uint32_t baud_rate) {
  g_bus.begin(baud_rate);
}
}  // namespace wireless

}  // namespace

void nodeModeSetup(const NodeModeContext &ctx) {
  g_mode = ctx.settings->node_mode;
  g_mesh = ctx.mesh;
  g_hub = ctx.hub;

  // Every mode below drives the UART motor bus: TTL, or RS-485 with the same protocols
  // (main.cpp selects which before this runs, uart_bus.h). With CAN selected, wired mode runs
  // slcan over USB (docs/roadmap.md, CAN bus support, phase 1) and wireless mode the CAN bus
  // through the Hub (docs/wireless-can.md). The dashboard only saves CAN with those two modes,
  // but the BOOT button can still pick another: then every bus is left idle.
  if (ctx.settings->motor_bus == MOTOR_BUS_CAN) {
    if (g_mode == NODE_MODE_WIRED) {
      Log.printf("[node_mode] wired CAN: slcan over USB, channel closed until the host opens it "
                    "(default %lu bit/s)\n", static_cast<unsigned long>(ctx.settings->can_bitrate));
      g_wired_can = true;
      slcan_bridge::begin(ctx.settings->can_bitrate);
      return;
    }
    if (g_mode == NODE_MODE_WIRELESS) {
      Log.printf("[node_mode] wireless CAN: the CAN bus through the Hub, channel closed until the "
                    "PC opens it (default %lu bit/s)\n",
                    static_cast<unsigned long>(ctx.settings->can_bitrate));
      g_wireless_can = true;
      wireless::g_hopper.begin(1500, "Hub");
      g_mesh->setPairingEnabled(false);
      g_mesh->begin(nullptr, DEVICE_CAN_BUS, ROLE_UNCONFIGURED);
      g_hub->begin(g_mesh, 0, DEVICE_CAN_BUS, ctx.settings->role_pinned);
      g_mesh->setHubClient(g_hub);
      wireless_can::begin(g_hub, ctx.settings->can_bitrate);
      return;
    }
    g_bus_idle = true;
    Log.println("[node_mode] motor bus CAN: only wired and wireless mode run it -- every motor "
                   "bus left idle (docs/roadmap.md, CAN bus support)");
    return;
  }

  switch (g_mode) {
    case NODE_MODE_WIRED:
      Log.println("[node_mode] wired: transparent USB<->motor-bus passthrough");
      wired::begin(ctx.motor_baud_rate);
      break;
    case NODE_MODE_WIRELESS:
      Log.println("[node_mode] wireless: Hub-tunneled motor-bus passthrough");
      wireless::begin(ctx.motor_baud_rate);
      wireless::g_hopper.begin(1500, "Hub");  // the Hub announces every second
      g_mesh->setPairingEnabled(false);
      g_mesh->begin(nullptr, ctx.device_type, ROLE_UNCONFIGURED);
      g_hub->begin(g_mesh, 0, ctx.device_type, ctx.settings->role_pinned);
      g_mesh->setHubClient(g_hub);
      g_hub->setRawRelayHandler(&wireless::g_relay);
      break;
    case NODE_MODE_PAIRED:
      Log.println("[node_mode] paired: direct Leader/Follower pairing");
      paired::begin(ctx);
      break;
  }
}

void nodeModeLoop() {
  if (g_bus_idle) return;
  if (g_wired_can) return slcan_bridge::loop();
  if (g_wireless_can) {
    g_mesh->update();
    g_hub->update();
    wireless_can::loop();
    wireless::g_hopper.update(g_hub->isRegistered() || g_hub->registering());
    return;
  }
  switch (g_mode) {
    case NODE_MODE_WIRED:
      wired::loop();
      break;
    case NODE_MODE_WIRELESS:
      g_mesh->update();  // ESP-NOW transport only, pairing disabled -- see PairedMesh's comment
      g_hub->update();
      wireless::g_hopper.update(g_hub->isRegistered() || g_hub->registering());
      break;
    case NODE_MODE_PAIRED:
      paired::checkSerial();
      g_mesh->update();
      if (!paired::g_owns_channel) {
        paired::g_hopper.update(g_mesh->isPaired() || g_mesh->pairingInProgress());
      }
      break;
  }
}

bool nodeModeActive() {
  if (g_bus_idle) return false;
  if (g_wired_can) return millis() - slcan_bridge::lastActivityMs() < 1000;
  switch (g_mode) {
    case NODE_MODE_WIRED:
      return millis() - wired::last_activity_ms < 1000;
    case NODE_MODE_WIRELESS:
      return g_hub->isRegistered();
    case NODE_MODE_PAIRED:
      return g_mesh->isPaired();
    default:
      return false;
  }
}

uint32_t nodeModeShortReplies() { return wireless::short_replies; }
