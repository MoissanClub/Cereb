"""Radio probe link under congestion (docs/history/measurements.md, "Congested channel").

Link: HUB and NODE probe boards stream paired-mode traffic at each other (50/s x 40 B each way,
unicast or broadcast) and the hub pings the node 50/s (unicast). Load: a third probe board
broadcasting 250 B packets at a set rate, or real WiFi traffic (curl downloads through an
interface on the house network).
    congestion_probe.py OUT HUB_PORT NODE_PORT [LOAD_PORT] -- COND...
    COND = name:band:channel:rate:u|b:LOAD:seconds
    LOAD = none | probe/<band>/<channel>/<rate>/<pps> | curl/<iface>/<streams>
         | ping/<iface>/<streams>/<size>   (2 ms pings of <size> bytes to the WiFi router)

The curl and ping loads run over an ordinary WiFi network on <iface>: set CEREB_LOAD_WIFI to its
NetworkManager connection name and CEREB_LOAD_GATEWAY to its router's address.
"""
import json, os, subprocess, sys, threading, time
sys.path[:0] = ["host", "host/experiments"]
from radio_probe import Probe

URL = "https://speed.cloudflare.com/__down?bytes=1000000000"
argv = sys.argv[1:]
sep = argv.index("--")
out, hub_port, node_port, *rest = argv[:sep]
conds = argv[sep + 1:]
hub, node = Probe(hub_port), Probe(node_port)
load = Probe(rest[0]) if rest else None
hmac, nmac = hub.cmd("mac")["mac"], node.cmd("mac")["mac"]
print(hub.cmd(f"peer {nmac}"), node.cmd(f"peer {hmac}"))
if load: print(load.cmd("peer ff:ff:ff:ff:ff:ff"))

def curl_load(iface, streams, secs):
    procs = [subprocess.Popen(["curl", "-s", "-o", "/dev/null", "-w", "%{size_download}", "--interface", iface,
                               "-m", str(secs), URL], stdout=subprocess.PIPE, text=True) for _ in range(streams)]
    total = 0
    for p in procs:
        o = p.communicate()[0].strip()
        try: total += int(float(o))
        except ValueError: pass
    return {"curl_mbit_s": round(total * 8 / secs / 1e6, 1)}

LOAD_WIFI = os.environ.get("CEREB_LOAD_WIFI", "")        # NetworkManager connection for the load
LOAD_GATEWAY = os.environ.get("CEREB_LOAD_GATEWAY", "")  # its router, the ping target


def ensure_link(iface):
    """The RT5370 drops off the house WiFi when idle; rejoin before using it."""
    for _ in range(3):
        if "Connected to" in subprocess.run(["iw", "dev", iface, "link"], capture_output=True, text=True).stdout and \
           subprocess.run(["ping", "-I", iface, "-c", "2", "-W", "1", LOAD_GATEWAY], capture_output=True).returncode == 0:
            return True
        subprocess.run(["nmcli", "con", "up", LOAD_WIFI, "ifname", iface], capture_output=True, timeout=60)
    return False

def ping_load(iface, streams, size, secs):
    procs = [subprocess.Popen(["ping", "-I", iface, "-i", "0.002", "-s", size, "-w", str(secs), "-q", LOAD_GATEWAY],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) for _ in range(streams)]
    tx = rx = 0
    for p in procs:
        o = p.communicate()[0]
        m = __import__("re").search(r"(\d+) packets transmitted, (\d+) received", o)
        if m: tx += int(m.group(1)); rx += int(m.group(2))
    return {"ping_pps": round(tx / secs), "ping_lost": round(1 - rx / tx, 3) if tx else None}

results = []
for c in conds:
    name, band, ch, rate, mode, ld, secs = c.split(":"); secs = int(secs)
    r = {"cond": name, "band": band, "channel": int(ch), "rate": rate, "mode": mode, "load": ld}
    for b in (hub, node):
        rc = b.cmd(f"cfg {band} {ch} {rate}")
        if not rc.get("ok"): print("cfg failed", rc)
        b.cmd(f"bcast {1 if mode == 'b' else 0}")
    loadres = {}
    lt = None
    if ld.startswith("probe/"):
        _, lb, lch, lrate, pps = ld.split("/")
        print(load.cmd(f"cfg {lb} {lch} {lrate}"))
        lt = threading.Thread(target=lambda: loadres.update(load.cmd(f"run node {pps} 250 0 {(secs + 4) * 1000}", timeout=secs + 15)))
    elif ld.startswith("curl/"):
        _, iface, n = ld.split("/")
        lt = threading.Thread(target=lambda: loadres.update(curl_load(iface, int(n), secs + 6)))
    elif ld.startswith("ping/"):
        _, iface, n, size = ld.split("/")
        if not ensure_link(iface): print("dongle not on the house WiFi", flush=True)
        lt = threading.Thread(target=lambda: loadres.update(ping_load(iface, int(n), size, secs + 4)))
    time.sleep(1.5)  # a channel change takes about a second to settle
    if lt: lt.start(); time.sleep(2)
    res = {}
    tn = threading.Thread(target=lambda: res.update(node=node.cmd(f"run node 50 40 0 {secs * 1000}", timeout=secs + 10)))
    tn.start()
    res["hub"] = hub.cmd(f"run hub 50 40 50 {secs * 1000}", timeout=secs + 10)
    tn.join()
    if lt: lt.join()
    h, n = res["hub"], res["node"]
    r.update(
        hub_to_node=round(n["rx_stream"] / h["sent"], 4) if h["sent"] else None,
        node_to_hub=round(h["rx_stream"] / n["sent"], 4) if n["sent"] else None,
        ping_delivered=round(h["rx_pongs"] / h["pings"], 4) if h["pings"] else None,
        rtt_ms={k: round(v / 1000, 2) for k, v in h["rtt_us"].items() if k != "n"},
        max_gap_ms={"at_node": round(n["max_gap_us"] / 1000, 1), "at_hub": round(h["max_gap_us"] / 1000, 1)},
        gaps_over_100ms=n["gaps_100ms"] + h["gaps_100ms"], gaps_over_50ms=n["gaps_50ms"] + h["gaps_50ms"],
        nomem=h["nomem"] + n["nomem"], tx_fail=h["tx_fail"] + n["tx_fail"],
        other_heard=n["rx_other"],
        load_sent=loadres.get("tx_ok"), load_nomem=loadres.get("nomem"), curl_mbit_s=loadres.get("curl_mbit_s"),
        ping_pps=loadres.get("ping_pps"), ping_lost=loadres.get("ping_lost"),
        dup={"at_node": n.get("rx_dup"), "at_hub": h.get("rx_dup")})
    results.append(r)
    print(json.dumps(r), flush=True)
    json.dump(results, open(out + ".json", "w"), indent=1)
