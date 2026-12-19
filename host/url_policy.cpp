// LLM / connector URL policy (declared in modules.hpp). Kept out of modules.cpp so the network
// code (net.cpp) and the modules can both use it without a library cycle.
#include <cctype>
#include <string>

#include "modules.hpp"

namespace opensurface::host {

namespace {

std::string lowerAscii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

}  // namespace

LlmUrlCheck checkLlmUrl(const std::string& url) {
  LlmUrlCheck out;
  auto refuse = [&](std::string reason) {
    out.ok = false;
    out.reason = std::move(reason);
    return out;
  };
  if (url.empty()) return refuse("empty URL");
  for (unsigned char c : url)
    if (c <= 0x20 || c == 0x7f) return refuse("URL contains whitespace or control characters");
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) return refuse("URL has no scheme (expected https://, or http:// to localhost)");
  const std::string scheme = lowerAscii(url.substr(0, schemeEnd));
  if (scheme != "https" && scheme != "http")
    return refuse("scheme '" + scheme + "' is not allowed (expected https, or http to localhost)");
  const size_t authBegin = schemeEnd + 3;
  size_t authEnd = url.find_first_of("/?#", authBegin);
  if (authEnd == std::string::npos) authEnd = url.size();
  const std::string authority = url.substr(authBegin, authEnd - authBegin);
  if (authority.empty()) return refuse("URL has no host");
  const bool hasCredentials = authority.find('@') != std::string::npos;
  const std::string hostPort = hasCredentials ? authority.substr(authority.rfind('@') + 1) : authority;
  // Extract the host (without port); brackets for IPv6 literals.
  std::string host;
  std::string port;
  if (!hostPort.empty() && hostPort.front() == '[') {
    const size_t close = hostPort.find(']');
    if (close == std::string::npos) return refuse("URL has a malformed IPv6 host");
    host = hostPort.substr(1, close - 1);
    if (close + 1 < hostPort.size()) {
      if (hostPort[close + 1] != ':') return refuse("URL has a malformed authority");
      port = hostPort.substr(close + 2);
    }
  } else {
    if (hostPort.find(':') != hostPort.rfind(':')) return refuse("IPv6 hosts must be written in brackets, e.g. [::1]");
    const size_t colon = hostPort.find(':');
    host = colon == std::string::npos ? hostPort : hostPort.substr(0, colon);
    if (colon != std::string::npos) port = hostPort.substr(colon + 1);
  }
  out.host = host;
  if (host.empty()) return refuse("URL has no host");
  if (!port.empty() &&
      (port.find_first_not_of("0123456789") != std::string::npos || port.size() > 5))
    return refuse("URL has an invalid port");
  if (hasCredentials) return refuse("URL contains embedded credentials, which are not allowed");
  if (scheme == "http") {
    const std::string h = lowerAscii(host);
    if (h != "localhost" && h != "127.0.0.1" && h != "::1")
      return refuse("http is only allowed to localhost, 127.0.0.1 or ::1; use https for any other host");
  }
  out.ok = true;
  out.reason.clear();
  return out;
}

std::string llmUrlRefusal(const std::string& url) {
  const LlmUrlCheck c = checkLlmUrl(url);
  if (c.ok) return {};
  return "refused LLM API URL (host: " + (c.host.empty() ? std::string("(none)") : c.host) + "): " + c.reason;
}

}  // namespace opensurface::host
