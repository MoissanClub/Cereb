# The Hub as the PC's WiFi (dongle and hotspot)

Two Hub modes turn a Cereb Hub into WiFi for the PC it's plugged into. IPv4 packets go over
the Hub's USB serial port; `cereb-usb-wifi` on the PC turns them into a network interface
(`cereb0` on Linux, `utunN` on macOS).

- **Dongle:** the Hub joins a WiFi network (2.4 or 5 GHz on a C5). The PC reaches that network
  through it; with `--default-route`, the internet too.
- **Hotspot:** the Hub runs its own WiFi network (2.4 or 5 GHz on a C5). Devices that join it
  reach the PC, and with `--share-internet` the PC's internet.

No ESP-NOW runs in these modes: the board is not a Cereb Hub for nodes at the same time.
Code: `firmware/src/net/usb_wifi.cpp`, `host/cereb/tools/usb_wifi.py`.

**Tested (2026-10-30), XIAO ESP32-C5 Hub (and a XIAO ESP32-C3 Hub, last rows), Ubuntu PC:**

| Test | Result |
|---|---|
| Dongle, 2.4 GHz (house WiFi, channel 10) | Router 3 ms, internet ping 12 ms |
| Dongle, 5 GHz (channel 44) | Router 3.5 ms, internet ping 12 ms, download 6.4 Mbit/s, upload 4.9 Mbit/s |
| Hotspot, 2.4 GHz, phone as client, PC sharing its internet | Phone: download 3.8 Mbit/s, upload 4.3 Mbit/s |
| Hotspot, 5 GHz (channel 36), phone, PC sharing its internet | Phone: download 4.5 Mbit/s, upload 5.4 Mbit/s; PC to phone ping 4-53 ms |
| USB link alone, 1,400-byte pings both ways | 4.2 Mbit/s each way at once, 0 lost; 0.8 ms round trip |
| **XIAO ESP32-C3 Hub:** USB link alone | 4.4 Mbit/s each way at once, 0 lost; 1.0 ms round trip |
| C3, hotspot (2.4 GHz, channel 6), phone, PC sharing its internet | Phone: download 4.3 Mbit/s, upload 4.3 Mbit/s |
| C3, dongle (house WiFi, channel 10) | Router 4.5 ms, internet ping 13.5 ms, download 6.9 Mbit/s, upload 5.5 Mbit/s |

**Tested (2026-10-30), the same Hub, MacBook Pro (macOS), online over its own WiFi:**

| Test | Result |
|---|---|
| Hotspot, 5 GHz (channel 36), phone, Mac sharing its internet | Phone: download 3.9 Mbit/s, upload 5.3 Mbit/s. `utun6` at 10.77.0.2; Mac to Hub ping 7 ms, to phone 8-15 ms (50 of 50 at 0.1 s, 23 ms average); 1,400-byte pings pass, 1,401 with DF refused |
| Hotspot cleanup on Ctrl-C | pf anchor empty, `net.inet.ip.forwarding` back to 0, route and `utun6` gone |
| Dongle, 5 GHz (channel 44), the Mac on the same house WiFi itself | Through `utun6` (`ping -b`, `curl --interface`): router 3.5-4.5 ms, 1.1.1.1 12.8 ms, download 6.7 Mbit/s, upload 5.3 Mbit/s |
| Dongle with `--default-route` | Internet through `utun6`, the LAN stays on `en0`: 1.1.1.1 12.6 ms, download 6.7 Mbit/s, upload 5.3 Mbit/s; the Mac's own internet traffic ran over it during the test |

- **On macOS, run the helper with your own Python:** `sudo` uses Apple's `/usr/bin/python3`,
  which has no pyserial. `sudo PYTHONPATH=host "$(which python3)" -m cereb.tools.usb_wifi ...`
- **`pfctl` prints "No ALTQ support in kernel":** normal on macOS, not an error.
- **Dongle when the Mac is already on that network:** the helper adds the subnet route and a
  default route *scoped* to `utunN` (`route -ifscope`): sockets bound to it (`ping -b utunN`,
  `curl --interface utunN`) go through the Hub, everything else as before. macOS binds a socket
  to an interface only along a route scoped to it.
  - Fixed 2026-10-30: the first version added a plain route there instead. `route delete`
    then took `en0`'s own LAN route with it. If a Mac is left like that (no `192.168.1 ...
    en0` line in `netstat -rn`), turning its Wi-Fi off and on restores it.

Not yet tested: the Waveshare HAT (its USB goes through a CH343 chip).

## Setting it up

1. **Hub settings** (dashboard, [configuring.md](configuring.md)): Role Hub, then Hub mode:
   - **Dongle:**
     - Network to join and its password;
     - Band (C5 only): Auto, 2.4 GHz or 5 GHz.
   - **Hotspot:**
     - Hotspot name (empty: `Cereb-net-XXXX`, the MAC's last four hex digits);
     - password (empty for an open network, otherwise 8-63 characters);
     - band and channel under Radio.

   The dongle's and the hotspot's names and passwords are kept apart, so switching modes loses
   neither. Passwords never leave the board: the dashboard shows only whether one is saved.
2. **On the PC** (Python 3 with `pyserial`, from the repo):
   ```
   sudo PYTHONPATH=host python3 -m cereb.tools.usb_wifi [PORT] [--default-route] [--share-internet]
   ```
   or `sudo cereb-usb-wifi ...` when the host package is installed.
   - **PORT:** the Hub's serial port. It defaults to the only Espressif port on Linux, or the
     only `/dev/cu.usbmodem*` on macOS; give it when there are several.
   - **Stopping it:** leave it running. Ctrl-C (or SIGTERM) removes its routes and NAT, and the
     interface goes away with it.

It prints the Hub's state and its once-a-second `[status]` line (packets each way, drops).

## Dongle mode

- **Default:** only the joined network's subnet is routed through the Hub.
- **If the PC is already on that network itself** (for example over its own WiFi): its own
  interface stays preferred, and the helper says so. Reach the network through the Hub
  explicitly: `ping -I cereb0 ...`, `curl --interface cereb0 ...`.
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
