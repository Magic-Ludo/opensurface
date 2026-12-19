# OpenSurface

Native **C++20 + FLTK 1.4.5** rendering of **OpenUI Lang**: the LLM emits declarative text, this
engine interprets it at run time (nothing is compiled per widget, no WebView, no shell or script
execution from a widget). Burn The Chat contest, Renderer category.

## What it is

- `core/` parses, evaluates and validates OpenUI Lang text fed in any chunking (mid-token and
  mid-UTF-8 included), against a component library loaded from JSON.
- `renderer/fltk/` builds real FLTK widgets at run time from the evaluated tree and updates them
  in place; only changed subtrees are rebuilt.
- `cli/` provides `opensurface`: a replay demo of eight scenes, pinned floating widgets (`.owidget` data
  files), validated LLM editing, and a `--live` streaming conversation mode.
- Built-in host tools read system metrics, the clock and a configured local calendar. Opt-in
  connectors add data sources and local to-do and notes stores. A widget never runs a shell or a script.

## Install

### Linux / WSL (Ubuntu 24.04)

```bash
sudo apt install -y build-essential cmake git ca-certificates curl pkg-config \
  libx11-dev libxext-dev libxft-dev libxinerama-dev libxcursor-dev libxrender-dev libxfixes-dev \
  libfontconfig-dev libpango1.0-dev libcairo2-dev libwayland-dev wayland-protocols libwayland-bin \
  libxkbcommon-dev libdbus-1-dev libdecor-0-dev libpng-dev libjpeg-dev zlib1g-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

How that list was derived (from the build of commit `7beae10`, not from a bare system): `git` is
needed because CMake clones FLTK. The other development packages are the ones whose headers and libraries
FLTK's configure reported using on the test machine, each mapped to its package with `dpkg -S`: Xlib and its
extensions (`libx11-dev`, `libxext-dev`, `libxft-dev`, `libxinerama-dev`, `libxcursor-dev`,
`libxrender-dev`, `libxfixes-dev`), `libfontconfig-dev`, Pango and Cairo (`libpango1.0-dev`,
`libcairo2-dev`), the Wayland backend (`libwayland-dev`, `wayland-protocols`, `libwayland-bin` for
`wayland-scanner`, `libxkbcommon-dev`, `libdecor-0-dev`, `libdbus-1-dev`), and the system image and
compression libraries (`libpng-dev`, `libjpeg-dev`, a metapackage that depends on `libjpeg8-dev` and so on `libjpeg-turbo8-dev`, the owner of `jpeglib.h`, and `zlib1g-dev`).
`curl` is not needed to build: it is needed at run time by `--live`, `edit` and the connectors.

FLTK 1.4.5 is downloaded by CMake (FetchContent, GitHub): the first build takes a few minutes and
needs network access. WSL2 uses the same procedure; for headless graphical tests use Xvfb and
`FLTK_BACKEND=x11` (see "Run").

Cold tests, with what each one did and did not cover:

- 2026-12-18, commit `7beae10`, new build directories, **FLTK downloaded from GitHub** (no local copy of
  its sources): Linux configure exit 0, build exit 0, 0 warning lines; mingw configure exit 0 and full
  build exit 0, 0 warning lines. The FLTK checkout was `a9b1113516ffd15fc7602a6d425a317df30f4720`
  (tag `release-1.4.5`). The same build directories then ran the 36 gates below.
- 2026-12-18, the Linux archive built from that commit, extracted into an empty directory and run from
  another working directory with an empty environment: see [docs/status.md](docs/status.md).
- The `apt install` line above was **not run from a bare system**. On the test machine every package named
  in it was already installed, and `apt-get -s install` (a simulation, no root needed) accepted all the names
  with nothing to install: that proves the names exist in the Ubuntu 24.04 archive, not that a machine with
  only these packages builds. Whether any listed package is superfluous, or one is missing, is **not
  tested**; FLTK turns Pango, Cairo, Wayland and D-Bus on or off according to what it finds, so a smaller
  set can still build a differently configured FLTK. On the test machine FLTK was configured with Pango,
  Cairo ("all drawing uses Cairo"), Wayland (it can also run as an X11 client) and D-Bus, and the binary
  links the matching shared libraries (`ldd` found none missing there).

### Windows

`scripts/package.sh` produces `dist/opensurface-windows.zip` (and `dist/opensurface-linux.tar.gz`)
from a mingw-w64 cross-build. Unzip it anywhere and run `opensurface\opensurface.exe` from that
folder. Each archive holds 50 files, among them `scenes/playlist.json`, `scenes-upstream/`, `libraries/`,
`examples/widgets/` and the fixtures `library.json`. The executable resolves these resources relative to
itself (`--scenes` / `--lib` force other paths). The cross-build itself is measured (full mingw build,
exit 0, 0 warning lines; see [docs/windows.md](docs/windows.md) for what was run under Wine). **Installing
from that zip on a real Windows machine has not been executed here: to verify by Ludovic**; the Windows
executable was not run at all in the last pass. macOS is not built.

## Run

```bash
./build/conformance fixtures/upstream-1.0 --chunks 100        # conformance gate
./build/scenecheck fixtures/upstream-1.0/library.json scenes  # scene gate
./build/opensurface demo                                      # replay the 8-scene playlist (REPLAY badge)
./build/opensurface demo system-monitor --speed x2            # one scene, twice as fast
./build/opensurface demo --stream                             # also write the replayed text to stderr as it streams
./build/opensurface demo --selftest-core                      # core only, no display
Xvfb :99 -screen 0 1280x800x24 &                              # any free display (check with xdpyinfo)
DISPLAY=:99 FLTK_BACKEND=x11 ./build/opensurface demo --selftest
./build/spike                                                 # window with a slider (examples/spike.oui)
./build/opensurface pin 01-system-monitor                     # save + open a floating widget
./build/opensurface list                                      # pinned widgets
./build/opensurface run <file.owidget>                        # reopen a pinned widget (no network)
./build/opensurface edit 01-system-monitor "Add a disk gauge" # validated LLM patch (key required)
./build/opensurface unpin 01-system-monitor
./build/opensurface "A system monitor" --live                 # streaming LLM generation (key required)
./build/opensurface "A clock" --live --stream                 # same; the received text also goes to stderr
./build/opensurface "A clock" --live --timeout 120            # wait up to 120 s of silence (1 to 600; default 30)
./build/opensurface setup                                     # text wizard; doctor / reset: see below
./build/opensurface --help                                    # every command and option
scripts/run-gates.sh build --win build-win                    # every gate below, one table of raw counts
```

### The demo

`opensurface demo` replays the eight scenes of `scenes/playlist.json`: four upstream scenes (`01-dashboard`,
`05-system-monitor`, `02-signup-form`, `04-markdown`) and four written for this project
(`09-task-board`, `07-support-ticket`, `08-launch-plan`, `06-collections`). The window shows a red
**REPLAY** badge, an **UPSTREAM SCENE** or **AUTHORED BY US** badge, the request of the scene, a counter
(`STREAMING chunk 44 bytes 897 / 1,649`), a progress bar, the scene list and the rendering that builds up
as the text arrives. The stream is replayed; the metrics shown by `Query` calls are real.

- **Speeds**: x0.25, x0.5, x1, x2, x4, x8; x1 is the default. One chunk is fed every 0.10 s divided by the
  speed; chunks are 8 to 32 bytes by default, so x1 is about 200 bytes per second (computed from those
  constants, not timed). Options: `--speed x0.25..x8`, `--chunk MIN:MAX`, `--seed N`.
- **Keys**: `Space` pause or resume, `R` replay, `N` next scene, `P` previous scene, `+` faster, `-` slower
  (the buttons carry the same labels). They are checked by `demo --selftest`.
- `--stream` writes the replayed source text to **stderr** while the window builds, between a header line and
  a footer line with the chunk and byte counts (see "Watching the text arrive: `--stream`").
- `--scenes DIR` uses the `playlist.json` of that folder when there is one, `--playlist FILE` names a
  playlist, `--no-playlist` plays every scene folder in name order (the seven fixtures-library scenes of
  `scenes/`). `03-tabs-accordion` is not in the playlist: it lists keyboard shortcuts of its own.

## Command reference

Pasted from the real output of the binary built at `7beae10` (`opensurface --help`, `opensurface --live
--help` and `opensurface demo --help`, run with `LANG=C.UTF-8` on a pipe, so without colour). The help of every
command is in [docs/cli-help.md](docs/cli-help.md); every command and option named in this README and in
`docs/` was checked against these pages.

`opensurface --help`:

```text
OpenSurface — native C++/FLTK widgets from OpenUI Lang

Usage
  opensurface <command> [arguments] [options]
  opensurface "<request>" --live [options]

Widgets (no network)
  demo [scene]             Replay the example scenes (REPLAY badge)
  pin <scene|file>         Save a widget and open it in its own window
  run <file.owidget>       Reopen a saved widget
  list                     List the pinned widgets
  unpin <name>             Delete a pinned widget

Language model (network, through curl)
  "<request>" --live       Stream a new widget into a conversation window
  edit <name> "<change>"   Patch a pinned widget, validated before saving

Configuration
  setup                    Guided configuration in 4 steps
  doctor                   Check the configuration, with repair hints
  reset                    Restore modules to their defaults

Modules
  llm              LLM (URL, model, key from an environment variable)
  system-tools     Read-only host tools (system.*, clock.now)
  display          Display (scale, theme)
  calendar-file    Local .ics calendar (calendar.next tool, no RRULE)
  clock            Clock (clock.now: time, date, weekday, UTC offset)
  weather          Weather (Open-Meteo, city or coordinates)
  news             News (RSS/Atom feed)
  github           GitHub releases and commits (public Atom feeds)
  calendar-link    Calendar link (.ics URL from an environment variable, TZID
                   and RRULE)
  todo             Todo list (todo.json in the config directory)
  notes            Notepad (notes.json in the config directory)
  json-source      Generic JSON source (URL from an environment variable, values
                   by path)

Options
  --library FILE           Component library (alias --lib)
  --scale X                Display scale, e.g. 1.5
  --system-frame           Window-manager border (--no-system-frame refuses it)
  --timeout N              Idle timeout of the model, 1 to 600 s (--live, edit)
  --stream                 Show the text as it streams, on stderr (--live, demo)
  -h, --help               This help, or the help of one command

Examples
  opensurface demo
  opensurface pin 01-system-monitor
  opensurface "A system monitor" --live
  opensurface edit 01-system-monitor "Add a disk gauge"
  opensurface edit --help

The API key is read from the environment variable OPENSURFACE_LLM_API_KEY (for
openrouter.ai only, OPENROUTER_API_KEY is the fallback).
```

`opensurface --live --help`:

```text
Usage
  opensurface "<request>" --live [options]

Streams a widget into a window that stays a conversation: an action of the
widget is sent back to the model. Uses the network through curl.

A request waits up to 10 s to connect, then lives as long as data keeps
arriving: it stops after N seconds without one byte (an SSE comment counts), and
never lasts more than 600 s. N is llm.idle_timeout_seconds, a whole number from
1 to 600 (default 30): set it in opensurface setup, or for one run with
--timeout N.

  OPENSURFACE_LLM_API_KEY  API key, from the environment only
  OPENROUTER_API_KEY       Fallback, read for openrouter.ai and no other host
  OPENSURFACE_LLM_API_URL  Wins over the configured URL
  OPENSURFACE_LLM_MODEL    Wins over the configured model

Options
  --library FILE     Component library (alias --lib)
  --scale X          Display scale (else OPENSURFACE_SCALE, config, auto)
  --system-frame     Window-manager border (automatic under WSL)
  --no-system-frame  Refuse that border
  --timeout N        Seconds without data before giving up, 1 to 600 (else
                     llm.idle_timeout_seconds, default 30)
  --stream           Write the model's text to stderr as it arrives, with chunk
                     and byte counts

Examples
  opensurface "A system monitor" --live
  opensurface "A clock" --live --stream

Exit codes
  0    Window closed
  2    Usage or library
  3    API key missing, or URL or header refused
  4-6  The first call failed (network, HTTP status, idle timeout or broken
       stream)
```

`opensurface demo --help`:

```text
Usage
  opensurface demo [scene] [options]
  opensurface demo --selftest [scene]
  opensurface demo --selftest-core [scene]

Replays the OpenUI Lang stream of the playlist scenes (REPLAY badge) with chunk
and byte counters. The system metrics shown are real. No network.

Keys: Space pause, R replay, N next scene, P previous scene, + and - speed.

Options
  --seed N           Seed of the random chunking
  --chunk MIN:MAX    Chunk sizes of the replayed stream (default 8:32)
  --speed x0.25..x8  Start speed: x0.25 x0.5 x1 x2 x4 x8 (x1 = about 200
                     bytes/s)
  --scenes DIR       Folder of the scenes (its playlist.json is used when
                     present)
  --playlist FILE    Play the scenes listed in that playlist file
  --no-playlist      Play every scene folder in name order instead
  --library FILE     Component library (alias --lib)
  --scale X          Display scale (else OPENSURFACE_SCALE, config, auto)
  --stream           Write the replayed source text to stderr as it streams,
                     with chunk and byte counts
  --selftest         Check the rendering (needs a display)
  --selftest-core    Check the parsing only (no display)

Examples
  opensurface demo
  opensurface demo system-monitor --speed x2
  opensurface demo --stream
```

## Conformance and test counts (commit `7beae10`, 2026-12-18)

Upstream OpenUI Lang 1.0 fixtures at commit `59610d094a9075381c594b40d3d3753655df537e`. Every gate ran on
new build directories (Linux Release and mingw, FLTK downloaded), through `scripts/run-gates.sh build-docs
--win build-win-docs`: 36 gates, 0 failed. Raw counts, as each gate printed them:

| Gate | Raw output |
|---|---|
| `conformance fixtures/upstream-1.0 --chunks 100` | 59 passed, 0 failed, 0 skipped, chunk-fuzz mismatches: 0 (5,800 chunkings) |
| `scenecheck fixtures/upstream-1.0/library.json scenes` | 7 `OK` lines, no `FAIL` |
| `scenecheck libraries/openui-default.library.json scenes-upstream` | 9 `OK` lines (5 upstream scenes, 4 written for this project), no `FAIL` |
| `fuzz fixtures/upstream-1.0` | 2061 checks passed, 0 failed; 2000 randomized inputs, 0 crashes |
| `opensurface demo --selftest` (Xvfb) / `--selftest-core` | 8 scene(s), 0 failure(s); 56 / 30 demo checks, 0 failed |
| `spike --scene scenes --selftest` | 7 scene(s), 0 with failures (89 scene checks); Surface action checks: 14 checks, 0 failed |
| `spike --scene scenes-upstream --lib libraries/openui-default.library.json --selftest` | 9 scene(s), 0 with failures (74 scene checks); Surface action checks: 14 checks, 0 failed |
| `floatwin_selftest` / `components_selftest` (Xvfb) | 23 check(s), 0 failure(s) / 676 checks, 0 failed |
| `prompt_test` / `conversation_test` / `config_test` / `modules_test` (no display) | 52 / 28 / 77 / 44 checks, 0 failures |
| `tui_test` / `help_test` / `stream_test` / `transport_test` (no display) | 118 / 31 / 13 / 11 checks, 0 failures |
| `live_test` / `query_surface_test` (Xvfb) | 41 / 11 checks, 0 failures |
| `host_tools_test` / `query_test` | 22 / 28 checks, 0 failures |
| `connectors_test` / `widgets_test` (local fake servers, no display) | 275 / 162 checks, 0 failures |
| `tests/test_edit.py` / `test_live.py` / `test_cli.py` / `test_transport.py` | Ran 32 / 11 / 39 / 24 tests, OK |
| `tests/test_tui.py` / `test_ui_language.py` | Ran 8 / 6 tests, OK |
| `tests/test_timeouts.py` / `tests/test_stream.py` | Ran 13 / 7 tests, OK |
| `host/tests/test_connectors.py` / `test_widgets_gui.py` | Ran 37 / 2 tests, OK |
| `cmake --build build-docs -j` / mingw full build, no `--target` | exit 0, 0 warning lines / exit 0, 0 warning lines |

Repeated runs on `build-docs` (a clean environment and a temporary `HOME` each time): `tests/test_timeouts.py`
10 of 10 runs passed (13 tests each, about 21.6 s per run), `tests/test_stream.py` 10 of 10 (7 tests each,
about 6.5 s per run), `tests/test_live.py` 10 of 10 (11 tests each, about 10.8 s per run).

The 59 conformance cases test the core (`core/`), not the FLTK widgets; the renderer has its own gates above.

**Sanitizers (earlier commit).** The gate suite of commit `f3f5e90` (29 gates then) was run on a separate
ASan+UBSan build. The flags are attached to `openui_core` and propagate to the core, renderer, CLI and host
code; FLTK and the system libraries are not instrumented. With leak detection off, 29 of 29 gates passed and
no log holds an AddressSanitizer error or a UBSan `runtime error`. With leak detection on, the windowed
binaries end with exit 1 because of leaks reported inside fontconfig, Pango and FLTK's font cache (no frame
in OpenSurface code in the three binaries that were searched); 21 gates passed in that mode and 8 failed for
that reason only. **That sanitizer run was not repeated at `7beae10`**, so the five gates added since
(`help_test`, `stream_test`, `transport_test`, `test_timeouts.py`, `test_stream.py`) and the changed `cli/`
code have no sanitizer result. No ThreadSanitizer,
MemorySanitizer or Windows sanitizer run exists. Details: [docs/status.md](docs/status.md).

The full audit is in [docs/spec-coverage.md](docs/spec-coverage.md).

## Components (upstream library, 82 names)

Taken as-is from [docs/spec-coverage.md](docs/spec-coverage.md): **22 faithful, 26 partial, 34 not
rendered** of the 82 names of the default library (22 / 26 / 38 on the 86-name union, which adds four
names that exist only in the upstream chat library). "Faithful" means no deviation known to the audit, not
proved identical. A name the renderer does not know is drawn as a greyed unknown frame with its children
and reported once per instance through `Hooks::unknownComponent`; no image is ever fetched by a widget.
Known deviations (each counted as partial): `Slider` draws one knob (further numbers are kept and sent
back unchanged) and writes its binding during the drag; `Chips`/`OptionCards` do not enforce `rules` and
have no `$binding` in the upstream schema; a `ListItem` image is a placeholder with the `alt` initial;
`Carousel` has no swipe or auto-play; `EntityList` header/footer only at the default size; a chip `icon`
and a card `topContent` are not drawn. Also: `Table` and `PieChart` draw no loading skeleton, the
`PieChart` legend adds the percentage, `Tabs` and `Accordion` return to their first item when a stream
ends (upstream keeps the last one followed), and `Button` and the form controls are not disabled while a
program is still streaming in (upstream disables them).

## Scenes

`scenes-upstream/` contains five upstream scenes (`01-dashboard` to `05-system-monitor`) and four scenes
written for this project (`06-collections` to `09-task-board`). `scenes/playlist.json` selects eight of
these nine for `opensurface demo` (all but `03-tabs-accordion`): four upstream, four authored.
`scenes/` also holds seven scenes written against the small fixtures library. Run `opensurface demo
--no-playlist` to replay those seven scenes in name order.

## Measurements (one machine, samples stated)

Intel Core Ultra 9 185H under WSL2, Release build, commit `7beae10`, 2026-12-18, machine at rest (1-minute
load average 0.20 at the start of the execution quoted; two complete executions, A and B, were run one
after the other). Full protocol, both executions, commands and harness sources in
[docs/measurements.md](docs/measurements.md). Medians of execution B (A in parentheses): stream analysis of
the largest scene stream (1,897 bytes, 10 processes x 101 iterations) 338 µs one-shot (353 µs); first byte to
first widget 6.2 ms (6.2 ms; 30 processes, system-monitor, chunks fed back to back); conformance run 648.5 ms
(621.5 ms; 30 runs each); binary 4,802,352 bytes (3,997,400 stripped); resident memory 22,378 KiB with the
window up, 23,084 KiB after the system-monitor replay (10 runs each; 22,374 / 23,136 KiB in A). The first
widget is faster than on the previous page (8.1 ms at `f3f5e90`) although the engine code is unchanged; the
cause was not investigated.

## Live mode

`--live` and `edit` need `OPENSURFACE_LLM_API_KEY` (environment variable only, never an argument,
a file or a log; for `openrouter.ai` only, `OPENROUTER_API_KEY` is the fallback). **The live mode
has been tested only against fakes** — a local SSE server and, for `openrouter.ai` URLs, a fake
`curl` (`tests/test_live.py`, `tests/test_transport.py`, `tests/test_timeouts.py`, `tests/test_stream.py`,
`live_test`, `tests/test_edit.py`): no
test with a real LLM service is documented or claimed. The API key is sent to the URL chosen at setup or in `OPENSURFACE_LLM_API_URL`; only
`https` is accepted, except `http` to `localhost`, `127.0.0.1` or `::1`, and URLs with embedded
credentials are always refused.

## Honest limits

- Query dependency waiting, the `query-cycle` error and the `__openui_*` keys are not implemented;
  missing error-object fields (`message`, `hint`, `severity`) and error emission on change are
  absent (full list in [docs/spec-coverage.md](docs/spec-coverage.md), rows L6.3 to L6.7, L8.17,
  L8.18). Resource bounds that keep generated text from crashing the host: [docs/limits.md](docs/limits.md).
- The pin was tested under Xvfb against a minimal test window manager, not Mutter/KWin/Openbox.
  Under WSL the default system frame has no pin button; with `--no-system-frame`, under WSLg and
  Wayland, the pin is greyed out with a tooltip. The Windows build ran under Wine
  only (not at all in the last pass); real Windows is unverified (zip install included).
- Password masking is textual: only fields declared `type: "password"` are recognised, and a
  transformed copy of a password is not detected (detail below).

## Security

- No compilation per widget, no WebView, no shell or script execution from a widget; `@OpenUrl`
  uses the system API and only for `http`, `https` and `mailto` URLs without whitespace or
  control characters.
- The API key travels only through an anonymous pipe to `curl` (`--config /dev/fd/N`): never in
  `argv`, a file, a log or program output. `config.json` has no secret field; secret-looking
  fields are dropped on load and on write.
- Password fields are omitted from `formState` and masked in everything sent to the model,
  including `$variables` filled from them by `@Set`, until the next `Surface::reset()`.
- No secret in this repository, its logs or its captures.

Docs: [docs/status.md](docs/status.md) (measured status),
[docs/measurements.md](docs/measurements.md) (measurements and exact commands),
[docs/spec-coverage.md](docs/spec-coverage.md) (spec audit),
[docs/limits.md](docs/limits.md) (resource bounds), [docs/windows.md](docs/windows.md) (Windows),
[docs/cli-help.md](docs/cli-help.md) (the help of every command),
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

**License**: [MIT](LICENSE). The copyright line of that file still reads `[YEAR] [COPYRIGHT HOLDER]`: the year
and the holder's name are to be filled in by the project owner before publishing. Upstream and third-party
licenses are in `fixtures/UPSTREAM_LICENSE`, `libraries/README.md` and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

## Architecture

```
LLM / .oui file / replayed stream
        │  OpenUI Lang text (any chunking, including mid-token and mid-UTF-8)
        ▼
core/  (C++20, no UI/network dependency) — openui::Stream::feed → snapshot()/end()
        lexer, parser, evaluator, validation against library.json
        ▼  openui::Result (component tree + state + errors)
renderer/fltk/  openui_fltk::Surface — FLTK widgets created at run time,
        updated in place (only changed subtrees are rebuilt),
        dark/light theme, pinnable floating window
        ▼
cli/  opensurface demo (replay), pin/.owidget/--live modules (see "Command status")
```

- `core/include/openui/core.hpp`: values, library (`Library::fromJson`), `Stream` (streaming), `parse` (batch).
- `renderer/fltk/openui_fltk.hpp`: `Surface`, actions Set/Reset/CopyToClipboard/OpenUrl (system API, no shell), `Surface::reset()`.
- `renderer/fltk/theme.*`, `renderer/fltk/floatwin.*`: theme and floating window (details below).
- `cli/opensurface.cpp`: demo/replay mode; `cli/owidget.*`, `cli/pin.*`, `cli/live.*`: format and modules of the pinned and live modes.
- `tools/conformance.cpp`, `tools/scenecheck.cpp`: verification harnesses.

## Configuration (`setup`, `doctor`, `reset`)

`opensurface --help` (or `-h`) and `opensurface <command> --help` print on stdout and exit 0; a
missing or unknown command prints the help on stderr and exits 2. Help, `setup` and `doctor` use
color only on a terminal (never with `NO_COLOR` set or `TERM=dumb`) and plain ASCII when the
terminal does not read UTF-8 (`LC_ALL`, `LC_CTYPE`, `LANG`; on Windows the console code page).

On a real terminal of at least 80x24, `setup` and `doctor` open a full-screen TUI (homemade
terminal layer in `cli/tui/`, no external dependency): title bar, navigation panel on the left,
main panel, log pane and a key help bar at the bottom. Its screens are Overview (the doctor
table), Provider (OpenRouter, custom URL and local presets with editable URL and model), Modules
(a scrolling list, editable settings and a "Test connection" button for the selected module),
Display, and Review & Save. Confirm saving after reviewing the settings. The connection result
appears in the log pane.
Keys: Tab/Shift-Tab move the focus, the arrow keys move or change a choice, Enter edits or
activates, Esc goes back or cancels an edit, `?` or F1 opens the help overlay, `q` or Ctrl-C
quits (quitting writes nothing; setup then exits 1, as a cancelled wizard). Unicode box borders
fall back to ASCII without a UTF-8 locale; `NO_COLOR` keeps bold and reverse video without
colors. Below 80x24, without a terminal on stdin/stdout, or with `TERM=dumb`, `setup` falls back
to the line-by-line wizard below and `doctor` prints its table; `--yes`, `--non-interactive`
and `--test-connection` never open the TUI. The API key is never typed in the TUI: the screens
only show "set via OPENSURFACE_LLM_API_KEY / OPENROUTER_API_KEY: present" (or "missing"). Tests:
`build/cli/tui_test` (rendered grids and key sequences) and `python3 tests/test_tui.py` (the
binary driven in a pseudo-terminal, config directory redirected).

```bash
./build/opensurface setup                 # full-screen TUI on a terminal, else the 4-step wizard
./build/opensurface setup --yes           # keep the current values, no prompt
./build/opensurface setup --non-interactive --test-connection
./build/opensurface doctor                # TUI overview on a terminal, else the OK / WARN / FAIL table
./build/opensurface doctor --test-connection # table with enabled connectors tested
./build/opensurface reset news --yes      # restore one module's configuration defaults
./build/opensurface reset --failed        # only the modules doctor reports as failing
./build/opensurface reset --all --widgets # + deletion of the .owidget files (list, then confirmation)
```

The fallback wizard has four numbered steps, then a summary that is confirmed before anything is
written (the TUI keeps the same rule on its Review & Save screen). A value that is not accepted
is explained and asked again.

1. **Language model.** Three presets:
   - **OpenRouter**: `https://openrouter.ai/api/v1/chat/completions`. You type the model (for
     example `vendor/model`; none is built in). The `HTTP-Referer` and `X-OpenRouter-Title` headers
     are optional, absent unless typed (`-` removes one), and sent to `openrouter.ai` only.
   - **Custom OpenAI-compatible URL**: any URL the policy below accepts.
   - **Local server**: an address on `localhost`, `127.0.0.1` or `::1`; the proposed default is
     `http://localhost:11434/v1/chat/completions`. The key variable must still be set (any value).

   The key is only **reported present**, never asked for or shown; the destination host is shown
   and confirmed; the connection test (through the `--live` path) is optional.
2. **Host tools**: each is tried.
3. **Display**: theme and scale.
4. **Calendar**: an optional `.ics` file.

`doctor` exits 1 when a row is `FAIL`, else 0. `WARN` rows do not change the exit code: an
`OPENSURFACE_LLM_API_URL` or `OPENSURFACE_LLM_MODEL` that wins over `config.json`, or system tools
switched off.

The configuration lives in **`config.json`** in the config directory (next to the widgets):
LLM URL, model and idle timeout (`llm.idle_timeout_seconds`, plus the two optional OpenRouter headers),
enabled tools, display, path of an optional `.ics`. **No secret** can enter
it: the schema has no field for the key, and any field that looks like a secret (`key`,
`token`, `secret`…) is dropped on load as on write.

Help and `doctor` list all twelve modules from `host/modules.*`. `reset <module>` restores the
selected module's settings under the config directory. Connector settings live in
`connectors.json`. The `--widgets` option is required to delete pinned widgets.

The `calendar-file` module exposes **`calendar.next`**, read-only: the next 5 events of the `.ics`
file chosen at setup (a widget never gives a path, the tool takes no argument). Known limit:
recurrences (**RRULE**) are not expanded, a recurring event only gives its first occurrence.

`pin`, `run`, `demo`, `edit` and `--live` read `config.json` at start:

- **tools**: the model sees the enabled tools and their arguments. `Query` reads data, and
  actions run `Mutation` to write local to-do items or notes. `calendar.next` can combine the
  configured local calendar and an enabled calendar link.
- **System metrics**: `system.*` percentages have at most one decimal place. Byte counts are integers.
- **theme**: `display.theme`, unless the widget records its own (`pin` records the configured one).
- **scale**: `display.scale`, below `--scale` and `OPENSURFACE_SCALE`.
- **LLM endpoint** (`edit`, `--live`): `llm.url` and `llm.model`; `OPENSURFACE_LLM_API_URL` and
  `OPENSURFACE_LLM_MODEL` win over them. The API key is sent to that URL.
- **Idle timeout** (`edit`, `--live`): `llm.idle_timeout_seconds` (1 to 600, default 30), below `--timeout N`
  (see "Timeouts and slow models").

## Connectors

Connectors provide weather, feeds, GitHub activity, calendar links, selected JSON values, to-do
items and notes through named tools. Open `opensurface setup`, select **Modules**, edit the
connector fields and enable it. Use **Test connection** to try the selected connector and
**Review & Save** to persist the settings. The standalone `build/connectors` command also supports
`list`, `set`, `enable` and `test`.

Keep private URLs in environment variables. Save only the variable name in `urlEnv` in
`connectors.json`. Connectors require HTTPS, with loopback HTTP permitted for local testing.
Requests default to a 5-second connect timeout, a 15-second total timeout and a 1 MiB response
cap. The minimum refresh interval is 60 seconds. Redirects are limited to three on the same
scheme, host and port. See the [connector reference](host/CONNECTORS.md) for per-module limits.

Weather data is provided by Open-Meteo: the weather tool returns the attribution text "Weather data by
Open-Meteo.com (CC BY 4.0)" and the bundled weather examples display it. Open-Meteo's free API is for
non-commercial use and rate limited (see the [connector reference](host/CONNECTORS.md)); check its terms
before any other use.

**The connectors were tested against local fake servers only** (`host/tests/connectors_test.cpp`,
`host/tests/test_connectors.py`, with a fake HTTP server on the loopback interface): no test reached a real
weather, feed, GitHub or calendar service.

**Proxies.** OpenSurface has no proxy setting, in `config.json`, `connectors.json` or a command option. The
host starts `curl` for every request (`-q`: no `.curlrc`), and `curl` uses a proxy only if its standard
environment variables name one (for example `https_proxy`, `http_proxy`, `no_proxy`); they are passed on
unchanged. A loopback destination bypasses any proxy. Tested: the LLM transport honours `https_proxy`
(`tests/test_transport.py`, a proxy that refuses the tunnel is not reported as a refused key). Not tested:
a proxy in front of a connector request.

## What is sent to the LLM API URL

The API key is sent **to the URL chosen at setup or in `OPENSURFACE_LLM_API_URL`** — that host
receives all of the following, so the destination matters:

- the API key itself, in the `Authorization: Bearer <key>` header (plus
  `Content-Type: application/json`); curl receives it through an anonymous pipe / stdin config,
  never through `argv`, a file, a log or program output, and `config.json` never stores it. curl
  runs with `-q`: it ignores your `.curlrc`, where `verbose` or `trace` would print that header
  (proxies still come from `https_proxy` and `http_proxy`);
- for `openrouter.ai` only, the `HTTP-Referer` and `X-OpenRouter-Title` values you typed;
- the request body (`model`, `stream: true`, `messages`): the generated system prompt (built from
  the loaded component library, the enabled host tools and the client rules), your request, and,
  for `--live`, the conversation history (previous user and assistant turns, oldest first dropped
  past 256 KiB; password fields and message-protocol marker lines are left out);
- for `edit`: the current widget program and your instruction; if a patch is refused, one
  correction turn with the structured error codes only (no program values).

URL policy, enforced in `setup`, `edit`, `--live` and when `config.json` is loaded: only `https`
is accepted, except `http` to `localhost`, `127.0.0.1` or `::1` (local test servers). A URL with
embedded credentials (`https://user:password@host/...`) is always refused. A refusal names the
destination host and never the key or the credentials. `setup` prints the destination host in
clear before saving and before the optional connection test, and asks for confirmation;
`doctor` reports a non-conforming URL as a failing `llm` module.

## Component library

The default library is the upstream OpenUI one, `libraries/openui-default.library.json`. Programs
written against the small test library (`scenes/`) still open with it: a widget records its
`libraryId`, and an unrecorded program takes the first library it parses cleanly with.
`--library <file>` (alias `--lib`) forces a library for `demo`, `pin`, `run`, `list`, `edit` and
`--live`; `pin` passes it on to the window it starts.

The system prompt is generated from the loaded library (`cli/prompt.cpp`): signatures derived from
its JSON Schema, descriptions, component groups and their notes, functions, the configured tools,
actions and examples. It is deterministic and teaches only what this client does: the components
the FLTK renderer draws, `$binding` only where the renderer writes the value back, validation
rules only on `Input`, `TextArea`, `Select`, `CheckBoxGroup`, `RadioGroup` and `Slider`, and the
argument objects for enabled read and write tools. A write tool is taught as a `Mutation` run by
an action.

`Input`, `TextArea` and `Select` write a string back to their `$binding`; `CheckBoxGroup` and
`SwitchGroup` write a `{name: bool}` record over their items, `RadioGroup` a string and `Slider`
a list of numbers. All of them are form fields: a failing `rules` entry blocks the submission of
their `Form`, the failure is explained next to the field, and the value — picked by the user, or
the displayed default (`defaultChecked`, `defaultValue`, a slider's `defaultValue` or its minimum)
— is sent in `formState`. A displayed default is not written to the `$variable`: the state only
changes when the user picks, types or slides.

Also drawn: `TextCallout` (the `Callout` look, neutral by default), `TagBlock` (a wrapping row of
tags), `EntityList` (label/value rows, with header and footer at the default size),
`Steps`/`StepsItem` (a numbered vertical guide), `ListBlock`/`ListItem`
(numbered or image rows; an item with an `action` is clickable, but the image is a placeholder with
the `alt` initial, never fetched), `Carousel` (one slide at a time, with previous/next buttons; no
swipe or auto-play), and the form fields `Chips`/`ChipItem` and `OptionCards`/`OptionCard` (single
or multiple picks seeded from `defaultValue`, sent in item order; their `rules` are not enforced and
a chip `icon` or card `topContent` is not drawn).

Known limits of these fields:

- `Slider` draws a single knob: the first number of its list. Any further numbers are kept as
  they are and sent back unchanged, but cannot be edited.
- A slider writes its `$binding` while it is being dragged (`FL_WHEN_CHANGED`), not only when
  the knob is released, so a program can react — and re-render — in the middle of a drag.
- Choice groups and sliders stay active while a program is still streaming in: a submission made
  before the stream ends runs on the partial program then on screen.

## Live mode and API key

The API key is given **only** through an environment variable — never as a command argument,
never written to a file, a log or a screenshot:

```bash
export OPENSURFACE_LLM_API_KEY="..."        # required for --live; missing = clear message, no call
export OPENSURFACE_LLM_API_URL="https://api.openai.com/v1/chat/completions"  # optional (default shown)
export OPENSURFACE_LLM_MODEL="gpt-4o-mini"                                   # optional (default shown)
./build/opensurface "A system monitor" --live
```

`curl` receives the key through an anonymous pipe (`--config /dev/fd/N`): it appears neither in
`argv` (so not in `ps`) nor in the program's output.

`OPENSURFACE_LLM_API_KEY` is the reference variable. `OPENROUTER_API_KEY` is read **only** when it
is unset and the destination is exactly `https://openrouter.ai`; it is never sent to another host.

### OpenRouter

Run `./build/opensurface setup`, choose **OpenRouter** and type a model. Without `setup`:

```bash
export OPENROUTER_API_KEY="..."
export OPENSURFACE_LLM_API_URL="https://openrouter.ai/api/v1/chat/completions"
export OPENSURFACE_LLM_MODEL="vendor/model"   # an identifier from openrouter.ai/models
./build/opensurface "A system monitor" --live
```

Not tested against the real service.

### Timeouts and slow models

A request to the model has three limits (`opensurface "<request>" --live --help` says the same):

- **Connect: 10 seconds** to open the connection.
- **Idle: N seconds without one received byte**, then the request is abandoned. The clock restarts at every
  byte that arrives, and a keep-alive comment line of the stream (`: OPENROUTER PROCESSING`) counts as a byte.
  N is the configuration key **`llm.idle_timeout_seconds`**: a whole number from **1 to 600**, **default 30**.
  Set it in `opensurface setup`, or for one run with `--timeout N` (`--live` and `edit`), which wins over the
  file. A value out of range or not a plain whole number (`0`, `601`, `-3`, `1.5`, `abc`, `1e2`, `30s`) is
  refused with exit code 2 before any request; an invalid value in `config.json` is replaced by 30 and
  `doctor` says so.
- **Total: 600 seconds** in all, whatever arrives. This ceiling has no setting.

```bash
./build/opensurface "A system monitor" --live --timeout 120
```

An answer that keeps coming is never cut by the idle clock, however long it lasts (up to the 600 s
ceiling). What the idle clock cannot tell apart is a model that is **slow to its first byte** (a model that
thinks silently before it writes, or a busy server) from a dead connection: both are cut after N seconds of
silence. With such a model, raise `--timeout`; a model that needs more than 600 s in all cannot be used with
this client. These limits were exercised against local fake servers with values of 1 to 5 seconds
(`tests/test_timeouts.py`, `cli/transport_test.cpp`), never against a real model, so how long a real slow
model takes to send its first byte is not measured here.

### Watching the text arrive: `--stream`

```bash
./build/opensurface "A clock" --live --stream
./build/opensurface demo --stream
```

With `--stream`, the text of the answer is also written to **stderr** as it arrives, while the window
builds the widget: the console and the window show the same stream at the same time. Each model request (the
first one, a correction turn, a follow-up turn; read from the code, the tests read the first block) is
one block:

```text
--- response stream ---
<the chunks, concatenated, exactly as received>
--- 12 chunks, 345 bytes, first chunk after 820 ms ---
```

Only the text of the answer goes there, never a header, a URL or the key. The header and footer are dimmed on a
terminal; with `NO_COLOR` set, or when stderr is a pipe or a file, the output is plain text. When stderr is a
terminal, control characters in the answer (ESC, BEL, a lone CR) are shown as `^X` so that a model cannot
drive your terminal; anywhere else the bytes are written untouched. `opensurface demo --stream` does the same
for the replayed scene source, under the header `--- scene source (replay) ---`; its chunking follows
`--seed` and `--chunk`. Without `--stream` nothing is echoed. Tested by `tests/test_stream.py` (7 tests, the
console text equal to the received chunks byte for byte, no key or header in the output) and `stream_test`
(13 checks), against a local fake server and the replayed scenes.

### When a call fails

- **Refused before the stream**: the HTTP status is named, with `Retry-After` when the server sends
  it (429, 502 and 503 have their own wording). After 401 or 403 the server's text is not repeated.
- **Error in mid-stream** (an event with a top-level `error` field): the message is shown and the
  partial answer is discarded. `edit` writes nothing; a `--live` window puts the previous program
  back with its typed values (passwords excepted); a failing first request ends the command.
- The request is not sent again. Exit code 6; 5 when curl itself fails (network, TLS, proxy).
- Comment lines of the stream (`: OPENROUTER PROCESSING`) and a final usage chunk are ignored.
- A timeout (connect, idle or total, see the next section) uses exit code 5 and an edit leaves the widget
  file untouched.

### The conversation of `--live`

The window stays a conversation:

- an `@ToAssistant` action (or a `Button` without action) is sent as the next user turn, as
  `<message>` followed by `context and form values = [...]`, with the earlier turns. Password fields
  are left out of it.
- an answer with errors (unknown name, component or tool, cut-off program) is sent back **once**
  with the structured errors; the corrected program replaces it.
- message protocol marker lines are removed from everything sent to the model.
- limits: 128 KiB per answer, 256 KiB of history (the oldest turns are dropped first).

### Password masking

A field written `Input(name, "", "password", ...)` is treated as holding a secret:

- it is **omitted from `formState`**: neither the field nor any `$variable` bound to it (or filled
  from it by `@Set`, e.g. a copy kept for a later step) appears in the form values sent to the
  model. This holds even when a multi-step form has moved on and the password field is no longer
  on screen: the Surface remembers the secret `$variables` since its last `reset()`, and the live
  session leaves every one of them out;
- in messages, a known password is **replaced by a mask**: an action argument that reads a secret
  `$variable` is evaluated with `••••••••` in its place in host events, and any text sent to the
  model that is, or (for a password of 4 characters or more) contains, a known password is
  replaced by `[redacted]`.

Known limits of this masking:

- only fields declared with type `password` are recognised: a secret typed into a plain text
  field is sent like any other value;
- redaction is textual (exact match, or substring for passwords of 4 characters or more): a copy
  that was transformed — split, encoded, reversed, case-changed — is not detected, and a password
  shorter than 4 characters embedded in a longer string is not removed either;
- masking covers what is sent to the model and the host events, not the local program state: the
  real value stays in the `$variable` (host tools that read it receive the real value), so a host
  that saves that state saves the password with it;
- the secret `$variables` of a program are remembered by the Surface only until its next
  `reset()`; turns already sent were masked when they were sent, but state reused after a reset
  is covered only by the password fields of the program then on screen.

`opensurface edit` follows the same rules for one patch: the widget is written only when the patched
program has no error.

### Tests without a real model

```bash
./build/cli/prompt_test && ./build/cli/conversation_test && ./build/cli/config_test && ./build/cli/modules_test
./build/cli/help_test && ./build/cli/stream_test && ./build/cli/transport_test   # help pages, --stream echo, idle/total timeouts
DISPLAY=:99 FLTK_BACKEND=x11 ./build/cli/live_test   # real Surface, fake model
python3 tests/test_cli.py                            # help, its appearance, `setup`, `doctor`
python3 tests/test_transport.py                      # SSE details, HTTP errors, which key is sent where
python3 tests/test_timeouts.py                       # idle timeout and --timeout, fake server with 1 to 8 s delays
python3 tests/test_stream.py                         # --live --stream and demo --stream: console text vs received text
python3 tests/test_edit.py                           # `edit` against a fake SSE server
python3 tests/test_live.py                           # `--live`, `run`, `pin` on a private Xvfb, XTest clicks
python3 tests/test_ui_language.py                    # everything a user can read is in English
python3 host/tests/test_connectors.py                # connectors against a local fake server
python3 host/tests/test_widgets_gui.py               # to-do and notepad widgets, clicked on a private Xvfb
scripts/run-gates.sh build --win build-win           # all of the above, one table (scripts/test-run-gates.sh checks it)
```

## Command status

| Command | Status |
|---|---|
| `opensurface demo [scene]` | Works, tested under Xvfb (`--selftest`: 8 scenes, 56 checks, keys and speeds included); real metrics, replayed stream (REPLAY badge) |
| `opensurface pin/run/list/unpin`, `"<request>" --live` | Wired into the binary (`cli/opensurface.cpp`, `cli/pin.*`, `cli/owidget.*`, `cli/live.*` modules). `pin→list→run→unpin` tested end to end under Xvfb (`FLTK_BACKEND=x11`, no network); `--live`, with `--stream` and `--timeout N`, tested against local fake SSE servers (`tests/test_live.py`, `tests/test_stream.py`, `tests/test_timeouts.py`), never against a real service |
| `opensurface edit <name> "<instruction>"` | LLM patch validated, then the `.owidget` rewritten (see `cli/edit.hpp`); an open `run` window reloads it within ~1 s, input in progress lost. Tested against the fake SSE server, never against a real service |
| `opensurface run` (reload) | Checks the `.owidget` every second; on a valid change: `Surface::reset()`, recorded state reapplied, source fed again. Tested under Xvfb: the `run` process still alive after an atomic replacement of the file (the new display itself was not read by screenshot) |

## Theme, floating window and pin

- `renderer/fltk/theme.{hpp,cpp}`: `Theme` (**dark by default** and light palettes, radii, spacings, fonts),
  `toggleThemeMode()` / `setThemeMode()`. Flat boxes with rounded corners installed with `Fl::set_boxtype`
  (fltk-rs/fltk-theme technique, see `THIRD_PARTY_NOTICES.md`). The renderer reads the theme at each draw:
  switching is a plain redraw.
- `renderer/fltk/floatwin.{hpp,cpp}`: `FloatWindow`, a window without a system frame, with a drawn title bar
  (title, light/dark switch, **pin**, close), mouse dragging and a resize handle.
  Pin on = above every window; pin off = below the others, "laid on the desktop".
- `Surface::reset()` destroys the widgets and starts again from an empty stream; `opensurface demo` uses it
  for "Replay" and "Next scene" instead of recreating Stream + Surface.

| Platform | Pin | Measured status |
|---|---|---|
| X11 | `_NET_WM_STATE_ABOVE` / `_BELOW`, client message sent to the root window (EWMH) | Tested under Xvfb with `xprop`, **but with a minimal window manager written for the test** (`renderer/fltk/tests/ewmh_stub_wm`): this proves the request is well formed, not that Mutter, KWin, Openbox… honour it |
| WSLg, `FLTK_BACKEND=x11` | same | Tested: the WSLg window manager (Xwayland) does not announce ABOVE/BELOW in `_NET_SUPPORTED`, the request would be ignored. With `--no-system-frame` the pin is **greyed out with a tooltip** explaining it (by default under WSL the system frame is used and the button is hidden) |
| Wayland | impossible: the protocol does not order windows without layer-shell | Tested under WSLg (Wayland): detected, pin greyed out with a tooltip. Dragging goes through `xdg_toplevel_move` (FLTK code): not tested with a real mouse |
| Windows | `SetWindowPos(HWND_TOPMOST / HWND_BOTTOM)` | Cross-compiled and run under Wine only (see [docs/windows.md](docs/windows.md)); never run on real Windows |
| macOS | not implemented (pin greyed out) | Never compiled |

Tests: `build/floatwin_selftest` (23 checks, 0 failures under Xvfb on 2026-12-18) and
`renderer/fltk/tests/pin_x11.sh build` (Xvfb + fake manager + `xprop`, plus a negative control that must fail).

## Display: scale, cursor, dragging, WSLg

- **Scale (HiDPI/4K)**: applied through `Fl::screen_scale()` before the windows are created; the
  theme metrics stay logical (fonts and heights follow, layout unchanged).
  Automatic: the screen DPI (96 dpi = 1, rounded to the quarter), floor 1.25 from
  2560 px and 1.5 from 3200 px (a server reporting 96 dpi for a 4K screen, the WSLg case).
  Priority: `--scale <x>` > `OPENSURFACE_SCALE` > `FLTK_SCALING_FACTOR` (multiplier) > auto.
  The computation (`computeScaleFromDpi`/`computeAutoScale`/`resolveDisplayScale`, `renderer/fltk/theme.hpp`)
  is a pure function tested separately (16 cases: 96→1, 192→2, 4K@96dpi→1.5, bounds 0.5–4).
- **Cursor**: the windows explicitly set `FL_CURSOR_ARROW`. Cause of the invisible pointer
  under WSLg/X11: `FL_CURSOR_DEFAULT` defines no cursor on the X11 side (the FLTK driver draws
  the hand without `XDefineCursor`), so the window inherited the root cursor, invisible under Xwayland.
- **Dragging the floating window**: when the X11 manager announces `_NET_WM_MOVERESIZE`
  in `_NET_SUPPORTED` (the WSLg case), the title-bar drag is handed to it —
  a direct `XMoveWindow` is a request the manager may ignore. Under Wayland, FLTK
  converts the drag into `xdg_toplevel_move` (a real mouse is required). Without a manager (bare Xvfb),
  `XMoveWindow` fallback. Dragging by a synthetic drag is verified under Xvfb (with and without
  a stub manager announcing MOVERESIZE); under real WSLg, only a drag with a real mouse
  proves it — not tested for lack of a mouse in the test environment.
- **`--system-frame`**: window-manager border and title bar; the drawn close, pin and theme
  buttons are hidden. Enabled automatically under WSL (detection `WSL_DISTRO_NAME`/`WSL_INTEROP`/
  "microsoft" kernel), forced by `--system-frame`, refused by `OPENSURFACE_SYSTEM_FRAME=0` or
  `--no-system-frame`. Concerns `pin`/`run`/`--live` (the `demo` window already has a system frame).
- **`unpin`** accepts a name, a scene path (`scenes/01-system-monitor/`, `…/stream.oui`) or
  a file path (`….owidget`); on failure the message lists the valid names and says
  "use: opensurface list".

## Layout

- `core/`: lexer, parser, evaluator, streaming (no UI dependency)
- `renderer/fltk/`: FLTK rendering library (components, theme, floating window)
- `cli/`: `opensurface` binary and pin/live modules
- `scenes/`: `playlist.json` and 7 fixtures-library scenes (`prompt.txt` + `stream.oui`)
- `tools/conformance.cpp`: harness against `fixtures/upstream-1.0`
- `third_party/nlohmann/json.hpp`: MIT
