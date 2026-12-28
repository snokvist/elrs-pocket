// SPDX-License-Identifier: GPL-2.0-only
// The Cardputer Zero's keyboard (evdev, grabbed so that the launcher behind us does not see the keys): presses, and which keys are
// down now. And a FIFO of key names in its place, for tests: "tab" is a press, "+w" a key going down, "-w" up, "type:abc" types.
#pragma once

#include <bitset>
#include <string>
#include <vector>

#include <linux/input-event-codes.h>

namespace app {

struct Press {
  int code = 0;        // KEY_...
  char ch = 0;         // what it types; 0: nothing
  bool repeat = false; // the key is being held
};

class Input {
public:
  ~Input();
  // kbd: an evdev path, "auto" (the device named tca8418*) or "" (none). Returns what failed, or ""
  std::string open(const std::string &kbd, const std::string &fifo);
  std::vector<Press> poll();                                                         // since the last call; never waits
  bool held(int code) const { return _down[static_cast<size_t>(code)]; }
  bool lost() const { return _lost; } // the keyboard was there and is gone
  bool shift() const { return held(KEY_LEFTSHIFT) || held(KEY_RIGHTSHIFT); }

private:
  int _fd = -1, _fifo = -1;
  bool _lost = false;
  std::string _fifo_path, _line;
  std::bitset<KEY_CNT> _down;
  void word(const std::string &w, std::vector<Press> &out);
};

char typed(int code, bool shift); // a US keyboard's; '\b': backspace

} // namespace app
