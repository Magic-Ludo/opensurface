// pin — see pin.hpp. No shell, no network, no LLM call.
#include "pin.hpp"

#include <FL/Fl.H>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
// Windows: CreateProcessW for the detachment (see launchDetached), no fork/setsid.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "client.hpp"
#include "floatwin.hpp"
#include "openui_fltk.hpp"
#include "theme.hpp"

namespace opensurface_cli {
namespace fs = std::filesystem;
namespace {

bool fail(std::string& err, const std::string& msg) {
  err = msg;
  return false;
}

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

std::string envOr(const char* name, const std::string& fallback) {
  const char* v = std::getenv(name);
  return v && *v ? std::string(v) : fallback;
}

// Name of the config directory in error messages, per platform.
std::string configDirHint() {
#if defined(_WIN32)
  return "%APPDATA%\\opensurface (fallback %USERPROFILE%\\AppData\\Roaming\\opensurface)";
#else
  return "$XDG_CONFIG_HOME/opensurface (fallback $HOME/.config/opensurface)";
#endif
}

std::string configDirMissing() { return "config directory not found: " + configDirHint(); }

}  // namespace

#if defined(_WIN32)
// %APPDATA%\opensurface (the user's roaming profile); fallback to
// %USERPROFILE%\AppData\Roaming when APPDATA is missing. No XDG on Windows.
// The path stays in the ANSI code page (like every std::filesystem::path built from a
// std::string here): a user name outside that code page is not supported.
std::string configDir() {
  std::string appdata = envOr("APPDATA", "");
  if (!appdata.empty()) return (fs::path(appdata) / "opensurface").string();
  std::string profile = envOr("USERPROFILE", "");
  if (profile.empty()) return {};
  return (fs::path(profile) / "AppData" / "Roaming" / "opensurface").string();
}
#else
std::string configDir() {
  std::string xdg = envOr("XDG_CONFIG_HOME", "");
  if (!xdg.empty()) return (fs::path(xdg) / "opensurface").string();
  std::string home = envOr("HOME", "");
  if (home.empty()) return {};
  return (fs::path(home) / ".config" / "opensurface").string();
}
#endif

std::string widgetsDir() {
  std::string c = configDir();
  return c.empty() ? std::string{} : (fs::path(c) / "widgets").string();
}

bool saveWidget(const OWidget& w, std::string& err, std::string& outPath) {
  err.clear();
  if (!isSafeWidgetName(w.name)) return fail(err, "invalid widget name: " + w.name);
  std::string dir = widgetsDir();
  if (dir.empty()) return fail(err, configDirMissing());
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) return fail(err, "cannot create the widgets directory: " + ec.message());
  fs::path finalPath = fs::path(dir) / (w.name + ".owidget");
  fs::path tmpPath = fs::path(dir) / ("." + w.name + ".tmp");
  {
    std::ofstream f(tmpPath, std::ios::binary | std::ios::trunc);
    if (!f) return fail(err, "cannot write: " + tmpPath.string());
    f << serializeOwidget(w);
    f.flush();
    if (!f) return fail(err, "cannot write: " + tmpPath.string());
  }
  fs::rename(tmpPath, finalPath, ec);
  if (ec) {
    fs::remove(tmpPath, ec);
    return fail(err, "cannot rename: " + ec.message());
  }
  outPath = finalPath.string();
  return true;
}

bool buildWidgetFromInput(const std::string& input, const std::string& scenesRoot, Libraries& libraries,
                          const std::string& theme, OWidget& out, std::string& err) {
  err.clear();
  fs::path p(input);
  std::error_code ec;

  // Already a .owidget: strict revalidation, then the data is copied.
  if (p.extension() == ".owidget" && fs::is_regular_file(p, ec)) {
    const HostLibraryPtr library = libraries.forWidgetText(slurp(p), err);
    return library && loadOwidget(p.string(), library->lib, out, err);
  }
  // New widget from a program: pick its library, record it, then run the strict validation.
  auto fromSource = [&](OWidget& w) {
    const HostLibraryPtr library = libraries.forProgram(w.source, "", /*legacyWidget=*/false, err);
    if (!library) return false;
    w.libraryId = library->id;
    w.theme = theme;
    return parseOwidget(serializeOwidget(w), library->lib, out, err);
  };
  // Direct scene directory, or scene name under scenesRoot.
  fs::path sceneDir;
  if (fs::is_directory(p, ec) && fs::is_regular_file(p / "stream.oui", ec)) {
    sceneDir = p;
  } else if (!scenesRoot.empty() && fs::is_directory(fs::path(scenesRoot) / input, ec) &&
             fs::is_regular_file(fs::path(scenesRoot) / input / "stream.oui", ec)) {
    sceneDir = fs::path(scenesRoot) / input;
  }
  if (!sceneDir.empty()) {
    bool okP = false, okS = false;
    std::string prompt = slurp(sceneDir / "prompt.txt", &okP);
    std::string source = slurp(sceneDir / "stream.oui", &okS);
    if (!okS) return fail(err, "scene unreadable: " + sceneDir.string());
    OWidget w;
    w.name = sceneDir.filename().string();
    w.prompt = trim(prompt);
    w.source = source;
    return fromSource(w);
  }
  // Fichier .oui nu.
  if (fs::is_regular_file(p, ec)) {
    bool ok = false;
    std::string source = slurp(p, &ok);
    if (!ok) return fail(err, "file unreadable: " + input);
    OWidget w;
    w.name = p.stem().string();
    w.source = source;
    return fromSource(w);
  }
  return fail(err, "pin input not found (scene, .oui or .owidget): " + input);
}

std::vector<OWidget> listWidgets(Libraries& libraries, std::string& err) {
  err.clear();
  std::vector<OWidget> out;
  std::string dir = widgetsDir();
  if (dir.empty()) {
    err = configDirMissing();
    return out;
  }
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return out;  // no widget: empty list, not an error
  std::vector<fs::path> files;
  for (const auto& e : fs::directory_iterator(dir, ec))
    if (e.is_regular_file() && e.path().extension() == ".owidget") files.push_back(e.path());
  std::sort(files.begin(), files.end());
  for (const auto& f : files) {
    OWidget w;
    std::string oneErr;
    const bool small = fs::file_size(f, ec) <= kMaxOwidgetBytes;  // loadOwidget refuses the others
    const HostLibraryPtr library = libraries.forWidgetText(small ? slurp(f) : std::string(), oneErr);
    if (library && loadOwidget(f.string(), library->lib, w, oneErr)) {
      out.push_back(std::move(w));
    } else if (err.empty()) {
      err = "widget ignored (" + f.filename().string() + "): " + oneErr;
    }
  }
  return out;
}

// Reduces an unpin argument to the widget name: bare name, scene path
// (scenes/01-system-monitor/, .../stream.oui) or file path
// (x.owidget, x.oui) — the base name (file stem) is taken.
std::string widgetNameFromInput(const std::string& input) {
  std::string s = input;
  while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
  fs::path p(s);
  const std::string file = p.filename().string();
  if (file == "stream.oui" || file == "prompt.txt")  // file of a scene: the directory names the widget
    return p.parent_path().filename().string();
  if (!p.extension().empty()) return p.stem().string();
  return file;
}

std::vector<std::string> pinnedNames(const std::string& dir) {
  std::vector<std::string> out;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return out;
  for (const auto& e : fs::directory_iterator(dir, ec))
    if (e.is_regular_file() && e.path().extension() == ".owidget") out.push_back(e.path().stem().string());
  std::sort(out.begin(), out.end());
  return out;
}

std::string validNamesHint(const std::string& dir) {
  const auto names = pinnedNames(dir);
  std::string hint = " — use: opensurface list";
  if (names.empty()) return hint + " (no pinned widget)";
  hint += " (valid names: ";
  for (size_t i = 0; i < names.size(); ++i) {
    if (i) hint += ", ";
    hint += names[i];
  }
  return hint + ")";
}

bool unpinWidget(const std::string& input, std::string& err) {
  err.clear();
  const std::string name = widgetNameFromInput(input);
  std::string dir = widgetsDir();
  if (dir.empty()) return fail(err, configDirMissing());
  if (!isSafeWidgetName(name))
    return fail(err, "invalid widget name: " + name + validNamesHint(dir));
  fs::path target = fs::path(dir) / (name + ".owidget");
  std::error_code ec;
  if (!fs::is_regular_file(target, ec))
    return fail(err, "pinned widget not found: " + name + validNamesHint(dir));
  if (!fs::remove(target, ec) || ec) return fail(err, "cannot delete: " + name);
  return true;
}

int launchDetached(const std::string& exePath, const std::string& owidgetPath, std::string& err,
                   const std::string& libraryPath) {
  err.clear();
  if (exePath.empty() || owidgetPath.empty()) {
    err = "launchDetached: empty path";
    return -1;
  }
  std::error_code absEc;
  const std::string library = libraryPath.empty() ? std::string() : fs::absolute(libraryPath, absEc).string();
#if defined(_WIN32)
  // Direct CreateProcessW: no shell, no cmd.exe, so no path interpretation.
  //  - lpApplicationName = absolute path of the host (GetModuleFileNameW): no PATH lookup;
  //  - DETACHED_PROCESS: no inherited console and no link with the launcher's;
  //  - CREATE_NEW_PROCESS_GROUP: the host terminal's Ctrl+C does not reach the window;
  //  - CREATE_BREAKAWAY_FROM_JOB: survives the terminal job closing (when the job allows it,
  //    otherwise a second attempt without it);
  //  - bInheritHandles = FALSE: no host handle leaks to the window.
  auto widen = [](const std::string& s) {
    std::wstring w;
    if (s.empty()) return w;
    int n = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return w;
    w.resize(static_cast<size_t>(n));
    MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
  };
  // CommandLineToArgvW / CRT rules: backslashes doubled before a quote.
  auto quote = [](const std::wstring& a) {
    std::wstring q = L"\"";
    size_t bs = 0;
    for (wchar_t c : a) {
      if (c == L'\\') {
        ++bs;
        continue;
      }
      if (c == L'"') {
        q.append(bs * 2 + 1, L'\\');
        q.push_back(L'"');
      } else {
        q.append(bs, L'\\');
        q.push_back(c);
      }
      bs = 0;
    }
    q.append(bs * 2, L'\\');
    q.push_back(L'"');
    return q;
  };
  std::wstring self(MAX_PATH, L'\0');
  for (;;) {
    DWORD n = GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size()));
    if (n == 0 || self.size() >= 32768) {
      self.clear();
      break;
    }
    if (n < self.size()) {
      self.resize(n);
      break;
    }
    self.resize(self.size() * 2);  // truncated: grow
  }
  if (self.empty()) self = widen(exePath);  // the host is itself; fallback to the argument
  std::wstring cmd = quote(self) + L" run " + quote(widen(owidgetPath));
  if (!library.empty()) cmd += L" --library " + quote(widen(library));
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
  BOOL ok = CreateProcessW(self.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                           flags | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi);
  if (!ok && GetLastError() == ERROR_ACCESS_DENIED)  // job without the breakaway right
    ok = CreateProcessW(self.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr,
                        &si, &pi);
  if (!ok) {
    err = "CreateProcessW failed (code " + std::to_string(GetLastError()) + ")";
    return -1;
  }
  const int pid = static_cast<int>(pi.dwProcessId);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return pid;
#else
  int report[2];  // the intermediate child sends back the pid of the window's process
  if (::pipe(report) != 0) {
    err = std::string("pipe: ") + std::strerror(errno);
    return -1;
  }
  pid_t pid = ::fork();
  if (pid < 0) {
    err = std::string("fork failed: ") + std::strerror(errno);
    ::close(report[0]);
    ::close(report[1]);
    return -1;
  }
  if (pid > 0) {
    ::close(report[1]);
    pid_t window = -1;
    const bool told = ::read(report[0], &window, sizeof window) == static_cast<ssize_t>(sizeof window);
    ::close(report[0]);
    ::waitpid(pid, nullptr, 0);
    if (!told || window < 0) {
      err = "the detached process could not be started";
      return -1;
    }
    return static_cast<int>(window);
  }
  // Intermediate child: new session, then a second fork (full detachment).
  ::setsid();
  pid_t pid2 = ::fork();
  if (pid2 != 0) ::_exit(::write(report[1], &pid2, sizeof pid2) == static_cast<ssize_t>(sizeof pid2) ? 0 : 1);
  ::close(report[0]);
  ::close(report[1]);
  ::setsid();
  if (::chdir("/") != 0) { /* / can fail in a sandbox: keep going */ }
  int devnull = ::open("/dev/null", O_RDWR);
  if (devnull >= 0) {
    ::dup2(devnull, STDIN_FILENO);
    ::dup2(devnull, STDOUT_FILENO);
    ::dup2(devnull, STDERR_FILENO);
    if (devnull > STDERR_FILENO) ::close(devnull);
  }
  // direct exec, no shell: <exe> run <file.owidget>
  if (library.empty())
    ::execl(exePath.c_str(), exePath.c_str(), "run", owidgetPath.c_str(), static_cast<char*>(nullptr));
  else
    ::execl(exePath.c_str(), exePath.c_str(), "run", owidgetPath.c_str(), "--library", library.c_str(),
            static_cast<char*>(nullptr));
  ::_exit(127);
#endif
}

RunOutcome runWidgetFile(const std::string& path, Libraries& libraries, const openui::json& config,
                         bool runLoop, std::string& err) {
  RunOutcome out;
  err.clear();
  std::error_code sizeEc;
  const bool small = fs::file_size(path, sizeEc) <= kMaxOwidgetBytes;  // loadOwidget refuses the others
  const HostLibraryPtr library = libraries.forWidgetText(!sizeEc && small ? slurp(path) : std::string(), err);
  if (!library) {
    out.code = 2;
    return out;
  }
  const openui::Library& lib = library->lib;
  OWidget w;
  if (!loadOwidget(path, lib, w, err)) {
    out.code = 2;
    return out;
  }
  openui::Stream stream(lib);
  // Initial state recorded in the widget (data only).
  for (auto it = w.state.begin(); it != w.state.end(); ++it) {
    std::string name = it.key();
    if (name.empty() || name.front() != '$') name = "$" + name;
    stream.setState(name, jsonToValue(it.value()));
  }

  // Theme recorded in the widget, floating window, pin applied.
  const bool light = w.hasTheme ? w.theme == "light" : configuresLightTheme(config);
  openui_fltk::setThemeMode(light ? openui_fltk::ThemeMode::Light : openui_fltk::ThemeMode::Dark);
  applyConfiguredScale(config);
  const int wx = w.window.hasPosition ? w.window.x : 60;
  const int wy = w.window.hasPosition ? w.window.y : 60;
  openui_fltk::FloatWindow win(wx, wy, w.window.w, w.window.h, w.name.c_str(), w.window.pinned);
  // System frame: --system-frame (OPENSURFACE_SYSTEM_FRAME) or automatic under WSL,
  // where WSLg does not reliably move borderless windows.
  if (openui_fltk::systemFrameWanted()) win.setSystemFrame(true);
  win.size_range(120, 120);
  openui_fltk::Surface surface(win.body(), stream);
  surface.useLibrary(lib);
  surface.setQueryTools(toolsFor(config));
  surface.feed(openui::prepareSource(w.source));  // through the surface, without fences: actions need both
  surface.refresh(true);
  win.show();
  win.setPinned(w.window.pinned);  // confirms the request after the show (EWMH on X11)
  for (int i = 0; i < 4; ++i) Fl::wait(0.01);
  out.visibleTexts = surface.visibleTexts();
  std::printf("opensurface run: %s (%zu visible text(s))\n", w.name.c_str(),
              out.visibleTexts.size());
  std::fflush(stdout);
  if (runLoop) {
    // Rechargement en direct : `opensurface edit` remplace le fichier par rename.
    struct Watch {
      const std::string& path;
      const openui::Library& lib;
      openui::Stream& stream;
      openui_fltk::Surface& surface;
      fs::file_time_type seen;
      static void tick(void* p) {
        auto& self = *static_cast<Watch*>(p);
        std::error_code ec;
        const auto now = fs::last_write_time(self.path, ec);
        OWidget next;
        std::string why;
        if (!ec && now != self.seen && loadOwidget(self.path, self.lib, next, why)) {
          self.seen = now;
          self.surface.reset();  // la saisie en cours est perdue
          for (auto it = next.state.begin(); it != next.state.end(); ++it) {
            std::string name = it.key();
            if (name.empty() || name.front() != '$') name = "$" + name;
            self.stream.setState(name, jsonToValue(it.value()));
          }
          self.surface.feed(openui::prepareSource(next.source));
          self.surface.refresh(true);
        }
        Fl::repeat_timeout(1.0, tick, p);
      }
    };
    std::error_code ec;
    Watch watch{path, lib, stream, surface, fs::last_write_time(path, ec)};
    Fl::add_timeout(1.0, Watch::tick, &watch);
    out.code = Fl::run();
    Fl::remove_timeout(Watch::tick, &watch);
  } else {
    win.hide();
  }
  return out;
}

}  // namespace opensurface_cli
