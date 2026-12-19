// owidget — see owidget.hpp. Strict reading, no execution.
#include "owidget.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace opensurface_cli {
namespace {

bool fail(std::string& err, const std::string& msg) {
  err = msg;
  return false;
}

bool isNameChar(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
         c == '.' || c == '_' || c == '-';
}

bool getString(const openui::json& j, const char* key, bool required, std::size_t maxBytes,
               std::string& out, std::string& err) {
  if (!j.contains(key)) {
    if (required) return fail(err, std::string("required field missing: ") + key);
    out.clear();
    return true;
  }
  const auto& v = j.at(key);
  if (!v.is_string()) return fail(err, std::string("not a string: ") + key);
  out = v.get<std::string>();
  if (out.size() > maxBytes) return fail(err, std::string("field too long: ") + key);
  return true;
}

bool isExecutableKeyImpl(std::string_view key) {
  // Case-insensitive comparison, common suffixes ignored.
  std::string k;
  k.reserve(key.size());
  for (char c : key) k += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  static constexpr const char* kBad[] = {
      "exec",    "execute", "command", "cmd",   "shell",   "script", "run",     "spawn",
      "popen",   "system",  "eval",    "onload", "on_load", "onclick", "on_click", "hook",
      "openurl", "open_url", "url",    "binary", "path",   "program", "args",   "argv", "env"};
  for (const char* b : kBad)
    if (k == b) return true;
  return false;
}

bool stateValueOk(const openui::json& v, std::string& err, int depth) {
  if (depth > 8) return fail(err, "state: nested too deeply");
  if (v.is_object()) {
    for (auto it = v.begin(); it != v.end(); ++it) {
      if (isExecutableKeyImpl(it.key()))
        return fail(err, "state: executable field refused: " + it.key());
      if (!stateValueOk(it.value(), err, depth + 1)) return false;
    }
  } else if (v.is_array()) {
    for (const auto& e : v)
      if (!stateValueOk(e, err, depth + 1)) return false;
  }
  return true;
}

bool windowInt(const openui::json& w, const char* key, int lo, int hi, int& out, bool& present,
               std::string& err) {
  present = w.contains(key);
  if (!present) return true;
  const auto& v = w.at(key);
  if (!v.is_number_integer() && !v.is_number_unsigned())
    return fail(err, std::string("window.") + key + ": integer expected");
  long long n = v.get<long long>();
  if (n < lo || n > hi) return fail(err, std::string("window.") + key + ": out of range");
  out = static_cast<int>(n);
  return true;
}

}  // namespace

bool isExecutableKey(std::string_view key) { return isExecutableKeyImpl(key); }

bool isSafeWidgetName(std::string_view name) {
  if (name.empty() || name.size() > kMaxNameBytes) return false;
  if (name.front() == '.') return false;
  if (name.find("..") != std::string_view::npos) return false;
  for (char c : name)
    if (!isNameChar(c)) return false;
  return true;
}

bool parseOwidget(std::string_view text, const openui::Library& lib, OWidget& out, std::string& err) {
  err.clear();
  if (text.size() > kMaxOwidgetBytes) return fail(err, ".owidget file too large (limit 256 KiB)");
  if (text.empty()) return fail(err, ".owidget file is empty");

  openui::json j;
  try {
    j = openui::json::parse(text);
  } catch (const std::exception& e) {
    return fail(err, std::string("invalid JSON: ") + e.what());
  }
  if (!j.is_object()) return fail(err, "JSON root: object expected");

  // Strict allowlist: any executable field is therefore refused.
  static constexpr const char* kAllowed[] = {"version", "name",   "prompt", "source",
                                             "state",   "theme",  "window", "libraryId"};
  for (auto it = j.begin(); it != j.end(); ++it) {
    const std::string& k = it.key();
    if (isExecutableKeyImpl(k)) return fail(err, "executable field refused: " + k);
    if (std::find(std::begin(kAllowed), std::end(kAllowed), k) == std::end(kAllowed))
      return fail(err, "unknown field refused: " + k);
  }

  OWidget w;
  // version
  if (!j.contains("version") || !j.at("version").is_number_integer())
    return fail(err, "version: integer required");
  w.version = j.at("version").get<int>();
  if (w.version != 1) return fail(err, "unsupported version (expected 1)");

  if (!getString(j, "name", true, kMaxNameBytes, w.name, err)) return false;
  if (!isSafeWidgetName(w.name)) return fail(err, "name: invalid widget name");
  if (!getString(j, "prompt", false, kMaxPromptBytes, w.prompt, err)) return false;
  if (!getString(j, "source", true, kMaxSourceBytes, w.source, err)) return false;
  if (w.source.empty()) return fail(err, "source: empty");
  if (!getString(j, "libraryId", false, 128, w.libraryId, err)) return false;

  // theme
  if (j.contains("theme")) {
    if (!j.at("theme").is_string()) return fail(err, "theme: string expected");
    w.theme = j.at("theme").get<std::string>();
    w.hasTheme = true;
    if (w.theme != "dark" && w.theme != "light") return fail(err, "theme: dark or light expected");
  }

  // state
  if (j.contains("state")) {
    if (!j.at("state").is_object()) return fail(err, "state: object expected");
    w.state = j.at("state");
    if (w.state.dump().size() > kMaxStateBytes) return fail(err, "state: too large (limit 16 KiB)");
    for (auto it = w.state.begin(); it != w.state.end(); ++it) {
      if (isExecutableKeyImpl(it.key()))
        return fail(err, "state: executable field refused: " + it.key());
      // OpenUI state names are identifiers, possibly $-prefixed.
      std::string_view n = it.key();
      if (!n.empty() && n.front() == '$') n.remove_prefix(1);
      if (n.empty() || !(std::isalpha(static_cast<unsigned char>(n.front())) || n.front() == '_'))
        return fail(err, "state: invalid name: " + it.key());
      for (char c : n)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_'))
          return fail(err, "state: invalid name: " + it.key());
    }
    if (!stateValueOk(w.state, err, 0)) return false;
  }

  // window
  if (j.contains("window")) {
    const auto& win = j.at("window");
    if (!win.is_object()) return fail(err, "window: object expected");
    static constexpr const char* kWinAllowed[] = {"x", "y", "w", "h", "pinned"};
    for (auto it = win.begin(); it != win.end(); ++it) {
      const std::string& k = it.key();
      if (isExecutableKeyImpl(k)) return fail(err, "window: executable field refused: " + k);
      if (std::find(std::begin(kWinAllowed), std::end(kWinAllowed), k) == std::end(kWinAllowed))
        return fail(err, "window: unknown field refused: " + k);
    }
    bool present = false;
    if (!windowInt(win, "x", -10000, 10000, w.window.x, present, err)) return false;
    if (!windowInt(win, "y", -10000, 10000, w.window.y, present, err)) return false;
    if (!windowInt(win, "w", 120, 7680, w.window.w, present, err)) return false;
    if (!windowInt(win, "h", 120, 4320, w.window.h, present, err)) return false;
    w.window.hasPosition = win.contains("x") && win.contains("y");
    if (win.contains("x") != win.contains("y")) return fail(err, "window: x and y go together");
    if (win.contains("pinned")) {
      if (!win.at("pinned").is_boolean()) return fail(err, "window.pinned: boolean expected");
      w.window.pinned = win.at("pinned").get<bool>();
    }
  }

  // Source validation by the parser (same criterion as scenecheck).
  openui::Result r = openui::parse(lib, w.source);
  if (!r.hasRoot) return fail(err, "source: no root rendered (OpenUI parser)");
  if (!r.errors.empty()) {
    std::string msg = "source: OpenUI parser error";
    if (!r.errors.front().code.empty()) msg += " (" + r.errors.front().code + ")";
    return fail(err, msg);
  }
  if (!r.unresolved.empty()) return fail(err, "source: unresolved reference: " + r.unresolved.front());
  if (!r.orphans.empty()) return fail(err, "source: orphan statement: " + r.orphans.front());

  out = std::move(w);
  return true;
}

bool loadOwidget(const std::string& path, const openui::Library& lib, OWidget& out, std::string& err) {
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  if (!f) return fail(err, ".owidget file not found: " + path);
  std::streamoff size = f.tellg();
  if (size < 0 || static_cast<std::size_t>(size) > kMaxOwidgetBytes)
    return fail(err, ".owidget file too large (limit 256 KiB): " + path);
  f.seekg(0);
  std::ostringstream ss;
  ss << f.rdbuf();
  if (!f && !f.eof()) return fail(err, "cannot read: " + path);
  return parseOwidget(ss.str(), lib, out, err);
}

std::string serializeOwidget(const OWidget& w) {
  openui::json j;
  j["version"] = w.version;
  j["name"] = w.name;
  j["prompt"] = w.prompt;
  j["source"] = w.source;
  j["state"] = w.state;
  j["theme"] = w.theme;
  openui::json win;
  if (w.window.hasPosition) {
    win["x"] = w.window.x;
    win["y"] = w.window.y;
  }
  win["w"] = w.window.w;
  win["h"] = w.window.h;
  win["pinned"] = w.window.pinned;
  j["window"] = win;
  j["libraryId"] = w.libraryId;
  return j.dump(2) + "\n";
}

openui::Value jsonToValue(const openui::json& j) {
  if (j.is_null()) return openui::Value::null();
  if (j.is_boolean()) return openui::Value::boolean(j.get<bool>());
  if (j.is_number()) return openui::Value::number(j.get<double>());
  if (j.is_string()) return openui::Value::str(j.get<std::string>());
  if (j.is_array()) {
    auto v = openui::Value::array();
    for (const auto& e : j) v.arr->push_back(jsonToValue(e));
    return v;
  }
  auto v = openui::Value::object();
  for (auto it = j.begin(); it != j.end(); ++it) v.set(it.key(), jsonToValue(it.value()));
  return v;
}

}  // namespace opensurface_cli
