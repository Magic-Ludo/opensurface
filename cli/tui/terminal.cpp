#include "terminal.hpp"

#include <cstdlib>
#include <cstring>

#include "../term.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif
#else
#include <csignal>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace opensurface_cli::tui {
namespace {
#if !defined(_WIN32)
volatile std::sig_atomic_t gInterrupted = 0;
volatile std::sig_atomic_t gResized = 0;
termios* gSaved = nullptr;
void onSignal(int sig) {
  if (sig == SIGWINCH) { gResized = 1; return; }
  gInterrupted = 1;
  // Best-effort restore from the handler; leave() afterwards is idempotent.
  if (gSaved) tcsetattr(STDIN_FILENO, TCSANOW, gSaved);
  const char restore[] = "\x1b[0m\x1b[?25h\x1b[?1049l";
  (void)!write(STDOUT_FILENO, restore, sizeof(restore) - 1);
}
#else
volatile bool gInterrupted = false;
BOOL WINAPI onCtrl(DWORD type) {
  if (type == CTRL_C_EVENT || type == CTRL_CLOSE_EVENT || type == CTRL_BREAK_EVENT) { gInterrupted = true; return TRUE; }
  return FALSE;
}
#endif

char32_t decodeUtf8(const std::string& s) {
  if (s.empty()) return 0;
  auto b = static_cast<unsigned char>(s[0]);
  if (b < 0x80) return b;
  char32_t cp = 0; int extra = 0;
  if ((b & 0xE0) == 0xC0) { cp = b & 0x1F; extra = 1; }
  else if ((b & 0xF0) == 0xE0) { cp = b & 0x0F; extra = 2; }
  else if ((b & 0xF8) == 0xF0) { cp = b & 0x07; extra = 3; }
  else return b;
  for (int i = 1; i <= extra && i < static_cast<int>(s.size()); ++i)
    cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
  return cp;
}
std::string sgrFor(const Attr& a, bool color) {
  std::string out = "\x1b[0m";
  if (a.bold) out += "\x1b[1m";
  if (a.dim) out += "\x1b[2m";
  if (a.reverse) out += "\x1b[7m";
  if (color && a.fg >= 0) out += "\x1b[" + std::to_string(a.fg) + "m";
  return out;
}
}  // namespace

bool streamIsTerminal(std::FILE* stream) {
#if defined(_WIN32)
  return stream && _isatty(_fileno(stream)) != 0;
#else
  return stream && isatty(fileno(stream)) != 0;
#endif
}
Size terminalSize() {
#if defined(_WIN32)
  CONSOLE_SCREEN_BUFFER_INFO info{};
  HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
  if (h && GetConsoleScreenBufferInfo(h, &info))
    return {info.srWindow.Right - info.srWindow.Left + 1, info.srWindow.Bottom - info.srWindow.Top + 1};
  return {};
#else
  winsize ws{};
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return {ws.ws_col, ws.ws_row};
  if (ioctl(STDIN_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return {ws.ws_col, ws.ws_row};
  return {};
#endif
}
bool shouldUseTui(bool stdinTerminal, bool stdoutTerminal, const char* termName, Size size) {
  if (!stdinTerminal || !stdoutTerminal) return false;
  if (termName && std::string(termName) == "dumb") return false;
  return size.cols >= 80 && size.rows >= 24;
}
bool localeIsUtf8() {
#if defined(_WIN32)
  return GetConsoleOutputCP() == CP_UTF8;
#else
  return term::utf8Locale(std::getenv("LC_ALL"), std::getenv("LC_CTYPE"), std::getenv("LANG"));
#endif
}
bool noColorSet() { const char* v = std::getenv("NO_COLOR"); return v && *v; }

Terminal::Terminal() = default;
Terminal::~Terminal() { leave(); }

bool Terminal::enter() {
  if (active_) return true;
#if defined(_WIN32)
  HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
  DWORD inMode = 0, outMode = 0;
  if (!GetConsoleMode(in, &inMode) || !GetConsoleMode(out, &outMode)) return false;
  savedInMode_ = inMode; savedOutMode_ = outMode; haveModes_ = true;
  // VT on output and on input; line input, echo and processed input off so keys arrive raw.
  if (!SetConsoleMode(out, outMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return false;
  DWORD rawIn = (inMode | ENABLE_VIRTUAL_TERMINAL_INPUT) & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
  if (!SetConsoleMode(in, rawIn)) { SetConsoleMode(out, outMode); return false; }
  SetConsoleCtrlHandler(onCtrl, TRUE);
#else
  termios raw{};
  if (tcgetattr(STDIN_FILENO, &raw) != 0) return false;
  savedTermios_ = new termios(raw);
  gSaved = static_cast<termios*>(savedTermios_);
  termios next = raw;
  cfmakeraw(&next);
  if (tcsetattr(STDIN_FILENO, TCSANOW, &next) != 0) return false;
  gInterrupted = 0; gResized = 0;
  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);
  std::signal(SIGHUP, onSignal);
  std::signal(SIGWINCH, onSignal);
#endif
  active_ = true;
  lastSize_ = size();
  const char enterSeq[] = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
  std::fwrite(enterSeq, 1, sizeof(enterSeq) - 1, stdout);
  std::fflush(stdout);
  return true;
}

void Terminal::leave() {
  if (!active_) return;
  active_ = false;
  const char leaveSeq[] = "\x1b[0m\x1b[?25h\x1b[?1049l";
  std::fwrite(leaveSeq, 1, sizeof(leaveSeq) - 1, stdout);
  std::fflush(stdout);
#if defined(_WIN32)
  if (haveModes_) {
    SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), savedInMode_);
    SetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), savedOutMode_);
    SetConsoleCtrlHandler(onCtrl, FALSE);
  }
#else
  if (savedTermios_) {
    tcsetattr(STDIN_FILENO, TCSANOW, static_cast<termios*>(savedTermios_));
    delete static_cast<termios*>(savedTermios_);
    savedTermios_ = nullptr;
    gSaved = nullptr;
  }
  std::signal(SIGINT, SIG_DFL);
  std::signal(SIGTERM, SIG_DFL);
  std::signal(SIGWINCH, SIG_DFL);
#endif
}

Size Terminal::size() const { return terminalSize(); }

void Terminal::draw(const Grid& g, bool color) {
  if (!active_) return;
  std::string out = "\x1b[H";
  Attr cur{};
  bool haveCur = false;
  for (int y = 0; y < g.h; ++y) {
    if (y) out += "\r\n";
    for (int x = 0; x < g.w; ++x) {
      const Cell& c = g.at(x, y);
      if (c.glyph.empty()) continue;
      if (!haveCur || !(c.attr == cur)) { out += sgrFor(c.attr, color); cur = c.attr; haveCur = true; }
      out += c.glyph;
    }
  }
  out += "\x1b[0m";
  std::fwrite(out.data(), 1, out.size(), stdout);
  std::fflush(stdout);
}

Key Terminal::readKey() {
  for (;;) {
#if defined(_WIN32)
    if (gInterrupted) { gInterrupted = false; return Key{Key::Type::CtrlC, 0}; }
    Size now = size();
    if ((now.cols != lastSize_.cols || now.rows != lastSize_.rows) && now.cols > 0) { lastSize_ = now; return Key{Key::Type::Resize, 0}; }
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (WaitForSingleObject(in, 100) != WAIT_OBJECT_0) continue;
    char bytes[64]{}; DWORD got = 0;
    if (!ReadFile(in, bytes, sizeof(bytes), &got, nullptr) || got == 0) continue;
    inputTail_.append(bytes, got);
#else
    if (gInterrupted) { gInterrupted = 0; return Key{Key::Type::CtrlC, 0}; }
    if (gResized) {
      gResized = 0; lastSize_ = size();
      return Key{Key::Type::Resize, 0};
    }
    Size now = size();
    if ((now.cols != lastSize_.cols || now.rows != lastSize_.rows) && now.cols > 0) { lastSize_ = now; return Key{Key::Type::Resize, 0}; }
    if (inputTail_.empty()) {
      pollfd pfd{STDIN_FILENO, POLLIN, 0};
      if (poll(&pfd, 1, 100) <= 0) continue;
      char bytes[64];
      ssize_t got = ::read(STDIN_FILENO, bytes, sizeof(bytes));
      if (got <= 0) continue;
      inputTail_.append(bytes, static_cast<size_t>(got));
    }
#endif
    // Parse one key from inputTail_.
    unsigned char c = static_cast<unsigned char>(inputTail_[0]);
    auto consume = [&](size_t n) { inputTail_.erase(0, n); };
    if (c == 0x1b) {
      if (inputTail_.size() == 1) {
#if defined(_WIN32)
        // No follower yet: treat as Escape (a short wait already happened in ReadFile).
        consume(1); return Key{Key::Type::Esc, 0};
#else
        // Wait briefly for the rest of an escape sequence before calling it Escape.
        pollfd pfd{STDIN_FILENO, POLLIN, 0};
        if (poll(&pfd, 1, 25) > 0) {
          char bytes[32]; ssize_t got = ::read(STDIN_FILENO, bytes, sizeof(bytes));
          if (got > 0) { inputTail_.append(bytes, static_cast<size_t>(got)); continue; }
        }
        consume(1); return Key{Key::Type::Esc, 0};
#endif
      }
      std::string t = inputTail_;
      if (t.rfind("\x1b[A", 0) == 0) { consume(3); return {Key::Type::Up, 0}; }
      if (t.rfind("\x1b[B", 0) == 0) { consume(3); return {Key::Type::Down, 0}; }
      if (t.rfind("\x1b[C", 0) == 0) { consume(3); return {Key::Type::Right, 0}; }
      if (t.rfind("\x1b[D", 0) == 0) { consume(3); return {Key::Type::Left, 0}; }
      if (t.rfind("\x1b[Z", 0) == 0) { consume(3); return {Key::Type::BackTab, 0}; }
      if (t.rfind("\x1bOP", 0) == 0 || t.rfind("\x1b[11~", 0) == 0) { consume(t[1] == 'O' ? 3 : 5); return {Key::Type::F1, 0}; }
      if (t.rfind("\x1bOA", 0) == 0) { consume(3); return {Key::Type::Up, 0}; }
      if (t.rfind("\x1bOB", 0) == 0) { consume(3); return {Key::Type::Down, 0}; }
      if (t.rfind("\x1bOC", 0) == 0) { consume(3); return {Key::Type::Right, 0}; }
      if (t.rfind("\x1bOD", 0) == 0) { consume(3); return {Key::Type::Left, 0}; }
      if (t.rfind("\x1b[3~", 0) == 0) { consume(4); return {Key::Type::Delete, 0}; }
      if (t.size() >= 3 && t[1] == '[') {
        // An unknown CSI sequence: drop up to its final byte.
        size_t i = 2; while (i < t.size() && !(t[i] >= '@' && t[i] <= '~')) ++i;
        consume(i < t.size() ? i + 1 : t.size());
        continue;
      }
      consume(1); return Key{Key::Type::Esc, 0};
    }
    if (c == '\r' || c == '\n') { consume(1); return {Key::Type::Enter, 0}; }
    if (c == '\t') { consume(1); return {Key::Type::Tab, 0}; }
    if (c == 0x03) { consume(1); return {Key::Type::CtrlC, 0}; }
    if (c == 0x7f || c == 0x08) { consume(1); return {Key::Type::Backspace, 0}; }
    size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (inputTail_.size() < n) n = inputTail_.size();
    std::string glyph = inputTail_.substr(0, n);
    consume(n);
    return Key{Key::Type::Char, decodeUtf8(glyph)};
  }
}

}  // namespace opensurface_cli::tui
