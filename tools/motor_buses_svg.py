#!/usr/bin/env python3
"""Draw docs/images/motor-buses.svg (README): the three motor buses, their motors and robots.

    python3 tools/motor_buses_svg.py [OUT.svg]

The robot list comes from a survey of robots on TTL, RS-485 and CAN (2026-10). Outlined chips are
robots with large communities; dashed ones need CAN FD (carrier v3, planned)."""
import sys
from xml.sax.saxutils import escape

W, H = 1200, 850
FONT = "-apple-system, BlinkMacSystemFont, 'Segoe UI', Helvetica, Arial, sans-serif"
INK, MUTED, LINE, CARD = "#1f2328", "#59636e", "#d1d9e0", "#ffffff"

COLS = [
    dict(
        name="TTL", sub="one-wire, half duplex", rate="1 Mbps typical, up to 4 Mbps",
        color="#0969da", tint="#ddf4ff",
        motors=["Feetech STS / SCS", "Dynamixel X -T, XL330, AX", "Waveshare ST"],
        big=["SO-101", "LeKiwi", "XLeRobot", "ALOHA", "TurtleBot3", "Open Duck Mini",
             "Reachy Mini", "OpenManipulator-X"],
        small=["Koch", "GELLO", "LEAP Hand", "Amazing Hand", "RoArm", "Bioloid"],
        tested="Tested with Cereb: SO-101, LEAP Hand",
    ),
    dict(
        name="RS-485", sub="differential, half duplex", rate="1 to 10 Mbps",
        color="#8250df", tint="#fbefff",
        motors=["Dynamixel X -R, P, Y", "Unitree GO-M8010, A1", "Feetech SMS"],
        big=["ROBOTIS OP3", "Unitree-motor quadrupeds"],
        small=["OpenMANIPULATOR-P / Y", "RH-P12-RN gripper", "Dynamixel -R builds"],
        tested="Tested with Cereb: board to board",
    ),
    dict(
        name="CAN", sub="classic CAN 2.0, CAN FD on v3", rate="1 Mbit/s; FD up to 5 Mbit/s",
        color="#1a7f37", tint="#dafbe1",
        motors=["DaMiao", "RobStride", "Xiaomi CyberGear", "CubeMars AK", "MyActuator RMD"],
        fd_motors=["mjbots moteus (FD only)"],
        big=["AgileX PiPER", "OpenArm", "Mini Cheetah clones", "Dummy Robot"],
        small=["Seeed reBot", "ARX X5 / L5", "Berkeley Humanoid Lite", "Stanford Pupper",
               "CyberGear hexapods"],
        fd=["OpenArm on CAN FD", "mjbots robots"],
        tested="Tested with Cereb: AgileX PiPER",
    ),
]

out = []
def add(s): out.append(s)
def text(x, y, s, size=14, weight=400, fill=INK, anchor="start"):
    add(f'<text x="{x}" y="{y}" font-size="{size}" font-weight="{weight}" fill="{fill}" '
        f'text-anchor="{anchor}">{escape(s)}</text>')

def chip_w(s, size, bold):  # rough text width for the system sans at this size
    narrow = sum(c in "il1|.,' -/()It" for c in s)
    wide = sum(c in "MWmw" for c in s) + sum(c.isupper() for c in s) * 0.3
    k = 0.60 if bold else 0.56
    return int((len(s) - narrow) * size * k + narrow * size * 0.32 + wide * size * 0.15) + 22

add(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" '
    f'font-family="{FONT}">')
add(f'<rect x="0.5" y="0.5" width="{W-1}" height="{H-1}" rx="16" fill="{CARD}" stroke="{LINE}"/>')
text(40, 58, "Three motor buses run most robot arms, hands and legs", 28, 700)
text(40, 90, "Smart servos and actuators in hobby and research robots talk TTL, RS-485 or CAN. "
     "One Cereb carrier has all three.", 16, 400, MUTED)

M, GAP, TOP = 40, 24, 120
CW = (W - 2 * M - 2 * GAP) / 3
CH = 560
for i, c in enumerate(COLS):
    x = M + i * (CW + GAP)
    add(f'<rect x="{x}" y="{TOP}" width="{CW}" height="{CH}" rx="12" fill="{CARD}" '
        f'stroke="{LINE}"/>')
    add(f'<path d="M{x} {TOP+12} a12 12 0 0 1 12 -12 h{CW-24} a12 12 0 0 1 12 12 v68 h{-CW} z" '
        f'fill="{c["color"]}"/>')
    text(x + 20, TOP + 42, c["name"], 26, 700, "#ffffff")
    text(x + CW - 20, TOP + 36, c["sub"], 13, 500, "#ffffff", "end")
    text(x + CW - 20, TOP + 56, c["rate"], 13, 400, "#ffffff", "end")

    y = TOP + 112
    text(x + 20, y, "MOTORS", 12, 700, MUTED)
    y += 24
    for m in c["motors"]:
        add(f'<circle cx="{x+26}" cy="{y-5}" r="3.5" fill="{c["color"]}"/>')
        text(x + 38, y, m, 15, 500)
        y += 24
    for m in c.get("fd_motors", []):
        add(f'<circle cx="{x+26}" cy="{y-5}" r="3.5" fill="none" stroke="{c["color"]}" '
            f'stroke-dasharray="2 2"/>')
        text(x + 38, y, m, 15, 500, MUTED)
        y += 24

    y = TOP + 284
    text(x + 20, y, "ROBOTS", 12, 700, MUTED)
    y += 14
    cx = x + 20
    for big, items in ((True, c["big"]), (False, c["small"]), (None, c.get("fd", []))):
        for s in items:
            size = 14
            w = chip_w(s, size, bool(big))
            if cx + w > x + CW - 20:
                cx, y = x + 20, y + 36
            if big is None:
                add(f'<rect x="{cx}" y="{y}" width="{w}" height="28" rx="14" fill="none" '
                    f'stroke="{c["color"]}" stroke-dasharray="4 3"/>')
                text(cx + w / 2, y + 19, s, size, 400, MUTED, "middle")
            elif big:
                add(f'<rect x="{cx}" y="{y}" width="{w}" height="28" rx="14" fill="{c["tint"]}" '
                    f'stroke="{c["color"]}"/>')
                text(cx + w / 2, y + 19, s, size, 600, INK, "middle")
            else:
                add(f'<rect x="{cx}" y="{y}" width="{w}" height="28" rx="14" fill="#f6f8fa" '
                    f'stroke="{LINE}"/>')
                text(cx + w / 2, y + 19, s, size, 400, INK, "middle")
            cx += w + 8

    text(x + 20, TOP + CH - 20, "✓ " + c["tested"], 13, 500, c["color"])

# Cereb bar across the three columns
by = TOP + CH + 22
for i, c in enumerate(COLS):
    xm = M + i * (CW + GAP) + CW / 2
    add(f'<line x1="{xm}" y1="{TOP+CH}" x2="{xm}" y2="{by}" stroke="{c["color"]}" '
        f'stroke-width="3"/>')
add(f'<rect x="{M}" y="{by}" width="{W-2*M}" height="56" rx="12" fill="{INK}"/>')
text(M + 24, by + 35, "Cereb carrier", 20, 700, "#ffffff")
text(M + 185, by + 35, "TTL  ·  RS-485  ·  CAN on v2;  CAN FD on v3 (planned)", 16, 500, "#ffffff")
text(W - M - 24, by + 35, "wired, wireless or paired", 16, 400, "#c9d1d9", "end")

# Footer: legend and what's not covered
fy = by + 92
add(f'<rect x="{M}" y="{fy-14}" width="26" height="18" rx="9" fill="#ddf4ff" stroke="#0969da"/>')
text(M + 34, fy, "Outlined: large communities (thousands of builders or units sold)", 13, 400, MUTED)
add(f'<rect x="{M+450}" y="{fy-14}" width="26" height="18" rx="9" fill="none" stroke="#1a7f37" stroke-dasharray="4 3"/>')
text(M + 484, fy, "Dashed: needs CAN FD (v3)", 13, 400, MUTED)
text(W - M, fy, "Not covered: EtherCAT, step/dir steppers, PWM servos", 13, 400,
     MUTED, "end")
add("</svg>")

open(sys.argv[1] if len(sys.argv) > 1 else "docs/images/motor-buses.svg", "w").write("\n".join(out) + "\n")
