# Hardware

[KiCad](https://www.kicad.org) sources for the Cereb carrier boards. Each board is its own KiCad project in its own folder (v3 is a specification so far); all boards share one symbol and footprint library.

Carrier v1 had no KiCad project: it was a breadboard or perfboard prototype, hand-soldered, with an ESP32-C3 module and a 74AHC126 bus buffer. Its schematic is in [`docs/boards.md`](../docs/boards.md) §2; its firmware builds were removed on 2026-11-29.

| Board | MCU | Status | Firmware env |
|---|---|---|---|
| [`carrier-v2/`](carrier-v2/README.md) | Seeed XIAO ESP32-C3 (module, hand-soldered) | Rev B, fab files pass DRC | `cereb-carrier-v2-c3`; with a XIAO ESP32-C5, `cereb-carrier-v2-c5` |
| [`carrier-v3/`](carrier-v3/README.md) | Espressif ESP32-C5-MINI-1 (on-board), CAN FD, 4.5–24 V input | Planned | not yet added |

## License

The board designs, footprints and symbols are licensed under the
[CERN Open Hardware Licence v2, Weakly Reciprocal](LICENSE) (CERN-OHL-W-2.0); the scripts in
each board's `tools/` (and `lib/gen_footprints.py`) under Apache-2.0. One exception, listed in
[`NOTICE`](../NOTICE): `lib/Cereb.pretty/XIAO-ESP32-C3-DIP-SMD.kicad_mod` is adapted from Seeed
Studio's OPL library and stays under CC BY-SA 4.0.

**Making boards:** anyone may build and sell boards from these designs. Whoever ships them (or
a modified design) must publish the design files they used under CERN-OHL-W and show where the
source is, on the board's silkscreen or documentation (the licence's "Source Location"). Our own
boards should carry this repository's URL on the silkscreen too (from v3). The "Cereb" name isn't licensed.

## Layout

```
hardware/
├── lib/                 shared: Cereb.kicad_sym, Cereb.pretty/, gen_footprints.py
├── placement.md         placement and silkscreen rules
└── <board>/
    ├── README.md        build, fab and editing notes
    ├── spec.md          specification
    ├── <Project>/       KiCad project: .kicad_pro, .kicad_sch, .kicad_pcb, lib tables
    └── tools/           generator, routing and fab scripts for this board
```

- **Library paths.** Each project's `sym-lib-table` and `fp-lib-table` point at `${KIPRJMOD}/../../lib`, so a board folder opens correctly anywhere in a checkout.
- **New board.** Copy the previous board's folder, rename the KiCad project files, and add new parts to `lib/`. Don't remove parts an older board still uses.
- **Shared scripts.** If a script ends up copied unchanged into a second board, move it to a new `hardware/tools/` and have it take the board as an argument.
- **Releases.** Tag board revisions as `hw-<board>-rev<X>` (for example `hw-carrier-v2-revB`), separate from firmware versions. Fab outputs aren't committed: regenerate them with `<board>/tools/make_fab.sh` and attach the zip and CSVs to the GitHub release for the tag you ordered.
- **Firmware.** Each board gets a pin header in `firmware/include/boards/` and a build env in `firmware/platformio.ini`. See [`docs/boards.md`](../docs/boards.md).
