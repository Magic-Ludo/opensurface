// tui/model - setup/doctor full-screen state, its focus list and the pure key update (model/update/view).
// No terminal, no file and no network here: effects are flags the controller consumes
// (saveRequested, testRequested, refreshRequested). The API key value never enters this model.
#pragma once
#include <string>
#include <vector>

#include "openui/core.hpp"

namespace opensurface_cli::tui {

enum class Screen { Overview, Provider, Modules, Display, Review };

struct DoctorRow {
  std::string status;  // OK, WARN or FAIL
  std::string module;
  std::string detail;
  std::string repair;
};

struct ModuleEntry {
  std::string id;
  std::string description;
};

struct Key {
  enum class Type { Char, Enter, Esc, Tab, BackTab, Up, Down, Left, Right, Backspace, Delete, F1, CtrlC, Resize, None };
  Type type = Type::None;
  char32_t ch = 0;  // Type::Char only
};

const char* screenName(Screen s);
std::vector<Screen> screensOf(bool doctorOnly);

struct Model {
  openui::json cfg;  // candidate configuration (sanitized shape of cli/config.*)
  std::string configDir;
  std::string platform;
  std::vector<DoctorRow> doctorRows;
  std::vector<ModuleEntry> modules;
  std::vector<std::string> log;  // log pane lines, oldest first
  Screen screen = Screen::Overview;
  int focus = 0;  // index into focusIds(*this)
  bool editing = false;
  std::string editId;
  std::string editBuffer;
  bool help = false;
  bool modalSave = false;
  bool quit = false;
  bool saved = false;
  bool saveRequested = false;
  bool testRequested = false;
  bool refreshRequested = false;
  int moduleIndex = 0;
  int doctorOffset = 0;
  bool doctorOnly = false;
  bool unicode = true;
  bool color = true;

  void addLog(const std::string& line);
};

// Focusable ids in order: the navigation items first, then the items of the current screen.
std::vector<std::string> focusIds(const Model& m);
std::string focusId(const Model& m);  // empty when there is no focusable item

// The provider preset of the model: 1 = OpenRouter, 2 = Custom, 3 = Local.
int providerOf(const Model& m);
std::string providerName(int provider);
std::string apiKeyStatus(const Model& m);  // "present" or "missing", never a value
std::string destinationHost(const Model& m);

// Fields shown for the selected module, as focus ids (module.field.*).
std::vector<std::string> moduleFieldIds(const Model& m);
std::string selectedModuleId(const Model& m);
std::string fieldLabel(const std::string& id);
std::string fieldValue(const Model& m, const std::string& id);

// The pure update: one key in, a new state (and effect flags) out. No I/O.
void applyKey(Model& m, const Key& key);

// Starts from a loaded configuration; fills the derived state. Doctor rows are set by the controller.
Model initialModel(openui::json cfg, std::string configDir, std::string platform, bool doctorOnly);

}  // namespace opensurface_cli::tui
