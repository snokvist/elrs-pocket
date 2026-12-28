// SPDX-License-Identifier: GPL-2.0-only
// The CYW43439 as a transmitter of LoRa packets on a fixed grid of slots, hopping: tx/tx.c and tx/seq.psm run on the chip, this feeds them.
// A packet can be handed over twice: early, so that there is one, and again with what is newest right before it goes out (last_moment()).
// Needs what cyw43.h needs.
//
// It stops by itself: a second after the host's last packet, when the chip is too hot, or when its own watchdog finds it stuck.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

#include "cyw43_chip.h"

namespace wsdr {

// What all packets of a link have in common, and one packet: tx/tx.c says what the words are. src/radio/packet.h makes them
using Cyw43TxHead = std::array<uint32_t, 40>; // (at most 32 symbols)
using Cyw43TxPacket = std::array<uint32_t, 12>;

struct Cyw43TxConfig {
  std::vector<int> los_mhz;    // up to 80 oscillator frequencies, 2398 to 2480; a packet names one by its place
  int slot_us = 20000;         // from one packet to the next
  Cyw43TxHead head{};
  std::vector<uint32_t> tones; // 8192 words, and 4992 bytes: src/radio/packet.h makes them
  std::vector<uint8_t> picks;
  int stages = 2; // of the amplifier's eight: 1, 2, 4 or 8; twice as many are about 6 dB more
  int hot = 85;   // degrees C, by the chip's own sensor, at which it stops
  bool dry = false; // everything but the transmitter
  // For listen(): where the receiver is tuned to, whole MHz (its samples' 0 Hz), up to 80; how long it listens; its gain (Cyw43Config's)
  std::vector<int> listen_mhz;
  int listen_us = 0, gain = 14;
  std::function<bool()> go_on; // asked right before it would go on the air: is it still wanted?
};

class Cyw43Tx : private Cyw43Chip {
public:
  static constexpr int kRing = 32; // packets the chip holds
  struct Status {
    unsigned slot = 0;   // slots so far
    bool ended = false;
    int temp = 0;        // degrees C now
  };
  struct Report {
    unsigned slots = 0, sent = 0, empty = 0, late = 0, untuned = 0;
    unsigned newest = 0; // of those sent: in their newest version
    int temp_before = 0, temp_most = 0;
    unsigned faults = 0; // on the bus, or words that did not arrive as written: 0
    unsigned deaf = 0;   // times it was to listen and got no samples
    enum Why { Told, NoHost, Hot, NoSensor, Other } why = Told;
    unsigned status = 0; // the program's own word for it
    double spare_ms = 0; // the least time left before a packet
    double tune_us = 0, make_us = 0, on_us = 0, off_us = 0, hear_us = 0, back_us = 0; // the most these took
  };
  ~Cyw43Tx();
  // Loads the chip and begins with these packets, numbers 0 and on. About 1 s, 4 more when the chip has to be started anew first
  // (after each run, and when it has slept). Throws std::runtime_error. False: not wanted any more, nothing was sent.
  bool start(const Cyw43TxConfig &c, const std::vector<Cyw43TxPacket> &first);
  Status status(); // throws when the chip has stood still for half a second
  // Number k, k - slot < kRing; in order. Numbers left out are not sent. One that is there already is replaced: only while the packet before it has not ended
  void packet(unsigned k, const Cyw43TxPacket &p);
  // In place of a packet: in this slot it listens, at the place-th of listen_mhz. heard() gives the samples: 5 MS/s, I Q I Q in 8 bits, listen_bytes() a
  // time, each beginning at a whole number of kBlock. Up to n of them, waiting at most 0.1 s; from another thread. It has to keep up: the chip holds 13 ms
  static Cyw43TxPacket listen(int place);
  static constexpr size_t kBlock = 8192;
  size_t heard(int8_t *iq, size_t n);
  void set_gain(int gain); // from the next time it listens
  size_t listen_bytes() const { return _listen_bytes; }
  // The same for several, numbers k and on, in one go: also in place of those that are there already, so that none stays behind with older sticks
  void packets(unsigned k, const std::vector<Cyw43TxPacket> &p);
  // From now on another head and time from packet to packet. Waits for what has been handed over to go out first; the numbers go on
  void change(const Cyw43TxHead &head, int slot_us);
  // The same packet once more, with what has come since: it takes the first one's place if it is there in time. On the same frequency.
  // alone: first of all, those after it are taken away again. Whatever holds this program up then, none of them goes out after this one
  void newest(unsigned k, const Cyw43TxPacket &p, bool alone = false);
  void none_after(unsigned k); // the same for a slot that has no packet: what has been handed over for later ones does not go out any more
  double due(unsigned k) const { return _t0 + k * _slot; } // when it begins, on now_s()'s clock; status() keeps it right
  // When to take what is newest(): 0.35 ms before, of which the chip has 0.07 and the way there 0.1; earlier for a while after one that came too late.
  // status() sees that: call it once a packet
  double last_moment(unsigned k) const { return due(k) - _early; }
  Report stop();                                  // at the next slot's end; throws when it does not end

private:
  static constexpr double kEarly = 0.35e-3;
  bool _running = false;
  int _ring = -1;
  size_t _listen_bytes = 0;
  unsigned _count = 0; // packets the chip has been told of
  double _t0 = 0, _slot = 0.02;
  double _early = kEarly;
  bool _timed = false;
  std::deque<unsigned> _handed;     // newest()'s numbers whose time has not come yet
  int _past = 0, _missed = 0;       // how many whose time has, and how many of those did not go out
  unsigned _slot_seen = 0; // status(): the slot, and since when
  double _seen_at = 0;
  unsigned _words = 9; // of a packet that are in use
  bool begin(const Cyw43TxConfig &c, const std::vector<Cyw43TxPacket> &first);
};

} // namespace wsdr
