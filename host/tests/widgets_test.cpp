// Example widgets (examples/widgets/*.owidget): every file must load for `pin`, use only tools the host
// answers, show SAMPLE data while its connector is not configured, show the connector's data when it is,
// and never carry a URL. No display, no network: the connectors get a fake transport.
//
//   widgets_test [widgets directory]
#include <algorithm>
#include <atomic>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "connectors.hpp"
#include "library.hpp"
#include "modules.hpp"
#include "openui/core.hpp"
#include "owidget.hpp"
#include "pin.hpp"

#ifndef OPENSURFACE_SOURCE_DIR
#error "OPENSURFACE_SOURCE_DIR must be defined"
#endif
#ifndef CONNECTORS_TEST_DATA
#error "CONNECTORS_TEST_DATA must be defined"
#endif

namespace fs = std::filesystem;
using namespace opensurface::host;
using openui::json;

static int g_checks = 0, g_failed = 0;
static void check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failed;
    std::printf("FAIL: %s\n", what.c_str());
  }
}
static bool contains(const std::string& s, const std::string& n) { return s.find(n) != std::string::npos; }

static std::string readAll(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
static std::string data(const char* name) { return readAll(fs::path(CONNECTORS_TEST_DATA) / name); }

static std::string tempDir(const std::string& tag) {
  static int n = 0;
  const fs::path p = fs::temp_directory_path() / ("os-widgets-" + tag + "-" + std::to_string(std::rand()) + "-" + std::to_string(++n));
  fs::create_directories(p);
  return p.string();
}

// A fake transport: the connector data of tests/data, keyed by URL prefix.
static FetchFn fakeNet() {
  return [](const HttpRequest& req) {
    HttpResponse r;
    auto body = [&](const char* file) {
      r.status = 200;
      r.body = data(file);
      return r;
    };
    const std::string& u = req.url;
    if (u.rfind("https://geo.test/v1/search", 0) == 0) return body("geo.json");
    if (u.rfind("https://om.test/v1/forecast", 0) == 0) return body("forecast.json");
    if (u.rfind("https://news.test/", 0) == 0) return body("feed.rss");
    if (u.rfind("https://gh.test/o/r/releases.atom", 0) == 0) return body("releases.atom");
    if (u.rfind("https://gh.test/o/r/commits/main.atom", 0) == 0) return body("commits.atom");
    if (u.rfind("https://cal.test/", 0) == 0) return body("basic.ics");
    r.error = FetchError::Http;
    r.status = 404;
    r.message = "HTTP 404 (host: fake.test)";
    return r;
  };
}

static ConnectorEnv envFor(const std::string& dir, bool network) {
  ConnectorEnv e;
  e.configDir = dir;
  if (network) e.fetch = fakeNet();
  e.firstFetchGraceMs = 5000;
  e.getenv = [](const std::string& n) -> std::string {
    if (n == "NEWS_URL") return "https://news.test/feed";
    if (n == "CAL_URL") return "https://cal.test/private.ics";
    return {};
  };
  return e;
}

static json configuredConnectors() {
  return json{{"weather", {{"enabled", true}, {"city", "Testville"}, {"baseUrl", "https://om.test"}, {"geocodingBaseUrl", "https://geo.test"}}},
              {"news", {{"enabled", true}, {"urlEnv", "NEWS_URL"}}},
              {"github", {{"enabled", true}, {"repos", json::array({"o/r"})}, {"baseUrl", "https://gh.test"}}},
              {"calendar-link", {{"enabled", true}, {"urlEnv", "CAL_URL"}}},
              {"todo", {{"enabled", true}}},
              {"notes", {{"enabled", true}}}};
}

struct Loaded {
  std::string file;
  opensurface_cli::OWidget w;
  opensurface_cli::HostLibraryPtr lib;
};

// What the widget shows: the canonical JSON of its rendered tree (every text is in it).
static std::string shown(const openui::Session& s) { return openui::toJson(s.view().root).dump(); }

// The first Button of the rendered tree with this label (buttons inside @Each have no statement name).
static const openui::Value* findButton(const openui::Value& v, const std::string& label) {
  if (v.kind == openui::Kind::Comp && v.s == "Button") {
    const openui::Value* l = v.get("label");
    if (l && l->kind == openui::Kind::Str && l->s == label) return &v;
  }
  if (v.kind == openui::Kind::Arr && v.arr)
    for (const auto& c : *v.arr)
      if (const openui::Value* f = findButton(c, label)) return f;
  if ((v.kind == openui::Kind::Comp || v.kind == openui::Kind::Obj) && v.obj)
    for (const auto& kv : *v.obj)
      if (const openui::Value* f = findButton(kv.second, label)) return f;
  return nullptr;
}

static const std::set<std::string> kKnownTools = {"clock.now",       "system.cpu",    "system.memory", "system.disk",  "weather.now", "news.latest",
                                                  "github.releases", "github.commits", "calendar.next", "todo.list",    "todo.add",    "todo.toggle",
                                                  "todo.remove",     "todo.clear_done", "notes.read",   "notes.write"};

int main(int argc, char** argv) {
  const fs::path root = argc > 1 ? fs::path(argv[1]) : fs::path(OPENSURFACE_SOURCE_DIR) / "examples" / "widgets";
  std::vector<fs::path> files;
  if (fs::is_directory(root))
    for (const auto& e : fs::directory_iterator(root))
      if (e.path().extension() == ".owidget") files.push_back(e.path());
  std::sort(files.begin(), files.end());
  check(files.size() >= 6 && files.size() <= 8, "examples/widgets holds 6 to 8 .owidget files (found " + std::to_string(files.size()) + ")");

  opensurface_cli::Libraries libs(fs::path(OPENSURFACE_SOURCE_DIR) / "libraries" / "openui-default.library.json",
                                  fs::path(OPENSURFACE_SOURCE_DIR) / "fixtures" / "upstream-1.0" / "library.json");
  std::map<std::string, Loaded> byName;
  for (const auto& f : files) {
    const std::string name = f.stem().string();
    std::string err;
    Loaded l;
    l.file = f.string();
    std::string text = readAll(f);
    l.lib = libs.forWidgetText(text, err);
    check(l.lib != nullptr, name + ": a library is found (" + err + ")");
    if (!l.lib) continue;
    check(opensurface_cli::loadOwidget(f.string(), l.lib->lib, l.w, err), name + ": loads strictly (" + err + ")");
    check(opensurface_cli::isSafeWidgetName(f.stem().string()) && opensurface_cli::isSafeWidgetName(l.w.name), name + ": safe file and widget names");
    check(l.w.libraryId == "openui-default", name + ": records the upstream library");
    check(!l.w.prompt.empty(), name + ": has a prompt");
    check(!contains(l.w.source, "http") && !contains(l.w.prompt, "http") && !contains(l.w.source, "://"), name + ": carries no URL (a widget never chooses one)");
    check(l.w.window.w >= 240 && l.w.window.h >= 160, name + ": a usable window size");
    // Same path as `opensurface pin <file>`: revalidated and rebuilt, nothing launched.
    opensurface_cli::OWidget again;
    std::string perr;
    check(opensurface_cli::buildWidgetFromInput(f.string(), "", libs, "dark", again, perr) && again.source == l.w.source, name + ": accepted by pin (" + perr + ")");
    byName[name] = std::move(l);
  }

  for (const char* expected : {"01-system", "02-weather", "03-news", "04-github-versions", "05-calendar", "06-todo", "07-notepad", "08-card"})
    check(byName.count(expected) == 1, std::string("widget present: ") + expected);

  // Every tool a widget calls is one the host knows; every connector widget has a SAMPLE look.
  const std::set<std::string> sampleWidgets = {"02-weather", "03-news", "04-github-versions", "05-calendar", "06-todo", "07-notepad", "08-card"};
  for (auto& [name, l] : byName) {
    json cfgOff = json{{"connectors", json::object()}};
    const std::string dir = tempDir("off");
    openui::Session s(l.lib->lib, makeConfiguredToolFn(cfgOff, nullptr, envFor(dir, false)));
    s.load(openui::prepareSource(l.w.source));
    // An unanswered tool is recorded as an error, an answered one as a call: both name tools the widget uses.
    std::set<std::string> used;
    for (const auto& c : s.toolCalls()) used.insert(c.tool);
    for (const auto& e : s.errors()) used.insert(e.tool);
    for (const auto& t : used) check(kKnownTools.count(t) == 1, name + ": tool " + t + " is a known host tool");
    check(!used.empty(), name + ": reads at least one tool");
    const auto& v = s.view();
    check(v.hasRoot && v.unresolved.empty() && v.orphans.empty() && !v.incomplete, name + ": renders a complete tree");
    for (const auto& e : v.errors) check(e.warning, name + ": no error in the tree (" + e.code + " " + e.statementId + ")");
    if (sampleWidgets.count(name)) {
      const std::string shownText = shown(s);
      check(contains(shownText, "SAMPLE"), name + ": not configured -> SAMPLE badge");
      check(!contains(shownText, "LIVE"), name + ": not configured -> no LIVE badge");
    }
    fs::remove_all(dir);
  }

  // Configured: the connector's data replaces the sample.
  const std::string dir = tempDir("on");
  const json cfgOn = json{{"connectors", configuredConnectors()}};
  auto tools = makeConfiguredToolFn(cfgOn, nullptr, envFor(dir, true));
  json r;
  check(tools("todo.add", json{{"text", "Buy milk"}}, r) && tools("todo.add", json{{"text", "Call Bob"}}, r), "setup: two tasks stored");
  check(tools("notes.write", json{{"text", "remember the milk"}}, r), "setup: a note stored");
  auto run = [&](const std::string& name) {
    auto s = std::make_unique<openui::Session>(byName[name].lib->lib, tools);
    s->load(openui::prepareSource(byName[name].w.source));
    return s;
  };
  struct Expect {
    const char* widget;
    std::vector<const char*> texts;
  };
  const std::vector<Expect> live = {
      {"02-weather", {"Testville", "Slight rain", "Overcast", "Open-Meteo"}},
      {"03-news", {"First story"}},
      {"04-github-versions", {"v2.0.0", "o/r"}},
      {"05-calendar", {"Weekly standup"}},
      {"06-todo", {"Buy milk", "Call Bob"}},
      {"07-notepad", {"remember the milk"}},
      {"08-card", {"Testville", "Buy milk"}},
  };
  for (const auto& e : live) {
    if (!byName.count(e.widget)) continue;
    auto s = run(e.widget);
    const std::string t = shown(*s);
    check(contains(t, "LIVE"), std::string(e.widget) + ": configured -> LIVE badge");
    check(!contains(t, "SAMPLE"), std::string(e.widget) + ": configured -> no SAMPLE badge");
    for (const char* needle : e.texts) check(contains(t, needle), std::string(e.widget) + ": shows \"" + needle + "\"");
  }

  // The todo widget edits the store through named tools only.
  if (byName.count("06-todo")) {
    auto s = run("06-todo");
    check(s->type("addInput", "Walk the dog"), "todo: has an input named addInput");
    check(s->click("addButton"), "todo: has a button named addButton");
    json list;
    check(tools("todo.list", json::object(), list) && list.is_object() && list["count"] == 3, "todo: Add stores the task (count " + std::to_string(list.is_object() ? list.value("count", -1) : -1) + ")");
    check(contains(shown(*s), "Walk the dog"), "todo: the list shows the new task right away");
    check(contains(readAll(fs::path(dir) / "todo.json"), "Walk the dog"), "todo: the task is on disk");
    // Per-row buttons: tick the first task, then delete the second one, then clear what is done.
    const openui::Value* done = findButton(s->view().root, "Done");
    check(done != nullptr, "todo: a Done button per open task");
    if (done) s->executeAction(*done);
    check(tools("todo.list", json::object(), list) && list["doneCount"] == 1 && list["items"][0]["done"] == true && list["items"][0]["text"] == "Buy milk",
          "todo: Done ticks the first task only (the row's id reaches the mutation)");
    check(contains(shown(*s), "(done) Buy milk") && findButton(s->view().root, "Undo") != nullptr, "todo: the list is re-read and shows the tick");
    const openui::Value* del = findButton(s->view().root, "Delete");
    check(del != nullptr, "todo: a Delete button per task");
    if (del) s->executeAction(*del);
    check(tools("todo.list", json::object(), list) && list["count"] == 2 && list["items"][0]["text"] == "Call Bob", "todo: Delete removes the first row's task");
    const openui::Value* undo = findButton(s->view().root, "Undo");
    check(undo == nullptr, "todo: the deleted (done) task is gone from the list");
    const openui::Value* clear = findButton(s->view().root, "Clear done tasks");
    check(clear != nullptr, "todo: a Clear done tasks button");
    const openui::Value* done2 = findButton(s->view().root, "Done");
    if (done2) s->executeAction(*done2);
    if (clear) s->executeAction(*findButton(s->view().root, "Clear done tasks"));
    check(tools("todo.list", json::object(), list) && list["count"] == 1, "todo: Clear done tasks removes the ticked ones");
  }
  if (byName.count("07-notepad")) {
    auto s = run("07-notepad");
    check(s->type("noteInput", "second version") && s->click("saveButton"), "notepad: type and Save");
    json n;
    check(tools("notes.read", json::object(), n) && n["text"] == "second version", "notepad: Save stores the text");
  }
  fs::remove_all(dir);

  std::printf("%s widgets_test: %d checks, %d failures\n", g_failed ? "FAIL" : "PASS", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
