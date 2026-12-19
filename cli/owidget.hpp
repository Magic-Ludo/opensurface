// owidget — format `.owidget` (JSON) d'OpenSurface, prompt D.
//
// No UI, no network, no execution: this module only reads/validates/writes data.
//
// Format (every field is data, never host code):
//   { "version": 1, "name": "...", "prompt": "...", "source": "<OpenUI Lang>",
//     "state": { ... }, "theme": "dark"|"light",
//     "window": {"x":0,"y":0,"w":640,"h":480,"pinned":false},
//     "libraryId": "fixtures" }
//
// Lecture stricte :
//  - a key allowlist (any unknown key is refused, so any executable field
//    — command, exec, shell, script, onLoad, url to open, … —
//    is refused by construction, with a dedicated message for those names);
//  - bounded sizes (file, source, strings, state);
//  - `source` validated by the OpenUI Lang parser: root present and
//    no error / unresolved reference / orphan (same criterion as
//    tools/scenecheck.cpp).
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "openui/core.hpp"

namespace opensurface_cli {

inline constexpr std::size_t kMaxOwidgetBytes = 256 * 1024;  // fichier entier
inline constexpr std::size_t kMaxSourceBytes = 64 * 1024;    // source OpenUI Lang
inline constexpr std::size_t kMaxPromptBytes = 4096;
inline constexpr std::size_t kMaxNameBytes = 64;
inline constexpr std::size_t kMaxStateBytes = 16 * 1024;  // serialized state

struct WindowSpec {
  int x = 0;
  int y = 0;
  int w = 640;
  int h = 480;
  bool hasPosition = false;  // x/y absent => placement left to the system
  bool pinned = false;
};

struct OWidget {
  int version = 1;
  std::string name;
  std::string prompt;
  std::string source;  // OpenUI Lang, validated by openui::parse
  openui::json state = openui::json::object();
  std::string theme = "dark";  // "dark" | "light"
  bool hasTheme = false;       // the file names one; otherwise `run` uses the configured theme
  WindowSpec window;
  std::string libraryId;
};

// Safe file name: [A-Za-z0-9][A-Za-z0-9._-]*, no "..", <= 64 bytes.
// Also the anti-traversal guard for pin/list/unpin.
bool isSafeWidgetName(std::string_view name);

// True when the key (at any known depth) names an execution.
bool isExecutableKey(std::string_view key);

// Valide `text` (contenu complet d'un .owidget) contre `lib`.
// On success fills `out` and returns true; otherwise `err` explains the refusal.
bool parseOwidget(std::string_view text, const openui::Library& lib, OWidget& out, std::string& err);

// Lit un fichier .owidget : refuse tout fichier > kMaxOwidgetBytes avant parse.
bool loadOwidget(const std::string& path, const openui::Library& lib, OWidget& out, std::string& err);

// Canonical serialization (keys in the format order). Does not validate:
// go through parseOwidget for any data from outside.
std::string serializeOwidget(const OWidget& w);

// Converts a JSON state value into a core value (for Stream::setState).
// Objects become openui::Value Obj; the OpenUI state keys
// gardent leur nom tel quel (ex. "$amount" ou "amount" selon la source).
openui::Value jsonToValue(const openui::json& j);

}  // namespace opensurface_cli
