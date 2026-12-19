#include "net.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cstring>

#include "modules.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace opensurface::host {

std::string curlTimeoutConfig(int connectSeconds, int totalSeconds) {
  return "connect-timeout = " + std::to_string(std::max(1, std::min(connectSeconds, totalSeconds))) + "\n" +
         "max-time = " + std::to_string(std::max(1, totalSeconds)) + "\n";
}

#if !defined(_WIN32)
bool writeCurlPipe(int fd, std::string_view data) {
  sigset_t pipeSignal, previous, pending;
  sigemptyset(&pipeSignal);
  sigaddset(&pipeSignal, SIGPIPE);
  if (pthread_sigmask(SIG_BLOCK, &pipeSignal, &previous) != 0) return false;
  const bool alreadyPending = sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) == 1;
  while (!data.empty()) {
    const ssize_t written = ::write(fd, data.data(), data.size());
    if (written > 0) {
      data.remove_prefix(static_cast<size_t>(written));
      continue;
    }
    if (written < 0 && errno == EINTR) continue;
    if (written < 0 && errno == EPIPE && !alreadyPending) {
      const timespec zero{0, 0};
      while (sigtimedwait(&pipeSignal, nullptr, &zero) < 0 && errno == EINTR) {}
    }
    break;
  }
  pthread_sigmask(SIG_SETMASK, &previous, nullptr);
  return data.empty();
}
#endif

const char* fetchErrorName(FetchError e) {
  switch (e) {
    case FetchError::None: return "none";
    case FetchError::BadUrl: return "bad-url";
    case FetchError::Unavailable: return "unavailable";
    case FetchError::Transport: return "transport";
    case FetchError::Timeout: return "timeout";
    case FetchError::TooLarge: return "too-large";
    case FetchError::Redirect: return "redirect";
    case FetchError::Http: return "http";
  }
  return "transport";
}

namespace {

using Clock = std::chrono::steady_clock;

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

HttpResponse fail(FetchError e, std::string message, int status = 0) {
  HttpResponse r;
  r.error = e;
  r.status = status;
  r.message = std::move(message);
  return r;
}

bool isLoopback(const std::string& host) { return host == "localhost" || host == "127.0.0.1" || host == "::1"; }

// Quoted value for a curl config file; also prevents any config line injection.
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

bool hasControl(const std::string& s) {
  return std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

// What one curl run produced.
struct Raw {
  bool spawnFailed = false;
  std::string spawnError;
  int exitCode = -1;
  bool deadline = false;  // the host-side deadline killed curl
  bool overflow = false;  // the output cap was reached and curl was killed
  std::string out;        // headers + body
};

std::string buildConfig(const std::string& url, const UrlParts& parts, const HttpRequest& req, int maxTime) {
  const HttpLimits& l = req.limits;
  std::string c = "url = " + curlQuote(url) + "\n";
  c += "header = " + curlQuote("User-Agent: opensurface-connector/1") + "\n";
  for (const auto& h : req.headers) c += "header = " + curlQuote(h) + "\n";
  c += curlTimeoutConfig(l.connectTimeoutSec, maxTime);
  c += "max-filesize = " + std::to_string(l.maxBodyBytes) + "\n";
  c += "proto = " + curlQuote("=" + parts.scheme) + "\n";  // exactly the scheme that was validated
  c += "globoff\n";
  if (isLoopback(parts.host)) c += "noproxy = \"*\"\n";  // a local test server is never behind a proxy
  return c;
}

const char* const kAlwaysScrubbed[] = {"OPENSURFACE_LLM_API_KEY", "OPENROUTER_API_KEY"};

#if defined(_WIN32)

void closeHandle(HANDLE& h) {
  if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
  h = nullptr;
}

std::vector<wchar_t> environmentWithout(const std::vector<std::string>& names) {
  std::vector<wchar_t> out;
  wchar_t* block = GetEnvironmentStringsW();
  if (!block) return out;
  std::vector<std::wstring> drop;
  auto add = [&](const std::string& name) {
    std::wstring w;
    for (char c : name) w += static_cast<wchar_t>(static_cast<unsigned char>(c));
    drop.push_back(w + L'=');
  };
  for (const char* n : kAlwaysScrubbed) add(n);
  for (const auto& n : names) add(n);
  for (const wchar_t* e = block; *e; e += wcslen(e) + 1) {
    const size_t len = wcslen(e);
    const bool isDropped = std::any_of(drop.begin(), drop.end(), [&](const std::wstring& d) {
      return len >= d.size() && _wcsnicmp(e, d.c_str(), d.size()) == 0;
    });
    if (!isDropped) out.insert(out.end(), e, e + len + 1);
  }
  out.push_back(L'\0');
  if (out.size() == 1) out.push_back(L'\0');
  FreeEnvironmentStringsW(block);
  return out;
}

Raw runCurl(const std::string& configIn, const HttpRequest& req, int maxTime, size_t outputCap) {
  Raw raw;
  std::string config = configIn;
  wchar_t sysDir[MAX_PATH];
  const UINT sysLen = GetSystemDirectoryW(sysDir, MAX_PATH);
  if (sysLen == 0 || sysLen >= MAX_PATH) {
    raw.spawnFailed = true;
    raw.spawnError = "Windows system directory not found";
    return raw;
  }
  const std::wstring curlExe = std::wstring(sysDir, sysLen) + L"\\curl.exe";
  if (GetFileAttributesW(curlExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
    raw.spawnFailed = true;
    raw.spawnError = "curl.exe not found in System32 (Windows 10 1803 or newer required)";
    return raw;
  }
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof sa;
  sa.bInheritHandle = TRUE;
  HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr, errH = nullptr;
  bool ok = CreatePipe(&inR, &inW, &sa, 1 << 16) && CreatePipe(&outR, &outW, &sa, 0);
  if (ok) ok = SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0) && SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
  if (ok) {
    errH = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
    if (errH == INVALID_HANDLE_VALUE) {
      errH = nullptr;
      ok = false;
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
    raw.spawnFailed = true;
    raw.spawnError = "anonymous pipe failed (code " + std::to_string(GetLastError()) + ")";
    cleanup();
    return raw;
  }
  HANDLE inherit[3] = {inR, outW, errH};
  SIZE_T attrSize = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
  std::vector<char> attrBuf(attrSize);
  auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
  if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize) ||
      !UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr,
                                 nullptr)) {
    raw.spawnFailed = true;
    raw.spawnError = "handle inheritance list failed (code " + std::to_string(GetLastError()) + ")";
    cleanup();
    return raw;
  }
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si;
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = inR;
  si.StartupInfo.hStdOutput = outW;
  si.StartupInfo.hStdError = errH;
  si.lpAttributeList = attrList;
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + curlExe + L"\" -q -sS -i --suppress-connect-headers -K -";
  std::vector<wchar_t> env = environmentWithout(req.scrubEnv);
  const BOOL created = CreateProcessW(curlExe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                      EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                      env.empty() ? nullptr : env.data(), nullptr, &si.StartupInfo, &pi);
  const DWORD createErr = created ? 0 : GetLastError();
  DeleteProcThreadAttributeList(attrList);
  if (!created) {
    raw.spawnFailed = true;
    raw.spawnError = "CreateProcessW(curl.exe) failed (code " + std::to_string(createErr) + ")";
    cleanup();
    return raw;
  }
  CloseHandle(pi.hThread);
  closeHandle(inR);
  closeHandle(outW);
  closeHandle(errH);
  for (size_t off = 0; off < config.size();) {
    DWORD wrote = 0;
    const DWORD chunk = static_cast<DWORD>(std::min<size_t>(config.size() - off, 1u << 14));
    if (!WriteFile(inW, config.data() + off, chunk, &wrote, nullptr) || wrote == 0) break;
    off += wrote;
  }
  SecureZeroMemory(config.data(), config.size());
  closeHandle(inW);

  const auto deadline = Clock::now() + std::chrono::seconds(maxTime + 2);
  char buf[16384];
  for (;;) {
    DWORD avail = 0;
    if (!PeekNamedPipe(outR, nullptr, 0, nullptr, &avail, nullptr)) break;  // broken pipe: curl is done
    if (avail == 0) {
      if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
        // Exited: drain what is left (the pipe may still hold data), then stop.
        if (!PeekNamedPipe(outR, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) break;
      } else {
        if (Clock::now() > deadline) {
          raw.deadline = true;
          TerminateProcess(pi.hProcess, 1);
          break;
        }
        Sleep(10);
        continue;
      }
    }
    DWORD got = 0;
    if (!ReadFile(outR, buf, static_cast<DWORD>(std::min<size_t>(sizeof buf, avail)), &got, nullptr) || got == 0) break;
    raw.out.append(buf, got);
    if (raw.out.size() > outputCap) {
      raw.overflow = true;
      TerminateProcess(pi.hProcess, 1);
      break;
    }
  }
  closeHandle(outR);
  WaitForSingleObject(pi.hProcess, 5000);
  DWORD exitCode = 1;
  GetExitCodeProcess(pi.hProcess, &exitCode);
  CloseHandle(pi.hProcess);
  raw.exitCode = static_cast<int>(exitCode);
  return raw;
}

#else  // POSIX

// The environment of the host without the key variables and `extra` (names).
std::vector<std::string> environmentWithout(const std::vector<std::string>& extra) {
  std::vector<std::string> out;
  for (char** e = environ; e && *e; ++e) {
    const std::string entry = *e;
    const size_t eq = entry.find('=');
    const std::string name = entry.substr(0, eq);
    bool drop = std::find(extra.begin(), extra.end(), name) != extra.end();
    for (const char* n : kAlwaysScrubbed) drop = drop || name == n;
    if (!drop) out.push_back(entry);
  }
  return out;
}

Raw runCurl(const std::string& configIn, const HttpRequest& req, int maxTime, size_t outputCap) {
  Raw raw;
  std::string config = configIn;
  int cfgPipe[2] = {-1, -1};
  int outPipe[2] = {-1, -1};
  auto closeFd = [](int& fd) {
    if (fd >= 0) ::close(fd);
    fd = -1;
  };
  auto cloexec = [](int fd) { ::fcntl(fd, F_SETFD, ::fcntl(fd, F_GETFD) | FD_CLOEXEC); };
  if (::pipe(cfgPipe) != 0 || ::pipe(outPipe) != 0) {
    raw.spawnFailed = true;
    raw.spawnError = "pipe failed";
    closeFd(cfgPipe[0]);
    closeFd(cfgPipe[1]);
    closeFd(outPipe[0]);
    closeFd(outPipe[1]);
    return raw;
  }
  // Every end is close-on-exec: another thread spawning at the same time cannot inherit them.
  // The dup2 targets 0 and 1 below are not.
  for (int fd : {cfgPipe[0], cfgPipe[1], outPipe[0], outPipe[1]}) cloexec(fd);

  std::vector<std::string> envStrings = environmentWithout(req.scrubEnv);
  std::vector<char*> envp;
  for (auto& s : envStrings) envp.push_back(s.data());
  envp.push_back(nullptr);
  std::vector<std::string> args = {"curl", "-q", "-sS", "-i", "--suppress-connect-headers", "-K", "-"};
  std::vector<char*> argv;
  for (auto& s : args) argv.push_back(s.data());
  argv.push_back(nullptr);

  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, cfgPipe[0], STDIN_FILENO);
  posix_spawn_file_actions_adddup2(&fa, outPipe[1], STDOUT_FILENO);
  posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  pid_t pid = 0;
  const int rc = ::posix_spawnp(&pid, "curl", &fa, nullptr, argv.data(), envp.data());
  posix_spawn_file_actions_destroy(&fa);
  closeFd(cfgPipe[0]);
  closeFd(outPipe[1]);
  if (rc != 0) {
    raw.spawnFailed = true;
    raw.spawnError = "cannot start curl (is it installed and on PATH?)";
    closeFd(cfgPipe[1]);
    closeFd(outPipe[0]);
    return raw;
  }

  writeCurlPipe(cfgPipe[1], config);
  std::fill(config.begin(), config.end(), '\0');
  closeFd(cfgPipe[1]);

  const auto deadline = Clock::now() + std::chrono::seconds(maxTime + 2);
  char buf[16384];
  for (;;) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    if (left <= 0) {
      raw.deadline = true;
      ::kill(pid, SIGKILL);
      break;
    }
    pollfd p{outPipe[0], POLLIN, 0};
    const int pr = ::poll(&p, 1, static_cast<int>(std::min<long long>(left, 1000)));
    if (pr < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (pr == 0) continue;
    const ssize_t n = ::read(outPipe[0], buf, sizeof buf);
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (n == 0) break;  // end of output: curl closed its stdout
    raw.out.append(buf, static_cast<size_t>(n));
    if (raw.out.size() > outputCap) {
      raw.overflow = true;
      ::kill(pid, SIGKILL);
      break;
    }
  }
  closeFd(outPipe[0]);
  int status = 0;
  while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  raw.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return raw;
}

#endif

// "HTTP/1.1 200 OK" / "HTTP/2 200" -> 200, 0 when unreadable.
int statusOf(const std::string& line) {
  const size_t sp = line.find(' ');
  if (sp == std::string::npos || line.compare(0, 5, "HTTP/") != 0) return 0;
  int v = 0;
  size_t i = sp + 1, digits = 0;
  while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i])) && digits < 4) {
    v = v * 10 + (line[i] - '0');
    ++i;
    ++digits;
  }
  return digits == 3 ? v : 0;
}

struct Parsed {
  bool ok = false;
  int status = 0;
  std::string location, contentType;
  int retryAfter = 0;
  std::string body;
};

// Splits "headers CRLF CRLF body", skipping 1xx blocks.
Parsed parseOutput(const std::string& out) {
  Parsed p;
  size_t pos = 0;
  for (int guard = 0; guard < 8; ++guard) {
    const size_t end = out.find("\r\n\r\n", pos);
    if (end == std::string::npos) return p;
    const std::string block = out.substr(pos, end - pos);
    pos = end + 4;
    const size_t eol = block.find("\r\n");
    p.status = statusOf(block.substr(0, eol));
    if (p.status == 0) return p;
    if (p.status >= 100 && p.status < 200) continue;
    p.location.clear();
    p.contentType.clear();
    p.retryAfter = 0;
    size_t at = eol == std::string::npos ? block.size() : eol + 2;
    while (at < block.size()) {
      size_t next = block.find("\r\n", at);
      if (next == std::string::npos) next = block.size();
      const std::string line = block.substr(at, next - at);
      at = next + 2;
      const size_t colon = line.find(':');
      if (colon == std::string::npos) continue;
      const std::string name = lower(line.substr(0, colon));
      size_t vb = line.find_first_not_of(" \t", colon + 1);
      std::string value = vb == std::string::npos ? "" : line.substr(vb);
      while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
      if (name == "location") p.location = value;
      else if (name == "content-type") p.contentType = value.substr(0, 100);
      else if (name == "retry-after") {
        if (!value.empty() && value.size() <= 7 && value.find_first_not_of("0123456789") == std::string::npos)
          p.retryAfter = std::min(3600, std::atoi(value.c_str()));
      }
    }
    p.body = out.substr(pos);
    p.ok = true;
    return p;
  }
  return p;
}

}  // namespace

bool parseUrl(const std::string& url, UrlParts& out) {
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) return false;
  UrlParts p;
  p.scheme = lower(url.substr(0, schemeEnd));
  const size_t authBegin = schemeEnd + 3;
  size_t authEnd = url.find_first_of("/?#", authBegin);
  if (authEnd == std::string::npos) authEnd = url.size();
  std::string authority = url.substr(authBegin, authEnd - authBegin);
  if (authority.empty() || authority.find('@') != std::string::npos) return false;
  std::string port;
  if (authority.front() == '[') {
    const size_t close = authority.find(']');
    if (close == std::string::npos) return false;
    p.host = lower(authority.substr(1, close - 1));
    if (close + 1 < authority.size()) {
      if (authority[close + 1] != ':') return false;
      port = authority.substr(close + 2);
    }
  } else {
    const size_t colon = authority.find(':');
    p.host = lower(colon == std::string::npos ? authority : authority.substr(0, colon));
    if (colon != std::string::npos) port = authority.substr(colon + 1);
  }
  if (p.host.empty()) return false;
  if (!port.empty()) {
    if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) return false;
    p.port = std::atoi(port.c_str());
  } else {
    p.port = p.scheme == "https" ? 443 : 80;
  }
  std::string rest = authEnd < url.size() ? url.substr(authEnd) : "/";
  const size_t hash = rest.find('#');
  if (hash != std::string::npos) rest.resize(hash);
  if (rest.empty() || rest[0] == '?') rest = "/" + rest;
  p.target = rest;
  out = std::move(p);
  return true;
}

bool resolveLocation(const UrlParts& base, const std::string& location, std::string& absoluteUrl) {
  if (location.empty() || hasControl(location) || location.find(' ') != std::string::npos) return false;
  auto authority = [&] {
    std::string a = base.host.find(':') != std::string::npos ? "[" + base.host + "]" : base.host;
    const int dflt = base.scheme == "https" ? 443 : 80;
    if (base.port != dflt) a += ":" + std::to_string(base.port);
    return a;
  };
  if (location.find("://") != std::string::npos) {
    absoluteUrl = location;
  } else if (location.compare(0, 2, "//") == 0) {
    absoluteUrl = base.scheme + ":" + location;
  } else if (location[0] == '/') {
    absoluteUrl = base.scheme + "://" + authority() + location;
  } else if (location[0] == '?') {
    const size_t q = base.target.find('?');
    absoluteUrl = base.scheme + "://" + authority() + base.target.substr(0, q) + location;
  } else {
    std::string dir = base.target.substr(0, base.target.find('?'));
    dir.resize(dir.rfind('/') + 1);
    absoluteUrl = base.scheme + "://" + authority() + dir + location;
  }
  return true;
}

bool connectorUrlAllowed(const std::string& url, std::string& reason) {
  const LlmUrlCheck c = checkLlmUrl(url);
  if (c.ok) {
    reason.clear();
    return true;
  }
  reason = "refused URL (host: " + (c.host.empty() ? std::string("(none)") : c.host) + "): " + c.reason;
  return false;
}

HttpResponse httpGet(const HttpRequest& req) {
  for (const auto& h : req.headers)
    if (hasControl(h)) return fail(FetchError::BadUrl, "refused request header: control character");
  std::string reason;
  if (!connectorUrlAllowed(req.url, reason)) return fail(FetchError::BadUrl, reason);
  UrlParts first;
  if (!parseUrl(req.url, first)) return fail(FetchError::BadUrl, "refused URL: cannot be read");

  const auto started = Clock::now();
  const int total = std::max(2, req.limits.totalTimeoutSec);
  std::string url = req.url;
  UrlParts cur = first;
  for (int hop = 0;; ++hop) {
    const int elapsed = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - started).count());
    const int left = total - elapsed;
    if (left <= 0) return fail(FetchError::Timeout, "total timeout reached (host: " + cur.host + ")");
    std::string config = buildConfig(url, cur, req, left);
    const size_t outputCap = req.limits.maxBodyBytes + 65536;
    Raw raw = runCurl(config, req, left, outputCap);
    std::fill(config.begin(), config.end(), '\0');
    if (raw.spawnFailed) return fail(FetchError::Unavailable, raw.spawnError);
    if (raw.deadline) return fail(FetchError::Timeout, "timed out (host: " + cur.host + ")");
    if (raw.overflow) return fail(FetchError::TooLarge, "response larger than the allowed size (host: " + cur.host + ")");
    if (raw.exitCode != 0) {
      const std::string where = " (host: " + cur.host + ")";
      switch (raw.exitCode) {
        case 28: return fail(FetchError::Timeout, "timed out" + where);
        case 63: return fail(FetchError::TooLarge, "response larger than the allowed size" + where);
        case 6: return fail(FetchError::Transport, "cannot resolve host" + where);
        case 7: return fail(FetchError::Transport, "connection refused or unreachable" + where);
        case 35: case 51: case 58: case 59: case 60: case 64: case 66: case 77: case 80: case 82: case 83: case 90: case 91:
          return fail(FetchError::Transport, "TLS error" + where);
        case 52: return fail(FetchError::Transport, "empty reply from server" + where);
        case 56: return fail(FetchError::Transport, "connection reset" + where);
        default: return fail(FetchError::Transport, "curl failed with code " + std::to_string(raw.exitCode) + where);
      }
    }
    Parsed p = parseOutput(raw.out);
    if (!p.ok) return fail(FetchError::Transport, "unreadable HTTP answer (host: " + cur.host + ")");
    if (p.status >= 300 && p.status < 400 && p.status != 304) {
      if (hop >= req.limits.maxRedirects) return fail(FetchError::Redirect, "too many redirects (host: " + cur.host + ")", p.status);
      std::string next;
      UrlParts np;
      if (p.location.empty() || !resolveLocation(cur, p.location, next) || !parseUrl(next, np))
        return fail(FetchError::Redirect, "unusable redirect (host: " + cur.host + ")", p.status);
      if (np.scheme != first.scheme || np.host != first.host || np.port != first.port)
        return fail(FetchError::Redirect,
                    "redirect to another host or scheme refused (from " + first.host + " to " + np.host + ")", p.status);
      std::string r2;
      if (!connectorUrlAllowed(next, r2)) return fail(FetchError::Redirect, "redirect refused: " + r2, p.status);
      url = std::move(next);
      cur = std::move(np);
      continue;
    }
    HttpResponse r;
    r.status = p.status;
    r.contentType = p.contentType;
    r.retryAfterSeconds = p.retryAfter;
    if (p.status < 200 || p.status >= 300) {
      r.error = FetchError::Http;
      r.message = "HTTP " + std::to_string(p.status) + " (host: " + cur.host + ")";
      return r;
    }
    if (p.body.size() > req.limits.maxBodyBytes)
      return fail(FetchError::TooLarge, "response larger than the allowed size (host: " + cur.host + ")", p.status);
    r.body = std::move(p.body);
    return r;
  }
}

}  // namespace opensurface::host
