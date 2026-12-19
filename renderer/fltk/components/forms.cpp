// Form, FormControl, Input, TextArea, Select, SelectItem and Slider. State is written only through the
// Surface callbacks (onInput, onChoice, onValue).
#include <algorithm>
#include <cmath>

#include <FL/Fl_Box.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Menu_Item.H>
#include <FL/Fl_Slider.H>

#include "component.hpp"

namespace openui_fltk::components {
namespace {

// ───────────────────────────── Input and TextArea ─────────────────────────────

class InputW : public Fl_Input {
 public:
  std::string placeholder;
  InputW() : Fl_Input(0, 0, 10, 10) {
    box(boxField());
    when(FL_WHEN_CHANGED);
  }
  static int heightOf() { return std::max(30, lineHeight(theme().font, theme().bodySize) + 14); }
  void draw() override {
    const Palette& c = pal();  // read at draw time: a theme switch needs no update pass
    color(c.field);
    textcolor(c.text);
    cursor_color(c.text);
    selection_color(c.selection);
    textfont(theme().font);
    textsize(theme().bodySize);
    Fl_Input::draw();
    if (Fl::focus() == this) strokeRound(x(), y(), w(), h(), theme().controlRadius, c.focus);
    if (!placeholder.empty() && value()[0] == 0) {
      fl_font(textfont(), textsize());
      fl_color(pal().muted);
      int bx = x() + Fl::box_dx(box()) + 5, bw = w() - Fl::box_dw(box()) - 10;
      const bool multi = input_type() == FL_MULTILINE_INPUT;
      fl_push_clip(bx, y(), bw, h());
      fl_draw(placeholder.c_str(), bx,
              multi ? y() + Fl::box_dy(box()) + fl_height() - fl_descent() : y() + (h() + fl_height()) / 2 - fl_descent());
      fl_pop_clip();
    }
  }
};

void inputCb(Fl_Widget*, void* d) {
  auto* n = static_cast<Node*>(d);
  n->owner->onInput(n);
}

// A validation message, in the theme's error colour.
void drawError(const std::string& text, int x, int y, int w, int h) {
  fl_font(theme().font, theme().smallSize);
  fl_color(pal().error);
  drawWrapped(text, x, y, w, h);
}
int errorHeight(const std::string& text, int w) {
  return text.empty() ? 0 : wrappedHeight(text, theme().font, theme().smallSize, w);
}

class InputComp : public Component {
 public:
  Fl_Widget* create(Node& n) override {
    auto* in = new InputW();
    in->callback(inputCb, &n);
    return in;
  }
  void update(Node& n, const Value& v, Host& host) override {
    auto* in = static_cast<InputW*>(n.w);
    in->placeholder = propText(v, "placeholder");
    const std::string type = propText(v, "type");
    const int want = type == "password" ? FL_SECRET_INPUT : type == "number" ? FL_FLOAT_INPUT : FL_NORMAL_INPUT;
    if (in->input_type() != want) in->type(static_cast<uchar>(want));
    fill(n, v, host);
  }
  int measure(Node&, int) override { return InputW::heightOf(); }
  bool field(const Node& n, FieldState& out) const override {
    if (name_.empty()) return false;
    auto* in = static_cast<InputW*>(n.w);
    out.name = name_;
    out.type = n.type == "TextArea" ? "textarea" : "input";
    out.binding = n.binding;
    out.value = in->value();
    out.edited = n.binding.empty() && in->value() != (hasLiteral_ ? literal_ : "");
    out.secret = in->input_type() == FL_SECRET_INPUT;
    return true;
  }

 protected:
  void fill(Node& n, const Value& v, Host& host) {
    auto* in = static_cast<InputW*>(n.w);
    name_ = propText(v, "name");
    const Value* val = prop(v, "value");
    if (val && val->kind == Kind::Binding) {
      n.binding = val->s;
      const Value* s = host.stateOf(val->s);
      const std::string t = s ? show(*s) : "";
      if (t != in->value()) in->value(t.c_str());  // untouched when it already matches: cursor and focus stay
    } else {
      n.binding.clear();
      if (val && val->kind != Kind::Null) {
        const std::string lit = show(*val);
        if (!hasLiteral_ || lit != literal_) in->value(lit.c_str());  // a literal only seeds the field
        hasLiteral_ = true;
        literal_ = lit;
      }
    }
    in->redraw();
  }

 private:
  bool hasLiteral_ = false;
  std::string literal_;
  std::string name_;
};

class TextAreaComp : public InputComp {
 public:
  Fl_Widget* create(Node& n) override {
    auto* w = static_cast<InputW*>(InputComp::create(n));
    w->type(FL_MULTILINE_INPUT_WRAP);
    return w;
  }
  void update(Node& n, const Value& v, Host& host) override {
    static_cast<InputW*>(n.w)->placeholder = propText(v, "placeholder");
    rows_ = static_cast<int>(std::clamp(propNum(v, "rows", 3), 1.0, 20.0));
    fill(n, v, host);
  }
  int measure(Node&, int) override { return rows_ * lineHeight(theme().font, theme().bodySize) + 14; }

 private:
  int rows_ = 3;
};

// ───────────────────────────── Select ─────────────────────────────

class ChoiceW : public Fl_Choice {
 public:
  std::string placeholder;
  int height = 30;
  ChoiceW() : Fl_Choice(0, 0, 10, 10) {
    box(boxField());
    down_box(boxField());
  }
  int handle(int e) override { return e == FL_MOUSEWHEEL ? 0 : Fl_Choice::handle(e); }  // the wheel scrolls the page
  // Drawn here (not by Fl_Choice) so the box, the arrow and the text follow the theme. The popup
  // menu reads color(), textcolor() and selection_color() of this widget.
  void draw() override {
    const Palette& c = pal();
    color(c.field);
    textcolor(c.text);
    labelcolor(c.muted);
    selection_color(c.selection);
    textfont(theme().font);
    textsize(theme().bodySize);
    const bool hover = Fl::belowmouse() == this;
    fl_draw_box(boxField(), x(), y(), w(), h(), hover ? c.secondaryHover : c.field);
    const int arrowW = 22, pad = 4;
    fl_draw_arrow(Fl_Rect(x() + w() - arrowW - pad, y() + pad, arrowW, h() - 2 * pad), FL_ARROW_CHOICE, FL_ORIENT_NONE,
                  active_r() ? c.muted : fl_inactive(c.muted));
    const int xx = x() + 3, yy = y() + 3, ww = w() - arrowW - pad - 6, hh = h() - 6;
    if (mvalue()) {
      Fl_Menu_Item m = *mvalue();
      if (active_r()) m.activate();
      else m.deactivate();
      fl_push_clip(xx, yy, std::max(ww, 1), hh);
      fl_draw_shortcut = 2;  // makes '&' disappear from the label, as Fl_Choice does
      m.draw(xx, yy, ww, hh, this, 0);
      fl_draw_shortcut = 0;
      fl_pop_clip();
    } else if (!placeholder.empty()) {
      fl_font(theme().font, theme().bodySize);
      fl_color(c.muted);
      drawLabel(placeholder, xx + 4, yy, std::max(ww - 4, 1), hh, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }
    if (Fl::focus() == this) strokeRound(x(), y(), w(), h(), theme().controlRadius, c.focus);
  }
};

// Escapes what Fl_Menu_::add would interpret in a label: '/' (submenu), '&' (shortcut), leading '@'.
std::string menuEscape(const std::string& s) {
  std::string o;
  if (!s.empty() && s[0] == '@') o += '@';
  for (char c : s) {
    if (c == '\\' || c == '/') { o += '\\'; o += c; }
    else if (c == '&') o += "&&";
    else o += c;
  }
  return o;
}

void choiceCb(Fl_Widget*, void* d) {
  auto* n = static_cast<Node*>(d);
  n->owner->onChoice(n);
}

class SelectComp : public Component {
 public:
  Fl_Widget* create(Node& n) override {
    auto* c = new ChoiceW();
    c->callback(choiceCb, &n);
    return c;
  }
  void update(Node& n, const Value& v, Host& host) override {
    auto* c = static_cast<ChoiceW*>(n.w);
    name_ = propText(v, "name");
    c->placeholder = propText(v, "placeholder");
    const std::string size = propText(v, "size", "medium");
    c->height = size == "small" ? InputW::heightOf() - 4 : size == "large" ? InputW::heightOf() + 8 : InputW::heightOf();
    std::vector<std::pair<std::string, std::string>> items;
    for (const Value* e : comps(v, "items"))
      if (e->s == "SelectItem") {
        const std::string value = propText(*e, "value");
        const std::string label = propText(*e, "label", value);
        items.emplace_back(value, label.empty() ? value : label);
      }
    int cur = c->value();
    if (items != n.items) {
      n.items = items;
      c->clear();
      for (const auto& it : n.items) c->add(menuEscape(it.second).c_str());
      cur = -2;  // force the selection below
    }
    int want = -1;
    const Value* val = prop(v, "value");
    if (val && val->kind == Kind::Binding) {
      n.binding = val->s;
      const Value* s = host.stateOf(val->s);
      const std::string key = s ? show(*s) : "";
      for (size_t i = 0; i < n.items.size(); ++i)
        if (n.items[i].first == key) { want = static_cast<int>(i); break; }
    } else {
      n.binding.clear();
      // Without a placeholder the first item is selected; with one, nothing is until the user picks.
      want = cur >= 0 ? cur : (n.items.empty() || !c->placeholder.empty() ? -1 : 0);
      if (val && val->kind == Kind::Str)
        for (size_t i = 0; i < n.items.size(); ++i)
          if (n.items[i].first == val->s) { want = static_cast<int>(i); break; }
    }
    if (want != cur) c->value(want);
    c->redraw();
  }
  int measure(Node& n, int) override { return static_cast<ChoiceW*>(n.w)->height; }
  bool field(const Node& n, FieldState& out) const override {
    if (name_.empty()) return false;
    const int i = static_cast<ChoiceW*>(n.w)->value();
    out.name = name_;
    out.type = "select";
    out.binding = n.binding;
    out.value = i >= 0 && i < static_cast<int>(n.items.size()) ? n.items[i].first : "";
    out.edited = n.binding.empty();  // what is selected (or nothing) is what the user sees
    return true;
  }

 private:
  std::string name_;
};

// ───────────────────────────── Slider ─────────────────────────────

// Slider with a round track (filled up to the knob) and a round knob. Uses FLTK's own geometry
// (knob size, travel) so the mouse handling of Fl_Slider matches what is drawn.
class SliderW : public Fl_Slider {
 public:
  bool ticks = false;
  SliderW() : Fl_Slider(0, 0, 10, 10) {
    type(FL_HOR_NICE_SLIDER);
    box(FL_NO_BOX);
  }
  void draw() override {
    const Palette& c = pal();
    double val = 0.5;
    if (minimum() != maximum()) val = std::clamp((value() - minimum()) / (maximum() - minimum()), 0.0, 1.0);
    const int knob = std::max(h() / 2 + 5, static_cast<int>(slider_size() * w() + .5));
    const int kx = x() + static_cast<int>(val * (w() - knob) + .5), cy = y() + h() / 2, trackH = 6;
    fl_draw_box(boxPill(), x(), cy - trackH / 2, w(), trackH, c.track);
    fl_draw_box(boxPill(), x(), cy - trackH / 2, kx - x() + knob / 2, trackH, c.thumb);
    const double count = step() > 0 ? std::fabs(maximum() - minimum()) / step() : 0;
    if (ticks && count >= 1 && count <= 50) {
      fl_color(c.muted);
      for (int i = 0; i <= static_cast<int>(count); ++i) {
        const int tx = x() + knob / 2 + static_cast<int>(i / count * (w() - knob) + .5);
        fl_line(tx, cy + trackH, tx, cy + trackH + 3);
      }
    }
    const bool hot = Fl::belowmouse() == this || Fl::pushed() == this;
    fl_draw_box(boxPill(), kx, cy - knob / 2, knob, knob, hot ? c.thumbHover : c.thumb);
    if (Fl::focus() == this) strokeRound(kx - 2, cy - knob / 2 - 2, knob + 4, knob + 4, (knob + 4) / 2, c.focus);
  }
  int handle(int e) override {
    int r = Fl_Slider::handle(e);
    if (e == FL_ENTER || e == FL_LEAVE) redraw();
    return r;
  }
};

// Label row (with the current value on the right) above the track.
class SliderPanel : public Panel {
 public:
  Fl_Box* label = nullptr;
  SliderW* slider = nullptr;
  void draw() override {
    Panel::draw();
    const std::string v = fmtNum(slider->value());
    fl_font(theme().font, 13);
    fl_color(pal().muted);
    const int w13 = textWidth(v, theme().font, 13) + 4;
    drawLabel(v, x() + w() - w13, y(), w13, 22, FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
  }
};

void sliderCb(Fl_Widget*, void* d) {
  auto* n = static_cast<Node*>(d);
  n->w->redraw();  // the value readout
  FieldState now;
  n->comp->field(*n, now);
  n->owner->onValue(n, openui::fromJson(now.value));
}

double firstNumber(const Value* v, double fallback) {
  if (v && v->kind == Kind::Arr && !v->arr->empty()) v = &v->arr->front();
  return v && v->kind == Kind::Num && std::isfinite(v->n) ? v->n : fallback;
}

// Slider(name, variant, min, max, step, defaultValue[], label, rules, value[]) upstream,
// Slider(label, value, min, max) in the spike library.
class SliderComp : public Component {
 public:
  Fl_Widget* create(Node& n) override {
    auto* g = new SliderPanel();
    g->label = new Fl_Box(0, 0, 10, 22);
    g->label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    g->label->labelsize(13);
    g->slider = new SliderW();
    g->slider->callback(sliderCb, &n);
    g->slider->when(FL_WHEN_CHANGED);
    g->add(g->label);
    g->add(g->slider);
    return g;
  }
  void update(Node& n, const Value& v, Host& host) override {
    auto* g = static_cast<SliderPanel*>(n.w);
    name_ = propText(v, "name");
    text_ = propText(v, "label");
    g->label->copy_label(text_.c_str());
    g->label->labelcolor(pal().text);
    const bool upstream = prop(v, "variant") != nullptr;
    list_ = upstream;
    const double lo = propNum(v, "min", 0), hi = propNum(v, "max", 100);
    g->slider->bounds(lo, hi);
    const double step = propNum(v, "step", 0);
    g->slider->step(step > 0 ? step : std::fabs(hi - lo) > 1 ? 1 : 0.01);
    g->slider->ticks = propText(v, "variant") == "discrete";
    const Value* val = prop(v, "value");
    const bool bound = val && val->kind == Kind::Binding;
    n.binding = bound ? val->s : "";
    const Value* r = resolve(val, host);
    // One knob is drawn: the other numbers of a longer list are kept as they are.
    others_.clear();
    const Value* list = r && r->kind == Kind::Arr ? r : prop(v, "defaultValue");
    if (list && list->kind == Kind::Arr)
      for (size_t i = 1; i < list->arr->size(); ++i) others_.push_back(openui::toJson((*list->arr)[i]));
    const double seed = firstNumber(r, firstNumber(prop(v, "defaultValue"), upstream ? lo : 0));
    // A bound slider follows the state; otherwise a new source value only seeds what the user sees.
    if (bound || !seeded_ || seed != seed_) {
      if (std::fabs(g->slider->value() - seed) > 1e-9) g->slider->value(seed);
      seeded_ = true;
      seed_ = seed;
    }
    g->redraw();
  }
  int measure(Node&, int) override { return 50; }
  // Only a Slider with a `name` (the upstream one) is a form field.
  bool field(const Node& n, FieldState& out) const override {
    const double now = static_cast<SliderPanel*>(n.w)->slider->value();
    out.name = name_;
    out.type = "slider";
    out.binding = n.binding;
    if (list_) {
      out.value = openui::json::array({openui::toJson(Value::number(now))});
      for (const auto& other : others_) out.value.push_back(other);
    } else {
      out.value = openui::toJson(Value::number(now));
    }
    out.edited = n.binding.empty() && std::fabs(now - seed_) > 1e-9;
    return !name_.empty();
  }
  void place(Node& n, int x, int y) override {
    auto* g = static_cast<SliderPanel*>(n.w);
    g->label->resize(x, y, std::max(n.pw - 60, 1), 22);
    g->slider->resize(x, y + 24, n.pw, 22);
  }
  void texts(const Node&, std::vector<std::string>& out) const override {
    if (!text_.empty()) out.push_back(text_);
  }

 private:
  std::string name_, text_;
  openui::json::array_t others_;
  bool list_ = false;  // the value is a list of numbers, as upstream
  double seed_ = 0;
  bool seeded_ = false;
};

// ───────────────────────────── Form and FormControl ─────────────────────────────

// The messages of the fields that have no FormControl go under the form.
class FormW : public Panel {
 public:
  std::string error;
  int errorH = 0;
  void draw() override {
    Panel::draw();
    if (errorH) drawError(error, x(), y() + h() - errorH, w(), errorH);
  }
};

// Form(name, buttons, fields) upstream: the fields, then the buttons. Form(name, children) otherwise.
class FormComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new FormW(); }
  void update(Node& n, const Value& v, Host& host) override {
    const Value* name = prop(v, "name");
    named_ = name && name->kind == Kind::Str;
    name_ = named_ ? name->s : "";
    std::vector<const Value*> kids = comps(v, "children");
    for (const char* k : {"fields", "buttons"})
      for (const Value* c : comps(v, k)) kids.push_back(c);
    flex_.style = FlexStyle{};  // the theme's gap, so a host theme applies to forms too
    host.syncKids(n, static_cast<Fl_Group*>(n.w), kids);
  }
  int measure(Node& n, int w) override {
    auto* f = static_cast<FormW*>(n.w);
    const int body = flex_.measure(n.kids, w);
    f->errorH = errorHeight(f->error, w);
    return body + (f->errorH ? f->errorH + flex_.style.gap : 0);
  }
  void place(Node& n, int x, int y) override {
    const int errorH = static_cast<FormW*>(n.w)->errorH;
    flex_.place(n.kids, x, y, n.h - (errorH ? errorH + flex_.style.gap : 0));
  }
  bool mayBeFlat() const override { return true; }
  const std::string* formName() const override { return named_ ? &name_ : nullptr; }
  void setError(Node& n, const std::string& text) override { static_cast<FormW*>(n.w)->error = text; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    Component::texts(n, out);
    const std::string& error = static_cast<FormW*>(n.w)->error;
    size_t start = 0;
    while (start < error.size()) {  // one text per field
      size_t end = error.find('\n', start);
      if (end == std::string::npos) end = error.size();
      out.push_back(error.substr(start, end - start));
      start = end + 1;
    }
  }

 private:
  Flex flex_;
  bool named_ = false;
  std::string name_;
};

class FieldW : public Panel {
 public:
  std::string label, hint, error;
  bool required = false;
  int labelH = 0, hintH = 0, errorH = 0;
  void draw() override {
    if (damage() & ~FL_DAMAGE_CHILD) {
      fl_font(theme().fontBold, 13);
      fl_color(pal().text);
      if (labelH) drawWrapped(label + (required ? " *" : ""), x(), y(), w(), labelH);
      fl_font(theme().font, theme().smallSize);
      fl_color(pal().muted);
      if (hintH) drawWrapped(hint, x(), y() + h() - hintH, w(), hintH);
      if (errorH) drawError(error, x(), y() + h() - errorH - (hintH ? hintH + 4 : 0), w(), errorH);
    }
    draw_children();
  }
};

class FormControlComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new FieldW(); }
  void update(Node& n, const Value& v, Host& host) override {
    auto* f = static_cast<FieldW*>(n.w);
    f->label = propText(v, "label");
    f->hint = propText(v, "hint");
    f->required = false;
    const auto input = comps(v, "input");
    if (!input.empty())
      if (const Value* rules = prop(*input.front(), "rules"))
        if (rules->kind == Kind::Obj) f->required = propBool(*rules, "required", false);
    flex_.style = FlexStyle{};
    host.syncKids(n, f, input);
    f->redraw();
  }
  int measure(Node& n, int w) override {
    auto* f = static_cast<FieldW*>(n.w);
    f->labelH = f->label.empty() ? 0 : wrappedHeight(f->label + " *", theme().fontBold, 13, w);
    f->hintH = f->hint.empty() ? 0 : wrappedHeight(f->hint, theme().font, theme().smallSize, w);
    f->errorH = errorHeight(f->error, w);
    const int body = flex_.measure(n.kids, w);
    top_ = f->labelH + (body ? 4 : 0);  // no input yet: nothing below the label
    return top_ + body + (f->errorH ? f->errorH + 4 : 0) + (f->hintH ? f->hintH + 4 : 0);
  }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x, y + top_, 0); }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    auto* f = static_cast<FieldW*>(n.w);
    out.push_back(f->label);
    Component::texts(n, out);
    if (!f->error.empty()) out.push_back(f->error);
    if (!f->hint.empty()) out.push_back(f->hint);
  }
  void setError(Node& n, const std::string& text) override {
    auto* f = static_cast<FieldW*>(n.w);
    f->error = text;
    f->redraw();
  }

 private:
  Flex flex_;
  int top_ = 0;
};

}  // namespace

void registerForms(Registry& r) {
  r.add<FormComp>("Form");
  r.add<FormControlComp>("FormControl");
  r.add<InputComp>("Input");
  r.add<TextAreaComp>("TextArea");
  r.add<SelectComp>("Select");
  r.add<DataComponent>("SelectItem");
  r.add<SliderComp>("Slider");
}

}  // namespace openui_fltk::components
