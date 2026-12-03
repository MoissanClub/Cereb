# Changelog

One section per firmware version. The version number lives in `firmware/VERSION`; each
version is tagged `vX.Y.Z` on the commit it was built from. How to make a release:
[CONTRIBUTING.md](CONTRIBUTING.md#releases).

Each entry says which boards it is for and the radio protocol version (`CEREB_PROTOCOL_VERSION`
in `firmware/include/config.h`). **When the protocol changes, update every Cereb board together**:
boards on different protocol versions don't talk to each other.

## Unreleased

## 0.9.0 (2026-12-02)

Boards as in 0.8.0: Cereb carrier v2 with a XIAO ESP32-C3 or C5 (`cereb-carrier-v2-c3`, `-c5`),
Seeed Bus Servo Driver Board for XIAO with a XIAO ESP32-C3 or C5 (`seeed-bus-servo-xiao-c3`,
`-c5`), Waveshare Bus Servo Driver HAT (A) (`ws-bus-servo-hat-a`). Protocol 4 (unchanged): boards
on 0.6.0 to 0.9.0 work together. Tested on hardware: teach and replay and the LEAP Hand crawl from
the dashboard, and paired mode, on a C3 and a C5 carrier with an SO-101.

- Actions: **Teach and replay** for the SO-101. Record a motion moved by hand (torque off, 50
  poses a second, up to 30 s) into one of three slots kept on flash, then play it once or in a
  loop: the arm is set up like a paired follower, moves gently to the first pose, plays at the
  recorded speed and holds the last pose. Poses are lerobot-normalized, so a recording plays on
  any calibrated SO-101; download and upload them as CSV. `POST /api/teach`,
  `/api/teach/csv`. Quickstart: docs/quickstart/teach-replay.md.

- Actions: built-in programs a node runs from the dashboard (Tools tab, Configuration Mode),
  started and stopped from the phone. The first is the LEAP Hand crawl, in two gaits (legs
  together, or one at a time): set up the motors, open the hand, crawl 30 s, stand and hold.
  The run stops (stands and holds) if the page goes away for 1.5 s; `POST /api/action`, and
  `action ...` on USB serial. Quickstart: docs/quickstart/leap-crawl.md.
  - **The crawl is back.** 0.8.0 removed it with controller mode, saying it was a port of
    LEAP_Hand_API code under CC BY-NC 4.0. That was wrong: `leap_hand_walk.py` was written for
    this project and only kept in a LEAP_Hand_API checkout; it's now marked Apache-2.0 there. The gait now clips to its own range
    instead of a table from LEAP_Hand_API, and cites the LEAP Hand's recommended motor settings.
  - Controller mode itself stays gone: no new node mode or saved setting, nothing runs at boot.
  - The card lists only the actions for the robot picked on Setup.
- Dashboard: **Arm type** is now **Robot**, shown in every node mode but CAN, with a new option
  **Other (any servos)**: wired and wireless relay any servo bus, so there the robot is only a
  name in the node list (`arm=OTHER`) and picks the Actions; choosing one no longer changes the
  baud rate outside paired mode. Mock (no motors) is offered in paired mode only, and paired mode
  refuses Other. API: `device_type` `OTHER` (0x03); left out, it's `MOCK` with `PAIRED` and
  `OTHER` otherwise; a board saved as `MOCK` in wired or wireless mode reads back as `OTHER`.

- Dashboard: the Scan bus results fit a phone; the table was wider than the screen and hid
  the **Test** buttons. Baud rates show as `1M`, `57.6k`.
- Docs: phone screenshots of the dashboard's Setup tab in every node and Hub mode, the Tools
  scan and the Device tab (configuring.md and each mode's guide). `tools/dashboard_screenshots.mjs`
  makes them from `tools/dashboard_preview.py` (new `--healthy`; it also shows the real firmware
  version now).
- Docs: quickstarts, one short page per goal (`docs/quickstart/`: wireless + lerobot, leader →
  follower with no PC, USB servo adapter, the Hub as the PC's WiFi, updating the firmware, a
  diagnostics report), and
  a "What do you want to do?" table at the top of the README. New `docs/guides/interfaces.md`:
  TTL, RS-485 and CAN in one place. The detailed guides stay as the reference.

## 0.8.1 (2026-11-30)

The first release for the public repository. The firmware is 0.8.0's, rebuilt; boards on 0.8.0
need not update. Boards and protocol as in 0.8.0.

- `host/experiments/congestion_probe.py`: the WiFi network for its curl and ping loads comes from
  `CEREB_LOAD_WIFI` and `CEREB_LOAD_GATEWAY` instead of being written into the script.
- The public export (`tools/export_public.sh`) refuses to commit as an author whose email isn't a
  public contact or a GitHub noreply address.

## 0.8.0 (2026-11-29)

Boards: Cereb carrier v2 with a XIAO ESP32-C3 (`cereb-carrier-v2-c3`, renamed from
`cereb-carrier-v2`) or ESP32-C5 (`cereb-carrier-v2-c5`), Seeed Bus Servo Driver Board for XIAO
with a XIAO ESP32-C3 or C5 (`seeed-bus-servo-xiao-c3`, `-c5`), Waveshare Bus Servo Driver HAT (A)
(`ws-bus-servo-hat-a`). Each board's release has the app image (`.bin`, for updates over WiFi),
a full image (`-full.bin`, for a new board over USB) and the `.elf` (crash dumps). Protocol 4
(unchanged): boards on 0.6.0 to 0.8.0 work together.

**Upgrading a C3 carrier from 0.7.0 or older:** flash it over USB once (the full image, or
`tools/pio.sh ... -t upload`): its old firmware calls it `cereb-carrier-v2` and refuses the
renamed image over the air. Every other board updates over WiFi as before.

- Removed: the PC torque-feedback bridge (`cereb-torque-bridge`, with its guide and the vendored
  `torque_feedback.py`) and everything only it used: the node's status packet to a Hub
  (`MSG_HUB_STATUS`, 0x33), the torque-limit command (`MSG_TORQUE_LIMIT_SET`, 0x04) with its
  handling and relay, `/api/torque_limit`, and the pairing and load fields of `/api/status` (it
  keeps `uptime_s`, the button selection and `mac`). None of it worked: a Hub only reaches
  `wireless` nodes, which aren't paired, so the bridge never got a status packet (checked on
  hardware) and a command never reached a leader. Also removed: `host/experiments/measure_latency.py`
  and `host/tests/hardware/long_run_test.py`, which read the same status packet. Nothing sent on
  the air changes for anything that worked; protocol version stays 4. Torque feedback computed on
  the paired leader is on the roadmap.
- Paired mode: a node that starts pairing (BIND) gives the peer up after 3 s without a CONFIRM
  and beacons again; before, it kept binding a peer that had gone (powered off, out of range)
  forever, and a hopping node stayed parked on its channel. Logged, and a diagnostics event.
- Wireless mode: the Hub answers a relay for a node index it doesn't have with
  `RELAY_ERR_UNREACHABLE` at once (the PC's node list is stale, e.g. after a Hub reboot), instead
  of dropping it while the PC waited out its retries; `cereb-wireless-bridge` names the error
  and re-reads the node list. `RELAY_ERR_BUS_TIMEOUT` (never sent) is gone.
- Releases: each board also gets a `-full.bin` (bootloader, partition table and app in one file),
  so a new board can be flashed from a release with `esptool write-flash 0x0`; it also clears
  saved settings. `tools/full_image.sh` builds one locally.
- Boards: the C3 carrier build is now `cereb-carrier-v2-c3` (was `cereb-carrier-v2`), matching
  `cereb-carrier-v2-c5`; its board ID, release image name and header
  (`include/boards/cereb_carrier_v2_c3.h`) follow. A board on 0.7.0 or older refuses the renamed
  image over the air: flash it over USB once. After that, OTA also accepts images labelled
  `cereb-carrier-v2` (`/api/info` reports it as `board_id_old`), so it can go back to an older
  release.
- Boards: the carrier v1 builds (`esp32-c3-xiao`, `esp32-c3` SuperMini) are gone: v1 was a
  hand-wired breadboard prototype. A bare XIAO C3 Hub runs the `cereb-carrier-v2-c3` image.
- New boards: Seeed Studio's Bus Servo Driver Board for XIAO with a XIAO ESP32-C3
  (`seeed-bus-servo-xiao-c3`) or ESP32-C5 (`seeed-bus-servo-xiao-c5`), hardware `v1`. TTL bus only,
  on D6/D7, with automatic direction like the Waveshare HAT (no direction GPIOs); the XIAO's BOOT
  button; on the C5 the XIAO's user LED. From Seeed's schematic. Works on hardware with a XIAO ESP32-C3
  (2026-11-29); the C5 and its LED not yet checked. Both are in the release images.
- Crash dumps in the diagnostics report: the report carries the summary of the core dump ESP-IDF
  saves on a crash (task, PC, panic reason, caller and stack addresses, or the backtrace on the
  HAT); the raw dump is `GET /api/coredump`, the Device tab's **Crash dump**, or `coredump` on USB
  serial. `/api/info` adds `elf_sha256`. Clear also erases the crash dump.
- `cereb-report` (host): `fetch PORT` saves a board's report and crash dump over USB; `show`
  prints a report readably and, with the matching `firmware.elf` (found by SHA-256), decodes the
  crash to source lines and the crashed task's backtrace (esp-coredump). Releases attach each
  board's `.elf`.
- Diagnostics report: the board keeps its reset reason, a boot counter and a count of unexpected
  resets (crash, watchdog, brown-out); the last 4 KB of its log survive a crash and are saved
  at the next boot; and an event log in flash records the boot, settings saves, OTA uploads and
  rollbacks, pairing, arm problems and CAN bus-off. The dashboard's Device tab shows the last
  reset and has **Download diagnostics** (one JSON file, no passwords) and **Clear**; also
  `GET /api/diagnostics`, `POST /api/diagnostics/clear`, and `report` / `diagclear` on USB
  serial in Configuration Mode. `/api/info` adds `reset_reason`, `boot_count` and
  `unexpected_resets`. Guide: docs/guides/troubleshooting.md, "Diagnostics report".
- Paired mode accepts an SO-101 calibrated by lerobot before 2026-04-21: that calibration wrote
  0..4095 for the wrist roll (servo 5, a full-turn joint) on purpose, and paired mode took it
  for an uncalibrated servo and refused to stream ("servo 5 range 0..4095 looks uncalibrated").
  The factory range is still refused on the other joints, so an arm nobody calibrated still
  fails. Native test `test_arm_calibration`.
- Dashboard: with no changes, the bottom button reads **Reboot** and restarts into Run Mode as
  saved (`POST /api/reboot`); before, it stayed greyed out. A board never saved shows **Save &
  reboot** even with nothing changed, since it keeps coming back to Configuration Mode until
  saved and its defaults may already be right.
- Dashboard: **Watch PiPER** (Tools, Motor bus CAN) shows an AgileX PiPER's feedback live:
  mode, arm status, errors, joint angles, currents, temperatures, driver state and the gripper.
  Receive only, so it never moves, enables or disables the arm (`POST /api/piper`).
- Wired mode: each servo reply goes to the PC in one USB write, once the bus is quiet (3
  characters). Sent byte by byte, an STS3215 reply arrived in 2 to 5 USB packets 2 times in 3
  on a C3, and programs that read a reply field by field with one wait each (Feetech's
  FT_SCServo_Debug GUI) failed intermittently with -1. Now 1,000 of 1,000 arrive whole.

## 0.7.0 (2026-11-18)

Boards: Cereb carrier v2 with a XIAO ESP32-C3 (`cereb-carrier-v2`) or ESP32-C5
(`cereb-carrier-v2-c5`), Waveshare Bus Servo Driver HAT (A) (`ws-bus-servo-hat-a`). A Hub on a
bare XIAO module runs the v2 image for its chip. Protocol 4 (unchanged): boards on 0.6.0 and
0.7.0 work together.

- Dashboard, Save & reboot: the reply no longer gets lost. The board restarted 200 ms after
  answering, and about one save in 20 showed "Not saved: Failed to fetch" although it had
  saved. It now closes the connection and waits 1 s first, as a firmware update does.
- Dashboard: right after a reboot, a page could load without the board's settings and show
  defaults (Save stayed off) until reloaded. It now retries until the board info and settings
  arrive, showing "Loading settings...". Tested on carrier v2 C3 and C5: 30 firmware updates
  and 30 settings changes each, all passed.
- Paired mode: packets from other groups (and anything that isn't a Cereb packet) are dropped
  as they arrive, before the receive queue, as the Hub already did. A flood of other ESP-NOW
  traffic on the channel could fill the 24-packet queue ahead of the pair's own poses.
- Dashboard, Tools: **Test** on a servo the scan found shows its position, load, current, speed,
  voltage and temperature live, with a 10 s graph, and moves it with a slider (torque on, speed
  and torque limits). Torque starts off; if the page stops it holds where it is; leaving
  Configuration Mode turns torque off and restores the servo's limits. Feetech STS and
  Dynamixel X. Tested on an SO-101's STS3215s; Dynamixel not yet on hardware.

## 0.6.0 (2026-11-17)

Boards: Cereb carrier v2 with a XIAO ESP32-C3 (`cereb-carrier-v2`) or ESP32-C5
(`cereb-carrier-v2-c5`), Waveshare Bus Servo Driver HAT (A) (`ws-bus-servo-hat-a`). A Hub on a
bare XIAO module runs the v2 image for its chip. Protocol 4 (unchanged).

- Released images are now only these three boards. The v1 carrier boards (`esp32-c3-xiao`,
  `esp32-c3` SuperMini) still build but are no longer released. A board running a v1 image (for
  example a bare XIAO C3 Hub flashed with `esp32-c3-xiao`) refuses a v2 image over the air:
  flash it over USB once, then update over WiFi as usual.
- Dynamixel (Protocol 2.0) byte stuffing fixed: it now inserts FD after FF FF FD, as the
  protocol specifies; it looked for FF FD FD instead. Before, a value containing FF FF FD (for
  example a goal position of 0x00FDFFFF, or a read-back) went out unstuffed, so the servo would
  see a new packet header mid-packet, and a stuffed reply was misread. Normal joint positions
  (0-4095) never contain the pattern, so arms were not affected in practice. Native tests now
  check stuffing against host/cereb/tools/fake_dynamixel.py's packets.
- Controller mode is removed, with its only action, the LEAP Hand crawl. The crawl was a port of
  LEAP_Hand_API's `leap_hand_walk.py`, whose license (CC BY-NC 4.0) doesn't allow commercial use,
  so it can't ship in an open-source release. A board saved in controller mode starts in paired
  mode; the dashboard and the BOOT button offer wired, wireless and paired. The Dynamixel packet
  check (`compare_dxl_packets.py`) now uses its own test values.
- Hardware: the TS-1187A switch and XT30PW(2+2)-M footprints are drawn by
  `hardware/lib/gen_footprints.py` instead of imported from EasyEDA. Same pads (positions, sizes,
  drills) as the v2 boards were built with; new silkscreen, fab and courtyard. The v2 board's
  copies are updated to match; it passes DRC with no warnings.
- Hardware: the placement and silkscreen rules are in `hardware/placement.md`.
- Dongle mode joins WPA (TKIP) and WEP networks too, and the `[status]` line and status JSON say
  why a join keeps failing (WiFi disconnect reason).
- Configuration Mode on a C5: the setup network (`Cereb-XXXX`) now comes up about 5 s after a
  reset, not 26 s. Its channel scan also covered 5 GHz, up to 300 ms per channel, which ran past
  the 12 s scan timeout twice before falling back to channel 6. It now scans 2.4 GHz only (the
  SoftAP is always 2.4 GHz), 120 ms per channel: about 3 s, and a quiet channel again.
- Hub modes `dongle` and `hotspot`: the Hub as the PC's WiFi (docs/guides/usb-wifi.md). IPv4
  goes over the Hub's USB serial port; `cereb-usb-wifi` (Linux, macOS, run with sudo) makes the
  PC's interface (tun / utun) and routes.
  - **Dongle:** the Hub joins a network (band Auto, 2.4 or 5 GHz on a C5) and NATs the PC onto
    it. `--default-route` sends the PC's IPv4 internet through it.
  - **Hotspot:** the Hub runs an access point (192.168.77.0/24, DHCP, up to 8 clients), routed to
    the PC. `--share-internet` adds forwarding and NAT on the PC (iptables/nft, or pf on macOS),
    undone on exit.
  - **Tested** on a XIAO ESP32-C5 (both bands) and a XIAO ESP32-C3 Hub, on Ubuntu and macOS.
    Speed is set by USB: dongle 6.4-6.9 Mbit/s down and 4.9-5.5 up; a phone on the hotspot
    3.8-4.5 down and 4.3-5.4 up.
  - **New settings:** `dongle_ssid`, `dongle_pass`, `dongle_band`, `hotspot_ssid`,
    `hotspot_pass`. Kept apart, so switching modes keeps both. Passwords never leave the board:
    the API reports `*_pass_set`.
  - **Dashboard:** Hub mode adds Dongle and Hotspot with their fields. The BOOT button cycles
    bridge -> monitor -> dongle -> hotspot (LED codes 3 and 4).
  - **USB in these modes:** on the C3/C5, the port goes to ESP-IDF's usb_serial_jtag driver from
    boot, instead of Arduino's Serial. Serial queued received bytes one at a time and lost most
    packets above ~2 Mbit/s (94% with 4 parallel 1,400-byte ping streams; 0% now). The boot log
    is short; the 2 s `config` escape and the BOOT button still lead to Configuration Mode.
- XIAO ESP32-C5: the XIAO's own BOOT button (GPIO28) now works like the carrier's PAIR button
  (GPIO9): Configuration Mode at boot or by a 3 s hold, and the mode selection. A bare C5 off
  the carrier has a button too. Don't hold it across a reset (download mode).
- Configuration Mode dashboard redone for phones: three tabs (Setup, Tools, Device), segmented
  buttons for role and modes, only the fields the mode uses, one-line hints, radio settings
  folded, Save & reboot enabled only after a change, light or dark following the device. Same
  JSON API. The page moved to `firmware/src/system/dashboard_html.h`, served from flash;
  `tools/dashboard_preview.py` serves it on a PC with a fake API.
- CAN on the v2 carriers (Motor bus CAN, J6), tested with an AgileX PiPER: piper_sdk reads
  at 200 Hz and slow joint moves, both ways below (docs/guides/can.md).
  - **Wired:** the node's USB port speaks slcan; `tools/slcan_up.sh` attaches it as a SocketCAN
    interface.
  - **Wireless:** CAN frames travel in batches through a Hub (new messages 0x39/0x3A, node
    device type CAN bus). `cereb-wireless-bridge` gives each CAN node an slcan PTY
    (`/tmp/cereb/can-XXXX`) for `slcand`. 30 min of piper_sdk against a fake PiPER: commands
    0.001% lost, feedback 0.02% (radio), all counted.
  - Wired CAN: a full USB RX buffer could garble a line and close the channel; the native-USB
    RX buffer is now 8 KB.
- SO-101 leader -> PiPER teleop from the PC (`cereb.tools.so101_piper_teleop`), dry run by
  default; not yet run live on the PiPER.
- ESP-NOW on 2.4 GHz now sends at 6 Mbps, as 5 GHz already did (was 1 Mbps). 1 Mbps couldn't
  carry a CAN arm's traffic (61% delivered, 300 ms round trips); 6 Mbps carries it with room
  (docs/history/measurements.md, radio probe), and halves wireless-mode SO-101 reads (single
  10.9 -> 6.0 ms, sync 5.0 -> 3.2 ms medians). 6 Mbps is about 8 dB less sensitive, so range
  is shorter; `-D CEREB_ESPNOW_PHY_RATE=WIFI_PHY_RATE_1M_L` builds the old rate. Every board
  receives any rate, so mixed firmware still talks.
- Nodes on a PC's USB port that nobody had open stalled for up to 2 s at every log line
  (Arduino-ESP32 3.x's native USB serial waits out "host backpressure" 20 x 100 ms per write;
  2.0.17 dropped the text). Wireless-mode relays timed out (0 of 30 pings answered), and a
  paired follower would stutter. A native-USB node's TX buffer is now 4 KB, and loop() sets the
  TX timeout by how full it is: nearly full (nobody reading) 0, so nothing waits; otherwise the
  default, so long replies go out whole (a timeout of 0 throughout cut rs485test's 429-byte
  reply to 64-178 bytes even with the host reading). Hubs keep the default.
- RS-485 on the v2 carriers (motor bus RS485): passes the self-test, the two-board cross-test
  and wired mode with dynamixel_sdk against fake servos on two C5 carriers (docs/roadmap.md).
- 5 GHz run on hardware (two C5 carriers): wireless mode and paired mode (docs/history/measurements.md).
- Every board builds on Arduino-ESP32 3.3 (ESP-IDF 5.5) from the pioarduino platform, pinned
  in `firmware/platformio.ini`; the C3 boards and the HAT (A) move from Arduino 2.0.17, which
  gets no more fixes. One toolchain: `tools/pio.sh` (was `tools/pio-c5.sh`) builds every board in
  its own PlatformIO home. The code paths kept only for ESP-IDF 4.4 are gone: the legacy TWAI
  driver (CAN is esp_twai on every board), the one-call ESP-NOW rate, and the old ESP-NOW
  callback signatures. Known cost: on the HAT (A)'s classic ESP32, ESP-IDF 5.5 adds ~0.36 ms on
  average between the radio and ESP-NOW callbacks, so round trips through it are 0.3-0.5 ms
  longer; pose -> servo and pose -> feedback are unchanged, and the C3 and C5 aren't affected
  (docs/history/measurements.md).
- 4 MB boards use the `min_spiffs.csv` partition table (two 1.875 MB app slots, 128 KB
  filesystem): the Arduino 3.3 image is ~1.1-1.2 MB, close to the default table's 1.25 MB slots.
  Flash once over USB to get it (OTA keeps a board's table); settings survive.
- CAN: `can_bus::end()` could panic the C3 (`Load access fault` in FreeRTOS's timer task, about
  1 run in 3 of the CAN test): ESP-IDF's esp_twai driver hands event-group updates from its
  interrupt to the timer task, and deleting the node right after a self-test freed the group
  first. end() now waits for transmissions, disables the node and lets the timer task catch up
  before deleting it (200 self-tests in a row, no panic).
- Monitor Hub on Auto never settled when the pair was at the edge of the band (channel 1: only
  channels 1-2 hear it): after a round that didn't agree yet it stayed on the last channel probed,
  silent past the 3 s grace, which wiped the previous round. It now goes back to the busiest
  channel between rounds (pair on channel 1: 3004 poses captured, none missed; was 395 of 2830).
- Paired mode: the follower writes each pose to its servos as it arrives instead of on its next
  50 Hz tick; a pose reaches the servos 0.7 ms after it arrives on average (was ~10 ms, up to
  20). The follower's status line reports it (`pose to servo avg/max`).
- Radio channel: a follower or wireless node could pair or register while on the channel next
  to its leader's or Hub's (neighbouring channels overlap) and then lose packets. Pairing
  packets and Hub announces now carry the sender's channel, and the board moves there first.
  Appended fields, no protocol change: boards with older firmware still pair and register
  (without the check).
- Monitor Hub on Auto: before settling it counts the pair's packets on every channel and stays
  on the busiest once two rounds agree (~9 s); a nearby node is heard several channels away.
  It also no longer "loses" the pair every few seconds (a race on the last-traffic time), which
  made it search again and miss packets. Pose capture 99.3% (was 0-37% with the pair on 6).
- `host/experiments/bench_latency.py`: read-only latency benchmark for wired, wireless and
  paired mode (results: docs/history/measurements.md).
- New board: Cereb carrier v2 with a XIAO ESP32-C5 (`cereb-carrier-v2-c5`, hardware `v2`). Same
  carrier, the C5's own GPIOs (include/boards/cereb_carrier_v2_c5.h); input-voltage sense isn't
  available (its pin has no ADC on the C5). Built with the pioarduino platform (Arduino-ESP32
  3.3, ESP-IDF 5.5), which the C5 needs, in its own PlatformIO home (`tools/pio-c5.sh`); every
  other board stays on Arduino-ESP32 2.0.17. Run on hardware as an SO-101 follower: wired mode
  1000/1000 sync reads of 6 servos (median 1.2 ms); paired on 2.4 GHz with a HAT (A) leader,
  60 s: 2995 poses (4 missed), round trip 3.3 ms median, pose to servo 0.4 ms.
- ESP-NOW rate on ESP-IDF 5 (the C5): set per peer (`esp_now_set_peer_rate_config`), since the
  one-call setting fails on a Wi-Fi 6 chip (`ESP-NOW rate 0 -> ESP_FAIL` at boot) and left the
  C5 on ESP-IDF's default rate -- and 5 GHz without its 6 Mbps. Checked by building with 24 Mbps:
  the follower's round trip fell from 3.3 to 1.9 ms. The C3 and HAT (A) builds are unchanged.
- WiFi band setting (`"wifi_band"`: `"2G"` default, or `"5G"` on dual-band boards): ESP-NOW on
  5 GHz, channels 36/40/44/48, at 6 Mbps. Every board of a network must be on the same band
  (docs/guides/configuring.md, "WiFi band").
- LED mode blink code: each BOOT press in Configuration Mode blinks the selected mode's number
  (1 wired / bridge, 2 wireless / monitor, 3 paired, 4 controller), and Run Mode plays its mode's
  code once at startup, so a board's mode can be read without serial or the dashboard
  (docs/guides/configuring.md).
- Congested channels (docs/latency-improvement.md):
  `cereb-wireless-bridge` sends no-reply writes without waiting and without asking for an
  acknowledgement; the Hub keeps one relay frame on the air per node, replaces a waiting goal
  write with a newer one and puts reads ahead of waiting goal writes; nodes queue up to 4
  requests. Under simulated congestion a single node at 100 Hz no longer builds a growing
  backlog. Simulated congestion on the Hub (`--impair`, live `impair`/`stats` commands) for
  testing.
- Read subscriptions: `cereb-wireless-bridge` subscribes a read the client keeps repeating
  (e.g. lerobot's 30 Hz positions); the node repeats it on its bus and broadcasts each reply,
  and the bridge answers the client from the newest one (~0.5 ms instead of 6-35 ms). Two
  nodes under heavy simulated congestion: 1 failed read in 598 instead of 568 in 579.
  `--no-stream` turns it off. New messages: update every board.
- Paired mode: poses and feedback stream by broadcast, one frame on the air at a time; the
  follower drops poses older than one it has. Overview of what travels by broadcast:
  docs/broadcast-streams.md.
- Only writes repeated at a steady rate are streams; one-off broadcast-ID writes (lerobot's
  configure()) go unicast and wait for the node's acknowledgement.
- Broadcast goal writes: repeated goal writes go from the Hub to a node as one broadcast (no MAC
  ACK, no retries, newest wins; the node drops older ones; the last goal is repeated if the
  stream pauses). `--no-broadcast-writes` keeps them unicast.
- **Radio channel setting** (update every board together: older firmware stays on channel 1).
  The board that owns a network -- a Hub, or a paired-mode Leader -- has "Radio channel: Auto /
  1-11" on its dashboard; Auto takes the quietest channel by a scan at boot (a monitor Hub finds
  its pair). Every other board hops through the channels until it hears its Hub or leader, so
  nodes always follow their Hub. The Hub announces itself every second (was every 5 s once nodes
  had registered). Status lines show the channel. ESP-NOW peers no longer hard-code channel 1.
- ESP-NOW transmit rate is a build setting (`CEREB_ESPNOW_PHY_RATE`, default 1 Mbps); 6 Mbps
  was tried against interference bursts and didn't help.
- `cereb-wireless-bridge`: a reply that arrives after the motor SDK gave up on its request is
  dropped instead of being handed to the next request. Before, one such late reply left every
  later read one request behind (stale positions, ~0.4 ms "reads"), e.g. after a burst of radio
  trouble. The summary line counts "stale replies dropped". `--hub-log` prints the Hub's own log.
- Hub status line: longest USB write in the last 2 s and how many took over 10 ms.
- Wireless mode with a LEAP Hand: full 16-servo reads failed ~3% of the time ("There is no
  status packet!"), now ~0.1% (5 in 5,000; median 12 ms, was 17.6 ms).
  - Node: a multi-servo read whose reply comes back short (a servo missed the previous one's
    reply and the chain stopped) is read once more on the bus. The relay also returns as soon
    as the expected number of status packets is in, instead of after 2 ms of silence. The
    wireless status line counts the re-reads.
  - `cereb-wireless-bridge`: the wait before retrying a read grows with the servos answering it
    (`--per-servo-timeout`, 0.7 ms each past 6), so a 16-servo read isn't retried while its
    reply is still on the way.
- Configuration Mode reads the BOOT button about 1 s after the restart instead of ~5 s: the
  dashboard's WiFi channel scan runs in the background, and the SoftAP comes up when it ends.
  A scan longer than the WiFi library's 6 s limit no longer falls back to channel 6.
- Host tools ask the Hub what it is (new Hub info query on USB, answered in bridge and monitor
  mode) and print it: `Hub: /dev/ttyACM2 (47B0, bridge mode, group 0, firmware ...)`. A Hub in
  the wrong mode stops the tool with how to switch it: `cereb-wireless-bridge`,
  `cereb-list-nodes` and `cereb-torque-bridge` need bridge mode, `cereb-paired-monitor`
  monitor mode. A Hub with older firmware gets a warning and the tool carries on.
- Paired mode: an arm that isn't answering (servo power off at boot, or lost mid-run for 0.5 s)
  is read again every 2 s on a leader or follower; when it answers, a leader goes passive and a
  follower engages with a soft start, as at pairing. Before, an arm without power at boot
  stayed unused until the board was reset. Status lines show "(arm not ready, retrying)" and,
  on a leader, "(no feedback for Ns -- follower arm not ready?)".
- **Teleop mode is renamed Paired mode** everywhere: two nodes, leader and follower, linked node to
  node with no Hub or PC (a `monitor` Hub can listen). Lerobot teleoperation through wired or
  wireless mode is not this mode, and the old name suggested it was. Settings JSON: `"node_mode":
  "PAIRED"`; `"TELEOP"` is refused (scripts must change). Status lines say `paired leader` /
  `paired follower`; `cereb-teleop-monitor` is now `cereb-paired-monitor` (reinstall: `pip
  install -e host`); the guide is `docs/guides/paired.md`. Saved settings keep their mode.
- New board: Cereb carrier v2 (`cereb-carrier-v2`, hardware `v2`), a XIAO ESP32-C3 on the v2
  carrier (KiCad sources in `hardware/carrier-v2/`). Own GPIO map, onboard status LED. The
  firmware drives the TTL bus; RS-485, CAN and voltage-sense pins are defined but not used yet.
  Run on hardware: wired mode (1000/1000 ping+reads of an STS3215) and paired mode as an SO-101
  follower, with a Waveshare HAT (A) as the leader.

## 0.5.0 (2026-10-16)

Boards: XIAO ESP32-C3 (`esp32-c3-xiao`), C3 SuperMini (`esp32-c3`), Waveshare Bus Servo Driver
HAT (A) (`ws-bus-servo-hat-a`, now run on hardware: wired, wireless, teleop, OTA). Protocol 4.

**Radio protocol 3 → 4: update every board together.**

- Group number (0-255, default 0) on every board, set on the dashboard. Every packet carries it
  and boards ignore other groups, so several teleop pairs or Hub/node sets can work side by
  side without pairing or registering across sets. Status lines show the group and how many
  other-group packets were ignored. The raw-relay payload cap is 241 bytes (was 242).
- Repository reorganized: host tools are an installable package (`pip install -e host`;
  `cereb-ota`, `cereb-list-nodes`, `cereb-teleop-monitor`, `cereb-wireless-bridge`,
  `cereb-torque-bridge`); `Cereb_spec.md` and the README are split into `docs/` (guides,
  architecture, protocol, boards, history); native tests live in `firmware/test/native`;
  `tools/check.sh` runs every offline check. `host/bridge.py` (HTTP torque loop, unusable since
  nodes serve no dashboard in Run Mode) is removed.
- Host tools no longer assume a fixed Hub port (`/dev/ttyACM2` etc.): they use the only board
  plugged in, or `--hub-port` as a path or MAC suffix (`47B0`), or `CEREB_HUB_PORT`. No port is
  opened to find it.
- Settings: an unknown name in the settings JSON (e.g. `"device_type":"SO101"`) is refused
  with an error listing the allowed names, instead of being saved as the default (MOCK). The
  dashboard shows the error instead of "saved".
- Dashboard shows only the settings the chosen mode uses: no arm type in wired or wireless, no
  role in wired or controller, no group in wired or controller.
- Dashboard **Scan bus** (and `scan` on USB serial in Configuration Mode): finds the servos on
  the motor bus -- protocol, baud rate, IDs, models, voltage -- with pings and reads only, and
  suggests the arm type and baud rate for an SO-101 or LEAP Hand.
- BOOT button in Configuration Mode: short presses select the run mode (wired, wireless,
  teleoperation, controller; a Hub: bridge, monitor), a 2 s hold saves it and starts Run Mode.
  That reboot skips the 2 s boot window, so an early press doesn't go back to Configuration Mode.
- Dashboard: Mode list in the order wired, wireless, teleoperation, controller; the shown BOOT
  selection; LED controls only on boards with a firmware-driven LED (the SuperMini).
- `cereb-ota`: retries reading the board's info after joining its SoftAP, and reports a
  failed upload instead of crashing.

- The firmware version is kept in one place, `firmware/VERSION`, instead of each build setup in
  `platformio.ini`.
- This changelog, version tags, and `tools/release.sh` for publishing a release.
- The build time on the dashboard and at boot is now the time the image was built, as
  `YYYY-MM-DD HH:MM:SS`. Before, it was when `main.cpp` was last compiled, so it often stayed
  the same across builds (and the dashboard and boot message could disagree).
- `cereb-ota` says how long it waited when the board's reply doesn't arrive.

## 0.4.0 (2026-10-15, commit 38dd454)

Boards: XIAO ESP32-C3 (`esp32-c3-xiao`), C3 SuperMini (`esp32-c3`), Waveshare Bus Servo Driver
HAT (A) (`ws-bus-servo-hat-a`, new). Protocol 3 (unchanged).

- Waveshare Bus Servo Driver HAT (A) support: built, not yet run on hardware.
- Each board's pins and features are in their own file, `firmware/include/boards/`.
- Wired mode on a board with a USB-UART chip (the HAT) runs USB serial at the motor baud rate.
- USB serial runs at 921600 (native-USB C3 boards ignore the setting); host tools take `--baud`.
- Received radio packets are queued and handled in the main loop, not in the radio callback.
  Fixes pairing/Hub registration state being changed from two places at once, and a relayed
  torque-limit command using the servo bus from inside the callback. The `status` line shows
  packets dropped because the queue was full.
- OTA: the board closes the connection before restarting, so the upload reply isn't lost;
  `ota_update.py` reports a missing reply instead of crashing.

## 0.3.0 (2026-10-14, commits 338c138, 90d1a24)

Boards: XIAO ESP32-C3, C3 SuperMini. Protocol 3.

- First versioned firmware. Firmware version, hardware version and board model are compiled into
  the image, shown at boot, on the dashboard and at `/api/info`.
- Over-the-air firmware updates from the dashboard or `host/ota_update.py`; a board refuses an
  image built for another board or hardware version. A new image runs on trial and is kept after
  15s of running, otherwise the board goes back to the previous one.
- Dashboard pages are sent with `Cache-Control: no-store` (90d1a24), so a browser never shows a
  page saved from another board.

## Before 0.3.0

Not versioned. See `git log` up to commit ae33186.
