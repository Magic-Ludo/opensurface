// Pieces of `opensurface demo` that need no display: the playlist file, the replay pace and the
// keyboard shortcuts. Header-only so that the demo (cli/opensurface.cpp) and its self-test share
// one definition and the logic can be checked without opening a window.
//
// playlist.json (next to the scenes, see scenes/playlist.json):
//   { "title": "...",
//     "scenes": [ { "path": "../scenes-upstream/01-dashboard",   // relative to the playlist file
//                   "title": "Sales dashboard",                  // label shown in the scene list
//                   "origin": "upstream" | "authored",           // who wrote the scene
//                   "featured": true } ] }                       // optional, marks the star scene
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "openui/core.hpp"

namespace opensurface_demo {

// ───────────────────────── Playlist ─────────────────────────

// `None`: the scene comes from a plain directory listing, nothing is claimed about its author.
enum class Origin { None, Upstream, Authored };

inline const char* originLabel(Origin o) {
  switch (o) {
    case Origin::Upstream: return "UPSTREAM SCENE";
    case Origin::Authored: return "AUTHORED BY US";
    case Origin::None: break;
  }
  return "";
}

struct PlaylistEntry {
  std::filesystem::path dir;  // absolute or relative to the working directory, never to the file
  std::string title;
  Origin origin = Origin::None;
  bool featured = false;
};

struct Playlist {
  std::string title;
  std::vector<PlaylistEntry> entries;
};

// Parses a playlist file. False with a message in `err` for anything that is not a usable list: the
// caller decides whether that is fatal (an explicit --playlist) or a fallback (the default one).
inline bool loadPlaylist(const std::filesystem::path& file, Playlist& out, std::string& err) {
  out = Playlist{};
  std::ifstream f(file, std::ios::binary);
  if (!f) {
    err = "playlist not found: " + file.string();
    return false;
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  const openui::json j = openui::json::parse(ss.str(), nullptr, /*allow_exceptions=*/false);
  if (!j.is_object() || !j.contains("scenes") || !j["scenes"].is_array() || j["scenes"].empty()) {
    err = "invalid playlist (an object with a non-empty \"scenes\" array is expected): " + file.string();
    return false;
  }
  out.title = j.value("title", std::string());
  const std::filesystem::path base = file.has_parent_path() ? file.parent_path() : std::filesystem::path(".");
  for (const auto& e : j["scenes"]) {
    if (!e.is_object() || !e.contains("path") || !e["path"].is_string()) {
      err = "invalid playlist entry (\"path\" is missing): " + file.string();
      return false;
    }
    PlaylistEntry entry;
    entry.dir = (base / e["path"].get<std::string>()).lexically_normal();
    entry.title = e.contains("title") && e["title"].is_string() ? e["title"].get<std::string>() : std::string();
    const std::string origin = e.contains("origin") && e["origin"].is_string() ? e["origin"].get<std::string>() : "";
    if (origin == "upstream") entry.origin = Origin::Upstream;
    else if (origin == "authored") entry.origin = Origin::Authored;
    else {
      err = "invalid playlist entry \"" + e["path"].get<std::string>() + "\": origin must be \"upstream\" or \"authored\"";
      return false;
    }
    entry.featured = e.value("featured", false);
    out.entries.push_back(std::move(entry));
  }
  return true;
}

// ───────────────────────── Pace ─────────────────────────

// A replay feeds one chunk every kBaseDelay / speed seconds. With the default chunk sizes (8 to 32
// bytes, 20 on average) speed x1 is about 200 bytes per second: a 1.7 KB scene builds up over
// roughly eight seconds, slowly enough to follow, quickly enough for a one-minute video.
inline constexpr double kBaseDelay = 0.10;
inline constexpr int kDefaultChunkMin = 8;
inline constexpr int kDefaultChunkMax = 32;
inline constexpr std::array<double, 6> kSpeeds = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0};
inline constexpr std::size_t kDefaultSpeedIndex = 2;  // x1

inline double delayFor(double speed) { return kBaseDelay / speed; }

inline double bytesPerSecond(double speed, int chunkMin, int chunkMax) {
  return (chunkMin + chunkMax) / 2.0 / delayFor(speed);
}

// "x1", "x0.5", "x0.25", "x8".
inline std::string speedLabel(double speed) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "x%g", speed);
  return buf;
}

// Index of `speed` in kSpeeds, or -1 when it is not one of the offered speeds.
inline int speedIndexOf(double speed) {
  for (std::size_t i = 0; i < kSpeeds.size(); ++i)
    if (kSpeeds[i] == speed) return static_cast<int>(i);
  return -1;
}

// Parses "x0.5", "X2", "4": one of the offered speeds only.
inline bool parseSpeed(const std::string& s, double& out) {
  std::string v = s;
  if (!v.empty() && (v[0] == 'x' || v[0] == 'X')) v = v.substr(1);
  char* end = nullptr;
  const double d = std::strtod(v.c_str(), &end);
  if (v.empty() || end != v.c_str() + v.size()) return false;
  if (speedIndexOf(d) < 0) return false;
  out = d;
  return true;
}

// The next offered speed in the given direction, clamped at both ends.
inline double stepSpeed(double speed, int direction) {
  int i = speedIndexOf(speed);
  if (i < 0) i = static_cast<int>(kDefaultSpeedIndex);
  i = std::clamp(i + direction, 0, static_cast<int>(kSpeeds.size()) - 1);
  return kSpeeds[static_cast<std::size_t>(i)];
}

// ───────────────────────── Display text ─────────────────────────

// 1897 -> "1,897".
inline std::string withThousands(std::size_t n) {
  std::string digits = std::to_string(n);
  for (int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3) digits.insert(static_cast<std::size_t>(i), ",");
  return digits;
}

enum class ReplayState { Streaming, Paused, Done };

// The counter line, always the same number of characters for a given total, so that the label does
// not change width (nor make the layout jump) while the numbers grow. Meant for a fixed-width font.
inline std::string counterLine(ReplayState state, int chunks, std::size_t pos, std::size_t total) {
  const char* word = state == ReplayState::Streaming ? "STREAMING" : state == ReplayState::Paused ? "PAUSED   " : "DONE     ";
  const std::string t = withThousands(total);
  const std::string p = withThousands(pos);
  std::string padded(t.size() > p.size() ? t.size() - p.size() : 0, ' ');
  char head[64];
  std::snprintf(head, sizeof head, "%s  chunk %4d  bytes ", word, chunks);
  return std::string(head) + padded + p + " / " + t;
}

// ───────────────────────── Keyboard ─────────────────────────

enum class Command { None, TogglePause, Replay, Next, Previous, Faster, Slower };

// What FLTK reports as the typed text (Fl::event_text()) for a key press. The shortcuts are
// advertised on the buttons themselves, so every entry here must have its label there.
inline Command commandFor(std::string_view typed) {
  if (typed.size() != 1) return Command::None;
  switch (typed[0]) {
    case ' ': return Command::TogglePause;
    case 'r': case 'R': return Command::Replay;
    case 'n': case 'N': return Command::Next;
    case 'p': case 'P': return Command::Previous;
    case '+': case '=': return Command::Faster;
    case '-': return Command::Slower;
    default: return Command::None;
  }
}

}  // namespace opensurface_demo
