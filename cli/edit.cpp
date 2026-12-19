// edit — see edit.hpp. No shell, no execution: the LLM patch is only data.
#include "edit.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <vector>

#include "client.hpp"
#include "conversation.hpp"
#include "live.hpp"
#include "owidget.hpp"
#include "pin.hpp"

namespace fs = std::filesystem;

namespace {

using opensurface_cli::HostLibrary;
using opensurface_cli::kMaxReportedErrors;
using opensurface_cli::OWidget;
using opensurface_cli::PromptOptions;
using opensurface_cli::structuredError;

int editUsage() {
  std::fprintf(stderr, "usage: opensurface edit <name> \"<instruction>\" [--library FILE] [--timeout N]\n");
  return 2;
}

bool readFile(const fs::path& p, std::string& out) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

// Component types of a program.
void collectTypes(const openui::Value& v, std::set<std::string>& out, int depth = 0) {
  if (depth > 256) return;
  if (v.kind == openui::Kind::Comp) out.insert(v.s);
  if (v.arr)
    for (const auto& item : *v.arr) collectTypes(item, out, depth + 1);
  if (v.obj)
    for (const auto& field : *v.obj) collectTypes(field.second, out, depth + 1);
}

// Validates the LLM answer applied to `current`. Empty list => `next` is ready to save.
// Each entry is a structured error (language.md 8.3): a code and names, never a value of the program.
std::vector<openui::json> applyPatch(const HostLibrary& library, const PromptOptions& options,
                                     const OWidget& current, const std::string& reply, OWidget& next) {
  const openui::Library& lib = library.lib;
  std::vector<openui::json> errors;
  auto add = [&](const std::string& code, const std::string& statementId = {}, const std::string& component = {},
                 const std::string& path = {}) {
    openui::json e = structuredError(library.spec, options, code, statementId, component, path);
    if (errors.size() < kMaxReportedErrors && std::find(errors.begin(), errors.end(), e) == errors.end())
      errors.push_back(std::move(e));
  };

  const openui::Result patch = openui::parse(lib, reply);
  if (patch.statements.empty()) add("empty-patch");
  else if (patch.incomplete) add("incomplete");
  if (!errors.empty()) return errors;

  next = current;
  next.source = openui::mergePatch(current.source, openui::stripMessageMarkers(reply));
  if (next.source == openui::mergePatch(current.source, "")) add("no-change");
  else if (next.source.size() > opensurface_cli::kMaxSourceBytes) add("source-too-long");
  if (!errors.empty()) return errors;

  const openui::Result r = openui::parse(lib, next.source);
  for (const auto& e : r.errors) add(e.code, e.statementId, e.component, e.path);
  if (!r.hasRoot) add("no-root");
  for (const auto& name : r.unresolved) add("unresolved-reference", name);
  for (const auto& name : r.orphans) add("orphan-statement", name);
  if (r.incomplete) add("incomplete");

  // The parser does not know the tools: a Query to a missing tool would pass.
  auto patched = [&](const std::string& id) {
    return std::find(patch.statements.begin(), patch.statements.end(), id) != patch.statements.end();
  };
  for (const auto& q : r.queries)
    if (patched(q.id) && std::none_of(options.tools.begin(), options.tools.end(),
                                      [&](const auto& t) { return t.name == q.tool; }))
      add("tool-not-found", q.id);
  for (const auto& m : r.mutations)
    if (patched(m.id)) add("tool-not-found", m.id);  // no writing tool exists
  // A component this client cannot draw must not be added by the patch.
  if (r.hasRoot) {
    std::set<std::string> before, after;
    const openui::Result old = openui::parse(lib, current.source);
    if (old.hasRoot) collectTypes(old.root, before);
    collectTypes(r.root, after);
    for (const auto& type : after)
      if (!before.count(type) && !options.client.components.empty() && !options.client.components.count(type))
        add("unsupported-component", {}, type);
  }
  if (!errors.empty()) return errors;

  // A redeclared or deleted $state: the saved value must not mask the new one.
  for (const auto& name : patch.statements) {
    if (name.empty() || name.front() != '$') continue;
    next.state.erase(name);
    next.state.erase(name.substr(1));
  }
  // Last gate: the same bounds and checks as when the file is read back.
  OWidget checked;
  std::string err;
  if (!opensurface_cli::parseOwidget(opensurface_cli::serializeOwidget(next), lib, checked, err))
    add("invalid-widget");
  return errors;
}

// Copies the old version into the single <file>.bak (write, then rename).
bool backup(const fs::path& file, const std::string& content, std::string& err) {
  const fs::path bak = file.string() + ".bak";
  const fs::path tmp = file.string() + ".bak.tmp";
  std::error_code ec;
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << content;
    f.flush();
    if (!f) {
      err = "cannot save the .bak copy";
      fs::remove(tmp, ec);
      return false;
    }
  }
  fs::rename(tmp, bak, ec);
  if (ec) {
    err = "cannot save the .bak copy: " + ec.message();
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

}  // namespace

int opensurfaceEdit(int argc, char** argv, const std::string& defaultLibraryPath,
                    const std::string& fixturesLibraryPath) {
  using namespace opensurface_cli;
  std::string libraryOverride;
  int timeoutOverride = 0;  // --timeout N: the idle timeout of this run, in seconds
  std::vector<std::string> args;
  for (int i = 0; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--timeout") {
      if (i + 1 >= argc || !parseIdleTimeout(argv[i + 1], timeoutOverride)) {
        std::fprintf(stderr, "opensurface edit: --timeout expects %s\n", idleTimeoutRule().c_str());
        return 2;
      }
      ++i;
    } else if ((a == "--library" || a == "--lib") && i + 1 < argc) libraryOverride = argv[++i];
    else if (!a.empty() && a.front() == '-') return editUsage();
    else args.push_back(a);
  }
  if (args.size() != 2 || args[1].empty()) return editUsage();
  const std::string& name = args[0];
  const std::string& instruction = args[1];
  auto refuse = [](const std::string& why, int code) {
    std::fprintf(stderr, "opensurface edit: %s\nopensurface edit: nothing was written\n", why.c_str());
    return code;
  };
  if (instruction.size() > kMaxPromptBytes) return refuse("instruction too long", 2);
  if (!isSafeWidgetName(name)) return refuse("invalid widget name (see opensurface list)", 2);

  const std::string dir = widgetsDir();
  if (dir.empty()) return refuse("config directory not found", 2);
  const fs::path file = fs::path(dir) / (name + ".owidget");
  std::error_code ec;
  if (!fs::is_regular_file(file, ec))
    return refuse("pinned widget not found: " + name + " (see opensurface list)", 2);

  std::string original, err;
  OWidget current;
  if (!readFile(file, original) || original.size() > kMaxOwidgetBytes)
    return refuse("widget unreadable: " + name, 2);
  Libraries libraries(defaultLibraryPath, fixturesLibraryPath, libraryOverride);
  const HostLibraryPtr library = libraries.forWidgetText(original, err);
  if (!library) return refuse(err, 2);
  if (!parseOwidget(original, library->lib, current, err)) return refuse(err, 2);
  if (current.name != name) return refuse("the widget name field differs from the file name", 2);

  const openui::json config = userConfig();
  LiveConfig endpoint = liveConfigFor(config);
  if (timeoutOverride > 0) endpoint.idleTimeoutSec = timeoutOverride;
  if (const std::string refusal = effectiveApiUrlRefusal(endpoint); !refusal.empty())
    return refuse(refusal, 3);
  const PromptOptions options = promptOptionsFor(*library, config, PromptMode::Edit);
  const std::string system = buildSystemPrompt(library->spec, options);
  const std::string request =
      "Current program:\n```openui\n" + openui::stripMessageMarkers(current.source) + "\n```\nRequest: " + instruction;

  std::vector<ChatMessage> messages{{"system", system}, {"user", request}};
  OWidget next;
  for (int attempt = 1;; ++attempt) {
    std::string reply;
    bool tooLong = false;
    const int rc = runLive(endpoint, messages,
                           [&](std::string_view delta) {
                             if (reply.size() + delta.size() > kMaxReplyBytes) tooLong = true;
                             else reply += delta;
                           },
                           err);
    if (rc != 0) return refuse(err, rc);
    const std::vector<openui::json> errors =
        tooLong ? std::vector<openui::json>{structuredError(library->spec, options, "reply-too-long")}
                : applyPatch(*library, options, current, reply, next);
    if (errors.empty()) break;
    if (attempt == 2) return refuse("patch refused after correction: " + errorSummary(errors), 1);
    std::fprintf(stderr, "opensurface edit: patch refused (%s), one correction is requested\n",
                 errorSummary(errors).c_str());
    messages.push_back({"assistant", modelText(reply)});
    messages.push_back({"user", "That patch was refused. Errors:\n" +
                                    openui::json(errors).dump(2, ' ', false, openui::json::error_handler_t::replace) +
                                    "\nSend a corrected, complete PATCH to apply to the current program above."});
  }

  std::string outPath;
  if (!backup(file, original, err)) return refuse(err, 2);
  if (!saveWidget(next, err, outPath)) return refuse(err, 2);
  std::printf("opensurface edit: %s updated (previous version: %s.bak)\n", name.c_str(),
              outPath.c_str());
  // `run` watches its file every second and reloads it (cli/pin.cpp).
  std::printf("opensurface edit: an open window of this widget reloads it within about a second "
              "(text typed in it is lost); if none is open: opensurface run %s\n",
              outPath.c_str());
  return 0;
}
