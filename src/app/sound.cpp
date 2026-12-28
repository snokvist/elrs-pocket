// SPDX-License-Identifier: GPL-2.0-only
#include "sound.h"

#include <algorithm>
#include <cmath>
#include <csignal>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace app {
namespace {
constexpr int kRate = 24000;
constexpr size_t kMost = 3; // that wait for their turn: what is older is no news any more
} // namespace

std::vector<Sound> Ear::step(const Now &n, double dt) {
  std::vector<Sound> out;
  const std::string was = _was.state;
  const bool same = !_first && n.rx == _was.rx; // (another page: begins anew, and silently)
  const auto live = [](const Now &x) { return x.state == (x.rx ? "locked" : "sending"); }; // channels come in, or go out
  const auto linked = [&](const Now &x) { return live(x) && (x.rx || x.hears); };
  if (!same)
    _lost = _armed = false;
  _in = same && n.state == was ? _in + dt : 0, _low += dt;
  if (same && n.error && !_was.error)
    out.push_back(Sound::Error);
  if (same && !n.rx && live(n) && !live(_was))
    out.push_back(Sound::Begin), _lost = false;
  if (same && linked(n) && !linked(_was))
    out.push_back(_lost ? Sound::Recovered : Sound::Connected);
  _up = same && linked(n) && linked(_was) ? _up + dt : 0;
  if (same && live(_was) && !live(n) && !n.error) {
    if (n.rx && n.state != "off")
      out.push_back(Sound::Lost), _lost = true;
    else if (!n.rx && n.state == "off")
      out.push_back(Sound::End), _armed = false; // (its last packets say so)
  }
  if (same && !n.rx && live(n) && linked(_was) && !linked(n))
    out.push_back(Sound::Lost), _lost = true;
  if (!live(n)) {
    _new = true;
  } else if (n.sticks) {
    if (n.aux1 != _armed || (n.aux1 && _new)) // (still armed after a loss: once more)
      out.push_back(n.aux1 ? Sound::Armed : Sound::Disarmed);
    _armed = n.aux1, _new = false;
  }
  // It was told to send, and does not: no sticks, or AUX1 is on. (Which one shows some 0.05 s after it has begun to wait)
  const Why why = n.rx || n.state != "waiting" ? Why::None : !n.sticks ? Why::NoSticks : n.aux1 ? Why::Switch : Why::None;
  _since = same && why == _why ? _since + dt : 0, _why = why;
  if (why == Why::None && n.state != "waiting")
    _said = why;
  if (why != Why::None && why != _said && _since > 0.4)
    out.push_back(why == Why::Switch ? Sound::Switch : Sound::NoSticks), _said = why;
  if (_up > 2 && n.quality < 70 && _low > (n.quality < 50 ? 5 : 10)) // (at first it is not known yet)
    out.push_back(n.quality < 50 ? Sound::Critical : Sound::Low), _low = 0;
  _was = n, _first = false;
  return out;
}

static int about(Sound s) {
  switch (s) {
  case Sound::Connected:
  case Sound::Recovered:
  case Sound::Lost: return 0;
  case Sound::Low:
  case Sound::Critical: return 1;
  case Sound::Armed:
  case Sound::Disarmed: return 2;
  case Sound::Error: return 3;
  default: return 4;
  }
}

std::string word(Sound s) {
  switch (s) {
  case Sound::Connected: return "telemco.wav";
  case Sound::Recovered: return "telemok.wav";
  case Sound::Lost: return "telemko.wav";
  case Sound::Low: return "rssi_org.wav";
  case Sound::Critical: return "rssi_red.wav";
  case Sound::Armed: return "armed.wav";
  case Sound::Disarmed: return "disarm.wav";
  case Sound::Switch: return "swalert.wav";
  case Sound::Error: return "warnng.wav";
  default: return "";
  }
}

std::vector<short> tones(Sound s) {
  struct Tone {
    int hz, ms; // 0 Hz: a pause
  };
  const auto list = [&]() -> std::vector<Tone> { // (nothing low: the board's speaker is small)
    switch (s) {
    case Sound::Connected:
    case Sound::Recovered: return {{880, 80}, {1320, 80}, {1760, 150}};
    case Sound::Lost: return {{1320, 110}, {880, 110}, {587, 220}};
    case Sound::Low: return {{740, 90}, {0, 60}, {740, 90}};
    case Sound::Critical: return {{740, 90}, {0, 60}, {740, 90}, {0, 60}, {740, 90}};
    case Sound::Armed: return {{2093, 70}, {0, 50}, {2093, 70}, {0, 50}, {2093, 200}};
    case Sound::Disarmed: return {{1397, 90}, {932, 200}};
    case Sound::Switch: return {{2489, 60}, {0, 60}, {2489, 60}};
    case Sound::Error: return {{440, 350}};
    case Sound::Begin: return {{1047, 70}, {1568, 140}};
    case Sound::End: return {{1568, 70}, {1047, 140}};
    case Sound::NoSticks: return {{1175, 100}, {0, 40}, {784, 220}};
    }
    return {};
  }();
  std::vector<short> out;
  for (const Tone &t : list) {
    const int n = t.ms * kRate / 1000, edge = kRate / 250; // 4 ms: without a click
    for (int i = 0; i < n; i++) {
      const double a = 2 * M_PI * t.hz * i / kRate, loud = std::min({1.0, static_cast<double>(i) / edge, static_cast<double>(n - 1 - i) / edge});
      out.push_back(static_cast<short>(t.hz ? 14000 * loud * (std::sin(a) + 0.25 * std::sin(3 * a)) : 0));
    }
  }
  return out;
}

void Speaker::play(Sound s) {
  if (_none)
    return;
  _next.erase(std::remove_if(_next.begin(), _next.end(), [&](Sound x) { return about(x) == about(s); }), _next.end());
  _next.insert(about(s) == 2 ? _next.begin() : _next.end(), s);
  if (_pid > 0 && about(s) == 2 && about(_now) == 1) // ("RF signal critical" is long: this cannot wait for its end)
    ::kill(_pid, SIGTERM), _word = false;
  if (_next.size() > kMost)
    _next.erase(_next.begin() + (about(_next.front()) == 2));
}

void Speaker::step(double dt) {
  _t += dt;
  if (_pid > 0) {
    int st = 0;
    if (::waitpid(_pid, &st, WNOHANG) == 0) {
      if (_t > 5) // (the sound system hangs)
        ::kill(_pid, SIGKILL), _word = false;
      return;
    }
    _pid = -1;
    if (WIFEXITED(st) && WEXITSTATUS(st) == 127)
      _none = true, _next.clear();
    else if (WIFEXITED(st) && WEXITSTATUS(st) != 0 && _word && std::none_of(_next.begin(), _next.end(), [&](Sound x) { return about(x) == about(_now); })) // (a damaged file: this board is often just switched off)
      return begin(_now, false);
  }
  if (_next.empty())
    return;
  const Sound s = _next.front();
  _next.pop_front(), begin(s);
}

void Speaker::quiet(bool now) {
  _next.clear();
  if (_pid > 0 && now)
    ::kill(_pid, SIGTERM), _word = false;
}

void Speaker::begin(Sound s, bool words) {
  const std::string file = word(s).empty() ? "" : _words + "/" + word(s);
  const bool there = words && !file.empty() && ::access(file.c_str(), R_OK) == 0;
  int p[2];
  if (::pipe2(p, O_CLOEXEC) != 0)
    return;
  _t = 0, _now = s, _word = there, _pid = ::fork();
  if (_pid == 0) {
    ::dup2(p[0], 0);
    if (const int null = ::open("/dev/null", O_WRONLY); null >= 0)
      ::dup2(null, 1), ::dup2(null, 2);
    std::signal(SIGPIPE, SIG_DFL);
    ::alarm(6); // (should it hang, and this app be gone)
    if (there)
      ::execlp("pw-play", "pw-play", file.c_str(), static_cast<char *>(nullptr));
    ::execlp("pw-play", "pw-play", "--raw", "--format", "s16", "--rate", "24000", "--channels", "1", "-", static_cast<char *>(nullptr));
    ::_exit(127);
  }
  ::close(p[0]);
  // All of it fits into the pipe (64 KiB, 1.3 s), so this does not wait
  ::fcntl(p[1], F_SETFL, O_NONBLOCK);
  const std::vector<short> v = tones(s);
  if (_pid > 0 && !there && ::write(p[1], v.data(), 2 * v.size()) < 0)
    ::kill(_pid, SIGTERM);
  ::close(p[1]);
}

} // namespace app
