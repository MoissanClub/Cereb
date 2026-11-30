// Native driver for compare_dxl_packets.py: prints (hex, one per line) Dynamixel Protocol 2.0
// packets built with firmware/src/motor/dynamixel_packet.cpp -- sync writes of 1, 2 and 4 bytes
// to all or some of 16 motors, then a read -- for comparison with dynamixel_sdk's.
#include <cstdio>

#include "dynamixel_packet.h"

static void print_packet(const uint8_t *p, size_t n) {
  for (size_t i = 0; i < n; i++) std::printf("%02x", p[i]);
  std::printf("\n");
}

static void sync_write(uint16_t addr, uint16_t len, const uint8_t *ids, const int32_t *values, size_t count) {
  uint8_t out[256];
  print_packet(out, dynamixel2::buildSyncWritePacket(addr, len, ids, values, count, out, sizeof(out)));
}

int main() {
  uint8_t all[16], some[3] = {0, 4, 8};
  int32_t v[16];
  for (int i = 0; i < 16; i++) all[i] = static_cast<uint8_t>(i);
  auto fill = [&](int32_t x) { for (int i = 0; i < 16; i++) v[i] = x; };
  fill(0); sync_write(64, 1, all, v, 16);    // Torque Enable off
  fill(3); sync_write(11, 1, all, v, 16);    // Operating Mode: position
  fill(1); sync_write(64, 1, all, v, 16);    // Torque Enable on
  fill(800); sync_write(84, 2, all, v, 16);  // Position P Gain
  fill(400); sync_write(84, 2, some, v, 3);  // Position P Gain, three motors
  fill(0); sync_write(80, 2, all, v, 16);    // Position D Gain
  // Goal Position (4 bytes): values that exercise every byte, negatives and 0xFD, but never
  // FF FF FD: dynamixel_sdk 4.1.0 drops its own stuffing (txPacket ignores addStuffing's result),
  // so it can't be the reference for stuffing; test_packets.cpp covers that.
  const int32_t goals[4][16] = {
      {2048, 0, 4095, 1, 1024, 3072, 2047, 2049, 100, 4000, 512, 3584, 1536, 2560, 256, 3840},
      {-1, -4096, 65535, 0x00FEFFFF, 0x7FFFFFFF, -0x7FFFFFFF, 253, 0xFDFF, 0xFFFD, 0, 1, 2, 3, 4, 5, 6},
      {0xFFFFFD, 0x00FFFFFD, 0x01FEFFFF, 300, 600, 900, 1200, 1500, 1800, 2100, 2400, 2700, 3000, 3300, 3600, 3900},
      {4095, 4094, 4093, 4092, 4091, 4090, 4089, 4088, 4087, 4086, 4085, 4084, 4083, 4082, 4081, 4080}};
  for (const auto &g : goals) sync_write(116, 4, all, g, 16);
  const uint8_t read_params[4] = {132 & 0xFF, 132 >> 8, 4, 0};  // Present_Position, motor 7
  uint8_t out[32];
  print_packet(out, dynamixel2::buildInstructionPacket(7, 0x02, read_params, 4, out, sizeof(out)));
  return 0;
}
