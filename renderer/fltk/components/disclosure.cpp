// Tabs, TabItem, Accordion and AccordionItem. Which tab or section is open is widget state, not
// document state: a click only lays the tree out again. While the document streams, and until the
// user chooses, the open tab or section follows what is being written; when the stream ends it is
// the first one again, so a segmented replay ends in the state of a one-shot rendering.
#include <algorithm>

#include "component.hpp"

namespace openui_fltk::components {
namespace {

// ───────────────────────────── Tabs ─────────────────────────────

class TabButton : public Fl_Button {
 public:
  std::string text;
  bool selected = false;
  TabButton() : Fl_Button(0, 0, 10, 10) { box(FL_NO_BOX); }
  int handle(int e) override {
    const int r = Fl_Button::handle(e);
    if (e == FL_ENTER || e == FL_LEAVE) redraw();
    return r;
  }
  void draw() override {
    const Palette& c = pal();
    if (Fl::belowmouse() == this) fillRound(x(), y(), w(), h() - 2, theme().controlRadius, c.secondaryHover);
    const Fl_Font f = selected ? theme().fontBold : theme().font;
    fl_font(f, theme().bodySize);
    fl_color(selected ? c.text : c.muted);
    drawLabel(ellipsize(text, f, theme().bodySize, std::max(w() - 12, 1)), x() + 6, y(), w() - 12, h() - 2, FL_ALIGN_CENTER);
    fl_color(selected ? c.primary : c.border);
    fl_rectf(x(), y() + h() - 2, w(), selected ? 2 : 1);
    if (Fl::focus() == this) strokeRound(x(), y(), w(), h() - 2, theme().controlRadius, c.focus);
  }
};

class TabsW : public Panel {
 public:
  Panel* head = nullptr;
  Panel* body = nullptr;
  TabsW() {
    begin();
    head = new Panel();
    body = new Panel();
    end();
  }
};

void tabCb(Fl_Widget* b, void* d);

class TabsComp : public Component {
 public:
  static constexpr int kTabH = 32;
  Fl_Widget* create(Node&) override { return new TabsW(); }
  void update(Node& n, const Value& v, Host& host) override {
    auto* t = static_cast<TabsW*>(n.w);
    const auto items = comps(v, "items");
    host.syncKids(n, t->body, items);
    const int count = static_cast<int>(items.size());
    while (t->head->children() > count) {
      Fl_Widget* last = t->head->child(t->head->children() - 1);
      t->head->remove(last);
      Fl::delete_widget(last);
    }
    while (t->head->children() < count) {
      Fl_Group* saved = Fl_Group::current();
      Fl_Group::current(nullptr);
      auto* b = new TabButton();
      b->callback(tabCb, &n);
      t->head->add(b);
      Fl_Group::current(saved);
    }
    std::vector<size_t> sizes;
    for (int i = 0; i < count; ++i) {
      static_cast<TabButton*>(t->head->child(i))->text = propText(*items[i], "trigger", propText(*items[i], "value"));
      const Value* content = prop(*items[i], "content");
      sizes.push_back(content ? openui::toJson(*content).dump(-1, ' ', false, openui::json::error_handler_t::replace).size() : 0);
    }
    // A choice that no longer exists (fewer tabs than before) is dropped: the default applies again.
    if (picked_ && selected_ >= count) {
      picked_ = false;
      selected_ = 0;
    }
    if (!picked_) {
      if (!host.streaming()) {
        selected_ = 0;  // the stream is over: the tab a one-shot rendering shows, not the last one written
      } else if (!sizes_.empty()) {
        // While the document streams and the user has not chosen, follow the tab being written (as upstream).
        for (int i = 0; i < count; ++i)
          if (sizes[i] > (i < static_cast<int>(sizes_.size()) ? sizes_[i] : 0)) selected_ = i;
      }
    }
    sizes_ = std::move(sizes);
    selected_ = std::clamp(selected_, 0, std::max(count - 1, 0));
    apply(n);
  }
  void select(Node& n, int i) {
    selected_ = i;
    picked_ = true;
    apply(n);
    n.owner->relayout();
  }
  int measure(Node& n, int w) override {
    auto* t = static_cast<TabsW*>(n.w);
    // Header buttons take their natural width and wrap onto more lines when they do not fit.
    at_.clear();
    int x = 0, y = 0;
    for (int i = 0; i < t->head->children(); ++i) {
      auto* b = static_cast<TabButton*>(t->head->child(i));
      const int bw = std::min(textWidth(b->text, theme().fontBold, theme().bodySize) + 24, w);
      if (x && x + bw > w) {
        x = 0;
        y += kTabH;
      }
      at_.push_back({x, y, bw});
      x += bw;
    }
    headH_ = t->head->children() ? y + kTabH : 0;
    int body = 0;
    if (selected_ < static_cast<int>(n.kids.size())) body = measureNode(*n.kids[selected_], w);
    return headH_ + (body ? theme().gap + body : 0);
  }
  void place(Node& n, int x, int y) override {
    auto* t = static_cast<TabsW*>(n.w);
    t->head->Fl_Widget::resize(x, y, n.pw, headH_);
    for (int i = 0; i < t->head->children() && i < static_cast<int>(at_.size()); ++i)
      t->head->child(i)->resize(x + at_[i].x, y + at_[i].y, at_[i].w, kTabH);
    const int top = headH_ + theme().gap;
    t->body->Fl_Widget::resize(x, y + std::min(top, n.h), n.pw, std::max(n.h - top, 0));
    if (selected_ < static_cast<int>(n.kids.size())) placeNode(*n.kids[selected_], x, y + std::min(top, n.h));
  }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    auto* t = static_cast<TabsW*>(n.w);
    for (int i = 0; i < t->head->children(); ++i) out.push_back(static_cast<TabButton*>(t->head->child(i))->text);
    Component::texts(n, out);  // the hidden tabs add nothing
  }

 private:
  struct At {
    int x, y, w;
  };
  void apply(Node& n) {
    auto* t = static_cast<TabsW*>(n.w);
    for (int i = 0; i < static_cast<int>(n.kids.size()); ++i) {
      if (i == selected_) n.kids[i]->w->show();
      else n.kids[i]->w->hide();
    }
    for (int i = 0; i < t->head->children(); ++i) {
      static_cast<TabButton*>(t->head->child(i))->selected = i == selected_;
      t->head->child(i)->redraw();
    }
  }
  std::vector<At> at_;
  std::vector<size_t> sizes_;
  int selected_ = 0, headH_ = 0;
  bool picked_ = false;
};

void tabCb(Fl_Widget* b, void* d) {
  auto* n = static_cast<Node*>(d);
  auto* t = static_cast<TabsW*>(n->w);
  static_cast<TabsComp*>(n->comp.get())->select(*n, t->head->find(b));
}

class TabItemComp : public Component {
 public:
  Fl_Widget* create(Node& n) override {
    auto* w = new Panel();
    if (!n.parent || n.parent->type != "Tabs") w->hide();  // only exists inside Tabs
    return w;
  }
  void update(Node& n, const Value& v, Host& host) override {
    flex_.style = FlexStyle{};
    host.syncKids(n, static_cast<Fl_Group*>(n.w), comps(v, "content"));
  }
  int measure(Node& n, int w) override { return flex_.measure(n.kids, w); }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x, y, n.h); }
  bool mayBeFlat() const override { return true; }

 private:
  Flex flex_;
};

// ───────────────────────────── Accordion ─────────────────────────────

class SectionButton : public Fl_Button {
 public:
  std::string text;
  bool open = false;
  SectionButton() : Fl_Button(0, 0, 10, 10) { box(FL_NO_BOX); }
  int handle(int e) override {
    const int r = Fl_Button::handle(e);
    if (e == FL_ENTER || e == FL_LEAVE) redraw();
    return r;
  }
  void draw() override {
    const Palette& c = pal();
    outlineRound(x(), y(), w(), h(), theme().controlRadius, c.border, Fl::belowmouse() == this ? c.secondaryHover : c.card);
    fl_font(theme().fontBold, theme().bodySize);
    fl_color(c.text);
    drawLabel(ellipsize(text, theme().fontBold, theme().bodySize, std::max(w() - 44, 1)), x() + 12, y(), w() - 44, h(),
              FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    fl_draw_arrow(Fl_Rect(x() + w() - 28, y() + 8, 16, h() - 16), FL_ARROW_SINGLE, open ? FL_ORIENT_DOWN : FL_ORIENT_RIGHT,
                  c.muted);
    if (Fl::focus() == this) strokeRound(x(), y(), w(), h(), theme().controlRadius, c.focus);
  }
};

class SectionW : public Panel {
 public:
  SectionButton* head = nullptr;
  Panel* body = nullptr;
  SectionW() {
    begin();
    head = new SectionButton();
    body = new Panel();
    end();
  }
};

void sectionCb(Fl_Widget*, void* d);

class AccordionItemComp : public Component {
 public:
  static constexpr int kHeadH = 34;
  bool open = false;
  std::string trigger;
  Fl_Widget* create(Node& n) override {
    auto* w = new SectionW();
    w->head->callback(sectionCb, &n);
    if (!n.parent || n.parent->type != "Accordion") w->hide();  // only exists inside an Accordion
    return w;
  }
  void update(Node& n, const Value& v, Host& host) override {
    auto* s = static_cast<SectionW*>(n.w);
    trigger = propText(v, "trigger", propText(v, "value"));
    s->head->text = trigger;
    flex_.style = FlexStyle{};
    host.syncKids(n, s->body, comps(v, "content"));
    s->redraw();
  }
  void setOpen(Node& n, bool value) {
    auto* s = static_cast<SectionW*>(n.w);
    open = value;
    s->head->open = value;
    if (value) s->body->show();
    else s->body->hide();
    s->head->redraw();
  }
  int measure(Node& n, int w) override {
    const int body = open ? flex_.measure(n.kids, std::max(w - 24, 1)) : 0;
    pad_ = body ? 8 : 0;  // nothing written yet: no padding, so the empty children stay inside
    return kHeadH + body + 2 * pad_;
  }
  void place(Node& n, int x, int y) override {
    auto* s = static_cast<SectionW*>(n.w);
    s->head->resize(x, y, n.pw, kHeadH);
    s->body->Fl_Widget::resize(x, y + kHeadH, n.pw, n.h - kHeadH);
    if (open) flex_.place(n.kids, x + std::min(12, n.pw), y + kHeadH + pad_, n.h - kHeadH - 2 * pad_);
  }
  bool showsKids() const override { return open; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    out.push_back(trigger);
    Component::texts(n, out);
  }

 private:
  Flex flex_;
  int pad_ = 0;
};

class AccordionComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new Panel(); }
  void update(Node& n, const Value& v, Host& host) override {
    const auto items = comps(v, "items");
    host.syncKids(n, static_cast<Fl_Group*>(n.w), items);
    const int count = static_cast<int>(items.size());
    // A choice that no longer exists (fewer sections than before) is dropped; -1 (all closed) stays valid.
    if (touched_ && open_ >= count) {
      touched_ = false;
      count_ = 0;
    }
    // As upstream: the first section is open on mount, then each new one while the document streams,
    // until the user chooses. Once the stream is over it is the first one again, as in a one-shot rendering.
    if (!touched_ && count) {
      if (!host.streaming() || !count_) open_ = 0;
      else if (count > count_) open_ = count - 1;
    }
    count_ = count;
    apply(n);
  }
  void toggle(Node& n, const Node* item) {
    for (size_t i = 0; i < n.kids.size(); ++i)
      if (n.kids[i].get() == item) {
        open_ = open_ == static_cast<int>(i) ? -1 : static_cast<int>(i);
        touched_ = true;
        apply(n);
        n.owner->relayout();
        return;
      }
  }
  int measure(Node& n, int w) override {
    flex_.style = FlexStyle{};
    flex_.style.gap = 4;
    return flex_.measure(n.kids, w);
  }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x, y, n.h); }
  bool mayBeFlat() const override { return true; }

 private:
  void apply(Node& n) {
    for (size_t i = 0; i < n.kids.size(); ++i)
      if (auto* item = dynamic_cast<AccordionItemComp*>(n.kids[i]->comp.get()))
        item->setOpen(*n.kids[i], open_ == static_cast<int>(i));
  }
  Flex flex_;
  int open_ = -1, count_ = 0;
  bool touched_ = false;
};

void sectionCb(Fl_Widget*, void* d) {
  auto* n = static_cast<Node*>(d);
  if (!n->parent) return;
  if (auto* acc = dynamic_cast<AccordionComp*>(n->parent->comp.get())) acc->toggle(*n->parent, n);
}

// ───────────────────────────── Steps ─────────────────────────────

// One step: a numbered disc on a rail, a bold title and muted details.
class StepW : public Fl_Widget {
 public:
  std::string title, details;
  int index = 0;
  bool last = false;
  int titleH = 0, detailsH = 0;
  static constexpr int kGutter = 36;
  StepW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  int layout(int width) {
    const int tw = std::max(width - kGutter, 1);
    titleH = wrappedHeight(title, theme().fontBold, theme().bodySize, tw);
    detailsH = details.empty() ? 0 : wrappedHeight(details, theme().font, theme().smallSize, tw);
    return std::max(titleH + detailsH + 4, 28);
  }
  void draw() override {
    const Palette& c = pal();
    const int cx = x() + 11, cy = y() + 11;
    if (!last) { fl_color(c.border); fl_line(cx, cy + 11, cx, y() + h()); }
    fl_color(c.primary);
    fl_pie(x(), y(), 22, 22, 0, 360);
    fl_font(theme().fontBold, 11);
    fl_color(c.onPrimary);
    drawLabel(std::to_string(index + 1), x(), y(), 22, 22, FL_ALIGN_CENTER);
    fl_font(theme().fontBold, theme().bodySize);
    fl_color(c.text);
    drawWrapped(title, x() + kGutter, y() + 2, std::max(w() - kGutter, 1), titleH);
    if (detailsH) {
      fl_font(theme().font, theme().smallSize);
      fl_color(c.muted);
      drawWrapped(details, x() + kGutter, y() + 2 + titleH, std::max(w() - kGutter, 1), detailsH);
    }
  }
};

class StepsItemComp : public Component {
 public:
  int index = 0;
  bool last = false;
  Fl_Widget* create(Node& n) override {
    auto* w = new StepW();
    if (!n.parent || n.parent->type != "Steps") w->hide();
    return w;
  }
  void update(Node& n, const Value& v, Host&) override {
    auto* s = static_cast<StepW*>(n.w);
    s->title = propText(v, "title");
    s->details = propText(v, "details");
    s->index = index;
    s->last = last;
    s->redraw();
  }
  int measure(Node& n, int w) override { return static_cast<StepW*>(n.w)->layout(w); }
  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    auto* s = static_cast<StepW*>(n.w);
    out.push_back(s->title);
    if (!s->details.empty()) out.push_back(s->details);
  }
};

class StepsComp : public Component {
 public:
  Fl_Widget* create(Node&) override { return new Panel(); }
  void update(Node& n, const Value& v, Host& host) override {
    host.syncKids(n, static_cast<Fl_Group*>(n.w), comps(v, "items"));
    for (size_t i = 0; i < n.kids.size(); ++i)
      if (auto* item = dynamic_cast<StepsItemComp*>(n.kids[i]->comp.get())) {
        item->index = static_cast<int>(i);
        item->last = i + 1 == n.kids.size();
        static_cast<StepW*>(n.kids[i]->w)->index = item->index;
        static_cast<StepW*>(n.kids[i]->w)->last = item->last;
      }
  }
  int measure(Node& n, int w) override { flex_.style = FlexStyle{}; flex_.style.gap = 2; return flex_.measure(n.kids, w); }
  void place(Node& n, int x, int y) override { flex_.place(n.kids, x, y, n.h); }
  bool mayBeFlat() const override { return true; }

 private:
  Flex flex_;
};

// ───────────────────────────── Carousel ─────────────────────────────

// One slide at a time, with previous and next buttons. Slides are the inner arrays of
// `children`; their components are the kids, and only the current slide is visible.
class CarouselW : public Panel {
 public:
  Panel* head = nullptr;
  Panel* body = nullptr;
  std::string variant;
  CarouselW() {
    begin();
    head = new Panel();
    body = new Panel();
    end();
  }
  void draw() override {
    if (damage() & ~FL_DAMAGE_CHILD) {
      if (variant == "sunk") fillRound(x(), y(), w(), h(), theme().cardRadius, pal().header);
      else if (variant == "card") fl_draw_box(boxCard(), x(), y(), w(), h(), pal().card);
    }
    draw_children();
  }
};

void carouselPrevCb(Fl_Widget*, void* d);
void carouselNextCb(Fl_Widget*, void* d);

class CarouselComp : public Component {
 public:
  static constexpr int kHeadH = 30;
  Fl_Widget* create(Node& n) override {
    auto* w = new CarouselW();
    Fl_Group* saved = Fl_Group::current();
    Fl_Group::current(nullptr);
    auto* prev = new Fl_Button(0, 0, 10, 10, "\xE2\x80\xB9");
    prev->box(FL_NO_BOX);
    prev->labelsize(18);
    prev->callback(carouselPrevCb, &n);
    auto* next = new Fl_Button(0, 0, 10, 10, "\xE2\x80\xBA");
    next->box(FL_NO_BOX);
    next->labelsize(18);
    next->callback(carouselNextCb, &n);
    w->head->add(prev);
    w->head->add(next);
    Fl_Group::current(saved);
    return w;
  }
  void update(Node& n, const Value& v, Host& host) override {
    auto* c = static_cast<CarouselW*>(n.w);
    c->variant = propText(v, "variant");
    std::vector<const Value*> flat;
    bounds_.clear();
    if (const Value* kids = prop(v, "children"); kids && kids->kind == Kind::Arr)
      for (const auto& slide : *kids->arr) {
        const int before = static_cast<int>(flat.size());
        if (slide.kind == Kind::Arr) { for (const auto& e : *slide.arr) if (e.kind == Kind::Comp && !e.omit) flat.push_back(&e); }
        else if (slide.kind == Kind::Comp && !slide.omit) flat.push_back(&slide);
        bounds_.push_back(static_cast<int>(flat.size()) - before);
      }
    host.syncKids(n, c->body, flat);
    current_ = std::clamp(current_, 0, std::max(static_cast<int>(bounds_.size()) - 1, 0));
    apply(n);
    c->redraw();
  }
  void page(Node& n, int delta) {
    if (bounds_.empty()) return;
    current_ = std::clamp(current_ + delta, 0, static_cast<int>(bounds_.size()) - 1);
    apply(n);
    n.owner->relayout();
  }
  int measure(Node& n, int w) override {
    const int pad = static_cast<CarouselW*>(n.w)->variant.empty() ? 0 : theme().cardPad;
    flex_.style = FlexStyle{};
    const int body = flex_.measure(n.kids, std::max(w - 2 * pad, 1));
    return (bounds_.size() > 1 ? kHeadH + theme().gap : 0) + body + 2 * pad;
  }
  void place(Node& n, int x, int y) override {
    auto* c = static_cast<CarouselW*>(n.w);
    const int pad = c->variant.empty() ? 0 : theme().cardPad;
    const int headH = bounds_.size() > 1 ? kHeadH : 0;
    c->head->Fl_Widget::resize(x + pad, y + pad, std::max(n.pw - 2 * pad, 1), headH);
    if (c->head->children() > 1) {
      c->head->child(0)->resize(x + pad, y + pad, 30, kHeadH);
      c->head->child(1)->resize(x + n.pw - pad - 30, y + pad, 30, kHeadH);
    }
    c->body->Fl_Widget::resize(x, y + pad + headH, n.pw, std::max(n.h - pad - headH, 0));
    flex_.place(n.kids, x + pad, y + pad + headH + (headH ? theme().gap : 0), 0);
  }
  bool mayBeFlat() const override { return true; }

 private:
  void apply(Node& n) {
    int first = 0;
    for (size_t s = 0; s < bounds_.size(); ++s) {
      for (int i = 0; i < bounds_[s]; ++i) {
        const size_t k = static_cast<size_t>(first + i);
        if (k < n.kids.size()) { if (static_cast<int>(s) == current_) n.kids[k]->w->show(); else n.kids[k]->w->hide(); }
      }
      first += bounds_[s];
    }
    auto* c = static_cast<CarouselW*>(n.w);
    if (c->head->children() > 1) {
      if (current_ > 0) c->head->child(0)->activate(); else c->head->child(0)->deactivate();
      if (current_ + 1 < static_cast<int>(bounds_.size())) c->head->child(1)->activate(); else c->head->child(1)->deactivate();
    }
  }
  Flex flex_;
  std::vector<int> bounds_;
  int current_ = 0;
};

void carouselPrevCb(Fl_Widget*, void* d) {
  auto* n = static_cast<Node*>(d);
  static_cast<CarouselComp*>(n->comp.get())->page(*n, -1);
}
void carouselNextCb(Fl_Widget*, void* d) {
  auto* n = static_cast<Node*>(d);
  static_cast<CarouselComp*>(n->comp.get())->page(*n, 1);
}

}  // namespace

void registerDisclosure(Registry& r) {
  r.add<TabsComp>("Tabs");
  r.add<TabItemComp>("TabItem");
  r.add<AccordionComp>("Accordion");
  r.add<AccordionItemComp>("AccordionItem");
  r.add<StepsComp>("Steps");
  r.add<StepsItemComp>("StepsItem");
  r.add<CarouselComp>("Carousel");
}

}  // namespace openui_fltk::components
