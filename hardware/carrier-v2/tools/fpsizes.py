import sys, os, pcbnew
sys.path.insert(0, os.path.dirname(__file__)); import design
SYS = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
LOCAL = os.path.join(os.path.dirname(__file__), "..", "..", "lib", "Cereb.pretty")
def load(fpid):
    lib, name = fpid.split(":")
    path = LOCAL if lib == "Cereb" else f"{SYS}/{lib}.pretty"
    return pcbnew.FootprintLoad(path, name)
if __name__ == "__main__":
    for _, ps in design.GROUPS:
        for p in ps:
            if p["ref"].startswith("#"): continue
            fp = load(p["fp"])
            bb = fp.GetCourtyard(pcbnew.F_CrtYd).BBox() if fp.GetCourtyard(pcbnew.F_CrtYd).OutlineCount() else fp.GetBoundingBox(False)
            print(f'{p["ref"]:5s} {bb.GetWidth()/1e6:5.1f} x {bb.GetHeight()/1e6:5.1f}  {"THT" if any(pd.GetAttribute()==pcbnew.PAD_ATTRIB_PTH for pd in fp.Pads()) else "SMD"}  {p["fp"].split(":")[1][:40]}')
