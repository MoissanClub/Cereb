"""Clearance-checked via placement helpers + GND stitching grid + high-current pours."""
import math
import os

import pcbnew

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PCB = os.path.join(ROOT, "Cereb_v2_Carrier", "Cereb_v2_Carrier.kicad_pcb")
OX, OY = 100.0, 100.0
CLR = 0.2          # copper clearance used for new vias (mm)
VIA_D, VIA_DR = 0.6, 0.3
HI = ["/VIN_CONN", "/VIN_F", "/V_CAN"]
VRAW_PADS = [("Q1", "3"), ("F2", "1"), ("F3", "1"), ("F4", "1")]   # SMD pads that take V_RAW from the In2 plane


def mm(v):
    return pcbnew.FromMM(v)


def to_mm(v):
    return pcbnew.ToMM(v)


class Obstacles:
    """Copper obstacles as (kind, geometry, net) in mm, all layers merged (vias are through-hole)."""

    def __init__(self, board):
        self.items = []
        for fp in board.GetFootprints():
            for p in fp.Pads():
                bb = p.GetBoundingBox()
                self.items.append(("box", (to_mm(bb.GetLeft()), to_mm(bb.GetTop()), to_mm(bb.GetRight()),
                                           to_mm(bb.GetBottom())), p.GetNetname()))
            if fp.GetReference().startswith("H"):   # mounting holes: keep 1 mm extra
                c = fp.GetPosition()
                self.items.append(("circle", (to_mm(c.x), to_mm(c.y), 3.2 + 1.0), ""))
        for t in board.GetTracks():
            if t.GetClass() == "PCB_VIA":
                c = t.GetPosition()
                self.items.append(("circle", (to_mm(c.x), to_mm(c.y), to_mm(t.GetWidth(pcbnew.F_Cu)) / 2), t.GetNetname()))
            else:
                s, e = t.GetStart(), t.GetEnd()
                self.items.append(("seg", (to_mm(s.x), to_mm(s.y), to_mm(e.x), to_mm(e.y), to_mm(t.GetWidth()) / 2),
                                   t.GetNetname()))

    def free(self, x, y, r, net):
        for kind, g, n in self.items:
            gap = (0.0 if n == net and kind != "circle" else CLR) + r
            if kind == "box":
                dx = max(g[0] - x, 0, x - g[2]); dy = max(g[1] - y, 0, y - g[3])
                if math.hypot(dx, dy) < gap:
                    return False
            elif kind == "circle":
                if math.hypot(x - g[0], y - g[1]) < g[2] + (CLR if n != net else 0.3) + r:
                    return False
            else:
                x1, y1, x2, y2, hw = g
                L2 = (x2 - x1) ** 2 + (y2 - y1) ** 2
                u = 0 if L2 == 0 else max(0, min(1, ((x - x1) * (x2 - x1) + (y - y1) * (y2 - y1)) / L2))
                if math.hypot(x - (x1 + u * (x2 - x1)), y - (y1 + u * (y2 - y1))) < hw + gap:
                    return False
        return True

    def add(self, x, y, r, net):
        self.items.append(("circle", (x, y, r), net))


def add_via(board, obs, x, y, net):
    if not obs.free(x, y, VIA_D / 2, net):
        return False
    v = pcbnew.PCB_VIA(board); v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    v.SetWidth(mm(VIA_D)); v.SetDrill(mm(VIA_DR)); v.SetNet(board.FindNet(net)); board.Add(v)
    obs.add(x, y, VIA_D / 2, net)
    return True


def main():
    b = pcbnew.LoadBoard(PCB)
    W = to_mm(b.GetBoardEdgesBoundingBox().GetWidth()); H = to_mm(b.GetBoardEdgesBoundingBox().GetHeight())
    fps = {fp.GetReference(): fp for fp in b.GetFootprints()}

    # buck IC ground + thermal pad: solid zone connection
    for p in fps["U4"].Pads():
        if p.GetNetname() == "/GND":
            p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)

    # high-current pours on F.Cu + B.Cu hugging each net's pads
    for z in [b.GetArea(i) for i in range(b.GetAreaCount())]:
        if z.GetNetname() in HI:
            b.Remove(z)
    for net in HI:
        pads = [p for fp in b.GetFootprints() for p in fp.Pads() if p.GetNetname() == net]
        l = min(to_mm(p.GetBoundingBox().GetLeft()) for p in pads) - 1.0
        t = min(to_mm(p.GetBoundingBox().GetTop()) for p in pads) - 1.0
        r = max(to_mm(p.GetBoundingBox().GetRight()) for p in pads) + 1.0
        bt = max(to_mm(p.GetBoundingBox().GetBottom()) for p in pads) + 1.0
        for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
            z = pcbnew.ZONE(b); z.SetLayer(layer); z.SetNet(b.FindNet(net)); z.SetAssignedPriority(2)
            z.SetMinThickness(mm(0.25)); z.SetLocalClearance(mm(0.3)); z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
            z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
            o = z.Outline(); o.NewOutline()
            for x, y in [(l, t), (r, t), (r, bt), (l, bt)]:
                o.Append(mm(x), mm(y))
            b.Add(z)

    obs = Obstacles(b)
    # via arrays next to SMD high-current pads (join F.Cu/B.Cu pours, and V_RAW pads to the In2 plane)
    n_pwr = 0
    for ref, num in [("F1", "1"), ("F1", "2"), ("Q1", "2"), ("Q1", "3"), ("F4", "1"), ("F4", "2"),
                     ("F2", "1"), ("F3", "1")]:
        pad = next(p for p in fps[ref].Pads() if p.GetNumber() == num)
        bb = pad.GetBoundingBox()
        cx, cy = to_mm(bb.GetCenter().x), to_mm(bb.GetCenter().y)
        hw, hh = to_mm(bb.GetWidth()) / 2, to_mm(bb.GetHeight()) / 2
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                for k in (1.0, 1.6):
                    x, y = cx + dx * (hw + 0.6 * k), cy + dy * (hh + 0.6 * k)
                    if add_via(b, obs, x, y, pad.GetNetname()):
                        n_pwr += 1
                        break
    # GND stitching grid (ties F.Cu/B.Cu GND pours to the In1 plane)
    n_gnd = 0
    x0, y0 = OX + 1.5, OY + 1.5
    step = 3.0
    for i in range(int((W - 3) / step) + 1):
        for j in range(int((H - 3) / step) + 1):
            if add_via(b, obs, x0 + i * step, y0 + j * step, "/GND"):
                n_gnd += 1
    # local V_RAW pours on F.Cu around SMD V_RAW pads, so their via arrays actually join pad <-> In2 plane
    for ref, num in VRAW_PADS:
        pad = next(p for p in fps[ref].Pads() if p.GetNumber() == num)
        bb = pad.GetBoundingBox()
        l, t = to_mm(bb.GetLeft()) - 2.2, to_mm(bb.GetTop()) - 2.2
        r, bt = to_mm(bb.GetRight()) + 2.2, to_mm(bb.GetBottom()) + 2.2
        z = pcbnew.ZONE(b); z.SetLayer(pcbnew.F_Cu); z.SetNet(b.FindNet("/V_RAW")); z.SetAssignedPriority(3)
        z.SetMinThickness(mm(0.25)); z.SetLocalClearance(mm(0.3)); z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        o = z.Outline(); o.NewOutline()
        for x, y in [(l, t), (r, t), (r, bt), (l, bt)]:
            o.Append(mm(x), mm(y))
        b.Add(z)
    b.Save(PCB)
    print("power vias", n_pwr, "gnd stitch vias", n_gnd, "V_RAW pad pours", len(VRAW_PADS))


if __name__ == "__main__":
    main()
