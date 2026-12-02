# Cereb v3 carrier: specification (draft)

What changes from the [v2 specification](../carrier-v2/spec.md); anything not mentioned here is
as on v2. The reasons behind each choice are in [README.md](README.md).

Status: draft, 2026-11-10; schematic generated 2026-11-14. Part numbers were checked against JLCPCB's parts list that day
(stock and prices change; recheck at ordering).

## 1. Summary

| | v2 | v3 |
|---|---|---|
| MCU | Seeed XIAO ESP32-C3 (or C5) | Espressif ESP32-C5-MINI-1-N4 on the board |
| Input | 6–48 V | 4.5–24 V; logic also from USB alone |
| Logic supply | LM5164 5 V buck → XIAO LDO | AP64200 3.3 V buck from V_RAW or USB |
| TTL / RS-485 power | V_RAW via F2/F3 (5 A) and JP1/JP2 shunts | V_RAW directly, always on, one input fuse (4 A) |
| CAN | SN65HVD230, classic, XT30(2+2) with 15 A V_CAN | TCAN3414, CAN FD, 3-pin screw terminal, no power |
| LEDs | one status LED | status + TTL, 485, CAN + two reserved (USR1, USR2) |
| Removed | | XIAO, LM5164, F2–F4, JP1/JP2, JP6/JP7, XT30, 100 V parts |

## 2. Power

### 2.1 Power tree

```
J1 barrel / J2 terminal: V_IN 4.5–24 V
  -> F1 4 A slow-blow -> Q1 P-FET (reverse polarity) -> V_RAW
       V_RAW -> J3/J4 TTL power pin, J5 RS-485 power pin (no switch, no fuse)
       V_RAW -> TVS1 SMAJ24A, C1 bulk, V_RAW sense divider
       V_RAW -> D7 B5819W --+
  USB-C VBUS -> D8 B5819W --+-> V_LOGIC -> C hold-up -> U4 AP64200 -> +3V3
                                                     +3V3 -> MOD1, U1, U2, U3, LEDs
```

- **USB alone:** VBUS runs the logic through D8; the motor ports stay unpowered.
- **Isolation:** D8 keeps V_IN off the PC's VBUS; D7 keeps VBUS off V_RAW and the ports.
- **Ports run at the input voltage.** With no per-port switch, a servo bus gets whatever V_IN is.
  Silkscreen next to J3–J5: `MOTOR V = INPUT V`.

### 2.2 Input protection

| Ref | Part | LCSC | Notes |
|---|---|---|---|
| F1 | JDT JFC2410-1400TS, 4 A time-lag, 2410 | C136386 | 6.3 A version JFC2410-1630TS C53035090 for 5 A ports. Brand alternative: Littelfuse 0452004.MRL C99551 |
| Q1 | AOS AO4485, −40 V, 20 mΩ max @ −4.5 V (15 mΩ @ −10 V), V_GS(th) −2.5 V max, ±20 V, SOIC-8 (S 1–3, G 4, D 5–8) | C51499 | changed from the DPAK DMP4010SK3Q (C5359358) on 2026-11-14 to save board area. At 4 A, hot: about 0.5 W, about 37 °C rise at 75 °C/W: pour copper on pins 5–8 (drain) and 1–3. Alternative: DMP4015SPSQ PowerDI5060 C384564 |
| DZ1 | BZT52C15, 15 V, gate-source clamp (as v2) | C19077412 | JLC Preferred |
| R1 | 10 kΩ, Q1 gate to GND | Basic | (24 − 15) V / 10 kΩ ≈ 0.9 mA in DZ1 at 24 V |
| TVS1 | SMAJ24A, SMA, 400 W, V_C 38.9 V | C19077541 | JLC Preferred. On V_RAW after Q1. Was SMBJ24A (SMB, 600 W) until 2026-11-14: same clamp, smaller |
| C1 | 220 µF 50 V electrolytic, SMD 8 × 10.5 mm, 180 mΩ, 670 mA ripple (KNSCHA 189RV0056) | C18203136 | V_RAW bulk for stall dips and regen, at the input next to Q1. One cap since 2026-11-14 (was 2 × 220 µF; the second, C19, sat within 15 mm of the antenna); the motor connectors are fed through the In2 V_RAW plane. Under the 14 mm height target; 50 V, above TVS1's 38.9 V clamp. 35 V alternative: Rubycon 35TKV220M8X10.5 C2162971 (850 mA). Wet electrolytics on purpose: a polymer's low ESR lets a hot-plugged input ring higher |

- **Q1 voltage:** in normal operation Q1 is on and sees almost no V_DS; reverse polarity puts
  V_IN (≤ 24 V) across it; TVS1 sits on V_RAW, so its 38.9 V clamp stays within Q1's 40 V and
  U4's 42 V.

### 2.3 3.3 V buck: U4 AP64200SP-13

| Ref | Value | LCSC | Notes |
|---|---|---|---|
| U4 | AP64200SP-13, SO-8EP | C3192345 | 3.8–40 V, 2 A; UVLO 3.5 V rising / 3.1 V falling; exposed pad to GND . Kept over TI LMR51610YDBVR (C22427220; 65 V, 1 A, SOT-23-6, internal compensation, fits the 6.8 µH L1), reviewed 2026-11-14: the AP64200 has the 2 A margin, better dropout from USB and lower cost; the LMR51610 would add surge margin |
| D7, D8 | B5819W, 40 V 1 A, SOD-123 | C8598 (Basic) | about 0.45 V at the logic's current (under 0.5 A). SOD-123 instead of v2's SS34 SMA, to make room for J8 (2026-11-14) |
| C2 | 47 µF 50 V electrolytic, SMD 6.3 × 5.4 mm (KNSCHA 126RV0135) | C7461266 | hold-up on V_LOGIC (about 0.1 A from a 12 V input) and U4's bulk input cap; was 100 µF 6.3 × 7.7 mm. No 50 V part above 47 µF comes in 6.3 × 5.4 |
| C3 | 10 µF 50 V X5R 1206 (Samsung CL31A106KBHNNNE) at VIN | C13585 (Basic) | one cap since 2026-11-14 (was 2): input RMS current is under 0.4 A at 0.8 A out; C2 carries the bulk. No 10 µF 50 V X7R is Basic (X7R: C5449000). At 24 V it keeps well under half its 10 µF. C10 100 nF 50 V 0603 (C14663, Basic) next to the pin |
| L1 | 6.8 µH, Sunlord SWPA4030S6R8MT, Irated 1.6 A, Isat 2.75 A, 4 × 4 mm | C62684 | was SWPA6045S (6 × 6, Isat 4.3 A) until 2026-11-14. Peak at 0.8 A load and 24 V in: about 1.2 A (0.84 A ripple at 500 kHz) |
| C5, C6 | 2 × 22 µF 25 V X5R 0805 at the output | C45783 (Basic) | |
| C7 | 100 nF, BST | Basic | |
| R2 / R3 | 47 kΩ / 15 kΩ feedback divider → 3.307 V (V_REF 0.8 V) | C25792 / C25756 (Basic) | |
| R4 | 200 kΩ RT → 500 kHz (RT[kΩ] = 100000 / f[kHz]) | C25764 (Basic) | RT/CLK must not float |
| R5, C8 | 9.1 kΩ + 6.8 nF, COMP | C23260 / C1631 (Basic) | datasheet's 3.3 V example: 9.31 kΩ + 5.6 nF |
| EN | floating (internal pull-up, auto-start), no-connect | | No UVLO divider: on USB alone V_LOGIC is about 4.5 V, so a start threshold above the IC's own 3.5 V UVLO would cost USB power |

- **Dropout:** below about 3.4 V on V_LOGIC the high-side FET stays on (100% duty), so +3V3
  follows V_LOGIC down to the UVLO.
- **Soft start:** internal, 2 ms.
- **Load:** the C5's Wi-Fi peaks (about 0.6–0.8 A at 3.3 V) plus transceivers and LEDs.

### 2.4 V_RAW sense

- 100 kΩ over 10 kΩ (Basic), 100 nF across the 10 kΩ, into GPIO1 (ADC1_CH0).
- 24 V → 2.18 V; the TVS clamp (38.9 V) → 3.5 V, current-limited by the 100 kΩ.
- Firmware: low-voltage warning, and the supply voltage in the status.

## 3. MCU: ESP32-C5-MINI-1-N4 (MOD1)

- **Part:** ESP32-C5-MINI-1-N4, chip revision v1.2 (LCSC C54951860, out of stock at JLC on
  2026-11-10; source from Espressif's store and consign). Footprint from the datasheet's
  Figure 11-1 (v1.4): 60 edge pads 0.4 × 0.8 mm, 4 corner pads 0.8 × 0.8 mm, 3 × 3 centre GND
  pads with thermal vias.
- **Antenna:** at a board corner, hanging past the edge if the outline allows; keep-out on all
  layers: [placement rule 6](../placement.md). A MINI-1U fits the same footprint.
- **Symbol and footprint:** Espressif's own (`hardware/lib/Espressif.*`, from
  espressif/kicad-libraries); the footprint carries the antenna keep-out as a rule area.
- **3V3 decoupling:** per the datasheet's peripheral schematic (Figure 9-1): 10 µF + 100 nF at
  pin 3.
- **EN:** 10 kΩ to +3V3, 1 µF to GND (RC delay); SW2 RESET to GND.
- **BOOT:** SW1 on GPIO28 to GND (silkscreen `PAIR/BOOT`); 10 kΩ pull-up to +3V3. Held at reset
  it enters download mode; in firmware it is the PAIR/mode button (already GPIO28 on the C5).
- **USB-C (J7):** HRO TYPE-C-31-M-12, 16-pin USB 2.0 (C165948). D− to GPIO13, D+ to GPIO14.
  CC1 and CC2 each 5.1 kΩ to GND. ESD: SRV05-4A (C20615829, JLC Preferred) on D+, D− and VBUS.
- **Switches:** XUNPU TS-1088-AR02016 (C720477, Basic, 3.9 × 3 mm, 1.6 N) for SW1 and SW2, footprint
  `Button_Switch_SMD:SW_SPST_TS-1088-xR020` (was TS-1187A 5.1 × 5.1 mm until 2026-11-14).

### 3.1 GPIO map

| GPIO | Module pin | Net | Connected to | Default at reset |
|---|---|---|---|---|
| 0 | 16 | `LED_TTL` | 1 kΩ → LED → GND | off |
| 1 | 17 | `VRAW_SENSE` | divider (ADC1_CH0) | |
| 2 | 6 | `RS485_TX` | U2.4 (DI) | U2's DI is an input and its driver is off (DE low): nothing drives the pin. Strapping pin (MTMS), floating by default |
| 3 | 7 | `RS485_RX` | U2.1 (RO) | 10 kΩ pull-up (R33); RO is high-impedance at reset (RE_N high). Strapping pin (MTDI): only selects the SDIO clock edge (unused), so the pull-up is harmless |
| 4 | 8 | `TTL_RX` | U1.3 (2Y) | 10 kΩ pull-up (R14) |
| 5 | 9 | `TTL_TX` | U1.2 (1A) | |
| 6 | 10 | `TTL_RXEN` | U1.7 (2OE) | 10 kΩ pull-down: TTL receiver off |
| 7 | 19 | `RS485_RE_N` | U2.2 (~RE) | 10 kΩ pull-up: RS-485 receiver off (strapping pin, JTAG source select; only read when an eFuse asks) |
| 8 | 20 | `CAN_TX` | U3.1 (TXD) | U3's internal pull-up: recessive |
| 9 | 21 | `CAN_RX` | U3.4 (RXD) | |
| 10 | 22 | `CAN_STB` | U3.8 (STB) | U3's internal pull-up: standby, off the bus until firmware drives it low |
| 11 | 39 | `LED_485` | 1 kΩ → LED → GND | U0TXD: flickers with the ROM boot log |
| 12 | 40 | `LED_CAN` | 1 kΩ → LED → GND | U0RXD |
| 13 | 23 | `USB_DN` | J7 D− | |
| 14 | 24 | `USB_DP` | J7 D+ | |
| 23 | 31 | `RS485_DE` | U2.3 (DE) | 10 kΩ pull-down: RS-485 driver off |
| 24 | 32 | `TTL_TXEN` | U1.1 (1OE) | 10 kΩ pull-down: TTL driver off |
| 27 | 35 | `STATUS_LED` | +3V3 → 1 kΩ → LED → pin (active low) | strapping pin, must be high at reset: the LED path is its pull-up |
| 28 | 4 | `BOOT_BTN` | SW1 to GND, 10 kΩ pull-up | strapping pin: low at reset = download mode |
| 25 | 33 | `LED_USR1` | 1 kΩ → LED → GND (reserved user LED), also J8 pin 2 | strapping pin, SDIO clock edge only (unused): the LED's weak low is harmless |
| 26 | 34 | `LED_USR2` | 1 kΩ → LED → GND (reserved user LED), also J8 pin 3 | strapping pin, boot mode only with GPIO27 low, which the STATUS LED path prevents: the LED's weak low is harmless |
| 15 | 26 | `SPARE_GPIO15` | J8 header (DNP) | kept free for an N8R2 module (PSRAM) |

- **Separate pins per bus (2026-11-15):** TTL on GPIO4/5, RS-485 on GPIO2/3, so the TTL buffer's
  output and U2's RO no longer share a pin and can't fight if firmware enables both receivers
  (v2 shared them for lack of XIAO pins). Firmware routes the motor UART (UART1, GPIO matrix) to
  the active bus's pins. Cost: GPIO2/3 were the only spare ADC and pad-JTAG pins (USB JTAG remains).
- **Same rule as v2:** drivers and receivers off at boot, so the
  ROM boot log never reaches a motor bus (it now goes to GPIO11/12, the LEDs, anyway).
- **Motor UART** (UART1 through the GPIO matrix) away from UART0's boot log on GPIO11/12.
- **GPIO15** stays spare so an N8R2 (PSRAM on GPIO15) can be fitted without changes.
- **U3 SHDN** (pin 5) to GND: never shut down; STB alone takes it off the bus.

## 4. Transceivers

- **U1 SN74LVC2G126DCUR** (C2652104, VSSOP-8 2.3 × 2 mm): dual 3-state buffer, active-high OE, the
  same two gates v2 used of its SN74AHC126 (TSSOP-14, half unused). Pins: 1 1OE `TTL_TXEN`, 2 1A
  `TTL_TX`, 6 1Y and 5 2A `TTL_DATA_INT`, 7 2OE `TTL_RXEN`, 3 2Y `TTL_RX`. Same logic, so no
  firmware change; I/O 5.5 V tolerant with Ioff (safe if a servo pulls the line to 5 V).
- **U2 SP3485EN:** as v2 (3.3 V). U1 and U2 with their pull resistors and ESD
  (D4 H5VLD3B C20615805, Preferred, SOD-323, 5 V bidirectional; D5 PSM712 C32677).
- **U3 TCAN3414DR** (C22396693, SOIC-8): 1 TXD, 2 GND, 3 VCC (+3V3, 100 nF + 1 µF), 4 RXD,
  5 SHDN (GND), 6 CANL, 7 CANH, 8 STB (GPIO10). 8 Mbit/s max, ±58 V bus fault, TXD dominant
  timeout 1.2–4.0 ms.
- **D6 Nexperia PESD2CANFD24V-TR** (C552486): CAN FD ESD, 5.2 pF typ / 6 pF max per line.
- **Termination:** R20 120 Ω 1% 0603 (C22787, 0.1 W; v2 used 0805) + JP5 solder jumper. No split-termination footprints
  (dropped 2026-11-14).
- **RS-485 bias:** none, as fitted on v2 (v2 had DNP 680 Ω footprints; v3 drops them). The SP3485
  receiver is fail-safe on an open bus; a terminated idle bus needs bias resistors in the cable.
- **CANH/CANL:** 120 Ω differential pair from U3 to J6, through D6, no stubs over a few mm.

## 5. Connectors

| Ref | Function | Part | LCSC | Notes |
|---|---|---|---|---|
| J1 | Power in | Same Sky (CUI) PJ-063AH barrel jack, 2.0 mm pin (fits 2.1 mm plugs), 24 V 8 A | C22434582 | **Hand-soldered by the user**, not in the JLC BOM (`design.HAND_SOLDER`). Buy: Digi-Key CP-063AH-ND (about 19k in stock 2026-11-14), LCSC C22434582 (about 331). DC-005 C16214 is the fallback, with a different footprint |
| J2 | Power in | KF128-5.08-2P screw terminal (as v2) | C474952 | |
| J3 | TTL, second port | JST B3B-EH-A, as J4 | C160259 | power pin = V_RAW. Next to J4, not necessarily on the edge (decided 2026-11-14) |
| J4 | TTL | JST B3B-EH-A (as v2) | C160259 | power pin = V_RAW |
| J5 | RS-485 | JST B4B-EH-A (as v2) | C160258 | power pin = V_RAW |
| J6 | CAN | DORABO DB125-3.5-3P-GN-S, 3.5 mm screw terminal | C466971 | `H L G`. Pluggable option: WJ15EDGRC-3.81-03P C8406 + plug WJ15EDGK-3.81-03P C8413 |
| J7 | USB | HRO TYPE-C-31-M-12 | C165948 | |

- **J3–J5 at 3 A:** one EH power pin each.
- **XL330 servos (3.7–6 V)** can now run from a 5 V input.

## 6. LEDs

| Ref | Function | Part | LCSC |
|---|---|---|---|
| D2 | STATUS | red 0603 | C2286 (Basic) |
| D9, D10, D11 | TTL, 485, CAN | yellow 0603 NCD0603Y2 | C89811 (Preferred). No Basic green 0603 exists; green C72043 is out of stock |
| D12, D13 | USR1, USR2 (GPIO25, GPIO26): reserved for future use, no firmware yet | yellow 0603 NCD0603Y2 | C89811 (same part, no extra fee) |

- **Placement (2026-11-15):** each bus LED sits by its connector (TTL left of J4, 485 under J5's left
  end, CAN under J6). STATUS, USR1 and USR2 sit in a row at the top-left edge.
- **Why GPIO25/26:** of the spares, they have no ADC or JTAG use, and the datasheet (v1.5, section 3)
  makes their strapping harmless here. GPIO25 only selects SDIO clock edges. GPIO26 only matters when
  GPIO27 is low, and the STATUS LED path holds GPIO27 high. GPIO2/3 went to RS-485 (2026-11-15), and GPIO15
  stays free for the PSRAM.

Separate LEDs kept over a multi-colour part (reviewed 2026-11-14): JLC has no Basic or Preferred multi-colour LED, so each option adds an Extended fee. Candidates if wanted later: TUOZHAN P4-1615RGYTCA1 (C2827305, red/yellow/green common cathode, no firmware change, 330 Ω on green, custom footprint), Worldsemi WS2812B-2020-V6 (C52917434, addressable, rated for 3.3 V, frees GPIO11/12).

1 kΩ series resistors (Basic). Silkscreen labels next to each.

## 7. Board

- **4 layers** (JLC standard), for the module's ground, the USB pair and the CAN FD pair: L2
  solid GND, L3 +3V3 and V_RAW pours.
- **Size:** 64 × 46 mm (2026-11-14), 11% less area than v2 (66 × 50). 55.8 × 37.6 mm (a Feetech UART
  board's size) and 62 × 46 mm were tried first and don't fit with parts on one side; 66 × 48 mm fitted
  before Q1 went to SOIC-8 and C2 to 6.3 × 5.4 mm.
- **Edges:**
  - left: MOD1, centred, antenna over a 17 × 5.6 mm edge notch (placement rule 6);
  - top: J4 on the edge with J3 right behind it, then J5;
  - right: J6 (CAN) upper, J2 (power) lower;
  - bottom: J7 USB-C, J1 barrel jack. Power enters at the bottom-right corner.
- **Mounting:** 4 × M3 at the corners, centres 3.5 mm in from each edge (57 × 39 mm apart).
- **Silkscreen:** the repository URL (CERN-OHL-W source location), `MOTOR V = INPUT V`, input
  range `4.5-24V`, connector pin labels.
- **Assembly:** all fitted SMT parts on top (single-side assembly); MOD1 consigned; THT: J1, J2, J3, J4,
  J5, J6. Bottom: five test pads (TP1, TP2 GND; TP3 CAN_TX, TP4 CAN_RX, TP5 CAN_STB). No DNP SMT
  footprints (dropped 2026-11-14).
- **Passive sizes (2026-11-14):** 0402 by default. Larger only where a rating or a Basic part needs it:
  - 0603: R5 9.1 kΩ and C8 6.8 nF (the Basic parts are 0603; 0402 ones are Extended), R18 47 Ω
    (series resistor on the TTL line, takes the surge before D4 clamps), R20, C10 100 nF 50 V and
    C11 10 µF (an 0402 10 µF keeps only about a third at 3.3 V);
  - 0805: C5, C6 (buck output, DC bias), R19 120 Ω (RS-485 termination, up to about 0.1 W);
  - 1206: C3 (10 µF 50 V at the buck input).
- **J8 spare-GPIO header (DNP):** 1 × 5, 2.54 mm, through-hole, between J4 and J5; pins 1 +3V3,
  2 IO25, 3 IO26, 4 IO15, 5 GND (1 × 7 with IO2/IO3 until 2026-11-15). Solder a header when needed.
  IO25 and IO26 are strapping pins and also drive the USR1/USR2 LEDs: nothing on J8 may pull them
  at reset.
- **LEDs:** bus LEDs by their connectors (TTL by J4, 485 by J5, CAN by J6); STATUS, USR1, USR2 in a row
  at the top-left edge.

## 8. JLC Extended parts (loading fee each)

Checked against JLC's parts data 2026-11-14:
- **Extended** (about $3.07 per type on Economic PCBA): U4 AP64200, L1, Q1, F1, U3 TCAN3414, D6,
  U1 SN74LVC2G126, C1, C2, J7 USB-C; through-hole J2, J3, J4, J5, J6 (hand-soldered: $3.58 per
  order plus per joint; whether the Extended fee also applies is unconfirmed). None of these has a
  Basic or Preferred equivalent with the same function and ratings.
  - D6: the Preferred H24VNT2B has 36 pF against 6 pF, too much for CAN FD.
  - U3: the only Preferred CAN transceiver (SN65HVD230) is classic CAN only.
- **Preferred** (no fee on Economic): DZ1, TVS1, U5 SRV05-4A (C20615829), D4 H5VLD3B, D9-D13.
- **Basic:** everything else, including D7/D8 B5819W (C8598), SW1/SW2, D2.
- **Supply risks:** MOD1 shows 0 at JLC (consigned anyway). J1 had 37 at JLC, so it is hand-soldered instead.

## 9. Firmware

- `firmware/include/boards/cereb_carrier_v3.h` from §3.1, `[env:cereb-carrier-v3]`.
- New: CAN FD (TDC, FD selectable, classic 1 Mbit/s default), STB control, the three interface
  LEDs, the V_RAW reading and low-voltage warning.
- Check the pinned Arduino-ESP32 3.3 / ESP-IDF 5.5 supports C5 chip revision v1.2.
- **CAN FD on the C5 (checked 2026-11-14):** two CAN FD controllers, ISO 11898-1:2015 (datasheet
  v1.5; TRM v1.1 ch. 38: protocol-compatible but not formally certified). IDF 5.5:
  `SOC_TWAI_SUPPORT_FD`, `data_timing` in `esp_twai_onchip.h`, which `can_bus.cpp` already uses.
  The TRM recommends the 80 MHz PLL clock (PLL_F80M_CLK) for data rates above 5 Mbit/s.

## 10. Open items

1. ~~C1, C2 part numbers and the input ceramics~~: done 2026-11-14 (sections 2.2, 2.3).
2. **Module sourcing:** check Mouser/Digi-Key; otherwise 10–20 from Espressif's store.
3. **CAN FD is first tested on v3 itself** (no FD transceiver to test with before; decided
   2026-11-14). The board stays useful if FD falls short: the TCAN3414 runs classic CAN, which
   the C5 already does on v2-C5. To debug FD on v3: test pads on `CAN_TX`, `CAN_RX` and
   `CAN_STB` for a logic analyzer.
4. ~~Antenna keep-out~~: done 2026-11-14, [placement rule 6](../placement.md).
5. **Placement:** first pass done 2026-11-14 (`tools/gen_pcb.py`), for review; then silkscreen, routing.
6. **J6 footprint:** the schematic uses KiCad's Phoenix PT-1,5-3-3.5-H; check it against the
   DB125-3.5-3P drawing (pin drill, body depth) before layout.

## 11. Design files

- `Cereb_v3_Carrier/`: KiCad 10 project. The schematic is generated:
  `python3 tools/gen_sch.py` (needs `sexpdata`) writes it from `tools/design.py`, the netlist.
- `python3 tools/gen_pcb.py` (KiCad's bundled Python) writes the board: outline, holes, placement, zones;
  nets come from `tools/design.py`.
- ERC: clean (until 2026-11-15 U1's 2Y and U2's RO shared `UART_RX`, one expected warning).
- Symbols: `../lib/gen_symbols.py` (AP64200 and v2's parts); Espressif's MINI-1 in
  `../lib/Espressif.kicad_sym` and `../lib/Espressif.pretty`.
