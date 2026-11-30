# Firmware updates over the air, and releases

Once a board runs firmware 0.3.0 or later (flash that once over USB: [getting-started.md](getting-started.md)), later updates can
go over WiFi, Node or Hub alike. Settings are kept.

OTA replaces the app, never the partition table. A 4 MB board last flashed over USB with firmware
built on Arduino 2.0.17 keeps the old table's 1.25 MB app slots, so flash it over USB once to
get the larger ones ([getting-started.md](getting-started.md)).

**Ready-made images** are attached to each GitHub Release (from 0.6.0), per released board;
`SHA256SUMS` lists their checksums:

- `cereb-X.Y.Z-<board>.bin`: the app, for updates over WiFi (this page).
- `cereb-X.Y.Z-<board>-full.bin` (after 0.7.0): bootloader, partition table and app in one file,
  for a new board over USB: `esptool --port PORT write-flash 0x0 <file>`. It also clears the
  board's saved settings; the diagnostics history stays. Tested on C3 and C5 carriers (2026-11-29). `tools/full_image.sh` makes one from your own build.
- `cereb-X.Y.Z-<board>.elf`: decodes a crash dump from a board running that image
  (`cereb-report show`).

| Board | `<board>` |
|---|---|
| Cereb carrier v2, XIAO ESP32-C3 | `cereb-carrier-v2-c3-hwv2` (`cereb-carrier-v2-hwv2` up to 0.7.0) |
| Cereb carrier v2, XIAO ESP32-C5 | `cereb-carrier-v2-c5-hwv2` |
| Seeed bus servo board, XIAO ESP32-C3 / C5 (after 0.7.0) | `seeed-bus-servo-xiao-c3-hwv1` / `seeed-bus-servo-xiao-c5-hwv1` |
| Waveshare Bus Servo Driver HAT (A) | `ws-bus-servo-hat-a-hwA` |

- **A Hub on a bare XIAO module** (no carrier) takes the v2 image for its chip, C3 or C5: the
  carrier's pins go nowhere on a bare module, and a Hub doesn't use them.
- **A board running an image for another board** (for example a bare XIAO C3 Hub still on a
  v1 `esp32-c3-xiao` image) refuses these over the air (board check, below): flash its v2 image
  over USB once ([getting-started.md](getting-started.md)), then update over WiFi.
- **The C3 carrier was renamed** from `cereb-carrier-v2` to `cereb-carrier-v2-c3` (2026-11-29).
  A board running 0.7.0 or older calls itself `cereb-carrier-v2` and refuses the renamed image
  over the air: flash it over USB once. From then on it also accepts `cereb-carrier-v2` images
  (`board_id_old` in `/api/info`), so it can go back to an older release.
- The carrier v1 prototypes (`esp32-c3-xiao`, `esp32-c3`) no longer build (removed 2026-11-29).

To build an image yourself instead:

1. Build (`tools/pio.sh run -d firmware -e <env>`) -- the image is
   `firmware/.pio/build/<env>/firmware.bin`, with the env from the board table in
   [getting-started.md](getting-started.md).
2. Put the board in Configuration AP Mode (hold BOOT 3s; see the next section).
3. Either open its dashboard (`Cereb-XXXX`, http://192.168.4.1), use **Firmware update** and
   pick the file, or from the PC:

```bash
cereb-ota firmware/.pio/build/cereb-carrier-v2-c3/firmware.bin \
    --ssid Cereb-47B0 --wifi-iface wlan1      # joins the SoftAP itself via nmcli
cereb-ota <firmware.bin>                     # if the PC is already on the SoftAP
```

The upload takes ~10s, then the board reboots into the new firmware in Run Mode.

- **Board check:** every image carries its firmware version, hardware version, board model and
  protocol version (`include/build_info.h`). An image for a different board or hardware
  version is refused, by the script and the dashboard before uploading and by the board
  itself. A protocol-version change is allowed, with a reminder to update every other board.
- **Rollback:** the new firmware runs on trial. It is kept once it has run for 15s
  (`[ota] new image confirmed` on USB serial). If it crashes before that, the board goes
  back to the previous firmware by itself; if it hangs, it goes back at the next reset or
  power cycle. Tested by uploading a build made with `PLATFORMIO_BUILD_FLAGS=-DCEREB_OTA_CRASH_TEST=1`,
  which crashes on every boot.
- **Versions:** the dashboard's **Version** box (and `GET /api/info`) shows firmware version
  and build time, hardware version, processor board, chip revision, flash size and the
  firmware slot in use; USB serial prints the same at boot. The firmware version is
  `firmware/VERSION`; a new carrier-board revision sets
  `-D CEREB_HARDWARE_VERSION=\"v2\"` (default `v1`).

## Releases

Every firmware version is listed in [CHANGELOG.md](../../CHANGELOG.md). The version number is kept in
one place, `firmware/VERSION` (`firmware/version.py` passes it to every build as
`CEREB_FIRMWARE_VERSION`). Released versions are tagged `vX.Y.Z` on GitHub.

Day to day, add a line under "Unreleased" in CHANGELOG.md for each change a user would notice.
To make a release:

1. Choose the number: bump the minor version (0.4.0 → 0.5.0) for new features or a protocol
   change, the patch version (0.4.0 → 0.4.1) for fixes only.
2. Write it to `firmware/VERSION`, and rename "Unreleased" in CHANGELOG.md to
   `## X.Y.Z (date, commit)` with the boards and protocol version (a fresh, empty "Unreleased"
   goes above it). Note it plainly if the protocol changed: every board must then be updated.
3. Test on the boards, commit and push.
4. `tools/release.sh` checks the tree is clean, the tag is new and CHANGELOG has the section,
   builds every board's image and checks each one carries the version. It stops there.
   `tools/release.sh --publish` then tags `vX.Y.Z`, pushes the tag and creates a GitHub Release
   with the CHANGELOG section as notes and `cereb-X.Y.Z-<board>-hw<rev>.bin` per released board
   (`ENVS` in the script: the two v2 carriers, the HAT, and the Seeed
   bus servo board with a C3 or C5), the matching `.elf` per board (to
   decode a crash dump with `cereb-report show`), plus `SHA256SUMS` attached. Any board can be updated over the air from those files.
