#include "model.hpp"

#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "../../host/connectors.hpp"
#include "../live.hpp"

namespace opensurface_cli::tui {
using openui::json;
namespace {

constexpr std::string_view kConnectorField = "field.connector.";

json connectorSection(const Model& m) {
  const std::string id = selectedModuleId(m);
  json section = opensurface::host::defaultConnectorSection(id);
  const auto config = m.cfg.find("connectors");
  if (config != m.cfg.end() && config->is_object()) {
    const auto entry = config->find(id);
    if (entry != config->end() && entry->is_object()) section.update(*entry);
  }
  return section;
}

std::string getStr(const Model& m, const char* sec, const char* key, const std::string& fb = "") {
  if (m.cfg.is_object() && m.cfg.contains(sec) && m.cfg[sec].is_object() && m.cfg[sec].contains(key) &&
      m.cfg[sec][key].is_string())
    return m.cfg[sec][key].get<std::string>();
  return fb;
}
bool getBool(const Model& m, const char* sec, const char* key, bool fb) {
  if (m.cfg.is_object() && m.cfg.contains(sec) && m.cfg[sec].is_object() && m.cfg[sec].contains(key) &&
      m.cfg[sec][key].is_boolean())
    return m.cfg[sec][key].get<bool>();
  return fb;
}
void setStr(Model& m, const char* sec, const char* key, const std::string& v) {
  if (!m.cfg.is_object()) m.cfg = json::object();
  if (!m.cfg.contains(sec) || !m.cfg[sec].is_object()) m.cfg[sec] = json::object();
  m.cfg[sec][key] = v;
}
void setBool(Model& m, const char* sec, const char* key, bool v) {
  if (!m.cfg.is_object()) m.cfg = json::object();
  if (!m.cfg.contains(sec) || !m.cfg[sec].is_object()) m.cfg[sec] = json::object();
  m.cfg[sec][key] = v;
}
bool isLocal(const std::string& url) {
  auto c = opensurface::host::checkLlmUrl(url);
  return c.ok && (c.host == "localhost" || c.host == "127.0.0.1" || c.host == "::1");
}
std::string scaleText(const Model& m) {
  double s = 0;
  if (m.cfg.is_object() && m.cfg.contains("display") && m.cfg["display"].is_object() &&
      m.cfg["display"].contains("scale") && m.cfg["display"]["scale"].is_number())
    s = m.cfg["display"]["scale"].get<double>();
  if (s == 0) return "auto";
  char buf[32];
  std::snprintf(buf, sizeof buf, "%g", s);
  return buf;
}
std::string utf8Encode(char32_t cp) {
  std::string out;
  if (cp < 0x80) out += static_cast<char>(cp);
  else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
  else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F));
  }
  return out;
}
void popCodePoint(std::string& s) {
  while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
  if (!s.empty()) s.pop_back();
}
bool isChoice(const std::string& id) { return id == "provider.cycle" || id == "field.display.theme"; }
bool isBoolField(const std::string& id) {
  return id == "field.tools.system" || id == "field.tools.clock" || id == "field.tools.calendar" ||
         id == "field.connector.enabled";
}
bool isTextField(const std::string& id) {
  return id.rfind("field.", 0) == 0 && !isChoice(id) && !isBoolField(id);
}
std::string rawEditValue(const Model& m, const std::string& id) {
  if (id.starts_with(kConnectorField)) {
    const json value = connectorSection(m).value(id.substr(kConnectorField.size()), json());
    return value.is_string() ? value.get<std::string>() : value.dump();
  }
  if (id == "field.llm.url") return getStr(m, "llm", "url");
  if (id == "field.llm.model") return getStr(m, "llm", "model");
  if (id == "field.llm.referer") return getStr(m, "llm", "referer");
  if (id == "field.llm.title") return getStr(m, "llm", "title");
  if (id == "field.llm.idle_timeout_seconds") return std::to_string(idleTimeoutOf(m.cfg));
  if (id == "field.display.scale") return scaleText(m);
  if (id == "field.calendar.icsPath") return getStr(m, "calendar", "icsPath");
  return fieldValue(m, id);
}
void cycleProvider(Model& m, int dir) {
  int p = providerOf(m);
  p += dir;
  if (p > 3) p = 1;
  if (p < 1) p = 3;
  const std::string url = getStr(m, "llm", "url", kDefaultApiUrl);
  if (p == 1) setStr(m, "llm", "url", kOpenRouterUrl);
  else if (p == 3) { if (!isLocal(url)) setStr(m, "llm", "url", "http://localhost:11434/v1/chat/completions"); }
  else if (isOpenRouterUrl(url) || isLocal(url)) setStr(m, "llm", "url", kDefaultApiUrl);
  m.addLog(std::string("Provider: ") + providerName(p));
}
void cycleChoice(Model& m, const std::string& id, int dir) {
  if (id == "provider.cycle") cycleProvider(m, dir);
  else if (id == "field.display.theme")
    setStr(m, "display", "theme", getStr(m, "display", "theme", "dark") == "dark" ? "light" : "dark");
}
void toggleBool(Model& m, const std::string& id) {
  if (id == "field.tools.system") setBool(m, "tools", "system", !getBool(m, "tools", "system", true));
  if (id == "field.tools.clock") setBool(m, "tools", "clock", !getBool(m, "tools", "clock", true));
  if (id == "field.tools.calendar") setBool(m, "tools", "calendar", !getBool(m, "tools", "calendar", false));
  if (id == "field.connector.enabled") {
    json section = connectorSection(m);
    section["enabled"] = section["enabled"] != true;
    m.cfg["connectors"][selectedModuleId(m)] = std::move(section);
  }
}
bool commitEdit(Model& m) {
  const std::string id = m.editId, v = m.editBuffer;
  auto fail = [&](const std::string& msg) { m.addLog(msg); return false; };
  if (id.starts_with(kConnectorField)) {
    const std::string name = selectedModuleId(m);
    const std::string field = id.substr(kConnectorField.size());
    json section = connectorSection(m);
    const json defaults = opensurface::host::defaultConnectorSection(name);
    if (defaults.at(field).is_string()) section[field] = v == "-" ? "" : v;
    else {
      section[field] = json::parse(v, nullptr, false);
      if (section[field].is_discarded()) return fail("Invalid " + fieldLabel(id) + ": enter a JSON value");
    }
    if (name == "news" && field == "urlEnv" && section[field] != "") section.erase("url");
    for (const auto& issue : opensurface::host::validateConnector(name, section)) {
      if (issue.starts_with(field + ":") || issue.starts_with(field + ".")) return fail(issue);
    }
    m.cfg["connectors"][name] = std::move(section);
    m.addLog("Updated " + fieldLabel(id));
    return true;
  } else if (id == "field.llm.url") {
    if (auto r = apiUrlRefusal(v); !r.empty()) return fail("Invalid URL: " + r);
    if (providerOf(m) == 3 && !isLocal(v)) return fail("Invalid URL: not a local address (localhost, 127.0.0.1 or ::1)");
    setStr(m, "llm", "url", v);
  } else if (id == "field.llm.model") {
    if (v.empty() || !isHeaderValue(v)) return fail("Invalid model: a non-empty model name is required");
    setStr(m, "llm", "model", v);
  } else if (id == "field.llm.referer") {
    std::string val = v == "-" ? "" : v;
    if (!val.empty() && (!isHeaderValue(val) || (val.rfind("http://", 0) != 0 && val.rfind("https://", 0) != 0)))
      return fail("Invalid HTTP-Referer: must start with http:// or https://");
    if (val.empty()) { if (m.cfg.contains("llm")) m.cfg["llm"].erase("referer"); }
    else setStr(m, "llm", "referer", val);
  } else if (id == "field.llm.title") {
    std::string val = v == "-" ? "" : v;
    if (!isHeaderValue(val)) return fail("Invalid X-OpenRouter-Title: control characters are not allowed");
    if (val.empty()) { if (m.cfg.contains("llm")) m.cfg["llm"].erase("title"); }
    else setStr(m, "llm", "title", val);
  } else if (id == "field.llm.idle_timeout_seconds") {
    int seconds = 0;
    if (!parseIdleTimeout(v, seconds)) return fail("Invalid idle timeout: enter " + idleTimeoutRule());
    if (seconds == kIdleTimeoutDefault) { if (m.cfg.contains("llm")) m.cfg["llm"].erase(kIdleTimeoutKey); }
    else m.cfg["llm"][kIdleTimeoutKey] = seconds;
  } else if (id == "field.display.scale") {
    if (v == "auto") m.cfg["display"]["scale"] = 0;
    else {
      try {
        size_t used = 0; double d = std::stod(v, &used);
        if (used != v.size() || d < 0.5 || d > 8) return fail("Invalid scale: enter auto or a number from 0.5 to 8");
        m.cfg["display"]["scale"] = d;
      } catch (...) { return fail("Invalid scale: enter auto or a number from 0.5 to 8"); }
    }
  } else if (id == "field.calendar.icsPath") {
    std::string val = v == "-" ? "" : v;
    setStr(m, "calendar", "icsPath", val);
    setBool(m, "tools", "calendar", !val.empty());
  }
  m.addLog("Updated " + fieldLabel(id) + ": " + (v.empty() ? "(none)" : v));
  return true;
}
int navIndexOf(const Model& m) {
  auto list = screensOf(m.doctorOnly);
  for (size_t i = 0; i < list.size(); ++i) if (list[i] == m.screen) return static_cast<int>(i);
  return 0;
}
void clampFocus(Model& m) {
  auto ids = focusIds(m);
  if (ids.empty()) { m.focus = 0; return; }
  if (m.focus < 0) m.focus = 0;
  if (m.focus >= static_cast<int>(ids.size())) m.focus = static_cast<int>(ids.size()) - 1;
}
void activate(Model& m, const std::string& id) {
  if (id.rfind("nav.", 0) == 0) {
    auto ids = focusIds(m);
    for (size_t i = 0; i < ids.size(); ++i)
      if (ids[i].rfind("nav.", 0) != 0) { m.focus = static_cast<int>(i); return; }
    return;
  }
  if (id == "module.list") { m.focus = std::min(m.focus + 1, static_cast<int>(focusIds(m).size()) - 1); return; }
  if (id == "button.test") { m.testRequested = true; m.addLog("Test connection requested"); return; }
  if (id == "button.save") { m.modalSave = true; return; }
  if (id == "button.refresh") { m.refreshRequested = true; m.addLog("Doctor checks refreshed"); return; }
  if (id == "button.quit") { m.quit = true; return; }
  if (isBoolField(id)) { toggleBool(m, id); m.addLog("Updated " + fieldLabel(id) + ": " + fieldValue(m, id)); return; }
  if (isChoice(id)) { cycleChoice(m, id, 1); return; }
  if (isTextField(id)) { m.editing = true; m.editId = id; m.editBuffer = rawEditValue(m, id); return; }
}
}  // namespace

const char* screenName(Screen s) {
  switch (s) {
    case Screen::Overview: return "Overview";
    case Screen::Provider: return "Provider";
    case Screen::Modules: return "Modules";
    case Screen::Display: return "Display";
    case Screen::Review: return "Review & Save";
  }
  return "";
}
std::vector<Screen> screensOf(bool doctorOnly) {
  if (doctorOnly) return {Screen::Overview};
  return {Screen::Overview, Screen::Provider, Screen::Modules, Screen::Display, Screen::Review};
}
void Model::addLog(const std::string& line) {
  log.push_back(line);
  if (log.size() > 200) log.erase(log.begin(), log.begin() + 100);
}
int providerOf(const Model& m) {
  const std::string url = getStr(m, "llm", "url", kDefaultApiUrl);
  if (isOpenRouterUrl(url)) return 1;
  if (isLocal(url)) return 3;
  return 2;
}
std::string providerName(int p) { return p == 1 ? "OpenRouter" : p == 3 ? "Local server" : "Custom URL"; }
std::string apiKeyStatus(const Model& m) {
  return apiKeyEnvFor(getStr(m, "llm", "url", kDefaultApiUrl)) ? "present" : "missing";
}
std::string destinationHost(const Model& m) { return apiUrlHost(getStr(m, "llm", "url", kDefaultApiUrl)); }
std::string selectedModuleId(const Model& m) {
  if (m.modules.empty()) return "";
  const int count = static_cast<int>(m.modules.size());
  int i = m.moduleIndex % count;
  if (i < 0) i += count;
  return m.modules[static_cast<size_t>(i)].id;
}
std::vector<std::string> moduleFieldIds(const Model& m) {
  const std::string id = selectedModuleId(m);
  if (id == "llm") return {"field.llm.url", "field.llm.model", "field.llm.referer", "field.llm.title"};
  if (id == "system-tools") return {"field.tools.system", "field.tools.clock"};
  if (id == "display") return {"field.display.theme", "field.display.scale"};
  if (id == "calendar-file") return {"field.calendar.icsPath", "field.tools.calendar"};
  if (id == "clock") return {"field.tools.clock"};
  std::vector<std::string> fields;
  const auto defaults = opensurface::host::defaultConnectorSection(id);
  for (const auto& field : defaults.items()) fields.push_back(std::string(kConnectorField) + field.key());
  return fields;
}
std::vector<std::string> focusIds(const Model& m) {
  std::vector<std::string> out;
  for (auto s : screensOf(m.doctorOnly)) {
    std::string n = screenName(s);
    for (auto& c : n) if (c == ' ') c = '-';
    // Stable nav ids are derived from the screen enum order, not the label.
    out.push_back(std::string("nav.") + std::to_string(static_cast<int>(s)));
  }
  if (m.doctorOnly) { out.insert(out.end(), {"doctor.list", "button.refresh", "button.quit"}); return out; }
  switch (m.screen) {
    case Screen::Overview: out.insert(out.end(), {"doctor.list", "button.refresh"}); break;
    case Screen::Provider:
      out.insert(out.end(), {"provider.cycle", "field.llm.url", "field.llm.model", "field.llm.referer", "field.llm.title",
                             "field.llm.idle_timeout_seconds"});
      break;
    case Screen::Modules: {
      out.push_back("module.list");
      for (auto& f : moduleFieldIds(m)) out.push_back(f);
      out.push_back("button.test");
      break;
    }
    case Screen::Display: out.insert(out.end(), {"field.display.theme", "field.display.scale"}); break;
    case Screen::Review: out.insert(out.end(), {"button.save", "button.quit"}); break;
  }
  return out;
}
std::string focusId(const Model& m) {
  auto ids = focusIds(m);
  if (ids.empty() || m.focus < 0 || m.focus >= static_cast<int>(ids.size())) return "";
  return ids[static_cast<size_t>(m.focus)];
}
std::string fieldLabel(const std::string& id) {
  if (id == "field.connector.enabled") return "Enabled";
  if (id == "field.connector.urlEnv") return "URL environment variable";
  if (id == "field.connector.city") return "City";
  if (id == "field.connector.units") return "Units";
  if (id == "field.connector.refreshSeconds") return "Refresh seconds";
  if (id == "field.connector.maxItems") return "Maximum items";
  if (id == "field.connector.maxBytes") return "Maximum bytes";
  if (id == "field.connector.repos") return "Repositories (JSON array)";
  if (id == "field.connector.values") return "Value paths (JSON object)";
  if (id == "provider.cycle") return "Provider";
  if (id == "field.llm.url") return "URL";
  if (id == "field.llm.model") return "Model";
  if (id == "field.llm.referer") return "HTTP-Referer";
  if (id == "field.llm.title") return "X-OpenRouter-Title";
  if (id == "field.llm.idle_timeout_seconds") return "Idle timeout (s)";
  if (id == "field.display.theme") return "Theme";
  if (id == "field.display.scale") return "Scale";
  if (id == "field.tools.system") return "System tools";
  if (id == "field.tools.clock") return "Clock tool";
  if (id == "field.tools.calendar") return "Calendar tool";
  if (id == "field.calendar.icsPath") return "Calendar .ics path";
  if (id == "module.list") return "Module";
  if (id == "button.test") return "Test connection";
  if (id == "button.save") return "Save";
  if (id == "button.refresh") return "Refresh";
  if (id == "button.quit") return "Quit";
  return id;
}
std::string fieldValue(const Model& m, const std::string& id) {
  if (id == "field.connector.enabled") return connectorSection(m)["enabled"] == true ? "enabled" : "disabled";
  if (id.starts_with(kConnectorField)) {
    auto value = rawEditValue(m, id);
    return value.empty() ? "(none)" : value;
  }
  if (id == "provider.cycle") return providerName(providerOf(m));
  if (id == "field.llm.url") return getStr(m, "llm", "url");
  if (id == "field.llm.model") return getStr(m, "llm", "model");
  if (id == "field.llm.referer") { auto v = getStr(m, "llm", "referer"); return v.empty() ? "(none)" : v; }
  if (id == "field.llm.title") { auto v = getStr(m, "llm", "title"); return v.empty() ? "(none)" : v; }
  if (id == "field.llm.idle_timeout_seconds") return std::to_string(idleTimeoutOf(m.cfg));
  if (id == "field.display.theme") return getStr(m, "display", "theme", "dark");
  if (id == "field.display.scale") return scaleText(m);
  if (id == "field.tools.system") return getBool(m, "tools", "system", true) ? "enabled" : "disabled";
  if (id == "field.tools.clock") return getBool(m, "tools", "clock", true) ? "enabled" : "disabled";
  if (id == "field.tools.calendar") return getBool(m, "tools", "calendar", false) ? "enabled" : "disabled";
  if (id == "field.calendar.icsPath") { auto v = getStr(m, "calendar", "icsPath"); return v.empty() ? "(none)" : v; }
  if (id == "module.list") return selectedModuleId(m);
  if (id == "button.test") return "[ Test connection ]";
  if (id == "button.save") return "[ Save ]";
  if (id == "button.refresh") return "[ Refresh ]";
  if (id == "button.quit") return "[ Quit ]";
  return "";
}

Model initialModel(openui::json cfg, std::string configDir, std::string platform, bool doctorOnly) {
  Model m;
  for (const auto& module : opensurface::host::moduleRegistry())
    m.modules.push_back({module.id, module.description});
  m.cfg = std::move(cfg);
  m.configDir = std::move(configDir);
  m.platform = std::move(platform);
  m.doctorOnly = doctorOnly;
  m.addLog(doctorOnly ? "Doctor: read-only checks" : "Setup: nothing is written until Review & Save is confirmed");
  return m;
}

void applyKey(Model& m, const Key& key) {
  if (key.type == Key::Type::CtrlC) { m.quit = true; return; }
  if (key.type == Key::Type::Resize || key.type == Key::Type::None) return;
  clampFocus(m);
  if (m.help) {
    if (key.type == Key::Type::Esc || key.type == Key::Type::F1 ||
        (key.type == Key::Type::Char && (key.ch == U'?' || key.ch == U'q')))
      m.help = false;
    return;
  }
  if (m.modalSave) {
    if (key.type == Key::Type::Enter || (key.type == Key::Type::Char && (key.ch == U'y' || key.ch == U'Y'))) {
      m.modalSave = false; m.saveRequested = true;
    } else if (key.type == Key::Type::Esc || (key.type == Key::Type::Char && (key.ch == U'n' || key.ch == U'N'))) {
      m.modalSave = false; m.addLog("Save cancelled");
    }
    return;
  }
  if (m.editing) {
    if (key.type == Key::Type::Enter) { if (commitEdit(m)) m.editing = false; else m.editing = false; }
    else if (key.type == Key::Type::Esc) { m.editing = false; m.addLog("Edit cancelled"); }
    else if (key.type == Key::Type::Backspace || key.type == Key::Type::Delete) popCodePoint(m.editBuffer);
    else if (key.type == Key::Type::Char && key.ch >= 32 && key.ch != 127) m.editBuffer += utf8Encode(key.ch);
    return;
  }
  auto ids = focusIds(m);
  if (ids.empty()) return;
  const std::string id = focusId(m);
  if (key.type == Key::Type::Tab) { m.focus = (m.focus + 1) % static_cast<int>(ids.size()); return; }
  if (key.type == Key::Type::BackTab) { m.focus = (m.focus - 1 + static_cast<int>(ids.size())) % static_cast<int>(ids.size()); return; }
  if (key.type == Key::Type::F1 || (key.type == Key::Type::Char && key.ch == U'?')) { m.help = true; return; }
  if (key.type == Key::Type::Char && key.ch == U'q') { m.quit = true; return; }
  if (key.type == Key::Type::Esc) { m.focus = navIndexOf(m); return; }
  if (key.type == Key::Type::Up || key.type == Key::Type::Down || key.type == Key::Type::Left || key.type == Key::Type::Right) {
    const int dir = (key.type == Key::Type::Down || key.type == Key::Type::Right) ? 1 : -1;
    if (id.rfind("nav.", 0) == 0) {
      if (key.type == Key::Type::Up || key.type == Key::Type::Down) {
        auto list = screensOf(m.doctorOnly);
        int ni = navIndexOf(m) + dir;
        if (ni < 0) ni = static_cast<int>(list.size()) - 1;
        if (ni >= static_cast<int>(list.size())) ni = 0;
        m.screen = list[static_cast<size_t>(ni)];
        m.focus = ni;
      }
      return;
    }
    if (id == "module.list") {
      const int n = static_cast<int>(m.modules.size());
      if (n > 0) { m.moduleIndex = (m.moduleIndex + dir + n) % n; clampFocus(m); }
      return;
    }
    if (id == "doctor.list") {
      const int count = static_cast<int>(m.doctorRows.size());
      if (count > 0) m.doctorOffset = (m.doctorOffset + dir + count) % count;
      return;
    }
    if (isChoice(id)) { cycleChoice(m, id, dir); return; }
    // Plain fields and buttons: arrows move the focus.
    m.focus = (m.focus + dir + static_cast<int>(ids.size())) % static_cast<int>(ids.size());
    return;
  }
  if (key.type == Key::Type::Enter || (key.type == Key::Type::Char && key.ch == U' ')) { activate(m, id); clampFocus(m); return; }
}

}  // namespace opensurface_cli::tui
