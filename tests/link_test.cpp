// SPDX-License-Identifier: GPL-2.0-only
// Without a radio: CRSF, channels into packets and back, the serial ports (on a pseudo terminal), and the sticks from keys.
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <thread>

#include <fcntl.h>
#include <pty.h>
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
    uint32_t w[64];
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
      CHECK(seed_of(b) == link_seed(uid) && w[1] == 35 && pack.los()[w[0]] == 2398 + hop_sequence(uid)[k / static_cast<unsigned>(pack.mode().hop_every) % kHopLength]);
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

int main() {
  test_crsf(), test_packets(), test_wide(), test_ports(), test_keys();
  std::puts(g_fail ? "FAILED" : "ok");
  return g_fail != 0;
}
