// stream_test — the console echo of `--stream` (cli/stream_echo.*). No display, no network, no key.
//
// The echo writes each text chunk to a FILE* as it arrives, between a header line and a footer line
// "N chunks, M bytes, first chunk after T ms". The text between the two must be, byte for byte, the
// concatenation of the chunks it was given, however they were cut.
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "stream_echo.hpp"
#include "term.hpp"

using namespace opensurface_cli;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}

static std::string slurp(std::FILE* f) {
  std::rewind(f);
  std::string out;
  char buf[4096];
  for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
  return out;
}

struct Parts {
  std::string header, body, footer;
  bool ok = false;
};
// Splits "<header>\n<body><footer>\n": the header and the footer are the first and the last line.
static Parts split(const std::string& all) {
  Parts p;
  const size_t headerEnd = all.find('\n');
  if (headerEnd == std::string::npos || all.empty() || all.back() != '\n') return p;
  const size_t footerStart = all.rfind('\n', all.size() - 2);
  if (footerStart == std::string::npos || footerStart < headerEnd) return p;
  p.header = all.substr(0, headerEnd);
  p.body = all.substr(headerEnd + 1, footerStart - headerEnd);  // includes the newline before the footer
  p.footer = all.substr(footerStart + 1, all.size() - footerStart - 2);
  p.ok = true;
  return p;
}
// The text the caller gave: the body, minus the one newline the footer may have added.
static bool bodyIs(const Parts& p, const std::string& text) {
  return p.body == text || (!text.empty() && text.back() != '\n' && p.body == text + "\n");
}

struct Run {
  std::FILE* file = std::tmpfile();
  double now = 0;
  StreamEcho echo;
  explicit Run(bool sanitize = false, term::Style style = {})
      : echo(file, style, sanitize, [this] { return now; }) {}
  ~Run() { std::fclose(file); }
};

int main() {
  // The text, byte for byte.
  {
    Run run;
    run.echo.begin("response stream");
    run.now = 10;
    for (const char* piece : {"root = Stack([", "Text(\"Hi\")", "])\n"}) run.echo.chunk(piece);
    run.echo.end();
    const Parts p = split(slurp(run.file));
    check(p.ok && bodyIs(p, "root = Stack([Text(\"Hi\")])\n"), "the console text is the concatenation of the chunks");
    check(p.header == "--- response stream ---", "header: " + p.header);
    check(p.footer == "--- 3 chunks, 27 bytes, first chunk after 10 ms ---", "footer: " + p.footer);
  }

  // A fake stream cut at random places, with and without a final newline, with multi-byte text.
  {
    std::mt19937 rng(12345);
    const std::string corpus =
        "root = Stack([Text(\"H\xC3\xA9llo \xE2\x9C\x93 \xE4\xB8\x96\xE7\x95\x8C \xF0\x9F\x98\x80\", \"heading\"),\n"
        "  Tag(\"ok\", \"green\"), Text(\"a\\tb  trailing  spaces   \")], \"column\")";
    int bad = 0;
    size_t chunks = 0;
    for (int round = 0; round < 300; ++round) {
      const std::string text = round % 2 ? corpus + "\n" : corpus;
      Run run;
      run.echo.begin("response stream");
      size_t at = 0, given = 0, bytes = 0;
      while (at < text.size()) {
        const size_t n = std::min<size_t>(1 + rng() % 17, text.size() - at);  // raw bytes: may cut a character
        run.echo.chunk(std::string_view(text).substr(at, n));
        at += n;
        ++given;
        bytes += n;
      }
      run.echo.end();
      const Parts p = split(slurp(run.file));
      const std::string expected = "--- " + std::to_string(given) + " chunks, " + std::to_string(bytes) +
                                   " bytes, first chunk after 0 ms ---";
      if (!p.ok || !bodyIs(p, text) || p.footer != expected) ++bad;
      chunks += given;
    }
    check(bad == 0, "300 random chunkings (" + std::to_string(chunks) + " chunks): the text is identical byte for byte");
  }

  // Timing, counting and empty cases.
  {
    Run run;
    run.now = 100;
    run.echo.begin("t");
    run.now = 350;
    run.echo.chunk("a");
    run.now = 900;
    run.echo.chunk("");  // nothing received: not a chunk
    run.echo.chunk("bc");
    run.echo.end();
    const Parts p = split(slurp(run.file));
    check(p.footer == "--- 2 chunks, 3 bytes, first chunk after 250 ms ---", "the first chunk is timed from the header, empty ones are not counted: " + p.footer);
    Run empty;
    empty.echo.begin("t");
    empty.echo.end();
    check(split(slurp(empty.file)).footer == "--- 0 chunks, 0 bytes, no chunk received ---", "an answer without text says so");
    Run again;
    again.echo.begin("one");
    again.echo.chunk("x\n");
    again.echo.end();
    again.echo.end();  // a second end() writes nothing
    again.echo.begin("two");
    again.echo.chunk("yz");
    again.echo.end();
    const std::string all = slurp(again.file);
    check(all == "--- one ---\nx\n--- 1 chunks, 2 bytes, first chunk after 0 ms ---\n--- two ---\nyz\n"
                 "--- 1 chunks, 2 bytes, first chunk after 0 ms ---\n",
          "two streams in a row are two framed blocks; a second end() is silent");
  }

  // The footer starts on its own line.
  {
    Run run;
    run.echo.begin("t");
    run.echo.chunk("no newline at the end");
    run.echo.end();
    const std::string all = slurp(run.file);
    check(all.find("end\n--- 1 chunks") != std::string::npos, "a newline separates the text from the footer when it lacks one");
  }

  // Style: colour only on the header and the footer, never on the text.
  {
    term::Style color;
    color.color = true;
    Run run(false, color);
    run.echo.begin("t");
    run.echo.chunk("plain text");
    run.echo.end();
    const std::string all = slurp(run.file);
    const size_t text = all.find("plain text");
    check(all.find("\x1b[2m--- t ---\x1b[0m\n") == 0 && all.find("\x1b[", text) > all.find("plain text\n") &&
              all.substr(text, 11) == "plain text\n",
          "with colour, the header and the footer are dimmed and the text is not");
    Run plain;
    plain.echo.begin("t");
    plain.echo.chunk("plain text");
    plain.echo.end();
    check(slurp(plain.file).find('\x1b') == std::string::npos, "without colour (NO_COLOR, a pipe, a file) there is no escape sequence");
  }

  // A terminal: control characters in a model answer must not drive it.
  {
    Run raw(false);
    raw.echo.begin("t");
    raw.echo.chunk("a\x1b[31mred\x07\r\n");
    raw.echo.end();
    check(slurp(raw.file).find("a\x1b[31mred\x07\r\n") != std::string::npos, "not a terminal: the bytes are written untouched");

    Run tty(true);
    tty.echo.begin("t");
    tty.echo.chunk("a\x1b[31mred\x07 ok\tTab\r\n");
    tty.echo.chunk("x\xC2");        // a C1 control (U+009B, CSI) cut between two chunks
    tty.echo.chunk("\x9B" "2Jy");
    tty.echo.chunk("\xC3\xA9\xC2");  // an accent, and a lead byte that is not a control
    tty.echo.chunk("\xA9 end\n");
    tty.echo.end();
    const Parts p = split(slurp(tty.file));
    check(p.ok && p.body == "a^[[31mred^G ok\tTab^M\nx?2Jy\xC3\xA9\xC2\xA9 end\n",
          "on a terminal, C0 and C1 controls are shown as ^X or ?, tabs, newlines, text and accents are kept");
    check(p.body.find('\x1b') == std::string::npos && p.body.find("\xC2\x9B") == std::string::npos &&
              p.footer.find("5 chunks") != std::string::npos,
          "on a terminal, no ESC or CSI byte reaches the console; the counts are those of the received bytes");
  }

  std::printf("%s stream_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
