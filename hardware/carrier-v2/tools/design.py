"""Cereb v2 carrier — netlist definition (Rev B). Each part: pins map pin-number -> net ("NC" = no-connect)."""

R0402 = "Resistor_SMD:R_0402_1005Metric"
C0402 = "Capacitor_SMD:C_0402_1005Metric"
R0603 = "Resistor_SMD:R_0603_1608Metric"
R0805 = "Resistor_SMD:R_0805_2012Metric"
C0603 = "Capacitor_SMD:C_0603_1608Metric"
C0805 = "Capacitor_SMD:C_0805_2012Metric"
C1206 = "Capacitor_SMD:C_1206_3216Metric"
C1210 = "Capacitor_SMD:C_1210_3225Metric"
F2410 = "Fuse:Fuse_Littelfuse-NANO2-451_453"  # 2410 package


def R(ref, val, a, b, fp=R0603, **kw):
    return dict(ref=ref, lib="Device:R", value=val, fp=fp, pins={"1": a, "2": b}, **kw)


def C(ref, val, a, b, fp=C0603, **kw):
    return dict(ref=ref, lib="Device:C", value=val, fp=fp, pins={"1": a, "2": b}, **kw)


# Groups are laid out as separate blocks on the sheet: (title, [parts])
GROUPS = [
    ("Power input & protection", [
        dict(ref="J1", lib="Connector:Barrel_Jack", value="PJ-063AH 8A 24V max", fp="Connector_BarrelJack:BarrelJack_CUI_PJ-063AH_Horizontal",
             pins={"1": "VIN_CONN", "2": "GND"}),
        dict(ref="J2", lib="Connector:Screw_Terminal_01x02", value="VIN 5.08mm",
             fp="TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal",
             pins={"1": "VIN_CONN", "2": "GND"}),
        dict(ref="F1", lib="Device:Fuse", value="15A 2410", fp=F2410, pins={"1": "VIN_CONN", "2": "VIN_F"}),
        dict(ref="Q1", lib="Cereb:Q_PMOS_GDS", value="HSU8119", fp="Package_TO_SOT_SMD:TO-252-2",
             pins={"1": "Q1_G", "2": "VIN_F", "3": "V_RAW"}),
        dict(ref="DZ1", lib="Device:D_Zener", value="BZT52C15", fp="Diode_SMD:D_SOD-123", pins={"1": "V_RAW", "2": "Q1_G"}),
        R("R3", "100k", "Q1_G", "GND", fp=R0805),
        dict(ref="TVS1", lib="Device:D_Zener", value="SMBJ58A", fp="Diode_SMD:D_SMB", pins={"1": "V_RAW", "2": "GND"}),
        dict(ref="C1", lib="Device:C_Polarized", value="470uF 63V polymer", fp="Capacitor_THT:CP_Radial_D10.0mm_P5.00mm",
             pins={"1": "V_RAW", "2": "GND"}),
        R("R1", "100k 1%", "V_RAW", "VOLT_SENSE", fp=R0805),
        R("R2", "4.7k 1%", "VOLT_SENSE", "GND", fp=R0805),
        C("C2", "100nF", "VOLT_SENSE", "GND"),
        dict(ref="#FLG1", lib="power:PWR_FLAG", value="PWR_FLAG", fp="", pins={"1": "VIN_CONN"}),
        dict(ref="#FLG2", lib="power:PWR_FLAG", value="PWR_FLAG", fp="", pins={"1": "GND"}),
        dict(ref="#FLG3", lib="power:PWR_FLAG", value="PWR_FLAG", fp="", pins={"1": "V_RAW"}),
    ]),
    ("5V logic buck (LM5164, 500 kHz)", [
        dict(ref="U4", lib="Regulator_Switching:LM5164DDA", value="LM5164DDAR",
             fp="Package_SO:HSOP-8-1EP_3.9x4.9mm_P1.27mm_EP2.41x3.1mm",
             pins={"1": "GND", "2": "V_RAW", "3": "BUCK_EN", "4": "BUCK_RON", "5": "BUCK_FB", "6": "NC",
                   "7": "BUCK_BST", "8": "BUCK_SW", "9": "GND"}),
        C("C3", "2.2uF 100V", "V_RAW", "GND", fp=C1210),
        C("C4", "100nF 100V", "V_RAW", "GND", fp=C0805),
        R("R4", "100k", "V_RAW", "BUCK_EN"),
        R("R5", "49.9k", "BUCK_EN", "GND"),
        R("R6", "24k 1%", "BUCK_RON", "GND", fp=R0402),
        C("C5", "2.2nF", "BUCK_BST", "BUCK_SW", fp=C0402),
        dict(ref="L1", lib="Device:L", value="22uH", fp="Inductor_SMD:L_Sunlord_SWPA5040S", pins={"1": "BUCK_SW", "2": "+5V_BUCK"}),
        R("R9", "15k", "BUCK_SW", "BUCK_RIP"),
        C("C6", "3.3nF", "BUCK_RIP", "+5V_BUCK", fp=C0402),
        C("C7", "100pF", "BUCK_RIP", "BUCK_FB", fp=C0402),
        R("R7", "30k 1%", "+5V_BUCK", "BUCK_FB"),
        R("R8", "10k 1%", "BUCK_FB", "GND", fp=R0402),
        C("C8", "22uF 10V", "+5V_BUCK", "GND", fp=C1206),
        C("C9", "22uF 10V", "+5V_BUCK", "GND", fp=C1206),
        dict(ref="D1", lib="Device:D_Schottky", value="SS34", fp="Diode_SMD:D_SMA", pins={"1": "+5V_MCU", "2": "+5V_BUCK"}),
        dict(ref="#FLG4", lib="power:PWR_FLAG", value="PWR_FLAG", fp="", pins={"1": "+5V_MCU"}),
    ]),
    ("MCU: XIAO ESP32-C3", [
        dict(ref="MOD1", lib="Cereb:XIAO_ESP32C3", value="XIAO ESP32-C3", fp="Cereb:XIAO-ESP32-C3-DIP-SMD",
             pins={"1": "CAN_TX", "2": "CAN_RX", "3": "VOLT_SENSE", "4": "RS485_RE_N", "5": "RS485_DE",
                   "6": "TTL_TXEN", "7": "UART_TX", "8": "UART_RX", "9": "STATUS_LED", "10": "PAIR_BTN",
                   "11": "TTL_RXEN", "12": "+3V3", "13": "GND", "14": "+5V_MCU"}),
        C("C10", "10uF", "+3V3", "GND", fp=C0805),
        C("C11", "100nF", "+3V3", "GND", fp=C0402),
        R("R10", "10k", "+3V3", "CAN_TX", fp=R0402),
        R("R11", "10k", "+3V3", "RS485_RE_N", fp=R0402),
        R("R12", "10k", "RS485_DE", "GND", fp=R0402),
        R("R13", "10k", "TTL_TXEN", "GND", fp=R0402),
        R("R14", "10k", "+3V3", "UART_RX", fp=R0402),
        R("R15", "10k", "TTL_RXEN", "GND", fp=R0402),
        R("R16", "1k", "+3V3", "LED_A", fp=R0402),
        dict(ref="D2", lib="Device:LED", value="Red", fp="LED_SMD:LED_0805_2012Metric", pins={"1": "STATUS_LED", "2": "LED_A"}),
        dict(ref="SW1", lib="Switch:SW_Push", value="PAIR", fp="Cereb:SW_TS-1187A_5.1x5.1mm", pins={"1": "PAIR_BTN", "2": "GND"}),
    ]),
    ("TTL half-duplex (Dynamixel TTL / Feetech)", [
        dict(ref="U1", lib="Cereb:74AHC126", value="SN74AHC126PWR", fp="Package_SO:TSSOP-14_4.4x5mm_P0.65mm",
             pins={"1": "TTL_TXEN", "2": "UART_TX", "3": "TTL_DATA_INT", "4": "TTL_RXEN", "5": "TTL_DATA_INT",
                   "6": "UART_RX", "7": "GND", "8": "NC", "9": "GND", "10": "GND", "11": "NC", "12": "GND",
                   "13": "GND", "14": "+3V3"}),
        C("C12", "100nF", "+3V3", "GND", fp=C0402),
        R("R17", "4.7k", "+3V3", "TTL_DATA_INT", fp=R0402),
        R("R18", "47R", "TTL_DATA_INT", "TTL_DATA"),
        dict(ref="D4", lib="Device:D_TVS", value="PESD5V0S1BA", fp="Diode_SMD:D_SOD-323",
             pins={"1": "TTL_DATA", "2": "GND"}),
        dict(ref="F2", lib="Device:Fuse", value="5A 2410", fp=F2410, pins={"1": "V_RAW", "2": "V_TTL_F"}),
        dict(ref="JP1", lib="Jumper:Jumper_2_Open", value="TTL PWR EN", fp="Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
             pins={"1": "V_TTL_F", "2": "V_TTL"}),
        dict(ref="J3", lib="Connector_Generic:Conn_01x03", value="TTL 2.54 (Feetech 5264)",
             fp="Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical",
             pins={"1": "GND", "2": "V_TTL", "3": "TTL_DATA"}),
        dict(ref="J4", lib="Connector_Generic:Conn_01x03", value="TTL JST-EH (Dynamixel)",
             fp="Connector_JST:JST_EH_B3B-EH-A_1x03_P2.50mm_Vertical",
             pins={"1": "GND", "2": "V_TTL", "3": "TTL_DATA"}),
    ]),
    ("RS-485 (Dynamixel -R)", [
        dict(ref="U2", lib="Interface_UART:SP3485EN", value="SP3485EN-L/TR", fp="Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
             pins={"1": "UART_RX", "2": "RS485_RE_N", "3": "RS485_DE", "4": "UART_TX", "5": "GND",
                   "6": "RS485_A", "7": "RS485_B", "8": "+3V3"}),
        C("C13", "100nF", "+3V3", "GND", fp=C0402),
        R("R19", "120R 1%", "RS485_A", "RS485_TERM", fp=R0805),
        dict(ref="JP4", lib="Jumper:SolderJumper_2_Open", value="RS485 TERM",
             fp="Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm", pins={"1": "RS485_TERM", "2": "RS485_B"}),
        R("R21", "680R", "+3V3", "RS485_A", dnp=True),
        R("R22", "680R", "RS485_B", "GND", dnp=True),
        dict(ref="D5", lib="Diode:SM712_SOT23", value="PSM712", fp="Package_TO_SOT_SMD:SOT-23",
             pins={"1": "RS485_A", "2": "RS485_B", "3": "GND"}),
        dict(ref="F3", lib="Device:Fuse", value="5A 2410", fp=F2410, pins={"1": "V_RAW", "2": "V_485_F"}),
        dict(ref="JP2", lib="Jumper:Jumper_2_Open", value="485 PWR EN", fp="Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
             pins={"1": "V_485_F", "2": "V_485"}),
        dict(ref="J5", lib="Connector_Generic:Conn_01x04", value="RS485 JST-EH (Dynamixel)",
             fp="Connector_JST:JST_EH_B4B-EH-A_1x04_P2.50mm_Vertical",
             pins={"1": "GND", "2": "V_485", "3": "RS485_A", "4": "RS485_B"}),
    ]),
    ("CAN (DaMiao / RobStride XT30 2+2)", [
        dict(ref="U3", lib="Interface_CAN_LIN:SN65HVD230", value="SN65HVD230DR", fp="Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
             pins={"1": "CAN_TX", "2": "GND", "3": "+3V3", "4": "CAN_RX", "5": "NC", "6": "CANL", "7": "CANH", "8": "GND"}),
        C("C14", "100nF", "+3V3", "GND", fp=C0402),
        R("R20", "120R 1%", "CANH", "CAN_TERM", fp=R0805),
        dict(ref="JP5", lib="Jumper:SolderJumper_2_Open", value="CAN TERM",
             fp="Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm", pins={"1": "CAN_TERM", "2": "CANL"}),
        dict(ref="D6", lib="Power_Protection:NUP2105L", value="NUP2105L", fp="Package_TO_SOT_SMD:SOT-23",
             pins={"1": "CANH", "2": "CANL", "3": "GND"}),
        dict(ref="JP6", lib="Jumper:SolderJumper_3_Bridged12", value="H/L SWAP a",
             fp="Jumper:SolderJumper-3_P1.3mm_Bridged12_RoundedPad1.0x1.5mm", pins={"1": "CANH", "2": "J6_CAN3", "3": "CANL"}),
        dict(ref="JP7", lib="Jumper:SolderJumper_3_Bridged12", value="H/L SWAP b",
             fp="Jumper:SolderJumper-3_P1.3mm_Bridged12_RoundedPad1.0x1.5mm", pins={"1": "CANL", "2": "J6_CAN4", "3": "CANH"}),
        dict(ref="F4", lib="Device:Fuse", value="15A 2410", fp=F2410, pins={"1": "V_RAW", "2": "V_CAN"}),
        dict(ref="J6", lib="Connector_Generic:Conn_01x04", value="XT30PW(2+2)-M",
             fp="Cereb:CONN-TH_4P-XT30PW-M",
             pins={"1": "V_CAN", "2": "GND", "3": "J6_CAN3", "4": "J6_CAN4"}),
    ]),
]

TP_FP = "TestPoint:TestPoint_THTPad_D1.5mm_Drill0.7mm"
GROUPS.append(("Test points (bring-up)", [
    dict(ref=f"TP{i}", lib="Connector:TestPoint", value=v, fp=TP_FP, pins={"1": n})
    for i, (v, n) in enumerate([("GND", "GND"), ("V_RAW", "V_RAW"), ("5V_BUCK", "+5V_BUCK"), ("5V_MCU", "+5V_MCU"),
                                ("GND", "GND"), ("3V3", "+3V3"), ("VSENSE", "VOLT_SENSE"), ("UART_TX", "UART_TX"),
                                ("UART_RX", "UART_RX"), ("CAN_TX", "CAN_TX"), ("CAN_RX", "CAN_RX")], start=1)]))

GROUPS.append(("Mechanical: M3 mounting holes (non-plated)", [
    dict(ref=f"H{i}", lib="Mechanical:MountingHole", value="M3", fp="MountingHole:MountingHole_3.2mm_M3", pins={})
    for i in range(1, 5)]))

# LCSC / MPN fields, keyed by ref (filled from part research)
LCSC = {
    "U1": "C132984", "U2": "C8963", "U3": "C12084", "U4": "C477928", "Q1": "C22359256", "DZ1": "C19077412",
    "TVS1": "C135085", "D1": "C8678", "D2": "C84256", "D4": "C19224", "D5": "C32677", "D6": "C14486",
    "F1": "C136393", "F4": "C136393", "F2": "C136387", "F3": "C136387", "L1": "C68434",
    "C3": "C86054", "C4": "C28233", "J1": "C22434582", "J2": "C474952", "J4": "C160259", "J5": "C160258",
    "J6": "C19268030", "JP1": "C492401", "JP2": "C492401", "SW1": "C318884", "C1": "C49232909",
}
MPN = {}

# Generic passives: (value, package) -> LCSC (JLCPCB parts API, 2026-10-14)
PASSIVE_LCSC = {
    ("10k", "0603"): "C25804", ("10k 1%", "0603"): "C25804", ("100k", "0603"): "C25803", ("4.7k", "0603"): "C23162",
    ("1k", "0603"): "C21190", ("49.9k", "0603"): "C23184", ("24k 1%", "0603"): "C23352", ("30k 1%", "0603"): "C22984",
    ("15k", "0603"): "C22809", ("47R", "0603"): "C23182", ("680R", "0603"): "C23228",
    ("100k", "0805"): "C149504", ("100k 1%", "0805"): "C149504", ("4.7k 1%", "0805"): "C17673", ("120R 1%", "0805"): "C17437",
    ("100nF", "0603"): "C14663", ("10uF", "0805"): "C15850", ("22uF 10V", "1206"): "C12891", ("2.2nF", "0603"): "C1604",
    ("3.3nF", "0603"): "C1613", ("100pF", "0603"): "C14858",
    ("10k", "0402"): "C25744", ("10k 1%", "0402"): "C25744", ("4.7k", "0402"): "C25900", ("1k", "0402"): "C11702",
    ("24k 1%", "0402"): "C25769", ("100nF", "0402"): "C1525", ("2.2nF", "0402"): "C1531", ("3.3nF", "0402"): "C26404",
    ("100pF", "0402"): "C1546",
}
for _t, _parts in GROUPS:
    for _p in _parts:
        if _p["ref"] in LCSC or _p["ref"].startswith("#"):
            continue
        _pkg = next((k for k in ("0402", "0603", "0805", "1206") if k in _p["fp"]), None)
        if (_p["value"], _pkg) in PASSIVE_LCSC:
            LCSC[_p["ref"]] = PASSIVE_LCSC[(_p["value"], _pkg)]
