"""Generate Cereb_v2_Carrier.kicad_pcb: outline, 4-layer stackup, rules, placement, nets, zones.
Run with KiCad's bundled python:  .../Python.framework/Versions/3.9/bin/python3 tools/gen_pcb.py
"""
import math
import os
import subprocess
import tempfile
import uuid
import sys

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
import design  # noqa: E402
from fpsizes import load  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PRJ = os.path.join(ROOT, "Cereb_v2_Carrier")
SCH = os.path.join(PRJ, "Cereb_v2_Carrier.kicad_sch")
OUT = os.path.join(PRJ, "Cereb_v2_Carrier.kicad_pcb")
CLI = "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"

W, H = 66.0, 50.0
RX = 4.0                   # extra room for the motor-connector side (logical right = physical left)
OX, OY = 100.0, 100.0      # board origin on the sheet
CLEAR = 0.5                # courtyard-to-courtyard spacing for the legalizer
EDGE = 0.5                 # keep courtyards this far from the board edge


def mm(v):
    return pcbnew.FromMM(v)


def V(x, y):
    return pcbnew.VECTOR2I(mm(OX + x), mm(OY + y))


# ---------------------------------------------------------------- placement plan
# Written in a "logical" frame (power entry on the left, motor connectors on the right), then mirrored so the
# XIAO's bus pins (D0-D6, left side with USB up) face the transceivers/motor connectors on the left edge.
FIXED = {
    "J2": (5.75, 19.3, 270),   # screw terminal, wire entry at the (mirrored) edge
    "J1": (7.35, 31.8, 270),   # barrel jack
    "MOD1": (36.0, 11.1, 90),  # XIAO, USB-C to the top edge
    "J6": (57.45, 17.5, 90),   # XT30(2+2)
    "J5": (59.45, 32.5, 90),   # JST-EH 4 (RS-485)
    "J4": (37.0, 46.6, 0),     # JST-EH 3 (TTL), bottom edge ...
    "J3": (25.5, 47.3, 90),    # ... with the 2.54 TTL header beside it, pins parallel
}
TARGET = {
    # ICs first so they get first pick
    "U4": (33.0, 27.0, 0), "L1": (40.5, 27.0, 0),
    "U3": (51.0, 15.0, 90), "U2": (50.0, 31.5, 90), "U1": (36.5, 40.0, 0),
    # power entry
    "F1": (16.0, 6.0, 0), "DZ1": (16.5, 19.0, 90), "R3": (19.5, 19.0, 90), "TVS1": (5.5, 37.2, 0),
    "SW1": (13.5, 38.5, 0), "D2": (1.5, 43.5, 90), "R16": (1.5, 47.6, 90),
    "R1": (47.0, 12.5, 90), "R2": (47.0, 15.5, 90), "C2": (47.0, 18.0, 90),
    # buck
    "C3": (28.5, 27.0, 90), "C4": (28.5, 31.5, 90), "R4": (26.5, 34.5, 0), "R5": (26.5, 36.5, 0),
    "R6": (32.5, 31.0, 0), "C5": (36.8, 23.5, 0), "R9": (36.0, 31.5, 0), "C6": (36.0, 33.5, 0),
    "C7": (36.0, 35.5, 0), "R7": (32.5, 33.5, 0), "R8": (32.5, 35.5, 0), "C8": (44.5, 24.0, 90),
    "C9": (44.5, 28.5, 90), "D1": (41.5, 33.0, 0),
    # MCU support: decoupling + pull-ups beside the XIAO pins
    "C10": (24.5, 3.0, 90), "C11": (24.5, 6.5, 90), "R10": (47.2, 3.0, 90), "R11": (47.2, 6.0, 90),
    "R12": (47.2, 9.0, 90), "R13": (45.8, 20.0, 0), "R14": (24.5, 19.0, 90), "R15": (24.5, 16.0, 90),
    # CAN, next to J6
    "F4": (49.0, 5.0, 90), "JP6": (49.5, 21.0, 0), "JP7": (49.5, 23.5, 0), "D6": (53.0, 22.5, 90),
    "C14": (52.5, 12.0, 90), "R20": (52.5, 17.5, 90), "JP5": (52.5, 25.5, 0),
    # RS-485, next to J5
    "C13": (52.5, 28.5, 90), "D5": (55.0, 33.0, 90), "R19": (53.0, 35.0, 0), "JP4": (53.0, 37.5, 0),
    "R21": (46.5, 35.5, 90), "R22": (45.0, 35.5, 90), "F3": (59.0, 45.5, 90), "JP2": (48.5, 45.0, 0),
    # TTL, next to J3/J4
    "C12": (41.5, 40.0, 90), "R17": (31.0, 40.0, 90), "R18": (29.5, 40.0, 90), "D4": (31.0, 44.0, 0),
    "F2": (19.0, 38.5, 90), "JP1": (14.0, 46.3, 90),
}
RIGHT_GROUP = {"J6", "J5", "U3", "U2", "F4", "JP6", "JP7", "D6", "C14", "R20", "JP5", "C13", "D5", "R19", "JP4",
               "R21", "R22", "F3", "JP2"}
FIXED = {k: (x + (RX if k in RIGHT_GROUP else 0), y, r) for k, (x, y, r) in FIXED.items()}
TARGET = {k: (x + (RX if k in RIGHT_GROUP else 0), y, r) for k, (x, y, r) in TARGET.items()}
MIRROR_EDGE = ("J1", "J2", "J6")  # edge-facing connectors turn around when mirrored
FIXED = {k: (W - x, y, (r + 180) % 360 if k in MIRROR_EDGE else r) for k, (x, y, r) in FIXED.items()}
TARGET = {k: (W - x, y, r) for k, (x, y, r) in TARGET.items()}
HOLE = 3.5  # hole centre inset from each edge
# Corner holes matched to the Waveshare SO-101 mounting plate: 37 mm apart along the 50 mm side (centred),
# 7 mm in from the 66 mm ends. H1/H3 (left, motor-connector end) screw into the plate; H2/H4 are off-plate.
PLATE_PITCH = 37.0
HY = (H - PLATE_PITCH) / 2      # 6.5 mm
HX = 7.0
HOLES = [(HX, HY), (W - HX, HY), (HX, H - HY), (W - HX, H - HY)]
FIXED.update({f"H{i + 1}": (x, y, 0) for i, (x, y) in enumerate(HOLES)})
# hand-laid buck core (physical frame, courtyard centres): 5V pin <- D1 <- C8/C9 <- L1 <- U4 <- C4/C3 <- V_RAW
BUCK_CORE = {
    "D1": (44.1, 3.5, 0), "L1": (51.1, 4.0, 180), "C8": (45.3, 6.6, 180), "C9": (50.1, 8.55, 0),
    "U4": (49.0, 13.0, 0), "C5": (53.6, 11.75, 90), "C4": (44.0, 11.75, 90), "C3": (43.6, 16.0, 90),
}
FIXED.update(BUCK_CORE)
# no top-side parts under the XIAO body; corner hole keep-outs
_mx = W - 36.0
KEEPOUT = [(_mx - 9.1, 0.5, _mx + 9.1, 21.8)] + [(cx - 3.6, cy - 3.6, cx + 3.6, cy + 3.6)
           for cx, cy in HOLES]


def courtyard(fp):
    """Courtyard bbox merged with all pads (some imported footprints have pads outside the courtyard)."""
    cy = fp.GetCourtyard(pcbnew.F_CrtYd)
    if cy.OutlineCount():
        src = cy.BBox()
    else:
        try:
            src = fp.GetBoundingBox(False)
        except TypeError:
            src = fp.GetBoundingBox()
    l, t, r, b = src.GetLeft(), src.GetTop(), src.GetRight(), src.GetBottom()
    m = mm(0.25)
    for pad in fp.Pads():
        pb = pad.GetBoundingBox()
        l, t = min(l, pb.GetLeft() - m), min(t, pb.GetTop() - m)
        r, b = max(r, pb.GetRight() + m), max(b, pb.GetBottom() + m)
    return l, t, r, b


def place_center(fp, cx, cy, rot):
    fp.SetOrientationDegrees(rot)
    fp.SetPosition(V(0, 0))
    l, t, r, b = courtyard(fp)
    fp.Move(pcbnew.VECTOR2I(V(cx, cy).x - (l + r) // 2, V(cx, cy).y - (t + b) // 2))


def rect(fp, pad=0.0):
    l, t, r, b = courtyard(fp)
    return (pcbnew.ToMM(l) - OX - pad, pcbnew.ToMM(t) - OY - pad,
            pcbnew.ToMM(r) - OX + pad, pcbnew.ToMM(b) - OY + pad)


def overlap(a, b):
    return a[0] < b[2] and b[0] < a[2] and a[1] < b[3] and b[1] < a[3]


def legal(r, placed):
    if r[0] < EDGE or r[1] < EDGE or r[2] > W - EDGE or r[3] > H - EDGE:
        return False
    return not any(overlap(r, o) for o in placed + KEEPOUT)


def legalize(fp, tx, ty, rot, placed):
    for radius in [0] + [i * 0.25 for i in range(1, 120)]:
        steps = max(1, int(2 * math.pi * radius / 0.25))
        for k in range(steps):
            a = 2 * math.pi * k / steps
            for r_ in (rot, (rot + 90) % 360):
                place_center(fp, tx + radius * math.cos(a), ty + radius * math.sin(a), r_)
                r = rect(fp, CLEAR / 2)
                if legal(r, placed):
                    return r
    print("NO ROOM:", fp.GetReference())
    place_center(fp, tx, ty, rot)
    return rect(fp, CLEAR / 2)


# ---------------------------------------------------------------- net-aware block placement
# Physical-frame regions (mm) per schematic block; parts listed in placement order (ICs first).
BLOCK_REGION = {
    "pwr": (39.5, 10.0, 56.0, 44.0), "buck": (39.5, 0.5, 55.4, 24.0), "can": (8.0, 0.5, 22.0, 27.0),
    "rs485": (4.0, 23.0, 24.0, 50.0), "ttl": (19.0, 24.0, 48.0, 50.0), "mcu": (4.0, 0.0, 56.0, 46.0),
}
# placement order across blocks: (ref, block, hug target (ref, pad) or None)
# priority: high-current parts -> ICs -> decoupling -> magnetics/buck loop -> pull-ups/others
ORDER = [
    # 1. XIAO 3V3 decoupling (shares the module's right-hand pins with the 5V input)
    ("C11", "mcu", ("MOD1", "12")), ("C10", "mcu", ("@", 41.0, 12.3)),
    ("R2", "mcu", ("MOD1", "3")), ("C2", "mcu", ("MOD1", "3")), ("R1", "mcu", ("R2", "1")),
    # 1b. input fuse right at J2 (full input current)
    ("F1", "pwr", ("J2", "1")),
    # 2. buck, laid out against the current flow: 5V pin <- D1 <- C8/C9 <- L1 <- U4 <- C3/C4 (VIN)
    ("R9", "buck", ("U4", "8")),
    ("C6", "buck", ("R9", "2")), ("R7", "buck", ("U4", "5")), ("R8", "buck", ("U4", "5")),
    ("C7", "buck", ("U4", "5")), ("R6", "buck", ("U4", "4")), ("R4", "buck", ("U4", "3")),
    ("R5", "buck", ("U4", "3")),
    # 3. power input below the buck: J2/J1 -> F1 -> Q1 -> V_RAW (C1, TVS1) -> buck VIN
    ("Q1", "pwr", ("F1", "2")), ("DZ1", "pwr", ("Q1", "1")),
    ("R3", "pwr", ("Q1", "1")), ("TVS1", "pwr", ("@", 47.0, 30.0)), ("C1", "pwr", ("@", 45.0, 36.0)),
    # 5. CAN, between the XT30 and the XIAO's left pins
    ("F4", "can", ("J6", "1")), ("U3", "can", ("MOD1", "2")), ("C14", "can", ("U3", "3")),
    ("JP6", "can", ("J6", "3")), ("JP7", "can", ("J6", "4")), ("D6", "can", ("U3", "7")),
    ("R20", "can", ("U3", "7")), ("JP5", "can", ("U3", "6")),
    # 6. RS-485, by J5
    ("U2", "rs485", ("J5", "3")), ("C13", "rs485", ("U2", "8")), ("JP2", "rs485", ("J5", "2")),
    ("F3", "rs485", ("JP2", "1")), ("D5", "rs485", ("J5", "3")), ("R19", "rs485", ("U2", "6")),
    ("JP4", "rs485", ("U2", "7")), ("R21", "rs485", ("U2", "6")), ("R22", "rs485", ("U2", "7")),
    # 7. TTL, above J3/J4
    ("U1", "ttl", ("J4", "3")), ("C12", "ttl", ("U1", "14")), ("R18", "ttl", ("U1", "3")),
    ("R17", "ttl", ("U1", "3")), ("D4", "ttl", ("J4", "3")), ("JP1", "ttl", ("J3", "2")),
    ("F2", "ttl", ("JP1", "1")),
    # 8. MCU pull-ups / indicator, at the transceiver end of their nets
    ("R10", "mcu", ("U3", "1")), ("R11", "mcu", ("U2", "2")), ("R12", "mcu", ("U2", "3")),
    ("R13", "mcu", ("U1", "1")), ("R14", "mcu", ("MOD1", "8")), ("R15", "mcu", ("U1", "4")),
    ("D2", "mcu", ("MOD1", "9")), ("R16", "mcu", ("D2", "2")), ("SW1", "mcu", ("MOD1", "10")),
]
BLOCKS = [(blk, BLOCK_REGION[blk], [r for r, b_, _ in ORDER if b_ == blk]) for blk in BLOCK_REGION]
PLANE_NETS = {"/GND": 0.15, "/V_RAW": 0.25}
HUG_W = 3.0
FORCE_ROT = {}
STEP = 0.5


def _shape(fp, rot):
    """courtyard rect + pad list relative to the courtyard centre for a given rotation (mm)."""
    fp.SetOrientationDegrees(rot); fp.SetPosition(pcbnew.VECTOR2I(0, 0))
    l, t, r, b = [pcbnew.ToMM(v) for v in courtyard(fp)]
    cx, cy = (l + r) / 2, (t + b) / 2
    pads = [(pcbnew.ToMM(p.GetPosition().x) - cx, pcbnew.ToMM(p.GetPosition().y) - cy, p.GetNetname(), p.GetNumber())
            for p in fp.Pads()]
    return (l - cx, t - cy, r - cx, b - cy), pads


def net_place(fps, placed_rects):
    reg = {}  # net -> [(x, y)] placed pad positions (board-local mm)
    def add_pads(fp):
        for p in fp.Pads():
            if p.GetNetname():
                reg.setdefault(p.GetNetname(), []).append((pcbnew.ToMM(p.GetPosition().x) - OX,
                                                           pcbnew.ToMM(p.GetPosition().y) - OY))
    for ref in FIXED:
        add_pads(fps[ref])
    def pad_xy(ref, num):
        p = next(p for p in fps[ref].Pads() if p.GetNumber() == num)
        return pcbnew.ToMM(p.GetPosition().x) - OX, pcbnew.ToMM(p.GetPosition().y) - OY
    for ref, blk, hugref in ORDER:
        rx0, ry0, rx1, ry1 = BLOCK_REGION[blk]
        if True:
            fp = fps[ref]
            rots = [int(os.environ["ROT_" + ref])] if os.environ.get("ROT_" + ref) else (
                [FORCE_ROT[ref]] if ref in FORCE_ROT else (0, 90, 180, 270))
            shapes = {rot: _shape(fp, rot) for rot in rots}
            hug = (hugref[1], hugref[2]) if hugref and hugref[0] == "@" else (pad_xy(*hugref) if hugref else None)
            hug_net = None
            if hugref and hugref[0] != "@":
                hug_net = next(p.GetNetname() for p in fps[hugref[0]].Pads() if p.GetNumber() == hugref[1])
                if hug_net in PLANE_NETS or not any(pd[2] == hug_net for pd in _shape(fp, 0)[1]):
                    hug_net = None   # no shared signal net -> fall back to centre distance
            best = None
            windows = []
            if hug:
                windows += [(hug[0] - R_, hug[1] - R_, hug[0] + R_, hug[1] + R_) for R_ in (4.0, 8.0, 14.0)]
            windows += [(rx0, ry0, rx1, ry1), (rx0 - 8, ry0 - 8, rx1 + 8, ry1 + 8), (-5, -5, W + 5, H + 5)]
            for x0, y0, x1, y1 in windows:
                x = x0
                while x <= x1:
                    y = y0
                    while y <= y1:
                        for rot, (box, pads) in shapes.items():
                            r = (x + box[0] - CLEAR / 2, y + box[1] - CLEAR / 2, x + box[2] + CLEAR / 2, y + box[3] + CLEAR / 2)
                            if not legal(r, placed_rects):
                                continue
                            cost = 0.0
                            for dx, dy, net, num in pads:
                                if not net or net not in reg:
                                    continue
                                px, py = x + dx, y + dy
                                d = min(math.hypot(px - qx, py - qy) for qx, qy in reg[net])
                                cost += PLANE_NETS.get(net, 1.0) * d
                            if hug and hug_net:  # pull this part's pad on the same net onto the target pin
                                cost += HUG_W * min(math.hypot(x + dx - hug[0], y + dy - hug[1])
                                                    for dx, dy, net, num in pads if net == hug_net)
                            elif hug:            # no shared net: pull the part centre
                                cost += HUG_W * math.hypot(x - hug[0], y - hug[1])
                            cx_, cy_ = (rx0 + rx1) / 2, (ry0 + ry1) / 2  # mild pull to block region centre
                            cost += 0.05 * math.hypot(x - cx_, y - cy_)
                            if best is None or cost < best[0]:
                                best = (cost, x, y, rot, r)
                        y += STEP
                    x += STEP
                if os.environ.get("DBG") == ref:
                    print("DBG", ref, "window", [round(v, 1) for v in (x0, y0, x1, y1)], "best", best and [round(v, 2) for v in best[:4]])
                if best:
                    break
            if best is None:
                print("NO ROOM:", ref); continue
            _, x, y, rot, r = best
            place_center(fp, x, y, rot)
            placed_rects.append(r)
            add_pads(fp)


# ---------------------------------------------------------------- netlist
def read_netlist():
    from sexpdata import loads, Symbol  # noqa: F401
    work = os.environ.get("WORK", os.path.join(tempfile.gettempdir(), "cereb-carrier"))
    os.makedirs(work, exist_ok=True)
    net = os.path.join(work, "cereb.net")
    subprocess.run([CLI, "sch", "export", "netlist", "--format", "kicadsexpr", "-o", net, SCH],
                   check=True, capture_output=True)
    with open(net) as f:
        t = loads(f.read())
    nets = next(n for n in t if isinstance(n, list) and n[0] == Symbol("nets"))[1:]
    pin_net = {}
    for n in nets:
        name = next(x for x in n if isinstance(x, list) and x[0] == Symbol("name"))[1]
        for x in n:
            if isinstance(x, list) and x[0] == Symbol("node"):
                pin_net[(x[1][1], x[2][1])] = name
    return pin_net


# ---------------------------------------------------------------- silkscreen
def _bbox(item, grow=0.0):
    b = item.GetBoundingBox()
    g = mm(grow)
    return (b.GetLeft() - g, b.GetTop() - g, b.GetRight() + g, b.GetBottom() + g)


def _hit(a, b):
    return a[0] < b[2] and b[0] < a[2] and a[1] < b[3] and b[1] < a[3]


VLABELS = []


def _place_text(t, yard, pads, taken, others, inner):
    l, tp, rr, b = yard
    cx, cy = (l + rr) // 2, (tp + b) // 2
    best = None
    for gap in (0.5, 0.9, 1.4, 2.0):
        g = mm(gap)
        for (x, y), ang in [((cx, tp - g), 0), ((cx, b + g), 0), ((l - g, cy), 90), ((rr + g, cy), 90),
                            ((l - g, tp - g), 0), ((rr + g, tp - g), 0), ((l - g, b + g), 0), ((rr + g, b + g), 0)]:
            t.SetTextAngleDegrees(ang); t.SetPosition(pcbnew.VECTOR2I(int(x), int(y)))
            bb = _bbox(t, 0.05)
            if not (bb[0] >= inner[0] and bb[1] >= inner[1] and bb[2] <= inner[2] and bb[3] <= inner[3]):
                continue
            if any(_hit(bb, p) for p in pads) or any(_hit(bb, o) for o in taken):
                continue
            if not any(_hit(bb, o) for o in others):
                return ((x, y), ang)
            best = best or ((x, y), ang)
    return best


def place_silk(board):
    """Auto-place reference designators: no pads, no other text, inside the board; prefer free of courtyards."""
    fps = list(board.GetFootprints())
    pads = [_bbox(p, 0.15) for fp in fps for p in fp.Pads()]
    yards = {fp.GetReference(): courtyard(fp) for fp in fps}
    inner = (mm(OX + 0.8), mm(OY + 0.8), mm(OX + W - 0.8), mm(OY + H - 0.8))
    taken = []
    for t, anchor in VLABELS:  # voltage labels first, beside their input connectors
        spot = _place_text(t, yards[anchor], pads, taken, [v for k, v in yards.items() if k != anchor], inner)
        if spot:
            (x, y), ang = spot
            t.SetTextAngleDegrees(ang); t.SetPosition(pcbnew.VECTOR2I(int(x), int(y)))
        taken.append(_bbox(t, 0.15))
    # big parts first: they have the fewest good spots
    for fp in sorted(fps, key=lambda f: -(lambda r: (r[2] - r[0]) * (r[3] - r[1]))(yards[f.GetReference()])):
        ref = fp.GetReference()
        r = fp.Reference()
        fp.Value().SetLayer(pcbnew.F_Fab); fp.Value().SetVisible(False)
        if ref.startswith("H"):
            r.SetVisible(False)
            continue
        r.SetLayer(pcbnew.F_SilkS)
        r.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8))); r.SetTextThickness(mm(0.12))
        r.SetKeepUpright(True)
        others = [v for k, v in yards.items() if k != ref]
        best = _place_text(r, yards[ref], pads, taken, others, inner)
        if best is None:  # nowhere legal: move to Fab so it never prints over copper
            r.SetLayer(pcbnew.F_Fab)
            print("silk: no spot for", ref)
            continue
        (x, y), ang = best
        r.SetTextAngleDegrees(ang); r.SetPosition(pcbnew.VECTOR2I(int(x), int(y)))
        taken.append(_bbox(r, 0.15))


def main():
    board = pcbnew.BOARD()
    board.SetCopperLayerCount(4)
    ds = board.GetDesignSettings()
    ds.SetCopperLayerCount(4)
    ds.m_TrackMinWidth = mm(0.15)
    ds.m_MinClearance = mm(0.15)
    ds.m_ViasMinSize = mm(0.5)
    ds.m_MinThroughDrill = mm(0.2)
    ds.m_HoleToHoleMin = mm(0.25)
    ds.m_CopperEdgeClearance = mm(0.3)
    nc = ds.m_NetSettings.GetDefaultNetclass()
    nc.SetClearance(mm(0.15)); nc.SetTrackWidth(mm(0.2)); nc.SetViaDiameter(mm(0.6)); nc.SetViaDrill(mm(0.3))

    # outline with 1 mm corner radius
    r = 1.0
    pts = [(r, 0), (W - r, 0), (W, r), (W, H - r), (W - r, H), (r, H), (0, H - r), (0, r)]
    for (x1, y1), (x2, y2) in [(pts[0], pts[1]), (pts[2], pts[3]), (pts[4], pts[5]), (pts[6], pts[7])]:
        s = pcbnew.PCB_SHAPE(board); s.SetShape(pcbnew.SHAPE_T_SEGMENT); s.SetLayer(pcbnew.Edge_Cuts)
        s.SetStart(V(x1, y1)); s.SetEnd(V(x2, y2)); s.SetWidth(mm(0.1)); board.Add(s)
    for cx, cy, a0 in [(r, r, 180), (W - r, r, 270), (W - r, H - r, 0), (r, H - r, 90)]:
        s = pcbnew.PCB_SHAPE(board); s.SetShape(pcbnew.SHAPE_T_ARC); s.SetLayer(pcbnew.Edge_Cuts)
        s.SetCenter(V(cx, cy))
        s.SetStart(V(cx + r * math.cos(math.radians(a0)), cy + r * math.sin(math.radians(a0))))
        s.SetArcAngleAndEnd(pcbnew.EDA_ANGLE(90, pcbnew.DEGREES_T)); s.SetWidth(mm(0.1)); board.Add(s)

    print("outline ok", flush=True)
    pin_net = read_netlist()
    print("netlist ok", flush=True)
    netinfo = {}
    for name in sorted(set(pin_net.values())):
        ni = pcbnew.NETINFO_ITEM(board, name); board.Add(ni); netinfo[name] = ni

    parts = [p for _, ps in design.GROUPS for p in ps if not p["ref"].startswith("#")]
    fps = {}
    for p in parts:
        fp = load(p["fp"])
        fp.SetReference(p["ref"]); fp.SetValue(p["value"])
        fp.SetFPIDAsString(p["fp"])
        # link to the schematic symbol (same uuid scheme as gen_sch.py)
        fp.SetPath(pcbnew.KIID_PATH("/" + str(uuid.uuid5(uuid.NAMESPACE_DNS, "sym" + p["ref"]))))
        fp.SetSheetname("Root"); fp.SetSheetfile("Cereb_v2_Carrier.kicad_sch")
        fp.SetField("Datasheet", "")
        fp.SetField("MPN", design.MPN.get(p["ref"], ""))
        if fp.GetField("MPN"): fp.GetField("MPN").SetVisible(False)
        if fp.GetField("Datasheet"): fp.GetField("Datasheet").SetVisible(False)
        fp.SetField("LCSC", design.LCSC.get(p["ref"], ""))
        fp.GetField("LCSC").SetVisible(False)
        fp.Value().SetLayer(pcbnew.F_Fab)
        if p.get("dnp"):
            fp.SetDNP(True)
        for pad in fp.Pads():
            n = pin_net.get((p["ref"], pad.GetNumber()))
            if n:
                pad.SetNet(netinfo[n])
        board.Add(fp); fps[p["ref"]] = fp

    print("fps ok", flush=True)
    placed = []
    for ref, (x, y, rot) in FIXED.items():
        place_center(fps[ref], x, y, rot); placed.append(rect(fps[ref], CLEAR / 2))
    net_place(fps, placed)
    missing = set(fps) - set(FIXED) - {r for _, _, refs in BLOCKS for r in refs}
    assert not missing, missing

    print("placed ok", flush=True)
    # silkscreen voltage warnings: placed next to their connectors by place_silk()
    for txt, anchor in [("6-48V", "J2"), ("<=24V", "J1")]:
        t = pcbnew.PCB_TEXT(board); t.SetText(txt); t.SetLayer(pcbnew.F_SilkS)
        t.SetTextSize(pcbnew.VECTOR2I(mm(1.0), mm(1.0))); t.SetTextThickness(mm(0.15))
        t.SetKeepUpright(True); board.Add(t); VLABELS.append((t, anchor))

    # zones: In1 + B.Cu solid GND, In2 V_RAW, F.Cu GND fill (lowest priority)
    def zone(layer, net, prio, inset=0.3, poly=None):
        z = pcbnew.ZONE(board); z.SetLayer(layer); z.SetNet(netinfo["/" + net]); z.SetAssignedPriority(prio)
        z.SetMinThickness(mm(0.2)); z.SetLocalClearance(mm(0.25)); z.SetThermalReliefGap(mm(0.3))
        z.SetThermalReliefSpokeWidth(mm(0.5))
        o = z.Outline(); o.NewOutline()
        for x, y in poly or [(inset, inset), (W - inset, inset), (W - inset, H - inset), (inset, H - inset)]:
            o.Append(V(x, y).x, V(x, y).y)
        board.Add(z)
    zone(pcbnew.In1_Cu, "GND", 0)
    zone(pcbnew.In2_Cu, "V_RAW", 0)
    zone(pcbnew.B_Cu, "GND", 0)
    zone(pcbnew.F_Cu, "GND", 0)

    place_silk(board)
    # zones are filled by KiCad on open / DRC (pcbnew's python filler crashes in KiCad 10.0.4)
    board.Save(OUT)
    print("saved", OUT, "parts", len(fps), "nets", len(netinfo))


if __name__ == "__main__":
    main()
