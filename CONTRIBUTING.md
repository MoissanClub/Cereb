# Contributing

Issues and pull requests are welcome. Questions, ideas and show-and-tell go to
[Discussions](https://github.com/MoissanClub/Cereb/discussions); issues are for bugs and feature
requests.

## Before you open a pull request

- **Run the offline checks:** [`tools/check.sh`](tools/check.sh). It builds every board, runs
  the native C++ tests, checks `docs/protocol.md` against `config.h`, runs the reference
  comparisons, imports the host package, runs the host unit tests and compiles the hardware
  tests and experiments.
  - **First run:** `tools/pio.sh` downloads the pinned PlatformIO platform into its own home
    (about 5 minutes and 7 GB).
  - **Reference steps** compare against [lerobot](https://github.com/huggingface/lerobot),
    `scservo_sdk` and `dynamixel_sdk`: point `LEROBOT_PY` (and `DXL_PY`) at a Python that has
    them, or keep a lerobot checkout with its `.venv` next to this one. Without them those
    steps are skipped (`CHECK_STRICT=1` fails them instead).
  - **One board:** `CHECK_BOARDS="cereb-carrier-v2-c3"`; `CHECK_BOARDS=""` builds none.
- **Licenses:** run `reuse lint` ([REUSE](https://reuse.software), `pip install reuse`).
- **CI** ([`.github/workflows/check.yml`](.github/workflows/check.yml)) runs the same checks on
  every pull request and push to master, with lerobot 0.7.0, plus `reuse lint`.
- **Hardware tests:** if the change touches a bus, a radio mode or a board, say what you ran it
  on (board, servos or arm) and what you saw. [`host/tests/hardware/`](host/tests/hardware/)
  has the test scripts.
- **Docs:** update the guide in `docs/guides/` that describes what you changed, and add a line
  under "Unreleased" in [`CHANGELOG.md`](CHANGELOG.md).

## Where things live

```
firmware/                 the firmware (PlatformIO, Arduino-ESP32 3.3); one env per board
  platformio.ini            the boards; tools/pio.sh is pio with its pinned platform
  VERSION, version.py       firmware version; build time stamp
  data/profiles/            device profiles (JSON), in the flash filesystem
  include/                  config.h (constants, radio packet structs), build_info.h,
                            boards/ (pins and features, one header per board)
  src/main.cpp              boot: Configuration Mode or Run Mode, then the configured role/mode
  src/system/               settings (NVS), dashboard + /api (Configuration Mode), OTA, diagnostics
  src/mesh/                 ESP-NOW: paired mode, Hub client, node and Hub modes, wireless CAN
  src/motor/                motor buses (TTL/RS-485 half-duplex UART, CAN), Feetech and Dynamixel
                            protocols, device profiles, Configuration Mode bus tools
  src/paired/               SO-101 leader/follower, lerobot normalization
  src/transport/            Hub<->PC USB framing, slcan
  src/net/                  the Hub's USB WiFi modes (dongle, hotspot)
  test/native/              C++ unit tests and reference drivers; run_native.sh
  experiments/              standalone firmware for one-off investigations
host/                     Python package `cereb` (pip install -e host)
  cereb/                    hub_serial (Hub protocol), wireless_can, ports
  cereb/tools/              the cereb-* commands (host/pyproject.toml), fake servos and fake PiPER
  tests/unit/               host unit tests
  tests/reference/          firmware vs lerobot, scservo_sdk and dynamixel_sdk, byte for byte
  tests/hardware/           tests that need boards, servos or an arm
  experiments/              latency and radio measurements
hardware/                 board designs (KiCad) and their generator scripts
docs/                     guides/, design documents, history/ (docs/README.md)
tools/                    check.sh (offline checks), check_protocol_doc.py, release.sh,
                          full_image.sh, pio.sh, slcan_up.sh, dashboard_preview.py,
                          dashboard_screenshots.mjs (the docs' dashboard pictures)
```

Where new things go: a tool → `host/cereb/tools/` (and a command in `host/pyproject.toml`); a
test needing hardware → `host/tests/hardware/`; a one-off investigation → `host/experiments/`,
and its finding into `docs/history/`; a new board → a header in `firmware/include/boards/`, an
env in `platformio.ini`, and a line in `tools/check.sh`, `tools/release.sh` and `tools/full_image.sh`.

## Sign off your commits (DCO)

Every commit needs a `Signed-off-by` line, certifying the
[Developer Certificate of Origin](https://developercertificate.org/): that you wrote the change
or have the right to submit it under this project's licenses. `git commit -s` adds it.

## Licenses

By contributing, you agree that your contribution is licensed like the files it changes:

- software (firmware, host tools, scripts): Apache-2.0;
- hardware (`hardware/`): CERN-OHL-W-2.0;
- documentation: CC BY 4.0.

[`REUSE.toml`](REUSE.toml) says which license covers which files, by path, so new files need
no SPDX header. Don't add code, footprints or models copied from elsewhere unless their license
allows it; say where they came from in the pull request and in [`NOTICE`](NOTICE), and give them
their own entry in `REUSE.toml` (like Seeed's XIAO footprint).

## Releases

- **Version:** kept in one place, `firmware/VERSION` (`firmware/version.py` passes it to every
  build as `CEREB_FIRMWARE_VERSION`). Released versions are tagged `vX.Y.Z`.
- **Day to day:** add a line under "Unreleased" in `CHANGELOG.md` for each change a user would
  notice.

To make a release:

1. **Choose the number:** bump the minor version (0.4.0 → 0.5.0) for new features or a protocol
   change, the patch version (0.4.0 → 0.4.1) for fixes only.
2. **Write it** to `firmware/VERSION`, and rename "Unreleased" in `CHANGELOG.md` to
   `## X.Y.Z (YYYY-MM-DD)` with the boards and protocol version (a fresh, empty "Unreleased"
   goes above it). Say so plainly if the protocol changed: every board must then be updated.
3. **Test** on the boards, commit and push.
4. **`tools/release.sh`** checks that the tree is clean, the tag is new and `CHANGELOG.md` has
   the section, builds every released board (`ENVS` in the script) and checks each image
   carries the version. It stops there.
5. **`tools/release.sh --publish`** then tags `vX.Y.Z`, pushes the tag and creates a GitHub
   Release with the CHANGELOG section as notes and, per board, `cereb-X.Y.Z-<board>-hw<rev>.bin`
   (OTA), `-full.bin` (a new board over USB, `tools/full_image.sh`) and `.elf` (crash dumps),
   plus `SHA256SUMS`. What users do with them:
   [docs/guides/ota-and-releases.md](docs/guides/ota-and-releases.md).
