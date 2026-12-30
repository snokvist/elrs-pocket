// SPDX-License-Identifier: GPL-2.0-only
// CRSF, the serial language of receivers, flight controllers and radios: 16 channels a frame, 172 to 1811 for a stick's whole way, 992 its middle.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace crsf {

using Channels = std::array<uint16_t, 16>;
constexpr uint16_t kMin = 172, kLow = 191, kMid = 992, kHigh = 1792, kMax = 1811;
inline Channels at_rest() { // sticks in the middle, throttle at the bottom, all switches low: disarmed
  Channels c;
  c.fill(kLow), c[0] = c[1] = c[3] = kMid, c[2] = kMin;
  return c;
}

struct Link {
  int dbm = -120, quality = 0, rate_hz = 0, ota = 3; // ota: ExpressLRS's version, 3 or 4: they number the rates each their own way
};
using Frame = std::vector<uint8_t>;
Frame channels_frame(const Channels &c); // 26 bytes, type 0x16
Frame link_frame(const Link &l);         // type 0x14: what a receiver tells a flight controller about the link
// The same as a module tells it to the radio: the way up as the receiver has it, in its answers, and the way down as they come in here
struct Both {
  int dbm1 = 0, dbm2 = 0, quality = 0, snr = 0, antenna = 0; // up. dbm2: 0 with one antenna; snr: dB
  int rate_hz = 0, ota = 3;
  int down_dbm = 0, down_quality = 0;
  bool fits = true; // the receiver takes us for its model's radio. If not it hears us, and hands nothing on
};
Frame link_frame(const Both &l);

// What a radio's module tells the radio, so that its sticks come right before they are needed: a frame each period_s; the last one
// came early_s before its time (negative: late)
Frame timing_frame(double period_s, double early_s);

// A frame as it came over the air, from the receiver's flight controller: with what may follow it cut off, and addressed to the radio. False: it is none, damaged,
// or not for a radio: channels above all (a receiver with one wire hears its own), and what only a module says, link statistics and timing
bool for_radio(Frame &f);
// What the page shows of these
struct Flight {
  double volts = 0, amps = 0;
  int mah = 0, percent = 0;                // used; left
  int satellites = 0, kmh = 0, metres = 0; // the height
  std::string mode;                        // as the flight controller says it
};
enum class About { Battery, Gps, Mode, Other };
About about(const Frame &f, Flight &out); // which of out's it has changed

// Bytes as they come, to the channels in them, and to the frames that are for a radio (what a flight controller says). Bad checksums and other frames are skipped, and what is addressed to a radio: that is an echo of ours.
class Parser {
public:
  bool feed(const uint8_t *b, size_t n, Channels &out, std::vector<Frame> *says = nullptr); // true: out is the newest of them

private:
  std::vector<uint8_t> _b;
};

} // namespace crsf
