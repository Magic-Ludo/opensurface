// This binary as a client of the language: what its renderer and host handle (which is what the
// system prompt may teach), and the parts of config.json that pin/run/demo/live apply.
#pragma once

#include <string>

#include "library.hpp"
#include "live.hpp"
#include "prompt.hpp"

namespace opensurface_cli {

enum class PromptMode {
  Live,  // a conversation window: @ToAssistant comes back to the model
  Edit,  // a patch of a pinned widget, which later runs without a model
};

// Options of the system prompt for `library` as this binary runs it with `config`.
PromptOptions promptOptionsFor(const HostLibrary& library, const openui::json& config, PromptMode mode);
std::string systemPromptFor(const HostLibrary& library, const openui::json& config, PromptMode mode);

// config.json of the user's config directory (defaults when absent or unreadable).
openui::json userConfig();

// The host tools that `config` enables: system.*, clock.now, and calendar.next when configured.
openui::ToolFn toolsFor(const openui::json& config);

// Applies display.scale. --scale and OPENSURFACE_SCALE win over the configuration.
void applyConfiguredScale(const openui::json& config);
bool configuresLightTheme(const openui::json& config);

// LLM endpoint: the environment variables win over config.json (set by `opensurface setup`).
LiveConfig liveConfigFor(const openui::json& config);

}  // namespace opensurface_cli
