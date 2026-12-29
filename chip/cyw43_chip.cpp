// SPDX-License-Identifier: GPL-2.0-only
#include "cyw43_chip.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <thread>

#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace wsdr {
namespace {
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// A program without a shell; wait: for its end
int run(std::vector<std::string> a, bool wait) {
  std::vector<char *> v;
  for (auto &s : a)
    v.push_back(s.data());
  v.push_back(nullptr);
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  pid_t pid = -1;
  const int e = posix_spawnp(&pid, v[0], &fa, nullptr, v.data(), environ);
  posix_spawn_file_actions_destroy(&fa);
  if (e)
    throw std::runtime_error(a[0] + ": " + std::strerror(e));
  int st = 0;
  if (wait)
    ::waitpid(pid, &st, 0);
  else
    std::thread([pid] { int s; ::waitpid(pid, &s, 0); }).detach();
  return st;
}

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

int Cyw43Chip::open_ring(uint32_t at, uint32_t bytes, uint32_t written) {
  const int f = ::open((_dir + "/wsdr_ring").c_str(), O_RDWR | O_CLOEXEC);
  const uint32_t ring[3] = {at, bytes, written};
  if (f < 0 || ::write(f, ring, sizeof ring) != sizeof ring) {
    const std::string why = std::strerror(errno);
    if (f >= 0)
      ::close(f);
    throw std::runtime_error("wsdr_ring: " + why);
  }
  return f;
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
void Cyw43Chip::poke() { run({"iw", "dev", _if, "info"}, false); }
Cyw43Chip::~Cyw43Chip() { close(); }

std::string Cyw43Chip::find(std::string *ifname) {
  const std::string base = "/sys/kernel/debug/ieee80211";
  std::string dir;
  if (DIR *d = ::opendir(base.c_str())) {
    while (const dirent *e = ::readdir(d)) {
      const std::string p = base + "/" + e->d_name;
      if (e->d_name[0] == '.' || ::access((p + "/wsdr_ring").c_str(), F_OK) != 0)
        continue;
      if (DIR *n = ::opendir(("/sys/class/ieee80211/" + std::string(e->d_name) + "/device/net").c_str())) {
        while (const dirent *i = ::readdir(n))
          if (i->d_name[0] != '.') {
            dir = p;
            if (ifname)
              *ifname = i->d_name;
          }
        ::closedir(n);
      }
    }
    ::closedir(d);
  }
  return dir;
}

std::string Cyw43Chip::find_soon(std::string *ifname) {
  std::string d;
  for (const double t = now_s(); (d = find(ifname)).empty() && now_s() - t < 5;)
    sleep_ms(50);
  return d;
}

void Cyw43Chip::open() {
  close();
  _dir = find_soon(&_if);
  if (_dir.empty())
    throw std::runtime_error("no CYW43439 with the app's driver (sdr-up.sh; this needs root)");
  _ops = ::open((_dir + "/wsdr_ops").c_str(), O_RDWR | O_CLOEXEC);
  if (_ops < 0)
    throw std::runtime_error(_dir + ": " + std::strerror(errno));
}

void Cyw43Chip::close() {
  if (_ops >= 0)
    ::close(_ops);
  _ops = -1;
}

void Cyw43Chip::ops(const std::vector<Op> &o, uint32_t *r, size_t n) {
  std::lock_guard<std::mutex> l(_one);
  if (::pwrite(_ops, o.data(), o.size() * sizeof(Op), 0) < 0 || (n && ::pread(_ops, r, 4 * n, 0) != static_cast<ssize_t>(4 * n)))
    throw std::runtime_error(std::string("the chip does not answer: ") + std::strerror(errno));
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

// The driver loads the chip's firmware anew; its debugfs directory gets another name
void Cyw43Chip::reset() {
  const std::string old = find_soon(nullptr);
  if (old.empty())
    throw std::runtime_error("the chip is gone: leave the app and start it again");
  close();
  std::ofstream(old + "/reset") << "1";
  const double t = now_s();
  while (now_s() - t < 8) {
    sleep_ms(100);
    if (const std::string d = find(&_if); !d.empty() && d != old) {
      sleep_ms(300);
      run({"ip", "link", "set", _if, "up"}, true);
      run({"iw", "dev", _if, "set", "power_save", "off"}, true);
      return;
    }
  }
  throw std::runtime_error("the chip did not come back after a reset");
}

} // namespace wsdr
