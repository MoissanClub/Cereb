# Paired mode (SO-101 leader → follower, no PC)

> **New to this?** Start with the [quickstart](../quickstart/paired.md); this page is the reference.

Two nodes drive a leader and a follower [SO-101](https://github.com/TheRobotStudio/SO-ARM100)
directly over ESP-NOW. A Hub is optional, and
only observes (`monitor` mode).

**1. Calibrate both arms with [lerobot](https://github.com/huggingface/lerobot) first** (wired
or wireless: [wired.md](wired.md), [wireless-lerobot.md](wireless-lerobot.md)). lerobot stores
each arm's calibration in that arm's own servos (`Min/Max_Position_Limit`), and each node reads
it from there at boot. No calibration file goes on the node.

**2. Configure the boards** (Configuration AP Mode dashboard):

| Board | Role | Mode / Hub mode | Arm role | Arm type | Baud rate |
|---|---|---|---|---|---|
| Node on the leader arm | Node | Paired | Leader | SO-101 arm | 1,000,000 |
| Node on the follower arm | Node | Paired | Follower | SO-101 arm | 1,000,000 |
| Hub (optional) | Hub | Monitor | -- | -- | -- |

<table><tr><th>Leader and follower node (Arm role per arm)</th><th>Hub (optional)</th></tr><tr><td valign="top"><img src="../images/dashboard-setup-node-paired.png" width="220" alt="Setup tab: Node, Paired, Leader"></td><td valign="top"><img src="../images/dashboard-setup-hub-monitor.png" width="220" alt="Setup tab: Hub, Monitor"></td></tr></table>

**3. Power them up.** The nodes pair within about a second (a bind that isn't confirmed
within 3 s is dropped and discovery starts again):
- **Leader:** torque off (move it by hand); streams its pose at 50Hz.
- **Follower:** configured like lerobot's SO follower (position mode, P/I/D 16/0/32, gripper
  torque/current limits), holds its position with torque on, then **soft-starts**: it moves
  toward the leader at ≤ ~88°/s until it has caught up, then tracks directly. Clear its
  workspace before powering up.
- **If the link drops,** the follower holds its last position. When the leader is back, it
  re-pairs (after the 6s liveness timeout) and soft-starts again.

Poses are sent lerobot-normalized (range mode: −100…100, gripper 0…100), so arms with
different calibrated ranges match, exactly like `lerobot-teleoperate`. The follower reports
present position (normalized), signed load and signed speed per joint at 50Hz.

**Watch it** without disturbing it (opening a node's USB serial port resets that node). Needs
the host tools: [Install the host tools](getting-started.md#install-the-host-tools).

```bash
cereb-paired-monitor   # --hub-port 47B0 if several boards are plugged in; leader vs follower per joint, load, speed, packet loss
# long run: one CSV row per second, a summary line every 60s, stop after 6 hours
cereb-paired-monitor --log paired_run.csv --quiet --seconds 21600
```

On a node's USB serial: `check` (calibration read from the servos, positions, torque;
read-only) and `status`. An arm with an uncalibrated joint (range 0..4095) refuses to stream
and says so at boot. The exception is the wrist roll (servo 5): lerobot before 2026-04-21
calibrated it as a full turn and wrote 0..4095 on purpose, so that range is accepted there.
Leader and follower should then both be calibrated the same way: a full-turn wrist on one arm
and a recorded wrist range on the other map the wrist roll at different scales (as in lerobot).

**Which port is the Hub?** The host tools (`cereb-paired-monitor`, `cereb-list-nodes`,
`cereb-wireless-bridge`) find it without opening any port. With only the Hub
plugged in, they use it. Otherwise pass `--hub-port` with a path or the Hub's MAC suffix (the
`Cereb-XXXX` name, e.g. `47B0`), or set `CEREB_HUB_PORT` once in your shell.

**Servo power on later, or lost for a moment:** each node reads its arm again every 2 s while it
isn't answering (and counts it lost after 0.5 s of failed reads). When the arm answers, a leader
turns torque off and streams again, and a follower holds its position and soft-starts toward the
leader -- so the follower arm moves by itself as soon as its power comes back.
