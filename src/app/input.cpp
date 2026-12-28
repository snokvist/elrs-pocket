// SPDX-License-Identifier: GPL-2.0-only
#include "input.h"

#include <cerrno>
#include <cstdint>
#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace app {
namespace {
std::string find_by_name(const char *want) {
  std::string hit;
  if (DIR *d = ::opendir("/dev/input")) {
    while (const dirent *e = ::readdir(d)) {
      if (std::strncmp(e->d_name, "event", 5) != 0)
        continue;
      const std::string p = std::string("/dev/input/") + e->d_name;
      const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
      if (fd < 0)
        continue;
      char name[128] = {0};
      ::ioctl(fd, EVIOCGNAME(sizeof name - 1), name), ::close(fd);
      if (std::strstr(name, want))
        hit = p;
    }
    ::closedir(d);
  }
  return hit;
}
} // namespace

char typed(int code, bool shift) {
  static const char *const rows[] = {"1234567890-=", "!@#$%^&*()_+", "qwertyuiop[]", "QWERTYUIOP{}", "asdfghjkl;'`", "ASDFGHJKL:\"~", "\\zxcvbnm,./", "|ZXCVBNM<>?"};
  const auto in = [&](int first, int last, int row) { return code >= first && code <= last ? rows[row + shift][code - first] : '\0'; };
  if (code == KEY_SPACE || code == KEY_BACKSPACE)
    return code == KEY_SPACE ? ' ' : '\b';
  for (const char c : {in(KEY_1, KEY_EQUAL, 0), in(KEY_Q, KEY_RIGHTBRACE, 2), in(KEY_A, KEY_GRAVE, 4), in(KEY_BACKSLASH, KEY_SLASH, 6)})
    if (c)
      return c;
  return 0;
}

Input::~Input() {
  if (_fd >= 0)
    ::ioctl(_fd, EVIOCGRAB, 0), ::close(_fd);
  if (_fifo >= 0)
    ::close(_fifo), ::unlink(_fifo_path.c_str());
}

std::string Input::open(const std::string &kbd, const std::string &fifo) {
  std::string err;
  if (!kbd.empty()) {
    const std::string dev = kbd == "auto" ? find_by_name("tca8418") : kbd;
    _fd = dev.empty() ? -1 : ::open(dev.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (_fd < 0)
      err = dev.empty() ? "no tca8418 keyboard under /dev/input" : dev + ": " + std::strerror(errno);
    else
      ::ioctl(_fd, EVIOCGRAB, 1);
  }
  if (!fifo.empty()) {
    ::unlink(fifo.c_str());
    if (::mkfifo(fifo.c_str(), 0600) == 0)
      _fifo_path = fifo, _fifo = ::open(fifo.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC); // (O_RDWR: no end of file when a writer goes away)
    if (_fifo < 0)
      err += (err.empty() ? "" : "; ") + fifo + ": " + std::strerror(errno);
  }
  return err;
}

void Input::word(const std::string &w, std::vector<Press> &out) {
  if (w.rfind("type:", 0) == 0) {
    for (const char ch : w.substr(5))
      out.push_back({0, ch, false});
    return;
  }
  const char edge = w.size() > 1 && (w[0] == '+' || w[0] == '-') ? w[0] : 0;
  const std::string n = edge ? w.substr(1) : w;
  int code = n == "enter" ? KEY_ENTER : n == "esc" ? KEY_ESC : n == "tab" ? KEY_TAB : n == "space" ? KEY_SPACE : n == "shift" ? KEY_LEFTSHIFT : n == "shot" ? KEY_F12 : 0;
  for (int k = 1; !code && n.size() == 1 && k < 60; k++)
    if (typed(k, false) == n[0])
      code = k;
  if (!code)
    return;
  if (edge)
    _down[static_cast<size_t>(code)] = edge == '+';
  if (edge != '-')
    out.push_back({code, typed(code, shift()), false});
}

std::vector<Press> Input::poll() {
  std::vector<Press> out;
  input_event ev[32];
  ssize_t n;
  while (_fd >= 0 && (n = ::read(_fd, ev, sizeof ev)) != 0) {
    if (n < 0) {
      if (errno != EAGAIN && errno != EINTR) // the keyboard is gone: nothing is held any more
        ::close(_fd), _fd = -1, _lost = true, _down.reset();
      break;
    }
    bool lost = false;
    for (ssize_t i = 0; i < n / static_cast<ssize_t>(sizeof ev[0]); i++) {
      lost |= ev[i].type == EV_SYN && ev[i].code == SYN_DROPPED;
      if (ev[i].type != EV_KEY || ev[i].code >= KEY_CNT)
        continue;
      _down[ev[i].code] = ev[i].value != 0;
      if (ev[i].value)
        out.push_back({ev[i].code, typed(ev[i].code, shift()), ev[i].value == 2});
    }
    if (lost) { // events were lost: a key let go of must not stay down. (After those just read: this is how it is now)
      uint8_t b[KEY_CNT / 8] = {0};
      ::ioctl(_fd, EVIOCGKEY(sizeof b), b);
      for (size_t k = 0; k < KEY_CNT; k++)
        _down[k] = b[k / 8] >> (k % 8) & 1;
    }
  }
  char buf[256];
  while (_fifo >= 0 && (n = ::read(_fifo, buf, sizeof buf)) > 0)
    _line.append(buf, static_cast<size_t>(n));
  for (size_t nl; (nl = _line.find_first_of("\n ")) != std::string::npos; _line.erase(0, nl + 1))
    word(_line.substr(0, nl), out);
  return out;
}

} // namespace app
