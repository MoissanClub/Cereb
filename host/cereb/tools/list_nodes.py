#!/usr/bin/env python3
"""Lists every node currently registered with a Hub (docs/architecture.md §3.4) -- its
node_index, MAC, device_type, and joint_count. Works regardless of whether a node registered
before or after this script started, unlike watching the Hub's serial log for a live
"registered with Hub, assigned index N" line.

Usage:
    cereb-list-nodes [hub_port]

Example:
    cereb-list-nodes 47B0
"""
import argparse
import sys

import serial

from cereb.ports import HUB_PORT_HELP, resolve_hub_port

from cereb.hub_serial import (HOST_SERIAL_BAUD, FrameDecoder, check_hub_mode, describe_hub, describe_node,
                              query_hub_info, query_node_list)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("hub_port", nargs="?", help=HUB_PORT_HELP)
    p.add_argument("--baud", type=int, default=HOST_SERIAL_BAUD)
    a = p.parse_args()

    port = resolve_hub_port(a.hub_port)
    hub = serial.Serial(port, a.baud, timeout=0.2)
    decoder = FrameDecoder()
    info = query_hub_info(hub, decoder)
    if info:
        print(f"Hub: {port} ({describe_hub(info)})")
    try:
        check_hub_mode(info, port, "bridge", "cereb-list-nodes")
    except SystemExit:
        hub.close()
        raise

    try:
        nodes = query_node_list(hub, decoder)
    except TimeoutError as e:
        print(f"FAILED: {e}")
        sys.exit(1)
    finally:
        hub.close()

    if not nodes:
        print("No nodes currently registered.")
        return

    print(f"{len(nodes)} node(s) registered:\n")
    for n in nodes:
        print(f"  {describe_node(n)}")


if __name__ == "__main__":
    main()
