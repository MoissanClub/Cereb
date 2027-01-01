# Something went wrong: get a diagnostics report

A board keeps a record of what happened to it: why it last restarted, how often it crashed,
the log from just before a crash, and recent events (paired, arm lost, settings saved...). It
survives restarts and power cuts, so you can collect it afterwards and attach it to a bug
report.

## Steps

1. **Don't erase or reflash the board yet.** Erasing clears the record. (An update over WiFi or
   a `-full.bin` keeps it.)

2. **Put the board in setup mode:** hold its button for 3 seconds
   ([which button](../guides/configuring.md#back-into-configuration-mode)). Its LED goes on
   steady.

3. **Open its dashboard.** On your phone, join the WiFi network `Cereb-XXXX` (no password) and
   open http://192.168.4.1. Go to the **Device** tab.

   <img src="../images/dashboard-device.png" width="200" alt="Device tab: This board, Diagnostics, Firmware update">

4. **Look at "Last reset"** under This board:
   - **POWERON** or **SOFTWARE:** a normal start. **RTC_WATCHDOG** right after flashing over
     USB is normal too (on a C5).
   - **BROWNOUT:** the supply voltage dipped. Usually the power supply: servos stalling or
     starting together on a supply that's too weak.
   - **PANIC**, **TASK_WATCHDOG** or **INTERRUPT_WATCHDOG:** the firmware crashed or hung. That's a bug: please report it.
   - "**N unexpected**" counts the crashes, hangs and brown-outs so far.

5. **Tap Download diagnostics.** Your phone saves a file `cereb-diagnostics-<board>-XXXX.json`.
   If the board crashed, also tap **Crash dump**, which saves a `.core` file.

6. **Report it:** open a [bug report](https://github.com/MoissanClub/Cereb/issues/new/choose),
   describe what you were doing and what happened, and attach the file(s). If GitHub won't take
   a file, zip it first.

The report holds the board's settings, including WiFi network names, but never passwords.

## From a PC instead

With the board on USB and the [Cereb tools](../guides/getting-started.md#install-the-host-tools)
installed:

```bash
cereb-report fetch PORT                    # saves the report and the crash dump, if any
cereb-report show cereb-diagnostics-*.json # a readable summary
```

`fetch` switches the board into setup mode by itself.

## After reporting

**Clear** (Device tab, tap twice) empties the record, so the next problem starts fresh.
Optional.

More: what each part of the report means, and decoding a crash:
[troubleshooting](../guides/troubleshooting.md#diagnostics-report).
