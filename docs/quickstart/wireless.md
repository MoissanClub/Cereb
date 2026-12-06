# Control your arms wirelessly from a PC (lerobot)

Run [lerobot](https://github.com/huggingface/lerobot) with no USB cable to the arms. A
**Hub** plugs into the PC; a **node** sits on each arm. lerobot sees an ordinary serial port
for each arm and needs no changes.

```mermaid
flowchart LR
  PC["PC running lerobot"] ---|USB| H["Hub"] -.-|radio| N1["Node"] --- L["Leader arm"]
  H -.-|radio| N2["Node"] --- F["Follower arm"]
```

## What you need

- **Three boards** ([which boards](../../README.md#hardware)): one for the Hub, one per arm.
  The Hub can be a bare XIAO ESP32-C3 or C5.
- **An [SO-101](https://github.com/TheRobotStudio/SO-ARM100) leader and follower,** each with
  its servo power supply.
- **A Linux or macOS PC** with Python 3.10+ and lerobot installed (Windows isn't supported
  for this mode yet).
- **A phone or laptop** to set up the boards over WiFi.

## Steps

1. **Flash each board** with the latest release
   ([how](../guides/getting-started.md#flashing-a-release-image)). A freshly flashed board
   starts in setup mode, with its LED on steady.

2. **Set up the Hub.** On your phone, join the WiFi network `Cereb-XXXX` (no password) and
   open http://192.168.4.1. Choose **Hub**, then **Bridge**, and tap **Save & reboot**.

3. **Set up each arm's node** the same way: choose **Node**, **Wireless**, the **Arm role**
   (Leader or Follower), and **Baud rate** 1,000,000. Save & reboot.

   <table><tr><th>Hub</th><th>Node</th></tr><tr><td valign="top"><img src="../images/dashboard-setup-hub-bridge.png" width="200" alt="Setup tab: Hub, Bridge"></td><td valign="top"><img src="../images/dashboard-setup-node-wireless.png" width="200" alt="Setup tab: Node, Wireless, Leader"></td></tr></table>

   Tip: several boards' networks all look like `Cereb-XXXX`; the last four characters are
   printed on the dashboard header, so you can tell which board you're on.

4. **Connect everything.** Plug the Hub into the PC's USB. Connect each node to its arm's
   servo bus and turn on the arms' power. The nodes don't need USB any more.

5. **Install the Cereb tools** on the PC:

   ```bash
   git clone https://github.com/MoissanClub/Cereb.git
   pip install -e Cereb/host
   ```

6. **Start the bridge** and leave it running:

   ```bash
   cereb-wireless-bridge
   ```

   It prints one line per arm, ending in a port name such as `/tmp/cereb/leader-65E0`. Use
   those names in the next steps.

7. **Calibrate each arm** (in a second terminal):

   ```bash
   lerobot-calibrate --teleop.type=so101_leader --teleop.port=/tmp/cereb/leader-65E0 --teleop.id=my_leader
   lerobot-calibrate --robot.type=so101_follower --robot.port=/tmp/cereb/follower-EEBC --robot.id=my_follower
   ```

8. **Teleoperate.** Clear the space around the follower first: it moves as soon as this
   starts.

   ```bash
   lerobot-teleoperate \
       --teleop.type=so101_leader  --teleop.port=/tmp/cereb/leader-65E0   --teleop.id=my_leader \
       --robot.type=so101_follower --robot.port=/tmp/cereb/follower-EEBC --robot.id=my_follower
   ```

   Ctrl+C stops it.

## What you should see

- **LEDs:** the Hub and both nodes blink fast once the nodes have found the Hub (a few
  seconds after power-up). Boards without an LED: the HAT and the Seeed board with a XIAO
  ESP32-C3.
- **The bridge** lists both arms, `role=LEADER` and `role=FOLLOWER`.
- **The follower** follows the leader as you move it.

## If it doesn't work

- **The bridge lists no arms, or only one:** check the node has power and blinks fast. If
  it blinks slowly, it hasn't found the Hub: check the Hub was saved as **Bridge**, and that
  every board has the same **Group** (under Radio; 0 unless you changed it).
- **lerobot prints "There is no status packet!":** the arm's servo power is off, or the
  node's **Baud rate** isn't 1,000,000.
- **Random errors, or the Hub's port can't be opened:** run only one `cereb-wireless-bridge`
  at a time, and stop it before flashing the Hub.

To change a board's settings later, hold its button for 3 seconds: it goes back to setup
mode ([which button](../guides/configuring.md#back-into-configuration-mode)).

More: [troubleshooting](../guides/troubleshooting.md) · [diagnostics report](diagnostics.md) · the details of this mode, the
bridge's output and its options: [wireless + lerobot guide](../guides/wireless-lerobot.md).
Other servos (Dynamixel, RS-485) or CAN arms: [motor buses](../guides/interfaces.md).
