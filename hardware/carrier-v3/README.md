# Cereb v3 Carrier (planned)

The v2 carrier with these changes:
- **Module:** an Espressif **ESP32-C5-MINI-1** soldered directly to the board, replacing the Seeed XIAO ESP32-C3.
- **CAN:** the port is upgraded to **CAN FD**. It carries signals only (H, L, GND) on a 3-pin screw terminal; the arm brings its own supply.
- **Input:** **4.5–24 V** (v2: 6–48 V). It keeps running from a single Li-ion cell down to about 3.4 V.
- **Rails:** one 3.3 V rail, with no 5 V rail.
- **Ports:** **10 A** TTL and RS-485 ports powered from the input (v2: about 3 A).
- **New:** interface LEDs.
- **Goals:** a smaller board and a lower BOM cost.

## Why the ESP32-C5

| | ESP32-C3 (v2, XIAO) | ESP32-C5 (v3) |
|---|---|---|
| CAN | 1 TWAI controller, classic CAN only. FD frames are treated as errors | **2 TWAI controllers**, classic CAN and **CAN FD** |
| Wi-Fi | 2.4 GHz, Wi-Fi 4 | **Dual-band 2.4 + 5 GHz**, Wi-Fi 6 |
| USB | Serial/JTAG on GPIO18/19 | Serial/JTAG on IO13 (D−) / IO14 (D+) |
| Module | XIAO daughterboard | ESP32-C5-MINI-1: 15.4 × 21.3 × 2.4 mm, PCB antenna, 22 GPIO. Options: -N4 (4 MB flash) or -N8R2 (8 MB flash + 2 MB PSRAM). The MINI-1U (15.4 × 15.4 mm) has a W.FL/MHF IV connector for an external antenna |

- **CAN FD.** DaMiao motors (OpenArm, reBot B601-DM) support both classic CAN and CAN FD, and OpenArm's command-line tool defaults to CAN FD at 1 Mbit/s arbitration and 5 Mbit/s data ([openarm_can](https://github.com/enactic/openarm_can)). mjbots moteus needs FD. The C5 does it on-chip, so no external SPI CAN-FD controller (MCP2518FD) is needed.
- **5 GHz.** Teleop links on 2.4 GHz share the band with venue Wi-Fi, Bluetooth and other robots. 5 GHz has more non-overlapping channels and less congestion, which should cut latency spikes and packet loss at demos, hackathons and in labs. Keeping 2.4 GHz gives range and compatibility.

Sources:
- [ESP32-C5-MINI-1 datasheet](https://documentation.espressif.com/esp32-c5-mini-1_datasheet_en.html) (v1.4, 2026-09-14)
- [ESP-IDF TWAI, ESP32-C5](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c5/api-reference/peripherals/twai.html)
- [ESP-IDF TWAI, ESP32-C3](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/peripherals/twai.html)
- [ESP32-C5 boot mode selection](https://docs.espressif.com/projects/esptool/en/latest/esp32c5/advanced-topics/boot-mode-selection.html)

## Power targets

| | v2 | v3 target | Why |
|---|---|---|---|
| Input voltage | 6–48 V | **4.5–24 V**. Runs on down to about 3.4 V (single Li-ion cell, nice to have) | Most servo robots run from 5 V (Reachy Mini, LEAP Hand, Amazing Hand, GELLO, Koch leader: about 16% of open-source robots, weighted by popularity), 7.4 V or 12 V. Dynamixel Pro/P-series and Unitree-style RS-485 motors run at 24 V. 48 V was only needed to power CAN arms through J6 |
| TTL port | ~3 A (JP1 2.54 mm shunt; F2 5 A) | **10 A continuous**, from the input | ALOHA, XLeRobot, Open Duck Mini, Poppy and ToddlerBot average 3.5–5 A on one bus |
| RS-485 port | ~3 A (JP2 shunt; F3 5 A) | **10 A continuous**, from the input | OP3, OMY, OpenMANIPULATOR-P and Unitree-motor builds average 3–5 A |
| CAN port | 15 A on J6 (F4, XT30 2+2) | **No power**: CAN-H, CAN-L and GND only | CAN arms (PiPER, OpenArm, reBot) run at 24–48 V from their own supplies. Dropping the power path removes F4, the V_CAN copper and the XT30, and lets the input stop at 24 V |

The figures come from each robot's published specifications and bill of materials. With these limits every listed robot fits on average current. Several still have published supply ratings above 10 A: ALOHA, Open Duck Mini, Reachy Mini, Poppy, ToddlerBot, OP3, ROBOTIS MINI, ReactorX-200 and TonyPi. The ports therefore have to ride through short peaks above 10 A without tripping.

### Why a 24 V maximum

- **24 V, not 12 V:**
  - 24 V RS-485 motors need it.
  - A 12 V servo bus rises well above 12 V when servos regenerate while being back-driven or decelerating, so a "12 V" board would need parts rated about 30 V anyway.
- **24 V, not 48 V:** now that CAN arms bring their own supply, no port needs more than 24 V. Parts rated about 36–40 V cost and occupy less than v2's 100 V regulator and TVS.

### Input stage

- **One 3.3 V rail, no 5 V rail.** Every load runs at 3.3 V:
  - the C5;
  - the 74AHC126 (2–5.5 V);
  - the SP3485;
  - the 3.3 V CAN FD transceiver (see CAN FD below).

  This removes v2's LM5164 5 V buck, and the 5 V the earlier v3 plan needed for a TCAN1051GV/TCAN1042HGV. USB VBUS is sensed through a resistor divider.
- **3.3 V regulator: a buck from V_RAW, with no buck-boost.**
  - **Requirements:** rated for at least 36 V, input down to about 3 V, at least 1 A. The MINI-1 datasheet asks for a supply of at least 500 mA, and the transceivers and LEDs come on top.
  - **Dropout:** it must run at, or close to, 100% duty, so that below 3.3 V in it passes the input through instead of shutting down.
  - **Candidates:**
    - TI LM61440: 3–36 V, 4 A, 98% maximum duty, stretches on-time in dropout; LCSC [C3188034](https://www.lcsc.com/product-detail/C3188034.html). It's bigger than needed, so look for a lower-current sibling.
    - TI LM5166: 3–65 V, true 100% duty, but only 500 mA, which is too tight for Wi-Fi transmit peaks.

    Choose the final part on size, price and whether it is a JLC basic part.
- **Single Li-ion cell (nice to have):**
  - **What the logic sees:** a cell runs from 4.2 V down to 3.0 V. Above about 3.4 V the rail holds 3.3 V; below that it follows the cell down to the C5's 3.0 V minimum.
  - **Battery monitoring:** firmware reads V_RAW through a divider on an ADC pin, warns at low voltage and shuts down cleanly.
  - **No charger on the board.**
  - **Servos see the cell voltage,** so only servos rated that low work, such as the Dynamixel XL330/XC330 (3.7–6 V). The 7.4 V Feetech STS3215 doesn't.
- **Undervoltage lockout.** Set the regulator's EN divider to turn on at about 3.2 V, with hysteresis, so a sagging supply doesn't cycle the board. A 5 V supply sagging to 4.3 V under a stall still leaves the 3.3 V rail regulated.
- **Reverse-polarity FET.** The FET has to work from about 3 V up to 24 V:
  - **Low end:** at 3 V in, the gate only gets about −3 V. Choose a P-FET with on-resistance specified at V_GS = −2.5 V. The HSU8119 is only specified at −4.5 V.
  - **High end:** 24 V in is beyond the ±20 V gate limit of most P-FETs, so clamp the gate with a zener (about 12 V) and a series resistor.
  - **Ideal-diode controller instead:** if v3 uses one (spec W1), pick one that works down to about 3 V. The LM5050-1 starts at 5 V.
- **TVS.** v2's TVS clamps at about 93 V, for a 48 V input. Use a 24 V standoff part instead (SMBJ24A class). Check that its clamping voltage at the rated pulse current stays below the regulator's absolute maximum and the FET's V_DS rating. If it doesn't, choose a regulator with more headroom.
- **Supply sag.** At 5 V, a servo stall pulls V_RAW down through the cable, the fuse and Q1. Keep that path short and low-resistance, and add bulk capacitance on V_RAW sized for a 5 V input.

### 10 A TTL and RS-485 ports: what changes

- **Port power switch.** The 2.54 mm shunts (JP1/JP2) are rated about 3 A. Replace them with one of:
  - a high-current jumper or link rated 10 A or more;
  - a high-side switch rated 10 A or more at 24 V, with a GPIO enable. This also gives software on/off per port, but costs more.
- **Overcurrent protection.** Replace F2/F3 (5 A) with about 10 A slow-blow fuses, or use one input fuse sized for both ports (cheaper; see BOM cost). The fuse has to tolerate stall peaks of tens of milliseconds above 10 A.
- **Connectors.** JST EH (J4, J5) and 2.54 mm headers (J3) are rated about 3 A per pin, so 10 A can't go through one EH power pin. Options:
  - a separate high-current power connector per bus (XT30 or a screw terminal), keeping EH and the 2.54 mm header for data and small arms;
  - several connectors in parallel, each still limited to 3 A.
- **Copper.** 10 A needs about 4–5 mm of 1 oz outer copper, or pours on two layers stitched with vias. On a 4-layer board, an inner plane can carry it.
- **Input path.** F1, Q1 and the input connector carry the TTL and RS-485 ports only; CAN no longer adds to it. Size them for the realistic total, not 10 + 10 A. J1 (barrel jack) stays limited to 8 A and 24 V, which now matches the input range.

## CAN connector: 3-pin screw terminal

- **Pins:** CAN-H, CAN-L and GND, labeled `H L G` on the silkscreen.
  - **GND is required:** the transceivers on both ends need their grounds within the bus's common-mode range (about −2 to +7 V).
  - **No power pin:** the arm runs from its own supply.
- **Part:** a 3.5 mm pitch terminal block, which fits about 26–16 AWG. Ferrules on the wires make the clamp more reliable. A pluggable block (3.5 or 3.81 mm header plus plug) costs a little more, but lets the arm be unplugged without a screwdriver. Use it if the arm is connected and disconnected often.
- **Drop the JP6/JP7 H/L swap jumpers.** With a screw terminal the user swaps the two wires instead. This also removes the jumpers' stubs from the differential pair, which matters at FD data rates.
- **Arms whose cable carries power and CAN together.** DaMiao motors, PiPER and OpenArm use XT30(2+2) cables. Use a Y-cable, or break out the CAN pair and GND from the arm's cable: the supply goes to the arm, and H, L and GND go to Cereb. Document the wiring in the guide.

## CAN FD: PCB changes from v2

A CAN FD transceiver also runs classic CAN. The transceiver only converts TXD/RXD to CANH/CANL, and the controller picks the frame format. One FD-rated part therefore serves both:

| Mode | Arbitration phase | Data phase |
|---|---|---|
| Classic CAN 2.0 | up to 1 Mbit/s | same as arbitration (up to 1 Mbit/s) |
| CAN FD | up to 1 Mbit/s | up to 2, 5 or 8 Mbit/s, depending on the transceiver's rating. DaMiao and OpenArm use 5 Mbit/s |

### 3.3 V transceivers on 5 V arms

A 3.3 V transceiver works with arms whose motors use 5 V transceivers. CAN is differential, and ISO 11898-2 defines the bus levels, not the transceiver's supply:
- **Dominant:** at least 1.5 V between H and L.
- **Recessive:** about 0 V between them.
- **Receivers:** accept a common-mode voltage from about −2 to +7 V.

3.3 V transceivers that meet ISO 11898-2 drive the same levels, and mixed 3.3 V and 5 V buses are common. v2's SN65HVD230 is already a 3.3 V part, so the v2 CAN tests with real arms check this before v3.

Changes:

1. **Replace U3 (SN65HVD230, 1 Mbit/s max)** with a 3.3 V CAN FD transceiver: TI **TCAN3414DR**, on JLC as [C22396693](https://jlcpcb.com/partdetail/TCAN3414DR/C22396693), an extended part.
   - Supply: 3.0–3.6 V, from the single 3.3 V rail.
   - Rate: 8 Mbit/s maximum, with EMC certified up to 5 Mbit/s.
   - Bus fault protection: ±58 V, enough for 48 V arms.
   - Its logic I/O is 3.3 V, the same as the C5's, so it needs no VIO pin.
   - Put its standby and shutdown pins on GPIOs with pulls, so the transceiver stays off the bus until firmware is ready.
   - The automotive TCAN3404-Q1 is a pin-compatible fallback.
2. **Replace D6 (NUP2105L)** with a low-capacitance CAN FD ESD diode. Nexperia PESD2CANFD24V-TR ([C552486](https://www.lcsc.com/product-image/C552486.html)) is out of stock on LCSC. Second sources in stock are JSMSEMI PESD2CANFD24V-TR-JSM ([C53113885](https://www.lcsc.com/product-image/C53113885.html)) and TECH PUBLIC PESD2CANFD24LT-QR ([C53340823](https://www.lcsc.com/product-image/C53340823.html)); check their capacitance matches. Line capacitance and its mismatch between H and L matter more at 5 Mbit/s.
3. **Termination:**
   - keep the 120 Ω + solder-jumper option;
   - consider split termination (2 × 60 Ω plus 4.7 nF to GND) for better EMC at FD data rates.
4. **CANH/CANL routing:** run them as a 120 Ω differential pair, kept short from the transceiver to the terminal, with no stubs longer than a few mm.
5. **Optional second CAN port.** The C5 has two TWAI controllers. A second transceiver and terminal block would let one node run two buses, for example one per arm in a bimanual setup, or legs split across buses. That doubles the motor count per node; since the arms bring their own power, it adds no power copper.
6. **Firmware:**
   - enable transmitter delay compensation (TDC) for the FD data phase;
   - make classic CAN or FD selectable per bus;
   - default to classic 1 Mbit/s so CyberGear, RobStride, AgileX PiPER and CubeMars keep working.

## Interface LEDs

- **Parts:** three 0603 LEDs, labeled `TTL`, `485` and `CAN` on the silkscreen, each on its own non-strapping GPIO through a resistor. These are JLC basic parts.
- **Patterns:**
  - steady: the selected motor bus;
  - blinking: Configuration Mode;
  - flicker: bus traffic.
- **Run-mode feedback:** the LEDs also fill the gap noted in [docs/roadmap.md](../../docs/roadmap.md), that the BOOT-button run-mode choice has no LED to show it.
- **Why not one RGB LED:** WS2812-type parts mostly need more than 3.3 V.

## Board size

Where the space comes from, compared with v2:
- the XIAO, replaced by the MINI-1 soldered directly to the board;
- the CAN power path: the XT30, F4 and the V_CAN copper;
- one regulator instead of two, with no 5 V rail;
- 36–40 V parts instead of 100 V parts, so a smaller TVS and inductor;
- the JP6/JP7 swap jumpers;
- 0402 passives where current allows.

What still sets the size:
- the two 10 A ports' copper and power connectors;
- the antenna keep-out at one board edge.

A 4-layer board is cheap at JLC. It lets inner layers carry the 10 A and ground, which helps the board shrink.

## BOM cost

- **JLC basic parts.** JLC charges a loading fee for each unique extended part in an order, and the fee often costs more than the part. Count the unique extended parts and use basic parts for passives, LEDs, diodes and common FETs. The C5 module, the regulator and the CAN FD transceiver are likely to stay extended.
- **One input fuse** for the whole board instead of a fuse on each port. 10 A eFuses are expensive; keep them only if software on/off per port is wanted.
- **Savings from the decisions above:**
  - the XIAO (about $5), replaced by the module plus USB-C and ESD parts;
  - the 5 V regulator;
  - the CAN power parts;
  - 100 V parts, replaced by 36–40 V parts;
  - the swap jumpers;
  - the XT30 on the CAN port, replaced by a terminal block.
- **Module:** use the MINI-1-N4 unless the firmware needs PSRAM.

## Starting the design

1. Copy `../carrier-v2/Cereb_v2_Carrier/` and `../carrier-v2/tools/` here, then rename the project files to `Cereb_v3_Carrier.*`. Update the `Cereb_v2_Carrier` names in the scripts to match.
2. Add the ESP32-C5-MINI-1 symbol and footprint and the CAN FD transceiver to `../lib/`. Keep the XIAO parts, since v2 uses them.
3. Write `spec.md` covering only what changes from [v2's spec](../carrier-v2/spec.md).

## What the board must now provide

The XIAO module supplied these itself. v3 has to include them on the board:

- **3.3 V regulator** from V_RAW, at least 1 A, for the module, the 74AHC126, the SP3485, the CAN transceiver and the LEDs. Size it for the C5's Wi-Fi transmit peaks (see Input stage).
- **USB-C** wired to IO13 (D−) and IO14 (D+) for flashing and USB CDC, with ESD protection and the CC pull-downs.
- **EN/reset circuit**: RC on EN, plus an optional RESET button.
- **BOOT button on GPIO28**, with a 10 kΩ or stronger pull-down when pressed (the internal pull-up is about 45 kΩ). Keep GPIO27 high at reset: GPIO27 = 0 with GPIO28 = 0 is an invalid strapping state. The firmware uses BOOT for run-mode selection, so move that from GPIO9 to GPIO28.
- **V_RAW sense divider** on an ADC pin, for battery and supply monitoring.

## Watch items

- **GPIO choice.**
  - Pick GPIOs directly; XIAO D-pin names no longer apply.
  - Keep the C5 strapping pins off the motor buses and LEDs: GPIO2 (MTMS), GPIO3 (MTDI), GPIO7, GPIO25, GPIO26, GPIO27 and GPIO28. This list is from the [ESP32-C5 datasheet](https://documentation.espressif.com/esp32-c5_datasheet_en.html) v1.5, Table 3-1, which says "GPIO26, GPIO27, and GPIO28 control the boot mode". The ESP-IDF GPIO page that leaves GPIO26 out is wrong.
  - Also keep USB IO13/IO14 and the flash and PSRAM pins free.
- **CAN FD data-phase limit.** Neither ESP-IDF nor the [C5 TRM](https://documentation.espressif.com/esp32-c5_technical_reference_manual_en.pdf) (v1.1, ch. 38) states a maximum. The TRM recommends the 80 MHz PLL clock for data rates above 5 Mbit/s, which implies about 16 Mbit/s in theory. In practice the transceiver (TCAN3414: 5 Mbit/s certified, 8 Mbit/s maximum) sets the limit. Confirm 5 Mbit/s on a dev kit before layout.
- **ESP-NOW on 5 GHz.** Cereb's wireless link is ESP-NOW. The [ESP-IDF ESP-NOW page for the C5](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c5/api-reference/network/esp_now.html) lists 5 GHz peer channels 36–177, and peers must share one channel. Prefer the non-DFS channels 36–48. Still to test on a dev kit: latency and range against 2.4 GHz, and how firmware selects the band (`esp_wifi_set_band_mode()`).
- **Antenna keep-out.** Put the module's antenna at a board edge, with no copper on any layer under or around it, per Espressif's MINI-1 datasheet. The PCB antenna has to work at both 2.4 and 5 GHz, so follow the keep-out exactly. Consider the MINI-1U with an external antenna if the board sits inside a metal arm base. Add this rule to [`../placement.md`](../placement.md).
- **Availability.**
  - The ESP32-C5-MINI-1-N4 is on JLCPCB as [C50346179](https://jlcpcb.com/partdetail/52960006-ESP32_C5_MINI_1N4/C50346179): an Extended part, Standard assembly only. Stock and price weren't shown on the page, so check them in the JLCPCB parts search before ordering.
  - The larger ESP32-C5-WROOM-1 is [C42441836](https://www.lcsc.com/product-detail/C42441836.html), with a -N16R8 variant [C53054799](https://www.lcsc.com/product-detail/C53054799.html), if the MINI-1 runs short.
  - Check JLC stock for the TCAN3414DR and the chosen regulator before layout.
- **Firmware.**
  - Add `firmware/include/boards/cereb_carrier_v3.h` and an `[env:cereb-carrier-v3]` build env.
  - The C5 needs ESP-IDF 5.5 or later, so check the PlatformIO platform version.
  - Add the LED patterns and the V_RAW low-voltage warning.
