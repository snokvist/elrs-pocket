// SPDX-License-Identifier: GPL-2.0-only
#include "app.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace app {
namespace {
constexpr size_t kLongest = 128; // of a phrase
constexpr int kBauds[] = {420000, 400000, 115200, 921600};
constexpr int kRates[] = {50, 100, 150, 250, 333, 500};

std::string settings_file() {
  const char *home = std::getenv("HOME");
  return std::string(home ? home : "/tmp") + "/.config/elrs-pocket/settings";
}
template <class T, size_t N> T after(const T (&list)[N], T v) { // the next one, round and round
  for (size_t i = 0; i < N; i++)
    if (list[i] == v)
      return list[(i + 1) % N];
  return list[0];
}
} // namespace

void Settings::load() {
  std::ifstream f(settings_file());
  for (std::string l; std::getline(f, l);) {
    const size_t sp = l.find(' ');
    if (sp == std::string::npos)
      continue;
    const std::string k = l.substr(0, sp), v = l.substr(sp + 1);
    const int n = std::atoi(v.c_str());
    if (k == "phrase")
      phrase = v.substr(0, kLongest);
    else if (k == "models") {
      std::istringstream in(v);
      for (int m; in >> m;)
        models |= m >= 0 && m < 63 ? uint64_t{1} << m : 0;
    } else if (k == "source" && (v == "keys" || v == "usb" || v == "uart"))
      source = v;
    else if (k == "uart")
      uart = n != 0;
    else if (k == "top")
      top = n != 0;
    else if (k == "sound")
      sound = n != 0;
    else if (k == "answers")
      answers = n != 0;
    else if (k == "answer")
      answer = n != 0;
    else if (k == "baud" && std::find(std::begin(kBauds), std::end(kBauds), n) != std::end(kBauds))
      uart_baud = n;
    else if (k == "stages" && (n == 1 || n == 2 || n == 4 || n == 8))
      stages = n;
    else if (k == "version" && (n == 3 || n == 4))
      version = n;
    else if (k == "rate" && std::find(std::begin(kRates), std::end(kRates), n) != std::end(kRates))
      rate = n;
  }
  top &= uart; // (never on by the UART's key alone)
}

std::string Settings::models_line() const {
  std::string l = "models";
  for (int n = 0; n < 63; n++)
    if (models >> n & 1)
      l += " " + std::to_string(n);
  return models ? l : l + " none";
}

std::string Settings::save() const {
  const std::string f = settings_file(), dir = f.substr(0, f.rfind('/')), part = f + ".new";
  ::mkdir(dir.substr(0, dir.rfind('/')).c_str(), 0755);
  ::mkdir(dir.c_str(), 0700);
  const std::string all = "phrase " + phrase + "\n" + models_line() + "\nsource " + source + "\nuart " + (uart ? "1" : "0") + "\ntop " + (top ? "1" : "0") + "\nbaud " + std::to_string(uart_baud) + "\nstages " + std::to_string(stages) + "\nversion " + std::to_string(version) + "\nrate " + std::to_string(rate) + "\nsound " + (sound ? "1" : "0") + "\nanswers " + (answers ? "1" : "0") + "\nanswer " + (answer ? "1" : "0") + "\n";
  const int fd = ::open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  bool ok = fd >= 0 && ::fchmod(fd, 0600) == 0 && ::write(fd, all.data(), all.size()) == static_cast<ssize_t>(all.size()) && ::fsync(fd) == 0;
  std::string why = ok ? "" : std::strerror(errno);
  if (fd >= 0)
    ::close(fd);
  if (ok && ::rename(part.c_str(), f.c_str()) != 0) // (whole or not at all: this board is often just switched off)
    why = std::strerror(errno);
  return why;
}

void KeySticks::press(const Press &p) {
  if (p.repeat)
    return;
  if (p.code == KEY_ENTER)
    _enter = 0;
  else if (p.code == KEY_SPACE)
    _aux &= ~1u, _throttle = 0, _enter = -1;
  else if (p.code >= KEY_2 && p.code <= KEY_4)
    _aux ^= 2u << (p.code - KEY_2);
}

void KeySticks::step(const Input &in, double dt) {
  const bool fast = in.shift();
  const auto toward = [&](double &at, int plus, int minus) { // to where the keys say, the whole way in some 0.1 s
    const double to = (in.held(plus) - in.held(minus)) * (fast ? 1.0 : 0.5);
    at = to < at ? std::max(to, at - 8 * dt) : std::min(to, at + 8 * dt);
  };
  toward(_roll, KEY_L, KEY_J), toward(_pitch, KEY_I, KEY_K), toward(_yaw, KEY_D, KEY_A);
  _throttle = std::clamp(_throttle + (in.held(KEY_W) - in.held(KEY_S)) * (fast ? 1.0 : 0.3) * dt, 0.0, 1.0);
  if (_enter >= 0) {
    _enter = in.held(KEY_ENTER) && _throttle == 0 ? _enter + dt : -1;
    if (_enter >= 1)
      _aux |= 1, _enter = -1;
  }
  if (in.held(KEY_SPACE))
    _aux &= ~1u, _throttle = 0;
}

std::string KeySticks::line() const {
  const auto at = [](double v) { return static_cast<int>(std::lround(512 + v * 511)); };
  char b[64];
  std::snprintf(b, sizeof b, "keys %d %d %d %d %u", at(_roll), at(_pitch), static_cast<int>(std::lround(_throttle * 1023)), at(_yaw), _aux);
  return b;
}

void App::begin() {
  _set.load();
  _typing = _set.phrase.empty();
  if (!_typing)
    go(Page::Rx);
}

void App::orders() {
  _radio.tell("phrase " + _set.phrase);
  _radio.tell(_set.models_line());
  changed();
}

void App::changed() {
  _radio.tell("version " + std::to_string(_set.version));
  _radio.tell(_set.uart ? "uart " + std::to_string(_set.uart_baud) : "uart off");
  _radio.tell(_set.top ? "top on" : "top off");
  _radio.tell("source " + _set.source);
  _radio.tell("stages " + std::to_string(_set.stages));
  _radio.tell("rate " + std::to_string(_set.rate));
  _radio.tell(_set.answers ? "answers on" : "answers off");
  _radio.tell(_set.answer ? "answer on" : "answer off");
}

void App::go(Page p) {
  _page = p, _keys.reset(), _speaker.quiet(false); // (what still waits to be said is about the other page)
  if (!_radio.running())
    _radio.start(_command), orders(); // (that can fail at once: its error is to be seen)
  else
    _radio.error.clear();
  _radio.tell(p == Page::Rx ? "mode rx" : "mode off"); // it transmits when it is told to, never by itself
}

void App::typing(const Press &p) {
  if (p.repeat && p.ch != '\b')
    return;
  if (p.ch == '\b') {
    if (!_typed.empty())
      _typed.pop_back();
  } else if (p.code == KEY_ENTER) {
    if (_typed.empty())
      return;
    if (_typed != _set.phrase)
      _set.models = 0;
    _set.phrase = _typed, _typed.clear(), _typing = false;
    save();
    _radio.tell("mode off"), _radio.tell("phrase " + _set.phrase), _radio.tell(_set.models_line());
    _ear = {}; // (the old link is not lost, and the next one not recovered)
    _radio.model = -1; // (nor is its model to be accepted for this phrase, whatever is still said of it)
    if (_radio.state == "locked" || _radio.state == "other")
      _radio.state = "off", _radio.sticks = false;
    go(_page);
  } else if (p.code == KEY_ESC) {
    _typed.clear();
    if (_set.phrase.empty())
      _ended = true;
    else
      _typing = false;
  } else if (p.ch >= ' ') {
    if (_typed.size() < kLongest)
      _typed += p.ch;
    else
      _toast.show("no phrase longer than this");
  }
}

void App::key(const Press &p, Canvas &c) {
  if (p.code != KEY_E)
    _top = -10;
  if (p.code == KEY_F12) { // Fn+P
    if (_typing)
      return _toast.show("not while the phrase is there to see");
    char b[64];
    const std::time_t t = std::time(nullptr);
    std::strftime(b, sizeof b, "/elrs-pocket-%Y%m%d-%H%M%S.png", std::localtime(&t));
    return _toast.show(c.save_png(_shots + b) ? std::string("saved ") + (b + 1) : "screenshot failed");
  }
  if (_typing)
    return typing(p);
  if (p.repeat)
    return;
  const bool on_air = sending();
  if (p.code == KEY_ESC) {
    if (on_air)
      return _radio.tell("mode off");
    if (_t - _esc < 1.5)
      _ended = true;
    _esc = _t;
    return _toast.show("Esc again to exit", 1500);
  }
  if (p.code == KEY_M) { // (while it sends, too: this tells the radio nothing)
    _set.sound = !_set.sound;
    if (!_set.sound)
      _speaker.quiet();
    _toast.show(!_set.sound ? "sounds off" : _speaker.none() ? "sounds on, but there is no pw-play" : "sounds on"), _unsaved = true; // (step() saves it)
    return;
  }
  if (on_air && _set.source == "keys")
    _keys.press(p); // (its letters are none of those below)
  if (on_air && (p.code == KEY_TAB || p.code == KEY_P || p.code == KEY_O || p.code == KEY_V || p.code == KEY_R || p.code == KEY_T || p.code == KEY_U || p.code == KEY_B || p.code == KEY_E || p.code == KEY_X))
    return _toast.show("Esc stops sending first");
  const bool armed = _page == Page::Rx && _radio.state == "locked" && _radio.sticks && _radio.ch[4] > 992;
  if (armed && (p.code == KEY_T || p.code == KEY_X || (p.code == KEY_V && _set.answer))) // (it begins anew then: some seconds without channels)
    return _toast.show("not while armed");
  switch (p.code) {
  case KEY_TAB: return go(_page == Page::Rx ? Page::Tx : Page::Rx);
  case KEY_P: _typing = true, _typed.clear(); return;
  case KEY_U: _set.uart = !_set.uart, _set.top = false; break; // (the top connector's 5 V come from E E alone)
  case KEY_B: _set.uart_baud = after(kBauds, _set.uart_baud), _set.uart = true; break;
  case KEY_E:
    if (!_set.top && _t - _top < 0.3) // (nobody has read it yet: a stall, or a bounce)
      return;
    if (!_set.top && _t - _top > 3) // (something may be connected there that must not get them)
      return _top = _t, _toast.show("E again: 5 V on the top connector's pin 6", 3000);
    _set.top = !_set.top, _set.uart |= _set.top, _top = -10;
    _toast.show(_set.top ? "top connector: 5 V while the radio runs" : "top connector off, unless it was on before");
    break;
  case KEY_ENTER:
    if (on_air)
      return;
    if (_page == Page::Rx) {
      if (!_radio.error.empty())
        go(Page::Rx);
      return;
    }
    go(Page::Tx);
    if (_set.source == "uart" && !_set.uart)
      _set.uart = true, changed();
    return _radio.tell("mode tx");
  case KEY_A: // this model's sticks: yes, or not any more
    if (_page != Page::Rx || _radio.model < 0 || (_radio.state != "other" && _radio.state != "locked"))
      return;
    if (_t - _model_at < 0.7) // (who presses it now has seen another one)
      return _toast.show("the model has just changed: look again");
    _set.models ^= uint64_t{1} << _radio.model;
    _radio.tell(_set.models_line());
    return save();
  case KEY_O:
    if (_page == Page::Rx)
      return;
    _set.source = _set.source == "keys" ? "usb" : _set.source == "usb" ? "uart" : "keys";
    break;
  case KEY_R:
    if (_page == Page::Rx)
      return;
    _set.rate = after(kRates, _set.rate);
    break;
  case KEY_T:
    if (_page == Page::Rx) {
      _set.answer = !_set.answer;
      changed(), save();
      return go(Page::Rx); // (a new start: the chip is made ready for it)
    }
    _set.answers = !_set.answers;
    break;
  case KEY_X:
    _set.version = 7 - _set.version;
    _toast.show("ExpressLRS " + std::to_string(_set.version) + ".x");
    if (_page != Page::Rx)
      break;
    changed(), save();
    return go(Page::Rx); // (a new start: it listens on another channel)
  case KEY_V: {
    if (_page == Page::Rx && !_set.answer)
      return;
    constexpr int kStages[] = {1, 2, 4, 8};
    _set.stages = after(kStages, _set.stages);
    if (_page == Page::Rx) {
      changed(), save();
      return go(Page::Rx);
    }
    break;
  }
  default: return;
  }
  changed(), save();
}

void App::save() {
  _unsaved = false;
  if (const std::string w = _set.save(); !w.empty())
    _toast.show("not kept: " + w, 4000);
}

App::~App() {
  if (_unsaved)
    _radio.stop(), save(); // (first off the air)
}

void App::hear(double dt) {
  Ear::Now n;
  n.rx = _page == Page::Rx, n.state = _radio.state, n.error = !_radio.error.empty(), n.sticks = _radio.sticks, n.aux1 = _radio.ch[4] > 992, n.hears = _radio.back.there, n.quality = n.rx ? _radio.link.quality : _radio.back.quality;
  for (const Sound s : _ear.step(n, dt))
    if (_set.sound)
      _speaker.play(s);
  _speaker.step(dt);
}

void App::step(const Input &in, double dt) {
  _t += dt;
  _radio.update();
  if (_radio.model != _model || _radio.state != _state)
    _model = _radio.model, _state = _radio.state, _model_at = _t;
  hear(dt);
  if (_unsaved && !sending())
    save();
  if (!sending())
    return _keys.reset();
  if (in.lost() && _set.source == "keys") // nobody could disarm it any more
    return _radio.tell("mode off");
  if (_radio.state == "sending")
    _keys.step(in, dt);
  else
    _keys.reset(); // (not armed, nor any throttle, before it is on the air)
  if (_set.source != "keys")
    return;
  if (const std::string l = _keys.line(); l != _line || _t - _told >= 0.018) // (what is new at once)
    _radio.tell(l), _line = l, _told = _t;
}

void App::draw_sticks(Canvas &c) {
  // mode 2: the left stick is yaw (4) and throttle (3), the right one roll (1) and pitch (2)
  const auto stick = [&](int x, int h, int v, const char *name) {
    constexpr int kSize = 80, kTop = 20;
    c.frame(x, kTop, kSize, kSize, kGrid);
    c.hline(x + 1, kTop + kSize / 2, kSize - 2, kGrid), c.vline(x + kSize / 2, kTop + 1, kSize - 2, kGrid);
    const auto at = [](int ch) { return (std::clamp(ch, 172, 1811) - 172) * (kSize - 9) / 1639; };
    if (_radio.sticks)
      c.fill(x + 1 + at(_radio.ch[h]), kTop + kSize - 8 - at(_radio.ch[v]), 7, 7, kTrace);
    c.text(x, kTop + kSize + 2, name, kDim);
    char b[32];
    std::snprintf(b, sizeof b, "%4d %4d", _radio.ch[h], _radio.ch[v]);
    c.text(x, kTop + kSize + 14, _radio.sticks ? b : "   -    -", _radio.sticks ? kText : kDim);
  };
  stick(6, 3, 2, "yaw thr"), stick(98, 0, 1, "roll pitch");
  // AUX2 to AUX8: low, middle, high
  c.text(190, 114, "AUX", kDim);
  for (int i = 0; i < 7; i++) {
    const int x = 212 + 14 * i, v = _radio.ch[5 + i], up = std::clamp((v - 172) * 9 / 1639, 0, 9);
    c.frame(x, 113, 9, 12, kGrid);
    if (_radio.sticks)
      c.fill(x + 1, 122 - up, 7, 2, kTrace);
  }
}

void App::draw_ports(Canvas &c) {
  int x = c.text(4, 131, "USB ", kDim);
  const std::string &u = _radio.usb;
  x = c.text(x, 131, u == "ready" ? "connected" : u == "idle" ? "no computer" : "not there", u == "ready" ? kOk : kDim);
  if (_radio.usb_in)
    x = c.text(x, 131, " in", kTrace);
  x = c.text(170, 131, "UART ", kDim);
  const std::string baud = std::to_string(_set.uart_baud);
  x = c.text(x, 131, !_set.uart ? "off" : _radio.uart == "failed" ? "failed" : baud, !_set.uart ? kDim : _radio.uart == "failed" ? kErr : _radio.uart == "ready" ? kOk : kDim);
  x = c.text(x, 131, _radio.top_words(_set.top), _radio.top == "on" ? kOk : _radio.top.empty() || _radio.top == "off" ? kDim : kErr);
  if (_radio.uart_in)
    c.text(x, 131, " in", kTrace);
}

void App::draw(Canvas &c) {
  const bool rx = _page == Page::Rx, bad = !_radio.error.empty();
  const std::string &s = _radio.state;
  c.clear(kBg);
  c.fill(0, 0, kScreenW, 16, kPanel);
  int x = c.text(4, 0, "RECEIVE", rx ? kText : kGrid, Font::Big);
  c.text(x + 12, 0, "TRANSMIT", rx ? kGrid : kText, Font::Big);
  const std::string st = _typing ? "" : bad ? "stopped" : s == "sending" ? "ON THE AIR" : !rx && s == "off" ? "not sending" : s == "other" ? "OTHER MODEL" : s == "locked" && _radio.answering.on ? "ANSWERING" : s == "locked" && _radio.answering.why ? "NO ANSWERS" : s;
  c.text(kScreenW - 4 - Canvas::text_w(st), 2, st, bad || s == "sending" ? kErr : s == "locked" ? (_radio.answering.why ? kErr : kOk) : kWarn);
  const auto message = [&](const std::string &a, const std::string &b) {
    draw_box(c, 8, 24, kScreenW - 16, 96);
    const int y = draw_wrapped(c, 16, 30, kScreenW - 32, a, kText, 118);
    draw_wrapped(c, 16, y + 4, kScreenW - 32, b, kDim, 118);
  };
  const std::string elrs = "X ELRS " + std::to_string(_set.version);
  std::string k1 = rx ? "Tab transmit  P phrase  Esc Esc exit" : "Enter SEND  Tab receive  P phrase", k2 = std::string("U UART on/off  B baud rate  E top conn.  M ") + (_set.sound ? "mute" : "unmute");
  if (rx)
    k2 = _set.answer ? "T ANSWERS  V " + std::to_string(_set.stages) + "/8  " + elrs + "  U B E UART  M " + (_set.sound ? "mute" : "unmute") : "T answer the radio  " + elrs + "  U B E UART  M " + std::string(_set.sound ? "mute" : "unmute");
  char b[64];
  if (_typing) {
    draw_box(c, 8, 24, kScreenW - 16, 96);
    c.text(16, 30, "Binding phrase", kText);
    std::string shown = _typed + "_"; // (its end, when it is longer than the box)
    while (Canvas::text_w(shown, Font::Big) > kScreenW - 32)
      shown.erase(0, 1);
    c.text(16, 48, shown, kHold, Font::Big);
    draw_wrapped(c, 16, 74, kScreenW - 32, "As it was set in the ExpressLRS configurator. Capitals count. One phrase for both pages.", kDim, 118);
    k1 = _set.phrase.empty() ? "Enter use it  Esc exit" : "Enter use it  Esc keep the old one", k2.clear();
  } else if (bad) {
    message(_radio.error, "");
    k1 = "Enter again  Tab other page  Esc Esc exit";
  } else if (rx && s == "other") {
    message("The radio is there, but for model " + std::to_string(_radio.model) + ".", "Its Model Match is on, and that model has not been accepted here: its sticks go nowhere. If it is the right one, press A.");
    k1 = "A ACCEPT this model  Tab transmit  P phrase";
  } else if (rx && s != "locked") {
    s == "searching" ? message("Listening for the radio...", _set.answer ? "It will answer it. The real receiver must have no power: two that answer disturb each other." : "ExpressLRS " + std::to_string(_set.version) + ".x, 2.4 GHz, 50 to 500 Hz. Take the battery out of anything else that is bound to it.")
                     : message("Turning the board's Wi-Fi chip into a radio...", "The board has no Wi-Fi until this app is left.");
  } else if (rx) {
    draw_sticks(c);
    std::snprintf(b, sizeof b, "%d%%", _radio.link.quality);
    c.text_scaled(190, 18, b, _radio.link.quality >= 90 ? kOk : _radio.link.quality >= 60 ? kWarn : kErr, 2);
    int y = 52;
    const auto row = [&](const char *name, const char *v, Px col = kText) { c.text(190, y, name, kDim), c.text(238, y, v, col), y += 13; };
    std::snprintf(b, sizeof b, "~%.0f dBm", _radio.link.dbm), row("level", b);
    std::snprintf(b, sizeof b, "%llu/%llu", _radio.link.sent - _radio.link.read, _radio.link.sent), row("lost", b);
    std::snprintf(b, sizeof b, !_set.answer ? "%d Hz" : _radio.link.tlm ? "%d Hz, 1:%d" : "%d Hz, never", _radio.link.rate, _radio.link.tlm); // (and how often the radio lets it answer)
    _radio.answering.why ? row("rate", _radio.answering.why, kErr) : row("rate", b, _set.answer && !_radio.link.tlm ? kWarn : kText);
    const bool armed = _radio.sticks && _radio.ch[4] > 992;
    row("AUX1", armed ? "ARMED" : "disarmed", armed ? kErr : kText);
    if (_radio.model >= 0)
      k1 = "Tab transmit  P phrase  A not model " + std::to_string(_radio.model) + "  Esc Esc exit";
  } else if (s == "off" || s == "starting") {
    const char *from = _set.source == "keys" ? "this keyboard" : _set.source == "usb" ? "the USB serial port (CRSF)" : "the UART (CRSF)";
    std::snprintf(b, sizeof b, "Sticks from %s, for ExpressLRS %d.x.", from, _set.version);
    s == "off" ? message(b, "Whatever is bound to this phrase will obey. Take the propellers off, and try its failsafe first. A radio with this phrase must be off.")
               : message("Turning the board's Wi-Fi chip into a radio...", "");
    std::snprintf(b, sizeof b, "O sticks  R %d Hz  V %d/8  T telemetry %s  %s", _set.rate, _set.stages, _set.answers ? "on" : "off", elrs.c_str()), k2 = b, k1 += "  U B E UART";
    if (s == "starting")
      k1 = "Esc STOP", k2.clear();
  } else {
    draw_sticks(c);
    const bool armed = _radio.sticks && _radio.ch[4] > 992;
    c.text_scaled(190, 18, s == "waiting" ? "WAIT" : armed ? "ARMED" : "SAFE", s == "waiting" ? kWarn : armed ? kErr : kOk, 2);
    int y = 52;
    const auto row = [&](const char *name, const std::string &v, Px col = kText) { c.text(190, y, name, kDim), c.text(232, y, v, col), y += 13; };
    // What the model says takes the first two rows
    const auto volts = RadioClient::battery(_radio.flight, _radio.now), mode = RadioClient::mode(_radio.flight, _radio.now), sats = RadioClient::satellites(_radio.flight, _radio.now);
    if (s == "sending" && !volts.text.empty())
      row("batt", volts.text, volts.news ? kText : kDim);
    else
      row("from", _set.source == "keys" ? "keys" : _set.source == "usb" ? "USB" : "UART");
    if (s == "waiting") {
      draw_wrapped(c, 190, y, 126, _radio.sticks ? "Switch AUX1 off (disarm) to begin" : "for sticks to come in", kWarn, 112);
    } else {
      if (!(mode.text + sats.text).empty() && _radio.tx.temp < 70) {
        const int after = mode.text.empty() ? 232 : c.text(232, y, mode.text + " ", mode.news ? kText : kDim);
        c.text(after, y, sats.text, sats.news ? kText : kDim), row("model", "");
      } else
        row("chip", std::to_string(_radio.tx.temp) + " C, " + std::to_string(_radio.tx.seconds) + " s", _radio.tx.temp >= 75 ? kErr : kText);
      if (_radio.tx.silent)
        row("", "NO STICKS", kErr);
      else
        row("sent", std::to_string(_set.rate) + " Hz, " + std::to_string(_set.stages) + "/8");
      const auto &a = _radio.back; // how the receiver hears us
      row("heard", !_set.answers ? "not asked" : !a.there ? "no answer" : !a.fits ? "OTHER MODEL" : std::to_string(a.quality) + "%, " + std::to_string(a.dbm) + " dBm", !_set.answers ? kDim : a.there && !a.fits ? kErr : !a.there || a.quality < 60 ? kWarn : kOk);
    }
    k1 = "Esc STOP", k2.clear();
    if (_set.source == "keys")
      k1 = "Esc STOP  Space DISARM  Enter 1 s: arm", k2 = "WS thr AD yaw IK pitch JL roll 234 aux";
  }
  if (!_typing)
    draw_ports(c);
  c.text(4, 145, k1, kText), c.text(4, 158, k2, kDim);
  _toast.draw(c, 60);
}

} // namespace app
