// SPDX-License-Identifier: GPL-2.0-only
#include "cyw43_tx.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <thread>

#include <cerrno>
#include <cstring>
#include <unistd.h>

#include "cyw43_fw.h"
#include "cyw43_tx_fw.h"

namespace wsdr {
namespace {
// The chip's memory while it sends (tx/tx.c)
constexpr uint32_t kPsm = 0x22000, kCtl = 0x25000, kCode = 0x26000, kHook = 0x27700, kMbox = 0x27800, kLib = 0x28000, kPick = 0x30000, kPkt = 0x23000, kHead = 0x32000, kFreq = 0x37000, kDdc = 0x3b000, kHeard = 0x40000, kHeardBytes = 0x20000;
constexpr uint32_t kMacReset = 0x18101800; // bit 0: the MAC is in reset, which the firmware does to it after some seconds without work
constexpr double kMhz = 163.2;
// What cancels the carrier's rest and the image best on the one board measured; the same all over the band
constexpr int kCarrierI = -8, kCarrierQ = 70, kIqA = 14, kIqB = 6;
constexpr uint32_t kNone = 0xffffffff; // a packet that the chip leaves out
constexpr uint32_t place(unsigned k) { return kPkt + 64 * (k % Cyw43Tx::kRing); }
constexpr uint32_t kNewest = 64 * Cyw43Tx::kRing; // from a packet's place to its newest version's
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
} // namespace

Cyw43Tx::~Cyw43Tx() {
  try {
    if (_running)
      stop();
  } catch (const std::exception &) {
  }
  if (_ring >= 0)
    ::close(_ring);
}

bool Cyw43Tx::start(const Cyw43TxConfig &c, const std::vector<Cyw43TxPacket> &first) {
  if (c.los_mhz.empty() || c.los_mhz.size() > 80 || c.tones.size() != 8192 || c.picks.size() != 4992 || first.empty() || first.size() > kRing || c.head[0] > 32 || c.head[1] > 44 ||
      (c.stages != 1 && c.stages != 2 && c.stages != 4 && c.stages != 8))
    throw std::runtime_error("Cyw43TxConfig: not a transmitter's");
  for (const int f : c.los_mhz)
    if (f < 2398 || f > 2480)
      throw std::runtime_error("Cyw43TxConfig: a frequency outside 2398 to 2480 MHz");
  if (_running)
    stop();
  for (int n = 0;; n++) {
    try {
      if (_ops < 0)
        open();
      const uint32_t p = get(kIoctlAt);
      if (c.go_on && !c.go_on())
        return false;
      // (the MAC can fall asleep between this look and the start: then the start fails, and it is tried anew)
      if (p == kIoctl && !(get(kMacReset) & 1) && begin(c, first))
        return true;
      if (c.go_on && !c.go_on())
        return false;
      if (n == 3)
        throw std::runtime_error(p == kIoctl ? "the program on the chip does not start" : "another firmware than 7.95.75 is loaded"); // (anything can be there after a run)
      reset(), open();
      for (const double t = now(); (get(kMacReset) & 1) && now() - t < 1.5;)
        sleep_ms(50);
    } catch (const std::exception &) { // (the chip can go away in the middle of it: cyw43_chip.h)
      _running = false, close();
      if (n == 3)
        throw;
    }
  }
}

// False: it has not started, and must not any more: only a reset may follow
bool Cyw43Tx::begin(const Cyw43TxConfig &c, const std::vector<Cyw43TxPacket> &first) {
  namespace fw = cyw43_tx_fw;
  std::vector<uint16_t> freq;
  for (const int f : c.los_mhz) {
    const auto v = tune(f);
    freq.insert(freq.end(), v.begin(), v.end());
  }
  const uint32_t none[8] = {0};
  put(kMbox, none, sizeof none);
  put(kHook, cyw43_fw::hook, sizeof cyw43_fw::hook);
  put(kCode, fw::tx, sizeof fw::tx);
  put(kPsm, fw::seq, sizeof fw::seq);
  put(kFreq, freq.data(), 2 * freq.size());
  if (!c.listen_mhz.empty()) {
    freq.clear();
    for (const int f : c.listen_mhz) {
      const auto v = tune(f - 5);
      freq.insert(freq.end(), v.begin(), v.end());
    }
    put(kFreq + 96 * 80, freq.data(), 2 * freq.size());
    put(kDdc, fw::ddc, sizeof fw::ddc);
  }
  put(kLib, c.tones.data(), 4 * c.tones.size());
  put(kPick, c.picks.data(), c.picks.size());
  uint32_t ctl[48] = {0};
  ctl[1] = fw::seq_bytes, ctl[2] = 62, ctl[3] = static_cast<uint32_t>(std::lround(c.slot_us * kMhz)), ctl[4] = 22;
  ctl[6] = (((1u << c.stages) - 1) << 8 | 0x0F) << 16 | 0x7F18;
  ctl[15] = c.dry, ctl[16] = static_cast<uint32_t>(c.hot);
  ctl[25] = 1u << 31 | (kCarrierI & 255) << 8 | (kCarrierQ & 255);
  ctl[26] = 1u << 31 | (kIqA & 1023) | (kIqB & 1023) << 16;
  ctl[29] = static_cast<uint32_t>(first.size());
  _listen_bytes = static_cast<size_t>(c.listen_us * 10 / 256 * 256);
  ctl[41] = static_cast<uint32_t>(_listen_bytes / 4), ctl[47] = static_cast<uint32_t>((_listen_bytes + kBlock - 1) / kBlock * kBlock), ctl[42] = gain_word(c.gain), ctl[43] = fw::ddc_bytes;
  put(kHead, c.head.data(), sizeof c.head);
  for (unsigned k = 0; k < kRing; k++)
    k < first.size() ? put(place(k), first[k].data(), sizeof first[k]) : put(place(k), &kNone, sizeof kNone);
  _slot = c.slot_us * 1e-6, _words = 1 + (c.head[1] + 3) / 4, _timed = false, _early = kEarly, _handed.clear(), _past = _missed = 0, _seen_at = 0;
  put(kCtl, ctl, sizeof ctl);
  if (c.go_on && !c.go_on())
    return false;
  _running = true, _count = ctl[29];
  ops({{kWrite32, kIoctlAt, kHook | 1}, {kWrite32, kMbox + 4, kCode | 1}, {kWrite32, kMbox, kMagic}});
  poke();
  for (double t = now(), asked = t; !get(kCtl + 4 * 33) && !get(kMbox + 28); sleep_ms(2)) {
    if (now() - t > 1.5) {
      _running = false;
      ops({{kWrite32, kCtl + 4 * 31, 1}, {kWrite32, kMbox, 0}});
      return false;
    }
    if (now() - asked > 0.5)
      poke(), asked = now();
  }
  return true;
}

Cyw43Tx::Status Cyw43Tx::status() {
  uint32_t v[4], w;
  const double asked = now();
  ops({{kRead32, kCtl + 4 * 33, 1}, {kRead32, kMbox + 28, 1}, {kRead32, kCtl + 4 * 17, 1}, {kRead32, kCtl + 4 * 36, 1}}, v, 4);
  const double a = now();
  ops({{kRead32, kCtl + 4 * 35, 1}}, &w, 1);
  const double b = now();
  int past = 0;
  for (; !_handed.empty() && due(_handed.front()) < asked; past++) // (their time has come: they went out, or what was in store)
    _handed.pop_front();
  _past += past;
  if (const int missed = _past - static_cast<int>(v[3]); missed > _missed)
    _missed = missed, _early = std::min({_early + 0.2e-3, 3e-3, 0.4 * _slot});
  else if (past)
    _early = std::max(kEarly, _early - 2e-6 * past);
  if (v[0] != _slot_seen || _seen_at == 0 || v[1])
    _slot_seen = v[0], _seen_at = b;
  else if (b - _seen_at > 0.5)
    throw std::runtime_error("the program on the chip stands still");
  if (w && !v[1]) { // the slot's last 8 bits, and the cycles / 16 until its packet
    const unsigned k = v[0] + static_cast<unsigned>(static_cast<int8_t>((w >> 24) - v[0]));
    const double left = static_cast<int32_t>(w << 8) / 256 * 16 / (kMhz * 1e6) - k * _slot;
    // It was read at some time from a to b, so slot 0 began within these; what is known already is moved no further than that asks for
    _t0 = _timed ? std::clamp(_t0, a + left, b + left) : (a + b) / 2 + left, _timed = true;
  }
  return {v[0], v[1] != 0, static_cast<int>(v[2])};
}

void Cyw43Tx::packet(unsigned k, const Cyw43TxPacket &p) {
  // The count covers the numbers left out as well, and their places still hold older packets.
  std::vector<Op> o;
  for (unsigned i = k - std::min(k - std::min(k, _count), static_cast<unsigned>(kRing - 1)); i < k; i++)
    o.push_back({kWrite32, place(i), kNone});
  block(o, place(k), p.data(), 4 * _words);
  if (k >= _count)
    o.push_back({kWrite32, kCtl + 4 * 29, _count = k + 1});
  ops(o);
}

void Cyw43Tx::packets(unsigned k, const std::vector<Cyw43TxPacket> &p) {
  if (p.empty())
    return;
  const unsigned end = k + static_cast<unsigned>(p.size());
  std::vector<Op> o;
  for (unsigned i = std::max(std::min(k, _count), k - std::min(k, static_cast<unsigned>(kRing) - 1)); i < k; i++) // (as in packet())
    o.push_back({kWrite32, place(i), kNone});
  for (unsigned i = k; i < end;) { // (their places lie in a row, up to the last one)
    const unsigned n = std::min(end - i, kRing - i % kRing);
    std::vector<uint32_t> w(16 * n);
    for (unsigned j = 0; j < n; j++)
      std::copy_n(p[i - k + j].begin(), _words, &w[16 * j]);
    block(o, place(i), w.data(), 4 * w.size()), i += n;
  }
  if (end > _count)
    o.push_back({kWrite32, kCtl + 4 * 29, _count = end});
  ops(o);
}

void Cyw43Tx::change(const Cyw43TxHead &head, int slot_us) {
  // (the chip reads both only for a packet and at a slot's end: with none there they can be written)
  for (Status st = status(); st.ended || st.slot < _count; sleep_ms(1), st = status()) // (never too long: status() throws)
    if (st.ended)
      return;
  std::vector<Op> o;
  block(o, kHead, head.data(), sizeof head);
  o.push_back({kWrite32, kCtl + 4 * 3, static_cast<uint32_t>(std::lround(slot_us * kMhz))});
  ops(o);
  _slot = slot_us * 1e-6, _words = 1 + (head[1] + 3) / 4, _timed = false, _past += static_cast<int>(_handed.size()), _handed.clear();
  for (int i = 0; !_timed; i++) { // (by tries, not by time: this program can be held up here too, and what it knows of the time is the old rate's)
    if (status().ended)
      return;
    if (i > 2000)
      throw std::runtime_error("the program on the chip does not say what time it is");
  }
}

void Cyw43Tx::none_after(unsigned k) {
  if (_count > k + 1)
    ops({{kWrite32, kCtl + 4 * 29, _count = k + 1}});
}

void Cyw43Tx::newest(unsigned k, const Cyw43TxPacket &p, bool alone) {
  std::vector<Op> o;
  if (alone && _count > k + 1)
    o.push_back({kWrite32, kCtl + 4 * 29, _count = k + 1});
  block(o, place(k) + kNewest, p.data(), 4 * _words);
  o.push_back({kWrite32, kCtl + 4 * 5, k + 1}), _handed.push_back(k);
  ops(o);
}

void Cyw43Tx::set_gain(int gain) { ops({{kWrite32, kCtl + 4 * 42, gain_word(gain)}}); }

Cyw43TxPacket Cyw43Tx::listen(int place_of) { return {0x80000000u | static_cast<uint32_t>(place_of)}; }

size_t Cyw43Tx::heard(int8_t *iq, size_t n) {
  if (_ring < 0)
    _ring = open_ring(kHeard, kHeardBytes, kCtl + 4 * 40);
  const ssize_t r = ::read(_ring, iq, n);
  if (r < 0 && errno == EAGAIN)
    return 0;
  if (r < 0)
    throw std::runtime_error(std::string("wsdr_ring: ") + std::strerror(errno));
  return static_cast<size_t>(r);
}

Cyw43Tx::Report Cyw43Tx::stop() {
  _running = false;
  ops({{kWrite32, kCtl + 4 * 31, 1}});
  for (const double t = now(); !get(kMbox + 28); sleep_ms(10))
    if (now() - t > 1.5) {
      ops({{kWrite16, 0x18001492, 0}}); // the player off by hand; the chip's own watchdog does the rest
      throw std::runtime_error("the program on the chip does not end");
    }
  uint32_t v[48];
  std::vector<Op> o;
  for (uint32_t i = 0; i < 48; i++)
    o.push_back({kRead32, kCtl + 4 * i, 1});
  ops(o, v, 48);
  Report r;
  r.status = v[7], r.sent = v[8], r.faults = v[9] + v[11] + v[21], r.deaf = v[44], r.untuned = v[28], r.late = v[30], r.empty = v[32], r.slots = v[33];
  r.hear_us = v[45] / kMhz, r.back_us = v[46] / kMhz;
  r.newest = v[36], r.tune_us = v[37] / kMhz, r.make_us = v[38] / kMhz, r.off_us = v[39] / kMhz, r.on_us = v[27] / kMhz;
  r.spare_ms = v[34] / kMhz / 1000, r.temp_most = static_cast<int>(v[18]), r.temp_before = static_cast<int>(v[19]);
  r.why = r.status == 4 ? Report::Told : r.status == 0x400 ? Report::NoHost : r.status != 0x500 ? Report::Other : v[17] == 999 ? Report::NoSensor : Report::Hot;
  return r;
}

} // namespace wsdr
