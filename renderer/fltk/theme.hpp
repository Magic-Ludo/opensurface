// openui-fltk theme: palettes (dark by default, light), metrics, fonts and the FLTK box types that
// draw flat rounded boxes. Nothing here is specific to OpenUI Lang: the renderer and the floating
// window read the current theme when they draw, so switching it is a redraw, not a rebuild.
//
// Technique (the same idea as fltk-rs/fltk-theme, MIT, no code taken): FLTK draws every widget
// through box types, and Fl::set_boxtype() lets a program replace the draw function of the
// standard ones. We replace the bevelled UP/DOWN boxes by flat rounded boxes and register a few
// extra box types in the FL_FREE_BOXTYPE range.
#pragma once
#include <algorithm>
#include <cmath>
#include <functional>

#include <FL/Enumerations.H>

namespace openui_fltk {

// ───────────────────────────── Échelle d'affichage (HiDPI) ─────────────────────────────
// Pure functions (no screen access): tested apart from the windows.

// Scale derived from the DPI: 96 dpi = 1, bounded to [0.5, 4] and rounded to the quarter
// (the useful scales are 1, 1.25, 1.5…; a 100 dpi server stays at 1).
// Missing/invalid DPI => 1.
inline double computeScaleFromDpi(double hDpi, double vDpi) {
  double dpi = 0;
  if (hDpi > 0 && vDpi > 0) dpi = (hDpi + vDpi) / 2;
  else if (hDpi > 0) dpi = hDpi;
  else if (vDpi > 0) dpi = vDpi;
  if (dpi <= 0) return 1.0;
  const double s = std::clamp(dpi / 96.0, 0.5, 4.0);
  return std::round(s * 4.0) / 4.0;
}

// Automatic scale for a screen: the DPI, with a floor for large screens
// presented at a low DPI (typical WSLg/4K case, where the server reports 96 dpi for
// 2560 px ou plus : sans plancher le contenu resterait minuscule).
inline double computeAutoScale(int wPx, int hPx, double hDpi, double vDpi) {
  double s = computeScaleFromDpi(hDpi, vDpi);
  const int mx = std::max(wPx, hPx);
  if (mx >= 3200) s = std::max(s, 1.5);
  else if (mx >= 2560) s = std::max(s, 1.25);
  return s;
}

// Priority: --scale > OPENSURFACE_SCALE > FLTK_SCALING_FACTOR (multiplier of
// the automatic scale, as in FLTK) > automatic scale. Value <= 0 = undefined.
inline double resolveDisplayScale(double cliScale, double envScale, double fltkFactor, double autoScale) {
  if (cliScale > 0) return std::clamp(cliScale, 0.5, 4.0);
  if (envScale > 0) return std::clamp(envScale, 0.5, 4.0);
  const double f = fltkFactor > 0 ? fltkFactor : 1.0;
  return std::clamp(autoScale * f, 0.5, 4.0);
}

// Forced by the host code (the CLI --scale); <= 0 = automatic/environment.
void setScaleOverride(double scale);
double scaleOverride();

// Computes the scale (resolveDisplayScale on the real screens) and applies it to all
// screens through Fl::screen_scale(). Call BEFORE creating the windows (the
// FloatWindow constructor does). Returns the scale of screen 0.
double applyDisplayScale();

enum class ThemeMode { Dark, Light };

struct Palette {
  Fl_Color bg, card, border, text, muted;
  Fl_Color primary, primaryHover, primaryDown, onPrimary;
  Fl_Color secondary, secondaryHover, secondaryDown;
  Fl_Color header, zebra;                         // Table header row, odd rows
  Fl_Color field, fieldBorder, focus, selection;  // Input, Select
  Fl_Color track, thumb, thumbHover;              // Slider
  Fl_Color tagGray, tagGrayText, tagGreen, tagGreenText, tagRed, tagRedText;
  Fl_Color titleBar, titleText, titleHover, closeHover;  // FloatWindow title bar
  Fl_Color error;                                        // validation messages
};

struct Theme {
  ThemeMode mode = ThemeMode::Dark;
  Palette c{};
  int cardRadius = 8;      // Card, Metric
  int controlRadius = 6;   // Button, Input, Select, scrollbar and every standard box
  int margin = 12;         // around the whole document
  int gap = 8;             // between siblings
  int cardPad = 12;        // inside a Card
  int bodySize = 14;
  int headingSize = 20;
  int smallSize = 12;      // Tag, Metric label
  Fl_Font font = FL_HELVETICA;
  Fl_Font fontBold = FL_HELVETICA_BOLD;

  static Theme dark();
  static Theme light();
};

// The current theme (dark until changed). Cheap: a reference to a static.
const Theme& theme();
// Replaces the theme, (re)installs the box types and the FLTK global colours, tells the listeners
// and redraws every window.
void setTheme(const Theme& t);
void setThemeMode(ThemeMode m);  // keeps the metrics and fonts, swaps the palette
void toggleThemeMode();          // dark <-> light
ThemeMode themeMode();

// Installs the box types and FLTK's global colours for the current theme without changing it.
// Idempotent; setTheme() calls it. The renderer calls it when a Surface is created.
void installTheme();

// Called after every setTheme(): metrics may have changed, so a layout can recompute itself.
// Returns an id for removeThemeListener().
int addThemeListener(std::function<void()> fn);
void removeThemeListener(int id);

// Box types registered by installTheme() (FL_FREE_BOXTYPE range). The colour of a box is its fill.
Fl_Boxtype boxFlatRound();  // fill only, controlRadius
Fl_Boxtype boxCard();       // fine border (palette.border) + fill, cardRadius
Fl_Boxtype boxField();      // border (palette.fieldBorder) + fill, controlRadius
Fl_Boxtype boxPill();       // fill only, fully round (Slider track and knob)

// Drawing helpers shared by the renderer and the window (anti-aliasing is whatever FLTK gives).
void fillRound(int x, int y, int w, int h, int r, Fl_Color c);
void outlineRound(int x, int y, int w, int h, int r, Fl_Color border, Fl_Color fill);
void strokeRound(int x, int y, int w, int h, int r, Fl_Color c);  // 1 px outline only (focus rings)

}  // namespace openui_fltk
