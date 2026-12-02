# Make a LEAP Hand crawl from your phone

A [LEAP Hand](https://leaphand.com) turned palm down walks along the table on three fingertips,
the thumb as a kickstand. You start and stop it from the board's web page; no PC needed.

## What you need

- **One board** with a TTL servo port ([which boards](../../README.md#hardware)).
- **A LEAP Hand** with its own power supply.
- **A phone or laptop.**
- **A clear table** with some grip: the hand walks on its fingertips.

## Steps

1. **Flash the board** with the latest release
   ([how](../guides/getting-started.md#flashing-a-release-image)). A freshly flashed board
   starts in setup mode, with its LED on steady, which is all the crawl needs: no settings to
   save. (A board you've used before: hold its button for 3 seconds to get back to setup mode;
   [which button](../guides/configuring.md#back-into-configuration-mode).)

2. **Connect the board to the hand's servo bus** where its U2D2 adapter would go, and turn on
   the hand's power.

3. **Open the board's page.** On your phone, join the WiFi network `Cereb-XXXX` (no password)
   and open http://192.168.4.1. On the **Setup** tab, set **Arm type** to **LEAP Hand** (no need
   to save). Then go to the **Tools** tab.

4. **Check the hand:** under **Actions**, tap **Check**. It should say "All 16 motors
   answered". Nothing moves.

5. **Stand the hand palm down** on the table, on its Index, Middle and Ring fingertips and the
   thumb.

6. **Pick an action and tap Start:**
   - **Crawl, legs together:** the three fingers push at once.
   - **Crawl, one leg at a time:** a smoother wave gait.

   <img src="../images/dashboard-tools-action.png" width="240" alt="Tools tab: Actions, crawling">

7. **Watch it crawl.** After 30 seconds it stops in a standing pose and holds it. **Stop** ends
   it early; **Start** runs it again.

8. **When you're done, hold the hand and tap Relax** to turn the motors off: its fingers go limp
   and it drops onto the table.

## What you should see

- **The hand** opens over about a second, walks forward for 30 seconds, then plants its three
  fingers and holds. How far it gets depends on the table's grip.
- **The page** shows the state: "Opening the hand", "Crawling, 12 / 30 s", "Holding the
  standing pose".

## If it doesn't work

- **"Motor N didn't answer":** check the hand's power and its cable. The board talks to the hand
  at 4,000,000 baud, the LEAP Hand's rate.
- **The run stops by itself:** the page went away for 1.5 seconds (the phone locked, or WiFi
  dropped). That's on purpose: the hand stands and holds. Keep the page open while it runs.
- **"No actions for ...":** set **Arm type** to **LEAP Hand** on the Setup tab.
- **Start does nothing, "a servo test is holding":** close the **Test** card above it first.

More: [troubleshooting](../guides/troubleshooting.md) · [diagnostics report](diagnostics.md) ·
how a run works, the API and serial commands:
[Actions in configuring.md](../guides/configuring.md#actions-the-leap-hand-crawl).
