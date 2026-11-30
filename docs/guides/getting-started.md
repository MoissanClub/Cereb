# Getting started: prerequisites, building and flashing

## Prerequisites

- At least two supported boards (a Hub + at least one node; the full bench setup used
  throughout this project's development is two nodes + one Hub), each connected over USB:

  | Board | PlatformIO env | Hardware | Notes |
  |---|---|---|---|
  | Cereb carrier v2 (XIAO ESP32-C3 soldered on; [`hardware/carrier-v2/`](../../hardware/carrier-v2/README.md)) | `cereb-carrier-v2-c3` | `v2` | TTL, RS-485 and CAN; run on hardware in wired mode, as a paired-mode SO-101 follower and on CAN. Called `cereb-carrier-v2` before 2026-11-29 |
  | Cereb carrier v2 with a XIAO ESP32-C5 instead | `cereb-carrier-v2-c5` | `v2` | dual-band: ESP-NOW on 2.4 or 5 GHz ([configuring.md](configuring.md), "WiFi band"); run on hardware in wired mode, as a paired-mode SO-101 follower, and on CAN |
  | [Waveshare Bus Servo Driver HAT (A)](https://www.waveshare.com/bus-servo-driver-hat-a.htm) | `ws-bus-servo-hat-a` | `A` | ESP32-WROOM-32; run on hardware as a paired-mode SO-101 leader |
  | [Seeed Bus Servo Driver Board for XIAO](https://www.seeedstudio.com/Bus-Servo-Driver-Board-for-XIAO-p-6413.html) with a XIAO ESP32-C3 or C5 | `seeed-bus-servo-xiao-c3`, `seeed-bus-servo-xiao-c5` | `v1` | TTL bus only (automatic direction); works with a XIAO C3 (2026-11-29), C5 not yet run on hardware. Open the board's JP1/JP2 jumpers (its own USB-UART) with a XIAO fitted |

  Released images (GitHub Releases, from 0.6.0) cover the two v2 carriers, the HAT and
  the Seeed bus servo board (C3, C5)
  ([ota-and-releases.md](ota-and-releases.md)). The hand-wired carrier v1 prototypes'
  builds were removed on 2026-11-29. A Hub on a bare XIAO module (no carrier) uses the v2
  image for its chip: `cereb-carrier-v2-c3` (C3) or `cereb-carrier-v2-c5` (C5).

  Pins and features live in `firmware/include/boards/`. On the HAT, set switch SW1 to the
  ESP32 position. Its USB-C ("ESP32") port is a CH343 USB-UART, so its serial speed is real:
  host tools open Hub/node ports at 921600 (`--baud` to change), and in wired mode the port
  runs at the motor baud rate, which is what lerobot and the motor SDKs open it at anyway.
  The HAT feeds its input voltage straight to the servos.
- [PlatformIO](https://platformio.org/) for building/flashing, through `tools/pio.sh` (same
  arguments as `pio`). Every board builds on Arduino-ESP32 3.3 from the community pioarduino
  platform, which PlatformIO's own `espressif32` platform doesn't ship. On first use the script
  installs PlatformIO in its own venv and home (`~/.platformio-pioarduino`), so an existing
  `~/.platformio` is never touched. Needs `python3` with `venv`.
- Python 3 with `pyserial` installed, for everything under `host/`:
  ```bash
  pip install pyserial
  ```
- `esptool.py` ships with that PlatformIO install
  (`~/.platformio-pioarduino/packages/tool-esptoolpy/esptool.py`) — used below for full chip
  erases.

## Flashing a release image

Each GitHub Release has a `-full.bin` per board ([ota-and-releases.md](ota-and-releases.md)):
bootloader, partition table and app in one file. Write it at 0x0 with
[esptool](https://docs.espressif.com/projects/esptool/) (`pip install esptool`); this also
clears any saved settings (the diagnostics history stays), so the board starts in
Configuration Mode:

```bash
esptool --port /dev/ttyACM0 write-flash 0x0 cereb-X.Y.Z-<board>-full.bin
```

Then configure it ([configuring.md](configuring.md)). Later updates go over WiFi with the
plain `.bin`.

## Building and flashing

Every board (Node or Hub, whichever role you intend to configure it as) runs the identical
binary — see spec §5 for Leader/Follower and §6.5 for Node vs. Hub.

```bash
tools/pio.sh run -d firmware -e cereb-carrier-v2-c3  # just build one board's image
```

**A full chip erase before flashing is strongly recommended.** Across extensive bench testing,
a plain `pio run -t upload` (overwriting the app partition only) repeatedly left ESP-NOW/WiFi
state in a way that caused unreliable pairing — a full erase reliably produced clean,
stable behavior every time it was tried. The best-supported explanation (docs/architecture.md 
Bring-Up Gotcha section at the end of §7): the ESP-IDF WiFi stack defaults to reusing cached
RF/PHY calibration data from NVS rather than recalibrating from scratch, unless NVS was wiped
— and this firmware's partition table has no dedicated `phy_init` partition, so that cached
data (and the WiFi driver's own persisted connection state, since `WiFi.persistent(false)` is
never called) shares the same 20KB NVS partition a plain reflash never touches. Find each
board's port first (`ls /dev/ttyACM*`), then:

```bash
python3 ~/.platformio-pioarduino/packages/tool-esptoolpy/esptool.py --port /dev/ttyACM0 erase_flash
tools/pio.sh run -d firmware -e cereb-carrier-v2-c3 -t upload --upload-port /dev/ttyACM0
```

The 4 MB boards (every C3 board and the HAT) use the `min_spiffs.csv` partition table, with two
1.875 MB app slots, since the Arduino 3.3 image doesn't leave much room in the default table's
1.25 MB ones. A board last flashed with firmware built on Arduino 2.0.17 has the old table:
flash it once over USB (OTA doesn't change the partition table). Saved settings survive, since
both tables put `nvs` in the same place, unless you erase the chip.

Repeat for every other board (nodes and the Hub alike — flash the same binary to all of them)
on its own port. Immediately after flashing, each board boots into **Configuration AP Mode**
([configuring.md](configuring.md)) since its NVS settings are now blank.

> The XIAO ESP32-C3 and C5 have no separate USB-UART bridge chip, only the native
> USB-Serial-JTAG peripheral — `platformio.ini` already sets `ARDUINO_USB_CDC_ON_BOOT=1` to
> route `Serial` onto it correctly. Without this, `Serial.print()` output silently goes nowhere.
