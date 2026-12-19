// Surface + queries (needs a display, Xvfb): fake tools at mount, simulated refresh
// in place with focus kept, unknown tool keeps defaults. No real system values.
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Input.H>

#include "../../renderer/fltk/openui_fltk.hpp"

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
static bool has(const std::vector<std::string>& t, const std::string& s) {
  for (auto& x : t) if (x == s) return true;
  return false;
}

int main() {
  auto lib = openui::Library::fromJson(openui::json::parse(slurp(QUERY_TEST_LIBRARY)));
  lib.setBindable("Input", "value");
  lib.setBindable("Select", "value");

  int value = 10;
  openui::ToolFn fake = [&](const std::string& tool, const openui::json&, openui::json& result) {
    if (tool == "fake.cpu") { result = {{"percent", value}}; return true; }
    return false;
  };

  Fl_Double_Window win(640, 400, "query-surface-test");
  openui::Stream stream(lib);
  stream.feed(
      "$name = \"Ada\"\n"
      "cpu = Query(\"fake.cpu\", {}, {percent: 0}, 2)\n"
      "bad = Query(\"no.such\", {}, {percent: 7}, 2)\n"
      "root = Stack([Metric(\"CPU %\", cpu.percent), Metric(\"Bad\", bad.percent), Input(\"name\", \"Name\", $name)])");
  openui_fltk::Surface surface(&win, stream);
  surface.setQueryTools(fake);
  win.end();
  win.show();
  surface.refresh(true);
  for (int i = 0; i < 4; ++i) Fl::wait(0.01);

  auto texts = surface.visibleTexts();
  check(has(texts, "10"), "fake query value shown at mount");
  check(has(texts, "7"), "unknown-tool query keeps its defaults");
  check(surface.queryErrors().size() == 1 && surface.queryErrors()[0].code == "tool-not-found",
        "surface records tool-not-found");

  Fl_Widget* in = surface.findWidget("Input");
  check(in != nullptr, "input exists");
  int rebuilds = surface.rebuilds();
  if (in) {
    in->take_focus();
    static_cast<Fl_Input*>(in)->insert_position(3);
  }
  value = 66;
  check(surface.runQueriesNow(), "simulated refresh applies the new fake value");
  for (int i = 0; i < 4; ++i) Fl::wait(0.01);
  check(has(surface.visibleTexts(), "66"), "metric updated in place after simulated refresh");
  check(surface.findWidget("Input") == in, "same Input widget after refresh");
  check(Fl::focus() == in, "focus kept after simulated refresh");
  check(surface.rebuilds() == rebuilds, "no rebuild on query refresh");

  // Real Fl::add_timeout path: shorten the interval, then only pump events.
  surface.setQueryRefreshInterval("cpu", 0.05);
  surface.refresh(true);
  value = 77;
  bool ticked = false;
  for (int i = 0; i < 100 && !ticked; ++i) {
    Fl::wait(0.05);
    ticked = has(surface.visibleTexts(), "77");
  }
  check(ticked, "Fl::add_timeout refresh updates the metric without an explicit call");
  check(Fl::focus() == in, "focus kept after the timer refresh");

  win.hide();
  std::printf("%s query_surface_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
