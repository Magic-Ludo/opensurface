// A small Markdown layout for the text components: headings, bold, italic, inline code, lists, quotes,
// code fences and rules. HTML is never interpreted: it is drawn as the text it is.
#pragma once
#include <string>
#include <vector>

#include <FL/Enumerations.H>

namespace openui_fltk::components {

class RichText {
 public:
  // `size` is the body font size; `bold` makes every span bold; `muted` uses the secondary colour.
  void set(const std::string& markdown, int size, bool bold = false, bool muted = false);
  int layout(int width);                        // wraps to `width` pixels and returns the height
  void draw(int x, int y) const;                // draws the last layout
  int naturalWidth() const;                     // widest block without wrapping
  std::vector<std::string> plain() const;       // one string per block, without the markers
  bool empty() const { return blocks_.empty(); }

 private:
  struct Span {
    std::string text;
    bool bold = false, italic = false, code = false;
  };
  struct Block {
    enum Kind { Para, Heading, Item, Quote, Code, Rule } kind = Para;
    int level = 0;       // heading level or list depth
    std::string marker;  // list bullet or number
    std::vector<Span> spans;
  };
  struct Run {
    int x, y, w, h;
    std::string text;
    Fl_Font font;
    int size;
    bool code, muted;
  };
  struct Box {
    int x, y, w, h;
    bool rule;
  };

  static void parseInline(const std::string& s, bool bold, bool italic, int depth, std::vector<Span>& out);
  Fl_Font fontOf(const Span& s, const Block& b) const;
  int sizeOf(const Block& b) const;
  int indentOf(const Block& b) const;

  std::string source_;
  int size_ = 14;
  bool bold_ = false, muted_ = false;
  std::vector<Block> blocks_;
  std::vector<Run> runs_;
  std::vector<Box> boxes_;
};

}  // namespace openui_fltk::components
