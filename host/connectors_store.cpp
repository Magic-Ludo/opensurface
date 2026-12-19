// todo.* and notes.*: small JSON files in the config directory. Bounded in size and count; the
// text is validated (UTF-8, no control characters); a corrupt file is reported and never
// overwritten; every write goes through a temporary file and a rename.
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <mutex>

#include "connectors.hpp"
#include "connectors_internal.hpp"

namespace opensurface::host {
using openui::json;

namespace detail {

std::string sanitizeUtf8(const std::string& s) {
  if (validUtf8(s)) return s;
  std::string out;
  size_t i = 0, n = s.size();
  while (i < n) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const size_t len = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
    bool ok = len != 0 && i + len <= n;
    if (ok)
      for (size_t k = 1; k < len; ++k)
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) ok = false;
    if (ok && len > 1 && !validUtf8(s.substr(i, len))) ok = false;
    if (ok) {
      out.append(s, i, len);
      i += len;
    } else {
      out += "\xEF\xBF\xBD";
      ++i;
    }
  }
  return out;
}

void scrubJsonStrings(json& j) {
  if (j.is_string()) {
    const std::string s = j.get<std::string>();
    if (!validUtf8(s)) j = sanitizeUtf8(s);
  } else if (j.is_array()) {
    for (auto& e : j) scrubJsonStrings(e);
  } else if (j.is_object()) {
    for (auto it = j.begin(); it != j.end(); ++it) scrubJsonStrings(it.value());
  }
}

namespace {

std::mutex gFileMutex;  // one writer at a time inside the process; across processes the rename keeps files whole

constexpr size_t kMaxFileBytes = 512 * 1024;
constexpr size_t kMaxTodoChars = 200;

size_t utf8Chars(const std::string& s) {
  size_t n = 0;
  for (unsigned char c : s)
    if ((c & 0xC0) != 0x80) ++n;
  return n;
}

json fail(const std::string& msg) { return json{{"ok", false}, {"error", msg}, {"status", "error"}, {"sample", false}}; }

// ── todo ──

struct TodoFile {
  long long nextId = 1;
  json items = json::array();  // [{id, text, done}]
};

// Loads todo.json. `problem` is set (and false returned) for an unreadable or malformed file.
bool loadTodo(const std::string& dir, TodoFile& out, std::string& problem) {
  problem.clear();
  out = TodoFile{};
  if (dir.empty()) {
    problem = "config directory not found (HOME/APPDATA missing)";
    return false;
  }
  const std::string path = (std::filesystem::path(dir) / "todo.json").string();
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) return true;
  std::string text;
  bool tooBig = false;
  if (!readFileLimited(path, kMaxFileBytes, text, &tooBig)) {
    problem = tooBig ? "todo.json is too large" : "todo.json cannot be read";
    return false;
  }
  try {
    const json j = json::parse(text);
    if (!j.is_object() || !j.contains("items") || !j["items"].is_array() || j["items"].size() > 500) throw std::runtime_error("shape");
    long long maxId = 0;
    for (const auto& it : j["items"]) {
      if (!it.is_object() || !it.contains("id") || !it["id"].is_number_integer() || !it.contains("text") || !it["text"].is_string() ||
          !it.contains("done") || !it["done"].is_boolean())
        throw std::runtime_error("item");
      const std::string t = it["text"].get<std::string>();
      if (!validUtf8(t) || utf8Chars(t) > kMaxTodoChars) throw std::runtime_error("text");
      maxId = std::max(maxId, it["id"].get<long long>());
      out.items.push_back(json{{"id", it["id"]}, {"text", t}, {"done", it["done"]}});
    }
    out.nextId = j.contains("nextId") && j["nextId"].is_number_integer() ? j["nextId"].get<long long>() : maxId + 1;
    out.nextId = std::max(out.nextId, maxId + 1);
  } catch (...) {
    out = TodoFile{};
    problem = "todo.json is unreadable (invalid content); fix or delete it";
    return false;
  }
  return true;
}

bool saveTodo(const std::string& dir, const TodoFile& f, std::string& err) {
  const json j = {{"version", 1}, {"nextId", f.nextId}, {"items", f.items}};
  return atomicWriteFile(dir, "todo.json", j.dump(2) + "\n", err);
}

json todoView(const TodoFile& f, bool ok) {
  long long done = 0;
  for (const auto& it : f.items)
    if (it["done"].get<bool>()) ++done;
  return json{{"ok", ok}, {"status", "ok"}, {"sample", false}, {"items", f.items}, {"count", f.items.size()},
              {"openCount", static_cast<long long>(f.items.size()) - done}, {"doneCount", done}};
}

// Text of a todo item: whitespace collapsed, at most 200 characters, no control characters.
bool cleanTodoText(const json& v, std::string& out, std::string& err) {
  if (!v.is_string()) {
    err = "text must be a string";
    return false;
  }
  const std::string raw = v.get<std::string>();
  if (!validUtf8(raw)) {
    err = "text must be valid UTF-8";
    return false;
  }
  std::string t;
  bool space = false;
  for (unsigned char c : raw) {
    if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
      space = true;
      continue;
    }
    if (c < 0x20 || c == 0x7f) {
      err = "text must not contain control characters";
      return false;
    }
    if (space && !t.empty()) t += ' ';
    space = false;
    t += static_cast<char>(c);
  }
  if (t.empty()) {
    err = "text is empty";
    return false;
  }
  if (utf8Chars(t) > kMaxTodoChars) {
    err = "text is longer than " + std::to_string(kMaxTodoChars) + " characters";
    return false;
  }
  out = t;
  return true;
}

// Exactly the allowed keys, nothing else.
bool onlyKeys(const json& args, std::initializer_list<const char*> allowed, std::string& err) {
  if (args.is_null()) return true;
  if (!args.is_object()) {
    err = "arguments must be an object";
    return false;
  }
  for (auto it = args.begin(); it != args.end(); ++it) {
    bool ok = false;
    for (const char* a : allowed)
      if (it.key() == a) ok = true;
    if (!ok) {
      err = "unknown argument: " + it.key();
      return false;
    }
  }
  return true;
}

}  // namespace

json todoCall(const std::string& tool, const json& args, const std::string& dir, size_t maxItems, bool& accepted) {
  accepted = true;
  std::lock_guard<std::mutex> lock(gFileMutex);
  TodoFile f;
  std::string problem;
  const bool loaded = loadTodo(dir, f, problem);
  if (tool == "todo.list") {
    if (!args.is_null() && !(args.is_object() && args.empty())) {
      accepted = false;
      return json();
    }
    if (!loaded) {
      json v = todoView(TodoFile{}, false);
      v["status"] = "error";
      v["error"] = problem;
      return v;
    }
    return todoView(f, true);
  }
  if (!loaded) return fail(problem);
  std::string err;
  auto commit = [&]() -> json {
    if (!saveTodo(dir, f, err)) return fail(err);
    return todoView(f, true);
  };
  if (tool == "todo.clear_done") {
    if (!onlyKeys(args, {}, err)) return fail(err);
    json kept = json::array();
    for (const auto& it : f.items)
      if (!it["done"].get<bool>()) kept.push_back(it);
    f.items = kept;
    return commit();
  }
  if (tool == "todo.add") {
    if (!args.is_object() || !onlyKeys(args, {"text"}, err)) return fail(err.empty() ? "text is required" : err);
    if (!args.contains("text")) return fail("text is required");
    std::string text;
    if (!cleanTodoText(args["text"], text, err)) return fail(err);
    if (f.items.size() >= maxItems) return fail("the list is full (" + std::to_string(maxItems) + " items)");
    f.items.push_back(json{{"id", f.nextId}, {"text", text}, {"done", false}});
    ++f.nextId;
    return commit();
  }
  if (tool == "todo.toggle" || tool == "todo.remove") {
    if (!args.is_object() || !onlyKeys(args, {"id"}, err)) return fail(err.empty() ? "id is required" : err);
    if (!args.contains("id") || !args["id"].is_number_integer()) return fail("id must be a whole number");
    const long long id = args["id"].get<long long>();
    json out = json::array();
    bool found = false;
    for (auto it : f.items) {
      if (it["id"].get<long long>() == id) {
        found = true;
        if (tool == "todo.remove") continue;
        it["done"] = !it["done"].get<bool>();
      }
      out.push_back(it);
    }
    if (!found) return fail("no item with that id");
    f.items = out;
    return commit();
  }
  accepted = false;
  return json();
}

std::string todoProblem(const std::string& dir) {
  std::lock_guard<std::mutex> lock(gFileMutex);
  TodoFile f;
  std::string problem;
  loadTodo(dir, f, problem);
  return problem;
}

// ── notes ──

namespace {

bool loadNotes(const std::string& dir, std::string& text, std::string& problem) {
  problem.clear();
  text.clear();
  if (dir.empty()) {
    problem = "config directory not found (HOME/APPDATA missing)";
    return false;
  }
  const std::string path = (std::filesystem::path(dir) / "notes.json").string();
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) return true;
  std::string raw;
  bool tooBig = false;
  if (!readFileLimited(path, kMaxFileBytes, raw, &tooBig)) {
    problem = tooBig ? "notes.json is too large" : "notes.json cannot be read";
    return false;
  }
  try {
    const json j = json::parse(raw);
    if (!j.is_object() || !j.contains("text") || !j["text"].is_string()) throw std::runtime_error("shape");
    text = j["text"].get<std::string>();
    if (!validUtf8(text)) throw std::runtime_error("utf8");
  } catch (...) {
    text.clear();
    problem = "notes.json is unreadable (invalid content); fix or delete it";
    return false;
  }
  return true;
}

}  // namespace

json notesCall(const std::string& tool, const json& args, const std::string& dir, size_t maxBytes, bool& accepted) {
  accepted = true;
  std::lock_guard<std::mutex> lock(gFileMutex);
  std::string text, problem;
  const bool loaded = loadNotes(dir, text, problem);
  auto view = [&](bool ok) {
    return json{{"ok", ok}, {"status", "ok"}, {"sample", false}, {"text", text}, {"bytes", text.size()}, {"maxBytes", maxBytes}};
  };
  if (tool == "notes.read") {
    if (!args.is_null() && !(args.is_object() && args.empty())) {
      accepted = false;
      return json();
    }
    if (!loaded) {
      json v = view(false);
      v["status"] = "error";
      v["error"] = problem;
      return v;
    }
    return view(true);
  }
  if (tool == "notes.write") {
    std::string err;
    if (!loaded) return fail(problem);
    if (!args.is_object() || !onlyKeys(args, {"text"}, err)) return fail(err.empty() ? "text is required" : err);
    if (!args.contains("text") || !args["text"].is_string()) return fail("text must be a string");
    const std::string v = args["text"].get<std::string>();
    if (v.size() > maxBytes) return fail("the note is larger than " + std::to_string(maxBytes) + " bytes");
    if (!validUtf8(v)) return fail("text must be valid UTF-8");
    for (unsigned char c : v)
      if ((c < 0x20 && c != '\n' && c != '\t' && c != '\r') || c == 0x7f) return fail("text must not contain control characters");
    const json j = {{"version", 1}, {"text", v}};
    if (!atomicWriteFile(dir, "notes.json", j.dump(2) + "\n", err)) return fail(err);
    text = v;
    return view(true);
  }
  accepted = false;
  return json();
}

std::string notesProblem(const std::string& dir) {
  std::lock_guard<std::mutex> lock(gFileMutex);
  std::string text, problem;
  loadNotes(dir, text, problem);
  return problem;
}

}  // namespace detail
}  // namespace opensurface::host
