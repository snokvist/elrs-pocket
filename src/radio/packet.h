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
  void forget() { _known = 0; } // the link is lost

private:
  crsf::Channels _ch = crsf::at_rest();
  unsigned _known = 0;
};

uint16_t link_seed(const studio::elrs::Uid &uid);

// A 50 Hz transmitter's packets, "hybrid" switches, no telemetry.
class Packer {
public:
  explicit Packer(const std::string &phrase);
  const studio::elrs::Mode &mode() const { return _m; }
  bool mirrored() const { return !(_uid[5] & 1); } // its chirps run the other way ("InvertIQ" is the UID's last bit)
  const std::vector<int> &los() const { return _order; } // the oscillator's frequencies, MHz: a packet names one by its place
  // Number k: its 8 bytes, and its 64 words for the chip (chip/tx/tx.c). A sync packet at each pass of the sync channel
  void packet(unsigned k, const crsf::Channels &c, uint8_t *bytes, uint32_t *words);
  // What the chip puts packets together from
  static void tones(std::vector<uint32_t> &lib, std::vector<uint8_t> &pick);

private:
  const studio::elrs::Mode &_m;
  const studio::elrs::Uid _uid;
  const uint16_t _seed;
  const std::array<uint8_t, studio::elrs::kHopLength> _seq;
  std::map<int, int> _los;
  std::vector<int> _order;
};
