#include "openui_fltk.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

#include <FL/Fl.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Window.H>
#include <FL/filename.H>

#include "components/component.hpp"
#include "theme.hpp"

namespace openui_fltk {
using openui::Kind;
using openui::Value;

using components::Node;

namespace {

bool safeUrl(const std::string& u) {
  auto starts = [&](const char* p) {
    size_t n = std::strlen(p);
    if (u.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
      if (std::tolower(static_cast<unsigned char>(u[i])) != p[i]) return false;
    return true;
  };
  if (u.empty() || u.size() > 2048) return false;
  for (unsigned char c : u)
    if (c <= 0x20 || c == 0x7F) return false;
  return starts("http://") || starts("https://") || starts("mailto:");
}

class ScrollView : public Fl_Scroll {
 public:
  std::function<void()> onResize;
  ScrollView(int X, int Y, int W, int H) : Fl_Scroll(X, Y, W, H) {
    type(Fl_Scroll::VERTICAL);
    box(FL_FLAT_BOX);
  }
  void draw() override {
    color(theme().c.bg);
    Fl_Scroll::draw();
  }
  void resize(int X, int Y, int W, int H) override {
    Fl_Scroll::resize(X, Y, W, H);
    if (onResize) onResize();
  }
};

}  // namespace

// ───────────────────────────── Surface state ─────────────────────────────

struct Surface::Impl : components::Host {
  explicit Impl(Surface* s) : self(s) {}
  Surface* self;
  const openui::Library* lib = nullptr;
  ScrollView* scroll = nullptr;
  components::Panel* canvas = nullptr;
  std::unique_ptr<Fl_Widget_Tracker> tracker;
  const openui::Result* cur = nullptr;
  bool inRefresh = false, structChanged = false, lastFinal = true;
  std::set<std::string> warned;
  // Action delegation to openui::Session: the program text fed through Surface::feed, the
  // session built from it at click time, and the tool outcomes of the last executed action.
  std::unique_ptr<openui::Session> session;
  std::string programText;
  bool programFed = false, programClosed = false;
  openui::ToolFn sessionTools;  // empty: the default host tools
  struct ToolOutcome {
    std::string tool;
    openui::json args;
    bool ok = false;
    openui::json result;
  };
  std::vector<ToolOutcome> outcomes;
  std::string lastActionError;
  std::vector<openui::SessionError> noSessionErrors;
  // Validation messages on screen, by (form name, field name).
  std::map<std::pair<std::string, std::string>, std::string> fieldErrors;
  // $variables that hold a password: each action Session is told about them, even once the field is gone.
  std::set<std::string> secretVars;
  int themeListener = 0;
  int contentH = 0;
  std::unique_ptr<QueryController> queries;
  bool queryTimer = false;
  std::vector<QueryError> noErrors;
  std::vector<QueryCall> noCalls;
  const Value* stateOf(const std::string& name) const override {
    if (cur)
      for (const auto& kv : cur->state)
        if (kv.first == name) return &kv.second;
    return nullptr;
  }
  bool buildSession(const openui::Result& r);
  bool streaming() const override { return !lastFinal; }
  const openui::Library* library() const override { return lib; }
  void syncKids(Node& n, Fl_Group* group, const std::vector<const Value*>& kids) override {
    self->syncKids(n, group, kids);
  }
};

namespace {

// The form a node belongs to (itself included): null when it is at page level.
const std::string* formOf(const Node* n) {
  for (; n; n = n->parent)
    if (const std::string* name = n->comp->formName()) return name;
  return nullptr;
}

// Calls `visit(node, field)` for every form field of the rendered tree.
template <class Visit>
void forEachField(Node& n, const Visit& visit) {
  components::FieldState field;
  if (n.comp->field(n, field)) visit(n, field);
  for (auto& k : n.kids) forEachField(*k, visit);
}

// What the user reads under a field (rules of section 5.4).
std::string errorMessage(const openui::FieldError& e) {
  const std::string arg = e.argument.is_number() ? components::fmtNum(e.argument.get<double>()) : "";
  if (e.rule == "required") return "This field is required";
  if (e.rule == "email") return "Enter a valid email address";
  if (e.rule == "url") return "Enter a valid URL";
  if (e.rule == "numeric") return "Enter a number";
  if (e.rule == "minLength" && !arg.empty()) return "Use at least " + arg + " characters";
  if (e.rule == "maxLength" && !arg.empty()) return "Use at most " + arg + " characters";
  if (e.rule == "min" && !arg.empty()) return "Enter a value of at least " + arg;
  if (e.rule == "max" && !arg.empty()) return "Enter a value of at most " + arg;
  if (e.rule == "pattern") return "This format is not valid";
  return "This value is not valid";
}

void queryTimerCb(void* d) { static_cast<Surface*>(d)->runQueriesNow(); }
}  // namespace

Surface::Surface(Fl_Group* host, openui::Stream& stream)
    : host_(host), stream_(stream), impl_(std::make_unique<Impl>(this)) {
  impl_->queries = std::make_unique<QueryController>(defaultHostToolFn());
  hooks_.copyToClipboard = [](const std::string& t) { Fl::copy(t.c_str(), static_cast<int>(t.size()), 1); };
  hooks_.openUrl = [](const std::string& u) {
    if (!safeUrl(u)) return false;
    char msg[256] = "";
    return fl_open_uri(u.c_str(), msg, sizeof msg) != 0;  // fork + exec of the system opener: no shell
  };
  installTheme();  // box types and FLTK's global colours (dark unless the host chose another theme)
  // Children of a window live in window coordinates.
  const bool win = host->as_window() != nullptr;
  const int ox = win ? 0 : host->x(), oy = win ? 0 : host->y();
  Fl_Group* saved = Fl_Group::current();
  Fl_Group::current(nullptr);
  impl_->scroll = new ScrollView(ox, oy, host->w(), host->h());
  impl_->scroll->end();
  impl_->canvas = new components::Panel();
  impl_->scroll->add(impl_->canvas);
  impl_->canvas->resize(ox, oy, host->w(), host->h());
  impl_->scroll->onResize = [this] { relayout(); };
  host->add(impl_->scroll);
  host->resizable(impl_->scroll);
  Fl_Group::current(saved);
  impl_->tracker = std::make_unique<Fl_Widget_Tracker>(impl_->scroll);
  // Metrics and fonts may change with the theme: measure again (colours are read when drawing).
  impl_->themeListener = addThemeListener([this] { relayout(); });
}

Surface::~Surface() {
  stopQueryTimer();
  removeThemeListener(impl_->themeListener);
  if (impl_->tracker && !impl_->tracker->deleted()) {
    impl_->scroll->onResize = nullptr;
    host_->remove(impl_->scroll);
    Fl::delete_widget(impl_->scroll);  // its callbacks point into nodes that die with the surface
  }
}

void Surface::useLibrary(const openui::Library& library) { impl_->lib = &library; }

void Surface::reset() {
  stopQueryTimer();
  if (impl_->queries) impl_->queries->reset();
  if (root_) {
    impl_->canvas->remove(root_->w);
    Fl::delete_widget(root_->w);  // deferred: safe even from a callback of one of these widgets
    root_.reset();
  }
  stream_.reset();  // empty stream, and the values the user typed are forgotten
  impl_->cur = nullptr;
  impl_->session.reset();
  impl_->programText.clear();
  impl_->programFed = false;
  impl_->programClosed = false;
  impl_->outcomes.clear();
  impl_->lastActionError.clear();
  impl_->fieldErrors.clear();
  impl_->secretVars.clear();
  impl_->warned.clear();
  impl_->lastFinal = true;
  impl_->structChanged = false;
  impl_->contentH = 0;
  rebuilds_ = 0;
  impl_->scroll->scroll_to(0, 0);
  relayout();  // nothing to measure: only the canvas is resized to the viewport
  impl_->scroll->redraw();
}

// ───────────────────────────── Synchronisation ─────────────────────────────

bool Surface::syncSlot(std::unique_ptr<Node>& slot, Fl_Group* parent, int index, const Value& v, Node* owner) {
  if (slot && slot->type == v.s) {
    slot->comp->update(*slot, v, *impl_);
    return false;
  }
  if (slot) {
    parent->remove(slot->w);
    Fl::delete_widget(slot->w);  // deferred: the widget may be the one whose callback is running
    slot.reset();
  }
  auto n = std::make_unique<Node>();
  n->type = v.s;
  n->comp = components::registry().make(v.s);
  n->owner = this;
  n->parent = owner;
  Fl_Group* saved = Fl_Group::current();
  Fl_Group::current(nullptr);
  n->w = n->comp->create(*n);
  Fl_Group::current(saved);
  parent->insert(*n->w, std::min(index, parent->children()));
  slot = std::move(n);
  impl_->structChanged = true;
  slot->comp->update(*slot, v, *impl_);
  return true;
}

void Surface::syncKids(Node& n, Fl_Group* group, const std::vector<const Value*>& kids) {
  for (size_t i = 0; i < kids.size(); ++i) {
    if (i >= n.kids.size()) n.kids.emplace_back();
    syncSlot(n.kids[i], group, static_cast<int>(i), *kids[i], &n);
  }
  while (n.kids.size() > kids.size()) {
    group->remove(n.kids.back()->w);
    Fl::delete_widget(n.kids.back()->w);
    n.kids.pop_back();
    impl_->structChanged = true;
  }
}

void Surface::feed(std::string_view chunk) {
  if (impl_->programClosed) {  // a feed after a final refresh opens a new stream (core L4.8)
    impl_->programText.clear();
    impl_->programClosed = false;
    impl_->fieldErrors.clear();
  }
  impl_->programText.append(chunk);
  impl_->programFed = true;
  stream_.feed(chunk);
}

void Surface::setQueryTools(openui::ToolFn tools) {
  if (!impl_->queries) impl_->queries = std::make_unique<QueryController>();
  impl_->sessionTools = tools;  // the action Session runs mutations and queries on the same tools
  impl_->queries->setTools(std::move(tools));
}
void Surface::setQueryRefreshInterval(const std::string& statementId, double seconds) {
  if (impl_->queries) impl_->queries->setRefreshInterval(statementId, seconds);
}
const std::vector<QueryError>& Surface::queryErrors() const {
  return impl_->queries ? impl_->queries->errors() : impl_->noErrors;
}
const std::vector<QueryCall>& Surface::queryCalls() const {
  return impl_->queries ? impl_->queries->calls() : impl_->noCalls;
}
void Surface::stopQueryTimer() {
  if (impl_->queryTimer) {
    Fl::remove_timeout(queryTimerCb, this);
    impl_->queryTimer = false;
  }
}
void Surface::scheduleQueryTimer(const openui::Result& r) {
  stopQueryTimer();
  if (!impl_->queries) return;
  double s = impl_->queries->nextRefreshSeconds(r);
  if (s > 0) {
    impl_->queryTimer = true;
    Fl::add_timeout(s, queryTimerCb, this);
  }
}
bool Surface::runQueriesNow() {
  if (!impl_->queries || !impl_->queries->hasTools()) return false;
  openui::Result r = stream_.end();
  bool applied = impl_->queries->executePending(r, stream_, true);
  refresh(impl_->lastFinal);  // in place: focus, cursor and widgets survive; also reschedules
  return applied;
}

void Surface::refresh(bool final) {
  impl_->lastFinal = final;
  openui::Result r = final ? stream_.end() : stream_.snapshot();
  if (final && impl_->queries && impl_->queries->hasTools()) {
    for (int pass = 0; pass < 8; ++pass) {
      if (!impl_->queries->executePending(r, stream_)) break;
      r = stream_.end();
    }
  }
  if (!r.hasRoot || r.root.kind != Kind::Comp) {
    if (final) {
      scheduleQueryTimer(r);
      impl_->programClosed = true;
    }
    return;  // nothing to show yet: keep what is displayed
  }
  impl_->cur = &r;
  impl_->structChanged = false;
  impl_->inRefresh = true;
  syncSlot(root_, impl_->canvas, 0, r.root, nullptr);
  impl_->inRefresh = false;
  impl_->cur = nullptr;
  if (impl_->structChanged) ++rebuilds_;
  if (root_) forEachField(*root_, [&](Node&, const components::FieldState& f) {
    if (f.secret && !f.binding.empty()) impl_->secretVars.insert(f.binding);
  });
  showFieldErrors();
  relayout();
  if (final) {
    scheduleQueryTimer(r);
    impl_->programClosed = true;
    reportUnknown();  // last: a hook may call back into the surface
  }
}

// Tells the host about the components drawn as unknown frames, once each.
void Surface::reportUnknown() {
  if (!root_) return;
  std::vector<std::pair<std::string, Value>> found;
  std::vector<Node*> todo{root_.get()};
  while (!todo.empty()) {
    Node* n = todo.back();
    todo.pop_back();
    if (const Value* v = n->comp->takeHostNotice()) found.emplace_back(n->type, *v);
    for (auto it = n->kids.rbegin(); it != n->kids.rend(); ++it) todo.push_back(it->get());
  }
  for (const auto& [type, value] : found)  // copies: the tree may change under a hook
    if (hooks_.unknownComponent) hooks_.unknownComponent(type, value);
}

// ───────────────────────────── Layout ─────────────────────────────

void Surface::relayout() {
  if (!impl_->scroll) return;
  if (!root_) {  // empty document: the canvas just follows the viewport
    impl_->canvas->resize(impl_->canvas->x(), impl_->canvas->y(), impl_->scroll->w(), impl_->scroll->h());
    return;
  }
  Fl_Scroll* sc = impl_->scroll;
  const int sbw = Fl::scrollbar_size() > 0 ? Fl::scrollbar_size() : 16;
  // The width of the vertical scrollbar is always taken from the content, whether the bar shows or
  // not: the content width must not depend on the content height, or the whole page would reflow
  // by the width of the bar the moment a streaming document outgrows the window.
  const int W = std::max(sc->w() - sbw, 2 * theme().margin + 1);
  const int h = components::measureNode(*root_, W - 2 * theme().margin);
  impl_->contentH = h;
  const int canvasH = std::max(h + 2 * theme().margin, sc->h());
  impl_->canvas->resize(impl_->canvas->x(), impl_->canvas->y(), W, canvasH);
  const int maxY = canvasH - sc->h();
  if (sc->yposition() > maxY) sc->scroll_to(sc->xposition(), std::max(maxY, 0));
  components::placeNode(*root_, impl_->canvas->x() + theme().margin, impl_->canvas->y() + theme().margin);
  sc->redraw();
}

int Surface::contentHeight() const { return impl_->contentH; }
int Surface::viewportHeight() const { return impl_->scroll ? impl_->scroll->h() : 0; }

// ───────────────────────────── Interaction ─────────────────────────────

bool Surface::changeState(const std::string& name, Value v) {
  stream_.setState(name, std::move(v));
  return true;
}

void Surface::onValue(Node* n, Value v) {
  if (impl_->inRefresh) return;
  onEdited(*n);
  if (n->binding.empty()) return;
  changeState(n->binding, std::move(v));
  refresh(impl_->lastFinal);
}

void Surface::showFieldErrors() {
  if (!root_) return;
  std::vector<Node*> todo{root_.get()};
  while (!todo.empty()) {  // clear every message first: fields and wrappers may have changed
    Node* n = todo.back();
    todo.pop_back();
    n->comp->setError(*n, "");
    for (auto& k : n->kids) todo.push_back(k.get());
  }
  if (impl_->fieldErrors.empty()) return;
  std::map<Node*, std::string> underForm;
  forEachField(*root_, [&](Node& n, const components::FieldState& f) {
    const std::string* form = formOf(&n);
    if (!form) return;
    auto it = impl_->fieldErrors.find({*form, f.name});
    if (it == impl_->fieldErrors.end()) return;
    if (n.parent && n.parent->type == "FormControl") {
      n.parent->comp->setError(*n.parent, it->second);
      return;
    }
    Node* owner = n.parent;
    while (owner && !owner->comp->formName()) owner = owner->parent;
    if (!owner) return;
    std::string& text = underForm[owner];
    text += (text.empty() ? "" : "\n") + f.name + ": " + it->second;
  });
  for (auto& [form, text] : underForm) form->comp->setError(*form, text);
}

void Surface::onEdited(const Node& n) {
  components::FieldState f;
  const std::string* form = formOf(&n);
  if (!form || !n.comp->field(n, f) || !impl_->fieldErrors.erase({*form, f.name})) return;
  showFieldErrors();
  relayout();
}

void Surface::onInput(Node* n) {
  if (impl_->inRefresh) return;
  onEdited(*n);
  if (n->binding.empty()) return;
  changeState(n->binding, Value::str(static_cast<Fl_Input*>(n->w)->value()));
  refresh(impl_->lastFinal);
}

void Surface::onChoice(Node* n) {
  if (impl_->inRefresh) return;
  onEdited(*n);
  if (n->binding.empty()) return;
  int i = static_cast<Fl_Choice*>(n->w)->value();
  if (i < 0 || i >= static_cast<int>(n->items.size())) return;
  changeState(n->binding, Value::str(n->items[i].first));
  refresh(impl_->lastFinal);
}

bool Surface::setBoundValue(const std::string& stateName, double v) {
  changeState(stateName, Value::number(v));
  refresh(impl_->lastFinal);
  return true;
}

bool Surface::setBoundString(const std::string& stateName, const std::string& v) {
  changeState(stateName, Value::str(v));
  refresh(impl_->lastFinal);
  return true;
}

// ───────────────────────────── Actions: everything runs in openui::Session ─────────────────────────────

namespace {

// A program that evaluates to the current tree, for hosts that fed the Stream directly:
// state defaults as literal statements, queries and mutations by their current spec, root serialized.
std::string synthesizeProgram(const openui::Library& lib, const openui::Result& r) {
  std::string text;
  for (const auto& kv : r.defaults) text += kv.first + " = " + openui::serialize(lib, kv.second) + "\n";
  for (const auto& q : r.queries)
    text += q.id + " = Query(" + openui::json(q.tool).dump() + ", " + openui::serialize(lib, q.args) + ", {})\n";
  for (const auto& m : r.mutations)
    text += m.id + " = Mutation(" + openui::json(m.tool).dump() + ", " + openui::serialize(lib, m.args) + ")\n";
  if (r.hasRoot) text += "root = " + openui::serialize(lib, r.root) + "\n";
  return text;
}

}  // namespace

// Builds (or rebuilds) the action Session on the current program, so that Session::executeAction
// re-evaluates each step against the state left by the previous one. The caller then hands it what
// the user changed.
bool Surface::Impl::buildSession(const openui::Result& r) {
  if (!lib) return false;
  // A reply may hold the program in a ```openui block: the Session gets the program itself.
  const std::string text = programFed ? openui::prepareSource(programText) : synthesizeProgram(*lib, r);
  openui::ToolFn base = sessionTools ? sessionTools : defaultHostToolFn();
  Impl* impl = this;
  openui::ToolFn wrapped = [impl, base](const std::string& tool, const openui::json& args, openui::json& result) {
    bool ok = base && base(tool, args, result);
    impl->outcomes.push_back({tool, args, ok, ok ? result : openui::json()});
    return ok;
  };
  session = std::make_unique<openui::Session>(*lib, std::move(wrapped));
  for (const auto& name : secretVars) session->markSecret(name);
  session->load(text);
  session->setState(r.state);  // the user's state, without rewriting the declared defaults (@Reset)
  outcomes.clear();  // only the calls of the action itself count for the sync below
  return true;
}

void Surface::runAction(const Value& action, const Node* source) {
  auto warn = [&](const std::string& what) {
    if (impl_->warned.insert(what).second) std::fprintf(stderr, "[openui-fltk] %s is not handled\n", what.c_str());
  };
  impl_->lastActionError.clear();
  // Read now: `source` dies if the surface is rebuilt or reset.
  const std::string* sourceForm = formOf(source);
  openui::ActionContext context;
  context.inForm = sourceForm != nullptr;
  if (sourceForm) context.formName = *sourceForm;
  openui::Result r = impl_->lastFinal ? stream_.end() : stream_.snapshot();

  // A plain ActionExpression object becomes the equivalent action value for Session;
  // Session then emits the open_url / continue_conversation event as usual.
  Value translated;
  const Value* effective = &action;
  if (action.kind == Kind::Obj) {
    std::string type = components::propText(action, "type");
    openui::ActionStep step;
    if (type == "open_url") {
      step.name = "OpenUrl";
      step.args.push_back(Value::str(components::propText(action, "url")));
    } else if (type == "continue_conversation") {
      step.name = "ToAssistant";
      step.args.push_back(Value::str(""));
      if (const Value* c = components::prop(action, "context")) step.args.push_back(*c);
    } else {
      warn("action '" + type + "'");
      return;
    }
    translated.kind = Kind::Action;
    translated.steps = std::make_shared<std::vector<openui::ActionStep>>();
    translated.steps->push_back(std::move(step));
    effective = &translated;
  }
  if (effective->kind != Kind::Action && effective->kind != Kind::Arr && effective->kind != Kind::Comp) return;
  if (!impl_->buildSession(r)) {
    warn("actions need Surface::useLibrary (see openui_fltk.hpp)");
    return;
  }

  // Fields without a $binding live in their widgets only: the Session must be told.
  if (root_)
    forEachField(*root_, [&](Node& n, const components::FieldState& f) {
      if (!f.edited) return;
      const std::string* form = formOf(&n);
      impl_->session->setField(form ? *form : "", f.name, f.value, f.type);
    });
  impl_->outcomes.clear();
  const size_t errorsBefore = impl_->session->errors().size();
  const std::vector<openui::HostEvent> emitted = impl_->session->executeAction(*effective, context);
  for (const auto& name : impl_->session->secrets()) impl_->secretVars.insert(name);

  auto forgetFieldErrors = [&](const std::string& form) {
    for (auto it = impl_->fieldErrors.begin(); it != impl_->fieldErrors.end();)
      it = it->first.first == form ? impl_->fieldErrors.erase(it) : std::next(it);
  };
  if (context.inForm && !emitted.empty()) forgetFieldErrors(context.formName);  // the form went out

  // A blocked submission (or a failed step) is shown, never silently dropped.
  for (size_t i = errorsBefore; i < impl_->session->errors().size(); ++i) {
    const auto& e = impl_->session->errors()[i];
    impl_->lastActionError = e.code + (context.inForm ? ": form '" + context.formName + "' was not submitted" : "");
    std::fprintf(stderr, "[openui-fltk] %s\n", impl_->lastActionError.c_str());
    if (e.code != "validation-failed") continue;
    forgetFieldErrors(e.formName);
    for (const auto& f : e.fields) impl_->fieldErrors[{e.formName, f.name}] = errorMessage(f);
  }

  // The only renderer-owned effects: clipboard and URL opening, from Session events.
  for (const auto& ev : emitted) {
    if (ev.type == "open_url") {
      std::string url = ev.params.value("url", "");
      if (hooks_.openUrl && !hooks_.openUrl(url)) std::fprintf(stderr, "[openui-fltk] URL refused or not opened\n");
    } else if (ev.type == "CopyToClipboard") {
      std::string text = ev.params.value("text", "");
      if (hooks_.copyToClipboard) hooks_.copyToClipboard(text);
    } else if (hooks_.hostEvent) {
      hooks_.hostEvent(ev.toJson());
    }
  }

  // The state the Session ended in becomes the surface state; mutation and query results
  // the action fetched are resolved for the renderer as well.
  if (!impl_->session) return;  // a hook called reset()
  const openui::json state = impl_->session->state();
  for (auto it = state.begin(); it != state.end(); ++it) {
    bool differs = true;
    for (const auto& kv : r.state)
      if (kv.first == it.key()) differs = openui::toJson(kv.second) != it.value();
    if (differs) changeState(it.key(), openui::fromJson(it.value()));
  }
  auto applyOutcome = [&](const openui::ToolCallSpec& spec, bool mutation) {
    for (const auto& o : impl_->outcomes) {
      openui::json args = openui::toJson(spec.args);
      if (!args.is_object()) args = openui::json::object();
      if (o.tool != spec.tool || o.args != args) continue;
      if (mutation) {
        Value state = Value::object();
        state.set("status", Value::str(o.ok ? "success" : "error"));
        state.set("data", o.ok ? openui::fromJson(o.result) : Value::null());
        Value err = Value::null();
        if (!o.ok) {
          err = Value::object();
          err.set("code", Value::str("tool-not-found"));
          err.set("message", Value::str("Tool \"" + spec.tool + "\" was not found"));
        }
        state.set("error", std::move(err));
        stream_.setResolved(spec.id, std::move(state));
      } else if (o.ok) {
        stream_.setResolved(spec.id, openui::fromJson(o.result));
      }
    }
  };
  for (const auto& m : r.mutations) applyOutcome(m, true);
  for (const auto& q : r.queries) applyOutcome(q, false);
  refresh(impl_->lastFinal);
}

std::vector<std::string> Surface::secretStates() const { return {impl_->secretVars.begin(), impl_->secretVars.end()}; }

openui::json Surface::sessionState() const {
  return impl_->session ? impl_->session->state() : openui::json::object();
}
std::string Surface::lastActionError() const { return impl_->lastActionError; }
const std::vector<openui::SessionError>& Surface::sessionErrors() const {
  return impl_->session ? impl_->session->errors() : impl_->noSessionErrors;
}

// ───────────────────────────── Inspection ─────────────────────────────

std::vector<std::string> Surface::visibleTexts() const {
  std::vector<std::string> out;
  if (root_) components::collectTexts(*root_, out);
  return out;
}

static Fl_Widget* findIn(const Surface::Node& n, const std::string& type, int& index) {
  if (n.type == type && index-- == 0) return n.w;
  for (const auto& k : n.kids)
    if (Fl_Widget* f = findIn(*k, type, index)) return f;
  return nullptr;
}
Fl_Widget* Surface::findWidget(const std::string& type, int index) const {
  return root_ ? findIn(*root_, type, index) : nullptr;
}

static void checkNode(const Surface::Node& n, std::vector<std::string>& out, const Fl_Widget* parent) {
  auto in = [](const Fl_Widget* a, const Fl_Widget* p) {
    return a->x() >= p->x() && a->y() >= p->y() && a->x() + a->w() <= p->x() + p->w() && a->y() + a->h() <= p->y() + p->h();
  };
  if (parent && !in(n.w, parent)) out.push_back(n.type + " goes outside its parent");
  // A container without children (yet, while streaming) or an empty Table legitimately has no height.
  if (n.w->w() <= 0 || (n.w->h() <= 0 && !n.comp->mayBeFlat())) out.push_back(n.type + " has an empty size");
  if (!n.comp->showsKids()) return;
  for (size_t i = 0; i < n.kids.size(); ++i)
    for (size_t j = i + 1; j < n.kids.size(); ++j) {
      const Fl_Widget *a = n.kids[i]->w, *b = n.kids[j]->w;
      if (!a->visible() || !b->visible()) continue;
      if (a->x() < b->x() + b->w() && b->x() < a->x() + a->w() && a->y() < b->y() + b->h() && b->y() < a->y() + a->h())
        out.push_back(n.kids[i]->type + " overlaps " + n.kids[j]->type + " in " + n.type);
    }
  for (const auto& k : n.kids)
    if (k->w->visible()) checkNode(*k, out, n.w);
}
std::vector<std::string> Surface::layoutProblems() const {
  std::vector<std::string> out;
  if (root_) checkNode(*root_, out, impl_->canvas);
  return out;
}

}  // namespace openui_fltk
