#include "modules.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "host_tools.hpp"
#include "connectors.hpp"
#include "ics.hpp"

namespace opensurface::host {
using openui::json;

std::string modulePlatform() {
#if defined(_WIN32)
  return "Windows";
#elif defined(__APPLE__)
  return "macOS";
#elif defined(__linux__)
  return "Linux";
#else
  return "unknown";
#endif
}

// ───────────────────────── calendar events ─────────────────────────

std::vector<CalendarEvent> nextCalendarEvents(const std::string& icsText, std::time_t now, size_t limit) {
  return parseIcsEvents(icsText, now, limit);
}

json calendarEventsToJson(const std::vector<CalendarEvent>& events) {
  json arr = json::array();
  for (const auto& e : events) {
    std::tm tm{};
    const std::time_t t = e.startUtc;
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char date[48], time[24];
    std::snprintf(date, sizeof date, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    std::snprintf(time, sizeof time, "%02d:%02d", tm.tm_hour, tm.tm_min);
    arr.push_back(json{{"summary", e.summary}, {"start", e.startIso}, {"end", e.endIso}, {"location", e.location},
                       {"date", date}, {"time", e.allDay ? "" : time}, {"allDay", e.allDay},
                       {"startUnix", static_cast<long long>(e.startUtc)}, {"endUnix", static_cast<long long>(e.endUtc)}});
  }
  return json{{"events", arr}, {"count", arr.size()}};
}

static bool readFile(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

openui::ToolFn makeCalendarToolFn(std::string icsPath) {
  return makeCalendarToolFn(std::move(icsPath), [] { return std::time(nullptr); });
}

openui::ToolFn makeCalendarToolFn(std::string icsPath, std::function<std::time_t()> nowFn) {
  return [icsPath, nowFn](const std::string& tool, const json& args, json& result) {
    if (tool != "calendar.next") return false;
    if (!args.is_null() && (!args.is_object() || !args.empty())) return false;  // no widget-supplied path, ever
    if (icsPath.empty()) return false;
    std::string text;
    if (!readFile(icsPath, text)) return false;
    result = calendarEventsToJson(nextCalendarEvents(text, nowFn ? nowFn() : std::time(nullptr), 5));
    return true;
  };
}

// ───────────────────────── Registry ─────────────────────────

namespace {

std::string jsonStr(const json& cfg, const char* section, const char* key, const std::string& fallback) {
  if (cfg.is_object() && cfg.contains(section) && cfg[section].is_object() && cfg[section].contains(key) &&
      cfg[section][key].is_string())
    return cfg[section][key].get<std::string>();
  return fallback;
}
bool jsonBool(const json& cfg, const char* section, const char* key, bool fallback) {
  if (cfg.is_object() && cfg.contains(section) && cfg[section].is_object() && cfg[section].contains(key) &&
      cfg[section][key].is_boolean())
    return cfg[section][key].get<bool>();
  return fallback;
}

ModuleResult llmCheck(const json& cfg, const ModuleEnv& env) {
  std::string url = jsonStr(cfg, "llm", "url", "");
  std::string model = jsonStr(cfg, "llm", "model", "");
  const std::string refusal = llmUrlRefusal(url);
  if (!refusal.empty())
    return {false, refusal, "fix the URL with: opensurface setup (LLM screen); https is required except http to localhost"};
  if (model.empty()) return {false, "empty LLM model", "run again: opensurface setup (LLM screen)"};
  if (!env.hasApiKey)
    return {false, "API key missing from the environment",
            "set OPENSURFACE_LLM_API_KEY in the environment (never in config.json), then run doctor again"};
  if (env.llmProbe) {
    std::string detail;
    if (!env.llmProbe(detail))
      return {false, "connection test failed" + (detail.empty() ? "" : ": " + detail),
              "check the URL, the model and the key, then run again: opensurface setup"};
    return {true, "configuration, key present, connection tested", ""};
  }
  return {true, "configuration and key present (connection not tested)", ""};
}

ModuleResult systemToolsCheck(const json& cfg, const ModuleEnv& env) {
  if (!jsonBool(cfg, "tools", "system", true) && !jsonBool(cfg, "tools", "clock", true))
    return {true, "system tools disabled by configuration", ""};
  auto call = env.toolCall;
  if (!call) {
    auto tools = std::make_shared<HostTools>();
    call = [tools](const std::string& t, const json& a, json& r) { return tools->call(t, a, r); };
  }
  std::string failed;
  for (const char* t : {"system.cpu", "system.memory", "system.disk", "clock.now"}) {
    json r;
    if (!call(t, json::object(), r)) {
      if (!failed.empty()) failed += ", ";
      failed += t;
    }
  }
  if (!failed.empty())
    return {false, "failed tool(s): " + failed, "reset with: opensurface reset system-tools, then run doctor again"};
  return {true, "system.cpu, system.memory, system.disk, clock.now respond", ""};
}

ModuleResult displayCheck(const json& cfg, const ModuleEnv&) {
  std::string theme = jsonStr(cfg, "display", "theme", "dark");
  if (theme != "dark" && theme != "light")
    return {false, "invalid theme: " + theme, "reset with: opensurface reset display"};
  double scale = 0;
  if (cfg.is_object() && cfg.contains("display") && cfg["display"].is_object() &&
      cfg["display"].contains("scale") && cfg["display"]["scale"].is_number())
    scale = cfg["display"]["scale"].get<double>();
  if (scale != 0 && (scale < 0.5 || scale > 8))
    return {false, "display scale out of range", "reset with: opensurface reset display"};
  return {true, "theme " + theme + (scale == 0 ? ", auto scale" : ", configured scale"), ""};
}

ModuleResult calendarCheck(const json& cfg, const ModuleEnv&) {
  std::string path = jsonStr(cfg, "calendar", "icsPath", "");
  if (path.empty()) return {true, "no .ics file configured (optional)", ""};
  std::string text;
  if (!readFile(path, text))
    return {false, "unreadable .ics file: " + path,
            "fix the path in opensurface setup, or reset with: opensurface reset calendar-file"};
  auto events = nextCalendarEvents(text, std::time(nullptr), 5);
  return {true, ".ics file readable, " + std::to_string(events.size()) + " upcoming event(s) (no RRULE)", ""};
}

void setSection(json& cfg, const char* name, json value) {
  if (!cfg.is_object()) cfg = json::object();
  cfg[name] = std::move(value);
}

}  // namespace

const std::vector<Module>& moduleRegistry() {
  static const std::vector<Module> kModules = [] {
    std::vector<Module> m = {
      {"llm", "LLM (URL, model, key from an environment variable)", llmCheck,
       [](json& cfg) { setSection(cfg, "llm", json{{"url", "https://api.openai.com/v1/chat/completions"},
                                                   {"model", "gpt-4o-mini"}}); }, nullptr},
      {"system-tools", "Read-only host tools (system.*, clock.now)", systemToolsCheck,
       [](json& cfg) {
         if (!cfg.is_object()) cfg = json::object();
         if (!cfg.contains("tools") || !cfg["tools"].is_object()) cfg["tools"] = json::object();
         cfg["tools"]["system"] = true;
         cfg["tools"]["clock"] = true;
       }, nullptr},
      {"display", "Display (scale, theme)", displayCheck,
       [](json& cfg) { setSection(cfg, "display", json{{"scale", 0}, {"theme", "dark"}}); }, nullptr},
      {"calendar-file", "Local .ics calendar (calendar.next tool, no RRULE)", calendarCheck,
       [](json& cfg) {
         setSection(cfg, "calendar", json{{"icsPath", ""}});
         if (cfg.contains("tools") && cfg["tools"].is_object()) cfg["tools"]["calendar"] = false;
       }, nullptr},
    };
    // Connector modules: configuration in connectors.json (host/connectors.*), one section each.
    const std::pair<const char*, const char*> connectors[] = {
        {"clock", "Clock (clock.now: time, date, weekday, UTC offset)"},
        {"weather", "Weather (Open-Meteo, city or coordinates)"},
        {"news", "News (RSS/Atom feed)"},
        {"github", "GitHub releases and commits (public Atom feeds)"},
        {"calendar-link", "Calendar link (.ics URL from an environment variable, TZID and RRULE)"},
        {"todo", "Todo list (todo.json in the config directory)"},
        {"notes", "Notepad (notes.json in the config directory)"},
        {"json-source", "Generic JSON source (URL from an environment variable, values by path)"},
    };
    for (const auto& [id, desc] : connectors) {
      const std::string name = id;
      m.push_back({name, desc,
                   [name](const json& cfg, const ModuleEnv& env) {
                     return connectorCheck(name, connectorsConfigFor(cfg, env.configDir), env);
                   },
                   [name](json& cfg) {
                     if (name == "clock") {
                       if (!cfg.is_object()) cfg = json::object();
                       if (!cfg.contains("tools") || !cfg["tools"].is_object()) cfg["tools"] = json::object();
                       cfg["tools"]["clock"] = true;
                       return;
                     }
                     if (!cfg.is_object()) cfg = json::object();
                     if (!cfg.contains("connectors") || !cfg["connectors"].is_object()) cfg["connectors"] = json::object();
                     cfg["connectors"][name] = defaultConnectorSection(name);
                   },
                   [name](const json& cfg, const ModuleEnv& env) {
                     return connectorConnectionTest(name, connectorsConfigFor(cfg, env.configDir), env);
                   }});
    }
    return m;
  }();
  return kModules;
}

const Module* findModule(const std::string& id) {
  for (const auto& m : moduleRegistry())
    if (m.id == id) return &m;
  return nullptr;
}

// ───────────────────────── configured tool registry ─────────────────────────

namespace {

bool calendarFileConfigured(const json& cfg) {
  return jsonBool(cfg, "tools", "calendar", false) && !jsonStr(cfg, "calendar", "icsPath", "").empty();
}

bool hasConnectorTool(const std::vector<HostToolInfo>& tools, const std::string& name) {
  return std::any_of(tools.begin(), tools.end(), [&](const HostToolInfo& t) { return t.name == name; });
}

std::vector<HostToolInfo> configuredToolsWith(const json& cfg, const json& conn) {
  std::vector<HostToolInfo> out;
  if (jsonBool(cfg, "tools", "system", true)) {
    out.push_back({"system.cpu", "{percent, sampled}"});
    out.push_back({"system.memory", "{percent, usedBytes, totalBytes, availableBytes}"});
    out.push_back({"system.disk", "{percent, usedBytes, totalBytes, freeBytes, availableBytes}"});
  }
  if (jsonBool(cfg, "tools", "clock", true))
    out.push_back({"clock.now", "{iso, text, date, hour, minute, second, unixSeconds, weekday, utcOffsetMinutes, zone}"});
  const auto tools = connectorTools(conn);
  if (calendarFileConfigured(cfg) || hasConnectorTool(tools, "calendar.link"))
    out.push_back({"calendar.next", "{events: [{summary, start, end, location, date, time, allDay}], count, source}"});
  for (const auto& t : tools)
    if (t.name != "calendar.link") out.push_back(t);
  return out;
}

// Events of the local .ics file as the calendar tool's JSON.
bool fileEvents(const std::string& path, std::time_t now, json& out) {
  std::string text;
  if (!readFile(path, text)) return false;
  out = calendarEventsToJson(nextCalendarEvents(text, now, 5));
  return true;
}

}  // namespace

std::vector<HostToolInfo> configuredTools(const json& cfg) { return configuredToolsWith(cfg, connectorsConfigFor(cfg, "")); }

openui::ToolFn makeConfiguredToolFn(const json& cfg, openui::ToolFn base) { return makeConfiguredToolFn(cfg, std::move(base), ConnectorEnv{}); }

openui::ToolFn makeConfiguredToolFn(const json& cfg, openui::ToolFn base, const ConnectorEnv& envIn) {
  if (!base) base = makeDefaultToolFn();
  ConnectorEnv env = envIn;
  if (env.configDir.empty()) env.configDir = defaultConfigDir();
  const json conn = connectorsConfigFor(cfg, env.configDir);
  std::vector<std::string> enabled;
  for (const auto& t : configuredToolsWith(cfg, conn)) enabled.push_back(t.name);
  auto hub = std::make_shared<ConnectorHub>(conn, env);
  const std::string icsPath = calendarFileConfigured(cfg) ? jsonStr(cfg, "calendar", "icsPath", "") : std::string();
  auto nowFn = env.now ? env.now : std::function<std::time_t()>([] { return std::time(nullptr); });
  return [enabled = std::move(enabled), base = std::move(base), hub, icsPath, nowFn](const std::string& tool, const json& args,
                                                                                      json& result) {
    if (std::find(enabled.begin(), enabled.end(), tool) == enabled.end()) return false;
    if (tool == "calendar.next") {
      if (!args.is_null() && (!args.is_object() || !args.empty())) return false;  // no widget-supplied path, ever
      json file, link;
      const bool haveFile = !icsPath.empty() && fileEvents(icsPath, nowFn(), file);
      const bool haveLink = hub->answers("calendar.link") && hub->call("calendar.link", json::object(), link);
      if (!haveFile && !haveLink) return false;
      std::vector<json> all;
      if (haveFile) for (const auto& e : file["events"]) all.push_back(e);
      if (haveLink) for (const auto& e : link["events"]) all.push_back(e);
      std::stable_sort(all.begin(), all.end(), [](const json& a, const json& b) { return a.value("startUnix", 0LL) < b.value("startUnix", 0LL); });
      if (all.size() > 5) all.resize(5);
      json events = json::array();
      for (auto& e : all) events.push_back(std::move(e));
      result = json{{"events", events}, {"count", events.size()}, {"source", haveFile && haveLink ? "both" : haveFile ? "file" : "link"},
                    {"status", haveLink ? link.value("status", "ok") : std::string("ok")}, {"sample", false},
                    {"stale", haveLink ? link.value("stale", false) : false}};
      return true;
    }
    if (hub->answers(tool) && tool != "calendar.link") return hub->call(tool, args, result);
    return base(tool, args, result);
  };
}

}  // namespace opensurface::host
