// SPDX-License-Identifier: GPL-2.0-only
// The two serial ports the channels go out of and come in by: the USB-C one, where the board is a serial device to a computer
// (packaging/usb-serial.sh makes it), and the UART on the Grove port and the top connector. CRSF on both.
#pragma once

#include <deque>
#include <mutex>
#include <string>

#include "crsf.h"

class SerialPort {
public:
  ~SerialPort() { shut(); }
  bool open(const std::string &path, int baud); // raw, 8N1; false: error() says why
  void shut();
  bool is_open() const { return _fd >= 0; }
  int fd() const { return _fd; }
  const std::string &error() const { return _error; }
  // Never waits: a frame that does not fit is left out, and what nobody reads does not pile up. False: left out
  bool send(const crsf::Frame &f);
  bool read(crsf::Channels &c, std::vector<crsf::Frame> &says); // what has come; true: c is the newest channels in it. says: what a flight controller says, added to it

private:
  int _fd = -1;
  std::string _error;
  crsf::Parser _in;
};

class Ports {
public:
  enum Which { Usb = 0, Uart = 1 };
  Ports(std::string usb, std::string uart) : _path{std::move(usb), std::move(uart)} {}
  void uart(bool on, int baud);
  void send(const crsf::Frame &f, int but = -1); // to both; but: not to this one
  void send_to(Which w, const crsf::Frame &f); // to this one alone
  void wait(int ms);               // until something comes in, or so long. This and poll() from one thread
  void poll();                     // both inputs, and opens what can be opened; call it every few ms
  void read();                     // both inputs, now; from any thread
  double came(Which w);            // when the newest channels did
  bool newest(Which w, double max_age, crsf::Channels &c); // false: nothing within max_age seconds
  bool says(crsf::Frame &f); // the next frame from a flight controller, at either port; false: none. Those nobody asks for are dropped after a while
  // Call it before the program ends. Closing the USB port waits up to 15 s for what the computer has not read, unless there is no USB any more
  void end();
  std::string status(); // "ports USB USB_IN UART UART_IN": none | off | idle (no computer) | ready | failed, and 1 if channels come in

private:
  std::mutex _m;
  std::string _path[2];
  SerialPort _port[2];
  crsf::Channels _in[2] = {};
  double _at[2] = {-1e9, -1e9}, _tried[2] = {-1e9, -1e9};
  std::deque<crsf::Frame> _says;
  bool _uart_on = false;
  double _looked = -1e9;
  bool _host = false; // a computer is at the other end of the USB port
  int _baud = 420000;
  void keep_open();
};

double now_s();
