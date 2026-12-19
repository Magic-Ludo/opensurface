// openui-fltk: a native FLTK renderer for OpenUI Lang.
// The components live in components/, one file per group, behind a registry (components/component.hpp).
// Everything is interpreted at run time; no widget is compiled.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <FL/Fl_Group.H>

#include "components/bindings.hpp"
#include "openui/core.hpp"
#include "query.hpp"

namespace openui_fltk {

// What the host does with the effects of actions. Every hook has a safe default.
struct Hooks {
  // @CopyToClipboard(text). Default: the FLTK clipboard (Fl::copy, clipboard 1).
  std::function<void(const std::string& text)> copyToClipboard;
  // @OpenUrl(url) / {type:"open_url"}. Default: fl_open_uri (fork+exec of the system opener, no shell),
  // only for http, https and mailto URLs without whitespace or control characters.
  // Returns false when the URL was refused or could not be opened.
  std::function<bool(const std::string& url)> openUrl;
  // @ToAssistant(message, context?) and {type:"continue_conversation"}: the event as JSON
  // ({"type":"continue_conversation","humanFriendlyMessage":...,"params":{"context":...}}). Default: ignored.
  std::function<void(const openui::json& event)> hostEvent;
  // A component of the library that this renderer does not draw (spec 10, "host hook for unknown
  // components"). Called once per rendered instance, after the first final refresh that holds it, with
  // the component name and its props. The surface still shows a greyed frame with the children.
  std::function<void(const std::string& type, const openui::Value& component)> unknownComponent;
};

class Surface {
 public:
  // `host` is the group the UI is built into (usually a window). The surface adds a vertical scroll
  // view that fills the host and becomes the host's resizable child, so the layout follows the window.
  Surface(Fl_Group* host, openui::Stream& stream);
  ~Surface();

  // Re-evaluates the document and updates the widgets in place; only the subtrees whose component
  // type changed are rebuilt, so focus, cursor and scroll position survive. `final` ends the stream,
  // otherwise a streaming snapshot (a valid partial tree) is used. Interactions (typing, clicks)
  // refresh with the mode of the last refresh() call.
  void refresh(bool final = true);

  // Feeds program text to the stream and remembers it, so a later click can be executed by
  // openui::Session on the original program (sequential @Set, @Run, form validation). The text may be
  // a model reply with a ```openui block. Hosts that feed the Stream directly still render and click,
  // but a step that reads a named statement after @Set keeps its earlier value, and a Mutation or
  // Query keeps the arguments it had at click time; feed through here for full semantics.
  void feed(std::string_view chunk);

  // Destroys every widget and starts again from an empty stream (Stream::reset()): the document,
  // the state typed by the user and the scroll position are gone, the hooks are kept. The surface
  // can be fed again right away. Safe to call from a hook or a callback.
  void reset();

  // Programmatic access, used by the headless self-tests.
  bool setBoundValue(const std::string& stateName, double v);
  bool setBoundString(const std::string& stateName, const std::string& v);
  std::vector<std::string> visibleTexts() const;  // document order; Metric gives label then value
  int rebuilds() const { return rebuilds_; }      // refreshes that created or destroyed a widget

  // The nth (from 0) widget of a component type ("Input", "Select", "Button", "Slider"...), or nullptr.
  Fl_Widget* findWidget(const std::string& type, int index = 0) const;
  int contentHeight() const;   // height of the laid-out document (without margins)
  int viewportHeight() const;  // visible height of the scroll view
  // Geometry problems found in the laid-out tree (child outside its parent, overlapping siblings).
  std::vector<std::string> layoutProblems() const;

  Hooks& hooks() { return hooks_; }
  void relayout();  // recomputes heights and positions for the current size (called on resize)

  // Optional: lets components pick the defaults of the loaded library (the upstream Button is primary
  // when it has no variant, the test library's is not). The library must outlive the surface.
  // It is also the library the action Session runs on: without it, clicks cannot be delegated
  // to openui::Session and are reported once on stderr instead of being executed locally.
  // Host setup for a library loaded from its JSON spec (the CLI does exactly this):
  //   auto spec = openui::json::parse(text);
  //   openui::Library lib = openui::Library::fromJson(spec);
  //   openui_fltk::bindSignatureProps(lib, spec);  // $binding props, from components/bindings.hpp
  //   ...
  //   surface.useLibrary(lib);
  void useLibrary(const openui::Library& library);

  // The $variables that hold a password, or were filled from one, since the last reset(). They stay
  // listed after their field has left the screen: a host that reads the Stream's state itself (to
  // send it to a model, to save it) must leave them out.
  std::vector<std::string> secretStates() const;
  // State of the action Session after the last click ({} before any click), as {"$name": value}.
  openui::json sessionState() const;
  // The last blocked submission or action failure ("validation-failed ..."), empty when the
  // last action ran; also printed on stderr. A blocked submission is also shown on screen: each
  // failing field's message under its FormControl (or under the Form), until the user edits it.
  std::string lastActionError() const;
  // Errors recorded by the action Session (validation-failed, tool-not-found, runtime-error).
  const std::vector<openui::SessionError>& sessionErrors() const;

  // Queries (spec 6.1): by default the read-only host tools (host/host_tools.hpp) run at
  // mount (first final refresh) and then on each query's refresh interval (Fl::add_timeout).
  // setQueryTools injects a different registry (deterministic fakes in tests); intervals
  // come from setQueryRefreshInterval / QueryController::parseRefreshIntervals, with
  // per-tool defaults (clock.now 1s, system.* 2s) as fallback.
  void setQueryTools(openui::ToolFn tools);
  void setQueryRefreshInterval(const std::string& statementId, double seconds);
  bool runQueriesNow();  // one simulated refresh tick: force-refetch and update in place
  const std::vector<QueryError>& queryErrors() const;
  const std::vector<QueryCall>& queryCalls() const;

  // Internal.
  struct Node;
  void runAction(const openui::Value& action, const Node* source = nullptr);  // source: the clicked button
  void onValue(Node* n, openui::Value v);  // Slider and choice groups
  void onInput(Node* n);
  void onChoice(Node* n);

 private:
  struct Impl;
  bool syncSlot(std::unique_ptr<Node>& slot, Fl_Group* parent, int index, const openui::Value& v, Node* owner);
  void syncKids(Node& n, Fl_Group* group, const std::vector<const openui::Value*>& kids);
  void reportUnknown();
  bool changeState(const std::string& name, openui::Value v);
  void showFieldErrors();         // puts the current messages on the FormControl and Form widgets
  void onEdited(const Node& n);  // the user changed a field: its message goes away
  void scheduleQueryTimer(const openui::Result& r);
  void stopQueryTimer();

  Fl_Group* host_;
  openui::Stream& stream_;
  std::unique_ptr<Impl> impl_;
  std::unique_ptr<Node> root_;
  Hooks hooks_;
  int rebuilds_ = 0;
};

}  // namespace openui_fltk
