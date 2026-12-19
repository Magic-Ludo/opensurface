// Conversation history, the single repair turn, what is sent back to the model, and the action turn.
// No display, no network.
#include <cstdio>
#include <string>
#include <vector>

#include "client.hpp"
#include "conversation.hpp"
#include "library.hpp"

using openui::json;
using namespace opensurface_cli;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}
static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

struct Turn {
  std::string reply;
  int code = 0;
};

struct Fake {
  std::vector<Turn> turns;
  std::vector<std::vector<ChatMessage>> requests;
  Conversation::Transport transport() {
    return [this](const std::vector<ChatMessage>& messages, const std::function<void(std::string_view)>& onDelta,
                  std::string& err) {
      requests.push_back(messages);
      const Turn turn = requests.size() <= turns.size() ? turns[requests.size() - 1] : Turn{"", 9};
      for (std::size_t at = 0; at < turn.reply.size(); at += 5) onDelta(std::string_view(turn.reply).substr(at, 5));
      if (turn.code != 0) err = "transport failed";
      return turn.code;
    };
  }
};

int main() {
  const std::string root = OPENSURFACE_SOURCE_DIR;
  std::string err;
  const HostLibraryPtr library =
      loadHostLibrary(root + "/libraries/openui-default.library.json", kDefaultLibraryId, err);
  if (!library) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 1;
  }
  const PromptOptions options = promptOptionsFor(*library, json::object(), PromptMode::Live);
  auto verify = [&](const std::string& reply) { return replyErrors(library->lib, library->spec, options, reply); };
  auto codes = [&](const std::string& reply) { return errorSummary(verify(reply)); };

  const std::string good = "root = Stack([t])\nt = TextContent(\"one\")\n";
  const std::string better = "root = Stack([t])\nt = TextContent(\"two\")\n";
  const std::string bad = "root = Stack([t, x])\nt = TextContent(\"SECRET-VALUE\")\n";

  // ── errors of a reply ──
  check(verify(good).empty(), "a clean reply has no error");
  check(has(codes(bad), "unresolved-reference (x)"), "a missing statement is reported");
  check(has(codes("t = TextContent(\"no root\")\n"), "no-root"), "a missing root is reported");
  check(has(codes("root = Stack([t])\nt = TextContent(\"cut"), "incomplete"), "a cut-off program is reported");
  check(has(codes("root = Stack([i])\ni = Image(\"a\", \"https://example.org/a.png\")\n"), "unsupported-component"),
        "a component that is not drawn is reported");
  check(has(codes("q = Query(\"files.read\", {}, {})\nroot = Stack([t])\nt = TextContent(q.x)\n"), "tool-not-found"),
        "a tool this host does not have is reported");
  const json errors = json(verify(bad));
  check(!errors.empty() && errors[0].value("source", "") == "parser" && errors[0].value("statementId", "") == "x" &&
            errors[0].contains("message") && !has(errors.dump(), "SECRET-VALUE"),
        "errors have the 8.3 shape and hold no value of the program");
  const json undrawn = json(verify("root = Stack([i])\ni = Image(\"a\", \"https://example.org/a.png\")\n"));
  check(!undrawn.empty() && has(undrawn[0].value("hint", ""), "Available components: ") &&
            !has(undrawn[0].value("hint", ""), "Image"),
        "the hint lists what can be drawn");

  // ── history ──
  {
    Fake fake{{{good}, {better}}, {}};
    Conversation c("SYSTEM", fake.transport(), verify);
    const auto a = c.ask("first", {});
    const auto b = c.ask("second", {});
    check(a.code == 0 && b.code == 0 && a.attempts == 1 && b.attempts == 1, "two turns");
    check(fake.requests[0].size() == 2 && fake.requests[1].size() == 4 && fake.requests[1][0].content == "SYSTEM" &&
              fake.requests[1][1].content == "first" && fake.requests[1][2].content == good &&
              fake.requests[1][3].content == "second",
          "the second turn carries the first question and answer");
    check(c.history().size() == 4, "history holds both turns");
  }

  // ── one repair turn ──
  {
    Fake fake{{{bad}, {good}, {better}}, {}};
    Conversation c("SYSTEM", fake.transport(), verify);
    int repairs = 0;
    Conversation::View view;
    view.repairing = [&](const std::vector<json>&) { ++repairs; };
    const auto a = c.ask("first", view);
    check(a.attempts == 2 && a.errors.empty() && repairs == 1 && fake.requests.size() == 2, "one correction is asked");
    const auto& retry = fake.requests[1];
    check(retry.size() == 4 && retry[2].role == "assistant" && retry[2].content == bad && retry[3].role == "user" &&
              has(retry[3].content, "That answer had errors:") && has(retry[3].content, "unresolved-reference"),
          "it holds the faulty answer and the structured errors");
    check(c.history().size() == 2 && c.history()[1].content == good, "only the accepted answer is remembered");
  }
  {
    Fake fake{{{bad}, {bad}, {good}}, {}};
    Conversation c("SYSTEM", fake.transport(), verify);
    const auto a = c.ask("first", {});
    check(a.attempts == 2 && !a.errors.empty() && fake.requests.size() == 2, "never a second correction");
  }
  {
    Fake fake{{{bad}, {"", 4}}, {}};
    Conversation c("SYSTEM", fake.transport(), verify);
    const auto a = c.ask("first", {});
    check(a.code == 0 && !a.errors.empty() && c.history().size() == 2 && c.history()[1].content == bad,
          "a failed correction keeps the first answer");
  }
  {
    Fake fake{{{"", 7}, {good}}, {}};
    Conversation c("SYSTEM", fake.transport(), verify);
    const auto a = c.ask("first", {});
    check(a.code == 7 && !a.err.empty() && c.history().empty(), "a failed request is not remembered");
  }
  {
    Fake fake{{{""}, {""}, {good}}, {}};
    Conversation c("SYSTEM", fake.transport(), verify);
    c.ask("first", {});
    check(c.history().size() == 2 && !c.history()[1].content.empty(), "no empty message in the history");
  }
  {
    const std::string huge = good + "// " + std::string(kMaxReplyBytes, 'x') + "\n";
    Fake fake{{{huge}, {good}}, {}};
    Conversation c("SYSTEM", fake.transport(), verify);
    std::size_t shown = 0;
    Conversation::View view;
    view.delta = [&](std::string_view d) { shown += d.size(); };
    const auto a = c.ask("first", view);
    check(shown <= kMaxReplyBytes + good.size() && a.attempts == 2, "a reply is bounded");
  }
  {
    const std::string long1 = good + "// " + std::string(100 * 1024, 'x') + "\n";
    Fake fake{{{long1}, {long1}, {long1}, {good}}, {}};
    Conversation c("SYSTEM", fake.transport(), verify);
    for (const char* q : {"a", "b", "c", "d"}) c.ask(q, {});
    std::size_t sent = 0;
    for (const auto& m : fake.requests[3]) sent += m.content.size();
    check(sent < kMaxHistoryBytes + 1024 && fake.requests[3][1].role == "user" && fake.requests[3][1].content != "a",
          "old turns are dropped, in pairs");
  }

  // ── marker lines never reach the model (7.5) ──
  {
    const std::string marked =
        openui::writeMessageSection("content", good) + openui::writeMessageSection("context", "{\"a\":1}");
    check(marked != good && has(marked, "]]>openui:"), "the sample carries marker lines");
    const std::string body = buildChatRequest({{"user", marked}, {"assistant", marked}}, "m");
    check(!has(body, "]]>openui:") && has(body, "TextContent"), "buildChatRequest strips them from every message");
    check(!has(modelText(marked), "]]>openui:") && has(modelText(marked), "TextContent") && !has(modelText(marked), "{\"a\":1}"),
          "the remembered answer is the content section");
  }

  // ── action turn (6.3) ──
  {
    const std::string program =
        "$mail = \"a@b.co\"\n$pw = \"hunter2-pw\"\n$copy = \"hunter2-pw\"\nroot = Stack([a, b])\n"
        "a = Input(\"mail\", \"\", \"email\", null, $mail)\nb = Input(\"pass\", \"\", \"password\", null, $pw)\n";
    Secrets secrets;
    const json state = formStateOf(openui::parse(library->lib, program), secrets);
    check(state.contains("$mail") && !state.contains("$pw") && secrets.names.count("pass") == 1,
          "password fields are recognised and their variable left out");
    const json event{{"type", "continue_conversation"},
                     {"humanFriendlyMessage", "Log in hunter2-pw"},
                     {"params", {{"context", "typed hunter2-pw"}}},
                     {"formState",
                      {{"login", {{"mail", {{"value", "a@b.co"}}}, {"pass", {{"value", "hunter2-pw"}}}}}}}};
    const std::string turn = actionMessage(event, state, secrets);
    check(!has(turn, "hunter2") && !has(turn, "\"pass\""), "no password anywhere in the turn");
    check(has(turn, "[redacted]") && has(turn, "a@b.co") && has(turn, "\"login\""), "the rest of the form is sent");
    const std::string plain =
        actionMessage({{"humanFriendlyMessage", "Buy"}, {"params", json::object()}}, {{"$n", 2}});
    check(plain == "Buy\ncontext and form values = [\"User clicked: Buy\",{\"$n\":2}]", "reference format");
    check(actionMessage(json::object(), json::object()).rfind("Continue\n", 0) == 0, "an empty message has a default");
  }

  std::printf("%s conversation_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
