"""JLCPCB assembly files (SMT only; through-hole parts are hand-soldered).

Writes fab/Cereb_v2_Carrier_BOM_JLC.csv  (Comment, Designator, Footprint, LCSC Part #)
       fab/Cereb_v2_Carrier_CPL_JLC.csv  (Designator, Mid X, Mid Y, Layer, Rotation)
Excluded: through-hole footprints, DNP parts, solder jumpers (copper only), test points, mounting holes, XIAO.
"""
import csv
import os
import sys

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
import design  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PCB = os.path.join(ROOT, "Cereb_v2_Carrier", "Cereb_v2_Carrier.kicad_pcb")
OUT = os.path.join(ROOT, "Cereb_v2_Carrier", "fab")

DNP = {p["ref"] for _, ps in design.GROUPS for p in ps if p.get("dnp")}
NOT_ASSEMBLED_PREFIX = ("TP", "H", "MOD")
SOLDER_JUMPERS = {p["ref"] for _, ps in design.GROUPS for p in ps if p["lib"].startswith("Jumper:Solder")}


def is_tht(fp):
    return bool(fp.GetAttributes() & pcbnew.FP_THROUGH_HOLE)


def main():
    b = pcbnew.LoadBoard(PCB)
    origin = b.GetDesignSettings().GetAuxOrigin()
    rows, skipped = [], []
    for fp in sorted(b.GetFootprints(), key=lambda f: f.GetReference()):
        ref = fp.GetReference()
        why = ("through-hole (hand-solder)" if is_tht(fp) else "DNP" if ref in DNP or fp.IsDNP() else
               "solder jumper (copper only)" if ref in SOLDER_JUMPERS else
               "not assembled" if ref.startswith(NOT_ASSEMBLED_PREFIX) else None)
        if why:
            skipped.append((ref, why)); continue
        lcsc = fp.GetFieldText("LCSC") if fp.HasField("LCSC") else ""
        pos = fp.GetPosition()
        rows.append(dict(ref=ref, value=fp.GetValue(), fp=fp.GetFPID().GetLibItemName().wx_str(), lcsc=lcsc,
                         x=pcbnew.ToMM(pos.x - origin.x), y=-pcbnew.ToMM(pos.y - origin.y),
                         rot=fp.GetOrientationDegrees() % 360, side="Top" if fp.GetLayer() == pcbnew.F_Cu else "Bottom"))
    # BOM grouped by LCSC part (JLC rejects two lines matched to the same part); value taken from the first ref
    by = {}
    for r in rows:
        by.setdefault(r["lcsc"] or (r["value"], r["fp"]), []).append(r)
    groups = {(rs[0]["value"].replace(" 1%", ""), rs[0]["fp"], rs[0]["lcsc"]): [x["ref"] for x in rs] for rs in by.values()}
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, "Cereb_v2_Carrier_BOM_JLC.csv"), "w", newline="") as f:
        w = csv.writer(f); w.writerow(["Comment", "Designator", "Footprint", "LCSC Part #"])
        for (val, fpn, lcsc), refs in sorted(groups.items(), key=lambda kv: kv[1][0]):
            w.writerow([val, ",".join(sorted(refs, key=lambda s: (s.rstrip("0123456789"), int("0" + s.lstrip("ABCDEFGHIJKLMNOPQRSTUVWXYZ"))))), fpn, lcsc])
    with open(os.path.join(OUT, "Cereb_v2_Carrier_CPL_JLC.csv"), "w", newline="") as f:
        w = csv.writer(f); w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
        for r in rows:
            w.writerow([r["ref"], f'{r["x"]:.3f}mm', f'{r["y"]:.3f}mm', r["side"], f'{r["rot"]:.1f}'])
    missing = [r["ref"] for r in rows if not r["lcsc"]]
    print(f"SMT parts placed by JLC: {len(rows)} in {len(groups)} BOM lines; missing LCSC: {missing}")
    print("not in assembly files:", skipped)


if __name__ == "__main__":
    main()
