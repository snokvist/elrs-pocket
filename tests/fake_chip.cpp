// SPDX-License-Identifier: GPL-2.0-only
// A chip that is only memory, in place of cyw43_chip.cpp and cyw43.cpp: the sender (chip/cyw43_tx.cpp) and the radio program run on it
// as they are. It goes through its slots as chip/tx/tx.c does, and says on stderr what would go on the air: "air SLOT AUX1 THROTTLE",
// "sync SLOT", "stale SLOT" (not the packet of this slot), "begin", "end". START: seconds a start takes. DAMAGED: the tones do not arrive in it as they were written.
// HOT: it is too hot. FROZEN: at that slot its program stands still. HELD_UP: so many ms the host does not get on ("held"), once: right after the first disarmed
// packet that follows an armed one is on the air, or with HELD_AT=newest in the middle of handing it over, when only that one is there. HELD_AT=rate: before the
// change to 50 Hz.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "cyw43.h"
#include "elrs.h"

namespace {
std::mutex g_m;
std::map<uint32_t, uint32_t> g_mem;
std::thread g_cpu;
bool g_used = false;
std::atomic<bool> g_hold{false};
int given(const char *name) { const char *v = std::getenv(name); return v ? std::atoi(v) : 0; }
constexpr uint32_t kCtl = 0x25000, kPkt = 0x23000, kHead = 0x32000, kMbox = 0x27800;
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void nap(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }
uint32_t mem(uint32_t a) { std::lock_guard<std::mutex> l(g_m); return g_mem[a]; }
void set(uint32_t a, uint32_t v) { std::lock_guard<std::mutex> l(g_m); g_mem[a] = v; }
#define SAY(...) (std::fprintf(stderr, "%.3f ", now_s()), std::fprintf(stderr, __VA_ARGS__))

void hold() {
  static bool held = false;
  if (!held)
    held = true, SAY("held\n"), nap(given("HELD_UP") * 1e-3);
}

// AUX1 in the packet at that place; -1: it is another kind, or none
int aux1(uint32_t p) {
  using namespace studio::elrs;
  const Mode *m = mode_for(static_cast<int>(std::lround(163.2e6 / mem(kCtl + 4 * 3))));
  std::vector<int> sy;
  for (uint32_t i = 0; i < mem(kHead + 4); i++)
    sy.push_back(static_cast<int>(mem(p + 4 + i / 4 * 4) >> (8 * (i % 4)) & 255));
  uint8_t b[kFullBytes];
  return m && bytes_from_symbols(sy.data(), *m, b) && packet_type(b) == kSticks ? b[m->bytes == kFullBytes ? 0 : 6] >> 7 : -1;
}

// k: the slot. The newest version of its packet, if there is one
void send(uint32_t k) {
  using namespace studio::elrs;
  uint32_t p = kPkt + 64 * (k & 31);
  if (mem(kCtl + 4 * 5) == k + 1 && mem(p + 64 * 32) == mem(p))
    p += 64 * 32, set(kCtl + 4 * 36, mem(kCtl + 4 * 36) + 1);
  if (mem(p) == 0xffffffff)
    return void(set(kCtl + 4 * 28, mem(kCtl + 4 * 28) + 1));
  const int rate = static_cast<int>(std::lround(163.2e6 / mem(kCtl + 4 * 3)));
  const Mode &m = *mode_for(rate);
  std::vector<int> sy;
  for (uint32_t i = 0; i < mem(kHead + 4); i++)
    sy.push_back(static_cast<int>(mem(p + 4 + i / 4 * 4) >> (8 * (i % 4)) & 255));
  uint8_t b[kFullBytes];
  if (!bytes_from_symbols(sy.data(), m, b))
    return void(SAY("garbage %u\n", k));
  if (packet_type(b) == kSync && b[3] >> 4 != (rate == 50 ? 9 : rate == 100 ? 8 : rate == 150 ? 7 : rate == 250 ? 6 : rate == 333 ? 5 : 4))
    return void(SAY("sync %u to %d at %d\n", k, b[3] >> 4, rate));
  if (packet_type(b) == kSync)
    return void(SAY("%s %u\n", b[2] == (k & 255) ? "sync" : "stale", k));
  int s[4];
  sticks_of(b, s);
  const bool full = m.bytes == kFullBytes;
  if (!full && (b[6] >> 3 & 7) != static_cast<int>(k % 7))
    SAY("stale %u\n", k);
  const int aux1 = b[full ? 0 : 6] >> 7;
  SAY("air %u %d %d\n", k, aux1, s[2]);
  static int armed = 0;
  if (armed && !aux1 && given("HELD_UP") && !std::getenv("HELD_AT"))
    g_hold = true;
  armed = aux1;
}

void cpu() {
  SAY("begin\n");
  double slot = mem(kCtl + 4 * 3) / 163.2e6;
  double t = now_s() + 0.003;
  double none = 0;
  uint32_t k = 0;
  const auto tell = [&] { nap(1e-4), set(kCtl + 4 * 35, k << 24 | (static_cast<uint32_t>(static_cast<int32_t>((t - now_s()) * 163.2e6 / 16)) & 0xffffff)); };
  const auto there = [&] { return static_cast<int>(mem(kCtl + 4 * 29) - k) > 0; };
  if (std::getenv("DAMAGED"))
    set(kCtl + 4 * 21, 1);
  for (; !mem(kCtl + 4 * 31) && !mem(kCtl + 4 * 21); k++, slot = mem(kCtl + 4 * 3) / 163.2e6, t += slot, set(kCtl + 4 * 33, k)) {
    while (!there() && now_s() < t - 0.0005 && !mem(kCtl + 4 * 31))
      tell();
    if (mem(kCtl + 4 * 31))
      break;
    if (given("FROZEN") && k == static_cast<uint32_t>(given("FROZEN")))
      while (!mem(kCtl + 4 * 31))
        nap(0.01);
    if (given("HOT")) {
      set(kCtl + 4 * 7, 0x500);
      break;
    }
    if (!there()) {
      set(kCtl + 4 * 32, mem(kCtl + 4 * 32) + 1);
      if ((none += slot) > 1) {
        set(kCtl + 4 * 7, 0x400);
        break;
      }
      continue;
    }
    none = 0;
    while (now_s() < t - 0.00015)
      tell();
    const uint32_t out = mem(kCtl + 4 * 28);
    send(k);
    if (mem(kCtl + 4 * 28) != out)
      continue;
    while (now_s() < t + 0.55 * slot)
      tell();
    set(kCtl + 4 * 8, mem(kCtl + 4 * 8) + 1);
  }
  if (!mem(kCtl + 4 * 7))
    set(kCtl + 4 * 7, 4);
  SAY("end\n");
  set(kMbox + 28, 1);
}
} // namespace

namespace wsdr {
Cyw43Chip::~Cyw43Chip() { close(); }
double Cyw43Chip::now() { return now_s(); }
std::string Cyw43Chip::find(std::string *) { return "here"; }
std::string Cyw43Chip::find_soon(std::string *) { return "here"; }
std::array<uint16_t, 48> Cyw43Chip::tune(int) { return {}; }
void Cyw43Chip::open() { _ops = 1; }
void Cyw43Chip::close() { _ops = -1; }
void Cyw43Chip::poke() {
  if (mem(kIoctlAt) == kIoctl || g_used)
    return;
  g_used = true;
  g_cpu = std::thread(cpu);
}
void Cyw43Chip::reset() {
  if (g_cpu.joinable())
    set(kCtl + 4 * 31, 1), g_cpu.join();
  const char *s = std::getenv("START");
  nap(s ? std::atof(s) : 0.2);
  std::lock_guard<std::mutex> l(g_m);
  g_mem.clear(), g_mem[kIoctlAt] = kIoctl, g_used = false;
}
void Cyw43Chip::ops(const std::vector<Op> &o, uint32_t *r, size_t) {
  if (g_hold.exchange(false))
    hold();
  const std::string at = std::getenv("HELD_AT") ? std::getenv("HELD_AT") : "";
  for (size_t i = 0; i < o.size(); i++) {
    const Op &x = o[i];
    std::unique_lock<std::mutex> l(g_m); // (one after another: the chip can see what is between two of them)
    if (x.op == kRead32) {
      *r++ = g_mem[x.addr];
    } else if (x.op == kBlock) {
      for (uint32_t k = 0; k < x.val / 4; k++)
        std::memcpy(&g_mem[x.addr + 4 * k], reinterpret_cast<const char *>(&o[i + 1]) + 4 * k, 4);
      i += (x.val + sizeof(Op) - 1) / sizeof(Op);
    } else {
      if (x.addr == kCtl + 4 * 3 && x.val > 3000000 && at == "rate")
        l.unlock(), hold(), l.lock();
      g_mem[x.addr] = x.val;
      if (x.addr == kCtl + 4 * 5 && at == "newest") {
        l.unlock();
        static int armed = 0;
        const int a = aux1(kPkt + 64 * ((x.val - 1) & 31) + 64 * 32);
        if (armed && a == 0)
          hold();
        armed = a < 0 ? armed : a;
      }
    }
  }
}
void Cyw43Chip::block(std::vector<Op> &o, uint32_t addr, const void *data, size_t bytes) {
  o.push_back({kBlock, addr, static_cast<uint32_t>(bytes)});
  const size_t at = o.size();
  o.resize(at + (bytes + sizeof(Op) - 1) / sizeof(Op)), std::memcpy(&o[at], data, bytes);
}
uint32_t Cyw43Chip::get(uint32_t a) { return a == kIoctlAt && !mem(a) ? (0x27000u | 1) : mem(a); }
void Cyw43Chip::put(uint32_t a, const void *d, size_t n) {
  std::lock_guard<std::mutex> l(g_m);
  for (size_t i = 0; i < n; i += 4) {
    uint32_t v = 0;
    std::memcpy(&v, static_cast<const char *>(d) + i, std::min<size_t>(4, n - i)), g_mem[a + static_cast<uint32_t>(i)] = v;
  }
}

Cyw43Rx::~Cyw43Rx() { stop(); }
void Cyw43Rx::start(const Cyw43Config &) { reset(), SAY("listen\n"), _running = true; }
size_t Cyw43Rx::read(int8_t *b, size_t n) { return nap(static_cast<double>(n) / 1e7), std::memset(b, 0, n), n; }
void Cyw43Rx::stop() {
  if (_running)
    SAY("deaf\n"), g_used = true, set(kIoctlAt, 0xdeadbeef); // (whatever a run leaves there)
  _running = false;
}
bool Cyw43Rx::hop_at(uint64_t, int) { return true; }
void Cyw43Rx::hop_now(int) {}
void Cyw43Rx::set_gain(int) {}
} // namespace wsdr
