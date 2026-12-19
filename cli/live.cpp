// live — see live.hpp. fork/exec of curl, no shell, key never exposed.
#include "live.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <string_view>
#include <thread>
#include <vector>

#include "../host/modules.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace opensurface_cli {

std::string idleTimeoutMessage(int seconds) {
  return "no data received for " + std::to_string(seconds) + " s (idle timeout); to wait longer, raise " +
         kIdleTimeoutName + " (" + idleTimeoutRule() + ") with `opensurface setup`, or for one run with --timeout N";
}
std::string connectTimeoutMessage(int seconds) {
  return "could not connect within " + std::to_string(seconds) + " s (connect timeout): check the API URL and the network";
}
std::string totalTimeoutMessage(int seconds) {
  return "the request was stopped after " + std::to_string(seconds) +
         " s, the fixed upper limit for one request (no setting changes it)";
}

namespace {

std::string envOr(const char* name, const std::string& fallback) {
  const char* v = std::getenv(name);
  return v && *v ? std::string(v) : fallback;
}

// Seconds the host waits after its own deadline before curl's backstop `max-time` fires.
constexpr int kCurlBackstopSeconds = 5;

// The timeouts of curl's configuration: the connect limit, and a backstop for the total (the host
// enforces both the idle and the total limit itself, so that it can name which one was reached).
std::string timeoutConfig(const LiveConfig& cfg) {
  return opensurface::host::curlTimeoutConfig(std::max(1, cfg.connectTimeoutSec),
                                              std::max(1, cfg.totalTimeoutSec) + kCurlBackstopSeconds);
}

bool envSet(const char* name) {
  const char* v = std::getenv(name);
  return v && *v;
}

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Server text made safe to print: the key removed, no control character (C0, DEL, C1), one line,
// at most 300 bytes cut between two characters.
std::string printable(std::string text, const std::string& key) {
  if (!key.empty())
    for (size_t at = text.find(key); at != std::string::npos; at = text.find(key, at))
      text.replace(at, key.size(), "[key]");
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == '\n' || c == '\r' || c == '\t') out += ' ';
    else if (c < 0x20 || c == 0x7f) continue;
    else if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) < 0xA0) ++i;
    else out += static_cast<char>(c);
  }
  constexpr size_t kMax = 300;
  if (out.size() > kMax) {
    size_t cut = kMax;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
    out = out.substr(0, cut) + "...";
  }
  return out;
}

// The message and code of an "error" value: a string, or an object with "message" and "code".
void readError(const openui::json& error, std::string& code, std::string& message) {
  if (error.is_string()) {
    message = error.get<std::string>();
    return;
  }
  if (!error.is_object()) return;
  if (auto it = error.find("message"); it != error.end() && it->is_string()) message = it->get<std::string>();
  if (auto it = error.find("code"); it != error.end()) {
    if (it->is_string()) code = it->get<std::string>();
    else if (it->is_number_integer()) code = std::to_string(it->get<long long>());
  }
}

const char* statusText(int status) {
  switch (status) {
    case 401: return "the API key was refused";
    case 402: return "payment required: no credit left on the account";
    case 403: return "access refused";
    case 404: return "not found: check the API URL and the model";
    case 429: return "rate limit reached: wait before trying again";
    case 500: return "server error";
    case 502: return "bad gateway: the provider behind the API did not answer";
    case 503: return "service unavailable: no provider can take the request right now";
    case 504: return "gateway timeout";
    default: return "";
  }
}

// What one request needs, checked before anything is launched.
struct Endpoint {
  std::string url, model, keyEnv, key;
  std::vector<std::string> extraHeaders;
};

int resolveEndpoint(const LiveConfig& cfg, Endpoint& out, std::string& err) {
  out.url = effectiveApiUrl(cfg);
  out.model = cfg.model.empty() ? envOr(kModelEnv, kDefaultModel) : cfg.model;
  const char* keyEnv = apiKeyEnvFor(out.url);
  if (!keyEnv) {
    err = missingApiKeyMessage(out.url);
    return 3;
  }
  out.keyEnv = keyEnv;
  out.key = std::getenv(keyEnv);
  // Explicit refusal: a line break (or any control) in the key, the URL or a header would inject a
  // line into the curl configuration or into the request. No value is repeated in the message.
  if (!isHeaderValue(out.key)) {
    err = "invalid API key (control characters) in " + out.keyEnv;
    return 3;
  }
  if (!isHeaderValue(out.url)) {
    err = std::string("invalid URL (control characters) in ") + kApiUrlEnv;
    return 3;
  }
  if (const std::string refusal = apiUrlRefusal(out.url); !refusal.empty()) {
    err = refusal;
    return 3;
  }
  if (isOpenRouterUrl(out.url)) {
    for (const auto& [name, value] : {std::pair{kRefererHeader, &cfg.referer}, std::pair{kTitleHeader, &cfg.title}}) {
      if (value->empty()) continue;
      if (!isHeaderValue(*value)) {
        err = std::string("invalid ") + name + " in config.json (control characters): run opensurface setup";
        return 3;
      }
      out.extraHeaders.push_back(std::string(name) + ": " + *value);
    }
  }
  return 0;
}

}  // namespace

std::string effectiveApiUrl(const LiveConfig& cfg) {
  return cfg.apiUrl.empty() ? envOr(kApiUrlEnv, kDefaultApiUrl) : cfg.apiUrl;
}

std::string apiUrlRefusal(const std::string& url) { return opensurface::host::llmUrlRefusal(url); }

std::string effectiveApiUrlRefusal(const LiveConfig& cfg) { return apiUrlRefusal(effectiveApiUrl(cfg)); }

std::string apiUrlHost(const std::string& url) { return opensurface::host::checkLlmUrl(url).host; }

bool isOpenRouterUrl(const std::string& url) {
  const opensurface::host::LlmUrlCheck c = opensurface::host::checkLlmUrl(url);
  return c.ok && lower(c.host) == "openrouter.ai" && lower(url).rfind("https://", 0) == 0;
}

const char* apiKeyEnvFor(const std::string& url) {
  if (envSet(kApiKeyEnv)) return kApiKeyEnv;
  if (isOpenRouterUrl(url) && envSet(kOpenRouterKeyEnv)) return kOpenRouterKeyEnv;
  return nullptr;
}

std::string missingApiKeyMessage(const std::string& url) {
  return std::string("API key missing: set the environment variable ") + kApiKeyEnv +
         (isOpenRouterUrl(url) ? std::string(" (or ") + kOpenRouterKeyEnv + ")" : std::string()) +
         " (never passed as an argument or written to a file).";
}

bool isHeaderValue(const std::string& value) {
  return std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

std::string buildChatRequest(const std::vector<ChatMessage>& messages, const std::string& model) {
  openui::json req;
  req["model"] = model;
  req["stream"] = true;
  req["messages"] = openui::json::array();
  // prompt.md 7.5: no marker line of the message protocol ever reaches the model.
  for (const auto& m : messages)
    req["messages"].push_back({{"role", m.role}, {"content", openui::stripMessageMarkers(m.content)}});
  // Invalid UTF-8 (a hand-edited widget) is replaced instead of throwing.
  return req.dump(-1, ' ', false, openui::json::error_handler_t::replace);
}

std::string buildChatRequest(const std::string& systemPrompt, const std::string& userPrompt,
                             const std::string& model) {
  return buildChatRequest({{"system", systemPrompt}, {"user", userPrompt}}, model);
}

void SseDeltaParser::feed(std::string_view chunk, const OnDelta& onDelta) {
  buffer_.append(chunk);
  size_t pos = 0;
  while (true) {
    size_t nl = buffer_.find('\n', pos);
    if (nl == std::string::npos) break;
    std::string line = buffer_.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    pos = nl + 1;
    handleLine(line, onDelta);
  }
  buffer_.erase(0, pos);
}

void SseDeltaParser::handleLine(const std::string& line, const OnDelta& onDelta) {
  if (failed_ || line.empty()) return;
  if (line.rfind("data:", 0) != 0) return;  // event:, id:, comments (": ..."), keep-alive
  std::string data = line.substr(5);
  size_t b = data.find_first_not_of(" \t");
  if (b == std::string::npos) return;
  data = data.substr(b);
  if (data == "[DONE]") {
    done_ = true;
    return;
  }
  openui::json j;
  try {
    j = openui::json::parse(data);
  } catch (...) {
    return;  // non-JSON SSE fragment: ignored, never logged as is
  }
  if (j.is_object()) {
    // An error in the middle of a stream (the HTTP status is already 200). "error": null is sent
    // by some servers with every chunk.
    if (auto it = j.find("error"); it != j.end() && (it->is_object() || (it->is_string() && *it != ""))) {
      failed_ = true;
      readError(*it, errorCode_, errorMessage_);
      return;
    }
  }
  std::string text;
  // OpenAI chat-completions : choices[0].delta.content ; repli delta.text / text.
  if (j.contains("choices") && j.at("choices").is_array() && !j.at("choices").empty()) {
    const auto& ch = j.at("choices").front();
    if (ch.contains("delta") && ch.at("delta").is_object()) {
      const auto& d = ch.at("delta");
      if (d.contains("content") && d.at("content").is_string()) text = d.at("content").get<std::string>();
      else if (d.contains("text") && d.at("text").is_string()) text = d.at("text").get<std::string>();
    } else if (ch.contains("text") && ch.at("text").is_string()) {
      text = ch.at("text").get<std::string>();
    }
  }
  // Generic fallback: {"type":"content_block_delta","delta":{"text":...}}
  if (text.empty() && j.contains("delta") && j.at("delta").is_object() &&
      j.at("delta").contains("text") && j.at("delta").at("text").is_string())
    text = j.at("delta").at("text").get<std::string>();
  if (!text.empty() && onDelta) onDelta(text);
}

void LlmResponse::headLine(const std::string& line) {
  if (line.rfind("HTTP/", 0) == 0) {  // a new head replaces the previous one
    status_ = 0;
    retryAfter_.clear();
    const size_t space = line.find(' ');
    for (size_t i = space; i != std::string::npos && i + 1 < line.size() && i < space + 3; ++i) {
      const char c = line[i + 1];
      if (c < '0' || c > '9') break;
      status_ = status_ * 10 + (c - '0');
    }
    return;
  }
  const size_t colon = line.find(':');
  if (colon == std::string::npos || lower(line.substr(0, colon)) != "retry-after") return;
  const size_t from = line.find_first_not_of(" \t", colon + 1);
  if (from != std::string::npos) retryAfter_ = line.substr(from);
}

void LlmResponse::body(std::string_view chunk, const SseDeltaParser::OnDelta& onDelta) {
  if (status_ == 0 || (status_ >= 200 && status_ < 300)) sse_.feed(chunk, onDelta);
  else if (errorBody_.size() < 16 * 1024) errorBody_.append(chunk.substr(0, 16 * 1024 - errorBody_.size()));
}

void LlmResponse::feed(std::string_view chunk, const SseDeltaParser::OnDelta& onDelta) {
  if (at_ == At::Body) {
    body(chunk, onDelta);
    return;
  }
  pending_.append(chunk);
  while (at_ != At::Body) {
    if (at_ == At::Start) {
      // A head starts with "HTTP/"; wait for enough bytes to tell.
      constexpr std::string_view kHead = "HTTP/";
      const size_t n = std::min(pending_.size(), kHead.size());
      if (pending_.compare(0, n, kHead.substr(0, n)) != 0) at_ = At::Body;
      else if (n < kHead.size()) return;
      else at_ = At::Head;
      continue;
    }
    const size_t nl = pending_.find('\n');
    if (nl == std::string::npos) {
      if (pending_.size() > 64 * 1024) pending_.clear();  // not a header line
      return;
    }
    std::string line = pending_.substr(0, nl);
    pending_.erase(0, nl + 1);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) at_ = At::Start;  // 100 Continue or a proxy head may precede the answer's
    else headLine(line);
  }
  const std::string first = std::move(pending_);
  pending_.clear();
  if (!first.empty()) body(first, onDelta);
}

void LlmResponse::finish(const SseDeltaParser::OnDelta& onDelta) {
  if (at_ == At::Start && !pending_.empty()) {
    at_ = At::Body;
    body(pending_, onDelta);
    pending_.clear();
  }
}

std::string LlmResponse::refusal(const std::string& keyEnv, const std::string& key) const {
  if (sse_.failed()) {
    std::string out = "the LLM API reported an error during the stream";
    if (!sse_.errorCode().empty()) out += " (" + printable(sse_.errorCode(), key) + ")";
    if (!sse_.errorMessage().empty()) out += ": " + printable(sse_.errorMessage(), key);
    return out + "; the partial answer was discarded";
  }
  if (status_ < 300) return {};  // none, interim (the transfer then broke) or success
  std::string out = "LLM API error: HTTP " + std::to_string(status_);
  if (const char* text = statusText(status_); *text) out += std::string(" (") + text + ")";
  if (!retryAfter_.empty()) {
    const std::string value = printable(retryAfter_, key).substr(0, 64);
    const bool seconds = value.find_first_not_of("0123456789") == std::string::npos;
    out += "; retry after " + value + (seconds ? " s" : "");
  }
  // After a refused key the server's text can quote part of it: it is not repeated.
  if (status_ == 401 || status_ == 403) return out + "; check " + keyEnv;
  const openui::json j = openui::json::parse(errorBody_, nullptr, /*allow_exceptions=*/false);
  if (j.is_object()) {
    std::string code, message;
    if (auto it = j.find("error"); it != j.end()) readError(*it, code, message);
    if (!message.empty()) out += "; the server said: " + printable(message, key);
  }
  return out;
}

#if defined(_WIN32)
namespace {

// Quoted value for a curl config file: \\ \" \n \r \t \v are the only
// escape sequences recognised. Also prevents any config line injection.
std::string curlQuote(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    switch (c) {
      case '\\': o += "\\\\"; break;
      case '"': o += "\\\""; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      case '\v': o += "\\v"; break;
      default: o += c;
    }
  }
  o += '"';
  return o;
}

bool validUtf8(const std::string& s) {
  size_t i = 0, n = s.size();
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    size_t len = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3
                 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
    if (len == 0 || i + len > n) return false;
    for (size_t k = 1; k < len; ++k)
      if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
    if (len == 3 && c == 0xE0 && static_cast<unsigned char>(s[i + 1]) < 0xA0) return false;  // surcodage
    if (len == 3 && c == 0xED && static_cast<unsigned char>(s[i + 1]) >= 0xA0) return false;  // substituts
    if (len == 4 && c == 0xF0 && static_cast<unsigned char>(s[i + 1]) < 0x90) return false;
    if (len == 4 && c == 0xF4 && static_cast<unsigned char>(s[i + 1]) >= 0x90) return false;
    i += len;
  }
  return true;
}

// The argv of a Windows console program is in the ANSI code page (not UTF-8): an accented
// character would give invalid UTF-8 and nlohmann::json::dump() would throw. A string already
// in valid UTF-8 is kept as is; otherwise it is converted from the active code page.
std::string toUtf8(const std::string& s) {
  if (s.empty() || validUtf8(s)) return s;
  int n = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return std::string(s.size(), '?');
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  int m = WideCharToMultiByte(CP_UTF8, 0, w.data(), n, nullptr, 0, nullptr, nullptr);
  if (m <= 0) return std::string(s.size(), '?');
  std::string o(static_cast<size_t>(m), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), n, o.data(), m, nullptr, nullptr);
  return o;
}

// Closes a Windows HANDLE once (nullptr or INVALID_HANDLE_VALUE ignored).
void closeHandle(HANDLE& h) {
  if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
  h = nullptr;
}

// Copy of the host environment WITHOUT the API keys: curl does not need them (the one in use
// arrives on stdin) and must not inherit them. Format: "NAME=value\0 ... \0\0" (UNICODE).
std::vector<wchar_t> environmentWithoutKey() {
  std::vector<wchar_t> out;
  wchar_t* block = GetEnvironmentStringsW();
  if (!block) return out;
  std::vector<std::wstring> drop;  // "NAME=" of the key variables (ASCII)
  for (const char* name : {kApiKeyEnv, kOpenRouterKeyEnv}) {
    std::wstring wide;
    for (const char* c = name; *c; ++c) wide += static_cast<wchar_t>(*c);
    drop.push_back(wide + L'=');
  }
  for (const wchar_t* e = block; *e; e += wcslen(e) + 1) {
    size_t len = wcslen(e);
    bool isKey = std::any_of(drop.begin(), drop.end(), [&](const std::wstring& d) {
      return len >= d.size() && _wcsnicmp(e, d.c_str(), d.size()) == 0;
    });
    if (!isKey) out.insert(out.end(), e, e + len + 1);
  }
  out.push_back(L'\0');  // terminateur du bloc
  if (out.size() == 1) out.push_back(L'\0');
  FreeEnvironmentStringsW(block);
  return out;
}

}  // namespace

// Windows: curl.exe (shipped with Windows 10 1803+ in System32) launched by CreateProcessW, with
// no shell and no PATH lookup (absolute System32 path). The key, the URL and the request body
// are written into an anonymous pipe connected to curl's standard input, which reads them as
// fichier de configuration (-K -) : rien de sensible dans argv, ni dans l'environnement de curl,
// nor on disk. Only the three wanted handles are inherited (attribute list).
int runLive(const LiveConfig& cfg, const std::vector<ChatMessage>& messages, const SseDeltaParser::OnDelta& onDelta,
            std::string& err) {
  err.clear();
  Endpoint endpoint;
  if (const int rc = resolveEndpoint(cfg, endpoint, err); rc != 0) return rc;
  std::vector<ChatMessage> utf8 = messages;
  for (auto& m : utf8) m.content = toUtf8(m.content);
  std::string body = buildChatRequest(utf8, toUtf8(endpoint.model));
  std::string config = "url = " + curlQuote(endpoint.url) + "\n" +
                       "header = " + curlQuote("Authorization: Bearer " + endpoint.key) + "\n" +
                       "header = \"Content-Type: application/json\"\n";
  config += timeoutConfig(cfg);
  for (const auto& header : endpoint.extraHeaders) config += "header = " + curlQuote(header) + "\n";
  config += "data-raw = " + curlQuote(body) + "\n";

  wchar_t sysDir[MAX_PATH];
  UINT sysLen = GetSystemDirectoryW(sysDir, MAX_PATH);
  if (sysLen == 0 || sysLen >= MAX_PATH) {
    err = "Windows system directory not found";
    SecureZeroMemory(config.data(), config.size());
    return 4;
  }
  const std::wstring curlExe = std::wstring(sysDir, sysLen) + L"\\curl.exe";
  if (GetFileAttributesW(curlExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
    err = "curl.exe not found in System32 (Windows 10 1803 or newer required)";
    SecureZeroMemory(config.data(), config.size());
    return 4;
  }

  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof sa;
  sa.bInheritHandle = TRUE;
  HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr, errH = nullptr;
  // curl input pipe (config): a large buffer so the write does not block.
  bool ok = CreatePipe(&inR, &inW, &sa, 1 << 20) && CreatePipe(&outR, &outW, &sa, 0);
  // The ends kept by the host must not be inherited.
  if (ok) ok = SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0) &&
               SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
  // curl stderr: the host's (as on POSIX), otherwise NUL.
  if (ok) {
    HANDLE cur = GetStdHandle(STD_ERROR_HANDLE);
    if (!(cur && cur != INVALID_HANDLE_VALUE &&
          DuplicateHandle(GetCurrentProcess(), cur, GetCurrentProcess(), &errH, 0, TRUE,
                          DUPLICATE_SAME_ACCESS))) {
      errH = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (errH == INVALID_HANDLE_VALUE) ok = false;
    }
  }
  auto cleanup = [&]() {
    closeHandle(inR);
    closeHandle(inW);
    closeHandle(outR);
    closeHandle(outW);
    closeHandle(errH);
    SecureZeroMemory(config.data(), config.size());
  };
  if (!ok) {
    err = "anonymous pipe failed (code " + std::to_string(GetLastError()) + ")";
    cleanup();
    return 4;
  }

  // Only these three handles are inherited by curl.
  HANDLE inherit[3] = {inR, outW, errH};
  SIZE_T attrSize = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
  std::vector<char> attrBuf(attrSize);
  auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
  if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize) ||
      !UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit,
                                 sizeof inherit, nullptr, nullptr)) {
    err = "handle inheritance list failed (code " + std::to_string(GetLastError()) + ")";
    cleanup();
    return 4;
  }
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si;
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = inR;
  si.StartupInfo.hStdOutput = outW;
  si.StartupInfo.hStdError = errH;
  si.lpAttributeList = attrList;
  PROCESS_INFORMATION pi{};
  // curl argv: NO sensitive data (the config arrives on stdin). -q first: no user .curlrc, whose
  // "verbose" or "trace" would print the Authorization header. -i: status and Retry-After.
  std::wstring cmd = L"\"" + curlExe + L"\" -q -sS -N --no-buffer -i --suppress-connect-headers -K -";
  std::vector<wchar_t> env = environmentWithoutKey();
  BOOL created = CreateProcessW(curlExe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW |
                                    CREATE_UNICODE_ENVIRONMENT,
                                env.empty() ? nullptr : env.data(), nullptr, &si.StartupInfo, &pi);
  DWORD createErr = created ? 0 : GetLastError();
  DeleteProcThreadAttributeList(attrList);
  if (!created) {
    err = "CreateProcessW(curl.exe) failed (code " + std::to_string(createErr) + ")";
    cleanup();
    return 4;
  }
  CloseHandle(pi.hThread);
  // Host side: close the ends meant for curl, to detect the end of the stream.
  closeHandle(inR);
  closeHandle(outW);
  closeHandle(errH);

  bool okWrite = true;
  for (size_t off = 0; off < config.size();) {
    DWORD wrote = 0;
    DWORD chunk = static_cast<DWORD>(std::min<size_t>(config.size() - off, 1u << 16));
    if (!WriteFile(inW, config.data() + off, chunk, &wrote, nullptr) || wrote == 0) {
      okWrite = false;  // curl exited before reading everything: its exit code will say why
      break;
    }
    off += wrote;
  }
  SecureZeroMemory(config.data(), config.size());
  config.clear();
  closeHandle(inW);

  // A watcher thread enforces the idle and the total limit: any received byte (an SSE comment included)
  // restarts the idle clock. It ends curl, which makes the blocking read below return.
  using Clock = std::chrono::steady_clock;
  const auto started = Clock::now();
  std::atomic<long long> lastDataMs{0};  // milliseconds since `started`
  std::atomic<bool> idleHit{false}, totalHit{false}, stopWatching{false};
  const long long idleMs = 1000LL * std::max(1, cfg.idleTimeoutSec);
  const long long totalMs = 1000LL * std::max(1, cfg.totalTimeoutSec);
  auto elapsedMs = [&] {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
  };
  std::thread watcher([&] {
    while (!stopWatching.load()) {
      const long long now = elapsedMs();
      const bool total = now >= totalMs;
      const bool idle = now - lastDataMs.load() >= idleMs;
      if (total || idle) {
        (total ? totalHit : idleHit).store(true);
        TerminateProcess(pi.hProcess, 1);
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  });
  size_t received = 0;
  LlmResponse response;
  char buf[8192];
  for (;;) {
    DWORD got = 0;
    if (!ReadFile(outR, buf, sizeof buf, &got, nullptr) || got == 0) break;  // end or broken pipe
    lastDataMs.store(elapsedMs());
    received += got;
    response.feed(std::string_view(buf, got), onDelta);
    if (response.failed()) {  // nothing after an error is wanted: stop this curl
      TerminateProcess(pi.hProcess, 0);
      break;
    }
  }
  stopWatching.store(true);
  watcher.join();
  response.finish(onDelta);
  closeHandle(outR);
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD exitCode = 1;
  GetExitCodeProcess(pi.hProcess, &exitCode);
  CloseHandle(pi.hProcess);
  if (const std::string refused = response.refusal(endpoint.keyEnv, endpoint.key); !refused.empty()) {
    err = refused;
    return 6;
  }
  SecureZeroMemory(endpoint.key.data(), endpoint.key.size());
  // A stream that already said [DONE] is complete: a server that keeps the connection open after it
  // is not a failure.
  if ((idleHit.load() || totalHit.load()) && response.done()) return okWrite ? 0 : 4;
  if (idleHit.load()) {
    err = idleTimeoutMessage(cfg.idleTimeoutSec);
    return 5;
  }
  if (totalHit.load()) {
    err = totalTimeoutMessage(cfg.totalTimeoutSec);
    return 5;
  }
  if (exitCode == 28) {
    err = received == 0 ? connectTimeoutMessage(cfg.connectTimeoutSec) : "LLM request timed out";
    return 5;
  }
  if (exitCode != 0) {
    err = "curl failed (code " + std::to_string(exitCode) + "): check " +
          std::string(kApiUrlEnv) + " and the key " + endpoint.keyEnv;
    return 5;
  }
  if (!okWrite) {
    err = "cannot write to curl";
    return 4;
  }
  if (!response.done()) {
    err = "SSE stream ended without [DONE]";
    return 6;
  }
  return 0;
}

#else  // POSIX
namespace {

// Quoted value for a curl config file: \\ \" \n \r \t \v are the only
// escape sequences recognised by curl in this format.
std::string curlQuote(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    switch (c) {
      case '\\': o += "\\\\"; break;
      case '"': o += "\\\""; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      case '\v': o += "\\v"; break;
      default: o += c;
    }
  }
  o += '"';
  return o;
}

}  // namespace

int runLive(const LiveConfig& cfg, const std::vector<ChatMessage>& messages, const SseDeltaParser::OnDelta& onDelta,
            std::string& err) {
  err.clear();
  Endpoint endpoint;
  if (const int rc = resolveEndpoint(cfg, endpoint, err); rc != 0) return rc;
  std::string body = buildChatRequest(messages, endpoint.model);
  // curl config read on /dev/fd/N: the URL and the key appear neither in argv nor in `ps`,
  // and their quotes/backslashes are escaped (no line or value injection).
  std::string config = "url = " + curlQuote(endpoint.url) + "\n" +
                       "header = " + curlQuote("Authorization: Bearer " + endpoint.key) + "\n" +
                       "header = \"Content-Type: application/json\"\n";
  config += timeoutConfig(cfg);
  for (const auto& header : endpoint.extraHeaders) config += "header = " + curlQuote(header) + "\n";

  int cfgPipe[2] = {-1, -1};
  int bodyPipe[2] = {-1, -1};
  int outPipe[2] = {-1, -1};
  if (::pipe(cfgPipe) != 0 || ::pipe(bodyPipe) != 0 || ::pipe(outPipe) != 0) {
    err = std::string("pipe failed: ") + std::strerror(errno);
    return 4;
  }
  pid_t pid = ::fork();
  if (pid < 0) {
    err = std::string("fork failed: ") + std::strerror(errno);
    return 4;
  }
  if (pid == 0) {
    // Enfant : stdin = corps, stdout = pipe de lecture, config sur cfgPipe[0].
    ::dup2(bodyPipe[0], STDIN_FILENO);
    ::dup2(outPipe[1], STDOUT_FILENO);
    ::close(cfgPipe[1]);
    ::close(bodyPipe[0]);
    ::close(bodyPipe[1]);
    ::close(outPipe[0]);
    ::close(outPipe[1]);
    char fdPath[64];
    std::snprintf(fdPath, sizeof fdPath, "/dev/fd/%d", cfgPipe[0]);
    // The URL is in the configuration (escaped), not in argv. -q first: no user .curlrc, whose
    // "verbose" or "trace" would print the Authorization header. -i: status and Retry-After.
    ::execlp("curl", "curl", "-q", "-sS", "-N", "--no-buffer", "-i", "--suppress-connect-headers", "-X", "POST",
             "--config", fdPath, "--data-binary", "@-", static_cast<char*>(nullptr));
    ::_exit(127);
  }
  ::close(cfgPipe[0]);
  ::close(bodyPipe[0]);
  ::close(outPipe[1]);
  bool okWrite = opensurface::host::writeCurlPipe(cfgPipe[1], config);
  config.clear();
  ::close(cfgPipe[1]);
  okWrite = opensurface::host::writeCurlPipe(bodyPipe[1], body) && okWrite;
  ::close(bodyPipe[1]);

  // Read curl's output with a deadline: any received byte (an SSE comment included) restarts the idle
  // clock; the total clock never restarts. The host kills curl itself so that the message can say which
  // limit was reached.
  using Clock = std::chrono::steady_clock;
  const auto started = Clock::now();
  auto lastData = started;
  const auto idleLimit = std::chrono::seconds(std::max(1, cfg.idleTimeoutSec));
  const auto totalLimit = std::chrono::seconds(std::max(1, cfg.totalTimeoutSec));
  bool idleHit = false, totalHit = false;
  size_t received = 0;
  LlmResponse response;
  char buf[8192];
  while (true) {
    const auto now = Clock::now();
    const auto idleLeft = lastData + idleLimit - now;
    const auto totalLeft = started + totalLimit - now;
    if (totalLeft <= Clock::duration::zero()) {
      totalHit = true;
    } else if (idleLeft <= Clock::duration::zero()) {
      idleHit = true;
    }
    if (idleHit || totalHit) {
      ::kill(pid, SIGTERM);
      break;
    }
    const auto wait = std::min(idleLeft, totalLeft);
    struct pollfd pfd{outPipe[0], POLLIN, 0};
    const int ready = ::poll(&pfd, 1, static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(wait).count()) + 1);
    if (ready < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (ready == 0) continue;  // the deadline check above decides
    ssize_t n = ::read(outPipe[0], buf, sizeof buf);
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (n == 0) break;
    lastData = Clock::now();
    received += static_cast<size_t>(n);
    response.feed(std::string_view(buf, static_cast<size_t>(n)), onDelta);
    if (response.failed()) {  // nothing after an error is wanted: stop this curl
      ::kill(pid, SIGTERM);
      break;
    }
  }
  response.finish(onDelta);
  ::close(outPipe[0]);
  int status = 0;
  while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (const std::string refused = response.refusal(endpoint.keyEnv, endpoint.key); !refused.empty()) {
    err = refused;
    return 6;
  }
  // A stream that already said [DONE] is complete: a server that keeps the connection open after it
  // is not a failure.
  if ((idleHit || totalHit) && response.done()) return okWrite ? 0 : 4;
  if (idleHit) {
    err = idleTimeoutMessage(cfg.idleTimeoutSec);
    return 5;
  }
  if (totalHit) {
    err = totalTimeoutMessage(cfg.totalTimeoutSec);
    return 5;
  }
  if (WIFEXITED(status) && WEXITSTATUS(status) == 28) {
    err = received == 0 ? connectTimeoutMessage(cfg.connectTimeoutSec) : "LLM request timed out";
    return 5;
  }
  if (!okWrite) {
    err = "cannot write to curl";
    return 4;
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    err = "curl failed (code " +
          std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1) +
          "): check " + std::string(kApiUrlEnv) + " and the key " + endpoint.keyEnv;
    return 5;
  }
  if (!response.done()) {
    // Some servers close without [DONE]: that is not a key error.
    err = "SSE stream ended without [DONE]";
    return 6;
  }
  return 0;
}

#endif  // _WIN32

int runLive(const LiveConfig& cfg, const std::string& userPrompt, const std::string& systemPrompt,
            const SseDeltaParser::OnDelta& onDelta, std::string& err) {
  return runLive(cfg, {{"system", systemPrompt}, {"user", userPrompt}}, onDelta, err);
}

}  // namespace opensurface_cli
