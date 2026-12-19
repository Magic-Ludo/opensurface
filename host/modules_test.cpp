// Module registry + calendar tool checks. Deterministic: fixed "now", fake ICS
// in a temp file; real system values are never printed.
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>

#include "modules.hpp"

namespace fs = std::filesystem;
using opensurface::host::findModule;
using opensurface::host::makeCalendarToolFn;
using opensurface::host::moduleRegistry;
using opensurface::host::nextCalendarEvents;
using openui::json;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}

static std::time_t utc(int y, int mo, int d, int h = 0, int mi = 0) {
  std::tm tm{};
  tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d; tm.tm_hour = h; tm.tm_min = mi;
#if defined(_WIN32)
  return _mkgmtime(&tm);
#else
  return timegm(&tm);
#endif
}

static const char* kIcs =
    "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n"
    "BEGIN:VEVENT\r\nDTSTART:20200101T090000Z\r\nDTEND:20200101T100000Z\r\nSUMMARY:Past\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nDTSTART:20300103T090000Z\r\nDTEND:20300103T100000Z\r\nSUMMARY:Third\r\nLOCATION:Room B\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nDTSTART:20300101T090000Z\r\nDTEND:20300101T100000Z\r\nSUMMARY:First\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nDTSTART:20300102T090000Z\r\nSUMMARY:Second\r\nEND:VEVENT\r\n"
    "END:VCALENDAR\r\n";

int main() {
  // The registry reads connectors.json from the config directory when a config has no "connectors"
  // key: point it at an empty temporary directory so no real file can change these checks.
  const fs::path hermetic = fs::temp_directory_path() / "opensurface-modules-test-cfg";
  fs::remove_all(hermetic);
  fs::create_directories(hermetic);
#if defined(_WIN32)
  _putenv_s("APPDATA", hermetic.string().c_str());
#else
  setenv("XDG_CONFIG_HOME", hermetic.string().c_str(), 1);
#endif

  // Registry shape.
  auto& reg = moduleRegistry();
  check(reg.size() == 12, "registry has the 4 original modules and the 8 connector modules");
  bool ids = true;
  for (const char* id : {"llm", "system-tools", "display", "calendar-file", "clock", "weather", "news", "github", "calendar-link",
                         "todo", "notes", "json-source"}) {
    const auto* m = findModule(id);
    ids = ids && m && !m->description.empty() && m->check && m->reset;
  }
  check(ids, "ids llm/system-tools/display/calendar-file with check+reset");
  check(findModule("nope") == nullptr, "unknown module not found");

  // Reset restores only its own section.
  {
    json cfg = json{{"llm", {{"url", "https://x.invalid"}, {"model", "m"}}},
                    {"display", {{"scale", 2}, {"theme", "light"}}},
                    {"calendar", {{"icsPath", "/tmp/a.ics"}}}};
    findModule("llm")->reset(cfg);
    check(cfg["llm"]["model"] == "gpt-4o-mini" && cfg["display"]["theme"] == "light",
          "llm reset restores defaults, keeps display");
    findModule("calendar-file")->reset(cfg);
    check(cfg["calendar"]["icsPath"] == "", "calendar reset clears the path");
  }

  // ICS: past excluded, sorted.
  auto ev = nextCalendarEvents(kIcs, utc(2029, 6, 1), 5);
  check(ev.size() == 3, "3 future events, past one excluded");
  check(ev.size() == 3 && ev[0].summary == "First" && ev[1].summary == "Second" && ev[2].summary == "Third",
        "events sorted by start");
  check(ev.size() == 3 && ev[2].location == "Room B", "location parsed");
  auto limited = nextCalendarEvents(kIcs, utc(2029, 6, 1), 2);
  check(limited.size() == 2, "limit respected");

  // RRULE is expanded now (it used to give one occurrence): a daily event repeats, bounded by the limit.
  {
    const std::string daily =
        "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nDTSTART:20300102T090000Z\r\nSUMMARY:Daily\r\nRRULE:FREQ=DAILY\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
    auto occ = nextCalendarEvents(daily, utc(2029, 6, 1), 3);
    check(occ.size() == 3 && occ[0].startIso == "2030-01-02T09:00:00Z" && occ[1].startIso == "2030-01-03T09:00:00Z" &&
              occ[2].startIso == "2030-01-04T09:00:00Z",
          "a daily RRULE gives successive occurrences");
  }

  // Tool calendar.next: path frozen at construction; widget args refused.
  fs::path tmp = fs::temp_directory_path() / "opensurface-modules-test.ics";
  { std::ofstream f(tmp, std::ios::binary); f << kIcs; }
  auto tool = makeCalendarToolFn(tmp.string(), [] { return utc(2029, 6, 1); });
  json r;
  check(tool("calendar.next", json::object(), r) && r["count"] == 3, "calendar.next returns the next events");
  check(!tool("calendar.next", json{{"path", "/etc/passwd"}}, r), "widget-supplied path refused");
  check(!tool("other.tool", json::object(), r), "calendar fn refuses other tools");
  auto missing = makeCalendarToolFn("/no/such/file.ics", [] { return utc(2029, 6, 1); });
  check(!missing("calendar.next", json::object(), r), "missing .ics file fails cleanly");
  fs::remove(tmp);

  // Checks with fake tools: no real system read, no value printed.
  {
    json cfg = json{{"llm", {{"url", "https://example.invalid/v1"}, {"model", "m"}}},
                    {"tools", {{"system", true}, {"clock", true}, {"calendar", false}}},
                    {"display", {{"scale", 0}, {"theme", "dark"}}},
                    {"calendar", {{"icsPath", ""}}}};
    opensurface::host::ModuleEnv env;
    env.hasApiKey = false;
    env.toolCall = [](const std::string&, const json&, json& result) { result = json::object(); return true; };
    auto llm = findModule("llm")->check(cfg, env);
    check(!llm.ok && !llm.repair.empty(), "llm check fails without key, with repair");
    env.hasApiKey = true;
    check(findModule("llm")->check(cfg, env).ok, "llm check ok with key (no probe)");
    check(findModule("system-tools")->check(cfg, env).ok, "system-tools ok with fake tools");
    check(findModule("display")->check(cfg, env).ok, "display ok");
    check(findModule("calendar-file")->check(cfg, env).ok, "calendar ok when unconfigured");
    cfg["calendar"]["icsPath"] = "/no/such/file.ics";
    auto cal = findModule("calendar-file")->check(cfg, env);
    check(!cal.ok && !cal.repair.empty(), "calendar check fails on missing file, with repair");
    cfg["display"]["theme"] = "blue";
    check(!findModule("display")->check(cfg, env).ok, "display check fails on bad theme");
  }

  // LLM API URL policy: https only, except http to a local test host.
  {
    using opensurface::host::checkLlmUrl;
    using opensurface::host::llmUrlRefusal;
    check(checkLlmUrl("https://api.example.com/v1/chat/completions").ok, "https remote URL accepted");
    check(!checkLlmUrl("http://api.example.com/v1/chat/completions").ok, "remote http URL refused");
    check(checkLlmUrl("http://localhost:8080/v1/chat/completions").ok, "http to localhost accepted");
    check(checkLlmUrl("http://127.0.0.1:8080/v1/chat/completions").ok, "http to 127.0.0.1 accepted");
    check(checkLlmUrl("http://[::1]:8080/v1/chat/completions").ok, "http to ::1 accepted");
    check(checkLlmUrl("https://LOCALHOST/v1").ok, "https to localhost accepted");
    check(!checkLlmUrl("http://127.0.0.2:8080/v1").ok, "http to 127.0.0.2 refused");
    check(!checkLlmUrl("http://localhost.evil.example/v1").ok, "http to a localhost look-alike refused");
    const auto cred = checkLlmUrl("https://user:dummy-password@api.example.com/v1");
    check(!cred.ok && cred.host == "api.example.com", "URL with embedded credentials refused, host kept");
    check(llmUrlRefusal("https://user:dummy-password@api.example.com/v1").find("dummy-password") == std::string::npos,
          "refusal message never shows embedded credentials");
    check(llmUrlRefusal("http://api.example.com/v1").find("api.example.com") != std::string::npos,
          "refusal message names the destination host");
    check(!checkLlmUrl("ftp://api.example.com/v1").ok, "non-http(s) scheme refused");
    check(!checkLlmUrl("https://").ok && !checkLlmUrl("not-a-url").ok && !checkLlmUrl("").ok,
          "missing host or scheme refused");
    // The llm module check (doctor) reports a non-conforming URL.
    json cfg = json{{"llm", {{"url", "http://api.example.com/v1"}, {"model", "m"}}}};
    opensurface::host::ModuleEnv env;
    env.hasApiKey = true;
    auto bad = findModule("llm")->check(cfg, env);
    check(!bad.ok && bad.message.find("api.example.com") != std::string::npos,
          "llm check reports a remote http URL with its host");
    cfg["llm"]["url"] = "http://127.0.0.1:8080/v1";
    check(findModule("llm")->check(cfg, env).ok, "llm check accepts http to 127.0.0.1");
  }

  // Configured registry: only what the configuration enables is listed and answered.
  {
    using opensurface::host::configuredTools;
    using opensurface::host::makeConfiguredToolFn;
    auto names = [](const json& cfg) {
      std::string out;
      for (const auto& t : configuredTools(cfg)) out += t.name + " ";
      return out;
    };
    const openui::ToolFn fake = [](const std::string&, const json&, json& result) {
      result = json{{"percent", 1}};
      return true;
    };
    check(names(json::object()) == "system.cpu system.memory system.disk clock.now ",
          "default tools: system and clock, no calendar");
    check(names(json{{"tools", {{"system", false}}}}) == "clock.now ", "tools.system false hides system.*");
    check(names(json{{"tools", {{"calendar", true}}}, {"calendar", {{"icsPath", ""}}}}) ==
              "system.cpu system.memory system.disk clock.now ",
          "calendar enabled without a file: calendar.next not listed");

    fs::path ics = fs::temp_directory_path() / "opensurface-registry-test.ics";
    { std::ofstream f(ics, std::ios::binary); f << kIcs; }
    const json cfg{{"tools", {{"system", false}, {"clock", true}, {"calendar", true}}},
                   {"calendar", {{"icsPath", ics.string()}}}};
    check(names(cfg) == "clock.now calendar.next ", "configured calendar module adds calendar.next");
    auto fn = makeConfiguredToolFn(cfg, fake);
    json r2;
    check(fn("calendar.next", json::object(), r2) && r2.contains("events"), "calendar.next answered");
    check(fn("clock.now", json::object(), r2), "clock.now answered by the base registry");
    check(!fn("system.cpu", json::object(), r2), "disabled tool refused");
    check(!fn("shell.exec", json::object(), r2), "unknown tool refused even if the base answers it");
    fs::remove(ics);
  }

  fs::remove_all(hermetic);
  std::printf("%s modules_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
