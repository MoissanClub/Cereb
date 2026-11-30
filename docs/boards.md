# Boards and hardware

The Cereb carrier board (ESP32-C3 + 74AHC126 buffer: §2, the original spec's hardware
section), and every board the firmware supports (§6.7).

**Carrier v1 was not a PCB.** It was the §2 circuit built by hand on a breadboard or perfboard,
with a Seeed XIAO or SuperMini ESP32-C3 plugged in: the prototype. Its firmware builds
(`esp32-c3-xiao`, `esp32-c3`) were removed on 2026-11-29. §2 stays as the design of the TTL
stage, which carrier v2 keeps; the GPIO numbers in §2.3 are the prototype's. Carrier v2 is the
first fabricated board (`cereb-carrier-v2-c3`, `cereb-carrier-v2-c5`). Pins per board are in
`firmware/include/boards/`. KiCad sources for the Cereb carrier boards are in
[`hardware/`](../hardware/README.md).

## 2. Hardware Architecture & Electrical Schematic

### 2.1 Component Bill of Materials (BOM)
* **MCU:** ESP32-C3 SuperMini / Mini (160 MHz 32-bit RISC-V, native USB CDC/JTAG, Wi-Fi 4, BLE 5.0, 4MB Flash).
* **Buffer IC:** SN74AHC126N or SN74HC126N (PDIP-14 or SOIC-14 quad tri-state buffer).
* **Pull-Up Resistor:** $2.2\text{ k}\Omega\text{ to }4.7\text{ k}\Omega$ ($\frac{1}{4}\text{W}$) between DATA and 3.3V (sharper rise times at 4 Mbps).
* **Decoupling Capacitors:**
  * $0.1\,\mu\text{F}$ ceramic capacitor across buffer $V_{CC}$ and $GND$.
  * $470\,\mu\text{F}\text{ to }1000\,\mu\text{F}$ ($\ge25\text{V}$) low-ESR electrolytic capacitor across motor VDD and GND.
* **Buck Converter / UBEC:**
  * *For XL330 (5V):* 5V 8A–10A step-down synchronous buck / UBEC powered from 2S LiPo (7.4V).
  * *For STS3215 (7.4V–12V):* Direct battery feed to motor rail; miniature 5V buck powering ESP32-C3 VIN.
* **Status Indicators & Controls:** 
  * 1x WS2812B RGB LED or dual-color LED for state/pairing feedback.
  * 1x Tactile push-button for hardware pairing and mode switching.

### 2.2 Electrical Logic & Power Isolation
* **Buffer Supply ($V_{CC}$):** Must be powered strictly from **3.3V** (from ESP32-C3 regulator). This protects the ESP32-C3 RX pin from overvoltage while meeting the 3.3V TTL threshold of both Dynamixel and Feetech serial buses.
* **Common Ground:** Common ground plane connecting Battery (-), UBEC/Buck GND, ESP32 GND, Buffer GND, and Motor Bus GND.
* **Motor Rail Voltage (Decision):** XL330/XC330 (LEAP Hand) want a 5V rail; STS3215 (SO-101) wants 7.4–12V direct from the battery. Rather than two board variants, Cereb targets **one universal board with a selectable/adjustable buck stage** on the motor VDD rail (e.g. a digitally- or jumper-selectable buck module, not a fixed-ratio regulator) — same PCB and firmware fit any supported device; only the output-voltage selection changes per device profile (see §6.2). This is a deliberate extra complexity in the power section, traded for a genuinely universal board as new device families are added.

### 2.3 Circuit Schematic

```
                                  POWER WIRING
                                  ============
   [ 2S/3S LiPo Battery ]
             |
             +---> [ 5V Buck / UBEC ] ---> [ESP32-C3 5V/VIN Pin]
             |                                    |
             |                                    v (Internal 3.3V LDO)
             |                               [ESP32 3.3V Pin]
             |                                    |
             |                                    +---> [74AHC126 Pin 14 (VCC)]
             |                                    |
             |                                   [R: 2.2k-4.7k]
             |                                    |
             +---> [Motor VDD Rail] <-------------+---> [Motor DATA Line]
                   (5V for XL330, 7.4-12V for STS3215)
                   (Buffered with 1000uF Cap to GND)

                                 LOGIC WIRING
                                 ============
         ESP32-C3 mini                                  SN74AHC126N (PDIP-14)
       +----------------+                              +---------------------+
       |                |                              |                     |
       |   GPIO 21 (DIR)+----------------------------->| Pin 1  (1OE Enable) |
       |                |                              |                     |
       |   GPIO 20 (TX) +----------------------------->| Pin 2  (1A Input)   |
       |                |                              |                     |
       |                |                              | Pin 3  (1Y Output)  |---+
       |                |                              |                     |   |
       |  GPIO 10 (RXEN)+----------------------------->| Pin 4  (2OE Enable) |   |
       |                |                              |                     |   |
       |                |                              | Pin 5  (2A Input)   |<--+
       |                |                              |                     |   |
       |   GPIO 7  (RX) |<-----------------------------| Pin 6  (2Y Output)  |   |
       |                |                              |                     |   |
       |            GND +---+                     +--->| Pin 7  (GND)        |   |
       +----------------+   |                     |    +---------------------+   |
                            |   COMMON GROUND      |    (Pins 9,10,12,13 to G)|   |
                            +-----------------------                             |
                                      |                                          |
                                      v                                          v
                              [ Common Ground ]                         [ Single-Wire DATA ]
```

**Pin 4 (2OE, the RX gate) is driven by a GPIO, not hardwired to 3.3V.** An earlier revision
tied it permanently to 3.3V -- simpler (one fewer control line), but it meant the RX gate was
always enabled, even during our own transmission, so our own sent bytes always echoed straight
back onto Serial1 before any real reply did. Discarding exactly as many bytes as were sent
before trusting the rest worked for well-spaced requests but was confirmed fragile on hardware
under rapid back-to-back ones (e.g. a GUI's live position polling): the software timing used to
detect "transmission just finished, now discard the echo" could get interrupted mid-cycle by a
new request, permanently misaligning the byte accounting for every transaction after it. Wiring
pin 4 to `PIN_MOTOR_BUS_RX_ENABLE` and driving it complementary to `PIN_MOTOR_BUS_DIR` (low
while transmitting, high once ready to receive) disables the RX gate at the hardware level
during transmission instead, which removes the echo -- and the whole discard-logic/timing-bug
class that came with it -- entirely. This is the same approach a proper half-duplex transceiver
(and almost certainly the commercial Feetech URT-2 adapter this project benchmarked against)
uses, rather than a single always-on receiver.

---

### 6.7 Supported Boards and the Waveshare Bus Servo Driver HAT (A)

Each board is one header in `firmware/include/boards/`, picked by the platformio env: bus
TX/RX pins, the direction and RX-gate pins (or -1), status LED (or -1) and polarity, BOOT
pin, whether `Serial` is native USB, and the board's identity (§6.6).

| | Cereb carrier v2 (XIAO C3) | Cereb carrier v2 (XIAO C5) | Waveshare HAT (A) | Seeed bus servo board (XIAO C3 / C5) |
|---|---|---|---|---|
| Build | `cereb-carrier-v2-c3` | `cereb-carrier-v2-c5` | `ws-bus-servo-hat-a` | `seeed-bus-servo-xiao-c3` / `-c5` |
| Chip | ESP32-C3 | ESP32-C5 (2.4 + 5 GHz) | ESP32-WROOM-32 (dual core) | ESP32-C3 / ESP32-C5 |
| Motor buses | TTL, RS-485, CAN | TTL, RS-485, CAN | TTL | TTL |
| Bus TX / RX | 21 / 20 | 11 / 12 | 19 / 18 (through SW1) | D6 / D7: 21 / 20 (C3), 11 / 12 (C5) |
| Direction / RX gate | 7 / 10 (74AHC126) | 24 / 10 (74AHC126) | none: switched by the board | none: switched by the board |
| Status LED | 8 (onboard) | 8 (onboard) | none | none (C3); the XIAO's user LED, 27 (C5) |
| BOOT | 9 (also the PAIR button) | PAIR on 9; the XIAO's BOOT is 28 | 0 | the XIAO's BOOT: 9 (C3), 28 (C5) |
| `Serial` | native USB (rate ignored) | native USB | CH343 USB-UART on UART0 | native USB |

**The HAT's bus** (from Waveshare's schematic): a PNP transistor (Q1; Q2 for RS485) drives
TXEN while the TX line is low, which enables the TTL driver (74LVC1G126) and the RS485
transceiver's DE/RE and disables the TTL receive buffer (74LVC1G125). A 0 bit is driven, a 1
bit or idle line is released to the 10k pull-up, and our own transmission doesn't echo back.
TX feeds the TTL and RS485 sides at once; RX is the AND of both receivers (74LVC1G08). So
`HalfDuplexBus` just writes and waits for the last stop bit, and wired mode is a plain
two-way copy. To check on the bench: bus release time at 1Mbaud and that nothing is echoed.

**Serial speed.** On the HAT the PC-side rate is real, so the firmware runs `Serial` at
`CEREB_HOST_SERIAL_BAUD` (921600; host tools default to it, `--baud` overrides), and wired mode
switches it to the motor baud rate, since lerobot and the motor SDKs open the port at that
rate and the ESP32 can't see what rate the PC chose. The C3 boards ignore both.

**Two cores.** The ESP-NOW receive callback runs in the WiFi task, in parallel with `loop()`
on the ESP32 (and preempting it on the C3). `PairedMesh` and `HubClient` changed pairing and
registration state from both sides, and a relayed torque-limit command did bus I/O from the
callback. Now the callback only copies each packet, with its receive time, into a queue
(24 deep, drops counted in the node's `status` line); `PairedMesh::update()` handles them all
from `loop()`. Heartbeat timing uses the callback's receive time, so queueing doesn't skew it.
The Hub already worked this way.

**C3 regression check, firmware 0.4.0** (XIAO boards, 2026-10-15): OTA from 0.3.0 on all three;
paired mode 0 missed packets in 2 minutes, follower within 0.55; wireless 12,000 read-only
sync_reads, 0 failed, 39 retried (0.32%; leader before: 0.45%), p50 7.1ms; wired 12,000
sync_reads, 3 failed -- the same 3 with the previous firmware on the same leader node, so its
wiring, not this change. Native packet tests, `compare_paired.py`, `compare_dxl_packets.py` and
`compare_leap_crawl.py` (since removed) pass. The SuperMini and HAT images build; neither has run on hardware
in this check.

---
