# Contributing

Issues and pull requests are welcome.

## Before you open a pull request

- **Run the offline checks:** `tools/check.sh`. It builds every board and runs the native and
  reference tests. The reference steps compare against lerobot, `scservo_sdk` and
  `dynamixel_sdk`: point `LEROBOT_PY` (and `DXL_PY`) at a Python that has them, or keep a lerobot
  checkout with its `.venv` next to this one. Without them those steps are skipped.
  `CHECK_BOARDS="cereb-carrier-v2-c3"` builds just one board.
- **CI** (`.github/workflows/check.yml`) runs the same checks on every pull request, with
  lerobot 0.7.0, plus `reuse lint`.
- **Hardware tests:** if the change touches a bus, a radio mode or a board, say what you ran it
  on (board, servos or arm) and what you saw. `host/tests/hardware/` has the test scripts.
- **Docs:** update the guide in `docs/guides/` that describes what you changed, and add a line
  under "Unreleased" in `CHANGELOG.md`.

## Where things live

```
firmware/                 the firmware (PlatformIO, Arduino-ESP32 3.3); one env per board
  platformio.ini            the boards; tools/pio.sh is pio with its pinned platform
  VERSION, version.py       firmware version; build time stamp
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
tools/                    check.sh (offline checks), release.sh, full_image.sh, pio.sh,
                          dashboard_preview.py, export_public.sh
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

`REUSE.toml` says which license covers which files. Don't add code, footprints or models copied
from elsewhere unless their license allows it; say where they came from in the pull request and
in `NOTICE`.
