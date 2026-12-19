#include "client.hpp"

#include <algorithm>
#include <cstdlib>

#include "../host/modules.hpp"
#include "components/component.hpp"
#include "config.hpp"
#include "pin.hpp"
#include "theme.hpp"

namespace opensurface_cli {
namespace {

using openui::json;

// Lines of scenes/*/stream.oui (only the `root` lines are shortened): test_edit.py checks that they
// are still there and that each example is a clean program.
const char* const kFixturesExamples[] = {
    R"oui(root = Stack([header, services], "column")
header = Stack([Text("System monitor", "heading"), Tag("Online", "green")], "row")
services = Table([svc, state, uptime])
svc = Col("Service", ["nginx", "postgres", "redis", "worker"])
state = Col("Status", ["active", "active", "active", "stopped"])
uptime = Col("Uptime (days)", [42, 42, 17, 0]))oui",
    R"oui($amount = "100"
$currency = "USD"
root = Card("Converter", [Input("amount", "Amount in euros", $amount), Select("currency", [usd, gbp], $currency), out])
usd = SelectItem("USD", "US dollar")
gbp = SelectItem("GBP", "Pound sterling")
rate = $currency == "USD" ? 1.08 : ($currency == "GBP" ? 0.85 : 0.94)
result = @Round($amount * rate, 2)
out = Text("= " + result + " " + $currency, "heading"))oui",
    R"oui($kind = "idea"
root = Card("Your feedback matters", [Form("feedback", [Input("name", "Your name"), Select("kind", [idea, bug], $kind), Button("Send", @Set($sent, true), "primary")]), status])
idea = SelectItem("idea", "An idea")
bug = SelectItem("bug", "A problem")
status = $sent ? Tag("Thanks, it is sent", "green") : Text("All fields are optional"))oui",
    R"oui(root = Stack([summary, Table([title, status])], "column")
summary = Stack([Metric("Total", @Count(titles)), Metric("Done", @Count(@Filter(statuses, "", "==", "done"))), Metric("Days left", @Sum(left))], "row")
titles = ["Parser", "FLTK rendering", "Demo mode", "Video"]
statuses = ["done", "done", "in progress", "to do"]
left = [0, 0, 2, 3]
title = Col("Task", titles)
status = Col("Status", statuses))oui",
};

bool hasTool(const PromptOptions& o, const char* name) {
  for (const auto& t : o.tools)
    if (t.name == name) return true;
  return false;
}

std::vector<std::string> defaultLibraryExamples(const PromptOptions& o) {
  std::vector<std::string> out;
  out.push_back(R"oui(root = Stack([header, chart, table])
header = CardHeader("Weekly visits", "Last five days")
chart = BarChart(days, [visits])
table = Table([Col("Day", days), Col("Visits", counts, "number")])
visits = Series("Visits", counts)
days = ["Mon", "Tue", "Wed", "Thu", "Fri"]
counts = [120, 180, 150, 210, 170])oui");
  const std::string action = o.client.toAssistant ? R"oui(Button("Plan it", @ToAssistant("Plan this trip"), "primary"))oui"
                                                  : R"oui(Button("Clear", @Reset($city), "secondary"))oui";
  out.push_back(R"oui($city = "Lyon"
root = Card([title, form, summary])
title = CardHeader("Trip")
form = Form("trip", buttons, [cityField])
buttons = Buttons([send])
send = )oui" + action +
                R"oui(
cityField = FormControl("City", Input("city", "Where to?", "text", null, $city))
summary = TextContent("Destination: " + $city))oui");
  if (o.toolCalls && hasTool(o, "system.memory"))
    out.push_back(R"oui(root = Card([title, usage])
mem = Query("system.memory", {}, {percent: 0}, 2)
title = CardHeader("Memory")
usage = TextContent("" + @Round(mem.percent, 1) + " % used", "large-heavy"))oui");
  return out;
}

ClientFeatures featuresFor(const openui::Library& lib, PromptMode mode) {
  ClientFeatures f;
  const auto& registry = openui_fltk::components::registry();
  for (const auto& [name, spec] : lib.components)
    if (registry.knows(name)) f.components.insert(name);
  if (f.components.empty()) f.components.insert("");  // none drawn: an empty set would mean "all"
  // The renderer writes back the value of these only (Surface::onInput / onChoice / onValue).
  // Choice groups and Slider hold {name: bool} records, a string and a list of numbers; a
  // displayed default is not written to the state, but it is part of formState.
  f.allBindings = false;
  f.writableBindings = {"Input", "TextArea", "Select", "CheckBoxGroup", "RadioGroup", "SwitchGroup", "Slider"};
  f.ignoredProps = {"Tag.icon", "BarChart.stackGroups"};
  f.descriptions = {{"Callout", "Callout banner. Hidden while `visible` is false."}};
  f.allCustom = false;
  for (const auto& [name, fn] : lib.impls) f.customFunctions.insert(name);
  f.customActions = {"CopyToClipboard"};
  // Surface::runAction runs every step in openui::Session (live_test.cpp checks these against it).
  // The Session knows Input, TextArea, Select, CheckBoxGroup, RadioGroup and Slider as the fields
  // of a form: their rules are enforced, a failed rule is explained next to its field, and a field
  // without a $binding is still sent and validated. SwitchGroup has no rules prop.
  for (const auto& [name, component] : lib.components)
    if (name != "Input" && name != "TextArea" && name != "Select" && name != "CheckBoxGroup" &&
        name != "RadioGroup" && name != "Slider")
      f.ignoredProps.insert(name + ".rules");
  f.toAssistant = mode == PromptMode::Live;
  f.runAndMutations = true;
  f.formRules = true;
  f.fieldErrorsShown = true;
  f.unboundFieldsSent = true;
  f.buttonDefaultAction = mode == PromptMode::Live;  // pin and run have no conversation
  return f;
}

std::string llmSetting(const json& config, const char* env, const char* key) {
  const char* v = std::getenv(env);
  if (v && *v) return {};  // runLive reads the environment itself
  if (config.is_object() && config.contains("llm") && config["llm"].is_object() && config["llm"].contains(key) &&
      config["llm"][key].is_string())
    return config["llm"][key].get<std::string>();
  return {};
}

}  // namespace

PromptOptions promptOptionsFor(const HostLibrary& library, const json& config, PromptMode mode) {
  PromptOptions o;
  o.client = featuresFor(library.lib, mode);
  for (const auto& t : opensurface::host::configuredTools(config))
    o.tools.push_back({t.name, t.result, t.arguments, t.mutation});
  o.toolCalls = !o.tools.empty();
  o.client.mutations = std::any_of(o.tools.begin(), o.tools.end(), [](const auto& tool) { return tool.mutation; });
  o.bindings = true;
  o.editMode = mode == PromptMode::Edit;
  if (library.id == kFixturesLibraryId)
    o.examples.assign(std::begin(kFixturesExamples), std::end(kFixturesExamples));
  else if (library.id == kDefaultLibraryId)
    o.examples = defaultLibraryExamples(o);
  return o;
}

std::string systemPromptFor(const HostLibrary& library, const json& config, PromptMode mode) {
  return buildSystemPrompt(library.spec, promptOptionsFor(library, config, mode));
}

json userConfig() {
  const std::string dir = configDir();
  return dir.empty() ? defaultConfigJson() : loadConfigJson(dir);
}

openui::ToolFn toolsFor(const json& config) { return opensurface::host::makeConfiguredToolFn(config); }

void applyConfiguredScale(const json& config) {
  const char* env = std::getenv("OPENSURFACE_SCALE");
  if (openui_fltk::scaleOverride() > 0 || (env && *env)) return;
  if (config.is_object() && config.contains("display") && config["display"].is_object() &&
      config["display"].contains("scale") && config["display"]["scale"].is_number()) {
    const double s = config["display"]["scale"].get<double>();
    if (s >= 0.5 && s <= 8) openui_fltk::setScaleOverride(s);
  }
}

bool configuresLightTheme(const json& config) {
  return config.is_object() && config.contains("display") && config["display"].is_object() &&
         config["display"].contains("theme") && config["display"]["theme"] == "light";
}

LiveConfig liveConfigFor(const json& config) {
  auto header = [&](const char* key) -> std::string {
    if (config.is_object() && config.contains("llm") && config["llm"].is_object() && config["llm"].contains(key) &&
        config["llm"][key].is_string())
      return config["llm"][key].get<std::string>();
    return {};
  };
  return LiveConfig{llmSetting(config, kApiUrlEnv, "url"), llmSetting(config, kModelEnv, "model"),
                    header("referer"), header("title"), idleTimeoutOf(config)};
}

}  // namespace opensurface_cli
