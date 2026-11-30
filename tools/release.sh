#!/usr/bin/env bash
# Publish a Cereb firmware release: tag vX.Y.Z and create a GitHub Release with the CHANGELOG
# section as notes and, per board, the app image (OTA), the full image (a new board over USB,
# tools/full_image.sh) and the ELF (crash dumps). Only run when a release is wanted.
#
#   tools/release.sh            # checks and builds, prints what it would publish
#   tools/release.sh --publish  # also tags, pushes the tag and creates the GitHub Release
set -euo pipefail
cd "$(dirname "$0")/.."

# Released boards (2026-11-29): the v2 carrier with a XIAO ESP32-C3 or C5, the Waveshare HAT, and
# Seeed's bus servo board for XIAO with a C3 or C5 (the C5 image not yet run on hardware).
# A Hub on a bare XIAO module runs the v2 image for its chip. The C3 carrier's image was
# cereb-carrier-v2 up to 0.7.0.
ENVS=(cereb-carrier-v2-c3 cereb-carrier-v2-c5 ws-bus-servo-hat-a
      seeed-bus-servo-xiao-c3 seeed-bus-servo-xiao-c5)
PIO=${PIO:-tools/pio.sh}  # every board on pioarduino, in its own PlatformIO home
VERSION=$(tr -d '[:space:]' < firmware/VERSION)
TAG=v$VERSION

[[ -z $(git status --porcelain) ]] || { echo "working tree not clean"; exit 1; }
git rev-parse -q --verify "refs/tags/$TAG" >/dev/null && { echo "$TAG already exists -- bump firmware/VERSION"; exit 1; }
NOTES=$(awk -v v="$VERSION" '$0 ~ "^## "v" " {on=1; next} /^## / {on=0} on' CHANGELOG.md)
[[ -n $NOTES ]] || { echo "CHANGELOG.md has no '## $VERSION (...)' section"; exit 1; }

OUT=firmware/.pio/release/$TAG
rm -rf "$OUT"; mkdir -p "$OUT"
for env in "${ENVS[@]}"; do
  "$PIO" run -d firmware -e "$env"
  bin=firmware/.pio/build/$env/firmware.bin
  marker=$(grep -ao 'CEREB-IMAGE;[^ ]*proto=[0-9]*;' "$bin")
  [[ $marker == *";fw=$VERSION;"* ]] || { echo "$env image says $marker, not $VERSION"; exit 1; }
  board=$(sed 's/.*board=\([^;]*\);hw=\([^;]*\);.*/\1-hw\2/' <<<"$marker")
  cp "$bin" "$OUT/cereb-$VERSION-$board.bin"
  tools/full_image.sh "$env" "$OUT/cereb-$VERSION-$board-full.bin"
  # The matching ELF decodes a crash dump from a board running this image (cereb-report show).
  cp "firmware/.pio/build/$env/firmware.elf" "$OUT/cereb-$VERSION-$board.elf"
done
(cd "$OUT" && sha256sum *.bin *.elf > SHA256SUMS)

echo "== $TAG on $(git rev-parse --short HEAD)"; echo "$NOTES"; ls -l "$OUT"
[[ ${1:-} == --publish ]] || { echo "dry run; add --publish to tag and release"; exit 0; }
git tag -a "$TAG" -m "Cereb firmware $VERSION"
git push origin "$TAG"
gh release create "$TAG" --title "Cereb firmware $VERSION" --notes "$NOTES" "$OUT"/*
