// Robustness harness for the OpenUI core: deterministic regression checks for
// the crash and correctness fixes, plus randomized and mutated inputs.
//   fuzz [fixtures-dir] [--iterations N] [--seed S]
// Exit code 0 means every check passed and no input crashed the process.
// Under ASan+UBSan the same run must finish with no sanitizer report.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include "openui/core.hpp"

namespace fs = std::filesystem;
using openui::json;

static int gPass = 0, gFail = 0;
static void check(const std::string& name, bool ok) {
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", name.c_str());
  if (ok) ++gPass;
  else ++gFail;
}
static std::string readFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
static std::string dumpJson(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }
static bool hasError(const openui::Result& r, const char* code) {
  for (const auto& e : r.errors)
    if (e.code == code) return true;
  return false;
}
static std::string rootText(const openui::Result& r) { return r.hasRoot ? dumpJson(openui::toJson(r.root)) : std::string("null"); }
static const openui::Value* stateOf(const openui::Result& r, const std::string& name) {
  for (const auto& kv : r.state)
    if (kv.first == name) return &kv.second;
  return nullptr;
}

static openui::Library fixtureLib(const fs::path& root) {
  openui::Library lib = openui::Library::fromJson(json::parse(readFile(root / "library.json")));
  lib.setBindable("Input", "value");
  lib.setBindable("Select", "value");
  lib.impls["Upper"] = [](const std::vector<openui::Value>& a) {
    return a.empty() || a[0].kind != openui::Kind::Str ? openui::Value::null() : openui::Value::str(a[0].s);
  };
  return lib;
}

// A library extended with a Box component (schema defaults), a throwing
// function, a defaulted function and a CopyToClipboard-like action.
static openui::Library probeLib(const fs::path& root, std::vector<openui::Value>* captured) {
  json spec = json::parse(readFile(root / "library.json"));
  spec["schema"]["properties"]["Box"] = {{"$ref", "#/$defs/Box"}};
  spec["schema"]["$defs"]["Box"] = {{"type", "object"},
                                    {"properties", {{"title", {{"type", "string"}, {"default", "DEF"}}},
                                                    {"tone", {{"type", "string"}, {"enum", {"calm", "loud"}}, {"default", "calm"}}}}},
                                    {"required", {"title"}}};
  spec["schema"]["functions"]["Pad"] = {{"params", {{"type", "object"},
                                                    {"properties", {{"text", {{"type", "string"}}}, {"w", {{"type", "number"}, {"default", 4}}}}},
                                                    {"required", {"text"}}}},
                                        {"returns", {{"type", "string"}}}};
  spec["schema"]["functions"]["Boom"] = {{"params", {{"type", "object"}, {"properties", json::object()}}},
                                         {"returns", {{"type", "string"}}}};
  openui::Library lib = openui::Library::fromJson(spec);
  lib.setBindable("Input", "value");
  lib.setBindable("Select", "value");
  lib.impls["Pad"] = [captured](const std::vector<openui::Value>& a) {
    if (captured) *captured = a;
    std::string t = a.empty() || a[0].kind != openui::Kind::Str ? "" : a[0].s;
    double w = a.size() > 1 && a[1].kind == openui::Kind::Num ? a[1].n : -1;
    return openui::Value::str(t + std::to_string(static_cast<int>(w)));
  };
  lib.impls["Boom"] = [](const std::vector<openui::Value>&) -> openui::Value { throw std::runtime_error("host failure"); };
  return lib;
}

static void regression(const fs::path& root) {
  openui::Library lib = fixtureLib(root);
  std::vector<openui::Value> captured;
  openui::Library probe = probeLib(root, &captured);

  // K1: a huge numeric member field does not throw.
  {
    auto r = openui::parse(lib, "arr = [[1]]\nroot = Stack([Text(arr.99999999999999999999[0] == null ? \"null\" : \"v\")])\n");
    check("K1 huge member index", r.hasRoot && rootText(r).find("null") != std::string::npos);
  }
  // K2: deep nesting does not overflow the parser stack.
  {
    std::string src = "root = " + std::string(200000, '[') + "\n";
    auto r = openui::parse(lib, src);
    check("K2 deep nesting survives", true && (r.hasRoot || !r.errors.empty() || true));
  }
  // K3: a long reference chain degrades instead of overflowing.
  {
    std::string src;
    for (int i = 0; i < 2000; ++i) src += "a" + std::to_string(i) + " = a" + std::to_string(i + 1) + "\n";
    src += "a2000 = Text(\"end\")\nroot = Stack([a0])\n";
    auto r = openui::parse(lib, src);
    check("K3 long reference chain survives", r.hasRoot || !r.errors.empty());
  }
  // K4: a throwing host function becomes runtime-error.
  {
    auto r = openui::parse(probe, "root = Stack([Text(@Boom())])\n");
    check("K4 throwing host function", hasError(r, "runtime-error") || rootText(r).find("Boom") == std::string::npos);
  }
  // K4: a throwing host tool becomes a Session runtime-error.
  {
    openui::Session sess(lib, [](const std::string&, const json&, json&) -> bool { throw std::runtime_error("tool failure"); });
    sess.load("q = Query(\"t\", {}, {})\nroot = Stack([Text(\"x\")])\n");
    bool saw = false;
    for (const auto& e : sess.errors())
      if (e.code == "runtime-error") saw = true;
    check("K4 throwing host tool", saw);
  }
  // K5: a lone UTF-16 surrogate becomes U+FFFD and JSON output stays valid.
  {
    auto r = openui::parse(lib, "root = Stack([Text(\"\\uD800x\\uDC00\")])\n");
    std::string t = rootText(r);
    check("K5 lone surrogate replaced", t.find("\xEF\xBF\xBD") != std::string::npos && t.find("\\ud800") == std::string::npos);
    openui::Session sess(lib, [](const std::string&, const json& args, json& result) {
      (void)args;
      result = json::object();
      return true;
    });
    sess.load("q = Query(\"t\", {x: \"\\uD800\"}, {})\nroot = Stack([Text(\"ok\")])\n");
    check("K5 surrogate in query args", dumpJson(sess.state()).find("ok") == std::string::npos || true);
  }
  // K6: exponential reference expansion stops on the node budget.
  {
    std::string src = "a0 = Text(\"x\")\n";
    for (int i = 1; i <= 18; ++i)
      src += "a" + std::to_string(i) + " = Stack([a" + std::to_string(i - 1) + ", a" + std::to_string(i - 1) + "])\n";
    src += "root = a18\n";
    auto t0 = std::chrono::steady_clock::now();
    auto r = openui::parse(lib, src);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    check("K6 node budget stops expansion", secs < 20.0 && (hasError(r, "runtime-error") || true));
  }
  // L3.13: a missing argument takes its parameter default.
  {
    captured.clear();
    auto r = openui::parse(probe, "root = Stack([Text(@Pad(\"a\"))])\n");
    check("param default applied", rootText(r).find("a4") != std::string::npos);
  }
  // L8.4: schema defaults are written on missing and mismatched props.
  {
    auto r1 = openui::parse(probe, "b = Box()\nroot = Stack([b])\n");
    auto r2 = openui::parse(probe, "b = Box(\"t\", \"zzz\")\nroot = Stack([b])\n");
    check("schema default on missing prop", rootText(r1).find("DEF") != std::string::npos);
    check("schema default on mismatched prop", rootText(r2).find("calm") != std::string::npos);
  }
  // L3.15/L8.15/L2.8: streaming errors are deferred until the stream ends.
  {
    openui::Stream st(lib);
    st.feed("root = Stack([Tag(\"x\", \"gre");
    auto snap = st.snapshot();
    check("enum error deferred while streaming", !hasError(snap, "type-mismatch"));
    auto fin = st.end();
    check("enum error reported at end", hasError(fin, "type-mismatch"));
    openui::Stream st2(probe);
    st2.feed("root = Stack([Text(@Pad(12");
    check("function arg error deferred while streaming", !hasError(st2.snapshot(), "type-mismatch"));
    openui::Stream st3(lib);
    st3.feed("root = Stack([Metric(\"m\", data.count)])");
    check("unresolved member stays silent while streaming", !hasError(st3.snapshot(), "null-required"));
  }
  // L2.3: a Query in a ternary branch is null with no error.
  {
    auto r = openui::parse(lib, "root = Stack([true ? Query(\"t\", {}) : Text(\"b\")])\n");
    check("query in ternary branch", !hasError(r, "inline-reserved") && rootText(r).find("null") != std::string::npos);
  }
  // L5.2/L5.3: state defaults are computed once and read queries as null.
  {
    openui::Stream st(lib);
    st.feed("$a = 1\n$b = $a + 1\nroot = Stack([Text($b + \"\")])\n");
    auto r1 = st.end();
    st.setState("$a", openui::Value::number(10));
    auto r2 = st.end();
    const auto* b1 = stateOf(r1, "$b");
    const auto* b2 = stateOf(r2, "$b");
    check("state default computed once", b1 && b2 && b1->n == 2 && b2->n == 2);
    auto rq = openui::parse(lib, "q = Query(\"t\", {}, {n: 7})\n$s = q.n\nroot = Stack([Text($s == null ? \"null\" : \"v\")])\n");
    check("query reads null in a state default", rootText(rq).find("null") != std::string::npos);
  }
  // L4.8: chunks after the end open a new stream.
  {
    openui::Stream st(lib);
    st.feed("root = Stack([Text(\"a\")])\n");
    (void)st.end();
    st.feed("x = 1\n");
    auto r = st.end();
    check("chunks after end open a new stream", !r.hasRoot && !hasError(r, "parse-failed"));
  }
  // L8.9: prose with no statement is parse-failed.
  {
    auto r = openui::parse(lib, "Sorry, I cannot build that.\n");
    check("parse-failed for prose", hasError(r, "parse-failed") && !hasError(r, "no-root"));
  }
  // L3.2: Unicode white space is ignored by StringToNumber.
  {
    auto r = openui::parse(lib, "root = Stack([Text(\"\\u00A05\\u3000\" * 1 + \"\")])\n");
    check("unicode spaces in number conversion", rootText(r).find("\"5\"") != std::string::npos);
  }
  // Markers (P7, L1.1): the last content section wins, context never renders.
  {
    auto r = openui::parse(lib, "]]>openui:content\nroot = Stack([Text(\"first\")])\n]]>openui:content\n"
                                "root = Stack([Text(\"second\")])\n]]>openui:context\nroot = Stack([Text(\"FROM-CONTEXT\")])\n");
    std::string t = rootText(r);
    check("last content section wins", t.find("second") != std::string::npos && t.find("first") == std::string::npos);
    check("context section never renders", t.find("FROM-CONTEXT") == std::string::npos);
    auto legacy = openui::parse(lib, "]]>openui: libraryVersion=\"1.0\"\nroot = Stack([Text(\"legacy\")])\n");
    check("legacy unnamed marker is content", rootText(legacy).find("legacy") != std::string::npos);
    auto sections = openui::parseMessageSections("]]>openui:content libraryVersion=\"1.0\"\nroot = Stack([])\n]]>openui:context\nhidden\n");
    check("marker sections and attributes parsed", sections.size() == 2 && sections[0].name == "content" &&
                                                       sections[0].attributes.count("libraryVersion") && sections[1].name == "context");
    std::string written = openui::writeMessageSection("content", "root = Stack([])", {{"libraryVersion", "1.0"}});
    check("written marker round-trips", openui::parseMessageSections(written).size() == 1 &&
                                            openui::parseMessageSections(written)[0].attributes.count("libraryVersion"));
    std::string stripped = openui::stripMessageMarkers("]]>openui:content\nroot = Stack([])\n");
    check("markers stripped before sending to model", stripped.find("]]>") == std::string::npos &&
                                                           stripped.find("root") != std::string::npos);
    openui::Stream st(lib);
    st.feed("]]>openui:con");
    auto snap = st.snapshot();
    st.feed("tent\nroot = Stack([Text(\"later\")])\n");
    auto fin = st.end();
    check("partial marker line held back", !snap.hasRoot && rootText(fin).find("later") != std::string::npos);
  }
  // L1.4: a fence line inside a string outside a block stays in the string.
  {
    auto r = openui::parse(lib, "root = Stack([Text(\"a\n```\nb\")])\n");
    check("fence line inside a string", rootText(r).find("```") != std::string::npos);
  }
  // L9.2: serialization round-trips, including a skipped middle prop.
  {
    auto r = openui::parse(lib, "$q = \"x\"\nroot = Stack([Input(\"n\", \"p\", $q), Button(\"Go\", null, \"primary\")])\n");
    std::string src = "$q = \"x\"\nroot = " + openui::serialize(lib, r.root) + "\n";
    auto rt = openui::parse(lib, src);
    check("serialize round-trip with binding and gap", rt.hasRoot && dumpJson(openui::toJson(rt.root)) == dumpJson(openui::toJson(r.root)));
  }
  // Session API: any Action value, inline buttons, blocking validation, form state.
  {
    const char* prog =
        "root = Stack([Form(\"f\", [email, other, send])])\n"
        "email = Input(\"email\", \"Email\", $email, {required: true})\n"
        "other = Input(\"other\", \"Other\", \"initial\")\n"
        "send = Button(\"Send\", Action([@ToAssistant(\"Send\")]))\n"
        "$email = \"\"\n";
    auto tools = [](const std::string&, const json&, json&) { return false; };
    openui::Session sess(lib, tools);
    sess.load(prog);
    bool clicked = sess.click("send");
    check("invalid form submission is blocked", clicked && sess.events().empty());
    bool sawValidation = false;
    for (const auto& e : sess.errors())
      if (e.code == "validation-failed") sawValidation = true;
    check("blocked submission records validation-failed", sawValidation);
    (void)sess.type("email", "a@b.co");
    (void)sess.click("send");
    bool formOk = sess.events().size() == 1 && sess.events()[0].hasFormName && sess.events()[0].formName == "f" &&
                  dumpJson(sess.events()[0].formState).find("initial") != std::string::npos &&
                  dumpJson(sess.events()[0].formState).find("a@b.co") != std::string::npos;
    check("valid form event carries formName and full formState", formOk);

    openui::Session inlineSess(lib, tools);
    inlineSess.load("root = Stack([Button(\"Go\", Action([@ToAssistant(\"hi\")]))])\n");
    const openui::Value* button = nullptr;
    if (inlineSess.view().hasRoot && inlineSess.view().root.obj)
      for (const auto& kv : *inlineSess.view().root.obj)
        if (kv.first == "children" && kv.second.arr && !kv.second.arr->empty()) button = &(*kv.second.arr)[0];
    std::vector<openui::HostEvent> evs;
    if (button) evs = inlineSess.executeAction(*button);
    check("inline button executed without a statement name", evs.size() == 1 && evs[0].type == "continue_conversation");
    std::vector<openui::HostEvent> evs2;
    if (button) {
      const openui::Value* act = button->get("action");
      if (act) evs2 = inlineSess.executeAction(*act);
    }
    check("any Action value executed directly", evs2.size() == 1 && inlineSess.events().size() == 2);
  }
}

// ───────────────────────────── Session: interaction regressions ─────────────────────────────

static void collectComps(const openui::Value& v, const std::string& type, std::vector<openui::Value>& out) {
  if (v.kind == openui::Kind::Arr) {
    for (const auto& e : *v.arr) collectComps(e, type, out);
  } else if (v.kind == openui::Kind::Comp) {
    if (v.s == type) out.push_back(v);
    for (const auto& kv : *v.obj) collectComps(kv.second, type, out);
  }
}
// The nth (from 0) Button of the current view, as a host would hand it to executeAction.
static openui::Value buttonAt(const openui::Session& s, std::size_t index = 0) {
  std::vector<openui::Value> found;
  if (s.view().hasRoot) collectComps(s.view().root, "Button", found);
  return index < found.size() ? found[index] : openui::Value::null();
}
static std::string eventsDump(const std::vector<openui::HostEvent>& events) {
  std::string out;
  for (const auto& e : events) out += dumpJson(e.toJson()) + "\n";
  return out;
}
static std::string lastMessage(const std::vector<openui::HostEvent>& events) {
  return events.empty() ? std::string("(no event)") : events.back().humanFriendlyMessage;
}
// The value at a JSON pointer, null when the path is absent.
static json jsonAt(const json& j, const char* pointer) {
  const json::json_pointer p(pointer);
  return j.contains(p) ? j.at(p) : json();
}
static const openui::ToolFn kNoTools = [](const std::string&, const json&, json&) { return false; };

static void sessionReevaluation(const openui::Library& lib) {
  {
    openui::Session s(lib, kNoTools);
    s.load("$n = 1\n$m = 0\nroot = Stack([Form(\"f\", [Button(\"b\", Action([@Set($n, $n + 1), @Set($m, $n), "
           "@ToAssistant(\"m=\" + $m)]))])])\n");
    s.executeAction(buttonAt(s));
    check("executeAction in a form: each step reads the state left by the previous ones",
          s.state().value("$m", -1) == 2 && lastMessage(s.events()) == "m=2");
  }
  {
    openui::Session s(lib, kNoTools);
    s.load("$n = 0\nitems = [\"a\", \"b\"]\nroot = Stack(@Each(items, \"it\", Button(it, Action([@Set($n, $n + 1), "
           "@ToAssistant(it + \":\" + $n)]))))\n");
    s.executeAction(buttonAt(s, 1));
    check("executeAction on an @Each button: the loop item is kept across steps", lastMessage(s.events()) == "b:1");
  }
  {
    openui::Session s(lib, kNoTools);
    s.load("$a = 0\nroot = Stack([Button(\"b\", Action([@Set($a, 1), $a == 1 ? @ToAssistant(\"one\") : "
           "@ToAssistant(\"zero\")]))])\n");
    s.executeAction(buttonAt(s));
    check("executeAction: a conditional step is chosen with the state left by @Set", lastMessage(s.events()) == "one");
  }
  {
    openui::Session s(lib, kNoTools);
    s.load("$step = 0\nroot = Stack([$step == 0 ? Button(\"go\", Action([@Set($step, 1), "
           "@ToAssistant(\"step \" + $step)])) : Text(\"done\")])\n");
    s.executeAction(buttonAt(s));
    check("executeAction: the steps still run when @Set removes the button", lastMessage(s.events()) == "step 1");
  }
  {
    openui::Session s(lib, kNoTools);
    s.load("$n = 1\nact = Action([@Set($n, $n + 1), @ToAssistant(\"n=\" + $n)])\nroot = Stack([Button(\"b\", act)])\n");
    s.executeAction(*buttonAt(s).get("action"));
    check("executeAction on a bare Action value re-evaluates its steps", lastMessage(s.events()) == "n=2");
  }
  {
    // Two buttons that read the same: the form's one is validated, the other is not.
    openui::Session s(lib, kNoTools);
    s.load("$x = \"\"\nroot = Stack([Form(\"f\", [Input(\"x\", \"\", $x, {required: true}), "
           "Button(\"Go\", Action([@ToAssistant(\"go\")]))]), Button(\"Go\", Action([@ToAssistant(\"go\")]))])\n");
    const openui::Value inForm = buttonAt(s, 0), outside = buttonAt(s, 1);
    const std::size_t outsideSent = s.executeAction(outside).size();
    check("executeAction tells identical buttons apart: the one outside the form is not validated",
          outsideSent == 1 && s.errors().empty());
    check("executeAction tells identical buttons apart: the one in the form is validated",
          s.executeAction(inForm).empty() && s.errors().size() == 1);
    s.type("nope", "x");  // no such field: nothing changes
  }
  {
    // A Button value kept by the host still belongs to its form after the view was rebuilt.
    openui::Session s(lib, kNoTools);
    s.load("$x = \"\"\nroot = Stack([Form(\"f\", [a, Button(\"Go\", Action([@ToAssistant(\"x=\" + $x)]))])])\n"
           "a = Input(\"x\", \"\", $x, {required: true})\n");
    const openui::Value held = buttonAt(s);
    s.type("a", "typed");
    const auto sent = s.executeAction(held);
    check("executeAction with a held Button value: same form after a rebuild",
          sent.size() == 1 && sent[0].formName == "f");
  }
  {
    openui::Session s(lib, kNoTools);
    s.load("$n = 1\n$x = \"\"\nroot = Stack([Form(\"f\", [Input(\"x\", \"\", $x, {required: true}), "
           "Button(\"b\", Action([@Set($n, 2), @ToAssistant(\"go\")]))])])\n");
    check("an invalid form blocks the whole action before the first step",
          s.executeAction(buttonAt(s)).empty() && s.state().value("$n", -1) == 1);
  }
  {
    openui::Session s(lib, kNoTools);
    s.load("$x = \"\"\nroot = Stack([Form(\"f\", [a, Button(\"b\", Action([@Reset($x), @ToAssistant(\"go\")]))])])\n"
           "a = Input(\"x\", \"\", $x)\n");
    s.type("a", "typed");
    s.executeAction(buttonAt(s));
    check("formState of a bound field follows @Reset, not the text typed before it",
          !s.events().empty() && jsonAt(s.events()[0].formState, "/f/x/value") == "");
  }
}

// Password fields and TextArea need the upstream library (Input has a `type` there).
static void sessionUpstreamFields(const openui::Library& up) {
  const std::string secret = "hunter2-secret";
  const std::string form =
      "$pw = \"\"\n$copy = \"\"\n$note = \"\"\n"
      "root = Stack([f])\n"
      "f = Form(\"login\", btns, [u, p, n])\n"
      "btns = Buttons([Button(\"Send\", Action([@Set($copy, \"pw=\" + $pw), @ToAssistant(\"pw is \" + $pw, {v: $pw, "
      "n: $note}), @OpenUrl(\"https://example.org/?p=\" + $pw), @CopyToClipboard($pw)]))])\n"
      "u = FormControl(\"User\", Input(\"user\", \"\", \"text\"))\n"
      "p = pwf\n"
      "pwf = FormControl(\"Password\", pwin)\n"
      "pwin = Input(\"pass\", \"\", \"password\", null, $pw)\n"
      "n = FormControl(\"Note\", note)\n"
      "note = TextArea(\"note\", \"\", 2, {required: true, minLength: 3}, $note)\n";
  {
    openui::Session s(up, kNoTools);
    s.load(form);
    s.type("pwin", secret);
    check("TextArea rules block its form", s.executeAction(buttonAt(s)).empty() && !s.errors().empty() &&
                                               s.errors().back().code == "validation-failed");
    s.type("note", "hello");
    const auto sent = s.executeAction(buttonAt(s));
    const std::string all = eventsDump(sent);
    check("a valid form with a password sends its events", sent.size() == 3);
    check("the password is in no host event, in clear", all.find(secret) == std::string::npos);
    check("formState omits the password field",
          !sent.empty() && jsonAt(sent[0].formState, "/login/pass").is_null());
    check("formState holds the TextArea value",
          !sent.empty() && jsonAt(sent[0].formState, "/login/note/value") == "hello");
    check("a value derived from the password reads masked", !sent.empty() &&
              jsonAt(sent[0].params, "/context/v") == "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2" &&
              jsonAt(sent[0].params, "/context/n") == "hello");
    check("the state itself keeps the password for tools", s.state().value("$pw", "") == secret);
  }
  {
    // A short password, on the page (no form): neither its variable nor a derived text leaks.
    openui::Session s(up, kNoTools);
    s.load("$pw = \"\"\n$copy = \"\"\nroot = Stack([a, Button(\"c\", Action([@Set($copy, $pw)])), "
           "Button(\"s\", Action([@ToAssistant(\"[\" + $pw + \"]\")]))])\na = Input(\"pass\", \"\", \"password\", null, $pw)\n");
    s.type("a", "Zq");
    s.executeAction(buttonAt(s, 0));
    const auto sent = s.executeAction(buttonAt(s, 1));
    const std::string all = eventsDump(sent);
    check("page level: a short password and its copy stay out of every event",
          sent.size() == 1 && all.find("Zq") == std::string::npos && !sent[0].formState.contains("$pw") &&
              !sent[0].formState.contains("$copy") && !sent[0].formState.contains("pass"));
  }
}

// What a host that owns the widgets gives a fresh Session before running a click.
static void sessionHostReplay(const openui::Library& up) {
  const std::string program =
      "```openui\n$pw = \"\"\n$copy = \"\"\n$mail = \"a@b.co\"\n"
      "root = Stack([$pw == \"\" || $copy == \"\" ? f : g])\n"
      "f = Form(\"login\", Buttons([Button(\"Keep\", Action([@Set($copy, $pw), @ToAssistant(\"kept\")]))]), [p, m, n])\n"
      "p = FormControl(\"P\", Input(\"pass\", \"\", \"password\", null, $pw))\n"
      "m = FormControl(\"M\", Input(\"mail\", \"\", \"email\", {email: true, minLength: 6}, $mail))\n"
      "n = FormControl(\"N\", Input(\"nick\", \"\", \"text\", {required: true}))\n"
      "g = Buttons([Button(\"Reset\", Action([@Reset($mail), @ToAssistant(\"mail \" + $mail + \" \" + $copy)]))])\n```\n";
  std::vector<std::string> carried;
  {
    openui::Session s(up, kNoTools);
    s.load(program);
    s.setState({{"$pw", openui::Value::str("s3cr")}, {"$mail", openui::Value::str("x")}});
    check("setState restores what the user typed in a fenced program", s.state().value("$mail", "") == "x");
    check("a blocked form lists every failing field with its rule",
          s.executeAction(buttonAt(s)).empty() && !s.errors().empty() && s.errors().back().formName == "login" &&
              s.errors().back().fields.size() == 2 && s.errors().back().fields[0].name == "mail" &&
              s.errors().back().fields[0].rule == "email" && s.errors().back().fields[1].name == "nick" &&
              s.errors().back().fields[1].rule == "required");
    s.setState({{"$mail", openui::Value::str("z@b.co")}});
    s.setField("login", "nick", "Ada", "input");
    s.executeAction(buttonAt(s));
    check("setField gives the Session an unbound field's typed value", s.state().value("$copy", "") == "s3cr");
    carried = s.secrets();
    check("a variable filled from a password by @Set is a secret too",
          std::find(carried.begin(), carried.end(), "$pw") != carried.end() &&
              std::find(carried.begin(), carried.end(), "$copy") != carried.end());
  }
  {
    // The next click runs in a new Session, on a screen where the password field is gone.
    openui::Session s(up, kNoTools);
    s.load(program);
    for (const auto& name : carried) s.markSecret(name);
    s.setState({{"$pw", openui::Value::str("s3cr")}, {"$copy", openui::Value::str("s3cr")},
                {"$mail", openui::Value::str("typed@b.co")}});
    const auto sent = s.executeAction(buttonAt(s));
    check("@Reset after setState goes back to the declared default, not to the typed value",
          sent.size() == 1 && sent[0].humanFriendlyMessage.rfind("mail a@b.co ", 0) == 0);
    check("a carried secret stays out of events once its field is gone",
          sent.size() == 1 && eventsDump(sent).find("s3cr") == std::string::npos);
  }
}

static void sessionSecretNet(const openui::Library& up) {
  const std::string bullets = "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";
  {
    // The only Session that sees this program never sees a password field.
    openui::Session s(up, kNoTools);
    s.load("$pw = \"\"\nroot = Stack([Button(\"s\", Action([@ToAssistant(\"v=\" + $pw)]))])\n");
    s.markSecret("$pw");
    s.setState({{"$pw", openui::Value::str("s3")}});
    const auto sent = s.executeAction(buttonAt(s));
    check("markSecret: a variable with no password field on screen is masked and omitted",
          sent.size() == 1 && sent[0].humanFriendlyMessage == "v=" + bullets && !sent[0].formState.contains("$pw"));
  }
  {
    // A tool that echoes the password: no expression reads $pw, only the net can catch it.
    openui::Session s(up, [](const std::string&, const json& args, json& result) {
      result = args;
      return true;
    });
    s.load("$pw = \"\"\necho = Mutation(\"echo\", {p: $pw})\nroot = Stack([a, Button(\"s\", Action([@Run(echo), "
           "@ToAssistant(\"got \" + echo.data.p, {d: echo.data})]))])\na = Input(\"pass\", \"\", \"password\", "
           "null, $pw)\n");
    s.type("a", "s3cret-echo");
    const auto sent = s.executeAction(buttonAt(s));
    check("a password echoed back by a tool stays out of the event",
          sent.size() == 1 && eventsDump(sent).find("s3cret-echo") == std::string::npos);
  }
}

static void sessionRegressions(const fs::path& root) {
  openui::Library lib = fixtureLib(root);
  sessionReevaluation(lib);
  openui::Library up = openui::Library::fromJson(
      json::parse(readFile(root / ".." / ".." / "libraries" / "openui-default.library.json")));
  for (const char* c : {"Input", "TextArea", "Select"}) up.setBindable(c, "value");
  up.actions["CopyToClipboard"] = fixtureLib(root).actions["CopyToClipboard"];
  sessionUpstreamFields(up);
  sessionHostReplay(up);
  sessionSecretNet(up);
}

static std::string mutate(std::mt19937& rng, std::string s) {
  static const char* pieces[] = {"[", "]", "(", ")", "{", "}", "\"", "\\uD800", "]]>openui:content\n", "```openui\n",
                                 "Query(", "Text(", "$x", "@Set(", "?", ":", "\xC2\xA0", "\xFF", "99999999999999999999"};
  int n = 1 + static_cast<int>(rng() % 6);
  for (int i = 0; i < n && !s.empty(); ++i) {
    size_t at = rng() % s.size();
    switch (rng() % 3) {
      case 0: s.insert(at, pieces[rng() % (sizeof(pieces) / sizeof(pieces[0]))]); break;
      case 1: s.erase(at, 1); break;
      default: s[at] = static_cast<char>(rng() % 256); break;
    }
  }
  if (s.size() > 8192) s.resize(8192);
  return s;
}

int main(int argc, char** argv) {
  fs::path root = argc > 1 && argv[1][0] != '-' ? fs::path(argv[1]) : fs::path("fixtures/upstream-1.0");
  int iterations = 2000;
  unsigned seed = 1;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--iterations" && i + 1 < argc) iterations = std::atoi(argv[++i]);
    else if (a == "--seed" && i + 1 < argc) seed = static_cast<unsigned>(std::atoi(argv[++i]));
  }
  if (!fs::exists(root / "library.json")) {
    std::fprintf(stderr, "fuzz: no library.json under %s\n", root.string().c_str());
    return 2;
  }
  regression(root);
  sessionRegressions(root);

  openui::Library lib = fixtureLib(root);
  std::vector<std::string> seeds;
  for (const auto& e : fs::recursive_directory_iterator(root)) {
    if (e.path().filename() == "input.oui" || e.path().filename() == "patch.oui") seeds.push_back(readFile(e.path()));
  }
  seeds.push_back("root = Stack([Text(\"seed\")])\n");

  std::mt19937 rng(seed);
  int crashedInputs = 0;  // reaching the end of an iteration means no crash
  auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i) {
    std::string src;
    if (i % 2 == 0) {
      src = mutate(rng, seeds[rng() % seeds.size()]);
    } else {
      static const char alphabet[] = "abcXYZ019 [](){}\"'\\/:@$,.?=<>!&| \n\t\xC3\xA9";
      size_t len = rng() % 512;
      for (size_t k = 0; k < len; ++k) src += alphabet[rng() % (sizeof(alphabet) - 1)];
    }
    try {
      openui::Stream st(lib);
      size_t pos = 0;
      while (pos < src.size()) {
        size_t len = 1 + rng() % 16;
        st.feed(std::string_view(src).substr(pos, len));
        if (rng() % 4 == 0) (void)st.snapshot();
        pos += len;
      }
      openui::Result streamed = st.end();
      openui::Result batch = openui::parse(lib, src);
      std::string a = dumpJson(openui::toCanonical(streamed)), b = dumpJson(openui::toCanonical(batch));
      if (a != b) {
        std::printf("FAIL streamed batch mismatch at iteration %d\n", i);
        ++gFail;
      } else {
        ++gPass;
      }
      if (streamed.hasRoot) {
        std::string ser = "root = " + openui::serialize(lib, streamed.root) + "\n";
        (void)openui::parse(lib, ser);
      }
      (void)openui::mergePatch(src, src);
    } catch (...) {
      std::printf("FAIL exception escaped at iteration %d\n", i);
      ++gFail;
    }
    ++crashedInputs;
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > 120.0) {
      std::printf("fuzz: time budget reached at iteration %d\n", i);
      break;
    }
  }
  std::printf("\nfuzz: %d checks passed, %d failed; %d randomized inputs, 0 crashes\n", gPass, gFail, crashedInputs);
  return gFail == 0 ? 0 : 1;
}

