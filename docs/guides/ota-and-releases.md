# Firmware updates over the air, and release images

> **New to this?** Start with the [quickstart](../quickstart/update.md); this page is the reference.

A board running firmware 0.3.0 or later updates over WiFi, Node or Hub alike, and keeps its
settings. A new board, or one on older firmware, is flashed over USB once
([getting-started.md](getting-started.md#flashing-a-release-image)).

## Release images

Each [GitHub Release](https://github.com/MoissanClub/Cereb/releases) (from 0.6.0) has, per released
board:

- **`cereb-X.Y.Z-<board>.bin`:** the app, for updates over WiFi (this page).
- **`cereb-X.Y.Z-<board>-full.bin`** (from 0.8.0): bootloader, partition table and app, for a new
  board over USB with [esptool](https://docs.espressif.com/projects/esptool/):
  `esptool --port PORT write-flash 0x0 <file>`. It clears the saved settings;
  the diagnostics history stays. Made by [`tools/full_image.sh`](../../tools/full_image.sh),
  which also works on your own build.
- **`cereb-X.Y.Z-<board>.elf`:** decodes a crash dump from a board running that image
  (`cereb-report show`, [troubleshooting.md](troubleshooting.md)).
- **`SHA256SUMS`:** check the downloads with `sha256sum -c SHA256SUMS --ignore-missing`
  (macOS: `shasum -a 256 -c SHA256SUMS --ignore-missing`).

| Board | `<board>` |
|---|---|
| Cereb carrier v2, XIAO ESP32-C3 | `cereb-carrier-v2-c3-hwv2` (`cereb-carrier-v2-hwv2` up to 0.7.0) |
| Cereb carrier v2, XIAO ESP32-C5 | `cereb-carrier-v2-c5-hwv2` |
| Seeed bus servo board, XIAO ESP32-C3 / C5 (from 0.8.0) | `seeed-bus-servo-xiao-c3-hwv1` / `seeed-bus-servo-xiao-c5-hwv1` |
| Waveshare Bus Servo Driver HAT (A) | `ws-bus-servo-hat-a-hwA` |

- **A Hub on a bare XIAO** (no carrier) takes the carrier image for its chip; the carrier's
  pins go nowhere, and a Hub doesn't use them.
- **A board running another board's image** (for example a bare XIAO C3 Hub still on a v1
  `esp32-c3-xiao` image) refuses these over the air: flash its image over USB once, then update
  over WiFi.
- **The C3 carrier was renamed** from `cereb-carrier-v2` to `cereb-carrier-v2-c3` (2026-11-29).
  A board on 0.7.0 or older refuses the renamed image over the air: flash it over USB once. From
  then on it also accepts `cereb-carrier-v2` images (`board_id_old` in `/api/info`), so it can
  go back to an older release.
- **The carrier v1 prototypes** (`esp32-c3-xiao`, `esp32-c3`) no longer build (removed
  2026-11-29).
- **Partition table:** OTA never changes it. The 4 MB boards (every C3 board and the HAT) use
  `min_spiffs.csv`, with two 1.875 MB app slots. A board last flashed over USB with firmware
  built on Arduino 2.0.17 still has the old table's 1.25 MB slots: flash it over USB once.
  Saved settings survive that (both tables put `nvs` in the same place) unless you erase.

## Updating over WiFi

<img src="../images/dashboard-device.png" width="240" alt="Device tab: This board, Diagnostics, Firmware update">

1. **Get the image:** the release's plain `.bin`, or your own build
   (`tools/pio.sh run -d firmware -e <env>` makes `firmware/.pio/build/<env>/firmware.bin`; envs in
   [getting-started.md](getting-started.md)).
2. **Put the board in Configuration Mode:** in Run Mode, hold BOOT (PAIR on the carriers) for
   3 s ([configuring.md](configuring.md#back-into-configuration-mode)).
3. **Upload:** join its `Cereb-XXXX` WiFi, open http://192.168.4.1, Device tab, **Firmware
   update**, pick the file, **Upload & reboot**. Or from the PC, with the
   [host tools](getting-started.md#install-the-host-tools):

   ```bash
   cereb-ota firmware.bin                                         # PC already on the board's WiFi
   cereb-ota firmware.bin --ssid Cereb-47B0 --wifi-iface wlan1    # Linux: joins it via nmcli
   ```

The upload takes about 10 s, then the board restarts into the new firmware in Run Mode.

- **Board check:** every image carries its firmware version, hardware version, board ID and
  protocol version ([`firmware/include/build_info.h`](../../firmware/include/build_info.h)). An
  image for another board or hardware version is refused, by `cereb-ota` and the dashboard
  before uploading and by the board itself. A protocol change is allowed, with a reminder to
  update every other board.
- **Rollback:** the new firmware runs on trial and is kept once it has run for 15 s
  (`[ota] new image confirmed` on USB serial). If it crashes before that, the board goes back
  to the previous firmware by itself; if it hangs, at the next reset or power cycle. Tested
  with a build made with `PLATFORMIO_BUILD_FLAGS=-DCEREB_OTA_CRASH_TEST=1`, which crashes on
  every boot.
- **Versions:** the dashboard's Device tab ("This board") and `GET /api/info` show firmware
  version and build time, hardware version, board, chip revision, flash size and the running
  slot; USB serial prints the same at boot. The firmware version is
  [`firmware/VERSION`](../../firmware/VERSION). The hardware version comes from the board header
  (`CEREB_HARDWARE_VERSION_DEFAULT`); a new board revision overrides it with
  `-D CEREB_HARDWARE_VERSION=\"v3\"`.

## Making a release

Maintainers: [CONTRIBUTING.md](../../CONTRIBUTING.md#releases). Every version is listed in
[CHANGELOG.md](../../CHANGELOG.md).
