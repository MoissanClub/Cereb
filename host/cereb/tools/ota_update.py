#!/usr/bin/env python3
"""Update a Cereb board's firmware over WiFi (docs/architecture.md §6.6).

Put the board in Configuration AP Mode (hold BOOT 3s), join its "Cereb-XXXX" SoftAP, then:

    cereb-ota firmware/.pio/build/cereb-carrier-v2-c3/firmware.bin
    cereb-ota firmware.bin --ssid Cereb-47B0 --wifi-iface wlan1

With --ssid the script joins the SoftAP itself through NetworkManager (nmcli) on --wifi-iface
(a spare USB WiFi adapter keeps the PC's normal WiFi up), and forgets it again afterwards.

Before uploading, it reads the image's CEREB-IMAGE marker (firmware/include/build_info.h) and
the board's /api/info, and stops if the image is for another board or hardware version. The
board then reboots into the new firmware on trial and keeps it once it has run for 15s.
"""
import argparse
import fcntl
import http.client
import json
import re
import socket
import struct
import subprocess
import sys
import time
import uuid

MARKER = re.compile(rb"CEREB-IMAGE;board=([\w.-]+);hw=([\w.-]+);fw=([\w.+-]+);proto=(\d+);")


def image_info(data):
    m = MARKER.search(data)
    if not m:
        sys.exit("not a Cereb firmware image (no CEREB-IMAGE marker); build it from firmware/")
    board, hw, fw, proto = (g.decode() for g in m.groups())
    return {"board": board, "hw": hw, "fw": fw, "proto": int(proto)}


def iface_ip(iface):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    req = struct.pack("256s", iface[:15].encode())
    return socket.inet_ntoa(fcntl.ioctl(s.fileno(), 0x8915, req)[20:24])  # SIOCGIFADDR


def join_ap(ssid, iface):
    for _ in range(3):
        subprocess.run(["nmcli", "dev", "wifi", "rescan", "ifname", iface], capture_output=True)
        time.sleep(3)
        if subprocess.run(["nmcli", "dev", "wifi", "connect", ssid, "ifname", iface],
                          capture_output=True).returncode == 0:
            return
    sys.exit(f"could not join {ssid} on {iface} -- is the board in Configuration AP Mode?")


def connect(host, source_ip, timeout):
    return http.client.HTTPConnection(host, 80, timeout=timeout,
                                      source_address=(source_ip, 0) if source_ip else None)


def get_info(host, source_ip):
    # Right after joining the SoftAP the link can take a few seconds to carry traffic.
    for attempt in range(5):
        try:
            c = connect(host, source_ip, 10)
            c.request("GET", "/api/info")
            return json.loads(c.getresponse().read())
        except (OSError, http.client.HTTPException, ValueError) as e:
            err = e
            time.sleep(2)
    sys.exit(f"could not read {host}/api/info ({err}) -- is this a Cereb board in Configuration "
             "AP Mode, and is the PC joined to its SoftAP?")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("image", help="firmware.bin from firmware/.pio/build/<env>/")
    p.add_argument("--host", default="192.168.4.1")
    p.add_argument("--ssid", help="join this Cereb-XXXX SoftAP first (needs --wifi-iface)")
    p.add_argument("--wifi-iface", help="WiFi interface to use for the board's SoftAP")
    p.add_argument("--yes", action="store_true", help="don't ask before uploading")
    a = p.parse_args()

    data = open(a.image, "rb").read()
    img = image_info(data)
    if a.ssid:
        if not a.wifi_iface:
            sys.exit("--ssid needs --wifi-iface")
        join_ap(a.ssid, a.wifi_iface)
    src = iface_ip(a.wifi_iface) if a.wifi_iface else None
    try:
        info = get_info(a.host, src)
        print(f"board  {info['mac']}  {info['board_name']}, hardware {info['hardware_version']}, "
              f"firmware {info['firmware_version']} (protocol {info['protocol_version']}, "
              f"built {info['build_date']}), slot {info['running_slot']}")
        print(f"image  {a.image}: board {img['board']}, hardware {img['hw']}, firmware {img['fw']} "
              f"(protocol {img['proto']}), {len(data)} bytes")
        # board_id_old: the same board under its previous name (cereb-carrier-v2 -> -c3).
        boards = {info["board_id"], info.get("board_id_old")}
        if img["board"] not in boards or img["hw"] != info["hardware_version"]:
            sys.exit(f"refusing: this board is {info['board_id']} hardware {info['hardware_version']}")
        if img["proto"] != info["protocol_version"]:
            print("note: the radio protocol changes -- update every other Cereb board as well")
        if not a.yes and input("upload? [y/N] ").strip().lower() != "y":
            sys.exit("cancelled")

        boundary = uuid.uuid4().hex
        body = (f"--{boundary}\r\nContent-Disposition: form-data; name=\"firmware\"; "
                f"filename=\"firmware.bin\"\r\nContent-Type: application/octet-stream\r\n\r\n"
                ).encode() + data + f"\r\n--{boundary}--\r\n".encode()
        t0 = time.monotonic()
        c = connect(a.host, src, 60)
        try:
            c.request("POST", f"/api/ota?board={img['board']}&hw={img['hw']}", body,
                      {"Content-Type": f"multipart/form-data; boundary={boundary}"})
        except (OSError, http.client.HTTPException) as e:
            sys.exit(f"upload failed after {time.monotonic() - t0:.1f}s ({e}); the board keeps "
                     "its current firmware -- try again closer to the board, or flash over USB")
        try:
            r = c.getresponse()
            text = r.read().decode(errors="replace")
        except (TimeoutError, ConnectionError, http.client.HTTPException) as e:
            sys.exit(f"board  no reply after the upload ({e}, {time.monotonic() - t0:.1f}s) -- it may still have updated; check "
                     "its USB serial or /api/info")
        print(f"board  {r.status}: {text}  ({time.monotonic() - t0:.1f}s)")
        if r.status != 200:
            sys.exit(1)
        print("The board is rebooting into the new firmware; it confirms it after 15s of running "
              "(USB serial shows '[ota] new image confirmed').")
    finally:
        if a.ssid:
            subprocess.run(["nmcli", "con", "delete", a.ssid], capture_output=True)


if __name__ == "__main__":
    main()
