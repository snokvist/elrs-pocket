// SPDX-License-Identifier: GPL-2.0-only
#include "packet.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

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

namespace {
const Mode &the_mode(int rate_hz) {
  const Mode *m = mode_for(rate_hz);
  if (!m || std::find(std::begin(kRates), std::end(kRates), rate_hz) == std::end(kRates))
    throw std::runtime_error("not a rate this transmitter has");
  return *m;
}
int number_of(int rate_hz) { return rate_hz == 500 ? 4 : rate_hz == 333 ? 5 : rate_hz == 250 ? 6 : rate_hz == 150 ? 7 : rate_hz == 100 ? 8 : 9; } // ExpressLRS's, in sync packets
} // namespace

// So many packets of the first set in a row: there is no second one. (A weak link loses many. With 16 channels the next of the second set ends it)
constexpr unsigned kRow = 24, kRow16 = 12;
constexpr unsigned kFirst = 8, kBoth = 4; // so many packets before the first is handed on: only one set seen, or both

void Unpacker::sync(bool sixteen) {
  _told = sixteen != _sixteen ? _told + 1 : 0;
  if (!_sixteen && _row >= kRow) // it had 12 channels, and has 8 now
    _known &= ~(2u << 8), std::copy_n(crsf::at_rest().begin() + 9, 4, _ch.begin() + 9);
  if (_doubt)
    _row = 0;
  _doubt = _both = false;
}

bool Unpacker::full(const uint8_t *b, bool sixteen, Channels &out) {
  // Two times four channels of 10 bits, the whole of CRSF's 11 without the last bit; byte 0: 0x40 the second set, 0x80 AUX1
  if (sixteen != _sixteen) {
    if (_known && _told < 2) // (as ExpressLRS's receivers: another model's sync packets come before its sticks do)
      return false;
    forget(), _sixteen = sixteen;
  }
  const bool second = b[0] & 0x40, high1 = b[0] & 0x80;
  const size_t low = sixteen && second ? 8 : 0, high = sixteen ? low + 4 : second ? 9 : 5;
  int s[4], t[4];
  sticks_of(b, s), sticks_of(b + 5, t); // (bytes 1 to 5, and 6 to 10)
  // Has the radio been set to another number of channels? Read the old way, AUX2 would be AUX1, or channels 9 to 12 the sticks. With 16 AUX1 is there
  // twice, and must be the same; and the sets take turns, or there is but one.
  if (sixteen ? !second && (high1 ? t[0] < 496 : t[0] > 496) : second && !_both && _row >= kRow)
    _doubt = true;
  const bool alone = sixteen && !second && _row >= kRow16;
  _row = second ? 0 : _row + 1, _both |= second;
  if (_doubt || alone)
    return false;
  for (size_t i = 0; i < 4; i++)
    _ch[low + i] = static_cast<uint16_t>(s[i] << 1), _ch[high + i] = static_cast<uint16_t>(t[i] << 1);
  _ch[4] = high1 ? kHigh : kLow; // (with 16 channels its 10 bits are there too, but in one set only, and they could be AUX2's of 8 channels)
  _known |= second ? 2u << 8 : 1u << 8;
  _heard++;
  out = _ch;
  if (!sixteen && _known >> 8 != 3)
    out[12] = kMid; // (8 channels: there is none)
  // That there are only 8 no packet says: some are waited for, in case that there are 12 and the other set was lost. And with both sets known a few
  // as well: another model's sync packets can come before the last one's sticks have ended
  return _known >> 8 == 3 ? _heard >= kBoth : !sixteen && _heard >= kFirst;
}

int usual_ratio(int rate_hz) { return rate_hz > 250 ? 128 : rate_hz == 250 ? 64 : rate_hz >= 100 ? 32 : 16; }

bool link_of(const uint8_t *b, bool full, Both &out) {
  uint8_t z[kBytes];
  if (full)
    from_full(b, z), b = z; // (as one of 8 bytes has it)
  if ((b[0] & 3) != kTelemetry || (b[1] & 3) != 1)
    return false;
  out.dbm1 = -(b[2] & 127), out.antenna = b[2] >> 7, out.dbm2 = -(b[3] & 127), out.fits = b[3] >> 7, out.quality = b[4] & 127, out.snr = static_cast<int8_t>(b[5]) / 4;
  return true;
}

bool Pieces::take(const uint8_t *b, crsf::Frame &whole) {
  if ((b[0] & 3) != kTelemetry || (!_full && (b[1] & 3) != 2)) // (at the others an answer has the one or the other)
    return false;
  const int number = _full ? b[0] >> 3 : b[1] >> 2;
  const uint8_t *from = _full ? b + (b[0] & 4 ? 5 : 1) : b + 2, *to = _full ? b + 11 : b + 7;
  if (number == (_full ? 31 : 63)) {
    _turned = !_turned, _next = 1, _f.clear();
    return false;
  }
  // The same once more: it has not heard yet that this one has come. To turn the bit back now would confirm the next. (At the "Full" rates it can be
  // longer or shorter this time, and it goes on from there)
  if (number && number == _next - 1 && (number > 1 || std::equal(from, from + std::min<long>(to - from, static_cast<long>(_f.size())), _f.begin()))) {
    _f.resize(_last), _f.insert(_f.end(), from, to);
    return false;
  }
  if (number == 1 && _next > 1) // (it has begun anew, and what there is of the last one stays without its end)
    _next = 1, _f.clear();
  if (number ? number != _next : _next == 1)
    return false;
  _turned = !_turned, _next++;
  _last = _f.size(), _f.insert(_f.end(), from, to);
  if (number)
    return false;
  whole.swap(_f), _next = 1, _f.clear();
  return crsf::for_radio(whole);
}

Packer::Packer(const std::string &phrase, int rate_hz, int ratio) : _m(the_mode(rate_hz)), _ratio(ratio), _uid(uid_of_phrase(phrase)), _seed(link_seed(_uid)), _seq(hop_sequence(_uid)) {
  for (const uint8_t ch : _seq)
    if (!_los.count(ch))
      _los[ch] = static_cast<int>(_order.size()), _order.push_back(2398 + ch);
}

void Packer::packet(unsigned k, const Channels &c, uint8_t *b, Packet &p) {
  const unsigned hop = static_cast<unsigned>(_m.hop_every), n = k - _first, index = n / hop % kHopLength; // n: the link's own count
  const int ch = _seq[index];
  std::fill(b, b + _m.bytes, uint8_t{0});
  const auto four = [&](size_t first, uint8_t *to, auto &&ten) { // channels of 10 bits, the low bits first
    uint64_t w = 0;
    for (size_t i = 0; i < 4; i++)
      w |= static_cast<uint64_t>(ten(c[first + i])) << (10 * i);
    for (int j = 0; j < 5; j++)
      to[j] = static_cast<uint8_t>(w >> (8 * j));
  };
  const unsigned at = n % hop;
  const bool fresh = n < 400 * hop; // (the first five passes; number 0 itself can miss its time)
  if (ch == kSyncChannel && (fresh ? at == 1 || at == 2 : answer(k - at) ? at == 1 : at % 2 == 0)) {
    sync(b, static_cast<uint8_t>(index), n, _m.rate_hz);
  } else if (is_full(_m.rate_hz)) {
    const auto half = [](int v) { return std::clamp(v, 0, 2047) >> 1; };
    b[0] = static_cast<uint8_t>((c[4] > kMid) << 7 | _turned << 2);
    four(0, b + 1, half), four(5, b + 6, half);
  } else {
    four(0, b + 1, stick_to);
    const unsigned turn = n % 7;
    b[6] = static_cast<uint8_t>((c[4] > kMid) << 7 | _turned << 6 | turn << 3 | static_cast<unsigned>(turn == 6 ? to_n(c[11], 16) : to_3(c[5 + turn])));
  }
  words(b, ch, p);
}

// (7 bytes: the last switch mode bit is "hybrid"; at the "Full" rates 0, which is 8 channels)
void Packer::sync(uint8_t *b, uint8_t index, unsigned k, int rate_hz) const {
  int code = 0; // 1: one in 128 .. 7: one in 2
  for (int r = _ratio; r && r <= 128; r *= 2)
    code++;
  const uint8_t y[7] = {kSync, index, static_cast<uint8_t>(k), static_cast<uint8_t>(number_of(rate_hz) << 4 | code << 1 | !is_full(rate_hz)), _uid[3], _uid[4], _uid[5]};
  std::copy(y, y + 7, b);
}

void Packer::announce(unsigned k, int rate_hz, Packet &p) {
  uint8_t b[kFullBytes] = {0};
  sync(b, 0, k, the_mode(rate_hz).rate_hz);
  words(b, kSyncChannel, p);
}

void Packer::words(uint8_t *b, int ch, Packet &p) {
  if (_m.bytes == kFullBytes) { // (its CRC takes all 16 bits of the link's seed)
    const uint16_t c = crc16(b, kFullBytes - 2, static_cast<uint16_t>((_uid[4] << 8 | _uid[5]) ^ 3));
    b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
  } else {
    set_crc(b, _seed);
  }
  std::vector<int> sy;
  symbols_from_bytes(b, _m, sy);
  p.fill(0), p[0] = static_cast<uint32_t>(_los.at(ch));
  for (size_t i = 0; i < sy.size(); i++)
    p[1 + i / 4] |= static_cast<uint32_t>(sy[i]) << (8 * (i % 4));
}

Packer::Head Packer::head() const {
  Head h{};
  uint32_t *const p = &h[8];
  int n = 0;
  const auto put = [&](int val, unsigned fl) { p[n++] = static_cast<uint32_t>(val << (16 - _m.sf)) | fl << 16; };
  for (int i = 0; i < _m.preamble; i++)
    put(0, 0);
  put(8, 0), put(16, 0), put(0, 1), put(0, 1), put(1 << (_m.sf - 2), 3); // the sync word, and 2.25 down-chirps
  for (int i = 0; i < _m.fine_syms; i++)
    put(1, 0);
  if (mirrored())
    for (int i = 0; i < n; i++)
      p[i] ^= 1u << 16;
  // the frequency's jump at the border before each symbol, in chips: the PSM corrects the phase by it
  int last = 0;
  for (int i = 0; i < n; i++) {
    const int S = 1 << _m.sf, val = static_cast<int>((p[i] & 0xffff) >> (16 - _m.sf)), fl = static_cast<int>(p[i] >> 16), len = fl & 2 ? S / 4 : S, from = fl & 2 ? (val - S / 4 + S) % S : val;
    const int first = fl & 1 ? S - from : from;
    int end = from + len;
    if (end > S)
      end -= S;
    if (i)
      p[i] |= static_cast<uint32_t>(static_cast<uint16_t>((first - last) * 4)) << 16;
    last = fl & 1 ? S - end : end;
  }
  const uint32_t step = 65536u * 13 / 16 >> _m.sf; // of a microsecond, in 1 / 65536 of the band
  h[0] = static_cast<uint32_t>(n), h[1] = static_cast<uint32_t>(_m.payload_syms), h[2] = step | (65536 / step - 1) << 16, h[3] = static_cast<uint32_t>(_m.sf), h[4] = mirrored(), h[5] = static_cast<uint32_t>(last);
  return h;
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
