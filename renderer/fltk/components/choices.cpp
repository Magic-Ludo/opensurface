// CheckBoxGroup, RadioGroup, SwitchGroup and their items. A group is one form field: it shows its bound
// or default values, and what the user picks is written to its $binding. Their values are shaped as
// openui::Session describes.
#include <algorithm>

#include "component.hpp"

namespace openui_fltk::components {
namespace {

enum class Glyph { Check, Radio, Switch };

class ChoiceItemW : public Fl_Button {
 public:
  Glyph mark = Glyph::Check;
  std::string text, description;
  int labelH = 0, descH = 0;
  static constexpr int kMarkW = 26;
  ChoiceItemW() : Fl_Button(0, 0, 10, 10) { box(FL_NO_BOX); }
  int markWidth() const { return mark == Glyph::Switch ? 44 : kMarkW; }
  int layout(int width) {
    const int tw = std::max(width - markWidth(), 1);
    labelH = wrappedHeight(text, theme().font, theme().bodySize, tw);
    descH = description.empty() ? 0 : wrappedHeight(description, theme().font, theme().smallSize, tw);
    return std::max(labelH + descH + 4, 22);
  }
  void draw() override {
    const Palette& c = pal();
    const bool on = value() != 0;
    const int cy = y() + 2 + labelH / 2;
    if (mark == Glyph::Switch) {
      fl_draw_box(boxPill(), x(), cy - 9, 34, 18, on ? c.primary : c.track);
      fl_draw_box(boxPill(), on ? x() + 18 : x() + 2, cy - 7, 14, 14, FL_WHITE);
    } else if (mark == Glyph::Radio) {
      fl_color(on ? c.primary : c.fieldBorder);
      fl_pie(x(), cy - 8, 16, 16, 0, 360);
      fl_color(c.field);
      fl_pie(x() + 2, cy - 6, 12, 12, 0, 360);
      if (on) {
        fl_color(c.primary);
        fl_pie(x() + 4, cy - 4, 8, 8, 0, 360);
      }
    } else {
      outlineRound(x(), cy - 8, 16, 16, 3, on ? c.primary : c.fieldBorder, on ? c.primary : c.field);
      if (on) {
        fl_color(c.onPrimary);
        fl_line_style(FL_SOLID, 2);
        fl_line(x() + 3, cy, x() + 7, cy + 4, x() + 13, cy - 4);
        fl_line_style(0);
      }
    }
    const int tx = x() + markWidth(), tw = std::max(w() - markWidth(), 1);
    fl_font(theme().font, theme().bodySize);
    fl_color(c.text);
    drawWrapped(text, tx, y() + 2, tw, labelH);
    if (descH) {
      fl_font(theme().font, theme().smallSize);
      fl_color(c.muted);
      drawWrapped(description, tx, y() + 2 + labelH, tw, descH);
    }
    if (Fl::focus() == this) strokeRound(x(), y(), w(), h(), theme().controlRadius, c.focus);
  }
};

// The group, not the item, is the field: its whole value is what changed.
void pickCb(Fl_Widget*, void* d) {
  Node* group = static_cast<Node*>(d)->parent;
  FieldState now;
  group->comp->field(*group, now);
  group->owner->onValue(group, openui::fromJson(now.value));
}

template <Glyph M>
class ItemComp : public Component {
 public:
  static constexpr const char* group() {
    return M == Glyph::Check ? "CheckBoxGroup" : M == Glyph::Radio ? "RadioGroup" : "SwitchGroup";
  }
  Fl_Widget* create(Node& n) override {
    auto* b = new ChoiceItemW();
    b->mark = M;
    b->type(M == Glyph::Radio ? FL_RADIO_BUTTON : FL_TOGGLE_BUTTON);
    // Items only exist inside their group, as upstream.
    if (!n.parent || n.parent->type != group())
      b->hide();
    else
      b->callback(pickCb, &n);
    return b;
  }
  void update(Node& n, const Value& v, Host&) override {
    auto* b = static_cast<ChoiceItemW*>(n.w);
    b->text = propText(v, "label", propText(v, "name"));
    b->description = propText(v, "description");
    b->redraw();
  }
  int measure(Node& n, int w) override { return static_cast<ChoiceItemW*>(n.w)->layout(w); }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    auto* b = static_cast<ChoiceItemW*>(n.w);
    out.push_back(b->text);
    if (!b->description.empty()) out.push_back(b->description);
  }
  // Applies a source value only when it changes, so a refresh keeps what the user picked.
  void seed(Node& n, bool on) {
    if (seeded_ && on == last_) return;
    seeded_ = true;
    last_ = on;
    static_cast<ChoiceItemW*>(n.w)->value(on);
    n.w->redraw();
  }
  // A bound group follows its state, whatever was on screen.
  void forget() { seeded_ = false; }

 private:
  bool seeded_ = false, last_ = false;
};

class GroupW : public Panel {
 public:
  std::string variant;
  void draw() override {
    if (damage() & ~FL_DAMAGE_CHILD) {
      if (variant == "card") fl_draw_box(boxCard(), x(), y(), w(), h(), pal().card);
      else if (variant == "sunk") fillRound(x(), y(), w(), h(), theme().cardRadius, pal().header);
    }
    draw_children();
  }
};

template <Glyph M>
class GroupComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new GroupW(); }
  void update(Node& n, const Value& v, Host& host) override {
    auto* g = static_cast<GroupW*>(n.w);
    g->variant = propText(v, "variant", "clear");
    flex_.style = FlexStyle{};
    const auto items = comps(v, "items");
    host.syncKids(n, g, items);
    name_ = propText(v, "name");
    keys_.clear();  // per item: the radio value, or the name of the box
    for (const Value* item : items) keys_.push_back(propText(*item, M == Glyph::Radio ? "value" : "name"));
    const Value* source = prop(v, "value");
    const bool bound = source && source->kind == Kind::Binding;
    n.binding = bound ? source->s : "";
    const Value* val = resolve(source, host);
    if (M == Glyph::Radio) {
      const std::string want = val ? show(*val) : propText(v, "defaultValue");
      // The group is seeded as a whole: one value selects one radio.
      const bool fresh = bound || !seeded_ || want != last_ || items.size() != count_;
      if (fresh) {
        for (size_t i = 0; i < items.size() && i < n.kids.size(); ++i)
          static_cast<ChoiceItemW*>(n.kids[i]->w)->value(!want.empty() && propText(*items[i], "value") == want);
        seeded_ = true;
        last_ = want;
        count_ = items.size();
      }
    } else {
      for (size_t i = 0; i < items.size() && i < n.kids.size(); ++i) {
        if (n.kids[i]->type != items[i]->s) continue;
        auto* item = dynamic_cast<ItemComp<M>*>(n.kids[i]->comp.get());
        if (!item) continue;
        bool on = propBool(*items[i], "defaultChecked", false);
        if (val && val->kind == Kind::Obj)
          if (const Value* mine = val->get(keys_[i]); mine && !mine->isNull()) on = mine->kind == Kind::Bool && mine->b;
        if (bound) item->forget();
        item->seed(*n.kids[i], on);
      }
    }
    g->redraw();
  }
  int measure(Node& n, int w) override {
    pad_ = static_cast<GroupW*>(n.w)->variant == "clear" ? 0 : theme().cardPad;
    const int body = flex_.measure(n.kids, std::max(w - 2 * pad_, 1));
    return body ? body + 2 * pad_ : 0;
  }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x + pad_, y + pad_, n.h - 2 * pad_); }
  bool mayBeFlat() const override { return true; }
  bool field(const Node& n, FieldState& out) const override {
    out.name = name_;
    out.type = M == Glyph::Check ? "checkboxgroup" : M == Glyph::Radio ? "radiogroup" : "switchgroup";
    out.binding = n.binding;
    out.value = M == Glyph::Radio ? openui::json("") : openui::json::object();
    for (size_t i = 0; i < keys_.size() && i < n.kids.size(); ++i) {
      auto* item = dynamic_cast<ItemComp<M>*>(n.kids[i]->comp.get());
      if (!item || keys_[i].empty()) continue;
      const bool on = static_cast<ChoiceItemW*>(n.kids[i]->w)->value() != 0;
      if (M != Glyph::Radio)
        out.value[keys_[i]] = on;
      else if (on)
        out.value = keys_[i];
    }
    out.edited = n.binding.empty();  // the Session gets what the user sees
    return !name_.empty();
  }

 private:
  std::string name_;
  std::vector<std::string> keys_;
  Flex flex_;
  int pad_ = 0;
  bool seeded_ = false;
  std::string last_;
  size_t count_ = 0;
};

}  // namespace

// ───────────────────────────── Chips and OptionCards ─────────────────────────────

// A selectable pill (Chips) or card (OptionCards). The group is the form field: single picks
// are exclusive, multiple picks toggle, disabled items cannot be picked. Values are the item
// values in item order, seeded from defaultValue (a string or a list of strings).

class ChipW : public Fl_Button {
 public:
  std::string text;
  bool card = false;
  std::string subtitle;
  int titleH = 0, subH = 0;
  ChipW() : Fl_Button(0, 0, 10, 10) { box(FL_NO_BOX); }
  int layout(int width) {
    if (!card) return lineHeight(theme().font, theme().bodySize) + 10;
    const int tw = std::max(width - 24, 1);
    titleH = wrappedHeight(text, theme().fontBold, theme().bodySize, tw);
    subH = subtitle.empty() ? 0 : wrappedHeight(subtitle, theme().font, theme().smallSize, tw);
    return titleH + subH + 20;
  }
  void draw() override {
    const Palette& c = pal();
    const bool on = value() != 0, off = !active_r();
    if (card) {
      outlineRound(x(), y(), w(), h(), theme().cardRadius, on ? c.primary : c.border,
                   on ? fl_color_average(c.primary, c.card, 0.22f) : c.card);
      fl_font(theme().fontBold, theme().bodySize);
      fl_color(off ? c.muted : c.text);
      drawWrapped(text, x() + 12, y() + 8, std::max(w() - 24, 1), titleH);
      if (subH) {
        fl_font(theme().font, theme().smallSize);
        fl_color(c.muted);
        drawWrapped(subtitle, x() + 12, y() + 8 + titleH, std::max(w() - 24, 1), subH);
      }
    } else {
      fl_draw_box(boxPill(), x(), y(), w(), h(), on ? c.primary : c.tagGray);
      fl_font(theme().font, theme().bodySize);
      fl_color(off ? c.muted : on ? c.onPrimary : c.tagGrayText);
      drawLabel(ellipsize(text, theme().font, theme().bodySize, std::max(w() - 20, 1)), x() + 10, y(), w() - 20, h(),
                FL_ALIGN_CENTER);
    }
    if (Fl::focus() == this) strokeRound(x(), y(), w(), h(), card ? theme().cardRadius : h() / 2, c.focus);
  }
};

void chipCb(Fl_Widget*, void* d);

template <bool Card>
class PickItemComp : public Component {
 public:
  Fl_Widget* create(Node& n) override {
    auto* b = new ChipW();
    b->card = Card;
    b->type(FL_TOGGLE_BUTTON);
    if (!n.parent || n.parent->type != (Card ? "OptionCards" : "Chips")) b->hide();
    else b->callback(chipCb, &n);
    return b;
  }
  void update(Node& n, const Value& v, Host&) override {
    auto* b = static_cast<ChipW*>(n.w);
    b->text = Card ? propText(v, "title", propText(v, "label")) : propText(v, "label", propText(v, "value"));
    b->subtitle = propText(v, "subtitle");
    if (propBool(v, "disabled", false)) b->deactivate(); else b->activate();
    b->redraw();
  }
  int measure(Node& n, int w) override { return static_cast<ChipW*>(n.w)->layout(w); }
  int naturalWidth(Node& n, int) override {
    auto* b = static_cast<ChipW*>(n.w);
    return Card ? 180 : textWidth(b->text, theme().font, theme().bodySize) + 28;
  }
  bool hugs() const override { return !Card; }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    auto* b = static_cast<ChipW*>(n.w);
    out.push_back(b->text);
    if (Card && !b->subtitle.empty()) out.push_back(b->subtitle);
  }
  void seed(Node& n, bool on) {
    if (seeded_ && on == last_) return;
    seeded_ = true;
    last_ = on;
    static_cast<ChipW*>(n.w)->value(on);
    n.w->redraw();
  }

 private:
  bool seeded_ = false, last_ = false;
};

template <bool Card>
class PickGroupComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new Panel(); }
  void update(Node& n, const Value& v, Host& host) override {
    const auto items = comps(v, "items");
    host.syncKids(n, static_cast<Fl_Group*>(n.w), items);
    name_ = propText(v, "name");
    single_ = propText(v, "type", "single") != "multiple";
    keys_.clear();
    for (const Value* item : items) keys_.push_back(propText(*item, "value"));
    std::vector<std::string> want;
    if (const Value* d = prop(v, "defaultValue")) {
      if (d->kind == Kind::Str) want.push_back(d->s);
      else if (d->kind == Kind::Arr) for (const auto& e : *d->arr) if (e.kind == Kind::Str) want.push_back(e.s);
    }
    std::string key;
    for (const auto& s : want) key += s + "\x1f";
    const bool fresh = !seeded_ || key != seedKey_ || items.size() != count_;
    if (fresh) {
      for (size_t i = 0; i < items.size() && i < n.kids.size(); ++i)
        if (auto* item = dynamic_cast<PickItemComp<Card>*>(n.kids[i]->comp.get()))
          item->seed(*n.kids[i], std::find(want.begin(), want.end(), keys_[i]) != want.end());
      seeded_ = true;
      seedKey_ = key;
      count_ = items.size();
    }
  }
  void pick(Node& n, Node* item) {
    if (single_)
      for (auto& k : n.kids) if (k.get() != item) static_cast<ChipW*>(k->w)->value(0);
    FieldState now;
    field(n, now);
    n.owner->onValue(&n, openui::fromJson(now.value));
  }
  int measure(Node& n, int w) override {
    flex_.style = FlexStyle{};
    flex_.style.row = true;
    flex_.style.wrap = true;
    flex_.style.gap = 8;
    return flex_.measure(n.kids, w);
  }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x, y, n.h); }
  bool mayBeFlat() const override { return true; }
  bool field(const Node& n, FieldState& out) const override {
    out.name = name_;
    out.type = Card ? "optioncards" : "chips";
    out.binding = n.binding;
    out.edited = true;  // no $binding: the widget holds the value
    if (single_) {
      out.value = "";
      for (size_t i = 0; i < keys_.size() && i < n.kids.size(); ++i)
        if (static_cast<ChipW*>(n.kids[i]->w)->value()) { out.value = keys_[i]; break; }
    } else {
      out.value = openui::json::array();
      for (size_t i = 0; i < keys_.size() && i < n.kids.size(); ++i)
        if (static_cast<ChipW*>(n.kids[i]->w)->value()) out.value.push_back(keys_[i]);
    }
    return !name_.empty();
  }

 private:
  std::string name_;
  std::vector<std::string> keys_;
  Flex flex_;
  bool single_ = true, seeded_ = false;
  std::string seedKey_;
  size_t count_ = 0;
};

void chipCb(Fl_Widget*, void* d) {
  Node* item = static_cast<Node*>(d);
  Node* group = item->parent;
  if (!group) return;
  if (auto* g = dynamic_cast<PickGroupComp<false>*>(group->comp.get())) g->pick(*group, item);
  else if (auto* g = dynamic_cast<PickGroupComp<true>*>(group->comp.get())) g->pick(*group, item);
}

void registerChoices(Registry& r) {
  r.add<GroupComp<Glyph::Check>>("CheckBoxGroup");
  r.add<ItemComp<Glyph::Check>>("CheckBoxItem");
  r.add<GroupComp<Glyph::Radio>>("RadioGroup");
  r.add<ItemComp<Glyph::Radio>>("RadioItem");
  r.add<GroupComp<Glyph::Switch>>("SwitchGroup");
  r.add<ItemComp<Glyph::Switch>>("SwitchItem");
  r.add<PickGroupComp<false>>("Chips");
  r.add<PickItemComp<false>>("ChipItem");
  r.add<PickGroupComp<true>>("OptionCards");
  r.add<PickItemComp<true>>("OptionCard");
}

}  // namespace openui_fltk::components
