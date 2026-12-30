// SPDX-License-Identifier: GPL-2.0-only
// Without a radio: CRSF, channels into packets and back, the serial ports (on a pseudo terminal), and the sticks from keys.
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>

#include <fcntl.h>
#include <pty.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "../src/app/app.h"
#include "packet.h"
#include "ports.h"

namespace studio {
std::mutex &fftw_plan_mutex() {
  static std::mutex m;
  return m;
}
} // namespace studio
using namespace studio::elrs;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static void test_crsf() {
  crsf::Channels c, d{};
  for (size_t i = 0; i < 16; i++)
    c[i] = static_cast<uint16_t>(172 + 109 * i);
  const auto f = crsf::channels_frame(c);
  CHECK(f.size() == 26 && f[0] == 0xC8 && f[1] == 24 && f[2] == 0x16);
  crsf::Parser p;
  std::vector<uint8_t> s{0x00, 0xC8, 0x18}; // noise that looks like a head
  s.insert(s.end(), f.begin(), f.end());
  auto bad = f;
  bad[9] ^= 1;
  s.insert(s.end(), bad.begin(), bad.end());
  int got = 0;
  for (const uint8_t b : s) // a byte at a time
    got += p.feed(&b, 1, d);
  s.assign(64, 0); // (what the noise announced must have come before it is thrown away)
  got += p.feed(s.data(), s.size(), d);
  CHECK(got == 1 && c == d);
  const std::vector<std::pair<int, int>> rates = {{50, 2}, {100, 4}, {150, 5}, {250, 7}, {333, 8}, {500, 9}}; // ExpressLRS's numbers
  for (const auto &[hz, number] : rates)
    CHECK(crsf::link_frame(crsf::Link{-87, 99, hz})[8] == number);
  const auto l = crsf::link_frame(crsf::Link{-87, 99, 50});
  CHECK(l.size() == 14 && l[2] == 0x14 && l[3] == 87 && l[5] == 99 && l[8] == 2);
  crsf::Both both;
  both.dbm1 = -74, both.dbm2 = -80, both.quality = 98, both.snr = -6, both.antenna = 1, both.rate_hz = 333, both.down_dbm = -91, both.down_quality = 96;
  const auto m = crsf::link_frame(both);
  CHECK((m.size() == 14 && std::vector<uint8_t>(m.begin() + 2, m.end() - 1) == std::vector<uint8_t>{0x14, 256 - 74, 256 - 80, 98, 250, 1, 8, 0, 256 - 91, 96, 0}));
  CHECK(l[0] == 0xC8 && m[0] == 0xEA); // (to a flight controller, to a radio)
}

static void test_packets() {
  std::mt19937 rng(1);
  for (const char *phrase : {"cardputer bench a", "cardputer bench b"}) {
    Packer pack(phrase);
    const Uid uid = uid_of_phrase(phrase);
    CHECK(pack.los().size() == 80 && pack.mirrored() == !(uid[5] & 1));
    Unpacker un;
    crsf::Channels in = crsf::at_rest(), out;
    uint8_t b[kBytes];
    Packer::Packet w;
    int syncs = 0, known_after = -1;
    bool was = false; // armed, by the last packet with sticks
    for (unsigned k = 0; k < 2000; k++) {
      if (k % 20 == 0) {
        for (size_t i = 0; i < 4; i++)
          in[i] = static_cast<uint16_t>(172 + rng() % 1640);
        in[4] = rng() % 2 ? crsf::kHigh : crsf::kLow;
        for (size_t i = 5; i < 11; i++)
          in[i] = std::array<uint16_t, 3>{crsf::kLow, crsf::kMid, crsf::kHigh}[rng() % 3];
        in[11] = rng() % 2 ? crsf::kHigh : crsf::kLow;
      }
      pack.packet(k, in, b, w);
      CHECK(seed_of(b) == link_seed(uid) && pack.los()[w[0]] == 2398 + hop_sequence(uid)[k / static_cast<unsigned>(pack.mode().hop_every) % kHopLength]);
      if (packet_type(b) == kSync) {
        syncs++;
        continue;
      }
      const crsf::Channels before = out;
      const bool all = un.packet(b, static_cast<uint8_t>(k), 0, link_seed(uid), out), first = (in[4] == crsf::kHigh) != was;
      was = in[4] == crsf::kHigh;
      if (first) { // (the one that arms or disarms is held, that one only)
        CHECK(!all && (k == 0 || out == before));
        continue;
      }
      if (all && known_after < 0)
        known_after = static_cast<int>(k);
      for (size_t i = 0; i < 4; i++)
        CHECK(std::abs(out[i] - in[i]) <= 1);
      CHECK(out[4] == in[4]);
      if (k % 20 >= 8) // (each switch has been sent since)
        for (size_t i = 5; i < 12; i++)
          CHECK(out[i] == in[i]);
    }
    CHECK(syncs > 5 && known_after >= 6 && known_after < 20);
    un.forget();
    CHECK(!un.packet(b, 0, 0, link_seed(uid), out));
  }
}

static void test_rates() { // what differs from one rate to the next
  const std::array<int, 6> rate = {50, 100, 150, 250, 333, 500}, number = {9, 8, 7, 6, 5, 4}, sf = {8, 7, 7, 6, 5, 5};
  for (size_t i = 0; i < 6; i++) {
    Packer pack("cardputer bench a", rate[i]);
    const Mode &m = pack.mode();
    const auto h = pack.head();
    CHECK(static_cast<int>(h[0]) == m.preamble + 5 + m.fine_syms && static_cast<int>(h[1]) == m.payload_syms && static_cast<int>(h[3]) == sf[i]);
    const auto turned = Packer("cardputer bench b", rate[i]).head(); // the same chirps the other way: each direction, and each jump between two
    CHECK(h[4] == 0 && turned[4] == 1 && turned[0] == h[0]);
    for (size_t j = 8; j < 8 + h[0]; j++) {
      CHECK((turned[j] & 0xffff) == (h[j] & 0xffff) && ((turned[j] ^ h[j]) >> 16 & 3) == 1);
      CHECK((static_cast<int16_t>(h[j] >> 16 & 0xfffc) + static_cast<int16_t>(turned[j] >> 16 & 0xfffc)) % (4 << sf[i]) == 0);
    }
    CHECK((h[2] & 0xffff) == 53248u >> sf[i] && h[2] >> 16 == 65536 / (h[2] & 0xffff) - 1);
    uint8_t b[kFullBytes], back[kFullBytes];
    Packer::Packet p;
    int syncs = 0;
    for (unsigned k = 0; k < static_cast<unsigned>(80 * m.hop_every); k++) {
      pack.packet(k, crsf::at_rest(), b, p);
      std::vector<int> sy;
      for (int j = 0; j < m.payload_syms; j++)
        sy.push_back(static_cast<int>(p[static_cast<size_t>(1 + j / 4)] >> (8 * (j % 4)) & 255));
      CHECK(bytes_from_symbols(sy.data(), m, back) && std::equal(b, b + m.bytes, back));
      if (packet_type(b) == kSync) {
        syncs++;
        CHECK(b[3] >> 4 == number[i] && b[2] == (k & 255) && (b[3] & 1) == !is_full(rate[i]));
      }
    }
    CHECK(syncs == m.hop_every / 2);
  }
  bool threw = false;
  try {
    Packer("x", 200);
  } catch (const std::exception &) {
    threw = true;
  }
  CHECK(threw);
  // to the radio: 4 ms a packet, and it was 0.1 ms late
  const crsf::Frame f = crsf::timing_frame(0.004, -0.0001);
  const uint8_t want[14] = {0xEA, 13, 0x3A, 0xEA, 0xEE, 0x10, 0, 0, 0x9C, 0x40, 0xFF, 0xFF, 0xFC, 0x18};
  CHECK(f.size() == 15 && std::equal(want, want + 14, f.begin()));
}

static void test_full() { // packets of 13 bytes, there and back; and what other transmitters send: 12 and 16 channels
  std::mt19937 rng(3);
  Packer pack("cardputer bench a", 333);
  const Uid uid = uid_of_phrase("cardputer bench a");
  Unpacker un;
  crsf::Channels in, out;
  uint8_t b[kFullBytes], as8[kBytes];
  Packer::Packet p;
  int held = 0, turns = 0;
  for (unsigned k = 0; k < 500; k++) {
    for (auto &v : in)
      v = static_cast<uint16_t>(rng() % 2048);
    in[4] = static_cast<uint16_t>(k / 10 % 2 ? 1500 : 500); // (it changes seldom: each time takes a packet more)
    pack.packet(k, in, b, p);
    CHECK(from_full(b, as8) == link_seed(uid) && crc16(b, 11, static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ 3)) == (b[11] | b[12] << 8));
    if (packet_type(b) != kSticks)
      continue;
    const bool turned = held >= 7 && (out[4] == crsf::kHigh) != (in[4] > crsf::kMid);
    if (!un.full(b, false, out)) { // (some are waited for: it could be a link with 12)
      CHECK(turned || held < 7);
      held += !turned, turns += turned;
      if (turned)
        CHECK(un.full(b, false, out)); // (the same again: it counts)
      continue;
    }
    CHECK(!turned);
    CHECK(out[12] == crsf::kMid && (out[4] == crsf::kHigh) == (in[4] > crsf::kMid));
    for (const size_t i : {0, 1, 2, 3, 5, 6, 7, 8})
      CHECK(out[i] == (in[i] & ~1));
  }
  CHECK(held == 7 && turns == 49);
  // As other transmitters send it: channel n has the value v[n]. AUX1 is low, AUX2 high: one taken for the other says armed
  crsf::Channels v = {600, 700, 180, 800, 190, 1800, 900, 1000, 1100, 1200, 1300, 1400, 1500, 1600, 1700, 1750};
  const auto sent = [&](int channels, bool second) {
    const auto four = [&](size_t at, size_t first) {
      uint64_t w = 0;
      for (size_t i = 0; i < 4; i++)
        w |= static_cast<uint64_t>(v[first + i] >> 1) << (10 * i);
      for (size_t j = 0; j < 5; j++)
        b[at + j] = static_cast<uint8_t>(w >> (8 * j));
    };
    b[0] = static_cast<uint8_t>((v[4] > crsf::kMid) << 7 | second << 6);
    four(1, channels == 16 && second ? 8 : 0), four(6, channels == 16 ? (second ? 12 : 4) : second ? 9 : 5);
    return b;
  };
  const auto right = [&](int channels) { // out is what a link with so many gives
    bool ok = true;
    for (size_t i = 0; i < 12; i++)
      ok &= out[i] == (i == 4 ? (v[4] > crsf::kMid ? crsf::kHigh : crsf::kLow) : i > 8 && channels == 8 ? crsf::at_rest()[i] : v[i]);
    return ok && out[12] == (channels == 8 ? crsf::kMid : v[12]) && (channels != 16 || std::equal(v.begin() + 13, v.end(), out.begin() + 13));
  };
  for (const int n : {12, 16})
    for (const bool begin : {false, true}) {
      un.forget();
      for (int i = 0; i < 3; i++) // (the first time the other half is not known yet)
        CHECK(!un.full(sent(n, begin ^ (i & 1)), n == 16, out));
      CHECK(un.full(sent(n, !begin), n == 16, out) && right(n));
    }
  un.forget();
  for (int i = 0; i < 6; i++) // 12, and the second set is lost at first: the other channels are not guessed
    CHECK(!un.full(sent(12, false), false, out));
  CHECK(un.full(sent(12, true), false, out) && right(12));
  // The radio is set to another number of channels, and the sync packets that say so do not come for a while; long after the last one, or right after
  const auto sticks = [&] { return out[0] == v[0] && out[1] == v[1] && out[2] == v[2] && out[3] == v[3]; };
  for (const int from : {8, 12, 16})
    for (const int to : {8, 12, 16})
      for (const bool begin : {false, true})
        for (const bool soon : {false, true})
          for (const uint16_t aux2 : {190, 992, 1800}) {
            if (from == to)
              continue;
            un.forget(), v[5] = aux2;
            bool second = false;
            for (int i = 0; i < 40; i++, second = !second)
              un.full(sent(from, second && from != 8), from == 16, out);
            if (soon)
              un.sync(from == 16);
            int odd = 0, shifted = 0;
            second = begin;
            for (int i = 0; i < 60; i++, second = !second)
              if (un.full(sent(to, second && to != 8), from == 16, out))
                odd += !sticks() || out[4] >= crsf::kMid, shifted += out[5] != v[5];
            CHECK(odd == 0 || (from == 12 && to == 16)); // (nothing shows this one before the sync packet: ExpressLRS's own receivers have to wait for it, too)
            CHECK(shifted <= (from == 16 && to == 8 ? 13 : from == 16 || to == 16 ? 60 : 0));
            const bool other = (from == 16) != (to == 16);
            un.sync(to == 16);
            if (other)
              CHECK(!un.full(sent(to, false), to == 16, out)); // (one alone does not count)
            un.sync(to == 16);
            int got = 0, wrong = 0;
            for (int i = 0; i < 20; i++, second = !second)
              if (un.full(sent(to, second && to != 8), to == 16, out))
                got++, wrong += !right(to) && !(i == 0 && from == 8 && right(8)); // (from 8 to 12: the new ones one packet later)
            CHECK(got >= 12 && wrong == 0);
          }
  // Another model: its sync packets come first, and then still two packets of the last one
  for (const int to : {8, 12, 16})
    for (const bool begin : {false, true}) {
      un.forget(), v[5] = 1800;
      for (int i = 0; i < 40; i++)
        un.full(sent(to == 16 ? 12 : 16, i & 1), to != 16, out);
      un.sync(to == 16), un.sync(to == 16);
      CHECK(!un.full(sent(to == 16 ? 12 : 16, begin), to == 16, out) && !un.full(sent(to == 16 ? 12 : 16, !begin), to == 16, out));
    }
  // One that says "16" and then again "8": nothing has changed
  un.forget();
  for (int i = 0; i < 9; i++)
    un.full(sent(8, false), false, out);
  un.sync(true);
  CHECK(!un.full(sent(8, false), true, out));
  un.sync(false);
  CHECK(un.full(sent(8, false), false, out) && right(8));
  un.sync(true);
  CHECK(!un.full(sent(8, false), true, out)); // (two in a row it must be)
  un.sync(false);
  CHECK(un.full(sent(8, false), false, out) && right(8)); // (at once: nothing was forgotten)
  // 16 channels: the packet that says AUX1 has gone low is lost, the next one is of the second set
  un.forget(), v[4] = crsf::kHigh;
  for (int i = 0; i < 6; i++)
    un.full(sent(16, i & 1), true, out);
  CHECK(out[4] == crsf::kHigh);
  v[4] = 190;
  CHECK(!un.full(sent(16, true), true, out) && un.full(sent(16, false), true, out) && out[4] == crsf::kLow); // (two of them, whichever)
  // The other way round: armed stays armed when the radio goes from 16 to 8 or 12, wherever AUX2 is
  for (const int to : {8, 12})
    for (const uint16_t aux2 : {190, 992, 1800}) {
      un.forget(), v[4] = 1700, v[5] = aux2;
      for (int i = 0; i < 6; i++)
        un.full(sent(16, i & 1), true, out);
      CHECK(right(16));
      for (int i = 0; i < 30; i++)
        if (un.full(sent(to, to == 12 && (i & 1)), true, out))
          CHECK(out[4] == crsf::kHigh);
    }
  v[4] = 190;
  // A weak link goes on: 12 or 16 channels, three packets of four are lost
  for (const int n : {12, 16}) {
    un.forget();
    int row = 0, most = 0;
    for (int i = 0, all = 0; i < 400000; i++) {
      if (i % 300 == 299 && rng() % 4 == 0)
        un.sync(n == 16);
      if (rng() % 4)
        continue;
      row = un.full(sent(n, i & 1), n == 16, out) || ++all < 20 ? 0 : row + 1, most = std::max(most, row);
    }
    CHECK(most < (n == 16 ? 16 : 1));
  }
  un.forget(); // what this rate does not send is at rest then, not where another rate left it
  for (auto &v : in)
    v = crsf::kHigh;
  unsigned n = 1;
  for (pack.packet(n, in, b, p); packet_type(b) != kSticks; n++)
    pack.packet(n + 1, in, b, p);
  for (int i = 0; i < 7; i++)
    un.full(b, false, out);
  CHECK(un.full(b, false, out));
  for (size_t i = 9; i < 16; i++)
    CHECK(out[i] == (i == 12 ? crsf::kMid : crsf::at_rest()[i]));
}

static void test_wide() { // "wide" switches: which one it is, the packet counter says
  const uint16_t seed = link_seed(uid_of_phrase("cardputer bench a"));
  for (const int ratio : {0, 4}) {
    Unpacker un;
    crsf::Channels out;
    bool all = false;
    for (int n = 0; n < 16; n++) {
      const int sw = ((n & 7) + (n >> 3)) % 8;
      uint8_t b[kBytes] = {0};
      b[6] = static_cast<uint8_t>(0x80 | (sw == 7 ? 3 : ratio ? 64 | sw * 9 : sw * 18)); // (64: a telemetry bit, not the switch's)
      set_crc(b, static_cast<uint16_t>(seed ^ (n % 8 + 1) << 8));
      all = un.packet(b, static_cast<uint8_t>(n), ratio, seed, out);
      CHECK(all == (n >= 6));
    }
    CHECK(out[4] == crsf::kHigh);
    for (int i = 0; i < 7; i++)
      CHECK(out[static_cast<size_t>(5 + i)] == 191 + i * (ratio ? 9 : 18) * 1601 / (ratio ? 63 : 127));
  }
}

static void test_arming() { // one damaged packet that passes its CRC by chance must neither arm nor disarm, nor leave anything behind
  const uint16_t seed = link_seed(uid_of_phrase("cardputer bench a"));
  for (const bool wide : {false, true}) {
    Unpacker un;
    crsf::Channels out;
    int n = 0; // the packet counter
    const auto turn = [&](int k) { return wide ? ((k & 7) + (k >> 3 & 1)) % 8 : k % 7; };
    // A packet: sticks all of that value; the switch whose turn it is at its place `at` (0: low)
    const auto give = [&](bool armed, int stick = 512, int at = 0) {
      uint8_t b[kBytes] = {0};
      const uint64_t w = static_cast<uint64_t>(stick) * (1 | 1ull << 10 | 1ull << 20 | 1ull << 30);
      for (int j = 0; j < 5; j++)
        b[1 + j] = static_cast<uint8_t>(w >> (8 * j));
      const int k = n++ & 255;
      b[6] = static_cast<uint8_t>(armed << 7 | (wide ? at : turn(k) << 3 | at));
      set_crc(b, wide ? static_cast<uint16_t>(seed ^ (k % 4 + 1) << 8) : seed);
      return un.packet(b, static_cast<uint8_t>(k), 0, seed, out);
    };
    // 'A' armed, 'd' disarmed: what comes out of each packet; '-': nothing
    const auto run = [&](const char *in) {
      std::string s;
      for (; *in; in++)
        s += !give(*in == 'A') ? '-' : out[4] == crsf::kHigh ? 'A' : 'd';
      return s;
    };
    const auto begin = [&](bool armed = false) { // a link that knows its switches
      un.forget(), n = 0;
      for (int i = 0; i < 16; i++)
        give(armed);
    };
    for (const auto &[in, want] : std::vector<std::pair<const char *, std::string>>{{"ddAdd", "dd-dd"}, {"ddAAAdd", "dd-AA-d"}, {"dAdAdAd", "d-d-d-d"}, {"ddAAdAA", "dd-A-AA"}}) {
      begin();
      CHECK(run(in) == want);
    }
    begin(true);
    CHECK(run("AAAdAAA") == "AAA-AAA");
    CHECK(run("AAdddAA") == "AA-dd-A");
    // The one that is dropped had other sticks, and another place for each switch in turn: nothing of it is there after that
    for (int bad = 0; bad < 16; bad++) {
      begin();
      const crsf::Channels calm = out;
      for (int i = 0; i < bad; i++)
        give(false);
      CHECK(!give(true, 1000, 5) && give(false) && out == calm);
      for (int i = 0; i < 6; i++)
        CHECK(give(false) && out == calm);
      begin(true); // the same while armed: no throttle, no switch and no "disarmed" of it
      const crsf::Channels armed = out;
      for (int i = 0; i < bad; i++)
        give(true);
      CHECK(!give(false, 0, 5) && give(true) && out == armed);
      for (int i = 0; i < 6; i++)
        CHECK(give(true) && out == armed);
    }
    // The one that is confirmed counts, its switch too
    begin();
    const int which = turn(n);
    CHECK(which < 7 && !give(true, 512, 5) && give(true));
    CHECK(out[4] == crsf::kHigh && out[static_cast<size_t>(5 + which)] > crsf::kLow);
    begin();
    CHECK(!give(true));
    un.forget();
    for (int i = 0; i < 16; i++) // (forgotten: the next one is the first again, and arms with the second as any other)
      give(false);
    CHECK(run("Ad") == "-d");
    un.forget(), n = 0, give(true), un.forget(), n = 0, give(true); // (held anew: with the link before it is forgotten, and none of the switches is known)
    int late = 0;
    while (!give(false))
      late++;
    CHECK(late > 5);
    un.forget();
    int calm = 0, armed = 0;
    for (n = 0; !give(false);)
      calm++;
    for (un.forget(), n = 0; !give(true);) // a link that comes up armed is there as soon as one that does not
      armed++;
    CHECK(calm == armed && calm == 6 && out[4] == crsf::kHigh);
  }
}

static void test_arming_full() { // the same at 100 and 333 Hz: 8, 12 and 16 channels, and version 4 with "armed" and AUX1 each by itself
  for (const int ota : {3, 4})
    for (const int n : {8, 12, 16}) {
      if (ota == 4 && n > 8)
        continue;
      Unpacker un(ota);
      crsf::Channels out;
      int turn = 0;
      // One packet: the sticks, and in version 4 the rest too, all of one value; AUX1 by itself
      const auto give = [&](bool armed, int stick = 512, int aux1 = -1, bool other = false) { // other: of the set whose turn it is not (8 channels: that there is none of)
        const bool second = (n > 8 && turn++ & 1) != other;
        const auto four = [](uint8_t *at, uint64_t first, uint64_t v) {
          for (uint64_t j = 0, w = first | v << 10 | v << 20 | v << 30; j < 5; j++)
            at[j] = static_cast<uint8_t>(w >> (8 * j));
        };
        uint8_t b[kFullBytes] = {0};
        const auto v = static_cast<uint64_t>(stick), a = static_cast<uint64_t>(aux1 >= 0 ? aux1 : armed ? 896 : 95);
        b[0] = static_cast<uint8_t>(armed << 7 | second << 6);
        four(b + 1, v, v), four(b + 6, ota == 4 || (n == 16 && !second) ? a : v, v);
        return un.full(b, n == 16, out);
      };
      const auto run = [&](const char *in) {
        std::string s;
        for (; *in; in++)
          s += !give(*in == 'A') ? '-' : out[4] >= crsf::kMid ? 'A' : 'd';
        return s;
      };
      const auto begin = [&](bool armed = false) {
        un.forget(), un.sync(n == 16), turn = 0;
        int late = 0;
        while (!give(armed) && late < 50)
          late++;
        for (int i = 0; i < 16; i++)
          give(armed);
        return late;
      };
      CHECK(begin(true) == begin() && begin() == (n == 8 ? 7 : 3)); // (a link that comes up armed is there as soon as another)
      for (const auto &[in, want] : std::vector<std::pair<const char *, std::string>>{{"ddAdd", "dd-dd"}, {"ddAAAdd", "dd-AA-d"}, {"dAdAdAd", "d-d-d-d"}, {"ddAAdAA", "dd-A-AA"}}) {
        begin();
        CHECK(run(in) == want);
      }
      begin(true);
      CHECK(run("AAAdAAA") == "AAA-AAA");
      CHECK(run("AAdddAA") == "AA-dd-A");
      for (const bool armed : {false, true})
        for (int bad = 0; bad < 4; bad++) { // nothing of the one that is dropped is there after that: no stick, no switch
          begin(armed);
          const crsf::Channels was = out;
          for (int i = 0; i < bad; i++)
            give(armed);
          for (const bool other : {false, true}) {
            CHECK(!give(!armed, armed ? 0 : 1000, -1, other));
            for (int i = 0; i < 30; i++)
              CHECK(give(armed) && out == was);
          }
        }
      begin(); // what is confirmed counts, all of it: of 12 and 16 channels the two packets have a half each
      CHECK(!give(true, 700) && give(true, 700));
      for (size_t i = n > 8 ? 5 : 0; i < 12 && n > 8; i++)
        CHECK(out[i] == 1400);
      if (n == 8 && ota == 3) { // and what is dropped does not count as the other half: the first true one still shows that there are more than 8 now
        begin(), give(true, 512, -1, true);
        for (int i = 0; i < 30; i++)
          give(false);
        CHECK(!give(false, 512, -1, true));
      }
      begin();
      CHECK(!give(true));
      un.forget(), un.sync(n == 16); // held, and forgotten with its link
      for (int i = 0; i < 9; i++)
        give(false);
      CHECK(run("Ad") == "-d");
      if (ota == 3)
        continue;
      begin(); // AUX1 alone, "armed" says nothing: and the other way round
      const crsf::Channels calm = out;
      CHECK(!give(false, 512, 900) && give(false) && out == calm);
      CHECK(!give(true, 512, 95) && give(false) && out == calm);
      CHECK(!give(false, 512, 900) && give(false, 512, 900) && out[4] == 1800 && out[13] == crsf::kLow);
      begin();
      CHECK(!give(true, 512, 95) && give(true, 512, 95) && out[4] == 190 && out[13] == crsf::kHigh);
      begin();
      CHECK(!give(false, 512, 900) && !give(true, 512, 95) && !give(false, 512, 500) && give(false) && out == calm); // damaged ones that do not agree
      begin(), give(true, 512, 95), give(true, 512, 95);
      CHECK(!give(false, 512, 95) && give(true, 512, 95) && out[4] == 190 && out[13] == crsf::kHigh); // (armed by another switch: AUX1 is low, and it stays armed)
      for (const int step : {100, 101, -100, -101}) { // from the middle: an eighth of the way is the most that one packet can do
        begin(), give(false, 512, 496), give(false, 512, 496);
        CHECK(give(false, 512, 496 + step) == (std::abs(step) == 100));
        CHECK(give(false, 512, 496) && out[4] == 992);
      }
      begin(); // a knob on AUX1 goes on in small steps
      for (int a = 95; a < 900; a += 100)
        CHECK(give(false, 512, a) && out[4] == 2 * a);
      begin(), un.sync(true); // more than 8 channels, for the first packet or for good: nothing, and nothing of it stays
      uint8_t b[kFullBytes] = {0xC0};
      CHECK(!un.full(b, false, out) && give(false) && out == calm);
      b[0] = 0x80, un.sync(true), un.sync(true);
      CHECK(!un.full(b, true, out) && !un.full(b, true, out) && give(false) && out == calm);
    }
}

static void test_version4() { // packets as ExpressLRS 4.1.0's own code makes them, with the phrase "cardputer bench a"
  const Uid uid = uid_of_phrase("cardputer bench a");
  const auto q = hop_sequence(uid, 4);
  const std::array<uint8_t, 12> hops = {40, 69, 23, 60, 4, 54, 14, 15, 44, 12, 71, 9};
  CHECK(std::equal(hops.begin(), hops.end(), q.begin()) && q[239] == 27);
  // Sticks 600, 704, 184, 800; AUX1 and 2 high, AUX3 low, AUX4 in the middle; armed; packet number 37
  const uint8_t wide[] = {0x70, 0x0b, 0x31, 0x75, 0x00, 0x62, 0xc0, 0xfe}, hybrid[] = {0xe4, 0x0b, 0x31, 0x75, 0x00, 0x62, 0xc5, 0x0c}, eight[] = {0x84, 0x2c, 0x81, 0xc5, 0x05, 0x64, 0x80, 0x03, 0xfe, 0x05, 0x7c, 0x12, 0x03};
  CHECK(seed_of(wide) == (link_seed(uid, 4) ^ 37) && seed_of(hybrid) == (link_seed(uid, 4) ^ 37) && crc16(eight, 11, static_cast<uint16_t>(seed16(uid, 4) ^ 37)) == 0x0312);
  crsf::Channels out;
  const auto sticks = [&] { return std::abs(out[0] - 600) < 2 && std::abs(out[1] - 704) < 2 && std::abs(out[2] - 184) < 2 && std::abs(out[3] - 800) < 2; };
  for (const bool is_hybrid : {false, true}) {
    Unpacker un(4);
    out = crsf::at_rest();
    CHECK(!un.packet(is_hybrid ? hybrid : wide, 37, 64, link_seed(uid, 4), out, is_hybrid) && out == crsf::at_rest()); // (one alone does not arm here either)
    un.packet(is_hybrid ? hybrid : wide, 37, 64, link_seed(uid, 4), out, is_hybrid);
    CHECK(sticks() && out[4] == crsf::kHigh && out[13] == crsf::kHigh); // number 37's switch is AUX7: low. The hybrid one's is AUX2: high
    CHECK(out[5] == (is_hybrid ? crsf::kHigh : crsf::kLow) && out[10] == crsf::kLow);
  }
  { // "wide": six bits whatever the ratio is; and what is known of the switches is forgotten when the radio changes to the other way
    Unpacker un(4);
    bool all = false;
    for (int n = 0; n < 16; n++) {
      const int sw = ((n & 7) + (n >> 3)) % 8;
      uint8_t b[kBytes] = {0};
      b[6] = static_cast<uint8_t>(64 | (sw == 7 ? 3 : sw * 9)); // (64: telemetry's)
      all = un.packet(b, static_cast<uint8_t>(n), 0, link_seed(uid, 4), out, false);
      CHECK(all == (n >= 6));
    }
    for (int i = 0; i < 7; i++)
      CHECK(out[static_cast<size_t>(5 + i)] == 191 + i * 9 * 1601 / 63);
    uint8_t b[kBytes] = {0};
    CHECK(all && !un.packet(b, 16, 0, link_seed(uid, 4), out, true));
  }
  Unpacker un(4);
  int n = 0;
  while (!un.full(eight, false, out) && n < 20)
    n++;
  CHECK(n == 7 && sticks() && out[4] == 1792 && out[5] == 1792 && out[6] == 190 && out[7] == 992 && out[8] == crsf::kLow && out[12] == crsf::kMid && out[13] == crsf::kHigh);
  { // armed by another switch than AUX1: that is one thing, and AUX1 is another
    uint8_t b[kFullBytes];
    std::copy(eight, eight + kFullBytes, b), b[0] &= 0x7f;
    CHECK(!un.full(b, false, out) && un.full(b, false, out) && out[4] == 1792 && out[13] == crsf::kLow); // (it was armed before: two)
  }
  // Sync packets, ours the same to the last bit: 250 Hz with 1:64, 333 with 1:64. And how it hears us
  const uint8_t sync250[] = {0xf6, 0x00, 0x01, 0x1b, 0x05, 0x40, 0x9f, 0x43}, sync333[] = {0x02, 0x00, 0x01, 0x1c, 0x04, 0x40, 0x9f, 0x00, 0x00, 0x00, 0x00, 0x3a, 0xf7};
  uint8_t b[kFullBytes];
  Packer::Packet p;
  Packer("cardputer bench a", 250, 64, 4).packet(1, crsf::at_rest(), b, p);
  CHECK(std::equal(sync250, sync250 + 8, b));
  Packer("cardputer bench a", 333, 64, 4).packet(1, crsf::at_rest(), b, p);
  CHECK(std::equal(sync333, sync333 + 13, b));
  const uint8_t stats250[] = {0x5c, 0x80, 0xbd, 0xc8, 0x5d, 0x1c, 0x00, 0xaa}, stats333[] = {0x04, 0xbd, 0xc8, 0x5d, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8f, 0x81};
  for (const bool full : {false, true}) {
    crsf::Both l;
    CHECK(link_of(full ? stats333 : stats250, full, l, 4) && l.dbm1 == -61 && l.dbm2 == -72 && l.antenna == 1 && l.quality == 93 && l.snr == 7 && l.fits);
  }
  // Each rate: whole packets with sticks, armed or not, that are right for their number and for no other
  for (const int rate : kRates) {
    Packer pack("cardputer bench b", rate, 0, 4);
    const Uid u = uid_of_phrase("cardputer bench b");
    const bool full = is_full(rate);
    int syncs = 0;
    for (unsigned k = 0; k < 1000; k++) {
      auto c = crsf::at_rest();
      c[4] = k & 1 ? crsf::kHigh : crsf::kLow;
      pack.packet(k, c, b, p);
      const auto right = [&](unsigned count) { return full ? crc16(b, 11, static_cast<uint16_t>(seed16(u, 4) ^ count)) == (b[11] | b[12] << 8) : seed_of(b) == ((seed16(u, 4) ^ count) & 0x3FFF); };
      if (packet_type(b) == kSync) {
        CHECK(right(0) && hop_sequence(u, 4)[k / static_cast<unsigned>(pack.mode().hop_every) % kHopLength] == 40);
        syncs++;
        continue;
      }
      CHECK(right(k & 255) && !right((k + 1) & 255) && b[full ? 0 : 6] >> 7 == (k & 1));
      CHECK(!full || (b[6] | (b[7] & 3) << 8) == c[4] >> 1);
    }
    CHECK(syncs > 2);
  }
  CHECK(crsf::link_frame(crsf::Link{-87, 99, 250, 4})[8] == 27 && crsf::link_frame(crsf::Link{-87, 99, 333, 4})[8] == 28);
}

// What a radio has for its receiver, and the receiver does not confirm in time: it says so with number 14, at each rate and in both versions, and waits for the bit
static void test_anew() {
  for (const int ota : {3, 4})
    for (const bool full : {false, true}) {
      Pieces p(full, ota);
      const auto give = [&](int number) {
        uint8_t b[kFullBytes] = {kData};
        full ? b[0] = static_cast<uint8_t>(kData | number << (ota == 4 ? 3 : 2)) : b[1] = static_cast<uint8_t>(number);
        p.take_data(b);
        return p.turned();
      };
      CHECK(give(1) && !give(2) && give(14) && !give(1) && give(2) && !give(0)); // (each one turns it)
    }
}

static void test_arming_ratio() { // "wide" switches when every fourth packet is telemetry: the held one's switch has six bits as any other's, and the seventh is not its own
  const uint16_t seed = link_seed(uid_of_phrase("cardputer bench a"));
  Unpacker un;
  crsf::Channels out;
  for (int n = 0; n < 34; n++) {
    uint8_t b[kBytes] = {0};
    b[6] = static_cast<uint8_t>((n >= 32) << 7 | 64 | 21); // (telemetry's bit, and a third of the way)
    set_crc(b, static_cast<uint16_t>(seed ^ (n % 4 + 1) << 8));
    CHECK(un.packet(b, static_cast<uint8_t>(n), 4, seed, out) == (n >= 6 && n != 32));
  }
  CHECK(out[4] == crsf::kHigh && out[5] == 191 + 21 * 1601 / 63 && out[6] == out[5]); // (numbers 32 and 33: AUX2 and AUX3)
}

static void test_pieces() { // what the flight controller says, out of the receiver's answers
  const auto good = [](crsf::Frame f) { f.push_back(0); for (int c = 0; c < 256; c++) { f.back() = static_cast<uint8_t>(c); if (crsf::Frame g = f; crsf::for_radio(g)) return f; } return crsf::Frame{}; };
  const crsf::Frame a = good({0xC8, 10, 0x08, 0, 168, 0, 21, 0, 1, 44, 88}), ea = [&] { auto f = a; f[0] = 0xEA; return f; }();
  CHECK(a.size() == 12);
  for (const bool full : {false, true}) {
    const size_t room = full ? 10 : 5;
    const auto answer = [&](int number, size_t from, bool link = false) {
      std::array<uint8_t, 13> b{};
      b[0] = static_cast<uint8_t>(3 | (full ? number << 3 | link << 2 : 0)), b[1] = full ? 0 : static_cast<uint8_t>((link ? 1 : 2) | number << 2);
      const size_t at = full ? (link ? 5 : 1) : 2;
      for (size_t i = 0; i < (full && link ? 6 : room) && from + i < a.size(); i++)
        b[at + i] = a[from + i];
      return b;
    };
    Pieces p(full);
    crsf::Frame f;
    const auto take = [&](const std::array<uint8_t, 13> &b) { return p.take(b.data(), f); };
    CHECK(!take(answer(0, 0)) && !p.turned());                      // nothing has begun: it has nothing to say
    CHECK(!take(answer(2, 5)) && !p.turned());                      // not the first
    CHECK(!take(answer(1, 0)) && p.turned() && !take(answer(1, 0)) && p.turned()); // the same once more: it has not heard yet
    const int most = full ? 31 : 63;
    p = Pieces(full);
    CHECK(!take(answer(1, 0)) && p.turned() && !take(answer(most, 0)) && !p.turned()); // both begin anew
    if (full) {
      CHECK(!take(answer(1, 0)) && p.turned() && take(answer(0, 10)) && !p.turned() && f == ea);
      CHECK(!take(answer(0, 10)) && !p.turned());                   // the last one once more: it has been here
      CHECK(!take(answer(1, 0, true)) && take(answer(0, 6, true)) && f == ea); // beside how it hears us
      p = Pieces(full);
      CHECK(!take(answer(1, 0, true)) && !take(answer(1, 0)) && p.turned() && take(answer(0, 10)) && f == ea); // the same with more of it: it goes on after that
    } else {
      CHECK(!take(answer(1, 0)) && !take(answer(2, 5)) && !p.turned() && !take(answer(2, 5)) && !p.turned() && take(answer(0, 10)) && p.turned() && f == ea);
      CHECK(!take(answer(0, 10)) && p.turned());
      CHECK(!take(answer(1, 5)) && !p.turned() && !take(answer(1, 0)) && p.turned() && !take(answer(2, 5)) && take(answer(0, 10)) && f == ea); // it began anew
      p = Pieces(full), take(answer(1, 0)), take(answer(2, 5)), take(answer(0, 10));
      CHECK(!take(answer(1, 0, true)) && p.turned());               // only how it hears us
      CHECK(!take(answer(1, 0)) && !take(answer(3, 10)) && !take(answer(0, 10))); // one is missing: no frame
    }
  }
  for (const int kind : {0x14, 0x16, 0x17, 0x1C, 0x1D, 0x3A}) // (channels first of all: with a port that echoes they would come back as sticks)
    CHECK(good({0xC8, 5, static_cast<uint8_t>(kind), 1, 2, 3}).empty());
  { // channels inside of another frame
    crsf::Frame f = crsf::channels_frame(crsf::at_rest()), g{0xC8, 31, 0x7A, 1, 2, 3};
    g.insert(g.end(), f.begin(), f.end());
    CHECK(good(g).empty());
    g.back() ^= 1;
    CHECK(!good(g).empty());
  }
  CHECK(good({0x10, 5, 0x08, 1, 2, 3}).empty() && !good({0xC8, 5, 0x18, 1, 2, 3}).empty());
  {
    crsf::Parser in;
    crsf::Channels c;
    crsf::Frame f = crsf::channels_frame(crsf::at_rest());
    for (const int from : {0xC8, 0xEE, 0xEA}) {
      f[0] = static_cast<uint8_t>(from);
      CHECK(in.feed(f.data(), f.size(), c) == (from != 0xEA));
    }
  }
  crsf::Flight is;
  CHECK(crsf::about(ea, is) == crsf::About::Battery && is.volts == 16.8 && is.amps == 2.1 && is.mah == 300 && is.percent == 88);
  CHECK(crsf::about({0xEA, 3, 0x21, 0, 0}, is) == crsf::About::Mode && is.mode.empty());
  CHECK(crsf::about({0xEA, 6, 0x21, 'A', ' ', '\n', 'B', 0}, is) == crsf::About::Mode && is.mode == "A__B"); // (it goes out as a line)
  CHECK(crsf::about({0xEA, 4, 0x08, 0, 168, 0}, is) == crsf::About::Other && crsf::about({0xEA, 2, 0x02, 0}, is) == crsf::About::Other); // too short
  for (const crsf::Frame &bad : {crsf::Frame{}, {0xC8}, {0xC8, 1, 8, 0}, {0xC8, 200, 8, 0}, {0xC8, 10, 8, 0, 168}, {0xC8, 3, 8, 1, 2}}) {
    crsf::Frame g = bad;
    CHECK(!crsf::for_radio(g));
  }
}

// A radio with ExpressLRS 3 or 4 at the other end: what it makes of the answers, and what it sends
struct TheirRadio {
  bool full = false;
  int ota = 3;
  // the flight controller's frames: a piece counts when it is the next, and turns the bit; number 1 begins anew at any time; 0 is the last one, if there was one before it
  int next = 1;
  bool bit = false;
  crsf::Frame f;
  std::vector<crsf::Frame> got;
  int bad = 0;
  void piece(int number, const uint8_t *b, int n) {
    if (number == (full ? 31 : ota == 4 ? 127 : 63))
      return void((bit = !bit, next = 1, f.clear()));
    if (number == 1 && next > 1)
      next = 1, f.clear();
    if (number ? number != next : next == 1)
      return;
    bit = !bit, next++, f.insert(f.end(), b, b + n);
    if (!number)
      crsf::for_radio(f) ? got.push_back(f) : void(bad++), next = 1, f.clear();
  }
  // its own message for the receiver, in so many pieces: the next one only when the link statistics say that this one has come
  int pieces = 0, now = 0;
  bool wait = true;
  std::vector<int> told; // in which order they were confirmed
  crsf::Both link;
  void hear(const uint8_t *b) {
    CHECK(ota == 4 ? (b[0] & 3) < 2 : (b[0] & 3) == kTelemetry);
    const bool says = link_of(b, full, link, ota);
    if (ota == 4 && !full)
      piece(b[1] & 127, b + (says ? 6 : 2), says ? 1 : 5);
    else if (full)
      piece(b[0] >> 3, b + (says ? 5 : 1), says ? 6 : 10);
    else if (!says)
      piece(b[1] >> 2, b + 2, 5);
    if ((says || ota == 4) && now && (ota == 4 ? (full ? b[0] >> 2 & 1 : b[1] >> 7) : b[full ? 3 : 4] >> 7) == wait)
      told.push_back(now), wait = !wait, now = now == pieces ? 0 : now + 1;
  }
  void data(uint8_t *b) const { // the piece it is at
    const int number = now == pieces ? 0 : now;
    b[0] = static_cast<uint8_t>(full ? kData | number << (ota == 4 ? 3 : 2) : kData), b[1] = static_cast<uint8_t>(full ? now : number), b[2] = static_cast<uint8_t>(now), b[3] = 7;
  }
};

static void test_answers() { // what RECEIVE says to the radio, over a link that loses packets both ways, made some slots before its time
  const auto good = [](uint8_t kind, size_t n, uint8_t with) { // a frame with so many bytes in it
    crsf::Frame f{0xC8, static_cast<uint8_t>(n + 2), kind};
    for (size_t i = 0; i < n; i++)
      f.push_back(static_cast<uint8_t>(with + 3 * i));
    f.push_back(0);
    for (crsf::Frame g = f; !crsf::for_radio(g); g = f)
      f.back()++;
    return f;
  };
  std::mt19937 rng(4);
  for (const int ota : {3, 4})
  for (const int rate : {50, 100, 250, 333, 500})
    for (const int ratio : {2, 4, 16})
      for (const bool wide : {false, true})
        for (const int lose : {0, 25}) { // % of the packets
          const bool full = is_full(rate);
          TheirRadio radio;
          radio.full = full, radio.ota = ota;
          Answerer a("one", ota);
          a.rate(rate);
          const auto lost = [&] { return static_cast<int>(rng() % 100) < lose; };
          std::vector<crsf::Frame> said;
          const size_t lengths[] = {8, 6, 15, 1, 2, 56, 11, 5}; // (whole frames of 12, 10, 19, 5, 6, 60, 15 and 9: also ones that just fill their pieces)
          std::map<int, std::array<uint8_t, 13>> made;
          struct Heard {
            int at;
            std::array<uint8_t, 13> b;
          };
          std::deque<Heard> on_its_way;
          const int ahead = 3 + static_cast<int>(rng() % 4), late = 2;
          const auto when = [](int k) { return 1000u + static_cast<unsigned>(k) * 100u; };
          radio.pieces = 6, radio.now = 1;
          bool turn = false;
          for (int k = 0; k < 700 * ratio; k++) {
            if (k % 10 == 0 && said.size() < std::size(lengths) && radio.got.size() == said.size())
              said.push_back(good(0x21, lengths[said.size()], static_cast<uint8_t>(k))), a.say(said.back());
            for (; !on_its_way.empty() && on_its_way.front().at + late <= k; on_its_way.pop_front())
              a.heard(when(on_its_way.front().at), on_its_way.front().b.data(), static_cast<uint8_t>(on_its_way.front().at), ratio, wide);
            if (const int n = k + ahead; n % ratio == 0) {
              Packer::Packet p;
              auto &b = made[n];
              a.answer(when(n), n % 80, static_cast<uint8_t>(n), {-61, 93}, b.data(), p);
              uint8_t back[13] = {0}; // as the chip sends it
              std::vector<int> sy;
              for (int i = 0; i < mode_for(rate)->payload_syms; i++)
                sy.push_back(static_cast<int>(p[static_cast<size_t>(1 + i / 4)] >> (8 * (i % 4)) & 255));
              int fixed = 0;
              CHECK(bytes_from_symbols(sy.data(), *mode_for(rate), back, &fixed) && !fixed && std::equal(back, back + (full ? 13 : 8), b.begin()) && a.los()[p[0]] == 2398 + n % 80);
            }
            if (k % ratio == 0) {
              if (made.count(k) && !lost())
                radio.hear(made[k].data());
              continue;
            }
            std::array<uint8_t, 13> b{};
            turn = !turn;
            if (turn && radio.now) {
              radio.data(b.data()); // (version 4 has a place for the bit here, and leaves it 0 but for MAVLink: it says nothing)
            }
            else if (full)
              b[0] = static_cast<uint8_t>(radio.bit << 2);
            else
              b[6] = static_cast<uint8_t>((ota == 4 || !wide || ratio < 8 || ((k & 7) + (k >> 3 & 1)) % 8 == 7 ? radio.bit : rng() & 1) << 6); // (elsewhere it is a switch's)
            if (!lost())
              on_its_way.push_back({k, b});
          }
          CHECK(radio.link.dbm1 == -61 && radio.link.dbm2 == -61 && radio.link.quality == 93 && radio.link.fits && radio.link.snr == 12);
          CHECK((radio.told == std::vector<int>{1, 2, 3, 4, 5, 6}));
          bool same = radio.got.size() == std::size(lengths);
          for (size_t i = 0; same && i < said.size(); i++)
            same = std::equal(said[i].begin() + 1, said[i].end(), radio.got[i].begin() + 1, radio.got[i].end());
          CHECK(same && !radio.bad);
          if (!same || radio.bad || radio.told.size() != 6)
            std::printf("  version %d at %d Hz 1:%d wide %d losing %d %%: %zu frames, %d bad, %zu pieces confirmed\n", ota, rate, ratio, wide, lose, radio.got.size(), radio.bad, radio.told.size());
        }
  // The radio is switched off and on in the middle of a frame: it goes on with the next number 1
  Teller t;
  t.give(good(0x21, 20, 1));
  uint8_t b[10];
  CHECK(!t.wants(5)); // (how the bit is it does not know yet)
  t.heard(1, false);
  CHECK(t.wants(5) && t.say(5, b, 5) == 1 && !t.wants(6)); // (not again before it is known that it has not come)
  t.heard(7, true);
  CHECK(t.wants(8) && t.say(8, b, 5) == 2);
  int number = 2;
  uint64_t at = 9;
  for (int i = 0; i < 30 && number != 1; i++, at += 2)
    t.heard(at, true), number = t.say(at + 1, b, 5);
  CHECK(number == 1);
  // As loud as can be, or not to be heard: never a level that turns the radio's power down, nor one that is none
  Answerer a("one");
  a.rate(250);
  Packer::Packet p;
  uint8_t y[13];
  crsf::Both l;
  a.answer(1, 0, 0, {3, 120}, y, p);
  CHECK(link_of(y, false, l) && l.dbm1 == -10 && l.quality == 100);
  a.answer(2, 0, 0, {-150, 1}, y, p);
  CHECK(link_of(y, false, l) && l.dbm1 == -127 && l.snr == -20);
}

static void test_said() { // the page's words for it
  using R = app::RadioClient;
  R::Flight f;
  CHECK(R::battery(f, 1000).text.empty() && R::mode(f, 1000).text.empty() && R::satellites(f, 1000).text.empty());
  f.volts = 16.4, f.mah = 1250, f.battery_at = 1000, f.mode = "STABILIZE", f.mode_at = 1000, f.satellites = 130, f.gps_at = 1030;
  CHECK(R::battery(f, 1019).text == "16.4V 1250mAh" && R::battery(f, 1019).news && !R::battery(f, 1021).news && !R::battery(f, 1021).text.empty() && R::battery(f, 1061).text.empty());
  CHECK(R::mode(f, 1031).text == "STABILI" && !R::mode(f, 1031).news && R::satellites(f, 1031).text == "99 sat" && R::satellites(f, 1031).news); // (each for itself)
  CHECK(R::mode(f, 1061).text.empty() && R::satellites(f, 1061).text == "99 sat");
  f.gps_at = -1e9, f.volts = 100.8, f.mah = 22000;
  CHECK(R::mode(f, 1001).text == "STABILIZE" && R::battery(f, 1001).text == "100.8V 22.0Ah");
}

static void test_ports() {
  int far = -1, near = -1;
  char name[128];
  CHECK(::openpty(&far, &near, name, nullptr, nullptr) == 0);
  ::fcntl(far, F_SETFL, O_NONBLOCK);
  Ports ports("", name);
  ports.poll();
  CHECK(ports.status() == "ports none 0 off 0 none");
  ports.uart(true, 420000), ports.poll();
  CHECK(ports.status() == "ports none 0 ready 0 none");
  const auto f = crsf::channels_frame(crsf::at_rest());
  uint8_t b[4096];
  ports.send(f);
  CHECK(::read(far, b, sizeof b) == 26 && std::memcmp(b, f.data(), 26) == 0); // raw: 0x0A, 0x11, 0x13 go through as they are
  crsf::Channels c;
  CHECK(!ports.newest(Ports::Uart, 0.5, c));
  CHECK(::write(far, f.data(), f.size()) == 26);
  ports.poll();
  CHECK(ports.newest(Ports::Uart, 0.5, c) && c == crsf::at_rest() && !ports.newest(Ports::Usb, 0.5, c));
  CHECK(::read(far, b, sizeof b) < 0); // no echo
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  CHECK(!ports.newest(Ports::Uart, 0.05, c));
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  ::close(near), ::close(far); // unplugged: no crash, and it says so
  ports.poll(), ports.poll(); // (nothing has been sent: that alone must be enough)
  CHECK(ports.status() == "ports none 0 failed 0 none");
}

static void test_top() { // the top connector's 5 V: only when it is wanted and the UART is on, and as it was after that
  const std::string f = "/tmp/elrs-pocket-top-" + std::to_string(::getpid());
  const auto put = [&](const char *v) { std::ofstream(f) << v; };
  const auto is = [&] { std::string v; std::ifstream(f) >> v; return v; };
  const auto now = [](Ports &p) { return p.supply(), p.status(); };
  const auto later = [&](Ports &p) { return std::this_thread::sleep_for(std::chrono::milliseconds(1050)), now(p); };
  put("0");
  {
    Ports ports("", "", f);
    ports.uart(true, 420000);
    CHECK(now(ports) == "ports none 0 failed 0 off" && is() == "0");
    ports.header(true);
    CHECK(is() == "0"); // (who gives the orders does not wait for it)
    CHECK(now(ports) == "ports none 0 failed 0 on" && is() == "1");
    ports.uart(false, 420000);
    CHECK(now(ports) == "ports none 0 off 0 off" && is() == "0");
    ports.uart(true, 115200);
    CHECK(now(ports) == "ports none 0 failed 0 on" && is() == "1");
    ports.header(false);
    CHECK(now(ports) == "ports none 0 failed 0 off" && is() == "0");
    ports.header(true), now(ports);
    put("0"); // somebody else: it is told, and stays so, whatever is ordered again
    CHECK(later(ports) == "ports none 0 failed 0 failed");
    ports.uart(true, 420000), ports.header(true);
    CHECK(now(ports) == "ports none 0 failed 0 failed" && is() == "0");
    ports.header(false), now(ports), ports.header(true);
    CHECK(now(ports) == "ports none 0 failed 0 on" && is() == "1");
    if (::getuid() != 0) { // it does not go off: that is told, and tried again
      ::chmod(f.c_str(), 0444), ports.header(false);
      CHECK(now(ports) == "ports none 0 failed 0 failed");
      ports.uart(true, 420000), ports.header(false);
      CHECK(now(ports) == "ports none 0 failed 0 failed" && is() == "1");
      ::chmod(f.c_str(), 0644);
      CHECK(later(ports) == "ports none 0 failed 0 off" && is() == "0");
    }
    ports.header(true), now(ports), ports.end();
    CHECK(is() == "0");
    ports.header(false), ports.supply(), ports.header(true), ports.supply();
    CHECK(is() == "0"); // (over is over)
  }
  put("255"); // somebody else's: it stays
  {
    Ports ports("", "", f);
    CHECK(now(ports) == "ports none 0 off 0 on");
    ports.uart(true, 420000), ports.header(true);
    CHECK(now(ports) == "ports none 0 failed 0 on" && is() == "255");
    ports.header(false);
    CHECK(now(ports) == "ports none 0 failed 0 on" && is() == "255");
    ports.end();
    CHECK(is() == "255");
  }
  ::unlink(f.c_str());
  Ports none("", "", f + "/none");
  none.uart(true, 420000), none.header(true);
  CHECK(now(none) == "ports none 0 failed 0 failed");
  // What the page makes of it: 5 V that are there are never left out
  const std::string say = f + ".sh";
  for (const auto &[line, wanted, not_wanted] : std::vector<std::tuple<std::string, std::string, std::string>>{
           {"", " TOP", ""}, {"ports idle 1 ready 0 on", " TOP", " TOP"}, {"ports idle 1 ready 0 off", " TOP", ""}, {"ports idle 1 ready 0 failed", " no TOP", " TOP"}, {"ports idle 1 ready 0 none", " no TOP", ""}, {"ports idle 1 ready 0", " no TOP", ""}}) {
    std::ofstream(say) << "#!/bin/sh\necho '" << line << "'\nread -r l\n";
    ::chmod(say.c_str(), 0755);
    app::RadioClient r;
    r.start(say);
    for (int i = 0; i < 40 && r.usb != "idle"; i++, ::usleep(5000))
      r.update();
    CHECK((r.usb == "idle") == !line.empty() && r.usb_in == !line.empty());
    CHECK(r.top_words(true) == wanted && r.top_words(false) == not_wanted);
    r.stop();
    CHECK(r.top.empty() && r.top_words(false) == std::string() && r.top_words(true) == std::string(" no TOP"));
  }
  ::unlink(say.c_str());
}

// The radio's service: a socket. Nobody reads while the chip is being switched: no order gets lost then, and old sticks do not pile up
static void test_service() {
  const std::string f = "/tmp/elrs-pocket-test-service-" + std::to_string(::getpid());
  app::RadioClient r;
  r.start(f);
  CHECK(!r.running() && r.state == "off" && r.error.find("does not run") != std::string::npos);
  sockaddr_un a{};
  a.sun_family = AF_UNIX;
  std::strcpy(a.sun_path, f.c_str());
  const int s = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  CHECK(::bind(s, reinterpret_cast<const sockaddr *>(&a), sizeof a) == 0 && ::listen(s, 4) == 0);
  if (::getuid() != 0) {
    ::chmod(f.c_str(), 0);
    r.start(f);
    CHECK(!r.running() && r.error.find("plugdev") != std::string::npos);
    ::chmod(f.c_str(), 0600);
  }
  r.start(f);
  CHECK(r.running() && r.error.empty() && r.state == "starting");
  const int c = ::accept4(s, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
  r.tell("phrase one");
  for (int i = 0; i < 20000; i++) // (more than any socket holds)
    r.tell("keys " + std::to_string(i) + " 512 0 512 0"), r.update();
  r.tell("mode tx"), r.tell("rate 50");
  std::string got;
  const auto take = [&] {
    for (int i = 0; i < 50; i++) {
      char b[4096];
      for (ssize_t n; (n = ::read(c, b, sizeof b)) > 0;)
        got.append(b, static_cast<size_t>(n));
      r.update();
    }
  };
  const auto ends = [&](const std::string &e) { return got.size() > e.size() && got.compare(got.size() - e.size(), e.size(), e) == 0; };
  take();
  CHECK(got.rfind("phrase one\nkeys 0 ", 0) == 0 && got.find("keys 19999 ") == std::string::npos && ends(" 512 0 512 0\nmode tx\nrate 50\n"));
  r.tell("keys 7 512 0 512 0"), take();
  CHECK(ends("\nrate 50\nkeys 7 512 0 512 0\n"));
  const std::string big = "phrase " + std::string(700000, 'x'); // (goes in pieces)
  got.clear(), r.tell(big), r.tell("mode off");
  for (int i = 0; i < 100 && !ends("\nmode off\n"); i++)
    take();
  CHECK(got == big + "\nmode off\n");
  CHECK(::write(c, "state searching\n", 16) == 16);
  r.update();
  CHECK(r.state == "searching" && r.error.empty());
  ::close(c), r.update();
  CHECK(!r.running() && r.state == "off" && r.error == "the radio program ended");
  ::close(s), ::unlink(f.c_str());
}

static void test_keys() {
  const std::string fifo = "/tmp/elrs-pocket-test-" + std::to_string(::getpid());
  app::Input in;
  CHECK(in.open("", fifo).empty());
  const int w = ::open(fifo.c_str(), O_WRONLY);
  app::KeySticks k;
  const auto run = [&](const std::string &keys, double secs) {
    CHECK(::write(w, keys.data(), keys.size()) == static_cast<ssize_t>(keys.size()));
    for (const auto &p : in.poll())
      k.press(p);
    for (double t = 0; t < secs - 1e-9; t += 0.01)
      k.step(in, 0.01);
    return k.line();
  };
  CHECK(run("", 0.1) == "keys 512 512 0 512 0");
  CHECK(run("+enter\n", 0.8) == "keys 512 512 0 512 0"); // too short
  run("-enter\n", 0.1);
  run("+w\n", 1), run("-w\n", 0.01);
  CHECK(k.line() == "keys 512 512 307 512 0"); // the throttle stays
  run("+enter\n", 2);
  CHECK(!k.armed()); // not with the throttle up
  run("-enter +s\n", 2), run("-s\n", 0.01), run("+enter\n", 1.1);
  CHECK(k.armed());
  CHECK(run("-enter +l\n", 0.3) == "keys 768 512 0 512 1");
  CHECK(run("+shift +i\n", 0.3) == "keys 1023 1023 0 512 1");
  CHECK(run("-l -i -shift 3\n", 0.3) == "keys 512 512 0 512 5");
  run("+w\n", 1);
  CHECK(run("+space\n", 0.01) == "keys 512 512 0 512 4"); // off, whatever else is held
  ::close(w);
}

static void test_ear() { // what is heard, and that nothing is said twice, or that is not known
  using app::Sound;
  using List = std::vector<Sound>;
  app::Ear e;
  app::Ear::Now n;
  const auto for_s = [&](double s) { // all that is said meanwhile
    List l;
    for (int i = 0; i < static_cast<int>(std::lround(100 * s)); i++)
      for (const Sound x : e.step(n, 0.01))
        l.push_back(x);
    return l;
  };
  n.state = "searching";
  CHECK(for_s(5).empty());
  n.state = "locked"; // (the quality is 0 at first)
  CHECK(for_s(1) == List{Sound::Connected});
  n.quality = 100, n.sticks = true;
  CHECK(for_s(3).empty()); // (disarmed: that is as expected)
  n.aux1 = true;
  CHECK(for_s(1) == List{Sound::Armed});
  n.aux1 = false;
  CHECK(for_s(1) == List{Sound::Disarmed});
  n.aux1 = true, for_s(1);
  n.quality = 65;
  CHECK((for_s(25) == List{Sound::Low, Sound::Low, Sound::Low}));
  n.quality = 40;
  CHECK((for_s(9) == List{Sound::Critical, Sound::Critical}));
  n.state = "searching", n.sticks = false; // lost while armed: that it is disarmed nobody knows
  CHECK(for_s(5) == List{Sound::Lost});
  n.state = "locked", n.quality = 100;
  CHECK(for_s(1) == List{Sound::Recovered});
  n.sticks = true;
  CHECK(for_s(1) == List{Sound::Armed});
  n.state = "searching", n.sticks = false, for_s(3), n.state = "locked", n.sticks = true, n.aux1 = false; // back, and disarmed meanwhile
  CHECK((for_s(1) == List{Sound::Recovered, Sound::Disarmed}));
  n.state = "searching", n.sticks = false, for_s(3), n.state = "locked", n.sticks = true;
  CHECK(for_s(1) == List{Sound::Recovered});
  n.aux1 = true, for_s(1);
  n.rx = false, n.state = "off", n.sticks = false, n.aux1 = false; // the other page
  CHECK(for_s(1).empty());
  n.state = "starting";
  CHECK(for_s(3).empty());
  n.state = "waiting";
  CHECK(for_s(0.3).empty() && for_s(8) == List{Sound::NoSticks});
  n.sticks = n.aux1 = true; // they come, with AUX1 on
  CHECK(for_s(8) == List{Sound::Switch});
  n.aux1 = false, for_s(0.1), n.sticks = false;
  CHECK(for_s(8) == List{Sound::NoSticks});
  n.state = "starting", for_s(1), n.state = "waiting", n.sticks = n.aux1 = true;
  CHECK(for_s(8) == List{Sound::Switch});
  n.aux1 = false;
  n.state = "sending", n.sticks = true, n.quality = 0;
  CHECK(for_s(5) == List{Sound::Begin});
  n.state = "waiting", n.sticks = false; // the sticks stay away
  CHECK(for_s(5) == List{Sound::NoSticks});
  n.state = "sending", n.sticks = true, for_s(1), n.state = "waiting", n.sticks = false; // AUX1 went on while the chip started: the channels come right after
  CHECK(for_s(0.05).empty());
  n.sticks = n.aux1 = true;
  CHECK(for_s(5) == List{Sound::Switch});
  n.state = "sending", n.sticks = true, n.aux1 = true;
  CHECK((for_s(1) == List{Sound::Begin, Sound::Armed}));
  n.aux1 = false;
  CHECK(for_s(0.2) == List{Sound::Disarmed});
  n.hears = true, n.quality = 100; // the receiver answers, goes, and comes again
  CHECK(for_s(3) == List{Sound::Connected});
  n.quality = 60;
  CHECK((for_s(15) == List{Sound::Low, Sound::Low}));
  n.hears = false, n.quality = 0;
  CHECK(for_s(9) == List{Sound::Lost});
  n.hears = true, n.quality = 100;
  CHECK(for_s(3) == List{Sound::Recovered});
  n.state = "off", n.hears = false;
  CHECK(for_s(2) == List{Sound::End});
  n.state = "sending", for_s(1), n.hears = true;
  CHECK(for_s(3) == List{Sound::Connected}); // (another time on the air)
  n.state = "off", n.hears = false, for_s(2);
  n.state = "sending", for_s(1);
  n.state = "off", n.error = true;
  CHECK(for_s(5) == List{Sound::Error});
  std::vector<std::vector<short>> all;
  const std::string words = std::string(SOURCE_DIR) + "/third_party/edgetx-sounds/";
  for (int k = 0; k <= static_cast<int>(Sound::NoSticks); k++) {
    const Sound x = static_cast<Sound>(k);
    const auto w = app::tones(x);
    CHECK(w.size() > 24000 / 10 && 2 * w.size() < 65536 && w.front() == 0 && w.back() == 0); // (in one pipe)
    CHECK(x == Sound::Recovered || std::find(all.begin(), all.end(), w) == all.end());      // (no two alike)
    all.push_back(w);
    CHECK(app::word(x).empty() == (x == Sound::Begin || x == Sound::End || x == Sound::NoSticks) && (app::word(x).empty() || ::access((words + app::word(x)).c_str(), R_OK) == 0));
  }
}

// The app on a radio program that only writes down what it is told: the rate, its key, its setting, and that nothing is sent by itself
static void test_app() {
  const std::string d = "/tmp/elrs-pocket-test-app-" + std::to_string(::getpid()), told = d + "/told", set = d + "/.config/elrs-pocket/settings";
  const auto script = [](const std::string &f, const std::string &what) { std::ofstream(f) << "#!/bin/sh\n" + what, ::chmod(f.c_str(), 0755); };
  const auto text = [](const std::string &f) { std::ostringstream o; return o << std::ifstream(f).rdbuf(), o.str(); };
  std::filesystem::create_directories(d + "/.config/elrs-pocket");
  script(d + "/pw-play", "case $1 in --raw) wc -c ;; *) echo \"$1\" ;; esac >> " + d + "/heard\n");
  script(d + "/radio", "while read -r l; do echo \"$l\" >> " + told + "; case \"$l\" in 'mode tx') echo 'state sending' ;; mode*) echo 'state off' ;; esac; done\n");
  ::setenv("HOME", d.c_str(), 1), ::setenv("PATH", (d + ":" + std::getenv("PATH")).c_str(), 1);
  const auto wait = [&](app::App &a, app::Input &in, const std::string &until) { // for that to be told, at the end
    for (int i = 0; i < 300; i++, ::usleep(5000)) {
      a.step(in, 0.005);
      if (const std::string t = text(told); t.size() >= until.size() && t.compare(t.size() - until.size(), until.size(), until) == 0)
        return true;
    }
    return false;
  };
  app::Canvas c(app::kScreenW, app::kScreenH);
  const auto key = [&](app::App &a, int code) { a.key({code, 0, false}, c); };
  { // The radio's service is not there: that is said, on both pages, and Enter tries again
    std::ofstream(set) << "phrase one\nsource usb\nuart 0\nsound 0\n";
    app::App a(d + "/no-socket", d, "");
    app::Input in;
    a.begin(), a.step(in, 0.005);
    CHECK(a.trouble().find("does not run") != std::string::npos);
    key(a, KEY_TAB), a.step(in, 0.005);
    CHECK(a.trouble().find("does not run") != std::string::npos);
    script(d + "/no-socket", "echo 'state off'; while read -r l; do :; done\n");
    key(a, KEY_ENTER), a.step(in, 0.005);
    CHECK(a.trouble().empty());
    ::unlink((d + "/no-socket").c_str());
  }
  // Settings from before there were rates, and one that is none
  for (const char *more : {"", "rate 200\ntop 1\n"}) {
    std::ofstream(set) << "phrase one\nsource usb\nuart 0\nbaud 115200\nstages 4\n" << more;
    app::Settings s;
    s.load();
    CHECK(s.sound && s.rate == 50 && s.stages == 4 && s.source == "usb" && s.phrase == "one" && !s.uart && !s.top);
  }
  {
    app::App a(d + "/radio", d, d);
    app::Input in;
    a.begin();
    CHECK(wait(a, in, "phrase one\nmodels none\nversion 3\nuart off\ntop off\nsource usb\nstages 4\nrate 50\nanswers on\nanswer off\nmode rx\n"));
    key(a, KEY_R), key(a, KEY_V); // (nothing to choose while receiving)
    // To answer the radio is to send: it is off at first, it is kept, and with it there is a power to choose. Each is a new start
    CHECK(!app::Settings{}.answer);
    // The top connector gets its 5 V when that key is pressed twice, not once; and with it the UART is on
    const std::string rest = "source usb\nstages 4\nrate 50\nanswers on\nanswer off\n";
    CHECK(!app::Settings{}.top);
    const auto pass = [&](double s) { // so long, for the app
      for (int i = 0; i < 20; i++, ::usleep(5000))
        a.step(in, s / 20);
    };
    const auto ons = [&] { // how often the 5 V were ordered
      int n = 0;
      const std::string t = text(told);
      for (size_t at = 0; (at = t.find("top on\n", at)) != std::string::npos; at++)
        n++;
      return n;
    };
    key(a, KEY_E), a.step(in, 0.1), key(a, KEY_E), pass(4); // (nearly at once: nobody can have read what it says)
    key(a, KEY_E), pass(1), key(a, KEY_M), key(a, KEY_M), key(a, KEY_E), pass(4); // (another key between them)
    key(a, KEY_E), pass(1); // (too late: that is a first time again)
    CHECK(ons() == 0);
    key(a, KEY_E);
    CHECK(wait(a, in, "uart 115200\ntop on\n" + rest) && ons() == 1);
    app::Settings top;
    top.load();
    CHECK(top.top && top.uart);
    key(a, KEY_E), pass(1), key(a, KEY_E), pass(1); // off at once, and on again only as before
    CHECK(wait(a, in, "uart 115200\ntop off\n" + rest) && ons() == 1);
    key(a, KEY_E), key(a, KEY_U), pass(1); // with the UART off it is off, and the UART's keys do not bring it back
    CHECK(wait(a, in, "uart off\ntop off\n" + rest));
    const int before_u = ons();
    top = {}, top.load();
    CHECK(!top.top && !top.uart);
    key(a, KEY_U);
    CHECK(wait(a, in, "uart 115200\ntop off\n" + rest));
    key(a, KEY_U);
    CHECK(wait(a, in, "uart off\ntop off\n" + rest) && ons() == before_u);
    // Another version of ExpressLRS: kept, and a new start
    CHECK(app::Settings{}.version == 3);
    key(a, KEY_X);
    CHECK(wait(a, in, "version 4\nuart off\ntop off\n" + rest + "mode rx\n"));
    top = {}, top.load();
    CHECK(top.version == 4);
    key(a, KEY_X);
    CHECK(wait(a, in, "version 3\nuart off\ntop off\n" + rest + "mode rx\n"));
    key(a, KEY_T);
    CHECK(wait(a, in, "stages 4\nrate 50\nanswers on\nanswer on\nmode rx\n"));
    key(a, KEY_V);
    CHECK(wait(a, in, "stages 8\nrate 50\nanswers on\nanswer on\nmode rx\n"));
    app::Settings on;
    on.load();
    CHECK(on.answer && on.stages == 8);
    key(a, KEY_V), key(a, KEY_V), key(a, KEY_V), key(a, KEY_T);
    CHECK(wait(a, in, "stages 4\nrate 50\nanswers on\nanswer off\nmode rx\n"));
    on = {}, on.load();
    CHECK(!on.answer);
    key(a, KEY_TAB);
    CHECK(wait(a, in, "mode rx\nmode off\n"));
    for (const int rate : {100, 150, 250, 333, 500, 50, 100, 150, 250}) {
      key(a, KEY_R);
      CHECK(wait(a, in, "rate " + std::to_string(rate) + "\nanswers on\nanswer off\n"));
      app::Settings s;
      s.load();
      CHECK(s.rate == rate);
    }
    key(a, KEY_T);
    CHECK(wait(a, in, "answers off\nanswer off\n"));
    app::Settings kept;
    kept.load();
    CHECK(!kept.answers);
    key(a, KEY_T);
    CHECK(wait(a, in, "answers on\nanswer off\n"));
    a.draw(c);
    key(a, KEY_ENTER);
    CHECK(wait(a, in, "mode tx\n"));
    for (int i = 0; i < 40; i++, ::usleep(5000)) // (until it has read "sending")
      a.step(in, 0.005);
    a.draw(c);
    key(a, KEY_R), key(a, KEY_V), key(a, KEY_O), key(a, KEY_T), key(a, KEY_X), key(a, KEY_E), a.step(in, 0.5), key(a, KEY_E); // not while it sends
    const auto heard = [&](app::App &x, double s) { // sounds played by then
      for (int i = 0; i < s * 200; i++, ::usleep(5000))
        x.step(in, 0.005);
      const std::string t = text(d + "/heard");
      return std::count(t.begin(), t.end(), '\n');
    };
    CHECK(heard(a, 0.3) == 1 && std::atoi(text(d + "/heard").c_str()) == static_cast<int>(2 * app::tones(app::Sound::Begin).size()));
    key(a, KEY_M); // (this one is there while it sends)
    const long before = heard(a, 0.2);
    app::Settings s;
    s.load();
    CHECK(s.sound); // (not written while it sends: the card can take longer than the sticks may stay away)
    key(a, KEY_ESC);
    CHECK(wait(a, in, "mode tx\nmode off\n"));
    CHECK(heard(a, 0.3) == before); // off: the end is not heard
    s.load();
    CHECK(s.rate == 250 && s.stages == 4 && s.source == "usb" && !s.sound && s.answers);
    app::Speaker one(std::string(SOURCE_DIR) + "/third_party/edgetx-sounds"), none(d); // a word, and without its file the tones
    for (app::Speaker *x : {&one, &none}) {
      x->play(app::Sound::Armed);
      for (int i = 0; i < 40; i++, ::usleep(5000))
        x->step(0.005);
    }
    const auto names = [&] {
      std::string all, t = text(d + "/heard");
      for (size_t nl; (nl = t.find('\n')) != std::string::npos; t.erase(0, nl + 1))
        all += t.substr(0, nl).substr(t.substr(0, nl).rfind('/') + 1) + " ";
      return all;
    };
    CHECK(text(d + "/heard").find("edgetx-sounds/armed.wav\n" + std::to_string(2 * app::tones(app::Sound::Armed).size()) + "\n") != std::string::npos);
    // While a long one plays: only the last word about each thing is still said after it; and about arming at once when it is the weak link's
    script(d + "/pw-play", "echo \"$1\" >> " + d + "/heard\nexec sleep 0.3\n");
    for (const auto &[first, then] : std::vector<std::pair<app::Sound, std::string>>{{app::Sound::Connected, "telemco.wav armed.wav telemko.wav "}, {app::Sound::Critical, "rssi_red.wav armed.wav telemko.wav "}}) {
      std::ofstream(d + "/heard").close();
      app::Speaker x(std::string(SOURCE_DIR) + "/third_party/edgetx-sounds");
      const auto run = [&](double s) {
        for (int i = 0; i < s * 200; i++, ::usleep(5000))
          x.step(0.005);
      };
      x.play(first), run(0.1);
      for (const app::Sound y : {app::Sound::Armed, app::Sound::Lost, app::Sound::Recovered, app::Sound::Disarmed, app::Sound::Lost, app::Sound::Armed})
        x.play(y);
      run(0.1);
      CHECK((names() == (first == app::Sound::Critical ? "rssi_red.wav armed.wav " : "telemco.wav "))); // (cut short; or not)
      run(1);
      CHECK(names() == then);
    }
    { // more than wait: what is about arming stays
      std::ofstream(d + "/heard").close();
      app::Speaker x(std::string(SOURCE_DIR) + "/third_party/edgetx-sounds");
      for (const app::Sound y : {app::Sound::Connected, app::Sound::Armed, app::Sound::Low, app::Sound::Error, app::Sound::Switch})
        x.play(y);
      for (int i = 0; i < 240; i++, ::usleep(5000))
        x.step(0.005);
      CHECK(names() == "armed.wav warnng.wav swalert.wav ");
      x.play(app::Sound::Lost), x.step(0.005), x.play(app::Sound::Low), ::usleep(50000), x.quiet(), ::usleep(20000), x.step(0.005); // at once, and what waited too
      CHECK(!x.playing());
    }
    // A file the player cannot read: the tones. Not when it was cut short
    script(d + "/pw-play", "echo \"$1\" >> " + d + "/heard\ntrap 'exit 1' TERM\n[ $1 = --raw ] || { sleep 0.1 & wait; exit 1; }\n");
    for (const bool cut : {false, true}) {
      std::ofstream(d + "/heard").close();
      app::Speaker x(std::string(SOURCE_DIR) + "/third_party/edgetx-sounds");
      x.play(app::Sound::Critical);
      for (int i = 0; i < 80; i++, ::usleep(5000)) {
        if (cut && i == 10)
          x.quiet();
        x.step(0.005);
      }
      CHECK(names() == (cut ? "rssi_red.wav " : "rssi_red.wav --raw "));
    }
    // Nor when something newer about the same waits, or it was cut short for that
    for (const app::Sound first : {app::Sound::Disarmed, app::Sound::Critical}) {
      std::ofstream(d + "/heard").close();
      app::Speaker x(std::string(SOURCE_DIR) + "/third_party/edgetx-sounds");
      x.play(first);
      for (int i = 0; i < 100; i++, ::usleep(5000)) {
        if (i == 10)
          x.play(app::Sound::Armed);
        x.step(0.005);
      }
      CHECK(names() == app::word(first) + " armed.wav --raw ");
    }
    const std::string path = std::getenv("PATH");
    ::unlink((d + "/pw-play").c_str()), ::setenv("PATH", d.c_str(), 1);
    app::Speaker x(d);
    for (int i = 0; i < 20; i++, ::usleep(5000))
      x.play(app::Sound::Armed), x.step(0.005);
    CHECK(x.none() && !x.playing());
    ::setenv("PATH", path.c_str(), 1);
  }
  std::filesystem::remove_all(d);
}

static std::string text_of(const std::string &f) { std::ostringstream o; return o << std::ifstream(f, std::ios::binary).rdbuf(), o.str(); }

// The app with a radio program that says what this test wants: what is heard of it
static void test_heard() {
  const std::string d = "/tmp/elrs-pocket-test-heard-" + std::to_string(::getpid()), set = d + "/.config/elrs-pocket/settings", say = d + "/say", path = std::getenv("PATH");
  const auto script = [](const std::string &f, const std::string &what) { std::ofstream(f) << "#!/bin/sh\n" + what, ::chmod(f.c_str(), 0755); };
  std::filesystem::create_directories(d + "/.config/elrs-pocket");
  script(d + "/pw-play", "echo \"${1##*/}\" >> " + d + "/heard\n");
  script(d + "/radio", "cat " + say + " &\nwhile read -r l; do echo \"$l\" >> " + d + "/told; done\nkill $!\ngrep sound " + set + " > " + d + "/then\n");
  CHECK(::mkfifo(say.c_str(), 0600) == 0);
  const int w = ::open(say.c_str(), O_RDWR | O_CLOEXEC);
  ::setenv("HOME", d.c_str(), 1), ::setenv("PATH", (d + ":" + path).c_str(), 1);
  std::ofstream(set) << "phrase one\nsource usb\nuart 0\nsound 1\n";
  std::ofstream(d + "/heard").close();
  app::Canvas c(app::kScreenW, app::kScreenH);
  app::Input in;
  auto a = std::make_unique<app::App>(d + "/radio", d, std::string(SOURCE_DIR) + "/third_party/edgetx-sounds");
  const auto key = [&](int code, char ch = 0) { a->key({code, ch, false}, c); };
  // The radio says that, again and again for so long if it is about channels: what is heard meanwhile ("--raw": tones)
  const auto heard = [&](const std::string &l, double s, double fast = 1) {
    const auto from = std::filesystem::file_size(d + "/heard");
    const std::string line = l + "\n";
    for (int i = 0; i < s * 200; i++, ::usleep(5000)) {
      if (!i || (l.rfind("ch", 0) == 0 && i % 8 == 0))
        CHECK(::write(w, line.data(), line.size()) == static_cast<ssize_t>(line.size()));
      a->step(in, 0.005 * fast);
    }
    std::ifstream f(d + "/heard");
    f.seekg(static_cast<long>(from));
    std::string all, t;
    while (std::getline(f, t))
      all += t + " ";
    return all;
  };
  const std::string low = "ch 992 992 172 992 191 1792 1792 191 191 191 191 191", high = "ch 992 992 172 992 1792 191 191 191 191 191 191 191";
  a->begin();
  CHECK(heard("state searching", 0.2).empty());
  CHECK(heard("state locked", 0.2) == "telemco.wav " && heard(low, 0.2).empty() && heard(high, 0.2) == "armed.wav " && heard(low, 0.2) == "disarm.wav ");
  CHECK(heard("link 250 40 1 1 0 0 0 -90 0 0", 1.4, 5) == "rssi_red.wav " && heard("link 250 100 1 1 0 0 0 -60 0 0", 0.2).empty());
  CHECK(heard("state searching", 0.2) == "telemko.wav " && heard("state locked", 0.2) == "telemok.wav ");
  { // it answers: only as long as answers go out
    app::RadioClient x;
    const std::string f = d + "/says";
    script(f, "cat " + f + ".txt; cat > /dev/null\n");
    const auto after = [&](const std::string &l) {
      std::ofstream(f + ".txt") << l;
      x.stop(), x.answering = {}, x.start(f);
      for (int i = 0; i < 40; i++, ::usleep(5000))
        x.update();
      return x.answering.why ? std::string(x.answering.why) : x.answering.on ? "on" : "off";
    };
    CHECK(after("state locked\nlink 250 100 9 9 64 0 0 -60 0 0\nanswering 0 0 40\n") == "off");
    CHECK(after("state locked\nlink 250 100 9 9 64 0 0 -60 0 0\nanswering 0 0 40\nanswering 4 0 40\n") == "on");
    CHECK(after("state locked\nlink 250 100 9 9 64 0 0 -60 0 0\nanswering 4 0 40\nanswering 4 0 40\n") == "off");
    CHECK(after("state locked\nanswering 4 0 40\nanswering hot\n") == "chip too hot" && after("state locked\nanswering failed\nstate searching\n") == "off");
    CHECK(after("state locked\nlink 250 100 9 9 64 0 0 -60 0 0\nanswering 4 0 40\nanswering hot\nanswering 5 0 80\n") == "on"); // it has cooled down
  }
  if (const char *png = std::getenv("SHOT_ANSWERS")) { // (a picture of the page)
    key(KEY_T), heard("state searching", 0.1), a->draw(c), c.save_png(std::string(png) + "-1.png");
    heard("state locked\nlink 250 100 2871 2874 64 0 14 -52 0 0\nanswering 1 0 40\nanswering 5 0 41", 0.1), heard(low, 0.5), a->draw(c), c.save_png(std::string(png) + "-2.png");
    return;
  }
  // Another phrase: the old link is not lost, and the next one is new
  key(KEY_P), key(KEY_T, 't'), key(KEY_ENTER);
  CHECK(heard(low, 0.1).empty() && heard("state searching", 0.2).empty() && heard("state locked", 0.2) == "telemco.wav ");
  key(KEY_P), key(KEY_T, 't'), key(KEY_ENTER); // (the same when all of it comes at once: held up meanwhile)
  CHECK(heard("state searching\nstate locked", 0.2) == "telemco.wav " && heard("state searching", 0.2) == "telemko.wav ");
  // The radio changes to another model: as if the link were lost, nothing of its sticks to see; A accepts it, and A again no more. The radio program is told at once
  const auto kept = [] { app::Settings s; return s.load(), s.models; };
  const auto told = [&](const std::string &end) { // the last lines
    std::string t;
    for (int i = 0; i < 100; i++, ::usleep(5000))
      if (t = text_of(d + "/told"); t.size() >= end.size() && t.compare(t.size() - end.size(), end.size(), end) == 0)
        return true;
    return false;
  };
  CHECK(heard("model none\nstate locked", 0.2) == "telemok.wav " && heard(high, 0.8) == "armed.wav ");
  key(KEY_T); // (armed: it does not begin anew now)
  CHECK(([] { app::Settings s; return s.load(), !s.answer; })());
  key(KEY_A); // (Model Match is off: nothing to accept)
  CHECK(!kept());
  CHECK(heard("model 5\nstate other", 0.2) == "telemko.wav ");
  key(KEY_A); // (too soon: who presses it now has seen something else)
  CHECK(!kept() && heard("link 250 100 1 1 0 0 0 -60 0 0", 0.7).empty());
  if (const char *png = std::getenv("SHOT_OTHER"))
    CHECK((a->draw(c), c.save_png(png)));
  key(KEY_A);
  CHECK(kept() == 1 << 5 && told("\nmodels 5\n") && heard("state locked", 0.2) == "telemok.wav "); // (what was armed is the last model's: not said again)
  CHECK(heard(high, 0.2) == "armed.wav " && heard(low, 0.5) == "disarm.wav ");
  if (const char *png = std::getenv("SHOT_ACCEPTED"))
    CHECK((a->draw(c), c.save_png(png)));
  CHECK(heard("model 7", 0.05).empty()); // meant for 5, but the radio has just changed (7 had been accepted, say)
  key(KEY_A);
  CHECK(kept() == 1 << 5);
  CHECK(heard("model 62\nstate other", 0.8) == "telemko.wav ");
  key(KEY_A);
  CHECK(kept() == (uint64_t{1} << 62 | 1 << 5) && told("\nmodels 5 62\n"));
  key(KEY_A);
  CHECK(told("\nmodels 5\n"));
  key(KEY_P), key(KEY_T, 't'), key(KEY_ENTER); // the same phrase: kept
  CHECK(kept() == 1 << 5 && told("\nmode off\nphrase t\nmodels 5\nmode rx\n"));
  CHECK(heard("state searching\nmodel 9\nstate other", 0.8).empty());
  key(KEY_P), key(KEY_T, 'u'), key(KEY_ENTER); // another one: none, and the old link's model is not taken for its
  CHECK(!kept() && told("\nmode off\nphrase u\nmodels none\nmode rx\n"));
  key(KEY_A);
  CHECK(!kept());
  heard("state other", 0.8), key(KEY_A); // (said of the old link, just before the orders came)
  CHECK(!kept() && heard("state searching", 0.8).empty());
  key(KEY_A); // (no link: no model)
  CHECK(!kept());
  // What waits to be said is not said on the other page; what is being said goes on
  script(d + "/pw-play", "trap 'echo cut >> " + d + "/heard; exit' TERM\necho \"${1##*/}\" >> " + d + "/heard\nsleep 0.3 &\nwait\n");
  heard("state locked", 0.05), heard(high, 0.1), key(KEY_TAB);
  CHECK(heard("state off", 0.7).empty());
  key(KEY_TAB), heard("state searching", 0.1);
  script(d + "/pw-play", "echo \"${1##*/}\" >> " + d + "/heard\n");
  CHECK(heard("error it is broken\nstate off", 0.2) == "warnng.wav ");
  key(KEY_TAB), heard("state off", 0.1), key(KEY_ENTER);
  // Told to send with AUX1 on; then off; and on again while the chip starts: nothing armed is sent, and nothing says so
  heard("state waiting", 0.02);
  CHECK(heard(high, 0.7) == "swalert.wav ");
  CHECK(heard("state starting", 0.3).empty() && heard("state sending", 0.8) == "--raw ");
  heard("state waiting", 0.02);
  CHECK(heard(high, 0.7) == "swalert.wav ");
  CHECK(heard("tx 0 0 40", 1) == "--raw "); // the sticks stay away
  CHECK(heard("state starting", 0.2).empty() && heard("state sending", 0.2) == "--raw " && heard(low, 0.3).empty() && heard(high, 0.2) == "armed.wav " && heard(low, 0.2) == "disarm.wav ");
  // The receiver answers, then does not, then does
  CHECK(heard("back none", 0.1).empty() && heard("back 93 -61 7 100 -50 14 1 1", 0.2) == "telemco.wav " && heard("back none", 0.2) == "telemko.wav " && heard("back 93 -61 7 100 -50 14 1 1", 0.2) == "telemok.wav ");
  heard("state off", 0.2), key(KEY_ENTER), heard("state waiting", 0.05), heard("state starting", 0.05); // (another run: it has to answer first)
  CHECK(heard("state sending", 0.5) == "--raw ");
  const auto page = [&] {
    a->draw(c), c.save_png(d + "/page.png");
    return text_of(d + "/page.png");
  };
  heard("tx 0 0 75", 0.02); // (hot: that is in the place of what the model says)
  const std::string hot = page();
  heard("gps 12 42 100", 0.02), heard("flies ANGLE", 0.02);
  CHECK(page() == hot);
  heard("tx 0 0 40", 0.02);
  const std::string said = page();
  heard("state off", 0.2), key(KEY_ENTER), heard("state waiting", 0.05), heard("state sending", 0.4), heard("tx 0 0 40", 0.02); // another run: nothing of the last one
  const std::string anew = page();
  CHECK(said != hot && anew != hot && anew != said);
  heard("gps 12 42 100", 0.02), heard("flies ANGLE", 0.02);
  CHECK(page() == said);
  heard("battery 16.4 12.3 1250 62", 0.02), heard("battery what", 0.02);
  CHECK(page() != said);
  if (const char *png = std::getenv("SHOT")) // (to look at)
    CHECK(c.save_png(png));
  CHECK(heard("back 93 -61 7 100 -50 14 1 1 1", 0.2) == "telemco.wav ");
  const std::string fits = page();
  heard("back 93 -61 7 100 -50 14 1 1 0", 0.05); // (the receiver is set to another model)
  CHECK(page() != fits);
  heard("back 93 -61 7 100 -50 14 1 1 1", 0.05);
  CHECK(page() == fits);
  // What changes while it sends is written when it is off the air, also when the app ends then
  script(d + "/pw-play", "echo \"${1##*/}\" >> " + d + "/heard\ntrap 'echo cut >> " + d + "/heard; exit' TERM\nsleep 1 &\nwait\n");
  CHECK(heard(high, 0.2) == "armed.wav ");
  key(KEY_M);
  CHECK(heard(high, 0.2) == "cut " && heard(low, 0.2).empty());
  a.reset();
  for (int i = 0; i < 200 && !std::filesystem::exists(d + "/then"); i++)
    ::usleep(5000);
  app::Settings s;
  s.load();
  CHECK(!s.sound);
  ::close(w), ::setenv("PATH", path.c_str(), 1);
  std::filesystem::remove_all(d);
}

int main() {
  std::signal(SIGPIPE, SIG_IGN); // (as the app has it)
  test_crsf(), test_packets(), test_rates(), test_full(), test_wide(), test_arming(), test_arming_ratio(), test_arming_full(), test_version4(), test_anew(), test_pieces(), test_answers(), test_said(), test_ports(), test_top(), test_service(), test_keys(), test_ear(), test_app(), test_heard();
  std::puts(g_fail ? "FAILED" : "ok");
  return g_fail != 0;
}
