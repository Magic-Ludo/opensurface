// FloatWindow: a borderless top-level window with its own title bar (title, theme switch, PIN and
// close buttons) that the user moves with the mouse. It is the "desk widget" frame of OpenSurface.
// Moving: _NET_WM_MOVERESIZE when the X11 window manager announces it (a plain XMoveWindow is a
// ConfigureRequest a manager may ignore — WSLg/Xwayland does), xdg_toplevel_move via FLTK on
// Wayland, XMoveWindow otherwise. setSystemFrame() (--system-frame, automatic under WSL) lets
// the window manager draw the frame instead; the pin is then unavailable. The window sets an
// explicit FL_CURSOR_ARROW cursor: FL_CURSOR_DEFAULT never defines one on X11, so the pointer
// would inherit the (invisible under WSLg) root cursor.
//
// Pin semantics: pinned = above every other window, not pinned = below them, like something laid
// on the desktop.
//   X11      _NET_WM_STATE_ABOVE / _NET_WM_STATE_BELOW, asked of the window manager with a client
//            message sent to the root window (EWMH). It is a request: the window manager decides.
//   Windows  SetWindowPos(HWND_TOPMOST / HWND_BOTTOM). Cross-compiled (mingw-w64) and run
//            under Wine (WS_EX_TOPMOST state read); never tested on a real Windows.
//   Wayland  the core protocol cannot order toplevels (it needs layer-shell, which GNOME does not
//            offer): the pin button is greyed out with a tooltip that says why.
//   macOS    not implemented: same greyed button.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>

namespace openui_fltk {

enum class Backend { X11, Wayland, Windows, MacOS, Unknown };

// The windowing system FLTK is actually using (opens the display if needed). With a FLTK built for
// both X11 and Wayland this is decided at run time: FLTK_BACKEND=x11 forces X11.
Backend displayBackend();
const char* backendName(Backend b);

struct PinSupport {
  bool supported = false;
  std::string reason;  // why not, in the UI language (shown as the tooltip of the greyed pin)
};
PinSupport pinSupport();

// True when running under WSL (WSL_DISTRO_NAME/WSL_INTEROP, or "microsoft" in
// /proc/sys/kernel/osrelease). Cached.
bool isWslEnvironment();
// Frame choice for the floating windows: OPENSURFACE_SYSTEM_FRAME=1/0 wins,
// otherwise a system frame is used automatically under WSL (WSLg cannot move
// borderless windows reliably, see below).
bool systemFrameWanted();
// X11 only: the window manager announces _NET_WM_MOVERESIZE in _NET_SUPPORTED,
// so a title-bar drag must be handed to it instead of XMoveWindow (which a
// window manager may ignore for a managed toplevel).
bool wmMoveResizeSupported();

class FloatWindow : public Fl_Double_Window {
 public:
  // The size is the whole window, title bar included. Not shown until show().
  FloatWindow(int x, int y, int w, int h, const char* title = "OpenSurface", bool pinned = true);
  ~FloatWindow() override;

  // The area under the title bar: give it to Surface as its host.
  Fl_Group* body() const { return body_; }
  static int titleBarHeight();

  void setTitle(const std::string& t);
  const std::string& title() const { return title_; }

  // Pin. setPinned() returns false (and changes nothing) when the platform cannot honour it.
  bool pinned() const { return pinned_; }
  bool setPinned(bool on);
  bool pinSupported() const { return pin_.supported; }
  const std::string& pinNote() const { return pin_.reason; }

  // System frame (--system-frame): the window manager draws the border and the
  // title bar and moves the window; the drawn title bar, its buttons and the pin
  // are disabled (pin is reported unsupported). Call before show(); returns
  // false (no change) once the window is shown.
  bool setSystemFrame(bool on);
  bool systemFrame() const { return systemFrame_; }

  // Called by the close button. Default: hide() (which ends Fl::run() with the last window).
  void onClose(std::function<void()> fn) { onClose_ = std::move(fn); }
  // Called after the pin state changed through the button or setPinned().
  void onPinChanged(std::function<void(bool)> fn) { onPin_ = std::move(fn); }

  void show() override;
  using Fl_Double_Window::show;
  void resize(int X, int Y, int W, int H) override;
  int handle(int e) override;
  void draw() override;

  // Re-sends the stacking request to the window manager (the pin state is applied when the
  // window gets mapped; this is for when it was mapped before the state was chosen).
  void applyStacking();

  // Diagnostics (X11 only, empty / false elsewhere). windowManagerStates() reads _NET_WM_STATE back
  // from the server, as `xprop -id <xid> _NET_WM_STATE` does; screenPosition() is the position of
  // the window on the screen as the X server sees it.
  unsigned long long nativeId();  // X11 window id or HWND of the shown window, else 0
  std::vector<std::string> windowManagerStates();
  bool screenPosition(int& x, int& y);

  // Internal.
  void closeClicked();
  void pinClicked();
  void themeClicked();
  void refreshPinTooltip();

 private:
  struct Button;
  bool inTitleBar() const;

  std::string title_;
  Fl_Group* body_ = nullptr;
  Button* closeBtn_ = nullptr;
  Button* pinBtn_ = nullptr;
  Button* themeBtn_ = nullptr;
  PinSupport pin_;
  bool pinned_ = true;
  bool systemFrame_ = false;
  bool dragging_ = false, resizing_ = false;
  bool wmDragging_ = false;  // the window manager is moving/resizing (EWMH), we must not
  int dragDx_ = 0, dragDy_ = 0;
  std::function<void()> onClose_;
  std::function<void(bool)> onPin_;
};

}  // namespace openui_fltk
