// SPDX-License-Identifier: GPL-2.0-only
// Without a radio: CRSF, channels into packets and back, the serial ports (on a pseudo terminal), and the sticks from keys.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>

#include <fcntl.h>
#include <pty.h>
#include <sys/stat.h>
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
  const auto l = crsf::link_frame({-87, 99, 50});
  CHECK(l.size() == 14 && l[2] == 0x14 && l[3] == 87 && l[5] == 99 && l[8] == 2);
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
      const bool all = un.packet(b, static_cast<uint8_t>(k), 0, link_seed(uid), out);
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
  const uint8_t want[14] = {0xC8, 13, 0x3A, 0xEA, 0xEE, 0x10, 0, 0, 0x9C, 0x40, 0xFF, 0xFF, 0xFC, 0x18};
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
  for (unsigned k = 0; k < 500; k++) {
    for (auto &v : in)
      v = static_cast<uint16_t>(rng() % 2048);
    pack.packet(k, in, b, p);
    CHECK(from_full(b, as8) == link_seed(uid) && crc16(b, 11, static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ 3)) == (b[11] | b[12] << 8));
    if (packet_type(b) != kSticks)
      continue;
    CHECK(un.full(b, false, out) && (out[4] == crsf::kHigh) == (in[4] > crsf::kMid));
    for (const size_t i : {0, 1, 2, 3, 5, 6, 7, 8})
      CHECK(out[i] == (in[i] & ~1));
  }
  // channel n has the value 100 + n in what follows
  const auto four = [&](size_t at, int first) {
    uint64_t w = 0;
    for (int i = 0; i < 4; i++)
      w |= static_cast<uint64_t>(100 + first + i) << (10 * i);
    for (size_t j = 0; j < 5; j++)
      b[at + j] = static_cast<uint8_t>(w >> (8 * j));
  };
  for (const bool sixteen : {false, true}) {
    un.forget();
    b[0] = 0xC0, four(1, sixteen ? 8 : 0), four(6, sixteen ? 12 : 9);
    CHECK(!un.full(b, sixteen, out)); // (the other half is not known yet)
    if (sixteen) { // (nor when the first half comes first)
      un.forget(), b[0] = 0x80;
      CHECK(!un.full(b, true, out));
      un.forget(), b[0] = 0xC0, un.full(b, true, out);
    }
    b[0] = 0x80, four(1, 0), four(6, sixteen ? 4 : 5);
    CHECK(un.full(b, sixteen, out));
    for (int i = 0; i < (sixteen ? 16 : 13); i++)
      CHECK(out[static_cast<size_t>(i)] == (!sixteen && i == 4 ? crsf::kHigh : 2 * (100 + i)));
  }
  un.forget(); // what this rate does not send is at rest then, not where another rate left it
  for (auto &v : in)
    v = crsf::kHigh;
  unsigned n = 1;
  for (pack.packet(n, in, b, p); packet_type(b) != kSticks; n++)
    pack.packet(n + 1, in, b, p);
  CHECK(un.full(b, false, out));
  for (size_t i = 9; i < 16; i++)
    CHECK(out[i] == crsf::at_rest()[i]);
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

static void test_ports() {
  int far = -1, near = -1;
  char name[128];
  CHECK(::openpty(&far, &near, name, nullptr, nullptr) == 0);
  ::fcntl(far, F_SETFL, O_NONBLOCK);
  Ports ports("", name);
  ports.poll();
  CHECK(ports.status() == "ports none 0 off 0");
  ports.uart(true, 420000), ports.poll();
  CHECK(ports.status() == "ports none 0 ready 0");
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
  CHECK(ports.status() == "ports none 0 failed 0");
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

// The app on a radio program that only writes down what it is told: the rate, its key, its setting, and that nothing is sent by itself
static void test_app() {
  const std::string d = "/tmp/elrs-pocket-test-app-" + std::to_string(::getpid()), told = d + "/told", set = d + "/.config/elrs-pocket/settings";
  const auto script = [](const std::string &f, const std::string &what) { std::ofstream(f) << "#!/bin/sh\n" + what, ::chmod(f.c_str(), 0755); };
  const auto text = [](const std::string &f) { std::ostringstream o; return o << std::ifstream(f).rdbuf(), o.str(); };
  std::filesystem::create_directories(d + "/.config/elrs-pocket");
  script(d + "/sudo", "shift; exec \"$@\"\n");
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
  // Settings from before there were rates, and one that is none
  for (const char *more : {"", "rate 200\n"}) {
    std::ofstream(set) << "phrase one\nsource usb\nuart 0\nbaud 115200\nstages 4\n" << more;
    app::Settings s;
    s.load();
    CHECK(s.rate == 50 && s.stages == 4 && s.source == "usb" && s.phrase == "one" && !s.uart);
  }
  {
    app::App a(d + "/radio", d);
    app::Input in;
    a.begin();
    CHECK(wait(a, in, "phrase one\nuart off\nsource usb\nstages 4\nrate 50\nmode rx\n"));
    key(a, KEY_R); // (nothing to choose while receiving)
    key(a, KEY_TAB);
    CHECK(wait(a, in, "mode rx\nmode off\n"));
    for (const int rate : {100, 150, 250, 333, 500, 50, 100, 150, 250}) {
      key(a, KEY_R);
      CHECK(wait(a, in, "rate " + std::to_string(rate) + "\n"));
      app::Settings s;
      s.load();
      CHECK(s.rate == rate);
    }
    a.draw(c);
    key(a, KEY_ENTER);
    CHECK(wait(a, in, "mode tx\n"));
    for (int i = 0; i < 40; i++, ::usleep(5000)) // (until it has read "sending")
      a.step(in, 0.005);
    a.draw(c);
    key(a, KEY_R), key(a, KEY_V), key(a, KEY_O); // not while it sends
    key(a, KEY_ESC);
    CHECK(wait(a, in, "mode tx\nmode off\n"));
    app::Settings s;
    s.load();
    CHECK(s.rate == 250 && s.stages == 4 && s.source == "usb");
  }
  std::filesystem::remove_all(d);
}

int main() {
  test_crsf(), test_packets(), test_rates(), test_full(), test_wide(), test_ports(), test_keys(), test_app();
  std::puts(g_fail ? "FAILED" : "ok");
  return g_fail != 0;
}
