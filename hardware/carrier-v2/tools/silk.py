"""Re-place silkscreen (refdes + voltage labels) on an existing board without moving any footprint."""
import os
import sys

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
import gen_pcb as g  # noqa: E402

PCB = sys.argv[1] if len(sys.argv) > 1 else os.path.join(g.PRJ, "Cereb_v2_Carrier.kicad_pcb")
b = pcbnew.LoadBoard(PCB)
g.VLABELS.clear()
for d in b.GetDrawings():
    if isinstance(d, pcbnew.PCB_TEXT) and d.GetText() in ("6-48V", "<=24V"):
        g.VLABELS.append((d, "J2" if d.GetText() == "6-48V" else "J1"))
g.place_silk(b)
b.Save(PCB)
print("silk placed; voltage labels:", len(g.VLABELS))
