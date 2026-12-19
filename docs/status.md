# Measured status (2026-12-18, commit `7beae10`)

Upstream OpenUI Lang 1.0 fixtures, commit `59610d094a9075381c594b40d3d3753655df537e`.
Code under test: `7beae101a2082fea04d7d1701f4139b69eba90b0` (`wave15-integ`). The documentation pass that
wrote this page changed only `README.md`, `LICENSE` and `docs/`; no code differs from that commit.

Everything in the tables below was produced for this page, in new build directories (`build-docs` for
Linux, `build-win-docs` for mingw), configured and built from nothing with the FLTK 1.4.5 sources
**downloaded from GitHub by FetchContent** (checkout `a9b1113516ffd15fc7602a6d425a317df30f4720`, tag
`release-1.4.5`; the previous page used a local copy). The gates ran through `scripts/run-gates.sh build-docs
--win build-win-docs`: 36 gates, 0 failed (logs in `build-docs/gates-logs/`, not committed). The counts are
copied from the lines each gate printed, not from an earlier page. Graphical gates ran under a private Xvfb
that the script started on display `:99` (free per `xdpyinfo`) with `FLTK_BACKEND=x11`, in an empty
environment with a temporary `HOME`. Environment: Ubuntu 24.04.3 under WSL2, g++ 13.3.0, CMake 3.28.3,
Release (`-O3 -DNDEBUG`), `curl` 8.17.0 (a conda build, the first `curl` on this machine's `PATH`).

## Gates

| Gate | Raw output |
|---|---|
| `cmake --build build-docs -j` (fresh configure and build) | exit 0, 0 `warning:` lines |
| `cmake --build build-win-docs -j` (mingw, full build, no `--target`) | exit 0, 0 `warning:` lines |
| `conformance fixtures/upstream-1.0 --chunks 100` | 59 passed, 0 failed, 0 skipped, chunk-fuzz mismatches: 0 (5,800 chunkings); it also prints `level 1: 58 cases (5 editing), level 2: 12 cases, validation: 1 files / 19 rule checks` |
| `scenecheck fixtures/upstream-1.0/library.json scenes` | 7 `OK` lines, no `FAIL` |
| `scenecheck libraries/openui-default.library.json scenes-upstream` | 9 `OK` lines, no `FAIL` |
| `fuzz fixtures/upstream-1.0` | 2061 checks passed, 0 failed; 2000 randomized inputs, 0 crashes |
| `opensurface demo --selftest` (Xvfb) | 8 scene(s), 0 failure(s); demo checks: 56, 0 failed |
| `opensurface demo --selftest-core` (no display) | 8 scene(s), 0 failure(s); demo checks: 30, 0 failed |
| `spike --scene scenes --selftest` | 7 scene(s), 0 with failures; 89 scene checks (sum of the per-scene lines); Surface action checks: 14 checks, 0 failed |
| `spike --scene scenes-upstream --lib libraries/openui-default.library.json --selftest` | **9 scene(s), 0 with failures**; 74 scene checks; Surface action checks: 14 checks, 0 failed |
| `floatwin_selftest` | 23 check(s), 0 failure(s) |
| `components_selftest` | **676 checks, 0 failed** |
| `prompt_test` / `conversation_test` / `config_test` / `modules_test` | 52 / 28 / **77** / 44 checks, 0 failures |
| `tui_test` / `help_test` / `stream_test` / `transport_test` (new: the last three) | **118** / 31 / 13 / 11 checks, 0 failures |
| `live_test` / `query_surface_test` (Xvfb) | 41 / 11 checks, 0 failures |
| `host_tools_test` / `query_test` | 22 / 28 checks, 0 failures |
| `connectors_test` / `widgets_test` | 275 / 162 checks, 0 failures |
| `tests/test_edit.py` / `tests/test_live.py` | Ran 32 / 11 tests, OK |
| `tests/test_cli.py` / `tests/test_transport.py` / `tests/test_tui.py` / `tests/test_ui_language.py` | Ran **39** / 24 / **8** / 6 tests, OK |
| `tests/test_timeouts.py` / `tests/test_stream.py` (new) | Ran 13 / 7 tests, OK |
| `host/tests/test_connectors.py` / `host/tests/test_widgets_gui.py` | Ran 37 / 2 tests, OK |

Known failures: none in this run. The 36 gates are the Linux build, the 34 test gates that
`scripts/run-gates.sh --list` names, and the mingw build (which `--list` prints as a 35th line).

Repeated runs, on `build-docs`, in the same clean environment as the gates (temporary `HOME`, no key):

| Test | Runs | Result |
|---|---|---|
| `tests/test_timeouts.py` | 10 | 10 of 10 passed (`Ran 13 tests`, 20.5 to 22.1 s per run) |
| `tests/test_stream.py` | 10 | 10 of 10 passed (`Ran 7 tests`, 6.4 to 6.6 s per run) |
| `tests/test_live.py` | 10 | 10 of 10 passed (`Ran 11 tests`, 10.8 s per run) |

The conformance harness counts, per category of the 59 cases: actions 10, editing 5, entry 7, errors 12,
evaluation 9, grammar 7, state 5, streaming 4. It tests the core (`core/`), not the FLTK widgets.

What the new gates cover, and what they do not. `help_test` (31 checks) checks the layout of the help pages
at several terminal widths (no line longer than the width, greedy wrapping, no word lost); `stream_test` (13)
the `--stream` console echo as a unit; `transport_test` (11) the connect and total limits of the LLM transport
with shortened values, and an answer that is complete before its connection closes, against a local socket
server with the real `curl`; `tests/test_timeouts.py` the idle timeout end to
end through `edit` against a local fake server (delays of 1 to 8 s; the bounds 1 and 600 and the rejected
values; a 2 s gap surviving with no setting (the 30 s value itself is asserted by `transport_test`, and `doctor` prints it, but a 30 s silence was never waited out); `--timeout` over the file; `doctor` showing the value); `tests/test_stream.py`
`--live --stream` and `demo --stream` against a fake server and the replayed scenes (console text equal to the
received chunks byte for byte; no key, header or URL on the console). None of them used a real model or the
real network, and a 30 s or 600 s wait was never run to its end: the long limits are exercised only through
the 1 to 5 s values.

### The gate script itself

`scripts/run-gates.sh <build-dir> [--win <mingw-dir>]` builds, starts its own Xvfb on a free display,
runs the gates above, prints this table and exits 1 at the first failure (`--keep-going` runs the rest).
A gate also fails when it exits 0 without printing its count line, or when its output holds an
AddressSanitizer error or a UBSan `runtime error`. `scripts/test-run-gates.sh build-docs` checks the
script with sabotaged gates: **17 checks, 17 passed** at `7beae10`. (At `f3f5e90`, to see that this test can
fail, the script was sabotaged twice and the test run again: with an exit code forced to 0 it reported 5
failed checks, with the count-line check disabled it reported 2; the original script was restored byte for
byte and the test passed again. That sabotage was not repeated at `7beae10`.)

## Sanitizers: what was actually run (at `f3f5e90`, not repeated at `7beae10`)

A separate build, `build-docs-asan`, configured with `-DOPENSURFACE_SANITIZE=ON` (ASan + UBSan,
`-fno-omit-frame-pointer`). The flags are attached to `openui_core` and propagate to everything that
links it: the core, the renderer, the CLI and the host code. FLTK itself and the system libraries are
**not** instrumented. `scripts/run-gates.sh build-docs-asan --no-build --keep-going` ran 29 gates (every
gate except the two builds; `conformance` with `--chunks 100`, not 20):

- **Leak detection on (the default)**: 21 gates passed. The 8 that failed are the windowed binaries
  (`demo --selftest`, both `spike` runs, `floatwin_selftest`, `components_selftest`, `live_test`,
  `query_surface_test`) and `tests/test_live.py` (two tests expect exit code 6 from a windowed
  process and got 1): LeakSanitizer ends each of them with exit 1. The reports name fontconfig, Pango and
  FLTK's Cairo font cache; for three of the binaries (`components_selftest`, `live_test`,
  `floatwin_selftest`) all frames were searched and none is in an `openui`, `openui_fltk` or
  `opensurface*` namespace. The leaks were not analysed further.
- **Leak detection off (`ASAN_OPTIONS=detect_leaks=0`)**: 29 of 29 gates passed, with the same counts as the
  normal build (59 conformance cases, 2061 fuzz checks, 676 component checks, 11 `test_live.py` tests...),
  and no logged AddressSanitizer error or UBSan `runtime error` line.

Not run: ThreadSanitizer, MemorySanitizer, any sanitizer on Windows, the mingw build, `pin_x11.sh`.
The earlier line "same 59 cases under ASan+UBSan (`--chunks 20`)" of the 307fa2b measurements is
superseded by the above.

## Cold install from the Linux archive

`scripts/package.sh` writes into `build/`, `build-win/` and `dist/`, which this pass was not allowed to
touch (the script has no option to change them). A copy of it with only the paths changed (`build-docs`,
`build-win-docs`, and a scratch `dist` outside the repository; the staging and packing code is unchanged,
`diff` shows 12 changed lines, all of them paths or the messages that name them) produced both archives from the `7beae10` builds: **50 files in
each** (listings checked: the same 49 files plus the executable; `README.txt`, `library.json`, `scenes/` 15
files, `scenes-upstream/` 18, `libraries/` 5, `examples/widgets/` 9, no `.bak`, `.log`, key or `.env` file;
`testzip` of the zip: no error). `zip` is not installed here, so the script used its Python fallback. The
Linux archive was extracted into an empty directory; its binary is byte-identical to `build-docs/opensurface`
(`cmp`), `ldd` reports no missing library on this machine. From another working directory, with an empty
environment (`PATH=/usr/bin:/bin`, a temporary `HOME` and `XDG_CONFIG_HOME`, `LANG=C.UTF-8`), and no access to
the source tree, the extracted binary ran:

| Command | Result |
|---|---|
| `opensurface --help` | exit 0; the output is byte-identical to the help of `build-docs/opensurface` |
| `opensurface demo --selftest-core` | exit 0: 8 scene(s), 0 failure(s); 30 demo checks, 0 failed |
| `opensurface demo --selftest` (Xvfb) | exit 0: 8 scene(s), 0 failure(s); 56 demo checks, 0 failed |
| `opensurface list` (empty config) | exit 0: `0 pinned widget(s)` |
| `opensurface doctor` (no API key) | exit 1 by design: 12 checks, 11 OK, 0 WARN, 1 FAIL (`llm`: API key missing); then `LLM idle timeout: 30 s (llm.idle_timeout_seconds; ...)` |
| `opensurface "a clock" --live --stream` (no key) | exit 3: `API key missing`, no request made |
| `opensurface "a clock" --live --timeout 0` | exit 2: `--timeout expects a whole number of seconds from 1 to 600` |
| `opensurface demo --stream --speed x8 05-system-monitor` (Xvfb, 5 s) | stderr starts with `--- scene source (replay) ---`, the source text, and ends with `--- 40 chunks, 766 bytes, first chunk after 13 ms ---`; the process was stopped by `timeout` after 5 s |
| `opensurface run examples/widgets/01-system.owidget` (Xvfb, 3 s) | still running after 3 s |
| `opensurface demo` (Xvfb, 3 s) | still running after 3 s |
| `opensurface pin 05-system-monitor --scenes scenes-upstream`, `list`, `unpin` | pinned (window launched as a separate process), listed (`1 pinned widget(s)`), removed (`0 pinned widget(s)`); the detached window was stopped by its path |

The Windows archive was built (50 files) and **not run**. Neither archive contains `LICENSE` or
`THIRD_PARTY_NOTICES.md`: `scripts/package.sh` does not copy them (a change to a script, not made here), and the
`README.txt` it writes does not mention `--stream` or `--timeout`.

## Not run in this pass

Any Windows executable (Wine included), any real LLM service, any real online connector (the connector
tests use local fake servers only), any window manager other than the test one, Wayland, WSLg windows,
a real mouse drag, macOS, a sanitizer build at `7beae10`, a 30 s or 600 s timeout run to its end. The `apt
install` line of the README was not run from a bare system (see the README).

## What level 2 verifies, and what it does not

Level 2 runs on `openui::Session` (`core/`). The FLTK renderer delegates clicks to the same `Session`
(`renderer/fltk/openui_fltk.cpp`, `buildSession` and `executeAction`), but the fixtures do not drive FLTK
widgets: they prove that the core executes the actions, not that the widgets behave. The widgets are
covered by their own gates above.

Not implemented in `Session` (no fixture covers it, nothing is measured):
- ordering between queries that read another's result, `query-cycle` error (6.1);
- `__openui_loading` keys etc. (tools called synchronously). The refresh
  interval and the discarded stale result are implemented on the renderer side
  (`renderer/fltk/query.*`, `Surface`), not in `Session`;
- a button whose action is a raw list of actions executes them all (the spec leaves this to the component).

Choices the spec does not settle (to revisit if the reference differs):
- `min`/`max` with a non-numeric value: invalid; unreadable `pattern`: the rule constrains nothing;
  `pattern` applies to the UTF-8 bytes (`std::regex`), so `.` does not cover a whole multi-byte character;
  `url`: scheme, `//`, then a non-empty host;
- merge: a name present twice keeps the position of its first occurrence and the text of the last;
  comments are removed from the merged text.

## Earlier measurements (not re-run in this pass)

Kept because nothing in them was contradicted; dated, and not part of the counts above.

- 2026-12-16 to 2026-12-18, queries and host tools: `ToolCallSpec.refreshSeconds` exposes the 4th argument
  of `Query` (`renderer/fltk/query.*` uses it instead of the per-tool defaults); the graphical selftests
  inject deterministic fake tools through `setQueryTools`. `spike --scene scenes --selftest` and
  `opensurface demo --selftest` were reported to pass 20 consecutive runs each under Xvfb. `run` reloads a
  modified `.owidget` every second (input in progress is lost): the process was seen alive after an atomic
  replacement under Xvfb, the new display itself was not read by screenshot.
- Windows paths: the mingw libstdc++ `lexically_normal()` loses the `\\` prefix of a UNC path (a probe under
  Wine); `spike` and `opensurface` normalise while preserving it (probe under Wine: 5/5). Running a
  binary from a real UNC path was not tested.
- Harness checks (a copy of the fixtures, outside the repository): 9 altered expectations all detected;
  3 mutations of the implementation (GC disabled, `@Reset` neutralised, `pattern` rule removed), each
  detected by exactly one fixture.

## Known limits

`localeCompare` approximates the ICU (exotic sort cases not covered); the FLTK renderer does not draw
every component of the upstream library (82 names: 22 faithful, 26 partial, 34 not rendered, counts and
list in [spec-coverage.md](spec-coverage.md)); the graphical gates run under Xvfb (Linux, X11 backend);
what was tried under WSLg, Wayland and Wine is listed in the [README](../README.md) and in
[windows.md](windows.md); never run on real Windows.

Repository note: `spec/language.md` is not in the repository (the fixtures README references it as
`../../language.md`). This work was done against a copy fetched at the commit above, outside the
repository.
