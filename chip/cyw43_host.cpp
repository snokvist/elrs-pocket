// SPDX-License-Identifier: GPL-2.0-only AND ISC
// (ISC: how the chip's cores are reset, its firmware started and its messages packed follows Linux's brcmfmac: ../LICENSES/brcmfmac-ISC.txt)
#include "cyw43_host.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <thread>

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

namespace wsdr {
namespace {
// The controller's registers (SDHCI 3, but words only), and their bits
enum { kBlk = 0x04, kArg = 0x08, kCmd = 0x0c, kResp = 0x10, kData = 0x20, kState = 0x24, kC0 = 0x28, kC1 = 0x2c, kInt = 0x30, kMask = 0x34, kEn = 0x38, kC2 = 0x3c };
constexpr uint32_t kCmdDone = 1, kDataDone = 2, kErr = 0x8000, kResetLines = 6u << 24;
constexpr double kBase = 250e6; // its clock
// The chip's cores, and their wrappers' registers
constexpr uint32_t kChipCommon = 0x18000000, kSdioCore = 0x18002000, kArm = 0x18003000, kRamCore = 0x18004000, kWrap = 0x100000, kIoCtl = 0x408, kReset = 0x800;
constexpr uint32_t kRam = 0x80000; // bytes
constexpr uint32_t kClockCsr = 0x1000e, kWord = 0x8000; // of function 1; and "32 bits at a time" in an address
constexpr unsigned kBlock = 64;                         // function 1 takes no larger ones
constexpr int kWlOn = 41;                               // the GPIO that gives the chip its power

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void sleep_us(int us) { std::this_thread::sleep_for(std::chrono::microseconds(us)); }
[[noreturn]] void fail(const std::string &s) { throw std::runtime_error("the Wi-Fi chip: " + s); }

std::vector<uint8_t> file(const std::string &f) {
  std::ifstream in(f, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

// The installed files, as the kernel would look for them: the board's own first
std::vector<uint8_t> installed_file(const std::string &end) {
  for (const char *dir : {"/lib/firmware/updates/brcm/", "/lib/firmware/brcm/"})
    for (const char *name : {"brcmfmac43439-sdio.raspberrypi,0-compute-module", "brcmfmac43439-sdio"})
      if (auto b = file(std::string(dir) + name + end); !b.empty())
        return b;
  fail("its firmware is not installed (brcmfmac43439-sdio" + end + ")");
}

// The firmware's start values for the PLL with the 37.4 MHz crystal: its CPU at 164 MHz in place of 82. One word: the dividers of the CPU
// (byte 0) and of the buses with the MAC (byte 1), from 4 to 2. The PLL takes them only while it is stopped, so before the start
void faster(std::vector<uint8_t> &b) {
  // First, is it the one? The programs for the chip have addresses of just this build in them; it says at its end which it is
  static const std::string kBuild = "Version: 7.95.75 (0a0104c CY) CRC: 16c9d604 ";
  static const std::string kOther = "; this needs 7.95.75 (0a0104c). Look for a newer elrs-pocket";
  if (std::search(b.begin(), b.end(), kBuild.begin(), kBuild.end()) == b.end()) {
    std::string is = "of a version it does not say";
    if (const auto at = std::find_end(b.begin(), b.end(), kBuild.begin(), kBuild.begin() + 9); at != b.end()) // ("Version: 7.95.75 (0a0104c CY) CRC: ..")
      is = std::string(at + 9, std::find_if(at + 9, at + std::min<long>(40, b.end() - at), [](uint8_t c) { return c < ' ' || c > '~' || c == ')'; }));
    fail("the installed firmware is " + is + (is.find('(') == std::string::npos ? "" : ")") + kOther);
  }
  static constexpr uint8_t kEntry[12] = {0x31, 0x04, 0x00, 0x00, 0x8c, 0x2e, 0xba, 0x00, 0x04, 0x04, 0x04, 0x04};
  const auto at = std::search(b.begin(), b.end(), std::begin(kEntry), std::end(kEntry));
  if (at == b.end() || std::search(at + 1, b.end(), std::begin(kEntry), std::end(kEntry)) != b.end())
    fail("the installed firmware is not as it was" + kOther);
  at[8] = at[9] = 2;
}

// The board's settings: "name=value" one after another, zeros between them, and at the end how long they are
std::vector<uint8_t> settings(const std::vector<uint8_t> &text) {
  std::istringstream in(std::string(text.begin(), text.end()));
  std::vector<uint8_t> v;
  for (std::string l; std::getline(in, l);) {
    l.erase(std::find(l.begin(), l.end(), '#'), l.end());
    while (!l.empty() && std::isspace(static_cast<unsigned char>(l.back())))
      l.pop_back();
    l.erase(0, l.find_first_not_of(" \t"));
    if (l.find('=') == std::string::npos)
      continue;
    v.insert(v.end(), l.begin(), l.end()), v.push_back(0);
  }
  v.push_back(0), v.resize((v.size() + 3) & ~size_t{3});
  const uint32_t words = static_cast<uint32_t>(v.size() / 4), token = ~words << 16 | (words & 0xffff);
  for (int i = 0; i < 4; i++)
    v.push_back(static_cast<uint8_t>(token >> 8 * i));
  return v;
}
} // namespace

std::vector<uint8_t> Cyw43Host::installed(const std::string &end) { return installed_file(end); }

Cyw43Host &Cyw43Host::the() {
  static Cyw43Host h;
  return h;
}

void Cyw43Host::give_way() const {
  while (_wait)
    sleep_us(5);
}

void Cyw43Host::rest(int us) {
  _m.unlock();
  sleep_us(us);
  _m.lock();
}

// ---- the controller
void Cyw43Host::map() {
  if (_r)
    return;
  std::string dev;
  if (DIR *d = ::opendir("/sys/bus/platform/devices/3f300000.mmcnr/uio")) {
    while (const dirent *e = ::readdir(d))
      if (e->d_name[0] != '.')
        dev = std::string("/dev/") + e->d_name;
    ::closedir(d);
  }
  if (dev.empty())
    fail("its controller is not free (sdr-up.sh)");
  const int f = ::open(dev.c_str(), O_RDWR | O_SYNC | O_CLOEXEC);
  void *m = f < 0 ? MAP_FAILED : ::mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
  const std::string why = std::strerror(errno);
  if (f >= 0)
    ::close(f);
  if (m == MAP_FAILED)
    fail(dev + ": " + why);
  _r = static_cast<volatile uint32_t *>(m);
}

void Cyw43Host::wr(int a, uint32_t v) { // (it can lose the second of two writes within two of the card's clocks)
  _r[a / 4] = v;
  for (const double e = now_s() + _two_clocks; now_s() < e;) {
  }
}

void Cyw43Host::until(int a, uint32_t mask, uint32_t want, double secs, const char *what) {
  for (const double e = now_s() + secs; (rd(a) & mask) != want;)
    if (now_s() > e) {
      char b[120];
      std::snprintf(b, sizeof b, "%s (%02x: %08x, %08x, %08x)", what, a, rd(a), rd(kInt), rd(kState));
      fail(b);
    }
}

void Cyw43Host::clock(double hz) {
  unsigned div = 1;
  while (kBase / (2 * div) > hz * 1.001 && div < 1023)
    div++;
  until(kState, 3, 0, .1, "busy before a new clock");
  wr(kC1, rd(kC1) & ~4u);
  wr(kC1, (rd(kC1) & ~0xffe0u) | (div & 255) << 8 | (div >> 8 & 3) << 6 | 1);
  until(kC1, 2, 2, .1, "no clock");
  wr(kC1, rd(kC1) | 4);
  _two_clocks = 2.5 * 2 * div / kBase;
}

void Cyw43Host::lines() {
  wr(kC1, rd(kC1) | kResetLines);
  for (const double e = now_s() + .1; (rd(kC1) & kResetLines) && now_s() < e;) {
  }
}

// After any failure, so that the next command begins afresh: both sides forget what they were at. fn: whose transfer the card is to give up
void Cyw43Host::broken(int fn, const std::string &why) {
  char b[60];
  std::snprintf(b, sizeof b, " (%08x, %08x)", rd(kInt), rd(kState));
  lines();
  if (fn) {
    try {
      io(true, 0, 6, static_cast<uint8_t>(fn));
    } catch (const std::exception &) { // (then the chip is gone: that shows)
    }
    lines();
  }
  fail(why + b);
}

uint32_t Cyw43Host::command(int n, uint32_t arg, int resp, bool check, uint32_t mode) {
  for (const double e = now_s() + .1; rd(kState) & (mode ? 3 : 1);)
    if (now_s() > e)
      broken(0, "busy");
  wr(kInt, ~0x100u), wr(kArg, arg);
  wr(kCmd, static_cast<uint32_t>(n) << 24 | static_cast<uint32_t>(resp) << 16 | (check ? 0x180000u : 0) | mode);
  uint32_t i;
  for (const double e = now_s() + .2; !((i = rd(kInt)) & (kCmdDone | kErr));)
    if (now_s() > e)
      broken(0, "a command does not end");
  if (i & kErr)
    broken(0, "command " + std::to_string(n) + " fails");
  wr(kInt, kCmdDone);
  return rd(kResp);
}

uint8_t Cyw43Host::io(bool write, int fn, uint32_t a, uint8_t v) {
  const uint32_t r = command(52, uint32_t{write} << 31 | static_cast<uint32_t>(fn) << 28 | a << 9 | v, 2, true);
  if (r & 0xcb00)
    fail("it refuses a register");
  return static_cast<uint8_t>(r);
}

void Cyw43Host::data(bool write, int fn, uint32_t a, void *p, unsigned n, bool fixed) {
  const bool blocks = fn == 1 && n > kBlock;
  const unsigned size = blocks ? kBlock : n, count = blocks ? n / kBlock : 1;
  if (!n || (n % 4 && n != 2) || (blocks ? n % kBlock || count > 511 : n > 512))
    fail("a transfer of " + std::to_string(n) + " bytes");
  for (const double e = now_s() + .1; rd(kState) & 3;)
    if (now_s() > e)
      broken(fn, "busy before data");
  wr(kBlk, count << 16 | size);
  const uint32_t r = command(53, uint32_t{write} << 31 | static_cast<uint32_t>(fn) << 28 | uint32_t{blocks} << 27 | uint32_t{!fixed} << 26 | a << 9 | (blocks ? count : size & 511), 2, true,
          1u << 21 | (blocks ? 0x22u : 0) | (write ? 0 : 0x10u));
  if (r & 0xcb00)
    broken(fn, "it refuses a transfer");
  const unsigned words = (size + 3) / 4; // (of 2 bytes too: the controller's buffer has whole words, the length says how many count)
  auto *w = static_cast<uint32_t *>(p);
  // (its state, not its interrupts: when two blocks are there already, that is one)
  const uint32_t ready = write ? 1u << 10 : 1u << 11;
  volatile uint32_t &fifo = _r[kData / 4], &state = _r[kState / 4];
  for (unsigned c = 0; c < count; c++) {
    for (unsigned spin = 0; !(state & ready);)
      if (++spin % 64 == 0)
        if ((rd(kInt) & kErr) || spin > 1000000)
          broken(fn, "no data in block " + std::to_string(c) + " of " + std::to_string(count));
    if (write)
      for (unsigned k = 0; k < words; k++)
        fifo = *w++;
    else
      for (unsigned k = 0; k < words; k++)
        *w++ = fifo;
  }
  for (const double e = now_s() + .2; !(rd(kInt) & (kDataDone | kErr)) && now_s() < e;) {
  }
  // (an error counts also when it comes together with the end: what was written has not arrived then)
  if (const uint32_t i = rd(kInt); (i & kErr) || !(i & kDataDone))
    broken(fn, "a transfer fails at its end");
  wr(kInt, kDataDone | 0x30);
}

// ---- reads by DMA
// By hand a read keeps a core busy for as long as the card's lines are: 58 % of the time for 10 MB/s. The SoC's DMA does it for a third of that.
// It is the kernel's (bcm2835-dma), and nothing reserves a channel of it for a program: this takes the one the kernel gives away last, and looks
// that nobody has used it. It writes to memory of the VideoCore's, which Linux never gives to anybody: were this process killed in the
// middle, the transfer ends there, and tidy() clears up. Whatever is missing for it, or fails: by hand, as long as this process runs.
namespace {
constexpr int kChannel = 14;
constexpr uint32_t kDmaPhys = 0x3f007000, kFifoBus = 0x7e300020, kDreq = 11; // (the controller's "dmas" in the device tree)
constexpr uint32_t kActive = 1, kEnded = 2, kDmaError = 1u << 8, kDmaReset = 1u << 31;
constexpr uint32_t kTi = 1u << 3 | 1u << 4 | 1u << 10 | kDreq << 16; // wait for each write; the target goes on; the source asks; who asks
constexpr size_t kVcBytes = 65536, kVcData = 64;                      // (a control block is 32 bytes, at an address of 32)
enum { kCs = 0, kCb = 1, kLen = 5 };                                  // the channel's registers, in words
const char *const kHandle = "/run/elrs-radio.vcmem";

#ifdef __aarch64__
void barrier() { asm volatile("dsb sy" ::: "memory"); }
// That memory is a device to Linux: whole words at their own addresses only, and each one is fetched from the memory itself. 16 bytes at a time
void from_device(void *to, const uint8_t *from, unsigned n) {
  auto *t = static_cast<uint8_t *>(to);
  for (unsigned i = 0; i < n; i += 64)
    asm volatile("ldp q0, q1, [%0]\n ldp q2, q3, [%0, #32]\n stp q0, q1, [%1]\n stp q2, q3, [%1, #32]" ::"r"(from + i), "r"(t + i) : "v0", "v1", "v2", "v3", "memory");
}
#else // (the tests' computer, which has no such chip)
void barrier() {}
void from_device(void *to, const uint8_t *from, unsigned n) { std::memcpy(to, from, n); }
#endif

uint32_t vc(int fd, uint32_t tag, std::initializer_list<uint32_t> in) { // a request to the VideoCore; its first answer
  uint32_t m[12] = {0, 0, tag, 12, static_cast<uint32_t>(4 * in.size())};
  std::copy(in.begin(), in.end(), m + 5);
  m[0] = sizeof m;
  if (::ioctl(fd, _IOWR(100, 0, char *), m) < 0 || m[1] != 0x80000000 || !(m[4] >> 31)) // (a tag it does not know comes back as it was)
    return 0;
  return m[5];
}

// Is any of that Linux's own memory? (Yes also when that cannot be told)
bool linux_has(uint32_t at, uint32_t bytes) {
  std::ifstream f("/proc/iomem");
  bool any = false;
  for (std::string l; std::getline(f, l);) {
    unsigned long long a, b;
    if (l.find("System RAM") == std::string::npos || std::sscanf(l.c_str(), "%llx-%llx", &a, &b) != 2 || !b)
      continue;
    any = true;
    if (at <= b && at + bytes > a)
      return true;
  }
  return !any;
}

// Has the kernel given the last of its channels, which is this one, to somebody? (One that is idle looks like nobody's in its registers)
bool kernel_uses_last() {
  int last = -1;
  char yes = '1';
  if (DIR *d = ::opendir("/sys/class/dma")) {
    while (const dirent *e = ::readdir(d))
      if (int n; std::sscanf(e->d_name, "dma0chan%d", &n) == 1 && n > last)
        if (std::ifstream f("/sys/class/dma/" + std::string(e->d_name) + "/in_use"); f >> yes)
          last = n;
    ::closedir(d);
  }
  return last < 0 || yes != '0';
}
} // namespace

// What a run left behind, however it ended: its transfer first, then its memory. False: it is still there
bool Cyw43Host::tidy() {
  const int file = ::open(kHandle, O_RDWR | O_CLOEXEC);
  if (file < 0)
    return true;
  bool ok = false;
  const int mem = ::open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC), box = ::open("/dev/vcio", O_RDWR | O_CLOEXEC);
  void *regs = mem < 0 ? MAP_FAILED : ::mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, mem, kDmaPhys);
  if (regs != MAP_FAILED && box >= 0 && ::flock(file, LOCK_EX | LOCK_NB) == 0) { // (locked: by one that runs)
    uint32_t old = 0;
    if (::pread(file, &old, sizeof old, 0) == sizeof old && old) {
      auto *d = static_cast<volatile uint32_t *>(regs) + 0x100 / 4 * kChannel;
      d[kCs] = kDmaReset;
      d[kCb] = 0;
      barrier();
    }
    ::unlink(kHandle); // (first: its number can be somebody else's once it is free)
    if (old)
      vc(box, 0x3000e, {old}), vc(box, 0x3000f, {old});
    ok = true;
  }
  if (regs != MAP_FAILED)
    ::munmap(regs, 4096);
  for (const int f : {mem, box, file})
    if (f >= 0)
      ::close(f);
  return ok;
}

void Cyw43Host::dma_open() {
  const char *want = std::getenv("ELRS_DMA"); // (0: by hand, to compare)
  if (_dma || _by_hand || (want && *want == '0'))
    return;
  _by_hand = true; // (until all is there)
  const bool clear = tidy();
  const int mem = ::open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC), box = ::open("/dev/vcio", O_RDWR | O_CLOEXEC);
  void *regs = mem < 0 || box < 0 ? MAP_FAILED : ::mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, mem, kDmaPhys);
  const char *why = !clear ? "what the last run left is still there" : "no /dev/mem or /dev/vcio";
  if (clear && regs != MAP_FAILED) {
    auto *d = static_cast<volatile uint32_t *>(regs) + 0x100 / 4 * kChannel;
    why = "its channel is somebody's";
    if (!(d[kCs] & kActive) && !d[kCb] && !kernel_uses_last()) {
      why = "no memory from the VideoCore";
      // (the file is there, and this process's as long as it lives, before anything is asked for: tidy() needs what stands in it)
      const int file = ::open(kHandle, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
      const bool mine = file >= 0 && ::flock(file, LOCK_EX | LOCK_NB) == 0;
      const uint32_t handle = mine ? vc(box, 0x3000c, {kVcBytes, 4096, 4}) : 0; // (4: at an address that goes past the VideoCore's cache)
      const bool written = handle && ::pwrite(file, &handle, sizeof handle, 0) == sizeof handle;
      const uint32_t bus = written ? vc(box, 0x3000d, {handle}) : 0, at = bus & 0x3fffffff;
      void *m = MAP_FAILED;
      if (bus && !(at & 4095) && !linux_has(at, kVcBytes))
        m = ::mmap(nullptr, kVcBytes, PROT_READ | PROT_WRITE, MAP_SHARED, mem, at);
      if (m != MAP_FAILED) {
        _vc = static_cast<volatile uint64_t *>(m), _vc_bus = bus, _dma = d, _by_hand = false; // (the file stays open)
      } else {
        if (mine)
          ::unlink(kHandle);
        if (handle)
          vc(box, 0x3000e, {handle}), vc(box, 0x3000f, {handle});
        if (file >= 0)
          ::close(file);
      }
    }
  }
  if (!_dma && regs != MAP_FAILED)
    ::munmap(regs, 4096);
  if (mem >= 0)
    ::close(mem);
  if (box >= 0)
    ::close(box);
  if (_by_hand)
    std::fprintf(stderr, "the chip is read by hand, which takes more of the CPU: %s\n", why);
}

void Cyw43Host::by_hand(const char *why) {
  _dma = nullptr, _by_hand = true;
  std::fprintf(stderr, "the chip is read by hand from here on, which takes more of the CPU: %s\n", why);
}

// Still this one's? (Given to somebody meanwhile, it holds their block)
bool Cyw43Host::dma_ours() {
  if (!_dma)
    return false;
  if (const uint32_t cb = _dma[kCb]; cb && cb != _vc_bus)
    return by_hand("its DMA channel is somebody's now"), false;
  return true;
}

// As data() reads blocks of function 1, but the DMA empties the controller's buffer, and this thread sleeps meanwhile
void Cyw43Host::dma_read(uint32_t a, void *p, unsigned n) {
  const unsigned count = n / kBlock;
  if (!n || n % kBlock || count > 511 || n > kVcBytes - kVcData)
    fail("a transfer of " + std::to_string(n) + " bytes");
  for (const double e = now_s() + .1; rd(kState) & 3;)
    if (now_s() > e)
      broken(1, "busy before data");
  auto *cb = reinterpret_cast<volatile uint32_t *>(_vc);
  const uint32_t block[6] = {kTi, kFifoBus, _vc_bus + static_cast<uint32_t>(kVcData), n, 0, 0}; // what, from, to, bytes, no stride, none after it
  for (int i = 0; i < 6; i++)
    cb[i] = block[i];
  barrier(); // (the block is in the memory before the channel looks)
  _dma[kCs] = kDmaReset;
  _dma[kCb] = _vc_bus;
  struct Ends { // (however this is left: a channel that still waits would take the data of the next transfer)
    volatile uint32_t *d;
    ~Ends() { d[kCs] = kDmaReset; }
  } ends{_dma};
  _dma[kCs] = kActive | kEnded | 4 | 8u << 16 | 8u << 20 | 1u << 28; // it waits for the controller's first word
  wr(kBlk, count << 16 | kBlock);
  const double t = now_s();
  const uint32_t r5 = command(53, 1u << 28 | 1u << 27 | 1u << 26 | a << 9 | count, 2, true, 1u << 21 | 0x22 | 0x10);
  if (r5 & 0xcb00)
    broken(1, "it refuses a transfer");
  // Asleep for as long as the card's lines take (17.2 MB/s). To wake up late costs nothing: the ring has room for 13 ms at least
  const timespec ts{0, static_cast<long>(n / 17.2e6 * 1e9)};
  ::clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, nullptr);
  const auto stopped = [&](const char *how) {
    const std::string left = std::to_string(_dma[kLen]);
    if (!(rd(kInt) & kErr)) // (else it was the card, and the DMA is as good as before)
      by_hand(how);
    broken(1, "data by DMA: " + left + " bytes left");
  };
  for (unsigned spin = 0; _dma[kCs] & kActive; spin++)
    if (spin % 16 == 15 && ((rd(kInt) & kErr) || now_s() - t > .2))
      stopped("a transfer by DMA does not end");
  if ((_dma[kCs] & kDmaError) || _dma[kLen])
    stopped("a transfer by DMA fails");
  for (const double e = now_s() + .2; !(rd(kInt) & (kDataDone | kErr)) && now_s() < e;) {
  }
  if (const uint32_t i = rd(kInt); (i & kErr) || !(i & kDataDone))
    broken(1, "a transfer fails at its end");
  wr(kInt, kDataDone | 0x30);
  barrier();
  from_device(p, reinterpret_cast<const uint8_t *>(const_cast<const uint64_t *>(_vc)) + kVcData, n);
}

// ---- the chip's memory and registers
void Cyw43Host::window(uint32_t a) {
  if (a >> 15 == _window)
    return;
  _window = ~0u;
  io(true, 1, 0x1000a, a >> 8 & 0x80), io(true, 1, 0x1000b, a >> 16 & 255), io(true, 1, 0x1000c, static_cast<uint8_t>(a >> 24));
  _window = a >> 15;
}

uint32_t Cyw43Host::get32(uint32_t a) {
  uint32_t v = 0;
  window(a), data(false, 1, (a & 0x7fff) | kWord, &v, 4);
  return v;
}
void Cyw43Host::put32(uint32_t a, uint32_t v) { window(a), data(true, 1, (a & 0x7fff) | kWord, &v, 4); }

void Cyw43Host::put16(uint32_t a, uint16_t v) {
  uint32_t w = v;
  window(a), data(true, 1, a & 0x7fff, &w, 2);
}

uint16_t Cyw43Host::get16(uint32_t a) {
  uint32_t w = 0;
  window(a), data(false, 1, a & 0x7fff, &w, 2);
  return static_cast<uint16_t>(w);
}

void Cyw43Host::memory(bool write, uint32_t a, void *p, size_t n) {
  auto *b = static_cast<uint8_t *>(p);
  while (n) {
    const size_t left = 0x8000 - (a & 0x7fff), most = std::min({n, left, size_t{16384}});
    const size_t k = most > kBlock ? most / kBlock * kBlock : most;
    window(a);
    if (!write && k >= 1024 && dma_ours())
      dma_read((a & 0x7fff) | kWord, b, static_cast<unsigned>(k));
    else
      data(write, 1, (a & 0x7fff) | kWord, b, static_cast<unsigned>(k));
    a += static_cast<uint32_t>(k), b += k, n -= k;
  }
}

void Cyw43Host::core_off(uint32_t c) {
  c += kWrap;
  if (!(get32(c + kReset) & 1))
    put32(c + kIoCtl, 3), get32(c + kIoCtl), put32(c + kReset, 1), sleep_us(20);
  put32(c + kIoCtl, 3), get32(c + kIoCtl);
}

void Cyw43Host::core_on(uint32_t c) {
  core_off(c), c += kWrap;
  for (int i = 0; i < 50 && (get32(c + kReset) & 1); i++)
    put32(c + kReset, 0), sleep_us(50);
  put32(c + kIoCtl, 1), get32(c + kIoCtl);
}

// ---- its start
void Cyw43Host::off() {
  _booted = false;
  if (std::system(("pinctrl set " + std::to_string(kWlOn) + " op dl").c_str()) != 0)
    fail("no pinctrl");
}

void Cyw43Host::card() {
  _window = ~0u;
  wr(kC1, 1u << 24), until(kC1, 1u << 24, 0, .1, "its controller does not start");
  wr(kC2, 0), wr(kC0, 0x0f00), wr(kC1, 0xeu << 16), wr(kEn, 0), wr(kMask, ~0u), wr(kInt, ~0u);
  _two_clocks = 6e-6;
  clock(400e3), sleep_us(2000);
  command(0, 0, 0, false);
  uint32_t ocr = command(5, 0, 2, false);
  for (const double e = now_s() + 1; !((ocr = command(5, ocr & 0xffffff, 2, false)) >> 31);)
    if (now_s() > e)
      fail("it does not get ready");
  const uint32_t rca = command(3, 0, 2, true) >> 16;
  command(7, rca << 16, 2, true);
  io(true, 0, 7, static_cast<uint8_t>((io(false, 0, 7) & ~3) | 2)), wr(kC0, rd(kC0) | 2); // four lines
  io(true, 0, 0x13, static_cast<uint8_t>(io(false, 0, 0x13) | 2)), clock(50e6);          // high speed; 41.7 MHz
  lines();                                                                              // (the buffer can hold what was there before)
  io(true, 0, 0x110, kBlock), io(true, 0, 0x111, 0), io(true, 0, 0x210, 0), io(true, 0, 0x211, 2);
  io(true, 0, 2, 2); // function 1
  for (const double e = now_s() + 1; !(io(false, 0, 3) & 2);)
    if (now_s() > e)
      fail("function 1 does not get ready");
  io(true, 1, kClockCsr, 0x08); // the crystal's clock (not with 0x20, which leaves the chip's buses without one)
  for (const double e = now_s() + 1; !(io(false, 1, kClockCsr) & 0x40);)
    if (now_s() > e)
      fail("no clock on it");
  if (const uint32_t id = get32(kChipCommon); (id & 0xffff) != 43439)
    fail("it is a " + std::to_string(id & 0xffff) + ", not a CYW43439");
}

void Cyw43Host::firmware() {
  auto code = installed(".bin");
  faster(code), code.resize((code.size() + 3) & ~size_t{3});
  auto nv = settings(installed(".txt"));
  core_off(kArm), core_on(kRamCore);
  put32(kRamCore + 0x10, 3), put32(kRamCore + 0x44, 0);
  memory(true, 0, code.data(), code.size());
  memory(true, kRam - static_cast<uint32_t>(nv.size()), nv.data(), nv.size());
  std::vector<uint8_t> back(code.size());
  memory(false, 0, back.data(), back.size());
  if (back != code) {
    if (_dma)
      by_hand("what came by DMA was not what is there");
    fail("its firmware does not arrive");
  }
  put32(kSdioCore + 0x20, ~0u); // no old interrupts
  core_on(kArm);                // it runs
  io(true, 1, kClockCsr, 0x10); // the fast clock
  for (const double e = now_s() + 1.5; !(io(false, 1, kClockCsr) & 0x80); sleep_us(1000))
    if (now_s() > e)
      fail("its firmware does not start");
  io(true, 1, kClockCsr, 0x12); // and it stays
  put32(kSdioCore + 0x48, 4u << 16); // the messages' version
  io(true, 0, 2, 6);                 // function 2: messages
  for (const double e = now_s() + 3; !(io(false, 0, 3) & 4); sleep_us(1000))
    if (now_s() > e)
      fail("its firmware does not get ready");
  io(true, 1, 0x10008, 8); // (its watermark)
}

// A message: its length twice (once turned over), number, channel 0, where the request begins; then the request
void Cyw43Host::send(uint32_t cmd, bool set, const void *p, size_t n) {
  std::vector<uint32_t> w((12 + 16 + n + 3) / 4);
  auto *b = reinterpret_cast<uint8_t *>(w.data());
  const uint16_t len = static_cast<uint16_t>(28 + n);
  w[0] = len | static_cast<uint32_t>(static_cast<uint16_t>(~len)) << 16;
  w[1] = _seq++ | 12u << 24;
  w[3] = cmd, w[4] = static_cast<uint32_t>(n), w[5] = static_cast<uint32_t>(++_id) << 16 | (set ? 2 : 0);
  if (n)
    std::memcpy(b + 28, p, n);
  window(kChipCommon), data(true, 2, kWord, w.data(), static_cast<unsigned>(4 * w.size()));
}

std::vector<uint8_t> Cyw43Host::ask(uint32_t cmd, bool set, const std::string &name, const void *p, size_t n, size_t room) {
  std::vector<uint8_t> v(name.begin(), name.end());
  if (!name.empty())
    v.push_back(0);
  v.insert(v.end(), static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + n);
  v.resize(std::max(v.size(), room));
  send(cmd, set, v.data(), v.size());
  for (const double e = now_s() + 2.5; now_s() < e;) {
    if (const uint32_t i = get32(kSdioCore + 0x20) & 0xf0; !i) {
      sleep_us(200);
      continue;
    } else
      put32(kSdioCore + 0x20, i);
    for (;;) { // all that is there: this answer, or what the firmware says by itself
      uint32_t w[16 + 512] = {0};
      auto *b = reinterpret_cast<uint8_t *>(w);
      window(kChipCommon), data(false, 2, kWord, w, 64, true);
      const unsigned len = w[0] & 0xffff;
      if (!len || (len ^ w[0] >> 16) != 0xffff || len > sizeof w)
        break;
      for (unsigned at = 64; at < len; at += 512)
        window(kChipCommon), data(false, 2, kWord, b + at, std::min(512u, (len - at + 3) & ~3u), true);
      const unsigned off = b[7];
      uint32_t h[4];
      if ((b[5] & 15) != 0 || off + 16 > len)
        continue;
      std::memcpy(h, b + off, 16);
      if (h[2] >> 16 != _id)
        continue;
      if (h[2] & 1)
        fail("it refuses the request " + (name.empty() ? std::to_string(cmd) : name) + ": " + std::to_string(static_cast<int32_t>(h[3])));
      return {b + off + 16, b + len};
    }
  }
  fail("no answer to the request " + (name.empty() ? std::to_string(cmd) : name));
}

std::string Cyw43Host::version() {
  const auto v = ask(262, false, "ver", nullptr, 0, 256);
  return {v.begin(), std::find_if(v.begin(), v.end(), [](uint8_t c) { return c < ' '; })};
}

void Cyw43Host::poke() { send(1, false, "\0\0\0", 4); }

void Cyw43Host::boot() {
  Turn t(*this);
  map(), dma_open(), off(), sleep_us(50000);
  if (std::system(("pinctrl set " + std::to_string(kWlOn) + " op dh").c_str()) != 0)
    fail("no pinctrl");
  sleep_us(150000);
  _seq = 0xff, _id = 0;
  card(), firmware();
  // What is allowed on which channel, in pieces; then its radio on, and never asleep
  const auto clm = installed(".clm_blob");
  for (size_t at = 0; at < clm.size();) {
    const size_t k = std::min<size_t>(400, clm.size() - at);
    std::vector<uint8_t> d(12 + k);
    d[0] = static_cast<uint8_t>((at ? 0 : 2) | (at + k == clm.size() ? 4 : 0)), d[1] = 0x10, d[2] = 2;
    d[4] = static_cast<uint8_t>(k), d[5] = static_cast<uint8_t>(k >> 8);
    std::copy_n(clm.begin() + static_cast<long>(at), k, d.begin() + 12);
    ask(263, true, "clmload", d.data(), d.size()), at += k;
  }
  const uint32_t none = 0;
  ask(263, true, "mpc", &none, 4), ask(2, true, "", nullptr, 0), ask(86, true, "", &none, 4);
  _booted = true;
}

} // namespace wsdr
