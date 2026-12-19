// term — how text may look on the stream it goes to: color only on a terminal (and never with
// NO_COLOR or TERM=dumb), non-ASCII glyphs only when the terminal reads UTF-8.
#pragma once

#include <cstdio>
#include <string>
#include <string_view>

namespace opensurface_cli::term {

enum class Tone { Heading, Ok, Warn, Fail, Dim };

struct Style {
  bool color = false;
  bool unicode = false;
  std::string paint(Tone tone, std::string_view text) const;
  const char* dash() const { return unicode ? "\xE2\x80\x94" : "-"; }
};

// `noColor` is the value of NO_COLOR and `termName` that of TERM (nullptr when unset).
Style styleFor(bool terminal, const char* noColor, const char* termName, bool utf8);
// POSIX rule: the first non-empty of LC_ALL, LC_CTYPE and LANG names the character set.
bool utf8Locale(const char* lcAll, const char* lcCtype, const char* lang);
// The style of stdout or stderr. On a Windows console this turns ANSI sequences on, and gives no
// color when the console refuses them.
Style styleOf(std::FILE* stream);
// True when `stream` is an interactive terminal (a console on Windows).
bool isTerminal(std::FILE* stream);
// The width in columns that text written to `stream` may use: the width of the terminal, kept between
// 60 and 100, and 80 when the stream is not a terminal or its width is unknown.
int columnsOf(std::FILE* stream);
// The rule behind columnsOf, for tests: 0 or less (unknown) gives 80.
int clampColumns(int reported);

}  // namespace opensurface_cli::term
