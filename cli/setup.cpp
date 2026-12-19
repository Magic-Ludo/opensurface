#include "setup.hpp"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <optional>

#include "config.hpp"
#include "live.hpp"
#include "pin.hpp"
#include "term.hpp"
#include "tui/app.hpp"

namespace opensurface_cli {
using openui::json;
using term::Tone;

namespace {

// The address proposed by the local preset (Ollama's default port).
constexpr const char* kLocalUrl = "http://localhost:11434/v1/chat/completions";

enum Provider { kOpenRouter = 1, kCustom = 2, kLocal = 3 };

std::string getStr(const json& cfg, const char* sec, const char* key, const std::string& fb) {
  if (cfg.is_object() && cfg.contains(sec) && cfg[sec].is_object() && cfg[sec].contains(key) &&
      cfg[sec][key].is_string())
    return cfg[sec][key].get<std::string>();
  return fb;
}

bool isLocalUrl(const std::string& url) {
  const opensurface::host::LlmUrlCheck c = opensurface::host::checkLlmUrl(url);
  return c.ok && (c.host == "localhost" || c.host == "127.0.0.1" || c.host == "::1");
}

bool isWebAddress(const std::string& s) { return s.rfind("https://", 0) == 0 || s.rfind("http://", 0) == 0; }

std::optional<double> wholeNumber(const std::string& s) {
  try {
    std::size_t used = 0;
    const double v = std::stod(s, &used);
    if (used == s.size()) return v;
  } catch (...) {
  }
  return std::nullopt;
}

struct Ui {
  std::istream& in;
  std::ostream& out;
  term::Style style;
  bool interactive = true;
  bool eof = false;  // the input ended: a question that needs an answer cannot be asked again

  std::string line() {
    std::string s;
    if (!std::getline(in, s)) {
      eof = true;
      return {};
    }
    const std::size_t from = s.find_first_not_of(" \t\r");  // "\r": Windows line endings
    if (from == std::string::npos) return {};
    return s.substr(from, s.find_last_not_of(" \t\r") - from + 1);
  }

  // "label [shown]: ". An empty answer keeps `fallback`.
  std::string ask(const std::string& label, const std::string& fallback, const std::string& shown) {
    out << label << " [" << shown << "]: " << std::flush;
    const std::string s = line();
    return s.empty() ? fallback : s;
  }
  std::string ask(const std::string& label, const std::string& fallback) { return ask(label, fallback, fallback); }

  void error(const std::string& message) { out << "  " << style.paint(Tone::Fail, message) << "\n"; }

  // Numbered menu; returns `fallback` without asking in non-interactive mode.
  int menu(const std::string& question, const std::vector<std::string>& items, int fallback) {
    if (!interactive) return fallback;
    out << question << "\n";
    const int count = static_cast<int>(items.size());
    for (int i = 0; i < count; ++i) out << "  " << i + 1 << ") " << items[static_cast<std::size_t>(i)] << "\n";
    for (;;) {
      const std::string s = ask("Your choice", std::to_string(fallback));
      if (s.size() < 4 && s.find_first_not_of("0123456789") == std::string::npos) {
        const int v = std::stoi(s);
        if (v >= 1 && v <= count) return v;
      }
      error("Please enter a number from 1 to " + std::to_string(count) + ".");
    }
  }

  void step(int number, const std::string& title) {
    out << "\n"
        << style.paint(Tone::Heading, "Step " + std::to_string(number) + "/4 " + style.dash() + " " + title) << "\n";
  }

  void row(const std::string& label, const std::string& value) {
    out << "  " << label << std::string(label.size() < 20 ? 20 - label.size() : 1, ' ') << value << "\n";
  }
};

// The URL of the chosen provider. An entered URL is asked again until it is accepted.
std::string chooseUrl(Ui& ui, int provider, const std::string& current) {
  if (provider == kOpenRouter) {
    const std::string url = isOpenRouterUrl(current) ? current : kOpenRouterUrl;
    ui.out << "API URL: " << url << "\n";
    return url;
  }
  const std::string fallback = provider == kLocal ? (isLocalUrl(current) ? current : kLocalUrl)
                               : apiUrlRefusal(current).empty() ? current
                                                                : kDefaultApiUrl;
  for (;;) {
    const std::string url = ui.ask("API URL", fallback);
    if (const std::string refusal = apiUrlRefusal(url); !refusal.empty()) ui.error(refusal);
    else if (provider == kLocal && !isLocalUrl(url))
      ui.error("That is not a local address: use localhost, 127.0.0.1 or [::1].");
    else return url;
  }
}

// An optional header of OpenRouter. "-" removes it.
std::string chooseHeader(Ui& ui, const std::string& label, const std::string& name, std::string current,
                         bool webAddress) {
  for (;;) {
    std::string value = ui.ask(label, current, current.empty() ? "none" : current);
    if (value == "-") value.clear();
    if (!isHeaderValue(value)) ui.error(name + " cannot hold a control character.");
    else if (webAddress && !value.empty() && !isWebAddress(value))
      ui.error(name + " must start with http:// or https://.");
    else return value;
    current.clear();
  }
}

}  // namespace

int runSetup(const std::vector<std::string>& args, const SetupDeps& deps) {
  std::istream& in = deps.in ? *deps.in : std::cin;
  std::ostream& out = deps.out ? *deps.out : std::cout;
  const term::Style style = deps.out ? term::Style{} : term::styleOf(stdout);
  bool autoMode = false, testConnection = false;
  for (const auto& a : args) {
    if (a == "--yes" || a == "--non-interactive") autoMode = true;
    else if (a == "--test-connection") testConnection = true;
    else { out << "usage: opensurface setup [--yes | --non-interactive] [--test-connection]\n"; return 2; }
  }
  // Full-screen TUI on a real terminal (cli/tui/); otherwise the line-by-line wizard below.
  // --yes/--non-interactive and --test-connection keep their exact line behaviour.
  if (!autoMode && !testConnection) {
    if (auto tui = tui::tryRunSetupTui(deps)) return *tui;
  }
  Ui ui{in, out, style, !autoMode};
  auto cancel = [&] {
    out << "Setup cancelled: nothing was saved.\n";
    return 1;
  };
  std::string cfgDir = deps.configDir.empty() ? configDir() : deps.configDir;
  if (cfgDir.empty()) { out << "config directory not found (HOME/APPDATA missing)\n"; return 1; }
  std::string loadErr;
  json cfg = loadConfigJson(cfgDir, &loadErr);
  auto env = deps.env;
  env.configDir = cfgDir;
  if (env.platform.empty()) env.platform = opensurface::host::modulePlatform();

  out << style.paint(Tone::Heading, std::string("OpenSurface ") + style.dash() + " setup") << "\n"
      << "Platform: " << env.platform << "\n"
      << "Config directory: " << cfgDir << "\n"
      << "No secret will be written: the API key stays in an environment variable.\n";
  if (!loadErr.empty()) out << style.paint(Tone::Warn, loadErr) << "\n";
  if (ui.interactive) {
    out << "(Enter to continue) " << std::flush;
    (void)ui.line();
  }

  // ── Step 1: language model ──
  ui.step(1, "Language model");
  const std::string currentUrl = getStr(cfg, "llm", "url", kDefaultApiUrl);
  const std::string currentModel = getStr(cfg, "llm", "model", kDefaultModel);
  const int current = isOpenRouterUrl(currentUrl) ? kOpenRouter : isLocalUrl(currentUrl) ? kLocal : kCustom;
  const int provider =
      ui.menu("Provider", {"OpenRouter (openrouter.ai)", "Custom OpenAI-compatible URL", "Local server (localhost)"},
              current);
  std::string url = currentUrl;
  if (ui.interactive) {
    url = chooseUrl(ui, provider, currentUrl);
  } else if (const std::string refusal = apiUrlRefusal(url); !refusal.empty()) {
    out << refusal << ". The default URL will be kept.\n";
    url = kDefaultApiUrl;
  }

  // No model is proposed for OpenRouter or a local server the file did not already use.
  std::string model = provider == current || provider == kCustom ? currentModel : std::string();
  if (ui.interactive) {
    const std::string fallback = model;
    for (;;) {
      model = ui.ask("Model", fallback, fallback.empty() ? "required" : fallback);
      if (!model.empty() && isHeaderValue(model)) break;
      if (ui.eof) return cancel();
      ui.error(provider == kOpenRouter ? "A model name is required, such as vendor/model (see openrouter.ai/models)."
                                       : "A model name is required.");
    }
  }
  if (model.empty()) model = kDefaultModel;

  std::string referer, title;
  if (isOpenRouterUrl(url)) {
    referer = getStr(cfg, "llm", "referer", "");
    title = getStr(cfg, "llm", "title", "");
    if (ui.interactive) {
      out << "Two optional headers name your app to OpenRouter (- removes a value).\n";
      referer = chooseHeader(ui, "HTTP-Referer (your site)", kRefererHeader, referer, true);
      title = chooseHeader(ui, "X-OpenRouter-Title (your app)", kTitleHeader, title, false);
    }
  }
  // The idle timeout: seconds without one received byte before a request is abandoned.
  int idle = idleTimeoutOf(cfg);
  if (ui.interactive) {
    const std::string fallback = std::to_string(idle);
    bool rejected = false;
    for (;;) {
      const std::string answer = ui.ask("Idle timeout in seconds, " + std::to_string(kIdleTimeoutMin) + " to " +
                                            std::to_string(kIdleTimeoutMax),
                                        fallback);
      if (rejected && ui.eof) return cancel();  // the input ended while a valid answer was still needed
      if (parseIdleTimeout(answer, idle)) break;
      rejected = true;
      ui.error("Please enter " + idleTimeoutRule() + ".");
    }
  }
  cfg["llm"] = json{{"url", url}, {"model", model}};
  if (!referer.empty()) cfg["llm"]["referer"] = referer;
  if (!title.empty()) cfg["llm"]["title"] = title;
  if (idle != kIdleTimeoutDefault) cfg["llm"][kIdleTimeoutKey] = idle;  // the default is not stored

  const char* keyEnv = apiKeyEnvFor(url);
  const std::string sentKey = keyEnv ? keyEnv : kApiKeyEnv;
  env.hasApiKey = keyEnv != nullptr;  // presence only, never the value
  if (keyEnv) {
    out << "API key (" << keyEnv << "): " << style.paint(Tone::Ok, "present (value never shown)") << "\n";
  } else {
    out << "API key (" << kApiKeyEnv;
    if (isOpenRouterUrl(url)) out << " or " << kOpenRouterKeyEnv;
    out << "): " << style.paint(Tone::Warn, "MISSING") << "\n"
        << "To set it in bash: export " << kApiKeyEnv << "=\"...\"\n"
        << "In PowerShell: $env:" << kApiKeyEnv << "=\"...\"\n";
  }
  if (provider == kLocal)
    out << "The variable must be set even for a server that ignores it (any value).\n";

  const std::string destHost = apiUrlHost(url);
  if (const char* over = std::getenv(kApiUrlEnv); over && *over)
    out << style.paint(Tone::Warn, std::string(kApiUrlEnv) + " is set and wins over this file") << " (host "
        << apiUrlHost(over) << ").\n";
  out << "LLM API destination host: " << destHost << "\n"
      << "The API key in " << sentKey << " will be sent to this host\n"
      << "in the Authorization header, with your request, the system prompt and the\n"
      << "conversation history.\n";
  if (ui.menu("Confirm this destination?", {"yes", "no"}, 1) != 1) return cancel();

  bool wantTest = testConnection || env.testConnections;
  if (ui.interactive && !wantTest) wantTest = ui.menu("Test the connection now?", {"no", "yes"}, 1) == 2;
  if (wantTest) {
    if (!deps.llmProbe) {
      out << "Connection test unavailable in this context.\n";
    } else if (!env.hasApiKey) {
      out << "Connection test skipped: API key missing.\n";
    } else {
      out << "Connection test destination host: " << destHost << "\n";
      std::string detail;
      const bool ok = deps.llmProbe(LiveConfig{url, model, referer, title}, detail);
      if (ok) out << style.paint(Tone::Ok, "LLM connection: OK") << "\n";
      else
        out << style.paint(Tone::Fail, "LLM connection: FAIL") << (detail.empty() ? "" : " (" + detail + ")") << "\n";
    }
  }

  // ── Step 2: host tools ──
  ui.step(2, "Host tools (read-only)");
  {
    // Each tool is tried through the check of the system-tools module on the candidate config.
    json probe = cfg;
    probe["tools"]["system"] = true;
    probe["tools"]["clock"] = true;
    auto res = opensurface::host::findModule("system-tools")->check(probe, env);
    if (res.ok) out << "system.cpu, system.memory, system.disk, clock.now: " << style.paint(Tone::Ok, "OK") << "\n";
    else out << style.paint(Tone::Warn, "Some tools are failing") << " " << style.dash() << " " << res.message << "\n";
  }
  const bool sysOn = ui.menu("Enable the system tools for widgets?", {"yes", "no"}, 1) == 1;
  cfg["tools"]["system"] = sysOn;
  cfg["tools"]["clock"] = sysOn;

  // ── Step 3: display ──
  ui.step(3, "Display");
  cfg["display"]["theme"] =
      ui.menu("Theme", {"dark", "light"}, getStr(cfg, "display", "theme", "dark") == "light" ? 2 : 1) == 2 ? "light"
                                                                                                          : "dark";
  auto scaleText = [&] {
    const double s = cfg["display"].value("scale", 0.0);
    if (s == 0) return std::string("auto");
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", s);
    return std::string(buf);
  };
  if (ui.interactive) {
    const std::string fallback = scaleText();
    for (;;) {
      const std::string answer = ui.ask("Display scale, auto or a number such as 1.5", fallback);
      if (answer == fallback) break;
      if (answer == "auto") {
        cfg["display"]["scale"] = 0;
        break;
      }
      if (const auto s = wholeNumber(answer); s && *s >= 0.5 && *s <= 8) {
        cfg["display"]["scale"] = *s;
        break;
      }
      ui.error("Please enter auto or a number from 0.5 to 8.");
    }
  }

  // ── Step 4: calendar ──
  ui.step(4, "Calendar (.ics, optional)");
  out << "The tool calendar.next gives the next 5 events of a local .ics file.\n"
      << "Recurrences (RRULE) are not expanded. A widget never gives a path: only the\n"
      << "file chosen here is read.\n";
  std::string ics = getStr(cfg, "calendar", "icsPath", "");
  for (;;) {
    if (ui.interactive) ics = ui.ask("Path of the .ics file, - for none", ics, ics.empty() ? "none" : ics);
    if (ics == "-") ics.clear();
    cfg["calendar"]["icsPath"] = ics;
    cfg["tools"]["calendar"] = !ics.empty();
    if (ics.empty()) break;
    const auto res = opensurface::host::findModule("calendar-file")->check(cfg, env);
    if (res.ok) out << "Calendar: " << res.message << "\n";
    else out << style.paint(Tone::Fail, "Calendar: FAIL") << " " << style.dash() << " " << res.message << "\n";
    if (res.ok || !ui.interactive) break;
    ics.clear();  // Enter now means no calendar
  }

  if (wantTest) {
    env.testConnections = true;
    for (const auto& module : opensurface::host::moduleRegistry()) {
      if (!module.test) continue;
      const auto result = module.check(cfg, env);
      out << module.id << ": " << style.paint(result.ok ? Tone::Ok : Tone::Fail, result.ok ? "OK" : "FAIL")
          << " (" << result.message << ")\n";
    }
  }

  // ── Summary ──
  out << "\n" << style.paint(Tone::Heading, "Summary") << "\n";
  ui.row("Provider", provider == kOpenRouter ? "OpenRouter"
                     : provider == kLocal    ? "local server"
                                             : "OpenAI-compatible");
  ui.row("LLM URL", url);
  ui.row("Model", model);
  ui.row("Idle timeout", std::to_string(idle) + " s");
  ui.row("API key", keyEnv ? "present in " + sentKey + " (not shown)" : "missing");
  if (isOpenRouterUrl(url)) {
    ui.row(kRefererHeader, referer.empty() ? "(none)" : referer);
    ui.row(kTitleHeader, title.empty() ? "(none)" : title);
  }
  ui.row("System tools", sysOn ? "enabled" : "disabled");
  ui.row("Theme", getStr(cfg, "display", "theme", "dark"));
  ui.row("Display scale", scaleText());
  ui.row("Calendar", ics.empty() ? "none" : ics);
  out << "LLM API destination host: " << destHost << "\n";
  if (ui.menu("Save this configuration?", {"yes", "no"}, 1) != 1) return cancel();
  std::string err;
  if (!saveConfigJson(cfgDir, cfg, err)) { out << "Failed to write config.json: " << err << "\n"; return 1; }
  out << "Configuration written to " << cfgDir << "/config.json (no secret).\n"
      << "Check at any time: opensurface doctor\n"
      << "To watch an answer arrive in the console: opensurface \"<request>\" --live --stream\n"
      << "To wait longer for one run: --timeout N (idle timeout, " << kIdleTimeoutMin << " to " << kIdleTimeoutMax
      << " s)\n";
  return 0;
}

}  // namespace opensurface_cli
