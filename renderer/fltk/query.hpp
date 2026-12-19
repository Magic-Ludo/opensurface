// Query execution for the FLTK Surface: runs Query statements against an injectable
// tool function (openui::ToolFn, the same shape as openui::Session), keeps the latest
// result in the Stream via setResolved, discards stale results, and reports
// tool-not-found like the spec (6.1). Timers live in Surface (Fl::add_timeout);
// this controller is display-free so it can be tested headless.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "openui/core.hpp"

namespace openui_fltk {

struct QueryError {
  std::string code;  // tool-not-found
  std::string statementId;
  std::string tool;
};

struct QueryCall {
  std::string statementId;
  std::string tool;
  openui::json args;
};

class QueryController {
 public:
  using ToolFn = openui::ToolFn;
  explicit QueryController(ToolFn tools = nullptr) : tools_(std::move(tools)) {}

  void setTools(ToolFn tools) { tools_ = std::move(tools); }
  bool hasTools() const { return static_cast<bool>(tools_); }

  void setRefreshInterval(const std::string& statementId, double seconds) { intervals_[statementId] = seconds; }
  void setDefaultRefreshInterval(double seconds) { defaultInterval_ = seconds; }
  // Override, then per-tool default (clock.now 1s, system.* 2s), then the default interval.
  double refreshInterval(const std::string& statementId, const std::string& tool) const;
  // The spec interval from the core (ToolCallSpec::refreshSeconds, 4th Query argument)
  // replaces the per-tool default when present; an explicit override still wins.
  double refreshIntervalFor(const openui::ToolCallSpec& spec) const;
  double nextRefreshSeconds(const openui::Result& r) const;  // smallest positive interval, 0 = no timer

  struct Fetch {
    std::string id;
    std::string tool;
    openui::json args;
    std::string key;
    std::uint64_t generation = 0;
  };

  // Fetches to start for `r` (new/changed args, or all when force). Starting a fetch
  // supersedes any older fetch for the same statement: its result becomes stale.
  std::vector<Fetch> beginFetches(const openui::Result& r, bool force = false);
  // Applies a finished fetch; returns false when it is stale (superseded) and discards it.
  bool completeFetch(const Fetch& f, const openui::json& result, openui::Stream& stream);
  void failFetch(const Fetch& f);  // records tool-not-found when the fetch is still current

  // Synchronous execution (mount, simulated refresh): begin + call + complete/fail.
  // Returns true when at least one result was applied (the caller should re-evaluate).
  bool executePending(const openui::Result& r, openui::Stream& stream, bool force = false);

  const std::vector<QueryError>& errors() const { return errors_; }
  const std::vector<QueryCall>& calls() const { return calls_; }
  void reset();

  // Kept for hosts that parse sources without the core: extracts the 4th Query
  // argument from source text. Normal code uses ToolCallSpec::refreshSeconds.
  static std::map<std::string, double> parseRefreshIntervals(std::string_view source);
  static std::string keyFor(const openui::ToolCallSpec& spec);

 private:
  ToolFn tools_;
  std::map<std::string, std::string> lastKey_;
  std::map<std::string, std::uint64_t> generations_;
  std::map<std::string, double> intervals_;
  double defaultInterval_ = 0;
  std::vector<QueryError> errors_;
  std::vector<QueryCall> calls_;
};

// The real read-only host tools (host/host_tools.hpp), one registry per caller.
openui::ToolFn defaultHostToolFn();

}  // namespace openui_fltk
