"""Finding the Hub's USB serial port without opening anything.

Linux numbers /dev/ttyACM* in plug-in order, so a fixed default like /dev/ttyACM2 is wrong as
soon as boards are plugged in differently. Opening a port is no way to probe either: it resets
an ESP32-C3 board. Instead the board is picked from /dev/serial/by-id/, whose names carry each
board's MAC address.

resolve_hub_port(arg) picks, in order:
  1. arg (--hub-port): a device path, or a MAC / MAC suffix such as "47B0" or "80:F1:B2:60:47:B0";
  2. the CEREB_HUB_PORT environment variable, the same forms;
  3. the only Cereb board plugged in, when there is exactly one.
Otherwise it exits with a list of the boards it can see.
"""

import glob
import os
import re
import sys

BY_ID_DIR = "/dev/serial/by-id"
# ESP32-C3 native USB, and the WCH CH343 on the Waveshare HAT.
_BOARD_PATTERNS = ("*Espressif*", "*1a86*", "*CH343*", "*wch*")
_MAC_RE = re.compile(r"([0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5})")


def list_boards():
    """[(device path, MAC or "", by-id name)] for every plugged-in board."""
    seen = {}
    for pattern in _BOARD_PATTERNS:
        for link in glob.glob(os.path.join(BY_ID_DIR, pattern)):
            dev = os.path.realpath(link)
            name = os.path.basename(link)
            m = _MAC_RE.search(name)
            seen.setdefault(dev, (dev, m.group(1).upper() if m else "", name))
    return sorted(seen.values())


def _normalize_mac(text):
    return re.sub(r"[^0-9A-Fa-f]", "", text).upper()


def _lookup(spec):
    if spec.startswith("/") or os.path.exists(spec):
        return spec
    want = _normalize_mac(spec)
    if not want or len(want) != len(spec.replace(":", "")):
        return spec  # not a MAC: treat as a port name (e.g. COM5)
    matches = [dev for dev, mac, _ in list_boards() if mac and _normalize_mac(mac).endswith(want)]
    if len(matches) == 1:
        return matches[0]
    _fail(f"no single board matches '{spec}'" if not matches else f"'{spec}' matches several boards")


def _fail(msg):
    lines = [f"error: {msg}.", "Plugged-in boards:"]
    boards = list_boards()
    lines += [f"  {dev}  {mac or name}" for dev, mac, name in boards] or ["  (none found)"]
    lines.append("Pass --hub-port PORT (or the Hub's MAC suffix, e.g. --hub-port 47B0), "
                 "or set CEREB_HUB_PORT.")
    sys.exit("\n".join(lines))


def resolve_hub_port(arg=None):
    if arg:
        return _lookup(arg)
    env = os.environ.get("CEREB_HUB_PORT")
    if env:
        return _lookup(env)
    boards = list_boards()
    if len(boards) == 1:
        return boards[0][0]
    _fail("several boards are plugged in, so which one is the Hub is ambiguous"
          if boards else "no Cereb board found")


HUB_PORT_HELP = ("Hub's USB serial port: a path, or the Hub's MAC / MAC suffix (e.g. 47B0). "
                 "Default: $CEREB_HUB_PORT, else the only board plugged in")
