# Cereb v3 Carrier (planned)

The v2 carrier with these changes (decided 2026-11-10):
- **Module:** an Espressif **ESP32-C5-MINI-1** (PCB antenna) soldered to the board, replacing the
  XIAO. It brings dual-band Wi-Fi, on-chip CAN FD and 22 GPIOs; the board provides USB-C, EN,
  BOOT and the 3.3 V rail.
- **CAN:** one port, upgraded to **CAN FD**. It carries signals only (H, L, GND) on a 3-pin
  screw terminal; the arm brings its own supply.
- **Input:** **4.5-24 V** (v2: 6-48 V). The logic also runs from USB alone, with the motor
  ports unpowered.
- **Ports:** TTL and RS-485 powered from the input, **3 A** each (5 A considered), behind **one
  input fuse**, with no per-port jumper or switch. Arms that need more get their own supply.
- **Power parts:** a Diodes **AP64200** buck for 3.3 V and a **P-FET** reverse-polarity stage,
  both cheap and well stocked at JLC.
- **New:** interface LEDs and input-voltage sensing.
- **Goals:** a smaller board and a lower BOM cost.

## Module: ESP32-C5-MINI-1

- **Why not the XIAO ESP32-C5** (considered 2026-11-10): it powers itself through a USB/battery
  power mux that cuts out below 4.33 V on its 5V pin, its 3V3 pin is an output only, and its
  header has 11 GPIOs, all used by v2. With the module, v3 has its own 3.3 V rail and enough
  pins for the LEDs, the voltage sense and the transceiver's standby pin.
- **Which:** ESP32-C5-MINI-1-N4 (4 MB flash, no PSRAM), chip revision v1.2 (the current
  production part, LCSC C54951860; the earlier C50346179 is discontinued). The MINI-1-N8R2
  (8 MB + 2 MB PSRAM) only if firmware needs PSRAM; it takes GPIO15 for the PSRAM.
- **Antenna:** the PCB antenna (MINI-1). The MINI-1U (external antenna, U.FL-type connector on
  the module) has the same 65 pads at the same positions: it is the MINI-1 without the 5.9 mm
  antenna section, and pin 49 is NC on the MINI-1, an optional antenna pad on the MINI-1U. So
  one footprint with the antenna keep-out takes either; the MINI-1U is a build option for
  boards inside a metal arm base. Source: ESP32-C5-MINI-1 & MINI-1U datasheet v1.4, Tables
  3-1/3-2, Figures 11-1/11-2.
- **Size:** 15.4 x 21.3 x 2.4 mm, 65 pads including a 3 x 3 centre ground pad, so it needs
  reflow (JLC assembly, or hot air/hot plate by hand).

### Sourcing (checked 2026-11-10)

| Where | Price | Stock |
|---|---|---|
| Espressif's official AliExpress store (MINI-1 / 1U, chip v1.2) | about $4.20 | about 195 |
| A distributor listed on Findchips (MINI-1-N4) | $3.73 | 80 |
| Future Electronics (MINI-1-N4) | $2.44 at 3,250+ | 0, 8-week lead time |
| Espressif direct | $3.50 sample reference; MOQ 3,250 through sales | |
| JLC / LCSC | $8.01 (1-199), $3.20 (200+) for C54951860 | 0 |
| Digi-Key | no C5-MINI listing | |
| Mouser | not checked (page didn't load) | |

- **Prototypes:** buy the modules from Espressif's store (10-20 for a first run) and send them
  to JLC as consigned parts for assembly. Check Mouser and Digi-Key in a browser first; JLC's
  global sourcing can buy from them if they list it.
- **Cost:** about $4 against $6.90 for a XIAO ESP32-C5, minus the USB-C, ESD and EN/BOOT parts
  v3 now carries (about $1-2).
- **If the MINI-1 stays scarce:** the ESP32-C5-WROOM-1 (larger, same chip) as a second
  footprint option; it was also out of stock at JLC/LCSC and Digi-Key on 2026-11-10.

## Why the ESP32-C5

| | ESP32-C3 (v2, XIAO) | ESP32-C5 (v3, MINI-1) |
|---|---|---|
| CAN | 1 TWAI controller, classic CAN only. FD frames are treated as errors | **2 TWAI controllers**, classic CAN and **CAN FD** |
| Wi-Fi | 2.4 GHz, Wi-Fi 4 | **Dual-band 2.4 + 5 GHz**, Wi-Fi 6 |

- **CAN FD.** DaMiao motors (OpenArm, reBot B601-DM) support both classic CAN and CAN FD, and OpenArm's command-line tool defaults to CAN FD at 1 Mbit/s arbitration and 5 Mbit/s data ([openarm_can](https://github.com/enactic/openarm_can)). mjbots moteus needs FD. The C5 does it on-chip, so no external SPI CAN-FD controller (MCP2518FD) is needed.
- **5 GHz.** Teleop links on 2.4 GHz share the band with venue Wi-Fi, Bluetooth and other robots. 5 GHz has more non-overlapping channels and less congestion. Keeping 2.4 GHz gives range and compatibility.
- **Already running:** the XIAO ESP32-C5 on the v2 carrier (`cereb-carrier-v2-c5`) passes TTL, RS-485, CAN with a real PiPER, and 2.4/5 GHz Wi-Fi (Hub dongle and hotspot modes).

Sources:
- [ESP-IDF TWAI, ESP32-C5](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c5/api-reference/peripherals/twai.html)
- [ESP-IDF TWAI, ESP32-C3](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/peripherals/twai.html)
- [ESP32-C5-MINI-1 & MINI-1U datasheet](https://documentation.espressif.com/esp32-c5-mini-1_mini-1u_datasheet_en.pdf) (v1.4)
- [ESP32-C5 boot mode selection](https://docs.espressif.com/projects/esptool/en/latest/esp32c5/advanced-topics/boot-mode-selection.html)

## Power targets

| | v2 | v3 target | Why |
|---|---|---|---|
| Input voltage | 6–48 V | **4.5–24 V**; logic also from USB alone | Most servo robots run from 5 V, 7.4 V or 12 V; Dynamixel Pro/P-series and Unitree-style RS-485 motors at 24 V. 48 V was only needed to power CAN arms through J6 |
| TTL port | ~3 A (JP1 shunt; F2 5 A) | **3 A**, from the input, always on | Cereb is for wireless control of small arms; the board's supply keeps them simple. Larger robots power the motors separately |
| RS-485 port | ~3 A (JP2 shunt; F3 5 A) | **3 A**, from the input, always on | as above |
| CAN port | 15 A on J6 (F4, XT30 2+2) | **No power**: CAN-H, CAN-L and GND only | CAN arms (PiPER, OpenArm, reBot) run at 24–48 V from their own supplies |

### Why a 24 V maximum

- **24 V, not 12 V:**
  - 24 V RS-485 motors need it.
  - A 12 V servo bus rises well above 12 V when servos regenerate while being back-driven or decelerating, so a "12 V" board would need parts rated about 30 V anyway.
- **24 V, not 48 V:** with CAN arms bringing their own supply, no port needs more. Parts rated about 40 V cost and occupy less than v2's 100 V regulator and TVS.

### Input stage

Power tree:

```
V_IN 4.5-24 V -> F1 (one fuse) -> Q1 P-FET (reverse polarity) -> V_RAW -> TTL and RS-485 ports
                                                                       -> TVS, bulk caps, V_RAW sense
V_RAW ---- D_a (Schottky) --+
                            +-> V_LOGIC -> AP64200 buck -> +3V3: module, 74AHC126, SP3485,
USB VBUS - D_b (Schottky) --+                                    TCAN3414, LEDs
```

- **USB alone** (configuring, flashing): VBUS runs the logic through D_b; the motor ports stay
  unpowered, and nothing reaches the PC's VBUS from V_IN (D_b blocks it) or V_IN from USB (D_a).
- **D_a, D_b:** 40 V Schottky (SS34, as v2's D1). After D_a's drop the buck sees about 4.1 V at
  a 4.5 V input, above its 3.8 V minimum, and about 4.6 V from USB.
- **Load on USB:** the module's Wi-Fi peaks plus the transceivers, about 0.35 A from VBUS
  through the buck; within USB's 500 mA.
- **Below about 4.3 V in** the buck stops; single Li-ion cells are out (dropped 2026-11-10).

- **Reverse polarity: a P-FET with a gate zener** (v2's approach), now that the ports are 3–5 A.
  - Q1: Diodes DMP4010SK3Q-13, −40 V, 14 mΩ max at −4.5 V (DPAK, C5359358); a 15 V gate zener
    (BZT52C15, as v2) and 10 kΩ from gate to GND. Details in [spec.md](spec.md) §2.2.
  - 40 V, not 30 V: reverse polarity and hot-plug ringing on a 24 V input leave a 30 V part
    (AO4409/AO4447A) too little margin.
  - Loss at 3 A: at most 0.13 W.
  - It doesn't block reverse current, so regen from back-driven servos can flow back to the
    supply, as on v2.
  - Considered: TI LM74500-Q1 + N-FET (about $1.44 per board at 100, plus a second Extended
    part, 20 in stock, needs 3.9 V to start). Not worth it at 3–5 A.
- **One input fuse** for the whole board: an SMD slow-blow, about 4 A for 3 A ports (6.3 A for 5
  A), rated for stall peaks of tens of milliseconds. A short on one motor cable blows it.
- **Regulator: Diodes AP64200SP-13** (LCSC C3192345; JLC 19,855 in stock, $0.88 / $0.54 at 100,
  Extended): 3.8–40 V in (42 V abs max), 2 A, synchronous, SO-8EP.
  - Runner-up: SCT2432STER (C509398, 3.8–40 V, 3.5 A, $1.32).
  - No JLC Basic regulator fits (the Basic ones need 5.5 V or more, or are fixed 5 V).
  - Checked and set aside: TI LMR60420 (starts at 3.0 V, but $3.24 and 21 in stock), LM61440
    (needs 3.95 V to start, $4.40), LMR33630 (38 V abs max, below the TVS clamp).
  - Before layout, read the AP64200 datasheet for its start-up threshold, switching frequency,
    maximum duty and inductor.
- **TVS:** a 24 V standoff part (SMBJ24A class). Its clamping voltage at the rated pulse current
  must stay below the regulator's 42 V abs max and the P-FET's 40 V. At 3 A ports the regen
  energy is small, so an SMBJ (or SMAJ) is enough.
- **Bulk capacitance on V_RAW** sized for a 5 V input with a stalled servo.
- **Hold-up on V_LOGIC:** D_a keeps V_LOGIC from following V_RAW down, so a capacitor there
  (about 100-220 uF) carries the logic through a short stall sag at a 5 V input; a long sag
  below about 4.3 V still resets it.
- **V_RAW sense:** a divider into an ADC1 pin (GPIO1-6, avoiding the strapping GPIO2/3), for
  supply monitoring and a low-voltage warning.

### Ports at 3 A

- **Connectors:** JST EH (J4, J5) and the 2.54 mm header (J3) carry about 3 A per pin, so the
  v2 connectors stay. At 5 A each bus would need a second power pin or connector.
- **Input connector:** the barrel jack (8 A, 24 V) is enough.
- **Copper:** normal 1 oz traces; no inner power plane needed for the ports.
- **No port switches:** both motor ports are live whenever the board has power. Firmware still
  drives one bus at a time.

## CAN connector: 3-pin screw terminal

- **Pins:** CAN-H, CAN-L and GND, labeled `H L G` on the silkscreen.
  - **GND is required:** the transceivers on both ends need their grounds within the bus's common-mode range (about −2 to +7 V).
  - **No power pin:** the arm runs from its own supply.
- **Part:** a 3.5 mm pitch terminal block, which fits about 26–16 AWG. A pluggable block (3.5 or 3.81 mm header plus plug) costs a little more, but lets the arm be unplugged without a screwdriver.
- **Drop the JP6/JP7 H/L swap jumpers.** With a screw terminal the user swaps the two wires instead. This also removes the jumpers' stubs from the differential pair, which matters at FD data rates.
- **Arms whose cable carries power and CAN together.** DaMiao motors, PiPER and OpenArm use XT30(2+2) cables. Use a Y-cable, or break out the CAN pair and GND: the supply goes to the arm, and H, L and GND go to Cereb. Document the wiring in the guide.
- **One CAN port only** (decided 2026-11-10): no second transceiver.

## CAN FD: PCB changes from v2

A CAN FD transceiver also runs classic CAN. The transceiver only converts TXD/RXD to CANH/CANL, and the controller picks the frame format:

| Mode | Arbitration phase | Data phase |
|---|---|---|
| Classic CAN 2.0 | up to 1 Mbit/s | same as arbitration (up to 1 Mbit/s) |
| CAN FD | up to 1 Mbit/s | up to 2, 5 or 8 Mbit/s, depending on the transceiver's rating. DaMiao and OpenArm use 5 Mbit/s |

### 3.3 V transceivers on 5 V arms

A 3.3 V transceiver works with arms whose motors use 5 V transceivers: ISO 11898-2 defines the bus levels (dominant at least 1.5 V between H and L, receivers accept −2 to +7 V common mode), not the transceiver's supply. Confirmed on v2: its 3.3 V SN65HVD230 drives a real PiPER, wired and wireless (2026-10-30).

Changes:

1. **Replace U3 (SN65HVD230, 1 Mbit/s max)** with TI **TCAN3414DR**, on JLC as [C22396693](https://jlcpcb.com/partdetail/TCAN3414DR/C22396693), an extended part.
   - Supply: 3.0–3.6 V, from +3V3.
   - Rate: 8 Mbit/s maximum, with EMC certified up to 5 Mbit/s.
   - Bus fault protection: ±58 V, enough for 48 V arms.
   - Logic I/O is 3.3 V, so it needs no VIO pin.
   - Standby and shutdown pins on GPIOs with pulls, so the transceiver stays off the bus until firmware is ready.
   - The automotive TCAN3404-Q1 is a pin-compatible fallback.
2. **Replace D6 (NUP2105L)** with a low-capacitance CAN FD ESD diode. Nexperia PESD2CANFD24V-TR ([C552486](https://www.lcsc.com/product-image/C552486.html)) is out of stock on LCSC. Second sources: JSMSEMI PESD2CANFD24V-TR-JSM ([C53113885](https://www.lcsc.com/product-image/C53113885.html)) and TECH PUBLIC PESD2CANFD24LT-QR ([C53340823](https://www.lcsc.com/product-image/C53340823.html)); check their capacitance.
3. **Termination:** keep the 120 Ω + solder-jumper option; consider split termination (2 × 60 Ω plus 4.7 nF to GND) for EMC at FD data rates.
4. **CANH/CANL routing:** a 120 Ω differential pair, short from the transceiver to the terminal, no stubs longer than a few mm.
5. **Firmware:** TDC for the FD data phase; classic or FD selectable; default classic 1 Mbit/s so CyberGear, RobStride, AgileX PiPER and CubeMars keep working. CAN FD to the PC needs a host link other than slcan (decided with the firmware).

## Interface LEDs

- **Parts:** three 0603 LEDs, labeled `TTL`, `485` and `CAN`, each on its own non-strapping GPIO
  through a resistor (JLC basic parts), plus the status LED.
- **Patterns:** steady: the selected motor bus; blinking: Configuration Mode; flicker: bus traffic.
- **Run-mode feedback:** they also show the BOOT-button run-mode choice, which has no LED today
  ([docs/roadmap.md](../../docs/roadmap.md)).
- **Why not one RGB LED:** WS2812-type parts mostly need more than 3.3 V.

## What the board must now provide

The XIAO supplied these itself:
- **USB-C** on IO13 (D-) and IO14 (D+) for flashing and USB CDC, with ESD protection and the CC
  pull-downs (5.1 kOhm).
- **EN/reset:** RC on EN (10 kOhm, 1 uF), plus a RESET button.
- **BOOT button on GPIO28,** pulling it low through 10 kOhm or less (internal pull-up about 45
  kOhm). Keep GPIO27 high at reset: GPIO27 = 0 with GPIO28 = 0 is an invalid strapping state.
  The firmware already reads GPIO28 as its button on the C5; the PAIR button can be that BOOT
  button.
- **+3V3 decoupling** at the module per its datasheet.

## GPIO choice

- Pick GPIOs directly (22 on the module).
- C5 strapping pins: GPIO2 (MTMS), GPIO3 (MTDI), GPIO7, GPIO25, GPIO26, GPIO27 and GPIO28
  ([ESP32-C5 datasheet](https://documentation.espressif.com/esp32-c5_datasheet_en.html)
  v1.5, Table 3-1: "GPIO26, GPIO27, and GPIO28 control the boot mode"; the ESP-IDF GPIO page
  that leaves GPIO26 out is wrong). First kept off the buses and LEDs; by 2026-11-15 all are in
  use, each only where its reset level is harmless (spec section 3.1): GPIO2/3 RS-485 DI/RO
  (input, and an output that is off at reset), GPIO7 RS485_RE_N, GPIO25/26 user LEDs, GPIO27
  STATUS LED, GPIO28 BOOT button.
- Keep USB IO13/IO14 and the flash pins free (and GPIO15 on an N8R2).
- The V_RAW sense on ADC1 (GPIO1, 4, 5 or 6).

## Open items

The parts and the GPIO map are in [spec.md](spec.md) (draft, 2026-11-10); its §10 lists what is
still open (bulk capacitor part numbers, module sourcing, a CAN FD check at 5 Mbit/s, the antenna
keep-out dimensions, board size).

## BOM cost

- **JLC Extended parts** each add a loading fee (about $3 per order); count them. Basic parts:
  passives, LEDs, the zener, SS34. Extended so far: AP64200, the P-FET, TCAN3414, the CAN ESD
  diode, the fuse, USB-C, the USB ESD part. The module is consigned.
- **Savings from v2:** the XIAO (about $6.90, for a $4 module plus about $1-2 of parts), the
  5 V rail, the CAN power path (XT30, F4, V_CAN copper), the swap jumpers, 100 V
  parts replaced by 40 V parts, JP1/JP2 and F2/F3 replaced by one fuse.

## Starting the design

1. Copy `../carrier-v2/Cereb_v2_Carrier/` and `../carrier-v2/tools/` here and rename the project files to `Cereb_v3_Carrier.*`; update the `Cereb_v2_Carrier` names in the scripts.
2. Add the ESP32-C5-MINI-1 (footprint from Figure 11-1, keep-out included), TCAN3414,
   AP64200, the CAN ESD diode, USB-C and the screw terminal to `../lib/`. Keep the XIAO parts,
   since v2 uses them.
3. `spec.md`: started (draft).

## Watch items

- **Antenna keep-out.** The module's antenna at a board edge, no copper on any layer under or
  around it (ESP32-C5 Hardware Design Guidelines, "General Principles of PCB Layout for
  Modules"); it has to work at 2.4 and 5 GHz. Add this rule to [`../placement.md`](../placement.md).
- **Chip revision v1.2:** the XIAOs tested so far may be an earlier revision; confirm that the
  pinned Arduino-ESP32 3.3 / ESP-IDF 5.5 supports v1.2 before ordering.
- **CAN FD data-phase limit.** Neither ESP-IDF nor the [C5 TRM](https://documentation.espressif.com/esp32-c5_technical_reference_manual_en.pdf) (v1.1, ch. 38) states a maximum; the transceiver (5 Mbit/s certified) sets it in practice. Confirm 5 Mbit/s on a C5 (a XIAO C5 on v2 will do) before layout.
- **ESP-NOW on 5 GHz.** The [ESP-IDF ESP-NOW page for the C5](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c5/api-reference/network/esp_now.html) lists 5 GHz peer channels 36–177; prefer the non-DFS channels 36–48. Still to test: latency and range against 2.4 GHz.
- **v2's C5 build (found 2026-11-10):** the XIAO ESP32-C5's power mux drops to its (empty)
  battery input when its 5V pin falls below 4.33 V (XIAO schematic Rev V1.1). On the v2
  carrier that pin sits at about 4.4 V after D1 (SS34), so a sag resets the board. Measure it
  on a v2 C5 carrier under Wi-Fi load.
- **Stock:** check JLC stock for the TCAN3414DR, the AP64200 and the CAN ESD diode before ordering.
- **Firmware:** `firmware/include/boards/cereb_carrier_v3.h` and an `[env:cereb-carrier-v3]` build env; the LED patterns and the V_RAW low-voltage warning.
