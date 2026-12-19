// help_test — the layout of the help pages at several terminal widths. No display, no network.
//
// What is checked, for each width: no line is longer than the width; a paragraph is wrapped greedily
// (a line breaks only when the next word would not fit), so a sentence is never cut into short
// fragments such as "chunk / and / byte counters"; no word is lost or reordered by the wrapping.
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "help.hpp"
#include "term.hpp"

using namespace opensurface_cli;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}

static std::vector<std::string> linesOf(const std::string& text) {
  std::vector<std::string> out;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) out.push_back(line);
  return out;
}
static std::vector<std::string> wordsOf(const std::string& text) {
  std::vector<std::string> out;
  std::istringstream in(text);
  for (std::string word; in >> word;) out.push_back(word);
  return out;
}
static std::string page(const std::string& command, int width) {
  std::ostringstream out;
  if (command.empty()) printHelp(out, term::Style{}, width);
  else printCommandHelp(out, term::Style{}, command, width);
  return out.str();
}

// The first paragraph after the Usage block of a command page (what the command does).
static std::vector<std::string> aboutOf(const std::string& text) {
  const auto lines = linesOf(text);
  size_t i = 0;
  while (i < lines.size() && lines[i] != "Usage") ++i;
  while (i < lines.size() && !lines[i].empty()) ++i;  // the usage lines
  while (i < lines.size() && lines[i].empty()) ++i;
  std::vector<std::string> out;
  for (; i < lines.size() && !lines[i].empty(); ++i) out.push_back(lines[i]);
  return out;
}

int main() {
  const std::vector<std::string> commands = {"demo", "pin", "run", "list", "unpin", "edit", "setup", "doctor", "reset", "--live"};
  const std::vector<int> widths = {60, 72, 80, 100, 120};

  bool fits = true;
  std::string offender;
  for (const int width : widths)
    for (const std::string& command : [&] { auto all = commands; all.push_back(""); return all; }())
      for (const std::string& line : linesOf(page(command, width)))
        if (static_cast<int>(line.size()) > width && fits) {
          fits = false;
          offender = std::to_string(width) + " columns, page '" + command + "': " + line;
        }
  check(fits, "no help line is longer than the terminal width (60, 72, 80, 100, 120)" +
                  (offender.empty() ? std::string() : " - " + offender));

  const std::string demoSentence =
      "Replays the OpenUI Lang stream of the playlist scenes (REPLAY badge) with chunk and byte counters. The "
      "system metrics shown are real. No network.";
  for (const int width : widths) {
    const std::string tag = "demo --help at " + std::to_string(width) + " columns: ";
    const auto about = aboutOf(page("demo", width));
    std::string joined;
    for (const auto& line : about) joined += (joined.empty() ? "" : " ") + line;
    check(joined == demoSentence, tag + "the paragraph holds every word, in order, once");

    bool greedy = true;
    for (size_t i = 0; i + 1 < about.size(); ++i) {
      const auto next = wordsOf(about[i + 1]);
      greedy = greedy && !next.empty() && about[i].size() + 1 + next.front().size() > static_cast<size_t>(width);
    }
    check(greedy, tag + "a line breaks only when the next word would not fit");

    bool noFragment = true;
    for (size_t i = 0; i + 1 < about.size(); ++i) noFragment = noFragment && about[i].size() >= static_cast<size_t>(width) / 2;
    check(noFragment, tag + "no line but the last is short (no one-word orphan such as \"and\")");
    bool onlyWord = true;
    for (size_t i = 0; i + 1 < about.size(); ++i) onlyWord = onlyWord && wordsOf(about[i]).size() > 1;
    check(onlyWord, tag + "no line of the paragraph but the last is a single word");
  }

  // The same sentence reflows: a narrower terminal gives more lines, never fewer words per line than fit.
  check(aboutOf(page("demo", 60)).size() > aboutOf(page("demo", 120)).size(), "a narrower width gives more lines");

  // Every other paragraph of every page keeps its words too: the text of each page is the same words
  // whatever the width (only the line breaks move).
  bool sameWords = true;
  for (const std::string& command : [&] { auto all = commands; all.push_back(""); return all; }()) {
    const auto reference = wordsOf(page(command, 120));
    for (const int width : {60, 72, 80, 100})
      if (wordsOf(page(command, width)) != reference) {
        sameWords = false;
        std::printf("  words differ: page '%s' at %d columns\n", command.c_str(), width);
      }
  }
  check(sameWords, "every page has the same words at every width");

  // A table row keeps its description beside its name; the description wraps under itself.
  {
    const auto lines = linesOf(page("--live", 60));
    size_t timeoutRow = 0;
    for (size_t i = 0; i < lines.size(); ++i)
      if (lines[i].rfind("  --timeout N", 0) == 0) timeoutRow = i;
    check(timeoutRow != 0 && lines[timeoutRow].find("  ", 15) != std::string::npos,
          "--live --help at 60 columns lists --timeout N with its description");
    bool hung = true;
    const size_t indent = lines[timeoutRow].find_first_not_of(' ', 15);
    for (size_t i = timeoutRow + 1; i < lines.size() && !lines[i].empty() && lines[i].rfind("  --", 0) != 0; ++i)
      hung = hung && lines[i].find_first_not_of(' ') == indent;
    check(indent != std::string::npos && hung, "a wrapped option description lines up under its first line");
  }

  // The new options are documented where they apply.
  check(page("--live", 80).find("--stream") != std::string::npos && page("--live", 80).find("--timeout N") != std::string::npos &&
            page("--live", 80).find("llm.idle_timeout_seconds") != std::string::npos &&
            page("--live", 80).find("1 to 600") != std::string::npos,
        "--live --help documents --stream, --timeout N, the setting and its range");
  check(page("demo", 80).find("--stream") != std::string::npos, "demo --help documents --stream");
  check(page("edit", 80).find("--timeout N") != std::string::npos, "edit --help documents --timeout N");
  check(page("setup", 80).find("idle timeout") != std::string::npos, "setup --help mentions the idle timeout");
  check(page("doctor", 80).find("idle timeout") != std::string::npos, "doctor --help mentions the idle timeout");
  check(page("--live", 80).find("\x1b") == std::string::npos, "a plain style writes no escape sequence");

  std::printf("%s help_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
