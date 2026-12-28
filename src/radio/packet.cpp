// SPDX-License-Identifier: GPL-2.0-only
#include "packet.h"

#include <algorithm>
#include <cmath>

using namespace studio::elrs;
using namespace crsf;

namespace {
// 0 .. most, evenly over low to high
uint16_t from_n(int v, int most) { return static_cast<uint16_t>(v * (kHigh - kLow) / most + kLow); }
int to_n(int c, int places) { return c <= kLow ? 0 : c >= kHigh ? places - 1 : (c - kLow) * places / (kHigh - kLow + 1); }
// The 3 bits of AUX2 to AUX7: six places, and 7 for the middle
uint16_t from_3(int v) { return v == 0 ? kLow : v == 5 ? kHigh : v > 5 ? kMid : static_cast<uint16_t>(v * 240 + 391); }
int to_3(int c) { return std::abs(c - kMid) <= (kMax - kMin) / 6 / 4 ? 7 : to_n(c, 6); }
uint16_t stick_from(int v) { return static_cast<uint16_t>((v * (kMax - kMin) * 2 / 1023 + kMin * 2 + 1) / 2); }
int stick_to(int c) { return std::clamp(((c - kMin) * 1023 * 2 / (kMax - kMin) + 1) / 2, 0, 1023); }
constexpr unsigned kAll = 0x7f; // AUX2 to AUX8
} // namespace

uint16_t link_seed(const Uid &u) { return static_cast<uint16_t>(((u[4] << 8 | u[5]) ^ 3) & 0x3FFF); }

bool Unpacker::packet(const uint8_t *b, uint8_t nonce, int ratio, uint16_t seed, Channels &out) {
  int s[4];
  sticks_of(b, s);
  for (size_t i = 0; i < 4; i++)
    _ch[i] = stick_from(s[i]);
  _ch[4] = b[6] & 0x80 ? kHigh : kLow;
  // Only with "wide" switches does a stick packet's CRC take in its place in the hop: its seed is not the link's then
  if (seed_of(b) != seed) {
    const unsigned k = ((nonce & 7u) + (nonce >> 3 & 1u)) % 8; // which switch, by the packet counter; 7: the transmitter's power
    if (k < 7) {
      const bool six = ratio > 1 && ratio < 8; // (the seventh bit is telemetry's)
      _ch[5 + k] = six ? from_n(b[6] & 63, 63) : from_n(b[6] & 127, 127), _known |= 1u << k;
    }
  } else if (const unsigned k = b[6] >> 3 & 7; k >= 6) {
    _ch[11] = from_n(b[6] & 15, 15), _known |= 1u << 6;
  } else {
    _ch[5 + k] = from_3(b[6] & 7), _known |= 1u << k;
  }
  out = _ch;
  return _known == kAll;
}

Packer::Packer(const std::string &phrase) : _m(*mode_for(50)), _uid(uid_of_phrase(phrase)), _seed(link_seed(_uid)), _seq(hop_sequence(_uid)) {
  for (const uint8_t ch : _seq)
    if (!_los.count(ch))
      _los[ch] = static_cast<int>(_order.size()), _order.push_back(2398 + ch);
}

void Packer::packet(unsigned k, const Channels &c, uint8_t *b, uint32_t *p) {
  const unsigned hop = static_cast<unsigned>(_m.hop_every), index = k / hop % kHopLength;
  const int ch = _seq[index];
  std::fill(b, b + kBytes, uint8_t{0});
  if (ch == kSyncChannel && k % hop == 0) {
    const uint8_t y[kBytes] = {kSync, static_cast<uint8_t>(index), static_cast<uint8_t>(k), 9 << 4 | 0 << 1 | 1, _uid[3], _uid[4], _uid[5], 0}; // 50 Hz, no telemetry, "hybrid"
    std::copy(y, y + kBytes, b);
  } else {
    uint64_t w = 0;
    for (size_t i = 0; i < 4; i++)
      w |= static_cast<uint64_t>(stick_to(c[i])) << (10 * i);
    for (int j = 0; j < 5; j++)
      b[1 + j] = static_cast<uint8_t>(w >> (8 * j));
    const unsigned turn = k % 7;
    b[6] = static_cast<uint8_t>((c[4] > kMid) << 7 | turn << 3 | static_cast<unsigned>(turn == 6 ? to_n(c[11], 16) : to_3(c[5 + turn])));
  }
  set_crc(b, _seed);

  std::vector<int> sy;
  symbols_from_bytes(b, _m, sy);
  std::fill(p, p + 64, 0u);
  int n = 0;
  const auto put = [&](int val, unsigned fl) { p[4 + n++] = static_cast<uint32_t>(val << (16 - _m.sf)) | fl << 16; };
  for (int i = 0; i < _m.preamble; i++)
    put(0, 0);
  put(8, 0), put(16, 0), put(0, 1), put(0, 1), put(64, 3); // the sync word, and 2.25 down-chirps
  for (int i = 0; i < _m.fine_syms; i++)
    put(1, 0);
  for (const int v : sy)
    put(v, 0);
  if (mirrored())
    for (int i = 0; i < n; i++)
      p[4 + i] ^= 1u << 16;
  // the frequency's jump at the border before each symbol, in chips: the PSM corrects the phase by it
  for (int i = 0, last = 0; i < n; i++) {
    const int S = 1 << _m.sf, val = static_cast<int>((p[4 + i] & 0xffff) >> (16 - _m.sf)), fl = static_cast<int>(p[4 + i] >> 16), len = fl & 2 ? S / 4 : S, from = fl & 2 ? (val - S / 4 + S) % S : val;
    const int first = fl & 1 ? S - from : from;
    int end = from + len;
    if (end > S)
      end -= S;
    if (i)
      p[4 + i] |= static_cast<uint32_t>(static_cast<uint16_t>((first - last) * 4)) << 16;
    last = fl & 1 ? S - end : end;
  }
  p[0] = static_cast<uint32_t>(_los.at(ch)), p[1] = static_cast<uint32_t>(n), p[2] = 208u | 314u << 16;
}

void Packer::tones(std::vector<uint32_t> &lib, std::vector<uint8_t> &pick) {
  // 32 tones of 256 words: twice the same 128, 89 starts and a piece's rest. The PSM takes the two in turn: a piece must not contain the
  // last word of the one before it, which the player still stops at until the PSM has written the new one.
  constexpr int kAmp = 900; // (950 is the most that is not cut)
  lib.clear(), pick.clear();
  for (int r = 0; r < 32; r++) {
    const double f = 2.4e6 + (r - 15.5) * kBw / 32;
    for (int n = 0; n < 256; n++) {
      const double p = 2 * M_PI * f * (n & 127) / 40e6;
      lib.push_back(static_cast<uint32_t>(std::lround(kAmp * std::cos(p))) << 16 | (static_cast<uint32_t>(std::lround(kAmp * std::sin(p))) & 0xffff));
    }
    for (int b = 0; b < 128; b++) { // the start whose phase is nearest
      double e = 9;
      int best = 0;
      for (int n = 0; n < 89; n++) {
        double d = std::fmod(f * n / 40e6 - (b + .5) / 128 + 8, 1.0);
        d = std::min(d, 1 - d);
        if (d < e)
          e = d, best = n;
      }
      pick.push_back(static_cast<uint8_t>(best));
    }
  }
  lib.resize(8192), pick.resize(4992);
}
