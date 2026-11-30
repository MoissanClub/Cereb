#!/bin/sh
# Full routing flow on the placed board. Usage: tools/run_route.sh
# Env: FREEROUTING=<freerouting.jar> (required), KICAD_PY=<KiCad's bundled python3> (default: the
# macOS KiCad app's), WORK=<scratch dir for the DSN/SES files and logs> (default: /tmp/cereb-carrier).
set -e
cd "$(dirname "$0")/.."
PY=${KICAD_PY:-/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/3.9/bin/python3}
export WORK=${WORK:-/tmp/cereb-carrier}
mkdir -p "$WORK"
export FREEROUTING=${FREEROUTING:?set FREEROUTING=/path/to/freerouting.jar} NOCOST=1
PASSES=200 $PY tools/route.py > "$WORK/route1.log" 2>&1
KEEP=1 PASSES=300 $PY tools/route.py > "$WORK/route2.log" 2>&1
$PY tools/fixups.py
$PY tools/in2_to_bottom.py
$PY tools/stitch.py
echo done
