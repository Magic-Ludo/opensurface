// The live conversation in a real Surface, and the renderer behaviour the system prompt relies on.
// Needs a display (DISPLAY=:99 with Xvfb). The model is a fake transport: no network.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Slider.H>

#include "client.hpp"
#include "conversation.hpp"
#include "library.hpp"
#include "openui_fltk.hpp"
#include "session.hpp"

using openui::json;
using namespace opensurface_cli;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}
static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static bool shows(const openui_fltk::Surface& surface, const std::string& text) {
  for (const auto& t : surface.visibleTexts())
    if (has(t, text)) return true;
  return false;
}

static bool click(openui_fltk::Surface& surface, int index = 0) {
  Fl_Widget* button = surface.findWidget("Button", index);
  if (button) button->do_callback();
  return button != nullptr;
}

// One program on screen, with the events its clicks emit.
struct Screen {
  Fl_Double_Window window{600, 600};
  openui::Stream stream;
  openui_fltk::Surface surface{&window, stream};
  std::vector<json> events;

  Screen(const HostLibrary& library, const std::string& program) : stream(library.lib) {
    window.end();
    surface.useLibrary(library.lib);
    surface.setQueryTools([](const std::string&, const json&, json& result) {
      result = json{{"percent", 5}};
      return true;
    });
    surface.hooks().hostEvent = [this](const json& e) { events.push_back(e); };
    surface.feed(program);
    surface.refresh(true);
  }
};

// A conversation whose model answers `replies` in order, in small pieces.
struct Chat {
  Fl_Double_Window window{600, 600};
  openui::Stream stream;
  openui_fltk::Surface surface{&window, stream};
  std::vector<std::string> replies;
  std::vector<std::vector<ChatMessage>> requests;
  Conversation conversation;
  LiveSession session{surface, stream, conversation};

  Chat(const HostLibraryPtr& library, std::vector<std::string> answers)
      : stream(library->lib),
        replies(std::move(answers)),
        conversation(
            "system",
            [this](const std::vector<ChatMessage>& messages, const std::function<void(std::string_view)>& onDelta,
                   std::string& err) {
              requests.push_back(messages);
              if (requests.size() > replies.size()) {
                err = "no more replies";
                return 1;
              }
              // "!fail:" = the transfer breaks after these fragments (an error event in the stream).
              std::string_view reply = replies[requests.size() - 1];
              const bool broken = reply.rfind("!fail:", 0) == 0;
              if (broken) reply.remove_prefix(6);
              for (std::size_t at = 0; at < reply.size(); at += 7) onDelta(reply.substr(at, 7));
              if (!broken) return 0;
              err = "the stream reported an error";
              return 6;
            },
            [library](const std::string& reply) {
              return replyErrors(library->lib, library->spec,
                                 promptOptionsFor(*library, json::object(), PromptMode::Live), reply);
            }) {
    window.end();
    surface.useLibrary(library->lib);
  }
};

int main() {
  if (!std::getenv("DISPLAY")) {
    std::printf("SKIP live_test: no DISPLAY\n");
    return 0;
  }
  const std::string root = OPENSURFACE_SOURCE_DIR;
  std::string err;
  const HostLibraryPtr library =
      loadHostLibrary(root + "/libraries/openui-default.library.json", kDefaultLibraryId, err);
  if (!library) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 1;
  }

  const std::string form =
      "$mail = \"\"\n$note = \"\"\n$pw = \"\"\n"
      "root = Stack([f])\n"
      "f = Form(\"signup\", btns, [a, b, c])\n"
      "btns = Buttons([Button(\"Send\", Action([@ToAssistant(\"Sent\")]))])\n"
      "a = FormControl(\"Mail\", Input(\"mail\", \"\", \"email\", {required: true, email: true}, $mail))\n"
      "b = FormControl(\"Note\", TextArea(\"note\", \"\", 2, {required: true}, $note))\n"
      "c = FormControl(\"Secret\", Input(\"pw\", \"\", \"password\", null, $pw))\n";

  // ── what the renderer does, as the prompt says ──
  {
    Screen s(*library, form);
    check(click(s.surface) && s.events.empty() && has(s.surface.lastActionError(), "validation-failed"),
          "renderer: an invalid Input blocks its form");
    s.surface.setBoundString("$mail", "a@b.co");
    click(s.surface);
    check(s.events.empty() && has(s.surface.lastActionError(), "validation-failed"),
          "renderer: rules on a TextArea block its form");
    s.surface.setBoundString("$note", "my note");
    click(s.surface);
    check(s.events.size() == 1, "renderer: a valid TextArea lets its form be submitted");
    if (s.events.size() == 1) {
      const json fields = s.events[0].value("formState", json::object()).value("signup", json::object());
      check(fields.contains("mail") && fields.contains("note") && has(fields.dump(), "my note"),
            "renderer: a form's state holds its TextArea value");
    }
  }
  {
    Screen s(*library, "root = Stack([Button(\"Tell me more\")])\n");
    click(s.surface);
    check(s.events.size() == 1 && s.events[0].value("humanFriendlyMessage", "") == "Tell me more",
          "renderer: a Button without action sends its label");
  }
  {
    Screen s(*library,
             "q = Query(\"system.cpu\", {}, {})\nroot = Stack([Button(\"R\", Action([@Run(q), @ToAssistant(\"ran\")]))])\n");
    click(s.surface);
    check(s.events.size() == 1 && s.surface.lastActionError().empty(), "renderer: @Run reads a Query again");
  }
  {
    // A fenced answer is unwrapped before it is fed, so the typed state survives it.
    Screen s(*library, "```openui\n" + form + "```\n");
    // Every field is valid, so the submission can only succeed if the typed state was kept.
    s.surface.setBoundString("$mail", "a@b.co");
    s.surface.setBoundString("$note", "my note");
    click(s.surface);
    check(s.events.size() == 1, "renderer: a fenced program keeps the typed state");
    if (s.events.size() == 1) {
      const json fields = s.events[0].value("formState", json::object()).value("signup", json::object());
      check(has(fields.dump(), "a@b.co") && has(fields.dump(), "my note"),
            "renderer: the values typed in a fenced program are submitted");
    }
  }

  // ── the conversation ──
  {
    const std::string next = "root = Stack([t])\nt = TextContent(\"second answer\")\n";
    Chat chat(library, {"Here is the form.\n```openui\n" + form + "```\n", next});
    const auto first = chat.session.ask("sign me up");
    check(first.code == 0 && first.errors.empty() && shows(chat.surface, "Mail"), "first turn renders");
    chat.surface.setBoundString("$mail", "a@b.co");
    chat.surface.setBoundString("$note", "my note");
    chat.surface.setBoundString("$pw", "s3cret-pw");
    check(click(chat.surface) && chat.session.pending(), "@ToAssistant of a fenced answer is pending");
    const auto second = chat.session.runPending();
    check(second.code == 0 && shows(chat.surface, "second answer") && !chat.session.pending(),
          "it is sent as the next turn and its answer replaces the screen");
    check(chat.requests.size() == 2 && chat.requests[1].size() == 4, "the second request holds the history");
    if (chat.requests.size() == 2 && chat.requests[1].size() == 4) {
      const std::string& turn = chat.requests[1][3].content;
      check(chat.requests[1][1].content == "sign me up" && chat.requests[1][2].role == "assistant",
            "history: the first question and answer");
      check(turn.rfind("Sent\ncontext and form values = [\"User clicked: Sent\"", 0) == 0, "action turn format");
      check(has(turn, "a@b.co") && has(turn, "my note"), "form values are sent, TextArea included");
      bool leaked = false;
      for (const auto& m : chat.requests[1]) leaked = leaked || has(m.content, "s3cret-pw");
      check(!leaked && !has(turn, "\"pw\"") && !has(turn, "$pw"), "the password is not sent");
    }
  }
  {
    // A multi-step form: the password field leaves the screen before the step
    // that talks to the model. Nothing of it may reach the fake model.
    const std::string wizard =
        "$pw = \"\"\n$copy = \"\"\n$step = 0\n"
        "root = Stack([$step == 0 ? f : g])\n"
        "f = Form(\"login\", Buttons([Button(\"Keep\", Action([@Set($copy, $pw), @Set($step, 1), "
        "@ToAssistant(\"kept\")]))]), [p])\n"
        "p = FormControl(\"Password\", Input(\"pass\", \"\", \"password\", null, $pw))\n"
        "g = Stack([t, Buttons([Button(\"Tell\", Action([@ToAssistant(\"Tell\")]))])])\n"
        "t = TextContent(\"second step\")\n";
    Chat chat(library, {wizard, "root = Stack([])\n"});
    check(chat.session.ask("sign me up").code == 0, "multi-step form: first step renders");
    chat.surface.setBoundString("$pw", "multi-step-secret");
    check(click(chat.surface) && shows(chat.surface, "second step"),
          "multi-step form: the password step leaves the screen");
    check(click(chat.surface) && chat.session.pending(), "multi-step form: the second step talks to the model");
    check(chat.session.runPending().code == 0, "multi-step form: the second step is answered");
    check(chat.requests.size() == 2 && chat.requests[1].size() == 4,
          "multi-step form: the second request holds the history");
    if (chat.requests.size() == 2 && chat.requests[1].size() == 4) {
      const std::string& turn = chat.requests[1][3].content;
      bool leaked = false;
      for (const auto& m : chat.requests[1]) leaked = leaked || has(m.content, "multi-step-secret");
      check(has(turn, "Tell") && !leaked && !has(turn, "$pw") && !has(turn, "$copy"),
            "multi-step form: a password that left the screen is never sent");
    }
  }
  {
    // A click while nothing was typed, on an unfenced answer: no rebuild, the program is as streamed.
    Chat chat(library, {"root = Stack([b])\nb = Button(\"Again\")\n", "root = Stack([])\n"});
    chat.session.ask("go");
    check(click(chat.surface) && chat.session.pending(), "default action of an unfenced answer is pending");
  }
  {
    // The four choice and slider fields in one form: a failing rule blocks the
    // submission, then the picked and default values reach the model in formState.
    const std::string prefs =
        "$topics = null\n$meal = null\n$notify = null\n$level = null\n"
        "root = Stack([f])\n"
        "f = Form(\"prefs\", btns, [a, b, c, d])\n"
        "btns = Buttons([Button(\"Send\", Action([@ToAssistant(\"Prefs sent\")]))])\n"
        "a = FormControl(\"Topics\", CheckBoxGroup(\"topics\", [CheckBoxItem(\"UI\", \"\", \"ui\"), "
        "CheckBoxItem(\"Tools\", \"\", \"tools\")], {required: true}, $topics))\n"
        "b = FormControl(\"Meal\", RadioGroup(\"meal\", [RadioItem(\"All\", \"\", \"all\"), "
        "RadioItem(\"Veg\", \"\", \"veg\")], \"veg\", null, $meal))\n"
        "c = FormControl(\"Notify\", SwitchGroup(\"notify\", [SwitchItem(\"Changes\", \"\", \"changes\", true), "
        "SwitchItem(\"News\", \"\", \"news\")], \"clear\", $notify))\n"
        "d = FormControl(\"Level\", Slider(\"level\", \"continuous\", 0, 10, 1, [2], \"Level\", {min: 5}, $level))\n";
    Chat chat(library, {prefs, "root = Stack([])\n"});
    check(chat.session.ask("my preferences").code == 0 && shows(chat.surface, "Topics"),
          "choice and slider form: renders");
    click(chat.surface);
    check(!chat.session.pending() && has(chat.surface.lastActionError(), "validation-failed"),
          "choice and slider form: an unsatisfied rule blocks the submission");
    if (auto* box = static_cast<Fl_Button*>(chat.surface.findWidget("CheckBoxItem", 0))) {
      box->value(1);
      box->do_callback();
    }
    if (auto* panel = chat.surface.findWidget("Slider", 0)) {
      if (auto* slider = static_cast<Fl_Slider*>(panel->as_group()->child(1))) {
        slider->value(7);
        slider->do_callback();
      }
    }
    click(chat.surface);
    check(chat.session.pending(), "choice and slider form: satisfied rules let the submission out");
    check(chat.session.runPending().code == 0, "choice and slider form: the answer is accepted");
    check(chat.requests.size() == 2 && chat.requests[1].size() == 4,
          "choice and slider form: the second request holds the history");
    if (chat.requests.size() == 2 && chat.requests[1].size() == 4) {
      const std::string& turn = chat.requests[1][3].content;
      const std::string marker = "context and form values = ";
      const std::size_t at = turn.find(marker);
      json fields;
      if (at != std::string::npos) fields = json::parse(turn.substr(at + marker.size()))[1]["prefs"];
      check(fields.value("topics", json::object()).value("value", json()) == json({{"ui", true}, {"tools", false}}),
            "choice and slider form: the boxes reach the model as a {name: bool} record");
      check(fields.value("meal", json::object()).value("value", json()) == json("veg"),
            "choice and slider form: the radio default reaches the model as a string");
      check(fields.value("notify", json::object()).value("value", json()) ==
                json({{"changes", true}, {"news", false}}),
            "choice and slider form: the switches reach the model as a {name: bool} record");
      check(fields.value("level", json::object()).value("value", json()) == json::array({7}),
            "choice and slider form: the slider reaches the model as a list of numbers");
    }
    bool defaultsInState = false;
    for (const auto& [name, value] : chat.stream.snapshot().state)
      if ((name == "$meal" || name == "$notify") && !value.isNull()) defaultsInState = true;
    check(!defaultsInState, "choice and slider form: displayed defaults are not written to the state");
  }

  // ── a reply that breaks in mid-stream is not left on screen as an answer ──
  {
    const std::string good = "root = Stack([t])\nt = TextContent(\"Good answer\")\n";
    const std::string half = "!fail:root = Stack([t])\nt = TextContent(\"Half an answer\")\n";
    Chat chat(library, {good, half});
    chat.session.ask("first");
    const auto failed = chat.session.ask("second");
    check(failed.code == 6 && !failed.err.empty(), "failed turn: the transport code and message are returned");
    check(shows(chat.surface, "Good answer") && !shows(chat.surface, "Half an answer"),
          "failed turn: the previous program is back, the partial one is gone");
  }
  {
    Chat chat(library, {"!fail:root = Stack([t])\nt = TextContent(\"Half an answer\")\n"});
    chat.session.ask("first");
    check(chat.surface.visibleTexts().empty(), "failed first turn: nothing partial stays on screen");
  }
  {
    // The repair attempt breaks: the first answer, which was received whole, is shown.
    Chat chat(library, {"root = Stack([t, missing])\nt = TextContent(\"Whole draft\")\n",
                        "!fail:root = Stack([t])\nt = TextContent(\"Half a repair\")\n"});
    const auto outcome = chat.session.ask("first");
    check(outcome.code == 0 && !outcome.err.empty() && outcome.attempts == 2, "failed repair: the turn stands");
    check(shows(chat.surface, "Whole draft") && !shows(chat.surface, "Half a repair"),
          "failed repair: the whole answer is shown, not the partial correction");
  }
  {
    // What the user typed comes back with the program; a password does not survive the reset.
    Chat chat(library, {form, "!fail:root = Stack([t])\nt = TextContent(\"Half an answer\")\n",
                        "root = Stack([])\n"});
    chat.session.ask("sign me up");
    chat.surface.setBoundString("$mail", "a@b.co");
    chat.surface.setBoundString("$note", "typed before the failure");
    chat.surface.setBoundString("$pw", "s3cret-pw");
    chat.session.ask("again");
    check(click(chat.surface) && chat.session.pending(), "failed turn: the restored form still submits");
    chat.session.runPending();
    check(chat.requests.size() == 3 && has(chat.requests[2].back().content, "typed before the failure"),
          "failed turn: the typed values are restored");
    bool leaked = false;
    if (chat.requests.size() == 3)
      for (const auto& m : chat.requests[2]) leaked = leaked || has(m.content, "s3cret-pw");
    check(!leaked, "failed turn: the password is still never sent");
  }

  std::printf("%s live_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
