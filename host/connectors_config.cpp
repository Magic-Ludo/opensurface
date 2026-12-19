// connectors.json: defaults, validation, persistence; the URL-from-environment rule; JSON paths.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "connectors.hpp"
#include "connectors_internal.hpp"

namespace fs = std::filesystem;

namespace opensurface::host {
using openui::json;

namespace detail {

bool readFileLimited(const std::string& path, size_t maxBytes, std::string& out, bool* tooBig) {
  if (tooBig) *tooBig = false;
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) return false;
  const auto size = fs::file_size(path, ec);
  if (ec) return false;
  if (size > maxBytes) {
    if (tooBig) *tooBig = true;
    return false;
  }
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

bool atomicWriteFile(const std::string& dir, const std::string& name, const std::string& content, std::string& err) {
  err.clear();
  if (dir.empty()) {
    err = "config directory not found (HOME/APPDATA missing)";
    return false;
  }
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    err = "cannot create the config directory: " + ec.message();
    return false;
  }
  const fs::path tmp = fs::path(dir) / ("." + name + ".tmp");
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) {
      err = "cannot write " + name;
      return false;
    }
    f << content;
    f.flush();
    if (!f) {
      err = "cannot write " + name;
      fs::remove(tmp, ec);
      return false;
    }
  }
  fs::rename(tmp, fs::path(dir) / name, ec);
  if (ec) {
    fs::remove(tmp, ec);
    err = "cannot replace " + name + ": " + ec.message();
    return false;
  }
  return true;
}

bool validUtf8(const std::string& s) {
  size_t i = 0, n = s.size();
  while (i < n) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const size_t len = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
    if (len == 0 || i + len > n) return false;
    for (size_t k = 1; k < len; ++k)
      if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
    if (len == 3 && c == 0xE0 && static_cast<unsigned char>(s[i + 1]) < 0xA0) return false;
    if (len == 3 && c == 0xED && static_cast<unsigned char>(s[i + 1]) >= 0xA0) return false;
    if (len == 4 && c == 0xF0 && static_cast<unsigned char>(s[i + 1]) < 0x90) return false;
    if (len == 4 && c == 0xF4 && static_cast<unsigned char>(s[i + 1]) >= 0x90) return false;
    i += len;
  }
  return true;
}

}  // namespace detail

std::string defaultConfigDir() {
  auto envOr = [](const char* name) {
    const char* v = std::getenv(name);
    return v && *v ? std::string(v) : std::string();
  };
#if defined(_WIN32)
  const std::string appdata = envOr("APPDATA");
  if (!appdata.empty()) return (fs::path(appdata) / "opensurface").string();
  const std::string profile = envOr("USERPROFILE");
  if (profile.empty()) return {};
  return (fs::path(profile) / "AppData" / "Roaming" / "opensurface").string();
#else
  const std::string xdg = envOr("XDG_CONFIG_HOME");
  if (!xdg.empty()) return (fs::path(xdg) / "opensurface").string();
  const std::string home = envOr("HOME");
  if (home.empty()) return {};
  return (fs::path(home) / ".config" / "opensurface").string();
#endif
}

// ───────────────────────── ids and defaults ─────────────────────────

const std::vector<std::string>& connectorIds() {
  static const std::vector<std::string> ids = {"clock", "weather", "news", "github", "calendar-link", "todo", "notes", "json-source"};
  return ids;
}

bool isConnectorId(const std::string& id) {
  const auto& ids = connectorIds();
  return std::find(ids.begin(), ids.end(), id) != ids.end();
}

json defaultConnectorSection(const std::string& id) {
  if (id == "clock") return json::object();
  if (id == "weather") return json{{"enabled", false}, {"city", ""}, {"units", "metric"}, {"refreshSeconds", 600}};
  if (id == "news") return json{{"enabled", false}, {"urlEnv", ""}, {"maxItems", 8}, {"refreshSeconds", 900}};
  if (id == "github") return json{{"enabled", false}, {"repos", json::array()}, {"maxItems", 5}, {"refreshSeconds", 1800}};
  if (id == "calendar-link") return json{{"enabled", false}, {"urlEnv", ""}, {"refreshSeconds", 900}};
  if (id == "json-source") return json{{"enabled", false}, {"urlEnv", ""}, {"values", json::object()}, {"refreshSeconds", 300}};
  if (id == "todo") return json{{"enabled", false}, {"maxItems", 100}};
  if (id == "notes") return json{{"enabled", false}, {"maxBytes", 16384}};
  return json::object();
}

// ───────────────────────── validation ─────────────────────────

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool validEnvName(const std::string& n) {
  if (n.empty() || n.size() > 64) return false;
  if (!(std::isalpha(static_cast<unsigned char>(n[0])) || n[0] == '_')) return false;
  return std::all_of(n.begin(), n.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}

bool reservedEnvName(const std::string& n) { return n == "OPENSURFACE_LLM_API_KEY" || n == "OPENROUTER_API_KEY"; }

// A query parameter name that suggests a secret travelling in the URL.
bool secretLikeParam(const std::string& name) {
  const std::string n = lower(name);
  for (const char* w : {"token", "key", "secret", "pass", "auth", "sig", "private", "session", "credential", "cred"})
    if (n.find(w) != std::string::npos) return true;
  return false;
}

void checkKeys(const json& section, std::initializer_list<const char*> allowed, std::vector<std::string>& out) {
  for (auto it = section.begin(); it != section.end(); ++it) {
    bool ok = false;
    for (const char* a : allowed)
      if (it.key() == a) ok = true;
    if (!ok) out.push_back(it.key() + ": unknown field");
  }
}

void checkEnabled(const json& s, std::vector<std::string>& out) {
  if (s.contains("enabled") && !s["enabled"].is_boolean()) out.push_back("enabled: must be true or false");
}

bool isInt(const json& v) { return v.is_number_integer(); }

void checkRefresh(const json& s, std::vector<std::string>& out) {
  if (!s.contains("refreshSeconds")) return;
  const json& v = s["refreshSeconds"];
  if (!isInt(v)) out.push_back("refreshSeconds: must be a whole number of seconds");
  else if (v.get<long long>() < kMinRefreshSeconds) out.push_back("refreshSeconds: must be at least " + std::to_string(kMinRefreshSeconds) + " seconds");
  else if (v.get<long long>() > kMaxRefreshSeconds) out.push_back("refreshSeconds: must be at most " + std::to_string(kMaxRefreshSeconds));
}

void checkIntRange(const json& s, const char* field, long long lo, long long hi, std::vector<std::string>& out) {
  if (!s.contains(field)) return;
  const json& v = s[field];
  if (!isInt(v) || v.get<long long>() < lo || v.get<long long>() > hi)
    out.push_back(std::string(field) + ": must be a whole number from " + std::to_string(lo) + " to " + std::to_string(hi));
}

// urlEnv: the NAME of the variable that holds the address.
void checkUrlEnv(const json& s, std::vector<std::string>& out) {
  if (!s.contains("urlEnv")) return;
  if (!s["urlEnv"].is_string()) {
    out.push_back("urlEnv: must be the NAME of an environment variable");
    return;
  }
  const std::string n = s["urlEnv"].get<std::string>();
  if (n.empty()) return;
  if (!validEnvName(n)) out.push_back("urlEnv: must be the NAME of an environment variable (letters, digits, underscore), not a URL");
  else if (reservedEnvName(n)) out.push_back("urlEnv: " + n + " holds an API key and cannot be used as an address");
}

// A public URL kept in the configuration (news only). Never echoes the URL.
void checkPublicUrl(const std::string& field, const json& v, std::vector<std::string>& out) {
  if (!v.is_string()) {
    out.push_back(field + ": must be a string");
    return;
  }
  const std::string url = v.get<std::string>();
  if (url.empty()) return;
  std::string reason;
  if (!connectorUrlAllowed(url, reason)) {
    out.push_back(field + ": " + reason);
    return;
  }
  UrlParts parts;
  parseUrl(url, parts);
  const size_t q = parts.target.find('?');
  if (q != std::string::npos) {
    std::stringstream ss(parts.target.substr(q + 1));
    std::string pair;
    while (std::getline(ss, pair, '&')) {
      const std::string name = pair.substr(0, pair.find('='));
      if (secretLikeParam(name)) {
        out.push_back(field + ": the address carries a '" + name + "' parameter, which looks private; keep it in an environment variable and set urlEnv instead");
        return;
      }
    }
  }
}

void checkBase(const std::string& field, const json& s, std::vector<std::string>& out) {
  if (!s.contains(field)) return;
  if (!s[field].is_string()) {
    out.push_back(field + ": must be a string");
    return;
  }
  const std::string url = s[field].get<std::string>();
  if (url.empty()) return;
  std::string reason;
  if (!connectorUrlAllowed(url, reason)) out.push_back(field + ": " + reason);
}

bool hasUrl(const json& s) { return s.contains("url") && s["url"].is_string() && !s["url"].get<std::string>().empty(); }
bool hasUrlEnv(const json& s) { return s.contains("urlEnv") && s["urlEnv"].is_string() && !s["urlEnv"].get<std::string>().empty(); }
bool isEnabled(const json& s) { return s.contains("enabled") && s["enabled"].is_boolean() && s["enabled"].get<bool>(); }

bool validRepo(const std::string& r) {
  // owner/name or owner/name@branch
  const size_t slash = r.find('/');
  if (slash == std::string::npos || slash == 0) return false;
  const size_t at = r.find('@', slash);
  const std::string owner = r.substr(0, slash);
  const std::string name = r.substr(slash + 1, at == std::string::npos ? std::string::npos : at - slash - 1);
  const std::string branch = at == std::string::npos ? "" : r.substr(at + 1);
  auto part = [](const std::string& p, bool allowSlash) {
    if (p.empty() || p.size() > 100 || p == "." || p == "..") return false;
    return std::all_of(p.begin(), p.end(), [&](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_' || c == '.' || (allowSlash && c == '/'); });
  };
  if (!part(owner, false) || !part(name, false)) return false;
  if (at != std::string::npos && (!part(branch, true) || branch.find("..") != std::string::npos)) return false;
  return true;
}

}  // namespace

std::vector<std::string> validateNetwork(const json& n) {
  std::vector<std::string> out;
  if (!n.is_object()) return {"network: must be an object"};
  checkKeys(n, {"connectTimeoutSec", "totalTimeoutSec", "maxBytes"}, out);
  checkIntRange(n, "connectTimeoutSec", 1, 30, out);
  checkIntRange(n, "totalTimeoutSec", 2, 60, out);
  checkIntRange(n, "maxBytes", 16384, 4 * 1024 * 1024, out);
  return out;
}

std::vector<std::string> validateConnector(const std::string& id, const json& s) {
  std::vector<std::string> out;
  if (!isConnectorId(id)) return {"unknown connector: " + id};
  if (!s.is_object()) return {"section must be an object"};
  if (id == "clock") {
    checkKeys(s, {}, out);
    return out;
  }
  if (id == "weather") {
    checkKeys(s, {"enabled", "city", "latitude", "longitude", "units", "refreshSeconds", "baseUrl", "geocodingBaseUrl"}, out);
    checkEnabled(s, out);
    checkRefresh(s, out);
    bool haveCity = false;
    if (s.contains("city")) {
      if (!s["city"].is_string()) out.push_back("city: must be a string");
      else {
        const std::string c = s["city"].get<std::string>();
        haveCity = !c.empty();
        if (c.size() > 80) out.push_back("city: at most 80 bytes");
        if (std::any_of(c.begin(), c.end(), [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; })) out.push_back("city: control characters are not allowed");
        if (!detail::validUtf8(c)) out.push_back("city: must be UTF-8");
      }
    }
    const bool haveLat = s.contains("latitude"), haveLon = s.contains("longitude");
    if (haveLat != haveLon) out.push_back("latitude and longitude go together");
    if (haveLat && (!s["latitude"].is_number() || s["latitude"].get<double>() < -90 || s["latitude"].get<double>() > 90)) out.push_back("latitude: a number from -90 to 90");
    if (haveLon && (!s["longitude"].is_number() || s["longitude"].get<double>() < -180 || s["longitude"].get<double>() > 180)) out.push_back("longitude: a number from -180 to 180");
    if (s.contains("units") && !(s["units"].is_string() && (s["units"] == "metric" || s["units"] == "imperial"))) out.push_back("units: must be \"metric\" or \"imperial\"");
    checkBase("baseUrl", s, out);
    checkBase("geocodingBaseUrl", s, out);
    if (isEnabled(s) && !haveCity && !(haveLat && haveLon)) out.push_back("city: set a city name, or latitude and longitude");
    return out;
  }
  if (id == "news") {
    checkKeys(s, {"enabled", "url", "urlEnv", "maxItems", "refreshSeconds"}, out);
    checkEnabled(s, out);
    checkRefresh(s, out);
    checkIntRange(s, "maxItems", 1, 20, out);
    if (s.contains("url")) checkPublicUrl("url", s["url"], out);
    checkUrlEnv(s, out);
    if (hasUrl(s) && hasUrlEnv(s)) out.push_back("url: set either url or urlEnv, not both");
    if (isEnabled(s) && !hasUrl(s) && !hasUrlEnv(s)) out.push_back("urlEnv: set the name of the environment variable that holds the feed address (or url for a public feed)");
    return out;
  }
  if (id == "github") {
    checkKeys(s, {"enabled", "repos", "maxItems", "refreshSeconds", "baseUrl"}, out);
    checkEnabled(s, out);
    checkRefresh(s, out);
    checkIntRange(s, "maxItems", 1, 20, out);
    checkBase("baseUrl", s, out);
    size_t n = 0;
    if (s.contains("repos")) {
      if (!s["repos"].is_array()) out.push_back("repos: must be a list of \"owner/name\" or \"owner/name@branch\"");
      else {
        n = s["repos"].size();
        if (n > 5) out.push_back("repos: at most 5 repositories");
        for (const auto& r : s["repos"])
          if (!r.is_string() || !validRepo(r.get<std::string>())) out.push_back("repos: each entry must look like owner/name or owner/name@branch");
      }
    }
    if (isEnabled(s) && n == 0) out.push_back("repos: list at least one repository");
    return out;
  }
  if (id == "calendar-link") {
    if (s.contains("url")) out.push_back("url: a calendar link is private; keep it in an environment variable and set urlEnv to its name");
    checkKeys(s, {"enabled", "urlEnv", "refreshSeconds", "url"}, out);
    checkEnabled(s, out);
    checkRefresh(s, out);
    checkUrlEnv(s, out);
    if (isEnabled(s) && !hasUrlEnv(s)) out.push_back("urlEnv: set the name of the environment variable that holds the .ics link");
    return out;
  }
  if (id == "json-source") {
    if (s.contains("url")) out.push_back("url: the address may carry a token; keep it in an environment variable and set urlEnv to its name");
    checkKeys(s, {"enabled", "urlEnv", "values", "refreshSeconds", "url"}, out);
    checkEnabled(s, out);
    checkRefresh(s, out);
    checkUrlEnv(s, out);
    if (s.contains("values")) {
      if (!s["values"].is_object()) out.push_back("values: must map names to paths");
      else {
        if (s["values"].size() > 16) out.push_back("values: at most 16 values");
        for (auto it = s["values"].begin(); it != s["values"].end(); ++it) {
          const std::string& k = it.key();
          const bool nameOk = !k.empty() && k.size() <= 32 && std::isalpha(static_cast<unsigned char>(k[0])) &&
                              std::all_of(k.begin(), k.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
          if (!nameOk) out.push_back("values: names are letters, digits and underscore, starting with a letter");
          else if (!it.value().is_string() || !validJsonPath(it.value().get<std::string>())) out.push_back("values." + k + ": not a valid path (example: data.items[0].price)");
        }
      }
    }
    if (isEnabled(s) && !hasUrlEnv(s)) out.push_back("urlEnv: set the name of the environment variable that holds the JSON address");
    if (isEnabled(s) && (!s.contains("values") || !s["values"].is_object() || s["values"].empty())) out.push_back("values: list at least one value to extract");
    return out;
  }
  if (id == "todo") {
    checkKeys(s, {"enabled", "maxItems"}, out);
    checkEnabled(s, out);
    checkIntRange(s, "maxItems", 1, 500, out);
    return out;
  }
  if (id == "notes") {
    checkKeys(s, {"enabled", "maxBytes"}, out);
    checkEnabled(s, out);
    checkIntRange(s, "maxBytes", 16, 65536, out);
    return out;
  }
  return out;
}

// ───────────────────────── file ─────────────────────────

json loadConnectorsConfig(const std::string& dir, std::string* err) {
  if (err) err->clear();
  if (dir.empty()) return json::object();
  std::string text;
  bool tooBig = false;
  if (!detail::readFileLimited((fs::path(dir) / "connectors.json").string(), 256 * 1024, text, &tooBig)) {
    if (tooBig && err) *err = "connectors.json is too large";
    return json::object();
  }
  try {
    json j = json::parse(text);
    if (!j.is_object()) throw std::runtime_error("not an object");
    return j;
  } catch (...) {
    if (err) *err = "connectors.json is unreadable (invalid JSON): connectors are disabled until it is fixed";
    return json::object();
  }
}

bool saveConnectorsConfig(const std::string& dir, const json& cfg, std::string& err) {
  err.clear();
  if (!cfg.is_object()) {
    err = "connectors.json must hold an object";
    return false;
  }
  for (auto it = cfg.begin(); it != cfg.end(); ++it) {
    std::vector<std::string> problems;
    if (it.key() == "network") problems = validateNetwork(it.value());
    else if (isConnectorId(it.key())) problems = validateConnector(it.key(), it.value());
    else problems = {"unknown section"};
    if (!problems.empty()) {
      err = it.key() + ": " + problems.front();
      return false;
    }
  }
  return detail::atomicWriteFile(dir, "connectors.json", cfg.dump(2) + "\n", err);
}

json connectorsConfigFor(const json& config, const std::string& dir) {
  if (config.is_object() && config.contains("connectors") && config["connectors"].is_object()) return config["connectors"];
  return loadConnectorsConfig(dir.empty() ? defaultConfigDir() : dir);
}

std::string connectorUrlFromEnv(const json& section, const ConnectorEnv& env, std::string* envName) {
  if (envName) envName->clear();
  if (!section.is_object() || !section.contains("urlEnv") || !section["urlEnv"].is_string()) return {};
  const std::string name = section["urlEnv"].get<std::string>();
  if (envName) *envName = name;
  if (!validEnvName(name) || reservedEnvName(name)) return {};
  if (env.getenv) return env.getenv(name);
  const char* v = std::getenv(name.c_str());
  return v ? std::string(v) : std::string();
}

// ───────────────────────── JSON paths ─────────────────────────

namespace {

struct Seg {
  bool isIndex = false;
  size_t index = 0;
  std::string key;
};

bool parsePath(std::string path, std::vector<Seg>& out) {
  out.clear();
  if (path.compare(0, 2, "$.") == 0) path = path.substr(2);
  else if (path == "$") return false;
  if (path.empty() || path.size() > 200) return false;
  size_t i = 0;
  bool expectKey = true;
  while (i < path.size()) {
    if (path[i] == '[') {
      const size_t close = path.find(']', i);
      if (close == std::string::npos || close == i + 1 || close - i > 7) return false;
      const std::string num = path.substr(i + 1, close - i - 1);
      if (!std::all_of(num.begin(), num.end(), [](unsigned char c) { return std::isdigit(c); })) return false;
      Seg s;
      s.isIndex = true;
      s.index = static_cast<size_t>(std::atol(num.c_str()));
      out.push_back(s);
      i = close + 1;
      expectKey = false;
      if (i < path.size() && path[i] == '.') {
        ++i;
        expectKey = true;
        if (i >= path.size()) return false;
      }
    } else {
      if (!expectKey && out.empty()) return false;
      size_t j = i;
      while (j < path.size() && (std::isalnum(static_cast<unsigned char>(path[j])) || path[j] == '_' || path[j] == '-')) ++j;
      if (j == i) return false;
      Seg s;
      s.key = path.substr(i, j - i);
      out.push_back(s);
      i = j;
      if (i < path.size() && path[i] == '.') {
        ++i;
        if (i >= path.size()) return false;
      } else if (i < path.size() && path[i] != '[') {
        return false;
      }
      expectKey = false;
    }
    if (out.size() > 8) return false;
  }
  return !out.empty();
}

}  // namespace

bool validJsonPath(const std::string& path) {
  std::vector<Seg> s;
  return parsePath(path, s);
}

bool extractJsonPath(const json& doc, const std::string& path, json& out) {
  std::vector<Seg> segs;
  if (!parsePath(path, segs)) return false;
  const json* cur = &doc;
  for (const auto& s : segs) {
    if (s.isIndex) {
      if (!cur->is_array() || s.index >= cur->size()) return false;
      cur = &(*cur)[s.index];
    } else {
      if (!cur->is_object()) return false;
      const auto it = cur->find(s.key);
      if (it == cur->end()) return false;
      cur = &*it;
    }
  }
  out = *cur;
  return true;
}

}  // namespace opensurface::host
