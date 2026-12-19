// CardHeader, TextContent, Text, Label, Tag, Metric and Callout.
#include <algorithm>

#include "component.hpp"
#include "markdown.hpp"

namespace openui_fltk::components {
namespace {

// ───────────────────────────── Stacked plain lines ─────────────────────────────

// Up to two wrapped paragraphs one above the other: CardHeader (title, subtitle) and Text (value, subtext).
class LinesW : public Fl_Widget {
 public:
  struct Line {
    std::string text;
    Fl_Font font = FL_HELVETICA;
    int size = 14;
    int tone = 0;  // 0 text, 1 muted, 2 good, 3 bad
    int h = 0;
  };
  std::vector<Line> lines;
  LinesW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  int layout(int width) {
    int total = 0;
    for (auto& l : lines) {
      l.h = wrappedHeight(l.text, l.font, l.size, width);
      total += l.h;
    }
    return total;
  }
  int longest() const {
    int w = 0;
    for (const auto& l : lines) w = std::max(w, longestLine(l.text, l.font, l.size));
    return w;
  }
  void draw() override {
    int yy = y();
    for (const auto& l : lines) {
      fl_font(l.font, l.size);
      fl_color(l.tone == 1   ? pal().muted
               : l.tone == 2 ? pal().tagGreenText
               : l.tone == 3 ? pal().tagRedText
                             : pal().text);
      drawWrapped(l.text, x(), yy, w(), l.h);
      yy += l.h;
    }
  }
};

class LinesComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new LinesW(); }
  int measure(Node& n, int w) override { return static_cast<LinesW*>(n.w)->layout(w); }
  int naturalWidth(Node& n, int) override { return static_cast<LinesW*>(n.w)->longest() + 2; }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    for (const auto& l : static_cast<LinesW*>(n.w)->lines) out.push_back(l.text);
  }
};

class CardHeaderComp : public LinesComp {
 public:
  void update(Node& n, const Value& v, Host&) override {
    auto* w = static_cast<LinesW*>(n.w);
    w->lines.clear();
    const std::string title = propText(v, "title"), sub = propText(v, "subtitle");
    if (!title.empty()) w->lines.push_back({title, theme().fontBold, 16, 0, 0});
    if (!sub.empty()) w->lines.push_back({sub, theme().font, 13, 1, 0});
    w->redraw();
  }
};

// Text(value, subtext, size...) upstream, Text(text, variant) in the test library.
class TextComp : public LinesComp {
 public:
  void update(Node& n, const Value& v, Host&) override {
    auto* w = static_cast<LinesW*>(n.w);
    const bool heading = propText(v, "variant") == "heading";
    const std::string s = propText(v, "size");
    const int size = heading ? theme().headingSize
                     : s == "xs" ? 11
                     : s == "sm" ? 12
                     : s == "lg" ? 18
                                 : theme().bodySize;
    const Value* value = prop(v, {"value", "text"});
    w->lines.clear();
    w->lines.push_back({value ? show(*value) : "", heading ? theme().fontBold : theme().font, size, 0, 0});
    const std::string sub = propText(v, "subtext");
    if (!sub.empty()) {
      int tone = 1;
      if (propText(v, "subtextVariant") == "metric") tone = sub[0] == '+' ? 2 : sub[0] == '-' ? 3 : 1;
      w->lines.push_back({sub, theme().font, std::max(size - 2, 11), tone, 0});
    }
    w->redraw();
  }
};

class LabelComp : public LinesComp {
 public:
  void update(Node& n, const Value& v, Host&) override {
    auto* w = static_cast<LinesW*>(n.w);
    w->lines = {{propText(v, "text"), theme().fontBold, 13, 0, 0}};
    w->redraw();
  }
};

// TextContent takes Markdown, as upstream.
class ContentW : public Fl_Widget {
 public:
  RichText text;
  ContentW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  void draw() override {
    fl_push_clip(x(), y(), w(), h());
    text.draw(x(), y());
    fl_pop_clip();
  }
};

class TextContentComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new ContentW(); }
  void update(Node& n, const Value& v, Host&) override {
    auto* w = static_cast<ContentW*>(n.w);
    const std::string s = propText(v, "size", "default");
    const int size = s.rfind("small", 0) == 0 ? theme().smallSize : s.rfind("large", 0) == 0 ? 18 : theme().bodySize;
    w->text.set(propText(v, "text"), size, s.find("heavy") != std::string::npos);
    w->redraw();
  }
  int measure(Node& n, int width) override { return static_cast<ContentW*>(n.w)->text.layout(width); }
  int naturalWidth(Node& n, int) override { return static_cast<ContentW*>(n.w)->text.naturalWidth(); }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    for (auto& s : static_cast<ContentW*>(n.w)->text.plain()) out.push_back(s);
  }
};

// ───────────────────────────── Tag ─────────────────────────────

class TagW : public Fl_Widget {
 public:
  std::string text, color;
  int size = theme().smallSize;
  TagW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  void draw() override {
    const Palette& c = pal();
    Fl_Color bg = c.tagGray, fg = c.tagGrayText;
    if (color == "green" || color == "success") { bg = c.tagGreen; fg = c.tagGreenText; }
    else if (color == "red" || color == "danger") { bg = c.tagRed; fg = c.tagRedText; }
    else if (color == "info") { bg = fl_color_average(c.primary, c.card, 0.28f); fg = c.text; }
    else if (color == "warning") { bg = fl_color_average(warningColor(), c.card, 0.28f); fg = c.text; }
    fl_draw_box(boxPill(), x(), y(), w(), h(), bg);
    fl_font(theme().font, size);
    fl_color(fg);
    drawLabel(ellipsize(text, theme().font, size, std::max(w() - 16, 1)), x() + 8, y(), w() - 16, h(),
              FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  }
};

class TagComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new TagW(); }
  void update(Node& n, const Value& v, Host&) override {
    auto* t = static_cast<TagW*>(n.w);
    t->text = propText(v, "text");
    t->color = propText(v, "variant", propText(v, "color", "gray"));
    const std::string s = propText(v, "size", "md");
    t->size = s == "sm" ? 11 : s == "lg" ? 14 : theme().smallSize;
    t->redraw();
  }
  int measure(Node& n, int) override { return lineHeight(theme().font, static_cast<TagW*>(n.w)->size) + 6; }
  int naturalWidth(Node& n, int) override {
    auto* t = static_cast<TagW*>(n.w);
    return textWidth(t->text, theme().font, t->size) + 16;
  }
  bool hugs() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override { out.push_back(static_cast<TagW*>(n.w)->text); }
};

// ───────────────────────────── Metric (test library) ─────────────────────────────

class MetricW : public Fl_Widget {
 public:
  std::string label, value;
  MetricW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  void draw() override {
    fl_draw_box(boxCard(), x(), y(), w(), h(), pal().card);
    int lh = lineHeight(theme().font, theme().smallSize);
    fl_font(theme().font, theme().smallSize);
    fl_color(pal().muted);
    drawLabel(label, x() + 12, y() + 10, w() - 24, lh, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    fl_font(theme().fontBold, 24);
    fl_color(pal().text);
    drawLabel(value, x() + 12, y() + 10 + lh + 2, w() - 24, lineHeight(theme().fontBold, 24),
              FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  }
};

class MetricComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new MetricW(); }
  void update(Node& n, const Value& v, Host&) override {
    auto* m = static_cast<MetricW*>(n.w);
    const Value* val = prop(v, "value");
    m->label = propText(v, "label");
    m->value = val && val->kind != Kind::Null ? show(*val) : "\xE2\x80\x93";  // en dash until the value arrives
    m->redraw();
  }
  int measure(Node&, int) override {
    return 10 + lineHeight(theme().font, theme().smallSize) + 2 + lineHeight(theme().fontBold, 24) + 10;
  }
  bool stretches() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    out.push_back(static_cast<MetricW*>(n.w)->label);
    out.push_back(static_cast<MetricW*>(n.w)->value);
  }
};

// ───────────────────────────── Callout ─────────────────────────────

class CalloutW : public Fl_Widget {
 public:
  std::string title, variant;
  RichText body;
  int titleH = 0;
  static constexpr int kPad = 12, kBar = 4;
  CalloutW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  void draw() override {
    const Palette& c = pal();
    const Fl_Color accent = variant == "success"                         ? c.tagGreenText
                            : variant == "error" || variant == "danger" ? c.tagRedText
                            : variant == "warning"                      ? warningColor()
                            : variant == "neutral"                      ? c.muted
                                                                        : c.primary;
    fl_draw_box(boxCard(), x(), y(), w(), h(), c.card);
    fillRound(x() + 1, y() + 1, kBar, h() - 2, 2, accent);
    fl_push_clip(x(), y(), w(), h());
    fl_font(theme().fontBold, theme().bodySize);
    fl_color(c.text);
    const int tx = x() + kBar + kPad, tw = std::max(w() - kBar - 2 * kPad, 1);
    if (titleH) drawWrapped(title, tx, y() + kPad, tw, titleH);
    body.draw(tx, y() + kPad + titleH + (titleH ? 4 : 0));
    fl_pop_clip();
  }
};

// Callout(variant, title, description, visible?) and TextCallout share the look.
class CalloutComp : public Component {
 public:
  std::string fallback = "info";  // TextCallout defaults to neutral, Callout to info
  Fl_Widget* create(Node&) override { return new CalloutW(); }
  void update(Node& n, const Value& v, Host& host) override {
    auto* c = static_cast<CalloutW*>(n.w);
    c->variant = propText(v, "variant", fallback);
    c->title = propText(v, "title");
    c->body.set(propText(v, "description"), 13);
    bool visible = true;
    if (const Value* p = prop(v, "visible")) {
      const Value* r = resolve(p, host);
      visible = r && ((r->kind == Kind::Bool && r->b) || (r->kind == Kind::Str && r->s == "true"));
    }
    if (visible) c->show();
    else c->hide();
    c->redraw();
  }
  int measure(Node& n, int w) override {
    auto* c = static_cast<CalloutW*>(n.w);
    const int tw = std::max(w - CalloutW::kBar - 2 * CalloutW::kPad, 1);
    c->titleH = c->title.empty() ? 0 : wrappedHeight(c->title, theme().fontBold, theme().bodySize, tw);
    const int body = c->body.layout(tw);
    return 2 * CalloutW::kPad + c->titleH + (c->titleH && body ? 4 : 0) + body;
  }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    auto* c = static_cast<CalloutW*>(n.w);
    out.push_back(c->title);
    for (auto& s : c->body.plain()) out.push_back(s);
  }
};

class TextCalloutComp : public CalloutComp {
 public:
  TextCalloutComp() { fallback = "neutral"; }
};

// ───────────────────────────── TagBlock ─────────────────────────────

// A wrapping row of neutral pills, one per tag string.
class TagBlockW : public Fl_Widget {
 public:
  std::vector<std::string> tags;
  int size = theme().smallSize;
  std::vector<std::pair<int, int>> at;  // x, y of each pill, from layout()
  TagBlockW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  int layout(int width) {
    at.clear();
    const int h = lineHeight(theme().font, size) + 6, gap = theme().gap;
    int x = 0, y = 0;
    for (const auto& t : tags) {
      const int tw = textWidth(t, theme().font, size) + 16;
      if (x && x + tw > width) { x = 0; y += h + gap; }
      at.push_back({x, y});
      x += tw + gap;
    }
    return tags.empty() ? 0 : y + h;
  }
  void draw() override {
    const Palette& c = pal();
    const int h = lineHeight(theme().font, size) + 6;
    for (size_t i = 0; i < tags.size() && i < at.size(); ++i) {
      const int tw = textWidth(tags[i], theme().font, size) + 16;
      fl_draw_box(boxPill(), x() + at[i].first, y() + at[i].second, tw, h, c.tagGray);
      fl_font(theme().font, size);
      fl_color(c.tagGrayText);
      drawLabel(ellipsize(tags[i], theme().font, size, std::max(tw - 16, 1)), x() + at[i].first + 8,
                y() + at[i].second, tw - 16, h, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }
  }
};

class TagBlockComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new TagBlockW(); }
  void update(Node& n, const Value& v, Host&) override {
    auto* t = static_cast<TagBlockW*>(n.w);
    t->tags.clear();
    if (const Value* tags = prop(v, "tags"); tags && tags->kind == Kind::Arr)
      for (const auto& e : *tags->arr) if (!e.isNull()) t->tags.push_back(show(e));
    const std::string s = propText(v, "size", "md");
    t->size = s == "sm" ? 11 : s == "lg" ? 14 : theme().smallSize;
    t->redraw();
  }
  int measure(Node& n, int w) override { return static_cast<TagBlockW*>(n.w)->layout(w); }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    for (const auto& t : static_cast<TagBlockW*>(n.w)->tags) out.push_back(t);
  }
};

// ───────────────────────────── EntityList ─────────────────────────────

// Two-column rows: a muted left label and a right value. Header and footer (default size only)
// read bold, with a rule between sections.
class EntityListW : public Fl_Widget {
 public:
  struct Row { std::string left, right; bool number = false, head = false; };
  std::vector<Row> rows;  // header first, footer last, when present
  bool small = false;
  EntityListW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  int layout(int width) {
    (void)width;
    const int lh = lineHeight(theme().font, small ? theme().smallSize : theme().bodySize);
    return rows.empty() ? 0 : static_cast<int>(rows.size()) * (lh + (small ? 4 : 8));
  }
  void draw() override {
    const Palette& c = pal();
    const int size = small ? theme().smallSize : theme().bodySize;
    const int lh = lineHeight(theme().font, size), step = lh + (small ? 4 : 8);
    for (size_t i = 0; i < rows.size(); ++i) {
      const Row& r = rows[i];
      const int yy = y() + static_cast<int>(i) * step;
      fl_font(r.head ? theme().fontBold : theme().font, size);
      fl_color(r.head ? c.text : c.muted);
      drawLabel(ellipsize(r.left, theme().font, size, std::max(w() / 2, 1)), x(), yy, w() / 2, lh,
                FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
      fl_font(r.head ? theme().fontBold : theme().font, size);
      fl_color(c.text);
      drawLabel(ellipsize(r.right, theme().font, size, std::max(w() / 2, 1)), x() + w() / 2, yy, w() / 2, lh,
                FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
      if (r.head && i + 1 < rows.size()) { fl_color(c.border); fl_line(x(), yy + step - 3, x() + w() - 1, yy + step - 3); }
    }
  }
};

class EntityListComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new EntityListW(); }
  void update(Node& n, const Value& v, Host&) override {
    auto* e = static_cast<EntityListW*>(n.w);
    e->small = propText(v, "size") == "small";
    e->rows.clear();
    auto add = [&](const Value* r, bool head) {
      if (!r || r->kind != Kind::Obj) return;
      e->rows.push_back({propText(*r, "left"), propText(*r, "right"), propText(*r, "rightVariant") == "number", head});
    };
    if (!e->small) add(prop(v, "header"), true);
    if (const Value* rows = prop(v, "rows"); rows && rows->kind == Kind::Arr)
      for (const auto& r : *rows->arr) add(&r, false);
    if (!e->small) add(prop(v, "footer"), true);
    e->redraw();
  }
  int measure(Node& n, int w) override { return static_cast<EntityListW*>(n.w)->layout(w); }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    for (const auto& r : static_cast<EntityListW*>(n.w)->rows) { out.push_back(r.left); out.push_back(r.right); }
  }
};

}  // namespace

void registerText(Registry& r) {
  r.add<CardHeaderComp>("CardHeader");
  r.add<TextContentComp>("TextContent");
  r.add<TextComp>("Text");
  r.add<LabelComp>("Label");
  r.add<TagComp>("Tag");
  r.add<MetricComp>("Metric");
  r.add<CalloutComp>("Callout");
  r.add<TextCalloutComp>("TextCallout");
  r.add<TagBlockComp>("TagBlock");
  r.add<EntityListComp>("EntityList");
}

}  // namespace openui_fltk::components
