#include "app.hpp"

#include <cstdlib>
#include <functional>

#include "../../host/connectors.hpp"
#include "../config.hpp"
#include "../live.hpp"
#include "../pin.hpp"
#include "terminal.hpp"
#include "view.hpp"

namespace opensurface_cli::tui {
using openui::json;
namespace {

std::string envStr(const char* name) { const char* v = std::getenv(name); return v ? v : ""; }
std::string cfgStr(const json& cfg, const char* sec, const char* key) {
  if (cfg.is_object() && cfg.contains(sec) && cfg[sec].is_object() && cfg[sec].contains(key) &&
      cfg[sec][key].is_string())
    return cfg[sec][key].get<std::string>();
  return {};
}
std::string destinationUrl(const json& cfg) {
  std::string u = envStr(kApiUrlEnv);
  return u.empty() ? cfgStr(cfg, "llm", "url") : u;
}
bool gateOpen() {
  return shouldUseTui(streamIsTerminal(stdin), streamIsTerminal(stdout), std::getenv("TERM"), terminalSize());
}

void testSelectedModule(Model& m, const SetupDeps& deps, opensurface::host::ModuleEnv env) {
  const std::string id = selectedModuleId(m);
  const auto* module = opensurface::host::findModule(id);
  if (!module) return;
  if (id == "llm") {
    LiveConfig candidate{cfgStr(m.cfg, "llm", "url"), cfgStr(m.cfg, "llm", "model"),
                         cfgStr(m.cfg, "llm", "referer"), cfgStr(m.cfg, "llm", "title")};
    if (!deps.llmProbe) m.addLog("Test connection: unavailable in this context");
    else if (!apiKeyEnvFor(candidate.apiUrl)) m.addLog("Test connection: skipped, API key missing");
    else {
      std::string detail;
      const bool ok = deps.llmProbe(candidate, detail);
      m.addLog(ok ? "Test connection: OK" : "Test connection: FAIL");
      if (!detail.empty()) m.addLog(detail);
    }
    return;
  }
  env.testConnections = true;
  const auto result = module->test ? module->test(m.cfg, env) : module->check(m.cfg, env);
  m.addLog(id + " connection: " + (result.ok ? "OK" : "FAIL"));
  if (!result.message.empty()) m.addLog(result.message);
}

bool saveConnectorEdits(const std::string& dir, const json& before, const json& after, std::string& err) {
  if (before == after) return true;
  json latest = opensurface::host::loadConnectorsConfig(dir, &err);
  if (!err.empty()) return false;
  for (const auto& entry : after.items()) {
    const auto old = before.find(entry.key());
    if (old == before.end() || *old != entry.value()) latest[entry.key()] = entry.value();
  }
  return opensurface::host::saveConnectorsConfig(dir, latest, err);
}

int runLoop(Model& model, Terminal& term, const std::function<void(Model&)>& consumeEffects) {
  Size size = term.size();
  while (!model.quit) {
    Grid g = buildGrid(model, size.cols, size.rows);
    term.draw(g, model.color);
    Key key = term.readKey();
    if (key.type == Key::Type::Resize) { size = term.size(); continue; }
    applyKey(model, key);
    consumeEffects(model);
  }
  return 0;
}

}  // namespace

std::vector<DoctorRow> computeDoctorRows(const json& cfg, const opensurface::host::ModuleEnv& baseEnv) {
  auto env = baseEnv;
  if (env.platform.empty()) env.platform = opensurface::host::modulePlatform();
  env.hasApiKey = apiKeyEnvFor(destinationUrl(cfg)) != nullptr;
  std::vector<DoctorRow> rows;
  for (const auto& mod : opensurface::host::moduleRegistry()) {
    auto r = mod.check(cfg, env);
    DoctorRow row{r.ok ? "OK" : "FAIL", mod.id, r.message, r.repair};
    if (mod.id == "llm" && r.ok) {
      const std::string url = destinationUrl(cfg);
      const char* keyEnv = apiKeyEnvFor(url);
      if (keyEnv && std::string(keyEnv) == kOpenRouterKeyEnv) row.detail += std::string("; key from ") + keyEnv;
      if (std::string over = envStr(kApiUrlEnv); !over.empty()) {
        row.status = "WARN";
        row.detail += std::string("; ") + kApiUrlEnv + " wins over config.json";
        std::string refusal = apiUrlRefusal(over);
        row.detail += refusal.empty() ? " (host " + apiUrlHost(over) + ")" : " and is " + refusal;
      }
      if (!envStr(kModelEnv).empty()) { row.status = "WARN"; row.detail += std::string("; ") + kModelEnv + " wins over config.json"; }
    }
    if (mod.id == "system-tools" && r.ok && !cfg.value("tools", json::object()).value("system", true) &&
        !cfg.value("tools", json::object()).value("clock", true))
      row.status = "WARN";
    rows.push_back(row);
  }
  return rows;
}

std::optional<int> tryRunSetupTui(const SetupDeps& deps) {
  if (deps.in || deps.out) return std::nullopt;  // injected streams: the line wizard (and its tests)
  if (!gateOpen()) return std::nullopt;
  std::string cfgDir = deps.configDir.empty() ? configDir() : deps.configDir;
  if (cfgDir.empty()) return std::nullopt;
  std::string loadErr;
  json cfg = loadConfigJson(cfgDir, &loadErr);
  auto baseEnv = deps.env;
  baseEnv.configDir = cfgDir;
  if (baseEnv.platform.empty()) baseEnv.platform = opensurface::host::modulePlatform();
  std::string connectorErr;
  json savedConnectors = opensurface::host::loadConnectorsConfig(cfgDir, &connectorErr);
  cfg["connectors"] = savedConnectors;

  Model model = initialModel(cfg, cfgDir, baseEnv.platform, false);
  model.unicode = localeIsUtf8();
  model.color = !noColorSet();
  if (!loadErr.empty()) model.addLog(loadErr);
  if (!connectorErr.empty()) model.addLog(connectorErr);
  model.doctorRows = computeDoctorRows(model.cfg, baseEnv);

  Terminal term;
  if (!term.enter()) return std::nullopt;
  auto consume = [&](Model& m) {
    if (m.refreshRequested) { m.refreshRequested = false; m.doctorRows = computeDoctorRows(m.cfg, baseEnv); }
    if (m.testRequested) {
      m.testRequested = false;
      testSelectedModule(m, deps, baseEnv);
      m.doctorRows = computeDoctorRows(m.cfg, baseEnv);
    }
    if (m.saveRequested) {
      m.saveRequested = false;
      std::string err;
      if (saveConnectorEdits(cfgDir, savedConnectors, m.cfg["connectors"], err) && saveConfigJson(cfgDir, m.cfg, err)) {
        savedConnectors = m.cfg["connectors"];
        m.saved = true;
        m.addLog("Configuration written to " + cfgDir + "/config.json (no secret)");
        m.doctorRows = computeDoctorRows(m.cfg, baseEnv);
      } else {
        m.addLog("Save failed: " + err);
      }
    }
  };
  runLoop(model, term, consume);
  term.leave();
  return model.saved ? 0 : 1;  // quitting without a save is the wizard's cancellation code
}

std::optional<int> tryRunDoctorTui(const DoctorDeps& deps) {
  if (deps.in || deps.out) return std::nullopt;
  if (!gateOpen()) return std::nullopt;
  std::string cfgDir = deps.configDir.empty() ? configDir() : deps.configDir;
  if (cfgDir.empty()) return std::nullopt;
  std::string loadErr;
  json cfg = loadConfigJson(cfgDir, &loadErr);
  auto baseEnv = deps.env;
  baseEnv.configDir = cfgDir;
  if (baseEnv.platform.empty()) baseEnv.platform = opensurface::host::modulePlatform();

  Model model = initialModel(cfg, cfgDir, baseEnv.platform, true);
  model.unicode = localeIsUtf8();
  model.color = !noColorSet();
  if (!loadErr.empty()) {
    model.doctorRows.push_back({"FAIL", "config", loadErr, "opensurface reset --all"});
    model.addLog(loadErr);
  }
  auto rows = computeDoctorRows(cfg, baseEnv);
  model.doctorRows.insert(model.doctorRows.end(), rows.begin(), rows.end());

  Terminal term;
  if (!term.enter()) return std::nullopt;
  auto consume = [&](Model& m) {
    if (m.refreshRequested) {
      m.refreshRequested = false;
      m.doctorRows.clear();
      if (!loadErr.empty()) m.doctorRows.push_back({"FAIL", "config", loadErr, "opensurface reset --all"});
      auto fresh = computeDoctorRows(m.cfg, baseEnv);
      m.doctorRows.insert(m.doctorRows.end(), fresh.begin(), fresh.end());
    }
    m.testRequested = false;
    m.saveRequested = false;  // doctor never writes
  };
  runLoop(model, term, consume);
  term.leave();
  for (auto& r : model.doctorRows) if (r.status == "FAIL") return 1;
  return 0;
}

}  // namespace opensurface_cli::tui
