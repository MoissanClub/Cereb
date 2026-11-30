# Project Cereb v2: Universal Robotic Motor Controller & Wireless Bridge
## Hardware Architecture & Custom PCB Specification (KiCad 10)

> **Revision B (2026-10-14).** Changed from Rev A after design review (the Rev A original is in git history, if committed). Changes are marked **[B]**. Items marked **[TBD]** need confirmation before layout and ordering.

---

## 1. Project Overview & Vision

**Cereb v2** is a miniature, universal smart motor controller and wireless teleoperation node for robotics. It puts the three dominant motor bus standards on one compact carrier PCB:

1. **3-Pin Half-Duplex TTL Serial:** ROBOTIS Dynamixel (XL330, XC330, AX-12A), Feetech (STS3215 on LeRobot SO-100 / SO-101), Waveshare ST/SC, Hiwonder (LX-16A).
2. **4-Pin Differential RS-485:** Dynamixel XM430-R, XH430-R, XH540-R (ALOHA / Trossen), Unitree motors.
3. **CAN Bus (CAN 2.0B):** QDD actuators: Seeed reBot Arm B601 (DaMiao & RobStride), Xiaomi CyberGear, CubeMars AK, MyActuator, ODrive.

### Core Design Philosophy
* **Single Power Entry:** One DC input powers logic and motors.
* **Dual Power Input Connectors:** 5.5×2.1 mm DC barrel jack and 5.08 mm screw terminal in parallel (Waveshare-compatible). **[B]** The barrel jack is limited to about 5 A. High-current CAN loads must use the screw terminal.
* **Modular Compute Core:** Seeed Studio XIAO ESP32-C3 daughterboard (socketed or castellated SMD).
* **Input Voltage Range:** **5.0 V – 48 V nominal** (5–6 V works in buck dropout, but is outside the LM5164 datasheet guarantee; see §2.2.3) (54.6 V max = fully charged 13S). **[B]** All parts on V_RAW are rated ≥ 60 V and the buck is rated 100 V.
* **[B] Per-Port Motor Power Gating:** Each bus (TTL, RS-485, CAN) receives V_RAW only through its own fuse and power-enable jumper. With a 48 V supply, 48 V cannot reach a 12 V servo unless the user deliberately installs that jumper.
* **Battery Voltage Telemetry:** High-voltage divider into an ADC1 pin.
* **JLCPCB SMT:** LCSC codes on all SMT parts.

---

## 2. Power Architecture

### 2.1 Power Distribution

```
 [J1 DC Jack] ══╦══ [J2 Screw Terminal]
                ║  VIN_CONN
             [F1 main fuse 15 A]
                ║  VIN_F
     [Q1 P-FET reverse-polarity, 100 V, gate zener clamp]
                ║  V_RAW (6–54.6 V)
   ┌────────────╫───────────────┬──────────────┬───────────────┬──────────────┐
 [TVS1 SMBJ58A] [C_BULK 470µF]  [R1/R2 ADC div] [U4 LM5164 buck] │              │
                                    │           │ +5V_BUCK       │              │
                               VOLT_SENSE→D2   [D1 SS34]        │              │
                                                │ +5V_MCU→XIAO 5V│              │
                                          (XIAO LDO) +3V3        │              │
                                                                 │              │
          [F2 + JP1]→V_TTL→J3/J4   [F3 + JP2]→V_485→J5   [F4]→V_CAN→J6     
```

### 2.2 Key Power Specifications

1. **XIAO 3.3 V LDO budget:** unchanged. Peak load is about 390 mA against the 500 mA SGM2212. The carrier adds 10 µF (0805) + 100 nF (0603) on +3V3.
2. **Anti-backfeed:** SS34 (D1). Anode to +5V_BUCK, cathode to XIAO 5V (+5V_MCU).
3. **[B] Logic buck: TI LM5164DDA** (6–100 V in, 1 A, synchronous COT, HSOP-8 with exposed pad). It replaces the LMR16006 for these reasons:
   * The LMR16006 is rated 60 V (65 V abs max), but a 58 V TVS clamps at about 93 V, so the TVS can't protect it.
   * The LMR16006**Y** switches at 2.1 MHz. At 48 V→5 V that needs about 48 ns on-time, which is below the part's minimum, so it can't regulate.
   * The LMR16006 is non-synchronous and needs an external catch diode that Rev A left out.
   * LM5164 design values (verify with TI WEBENCH / datasheet before layout):
     * V_OUT = 1.2 V × (1 + R_FBT/R_FBB): R_FBT = 30 kΩ, R_FBB = 10 kΩ → 4.80 V (JLC Basic values; XIAO 5V pin ≈ 4.4 V after D1)
     * R_ON = 24 kΩ → f_SW ≈ 500 kHz (4.8 V × 2500 / 24 k). Min on-time at 48 V ≈ 208 ns, which is fine.
     * L1 = 22 µH, ≥ 1.5 A sat, 4×4 to 5×5 mm shielded
     * C_BST = 2.2 nF; C_IN = 2.2 µF/100 V (1210) + 100 nF/100 V; C_OUT = 2 × 22 µF/10 V
     * Type-3 ripple injection: R_A = 15 kΩ (SW→node), C_A = 3.3 nF (node→V_OUT), C_B = 100 pF (node→FB)
     * EN/UVLO divider: 100 kΩ / 49.9 kΩ → turns on at ≈ 4.5 V
     * **5–6 V input [B]:** below 6 V the LM5164 runs at ≈100% duty (dropout). Estimated output is ≈ 4.9 V at 100 mA and ≈ 4.6 V at 390 mA, which is ≈ 4.2–4.5 V at the XIAO 5V pin after D1, so the 3.3 V LDO still regulates. This is not guaranteed by the datasheet; check it on the bench.
4. **[B] Reverse-polarity P-FET Q1:** Rev A's AO4459 is a −30 V part and would fail at 48 V. Q1 must have **V_DS ≥ −100 V** with low R_DS(on) at V_GS = −6 V. The candidate is Vishay SUD50P10-43L (DPAK) **[TBD, confirm LCSC stock]**. Add zener DZ1 (15 V, cathode to source, anode to gate) and R_G = 100 kΩ from gate to GND, because V_GS max is ±20 V.
   * At 6 V input the FET only gets V_GS ≈ −6 V. Check R_DS(on) at that V_GS.
5. **[B] TVS1: SMBJ58A, unidirectional**, after Q1 (V_RAW to GND). Its 58 V standoff is above 54.6 V and its ≈ 93 V clamp is below the LM5164's 100 V rating. Rev A's SMAJ58CA was bidirectional, which is unnecessary on a DC rail, and the SMA package is too small for motor-regen energy.
6. **[B] Bulk capacitor:** 1 × 470 µF 63 V **polymer** through-hole (Ø10 × 17 mm, C1, C49232909): 18 mΩ, 4.1 A ripple. It replaces Rev A's 470 µF electrolytic and the interim 2 × 220 µF SMD. SMD 470 µF 63 V parts start at Ø16 mm, so they save no area. It is the only through-hole part on the power path besides the connectors, and can be hand-soldered. It also damps hot-plug ringing, which can otherwise reach 2× V_IN.
7. **[B] Fuses:** F1 main 15 A. Per-port: F2 (TTL) 5 A, F3 (RS-485) 5 A, F4 (CAN) 15 A. All must be rated ≥ 63 V DC. **[TBD: exact fuse parts.]**
8. **[B] Port power jumpers:** JP1 (TTL) and JP2 (RS-485) are 2-pin 2.54 mm headers with shunts, rated about 3 A. CAN has no jumper (see §3.4).
9. **[B] External 5 V supply (XL330 / UBEC):** Rev A said 5 V could be fed into the main jack. That does not work: the buck drops out below about 6 V and D1 drops another 0.4 V, so the XIAO would get about 4 V or less. Instead, feed 5 V servos through their own supply, with JP1 removed and power going straight to V_TTL. **[TBD: add a separate V_TTL input terminal?]**
10. **[B] Battery monitor:** R1 = 100 kΩ (V_RAW→VOLT_SENSE), R2 = 4.7 kΩ (to GND), C = 100 nF across R2. 48 V → 2.15 V and 54.6 V → 2.45 V, both within the ADC's 11 dB (≈ 2.5 V) range. **VOLT_SENSE moves to XIAO D2 (GPIO4, ADC1_CH4).** GPIO10 has no ADC.

---

## 3. Schematic Netlist & Pin Allocation

### 3.1 XIAO ESP32-C3 Mapping [B: shared UART, one interface active at a time]

TTL (U1) and RS-485 (U2) share one UART. This works because both receiver outputs (74AHC126 2Y and SP3485 RO) go high-impedance when disabled. CAN stays on its own pins: the SN65HVD230 R output is always driven, and a LOW on D jams the bus.

| XIAO | GPIO | Net | Connected To | Boot default |
| :--- | :--- | :--- | :--- | :--- |
| D0 | 2 | `CAN_TX` | U3.1 (D) | 10k pull-up (strapping pin, bus recessive) |
| D1 | 3 | `CAN_RX` | U3.4 (R) | |
| D2 | 4 | `VOLT_SENSE` | R1/R2 node | ADC1_CH4 |
| D3 | 5 | `RS485_RE_N` | U2.2 (~RE) | 10k pull-up → RS-485 receiver off |
| D4 | 6 | `RS485_DE` | U2.3 (DE) | 10k pull-down → RS-485 driver off |
| D5 | 7 | `TTL_TXEN` | U1.1 (1OE) | 10k pull-down → TTL driver off |
| D6 | 21 | `UART_TX` | U1.2 (1A) + U2.4 (DI) | |
| D7 | 20 | `UART_RX` | U1.6 (2Y) + U2.1 (RO) | 10k pull-up |
| D8 | 8 | `STATUS_LED` | 3V3 → 1k → LED → pin (active-low) | Strapping pin must read HIGH. The LED and resistor double as the pull-up |
| D9 | 9 | `PAIR_BTN` | SW1 to GND | Also the XIAO BOOT button |
| D10 | 10 | `TTL_RXEN` | U1.4 (2OE) | 10k pull-down → TTL receiver off. Used to drop TX echo |
| 3V3 / GND / 5V | — | `+3V3` / `GND` / `+5V_MCU` | | |

**Firmware rules:**
* Enable at most one receiver: either TTL_RXEN HIGH or RS485_RE_N LOW, never both.
* TTL TX: TTL_TXEN=1 and TTL_RXEN=0 (no echo). RX: TTL_TXEN=0 and TTL_RXEN=1.
* RS-485: DE and ~RE are separate pins, so echo can be dropped the same way.
* At boot every driver and receiver is off, so the ROM boot log on GPIO20/21 never reaches a motor bus.

Footprint: `Cereb:XIAO-ESP32-C3-DIP-SMD`, Seeed's official hybrid footprint (from OPL_Kicad_Library). The XIAO can be soldered flat by its castellations or on pin headers. Underside pads 15–22 were removed because they are unused and would get solder paste under a header-mounted module. Keep the area under the module free of top-side parts.

### 3.2 Transceivers

**U1 SN74AHC126PWR (TSSOP-14, 3.3 V):** 1OE=TTL_TXEN, 1A=UART_TX, 1Y and 2A=`TTL_DATA_INT`, 2OE=TTL_RXEN, 2Y=UART_RX. R17 4.7k pull-up on TTL_DATA_INT. R18 47 Ω to connector net `TTL_DATA`. D4 PESD5V0S1BA ESD diode. Gates 3/4: inputs to GND, outputs NC.

**U2 SP3485EN:** 120 Ω R19 + JP4 termination. D5 PSM712 ESD. R21/R22 680 Ω fail-safe bias resistors fitted but DNP.

**U3 SN65HVD230DR:** Rs=GND (high speed). Vref NC. 120 Ω R20 + JP5 termination. D6 NUP2105L ESD. **JP6/JP7 CAN H/L swap jumpers** (default straight), because H/L order differs between vendors. Seeed documents that some hosts are reversed relative to DaMiao motors.

**D2 status LED [B]:** plain red 0805 LED, active-low on GPIO8 (replaces the WS2812B).

### 3.3 Motor Connectors [B: researched]

| Ref | Bus | Connector | Pinout | Source |
| :--- | :--- | :--- | :--- | :--- |
| J3 | TTL | 2.54 mm 1×3 header (fits Feetech 5264-3P) | 1 GND, 2 V_TTL, 3 DATA | Feetech STS3215 datasheet |
| J4 | TTL | JST B3B-EH-A | 1 GND, 2 V_TTL, 3 DATA | ROBOTIS e-Manual (XL330 / X-series TTL use EHR-03; **not** GH) |
| J5 | RS-485 | JST B4B-EH-A | 1 GND, 2 V_485, 3 D+, 4 D− | ROBOTIS e-Manual (X-series -R, EHR-04) |
| J6 | CAN | Amass XT30PW(2+2)-M (footprint `Cereb:CONN-TH_4P-XT30PW-M`, `lib/gen_footprints.py`; pads as LCSC C19268030) | 1 V_CAN (outer power pin), 2 GND, 3 CAN_H, 4 CAN_L | DaMiao DM-J4310 manual (motor side: VCC, GND, CAN_L, CAN_H) |

Note: the XL330 is rated 3.7–6.0 V, so it can't run from V_RAW (6 V minimum, and 2S is 8.4 V when full). Leave JP1 open and power it externally.

### 3.4 Port power
* F2 (5 A) → JP1 shunt → V_TTL, and F3 (5 A) → JP2 shunt → V_485. Fit a shunt only when the motor rating is ≥ V_RAW. 2.54 mm shunts are rated about 3 A.
* F4 (15 A) → V_CAN, always on. CAN QDD motors only report undervoltage at low supply, and no shunt can carry 15 A.
* Main F1 15 A. J1 is a CUI PJ-063AH barrel jack, rated **8 A but 24 V max**. Above 24 V, use J2 (KF128, 24 A, 250 V) only. Mark this on the silkscreen.

---

## 4. Bill of Materials

The authoritative BOM is the schematic: every part has `LCSC` and `MPN` fields. Codes were checked against the JLCPCB parts API on 2026-10-14.

**Rev A codes that were wrong:**
* C842280 is TSSOP, not SOIC; replaced by C132984.
* C496619 had 0 stock; replaced by C12084.
* C136657 is a JST SH connector; replaced by C16214.
* C8455 is a 3.5 mm spring terminal; replaced by C474952.
* C318884 is 5.1 mm, not 3×4 mm. It is kept (Basic part) with a 5.1 mm footprint.
* C498730 is a connector housing, not an inductor; replaced by C68434.

| Ref | Part | LCSC |
| :--- | :--- | :--- |
| U1 | SN74AHC126PWR (TSSOP-14) | C132984 |
| U2 | SP3485EN-L/TR | C8963 (Basic) |
| U3 | SN65HVD230DR | C12084 |
| U4 | LM5164DDAR | C477928 |
| Q1 | **HSU8119** (Huashuo, −80 V, 17 mΩ max @ −4.5 V, V<sub>GS</sub> ±20 V, TO-252, drop-in) [B, 2026-10-15]; was SQD40P10-40L C141570 | C22359256 |
| DZ1 | BZT52C15 15 V (Preferred Extended) | C19077412 |
| TVS1 | SMBJ58A-13-F | C135085 |
| D1 | SS34 | C8678 (Basic) |
| D2 | Red LED 0805 | C84256 (Basic) |
| D4 / D5 / D6 | PESD5V0S1BA / PSM712 / NUP2105L | C19224 / C32677 (Basic) / C14486 |
| F1, F4 / F2, F3 | JFC2410 15 A / 5 A (check DC breaking capacity) | C136393 / C136387 |
| L1 | Sunlord SWPA5040S220MT 22 µH | C68434 |
| C1 | 470 µF 63 V 12.5×25 | C371297 |
| C3 / C4 | 2.2 µF 100 V 1210 / 100 nF 100 V 0805 | C86054 / C28233 (Basic) |
| J1 / J2 | DC-005 / KF128-5.08-2P | C16214 / C474952 |
| J4 / J5 / J6 | B3B-EH-A / B4B-EH-A / XT30PW(2+2)-M.G.B | C160259 / C160258 / C19268030 |
| JP1, JP2 | 1×2 2.54 header + shunt | C492401 + C100114 |
| SW1 | TS-1187A-B-A-B 5.1×5.1 mm (Basic). Footprint `Cereb:SW_TS-1187A_5.1x5.1mm` uses diagonal pads 1/4 as the switch terminals | C318884 |
| Other R/C | Generic 0603/0805/1206 | JLC Basic parts, to be assigned at BOM export |

## 4A. PCB Stackup & Assembly [B]

* **4-layer, 1.6 mm, JLC standard (1 oz outer / 0.5 oz inner).** Board **66 × 50 mm** with 4 × M3 non-plated mounting holes (H1–H4, 3.5 mm from each corner; not tied to GND, to avoid chassis ground loops).
* **Passive sizes:**
  * **0402** for logic and small-signal parts: R6, R8, R10–R17, C5–C7, C11–C14.
  * **0603/0805** where voltage needs it: R1, R3, R4 and R5 on V_RAW; R9 sees the switch node (up to ≈ 43 V); R7 because there is no Basic 30 k in 0402.
  * **0603:** C2 (sense filter), R18 (TTL series), R21/R22 (bias, DNP). **0805:** R19/R20 (120 Ω terminations). **0805/1206/1210:** the bulk ceramics.
  * L1: components, signals, high-current pours (V_RAW → fuses → connectors)
  * L2: solid GND, never cut
  * L3: V_RAW / V_CAN pour in parallel with L1, plus +3V3 / +5V islands
  * L4: GND pour and a few signal escapes, no components
* **All SMT on the top side** (one-sided JLC assembly).
* **Through-hole parts:** J1, J2, J3, J4, J5, J6, JP1, JP2, C1, and MOD1 if mounted on headers. Use JLC THT assembly or hand-solder them.
* Current paths of 15 A need ≈ 7–8 mm of 1 oz copper per layer, so pour them on both L1 and L3 and stitch with vias.

## 4B. JLCPCB Cost Estimate (2026-10-14, USD, excludes shipping/tax)

Inputs: 43 unique BOM lines (22 Extended, 12 charged SMT), ≈140 SMT joints and ≈19 THT joints per board. Parts cost ≈ $9.40 per board: SMT $6.33, THT $3.05. The XIAO ESP32-C3 (≈ $5) is supplied by you. 4-layer 50×38 mm bare PCB ≈ $8–15 for 5–10 pcs (**unconfirmed, check cart.jlcpcb.com/quote**).

| Scenario | 5 boards | 10 boards |
| :--- | :--- | :--- |
| **A. Economic SMT only**, you solder THT + XIAO (setup $8.18, stencil $1.53, 16 × $3.07 Extended loading) | ≈ $100 + $15 THT parts ≈ **$23/board** | ≈ $136 + $31 THT parts ≈ **$17/board** |
| **B. Standard incl. THT** (setup $25.56, stencil $8.21, $1.53 × 43 loading, THT $0.0164/joint, $3.58 hand-solder labor) | ≈ **$165 ($33/board)** | ≈ **$215 ($21/board)** |
| At ~100 boards (scenario A) | — | ≈ $17–19/board including the XIAO |

**Cost notes:**
* Extended-part loading fees dominate small runs: 12 Extended SMT parts charged × $3.07 ≈ $37 per order. U3 SN65HVD230DR and DZ1 BZT52C15 are JLC *Preferred Extended*: no loading fee on Economic assembly. R6/R7 are now Basic (24 k C23352, 30 k C22984).
* LCSC minimum order quantities and attrition add a few dollars at qty 5.
* Check whether Economic assembly is offered for 4-layer boards at quote time; if not, use Standard.
* The PJ-063AH (C22434582) has only ≈ 321 in stock, so buy early.
* The SMD 220 µF bulk cap C46550422 has no ESR spec, only 225 mA ripple at 120 Hz. For heavy motor regen, use C54321631 (25 mΩ, 10×13.5 mm, $0.42) instead.

## 5. Mass-Production Migration (ESP32-C3-MINI-1)

Unchanged, with the **[B]** remap applied: use the §3.1 pin table as-is. Add a 3.3 V ≥ 500 mA LDO from +5V_BUCK. The LM5164 can supply up to 1 A.

---

## 5A. Watch Items for Future Spins

### W1. Q1 reverse-polarity P-FET dissipation at high current (Rev B accepted as-is)
* **Issue:** the original Q1 (SQD40P10-40L, 48 mΩ @ −4.5 V) would dissipate ≈ 9–10 W at the reBot B601-RS's full 12.5 A.
* **Update (2026-10-15):** Q1 is now the **HSU8119** (17 mΩ max @ −4.5 V). At 12.5 A it dissipates ≈ 2.7 W at 25 °C and ≈ 3.5–4 W hot, since R<sub>DS(on)</sub> rises ≈ 1.5× by 100 °C. That is much better but still warm in a DPAK at full arm current, so keep the bring-up measurement. Its large gate (C<sub>iss</sub> 13.3 nF) and R3 = 100 k give a ≈ 1–2 ms turn-on, which softens inrush into C1. The input range is now specified as ≤ 48 V.
* **Rev B decision:** keep the P-FET. During bring-up, measure Q1's temperature at the real arm load.
* **Preferred fix for the next spin:** an ideal-diode controller with an N-FET:
  * TI **LM5050MKX-1** (C473393, 5–75 V, 100 V abs max, built-in charge pump, so it still works at 5 V input)
  * Infineon **BSC070N10NS5** (C534364, 100 V, 7 mΩ, 5×6 mm), which dissipates ≈ 1.1–1.5 W at 12.5 A
  * Side effects:
    * It blocks reverse current, so motor-braking energy stays on V_RAW. Keep the TVS and bulk caps, and consider SMCJ58A.
    * Move the input TVS ahead of the controller as a bidirectional **SMBJ58CA**, because the LM5050's 100 V abs max is close to the SMBJ58A's ≈ 93 V clamp.
* **Rejected alternative:** a low-side N-FET in the GND return. Its gate drive is insufficient at 5 V input, and it breaks ground continuity.

* **Alternative fix (preferred if on-board on/off is wanted): a 100 V hot-swap controller with an N-FET**, e.g. TI **LM5069** with a BSC070N10NS5-class FET. It replaces F1 and Q1 as one circuit and provides:
  * electronic on/off from a small button or GPIO. A mechanical 48 V DC / 12.5 A switch would be too large for the board, and the current P-FET can't be used as a switch because its body diode still conducts when it is off.
  * inrush limiting into C1/C15 and the motor-side capacitance
  * a resettable electronic circuit breaker (adjustable current limit and fault timer) instead of the fuse
  * low loss at 12.5 A (≈ 1.1–1.5 W)
  * Reverse-polarity protection still needs separate handling (a second back-to-back FET or a controller with reverse blocking). Check this when selecting the part.
* **Rev B power switching:** no on-board power switch. Use an inline DC-rated e-stop/switch on the supply cable. In firmware, SW1 long-press = soft motor-disable (CAN "disable" to all motors).

### W2. CAN H/L swap jumpers (JP6/JP7)
* They are kept for the first spin because XT30(2+2) has no standard H/L order, and the J6 CAN_H/CAN_L pad assignment was inferred from the DaMiao manual's picture. Default is straight through (1–2 bridged).
* Once the board is verified with a reBot arm, the jumpers can be removed in a later spin.

### W3. Other bring-up checks
* LM5164 behavior at 5–6 V input (dropout, outside the datasheet guarantee).
* V_RAW overshoot during hard motor braking (TVS1 and C1/C15 absorb it).
* XT30(2+2) and TS-1187A footprints: pads from the LCSC data (outlines redrawn 2026-11-10, pads unchanged): check them against the parts.

## 6. Open Items
1. Check the J6 converted footprint against the Amass datasheet (pin 1 = outer power pin = V_CAN).
2. Check LM5164 component values in WEBENCH.
3. Check the 2410 fuses' DC breaking capacity at 54.6 V.
4. Assign LCSC codes for generic passives.
