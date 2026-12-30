// SPDX-License-Identifier: GPL-2.0-only
// ExpressLRS packets to and from CRSF channels, version 3 or 4 ("ota": elrs_follow.h says what else is different). The packet's own coding is fpvNOW's (third_party/fpvnow); here is what lies on either
// side of it: which channel is where in the packet, and, for the transmitter, the packet as the chip wants it.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "crsf.h"
#include "elrs.h"
#include "elrs_follow.h"

// A stick packet's channels. Four sticks and AUX1 are in every packet, AUX2 to AUX8 come in turns.
// Version 4 says "armed" by itself, and the radio may take it from another switch than AUX1: it is channel 14 then.
// At the rates with 13 bytes AUX1 is a channel as any other there
class Unpacker {
public:
  explicit Unpacker(int ota = 3) : _ota(ota) {}
  // nonce: the link's packet counter; ratio: 1 packet in so many is telemetry (0: none); seed: the link's.
  // True: every channel is known, and out holds them. Until each switch has been heard once it says false: a switch must not be guessed.
  // One packet alone neither arms nor disarms: a damaged one can pass its CRC of 14 bits by chance, and none of it is true then. The first that says something
  // else of AUX1 than what is known is held, all of it, and it says false; the next one with sticks says whether it counts.
  // hybrid: Follower::Status::switches. (In version 3 the packet itself shows it)
  bool packet(const uint8_t *b, uint8_t nonce, int ratio, uint16_t seed, crsf::Channels &out, bool hybrid = true);
  // The same for one of 13 bytes. sixteen: the link sends 16 channels in turns (Follower::Status::switches), not 8 or 12. Only a sync packet
  // says which it is, and a radio can be set to another while it sends: what does not look like the last one's is not handed on before the next one.
  // One alone neither arms nor disarms here either. In version 4 that is "armed", and AUX1 when it has moved far. There only links with 8 channels are read.
  bool full(const uint8_t *b, bool sixteen, crsf::Channels &out);
  void sync(bool sixteen); // a sync packet has come, and says this: call it before full()'s next
  void forget() { _known = _heard = _row = _told = 0, _both = _doubt = _turning = false, _ch = crsf::at_rest(); } // the link is lost. (The next one can be at a rate that does not send them all)

private:
  bool take(const uint8_t *b, uint8_t nonce, int ratio, uint16_t seed, crsf::Channels &out);
  bool take_full(const uint8_t *b, crsf::Channels &out);
  int _ota;
  bool _hybrid = true;
  crsf::Channels _ch = crsf::at_rest();
  std::array<uint8_t, studio::elrs::kFullBytes> _held{}; // if _turning: packet()'s, or full()'s
  uint8_t _held_nonce = 0;
  bool _turning = false;
  unsigned _known = 0, _heard = 0, _row = 0;            // _heard, _row: full()'s packets; those of the first set in a row
  unsigned _told = 0;                                   // sync packets in a row that say another number of channels
  bool _sixteen = false, _both = false, _doubt = false; // _both: the second set has come since the last sync packet
};

// ExpressLRS's version, 3 or 4. In 4 the sync channel is another, the CRC's seed has the version in it, the CRC of every packet but a sync packet takes in the link's
// packet counter, and a sync packet has other fields
inline int sync_channel(int ota) { return ota == 4 ? studio::elrs::kSyncChannel4 : studio::elrs::kSyncChannel; }
// What the CRC of a sync packet begins with: all 16 bits, at the rates with 13 bytes; at the others the low 14 (link_seed)
inline uint16_t seed16(const studio::elrs::Uid &u, int ota = 3) { return static_cast<uint16_t>((u[4] << 8 | u[5]) ^ (ota == 4 ? 4 << 8 : 3)); }
// A rate's number in version 4's sync packets
inline int rate_number4(int rate_hz) { return rate_hz == 500 ? 29 : rate_hz == 333 ? 28 : rate_hz == 250 ? 27 : rate_hz == 150 ? 24 : rate_hz == 100 ? 23 : 21; }
uint16_t link_seed(const studio::elrs::Uid &uid, int ota = 3);
// Can a packet with sticks be the receiver's answer? In version 4 that has the type, the channel and the checksum of one. The follower tells them apart by their time
// and by the telemetry ratio, and for certain neither does: a receiver can be late, and miss what the ratio is now. But an answer always has an even number, which is in its
// checksum: what has an odd one is the radio's. So are sync packets
inline bool surely_the_radio(const studio::elrs::Follower::Slot &s, int ota) { return s.ok && (ota == 3 || s.nonce % 2 || s.type == studio::elrs::kSync); }

// The rates it can send at. 100 and 333 Hz are ExpressLRS's "Full" ones: packets of 13 bytes, nine channels in each
constexpr int kRates[] = {50, 100, 150, 250, 333, 500};
inline bool is_full(int rate_hz) { return rate_hz == 100 || rate_hz == 333; }

// How often ExpressLRS leaves a packet out by itself, for the receiver to answer in: one in so many
int usual_ratio(int rate_hz);
// What an answer (8 or 13 bytes, their CRC checked) says about how the receiver hears us. False: it is about something else
bool link_of(const uint8_t *b, bool full, crsf::Both &out, int ota = 3);

// What the receiver's flight controller says, a CRSF frame at a time, comes in pieces: 5 bytes in an answer, at the "Full" rates 10, or 6 beside how it hears us
// (in version 4 at the others 1).
// They have numbers from 1 on, the last one 0. The receiver says the same piece until the stick packets tell it that it has come: by a bit that is
// turned over with each. When it does not get on it says so (the highest number), and both begin anew
class Pieces {
public:
  explicit Pieces(bool full, int ota = 3) : _full(full), _ota(ota) {}
  bool take(const uint8_t *b, crsf::Frame &whole); // an answer, its CRC checked. True: whole is a frame, for the radio
  void take_data(const uint8_t *b); // the same the other way: a radio's packet of kData for its receiver, its CRC checked. Only turned() comes of it
  bool turned() const { return _turned; }          // for Packer::confirm()

private:
  bool _full;
  int _ota;
  bool _turned = false;
  int _next = 1;
  size_t _last = 0; // where in _f the last piece begins
  crsf::Frame _f;
  bool piece(int number, int most, const uint8_t *from, const uint8_t *to); // true: _f is whole
};

// The other side of Pieces: frames to the radio, a piece in each answer that has room for one. When a piece may be said again, and when the next one, the
// bit in the radio's stick packets says; and as an answer is made some ms before its time, that bit counts only in packets from after it
class Teller {
public:
  void give(const crsf::Frame &f); // the newest of a kind counts: one that has not begun yet makes room for it
  void forget() { _frames.clear(), _bit = -1, begin(); } // another link
  bool wants(uint64_t at) const { return !_frames.empty() && _bit >= 0 && (!_said || (_again && at > _said)); }
  int say(uint64_t at, uint8_t *to, size_t room); // the piece, for the answer at that sample; returns its number
  void heard(uint64_t at, bool bit); // in the stick packet at that sample

private:
  std::deque<crsf::Frame> _frames;
  size_t _from = 0, _size = 0; // the piece, in the first of them
  int _number = 1, _tries = 0;
  int _bit = -1;               // as last heard; -1: not yet
  bool _wait = false;          // how it will be when the piece has come
  uint64_t _said = 0;          // when it was said last; 0: not yet
  bool _again = false;         // it has not come
  void begin() { _from = _size = 0, _number = 1, _tries = 0, _said = 0, _again = false; }
};

// A transmitter's packets. "Hybrid" switches; at the "Full" rates 8 channels and AUX1.
class Packer {
public:
  // ratio: one packet in so many (2, 4 .. 128) is left out, for the receiver to answer in; 0: none. Throws std::runtime_error for a rate that is none of kRates
  explicit Packer(const std::string &phrase, int rate_hz = 50, int ratio = 0, int ota = 3);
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
  void answer(uint8_t *b, int channel, unsigned count, Packet &p) { words(b, channel, count, p); } // a receiver's: bytes without their CRC; count: the link's packet counter
  // What the chip puts packets together from
  static void tones(std::vector<uint32_t> &lib, std::vector<uint8_t> &pick);

private:
  void words(uint8_t *bytes, int channel, unsigned count, Packet &p); // sets the CRC
  void sync(uint8_t *bytes, uint8_t index, unsigned k, int rate_hz) const;
  int channel(unsigned k) const { return _seq[(k - _first) / static_cast<unsigned>(_m.hop_every) % studio::elrs::kHopLength]; }
  const studio::elrs::Mode &_m;
  const int _ratio, _ota;
  unsigned _first = 0;
  bool _turned = false;
  const studio::elrs::Uid _uid;
  const uint16_t _seed;
  const std::array<uint8_t, studio::elrs::kHopLength> _seq;
  std::map<int, int> _los;
  std::vector<int> _order;
};

// What a receiver answers the radio: how well it hears it, that what the radio has for it has come, and what its flight controller says
class Answerer {
public:
  struct How {
    int dbm = -100, quality = 0; // the radio's packets here
  };
  explicit Answerer(const std::string &phrase, int ota = 3) : _phrase(phrase), _ota(ota), _pack(std::make_unique<Packer>(phrase, 50, 0, ota)) {}
  const std::vector<int> &los() const { return _pack->los(); }
  void rate(int rate_hz); // a link at this rate has begun
  Packer::Head head() const { return _pack->head(); }
  // Each of the radio's packets, by the sample it began at. ratio, wide: Follower::Status::tlm_ratio, !switches
  void heard(uint64_t at, const uint8_t *b, uint8_t nonce, int ratio, bool wide);
  void say(const crsf::Frame &f) { _teller.give(f); }
  void answer(uint64_t at, int channel, uint8_t nonce, const How &how, uint8_t *bytes, Packer::Packet &p);

private:
  std::string _phrase;
  int _ota;
  std::unique_ptr<Packer> _pack;
  std::unique_ptr<Pieces> _data;
  Teller _teller;
  bool _told = false;      // the last answer said how well it hears
  bool _confirmed = false; // Pieces::turned() as last said
};
