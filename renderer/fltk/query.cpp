#include "query.hpp"

#include <algorithm>
#include <cctype>

#include "../../host/host_tools.hpp"

namespace openui_fltk {

openui::ToolFn defaultHostToolFn() { return opensurface::host::makeDefaultToolFn(); }

static openui::json argsJson(const openui::Value& args) {
  openui::json j = openui::toJson(args);
  return j.is_object() ? j : openui::json::object();
}

std::string QueryController::keyFor(const openui::ToolCallSpec& spec) {
  return spec.tool + "\n" + argsJson(spec.args).dump();
}

double QueryController::refreshInterval(const std::string& id, const std::string& tool) const {
  auto it = intervals_.find(id);
  if (it != intervals_.end()) return it->second;
  if (tool == "clock.now") return 1.0;
  if (tool.rfind("system.", 0) == 0) return 2.0;
  return defaultInterval_;
}

double QueryController::refreshIntervalFor(const openui::ToolCallSpec& spec) const {
  auto it = intervals_.find(spec.id);
  if (it != intervals_.end()) return it->second;
  if (spec.refreshSeconds > 0) return spec.refreshSeconds;
  return refreshInterval(spec.id, spec.tool);
}

double QueryController::nextRefreshSeconds(const openui::Result& r) const {
  double best = 0;
  for (const auto& q : r.queries) {
    double s = refreshIntervalFor(q);
    if (s > 0 && (best == 0 || s < best)) best = s;
  }
  return best;
}

std::vector<QueryController::Fetch> QueryController::beginFetches(const openui::Result& r, bool force) {
  std::vector<Fetch> out;
  for (const auto& q : r.queries) {
    std::string key = keyFor(q);
    auto it = lastKey_.find(q.id);
    if (!force && it != lastKey_.end() && it->second == key) continue;
    lastKey_[q.id] = key;
    Fetch f;
    f.id = q.id;
    f.tool = q.tool;
    f.args = argsJson(q.args);
    f.key = key;
    f.generation = ++generations_[q.id];
    out.push_back(std::move(f));
  }
  return out;
}

bool QueryController::completeFetch(const Fetch& f, const openui::json& result, openui::Stream& stream) {
  auto g = generations_.find(f.id);
  if (g == generations_.end() || g->second != f.generation) return false;  // stale: superseded
  auto k = lastKey_.find(f.id);
  if (k == lastKey_.end() || k->second != f.key) return false;               // stale: args changed
  stream.setResolved(f.id, openui::fromJson(result));
  calls_.push_back({f.id, f.tool, f.args});
  return true;
}

void QueryController::failFetch(const Fetch& f) {
  auto g = generations_.find(f.id);
  if (g == generations_.end() || g->second != f.generation) return;
  errors_.push_back({"tool-not-found", f.id, f.tool});
}

bool QueryController::executePending(const openui::Result& r, openui::Stream& stream, bool force) {
  bool applied = false;
  for (const Fetch& f : beginFetches(r, force)) {
    openui::json result;
    if (!tools_ || !tools_(f.tool, f.args, result)) {
      failFetch(f);  // a failed fetch keeps the previous result / defaults (6.1)
      continue;
    }
    if (completeFetch(f, result, stream)) applied = true;
  }
  return applied;
}

void QueryController::reset() {
  lastKey_.clear();
  generations_.clear();
  errors_.clear();
  calls_.clear();
}

std::map<std::string, double> QueryController::parseRefreshIntervals(std::string_view source) {
  std::map<std::string, double> out;
  size_t i = 0, n = source.size();
  auto skipWs = [&] { while (i < n && std::isspace(static_cast<unsigned char>(source[i]))) ++i; };
  while (i < n) {
    // Find `Query(` preceded by `name =`.
    size_t q = source.find("Query(", i);
    if (q == std::string_view::npos) break;
    i = q + 6;
    // Statement name: scan back over `name =` on the same logical segment.
    size_t eq = source.rfind('=', q);
    if (eq == std::string_view::npos) continue;
    size_t nameEnd = eq;
    while (nameEnd > 0 && std::isspace(static_cast<unsigned char>(source[nameEnd - 1]))) --nameEnd;
    size_t nameBeg = nameEnd;
    while (nameBeg > 0) {
      char c = source[nameBeg - 1];
      if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$')) break;
      --nameBeg;
    }
    if (nameBeg == nameEnd) continue;
    std::string name(source.substr(nameBeg, nameEnd - nameBeg));
    // Split top-level arguments, honouring strings and nesting.
    std::vector<std::string> args;
    std::string cur;
    int depth = 0;
    bool inStr = false, esc = false;
    for (; i < n; ++i) {
      char c = source[i];
      if (inStr) {
        cur += c;
        if (esc) esc = false;
        else if (c == '\\') esc = true;
        else if (c == '"') inStr = false;
        continue;
      }
      if (c == '"') { inStr = true; cur += c; continue; }
      if (c == '(' || c == '[' || c == '{') ++depth;
      if (c == ')' || c == ']' || c == '}') {
        if (depth == 0 && c == ')') break;
        --depth;
      }
      if (c == ',' && depth == 0) { args.push_back(cur); cur.clear(); continue; }
      cur += c;
    }
    if (!cur.empty() || !args.empty()) args.push_back(cur);
    if (args.size() >= 4) {
      std::string a = args[3];
      size_t b = a.find_first_not_of(" \t\r\n"), e = a.find_last_not_of(" \t\r\n");
      if (b != std::string::npos) {
        try {
          size_t used = 0;
          double v = std::stod(a.substr(b, e - b + 1), &used);
          if (used > 0) out[name] = v;
        } catch (...) {}
      }
    }
    skipWs();
  }
  return out;
}

}  // namespace openui_fltk
