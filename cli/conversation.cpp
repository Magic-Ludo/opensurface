#include "conversation.hpp"

#include <algorithm>

namespace opensurface_cli {
namespace {

using openui::json;

std::string join(const std::vector<std::string>& parts, const char* sep) {
  std::string out;
  for (const auto& p : parts) {
    if (!out.empty()) out += sep;
    out += p;
  }
  return out;
}

bool drawn(const PromptOptions& o, const std::string& component) {
  return o.client.components.empty() || o.client.components.count(component);
}

bool hasTool(const PromptOptions& o, const std::string& name, bool mutation) {
  return std::any_of(o.tools.begin(), o.tools.end(), [&](const auto& t) {
    return t.name == name && t.mutation == mutation;
  });
}

// "Name(a*, b)": prop names only, required ones starred (language.md 8.3).
std::string shortSignature(const json& spec, const std::string& component) {
  const auto defs = spec.find("schema");
  if (defs == spec.end() || !defs->contains("$defs") || !(*defs)["$defs"].contains(component)) return {};
  const json& def = (*defs)["$defs"][component];
  if (!def.contains("properties")) return component + "()";
  std::vector<std::string> names;
  for (auto it = def["properties"].begin(); it != def["properties"].end(); ++it) {
    const bool req = def.contains("required") &&
                     std::find(def["required"].begin(), def["required"].end(), it.key()) != def["required"].end();
    names.push_back(it.key() + (req ? "*" : ""));
  }
  return component + "(" + join(names, ", ") + ")";
}

void walkComponents(const openui::Value& v, const std::function<void(const openui::Value&)>& visit,
                    int depth = 0) {
  if (depth > 256) return;
  if (v.kind == openui::Kind::Comp) visit(v);
  if (v.arr)
    for (const auto& item : *v.arr) walkComponents(item, visit, depth + 1);
  if (v.obj)
    for (const auto& field : *v.obj) walkComponents(field.second, visit, depth + 1);
}

void redact(json& value, const std::vector<std::string>& secrets) {
  if (value.is_string()) {
    const std::string s = value.get<std::string>();
    for (const auto& secret : secrets)
      // A very short secret only matches exactly: otherwise it would blank unrelated texts.
      if (!secret.empty() && (s == secret || (secret.size() >= 4 && s.find(secret) != std::string::npos))) {
        value = "[redacted]";
        return;
      }
  } else if (value.is_structured()) {
    for (auto& item : value) redact(item, secrets);
  }
}

// Removes the entries of the password fields at any depth ({form: {field: {value, componentType}}}),
// keeping what they held so that copies elsewhere are redacted too.
void removeFields(json& value, const std::set<std::string>& names, std::vector<std::string>& removed) {
  if (!value.is_object()) return;
  for (auto it = value.begin(); it != value.end();) {
    if (!names.count(it.key())) {
      removeFields(it.value(), names, removed);
      ++it;
      continue;
    }
    const json& held = it.value().is_object() && it.value().contains("value") ? it.value()["value"] : it.value();
    if (held.is_string() && !held.get<std::string>().empty()) removed.push_back(held.get<std::string>());
    it = value.erase(it);
  }
}

}  // namespace

json structuredError(const json& spec, const PromptOptions& o, const std::string& code, const std::string& statementId,
                     const std::string& component, const std::string& path) {
  json e{{"source", "parser"}, {"code", code}};
  if (!statementId.empty()) e["statementId"] = statementId;
  if (!component.empty()) e["component"] = component;
  if (!path.empty()) e["path"] = path;

  auto available = [&] {
    std::vector<std::string> names;
    if (spec.contains("components"))
      for (auto it = spec["components"].begin(); it != spec["components"].end(); ++it)
        if (drawn(o, it.key())) names.push_back(it.key());
    return join(names, ", ");
  };
  auto signatureHint = [&] {
    const std::string s = shortSignature(spec, component);
    if (!s.empty()) e["hint"] = "Signature: " + s + ". * marks required";
  };

  std::string message = code;
  if (code == "unknown-component") {
    message = "unknown component \"" + component + "\"";
    e["hint"] = "Available components: " + available();
  } else if (code == "unsupported-component") {
    message = "component " + component + " is not drawn by this client";
    e["hint"] = "Available components: " + available();
  } else if (code == "missing-required") {
    message = "missing required field \"" + path + "\"";
    signatureHint();
  } else if (code == "null-required") {
    message = "required field \"" + path + "\" is null";
    signatureHint();
  } else if (code == "type-mismatch") {
    message = "field \"" + path + "\" has the wrong type";
    signatureHint();
  } else if (code == "excess-args") {
    message = "too many arguments for " + component;
    signatureHint();
  } else if (code == "unknown-function") {
    message = "unknown function";
    e["hint"] = "Only the functions listed in the instructions exist, written with @";
  } else if (code == "inline-reserved") {
    message = "Query and Mutation must each be a statement of their own";
  } else if (code == "unresolved-reference") {
    message = "a name is used but never defined";
  } else if (code == "no-root") {
    message = "the program has no root statement";
  } else if (code == "incomplete" || code == "parse-failed") {
    message = "the answer is not a complete OpenUI Lang program";
  } else if (code == "tool-not-found") {
    message = "unknown tool";
    std::vector<std::string> names;
    for (const auto& t : o.tools) names.push_back(t.name);
    e["hint"] = names.empty() ? std::string("No tool is available") : "Available tools: " + join(names, ", ");
  }
  e["message"] = message;
  return e;
}

std::vector<json> replyErrors(const openui::Library& lib, const json& spec, const PromptOptions& o,
                              const std::string& reply) {
  std::vector<json> out;
  auto add = [&](json e) {
    if (out.size() < kMaxReportedErrors && std::find(out.begin(), out.end(), e) == out.end())
      out.push_back(std::move(e));
  };
  const openui::Result r = openui::parse(lib, reply);
  bool noRootSeen = false;
  for (const auto& e : r.errors) {
    if (e.warning) continue;
    noRootSeen = noRootSeen || e.code == "no-root" || e.code == "parse-failed";
    add(structuredError(spec, o, e.code, e.statementId, e.component, e.path));
  }
  for (const auto& name : r.unresolved) add(structuredError(spec, o, "unresolved-reference", name));
  if (!r.hasRoot && !noRootSeen) add(structuredError(spec, o, "no-root"));
  if (r.incomplete) add(structuredError(spec, o, "incomplete"));
  auto tool = [&](const openui::ToolCallSpec& call) {
    json e = structuredError(spec, o, "tool-not-found", call.id);
    if (!call.tool.empty()) e["toolName"] = call.tool;
    add(std::move(e));
  };
  for (const auto& q : r.queries)
    if (!o.toolCalls || !hasTool(o, q.tool, false)) tool(q);
  for (const auto& m : r.mutations)
    if (!o.toolCalls || !o.client.runAndMutations || !o.client.mutations || !hasTool(o, m.tool, true)) tool(m);
  if (r.hasRoot)
    walkComponents(r.root, [&](const openui::Value& v) {
      if (!drawn(o, v.s)) add(structuredError(spec, o, "unsupported-component", v.origin, v.s));
    });
  return out;
}

std::string errorSummary(const std::vector<json>& errors) {
  std::vector<std::string> lines;
  for (const auto& e : errors) {
    std::string where;
    for (const char* key : {"statementId", "component", "path"})
      if (e.contains(key)) where += (where.empty() ? "" : " ") + e[key].get<std::string>();
    const std::string code = e.value("code", "");
    lines.push_back(where.empty() ? code : code + " (" + where + ")");
  }
  return join(lines, ", ");
}

std::string modelText(std::string_view reply) {
  const auto sections = openui::parseMessageSections(reply);
  for (auto it = sections.rbegin(); it != sections.rend(); ++it)
    if (it->name.empty() || it->name == "content") return it->body;
  return {};
}

json formStateOf(const openui::Result& result, Secrets& secrets) {
  if (result.hasRoot)
    walkComponents(result.root, [&](const openui::Value& v) {
      const openui::Value* type = v.get("type");
      if (!type || type->kind != openui::Kind::Str || type->s != "password") return;
      const openui::Value* name = v.get("name");
      if (name && name->kind == openui::Kind::Str) secrets.names.insert(name->s);
      const openui::Value* value = v.get("value");
      if (value && value->kind == openui::Kind::Binding) secrets.names.insert(value->s);
    });
  json out = json::object();
  for (const auto& [name, value] : result.state) {
    if (!secrets.names.count(name))
      out[name] = openui::toJson(value);
    else if (value.kind == openui::Kind::Str && !value.s.empty())
      secrets.values.push_back(value.s);
  }
  return out;
}

std::string actionMessage(const json& event, const json& formState, const Secrets& secrets) {
  std::string message;
  if (event.contains("humanFriendlyMessage") && event["humanFriendlyMessage"].is_string())
    message = event["humanFriendlyMessage"].get<std::string>();
  if (message.empty()) message = "Continue";
  json fields = formState.is_object() ? formState : json::object();
  if (event.contains("formState") && event["formState"].is_object())
    fields.update(event["formState"], /*merge_objects=*/true);
  std::vector<std::string> values = secrets.values;
  removeFields(fields, secrets.names, values);
  json context = json::array({"User clicked: " + message, fields});
  if (event.contains("params") && event["params"].is_object() && event["params"].contains("context"))
    context.push_back(event["params"]["context"]);
  json text = message;
  redact(text, values);
  redact(context, values);
  return text.get<std::string>() + "\ncontext and form values = " +
         context.dump(-1, ' ', false, json::error_handler_t::replace);
}

Conversation::Conversation(std::string systemPrompt, Transport transport, Check check)
    : system_(std::move(systemPrompt)), transport_(std::move(transport)), check_(std::move(check)) {}

Conversation::Outcome Conversation::ask(const std::string& userText, const View& view) {
  Outcome out;
  std::vector<ChatMessage> messages;
  messages.push_back({"system", system_});
  messages.insert(messages.end(), history_.begin(), history_.end());
  messages.push_back({"user", userText});

  std::string accepted;
  for (int attempt = 1; attempt <= 2; ++attempt) {
    std::string reply, err;
    bool began = false, tooLong = false;
    const int code = transport_(
        messages,
        [&](std::string_view delta) {
          if (tooLong || reply.size() + delta.size() > kMaxReplyBytes) {
            tooLong = true;
            return;
          }
          if (!began && view.begin) view.begin();
          began = true;
          reply += delta;
          if (view.delta) view.delta(delta);
        },
        err);
    if (began && view.end) view.end();
    out.attempts = attempt;
    if (code != 0) {
      out.err = err;
      if (attempt == 1) {
        out.code = code;
        return out;  // nothing to remember: the turn did not happen
      }
      break;  // the repair failed: keep the first reply
    }
    accepted = reply;
    out.errors = check_ ? check_(reply) : std::vector<json>{};
    if (tooLong) out.errors.push_back({{"source", "parser"}, {"code", "reply-too-long"}});
    if (out.errors.empty() || attempt == 2) break;
    if (view.repairing) view.repairing(out.errors);
    const std::string previous = modelText(reply);
    if (!previous.empty()) messages.push_back({"assistant", previous});
    messages.push_back({"user", "That answer had errors:\n" +
                                    json(out.errors).dump(2, ' ', false, json::error_handler_t::replace) +
                                    "\nSend the corrected, complete program."});
  }
  history_.push_back({"user", userText});
  const std::string answer = modelText(accepted);
  history_.push_back({"assistant", answer.empty() ? "(empty answer)" : answer});  // APIs refuse empty content
  trimHistory();
  return out;
}

void Conversation::trimHistory() {
  auto size = [&] {
    std::size_t n = 0;
    for (const auto& m : history_) n += m.content.size();
    return n;
  };
  while (history_.size() > 2 && size() > kMaxHistoryBytes) history_.erase(history_.begin(), history_.begin() + 2);
}

}  // namespace opensurface_cli
