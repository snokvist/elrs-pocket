// SPDX-License-Identifier: GPL-2.0-only
// The way to a CYW43439: its memory, its start, and what its radio is told for a frequency. Root; after tools/sdr-up.sh. What the receiver (cyw43.h) and the transmitter (cyw43_tx.h) have in common.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <sys/types.h>
#include <vector>

namespace wsdr {

// What all packets of a link have in common, and one packet: firmware/air.h says what the words are. src/radio/packet.h makes them
using Cyw43TxHead = std::array<uint32_t, 40>; // (at most 32 symbols)
using Cyw43TxPacket = std::array<uint32_t, 12>;

class Cyw43Chip {
public:
  using Table = std::array<std::array<uint16_t, 33>, 13>;
  Cyw43Chip() = default;
  ~Cyw43Chip();
  static bool tidy(); // what a run left behind that was killed; false: it is still there
  Cyw43Chip(const Cyw43Chip &) = delete;
  Cyw43Chip &operator=(const Cyw43Chip &) = delete;

protected:
  struct Op {
    uint32_t op, addr, val;
  };
  enum : uint32_t { kRead32 = 1, kWrite16 = 2, kWrite32 = 3, kBlock = 5 }; // (kBlock: see block())
  static constexpr uint32_t kMagic = 0x57534452, kIoctl = 0x81a3c9, kIoctlAt = 0x5ca24; // wlc_ioctl, and the firmware's pointer to it
  static constexpr double kMhz = 163.2; // the chip's CPU
  // For sending. What cancels the carrier's rest and the image best on the one board measured; the same all over the band
  static constexpr int kCarrierI = -8, kCarrierQ = 70, kIqA = 14, kIqB = 6;
  static constexpr uint32_t kCarrier = 1u << 31 | (kCarrierI & 255) << 8 | (kCarrierQ & 255), kIq = 1u << 31 | (kIqA & 1023) | (kIqB & 1023) << 16;
  static constexpr uint32_t kDigital = 62, kDelay = 22;
  static constexpr uint32_t stages_word(int stages) { return (((1u << stages) - 1) << 8 | 0x0F) << 16 | 0x7F18; } // of the amplifier's eight
  int _ops = -1; // 0: open

  // Samples: a ring in the chip's memory, and the word that says how many bytes went into it. read_ring() waits up to 0.1 s for 8 KiB, and gives what is
  // there by then in whole 512; -1 with EPIPE: the chip has lapped it
  int open_ring(uint32_t at, uint32_t bytes, uint32_t written);
  ssize_t read_ring(int ring, void *to, size_t n);
  static void close_ring(int ring);
  static uint32_t gain_word(int step); // 0..32, 3 dB each: the receiver's gain as the chip's program takes it
  static double now();
  static std::array<uint16_t, 48> tune(int mhz); // the registers for a carrier there
  void open();
  void close();
  void lost();  // after a failure: closes it, and the next open() starts the chip anew
  void reset(); // the chip off and on, with its firmware: 0.4 s
  void poke();  // any request to the firmware runs the hook; it is not answered
  void ops(const std::vector<Op> &o, uint32_t *r = nullptr, size_t n = 0);
  uint32_t get(uint32_t addr);
  void put(uint32_t addr, const void *data, size_t bytes);
  static void block(std::vector<Op> &o, uint32_t addr, const void *data, size_t bytes); // words to its memory, as one transfer
};

} // namespace wsdr
