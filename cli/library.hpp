// Component libraries of the CLI: the upstream openuiLibrary by default, the fixtures library for
// the scenes and widgets written against it, or the file given with --library (which then always wins).
//
// A program does not always name its library (a scene directory, a .oui file, a widget saved by an
// older build), so the choice falls back to "the first candidate under which the program is clean".
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "openui/core.hpp"

namespace opensurface_cli {

inline constexpr const char* kDefaultLibraryId = "openui-default";
inline constexpr const char* kFixturesLibraryId = "fixtures";

struct HostLibrary {
  std::string id;  // kDefaultLibraryId, kFixturesLibraryId, or the LibrarySpec "id" (else "custom")
  std::filesystem::path path;
  openui::json spec;    // the LibrarySpec as read
  openui::Library lib;  // with the CLI's custom functions and the bindable props of the signatures
};
using HostLibraryPtr = std::shared_ptr<const HostLibrary>;

// Loads one LibrarySpec file. Returns nullptr with `err` set when it cannot be read or parsed.
HostLibraryPtr loadHostLibrary(const std::filesystem::path& path, const std::string& id, std::string& err);

// True when `source` has a root and no error, unresolved reference or orphan under `lib`.
bool programIsClean(const openui::Library& lib, const std::string& source);

class Libraries {
 public:
  // `overridePath` is the --library argument (empty when absent).
  Libraries(std::filesystem::path defaultPath, std::filesystem::path fixturesPath,
            std::filesystem::path overridePath = {});

  // The library for new content with no program to look at: --library, else the default one.
  // nullptr with `err` set when it cannot be loaded.
  HostLibraryPtr primary(std::string& err);

  // The library for a program. `libraryId` is what the widget records (may be empty).
  // --library wins; then a known recorded id; then the first clean candidate (the fixtures library
  // first for a widget without id, which predates the upstream default; the default first otherwise).
  HostLibraryPtr forProgram(const std::string& source, const std::string& libraryId, bool legacyWidget,
                            std::string& err);

  // forProgram() reading "source" and "libraryId" out of the text of a .owidget file.
  HostLibraryPtr forWidgetText(const std::string& owidgetText, std::string& err);

 private:
  HostLibraryPtr defaultLibrary(std::string& err);
  HostLibraryPtr fixturesLibrary(std::string& err);

  std::filesystem::path defaultPath_, fixturesPath_, overridePath_;
  HostLibraryPtr default_, fixtures_, override_;
};

}  // namespace opensurface_cli
