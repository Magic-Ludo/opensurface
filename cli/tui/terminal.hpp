// tui/terminal - the terminal layer: raw mode, alternate screen, hidden cursor and guaranteed restore.
// POSIX uses termios; Windows enables virtual-terminal processing on output AND input.
// No external dependency.
#pragma once
#include <cstdio>
#include <string>

#include "grid.hpp"
#include "model.hpp"

namespace opensurface_cli::tui {

struct Size { int cols = 0; int rows = 0; };

bool streamIsTerminal(std::FILE* stream);
Size terminalSize();  // 0x0 when unknown
// The start gate of the full-screen UI: a terminal, not TERM=dumb, at least 80x24.
bool shouldUseTui(bool stdinTerminal, bool stdoutTerminal, const char* termName, Size size);
bool localeIsUtf8();  // LC_ALL, then LC_CTYPE, then LANG (Windows: console output code page)
bool noColorSet();    // NO_COLOR present and non-empty

// One terminal session. enter() switches to the alternate screen in raw mode; the destructor,
// leave() and the signal path restore the previous state. readKey() parses escape sequences
// (arrows, Tab/Shift-Tab, F1) and returns Key::Type::Resize when the size changed.
class Terminal {
 public:
  Terminal();
  ~Terminal();
  Terminal(const Terminal&) = delete;
  Terminal& operator=(const Terminal&) = delete;

  bool enter();
  void leave();
  bool active() const { return active_; }
  Size size() const;
  void draw(const Grid& g, bool color);
  Key readKey();  // blocking, with a short poll so resize and signals are noticed

 private:
  bool active_ = false;
  Size lastSize_{};
  std::string inputTail_;
#if defined(_WIN32)
  unsigned long savedInMode_ = 0;
  unsigned long savedOutMode_ = 0;
  bool haveModes_ = false;
#else
  void* savedTermios_ = nullptr;  // struct termios, owned
#endif
};

}  // namespace opensurface_cli::tui
