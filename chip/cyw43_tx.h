// SPDX-License-Identifier: GPL-2.0-only
// The CYW43439 as a transmitter of LoRa packets on a fixed grid of slots, hopping: tx/tx.c and tx/seq.psm run on the chip, this feeds them.
// Needs what cyw43.h needs.
//
// It stops by itself: a second after the host's last packet, when the chip is too hot, or when its own watchdog finds it stuck.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "cyw43_chip.h"

namespace wsdr {

struct Cyw43TxConfig {
  std::vector<int> los_mhz;    // up to 80 oscillator frequencies, 2398 to 2480; a packet names one by its place
  int slot_us = 20000;         // from one packet to the next
  std::vector<uint32_t> tones; // 8192 words, and 4992 bytes: src/radio/packet.h makes them
  std::vector<uint8_t> picks;
  int stages = 2; // of the amplifier's eight: 1, 2, 4 or 8; twice as many are about 6 dB more
  int hot = 85;   // degrees C, by the chip's own sensor, at which it stops
  bool dry = false; // everything but the transmitter
  std::function<bool()> go_on; // asked right before it would go on the air: is it still wanted?
};

class Cyw43Tx : private Cyw43Chip {
public:
  static constexpr int kWords = 64; // a packet's
  static constexpr int kRing = 64;  // packets the chip holds
  struct Status {
    unsigned slot = 0;   // slots so far
    bool ended = false;
    int temp = 0;        // degrees C now
  };
  struct Report {
    unsigned slots = 0, sent = 0, empty = 0, late = 0, untuned = 0;
    int temp_before = 0, temp_most = 0;
    unsigned faults = 0; // on the bus, or words that did not arrive as written: 0
    enum Why { Told, NoHost, Hot, NoSensor, Other } why = Told;
    unsigned status = 0; // the program's own word for it
    double spare_ms = 0; // the least time left before a packet
  };
  ~Cyw43Tx();
  // Loads the chip and begins with these packets, numbers 0 and on. About 1 s, 4 more when the chip has to be started anew first
  // (after each run, and when it has slept). Throws std::runtime_error. False: not wanted any more, nothing was sent.
  bool start(const Cyw43TxConfig &c, const std::vector<uint32_t> &first);
  Status status();
  void packet(unsigned k, const uint32_t *words); // number k, k - slot < kRing; in order. Numbers left out are not sent
  Report stop();                                  // at the next slot's end; throws when it does not end

private:
  bool _running = false;
  unsigned _count = 0; // packets the chip has been told of
  bool begin(const Cyw43TxConfig &c, const std::vector<uint32_t> &first);
};

} // namespace wsdr
