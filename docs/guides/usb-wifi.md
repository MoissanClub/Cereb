# The Hub as the PC's WiFi (dongle and hotspot)

> **New to this?** Start with the [quickstart](../quickstart/pc-wifi.md); this page is the reference.

Two Hub modes turn a Cereb Hub into WiFi for the PC it's plugged into. IPv4 packets go over
the Hub's USB serial port; `cereb-usb-wifi` on the PC turns them into a network interface
(`cereb0` on Linux, `utunN` on macOS).

- **Dongle:** the Hub joins a WiFi network (2.4 or 5 GHz on a C5). The PC reaches that network
  through it; with `--default-route`, the internet too.
- **Hotspot:** the Hub runs its own WiFi network (2.4 or 5 GHz on a C5). Devices that join it
  reach the PC, and with `--share-internet` the PC's internet.

No ESP-NOW runs in these modes: the board is not a Cereb Hub for nodes at the same time.
Code: [`firmware/src/net/usb_wifi.cpp`](../../firmware/src/net/usb_wifi.cpp),
[`host/cereb/tools/usb_wifi.py`](../../host/cereb/tools/usb_wifi.py).

- **Tested (2026-10-30):** both modes on a XIAO ESP32-C5 Hub (2.4 and 5 GHz; Ubuntu and
  macOS) and a XIAO ESP32-C3 Hub (2.4 GHz; Ubuntu); about 4-6 Mbit/s each way. Results:
  [history/measurements.md](../history/measurements.md#usb-wifi-dongle-and-hotspot-results-2026-10-30).
- **Not yet tested:** the Waveshare HAT (its USB goes through a CH343 chip).

## Setting it up

1. **Hub settings** (dashboard, [configuring.md](configuring.md)): Role Hub, then Hub mode:
   - **Dongle:**
     - Network to join and its password;
     - Band (C5 only): Auto, 2.4 GHz or 5 GHz.
   - **Hotspot:**
     - Hotspot name (empty: `Cereb-net-XXXX`, the MAC's last four hex digits);
     - password (empty for an open network, otherwise 8-63 characters);
     - band and channel under Radio.

   <table><tr><th>Dongle</th><th>Hotspot</th></tr><tr><td valign="top"><img src="../images/dashboard-setup-hub-dongle.png" width="220" alt="Setup tab: Hub, Dongle"></td><td valign="top"><img src="../images/dashboard-setup-hub-hotspot.png" width="220" alt="Setup tab: Hub, Hotspot"></td></tr></table>

   The dongle's and the hotspot's names and passwords are kept apart, so switching modes loses
   neither. Passwords never leave the board: the dashboard shows only whether one is saved.
2. **On the PC** ([install the host tools](getting-started.md#install-the-host-tools), or run
   from the repo with Python 3 and `pyserial`), as root in a terminal:
   ```
   sudo PYTHONPATH=host python3 -m cereb.tools.usb_wifi [PORT] [--default-route] [--share-internet]
   ```
   or `sudo cereb-usb-wifi ...` when the host package is installed.
   - **macOS:** use your own Python: `sudo` runs Apple's `/usr/bin/python3`, which has no
     pyserial. `sudo PYTHONPATH=host "$(which python3)" -m cereb.tools.usb_wifi ...`
   - **PORT:** the Hub's serial port. It defaults to the only Espressif port on Linux, or the
     only `/dev/cu.usbmodem*` on macOS; give it when there are several.
   - **`--name`:** the interface name on Linux (default `cereb0`).
   - **Leave it running.** Ctrl-C (or SIGTERM) removes its routes and NAT, and the interface
     goes away with it.
   - **It holds the Hub's serial port:** stop it before flashing the Hub.
   - **macOS:** `pfctl` printing "No ALTQ support in kernel" is normal, not an error.

It prints the Hub's state and its once-a-second `[status]` line (packets each way, drops).

## Dongle mode

- **Default:** only the joined network's subnet is routed through the Hub.
- **If the PC is already on that network itself** (for example over its own WiFi): its own
  interface stays preferred, and the helper says so. Reach the network through the Hub
  explicitly:
  - **Linux:** `ping -I cereb0 ...`, `curl --interface cereb0 ...`;
  - **macOS:** the helper adds the subnet route and a default route *scoped* to `utunN`
    (`route -ifscope`), so sockets bound to it go through the Hub (`ping -b utunN`,
    `curl --interface utunN`) and everything else goes as before.
- **`--default-route`:** all IPv4 internet traffic goes through the Hub. It adds 0/1 and
  128/1, so the PC's own default route stays and comes back when the helper stops.
- **IPv4 only:** IPv6 traffic still uses the PC's other interfaces. DNS stays as the PC has it.
- **What the network sees:** NAT on the Hub, so it sees only the Hub's own address.

## Hotspot mode

- **The Hotspot network:** 192.168.77.0/24. The Hub is 192.168.77.1 and hands out .2 onwards
  (up to 8 clients), with the Hub as router and 1.1.1.1 as DNS.
- **What the helper sets up:**
  - **By default:** a route to that network through the Hub, so the PC reaches its clients.
  - **`--share-internet`:** also IP forwarding and NAT on the PC, out of the PC's default
    interface, so clients reach the internet:
    - Linux: iptables, or nft when iptables is missing;
    - macOS: pf, in the anchor `com.apple/cereb-usb-wifi`.

    It's undone on exit.
- **Clients and the PC:** clients reach the PC at 10.77.0.2. Anything on the PC that listens
  on all interfaces is reachable from the hotspot.

## Limits

- **Speed:** a few Mbit/s, set by the USB serial link (USB full speed): about 4-6 Mbit/s each
  way. Fine for control, telemetry, SSH and web pages; not for video.
- **Networks:** WPA3, WPA2, and older WPA (TKIP) or WEP with a password, or open (leave the
  password empty: an open network with a password saved is never joined). No enterprise
  (802.1X) logins. Captive portals need a browser on the PC with `--default-route`.
  - **Joined `LeKiwi-RoboNet` (2026-11-06),** a robot hotspot on older WPA security, 5 GHz
    channel 149, after accepting it (`WiFi.setMinSecurity(WIFI_AUTH_WEP)`).
- **A join that never finishes:** the `[status]` line says why, "(last attempt: reason N,
  NAME)", and the status JSON has `"reason"`:
  - 211 `NO_AP_FOUND_IN_AUTHMODE_THRESHOLD`: found, but its security is below the minimum;
  - 201 `NO_AP_FOUND`: not seen (range, band);
  - 15 or 202, `4WAY_HANDSHAKE_TIMEOUT` or `AUTH_FAIL`: wrong password.
  - 36 `STA_LEAVING` right after boot is the Hub's own first reconnect, not a failure.
- **The link:**
  - MTU 1400 on both ends;
  - the Hub doesn't reassemble IPv4 fragments;
  - when it's full, packets are dropped and counted (TCP slows down to fit).

## How it works

- **USB:** on the C3/C5's own USB, the Hub uses ESP-IDF's `usb_serial_jtag` driver in these
  modes, not Arduino's `Serial`, which moved received bytes one at a time and lost most packets
  above about 2 Mbit/s.
  - **Boot output:** in these modes the boot log is short: just the 2 s `config` prompt,
    then `[usb_wifi]` and `[status]` lines.
  - **Getting back to Configuration Mode:** `config` + Enter within 2 s of a reset (it then
    reboots into Configuration Mode), or the BOOT/PAIR button.
- **Frames:** `serial_framing.h`'s format: `0xE8` one IPv4 packet, `0xE9` the Hub's status as
  JSON.
- **The Hub's end:** an lwIP interface, 10.77.0.1, point to point with the PC's 10.77.0.2.
  Dongle: NAT from it onto WiFi. Hotspot: it is the default route.

## Testing with a second WiFi adapter on the same PC

A USB WiFi adapter on the PC that runs the helper can't simply join the hotspot as a test
client: its address belongs to the same PC, and Linux drops its own address arriving from
`cereb0`. Move it into a network namespace first: `ip netns add`, then
`iw phy <phy> set netns name <ns>`; `iw dev ... connect` and a DHCP client inside it.
An RT5370 adapter tested this way was unreliable against the C5 even as a plain client; a phone
is the better test client.
