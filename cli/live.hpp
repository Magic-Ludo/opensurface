// live — OpenSurface `--live` mode (cli/live.*).
//
//   opensurface "<request>" --live
//
// Calls an OpenAI-compatible LLM (chat completions) in streaming:
// `curl` subprocess launched by fork/exec (never a shell, so no injection
// from the request), SSE answer read on a pipe, each text delta passed to
// the host callback, which does Stream::feed + Surface::refresh(false),
// then refresh(true) at the end.
//
// API key: the OPENSURFACE_LLM_API_KEY environment variable. When the destination host is
// openrouter.ai and that variable is unset, OPENROUTER_API_KEY is read instead; it is never read
// for another host. The key is never written to a file, never passed as a curl argument (so
// invisible in `ps`) and never logged: it travels
// par un pipe anonyme lu par curl via --config /dev/fd/N.
// When missing: a clear message and no process launched.
// Optional variables: OPENSURFACE_LLM_API_URL (default below),
// OPENSURFACE_LLM_MODEL (default below). Documented in the README
// — names repeated here and in the message
// d'erreur.
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "config.hpp"
#include "openui/core.hpp"

namespace opensurface_cli {

inline constexpr const char* kApiKeyEnv = "OPENSURFACE_LLM_API_KEY";
inline constexpr const char* kApiUrlEnv = "OPENSURFACE_LLM_API_URL";
inline constexpr const char* kModelEnv = "OPENSURFACE_LLM_MODEL";
inline constexpr const char* kDefaultApiUrl = "https://api.openai.com/v1/chat/completions";
inline constexpr const char* kDefaultModel = "gpt-4o-mini";
inline constexpr const char* kOpenRouterKeyEnv = "OPENROUTER_API_KEY";
inline constexpr const char* kOpenRouterUrl = "https://openrouter.ai/api/v1/chat/completions";
inline constexpr const char* kRefererHeader = "HTTP-Referer";
inline constexpr const char* kTitleHeader = "X-OpenRouter-Title";

// Time limits of one LLM request. Connecting may take 10 s. Once connected, the request lives as long as
// bytes keep arriving: it is abandoned after `idleTimeoutSec` seconds without one received byte (an SSE
// comment such as ": OPENROUTER PROCESSING" is a byte), and in any case after 600 s, which no setting changes.
inline constexpr int kConnectTimeoutSeconds = 10;
inline constexpr int kTotalTimeoutSeconds = 600;

struct LiveConfig {
  std::string apiUrl;  // empty => env OPENSURFACE_LLM_API_URL => default
  std::string model;   // empty => env OPENSURFACE_LLM_MODEL => default
  std::string referer;  // optional HTTP-Referer, sent to openrouter.ai only
  std::string title;    // optional X-OpenRouter-Title, sent to openrouter.ai only
  int idleTimeoutSec = kIdleTimeoutDefault;  // llm.idle_timeout_seconds, or --timeout N for one run
  // The two limits below have no setting: tests shorten them, nothing else ever changes them.
  int connectTimeoutSec = kConnectTimeoutSeconds;
  int totalTimeoutSec = kTotalTimeoutSeconds;
};

// The English failure messages of the three limits (never a URL, never a key).
std::string idleTimeoutMessage(int seconds);
std::string connectTimeoutMessage(int seconds);
std::string totalTimeoutMessage(int seconds);

struct ChatMessage {
  std::string role;  // system, user or assistant
  std::string content;
};

// The effective API URL for `cfg`: cfg.apiUrl, else OPENSURFACE_LLM_API_URL, else the default.
std::string effectiveApiUrl(const LiveConfig& cfg);

// Empty when `url` may receive the API key, else one clear English refusal
// naming the destination host (never credentials, never the key). Policy:
// https only, except http to localhost, 127.0.0.1 or ::1; embedded
// credentials are always refused. Shared with host/modules.* (doctor).
std::string apiUrlRefusal(const std::string& url);
// Same check for the effective URL of `cfg`.
std::string effectiveApiUrlRefusal(const LiveConfig& cfg);
// Destination host of `url` for display (no port, no credentials).
std::string apiUrlHost(const std::string& url);

// True for a conforming https URL whose host is exactly openrouter.ai.
bool isOpenRouterUrl(const std::string& url);
// The environment variable whose value is sent to `url` as the API key: OPENSURFACE_LLM_API_KEY
// when set, else OPENROUTER_API_KEY when `url` is an OpenRouter URL and that one is set, else
// nullptr. An empty variable counts as unset.
const char* apiKeyEnvFor(const std::string& url);
std::string missingApiKeyMessage(const std::string& url);
// True when `value` may be written in an HTTP header: no control character.
bool isHeaderValue(const std::string& value);

// Chat-completions request body (stream: true). Every marker line of the message protocol is
// removed from every message (prompt.md 7.5).
std::string buildChatRequest(const std::vector<ChatMessage>& messages, const std::string& model);
std::string buildChatRequest(const std::string& systemPrompt, const std::string& userPrompt,
                             const std::string& model);

// Incremental SSE parser: feed any chunking, the callback receives each
// text fragment of the LLM (delta.content / delta.text / compatibility
// text). Handles "data:", [DONE], empty lines, comment lines (": ...") and
// keep-alive. A top-level "error" field ends the answer: nothing after it is delivered.
class SseDeltaParser {
 public:
  using OnDelta = std::function<void(std::string_view text)>;
  void feed(std::string_view chunk, const OnDelta& onDelta);
  bool done() const { return done_; }
  bool failed() const { return failed_; }
  // The server's code and message of that error, as received (untrusted text).
  const std::string& errorCode() const { return errorCode_; }
  const std::string& errorMessage() const { return errorMessage_; }

 private:
  void handleLine(const std::string& line, const OnDelta& onDelta);
  std::string buffer_;
  std::string errorCode_;
  std::string errorMessage_;
  bool done_ = false;
  bool failed_ = false;
};

// The output of `curl --include`: one or more response heads (100 Continue), then the body.
// The body of a 2xx answer goes to the SSE parser; the body of another status is kept for the
// error message.
class LlmResponse {
 public:
  void feed(std::string_view chunk, const SseDeltaParser::OnDelta& onDelta);
  void finish(const SseDeltaParser::OnDelta& onDelta);  // end of the transfer
  bool failed() const { return sse_.failed(); }         // an error event: stop reading
  int status() const { return status_; }                // 0 when no head was received
  // What the server answered against the request (error event or HTTP status), in one printable
  // line that never holds `key`; empty when neither happened.
  std::string refusal(const std::string& keyEnv, const std::string& key) const;
  bool done() const { return sse_.done(); }

 private:
  void body(std::string_view chunk, const SseDeltaParser::OnDelta& onDelta);
  void headLine(const std::string& line);
  enum class At { Start, Head, Body };
  At at_ = At::Start;
  std::string pending_;
  std::string errorBody_;
  std::string retryAfter_;
  int status_ = 0;
  SseDeltaParser sse_;
};

// Launches curl and streams. `onDelta` is called for each fragment received.
// Returns 0 when curl exited 0 and the SSE stream is complete,
// a nonzero code otherwise (`err` filled, never holding the key).
// Without an API key: returns 3 at once, no process launched.
int runLive(const LiveConfig& cfg, const std::vector<ChatMessage>& messages, const SseDeltaParser::OnDelta& onDelta,
            std::string& err);
int runLive(const LiveConfig& cfg, const std::string& userPrompt,
            const std::string& systemPrompt, const SseDeltaParser::OnDelta& onDelta,
            std::string& err);

}  // namespace opensurface_cli
