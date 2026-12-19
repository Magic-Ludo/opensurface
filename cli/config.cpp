#include "config.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "live.hpp"

namespace opensurface_cli {
namespace fs = std::filesystem;
using openui::json;

bool isSecretFieldName(const std::string& raw) {
  std::string s;
  for (char c : raw) s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  for (const char* bad : {"key", "secret", "token", "password", "passwd", "credential", "auth"})
    if (s.find(bad) != std::string::npos) return true;
  return false;
}

json defaultConfigJson() {
  return json{{"version", 1},
              {"llm", {{"url", kDefaultApiUrl}, {"model", kDefaultModel}}},
              {"tools", {{"system", true}, {"clock", true}, {"calendar", false}}},
              {"display", {{"scale", 0}, {"theme", "dark"}}},
              {"calendar", {{"icsPath", ""}}}};
}

std::string configFilePath(const std::string& configDir) {
  return (fs::path(configDir) / "config.json").string();
}

// Keeps only the known fields of `src` (with defaults for missing/wrong-typed
// ones). Secret-looking fields anywhere are dropped first.
static json sanitize(const json& src, std::vector<std::string>* warnings = nullptr) {
  json out = defaultConfigJson();
  if (!src.is_object()) return out;
  auto section = [&](const char* name) -> const json* {
    auto it = src.find(name);
    return it != src.end() && it->is_object() ? &*it : nullptr;
  };
  auto copyStr = [&](const char* sec, const char* key) {
    const json* s = section(sec);
    if (s) {
      auto it = s->find(key);
      if (it != s->end() && it->is_string()) out[sec][key] = it->get<std::string>();
    }
  };
  auto copyBool = [&](const char* sec, const char* key) {
    const json* s = section(sec);
    if (s) {
      auto it = s->find(key);
      if (it != s->end() && it->is_boolean()) out[sec][key] = it->get<bool>();
    }
  };
  copyStr("llm", "url");
  copyStr("llm", "model");
  // Optional OpenRouter headers: absent unless the user typed them.
  if (const json* llm = section("llm"))
    for (const char* name : {"referer", "title"}) {
      auto it = llm->find(name);
      if (it != llm->end() && it->is_string() && !it->get<std::string>().empty())
        out["llm"][name] = it->get<std::string>();
    }
  // The idle timeout: a whole number in range, or the default (and a warning when one was written).
  if (const json* llm = section("llm")) {
    auto it = llm->find(kIdleTimeoutKey);
    if (it != llm->end()) {
      if (it->is_number_integer() && it->get<long long>() >= kIdleTimeoutMin &&
          it->get<long long>() <= kIdleTimeoutMax)
        out["llm"][kIdleTimeoutKey] = it->get<int>();
      else if (warnings)
        warnings->push_back(std::string(kIdleTimeoutName) + " in config.json is not valid (" + idleTimeoutRule() +
                            "); " + std::to_string(kIdleTimeoutDefault) + " s is used");
    }
  }
  copyBool("tools", "system");
  copyBool("tools", "clock");
  copyBool("tools", "calendar");
  copyStr("display", "theme");
  copyStr("calendar", "icsPath");
  const json* d = section("display");
  if (d) {
    auto it = d->find("scale");
    if (it != d->end() && it->is_number()) out["display"]["scale"] = it->get<double>();
  }
  return out;
}

bool parseIdleTimeout(std::string_view text, int& seconds) {
  if (text.empty() || text.size() > 4) return false;
  int value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    value = value * 10 + (c - '0');
  }
  if (value < kIdleTimeoutMin || value > kIdleTimeoutMax) return false;
  seconds = value;
  return true;
}

std::string idleTimeoutRule() {
  return "a whole number of seconds from " + std::to_string(kIdleTimeoutMin) + " to " +
         std::to_string(kIdleTimeoutMax);
}

int idleTimeoutOf(const json& config) {
  if (config.is_object() && config.contains("llm") && config["llm"].is_object()) {
    const auto it = config["llm"].find(kIdleTimeoutKey);
    if (it != config["llm"].end() && it->is_number_integer() && it->get<long long>() >= kIdleTimeoutMin &&
        it->get<long long>() <= kIdleTimeoutMax)
      return it->get<int>();
  }
  return kIdleTimeoutDefault;
}

json loadConfigJson(const std::string& configDir, std::string* err, std::vector<std::string>* warnings) {
  if (err) err->clear();
  if (warnings) warnings->clear();
  std::ifstream f(configFilePath(configDir), std::ios::binary);
  if (!f) return defaultConfigJson();  // absence is the normal first-run case
  std::ostringstream ss;
  ss << f.rdbuf();
  try {
    json cfg = sanitize(json::parse(ss.str()), warnings);
    // On load, a non-conforming LLM URL is reported with its destination
    // host (never a key, never credentials). The value is kept in the
    // returned JSON so doctor can report the llm module itself; every
    // sender (runLive, edit, --live) refuses it before any request.
    if (const std::string refusal =
            apiUrlRefusal(cfg["llm"]["url"].is_string() ? cfg["llm"]["url"].get<std::string>() : std::string{});
        !refusal.empty() && err)
      *err = "config.json: " + refusal + "; fix it with: opensurface setup";
    return cfg;
  } catch (...) {
    if (err) *err = "config.json unreadable (invalid JSON): default values used";
    return defaultConfigJson();
  }
}

bool saveConfigJson(const std::string& configDir, const json& cfg, std::string& err) {
  err.clear();
  if (configDir.empty()) { err = "config directory not found"; return false; }
  std::error_code ec;
  fs::create_directories(configDir, ec);
  if (ec) { err = "cannot create the config directory: " + ec.message(); return false; }
  fs::path finalPath = fs::path(configDir) / "config.json";
  fs::path tmpPath = fs::path(configDir) / ".config.json.tmp";
  {
    std::ofstream f(tmpPath, std::ios::binary | std::ios::trunc);
    if (!f) { err = "cannot write: " + tmpPath.string(); return false; }
    f << sanitize(cfg).dump(2) << "\n";
    f.flush();
    if (!f) { err = "cannot write: " + tmpPath.string(); return false; }
  }
  fs::rename(tmpPath, finalPath, ec);
  if (ec) {
    fs::remove(tmpPath, ec);
    err = "cannot rename: " + ec.message();
    return false;
  }
  return true;
}

}  // namespace opensurface_cli
