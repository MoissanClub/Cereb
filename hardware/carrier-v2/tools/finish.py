"""Post-route: high-current pours (F.Cu+B.Cu) with via stitching near SMD power pads; silkscreen tidy."""
import os

import pcbnew

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PCB = os.path.join(ROOT, "Cereb_v2_Carrier", "Cereb_v2_Carrier.kicad_pcb")
HI = ["/VIN_CONN", "/VIN_F", "/V_CAN"]
# (ref, pad) of SMD power pads that need vias to the other layers / In2 V_RAW plane
STITCH = [("F1", "1"), ("F1", "2"), ("Q1", "2"), ("Q1", "3"), ("F4", "1"), ("F4", "2"),
          ("F2", "1"), ("F3", "1")]
# refs that keep their reference designator on silkscreen (connectors, jumpers, user-facing parts)
KEEP_SILK = ("J", "JP", "SW", "D2", "F", "MOD", "TVS")


def mm(v):
    return pcbnew.FromMM(v)


def main():
    b = pcbnew.LoadBoard(PCB)
    zones = [b.GetArea(i) for i in range(b.GetAreaCount())]
    for z in zones:  # idempotent: drop previous high-current pours
        if z.GetNetname() in HI and z.GetLayer() in (pcbnew.F_Cu, pcbnew.B_Cu):
            b.Remove(z)
    for t in list(b.GetTracks()):
        if t.GetClass() == "PCB_VIA" and t.GetNetname() and getattr(t, "IsLocked", lambda: False)() and False:
            pass

    pads_by_net = {}
    for fp in b.GetFootprints():
        for p in fp.Pads():
            pads_by_net.setdefault(p.GetNetname(), []).append(p)

    # one pour per high-current net: rectangle hugging its pads (+1.2 mm), both outer layers, priority above GND
    for net in HI:
        bb = None
        for p in pads_by_net[net]:
            pb = p.GetBoundingBox()
            bb = pcbnew.BOX2I(pb.GetPosition(), pb.GetSize()) if bb is None else bb
            bb.Merge(pb)
        bb.Inflate(mm(1.2))
        for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
            z = pcbnew.ZONE(b); z.SetLayer(layer); z.SetNet(b.FindNet(net)); z.SetAssignedPriority(2)
            z.SetMinThickness(mm(0.25)); z.SetLocalClearance(mm(0.3))
            z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
            o = z.Outline(); o.NewOutline()
            for x, y in [(bb.GetLeft(), bb.GetTop()), (bb.GetRight(), bb.GetTop()),
                         (bb.GetRight(), bb.GetBottom()), (bb.GetLeft(), bb.GetBottom())]:
                o.Append(x, y)
            b.Add(z)

    # via arrays beside SMD power pads (3 vias each, on the pad's long axis outside edge)
    fps = {fp.GetReference(): fp for fp in b.GetFootprints()}
    n_vias = 0
    for ref, num in STITCH:
        pad = next(p for p in fps[ref].Pads() if p.GetNumber() == num)
        c = pad.GetPosition(); s = pad.GetBoundingBox()
        horiz = s.GetWidth() >= s.GetHeight()
        for k in (-1, 0, 1):
            off = k * mm(1.1)
            pos = pcbnew.VECTOR2I(c.x + (0 if horiz else off), c.y + (off if horiz else 0))
            v = pcbnew.PCB_VIA(b); v.SetPosition(pos); v.SetWidth(mm(0.8)); v.SetDrill(mm(0.4))
            v.SetNet(pad.GetNet()); b.Add(v); n_vias += 1

    # silkscreen: keep refdes only for user-facing parts, move the rest to F.Fab; smaller text
    for fp in b.GetFootprints():
        r = fp.Reference()
        ref = fp.GetReference()
        if ref.startswith("H"):
            r.SetVisible(False)
        elif not ref.startswith(KEEP_SILK) or ref.startswith(("F2", "F3")) and False:
            r.SetLayer(pcbnew.F_Fab)
        r.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8))); r.SetTextThickness(mm(0.12))
    b.Save(PCB)
    print("pours", len(HI) * 2, "stitch vias", n_vias)


if __name__ == "__main__":
    main()
