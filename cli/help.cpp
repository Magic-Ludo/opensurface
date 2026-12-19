#include "help.hpp"

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

#include "../host/modules.hpp"

namespace opensurface_cli {
namespace {

using Row = std::pair<const char*, const char*>;  // what to type, what it does

struct Page {
  const char* command;
  std::vector<const char*> usage;
  std::vector<const char*> about;  // consecutive lines form one paragraph; "" starts the next one
  std::vector<Row> env;            // environment variables, printed under "Environment"
  std::vector<Row> options;
  std::vector<const char*> examples;
  std::vector<Row> exits;
};

const Row kLibrary{"--library FILE", "Component library (alias --lib)"};
const Row kScale{"--scale X", "Display scale (else OPENSURFACE_SCALE, config, auto)"};
const Row kFrame{"--system-frame", "Window-manager border (automatic under WSL)"};
const Row kNoFrame{"--no-system-frame", "Refuse that border"};
const Row kTimeout{"--timeout N",
                   "Seconds without data before giving up, 1 to 600 (else llm.idle_timeout_seconds, default 30)"};

const std::vector<Page>& pages() {
  static const std::vector<Page> kPages = {
      {"demo",
       {"opensurface demo [scene] [options]", "opensurface demo --selftest [scene]",
        "opensurface demo --selftest-core [scene]"},
       {"Replays the OpenUI Lang stream of the playlist scenes (REPLAY badge) with chunk and",
        "byte counters. The system metrics shown are real. No network.", "",
        "Keys: Space pause, R replay, N next scene, P previous scene, + and - speed."},
       {},
       {{"--seed N", "Seed of the random chunking"},
        {"--chunk MIN:MAX", "Chunk sizes of the replayed stream (default 8:32)"},
        {"--speed x0.25..x8", "Start speed: x0.25 x0.5 x1 x2 x4 x8 (x1 = about 200 bytes/s)"},
        {"--scenes DIR", "Folder of the scenes (its playlist.json is used when present)"},
        {"--playlist FILE", "Play the scenes listed in that playlist file"},
        {"--no-playlist", "Play every scene folder in name order instead"},
        kLibrary,
        kScale,
        {"--stream", "Write the replayed source text to stderr as it streams, with chunk and byte counts"},
        {"--selftest", "Check the rendering (needs a display)"},
        {"--selftest-core", "Check the parsing only (no display)"}},
       {"opensurface demo", "opensurface demo system-monitor --speed x2", "opensurface demo --stream"},
       {}},
      {"pin",
       {"opensurface pin <scene|file.oui|file.owidget> [options]"},
       {"Saves the widget in the config directory, then opens it in a window of its own",
        "(a separate process). No network."},
       {},
       {{"--scenes DIR", "Folder of the scenes"}, kLibrary, kScale, kFrame, kNoFrame},
       {"opensurface pin 01-system-monitor", "opensurface pin my-widget.oui --scale 1.5"},
       {}},
      {"run",
       {"opensurface run <file.owidget> [options]"},
       {"Reopens a saved widget. The file is checked every second and reloaded when it",
        "changes (typed input is lost). No network."},
       {},
       {kLibrary, kScale, kFrame, kNoFrame},
       {"opensurface run ~/.config/opensurface/widgets/NAME.owidget"},
       {}},
      {"list",
       {"opensurface list [--library FILE]"},
       {"Lists the pinned widgets: name, theme and request. No network."},
       {},
       {kLibrary},
       {"opensurface list"},
       {}},
      {"unpin",
       {"opensurface unpin <name|scene path|file.owidget>"},
       {"Deletes a pinned widget. A wrong name lists the valid ones. No network."},
       {},
       {},
       {"opensurface unpin 01-system-monitor"},
       {}},
      {"edit",
       {"opensurface edit <name> \"<instruction>\" [--library FILE] [--timeout N]"},
       {"Asks the model for a patch of the widget and validates it (one correction turn).",
        "The previous version is kept in <name>.owidget.bak. Nothing is written when the",
        "result is not valid, or when the answer breaks off."},
       {},
       {kLibrary, kTimeout},
       {"opensurface edit 01-system-monitor \"Add a disk gauge\""},
       {{"0", "Saved"},
        {"1", "Patch refused"},
        {"2", "Usage, widget or file"},
        {"3", "API key missing, or URL or header refused"},
        {"4-6", "The call failed (network, HTTP status or broken stream)"}}},
      {"setup",
       {"opensurface setup [--yes | --non-interactive] [--test-connection]"},
       {"Configures in 4 steps: language model (OpenRouter, a compatible URL or a local",
        "server, with the idle timeout), host tools, display, calendar. Writes config.json,",
        "never a key."},
       {},
       {{"--yes", "Keep the current values and ask nothing"},
        {"--non-interactive", "Same as --yes"},
        {"--test-connection", "Test the model and enabled connectors"}},
       {"opensurface setup", "opensurface setup --yes"},
       {{"0", "Configuration written"}, {"1", "Cancelled or not written"}, {"2", "Usage"}}},
      {"doctor",
       {"opensurface doctor [--test-connection]"},
       {"Checks every module and prints one row each: OK, WARN or FAIL, with a repair",
        "line under each failure, then shows the LLM idle timeout. Changes nothing."},
       {},
       {{"--test-connection", "Test the connections of enabled connectors"}},
       {"opensurface doctor", "opensurface doctor --test-connection"},
       {{"0", "No failure (warnings allowed)"}, {"1", "At least one failure"}, {"2", "Usage"}}},
      {"reset",
       {"opensurface reset <module | --all | --failed> [--widgets] [--yes]"},
       {"Restores each selected module's configuration defaults.",
        "Environment variables are never changed."},
       {},
       {{"--all", "Every module"},
        {"--failed", "Only the modules that fail in doctor"},
        {"--widgets", "Also delete the pinned .owidget files (listed first)"},
        {"--yes", "Do not ask for confirmation"}},
       {"opensurface reset display", "opensurface reset --failed --yes"},
       {{"0", "Done"}, {"1", "Cancelled or failed"}, {"2", "Usage"}}},
      {"--live",
       {"opensurface \"<request>\" --live [options]"},
       {"Streams a widget into a window that stays a conversation: an action of the",
        "widget is sent back to the model. Uses the network through curl.", "",
        "A request waits up to 10 s to connect, then lives as long as data keeps arriving:",
        "it stops after N seconds without one byte (an SSE comment counts), and never lasts",
        "more than 600 s. N is llm.idle_timeout_seconds, a whole number from 1 to 600",
        "(default 30): set it in opensurface setup, or for one run with --timeout N."},
       {{"OPENSURFACE_LLM_API_KEY", "API key, from the environment only"},
        {"OPENROUTER_API_KEY", "Fallback, read for openrouter.ai and no other host"},
        {"OPENSURFACE_LLM_API_URL", "Wins over the configured URL"},
        {"OPENSURFACE_LLM_MODEL", "Wins over the configured model"}},
       {kLibrary,
        kScale,
        kFrame,
        kNoFrame,
        kTimeout,
        {"--stream", "Write the model's text to stderr as it arrives, with chunk and byte counts"}},
       {"opensurface \"A system monitor\" --live", "opensurface \"A clock\" --live --stream"},
       {{"0", "Window closed"},
        {"2", "Usage or library"},
        {"3", "API key missing, or URL or header refused"},
        {"4-6", "The first call failed (network, HTTP status, idle timeout or broken stream)"}}},
  };
  return kPages;
}

const Page* pageOf(const std::string& command) {
  for (const auto& p : pages())
    if (command == p.command) return &p;
  return nullptr;
}

void heading(std::ostream& out, const term::Style& style, const char* text) {
  out << "\n" << style.paint(term::Tone::Heading, text) << "\n";
}

// `text` cut into lines of at most `available` characters, breaking only at spaces (greedy: a line is
// filled while the next word fits). A word longer than a line stands alone on its own line.
std::vector<std::string> wrapped(std::string_view text, std::size_t available) {
  std::vector<std::string> lines;
  std::string line;
  while (!text.empty()) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    const auto end = text.find(' ');
    const std::string_view word = text.substr(0, end);
    if (!line.empty() && line.size() + 1 + word.size() > available) {
      lines.push_back(std::move(line));
      line.clear();
    }
    line += (line.empty() ? "" : " ");
    line += word;
    text.remove_prefix(end == text.npos ? text.size() : end);
  }
  if (!line.empty()) lines.push_back(std::move(line));
  return lines;
}

// Writes `text` after `indent` columns that the caller has already written; the continuation lines
// start under it. `width` is the whole line width.
void wrappedLine(std::ostream& out, std::string_view text, std::size_t indent, std::size_t width) {
  const std::size_t available = indent < width ? width - indent : width;
  const auto lines = wrapped(text, available);
  if (lines.empty()) out << '\n';
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (i) out << std::string(indent, ' ');
    out << lines[i] << '\n';
  }
}

void rows(std::ostream& out, const std::vector<Row>& list, std::size_t column, std::size_t width) {
  for (const auto& [left, right] : list) {
    const std::string_view name = left;
    const std::size_t indent = 2 + std::max(column, name.size() + 1);
    out << "  " << name << std::string(indent - 2 - name.size(), ' ');
    wrappedLine(out, right, indent, width);
  }
}

// Usage and example lines are commands: they wrap only when they must, under a hanging indent of 6.
void lines(std::ostream& out, const std::vector<const char*>& list, std::size_t width) {
  for (const char* line : list) {
    if (!*line) {
      out << "\n";
      continue;
    }
    const auto first = wrapped(line, width - 2);
    out << "  " << first.front() << "\n";
    if (first.size() == 1) continue;
    const std::string_view rest = std::string_view(line).substr(first.front().size());
    for (const auto& more : wrapped(rest, width - 6)) out << "      " << more << "\n";
  }
}

// Paragraphs: consecutive lines are one paragraph, an empty line starts the next.
void paragraphs(std::ostream& out, const std::vector<const char*>& list, std::size_t width) {
  std::string paragraph;
  auto flush = [&] {
    if (!paragraph.empty()) wrappedLine(out, paragraph, 0, width);
    paragraph.clear();
  };
  for (const char* line : list) {
    if (!*line) {
      flush();
      out << "\n";
      continue;
    }
    paragraph += (paragraph.empty() ? "" : " ");
    paragraph += line;
  }
  flush();
}

void printModules(std::ostream& out, const term::Style& style, std::size_t width) {
  heading(out, style, "Modules");
  for (const auto& module : opensurface::host::moduleRegistry())
    rows(out, {{module.id.c_str(), module.description.c_str()}}, 17, width);
}

constexpr std::size_t kColumn = 25;  // where the descriptions of the general page start

std::size_t widthOf(int columns) { return columns < 40 ? 40 : static_cast<std::size_t>(columns); }

}  // namespace

bool hasHelpPage(const std::string& command) { return pageOf(command) != nullptr; }

void printHelp(std::ostream& out, const term::Style& style, int columns) {
  const std::size_t width = widthOf(columns);
  out << style.paint(term::Tone::Heading, "OpenSurface") << " " << style.dash()
      << " native C++/FLTK widgets from OpenUI Lang\n";
  heading(out, style, "Usage");
  lines(out, {"opensurface <command> [arguments] [options]", "opensurface \"<request>\" --live [options]"}, width);
  heading(out, style, "Widgets (no network)");
  rows(out,
       {{"demo [scene]", "Replay the example scenes (REPLAY badge)"},
        {"pin <scene|file>", "Save a widget and open it in its own window"},
        {"run <file.owidget>", "Reopen a saved widget"},
        {"list", "List the pinned widgets"},
        {"unpin <name>", "Delete a pinned widget"}},
       kColumn, width);
  heading(out, style, "Language model (network, through curl)");
  rows(out,
       {{"\"<request>\" --live", "Stream a new widget into a conversation window"},
        {"edit <name> \"<change>\"", "Patch a pinned widget, validated before saving"}},
       kColumn, width);
  heading(out, style, "Configuration");
  rows(out,
       {{"setup", "Guided configuration in 4 steps"},
        {"doctor", "Check the configuration, with repair hints"},
        {"reset", "Restore modules to their defaults"}},
       kColumn, width);
  printModules(out, style, width);
  heading(out, style, "Options");
  rows(out,
       {kLibrary,
        {"--scale X", "Display scale, e.g. 1.5"},
        {"--system-frame", "Window-manager border (--no-system-frame refuses it)"},
        {"--timeout N", "Idle timeout of the model, 1 to 600 s (--live, edit)"},
        {"--stream", "Show the text as it streams, on stderr (--live, demo)"},
        {"-h, --help", "This help, or the help of one command"}},
       kColumn, width);
  heading(out, style, "Examples");
  lines(out, {"opensurface demo", "opensurface pin 01-system-monitor", "opensurface \"A system monitor\" --live",
              "opensurface edit 01-system-monitor \"Add a disk gauge\"", "opensurface edit --help"},
        width);
  out << "\n";
  paragraphs(out,
             {"The API key is read from the environment variable OPENSURFACE_LLM_API_KEY (for openrouter.ai only, "
              "OPENROUTER_API_KEY is the fallback)."},
             width);
}

void printCommandHelp(std::ostream& out, const term::Style& style, const std::string& command, int columns) {
  const Page* page = pageOf(command);
  if (!page) return printHelp(out, style, columns);
  const std::size_t width = widthOf(columns);
  out << style.paint(term::Tone::Heading, "Usage") << "\n";
  lines(out, page->usage, width);
  out << "\n";
  paragraphs(out, page->about, width);
  if (!page->env.empty()) {
    std::size_t column = 0;
    for (const auto& variable : page->env) column = std::max(column, std::string(variable.first).size() + 2);
    out << "\n";
    rows(out, page->env, column, width);
  }
  if (command == "doctor" || command == "setup" || command == "reset") printModules(out, style, width);
  std::size_t column = 0;
  for (const auto& option : page->options) column = std::max(column, std::string(option.first).size() + 2);
  if (!page->options.empty()) {
    heading(out, style, "Options");
    rows(out, page->options, column, width);
  }
  heading(out, style, "Examples");
  lines(out, page->examples, width);
  if (!page->exits.empty()) {
    heading(out, style, "Exit codes");
    rows(out, page->exits, 5, width);
  }
}

}  // namespace opensurface_cli
