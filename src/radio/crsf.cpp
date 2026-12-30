// SPDX-License-Identifier: GPL-2.0-only
#include "crsf.h"

#include <algorithm>
#include <cmath>

namespace crsf {
namespace {
uint8_t crc8(const uint8_t *b, size_t n) { // polynomial 0xD5
  uint8_t c = 0;
  for (size_t i = 0; i < n; i++) {
    c ^= b[i];
    for (int k = 0; k < 8; k++)
      c = static_cast<uint8_t>(c & 0x80 ? c << 1 ^ 0xD5 : c << 1);
  }
  return c;
}
constexpr uint8_t kRadio = 0xEA; // what a module's frames for its radio begin with (EdgeTX before 2.6 takes no others)
Frame frame(uint8_t type, const std::vector<uint8_t> &load, uint8_t to = 0xC8) {
  Frame f{to, static_cast<uint8_t>(load.size() + 2), type};
  f.insert(f.end(), load.begin(), load.end());
  f.push_back(crc8(&f[2], f.size() - 2));
  return f;
}
constexpr size_t kLoad = 22; // 16 channels of 11 bits
} // namespace

Frame channels_frame(const Channels &c) {
  std::vector<uint8_t> p(kLoad, 0);
  for (size_t i = 0; i < 16 * 11; i++)
    if (c[i / 11] >> (i % 11) & 1)
      p[i / 8] = static_cast<uint8_t>(p[i / 8] | 1 << (i % 8));
  return frame(0x16, p);
}

static uint8_t number(int rate_hz, int ota) { // ExpressLRS's, for its rates (100 and 333: the "Full" ones)
  if (ota == 4)
    return rate_hz == 50 ? 21 : rate_hz == 100 ? 23 : rate_hz == 150 ? 24 : rate_hz == 250 ? 27 : rate_hz == 333 ? 28 : rate_hz == 500 ? 29 : 0;
  return rate_hz == 50 ? 2 : rate_hz == 100 ? 4 : rate_hz == 150 ? 5 : rate_hz == 250 ? 7 : rate_hz == 333 ? 8 : rate_hz == 500 ? 9 : 0;
}

Frame link_frame(const Link &l) {
  const uint8_t rssi = static_cast<uint8_t>(std::clamp(-l.dbm, 0, 255)), q = static_cast<uint8_t>(std::clamp(l.quality, 0, 100));
  // up: rssi 1, rssi 2, quality, snr (not known: 0), antenna, mode, power (not known: 0); down: none, there is no way back
  return frame(0x14, {rssi, 0, q, 0, 0, number(l.rate_hz, l.ota), 0, 0, 0, 0});
}

Frame link_frame(const Both &l) {
  // Unlike a receiver a module gives the levels with their sign: a radio shows them as they are
  const auto level = [](int dbm) { return static_cast<uint8_t>(static_cast<int8_t>(std::clamp(dbm, -128, 0))); };
  const auto percent = [](int q) { return static_cast<uint8_t>(std::clamp(q, 0, 100)); };
  // (power up and snr down are not known: 0)
  return frame(0x14, {level(l.dbm1), level(l.dbm2), percent(l.quality), static_cast<uint8_t>(static_cast<int8_t>(std::clamp(l.snr, -128, 127))), static_cast<uint8_t>(l.antenna), number(l.rate_hz, l.ota), 0,
                      level(l.down_dbm), percent(l.down_quality), 0},
               kRadio);
}

Frame timing_frame(double period_s, double early_s) {
  std::vector<uint8_t> p{0xEA, 0xEE, 0x10}; // to the radio, from the module: "timing"; then both in 0.1 us, the high byte first
  for (const double s : {period_s, early_s}) {
    const uint32_t v = static_cast<uint32_t>(static_cast<int32_t>(std::lround(s * 1e7)));
    for (int i = 24; i >= 0; i -= 8)
      p.push_back(static_cast<uint8_t>(v >> i));
  }
  return frame(0x3A, p, kRadio);
}

bool for_radio(Frame &f) {
  if (f.size() < 4 || f[1] < 2 || f[1] > 62 || f.size() < f[1] + 2u || crc8(&f[2], f[1] - 1u) != f[f[1] + 1u])
    return false;
  if ((f[2] >= 0x14 && f[2] <= 0x17) || f[2] == 0x1C || f[2] == 0x1D || f[2] == 0x3A || f[0] == 0x10) // (0x10: a piece of MAVLink, which is no CRSF)
    return false;
  for (size_t i = 3; i + kLoad + 4 <= f.size(); i++) // channels inside of it: whoever gets it damaged looks for the next frame in there
    if (f[i + 1] == kLoad + 2 && f[i + 2] == 0x16 && crc8(&f[i + 2], kLoad + 1) == f[i + kLoad + 3])
      return false;
  f.resize(f[1] + 2u), f[0] = kRadio;
  return true;
}

About about(const Frame &f, Flight &out) {
  const uint8_t *p = f.data() + 3; // (the high bytes first)
  const size_t n = f.size() - 4;
  const auto two = [&](size_t at) { return p[at] << 8 | p[at + 1]; };
  if (f[2] == 0x08 && n >= 8) {
    out.volts = two(0) / 10.0, out.amps = two(2) / 10.0, out.mah = p[4] << 16 | two(5), out.percent = p[7];
    return About::Battery;
  }
  if (f[2] == 0x02 && n >= 15) { // (where it is, and its heading: the radio has them)
    out.kmh = (two(8) + 5) / 10, out.metres = two(12) - 1000, out.satellites = p[14];
    return About::Gps;
  }
  if (f[2] == 0x21) {
    out.mode.clear();
    for (size_t i = 0; i < n && p[i] && out.mode.size() < 14; i++)
      out.mode += p[i] > ' ' && p[i] < 127 ? static_cast<char>(p[i]) : '_';
    return About::Mode;
  }
  return About::Other;
}

bool Parser::feed(const uint8_t *b, size_t n, Channels &out, std::vector<Frame> *says) {
  _b.insert(_b.end(), b, b + n);
  bool any = false;
  size_t i = 0;
  while (_b.size() - i >= 4) {
    const size_t len = _b[i + 1]; // type, load, crc
    const bool head = _b[i] == 0xC8 || _b[i] == 0xEE || _b[i] == 0xEA || _b[i] == 0xEC;
    if (!head || len < 2 || len > 62) {
      i++;
      continue;
    }
    if (_b.size() - i < len + 2)
      break;
    if (crc8(&_b[i + 2], len - 1) != _b[i + len + 1]) {
      i++;
      continue;
    }
    if (_b[i + 2] == 0x16 && len == kLoad + 2 && _b[i] != kRadio) {
      out.fill(0);
      for (size_t k = 0; k < 16 * 11; k++)
        out[k / 11] = static_cast<uint16_t>(out[k / 11] | (_b[i + 3 + k / 8] >> (k % 8) & 1) << (k % 11));
      any = true;
    } else if (Frame f(_b.begin() + static_cast<long>(i), _b.begin() + static_cast<long>(i + len + 2)); says && for_radio(f)) {
      says->push_back(std::move(f));
    }
    i += len + 2;
  }
  _b.erase(_b.begin(), _b.begin() + static_cast<long>(i));
  return any;
}

} // namespace crsf
