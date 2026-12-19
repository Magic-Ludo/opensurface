// tui/grid - a pure cell grid: the view builds it, the terminal draws it, tests compare it as text.
#pragma once
#include <string>
#include <vector>

namespace opensurface_cli::tui {

struct Attr {
  bool bold = false;
  bool reverse = false;
  bool dim = false;
  int fg = -1;  // ANSI foreground code (32, 33, 31...), -1 = default; ignored when color is off
  bool operator==(const Attr&) const = default;
};

struct Cell {
  std::string glyph = " ";  // Empty only in the second column of a wide glyph.
  Attr attr;
};

struct Grid {
  int w = 0;
  int h = 0;
  std::vector<Cell> cells;  // row-major, w*h
  Grid() = default;
  Grid(int width, int height) : w(width), h(height), cells(static_cast<size_t>(width * height)) {}
  Cell& at(int x, int y) { return cells[static_cast<size_t>(y * w + x)]; }
  const Cell& at(int x, int y) const { return cells[static_cast<size_t>(y * w + x)]; }
  void put(int x, int y, const std::string& glyph, Attr attr = {});
  void text(int x, int y, const std::string& s, Attr attr = {});
  void fill(int x, int y, int width, int height, Attr attr);
};

// The grid as plain text rows (right-trimmed), for tests and text captures.
std::vector<std::string> gridText(const Grid& g);
std::string gridString(const Grid& g);

// Splits UTF-8 text into one string per code point (invalid bytes become single-byte glyphs).
std::vector<std::string> utf8Glyphs(const std::string& s);
int glyphColumns(const std::string& glyph);

}  // namespace opensurface_cli::tui
