#include "view.hpp"

#include <algorithm>

namespace opensurface_cli::tui {
namespace {

struct BoxChars { const char* tl; const char* tr; const char* bl; const char* br; const char* h; const char* v; };
BoxChars boxFor(bool unicode) {
  return unicode ? BoxChars{"\u250C", "\u2510", "\u2514", "\u2518", "\u2500", "\u2502"}
                 : BoxChars{"+", "+", "+", "+", "-", "|"};
}
void drawBox(Grid& g, int x, int y, int w, int h, bool unicode, Attr attr = {}) {
  if (w < 2 || h < 2) return;
  auto b = boxFor(unicode);
  g.put(x, y, b.tl, attr); g.put(x + w - 1, y, b.tr, attr);
  g.put(x, y + h - 1, b.bl, attr); g.put(x + w - 1, y + h - 1, b.br, attr);
  for (int i = x + 1; i < x + w - 1; ++i) { g.put(i, y, b.h, attr); g.put(i, y + h - 1, b.h, attr); }
  for (int j = y + 1; j < y + h - 1; ++j) { g.put(x, j, b.v, attr); g.put(x + w - 1, j, b.v, attr); }
}
Attr statusAttr(const Model& m, const std::string& status) {
  if (!m.color) return status == "OK" ? Attr{true, false, false, -1} : Attr{true, status != "OK", false, -1};
  return Attr{status != "OK", false, false, status == "OK" ? 32 : status == "WARN" ? 33 : 31};
}
Attr focusAttr(const Model& m, bool focused) {
  if (!focused) return {};
  if (!m.color) return Attr{true, true, false, -1};
  return Attr{true, true, false, -1};
}
int layoutColumns(const std::string& glyph) {
  const int width = glyphColumns(glyph);
  return width < 0 ? 1 : width;
}
std::string clip(const std::string& s, size_t n) {
  std::string out;
  for (const auto& glyph : utf8Glyphs(s)) {
    const auto columns = static_cast<size_t>(layoutColumns(glyph));
    if (columns > n) break;
    out += glyph;
    n -= columns;
  }
  return out;
}
std::vector<std::string> wrap(const std::string& text, int width) {
  if (width < 2) return {};
  const auto glyphs = utf8Glyphs(text);
  std::vector<std::string> lines;
  for (size_t start = 0; start < glyphs.size();) {
    size_t end = start, space = start;
    int used = 0;
    for (; end < glyphs.size() && glyphs[end] != "\n"; ++end) {
      const int columns = layoutColumns(glyphs[end]);
      if (used + columns > width) break;
      if (glyphs[end] == " ") space = end;
      used += columns;
    }
    if (end < glyphs.size() && glyphs[end] != "\n" && space > start && glyphs[end] != " ") end = space;
    std::string line;
    for (size_t i = start; i < end; ++i) line += glyphs[i];
    lines.push_back(std::move(line));
    start = end;
    while (start < glyphs.size() && glyphs[start] == " ") ++start;
    if (start < glyphs.size() && glyphs[start] == "\n") ++start;
  }
  return lines;
}
int wrappedText(Grid& g, int x, int y, int w, int end, const std::string& text, Attr attr = {}) {
  for (const auto& line : wrap(text, w)) {
    if (y >= end) break;
    g.text(x, y++, line, attr);
  }
  return y;
}
std::vector<std::string> fieldLines(const Model& m, const std::string& id, int width) {
  const bool editing = m.editing && m.editId == id;
  return wrap(fieldLabel(id) + ": " + (editing ? m.editBuffer + "_" : fieldValue(m, id)), width);
}
int fieldRow(Grid& g, const Model& m, int x, int y, int w, const std::string& id, int maxRows = 1) {
  const bool focused = focusId(m) == id;
  const bool editing = m.editing && m.editId == id;
  const auto lines = fieldLines(m, id, w);
  const size_t count = std::min(lines.size(), static_cast<size_t>(maxRows));
  const size_t start = editing ? lines.size() - count : 0;
  for (size_t i = start; i < start + count; ++i) {
    g.text(x, y, lines[i], focusAttr(m, focused));
    if (focused) g.fill(x, y, w, 1, focusAttr(m, true));
    ++y;
  }
  return y;
}
int buttonRow(Grid& g, const Model& m, int x, int y, int w, const std::string& id) {
  const bool focused = focusId(m) == id;
  g.text(x, y, clip(fieldValue(m, id), static_cast<size_t>(std::max(0, w))), focusAttr(m, focused));
  if (focused) g.fill(x, y, w, 1, focusAttr(m, true));
  return y + 1;
}
void doctorTable(Grid& g, const Model& m, int x, int y, int w, int maxRows) {
  const bool focused = focusId(m) == "doctor.list";
  g.text(x, y, "STATUS  MODULE          DETAIL", Attr{true, focused, false, -1});
  int row = y + 1;
  const auto from = std::min(static_cast<size_t>(m.doctorOffset), m.doctorRows.size());
  for (size_t i = from; i < m.doctorRows.size(); ++i) {
    if (row >= y + maxRows) break;
    const auto& r = m.doctorRows[i];
    std::string line = r.status + std::string(r.status.size() < 8 ? 8 - r.status.size() : 1, ' ') + r.module +
                       std::string(r.module.size() < 16 ? 16 - r.module.size() : 1, ' ') + r.detail;
    row = wrappedText(g, x, row, w, y + maxRows, line, statusAttr(m, r.status));
    if (r.status == "FAIL" && !r.repair.empty() && row < y + maxRows) {
      row = wrappedText(g, x + 8, row, w - 8, y + maxRows, "repair: " + r.repair);
    }
  }
}
void centeredBox(Grid& g, const Model& m, int bw, int bh, const std::string& title,
                 const std::vector<std::string>& lines) {
  int x = std::max(0, (g.w - bw) / 2), y = std::max(0, (g.h - bh) / 2);
  for (int j = y; j < y + bh && j < g.h; ++j)
    for (int i = x; i < x + bw && i < g.w; ++i) g.put(i, j, " ", Attr{false, true, false, -1});
  drawBox(g, x, y, bw, bh, m.unicode, Attr{false, true, false, -1});
  g.text(x + 2, y, " " + title + " ", Attr{true, true, false, -1});
  int row = y + 1;
  for (const auto& line : lines)
    row = wrappedText(g, x + 2, row, bw - 4, y + bh - 1, line.empty() ? " " : line, Attr{false, true, false, -1});
}

}  // namespace

Grid buildGrid(const Model& m, int width, int height) {
  Grid g(width, height);
  if (width < 80 || height < 24) {
    g.text(0, 0, "Terminal too small: the full-screen setup needs at least 80x24.");
    g.text(0, 1, "Enlarge the terminal, or run setup outside a terminal for the line-by-line wizard.");
    return g;
  }
  const Attr titleAttr = m.color ? Attr{true, true, false, -1} : Attr{true, true, false, -1};
  // Title bar.
  g.fill(0, 0, width, 1, titleAttr);
  g.text(1, 0, m.doctorOnly ? "OpenSurface - doctor" : "OpenSurface - setup", titleAttr);
  std::string right = "config: " + m.configDir;
  g.text(std::max(1, width - static_cast<int>(utf8Glyphs(right).size()) - 1), 0, clip(right, static_cast<size_t>(width / 2)), titleAttr);

  const int logH = 5;
  const int helpY = height - 1;
  const int logY = helpY - logH;
  const int bodyY = 1;
  const int bodyH = logY - bodyY;
  const int navW = 22;
  drawBox(g, 0, bodyY, navW + 1, bodyH, m.unicode);
  drawBox(g, navW, bodyY, width - navW, bodyH, m.unicode);
  g.put(navW, bodyY, m.unicode ? "\u252C" : "+");
  g.put(navW, bodyY + bodyH - 1, m.unicode ? "\u2534" : "+");
  g.text(2, bodyY, " Screens ", Attr{true, false, false, -1});
  g.text(navW + 2, bodyY, std::string(" ") + screenName(m.screen) + " ", Attr{true, false, false, -1});

  // Navigation panel.
  auto list = screensOf(m.doctorOnly);
  for (size_t i = 0; i < list.size(); ++i) {
    int y = bodyY + 2 + static_cast<int>(i);
    bool current = list[i] == m.screen;
    bool focused = focusId(m) == "nav." + std::to_string(static_cast<int>(list[i]));
    std::string line = std::string(current ? "> " : "  ") + screenName(list[i]);
    Attr a = focused ? focusAttr(m, true) : (current ? Attr{true, false, false, -1} : Attr{});
    g.text(2, y, clip(line, navW - 4), a);
    if (focused) g.fill(1, y, navW - 2, 1, a);
  }
  g.text(2, bodyY + 2 + static_cast<int>(list.size()) + 1, clip("API key: " + apiKeyStatus(m), navW - 4),
         Attr{true, false, false, -1});
  g.text(2, bodyY + 2 + static_cast<int>(list.size()) + 2, "(env only)", {});

  // Main panel.
  const int mx = navW + 2, mw = width - navW - 4;
  int y = bodyY + 2;
  const int myEnd = bodyY + bodyH - 2;
  if (m.screen == Screen::Overview) {
    g.text(mx, y++, "Doctor checks", Attr{true, false, false, -1});
    ++y;
    const std::string keyLine = "API key set via OPENSURFACE_LLM_API_KEY / OPENROUTER_API_KEY: " + apiKeyStatus(m);
    const bool wrapKey = static_cast<int>(utf8Glyphs(keyLine).size()) > mw;
    const auto directoryLines = wrap("Config directory: " + m.configDir, mw);
    const int directoryRows = std::min(static_cast<int>(directoryLines.size()), 2);
    const int buttonRows = m.doctorOnly ? 2 : 1;
    const int footer = myEnd - 1 - directoryRows - buttonRows - (wrapKey ? 1 : 0) - 1;  // -1: the idle timeout line
    doctorTable(g, m, mx, y, mw, footer - y);
    y = footer;
    g.text(mx, y++, clip("Platform: " + m.platform, mw), {});
    g.text(mx, y++, clip("LLM idle timeout: " + fieldValue(m, "field.llm.idle_timeout_seconds") + " s", mw), {});
    if (wrapKey) {
      g.text(mx, y++, "API key set via OPENSURFACE_LLM_API_KEY /", {});
      g.text(mx, y++, clip("OPENROUTER_API_KEY: " + apiKeyStatus(m), mw), {});
    } else {
      g.text(mx, y++, clip(keyLine, mw), {});
    }
    y = wrappedText(g, mx, y, mw, y + directoryRows, "Config directory: " + m.configDir);
    if (!m.doctorOnly) y = buttonRow(g, m, mx, y, mw, "button.refresh");
    else { y = buttonRow(g, m, mx, y, mw, "button.refresh"); y = buttonRow(g, m, mx, y, mw, "button.quit"); }
  } else if (m.screen == Screen::Provider) {
    g.text(mx, y++, "Language model provider", Attr{true, false, false, -1});
    ++y;
    y = fieldRow(g, m, mx, y, mw, "provider.cycle");
    y = fieldRow(g, m, mx, y, mw, "field.llm.url", 2);
    y = fieldRow(g, m, mx, y, mw, "field.llm.model", 2);
    y = fieldRow(g, m, mx, y, mw, "field.llm.referer", 2);
    y = fieldRow(g, m, mx, y, mw, "field.llm.title", 2);
    y = fieldRow(g, m, mx, y, mw, "field.llm.idle_timeout_seconds", 2);
    ++y;
    if (mw < 72) {
      g.text(mx, y++, "API key set via OPENSURFACE_LLM_API_KEY /", {});
      g.text(mx, y++, clip("OPENROUTER_API_KEY: " + apiKeyStatus(m), mw), {});
    } else {
      g.text(mx, y++, clip("API key set via OPENSURFACE_LLM_API_KEY / OPENROUTER_API_KEY: " + apiKeyStatus(m), mw), {});
    }
    y = wrappedText(g, mx, y, mw, myEnd + 1, "Destination host: " + destinationHost(m));
    y = wrappedText(g, mx, y, mw, myEnd + 1, "The key stays in the environment.");
    y = wrappedText(g, mx, y, mw, myEnd + 1, "Presets: OpenRouter, Custom URL, Local server");
    wrappedText(g, mx, y, mw, myEnd + 1, "Local: http://localhost:11434/v1/chat/completions");
  } else if (m.screen == Screen::Modules) {
    g.text(mx, y++, "Modules", Attr{true, false, false, -1});
    ++y;
    const auto fields = moduleFieldIds(m);
    const int count = static_cast<int>(m.modules.size());
    const int fieldCount = static_cast<int>(fields.size());
    const auto description = count ? m.modules[static_cast<size_t>(m.moduleIndex)].description : "";
    int wantedRows = 0;
    for (const auto& field : fields) wantedRows += static_cast<int>(fieldLines(m, field, mw).size());
    const int descriptionRows = std::min({static_cast<int>(wrap(description, mw).size()), 2,
                                          std::max(0, myEnd - y - fieldCount - 3)});
    const int fieldRows = std::min(wantedRows, std::max(fieldCount, myEnd - y - descriptionRows - 3));
    const int fieldHeading = myEnd - fieldRows - descriptionRows;
    const int visible = std::min(count, std::max(0, fieldHeading - y - 1));
    const int first = std::clamp(m.moduleIndex - visible / 2, 0, count - visible);
    for (int i = first; i < first + visible; ++i) {
      const auto& module = m.modules[static_cast<size_t>(i)];
      std::string status = "?";
      for (const auto& r : m.doctorRows) if (r.module == module.id) status = r.status;
      bool sel = i == m.moduleIndex;
      bool focused = focusId(m) == "module.list" && sel;
      std::string line = std::string(sel ? "> " : "  ") + module.id + " [" + status + "]";
      Attr a = focused ? focusAttr(m, true) : (sel ? Attr{true, false, false, -1} : Attr{});
      g.text(mx, y, clip(line, mw), a);
      if (focused) g.fill(mx, y, mw, 1, a);
      ++y;
    }
    y = fieldHeading;
    y = wrappedText(g, mx, y, mw, y + descriptionRows, description, Attr{true, false, false, -1});
    int remaining = fieldCount;
    for (const auto& field : fields) y = fieldRow(g, m, mx, y, mw, field, myEnd - y - --remaining);
    buttonRow(g, m, mx, myEnd, mw, "button.test");
  } else if (m.screen == Screen::Display) {
    g.text(mx, y++, "Display", Attr{true, false, false, -1});
    ++y;
    y = fieldRow(g, m, mx, y, mw, "field.display.theme");
    y = fieldRow(g, m, mx, y, mw, "field.display.scale");
    ++y;
    g.text(mx, y++, "Theme cycles with Enter or the arrow keys.", {});
    g.text(mx, y++, "Scale: auto, or a number from 0.5 to 8 (edited as text).", {});
  } else if (m.screen == Screen::Review) {
    g.text(mx, y++, "Review & Save", Attr{true, false, false, -1});
    ++y;
    auto row = [&](const std::string& label, const std::string& value) {
      y = wrappedText(g, mx, y, mw, myEnd - 1,
                      label + std::string(label.size() < 22 ? 22 - label.size() : 1, ' ') + value);
    };
    row("Provider", providerName(providerOf(m)));
    row("Destination host", destinationHost(m));
    row("LLM URL", fieldValue(m, "field.llm.url"));
    row("Model", fieldValue(m, "field.llm.model"));
    row("Idle timeout", fieldValue(m, "field.llm.idle_timeout_seconds") + " s");
    row("API key", apiKeyStatus(m) + " (env only, not shown)");
    if (providerOf(m) == 1) { row("HTTP-Referer", fieldValue(m, "field.llm.referer")); row("X-OpenRouter-Title", fieldValue(m, "field.llm.title")); }
    row("System tools", fieldValue(m, "field.tools.system"));
    row("Clock tool", fieldValue(m, "field.tools.clock"));
    row("Theme", fieldValue(m, "field.display.theme"));
    row("Display scale", fieldValue(m, "field.display.scale"));
    row("Calendar", fieldValue(m, "field.calendar.icsPath"));
    if (m.saved) row("Saved", "config.json written (no secret)");
    y = buttonRow(g, m, mx, myEnd - 1, mw, "button.save");
    y = buttonRow(g, m, mx, y, mw, "button.quit");
  }

  // Log pane.
  drawBox(g, 0, logY, width, logH, m.unicode);
  g.text(2, logY, " Log ", Attr{true, false, false, -1});
  const int logRows = logH - 2;
  std::vector<std::string> log;
  for (auto line = m.log.rbegin(); line != m.log.rend() && static_cast<int>(log.size()) < logRows; ++line) {
    const auto pieces = wrap(*line, width - 4);
    for (auto piece = pieces.rbegin(); piece != pieces.rend() && static_cast<int>(log.size()) < logRows; ++piece)
      log.push_back(*piece);
  }
  for (auto line = log.rbegin(); line != log.rend(); ++line)
    g.text(2, logY + 1 + static_cast<int>(line - log.rbegin()), *line);

  // Key help bar.
  g.fill(0, helpY, width, 1, Attr{false, m.color ? false : true, true, -1});
  std::string help = m.editing ? "Enter confirm edit  Esc cancel edit  Backspace delete"
                     : m.doctorOnly ? "Tab focus  Arrows move  Enter activate  ? help  q quit"
                                    : "Tab focus  Arrows move/select  Enter edit/activate  Esc navigation  ? help  q quit";
  g.text(1, helpY, clip(help, static_cast<size_t>(width - 2)), Attr{true, false, false, -1});

  if (m.help) {
    centeredBox(g, m, std::min(64, width - 8), 13, "Help",
                {"Keys", "Tab / Shift-Tab  move the focus", "Arrow keys       move, or change a choice/list",
                 "Enter / Space    edit a field, toggle, activate a button", "Esc              back to navigation, cancel an edit",
                 "? or F1          this help", "q or Ctrl-C      quit (nothing is saved by quitting)",
                 "", "The API key is never typed here.", "Press ? or Esc to close."});
  }
  if (m.modalSave) {
    centeredBox(g, m, std::min(58, width - 8), 8, "Confirm save",
                {"Save this configuration?", clip("Destination host: " + destinationHost(m), 52),
                 "config.json will be written (no secret).", "", "[ Enter / y: save ]   [ Esc / n: cancel ]"});
  }
  return g;
}

}  // namespace opensurface_cli::tui
