// setup — plain-text configuration wizard in 4 numbered steps (numbered choices, defaults in
// brackets, Enter keeps them, invalid values are explained and asked again, summary before the
// write). No graphical display; color only on a terminal (cli/term.*): works under cmd,
// PowerShell and bash.
// The API key is never asked for or shown: presence only.
#pragma once
#include <functional>
#include <istream>
#include <ostream>
#include <string>
#include <vector>

#include "../../host/modules.hpp"
#include "live.hpp"

namespace opensurface_cli {

struct SetupDeps {
  std::string configDir;  // empty => configDir() of pin.*
  opensurface::host::ModuleEnv env;  // toolCall injectable (tests); llmProbe below
  // Optional LLM connection probe, through the --live path in production.
  // It receives the candidate endpoint entered in setup (URL, model, headers), so the tested
  // destination is the displayed one. Empty => proposed but not runnable.
  std::function<bool(const LiveConfig& candidate, std::string& detail)> llmProbe;
  std::istream* in = nullptr;   // nullptr => std::cin
  std::ostream* out = nullptr;  // nullptr => std::cout (styled for the terminal; else plain ASCII)
};

// Flags: --yes and --non-interactive (keep the current values, no prompt),
// --test-connection (with one of them, runs the LLM probe).
int runSetup(const std::vector<std::string>& args, const SetupDeps& deps = {});

}  // namespace opensurface_cli
