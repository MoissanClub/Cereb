#!/usr/bin/env python3
"""The Cereb Hub as this PC's WiFi (docs/guides/usb-wifi.md), on Linux and macOS.

With the Hub in DONGLE or HOTSPOT mode, its USB serial port carries IPv4 packets
(firmware/src/net/usb_wifi.h). This turns them into a network interface: `cereb0` (tun) on
Linux, `utunN` on macOS, at 10.77.0.2 with the Hub at 10.77.0.1. Needs root.

    sudo cereb-usb-wifi [PORT] [--default-route] [--share-internet]

- DONGLE: the Hub joins a WiFi network; this routes that network's subnet through it.
  --default-route also sends all internet traffic through it (0/1 and 128/1, so the PC's own
  default route stays as it was).
- HOTSPOT: the Hub runs an access point, 192.168.77.0/24; this routes it, so the PC reaches its
  clients. --share-internet also gives the clients the PC's internet (IP forwarding and NAT on
  the PC: iptables or nft on Linux, pf on macOS), undone on exit.

PORT defaults to the only Espressif USB serial port. Ctrl-C (or SIGTERM) removes the routes
and NAT; the interface goes away with the process.
"""
import argparse
import fcntl
import glob
import ipaddress
import json
import os
import select
import signal
import socket
import struct
import subprocess
import sys
import time

import serial

from cereb.hub_serial import (FRAME_MSG_USB_WIFI_PACKET, FRAME_MSG_USB_WIFI_STATUS,
                              USB_WIFI_MAX_PACKET, FrameDecoder, encode_frame)

HUB_IP = "10.77.0.1"
PC_IP = "10.77.0.2"
MTU = 1400  # the Hub's end uses the same (usb_wifi.cpp)
HOTSPOT_NET = "192.168.77.0/24"
NODE_INDEX_NONE = 0xFF
IS_MAC = sys.platform == "darwin"


def run(cmd, check=True):
    """Runs a system command; returns (ok, output)."""
    r = subprocess.run(cmd, capture_output=True, text=True)
    out = (r.stdout + r.stderr).strip()
    if check and r.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)}: {out}")
    return r.returncode == 0, out


class Tun:
    """The PC's end of the link: a point-to-point IPv4 interface."""

    def __init__(self, name):
        if IS_MAC:
            # utun: a PF_SYSTEM control socket; each packet has a 4-byte address-family prefix.
            self.sock = socket.socket(socket.PF_SYSTEM, socket.SOCK_DGRAM, socket.SYSPROTO_CONTROL)
            self.sock.connect("com.apple.net.utun_control")
            self.name = self.sock.getsockopt(socket.SYSPROTO_CONTROL, 2, 16).rstrip(b"\0").decode()
            self.fd = self.sock.fileno()
            run(["ifconfig", self.name, PC_IP, HUB_IP, "mtu", str(MTU), "up"])
        else:
            tunsetiff, iff_tun, iff_no_pi = 0x400454CA, 0x0001, 0x1000
            self.fd = os.open("/dev/net/tun", os.O_RDWR)
            ifr = fcntl.ioctl(self.fd, tunsetiff, struct.pack("16sH", name.encode(), iff_tun | iff_no_pi))
            self.name = ifr[:16].rstrip(b"\0").decode()
            run(["ip", "addr", "add", PC_IP, "peer", HUB_IP, "dev", self.name])
            run(["ip", "link", "set", "dev", self.name, "mtu", str(MTU), "up"])

    def read(self):
        data = os.read(self.fd, 65536)
        return data[4:] if IS_MAC else data

    def write(self, packet):
        if IS_MAC:
            os.write(self.fd, struct.pack("!I", socket.AF_INET) + packet)
        else:
            os.write(self.fd, packet)


class Routes:
    """Routes and NAT this program added, removed again by undo()."""

    def __init__(self, tun):
        self.tun = tun
        self.undo_cmds = []

    def add_route(self, net, metric=None, scoped=False):
        """scoped (macOS): a route only for sockets bound to the tun (ping -b, curl --interface),
        which sits beside another interface's route to the same network instead of clashing."""
        if IS_MAC:
            scope = ["-ifscope", self.tun.name] if scoped else []
            cmd = ["route", "-q", "-n", "add"] + scope + ["-net", net, "-interface", self.tun.name]
            undo = ["route", "-q", "-n", "delete"] + scope + ["-net", net, "-interface", self.tun.name]
        else:
            cmd = ["ip", "route", "add", net, "via", HUB_IP, "dev", self.tun.name]
            if metric:
                cmd += ["metric", str(metric)]
            undo = ["ip", "route", "del", net, "dev", self.tun.name]
        ok, out = run(cmd, check=False)
        if ok:
            self.undo_cmds.append(undo)
        else:
            print(f"[usb_wifi] route {net}: {out}")
        return ok

    def del_route(self, net):
        for cmd in list(self.undo_cmds):
            if net in cmd:
                run(cmd, check=False)
                self.undo_cmds.remove(cmd)

    def share_internet(self):
        """Forwarding and NAT for the hotspot's clients, out of the PC's default interface."""
        if IS_MAC:
            _, out = run(["route", "-n", "get", "default"])
            uplink = next(l.split()[-1] for l in out.splitlines() if "interface:" in l)
            _, old = run(["sysctl", "-n", "net.inet.ip.forwarding"])
            run(["sysctl", "-w", "net.inet.ip.forwarding=1"])
            self.undo_cmds.append(["sysctl", "-w", f"net.inet.ip.forwarding={old.strip()}"])
            rule = f"nat on {uplink} from {HOTSPOT_NET} to any -> ({uplink})\n"
            subprocess.run(["pfctl", "-a", "com.apple/cereb-usb-wifi", "-f", "-"], input=rule,
                           capture_output=True, text=True, check=True)
            self.undo_cmds.append(["pfctl", "-a", "com.apple/cereb-usb-wifi", "-F", "all"])
            r = subprocess.run(["pfctl", "-E"], capture_output=True, text=True)
            token = next((l.split(":")[-1].strip() for l in r.stderr.splitlines() if "Token" in l), None)
            if token:
                self.undo_cmds.append(["pfctl", "-X", token])
        else:
            _, out = run(["ip", "-4", "route", "show", "default"])
            uplink = out.split(" dev ")[1].split()[0]
            _, old = run(["sysctl", "-n", "net.ipv4.ip_forward"])
            run(["sysctl", "-w", "net.ipv4.ip_forward=1"])
            self.undo_cmds.append(["sysctl", "-w", f"net.ipv4.ip_forward={old.strip()}"])
            if run(["which", "iptables"], check=False)[0]:
                # iptables, so the rules also apply where Docker or ufw set FORWARD to DROP.
                rules = [["FORWARD", "-i", self.tun.name, "-j", "ACCEPT"],
                         ["FORWARD", "-o", self.tun.name, "-m", "state", "--state",
                          "RELATED,ESTABLISHED", "-j", "ACCEPT"]]
                for r in rules:
                    run(["iptables", "-I"] + r)
                    self.undo_cmds.append(["iptables", "-D"] + r)
                nat = ["POSTROUTING", "-s", HOTSPOT_NET, "-o", uplink, "-j", "MASQUERADE"]
                run(["iptables", "-t", "nat", "-A"] + nat)
                self.undo_cmds.append(["iptables", "-t", "nat", "-D"] + nat)
            else:
                script = (f"table ip cereb_usb_wifi {{ chain post {{ type nat hook postrouting priority 100; "
                          f"ip saddr {HOTSPOT_NET} oifname \"{uplink}\" masquerade; }} }}")
                subprocess.run(["nft", "-f", "-"], input=script, text=True, check=True)
                self.undo_cmds.append(["nft", "delete", "table", "ip", "cereb_usb_wifi"])
        print(f"[usb_wifi] sharing this PC's internet ({uplink}) with the hotspot's clients")

    def undo(self):
        for cmd in reversed(self.undo_cmds):
            run(cmd, check=False)
        self.undo_cmds.clear()


def network_on_other_interface(net, tun_name):
    """Whether this PC already reaches `net` through another interface (e.g. it is on the same
    WiFi itself)."""
    if IS_MAC:
        # By the PC's own addresses: `route get` for a LAN address can name a gateway or the tun
        # itself, and missed it (2026-10-30), so the subnet route went to the tun.
        _, out = run(["ifconfig"], check=False)
        iface = None
        for line in out.splitlines():
            if line and not line[0].isspace():
                iface = line.split(":")[0]
            elif line.strip().startswith("inet ") and iface != tun_name:
                if ipaddress.ip_address(line.split()[1]) in net:
                    return True
        return False
    _, out = run(["ip", "-4", "route", "show", str(net)], check=False)
    return any(tun_name not in line for line in out.splitlines() if line.strip())


def find_port():
    ports = sorted(glob.glob("/dev/serial/by-id/*Espressif*")) if not IS_MAC else \
        sorted(glob.glob("/dev/cu.usbmodem*"))
    if len(ports) != 1:
        sys.exit(f"give the Hub's port: found {ports or 'none'}")
    return ports[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", nargs="?", help="the Hub's serial port (default: the only Espressif one)")
    ap.add_argument("--default-route", action="store_true",
                    help="dongle: send all internet traffic through the Hub")
    ap.add_argument("--share-internet", action="store_true",
                    help="hotspot: give the hotspot's clients this PC's internet (forwarding + NAT)")
    ap.add_argument("--name", default="cereb0", help="interface name on Linux (default cereb0)")
    args = ap.parse_args()
    if os.geteuid() != 0:
        sys.exit("needs root: sudo cereb-usb-wifi ...")

    port = args.port or find_port()
    # DTR/RTS left high: setting them low resets a C3/C5.
    ser = serial.Serial()
    ser.port, ser.baudrate, ser.timeout, ser.dtr, ser.rts = port, 921600, 0, True, True
    ser.open()
    tun = Tun(args.name)
    routes = Routes(tun)
    print(f"[usb_wifi] {tun.name}: {PC_IP} <-> Hub {HUB_IP} on {port}")

    stop = []
    signal.signal(signal.SIGTERM, lambda *_: stop.append(1))
    decoder = FrameDecoder(max_payload=USB_WIFI_MAX_PACKET)
    status, routed, shared, default_routed = None, None, False, False
    last_status = time.monotonic()
    warned_silent = False
    counts = {"to_hub": 0, "from_hub": 0}
    try:
        while not stop:
            r, _, _ = select.select([ser.fileno(), tun.fd], [], [], 0.5)
            if tun.fd in r:
                packet = tun.read()
                if packet and len(packet) <= USB_WIFI_MAX_PACKET and packet[0] >> 4 == 4:
                    ser.write(encode_frame(FRAME_MSG_USB_WIFI_PACKET, NODE_INDEX_NONE, packet))
                    counts["to_hub"] += 1
            if ser.fileno() in r:
                data = ser.read(ser.in_waiting or 1)
                for msg_type, _, payload in decoder.feed(data):
                    if msg_type == FRAME_MSG_USB_WIFI_PACKET:
                        tun.write(payload)
                        counts["from_hub"] += 1
                    elif msg_type == FRAME_MSG_USB_WIFI_STATUS:
                        last_status = time.monotonic()
                        new = json.loads(payload)
                        if status is None or (new["mode"], new["wifi"], new.get("ip")) != \
                                (status["mode"], status["wifi"], status.get("ip")):
                            print(f"[usb_wifi] Hub: {new['mode']} '{new['ssid']}' {new['wifi']}"
                                  + (f", {new['ip']}" if new.get("ip") else "")
                                  + (f", channel {new['channel']}" if new.get("channel") else ""))
                        status = new
                for line in decoder.pop_text_lines():
                    print(f"[hub] {line}")
            if status is None and time.monotonic() - last_status > 6 and not warned_silent:
                print("[usb_wifi] no status from the Hub: is it in DONGLE or HOTSPOT mode? "
                      "(the dashboard's Setup tab, or its boot log)")
                warned_silent = True
            if status is None:
                continue

            # Routes follow the Hub's state.
            if status["mode"] == "dongle":
                net = None
                if status["wifi"] == "connected" and status.get("ip"):
                    net = ipaddress.ip_network(f"{status['ip']}/{status['mask']}", strict=False)
                if net != routed:
                    if routed:
                        routes.del_route(str(routed))
                    if net:
                        other = network_on_other_interface(net, tun.name)
                        if other and IS_MAC:
                            # macOS binds a socket to an interface only along a route scoped
                            # to it: without these, ping -b / curl --interface get "No route
                            # to host" (2026-10-30).
                            routes.add_route(str(net), scoped=True)
                            routes.add_route("0.0.0.0/0", scoped=True)
                        else:
                            routes.add_route(str(net), metric=1000 if other else None)
                        if other:
                            how = (f"ping -b {tun.name}, curl --interface {tun.name}" if IS_MAC
                                   else f"ping -I {tun.name}, curl --interface {tun.name}")
                            print(f"[usb_wifi] {net} is also on another interface of this PC: "
                                  f"that one stays preferred; use {tun.name} explicitly ({how})")
                        else:
                            print(f"[usb_wifi] {net} routed through the Hub")
                        if args.default_route and not default_routed:
                            default_routed = True
                            routes.add_route("0.0.0.0/1")
                            routes.add_route("128.0.0.0/1")
                            print("[usb_wifi] all internet traffic through the Hub")
                    routed = net
            elif status["mode"] == "hotspot" and routed is None:
                routed = ipaddress.ip_network(HOTSPOT_NET)
                routes.add_route(HOTSPOT_NET)
                print(f"[usb_wifi] hotspot clients ({HOTSPOT_NET}) routed through the Hub")
                if args.share_internet and not shared:
                    routes.share_internet()
                    shared = True
    except KeyboardInterrupt:
        pass
    finally:
        routes.undo()
        print(f"[usb_wifi] stopped; packets to the Hub {counts['to_hub']}, from it {counts['from_hub']}")


if __name__ == "__main__":
    main()
