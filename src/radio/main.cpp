// SPDX-License-Identifier: GPL-2.0-only
// The radio: a program of its own because it needs root. packaging/elrs-radio.sh starts it once the board's Wi-Fi chip is in SDR mode,
// and gives the Wi-Fi back after it. The app (src/app) tells it what to do; it can do without a screen as well.
//   elrs-radio [--usb TTY] [--uart TTY] [--dry]
//   in, lines:  "phrase TEXT"   first of all
//               "mode off|rx|tx"
//               "source keys|usb|uart", "stages 1|2|4|8"   the transmitter's; they count from the next "mode tx" on
//               "keys CH1 CH2 CH3 CH4 AUX"   0..1023 each; AUX: bit 0 AUX1 .. bit 7 AUX8. At least 3 a second, or it stops sending
//               "uart off|BAUD"
//               the end of the input is the end of the program
//   (each "mode" is a new start: after a new phrase say it again)
//   out, lines: "state off|searching|locked|waiting|starting|sending"
//               "link RATE QUALITY READ SENT TLM CLOCK_PPM GAIN DBM CFO_KHZ CHANNEL"   twice a second while locked
//               "ch CH1 .. CH12"   25 a second: the channels (CRSF's numbers) that came in, or go out
//               "tx SECONDS EMPTY TEMP"   twice a second; "done SLOTS SENT EMPTY LATE TEMP_MOST" after each time on the air
//               "ports ..." (ports.h), "error TEXT" (the mode is off then)
// The channels also go out of both serial ports as CRSF: at once, and only as long as packets come in.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <deque>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>

#include "cyw43.h"
#include "cyw43_tx.h"
#include "packet.h"
#include "ports.h"

namespace studio {
std::mutex &fftw_plan_mutex() { // (elrs.cpp asks for it)
  static std::mutex m;
  return m;
}
} // namespace studio

using namespace studio::elrs;

namespace {
enum class Doing { Off, Rx, Tx };
std::atomic<bool> g_stop{false}, g_dry{false};
std::atomic<Doing> g_mode{Doing::Off};
std::atomic<unsigned> g_turn{0}; // goes up with each "mode": the same mode again is a new start too, maybe with another phrase

struct Orders { // what the app has said last
  std::mutex m;
  std::string phrase, source = "keys";
  int stages = 2;
  crsf::Channels keys = crsf::at_rest();
  double keys_at = -1e9;
} g_orders;

void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
void before_others() { // before everything else that wants a CPU
  const sched_param p{.sched_priority = 10};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &p);
}
bool on(Doing m, unsigned turn) { return !g_stop && g_mode == m && g_turn == turn; }
void give_up(unsigned turn) { // unless something else has been asked for since
  if (g_turn == turn)
    g_mode = Doing::Off;
}
void say_channels(const crsf::Channels &c) {
  std::string l = "ch";
  for (int i = 0; i < 12; i++)
    l += " " + std::to_string(c[static_cast<size_t>(i)]);
  std::puts(l.c_str());
}

// Keeps the packets inside the 8 bits. Searching, it does not know how strong they will be: near, far and beside the board in
// turns, each for longer than the 3.2 s a 50 Hz link takes to come back to the sync channel.
class Gain {
public:
  static constexpr int kMost = 26, kNear = 14, kBeside = 6;
  int step = kNear;

  bool searching(double t) {
    if (_since < 0)
      _since = t;
    if (t - _since < 3.6)
      return false;
    _since = t, step = step == kNear ? kMost : step == kMost ? kBeside : kNear;
    return true;
  }
  bool slot(const Follower::Slot &s) {
    _since = -1;
    if (s.telemetry)
      return false;
    if (s.ok) {
      _missed = 0, _last = s.dbfs, _sum += s.dbfs;
      if (++_n < 8)
        return false;
      const float mean = _sum / static_cast<float>(_n);
      _n = 0, _sum = 0;
      return mean > -9 ? to(step - 2) : mean < -27 ? to(step + 2) : false;
    }
    if (++_missed < 10)
      return false;
    _missed = 0; // too strong, or too weak
    return to(_last > -14 ? step - 4 : step + 4);
  }

private:
  double _since = -1;
  int _n = 0, _missed = 0;
  float _sum = 0, _last = -20;
  bool to(int s) {
    s = std::max(2, std::min(s, kMost));
    const bool other = s != step;
    step = s;
    return other;
  }
};

// The chip's samples in order, taken by a thread that does nothing else (the chip holds 26 ms)
class Reader {
public:
  explicit Reader(wsdr::Cyw43Rx &rx) : _t([this, &rx] {
    const sched_param p{.sched_priority = 10}; // before everything else that wants a CPU
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &p);
    try {
      while (!_stop) {
        std::vector<int8_t> b(32768);
        b.resize(rx.read(b.data(), b.size()));
        std::lock_guard<std::mutex> l(_m);
        if (_held > 20000000) // (2 s)
          throw std::runtime_error("this CPU does not keep up");
        _held += b.size(), _q.push_back(std::move(b)), _cv.notify_one();
      }
    } catch (const std::exception &e) {
      std::lock_guard<std::mutex> l(_m);
      _error = e.what(), _cv.notify_one();
    }
  }) {}
  ~Reader() { _stop = true, _t.join(); }
  std::vector<int8_t> next() { // empty: nothing for 0.2 s
    std::unique_lock<std::mutex> l(_m);
    _cv.wait_for(l, std::chrono::milliseconds(200), [this] { return !_q.empty() || !_error.empty(); });
    if (_q.empty()) {
      if (!_error.empty())
        throw std::runtime_error(_error);
      return {};
    }
    std::vector<int8_t> b = std::move(_q.front());
    _q.pop_front(), _held -= b.size();
    return b;
  }

private:
  std::mutex _m;
  std::condition_variable _cv;
  std::deque<std::vector<int8_t>> _q;
  size_t _held = 0;
  std::string _error;
  std::atomic<bool> _stop{false};
  std::thread _t; // (last: it uses the others)
};

void receive(const std::string &phrase, unsigned turn, Ports &ports, double &since) { // since: when the samples began to come
  const Uid uid = uid_of_phrase(phrase);
  const uint16_t seed = link_seed(uid);
  wsdr::Cyw43Config c;
  c.centres_mhz.clear();
  for (int k = 0; k < kChannels; k++)
    c.centres_mhz.push_back(2400 + k); // (whole MHz: a channel's centre is 0.4 above)
  Gain gain;
  c.first = kSyncChannel, c.gain = gain.step;
  Follower link(uid, wsdr::Cyw43Rx::kFs, 0.4e6);
  Unpacker unpack;
  wsdr::Cyw43Rx rx;
  rx.start(c);
  since = now_s();
  Reader reader(rx);
  std::puts("state searching");
  std::vector<std::complex<float>> x;
  std::vector<Follower::Slot> slots;
  std::vector<Follower::Hop> hops;
  double told = 0, shown = 0, linked = 0;
  bool locked = false;
  Follower::Slot last;
  while (on(Doing::Rx, turn)) {
    const auto b = reader.next();
    x.resize(b.size() / 2);
    for (size_t i = 0; i < x.size(); i++)
      x[i] = {static_cast<float>(b[2 * i]) / 128, static_cast<float>(b[2 * i + 1]) / 128};
    slots.clear(), hops.clear();
    link.feed(x.data(), x.size(), slots, hops);
    for (const auto &h : hops) // (never more than the chip's queue holds: Follower::kMaxAhead)
      h.at ? void(rx.hop_at(h.at, h.channel)) : rx.hop_now(h.channel);
    const double t = now_s();
    const auto st = link.status();
    // (dBm: from one access point's level as its own driver gave it; good to some 5 dB)
    const auto dbm = [&] { return static_cast<double>(last.dbfs) - 3 * (gain.step - 14) - 36; };
    bool change = !st.locked && gain.searching(t);
    for (const auto &s : slots) {
      const bool other = gain.slot(s);
      change |= other;
      if (!s.ok)
        continue;
      last = s;
      crsf::Channels ch;
      if (s.type != kSticks || !unpack.packet(s.bytes, s.nonce, st.tlm_ratio, seed, ch))
        continue;
      // 15 and 16 as ExpressLRS's receivers have them: quality 0 to 100 %, level -117 to -50 dBm
      ch[12] = ch[13] = crsf::kMid;
      ch[14] = static_cast<uint16_t>(crsf::kLow + st.quality * (crsf::kHigh - crsf::kLow) / 100);
      ch[15] = static_cast<uint16_t>(crsf::kLow + std::clamp((dbm() + 117) / 67, 0.0, 1.0) * (crsf::kHigh - crsf::kLow));
      ports.send(crsf::channels_frame(ch));
      if (t - shown > 0.035)
        say_channels(ch), shown = t;
    }
    if (change)
      rx.set_gain(gain.step);
    if (st.locked != locked) {
      locked = st.locked, std::puts(locked ? "state locked" : "state searching"), told = linked = 0;
      unpack.forget();
    }
    if (t - linked > 0.2) // (without a link too: quality 0)
      ports.send(crsf::link_frame(locked ? crsf::Link{static_cast<int>(dbm()), st.quality, st.rate_hz} : crsf::Link{})), linked = t;
    if (locked && t - told > 0.5) {
      std::printf("link %d %d %llu %llu %d %.1f %d %.0f %.1f %d\n", st.rate_hz, st.quality, static_cast<unsigned long long>(st.read), static_cast<unsigned long long>(st.sent),
                  st.tlm_ratio, st.clock_ppm, gain.step, dbm(), static_cast<double>(last.cfo_hz) / 1e3, last.channel);
      told = t;
    }
  }
  rx.stop(); // (the reader's last read ends by itself then)
}

void transmit(const std::string &phrase, unsigned turn, Ports &ports, double &since) {
  constexpr unsigned kAhead = 2;   // packets made before their time: 20 ms of delay each
  constexpr unsigned kGoodbye = 15; // packets that say disarmed, before it goes off the air
  constexpr double kFresh = 0.5;   // seconds an input may be silent
  std::string source;
  wsdr::Cyw43TxConfig cfg;
  {
    std::lock_guard<std::mutex> l(g_orders.m);
    source = g_orders.source, cfg.stages = g_orders.stages;
  }
  const int port = source == "usb" ? Ports::Usb : source == "uart" ? Ports::Uart : -1;
  const auto sticks = [&](crsf::Channels &c) {
    if (source != "keys")
      return ports.newest(static_cast<Ports::Which>(port), kFresh, c);
    std::lock_guard<std::mutex> l(g_orders.m);
    c = g_orders.keys;
    return now_s() - g_orders.keys_at < kFresh;
  };
  Packer pack(phrase);
  cfg.los_mhz = pack.los(), cfg.slot_us = pack.mode().slot_us, cfg.dry = g_dry, cfg.go_on = [turn] { return on(Doing::Tx, turn); };
  Packer::tones(cfg.tones, cfg.picks);
  uint8_t bytes[kBytes];
  uint32_t words[wsdr::Cyw43Tx::kWords];
  before_others();
  while (on(Doing::Tx, turn)) {
    // It goes on the air disarmed: with sticks there, and AUX1 low
    crsf::Channels c;
    std::puts("state waiting");
    for (double shown = 0; on(Doing::Tx, turn) && !(sticks(c) && c[4] <= crsf::kMid); sleep_ms(5))
      if (now_s() - shown > 0.04 && sticks(c))
        say_channels(c), shown = now_s();
    if (!on(Doing::Tx, turn))
      break;
    std::puts("state starting");
    std::vector<uint32_t> first;
    for (unsigned k = 0; k < kAhead; k++)
      pack.packet(k, crsf::at_rest(), bytes, words), first.insert(first.end(), words, words + wsdr::Cyw43Tx::kWords);
    wsdr::Cyw43Tx tx;
    if (!tx.start(cfg, first))
      break;
    since = now_s();
    std::puts("state sending");
    unsigned queued = kAhead, last = 0;
    double told = 0, shown = 0;
    bool safe = false; // sticks with AUX1 low have been seen since it began, and since the last silence: only then they count
    for (;; sleep_ms(3)) {
      const auto st = tx.status();
      if (st.ended || (last && st.slot >= last))
        break;
      if (!last && !on(Doing::Tx, turn))
        last = std::max(queued, st.slot + 1) + kGoodbye;
      bool there = sticks(c);
      safe = there && (safe || c[4] <= crsf::kMid);
      there = safe;
      if (last)
        c = crsf::at_rest(), there = true;
      queued = std::max(queued, st.slot + 1); // (slots that went by empty are gone)
      while (there && queued < st.slot + kAhead && (!last || queued < last)) { // no sticks: nothing is sent, and after a second the chip ends it
        pack.packet(queued, c, bytes, words), tx.packet(queued, words), queued++;
        ports.send(crsf::channels_frame(c), port); // (not to where they come from: an echo there would keep them alive for ever)
      }
      const double t = now_s();
      if (there && t - shown > 0.035)
        say_channels(c), shown = t;
      if (t - told > 0.5)
        std::printf("tx %.0f %d %d\n", st.slot * cfg.slot_us / 1e6, there ? 0 : 1, st.temp), told = t;
    }
    const auto r = tx.stop();
    std::printf("done %u %u %u %u %d\n", r.slots, r.sent, r.empty, r.late, r.temp_most);
    using R = wsdr::Cyw43Tx::Report;
    if (r.why == R::Hot || r.why == R::NoSensor || r.why == R::Other || r.faults) {
      give_up(turn);
      std::puts(r.why == R::Hot ? "error the chip is too hot: let it cool down" : r.why == R::NoSensor ? "error the chip's temperature sensor does not answer" : "error the chip's program failed");
    }
  }
}

void order(const std::string &l, Ports &ports) {
  std::istringstream in(l);
  std::string what, v;
  in >> what;
  if (what == "phrase") {
    std::lock_guard<std::mutex> g(g_orders.m);
    g_orders.phrase = l.size() > 7 ? l.substr(7) : "";
  } else if (what == "keys") {
    int s[4], aux;
    if (!(in >> s[0] >> s[1] >> s[2] >> s[3] >> aux))
      return;
    std::lock_guard<std::mutex> g(g_orders.m);
    for (size_t i = 0; i < 4; i++)
      g_orders.keys[i] = static_cast<uint16_t>(crsf::kMin + (std::clamp(s[i], 0, 1023) * (crsf::kMax - crsf::kMin) + 511) / 1023);
    for (size_t i = 0; i < 8; i++)
      g_orders.keys[4 + i] = aux >> i & 1 ? crsf::kHigh : crsf::kLow;
    g_orders.keys_at = now_s();
  } else if (in >> v) {
    if (what == "mode")
      g_mode = v == "rx" ? Doing::Rx : v == "tx" ? Doing::Tx : Doing::Off, g_turn++;
    else if (what == "uart")
      v == "off" ? ports.uart(false, 420000) : ports.uart(true, std::clamp(std::atoi(v.c_str()), 9600, 4000000));
    std::lock_guard<std::mutex> g(g_orders.m);
    if (what == "source" && (v == "keys" || v == "usb" || v == "uart"))
      g_orders.source = v;
    else if (const int n = std::atoi(v.c_str()); what == "stages" && (n == 1 || n == 2 || n == 4 || n == 8))
      g_orders.stages = n;
  }
}

// Is there still somebody at the other end of the input? (--wanted, for the script: what is in the pipe stays there)
bool wanted() {
  pollfd p{0, POLLIN, 0};
  return ::poll(&p, 1, 0) < 0 || !(p.revents & (POLLHUP | POLLERR | POLLNVAL));
}
} // namespace

int main(int argc, char **argv) {
  std::string usb, uart;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == "--wanted")
      return wanted() ? 0 : 1;
    else if (a == "--dry")
      g_dry = true;
    else if (a == "--usb" && i + 1 < argc)
      usb = argv[++i];
    else if (a == "--uart" && i + 1 < argc)
      uart = argv[++i];
    else
      return std::fprintf(stderr, "elrs-radio [--usb TTY] [--uart TTY] [--dry], and orders on its input: see src/radio/main.cpp\n"), 2;
  }
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::signal(SIGPIPE, SIG_IGN);
  for (const int s : {SIGTERM, SIGINT, SIGHUP})
    std::signal(s, [](int) { g_stop = true; });
  Ports ports(usb, uart);
  // From here on it ends by _exit(): exit() would wait for the lock on the input that the first thread holds while it reads
  std::thread([&ports] {
    for (std::string l; std::getline(std::cin, l);)
      order(l, ports);
    g_stop = true; // the app is gone, or done with it
    sleep_ms(3000); // (a start that does not succeed goes on for half a minute: not waited for)
    ports.end(), ::_exit(0);
  }).detach();
  std::thread([&ports] {
    before_others();
    std::string said;
    for (double at = 0;; sleep_ms(2)) {
      ports.poll();
      if (now_s() - at < 0.25)
        continue;
      at = now_s();
      if (const std::string s = ports.status(); s != said)
        std::puts(s.c_str()), said = s;
    }
  }).detach();
  int failed = 0;
  bool off = false;
  while (!g_stop) {
    const unsigned turn = g_turn; // (first: what comes after it is noticed)
    const Doing m = g_mode;
    if (m == Doing::Off) {
      if (!off)
        std::puts("state off");
      off = true, failed = 0, sleep_ms(10);
      continue;
    }
    off = false;
    double since = 0; // (a start alone can take 10 s to fail)
    try {
      std::string phrase;
      {
        std::lock_guard<std::mutex> l(g_orders.m);
        phrase = g_orders.phrase;
      }
      if (phrase.empty())
        give_up(turn), throw std::runtime_error("no binding phrase");
      if (m == Doing::Rx)
        receive(phrase, turn, ports, since);
      else
        std::thread([&] { // (its priority ends with it)
          try {
            transmit(phrase, turn, ports, since);
          } catch (const std::exception &e) {
            give_up(turn); // it never goes on the air again by itself
            std::printf("error %s\n", e.what());
          }
        }).join();
    } catch (const std::exception &e) {
      failed = since > 0 && now_s() - since > 10 ? 1 : failed + 1;
      if (failed == 3)
        give_up(turn);
      if (g_mode == Doing::Off || failed == 3)
        std::printf("error %s\n", e.what());
      else
        std::puts("state starting"), sleep_ms(500);
    }
  }
  std::fflush(stdout), ports.end(), ::_exit(0);
}
