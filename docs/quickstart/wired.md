# Use a board as a USB servo adapter

Use a Cereb board in place of a ROBOTIS U2D2 or a Feetech URT-1: plug it into the PC's USB and
into the servo bus, and [lerobot](https://github.com/huggingface/lerobot) or the servo SDKs use
its serial port as usual. No radio and no Hub.

```mermaid
flowchart LR
  PC["PC"] ---|USB| N["Node"] --- A["Arm or hand"]
```

## What you need

- **One board** ([which boards](../../README.md#hardware)).
- **Your arm or hand** with its servo power supply.
- **A PC** (Linux, macOS or Windows) with your servo software, for example lerobot.
- **A phone or laptop** to set up the board over WiFi.

## Steps

1. **Flash the board** with the latest release
   ([how](../guides/getting-started.md#flashing-a-release-image)). A freshly flashed board
   starts in setup mode, with its LED on steady.

2. **Set it up.** On your phone, join the WiFi network `Cereb-XXXX` (no password) and open
   http://192.168.4.1. Choose **Node**, **Wired**, and the **Baud rate** your servos use:
   1,000,000 for an [SO-101](https://github.com/TheRobotStudio/SO-ARM100), 4,000,000 for a
   [LEAP Hand](https://leaphand.com). Tap **Save & reboot**.

   <img src="../images/dashboard-setup-node-wired.png" width="200" alt="Setup tab: Node, Wired">

3. **Connect it:** USB to the PC, the servo connector to the arm. Turn on the arm's power.

4. **Find its serial port** ([how](../guides/getting-started.md#finding-the-serial-port)), for
   example `/dev/ttyACM0` or `COM5`.

5. **Use that port** wherever your software asks for the servo adapter's port, for example:

   ```bash
   lerobot-calibrate --robot.type=so101_follower --robot.port=/dev/ttyACM0 --robot.id=my_follower
   ```

## What you should see

- **Your software** finds the servos, exactly as with any other adapter.
- **The LED** blinks fast while there's traffic on the servo bus. Boards without an LED: the
  HAT and the Seeed board with a XIAO ESP32-C3.

## If it doesn't work

- **No servos found:** check the arm's power, and that the board's Baud rate matches the
  servos.
- **The first command after opening the port fails:** on XIAO boards, opening the port restarts
  the board. lerobot copes with this; your own script should wait about 2 seconds after opening
  the port.
- **Nothing printed on the port:** that's normal. In wired mode the port carries only servo
  traffic.

To change the board's settings later, hold its button for 3 seconds: it goes back to setup
mode, the dashboard's "Configuration Mode"
([which button](../guides/configuring.md#back-into-configuration-mode)).

More: [troubleshooting](../guides/troubleshooting.md) · [diagnostics report](diagnostics.md) · test scripts and the details of this
mode: [wired-mode guide](../guides/wired.md). RS-485 servos or CAN arms:
[motor buses](../guides/interfaces.md).
