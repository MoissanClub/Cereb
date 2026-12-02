# Security

## Reporting a vulnerability

Please report security problems privately through GitHub: the repository's **Security** tab,
**Report a vulnerability**. Don't open a public issue for them.

## What Cereb protects, and what it doesn't

Cereb is built for the lab bench, not for hostile networks:

- **Configuration Mode** runs an **open** WiFi network (`Cereb-XXXX`) with no login. Anyone in
  range can:
  - change the board's settings and upload firmware (OTA updates aren't signed or
    authenticated);
  - **move the robot:** the dashboard's servo Test and Actions (the LEAP Hand crawl, the
    SO-101's teach and replay) drive the motors.

  It runs on a board that was never saved (a new board, or after a full image or an erase),
  and after a reset with `config` on USB or a button hold. Use it where you trust who's in WiFi
  range, and save the board, or power it off, when you're done.
- **ESP-NOW** traffic between boards (paired, wireless, wireless CAN) isn't encrypted or
  authenticated. The group number keeps separate setups apart, but isn't security.
- **The Hub's hotspot mode** can run an open network. Set a password if anything else can reach
  it.
- **Robot safety:** Cereb sends motion commands to arms and hands. See the README's
  [Safety](README.md#safety) section.
