# PCB placement and silkscreen rules

From the design reviews of the Cereb v2 carrier. Apply all of them on every placement pass.

Boards live in `hardware/<board>/` (e.g. `hardware/carrier-v2/`). Paths like `tools/gen_pcb.py` below are relative to that board's folder. The shared symbol and footprint library is `hardware/lib/`.

1. **Fixed anchors stay fixed.** Connectors and mounting holes, once agreed in review, are locked. Don't move them when re-placing other parts unless the review asks.
2. **Place by schematic block.** Each schematic block (e.g. power input & protection, logic buck, MCU, TTL, RS-485, CAN):
   - gets its own board region;
   - keeps its parts close together;
   - sits close to the connector(s) of the same block.

   Use net names to decide what belongs next to what.
3. **Block-to-block adjacency follows the power flow.** The logic buck must be close to the power-input/protection block *and* close to the MCU's 5V input pin (the XIAO 5V pin). Generally, place each block next to the block it feeds.
4. **Decoupling capacitors go next to the IC supply pin they decouple** (VDD/VCC/VIN), with the shortest possible loop to that pin and its ground.
5. **Rotate parts to make routing easy.** Choose each part's rotation so its pads face the pads they connect to: short, uncrossed ratsnest lines and no unnecessary detours.

6. **Module PCB antenna (ESP32-C5-MINI-1, carrier v3).** From the ESP32-C5 Hardware Design Guidelines, "Positioning a Module on a Base Board", and the MINI-1 datasheet v1.4:
   - **Best:** the antenna end hangs past the board edge, with the antenna's GND-point side at a board corner. Espressif marks two positions "strongly recommended", both at a corner.
   - **Flush instead of overhanging:**
     - the antenna at most 1 mm from the board edge;
     - the module's side at most 2 mm from the side edge;
     - beside the antenna, away from the GND point, a 15 × 6.5 mm area cut out of the board, or kept free of copper.
   - **Under the antenna:** the antenna is the module's top 5.85 mm. Use 6.5 mm.
     - No copper on any layer: no pours, tracks or vias.
     - No parts.
     - Espressif's footprint carries this as a rule area: `Espressif:ESP32-C5-MINI-1`, zone "antenna keepout", 15.4 × 5.9 mm.
     - Widen it to 6.5 mm on the board.
   - **Never:** the module in the middle of the board with a cut-out around the antenna.
   - **Next to the antenna:** solid ground and dense ground vias along the module's edge.
     - No tall parts or metal (connectors, screw terminals, the bulk cap) within 15 mm of the antenna.
     - Keep the buck's switch node and inductor away from it.
   - **Centre GND pads (pin 61, 3 × 3 grid):** ground vias in the gaps between the pads, tied to the L2 ground plane. Paste only as the footprint gives it: too much lifts the module off its edge pads.

## How it is implemented here
- `tools/gen_pcb.py` does the placement. `FIXED` holds the locked anchors: connectors, holes and the XIAO. `BLOCKS` maps each schematic block to a board region and an ordered part list, ICs first.
- The placer is net-aware. For each part it tries grid positions inside its block region and 4 rotations. It scores each candidate by the distance from every pad to the nearest already-placed pad on the same net:
  - Plane nets (GND, V_RAW) are down-weighted, because they connect through vias.
  - Decoupling caps get an extra pull toward their IC's supply pin.
- Hard constraints: courtyards (merged with pads) must not overlap, there is no placement under the XIAO, the corner-hole keep-outs stay clear, and every part stays inside the board.
- After placing, check with `kicad-cli pcb drc --schematic-parity` and a 3D render before review.

## Lessons from implementing it (Cereb v2)
- **Place by priority across blocks, not block by block.** Order: high-current path (fuses, FET) → ICs → decoupling caps → buck loop (input cap, inductor, output caps) → feedback/enable → pull-ups. Otherwise whichever block goes first takes the space beside shared pins.
- **Each part gets a "hug" target (ref, pad), or a fixed coordinate ("@", x, y).** Score the distance from the part's *pad on the same net* to the target pin, not from its centre, so the rotation turns the right pad toward the pin. Search near the target first (4, 8, 14 mm windows) before widening to the block region.
- **Chain series power parts:** connector pin ← jumper ← fuse (e.g. JP1 hugs J3.2, F2 hugs JP1.1).
- **Look ahead for big ICs:** try all 4 rotations of the buck IC, run the full placement for each, and keep the best (U4 rot 180 here). A greedy placer can put the SW pin into a corner.
- **Bulky parts that sit on a plane net** (the bulk cap and TVS on V_RAW) go *after* the loop-critical parts, at a coordinate near the input connector.
- **Pull-ups between the MCU and a transceiver** go at the transceiver end when the strip beside the MCU pins is narrow.
- **Check numerically:** list each part's nearest-pad distance to its target (worst first). The buck loop and decaps should be ≤ ~3–5 mm pad-to-pad centre.
- **Follow the current flow** for power: input connector → fuse → reverse-protection FET → V_RAW bulk and TVS → buck VIN → SW → inductor → output caps → OR-diode → MCU 5V pin. The buck *output* end goes next to the MCU 5V pin, and the FET goes next to the bulk cap and TVS.
- **When a greedy placer keeps trading one loop part for another, hand-lay the buck core** as a fixed cluster (`BUCK_CORE` in `gen_pcb.py`): IC, HF input cap, bulk input cap, BST cap, inductor, output caps, diode. Then let the placer fit the feedback, enable and RON resistors around it.
- **BST cap across the BST and SW pins** (carrier v3, AP64200): find the package end where both pins sit and lay the cap along it. Placing it beside BST alone left a 7.6 mm SW stub.
- **Small passives in a narrow column** (feedback, RT, compensation between the buck and the module): fix them by hand too. The greedy placer moved half of them several millimetres away.

## Silkscreen rules (tools/silk2.py)
- **Values hidden.** Reference labels are 0.8 mm text, either rotation. A label is accepted only if it's off pads, other labels and other parts' printed outlines, and sits unambiguously closer to its own part than to any neighbour. Otherwise it goes to F.Fab, and is listed in the review.
- **Connector pin labels sit on the line straight out from their pin**, outside the connector body. Use one side per connector: if any pin doesn't fit on top, put all of that connector's labels on the bottom silkscreen, mirrored, beside the through-hole pins.
- **Test points are labelled with a short net name** (GND, VRAW, 5VB, 5V, 3V3, VS, TX, RX, CTX, CRX). Jumpers and user parts get function labels (TERM, H/L, TTL PWR, 485 PWR, PAIR, LED).
- **Use real ink boxes for text.** KiCad's text bbox includes line spacing. Vias are tented, so silk may cross them.
- **pcbnew quirk:** after `board.Remove()`, objects returned by the bindings can turn into raw SwigPyObjects. Read geometry first, or do removals in a separate process (`silk2.py clear`).
