// pin — pinned OpenSurface widgets (cli/pin.*).
//
//   pin <scene|file.oui|.owidget>: writes a .owidget in the user config
//       directory, then launches a DETACHED INDEPENDENT PROCESS
//       (<host argv[0]> run <file.owidget>) — fork + setsid + exec,
//       never a shell, never the network, no LLM call.
//   run <fichier.owidget> : charge le fichier (validation stricte via
//       owidget.*), alimente un openui::Stream en une fois, affiche la
//       window with the recorded geometry/theme. No network.
//   list: lists the pinned widgets (*.owidget files of the directory).
//   unpin <name>: deletes the pinned widget of that name (anti-traversal guard).
//
// The window is an openui_fltk::FloatWindow (renderer/fltk/floatwin.*) themed by
// openui_fltk::setThemeMode from `theme`; `window.pinned` goes to the constructor
// and is confirmed by setPinned() after show() (on X11 the EWMH request is sent on show).
#pragma once

#include <string>
#include <vector>

#include "library.hpp"
#include "openui/core.hpp"
#include "owidget.hpp"

namespace opensurface_cli {

// Dossier de config utilisateur : $XDG_CONFIG_HOME/opensurface, sinon
// $HOME/.config/opensurface. Empty string when HOME is not found.
std::string configDir();
std::string widgetsDir();  // configDir() + "/widgets"

// Writes the widget (atomic write: temporary file + rename).
// Retourne le chemin final dans `outPath`.
bool saveWidget(const OWidget& w, std::string& err, std::string& outPath);

// Builds a widget from a `pin` input:
// The library is chosen from the program (Libraries::forProgram) and recorded in libraryId; a new
// widget takes `theme`, an existing .owidget keeps its own.
//  - a scene directory (holds prompt.txt + stream.oui);
//  - a scene name looked up under `scenesRoot`;
//  - fichier .oui (name = nom de fichier sans extension) ;
//  - a .owidget file (revalidated, then copied into the widgets directory).
// The source is validated by parseOwidget before anything is saved.
bool buildWidgetFromInput(const std::string& input, const std::string& scenesRoot, Libraries& libraries,
                          const std::string& theme, OWidget& out, std::string& err);

std::vector<OWidget> listWidgets(Libraries& libraries, std::string& err);
bool unpinWidget(const std::string& name, std::string& err);

// Launches `exePath run <owidgetPath>` as a detached independent process
// (double fork, setsid, stdio on /dev/null). Returns the intermediate pid
// (>0) or -1 with `err`. No shell: direct exec of the host binary.
// A non-empty `libraryPath` is passed on as `--library`.
int launchDetached(const std::string& exePath, const std::string& owidgetPath, std::string& err,
                   const std::string& libraryPath = {});

// `opensurface run` : valide, rend et (si runLoop) entre dans Fl::run().
// When runLoop == false, shows, pumps a few events and returns the
// visible texts (headless tests under Xvfb). No network.
struct RunOutcome {
  int code = 0;
  std::vector<std::string> visibleTexts;
};
// `config` gives the display scale, the theme of a widget without one and the enabled host tools.
RunOutcome runWidgetFile(const std::string& path, Libraries& libraries, const openui::json& config,
                         bool runLoop, std::string& err);

}  // namespace opensurface_cli
