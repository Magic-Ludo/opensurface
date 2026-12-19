// Stack, Card, Separator and the frame of the components this renderer does not draw.
#include <algorithm>

#include "component.hpp"

namespace openui_fltk::components {
namespace {

class StackComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new Panel(); }
  void update(Node& n, const Value& v, Host& host) override {
    flex_.style = flexStyle(v);
    host.syncKids(n, static_cast<Fl_Group*>(n.w), comps(v, "children"));
  }
  int measure(Node& n, int w) override { return flex_.measure(n.kids, w); }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x, y, n.h); }
  bool mayBeFlat() const override { return true; }

 private:
  Flex flex_;
};

class CardW : public Panel {
 public:
  std::string title, variant;
  int titleH = 0;
  void draw() override {
    if (damage() & ~FL_DAMAGE_CHILD) {
      if (variant == "sunk") fillRound(x(), y(), w(), h(), theme().cardRadius, pal().header);
      else if (variant != "clear") fl_draw_box(boxCard(), x(), y(), w(), h(), pal().card);
      if (!title.empty()) {
        const int pad = variant == "clear" ? 0 : theme().cardPad + 1;
        fl_font(theme().fontBold, 15);
        fl_color(pal().text);
        drawLabel(title, x() + pad, y() + pad, w() - 2 * pad, titleH, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
      }
    }
    draw_children();
  }
};

class CardComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new CardW(); }
  void update(Node& n, const Value& v, Host& host) override {
    auto* c = static_cast<CardW*>(n.w);
    c->title = propText(v, "title");
    hasTitle_ = prop(v, "title") != nullptr;
    c->variant = propText(v, "variant", "card");
    flex_.style = flexStyle(v);
    host.syncKids(n, c, comps(v, "children"));
    c->redraw();
  }
  int measure(Node& n, int w) override {
    auto* c = static_cast<CardW*>(n.w);
    pad_ = c->variant == "clear" ? 0 : theme().cardPad + 1;
    c->titleH = c->title.empty() ? 0 : lineHeight(theme().fontBold, 15);
    const int body = flex_.measure(n.kids, std::max(w - 2 * pad_, 1));
    head_ = c->titleH + (c->titleH && body ? theme().gap : 0);
    return 2 * pad_ + head_ + body;
  }
  void place(Node& n, int x, int y) override {
    flex_.place(n.kids, x + pad_, y + pad_ + head_, n.h - 2 * pad_ - head_);
  }
  bool stretches() const override { return true; }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    if (hasTitle_) out.push_back(static_cast<CardW*>(n.w)->title);
    Component::texts(n, out);
  }

 private:
  Flex flex_;
  int pad_ = 0, head_ = 0;
  bool hasTitle_ = false;
};

class SeparatorW : public Fl_Widget {
 public:
  bool vertical = false;
  SeparatorW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  void draw() override {
    fl_color(pal().border);
    if (vertical) fl_line(x() + w() / 2, y(), x() + w() / 2, y() + h() - 1);
    else fl_line(x(), y() + h() / 2, x() + w() - 1, y() + h() / 2);
  }
};

class SeparatorComp : public Component {
 public:
  static constexpr int kBox = 9;
  Fl_Widget* create(Node&) override { return new SeparatorW(); }
  void update(Node& n, const Value& v, Host&) override {
    vertical_ = propText(v, "orientation") == "vertical";
    static_cast<SeparatorW*>(n.w)->vertical = vertical_;
    n.w->redraw();
  }
  int measure(Node&, int) override { return vertical_ ? lineHeight(theme().font, theme().bodySize) : kBox; }
  int naturalWidth(Node&, int) override { return vertical_ ? kBox : -1; }
  bool hugs() const override { return vertical_; }
  bool stretches() const override { return vertical_; }

 private:
  bool vertical_ = false;
};

// ───────────────────────────── Unknown component ─────────────────────────────

class UnknownW : public Panel {
 public:
  std::string label;
  int labelH = 0;
  static constexpr int kPad = 8, kSize = 12;
  void draw() override {
    if (damage() & ~FL_DAMAGE_CHILD) {
      fillRound(x(), y(), w(), h(), theme().controlRadius, pal().header);
      fl_color(pal().muted);
      fl_line_style(FL_DASH, 1);
      fl_rect(x(), y(), w(), h());
      fl_line_style(0);
      fl_font(theme().font, kSize);
      fl_color(pal().muted);
      drawWrapped(label, x() + kPad, y() + kPad, std::max(w() - 2 * kPad, 1), labelH);
    }
    draw_children();
  }
};

// Every component found in any prop, in order: an unknown container must not lose what it holds.
void gather(const Value& v, std::vector<const Value*>& out, int depth) {
  if (depth > 8 || out.size() > 200) return;
  if (v.kind == Kind::Comp && !v.omit) {
    out.push_back(&v);
  } else if (v.kind == Kind::Arr) {
    for (const auto& e : *v.arr) gather(e, out, depth + 1);
  } else if (v.kind == Kind::Obj) {
    for (const auto& kv : *v.obj) gather(kv.second, out, depth + 1);
  }
}

class UnknownComp : public Component {
 public:
  Fl_Widget* create(Node& n) override {
    auto* w = new UnknownW();
    w->label = "[" + cleanUtf8(n.type) + " is not supported]";
    return w;
  }
  void update(Node& n, const Value& v, Host& host) override {
    std::vector<const Value*> kids;
    if (v.obj)
      for (const auto& kv : *v.obj) gather(kv.second, kids, 0);
    if (!reported_) last_ = v;
    flex_.style = FlexStyle{};
    host.syncKids(n, static_cast<Fl_Group*>(n.w), kids);
  }
  int measure(Node& n, int w) override {
    auto* u = static_cast<UnknownW*>(n.w);
    const int inner = std::max(w - 2 * UnknownW::kPad, 1);
    u->labelH = wrappedHeight(u->label, theme().font, UnknownW::kSize, inner);
    const int body = flex_.measure(n.kids, inner);
    top_ = UnknownW::kPad + u->labelH + (body ? theme().gap : 0);
    return top_ + body + UnknownW::kPad;
  }
  void place(Node& n, int x, int y) override {
    flex_.place(n.kids, x + UnknownW::kPad, y + top_, n.h - top_ - UnknownW::kPad);
  }
  const Value* takeHostNotice() override {
    if (reported_) return nullptr;
    reported_ = true;
    return &last_;
  }

 private:
  Flex flex_;
  Value last_;
  int top_ = 0;
  bool reported_ = false;
};

// ───────────────────────────── ListBlock and ListItem ─────────────────────────────

// One list row: a number disc or an image placeholder, a title, a subtitle and an
// optional action label on the right. With an action the row is a button.
class ListItemW : public Fl_Button {
 public:
  std::string title, subtitle, actionLabel, alt;
  bool image = false, small = false;
  int index = 0;
  int titleH = 0, subH = 0;
  static constexpr int kGutter = 40;
  ListItemW() : Fl_Button(0, 0, 10, 10) { box(FL_NO_BOX); when(FL_WHEN_RELEASE); }
  int layout(int width) {
    const int tw = std::max(width - kGutter - (actionLabel.empty() ? 0 : 70), 1);
    titleH = wrappedHeight(title, theme().font, theme().bodySize, tw);
    subH = subtitle.empty() ? 0 : wrappedHeight(subtitle, theme().font, theme().smallSize, tw);
    return std::max(titleH + subH + (small ? 4 : 8), small ? 28 : 36);
  }
  void draw() override {
    const Palette& c = pal();
    if (Fl::belowmouse() == this && callback()) fillRound(x(), y(), w(), h(), theme().controlRadius, c.secondaryHover);
    const int d = small ? 24 : 30, cy = y() + (small ? 2 : 4);
    if (image) {
      outlineRound(x(), cy, d, d, 4, c.border, c.header);
      fl_font(theme().fontBold, 12);
      fl_color(c.muted);
      drawLabel(alt.empty() ? "?" : alt.substr(0, 1), x(), cy, d, d, FL_ALIGN_CENTER);
    } else {
      fl_color(c.primary);
      fl_pie(x(), cy, d, d, 0, 360);
      fl_font(theme().fontBold, 11);
      fl_color(c.onPrimary);
      drawLabel(std::to_string(index + 1), x(), cy, d, d, FL_ALIGN_CENTER);
    }
    const int tw = std::max(w() - kGutter - (actionLabel.empty() ? 0 : 70), 1);
    fl_font(theme().font, theme().bodySize);
    fl_color(c.text);
    drawWrapped(title, x() + kGutter, y() + 2, tw, titleH);
    if (subH) {
      fl_font(theme().font, theme().smallSize);
      fl_color(c.muted);
      drawWrapped(subtitle, x() + kGutter, y() + 2 + titleH, tw, subH);
    }
    if (!actionLabel.empty()) {
      fl_font(theme().font, theme().smallSize);
      fl_color(c.primary);
      drawLabel(actionLabel, x() + w() - 66, y(), 62, h(), FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
    }
    if (Fl::focus() == this) strokeRound(x(), y(), w(), h(), theme().controlRadius, c.focus);
  }
};

void listItemCb(Fl_Widget*, void* d);

class ListItemComp : public Component {
 public:
  Value action;
  bool hasAction = false;
  int index = 0;
  bool image = false, small = false;
  Fl_Widget* create(Node& n) override {
    auto* w = new ListItemW();
    if (!n.parent || n.parent->type != "ListBlock") w->hide();
    return w;
  }
  void update(Node& n, const Value& v, Host&) override {
    auto* w = static_cast<ListItemW*>(n.w);
    w->title = propText(v, "title");
    w->subtitle = propText(v, "subtitle");
    w->actionLabel = propText(v, "actionLabel");
    w->index = index;
    w->image = image;
    w->small = small;
    w->alt.clear();
    if (const Value* img = prop(v, "image"); img && img->kind == Kind::Obj) w->alt = propText(*img, "alt");
    const Value* a = prop(v, "action");
    hasAction = a && a->kind != Kind::Null;
    action = hasAction ? *a : Value::null();
    w->callback(hasAction ? listItemCb : nullptr, &n);
    if (hasAction) w->activate(); else w->deactivate();
    w->show();
    if (!n.parent || n.parent->type != "ListBlock") w->hide();
    w->redraw();
  }
  int measure(Node& n, int w) override { return static_cast<ListItemW*>(n.w)->layout(w); }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    auto* w = static_cast<ListItemW*>(n.w);
    out.push_back(w->title);
    if (!w->subtitle.empty()) out.push_back(w->subtitle);
    if (!w->actionLabel.empty()) out.push_back(w->actionLabel);
  }
};

void listItemCb(Fl_Widget*, void* d) {
  auto* n = static_cast<Node*>(d);
  Surface* owner = n->owner;
  const Value action = static_cast<ListItemComp*>(n->comp.get())->action;  // a copy: the hook may reset
  if (action.kind != Kind::Null) owner->runAction(action, n);
}

class ListBlockComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new Panel(); }
  void update(Node& n, const Value& v, Host& host) override {
    host.syncKids(n, static_cast<Fl_Group*>(n.w), comps(v, "items"));
    const bool image = propText(v, "variant") == "image";
    const bool small = propText(v, "size") == "small";
    for (size_t i = 0; i < n.kids.size(); ++i)
      if (auto* item = dynamic_cast<ListItemComp*>(n.kids[i]->comp.get())) {
        item->index = static_cast<int>(i);
        item->image = image;
        item->small = small;
        auto* w = static_cast<ListItemW*>(n.kids[i]->w);
        w->index = item->index;
        w->image = image;
        w->small = small;
      }
  }
  int measure(Node& n, int w) override { flex_.style = FlexStyle{}; flex_.style.gap = 2; return flex_.measure(n.kids, w); }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x, y, n.h); }
  bool mayBeFlat() const override { return true; }

 private:
  Flex flex_;
};

}  // namespace

std::unique_ptr<Component> makeUnknown() { return std::make_unique<UnknownComp>(); }

void registerLayout(Registry& r) {
  r.add<StackComp>("Stack");
  r.add<CardComp>("Card");
  r.add<SeparatorComp>("Separator");
  r.add<ListBlockComp>("ListBlock");
  r.add<ListItemComp>("ListItem");
}

}  // namespace openui_fltk::components
