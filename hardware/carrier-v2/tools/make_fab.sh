#!/bin/sh
# Generate JLCPCB fabrication + assembly files from the current board.
#   1. refuse to run while KiCad has the board open
#   2. refill copper zones (Gerbers need filled pours)
#   3. DRC with schematic parity -- abort on any error-level violation or unconnected item
#   4. Gerbers + Excellon drill (PTH/NPTH separate) -> fab/gerber/, zipped -> fab/*_gerbers_JLC.zip
#   5. JLC BOM + CPL (SMT parts only; through-hole parts are hand-soldered) -> fab/
#
# Usage: tools/make_fab.sh            (from anywhere)
# Env:   KICAD_APP  path to KiCad.app (default /Applications/KiCad/KiCad.app)
set -e
cd "$(dirname "$0")/.."

KICAD_APP=${KICAD_APP:-/Applications/KiCad/KiCad.app}
CLI="$KICAD_APP/Contents/MacOS/kicad-cli"
PY="$KICAD_APP/Contents/Frameworks/Python.framework/Versions/Current/bin/python3"
PRJ=Cereb_v2_Carrier
PCB=$PRJ/Cereb_v2_Carrier.kicad_pcb
FAB=$PRJ/fab
LAYERS="F.Cu,In1.Cu,In2.Cu,B.Cu,F.Mask,B.Mask,F.Silkscreen,B.Silkscreen,F.Paste,Edge.Cuts"

if ls "$PRJ"/~Cereb_v2_Carrier.kicad_pcb.lck >/dev/null 2>&1; then
    echo "KiCad has the board open (lock file present). Save and close it first." >&2
    exit 1
fi

echo "== filling zones"
"$PY" tools/fill_zones.py "$PCB" "$PCB" 2>/dev/null | grep -E "^fill|^saved"

echo "== DRC (+ schematic parity)"
"$CLI" pcb drc --schematic-parity --severity-error --exit-code-violations -o "$FAB.drc.rpt" "$PCB" \
    || { echo "DRC failed -- see $FAB.drc.rpt" >&2; exit 1; }
rm -f "$FAB.drc.rpt"

echo "== Gerbers + drill"
mkdir -p "$FAB/gerber"
rm -f "$FAB"/gerber/*
"$CLI" pcb export gerbers --layers "$LAYERS" --subtract-soldermask -o "$FAB/gerber/" "$PCB" >/dev/null
"$CLI" pcb export drill --format excellon --excellon-separate-th --excellon-units mm \
    --generate-map --map-format gerberx2 -o "$FAB/gerber/" "$PCB" >/dev/null
rm -f "$FAB/Cereb_v2_Carrier_gerbers_JLC.zip"
(cd "$FAB/gerber" && zip -q ../Cereb_v2_Carrier_gerbers_JLC.zip \
    *.gtl *.g1 *.g2 *.gbl *.gts *.gbs *.gto *.gbo *.gtp *.gm1 *.drl)
echo "   min plated hole: $(grep -h '^T[0-9]*C' "$FAB"/gerber/*-PTH.drl | sed 's/.*C//' | sort -n | head -1) mm"

echo "== JLC BOM + CPL"
"$PY" tools/jlc_assembly.py 2>/dev/null | grep -E "SMT parts"

echo "== done: $FAB/"
ls -1 "$FAB" | sed 's/^/   /'
