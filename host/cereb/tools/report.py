#!/usr/bin/env python3
"""Fetches and reads a Cereb board's diagnostics report (docs/guides/troubleshooting.md,
"Diagnostics report").

fetch: over USB serial, puts the board in Configuration Mode for this boot, saves the report
(JSON) and, if the board saved one, its crash dump (.core). The board goes back to Run Mode at
its next reset. The dashboard's Device tab (Download diagnostics) saves the same JSON over WiFi;
/api/coredump gives the crash dump there.

show: prints a report as a readable summary: the board, resets and counters, the event log,
the crash dump, and the logs. With the matching firmware.elf (found automatically in
firmware/.pio/build/ or firmware/.pio/release/ when the SHA-256 matches, or given with --elf),
crash addresses become function and source line, and a .core next to the report is decoded
with esp-coredump (full backtrace of every task) when it's installed.

Usage:
    cereb-report fetch PORT [-o DIR] [--baud 921600]
    cereb-report show REPORT.json [--elf firmware.elf] [--core REPORT.core]

Examples:
    cereb-report fetch /dev/cu.usbmodem1101
    cereb-report show cereb-diagnostics-cereb-carrier-v2-EEBC-20261120-1530.json
"""
import argparse
import base64
import glob
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

import serial

from cereb.ports import HUB_PORT_HELP, resolve_hub_port

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
PIO_HOME = os.environ.get("CEREB_PIO_HOME", os.path.expanduser("~/.platformio-pioarduino"))


# ---------------------------------------------------------------------------------------------
# fetch


def _reset(port):
    """Pulses the board's reset (RTS), as the other host tools do; the C3/C5 also reset on open."""
    port.dtr = False
    port.rts = True
    time.sleep(0.1)
    port.rts = False


def _read_until(port, marker, timeout):
    """Reads until marker (bytes; a line ending "\n" also matches the board's "\r\n")."""
    markers = (marker, marker.replace(b"\n", b"\r\n")) if marker.endswith(b"\n") else (marker,)
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        buf += port.read(4096)
        if any(m in buf for m in markers):
            return buf
    raise TimeoutError(f"no '{marker.decode()}' from the board within {timeout:.0f} s")


def _enter_config(port):
    _reset(port)
    _read_until(port, b"within 2s", 15)
    port.write(b"config\n")
    _read_until(port, b"Configuration AP Mode", 10)
    time.sleep(1.0)
    port.reset_input_buffer()


def _command(port, cmd, end_marker, timeout):
    port.write(cmd.encode() + b"\n")
    return _read_until(port, end_marker, timeout).decode(errors="replace")


def fetch(args):
    path = resolve_hub_port(args.port)
    port = serial.Serial(path, args.baud, timeout=0.05)
    print(f"{path}: entering Configuration Mode for this boot...")
    _enter_config(port)
    text = _command(port, "report", b"}}\n", 20)
    line = next((l for l in text.splitlines() if l.startswith('{"report"')), None)
    if not line:
        sys.exit("error: no report in the board's reply (firmware before the diagnostics report?)")
    report = json.loads(line)
    info = report.get("info", {})
    mac4 = info.get("mac", "").replace(":", "")[-4:]
    stem = f"cereb-diagnostics-{info.get('board_id', 'board')}-{mac4}-{time.strftime('%Y%m%d-%H%M%S')}"
    os.makedirs(args.output, exist_ok=True)
    json_path = os.path.join(args.output, stem + ".json")
    with open(json_path, "w") as f:
        json.dump(report, f, indent=1)
    print(f"report: {json_path}")

    if report.get("diagnostics", {}).get("crash_dump"):
        text = _command(port, "coredump", b"[main] coredump end", 60)
        lines = text.splitlines()
        start = next(i for i, l in enumerate(lines) if l.startswith("[main] coredump begin"))
        size = int(lines[start].split()[-1])
        data = base64.b64decode("".join(l.strip() for l in lines[start + 1:]
                                        if l.strip() and not l.startswith("[main]")))
        if len(data) != size:
            print(f"warning: crash dump is {len(data)} bytes, the board said {size}")
        core_path = os.path.join(args.output, stem + ".core")
        with open(core_path, "wb") as f:
            f.write(data)
        print(f"crash dump: {core_path} ({len(data)} bytes)")
    _reset(port)  # back to Run Mode
    port.close()
    print(f"\nRead it with: cereb-report show {json_path}")


# ---------------------------------------------------------------------------------------------
# show


def _sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def find_elf(elf_sha):
    """A local firmware.elf whose SHA-256 matches the report's (build and release folders)."""
    if not elf_sha:
        return None
    candidates = glob.glob(os.path.join(REPO, "firmware", ".pio", "build", "*", "firmware.elf"))
    candidates += glob.glob(os.path.join(REPO, "firmware", ".pio", "release", "*", "*.elf"))
    for path in candidates:
        if _sha256(path).startswith(elf_sha[:16]):
            return path
    return None


def _tool(name):
    """A toolchain binary: PATH first, then the PlatformIO packages tools/pio.sh installs."""
    found = shutil.which(name)
    if found:
        return found
    hits = glob.glob(os.path.join(PIO_HOME, "packages", "*", "bin", name))
    hits += glob.glob(os.path.join(PIO_HOME, "penv", "bin", name))  # esp-coredump
    return hits[0] if hits else None


def _short_path(text):
    """Trims build-machine and PlatformIO prefixes off source paths."""
    text = text.replace(REPO + os.sep, "")
    text = re.sub(r"/\S*/esp-idf/", "esp-idf/", text)
    return text.replace(os.path.join(PIO_HOME, "packages") + os.sep, "")


def _arch(info):
    """The C3 and C5 are RISC-V; the HAT's original ESP32 is Xtensa."""
    return "riscv" if info.get("chip_model", "").upper().startswith("ESP32-C") else "xtensa"


def addr2line(elf, arch, addresses):
    """{address: "function at file:line"} for the addresses addr2line can place."""
    tool = _tool("xtensa-esp32-elf-addr2line" if arch == "xtensa" else "riscv32-esp-elf-addr2line")
    if not tool or not elf or not addresses:
        return {}
    out = subprocess.run([tool, "-pfiaC", "-e", elf] + list(addresses), capture_output=True, text=True).stdout
    result = {}
    for line in out.splitlines():
        if ": " not in line:
            continue
        addr, rest = line.split(": ", 1)
        if rest.startswith("??"):
            continue  # not in this firmware's code
        result[_key(addr)] = _short_path(rest)
    return result


def _key(addr):
    return addr.lower().replace("0x", "").rjust(8, "0")


def show(args):
    with open(args.report) as f:
        report = json.load(f)
    info, settings, d = report.get("info", {}), report.get("settings", {}), report.get("diagnostics", {})
    arch = _arch(info)

    print(f"Board     {info.get('board_name')} ({info.get('board_id')}), MAC {info.get('mac')}")
    print(f"Firmware  {info.get('firmware_version')} (protocol {info.get('protocol_version')}), "
          f"built {info.get('build_date')}, slot {info.get('running_slot')}")
    print(f"Settings  {settings.get('device_role')} {settings.get('node_mode') if settings.get('device_role') == 'NODE' else settings.get('hub_mode')}, "
          f"{settings.get('device_type')}, role {settings.get('role_pinned')}, bus {settings.get('motor_bus')} "
          f"@ {settings.get('baud_rate')}, group {settings.get('group')}, band {settings.get('wifi_band')}")
    print(f"Resets    this boot: {d.get('reset_reason')} (boot {d.get('boot_count')}); "
          f"unexpected resets so far: {d.get('unexpected_resets')}")
    print(f"Memory    free heap {d.get('free_heap')}, lowest {d.get('min_free_heap')}; "
          f"storage {'ok' if d.get('storage_ok') else 'NOT MOUNTED'}")

    print("\nEvents (oldest first)")
    for line in d.get("events", []) or ["(none)"]:
        print(f"  {line}")
    if d.get("events_not_saved_this_boot"):
        print(f"  ({d['events_not_saved_this_boot']} more this boot not saved: limit reached)")

    cd = d.get("crash_dump")
    elf = args.elf or find_elf((cd or {}).get("elf_sha256") or info.get("elf_sha256"))
    print("\nCrash dump")
    if not cd:
        print("  (none saved)")
    else:
        print(f"  task {cd.get('task')}, PC {cd.get('pc')}, {cd.get('size')} bytes")
        if cd.get("panic_reason"):
            print(f"  reason: {cd['panic_reason']}")
        if cd.get("elf_sha256") and info.get("elf_sha256") and not info["elf_sha256"].startswith(cd["elf_sha256"][:16]):
            print("  note: the crash was in a different firmware build than the one running now")
        m = re.search(r"at PC (0x[0-9a-fA-F]+)", cd.get("panic_reason", ""))
        site = m.group(1) if m else None
        addrs = [cd["pc"]] + ([site] if site else []) + ([cd["ra"]] if cd.get("ra") else []) \
            + cd.get("backtrace", []) + cd.get("stack_code_addresses", [])
        places = addr2line(elf, arch, addrs)
        if elf:
            print(f"  firmware.elf: {os.path.relpath(elf)}")
        else:
            print(f"  no matching firmware.elf found (ELF SHA-256 {cd.get('elf_sha256', '')[:16]}...): pass --elf, "
                  "from the release or the build of this exact version")

        def where(a):
            return f"  {places[_key(a)]}" if _key(a) in places else ""
        if site:
            print(f"  called at {site}{where(site)}   (from the reason above)")
        print(f"  PC {cd['pc']}{where(cd['pc'])}")
        if cd.get("ra"):
            print(f"  RA {cd['ra']}{where(cd['ra'])}   (the caller)")
        if cd.get("backtrace"):
            print("  backtrace" + (" (corrupted)" if cd.get("backtrace_corrupted") else "") + ":")
            for a in cd["backtrace"]:
                print(f"    {a}{where(a)}")
        if cd.get("stack_code_addresses"):
            print("  code addresses on the stack (likely callers, newest first; older frames may be stale):")
            for a in cd["stack_code_addresses"]:
                if where(a):
                    print(f"    {a}{where(a)}")
        core = args.core or os.path.splitext(args.report)[0] + ".core"
        coredump = _tool("esp-coredump")
        if os.path.exists(core) and elf and coredump:
            # The python-less gdb: the default wrapper picks a Python-linked build by the local
            # Python version and exits silently when none matches.
            prefix = "xtensa-esp32-elf-gdb" if arch == "xtensa" else "riscv32-esp-elf-gdb"
            gdb = _tool(prefix + "-no-python") or _tool(prefix)
            cmd = [coredump, "info_corefile", "--core", core, "--core-format", "raw"]
            if gdb:
                cmd += ["--gdb", gdb]
            run = subprocess.run(cmd + [elf], capture_output=True, text=True)
            out = "\n".join(_short_path(l) for l in (run.stdout + run.stderr).splitlines())
            if args.full:
                print(f"\nFull decode (esp-coredump, {os.path.basename(core)}):\n{out}")
            else:
                stack = out.split("CURRENT THREAD STACK", 1)
                if len(stack) == 2:
                    body = stack[1].split("\n", 1)[-1].split("\n\n")[0]  # after the header line
                    print("\n  backtrace of the crashed task (esp-coredump; --full for every task):")
                    for line in body.strip("\n").splitlines():
                        print(f"    {line}")
                else:
                    print(f"\n  esp-coredump failed:\n{out}")
        elif os.path.exists(core):
            print(f"\n  {os.path.basename(core)} is here; for the full backtrace of every task run:\n"
                  f"  esp-coredump info_corefile --core {core} --core-format raw firmware.elf")

    for title, key in (("Log before the last unexpected reset", "last_unexpected_reset_log"),
                       ("Log of the boot the report was taken in", "log")):
        lines = d.get(key) or []
        print(f"\n{title}" + (f" (last {args.lines} of {len(lines)} lines)" if len(lines) > args.lines else ""))
        for line in lines[-args.lines:] or ["(none)"]:
            print(f"  {line}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("fetch", help="save a board's report (and crash dump) over USB serial")
    f.add_argument("port", nargs="?", help=HUB_PORT_HELP.replace("Hub's", "board's").replace("the Hub", "the board"))
    f.add_argument("-o", "--output", default=".", help="folder for the files (default: here)")
    f.add_argument("--baud", type=int, default=921600,
                   help="USB serial speed: only matters on the Waveshare HAT (CH343), default 921600")
    s = sub.add_parser("show", help="print a report readably, decoding the crash with firmware.elf")
    s.add_argument("report", help="cereb-diagnostics-*.json (from fetch or the dashboard)")
    s.add_argument("--elf", help="the firmware.elf of the build that crashed (default: found by SHA-256)")
    s.add_argument("--core", help="the crash dump (default: the report's name with .core)")
    s.add_argument("--lines", type=int, default=40, help="log lines to print per log (default 40)")
    s.add_argument("--full", action="store_true", help="print esp-coredump's whole decode (every task)")
    a = p.parse_args()
    fetch(a) if a.cmd == "fetch" else show(a)


if __name__ == "__main__":
    main()
