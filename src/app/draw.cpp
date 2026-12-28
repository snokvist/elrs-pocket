// SPDX-License-Identifier: GPL-2.0-only
#include "draw.h"

#include <algorithm>

namespace app {

void draw_box(Canvas &c, int x, int y, int w, int h) {
  c.fill(x, y, w, h, kPanel);
  c.frame(x, y, w, h, kDim);
}

int draw_wrapped(Canvas &c, int x, int y, int w, const std::string &s, Px fg, int y_end) {
  const size_t per = static_cast<size_t>(std::max(1, w / Canvas::text_w("m")));
  std::string line;
  const auto flush = [&] {
    if (!line.empty() && y + 12 <= y_end)
      c.text(x, y, line, fg), y += 13;
    line.clear();
  };
  for (size_t i = 0; i < s.size();) {
    size_t e = s.find(' ', i);
    if (e == std::string::npos)
      e = s.size();
    std::string word = s.substr(i, e - i);
    if (!line.empty() && line.size() + 1 + word.size() > per)
      flush();
    for (; line.empty() && word.size() > per; word.erase(0, per)) { // (a word longer than a line: split)
      line = word.substr(0, per);
      flush();
    }
    line += (line.empty() ? "" : " ") + word;
    i = e + 1;
  }
  flush();
  return y;
}

void Toast::show(const std::string &s, int ms) {
  _s = s;
  _until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
}

void Toast::draw(Canvas &c, int y) const {
  if (std::chrono::steady_clock::now() >= _until)
    return;
  const int w = Canvas::text_w(_s) + 8, x = (c.w() - w) / 2;
  draw_box(c, x, y, w, 15);
  c.text(x + 4, y + 2, _s, kText);
}

} // namespace app
