// SPDX-License-Identifier: GPL-2.0-only
// ExpressLRS 3.x packets to and from CRSF channels. The packet's own coding is fpvNOW's (third_party/fpvnow); here is what lies on either
// side of it: which channel is where in the packet, and, for the transmitter, the packet as the chip wants it.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "crsf.h"
#include "elrs.h"
#include "elrs_follow.h"

// A stick packet's channels. Four sticks and AUX1 are in every packet, AUX2 to AUX8 come in turns.
class Unpacker {
public:
  // nonce: the link's packet counter; ratio: 1 packet in so many is telemetry (0: none); seed: the link's.
  // True: every channel is known, and out holds them. Until each switch has been heard once it says false: a switch must not be guessed.
  bool packet(const uint8_t *b, uint8_t nonce, int ratio, uint16_t seed, crsf::Channels &out);
  // The same for one of 13 bytes. sixteen: the link sends 16 channels in turns (Follower::Status::switches), not 8 or 12. Only a sync packet
  // says which it is, and a radio can be set to another while it sends: what does not look like the last one's is not handed on before the next one.
  bool full(const uint8_t *b, bool sixteen, crsf::Channels &out);
  void sync(bool sixteen); // a sync packet has come, and says this: call it before full()'s next
  void forget() { _known = _heard = _row = _told = 0, _both = _doubt = false, _ch = crsf::at_rest(); } // the link is lost. (The next one can be at a rate that does not send them all)

private:
  crsf::Channels _ch = crsf::at_rest();
  unsigned _known = 0, _heard = 0, _row = 0;            // _heard, _row: full()'s packets; those of the first set in a row
  unsigned _told = 0;                                   // sync packets in a row that say another number of channels
  bool _sixteen = false, _both = false, _doubt = false; // _both: the second set has come since the last sync packet
};

uint16_t link_seed(const studio::elrs::Uid &uid);

// The rates it can send at. 100 and 333 Hz are ExpressLRS's "Full" ones: packets of 13 bytes, nine channels in each
constexpr int kRates[] = {50, 100, 150, 250, 333, 500};
inline bool is_full(int rate_hz) { return rate_hz == 100 || rate_hz == 333; }

// How often ExpressLRS leaves a packet out by itself, for the receiver to answer in: one in so many
int usual_ratio(int rate_hz);
// What an answer (8 or 13 bytes, their CRC checked) says about how the receiver hears us. False: it is about something else
bool link_of(const uint8_t *b, bool full, crsf::Both &out);

// What the receiver's flight controller says, a CRSF frame at a time, comes in pieces: 5 bytes in an answer, at the "Full" rates 10, or 6 beside how it hears us.
// They have numbers from 1 on, the last one 0. The receiver says the same piece until the stick packets tell it that it has come: by a bit that is
// turned over with each. When it does not get on it says so (the highest number), and both begin anew
class Pieces {
public:
  explicit Pieces(bool full) : _full(full) {}
  bool take(const uint8_t *b, crsf::Frame &whole); // an answer, its CRC checked. True: whole is a frame, for the radio
  bool turned() const { return _turned; }          // for Packer::confirm()

private:
  bool _full;
  bool _turned = false;
  int _next = 1;
  size_t _last = 0; // where in _f the last piece begins
  crsf::Frame _f;
};

// A transmitter's packets. "Hybrid" switches; at the "Full" rates 8 channels and AUX1.
class Packer {
public:
  // ratio: one packet in so many (2, 4 .. 128) is left out, for the receiver to answer in; 0: none. Throws std::runtime_error for a rate that is none of kRates
  explicit Packer(const std::string &phrase, int rate_hz = 50, int ratio = 0);
  // Number k is the link's first: it begins on the channel where receivers wait (else that can be 3 s away)
  void begin(unsigned k) { _first = k; }
  bool answer(unsigned k) const { return _ratio && (k - _first) % static_cast<unsigned>(_ratio) == 0; }
  int place(unsigned k) const { return _los.at(channel(k)); } // of number k's frequency in los()
  void confirm(bool turned) { _turned = turned; } // in all stick packets from now on: Pieces::turned()
  const studio::elrs::Mode &mode() const { return _m; }
  bool mirrored() const { return !(_uid[5] & 1); } // its chirps run the other way ("InvertIQ" is the UID's last bit)
  const std::vector<int> &los() const { return _order; } // the oscillator's frequencies, MHz: a packet names one by its place
  using Head = std::array<uint32_t, 40>; // for the chip, as chip/tx/tx.c has them
  using Packet = std::array<uint32_t, 12>;
  Head head() const;
  // Number k: its 8 or 13 bytes, and what the chip makes it from. One or two sync packets at each pass of the sync channel, two at the first ones (one at 50 Hz, which has only two packets a hop)
  void packet(unsigned k, const crsf::Channels &c, uint8_t *bytes, Packet &p);
  // A sync packet on the sync channel that says: go on at this rate. A receiver that waits at this Packer's rate goes there at once
  void announce(unsigned k, int rate_hz, Packet &p);
  // What the chip puts packets together from
  static void tones(std::vector<uint32_t> &lib, std::vector<uint8_t> &pick);

private:
  void words(uint8_t *bytes, int channel, Packet &p); // sets the CRC
  void sync(uint8_t *bytes, uint8_t index, unsigned k, int rate_hz) const;
  int channel(unsigned k) const { return _seq[(k - _first) / static_cast<unsigned>(_m.hop_every) % studio::elrs::kHopLength]; }
  const studio::elrs::Mode &_m;
  const int _ratio;
  unsigned _first = 0;
  bool _turned = false;
  const studio::elrs::Uid _uid;
  const uint16_t _seed;
  const std::array<uint8_t, studio::elrs::kHopLength> _seq;
  std::map<int, int> _los;
  std::vector<int> _order;
};
