# Using lerobot over wireless

> **New to this?** Start with the [quickstart](../quickstart/wireless.md); this page is the reference.

[lerobot](https://github.com/huggingface/lerobot) (`lerobot-calibrate`, `lerobot-teleoperate`,
...) talks to wireless arms through `cereb-wireless-bridge`
([wireless_serial_bridge.py](../../host/cereb/tools/wireless_serial_bridge.py)), which gives
every node registered with the Hub its own serial port. lerobot needs no code changes.

- **Needs the host tools:** [Install the host tools](getting-started.md#install-the-host-tools).
- **lerobot version:** the calibration paths below are lerobot 0.5's (`so_leader`,
  `so_follower`); older releases use `so101_leader` / `so101_follower`.

**1. Configure the boards** ([configuring.md](configuring.md)):

| Board | Role | Mode / Hub mode | Arm role | Baud rate |
|---|---|---|---|---|
| Hub, USB to the PC | Hub | Bridge | -- | -- |
| Node on the leader arm ([SO-101](https://github.com/TheRobotStudio/SO-ARM100)) | Node | Wireless | Leader | 1,000,000 |
| Node on the follower arm | Node | Wireless | Follower | 1,000,000 |

<table><tr><th>Hub</th><th>Leader and follower node (Arm role per arm)</th></tr><tr><td valign="top"><img src="../images/dashboard-setup-hub-bridge.png" width="220" alt="Setup tab: Hub, Bridge"></td><td valign="top"><img src="../images/dashboard-setup-node-wireless.png" width="220" alt="Setup tab: Node, Wireless, Leader"></td></tr></table>

- **Arm role** in wireless mode only names the PC link (`/tmp/cereb/leader-XXXX`).
- **Nodes only need power** once configured; their USB cable can be unplugged.

**2. Check that the nodes registered** (use the Hub's port):

```bash
cereb-list-nodes            # or: cereb-list-nodes 47B0 (the Hub's MAC suffix)
#   node_index=0  mac=B0:A6:04:06:65:E0  arm=SO101_ARM  role=LEADER
#   node_index=1  mac=B0:A6:04:06:EE:BC  arm=SO101_ARM  role=FOLLOWER
```

**3. Start the bridge and leave it running:**

```bash
cereb-wireless-bridge       # or: --hub-port 47B0 / --hub-port /dev/ttyACM0
# [bridge] node_index=0 ... role=LEADER    -> /dev/pts/3  (/tmp/cereb/leader-65E0)
# [bridge] node_index=1 ... role=FOLLOWER  -> /dev/pts/5  (/tmp/cereb/follower-EEBC)
```

Each node gets a PTY plus a stable symlink, `/tmp/cereb/<role>-<last 4 MAC digits>`. The
symlink stays the same across bridge restarts; the `/dev/pts/N` number may not. A node that
registers later is picked up within ~5s. Run only **one** bridge per Hub: two processes on
the same Hub port steal each other's replies.

**4. Calibrate each arm** (in another terminal, with the lerobot environment active):

```bash
lerobot-calibrate --teleop.type=so101_leader  --teleop.port=/tmp/cereb/leader-65E0   --teleop.id=my_leader_arm
lerobot-calibrate --robot.type=so101_follower --robot.port=/tmp/cereb/follower-EEBC --robot.id=my_follower_arm
```

Calibration is saved only when the range-of-motion step ends with Enter, to
`~/.cache/huggingface/lerobot/calibration/teleoperators/so_leader/<teleop.id>.json` and
`.../calibration/robots/so_follower/<robot.id>.json`. `HF_LEROBOT_CALIBRATION` or
`--teleop.calibration_dir` / `--robot.calibration_dir` change the location. Later commands
must use the same ids.

**5. Teleoperate.** The follower's torque is enabled and it moves to match the leader, so
clear its workspace first:

```bash
lerobot-teleoperate \
    --teleop.type=so101_leader  --teleop.port=/tmp/cereb/leader-65E0   --teleop.id=my_leader_arm \
    --robot.type=so101_follower --robot.port=/tmp/cereb/follower-EEBC --robot.id=my_follower_arm
```

Ctrl+C stops it. Each loop reads the leader and writes the follower through the Hub, about
8-10ms per arm, so the loop rate is lower than over wired USB.

**Reading the bridge output:** every 60s (and at exit) it prints one line per node, e.g.
`node 0: 30173 relays, 140 retried (134 slow, 1 lost), 0 failed, 0 stale replies dropped;
no-reply writes: ...`.
- `retried`: a response took longer than 15ms, so the request was resent. `slow` responses
  turned up late; `lost` ones never arrived. Both are normal at low rates and invisible to
  lerobot.
- `failed`: no response on any attempt. lerobot reports these as "There is no status
  packet!", and each one is also printed immediately.
- `stale replies dropped`: a reply that came after lerobot had already sent its next request
  (it gave up); passing it on would put every later reply one request behind.
- `no-reply writes` (e.g. lerobot-teleoperate's sync_write): repeated writes are sent as a
  `stream`, with no wait and no acknowledgement; one-off writes wait for the node's
  acknowledgement, and `unconfirmed` counts those that never got one. lerobot expects no reply
  to these and sees no error.
- `relay error (no such node)`: the Hub has no node at that index (the node went quiet and
  was forgotten, or the Hub rebooted). The bridge re-reads the Hub's node list at once; check
  the node's power and range, and restart the bridge if the node comes back under a new
  index.

**Troubleshooting:**
- **`--verbose`** on the bridge logs every request with its node, round-trip time and reply.
- **"There is no status packet!" on every request:** usually the arm's servo power is off.
- **Torque stays on after a test script:** scripts that write Goal_Position (e.g.
  [test_sync_arm.py](../../host/tests/hardware/test_sync_arm.py)) leave it on; STS servos
  enable torque on any goal-position write.
- **Bridge timeouts** are tuned to lerobot's ~50ms reply timeout and to how slowly servos
  answer EEPROM writes during calibration. Read
  [bring-up-notes.md §6.5](../history/bring-up-notes.md#65-one-firmware-image-validation-and-bring-up)
  ("Wireless mode with lerobot calibration") before changing them.
