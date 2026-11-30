"""Add bring-up test points TP1..TP11 to the routed board without moving anything else.

Each TP pad must clear parts (courtyards), pads, tracks and vias. TP5 + TP8..TP11 form one 2.54 mm row
(GND, UART_TX, UART_RX, CAN_TX, CAN_RX) placed where the signal pads are closest to their nets.
"""
import math
import os
import sys
import uuid

import pcbnew

sys.path.insert(0, os.path.dirname(__file__))
import gen_pcb as g  # noqa: E402
import stitch  # noqa: E402
from fpsizes import load  # noqa: E402

PCB = os.path.join(g.PRJ, "Cereb_v2_Carrier.kicad_pcb")
FP = "TestPoint:TestPoint_THTPad_D1.5mm_Drill0.7mm"
TP_R = 0.75          # pad radius (mm)
CLR = 0.3            # copper clearance for the new pads
# single TPs: ref, value, net, target (ref, pad) of the copper it should sit next to
SINGLE = [("TP2", "V_RAW", "/V_RAW", ("C1", "1")), ("TP1", "GND", "/GND", ("TP2", "1")),
          ("TP3", "5V_BUCK", "/+5V_BUCK", ("L1", "2")), ("TP4", "5V_MCU", "/+5V_MCU", ("D1", "1")),
          ("TP6", "3V3", "/+3V3", ("C11", "1")), ("TP7", "VSENSE", "/VOLT_SENSE", ("R2", "1")),
          # logic-analyser set: each beside its XIAO pin (a 5-pad row no longer fits between the routed tracks)
          ("TP8", "UART_TX", "/UART_TX", ("MOD1", "7")), ("TP9", "UART_RX", "/UART_RX", ("MOD1", "8")),
          ("TP10", "CAN_TX", "/CAN_TX", ("MOD1", "1")), ("TP11", "CAN_RX", "/CAN_RX", ("MOD1", "2")),
          ("TP5", "GND", "/GND", ("TP8", "1"))]
ROW = []
ROW = [("TP5", "GND", "/GND"), ("TP8", "UART_TX", "/UART_TX"), ("TP9", "UART_RX", "/UART_RX"),
       ("TP10", "CAN_TX", "/CAN_TX"), ("TP11", "CAN_RX", "/CAN_RX")]
PITCH = 2.54


def main():
    b = pcbnew.LoadBoard(PCB)
    fps = {f.GetReference(): f for f in b.GetFootprints()}
    for r in [x[0] for x in SINGLE] + [x[0] for x in ROW]:
        if r in fps:
            b.Remove(fps.pop(r))
    obs = stitch.Obstacles(b)
    rects = [g.rect(f, 0.25) for f in fps.values()]          # board-local mm
    inner = (1.5, 1.5, g.W - 1.5, g.H - 1.5)

    def free(xa, ya, net):               # absolute mm
        xl, yl = xa - g.OX, ya - g.OY
        if not (inner[0] <= xl <= inner[2] and inner[1] <= yl <= inner[3]):
            return False
        box = (xl - 1.0, yl - 1.0, xl + 1.0, yl + 1.0)
        if any(g.overlap(box, r) for r in rects + g.KEEPOUT):
            return False
        return obs.free(xa, ya, TP_R + CLR - stitch.CLR, net)

    def pad_abs(ref, num):
        f = fps[ref]
        p = next(p for p in f.Pads() if p.GetNumber() == num)
        return pcbnew.ToMM(p.GetPosition().x), pcbnew.ToMM(p.GetPosition().y)

    def net_pads(net):
        return [(pcbnew.ToMM(p.GetPosition().x), pcbnew.ToMM(p.GetPosition().y))
                for f in fps.values() for p in f.Pads() if p.GetNetname() == net]

    def make(ref, value, net, xa, ya):
        f = load(FP)
        f.SetReference(ref); f.SetValue(value); f.SetFPIDAsString(FP)
        f.SetPath(pcbnew.KIID_PATH("/" + str(uuid.uuid5(uuid.NAMESPACE_DNS, "sym" + ref))))
        f.SetSheetname("Root"); f.SetSheetfile("Cereb_v2_Carrier.kicad_sch")
        f.SetField("Datasheet", ""); f.SetField("LCSC", ""); f.SetField("MPN", "")
        for k in ("LCSC", "MPN", "Datasheet"):
            f.GetField(k).SetVisible(False)
        f.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(xa), pcbnew.FromMM(ya)))
        for p in f.Pads():
            p.SetNet(b.FindNet(net))
        b.Add(f); fps[ref] = f
        rects.append(g.rect(f, 0.25)); obs.add(xa, ya, TP_R, net)

    for ref, value, net, (tref, tpad) in SINGLE:
        tx, ty = pad_abs(tref, tpad)
        best = None
        for R in (3, 6, 10, 16):
            k = int(R / 0.25)
            for i in range(-k, k + 1):
                for j in range(-k, k + 1):
                    xa, ya = tx + i * 0.25, ty + j * 0.25
                    d = math.hypot(xa - tx, ya - ty)
                    if (best is None or d < best[0]) and free(xa, ya, net):
                        best = (d, xa, ya)
            if best:
                break
        if not best:
            print("NO ROOM", ref); continue
        make(ref, value, net, best[1], best[2])
        print(f"{ref:5s} {value:8s} at ({best[1] - g.OX:5.1f},{best[2] - g.OY:5.1f}) {best[0]:4.1f} mm from {tref}.{tpad}")

    # TP5 + TP8..TP11 row: horizontal or vertical, scored by signal-pad distance to their nets
    targets = [net_pads(n) for _, _, n in ROW]
    best = None
    for horiz in (True, False):
        for i in range(int(4 / 0.25), int((g.W - 4) / 0.25)):
            for j in range(int(4 / 0.25), int((g.H - 4) / 0.25)):
                x0, y0 = g.OX + i * 0.25, g.OY + j * 0.25
                pts = [(x0 + (k * PITCH if horiz else 0), y0 + (0 if horiz else k * PITCH)) for k in range(len(ROW))]
                cost = sum(min(math.hypot(px - qx, py - qy) for qx, qy in targets[k]) for k, (px, py) in enumerate(pts) if k > 0)
                if best is not None and cost >= best[0]:
                    continue
                if all(free(px, py, ROW[k][2]) for k, (px, py) in enumerate(pts)):
                    # row pads must also clear each other's courtyards: spacing 2.54 > 2.0 box, ok
                    best = (cost, pts)
    if not best:
        if ROW: print("NO ROOM for TP row")
    else:
        for (ref, value, net), (xa, ya) in zip(ROW, best[1]):
            make(ref, value, net, xa, ya)
        print("TP row at", [(round(x - g.OX, 1), round(y - g.OY, 1)) for x, y in best[1]], "cost", round(best[0], 1))
    b.Save(PCB)


if __name__ == "__main__":
    main()
