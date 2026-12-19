// setup/doctor/reset end-to-end on a temporary config directory.
// Fake tool registry, fake LLM probe, dummy key value that must never appear
// in any output or file (it is not a real secret: set here, checked absent).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "../host/connectors.hpp"
#include "config.hpp"
#include "doctor.hpp"
#include "live.hpp"
#include "setup.hpp"
#include "term.hpp"

namespace fs = std::filesystem;
using openui::json;
using namespace opensurface_cli;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream s; s << f.rdbuf(); return s.str(); }

static const char* kDummyKey = "dummy-test-value-not-a-secret";

static SetupDeps setupDeps(const std::string& dir, std::istream& in, std::ostream& out, bool probeOk) {
  SetupDeps d;
  d.configDir = dir;
  d.in = &in;
  d.out = &out;
  d.env.toolCall = [](const std::string&, const json&, json& r) { r = json::object(); return true; };
  d.llmProbe = [probeOk](const LiveConfig&, std::string& detail) {
    detail = probeOk ? "" : "fake refusal";
    return probeOk;
  };
  return d;
}
static DoctorDeps doctorDeps(const std::string& dir, std::istream& in, std::ostream& out) {
  DoctorDeps d;
  d.configDir = dir;
  d.in = &in;
  d.out = &out;
  d.env.toolCall = [](const std::string&, const json&, json& r) { r = json::object(); return true; };
  return d;
}

int main() {
#if defined(_WIN32)
  _putenv_s(kApiKeyEnv, kDummyKey);
#else
  ::setenv(kApiKeyEnv, kDummyKey, 1);
#endif
  fs::path base = fs::temp_directory_path() / "opensurface-config-test";
  fs::remove_all(base);
  fs::create_directories(base);
  const std::string dir = base.string();
  std::string allOutputs;

  // Config round-trip: defaults, no secret anywhere.
  {
    std::string err;
    check(saveConfigJson(dir, defaultConfigJson(), err), "save default config");
    std::string text = slurp(base / "config.json");
    check(text.find(kDummyKey) == std::string::npos && text.find("apiKey") == std::string::npos &&
              text.find("\"key\"") == std::string::npos,
          "config.json holds no secret field or value");
    json loaded = loadConfigJson(dir);
    check(loaded["llm"]["model"] == std::string(kDefaultModel), "load returns saved model");
    json malicious = defaultConfigJson();
    malicious["llm"]["apiKey"] = kDummyKey;
    malicious["apiKey"] = kDummyKey;
    check(saveConfigJson(dir, malicious, err), "save sanitized config");
    check(slurp(base / "config.json").find(kDummyKey) == std::string::npos,
          "secret-looking fields are dropped on save");
  }

  // setup --non-interactive with fake tools: defaults written, key never shown.
  {
    std::istringstream in("");
    std::ostringstream out;
    check(runSetup({"--non-interactive"}, setupDeps(dir, in, out, true)) == 0, "setup --non-interactive exits 0");
    allOutputs += out.str();
    check(out.str().find("Summary") != std::string::npos, "setup prints a summary");
    check(loadConfigJson(dir)["llm"]["url"] == std::string(kDefaultApiUrl), "setup wrote the defaults");
  }

  // setup interactive: Enter everywhere keeps defaults; connection probe runs.
  {
    // welcome, provider, url, model, confirm destination, test=yes, tools, theme, scale, ics, confirm save
    std::istringstream in("\n\n\n\n\n1\n2\n1\n1\n\n\n1\n");  // ... model, idle timeout, confirm ...
    std::ostringstream out;
    check(runSetup({}, setupDeps(dir, in, out, true)) == 0, "interactive setup exits 0");
    allOutputs += out.str();
    check(out.str().find("LLM connection: OK") != std::string::npos, "fake connection probe reported OK");
    check(out.str().find("present (value never shown)") != std::string::npos, "key shown as present only");
    check(out.str().find("LLM API destination host: api.openai.com") != std::string::npos &&
              out.str().find("Connection test destination host: api.openai.com") != std::string::npos,
          "setup shows the destination host before the connection test and before saving");
  }

  // setup --yes --test-connection with a failing probe still completes.
  {
    std::istringstream in("");
    std::ostringstream out;
    check(runSetup({"--yes", "--test-connection"}, setupDeps(dir, in, out, false)) == 0,
          "setup --yes with failed probe exits 0");
    allOutputs += out.str();
    check(out.str().find("LLM connection: FAIL") != std::string::npos, "failed probe reported");
  }
  // URL policy in setup: remote http and embedded credentials are refused and asked again
  // (Enter then keeps the current URL), http to a local test host is accepted.
  {
    std::istringstream in("\n\nhttp://api.example.com/v1/chat/completions\n\n\n1\n1\n1\n1\n\n\n1\n");
    std::ostringstream out;
    check(runSetup({}, setupDeps(dir, in, out, true)) == 0, "setup with a remote http URL still completes");
    allOutputs += out.str();
    check(out.str().find("refused LLM API URL (host: api.example.com)") != std::string::npos,
          "setup refuses a remote http URL and names its host");
    check(loadConfigJson(dir)["llm"]["url"] == std::string(kDefaultApiUrl),
          "setup keeps the default URL after refusing remote http");
  }
  {
    std::istringstream in("\n\nhttp://127.0.0.1:18080/v1/chat/completions\n\n1\n1\n1\n1\n\n\n1\n");
    std::ostringstream out;
    check(runSetup({}, setupDeps(dir, in, out, true)) == 0, "setup with a localhost http URL exits 0");
    allOutputs += out.str();
    check(out.str().find("LLM API destination host: 127.0.0.1") != std::string::npos,
          "setup shows the localhost destination host");
    check(loadConfigJson(dir)["llm"]["url"] == "http://127.0.0.1:18080/v1/chat/completions",
          "setup saves an http URL to 127.0.0.1");
  }
  {
    std::istringstream in("\n2\nhttps://user:dummy-url-password@api.example.com/v1\n\n\n1\n1\n1\n1\n\n\n1\n");
    std::ostringstream out;
    check(runSetup({}, setupDeps(dir, in, out, true)) == 0, "setup with embedded credentials still completes");
    allOutputs += out.str();
    check(out.str().find("embedded credentials") != std::string::npos &&
              out.str().find("dummy-url-password") == std::string::npos,
          "setup refuses embedded credentials without showing them");
    check(loadConfigJson(dir)["llm"]["url"] == "http://127.0.0.1:18080/v1/chat/completions",
          "setup keeps the current URL after refusing credentials");
  }
  {
    // Declining the destination confirmation cancels before anything is saved.
    std::istringstream in("\n\n\n\n\n2\n");  // ... model, idle timeout, decline
    std::ostringstream out;
    check(runSetup({}, setupDeps(dir, in, out, true)) == 1 &&
              out.str().find("Setup cancelled: nothing was saved.") != std::string::npos,
          "declining the destination host cancels setup");
    allOutputs += out.str();
  }
  check(allOutputs.find(kDummyKey) == std::string::npos, "the key value never appears in setup output");

  // Connector checks and reset use the explicitly selected config directory.
  {
    using namespace opensurface::host;
    const json initial = {{"news", {{"enabled", true}, {"urlEnv", "TEST_FEED_URL"}}},
                          {"todo", {{"enabled", true}, {"maxItems", 17}}}};
    std::string err;
    check(saveConnectorsConfig(dir, initial, err), "save test connector configuration");
    { std::ofstream existing(base / "connector-probe"); existing << "existing file"; }
    int calls = 0;
    const auto fetch = [&](const HttpRequest& request) {
      if (request.url == "https://feed.example.test/rss") ++calls;
      HttpResponse response;
      response.status = 200;
      response.body = "<rss><channel><title>Test</title><item><title>Headline</title></item></channel></rss>";
      return response;
    };
    const auto lookup = [](const std::string& name) -> std::string {
      return name == "TEST_FEED_URL" ? "https://feed.example.test/rss" : "";
    };
    std::istringstream in;
    std::ostringstream out;
    auto doctor = doctorDeps(dir, in, out);
    doctor.env.fetch = fetch;
    doctor.env.getenv = lookup;
    check(runDoctor({}, doctor) == 0 && calls == 0 && out.str().find("12 checks:") != std::string::npos,
          "doctor lists all modules without fetching");
    check(runDoctor({"--test-connection"}, doctor) == 0 && calls == 1,
          "doctor explicitly tests the configured connector");
    auto setup = setupDeps(dir, in, out, true);
    setup.env.fetch = fetch;
    setup.env.getenv = lookup;
    check(runSetup({"--yes", "--test-connection"}, setup) == 0 && calls == 2,
          "setup explicitly tests enabled connectors in its config directory");
    check(slurp(base / "connector-probe") == "existing file", "connector probes preserve existing files");
    check(runReset({"news", "--yes"}, doctor) == 0, "reset accepts a connector module");
    const json reset = loadConnectorsConfig(dir);
    check(reset.value("news", json::object()) == defaultConnectorSection("news") && reset["todo"] == initial["todo"],
          "reset persists connector defaults and preserves other connectors");
    fs::remove(base / "connectors.json");
  }

  // URL policy on load, in doctor and in runLive (no network is attempted).
  {
    { std::ofstream f(base / "config.json"); f << R"({"llm":{"url":"http://api.example.com/v1","model":"m"}})"; }
    std::string err;
    json loaded = loadConfigJson(dir, &err);
    check(!err.empty() && err.find("api.example.com") != std::string::npos &&
              err.find(kDummyKey) == std::string::npos,
          "loading config.json reports a non-conforming URL with its host");
    check(loaded["llm"]["url"] == "http://api.example.com/v1", "loaded config keeps the bad URL for doctor");
    std::istringstream in("");
    std::ostringstream out;
    check(runDoctor({}, doctorDeps(dir, in, out)) == 1 &&
              out.str().find("FAIL    llm") != std::string::npos &&
              out.str().find("api.example.com") != std::string::npos &&
              out.str().find(kDummyKey) == std::string::npos,
          "doctor reports a non-conforming URL, without the key");
    allOutputs += out.str();
    std::string liveErr;
    check(runLive(LiveConfig{"http://api.example.com/v1/chat/completions", "m"},
                  std::vector<ChatMessage>{{"system", "s"}, {"user", "u"}}, [](std::string_view) {}, liveErr) == 3 &&
              liveErr.find("api.example.com") != std::string::npos && liveErr.find(kDummyKey) == std::string::npos,
          "runLive refuses a remote http URL before any network call");
    check(apiUrlRefusal("http://localhost:9/v1").empty() && apiUrlRefusal("https://api.example.com/v1").empty(),
          "localhost http and remote https pass the URL check");
    std::string saveErr;
    check(saveConfigJson(dir, defaultConfigJson(), saveErr), "default config restored after URL policy checks");
  }

  // doctor: all OK with key present; FAIL + nonzero without.
  {
    std::istringstream in("");
    std::ostringstream out;
    check(runDoctor({}, doctorDeps(dir, in, out)) == 0, "doctor exits 0 when all modules pass");
    allOutputs += out.str();
    check(out.str().find("OK      llm") != std::string::npos && out.str().find("OK      system-tools") != std::string::npos &&
              out.str().find("OK      display") != std::string::npos && out.str().find("OK      calendar-file") != std::string::npos,
          "doctor prints one OK line per module");
  }
  {
#if defined(_WIN32)
    _putenv_s(kApiKeyEnv, "");
#else
    ::unsetenv(kApiKeyEnv);
#endif
    std::istringstream in("");
    std::ostringstream out;
    check(runDoctor({}, doctorDeps(dir, in, out)) == 1, "doctor exits nonzero when llm fails");
    check(out.str().find("FAIL    llm") != std::string::npos && out.str().find("repair:") != std::string::npos,
          "doctor prints repair help");
#if defined(_WIN32)
    _putenv_s(kApiKeyEnv, kDummyKey);
#else
    ::setenv(kApiKeyEnv, kDummyKey, 1);
#endif
  }

  // reset <module>: only that section returns to defaults.
  {
    json cfg = loadConfigJson(dir);
    cfg["llm"]["model"] = "modele-custom";
    cfg["display"]["theme"] = "light";
    std::string err;
    saveConfigJson(dir, cfg, err);
    std::istringstream in("");
    std::ostringstream out;
    check(runReset({"llm", "--yes"}, doctorDeps(dir, in, out)) == 0, "reset llm exits 0");
    json after = loadConfigJson(dir);
    check(after["llm"]["model"] == std::string(kDefaultModel) && after["display"]["theme"] == "light",
          "reset llm restores llm only");
  }

  // reset --failed: only the failing (calendar) module is reset.
  {
    json cfg = loadConfigJson(dir);
    cfg["calendar"]["icsPath"] = "/no/such/file.ics";
    cfg["llm"]["model"] = "modele-custom";
    std::string err;
    saveConfigJson(dir, cfg, err);
    std::istringstream in("");
    std::ostringstream out;
    check(runReset({"--failed", "--yes"}, doctorDeps(dir, in, out)) == 0, "reset --failed exits 0");
    json after = loadConfigJson(dir);
    check(after["calendar"]["icsPath"] == "" && after["llm"]["model"] == "modele-custom",
          "reset --failed resets only failing modules");
  }

  // reset --widgets --yes: deletes only *.owidget directly under widgets/.
  {
    fs::create_directories(base / "widgets" / "sub");
    { std::ofstream f(base / "widgets" / "a.owidget"); f << "{}"; }
    { std::ofstream f(base / "widgets" / "keep.txt"); f << "x"; }
    { std::ofstream f(base / "widgets" / "sub" / "b.owidget"); f << "{}"; }
    { std::ofstream f(base / "outside.owidget"); f << "{}"; }
    std::error_code ec;
    fs::create_symlink(base / "outside.owidget", base / "widgets" / "link.owidget", ec);
    std::istringstream in("");
    std::ostringstream out;
    check(runReset({"--all", "--widgets", "--yes"}, doctorDeps(dir, in, out)) == 0, "reset --all --widgets exits 0");
    check(!fs::exists(base / "widgets" / "a.owidget"), "widget a.owidget deleted");
    check(fs::exists(base / "widgets" / "keep.txt"), "non-widget file kept");
    check(fs::exists(base / "widgets" / "sub" / "b.owidget"), "nested widget untouched (not directly under widgets/)");
    check(fs::exists(base / "outside.owidget"), "symlink target outside config untouched");
  }

  // Guards: unknown module, missing selection, refused confirmation.
  {
    std::istringstream in("");
    std::ostringstream out;
    check(runReset({"nope", "--yes"}, doctorDeps(dir, in, out)) == 2, "unknown module refused");
    check(runReset({"--yes"}, doctorDeps(dir, in, out)) == 2, "reset without selection refused");
    std::istringstream no("n\n");
    std::ostringstream out2;
    check(runReset({"--all"}, doctorDeps(dir, no, out2)) == 1 &&
              out2.str().find("cancelled") != std::string::npos,
          "refused confirmation changes nothing");
  }

  // The SSE parser: comment lines, a final usage chunk, an error event.
  {
    std::string text;
    auto collect = [&](std::string_view d) { text += d; };
    SseDeltaParser ok;
    ok.feed(": OPENROUTER PROCESSING\n\ndata: {\"choices\":[{\"delta\":{\"content\":\"a\"}}]}\n\n"
            "data: {\"choices\":[],\"usage\":{\"total_tokens\":3}}\n\ndata: [DONE]\n\n",
            collect);
    check(ok.done() && !ok.failed() && text == "a", "sse: comments and the usage chunk are not text or errors");
    text.clear();
    SseDeltaParser bad;
    bad.feed("data: {\"error\":{\"code\":502,\"message\":\"gone\"},\"choices\":[{\"delta\":{\"content\":\"x\"}}]}\n\n"
             "data: {\"choices\":[{\"delta\":{\"content\":\"y\"}}]}\n\ndata: [DONE]\n\n",
             collect);
    check(bad.failed() && !bad.done() && text.empty() && bad.errorCode() == "502" && bad.errorMessage() == "gone",
          "sse: nothing is delivered from an error event on");
  }

  // The response of curl --include, however it is cut.
  {
    const std::string answer =
        "HTTP/1.1 200 Connection established\r\n\r\nHTTP/1.1 100 Continue\r\n\r\n"
        "HTTP/2 200 \r\ncontent-type: text/event-stream\r\n\r\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"hello\"}}]}\n\ndata: [DONE]\n\n";
    const std::string refused =
        "HTTP/1.1 429 Too Many Requests\r\nRETRY-AFTER: 9\r\n\r\n{\"error\":{\"message\":\"slow down\"}}";
    bool allOk = true, allRefused = true;
    for (std::size_t step = 1; step <= 40; ++step) {
      std::string text;
      LlmResponse a, r;
      auto collect = [&](std::string_view d) { text += d; };
      for (std::size_t at = 0; at < answer.size(); at += step) a.feed(std::string_view(answer).substr(at, step), collect);
      a.finish(collect);
      allOk = allOk && a.status() == 200 && a.done() && text == "hello" && a.refusal("V", "k").empty();
      text.clear();
      for (std::size_t at = 0; at < refused.size(); at += step) r.feed(std::string_view(refused).substr(at, step), collect);
      r.finish(collect);
      const std::string why = r.refusal("V", "k");
      allRefused = allRefused && r.status() == 429 && text.empty() &&
                   why.find("retry after 9 s") != std::string::npos && why.find("slow down") != std::string::npos;
    }
    check(allOk, "response: proxy and 100 Continue heads are skipped, at every cut");
    check(allRefused, "response: status, Retry-After and server message, at every cut");

    LlmResponse interim;
    interim.feed("HTTP/1.1 100 Continue\r\n\r\n", [](std::string_view) {});
    check(interim.refusal("V", "k").empty(), "response: an interim status alone is not an API error");

    LlmResponse longOne;
    const std::string huge = "HTTP/1.1 500 x\r\n\r\n{\"error\":\"" + std::string(2000, 'z') + " k3y\"}";
    longOne.feed(huge, [](std::string_view) {});
    check(longOne.refusal("V", "k3y").size() < 500, "response: a long server message is cut");
    LlmResponse echo;
    echo.feed("HTTP/1.1 400 x\r\n\r\n{\"error\":\"bad k3y-secret \\u009b2J\"}", [](std::string_view) {});
    const std::string said = echo.refusal("V", "k3y-secret");
    check(said.find("k3y-secret") == std::string::npos && said.find("[key]") != std::string::npos &&
              said.find("\xc2\x9b") == std::string::npos,
          "response: the key and C1 controls are removed from server text");
  }

  // Which hosts may read OPENROUTER_API_KEY, and which strings may go in a header.
  {
    bool accepted = isOpenRouterUrl(kOpenRouterUrl) && isOpenRouterUrl("https://OpenRouter.AI:443/api/v1");
    bool refusedAll = true;
    for (const char* url : {"http://openrouter.ai/api/v1", "https://openrouter.ai.example.com/v1",
                            "https://api.openrouter.ai/v1", "https://openrouter.ai./v1", "https://openrouter%2eai/v1",
                            "https://user@openrouter.ai/v1", "https://example.com/openrouter.ai",
                            "https://example.com#@openrouter.ai", "openrouter.ai"})
      refusedAll = refusedAll && !isOpenRouterUrl(url);
    check(accepted && refusedAll, "openrouter is exactly the https host openrouter.ai");
    check(isHeaderValue("My app") && !isHeaderValue("a\r\nb") && !isHeaderValue(std::string("a\0b", 3)),
          "header values hold no control character");
  }

  // How the terminal may be styled.
  {
    check(term::styleFor(true, nullptr, "xterm", true).color && !term::styleFor(false, nullptr, "xterm", true).color &&
              !term::styleFor(true, "1", "xterm", true).color && term::styleFor(true, "", "xterm", true).color &&
              !term::styleFor(true, nullptr, "dumb", true).color,
          "color: a terminal only, never with NO_COLOR or TERM=dumb");
    check(term::utf8Locale(nullptr, nullptr, "fr_FR.UTF-8") && term::utf8Locale("", "C.utf8", "C") &&
              !term::utf8Locale("C", "C.UTF-8", "C.UTF-8") && !term::utf8Locale(nullptr, nullptr, nullptr),
          "utf-8: LC_ALL, then LC_CTYPE, then LANG");
  }

  // The idle timeout: parsing, bounds, defaults, and survival of a save and a reload.
  {
    int seconds = 0;
    bool accepted = true, rejected = true;
    for (const char* text : {"1", "2", "30", "599", "600"}) accepted = accepted && parseIdleTimeout(text, seconds);
    for (const char* text : {"0", "601", "-1", "+5", "1.5", "abc", "", " 5", "5 ", "1e2", "30s", "0x10", "99999", "٣"})
      rejected = rejected && !parseIdleTimeout(text, seconds);
    check(accepted && rejected, "idle timeout: whole seconds 1 to 600 only");
    check(parseIdleTimeout("600", seconds) && seconds == 600 && parseIdleTimeout("1", seconds) && seconds == 1,
          "idle timeout: both bounds are accepted");
    check(idleTimeoutRule() == "a whole number of seconds from 1 to 600", "idle timeout: the rule names the range");
    check(!isSecretFieldName(kIdleTimeoutKey), "idle timeout: its key is not taken for a secret field");
    check(idleTimeoutOf(defaultConfigJson()) == 30 && idleTimeoutOf(json::object()) == 30 &&
              !defaultConfigJson()["llm"].contains(kIdleTimeoutKey),
          "idle timeout: absent means 30 s, and the default file does not carry the key");

    const fs::path dir = base / "idle";
    json cfg = defaultConfigJson();
    cfg["llm"][kIdleTimeoutKey] = 45;
    std::string err;
    check(saveConfigJson(dir.string(), cfg, err), "idle timeout: saved");
    std::vector<std::string> warnings;
    const json again = loadConfigJson(dir.string(), &err, &warnings);
    check(idleTimeoutOf(again) == 45 && warnings.empty() && err.empty(),
          "idle timeout: the value survives a reload of the configuration");
    check(slurp(dir / "config.json").find("\"idle_timeout_seconds\": 45") != std::string::npos,
          "idle timeout: stored under llm as idle_timeout_seconds");

    bool allDropped = true, allWarned = true, noneStored = true;
    const std::string badValues[] = {"0", "601", "-5", "1.5", "\"30\"", "true", "null", "[30]", "1e2"};
    for (const std::string& bad : badValues) {
      fs::create_directories(dir);
      {
        std::ofstream f(dir / "config.json", std::ios::binary | std::ios::trunc);
        f << "{\"llm\": {\"idle_timeout_seconds\": " << bad << "}}";
      }
      std::vector<std::string> w;
      const json loaded = loadConfigJson(dir.string(), &err, &w);
      allDropped = allDropped && idleTimeoutOf(loaded) == 30;
      allWarned = allWarned && w.size() == 1 && w[0].find("llm.idle_timeout_seconds") != std::string::npos &&
                  w[0].find("1 to 600") != std::string::npos && w[0].find("30 s") != std::string::npos;
      noneStored = noneStored && saveConfigJson(dir.string(), loaded, err) &&
                   slurp(dir / "config.json").find("idle_timeout") == std::string::npos;
    }
    check(allDropped, "idle timeout: an unusable value is replaced by 30 s");
    check(allWarned, "idle timeout: an unusable value gives one warning naming the key, the range and 30 s");
    check(noneStored, "idle timeout: an unusable value is never written back");
  }

  check(slurp(base / "config.json").find(kDummyKey) == std::string::npos, "final config.json still secret-free");
  fs::remove_all(base);
  std::printf("%s config_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
