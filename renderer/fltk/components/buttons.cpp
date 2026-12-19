// Button and Buttons. The click runs the action through Surface::runAction, unchanged.
#include <algorithm>
#include <cstring>

#include "component.hpp"

namespace openui_fltk::components {
namespace {

class BtnW : public Fl_Button {
 public:
  std::string text, variant, kind;  // kind: "destructive" or empty
  int size = theme().bodySize, height = 30;
  BtnW() : Fl_Button(0, 0, 10, 10) {
    box(FL_NO_BOX);
    when(FL_WHEN_RELEASE);
  }
  int handle(int e) override {
    int r = Fl_Button::handle(e);
    if (e == FL_ENTER || e == FL_LEAVE) redraw();
    return r;
  }
  void draw() override {
    const Palette& c = pal();
    const bool down = value() != 0, hover = Fl::belowmouse() == this, primary = variant == "primary",
               tertiary = variant == "tertiary", destructive = kind == "destructive";
    Fl_Color bg = primary ? (down ? c.primaryDown : hover ? c.primaryHover : c.primary)
                          : (down ? c.secondaryDown : hover ? c.secondaryHover : c.secondary);
    Fl_Color edge = primary ? c.primaryDown : c.border;
    Fl_Color fg = primary ? c.onPrimary : c.text;
    if (destructive) {
      const Fl_Color red = c.closeHover;
      if (primary) {
        bg = down || hover ? fl_color_average(red, FL_BLACK, 0.85f) : red;
        edge = bg;
        fg = FL_WHITE;
      } else {
        fg = c.tagRedText;
      }
    }
    if (tertiary) {
      if (hover || down) fillRound(x(), y(), w(), h(), theme().controlRadius, c.secondaryHover);
    } else {
      outlineRound(x(), y(), w(), h(), theme().controlRadius, edge, bg);
    }
    if (Fl::focus() == this) {
      fl_color(primary ? c.onPrimary : c.focus);
      fl_rect(x() + 3, y() + 3, w() - 6, h() - 6);
    }
    fl_font(theme().font, size);
    fl_color(fg);
    drawLabel(ellipsize(text, theme().font, size, std::max(w() - 12, 1)), x() + 6, y(), w() - 12, h(), FL_ALIGN_CENTER);
  }
};

void buttonCb(Fl_Widget*, void* d);

class ButtonComp : public Component {
 public:
  Value action;  // `action` then `share`, as one action; without either, the label goes to the assistant

  Fl_Widget* create(Node& n) override {
    auto* b = new BtnW();
    b->callback(buttonCb, &n);
    return b;
  }
  void update(Node& n, const Value& v, Host& host) override {
    auto* b = static_cast<BtnW*>(n.w);
    b->text = propText(v, "label");
    b->variant = propText(v, "variant", defaultVariant(host.library()));
    b->kind = propText(v, "type");
    const std::string s = propText(v, "size", "medium");
    b->size = s == "extra-small" ? 11 : s == "small" ? 12 : s == "large" ? 16 : theme().bodySize;
    const int lh = lineHeight(theme().font, b->size);
    b->height = s == "extra-small" ? lh + 6 : s == "small" ? lh + 10 : s == "large" ? lh + 20 : std::max(30, lh + 14);
    b->redraw();
    Value merged;
    merged.kind = Kind::Action;
    merged.steps = std::make_shared<std::vector<openui::ActionStep>>();
    auto absorb = [&](const Value& a) {
      if (a.kind == Kind::Action && a.steps && merged.kind == Kind::Action)
        merged.steps->insert(merged.steps->end(), a.steps->begin(), a.steps->end());
    };
    bool declared = false;
    for (const char* k : {"action", "share"}) {
      const Value* a = prop(v, k);
      if (!a || a->kind == Kind::Null) continue;
      declared = true;
      if (a->kind == Kind::Arr && a->arr)
        for (const Value& one : *a->arr) absorb(one);
      else if (a->kind == Kind::Obj && std::strcmp(k, "action") == 0)
        merged = *a;  // {type:"open_url",...}
      else
        absorb(*a);
    }
    if (!declared) {  // the reference button's default (as openui::Session does)
      openui::ActionStep step;
      step.name = "ToAssistant";
      const Value* label = prop(v, "label");
      step.args.push_back(label ? *label : Value::str(""));
      merged.steps->push_back(std::move(step));
    }
    action = std::move(merged);
  }
  int measure(Node& n, int) override { return static_cast<BtnW*>(n.w)->height; }
  int naturalWidth(Node& n, int) override {
    auto* b = static_cast<BtnW*>(n.w);
    const bool small = b->size < theme().bodySize;
    return std::max(small ? 48 : 72, textWidth(b->text, theme().font, b->size) + (small ? 20 : 32));
  }
  bool hugs() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override { out.push_back(static_cast<BtnW*>(n.w)->text); }

 private:
  // Upstream buttons are primary unless told otherwise (its variants include "tertiary"); the test
  // library has no default. Without Surface::useLibrary the renderer cannot tell: secondary.
  static std::string defaultVariant(const openui::Library* lib) {
    if (!lib) return "secondary";
    const auto it = lib->components.find("Button");
    if (it == lib->components.end()) return "secondary";
    for (const auto& p : it->second.props)
      if (p.name == "variant" && p.schema.contains("enum"))
        for (const auto& e : p.schema["enum"])
          if (e == "tertiary") return "primary";
    return "secondary";
  }
};

void buttonCb(Fl_Widget*, void* d) {
  auto* n = static_cast<Node*>(d);
  Surface* owner = n->owner;
  // A copy: a host hook may call Surface::reset(), which frees the node.
  const Value action = static_cast<ButtonComp*>(n->comp.get())->action;
  owner->runAction(action, n);
}

class ButtonsComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new Panel(); }
  void update(Node& n, const Value& v, Host& host) override {
    flex_.style = flexStyle(v, /*defaultRow=*/true);
    flex_.style.wrap = true;
    host.syncKids(n, static_cast<Fl_Group*>(n.w), comps(v, "buttons"));
  }
  int measure(Node& n, int w) override { return flex_.measure(n.kids, w); }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x, y, n.h); }
  int naturalWidth(Node& n, int avail) override {
    int total = 0;
    for (auto& k : n.kids) {
      const int w = std::max(k->comp->naturalWidth(*k, avail), 0);
      total = flex_.style.row ? total + w + (total ? flex_.style.gap : 0) : std::max(total, w);
    }
    return total;
  }
  bool mayBeFlat() const override { return true; }

 private:
  Flex flex_;
};

}  // namespace

void registerButtons(Registry& r) {
  r.add<ButtonComp>("Button");
  r.add<ButtonsComp>("Buttons");
}

}  // namespace openui_fltk::components
