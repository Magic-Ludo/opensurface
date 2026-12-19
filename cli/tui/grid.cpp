#include "grid.hpp"

#include <algorithm>

#include <FL/fl_utf8.h>

namespace opensurface_cli::tui {

std::vector<std::string> utf8Glyphs(const std::string& s) {
  std::vector<std::string> out;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    size_t n = 1;
    if (c >= 0xF0) n = 4;
    else if (c >= 0xE0) n = 3;
    else if (c >= 0xC0) n = 2;
    if (i + n > s.size() || !std::all_of(s.begin() + i + 1, s.begin() + i + n, [](unsigned char ch) {
          return (ch & 0xC0) == 0x80;
        })) n = 1;
    out.push_back(s.substr(i, n));
    i += n;
  }
  return out;
}

int glyphColumns(const std::string& glyph) {
  int length = 0;
  const unsigned code = fl_utf8decode(glyph.data(), glyph.data() + glyph.size(), &length);
  if (length != static_cast<int>(glyph.size()) || (length == 1 && code >= 0x80)) return -1;
  if (code >= 0x1F300 && code <= 0x1FAFF) return 2;
  return fl_wcwidth_(code);
}

void Grid::put(int x, int y, const std::string& glyph, Attr attr) {
  if (x < 0 || y < 0 || x >= w || y >= h) return;
  if (x > 0 && at(x, y).glyph.empty()) at(x - 1, y) = Cell{};
  if (x + 1 < w && at(x + 1, y).glyph.empty()) at(x + 1, y) = Cell{};
  at(x, y) = Cell{glyph, attr};
}

void Grid::text(int x, int y, const std::string& s, Attr attr) {
  if (y < 0 || y >= h) return;
  int cx = x;
  int previous = -1;
  for (const auto& glyph : utf8Glyphs(s)) {
    const int columns = glyphColumns(glyph);
    if (columns == 0) {
      if (previous >= 0) at(previous, y).glyph += glyph;
      continue;
    }
    const int occupied = std::max(1, columns);
    if (cx + occupied > w) break;
    if (cx >= 0) {
      put(cx, y, columns < 0 ? " " : glyph, attr);
      if (columns == 2) put(cx + 1, y, "", attr);
      previous = cx;
    }
    cx += occupied;
  }
}

void Grid::fill(int x, int y, int width, int height, Attr attr) {
  for (int yy = y; yy < y + height; ++yy)
    for (int xx = x; xx < x + width; ++xx)
      if (xx >= 0 && yy >= 0 && xx < w && yy < h) at(xx, yy).attr = attr;
}

std::vector<std::string> gridText(const Grid& g) {
  std::vector<std::string> rows;
  for (int y = 0; y < g.h; ++y) {
    std::string row;
    for (int x = 0; x < g.w; ++x) row += g.at(x, y).glyph;
    while (!row.empty() && row.back() == ' ') row.pop_back();
    rows.push_back(row);
  }
  return rows;
}

std::string gridString(const Grid& g) {
  std::string out;
  for (auto& r : gridText(g)) { out += r; out += '\n'; }
  return out;
}

}  // namespace opensurface_cli::tui
