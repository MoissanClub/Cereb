import pcbnew, sys
b=pcbnew.LoadBoard(sys.argv[1]); b.BuildConnectivity()
zs=[b.GetArea(i) for i in range(b.GetAreaCount())]
v=pcbnew.ZONES(); [v.append(z) for z in zs]
print("fill", pcbnew.ZONE_FILLER(b).Fill(v), flush=True)
b.Save(sys.argv[2]); print("saved", flush=True)
