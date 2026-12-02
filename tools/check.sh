#!/usr/bin/env bash
# Everything that can be checked without hardware: builds every board's firmware, runs the
# native unit tests, the reference comparisons against lerobot and dynamixel_sdk, and checks the
# host package imports. Run before committing.
#
# Environment variables:
#   LEROBOT_PY    a Python with lerobot + scservo_sdk (default: ../lerobot/.venv next to this
#                 checkout, else python3); DXL_PY one with dynamixel_sdk (default: LEROBOT_PY).
#                 A reference check whose Python lacks its package is SKIPPED, not failed.
#   LEAP_WALK_DIR the directory with leap_hand_walk.py (default ../LEAP_Hand_API/python), and
#   LEAP_PY       a Python with numpy + dynamixel_sdk for it (default: its test_env, else DXL_PY).
#   CHECK_BOARDS  the boards to build (default: all; empty: none, as in CI's test job).
#   CHECK_STRICT  1: a reference check that can't run fails instead of being skipped (CI).
set -euo pipefail
cd "$(dirname "$0")/.."
PIO=${PIO:-tools/pio.sh}  # every board on pioarduino, in its own PlatformIO home
if [[ -z ${LEROBOT_PY:-} ]]; then
  LEROBOT_PY=python3
  [[ -x ../lerobot/.venv/bin/python ]] && LEROBOT_PY=$(cd ../lerobot/.venv/bin && pwd)/python
fi
DXL_PY=${DXL_PY:-$LEROBOT_PY}
LEAP_WALK_DIR=${LEAP_WALK_DIR:-../LEAP_Hand_API/python}  # leap_hand_walk.py, for the crawl comparison
LEAP_PY=${LEAP_PY:-$DXL_PY}
[[ -x $LEAP_WALK_DIR/test_env/bin/python && $LEAP_PY == "$DXL_PY" ]] && LEAP_PY=$LEAP_WALK_DIR/test_env/bin/python
HOST_PY=${HOST_PY:-python3}  # imports cereb from host/ directly, no install needed
ALL_BOARDS="cereb-carrier-v2-c3 cereb-carrier-v2-c5 ws-bus-servo-hat-a seeed-bus-servo-xiao-c3 seeed-bus-servo-xiao-c5"
CHECK_BOARDS=${CHECK_BOARDS-$ALL_BOARDS}
fail=0 skipped=0
step() { echo "== $1"; shift; if "$@" > /tmp/cereb-check.$$ 2>&1; then tail -1 /tmp/cereb-check.$$; else cat /tmp/cereb-check.$$; echo "FAILED: $*"; fail=1; fi; }
# step_if PY MODULE NAME CMD...: runs the step only when PY can import MODULE.
step_if() {
  local py=$1 mod=$2; shift 2
  if "$py" -c "import $mod" 2>/dev/null; then step "$@"
  elif [[ ${CHECK_STRICT:-0} == 1 ]]; then echo "== $1"; echo "FAILED: $py has no $mod"; fail=1
  else echo "== $1"; echo "SKIPPED: $py has no $mod (set LEROBOT_PY / DXL_PY)"; skipped=1; fi
}

for env in $CHECK_BOARDS; do
  step "build $env" "$PIO" run -d firmware -e "$env"
done
step "native unit tests" firmware/test/run_native.sh
step "docs/protocol.md vs config.h" python3 tools/check_protocol_doc.py
step_if "$LEROBOT_PY" "lerobot, scservo_sdk" "reference: paired-mode arm code vs lerobot" "$LEROBOT_PY" host/tests/reference/compare_paired.py
step_if "$DXL_PY" dynamixel_sdk "reference: Dynamixel packets vs dynamixel_sdk" "$DXL_PY" host/tests/reference/compare_dxl_packets.py
# The crawl gait vs the script it was ported from (leap_hand_walk.py, in the LEAP_Hand_API fork's
# leaphand_bringup branch, not in this repository): skipped where it isn't checked out (CI too).
if [[ -f $LEAP_WALK_DIR/leap_hand_walk.py ]]; then
  step_if "$LEAP_PY" "numpy, dynamixel_sdk" "reference: LEAP Hand crawl vs leap_hand_walk.py" "$LEAP_PY" host/tests/reference/compare_leap_crawl.py --leap-api "$LEAP_WALK_DIR"
else
  echo "== reference: LEAP Hand crawl vs leap_hand_walk.py"; echo "SKIPPED: no $LEAP_WALK_DIR/leap_hand_walk.py (set LEAP_WALK_DIR)"; skipped=1
fi
step "host package" env PYTHONPATH=host "$HOST_PY" -c "import cereb.hub_serial, cereb.tools.ota_update, cereb.tools.list_nodes, cereb.tools.paired_monitor, cereb.tools.wireless_serial_bridge, cereb.wireless_can, cereb.tools.so101_piper_teleop, cereb.tools.usb_wifi; print('imports ok')"
step "host unit tests" env PYTHONPATH=host "$HOST_PY" host/tests/unit/test_wireless_can.py
step "host unit tests: SO-101 -> PiPER mapping" env PYTHONPATH=host "$HOST_PY" host/tests/unit/test_so101_piper_teleop.py
step "hardware tests and experiments compile" python3 -m py_compile host/tests/hardware/*.py host/experiments/*.py
rm -f /tmp/cereb-check.$$
[[ $fail == 0 ]] || { echo "SOME CHECKS FAILED"; exit 1; }
[[ $skipped == 0 ]] && echo "ALL CHECKS PASSED" || echo "ALL CHECKS RUN PASSED (some SKIPPED, see above)"
