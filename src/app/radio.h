// SPDX-License-Identifier: GPL-2.0-only
// The radio program (src/radio/main.cpp) as the app sees it: started once, told what to do, and what it says.
#pragma once

#include <string>
#include <sys/types.h>

namespace app {

class RadioClient {
public:
  ~RadioClient() { stop(); }
  void start(const std::string &radio);   // the socket of its service; or a program to run (the tests)
  void stop();                            // the end of its input is its end; the Wi-Fi comes back some 5 s later, by itself
  bool running() const { return _out >= 0; }
  void tell(const std::string &line);     // never waits
  void update();

  std::string state, error; // error: of the last thing that failed, until something works again
  int ch[12] = {992, 992, 172, 992, 191, 191, 191, 191, 191, 191, 191, 191};
  bool sticks = false;      // ch is from this session
  int model = -1;           // the radio's, by its Model Match, while state is "locked" or "other"; -1: that is off
  struct {
    int rate = 0, quality = 0, tlm = 0, gain = 0, channel = 0;
    unsigned long long read = 0, sent = 0;
    double ppm = 0, dbm = 0, cfo = 0;
  } link;
  struct {
    int seconds = 0, silent = 0, temp = 0;
  } tx;
  struct { // while receiving
    bool on = false;           // it answers the radio, and has just done so
    const char *why = nullptr; // why it does not any more
    unsigned sent = 0;
    double at = -1e9;          // when it said so last
  } answering;
  struct { // while sending: what the receiver answers
    bool there = false; // it hears us
    int fits = 1;       // 0: but it is set to another model, and hands nothing on
    int quality = 0, dbm = 0, snr = 0, down_quality = 0, down_dbm = 0;
  } back;
  struct Flight { // what its flight controller says, and when it came (-1e9: never)
    double volts = 0, amps = 0, battery_at = -1e9, gps_at = -1e9, mode_at = -1e9;
    int mah = 0, percent = 0, satellites = 0, kmh = 0, metres = 0;
    std::string mode;
  } flight;
  double now = 0; // at the last update(), as flight's times
  std::string usb = "none", uart = "off", top; // ports.h; top "": not known (yet)
  bool usb_in = false, uart_in = false;

  // What the page says of the top connector: " TOP" while its 5 V are on or going to be, " no TOP" if they are wanted and not there, else ""
  const char *top_words(bool want) const { return top == "on" || (want ? (top.empty() && running()) || top == "off" : top == "failed") ? " TOP" : want ? " no TOP" : ""; }
  // The page's words for these. It comes every few seconds: after 20 s it is no news any more, after a minute it is gone ("")
  struct Said {
    std::string text;
    bool news = false;
  };
  static Said battery(const Flight &f, double now), mode(const Flight &f, double now), satellites(const Flight &f, double now);

private:
  pid_t _pid = -1;
  int _in = -1, _out = -1;
  std::string _line, _unsaid; // what has come of the next line; and what is still to be told
  double _came = 0; // when ch did
  void take(const std::string &l);
  void connect(const std::string &path);
  void say();
};

} // namespace app
