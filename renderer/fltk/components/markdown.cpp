// Markdown parsing and layout, and the MarkDownRenderer component.
#include <algorithm>
#include <cctype>

#include "component.hpp"
#include "markdown.hpp"

namespace openui_fltk::components {
namespace {

constexpr size_t kMaxSource = 40000;  // bytes of Markdown laid out; the rest is replaced by an ellipsis

bool isSpace(char c) { return c == ' ' || c == '\t'; }
bool isWord(char c) { return std::isalnum(static_cast<unsigned char>(c)) || (static_cast<unsigned char>(c) & 0x80); }
std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && isSpace(s[a])) ++a;
  while (b > a && isSpace(s[b - 1])) --b;
  return s.substr(a, b - a);
}

}  // namespace

// Emphasis, code spans, links and backslash escapes. Unmatched markers stay as text.
void RichText::parseInline(const std::string& s, bool bold, bool italic, int depth, std::vector<Span>& out) {
  std::string text;
  auto flush = [&] {
    if (!text.empty()) out.push_back({text, bold, italic, false});
    text.clear();
  };
  // A marker that found no closer once will not find one further on: this keeps the scan linear.
  std::vector<std::string> dead;
  auto isDead = [&](const std::string& m) { return std::find(dead.begin(), dead.end(), m) != dead.end(); };
  for (size_t i = 0; i < s.size();) {
    const char c = s[i];
    if (c == '\\' && i + 1 < s.size() && std::ispunct(static_cast<unsigned char>(s[i + 1]))) {
      text += s[i + 1];
      i += 2;
      continue;
    }
    if (c == '`' && !isDead("`")) {
      const size_t end = s.find('`', i + 1);
      if (end != std::string::npos) {
        flush();
        out.push_back({s.substr(i + 1, end - i - 1), bold, italic, true});
        i = end + 1;
        continue;
      }
      dead.push_back("`");
    }
    if (c == '[' && !isDead("[")) {
      const size_t mid = s.find("](", i + 1);
      const size_t end = mid == std::string::npos ? std::string::npos : s.find(')', mid + 2);
      if (end != std::string::npos) {
        // No links are followed: the label is shown with its target, so nothing is hidden.
        const std::string label = s.substr(i + 1, mid - i - 1), url = s.substr(mid + 2, end - mid - 2);
        text += label == url || url.empty() ? label : label + " (" + url + ")";
        i = end + 1;
        continue;
      }
      dead.push_back("[");
    }
    if ((c == '*' || c == '_') && depth < 6) {
      size_t n = 1;
      while (i + n < s.size() && s[i + n] == c && n < 3) ++n;
      const std::string m(n, c);
      const bool opens = i + n < s.size() && !isSpace(s[i + n]) && !(c == '_' && i > 0 && isWord(s[i - 1]));
      if (opens && !isDead(m)) {
        size_t end = s.find(m, i + n + 1);
        while (end != std::string::npos && (isSpace(s[end - 1]) || (c == '_' && end + n < s.size() && isWord(s[end + n]))))
          end = s.find(m, end + 1);
        if (end != std::string::npos) {
          flush();
          parseInline(s.substr(i + n, end - i - n), bold || n >= 2, italic || n != 2, depth + 1, out);
          i = end + n;
          continue;
        }
        dead.push_back(m);
      }
      text += m;
      i += n;
      continue;
    }
    text += c;
    ++i;
  }
  flush();
}

void RichText::set(const std::string& markdown, int size, bool bold, bool muted) {
  if (markdown == source_ && size == size_ && bold == bold_ && muted == muted_ && !blocks_.empty()) return;
  source_ = markdown;
  size_ = size;
  bold_ = bold;
  muted_ = muted;
  blocks_.clear();
  std::string src = cleanUtf8(markdown.substr(0, kMaxSource));
  if (markdown.size() > kMaxSource) src += "\xE2\x80\xA6";

  std::string pending;  // lines of the paragraph, list item or quote being collected
  Block open;
  bool has = false, fence = false;
  auto close = [&] {
    if (has) {
      parseInline(pending, false, false, 0, open.spans);
      blocks_.push_back(std::move(open));
    }
    open = Block{};
    pending.clear();
    has = false;
  };
  auto start = [&](Block::Kind kind, const std::string& first, int level = 0, const std::string& marker = "") {
    close();
    open.kind = kind;
    open.level = level;
    open.marker = marker;
    pending = first;
    has = true;
  };
  size_t b = 0;
  while (b <= src.size() && blocks_.size() < 1000) {
    size_t e = src.find('\n', b);
    if (e == std::string::npos) e = src.size();
    std::string line = src.substr(b, e - b);
    b = e + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const std::string t = trim(line);
    if (t.rfind("```", 0) == 0) {
      close();
      fence = !fence;
      continue;
    }
    if (fence) {
      Block code;
      code.kind = Block::Code;
      code.spans.push_back({line, false, false, true});
      blocks_.push_back(std::move(code));
      continue;
    }
    if (t.empty()) {
      close();
      continue;
    }
    size_t hashes = 0;
    while (hashes < t.size() && t[hashes] == '#') ++hashes;
    if (hashes >= 1 && hashes <= 6 && hashes < t.size() && isSpace(t[hashes])) {
      start(Block::Heading, trim(t.substr(hashes)), static_cast<int>(hashes));
      close();
      continue;
    }
    if (t == "---" || t == "***" || t == "___") {
      close();
      Block rule;
      rule.kind = Block::Rule;
      blocks_.push_back(std::move(rule));
      continue;
    }
    const int depth = std::min<int>(static_cast<int>(line.find_first_not_of(" \t")) / 2, 4);
    if ((t[0] == '-' || t[0] == '*' || t[0] == '+') && t.size() > 1 && isSpace(t[1])) {
      start(Block::Item, trim(t.substr(2)), depth, "\xE2\x80\xA2");
      continue;
    }
    size_t digits = 0;
    while (digits < t.size() && digits < 4 && std::isdigit(static_cast<unsigned char>(t[digits]))) ++digits;
    if (digits && digits + 1 < t.size() && (t[digits] == '.' || t[digits] == ')') && isSpace(t[digits + 1])) {
      start(Block::Item, trim(t.substr(digits + 2)), depth, t.substr(0, digits + 1));
      continue;
    }
    if (t[0] == '>') {
      const std::string rest = trim(t.substr(1));
      if (has && open.kind == Block::Quote) pending += " " + rest;
      else start(Block::Quote, rest);
      continue;
    }
    if (has) pending += " " + t;  // a soft line break
    else start(Block::Para, t);
  }
  close();
}

Fl_Font RichText::fontOf(const Span& s, const Block& b) const {
  if (s.code) return FL_COURIER;
  const bool bold = s.bold || bold_ || b.kind == Block::Heading;
  if (bold && s.italic) return FL_HELVETICA_BOLD_ITALIC;
  if (bold) return theme().fontBold;
  return s.italic ? FL_HELVETICA_ITALIC : theme().font;
}
int RichText::sizeOf(const Block& b) const {
  if (b.kind != Block::Heading) return size_;
  return size_ + (b.level == 1 ? 8 : b.level == 2 ? 4 : 2);
}
int RichText::indentOf(const Block& b) const {
  if (b.kind == Block::Item) return 18 + 16 * b.level;
  if (b.kind == Block::Quote) return 12;
  if (b.kind == Block::Code) return 6;
  return 0;
}

int RichText::layout(int width) {
  runs_.clear();
  boxes_.clear();
  width = std::max(width, 1);
  int y = 0;
  Block::Kind previous = Block::Para;
  for (size_t bi = 0; bi < blocks_.size(); ++bi) {
    const Block& b = blocks_[bi];
    const bool tight = (b.kind == Block::Item && previous == Block::Item) || (b.kind == Block::Code && previous == Block::Code);
    if (bi) y += tight ? 2 : 8;
    previous = b.kind;
    if (b.kind == Block::Rule) {
      boxes_.push_back({0, y, width, 9, true});
      y += 9;
      continue;
    }
    const int size = sizeOf(b), indent = std::min(indentOf(b), width / 2);
    const bool muted = muted_ || b.kind == Block::Quote;
    const int lh = lineHeight(theme().font, size);
    const int top = y;
    if (b.kind == Block::Item)
      runs_.push_back({std::max(indent - textWidth(b.marker, theme().font, size) - 6, 0), y,
                       textWidth(b.marker, theme().font, size), lh, b.marker, theme().font, size, false, muted});
    int x = indent;
    bool lineStart = true;
    auto newLine = [&] {
      y += lh;
      x = indent;
      lineStart = true;
    };
    for (const Span& s : b.spans) {
      const Fl_Font f = fontOf(s, b);
      // Tokens are words with their leading space; code blocks keep the line as one token.
      size_t i = 0;
      while (i < s.text.size()) {
        size_t j = i;
        if (b.kind == Block::Code) {
          j = s.text.size();
        } else {
          while (j < s.text.size() && s.text[j] == ' ') ++j;
          while (j < s.text.size() && s.text[j] != ' ') ++j;
        }
        std::string word = s.text.substr(i, j - i);
        i = j;
        if (lineStart && b.kind != Block::Code) word.erase(0, word.find_first_not_of(' '));
        if (word.empty()) continue;
        int ww = textWidth(word, f, size);
        if (x + ww > width && !lineStart) {
          newLine();
          word.erase(0, word.find_first_not_of(' '));
          if (word.empty()) continue;
          ww = textWidth(word, f, size);
        }
        // A word wider than the line is cut at character boundaries.
        while (x + ww > width && word.size() > 1) {
          size_t lo = 1, hi = word.size();
          while (lo + 1 < hi) {
            const size_t mid = (lo + hi) / 2;
            size_t cut = mid;
            while (cut > 1 && (static_cast<unsigned char>(word[cut]) & 0xC0) == 0x80) --cut;
            if (textWidth(word.substr(0, cut), f, size) <= width - x) lo = mid;
            else hi = mid;
          }
          size_t cut = lo;
          while (cut < word.size() && cut > 0 && (static_cast<unsigned char>(word[cut]) & 0xC0) == 0x80) --cut;
          if (cut == 0 || cut >= word.size()) break;
          const std::string head = word.substr(0, cut);
          runs_.push_back({x, y, textWidth(head, f, size), lh, head, f, size, s.code, muted});
          word.erase(0, cut);
          newLine();
          ww = textWidth(word, f, size);
        }
        runs_.push_back({x, y, ww, lh, word, f, size, s.code, muted});
        x += ww;
        lineStart = false;
      }
    }
    y += lh;
    if (b.kind == Block::Code) boxes_.push_back({0, top, width, y - top, false});
    if (b.kind == Block::Quote) boxes_.push_back({0, top, 3, y - top, false});
    if (runs_.size() > 20000) break;
  }
  return y;
}

void RichText::draw(int x, int y) const {
  for (const Box& b : boxes_) {
    if (b.rule) {
      fl_color(pal().border);
      fl_line(x + b.x, y + b.y + b.h / 2, x + b.x + b.w - 1, y + b.y + b.h / 2);
    } else {
      fl_color(b.w == 3 ? pal().border : pal().header);
      fl_rectf(x + b.x, y + b.y, b.w, b.h);
    }
  }
  for (const Run& r : runs_) {
    if (!fl_not_clipped(x + r.x, y + r.y, std::max(r.w, 1), r.h)) continue;
    fl_font(r.font, r.size);
    fl_color(r.muted ? pal().muted : pal().text);
    fl_draw(r.text.c_str(), static_cast<int>(r.text.size()), x + r.x, y + r.y + fl_height() - fl_descent());
  }
}

int RichText::naturalWidth() const {
  int best = 0;
  for (const Block& b : blocks_) {
    int w = indentOf(b);
    for (const Span& s : b.spans) w += textWidth(s.text, fontOf(s, b), sizeOf(b));
    best = std::max(best, w);
  }
  return best + 1;
}

std::vector<std::string> RichText::plain() const {
  std::vector<std::string> out;
  for (const Block& b : blocks_) {
    if (b.kind == Block::Rule) continue;
    std::string s;
    for (const Span& sp : b.spans) s += sp.text;
    out.push_back(std::move(s));
  }
  return out;
}

namespace {

class MarkdownW : public Fl_Widget {
 public:
  RichText text;
  std::string variant;
  MarkdownW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  int pad() const { return variant == "card" || variant == "sunk" ? theme().cardPad : 0; }
  void draw() override {
    if (variant == "card") fl_draw_box(boxCard(), x(), y(), w(), h(), pal().card);
    else if (variant == "sunk") fillRound(x(), y(), w(), h(), theme().cardRadius, pal().header);
    fl_push_clip(x(), y(), w(), h());
    text.draw(x() + pad(), y() + pad());
    fl_pop_clip();
  }
};

class MarkdownComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new MarkdownW(); }
  void update(Node& n, const Value& v, Host&) override {
    auto* w = static_cast<MarkdownW*>(n.w);
    w->variant = propText(v, "variant", "clear");
    w->text.set(propText(v, "textMarkdown"), theme().bodySize);
    w->redraw();
  }
  int measure(Node& n, int width) override {
    auto* w = static_cast<MarkdownW*>(n.w);
    return w->text.layout(width - 2 * w->pad()) + 2 * w->pad();
  }
  int naturalWidth(Node& n, int) override {
    auto* w = static_cast<MarkdownW*>(n.w);
    return w->text.naturalWidth() + 2 * w->pad();
  }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    for (auto& s : static_cast<MarkdownW*>(n.w)->text.plain()) out.push_back(s);
  }
};

}  // namespace

void registerMarkdown(Registry& r) { r.add<MarkdownComp>("MarkDownRenderer"); }

}  // namespace openui_fltk::components
