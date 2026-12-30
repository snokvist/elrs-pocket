// SPDX-License-Identifier: GPL-2.0-only
// One ExpressLRS link (3.x, or 4.x: the caller says which), followed through its hops by a receiver that hears one channel at a time. It waits on the sync
// channel for a sync packet of the binding phrase, which says where in the hop order the link is; from then on it says when
// to tune where, and reads the packet of every slot. No radio in here: samples in, hops out.
//
// Made for wsdr-pocket (the M5Stack Cardputer Zero's own Wi-Fi chip hears 5 MHz at a time); fpvNOW's adapters hear a whole span
// and need none of it. Live there at 50, 100, 250, 333 and 500 Hz
// (30 s each with one radio, 2026-12-28); 150 Hz differs only in the numbers of its Mode: made packets only so far.
#pragma once

#include <array>
#include <complex>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../third_party/wsdr-studio/elrs.h"

namespace studio::elrs {

constexpr int kChannels = 80, kSyncChannel = 41, kHopLength = 240; // channel k: 2400.4 + k MHz
inline double channel_mhz(int k) { return 2400.4 + k; }
using Uid = std::array<uint8_t, 6>;
// ota: ExpressLRS's version, 3 or 4. In 4 the sync channel is another, the hop order's generator and the CRC's seed have the version in them, the CRC of every
// packet but a sync packet takes in the link's packet counter, and a sync packet has other fields
inline int sync_channel(int ota) { return ota == 4 ? 40 : kSyncChannel; } // (kSyncChannel: version 3's)
// What the CRC of a sync packet begins with: all 16 bits, at the rates with 13 bytes; at the others the low 14
inline uint16_t seed16(const Uid &u, int ota = 3) { return static_cast<uint16_t>((u[4] << 8 | u[5]) ^ (ota == 4 ? 4 << 8 : 3)); }
// A rate's number in version 4's sync packets
inline int rate_number4(int rate_hz) { return rate_hz == 500 ? 29 : rate_hz == 333 ? 28 : rate_hz == 250 ? 27 : rate_hz == 150 ? 24 : rate_hz == 100 ? 23 : 21; }
// The order in which the link with this UID uses the channels
std::array<uint8_t, kHopLength> hop_sequence(const Uid &uid, int ota = 3);

class Follower {
public:
  struct Hop {
    uint64_t at;  // be on it from this sample on (counted from the first one fed); 0: now
    int channel;
  };
  struct Slot {        // one of the link's slots, as soon as its packet is read, or its time is over
    uint64_t at = 0;   // the sample where its packet begins, or should have
    int channel = 0;
    uint8_t nonce = 0; // the link's packet counter
    bool telemetry = false; // the transmitter listens in this one
    bool ok = false;   // read, and it is this link's; the rest only then
    // False: it can be the receiver's answer. In version 4 that has the type, the channel and the checksum of a packet with sticks, and the telemetry ratio does not tell
    // them apart for certain: a new one is said in a single sync packet, which we or the receiver can miss. But an answer always has an even number, and the number
    // is in the checksum: what has an odd one is the radio's. So are sync packets
    bool sure = true;
    int type = 0;      // kSticks ..
    uint8_t bytes[kBytes] = {0};
    uint8_t full[kFullBytes] = {0}; // as it was sent, at an 8-channel rate (100 and 333 Hz): it has more channels than bytes can say
    int sticks[4] = {0};    // 0..1023; a stick packet's
    int model = -1;    // as Status::model, with this packet
    int fixed = 0;     // bits corrected
    float cfo_hz = 0, dbfs = 0; // carrier offset; the packet's power (0: a full-scale carrier)
  };
  struct Status {
    bool locked = false;
    int rate_hz = 0, tlm_ratio = 0; // 1 slot in tlm_ratio is telemetry; 0: none
    int quality = 0;         // % of the last 100 packets that were read
    uint64_t sent = 0, read = 0; // since it locked; telemetry slots do not count
    double clock_ppm = 0;    // the link's clock against the samples'
    unsigned locks = 0;      // times it found the link
    // The radio's Model Match, as the last sync packet had it: the number of the model that is to obey, 0 to 62; -1: it is off (or the model is
    // number 63: ExpressLRS sends the same then). A receiver of another number hears the link, and must not hand on its sticks: that is the caller's to see to
    int model = -1;
    int switches = 0;        // the last sync packet's switch mode: 0 "wide" (at 100 and 333 Hz 8 or 12 channels), 1 "hybrid" (16 channels)
  };
  // fs: 5e6 (what Demod and Scanner take). off_hz: where a channel's centre is in the samples while tuned to it.
  Follower(const Uid &uid, double fs, double off_hz, int ota = 3);
  ~Follower();
  Follower(const Follower &) = delete;
  Follower &operator=(const Follower &) = delete;
  // Begin on sync_channel(ota). Contiguous samples, in order. The slots that ended in them are added to slots, and to hops where to be
  // next: in order, some 0.3 s ahead, never twice; a time already past means at once. After kLostS without a packet the link
  // is lost: one hop (at 0) back to it. Hops given before it and not yet done are then void.
  void feed(const std::complex<float> *x, size_t n, std::vector<Slot> &slots, std::vector<Hop> &hops);
  Status status() const;

  static constexpr double kLostS = 2; // seconds without a packet
  static constexpr int kMaxAhead = 24; // hops given and not yet due, at most (the CYW43439's queue has 32)

private:
  struct Impl;
  std::unique_ptr<Impl> _d;
};

} // namespace studio::elrs
