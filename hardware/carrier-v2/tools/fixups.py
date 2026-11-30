"""Post-route fix-ups: hand-added tracks the autorouter missed, zone island/thermal settings."""
import os

import pcbnew

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PCB = os.path.join(ROOT, "Cereb_v2_Carrier", "Cereb_v2_Carrier.kicad_pcb")
OX, OY = 100.0, 100.0

# (net, layer, [(x, y) board-local mm ...], width mm)
MANUAL = []   # filled in per routing run if the autorouter leaves gaps
# (net, x, y) vias
VIAS = []


def mm(v):
    return pcbnew.FromMM(v)


def V(x, y):
    return pcbnew.VECTOR2I(mm(OX + x), mm(OY + y))


def main():
    b = pcbnew.LoadBoard(PCB)
    for net, layer, pts, w in MANUAL:
        for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
            t = pcbnew.PCB_TRACK(b); t.SetLayer(layer); t.SetNet(b.FindNet(net)); t.SetWidth(mm(w))
            t.SetStart(V(x1, y1)); t.SetEnd(V(x2, y2)); b.Add(t)
    for net, x, y in VIAS:
        v = pcbnew.PCB_VIA(b); v.SetPosition(V(x, y)); v.SetWidth(mm(0.6)); v.SetDrill(mm(0.3))
        v.SetNet(b.FindNet(net)); b.Add(v)
    for z in [b.GetArea(i) for i in range(b.GetAreaCount())]:
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        if z.GetNetname() == "/GND" and z.GetLayer() in (pcbnew.F_Cu, pcbnew.B_Cu):
            z.SetThermalReliefGap(mm(0.25)); z.SetThermalReliefSpokeWidth(mm(0.4))
    b.Save(PCB)
    print("manual tracks:", sum(len(p) - 1 for _, _, p, _ in MANUAL))


if __name__ == "__main__":
    main()
