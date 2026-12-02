"""Footprint loader for the v3 tools (Cereb, Espressif and KiCad libraries); run alone to list sizes."""
import os
import sys

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
import design  # noqa: E402

SYS = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
LIB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "lib")


def load(fpid):
    lib, name = fpid.split(":")
    path = os.path.join(LIB, f"{lib}.pretty") if lib in ("Cereb", "Espressif") else f"{SYS}/{lib}.pretty"
    return pcbnew.FootprintLoad(path, name)


if __name__ == "__main__":
    for _, ps in design.GROUPS:
        for p in ps:
            if p["ref"].startswith("#"):
                continue
            fp = load(p["fp"])
            cy = fp.GetCourtyard(pcbnew.F_CrtYd)
            bb = cy.BBox() if cy.OutlineCount() else fp.GetBoundingBox(False)
            tht = any(pd.GetAttribute() == pcbnew.PAD_ATTRIB_PTH for pd in fp.Pads())
            print(f'{p["ref"]:5s} {bb.GetWidth()/1e6:5.1f} x {bb.GetHeight()/1e6:5.1f}  {"THT" if tht else "SMD"}  '
                  f'{p["fp"].split(":")[1][:50]}')
