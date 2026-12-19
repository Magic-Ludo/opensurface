// Hardened HTTP GET for the connectors: the `curl` subprocess, never a shell, never a widget URL.
//
// Same design as the live transport (cli/live.cpp), with what a long-lived connector needs on top:
//   - `-q` first (no user .curlrc), the URL and the headers are written to curl's standard input
//     as a config file (`-K -`): nothing sensitive in argv, `ps` or curl's environment;
//   - the key variables and every variable named in HttpRequest::scrubEnv (the one that holds a
//     private URL) are removed from curl's environment;
//   - a connect timeout and a total timeout (curl's own, plus a host-side deadline that kills curl);
//   - a body cap enforced while reading, not only from Content-Length;
//   - redirects are never followed by curl: this layer follows at most `maxRedirects`, and only to
//     the same scheme, host and port as the first URL;
//   - https only, plus http to localhost / 127.0.0.1 / ::1 (local test servers); no credentials
//     inside a URL (checkLlmUrl policy).
// No message produced here contains a URL, a query string or a header value: at most a host name.
#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace opensurface::host {

enum class FetchError {
  None,         // 2xx
  BadUrl,       // refused by the URL policy, nothing was sent
  Unavailable,  // curl could not be started
  Transport,    // DNS, connection, TLS, reset...
  Timeout,      // connect or total timeout
  TooLarge,     // body above HttpLimits::maxBodyBytes
  Redirect,     // redirect refused (other host/scheme/port, too many hops, no Location)
  Http,         // a non-2xx status (`status` is set)
};
const char* fetchErrorName(FetchError e);  // "none", "bad-url", "unavailable", "transport", ...

struct HttpLimits {
  int connectTimeoutSec = 5;
  int totalTimeoutSec = 15;  // the whole call, redirects included
  size_t maxBodyBytes = 1 << 20;
  int maxRedirects = 3;
};

std::string curlTimeoutConfig(int connectSeconds, int totalSeconds);

#if !defined(_WIN32)
// Write to a curl input pipe without delivering SIGPIPE to the host on early exit.
bool writeCurlPipe(int fd, std::string_view data);
#endif

struct HttpRequest {
  std::string url;                   // private: never logged, never printed
  std::vector<std::string> headers;  // "Name: value"; no control characters (checked)
  HttpLimits limits;
  std::vector<std::string> scrubEnv;  // environment variable NAMES removed from curl's environment
};

struct HttpResponse {
  FetchError error = FetchError::None;
  int status = 0;             // last HTTP status seen (0 when none)
  std::string body;           // only when error == None
  std::string contentType;
  int retryAfterSeconds = 0;  // numeric Retry-After, capped at one hour; 0 when absent
  std::string message;        // English, no URL, safe to print
  bool ok() const { return error == FetchError::None; }
};

// A fetch function, injectable: connectors take one so tests can run without curl.
using FetchFn = std::function<HttpResponse(const HttpRequest&)>;

// The real transport (curl subprocess). Thread safe: any number of threads may call it.
HttpResponse httpGet(const HttpRequest& request);

// URL helpers (also used by the tests).
struct UrlParts {
  std::string scheme;  // lower case
  std::string host;    // lower case, without brackets
  int port = 0;        // effective port (443 for https, 80 for http when absent)
  std::string target;  // path and query, starts with '/'
};
bool parseUrl(const std::string& url, UrlParts& out);
// Resolves a Location header against `base`; false when it cannot be read as a URL.
bool resolveLocation(const UrlParts& base, const std::string& location, std::string& absoluteUrl);

// True when `url` is allowed as a connector URL (https, or http to localhost). `reason` names
// only the host and the rule, never the URL.
bool connectorUrlAllowed(const std::string& url, std::string& reason);

}  // namespace opensurface::host
