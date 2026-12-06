# Update the firmware

A board that already runs Cereb updates over WiFi from your phone, and keeps its settings. A
new board is flashed over USB once.

## Update over WiFi

1. **Download** the plain `.bin` for your board from the latest
   [release](https://github.com/MoissanClub/Cereb/releases) (not the `-full.bin`):

   | Board | File |
   |---|---|
   | Seeed bus servo board with a XIAO ESP32-C3 | `cereb-X.Y.Z-seeed-bus-servo-xiao-c3-hwv1.bin` |
   | Seeed bus servo board with a XIAO ESP32-C5 | `cereb-X.Y.Z-seeed-bus-servo-xiao-c5-hwv1.bin` |
   | Waveshare Bus Servo Driver HAT (A) | `cereb-X.Y.Z-ws-bus-servo-hat-a-hwA.bin` |
   | Cereb carrier v2, or a bare XIAO, with a XIAO ESP32-C3 | `cereb-X.Y.Z-cereb-carrier-v2-c3-hwv2.bin` |
   | Cereb carrier v2, or a bare XIAO, with a XIAO ESP32-C5 | `cereb-X.Y.Z-cereb-carrier-v2-c5-hwv2.bin` |

2. **Put the board in setup mode:** hold its button for 3 seconds
   ([which button](../guides/configuring.md#back-into-configuration-mode)). Its LED goes on
   steady.

3. **Upload.** On your phone, join the board's WiFi `Cereb-XXXX` and open
   http://192.168.4.1. On the **Device** tab, under **Firmware update**, pick the file and tap
   **Upload & reboot**.

   <img src="../images/dashboard-device.png" width="200" alt="Device tab: This board, Diagnostics, Firmware update">

4. **Wait about 10 seconds.** The board restarts with the new firmware and its saved settings.

5. **Update the other boards too** when the dashboard says "The protocol changes": boards on
   different protocols don't work together.

## What you should see

- **The Device tab** shows the new version the next time you open it.
- **A wrong file is refused** before it's uploaded: the board checks the image is for its own
  board.
- **If the new firmware fails to start,** the board goes back to the previous version by itself.

## A new board, or one the WiFi update refuses

Flash the `-full.bin` over USB once
([how](../guides/getting-started.md#flashing-a-release-image)). This also clears the board's
settings, so set it up again afterwards.

More: update from a PC with `cereb-ota`, your own builds, the release files:
[updates and releases guide](../guides/ota-and-releases.md).
