# Troubleshooting and known limitations

## Diagnostics report

When something goes wrong, the board keeps what's needed to look into it later, without the
hardware (firmware after 0.7.0; `firmware/src/system/diagnostics.h`):

- **Reset reason, boot counter, unexpected resets:** why the board last started (`POWERON`,
  `SOFTWARE`, `PANIC`, `TASK_WATCHDOG`, `BROWNOUT`...), how many boots so far, and how many
  ended in a crash, a hang (task or interrupt watchdog) or a brown-out. `RTC_WATCHDOG` is not
  counted: esptool resets a C5 that way after every USB flash. On the dashboard's Device tab ("Last reset") and in
  `GET /api/info`.
- **The log before a crash:** the last 4 KB of the serial log are kept in memory that survives a
  crash or watchdog reset (not a power cut). After an unexpected reset, the next boot saves
  them to flash.
- **Event log:** a few important events per boot, kept through power cuts: the boot and its
  reset reason, settings saved, OTA uploads and rollbacks, paired / unpaired, an arm not ready
  or no longer answering, CAN bus-off. At most 24 per boot, each line once per boot; about the
  last 6 KB are kept. No clock: each line has the boot number and seconds since that boot.
- **Crash dump:** on a crash or watchdog, ESP-IDF writes a core dump to the `coredump` partition
  (64 KB, already in both partition tables; the next crash overwrites it). The report carries
  its summary: the task, the PC, the panic reason, and the caller (`ra`) and code addresses
  found on the stack (C3/C5), or the backtrace (the HAT's ESP32). The raw dump (about 9 KB) is
  `GET /api/coredump`, the Device tab's **Crash dump**, or `coredump` on USB serial (base64).
- **The report:** in Configuration Mode, the Device tab's **Download diagnostics** saves one
  JSON file: versions, settings (never passwords), the counters, the events, the saved crash
  log, the crash dump summary and this boot's log. Also `GET /api/diagnostics`, or `report` +
  Enter on USB serial (`diagclear` empties everything, crash dump included; the dashboard's
  **Clear** too).

**Reading a report: `cereb-report`** (`pip install -e host`):

```bash
cereb-report fetch /dev/cu.usbmodem1101    # over USB: the report (.json) and the crash dump (.core)
cereb-report show cereb-diagnostics-*.json # readable summary, crash decoded to source lines
```

- `show` needs the `firmware.elf` of the exact build that crashed (matched by the SHA-256 the
  report carries). It looks in `firmware/.pio/build/` and `firmware/.pio/release/`; pass
  `--elf` otherwise. Releases attach each board's `.elf` next to its `.bin` (from the next release).
- With the `.elf`, the PC, the panic site, the caller and the stack addresses get function and
  source line (`addr2line`). With the `.core` next to the report too, `esp-coredump` (in the
  PlatformIO install that `tools/pio.sh` sets up) gives the crashed task's exact backtrace;
  `--full` prints every task.
- Tested 2026-11-20 on a v2 C3 with the `CEREB_DIAG_CRASH_TEST` build's `crash` command: the
  backtrace ends `checkConfigSerial() at src/main.cpp:461` ← `loop() at src/main.cpp:552`.

Stored on the LittleFS partition under `/diag`, not in NVS (shared with the WiFi driver).
Reading a report: `events` shows what happened across boots; `last_unexpected_reset_log` ends
with the last lines printed before a crash; `log` is the current boot. A reset reason of
`BROWNOUT` points at the supply (servos stalling on a weak supply), not the firmware.

## Known limitations

As of firmware 0.5.0 (protocol 4):

- **Wireless frames are occasionally lost or late.** Paired mode: about 0.003-0.005% of poses and
  feedback over a 6-hour run, never more than 2 in a second. Wireless mode: about 0.3% of
  sync_reads need a retry ([history/measurements.md](../history/measurements.md)).
- **Paired mode is SO-101 only.** A LEAP Hand works in wired and wireless modes, but
  there is no LEAP Hand leader/follower yet.
- **Re-pairing after a reboot takes about 6 seconds** (the peer liveness timeout plus
  discovery).
- **EEPROM writes over wireless have about 2.5 ms of margin** before lerobot's timeout, so
  calibration over wireless can occasionally need a retry.
- **OTA images are not signed**, and Configuration Mode's SoftAP is open: anyone in range
  while a board is in Configuration Mode could upload firmware. Boards go back to Run Mode on
  their next reset.
- **No fleet OTA over ESP-NOW yet:** each board is updated through its own SoftAP (or USB).
- **The OTA upload reply is occasionally lost** even though the update succeeded;
  `cereb-ota` says so, and the board's serial log or `/api/info` confirms the new version.
- **No PC↔node clock sync:** only node↔node and node↔Hub/PC↔Hub (§4.2, §4.2.3).
- **Bimanual (two pairs) is untested on hardware**; groups ([configuring.md](configuring.md))
  are the way to run several pairs side by side.
- **Opening a C3 board's USB serial port resets it** (its USB reset line). A board in
  Configuration Mode then returns to Run Mode.
- **Paired-mode feedback stopped once (2026-10-16): explained.** A follower whose arm had no
  servo power when the board booted paired but never streamed. Since then an arm that isn't
  answering is retried every 2 s; the leader's status line says "(no feedback for Ns --
  follower arm not ready?)".

## Full chip erase vs. plain reflash

*(Moved from the spec, §7.)*

Observed repeatedly throughout this phase's bench testing: a plain `pio run -t upload`
(overwrites only the app partition) reliably correlated with unreliable node-to-node pairing
on the *next* boot; a full `esptool.py erase_flash` followed by reflashing reliably produced
clean, stable pairing every single time it was tried. Dug into why, since "just always erase"
is a workable rule of thumb but an unsatisfying one without a mechanism.

**Ruled out:** NVS partition exhaustion from accumulated entries across many reflash cycles —
this was the first hypothesis, tested directly by adding an `nvs_get_stats()` diagnostic to
`main.cpp`'s boot log. Five consecutive plain-reflash cycles on the same board showed the
*exact same* entry count each time (`used=94 free=536 total=630`) — flat, not growing. NVS
updates its small, fixed set of keys (our own `settings_store.h` namespace, plus whatever the
WiFi driver itself persists) in place rather than accumulating unbounded cruft, so this isn't
the mechanism.

**Best-supported explanation found:** RF/PHY calibration data. Per
[Espressif's own RF Calibration guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-guides/RF_calibration.html),
the WiFi stack defaults to **partial calibration** — reusing calibration data cached in NVS
from a previous boot — unless one of a few specific conditions forces a **full** recalibration:
the NVS partition doesn't exist, was erased, the MAC address changed, the PHY library version
changed, or the stored calibration data is corrupt. `firmware/platformio.ini`'s partition tables
(`min_spiffs.csv` on 4 MB boards, `default_8MB.csv` on the C5; `default.csv` before the move to
Arduino 3.3) have no separate dedicated `phy_init` partition, so this calibration
data lives inside the same 20KB `nvs` partition as everything else. A plain app-only reflash
satisfies *none* of the full-recalibration trigger conditions, so the chip keeps reusing
whatever calibration data happened to get cached — potentially from an earlier firmware
iteration, a different test setup, or just an imperfect partial calibration pass, with no way
for the application to know. A full chip erase wipes that cached data unconditionally, forcing
a fresh full calibration on the next boot. Espressif's documentation doesn't quantify exactly
how much worse a stale partial calibration performs versus a fresh full one, so this is the
best-supported mechanism found, not a proven, measured one — but it directly explains the
observed pattern, it's consistent with the NVS-entry-count experiment above not showing growth
(calibration data is also just overwritten in place, not accumulated), and a secondary
contributor compounds it: nothing in this firmware ever calls `WiFi.persistent(false)`, so
Arduino-ESP32's default `WIFI_STORAGE_FLASH` mode also writes WiFi driver state to this same
NVS partition on every single boot (confirmed by grepping the firmware source), another path by
which stale/accumulated state could persist across plain reflashes but not a full erase.

**Practical upshot (also in README.md):** always `erase_flash` before reflashing during bring-up
and bench testing. This hasn't been tested as a targeted fix (e.g., calling
`esp_phy_erase_cal_data_in_nvs()` explicitly, or `WiFi.persistent(false)`) since a full erase is
cheap and already reliable — worth revisiting if a non-destructive fix becomes worth the effort.

**Confirmed the trigger is "any boot without a prior full erase," not specifically reflashing.**
While bench-testing the BOOT-button Configuration Mode re-entry (§3.4.1), a plain software reset
(triggering the chip's RTS/DTR reset line, no reflash at all) on one already-running, previously
paired node left both it and its peer stuck "unpaired, beaconing" for 30+ seconds with no
pairing handshake completing — the same symptom a plain reflash produces, from an action that
never touches flash contents at all, only the running calibration state. A full `erase_flash` +
reflash of both boards immediately produced clean, sub-2-second pairing again. Consistent with
the RF/PHY calibration explanation above (a software reset doesn't erase NVS either, so it also
only qualifies for partial, not full, recalibration) and further evidence against the
NVS-entry-exhaustion hypothesis (a reset obviously can't grow NVS usage at all).

---

## Is the Hub in bridge or monitor mode?

Every Hub tool prints the Hub it found, e.g. `Hub: /dev/ttyACM2 (47B0, bridge mode, group 0,
firmware 0.5.0, protocol 4)`, and stops with directions if the Hub is in the wrong mode for it.
"no answer from the Hub ... to the Hub info query" means it is still booting, runs firmware from
before this query (0.5.0 or older), or isn't a Cereb Hub. `cereb-list-nodes` is the quickest way
to ask.
