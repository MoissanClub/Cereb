"""A board in Configuration Mode over USB serial, for the hardware test scripts here
(test_can_phase0.py, test_rs485.py): resets it, waits for Configuration Mode and runs the
commands that print the dashboard's JSON ("cantest", "rs485test", ...; main.cpp's
checkConfigSerial()).
"""

import json
import threading
import time

import serial

from cereb.hub_serial import HOST_SERIAL_BAUD


class Board:
    def __init__(self, port):
        self.port = port
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = HOST_SERIAL_BAUD
        self.ser.timeout = 0.1
        self.ser.dtr = False  # opening with DTR/RTS low leaves the board running
        self.ser.rts = False
        self.ser.open()
        self.lock = threading.Lock()

    def reset(self):
        """Resets the board through its USB-serial RTS line (EN low for 0.1 s)."""
        self.ser.rts = True
        time.sleep(0.1)
        self.ser.rts = False

    def enter_config_mode(self, timeout_s=20):
        """Resets the board and waits for it to boot into Configuration Mode, typing "config" in
        its boot window if it is configured."""
        self.ser.reset_input_buffer()
        self.reset()
        deadline = time.time() + timeout_s
        buf = ""
        while time.time() < deadline:
            buf += self.ser.read(256).decode(errors="replace")
            if "re-enter Configuration AP Mode" in buf:
                self.ser.write(b"config\n")
                buf = buf.replace("re-enter Configuration AP Mode", "")
            if "[main] Configuration AP Mode" in buf:
                time.sleep(0.5)
                self.ser.reset_input_buffer()
                return
        raise RuntimeError(f"{self.port}: did not reach Configuration Mode (is it a v2 carrier on this firmware?)")

    def command(self, cmd, timeout_s=10):
        """Sends a Configuration Mode command and returns its JSON reply ("[main] <name>: {...}",
        <name> being the command's first word)."""
        prefix = f"[main] {cmd.split()[0]}: "
        with self.lock:
            self.ser.write(cmd.encode() + b"\n")
            deadline = time.time() + timeout_s
            buf = ""
            while time.time() < deadline:
                buf += self.ser.read(512).decode(errors="replace")
                for line in buf.split("\n")[:-1]:  # complete lines only: a long reply arrives in pieces
                    if line.startswith(prefix):
                        return json.loads(line[len(prefix):])
                if "Configuration Mode commands:" in buf:
                    raise RuntimeError(f"{self.port}: '{cmd}' not known -- older firmware, or a board without that bus")
        raise RuntimeError(f"{self.port}: no reply to '{cmd}'")
