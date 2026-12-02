#!/usr/bin/env python3
"""Serve the Configuration Mode dashboard (firmware/src/system/dashboard_html.h) on this PC with
a fake JSON API, to work on the page without flashing a board.

    python3 tools/dashboard_preview.py [--port 8080] [--board c5|c3] [--role NODE|HUB] [--bus TTL|CAN|RS485]
                                       [--unconfigured] [--healthy]

Then open http://localhost:8080/. Saving prints the settings and keeps them; the tools answer
with canned results. The page is re-read on every load, so edit the header and reload.
"""
import argparse
import json
import math
import pathlib
import re
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HEADER = pathlib.Path(__file__).resolve().parent.parent / "firmware/src/system/dashboard_html.h"
START = time.monotonic()


def page():
    text = HEADER.read_text()
    return re.search(r'R"HTML\((.*)\)HTML"', text, re.S).group(1).encode()


def make_state(args):
    c5 = args.board == "c5"
    version = (HEADER.parents[3] / "firmware/VERSION").read_text().strip()
    reset = "POWERON" if args.healthy else "PANIC"
    info = {"firmware_version": version, "hardware_version": "v2", "protocol_version": 4,
            "board_id": "cereb-carrier-v2-c5" if c5 else "cereb-carrier-v2-c3",
            "board_name": "Cereb carrier v2 (XIAO ESP32-C5)" if c5 else "Cereb carrier v2 (XIAO ESP32-C3)",
            "has_led": True, "has_can": True, "has_rs485": True, "has_5g": c5,
            "build_date": "2026-10-30 12:00:00", "chip_model": "ESP32-C5" if c5 else "ESP32-C3",
            "chip_revision": 1, "flash_mb": 8 if c5 else 4, "running_slot": "app0", "trial": False,
            "mac": "10:BD:A3:C8:46:24", "reset_reason": reset, "boot_count": 42,
            "unexpected_resets": 0 if args.healthy else 1}
    settings = {"mac": info["mac"], "configured": not args.unconfigured, "device_role": args.role, "role_pinned": "AUTO",
                "device_type": "SO101_ARM", "baud_rate": 1000000, "motor_bus": args.bus,
                "can_bitrate": 1000000, "node_mode": "WIRELESS", "hub_mode": "BRIDGE",
                "group": 5, "channel": 0, "wifi_band": "2G",
                "dongle_ssid": "", "dongle_pass_set": False, "dongle_band": "AUTO",
                "hotspot_ssid": "", "hotspot_pass_set": False}
    return info, settings


CANNED = {
    "/api/scan_bus": {"ms": 3900, "found": [
        {"id": i, "protocol": "FEETECH", "baud_rate": 1000000, "model": 777, "model_name": "STS3215",
         "voltage": 12.1} for i in range(1, 7)],
        "suggested": {"device_type": "SO101_ARM", "baud_rate": 1000000}},
    "/api/can_selftest": {"ok": True, "sent": 8, "received": 8, "bitrate": 1000000,
                          "stats": {"bus_errors": 0, "tx_error_counter": 0}},
    "/api/can_listen": {"detected_bitrate": 1000000, "ms": 2430, "rates": [
        {"bitrate": 1000000, "frames": 1216, "bus_errors": 0,
         "ids": [{"id": 0x2A5, "extended": False, "count": 80}, {"id": 0x2A6, "extended": False, "count": 80}]},
        {"bitrate": 500000, "frames": 0, "bus_errors": 12, "ids": []}]},
    "/api/rs485_selftest": {"ok": True, "rates": [
        {"baud": b, "sent": 64, "received": 64} for b in (57600, 115200, 1000000, 4000000)]},
}


class FakeServo:
    """/api/servo: one servo that moves toward its goal at the speed limit; load follows the
    error, current the load."""

    def __init__(self):
        self.torque, self.goal, self.pos, self.speed, self.tl = False, 2048, 2048.0, 30, 30
        self.t = time.monotonic()
        self.last = time.monotonic()

    def handle(self, req):
        now = time.monotonic()
        if req.get("release"):
            self.torque = False
            return {"ok": True, "released": True}
        if self.torque and now - self.last > 1.5:
            self.goal = round(self.pos)
        held = self.torque and now - self.last > 1.5
        self.last = now
        self.speed = req.get("speed_dps", self.speed)
        self.tl = req.get("torque_limit", self.tl)
        if "torque" in req and req["torque"] != self.torque:
            self.torque = req["torque"]
            self.goal = round(self.pos)
        if self.torque and "goal" in req:
            self.goal = max(1000, min(3000, req["goal"]))
        dt, self.t = now - self.t, now
        step = (self.speed or 400) * 4096 / 360 * dt
        err = self.goal - self.pos if self.torque else 0
        self.pos += max(-step, min(step, err))
        if not self.torque:
            self.pos += 3 * math.sin(now)  # someone turning it by hand
        load = max(-self.tl, min(self.tl, err / 20)) + (4 * math.sin(now * 3) if self.torque else 0)
        return {"ok": True, "id": req.get("id"), "model": 777, "torque": self.torque, "goal": self.goal,
                "position": round(self.pos), "speed_dps": round(math.copysign(min(step / dt, abs(err) / dt) * 360 / 4096, err)) if err and dt else 0,
                "load_pct": round(load, 1), "current_ma": round(abs(load) * 20), "voltage": 12.1,
                "temp_c": 31, "moving": abs(err) > 2, "min": 1000, "max": 3000, "steps_per_rev": 4096,
                "speed_limit_dps": self.speed, "torque_limit": self.tl, "held": held}


class FakeAction:
    """/api/action: the LEAP Hand crawl on a clock (ramp 1 s, crawl 30 s, stand 1.5 s), stopping
    like the board when the page stops asking."""
    ACTIONS = [{"id": "LEAP_CRAWL", "arm": "LEAP_HAND", "robot": "LEAP Hand", "name": "Crawl, legs together"},
               {"id": "LEAP_CRAWL_WAVE", "arm": "LEAP_HAND", "robot": "LEAP Hand", "name": "Crawl, one leg at a time"},
               {"id": "SO101_TEACH", "arm": "SO101_ARM", "robot": "SO-101 arm", "name": "Teach and replay",
                "panel": "teach"}]

    def __init__(self):
        self.state, self.action, self.t0, self.last = "idle", None, 0.0, 0.0

    def tick(self, now):
        if self.state == "crawl" and now - self.last > 1.5:
            self.state, self.t0 = "stand", now
        for state, length, nxt in (("ramp", 1.0, "crawl"), ("crawl", 30.0, "stand"), ("stand", 1.5, "holding")):
            if self.state == state and now - self.t0 >= length:
                self.state, self.t0 = nxt, self.t0 + length

    def handle(self, req):
        now = time.monotonic()
        self.tick(now)
        self.last = now
        out = {"ok": True}
        if "start" in req and req.get("arm") not in (None, "LEAP_HAND"):
            out = {"ok": False, "error": "this action is for the LEAP Hand"}
        elif "start" in req:
            self.action, self.state, self.t0 = req["start"], "ramp", now
        elif req.get("stop") and self.state in ("ramp", "crawl"):
            self.state, self.t0 = "stand", now
        elif req.get("relax"):
            self.state = "idle"
        elif req.get("check"):
            out["motors"] = [{"id": i, "ok": True, "deg": [0, 12, 8, 20][i % 4] if i < 12 else -30,
                              "torque": self.state == "holding"} for i in range(16)]
        out["actions"] = self.ACTIONS
        out["state"] = self.state
        if self.action:
            out["action"] = self.action
        if self.state == "crawl":
            out["elapsed_s"], out["duration_s"] = int(now - self.t0), 30
        return out


class FakeTeach:
    """/api/teach: three slots in memory (slot 1 holds 12.4 s); recording and playing on a clock,
    stopping like the board when the page stops asking."""

    def __init__(self):
        self.slots = [12.4, None, None]
        self.state, self.slot, self.loop, self.t0, self.last = "idle", 1, False, 0.0, 0.0

    def tick(self, now):
        if self.state in ("recording", "to_start", "playing") and now - self.last > 1.5:
            self.stop(now)
        if self.state == "recording" and now - self.t0 >= 30:
            self.stop(now)
        if self.state == "to_start" and now - self.t0 >= 1.0:
            self.state, self.t0 = "playing", self.t0 + 1.0
        if self.state == "playing" and now - self.t0 >= self.slots[self.slot - 1]:
            self.state, self.t0 = ("to_start" if self.loop else "holding"), now

    def stop(self, now):
        if self.state == "recording":
            self.slots[self.slot - 1] = round(now - self.t0, 1) or None
            self.state = "idle"
        elif self.state in ("to_start", "playing"):
            self.state = "holding"

    def handle(self, req):
        now = time.monotonic()
        self.tick(now)
        self.last = now
        out = {"ok": True}
        slot = req.get("slot", 1)
        if req.get("record"):
            self.state, self.slot, self.t0 = "recording", slot, now
            self.slots[slot - 1] = None
        elif req.get("play"):
            if self.slots[slot - 1] is None:
                out = {"ok": False, "error": f"recording {slot} is empty"}
            else:
                self.state, self.slot, self.loop, self.t0 = "to_start", slot, bool(req.get("loop")), now
        elif req.get("stop"):
            self.stop(now)
        elif req.get("relax"):
            self.stop(now)
            self.state = "idle"
        elif req.get("delete"):
            self.slots[slot - 1] = None
        out.update(state=self.state, slot=self.slot, slots=list(self.slots))
        if self.state == "recording":
            out.update(elapsed_s=round(now - self.t0, 1), max_s=30)
        if self.state == "playing":
            out.update(elapsed_s=round(now - self.t0, 1), duration_s=self.slots[self.slot - 1], loop=self.loop)
        return out

    def csv(self, slot):
        if self.slots[slot - 1] is None:
            return f"# recording {slot} is empty\n"
        rows = ["# cereb teach and replay, SO-101 arm, 50 frames a second, lerobot-normalized",
                "t,shoulder_pan,shoulder_lift,elbow_flex,wrist_flex,wrist_roll,gripper"]
        for f in range(int(self.slots[slot - 1] * 50)):
            t = f / 50
            rows.append(f"{t:.2f}," + ",".join(f"{30 * math.sin(t + j):.2f}" for j in range(5)) + f",{50 + 40 * math.sin(t):.2f}")
        return "\n".join(rows) + "\n"


def fake_piper(req):
    """/api/piper: a resting PiPER, joint 1 swaying, joint 3 slightly past its limit."""
    if req.get("release"):
        return {"ok": True, "released": True}
    t = time.monotonic() - START
    joints = []
    for i in range(6):
        joints.append({"deg": round((20 * math.sin(t / 2) if i == 0 else [0, 1.5, -1.6, 0, 18, 0][i]), 3),
                       "angle_age_ms": 3, "speed_rad_s": 0.0, "current_a": [0.21, 0.83, 0.47, 0.05, 0.12, 0.02][i],
                       "fast_age_ms": 4, "volt": 24.6, "driver_c": 33 + i, "motor_c": 30 + i,
                       "flags": 0x40, "slow_age_ms": 12})
    return {"ok": True, "bitrate": req.get("can_bitrate", 1000000), "open_ms": int(t * 1000),
            "frames": int(t * 3056), "piper_frames": int(t * 3056), "fps": 3056, "last_frame_ms": 0,
            "bus_errors": 0, "rx_missed": 0,
            "status": {"age_ms": 2, "ctrl_mode": 1, "arm_status": 0, "mode_feed": 1, "teach": 0,
                       "motion": 0, "limit_bits": 0b000100, "comm_bits": 0},
            "joints": joints, "gripper": {"mm": 12.5, "nm": 0.31, "flags": 0x40, "age_ms": 3}}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--board", choices=["c5", "c3"], default="c5")
    ap.add_argument("--role", choices=["NODE", "HUB"], default="NODE")
    ap.add_argument("--bus", choices=["TTL", "CAN", "RS485"], default="TTL")
    ap.add_argument("--unconfigured", action="store_true", help="a board never saved")
    ap.add_argument("--healthy", action="store_true",
                    help="last reset POWERON, no crash (default: a PANIC, to show the warning)")
    args = ap.parse_args()
    info, settings = make_state(args)
    servo = FakeServo()
    action = FakeAction()
    teach = FakeTeach()

    class Handler(BaseHTTPRequestHandler):
        def reply(self, body, ctype="application/json", code=200):
            if not isinstance(body, bytes):
                body = json.dumps(body).encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            path = self.path.split("?")[0]
            if path == "/":
                self.reply(page(), "text/html")
            elif path == "/api/status":
                self.reply({"uptime_s": int(time.monotonic() - START), "mac": info["mac"],
                            "button_mode": "", "button_note": ""})
            elif path == "/api/settings":
                self.reply(settings)
            elif path == "/api/info":
                self.reply(info)
            elif path == "/api/coredump":
                self.reply({"error": "no crash dump saved"}, code=404)
            elif path == "/api/teach/csv":
                slot = int(self.path.split("slot=")[-1]) if "slot=" in self.path else 1
                self.reply(teach.csv(slot).encode(), "text/csv")
            elif path == "/api/diagnostics":
                self.reply({"report": "cereb-diagnostics", "report_version": 1, "info": info,
                            "settings": settings,
                            "diagnostics": {"boot_count": 42, "unexpected_resets": info["unexpected_resets"],
                                            "reset_reason": info["reset_reason"],
                                            "previous_run_unexpected": not args.healthy,
                                            "events": ["boot 41, 0.6 s: boot: reset reason POWERON",
                                                       "boot 42, 0.6 s: boot: reset reason " + info["reset_reason"]],
                                            "last_unexpected_reset_log": ["(fake) last lines"],
                                            "log": ["(fake) this run"]}})
            else:
                self.reply({"error": "not found"}, code=404)

        def do_POST(self):
            body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
            path = self.path.split("?")[0]
            if path == "/api/settings":
                new = json.loads(body)
                print("[preview] save:", new)
                settings.update(new, configured=True)
                self.reply({"saved": True, "rebooting": True})
            elif path == "/api/diagnostics/clear":
                print("[preview] diagnostics cleared")
                self.reply({"cleared": True})
            elif path == "/api/reboot":
                print("[preview] reboot")
                self.reply({"rebooting": True})
            elif path == "/api/servo":
                self.reply(servo.handle(json.loads(body)))
            elif path == "/api/teach":
                self.reply(teach.handle(json.loads(body)))
            elif path == "/api/teach/csv":
                slot = int(self.path.split("slot=")[-1]) if "slot=" in self.path else 1
                frames = sum(1 for line in body.decode(errors="replace").splitlines()
                             if line[:1].isdigit() or line[:1] == "-")
                teach.slots[slot - 1] = round(frames / 50, 1) if frames else None
                self.reply({"ok": True} if frames else {"ok": False, "error": "no frames in the file"})
            elif path == "/api/action":
                self.reply(action.handle(json.loads(body)))
            elif path == "/api/piper":
                self.reply(fake_piper(json.loads(body)))
            elif path in CANNED:
                time.sleep(1)
                self.reply(CANNED[path])
            elif path == "/api/led":
                print("[preview] led:", body.decode())
                self.reply({"ok": True})
            else:
                self.reply("not in the preview", "text/plain")

        def log_message(self, *a):
            pass

    print(f"[preview] http://localhost:{args.port}/  ({args.board}, {args.role}, {args.bus})")
    ThreadingHTTPServer(("127.0.0.1", args.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
