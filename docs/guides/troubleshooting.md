# Troubleshooting and known limitations

> **Just need a report for a bug?** The [diagnostics quickstart](../quickstart/diagnostics.md)
> has the steps; this page is the reference.

## Diagnostics report

When something goes wrong, the board keeps what's needed to look into it later, without the
hardware (firmware after 0.7.0; [diagnostics.h](../../firmware/src/system/diagnostics.h)):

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
- **USB serial commands** (`report`, `coredump`, `diagclear`) work only in Configuration Mode;
  `cereb-report fetch` switches the board into it itself.

**Reading a report: `cereb-report`** ([report.py](../../host/cereb/tools/report.py); needs the
host tools: [Install the host tools](getting-started.md#install-the-host-tools)):

```bash
cereb-report fetch /dev/cu.usbmodem1101    # over USB: the report (.json) and the crash dump (.core)
cereb-report show cereb-diagnostics-*.json # readable summary, crash decoded to source lines
```

- `show` needs the `firmware.elf` of the exact build that crashed (matched by the SHA-256 the
  report carries). It looks in `firmware/.pio/build/` and `firmware/.pio/release/`; pass
  `--elf` otherwise. Releases attach each board's `.elf` next to its `.bin`.
- With the `.elf`, the PC, the panic site, the caller and the stack addresses get function and
  source line (`addr2line`). With the `.core` next to the report too, `esp-coredump` (in the
  PlatformIO install that `tools/pio.sh` sets up) gives the crashed task's exact backtrace;
  `--full` prints every task.
- Tested 2026-11-20 on a v2 C3 with the `CEREB_DIAG_CRASH_TEST` build's `crash` command: the
  backtrace ends in `checkConfigSerial()` ← `loop()` (`src/main.cpp`).

Stored on the LittleFS partition under `/diag`, not in NVS (shared with the WiFi driver).
Reading a report: `events` shows what happened across boots; `last_unexpected_reset_log` ends
with the last lines printed before a crash; `log` is the current boot. A reset reason of
`BROWNOUT` points at the supply (servos stalling on a weak supply), not the firmware.

## Known limitations

As of firmware 0.8.1 (protocol 4); measured on the dates given:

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
- **No PC↔node clock sync:** only node↔node and node↔Hub/PC↔Hub
  ([architecture.md §4.2](../architecture.md#42-time-sync),
  [measurements.md §4.2.3](../history/measurements.md#423-hub-era-synchronization-and-latency-bench-validated-with-one-open-issue)).
- **Bimanual (two pairs) is untested on hardware**; groups ([configuring.md](configuring.md))
  are the way to run several pairs side by side.
- **Opening a XIAO C3 or C5 board's USB serial port resets it** (native USB). A board in
  Configuration Mode then returns to Run Mode.
- **Paired-mode feedback stopped once (2026-10-16): explained.** A follower whose arm had no
  servo power when the board booted paired but never streamed. Since then an arm that isn't
  answering is retried every 2 s; the leader's status line says "(no feedback for Ns --
  follower arm not ready?)".

## Full chip erase vs. plain reflash

- **Symptom:** after a plain reflash (app partition only), or even a plain reset, nodes pair
  unreliably or sit "unpaired, beaconing"; a full `esptool erase-flash` plus reflash fixes it.
- **Likely cause (not proven):** the WiFi stack reuses RF/PHY calibration and WiFi state cached
  in NVS, and only recalibrates fully when NVS is erased
  ([Espressif: RF calibration](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-guides/RF_calibration.html)).
- **Fix:** erase the chip before flashing during bring-up
  ([getting-started.md](getting-started.md#building-and-flashing-from-source)). The investigation:
  [bring-up-notes.md](../history/bring-up-notes.md#full-chip-erase-vs-plain-reflash-moved-from-troubleshootingmd-2026-12-01).

---

## Is the Hub in bridge or monitor mode?

Every Hub tool prints the Hub it found, e.g. `Hub: /dev/ttyACM2 (47B0, bridge mode, group 0,
firmware 0.5.0, protocol 4)`, and stops with directions if the Hub is in the wrong mode for it.
"no answer from the Hub ... to the Hub info query" means it is still booting, runs firmware from
before this query (0.5.0 or older), or isn't a Cereb Hub. `cereb-list-nodes` is the quickest way
to ask.

## "relay error (no such node)" from the bridge

The Hub answered that it has no node at that index (RELAY_ERR_UNREACHABLE, firmware 0.8.0 and
later): the node went quiet and the Hub forgot it, or the Hub rebooted. The bridge re-reads the
node list at once. Check the node's power and range; if it comes back under a new index,
restart the bridge ([wireless-lerobot.md](wireless-lerobot.md)).
