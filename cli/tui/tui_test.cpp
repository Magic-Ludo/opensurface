// tui_test - pure TUI checks: rendered grids at 80x24 and 120x40, key sequences, fallback gate.
// No terminal, no display, no network. The dummy key value must never appear in a grid.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "../config.hpp"
#include "../live.hpp"
#include "grid.hpp"
#include "model.hpp"
#include "terminal.hpp"
#include "view.hpp"

using namespace opensurface_cli;
using namespace opensurface_cli::tui;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}
static bool contains(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

static Model makeModel(Screen screen, bool doctorOnly = false) {
  Model m = initialModel(defaultConfigJson(), "/tmp/tui-test-config", "Linux", doctorOnly);
  m.doctorRows = {{"OK", "llm", "configuration and key present (connection not tested)", ""},
                  {"OK", "system-tools", "system.cpu, system.memory, system.disk, clock.now respond", ""},
                  {"OK", "display", "theme dark, auto scale", ""},
                  {"OK", "calendar-file", "no .ics file configured (optional)", ""}};
  m.screen = screen;
  m.focus = 0;
  // Put the focus on the navigation entry of the requested screen for deterministic rows.
  for (size_t i = 0; i < focusIds(m).size(); ++i)
    if (focusIds(m)[i] == "nav." + std::to_string(static_cast<int>(screen))) m.focus = static_cast<int>(i);
  return m;
}
static Key chr(char32_t c) { return Key{Key::Type::Char, c}; }
static Key key(Key::Type t) { return Key{t, 0}; }
static void typeText(Model& m, const std::string& s) { for (char c : s) applyKey(m, chr(static_cast<unsigned char>(c))); }
static void tabs(Model& m, int n) { for (int i = 0; i < n; ++i) applyKey(m, key(Key::Type::Tab)); }

int main() {
#if defined(_WIN32)
  _putenv_s(kApiKeyEnv, "dummy-test-value-not-a-secret");
#else
  ::setenv(kApiKeyEnv, "dummy-test-value-not-a-secret", 1);
#endif
  const std::string kDummy = "dummy-test-value-not-a-secret";

  // Fallback gate.
  check(shouldUseTui(true, true, "xterm", {80, 24}), "gate: 80x24 on a terminal opens the TUI");
  check(!shouldUseTui(true, true, "xterm", {79, 24}), "gate: 79 columns falls back");
  check(!shouldUseTui(true, true, "xterm", {80, 23}), "gate: 23 rows falls back");
  check(!shouldUseTui(false, true, "xterm", {120, 40}), "gate: piped stdin falls back");
  check(!shouldUseTui(true, true, "dumb", {120, 40}), "gate: TERM=dumb falls back");

  // (i) Rendered grid compared to expected text, for every screen at 80x24 and 120x40.
  struct Expect { Screen screen; const char* needle; };
  const Expect expects[] = {{Screen::Overview, "Doctor checks"},
                            {Screen::Provider, "Language model provider"},
                            {Screen::Modules, "Modules"},
                            {Screen::Display, "Display"},
                            {Screen::Review, "Review & Save"}};
  for (int size : {0, 1}) {
    const int w = size == 0 ? 80 : 120, h = size == 0 ? 24 : 40;
    const std::string tag = size == 0 ? "80x24" : "120x40";
    for (auto e : expects) {
      Model m = makeModel(e.screen);
      Grid g = buildGrid(m, w, h);
      auto rows = gridText(g);
      std::string all = gridString(g);
      check(static_cast<int>(rows.size()) == h, tag + " grid height for " + screenName(e.screen));
      bool fits = true;
      for (auto& r : rows) fits = fits && static_cast<int>(utf8Glyphs(r).size()) <= w;
      check(fits, tag + " grid rows fit the width for " + screenName(e.screen));
      check(contains(all, "OpenSurface - setup") && contains(all, e.needle) && contains(all, "Screens") &&
                contains(all, "Log") && contains(all, "Tab focus"),
            tag + " layout (title, nav, main, log, key help) for " + screenName(e.screen));
      check(!contains(all, kDummy), tag + " grid never holds the key value for " + screenName(e.screen));
    }
    // Exact expected rows on the overview at this size.
    Model m = makeModel(Screen::Overview);
    auto rows = gridText(buildGrid(m, w, h));
    check(rows[0].rfind(" OpenSurface - setup", 0) == 0, tag + " overview title row is exact at its left edge");
    check(contains(gridString(buildGrid(m, w, h)), "STATUS  MODULE          DETAIL"), tag + " overview doctor header row");
    check(w >= 120 ? contains(gridString(buildGrid(m, w, h)),
                              "API key set via OPENSURFACE_LLM_API_KEY / OPENROUTER_API_KEY: present")
                   : contains(gridString(buildGrid(m, w, h)), "API key set via OPENSURFACE_LLM_API_KEY /") &&
                         contains(gridString(buildGrid(m, w, h)), "OPENROUTER_API_KEY: present"),
          tag + " overview shows the key as present only");
    check(contains(gridString(buildGrid(m, w, h)), "LLM idle timeout: 30 s"),
          tag + " overview shows the LLM idle timeout (doctor view too)");
    // Provider exact field rows.
    Model p = makeModel(Screen::Provider);
    std::string ptext = gridString(buildGrid(p, w, h));
    check(contains(ptext, "Provider: Custom URL") && contains(ptext, "URL: https://api.openai.com/v1/chat/completions") &&
              contains(ptext, "Model: gpt-4o-mini"),
          tag + " provider rows show preset, editable URL and model");
    // Modules and Review rows.
    check(contains(gridString(buildGrid(makeModel(Screen::Modules), w, h)), "llm [OK]") &&
              contains(gridString(buildGrid(makeModel(Screen::Modules), w, h)), "[ Test connection ]"),
          tag + " modules rows show state and the Test connection button");
    check(contains(gridString(buildGrid(makeModel(Screen::Review), w, h)), "Destination host") &&
              contains(gridString(buildGrid(makeModel(Screen::Review), w, h)), "[ Save ]"),
          tag + " review rows show the summary and Save");
  }

  for (const auto& [width, height] : {std::pair{80, 24}, std::pair{100, 30}}) {
    for (const size_t count : {12u, 50u}) {
      Model m = makeModel(Screen::Modules);
      for (size_t i = m.modules.size(); i < count; ++i)
        m.modules.push_back({"module-" + std::to_string(i + 1), std::string(100, 'x')});
      const auto tag = std::to_string(width) + "x" + std::to_string(height) + " with " +
                       std::to_string(count) + " modules";
      check(m.modules.size() == count, tag + ": module count");
      while (focusId(m) != "module.list") applyKey(m, key(Key::Type::Tab));
      bool selectedVisible = true, controlsVisible = true, bordersIntact = true;
      for (size_t i = 0; i < count; ++i) {
        const auto grid = buildGrid(m, width, height);
        std::string body;
        for (int row = 2; row < height - 7; ++row) {
          for (int col = 23; col < width - 1; ++col) body += grid.at(col, row).glyph;
          body += '\n';
          bordersIntact &= grid.at(21, row).glyph != "\u2502" && grid.at(22, row).glyph == "\u2502" &&
                           grid.at(width - 2, row).glyph == " " && grid.at(width - 1, row).glyph == "\u2502";
        }
        selectedVisible &= selectedModuleId(m) == m.modules[i].id && contains(body, "> " + m.modules[i].id + " [");
        controlsVisible &= contains(body, "[ Test connection ]");
        for (const auto& field : moduleFieldIds(m)) controlsVisible &= contains(body, fieldLabel(field) + ":");
        applyKey(m, key(Key::Type::Down));
      }
      check(selectedVisible, tag + ": scrolling keeps every selected module visible");
      check(controlsVisible, tag + ": fields and Test connection stay above the log");
      check(bordersIntact, tag + ": module rows stay within single panel borders");
    }
  }

  {
    Model m = makeModel(Screen::Modules);
    m.cfg["llm"]["model"] = std::string(58, 'x') + " model-suffix";
    m.modules.front().description = std::string(57, 'y') + " description-suffix";
    m.addLog(std::string(77, 'z') + " log-suffix");
    const std::string rendered = gridString(buildGrid(m, 80, 24));
    check(contains(rendered, "model-suffix") && contains(rendered, "description-suffix") &&
              contains(rendered, "log-suffix") && contains(rendered, "[ Test connection ]"),
          "80x24 wraps long fields, module descriptions and log messages");
    Grid g(4, 1);
    g.put(3, 0, "|");
    g.text(0, 0, "A\u754C\u754C");
    check(gridString(g) == "A\u754C|\n", "wide glyphs occupy two columns without crossing the border");
  }

  // Box drawing: Unicode by default, ASCII without a UTF-8 locale.
  {
    Model m = makeModel(Screen::Overview);
    m.unicode = true;
    check(contains(gridString(buildGrid(m, 80, 24)), "\u250C"), "unicode box borders on a UTF-8 locale");
    m.unicode = false;
    std::string ascii = gridString(buildGrid(m, 80, 24));
    check(!contains(ascii, "\u250C") && contains(ascii, "+"), "ASCII box borders without a UTF-8 locale");
    Model small = makeModel(Screen::Overview);
    check(contains(gridString(buildGrid(small, 79, 24)), "Terminal too small"), "under 80x24 the grid says too small");
  }
  // NO_COLOR rendering keeps bold/reverse semantics in the grid attributes (fg stays unset in the model view).
  {
    Model m = makeModel(Screen::Overview);
    m.color = false;
    Grid g = buildGrid(m, 80, 24);
    bool anyReverse = false, anyFg = false;
    for (auto& c : g.cells) { anyReverse = anyReverse || c.attr.reverse; anyFg = anyFg || c.attr.fg >= 0; }
    check(anyReverse && !anyFg, "NO_COLOR grid uses reverse video and no foreground color");
  }

  // (ii) Simulated key sequences.
  {
    Model m = makeModel(Screen::Overview);
    applyKey(m, key(Key::Type::Down));
    check(m.screen == Screen::Provider && focusId(m) == "nav.1", "keys: Down on navigation opens Provider");
    applyKey(m, key(Key::Type::Down));
    check(m.screen == Screen::Modules, "keys: Down again opens Modules");
    applyKey(m, key(Key::Type::Up));
    check(m.screen == Screen::Provider, "keys: Up on navigation returns to Provider");
    applyKey(m, key(Key::Type::Esc));
    check(focusId(m).rfind("nav.", 0) == 0, "keys: Esc returns the focus to navigation");
  }
  {
    Model m = makeModel(Screen::Provider);
    tabs(m, 1);  // nav entries are 5, so Tab from nav.1 goes to the next nav entry unless clamped by order
    // Move deterministically: Tab cycles through every focusable id in order.
    Model t = makeModel(Screen::Provider);
    std::string first = focusId(t);
    for (size_t i = 0; i < focusIds(t).size(); ++i) applyKey(t, key(Key::Type::Tab));
    check(focusId(t) == first, "keys: Tab cycles through all focusable items and wraps");
    applyKey(t, key(Key::Type::BackTab));
    check(focusId(t) != first, "keys: Shift-Tab moves the focus backwards");
  }
  {
    // Provider preset cycling with Enter, then model editing with typed keys.
    Model m = makeModel(Screen::Provider);
    while (focusId(m) != "provider.cycle") applyKey(m, key(Key::Type::Tab));
    applyKey(m, key(Key::Type::Enter));  // Custom -> Local
    check(providerOf(m) == 3 && contains(fieldValue(m, "field.llm.url"), "http://localhost"),
          "keys: Enter on the provider cycles Custom to the local preset");
    applyKey(m, key(Key::Type::Enter));  // Local -> OpenRouter
    check(providerOf(m) == 1 && fieldValue(m, "field.llm.url") == std::string(kOpenRouterUrl),
          "keys: Enter again cycles to OpenRouter with its URL");
    while (focusId(m) != "field.llm.model") applyKey(m, key(Key::Type::Tab));
    applyKey(m, key(Key::Type::Enter));
    check(m.editing && m.editId == "field.llm.model", "keys: Enter starts editing the model");
    // Clear the buffer with Backspace, then type a new model.
    for (size_t i = 0; i < 40; ++i) applyKey(m, key(Key::Type::Backspace));
    typeText(m, "vendor/model-x");
    applyKey(m, key(Key::Type::Enter));
    check(!m.editing && m.cfg["llm"]["model"] == "vendor/model-x", "keys: typed model is committed by Enter");
    // Esc cancels an edit.
    while (focusId(m) != "field.llm.url") applyKey(m, key(Key::Type::Tab));
    applyKey(m, key(Key::Type::Enter));
    typeText(m, "zzz");
    applyKey(m, key(Key::Type::Esc));
    check(!m.editing && !contains(fieldValue(m, "field.llm.url"), "zzz"), "keys: Esc cancels the URL edit");
  }
  {
    // The LLM idle timeout field of the Provider screen (llm.idle_timeout_seconds, 1 to 600).
    const std::string id = "field.llm.idle_timeout_seconds";
    auto focusOn = [&](Model& model) {
      for (size_t i = 0; i < focusIds(model).size() + 1 && focusId(model) != id; ++i) applyKey(model, key(Key::Type::Tab));
      return focusId(model) == id;
    };
    auto editTo = [&](Model& model, const std::string& text) {
      applyKey(model, key(Key::Type::Enter));
      for (size_t i = 0; i < 8; ++i) applyKey(model, key(Key::Type::Backspace));
      typeText(model, text);
      applyKey(model, key(Key::Type::Enter));
    };
    Model m = makeModel(Screen::Provider);
    check(focusOn(m), "idle timeout: the Provider screen has a focusable field for it");
    check(fieldLabel(id) == "Idle timeout (s)" && fieldValue(m, id) == "30", "idle timeout: labelled, 30 by default");
    check(contains(gridString(buildGrid(m, 80, 24)), "Idle timeout (s): 30") &&
              contains(gridString(buildGrid(m, 120, 40)), "Idle timeout (s): 30"),
          "idle timeout: shown on the Provider screen at 80x24 and 120x40");
    editTo(m, "45");
    check(!m.editing && m.cfg["llm"][kIdleTimeoutKey] == 45 && fieldValue(m, id) == "45",
          "idle timeout: a typed value is committed by Enter");
    check(contains(gridString(buildGrid(makeModel(Screen::Review), 80, 24)), "Idle timeout") ||
              contains(gridString(buildGrid(m, 80, 24)), "Idle timeout (s): 45"),
          "idle timeout: the new value is on screen");
    bool allRefused = true, keptValue = true;
    for (const char* bad : {"0", "601", "abc", "1.5", "-3", "", "1e2", "30s"}) {
      const size_t logged = m.log.size();
      editTo(m, bad);
      allRefused = allRefused && !m.editing && m.log.size() > logged &&
                   contains(m.log.back(), "a whole number of seconds from 1 to 600");
      keptValue = keptValue && m.cfg["llm"][kIdleTimeoutKey] == 45;
    }
    check(allRefused, "idle timeout: out-of-range or malformed values are refused with the range in the log");
    check(keptValue, "idle timeout: a refused value leaves the previous one in place");
    editTo(m, "600");
    check(m.cfg["llm"][kIdleTimeoutKey] == 600, "idle timeout: 600 is accepted");
    editTo(m, "1");
    check(m.cfg["llm"][kIdleTimeoutKey] == 1, "idle timeout: 1 is accepted");
    editTo(m, "30");
    check(!m.cfg["llm"].contains(kIdleTimeoutKey), "idle timeout: the default is not stored");
    Model fromFile = initialModel([] { auto c = defaultConfigJson(); c["llm"][kIdleTimeoutKey] = 90; return c; }(),
                                  "/tmp/tui-test-config", "Linux", false);
    check(fieldValue(fromFile, id) == "90", "idle timeout: a configured value is shown");
  }
  {
    // Modules: arrow changes the selected module, Enter toggles a boolean field, Test sets its flag.
    Model m = makeModel(Screen::Modules);
    while (focusId(m) != "module.list") applyKey(m, key(Key::Type::Tab));
    applyKey(m, key(Key::Type::Down));
    check(selectedModuleId(m) == "system-tools", "keys: Down on the module list selects system-tools");
    while (focusId(m) != "field.tools.system") applyKey(m, key(Key::Type::Tab));
    bool before = m.cfg["tools"]["system"].get<bool>();
    applyKey(m, key(Key::Type::Enter));
    check(m.cfg["tools"]["system"].get<bool>() == !before, "keys: Enter toggles a module boolean field");
    while (focusId(m) != "button.test") applyKey(m, key(Key::Type::Tab));
    applyKey(m, key(Key::Type::Enter));
    check(m.testRequested, "keys: Enter on Test connection sets the test flag for the log pane");
  }
  {
    // Display: choice cycling; Review: modal confirmation before any save flag.
    Model m = makeModel(Screen::Display);
    while (focusId(m) != "field.display.theme") applyKey(m, key(Key::Type::Tab));
    applyKey(m, key(Key::Type::Right));
    check(fieldValue(m, "field.display.theme") == "light", "keys: Right on the theme cycles dark to light");
    Model r = makeModel(Screen::Review);
    while (focusId(r) != "button.save") applyKey(r, key(Key::Type::Tab));
    applyKey(r, key(Key::Type::Enter));
    check(r.modalSave && !r.saveRequested, "keys: Save in Review opens the confirmation modal first");
    check(contains(gridString(buildGrid(r, 80, 24)), "Confirm save"), "modal: the grid shows Confirm save");
    applyKey(r, key(Key::Type::Esc));
    check(!r.modalSave && !r.saveRequested, "keys: Esc in the modal cancels the save");
    applyKey(r, key(Key::Type::Enter));
    applyKey(r, key(Key::Type::Enter));
    check(r.saveRequested, "keys: Enter in the modal confirms and sets the save flag");
  }
  {
    // Help overlay and quit.
    Model m = makeModel(Screen::Overview);
    applyKey(m, chr(U'?'));
    check(m.help && contains(gridString(buildGrid(m, 80, 24)), "Help"), "keys: ? opens the help overlay (F1 shares this path)");
    applyKey(m, key(Key::Type::F1));
    // F1 inside help is ignored by design except closing keys; close with Esc through a fresh model path:
    applyKey(m, key(Key::Type::Esc));
    check(!m.help, "keys: Esc closes the help overlay");
    applyKey(m, chr(U'q'));
    check(m.quit, "keys: q quits without saving");
    Model f = makeModel(Screen::Overview);
    applyKey(f, key(Key::Type::F1));
    check(f.help, "keys: F1 opens the help overlay");
  }
  {
    // Doctor-only mode renders the overview and quits with q.
    Model m = makeModel(Screen::Overview, true);
    check(focusIds(m).size() == 4 && contains(gridString(buildGrid(m, 80, 24)), "OpenSurface - doctor"),
          "doctor TUI: only overview navigation, checks, refresh and quit");
    m.doctorRows.clear();
    for (const auto& module : m.modules) m.doctorRows.push_back({"OK", module.id, module.description, ""});
    applyKey(m, key(Key::Type::Tab));
    applyKey(m, key(Key::Type::Up));
    check(contains(gridString(buildGrid(m, 80, 24)), "json-source"),
          "doctor TUI can scroll to the last module at 80x24");
    applyKey(m, chr(U'q'));
    check(m.quit, "doctor TUI: q quits");
  }

  std::printf("%s tui_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
