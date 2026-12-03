#!/usr/bin/env bash
# Builds and runs the firmware's native unit tests (no ESP32 toolchain needed) -- the plain C++
# ones here. The drivers checked against lerobot / dynamixel_sdk (norm_driver, pkt_driver,
# dxl_packets) are built by host/tests/reference/*.py. Output goes to
# firmware/.pio/test-bin, not next to the sources.
set -euo pipefail
cd "$(dirname "$0")/.."
BIN=.pio/test-bin; mkdir -p "$BIN"
g++ -std=c++17 -Wall -I src/motor test/native/test_packets.cpp src/motor/feetech_packet.cpp \
    src/motor/dynamixel_packet.cpp -o "$BIN/test_packets"
"$BIN/test_packets"
g++ -std=c++11 -Wall -I src/motor -I src/transport test/native/test_can.cpp src/transport/slcan.cpp \
    -o "$BIN/test_can"
"$BIN/test_can"
g++ -std=c++11 -Wall -I src/motor -I src/transport test/native/test_can_batch.cpp \
    src/transport/can_batch.cpp -o "$BIN/test_can_batch"
"$BIN/test_can_batch"

g++ -std=c++17 -Wall -I src/paired test/native/test_arm_calibration.cpp src/paired/arm_calibration.cpp \
    -o "$BIN/test_arm_calibration"
"$BIN/test_arm_calibration"

g++ -std=c++17 -Wall -I src/motor test/native/test_leap_crawl.cpp src/motor/leap_crawl_gait.cpp \
    -o "$BIN/test_leap_crawl"
"$BIN/test_leap_crawl"
