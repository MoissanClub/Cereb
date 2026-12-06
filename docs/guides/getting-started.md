# Getting started: boards, host tools, flashing

## What you need

- **Boards:** one for wired mode; two nodes for paired mode; a Hub plus one or more nodes for
  wireless mode. Each connected over USB to flash it.

  | Board | PlatformIO env | Hardware version | Notes |
  |---|---|---|---|
  | Cereb carrier v2 with a XIAO ESP32-C3 ([`hardware/carrier-v2/`](../../hardware/carrier-v2/README.md)) | `cereb-carrier-v2-c3` | `v2` | TTL, RS-485 and CAN; run on hardware in wired mode, as a paired-mode [SO-101](https://github.com/TheRobotStudio/SO-ARM100) follower and on CAN. Called `cereb-carrier-v2` up to 0.7.0 |
  | Cereb carrier v2 with a XIAO ESP32-C5 | `cereb-carrier-v2-c5` | `v2` | as the C3 carrier, plus [ESP-NOW](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/network/esp_now.html) on 2.4 or 5 GHz ([configuring.md](configuring.md#wifi-band)) |
  | [Waveshare Bus Servo Driver HAT (A)](https://www.waveshare.com/bus-servo-driver-hat-a.htm) | `ws-bus-servo-hat-a` | `A` | ESP32-WROOM-32; run on hardware as a paired-mode SO-101 leader |
  | [Seeed Bus Servo Driver Board for XIAO](https://www.seeedstudio.com/Bus-Servo-Driver-Board-for-XIAO-p-6413.html) with a XIAO ESP32-C3 or C5 | `seeed-bus-servo-xiao-c3`, `seeed-bus-servo-xiao-c5` | `v1` | TTL only (automatic direction); C3 run on hardware (2026-11-29), C5 not yet. Open the board's JP1/JP2 jumpers (its own USB-UART) with a XIAO fitted |

  - **A Hub on a bare XIAO** (no carrier) uses the carrier image for its chip:
    `cereb-carrier-v2-c3` or `cereb-carrier-v2-c5`.
  - **Hardware version** is part of the release file names and is checked on updates
    ([ota-and-releases.md](ota-and-releases.md)).
  - **The HAT:** set switch SW1 to ESP32. Its USB-C ("ESP32") port is a CH343 USB-UART: host
    tools open it at 921600 (`--baud` to change); in wired mode it runs at the motor baud rate.
    It feeds its input voltage straight to the servos.
  - **Pins and features:** [`firmware/include/boards/`](../../firmware/include/boards/) and
    [boards.md](../boards.md).
- **To flash a release image:** [esptool](https://docs.espressif.com/projects/esptool/)
  (`pip install esptool`).
- **To build from source:** `python3` with `venv`. [`tools/pio.sh`](../../tools/pio.sh) installs
  [PlatformIO](https://platformio.org/) on first use in its own home
  (`~/.platformio-pioarduino`; an existing `~/.platformio` is untouched) and takes the same
  arguments as `pio`. Every board builds on Arduino-ESP32 3.3 from the pioarduino platform.
- **For wireless mode and the PC tools:** the host tools (next section).

## Install the host tools

The host tools need Python 3.10 or later and [pyserial](https://pyserial.readthedocs.io/)
(installed with them):

```bash
git clone https://github.com/MoissanClub/Cereb.git
cd Cereb
pip install -e host
```

This installs the `cereb` package and its commands ([`host/pyproject.toml`](../../host/pyproject.toml)):

- `cereb-wireless-bridge`: a serial port for lerobot and the servo SDKs, through a Hub
  ([wireless-lerobot.md](wireless-lerobot.md));
- `cereb-list-nodes`, `cereb-paired-monitor`: what a bridge or monitor Hub sees;
- `cereb-ota`: firmware updates over WiFi ([ota-and-releases.md](ota-and-releases.md));
- `cereb-usb-wifi`: the Hub as the PC's WiFi ([usb-wifi.md](usb-wifi.md));
- `cereb-report`: diagnostics and crash dumps ([troubleshooting.md](troubleshooting.md)).

Without installing, scripts also run from the tree with `PYTHONPATH=host`.

## Finding the serial port

Plug the board in and look for the port that appears:

- **Linux:** `/dev/ttyACM*` (XIAO boards, and usually the HAT's CH343; some drivers make it
  `/dev/ttyUSB*`). `/dev/serial/by-id/` names stay the same across replugs. Your user needs
  access to it (usually the `dialout` group).
- **macOS:** `/dev/cu.usbmodem*`; the HAT may also show as `/dev/cu.wchusbserial*` with WCH's
  driver.
- **Windows:** `COMn` (Device Manager, "Ports").

`python3 -m serial.tools.list_ports -v` (from pyserial) lists them on any OS.

## Flashing a release image

1. **Download** the board's `cereb-X.Y.Z-<board>-full.bin` from the
   [releases](https://github.com/MoissanClub/Cereb/releases) (file names:
   [ota-and-releases.md](ota-and-releases.md#release-images)).
2. **Write it at 0x0:**

   ```bash
   esptool --port PORT write-flash 0x0 cereb-X.Y.Z-<board>-full.bin
   ```

   The full image holds bootloader, partition table and app, and clears saved settings (the
   diagnostics history stays), so the board starts in Configuration Mode.
3. **Configure it:** [configuring.md](configuring.md). Later updates go over WiFi with the plain
   `.bin`.

## Building and flashing from source

Every board runs the same image whatever its role or mode
([architecture.md §6.5](../architecture.md#65-one-image-boot-roles-and-modes)).

```bash
tools/pio.sh run -d firmware -e cereb-carrier-v2-c3   # build only
esptool --port PORT erase-flash                        # recommended first (below)
tools/pio.sh run -d firmware -e cereb-carrier-v2-c3 -t upload --upload-port PORT
```

- **Erase first** (or flash a full image, which also clears settings): an upload keeps the
  saved settings and cached radio calibration (NVS), which has caused unreliable pairing
  ([troubleshooting.md](troubleshooting.md#full-chip-erase-vs-plain-reflash)). An erase also
  clears the diagnostics history.
- **After an erase** the board starts in Configuration Mode ([configuring.md](configuring.md));
  after a plain upload it keeps its settings and starts in Run Mode.
- **A full image from your own build:** `tools/full_image.sh <env> OUT.bin`
  ([`tools/full_image.sh`](../../tools/full_image.sh)).
- Repeat for every board, each on its own port.
