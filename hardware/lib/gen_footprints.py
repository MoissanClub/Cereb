#!/usr/bin/env python3
"""Draw Cereb's own footprints for the TS-1187A switch and the XT30PW(2+2)-M connector.

Usage: python3 hardware/lib/gen_footprints.py [BOARD.kicad_pcb ...]

Writes lib/Cereb.pretty/SW_TS-1187A_5.1x5.1mm.kicad_mod and CONN-TH_4P-XT30PW-M.kicad_mod.
With boards given, it also replaces those footprints' drawings (silkscreen, fab, courtyard) in
each board, keeping their pads, nets, properties and placement.

Drawn here from the parts' dimensions, replacing the EasyEDA imports (2026-11-10). The pads keep
the positions, sizes and drills of the imports, which the carrier v2 boards were built and tested
with:
- TS-1187A-B-A-B (LCSC C318884): 5.1 x 5.1 mm body, 1.5 mm high; four gull-wing leads, 6.5 mm
  span, rows 3.7 mm apart. Pads 1 and 2 are the switch's diagonal pair; the other two are
  mechanical only.
- Amass XT30PW(2+2)-M (LCSC C19268030), right angle: 14.0 x 8.8 mm body with a latch tab each
  side; two power pins (1.9 mm drills, 5.08 mm apart) and two signal pins (0.91 mm drills, 2 mm
  apart). The body front is at y = +10.03 mm (the mating side).
"""
import os
import re
import sys
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
LIB = os.path.join(HERE, "Cereb.pretty")
SILK_W, FAB_W, CRT_W = 0.12, 0.10, 0.05

def num(v):
    """A number as KiCad writes it: up to 6 decimals, no trailing zeros (1.900022 stays exact)."""
    t = f"{v:.6f}".rstrip("0").rstrip(".")
    return "0" if t in ("-0", "") else t


# ---- shapes: (kind, layer, coords, width); coordinates in mm, footprint frame


def rect(layer, x0, y0, x1, y1, w):
    return [("line", layer, (x0, y0, x1, y0), w), ("line", layer, (x1, y0, x1, y1), w),
            ("line", layer, (x1, y1, x0, y1), w), ("line", layer, (x0, y1, x0, y0), w)]


def line(layer, x0, y0, x1, y1, w):
    return [("line", layer, (x0, y0, x1, y1), w)]


def dot(layer, x, y, r):
    return [("dot", layer, (x, y, r), 0)]


def switch():
    b = 2.55       # half body
    s = b + 0.10   # silk outside the body
    g = []
    g += rect("F.Fab", -b, -b, b, b, FAB_W)
    for sx in (-1, 1):  # leads, body to pad
        for sy in (-1, 1):
            g += rect("F.Fab", sx * b, sy * 1.85 - 0.3, sx * 3.25, sy * 1.85 + 0.3, FAB_W)
    g += line("F.Fab", -b, -1.55, -1.55, -b, FAB_W)  # pin 1 corner
    g += line("F.SilkS", -s, -s, s, -s, SILK_W)  # top and bottom run between the pad rows
    g += line("F.SilkS", -s, s, s, s, SILK_W)
    g += line("F.SilkS", -s, -1.2, -s, 1.2, SILK_W)
    g += line("F.SilkS", s, -1.2, s, 1.2, SILK_W)
    g += dot("F.SilkS", -3.0, -2.75, 0.12)  # pin 1
    g += rect("F.CrtYd", -3.75, -2.9, 3.75, 2.9, CRT_W)
    return g


def xt30():
    x0, x1, y0, y1 = -7.16, 6.84, 1.23, 10.03  # body
    t0, t1 = 7.42, 9.16                         # latch tabs, y
    g = []
    g += rect("F.Fab", x0, y0, x1, y1, FAB_W)
    g += rect("F.Fab", -8.10, t0, x0, t1, FAB_W)
    g += rect("F.Fab", x1, t0, 7.78, t1, FAB_W)
    o = 0.10
    sx0, sx1, sy0 = x0 - o, x1 + o, y0 - o
    # silk: rear edge (broken around pad 4) and the sides up to the latch tabs; the front with
    # the tabs is often past the board edge (carrier v2: edge at y = +8.0), so it stays fab only
    sy1 = t0 - 0.12
    g += line("F.SilkS", sx0, sy0, 3.45, sy0, SILK_W)
    g += line("F.SilkS", 5.49, sy0, sx1, sy0, SILK_W)
    g += line("F.SilkS", sx0, sy0, sx0, sy1, SILK_W)
    g += line("F.SilkS", sx1, sy0, sx1, sy1, SILK_W)
    g += dot("F.SilkS", -4.47, -3.45, 0.15)  # pin 1 (V+), above its pad
    # courtyard 0.25 mm around the body, the tabs and the pads (tight: carrier v2 places a
    # mounting hole, F4, JP6 and JP7 close by)
    c = 0.25
    pts = [
        (-6.12, -3.27), (2.26, -3.27), (2.26, -1.39), (5.48, -1.39), (5.48, y0 - c),
        (x1 + c, y0 - c), (x1 + c, t0 - c), (7.78 + c, t0 - c), (7.78 + c, t1 + c),
        (x1 + c, t1 + c), (x1 + c, y1 + c), (x0 - c, y1 + c), (x0 - c, t1 + c),
        (-8.10 - c, t1 + c), (-8.10 - c, t0 - c), (x0 - c, t0 - c), (x0 - c, y0 - c),
        (-6.12, y0 - c)]
    g += [("line", "F.CrtYd", pts[i] + pts[(i + 1) % len(pts)], CRT_W) for i in range(len(pts))]
    return g


SW_PADS = [  # (number, x, y): SMD 1.0 x 0.75 mm
    ("1", -3.0, -1.85), ("", 3.0, -1.85), ("", -3.0, 1.85), ("2", 3.0, 1.85)]
XT_PADS = [  # (number, x, y, size, drill)
    ("1", -4.47, -1.62, 2.8, 1.900022), ("2", 0.61, -1.62, 2.8, 1.900022),
    ("3", 4.47, -0.38, 1.524, 0.9144), ("4", 4.47, 1.62, 1.524, 0.9144)]

FOOTPRINTS = {
    "SW_TS-1187A_5.1x5.1mm": dict(
        descr="Tactile switch TS-1187A-B-A-B, 5.1 x 5.1 mm SMD; pads 1 and 2 are the switch",
        lcsc="C318884", attr="smd", text_y=3.6, value_y=-3.6, graphics=switch,
        pads=[f'(pad "{n}" smd rect (at {num(x)} {num(y)}) (size 1 0.75) (layers "F.Cu" "F.Mask" "F.Paste"))'
              for n, x, y in SW_PADS]),
    "CONN-TH_4P-XT30PW-M": dict(
        descr="Amass XT30PW(2+2)-M right angle: 1 power +, 2 power -, 3 and 4 signal",
        lcsc="C19268030", attr="through_hole", text_y=-4.2, value_y=11.3, graphics=xt30,
        pads=[f'(pad "{n}" thru_hole circle (at {num(x)} {num(y)}) (size {num(s)} {num(s)}) (drill {num(d)}) '
              f'(layers "*.Cu" "*.Mask") (remove_unused_layers no))' for n, x, y, s, d in XT_PADS]),
}


def uid(*parts):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "cereb-fp:" + ":".join(map(str, parts))))


def sexpr(name, item, i, angle=0):
    kind, layer, c, w = item
    u = uid(name, i)
    if kind == "line":
        return (f'(fp_line (start {num(c[0])} {num(c[1])}) (end {num(c[2])} {num(c[3])}) '
                f'(stroke (width {num(w)}) (type solid)) (layer "{layer}") (uuid "{u}"))')
    x, y, r = c
    return (f'(fp_circle (center {num(x)} {num(y)}) (end {num(x + r)} {num(y)}) (stroke (width 0) (type solid)) '
            f'(fill yes) (layer "{layer}") (uuid "{u}"))')


def ref_text(name, angle=0):
    return (f'(fp_text user "${{REFERENCE}}" (at 0 {num(4.5 if "XT30" in name else 0)} {num(angle)}) '
            f'(layer "F.Fab") (uuid "{uid(name, "ref")}") (effects (font (size 1 1) (thickness 0.15))))')


def prop(key, value, at, layer, hide, i, name):
    h = " (hide yes)" if hide else ""
    return (f'(property "{key}" "{value}" (at 0 {num(at)} 0) (layer "{layer}"){h} '
            f'(uuid "{uid(name, "prop", i)}") (effects (font (size 1 1) (thickness 0.15))))')


def write_library():
    for name, fp in FOOTPRINTS.items():
        g = fp["graphics"]()
        parts = [f'(footprint "{name}"', '(version 20260206)', '(generator "cereb_gen_footprints")',
                 '(layer "F.Cu")',
                 prop("Reference", "REF**", fp["text_y"], "F.SilkS", False, 0, name),
                 prop("Value", name, fp["value_y"], "F.Fab", False, 1, name),
                 prop("Datasheet", "", 0, "F.Fab", True, 2, name),
                 prop("Description", "", 0, "F.Fab", True, 3, name),
                 prop("LCSC Part", fp["lcsc"], 0, "F.Fab", True, 4, name),
                 f'(attr {fp["attr"]})']
        parts += [sexpr(name, item, i) for i, item in enumerate(g)]
        parts.append(ref_text(name))
        parts += fp["pads"]
        parts.append('(embedded_fonts no))')
        path = os.path.join(LIB, name + ".kicad_mod")
        with open(path, "w") as f:
            f.write("\n\t".join(parts) + "\n")
        print("wrote", os.path.relpath(path))


def block_end(s, i):
    depth = 0
    for j in range(i, len(s)):
        if s[j] == "(":
            depth += 1
        elif s[j] == ")":
            depth -= 1
            if depth == 0:
                return j + 1
    raise ValueError("unbalanced")


GRAPHIC = re.compile(r'\((fp_line|fp_circle|fp_arc|fp_rect|fp_poly|fp_text\s+user)\s')


def update_board(path):
    s = open(path).read()
    for name, fp in FOOTPRINTS.items():
        start = s.find(f'(footprint "Cereb:{name}"')
        if start < 0:
            continue
        end = block_end(s, start)
        body = s[start:end]
        rot = re.search(r'\n\t\t\(at [-\d.]+ [-\d.]+(?: ([-\d.]+))?\)', body)
        angle = float(rot.group(1)) if rot and rot.group(1) else 0.0
        # drop every old drawing, keep properties, pads and the rest
        out, i = [], 0
        for m in GRAPHIC.finditer(body):
            if m.start() < i:
                continue
            k = m.start()
            while body[k - 1] in "\t":
                k -= 1
            out.append(body[i:k])
            i = block_end(body, m.start())
            while i < len(body) and body[i] == "\n":
                i += 1
        out.append(body[i:])
        body = "".join(out)
        ind = "\t\t"
        new = [sexpr(name, item, ("brd", n)) for n, item in enumerate(fp["graphics"]())]
        new.append(ref_text(name, (angle + 360) % 360 if angle else 0))
        ins = "".join(ind + x + "\n" for x in new)
        pad = body.find("\n\t\t(pad ")
        body = body[:pad + 1] + ins + body[pad + 1:]
        s = s[:start] + body + s[end:]
        print(f"updated {name} in {os.path.relpath(path)}")
    with open(path, "w") as f:
        f.write(s)


if __name__ == "__main__":
    write_library()
    for b in sys.argv[1:]:
        update_board(b)
