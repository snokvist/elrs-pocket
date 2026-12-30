// SPDX-License-Identifier: GPL-2.0-only
// The app's two pages, receive and transmit, and what they share: the phrase, the serial ports, the radio program.
//
//   y 0-15     which page, and the state
//   y 20-126   the two sticks (mode 2), and beside them the link, or what is being sent
//   y 131      the serial ports
//   y 144-169  keys
#pragma once

#include <cstdint>
#include <string>

#include "draw.h"
#include "input.h"
#include "radio.h"
#include "sound.h"

namespace app {

struct Settings { // ~/.config/elrs-pocket/settings, for its owner's eyes only: the phrase is in it
  std::string phrase, source = "keys";
  int uart_baud = 420000, stages = 2, rate = 50; // rate: packets a second, to send
  int version = 3; // ExpressLRS's, 3 or 4, on both pages: the two do not hear each other
  bool top = false; // the UART on the top connector as well. That puts 5 V on a pin of it: only after E E, and not without uart
  bool uart = true, sound = true, answers = true; // answers: the receiver's, while sending (telemetry)
  bool answer = false; // while receiving: answer the radio, as a real receiver does. That is sending
  uint64_t models = 0; // bit N: with the radio's Model Match on, model N's sticks are handed on. The phrase's: another one begins without any
  std::string models_line() const; // "models none|N ..", for the radio and for the file
  void load();
  std::string save() const; // what failed, or ""
};

// Sticks from keys that are up or down. W S throttle, A D yaw, I K pitch, J L roll, with Shift the whole way; Enter held for a second
// with the throttle at 0: AUX1 on (armed); Space: off, and the throttle at 0; 2 3 4: AUX2 to AUX4.
class KeySticks {
public:
  void reset() { *this = {}; }
  void press(const Press &p); // not the repeats
  void step(const Input &in, double dt);
  std::string line() const; // "keys CH1 CH2 CH3 CH4 AUX", for the radio
  bool armed() const { return _aux & 1; }

private:
  double _roll = 0, _pitch = 0, _yaw = 0, _throttle = 0, _enter = -1; // _enter: seconds Enter has been held; < 0: it is not
  unsigned _aux = 0;
};

class App {
public:
  App(std::string radio, std::string shots, std::string words) : _speaker(std::move(words)), _command(std::move(radio)), _shots(std::move(shots)) {} // words: speaker's folder
  void begin();
  void key(const Press &p, Canvas &c);
  void step(const Input &in, double dt); // some 100 times a second
  void draw(Canvas &c);
  ~App();
  bool ended() const { return _ended; }
  const std::string &trouble() const { return _radio.error; } // what the page says is wrong, or ""

private:
  enum class Page { Rx, Tx } _page = Page::Rx;
  Settings _set;
  RadioClient _radio;
  KeySticks _keys;
  Toast _toast;
  Ear _ear;
  Speaker _speaker;
  std::string _command, _shots, _typed, _line;
  bool _typing = false, _ended = false, _unsaved = false; // _unsaved: the settings; the card can be slow, and while it sends nothing may wait for it
  double _t = 0, _esc = -10, _top = -10, _told = 0; // _esc, _top: when that key was pressed, which has to be pressed twice
  int _model = -1;       // the radio's model and state, as they have been since _model_at
  std::string _state;
  double _model_at = 0;

  bool sending() const { return _page == Page::Tx && _radio.running() && _radio.state != "off" && _radio.error.empty(); }
  void go(Page p);
  void hear(double dt);
  void orders();         // all of them, to a radio program that has just been started
  void changed();        // the settings
  void save();
  void typing(const Press &p);
  void draw_sticks(Canvas &c);
  void draw_ports(Canvas &c);
};

} // namespace app
