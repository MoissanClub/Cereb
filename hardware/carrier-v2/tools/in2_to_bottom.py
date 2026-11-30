"""Move In2 signal tracks to B.Cu where they don't collide, so In2 stays a near-solid V_RAW plane."""
import math
import os

import pcbnew

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PCB = os.path.join(ROOT, "Cereb_v2_Carrier", "Cereb_v2_Carrier.kicad_pcb")
CLR = 0.2


def seg_dist(a, b):
    """min distance between segments a=(x1,y1,x2,y2), b=(...) in nm."""
    def pt_seg(px, py, x1, y1, x2, y2):
        L2 = (x2 - x1) ** 2 + (y2 - y1) ** 2
        u = 0 if L2 == 0 else max(0, min(1, ((px - x1) * (x2 - x1) + (py - y1) * (y2 - y1)) / L2))
        return math.hypot(px - (x1 + u * (x2 - x1)), py - (y1 + u * (y2 - y1)))

    def cross(p, q, r):
        return (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
    p1, p2, p3, p4 = (a[0], a[1]), (a[2], a[3]), (b[0], b[1]), (b[2], b[3])
    d1, d2, d3, d4 = cross(p3, p4, p1), cross(p3, p4, p2), cross(p1, p2, p3), cross(p1, p2, p4)
    if ((d1 > 0) != (d2 > 0)) and ((d3 > 0) != (d4 > 0)):
        return 0.0
    return min(pt_seg(*p1, *b), pt_seg(*p2, *b), pt_seg(*p3, *a), pt_seg(*p4, *a))


def main():
    b = pcbnew.LoadBoard(PCB)
    tracks = [t for t in b.GetTracks() if t.GetClass() == "PCB_TRACK"]
    seg = lambda t: (t.GetStart().x, t.GetStart().y, t.GetEnd().x, t.GetEnd().y)
    bottom = [t for t in tracks if t.GetLayer() == pcbnew.B_Cu]
    # bottom-side copper obstacles: THT pads + SMD pads on B.Cu (none) are on all layers -> check THT pads
    tht = []
    for fp in b.GetFootprints():
        for p in fp.Pads():
            if p.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH):
                bb = p.GetBoundingBox(); tht.append((bb, p.GetNetname()))
    vias = [v for v in b.GetTracks() if v.GetClass() == "PCB_VIA"]
    def ok_on_bottom(t):
        sg = seg(t); hw = t.GetWidth() / 2; c0 = pcbnew.FromMM(CLR)
        if any(o.GetNetname() != t.GetNetname() and seg_dist(sg, seg(o)) < hw + o.GetWidth() / 2 + c0 for o in bottom):
            return False
        for v in vias:
            c = v.GetPosition()
            if v.GetNetname() != t.GetNetname() and seg_dist(sg, (c.x, c.y, c.x, c.y)) < hw + v.GetWidth(pcbnew.F_Cu) / 2 + c0:
                return False
        for bb, net in tht:
            c = bb.GetCenter()
            if net != t.GetNetname() and seg_dist(sg, (c.x, c.y, c.x, c.y)) < hw + max(bb.GetWidth(), bb.GetHeight()) / 2 + c0:
                return False
        return True

    # group In2 segments into chains connected end-to-end (same net)
    inner = [t for t in tracks if t.GetLayer() == pcbnew.In2_Cu]
    parent = list(range(len(inner)))
    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]; i = parent[i]
        return i
    ends = {}
    for i, t in enumerate(inner):
        for pnt in (t.GetStart(), t.GetEnd()):
            key = (t.GetNetname(), pnt.x // 1000, pnt.y // 1000)  # 1 um buckets
            if key in ends:
                parent[find(i)] = find(ends[key])
            else:
                ends[key] = i
    chains = {}
    for i, t in enumerate(inner):
        chains.setdefault(find(i), []).append(t)
    moved = kept = 0
    for chain in chains.values():
        if all(ok_on_bottom(t) for t in chain):
            for t in chain:
                t.SetLayer(pcbnew.B_Cu); bottom.append(t)
            moved += len(chain)
        else:
            kept += len(chain)
    b.Save(PCB)
    print("moved to B.Cu:", moved, "kept on In2:", kept)


if __name__ == "__main__":
    main()
