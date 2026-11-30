"""Autoroute Cereb_v2_Carrier.kicad_pcb with Freerouting (DSN -> SES), keeping In1 GND / In2 V_RAW planes.
Run with KiCad's bundled python. Env FREEROUTING=<jar>, JAVA=<java> (default: java on PATH),
PASSES (default 40), WORK=<scratch dir> (default: <system temp>/cereb-carrier).
"""
import os
import subprocess
import tempfile
import sys

import pcbnew

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PCB = os.path.join(ROOT, "Cereb_v2_Carrier", "Cereb_v2_Carrier.kicad_pcb")
WORK = os.environ.get("WORK", os.path.join(tempfile.gettempdir(), "cereb-carrier"))
os.makedirs(WORK, exist_ok=True)
JAR = os.environ["FREEROUTING"]
JAVA = os.environ.get("JAVA", "java")

# net class widths (mm): (track, clearance, nets)
CLASSES = {
    "HiCurrent": (2.0, 0.3, ["VIN_CONN", "VIN_F", "V_CAN"]),
    "MotorPwr": (1.0, 0.25, ["V_TTL", "V_TTL_F", "V_485", "V_485_F"]),
    "Power": (0.5, 0.2, ["+5V_BUCK", "+5V_MCU", "+3V3", "BUCK_SW", "Q1_G", "V_RAW"]),
}


def mm(v):
    return pcbnew.FromMM(v)


def main():
    board = pcbnew.LoadBoard(PCB)
    ns = board.GetDesignSettings().m_NetSettings
    for name, (w, c, nets) in CLASSES.items():
        nc = pcbnew.NETCLASS(name)
        nc.SetTrackWidth(mm(w)); nc.SetClearance(mm(c)); nc.SetViaDiameter(mm(0.8)); nc.SetViaDrill(mm(0.4))
        ns.SetNetclass(name, nc)
        for n in nets:
            ns.SetNetclassPatternAssignment("/" + n, name)
    board.SynchronizeNetsAndNetClasses(True)
    # inner layers are planes: exported as Specctra "power" layers so freerouting won't route signals there
    board.SetLayerType(pcbnew.In1_Cu, pcbnew.LT_POWER)  # solid GND plane, no routing
    board.SetLayerType(pcbnew.In2_Cu, pcbnew.LT_SIGNAL)  # V_RAW pour; signals allowed, pour flows around

    # remove previous routing and outer-layer pours; keep inner planes for freerouting
    if os.environ.get("KEEP") is None:
        for t in list(board.GetTracks()):
            board.Remove(t)
    zones = [board.GetArea(i) for i in range(board.GetAreaCount())]
    outer = [z for z in zones if z.GetLayer() in (pcbnew.F_Cu, pcbnew.B_Cu)]
    saved = [(z.GetLayer(), z.GetNetname(), [(p.x, p.y) for p in [z.Outline().CVertex(i) for i in range(z.Outline().TotalVertices())]],
              z.GetAssignedPriority(), z.GetPadConnection())
             for z in outer]
    for z in outer:
        board.Remove(z)

    dsn = os.path.join(WORK, "cereb.dsn"); ses = os.path.join(WORK, "cereb.ses")
    assert pcbnew.ExportSpecctraDSN(board, dsn), "DSN export failed"
    # mark In1/In2 as power planes so freerouting keeps signals off them
    txt = open(dsn).read()
    for lyr in ("In1.Cu",):
        i = txt.index(f"(layer {lyr}")
        j = txt.index("(type ", i)
        k = txt.index(")", j)
        txt = txt[:j] + "(type power" + txt[k:]
    # drop the In2 V_RAW plane from the DSN: route V_RAW as a normal net, re-pour In2 afterwards
    i = txt.find("(plane /V_RAW")
    if i >= 0:
        depth, j = 0, i
        while True:
            depth += {"(": 1, ")": -1}.get(txt[j], 0); j += 1
            if depth == 0:
                break
        txt = txt[:i] + txt[j:]
    # layer costs: outer layers cheap, In2 moderate, In1 (GND plane) expensive -> only short escapes
    costs = {"F.Cu": (1.0, 2.0, "horizontal"), "In1.Cu": (40.0, 60.0, "vertical"),
             "In2.Cu": (3.0, 5.0, "horizontal"), "B.Cu": (1.5, 3.0, "vertical")}
    rules = "".join(f"\n      (layer_rule {l} (active on) (preferred_direction {d}) (preferred_direction_trace_costs {a})"
                    f" (against_preferred_direction_trace_costs {b}))" for l, (a, b, d) in costs.items())
    settings = f"\n    (autoroute_settings (via_costs 30)" \
               f"{rules})"
    i = txt.index("(structure"); depth, k = 0, i
    while True:
        depth += {"(": 1, ")": -1}.get(txt[k], 0)
        if depth == 0:
            break
        k += 1
    if os.environ.get("NOCOST") is None:
        txt = txt[:k] + settings + "\n  " + txt[k:]
    open(dsn, "w").write(txt)
    r = subprocess.run([JAVA, "-jar", JAR, "-de", dsn, "-do", ses, "-mp", os.environ.get("PASSES", "40"),
                        "--gui.enabled=false"], capture_output=True, text=True)
    print(r.stdout[-1500:], r.stderr[-800:])
    assert os.path.exists(ses), "no SES produced"
    assert pcbnew.ImportSpecctraSES(board, ses), "SES import failed"

    for layer, net, pts, prio, padconn in saved:
        z = pcbnew.ZONE(board); z.SetLayer(layer); z.SetNet(board.FindNet(net)); z.SetAssignedPriority(prio)
        z.SetPadConnection(padconn)
        z.SetMinThickness(mm(0.2)); z.SetLocalClearance(mm(0.25)); z.SetThermalReliefGap(mm(0.3))
        z.SetThermalReliefSpokeWidth(mm(0.5))
        o = z.Outline(); o.NewOutline()
        for x, y in pts:
            o.Append(x, y)
        board.Add(z)
    board.Save(PCB)
    print("tracks:", len(board.GetTracks()))


if __name__ == "__main__":
    sys.exit(main())
