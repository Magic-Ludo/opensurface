// HostTools checks. Real system values are asserted plausible but never printed.
#include <cstdio>
#include <cmath>
#include <string>

#include "../host_tools.hpp"

using opensurface::host::HostTools;
using opensurface::host::ToolStatus;
using openui::json;

static int fails = 0, total = 0;
static void check(bool ok, const char* what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
}

static bool hasTenthPrecision(const json& result) {
  const double tenths = result.value("percent", -1.0) * 10;
  return tenths >= 0 && tenths <= 1000 && std::abs(tenths - std::round(tenths)) < 1e-9;
}

int main() {
  HostTools tools;
  json r;
  check(tools.callStatus("no.such.tool", json::object(), r) == ToolStatus::NotFound, "unknown tool -> NotFound");
  check(!tools.call("no.such.tool", json::object(), r), "unknown tool -> ToolFn false (tool-not-found)");
  check(tools.callStatus("system.disk", json{{"path", "/etc"}}, r) == ToolStatus::InvalidArgs,
        "system.disk refuses a widget-supplied path");
  check(tools.callStatus("system.cpu", json{{"x", 1}}, r) == ToolStatus::InvalidArgs, "extra args refused");
  check(tools.callStatus("system.memory", json::array(), r) == ToolStatus::InvalidArgs, "non-object args refused");

  check(tools.call("clock.now", json::object(), r) && r.is_object(), "clock.now runs");
  check(r.contains("text") && r["text"].is_string() && r["text"].get<std::string>().size() == 8, "clock text HH:MM:SS");
  check(r.contains("hour") && r["hour"].get<int>() >= 0 && r["hour"].get<int>() < 24, "clock hour plausible");
  check(r.contains("minute") && r["minute"].get<int>() >= 0 && r["minute"].get<int>() < 60, "clock minute plausible");

  // Real system tools: plausible ranges only, values never logged.
  HostTools mem;
  json m;
  check(mem.call("system.memory", json::object(), m) && m.is_object(), "system.memory runs");
  double tot = m.value("totalBytes", 0.0), used = m.value("usedBytes", -1.0), pct = m.value("percent", -1.0);
  check(tot > 0 && used >= 0 && used <= tot, "memory bytes plausible");
  check(pct >= 0 && pct <= 100, "memory percent in [0,100]");
  check(hasTenthPrecision(m), "memory percent has at most one decimal");
  check(m["usedBytes"].is_number_integer() && m["totalBytes"].is_number_integer() &&
            m["availableBytes"].is_number_integer(), "memory bytes are integers");

  HostTools cpu;
  json c1, c2;
  check(cpu.call("system.cpu", json::object(), c1), "system.cpu first sample runs");
  check(c1.value("percent", -1.0) >= 0 && c1.value("percent", 101.0) <= 100, "cpu percent in [0,100]");
  check(cpu.call("system.cpu", json::object(), c2), "system.cpu second sample runs");
  check(hasTenthPrecision(c1) && hasTenthPrecision(c2), "CPU percent has at most one decimal");

  HostTools dsk;
  json d;
  check(dsk.call("system.disk", json::object(), d), "system.disk runs");
  check(d.value("totalBytes", 0.0) > 0 && d.value("percent", -1.0) >= 0 && d.value("percent", 101.0) <= 100,
        "disk values plausible");
  check(hasTenthPrecision(d), "disk percent has at most one decimal");
  check(d["usedBytes"].is_number_integer() && d["totalBytes"].is_number_integer() &&
            d["availableBytes"].is_number_integer() && d["freeBytes"].is_number_integer(), "disk bytes are integers");
  std::printf("%s host_tools_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
