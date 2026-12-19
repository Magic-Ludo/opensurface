// connectors — configure, test and call the connector modules by hand.
//
//   connectors [--config-dir DIR] list
//   connectors [--config-dir DIR] show [module]
//   connectors [--config-dir DIR] set <module> <field> <value> [--string]
//   connectors [--config-dir DIR] unset <module> [field]
//   connectors [--config-dir DIR] enable|disable <module>
//   connectors [--config-dir DIR] test [module ...]        real connection test (network)
//   connectors [--config-dir DIR] call <tool> [json-args] [--wait]
//   connectors fetch --url-env VAR [--connect-timeout N] [--max-time N] [--max-bytes N]
//
// Configuration lives in <config dir>/connectors.json and never holds a private URL: a link is
// given as the NAME of an environment variable (`set news urlEnv MY_FEED_URL`), and the variable
// is exported in the shell that starts opensurface. Nothing printed here contains a URL or a value
// read from such a variable.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "connectors.hpp"
#include "modules.hpp"
#include "net.hpp"
#include "openui/core.hpp"

using namespace opensurface::host;
using openui::json;

namespace {

const char* kUsage =
    "usage: connectors [--config-dir DIR] <command>\n"
    "  list                                     every connector module: state and configuration check (no network)\n"
    "  show [module]                            the configuration (variable names only, never a URL)\n"
    "  set <module> <field> <value> [--string]  change one field (the value is JSON when it parses, else text)\n"
    "  unset <module> [field]                   remove a field, or the whole section\n"
    "  enable <module> | disable <module>\n"
    "  test [module ...]                        connection test: one real request per enabled network module\n"
    "  call <tool> [json-args] [--wait]         call a host tool and print its result as JSON\n"
    "  fetch --url-env VAR [--connect-timeout N] [--max-time N] [--max-bytes N]\n"
    "                                           transport diagnostics; the URL is read from VAR and never printed\n"
    "modules: clock weather news github calendar-link todo notes json-source (and `network` for set/show)\n"
    "private links: export the link in the environment, then: connectors set calendar-link urlEnv NAME\n";

int usage() {
  std::fputs(kUsage, stderr);
  return 2;
}

bool isSection(const std::string& id) { return id == "network" || isConnectorId(id); }

std::vector<std::string> problemsOf(const std::string& id, const json& section) {
  return id == "network" ? validateNetwork(section) : validateConnector(id, section);
}

int cmdList(const std::string& dir) {
  std::string err;
  json cfg = loadConnectorsConfig(dir, &err);
  if (!err.empty()) std::printf("note: %s\n", err.c_str());
  ModuleEnv env;
  env.configDir = dir;
  json wrapped = {{"connectors", cfg}};
  int bad = 0;
  for (const auto& id : connectorIds()) {
    const Module* m = findModule(id);
    const ModuleResult r = m->check(wrapped, env);
    std::printf("%-14s %s  %s\n", id.c_str(), r.ok ? "ok  " : "FAIL", r.message.c_str());
    if (!r.ok) {
      ++bad;
      if (!r.repair.empty()) std::printf("%-14s       fix: %s\n", "", r.repair.c_str());
    }
  }
  std::printf("config: %s\n", (dir + "/connectors.json").c_str());
  return bad ? 1 : 0;
}

int cmdShow(const std::string& dir, const std::vector<std::string>& a) {
  std::string err;
  json cfg = loadConnectorsConfig(dir, &err);
  if (!err.empty()) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 1;
  }
  if (!a.empty()) {
    if (!isSection(a[0])) return usage();
    std::printf("%s\n", (cfg.contains(a[0]) ? cfg[a[0]] : defaultConnectorSection(a[0])).dump(2).c_str());
  } else {
    std::printf("%s\n", cfg.dump(2).c_str());
  }
  return 0;
}

// Edits connectors.json. Refuses to overwrite a file that does not parse.
int editConfig(const std::string& dir, const std::function<bool(json&, std::string&)>& edit) {
  std::string err;
  json cfg = loadConnectorsConfig(dir, &err);
  if (!err.empty()) {
    std::fprintf(stderr, "%s (fix or delete it before changing it with this tool)\n", err.c_str());
    return 1;
  }
  if (!edit(cfg, err)) {
    std::fprintf(stderr, "refused: %s\n", err.c_str());
    return 1;
  }
  if (!saveConnectorsConfig(dir, cfg, err)) {
    std::fprintf(stderr, "refused: %s\n", err.c_str());
    return 1;
  }
  std::puts("ok");
  return 0;
}

int cmdSet(const std::string& dir, std::vector<std::string> a) {
  bool asString = false;
  for (auto it = a.begin(); it != a.end();) {
    if (*it == "--string") {
      asString = true;
      it = a.erase(it);
    } else {
      ++it;
    }
  }
  if (a.size() != 3 || !isSection(a[0])) return usage();
  json value;
  try {
    value = asString ? json(a[2]) : json::parse(a[2]);
  } catch (...) {
    value = a[2];
  }
  return editConfig(dir, [&](json& cfg, std::string& err) {
    if (!cfg.contains(a[0]) || !cfg[a[0]].is_object()) cfg[a[0]] = a[0] == "network" ? json::object() : defaultConnectorSection(a[0]);
    cfg[a[0]][a[1]] = value;
    // An enabled module with missing fields is reported by `test` and doctor; refuse real mistakes here.
    for (const auto& p : problemsOf(a[0], cfg[a[0]])) {
      if (a[1] == "enabled" ? p.find("enabled:") == 0 : p.compare(0, a[1].size() + 1, a[1] + ":") == 0) {
        err = p;
        return false;
      }
      if (p.find("unknown field") != std::string::npos) {
        err = p;
        return false;
      }
    }
    return true;
  });
}

int cmdUnset(const std::string& dir, const std::vector<std::string>& a) {
  if (a.empty() || a.size() > 2 || !isSection(a[0])) return usage();
  return editConfig(dir, [&](json& cfg, std::string&) {
    if (a.size() == 1) cfg.erase(a[0]);
    else if (cfg.contains(a[0]) && cfg[a[0]].is_object()) cfg[a[0]].erase(a[1]);
    return true;
  });
}

int cmdEnable(const std::string& dir, const std::string& id, bool on) {
  if (!isConnectorId(id) || id == "clock") return usage();
  return editConfig(dir, [&](json& cfg, std::string&) {
    if (!cfg.contains(id) || !cfg[id].is_object()) cfg[id] = defaultConnectorSection(id);
    cfg[id]["enabled"] = on;
    return true;
  });
}

int cmdTest(const std::string& dir, std::vector<std::string> ids) {
  std::string err;
  json cfg = loadConnectorsConfig(dir, &err);
  if (!err.empty()) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 1;
  }
  json wrapped = {{"connectors", cfg}};
  ModuleEnv env;
  env.configDir = dir;
  if (ids.empty())
    for (const auto& id : connectorIds())
      if (id != "clock" && cfg.contains(id) && cfg[id].is_object() && cfg[id].value("enabled", false)) ids.push_back(id);
  if (ids.empty()) {
    std::puts("no connector is enabled: nothing to test (try: connectors enable weather)");
    return 0;
  }
  int failed = 0;
  for (const auto& id : ids) {
    const Module* m = isConnectorId(id) ? findModule(id) : nullptr;
    if (!m) {
      std::fprintf(stderr, "unknown module: %s\n", id.c_str());
      return 2;
    }
    const ModuleResult r = m->test ? m->test(wrapped, env) : m->check(wrapped, env);
    std::printf("%s %s: %s\n", r.ok ? "PASS" : "FAIL", id.c_str(), r.message.c_str());
    if (!r.ok) {
      ++failed;
      if (!r.repair.empty()) std::printf("     fix: %s\n", r.repair.c_str());
    }
  }
  return failed ? 1 : 0;
}

int cmdCall(const std::string& dir, std::vector<std::string> a) {
  bool wait = false;
  for (auto it = a.begin(); it != a.end();) {
    if (*it == "--wait") {
      wait = true;
      it = a.erase(it);
    } else {
      ++it;
    }
  }
  if (a.empty() || a.size() > 2) return usage();
  json args = json::object();
  if (a.size() == 2) {
    try {
      args = json::parse(a[1]);
    } catch (...) {
      std::fputs("refused: the arguments are not valid JSON\n", stderr);
      return 2;
    }
  }
  std::string err;
  json cfg = loadConnectorsConfig(dir, &err);
  if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
  ConnectorEnv env;
  env.configDir = dir;
  env.firstFetchGraceMs = wait ? 25000 : 800;
  // Tools that the host answers itself (clock, system, the merged calendar) go through the same
  // function the widgets get; connector tools go straight to the hub so a failure can be explained.
  const bool hostTool = a[0] == "calendar.next" || a[0] == "clock.now" || a[0].rfind("system.", 0) == 0;
  if (hostTool) {
    const json config = {{"connectors", cfg}};
    json result;
    if (!makeConfiguredToolFn(config, nullptr, env)(a[0], args, result)) {
      std::printf("%s\n", json{{"ok", false}, {"tool", a[0]}, {"answered", false}}.dump().c_str());
      return 1;
    }
    std::printf("%s\n", result.dump().c_str());
    return 0;
  }
  ConnectorHub hub(cfg, env);
  json result;
  const bool ok = hub.call(a[0], args, result);
  if (wait) hub.waitIdle(25000);
  if (!ok) {
    const json out = {{"ok", false}, {"tool", a[0]}, {"answered", hub.answers(a[0])}, {"modules", hub.status()["modules"]}};
    std::printf("%s\n", out.dump().c_str());
    return 1;
  }
  std::printf("%s\n", result.dump().c_str());
  return 0;
}

int cmdFetch(const std::vector<std::string>& a) {
  HttpRequest req;
  std::string urlEnv;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i] == "--url-env" && i + 1 < a.size()) urlEnv = a[++i];
    else if (a[i] == "--connect-timeout" && i + 1 < a.size()) req.limits.connectTimeoutSec = std::atoi(a[++i].c_str());
    else if (a[i] == "--max-time" && i + 1 < a.size()) req.limits.totalTimeoutSec = std::atoi(a[++i].c_str());
    else if (a[i] == "--max-bytes" && i + 1 < a.size()) req.limits.maxBodyBytes = static_cast<size_t>(std::atoll(a[++i].c_str()));
    else return usage();
  }
  if (urlEnv.empty()) return usage();
  const char* v = std::getenv(urlEnv.c_str());
  if (!v || !*v) {
    std::printf("{\"ok\":false,\"error\":\"missing-env\",\"message\":\"environment variable %s is not set\"}\n", urlEnv.c_str());
    return 1;
  }
  req.url = v;
  req.scrubEnv.push_back(urlEnv);
  const HttpResponse r = httpGet(req);
  const json j = {{"ok", r.ok()}, {"error", fetchErrorName(r.error)}, {"status", r.status}, {"bytes", r.body.size()},
                  {"retryAfter", r.retryAfterSeconds}, {"message", r.message}};
  std::printf("%s\n", j.dump().c_str());
  return r.ok() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> a(argv + 1, argv + argc);
  std::string dir;
  bool haveDir = false;
  if (a.size() >= 2 && a[0] == "--config-dir") {
    dir = a[1];
    haveDir = true;
    a.erase(a.begin(), a.begin() + 2);
  }
  if (a.empty()) return usage();
  const std::string cmd = a[0];
  const std::vector<std::string> rest(a.begin() + 1, a.end());
  if (cmd == "fetch") return cmdFetch(rest);
  if (!haveDir) dir = defaultConfigDir();
  if (dir.empty()) {
    std::fputs("config directory not found (HOME or APPDATA is not set); use --config-dir\n", stderr);
    return 1;
  }
  if (cmd == "list") return cmdList(dir);
  if (cmd == "show") return cmdShow(dir, rest);
  if (cmd == "set") return cmdSet(dir, rest);
  if (cmd == "unset") return cmdUnset(dir, rest);
  if (cmd == "enable" && rest.size() == 1) return cmdEnable(dir, rest[0], true);
  if (cmd == "disable" && rest.size() == 1) return cmdEnable(dir, rest[0], false);
  if (cmd == "test") return cmdTest(dir, rest);
  if (cmd == "call") return cmdCall(dir, rest);
  return usage();
}
