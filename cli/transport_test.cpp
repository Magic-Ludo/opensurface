// transport_test — the connect limit and the fixed total limit of the LLM transport, and an answer that
// is complete before its connection closes. In-process against a local socket server (127.0.0.1, port
// chosen by the system); the real curl is launched, no service outside this machine is contacted.
// The two limits have no user setting (connect 10 s, total 600 s): LiveConfig lets this test shorten them.
// POSIX only: on Windows the test prints SKIP and succeeds. The key is a dummy, checked absent from errors.
#include <cstdio>
#include <string>

#if defined(_WIN32)
int main() {
  std::printf("SKIP transport_test: POSIX sockets only\n");
  return 0;
}
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <vector>

#include "live.hpp"

using namespace opensurface_cli;
using Clock = std::chrono::steady_clock;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}
static const char* kDummyKey = "dummy-transport-test-value";

namespace {

// A server that answers every connection with `script`: a callback that writes to the client socket and
// returns when the answer is over. It stops when `stop` is set.
class Server {
 public:
  using Script = void (*)(int client, std::atomic<bool>& stop);
  explicit Server(Script script, int backlog = 8) : script_(script) {
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    ::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
    ::listen(fd_, backlog);
    socklen_t len = sizeof addr;
    ::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len);
    port_ = ntohs(addr.sin_port);
    if (script_) thread_ = std::thread([this] { serve(); });
  }
  ~Server() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    ::close(fd_);
  }
  std::string url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/v1/chat/completions"; }
  int fd() const { return fd_; }
  int port() const { return port_; }

 private:
  void serve() {
    while (!stop_) {
      pollfd p{fd_, POLLIN, 0};
      if (::poll(&p, 1, 100) <= 0) continue;
      const int client = ::accept(fd_, nullptr, nullptr);
      if (client < 0) continue;
      readRequest(client);
      script_(client, stop_);
      ::close(client);
    }
  }
  // Reads the request head and its body, so that closing the socket later does not reset the connection.
  void readRequest(int client) {
    std::string in;
    char buf[4096];
    size_t need = std::string::npos;
    while (!stop_) {
      pollfd p{client, POLLIN, 0};
      if (::poll(&p, 1, 100) <= 0) continue;
      const ssize_t n = ::read(client, buf, sizeof buf);
      if (n <= 0) return;
      in.append(buf, static_cast<size_t>(n));
      const size_t head = in.find("\r\n\r\n");
      if (head == std::string::npos) continue;
      if (need == std::string::npos) {
        const size_t at = in.find("Content-Length: ");
        const size_t length = at == std::string::npos ? 0 : std::strtoul(in.c_str() + at + 16, nullptr, 10);
        need = head + 4 + length;
      }
      if (in.size() >= need) return;
    }
  }
  Script script_;
  int fd_ = -1;
  int port_ = 0;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

void send(int client, const std::string& text) { (void)!::write(client, text.data(), text.size()); }
void head(int client) {
  send(client, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
}
bool wait(std::atomic<bool>& stop, int milliseconds) {
  for (int i = 0; i < milliseconds / 20 && !stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  return !stop;
}
const std::string kEvent = "data: {\"choices\":[{\"delta\":{\"content\":\"hi\"}}]}\n\n";

// Keep-alive comments for ever: the answer never ends and the idle clock never runs out.
void commentsForever(int client, std::atomic<bool>& stop) {
  head(client);
  send(client, kEvent);
  while (wait(stop, 200)) send(client, ": OPENROUTER PROCESSING\n\n");
}
// A complete answer, then the connection is held open for a long time.
void doneThenHold(int client, std::atomic<bool>& stop) {
  head(client);
  send(client, kEvent);
  send(client, "data: [DONE]\n\n");
  wait(stop, 8000);
}

double secondsSince(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

}  // namespace

int main() {
  ::setenv(kApiKeyEnv, kDummyKey, 1);
  for (const char* name : {"http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"})
    ::unsetenv(name);
  ::setenv("NO_PROXY", "127.0.0.1", 1);
  ::setenv("no_proxy", "127.0.0.1", 1);
  ::unsetenv(kApiUrlEnv);
  const std::vector<ChatMessage> messages = {{"system", "s"}, {"user", "u"}};

  check(LiveConfig{}.idleTimeoutSec == 30 && LiveConfig{}.connectTimeoutSec == 10 && LiveConfig{}.totalTimeoutSec == 600,
        "defaults: 30 s idle, 10 s to connect, 600 s in all");

  // Total limit: data never stops, the request still ends at the fixed limit (shortened to 2 s here).
  {
    Server server(commentsForever);
    LiveConfig cfg;
    cfg.apiUrl = server.url();
    cfg.totalTimeoutSec = 2;
    std::string got, err;
    const auto start = Clock::now();
    const int rc = runLive(cfg, messages, [&](std::string_view text) { got += text; }, err);
    const double elapsed = secondsSince(start);
    check(rc == 5, "total limit: a stream that never ends is stopped with code 5 (got " + std::to_string(rc) + ")");
    check(elapsed >= 1.8 && elapsed < 6.0, "total limit: reached after about 2 s, not before and not far after (" +
                                               std::to_string(elapsed) + " s)");
    check(err == totalTimeoutMessage(2) && err.find("2 s") != std::string::npos && err.find("no setting") != std::string::npos,
          "total limit: the message names the limit and says nothing changes it: " + err);
    check(got == "hi", "total limit: the text received before the limit was delivered");
    check(err.find(kDummyKey) == std::string::npos, "total limit: no key in the message");
  }

  // Idle limit with keep-alives: not reached while comments arrive (idle 1 s, comments every 0.2 s, 2.5 s long
  // until the total limit of 2.5 s), so the failure is the total limit and never the idle one.
  {
    Server server(commentsForever);
    LiveConfig cfg;
    cfg.apiUrl = server.url();
    cfg.idleTimeoutSec = 1;
    cfg.totalTimeoutSec = 3;
    std::string err;
    const int rc = runLive(cfg, messages, [](std::string_view) {}, err);
    check(rc == 5 && err == totalTimeoutMessage(3), "keep-alive comments keep the idle clock from running out: " + err);
  }

  // An answer that said [DONE] is complete even when the server keeps the connection open.
  {
    Server server(doneThenHold);
    LiveConfig cfg;
    cfg.apiUrl = server.url();
    cfg.idleTimeoutSec = 1;
    std::string got, err;
    const auto start = Clock::now();
    const int rc = runLive(cfg, messages, [&](std::string_view text) { got += text; }, err);
    check(rc == 0 && got == "hi" && err.empty(), "a complete answer succeeds although the connection stays open (code " +
                                                    std::to_string(rc) + ", " + err + ")");
    check(secondsSince(start) < 5.0, "... and the host does not wait for the server to close it");
  }

  // Connect limit: a listening socket whose queue is full never completes the handshake.
  {
    Server blackhole(nullptr, 0);
    std::vector<int> fillers;
    for (int i = 0; i < 4; ++i) {
      const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
      ::fcntl(fd, F_SETFL, O_NONBLOCK);
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      addr.sin_port = htons(static_cast<uint16_t>(blackhole.port()));
      ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
      fillers.push_back(fd);
    }
    LiveConfig cfg;
    cfg.apiUrl = blackhole.url();
    cfg.connectTimeoutSec = 1;
    cfg.idleTimeoutSec = 30;
    std::string err;
    const auto start = Clock::now();
    const int rc = runLive(cfg, messages, [](std::string_view) {}, err);
    const double elapsed = secondsSince(start);
    for (const int fd : fillers) ::close(fd);
    check(rc == 5 && err == connectTimeoutMessage(1), "connect limit: the message names it: " + err);
    check(elapsed >= 0.8 && elapsed < 6.0, "connect limit: reached after about 1 s (" + std::to_string(elapsed) + " s)");
  }

  std::printf("%s transport_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
#endif
