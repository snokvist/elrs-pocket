// SPDX-License-Identifier: GPL-2.0-only
// elrs-pocket: the M5Stack Cardputer Zero as an ExpressLRS receiver and transmitter, by its own Wi-Fi chip.
//   elrs-pocket [--fb /dev/fb_lcd|none] [--kbd auto|PATH|none] [--keys FIFO] [--shots DIR] [--radio PATH] [--sounds DIR]
//   elrs-pocket --version
// --keys, --shots: input.h; where Fn+P puts a picture of the screen. --radio: the socket of the radio's service, or a program to run in its
// place; --sounds: the spoken words, where they are not installed.
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "app.h"
#include "lease.h"

using namespace app;

namespace {
volatile std::sig_atomic_t g_stop = 0;
}

int main(int argc, char **argv) {
  const char *home = std::getenv("HOME");
  std::string fbdev = "/dev/fb_lcd", kbd = "auto", fifo, shots = home ? home : "/tmp", radio = "/run/elrs-pocket.sock", sounds = "/usr/lib/elrs-pocket/sounds";
  if (argc == 2 && std::string(argv[1]) == "--version")
    return std::puts("elrs-pocket " ELRS_POCKET_VERSION), 0;
  for (int i = 1; i < argc; i += 2) {
    const std::string k = argv[i];
    std::string *to = k == "--fb" ? &fbdev : k == "--kbd" ? &kbd : k == "--keys" ? &fifo : k == "--shots" ? &shots : k == "--radio" ? &radio : k == "--sounds" ? &sounds : nullptr;
    if (!to || i + 1 == argc)
      return std::fprintf(stderr, "elrs-pocket [--fb DEV|none] [--kbd auto|PATH|none] [--keys FIFO] [--shots DIR] [--radio PATH] [--sounds DIR]\n"), 2;
    *to = argv[i + 1];
  }
  for (const int s : {SIGINT, SIGTERM, SIGHUP})
    std::signal(s, [](int) { g_stop = 1; });
  std::signal(SIGPIPE, SIG_IGN); // (the radio program may have ended)

  Canvas canvas(kScreenW, kScreenH);
  Framebuffer fb;
  ScreenLease lease;
  std::string err;
  if (fbdev != "none" && !fb.open(fbdev, err))
    std::fprintf(stderr, "elrs-pocket: %s (drawing off-screen)\n", err.c_str());
  else if (fbdev != "none")
    lease.take(fb.mem(), fb.len(), fb.saved()); // (the launcher pauses; the screen comes back at exit)
  Input in;
  if (const std::string e = in.open(kbd == "none" ? "" : kbd, fifo); !e.empty())
    std::fprintf(stderr, "elrs-pocket: %s\n", e.c_str());

  App a(radio, shots, sounds);
  a.begin();
  using Clock = std::chrono::steady_clock;
  auto last = Clock::now(), drawn = last - std::chrono::seconds(1);
  while (!g_stop && !a.ended()) {
    const auto now = Clock::now();
    const double dt = std::min(0.1, std::chrono::duration<double>(now - last).count()); // (after a pause the sticks do not jump)
    last = now;
    for (const Press &p : in.poll())
      a.key(p, canvas);
    a.step(in, dt);
    if (now - drawn >= std::chrono::milliseconds(40))
      a.draw(canvas), fb.show(canvas), drawn = now;
    std::this_thread::sleep_until(now + std::chrono::milliseconds(8));
  }
  return 0; // (the lease's watchdog puts the launcher's screen back)
}
