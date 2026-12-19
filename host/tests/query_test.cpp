// QueryController checks (display-free): fake deterministic tools, simulated refresh,
// stale-result discard, unknown tool. Plus a real system.memory pass through the
// default host registry on Linux (plausible ranges only, values never printed).
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "../../renderer/fltk/query.hpp"
#include "../host_tools.hpp"

#ifndef QUERY_TEST_LIBRARY
#define QUERY_TEST_LIBRARY "fixtures/upstream-1.0/library.json"
#endif

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}
static std::string slurp(const char* p) { std::ifstream f(p, std::ios::binary); std::ostringstream s; s << f.rdbuf(); return s.str(); }

int main() {
  auto lib = openui::Library::fromJson(openui::json::parse(slurp(QUERY_TEST_LIBRARY)));
  lib.setBindable("Input", "value");

  int cpuValue = 10;
  int calls = 0;
  openui::ToolFn fake = [&](const std::string& tool, const openui::json& args, openui::json& result) {
    ++calls;
    (void)args;
    if (tool == "fake.cpu") { result = {{"percent", cpuValue}}; return true; }
    if (tool == "fake.echo") { result = {{"percent", args.value("v", 0)}}; return true; }
    return false;
  };

  // Mount: query runs once, metric shows the fake result instead of defaults.
  {
    openui::Stream stream(lib);
    stream.feed("cpu = Query(\"fake.cpu\", {}, {percent: 0}, 2)\nroot = Stack([Metric(\"CPU %\", cpu.percent)])");
    openui::Result before = stream.end();
    openui_fltk::QueryController qc(fake);
    check(qc.executePending(before, stream), "mount applies the fake result");
    openui::Result after = stream.end();
    auto root = openui::toJson(after.root).dump();
    check(root.find("\"value\":10") != std::string::npos, "metric shows the fetched percent");
    check(calls == 1, "tool called once at mount");
    check(!qc.executePending(after, stream), "unchanged args do not refetch");
    check(calls == 1, "tool still called once");
    cpuValue = 55;
    check(qc.executePending(after, stream, true), "simulated refresh (force) refetches");
    check(openui::toJson(stream.end().root).dump().find("\"value\":55") != std::string::npos,
          "metric updated after simulated refresh");
  }

  // Unknown tool: tool-not-found, defaults stay visible.
  {
    openui::Stream stream(lib);
    stream.feed("x = Query(\"no.such\", {}, {percent: 3})\nroot = Stack([Metric(\"X\", x.percent)])");
    openui::Result r = stream.end();
    openui_fltk::QueryController qc(fake);
    check(!qc.executePending(r, stream), "unknown tool applies nothing");
    check(qc.errors().size() == 1 && qc.errors()[0].code == "tool-not-found" &&
              qc.errors()[0].statementId == "x" && qc.errors()[0].tool == "no.such",
          "unknown tool -> tool-not-found error");
    check(openui::toJson(stream.end().root).dump().find("\"value\":3") != std::string::npos,
          "defaults stay visible after unknown tool");
  }

  // Stale: a fetch superseded by changed args is discarded.
  {
    openui::Stream stream(lib);
    stream.feed("$v = 1\ncpu = Query(\"fake.echo\", {v: $v}, {percent: 0})\nroot = Stack([Metric(\"CPU %\", cpu.percent)])");
    openui::Result r1 = stream.end();
    openui_fltk::QueryController qc(fake);
    auto f1 = qc.beginFetches(r1);
    check(f1.size() == 1, "stale test: first fetch begins");
    stream.setState("$v", openui::Value::number(2));
    openui::Result r2 = stream.end();
    auto f2 = qc.beginFetches(r2);
    check(f2.size() == 1, "stale test: changed args begin a new fetch");
    check(!qc.completeFetch(f1[0], {{"percent", 99}}, stream), "stale result is discarded");
    check(openui::toJson(stream.end().root).dump().find("99") == std::string::npos, "stale value never rendered");
    check(qc.completeFetch(f2[0], {{"percent", 2}}, stream), "current result applies");
    check(openui::toJson(stream.end().root).dump().find("\"value\":2") != std::string::npos, "current value rendered");
  }

  // Intervals: explicit map, per-tool defaults, source parsing.
  {
    openui_fltk::QueryController qc(fake);
    check(qc.refreshInterval("a", "clock.now") == 1.0, "clock.now default interval 1s");
    check(qc.refreshInterval("b", "system.cpu") == 2.0, "system.* default interval 2s");
    qc.setRefreshInterval("a", 5);
    check(qc.refreshInterval("a", "clock.now") == 5.0, "explicit interval wins");
    // Core exposure: the 4th Query argument lands in Result.queries and the
    // controller prefers it over the per-tool default.
    {
      openui::Stream s2(lib);
      s2.feed("cpu = Query(\"system.cpu\", {}, {percent: 0}, 7)\nclk = Query(\"clock.now\", {}, {})\nroot = Stack([Metric(\"CPU %\", cpu.percent)])");
      openui::Result rr = s2.end();
      check(rr.queries.size() == 2 && rr.queries[0].refreshSeconds == 7.0, "core exposes refreshSeconds (7)");
      check(rr.queries.size() == 2 && rr.queries[1].refreshSeconds == 0.0, "absent refreshSeconds is 0");
      openui_fltk::QueryController qc2(fake);
      check(rr.queries.size() == 2 && qc2.refreshIntervalFor(rr.queries[0]) == 7.0,
            "spec interval replaces the per-tool default");
      check(rr.queries.size() == 2 && qc2.refreshIntervalFor(rr.queries[1]) == 1.0,
            "no spec interval keeps the per-tool default");
      qc2.setRefreshInterval("cpu", 3);
      check(rr.queries.size() == 2 && qc2.refreshIntervalFor(rr.queries[0]) == 3.0, "explicit override wins over spec");
    }
    auto parsed = openui_fltk::QueryController::parseRefreshIntervals(
        "cpu = Query(\"system.cpu\", {}, {percent: 0}, 2)\nclk = Query(\"clock.now\", {}, {}, 0.5)\n"
        "x = Query(\"fake.cpu\", {}, {})\n");
    check(parsed.size() == 2 && parsed["cpu"] == 2.0 && parsed["clk"] == 0.5, "refreshSeconds parsed from source");
  }

  // Real host tool through the controller (Linux): mount system.memory, plausible only.
#if !defined(_WIN32)
  {
    openui::Stream stream(lib);
    stream.feed("mem = Query(\"system.memory\", {}, {percent: 0})\nroot = Stack([Metric(\"Memory %\", mem.percent)])");
    openui::Result r = stream.end();
    openui_fltk::QueryController qc(openui_fltk::defaultHostToolFn());
    check(qc.executePending(r, stream), "real system.memory applies through the controller");
    check(qc.errors().empty(), "real system.memory: no error");
    const openui::Value* v = nullptr;
    // Root is Stack -> children[0] Metric props value; inspect via canonical JSON without printing it.
    auto j = openui::toJson(stream.end().root);
    bool plausible = false;
    if (j.contains("props") && j["props"].contains("children") && j["props"]["children"].is_array() &&
        !j["props"]["children"].empty()) {
      auto mv = j["props"]["children"][0]["props"]["value"];
      plausible = mv.is_number() && mv.get<double>() >= 0 && mv.get<double>() <= 100;
    }
    (void)v;
    check(plausible, "real memory percent in [0,100] (value not printed)");
  }
#endif
  std::printf("%s query_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
