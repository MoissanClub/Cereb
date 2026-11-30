"""Generate lib/Cereb.kicad_sym: XIAO_ESP32C3, 74AHC126, Q_PMOS_GDS (numeric pins)."""
def pin(etype, x, y, ang, name, num, length=2.54):
    return f'''			(pin {etype} line (at {x} {y} {ang}) (length {length})
				(name "{name}" (effects (font (size 1.27 1.27))))
				(number "{num}" (effects (font (size 1.27 1.27)))))\n'''

def props(name, ref, val, fp, ds, desc, y):
    return f'''		(property "Reference" "{ref}" (at 0 {y+2.54} 0) (effects (font (size 1.27 1.27))))
		(property "Value" "{val}" (at 0 {-y-2.54} 0) (effects (font (size 1.27 1.27))))
		(property "Footprint" "{fp}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
		(property "Datasheet" "{ds}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
		(property "Description" "{desc}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
'''

def rect_sym(name, ref, val, fp, ds, desc, left, right, w=10.16):
    """left/right: lists of (num, name, etype) top-to-bottom."""
    n = max(len(left), len(right))
    h = (n + 1) * 2.54 / 2
    h = round(h / 1.27) * 1.27
    s = f'\t(symbol "{name}"\n\t\t(exclude_from_sim no) (in_bom yes) (on_board yes)\n'
    s += props(name, ref, val, fp, ds, desc, h)
    s += f'\t\t(symbol "{name}_0_1"\n\t\t\t(rectangle (start {-w/2} {h}) (end {w/2} {-h}) (stroke (width 0.254) (type default)) (fill (type background))))\n'
    s += f'\t\t(symbol "{name}_1_1"\n'
    y0 = (n - 1) * 2.54 / 2
    for i, (num, nm, et) in enumerate(left):
        s += pin(et, -w/2 - 2.54, round(y0 - i*2.54, 2), 0, nm, num)
    for i, (num, nm, et) in enumerate(right):
        s += pin(et, w/2 + 2.54, round(y0 - i*2.54, 2), 180, nm, num)
    s += '\t\t)\n\t)\n'
    return s

xiao = rect_sym("XIAO_ESP32C3", "MOD", "XIAO_ESP32C3", "Cereb:XIAO-ESP32-C3-DIP-SMD",
    "https://wiki.seeedstudio.com/XIAO_ESP32C3_Getting_Started/", "Seeed Studio XIAO ESP32-C3 module",
    [("1","D0/GPIO2","bidirectional"),("2","D1/GPIO3","bidirectional"),("3","D2/GPIO4","bidirectional"),
     ("4","D3/GPIO5","bidirectional"),("5","D4/GPIO6","bidirectional"),("6","D5/GPIO7","bidirectional"),
     ("7","D6/GPIO21","bidirectional")],
    [("14","5V","power_in"),("13","GND","power_in"),("12","3V3","power_out"),("11","D10/GPIO10","bidirectional"),
     ("10","D9/GPIO9","bidirectional"),("9","D8/GPIO8","bidirectional"),("8","D7/GPIO20","bidirectional")], w=15.24)

ahc = rect_sym("74AHC126", "U", "74AHC126", "Package_SO:SOIC-14_3.9x8.7mm_P1.27mm",
    "https://www.ti.com/lit/ds/symlink/sn74ahc126.pdf", "Quad bus buffer, 3-state, active-high OE",
    [("1","1OE","input"),("2","1A","input"),("3","1Y","tri_state"),("4","2OE","input"),("5","2A","input"),
     ("6","2Y","tri_state"),("7","GND","power_in")],
    [("14","VCC","power_in"),("13","4OE","input"),("12","4A","input"),("11","4Y","tri_state"),
     ("10","3OE","input"),("9","3A","input"),("8","3Y","tri_state")], w=12.7)

pmos = '''	(symbol "Q_PMOS_GDS"
		(exclude_from_sim no) (in_bom yes) (on_board yes)
''' + props("Q_PMOS_GDS","Q","Q_PMOS_GDS","Package_TO_SOT_SMD:TO-252-2","","P-MOSFET, pin1=G pin2=D pin3=S (DPAK)",2.54) + '''		(symbol "Q_PMOS_GDS_0_1"
			(polyline (pts (xy 0.254 0) (xy -2.54 0)) (stroke (width 0) (type default)) (fill (type none)))
			(polyline (pts (xy 0.254 1.905) (xy 0.254 -1.905)) (stroke (width 0.254) (type default)) (fill (type none)))
			(polyline (pts (xy 0.762 -1.27) (xy 0.762 -2.286)) (stroke (width 0.254) (type default)) (fill (type none)))
			(polyline (pts (xy 0.762 0.508) (xy 0.762 -0.508)) (stroke (width 0.254) (type default)) (fill (type none)))
			(polyline (pts (xy 0.762 2.286) (xy 0.762 1.27)) (stroke (width 0.254) (type default)) (fill (type none)))
			(polyline (pts (xy 2.54 2.54) (xy 2.54 1.778) (xy 0.762 1.778)) (stroke (width 0) (type default)) (fill (type none)))
			(polyline (pts (xy 2.54 -2.54) (xy 2.54 -1.778) (xy 0.762 -1.778)) (stroke (width 0) (type default)) (fill (type none)))
			(polyline (pts (xy 0.762 -1.778) (xy 3.302 -1.778) (xy 3.302 1.778) (xy 0.762 1.778)) (stroke (width 0) (type default)) (fill (type none)))
			(polyline (pts (xy 2.286 0) (xy 1.27 0.381) (xy 1.27 -0.381) (xy 2.286 0)) (stroke (width 0) (type default)) (fill (type outline)))
			(polyline (pts (xy 0.762 0) (xy 2.54 0) (xy 2.54 -1.778)) (stroke (width 0) (type default)) (fill (type none)))
			(circle (center 1.651 0) (radius 2.794) (stroke (width 0.254) (type default)) (fill (type none)))
		)
		(symbol "Q_PMOS_GDS_1_1"
''' + pin("input",-5.08,0,0,"G","1") + pin("passive",2.54,5.08,270,"D","2") + pin("passive",2.54,-5.08,90,"S","3") + '''		)
	)
'''
with open(__import__("os").path.join(__import__("os").path.dirname(__file__), "..", "..", "lib", "Cereb.kicad_sym"),"w") as f:
    f.write('(kicad_symbol_lib\n\t(version 20231120)\n\t(generator "cereb_mklib")\n' + xiao + ahc + pmos + ')\n')
