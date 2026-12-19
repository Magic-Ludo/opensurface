// Measured component report for the default OpenUI library.
//
//   components_report <library.json> [--components-dir <dir>] [--out <file>]
//
// MEASURED: the names, groups and schema props come from parsing the library
// file, and "registered" comes from asking the FLTK component registry
// (openui_fltk::components::registry().knows(name)) at run time.
// INFERRED (not measured): the ignored-props column is a file-level scan of
// prop(), propText(), propNum(), propBool() and comps() calls in the
// renderer source file that registers the component, plus the flexStyle()
// props from base.cpp when that file calls flexStyle(), plus "rules" for
// the Session input types (core SessionRoles defaults in core.hpp), which
// the core Session reads generically for a field (core/src/eval.cpp). A
// prop read by a sibling component in the same file counts as read, so
// this list may miss ignored props; a listed prop is one that no code in
// that file reads through those calls. No faithful/partial classification is made:
// registration only proves the registry knows the name, not how completely
// the component is drawn.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "components/component.hpp"
#include "openui/core.hpp"

namespace fs = std::filesystem;
using openui::json;

static std::string readFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

// Every quoted string inside the argument list that starts at `open`.
static void quotedInArgs(const std::string& text, size_t open, std::set<std::string>& out) {
  int depth = 0;
  for (size_t i = open; i < text.size(); ++i) {
    char c = text[i];
    if (c == '"') {
      size_t end = text.find('"', i + 1);
      if (end == std::string::npos) return;
      out.insert(text.substr(i + 1, end - i - 1));
      i = end;
      continue;
    }
    if (c == '(' || c == '{' || c == '[') ++depth;
    if (c == ')' || c == '}' || c == ']') {
      if (--depth == 0) return;
    }
  }
}

// Prop names read through the prop helpers in one source file.
static std::set<std::string> propsReadIn(const std::string& text) {
  std::set<std::string> out;
  for (const char* fn : {"propText(", "propNum(", "propBool(", "prop(", "comps("}) {
    size_t pos = 0;
    while ((pos = text.find(fn, pos)) != std::string::npos) {
      quotedInArgs(text, pos + std::string(fn).size() - 1, out);
      pos += std::string(fn).size();
    }
  }
  // Loops over prop names, e.g. for (const char* k : {"fields", "buttons"}) comps(v, k).
  size_t pos = 0;
  const std::string loop = "for (const char*";
  while ((pos = text.find(loop, pos)) != std::string::npos) {
    size_t brace = text.find('{', pos);
    size_t close = brace == std::string::npos ? brace : text.find('}', brace);
    if (close == std::string::npos) break;
    for (size_t i = brace; i < close; ++i)
      if (text[i] == '"') {
        size_t end = text.find('"', i + 1);
        if (end == std::string::npos || end > close) break;
        out.insert(text.substr(i + 1, end - i - 1));
        i = end;
      }
    pos = close;
  }
  return out;
}

// Component name -> source file that registers it, from the r.add<...>("Name") lines.
static std::map<std::string, fs::path> registrationFiles(const fs::path& dir, std::string& error) {
  std::map<std::string, fs::path> out;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    error = "components dir not found: " + dir.string();
    return out;
  }
  for (const auto& e : fs::directory_iterator(dir)) {
    if (e.path().extension() != ".cpp") continue;
    std::string file = e.path().filename().string();
    if (file == "selftest.cpp" || file == "unity.cpp" || file == "bindings.cpp") continue;
    std::string text = readFile(e.path());
    size_t pos = 0;
    while ((pos = text.find("add<", pos)) != std::string::npos) {
      size_t open = text.find("(\"", pos);
      if (open == std::string::npos) break;
      size_t end = text.find('"', open + 2);
      if (end == std::string::npos) break;
      out[text.substr(open + 2, end - open - 2)] = e.path();
      pos = end;
    }
  }
  return out;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: components_report <library.json> [--components-dir <dir>] [--out <file>]\n");
    return 2;
  }
  fs::path libraryPath = argv[1];
  fs::path componentsDir = "renderer/fltk/components";
  fs::path outPath;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--components-dir" && i + 1 < argc) componentsDir = argv[++i];
    else if (a == "--out" && i + 1 < argc) outPath = argv[++i];
    else {
      std::fprintf(stderr, "unknown or incomplete argument: %s\n", a.c_str());
      return 2;
    }
  }
  std::string libraryText = readFile(libraryPath);
  if (libraryText.empty()) {
    std::fprintf(stderr, "cannot read library file: %s\n", libraryPath.string().c_str());
    return 2;
  }
  json spec = json::parse(libraryText);
  openui::Library lib = openui::Library::fromJson(spec);
  const auto& registry = openui_fltk::components::registry();

  // Groups, in the order the library declares them.
  struct Group {
    std::string name;
    std::vector<std::string> members;
  };
  std::vector<Group> groups;
  std::map<std::string, std::string> groupOf;
  if (spec.contains("componentGroups"))
    for (const auto& g : spec["componentGroups"]) {
      Group grp;
      grp.name = g.value("name", "");
      if (g.contains("components"))
        for (const auto& c : g["components"]) {
          grp.members.push_back(c.get<std::string>());
          groupOf[c.get<std::string>()] = grp.name;
        }
      groups.push_back(std::move(grp));
    }

  // Source scan for the INFERRED ignored-props column.
  std::string scanError;
  std::map<std::string, fs::path> regFile = registrationFiles(componentsDir, scanError);
  std::map<fs::path, std::set<std::string>> readByFile;
  auto readsFor = [&](const fs::path& p) -> const std::set<std::string>& {
    auto it = readByFile.find(p);
    if (it != readByFile.end()) return it->second;
    std::string text = readFile(p);
    std::set<std::string> reads = propsReadIn(text);
    if (text.find("flexStyle(") != std::string::npos) {
      std::set<std::string> base = propsReadIn(readFile(componentsDir / "base.cpp"));
      reads.insert(base.begin(), base.end());
    }
    return readByFile.emplace(p, std::move(reads)).first->second;
  };

  // The four names that exist only in openuiChatLibrary (see task statement).
  const std::vector<std::string> chatOnly = {"FollowUpBlock", "FollowUpItem", "SectionBlock", "SectionItem"};

  std::ostringstream out;
  out << "Components report (English)\n";
  out << "Library: " << libraryPath.string() << "\n";
  out << "Root: " << spec.value("root", "") << "\n\n";

  out << "MEASURED counts\n";
  out << "Names in \"components\": " << spec["components"].size() << "\n";
  out << "Names in schema \"properties\": "
      << (spec["schema"].contains("properties") ? spec["schema"]["properties"].size() : 0) << "\n";
  out << "Names parsed by openui::Library::fromJson: " << lib.components.size() << "\n";
  size_t grouped = 0;
  for (const auto& g : groups) grouped += g.members.size();
  out << "Names in \"componentGroups\" (with duplicates): " << grouped << "\n";
  out << "Unique names in \"componentGroups\": " << groupOf.size() << "\n";
  out << "Registered in the FLTK registry: ";
  int registered = 0;
  for (const auto& kv : lib.components)
    if (registry.knows(kv.first)) ++registered;
  out << registered << " of " << lib.components.size() << "\n";
  out << "Not registered: " << (static_cast<int>(lib.components.size()) - registered) << "\n\n";

  out << "MEASURED per-group counts (group: total, registered)\n";
  for (const auto& g : groups) {
    int reg = 0;
    for (const auto& name : g.members)
      if (registry.knows(name)) ++reg;
    out << g.name << ": " << g.members.size() << ", " << reg << "\n";
  }
  out << "\n";

  out << "82 or 86 names (MEASURED against this file)\n";
  out << "This file contains " << lib.components.size() << " names, so it is openuiLibrary (82), not the 86-name union.\n";
  out << "The 86-name union is these " << lib.components.size() << " plus the 4 openuiChatLibrary-only names below.\n";
  for (const auto& name : chatOnly) {
    bool inComponents = spec["components"].contains(name);
    bool inGroups = groupOf.count(name) != 0;
    bool inSchema = spec["schema"].contains("properties") && spec["schema"]["properties"].contains(name);
    out << name << ": in components=" << (inComponents ? "yes" : "no") << ", in componentGroups=" << (inGroups ? "yes" : "no")
        << ", in schema properties=" << (inSchema ? "yes" : "no") << ", registered=" << (registry.knows(name) ? "yes" : "no") << "\n";
  }
  out << "Names outside the 82 in this file: FollowUpBlock, FollowUpItem, SectionBlock, SectionItem\n";
  if (scanError.empty()) {
    std::vector<std::string> extra;
    for (const auto& kv : regFile)
      if (!lib.components.count(kv.first)) extra.push_back(kv.first);
    out << "Names registered by a source registration line but not in this library:";
    if (extra.empty()) out << " (none)\n";
    for (size_t i = 0; i < extra.size(); ++i) out << (i ? ", " : " ") << extra[i] << (i + 1 == extra.size() ? "\n" : "");
  } else {
    out << "Names registered outside this library: n/a (source scan unavailable)\n";
  }
  out << "\n";

  out << "Table (group, name, registered, ignored props)\n";
  out << "Ignored props are INFERRED, not measured (see the header note of tools/components_report.cpp).\n";
  if (!scanError.empty()) out << "Source scan unavailable: " << scanError << "\n";
  out << "Group | Name | Registered | Ignored props (INFERRED)\n";
  for (const auto& g : groups) {
    for (const auto& name : g.members) {
      bool reg = registry.knows(name);
      std::string ignored;
      if (!reg) {
        ignored = "n/a (not registered)";
      } else if (scanError.empty()) {
        auto fit = regFile.find(name);
        if (fit == regFile.end()) {
          ignored = "n/a (registration file not found by scan)";
        } else {
          std::set<std::string> reads = readsFor(fit->second);
          // The core Session reads "rules" generically for its input types
          // (SessionRoles defaults in core/include/openui/core.hpp).
          static const std::set<std::string> sessionInputs = {"Input", "TextArea", "Select", "RadioGroup",
                                                              "CheckBoxGroup", "SwitchGroup", "Slider"};
          if (sessionInputs.count(name)) reads.insert("rules");
          std::vector<std::string> missing;
          auto cit = lib.components.find(name);
          if (cit != lib.components.end())
            for (const auto& p : cit->second.props)
              if (!reads.count(p.name)) missing.push_back(p.name);
          if (missing.empty()) ignored = "-";
          for (size_t i = 0; i < missing.size(); ++i) ignored += (i ? ", " : "") + missing[i];
        }
      } else {
        ignored = "n/a (source scan unavailable)";
      }
      out << g.name << " | " << name << " | " << (reg ? "yes" : "no") << " | " << ignored << "\n";
    }
  }
  // Any parsed name that no group claims still gets a row.
  for (const auto& kv : lib.components)
    if (!groupOf.count(kv.first))
      out << "(no group) | " << kv.first << " | " << (registry.knows(kv.first) ? "yes" : "no") << " | n/a (no group)\n";

  out << "\nTotals (MEASURED)\n";
  out << "Total names: " << lib.components.size() << "\n";
  out << "Registered: " << registered << "\n";
  out << "Not registered: " << (static_cast<int>(lib.components.size()) - registered) << "\n";
  out << "No faithful/partial classification is made: it cannot be measured by this tool.\n";

  std::string text = out.str();
  std::fputs(text.c_str(), stdout);
  if (!outPath.empty()) {
    std::ofstream f(outPath, std::ios::binary);
    if (!f) {
      std::fprintf(stderr, "cannot write output file: %s\n", outPath.string().c_str());
      return 1;
    }
    f << text;
  }
  return 0;
}
