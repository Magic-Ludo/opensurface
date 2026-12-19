// openui-core — OpenUI Lang parser, streaming parser, evaluator and validator.
// Independent C++20 implementation written from the OpenUI Lang specification
// (spec 1.1, fixtures 1.0). No UI, no network, no globals.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

namespace openui {

using json = nlohmann::ordered_json;

// ───────────────────────────── Values ─────────────────────────────

enum class Kind { Null, Bool, Num, Str, Arr, Obj, Comp, Action, Binding };

struct Value;
struct ActionStep;
struct ActionSource;  // opaque: the expression an action step was written as

struct Value {
  Kind kind = Kind::Null;
  bool b = false;
  double n = 0;
  std::string s;  // Str text, Comp type name, Binding state name
  std::shared_ptr<std::vector<Value>> arr;                          // Arr
  std::shared_ptr<std::vector<std::pair<std::string, Value>>> obj;  // Obj / Comp props
  std::shared_ptr<std::vector<ActionStep>> steps;                   // Action
  bool unresolved = false;  // null produced by an unresolved reference
  bool omit = false;        // dropped by validation: left out of arrays
  std::string origin;       // Comp only: name of the statement that produced it (empty for inline calls)
  // Comp only: where in the program this instance comes from (references, argument positions, @Each
  // iteration). The same source gives the same value on every build, so it identifies one instance even
  // when two instances read the same. Never serialized.
  std::string site;

  static Value null() { return {}; }
  static Value boolean(bool v) { Value r; r.kind = Kind::Bool; r.b = v; return r; }
  static Value number(double v) { Value r; r.kind = Kind::Num; r.n = v; return r; }
  static Value str(std::string v) { Value r; r.kind = Kind::Str; r.s = std::move(v); return r; }
  static Value array() { Value r; r.kind = Kind::Arr; r.arr = std::make_shared<std::vector<Value>>(); return r; }
  static Value object() {
    Value r; r.kind = Kind::Obj;
    r.obj = std::make_shared<std::vector<std::pair<std::string, Value>>>(); return r;
  }
  bool isNull() const { return kind == Kind::Null; }
  const Value* get(const std::string& key) const;  // Obj / Comp field lookup
  void set(const std::string& key, Value v);       // Obj / Comp field set (later wins)
};

struct ActionStep {
  std::string name;         // Set, Reset, Run, ToAssistant, OpenUrl or a custom action
  std::vector<Value> args;  // evaluated arguments
  // Lets Stream::reevaluate read the arguments again. Null for steps built by a host.
  std::shared_ptr<const ActionSource> source;
};

// ───────────────────────────── Library ─────────────────────────────

struct PropSpec {
  std::string name;
  json schema;
  bool required = false;
  bool bindable = false;  // prints as $binding<type>; the schema has no marker, the host sets it
};

struct ComponentSpec {
  std::string name;
  std::vector<PropSpec> props;  // positional order = key order of "properties"
};

struct FuncSpec {
  std::string name;
  std::vector<PropSpec> params;
  json returns;
};

using NativeFn = std::function<Value(const std::vector<Value>&)>;

struct Library {
  std::string root;
  json defs;
  std::map<std::string, ComponentSpec> components;
  std::map<std::string, FuncSpec> functions;  // custom @functions
  std::map<std::string, FuncSpec> actions;    // custom @actions
  std::map<std::string, NativeFn> impls;      // implementations of custom functions

  static Library fromJson(const json& spec);
  void setBindable(const std::string& component, const std::string& prop);
};

// ───────────────────────────── Results ─────────────────────────────

struct Error {
  std::string code;
  std::string statementId;
  std::string component;
  std::string path;
  bool warning = false;
};

// A query or mutation statement as it reads with the state at the time of the build.
struct ToolCallSpec {
  std::string id;    // statement name
  std::string tool;  // tool name (empty when the tool expression is not a string)
  Value args;        // evaluated argument object (Null when absent)
  double refreshSeconds = 0;  // Query only: 4th argument (6.1), 0 when absent or not a number
};

struct Result {
  Value root;  // Kind::Null when nothing renders
  bool hasRoot = false;
  std::vector<Error> errors;
  std::vector<std::string> unresolved;
  std::vector<std::string> orphans;
  bool incomplete = false;
  std::vector<std::pair<std::string, Value>> state;
  std::vector<std::string> statements;  // names of the statements, in order
  std::vector<std::pair<std::string, Value>> defaults;  // declared defaults, even for states the user changed
  std::vector<ToolCallSpec> queries;    // query statements, args evaluated with the current state
  std::vector<ToolCallSpec> mutations;  // mutation statements, args evaluated with the current state
};

// Canonical JSON used by the conformance fixtures (language.md, Appendix B).
json toCanonical(const Result& r, bool withErrorObjects = true);
json toJson(const Value& v);
Value fromJson(const json& j);

// ───────────────────────────── Resource limits (docs/limits.md) ─────────────────────────────
// Hard bounds that keep generated text from crashing or exhausting the host
// (language.md section 10). Exceeding a bound degrades to an error value,
// never to a crash, a stack overflow or unbounded allocation driven by the
// evaluated program shape.
inline constexpr std::size_t kMaxParseDepth = 256;   // nested brackets / calls / expressions in the parser
inline constexpr std::size_t kMaxRefChain = 256;     // statements resolved through one reference chain
inline constexpr std::size_t kMaxEvalNodes = 100000; // expression nodes evaluated in one build
inline constexpr std::size_t kMaxArgs = 1024;        // arguments or entries kept for one call, list or object

// ───────────────────────────── Serialization (section 9.2) ─────────────────────────────
// Serializes an evaluated value (usually a rendered component tree) back to
// OpenUI Lang source. Component props are written positionally in library
// order, with `null` filling a skipped middle prop. Parsing the result as
// `root = <text>` yields the same tree. Actions print as `@Name(...)` or
// `Action([...])`, bindings as `$name`, strings as JSON-escaped literals.
std::string serialize(const Library& lib, const Value& v);

// ───────────────────────────── Message markers (prompt.md section 7) ─────────────────────────────
// A model reply may be split into sections by marker lines of the form
// `]]>openui:<section> key="value" ...`. Only the last `content` section is
// rendered; `context` (and any other section) is never rendered. A marker
// line with no section name (the legacy form, e.g. carrying a
// `libraryVersion` attribute) counts as `content`.
struct MessageSection {
  std::string name;  // empty for the legacy unnamed form
  std::map<std::string, std::string> attributes;
  std::string body;  // section text without the marker line itself
};
// Splits a reply into its marker sections. Text before the first marker is
// returned as one section with an empty name when no marker is present at
// all; when markers are present that preamble is dropped by prepareSource.
// A trailing partial marker line (a prefix of a marker, cut mid-stream) is held back.
std::vector<MessageSection> parseMessageSections(std::string_view raw);
// Writes one marker section (section 7.4).
std::string writeMessageSection(const std::string& name, std::string_view body,
                                const std::map<std::string, std::string>& attributes = {});
// Removes every marker line, keeping the section bodies (section 7.5: markers
// are stripped before the text is sent back to the model).
std::string stripMessageMarkers(std::string_view raw);

// ───────────────────────────── Streaming ─────────────────────────────

class Stream {
 public:
  explicit Stream(const Library& lib);
  ~Stream();
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;

  void feed(std::string_view chunk);  // accepts any chunking, including mid-token and mid-UTF-8
  Result snapshot();                   // valid render of what has arrived so far
  Result end();                        // the host ends the stream: finalizes the pending tail
  void reset();                        // a new stream (chunks after end() start a new one)
  void setState(const std::string& name, Value v);  // user-driven state change (survives re-evaluation)
  void clearState(const std::string& name);         // forget a user change: the declared default applies again
  // What a query or mutation statement resolves to from now on (6.1, 6.2). The host owns the fetch.
  void setResolved(const std::string& name, Value v);
  // Evaluates the source of an action step again with the current state, the @Each item it was built with
  // and, for this evaluation only, the state values in `overrides`. Returns false and leaves the step as it
  // is when it has no source or its source reads a name this program does not define.
  bool reevaluate(ActionStep& step, const std::map<std::string, Value>& overrides = {});

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Batch parse = one chunk + end of stream.
Result parse(const Library& lib, std::string_view text);

// Source preparation (fences, comments, trimming) — exposed for tests.
std::string prepareSource(std::string_view raw);

// ───────────────────────────── Incremental editing (section 7) ─────────────────────────────

// Merges a model reply into the current program by statement name and returns the merged program text.
// Replaces by name, appends new names, `name = null` deletes, then removes the value statements `root`
// cannot reach (unless there is no `root` statement). Prose around a fenced patch is ignored.
std::string mergePatch(std::string_view current, std::string_view patch);

// ───────────────────────────── Validation rules (section 5.4) ─────────────────────────────

struct Validation {
  bool valid = true;
  std::string failedRule;  // the first failing rule, in the order of section 5.4; empty when valid
};
// `rules` is the rules object ({ required, email, url, numeric, minLength, maxLength, min, max, pattern }).
Validation validateField(const json& rules, const json& value);

// ───────────────────────────── Interaction session (sections 5.2, 5.3, 6) ─────────────────────────────

// One event sent to the host, in the shape of section 6.3.
struct HostEvent {
  std::string type;  // continue_conversation, open_url, or a custom action name
  std::string humanFriendlyMessage;
  json params = json::object();
  bool hasFormName = false;
  std::string formName;
  json formState = json::object();
  json toJson() const;
};

struct ToolCall {
  std::string tool;
  json args;
};

// One field that failed its rules when a form was submitted (section 5.4).
struct FieldError {
  std::string name;  // the field's `name`
  std::string rule;  // the first failing rule: required, email, url, numeric, minLength, ...
  json argument;     // the value of that rule in `rules`, e.g. 3 for minLength
};

struct SessionError {
  std::string code;  // tool-not-found, runtime-error or validation-failed
  std::string statementId;
  std::string tool;
  std::string formName = {};             // validation-failed: the blocked form
  std::vector<FieldError> fields = {};   // validation-failed: every failing field, in document order
};

// Form context for executing an action outside a named button statement.
// `formName` empty means page level. `fields` optionally supplies the current
// field values of that form as { fieldName: { "value": ..., "componentType": ... } };
// when empty, the fields are read from the mounted tree and the typed fields.
struct ActionContext {
  bool inForm = false;
  std::string formName;
  json fields = json::object();
};

// Synchronous tool host: returns true and fills `result`, or false when the tool does not exist.
using ToolFn = std::function<bool(const std::string& tool, const json& args, json& result)>;

// Which components play which role. Defaults match the reference test library (Form, Input, Select, Button).
struct SessionRoles {
  std::string form = "Form";
  std::string formNameProp = "name";
  std::vector<std::string> inputs = {"Input",       "TextArea",      "Select", "RadioGroup",
                                     "CheckBoxGroup", "SwitchGroup", "Slider"};
  // Inputs whose value is not a string (see Session). A group of boxes holds { itemName: bool } over
  // its items of the given type; a radio group holds a string; a slider holds a list of numbers.
  std::vector<std::pair<std::string, std::string>> checkGroups = {{"CheckBoxGroup", "CheckBoxItem"},
                                                                 {"SwitchGroup", "SwitchItem"}};
  std::string radioGroup = "RadioGroup";
  std::string slider = "Slider";
  std::string inputNameProp = "name";
  std::string inputValueProp = "value";
  std::string inputTypeProp = "type";
  std::string secretType = "password";  // an input of this type holds a secret (see Session)
  std::string button = "Button";
  std::string buttonLabelProp = "label";
  std::string buttonActionProp = "action";
};

// Mounts a program, runs queries when the stream ends, replays clicks and typing, runs actions
// (@Set, @Reset, @Run, @ToAssistant, @OpenUrl, custom actions) and records the host events.
// Tools are called synchronously; there are no timers and no query dependency ordering.
//
// Fields: what a choice group or a slider holds, in formState and when its rules are checked, is its
// bound state or what the user picked, completed by its initial value:
//   CheckBoxGroup, SwitchGroup  { itemName: bool } for every item, `defaultChecked` when not said otherwise
//   RadioGroup                  `defaultValue`, else ""
//   Slider                      a list: `defaultValue`, else [min]
// `required` on a group of boxes asks for at least one checked box, and the other rules do not apply to
// it. The number rules of a Slider are checked on each of its numbers, the text rules do not apply.
//
// Secrets: no host event ever holds a password in clear. A password field and every $variable bound to
// one (or filled from one by @Set) are OMITTED from formState. Arguments that read such a $variable
// (message, params, url) are evaluated with a fixed mask ("\u2022" x8) in its place, and as a second net
// any event string that holds a known password is replaced by that mask (exact match, or contained when
// the password has 4 characters or more). Tools still receive the real value: toolCalls() records it,
// and state() returns it.
class Session {
 public:
  Session(const Library& lib, ToolFn tools, SessionRoles roles = {});
  ~Session();
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  void feed(std::string_view chunk);
  void finish();                            // the host ends the stream: queries run now
  void load(std::string_view text) { feed(text); finish(); }

  bool click(const std::string& statementId);                         // false when no such Button
  bool type(const std::string& statementId, const std::string& text);  // false when no such Input
  // The same for any input, with the value as the component holds it (see Session); written to its
  // $binding when it has one.
  bool enter(const std::string& statementId, const json& value);

  // For a host that owns the widgets and replays what the user did on them:
  // restores $variables the user changed (@Reset still returns them to the declared default);
  void setState(const std::vector<std::pair<std::string, Value>>& values);
  // gives the typed value of a field, with or without a statement name or a $binding;
  void setField(const std::string& formName, const std::string& name, const json& value,
                const std::string& componentType);
  // and carries the names of the secret $variables from one Session to the next.
  void markSecret(const std::string& stateName);
  std::vector<std::string> secrets() const;

  // Executes any Action value directly, without a button statement name:
  // an Action value (Kind::Action), a list of Action values, or a Button
  // component value (its `action` prop, or its label as the default
  // @ToAssistant). Inline buttons have no statement name, so renderers use
  // this entry point for them. A Button value is matched to its place in the
  // view by Value::site, never by its content. Steps run in order; after a
  // @Set/@Reset/@Run, each following step is evaluated again from its source,
  // inside a form too. Validation happens once, before the first step. The host
  // events emitted by this call are also appended to events() and returned.
  // When the action belongs to a form (a Button inside a Form, or a
  // non-empty ActionContext::formName) and any field of that form fails its
  // `rules` (section 5.4), the submission is blocked: no step runs, no event
  // is emitted, a `validation-failed` SessionError is recorded and the
  // returned list is empty. Events carry formName/formState, where formState
  // includes fields left at their initial (bound or literal) value as well
  // as typed fields.
  std::vector<HostEvent> executeAction(const Value& action);
  std::vector<HostEvent> executeAction(const Value& action, const ActionContext& context);

  const Result& view() const;                       // the program as of finish() or the last interaction
  json state() const;                               // the state store, { "$name": value }
  const std::vector<HostEvent>& events() const;
  const std::vector<ToolCall>& toolCalls() const;   // every call made, in order
  const std::vector<SessionError>& errors() const;  // runtime errors (tool-not-found, ...)

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace openui
