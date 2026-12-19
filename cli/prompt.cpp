// See prompt.hpp. Section order follows prompt.md 4.4; the signature format follows 5.1.
#include "prompt.hpp"

#include <algorithm>
#include <cctype>

namespace opensurface_cli {
namespace {

using openui::json;

const json& emptyObject() {
  static const json kEmpty = json::object();
  return kEmpty;
}

const json& child(const json& node, const char* key) {
  if (node.is_object()) {
    auto it = node.find(key);
    if (it != node.end()) return *it;
  }
  return emptyObject();
}

std::string stringAt(const json& node, const char* key) {
  const json& v = child(node, key);
  return v.is_string() ? v.get<std::string>() : std::string();
}

std::string join(const std::vector<std::string>& parts, const char* sep) {
  std::string out;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i) out += sep;
    out += parts[i];
  }
  return out;
}

std::string oneLine(std::string s) {
  for (auto& c : s)
    if (c == '\n' || c == '\r') c = ' ';
  return s;
}

bool isWordChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// `name` (or its plural) appears as a whole word.
bool mentions(const std::string& text, const std::string& name) {
  for (std::size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1)) {
    if (at > 0 && isWordChar(text[at - 1])) continue;
    std::size_t end = at + name.size();
    if (end < text.size() && text[end] == 's') ++end;
    if (end >= text.size() || !isWordChar(text[end])) return true;
  }
  return false;
}

bool contains(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

// ───────────────────────────── Signatures (5.1) ─────────────────────────────

struct TypeContext {
  const json& spec;
  const std::set<std::string>* components = nullptr;     // nullptr = all
  const std::set<std::string>* customActions = nullptr;  // nullptr = all
  bool toAssistant = true;
};

// Optional in a signature: not listed in "required", or filled by its "default" (2.3).
bool isOptional(const json& required, const std::string& name, const json& schema) {
  const bool listed = required.is_array() && std::find(required.begin(), required.end(), name) != required.end();
  return !listed || (schema.is_object() && schema.contains("default"));
}

bool isComponent(const json& spec, const std::string& name) {
  return child(child(spec, "schema"), "properties").contains(name);
}

std::string typeOf(const json& node, const TypeContext& ctx, int depth);

std::string objectType(const json& node, const TypeContext& ctx, int depth) {
  const json& props = child(node, "properties");
  if (!props.empty()) {
    const json& required = child(node, "required");
    std::vector<std::string> fields;
    for (auto it = props.begin(); it != props.end(); ++it) {
      const std::string t = typeOf(it.value(), ctx, depth + 1);
      if (!t.empty()) fields.push_back(it.key() + (isOptional(required, it.key(), it.value()) ? "?: " : ": ") + t);
    }
    return "{" + join(fields, ", ") + "}";
  }
  if (node.contains("additionalProperties") && node["additionalProperties"].is_object()) {
    const std::string value = typeOf(node["additionalProperties"], ctx, depth + 1);
    std::string key = node.contains("propertyNames") ? typeOf(node["propertyNames"], ctx, depth + 1) : "string";
    return value.empty() ? std::string() : "Record<" + key + ", " + value + ">";
  }
  return "{}";
}

// "" when nothing of this type is something the client handles.
std::string typeOf(const json& node, const TypeContext& ctx, int depth) {
  if (!node.is_object() || depth > 8) return "any";
  if (node.contains("$ref") && node["$ref"].is_string()) {
    const std::string ref = node["$ref"].get<std::string>();
    const std::string name = ref.substr(ref.find_last_of('/') + 1);
    if (isComponent(ctx.spec, name)) return !ctx.components || ctx.components->count(name) ? name : "";
    if (name == "ActionExpression") return name;
    if (name == "ToAssistant") return ctx.toAssistant ? "@" + name : "";
    if (name == "OpenUrl") return "@" + name;
    if (child(child(ctx.spec, "schema"), "actions").contains(name))
      return !ctx.customActions || ctx.customActions->count(name) ? "@" + name : "";
    return name;  // a shared prop type named by the library
  }
  for (const char* key : {"anyOf", "oneOf"}) {
    if (!node.contains(key) || !node[key].is_array()) continue;
    std::vector<std::string> parts;
    for (const auto& option : node[key]) {
      if (stringAt(option, "type") == "null") continue;
      std::string t = typeOf(option, ctx, depth + 1);
      if (!t.empty() && std::find(parts.begin(), parts.end(), t) == parts.end()) parts.push_back(std::move(t));
    }
    return join(parts, " | ");
  }
  if (node.contains("enum") && node["enum"].is_array()) {
    std::vector<std::string> values;
    for (const auto& v : node["enum"]) values.push_back(v.dump());
    return join(values, " | ");
  }
  if (node.contains("const")) return node["const"].dump();
  const std::string type = stringAt(node, "type");
  if (type == "string" || type == "boolean" || type == "number" || type == "null") return type;
  if (type == "integer") return "number";
  if (type == "object") return objectType(node, ctx, depth);
  if (type == "array") {
    if (!node.contains("items")) return "any[]";
    const json& items = node["items"];
    const std::string inner = typeOf(items, ctx, depth + 1);
    if (inner.empty()) return "";
    const bool isUnion = items.is_object() && (items.contains("anyOf") || items.contains("oneOf")) &&
                         contains(inner, " | ");
    return isUnion ? "(" + inner + ")[]" : inner + "[]";
  }
  return "any";
}

// The signature string of the LibrarySpec is the only place that says a prop binds (2.3).
bool printsBinding(const std::string& signature, const std::string& prop) {
  for (const char* colon : {": $binding<", "?: $binding<"}) {
    const std::string needle = prop + colon;
    const std::size_t at = signature.find(needle);
    if (at != std::string::npos && at > 0 && (signature[at - 1] == '(' || signature[at - 1] == ' ')) return true;
  }
  return false;
}

struct Signature {
  std::string text;
  bool usable = true;  // false: a required argument has no type the client handles
};

// `client` nullptr = print the schema as it is.
Signature signatureOf(const json& spec, const std::string& name, const TypeContext& ctx,
                      const ClientFeatures* client, bool bindings) {
  Signature out;
  const json& def = child(child(child(spec, "schema"), "$defs"), name.c_str());
  const json& props = child(def, "properties");
  const json& required = child(def, "required");
  const std::string published = stringAt(child(child(spec, "components"), name.c_str()), "signature");
  std::vector<std::string> params;
  std::size_t kept = 0;  // params up to the last one worth printing
  for (auto it = props.begin(); it != props.end(); ++it) {
    const bool optional = isOptional(required, it.key(), it.value());
    const bool ignored = client && (client->ignoredProps.count(it.key()) ||
                                    client->ignoredProps.count(name + "." + it.key()) ||
                                    (!client->formRules && it.key() == "rules"));
    std::string type = ignored ? std::string() : typeOf(it.value(), ctx, 0);
    if (type.empty()) {
      if (!optional) out.usable = false;
      params.push_back(it.key() + "?: null");
      continue;
    }
    const bool writable = !client || client->allBindings || client->writableBindings.count(name);
    if (bindings && writable && printsBinding(published, it.key())) type = "$binding<" + type + ">";
    params.push_back(it.key() + (optional ? "?: " : ": ") + type);
    kept = params.size();
  }
  params.resize(kept);
  out.text = name + "(" + join(params, ", ") + ")";
  return out;
}

// ───────────────────────────── Components (section 5) ─────────────────────────────

std::vector<std::string> listedComponents(const json& spec) {
  std::vector<std::string> out;
  const json& listed = child(spec, "components");
  const json& source = listed.empty() ? child(child(spec, "schema"), "properties") : listed;
  for (auto it = source.begin(); it != source.end(); ++it)
    if (isComponent(spec, it.key())) out.push_back(it.key());
  return out;
}

// Drops the sentences of a description that talk about a component the client cannot draw.
std::string describe(const std::string& text, const std::vector<std::string>& absent) {
  std::string out, sentence;
  const std::string all = oneLine(text);
  for (std::size_t i = 0; i < all.size(); ++i) {
    sentence += all[i];
    const bool end = i + 1 == all.size() ||
                     ((all[i] == '.' || all[i] == '!') && all[i + 1] == ' ');
    if (!end) continue;
    if (std::none_of(absent.begin(), absent.end(), [&](const auto& n) { return mentions(sentence, n); }))
      out += sentence;
    sentence.clear();
  }
  const std::size_t b = out.find_first_not_of(' ');
  return b == std::string::npos ? std::string() : out.substr(b, out.find_last_not_of(' ') - b + 1);
}

// Library notes are free text: keep only those that teach nothing the client lacks.
bool noteApplies(const std::string& note, const PromptOptions& o, const std::vector<std::string>& absent) {
  const ClientFeatures& c = o.client;
  if (std::any_of(absent.begin(), absent.end(), [&](const auto& n) { return mentions(note, n); })) return false;
  if (!c.runAndMutations && (contains(note, "@Run") || contains(note, "Mutation") || contains(note, "result.status")))
    return false;
  if (!c.mutations && (contains(note, "Mutation") || contains(note, "result.status"))) return false;
  if (!c.formRules && contains(note, "rules")) return false;
  if ((!c.formRules || !c.fieldErrorsShown) && contains(note, "error message")) return false;
  if (!o.toolCalls && contains(note, "Query")) return false;
  if (!c.toAssistant && contains(note, "@ToAssistant")) return false;
  if (!o.bindings && (contains(note, "$") || contains(note, "@Set") || contains(note, "@Reset"))) return false;
  // Restrictions of this client that no flag covers: tools take no argument, nothing is dismissed by
  // a timer, and the remaining phrases describe components it does not draw without naming them.
  if (!c.components.empty())
    for (const char* phrase : {"Query args", "auto-dismiss", "Save Changes", "Card blocks"})
      if (contains(note, phrase)) return false;
  return true;
}

struct ComponentList {
  std::string text;
  bool actions = false;  // a listed signature takes an action
  bool nullProps = false;
  bool rulesDropped = false;
  bool rulesKept = false;
  bool bindingProps = false;
  std::vector<std::string> unread;  // fields whose value the client never writes back
};

ComponentList componentSection(const json& spec, const PromptOptions& o) {
  const ClientFeatures& c = o.client;
  const std::vector<std::string> all = listedComponents(spec);
  std::set<std::string> usable;
  for (const auto& n : all)
    if (c.components.empty() || c.components.count(n)) usable.insert(n);
  // A component whose required argument cannot be written is unusable, which may spread.
  std::map<std::string, std::string> signatures;
  for (bool changed = true; changed;) {
    changed = false;
    signatures.clear();
    const TypeContext ctx{spec, &usable, c.allCustom ? nullptr : &c.customActions, c.toAssistant};
    for (const auto& n : std::vector<std::string>(usable.begin(), usable.end())) {
      const Signature s = signatureOf(spec, n, ctx, &c, o.bindings);
      if (!s.usable) {
        usable.erase(n);
        changed = true;
      } else {
        signatures[n] = s.text;
      }
    }
  }
  std::vector<std::string> absent;
  for (const auto& n : all)
    if (!usable.count(n)) absent.push_back(n);

  ComponentList out;
  std::set<std::string> listed;
  auto line = [&](const std::string& n) {
    const std::string& sig = signatures.at(n);
    auto override = c.descriptions.find(n);
    std::string raw = override != c.descriptions.end() ? override->second
                      : stringAt(child(child(spec, "components"), n.c_str()), "description");
    if (raw.empty()) raw = stringAt(child(child(child(spec, "schema"), "$defs"), n.c_str()), "description");
    const std::string description = describe(raw, absent);
    out.actions = out.actions || contains(sig, "ActionExpression") || contains(sig, ": @");
    out.nullProps = out.nullProps || contains(sig, "?: null");
    out.rulesDropped = out.rulesDropped || contains(sig, "rules?: null");
    out.rulesKept = out.rulesKept || contains(sig, "rules?: {") || contains(sig, "rules: {");
    out.bindingProps = out.bindingProps || contains(sig, "$binding<");
    listed.insert(n);
    if (!c.allBindings && !c.writableBindings.count(n) &&
        printsBinding(stringAt(child(child(spec, "components"), n.c_str()), "signature"), "value"))
      out.unread.push_back(n);
    return description.empty() ? sig + "\n" : sig + " — " + description + "\n";
  };

  const json& groups = child(spec, "componentGroups");
  if (groups.is_array() && !groups.empty()) {
    for (const auto& group : groups) {
      std::string lines;
      for (const auto& n : child(group, "components"))
        if (n.is_string() && usable.count(n.get<std::string>()) && !listed.count(n.get<std::string>()))
          lines += line(n.get<std::string>());
      if (lines.empty()) continue;
      out.text += "\n### " + stringAt(group, "name") + "\n" + lines;
      for (const auto& note : child(group, "notes"))
        if (note.is_string() && noteApplies(note.get<std::string>(), o, absent))
          out.text += oneLine(note.get<std::string>()) + "\n";
    }
    std::string rest;
    for (const auto& n : all)
      if (usable.count(n) && !listed.count(n)) rest += line(n);
    if (!rest.empty()) out.text += "\n### Other\n" + rest;
  } else {
    out.text += "\n";
    for (const auto& n : all)
      if (usable.count(n)) out.text += line(n);
  }
  return out;
}

// ───────────────────────────── Other sections ─────────────────────────────

std::string rootName(const json& spec) {
  const std::string r = stringAt(spec, "root");
  return r.empty() ? "Stack" : r;
}

std::string syntaxSection(const json& spec, const PromptOptions& o) {
  const std::string root = rootName(spec);
  std::string out =
      "You build user interfaces in OpenUI Lang, a declarative UI language.\n"
      "Your whole answer is OpenUI Lang code: no markdown fences, no explanations.\n"
      "\n## Syntax\n"
      "- One statement per line: `name = expression`.\n"
      "- `root = " + root + "(...)` is the entry point. Always define it, and write it first.\n"
      "- Values: \"strings\", numbers, true, false, null, [lists], {key: value}, and component calls `Name(...)`.\n"
      "- Arguments are positional: only values, in the order of the signature, never `name: value` or `name=value`.\n"
      "  Optional arguments (marked ?) can be left out from the end; write null to skip one in the middle.\n"
      "- A name may be used before it is defined. Every name you use must be defined, and every statement except\n"
      "  `root` must be reachable from `root`, or it is not shown.\n"
      "- Operators: + - * / % == != > >= < <= && || ! and `condition ? a : b`; field `a.b`, element `a[0]`,\n"
      "  parentheses. `+` also joins strings.\n"
      "- This is not JavaScript: no methods, no loops, no functions of your own.\n"
      "- Write the visible texts in the language of the user's request.\n";
  if (o.bindings)
    out += "- `$name = value` declares a state variable; reading `$name` in an expression follows its changes.\n";
  return out;
}

const char* kBuiltins =
    "@Count(array: any[]) → number — number of elements\n"
    "@First(array: any[]) → any\n"
    "@Last(array: any[]) → any\n"
    "@Sum(numbers: number[]) → number\n"
    "@Avg(numbers: number[]) → number\n"
    "@Min(numbers: number[]) → number\n"
    "@Max(numbers: number[]) → number\n"
    "@Sort(array: any[], field: string, direction?: \"asc\" | \"desc\") → any[] — field \"\" sorts by the element\n"
    "@Filter(array: any[], field: string, operator: \"==\" | \"!=\" | \">\" | \"<\" | \">=\" | \"<=\" | \"contains\", "
    "value: any) → any[]\n"
    "@Round(number: number | number[], decimals?: number) → number | number[]\n"
    "@Abs(number: number | number[]) → number | number[]\n"
    "@Floor(number: number | number[]) → number | number[]\n"
    "@Ceil(number: number | number[]) → number | number[]\n"
    "@Each(array: any[], varName: string, template: any) — one copy of the template per element; varName exists only\n"
    "  inside the template, so write the template inline\n";

// Signature of a custom function or action, from its params schema.
std::string callSignature(const json& spec, const std::string& name, const json& def) {
  const json& params = child(def, "params");
  const json& required = child(params, "required");
  const TypeContext ctx{spec};
  std::vector<std::string> out;
  const json& props = child(params, "properties");
  for (auto it = props.begin(); it != props.end(); ++it) {
    const bool req = required.is_array() && std::find(required.begin(), required.end(), it.key()) != required.end();
    out.push_back(it.key() + (req ? ": " : "?: ") + typeOf(it.value(), ctx, 0));
  }
  std::string sig = name + "(" + join(out, ", ") + ")";
  if (def.is_object() && def.contains("returns")) sig += " → " + typeOf(def["returns"], ctx, 0);
  return sig;
}

std::string customLines(const json& spec, const char* kind, bool all, const std::set<std::string>& kept) {
  std::string out;
  const json& group = child(child(spec, "schema"), kind);
  for (auto it = group.begin(); it != group.end(); ++it) {
    if (!all && !kept.count(it.key())) continue;
    std::string description = stringAt(child(child(spec, kind), it.key().c_str()), "description");
    if (description.empty()) description = stringAt(it.value(), "description");
    out += "@" + callSignature(spec, it.key(), it.value());
    if (!description.empty()) out += " — " + oneLine(description);
    out += "\n";
  }
  return out;
}

std::string dataSection(const PromptOptions& o) {
  const ClientFeatures& c = o.client;
  if (!o.toolCalls || o.tools.empty()) {
    return std::string("\n## Data\nNo tool is available. Never use Query") +
           (c.runAndMutations ? ", Mutation or @Run" : ", Mutation or @Run (not supported)") +
           ": write the values directly in the program.\n";
  }
  std::string out = "\n## Data\n";
  const bool reads = std::any_of(o.tools.begin(), o.tools.end(), [](const auto& tool) { return !tool.mutation; });
  if (reads)
    out += "`name = Query(\"tool\", args, defaults, seconds?)` reads data. The defaults are shown until the first\n"
           "result; `seconds` is the refresh interval. Read result fields as `name.field`, using a plain name.\n";
  const bool writes = c.runAndMutations && c.mutations;
  if (writes)
    out += "`name = Mutation(\"tool\", args)` writes data only when `@Run(name)` executes from an action.\n"
           "`name.status` is \"idle\", \"loading\", \"success\" or \"error\"; see `name.data` or `name.error`.\n"
           "To update a view after a write, use `Action([@Run(write), @Run(read)])` with your statement names.\n";
  out += "Available tools, with argument objects and result fields. Use `{}` for a tool with no arguments.\n";
  for (const auto& t : o.tools) {
    if (t.mutation && !writes) continue;
    out += "- " + t.name + "(" + t.arguments + ") [" + (t.mutation ? "Mutation" : "Query") + "] → " + t.result + "\n";
  }
  out += "No other tool exists.";
  if (!c.runAndMutations) {
    out += " Mutation and @Run are not supported: never write them.\n";
  } else if (!c.mutations) {
    out += " No tool changes anything: never write Mutation.\n";
  } else out += "\n";
  return out;
}

std::string actionSection(const json& spec, const PromptOptions& o) {
  const ClientFeatures& c = o.client;
  std::string out =
      "\n## Actions\n"
      "An action prop takes one step, or `Action([step1, step2])` for several, run in order.\n"
      "Steps:\n";
  if (c.toAssistant)
    out += "@ToAssistant(message: string, context?: any) — sends the message back to you as the user's next turn,\n"
           "  with the values of the $variables and the context\n";
  out += "@OpenUrl(url: string) — opens an http, https or mailto address\n";
  if (o.bindings) {
    out += "@Set($variable, value) — changes a state variable\n";
    out += "@Reset($variable, ...) — restores the declared defaults\n";
  }
  if (c.runAndMutations && o.toolCalls)
    out += c.mutations ? "@Run(queryOrMutation) — reads a Query again, or performs a Mutation\n"
                       : "@Run(query) — reads a Query again\n";
  out += customLines(spec, "actions", c.allCustom, c.customActions);
  out += c.buttonDefaultAction
             ? "A Button without an action sends its label to you, like @ToAssistant(label).\n"
             : "Give every Button an action: a Button without one does nothing.\n";
  return out;
}

std::string streamingSection(const std::string& root, const PromptOptions& o) {
  std::string out =
      "\n## Order of the statements\n"
      "The program is shown while you write it, so write it from the top down:\n"
      "1. `root = " + root + "(...)`\n";
  int n = 2;
  if (o.bindings) out += std::to_string(n++) + ". $variable declarations\n";
  if (o.toolCalls && !o.tools.empty()) out += std::to_string(n++) + ". Tool statements\n";
  out += std::to_string(n++) + ". components, parents before children\n";
  out += std::to_string(n) + ". data values\n";
  return out;
}

const char* kEditSection =
    "\n## Edit mode\n"
    "You are given the current program and a request. Answer with a PATCH only, not the whole program:\n"
    "- one `name = expression` statement for each statement to replace or to add;\n"
    "- `name = null` deletes a statement;\n"
    "- statements you do not mention are kept as they are: do not repeat them;\n"
    "- when you add or remove an element, redefine the statement that references it too;\n"
    "- statements that `root` can no longer reach are removed automatically.\n";

}  // namespace

std::string componentSignature(const json& spec, const std::string& name) {
  return signatureOf(spec, name, TypeContext{spec}, nullptr, true).text;
}

std::string buildSystemPrompt(const json& spec, const PromptOptions& o) {
  const ClientFeatures& c = o.client;
  const ComponentList components = componentSection(spec, o);
  std::string out = syntaxSection(spec, o);

  out += "\n## Components\n"
         "Arguments marked ? are optional. Parameter names are for your information: never write them.\n";
  if (components.bindingProps)
    out += "A `$binding<type>` argument takes a $variable: what the user does is written back to it. Arguments not\n"
           "marked this way never change a $variable.\n";
  if (components.rulesDropped)
    out += c.formRules ? "Validation rules apply only where a signature gives `rules` a type; write null where it says `rules?: null`.\n"
                       : "This client does not enforce validation rules: always write null where the signature says `rules?: null`.\n";
  if (components.rulesKept && c.formRules && !c.fieldErrorsShown)
    out += "A field that breaks its rules keeps its Form from being submitted, without a message on screen: say what\n"
           "is expected in the visible text of the form.\n";
  if (components.bindingProps && !c.unboundFieldsSent)
    out += "Give every text field and Select of a form a $variable as its `value` argument: what the user enters in a\n"
           "field without one is neither sent back to you nor validated.\n";
  if (!components.unread.empty())
    out += "What the user does in " + join(components.unread, ", ") +
           " is never sent back to you: use Input, TextArea or Select for an answer you need.\n";
  if (components.nullProps)
    out += "An argument typed `null` is not supported: write null, or leave it out at the end.\n";
  out += components.text;

  const std::string functions = customLines(spec, "functions", c.allCustom, c.customFunctions);
  if (o.toolCalls || o.bindings) {
    out += "\n## Functions\nWritten with @. There are no other functions.\n";
    out += kBuiltins;
    out += functions;
  } else if (!functions.empty()) {
    out += "\n## Functions\n" + functions;
  }

  out += dataSection(o);
  if (components.actions) out += actionSection(spec, o);
  out += streamingSection(rootName(spec), o);
  if (o.editMode) out += kEditSection;
  if (!o.examples.empty()) {
    out += "\n## Examples\n";
    for (std::size_t i = 0; i < o.examples.size(); ++i)
      out += "--- example " + std::to_string(i + 1) + " ---\n" + o.examples[i] + "\n";
    out += "--- end of examples ---\n";
  }
  out += "\n## Before you answer\n"
         "Check that `root` comes first, that every name used is defined and reachable from `root`, and that the\n"
         "arguments are in the order of the signatures.\n";
  return out;
}

}  // namespace opensurface_cli
