// SPDX-License-Identifier: GPL-2.0-only
#include "ports.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>

#include <asm/termbits.h> // (termios2: any baud rate. Not together with termios.h)
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool SerialPort::open(const std::string &path, int baud) {
  shut();
  _fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  termios2 t{};
  if (_fd < 0 || ::ioctl(_fd, TCGETS2, &t) != 0) {
    _error = path + ": " + std::strerror(errno), shut();
    return false;
  }
  t.c_iflag = IGNBRK, t.c_oflag = 0, t.c_lflag = 0; // raw: above all no echo
  t.c_cflag = CS8 | CREAD | CLOCAL | BOTHER | BOTHER << IBSHIFT;
  t.c_ispeed = t.c_ospeed = static_cast<speed_t>(baud);
  t.c_cc[VMIN] = 0, t.c_cc[VTIME] = 0;
  if (::ioctl(_fd, TCSETS2, &t) != 0) {
    _error = path + ": " + std::strerror(errno), shut();
    return false;
  }
  ::ioctl(_fd, TCFLSH, TCIOFLUSH);
  _error.clear(), _in = {};
  return true;
}

void SerialPort::shut() {
  if (_fd >= 0)
    ::close(_fd);
  _fd = -1;
}

bool SerialPort::send(const crsf::Frame &f) {
  if (_fd < 0)
    return false;
  int waiting = 0;
  if (::ioctl(_fd, TIOCOUTQ, &waiting) == 0 && waiting > 60) // two frames: nobody takes them. Old sticks are worse than none
    return false;
  const ssize_t n = ::write(_fd, f.data(), f.size());
  if (n < 0 && errno != EAGAIN)
    _error = std::strerror(errno), shut();
  return n == static_cast<ssize_t>(f.size());
}

bool SerialPort::read(crsf::Channels &c, std::vector<crsf::Frame> &says) {
  uint8_t b[512];
  bool any = false;
  int waiting;
  while (_fd >= 0) {
    const ssize_t n = ::read(_fd, b, sizeof b);
    if (n == 0) { // nothing there; or it was unplugged, which only shows in that nothing else works any more
      if (::ioctl(_fd, TIOCOUTQ, &waiting) != 0)
        _error = std::strerror(errno), shut();
      break;
    }
    if (n < 0) {
      if (errno != EAGAIN && errno != EINTR)
        _error = std::strerror(errno), shut();
      break;
    }
    any |= _in.feed(b, static_cast<size_t>(n), c, &says);
  }
  return any;
}

namespace {
const char kGadget[] = "/sys/kernel/config/usb_gadget/elrs-pocket/UDC"; // packaging/usb-serial.sh makes it
bool configured() { // has a computer taken it? The controller knows
  bool yes = false;
  if (DIR *d = ::opendir("/sys/class/udc")) {
    while (const dirent *e = ::readdir(d)) {
      std::string s;
      if (e->d_name[0] != '.')
        yes |= std::getline(std::ifstream(std::string("/sys/class/udc/") + e->d_name + "/state"), s) && s == "configured";
    }
    ::closedir(d);
  }
  return yes;
}
} // namespace

void Ports::keep_open() { // again every second, if it does not open
  const double t = now_s();
  // Open only while a computer is there: what is written before would wait for it, and old sticks are worse than none.
  // (It is looked for without the lock: the packets do not wait for that)
  const bool look = !_path[Usb].empty() && t - _looked > 0.1;
  const bool host = look && (_path[Usb].rfind("/dev/ttyGS", 0) != 0 || configured());
  std::lock_guard<std::mutex> l(_m);
  if (look) {
    _looked = t;
    if (host != _host)
      _port[Usb].shut(), _at[Usb] = _tried[Usb] = -1e9;
    _host = host;
  }
  for (int w : {Usb, Uart})
    if (!_port[w].is_open() && !_path[w].empty() && (w == Usb ? _host : _uart_on) && t - _tried[w] > 1)
      _tried[w] = t, _port[w].open(_path[w], _baud);
}

namespace {
bool is_on(const std::string &f) { // (switched on by a 1 it says 255)
  int v = 0;
  return std::ifstream(f) >> v && v;
}
bool put(const std::string &f, bool on) { return static_cast<bool>(std::ofstream(f) << on << std::flush) && is_on(f) == on; }
} // namespace

void Ports::supply() {
  if (_supply.empty())
    return;
  std::lock_guard<std::mutex> l(_supply_m);
  const bool want = _want, now = want != _wanted;
  if (_over || (!now && now_s() - _seen < 1))
    return;
  if (now && want && !_supplied && !is_on(_supply))
    _supplied = true, put(_supply, true); // (once: whoever switches it off after that has a reason)
  else if (!want && _supplied && put(_supply, false)) // (if not, again in a second)
    _supplied = false;
  const bool on = is_on(_supply);
  _top = want ? (on ? "on" : "failed") : !on ? "off" : _supplied ? "failed" : "on";
  _wanted = want, _seen = now_s();
}

void Ports::header(bool on) { _header = on, _want = _header && _uart_on; }

void Ports::end() {
  if (_path[Usb].rfind("/dev/ttyGS", 0) == 0)
    std::ofstream(kGadget) << "\n" << std::flush; // (without the lock: this has to work at any time)
  std::lock_guard<std::mutex> l(_supply_m);
  _over = true; // (nothing switches it on after this)
  if (_supplied && put(_supply, false))
    _supplied = false;
}

void Ports::uart(bool on, int baud) {
  std::lock_guard<std::mutex> l(_m);
  if (on != _uart_on || baud != _baud)
    _port[Uart].shut(), _at[Uart] = _tried[Uart] = -1e9;
  _uart_on = on, _baud = baud, _want = _header && _uart_on;
}

void Ports::send(const crsf::Frame &f, int but) {
  std::lock_guard<std::mutex> l(_m);
  for (int w : {Usb, Uart})
    if (w != but)
      _port[w].send(f);
}

void Ports::send_to(Which w, const crsf::Frame &f) {
  std::lock_guard<std::mutex> l(_m);
  _port[w].send(f);
}

void Ports::wait(int ms) {
  pollfd p[2];
  {
    std::lock_guard<std::mutex> l(_m);
    for (int w : {Usb, Uart})
      p[w] = {_port[w].fd(), POLLIN, 0}; // (-1: not looked at)
  }
  if (::poll(p, 2, ms) > 0 && !((p[0].revents | p[1].revents) & POLLIN))
    ::usleep(2000); // (one of them is gone: that is seen by reading)
}

double Ports::came(Which w) {
  std::lock_guard<std::mutex> l(_m);
  return _at[w];
}

void Ports::poll() {
  keep_open();
  read();
}

void Ports::read() {
  std::lock_guard<std::mutex> l(_m);
  std::vector<crsf::Frame> says;
  for (int w : {Usb, Uart})
    if (_port[w].read(_in[w], says))
      _at[w] = now_s();
  for (auto &f : says) {
    if (_says.size() >= 16)
      _says.pop_front();
    _says.push_back(std::move(f));
  }
}

bool Ports::says(crsf::Frame &f) {
  std::lock_guard<std::mutex> l(_m);
  if (_says.empty())
    return false;
  f = std::move(_says.front()), _says.pop_front();
  return true;
}

bool Ports::newest(Which w, double max_age, crsf::Channels &c) {
  std::lock_guard<std::mutex> l(_m);
  if (now_s() - _at[w] > max_age)
    return false;
  c = _in[w];
  return true;
}

std::string Ports::status() {
  std::lock_guard<std::mutex> l(_m);
  const char *usb = _path[Usb].empty() ? "none" : _port[Usb].is_open() ? "ready" : "idle";
  const char *uart = !_uart_on ? "off" : _port[Uart].is_open() ? "ready" : "failed";
  const double t = now_s();
  return std::string("ports ") + usb + (t - _at[Usb] < 0.5 ? " 1 " : " 0 ") + uart + (t - _at[Uart] < 0.5 ? " 1 " : " 0 ") + (_supply.empty() ? "none" : _top.load());
}
