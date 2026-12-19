#include "session.hpp"

#include <FL/Fl.H>

#include <cstdio>
#include <set>
#include <utility>
#include <vector>

namespace opensurface_cli {

LiveSession::LiveSession(openui_fltk::Surface& surface, openui::Stream& stream, Conversation& conversation)
    : surface_(surface), stream_(stream), conversation_(conversation) {
  surface_.hooks().hostEvent = [this](const openui::json& event) {
    if (event.value("type", "") != "continue_conversation") return;
    // Read now: the form state is the one at the time of the action (6.3). snapshot() while a reply
    // streams, so that the click does not end the stream.
    Secrets secrets;
    for (const auto& name : surface_.secretStates()) secrets.names.insert(name);
    const openui::json fields = formStateOf(busy_ ? stream_.snapshot() : stream_.end(), secrets);
    pending_ = actionMessage(event, fields, secrets);
  };
}

Conversation::Outcome LiveSession::ask(const std::string& userText) {
  // The program on screen before the current attempt, to put back if its transfer breaks.
  std::string before;
  std::vector<std::pair<std::string, openui::Value>> beforeState;
  bool partial = false;  // the screen shows what the current attempt has received

  Conversation::View view;
  view.begin = [&] {
    before = reply_;
    beforeState.clear();
    if (!before.empty()) {
      std::set<std::string> secret;
      for (const auto& name : surface_.secretStates()) secret.insert(name);
      for (const auto& [name, value] : stream_.end().state)
        if (!secret.count(name) && !secret.count("$" + name)) beforeState.emplace_back(name, value);
    }
    partial = true;
    surface_.reset();
    reply_.clear();
  };
  view.delta = [this](std::string_view delta) {
    reply_.append(delta);
    surface_.feed(delta);
    surface_.refresh(false);
    Fl::check();
  };
  view.end = [this] {
    // Surface::runAction appends the current state after the program text it was fed. After a code
    // fence or a marker section that state is not parsed, so hand the renderer the bare program.
    if (reply_.find("```") != std::string::npos || openui::stripMessageMarkers(reply_) != reply_) {
      const openui::Result done = stream_.end();
      surface_.reset();
      for (const auto& [name, value] : done.state) stream_.setState(name, value);
      surface_.feed(openui::prepareSource(reply_));
    }
    surface_.refresh(true);
    Fl::check();
  };
  view.repairing = [&partial](const std::vector<openui::json>& errors) {
    partial = false;  // the first answer is whole; the next attempt has received nothing yet
    std::fprintf(stderr, "opensurface live: the answer had errors (%s), asking for a correction\n",
                 errorSummary(errors).c_str());
  };
  busy_ = true;
  Conversation::Outcome outcome = conversation_.ask(userText, view);
  busy_ = false;
  if (partial && !outcome.err.empty()) {
    pending_.reset();  // an action of the broken program must not reach the model
    surface_.reset();
    reply_ = before;
    if (!before.empty()) {
      for (const auto& [name, value] : beforeState) stream_.setState(name, value);
      surface_.feed(openui::prepareSource(before));
      surface_.refresh(true);
    }
    Fl::check();
  }
  return outcome;
}

Conversation::Outcome LiveSession::runPending() {
  if (!pending_) return {};
  const std::string text = std::move(*pending_);
  pending_.reset();
  return ask(text);
}

}  // namespace opensurface_cli
