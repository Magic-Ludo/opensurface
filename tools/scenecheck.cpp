// Parses each scenes/*/stream.oui against the library and reports any diagnostics.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include "openui/core.hpp"
#include "openui_fltk.hpp"
namespace fs = std::filesystem;
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream s; s << f.rdbuf(); return s.str(); }
int main(int argc, char** argv) {
  if (argc < 3) { std::cerr << "scenecheck <library.json> <scenes-dir>\n"; return 2; }
  auto spec = openui::json::parse(slurp(argv[1]));
  auto lib = openui::Library::fromJson(spec);
  openui_fltk::bindSignatureProps(lib, spec);  // $binding props declared by the signatures
  lib.impls["Upper"] = [](const std::vector<openui::Value>& a) { return a.empty() ? openui::Value::null() : a[0]; };
  lib.setBindable("Input", "value"); lib.setBindable("Select", "value");
  std::vector<fs::path> dirs;
  for (auto& e : fs::directory_iterator(argv[2])) if (e.is_directory()) dirs.push_back(e.path());
  std::sort(dirs.begin(), dirs.end());
  int bad = 0;
  for (auto& d : dirs) {
    auto r = openui::parse(lib, slurp(d / "stream.oui"));
    auto j = openui::toCanonical(r, true);
    bool ok = r.hasRoot && r.errors.empty() && r.unresolved.empty() && r.orphans.empty();
    std::cout << (ok ? "OK   " : "FAIL ") << d.filename().string() << "\n";
    if (!ok) { ++bad; std::cout << "  errors=" << j["errorObjects"].dump() << " unresolved=" << j["unresolved"].dump() << " orphans=" << j["orphans"].dump() << "\n"; }
  }
  return bad ? 1 : 0;
}
