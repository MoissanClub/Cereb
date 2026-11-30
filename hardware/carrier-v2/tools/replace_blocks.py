"""Re-place selected blocks on an existing (hand-edited) board, keeping every other footprint locked.

Usage (KiCad python): replace_blocks.py <in.kicad_pcb> <out.kicad_pcb>
Uses the same net-aware scoring as gen_pcb.py (pad-on-same-net pull to a target pin, 4 rotations,
search windows growing around the target, courtyard+pad keep-outs, XIAO and corner-hole keep-outs).
"""
import math
import os
import sys

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
import gen_pcb as g  # noqa: E402

# (ref, block, hug target) -- ICs first, then decaps, then series/power parts, then the rest
ORDER = [
    # CAN: between the XT30 (J6) and the XIAO's left pins
    ("U3", "can", ("J6", "3")), ("C14", "can", ("U3", "3")), ("F4", "can", ("J6", "1")),
    ("JP6", "can", ("J6", "3")), ("JP7", "can", ("J6", "4")), ("D6", "can", ("U3", "7")),
    ("R20", "can", ("U3", "7")), ("JP5", "can", ("U3", "6")), ("R10", "mcu", ("U3", "1")),
    # RS-485: by J5
    ("U2", "rs485", ("J5", "3")), ("C13", "rs485", ("U2", "8")), ("JP2", "rs485", ("J5", "2")),
    ("F3", "rs485", ("JP2", "1")), ("D5", "rs485", ("J5", "3")), ("R19", "rs485", ("U2", "6")),
    ("JP4", "rs485", ("U2", "7")), ("R21", "rs485", ("U2", "6")), ("R22", "rs485", ("U2", "7")),
    ("R11", "mcu", ("U2", "2")), ("R12", "mcu", ("U2", "3")), ("R14", "mcu", ("U1", "6")),
    # TTL: above J3/J4
    ("U1", "ttl", ("J4", "3")), ("C12", "ttl", ("U1", "14")), ("R18", "ttl", ("U1", "3")),
    ("R17", "ttl", ("U1", "3")), ("D4", "ttl", ("J4", "3")), ("JP1", "ttl", ("J3", "2")),
    ("F2", "ttl", ("JP1", "1")), ("R13", "mcu", ("U1", "1")), ("R15", "mcu", ("U1", "4")),
]
REGION = {
    "can": (8.0, 0.5, 22.0, 27.0),
    "rs485": (4.0, 23.0, 26.0, 50.0),
    "ttl": (18.0, 26.0, 48.0, 50.0),
    "mcu": (4.0, 0.0, 50.0, 46.0),
}


def mm_xy(p):
    return pcbnew.ToMM(p.x) - g.OX, pcbnew.ToMM(p.y) - g.OY


def main(src, dst):
    only = os.environ.get("MOVE")       # optional comma list of refs to re-place (others stay locked)
    global ORDER
    if only:
        keep = set(only.split(","))
        ORDER = [o for o in ORDER if o[0] in keep]
    b = pcbnew.LoadBoard(src)
    fps = {f.GetReference(): f for f in b.GetFootprints()}
    moving = [r for r, _, _ in ORDER]
    placed = [g.rect(f, g.CLEAR / 2) for r, f in fps.items() if r not in moving]
    reg = {}
    for r, f in fps.items():
        if r not in moving:
            for p in f.Pads():
                if p.GetNetname():
                    reg.setdefault(p.GetNetname(), []).append(mm_xy(p.GetPosition()))

    def pad_xy(ref, num):
        return mm_xy(next(p for p in fps[ref].Pads() if p.GetNumber() == num).GetPosition())

    for ref, blk, hugref in ORDER:
        fp = fps[ref]
        rx0, ry0, rx1, ry1 = REGION[blk]
        shapes = {rot: g._shape(fp, rot) for rot in (0, 90, 180, 270)}
        hug = pad_xy(*hugref)
        hug_net = next(p.GetNetname() for p in fps[hugref[0]].Pads() if p.GetNumber() == hugref[1])
        if hug_net in g.PLANE_NETS or not any(pd[2] == hug_net for pd in shapes[0][1]):
            hug_net = None
        windows = [(hug[0] - R, hug[1] - R, hug[0] + R, hug[1] + R) for R in (4.0, 8.0, 14.0)]
        windows += [(rx0, ry0, rx1, ry1), (-5, -5, g.W + 5, g.H + 5)]
        best = None
        for x0, y0, x1, y1 in windows:
            x = x0
            while x <= x1:
                y = y0
                while y <= y1:
                    for rot, (box, pads) in shapes.items():
                        r = (x + box[0] - g.CLEAR / 2, y + box[1] - g.CLEAR / 2,
                             x + box[2] + g.CLEAR / 2, y + box[3] + g.CLEAR / 2)
                        if not g.legal(r, placed):
                            continue
                        cost = 0.0
                        for dx, dy, net, num in pads:
                            if net and net in reg:
                                d = min(math.hypot(x + dx - qx, y + dy - qy) for qx, qy in reg[net])
                                cost += g.PLANE_NETS.get(net, 1.0) * d
                        if hug_net:
                            cost += g.HUG_W * min(math.hypot(x + dx - hug[0], y + dy - hug[1])
                                                  for dx, dy, net, num in pads if net == hug_net)
                        else:
                            cost += g.HUG_W * math.hypot(x - hug[0], y - hug[1])
                        if best is None or cost < best[0]:
                            best = (cost, x, y, rot, r)
                    y += g.STEP
                x += g.STEP
            if best:
                break
        if best is None:
            print("NO ROOM:", ref)
            continue
        _, x, y, rot, r = best
        g.place_center(fp, x, y, rot)
        placed.append(r)
        for p in fp.Pads():
            if p.GetNetname():
                reg.setdefault(p.GetNetname(), []).append(mm_xy(p.GetPosition()))
    b.Save(dst)
    print("saved", dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
