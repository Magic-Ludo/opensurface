#include "doctor.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>

#include "../host/connectors.hpp"
#include "config.hpp"
#include "live.hpp"
#include "pin.hpp"
#include "term.hpp"
#include "tui/app.hpp"

namespace opensurface_cli {
namespace fs = std::filesystem;
using openui::json;
using opensurface::host::Module;
using opensurface::host::ModuleResult;

namespace {

std::string dirOf(const DoctorDeps& deps) { return deps.configDir.empty() ? configDir() : deps.configDir; }

std::string environment(const char* name) {
  const char* v = std::getenv(name);
  return v ? v : "";
}

std::string configString(const json& cfg, const char* section, const char* key) {
  if (cfg.is_object() && cfg.contains(section) && cfg[section].is_object() && cfg[section].contains(key) &&
      cfg[section][key].is_string())
    return cfg[section][key].get<std::string>();
  return {};
}

// The URL the key would be sent to: the environment wins over config.json.
std::string destinationUrl(const json& cfg) {
  const std::string url = environment(kApiUrlEnv);
  return url.empty() ? configString(cfg, "llm", "url") : url;
}

opensurface::host::ModuleEnv envOf(const json& cfg, const DoctorDeps& deps) {
  auto env = deps.env;
  env.configDir = dirOf(deps);
  if (env.platform.empty()) env.platform = opensurface::host::modulePlatform();
  env.hasApiKey = apiKeyEnvFor(destinationUrl(cfg)) != nullptr;
  return env;
}

struct CheckLine { const Module* module; ModuleResult result; };

std::vector<CheckLine> checkAll(const json& cfg, const DoctorDeps& deps) {
  auto env = envOf(cfg, deps);
  std::vector<CheckLine> out;
  for (const auto& m : opensurface::host::moduleRegistry()) out.push_back({&m, m.check(cfg, env)});
  return out;
}

int usageReset(std::ostream& out) {
  out << "usage: opensurface reset [--all | --failed | <module>] [--widgets] [--yes]\nmodules:";
  for (const auto& module : opensurface::host::moduleRegistry()) out << ' ' << module.id;
  out << '\n';
  return 2;
}

// Widgets deletion, strictly inside <configDir>/widgets: only regular
// *.owidget files directly in that directory; a symlink is removed itself,
// never followed; anything whose canonical parent differs is refused.
bool deleteWidgets(const std::string& cfgDir, std::ostream& out, std::string& err) {
  fs::path wdir = fs::path(cfgDir) / "widgets";
  std::error_code ec;
  if (!fs::is_directory(wdir, ec)) { out << "no pinned widget to delete\n"; return true; }
  fs::path canonDir = fs::weakly_canonical(wdir, ec);
  if (ec) { err = "widgets directory unreadable: " + ec.message(); return false; }
  std::vector<fs::path> targets;
  for (const auto& e : fs::directory_iterator(wdir, ec)) {
    if (e.path().extension() != ".owidget") continue;
    if (!e.is_regular_file(ec) && !e.is_symlink(ec)) continue;
    fs::path canonParent = fs::weakly_canonical(e.path(), ec).parent_path();
    if (ec || canonParent != canonDir) continue;  // anti-traversee: on ne suit pas
    targets.push_back(e.path());
  }
  for (const auto& t : targets) {
    std::error_code rec;
    if (!fs::remove(t, rec) || rec) { err = "cannot delete: " + t.filename().string(); return false; }
    out << "widget deleted: " << t.filename().string() << "\n";
  }
  if (targets.empty()) out << "no pinned widget to delete\n";
  return true;
}

std::vector<fs::path> listWidgetFiles(const std::string& cfgDir) {
  std::vector<fs::path> out;
  fs::path wdir = fs::path(cfgDir) / "widgets";
  std::error_code ec;
  if (!fs::is_directory(wdir, ec)) return out;
  for (const auto& e : fs::directory_iterator(wdir, ec))
    if (e.path().extension() == ".owidget") out.push_back(e.path());
  return out;
}

struct Row {
  enum Status { Ok, Warn, Fail } status;
  std::string module, detail, repair;
};

// A module result as a row of the table, with what only the CLI knows: the environment variables
// that win over config.json, and tools switched off.
Row rowOf(const CheckLine& line, const json& cfg) {
  const ModuleResult& r = line.result;
  Row row{r.ok ? Row::Ok : Row::Fail, line.module->id, r.message, r.repair};
  if (row.module == "llm") {
    const std::string url = destinationUrl(cfg);
    const char* keyEnv = apiKeyEnvFor(url);
    if (!r.ok) {
      if (!keyEnv && isOpenRouterUrl(url))
        row.repair += std::string(" (") + kOpenRouterKeyEnv + " also works for openrouter.ai)";
      return row;
    }
    if (keyEnv && std::string(keyEnv) == kOpenRouterKeyEnv) row.detail += std::string("; key from ") + keyEnv;
    if (const std::string override = environment(kApiUrlEnv); !override.empty()) {
      row.status = Row::Warn;
      row.detail += std::string("; ") + kApiUrlEnv + " wins over config.json";
      const std::string refusal = apiUrlRefusal(override);
      row.detail += refusal.empty() ? " (host " + apiUrlHost(override) + ")" : " and is " + refusal;
    }
    if (!environment(kModelEnv).empty()) {
      row.status = Row::Warn;
      row.detail += std::string("; ") + kModelEnv + " wins over config.json";
    }
  }
  if (row.module == "system-tools" && r.ok && !cfg["tools"].value("system", true) &&
      !cfg["tools"].value("clock", true))
    row.status = Row::Warn;
  return row;
}

void printTable(std::ostream& out, const term::Style& style, const std::vector<Row>& rows) {
  constexpr std::size_t kStatus = 8, kModule = 15;
  auto pad = [](const std::string& s, std::size_t width) {
    return std::string(width > s.size() ? width - s.size() : 1, ' ');
  };
  out << style.paint(term::Tone::Heading, "STATUS" + pad("STATUS", kStatus) + "MODULE" + pad("MODULE", kModule) +
                                              "DETAIL")
      << "\n";
  std::size_t counts[3] = {0, 0, 0};
  for (const Row& row : rows) {
    ++counts[row.status];
    const std::string word = row.status == Row::Ok ? "OK" : row.status == Row::Warn ? "WARN" : "FAIL";
    const term::Tone tone = row.status == Row::Ok     ? term::Tone::Ok
                            : row.status == Row::Warn ? term::Tone::Warn
                                                      : term::Tone::Fail;
    out << style.paint(tone, word) << pad(word, kStatus) << row.module << pad(row.module, kModule) << row.detail
        << "\n";
    if (row.status == Row::Fail) out << std::string(kStatus + kModule, ' ') << "repair: " << row.repair << "\n";
  }
  out << "\n"
      << rows.size() << " checks: " << counts[Row::Ok] << " OK, " << counts[Row::Warn] << " WARN, " << counts[Row::Fail]
      << " FAIL\n";
}

bool confirm(std::istream& in, std::ostream& out, const std::string& question) {
  out << question << " [y/N] " << std::flush;
  std::string line;
  if (!std::getline(in, line)) return false;
  return line == "o" || line == "O" || line == "oui" || line == "y" || line == "Y" || line == "yes";
}

}  // namespace

int runDoctor(const std::vector<std::string>& args, const DoctorDeps& input) {
  DoctorDeps deps = input;
  std::ostream& out = deps.out ? *deps.out : std::cout;
  if (args == std::vector<std::string>{"--test-connection"}) deps.env.testConnections = true;
  else if (!args.empty()) { out << "usage: opensurface doctor [--test-connection]\n"; return 2; }
  // Full-screen TUI on a real terminal (cli/tui/); otherwise the table below.
  if (!deps.env.testConnections)
    if (auto tui = tui::tryRunDoctorTui(deps)) return *tui;
  const term::Style style = deps.out ? term::Style{} : term::styleOf(stdout);
  const std::string cfgDir = dirOf(deps);
  out << style.paint(term::Tone::Heading, std::string("OpenSurface ") + style.dash() + " doctor") << "\n";
  if (cfgDir.empty()) {
    printTable(out, style,
               {{Row::Fail, "config", "config directory not found", "set HOME (or APPDATA on Windows)"}});
    return 1;
  }
  out << "Config directory: " << cfgDir << "\n\n";
  std::string err;
  std::vector<std::string> warnings;
  const json cfg = loadConfigJson(cfgDir, &err, &warnings);
  std::vector<Row> rows;
  if (!err.empty()) rows.push_back({Row::Fail, "config", err, "opensurface reset --all"});
  for (const auto& warning : warnings) rows.push_back({Row::Warn, "config", warning, ""});
  for (const auto& line : checkAll(cfg, deps)) rows.push_back(rowOf(line, cfg));
  printTable(out, style, rows);
  out << "LLM idle timeout: " << idleTimeoutOf(cfg) << " s (" << kIdleTimeoutName
      << "; change it in opensurface setup, or with --timeout N on --live and edit)\n"
      << "To watch an answer arrive in the console: opensurface \"<request>\" --live --stream\n";
  for (const Row& row : rows)
    if (row.status == Row::Fail) return 1;
  return 0;
}

int runReset(const std::vector<std::string>& args, const DoctorDeps& deps) {
  std::istream& in = deps.in ? *deps.in : std::cin;
  std::ostream& out = deps.out ? *deps.out : std::cout;
  bool all = false, failedOnly = false, widgets = false, yes = false;
  std::string moduleId;
  for (const auto& a : args) {
    if (a == "--all") all = true;
    else if (a == "--failed") failedOnly = true;
    else if (a == "--widgets") widgets = true;
    else if (a == "--yes") yes = true;
    else if (!a.empty() && a[0] == '-') return usageReset(out);
    else if (moduleId.empty()) moduleId = a;
    else return usageReset(out);
  }
  if ((all ? 1 : 0) + (failedOnly ? 1 : 0) + (moduleId.empty() ? 0 : 1) > 1) return usageReset(out);
  if (!all && !failedOnly && moduleId.empty()) return usageReset(out);
  if (!moduleId.empty() && !opensurface::host::findModule(moduleId)) {
    out << "unknown module: " << moduleId << "\n";
    return usageReset(out);
  }
  std::string cfgDir = dirOf(deps);
  if (cfgDir.empty()) { out << "config directory not found\n"; return 1; }
  // Anti-traversal: only act under the resolved config directory.
  std::error_code ec;
  fs::path canonCfg = fs::weakly_canonical(fs::path(cfgDir), ec);
  if (ec) { out << "config directory unreadable\n"; return 1; }

  json cfg = loadConfigJson(cfgDir);
  std::vector<const Module*> selected;
  if (all) {
    for (const auto& m : opensurface::host::moduleRegistry()) selected.push_back(&m);
  } else if (failedOnly) {
    for (const auto& line : checkAll(cfg, deps))
      if (!line.result.ok) selected.push_back(line.module);
    if (selected.empty()) out << "no failing module: nothing to reset\n";
  } else {
    selected.push_back(opensurface::host::findModule(moduleId));
  }

  if (widgets) {
    auto files = listWidgetFiles(canonCfg.string());
    out << "widgets that would be deleted (" << files.size() << "):\n";
    for (const auto& f : files) out << "  " << f.filename().string() << "\n";
  }
  if (!yes && (!selected.empty() || widgets)) {
    if (!confirm(in, out, "confirm the reset?")) {
      out << "cancelled: nothing was changed\n";
      return 1;
    }
  }

  bool resetConfig = false, resetConnectors = false;
  std::string err;
  for (const Module* m : selected) {
    if (opensurface::host::isConnectorId(m->id) && m->id != "clock") {
      if (!resetConnectors) {
        cfg["connectors"] = opensurface::host::loadConnectorsConfig(canonCfg.string(), &err);
        if (!err.empty() && !all) { out << "reset failed: " << err << "\n"; return 1; }
      }
      resetConnectors = true;
    } else resetConfig = true;
    m->reset(cfg);
  }
  if (resetConnectors && !opensurface::host::saveConnectorsConfig(canonCfg.string(), cfg["connectors"], err)) {
    out << "write failed: " << err << "\n";
    return 1;
  }
  if (resetConfig && !saveConfigJson(canonCfg.string(), cfg, err)) { out << "write failed: " << err << "\n"; return 1; }
  for (const Module* m : selected) out << "module reset: " << m->id << "\n";
  if (widgets) {
    std::string err;
    if (!deleteWidgets(canonCfg.string(), out, err)) { out << "widgets failed: " << err << "\n"; return 1; }
  }
  return 0;
}

}  // namespace opensurface_cli
