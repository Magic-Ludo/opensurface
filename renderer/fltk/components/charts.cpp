// BarChart, LineChart and PieChart drawn with FLTK primitives, plus the Series and Slice data holders.
// Series colours are the categorical slots of a colour-blind-checked reference palette, one set per theme,
// assigned in fixed order; a ninth series or slice folds into "Other".
#include <algorithm>
#include <cmath>
#include <optional>

#include "component.hpp"

namespace openui_fltk::components {
namespace {

constexpr int kChartSize = 12, kSlots = 8, kMaxBars = 200, kMaxPoints = 2000, kLegendRow = 18;
constexpr double kLimit = 1e15;  // larger magnitudes are clamped so the axis arithmetic stays finite

Fl_Color slotColor(int i) {
  static const unsigned light[kSlots] = {0x257DE0, 0xF47230, 0x00B894, 0xF2A600, 0xEE7FAC, 0x008A17, 0x6A4CE2, 0xEC4647};
  static const unsigned dark[kSlots] = {0x338CED, 0xE76624, 0x00A888, 0xD28E05, 0xE24D8B, 0x0AAC23, 0x9887EF, 0xEB6263};
  // Index inside each branch: GCC 13 with -fsanitize=undefined miscompiles "(dark_mode ? dark : light)[k]"
  // and returns light[0] for every slot.
  const int k = i % kSlots;
  const unsigned c = themeMode() == ThemeMode::Dark ? dark[k] : light[k];
  return fl_rgb_color((c >> 16) & 255, (c >> 8) & 255, c & 255);
}

using Num = std::optional<double>;
Num number(const Value& v) {
  if (v.kind != Kind::Num || !std::isfinite(v.n)) return std::nullopt;
  return std::clamp(v.n, -kLimit, kLimit);
}
std::vector<Num> numbers(const Value* v) {
  std::vector<Num> out;
  if (v && v->kind == Kind::Arr)
    for (const auto& e : *v->arr) out.push_back(number(e));
  return out;
}

struct SeriesData {
  std::string name;
  std::vector<Num> v;
};

struct ChartData {
  std::vector<std::string> labels;
  std::vector<SeriesData> series;  // Pie: one series holding the slice values
  std::string variant, appearance, xLabel, yLabel, note;
};

// A hoverable mark: its box in widget coordinates and what it says.
struct Mark {
  int x, y, w, h;
  std::string tip;
  double a1 = 0, a2 = 0;  // pie slices: angle range in degrees (counter-clockwise from 3 o'clock)
  int series = 0;
};

double niceStep(double range, int count) {
  const double raw = range / std::max(count, 1);
  const double mag = std::pow(10.0, std::floor(std::log10(raw)));
  const double r = raw / mag;
  return (r <= 1 ? 1 : r <= 2 ? 2 : r <= 2.5 ? 2.5 : r <= 5 ? 5 : 10) * mag;
}
std::string tickText(double v) {
  const double a = std::fabs(v);
  if (a >= 1e12) return fmtNum(v / 1e12) + "T";
  if (a >= 1e9) return fmtNum(v / 1e9) + "B";
  if (a >= 1e6) return fmtNum(v / 1e6) + "M";
  if (a >= 1e4) return fmtNum(v / 1e3) + "K";
  return fmtNum(std::round(v * 1e6) / 1e6);
}

class ChartW : public Fl_Widget {
 public:
  enum Type { Bar, Line, Pie };
  Type type = Bar;
  ChartData data;
  int plotH = 240;
  ChartW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }

  // ───────── legend ─────────
  struct LegendItem {
    std::string text;
    int slot;
  };
  std::vector<LegendItem> legend() const {
    std::vector<LegendItem> out;
    if (type == Pie) {
      double total = 0;
      for (const auto& v : data.series.empty() ? std::vector<Num>{} : data.series[0].v) total += v.value_or(0) > 0 ? *v : 0;
      for (size_t i = 0; !data.series.empty() && i < data.labels.size() && i < data.series[0].v.size(); ++i) {
        const double v = data.series[0].v[i].value_or(0);
        const std::string pct = total > 0 && v > 0 ? " (" + fmtNum(std::round(v / total * 1000) / 10) + "%)" : "";
        out.push_back({data.labels[i] + "  " + tickText(v) + pct, static_cast<int>(i)});
      }
    } else {
      for (size_t i = 0; i < data.series.size(); ++i) out.push_back({data.series[i].name, static_cast<int>(i)});
    }
    return out;
  }
  // Positions of the legend entries for a width; returns the legend height.
  int legendLayout(int width, std::vector<std::pair<int, int>>* at) const {
    int x = 0, y = 0;
    const auto items = legend();
    for (const auto& it : items) {
      const int w = std::min(textWidth(it.text, theme().font, kChartSize) + 14 + 14, std::max(width, 1));
      if (x && x + w > width) {
        x = 0;
        y += kLegendRow;
      }
      if (at) at->push_back({x, y});
      x += w;
    }
    return items.empty() ? 0 : y + kLegendRow;
  }
  int heightFor(int width) const {
    const int lh = lineHeight(theme().font, kChartSize);
    int h = type == Pie ? (data.appearance == "semiCircular" ? plotH * 6 / 10 : plotH) : plotH;
    if (type != Pie) h += lh + 6 + (data.xLabel.empty() ? 0 : lh + 2) + (data.yLabel.empty() ? 0 : lh + 2);
    if (!data.note.empty()) h += lh;
    return h + 4 + legendLayout(width, nullptr);
  }

  // ───────── geometry ─────────
  struct Plot {
    int x, y, w, h;           // plot area
    double lo = 0, hi = 1;    // value range
    double step = 0.25;       // tick step
    int yOf(double v) const { return y + h - static_cast<int>(std::lround((v - lo) / (hi - lo) * h)); }
  };
  int categories() const {
    size_t n = data.labels.size();
    for (const auto& s : data.series) n = std::max(n, s.v.size());
    return static_cast<int>(std::min<size_t>(n, type == Line ? kMaxPoints : kMaxBars));
  }
  Plot plot() const {
    double lo = 0, hi = 0;
    const int n = categories();
    for (int i = 0; i < n; ++i) {
      double up = 0, down = 0;
      for (const auto& s : data.series) {
        const double v = i < static_cast<int>(s.v.size()) ? s.v[i].value_or(0) : 0;
        if (type == Bar && data.variant == "stacked") (v >= 0 ? up : down) += v;
        else { up = std::max(up, v); down = std::min(down, v); }
      }
      hi = std::max(hi, up);
      lo = std::min(lo, down);
    }
    if (!(hi - lo > 0) || hi - lo < 1e-9) hi = lo + 1;
    Plot p;
    p.step = niceStep(hi - lo, 4);
    p.lo = std::floor(lo / p.step) * p.step;
    p.hi = std::ceil(hi / p.step) * p.step;
    const int lh = lineHeight(theme().font, kChartSize);
    int axis = 0;
    for (double v = p.lo; v <= p.hi + p.step / 2; v += p.step) axis = std::max(axis, textWidth(tickText(v), theme().font, kChartSize));
    p.x = x() + axis + 8;
    p.y = y() + 6 + (data.yLabel.empty() ? 0 : lh + 2);
    p.w = std::max(x() + w() - p.x - 6, 1);
    p.h = std::max(plotH - 8, 1);
    return p;
  }

  std::vector<Mark> marks() const {
    std::vector<Mark> out;
    if (data.series.empty()) return out;
    if (type == Pie) {
      const auto& values = data.series[0].v;
      double total = 0;
      for (const auto& v : values) total += v.value_or(0) > 0 ? *v : 0;
      if (!(total > 0)) return out;
      const bool half = data.appearance == "semiCircular";
      const int box = std::max(std::min(plotH, w() - 8), 8);
      const int cx = x() + w() / 2, cy = half ? y() + 4 + box / 2 : y() + 4 + plotH / 2;
      double a = half ? 180 : 90;
      const double sweep = half ? 180 : 360;
      for (size_t i = 0; i < values.size() && i < data.labels.size(); ++i) {
        const double v = values[i].value_or(0);
        if (!(v > 0)) continue;
        const double d = v / total * sweep;
        Mark m{cx - box / 2, cy - box / 2, box, box,
               data.labels[i] + ": " + tickText(v) + " (" + fmtNum(std::round(v / total * 1000) / 10) + "%)", a - d, a,
               static_cast<int>(i)};
        out.push_back(std::move(m));
        a -= d;
      }
      return out;
    }
    const int n = categories();
    if (!n) return out;
    const Plot p = plot();
    const double band = static_cast<double>(p.w) / n;
    const int ns = static_cast<int>(data.series.size());
    for (int i = 0; i < n; ++i) {
      const std::string cat = i < static_cast<int>(data.labels.size()) ? data.labels[i] : "";
      double up = 0, down = 0;
      for (int s = 0; s < ns; ++s) {
        if (i >= static_cast<int>(data.series[s].v.size()) || !data.series[s].v[i]) continue;
        const double v = *data.series[s].v[i];
        const std::string tip = cat + " \xC2\xB7 " + data.series[s].name + ": " + tickText(v);
        if (type == Line) {
          const int px = p.x + static_cast<int>(band * i + band / 2);
          out.push_back({px - 4, p.yOf(v) - 4, 8, 8, tip, 0, 0, s});
          continue;
        }
        int bw, bx, top, bottom;
        if (data.variant == "stacked") {
          bw = std::clamp(static_cast<int>(band * 0.6), 1, 24);
          bx = p.x + static_cast<int>(band * i + (band - bw) / 2);
          const double from = v >= 0 ? up : down, to = from + v;
          (v >= 0 ? up : down) = to;
          top = p.yOf(std::max(from, to));
          bottom = p.yOf(std::min(from, to));
          if (from != 0) (v >= 0 ? bottom : top) += v >= 0 ? -2 : 2;  // surface gap between segments
        } else {
          bw = std::clamp(static_cast<int>((band * 0.8 - 2 * (ns - 1)) / ns), 1, 24);
          const int group = ns * bw + 2 * (ns - 1);
          bx = p.x + static_cast<int>(band * i + (band - group) / 2) + s * (bw + 2);
          top = p.yOf(std::max(v, 0.0));
          bottom = p.yOf(std::min(v, 0.0));
        }
        bx = std::min(std::max(bx, p.x), p.x + p.w - 1);
        out.push_back({bx, top, std::min(bw, p.x + p.w - bx), std::max(bottom - top, 0), tip, v, 0, s});
      }
    }
    return out;
  }

  // ───────── drawing ─────────
  static void slice(double cx, double cy, double r, double inner, double a1, double a2) {
    const int steps = std::max(2, static_cast<int>((a2 - a1) / 3));
    const double rad = 3.14159265358979323846 / 180;
    fl_begin_complex_polygon();
    for (int i = 0; i <= steps; ++i) {
      const double a = (a1 + (a2 - a1) * i / steps) * rad;
      fl_vertex(cx + r * std::cos(a), cy - r * std::sin(a));
    }
    if (inner > 0) {
      for (int i = steps; i >= 0; --i) {
        const double a = (a1 + (a2 - a1) * i / steps) * rad;
        fl_vertex(cx + inner * std::cos(a), cy - inner * std::sin(a));
      }
    } else {
      fl_vertex(cx, cy);
    }
    fl_end_complex_polygon();
  }

  void drawAxes(const Plot& p) const {
    const Palette& c = pal();
    fl_font(theme().font, kChartSize);
    for (int i = 0; i <= 20; ++i) {
      const double v = p.lo + p.step * i;
      if (v > p.hi + p.step / 2) break;
      const int yy = p.yOf(v);
      fl_color(std::fabs(v) < p.step / 2 ? c.muted : c.border);
      fl_line(p.x, yy, p.x + p.w - 1, yy);
      fl_color(c.muted);
      drawLabel(tickText(v), x(), yy - 8, p.x - x() - 6, 16, FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
    }
    const int lh = lineHeight(theme().font, kChartSize);
    const int n = categories();
    if (n) {
      const double band = static_cast<double>(p.w) / n;
      int widest = 24;
      for (int i = 0; i < n && i < static_cast<int>(data.labels.size()); ++i)
        widest = std::max(widest, textWidth(data.labels[i], theme().font, kChartSize) + 6);
      // Crowded axis: every k-th label, each with the room of k bands.
      const int k = std::max(1, static_cast<int>(std::ceil(std::min(widest, 90) / std::max(band, 0.5))));
      for (int i = 0; i < n && i < static_cast<int>(data.labels.size()); i += k) {
        const int room = std::max(static_cast<int>(band * k) - 4, 1);
        const int cx = p.x + static_cast<int>(band * i + band / 2);
        const int lx = std::clamp(cx - room / 2, x(), std::max(x() + w() - room, x()));
        fl_font(theme().font, kChartSize);
        fl_color(c.muted);
        drawLabel(ellipsize(data.labels[i], theme().font, kChartSize, room), lx, p.y + p.h + 4, room, lh, FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
      }
    }
    fl_font(theme().font, kChartSize);
    fl_color(c.muted);
    if (!data.yLabel.empty()) drawLabel(data.yLabel, x(), y(), w(), lh, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    if (!data.xLabel.empty()) drawLabel(data.xLabel, p.x, p.y + p.h + 4 + lh, p.w, lh, FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
  }

  void drawBars(const Plot& p) const {
    const auto all = marks();
    const bool stacked = data.variant == "stacked";
    for (const Mark& m : all) {
      if (m.h <= 0) continue;
      const Fl_Color col = slotColor(m.series);
      const int r = std::min({4, m.w / 2, m.h});
      fillRound(m.x, m.y, m.w, m.h, r, col);
      // Square at the baseline, rounded at the data end.
      fl_color(col);
      if (m.a1 >= 0) fl_rectf(m.x, m.y + m.h - r, m.w, r);
      else fl_rectf(m.x, m.y, m.w, r);
    }
    // Values on the bars while there is room for them.
    if (!stacked && all.size() <= 16) {
      fl_font(theme().font, 11);
      for (const Mark& m : all) {
        const std::string v = tickText(m.a1);
        const int tw = textWidth(v, theme().font, 11);
        const int slotW = p.w / std::max<int>(static_cast<int>(all.size()), 1);
        if (tw > std::max(m.w + 2, std::min(slotW, m.w + 10))) continue;
        fl_color(pal().muted);
        const int ly = m.a1 >= 0 ? m.y - 14 : m.y + m.h + 1;
        drawLabel(v, m.x + m.w / 2 - tw / 2 - 1, std::max(ly, y()), tw + 2, 13, FL_ALIGN_CENTER);
      }
    }
  }

  void drawLines(const Plot& p) const {
    const int n = categories();
    if (!n) return;
    const double band = static_cast<double>(p.w) / n;
    auto px = [&](int i) { return p.x + band * i + band / 2; };
    for (size_t s = 0; s < data.series.size(); ++s) {
      const auto& v = data.series[s].v;
      fl_color(slotColor(static_cast<int>(s)));
      fl_line_style(FL_SOLID | FL_CAP_ROUND | FL_JOIN_ROUND, 2);
      int i = 0;
      const int m = std::min<int>(n, static_cast<int>(v.size()));
      while (i < m) {  // one polyline per run of present values: a null leaves a gap
        if (!v[i]) { ++i; continue; }
        int j = i;
        while (j < m && v[j]) ++j;
        std::vector<std::pair<double, double>> pts;
        for (int k = i; k < j; ++k) pts.emplace_back(px(k), static_cast<double>(p.yOf(*v[k])));
        i = j;
        fl_begin_line();
        if (data.variant == "step") {
          for (size_t k = 0; k < pts.size(); ++k) {
            if (k) {
              const double mid = (pts[k - 1].first + pts[k].first) / 2;
              fl_vertex(mid, pts[k - 1].second);
              fl_vertex(mid, pts[k].second);
            }
            fl_vertex(pts[k].first, pts[k].second);
          }
        } else if (data.variant == "natural" && pts.size() > 2) {
          // Monotone cubic: smooth without overshooting the data.
          const size_t c = pts.size();
          std::vector<double> d(c - 1), t(c);
          for (size_t k = 0; k + 1 < c; ++k) d[k] = (pts[k + 1].second - pts[k].second) / (pts[k + 1].first - pts[k].first);
          t[0] = d[0];
          t[c - 1] = d[c - 2];
          for (size_t k = 1; k + 1 < c; ++k)
            t[k] = d[k - 1] * d[k] <= 0 ? 0 : 2 * d[k - 1] * d[k] / (d[k - 1] + d[k]);
          for (size_t k = 0; k + 1 < c; ++k) {
            const double h = pts[k + 1].first - pts[k].first;
            for (int q = 0; q < 12; ++q) {
              const double u = q / 12.0, u2 = u * u, u3 = u2 * u;
              fl_vertex(pts[k].first + h * u, (2 * u3 - 3 * u2 + 1) * pts[k].second + (u3 - 2 * u2 + u) * h * t[k] +
                                                  (-2 * u3 + 3 * u2) * pts[k + 1].second + (u3 - u2) * h * t[k + 1]);
            }
          }
          fl_vertex(pts.back().first, pts.back().second);
        } else {
          for (const auto& q : pts) fl_vertex(q.first, q.second);
        }
        fl_end_line();
        if (pts.size() == 1 || n <= 40)
          for (const auto& q : pts)
            fl_pie(static_cast<int>(q.first) - 4, static_cast<int>(q.second) - 4, 8, 8, 0, 360);
      }
      fl_line_style(0);
    }
  }

  void drawPie() const {
    const bool donut = data.variant == "donut";
    for (const Mark& m : marks()) {
      const double r = m.w / 2.0, cx = m.x + r, cy = m.y + r;
      // A small angular gap separates neighbouring slices without needing to know the surface colour.
      const double gap = m.a2 - m.a1 >= 359.9 ? 0 : std::min(60.0 / std::max(r, 1.0), (m.a2 - m.a1) / 3);
      fl_color(slotColor(m.series));
      slice(cx, cy, r, donut ? r * 0.6 : 0, m.a1 + gap / 2, m.a2 - gap / 2);
    }
  }

  void draw() override {
    fl_push_clip(x(), y(), w(), h());
    const Palette& c = pal();
    if (type == Pie) {
      drawPie();
    } else if (!data.series.empty()) {
      const Plot p = plot();
      drawAxes(p);
      if (type == Bar) drawBars(p);
      else drawLines(p);
    }
    std::vector<std::pair<int, int>> at;
    const int lg = legendLayout(w(), &at);
    const auto items = legend();
    const int top = y() + h() - lg;
    for (size_t i = 0; i < items.size() && i < at.size(); ++i) {
      const int lx = x() + at[i].first, ly = top + at[i].second;
      fillRound(lx, ly + 4, 10, 10, 2, slotColor(items[i].slot));
      fl_font(theme().font, kChartSize);
      fl_color(c.text);  // identity comes from the swatch; text keeps the text colour
      drawLabel(ellipsize(items[i].text, theme().font, kChartSize, std::max(w() - 16, 1)), lx + 14, ly, std::max(w() - at[i].first - 14, 1),
                kLegendRow, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }
    if (!data.note.empty()) {
      fl_font(theme().font, kChartSize);
      fl_color(c.muted);
      drawLabel(data.note, x(), top - lineHeight(theme().font, kChartSize), w(), lineHeight(theme().font, kChartSize), FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }
    if (const char* tip = label(); tip && *tip) {
      const int tw = std::min(textWidth(tip, theme().font, kChartSize) + 16, std::max(w(), 1));
      const int tx = std::clamp(hx_ + 10, x(), std::max(x() + w() - tw, x())), ty = std::max(hy_ - 28, y());
      outlineRound(tx, ty, tw, 22, theme().controlRadius, c.border, c.card);
      fl_font(theme().font, kChartSize);
      fl_color(c.text);
      drawLabel(tip, tx + 8, ty, tw - 16, 22, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }
    fl_pop_clip();
  }

  // ───────── hover ─────────
  int handle(int e) override {
    if (e == FL_ENTER || e == FL_MOVE) {
      hx_ = Fl::event_x();
      hy_ = Fl::event_y();
      const std::string tip = hit(hx_, hy_);
      if (tip != (label() ? label() : "")) copy_label(tip.c_str());
      redraw();
      return 1;
    }
    if (e == FL_LEAVE) {
      copy_label("");
      redraw();
      return 1;
    }
    return Fl_Widget::handle(e);
  }
  std::string hit(int px, int py) const {
    for (const Mark& m : marks()) {
      if (type == Pie) {
        const double r = m.w / 2.0, dx = px - (m.x + r), dy = (m.y + r) - py, d = std::hypot(dx, dy);
        if (d > r || (data.variant == "donut" && d < r * 0.6)) continue;
        double a = std::atan2(dy, dx) * 180 / 3.14159265358979323846;
        while (a < m.a1) a += 360;
        while (a >= m.a1 + 360) a -= 360;
        if (a <= m.a2) return m.tip;
      } else if (px >= m.x - 2 && px < m.x + m.w + 2 && py >= std::min(m.y, m.y + m.h - 6) - 2 && py < m.y + m.h + 2) {
        return m.tip;
      }
    }
    return "";
  }

 private:
  int hx_ = 0, hy_ = 0;
};

// Series beyond the palette fold into "Other", summed category by category.
void foldSeries(std::vector<SeriesData>& s) {
  if (s.size() <= kSlots) return;
  SeriesData other{"Other (" + std::to_string(s.size() - kSlots + 1) + ")", {}};
  for (size_t i = kSlots - 1; i < s.size(); ++i) {
    if (s[i].v.size() > other.v.size()) other.v.resize(s[i].v.size());
    for (size_t k = 0; k < s[i].v.size(); ++k)
      if (s[i].v[k]) other.v[k] = std::clamp(other.v[k].value_or(0) + *s[i].v[k], -kLimit, kLimit);
  }
  s.resize(kSlots - 1);
  s.push_back(std::move(other));
}

template <ChartW::Type T>
class ChartComp : public Component {
 public:
  Fl_Widget* create(Node&) override {
    auto* c = new ChartW();
    c->type = T;
    return c;
  }
  void update(Node& n, const Value& v, Host&) override {
    auto* c = static_cast<ChartW*>(n.w);
    ChartData d;
    d.variant = propText(v, "variant");
    d.appearance = propText(v, "appearance");
    d.xLabel = propText(v, "xLabel");
    d.yLabel = propText(v, "yLabel");
    c->plotH = static_cast<int>(std::clamp(propNum(v, "height", 240), 120.0, 800.0));
    const Value* labels = prop(v, "labels");
    if (labels && labels->kind == Kind::Arr)
      for (const auto& e : *labels->arr)
        if (e.kind != Kind::Comp) d.labels.push_back(show(e));
    if (T == ChartW::Pie) {
      std::vector<Num> values = numbers(prop(v, "values"));
      // Slice(category, value) lists, for libraries whose PieChart takes them.
      std::vector<const Value*> slices = comps(v, "slices");
      if (slices.empty()) slices = comps(v, "labels");
      for (const Value* s : slices)
        if (s->s == "Slice") {
          d.labels.push_back(propText(*s, "category"));
          const Value* val = prop(*s, "value");
          values.push_back(val ? number(*val) : std::nullopt);
        }
      const size_t count = std::min(d.labels.size(), values.size());
      d.labels.resize(count);
      values.resize(count);
      if (count > kSlots) {
        double rest = 0;
        for (size_t i = kSlots - 1; i < count; ++i) rest += std::max(values[i].value_or(0), 0.0);
        d.labels.resize(kSlots - 1);
        values.resize(kSlots - 1);
        d.labels.push_back("Other (" + std::to_string(count - kSlots + 1) + ")");
        values.push_back(std::min(rest, kLimit));
      }
      d.series = {{"", values}};
    } else {
      for (const Value* s : comps(v, "series"))
        if (s->s == "Series") d.series.push_back({propText(*s, "category"), numbers(prop(*s, "values"))});
      foldSeries(d.series);
      size_t total = d.labels.size();
      for (const auto& s : d.series) total = std::max(total, s.v.size());
      const size_t cap = T == ChartW::Line ? kMaxPoints : kMaxBars;
      if (total > cap) d.note = "First " + std::to_string(cap) + " of " + std::to_string(total) + " points";
    }
    c->data = std::move(d);
    c->redraw();
  }
  int measure(Node& n, int w) override { return static_cast<ChartW*>(n.w)->heightFor(w); }
  void texts(const Node& n, std::vector<std::string>& out) const override {
    const ChartData& d = static_cast<ChartW*>(n.w)->data;
    for (const auto& l : d.labels) out.push_back(l);
    if (T != ChartW::Pie)
      for (const auto& s : d.series) out.push_back(s.name);
    if (!d.xLabel.empty()) out.push_back(d.xLabel);
    if (!d.yLabel.empty()) out.push_back(d.yLabel);
  }
};

}  // namespace

void registerCharts(Registry& r) {
  r.add<ChartComp<ChartW::Bar>>("BarChart");
  r.add<ChartComp<ChartW::Line>>("LineChart");
  r.add<ChartComp<ChartW::Pie>>("PieChart");
  r.add<DataComponent>("Series");
  r.add<DataComponent>("Slice");
}

}  // namespace openui_fltk::components
