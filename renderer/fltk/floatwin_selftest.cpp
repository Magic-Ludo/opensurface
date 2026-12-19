// floatwin_selftest: exercises FloatWindow, the theme and Surface::reset() on a real display.
//
//   floatwin_selftest [--scene DIR] [--lib FILE] [--unpinned] [--light] [--x11-check]
//                     [--shot FILE.ppm] [--hold SECONDS]
//
//   --x11-check   also reads _NET_WM_STATE back from the X server after every pin change
//                 (needs a window manager, or tests/ewmh_stub_wm on a bare Xvfb)
//   --shot        writes the window as a binary PPM (convert to PNG with any tool)
//   --hold        keeps the window open that many seconds after the checks (for xprop and the like)
// Prints "xid=0x..." and "backend=..." so a script can find the window. Exit code 0 = all PASS.
#include <FL/Fl.H>
#include <FL/Fl_Image_Surface.H>
#include <FL/Fl_RGB_Image.H>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include "floatwin.hpp"
#include "openui_fltk.hpp"
#include "theme.hpp"

#ifndef OPENSURFACE_DEFAULT_SCENE
#define OPENSURFACE_DEFAULT_SCENE "scenes/06-showcase"
#endif
#ifndef OPENSURFACE_DEFAULT_LIBRARY
#define OPENSURFACE_DEFAULT_LIBRARY "fixtures/upstream-1.0/library.json"
#endif

namespace fs = std::filesystem;
using namespace openui_fltk;

static std::string slurp(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) { std::fprintf(stderr, "cannot read %s\n", p.string().c_str()); std::exit(2); }
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static int gFails = 0, gTotal = 0;
static void check(bool ok, const std::string& what) {
  ++gTotal;
  if (!ok) ++gFails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
  std::fflush(stdout);
}
static void skip(const std::string& what) { std::printf("SKIP %s\n", what.c_str()); }

static void pump(double seconds) {
  auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < end) Fl::wait(0.01);
  Fl::do_widget_deletion();
}

// Synthetic mouse input, delivered the way the FLTK event loop would.
static void mouse(FloatWindow& fw, int ev, int x, int y, int button = FL_LEFT_MOUSE) {
  Fl::e_x = x;
  Fl::e_y = y;
  Fl::e_x_root = fw.x() + x;
  Fl::e_y_root = fw.y() + y;
  Fl::e_keysym = FL_Button + button;
  Fl::e_state = ev == FL_RELEASE ? 0 : FL_BUTTON1;
  Fl::e_is_click = 0;
  Fl::handle(ev, &fw);
}
static void click(FloatWindow& fw, int x, int y) {
  mouse(fw, FL_ENTER, x, y);
  mouse(fw, FL_PUSH, x, y);
  mouse(fw, FL_RELEASE, x, y);
}
static void drag(FloatWindow& fw, int x, int y, int dx, int dy) {
  mouse(fw, FL_PUSH, x, y);
  const int x0 = fw.x(), y0 = fw.y();
  // The root position is relative to where the window was when the drag started.
  Fl::e_x = x + dx;
  Fl::e_y = y + dy;
  Fl::e_x_root = x0 + x + dx;
  Fl::e_y_root = y0 + y + dy;
  Fl::e_state = FL_BUTTON1;
  Fl::handle(FL_DRAG, &fw);
  mouse(fw, FL_RELEASE, x + dx, y + dy);
}

static bool hasState(const std::vector<std::string>& v, const char* s) {
  for (const auto& e : v) if (e == s) return true;
  return false;
}

static bool writePpm(Fl_Window& win, const std::string& path) {
  Fl::flush();
  Fl_Image_Surface surf(win.w(), win.h());
  surf.draw(&win);
  Fl_RGB_Image* img = surf.image();
  if (!img) return false;
  const int w = img->w(), h = img->h(), d = img->d(), ld = img->ld() ? img->ld() : w * d;
  std::ofstream f(path, std::ios::binary);
  f << "P6\n" << w << " " << h << "\n255\n";
  const unsigned char* data = reinterpret_cast<const unsigned char*>(img->data()[0]);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) f.write(reinterpret_cast<const char*>(data + static_cast<size_t>(y) * ld + x * d), 3);
  delete img;
  return static_cast<bool>(f);
}

int main(int argc, char** argv) {
  std::string scene = OPENSURFACE_DEFAULT_SCENE, libPath = OPENSURFACE_DEFAULT_LIBRARY, shot;
  bool unpinned = false, light = false, x11check = false;
  double hold = 0;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto need = [&]() -> const char* {
      if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); }
      return argv[++i];
    };
    if (a == "--scene") scene = need();
    else if (a == "--lib") libPath = need();
    else if (a == "--unpinned") unpinned = true;
    else if (a == "--light") light = true;
    else if (a == "--x11-check") x11check = true;
    else if (a == "--shot") shot = need();
    else if (a == "--hold") hold = std::atof(need());
    else { std::fprintf(stderr, "unknown argument: %s\n", a.c_str()); return 2; }
  }

  auto lib = openui::Library::fromJson(openui::json::parse(slurp(libPath)));
  lib.setBindable("Input", "value");
  lib.setBindable("Select", "value");
  lib.setBindable("Slider", "value");
  const std::string source = slurp(fs::path(scene) / "stream.oui");

  setThemeMode(light ? ThemeMode::Light : ThemeMode::Dark);
  check(themeMode() == (light ? ThemeMode::Light : ThemeMode::Dark), "theme mode is applied before any window exists");

  openui::Stream stream(lib);
  FloatWindow fw(120, 80, 480, 620, "OpenSurface - selftest", !unpinned);
  Surface surface(fw.body(), stream);
  stream.feed(source);
  surface.refresh(true);
  bool closed = false;
  int pinEvents = 0;
  fw.onClose([&] { closed = true; });
  fw.onPinChanged([&](bool) { ++pinEvents; });
  fw.show();
  pump(0.5);

  const Backend be = displayBackend();
  std::printf("backend=%s xid=0x%llx pin_supported=%d\n", backendName(be), fw.nativeId(), fw.pinSupported());
  std::fflush(stdout);

  // ── Layout and content
  check(fw.shown() && fw.body()->w() == fw.w() - 2, "window shown, body fills the width under the title bar");
  check(!surface.visibleTexts().empty(), "the surface rendered the scene");
  check(surface.layoutProblems().empty(), "no layout problem inside the floating window");

  // ── Title bar tooltips, in English
  {
    std::vector<std::string> tips;
    for (int i = 0; i < fw.children(); ++i)
      if (fw.child(i)->tooltip()) tips.emplace_back(fw.child(i)->tooltip());
    auto has = [&](const std::string& t) { return std::find(tips.begin(), tips.end(), t) != tips.end(); };
    check(has("Close"), "the close button says Close");
    check(has("Switch light / dark"), "the theme button says what it switches");
    const std::string pinTip = !fw.pinSupported() ? fw.pinNote()
                               : fw.pinned()      ? "Pinned: above the other windows (click to lay it below)"
                                                  : "Laid below the other windows (click to pin it above)";
    check(has(pinTip), "the pin button shows its state or why it is greyed");
    if (!fw.pinSupported()) {
      static const char* kNotes[] = {
          "Pin has no effect: the window manager does not announce _NET_WM_STATE_ABOVE/BELOW "
          "(the case of WSLg, or of a session without a window manager).",
          "Pin unavailable under Wayland: the protocol does not let a window choose the stacking order "
          "(layer-shell would be needed). Try FLTK_BACKEND=x11.",
          "Pin not implemented on macOS.", "Pin unavailable: unknown windowing system."};
      check(std::find(std::begin(kNotes), std::end(kNotes), fw.pinNote()) != std::end(kNotes),
            "the reason of the greyed pin is in English: " + fw.pinNote());
    }
    FloatWindow framed(200, 200, 320, 240, "OpenSurface - framed");
    framed.setSystemFrame(true);
    check(framed.pinNote() == "System window frame (--system-frame): pin unavailable, the window manager moves "
                              "and frames the window.",
          "the reason given with a system frame is in English: " + framed.pinNote());
  }

  // ── Pin: capability matches the backend
  if (!fw.pinSupported()) {
    std::printf("pin note: %s\n", fw.pinNote().c_str());
    check(!fw.pinSupported(), std::string("pin is reported unsupported here (backend ") + backendName(be) + ")");
    check(!fw.pinNote().empty(), "the greyed pin has an explanation (tooltip)");
    const bool before = fw.pinned();
    check(!fw.setPinned(!before) && fw.pinned() == before, "setPinned() refuses and keeps the state");
    click(fw, fw.w() - 1 - 45, 15);
    check(fw.pinned() == before && pinEvents == 0, "clicking the greyed pin does nothing");
  } else {
    check(fw.pinSupported(), "pin is supported here");
    if (x11check && be == Backend::X11) {
      auto waitFor = [&](const char* want, const char* unwanted) {
        for (int i = 0; i < 100; ++i) {
          auto s = fw.windowManagerStates();
          if (hasState(s, want) && !hasState(s, unwanted)) return true;
          pump(0.02);
        }
        return false;
      };
      check(waitFor(unpinned ? "_NET_WM_STATE_BELOW" : "_NET_WM_STATE_ABOVE",
                    unpinned ? "_NET_WM_STATE_ABOVE" : "_NET_WM_STATE_BELOW"),
            std::string("X11: initial state is ") + (unpinned ? "BELOW" : "ABOVE") + " (set when the window was mapped)");
      fw.setPinned(false);
      check(waitFor("_NET_WM_STATE_BELOW", "_NET_WM_STATE_ABOVE"), "X11: setPinned(false) -> BELOW and not ABOVE");
      fw.setPinned(true);
      check(waitFor("_NET_WM_STATE_ABOVE", "_NET_WM_STATE_BELOW"), "X11: setPinned(true) -> ABOVE and not BELOW");
      pinEvents = 0;
      click(fw, fw.w() - 1 - 45, 15);  // the pin button
      check(!fw.pinned() && pinEvents == 1 && waitFor("_NET_WM_STATE_BELOW", "_NET_WM_STATE_ABOVE"),
            "X11: clicking the pin button unpins (BELOW)");
      click(fw, fw.w() - 1 - 45, 15);
      check(fw.pinned() && waitFor("_NET_WM_STATE_ABOVE", "_NET_WM_STATE_BELOW"), "X11: clicking again pins (ABOVE)");
      if (unpinned) { fw.setPinned(false); waitFor("_NET_WM_STATE_BELOW", "_NET_WM_STATE_ABOVE"); }
    } else if (be == Backend::X11) {
      skip("X11 _NET_WM_STATE read-back (pass --x11-check, with a window manager or ewmh_stub_wm)");
      const bool was = fw.pinned();
      click(fw, fw.w() - 1 - 45, 15);
      check(fw.pinned() == !was, "clicking the pin button toggles the state");
      click(fw, fw.w() - 1 - 45, 15);
    } else {
      skip("stacking read-back is only implemented for X11");
    }
  }

  // ── Theme switch from the title bar
  const ThemeMode m0 = themeMode();
  click(fw, fw.w() - 1 - 75, 15);
  check(themeMode() != m0, "theme button switches dark/light");
  click(fw, fw.w() - 1 - 75, 15);
  check(themeMode() == m0, "theme button switches back");

  // ── Move by dragging the title bar
  if (be == Backend::Wayland) {
    // FLTK moves a Wayland window with xdg_toplevel_move(), which needs the serial of a real
    // button press: a synthetic drag cannot test it.
    skip("dragging the title bar on Wayland (the compositor moves the window; needs a real mouse)");
  } else {
    const int x0 = fw.x(), y0 = fw.y();
    drag(fw, 60, 12, 40, 25);
    check(fw.x() == x0 + 40 && fw.y() == y0 + 25, "dragging the title bar moves the window by the mouse delta");
    pump(0.3);
    int sx = 0, sy = 0;
    if (fw.screenPosition(sx, sy))
      check(sx == fw.x() && sy == fw.y(), "X11: the server agrees on the new position (" + std::to_string(sx) + "," +
                                              std::to_string(sy) + ")");
    drag(fw, 60, 12, -40, -25);
    pump(0.1);
  }

  // ── Resize with the grip
  {
    const int w0 = fw.w(), h0 = fw.h();
    drag(fw, fw.w() - 5, fw.h() - 4, 30, 20);
    check(fw.w() == w0 + 30 && fw.h() == h0 + 20, "dragging the grip resizes the window");
    check(fw.body()->w() == fw.w() - 2 && surface.layoutProblems().empty(), "the body and the layout follow the new size");
    drag(fw, fw.w() - 5, fw.h() - 4, -30, -20);
  }

  // ── Surface::reset()
  {
    const auto before = surface.visibleTexts();
    surface.reset();
    check(surface.visibleTexts().empty() && surface.findWidget("Button") == nullptr && surface.rebuilds() == 0,
          "Surface::reset() destroys the widgets");
    pump(0.1);
    stream.feed(source);
    surface.refresh(true);
    check(surface.visibleTexts() == before, "after reset() the same source renders the same texts");
    surface.reset();
    stream.feed("root = Stack([Text(\"autre\")])");
    surface.refresh(true);
    check(surface.visibleTexts() == std::vector<std::string>{"autre"}, "after reset() another document replaces the first");
    surface.reset();
    stream.feed(source);
    surface.refresh(true);
  }

  // ── Close button
  click(fw, fw.w() - 1 - 15, 15);
  check(closed, "close button calls onClose");

  if (!shot.empty()) {
    pump(0.2);
    check(writePpm(fw, shot), "wrote " + shot);
  }
  if (hold > 0) {
    std::printf("holding %.1fs\n", hold);
    std::fflush(stdout);
    pump(hold);
  }
  fw.hide();
  std::printf("%s floatwin_selftest: %d check(s), %d failure(s)\n", gFails ? "FAIL" : "PASS", gTotal, gFails);
  return gFails ? 1 : 0;
}
