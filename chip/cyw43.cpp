// SPDX-License-Identifier: GPL-2.0-only
#include "cyw43.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>

#include <fcntl.h>
#include <unistd.h>

#include "cyw43_fw.h"
#include "cyw43_tx_fw.h"

namespace wsdr {
namespace {

// The chip's memory while it streams (firmware/stream.c)
constexpr uint32_t kPsm = 0x22000, kTune = 0x24000, kCtl = 0x25000, kFreq = kCtl + 0x100, kQ = kCtl + 0xe00, kLog = kCtl + 0xf00, kCode = 0x26000,
                   kHook = 0x27700, kMbox = 0x27800, kRing = 0x28000, kRingBytes = 0x40000;
// With answers
constexpr uint32_t kTones = 0x28000, kPicks = 0x30000, kHead = 0x32000, kAnswers = 0x33000, kAir = 0x37000, kSeqPsm = 0x3a000, kRing2 = 0x48000, kRing2Bytes = 0x20000;
enum : uint32_t { kWritten = kCtl + 4, kLate = kCtl + 8, kSeq = kCtl + 16, kDone = kCtl + 20, kHopFreq = kCtl + 24, kGain = kCtl + 48, kError = kCtl + 56,
                  kQueued = kCtl + 80, kAsked = kCtl + 96, kAnswered = kCtl + 100 };

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
} // namespace

Cyw43Rx::~Cyw43Rx() {
  try {
    stop();
  } catch (const std::exception &) {
  }
  shut();
}

void Cyw43Rx::shut() {
  if (_ring >= 0)
    ::close(_ring);
  _ring = -1;
}

void Cyw43Rx::start(const Cyw43Config &c, const Cyw43Answers *a) {
  if (c.centres_mhz.empty() || c.centres_mhz.size() > 80 || c.first < 0 || static_cast<size_t>(c.first) >= c.centres_mhz.size() || c.shift < 2 || c.shift > 5)
    throw std::runtime_error("Cyw43Config: 1 to 80 centres, first one of them, shift 2 to 5");
  for (const int f : c.centres_mhz)
    if (f < 2400 || f > 2480)
      throw std::runtime_error("Cyw43Config: a centre outside 2400 to 2480 MHz");
  if (a && (a->los_mhz.empty() || a->los_mhz.size() > 80 || a->tones.size() != 8192 || a->picks.size() != 4992 || c.count || c.shift != 4 ||
            (a->stages != 1 && a->stages != 2 && a->stages != 4 && a->stages != 8) || *std::min_element(a->los_mhz.begin(), a->los_mhz.end()) < 2398 ||
            *std::max_element(a->los_mhz.begin(), a->los_mhz.end()) > 2480))
    throw std::runtime_error("Cyw43Answers: not a transmitter's");
  stop(), shut();
  for (int n = 0;; n++) {
    try {
      open();
      _ring = ::open((_dir + "/wsdr_ring").c_str(), O_RDWR | O_CLOEXEC);
      if (_ring < 0)
        throw std::runtime_error(_dir + ": " + std::strerror(errno));
      begin(c, a);
      return;
    } catch (const std::exception &) {
      if (n == 3)
        throw;
      shut(), reset();
    }
  }
}

void Cyw43Rx::begin(const Cyw43Config &c, const Cyw43Answers *a) {
  namespace fw = cyw43_fw;
  // The hook in place of the pointer. Is it there, a stream has run since the firmware was loaded: load it anew
  if (const uint32_t p = get(kIoctlAt); p != kIoctl)
    throw std::runtime_error(p == (kHook | 1) ? "the chip has streamed since its last start" : "another firmware than 7.95.75 is loaded");
  const uint32_t none[8] = {0};
  put(kMbox, none, sizeof none);
  put(kHook, fw::hook, sizeof fw::hook);
  put(kCode, fw::stream, sizeof fw::stream);
  size_t psm = 0;
  const auto program = [&](const auto &w) { put(kPsm, w, sizeof w), psm = sizeof w; };
  a ? program(cyw43_tx_fw::ddc) : c.count ? program(fw::count) : c.shift == 2 ? program(fw::ddc2) : c.shift == 3 ? program(fw::ddc3) : c.shift == 4 ? program(fw::ddc4) : program(fw::ddc5);

  const auto first = tune(c.centres_mhz[static_cast<size_t>(c.first)] - 5);
  put(kTune, first.data(), sizeof first);
  std::vector<uint16_t> hops;
  for (const int f : c.centres_mhz) {
    const auto v = tune(f - 5);
    for (const size_t i : {29u, 26u, 27u, 30u, 15u, 18u, 19u}) // radio 0x3c, 0x45, 0x46, 0x86, 0x55, 0x4e, 0x4f: all that differ
      hops.push_back(v[i]);
    hops.push_back(0);
    hops.insert(hops.end(), v.begin() + 32, v.begin() + 42);
    hops.insert(hops.end(), 2, 0);
  }
  uint32_t ctl[64] = {0};
  ctl[6] = static_cast<uint32_t>(c.first);
  ctl[9] = 8; // capture source: 20 MS/s
  ctl[12] = gain_word(c.gain);
  ctl[15] = static_cast<uint32_t>(psm);
  if (a) {
    ctl[10] = 1;
    ctl[28] = kDelay, ctl[29] = stages_word(a->stages), ctl[30] = kDigital, ctl[31] = a->dry;
    ctl[32] = kCarrier, ctl[33] = kIq, ctl[34] = cyw43_tx_fw::seq_bytes, ctl[35] = static_cast<uint32_t>(kTurn * kFs / 2);
    ctl[36] = static_cast<uint32_t>(a->hot);
    std::vector<uint16_t> air;
    for (const int f : a->los_mhz) {
      const auto v = tune(f);
      air.insert(air.end(), v.begin(), v.end());
    }
    put(kAir, air.data(), 2 * air.size());
    put(kSeqPsm, cyw43_tx_fw::seq, sizeof cyw43_tx_fw::seq);
    put(kTones, a->tones.data(), 4 * a->tones.size());
    put(kPicks, a->picks.data(), a->picks.size());
  }
  put(kCtl, ctl, sizeof ctl);
  put(kFreq, hops.data(), 2 * hops.size());
  const uint32_t empty[128] = {0};
  put(kQ, empty, sizeof empty);

  ops({{kWrite32, kMbox + 4, kCode | 1}, {kWrite32, kIoctlAt, kHook | 1}, {kWrite32, kMbox, kMagic}});
  // Any request to the firmware runs it. The request itself is never answered: the driver gives up on it after 2.5 s
  for (double t = now_s(), asked = 0; !get(kWritten);) {
    if (now_s() - t > 1.5)
      throw std::runtime_error("the program on the chip did not start");
    if (get(kError))
      throw std::runtime_error("the filter program did not load");
    if (now_s() - asked > 0.5)
      poke(), asked = now_s();
  }
  const uint32_t ring[3] = {a ? kRing2 : kRing, a ? kRing2Bytes : kRingBytes, kWritten};
  if (::write(_ring, ring, sizeof ring) != sizeof ring)
    throw std::runtime_error(std::string("wsdr_ring: ") + std::strerror(errno));
  _put = _seq = _asked = 0, _answers = a != nullptr, _entries = c.centres_mhz.size(), _running = true;
  _last = now_s();
}

size_t Cyw43Rx::read(int8_t *iq, size_t n) {
  const ssize_t r = ::read(_ring, iq, n);
  if (r < 0)
    throw std::runtime_error(errno == EPIPE ? _answers ? "samples were lost: not read within 13 ms" : "samples were lost: not read within 26 ms" : std::string("wsdr_ring: ") + std::strerror(errno));
  if (r > 0) {
    _last = now_s();
  } else {
    if (const uint32_t e = get(kError))
      throw std::runtime_error("the program on the chip stopped, error " + std::to_string(e));
    if (now_s() - _last > 0.5)
      throw std::runtime_error("the chip sends no more samples");
  }
  return static_cast<size_t>(r);
}

void Cyw43Rx::stop() {
  if (!_running)
    return;
  _running = false;
  ops({{kWrite32, kCtl, 1}});
  sleep_ms(20);
}

bool Cyw43Rx::hop_at(uint64_t sample, int entry) {
  if (entry < 0 || static_cast<size_t>(entry) >= _entries)
    throw std::runtime_error("hop_at: no such centre");
  if (_put - get(kCtl + 88) >= kQueue)
    return false;
  const uint32_t at = kQ + 8 * (_put & 31);
  _put++;
  ops({{kWrite32, at, static_cast<uint32_t>(sample / 2)}, {kWrite32, at + 4, static_cast<uint32_t>(entry)}, {kWrite32, kQueued, _put}});
  return true;
}

void Cyw43Rx::hop_now(int entry) {
  if (entry < 0 || static_cast<size_t>(entry) >= _entries)
    throw std::runtime_error("hop_now: no such centre");
  ops({{kWrite32, kHopFreq, static_cast<uint32_t>(entry)}, {kWrite32, kSeq, ++_seq}});
  for (const double t = now_s(); get(kDone) != _seq;)
    if (now_s() - t > 0.5)
      throw std::runtime_error("the chip does not hop");
}

bool Cyw43Rx::answer_at(uint64_t sample, const Cyw43TxPacket &p) {
  if (!_answers)
    throw std::runtime_error("answer_at: not started for it");
  if (_asked - get(kAnswered) >= 8)
    return false;
  uint32_t w[1 + p.size()] = {static_cast<uint32_t>(sample / 2)};
  std::copy(p.begin(), p.end(), w + 1);
  std::vector<Op> o;
  block(o, kAnswers + 64 * (_asked & 7), w, sizeof w);
  o.push_back({kWrite32, kAsked, ++_asked});
  ops(o);
  return true;
}

void Cyw43Rx::answer_again(unsigned n, const Cyw43TxPacket &p) {
  std::vector<Op> o;
  block(o, kAnswers + 64 * ((n - 1) & 7) + 8, p.data() + 1, 4 * (p.size() - 1));
  ops(o);
}

void Cyw43Rx::answers_head(const Cyw43TxHead &h) { put(kHead, h.data(), sizeof h); }

void Cyw43Rx::set_gain(int gain) { ops({{kWrite32, kGain, gain_word(gain)}}); }

uint64_t Cyw43Rx::position() { return get(kWritten) / 2; } // (32 bits of bytes: it wraps after 7 minutes)

Cyw43Rx::Hopped Cyw43Rx::hopped(unsigned k) {
  uint32_t v[2];
  ops({{kRead32, kLog + 8 * (k & 31), 1}, {kRead32, kLog + 8 * (k & 31) + 4, 1}}, v, 2);
  return {2ull * v[0], (v[1] & 0xffff) / kMhz};
}

Cyw43Rx::Stats Cyw43Rx::stats() {
  std::vector<Op> o;
  for (const uint32_t i : {2u, 3u, 8u, 14u, 16u, 22u, 26u, 27u, 37u, 39u, 40u, 41u, 42u, 43u})
    o.push_back({kRead32, kCtl + 4 * i, 1});
  uint32_t v[14];
  ops(o, v, 14);
  Stats s;
  s.move_late = v[0], s.move_behind = v[1], s.hop_us = v[2] / kMhz, s.error = v[3], s.chip_behind = v[4] & 0xffff, s.chip_late = v[4] >> 16, s.hops = v[5];
  if (_answers)
    s.sent = v[6], s.left = v[7], s.temp = static_cast<int>(v[8]), s.failed = v[9] || v[13], s.ready_us = v[10] / kMhz, s.back_us = v[11] / kMhz, s.spare_us = v[12] / kMhz;
  return s;
}

} // namespace wsdr
