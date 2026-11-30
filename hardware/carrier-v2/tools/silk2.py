"""Silkscreen pass on the routed board (no copper or footprint is moved).

1. Connector pin labels just outside each connector outline, on the board-interior side, aligned to each pin.
2. Function labels (jumper/switch/LED) and test-point net-name labels.
3. Reference designators: placed only where the label is unambiguously closest to its own part
   (clear of pads, vias, other labels, other courtyards; 0 or 90 deg). Otherwise -> F.Fab (reported).
"""
import math
import os
import sys

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
import gen_pcb as g  # noqa: E402

PCB = os.environ.get("PCB", os.path.join(g.PRJ, "Cereb_v2_Carrier.kicad_pcb"))
TXT = 0.8          # mm text height
THK = 0.15
EDGE = 0.8         # keep labels this far inside the board edge
ASSOC = 0.8        # label must be at least this much closer (ratio) to its own part than to any other

PIN_LABELS = {
    "J2": {"1": "+", "2": "-"},
    "J1": {"1": "+", "2": "-"},
    "J3": {"1": "G", "2": "V", "3": "D"},
    "J4": {"1": "G", "2": "V", "3": "D"},
    "J5": {"1": "G", "2": "V", "3": "A", "4": "B"},
    "J6": {"1": "V", "2": "G", "3": "H", "4": "L"},
}
FUNC_LABELS = {"JP1": "TTL PWR", "JP2": "485 PWR", "JP4": "TERM", "JP5": "TERM", "JP6": "H/L", "JP7": "H/L",
               "SW1": "PAIR", "D2": "LED"}
VOLT_LABELS = {"J2": "6-48V", "J1": "<=24V"}
TP_SHORT = {"GND": "GND", "V_RAW": "VRAW", "5V_BUCK": "5VB", "5V_MCU": "5V", "3V3": "3V3", "VSENSE": "VS",
            "UART_TX": "TX", "UART_RX": "RX", "CAN_TX": "CTX", "CAN_RX": "CRX"}


def mm(v):
    return pcbnew.FromMM(v)


def box(item, grow=0.0):
    bb = item.GetBoundingBox()
    return (pcbnew.ToMM(bb.GetLeft()) - grow, pcbnew.ToMM(bb.GetTop()) - grow,
            pcbnew.ToMM(bb.GetRight()) + grow, pcbnew.ToMM(bb.GetBottom()) + grow)


def tbox(t, grow=0.0):
    """ink box of a text item: KiCad's bbox includes line spacing; glyph height ~= size + stroke."""
    bb = box(t)
    cx, cy = (bb[0] + bb[2]) / 2, (bb[1] + bb[3]) / 2
    sz = pcbnew.ToMM(t.GetTextSize().y) + pcbnew.ToMM(t.GetTextThickness())
    w, h = bb[2] - bb[0], bb[3] - bb[1]
    if w >= h:   # horizontal text
        return (bb[0] - grow, cy - sz / 2 - grow, bb[2] + grow, cy + sz / 2 + grow)
    return (cx - sz / 2 - grow, bb[1] - grow, cx + sz / 2 + grow, bb[3] + grow)


def hit(a, b):
    return a[0] < b[2] and b[0] < a[2] and a[1] < b[3] and b[1] < a[3]


def rect_dist(a, b):
    dx = max(b[0] - a[2], a[0] - b[2], 0); dy = max(b[1] - a[3], a[1] - b[3], 0)
    return math.hypot(dx, dy)


def main():
    b = pcbnew.LoadBoard(PCB)
    fps = {f.GetReference(): f for f in b.GetFootprints()}
    yard = {r: tuple(v + (g.OX if i % 2 == 0 else g.OY) for i, v in enumerate(g.rect(f))) for r, f in fps.items()}
    pads = [box(p, 0.15) for f in fps.values() for p in f.Pads()]
    # connector pin coordinates, read before any board edit (pcbnew bindings get flaky after removes)
    PINS = {ref: [(p.GetNumber(), pcbnew.ToMM(p.GetPosition().x), pcbnew.ToMM(p.GetPosition().y))
                  for p in fps[ref].Pads() if p.GetNumber() in lab] for ref, lab in PIN_LABELS.items()}
    silk = []          # (owner ref, box)
    for f in fps.values():
        owner = f.GetReference()
        for it in f.GraphicalItems():
            if it.GetLayer() != pcbnew.F_SilkS or it.GetClass() != "PCB_SHAPE":
                continue
            st = it.GetShape()
            if st == pcbnew.SHAPE_T_RECT:
                bb = box(it)
                for e in ((bb[0], bb[1], bb[2], bb[1]), (bb[0], bb[3], bb[2], bb[3]),
                          (bb[0], bb[1], bb[0], bb[3]), (bb[2], bb[1], bb[2], bb[3])):
                    silk.append((owner, (min(e[0], e[2]) - 0.1, min(e[1], e[3]) - 0.1, max(e[0], e[2]) + 0.1, max(e[1], e[3]) + 0.1)))
            elif st == pcbnew.SHAPE_T_SEGMENT:
                x1, y1 = pcbnew.ToMM(it.GetStart().x), pcbnew.ToMM(it.GetStart().y)
                x2, y2 = pcbnew.ToMM(it.GetEnd().x), pcbnew.ToMM(it.GetEnd().y)
                n = max(1, int(math.hypot(x2 - x1, y2 - y1) / 0.5))
                for k in range(n + 1):          # sample diagonal segments as small boxes
                    x, y = x1 + (x2 - x1) * k / n, y1 + (y2 - y1) * k / n
                    silk.append((owner, (x - 0.15, y - 0.15, x + 0.15, y + 0.15)))
            else:
                silk.append((owner, box(it, 0.1)))
    # neighbours' true courtyards (no pad merge / inflation) for the "don't sit on another part" test
    raw = {}
    for r, f in fps.items():
        cy = f.GetCourtyard(pcbnew.F_CrtYd)
        if cy.OutlineCount():
            bb = cy.BBox()
            raw[r] = (pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetTop()), pcbnew.ToMM(bb.GetRight()), pcbnew.ToMM(bb.GetBottom()))
        else:
            raw[r] = yard[r]
    vias = [box(t, 0.1) for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]
    holes = [yard[r] for r in fps if r.startswith("H")]
    ex = b.GetBoardEdgesBoundingBox()
    inner = (pcbnew.ToMM(ex.GetLeft()) + EDGE, pcbnew.ToMM(ex.GetTop()) + EDGE,
             pcbnew.ToMM(ex.GetRight()) - EDGE, pcbnew.ToMM(ex.GetBottom()) - EDGE)
    taken = []
    # old board-level silk texts are removed by a separate process first (see clear_texts below)
    if any(isinstance(d, pcbnew.PCB_TEXT) and d.GetLayer() in (pcbnew.F_SilkS, pcbnew.B_SilkS, pcbnew.F_Fab)
           for d in b.GetDrawings()):
        sys.exit("run `silk2.py clear` first (pcbnew bindings break after Remove() in the same process)")

    def new_text(s):
        t = pcbnew.PCB_TEXT(b); t.SetText(s); t.SetLayer(pcbnew.F_SilkS)
        t.SetTextSize(pcbnew.VECTOR2I(mm(TXT), mm(TXT))); t.SetTextThickness(mm(THK)); t.SetKeepUpright(True)
        b.Add(t); return t

    WHY = {}
    def ok(bb, own=None, strict=True):
        def no(k):
            WHY[k] = WHY.get(k, 0) + 1; return False
        if not (bb[0] >= inner[0] and bb[1] >= inner[1] and bb[2] <= inner[2] and bb[3] <= inner[3]):
            return no("edge")
        if any(hit(bb, p) for p in pads):
            return no("pad")
        if any(hit(bb, p) for p in taken):
            return no("text")
        if any(hit(bb, p) for o, p in silk if o != own):
            return no("silk")
        if any(hit(bb, p) for p in holes):
            return no("hole")
        if strict and any(hit(bb, y) for r, y in raw.items() if r != own and not r.startswith("H")):
            return no("yard")
        if own is not None:                   # association: own outline must be clearly the nearest
            d_own = rect_dist(bb, yard[own])
            d_other = min(rect_dist(bb, y) for r, y in raw.items() if r != own and not r.startswith("H"))
            if d_own > ASSOC * d_other and d_own > 0.3:
                return no("assoc")
            if hit(bb, yard[own]) and own in PIN_LABELS:
                return False                  # never under a connector body
        return True

    def broad(t, ax, ay, own, reach=10.0, step=0.25, assoc=False):
        """nearest clear spot within `reach` of (ax, ay): off pads/silk/text/holes/edge, not under own body"""
        best = None
        for ang in (0, 90):
            t.SetTextAngleDegrees(ang)
            k = int(reach / step)
            for i in range(-k, k + 1):
                for j in range(-k, k + 1):
                    x, y = ax + i * step, ay + j * step
                    d = math.hypot(x - ax, y - ay)
                    if best and d >= best[0]:
                        continue
                    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                    bb = tbox(t, 0.05)
                    if own and hit(bb, raw[own]):
                        continue
                    if ok(bb, own if assoc else None, strict=assoc):
                        best = (d, x, y, ang)
        if not best:
            return False
        _, x, y, ang = best
        t.SetTextAngleDegrees(ang); t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
        taken.append(tbox(t, 0.15))
        return True

    def place_near(t, cx, cy, own, gaps=(0.3, 0.6, 1.0, 1.5, 2.2), strict=True, rect=None):
        l, tp, r, bt = rect if rect else yard[own]
        for gap in gaps:
            for ang in (0, 90):
                t.SetTextAngleDegrees(ang)
                t.SetPosition(pcbnew.VECTOR2I(mm(0), mm(0)))
                w = (tbox(t)[2] - tbox(t)[0]) / 2; h = (tbox(t)[3] - tbox(t)[1]) / 2
                cands = []
                for off in [0.0] + [k * sgn * 0.25 for k in range(1, 7) for sgn in (1, -1)]:
                    cands += [(cx + off, tp - gap - h), (cx + off, bt + gap + h),
                              (l - gap - w, cy + off), (r + gap + w, cy + off)]
                cands += [(l - gap - w, tp - gap - h), (r + gap + w, tp - gap - h),
                          (l - gap - w, bt + gap + h), (r + gap + w, bt + gap + h)]
                for x, y in cands:
                    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                    if ok(tbox(t, 0.05), own, strict):
                        taken.append(tbox(t, 0.15)); return True
        return False

    # 1. connector pin labels
    edge_c = ((inner[0] + inner[2]) / 2, (inner[1] + inner[3]) / 2)
    missing = []

    bottom_taken = []
    bottom_pads = [box(p, 0.15) for f in fps.values() for p in f.Pads()
                   if p.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH)]

    def aligned(ref, num, px, py, horiz, label, bottom_only=False):
        """label on the line through its pin, perpendicular to the pin row, top side; else bottom side"""
        yl, yt, yr, yb = yard[ref]
        t = new_text(label)
        t.SetTextAngleDegrees(0); t.SetPosition(pcbnew.VECTOR2I(0, 0))
        h = (tbox(t)[3] - tbox(t)[1]) / 2; w = (tbox(t)[2] - tbox(t)[0]) / 2
        if horiz:
            sides = [("top", yt - h), ("bottom", yb + h)]
            pos = lambda sd, g_: (px, sd[1] - g_ if sd[0] == "top" else sd[1] + g_)
        else:
            sides = [("left", yl - w), ("right", yr + w)]
            pos = lambda sd, g_: (sd[1] - g_ if sd[0] == "left" else sd[1] + g_, py)
        sides.sort(key=lambda sd: abs(pos(sd, 0)[0] - edge_c[0]) + abs(pos(sd, 0)[1] - edge_c[1]))
        for gap in ([] if bottom_only else [0.35 + 0.25 * k for k in range(13)]):
            for sd in sides:
                x, y = pos(sd, gap)
                t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                if ok(tbox(t, 0.05), None, strict=False) and not hit(tbox(t), raw[ref]):
                    taken.append(tbox(t, 0.1)); return ("top", t)
        if not bottom_only:
            return (None, t)
        # bottom silkscreen: same aligned search, against bottom-side obstacles (THT pads, holes, bottom labels)
        t.SetLayer(pcbnew.B_SilkS); t.SetMirrored(True)
        for gap in [0.35 + 0.25 * k for k in range(13)]:
            for sd in sides:
                x, y = pos(sd, gap)
                t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                bb = tbox(t, 0.05)
                if (bb[0] >= inner[0] and bb[1] >= inner[1] and bb[2] <= inner[2] and bb[3] <= inner[3]
                        and not any(hit(bb, q) for q in bottom_pads + bottom_taken + holes)
                        and not hit(bb, raw[ref]) if ref not in ("J6", "J5", "J4", "J3") else
                        (bb[0] >= inner[0] and bb[1] >= inner[1] and bb[2] <= inner[2] and bb[3] <= inner[3]
                         and not any(hit(bb, q) for q in bottom_pads + bottom_taken + holes))):
                    bottom_taken.append(tbox(t, 0.1)); return ("bottom", t)
        t.SetMirrored(False)
        return (None, t)

    def pin_ok(bb, ref):
        if not (bb[0] >= inner[0] and bb[1] >= inner[1] and bb[2] <= inner[2] and bb[3] <= inner[3]):
            return False
        if any(hit(bb, q) for q in pads + taken + holes):
            return False
        # never under any part body (own connector or a neighbour); 0.2 mm courtyard margin may be crossed
        return not any(hit(bb, (y[0] + 0.2, y[1] + 0.2, y[2] - 0.2, y[3] - 0.2)) for r, y in raw.items()
                       if not r.startswith(("H", "TP")))

    for ref, labels in PIN_LABELS.items():
        plist = PINS[ref]
        xs = [x for _, x, _ in plist]; ys = [y for _, _, y in plist]
        horiz = (max(xs) - min(xs)) >= (max(ys) - min(ys))
        yl, yt, yr, yb = raw[ref]
        for num, px, py in plist:
            t = new_text(labels[num]); t.SetTextAngleDegrees(0); t.SetPosition(pcbnew.VECTOR2I(0, 0))
            h = (tbox(t)[3] - tbox(t)[1]) / 2; w = (tbox(t)[2] - tbox(t)[0]) / 2
            cands = []
            for gap in [0.25 + 0.25 * k for k in range(13)]:
                for slide in (0.0, 0.4, -0.4, 0.8, -0.8):
                    if horiz:   # label above/below the pin, aligned with it
                        cands += [(px + slide, yt - gap - h), (px + slide, yb + gap + h)]
                    else:       # label left/right of the pin
                        cands += [(yl - gap - w, py + slide), (yr + gap + w, py + slide)]
            # also directly beside the pad itself (for connectors whose pads sit outside the body, e.g. XT30/J1)
            for gap in (0.3, 0.6, 1.0):
                cands += [(px, py - 1.2 - gap), (px, py + 1.2 + gap), (px - 1.2 - gap, py), (px + 1.2 + gap, py)]
            cands.sort(key=lambda c: math.hypot(c[0] - px, c[1] - py))
            for x, y in cands:
                t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                if pin_ok(tbox(t, 0.05), ref):
                    taken.append(tbox(t, 0.1)); break
            else:
                # wider aligned search; XT30 signal pins sit behind the body -> label may go inside the outline
                ext = []
                for gap in [3.5 + 0.25 * k for k in range(7)]:
                    for slide in (0.0, 0.6, -0.6, 1.2, -1.2):
                        ext += ([(px + slide, yt - gap - h), (px + slide, yb + gap + h)] if horiz else
                                [(yl - gap - w, py + slide), (yr + gap + w, py + slide)])
                for dx in (-1.25, 1.25, -1.45, 1.45, -1.6, 1.6, -2.0, 2.0):
                    for dy in (0.0, -0.6, 0.6):
                        ext.append((px + dx, py + dy))
                ext.sort(key=lambda c: math.hypot(c[0] - px, c[1] - py))
                for x, y in ext:
                    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                    bb = tbox(t, 0.05)
                    inside_ok = ref == "J6" and not any(hit(bb, q) for o, q in silk if o == ref)
                    others_clear = not any(hit(bb, (y[0] + 0.2, y[1] + 0.2, y[2] - 0.2, y[3] - 0.2))
                                           for r, y in raw.items() if r != ref and not r.startswith(("H", "TP")))
                    if (bb[0] >= inner[0] and bb[1] >= inner[1] and bb[2] <= inner[2] and bb[3] <= inner[3]
                            and not any(hit(bb, q) for q in pads + taken + holes) and others_clear
                            and (inside_ok or not hit(bb, raw[ref]))):
                        taken.append(tbox(t, 0.1)); break
                else:
                    t.SetVisible(False); t.SetLayer(pcbnew.F_Fab); t.SetPosition(pcbnew.VECTOR2I(mm(px), mm(py)))
                    missing.append(f"{ref}.{num}")
    if missing:
        print("pin labels not placed:", missing)

    # 2. voltage, function and test-point labels
    for ref, s in VOLT_LABELS.items():
        t = new_text(s); t.SetTextSize(pcbnew.VECTOR2I(mm(1.0), mm(1.0)))
        c = (lambda r: ((r[0] + r[2]) / 2, (r[1] + r[3]) / 2))(yard[ref])
        if not (place_near(t, *c, ref, strict=False) or broad(t, *c, ref)):
            print("label: no spot", s); b.Remove(t)
    for ref, s in FUNC_LABELS.items():
        t = new_text(s)
        r = yard[ref]
        if not (place_near(t, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref) or
                place_near(t, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref, strict=False) or
                broad(t, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref, reach=5.0)):
            print("func label: no spot", ref, s); b.Remove(t)

    # 3. reference designators (test points get their net name instead of TPx)
    fab = []
    for f in sorted(fps.values(), key=lambda f: -((yard[f.GetReference()][2] - yard[f.GetReference()][0]) *
                                                     (yard[f.GetReference()][3] - yard[f.GetReference()][1]))):
        ref = f.GetReference(); rf = f.Reference()
        f.Value().SetVisible(False)
        if ref.startswith("H"):
            rf.SetVisible(False); continue
        if ref.startswith("TP"):
            rf.SetLayer(pcbnew.F_Fab)
            t = new_text(TP_SHORT.get(f.GetValue(), f.GetValue())); r = yard[ref]
            if not (place_near(t, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref) or
                    place_near(t, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref, strict=False) or
                    broad(t, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref, reach=6.0)):
                print("TP label: no spot", ref); b.Remove(t)
            continue
        if ref in FUNC_LABELS or ref in PIN_LABELS:
            rf.SetLayer(pcbnew.F_Fab); continue          # already labelled by function / pin names
        rf.SetLayer(pcbnew.F_SilkS); rf.SetVisible(True)
        rf.SetTextSize(pcbnew.VECTOR2I(mm(TXT), mm(TXT))); rf.SetTextThickness(mm(THK)); rf.SetKeepUpright(True)
        r = yard[ref]
        if not (place_near(rf, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref) or
                place_near(rf, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref, strict=False) or
                broad(rf, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2, ref, reach=3.5, assoc=True)):
            rf.SetLayer(pcbnew.F_Fab); fab.append(ref)
    print("rejections:", WHY)
    b.Save(PCB)
    print("refdes on Fab only (no unambiguous spot):", fab)


def clear_texts():
    b = pcbnew.LoadBoard(PCB)
    n = 0
    for d in list(b.GetDrawings()):
        if isinstance(d, pcbnew.PCB_TEXT) and d.GetLayer() in (pcbnew.F_SilkS, pcbnew.B_SilkS, pcbnew.F_Fab):
            b.Remove(d); n += 1
    b.Save(PCB)
    print("cleared", n, "board silk texts")


if __name__ == "__main__":
    clear_texts() if sys.argv[1:] == ["clear"] else main()
