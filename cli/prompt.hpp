// System prompt generated from a LibrarySpec (OpenUI prompt.md sections 4 and 5).
//
// The prompt is a pure function of the LibrarySpec and the options: same inputs, byte-identical
// text. It teaches only what ClientFeatures says this client handles (prompt.md section 1); the
// caller decides those features (see cli/profile.*). No UI, no I/O.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "openui/core.hpp"

namespace opensurface_cli {

// A host tool and the kind of statement that can call it.
struct PromptTool {
  std::string name;
  std::string result;  // fields of the result, e.g. "{percent}"
  std::string arguments = "{}";
  bool mutation = false;
};

// What the client does with a program. The defaults are "everything the language offers", which is
// what the signature parity test uses; a real client narrows them.
struct ClientFeatures {
  // Components the renderer draws; empty = every component of the library.
  std::set<std::string> components;
  // Components whose $binding value is written back to the state; empty with `allBindings`.
  std::set<std::string> writableBindings;
  bool allBindings = true;
  // Props the client ignores: "prop" (in every component) or "Component.prop". They print as
  // `name?: null` to keep the positions, and are left out when nothing follows them.
  std::set<std::string> ignoredProps;
  // Replaces a library description that promises something the client does not do.
  std::map<std::string, std::string> descriptions;
  std::set<std::string> customFunctions;  // @functions the host implements
  std::set<std::string> customActions;    // @actions the host handles
  bool allCustom = true;                  // ignore the two sets above and keep all of them
  bool toAssistant = true;                // @ToAssistant reaches a model
  bool runAndMutations = true;            // @Run and Mutation
  bool mutations = true;                  // a tool can change something, so Mutation is worth teaching
  bool formRules = true;                  // validation rules are enforced
  bool fieldErrorsShown = true;           // a failed rule is explained next to its field
  bool unboundFieldsSent = true;          // a field without $binding is still sent and validated
  bool buttonDefaultAction = true;        // a Button without action sends its label
};

struct PromptOptions {
  bool toolCalls = false;  // teaches Query (and Mutation/@Run when the client has them)
  bool bindings = true;    // teaches $variables, @Set, @Reset, $binding<type>
  bool editMode = false;   // patch-only answers
  std::vector<PromptTool> tools;
  std::vector<std::string> examples;
  ClientFeatures client;
};

// "Name(a: T, b?: U)" derived from a JSON Schema object node, with every prop printed (no client
// filtering). `spec` is the whole LibrarySpec: $ref names are classified against it.
std::string componentSignature(const openui::json& spec, const std::string& name);

std::string buildSystemPrompt(const openui::json& spec, const PromptOptions& options);

}  // namespace opensurface_cli
