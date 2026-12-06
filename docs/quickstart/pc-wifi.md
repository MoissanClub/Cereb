# Use the Hub as your PC's WiFi

A Hub plugged into a PC's USB gives the PC WiFi, two ways:

- **Dongle:** the Hub joins a WiFi network, such as a robot's hotspot, and the PC reaches that
  network through it.
- **Hotspot:** the Hub runs its own WiFi network; phones and robots that join it reach the PC,
  and optionally the PC's internet.

It's a few Mbit/s: enough for control, SSH and web pages, not for video.

## What you need

- **One board** for the Hub: a bare XIAO ESP32-C3, or a XIAO ESP32-C5 for 5 GHz too.
- **A Linux or macOS PC** with Python 3.10+ (Windows isn't supported for this).
- **A phone or laptop** to set up the board over WiFi.

## Steps

1. **Flash the board** with the latest release
   ([how](../guides/getting-started.md#flashing-a-release-image)). A freshly flashed board
   starts in setup mode, with its LED on steady.

2. **Set it up.** On your phone, join the WiFi network `Cereb-XXXX` (no password) and open
   http://192.168.4.1. Choose **Hub**, then:
   - **Dongle:** the network's name and password (leave the password empty for an open
     network);
   - **Hotspot:** a name (or leave it empty for `Cereb-net-XXXX`) and a password of 8-63
     characters (or empty for an open network).

   Tap **Save & reboot**.

   <table><tr><th>Dongle</th><th>Hotspot</th></tr><tr><td valign="top"><img src="../images/dashboard-setup-hub-dongle.png" width="200" alt="Setup tab: Hub, Dongle"></td><td valign="top"><img src="../images/dashboard-setup-hub-hotspot.png" width="200" alt="Setup tab: Hub, Hotspot"></td></tr></table>

3. **Plug the Hub into the PC's USB.**

4. **Install the Cereb tools** on the PC:

   ```bash
   git clone https://github.com/MoissanClub/Cereb.git
   pip install -e Cereb/host
   ```

5. **Start the helper** in a terminal and leave it running. It needs root:

   ```bash
   sudo cereb-usb-wifi                     # Dongle: reach the joined network
   sudo cereb-usb-wifi --default-route     # Dongle: also send the PC's internet through it
   sudo cereb-usb-wifi --share-internet    # Hotspot: give its devices the PC's internet
   ```

   On macOS, `sudo` uses Apple's Python, which lacks the tools. Run
   `sudo "$(which cereb-usb-wifi)" ...` instead.

6. **Use it.**
   - **Dongle:** reach the network's devices from the PC as usual.
   - **Hotspot:** join the hotspot from a phone or robot. The PC is at 10.77.0.2.

   Ctrl+C stops the helper and undoes its network changes.

## What you should see

- **The helper** prints a status line every second, with packet counts going up as you use the
  link.
- **Dongle:** it shows the Hub joined the network and got an address.

## If it doesn't work

- **The dongle never joins:** the status line says why: wrong password, network not found
  (range, or 5 GHz on a C3), or its security is too old.
- **The PC is already on the same network** over its own WiFi: the PC keeps using its own WiFi
  for it. See [the guide](../guides/usb-wifi.md#dongle-mode) to go through the Hub on purpose.
- **Can't flash the Hub:** the helper holds its USB port; stop it first.

To change the Hub's settings later, hold its button for 3 seconds, or type `config` and press
Enter on its USB port within 2 seconds of a reset: it goes back to setup mode
([which button](../guides/configuring.md#back-into-configuration-mode)).

More: [troubleshooting](../guides/troubleshooting.md) · [diagnostics report](diagnostics.md) · routes, NAT, supported networks and
how it works: [USB WiFi guide](../guides/usb-wifi.md).
