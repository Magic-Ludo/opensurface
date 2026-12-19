// Conformance harness for the OpenUI Lang fixtures (spec/fixtures/1.0).
// Level 1 (program, editing, validation) and level 2 (interactions.json): language.md Appendix B
// and fixtures/1.0/README.md.
//
//   conformance <fixtures-dir> [--filter substring] [--chunks N] [--seed S] [-v]
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>

#include "openui/core.hpp"

namespace fs = std::filesystem;
using openui::json;

static std::string readFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static bool jsonEq(const json& a, const json& b) {
  if (a.is_number() && b.is_number()) return a.get<double>() == b.get<double>();
  if (a.type() != b.type()) return false;
  if (a.is_object()) {
    if (a.size() != b.size()) return false;
    for (auto it = a.begin(); it != a.end(); ++it) {
      if (!b.contains(it.key()) || !jsonEq(it.value(), b[it.key()])) return false;
    }
    return true;
  }
  if (a.is_array()) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
      if (!jsonEq(a[i], b[i])) return false;
    return true;
  }
  return a == b;
}

static std::string show(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// Returns an empty string on success, otherwise a description of the first difference.
static std::string compare(const json& exp, const json& act) {
  if (!jsonEq(exp["root"], act["root"])) return "root differs\n  expected: " + show(exp["root"]) + "\n  actual:   " + show(act["root"]);
  // errors: multiset on {code, statementId}; an entry without statementId matches any statement.
  {
    std::vector<json> pool = act["errors"].get<std::vector<json>>();
    for (const auto& e : exp["errors"]) {
      auto it = std::find_if(pool.begin(), pool.end(), [&](const json& a) {
        if (a["code"] != e["code"]) return false;
        return !e.contains("statementId") || (a.contains("statementId") && a["statementId"] == e["statementId"]);
      });
      if (it == pool.end()) return "missing error " + show(e) + "\n  actual errors: " + show(act["errors"]);
      pool.erase(it);
    }
    if (!pool.empty()) return "unexpected errors: " + show(json(pool)) + "\n  expected: " + show(exp["errors"]);
  }
  for (const char* key : {"unresolved", "orphans"}) {
    std::vector<std::string> x = exp[key].get<std::vector<std::string>>(), y = act[key].get<std::vector<std::string>>();
    std::sort(x.begin(), x.end());
    std::sort(y.begin(), y.end());
    x.erase(std::unique(x.begin(), x.end()), x.end());
    y.erase(std::unique(y.begin(), y.end()), y.end());
    if (x != y) return std::string(key) + " differ\n  expected: " + show(exp[key]) + "\n  actual:   " + show(act[key]);
  }
  if (exp["incomplete"] != act["incomplete"]) return "incomplete differs";
  if (exp.contains("state") && !jsonEq(exp["state"], act["state"]))
    return "state differs\n  expected: " + show(exp["state"]) + "\n  actual:   " + show(act["state"]);
  if (exp.contains("statements") && !jsonEq(exp["statements"], act["statements"]))
    return "statements differ\n  expected: " + show(exp["statements"]) + "\n  actual:   " + show(act["statements"]);
  if (exp.contains("errorObjects")) {
    std::vector<json> pool = act["errorObjects"].get<std::vector<json>>();
    for (const auto& eo : exp["errorObjects"]) {
      auto it = std::find_if(pool.begin(), pool.end(), [&](const json& a) {
        for (auto k = eo.begin(); k != eo.end(); ++k)
          if (!a.contains(k.key()) || a[k.key()] != k.value()) return false;
        return true;
      });
      if (it == pool.end()) return "missing errorObject " + show(eo) + "\n  actual: " + show(act["errorObjects"]);
      pool.erase(it);
    }
  }
  return "";
}


// ───────────── validation.json (state/*-validation-*) ─────────────

static std::string checkValidation(const json& file) {
  std::string out;
  int n = 0;
  for (const auto& c : file.at("cases")) {
    bool valid = openui::validateField(c.at("rules"), c.at("value")).valid;
    if (valid != c.at("valid").get<bool>())
      out += "  case " + std::to_string(n) + ": rules " + show(c["rules"]) + " value " + show(c["value"]) +
             " expected " + (c["valid"].get<bool>() ? "valid" : "invalid") + "\n";
    ++n;
  }
  return out;
}

// ───────────── interactions.json (level 2) ─────────────

// Mounts the program, replays the interactions and reports what the host saw.
// `rechunk` splits the text at random instead of feeding it as given.
static json runInteractions(const openui::Library& lib, const std::vector<std::string>& chunks, const json& file,
                            std::mt19937* rechunk, std::string& problem) {
  std::map<std::string, json> toolResults;
  openui::Session sess(lib, [&](const std::string& tool, const json&, json& result) {
    auto it = toolResults.find(tool);
    if (it == toolResults.end()) return false;
    result = it->second;
    return true;
  });
  const json& steps = file.at("interactions");
  size_t i = 0;
  // Tool interactions before the first user interaction apply before the program mounts.
  for (; i < steps.size() && steps[i].contains("tool"); ++i) toolResults[steps[i]["tool"].get<std::string>()] = steps[i]["result"];

  if (rechunk) {
    std::string joined;
    for (const auto& c : chunks) joined += c;
    size_t pos = 0;
    while (pos < joined.size()) {
      size_t len = 1 + (*rechunk)() % 12;
      sess.feed(std::string_view(joined).substr(pos, len));
      pos += len;
    }
  } else {
    for (const auto& c : chunks) sess.feed(c);
  }
  sess.finish();

  for (; i < steps.size(); ++i) {
    const json& st = steps[i];
    if (st.contains("tool")) toolResults[st["tool"].get<std::string>()] = st["result"];
    else if (st.contains("click")) {
      if (!sess.click(st["click"].get<std::string>())) problem += "no Button '" + st["click"].get<std::string>() + "'; ";
    } else if (st.contains("type")) {
      if (!sess.type(st["type"][0].get<std::string>(), st["type"][1].get<std::string>()))
        problem += "no Input '" + st["type"][0].get<std::string>() + "'; ";
    } else {
      problem += "unknown interaction " + show(st) + "; ";
    }
  }

  json out = json::object();
  out["events"] = json::array();
  for (const auto& e : sess.events()) out["events"].push_back(e.toJson());
  out["state"] = sess.state();
  out["toolCalls"] = json::array();
  for (const auto& c : sess.toolCalls()) {
    json call = json{{"tool", c.tool}, {"args", c.args}};
    // Consecutive identical calls count once (fixtures/1.0/README.md).
    if (!out["toolCalls"].empty() && jsonEq(out["toolCalls"].back(), call)) continue;
    out["toolCalls"].push_back(std::move(call));
  }
  return out;
}

static std::string compareInteractions(const json& expected, const json& actual) {
  const json& evs = actual["events"];
  if (expected.contains("events")) {
    const json& want = expected["events"];
    if (want.size() != evs.size()) return "events: expected " + std::to_string(want.size()) + ", got " + std::to_string(evs.size()) + "\n  actual: " + show(evs);
    for (size_t k = 0; k < want.size(); ++k) {
      for (auto it = want[k].begin(); it != want[k].end(); ++it) {
        bool has = evs[k].contains(it.key()) && !evs[k][it.key()].is_null();
        if (it.value().is_null()) {  // "formName": null means the key is absent or null
          if (has) return "event " + std::to_string(k) + ": " + it.key() + " should be absent\n  actual: " + show(evs[k]);
        } else if (!has || !jsonEq(it.value(), evs[k][it.key()])) {
          return "event " + std::to_string(k) + ": " + it.key() + " differs\n  expected: " + show(it.value()) +
                 "\n  actual:   " + (evs[k].contains(it.key()) ? show(evs[k][it.key()]) : "(absent)");
        }
      }
    }
  }
  if (expected.contains("state"))
    for (auto it = expected["state"].begin(); it != expected["state"].end(); ++it)
      if (!actual["state"].contains(it.key()) || !jsonEq(it.value(), actual["state"][it.key()]))
        return "state " + it.key() + " differs\n  expected: " + show(it.value()) + "\n  actual:   " + show(actual["state"]);
  if (expected.contains("toolCalls") && !jsonEq(expected["toolCalls"], actual["toolCalls"]))
    return "toolCalls differ\n  expected: " + show(expected["toolCalls"]) + "\n  actual:   " + show(actual["toolCalls"]);
  return "";
}

static std::string toUpperAscii(std::string s) {
  for (auto& c : s)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
  return s;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: conformance <fixtures-dir> [--filter s] [--chunks N] [--seed S] [-v]\n");
    return 2;
  }
  fs::path root = argv[1];
  std::string filter;
  int fuzz = 0;
  unsigned seed = 1;
  bool verbose = false;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--filter" && i + 1 < argc) filter = argv[++i];
    else if (a == "--chunks" && i + 1 < argc) fuzz = std::atoi(argv[++i]);
    else if (a == "--seed" && i + 1 < argc) seed = static_cast<unsigned>(std::atoi(argv[++i]));
    else if (a == "-v") verbose = true;
  }

  openui::Library lib = openui::Library::fromJson(json::parse(readFile(root / "library.json")));
  lib.impls["Upper"] = [](const std::vector<openui::Value>& a) {
    return a.empty() || a[0].kind != openui::Kind::Str ? openui::Value::null()
                                                         : openui::Value::str(toUpperAscii(a[0].s));
  };
  lib.setBindable("Input", "value");
  lib.setBindable("Select", "value");

  int pass = 0, fail = 0, skipped = 0, fuzzFail = 0;
  int l1 = 0, l2 = 0, editing = 0, validation = 0, validationCases = 0, fuzzRuns = 0;
  std::mt19937 rng(seed);

  for (const char* area : {"grammar", "entry", "streaming", "evaluation", "errors", "state", "actions", "editing"}) {
    fs::path dir = root / area;
    if (!fs::exists(dir)) continue;
    std::vector<fs::path> cases;
    for (const auto& e : fs::directory_iterator(dir))
      if (e.is_directory()) cases.push_back(e.path());
    std::sort(cases.begin(), cases.end());
    for (const auto& c : cases) {
      std::string name = std::string(area) + "/" + c.filename().string();
      if (!filter.empty() && name.find(filter) == std::string::npos) continue;

      // validation.json: rules and values, no program.
      if (fs::exists(c / "validation.json")) {
        json file = json::parse(readFile(c / "validation.json"));
        std::string d = checkValidation(file);
        bool ok = d.empty();
        ++(ok ? pass : fail);
        ++validation;
        validationCases += static_cast<int>(file.at("cases").size());
        std::printf("%s %s  (validation, %zu rule checks)\n", ok ? "PASS" : "FAIL", name.c_str(), file.at("cases").size());
        if (!ok) std::printf("%s", d.c_str());
        continue;
      }
      if (!fs::exists(c / "expected.json")) { ++skipped; if (verbose) std::printf("SKIP %s (no expected.json)\n", name.c_str()); continue; }

      json exp = json::parse(readFile(c / "expected.json"));
      std::vector<std::string> chunks;
      bool isEditing = fs::exists(c / "patch.oui");
      if (isEditing) {
        // The model's reply is merged into the current program (section 7), then read as a program.
        chunks.push_back(openui::mergePatch(readFile(c / "input.oui"), readFile(c / "patch.oui")));
      } else if (fs::exists(c / "chunks.json")) {
        for (const auto& s : json::parse(readFile(c / "chunks.json"))) chunks.push_back(s.get<std::string>());
      } else {
        chunks.push_back(readFile(c / "input.oui"));
      }
      std::string joined;
      for (const auto& s : chunks) joined += s;

      // Streamed: every chunk, a snapshot after each, then the end of the stream.
      openui::Stream st(lib);
      for (const auto& ch : chunks) {
        st.feed(ch);
        (void)st.snapshot();
      }
      openui::Result streamedRes = st.end();
      json streamed = openui::toCanonical(streamedRes);
      json batch = openui::toCanonical(openui::parse(lib, joined));

      std::string d1 = compare(exp, streamed), d2 = compare(exp, batch), d3, d4;
      // Round-trip check (section 9.2): serialize the tree, parse it back, expect the same root.
      if (name.find("roundtrip") != std::string::npos && streamedRes.hasRoot) {
        std::string src = "root = " + openui::serialize(lib, streamedRes.root) + "\n";
        openui::Result rt = openui::parse(lib, src);
        if (!rt.hasRoot || !jsonEq(openui::toJson(rt.root), openui::toJson(streamedRes.root)))
          d4 = "roundtrip differs\n  serialized: " + src + "  reparsed: " +
               (rt.hasRoot ? show(openui::toJson(rt.root)) : std::string("null"));
      }
      ++l1;
      if (isEditing) ++editing;

      // Level 2: replay interactions.json against the mounted program.
      bool hasL2 = fs::exists(c / "interactions.json");
      json inter, outcome;
      if (hasL2) {
        inter = json::parse(readFile(c / "interactions.json"));
        std::string problem;
        outcome = runInteractions(lib, chunks, inter, nullptr, problem);
        d3 = compareInteractions(inter.value("expected", json::object()), outcome);
        if (!problem.empty()) d3 = problem + d3;
        ++l2;
      }

      bool ok = d1.empty() && d2.empty() && d3.empty() && d4.empty();
      if (ok) ++pass;
      else ++fail;
      std::printf("%s %s%s\n", ok ? "PASS" : "FAIL", name.c_str(),
                  isEditing ? "  (editing)" : hasL2 ? "  (level 1 + 2)" : "");
      if (!ok) {
        std::printf("  %s%s%s%s\n", d1.empty() ? "" : ("[streamed] " + d1).c_str(), d2.empty() ? "" : ("[batch] " + d2).c_str(),
                    d3.empty() ? "" : ("[interactions] " + d3).c_str(), d4.empty() ? "" : ("[roundtrip] " + d4).c_str());
      }
      if (verbose && ok) std::printf("  %s\n", show(batch).c_str());

      // Property check: any chunking gives the same final result as the batch parse,
      // and the same host events, state and tool calls after the interactions.
      for (int k = 0; k < fuzz; ++k) {
        openui::Stream fs2(lib);
        size_t pos = 0;
        while (pos < joined.size()) {
          size_t len = 1 + rng() % 12;
          fs2.feed(std::string_view(joined).substr(pos, len));
          if (rng() % 3 == 0) (void)fs2.snapshot();
          pos += len;
        }
        json r = openui::toCanonical(fs2.end());
        ++fuzzRuns;
        std::string why;
        if (!jsonEq(r, batch)) why = "program";
        if (why.empty() && hasL2) {
          std::string problem;
          json o2 = runInteractions(lib, chunks, inter, &rng, problem);
          if (!jsonEq(o2, outcome)) why = "interactions";
        }
        if (!why.empty()) {
          ++fuzzFail;
          std::printf("  FUZZ-MISMATCH %s (%s, run %d)\n", name.c_str(), why.c_str(), k);
          break;
        }
      }
    }
  }
  std::printf("\nlevel 1: %d cases (%d editing), level 2: %d cases, validation: %d files / %d rule checks\n", l1, editing, l2, validation,
              validationCases);
  if (fuzz) std::printf("fuzz: %d random chunkings\n", fuzzRuns);
  std::printf("\n%d passed, %d failed, %d skipped%s\n", pass, fail, skipped,
              fuzz ? (", chunk-fuzz mismatches: " + std::to_string(fuzzFail)).c_str() : "");
  return fail == 0 && fuzzFail == 0 ? 0 : 1;
}
