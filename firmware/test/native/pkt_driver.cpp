// Native driver for compare_paired.py: prints (hex, one per line) the Feetech sync packets the
// paired-mode arm code sends, built with firmware/src/motor/feetech_packet.cpp.
#include <cstdio>
#include <initializer_list>
#include <utility>

#include "feetech_packet.h"

static void print_packet(const uint8_t *p, size_t n) {
  for (size_t i = 0; i < n; i++) std::printf("%02x", p[i]);
  std::printf("\n");
}

int main() {
  const uint8_t ids[6] = {1, 2, 3, 4, 5, 6};
  uint8_t out[64];
  for (auto [addr, len] : {std::pair<int, int>{56, 2}, {56, 6}, {9, 4}})
    print_packet(out, feetech::buildSyncReadPacket(addr, len, ids, 6, out, sizeof(out)));
  const uint16_t goals[6] = {2048, 1000, 3000, 2047, 100, 4000}, off[6] = {0}, on[6] = {1, 1, 1, 1, 1, 1};
  print_packet(out, feetech::buildSyncWritePacket(42, 2, ids, goals, 6, out, sizeof(out)));
  print_packet(out, feetech::buildSyncWritePacket(40, 1, ids, off, 6, out, sizeof(out)));
  print_packet(out, feetech::buildSyncWritePacket(40, 1, ids, on, 6, out, sizeof(out)));
  return 0;
}
