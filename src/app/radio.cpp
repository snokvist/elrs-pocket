// SPDX-License-Identifier: GPL-2.0-only
#include "radio.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

namespace app {
static double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// The installed one: systemd starts the script as root for whoever connects (packaging/elrs-pocket.socket)
void RadioClient::connect(const std::string &path) {
  sockaddr_un a{};
  a.sun_family = AF_UNIX;
  if (path.size() >= sizeof a.sun_path)
    return void(error = "the radio's socket has too long a name");
  std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
  const int s = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (s >= 0 && ::connect(s, reinterpret_cast<const sockaddr *>(&a), sizeof a) == 0)
    return void(_in = _out = s);
  const int e = errno;
  error = e == EACCES ? "This user may not use the radio: it has to be in the group plugdev" : e == ENOENT || e == ECONNREFUSED ? "The radio's service does not run: restart the board, or install elrs-pocket again" : std::string("the radio's service: ") + std::strerror(e);
  if (s >= 0)
    ::close(s);
}

void RadioClient::start(const std::string &radio) {
  stop();
  state = "starting", error.clear(), _line.clear(), sticks = false;
  struct stat is {};
  if (::stat(radio.c_str(), &is) != 0 || S_ISSOCK(is.st_mode)) {
    connect(radio);
    if (_out < 0)
      state = "off";
    return;
  }
  int in[2], out[2];
  if (::pipe2(in, O_CLOEXEC) != 0)
    return void(error = std::strerror(errno));
  if (::pipe2(out, O_CLOEXEC) != 0)
    return error = std::strerror(errno), ::close(in[0]), void(::close(in[1]));
  _pid = ::fork();
  if (_pid == 0) {
    ::dup2(in[0], 0), ::dup2(out[1], 1), ::dup2(out[1], 2);
    std::signal(SIGPIPE, SIG_DFL);
    ::execl(radio.c_str(), radio.c_str(), static_cast<char *>(nullptr));
    ::_exit(127);
  }
  ::close(in[0]), ::close(out[1]);
  _in = in[1], _out = out[0];
  ::fcntl(_out, F_SETFL, O_NONBLOCK), ::fcntl(_in, F_SETFL, O_NONBLOCK);
}

void RadioClient::stop() {
  if (_in >= 0)
    ::close(_in);
  if (_out >= 0 && _out != _in)
    ::close(_out);
  if (_pid > 0)
    ::waitpid(_pid, nullptr, WNOHANG); // (what is left of it is init's when the app ends)
  _unsaid.clear(), _in = _out = -1, _pid = -1, state = "off", usb = "none", uart = "off", top.clear(), usb_in = uart_in = false;
}

void RadioClient::tell(const std::string &line) {
  if (_in < 0 || (!_unsaid.empty() && line.rfind("keys ", 0) == 0)) // (sticks that have to wait are old ones: they are said again soon)
    return;
  _unsaid += line + "\n";
  say();
}

// While the chip is being switched, some seconds, nobody reads: a socket is full after some hundred lines. What has no room waits here
void RadioClient::say() {
  while (_in >= 0 && !_unsaid.empty()) {
    const ssize_t n = ::write(_in, _unsaid.data(), _unsaid.size());
    if (n < 0) {
      if (errno != EAGAIN)
        error = std::strerror(errno), _unsaid.clear();
      return;
    }
    _unsaid.erase(0, static_cast<size_t>(n));
  }
}

void RadioClient::take(const std::string &l) {
  const char *s = l.c_str();
  if (l.rfind("state ", 0) == 0) {
    const std::string was = state;
    state = l.substr(6);
    if (state != "off" && state != "starting")
      error.clear();
    // ("starting": what ends its wait, AUX1 low, it does not say. The channels from before it would be taken for those that are sent)
    if (state != was && (state == "off" || state == "searching" || state == "other" || state == "waiting" || state == "starting"))
      sticks = false;
    if (state != "sending")
      back = {}, flight = {};
    if (state != "locked")
      answering = {};
  } else if (l.rfind("error ", 0) == 0) {
    error = l.substr(6);
  } else if (l.rfind("wifi ", 0) == 0) { // (the script's last line: what went wrong before it stays)
    error += (error.empty() ? "" : ". ") + std::string("The Wi-Fi did not come back: restart the board");
  } else if (l.rfind("model ", 0) == 0) {
    model = l == "model none" ? -1 : std::atoi(s + 6);
  } else if (l.rfind("ch ", 0) == 0) {
    sticks = std::sscanf(s, "ch %d %d %d %d %d %d %d %d %d %d %d %d", &ch[0], &ch[1], &ch[2], &ch[3], &ch[4], &ch[5], &ch[6], &ch[7], &ch[8], &ch[9], &ch[10], &ch[11]) == 12;
    _came = now_s();
  } else if (l.rfind("link ", 0) == 0) {
    std::sscanf(s, "link %d %d %llu %llu %d %lf %d %lf %lf %d", &link.rate, &link.quality, &link.read, &link.sent, &link.tlm, &link.ppm, &link.gain, &link.dbm, &link.cfo, &link.channel);
  } else if (l.rfind("answering ", 0) == 0) {
    unsigned sent = 0;
    if (std::sscanf(s, "answering %u", &sent) == 1)
      answering.on = sent != answering.sent && link.tlm, answering.sent = sent, answering.at = now_s(), answering.why = nullptr;
    else
      answering.on = false, answering.why = l == "answering hot" ? "chip too hot" : "chip failed";
  } else if (l.rfind("tx ", 0) == 0) {
    std::sscanf(s, "tx %d %d %d", &tx.seconds, &tx.silent, &tx.temp);
  } else if (l.rfind("back ", 0) == 0) {
    back.fits = 1;
    back.there = std::sscanf(s, "back %d %d %d %d %d %*d %*u %*u %d", &back.quality, &back.dbm, &back.snr, &back.down_quality, &back.down_dbm, &back.fits) >= 5;
  } else if (l.rfind("battery ", 0) == 0) {
    if (std::sscanf(s, "battery %lf %lf %d %d", &flight.volts, &flight.amps, &flight.mah, &flight.percent) == 4)
      flight.battery_at = now_s();
  } else if (l.rfind("gps ", 0) == 0) {
    if (std::sscanf(s, "gps %d %d %d", &flight.satellites, &flight.kmh, &flight.metres) == 3)
      flight.gps_at = now_s();
  } else if (l.rfind("flies ", 0) == 0) {
    flight.mode = l.substr(6), flight.mode_at = now_s();
  } else if (l.rfind("ports ", 0) == 0) {
    char a[16] = "", b[16] = "", t[16] = "none";
    int x = 0, y = 0;
    if (std::sscanf(s, "ports %15s %d %15s %d %15s", a, &x, b, &y, t) >= 4)
      usb = a, uart = b, top = t, usb_in = x, uart_in = y;
  } else if (l.rfind("done ", 0) != 0 && !l.empty() && state == "starting") {
    error = l; // (the script's own words)
  }
}

static RadioClient::Said said(const std::string &text, double age) { return age < 60 ? RadioClient::Said{text, age < 20} : RadioClient::Said{}; }

RadioClient::Said RadioClient::battery(const Flight &f, double now) { // (14 characters have room)
  char b[48];
  if (std::snprintf(b, sizeof b, "%.1fV %dmAh", f.volts, f.mah) > 14)
    std::snprintf(b, sizeof b, "%.1fV %.1fAh", f.volts, f.mah / 1e3);
  return said(b, now - f.battery_at);
}
RadioClient::Said RadioClient::mode(const Flight &f, double now) { return said(f.mode.substr(0, satellites(f, now).text.empty() ? 14 : 7), now - f.mode_at); }
RadioClient::Said RadioClient::satellites(const Flight &f, double now) { return said(std::to_string(std::min(f.satellites, 99)) + " sat", now - f.gps_at); }

void RadioClient::update() {
  now = now_s();
  if (_out < 0)
    return;
  say();
  char b[2048];
  ssize_t n;
  while ((n = ::read(_out, b, sizeof b)) > 0)
    _line.append(b, static_cast<size_t>(n));
  for (size_t nl; (nl = _line.find('\n')) != std::string::npos; _line.erase(0, nl + 1))
    take(_line.substr(0, nl));
  if (state == "waiting" && now_s() - _came > 0.3) // (it says them 25 times a second then, and nothing when they stay away)
    sticks = false;
  if (answering.on && now_s() - answering.at > 1.5)
    answering.on = false;
  if (n == 0) { // it has ended
    stop();
    if (error.empty())
      error = "the radio program ended";
  }
}

} // namespace app
