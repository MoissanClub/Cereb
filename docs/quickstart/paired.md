# Leader → follower with no PC

Move a leader arm by hand and a follower arm copies it, with no PC and no cables between the
arms. Each arm has a **node**; the two find each other by radio when they're powered up.

**Watch it** (22 s; the setup and the first moves sped up, the egg in real time):

[![Two SO-101 arms, no PC: the follower copies the leader and picks up an egg](https://img.youtube.com/vi/7uW6UmKKwzk/hqdefault.jpg)](https://youtu.be/7uW6UmKKwzk)

```mermaid
flowchart LR
  L["Leader arm"] --- N1["Node"] -.-|radio, 50 times a second| N2["Node"] --- F["Follower arm"]
```

## What you need

- **Two boards** ([which boards](../../README.md#hardware)), one per arm.
- **An [SO-101](https://github.com/TheRobotStudio/SO-ARM100) leader and follower,** each with
  its servo power supply. Paired mode supports the SO-101 only so far.
- **A phone or laptop** to set up the boards over WiFi.
- **Once, for calibration:** a PC with [lerobot](https://github.com/huggingface/lerobot).

## Steps

1. **Calibrate both arms with lerobot,** if you haven't already. lerobot saves the calibration
   in the arm's own servos, and the node reads it from there. The easiest way is through the
   node itself, used as a USB adapter: follow the [wired quickstart](wired.md), run
   `lerobot-calibrate` for each arm, then come back here.

2. **Flash each board** with the latest release
   ([how](../guides/getting-started.md#flashing-a-release-image)), unless you already did in
   step 1. A freshly flashed board starts in setup mode, with its LED on steady.

3. **Set up the leader's node.** On your phone, join the WiFi network `Cereb-XXXX` (no
   password) and open http://192.168.4.1. Choose **Node**, **Paired**, Arm role **Leader**,
   Robot **SO-101 arm**, Baud rate **1,000,000**. Tap **Save & reboot**.

   <img src="../images/dashboard-setup-node-paired.png" width="200" alt="Setup tab: Node, Paired, Leader">

4. **Set up the follower's node** the same way, with Arm role **Follower**.

5. **Clear the space around the follower.** As soon as both are on, it moves (slowly) to
   match the leader.

6. **Power up both arms and their nodes.** The nodes don't need USB.

7. **Move the leader by hand.** The follower copies it.

## What you should see

- **The leader** goes limp (torque off), so you can move it by hand.
- **The follower** holds its position, then moves slowly to the leader's pose, then follows it
  closely.
- **LEDs** blink fast once the two are paired, within a second or two. Boards without an LED:
  the HAT and the Seeed board with a XIAO ESP32-C3.

## If it doesn't work

- **LEDs blink slowly, nothing pairs:** check one node is **Leader** and the other
  **Follower**, and both have the same **Group** (under Radio; 0 unless you changed it).
- **One arm doesn't move or answer:** check its servo power and that its node's Baud rate is
  1,000,000. An uncalibrated arm refuses to run: calibrate it (step 1).
- **The follower stops moving:** if the link drops, it holds its last position and catches up
  again (slowly) when the leader is back.

To change a board's settings later, hold its button for 3 seconds: it goes back to setup
mode, the dashboard's "Configuration Mode"
([which button](../guides/configuring.md#back-into-configuration-mode)).

## Optional: watch it from a PC

A third board as a **Hub** in **Monitor** mode, plugged into a PC, listens to the pair without
disturbing it. With the [Cereb tools](../guides/getting-started.md#install-the-host-tools)
installed, `cereb-paired-monitor` shows each joint of both arms and the packet loss.

More: [troubleshooting](../guides/troubleshooting.md) · [diagnostics report](diagnostics.md) · how paired mode works, the monitor's
options, servo power coming and going: [paired-mode guide](../guides/paired.md). Two pairs side
by side: [groups](../guides/configuring.md#groups-several-sets-of-boards-side-by-side).
