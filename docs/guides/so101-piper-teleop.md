# Teleoperating a PiPER from an SO-101 leader

An SO-101 leader arm drives an AgileX PiPER, both on wireless Cereb nodes through one Hub.
`host/cereb/tools/so101_piper_teleop.py` reads the leader and commands the PiPER at 200 Hz from
the PC. (Phase 3 on the [roadmap](../roadmap.md) moves this onto the nodes, with no PC.)

Status (2026-10-30): tested against the fake PiPER (`cereb.tools.fake_piper`) with a pretend
leader. **Not yet tried with a real leader or a real PiPER.**

**1. The boards** ([configuring.md](configuring.md)), all in the same group:

| Board | Device role | Mode | Motor bus |
|---|---|---|---|
| Hub, USB to the PC | Hub | `bridge` | -- |
| Node on the SO-101 leader | Node | `wireless` | TTL (SO-101, pinned Leader) |
| Node on the PiPER (J6 to the arm's CAN) | Node | `wireless` | CAN, 1 Mbit/s |

A board drives one motor bus at a time, so the leader and the PiPER each need their own node.

**2. The bridge and the PiPER's CAN interface:**

```bash
cereb-wireless-bridge
# [bridge] node_index=0 ... role=LEADER -> /dev/pts/3  (/tmp/cereb/leader-65E0)
# [bridge] node_index=1 ... CAN         -> /dev/pts/4  (/tmp/cereb/can-BBA8)
sudo tools/slcan_up.sh /tmp/cereb/can-BBA8 can_left    # in your own terminal
```

**3. A Python environment** with lerobot (for the leader and its calibration), `piper_sdk` and
`python-can`. The leader needs a lerobot calibration (`lerobot-calibrate`, e.g. id
`leader_arm_1`).

**4. Dry run: nothing is sent to the arm.** Each line shows what would be sent, with the PiPER's
own joints underneath (read-only):

```bash
python -m cereb.tools.so101_piper_teleop --leader /tmp/cereb/leader-65E0 --piper can_left
```

**5. Align.** Hold the leader in the PiPER's current pose (the PiPER's rest pose is the easiest),
then:

```bash
python -m cereb.tools.so101_piper_teleop --leader /tmp/cereb/leader-65E0 --piper can_left --align
```

This sets each joint's offset in `~/.config/cereb/so101_piper.json`.

**6. Check every joint in the dry run.**
- Move one leader joint at a time. The matching PiPER joint must change the same way the PiPER
  should move.
- If a joint goes the wrong way, set its `sign` to -1 in the mapping file and align again.
- Watch for "clamped": the PiPER's limits.
- **Mapping:**
  - shoulder pan -> J1, shoulder lift -> J2, elbow -> J3, wrist flex -> J5, wrist roll -> J6;
  - J4 (forearm roll) held at 0;
  - gripper 0-100% -> 0-70 mm (`invert` if it's backwards).
- When every joint is right, set `"confirmed": true` in the file.

**7. Live,** with someone at the PiPER:

```bash
python -m cereb.tools.so101_piper_teleop --leader /tmp/cereb/leader-65E0 --piper can_left --live
```

- **It refuses to start:**
  - with an unconfirmed mapping;
  - with a PiPER in leader (teaching) mode (no joint feedback);
  - with no fresh leader pose.
- **Starting:**
  - it enables the PiPER;
  - then ramps from where the arm is to the leader's pose at `--start-speed` (10 deg/s);
  - then follows at up to `--max-speed` (60 deg/s) per joint.
- **Stopping:**
  - Ctrl-C (or `kill`) stops sending, and the PiPER holds its position, enabled.
  - The program never disables the arm: that would drop a raised arm.
- **If the leader stops answering for 0.1 s:** commands stop and the PiPER holds. When the leader
  answers again, it ramps again from where the arm is. After 5 s it exits.

**Trying it with no arms:** `--leader fake` moves a pretend leader. With the fake PiPER on another
Cereb (`python -m cereb.tools.fake_piper PORT`), `--live` runs without a confirmed mapping.
`--leader fake-stall` also goes silent for 2 s.
