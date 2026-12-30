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

uint16_t link_seed(const Uid &u, int ota) { return seed16(u, ota) & 0x3FFF; }

bool Unpacker::packet(const uint8_t *b, uint8_t nonce, int ratio, uint16_t seed, Channels &out, bool hybrid) {
  if (_ota == 4 && hybrid != _hybrid) // (what is known of the switches was read the other way)
    forget(), _hybrid = hybrid;
  const bool turns = (b[6] >> 7) != (_ch[4] == kHigh);
  if (turns && !_turning) {
    std::copy_n(b, kBytes, _held.begin()), _held_nonce = nonce, _turning = true;
    return false;
  }
  if (turns) // (it was true: its switch counts too)
    take(_held.data(), _held_nonce, ratio, seed, out);
  _turning = false;
  return take(b, nonce, ratio, seed, out);
}

bool Unpacker::take(const uint8_t *b, uint8_t nonce, int ratio, uint16_t seed, Channels &out) {
  int s[4];
  sticks_of(b, s);
  for (size_t i = 0; i < 4; i++)
    _ch[i] = stick_from(s[i]);
  _ch[4] = b[6] & 0x80 ? kHigh : kLow;
  if (_ota == 4)
    _ch[13] = _ch[4];
  // Only with "wide" switches does a stick packet's CRC take in its place in the hop: its seed is not the link's then. (Version 3)
  if (_ota == 4 ? !_hybrid : seed_of(b) != seed) {
    const unsigned k = ((nonce & 7u) + (nonce >> 3 & 1u)) % 8; // which switch, by the packet counter; 7: the transmitter's power
    if (k < 7) {
      const bool six = _ota == 4 || (ratio > 1 && ratio < 8); // (the seventh bit is telemetry's)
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
  if (_ota == 4 && (sixteen || b[0] & 0x40)) // (AUX1 or the sticks are not in every packet then, and only every other packet is sure)
    return false;
  if (sixteen != _sixteen) {
    if (_known && _told < 2) // (as ExpressLRS's receivers: another model's sync packets come before its sticks do)
      return false;
    forget(), _sixteen = sixteen;
  }
  // Does it say something else of AUX1? In version 4 that has 10 bits, and nobody knows from where on the flight controller arms: an eighth of the way is far (from the middle that ends some 0.1 ms above it)
  const auto aux1 = [](const uint8_t *p) { int t[4]; return sticks_of(p + 5, t), t[0] << 1; };
  const auto differs = [&](const uint8_t *p, bool armed, int at) { return (p[0] >> 7) != armed || (_ota == 4 && std::abs(aux1(p) - at) > (kHigh - kLow) / 8); };
  if (differs(b, _ch[_ota == 4 ? 13 : 4] == kHigh, _ch[4])) {
    if (!_turning || differs(b, _held[0] >> 7, aux1(_held.data()))) {
      std::copy_n(b, kFullBytes, _held.begin()), _turning = true;
      return false;
    }
    take_full(_held.data(), out); // (it was true)
  }
  _turning = false;
  return take_full(b, out);
}

bool Unpacker::take_full(const uint8_t *b, Channels &out) {
  // Two times four channels of 10 bits, the whole of CRSF's 11 without the last bit; byte 0: 0x40 the second set, 0x80 AUX1; in version 4 "armed", and AUX1 is
  // the first of the other four
  const bool sixteen = _sixteen, second = b[0] & 0x40, high1 = b[0] & 0x80;
  const size_t low = sixteen && second ? 8 : 0, high = sixteen ? low + 4 : (second ? 9 : 5) - (_ota == 4);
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
  if (_ota == 3)
    _ch[4] = high1 ? kHigh : kLow; // (with 16 channels its 10 bits are there too, but in one set only, and they could be AUX2's of 8 channels)
  else
    _ch[13] = high1 ? kHigh : kLow;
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

bool link_of(const uint8_t *b, bool full, Both &out, int ota) {
  uint8_t z[kBytes];
  if (ota == 4) {
    if ((b[0] & 3) != 0)
      return false;
    if (full)
      std::copy(b + 1, b + 5, z + 2), b = z;
  } else {
    if (full)
      from_full(b, z), b = z; // (as one of 8 bytes has it)
    if ((b[0] & 3) != kTelemetry || (b[1] & 3) != 1)
      return false;
  }
  out.dbm1 = -(b[2] & 127), out.antenna = b[2] >> 7, out.dbm2 = -(b[3] & 127), out.fits = b[3] >> 7, out.quality = b[4] & 127, out.snr = static_cast<int8_t>(b[5]) / 4;
  return true;
}

// Version 4's answers: type 0, how it hears us and what room is left for a piece, or 1, a piece alone; each has the piece's number and the bit for the radio's own
bool Pieces::take(const uint8_t *b, crsf::Frame &whole) {
  const int kind = b[0] & 3;
  bool all = false;
  if (_ota == 4) {
    if (kind > 1)
      return false;
    all = _full ? piece(b[0] >> 3, 31, b + (kind ? 1 : 5), b + 11) : piece(b[1] & 127, 127, b + (kind ? 2 : 6), b + 7);
  } else {
    if (kind != kTelemetry || (!_full && (b[1] & 3) != 2)) // (at the others an answer has the one or the other)
      return false;
    all = _full ? piece(b[0] >> 3, 31, b + (b[0] & 4 ? 5 : 1), b + 11) : piece(b[1] >> 2, 63, b + 2, b + 7);
  }
  if (!all)
    return false;
  whole.swap(_f), _f.clear();
  return crsf::for_radio(whole);
}

void Pieces::take_data(const uint8_t *b) {
  constexpr int kAnew = 14; // (the most pieces a radio's frame can have, and one: whatever the packets' size)
  if ((b[0] & 3) == kData && (_full ? piece(b[0] >> (_ota == 4 ? 3 : 2) & 31, kAnew, b + 1, b + 11) : piece(b[1] & 127, kAnew, b + 2, b + 7)))
    _f.clear();
}

bool Pieces::piece(int number, int most, const uint8_t *from, const uint8_t *to) {
  if (number == most) {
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
  _next = 1;
  return true;
}

void Teller::give(const crsf::Frame &f) {
  if (f.size() < 4 || f.size() > 64)
    return;
  const auto same = std::find_if(_frames.begin() + (!_frames.empty() && (_said || _number > 1)), _frames.end(), [&](const crsf::Frame &o) { return o[2] == f[2]; });
  if (same != _frames.end())
    *same = f;
  else if (_frames.size() < 12)
    _frames.push_back(f);
}

int Teller::say(uint64_t at, uint8_t *to, size_t room) {
  const crsf::Frame &f = _frames.front();
  if (_again && ++_tries > 20) // (the radio may have begun anew, and waits for a number 1)
    begin();
  if (!_said)
    _wait = !_bit;
  _size = std::min(room, f.size() - std::min(_from, f.size())), _said = at, _again = false;
  std::copy_n(f.begin() + static_cast<long>(std::min(_from, f.size())), _size, to);
  return _number > 1 && _from + _size >= f.size() ? 0 : _number; // (a frame of one piece only: an empty one follows it, with number 0)
}

void Teller::heard(uint64_t at, bool bit) {
  _bit = bit;
  if (!_said || at <= _said)
    return;
  if (bit != _wait)
    return void(_again = true);
  const bool end = _number > 1 && _from + _size >= _frames.front().size();
  _from += _size, _number++, _tries = 0, _said = 0, _again = false;
  if (end)
    _frames.pop_front(), begin();
}

void Answerer::rate(int rate_hz) {
  _pack = std::make_unique<Packer>(_phrase, rate_hz, 0, _ota), _data = std::make_unique<Pieces>(is_full(rate_hz), _ota);
  _teller.forget(), _told = _confirmed = false;
}

void Answerer::heard(uint64_t at, const uint8_t *b, uint8_t nonce, int ratio, bool wide) {
  const bool full = is_full(_pack->mode().rate_hz);
  _data->take_data(b);
  if ((b[0] & 3) != kSticks)
    return;
  // Where the bit is: in version 3 with "wide" switches in every packet only when one in less than 8 is telemetry, else in the one that has the radio's power
  if (full)
    _teller.heard(at, b[0] >> 2 & 1);
  else if (_ota == 4 || !wide || (ratio > 1 && ratio < 8) || ((nonce & 7u) + (nonce >> 3 & 1u)) % 8 == 7)
    _teller.heard(at, b[6] >> 6 & 1);
}

// At the "Full" rates, and in version 4, each answer has a piece's number. 0 would be the last one's, and the radio's frame would end there: one that never comes is passed over.
// (A frame has 11 pieces at most at the "Full" rates; in version 4's small packets, with a byte in some, it can have more than 30)
constexpr int kNoPiece = 30, kNoPiece4 = 126;

void Answerer::answer(uint64_t at, int channel, uint8_t nonce, const How &how, uint8_t *b, Packer::Packet &p) {
  const bool full = is_full(_pack->mode().rate_hz), v4 = _ota == 4, more = _teller.wants(at);
  std::fill(b, b + _pack->mode().bytes, uint8_t{0});
  // By turns; but that a piece of the radio's has come it is told at once: it goes on only then, and until then every second packet is that piece and no sticks.
  // (Version 4 says it in each answer)
  const bool link = !more || !_told || (!v4 && _data->turned() != _confirmed);
  if (link) {
    // Never near 0: from -5 dBm on some radios turn their power down. What the level is over the noise (-108 dBm in this band, with a usual receiver) stands for the SNR
    const int level = std::clamp(-how.dbm, 10, 127), snr = std::clamp(how.dbm + 108, -20, 12);
    const uint8_t s[4] = {static_cast<uint8_t>(level), static_cast<uint8_t>(level | 0x80), static_cast<uint8_t>(std::clamp(how.quality, 0, 100) | (!v4 && _data->turned()) << 7), static_cast<uint8_t>(4 * snr)};
    std::copy(s, s + 4, b + (full ? 1 : 2)), _confirmed = _data->turned();
  }
  const auto piece = [&](int from, int room) { return more ? _teller.say(at, b + from, static_cast<size_t>(room)) : full ? kNoPiece : kNoPiece4; };
  if (full)
    b[0] = static_cast<uint8_t>((v4 ? static_cast<int>(!link) | _data->turned() << 2 : kTelemetry | link << 2) | (link ? piece(5, 6) : piece(1, 10)) << 3);
  else if (v4)
    b[0] = !link, b[1] = static_cast<uint8_t>((link ? piece(6, 1) : piece(2, 5)) | _data->turned() << 7);
  else
    b[0] = kTelemetry, b[1] = static_cast<uint8_t>(link ? 1 : 2 | piece(2, 5) << 2);
  _told = link;
  _pack->answer(b, channel, nonce, p);
}

Packer::Packer(const std::string &phrase, int rate_hz, int ratio, int ota) : _m(the_mode(rate_hz)), _ratio(ratio), _ota(ota), _uid(uid_of_phrase(phrase)), _seed(seed16(_uid, ota)), _seq(hop_sequence(_uid, ota)) {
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
  if (ch == sync_channel(_ota) && (fresh ? at == 1 || at == 2 : answer(k - at) ? at == 1 : at % 2 == 0)) {
    sync(b, static_cast<uint8_t>(index), n, _m.rate_hz);
  } else if (is_full(_m.rate_hz)) {
    const auto half = [](int v) { return std::clamp(v, 0, 2047) >> 1; };
    b[0] = static_cast<uint8_t>((c[4] > kMid) << 7 | _turned << 2);
    four(0, b + 1, half), four(_ota == 4 ? 4 : 5, b + 6, half); // (version 4: the bit is "armed", and AUX1 the first of the other four)
  } else {
    four(0, b + 1, stick_to);
    const unsigned turn = n % 7;
    b[6] = static_cast<uint8_t>((c[4] > kMid) << 7 | _turned << 6 | turn << 3 | static_cast<unsigned>(turn == 6 ? to_n(c[11], 16) : to_3(c[5 + turn])));
  }
  words(b, ch, n, p);
}

// (7 bytes: the last switch mode bit is "hybrid"; at the "Full" rates 0, which is 8 channels)
void Packer::sync(uint8_t *b, uint8_t index, unsigned k, int rate_hz) const {
  int code = 0; // 1: one in 128 .. 7: one in 2
  for (int r = _ratio; r && r <= 128; r *= 2)
    code++;
  const int how = code << 1 | !is_full(rate_hz);
  const bool v4 = _ota == 4;
  const uint8_t y[7] = {kSync, index, static_cast<uint8_t>(k), static_cast<uint8_t>(v4 ? rate_number4(rate_hz) : number_of(rate_hz) << 4 | how), v4 ? static_cast<uint8_t>(how) : _uid[3], _uid[4], _uid[5]};
  std::copy(y, y + 7, b);
}

void Packer::announce(unsigned k, int rate_hz, Packet &p) {
  uint8_t b[kFullBytes] = {0};
  sync(b, 0, k, the_mode(rate_hz).rate_hz);
  words(b, sync_channel(_ota), k, p);
}

void Packer::words(uint8_t *b, int ch, unsigned count, Packet &p) {
  const uint16_t seed = _seed ^ (_ota == 4 && (b[0] & 3) != kSync ? count & 255 : 0);
  if (_m.bytes == kFullBytes) { // (its CRC takes all 16 bits of the link's seed)
    const uint16_t c = crc16(b, kFullBytes - 2, seed);
    b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
  } else {
    set_crc(b, seed);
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
