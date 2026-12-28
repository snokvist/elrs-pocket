// SPDX-License-Identifier: GPL-2.0-only
// What is to be heard, as with a radio in the hands: the link comes and goes, armed, disarmed, on the air. EdgeTX's own words where it has some
// (third_party/edgetx-sounds), else tones made here. Played by pw-play (PipeWire's: ALSA's default is the HDMI socket on this board).
#pragma once

#include <deque>
#include <string>
#include <vector>

#include <sys/types.h>

namespace app {

enum class Sound { Connected, Recovered, Lost, Low, Critical, Armed, Disarmed, Switch, Error, Begin, End, NoSticks };

// When: from what the page shows, some 100 times a second
class Ear {
public:
  struct Now {
    bool rx = true;              // the page
    std::string state;           // the radio program's
    bool error = false;
    bool sticks = false, aux1 = false; // channels are there; the fifth of them
    int quality = 0;             // of the link, %, while receiving
  };
  std::vector<Sound> step(const Now &n, double dt);

private:
  Now _was;
  bool _first = true, _warned = false, _lost = false; // _lost: there was a link on this page
  int _aux1 = -1;                // -1: not known, since there is no link
  double _in = 0, _low = 0;      // seconds in this state; since it said "low"
};

std::string word(Sound s);         // the file with what EdgeTX says, or ""
std::vector<short> tones(Sound s); // 24000 a second. For those without a word, and should its file not be there

class Speaker {
public:
  explicit Speaker(std::string words) : _words(std::move(words)) {} // the folder
  ~Speaker() { quiet(false); }
  void play(Sound s);            // after those that are not over yet
  void step(double dt);          // never waits
  void quiet(bool now = true);   // forgets what is still to come; now: also what is being heard

private:
  const std::string _words;
  std::deque<Sound> _next;
  pid_t _pid = -1;
  double _t = 0;
  bool _none = false;            // there is no pw-play
  void begin(Sound s);
};

} // namespace app
