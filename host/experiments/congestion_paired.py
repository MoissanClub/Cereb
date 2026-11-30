"""The real paired link (master firmware) while a probe board loads the channel.

Logs the leader's and follower's [status] lines (cumulative pose counters, round_trip_us) and,
per condition, reports poses delivered = d(follower received) / d(leader sent), the worst 2 s
interval, round trips and the leader's "skipped (radio busy)". With --hub, a monitor-mode Hub
also captures the poses: missed sequence numbers and the gaps between poses as it hears them
(its own losses included, so an upper bound on the follower's).
    congestion_paired.py [--hub HUB_PORT] OUT_PREFIX LEADER_PORT FOLLOWER_PORT LOAD_PORT COND...
    COND = name:channel:rate:pps:seconds  (pps 0 = no load)
The load board runs firmware/experiments/radio_probe; leader and follower run Cereb, paired.
"""
import json, re, statistics, sys, threading, time
sys.path[:0] = ["host", "host/experiments"]
import serial
from radio_probe import Probe

args = sys.argv[1:]
HUB = None
if args[0] == "--hub": HUB = args[1]; del args[:2]
out, LEADER, FOLLOWER, LOAD, *conds = args
LRE = re.compile(r"channel (\d+), paired leader.*poses sent (\d+), feedback received (\d+).*rx queue drops (\d+), round_trip_us=(-?\d+), poses skipped \(radio busy\) (\d+)")
FRE = re.compile(r"channel (\d+), paired follower.*poses received (\d+), feedback sent (\d+).*rx queue drops (\d+), round_trip_us=(-?\d+)")
samples = {"L": [], "F": []}
stop = False

def reader(port, key, rx, log):
    s = serial.Serial(); s.port = port; s.baudrate = 115200; s.timeout = 0.2; s.dtr = False; s.rts = False; s.open()
    buf = ""
    while not stop:
        buf += s.read(4096).decode(errors="replace")
        *lines, buf = buf.split("\n")
        for l in lines:
            log.write(f"{time.time():.2f} {key} {l}\n")
            m = rx.search(l)
            if m: samples[key].append((time.time(), *map(int, m.groups())))

def hub_reader(port):
    from cereb.hub_serial import HOST_SERIAL_BAUD, FrameDecoder
    from bench_latency import HEADER, MSG_PAIRED_FEEDBACK, MSG_PAIRED_POSE
    s = serial.Serial(); s.port = port; s.baudrate = HOST_SERIAL_BAUD; s.timeout = 0.01; s.dtr = False; s.rts = False; s.open()
    dec = FrameDecoder()
    while not stop:
        chunk = s.read(max(1, s.in_waiting)); now = time.time()
        for msg_type, _idx, payload in dec.feed(chunk) if chunk else []:
            if msg_type in (MSG_PAIRED_POSE, MSG_PAIRED_FEEDBACK) and len(payload) >= HEADER.size:
                hub_events.append((now, msg_type, HEADER.unpack_from(payload)[4]))

def hub_stats(t0, t1):
    from bench_latency import MSG_PAIRED_POSE
    p = [(t, q) for t, m, q in hub_events if t0 <= t <= t1 and m == MSG_PAIRED_POSE]
    if len(p) < 2: return {"hub_poses": len(p)}
    gaps = sorted((b[0] - a[0]) * 1000 for a, b in zip(p, p[1:]))
    return {"hub_poses": len(p), "hub_missed": sum(max(0, b[1] - a[1] - 1) for a, b in zip(p, p[1:])),
            "hub_gap_p99_ms": round(gaps[int(0.99 * (len(gaps) - 1))], 1), "hub_gap_max_ms": round(gaps[-1], 1),
            "hub_gaps_over_50ms": sum(g > 50 for g in gaps), "hub_gaps_over_100ms": sum(g > 100 for g in gaps)}

hub_events = []
if HUB: threading.Thread(target=hub_reader, args=(HUB,), daemon=True).start()
log = open(out + ".log", "a")
for port, key, rx in ((LEADER, "L", LRE), (FOLLOWER, "F", FRE)):
    threading.Thread(target=reader, args=(port, key, rx, log), daemon=True).start()
load = Probe(LOAD)
print(load.cmd("peer ff:ff:ff:ff:ff:ff"))
t = time.time()
while time.time() - t < 90 and not (samples["L"] and samples["F"]): time.sleep(1)
print("paired, waiting 15 s to settle", flush=True); time.sleep(15)

def window(key, t0, t1): return [x for x in samples[key] if t0 <= x[0] <= t1]
results = []
for cond in conds:
    name, ch, rate, pps, secs = cond.split(":"); pps = int(pps); secs = int(secs)
    print(load.cmd(f"cfg 2 {ch} {rate}"))
    time.sleep(3)
    t0 = time.time()
    res = load.cmd(f"run node {pps} 250 0 {secs * 1000}", timeout=secs + 10) if pps else (time.sleep(secs) or {})
    t1 = time.time()
    L, F = window("L", t0, t1), window("F", t0, t1)
    r = {"cond": name, "channel_load": ch, "rate": rate, "pps_asked": pps,
         "load_sent": res.get("tx_ok"), "load_nomem": res.get("nomem")}
    if len(L) >= 2 and len(F) >= 2:
        sent = L[-1][2] - L[0][2]; recv = F[-1][2] - F[0][2]
        r.update(pair_channel=L[-1][1], poses_sent=sent, poses_received=recv,
                 pose_delivery=round(recv / sent, 4) if sent else None,
                 fb_sent=F[-1][3] - F[0][3], fb_received=L[-1][3] - L[0][3],
                 leader_skipped=L[-1][6] - L[0][6], leader_rxq_drops=L[-1][4] - L[0][4],
                 follower_rxq_drops=F[-1][4] - F[0][4])
        # Worst status interval: follower receipts per second between consecutive lines.
        rates = [(b[2] - a[2]) / (b[0] - a[0]) for a, b in zip(F, F[1:]) if b[0] > a[0]]
        r["worst_interval_poses_per_s"] = round(min(rates), 1) if rates else None
        rtt = [x[5] / 1000 for x in L + F if x[5] > 0]
        if rtt:
            rtt.sort()
            r.update(rtt_n=len(rtt), rtt_med=round(statistics.median(rtt), 2),
                     rtt_p90=round(rtt[int(0.9 * (len(rtt) - 1))], 2), rtt_max=round(rtt[-1], 2))
    if HUB: r.update(hub_stats(t0, t1))
    results.append(r); print(json.dumps(r), flush=True)
    json.dump(results, open(out + ".json", "w"), indent=1)
    time.sleep(5)
stop = True
