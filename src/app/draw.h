// SPDX-License-Identifier: GPL-2.0-only
// Colours, boxes, wrapped text, and the message that goes away by itself.
#pragma once

#include <chrono>
#include <string>

#include "fb.h"

namespace app {

constexpr int kScreenW = 320, kScreenH = 170;
const Px kBg = rgb(0, 0, 0), kPanel = rgb(18, 22, 30), kGrid = rgb(40, 48, 60), kDim = rgb(110, 120, 135), kText = rgb(225, 230, 235), kTrace = rgb(80, 200, 255),
         kHold = rgb(255, 210, 60), kWarn = rgb(255, 170, 40), kErr = rgb(255, 80, 70), kOk = rgb(90, 220, 120);

void draw_box(Canvas &c, int x, int y, int w, int h); // a framed panel
// s word-wrapped into lines at most w px wide from y down, while above y_end; returns the y after it
int draw_wrapped(Canvas &c, int x, int y, int w, const std::string &s, Px fg, int y_end = kScreenH);

class Toast {
public:
  void show(const std::string &s, int ms = 2500);
  void draw(Canvas &c, int y) const; // centred box, top at y, while it lasts

private:
  std::string _s;
  std::chrono::steady_clock::time_point _until{};
};

} // namespace app
