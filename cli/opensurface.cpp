// opensurface — OpenSurface demo (replay) binary.
//
//   opensurface demo [scene] [--seed N] [--chunk MIN:MAX] [--speed x0.25..x8]
//                    [--scenes DIR] [--playlist FILE | --no-playlist] [--lib FILE]
//   opensurface demo --selftest [--seed N] [--chunk MIN:MAX] [scene]
//   opensurface demo --selftest-core [--seed N] [--chunk MIN:MAX] [scene]
//
// The demo replays the scenes of scenes/playlist.json (or, without a playlist, every
// scenes/*/stream.oui) chunk by chunk through
// openui::Stream::feed + openui_fltk::Surface::refresh(false), finalised by
// refresh(true) (which calls Stream::end()). pin/run/list/unpin and --live
// dispatch to cli/pin.*, cli/owidget.* and cli/live.*. No shell, no script
// execution from any widget; network only in --live (curl subprocess).
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Browser.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Window.H>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "client.hpp"
#include "config.hpp"
#include "conversation.hpp"
#include "demo_playlist.hpp"
#include "doctor.hpp"
#include "floatwin.hpp"
#include "help.hpp"
#include "library.hpp"
#include "live.hpp"
#include "openui_fltk.hpp"
#include "pin.hpp"
#include "session.hpp"
#include "setup.hpp"
#include "stream_echo.hpp"
#include "term.hpp"
#include "theme.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace fs = std::filesystem;

// No compiled absolute path: scenes/ and the libraries are resolved at run time
// relative to the executable (see resolveDefaultScenes/resolveDefaultLibrary),
// sauf --scenes/--library explicites.

namespace {

std::string slurp(const fs::path& p, bool* ok = nullptr) {
  std::ifstream f(p, std::ios::binary);
  if (ok) *ok = static_cast<bool>(f);
  if (!f) return {};
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

std::string trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return {};
  size_t e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

const char* g_argv0 = "opensurface";

#if defined(_WIN32)
std::string wideToUtf8(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string o(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), o.data(), n, nullptr, nullptr);
  return o;
}
fs::path utf8ToPath(const std::string& s) {
  return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()),
                                reinterpret_cast<const char8_t*>(s.data() + s.size())));
}
#else
[[maybe_unused]] fs::path utf8ToPath(const std::string& s) { return fs::path(s); }
#endif

fs::path exePath() {
#if defined(_WIN32)
  std::wstring buf(32768, L'\0');
  DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
  if (n > 0 && n < buf.size()) return utf8ToPath(wideToUtf8(std::wstring(buf.data(), n)));
  return utf8ToPath(g_argv0);
#else
  std::error_code ec;
  fs::path p = fs::read_symlink("/proc/self/exe", ec);
  if (!ec && !p.empty()) return p;
  return fs::path(g_argv0);
#endif
}

fs::path exeDir() {
  fs::path p = exePath();
  return p.has_parent_path() ? p.parent_path() : fs::path(".");
}

// Windows UNC paths (\\server\share\..., e.g. \\wsl.localhost\...): the libstdc++
// of mingw does not recognise the \\ prefix as a root and lexically_normal() loses it
// (\\srv\share\x\..\y becomes \srv\share\y, verified under Wine). The rest of the
// path is normalised and the \\ prefix reattached by hand; \\?\UNC\ is brought back to \\.
fs::path lexicallyNormalPreserveUnc(const fs::path& in) {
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

// Order: the exe directory, then ../share/opensurface, then the repository directory
// (parent of the exe when it lives in build/, or the exe itself at the root).
std::string resolveDefaultScenes() {
  const fs::path dir = exeDir();
  const fs::path candidates[] = {dir / "scenes", dir / ".." / "share" / "opensurface" / "scenes",
                                 dir / ".." / "scenes", fs::path("scenes")};
  std::error_code ec;
  for (const auto& c : candidates)
    if (fs::is_directory(c, ec)) return lexicallyNormalPreserveUnc(c).string();
  return lexicallyNormalPreserveUnc(dir / "scenes").string();
}

// The default library: the upstream openuiLibrary.
std::string resolveDefaultLibrary() {
  const fs::path dir = exeDir();
  const char* name = "openui-default.library.json";
  const fs::path candidates[] = {dir / name,
                                 dir / ".." / "share" / "opensurface" / name,
                                 dir / ".." / "libraries" / name,
                                 dir / "libraries" / name,
                                 fs::path("libraries") / name};
  std::error_code ec;
  for (const auto& c : candidates)
    if (fs::is_regular_file(c, ec)) return lexicallyNormalPreserveUnc(c).string();
  return lexicallyNormalPreserveUnc(dir / name).string();
}

// The library of scenes/ and of the conformance fixtures.
std::string resolveFixturesLibrary() {
  const fs::path dir = exeDir();
  const fs::path candidates[] = {dir / "library.json",
                                 dir / ".." / "share" / "opensurface" / "library.json",
                                 dir / ".." / "fixtures" / "upstream-1.0" / "library.json",
                                 dir / "fixtures" / "upstream-1.0" / "library.json",
                                 fs::path("fixtures") / "upstream-1.0" / "library.json"};
  std::error_code ec;
  for (const auto& c : candidates)
    if (fs::is_regular_file(c, ec)) return lexicallyNormalPreserveUnc(c).string();
  return lexicallyNormalPreserveUnc(dir / "library.json").string();
}

struct Scene {
  std::string name;   // directory name: what the command line accepts
  std::string title;  // label of the scene list (the playlist title, else the name)
  std::string prompt;
  std::string source;
  fs::path dir;
  opensurface_demo::Origin origin = opensurface_demo::Origin::None;
  bool featured = false;
};

bool readScene(const fs::path& dir, Scene& out) {
  bool okP = false, okS = false;
  std::string prompt = slurp(dir / "prompt.txt", &okP);
  std::string source = slurp(dir / "stream.oui", &okS);
  if (!okP || !okS) return false;  // not a scene directory
  out = Scene{dir.filename().string(), dir.filename().string(), trim(prompt), source, dir};
  return true;
}

std::vector<Scene> discoverScenes(const fs::path& root, std::string& err) {
  std::vector<Scene> out;
  std::error_code ec;
  if (!fs::is_directory(root, ec)) {
    err = "scenes directory not found: " + root.string();
    return out;
  }
  std::vector<fs::path> dirs;
  for (const auto& e : fs::directory_iterator(root, ec))
    if (e.is_directory()) dirs.push_back(e.path());
  std::sort(dirs.begin(), dirs.end());
  for (const auto& d : dirs) {
    Scene scene;
    if (readScene(d, scene)) out.push_back(std::move(scene));
  }
  if (out.empty()) err = "no scene (prompt.txt + stream.oui) in: " + root.string();
  return out;
}

// The scenes of a playlist file, in its order. Empty with `err` when the file or one of its scenes
// cannot be read.
std::vector<Scene> scenesFromPlaylist(const fs::path& file, std::string& err) {
  std::vector<Scene> out;
  opensurface_demo::Playlist list;
  if (!opensurface_demo::loadPlaylist(file, list, err)) return out;
  for (const auto& entry : list.entries) {
    Scene scene;
    if (!readScene(entry.dir, scene)) {
      err = "playlist " + file.string() + ": no scene (prompt.txt + stream.oui) in " + entry.dir.string();
      return {};
    }
    if (!entry.title.empty()) scene.title = entry.title;
    scene.origin = entry.origin;
    scene.featured = entry.featured;
    out.push_back(std::move(scene));
  }
  return out;
}

int findScene(const std::vector<Scene>& scenes, const std::string& arg) {
  if (arg.empty()) return 0;
  bool digits = !arg.empty() && std::all_of(arg.begin(), arg.end(), [](unsigned char c) { return std::isdigit(c); });
  if (digits) {
    int n = std::atoi(arg.c_str());
    if (n >= 1 && n <= static_cast<int>(scenes.size())) return n - 1;
    return -1;
  }
  for (size_t i = 0; i < scenes.size(); ++i)
    if (scenes[i].name == arg) return static_cast<int>(i);
  // A unique prefix of the folder name ("05-sys") or of its name without the number ("system").
  auto withoutNumber = [](const std::string& name) {
    const size_t dash = name.find('-');
    const bool numbered = dash != std::string::npos && dash > 0 &&
                          std::all_of(name.begin(), name.begin() + static_cast<std::ptrdiff_t>(dash),
                                      [](unsigned char c) { return std::isdigit(c); });
    return numbered ? name.substr(dash + 1) : name;
  };
  int found = -1;
  for (size_t i = 0; i < scenes.size(); ++i) {
    if (scenes[i].name.rfind(arg, 0) == 0 || withoutNumber(scenes[i].name).rfind(arg, 0) == 0) {
      if (found != -1) return -1;
      found = static_cast<int>(i);
    }
  }
  return found;
}

opensurface_cli::Libraries librariesFor(const std::string& overridePath) {
  return opensurface_cli::Libraries(resolveDefaultLibrary(), resolveFixturesLibrary(), overridePath);
}

// Loads the library of a program, or exits with the message (nothing can be shown without it).
opensurface_cli::HostLibraryPtr libraryForProgram(opensurface_cli::Libraries& libraries, const std::string& source) {
  std::string err;
  auto library = libraries.forProgram(source, "", /*legacyWidget=*/false, err);
  if (!library) {
    std::fprintf(stderr, "opensurface: %s\n", err.c_str());
    std::exit(2);
  }
  return library;
}

void setEnvVar(const char* name, const std::string& value) {
#if defined(_WIN32)
  _putenv_s(name, value.c_str());
#else
  ::setenv(name, value.c_str(), 1);
#endif
}

bool parseScale(const std::string& s, double& out) {
  try {
    size_t used = 0;
    out = std::stod(s, &used);
    if (used != s.size()) return false;
  } catch (...) {
    return false;
  }
  return out > 0 && out <= 8;
}

struct Options {
  std::string scenesDir;     // empty => resolved relative to the exe (--scenes forces)
  std::string libraryPath;   // --library (or --lib); empty => chosen from each scene
  std::string playlistPath;  // --playlist FILE; empty => <scenes dir>/playlist.json when it exists
  bool noPlaylist = false;   // --no-playlist: every scene directory, in name order
  std::string sceneArg;
  unsigned seed = 1;
  int chunkMin = opensurface_demo::kDefaultChunkMin;
  int chunkMax = opensurface_demo::kDefaultChunkMax;
  double speed = 1.0;  // one of opensurface_demo::kSpeeds
  double scale = 0;    // <= 0 : auto / OPENSURFACE_SCALE
  bool stream = false;  // --stream: write the replayed source text to stderr as it streams
  bool selftest = false;
  bool selftestCoreOnly = false;
  bool deterministicTools = false;  // fake host tools (self-test windows only)
};

// The scenes to play: the playlist when there is one, else every scene directory. A playlist that
// is only the default one (not asked for with --playlist) and cannot be used, for example because a
// release carries scenes/ without the directories it points to, is reported and replaced by the
// directory listing instead of stopping the demo.
std::vector<Scene> loadScenes(const Options& opt, std::string& err) {
  err.clear();
  if (!opt.noPlaylist) {
    const bool explicitList = !opt.playlistPath.empty();
    const fs::path file = explicitList ? fs::path(opt.playlistPath) : fs::path(opt.scenesDir) / "playlist.json";
    std::error_code ec;
    if (explicitList || fs::is_regular_file(file, ec)) {
      auto scenes = scenesFromPlaylist(file, err);
      if (!scenes.empty() || explicitList) return scenes;
      std::fprintf(stderr, "opensurface: %s\nopensurface: playing every scene directory of %s instead\n", err.c_str(),
                   opt.scenesDir.c_str());
      err.clear();
    }
  }
  return discoverScenes(opt.scenesDir, err);
}

// A wrong command line: the help goes to stderr with exit code 2.
int usage() {
  opensurface_cli::printHelp(std::cerr, opensurface_cli::term::styleOf(stderr), opensurface_cli::term::columnsOf(stderr));
  return 2;
}

// Asked-for help: stdout, exit code 0. `command` empty => the general page. False when the
// command line does not ask for help.
bool helpRequested(int argc, char** argv, std::string& command) {
  auto isHelp = [](const char* a) { return std::strcmp(a, "--help") == 0 || std::strcmp(a, "-h") == 0; };
  if (argc < 2) return false;
  if (isHelp(argv[1])) return true;
  const bool anyHelp = std::any_of(argv + 2, argv + argc, isHelp);
  if (!anyHelp) return false;
  command = argv[1];
  if (command != "--live" && opensurface_cli::hasHelpPage(command)) return true;
  command = "--live";
  return std::any_of(argv + 1, argv + argc, [](const char* a) { return std::strcmp(a, "--live") == 0; });
}

bool parseChunk(const std::string& s, int& mn, int& mx) {
  size_t colon = s.find(':');
  try {
    if (colon == std::string::npos) {
      mn = mx = std::stoi(s);
    } else {
      mn = std::stoi(s.substr(0, colon));
      mx = std::stoi(s.substr(colon + 1));
    }
  } catch (...) {
    return false;
  }
  return mn >= 1 && mx >= mn;
}

// Feeds `source` to `stream` in reproducible random chunks, calling
// `onChunk` after every feed. Returns the number of chunks fed.
template <typename F>
int feedChunked(openui::Stream& stream, const std::string& source, const Options& opt, F&& onChunk) {
  std::mt19937 rng(opt.seed);
  std::uniform_int_distribution<int> dist(opt.chunkMin, opt.chunkMax);
  size_t pos = 0;
  int chunks = 0;
  while (pos < source.size()) {
    size_t n = std::min<size_t>(static_cast<size_t>(dist(rng)), source.size() - pos);
    stream.feed(std::string_view(source).substr(pos, n));
    pos += n;
    ++chunks;
    onChunk(pos, chunks);
  }
  return chunks;
}

// ───────────────────────── Self-test ─────────────────────────

// Core level: chunked feed + end() must equal the one-shot parse, canonically.
bool coreReplayEqualsBatch(const openui::Library& lib, const Scene& scene, const Options& opt) {
  openui::Stream stream(lib);
  feedChunked(stream, scene.source, opt, [](size_t, int) {});
  openui::Result replayed = stream.end();
  openui::Result batch = openui::parse(lib, scene.source);
  return openui::toCanonical(replayed, true).dump() == openui::toCanonical(batch, true).dump();
}

// Deterministic host tools for --selftest only: never the real clock or metrics,
// so consecutive runs render identical texts. The interactive demo keeps the
// real tools (its metrics are real; the OpenUI Lang stream is replayed, badge REPLAY).
openui::ToolFn selftestFakeTools() {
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

// Rendered level: chunked replay through Surface must end with the same
// visible texts as a one-shot feed. Requires a display (Xvfb in CI).
std::vector<std::string> renderTexts(const openui::Library& lib, const Scene& scene,
                                     const Options& opt, bool chunked) {
  openui_fltk::applyDisplayScale();  // before the window (HiDPI)
  Fl_Double_Window win(840, 520, "opensurface-selftest");
  openui::Stream stream(lib);
  openui_fltk::Surface surface(&win, stream);
  surface.useLibrary(lib);
  surface.setQueryTools(selftestFakeTools());
  win.end();
  win.show();
  if (chunked) {
    feedChunked(stream, scene.source, opt, [&](size_t, int) { surface.refresh(false); });
  } else {
    stream.feed(scene.source);
  }
  surface.refresh(true);  // final: Stream::end() via Surface
  Fl::check();
  std::vector<std::string> texts = surface.visibleTexts();
  win.hide();
  return texts;
}

// ───────────────────────── Demo window ─────────────────────────

// The demo window. A key that no widget of the replayed scene used (a focused Input keeps its
// typing) reaches onCommand as a shortcut; a resize asks the demo to place its widgets again.
class DemoWindow : public Fl_Double_Window {
 public:
  using Fl_Double_Window::Fl_Double_Window;
  std::function<bool(opensurface_demo::Command)> onCommand;
  std::function<void()> onResize;

  int handle(int event) override {
    const int handled = Fl_Double_Window::handle(event);
    if (handled || event != FL_SHORTCUT || !onCommand) return handled;
    if (Fl::event_state() & (FL_CTRL | FL_ALT | FL_META)) return 0;  // leave the window manager its chords
    const std::string_view typed(Fl::event_text(), static_cast<size_t>(Fl::event_length()));
    return onCommand(opensurface_demo::commandFor(typed)) ? 1 : 0;
  }

  void resize(int x, int y, int w, int h) override {
    Fl_Double_Window::resize(x, y, w, h);
    if (onResize) onResize();
  }
};

class Demo {
 public:
  // `manualClock`: the self-test calls tick() itself and no timer is armed.
  Demo(std::vector<Scene> scenes, Options opt, bool manualClock = false)
      : scenes_(std::move(scenes)),
        opt_(std::move(opt)),
        manualClock_(manualClock),
        libraries_(librariesFor(opt_.libraryPath)),
        config_(manualClock ? openui::json::object() : opensurface_cli::userConfig()) {
    if (opt_.stream && !manualClock)
      echo_ = std::make_unique<opensurface_cli::StreamEcho>(
          stderr, opensurface_cli::term::styleOf(stderr), opensurface_cli::term::isTerminal(stderr));
  }

  ~Demo() {
    if (echo_) echo_->end();  // a window closed in the middle of a replay still gets its footer
    Fl::remove_timeout(onTimer, this);
    surface_.reset();  // before the window that hosts it
    stream_.reset();
    delete win_;
  }
  Demo(const Demo&) = delete;
  Demo& operator=(const Demo&) = delete;

  int run(int startIdx) {
    show(startIdx);
    return Fl::run();
  }

  void show(int startIdx) {
    if (opensurface_cli::configuresLightTheme(config_)) openui_fltk::setThemeMode(openui_fltk::ThemeMode::Light);
    opensurface_cli::applyConfiguredScale(config_);
    openui_fltk::applyDisplayScale();  // before the window (HiDPI)
    win_ = new DemoWindow(kWidth, kHeight, "OpenSurface - demo");
    win_->onCommand = [this](opensurface_demo::Command c) { return apply(c); };
    win_->onResize = [this] { layout(); };

    // Row 1: REPLAY badge, who wrote the scene, the request (prompt.txt).
    badge_ = makeBadge("REPLAY", fl_rgb_color(178, 34, 34));
    originBadge_ = makeBadge("", fl_rgb_color(60, 80, 110));
    prompt_ = new Fl_Box(0, 0, 10, 10);
    prompt_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP | FL_ALIGN_WRAP);
    prompt_->labelsize(12);
    // Row 2: the controls. The key of each shortcut is on its button.
    pauseBtn_ = makeButton("Pause (Space)", onPause);
    replayBtn_ = makeButton("Replay (R)", onReplay);
    prevBtn_ = makeButton("Previous (P)", onPrev);
    nextBtn_ = makeButton("Next (N)", onNext);
    slowerBtn_ = makeButton("-", onSlower);
    speedLabel_ = makeMono(12);
    fasterBtn_ = makeButton("+", onFaster);
    info_ = new Fl_Box(0, 0, 10, 10);
    info_->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    info_->labelsize(11);
    info_->labelcolor(fl_rgb_color(140, 146, 156));
    // Row 3: the stream counters and the progress of the replay.
    counters_ = makeMono(13);
    progress_ = new Fl_Progress(0, 0, 10, 10);
    progress_->minimum(0);
    progress_->color(fl_rgb_color(32, 36, 44));
    progress_->selection_color(fl_rgb_color(60, 130, 230));
    progress_->labelcolor(FL_WHITE);
    progress_->labelsize(11);
    // The scene list and the rendered surface.
    list_ = new Fl_Browser(0, 0, 10, 10);
    list_->type(FL_HOLD_BROWSER);
    list_->clear_visible_focus();  // keys stay with the demo shortcuts
    for (size_t i = 0; i < scenes_.size(); ++i) list_->add(listLabel(i).c_str());
    list_->callback(onPick, this);
    content_ = new Fl_Group(0, 0, 10, 10);
    content_->box(FL_DOWN_BOX);
    content_->end();
    win_->end();
    win_->size_range(kMinWidth, kMinHeight);
    layout();
    win_->show();
#if !defined(_WIN32)
    win_->default_cursor(FL_CURSOR_ARROW);  // explicit: see FloatWindow::show (WSLg)
    win_->cursor(FL_CURSOR_ARROW);
#endif
    loadScene(startIdx);
  }

  // A demo shortcut or button. True when it did something.
  bool apply(opensurface_demo::Command command) {
    using opensurface_demo::Command;
    const int count = static_cast<int>(scenes_.size());
    switch (command) {
      case Command::TogglePause: return togglePause();
      case Command::Replay: startReplay(); return true;
      case Command::Next: loadScene((idx_ + 1) % count); return true;
      case Command::Previous: loadScene((idx_ + count - 1) % count); return true;
      case Command::Faster: return changeSpeed(+1);
      case Command::Slower: return changeSpeed(-1);
      case Command::None: break;
    }
    return false;
  }

  // Feeds one chunk (the timer calls this).
  void tick() {
    timerActive_ = false;
    if (state_ == opensurface_demo::ReplayState::Done || !surface_) return;
    if (state_ == opensurface_demo::ReplayState::Streaming) {
      const std::string& source = scenes_[static_cast<size_t>(idx_)].source;
      if (pos_ < source.size()) {
        size_t n = std::min<size_t>(static_cast<size_t>(dist_(rng_)), source.size() - pos_);
        surface_->feed(std::string_view(source).substr(pos_, n));
        if (echo_) echo_->chunk(std::string_view(source).substr(pos_, n));
        pos_ += n;
        ++chunks_;
        surface_->refresh(false);
      }
      if (pos_ >= source.size()) {
        surface_->refresh(true);  // final: Stream::end() via Surface
        state_ = opensurface_demo::ReplayState::Done;
        if (echo_) echo_->end();
        updateStatus();
        return;  // no further timeout
      }
      updateStatus();
    }
    armTimer();
  }

  // ---- what the self-test reads ----
  DemoWindow* window() const { return win_; }
  openui_fltk::Surface* surface() const { return surface_.get(); }
  int sceneIndex() const { return idx_; }
  size_t sceneCount() const { return scenes_.size(); }
  size_t position() const { return pos_; }
  size_t sceneBytes() const { return scenes_[static_cast<size_t>(idx_)].source.size(); }
  int chunks() const { return chunks_; }
  double speed() const { return opt_.speed; }
  opensurface_demo::ReplayState state() const { return state_; }
  std::string counterText() const { return counters_->label() ? counters_->label() : ""; }
  std::string speedText() const { return speedLabel_->label() ? speedLabel_->label() : ""; }
  std::string badgeText() const { return badge_->label() ? badge_->label() : ""; }
  std::string originText() const { return originBadge_->visible() && originBadge_->label() ? originBadge_->label() : ""; }
  std::string pauseText() const { return pauseBtn_->label() ? pauseBtn_->label() : ""; }
  bool badgeVisible() const { return badge_->visible() && badge_->visible_r(); }
  int progressValue() const { return static_cast<int>(progress_->value()); }
  // Position and size of every widget that must not move during a replay.
  std::string layoutSignature() const {
    std::string out;
    for (const Fl_Widget* w : {static_cast<Fl_Widget*>(badge_), static_cast<Fl_Widget*>(originBadge_),
                               static_cast<Fl_Widget*>(prompt_), static_cast<Fl_Widget*>(pauseBtn_),
                               static_cast<Fl_Widget*>(replayBtn_), static_cast<Fl_Widget*>(prevBtn_),
                               static_cast<Fl_Widget*>(nextBtn_), static_cast<Fl_Widget*>(slowerBtn_),
                               static_cast<Fl_Widget*>(speedLabel_), static_cast<Fl_Widget*>(fasterBtn_),
                               static_cast<Fl_Widget*>(info_), static_cast<Fl_Widget*>(counters_),
                               static_cast<Fl_Widget*>(progress_), static_cast<Fl_Widget*>(list_),
                               static_cast<Fl_Widget*>(content_), static_cast<Fl_Widget*>(win_)})
      out += std::to_string(w->x()) + "," + std::to_string(w->y()) + "," + std::to_string(w->w()) + "," +
             std::to_string(w->h()) + ";";
    return out;
  }

 private:
  static constexpr int kWidth = 1020, kHeight = 720, kMinWidth = 800, kMinHeight = 480;

  static void onPause(Fl_Widget*, void* d) { static_cast<Demo*>(d)->apply(opensurface_demo::Command::TogglePause); }
  static void onReplay(Fl_Widget*, void* d) { static_cast<Demo*>(d)->apply(opensurface_demo::Command::Replay); }
  static void onNext(Fl_Widget*, void* d) { static_cast<Demo*>(d)->apply(opensurface_demo::Command::Next); }
  static void onPrev(Fl_Widget*, void* d) { static_cast<Demo*>(d)->apply(opensurface_demo::Command::Previous); }
  static void onFaster(Fl_Widget*, void* d) { static_cast<Demo*>(d)->apply(opensurface_demo::Command::Faster); }
  static void onSlower(Fl_Widget*, void* d) { static_cast<Demo*>(d)->apply(opensurface_demo::Command::Slower); }
  static void onPick(Fl_Widget* w, void* d) {
    auto* self = static_cast<Demo*>(d);
    if (self->loadingList_) return;
    int v = static_cast<Fl_Browser*>(w)->value();
    if (v >= 1 && v - 1 != self->idx_) self->loadScene(v - 1);
  }
  static void onTimer(void* d) { static_cast<Demo*>(d)->tick(); }

  Fl_Box* makeBadge(const char* text, Fl_Color color) {
    auto* b = new Fl_Box(0, 0, 10, 10, text);
    b->box(FL_FLAT_BOX);
    b->color(color);
    b->labelcolor(FL_WHITE);
    b->labelfont(FL_HELVETICA_BOLD);
    b->labelsize(14);
    return b;
  }
  // The controls never take the keyboard focus: Space and the letters stay demo shortcuts.
  Fl_Button* makeButton(const char* label, Fl_Callback* cb) {
    auto* b = new Fl_Button(0, 0, 10, 10, label);
    b->callback(cb, this);
    b->clear_visible_focus();
    return b;
  }
  // Fixed-width font: the text keeps its width while the numbers change.
  Fl_Box* makeMono(int size) {
    auto* b = new Fl_Box(0, 0, 10, 10);
    b->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    b->labelfont(FL_SCREEN);
    b->labelsize(size);
    return b;
  }

  std::string listLabel(size_t i) const {
    std::string title;
    for (char c : scenes_[i].title) {
      if (c == '@') title += '@';  // Fl_Browser format escape
      title += c;
    }
    return std::string(scenes_[i].featured ? "@b" : "") + std::to_string(i + 1) + ". " + title;
  }

  // Every widget has a fixed place for a given window size: nothing moves while a scene streams.
  void layout() {
    if (!win_ || !list_) return;
    const int W = win_->w(), H = win_->h();
    const int bodyY = 132;
    badge_->resize(10, 10, 96, 40);
    originBadge_->resize(114, 10, 166, 40);
    prompt_->resize(288, 6, W - 298, 48);  // three lines of 12 pt
    pauseBtn_->resize(10, 60, 130, 30);
    replayBtn_->resize(148, 60, 110, 30);
    prevBtn_->resize(266, 60, 120, 30);
    nextBtn_->resize(394, 60, 100, 30);
    slowerBtn_->resize(510, 60, 30, 30);
    speedLabel_->resize(546, 60, 210, 30);
    fasterBtn_->resize(758, 60, 30, 30);
    info_->resize(796, 60, W - 806, 30);
    counters_->resize(10, 98, 470, 24);
    progress_->resize(488, 100, W - 498, 20);
    list_->resize(10, bodyY, 200, H - bodyY - 10);
    content_->resize(220, bodyY, W - 230, H - bodyY - 10);
  }

  void updateStatus() {
    const std::string& source = scenes_[static_cast<size_t>(idx_)].source;
    counters_->copy_label(opensurface_demo::counterLine(state_, chunks_, pos_, source.size()).c_str());
    progress_->maximum(static_cast<float>(source.size()));
    progress_->value(static_cast<float>(pos_));
    char pct[16];
    std::snprintf(pct, sizeof pct, "%3d%%", source.empty() ? 100 : static_cast<int>(pos_ * 100 / source.size()));
    progress_->copy_label(pct);
    char speed[64];
    std::snprintf(speed, sizeof speed, "Speed %-5s ~%3.0f B/s", opensurface_demo::speedLabel(opt_.speed).c_str(),
                  opensurface_demo::bytesPerSecond(opt_.speed, opt_.chunkMin, opt_.chunkMax));
    speedLabel_->copy_label(speed);
    char info[96];
    std::snprintf(info, sizeof info, "scene %d/%zu - seed %u - chunks %d:%d", idx_ + 1, scenes_.size(), opt_.seed,
                  opt_.chunkMin, opt_.chunkMax);
    info_->copy_label(info);
    pauseBtn_->copy_label(state_ == opensurface_demo::ReplayState::Paused ? "Resume (Space)" : "Pause (Space)");
    for (Fl_Widget* w : {static_cast<Fl_Widget*>(counters_), static_cast<Fl_Widget*>(progress_),
                         static_cast<Fl_Widget*>(speedLabel_), static_cast<Fl_Widget*>(info_),
                         static_cast<Fl_Widget*>(pauseBtn_)})
      w->redraw();
  }

  void loadScene(int idx) {
    idx_ = idx;
    const Scene& scene = scenes_[static_cast<size_t>(idx)];
    loadingList_ = true;
    list_->value(idx + 1);
    loadingList_ = false;
    prompt_->copy_label(scene.prompt.c_str());
    prompt_->redraw();
    originBadge_->copy_label(opensurface_demo::originLabel(scene.origin));
    if (scene.origin == opensurface_demo::Origin::Authored) originBadge_->color(fl_rgb_color(18, 110, 98));
    else originBadge_->color(fl_rgb_color(60, 80, 110));
    if (scene.origin == opensurface_demo::Origin::None) originBadge_->hide();
    else originBadge_->show();
    originBadge_->redraw();
    startReplay();
  }

  void startReplay() {
    // One Stream + Surface pair per library; replaying starts again from an empty stream.
    auto library = libraryForProgram(libraries_, scenes_[static_cast<size_t>(idx_)].source);
    if (!surface_ || library != library_) {
      surface_.reset();  // before the stream and the library it reads
      stream_.reset();
      library_ = std::move(library);
      stream_ = std::make_unique<openui::Stream>(library_->lib);
      surface_ = std::make_unique<openui_fltk::Surface>(content_, *stream_);
      surface_->useLibrary(library_->lib);
      surface_->setQueryTools(opt_.deterministicTools ? selftestFakeTools() : opensurface_cli::toolsFor(config_));
    } else {
      surface_->reset();  // destroys the widgets and resets the stream
    }
    rng_.seed(opt_.seed);
    dist_ = std::uniform_int_distribution<int>(opt_.chunkMin, opt_.chunkMax);
    pos_ = 0;
    chunks_ = 0;
    state_ = opensurface_demo::ReplayState::Streaming;
    if (echo_) echo_->begin("scene source (replay)");  // closes the footer of a replay cut short
    updateStatus();
    armTimer();
  }

  bool togglePause() {
    using opensurface_demo::ReplayState;
    if (state_ == ReplayState::Done) return false;
    state_ = state_ == ReplayState::Paused ? ReplayState::Streaming : ReplayState::Paused;
    updateStatus();
    return true;
  }

  bool changeSpeed(int direction) {
    const double next = opensurface_demo::stepSpeed(opt_.speed, direction);
    if (next == opt_.speed) return false;
    opt_.speed = next;
    Fl::remove_timeout(onTimer, this);  // the pending tick was scheduled at the old pace
    timerActive_ = false;
    updateStatus();
    if (state_ != opensurface_demo::ReplayState::Done) armTimer();
    return true;
  }

  void armTimer() {
    if (manualClock_ || timerActive_) return;
    timerActive_ = true;
    Fl::add_timeout(opensurface_demo::delayFor(opt_.speed), onTimer, this);
  }

  std::vector<Scene> scenes_;
  Options opt_;
  bool manualClock_;
  opensurface_cli::Libraries libraries_;
  openui::json config_;
  opensurface_cli::HostLibraryPtr library_;

  DemoWindow* win_ = nullptr;
  Fl_Box* badge_ = nullptr;
  Fl_Box* originBadge_ = nullptr;
  Fl_Box* prompt_ = nullptr;
  Fl_Box* counters_ = nullptr;
  Fl_Box* speedLabel_ = nullptr;
  Fl_Box* info_ = nullptr;
  Fl_Progress* progress_ = nullptr;
  Fl_Button* pauseBtn_ = nullptr;
  Fl_Button* replayBtn_ = nullptr;
  Fl_Button* prevBtn_ = nullptr;
  Fl_Button* nextBtn_ = nullptr;
  Fl_Button* slowerBtn_ = nullptr;
  Fl_Button* fasterBtn_ = nullptr;
  Fl_Browser* list_ = nullptr;
  Fl_Group* content_ = nullptr;

  std::unique_ptr<openui::Stream> stream_;
  std::unique_ptr<opensurface_cli::StreamEcho> echo_;  // --stream
  std::unique_ptr<openui_fltk::Surface> surface_;
  std::mt19937 rng_;
  std::uniform_int_distribution<int> dist_{8, 32};
  int idx_ = 0;
  size_t pos_ = 0;
  int chunks_ = 0;
  opensurface_demo::ReplayState state_ = opensurface_demo::ReplayState::Streaming;
  bool timerActive_ = false;
  bool loadingList_ = false;
};

// ───────────────────────── Self-test ─────────────────────────

struct Check {
  int total = 0, failed = 0;
  void operator()(bool ok, const std::string& what) {
    ++total;
    if (!ok) ++failed;
    std::printf("%s demo: %s\n", ok ? "PASS" : "FAIL", what.c_str());
  }
};

// No display: playlist file, pace, shortcut table, counter text.
void coreDemoChecks(Check& check) {
  namespace od = opensurface_demo;
  const fs::path tmp = fs::temp_directory_path() / ("opensurface-demo-selftest-" + std::to_string(std::random_device{}()));
  std::error_code ec;
  fs::create_directories(tmp / "lists", ec);
  auto write = [&](const char* name, const std::string& text) {
    std::ofstream(tmp / "lists" / name, std::ios::binary) << text;
    return tmp / "lists" / name;
  };
  od::Playlist list;
  std::string err;
  const auto good = write("good.json", R"({"title":"t","scenes":[
      {"path":"../a","title":"A","origin":"upstream","featured":true},
      {"path":"b","origin":"authored"}]})");
  check(od::loadPlaylist(good, list, err) && list.entries.size() == 2, "a valid playlist loads its two entries");
  check(list.entries.size() == 2 && list.entries[0].origin == od::Origin::Upstream && list.entries[0].featured &&
            list.entries[1].origin == od::Origin::Authored && !list.entries[1].featured && list.entries[0].title == "A" &&
            list.entries[1].title.empty(),
        "origin, featured and title are read per entry");
  check(list.entries.size() == 2 && list.entries[0].dir == tmp / "a" && list.entries[1].dir == tmp / "lists" / "b",
        "paths are relative to the playlist file");
  check(!od::loadPlaylist(write("noorigin.json", R"({"scenes":[{"path":"a"}]})"), list, err) &&
            err.find("origin") != std::string::npos,
        "an entry without a known origin is refused (nothing is labelled by guess)");
  check(!od::loadPlaylist(write("badorigin.json", R"({"scenes":[{"path":"a","origin":"official"}]})"), list, err),
        "an unknown origin is refused");
  check(!od::loadPlaylist(write("empty.json", R"({"scenes":[]})"), list, err), "an empty playlist is refused");
  check(!od::loadPlaylist(write("nopath.json", R"({"scenes":[{"origin":"upstream"}]})"), list, err),
        "an entry without a path is refused");
  check(!od::loadPlaylist(write("garbage.json", "not json"), list, err), "invalid JSON is refused");
  check(!od::loadPlaylist(tmp / "lists" / "missing.json", list, err), "a missing file is refused");
  fs::remove_all(tmp, ec);

  const double bps = od::bytesPerSecond(1.0, od::kDefaultChunkMin, od::kDefaultChunkMax);
  check(bps >= 100 && bps <= 300, "default pace is slow enough to follow (" + std::to_string(static_cast<int>(bps)) + " bytes/s at x1)");
  bool ascending = true;
  for (size_t i = 1; i < od::kSpeeds.size(); ++i) ascending = ascending && od::kSpeeds[i] > od::kSpeeds[i - 1];
  check(ascending && od::kSpeeds[od::kDefaultSpeedIndex] == 1.0, "the offered speeds ascend and x1 is the default");
  check(od::stepSpeed(1.0, +1) == 2.0 && od::stepSpeed(1.0, -1) == 0.5, "stepSpeed moves one notch");
  check(od::stepSpeed(8.0, +1) == 8.0 && od::stepSpeed(0.25, -1) == 0.25, "stepSpeed stops at both ends");
  double v = 0;
  check(od::parseSpeed("x0.5", v) && v == 0.5 && od::parseSpeed("X8", v) && v == 8 && od::parseSpeed("2", v) && v == 2,
        "--speed accepts x0.5, X8 and 2");
  check(!od::parseSpeed("x3", v) && !od::parseSpeed("fast", v) && !od::parseSpeed("", v) && !od::parseSpeed("x", v),
        "--speed refuses a value that is not an offered speed");
  check(od::speedLabel(0.25) == "x0.25" && od::speedLabel(1) == "x1" && od::speedLabel(8) == "x8", "speed labels read x0.25, x1, x8");

  using C = od::Command;
  check(od::commandFor(" ") == C::TogglePause && od::commandFor("r") == C::Replay && od::commandFor("R") == C::Replay &&
            od::commandFor("n") == C::Next && od::commandFor("p") == C::Previous && od::commandFor("+") == C::Faster &&
            od::commandFor("=") == C::Faster && od::commandFor("-") == C::Slower,
        "Space, R, N, P, + and - map to their commands");
  check(od::commandFor("x") == C::None && od::commandFor("") == C::None && od::commandFor("rr") == C::None,
        "any other key is not a shortcut");

  check(od::withThousands(0) == "0" && od::withThousands(999) == "999" && od::withThousands(1897) == "1,897" &&
            od::withThousands(1234567) == "1,234,567",
        "byte counts use thousands separators");
  bool sameWidth = true;
  const size_t total = 1897;
  const size_t width = od::counterLine(od::ReplayState::Streaming, 0, 0, total).size();
  for (size_t pos = 0; pos <= total; pos += 7)
    for (auto state : {od::ReplayState::Streaming, od::ReplayState::Paused, od::ReplayState::Done})
      sameWidth = sameWidth && od::counterLine(state, static_cast<int>(pos / 9), pos, total).size() == width;
  check(sameWidth, "the counter line keeps one width from byte 0 to the end, in every state");
  check(od::counterLine(od::ReplayState::Streaming, 12, 240, 1897).find("240 / 1,897") != std::string::npos,
        "the counter line shows the bytes already streamed over the total");

}

// The scenes the demo will play, checked as a set (no display).
void sceneListChecks(const std::vector<Scene>& scenes, const Options& opt, Check& check) {
  const bool playlist = std::any_of(scenes.begin(), scenes.end(),
                                    [](const Scene& s) { return s.origin != opensurface_demo::Origin::None; });
  check(!scenes.empty(), "at least one scene to play");
  if (!playlist) return;  // a plain directory listing is not curated: only a playlist is held to these rules
  bool promises = false;
  for (const auto& s : scenes)
    for (const char* word : {"Shortcuts", "shortcut", "Keyboard"})
      if (s.source.find(word) != std::string::npos || s.prompt.find(word) != std::string::npos) {
        check(false, "scene " + s.name + " mentions keyboard shortcuts (" + word + "): the demo's keys are not for a scene to promise");
        promises = true;
      }
  if (!promises) check(true, "no playlist scene announces keyboard shortcuts");
  auto libraries = librariesFor(opt.libraryPath);
  std::string library;
  bool single = true;
  int featured = 0, upstream = 0, authored = 0;
  for (const auto& s : scenes) {
    const auto lib = libraryForProgram(libraries, s.source);
    if (library.empty()) library = lib->id;
    single = single && lib->id == library;
    featured += s.featured ? 1 : 0;
    upstream += s.origin == opensurface_demo::Origin::Upstream ? 1 : 0;
    authored += s.origin == opensurface_demo::Origin::Authored ? 1 : 0;
  }
  check(scenes.size() >= 8 && scenes.size() <= 10, "the playlist has 8 to 10 scenes (" + std::to_string(scenes.size()) + ")");
  check(single && library == opensurface_cli::kDefaultLibraryId, "every playlist scene uses the default library (" + library + ")");
  check(featured == 1 && scenes.front().origin != opensurface_demo::Origin::None, "exactly one scene is featured");
  check(upstream > 0 && authored > 0 && upstream + authored == static_cast<int>(scenes.size()),
        "every scene says who wrote it (" + std::to_string(upstream) + " upstream, " + std::to_string(authored) + " authored by us)");
  bool labelled = true;
  for (const auto& s : scenes)
    if (s.origin == opensurface_demo::Origin::Authored && s.source.rfind("// authored by us", 0) != 0) labelled = false;
  check(labelled, "an authored scene says so in its own source");
  const int star = findScene(scenes, "system-monitor");
  check(star >= 0 && scenes[static_cast<size_t>(star)].featured && findScene(scenes, "2") == star && findScene(scenes, "05-sys") == star,
        "the featured scene is found by name without its number, by prefix and by list position");
  bool tabs = std::any_of(scenes.begin(), scenes.end(), [](const Scene& s) { return s.name == "03-tabs-accordion"; });
  check(!tabs, "03-tabs-accordion (it lists shortcuts) is not in the playlist");
}

// Display needed: the real window driven chunk by chunk, with deterministic host tools.
void windowChecks(const std::vector<Scene>& scenes, const Options& base, Check& check) {
  namespace od = opensurface_demo;
  Options opt = base;
  opt.deterministicTools = true;
  opt.speed = 1.0;
  Demo demo(scenes, opt, /*manualClock=*/true);
  demo.show(0);
  Fl::check();
  auto press = [&](const char* text) {  // a real key event through FLTK's dispatch
    // FLTK may rewrite the event text (it retries a letter with the opposite case): a writable copy.
    static char typed[8];
    std::snprintf(typed, sizeof typed, "%s", text);
    Fl::e_text = typed;
    Fl::e_length = static_cast<int>(std::strlen(typed));
    Fl::e_keysym = static_cast<unsigned char>(typed[0]);
    Fl::e_state = 0;
    Fl::handle(FL_KEYBOARD, demo.window());
    Fl::check();
  };
  auto runToEnd = [&] {
    int guard = 0;
    while (demo.state() != od::ReplayState::Done && guard++ < 100000) {
      if (demo.state() == od::ReplayState::Paused) break;
      demo.tick();
    }
  };

  check(demo.badgeVisible() && demo.badgeText() == "REPLAY", "the REPLAY badge is visible");
  check(demo.state() == od::ReplayState::Streaming && demo.position() == 0 && demo.chunks() == 0,
        "a replay starts streaming from byte 0");
  check(demo.counterText() == od::counterLine(od::ReplayState::Streaming, 0, 0, demo.sceneBytes()),
        "the counters show chunk 0 and 0 of the total bytes");
  check(demo.speedText().find("x1") != std::string::npos && demo.speedText().find("B/s") != std::string::npos,
        "the speed setting is displayed (" + demo.speedText() + ")");

  // The same replay at three instants, and the layout between them.
  const std::string startLayout = demo.layoutSignature();
  const size_t total = demo.sceneBytes();
  std::vector<size_t> texts;
  const size_t marks[2] = {total / 3, 2 * total / 3};
  size_t nextMark = 0;
  bool layoutStable = true, monotonic = true, countersMatch = true, noProblems = true, progressMatches = true;
  size_t last = 0;
  int lastChunks = 0;
  size_t widthOfCounters = demo.counterText().size();
  bool sameCounterWidth = true;
  texts.push_back(demo.surface()->visibleTexts().size());
  while (demo.state() == od::ReplayState::Streaming) {
    demo.tick();
    layoutStable = layoutStable && demo.layoutSignature() == startLayout;
    monotonic = monotonic && demo.position() > last && demo.chunks() == lastChunks + 1;
    last = demo.position();
    lastChunks = demo.chunks();
    countersMatch = countersMatch && demo.counterText() == od::counterLine(demo.state(), demo.chunks(), demo.position(), total);
    sameCounterWidth = sameCounterWidth && demo.counterText().size() == widthOfCounters;
    progressMatches = progressMatches && demo.progressValue() == static_cast<int>(demo.position());
    noProblems = noProblems && demo.surface()->layoutProblems().empty();
    if (nextMark < 2 && demo.position() >= marks[nextMark]) {
      texts.push_back(demo.surface()->visibleTexts().size());
      ++nextMark;
    }
  }
  texts.push_back(demo.surface()->visibleTexts().size());
  check(monotonic && demo.position() == total, "every tick feeds one more chunk until all " + std::to_string(total) + " bytes are sent");
  check(layoutStable, "no widget of the window moves or resizes during a replay");
  check(sameCounterWidth && countersMatch && progressMatches, "the counters and the progress bar follow each chunk, at constant width");
  check(noProblems, "no overlap or overflow after any chunk");
  check(demo.state() == od::ReplayState::Done && demo.counterText().rfind("DONE", 0) == 0, "the replay ends in the DONE state");
  check(texts.size() == 4 && texts[0] <= texts[1] && texts[1] <= texts[2] && texts[2] <= texts[3] && texts[1] < texts[3],
        "the rendering builds up: " + std::to_string(texts[0]) + " -> " + std::to_string(texts.size() > 1 ? texts[1] : 0) + " -> " +
            std::to_string(texts.size() > 2 ? texts[2] : 0) + " -> " + std::to_string(texts.back()) + " visible texts at start, 1/3, 2/3, end");

  // Shortcuts, through the window's event dispatch.
  press("r");
  check(demo.state() == od::ReplayState::Streaming && demo.position() == 0 && demo.chunks() == 0 && demo.surface()->visibleTexts().empty(),
        "R replays the scene from an empty surface");
  demo.tick();
  demo.tick();
  const size_t beforePause = demo.position();
  press(" ");
  check(demo.state() == od::ReplayState::Paused && demo.counterText().rfind("PAUSED", 0) == 0 &&
            demo.pauseText().find("Resume") != std::string::npos,
        "Space pauses and the button says Resume");
  demo.tick();
  check(demo.position() == beforePause, "nothing is fed while paused");
  press(" ");
  check(demo.state() == od::ReplayState::Streaming && demo.pauseText().find("Pause") != std::string::npos, "Space resumes");
  runToEnd();
  press(" ");
  check(demo.state() == od::ReplayState::Done, "Space does nothing once the replay is done");
  const int first = demo.sceneIndex();
  press("n");
  check(demo.sceneIndex() == (first + 1) % static_cast<int>(demo.sceneCount()) && demo.position() == 0, "N plays the next scene from its start");
  press("p");
  check(demo.sceneIndex() == first, "P goes back to the previous scene");
  press("p");
  check(demo.sceneIndex() == static_cast<int>(demo.sceneCount()) - 1, "P wraps to the last scene");
  press("n");
  check(demo.sceneIndex() == 0, "N wraps to the first scene");
  press("+");
  check(demo.speed() == 2.0 && demo.speedText().find("x2") != std::string::npos, "+ doubles the speed and the label follows (" + demo.speedText() + ")");
  press("-");
  press("-");
  check(demo.speed() == 0.5 && demo.speedText().find("x0.5") != std::string::npos, "- halves it (" + demo.speedText() + ")");
  for (int i = 0; i < 6; ++i) press("-");
  check(demo.speed() == 0.25, "the speed stops at x0.25");
  for (int i = 0; i < 8; ++i) press("+");
  check(demo.speed() == 8.0, "the speed stops at x8");
  for (int i = 0; i < 3; ++i) press("-");
  press("x");
  check(demo.sceneIndex() == 0 && demo.speed() == 1.0, "an unrelated key changes nothing");

  // A scene with an Input: typing must reach the Input, not the shortcuts.
  for (size_t i = 0; i < demo.sceneCount(); ++i) {
    demo.apply(od::Command::Next);
    runToEnd();
    Fl_Widget* in = demo.surface()->findWidget("Input");
    if (!in) continue;
    const int where = demo.sceneIndex();
    in->take_focus();
    press("n");
    press(" ");
    check(demo.sceneIndex() == where && demo.state() == od::ReplayState::Done &&
              std::string(static_cast<Fl_Input*>(in)->value()).find("n ") != std::string::npos,
          "typing 'n' and Space in a focused Input does not trigger the shortcuts (scene " + scenes[static_cast<size_t>(where)].name + ")");
    break;
  }

  // The window follows a resize, and the replay is stable at the new size too.
  demo.window()->size(1180, 800);
  Fl::check();
  const std::string resized = demo.layoutSignature();
  demo.apply(od::Command::Replay);
  while (demo.state() == od::ReplayState::Streaming) demo.tick();
  check(demo.layoutSignature() == resized, "the layout is also stable at another window size");
}

int runSelftest(const Options& opt, bool coreOnly) {
  std::string err;
  auto scenes = loadScenes(opt, err);
  if (scenes.empty()) { std::fprintf(stderr, "opensurface: %s\n", err.c_str()); return 2; }
  const std::vector<Scene> all = scenes;
  int start = 0;
  if (!opt.sceneArg.empty()) {
    start = findScene(scenes, opt.sceneArg);
    if (start < 0) { std::fprintf(stderr, "opensurface: scene not found: %s\n", opt.sceneArg.c_str()); return 2; }
    scenes = {scenes[static_cast<size_t>(start)]};
  }
  auto libraries = librariesFor(opt.libraryPath);
  int fails = 0;
  for (const auto& scene : scenes) {
    const auto library = libraryForProgram(libraries, scene.source);
    const openui::Library& lib = library->lib;
    bool coreOk = coreReplayEqualsBatch(lib, scene, opt);
    std::printf("%s core  %s (chunked replay == one-shot parse)\n", coreOk ? "PASS" : "FAIL",
                scene.name.c_str());
    if (!coreOk) ++fails;
    if (coreOnly) continue;
    auto replayed = renderTexts(lib, scene, opt, true);
    auto batch = renderTexts(lib, scene, opt, false);
    bool guiOk = replayed == batch;
    std::printf("%s render %s (identical final visible texts, %zu text(s))\n",
                guiOk ? "PASS" : "FAIL", scene.name.c_str(), replayed.size());
    if (!guiOk) {
      ++fails;
      std::printf("  replay: ");
      for (auto& t : replayed) std::printf("[%s] ", t.c_str());
      std::printf("\n  batch: ");
      for (auto& t : batch) std::printf("[%s] ", t.c_str());
      std::printf("\n");
    }
  }
  // Demo behaviour: pace, playlist, shortcuts, window. Whole list only (they need to move between scenes).
  if (opt.sceneArg.empty()) {
    Check demoCheck;
    coreDemoChecks(demoCheck);
    sceneListChecks(all, opt, demoCheck);
    if (!coreOnly && all.size() >= 2) windowChecks(all, opt, demoCheck);
    std::printf("demo checks: %d, %d failed\n", demoCheck.total, demoCheck.failed);
    fails += demoCheck.failed;
  }
  std::printf("%s selftest: %d scene(s), %d failure(s)\n", fails ? "FAIL" : "PASS",
              static_cast<int>(scenes.size()), fails);
  return fails ? 1 : 0;
}

// ───────────────────────── pin / run / list / unpin / --live ─────────────────────────

struct CommonArgs {
  std::string positional;
  std::string scenesDir;    // empty => resolved relative to the exe (--scenes forces)
  std::string libraryPath;  // --library (or --lib); empty => chosen from the program
};

bool parseCommon(int argc, char** argv, int start, CommonArgs& out) {
  for (int i = start; i < argc; ++i) {
    std::string a = argv[i];
    auto need = [&](const char* name) -> const char* {
      if (i + 1 >= argc) { std::fprintf(stderr, "opensurface: %s needs a value\n", name); return nullptr; }
      return argv[++i];
    };
    if (a == "--library" || a == "--lib") {
      const char* v = need("--library"); if (!v) return false; out.libraryPath = v;
    }
    else if (a == "--scenes") { const char* v = need("--scenes"); if (!v) return false; out.scenesDir = v; }
    else if (a == "--scale") {
      const char* v = need("--scale"); if (!v) return false;
      double s = 0;
      if (!parseScale(v, s)) { std::fprintf(stderr, "opensurface: --scale expects a number > 0 (e.g. 1.5)\n"); return false; }
      openui_fltk::setScaleOverride(s);
      setEnvVar("OPENSURFACE_SCALE", v);  // inherited by the detached pin window
    }
    else if (a == "--system-frame") setEnvVar("OPENSURFACE_SYSTEM_FRAME", "1");
    else if (a == "--no-system-frame") setEnvVar("OPENSURFACE_SYSTEM_FRAME", "0");
    else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "opensurface: unknown option: %s\n", a.c_str()); return false; }
    else if (out.positional.empty()) out.positional = a;
    else { std::fprintf(stderr, "opensurface: unexpected argument: %s\n", a.c_str()); return false; }
  }
  if (out.scenesDir.empty()) out.scenesDir = resolveDefaultScenes();
  return true;
}

std::string selfExePath(const char* /*argv0*/) { return exePath().string(); }

int cmdPin(int argc, char** argv) {
  CommonArgs ca;
  if (!parseCommon(argc, argv, 2, ca) || ca.positional.empty()) return usage();
  auto libraries = librariesFor(ca.libraryPath);
  const openui::json config = opensurface_cli::userConfig();
  opensurface_cli::OWidget w;
  std::string err, outPath;
  if (!opensurface_cli::buildWidgetFromInput(ca.positional, ca.scenesDir, libraries,
                                             opensurface_cli::configuresLightTheme(config) ? "light" : "dark", w,
                                             err)) {
    std::fprintf(stderr, "opensurface pin: %s\n", err.c_str());
    return 2;
  }
  if (!opensurface_cli::saveWidget(w, err, outPath)) {
    std::fprintf(stderr, "opensurface pin: %s\n", err.c_str());
    return 2;
  }
  std::printf("opensurface pin: %s -> %s\n", w.name.c_str(), outPath.c_str());
  int pid = opensurface_cli::launchDetached(selfExePath(argv[0]), outPath, err, ca.libraryPath);
  if (pid < 0) {
    std::fprintf(stderr, "opensurface pin: detached launch failed: %s\n", err.c_str());
    return 1;
  }
  std::printf("opensurface pin: window launched as an independent process (pid %d)\n", pid);
  return 0;
}

int cmdRun(int argc, char** argv) {
  CommonArgs ca;
  if (!parseCommon(argc, argv, 2, ca) || ca.positional.empty()) return usage();
  auto libraries = librariesFor(ca.libraryPath);
  std::string err;
  opensurface_cli::RunOutcome r =
      opensurface_cli::runWidgetFile(ca.positional, libraries, opensurface_cli::userConfig(), true, err);
  if (!err.empty()) std::fprintf(stderr, "opensurface run: %s\n", err.c_str());
  return r.code;
}

int cmdList(int argc, char** argv) {
  CommonArgs ca;
  if (!parseCommon(argc, argv, 2, ca)) return usage();
  auto libraries = librariesFor(ca.libraryPath);
  std::string err;
  auto widgets = opensurface_cli::listWidgets(libraries, err);
  for (const auto& w : widgets)
    std::printf("%s\t%s\t%s\n", w.name.c_str(), w.theme.c_str(), w.prompt.c_str());
  std::printf("%zu pinned widget(s)\n", widgets.size());
  if (!err.empty()) std::fprintf(stderr, "opensurface list: %s\n", err.c_str());
  return 0;
}

int cmdUnpin(int argc, char** argv) {
  CommonArgs ca;
  if (!parseCommon(argc, argv, 2, ca) || ca.positional.empty()) return usage();
  std::string err;
  if (!opensurface_cli::unpinWidget(ca.positional, err)) {
    std::fprintf(stderr, "opensurface unpin: %s\n", err.c_str());
    return 2;
  }
  std::printf("opensurface unpin: %s removed\n", ca.positional.c_str());
  return 0;
}

// The options only the live mode knows: they are taken out before the common ones are read.
struct LiveFlags {
  int timeoutSeconds = 0;  // --timeout N (0: not given, the configured idle timeout applies)
  bool stream = false;     // --stream
};

// Moves every argument after `optStart` but --timeout N and --stream into `rest` (rest[0] is a
// placeholder so that parseCommon can start at 1). False, with the reason on stderr, for a bad value.
bool takeLiveFlags(int argc, char** argv, int optStart, LiveFlags& flags, std::vector<char*>& rest) {
  rest.assign(1, argv[0]);
  for (int i = optStart; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--stream") {
      flags.stream = true;
    } else if (a == "--timeout") {
      if (i + 1 >= argc || !opensurface_cli::parseIdleTimeout(argv[i + 1], flags.timeoutSeconds)) {
        std::fprintf(stderr, "opensurface live: --timeout expects %s\n", opensurface_cli::idleTimeoutRule().c_str());
        return false;
      }
      ++i;
    } else {
      rest.push_back(argv[i]);
    }
  }
  return true;
}

int cmdLive(const std::string& request, int argc, char** argv, int optStart) {
  CommonArgs ca;
  LiveFlags flags;
  std::vector<char*> rest;
  if (!takeLiveFlags(argc, argv, optStart, flags, rest)) return 2;
  if (!parseCommon(static_cast<int>(rest.size()), rest.data(), 1, ca)) return usage();
  // Same message, without opening a window, when the key is missing.
  const openui::json config = opensurface_cli::userConfig();
  opensurface_cli::LiveConfig endpoint = opensurface_cli::liveConfigFor(config);
  if (flags.timeoutSeconds > 0) endpoint.idleTimeoutSec = flags.timeoutSeconds;
  if (const std::string url = opensurface_cli::effectiveApiUrl(endpoint); !opensurface_cli::apiKeyEnvFor(url)) {
    std::fprintf(stderr, "opensurface live: %s\n", opensurface_cli::missingApiKeyMessage(url).c_str());
    return 3;
  }
  auto libraries = librariesFor(ca.libraryPath);
  std::string err;
  const auto library = libraries.primary(err);
  if (!library) {
    std::fprintf(stderr, "opensurface live: %s\n", err.c_str());
    return 2;
  }
  const opensurface_cli::PromptOptions options =
      opensurface_cli::promptOptionsFor(*library, config, opensurface_cli::PromptMode::Live);
  if (const std::string refusal = opensurface_cli::effectiveApiUrlRefusal(endpoint); !refusal.empty()) {
    std::fprintf(stderr, "opensurface live: %s\n", refusal.c_str());
    return 3;
  }
  // --stream: the text of each answer, as it arrives, on stderr (never a header, a URL or a key).
  const std::shared_ptr<opensurface_cli::StreamEcho> echo =
      flags.stream ? std::make_shared<opensurface_cli::StreamEcho>(
                         stderr, opensurface_cli::term::styleOf(stderr), opensurface_cli::term::isTerminal(stderr))
                   : nullptr;
  opensurface_cli::Conversation conversation(
      opensurface_cli::buildSystemPrompt(library->spec, options),
      [endpoint, echo](const std::vector<opensurface_cli::ChatMessage>& messages,
                       const std::function<void(std::string_view)>& onDelta, std::string& error) {
        if (!echo) return opensurface_cli::runLive(endpoint, messages, onDelta, error);
        echo->begin("response stream");
        const int code = opensurface_cli::runLive(
            endpoint, messages,
            [&](std::string_view text) {
              echo->chunk(text);
              onDelta(text);
            },
            error);
        echo->end();
        return code;
      },
      [library, options](const std::string& reply) {
        return opensurface_cli::replyErrors(library->lib, library->spec, options, reply);
      });

  openui::Stream stream(library->lib);
  openui_fltk::setThemeMode(opensurface_cli::configuresLightTheme(config) ? openui_fltk::ThemeMode::Light
                                                                          : openui_fltk::ThemeMode::Dark);
  opensurface_cli::applyConfiguredScale(config);
  openui_fltk::FloatWindow win(60, 60, 720, 560, "OpenSurface - live", true);
  if (openui_fltk::systemFrameWanted()) win.setSystemFrame(true);  // --system-frame ou WSL
  openui_fltk::Surface surface(win.body(), stream);
  surface.useLibrary(library->lib);
  surface.setQueryTools(opensurface_cli::toolsFor(config));
  opensurface_cli::LiveSession session(surface, stream, conversation);
  win.show();
  for (int i = 0; i < 4; ++i) Fl::wait(0.01);

  auto report = [&](const opensurface_cli::Conversation::Outcome& turn) {
    std::printf("opensurface live: reply finished (code %d, %zu visible text(s))\n", turn.code,
                surface.visibleTexts().size());
    std::fflush(stdout);
    if (!turn.err.empty()) std::fprintf(stderr, "opensurface live: %s\n", turn.err.c_str());
    if (!turn.errors.empty())
      std::fprintf(stderr, "opensurface live: errors left in the answer: %s\n",
                   opensurface_cli::errorSummary(turn.errors).c_str());
  };
  const auto first = session.ask(request);
  report(first);
  if (first.code != 0) {
    win.hide();
    return first.code;
  }
  // Like Fl::run(), but an action of the program becomes the next user turn (prompt.md 6.3). A later
  // turn that fails leaves the window and the history as they were.
  while (Fl::first_window()) {
    if (session.pending()) report(session.runPending());
    else Fl::wait();
  }
  return 0;
}

int runDemo(const Options& opt) {
  std::string err;
  auto scenes = loadScenes(opt, err);
  if (scenes.empty()) { std::fprintf(stderr, "opensurface: %s\n", err.c_str()); return 2; }
  int start = findScene(scenes, opt.sceneArg);
  if (start < 0) {
    std::fprintf(stderr, "opensurface: scene not found: '%s'\navailable scenes:\n", opt.sceneArg.c_str());
    for (const auto& s : scenes) std::fprintf(stderr, "  %s\n", s.name.c_str());
    return 2;
  }
  Demo demo(std::move(scenes), opt);
  return demo.run(start);
}

}  // namespace

#if defined(_WIN32)
namespace {
// Windows command line converted to UTF-8 before any use: the argv of a console
// application is in the ANSI code page, an accented request would be invalid JSON there.
struct Utf8Argv {
  std::vector<std::string> store;
  std::vector<char*> ptrs;
  bool build() {
    int n = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!wargv || n <= 0) return false;
    store.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) store.push_back(wideToUtf8(std::wstring(wargv[i])));
    LocalFree(wargv);
    ptrs.reserve(store.size() + 1);
    for (auto& s : store) ptrs.push_back(s.data());
    ptrs.push_back(nullptr);
    return true;
  }
  int argc() const { return static_cast<int>(store.size()); }
  char** argv() { return ptrs.data(); }
};
}  // namespace
#endif

int main(int argc, char** argv) {
#if defined(_WIN32)
  // Before any use (--live request, paths, scene names): UTF-8 through CommandLineToArgvW.
  Utf8Argv u8argv;
  if (!u8argv.build()) return 2;
  argc = u8argv.argc();
  argv = u8argv.argv();
#endif
  if (argc > 0 && argv[0]) g_argv0 = argv[0];
  if (std::string command; helpRequested(argc, argv, command)) {
    const opensurface_cli::term::Style style = opensurface_cli::term::styleOf(stdout);
    const int columns = opensurface_cli::term::columnsOf(stdout);
    if (command.empty()) opensurface_cli::printHelp(std::cout, style, columns);
    else opensurface_cli::printCommandHelp(std::cout, style, command, columns);
    return 0;
  }
  if (argc < 2) return usage();
  // Pinned and live commands (cli/pin.*, cli/live.* modules).
  if (std::strcmp(argv[1], "pin") == 0) return cmdPin(argc, argv);
  if (std::strcmp(argv[1], "run") == 0) return cmdRun(argc, argv);
  if (std::strcmp(argv[1], "list") == 0) return cmdList(argc, argv);
  if (std::strcmp(argv[1], "unpin") == 0) return cmdUnpin(argc, argv);
  if (std::strcmp(argv[1], "edit") == 0) {
    // See cli/edit.hpp; declared here so the wiring stays in this single block.
    int opensurfaceEdit(int, char**, const std::string&, const std::string&);
    return opensurfaceEdit(argc - 2, argv + 2, resolveDefaultLibrary(), resolveFixturesLibrary());
  }
  // setup / doctor / reset : un seul bloc de dispatch (cli/setup.*, cli/doctor.*, cli/config.*).
  if (std::strcmp(argv[1], "setup") == 0 || std::strcmp(argv[1], "doctor") == 0 ||
      std::strcmp(argv[1], "reset") == 0) {
    std::vector<std::string> rest(argv + 2, argv + argc);
    if (std::strcmp(argv[1], "doctor") == 0) return opensurface_cli::runDoctor(rest);
    if (std::strcmp(argv[1], "reset") == 0) return opensurface_cli::runReset(rest);
    opensurface_cli::SetupDeps deps;
    deps.llmProbe = [](const opensurface_cli::LiveConfig& candidate, std::string& detail) {
      // Connection test through the --live path, for the candidate endpoint
      // entered in setup (the destination host was just displayed).
      bool got = false;
      std::string err;
      int rc = opensurface_cli::runLive(candidate, "Ping",
                                        "Connection test. Reply with exactly: OK",
                                        [&](std::string_view) { got = true; }, err);
      detail = err;
      return rc == 0 && got;
    };
    return opensurface_cli::runSetup(rest, deps);
  }
  // opensurface "<request>" --live [--lib FILE]: the request is everything that
  // precedes --live, the key only comes from the environment.
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--live") == 0) {
      if (i < 2) return usage();
      std::string request;
      for (int k = 1; k < i; ++k) {
        if (!request.empty()) request += " ";
        request += argv[k];
      }
      return cmdLive(request, argc, argv, i + 1);
    }
  }
  if (std::strcmp(argv[1], "demo") != 0) {
    std::fprintf(stderr, "opensurface: unknown command: %s\n", argv[1]);
    return usage();
  }
  Options opt;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    auto need = [&](const char* name) -> const char* {
      if (i + 1 >= argc) { std::fprintf(stderr, "opensurface: %s needs a value\n", name); std::exit(2); }
      return argv[++i];
    };
    if (a == "--selftest") opt.selftest = true;
    else if (a == "--selftest-core") opt.selftestCoreOnly = true;
    else if (a == "--stream") opt.stream = true;
    else if (a == "--seed") opt.seed = static_cast<unsigned>(std::strtoul(need("--seed"), nullptr, 10));
    else if (a == "--chunk") {
      if (!parseChunk(need("--chunk"), opt.chunkMin, opt.chunkMax)) {
        std::fprintf(stderr, "opensurface: --chunk expects MIN:MAX with 1 <= MIN <= MAX\n");
        return 2;
      }
    } else if (a == "--speed") {
      if (!opensurface_demo::parseSpeed(need("--speed"), opt.speed)) {
        std::fprintf(stderr, "opensurface: --speed expects x1, x2 or x4 (also x0.25, x0.5 and x8)\n");
        return 2;
      }
    } else if (a == "--playlist") opt.playlistPath = need("--playlist");
    else if (a == "--no-playlist") opt.noPlaylist = true;
    else if (a == "--scenes") opt.scenesDir = need("--scenes");
    else if (a == "--library" || a == "--lib") opt.libraryPath = need("--library");
    else if (a == "--scale") {
      if (!parseScale(need("--scale"), opt.scale)) {
        std::fprintf(stderr, "opensurface: --scale expects a number > 0 (e.g. 1.5)\n");
        return 2;
      }
    }
    else if (a == "--system-frame" || a == "--no-system-frame") {
      // The demo window already has a system frame: accepted, no effect.
    }
    else if (a == "--help" || a == "-h") return usage();
    else if (!a.empty() && a[0] == '-') {
      std::fprintf(stderr, "opensurface: unknown option: %s\n", a.c_str());
      return usage();
    } else if (opt.sceneArg.empty()) opt.sceneArg = a;
    else { std::fprintf(stderr, "opensurface: unexpected argument: %s\n", a.c_str()); return usage(); }
  }
  if (opt.scenesDir.empty()) opt.scenesDir = resolveDefaultScenes();
  if (opt.scale > 0) openui_fltk::setScaleOverride(opt.scale);
  if (opt.selftestCoreOnly) return runSelftest(opt, true);
  if (opt.selftest) return runSelftest(opt, false);
  return runDemo(opt);
}
