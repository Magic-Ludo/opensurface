// The conversation with the model (OpenUI prompt.md section 6): history, one repair turn with the
// structured errors of a bad reply (6.2), and actions that continue the conversation (6.3).
// No UI and no network here: the transport and the view are callbacks.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "live.hpp"
#include "openui/core.hpp"
#include "prompt.hpp"

namespace opensurface_cli {

inline constexpr std::size_t kMaxReplyBytes = 128 * 1024;    // one reply
inline constexpr std::size_t kMaxHistoryBytes = 256 * 1024;  // earlier turns sent again
inline constexpr std::size_t kMaxReportedErrors = 20;

// One error in the shape of language.md 8.3 (source, code, statementId, component, path, message,
// hint; toolName for a tool). It carries names only, never a value of the program.
openui::json structuredError(const openui::json& spec, const PromptOptions& options, const std::string& code,
                             const std::string& statementId = {}, const std::string& component = {},
                             const std::string& path = {});

// Everything wrong with a reply that should be a complete program: core errors, unresolved names,
// a missing root, a cut-off program, tools and components this client does not have.
std::vector<openui::json> replyErrors(const openui::Library& lib, const openui::json& spec,
                                      const PromptOptions& options, const std::string& reply);

// Short "code (where)" list for the terminal.
std::string errorSummary(const std::vector<openui::json>& errors);

// What the model reads back of one of its replies: the last content section, without marker lines.
std::string modelText(std::string_view reply);

// What must not reach the model: the password fields of the program on screen.
struct Secrets {
  std::set<std::string> names;      // field names and $variables to leave out of the form state
  std::vector<std::string> values;  // texts typed in them, redacted wherever else they appear
};

// The $variables of a program as form state, without those bound to a password field, which are
// recorded in `secrets`.
openui::json formStateOf(const openui::Result& result, Secrets& secrets);

// The user turn of an action event (6.3, reference format):
//   <message>\ncontext and form values = ["User clicked: <message>", <formState>, <context>]
// The event's own formState is merged over `formState` (it only holds the Input and Select fields of
// a submitted form). Password fields are left out and their values replaced by "[redacted]".
std::string actionMessage(const openui::json& event, const openui::json& formState,
                          const Secrets& secrets = {});

class Conversation {
 public:
  using Transport = std::function<int(const std::vector<ChatMessage>& messages,
                                      const std::function<void(std::string_view)>& onDelta, std::string& err)>;
  using Check = std::function<std::vector<openui::json>(const std::string& reply)>;

  // Called around each attempt at a reply; every member is optional.
  struct View {
    std::function<void()> begin;  // before the first fragment of an attempt
    std::function<void(std::string_view)> delta;
    std::function<void()> end;  // after the last fragment of an attempt that began
    std::function<void(const std::vector<openui::json>&)> repairing;
  };

  struct Outcome {
    int code = 0;  // transport code of the first attempt (0 = a reply was received)
    std::string err;
    std::vector<openui::json> errors;  // left in the accepted reply
    int attempts = 0;
  };

  Conversation(std::string systemPrompt, Transport transport, Check check);

  // Sends `userText` as the next user turn. A reply with errors is sent back once with the error
  // list; the history keeps the user turn and the accepted reply only.
  Outcome ask(const std::string& userText, const View& view);

  const std::vector<ChatMessage>& history() const { return history_; }  // without the system prompt

 private:
  void trimHistory();

  std::string system_;
  Transport transport_;
  Check check_;
  std::vector<ChatMessage> history_;
};

}  // namespace opensurface_cli
