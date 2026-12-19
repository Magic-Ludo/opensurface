#include "term.hpp"

#include <cctype>
#include <cstdlib>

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
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace opensurface_cli::term {

std::string Style::paint(Tone tone, std::string_view text) const {
  if (!color) return std::string(text);
  const char* code = tone == Tone::Heading ? "1"
                     : tone == Tone::Ok    ? "32"
                     : tone == Tone::Warn  ? "33"
                     : tone == Tone::Fail  ? "31"
                                           : "2";
  return std::string("\x1b[") + code + "m" + std::string(text) + "\x1b[0m";
}

Style styleFor(bool terminal, const char* noColor, const char* termName, bool utf8) {
  Style s;
  s.unicode = utf8;
  // no-color.org: any non-empty value of NO_COLOR.
  s.color = terminal && !(noColor && *noColor) && !(termName && std::string_view(termName) == "dumb");
  return s;
}

bool utf8Locale(const char* lcAll, const char* lcCtype, const char* lang) {
  for (const char* value : {lcAll, lcCtype, lang}) {
    if (!value || !*value) continue;
    std::string s;
    for (const char* c = value; *c; ++c)
      if (*c != '-') s += static_cast<char>(std::tolower(static_cast<unsigned char>(*c)));
    return s.find("utf8") != std::string::npos;
  }
  return false;
}

Style styleOf(std::FILE* stream) {
#if defined(_WIN32)
  const int fd = _fileno(stream);
  const HANDLE handle = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
  DWORD mode = 0;
  const bool console = _isatty(fd) && GetConsoleMode(handle, &mode);
  const bool ansi = console && SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
  return styleFor(ansi, std::getenv("NO_COLOR"), std::getenv("TERM"),
                  console && GetConsoleOutputCP() == CP_UTF8);
#else
  return styleFor(isatty(fileno(stream)) != 0, std::getenv("NO_COLOR"), std::getenv("TERM"),
                  utf8Locale(std::getenv("LC_ALL"), std::getenv("LC_CTYPE"), std::getenv("LANG")));
#endif
}

bool isTerminal(std::FILE* stream) {
#if defined(_WIN32)
  return _isatty(_fileno(stream)) != 0;
#else
  return isatty(fileno(stream)) != 0;
#endif
}

int clampColumns(int reported) {
  if (reported <= 0) return 80;
  return reported < 60 ? 60 : reported > 100 ? 100 : reported;
}

int columnsOf(std::FILE* stream) {
#if defined(_WIN32)
  const int fd = _fileno(stream);
  CONSOLE_SCREEN_BUFFER_INFO info;
  if (_isatty(fd) && GetConsoleScreenBufferInfo(reinterpret_cast<HANDLE>(_get_osfhandle(fd)), &info))
    return clampColumns(info.srWindow.Right - info.srWindow.Left + 1);
  return 80;
#else
  struct winsize size{};
  if (isatty(fileno(stream)) && ioctl(fileno(stream), TIOCGWINSZ, &size) == 0) return clampColumns(size.ws_col);
  return 80;
#endif
}

}  // namespace opensurface_cli::term
