# Cereb

**A wireless link for robot arms and hands.** Cereb is ESP32 firmware (plus a carrier board) that
sits on a robot's motor bus and carries it over the air with
[ESP-NOW](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/network/esp_now.html).
Use it instead of a USB servo adapter such as a ROBOTIS U2D2 or a Feetech URT-1:
[lerobot](https://github.com/huggingface/lerobot) and the servo SDKs talk to the
robot unchanged, without a USB cable to it. A leader arm can also drive a follower arm directly,
with no PC at all.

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

A **node** is a board on a robot's motor bus; a **Hub** is a board on the PC's USB, bridging it
to nodes. A board's firmware is the same whatever its job: role and mode are settings, chosen on
the board's own web page.

| Mode | What it does | Hub |
|---|---|---|
| `paired` | A leader arm drives a follower arm directly, 50 Hz | none, or a `monitor` Hub to watch |
| `wireless` | The PC talks to the servos over the air (lerobot, `scservo_sdk`, `dynamixel_sdk`) | a `bridge` Hub |
| `wired` | A USB-to-servo-bus adapter | none |

The same boards also carry CAN (wired as an slcan adapter, or wireless through a Hub), and a Hub
can give the PC WiFi over its USB port ([guide](docs/guides/usb-wifi.md)).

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

| Board | Chip | Motor buses | Firmware image |
|---|---|---|---|
| [Seeed Bus Servo Driver Board for XIAO](https://www.seeedstudio.com/Bus-Servo-Driver-Board-for-XIAO-p-6413.html) with a XIAO ESP32-C3 | ESP32-C3 | TTL | `seeed-bus-servo-xiao-c3` |
| The same with a XIAO ESP32-C5 (not yet run on hardware) | ESP32-C5, 2.4 + 5 GHz | TTL | `seeed-bus-servo-xiao-c5` |
| [Waveshare Bus Servo Driver HAT (A)](https://www.waveshare.com/bus-servo-driver-hat-a.htm) | ESP32 | TTL | `ws-bus-servo-hat-a` |
| [Cereb carrier v2](hardware/carrier-v2/README.md) (open hardware, build it yourself) with a XIAO ESP32-C3 | ESP32-C3 | TTL, RS-485, CAN | `cereb-carrier-v2-c3` |
| Cereb carrier v2 with a XIAO ESP32-C5 | ESP32-C5, 2.4 + 5 GHz | TTL, RS-485, CAN | `cereb-carrier-v2-c5` |

A Hub needs no motor bus: a bare XIAO ESP32-C3 or C5 works, with the carrier image for its chip.
Pins and details: [docs/boards.md](docs/boards.md).

## Quick start

1. **Flash a board.** Each [release](https://github.com/jrklab/Cereb/releases) has, per board, a
   `-full.bin` image for a new board over USB, and a plain `.bin` for updates over WiFi. With
   [esptool](https://docs.espressif.com/projects/esptool/) (`pip install esptool`), and the
   board's serial port as PORT
   ([finding it](docs/guides/getting-started.md#finding-the-serial-port)):

   ```bash
   esptool --port PORT write-flash 0x0 cereb-X.Y.Z-seeed-bus-servo-xiao-c3-hwv1-full.bin
   ```

   The full image also clears saved settings. To build from source instead:
   `tools/pio.sh run -d firmware -e <image> -t upload --upload-port PORT`
   ([getting started](docs/guides/getting-started.md)).
2. **Configure it.** A new board starts its own WiFi network, `Cereb-XXXX`. Join it and open
   http://192.168.4.1 to set the role (node or Hub), the mode, the robot and a group number
   ([configuring](docs/guides/configuring.md)). Save, and the board restarts in that mode.
3. **Use it:** the guide for your mode, below. For `wireless`,
   [install the host tools](docs/guides/getting-started.md#install-the-host-tools) (clone this
   repository, `pip install -e host`) and run `cereb-wireless-bridge`, which gives lerobot a serial port
   ([wireless + lerobot](docs/guides/wireless-lerobot.md)).

## Documentation

- **Guides:** [getting started](docs/guides/getting-started.md) ·
  [configuring a board](docs/guides/configuring.md) · [paired](docs/guides/paired.md) ·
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

Issues and pull requests are welcome: [CONTRIBUTING.md](CONTRIBUTING.md) has the checks to run,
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
