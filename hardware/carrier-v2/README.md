# Cereb v2 Carrier

Universal robot-motor bridge: a 66 × 50 mm, 4-layer carrier board for a **Seeed XIAO ESP32-C3** (or a XIAO ESP32-C5).
- **Motor buses:** 3-pin half-duplex TTL (Dynamixel / Feetech), RS-485 (Dynamixel -R) and CAN (DaMiao / RobStride XT30 2+2).
- **Power:** 6–48 V input, 5 V synchronous buck, reverse-polarity and TVS protection, and fused, jumper-enabled motor power per bus.
- **Mounting:** four M3 corner holes. The two on the motor-connector end match the Waveshare SO-101 mounting plate (37 mm pitch).

The full specification, design decisions and bring-up watch items are in **[`spec.md`](spec.md)** (Rev B).

## Layout

Paths are relative to this folder (`hardware/carrier-v2/`) unless noted.

| Path | Contents |
|---|---|
| `Cereb_v2_Carrier/Cereb_v2_Carrier.kicad_pro` | KiCad project (net classes, design rules) |
| `Cereb_v2_Carrier/Cereb_v2_Carrier.kicad_sch` | Schematic |
| `Cereb_v2_Carrier/Cereb_v2_Carrier.kicad_pcb` | Board: placement, routing, pours, silkscreen. **This is the source of truth for the layout.** |
| `Cereb_v2_Carrier/{sym,fp}-lib-table` | Point KiCad at the shared `hardware/lib/` (`${KIPRJMOD}/../../lib`) |
| `../lib/Cereb.kicad_sym` | Project symbols: XIAO ESP32-C3, 74AHC126, P-FET (G/D/S) |
| `../lib/Cereb.pretty/` | Project footprints: XIAO hybrid THT/castellated (from Seeed OPL); XT30PW(2+2)-M and TS-1187A switch, drawn by `../lib/gen_footprints.py` |
| `tools/` | Generator, routing and fabrication scripts (see below) |
| [`spec.md`](spec.md) | Specification (Rev B) |
| [`../placement.md`](../placement.md) | Placement and silkscreen rules used when laying out this board |

Not tracked (see `.gitignore`):
- KiCad local state and history (`*.kicad_prl`, `.history/`, lock files);
- local snapshots (`Cereb_v2_Carrier/backups/`);
- generated fab outputs (`Cereb_v2_Carrier/fab/`).

## Requirements

- **[KiCad](https://www.kicad.org) 10** (tested with 10.0.4): `kicad-cli` and KiCad's bundled Python (`pcbnew` API).
- `sexpdata` installed in KiCad's Python *and* your system Python:
  `/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 -m pip install sexpdata`
- Routing scripts only: **Java** (e.g. `brew install openjdk`) and the
  [Freerouting 2.5.0](https://github.com/freerouting/freerouting/releases) jar, passed via
  `FREEROUTING=/path/to/freerouting.jar`.
- Footprint import only: `easyeda2kicad` (`pip install easyeda2kicad`).

## Producing fabrication files ([JLCPCB](https://jlcpcb.com))

Save and **close the board in KiCad**, then run:

```sh
tools/make_fab.sh
```

It runs KiCad from `/Applications/KiCad/KiCad.app` (macOS); set `KICAD_APP` if it is elsewhere.

The script:
1. refills the zones;
2. runs DRC with schematic parity, and stops on any error;
3. writes these files to `Cereb_v2_Carrier/fab/` (generated, not committed):

| File | Upload to JLC as |
|---|---|
| `Cereb_v2_Carrier_gerbers_JLC.zip` | "Add Gerber file". Upload the whole zip: 4 copper layers, both masks and silkscreens, front paste, outline, PTH + NPTH drill |
| `Cereb_v2_Carrier_BOM_JLC.csv` | Assembly BOM (SMT parts only, one line per LCSC part) |
| `Cereb_v2_Carrier_CPL_JLC.csv` | Assembly pick-and-place (top side) |

**JLC order settings:**
- **Board:** 4 layers, FR-4, 1.6 mm, 1 oz outer / 0.5 oz inner.
- **Vias:** covering **Plugged** (there are vias in U4's exposed pad); min via hole **0.3 mm / (0.4/0.45 mm)**.
- **Finish:** ENIG recommended (0.65 mm TSSOP and 0402 parts).
- **Assembly:** **top side only**.

**Hand-soldered (not in the assembly files):** J1–J6, JP1/JP2 (with 2.54 mm shunts), C1 (470 µF polymer, through-hole) and the XIAO module.
**Not fitted:** R21/R22 (RS-485 bias resistors, DNP), the JP4–JP7 solder jumpers (copper only), the test points and the mounting holes.

**Before paying:** check part rotations in JLC's placement preview. Pin 1 on U1–U4 and on the SOT-23s; polarity on D1, D2, TVS1, DZ1 and Q1.

## Editing workflow

- **Layout:** edit `Cereb_v2_Carrier.kicad_pcb` directly in KiCad. Keep tracks off **In1** (the solid GND plane); In2 is the V_RAW pour.
- **Schematic:** `tools/gen_sch.py` generates the schematic from `tools/design.py`, which defines parts, nets, footprints and LCSC codes. Edit `design.py`, run `python3 tools/gen_sch.py`, then in KiCad use **PCB Editor → Update PCB from Schematic (F8)**. This brings in changes without moving your placement.
  - If you edit the schematic in KiCad instead, `design.py` goes stale. Pick one source and stick with it.
- **Do not run `tools/gen_pcb.py` on a hand-edited board.** It re-creates the placement from scratch and overwrites the layout.

## Scripts in `tools/`

| Script | Purpose |
|---|---|
| `design.py` | Netlist definition: parts, pins → nets, footprints, LCSC codes |
| `gen_sch.py`, `kilib.py` | Generate the schematic (the symbol library: `../../lib/gen_symbols.py`) |
| `gen_pcb.py`, `fpsizes.py` | Initial net-aware block placement (**overwrites the layout**) |
| `replace_blocks.py` | Re-place selected blocks on an existing board, keeping everything else locked |
| `route.py`, `run_route.sh` | Freerouting autoroute flow (In1 kept as a solid GND plane) |
| `fixups.py`, `in2_to_bottom.py`, `stitch.py` | Post-route: hand tracks, clearing In2, power pours, via arrays, GND stitching |
| `finish.py` | Post-route: high-current pours (F.Cu + B.Cu) with via stitching near SMD power pads; silkscreen tidy |
| `add_tps.py` | Add the bring-up test points TP1–TP11 |
| `silk.py`, `silk2.py` | Silkscreen placers (`silk2.py clear`, then `silk2.py`) |
| `swap_u4_fp.py` | One-off: U4 to the footprint without thermal vias, plus 0.3 mm exposed-pad vias |
| `fill_zones.py` | Refill all copper zones and save |
| `jlc_assembly.py` | JLC BOM + CPL (SMT only) |
| `make_fab.sh` | Complete fabrication package (above) |

## Bring-up notes

- **Test points** (TP1–TP11, labelled by net):
  - power: GND ×2, VRAW, 5VB (buck output), 5V (XIAO input), 3V3, VS (battery sense);
  - signals: TX/RX (UART), CTX/CRX (CAN).
- **Firmware rules:** see spec §3.1.
  - Enable only one UART receiver (TTL or RS-485) at a time.
  - PAIR (SW1) is D9 (GPIO9). With a XIAO ESP32-C3 that is also the chip's boot pin, the same as the XIAO's BOOT button: holding PAIR during power-up or reset enters download mode. With a XIAO ESP32-C5 the boot pin is GPIO28, on the XIAO's own BOOT button only: PAIR still works as the Cereb button once the board runs, but only the XIAO's BOOT enters download mode.
- **Watch items for this spin** (spec §5A):
  - Q1 temperature at full arm current;
  - buck behaviour at 5–6 V input;
  - V_RAW overshoot during hard motor braking;
  - the XT30 and TS-1187A footprints (pads from the LCSC data; redrawn 2026-11-10 with the same pads);
  - the CAN H/L swap jumpers (default straight).
