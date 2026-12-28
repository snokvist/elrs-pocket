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

namespace wsdr {
namespace {

// The chip's memory while it streams (firmware/stream.c)
constexpr uint32_t kPsm = 0x22000, kTune = 0x24000, kCtl = 0x25000, kFreq = kCtl + 0x100, kQ = kCtl + 0xe00, kLog = kCtl + 0xf00, kCode = 0x26000,
                   kHook = 0x27000, kMbox = 0x27800, kRing = 0x28000, kRingBytes = 0x40000;
enum : uint32_t { kWritten = kCtl + 4, kLate = kCtl + 8, kSeq = kCtl + 16, kDone = kCtl + 20, kHopFreq = kCtl + 24, kGain = kCtl + 48, kError = kCtl + 56,
                  kQueued = kCtl + 80 };

// The chip's gain table (ROM 0x8902b0, 0x8903e0, as cyw43-fun lists it): switch, LNA1, LNA2, gm, TIA, digital; 4 bits each
constexpr uint32_t kGains[33] = {0x182000, 0x182001, 0x182011, 0x182021, 0x182031, 0x182041, 0x182051, 0x182061, 0x182151, 0x82151, 0x82161,
                                 0x83151,  0x83161,  0x84151,  0x84161,  0x85151,  0x85161,  0x55151,  0x55161,  0x05151, 0x05161, 0x05351,
                                 0x05361,  0x05362,  0x05363,  0x05364,  0x05374,  0x05384,  0x05394,  0x053a4,  0x053a5, 0x053a6, 0x053a7};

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

void Cyw43Rx::start(const Cyw43Config &c) {
  if (c.centres_mhz.empty() || c.centres_mhz.size() > 80 || c.first < 0 || static_cast<size_t>(c.first) >= c.centres_mhz.size() || c.shift < 2 || c.shift > 5)
    throw std::runtime_error("Cyw43Config: 1 to 80 centres, first one of them, shift 2 to 5");
  for (const int f : c.centres_mhz)
    if (f < 2400 || f > 2480)
      throw std::runtime_error("Cyw43Config: a centre outside 2400 to 2480 MHz");
  stop(), shut();
  for (int n = 0;; n++) {
    try {
      open();
      _ring = ::open((_dir + "/wsdr_ring").c_str(), O_RDWR | O_CLOEXEC);
      if (_ring < 0)
        throw std::runtime_error(_dir + ": " + std::strerror(errno));
      begin(c);
      return;
    } catch (const std::exception &) {
      if (n == 3 || find(nullptr).empty())
        throw;
      shut(), reset();
    }
  }
}

void Cyw43Rx::begin(const Cyw43Config &c) {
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
  c.count ? program(fw::count) : c.shift == 2 ? program(fw::ddc2) : c.shift == 3 ? program(fw::ddc3) : c.shift == 4 ? program(fw::ddc4) : program(fw::ddc5);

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
  ctl[9] = 8; // capture source: 20 MS/s
  ctl[12] = kGains[std::clamp(c.gain, 0, 32)];
  ctl[15] = static_cast<uint32_t>(psm);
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
  const uint32_t ring[3] = {kRing, kRingBytes, kWritten};
  if (::write(_ring, ring, sizeof ring) != sizeof ring)
    throw std::runtime_error(std::string("wsdr_ring: ") + std::strerror(errno));
  _put = _seq = 0, _entries = c.centres_mhz.size(), _running = true;
  _last = now_s();
}

size_t Cyw43Rx::read(int8_t *iq, size_t n) {
  const ssize_t r = ::read(_ring, iq, n);
  if (r < 0)
    throw std::runtime_error(errno == EPIPE ? "samples were lost: not read within 26 ms" : std::string("wsdr_ring: ") + std::strerror(errno));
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

void Cyw43Rx::set_gain(int gain) { ops({{kWrite32, kGain, kGains[std::clamp(gain, 0, 32)]}}); }

uint64_t Cyw43Rx::position() { return get(kWritten) / 2; } // (32 bits of bytes: it wraps after 7 minutes)

Cyw43Rx::Hopped Cyw43Rx::hopped(unsigned k) {
  uint32_t v[2];
  ops({{kRead32, kLog + 8 * (k & 31), 1}, {kRead32, kLog + 8 * (k & 31) + 4, 1}}, v, 2);
  return {2ull * v[0], (v[1] & 0xffff) / _mhz};
}

Cyw43Rx::Stats Cyw43Rx::stats() {
  std::vector<Op> o;
  for (const uint32_t i : {2u, 3u, 8u, 14u, 16u, 22u})
    o.push_back({kRead32, kCtl + 4 * i, 1});
  uint32_t v[6];
  ops(o, v, 6);
  Stats s;
  s.move_late = v[0], s.move_behind = v[1], s.hop_us = v[2] / _mhz, s.error = v[3], s.chip_behind = v[4] & 0xffff, s.chip_late = v[4] >> 16, s.hops = v[5];
  return s;
}

} // namespace wsdr
