// System prompt generation: signatures derived from the schema, determinism, options, groups, and
// "teach only what the client handles". No display, no network.
#include <cstdio>
#include <filesystem>
#include <set>
#include <sstream>
#include <string>

#include "client.hpp"
#include "conversation.hpp"
#include "library.hpp"
#include "prompt.hpp"

namespace fs = std::filesystem;
using openui::json;
using namespace opensurface_cli;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}
static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

// The line of the prompt that starts with `name(`.
static std::string lineOf(const std::string& prompt, const std::string& name) {
  std::istringstream in(prompt);
  std::string line;
  while (std::getline(in, line))
    if (line.rfind(name + "(", 0) == 0) return line;
  return {};
}

static json defaults() {
  return json{{"tools", {{"system", true}, {"clock", true}, {"calendar", false}}}};
}

int main() {
  const fs::path root = OPENSURFACE_SOURCE_DIR;
  std::string err;
  const auto upstream =
      loadHostLibrary(root / "libraries" / "openui-default.library.json", kDefaultLibraryId, err);
  const auto fixtures =
      loadHostLibrary(root / "fixtures" / "upstream-1.0" / "library.json", kFixturesLibraryId, err);
  check(upstream && fixtures, "both libraries load");
  if (!upstream || !fixtures) return 1;

  // Signatures derived from the schema equal the ones the reference implementation published. The
  // signatures of the fixtures library are hand-written and looser ("any[]") than its schema in five
  // places; the schema wins (prompt.md 2.4).
  for (const auto& library : {upstream, fixtures}) {
    std::set<std::string> different;
    int count = 0;
    for (const auto& [name, component] : library->spec["components"].items()) {
      ++count;
      if (componentSignature(library->spec, name) != component.value("signature", "")) different.insert(name);
    }
    const std::set<std::string> expected =
        library == fixtures ? std::set<std::string>{"Card", "Form", "Select", "Stack", "Table"} : std::set<std::string>{};
    for (const auto& name : different)
      if (!expected.count(name)) std::printf("  %s: %s\n", name.c_str(), componentSignature(library->spec, name).c_str());
    check(different == expected, library->id + ": " + std::to_string(count - static_cast<int>(different.size())) + "/" +
                                     std::to_string(count) + " derived signatures equal the published ones");
  }
  check(componentSignature(fixtures->spec, "Table") == "Table(columns: Col[])", "where they differ, the schema wins");

  const std::string live = systemPromptFor(*upstream, defaults(), PromptMode::Live);
  const std::string edit = systemPromptFor(*upstream, defaults(), PromptMode::Edit);
  check(live == systemPromptFor(*upstream, defaults(), PromptMode::Live), "deterministic: same inputs, same bytes");
  check(!has(live, "\r"), "no carriage return");

  // Only drawn components are listed, one line each, with their description.
  const PromptOptions options = promptOptionsFor(*upstream, defaults(), PromptMode::Live);
  int listed = 0;
  bool drawnOnly = true, oneLineEach = true;
  for (const auto& [name, component] : upstream->spec["components"].items()) {
    const bool there = !lineOf(live, name).empty();
    listed += there;
    drawnOnly = drawnOnly && there == (options.client.components.count(name) != 0);
    std::size_t times = 0;
    for (std::size_t at = live.find("\n" + name + "("); at != std::string::npos; at = live.find("\n" + name + "(", at + 1))
      ++times;
    // Examples repeat calls such as `Card(` at the start of a line only after "name = ".
    oneLineEach = oneLineEach && times == (there ? 1u : 0u);
  }
  check(drawnOnly, "lists exactly the components the renderer draws (" + std::to_string(listed) + " of " +
                       std::to_string(upstream->spec["components"].size()) + ")");
  check(oneLineEach, "one line per component");
  check(has(live, "Stack(children: any[], direction?: \"row\" | \"column\"") &&
            has(lineOf(live, "Stack"), " — Flex container."),
        "signature and description on one line");
  check(lineOf(live, "Image").empty() && lineOf(live, "Modal").empty() && !has(live, "Modal(") &&
            !has(live, "EditableTable") && !has(live, "Card blocks") && !has(live, "lucide"),
        "nothing about components that are not drawn, notes included");
  check(has(live, "### Forms") && has(live, "### Layout") && has(live, "NEVER nest Form inside Form"),
        "component groups and their notes");
  check(!has(lineOf(live, "Card"), "Image") && has(lineOf(live, "Card"), "TextContent | "),
        "slot unions keep the drawn components only");

  // The prompt teaches what the renderer does: live_test.cpp checks the renderer side of each claim.
  check(has(lineOf(live, "Input"), "rules?: {required?: boolean") && has(lineOf(live, "Select"), "rules?: {") &&
            has(lineOf(live, "TextArea"), "rules?: {required?: boolean") &&
            has(lineOf(live, "CheckBoxGroup"), "rules?: {") && has(lineOf(live, "RadioGroup"), "rules?: {") &&
            has(lineOf(live, "Slider"), "rules?: {") && !has(lineOf(live, "SwitchGroup"), "rules"),
        "validation rules on Input, TextArea, Select, CheckBoxGroup, RadioGroup and Slider only");
  check(has(live, "shows error messages automatically") && !has(live, "without a message on screen"),
        "a failed rule is explained next to its field");
  check(!has(live, "is neither sent back to you nor validated") && !has(live, "Give every text field"),
        "fields of a form need no $binding to be sent and validated");
  check(has(lineOf(live, "Tag"), "icon?: null") && !has(lineOf(live, "BarChart"), "stackGroups"),
        "ignored props are null, or left out at the end");
  check(has(lineOf(live, "Slider"), "$binding<number[]>") && has(lineOf(live, "CheckBoxGroup"), "$binding<") &&
            has(lineOf(live, "RadioGroup"), "$binding<string>") && has(lineOf(live, "SwitchGroup"), "$binding<") &&
            has(lineOf(live, "Select"), "$binding<string>") && has(lineOf(live, "TextArea"), "$binding<string>"),
        "$binding only where the renderer writes the state back");
  check(!has(live, "is never sent back to you"), "every drawn field is written back: none is named as unread");
  check(!has(live, "auto-dismiss"), "no timed dismissal promised");
  check(has(live, "@Run(query) — reads a Query again") && !has(live, "`name = Mutation") && !has(live, "result.status"),
        "@Run is taught, Mutation is not: every host tool is read-only");
  check(has(live, "sends its label") && has(edit, "Give every Button an action") && !has(edit, "sends its label"),
        "default button action in a conversation only");

  // Options: tools, edit mode, @ToAssistant.
  check(has(live, "@ToAssistant(") && !has(edit, "@ToAssistant"), "@ToAssistant in a conversation only");
  check(has(edit, "## Edit mode") && has(edit, "`name = null`") && !has(live, "## Edit mode"), "editMode option");
  for (const char* tool : {"system.cpu", "system.memory", "system.disk", "clock.now"})
    check(has(live, std::string("- ") + tool + "({}) [Query] → "), std::string("tool listed: ") + tool);
  check(!has(live, "calendar.next"), "calendar.next absent when not configured");
  json calendar = defaults();
  calendar["tools"]["calendar"] = true;
  calendar["calendar"] = {{"icsPath", "/somewhere/a.ics"}};
  check(has(systemPromptFor(*upstream, calendar, PromptMode::Live), "- calendar.next({}) [Query] → {events: "),
        "calendar.next taught when configured");
  check(!has(systemPromptFor(*upstream, calendar, PromptMode::Live), "/somewhere/"), "the .ics path is not in the prompt");
  const json off{{"tools", {{"system", false}, {"clock", false}}}};
  const std::string noTools = systemPromptFor(*upstream, off, PromptMode::Live);
  check(has(noTools, "Never use Query") && !has(noTools, "Query(\""), "toolCalls off: Query is not taught");

  json connectors = off;
  connectors["connectors"] = {{"todo", {{"enabled", true}}}, {"notes", {{"enabled", true}}}};
  const std::string withWrites = systemPromptFor(*upstream, connectors, PromptMode::Live);
  for (const char* signature : {"todo.list({}) [Query]", "todo.add({text: string}) [Mutation]",
                                "todo.toggle({id: integer}) [Mutation]", "todo.remove({id: integer}) [Mutation]",
                                "todo.clear_done({}) [Mutation]", "notes.read({}) [Query]",
                                "notes.write({text: string}) [Mutation]"})
    check(has(withWrites, signature), std::string("configured connector signature: ") + signature);
  check(has(withWrites, "@Run(queryOrMutation)"), "configured writes teach how to run a Mutation");
  connectors["connectors"]["todo"]["enabled"] = false;
  const std::string withoutTodo = systemPromptFor(*upstream, connectors, PromptMode::Live);
  check(!has(withoutTodo, "todo.") && has(withoutTodo, "notes.write({text: string}) [Mutation]"),
        "disabled connector is absent while other writes remain available");
  const auto disabled = promptOptionsFor(*upstream, connectors, PromptMode::Live);
  const auto disabledErrors = replyErrors(upstream->lib, upstream->spec, disabled,
      "root = Stack([Button(\"Add\", @Run(add))])\nadd = Mutation(\"todo.add\", {text: \"A task\"})");
  check(disabledErrors.size() == 1 && disabledErrors.front().value("code", "") == "tool-not-found" &&
            disabledErrors.front().value("toolName", "") == "todo.add",
        "a generated call to a disabled connector reports tool-not-found");
  const auto wrongKind = replyErrors(upstream->lib, upstream->spec, disabled,
      "root = Stack([TextContent(read.text)])\nread = Query(\"notes.write\", {text: \"A note\"}, {text: \"\"})");
  check(wrongKind.size() == 1 && wrongKind.front().value("code", "") == "tool-not-found",
        "a generated Query cannot call a write tool");

  PromptOptions bare;
  bare.bindings = false;
  const std::string unbound = buildSystemPrompt(upstream->spec, bare);
  check(!has(unbound, "$binding") && !has(unbound, "@Set(") && !has(unbound, "$name") && !has(unbound, "$editId"),
        "bindings off: no $variables, @Set or $binding");

  // A client with every feature is taught every feature.
  PromptOptions full;
  full.toolCalls = true;
  full.tools = {{"files.write", "{ok}", "{text: string}", true}};
  const std::string everything = buildSystemPrompt(upstream->spec, full);
  check(has(everything, "`name = Mutation(") && has(everything, "@Run(queryOrMutation)") &&
            has(everything, "sends its label") && has(everything, "{required?: boolean") &&
            !has(everything, "?: null"),
        "all features on: Mutation, @Run, rules and default action are taught");

  // Every example of the prompt is a clean program for this client.
  for (const auto& library : {upstream, fixtures}) {
    for (const PromptMode mode : {PromptMode::Live, PromptMode::Edit}) {
      const PromptOptions o = promptOptionsFor(*library, defaults(), mode);
      int clean = 0;
      for (const auto& example : o.examples) {
        const auto errors = replyErrors(library->lib, library->spec, o, example);
        const openui::Result r = openui::parse(library->lib, example);
        if (errors.empty() && r.orphans.empty()) ++clean;
        else std::printf("  %s\n%s\n", errorSummary(errors).c_str(), example.c_str());
      }
      check(!o.examples.empty() && clean == static_cast<int>(o.examples.size()),
            library->id + (mode == PromptMode::Live ? " live: " : " edit: ") + std::to_string(clean) +
                " example(s) without error");
    }
  }

  // Library choice.
  Libraries libraries(upstream->path, fixtures->path);
  auto pick = [&](const std::string& source) {
    std::string e;
    const auto l = libraries.forProgram(source, "", false, e);
    return l ? l->id : e;
  };
  auto readScene = [&](const fs::path& dir) {
    std::string source;
    if (std::FILE* f = std::fopen((dir / "stream.oui").string().c_str(), "rb")) {
      char buffer[4096];
      for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) source.append(buffer, n);
      std::fclose(f);
    }
    return source;
  };
  for (const auto& [folder, expected] : {std::pair<const char*, const char*>{"scenes", kFixturesLibraryId},
                                         {"scenes-upstream", kDefaultLibraryId}}) {
    int right = 0, count = 0;
    for (const auto& entry : fs::directory_iterator(root / folder)) {
      if (!entry.is_directory()) continue;
      ++count;
      const std::string got = pick(readScene(entry.path()));
      if (got == expected) ++right;
      else std::printf("  %s -> %s\n", entry.path().filename().string().c_str(), got.c_str());
    }
    check(count > 0 && right == count,
          std::string(folder) + ": " + std::to_string(right) + "/" + std::to_string(count) + " scenes use " + expected);
  }
  std::string e;
  check(libraries.forProgram("root = Stack([])", kFixturesLibraryId, false, e)->id == kFixturesLibraryId,
        "a recorded libraryId is honoured");
  Libraries forced(upstream->path, fixtures->path, fixtures->path);
  check(forced.forProgram("root = Stack([])", kDefaultLibraryId, false, e)->path == fixtures->path,
        "--library wins over the recorded id");

  std::printf("%s prompt_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
