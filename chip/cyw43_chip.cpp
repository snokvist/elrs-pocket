// SPDX-License-Identifier: GPL-2.0-only
#include "cyw43_chip.h"

#include "cyw43_host.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace wsdr {
namespace {
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// What the firmware writes into the radio for each channel: 14 rows of 33, the first two the channel and its MHz
using Table = Cyw43Chip::Table;
Table channel_table() {
  const char *file = "/lib/firmware/brcm/brcmfmac43439-sdio.bin";
  std::ifstream f(file, std::ios::binary);
  const std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
  Table t;
  for (size_t at = 0; at + sizeof t <= b.size(); at += 2) {
    std::memcpy(t.data(), &b[at], sizeof t);
    bool ok = true;
    for (int k = 0; k < 13 && ok; k++)
      ok = t[static_cast<size_t>(k)][0] == k + 1 && t[static_cast<size_t>(k)][1] == 2412 + 5 * k;
    if (ok)
      return t;
  }
  throw std::runtime_error(std::string("no channel table in ") + file);
}

// The registers for a carrier of f MHz (after cyw43-fun's cyw_radio_tune): 31 of the radio, and from 32 on 10 of the PHY, which
// tell it the ratio of the carrier to its sample clock
std::array<uint16_t, 48> tune_values(const Table &t, int f) {
  const size_t k = f <= 2412 ? 0 : static_cast<size_t>(std::min(12, (f - 2412 + 2) / 5)); // the nearest channel, only the divider differs
  const auto &row = t[k];
  const uint32_t div = (static_cast<uint32_t>(row[0x14]) << 16 | row[0x15]) + static_cast<uint32_t>((f - row[1]) * 21028); // 2^20 / 49.8667 a MHz
  std::array<uint16_t, 48> v{};
  for (size_t i = 0; i < 31; i++)
    v[i] = row[i + 2];
  v[15] = static_cast<uint16_t>(f), v[18] = static_cast<uint16_t>(div >> 16), v[19] = static_cast<uint16_t>(div);
  const uint32_t u = static_cast<uint32_t>(f), d5 = u % 5 ? 1 : 5, q = static_cast<uint32_t>(((245760ull << 16) + u / 2) / u);
  uint32_t g = 1;
  while (!(u & g) && g < 256)
    g <<= 1;
  const uint32_t r[10] = {(u * 4 + 5) / 10, (2621440 + u / 2) / u, q >> 16, q & 0xffff, q >> 16, q & 0xffff,
                          u / std::min(g, 128u) / (u % 3 ? 1 : 3) / d5, 1280 / g / d5, 0x1800 | u / 5, (u % 5 * 65536 + 2) / 5};
  for (size_t i = 0; i < 10; i++)
    v[32 + i] = static_cast<uint16_t>(r[i]);
  return v;
}
} // namespace

namespace {
struct Ring {
  uint32_t at = 0, bytes = 0, written = 0, read = 0;
} g_ring; // (there is one chip, and one of them at a time)
} // namespace

int Cyw43Chip::open_ring(uint32_t at, uint32_t bytes, uint32_t written) {
  g_ring = {at, bytes, written, 0};
  return 0;
}
void Cyw43Chip::close_ring(int) {}

ssize_t Cyw43Chip::read_ring(int, void *to, size_t n) {
  auto &h = Cyw43Host::the();
  auto *b = static_cast<uint8_t *>(to);
  Ring &r = g_ring;
  size_t done = 0;
  uint32_t last = 0; // the block that was read last: the chip may have gone over it meanwhile
  bool behind = false;
  for (const double end = now_s() + .1; n - done >= 512;) {
    h.give_way();
    Cyw43Host::Turn t(h);
    const uint32_t have = h.get32(r.written) - r.read;
    if (have > r.bytes - last)
      return errno = EPIPE, -1;
    if (!done)
      behind = have >= 16384;
    if (done >= 8192 && (!behind || have < 8192))
      return static_cast<ssize_t>(done);
    uint32_t k = static_cast<uint32_t>(std::min({size_t{have}, n - done, size_t{8192}})) & ~511u;
    if (k < 512 || (k < 8192 && !done && now_s() < end)) {
      if (done || now_s() > end)
        break;
      k = 0;
    }
    if (k) {
      const uint32_t at = r.read % r.bytes;
      k = std::min(k, r.bytes - at);
      h.memory(false, r.at + at, b + done, k);
      r.read += k, done += k, last = k;
      continue;
    }
    h.rest(300); // (without its turn)
  }
  if (done) {
    Cyw43Host::Turn t(h);
    if (h.get32(r.written) - r.read > r.bytes - last)
      return errno = EPIPE, -1;
  }
  return static_cast<ssize_t>(done);
}
uint32_t Cyw43Chip::gain_word(int step) {
  // The chip's gain table (ROM 0x8902b0, 0x8903e0, as cyw43-fun lists it): switch, LNA1, LNA2, gm, TIA, digital; 4 bits each
  static constexpr uint32_t kGains[33] = {0x182000, 0x182001, 0x182011, 0x182021, 0x182031, 0x182041, 0x182051, 0x182061, 0x182151, 0x82151, 0x82161,
                                   0x83151,  0x83161,  0x84151,  0x84161,  0x85151,  0x85161,  0x55151,  0x55161,  0x05151, 0x05161, 0x05351,
                                   0x05361,  0x05362,  0x05363,  0x05364,  0x05374,  0x05384,  0x05394,  0x053a4,  0x053a5, 0x053a6, 0x053a7};
  return kGains[std::clamp(step, 0, 32)];
}
double Cyw43Chip::now() { return now_s(); }
std::array<uint16_t, 48> Cyw43Chip::tune(int f) {
  static const Table table = channel_table();
  return tune_values(table, f);
}
void Cyw43Chip::poke() {
  auto &h = Cyw43Host::the();
  Cyw43Host::Turn t(h);
  h.poke();
}
Cyw43Chip::~Cyw43Chip() { close(); }

void Cyw43Chip::open() {
  close();
  if (!Cyw43Host::the().booted())
    Cyw43Host::the().boot();
  _ops = 0;
}

void Cyw43Chip::close() { _ops = -1; }

void Cyw43Chip::ops(const std::vector<Op> &o, uint32_t *r, size_t n) {
  auto &h = Cyw43Host::the();
  Cyw43Host::Turn t(h);
  size_t k = 0;
  for (size_t i = 0; i < o.size(); i++) {
    const Op &x = o[i];
    if (x.op == kRead32) {
      const uint32_t v = h.get32(x.addr);
      if (k < n)
        r[k++] = v;
    } else if (x.op == kWrite32) {
      h.put32(x.addr, x.val);
    } else if (x.op == kWrite16) {
      h.put16(x.addr, static_cast<uint16_t>(x.val));
    } else { // kBlock
      h.memory(true, x.addr, const_cast<Op *>(&o[i + 1]), x.val);
      i += (x.val + sizeof(Op) - 1) / sizeof(Op);
    }
  }
}

uint32_t Cyw43Chip::get(uint32_t addr) {
  uint32_t v = 0;
  ops({{kRead32, addr, 1}}, &v, 1);
  return v;
}

void Cyw43Chip::block(std::vector<Op> &o, uint32_t addr, const void *data, size_t bytes) {
  const size_t at = o.size() + 1;
  o.push_back({kBlock, addr, static_cast<uint32_t>((bytes + 3) & ~size_t{3})});
  o.resize(at + (o[at - 1].val + sizeof(Op) - 1) / sizeof(Op));
  std::memcpy(&o[at], data, bytes);
}

void Cyw43Chip::put(uint32_t addr, const void *data, size_t bytes) {
  for (size_t i = 0; i < bytes; i += 2048) {
    std::vector<Op> o;
    block(o, addr + static_cast<uint32_t>(i), static_cast<const char *>(data) + i, std::min<size_t>(2048, bytes - i));
    ops(o);
  }
}

void Cyw43Chip::lost() {
  close();
  Cyw43Host::the().lost();
}

void Cyw43Chip::reset() {
  close();
  Cyw43Host::the().boot();
}

} // namespace wsdr
