// config — secret-free configuration in the user config directory
// (config.json next to the pinned widgets). The API key NEVER appears there:
// it only lives in the OPENSURFACE_LLM_API_KEY environment variable.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "openui/core.hpp"

namespace opensurface_cli {

// Full default configuration (no secret field exists in this shape).
openui::json defaultConfigJson();
std::string configFilePath(const std::string& configDir);

// Loads configDir/config.json merged over the defaults. A missing file gives
// the defaults; an unreadable/invalid one sets `err` and also gives defaults.
// Unknown or secret-looking fields (cle, key, token, secret, password...) are
// dropped on load and never written back. A known field whose value is not usable (for example an
// idle timeout out of range) is replaced by its default and, when `warnings` is given, described in
// one English line there.
openui::json loadConfigJson(const std::string& configDir, std::string* err = nullptr,
                            std::vector<std::string>* warnings = nullptr);

// The LLM idle timeout: seconds without one received byte (an SSE comment counts) after which the
// request is abandoned. Stored as llm.idle_timeout_seconds (not a secret). Whole seconds, 1 to 600.
inline constexpr const char* kIdleTimeoutKey = "idle_timeout_seconds";
inline constexpr const char* kIdleTimeoutName = "llm.idle_timeout_seconds";
inline constexpr int kIdleTimeoutDefault = 30;
inline constexpr int kIdleTimeoutMin = 1;
inline constexpr int kIdleTimeoutMax = 600;
// Reads `text` as a decimal whole number of seconds in range (digits only: no sign, no fraction, no
// exponent, no unit). False otherwise.
bool parseIdleTimeout(std::string_view text, int& seconds);
// The one-line English rule shown with every rejection.
std::string idleTimeoutRule();
// The idle timeout of an (already loaded) configuration: the stored value, else the default.
int idleTimeoutOf(const openui::json& config);

// Atomic save (temporary file + rename) of the known fields only.
// Returns false with `err` set; the file written never contains a secret.
bool saveConfigJson(const std::string& configDir, const openui::json& cfg, std::string& err);

// True when a JSON field name looks like a secret carrier.
bool isSecretFieldName(const std::string& name);

}  // namespace opensurface_cli
