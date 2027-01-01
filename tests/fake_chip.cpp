// SPDX-License-Identifier: GPL-2.0-only
// A chip that is only memory, in place of cyw43_chip.cpp and cyw43.cpp: the sender (chip/cyw43_tx.cpp) and the radio program run on it
// as they are. It goes through its slots as chip/tx/tx.c does, and says on stderr what would go on the air: "air SLOT AUX1 THROTTLE",
// "sync SLOT", "stale SLOT" (not the packet of this slot), "slow SLOT", "begin", "end". START: seconds a start takes. DAMAGED: the tones do not arrive in it as they were written.
// HOT: it is too hot. FROZEN: at that slot its program stands still. HELD_UP: so many ms the host does not get on ("held"), once: right after the first disarmed
// packet that follows an armed one is on the air, or with HELD_AT=newest in the middle of handing it over, when only that one is there. HELD_AT=rate: before the
// change to 50 Hz. HEAR="RATE CHANNELS SECONDS, .." (8, 12, 16; 0: "hybrid"): what it hears of a radio with the phrase "one"; one part after the other, at the same
// rate as one link: the next sync packet of the hop order says that it is another number of channels.
// RATIO: that radio leaves one slot in so many free, and what the program answers in them is said: "answer US CHANNEL RIGHT HEX", US: how long after the slot begins
// (negative: before), RIGHT: 1 when it is on the slot's channel, whole, and lies between the radio's packets. "answer nowhere" for one that is in no such slot, "answer-after MS": so long after the last one, when the radio has gone. "answer-close": less than a slot after the one before. HEAR's other rates count too
// ANSWER="QUALITY LEVEL SNR FROM TO PHRASE": a receiver with that phrase answers in the slots left out for it ("ear SLOT"), from so many seconds after the
// first of them on, until then. Every second answer is about something else, the first one too.
// FLIGHT="HEX,HEX,..": what its flight controller has said, one frame after the other; it goes on when the stick packets say that a piece
// has come ("bit 0", "bit 1": it is turned). After a "|" instead of the comma: only once the packets have another size.
// HELD_AT=turn: each time when the packet to come has another such bit than one that is on the chip after it.
// LOUD: so many dB more than usual, too much for the samples unless its gain is turned down. OTHER: in the slots without an answer somebody else, as loud as can be.
// BURST: so many samples of somebody else at the beginning of each.
// ANSWER_TURNS="A B": A answers, then B that do not come, and so on; each time it says one % less. WANDER: they come up to 0.04 ms earlier, each at another time. DEAF: at that answer slot it gets no samples.
// VERSION=4: the radio and the receiver out there are ExpressLRS 4's. A packet whose checksum is not right for its slot is "stale" in both.
// BOOST: (version 4) in the second half of each part of HEAR one packet in so many is a real receiver's answer; the sync packet that said so was not heard, nor
// is any after it. Read as sticks it would say armed. BOOST_HEARD: all sync packets are heard, and say nothing of it: it is the receiver that has missed one.
// GOES_TO: (version 4) what it says at any other rate is to go on at this one, with "hybrid" switches, as TRANSMIT does before it begins.
// STRAYS=N: (version 4, 8 channels) one packet in N says that it is of the second set, as a damaged one can; and after a second no sync packet comes any more.
// SLIP=N: in the middle of each part of HEAR its counter goes on by N at once, as if samples had been lost that nobody counted.
// HELD_AT=packets: each time between the two parts of what is handed over in one go, when the first says disarmed and what lies in the second's place armed.
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>

#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "cyw43.h"
#include "elrs.h"
#include "elrs_burst.h"
#include "packet.h"

namespace {
std::mutex g_m;
std::map<uint32_t, uint32_t> g_mem;
std::thread g_cpu;
bool g_used = false;
std::atomic<bool> g_hold{false};
int given(const char *name) { const char *v = std::getenv(name); return v ? std::atoi(v) : 0; }
const int g_ota = given("VERSION") == 4 ? 4 : 3;
constexpr uint32_t kCtl = 0x25000, kPkt = 0x23000, kHead = 0x32000, kMbox = 0x27800;
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void nap(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }
uint32_t mem(uint32_t a) { std::lock_guard<std::mutex> l(g_m); return g_mem[a]; }
void set(uint32_t a, uint32_t v) { std::lock_guard<std::mutex> l(g_m); g_mem[a] = v; }
#define SAY(...) (std::fprintf(stderr, "%.3f ", now_s()), std::fprintf(stderr, __VA_ARGS__))

// On a busy computer this chip itself can fall behind, which a real one does not. The places it is at have been used again then: "slow SLOT", and what it
// sends says nothing about the program
bool g_slow = false;
void stale(uint32_t k) { // not the packet of this slot
  if (!g_slow)
    SAY("stale %u\n", k);
}

void hold(bool again = false) {
  static bool held = false;
  if (!held || again)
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

// The bit for Flight in the packet at that place; -1: it is another kind, or none
int turned(uint32_t p) {
  using namespace studio::elrs;
  const Mode *m = mem(p) >> 31 ? nullptr : mode_for(static_cast<int>(std::lround(163.2e6 / mem(kCtl + 4 * 3))));
  std::vector<int> sy;
  for (uint32_t i = 0; m && i < mem(kHead + 4); i++)
    sy.push_back(static_cast<int>(mem(p + 4 + i / 4 * 4) >> (8 * (i % 4)) & 255));
  uint8_t b[kFullBytes];
  return m && bytes_from_symbols(sy.data(), *m, b) && packet_type(b) == kSticks ? (m->bytes == kFullBytes ? b[0] >> 2 : b[6] >> 6) & 1 : -1;
}

// k: the slot. The newest version of its packet, if there is one
int g_ring = -1; // to here go the samples of what it hears between its packets
bool g_listened = false;

// The receiver's side of Pieces (packet.h)
struct Flight {
  std::vector<std::vector<uint8_t>> all;
  size_t at = 0, sent = 0, piece = 0, gate = ~size_t{0}; // gate: before this one the size has to change
  int size = 0; // sent: of all[at]; piece: how much was in the last answer
  int number = 1, waits = 0;
  bool until = true, tried = false, again = false; // until: how the bit has to be for it to go on; tried: this piece has been sent; again: it says that both begin anew
  Flight() {
    std::istringstream in(std::getenv("FLIGHT") ? std::getenv("FLIGHT") : "");
    for (std::string h; std::getline(in, h, ',');) {
      if (h[0] == '|')
        gate = all.size(), h.erase(0, 1);
      all.emplace_back();
      for (size_t i = 0; i + 1 < h.size(); i += 2)
        all.back().push_back(static_cast<uint8_t>(std::stoi(h.substr(i, 2), nullptr, 16)));
    }
  }
  void packets(int bytes) { // of that size from now on
    if (size && bytes != size)
      gate = ~size_t{0}, sent = 0, number = 1, waits = 0, until = true, tried = again = false;
    size = bytes;
  }
  bool busy() const { return at < std::min(gate, all.size()); }
  int say(uint8_t *to, size_t room, int most) { // the piece, and its number
    piece = 0;
    if (!busy())
      return 0;
    tried = true;
    if (again)
      return most;
    sent = std::min(sent, all[at].size()), piece = std::min(room, all[at].size() - sent), std::copy_n(all[at].begin() + static_cast<long>(sent), piece, to);
    return number > 1 && sent + piece == all[at].size() ? 0 : number;
  }
  int bit_was = -1;
  void hears(bool bit) { // in a stick packet. (Once it has begun with a frame it takes each turn for the next piece, sent or not: as the real one)
    if (bit != bit_was)
      SAY("bit %d\n", bit), bit_was = bit;
    if (!busy() || !tried)
      return;
    if (bit != until) {
      if (++waits > 5000) // (as at 500 Hz)
        again = true, waits = 0, until = !bit;
      return;
    }
    until = !until, waits = 0;
    if (again)
      return again = tried = false, number = 1, void(sent = 0); // (a real one drops this frame; here it says it once more)
    const bool end = number > 1 && sent + piece >= all[at].size();
    sent += piece, number++;
    if (end)
      at++, sent = 0, number = 1, tried = false;
  }
} g_flight;

void listen(uint32_t k, const studio::elrs::Mode &m, uint32_t n) { // n: the link's count
  using namespace studio::elrs;
  static double first = 0;
  static unsigned count = 0, slots = 0;
  if (!first)
    first = now_s();
  SAY("ear %u\n", k);
  std::istringstream in(std::getenv("ANSWER") ? std::getenv("ANSWER") : "");
  int quality, level, snr;
  double from, to;
  std::string phrase;
  std::vector<int8_t> out(mem(kCtl + 4 * 47));
  std::mt19937 rng(k);
  std::normal_distribution<float> g(0, 2.5f);
  std::vector<std::complex<float>> w;
  bool mirrored = false;
  unsigned yes = 1, no = 0;
  if (const char *turns = std::getenv("ANSWER_TURNS"))
    std::istringstream(turns) >> yes >> no;
  const unsigned turn = slots / (yes + no), at = slots++ % (yes + no);
  if (given("DEAF") && static_cast<int>(slots) == given("DEAF"))
    set(kCtl + 4 * 44, mem(kCtl + 4 * 44) + 1);
  if (in >> quality >> level >> snr >> from >> to >> phrase && now_s() - first >= from && now_s() - first < to && at < yes) {
    const Uid uid = uid_of_phrase(phrase);
    const bool full = m.bytes == kFullBytes, link = count++ % 2 || (!g_flight.all.empty() && !g_flight.busy());
    const uint8_t stats[4] = {static_cast<uint8_t>((4 - level) | 0x80), static_cast<uint8_t>(-level | (std::getenv("UNFIT") ? 0 : 0x80)), static_cast<uint8_t>(quality - static_cast<int>(no ? turn : 0)), static_cast<uint8_t>(4 * snr)};
    uint8_t b[kFullBytes] = {kTelemetry};
    if (g_ota == 4) { // (type 0: statistics, and a piece beside them; 1: a piece alone. The radio itself has nothing to say here: its bit stays 0)
      b[0] = !link;
      if (link)
        std::copy(stats, stats + 4, b + (full ? 1 : 2));
      const int number = g_flight.all.empty() ? 0 : g_flight.say(b + (full ? (link ? 5 : 1) : link ? 6 : 2), full ? (link ? 6 : 10) : link ? 1 : 5, full ? 31 : 127);
      full ? void(b[0] = static_cast<uint8_t>(b[0] | number << 3)) : void(b[1] = static_cast<uint8_t>(number));
    } else if (full)
      b[0] |= link ? 4 : 0, std::copy(stats, stats + 4, b + 1);
    else
      b[1] = link ? 1 : 2, std::copy(stats, stats + 4, b + 2);
    const uint16_t seed = static_cast<uint16_t>(seed16(uid, g_ota) ^ (g_ota == 4 ? n & 255 : 0));
    if (g_ota == 4)
      ;
    else if (!g_flight.all.empty() && full)
      b[0] = static_cast<uint8_t>(b[0] | g_flight.say(b + (link ? 5 : 1), link ? 6 : 10, 31) << 3);
    else if (!g_flight.all.empty() && !link)
      b[1] = static_cast<uint8_t>(2 | g_flight.say(b + 2, 5, 63) << 2);
    if (full) {
      const uint16_t c = crc16(b, 11, seed);
      b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
    } else {
      set_crc(b, seed);
    }
    std::vector<int> sy;
    symbols_from_bytes(b, m, sy), mirrored = !(uid[5] & 1), w = elrs_burst(m, sy, 5e6, mirrored ? -0.37e6 : 0.37e6, 0, 1, 0);
  }
  const float loud = 40 * std::pow(10.0f, static_cast<float>(given("LOUD") + (std::getenv("LOUD") ? 3 * (static_cast<int>(mem(kCtl + 4 * 42)) - 14) : 0)) / 20);
  const auto byte = [](float v) { return static_cast<int8_t>(std::lround(std::clamp(v, -128.0f, 127.0f))); };
  const size_t late = 1750 - (given("WANDER") ? 7 * slots % 200 : 0); // 0.35 ms after it has begun to listen
  for (size_t i = 0; i < out.size() / 2; i++) {
    const auto v = i >= late && i - late < w.size() ? loud * w[i - late] : 0;
    out[2 * i] = byte(v.real() + g(rng)), out[2 * i + 1] = byte((mirrored ? -1.0f : 1.0f) * v.imag() + g(rng));
  }
  const bool other = std::getenv("OTHER") && w.empty();
  for (size_t i = 0; i < (other ? out.size() / 2 : std::min<size_t>(out.size() / 2, static_cast<size_t>(given("BURST")))); i++)
    out[2 * i] = i & 1 ? 110 : -110, out[2 * i + 1] = i & 2 ? 110 : -110;
  std::fill(out.begin() + std::min<long>(static_cast<long>(out.size()), 4 * static_cast<long>(mem(kCtl + 4 * 41))), out.end(), int8_t{0});
  if (g_ring >= 0 && ::send(g_ring, out.data(), out.size(), MSG_DONTWAIT | MSG_NOSIGNAL) != static_cast<ssize_t>(out.size()))
    SAY("unheard %u\n", k);
}

void send(uint32_t k) {
  using namespace studio::elrs;
  uint32_t p = kPkt + 64 * (k & 31);
  if (mem(kCtl + 4 * 5) == k + 1 && mem(p + 64 * 32) == mem(p))
    p += 64 * 32, set(kCtl + 4 * 36, mem(kCtl + 4 * 36) + 1);
  if (mem(p) == 0xffffffff)
    return void(set(kCtl + 4 * 28, mem(kCtl + 4 * 28) + 1));
  const int rate = static_cast<int>(std::lround(163.2e6 / mem(kCtl + 4 * 3)));
  const Mode &m = *mode_for(rate);
  static std::map<int, Packer> packers; // (at the "Full" rates only its channel says which slot it is for)
  Packer &pack = packers.try_emplace(rate, given("WANDER") ? "mirror" : "one", rate, 0, g_ota).first->second;
  // Which number is the link's first? Its first sync packet says so, and everything after it has to fit
  static int link_rate = 0;
  static bool known = false;
  static uint32_t first = 0, ratio = 0;
  static std::vector<uint32_t> early; // slots it listened in before that
  if (rate != link_rate)
    link_rate = rate, known = false, early.clear();
  // (a real receiver answers in no others, wherever this one is listened to)
  const auto its = [&](uint32_t n) { return ratio && (n - first) % ratio == 0; };
  if (mem(p) >> 31) {
    g_listened = true;
    if (!known)
      early.push_back(k);
    return !known || (its(k) && static_cast<int>(mem(p) & 127) == pack.place(k)) ? listen(k, m, known ? k - first : 0) : stale(k); // (before that only number 0 can be one)
  }
  std::vector<int> sy;
  for (uint32_t i = 0; i < mem(kHead + 4); i++)
    sy.push_back(static_cast<int>(mem(p + 4 + i / 4 * 4) >> (8 * (i % 4)) & 255));
  uint8_t b[kFullBytes];
  int fixed = 0; // (none may have to be corrected: that would hide symbols that are missing)
  if (!bytes_from_symbols(sy.data(), m, b, &fixed) || fixed)
    return void(SAY("garbage %u\n", k));
  // The rate it says, as version 3 numbers them; and the telemetry ratio
  const int to = g_ota == 3 ? b[3] >> 4 : b[3] == 29 ? 4 : b[3] == 28 ? 5 : b[3] == 27 ? 6 : b[3] == 24 ? 7 : b[3] == 23 ? 8 : b[3] == 21 ? 9 : 0, code = b[g_ota == 3 ? 3 : 4] >> 1 & 7;
  const Uid uid = uid_of_phrase(given("WANDER") ? "mirror" : "one");
  const auto sealed = [&](uint32_t count) { // is its checksum right?
    const uint16_t seed = static_cast<uint16_t>(seed16(uid, g_ota) ^ (g_ota == 4 && packet_type(b) != kSync ? count & 255 : 0));
    return m.bytes == kFullBytes ? crc16(b, 11, seed) == (b[11] | b[12] << 8) : seed_of(b) == (seed & 0x3FFF);
  };
  if (packet_type(b) == kSync && !sealed(0))
    return stale(k);
  if (packet_type(b) == kSync && to != (rate == 50 ? 9 : rate == 100 ? 8 : rate == 150 ? 7 : rate == 250 ? 6 : rate == 333 ? 5 : 4))
    return void(SAY("sync %u to %d at %d\n", k, to, rate));
  if (packet_type(b) == kSync && !known) {
    uint32_t n = static_cast<uint32_t>(b[1] * m.hop_every + b[2] % m.hop_every); // (in the first pass; the one there can have been missed)
    for (int pass = 0; pass < 8 && !known; pass++)
      known = b[2] == (n & 255), n += known ? 0 : static_cast<uint32_t>(m.hop_every * kHopLength);
    first = k - n, pack.begin(first);
    ratio = code ? 256u >> code : 0;
    for (const uint32_t e : early)
      if (!its(e))
        stale(e);
  }
  const uint32_t n = k - first;
  if (packet_type(b) == kSync)
    return known && b[2] == (n & 255) ? void(SAY("sync %u ratio %d\n", k, code)) : stale(k);
  if (known && !sealed(n))
    stale(k);
  g_flight.packets(m.bytes), g_flight.hears(b[m.bytes == kFullBytes ? 0 : 6] >> (m.bytes == kFullBytes ? 2 : 6) & 1);
  int s[4];
  sticks_of(b, s);
  const bool full = m.bytes == kFullBytes;
  uint8_t as[kFullBytes];
  Packer::Packet want;
  pack.packet(k, crsf::at_rest(), as, want);
  if (known && (mem(p) != want[0] || (!full && (b[6] >> 3 & 7) != static_cast<int>(n % 7))))
    stale(k);
  const int aux1 = b[full ? 0 : 6] >> 7;
  SAY("air %u %d %d\n", k, aux1, s[2]);
  static int armed = 0;
  if (armed && !aux1 && given("HELD_UP") && !std::getenv("HELD_AT"))
    g_hold = true;
  armed = aux1;
}

struct Free { // a slot the radio leaves free
  uint64_t at;
  int channel;
  const studio::elrs::Mode *m;
};
std::vector<Free> g_free;

// 5 MS/s, I Q in 8 bits. On whatever channel the program listens: that it hops right shows elsewhere
std::vector<int8_t> heard() {
  using namespace studio::elrs;
  std::istringstream parts(std::getenv("HEAR") ? std::getenv("HEAR") : "");
  std::vector<int8_t> out;
  const Uid uid = uid_of_phrase("one");
  const auto seq = hop_sequence(uid, g_ota);
  int rate, channels, before = 0;
  double secs;
  char comma;
  unsigned k = 0;
  bool second = false;
  const int ratio = given("RATIO"), code = ratio ? 8 - std::countr_zero(static_cast<unsigned>(ratio)) : 0;
  std::map<std::string, std::vector<std::complex<float>>> made; // (most packets are the same)
  // The radio's Model Match in each of the parts, -1: off. A new one is said in sync packets at once, on whatever channel; what comes between
  // these is still the last one's: its switches, and as many channels as it had. Model 5 has AUX1 high, model 2 AUX2 low
  std::istringstream models(std::getenv("MODELS") ? std::getenv("MODELS") : "");
  int model = -1, spam = 0, left, had = 0;
  for (; parts >> rate >> channels >> secs; parts >> comma) {
    const int was = model;
    model = models >> left ? left : -1, spam = model != was ? 3 : 0;
    const int channels_was = rate == before ? had : channels;
    had = channels;
    const Mode &m = *mode_for(rate);
    const size_t slot = static_cast<size_t>(m.slot_us) * 5;
    if (rate != before) // another link
      k = static_cast<unsigned>(m.hop_every) * 78, before = rate, out.resize(out.size() + 1000000);
    const bool mirrored = !(uid[5] & 1), full = m.bytes == kFullBytes;
    const int to = given("GOES_TO") ? given("GOES_TO") : rate;
    const unsigned hop = static_cast<unsigned>(m.hop_every), more = static_cast<unsigned>(given("BOOST")), from = more ? (k + static_cast<unsigned>(secs * rate / 2)) / hop * hop : ~0u;
    const unsigned strays = static_cast<unsigned>(given("STRAYS")), begun = k;
    for (const unsigned end = k + static_cast<unsigned>(secs * rate); k < end; k++) {
      if (k == begun + (end - begun) / 2)
        k += static_cast<unsigned>(given("SLIP"));
      const unsigned index = k / static_cast<unsigned>(m.hop_every) % kHopLength;
      uint8_t b[kFullBytes] = {0};
      // Channel n has the value v[n], a multiple of 8. AUX1 is low, AUX2 high: one taken for the other says armed
      const int whose = spam ? was : model, set = spam ? channels_was : channels;
      const int v[16] = {600, 704, 184, 800, whose == 5 ? 1800 : 192, whose == 2 ? 192 : 1800, 904, 1000, 1104, 1200, 1304, 1400, 1504, 1600, 1704, 1752};
      const auto four = [&](size_t at, size_t first, int shift) {
        uint64_t w = 0;
        for (size_t i = 0; i < 4; i++)
          w |= static_cast<uint64_t>(shift ? v[first + i] >> 1 : (v[first + i] - 172) * 1023 / 1639) << (10 * i);
        for (size_t j = 0; j < 5; j++)
          b[at + j] = static_cast<uint8_t>(w >> (8 * j));
      };
      const bool quiet = strays && k > begun + static_cast<unsigned>(rate);
      if (!quiet && (seq[index] == sync_channel(g_ota) || spam) && (k % static_cast<unsigned>(m.hop_every) == 1 || k % static_cast<unsigned>(m.hop_every) == 2)) { // (two, as a radio that hears nobody)
        const uint8_t s[7] = {kSync, static_cast<uint8_t>(index), static_cast<uint8_t>(k), static_cast<uint8_t>((rate == 500 ? 4 : rate == 333 ? 5 : rate == 250 ? 6 : rate == 50 ? 9 : 8) << 4 | code << 1 | (channels == 16 || !channels)), uid[3], uid[4], static_cast<uint8_t>(uid[5] ^ (model < 0 ? 0 : ~model & 63))};
        std::copy(s, s + 7, b), spam -= spam > 0;
        if (g_ota == 4)
          b[4] = static_cast<uint8_t>((s[3] & 15) | (to != rate)), b[3] = static_cast<uint8_t>(number4(to));
      } else if (full) {
        const bool other = (second && set != 8) || (strays && k % strays == 1);
        second ^= !(ratio && (k & 255) % static_cast<unsigned>(ratio) == 0), b[0] = static_cast<uint8_t>((other ? 0x40 : 0) | (whose == 5 ? 0x80 : 0));
        four(1, set == 16 && other ? 8 : 0, 1), four(6, set == 16 ? (other ? 12 : 4) : (other ? 9 : 5) - (g_ota == 4), 1);
      } else {
        four(1, 0, 0), b[6] = static_cast<uint8_t>(k % 7 << 3 | (k % 7 || whose == 2 ? 0 : 5) | (whose == 5 ? 0x80 : 0)); // (AUX2 high, the others low)
      }
      const bool lost = !std::getenv("BOOST_HEARD") && (k == from + 1 || (k > from && (b[0] & 3) == kSync));
      if (more && k > from + 1 && (k & 255) % more == 0 && (b[0] & 3) != kSync) {
        std::fill(b, b + kFullBytes, uint8_t{0xEE});
        if (full)
          b[0] = 0x80, b[1] = 61, b[2] = 72 | 128, b[3] = 99, b[4] = 28;
        else
          b[0] = 0, b[1] = 0, b[2] = 61, b[3] = 72 | 128, b[4] = 99, b[5] = 28;
      }
      const uint16_t seed = static_cast<uint16_t>(seed16(uid, g_ota) ^ (g_ota == 4 && (b[0] & 3) != kSync ? k & 255 : 0));
      if (full) {
        const uint16_t c = crc16(b, 11, seed);
        b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
      } else {
        set_crc(b, seed);
      }
      if (made.size() > 300) // (in version 4 the same comes back after 256 packets)
        made.clear();
      auto &w = made[std::string(reinterpret_cast<char *>(b), kFullBytes) + std::to_string(rate)];
      if (w.empty()) {
        std::vector<int> sy;
        symbols_from_bytes(b, m, sy), w = elrs_burst(m, sy, 5e6, mirrored ? -0.37e6 : 0.37e6, 0, 1, 0);
      }
      const size_t at = out.size();
      out.resize(at + 2 * slot);
      if (ratio && (k & 255) % static_cast<unsigned>(ratio) == 0) {
        g_free.push_back({at / 2, seq[index], &m});
        continue;
      }
      if (lost)
        continue;
      for (size_t i = 0; i < std::min(slot, w.size()); i++)
        out[at + 2 * i] = static_cast<int8_t>(std::lround(40 * w[i].real())), out[at + 2 * i + 1] = static_cast<int8_t>(std::lround((mirrored ? -40 : 40) * w[i].imag()));
    }
  }
  std::mt19937 rng(1); // (without any noise it does not know what a packet is)
  std::normal_distribution<float> g(0, 2.5f);
  std::vector<int8_t> noise(1 << 16);
  for (int8_t &x : noise)
    x = static_cast<int8_t>(std::lround(g(rng)));
  for (size_t i = 0, from = 0; i < out.size(); i++, from = i % 4096 ? from : rng())
    out[i] = static_cast<int8_t>(out[i] + noise[(from + i) & 0xffff]);
  return out;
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
    g_listened = false, g_slow = now_s() - t > 10 * slot;
    if (g_slow)
      SAY("slow %u\n", k);
    send(k);
    if (mem(kCtl + 4 * 28) != out || g_listened)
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
uint32_t Cyw43Chip::gain_word(int step) { return static_cast<uint32_t>(step); }
int Cyw43Chip::open_ring(uint32_t, uint32_t, uint32_t) {
  int f[2];
  if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, f) != 0)
    throw std::runtime_error("socketpair");
  const int big = 1 << 20;
  const timeval wait = {0, 100000};
  ::setsockopt(f[0], SOL_SOCKET, SO_SNDBUF, &big, sizeof big), ::setsockopt(f[1], SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
  if (g_ring >= 0)
    ::close(g_ring);
  g_ring = f[0];
  return f[1];
}
ssize_t Cyw43Chip::read_ring(int ring, void *to, size_t n) { return ::read(ring, to, n); }
void Cyw43Chip::close_ring(int ring) { ::close(ring); }
std::array<uint16_t, 48> Cyw43Chip::tune(int) { return {}; }
void Cyw43Chip::open() { _ops = 1; }
void Cyw43Chip::close() { _ops = -1; }
void Cyw43Chip::lost() { close(); }
bool Cyw43Chip::tidy() { return true; }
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
      if (at == "turn" && i + 1 < o.size() && o[i + 1].op == kBlock && o[i + 1].addr == kPkt) { // (between the two parts)
        l.unlock();
        const uint32_t round = (mem(kCtl + 4 * 33) | 31) + 1, count = mem(kCtl + 4 * 29); // (what is not below the count does not go out)
        const int first = turned(x.addr);
        if (first >= 0 && ((count > round && turned(kPkt) == !first) || (count > round + 1 && turned(kPkt + 64) == !first)))
          hold(true);
        l.lock();
      }
      if (at == "packets" && i + 1 < o.size() && o[i + 1].op == kBlock && o[i + 1].addr == kPkt) {
        l.unlock();
        const auto says = [](uint32_t a, uint32_t end, int what) {
          for (; a < end; a += 64)
            if (!(mem(a) >> 31) && aux1(a) == what)
              return true;
          return false;
        };
        if (says(x.addr, x.addr + x.val, 0) && says(kPkt, kPkt + o[i + 1].val, 1))
          hold(true);
      }
    } else {
      if (x.addr == kCtl + 4 * 3 && x.val > 3000000 && at == "rate")
        l.unlock(), hold(), l.lock();
      g_mem[x.addr] = x.val;
      if (x.addr == kCtl + 4 * 5 && at == "turn") {
        l.unlock();
        const int now = turned(kPkt + 64 * ((x.val - 1) & 31) + 64 * 32), next = turned(kPkt + 64 * (x.val & 31));
        if (now >= 0 && next == !now && mem(kCtl + 4 * 29) > x.val)
          hold(true);
      }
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
void Cyw43Rx::start(const Cyw43Config &, const Cyw43Answers *a) { reset(), SAY(a ? "listen and answer%s\n" : "listen%s\n", a && a->dry ? " dry" : ""), _running = true, _answers = a; }
size_t Cyw43Rx::read(int8_t *b, size_t n) { // as fast as it comes from the air
  static const std::vector<int8_t> all = heard();
  static size_t at = 0;
  static double t = now_s();
  t += static_cast<double>(n) / 1e7, nap(t - now_s()), std::memset(b, 0, n);
  const size_t some = std::min(n, all.size() - at);
  return std::copy_n(all.begin() + static_cast<long>(at), some, b), at += some, n;
}
void Cyw43Rx::stop() {
  if (_running)
    SAY("deaf\n"), g_used = true, set(kIoctlAt, 0xdeadbeef); // (whatever a run leaves there)
  _running = false;
}
bool Cyw43Rx::hop_at(uint64_t, int) { return true; }
void Cyw43Rx::hop_now(int) {}
void Cyw43Rx::set_gain(int) {}
void Cyw43Rx::answers_head(const Cyw43TxHead &) {}
bool Cyw43Rx::answer_at(uint64_t sample, const Cyw43TxPacket &p) {
  using namespace studio::elrs;
  _asked++;
  if (!_answers)
    return SAY("answer unasked\n"), true;
  static const auto los = Packer("one", 50, 0, g_ota).los();
  static uint64_t before = 0;
  if (!g_free.empty() && sample < before + static_cast<uint64_t>(4.5 * g_free.front().m->slot_us)) // (the chip sends them in order, and one needs its time)
    SAY("answer-close\n");
  before = sample;
  for (const Free &f : g_free) {
    const double us = (static_cast<double>(sample) - static_cast<double>(f.at)) / 5, burst = 1e6 * f.m->burst_s(), silence = f.m->slot_us - burst;
    if (std::abs(us) > f.m->slot_us / 2.0)
      continue;
    std::vector<int> sy;
    for (size_t i = 0; i < static_cast<size_t>(f.m->payload_syms); i++)
      sy.push_back(static_cast<int>(p[1 + i / 4] >> (8 * (i % 4)) & 255));
    uint8_t b[kFullBytes] = {0};
    int fixed = 0;
    const bool whole = bytes_from_symbols(sy.data(), *f.m, b, &fixed) && !fixed;
    std::string hex;
    for (int i = 0; i < f.m->bytes; i++) {
      char h[3];
      std::snprintf(h, sizeof h, "%02x", b[i]), hex += h;
    }
    SAY("answer %.0f %d %d %s\n", us, los.at(p[0]) - 2398, whole && los.at(p[0]) - 2398 == f.channel && us > 350 - silence && us + burst + 300 < f.m->slot_us, hex.c_str());
    return true;
  }
  if (g_free.empty() || sample < g_free.back().at)
    return SAY("answer nowhere\n"), true;
  return SAY("answer-after %.0f\n", static_cast<double>(sample - g_free.back().at) / 5e3), true;
}
Cyw43Rx::Stats Cyw43Rx::stats() {
  Stats s;
  s.sent = _asked, s.temp = given("HOT") ? 90 : 40;
  if (!_running) // (as the chip: not before it has stopped)
    s.chip_behind = 70, s.chip_late = static_cast<unsigned>(given("LAPPED"));
  return s;
}
} // namespace wsdr
