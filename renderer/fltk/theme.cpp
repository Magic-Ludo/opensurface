#include "theme.hpp"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Tooltip.H>
#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>

namespace openui_fltk {

namespace {

double gScaleOverride = 0;  // <= 0 : automatique / environnement

double envScaleVar(const char* name) {
  const char* v = std::getenv(name);
  if (!v || !*v) return 0;
  char* end = nullptr;
  const double d = std::strtod(v, &end);
  return end != v && d > 0 ? d : 0;
}

Fl_Color rgb(unsigned c) { return fl_rgb_color((c >> 16) & 255, (c >> 8) & 255, c & 255); }

Theme& current() {
  static Theme t = Theme::dark();
  return t;
}

std::map<int, std::function<void()>>& listeners() {
  static std::map<int, std::function<void()>> m;
  return m;
}
int nextListenerId = 1;

// Box types. They read the current theme when they draw, so a palette switch needs no reinstall.
Fl_Boxtype kFlatRound = static_cast<Fl_Boxtype>(FL_FREE_BOXTYPE);
Fl_Boxtype kCard = static_cast<Fl_Boxtype>(FL_FREE_BOXTYPE + 1);
Fl_Boxtype kField = static_cast<Fl_Boxtype>(FL_FREE_BOXTYPE + 2);
Fl_Boxtype kPill = static_cast<Fl_Boxtype>(FL_FREE_BOXTYPE + 3);

void drawUp(int x, int y, int w, int h, Fl_Color c) {  // FL_UP_BOX, FL_THIN_UP_BOX
  outlineRound(x, y, w, h, theme().controlRadius, theme().c.border, c);
}
void drawDown(int x, int y, int w, int h, Fl_Color c) {  // FL_DOWN_BOX, FL_THIN_DOWN_BOX
  outlineRound(x, y, w, h, theme().controlRadius, theme().c.fieldBorder, c);
}
void drawFlatRound(int x, int y, int w, int h, Fl_Color c) { fillRound(x, y, w, h, theme().controlRadius, c); }
void drawCard(int x, int y, int w, int h, Fl_Color c) {
  outlineRound(x, y, w, h, theme().cardRadius, theme().c.border, c);
}
void drawField(int x, int y, int w, int h, Fl_Color c) {
  outlineRound(x, y, w, h, theme().controlRadius, theme().c.fieldBorder, c);
}
void drawPill(int x, int y, int w, int h, Fl_Color c) { fillRound(x, y, w, h, std::min(w, h) / 2, c); }

void channels(Fl_Color c, uchar& r, uchar& g, uchar& b) { Fl::get_color(c, r, g, b); }

void redrawAllWindows() {
  for (Fl_Window* w = Fl::first_window(); w; w = Fl::next_window(w)) w->redraw();
}

}  // namespace

// ───────────────────────────── Palettes ─────────────────────────────

Theme Theme::dark() {
  Theme t;
  t.mode = ThemeMode::Dark;
  Palette& c = t.c;
  c.bg = rgb(0x14161B);        c.card = rgb(0x1E2128);     c.border = rgb(0x2E333D);
  c.text = rgb(0xE6E9EF);      c.muted = rgb(0x8D95A3);
  c.primary = rgb(0x3B82F6);   c.primaryHover = rgb(0x5B96F8); c.primaryDown = rgb(0x2563EB);
  c.onPrimary = rgb(0xFFFFFF);
  c.secondary = rgb(0x2A2E37); c.secondaryHover = rgb(0x343945); c.secondaryDown = rgb(0x3E4452);
  c.header = rgb(0x262A33);    c.zebra = rgb(0x1A1D23);
  c.field = rgb(0x12141A);     c.fieldBorder = rgb(0x3A4050); c.focus = rgb(0x3B82F6);
  c.selection = rgb(0x2F5FB3);
  c.track = rgb(0x333945);     c.thumb = rgb(0x3B82F6);    c.thumbHover = rgb(0x5B96F8);
  c.tagGray = rgb(0x2E333D);   c.tagGrayText = rgb(0xC5CAD3);
  c.tagGreen = rgb(0x14352A);  c.tagGreenText = rgb(0x6EE7A8);
  c.tagRed = rgb(0x3F1D22);    c.tagRedText = rgb(0xFCA5A5);
  c.titleBar = rgb(0x1B1E24);  c.titleText = rgb(0xE6E9EF);
  c.titleHover = rgb(0x2E333D); c.closeHover = rgb(0xE5484D);
  c.error = rgb(0xF87171);
  return t;
}

Theme Theme::light() {
  Theme t;
  t.mode = ThemeMode::Light;
  Palette& c = t.c;
  c.bg = rgb(0xF4F5F7);        c.card = rgb(0xFFFFFF);     c.border = rgb(0xD3D8E0);
  c.text = rgb(0x1F2937);      c.muted = rgb(0x6B7280);
  c.primary = rgb(0x2563EB);   c.primaryHover = rgb(0x3B73F0); c.primaryDown = rgb(0x1D4ED8);
  c.onPrimary = rgb(0xFFFFFF);
  c.secondary = rgb(0xE8EBF0); c.secondaryHover = rgb(0xDDE1E8); c.secondaryDown = rgb(0xD3D8E0);
  c.header = rgb(0xEEF1F5);    c.zebra = rgb(0xF8F9FB);
  c.field = rgb(0xFFFFFF);     c.fieldBorder = rgb(0xC3C9D3); c.focus = rgb(0x2563EB);
  c.selection = rgb(0xBFD4FB);
  c.track = rgb(0xD3D8E0);     c.thumb = rgb(0x2563EB);    c.thumbHover = rgb(0x3B73F0);
  c.tagGray = rgb(0xE5E7EB);   c.tagGrayText = rgb(0x374151);
  c.tagGreen = rgb(0xDCFCE7);  c.tagGreenText = rgb(0x166534);
  c.tagRed = rgb(0xFEE2E2);    c.tagRedText = rgb(0x991B1B);
  c.titleBar = rgb(0xE9ECF1);  c.titleText = rgb(0x1F2937);
  c.titleHover = rgb(0xD3D8E0); c.closeHover = rgb(0xE5484D);
  c.error = rgb(0xC81E1E);
  return t;
}

// ───────────────────────────── Current theme ─────────────────────────────

const Theme& theme() { return current(); }
ThemeMode themeMode() { return current().mode; }

void setScaleOverride(double scale) { gScaleOverride = scale; }
double scaleOverride() { return gScaleOverride; }

double applyDisplayScale() {
  const double envScale = envScaleVar("OPENSURFACE_SCALE");
  const double fltkFactor = envScaleVar("FLTK_SCALING_FACTOR");
  const int n = Fl::screen_count();
  if (n <= 0) return 1.0;
  double first = 1.0;
  for (int i = 0; i < n; ++i) {
    float h = 0, v = 0;
    Fl::screen_dpi(h, v, i);
    int X = 0, Y = 0, W = 0, H = 0;
    Fl::screen_xywh(X, Y, W, H, i);
    const double s = resolveDisplayScale(gScaleOverride, envScale, fltkFactor, computeAutoScale(W, H, h, v));
    Fl::screen_scale(i, static_cast<float>(s));
    if (i == 0) first = s;
  }
  return first;
}

void installTheme() {
  const Theme& t = current();

  // The bevelled standard boxes become flat rounded ones. Same insets as the originals, so the
  // widgets that draw their content inside them (scrollbar, menu, choice) keep their layout.
  Fl::set_boxtype(FL_UP_BOX, drawUp, 2, 2, 4, 4);
  Fl::set_boxtype(FL_DOWN_BOX, drawDown, 2, 2, 4, 4);
  Fl::set_boxtype(FL_THIN_UP_BOX, drawUp, 1, 1, 2, 2);
  Fl::set_boxtype(FL_THIN_DOWN_BOX, drawDown, 1, 1, 2, 2);
  Fl::set_boxtype(kFlatRound, drawFlatRound, 0, 0, 0, 0);
  Fl::set_boxtype(kCard, drawCard, 1, 1, 2, 2);
  Fl::set_boxtype(kField, drawField, 3, 3, 6, 6);
  Fl::set_boxtype(kPill, drawPill, 0, 0, 0, 0);

  // FLTK's global colours: whatever a widget draws with FL_GRAY, FL_BACKGROUND2 or the foreground.
  uchar r, g, b;
  channels(t.c.bg, r, g, b);
  Fl::background(r, g, b);
  channels(t.c.field, r, g, b);
  Fl::background2(r, g, b);
  channels(t.c.text, r, g, b);
  Fl::foreground(r, g, b);
  channels(t.c.selection, r, g, b);
  Fl::set_color(FL_SELECTION_COLOR, r, g, b);
  Fl_Tooltip::color(t.c.card);
  Fl_Tooltip::textcolor(t.c.text);
}

void setTheme(const Theme& t) {
  current() = t;
  installTheme();
  auto copy = listeners();  // a listener may add or remove listeners
  for (auto& kv : copy) kv.second();
  redrawAllWindows();
}

void setThemeMode(ThemeMode m) {
  Theme t = current();
  Theme fresh = m == ThemeMode::Dark ? Theme::dark() : Theme::light();
  t.mode = m;
  t.c = fresh.c;
  setTheme(t);
}

void toggleThemeMode() { setThemeMode(current().mode == ThemeMode::Dark ? ThemeMode::Light : ThemeMode::Dark); }

int addThemeListener(std::function<void()> fn) {
  int id = nextListenerId++;
  listeners()[id] = std::move(fn);
  return id;
}
void removeThemeListener(int id) { listeners().erase(id); }

Fl_Boxtype boxFlatRound() { return kFlatRound; }
Fl_Boxtype boxCard() { return kCard; }
Fl_Boxtype boxField() { return kField; }
Fl_Boxtype boxPill() { return kPill; }

// ───────────────────────────── Drawing helpers ─────────────────────────────

void fillRound(int x, int y, int w, int h, int r, Fl_Color c) {
  if (w <= 0 || h <= 0) return;
  r = std::min({r, w / 2, h / 2});
  fl_color(c);
  if (r <= 0) { fl_rectf(x, y, w, h); return; }
  fl_rectf(x + r, y, w - 2 * r, h);
  fl_rectf(x, y + r, r, h - 2 * r);
  fl_rectf(x + w - r, y + r, r, h - 2 * r);
  fl_pie(x, y, 2 * r, 2 * r, 0, 360);
  fl_pie(x + w - 2 * r, y, 2 * r, 2 * r, 0, 360);
  fl_pie(x, y + h - 2 * r, 2 * r, 2 * r, 0, 360);
  fl_pie(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 360);
}

void outlineRound(int x, int y, int w, int h, int r, Fl_Color border, Fl_Color fill) {
  fillRound(x, y, w, h, r, border);
  fillRound(x + 1, y + 1, w - 2, h - 2, std::max(r - 1, 0), fill);
}

void strokeRound(int x, int y, int w, int h, int r, Fl_Color c) {
  if (w <= 1 || h <= 1) return;
  r = std::min({r, w / 2, h / 2});
  fl_color(c);
  if (r <= 0) { fl_rect(x, y, w, h); return; }
  fl_xyline(x + r, y, x + w - r - 1);
  fl_xyline(x + r, y + h - 1, x + w - r - 1);
  fl_yxline(x, y + r, y + h - r - 1);
  fl_yxline(x + w - 1, y + r, y + h - r - 1);
  fl_arc(x, y, 2 * r, 2 * r, 90, 180);
  fl_arc(x + w - 2 * r, y, 2 * r, 2 * r, 0, 90);
  fl_arc(x, y + h - 2 * r, 2 * r, 2 * r, 180, 270);
  fl_arc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 270, 360);
}

}  // namespace openui_fltk
