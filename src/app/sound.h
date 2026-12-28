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
    bool hears = false;          // while sending: the receiver answers
    int quality = 0;             // of the link, %: the radio's here, or ours as the receiver has it
  };
  std::vector<Sound> step(const Now &n, double dt);

private:
  Now _was;
  bool _first = true, _lost = false; // _lost: there was a link on this page (TRANSMIT: since it is on the air), and it went
  bool _armed = false, _new = true;  // the last word about it; no channels yet since the link is there
  enum class Why { None, NoSticks, Switch } _why = Why::None, _said = Why::None; // it waits, told to send
  double _in = 0, _low = 0, _since = 0; // seconds in this state; since it said "low"; that it waits for the same
  double _up = 0;                    // since there is a link
};

std::string word(Sound s);         // the file with what EdgeTX says, or ""
std::vector<short> tones(Sound s); // 24000 a second. For those without a word, and should its file not be there

class Speaker {
public:
  explicit Speaker(std::string words) : _words(std::move(words)) {} // the folder
  ~Speaker() { quiet(false); }
  void play(Sound s);            // after those that are not over yet (armed and disarmed: before the others that wait); one still to come about the same thing is no news any more
  void step(double dt);          // never waits
  bool playing() const { return _pid > 0; }
  bool none() const { return _none; } // there is no pw-play
  void quiet(bool now = true);   // forgets what is still to come; now: also what is being heard

private:
  const std::string _words;
  std::deque<Sound> _next;
  Sound _now = Sound::End;       // what _pid plays
  pid_t _pid = -1;
  double _t = 0;
  bool _none = false, _word = false; // _word: _pid plays a file, and is to end by itself
  void begin(Sound s, bool words = true);
};

} // namespace app
