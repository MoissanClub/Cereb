"""Cereb v3 carrier: netlist definition (from ../spec.md). Each part: pins map pin-number -> net ("NC" = no-connect).

Reference designators follow v2 where a part carries over (R11-R22, U1-U3, D4-D6, J3-J6, JP4, JP5).
"""

TITLE = "Cereb v3 Carrier"
REV = "A"
DATE = "2026-11-14"

R0402 = "Resistor_SMD:R_0402_1005Metric"
C0402 = "Capacitor_SMD:C_0402_1005Metric"
R0603 = "Resistor_SMD:R_0603_1608Metric"
R0805 = "Resistor_SMD:R_0805_2012Metric"
C0603 = "Capacitor_SMD:C_0603_1608Metric"
C0805 = "Capacitor_SMD:C_0805_2012Metric"
C1206 = "Capacitor_SMD:C_1206_3216Metric"
F2410 = "Fuse:Fuse_Littelfuse-NANO2-451_453"  # 2410 package
LED0603 = "LED_SMD:LED_0603_1608Metric"
SOD123 = "Diode_SMD:D_SOD-123"
SMA = "Diode_SMD:D_SMA"


def R(ref, val, a, b, fp=R0402, **kw):
    return dict(ref=ref, lib="Device:R", value=val, fp=fp, pins={"1": a, "2": b}, **kw)


def C(ref, val, a, b, fp=C0402, **kw):
    return dict(ref=ref, lib="Device:C", value=val, fp=fp, pins={"1": a, "2": b}, **kw)


def LED(ref, val, k, a):
    return dict(ref=ref, lib="Device:LED", value=val, fp=LED0603, pins={"1": k, "2": a})


def FLAG(n, net):
    return dict(ref=f"#FLG{n}", lib="power:PWR_FLAG", value="PWR_FLAG", fp="", pins={"1": net})


# MOD1 module pin -> net (ESP32-C5-MINI-1, Espressif's symbol; spec section 3.1)
MOD1_PINS = {
    "3": "+3V3", "45": "CHIP_EN",
    "4": "BOOT_BTN",                       # GPIO28
    "6": "RS485_TX", "7": "RS485_RX",      # GPIO2 (MTMS) -> U2 DI, GPIO3 (MTDI) <- U2 RO
    "8": "TTL_RX", "9": "TTL_TX",           # GPIO4, GPIO5
    "10": "TTL_RXEN",                      # GPIO6
    "16": "LED_TTL", "17": "VRAW_SENSE",   # GPIO0, GPIO1
    "19": "RS485_RE_N",                    # GPIO7
    "20": "CAN_TX", "21": "CAN_RX", "22": "CAN_STB",  # GPIO8-10
    "23": "USB_DN", "24": "USB_DP",        # GPIO13, GPIO14
    "26": "SPARE_GPIO15",
    "31": "RS485_DE", "32": "TTL_TXEN",    # GPIO23, GPIO24
    "33": "LED_USR1", "34": "LED_USR2",    # GPIO25, GPIO26: reserved user LEDs (also on J8)
    "35": "STATUS_LED",                    # GPIO27
    "39": "LED_485", "40": "LED_CAN",      # GPIO11 (U0TXD), GPIO12 (U0RXD)
    "[1,2,42,43,46-48,50-65]": "GND",
}

# Groups are laid out as separate blocks on the sheet: (title, [parts])
GROUPS = [
    ("Power input & protection (4.5-24 V)", [
        dict(ref="J1", lib="Connector:Barrel_Jack", value="PJ-063AH 24V max",
             fp="Connector_BarrelJack:BarrelJack_CUI_PJ-063AH_Horizontal", pins={"1": "VIN_CONN", "2": "GND"}),
        dict(ref="J2", lib="Connector:Screw_Terminal_01x02", value="VIN 5.08mm",
             fp="TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal",
             pins={"1": "VIN_CONN", "2": "GND"}),
        dict(ref="F1", lib="Device:Fuse", value="4A slow 2410", fp=F2410, pins={"1": "VIN_CONN", "2": "VIN_F"}),
        dict(ref="Q1", lib="Cereb:Q_PMOS_SSSGDDDD", value="AO4485", fp="Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
             pins={"4": "Q1_G", "[5-8]": "VIN_F", "[1-3]": "V_RAW"}),
        dict(ref="DZ1", lib="Device:D_Zener", value="BZT52C15", fp=SOD123, pins={"1": "V_RAW", "2": "Q1_G"}),
        R("R1", "10k", "Q1_G", "GND"),
        dict(ref="TVS1", lib="Device:D_Zener", value="SMAJ24A", fp="Diode_SMD:D_SMA", pins={"1": "V_RAW", "2": "GND"}),
        dict(ref="C1", lib="Device:C_Polarized", value="220uF 50V", fp="Capacitor_SMD:CP_Elec_8x10.5",
             pins={"1": "V_RAW", "2": "GND"}),   # at the input, next to Q1
        R("R8", "100k 1%", "V_RAW", "VRAW_SENSE"),
        R("R9", "10k 1%", "VRAW_SENSE", "GND"),
        C("C9", "100nF", "VRAW_SENSE", "GND"),
        FLAG(1, "VIN_CONN"), FLAG(2, "GND"), FLAG(3, "V_RAW"),
    ]),
    ("3.3V logic buck (AP64200, 500 kHz), from V_RAW or USB", [
        dict(ref="D7", lib="Device:D_Schottky", value="B5819W", fp=SOD123, pins={"1": "V_LOGIC", "2": "V_RAW"}),
        dict(ref="D8", lib="Device:D_Schottky", value="B5819W", fp=SOD123, pins={"1": "V_LOGIC", "2": "VBUS"}),
        dict(ref="C2", lib="Device:C_Polarized", value="47uF 50V", fp="Capacitor_SMD:CP_Elec_6.3x5.4",
             pins={"1": "V_LOGIC", "2": "GND"}),
        dict(ref="U4", lib="Cereb:AP64200", value="AP64200SP-13", fp="Package_SO:Diodes_SO-8EP",
             pins={"1": "BUCK_BST", "2": "V_LOGIC", "4": "BUCK_RT", "5": "BUCK_FB",
                   "6": "BUCK_COMP", "7": "GND", "8": "BUCK_SW", "9": "GND"}),
        C("C3", "10uF 50V", "V_LOGIC", "GND", fp=C1206),
        C("C10", "100nF 50V", "V_LOGIC", "GND", fp=C0603),
        C("C7", "100nF", "BUCK_BST", "BUCK_SW"),
        dict(ref="L1", lib="Device:L", value="6.8uH", fp="Inductor_SMD:L_Sunlord_SWPA4030S",
             pins={"1": "BUCK_SW", "2": "+3V3"}),
        C("C5", "22uF 10V", "+3V3", "GND", fp=C0805),
        C("C6", "22uF 10V", "+3V3", "GND", fp=C0805),
        R("R2", "47k 1%", "+3V3", "BUCK_FB"),
        R("R3", "15k 1%", "BUCK_FB", "GND"),
        R("R4", "200k 1%", "BUCK_RT", "GND"),
        R("R5", "9.1k", "BUCK_COMP", "BUCK_COMP_RC", fp=R0603),
        C("C8", "6.8nF", "BUCK_COMP_RC", "GND", fp=C0603),
        FLAG(4, "V_LOGIC"), FLAG(5, "VBUS"), FLAG(6, "+3V3"),
    ]),
    ("MCU: ESP32-C5-MINI-1, USB-C", [
        dict(ref="MOD1", lib="Espressif:ESP32-C5-MINI-1", value="ESP32-C5-MINI-1-N4",
             fp="Espressif:ESP32-C5-MINI-1", pins=MOD1_PINS),
        C("C11", "10uF", "+3V3", "GND", fp=C0603),
        C("C12", "100nF", "+3V3", "GND"),
        R("R10", "10k", "+3V3", "CHIP_EN"),
        C("C13", "1uF", "CHIP_EN", "GND"),
        dict(ref="SW2", lib="Switch:SW_Push", value="RESET", fp="Button_Switch_SMD:SW_SPST_TS-1088-xR020",
             pins={"1": "CHIP_EN", "2": "GND"}),
        R("R23", "10k", "+3V3", "BOOT_BTN"),
        dict(ref="SW1", lib="Switch:SW_Push", value="PAIR/BOOT", fp="Button_Switch_SMD:SW_SPST_TS-1088-xR020",
             pins={"1": "BOOT_BTN", "2": "GND"}),
        R("R14", "10k", "+3V3", "TTL_RX"),
        R("R33", "10k", "+3V3", "RS485_RX"),
        R("R15", "10k", "TTL_RXEN", "GND"),
        R("R11", "10k", "+3V3", "RS485_RE_N"),
        R("R12", "10k", "RS485_DE", "GND"),
        R("R13", "10k", "TTL_TXEN", "GND"),
        R("R16", "1k", "+3V3", "LED_STAT_A"),
        LED("D2", "Red STATUS", "STATUS_LED", "LED_STAT_A"),
        R("R26", "1k", "LED_TTL", "LED_TTL_A"),
        LED("D9", "Yellow TTL", "GND", "LED_TTL_A"),
        R("R27", "1k", "LED_485", "LED_485_A"),
        LED("D10", "Yellow 485", "GND", "LED_485_A"),
        R("R28", "1k", "LED_CAN", "LED_CAN_A"),
        LED("D11", "Yellow CAN", "GND", "LED_CAN_A"),
        # reserved for future use: GPIO25/26 strapping only matters for SDIO edges / with GPIO27 low (never here)
        R("R31", "1k", "LED_USR1", "LED_USR1_A"),
        LED("D12", "Yellow USR1", "GND", "LED_USR1_A"),
        R("R32", "1k", "LED_USR2", "LED_USR2_A"),
        LED("D13", "Yellow USR2", "GND", "LED_USR2_A"),
        dict(ref="J7", lib="Connector:USB_C_Receptacle_USB2.0_16P", value="USB-C",
             fp="Connector_USB:USB_C_Receptacle_HRO_TYPE-C-31-M-12",
             pins={"A1": "GND", "A12": "GND", "B1": "GND", "B12": "GND", "SH": "GND",
                   "A4": "VBUS", "A9": "VBUS", "B4": "VBUS", "B9": "VBUS",
                   "A5": "USB_CC1", "B5": "USB_CC2", "A6": "USB_DP", "B6": "USB_DP",
                   "A7": "USB_DN", "B7": "USB_DN", "A8": "NC", "B8": "NC"}),
        R("R24", "5.1k", "USB_CC1", "GND"),
        R("R25", "5.1k", "USB_CC2", "GND"),
        dict(ref="U5", lib="Power_Protection:SRV05-4", value="SRV05-4", fp="Package_TO_SOT_SMD:SOT-23-6",
             pins={"1": "USB_DP", "2": "GND", "3": "NC", "4": "NC", "5": "VBUS", "6": "USB_DN"}),
    ]),
    ("TTL half-duplex (Dynamixel TTL / Feetech), power = V_RAW", [
        dict(ref="U1", lib="Cereb:74LVC2G126", value="SN74LVC2G126DCUR", fp="Package_SO:VSSOP-8_2.3x2mm_P0.5mm",
             pins={"1": "TTL_TXEN", "2": "TTL_TX", "6": "TTL_DATA_INT",     # gate 1: TX driver
                   "7": "TTL_RXEN", "5": "TTL_DATA_INT", "3": "TTL_RX",     # gate 2: RX buffer
                   "4": "GND", "8": "+3V3"}),
        C("C14", "100nF", "+3V3", "GND"),
        R("R17", "4.7k", "+3V3", "TTL_DATA_INT"),
        R("R18", "47R", "TTL_DATA_INT", "TTL_DATA", fp=R0603),
        dict(ref="D4", lib="Device:D_TVS", value="H5VLD3B", fp="Diode_SMD:D_SOD-323",
             pins={"1": "TTL_DATA", "2": "GND"}),
        dict(ref="J3", lib="Connector_Generic:Conn_01x03", value="TTL JST-EH (second)",
             fp="Connector_JST:JST_EH_B3B-EH-A_1x03_P2.50mm_Vertical",
             pins={"1": "GND", "2": "V_RAW", "3": "TTL_DATA"}),
        dict(ref="J4", lib="Connector_Generic:Conn_01x03", value="TTL JST-EH (Dynamixel)",
             fp="Connector_JST:JST_EH_B3B-EH-A_1x03_P2.50mm_Vertical",
             pins={"1": "GND", "2": "V_RAW", "3": "TTL_DATA"}),
    ]),
    ("RS-485 (Dynamixel -R), power = V_RAW", [
        dict(ref="U2", lib="Interface_UART:SP3485EN", value="SP3485EN-L/TR", fp="Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
             pins={"1": "RS485_RX", "2": "RS485_RE_N", "3": "RS485_DE", "4": "RS485_TX", "5": "GND",
                   "6": "RS485_A", "7": "RS485_B", "8": "+3V3"}),
        C("C15", "100nF", "+3V3", "GND"),
        R("R19", "120R 1%", "RS485_A", "RS485_TERM", fp=R0805),
        dict(ref="JP4", lib="Jumper:SolderJumper_2_Open", value="RS485 TERM",
             fp="Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm", pins={"1": "RS485_TERM", "2": "RS485_B"}),
        dict(ref="D5", lib="Diode:SM712_SOT23", value="PSM712", fp="Package_TO_SOT_SMD:SOT-23",
             pins={"1": "RS485_A", "2": "RS485_B", "3": "GND"}),
        dict(ref="J5", lib="Connector_Generic:Conn_01x04", value="RS485 JST-EH (Dynamixel)",
             fp="Connector_JST:JST_EH_B4B-EH-A_1x04_P2.50mm_Vertical",
             pins={"1": "GND", "2": "V_RAW", "3": "RS485_A", "4": "RS485_B"}),
    ]),
    ("CAN FD (TCAN3414), screw terminal, no power", [
        dict(ref="U3", lib="Interface_CAN_LIN:TCAN334", value="TCAN3414DR", fp="Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
             pins={"1": "CAN_TX", "2": "GND", "3": "+3V3", "4": "CAN_RX", "5": "GND", "6": "CANL", "7": "CANH",
                   "8": "CAN_STB"}),
        C("C16", "100nF", "+3V3", "GND"),
        C("C17", "1uF", "+3V3", "GND"),
        R("R20", "120R 1%", "CANH", "CAN_TERM", fp=R0603),
        dict(ref="JP5", lib="Jumper:SolderJumper_2_Open", value="CAN TERM",
             fp="Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm", pins={"1": "CAN_TERM", "2": "CANL"}),
        dict(ref="D6", lib="Power_Protection:NUP2105L", value="PESD2CANFD24V", fp="Package_TO_SOT_SMD:SOT-23",
             pins={"1": "CANH", "2": "CANL", "3": "GND"}),
        dict(ref="J6", lib="Connector_Generic:Conn_01x03", value="CAN H L G 3.5mm",
             fp="TerminalBlock_Phoenix:TerminalBlock_Phoenix_PT-1,5-3-3.5-H_1x03_P3.50mm_Horizontal",
             pins={"1": "CANH", "2": "CANL", "3": "GND"}),
    ]),
]

TP_FP = "TestPoint:TestPoint_Pad_D1.0mm"
GROUPS.append(("Test points: GND and CAN logic side (logic analyzer for CAN FD bring-up)", [
    dict(ref=f"TP{i}", lib="Connector:TestPoint", value=v, fp=TP_FP, pins={"1": n})
    for i, (v, n) in enumerate([
        ("GND", "GND"), ("GND", "GND"), ("CAN_TX", "CAN_TX"), ("CAN_RX", "CAN_RX"), ("CAN_STB", "CAN_STB")],
        start=1)]))

GROUPS.append(("Spare GPIOs: 2.54 mm header, not fitted (solder pins when needed)", [
    dict(ref="J8", lib="Connector_Generic:Conn_01x05", value="SPARE IO (DNP)",
         fp="Connector_PinHeader_2.54mm:PinHeader_1x05_P2.54mm_Vertical", dnp=True,
         pins={"1": "+3V3", "2": "LED_USR1", "3": "LED_USR2", "4": "SPARE_GPIO15", "5": "GND"}),
]))

GROUPS.append(("Mechanical: M3 mounting holes (non-plated)", [
    dict(ref=f"H{i}", lib="Mechanical:MountingHole", value="M3", fp="MountingHole:MountingHole_3.2mm_M3", pins={})
    for i in range(1, 5)]))

NOTES = [
    "Cereb v3 carrier, Rev A (draft). TTL (U1) on GPIO4/5, RS-485 (U2) on GPIO2/3: no shared signal pins.",
    "At boot all drivers and receivers are off (TTL_TXEN/TTL_RXEN/RS485_DE pulled low, RS485_RE_N pulled high).",
    "Strapping pins: GPIO27 (STATUS_LED, active low, LED path = pull-up), GPIO28 (BOOT_BTN), GPIO7 (RS485_RE_N, pull-up), GPIO25/26 (user LEDs: SDIO edge / boot mode only with GPIO27 low), GPIO2/3 (RS485_TX/RX: U2 DI is an input, RO is off at reset; MTDI = SDIO edge only).",
    "J3-J5 power = V_RAW = input voltage, no switch. VRAW_SENSE: V_RAW = V_ADC x 11. U3 STB high (internal pull-up) = off the bus.",
    "MOD1 antenna: board edge, keep-out on all layers (hardware/placement.md rule 6).",
]

# Hand-soldered by the user, left out of the JLC assembly BOM (LCSC/MPN kept for buying)
HAND_SOLDER = {"J1"}

# LCSC fields, keyed by ref (spec.md, JLC parts list 2026-11-10)
LCSC = {
    "MOD1": "C54951860", "U1": "C2652104", "U2": "C8963", "U3": "C22396693", "U4": "C3192345", "U5": "C20615829",
    "Q1": "C51499", "DZ1": "C19077412", "TVS1": "C19077541", "F1": "C136386", "L1": "C62684",
    "D2": "C2286", "D4": "C20615805", "D5": "C32677", "D6": "C552486", "D7": "C8598", "D8": "C8598",
    "D9": "C89811", "D10": "C89811", "D11": "C89811", "D12": "C89811", "D13": "C89811",
    "J1": "C22434582", "J2": "C474952", "J3": "C160259", "J4": "C160259", "J5": "C160258", "J6": "C466971", "J7": "C165948",
    "SW1": "C720477", "SW2": "C720477",
    "C1": "C18203136", "C2": "C7461266", "C3": "C13585",
    "R2": "C25792", "R3": "C25756", "R4": "C25764", "R5": "C23260", "C8": "C1631",
}
MPN = {
    "MOD1": "ESP32-C5-MINI-1-N4", "U3": "TCAN3414DR", "U4": "AP64200SP-13", "Q1": "AO4485",
    "F1": "JFC2410-1400TS", "L1": "SWPA4030S6R8MT", "D6": "PESD2CANFD24V-TR", "J6": "DB125-3.5-3P-GN-S",
    "J7": "TYPE-C-31-M-12", "C1": "189RV0056", "C2": "126RV0135",
}

# Generic passives: (value, package) -> LCSC (JLC Basic)
PASSIVE_LCSC = {
    ("10k", "0402"): "C25744", ("4.7k", "0402"): "C25900", ("1k", "0402"): "C11702", ("5.1k", "0402"): "C25905",
    ("100nF", "0402"): "C1525", ("10k", "0603"): "C25804", ("100k 1%", "0603"): "C25803", ("10k 1%", "0603"): "C25804",
    ("47R", "0603"): "C23182", ("680R", "0603"): "C23228", ("120R 1%", "0805"): "C17437", ("120R 1%", "0603"): "C22787",
    ("100k 1%", "0402"): "C25741", ("10k 1%", "0402"): "C25744",
    ("100nF 50V", "0603"): "C14663", ("10uF", "0603"): "C19702", ("1uF", "0402"): "C52923",
    ("22uF 10V", "0805"): "C45783",
}
for _t, _parts in GROUPS:
    for _p in _parts:
        if _p["ref"] in LCSC or _p["ref"].startswith("#"):
            continue
        _pkg = next((k for k in ("0402", "0603", "0805", "1206") if k in _p["fp"]), None)
        if (_p["value"], _pkg) in PASSIVE_LCSC:
            LCSC[_p["ref"]] = PASSIVE_LCSC[(_p["value"], _pkg)]
