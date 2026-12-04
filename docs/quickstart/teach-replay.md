# Teach an SO-101 a motion, then play it back

Move an [SO-101](https://github.com/TheRobotStudio/SO-ARM100) arm by hand while the board
records it, then tap Play and the arm repeats the motion by itself, once or in a loop. All from
your phone; no PC.

**Watch it** (43 s, one take in real time: the arm on the left, the phone page on the right):

[![Teach and replay on an SO-101: the arm and the phone page](https://img.youtube.com/vi/mshcZwIXSrA/hqdefault.jpg)](https://youtu.be/mshcZwIXSrA)

## What you need

- **One board** on the arm's servo bus ([which boards](../../README.md#hardware)).
- **An SO-101 arm calibrated with lerobot** (`lerobot-calibrate`), with its servo power supply.
  A follower arm plays back best; a leader arm works, but slowly and weakly.
- **A phone or laptop.**

## Steps

1. **Flash the board** with the latest release
   ([how](../guides/getting-started.md#flashing-a-release-image)). A freshly flashed board
   starts in setup mode, with its LED on steady: no settings to save. (A board you've used
   before: hold its button for 3 seconds to get back to setup mode;
   [which button](../guides/configuring.md#back-into-configuration-mode).)

2. **Connect the board to the arm's servo bus**, and turn on the arm's power.

3. **Open the board's page.** On your phone, join the WiFi network `Cereb-XXXX` (no password)
   and open http://192.168.4.1. On the **Setup** tab, set **Robot** to **SO-101 arm** (no need
   to save). Then go to the **Tools** tab: under **Actions**, pick **Teach and replay**.

4. **Record.** Pick a slot (**Recording 1**), tap **Record**, and move the arm by hand: its
   torque is off. Tap **Stop** when you're done (at most 30 seconds).

5. **Clear the space around the arm,** then tap **Play**. The arm moves slowly to where your
   motion started, then repeats it and holds the last pose. **Loop** repeats it until you tap
   **Stop**.

   <img src="../images/dashboard-tools-teach.png" width="240" alt="Tools tab: teach and replay, playing">

6. **When you're done, hold the arm and tap Relax** to turn its motors off.

## What you should see

- **While recording,** the page counts the seconds; the arm moves freely.
- **On Play,** the arm moves gently to the first pose, then replays your motion at the speed you
  moved it.
- **Recordings stay on the board** through power cuts: **Recording 1 · 12.4 s**.

## If it doesn't work

- **"The arm didn't answer, or a joint isn't calibrated":** check the arm's power and cable, and
  calibrate it with `lerobot-calibrate` (the board reads the calibration from the servos).
- **The arm stops by itself:** the page went away for 1.5 seconds (the phone locked, or WiFi
  dropped). That's on purpose: the arm holds where it is. Keep the page open while it plays.
- **Play is greyed out:** that slot is empty. Pick one with a time next to it.

**Move a recording to another arm:** **Download** saves it as a CSV file; on the other arm's
board, pick a slot and tap **Upload**. Each arm plays it with its own calibration.

More: [troubleshooting](../guides/troubleshooting.md) · [diagnostics report](diagnostics.md) ·
how it works, the file format and the API:
[teach and replay in configuring.md](../guides/configuring.md#teach-and-replay-so-101).
