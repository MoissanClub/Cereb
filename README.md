# Cereb

**A wireless link for robot arms and hands.** Cereb is ESP32 firmware (plus a carrier board) that
sits on a robot's motor bus and carries it over the air with
[ESP-NOW](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/network/esp_now.html).
Use it instead of a USB servo adapter such as a ROBOTIS U2D2 or a Feetech URT-1:
[lerobot](https://github.com/huggingface/lerobot) and the servo SDKs talk to the
robot unchanged, without a USB cable to it. A leader arm can also drive a follower arm directly,
with no PC at all.

<a href="https://youtu.be/7uW6UmKKwzk"><img src="https://img.youtube.com/vi/7uW6UmKKwzk/hqdefault.jpg" width="480" alt="Video: two SO-101 arms with no PC; the follower copies the leader and picks up an egg"></a>

**Watch:** [two SO-101 arms, no PC, picking up an egg](https://youtu.be/7uW6UmKKwzk) (22 s) ·
[teach and replay from a phone](https://youtu.be/mshcZwIXSrA) (43 s)

```mermaid
flowchart TB
  subgraph paired ["Paired: no PC"]
    direction LR
    L["Leader arm"] --- N1["Cereb node"] -.-|"ESP-NOW, 50 Hz"| N2["Cereb node"] --- F["Follower arm"]
  end
  subgraph wireless ["Wireless: through a Hub"]
    direction LR
    PC["PC running lerobot"] ---|USB| H["Cereb Hub"] -.-|ESP-NOW| N3["Cereb node"] --- A["Arm or hand"]
  end
  subgraph wired ["Wired: a USB servo adapter"]
    direction LR
    PC2["PC"] ---|USB| N4["Cereb node"] --- A2["Arm or hand"]
  end
  paired ~~~ wireless ~~~ wired
```

A **node** is a board on a robot's motor bus; a **Hub** is a board on the PC's USB. Every board
runs the same firmware: what it does is a setting, chosen on the board's own web page.

## What do you want to do?

| Goal | Boards | Start here |
|---|---|---|
| **Control arms wirelessly from a PC** (lerobot, servo SDKs) | a Hub + a node per arm | [Quickstart](docs/quickstart/wireless.md) |
| **Drive a follower arm from a leader arm, no PC** | a node per arm | [Quickstart](docs/quickstart/paired.md) |
| **Use a board as a USB servo adapter** (instead of a U2D2 or URT-1) | one node | [Quickstart](docs/quickstart/wired.md) |
| **Use the Hub as your PC's WiFi** | one Hub | [Quickstart](docs/quickstart/pc-wifi.md) |
| **Teach an SO-101 a motion** by hand, then play it back | one node | [Quickstart](docs/quickstart/teach-replay.md) |
| **Make a LEAP Hand crawl**, started from your phone | one node | [Quickstart](docs/quickstart/leap-crawl.md) |
| **Update the firmware** | | [Quickstart](docs/quickstart/update.md) |
| **Something went wrong:** get a diagnostics report | | [Quickstart](docs/quickstart/diagnostics.md) |

Every board drives TTL servos (Feetech, Dynamixel). The Cereb carrier also has RS-485, and CAN
for arms such as the AgileX PiPER (wired and wireless so far, not paired:
[motor buses](docs/guides/interfaces.md)).

![The three motor buses: TTL (Feetech, Dynamixel; SO-101, LeKiwi, ALOHA, LEAP Hand), RS-485
(Dynamixel -R, Unitree; ROBOTIS OP3) and CAN (DaMiao, RobStride, CyberGear; AgileX PiPER,
OpenArm), all on one Cereb carrier, with CAN FD planned for v3](docs/images/motor-buses.svg)

## Status

Cereb is young: it works on the robots below, on the bench. Check the guide for your setup
before relying on it.

| Robot | Motors | Tested | Not yet |
|---|---|---|---|
| [SO-101](https://github.com/TheRobotStudio/SO-ARM100) (lerobot) | Feetech STS3215, TTL | wired, wireless with lerobot, paired leader/follower | |
| LEAP Hand | Dynamixel XL330, TTL, 4 Mbaud | wireless with `dynamixel_sdk` | paired mode (SO-101 only so far) |
| AgileX PiPER | CAN, 1 Mbit/s | wired CAN (slcan) and wireless CAN with [`piper_sdk`](https://github.com/agilexrobotics/piper_sdk), slow joint moves | paired with a CAN follower; SO-101 leader driving a real PiPER |
| RS-485 servos (Dynamixel -R and others) | RS-485 | the board's own loopback and board-to-board tests | a real RS-485 servo |

## Hardware

| | Board | Chip | Motor buses | Firmware image |
|---|---|---|---|---|
| <img src="docs/images/board-seeed-bus-servo-xiao.jpg" width="70" alt="Seeed Bus Servo Driver Board with a XIAO ESP32-C3"> | [Seeed Bus Servo Driver Board for XIAO](https://www.seeedstudio.com/Bus-Servo-Driver-Board-for-XIAO-p-6413.html) with a XIAO ESP32-C3 | ESP32-C3 | TTL | `seeed-bus-servo-xiao-c3` |
| | The same with a XIAO ESP32-C5 (not yet run on hardware) | ESP32-C5, 2.4 + 5 GHz | TTL | `seeed-bus-servo-xiao-c5` |
| <img src="docs/images/board-ws-bus-servo-hat-a.jpg" width="130" alt="Waveshare Bus Servo Driver HAT (A)"> | [Waveshare Bus Servo Driver HAT (A)](https://www.waveshare.com/bus-servo-driver-hat-a.htm) | ESP32 | TTL | `ws-bus-servo-hat-a` |
| <img src="docs/images/board-cereb-carrier-v2.jpg" width="125" alt="Cereb carrier v2 with a XIAO ESP32-C5"> | [Cereb carrier v2](hardware/carrier-v2/README.md) (open hardware, build it yourself) with a XIAO ESP32-C3 | ESP32-C3 | TTL, RS-485, CAN | `cereb-carrier-v2-c3` |
| | Cereb carrier v2 with a XIAO ESP32-C5 (pictured) | ESP32-C5, 2.4 + 5 GHz | TTL, RS-485, CAN | `cereb-carrier-v2-c5` |

A Hub needs no motor bus: a bare XIAO ESP32-C3 or C5 works, with the carrier image for its chip.
Pins and details: [docs/boards.md](docs/boards.md).

### Compared with a USB adapter

A Cereb board takes the place of the USB adapter on each arm and keeps working as one in wired
mode, so nothing changes for lerobot or your SDK. The same hardware also does:

| | USB adapter (Waveshare Bus Servo Adapter, Feetech URT-1, ROBOTIS U2D2, CANable) | Cereb |
|---|---|---|
| Wired to the PC over USB | ✓ | ✓ ([wired mode](docs/quickstart/wired.md)) |
| Wireless to the PC; the SDK still sees a serial port or CAN interface | — | ✓ ([wireless mode](docs/quickstart/wireless.md), one Hub per PC) |
| Leader to follower teleop with no PC | — | ✓ ([paired mode](docs/quickstart/paired.md)) |
| Bus scan, servo test, settings | PC app (Feetech FD, Dynamixel Wizard) | From a phone, no install ([Configuration Mode](docs/guides/configuring.md)) |
| Ready-made actions: SO-101 teach and replay, LEAP Hand crawl | — | ✓ ([teach and replay](docs/quickstart/teach-replay.md), [crawl](docs/quickstart/leap-crawl.md)) |
| Firmware update | USB, where possible | Over WiFi, or USB ([update](docs/quickstart/update.md)) |
| TTL, RS-485 and CAN | One adapter per bus type | All three on the Cereb carrier |
| Cost per arm (2026-12) | $5–47; CAN $19–235 | $10–23, plus $5–7 for a Hub |

## Documentation

- **Quickstarts:** [wireless + lerobot](docs/quickstart/wireless.md) ·
  [leader → follower, no PC](docs/quickstart/paired.md) ·
  [USB servo adapter](docs/quickstart/wired.md) · [the Hub as the PC's WiFi](docs/quickstart/pc-wifi.md) ·
  [SO-101 teach and replay](docs/quickstart/teach-replay.md) · [LEAP Hand crawl](docs/quickstart/leap-crawl.md) · [updating the firmware](docs/quickstart/update.md) ·
  [diagnostics report](docs/quickstart/diagnostics.md)
- **Guides:** [getting started](docs/guides/getting-started.md) ·
  [configuring a board](docs/guides/configuring.md) ·
  [motor buses: TTL, RS-485, CAN](docs/guides/interfaces.md) · [paired](docs/guides/paired.md) ·
  [wireless + lerobot](docs/guides/wireless-lerobot.md) · [wired](docs/guides/wired.md) ·
  [CAN, wired and wireless](docs/guides/can.md) ·
  [SO-101 -> PiPER teleop](docs/guides/so101-piper-teleop.md) ·
  [the Hub as the PC's WiFi](docs/guides/usb-wifi.md) ·
  [OTA updates and releases](docs/guides/ota-and-releases.md) ·
  [troubleshooting](docs/guides/troubleshooting.md)
- **Design:** [architecture](docs/architecture.md) · [wire protocol](docs/protocol.md) ·
  [boards and hardware](docs/boards.md) · [wireless CAN](docs/wireless-can.md) ·
  [roadmap](docs/roadmap.md)
- **History:** [bring-up notes](docs/history/bring-up-notes.md) ·
  [measurements](docs/history/measurements.md) · [CHANGELOG](CHANGELOG.md)

## Safety

Cereb drives real motors. Paired, wireless and wired modes pass on whatever the leader or the PC
commands, and an arm can move fast and hard.

- **Keep a hand on power** (or an E-stop) the first time a setup moves, and after any change to
  settings, wiring or firmware.
- **Never disable an arm that holds itself up in software** (for example AgileX PiPER's
  `DisableArm`): it cuts motor power and the arm falls. [docs/guides/can.md](docs/guides/can.md)
  has the PiPER notes.
- **Configuration Mode's WiFi network is open,** and the radio link isn't encrypted: see
  [SECURITY.md](SECURITY.md).
- **The software comes with no warranty** (see the licenses), and nothing here is certified for
  use around people.

## Contributing

Questions and ideas: [Discussions](https://github.com/MoissanClub/Cereb/discussions). Issues and pull
requests are welcome: [CONTRIBUTING.md](CONTRIBUTING.md) has the checks to run,
where things live in the repository, and the sign-off rule. Please follow the
[code of conduct](CODE_OF_CONDUCT.md). Security reports: [SECURITY.md](SECURITY.md).

## License

- **Software** (firmware, host tools, scripts): [Apache-2.0](LICENSE)
- **Hardware** (`hardware/`: board designs, footprints, symbols):
  [CERN-OHL-W-2.0](hardware/LICENSE)
- **Documentation** (`docs/`, `*.md`): [CC BY 4.0](docs/LICENSE)

[`REUSE.toml`](REUSE.toml) says which license covers which files, and [NOTICE](NOTICE) lists third-party
material.

"Cereb" and the Cereb logo are not covered by these licenses: boards built from these designs
need a different name unless they come from this project.
