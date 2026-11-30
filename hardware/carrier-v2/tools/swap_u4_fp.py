"""Swap U4 to the HSOP-8 footprint without built-in 0.2 mm thermal vias; add 0.3/0.6 mm GND vias in the exposed pad."""
import os
import sys

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
from fpsizes import load  # noqa: E402

PCB = sys.argv[1]
NEW = "Package_SO:HSOP-8-1EP_3.9x4.9mm_P1.27mm_EP2.41x3.1mm"
b = pcbnew.LoadBoard(PCB)
old = next(f for f in b.GetFootprints() if f.GetReference() == "U4")
pos, rot, layer = old.GetPosition(), old.GetOrientationDegrees(), old.GetLayer()
nets = {p.GetNumber(): p.GetNet() for p in old.Pads()}
fields = {k: old.GetFieldText(k) for k in ("LCSC", "MPN", "Datasheet")}
ref_pos, ref_layer, ref_vis = old.Reference().GetPosition(), old.Reference().GetLayer(), old.Reference().IsVisible()
ref_angle = old.Reference().GetTextAngleDegrees()
path, sheetname, sheetfile = old.GetPath(), old.GetSheetname(), old.GetSheetfile()
value = old.GetValue()

new = load(NEW)
new.SetFPIDAsString(NEW); new.SetReference("U4"); new.SetValue(value)
new.SetPath(path); new.SetSheetname(sheetname); new.SetSheetfile(sheetfile)
for k, v in fields.items():
    new.SetField(k, v); new.GetField(k).SetVisible(False)
new.Value().SetVisible(False)
new.SetOrientationDegrees(rot); new.SetPosition(pos)
for p in new.Pads():
    if p.GetNumber() in nets:
        p.SetNet(nets[p.GetNumber()])
    if p.GetNumber() in ("1", "9"):
        p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
new.Reference().SetLayer(ref_layer); new.Reference().SetVisible(ref_vis)
new.Reference().SetPosition(ref_pos); new.Reference().SetTextAngleDegrees(ref_angle)
gnd = nets["9"]
b.Remove(old)
b.Add(new)
# 3 x 2 grid of 0.3/0.6 mm vias, 1.2 mm pitch, centred on the exposed pad (EP 3.1 x 2.41 mm after rotation)
cx, cy = pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y)
long_x = abs(rot % 180 - 90) < 1          # rot 90/270: EP long axis along x
n = 0
for i in (-1.2, 0.0, 1.2):
    for j in (-0.6, 0.6):
        dx, dy = (i, j) if long_x else (j, i)
        v = pcbnew.PCB_VIA(b); v.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(cx + dx), pcbnew.FromMM(cy + dy)))
        v.SetWidth(pcbnew.FromMM(0.6)); v.SetDrill(pcbnew.FromMM(0.3)); v.SetNet(gnd); b.Add(v); n += 1
b.Save(PCB)
print("U4 ->", NEW, "| EP vias added:", n)
