# Using lerobot over wireless

lerobot (`lerobot-calibrate`, `lerobot-teleoperate`, ...) talks to wireless arms through
`cereb-wireless-bridge` (`host/cereb/tools/wireless_serial_bridge.py`), which gives every node registered with the Hub its own serial
port. lerobot needs no code changes.

**1. Configure the boards** ([configuring.md](configuring.md)):

| Board | Device role | Mode | Pinned role | Arm type |
|---|---|---|---|---|
| Hub, USB to the PC | Hub | `bridge` | -- | -- |
| Node on the leader arm | Node | `wireless` | Leader | SO-101 |
| Node on the follower arm | Node | `wireless` | Follower | SO-101 |

Nodes only need power once configured; their USB cable can be unplugged.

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
`node 0: 30173 relays, 140 retried (134 slow, 1 lost), 0 failed, 0 unconfirmed no-reply writes`.
- `retried`: a response took longer than 15ms, so the request was resent. `slow` responses
  turned up late; `lost` ones never arrived. Both are normal at low rates and invisible to
  lerobot.
- `failed`: no response on any attempt. lerobot reports these as "There is no status
  packet!", and each one is also printed immediately.
- `unconfirmed`: a broadcast write (e.g. lerobot-teleoperate's sync_write) whose acknowledgement never
  came. lerobot expects no reply to these and sees no error; the next loop's write supersedes it.

**Troubleshooting:** add `--verbose` to the bridge to log every request with its node,
round-trip time and reply. "There is no status packet!" on every request usually means the
arm's servo power is off. Test scripts that write Goal_Position (e.g. `test_sync_arm.py`)
leave the servos' torque on: STS servos enable torque on any goal-position write. The bridge's
timeouts are tuned to lerobot's ~50ms reply timeout and to how slowly servos
answer EEPROM writes during calibration. Read history/bring-up-notes.md §6.5 ("Wireless mode with lerobot
calibration") before changing them.
