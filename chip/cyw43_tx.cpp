// SPDX-License-Identifier: GPL-2.0-only
#include "cyw43_tx.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <thread>

#include "cyw43_fw.h"
#include "cyw43_tx_fw.h"

namespace wsdr {
namespace {
// The chip's memory while it sends (tx/tx.c)
constexpr uint32_t kPsm = 0x22000, kCtl = 0x25000, kCode = 0x26000, kHook = 0x27000, kMbox = 0x27800, kLib = 0x28000, kPick = 0x30000, kPkt = 0x32000, kFreq = 0x37000;
constexpr uint32_t kMacReset = 0x18101800; // bit 0: the MAC is in reset, which the firmware does to it after some seconds without work
constexpr double kMhz = 163.2;
// What cancels the carrier's rest and the image best on the one board measured; the same all over the band
constexpr int kCarrierI = -8, kCarrierQ = 70, kIqA = 14, kIqB = 6;
// A packet that the chip leaves out: more symbols than there are
constexpr uint32_t kNone[4] = {0, 99, 0, 0};
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
} // namespace

Cyw43Tx::~Cyw43Tx() {
  try {
    if (_running)
      stop();
  } catch (const std::exception &) {
  }
}

bool Cyw43Tx::start(const Cyw43TxConfig &c, const std::vector<uint32_t> &first) {
  if (c.los_mhz.empty() || c.los_mhz.size() > 80 || c.tones.size() != 8192 || c.picks.size() != 4992 || first.empty() || first.size() % kWords || first.size() > kRing * kWords ||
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
bool Cyw43Tx::begin(const Cyw43TxConfig &c, const std::vector<uint32_t> &first) {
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
  put(kLib, c.tones.data(), 4 * c.tones.size());
  put(kPick, c.picks.data(), c.picks.size());
  uint32_t ctl[40] = {0};
  ctl[1] = fw::seq_bytes, ctl[2] = 62, ctl[3] = static_cast<uint32_t>(std::lround(c.slot_us * kMhz)), ctl[4] = 22;
  ctl[6] = (((1u << c.stages) - 1) << 8 | 0x0F) << 16 | 0x7F18;
  ctl[15] = c.dry, ctl[16] = static_cast<uint32_t>(c.hot);
  ctl[25] = 1u << 31 | (kCarrierI & 255) << 8 | (kCarrierQ & 255);
  ctl[26] = 1u << 31 | (kIqA & 1023) | (kIqB & 1023) << 16;
  ctl[29] = static_cast<uint32_t>(first.size() / kWords);
  for (uint32_t k = static_cast<uint32_t>(first.size() / kWords); k < kRing; k++)
    put(kPkt + 4 * kWords * k, kNone, sizeof kNone);
  put(kPkt, first.data(), 4 * first.size());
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
  uint32_t v[3];
  ops({{kRead32, kCtl + 4 * 33, 1}, {kRead32, kMbox + 28, 1}, {kRead32, kCtl + 4 * 17, 1}}, v, 3);
  return {v[0], v[1] != 0, static_cast<int>(v[2])};
}

void Cyw43Tx::packet(unsigned k, const uint32_t *words) {
  // The count covers the numbers left out as well, and their places still hold the packets of 64 slots ago
  for (unsigned i = k - std::min(k - std::min(k, _count), static_cast<unsigned>(kRing - 1)); i < k; i++)
    put(kPkt + 4 * kWords * (i % kRing), kNone, sizeof kNone);
  put(kPkt + 4 * kWords * (k % kRing), words, 4 * kWords);
  ops({{kWrite32, kCtl + 4 * 29, _count = k + 1}});
}

Cyw43Tx::Report Cyw43Tx::stop() {
  _running = false;
  ops({{kWrite32, kCtl + 4 * 31, 1}});
  for (const double t = now(); !get(kMbox + 28); sleep_ms(10))
    if (now() - t > 1.5) {
      ops({{kWrite16, 0x18001492, 0}}); // the player off by hand; the chip's own watchdog does the rest
      throw std::runtime_error("the program on the chip does not end");
    }
  uint32_t v[40];
  std::vector<Op> o;
  for (uint32_t i = 0; i < 40; i++)
    o.push_back({kRead32, kCtl + 4 * i, 1});
  ops(o, v, 40);
  Report r;
  r.status = v[7], r.sent = v[8], r.faults = v[9] + v[11] + v[21], r.untuned = v[28], r.late = v[30], r.empty = v[32], r.slots = v[33];
  r.spare_ms = v[34] / kMhz / 1000, r.temp_most = static_cast<int>(v[18]), r.temp_before = static_cast<int>(v[19]);
  r.why = r.status == 4 ? Report::Told : r.status == 0x400 ? Report::NoHost : r.status != 0x500 ? Report::Other : v[17] == 999 ? Report::NoSensor : Report::Hot;
  return r;
}

} // namespace wsdr
