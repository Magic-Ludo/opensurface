#include "library.hpp"

#include <fstream>
#include <sstream>

#include "components/bindings.hpp"

namespace opensurface_cli {
namespace {

std::string toUpperAscii(std::string s) {
  for (auto& c : s)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
  return s;
}

}  // namespace

HostLibraryPtr loadHostLibrary(const std::filesystem::path& path, const std::string& id, std::string& err) {
  err.clear();
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    err = "library not found: " + path.string();
    return nullptr;
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  auto out = std::make_shared<HostLibrary>();
  out->path = path;
  try {
    out->spec = openui::json::parse(ss.str());
    out->lib = openui::Library::fromJson(out->spec);
    out->id = !id.empty() ? id : out->spec.value("id", "custom");
  } catch (const std::exception& e) {
    err = "invalid library " + path.string() + ": " + e.what();
    return nullptr;
  }
  // Same registration as tools/conformance.cpp and tools/scenecheck.cpp.
  out->lib.impls["Upper"] = [](const std::vector<openui::Value>& a) {
    return a.empty() || a[0].kind != openui::Kind::Str ? openui::Value::null()
                                                       : openui::Value::str(toUpperAscii(a[0].s));
  };
  openui_fltk::bindSignatureProps(out->lib, out->spec);
  return out;
}

bool programIsClean(const openui::Library& lib, const std::string& source) {
  const openui::Result r = openui::parse(lib, source);
  if (!r.hasRoot || !r.unresolved.empty() || !r.orphans.empty()) return false;
  for (const auto& e : r.errors)
    if (!e.warning) return false;
  return true;
}

Libraries::Libraries(std::filesystem::path defaultPath, std::filesystem::path fixturesPath,
                     std::filesystem::path overridePath)
    : defaultPath_(std::move(defaultPath)),
      fixturesPath_(std::move(fixturesPath)),
      overridePath_(std::move(overridePath)) {}

HostLibraryPtr Libraries::defaultLibrary(std::string& err) {
  if (!default_) default_ = loadHostLibrary(defaultPath_, kDefaultLibraryId, err);
  return default_;
}

HostLibraryPtr Libraries::fixturesLibrary(std::string& err) {
  if (!fixtures_) fixtures_ = loadHostLibrary(fixturesPath_, kFixturesLibraryId, err);
  return fixtures_;
}

HostLibraryPtr Libraries::primary(std::string& err) {
  err.clear();
  if (overridePath_.empty()) return defaultLibrary(err);
  if (!override_) override_ = loadHostLibrary(overridePath_, "", err);
  return override_;
}

HostLibraryPtr Libraries::forProgram(const std::string& source, const std::string& libraryId, bool legacyWidget,
                                     std::string& err) {
  err.clear();
  if (!overridePath_.empty()) return primary(err);
  if (libraryId == kDefaultLibraryId) return defaultLibrary(err);
  if (libraryId == kFixturesLibraryId) return fixturesLibrary(err);
  std::string e1, e2;
  HostLibraryPtr first = legacyWidget ? fixturesLibrary(e1) : defaultLibrary(e1);
  HostLibraryPtr second = legacyWidget ? defaultLibrary(e2) : fixturesLibrary(e2);
  if (first && programIsClean(first->lib, source)) return first;
  if (second && programIsClean(second->lib, source)) return second;
  // Neither is clean: report against the default library.
  HostLibraryPtr fallback = legacyWidget ? second : first;
  if (!fallback) fallback = legacyWidget ? first : second;
  if (!fallback) err = !e1.empty() ? e1 : e2;
  return fallback;
}

HostLibraryPtr Libraries::forWidgetText(const std::string& text, std::string& err) {
  const openui::json j = openui::json::parse(text, nullptr, false);
  std::string source, id;
  if (j.is_object()) {
    if (j.contains("source") && j["source"].is_string()) source = j["source"].get<std::string>();
    if (j.contains("libraryId") && j["libraryId"].is_string()) id = j["libraryId"].get<std::string>();
  }
  return forProgram(source, id, /*legacyWidget=*/true, err);
}

}  // namespace opensurface_cli
