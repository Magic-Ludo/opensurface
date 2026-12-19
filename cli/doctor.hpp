// doctor / reset — diagnostic et reinitialisation des modules (host/modules.*).
// doctor: a table with one OK/WARN/FAIL row per module and a repair line under each
// failure; exit code 1 when one fails.
// reset: restores the configuration of the chosen modules; --widgets also deletes the
// .owidget files (list, then confirmation). Only touches the config directory
// (anti-traversal guard) and never the environment variables.
#pragma once
#include <functional>
#include <istream>
#include <ostream>
#include <string>
#include <vector>

#include "../../host/modules.hpp"

namespace opensurface_cli {

struct DoctorDeps {
  std::string configDir;  // empty => configDir() de pin.*
  opensurface::host::ModuleEnv env;  // toolCall/llmProbe injectables (tests)
  std::istream* in = nullptr;   // nullptr => std::cin
  std::ostream* out = nullptr;  // nullptr => std::cout (styled for the terminal; else plain ASCII)
};

int runDoctor(const std::vector<std::string>& args, const DoctorDeps& deps = {});
int runReset(const std::vector<std::string>& args, const DoctorDeps& deps = {});

}  // namespace opensurface_cli
