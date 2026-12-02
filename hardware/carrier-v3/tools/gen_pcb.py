"""Generate Cereb_v3_Carrier.kicad_pcb: outline with the antenna notch, 4-layer rules, placement, nets, zones.

Run with KiCad's bundled python:
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/3.9/bin/python3 tools/gen_pcb.py

Adapted from carrier-v2/tools/gen_pcb.py (same placer: fixed connectors, then a net-aware search per part with a
"hug" target). Nets come from the schematic's netlist (checked against design.py), so run gen_sch.py first.
Placement rules: ../../placement.md (rule 6: the module antenna).
"""
import math
import os
import re
import sys
import uuid

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
import design  # noqa: E402
from fpsizes import load  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PROJECT = "Cereb_v3_Carrier"
OUT = os.path.join(ROOT, PROJECT, f"{PROJECT}.kicad_pcb")

# Board: 62 x 46 mm, origin top-left, y down. Edges (agreed 2026-11-14):
#   left   = MOD1, antenna at the edge over a notch
#   top    = J4 (TTL) on the edge with J3 (TTL) behind it, J5 (RS-485)
#   right  = J6 (CAN, screw, upper, by RS-485) and J2 (power, screw, lower: power enters at the bottom-right corner)
#   bottom = J1 (barrel jack) and J7 (USB-C)
W, H = 64.0, 46.0
DX, DY = W - 62.0, H - 46.0   # growth over the first 62 x 46 plan: right and bottom edges move out
OX, OY = 100.0, 100.0      # board origin on the sheet
CLEAR = 0.5                # courtyard-to-courtyard spacing
EDGE = 0.5                 # courtyards this far from the board edge (fixed connectors excepted)
HOLE = 3.5                 # M3 hole centres inset from each edge
HOLES = [(HOLE, HOLE), (W - HOLE, HOLE), (HOLE, H - HOLE), (W - HOLE, H - HOLE)]

# Antenna notch: the module's antenna end flush with the left edge; the board is cut away under the antenna
# (Espressif's fallback when the antenna can't overhang). The antenna area is the module's last 5.9 mm; the
# notch stops 0.3 mm short of that so the nearest module pads keep their copper-to-edge clearance.
MOD_Y = H / 2              # module centre line
NOTCH_D = 5.6              # depth into the board
NOTCH_HW = 8.5             # half width: 15.4 mm module + 0.8 mm each side
NOTCH_R = 0.8              # inner corner radius (milled)

def mm(v):
    return pcbnew.FromMM(v)


def V(x, y):
    return pcbnew.VECTOR2I(mm(OX + x), mm(OY + y))


# ---------------------------------------------------------------- placement plan (courtyard centres, mm)
FIXED = {
    "MOD1": (10.83, MOD_Y, 90),   # rot 90: antenna to -x; courtyard left edge at -0.15 (body at x = 0)
    "J4": (27.0, 3.0, 0),         # JST-EH 3, TTL, top edge
    "J3": (27.0, 8.4, 0),         # JST-EH 3, TTL, right behind J4, same pin order
    "J5": (44.0 + DX / 2, 3.0, 0),         # JST-EH 4, RS-485, top edge
    "J2": (57.35 + DX, 32.5, 90),      # screw terminal 5.08, wire entry +x
    "J6": (57.65 + DX, 14.0, 90),      # screw terminal 3.5, wire entry +x
    "J7": (26.0, 41.4 + DY, 0),        # USB-C, mouth down
    "J1": (W - 23.4, 39.5 + DY, 0),        # barrel jack, mouth down
    # hand-laid big parts and ICs (courtyard centres)
    "U1": (27.0, 14.5, 0),        # TTL buffer under J3
    "U2": (43.0 + DX / 2, 9.5, 0),         # RS-485 under J5
    # power entry, hand-laid (2026-11-15): J2/J1 -> F1 (under Q1) -> Q1 drain row (bottom) -> source row (top)
    # -> V_RAW: C1 (+ pad on the right, over Q1's source row) and TVS1 by J2; DZ1 between C1 and Q1's gate
    "C1": (W - 17.2, 24.5, 180),      # V_RAW bulk, + pad right
    "Q1": (W - 13.0, H - 9.5, 270),   # reverse-polarity FET: source/V_RAW row up, drain/VIN_F row down
    "F1": (W - 11.3, H - 3.0, 180),   # VIN_CONN pad right (to J2.1), VIN_F pad left under Q1's drain row
    "DZ1": (W - 13.5, 30.9, 180),     # gate clamp: Q1_G pad left (Q1.4), V_RAW pad right
    "TVS1": (W - 6.9, 24.5, 0),       # V_RAW pad left, GND right, beside J2
    # buck core, hand-laid (BUCK_CORE in placement.md): U4 pins RT EN VIN BST along the top, FB COMP GND SW along
    # the bottom. Input caps above, BST cap across BST/SW at the right end, L1 under SW, output caps right of L1;
    # D7 + C2 feed V_LOGIC from V_RAW at the upper right (D7 cathode -> C3 + and C2 +)
    "U4": (27.0, 23.0, 270),
    "C10": (26.1, 18.05, 180),    # HF input cap, V_LOGIC pad right over VIN (pin 2)
    "C7": (30.85, 23.0, 270),     # BST cap: BST pad up (pin 1), SW pad down (pin 8)
    "C3": (30.45, 18.05, 180),    # 10 uF input, V_LOGIC pad right
    "D7": (31.55, 26.85, 270),    # V_RAW -> V_LOGIC OR diode, cathode up
    "L1": (27.5, 29.3, 270),      # SW pad up (U4.8), +3V3 pad down
    "C5": (32.0, 31.35, 0),       # output caps, +3V3 pad left
    "C6": (32.0, 33.85, 0),
    "C2": (37.0, 25.0, 270),      # V_LOGIC hold-up, + pad up
    # TTL: J3.3 -> D4 (TVS, right under the pin) -> R18 (series) -> U1.5/6; C14 between J3 and U1.8
    "D4": (31.0, 12.95, 270),     # TTL_DATA pad up
    "R18": (31.35, 15.65, 0),     # TTL_DATA_INT pad left (U1.5)
    "C14": (28.4, 11.95, 0),
    # RT, feedback divider and compensation in one column left of U4 (between U4 and the module)
    "R4": (23.4, 20.3, 270),      # RT pad up, by U4.4
    "R3": (23.4, 22.9, 90),       # FB pad down
    "R2": (23.4, 25.4, 90),       # FB pad up (U4.5), +3V3 pad down
    "R5": (23.5, 28.4, 270),      # COMP pad up (U4.6)
    "C8": (23.5, 31.9, 270),
    "U3": (W - 13.0, 14.0, 90),
    "J8": (35.0, 7.5, 0),         # spare-GPIO header 1x5 2.54 (DNP), between J4 and J5, pin 1 (3V3) at the top
    # STATUS and the two reserved user LEDs in a row at the top-left edge, resistors under them
    "D2": (1.5, 9.9, 90), "D12": (3.6, 9.9, 90), "D13": (5.7, 9.9, 90),
    "R16": (1.5, 12.8, 90), "R31": (3.6, 12.8, 90), "R32": (5.7, 12.8, 90),
    # bus LEDs beside their connectors (2026-11-15): TTL left of J4, 485 under J5's left end, CAN under J6
    "D9": (20.3, 3.0, 90), "R26": (18.4, 3.0, 90),
    "D10": (38.0, 7.5, 90), "R27": (39.6, 7.5, 90),
    "D5": (54.25, 3.2, 0),        # RS-485 TVS right of J5 (A/B pads down, GND up)
    "D11": (56.5, 21.05, 0), "R28": (59.4, 21.05, 0),
    "SW2": (11.0, H - 10.8, 0),   # RESET and PAIR/BOOT, bottom-left under the module
    "SW1": (11.0, H - 3.8, 0),       # CAN, by J6
}
FIXED.update({f"H{i + 1}": (x, y, 0) for i, (x, y) in enumerate(HOLES)})
KEEPOUT = [(cx - 3.6, cy - 3.6, cx + 3.6, cy + 3.6) for cx, cy in HOLES]

# Block regions (physical frame) and placement order: (ref, block, hug target (ref, pad) | ("@", x, y) | None)
BLOCK_REGION = {
    "pwr": (40.0, 28.0, 58.0, 47.0), "buck": (22.0, 20.0, 40.0, 36.0), "mcu": (0.0, 0.0, 34.0, 46.0),
    "ttl": (18.0, 10.0, 36.0, 22.0), "rs485": (34.0, 6.0, 52.0, 18.0), "can": (44.0, 8.0, 58.0, 22.0),
    "led": (0.0, 0.0, 22.0, 14.0),
}
ORDER = [
    # 1. power entry: J2/J1 -> F1 -> Q1 -> V_RAW (TVS1)
    ("R1", "pwr", ("Q1", "4")),
    # USB ESD and CC right at J7
    ("U5", "mcu", ("J7", "A6")), ("R24", "mcu", ("J7", "A5")), ("R25", "mcu", ("J7", "B5")), ("D8", "buck", ("J7", "A4")),
    # CAN first: the strip between U3 and J6 is narrow (D6 at the connector, termination at the pins)
    ("D6", "can", ("J6", "1")), ("R20", "can", ("U3", "7")), ("JP5", "can", ("U3", "6")),
    ("C16", "can", ("U3", "3")), ("C17", "can", ("U3", "3")),
    ("R19", "rs485", ("U2", "6")), ("JP4", "rs485", ("U2", "7")),
    # 5. 3.3 V buck: V_RAW -> D7 -> V_LOGIC (C2, C3, C10) -> U4 -> L1 -> C5/C6 -> +3V3
    # 2. module decoupling and EN
    ("C11", "mcu", ("MOD1", "3")), ("C12", "mcu", ("MOD1", "3")), ("R10", "mcu", ("MOD1", "45")),
    ("C13", "mcu", ("MOD1", "45")),
    # 3. USB: ESD and CC right at J7
    # 4. bus protection, termination and decoupling at the transceivers and connectors
    ("R17", "ttl", ("U1", "6")),
    ("C15", "rs485", ("U2", "8")),
    # 6. V_RAW sense at the module pin
    ("R8", "mcu", ("MOD1", "17")), ("R9", "mcu", ("MOD1", "17")), ("C9", "mcu", ("MOD1", "17")),
    # 8. pull resistors at the transceiver end; BOOT pull-up
    ("R11", "mcu", ("U2", "2")), ("R12", "mcu", ("U2", "3")), ("R13", "mcu", ("U1", "1")), ("R15", "mcu", ("U1", "7")),
    ("R14", "mcu", ("U1", "3")), ("R33", "mcu", ("U2", "1")), ("R23", "led", ("MOD1", "4")),
]
# Footprints normally not fitted (DNP) that go on the bottom (none since 2026-11-14; J8 is through-hole, in FIXED).
DNP_ORDER = []
PLANE_NETS = {"/GND": 0.15, "/V_RAW": 0.25, "/+3V3": 0.4}
HUG_W = 3.0
STEP = 0.5


def tp_refs():
    return [p["ref"] for _, ps in design.GROUPS for p in ps if p["ref"].startswith("TP")]


# ---------------------------------------------------------------- geometry helpers (from v2)
def courtyard(fp):
    """Courtyard bbox merged with all pads (some footprints have pads outside the courtyard)."""
    layer = pcbnew.B_CrtYd if fp.IsFlipped() else pcbnew.F_CrtYd
    cy = fp.GetCourtyard(layer)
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


def _shape(fp, rot):
    """courtyard rect + pad list relative to the courtyard centre for a given rotation (mm)."""
    fp.SetOrientationDegrees(rot)
    fp.SetPosition(pcbnew.VECTOR2I(0, 0))
    l, t, r, b = [pcbnew.ToMM(v) for v in courtyard(fp)]
    cx, cy = (l + r) / 2, (t + b) / 2
    pads = [(pcbnew.ToMM(p.GetPosition().x) - cx, pcbnew.ToMM(p.GetPosition().y) - cy, p.GetNetname(), p.GetNumber())
            for p in fp.Pads()]
    return (l - cx, t - cy, r - cx, b - cy), pads


def net_place(fps, placed_rects, order, fixed_refs, rots_all=(0, 90, 180, 270)):
    reg = {}  # net -> [(x, y)] placed pad positions (board mm)

    def add_pads(fp):
        for p in fp.Pads():
            if p.GetNetname():
                reg.setdefault(p.GetNetname(), []).append((pcbnew.ToMM(p.GetPosition().x) - OX,
                                                           pcbnew.ToMM(p.GetPosition().y) - OY))
    for ref in fixed_refs:
        add_pads(fps[ref])

    def pad_xy(ref, num):
        p = next(p for p in fps[ref].Pads() if p.GetNumber() == num)
        return pcbnew.ToMM(p.GetPosition().x) - OX, pcbnew.ToMM(p.GetPosition().y) - OY

    for ref, blk, hugref in order:
        rx0, ry0, rx1, ry1 = BLOCK_REGION[blk]
        fp = fps[ref]
        shapes = {rot: _shape(fp, rot) for rot in rots_all}
        hug = (hugref[1], hugref[2]) if hugref and hugref[0] == "@" else (pad_xy(*hugref) if hugref else None)
        hug_net = None
        if hugref and hugref[0] != "@":
            hug_net = next(p.GetNetname() for p in fps[hugref[0]].Pads() if p.GetNumber() == hugref[1])
            if hug_net in PLANE_NETS or not any(pd[2] == hug_net for pd in shapes[rots_all[0]][1]):
                hug_net = None   # no shared signal net -> pull the centre instead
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
                        r = (x + box[0] - CLEAR / 2, y + box[1] - CLEAR / 2,
                             x + box[2] + CLEAR / 2, y + box[3] + CLEAR / 2)
                        if not legal(r, placed_rects):
                            continue
                        cost = 0.0
                        for dx, dy, net, num in pads:
                            if not net or net not in reg:
                                continue
                            px, py = x + dx, y + dy
                            d = min(math.hypot(px - qx, py - qy) for qx, qy in reg[net])
                            cost += PLANE_NETS.get(net, 1.0) * d
                        if hug and hug_net:
                            cost += HUG_W * min(math.hypot(x + dx - hug[0], y + dy - hug[1])
                                                for dx, dy, net, num in pads if net == hug_net)
                        elif hug:
                            cost += HUG_W * math.hypot(x - hug[0], y - hug[1])
                        cx_, cy_ = (rx0 + rx1) / 2, (ry0 + ry1) / 2
                        cost += 0.05 * math.hypot(x - cx_, y - cy_)
                        if best is None or cost < best[0]:
                            best = (cost, x, y, rot, r)
                    y += STEP
                x += STEP
            if best:
                break
        if best is None:
            print("NO ROOM:", ref)
            continue
        _, x, y, rot, r = best
        place_center(fp, x, y, rot)
        placed_rects.append(r)
        add_pads(fp)


# ---------------------------------------------------------------- nets from design.py
def expand(num):
    """'[1,2,42,46-48]' (stacked pins) -> ['1', '2', '42', '46', '47', '48']; '5' -> ['5']."""
    if not num.startswith("["):
        return [num]
    out = []
    for part in num.strip("[]").split(","):
        if "-" in part:
            a, b = part.split("-")
            out += [str(i) for i in range(int(a), int(b) + 1)]
        else:
            out.append(part)
    return out


def pin_nets_from_schematic():
    """{(ref, pad): net} from the schematic's netlist (kicad-cli, XML), including unconnected-(...) nets."""
    import subprocess
    import tempfile
    import xml.etree.ElementTree as ET
    sch = os.path.join(ROOT, PROJECT, f"{PROJECT}.kicad_sch")
    out = os.path.join(tempfile.mkdtemp(), "v3.xml")
    subprocess.run(["/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli", "sch", "export", "netlist",
                    "--format", "kicadxml", "-o", out, sch], check=True, capture_output=True)
    pin_net = {}
    for net in ET.parse(out).getroot().iter("net"):
        for node in net.iter("node"):
            pin_net[(node.get("ref"), node.get("pin"))] = net.get("name")
    return pin_net


def pin_nets():
    pin_net = {}
    for _, parts in design.GROUPS:
        for p in parts:
            if p["ref"].startswith("#"):
                continue
            for num, net in p["pins"].items():
                if net != "NC":
                    for n in expand(num):
                        pin_net[(p["ref"], n)] = "/" + net
    return pin_net


# ---------------------------------------------------------------- outline
def outline(board):
    def seg(a, b):
        s = pcbnew.PCB_SHAPE(board); s.SetShape(pcbnew.SHAPE_T_SEGMENT); s.SetLayer(pcbnew.Edge_Cuts)
        s.SetStart(V(*a)); s.SetEnd(V(*b)); s.SetWidth(mm(0.1)); board.Add(s)

    def arc(c, r, a0, sweep):
        s = pcbnew.PCB_SHAPE(board); s.SetShape(pcbnew.SHAPE_T_ARC); s.SetLayer(pcbnew.Edge_Cuts)
        s.SetCenter(V(*c))
        s.SetStart(V(c[0] + r * math.cos(math.radians(a0)), c[1] + r * math.sin(math.radians(a0))))
        s.SetArcAngleAndEnd(pcbnew.EDA_ANGLE(sweep, pcbnew.DEGREES_T)); s.SetWidth(mm(0.1)); board.Add(s)

    r, n = 1.0, NOTCH_R
    y0, y1 = MOD_Y - NOTCH_HW, MOD_Y + NOTCH_HW
    seg((r, 0), (W - r, 0)); arc((W - r, r), r, 270, 90)
    seg((W, r), (W, H - r)); arc((W - r, H - r), r, 0, 90)
    seg((W - r, H), (r, H)); arc((r, H - r), r, 90, 90)
    # left edge with the notch (convex corners at the edge stay sharp, inner corners milled with radius n)
    seg((0, H - r), (0, y1))
    seg((0, y1), (NOTCH_D - n, y1)); arc((NOTCH_D - n, y1 - n), n, 90, -90)
    seg((NOTCH_D, y1 - n), (NOTCH_D, y0 + n)); arc((NOTCH_D - n, y0 + n), n, 0, -90)
    seg((NOTCH_D - n, y0), (0, y0))
    seg((0, y0), (0, r)); arc((r, r), r, 180, 90)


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

    outline(board)
    pin_net = pin_nets_from_schematic()
    assert {k: v for k, v in pin_net.items() if not v.startswith("unconnected-")} == pin_nets(), \
        "schematic differs from design.py: run gen_sch.py"
    netinfo = {}
    for name in sorted(set(pin_net.values())):
        ni = pcbnew.NETINFO_ITEM(board, name); board.Add(ni); netinfo[name] = ni

    parts = [p for _, ps in design.GROUPS for p in ps if not p["ref"].startswith("#")]
    fps = {}
    for p in parts:
        fp = load(p["fp"])
        fp.SetReference(p["ref"]); fp.SetValue(p["value"])
        fp.SetFPIDAsString(p["fp"])
        fp.SetPath(pcbnew.KIID_PATH("/" + str(uuid.uuid5(uuid.NAMESPACE_DNS, "sym" + p["ref"]))))
        fp.SetSheetname("Root"); fp.SetSheetfile(f"{PROJECT}.kicad_sch")
        fp.SetField("Datasheet", "")
        fp.SetField("Description", "")
        fp.SetField("MPN", design.MPN.get(p["ref"], ""))
        fp.SetField("LCSC", design.LCSC.get(p["ref"], ""))
        for k in ("MPN", "Datasheet", "LCSC"):
            if fp.GetField(k):
                fp.GetField(k).SetVisible(False)
        fp.Value().SetLayer(pcbnew.F_Fab)
        if p.get("dnp"):
            fp.SetDNP(True)
        for pad in fp.Pads():
            n = pin_net.get((p["ref"], pad.GetNumber()))
            if n:
                pad.SetNet(netinfo[n])
        board.Add(fp); fps[p["ref"]] = fp

    # top side
    placed = []
    for ref, (x, y, rot) in FIXED.items():
        place_center(fps[ref], x, y, rot)
        placed.append(rect(fps[ref], CLEAR / 2))
    refs = list(FIXED)
    for i, a in enumerate(refs):
        for b in refs[i + 1:]:
            if overlap(rect(fps[a]), rect(fps[b])):
                print("FIXED OVERLAP:", a, b)
    net_place(fps, placed, ORDER, list(FIXED))
    # test pads on the bottom: clear of through-hole pads, holes and the module's centre
    tps = tp_refs()
    for ref, _, _ in DNP_ORDER:
        fps[ref].Flip(fps[ref].GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
    for ref in tps:
        fps[ref].Flip(fps[ref].GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
    bottom = [rect(fps[r], CLEAR / 2) for r in ("J1", "J2", "J3", "J4", "J5", "J6", "J7")]
    bottom.append(rect(fps["MOD1"], 0))
    hug = {"/GND": None}
    tp_order = []
    for ref in tps:
        net = next(iter(fps[ref].Pads())).GetNetname()
        src = next(((r, p.GetNumber()) for r in ("MOD1", "U3", "U1", "U2", "U4", "Q1", "C1", "C5")
                    for p in fps[r].Pads() if p.GetNetname() == net and net not in hug), None)
        tp_order.append((ref, "mcu", src))
        BLOCK_REGION["mcu"] = (0.0, 0.0, W, H)
    net_place(fps, bottom, DNP_ORDER, list(FIXED) + [r for r, _, _ in ORDER])
    net_place(fps, bottom, tp_order, list(FIXED) + [r for r, _, _ in ORDER + DNP_ORDER], rots_all=(0,))
    missing = set(fps) - set(FIXED) - {r for r, _, _ in ORDER + DNP_ORDER} - set(tps)
    assert not missing, missing

    # input range under J2; motor-voltage note left of J4/J3 (2026-11-15: the bus LEDs took the old spots)
    for txt, (x, y) in [("4.5-24V", (W - 6.0, 39.3)), ("MOTOR V = INPUT V", (14.5, 6.3))]:
        t = pcbnew.PCB_TEXT(board); t.SetText(txt); t.SetLayer(pcbnew.F_SilkS)
        t.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8))); t.SetTextThickness(mm(0.12))
        t.SetPosition(V(x, y)); board.Add(t)

    # zones: In1 + B.Cu + F.Cu GND, In2 V_RAW; the module's own rule area keeps them off the antenna
    def zone(layer, net):
        z = pcbnew.ZONE(board); z.SetLayer(layer); z.SetNet(netinfo["/" + net]); z.SetAssignedPriority(0)
        z.SetMinThickness(mm(0.2)); z.SetLocalClearance(mm(0.25)); z.SetThermalReliefGap(mm(0.3))
        z.SetThermalReliefSpokeWidth(mm(0.5))
        o = z.Outline(); o.NewOutline()
        for x, y in [(0.3, 0.3), (W - 0.3, 0.3), (W - 0.3, H - 0.3), (0.3, H - 0.3)]:
            o.Append(V(x, y).x, V(x, y).y)
        board.Add(z)
    zone(pcbnew.In1_Cu, "GND")
    zone(pcbnew.In2_Cu, "V_RAW")
    zone(pcbnew.B_Cu, "GND")
    zone(pcbnew.F_Cu, "GND")

    for fp in fps.values():   # references to Fab for now; the silkscreen pass comes after review
        fp.Reference().SetLayer(pcbnew.B_Fab if fp.IsFlipped() else pcbnew.F_Fab)
        fp.Value().SetVisible(False)
    board.Save(OUT)
    print("saved", OUT, "parts", len(fps), "nets", len(netinfo))
    report(fps)


def report(fps):
    """Nearest-pad distance from each placed part to its hug target, worst first."""
    rows = []
    for ref, _, hugref in ORDER:
        if not hugref or hugref[0] == "@":
            continue
        tref, tnum = hugref
        tp = next(p for p in fps[tref].Pads() if p.GetNumber() == tnum)
        d = min(math.hypot(pcbnew.ToMM(p.GetPosition().x - tp.GetPosition().x),
                           pcbnew.ToMM(p.GetPosition().y - tp.GetPosition().y)) for p in fps[ref].Pads())
        rows.append((d, ref, f"{tref}.{tnum}"))
    for d, ref, t in sorted(rows, reverse=True)[:15]:
        print(f"  {ref:5s} -> {t:8s} {d:5.1f} mm")


if __name__ == "__main__":
    main()
