// Shared helpers of the component registry: values, drawing, containers and the flex layout.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "component.hpp"

namespace openui_fltk::components {

// ───────────────────────────── Values ─────────────────────────────

std::string fmtNum(double d) {
  if (!std::isfinite(d)) return "";
  if (d == 0) d = 0;  // no "-0"
  char b[48];
  if (d == std::floor(d) && std::fabs(d) < 1e15) std::snprintf(b, sizeof b, "%.0f", d);
  else std::snprintf(b, sizeof b, "%.10g", d);
  return b;
}

// FLTK hands strings to Pango, which rejects invalid UTF-8. While streaming, a chunk can end in the
// middle of a character: drop a truncated tail, and replace any other invalid byte with U+FFFD.
std::string cleanUtf8(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (n > 1 && i + n > s.size()) {  // a character cut by the end of the text: not arrived yet
      bool tail = true;
      for (size_t k = i + 1; k < s.size(); ++k) tail = tail && (static_cast<unsigned char>(s[k]) & 0xC0) == 0x80;
      if (tail) break;
    }
    bool ok = n > 0 && i + n <= s.size();
    for (size_t k = 1; ok && k < n; ++k) ok = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
    if (ok && n == 2 && c < 0xC2) ok = false;  // overlong
    if (ok) {
      o.append(s, i, n);
      i += n;
    } else {
      o += "\xEF\xBF\xBD";  // an invalid byte
      ++i;
    }
  }
  return o;
}

std::string show(const Value& v) {
  switch (v.kind) {
    case Kind::Null: return "";
    case Kind::Bool: return v.b ? "true" : "false";
    case Kind::Num: return fmtNum(v.n);
    case Kind::Str: return cleanUtf8(v.s);
    default: return openui::toJson(v).dump(-1, ' ', false, openui::json::error_handler_t::replace);
  }
}

const Value* prop(const Value& v, const char* name) { return v.get(name); }
const Value* prop(const Value& v, std::initializer_list<const char*> names) {
  for (const char* n : names)
    if (const Value* p = v.get(n)) return p;
  return nullptr;
}
std::string propText(const Value& v, const char* name, const std::string& fallback) {
  const Value* p = prop(v, name);
  return p && p->kind != Kind::Binding && p->kind != Kind::Null ? show(*p) : fallback;
}
double propNum(const Value& v, const char* name, double fallback) {
  const Value* p = prop(v, name);
  return p && p->kind == Kind::Num && std::isfinite(p->n) ? p->n : fallback;
}
bool propBool(const Value& v, const char* name, bool fallback) {
  const Value* p = prop(v, name);
  return p && p->kind == Kind::Bool ? p->b : fallback;
}
std::vector<const Value*> comps(const Value& v, const char* name) {
  std::vector<const Value*> out;
  const Value* c = v.get(name);
  if (!c) return out;
  if (c->kind == Kind::Comp && !c->omit) out.push_back(c);
  else if (c->kind == Kind::Arr)
    for (const auto& e : *c->arr)
      if (e.kind == Kind::Comp && !e.omit) out.push_back(&e);
  return out;
}
const Value* resolve(const Value* v, const Host& host) {
  if (v && v->kind == Kind::Binding) v = host.stateOf(v->s);
  return v && v->kind != Kind::Null ? v : nullptr;
}

// ───────────────────────────── Drawing ─────────────────────────────

int textWidth(const std::string& s, Fl_Font f, int size) {
  fl_font(f, size);
  return static_cast<int>(std::ceil(fl_width(s.c_str())));
}
// Descenders reach below fl_height() (one pixel, measured with the X11/Pango driver), so every line
// box and clip leaves them this much room.
static constexpr int kInkBelow = 1;
int lineHeight(Fl_Font f, int size) {
  fl_font(f, size);
  return fl_height() + kInkBelow;
}
// Cuts `s` (on UTF-8 boundaries) and appends an ellipsis so that it fits `maxw`.
std::string ellipsize(const std::string& s, Fl_Font f, int size, int maxw) {
  if (textWidth(s, f, size) <= maxw) return s;
  const char* dots = "\xE2\x80\xA6";
  // Binary search on the byte length: a long model-provided string must not cost a quadratic scan.
  size_t lo = 0, hi = s.size();
  auto cut = [&](size_t n) {
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return s.substr(0, n);
  };
  while (lo + 1 < hi) {
    const size_t mid = (lo + hi) / 2;
    if (textWidth(cut(mid) + dots, f, size) <= maxw) lo = mid;
    else hi = mid;
  }
  return cut(lo) + dots;
}
void drawLabel(const std::string& s, int x, int y, int w, int h, Fl_Align a) {
  // draw_symbols = 0: a model-provided "@..." must never be read as an FLTK symbol.
  // The text is placed in (x, y, w, h); only the clip is taller. FL_ALIGN_CLIP would cut descenders.
  fl_push_clip(x, y, w, h + kInkBelow);
  fl_draw(s.c_str(), x, y, w, h, a, nullptr, 0);
  fl_pop_clip();
}
int wrappedHeight(const std::string& s, Fl_Font f, int size, int w) {
  fl_font(f, size);
  int ww = std::max(w, 1), hh = 0;
  fl_measure(s.empty() ? " " : s.c_str(), ww, hh, 0);
  return std::max(hh, fl_height()) + kInkBelow;
}
void drawWrapped(const std::string& s, int x, int y, int w, int h, Fl_Align align) {
  fl_push_clip(x, y, w, h + kInkBelow);
  fl_draw(s.c_str(), x, y, w, h, align | FL_ALIGN_TOP | FL_ALIGN_WRAP, nullptr, 0);
  fl_pop_clip();
}
int longestLine(const std::string& s, Fl_Font f, int size) {
  int best = 0;
  size_t b = 0;
  while (b <= s.size()) {
    size_t e = s.find('\n', b);
    if (e == std::string::npos) e = s.size();
    best = std::max(best, textWidth(s.substr(b, e - b), f, size));
    b = e + 1;
  }
  return best;
}
Fl_Color warningColor() {
  return themeMode() == ThemeMode::Dark ? fl_rgb_color(0xFB, 0xB3, 0x15) : fl_rgb_color(0xA8, 0x6A, 0x00);
}

// ───────────────────────────── Containers ─────────────────────────────

void Panel::resize(int X, int Y, int W, int H) {
  int dx = X - x(), dy = Y - y();
  Fl_Widget::resize(X, Y, W, H);
  if (dx || dy)
    for (int i = 0; i < children(); ++i) child(i)->position(child(i)->x() + dx, child(i)->y() + dy);
}

void TextW::draw() {
  fl_font(font, size);
  fl_color(muted ? pal().muted : pal().text);
  drawWrapped(text, x(), y(), w(), h());
}

// ───────────────────────────── Nodes ─────────────────────────────

void Component::texts(const Node& n, std::vector<std::string>& out) const {
  if (!showsKids()) return;
  for (const auto& k : n.kids) collectTexts(*k, out);
}
void collectTexts(const Node& n, std::vector<std::string>& out) {
  if (n.w->visible()) n.comp->texts(n, out);
}
int measureNode(Node& n, int w) {
  n.pw = std::max(w, 1);
  n.h = std::max(n.comp->measure(n, n.pw), 0);
  return n.h;
}
void placeNode(Node& n, int x, int y) {
  n.w->resize(x, y, n.pw, n.h);
  n.comp->place(n, x, y);
}
Fl_Widget* DataComponent::create(Node&) {
  auto* w = new Panel();
  w->hide();
  return w;
}

// ───────────────────────────── Flex ─────────────────────────────

FlexStyle flexStyle(const Value& v, bool defaultRow) {
  FlexStyle s;
  const std::string dir = propText(v, "direction", defaultRow ? "row" : "column");
  s.row = dir == "row";
  s.wrap = propBool(v, "wrap", false);
  static const std::map<std::string, int> gaps = {{"none", 0}, {"xs", 4}, {"s", 8},   {"m", 12},
                                                  {"l", 16},   {"xl", 24}, {"2xl", 32}};
  const auto g = gaps.find(propText(v, "gap"));
  s.gap = g == gaps.end() ? theme().gap : g->second;
  const std::string a = propText(v, "align");
  s.align = a == "start" || a == "baseline" ? Align::Start
            : a == "center"                 ? Align::Center
            : a == "end"                    ? Align::End
            : a == "stretch"                ? Align::Stretch
                                            : Align::Default;
  const std::string j = propText(v, "justify");
  s.justify = j == "center"    ? Justify::Center
              : j == "end"     ? Justify::End
              : j == "between" ? Justify::Between
              : j == "around"  ? Justify::Around
              : j == "evenly"  ? Justify::Evenly
                               : Justify::Start;
  return s;
}

namespace {
// Offset before item `i` of `n` items when `left` pixels are free on the main axis.
int justifyOffset(Justify j, int left, int i, int n) {
  if (left <= 0 || n <= 0) return 0;
  switch (j) {
    case Justify::Center: return left / 2;
    case Justify::End: return left;
    case Justify::Between: return n > 1 ? static_cast<int>(static_cast<long long>(left) * i / (n - 1)) : 0;
    case Justify::Around: return static_cast<int>(static_cast<long long>(left) * (2 * i + 1) / (2 * n));
    case Justify::Evenly: return static_cast<int>(static_cast<long long>(left) * (i + 1) / (n + 1));
    default: return 0;
  }
}
constexpr int kMinItem = 24;    // below this width per item, a row wraps even without wrap=true
constexpr int kWrapBasis = 200;  // width a filling item asks for in a wrapping row
}  // namespace

int Flex::measure(std::vector<std::unique_ptr<Node>>& kids, int w) {
  w = std::max(w, 1);
  slots_.clear();
  height_ = 0;
  std::vector<Node*> items;
  for (auto& k : kids)
    if (k->w->visible()) items.push_back(k.get());
  const int cnt = static_cast<int>(items.size());
  if (!cnt) return 0;
  const int gap = style.gap;

  if (!style.row) {
    int y = 0;
    for (Node* k : items) {
      int kw = w;
      const bool shrink = style.align == Align::Start || style.align == Align::Center || style.align == Align::End ||
                          (style.align == Align::Default && k->comp->hugs());
      if (shrink) {
        const int nat = k->comp->naturalWidth(*k, w);
        if (nat >= 0) kw = std::clamp(nat, 1, w);
      }
      const int x = style.align == Align::Center ? (w - kw) / 2 : style.align == Align::End ? w - kw : 0;
      if (!slots_.empty()) y += gap;
      measureNode(*k, kw);
      slots_.push_back({k, x, y, 0});
      y += k->h;
    }
    height_ = y;
    return height_;
  }

  // Row. `natural` holds the width of the items that keep their own width, -1 for the filling ones.
  const bool wrap = style.wrap || static_cast<long long>(cnt) * (kMinItem + gap) > w;
  const int avail = w - gap * (cnt - 1);
  std::vector<int> natural(cnt, -1);
  for (int i = 0; i < cnt; ++i)
    if (items[i]->comp->hugs() || (style.justify != Justify::Start)) {
      const int nat = items[i]->comp->naturalWidth(*items[i], w);
      if (nat >= 0) natural[i] = std::clamp(nat, 1, wrap ? w : std::max(avail / cnt, 1));
    }

  // Greedy lines.
  std::vector<std::pair<int, int>> lines;  // [first, last)
  if (wrap) {
    int first = 0, used = 0;
    for (int i = 0; i < cnt; ++i) {
      const int basis = natural[i] >= 0 ? natural[i] : std::min(kWrapBasis, w);
      if (i > first && used + gap + basis > w) {
        lines.push_back({first, i});
        first = i;
        used = 0;
      }
      used += (i > first ? gap : 0) + basis;
    }
    lines.push_back({first, cnt});
  } else {
    lines.push_back({0, cnt});
  }

  int y = 0;
  for (size_t li = 0; li < lines.size(); ++li) {
    const auto [first, last] = lines[li];
    const int n = last - first;
    int fill = 0, used = gap * (n - 1);
    for (int i = first; i < last; ++i) {
      if (natural[i] < 0) ++fill;
      else used += natural[i];
    }
    const int rest = std::max(w - used, 0);
    const int each = fill ? rest / fill : 0;
    int extra = fill ? rest % fill : 0;
    std::vector<int> widths;
    int total = gap * (n - 1);
    for (int i = first; i < last; ++i) {
      int kw = natural[i];
      if (kw < 0) {
        kw = std::max(each + (extra > 0 ? 1 : 0), 1);
        if (extra > 0) --extra;
      }
      widths.push_back(kw);
      total += kw;
    }
    int lineH = 0;
    for (int i = first; i < last; ++i) lineH = std::max(lineH, measureNode(*items[i], widths[i - first]));
    const int left = fill ? 0 : w - total;
    int x = 0;
    for (int i = first; i < last; ++i) {
      Node* k = items[i];
      const bool full = style.align == Align::Stretch || (style.align == Align::Default && k->comp->stretches());
      if (full) k->h = lineH;
      const int dy = style.align == Align::Center ? (lineH - k->h) / 2 : style.align == Align::End ? lineH - k->h : 0;
      slots_.push_back({k, x + justifyOffset(style.justify, left, i - first, n), y + dy, static_cast<int>(li)});
      x += widths[i - first] + gap;
    }
    y += lineH + (li + 1 < lines.size() ? gap : 0);
  }
  height_ = y;
  return height_;
}

void Flex::place(std::vector<std::unique_ptr<Node>>&, int x, int y, int h) {
  const int n = static_cast<int>(slots_.size());
  for (int i = 0; i < n; ++i) {
    const Slot& s = slots_[i];
    // In a column, justify only has room to act when the box was stretched beyond its content.
    const int dy = style.row ? 0 : justifyOffset(style.justify, h - height_, i, n);
    placeNode(*s.node, x + s.x, y + s.y + dy);
  }
}

// ───────────────────────────── Registry ─────────────────────────────

std::unique_ptr<Component> Registry::make(const std::string& name) const {
  const auto it = factories_.find(name);
  return it == factories_.end() ? makeUnknown() : it->second();
}

const Registry& registry() {
  static const Registry r = [] {
    Registry all;
    registerLayout(all);
    registerText(all);
    registerMarkdown(all);
    registerButtons(all);
    registerForms(all);
    registerChoices(all);
    registerTable(all);
    registerDisclosure(all);
    registerCharts(all);
    return all;
  }();
  return r;
}

}  // namespace openui_fltk::components
