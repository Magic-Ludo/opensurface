// A live conversation shown in one Surface: each reply streams into it, and an action that
// continues the conversation (@ToAssistant) becomes the next user turn (prompt.md 6.3).
#pragma once

#include <memory>
#include <optional>
#include <string>

#include "conversation.hpp"
#include "openui_fltk.hpp"

namespace opensurface_cli {

class LiveSession {
 public:
  // Takes the surface's hostEvent hook. Every argument must outlive the session.
  LiveSession(openui_fltk::Surface& surface, openui::Stream& stream, Conversation& conversation);

  // One turn: streams the reply into the surface (the previous program is replaced when the first
  // fragment arrives, so a failed request leaves it on screen). A transfer that breaks after that
  // puts the last whole program back, with its typed values (never a password).
  Conversation::Outcome ask(const std::string& userText);

  // An action is waiting to be sent. Events arriving while a reply streams are kept (the last one).
  bool pending() const { return pending_.has_value(); }
  Conversation::Outcome runPending();

 private:
  openui_fltk::Surface& surface_;
  openui::Stream& stream_;
  Conversation& conversation_;
  std::optional<std::string> pending_;
  std::string reply_;  // the raw text of the answer on screen
  bool busy_ = false;
};

}  // namespace opensurface_cli
