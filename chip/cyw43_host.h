// SPDX-License-Identifier: GPL-2.0-only
// A CYW43439 on SDIO without a driver of ours in the kernel: its SD host controller (the Cardputer Zero's "mmcnr", BCM2835's Arasan) is
// driven from here, by UIO; and the chip is started with the firmware that is installed. After tools/sdr-up.sh; root.
// How the chip is started and spoken to is as in Linux's brcmfmac (ISC, Broadcom).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace wsdr {

class Cyw43Host {
public:
  static Cyw43Host &the(); // there is one
  // The chip off and on, its firmware (at 164 MHz in place of 82) loaded and started, its radio up. Some 0.5 s. Throws
  void boot();
  void off(); // no power
  bool booted() const { return _booted; }
  void lost() { _booted = false; } // it does not answer as it should: the next one to open it starts it anew

  // One at a time: for several of these in a row, hold it. A long read gives way in between (give_way())
  class Turn {
  public:
    explicit Turn(Cyw43Host &h) : _h(h) { _h._wait++, _h._m.lock(), _h._wait--; }
    ~Turn() { _h._m.unlock(); }
    Turn(const Turn &) = delete;
    Turn &operator=(const Turn &) = delete;

  private:
    Cyw43Host &_h;
  };
  uint32_t get32(uint32_t addr);
  uint16_t get16(uint32_t addr);
  void put32(uint32_t addr, uint32_t v);
  void put16(uint32_t addr, uint16_t v);
  void memory(bool write, uint32_t addr, void *data, size_t bytes); // whole words
  // For a long one in pieces: whoever waits for a turn has it first
  void give_way() const;
  void rest(int us); // in one's turn: lets others have it so long
  void poke();                                                      // a request to the firmware whose answer nobody waits for
  std::string version();
  static bool tidy(); // what a run left behind that was killed (its DMA); false: it is still there. Before the chip is given back to the Wi-Fi
  static std::vector<uint8_t> installed(const std::string &end); // the Wi-Fi firmware's file with that end

private:
  friend class Turn;
  Cyw43Host() = default;
  volatile uint32_t *_r = nullptr;
  double _two_clocks = 6e-6;
  uint32_t _window = ~0u;
  bool _booted = false;
  uint8_t _seq = 0xff;
  uint16_t _id = 0;
  std::mutex _m;
  std::atomic<int> _wait{0};

  // Long reads by the SoC's DMA, not by this CPU
  volatile uint32_t *_dma = nullptr; // its channel; none: by hand
  volatile uint64_t *_vc = nullptr;  // memory of the VideoCore's: a control block, then the data
  uint32_t _vc_bus = 0;
  bool _by_hand = false; // there is no DMA to be had
  void dma_open();
  bool dma_ours();
  void by_hand(const char *why);
  void dma_read(uint32_t a, void *p, unsigned n);
  void map();
  uint32_t rd(int a) const { return _r[a / 4]; }
  void wr(int a, uint32_t v);
  void until(int a, uint32_t mask, uint32_t want, double secs, const char *what);
  void clock(double hz);
  void lines(); // the controller's command and data lines anew
  [[noreturn]] void broken(int fn, const std::string &why);
  uint32_t command(int n, uint32_t arg, int resp, bool check, uint32_t mode = 0);
  uint8_t io(bool write, int fn, uint32_t a, uint8_t v = 0);
  void data(bool write, int fn, uint32_t a, void *p, unsigned n, bool fixed = false);
  void window(uint32_t a);
  void core_off(uint32_t core);
  void core_on(uint32_t core);
  void card();
  void firmware();
  void send(uint32_t cmd, bool set, const void *p, size_t n);
  std::vector<uint8_t> ask(uint32_t cmd, bool set, const std::string &name, const void *p, size_t n, size_t back = 0);
};

} // namespace wsdr
