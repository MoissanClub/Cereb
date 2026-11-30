#!/usr/bin/env bash
# Attach a Cereb in wired CAN mode as a SocketCAN interface (Linux, needs root):
#   sudo tools/slcan_up.sh /dev/serial/by-id/usb-Espressif_..._if00 can_left [bitrate]
# Stop it with `sudo pkill -x slcand` (all) or by the slcand PID.
#
# slcand runs without -o/-c/-s: if the board was just reset (flashed, settings saved), those
# commands would arrive while it boots and be lost. Instead the bit rate and open go through
# `ip link`, and kernel slcan (Linux 6.0+) sends them once the board is up.
set -euo pipefail
PORT=${1:?usage: slcan_up.sh PORT NAME [bitrate]}
NAME=${2:?usage: slcan_up.sh PORT NAME [bitrate]}
BITRATE=${3:-1000000}
TTY=$(readlink -f "$PORT")
modprobe slcan
slcand "$TTY" "$NAME"
sleep 2
ip link set "$NAME" type can bitrate "$BITRATE"
ip link set "$NAME" txqueuelen 1000
ip link set "$NAME" up
ip -details link show "$NAME" | head -4
