#!/usr/bin/env bash
# PlatformIO for this firmware, e.g.
#   tools/pio.sh run -d firmware -e cereb-carrier-v2-c3 [-t upload --upload-port /dev/ttyACM0]
#
# Every board builds on the community pioarduino platform (Arduino-ESP32 3.3), pinned in
# firmware/platformio.ini. Its installer patches the PlatformIO Core that runs it, and its
# platform is also named "espressif32", so it would evict PlatformIO's own platform from a
# shared home. So it gets its own home, with its own Core in its own venv, created on first
# use; ~/.platformio is never touched.
set -euo pipefail
PIO_HOME_DIR=${CEREB_PIO_HOME:-$HOME/.platformio-pioarduino}
# Stock Core to start from; pioarduino's installer replaces it with its own build (6.2.0.post1)
# on the first run. Mind the platform's "engines" requirement when moving the pin in
# platformio.ini: 55.03.312 asks for Core >=6.2.0, which that build itself fails (a
# pre-release by semver), so it uninstalls itself on the second run; 55.03.311 asks for
# >=6.1.19. If the home ever gets into a bad state, delete $PIO_HOME_DIR and run this again.
CORE_VERSION=6.2.0
PIO="$PIO_HOME_DIR/penv/bin/pio"
if [[ ! -x $PIO ]]; then
  echo "[pio] first run: PlatformIO Core $CORE_VERSION in $PIO_HOME_DIR/penv" >&2
  python3 -m venv "$PIO_HOME_DIR/penv"
  "$PIO_HOME_DIR/penv/bin/python" -m pip install -q "platformio==$CORE_VERSION"
fi
export PLATFORMIO_CORE_DIR=$PIO_HOME_DIR
exec "$PIO" "$@"
