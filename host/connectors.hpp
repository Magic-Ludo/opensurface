// Connectors: weather, news, GitHub feeds, calendar link, JSON source, todo, notes — host tools
// that a widget calls by NAME. A widget never supplies a URL, a path or a header: every address
// comes from the user's configuration, and a private URL is never stored at all, only the NAME of
// the environment variable that holds it.
//
// Configuration: <config dir>/connectors.json (see README "Connectors"), one section per module:
//   weather, news, github, calendar-link, json-source, todo, notes, plus "network" (timeouts, cap).
// Rules shared by every network connector:
//   - https only (http only to localhost, for the tests); no credentials inside a URL;
//   - responses capped in size, connect and total timeouts, redirects only inside the same host;
//   - refresh at most once per 60 s whatever the widget asks (the answer is cached);
//   - the fetch runs on a background thread: a tool call never blocks the UI for more than a short
//     grace period on the very first call, and returns the cached answer otherwise;
//   - 429/5xx/network errors keep the last good answer (flagged stale) and back off exponentially;
//   - nothing secret reaches a result, a status or a log: at most a host name or an env var NAME.
#pragma once
#include <ctime>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "modules.hpp"
#include "net.hpp"
#include "openui/core.hpp"

namespace opensurface::host {

inline constexpr int kMinRefreshSeconds = 60;
inline constexpr int kMaxRefreshSeconds = 86400;

// What the connectors need from the outside. Every member is injectable; empty = the real thing.
struct ConnectorEnv {
  std::string configDir;                                    // empty = defaultConfigDir()
  FetchFn fetch;                                            // empty = httpGet (curl)
  std::function<std::string(const std::string&)> getenv;    // empty = std::getenv
  std::function<std::time_t()> now;                         // empty = std::time
  int firstFetchGraceMs = 800;                              // a first call waits this long for the answer
};

// %APPDATA%\opensurface on Windows, $XDG_CONFIG_HOME/opensurface or ~/.config/opensurface elsewhere:
// the same directory as the CLI's config.json. Empty when it cannot be determined.
std::string defaultConfigDir();

// ───────────────────────── configuration ─────────────────────────

// Module ids, in the order doctor lists them.
const std::vector<std::string>& connectorIds();
bool isConnectorId(const std::string& id);
// The default (disabled) section of a module.
openui::json defaultConnectorSection(const std::string& id);
// English problems of one section; empty = valid. `section` may be any JSON.
std::vector<std::string> validateConnector(const std::string& id, const openui::json& section);
std::vector<std::string> validateNetwork(const openui::json& network);

// connectors.json: a missing file gives {}; an unreadable one sets `err` and gives {}.
openui::json loadConnectorsConfig(const std::string& configDir, std::string* err = nullptr);
// Atomic write. Refuses (false + err, nothing written) unknown fields, invalid sections, and any
// value that looks like a URL or a secret where a variable NAME is expected.
bool saveConnectorsConfig(const std::string& configDir, const openui::json& cfg, std::string& err);
// The connectors section to use for `config` (config.json content): its "connectors" key when
// present (even empty), else connectors.json of `configDir`.
openui::json connectorsConfigFor(const openui::json& config, const std::string& configDir);

// Value of the environment variable the section names, "" when unset.
std::string connectorUrlFromEnv(const openui::json& section, const ConnectorEnv& env, std::string* envName = nullptr);

// "a.b[0].c" lookups in a JSON document (no wildcard, no filter, at most 8 segments).
bool validJsonPath(const std::string& path);
bool extractJsonPath(const openui::json& doc, const std::string& path, openui::json& out);

// ───────────────────────── tools ─────────────────────────

// Tools the hub answers for `connectorsConfig`, with their argument and result shapes.
std::vector<HostToolInfo> connectorTools(const openui::json& connectorsConfig);

class ConnectorHub {
 public:
  ConnectorHub(openui::json connectorsConfig, ConnectorEnv env);
  ~ConnectorHub();
  ConnectorHub(const ConnectorHub&) = delete;
  ConnectorHub& operator=(const ConnectorHub&) = delete;

  // False: unknown tool, tool not enabled, bad arguments for a read tool, or no data yet
  // (loading, never fetched successfully). Mutating tools report their failures as {ok:false,error}.
  bool call(const std::string& tool, const openui::json& args, openui::json& result);
  bool answers(const std::string& tool) const;
  // Waits until no fetch is running (tests, the `connectors` tool). False on timeout.
  bool waitIdle(int timeoutMs);
  // {modules: [{id, status, error?, updatedAt?}]}: no URL, no secret.
  openui::json status() const;

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

// A ToolFn backed by a hub (shares ownership of it).
openui::ToolFn hubToolFn(std::shared_ptr<ConnectorHub> hub);

// ───────────────────────── modules (doctor) ─────────────────────────

// Configuration check of one connector module (no network unless env.testConnections).
ModuleResult connectorCheck(const std::string& id, const openui::json& connectorsConfig, const ModuleEnv& env);
// The connection test: one real round trip through env.fetch (or curl); todo/notes try the directory.
ModuleResult connectorConnectionTest(const std::string& id, const openui::json& connectorsConfig, const ModuleEnv& env);

// makeConfiguredToolFn (modules.hpp) with an injected environment: the hub's transport, clock and
// directory. The two-argument form uses the real ones.
openui::ToolFn makeConfiguredToolFn(const openui::json& config, openui::ToolFn base, const ConnectorEnv& env);

// Decoration shared with the tools: WMO weather code to text ("Slight rain"), "" when unknown.
std::string weatherCodeText(int code);

}  // namespace opensurface::host
