#include "floatwin.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include <FL/Fl.H>
#include <FL/Fl_Tooltip.H>
#include <FL/Fl_Widget.H>
#include <FL/fl_draw.H>

#include "theme.hpp"

// platform.H pulls in Xlib (macros such as None, Status, Bool): keep it after every FLTK header.
#include <FL/platform.H>
#if defined(FLTK_USE_X11) && !defined(_WIN32)
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#define OPENSURFACE_HAVE_X11 1
#endif

namespace openui_fltk {

namespace {
constexpr int kBar = 30;       // title bar height
constexpr int kBtn = 30;       // title bar button width
constexpr int kFooter = 10;    // bottom strip holding the resize grip
constexpr int kGripW = 28;     // width of the resize hit zone, bottom right
constexpr int kMinW = 220, kMinH = 120;

const Palette& pal() { return theme().c; }
}  // namespace

// ───────────────────────────── Backend and platform stacking ─────────────────────────────

Backend displayBackend() {
  static Backend b = Backend::Unknown;
  static bool known = false;
  if (known) return b;
#if defined(_WIN32)
  b = Backend::Windows;
#elif defined(__APPLE__)
  b = Backend::MacOS;
#else
  fl_open_display();  // FLTK picks X11 or Wayland here (FLTK_BACKEND, WAYLAND_DISPLAY, DISPLAY)
#if defined(FLTK_USE_WAYLAND)
  if (fl_wl_display()) b = Backend::Wayland;
  else
#endif
#if defined(OPENSURFACE_HAVE_X11)
  if (fl_x11_display()) b = Backend::X11;
#endif
  {}
#endif
  known = true;
  return b;
}

const char* backendName(Backend b) {
  switch (b) {
    case Backend::X11: return "x11";
    case Backend::Wayland: return "wayland";
    case Backend::Windows: return "windows";
    case Backend::MacOS: return "macos";
    default: return "unknown";
  }
}

namespace {
// EWMH: a window manager lists the hints it understands in _NET_SUPPORTED on the root window.
bool x11WmAnnounces(const char* atomName) {
#if defined(OPENSURFACE_HAVE_X11)
  if (displayBackend() != Backend::X11) return false;
  Display* d = fl_x11_display();
  if (!d) return false;
  const Atom want = XInternAtom(d, atomName, False);
  Atom type = 0;
  int format = 0;
  unsigned long n = 0, left = 0;
  unsigned char* data = nullptr;
  bool found = false;
  if (XGetWindowProperty(d, DefaultRootWindow(d), XInternAtom(d, "_NET_SUPPORTED", False), 0, 4096, False, XA_ATOM,
                         &type, &format, &n, &left, &data) == Success && data) {
    if (type == XA_ATOM && format == 32) {
      const long* atoms = reinterpret_cast<const long*>(data);  // Xlib returns 32-bit items as longs
      for (unsigned long i = 0; i < n; ++i) found = found || static_cast<Atom>(atoms[i]) == want;
    }
    XFree(data);
  }
  return found;
#else
  (void)atomName;
  return false;
#endif
}

// WSLg's Xwayland window manager lists only fullscreen/maximize + moveresize, so
// ABOVE/BELOW requests do nothing there.
bool x11WmAnnouncesAboveBelow() {
  return x11WmAnnounces("_NET_WM_STATE_ABOVE") && x11WmAnnounces("_NET_WM_STATE_BELOW");
}

// _NET_WM_MOVERESIZE client message to the root window: the window manager moves
// (direction 8) or resizes (4 = bottom-right) the window interactively. Returns
// false when there is no X11 window to ask about.
bool sendMoveResize(Fl_Window* win, int rootX, int rootY, long direction) {
#if defined(OPENSURFACE_HAVE_X11)
  if (displayBackend() != Backend::X11) return false;
  Display* d = fl_x11_display();
  const ::Window w = fl_xid(win);
  if (!d || !w) return false;
  XEvent ev;
  std::memset(&ev, 0, sizeof ev);
  ev.xclient.type = ClientMessage;
  ev.xclient.window = w;
  ev.xclient.message_type = XInternAtom(d, "_NET_WM_MOVERESIZE", False);
  ev.xclient.format = 32;
  ev.xclient.data.l[0] = rootX;
  ev.xclient.data.l[1] = rootY;
  ev.xclient.data.l[2] = direction;
  ev.xclient.data.l[3] = 1;  // button 1
  ev.xclient.data.l[4] = 1;  // source indication: a normal application
  XSendEvent(d, DefaultRootWindow(d), False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
  XFlush(d);
  return true;
#else
  (void)win;
  (void)rootX;
  (void)rootY;
  (void)direction;
  return false;
#endif
}
}  // namespace

bool isWslEnvironment() {
  static int cached = -1;
  if (cached >= 0) return cached == 1;
  cached = 0;
#if !defined(_WIN32)
  if (std::getenv("WSL_DISTRO_NAME") || std::getenv("WSL_INTEROP")) {
    cached = 1;
  } else if (std::ifstream f{"/proc/sys/kernel/osrelease"}) {
    std::string line;
    std::getline(f, line);
    for (auto& c : line) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (line.find("microsoft") != std::string::npos || line.find("wsl") != std::string::npos) cached = 1;
  }
#endif
  return cached == 1;
}

bool systemFrameWanted() {
  const char* v = std::getenv("OPENSURFACE_SYSTEM_FRAME");
  if (v && *v) return std::strcmp(v, "0") != 0 && std::strcmp(v, "false") != 0;
  return isWslEnvironment();
}

bool wmMoveResizeSupported() { return x11WmAnnounces("_NET_WM_MOVERESIZE"); }

PinSupport pinSupport() {
  switch (displayBackend()) {
    case Backend::X11:
      if (x11WmAnnouncesAboveBelow()) return {true, ""};
      return {false,
              "Pin has no effect: the window manager does not announce _NET_WM_STATE_ABOVE/BELOW "
              "(the case of WSLg, or of a session without a window manager)."};
    case Backend::Windows: return {true, ""};
    case Backend::Wayland:
      return {false,
              "Pin unavailable under Wayland: the protocol does not let a window choose the stacking order "
              "(layer-shell would be needed). Try FLTK_BACKEND=x11."};
    case Backend::MacOS: return {false, "Pin not implemented on macOS."};
    default: return {false, "Pin unavailable: unknown windowing system."};
  }
}

namespace {

// Asks the platform to put `win` above (true) or below (false) the other windows.
void setStacking(Fl_Window* win, bool above) {
#if defined(_WIN32)
  SetWindowPos(reinterpret_cast<HWND>(fl_xid(win)), above ? HWND_TOPMOST : HWND_BOTTOM, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#elif defined(OPENSURFACE_HAVE_X11)
  if (displayBackend() != Backend::X11) return;
  Display* d = fl_x11_display();
  const ::Window w = fl_xid(win);
  if (!d || !w) return;
  const Atom state = XInternAtom(d, "_NET_WM_STATE", False);
  const Atom above_a = XInternAtom(d, "_NET_WM_STATE_ABOVE", False);
  const Atom below_a = XInternAtom(d, "_NET_WM_STATE_BELOW", False);
  // EWMH: for a mapped window the state is changed by a client message sent to the root window.
  auto request = [&](long action, Atom what) {
    XEvent ev;
    std::memset(&ev, 0, sizeof ev);
    ev.xclient.type = ClientMessage;
    ev.xclient.window = w;
    ev.xclient.message_type = state;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = action;  // 0 remove, 1 add
    ev.xclient.data.l[1] = static_cast<long>(what);
    ev.xclient.data.l[2] = 0;
    ev.xclient.data.l[3] = 1;  // source indication: a normal application
    XSendEvent(d, DefaultRootWindow(d), False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
  };
  request(0, above ? below_a : above_a);  // leave the other layer first
  request(1, above ? above_a : below_a);
  XFlush(d);
#else
  (void)win;
  (void)above;
#endif
}

#if defined(OPENSURFACE_HAVE_X11)
// A window is only managed once it is mapped: that is the moment to ask for its layer.
int onSystemEvent(void* ev, void*) {
  const XEvent* xe = static_cast<const XEvent*>(ev);
  if (xe->type == MapNotify) {
    if (auto* fw = dynamic_cast<FloatWindow*>(fl_find(xe->xmap.window))) fw->applyStacking();
  }
  return 0;  // never consume the event
}
#endif

void hookMapNotify() {
#if defined(OPENSURFACE_HAVE_X11)
  static bool done = false;
  if (done || displayBackend() != Backend::X11) return;
  done = true;
  Fl::add_system_handler(onSystemEvent, nullptr);
#endif
}

}  // namespace

// ───────────────────────────── Title bar buttons ─────────────────────────────

struct FloatWindow::Button : public Fl_Widget {
  enum Kind { Close, Pin, Theme } kind;
  FloatWindow* owner;
  bool hover = false, pressed = false;

  Button(Kind k, FloatWindow* o) : Fl_Widget(0, 0, kBtn, kBar - 1), kind(k), owner(o) {
    box(FL_NO_BOX);
    clear_visible_focus();
  }

  static void drawPin(int cx, int cy, bool pinned, Fl_Color col) {
    fl_push_matrix();
    fl_translate(cx, cy);
    if (!pinned) fl_rotate(45);  // laid down: tilted, head only outlined
    fl_color(col);
    if (pinned) { fl_begin_polygon(); fl_circle(0, -4.5, 4.0); fl_end_polygon(); }
    else { fl_begin_loop(); fl_circle(0, -4.5, 3.6); fl_end_loop(); }
    fl_begin_line(); fl_vertex(-5, 0.5); fl_vertex(5, 0.5); fl_end_line();
    fl_begin_line(); fl_vertex(0, 0.5); fl_vertex(0, 7); fl_end_line();
    fl_pop_matrix();
  }

  void draw() override {
    const Palette& c = pal();
    const bool enabled = kind != Pin || owner->pinSupported();
    if (enabled && (hover || pressed))
      fillRound(x() + 3, y() + 3, w() - 6, h() - 6, theme().controlRadius, kind == Close ? c.closeHover : c.titleHover);
    const int cx = x() + w() / 2, cy = y() + h() / 2;
    Fl_Color ink = c.titleText;
    fl_line_style(FL_SOLID, 1);
    switch (kind) {
      case Close:
        if (hover) ink = c.onPrimary;
        fl_color(ink);
        fl_line_style(FL_SOLID, 2);
        fl_line(cx - 4, cy - 4, cx + 4, cy + 4);
        fl_line(cx - 4, cy + 4, cx + 4, cy - 4);
        fl_line_style(0);
        break;
      case Theme:
        fl_color(ink);
        fl_arc(cx - 6, cy - 6, 12, 12, 0, 360);
        fl_pie(cx - 6, cy - 6, 12, 12, 90, 270);  // the dark half
        break;
      case Pin: {
        Fl_Color col = !owner->pinSupported() ? fl_color_average(c.titleText, c.titleBar, 0.3f)
                       : owner->pinned()      ? c.primary
                                              : fl_color_average(c.titleText, c.titleBar, 0.75f);
        drawPin(cx, cy, owner->pinned() && owner->pinSupported(), col);
        break;
      }
    }
    fl_line_style(0);
  }

  int handle(int e) override {
    switch (e) {
      case FL_ENTER: hover = true; redraw(); return 1;
      case FL_LEAVE: hover = false; pressed = false; redraw(); return 1;
      case FL_PUSH:
        if (Fl::event_button() != FL_LEFT_MOUSE) return 0;
        pressed = true;
        redraw();
        return 1;
      case FL_DRAG: {
        bool in = Fl::event_inside(this);
        if (in != pressed) { pressed = in; redraw(); }
        return 1;
      }
      case FL_RELEASE: {
        bool fire = pressed && Fl::event_inside(this);
        pressed = false;
        redraw();
        if (fire) {
          if (kind == Close) owner->closeClicked();
          else if (kind == Pin) owner->pinClicked();
          else owner->themeClicked();
        }
        return 1;
      }
      default: return Fl_Widget::handle(e);
    }
  }
};

// ───────────────────────────── FloatWindow ─────────────────────────────

int FloatWindow::titleBarHeight() { return kBar; }

FloatWindow::FloatWindow(int x, int y, int w, int h, const char* title, bool pinned)
    : Fl_Double_Window(x, y, w, h), title_(title ? title : ""), pinned_(pinned) {
  applyDisplayScale();  // HiDPI: before any widget is created (theme metrics stay logical)
  installTheme();
  pin_ = pinSupport();
  border(0);
  box(FL_NO_BOX);  // draw() paints everything itself
  copy_label(title_.c_str());  // the window manager may show it in a task list
  resizable(nullptr);          // the layout below is explicit

  body_ = new Fl_Group(1, kBar, w - 2, std::max(h - kBar - kFooter, 1));
  body_->box(FL_NO_BOX);
  body_->end();
  closeBtn_ = new Button(Button::Close, this);
  pinBtn_ = new Button(Button::Pin, this);
  themeBtn_ = new Button(Button::Theme, this);
  closeBtn_->copy_tooltip("Close");
  themeBtn_->copy_tooltip("Switch light / dark");
  refreshPinTooltip();
  end();
  size_range(kMinW, kMinH);
  resize(x, y, w, h);  // places the bar buttons
  hookMapNotify();
}

FloatWindow::~FloatWindow() = default;

void FloatWindow::refreshPinTooltip() {
  if (!pin_.supported) pinBtn_->copy_tooltip(pin_.reason.c_str());
  else if (pinned_) pinBtn_->copy_tooltip("Pinned: above the other windows (click to lay it below)");
  else pinBtn_->copy_tooltip("Laid below the other windows (click to pin it above)");
  pinBtn_->redraw();
}

void FloatWindow::setTitle(const std::string& t) {
  title_ = t;
  copy_label(title_.c_str());
  redraw();
}

bool FloatWindow::setPinned(bool on) {
  if (!pin_.supported) return false;
  pinned_ = on;
  applyStacking();
  refreshPinTooltip();
  if (onPin_) onPin_(pinned_);
  return true;
}

void FloatWindow::applyStacking() {
  if (pin_.supported && shown()) setStacking(this, pinned_);
}

unsigned long long FloatWindow::nativeId() {
  if (!shown()) return 0;
#if defined(_WIN32) || defined(OPENSURFACE_HAVE_X11)
  if (displayBackend() == Backend::X11 || displayBackend() == Backend::Windows)
    return static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(reinterpret_cast<void*>(fl_xid(this))));
#endif
  return 0;
}

std::vector<std::string> FloatWindow::windowManagerStates() {
  std::vector<std::string> out;
#if defined(OPENSURFACE_HAVE_X11)
  if (displayBackend() != Backend::X11 || !shown()) return out;
  Display* d = fl_x11_display();
  const ::Window w = fl_xid(this);
  if (!d || !w) return out;
  Atom type = 0;
  int format = 0;
  unsigned long n = 0, left = 0;
  unsigned char* data = nullptr;
  if (XGetWindowProperty(d, w, XInternAtom(d, "_NET_WM_STATE", False), 0, 64, False, XA_ATOM, &type, &format, &n,
                         &left, &data) == Success && data) {
    if (type == XA_ATOM && format == 32) {
      const long* atoms = reinterpret_cast<const long*>(data);  // Xlib returns 32-bit items as longs
      for (unsigned long i = 0; i < n; ++i) {
        char* name = XGetAtomName(d, static_cast<Atom>(atoms[i]));
        if (name) { out.emplace_back(name); XFree(name); }
      }
    }
    XFree(data);
  }
#endif
  return out;
}

bool FloatWindow::screenPosition(int& x, int& y) {
#if defined(OPENSURFACE_HAVE_X11)
  if (displayBackend() == Backend::X11 && shown()) {
    Display* d = fl_x11_display();
    const ::Window w = fl_xid(this);
    ::Window child;
    if (d && w && XTranslateCoordinates(d, w, DefaultRootWindow(d), 0, 0, &x, &y, &child)) return true;
  }
#endif
  (void)x;
  (void)y;
  return false;
}

void FloatWindow::closeClicked() {
  if (onClose_) onClose_();
  else hide();
}
void FloatWindow::pinClicked() { setPinned(!pinned_); }
void FloatWindow::themeClicked() { toggleThemeMode(); }

bool FloatWindow::setSystemFrame(bool on) {
  if (shown()) return false;
  if (on == systemFrame_) return true;
  systemFrame_ = on;
  border(on ? 1 : 0);
  if (on) {
    pin_ = {false, "System window frame (--system-frame): pin unavailable, the window manager moves "
                   "and frames the window."};
    closeBtn_->hide();
    pinBtn_->hide();
    themeBtn_->hide();
  } else {
    pin_ = pinSupport();
    closeBtn_->show();
    pinBtn_->show();
    themeBtn_->show();
  }
  refreshPinTooltip();
  resize(x(), y(), w(), h());
  return true;
}

void FloatWindow::show() {
  Fl_Double_Window::show();
  // Explicit cursor: FL_CURSOR_DEFAULT (0) resolves to cursor_default, itself 0, and the
  // FLTK X11 driver then draws the hand without ever calling XDefineCursor — the window inherits
  // the parent/root cursor, invisible under WSLg (Xwayland). FL_CURSOR_ARROW defines a
  // real arrow; child widgets share this window's cursor (Input sets its own when focused).
  // Not on Windows (Windows behaviour unchanged, except the scale).
#if !defined(_WIN32)
  default_cursor(FL_CURSOR_ARROW);
  cursor(FL_CURSOR_ARROW);
#endif
#if defined(_WIN32)
  applyStacking();  // the HWND exists as soon as show() returns (X11: on MapNotify, see hookMapNotify)
#endif
}

bool FloatWindow::inTitleBar() const {
  return !systemFrame_ && Fl::event_y() >= 0 && Fl::event_y() < kBar && Fl::event_x() >= 0 && Fl::event_x() < w();
}

void FloatWindow::resize(int X, int Y, int W, int H) {
  Fl_Double_Window::resize(X, Y, W, H);
  W = w();
  H = h();
  if (!body_) return;
  if (systemFrame_) {  // no drawn bar: the body is the whole client area
    body_->resize(0, 0, W, H);
    redraw();
    return;
  }
  body_->resize(1, kBar, std::max(W - 2, 1), std::max(H - kBar - kFooter, 1));
  closeBtn_->resize(W - 1 - kBtn, 1, kBtn, kBar - 1);
  pinBtn_->resize(W - 1 - 2 * kBtn, 1, kBtn, kBar - 1);
  themeBtn_->resize(W - 1 - 3 * kBtn, 1, kBtn, kBar - 1);
  redraw();
}

int FloatWindow::handle(int e) {
  if (systemFrame_) return Fl_Double_Window::handle(e);  // the WM moves/frames the window
  switch (e) {
    case FL_PUSH:
      if (Fl::event_button() == FL_LEFT_MOUSE) {
        if (Fl::event_x() >= w() - kGripW && Fl::event_y() >= h() - kFooter) {  // resize grip
          // Prefer the window manager (EWMH) when it announces _NET_WM_MOVERESIZE:
          // position()/size() on a managed toplevel is a ConfigureRequest the WM may
          // ignore (WSLg/Xwayland does), the WM-driven move cannot be refused that way.
          if (wmMoveResizeSupported() && sendMoveResize(this, Fl::event_x_root(), Fl::event_y_root(), 4)) {
            wmDragging_ = true;
            return 1;
          }
          resizing_ = true;
          dragDx_ = w() - Fl::event_x_root();
          dragDy_ = h() - Fl::event_y_root();
          return 1;
        }
        if (Fl_Double_Window::handle(e)) return 1;  // a button or the body wants it
        if (inTitleBar()) {
          if (wmMoveResizeSupported() && sendMoveResize(this, Fl::event_x_root(), Fl::event_y_root(), 8)) {
            wmDragging_ = true;  // the WM moves the window; our FL_DRAG must not fight it
            return 1;
          }
          // Wayland: position() during a button-1 drag is turned by FLTK's driver into
          // xdg_toplevel_move() (it needs the serial of a real press). Other backends
          // without a WM (bare Xvfb): XMoveWindow directly. Both go through dragging_.
          dragging_ = true;
          dragDx_ = Fl::event_x_root() - x();
          dragDy_ = Fl::event_y_root() - y();
          return 1;
        }
        return 0;
      }
      break;
    case FL_DRAG:
      if (wmDragging_) return 1;  // the window manager is driving
      if (dragging_) {
        position(Fl::event_x_root() - dragDx_, Fl::event_y_root() - dragDy_);
        return 1;
      }
      if (resizing_) {
        size(std::max(Fl::event_x_root() + dragDx_, kMinW), std::max(Fl::event_y_root() + dragDy_, kMinH));
        return 1;
      }
      break;
    case FL_RELEASE:
      if (wmDragging_) {
        wmDragging_ = false;
        return 1;
      }
      if (dragging_ || resizing_) {
        dragging_ = resizing_ = false;
        return 1;
      }
      break;
    case FL_UNFOCUS:
#if defined(_WIN32)
      if (!pinned_) applyStacking();  // Windows raises a clicked window: put it back down
#endif
      break;
    default: break;
  }
  return Fl_Double_Window::handle(e);
}

void FloatWindow::draw() {
  const Palette& c = pal();
  if (systemFrame_) {  // the WM draws the frame: paint the client background only
    if (damage() & ~FL_DAMAGE_CHILD) {
      fl_color(c.bg);
      fl_rectf(0, 0, w(), h());
      draw_children();
    } else {
      Fl_Double_Window::draw();
    }
    return;
  }
  if (damage() & ~FL_DAMAGE_CHILD) {
    // Frame, then the title bar, then the footer with the grip; the children go on top.
    fl_color(c.border);
    fl_rectf(0, 0, w(), h());
    fl_color(c.bg);
    fl_rectf(1, kBar, w() - 2, h() - kBar - 1);
    fl_color(c.titleBar);
    fl_rectf(1, 1, w() - 2, kBar - 1);
    fl_color(c.border);
    fl_xyline(1, kBar - 1, w() - 2);

    const int textW = std::max(w() - 3 * kBtn - 20, 1);
    fl_font(theme().fontBold, 13);
    fl_color(c.titleText);
    fl_push_clip(1, 1, textW + 10, kBar - 1);
    fl_draw(title_.c_str(), 10, 1, textW, kBar - 1, FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP, nullptr, 0);
    fl_pop_clip();

    fl_color(fl_color_average(c.muted, c.bg, 0.7f));  // grip: three diagonal strokes
    for (int i = 0; i < 3; ++i) {
      int o = 3 + 3 * i;
      fl_line(w() - 2 - o, h() - 2, w() - 2, h() - 2 - o);
    }
    draw_children();
  } else {
    Fl_Double_Window::draw();  // only the children that asked for it (hover, typing...)
  }
}

}  // namespace openui_fltk
