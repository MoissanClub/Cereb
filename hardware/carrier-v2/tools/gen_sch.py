"""Generate Cereb_v2_Carrier.kicad_sch from design.py (label-connected, one block per function)."""
import math
import os
import uuid as _uuid
from sexpdata import dumps

import design
from kilib import get_symbol, pins

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
LOCAL_LIB = os.path.join(ROOT, "lib")
PROJECT = "Cereb_v2_Carrier"
OUT = os.path.join(ROOT, PROJECT, f"{PROJECT}.kicad_sch")
GRID = 1.27
STUB = 2.54
CHAR_W = 1.0  # approx mm per label character at 1.27 font

_ns = _uuid.NAMESPACE_DNS


def uid(key):
    return str(_uuid.uuid5(_ns, key))


ROOT_UUID = uid("root")


def snap(v):
    return round(round(v / GRID) * GRID, 2)


def q(s):
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'


def fmt(v):
    return f"{v:.2f}".rstrip("0").rstrip(".")


def stub_dir(angle):
    """Lib pin angle -> stub direction in *schematic* coords (y down). Pin points from connection toward body."""
    a = math.radians(angle)
    dx, dy = -math.cos(a), -math.sin(a)  # away from body, lib coords (y up)
    return round(dx), round(-dy)


def label_angle(dx, dy):
    return {(1, 0): 0, (-1, 0): 180, (0, -1): 90, (0, 1): 270}[(dx, dy)]


def extent(p, lbl_len):
    x, y, ang = p[0], -p[1], p[2]
    dx, dy = stub_dir(ang)
    reach = STUB + lbl_len
    return x + dx * reach, y + dy * reach


def main():
    lib_syms = {}
    items = []  # text s-expressions
    sym_text = []
    group_x, group_y, row_h = 25.4, 30.48, 0
    SHEET_W = 560

    for title, parts in design.GROUPS:
        # measure block
        layout = []
        cx = 0.0
        blk_h = 0.0
        for part in parts:
            if part["lib"] not in lib_syms:
                lib_syms[part["lib"]] = get_symbol(part["lib"], LOCAL_LIB)
            pp = pins(lib_syms[part["lib"]])
            xs, ys = [0.0], [0.0]
            for num, p in pp.items():
                net = part["pins"].get(num, "NC")
                ll = 0 if net == "NC" else len(net) * CHAR_W + 1.5
                ex, ey = extent(p, ll)
                xs += [p[0], ex]
                ys += [-p[1], ey]
            minx, maxx, miny, maxy = min(xs), max(xs), min(ys), max(ys)
            w = maxx - minx + 12
            layout.append((part, pp, cx - minx, -miny, minx, maxx))
            cx += w
            blk_h = max(blk_h, maxy - miny)
        blk_w = cx
        if group_x + blk_w > SHEET_W and group_x > 25.4:
            group_x = 25.4
            group_y += row_h + 25.4
            row_h = 0
        # block frame + title
        items.append(f'\t(text {q(title)} (exclude_from_sim no) (at {fmt(snap(group_x))} {fmt(snap(group_y - 6))} 0)\n'
                     f'\t\t(effects (font (size 2.54 2.54) (thickness 0.5) bold) (justify left)) (uuid {q(uid("t" + title))}))')
        items.append(f'\t(rectangle (start {fmt(group_x - 5)} {fmt(group_y - 10)}) (end {fmt(group_x + blk_w)} {fmt(group_y + blk_h + 8)})\n'
                     f'\t\t(stroke (width 0.2) (type dash)) (fill (type none)) (uuid {q(uid("r" + title))}))')
        for part, pp, ox, oy, minx, maxx in layout:
            X = snap(group_x + ox)
            Y = snap(group_y + oy)
            ref = part["ref"]
            is_power = ref.startswith("#")
            no_bom = is_power or part["lib"].startswith(("Jumper:Solder", "Mechanical:", "Connector:TestPoint"))
            # pins -> wires/labels
            for num, p in pp.items():
                net = part["pins"].get(num, "NC")
                px, py = round(X + p[0], 2), round(Y - p[1], 2)
                if net == "NC":
                    items.append(f'\t(no_connect (at {fmt(px)} {fmt(py)}) (uuid {q(uid(ref + num + "nc"))}))')
                    continue
                dx, dy = stub_dir(p[2])
                ex, ey = round(px + dx * STUB, 2), round(py + dy * STUB, 2)
                items.append(f'\t(wire (pts (xy {fmt(px)} {fmt(py)}) (xy {fmt(ex)} {fmt(ey)}))\n'
                             f'\t\t(stroke (width 0) (type default)) (uuid {q(uid(ref + num + "w"))}))')
                ang = label_angle(dx, dy)
                just = "left" if ang in (0, 90) else "right"
                items.append(f'\t(label {q(net)} (at {fmt(ex)} {fmt(ey)} {ang}) (fields_autoplaced yes)\n'
                             f'\t\t(effects (font (size 1.27 1.27)) (justify {just} bottom)) (uuid {q(uid(ref + num + "l"))}))')
            # symbol instance
            props = [("Reference", ref), ("Value", part["value"]), ("Footprint", part["fp"]), ("Datasheet", "~")]
            if not is_power:
                props += [("LCSC", design.LCSC.get(ref, "")), ("MPN", design.MPN.get(ref, ""))]
            px_ = snap(X + maxx + 1.27) if maxx > 1 else snap(X + 2.54)
            ptxt = ""
            for i, (k, v) in enumerate(props):
                hide = "" if k in ("Reference", "Value") and not (is_power and k == "Reference") else " (hide yes)"
                yy = snap(Y - 1.27 + i * 2.54) if i < 2 else Y
                ptxt += (f'\t\t(property {q(k)} {q(v)} (at {fmt(px_)} {fmt(yy)} 0)\n'
                         f'\t\t\t(effects (font (size 1.27 1.27)) (justify left){hide}))\n')
            pintxt = "".join(f'\t\t(pin {q(n)} (uuid {q(uid(ref + "pin" + n))}))\n' for n in pp)
            dnp = "yes" if part.get("dnp") else "no"
            sym_text.append(
                f'\t(symbol (lib_id {q(part["lib"])}) (at {fmt(X)} {fmt(Y)} 0) (unit 1)\n'
                f'\t\t(exclude_from_sim no) (in_bom {"no" if no_bom else "yes"}) (on_board {"no" if is_power else "yes"}) (dnp {dnp})\n'
                f'\t\t(uuid {q(uid("sym" + ref))})\n{ptxt}{pintxt}'
                f'\t\t(instances (project {q(PROJECT)} (path {q("/" + ROOT_UUID)} (reference {q(ref)}) (unit 1))))\n\t)')
        group_x += blk_w + 20
        row_h = max(row_h, blk_h)

    libtxt = "\n".join("\t\t" + dumps(s) for s in lib_syms.values())
    notes = (
        "Cereb v2 carrier — Rev B. Single interface active at a time: TTL (U1) and RS-485 (U2) share UART_TX/UART_RX.\\n"
        "Firmware: enable only one receiver (TTL_RXEN high OR RS485_RE_N low). Defaults at boot: all drivers/receivers off.\\n"
        "GPIO8 (STATUS_LED, active-low) and GPIO9 (PAIR_BTN) are strapping pins. VOLT_SENSE: V_RAW = V_ADC x 22.28.\\n"
        "JP1/JP2: fit shunt only if motor rating >= V_RAW. JP6/JP7: CAN H/L swap (default 1-2 = straight).")
    items.append(f'\t(text "{notes}" (exclude_from_sim no) (at 25.4 {fmt(snap(group_y + row_h + 25))} 0)\n'
                 f'\t\t(effects (font (size 1.8 1.8)) (justify left)) (uuid {q(uid("notes"))}))')

    sheet_h = group_y + row_h + 50
    paper = "A1" if sheet_h > 420 else "A2"
    out = (f'(kicad_sch\n\t(version 20231120)\n\t(generator "eeschema")\n\t(generator_version "8.0")\n'
           f'\t(uuid {q(ROOT_UUID)})\n\t(paper {q(paper)})\n'
           f'\t(title_block (title "Cereb v2 Carrier") (date "2026-10-14") (rev "B") (company "Project Cereb"))\n'
           f'\t(lib_symbols\n{libtxt}\n\t)\n' + "\n".join(items) + "\n" + "\n".join(sym_text) +
           f'\n\t(sheet_instances (path "/" (page "1")))\n)\n')
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w") as f:
        f.write(out)
    print("wrote", OUT, "paper", paper, "height", round(sheet_h))


if __name__ == "__main__":
    main()
