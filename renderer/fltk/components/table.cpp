// Table and Col: column-oriented, components allowed in cells, 10 rows per page (as upstream).
#include <algorithm>

#include <FL/Fl_Scroll.H>

#include "component.hpp"

namespace openui_fltk::components {
namespace {

constexpr int kCellSize = 13, kPadX = 10, kPageRows = 10, kMaxCols = 64, kPagerH = 30;

struct Cell {
  std::string text;
  int kid = -1;  // index of the component drawn in this cell, -1: text
};
struct Column {
  std::string label;
  std::vector<Cell> cells;  // the current page
  bool numeric = false;
  int w = 0;
};

class PageButton : public Fl_Button {
 public:
  const char* glyph;
  explicit PageButton(const char* g) : Fl_Button(0, 0, 28, 24), glyph(g) { box(FL_NO_BOX); }
  void draw() override {
    const Palette& c = pal();
    outlineRound(x(), y(), w(), h(), theme().controlRadius, c.border, value() ? c.secondaryDown : c.secondary);
    fl_font(theme().font, theme().bodySize);
    fl_color(active_r() ? c.text : c.muted);
    drawLabel(glyph, x(), y(), w(), h(), FL_ALIGN_CENTER);
  }
};

class TableW : public Panel {
 public:
  std::vector<Column> cols;
  std::vector<int> rowH;
  int headH = 0, page = 0, pages = 1;
  Panel* cells = nullptr;
  Panel* pager = nullptr;
  PageButton *prev = nullptr, *next = nullptr;
  TableW() {
    begin();
    cells = new Panel();
    pager = new Panel();
    pager->begin();
    prev = new PageButton("\xE2\x80\xB9");
    next = new PageButton("\xE2\x80\xBA");
    pager->end();
    end();
  }
  std::string pageText() const { return std::to_string(page + 1) + " / " + std::to_string(pages); }
  int gridHeight() const {
    int h = headH + 1;
    for (int r : rowH) h += r;
    return h;
  }
  void draw() override {
    if (cols.empty()) return;
    if (damage() & ~FL_DAMAGE_CHILD) {
      const Palette& c = pal();
      const int gh = gridHeight();
      fl_color(c.card);
      fl_rectf(x(), y(), w(), gh);
      fl_color(c.header);
      fl_rectf(x(), y(), w(), headH);
      int ry = y() + headH;
      for (size_t r = 0; r < rowH.size(); ++r) {
        if (r % 2 == 1) {
          fl_color(c.zebra);
          fl_rectf(x(), ry, w(), rowH[r]);
        }
        ry += rowH[r];
      }
      fl_color(c.border);
      fl_rect(x(), y(), w(), gh);
      fl_line(x(), y() + headH, x() + w() - 1, y() + headH);
      int cx = x();
      for (const Column& col : cols) {
        const int tw = std::max(col.w - 2 * kPadX, 1);
        const Fl_Align al = (col.numeric ? FL_ALIGN_RIGHT : FL_ALIGN_LEFT) | FL_ALIGN_INSIDE;
        fl_font(theme().fontBold, kCellSize);
        fl_color(c.text);
        drawLabel(ellipsize(col.label, theme().fontBold, kCellSize, tw), cx + kPadX, y(), tw, headH, al);
        int cy = y() + headH;
        for (size_t r = 0; r < rowH.size(); ++r) {
          if (r < col.cells.size() && col.cells[r].kid < 0) {
            fl_font(theme().font, kCellSize);
            fl_color(c.text);
            drawLabel(ellipsize(col.cells[r].text, theme().font, kCellSize, tw), cx + kPadX, cy, tw, rowH[r], al);
          }
          cy += rowH[r];
        }
        cx += col.w;
      }
      if (pages > 1) {
        fl_font(theme().font, kCellSize);
        fl_color(c.muted);
        drawLabel(pageText(), x(), y() + gh + 4, std::max(w() - 2 * 28 - 16, 1), kPagerH - 6, FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
      }
    }
    draw_children();
  }
};

void pageCb(Fl_Widget* b, void* d);

class TableComp : public Component {
 public:
  Fl_Widget* create(Node& n) override {
    auto* t = new TableW();
    t->prev->callback(pageCb, &n);
    t->next->callback(pageCb, &n);
    return t;
  }
  void update(Node& n, const Value& v, Host& host) override {
    auto* t = static_cast<TableW*>(n.w);
    streaming_ = host.streaming();
    struct Source {
      std::string label, type;
      std::vector<const Value*> data;
    };
    std::vector<Source> src;
    size_t rows = 0;
    for (const Value* c : comps(v, "columns")) {
      if (c->s != "Col" || src.size() >= kMaxCols) continue;
      Source s;
      s.label = propText(*c, "label");
      s.type = propText(*c, "type");
      if (const Value* data = prop(*c, "data")) {
        if (data->kind == Kind::Arr)
          for (const auto& e : *data->arr) s.data.push_back(&e);
        else if (data->kind != Kind::Null)
          s.data.push_back(data);
      }
      rows = std::max(rows, s.data.size());
      src.push_back(std::move(s));
    }
    t->pages = std::max<int>(static_cast<int>((rows + kPageRows - 1) / kPageRows), 1);
    t->page = std::clamp(t->page, 0, t->pages - 1);
    const size_t first = static_cast<size_t>(t->page) * kPageRows, last = std::min(rows, first + kPageRows);

    t->cols.clear();
    std::vector<const Value*> kids;
    for (const Source& s : src) {
      Column col;
      col.label = s.label;
      bool allNum = true, any = false;
      for (const Value* d : s.data)
        if (d->kind != Kind::Null) {
          any = true;
          allNum = allNum && d->kind == Kind::Num;
        }
      col.numeric = s.type == "number" || (any && allNum);
      col.cells.resize(last - first);
      t->cols.push_back(std::move(col));
    }
    // Component cells are synced row by row, the order they are read in.
    for (size_t r = first; r < last; ++r)
      for (size_t c = 0; c < src.size(); ++c) {
        if (r >= src[c].data.size()) continue;
        const Value* d = src[c].data[r];
        Cell& cell = t->cols[c].cells[r - first];
        if (d->kind == Kind::Comp && !d->omit) {
          cell.kid = static_cast<int>(kids.size());
          kids.push_back(d);
        } else {
          cell.text = show(*d);
        }
      }
    host.syncKids(n, t->cells, kids);
    if (t->pages > 1) t->pager->show();
    else t->pager->hide();
    if (t->page > 0) t->prev->activate();
    else t->prev->deactivate();
    if (t->page + 1 < t->pages) t->next->activate();
    else t->next->deactivate();
    t->redraw();
  }

  int measure(Node& n, int total) override {
    auto* t = static_cast<TableW*>(n.w);
    t->rowH.clear();
    t->headH = 0;
    if (t->cols.empty()) return 0;
    std::vector<int> nat;
    long long sum = 0;
    for (const Column& col : t->cols) {
      int w = textWidth(col.label, theme().fontBold, kCellSize);
      for (const Cell& c : col.cells) {
        if (c.kid < 0) {
          w = std::max(w, textWidth(c.text, theme().font, kCellSize));
        } else if (c.kid < static_cast<int>(n.kids.size())) {
          Node& k = *n.kids[c.kid];
          const int kn = k.comp->naturalWidth(k, total);
          w = std::max(w, kn >= 0 ? kn : 120);
        }
      }
      nat.push_back(std::min(w, 2000) + 2 * kPadX);
      sum += nat.back();
    }
    int used = 0;
    for (size_t i = 0; i < t->cols.size(); ++i) {
      int w = i + 1 == t->cols.size() ? total - used
                                      : static_cast<int>(static_cast<long long>(nat[i]) * total / std::max(sum, 1LL));
      t->cols[i].w = std::max(w, 1);
      used += t->cols[i].w;
    }
    const int base = lineHeight(theme().font, kCellSize) + 10;
    t->headH = base;
    size_t rows = 0;
    for (const Column& c : t->cols) rows = std::max(rows, c.cells.size());
    t->rowH.assign(rows, base);
    for (const Column& col : t->cols)
      for (size_t r = 0; r < col.cells.size(); ++r) {
        const int ki = col.cells[r].kid;
        if (ki < 0 || ki >= static_cast<int>(n.kids.size())) continue;
        Node& k = *n.kids[ki];
        const int room = std::max(col.w - 2 * kPadX, 1);
        const int kn = k.comp->naturalWidth(k, room);
        measureNode(k, k.comp->hugs() && kn >= 0 ? std::min(kn, room) : room);
        t->rowH[r] = std::max(t->rowH[r], k.h + 8);
      }
    return t->gridHeight() + (t->pages > 1 ? kPagerH : 0);
  }

  void place(Node& n, int x, int y) override {
    auto* t = static_cast<TableW*>(n.w);
    const int gh = t->cols.empty() ? 0 : t->gridHeight();
    t->cells->Fl_Widget::resize(x, y, n.pw, gh);
    const int right = x + std::max(n.pw - 1, 1);
    int cx = x;
    for (const Column& col : t->cols) {
      int cy = y + t->headH;
      for (size_t r = 0; r < col.cells.size() && r < t->rowH.size(); ++r) {
        const int ki = col.cells[r].kid;
        if (ki >= 0 && ki < static_cast<int>(n.kids.size())) {
          Node& k = *n.kids[ki];
          const int kx = std::min(cx + kPadX, right - 1);
          k.pw = std::max(std::min(k.pw, right - kx), 1);
          const int dx = col.numeric ? std::max(col.w - 2 * kPadX - k.pw, 0) : 0;
          placeNode(k, std::min(kx + dx, right - k.pw), cy + (t->rowH[r] - k.h) / 2);
        }
        cy += t->rowH[r];
      }
      cx += col.w;
    }
    t->pager->Fl_Widget::resize(x, y + gh, n.pw, t->pages > 1 ? kPagerH : 0);
    const int bx = std::max(x + n.pw - 2 * 28 - 4, x);
    t->prev->resize(bx, y + gh + 4, std::min(28, n.pw), 24);
    t->next->resize(std::min(bx + 32, x + std::max(n.pw - 28, 0)), y + gh + 4, std::min(28, n.pw), 24);
  }

  bool mayBeFlat() const override { return true; }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    auto* t = static_cast<TableW*>(n.w);
    for (const Column& c : t->cols) out.push_back(c.label);
    size_t rows = 0;
    for (const Column& c : t->cols) rows = std::max(rows, c.cells.size());
    for (size_t r = 0; r < rows; ++r)
      for (const Column& c : t->cols) {
        if (r >= c.cells.size()) continue;
        const int ki = c.cells[r].kid;
        if (ki < 0) out.push_back(c.cells[r].text);
        else if (ki < static_cast<int>(n.kids.size())) collectTexts(*n.kids[ki], out);
      }
    if (t->pages > 1) out.push_back(t->pageText());
  }

  bool streaming() const { return streaming_; }

 private:
  bool streaming_ = false;
};

void pageCb(Fl_Widget* b, void* d) {
  auto* n = static_cast<Node*>(d);
  auto* t = static_cast<TableW*>(n->w);
  t->page += b == t->next ? 1 : -1;
  // The page's cells are rebuilt from the current document, in place.
  n->owner->refresh(!static_cast<TableComp*>(n->comp.get())->streaming());
}

}  // namespace

void registerTable(Registry& r) {
  r.add<TableComp>("Table");
  r.add<DataComponent>("Col");
}

}  // namespace openui_fltk::components
