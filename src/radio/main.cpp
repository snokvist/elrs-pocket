// SPDX-License-Identifier: GPL-2.0-only
// The radio: a program of its own because it needs root. packaging/elrs-radio.sh starts it once the board's Wi-Fi chip is in SDR mode,
// and gives the Wi-Fi back after it. The app (src/app) tells it what to do; it can do without a screen as well.
//   elrs-radio [--usb TTY] [--uart TTY] [--top FILE] [--dry]      FILE: a 1 in it switches the top connector's 5 V output on
//   in, lines:  "phrase TEXT"   first of all
//               "version 3|4"   ExpressLRS's, for both modes; from the next "mode" on
//               "mode off|rx|tx"
//               "source keys|usb|uart", "stages 1|2|4|8", "rate 50|100|150|250|333|500", "answers on|off"   the transmitter's; they count from the next "mode tx" on
//               "answer on|off"   "mode rx" answers the radio, so that it shows a connection: IT SENDS THEN, with as much power as "stages" says. From the next "mode rx" on
//               "keys CH1 CH2 CH3 CH4 AUX"   0..1023 each; AUX: bit 0 AUX1 .. bit 7 AUX8. At least 3 a second, or it stops sending
//               "uart off|BAUD"
//               "top on|off"   the UART on the top connector as well: THAT PUTS 5 V ON ITS PIN 6, as long as the UART is on
//               "models none|N .."   whose sticks "mode rx" hands on when the radio's Model Match is on; at once
//               the end of the input is the end of the program
//   (each "mode" is a new start: after a new phrase say it again)
//   out, lines: "state off|searching|locked|other|waiting|starting|sending"   other: the link is there, but for a model that is not among "models"
//               "model N|none"   before "state locked" and "other", and when it changes: the radio's, by its Model Match (none: it is off)
//               "link RATE QUALITY READ SENT TLM CLOCK_PPM GAIN DBM CFO_KHZ CHANNEL"   twice a second while locked
//               "answering SENT LEFT TEMP"   twice a second while it answers the radio; LEFT: left out (they came too late, or the oscillator was not in tune); "answering hot": none until it has cooled down; "answering failed": no more
//               "ch CH1 .. CH12"   25 a second: the channels (CRSF's numbers) that came in, or go out
//               "tx SECONDS EMPTY TEMP"   twice a second; "done SLOTS SENT EMPTY LATE TEMP_MOST NEWEST" after each time on the air
//               "back QUALITY DBM SNR DOWN_QUALITY DOWN_DBM GAIN READ OF MODEL" 4 a second while the receiver's answers come in (the first three are
//               what it says about us; MODEL 0: it is set to a model, and does not hand our sticks on), "back none" when they do not; nothing when none are asked for
//               "battery VOLTS AMPS MAH PERCENT", "gps SATELLITES KMH METRES", "flies MODE" when the receiver's flight controller has said it
//               "ports ..." (ports.h), "error TEXT" (the mode is off then)
// The channels also go out of both serial ports as CRSF: at once, and only as long as packets come in, for a model they may be from.
// Everything between a serial port and the air runs before all other programs, and waits for nothing but the packet's own time.
#include <malloc.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <fcntl.h>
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
std::atomic<uint64_t> g_models{0}; // bit N: model N's sticks are wanted
std::atomic<unsigned> g_turn{0}; // goes up with each "mode": the same mode again is a new start too, maybe with another phrase

struct Orders { // what the app has said last
  std::mutex m;
  std::string phrase, source = "keys";
  int stages = 2, rate = 50, ota = 3;
  crsf::Channels keys = crsf::at_rest();
  double keys_at = -1e9;
  bool answers = true, answer = false;
} g_orders;

void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
void sleep_until(double t) { // (now_s()'s clock)
  std::this_thread::sleep_until(std::chrono::steady_clock::time_point(std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(t))));
}
// This thread before everything else that wants a CPU; of ours, the higher number first.
// Programs it starts are ordinary ones
constexpr int kSamples = 40, kPackets = 39, kSerial = 38, kDecode = 30;
void before_others(int how) {
  const sched_param p{.sched_priority = how};
  pthread_setschedparam(pthread_self(), SCHED_FIFO | SCHED_RESET_ON_FORK, &p);
}
void as_others() {
  const sched_param p{};
  pthread_setschedparam(pthread_self(), SCHED_OTHER, &p);
}
void no_waiting() { // no memory that has to be fetched first, and no CPU that has to wake up from deep sleep
  ::mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT);
  ::mallopt(M_TRIM_THRESHOLD, 1 << 28), ::mallopt(M_MMAP_THRESHOLD, 1 << 25); // what is freed stays ours: to get it anew can take milliseconds
  static const int fd = ::open("/dev/cpu_dma_latency", O_WRONLY | O_CLOEXEC); // (as long as it is open)
  const int32_t us = 0;
  if (fd >= 0 && ::write(fd, &us, sizeof us) < 0)
    ::close(fd);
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
    if (s.telemetry || s.doubtful)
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

  // What was heard was as strong as it can get. Twice in a row it is no stray burst of somebody's Wi-Fi: down at once. (An answer comes only
  // four times a second at 500 Hz: ten of them missed is a long time.) Not when a receiver is there that is weaker: then it is somebody else
  bool over(bool is, bool there) {
    _over = is && (!there || _last > -14) ? _over + 1 : 0;
    if (_over < 2)
      return false;
    _over = _n = _missed = 0, _sum = 0, _since = -1;
    return to(step - 4);
  }

private:
  double _since = -1;
  int _n = 0, _missed = 0, _over = 0;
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
    before_others(kSamples);
    std::vector<int8_t> room(32768); // it waits for 8192, 0.8 ms, and gives more only once behind: each read takes nearly as long, so nothing else catches up
    try {
      while (!_stop) {
        const size_t n = rx.read(room.data(), room.size());
        std::lock_guard<std::mutex> l(_m);
        if (_held > 20000000) // (2 s)
          throw std::runtime_error("this CPU does not keep up");
        for (size_t i = 0; i < n; i += 8192) // (the follower gets no more at once than it always has)
          _q.emplace_back(room.begin() + static_cast<long>(i), room.begin() + static_cast<long>(std::min(n, i + 8192)));
        _held += n, _cv.notify_one();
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

// What the chip is told, by a thread of its own: each command waits for the bus, about a ms while the samples come. At 500 Hz that would be a quarter of the
// time, and reading the packets takes 0.7 of it. Answers go before hops, which are said long ahead; else in this order
class Commands {
public:
  Commands() : _t([this] {
    before_others(kPackets);
    std::unique_lock<std::mutex> l(_m);
    try {
      while (_cv.wait(l, [this] { return _stop || !_answers.empty() || !_hops.empty(); }), !_stop) {
        auto &q = _answers.empty() ? _hops : _answers;
        const auto what = std::move(q.front());
        q.pop_front(), l.unlock(), what(), l.lock();
      }
    } catch (const std::exception &e) {
      l.lock(), _error = e.what();
    }
  }) {}
  ~Commands() { end(); }
  void hop(std::function<void()> what) { add(_hops, std::move(what)); }
  void answer(std::function<void()> what) { add(_answers, std::move(what)); }
  void check() { // throws what went wrong
    std::lock_guard<std::mutex> l(_m);
    if (!_error.empty())
      throw std::runtime_error(_error);
  }
  void end() { // what has not been said yet is dropped
    { std::lock_guard<std::mutex> l(_m); _stop = true, _cv.notify_one(); }
    if (_t.joinable())
      _t.join();
  }

private:
  using Queue = std::deque<std::function<void()>>;
  void add(Queue &q, std::function<void()> what) {
    std::lock_guard<std::mutex> l(_m);
    if (q.size() >= 100 && _error.empty()) // (0.2 s at least)
      _error = "the chip does not keep up";
    q.push_back(std::move(what)), _cv.notify_one();
  }
  std::mutex _m;
  std::condition_variable _cv;
  Queue _answers, _hops;
  std::string _error;
  bool _stop = false;
  std::thread _t; // (last: it uses the others)
};

// What receive() answers, and when: in the slots that the radio leaves free. As a real receiver it begins shortly before the slot does, but not before the
// chip can have turned round after the packet before it
class Answering {
public:
  Answering(const std::string &phrase, int ota, wsdr::Cyw43Rx &rx, Commands &commands) : _ota(ota), _rx(rx), _commands(commands), _says(phrase, ota) {
    std::lock_guard<std::mutex> l(g_orders.m);
    _cfg.los_mhz = _says.los(), _cfg.stages = g_orders.stages, _cfg.dry = g_dry;
    Packer::tones(_cfg.tones, _cfg.picks);
  }
  const wsdr::Cyw43Answers &config() const { return _cfg; }
  // What the follower says
  void heard(const Follower::Status &st, const std::vector<Follower::Slot> &slots, const std::vector<Follower::Hop> &hops) {
    if (st.locked && st.locks != _locks) // (a radio whose counter went on is a new link at once: the last answer given before can still be on its way, so _given stays)
      _locks = st.locks, _says.rate(st.rate_hz), _rx.answers_head(_says.head()), _on = {{0, Follower::waits_on(_ota)}}, _last = {}, _good = 0;
    for (const auto &h : hops) {
      if (!h.at) // (at once, and those before it are void)
        _on.clear();
      _on.push_back({h.at, h.channel});
    }
    for (const auto &s : slots) {
      _last = s;
      if (surely_the_radio(s, _ota))
        _good = s.at, _says.heard(s.at, mode_for(st.rate_hz)->bytes == kFullBytes ? s.full : s.bytes, s.nonce, st.tlm_ratio, !s.switches);
    }
    while (_on.size() > 1 && _on[1].at < _last.at)
      _on.pop_front();
  }
  // The answers whose time is near. n: samples so far
  void answer(const Follower::Status &st, uint64_t n, const Answerer::How &how, Ports &ports) {
    for (crsf::Frame f; ports.says(f);)
      _says.say(f);
    if (st.tlm_ratio < 2 || !_last.at || !_good || n > _good + static_cast<uint64_t>(0.5 * kFs)) // (none while nothing comes in)
      return;
    const Mode &m = *mode_for(st.rate_hz);
    const double slot = m.slot_us * 1e-6 * kFs * (1 + st.clock_ppm * 1e-6), silence = slot - m.burst_s() * kFs, now = static_cast<double>(n);
    for (int j = st.tlm_ratio - _last.nonce % st.tlm_ratio;; j += st.tlm_ratio) {
      const double at = static_cast<double>(_last.at) + j * slot, begins = std::max(at - silence + kAfter * kFs, at - kBefore * kFs);
      if (begins > now + kAhead * kFs)
        break;
      if (begins < now + kLate * kFs || begins < static_cast<double>(_given) + slot)
        continue;
      int channel = -1;
      for (const auto &h : _on)
        if (static_cast<double>(h.at) <= at)
          channel = h.channel;
      uint8_t b[kFullBytes];
      Packer::Packet p;
      _says.answer(static_cast<uint64_t>(at), channel, static_cast<uint8_t>(_last.nonce + j), how, b, p);
      _given = static_cast<uint64_t>(begins);
      _commands.answer([this, at = _given, p] { _rx.answer_at(at, p); });
    }
  }
  void say() { // twice a second
    const auto s = _rx.stats();
    if (s.failed || s.temp >= _cfg.hot)
      std::puts(s.failed ? "answering failed" : "answering hot");
    else
      std::printf("answering %u %u %d\n", s.sent, s.left, s.temp);
    if (std::getenv("ELRS_TIMES"))
      std::fprintf(stderr, "answers: ready after %.0f us, to spare %.0f, back %.0f\n", s.ready_us, s.spare_us, s.back_us);
  }

private:
  static constexpr double kFs = wsdr::Cyw43Rx::kFs;
  // s. kAfter: from the end of the packet before; kBefore: the slot (a real one: 0.2 ms); kAhead, kLate: from when to when it is handed to the chip, by the samples
  // that have come in, which are some 2 ms old
  static constexpr double kAfter = wsdr::Cyw43Rx::kTurn + 0.05e-3, kBefore = 0.25e-3, kAhead = 12e-3, kLate = 4e-3;
  const int _ota;
  wsdr::Cyw43Rx &_rx;
  Commands &_commands;
  wsdr::Cyw43Answers _cfg;
  Answerer _says;
  std::deque<Follower::Hop> _on; // which channel, from which sample on
  Follower::Slot _last;
  unsigned _locks = 0;
  uint64_t _given = 0, _good = 0; // where the last answer begins, and the last packet that was read
};

// Samples that the chip left out without a word: a packet they are missing from is damaged. Its filter program says it only once it has stopped, and how often,
// not when; and each answer clears its count, as sending uses the same memory. The CPU's count is of the whole time
void say_left_out(wsdr::Cyw43Rx &rx, bool answers) {
  try {
    const auto s = rx.stats();
    const int ring = answers ? 1024 : 4096;
    const char *since = s.sent || s.left ? " since the last answer" : "";
    if (!s.chip_behind) // (it is always some samples behind)
      std::fprintf(stderr, "receive: samples left out by the filter: not known%s; by the CPU: %u times, at most %u of %d behind\n", since, s.move_late, s.move_behind, ring);
    else
      std::fprintf(stderr, "receive: samples left out by the filter: %u times%s, at most %u of %d behind; by the CPU: %u times, at most %u of %d behind\n", s.chip_late, since,
                   s.chip_behind, ring, s.move_late, s.move_behind, ring);
  } catch (const std::exception &e) { // (RECEIVE has ended well all the same)
    std::fprintf(stderr, "receive: samples left out: not known, %s\n", e.what());
  }
}

void receive(const std::string &phrase, unsigned turn, Ports &ports, double &since) { // since: when the samples began to come
  bool answers;
  int ota;
  {
    std::lock_guard<std::mutex> l(g_orders.m);
    answers = g_orders.answer, ota = g_orders.ota;
  }
  const Uid uid = uid_of_phrase(phrase);
  const uint16_t seed = link_seed(uid, ota);
  wsdr::Cyw43Config c;
  c.centres_mhz.clear();
  for (int k = 0; k < kChannels; k++)
    c.centres_mhz.push_back(2400 + k); // (whole MHz: a channel's centre is 0.4 above)
  Gain gain;
  c.first = Follower::waits_on(ota), c.gain = gain.step;
  Follower link(uid, wsdr::Cyw43Rx::kFs, 0.4e6, ota);
  Unpacker unpack(ota);
  wsdr::Cyw43Rx rx;
  std::unique_ptr<Answering> answering; // (goes after the commands, which use it)
  Commands commands;
  if (answers)
    answering = std::make_unique<Answering>(phrase, ota, rx, commands);
  rx.start(c, answering ? &answering->config() : nullptr);
  since = now_s();
  Reader reader(rx);
  std::puts("state searching");
  std::vector<std::complex<float>> x;
  std::vector<Follower::Slot> slots;
  std::vector<Follower::Hop> hops;
  double told = 0, shown = 0, linked = 0;
  uint64_t fed = 0;
  const auto wanted = [](int model) { return model < 0 || g_models >> model & 1; }; // (Model Match is off: as a receiver that is set to no model)
  std::string state = "searching";
  int from = -1, told_model = -2; // whose packets unpack has had; what has been said
  int old = 0; // so many packets may still be the last model's: a radio says the new one in three sync packets at once, before its sticks have changed
  Follower::Slot last;
  // Packets of more than 8 channels since the last sync packet, in version 4, each within a second of the one before: one or two can be damaged ones, and an armed
  // radio may send no sync packet for a whole flight, in which single ones would add up
  int halves = 0;
  uint64_t half = 0; // the last one's sample
  bool more = false; // .. and there were three
  unsigned locks = 0;
  int quality = 0;
  while (on(Doing::Rx, turn)) {
    const auto b = reader.next();
    commands.check();
    if (!on(Doing::Rx, turn)) // (told to stop while it waited: with another phrase's models it would say "other" of the old link)
      break;
    x.resize(b.size() / 2);
    for (size_t i = 0; i < x.size(); i++)
      x[i] = {static_cast<float>(b[2 * i]) / 128, static_cast<float>(b[2 * i + 1]) / 128};
    slots.clear(), hops.clear();
    link.feed(x.data(), x.size(), slots, hops), fed += x.size();
    const double t = now_s();
    auto st = link.status();
    // (A new lock without a loss before it begins to count anew: 0 % would say that there is no link. The last one holds until ten slots have come)
    if (!st.locked || !quality || st.sent >= 10)
      quality = st.locked ? st.quality : 0;
    st.quality = quality;
    // (dBm: from one access point's level as its own driver gave it; good to some 5 dB)
    const auto dbm = [&] { return static_cast<double>(last.dbfs) - 3 * (gain.step - 14) - 36; };
    bool change = !st.locked && gain.searching(t);
    if (st.locked && st.locks != locks) // (also without a loss before it: a radio that began anew can have other switches, and another number of channels)
      locks = st.locks, unpack.forget(), halves = 0;
    for (const auto &s : slots) {
      const bool other = gain.slot(s);
      change |= other;
      if (!surely_the_radio(s, ota))
        continue;
      last = s;
      if (s.model != from)
        from = s.model, old = 12;
      if (old || !wanted(s.model)) { // (no switch of one model may go on in another's)
        unpack.forget(), old -= old && s.type != kSync;
        continue;
      }
      if (s.type == kSync)
        unpack.sync(s.switches), halves = 0;
      crsf::Channels ch;
      const bool full = mode_for(st.rate_hz)->bytes == kFullBytes; // (its bytes are not all in s.bytes, nor is what kind it is)
      if (ota == 4 && full && packet_type(s.full) == kSticks && s.full[0] & 0x40) {
        halves = static_cast<double>(s.at - half) < wsdr::Cyw43Rx::kFs ? halves + 1 : 1, half = s.at;
        more = more || halves > 2;
        continue;
      }
      if (full ? packet_type(s.full) != kSticks || !unpack.full(s.full, s.switches, ch) : s.type != kSticks || !unpack.packet(s.bytes, s.nonce, st.tlm_ratio, seed, ch, s.switches))
        continue;
      if (!full)
        ch[12] = crsf::kMid;
      if (!full || !s.switches) { // (else the radio sends all 16)
        // 15 and 16 as ExpressLRS's receivers have them: quality 0 to 100 %, level -117 to -50 dBm
        if (ota == 3) // (in version 4 it says "armed")
          ch[13] = crsf::kMid;
        ch[14] = static_cast<uint16_t>(crsf::kLow + st.quality * (crsf::kHigh - crsf::kLow) / 100);
        ch[15] = static_cast<uint16_t>(crsf::kLow + std::clamp((dbm() + 117) / 67, 0.0, 1.0) * (crsf::kHigh - crsf::kLow));
      }
      ports.send(crsf::channels_frame(ch));
      if (t - shown > 0.035)
        say_channels(ch), shown = t;
    }
    // (More than 8 channels come in two halves by turns, of 12 AUX1 is in the one only. In version 4 only every other packet is sure, and those can have the same half
    // for seconds. That there are 16 a sync packet says; 12, only the packets of the other half)
    if (ota == 4 && on(Doing::Rx, turn) && st.locked && wanted(st.model) && ((st.switches && mode_for(st.rate_hz)->bytes == kFullBytes) || more)) {
      give_up(turn), std::puts("error the radio sends more than 8 channels. With ExpressLRS 4.x they are not read: set its switch mode to 8 channels");
      break;
    }
    for (const auto &h : hops) // (after the channels: they do not wait for it. Never more than the chip's queue holds: Follower::kMaxAhead)
      commands.hop([&rx, h] { h.at ? void(rx.hop_at(h.at, h.channel)) : rx.hop_now(h.channel); });
    if (change)
      rx.set_gain(gain.step);
    if (st.locked && st.model != told_model)
      told_model = st.model, std::puts(st.model < 0 ? "model none" : ("model " + std::to_string(st.model)).c_str());
    if (const std::string is = !st.locked ? "searching" : wanted(st.model) ? "locked" : "other"; is != state && on(Doing::Rx, turn)) { // (the models may be another phrase's already)
      state = is, std::puts(("state " + is).c_str()), told = linked = 0;
      if (!st.locked)
        unpack.forget();
    }
    if (answering) {
      answering->heard(st, slots, hops);
      if (state == "locked" && !old) // (never as another model's receiver)
        answering->answer(st, fed, {static_cast<int>(dbm()), st.quality}, ports);
    }
    if (t - linked > 0.2) // (without a link too, or with another model's: quality 0)
      ports.send(crsf::link_frame(state == "locked" ? crsf::Link{static_cast<int>(dbm()), st.quality, st.rate_hz, ota} : crsf::Link{})), linked = t;
    if (st.locked && t - told > 0.5) {
      std::printf("link %d %d %llu %llu %d %.1f %d %.0f %.1f %d\n", st.rate_hz, st.quality, static_cast<unsigned long long>(st.read), static_cast<unsigned long long>(st.sent),
                  st.tlm_ratio, st.clock_ppm, gain.step, dbm(), static_cast<double>(last.cfo_hz) / 1e3, last.channel);
      if (answering && state == "locked")
        answering->say();
      told = t;
    }
  }
  commands.end();
  rx.stop(); // (the reader's last read ends by itself then)
  say_left_out(rx, answers);
}

// What the receiver answers, from the samples of the slots left out for it. One thread takes them from the chip, one reads them
class Answers {
public:
  struct Now {
    bool there = false; // the receiver hears us, and has said how well: link is that, and its last answer is not too old
    crsf::Both link;
    int gain = 14;
    unsigned read = 0, of = 0;
  };
  Answers(wsdr::Cyw43Tx &tx, const Uid &uid, int ota, const Mode &m, int ratio, Pieces &pieces) : _lost(std::max(0.512, 5 * ratio * 1e-6 * m.slot_us) + 0.02), _bytes(tx.listen_bytes()), _m(m), _ota(ota), _ratio(static_cast<unsigned>(ratio)), _seed(seed16(uid, ota)), _way(uid[5] & 1 ? Demod::Way::Usual : Demod::Way::Mirrored), _pieces(pieces), _turned(pieces.turned()), _take([this, &tx] { take(tx); }), _work([this] { work(); }) {}
  ~Answers() { stop(); }
  void stop() { // what it has read by then next() still gives: the receiver has been told that it is here
    {
      std::lock_guard<std::mutex> l(_mx);
      _stop = true;
    }
    _cv.notify_one();
    for (std::thread *t : {&_take, &_work})
      if (t->joinable())
        t->join();
  }
  Now now() {
    std::lock_guard<std::mutex> l(_mx);
    _now.there = _told && now_s() - _at < _lost;
    return _now;
  }
  void at(unsigned count) { _count = count; } // the link's packet counter as it is now: in version 4 an answer's CRC says which slot it is for
  bool turned() const { return _turned; } // for Packer::confirm(): at once, the receiver waits for it
  // The next frame from the receiver's flight controller, if there is one. Never waits
  bool next(crsf::Frame &f) {
    if (!_some)
      return false;
    std::unique_lock<std::mutex> l(_mx, std::try_to_lock);
    if (!l || _frames.empty())
      return false;
    f = std::move(_frames.front()), _frames.pop_front(), _some = !_frames.empty();
    return true;
  }
  static int listen_us(const Mode &m) { return static_cast<int>(1e6 * m.burst_s()) + 400; }

private:
  static constexpr double kFs = wsdr::Cyw43Rx::kFs;
  const double _lost; // s without an answer until the receiver counts as gone: five in a row, as ExpressLRS's modules have it, and the time it takes to read one
  const size_t _bytes;
  const Mode &_m;
  const int _ota;
  const unsigned _ratio;
  const uint16_t _seed;
  std::atomic<unsigned> _count{0};
  const Demod::Way _way;
  Pieces &_pieces; // work()'s
  std::atomic<bool> _turned, _stop{false}, _some{false}; // _some: _frames has some
  std::mutex _mx;
  std::condition_variable _cv;
  struct Samples {
    std::vector<int8_t> b;
    unsigned count; // _count when they were there
  };
  std::deque<Samples> _q;
  std::deque<crsf::Frame> _frames;
  Now _now;
  double _at = -1e9; // of the last answer
  bool _told = false; // it has said how well it hears us, since it came (or came back). Every second answer can be about something else
  std::thread _take, _work; // (last: they use the others)

  void take(wsdr::Cyw43Tx &tx) {
    before_others(kSamples);
    try {
      const size_t whole = (_bytes + tx.kBlock - 1) / tx.kBlock * tx.kBlock;
      while (!_stop) {
        std::vector<int8_t> b(whole);
        size_t have = 0;
        while (have < whole && !_stop)
          have += tx.heard(b.data() + have, std::min(tx.kBlock, whole - have)); // (no more at a time: a packet may be waiting for the same bus)
        if (have < whole)
          break;
        const unsigned now = _count;
        std::lock_guard<std::mutex> l(_mx);
        _q.push_back({std::move(b), now});
        if (_q.size() > 3) // (this CPU does not keep up)
          _q.pop_front();
        _cv.notify_one();
      }
    } catch (const std::exception &e) { // (it goes on sending: only without answers)
      std::fprintf(stderr, "answers: %s\n", e.what());
    }
  }
  bool read(Demod &demod, std::vector<std::complex<float>> &x, const std::vector<int8_t> &b, unsigned now, float &dbfs, crsf::Both &link, bool &says, crsf::Frame &frame, bool &over) {
    const size_t n = _bytes / 2;
    for (size_t i = 0; i < n; i++)
      x[i] = {static_cast<float>(b[2 * i]) / 128, static_cast<float>(b[2 * i + 1]) / 128};
    over = std::count_if(x.begin(), x.begin() + static_cast<long>(n), [](std::complex<float> v) { return std::norm(v) > 0.32f; }) > static_cast<long>(n / 4); // (-5 dB: the chip squeezes what is stronger)
    Demod::Info info;
    std::vector<int> syms;
    uint8_t y[kFullBytes] = {0};
    int fixed = 0;
    const bool full = _m.bytes == kFullBytes;
    // (the way its chirps run is told: with a mirrored link the decoder, left to find out, now and then takes them for the other kind and gives up)
    demod.open(x.size(), 0.4e6, static_cast<size_t>((0.5e-3 + (_m.preamble + 4.25) * _m.symbol_s()) * kFs), _way);
    if (demod.go_on(x.data(), x.size(), syms, &info) != Demod::Step::Read || !bytes_from_symbols(syms.data(), _m, y, &fixed))
      return false;
    const auto ours = [&](unsigned count) { return full ? crc16(y, 11, static_cast<uint16_t>(_seed ^ count)) == (y[11] | y[12] << 8) : seed_of(y) == ((_seed ^ count) & 0x3FFF); };
    if (_ota == 4) { // (one of the slots left out for it about now: the samples can have been on their way for a while, and _count is behind while the sender is held up,
                     // as the chip goes on with what it has in store)
      bool any = false;
      for (unsigned n = now + 24 - (now + 24) % _ratio, i = 0; !any && i <= 88 / _ratio; n -= _ratio, i++)
        any = ours(n & 255);
      if (!any || (y[0] & 3) > 1)
        return false;
    } else if (!ours(0)) {
      return false;
    }
    float sum = 0;
    const size_t from = static_cast<size_t>(std::max(0.0, info.first_sample)), to = std::min(n, from + static_cast<size_t>(_m.burst_s() * kFs));
    for (size_t i = from; i < to; i++)
      sum += std::norm(x[i]);
    dbfs = 10 * std::log10(sum / static_cast<float>(std::max<size_t>(1, to - from)) + 1e-12f);
    says = link_of(y, full, link, _ota);
    if (!_pieces.take(y, frame))
      frame.clear();
    _turned = _pieces.turned();
    return _ota == 4 || (y[0] & 3) == kTelemetry;
  }
  void work() {
    before_others(kDecode);
    Demod demod(_m, kFs);
    // The end of an answer can lie after what was heard: some 0.02 ms of the last symbol, which it is read without. But the decoder wants the whole length there
    std::vector<std::complex<float>> x(_bytes / 2 + static_cast<size_t>(0.3e-3 * kFs));
    Gain gain;
    std::deque<bool> last; // the last 25: read?
    for (;;) {
      Samples b;
      {
        std::unique_lock<std::mutex> l(_mx);
        _cv.wait(l, [this] { return _stop || !_q.empty(); });
        if (_stop)
          return;
        b = std::move(_q.front()), _q.pop_front();
      }
      crsf::Both link;
      crsf::Frame frame;
      Follower::Slot s;
      bool says = false, over = false;
      s.ok = read(demod, x, b.b, b.count, s.dbfs, link, says, frame, over);
      const double t = now_s();
      std::lock_guard<std::mutex> l(_mx);
      if (!frame.empty() && _frames.size() < 16)
        _frames.push_back(std::move(frame)), _some = true;
      last.push_back(s.ok);
      if (last.size() > 25)
        last.pop_front();
      if (s.ok)
        _told = _told && t - _at < _lost, _at = t, _now.read++, _now.link.down_dbm = static_cast<int>(s.dbfs) - 3 * (gain.step - 14) - 36; // (as in receive())
      _now.of++;
      if (says)
        link.down_dbm = _now.link.down_dbm, _now.link = link, _told = true;
      _now.link.down_quality = static_cast<int>(100 * std::count(last.begin(), last.end(), true) / static_cast<long>(last.size()));
      if (gain.over(over, t - _at < _lost) || (t - _at < _lost ? gain.slot(s) : gain.searching(t)))
        _now.gain = gain.step;
    }
  }
};

void transmit(const std::string &phrase, unsigned turn, Ports &ports, double &since) {
  constexpr double kFresh = 0.5;   // seconds an input may be silent
  std::string source;
  int rate = 50, ota = 3, ratio = 0; // ratio: one slot in so many is the receiver's
  wsdr::Cyw43TxConfig cfg;
  {
    std::lock_guard<std::mutex> l(g_orders.m);
    source = g_orders.source, cfg.stages = g_orders.stages, rate = g_orders.rate, ota = g_orders.ota, ratio = g_orders.answers ? usual_ratio(rate) : 0;
  }
  const int port = source == "usb" ? Ports::Usb : source == "uart" ? Ports::Uart : -1;
  const auto sticks = [&](crsf::Channels &c) {
    if (source != "keys")
      return ports.newest(static_cast<Ports::Which>(port), kFresh, c);
    std::lock_guard<std::mutex> l(g_orders.m);
    c = g_orders.keys;
    return now_s() - g_orders.keys_at < kFresh;
  };
  if (const char *e = std::getenv("ELRS_RATIO"); e && ratio) // (for tests)
    ratio = std::atoi(e);
  Packer pack(phrase, rate, ratio, ota);
  if (ratio) {
    for (const int f : pack.los())
      cfg.listen_mhz.push_back(f + 2); // (a channel's centre is 0.4 above, as in receive())
    cfg.listen_us = Answers::listen_us(pack.mode());
  }
  // The receiver goes on where it was when it is sent to again: with the bit begun anew it could wait for the other one, for 10 s at 500 Hz. (It does begin
  // anew when the packets' size changes)
  static std::unique_ptr<Pieces> pieces;
  static std::string whose;
  if (const std::string now = (is_full(rate) ? "13 " : "8 ") + std::to_string(ota) + phrase; now != whose || !pieces)
    pieces = std::make_unique<Pieces>(is_full(rate), ota), whose = now;
  cfg.los_mhz = pack.los(), cfg.dry = g_dry, cfg.go_on = [turn] { return on(Doing::Tx, turn); };
  Packer::tones(cfg.tones, cfg.picks);
  const double slot = pack.mode().slot_us * 1e-6;
  // In store on the chip beyond the next one: 30 to 40 ms, for when this CPU is held up. A module goes on with its last sticks then too
  const unsigned kAhead = std::clamp(static_cast<unsigned>(std::ceil(0.03 / slot)), 2u, 20u);
  const unsigned kGoodbye = static_cast<unsigned>(0.3 / slot); // packets that say disarmed, before it goes off the air
  const auto hand_on = [&](const crsf::Frame &f) { // what the flight controller says
    if (port >= 0)
      ports.send_to(static_cast<Ports::Which>(port), f);
    crsf::Flight is;
    switch (crsf::about(f, is)) {
    case crsf::About::Battery: std::printf("battery %.1f %.1f %d %d\n", is.volts, is.amps, is.mah, is.percent); break;
    case crsf::About::Gps: std::printf("gps %d %d %d\n", is.satellites, is.kmh, is.metres); break;
    case crsf::About::Mode: std::printf("flies %s\n", is.mode.c_str()); break;
    case crsf::About::Other: break;
    }
  };
  uint8_t bytes[kFullBytes];
  Packer::Packet p;
  before_others(kPackets);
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
    // A receiver waits at the rate it had last, and some never look at the others. So, as a module does when its rate is changed, it is told on
    // that one where to go: on all the others, as it is not known which. Some 0.5 s; one that is there already does not notice
    // (While it still follows the old rate through its hops it would not hear that: up to 4 s after the last packet)
    static double over = -1e9;
    static int before = 0;
    struct Over { // (however it ends)
      bool begun = false;
      ~Over() { over = begun ? now_s() : over; }
    } sending;
    const int what = 1000 * ota + rate; // (one that has been set to another version meanwhile, too)
    while (before != what && now_s() - over < 4.3 && on(Doing::Tx, turn))
      sleep_ms(20);
    wsdr::Cyw43Tx tx;
    bool begun = false;
    for (const int other : kRates) {
      if (other == rate || (begun && !on(Doing::Tx, turn)))
        continue;
      Packer there(phrase, other, 0, ota);
      std::vector<wsdr::Cyw43TxPacket> say(other == 50 ? 7 : 14);
      if (!begun) {
        for (unsigned i = 0; i < say.size(); i++)
          there.announce(i, rate, say[i]);
        cfg.head = there.head(), cfg.slot_us = there.mode().slot_us;
        if (!tx.start(cfg, say))
          break;
        begun = sending.begun = true, before = what, since = now_s();
      } else {
        tx.change(there.head(), there.mode().slot_us);
        const unsigned now = tx.status().slot + 2;
        for (unsigned i = 0; i < say.size(); i++)
          there.announce(now + i, rate, say[i]), tx.packet(now + i, say[i]);
      }
    }
    if (!begun)
      break;
    auto st = tx.status();
    const bool all = on(Doing::Tx, turn) && !st.ended; // (else nothing but the announcement has been sent, and that is the end of it)
    if (all)
      tx.change(pack.head(), pack.mode().slot_us), st = tx.status(), std::puts("state sending");
    std::unique_ptr<Answers> answers;
    if (all && ratio)
      answers = std::make_unique<Answers>(tx, uid_of_phrase(phrase), ota, pack.mode(), ratio, *pieces);
    int gain = cfg.gain;
    // A receiver that has just been told to come here needs a moment for it, and is not to miss the first packets: they are on the channel it waits on
    const unsigned first = st.slot + 1 + static_cast<unsigned>(std::ceil(0.05 / slot));
    bool begins = true;
    unsigned queued = first, last = 0, link0 = first; // link0: the link's number 0
    double told = 0, shown = 0, timed = 0, linked = 0;
    bool safe = false; // sticks with AUX1 low have been seen since it began, and since the last silence: only then they count
    bool armed = false; // what is in store on the chip says so
    // Then it says disarmed for a tenth of a second whatever AUX1 does: a receiver must have heard that before it hears armed. (The first packet
    // can miss its time: with AUX1 high right after, the first one on the air would say armed)
    // Only packets with sticks count: the link's first slots are the receiver's, and for sync packets
    const unsigned kCalm = 1 + static_cast<unsigned>(std::ceil(0.1 / slot));
    unsigned calm = 0; // so many are still to come
    std::vector<wsdr::Cyw43TxPacket> store;
    // Each time round is one packet: at the last moment before it goes out, the newest sticks there are
    for (unsigned k = first; all && !st.ended; k++) { // (ended: there is no next packet, and no time for it to wait for)
      for (const double t = now_s(); tx.last_moment(k) < t;) // (held up, or just begun: these have gone out as they were in store)
        k++;
      sleep_until(tx.last_moment(k));
      const double tick = now_s();
      if (last && k >= last)
        break;
      if (!last && !on(Doing::Tx, turn))
        last = std::max(queued, k) + kGoodbye;
      if (port >= 0)
        ports.read();
      bool there = sticks(c);
      if (!safe && there && c[4] <= crsf::kMid)
        safe = true, calm = kCalm;
      safe = safe && there;
      if (safe && calm)
        c[4] = std::min<uint16_t>(c[4], crsf::kLow);
      there = safe;
      if (last)
        c = crsf::at_rest(), there = true;
      if (there) { // no sticks: nothing more is handed over, and after a second the chip ends it
        const bool low = c[4] <= crsf::kMid, stored = k < queued;
        if (begins)
          pack.begin(k), pack.confirm(pieces->turned()), begins = false, link0 = k; // (nothing is in store yet)
        if (answers)
          answers->at(k - link0);
        bool says = false; // this slot's packet has sticks
        if (stored && !pack.answer(k)) // (disarmed: what is in store still says armed, and must not go out after this one should this program be held up now)
          pack.packet(k, c, bytes, p), tx.newest(k, p, low && armed), says = (bytes[0] & 3) == kSticks;
        else if (stored && low && armed)
          tx.none_after(k);
        armed = !low;
        ports.send(crsf::channels_frame(c), port); // (not to where they come from: an echo there would keep them alive for ever)
        // All that is in store is made anew: should that be all there is in time, it is one packet old and no more
        const unsigned from = k + stored;
        store.clear();
        // (Not in newest() before: held up right after that, the next packet would have the bit as it was, and turned back it confirms a piece that has not come. For the same reason only when all of the store goes to the chip in one piece: it does within 21 packets)
        if (answers && from % tx.kRing + kAhead < tx.kRing)
          pack.confirm(answers->turned());
        for (unsigned n = from; n <= k + kAhead && (!last || n < last); n++)
          if (pack.answer(n))
            store.push_back(tx.listen(pack.place(n)));
          else
            pack.packet(n, c, bytes, p), store.push_back(p), says = says || (n == k && (bytes[0] & 3) == kSticks);
        calm -= calm && says;
        tx.packets(from, store), queued = std::max(queued, from + static_cast<unsigned>(store.size()));
      }
      st = tx.status();
      if (port >= 0 && there && !last && tick - timed > 0.2) { // as ExpressLRS's modules do it, with 0.3 ms to spare
        const double early = tick - ports.came(static_cast<Ports::Which>(port));
        ports.send_to(static_cast<Ports::Which>(port), crsf::timing_frame(slot, (early < slot ? early : -std::fmod(early, slot)) - 0.3e-3)), timed = tick;
      }
      if (there && tick - shown > 0.035)
        say_channels(c), shown = tick;
      if (tick - told > 0.5)
        std::printf("tx %.0f %d %d\n", tick - since, there ? 0 : 1, st.temp);
      if (answers && tick - linked > 0.24) { // (as often as ExpressLRS's modules say it)
        const auto a = answers->now();
        if (a.gain != gain)
          tx.set_gain(gain = a.gain);
        auto link = a.link;
        link.rate_hz = rate, link.ota = ota, linked = tick;
        if (a.there && port >= 0) // (to the radio only: a flight controller at the other port knows the levels without their sign)
          ports.send_to(static_cast<Ports::Which>(port), crsf::link_frame(link));
        a.there ? std::printf("back %d %d %d %d %d %d %u %u %d\n", link.quality, link.antenna && link.dbm2 ? link.dbm2 : link.dbm1, link.snr, link.down_quality, link.down_dbm, a.gain, a.read, a.of, link.fits) : std::puts("back none");
      }
      if (crsf::Frame f; answers && answers->next(f))
        hand_on(f);
      if (tick - told > 0.5)
        told = tick;
    }
    if (answers)
      answers->stop();
    for (crsf::Frame f; answers && answers->next(f);)
      hand_on(f);
    answers.reset();
    const auto r = tx.stop();
    std::printf("done %u %u %u %u %d %u\n", r.slots, r.sent, r.empty, r.late, r.temp_most, r.newest);
    if (std::getenv("ELRS_TIMES"))
      std::fprintf(stderr, "times: a retune %.0f us, a packet %.0f, on %.0f, off %.0f; to spare %.2f ms; left out %u, status %x; until it hears %.0f us, back %.0f; deaf %u\n", r.tune_us, r.make_us, r.on_us, r.off_us, r.spare_ms, r.untuned, r.status, r.hear_us, r.back_us, r.deaf);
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
  } else if (what == "models") {
    uint64_t m = 0;
    for (int n; in >> n;)
      m |= n >= 0 && n < 63 ? uint64_t{1} << n : 0;
    g_models = m;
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
    else if (what == "top")
      ports.header(v == "on");
    std::lock_guard<std::mutex> g(g_orders.m);
    if (what == "source" && (v == "keys" || v == "usb" || v == "uart"))
      g_orders.source = v;
    else if (what == "answers")
      g_orders.answers = v != "off";
    else if (what == "answer")
      g_orders.answer = v == "on";
    else if (const int n = std::atoi(v.c_str()); what == "stages" && (n == 1 || n == 2 || n == 4 || n == 8))
      g_orders.stages = n;
    else if (what == "version" && (n == 3 || n == 4))
      g_orders.ota = n;
    else if (what == "rate" && std::find(std::begin(kRates), std::end(kRates), n) != std::end(kRates))
      g_orders.rate = n;
  }
}

// Is there still somebody at the other end of the input? (--wanted, for the script: what is in the pipe stays there)
bool wanted() {
  pollfd p{0, POLLIN, 0};
  return ::poll(&p, 1, 0) < 0 || !(p.revents & (POLLHUP | POLLERR | POLLNVAL));
}
} // namespace

int main(int argc, char **argv) {
  std::string usb, uart, top;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == "--wanted")
      return wanted() ? 0 : 1;
    else if (a == "--tidy") // (for sdr-down.sh)
      return wsdr::Cyw43Chip::tidy() ? 0 : 1;
    else if (a == "--dry")
      g_dry = true;
    else if (a == "--usb" && i + 1 < argc)
      usb = argv[++i];
    else if (a == "--uart" && i + 1 < argc)
      uart = argv[++i];
    else if (a == "--top" && i + 1 < argc)
      top = argv[++i];
    else
      return std::fprintf(stderr, "elrs-radio [--usb TTY] [--uart TTY] [--top FILE] [--dry], and orders on its input: see src/radio/main.cpp\n"), 2;
  }
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::signal(SIGPIPE, SIG_IGN);
  for (const int s : {SIGTERM, SIGINT, SIGHUP})
    std::signal(s, [](int) { g_stop = true; });
  no_waiting();
  Ports ports(usb, uart, top);
  // From here on it ends by _exit(): exit() would wait for the lock on the input that the first thread holds while it reads
  std::thread([&ports] {
    before_others(kSerial); // (the keys come in here)
    for (static char l[4096]; std::cin.getline(l, sizeof l);) // (a longer one is none of the app's: that is the end)
      order(l, ports);
    g_stop = true; // the app is gone, or done with it
    sleep_ms(3000); // (a start that does not succeed goes on for half a minute: not waited for)
    ports.end(), ::_exit(0);
  }).detach();
  std::thread([&ports] {
    before_others(kSerial);
    std::string said;
    for (double at = 0;; ports.wait(20)) {
      ports.poll();
      if (now_s() - at < 0.25)
        continue;
      at = now_s();
      if (const std::string s = ports.status(); s != said)
        std::puts(s.c_str()), said = s;
    }
  }).detach();
  std::thread([&ports] {
    for (;; sleep_ms(20))
      ports.supply();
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
        before_others(kDecode), receive(phrase, turn, ports, since), as_others();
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
      as_others();
      std::fprintf(stderr, "%s\n", e.what()); // (the app hears of it when it does not work the third time)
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
