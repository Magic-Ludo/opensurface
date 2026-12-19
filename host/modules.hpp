// Module registry for setup/doctor/reset: {id, description, check(), reset()}.
// Checks read the configuration as JSON (cli/config.* owns its shape) plus an
// environment of external facts; resets rewrite only their own JSON section.
// No shell, no external process here, no secret ever passes through this layer.
#pragma once
#include <ctime>
#include <functional>
#include <string>
#include <vector>

#include "net.hpp"
#include "openui/core.hpp"

namespace opensurface::host {

// External facts a check may need. Empty toolCall = the real HostTools.
struct ModuleEnv {
  bool hasApiKey = false;  // presence only — the value never appears here
  std::function<bool(const std::string& tool, const openui::json& args, openui::json& result)> toolCall;
  // Optional LLM connection probe (the --live path in production); empty = not probed.
  std::function<bool(std::string& detail)> llmProbe;
  std::string platform;  // filled by modulePlatform() when empty
  // Connector modules (weather, news, ...). All optional; empty = the real thing.
  std::string configDir;  // where connectors.json, todo.json and notes.json live (default: the CLI's directory)
  FetchFn fetch;          // the HTTP transport (default: the curl subprocess, see net.hpp)
  std::function<std::string(const std::string&)> getenv;  // environment lookup (default: std::getenv)
  bool testConnections = false;  // check() also makes the real round trip (the module's `test`)
};

struct ModuleResult {
  bool ok = false;
  std::string message;
  std::string repair;  // how to fix it, shown by doctor when !ok
};

struct Module {
  std::string id;
  std::string description;
  std::function<ModuleResult(const openui::json& config, const ModuleEnv& env)> check;
  std::function<void(openui::json& config)> reset;  // restores this module's default section
  // Optional connection test: one real round trip to the service (connector modules only).
  std::function<ModuleResult(const openui::json& config, const ModuleEnv& env)> test;
};

std::string modulePlatform();
const std::vector<Module>& moduleRegistry();
const Module* findModule(const std::string& id);

// ───────────────────────── LLM API URL policy ─────────────────────────

// Result of checking one LLM API URL. `host` is the destination host only:
// never credentials, never the API key, safe to print.
struct LlmUrlCheck {
  bool ok = false;
  std::string host;    // destination host (no port, no credentials); empty when none could be read
  std::string reason;  // English reason when !ok; empty when ok
};

// The API key is sent to the configured URL, so only https is allowed, plus
// http to localhost, 127.0.0.1 or ::1 (for local test servers). URLs with
// embedded credentials (user or user:password before '@') are always refused,
// as are control characters, a missing scheme and a missing host.
LlmUrlCheck checkLlmUrl(const std::string& url);

// One clear English refusal message for `url` ("...(host: X): reason"), or an
// empty string when the URL conforms. Never contains credentials or a key.
std::string llmUrlRefusal(const std::string& url);

// ───────────────────────── calendar-file (.ics) ─────────────────────────

struct CalendarEvent {
  std::string summary;
  std::string location;
  std::string startIso;  // as written, normalized to YYYY-MM-DDTHH:MM:SS[Z]
  std::string endIso;
  std::time_t startUtc = 0;  // comparable instant (local wall time when no Z)
  std::time_t endUtc = 0;
  bool allDay = false;       // VALUE=DATE: start is local midnight, end is exclusive
  bool approximate = false;  // TZID without a VTIMEZONE in the file: read as host local time
};

// Next events of an ICS text: VEVENTs whose end (or start) is at/after `now`,
// sorted by start, at most `limit`. No RRULE expansion: a recurring event
// contributes its first occurrence only (documented limitation).
std::vector<CalendarEvent> nextCalendarEvents(const std::string& icsText, std::time_t now, size_t limit = 5);
openui::json calendarEventsToJson(const std::vector<CalendarEvent>& events);

// Tool "calendar.next": no argument (a widget never supplies a path); the file
// is the one chosen at setup time and captured here. False = tool failure.
openui::ToolFn makeCalendarToolFn(std::string icsPath);
openui::ToolFn makeCalendarToolFn(std::string icsPath, std::function<std::time_t()> nowFn);

// ───────────────────────── configured tool registry ─────────────────────────

// A tool the configuration enables, with the fields of its result (for the system prompt).
struct HostToolInfo {
  std::string name;
  std::string result;  // e.g. "{percent}"
  std::string arguments = "{}";
  bool mutation = false;
};

// The tools enabled by `config`, in a fixed order: system.* when tools.system, clock.now when
// tools.clock (both on unless set to false), calendar.next when the calendar-file module is
// configured (tools.calendar true and a non-empty calendar.icsPath), and enabled connector tools.
std::vector<HostToolInfo> configuredTools(const openui::json& config);

// The host registry restricted to configuredTools(config). `base` answers system.* and clock.now
// (empty = the real read-only HostTools). A disabled or unknown tool returns false.
openui::ToolFn makeConfiguredToolFn(const openui::json& config, openui::ToolFn base = {});

}  // namespace opensurface::host
