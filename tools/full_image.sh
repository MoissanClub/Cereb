#!/usr/bin/env bash
# One board's full flash image: bootloader, partition table, boot_app0 and the app, merged into a
# single file to write at offset 0x0 (esptool, or a browser flasher such as ESP Web Tools). For a
# new board, or to start over: it also blanks the settings (NVS sits between the partition table
# and boot_app0, and the merge fills that gap with 0xFF). The filesystem partition, past the app
# slots, is untouched, so the diagnostics history survives. Checked on C3 and C5 carriers, 2026-11-29. Boards already running Cereb update with
# the app image over the air instead (docs/guides/ota-and-releases.md).
#
#   tools/full_image.sh ENV OUT.bin     # after `tools/pio.sh run -d firmware -e ENV`
set -euo pipefail
cd "$(dirname "$0")/.."
env=$1 out=$2
PIO_HOME_DIR=${CEREB_PIO_HOME:-$HOME/.platformio-pioarduino}

# The chip for esptool (PlatformIO's metadata doesn't name it).
case $env in
  cereb-carrier-v2-c3|seeed-bus-servo-xiao-c3) chip=esp32c3 ;;
  cereb-carrier-v2-c5|seeed-bus-servo-xiao-c5) chip=esp32c5 ;;
  ws-bus-servo-hat-a) chip=esp32 ;;
  *) echo "full_image.sh: no chip listed for $env" >&2; exit 1 ;;
esac

# Offsets of the bootloader, partition table and boot_app0 as PlatformIO flashes them; the app
# goes at 0x10000, app0 in both partition tables (min_spiffs.csv, default_8MB.csv).
# A read loop, not mapfile: macOS ships bash 3.2, which has no mapfile.
parts=()
while IFS= read -r line; do parts+=("$line"); done < <(
  tools/pio.sh project metadata -d firmware -e "$env" --json-output 2>/dev/null |
  python3 -c 'import json, sys
m = next(iter(json.load(sys.stdin).values()))
for f in m["extra"]["flash_images"]: print(f["offset"]); print(f["path"])')
(( ${#parts[@]} == 6 )) || { echo "full_image.sh: unexpected flash layout for $env: ${parts[*]-}" >&2; exit 1; }

"$PIO_HOME_DIR/penv/bin/python" "$PIO_HOME_DIR/packages/tool-esptoolpy/esptool.py" --chip "$chip" \
  merge-bin -o "$out" "${parts[@]}" 0x10000 "firmware/.pio/build/$env/firmware.bin" >/dev/null
echo "$out: $chip, ${parts[0]} ${parts[2]} ${parts[4]} + app at 0x10000"
