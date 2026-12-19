// OpenSurface spike: parse an OpenUI Lang document and render it with FLTK.
//   spike [file.oui] [--lib library.json] [--selftest] [--shot out.png] [--size WxH]
//   spike --scene <scene-folder | scenes-root> [--lib library.json] [--selftest]
//         [--shot out.png | --shot-dir dir] [--size WxH]
// --scene loads <folder>/stream.oui with the official test library (fixtures/upstream-1.0/library.json);
// given a folder of scenes it runs them all (self-tests and captures only).
#include <FL/Fl.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Image_Surface.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_RGB_Image.H>
#include <FL/Fl_Scroll.H>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "floatwin.hpp"
#include "openui_fltk.hpp"

namespace fs = std::filesystem;

static std::string slurp(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) { std::fprintf(stderr, "cannot read %s\n", p.string().c_str()); std::exit(2); }
  std::ostringstream ss; ss << f.rdbuf(); return ss.str();
}

// ───────────────────────────── Library ─────────────────────────────

// @Upper(text): ASCII and Latin-1 letters (enough for the French scenes); other characters are kept.
static std::string upperUtf8(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) o += static_cast<char>(std::toupper(c));
    else if (c == 0xC3 && i + 1 < s.size()) {  // U+00C0..U+00FF
      unsigned char d = static_cast<unsigned char>(s[++i]);
      if (d >= 0xA0 && d <= 0xBE && d != 0xB7) d -= 0x20;  // a-grave..thorn (not divide) -> upper
      o += static_cast<char>(0xC3); o += static_cast<char>(d);
    } else o += s[i];
  }
  return o;
}

static openui::Library makeLibrary(const fs::path& libJson) {
  auto spec = openui::json::parse(slurp(libJson));
  auto lib = openui::Library::fromJson(spec);
  openui_fltk::bindSignatureProps(lib, spec);  // $binding props declared by the signatures
  lib.setBindable("Input", "value");
  lib.setBindable("Select", "value");
  lib.setBindable("Slider", "value");
  lib.impls["Upper"] = [](const std::vector<openui::Value>& a) {
    return a.empty() || a[0].kind != openui::Kind::Str ? openui::Value::null() : openui::Value::str(upperUtf8(a[0].s));
  };
  return lib;
}

// No compiled absolute path: everything is resolved relative to the executable
// (the exe directory, then its parent — the exe lives in the repository build/ —, then the cwd).
// Windows UNC paths (\\server\share\..., e.g. \\wsl.localhost\...): the libstdc++
// of mingw does not recognise the \\ prefix as a root and lexically_normal() loses it
// (\\srv\share\x\..\y becomes \srv\share\y, verified under Wine). The rest of the
// path is therefore normalised and the \\ prefix reattached by hand; \\?\UNC\ back to \\.
static fs::path lexicallyNormalPreserveUnc(const fs::path& in) {
  std::string s = in.string();
  std::string prefix;
  const std::string extUnc = "\\\\?\\UNC\\";  // \\?\UNC\server\share
  const std::string extDev = "\\\\?\\";       // \\?\C:\...
  if (s.rfind(extUnc, 0) == 0) { prefix = "\\\\"; s = s.substr(extUnc.size()); }
  else if (s.rfind(extDev, 0) == 0) { s = s.substr(extDev.size()); }
  else if (s.size() >= 2 && s[0] == '\\' && s[1] == '\\' && (s.size() == 2 || s[2] != '\\')) {
    prefix = "\\\\";
    s = s.substr(2);
  }
  if (prefix.empty()) return in.lexically_normal();
  return fs::path(prefix + fs::path(s).lexically_normal().string());
}

static fs::path exeDir() {
#if defined(_WIN32)
  std::wstring buf(32768, L'\0');
  DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
  if (n > 0 && n < buf.size()) {
    std::wstring w(buf.data(), n);
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len > 0) {
      std::string u8(static_cast<size_t>(len), '\0');
      WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), u8.data(), len, nullptr, nullptr);
      fs::path p = lexicallyNormalPreserveUnc(
          fs::path(std::u8string(reinterpret_cast<const char8_t*>(u8.data()),
                                 reinterpret_cast<const char8_t*>(u8.data() + u8.size()))));
      if (p.has_parent_path()) return p.parent_path();
    }
  }
  return fs::path(".");
#else
  std::error_code ec;
  fs::path p = fs::read_symlink("/proc/self/exe", ec);
  if (!ec && !p.empty() && p.has_parent_path()) return p.parent_path();
  return fs::path(".");
#endif
}
static fs::path findRel(const fs::path& rel) {
  const fs::path dir = exeDir();
  const fs::path candidates[] = {dir / rel, dir / ".." / rel, fs::path(rel)};
  std::error_code ec;
  for (const auto& c : candidates)
    if (fs::exists(c, ec)) return lexicallyNormalPreserveUnc(c);
  return lexicallyNormalPreserveUnc(dir / ".." / rel);
}
// The source tree root: the directory holding fixtures/upstream-1.0/library.json.
static fs::path sourceRoot() { return findRel("fixtures/upstream-1.0/library.json").parent_path().parent_path().parent_path(); }
static fs::path defaultSpikeLib() { return findRel("examples/spike.library.json"); }
static fs::path defaultSpikeDoc() { return findRel("examples/spike.oui"); }

// ───────────────────────────── Capture (no dependency: stored-deflate PNG) ─────────────────────────────

static uint32_t crc32(const unsigned char* p, size_t n, uint32_t c = 0) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; ++i) { uint32_t v = i; for (int k = 0; k < 8; ++k) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1; table[i] = v; }
    init = true;
  }
  c = ~c;
  for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 255] ^ (c >> 8);
  return ~c;
}
static void put32(std::string& s, uint32_t v) { for (int i = 3; i >= 0; --i) s += static_cast<char>((v >> (8 * i)) & 255); }
static void chunk(std::string& out, const char* type, const std::string& data) {
  put32(out, static_cast<uint32_t>(data.size()));
  std::string td = std::string(type, 4) + data;
  out += td;
  put32(out, crc32(reinterpret_cast<const unsigned char*>(td.data()), td.size()));
}
static bool writePng(const std::string& path, const Fl_RGB_Image& img) {
  const int w = img.w(), h = img.h(), d = img.d(), ld = img.ld() ? img.ld() : w * d;
  if (d < 3) return false;
  std::string raw;
  for (int y = 0; y < h; ++y) {
    raw += '\0';
    const unsigned char* row = reinterpret_cast<const unsigned char*>(img.data()[0]) + static_cast<size_t>(y) * ld;
    for (int x = 0; x < w; ++x) raw.append(reinterpret_cast<const char*>(row + x * d), 3);
  }
  std::string z = "\x78\x01";
  for (size_t pos = 0; pos < raw.size() || pos == 0;) {
    size_t n = std::min<size_t>(65535, raw.size() - pos);
    bool last = pos + n >= raw.size();
    z += static_cast<char>(last ? 1 : 0);
    z += static_cast<char>(n & 255); z += static_cast<char>(n >> 8);
    z += static_cast<char>(~n & 255); z += static_cast<char>((~n >> 8) & 255);
    z.append(raw, pos, n);
    pos += n;
    if (last) break;
  }
  uint32_t a = 1, b = 0;
  for (unsigned char c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
  put32(z, (b << 16) | a);
  std::string png = "\x89PNG\r\n\x1a\n", ihdr;
  put32(ihdr, w); put32(ihdr, h); ihdr += std::string("\x08\x02\x00\x00\x00", 5);
  chunk(png, "IHDR", ihdr); chunk(png, "IDAT", z); chunk(png, "IEND", "");
  std::ofstream f(path, std::ios::binary);
  f.write(png.data(), static_cast<std::streamsize>(png.size()));
  return static_cast<bool>(f);
}
static bool capture(Fl_Window& win, const std::string& path) {
  Fl::flush();
  Fl_Image_Surface surf(win.w(), win.h());
  surf.draw(&win);
  Fl_RGB_Image* img = surf.image();
  bool ok = img && writePng(path, *img);
  delete img;
  return ok;
}

static void pump() { for (int i = 0; i < 4; ++i) Fl::wait(0.01); Fl::do_widget_deletion(); }

// ───────────────────────────── Self-test helpers ─────────────────────────────

struct Check {
  int fails = 0, total = 0;
  std::string scope;
  void operator()(bool ok, const std::string& what) {
    ++total;
    if (!ok) ++fails;
    std::printf("%s [%s] %s\n", ok ? "PASS" : "FAIL", scope.c_str(), what.c_str());
  }
  void skip(const std::string& what) { std::printf("SKIP [%s] %s\n", scope.c_str(), what.c_str()); }
};
using Texts = std::vector<std::string>;
static bool has(const Texts& t, const std::string& s) { return std::find(t.begin(), t.end(), s) != t.end(); }
static bool hasAll(const Texts& t, const Texts& want, std::string* missing = nullptr) {
  for (const auto& s : want) if (!has(t, s)) { if (missing) *missing = s; return false; }
  return true;
}
static std::string joined(const Texts& t) { std::string o; for (auto& s : t) o += s + "\x1f"; return o; }

static const char* kClipboardUnavailable = "\x01(xclip unavailable)";
static bool xclipAvailable() {
#if defined(_WIN32)
  return false;  // xclip is an X11 tool; the check is skipped cleanly on Windows
#else
  FILE* p = popen("command -v xclip >/dev/null 2>&1", "r");  // test code only
  if (!p) return false;
  return pclose(p) == 0;
#endif
}
// What an external program sees on the X clipboard, read while this process serves the request.
// Bounded active wait: FLTK (owner of the selection) must pump its events to answer
// xclip; xclip is relaunched until the value is obtained or the bound is reached (~3 s),
// instead of a single read that loses the startup race.
static std::string readSystemClipboard() {
#if defined(_WIN32)
  return kClipboardUnavailable;  // no xclip on Windows: the caller skips the check
#else
  if (!xclipAvailable()) return kClipboardUnavailable;
  pump();
  std::string out;
  for (int attempt = 0; attempt < 3; ++attempt) {  // borne totale ~6 s
    FILE* p = popen("xclip -selection clipboard -t UTF8_STRING -o 2>/dev/null", "r");  // test code only
    if (!p) return kClipboardUnavailable;
    int fd = fileno(p);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    out.clear();
    char buf[256];
    for (int i = 0; i < 200; ++i) {  // <= ~2 s per attempt, FLTK events pumped
      Fl::wait(0.01);
      ssize_t n = read(fd, buf, sizeof buf);
      if (n > 0) out.append(buf, static_cast<size_t>(n));
      else if (n == 0) break;
    }
    int rc = pclose(p);
    if (rc == 0 && !out.empty()) return out;
    Fl::wait(0.05);
  }
  return out;
#endif
}

// Deterministic host tools for --selftest: never the real clock or metrics, so
// 20 consecutive runs give the same visible texts (values match sceneChecks).
static openui::ToolFn fakeHostTools() {
  return [](const std::string& tool, const openui::json&, openui::json& result) {
    if (tool == "system.cpu") { result = {{"percent", 37}}; return true; }
    if (tool == "system.memory") { result = {{"percent", 62}}; return true; }
    if (tool == "system.disk") { result = {{"percent", 81}}; return true; }
    if (tool == "clock.now") {
      result = {{"text", "12:00:00"}, {"date", "2026-01-01"}, {"iso", "2026-01-01T12:00:00"},
                {"hour", 12}, {"minute", 0}, {"second", 0}, {"unixSeconds", 0}};
      return true;
    }
    return false;
  };
}

static std::string inputText(Fl_Widget* w) { return w ? static_cast<Fl_Input*>(w)->value() : ""; }
static int choiceIndex(Fl_Widget* w) { return w ? static_cast<Fl_Choice*>(w)->value() : -2; }
static void click(Fl_Widget* w) { if (w) { static_cast<Fl_Button*>(w)->do_callback(); pump(); } }
// Real event dispatch (what the X server would deliver), not a direct callback.
static void realClick(Fl_Window& win, Fl_Widget* w) {
  if (!w) return;
  Fl::e_x = w->x() + w->w() / 2;
  Fl::e_y = w->y() + w->h() / 2;
  Fl::e_x_root = win.x() + Fl::e_x;
  Fl::e_y_root = win.y() + Fl::e_y;
  Fl::e_state = FL_BUTTON1;
  Fl::e_keysym = FL_Button + 1;
  Fl::handle(FL_PUSH, &win);
  Fl::e_state = 0;
  Fl::handle(FL_RELEASE, &win);
  pump();
}
static void realType(Fl_Window& win, char c) {
  static char text[2];
  text[0] = c; text[1] = 0;
  Fl::e_text = text;
  Fl::e_length = 1;
  Fl::e_keysym = c;
  Fl::e_state = 0;
  Fl::handle(FL_KEYBOARD, &win);
  pump();
}
static void pick(Fl_Widget* w, int i) { if (w) { auto* c = static_cast<Fl_Choice*>(w); c->value(i); c->do_callback(); pump(); } }

// ───────────────────────────── Per-scene self-tests ─────────────────────────────

static void sceneChecks(const std::string& name, Fl_Double_Window& win, openui_fltk::Surface& s, Check& check) {
  using openui_fltk::Surface;
  auto texts = [&] { return s.visibleTexts(); };
  auto row = [&](const char* type, int n, bool sameY, bool sameW, const char* what) {
    bool ok = true;
    Fl_Widget* first = s.findWidget(type, 0);
    for (int i = 1; i < n && ok; ++i) {
      Fl_Widget* w = s.findWidget(type, i);
      ok = first && w && w->x() > s.findWidget(type, i - 1)->x() && (!sameY || w->y() == first->y()) &&
           (!sameW || std::abs(w->w() - first->w()) <= 1);
    }
    check(ok, what);
  };
  // Every scene: a layout without overlap or overflow, at two window sizes.
  check(s.layoutProblems().empty(), "no overlap or overflow at the initial size");
  check(s.contentHeight() > 0, "the document has a measured height");
  const int before = s.rebuilds();
  int ww = win.w(), wh = win.h();
  win.size(300, 170);
  pump();
  check(s.layoutProblems().empty(), "no overlap or overflow in a 300x170 window");
  check(s.contentHeight() + 24 > s.viewportHeight(), "the content scrolls when the window is too small");
  win.size(ww, wh);
  pump();
  check(s.rebuilds() == before, "resizing re-lays out without rebuilding widgets");

  if (name == "01-system-monitor") {
    std::string miss;
    check(hasAll(texts(), {"System monitor", "Online", "CPU %", "37", "Memory %", "62", "Disk %", "81", "Service", "Status",
                           "Uptime (days)", "nginx", "postgres", "redis", "worker", "active", "stopped", "42", "17", "0"}, &miss),
          "texts of header, metrics and table" + (miss.empty() ? "" : " (missing: " + miss + ")"));
    row("Metric", 3, true, true, "the three metrics share one row, same width");
    int b = s.rebuilds();
    s.setBoundValue("$unused", 1);  // no state in this scene: a refresh with a state write must not rebuild
    check(s.rebuilds() == b && has(texts(), "81"), "state write + refresh keeps the widgets (no state in this scene)");
  } else if (name == "02-converter") {
    check(has(texts(), "= 108 USD"), "initial result = 100 x 1.08 USD");
    Fl_Widget* in = s.findWidget("Input");
    Fl_Widget* ch = s.findWidget("Select");
    check(inputText(in) == "100" && choiceIndex(ch) == 0, "bound Input shows $amount, Select shows $currency");
    int b = s.rebuilds();
    s.setBoundString("$amount", "250");
    check(has(texts(), "= 270 USD") && inputText(in) == "250", "setBoundString updates text and Input in place");
    check(s.rebuilds() == b && s.findWidget("Input") == in, "no rebuild, same Input widget");
    in->take_focus();
    static_cast<Fl_Input*>(in)->insert_position(static_cast<Fl_Input*>(in)->size());
    static_cast<Fl_Input*>(in)->insert("0");  // typing: Input -> setState -> refresh
    pump();
    check(inputText(in) == "2500" && has(texts(), "= 2700 USD"), "typing writes the state and updates the result");
    check(Fl::focus() == in && s.rebuilds() == b, "the Input keeps focus; nothing rebuilt");
    realType(win, '0');  // a real FL_KEYBOARD event into the focused Input
    check(inputText(in) == "25000" && has(texts(), "= 27000 USD") && Fl::focus() == in, "a keyboard event types into the focused Input and updates the result");
    static_cast<Fl_Input*>(in)->value("2500"); s.setBoundString("$amount", "2500");
    pick(ch, 1);
    check(has(texts(), "= 2125 GBP") && s.rebuilds() == b, "choosing GBP updates the result in place");
    std::string last;
    auto def = s.hooks().copyToClipboard;
    s.hooks().copyToClipboard = [&](const std::string& t) { last = t; def(t); };
    click(s.findWidget("Button"));
    check(last == "2125 GBP", "@CopyToClipboard receives the current result");
    // xclip only talks to X11: under Wayland (chosen by FLTK when WAYLAND_DISPLAY is set,
    // even with DISPLAY on Xvfb) the X selection is empty by construction — clean skip.
    if (!xclipAvailable()) {
      check.skip("system clipboard check skipped: xclip absent");
    } else if (openui_fltk::displayBackend() != openui_fltk::Backend::X11) {
      check.skip("system clipboard check skipped: backend is not X11 (xclip reads the X selection)");
    } else {
      std::string sys = readSystemClipboard();
      if (sys == kClipboardUnavailable) check.skip("system clipboard check skipped: xclip absent");
      else check(sys == "2125 GBP", "the system clipboard holds it (read by xclip: '" + sys + "')");
    }
  } else if (name == "03-feedback-form") {
    check(hasAll(texts(), {"Your feedback matters", "Send", "All fields are optional"}), "initial texts, no confirmation yet");
    Fl_Widget* name_ = s.findWidget("Input", 0);
    Fl_Widget* ch = s.findWidget("Select");
    check(choiceIndex(ch) == 0, "Select shows $kind = idea");
    int b = s.rebuilds();
    static_cast<Fl_Input*>(name_)->value("Ada");
    s.setBoundString("$kind", "thanks");
    check(choiceIndex(ch) == 2 && s.rebuilds() == b, "setBoundString moves the Select in place");
    check(inputText(name_) == "Ada", "an unbound Input keeps what the user typed across refreshes");
    Fl_Widget* msg = s.findWidget("Input", 3);
    check(msg == nullptr, "the form has exactly three Inputs");
    Fl_Widget* email = s.findWidget("Input", 1);
    email->take_focus();
    click(s.findWidget("Button"));
    check(has(texts(), "Thanks, it is sent") && !has(texts(), "All fields are optional"), "@Set($sent, true) swaps the status");
    check(s.rebuilds() == b + 1, "only the changed subtree was rebuilt (one structural change)");
    check(s.findWidget("Input", 0) == name_ && s.findWidget("Input", 1) == email && inputText(name_) == "Ada",
          "the form's Inputs are the same widgets, text intact");
  } else if (name == "04-task-board") {
    std::string miss;
    check(hasAll(texts(), {"Week 51", "Total", "4", "Done", "2", "Days left", "5", "Task", "Owner", "Status",
                           "Parser", "FLTK rendering", "Demo mode", "Video", "Ludovic", "done", "in progress", "to do", "3"}, &miss),
          "texts: summary metrics computed by @Count/@Filter/@Sum and the table" + (miss.empty() ? "" : " (missing: " + miss + ")"));
    row("Metric", 3, true, true, "the three summary metrics share one row");
    Fl_Widget* tb = s.findWidget("Table");
    check(tb && tb->h() > 4 * 20 && tb->w() > 200, "the table has a real height for 4 rows + header");
    int b = s.rebuilds();
    s.setBoundValue("$unused", 1);
    check(s.rebuilds() == b, "state write + refresh keeps the widgets (no state in this scene)");
  } else if (name == "05-release-cards") {
    check(hasAll(texts(), {"Releases", "v0.3", "stable", "Full component rendering", "v0.4", "beta", "v0.2", "withdrawn", "First prototype"}),
          "texts of the three cards");
    row("Button", 3, false, true, "the three buttons are side by side, same width");
    Fl_Widget* b0 = s.findWidget("Button", 0);
    Fl_Widget* c0 = s.findWidget("Card", 0);
    Fl_Widget* c1 = s.findWidget("Card", 1);
    Fl_Widget* c2 = s.findWidget("Card", 2);
    check(c0 && c1 && c2 && c0->h() == c1->h() && c1->h() == c2->h() && std::abs(c0->w() - c1->w()) <= 1, "the cards share the width and the row height");
    check(b0 && c0 && b0->w() < c0->w(), "a Button hugs its label instead of filling the card");
    std::vector<std::string> got;
    s.hooks().copyToClipboard = [&](const std::string& t) { got.push_back(t); };
    for (int i = 0; i < 3; ++i) click(s.findWidget("Button", i));
    check(got == std::vector<std::string>({"v0.3", "v0.4", "v0.2"}), "each button copies its own version number");
    got.clear();
    realClick(win, s.findWidget("Button", 1));
    check(got == std::vector<std::string>({"v0.4"}), "a real mouse press and release on the 2nd button copies v0.4");
    int b = s.rebuilds();
    s.setBoundValue("$unused", 1);
    check(s.rebuilds() == b, "state write + refresh keeps the widgets (no state in this scene)");
  } else if (name == "06-showcase") {
    check(hasAll(texts(), {"Every component", "TEXT, TAGS, METRICS, FORM, TABLE", "gray", "green", "red", "Metric", "128",
                           "Card", "Card content", "Validate", "Cancel", "Key", "Value", "alpha", "beta", "1", "2"}),
          "texts of every component, @Upper applied");
    row("Tag", 3, true, false, "the three tags are in one row");
    Fl_Widget* ch = s.findWidget("Select");
    check(choiceIndex(ch) == 1, "Select shows $choice = b");
    int b = s.rebuilds();
    click(s.findWidget("Button", 0));
    check(choiceIndex(ch) == 0 && s.rebuilds() == b, "Validate: @Set($choice, \"a\") moves the Select in place");
    click(s.findWidget("Button", 1));
    check(choiceIndex(ch) == 1 && s.rebuilds() == b, "Cancel: back to b, in place");
    s.setBoundString("$choice", "a");
    check(choiceIndex(ch) == 0 && s.rebuilds() == b, "setBoundString moves the Select in place");
    // Scrolling: in a short window the page scrolls and the widgets follow.
    win.size(ww, 200);
    pump();
    auto* sc = static_cast<Fl_Scroll*>(win.child(0));
    Fl_Widget* btn = s.findWidget("Button", 0);
    int y0 = btn->y();
    sc->scroll_to(0, 60);
    pump();
    check(sc->yposition() == 60 && btn->y() == y0 - 60, "scrolling moves the widgets (yposition 60)");
    win.size(ww, wh);
    pump();
    check(s.layoutProblems().empty(), "layout is consistent after growing the window back");
  } else if (name == "07-support-ticket") {
    // Authored by us (default library): a form with rules, option cards, chips and a numbered list.
    check(hasAll(texts(), {"Contact support", "Before you start", "E-mail", "Subject", "Priority", "Low", "Normal", "Urgent",
                           "Affected areas", "Interface", "Data", "Sign-in", "Details", "Send ticket", "Clear", "What happens next",
                           "Triage", "Reply", "Follow-up"}),
          "texts of the header, the callout, every field, the option cards, the chips and the list");
    std::vector<openui::json> events;
    s.hooks().hostEvent = [&](const openui::json& e) { events.push_back(e); };
    Fl_Widget* email = s.findWidget("Input", 0);
    Fl_Widget* subject = s.findWidget("Input", 1);
    Fl_Widget* details = s.findWidget("TextArea");
    check(email && subject && details, "two Inputs and a TextArea are drawn");
    click(s.findWidget("Button", 0));
    check(events.empty() && s.lastActionError().find("validation-failed") != std::string::npos,
          "Send ticket with empty required fields is refused by the rules (" + s.lastActionError() + ")");
    s.setBoundString("$email", "not-an-address");
    static_cast<Fl_Input*>(subject)->value("Too short");
    static_cast<Fl_Input*>(subject)->do_callback();
    static_cast<Fl_Input*>(details)->value("Short");
    static_cast<Fl_Input*>(details)->do_callback();
    pump();
    click(s.findWidget("Button", 0));
    check(events.empty(), "an invalid e-mail and a too short text are still refused");
    s.setBoundString("$email", "ada@example.org");
    static_cast<Fl_Input*>(subject)->value("The window does not open");
    static_cast<Fl_Input*>(subject)->do_callback();
    static_cast<Fl_Input*>(details)->value("Start the demo, press Replay twice, the window stays blank.");
    static_cast<Fl_Input*>(details)->do_callback();
    pump();
    click(s.findWidget("Button", 0));
    check(events.size() == 1 && events[0].value("formName", "") == "ticket",
          "valid values pass the rules: the ticket form event is emitted");
    click(s.findWidget("Button", 1));
    check(s.sessionState().value("$email", "?") == "" && inputText(email).empty(), "Clear resets the bound e-mail");
  } else if (name == "08-launch-plan") {
    check(hasAll(texts(), {"Launch plan", "Version 1.0, four weeks", "Feature freeze in 5 days", "Timeline", "Week 1: freeze",
                           "Week 2: beta", "Week 3: docs", "Week 4: launch", "engine", "renderer", "docs", "video", "tests",
                           "Top risks", "Choose the rollout", "Everyone", "Staged", "Beta only", "Confirm"}),
          "texts of the callout, the four steps, the tags, the first slide and the option cards");
    check(s.findWidget("Carousel") != nullptr, "the carousel is drawn");
    check(s.findWidget("Button", 0) != nullptr, "the Confirm button is drawn");
  } else if (name == "09-task-board") {
    check(hasAll(texts(), {"Week 51", "Tasks", "8", "Done", "4", "Days left", "6", "Parser", "Streaming demo", "Release", "Ada",
                           "Grace", "Linus", "done", "in progress", "to do"}),
          "texts: the three figures are computed by @Count, @Filter and @Sum, then the eight-row table");
    Fl_Widget* tb = s.findWidget("Table");
    check(tb && tb->h() > 8 * 20, "the table has a real height for 8 rows + header");
  }
}

// Streaming: the document fed in small chunks with refresh(false) must always give a valid layout,
// and the final result must equal the one-shot rendering.
static void streamingCheck(const openui::Library& lib, const std::string& text, const Texts& oneShot, int W, int H, Check& check) {
  openui::Stream stream(lib);
  Fl_Double_Window win(W, H, "stream");
  openui_fltk::Surface s(&win, stream);
  s.useLibrary(lib);
  s.setQueryTools(fakeHostTools());  // selftest only: deterministic tools
  win.end();
  win.show();
  size_t problems = 0, steps = 0;
  const size_t step = 7;
  for (size_t i = 0; i < text.size(); i += step) {
    s.feed(std::string_view(text).substr(i, step));
    s.refresh(false);
    auto pr = s.layoutProblems();
    if (!pr.empty() && problems == 0) std::printf("INFO first layout problem at chunk %zu: %s\n", steps, pr[0].c_str());
    problems += pr.size();
    ++steps;
    if (steps % 8 == 0) pump();
  }
  s.refresh(true);
  pump();
  check(problems == 0, "streaming: valid layout after each of " + std::to_string(steps) + " chunks");
  check(joined(s.visibleTexts()) == joined(oneShot), "streaming: final rendering equals the one-shot rendering");
  std::printf("INFO [%s] streaming: %d structural updates for %zu chunks\n", check.scope.c_str(), s.rebuilds(), steps);
}

// ───────────────────────────── Surface action checks (delegation to openui::Session) ─────────────────────────────
// The audit cases of docs/spec-coverage.md, rank 3, exercised through real FLTK button clicks:
// sequential @Set, @Run of a mutation, blocking form validation, and the host events of
// @ToAssistant, a custom action, @OpenUrl and a button without action.

struct ActionDoc {
  std::unique_ptr<openui::Stream> stream;
  std::unique_ptr<Fl_Double_Window> win;
  std::unique_ptr<openui_fltk::Surface> s;
  std::vector<openui::json> events;
  std::vector<std::string> copied, urls;
  int mutationCalls = 0;

  ActionDoc(const openui::Library& lib, const std::string& program) {
    stream = std::make_unique<openui::Stream>(lib);
    win = std::make_unique<Fl_Double_Window>(640, 480, "action-checks");
    win->end();
    s = std::make_unique<openui_fltk::Surface>(win.get(), *stream);
    s->useLibrary(lib);
    s->setQueryTools([this](const std::string& tool, const openui::json&, openui::json& result) {
      if (tool == "createTicket") {
        ++mutationCalls;
        result = {{"id", 7}};
        return true;
      }
      return false;
    });
    s->hooks().hostEvent = [this](const openui::json& e) { events.push_back(e); };
    s->hooks().copyToClipboard = [this](const std::string& t) { copied.push_back(t); };
    s->hooks().openUrl = [this](const std::string& u) {
      urls.push_back(u);
      return true;
    };
    win->show();
    pump();
    s->feed(program);  // through the surface, so Session sees the original program
    s->refresh(true);
    pump();
  }
  void press(int button) {
    click(s->findWidget("Button", button));
    pump();
  }
  bool hasText(const std::string& t) const { return has(s->visibleTexts(), t); }
};

static void actionChecks(const openui::Library& lib, Check& check) {
  check.scope = "Surface actions (Session)";
  {
    ActionDoc d(lib, "$n = 1\n$m = 0\nroot = Stack([btn, lab])\n"
                     "btn = Button(\"Bump\", Action([@Set($n, $n + 1), @Set($m, $n)]))\n"
                     "lab = Text(\"m=\" + $m)\n");
    d.press(0);
    openui::json st = d.s->sessionState();
    check(st.value("$n", -1) == 2 && st.value("$m", -1) == 2,
          "sequential @Set: Action([@Set($n,$n+1),@Set($m,$n)]) with $n=1 gives $m=2 (Session state)");
    check(d.hasText("m=2"), "sequential @Set: the rendered text follows ($m=2)");
  }
  {
    ActionDoc d(lib, "$title = \"Bug\"\nroot = Stack([btn, lab])\n"
                     "newTicket = Mutation(\"createTicket\", {title: $title})\n"
                     "btn = Button(\"Create\", Action([@Run(newTicket), @ToAssistant(\"Created\")]))\n"
                     "lab = Text(newTicket.status)\n");
    d.press(0);
    check(d.mutationCalls == 1, "@Run runs the mutation tool once");
    check(d.events.size() == 1 && d.events[0].value("humanFriendlyMessage", "") == "Created",
          "@Run of a mutation: the following @ToAssistant event is emitted");
    check(d.hasText("success"), "@Run of a mutation: the rendered status becomes success");
  }
  {
    ActionDoc d(lib, "$name = \"\"\nroot = Stack([f])\n"
                     "f = Form(\"signup\", [field, btn])\n"
                     "field = Input(\"name\", \"Your name\", $name, {required: true})\n"
                     "btn = Button(\"Send\", Action([@ToAssistant(\"Sent\")]))\n");
    d.press(0);
    check(d.events.empty(), "invalid form: no event is emitted");
    check(d.s->lastActionError().find("validation-failed") != std::string::npos,
          "invalid form: the error is shown (lastActionError: " + d.s->lastActionError() + ")");
    check(d.s->sessionState().value("$name", "?") == "", "invalid form: the state is unchanged");
    d.s->setBoundString("$name", "Ada");
    pump();
    d.press(0);
    bool formOk = d.events.size() == 1 && d.events[0].value("formName", "") == "signup" &&
                  d.events[0]["formState"].value("signup", openui::json::object())
                          .value("name", openui::json::object())
                          .value("value", "") == "Ada";
    check(formOk, "valid form: the event carries formName and formState (typed and initial fields)");
  }
  {
    ActionDoc d(lib, "root = Stack([a, b, c, e])\n"
                     "a = Button(\"Ask\", @ToAssistant(\"Hello assistant\"))\n"
                     "b = Button(\"Hello\")\n"
                     "c = Button(\"Copy\", @CopyToClipboard(\"v1\"))\n"
                     "e = Button(\"Docs\", @OpenUrl(\"https://example.org/docs\"))\n");
    d.press(0);
    check(d.events.size() == 1 && d.events[0].value("type", "") == "continue_conversation" &&
              d.events[0].value("humanFriendlyMessage", "") == "Hello assistant",
          "@ToAssistant emits a continue_conversation host event");
    d.press(1);
    check(d.events.size() == 2 && d.events[1].value("humanFriendlyMessage", "") == "Hello",
          "a button without action sends its label to the assistant (Session default)");
    d.press(2);
    check(d.copied == std::vector<std::string>({"v1"}) && d.events.size() == 2,
          "a custom action (@CopyToClipboard) runs the renderer clipboard hook, with no host event");
    d.press(3);
    check(d.urls == std::vector<std::string>({"https://example.org/docs"}) && d.events.size() == 2,
          "@OpenUrl runs the renderer URL hook, with no host event");
  }
}

// A required prop with a schema default is satisfied by that default (core, upstream library).
static void defaultPropCheck(Check& check) {
  check.scope = "core defaults";
  auto spec = openui::json::parse(slurp(sourceRoot() / "libraries" / "openui-default.library.json"));
  auto lib = openui::Library::fromJson(spec);
  openui_fltk::bindSignatureProps(lib, spec);
  auto r = openui::parse(lib, "root = Stack([Form(\"f\", Buttons([Button(\"Go\")]))])");
  bool missing = false;
  for (const auto& e : r.errors)
    if (e.code == "missing-required") missing = true;
  check(!missing && r.hasRoot, "a defaulted required prop (Form.fields) reports no missing-required");
}

// ───────────────────────────── Modes ─────────────────────────────

struct Opts {
  std::string doc, lib, scene, shot, shotDir;
  bool selftest = false;
  int W = 0, H = 0;
};

static int runScene(const fs::path& dir, const Opts& o, const openui::Library& lib, bool interactive) {
  const std::string name = dir.filename().string();
  const std::string text = slurp(dir / "stream.oui");
  openui::Stream stream(lib);
  const int W = o.W ? o.W : 720, H = o.H ? o.H : 600;
  Fl_Double_Window win(W, H);
  win.copy_label(("OpenSurface — " + name).c_str());  // FLTK keeps the pointer: it must not be a temporary
  win.size_range(240, 140);
  openui_fltk::Surface surface(&win, stream);
  surface.useLibrary(lib);
  if (o.selftest) surface.setQueryTools(fakeHostTools());  // deterministic; interactive keeps real tools
  surface.feed(text);  // through the surface: clicks can be executed by openui::Session
  win.end();
  surface.refresh(true);
  win.show();
  pump();
  int fails = 0;
  if (!o.shot.empty() || !o.shotDir.empty()) {
    std::string path = !o.shot.empty() ? o.shot : (fs::path(o.shotDir) / (name + ".png")).string();
    bool ok = capture(win, path);
    std::printf("%s capture %s\n", ok ? "OK  " : "FAIL", path.c_str());
    if (!ok) ++fails;
  }
  if (o.selftest) {
    Check check;
    check.scope = name;
    Texts oneShot = surface.visibleTexts();
    sceneChecks(name, win, surface, check);
    streamingCheck(lib, text, oneShot, W, H, check);
    std::printf("%s: %d checks, %d failed\n", name.c_str(), check.total, check.fails);
    fails += check.fails;
  }
  if (interactive && !o.selftest && o.shot.empty() && o.shotDir.empty()) return Fl::run();
  return fails ? 1 : 0;
}

int main(int argc, char** argv) {
  Opts o;
  o.lib = defaultSpikeLib().string();  // resolved relative to the exe, --lib forces
  bool libGiven = false;
  for (int i = 1; i < argc; ++i) {
    auto next = [&]() -> const char* { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", argv[i]); std::exit(2); } return argv[++i]; };
    if (!std::strcmp(argv[i], "--selftest")) o.selftest = true;
    else if (!std::strcmp(argv[i], "--shot")) o.shot = next();
    else if (!std::strcmp(argv[i], "--shot-dir")) o.shotDir = next();
    else if (!std::strcmp(argv[i], "--lib")) { o.lib = next(); libGiven = true; }
    else if (!std::strcmp(argv[i], "--scene")) o.scene = next();
    else if (!std::strcmp(argv[i], "--size")) { if (std::sscanf(next(), "%dx%d", &o.W, &o.H) != 2) { std::fprintf(stderr, "--size WxH\n"); return 2; } }
    else o.doc = argv[i];
  }
  Fl::scheme("gtk+");

  if (!o.scene.empty()) {
    if (!libGiven) o.lib = (sourceRoot() / "fixtures" / "upstream-1.0" / "library.json").string();
    auto lib = makeLibrary(o.lib);
    fs::path p = o.scene;
    std::vector<fs::path> dirs;
    if (fs::exists(p / "stream.oui")) dirs.push_back(p);
    else if (fs::is_directory(p)) {
      for (auto& e : fs::directory_iterator(p)) if (fs::exists(e.path() / "stream.oui")) dirs.push_back(e.path());
      std::sort(dirs.begin(), dirs.end());
    }
    if (dirs.empty()) { std::fprintf(stderr, "no stream.oui in %s\n", o.scene.c_str()); return 2; }
    if (dirs.size() > 1 && !o.selftest && o.shotDir.empty()) { std::fprintf(stderr, "several scenes: use --selftest or --shot-dir\n"); return 2; }
    if (dirs.size() > 1 && !o.shot.empty()) { std::fprintf(stderr, "several scenes: use --shot-dir\n"); return 2; }
    int fails = 0;
    for (auto& d : dirs) fails += runScene(d, o, lib, dirs.size() == 1) ? 1 : 0;
    if (o.selftest) {
      Check ac;
      auto fixturesLib = makeLibrary((sourceRoot() / "fixtures" / "upstream-1.0" / "library.json").string());
      actionChecks(fixturesLib, ac);
      defaultPropCheck(ac);
      std::printf("Surface action checks: %d checks, %d failed\n", ac.total, ac.fails);
      if (ac.fails) ++fails;
      std::printf("%zu scene(s), %d with failures\n", dirs.size(), fails);
    }
    return fails ? 1 : 0;
  }

  // The original spike document (Slider + Button).
  const std::string doc = o.doc.empty() ? defaultSpikeDoc().string() : o.doc;
  auto library = makeLibrary(o.lib);
  openui::Stream stream(library);
  const std::string spikeText = slurp(doc);

  Fl_Double_Window win(o.W ? o.W : 440, o.H ? o.H : 280, "OpenSurface — spike");
  win.size_range(240, 140);
  openui_fltk::Surface surface(&win, stream);
  surface.useLibrary(library);
  surface.feed(spikeText);  // through the surface: clicks can be executed by openui::Session
  win.end();
  surface.refresh(true);
  win.show();
  pump();

  if (!o.shot.empty() && !capture(win, o.shot)) std::fprintf(stderr, "screenshot failed\n");
  if (o.selftest) {
    int fails = 0;
    auto check = [&](bool ok, const char* what) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++fails; };
    auto has_ = [&](const std::string& t) { return has(surface.visibleTexts(), t); };
    check(has_("Volume: 40%"), "initial render shows the default state");
    int before = surface.rebuilds();
    surface.setBoundValue("$volume", 73);
    check(has_("Volume: 73%"), "changing the bound state updates the text");
    check(surface.rebuilds() == before, "update happens in place (no widget rebuild)");
    surface.setBoundValue("$volume", 5);
    check(has_("Volume: 5%"), "second change also applies");
    click(surface.findWidget("Button"));
    check(surface.layoutProblems().empty(), "no overlap or overflow");
    Check ac;
    auto fixturesLib = makeLibrary((sourceRoot() / "fixtures" / "upstream-1.0" / "library.json").string());
    actionChecks(fixturesLib, ac);
    defaultPropCheck(ac);
    std::printf("Surface action checks: %d checks, %d failed\n", ac.total, ac.fails);
    fails += ac.fails;
    return fails ? 1 : 0;
  }
  return Fl::run();
}
