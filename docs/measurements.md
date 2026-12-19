# Measurements (2026-12-18)

Five measurements of OpenSurface on one machine, run twice in full at commit `7beae10` (the previous page was
measured at `f3f5e90`, the one before at `307fa2b`). No other renderer was measured, and nothing here is a
comparison with one. `core/`, `renderer/`, `host/`, `scenes*/` and `libraries/` are byte-identical between
`f3f5e90` and `7beae10` (`git diff --stat f3f5e90 7beae10 -- core renderer host scenes scenes-upstream
libraries` is empty); only `cli/`, tests and scripts changed, so the engine figures below are expected to
match the previous page, and the binary is the only figure that depends on the `cli/` changes.

## Setup

| | |
|---|---|
| CPU | Intel Core Ultra 9 185H, 22 logical CPUs as seen by WSL2 |
| Memory | 15,671 MiB visible to WSL2 |
| OS | Ubuntu 24.04.3 LTS under WSL2, kernel `6.18.58.1-microsoft-standard-WSL2` |
| Toolchain | g++ 13.3.0, CMake 3.28.3, Release (`-O3 -DNDEBUG`), FLTK 1.4.5 linked statically |
| Display (graphical runs) | private Xvfb 1280x800x24 without window manager, on display `:150` (free per `xdpyinfo` and `/tmp/.X150-lock`), `FLTK_BACKEND=x11` |
| Source | commit `7beae101a2082fea04d7d1701f4139b69eba90b0`, the final code commit of this pass (`git rev-parse HEAD`, printed by the driver at the start of each execution); the working tree differs from it only by `README.md`, `LICENSE` and `docs/`. Fresh build directory `build-docs` (configure with the FLTK download, build, exit 0, 0 warning lines) |
| Executions | **two complete executions** of the whole protocol, **A** (15:11:59 to 15:15:00) and **B** (15:15:16 to 15:18:16), one after the other, by the same driver script. Every figure below is the median of the repetitions inside one execution; A and B are given side by side, and the "B" column is the one carried to the README |
| Load before | execution A: 1-minute load average **0.09** at the start (0.77 / 1.94 for 5 and 15 minutes); execution B: **0.20** (0.60 / 1.66). The 15-minute figure was still high because the test suites of this same session had finished about 7 minutes earlier; the driver waited until the 5-minute average was under 0.8 before the first start. No compiler, linker or build tool was running (checked by `pgrep` at the start of each execution; the only other process of note was an idle Xvfb of another session on `:120`) |
| Load during | 1-minute average at the start and end of each series, A: series 1 0.09 to 0.29, series 3 0.29 to 0.45, series 2 0.50, series 5 0.50 to 0.26; B: series 1 0.20 to 0.38, series 3 0.38 to 0.97, series 2 0.97, series 5 0.97 to 0.14. The series raise the average themselves (series 2 of B started right after the conformance series, at 0.97); other sessions share the machine and could not be ruled out |

All commands run from the repository root. The harness sources are at the end of this page; they were
extracted from this page into a scratch directory outside the repository (`$H`), built, and one driver
script ran the series in the order 1, 3, 4, 2, 5 (the order of the output logs):

```bash
cmake -S . -B build-docs -DCMAKE_BUILD_TYPE=Release        # FLTK downloaded by FetchContent
cmake --build build-docs -j
Xvfb :150 -screen 0 1280x800x24 -nolisten tcp            # a free display number (checked with xdpyinfo)
export DISPLAY=:150 FLTK_BACKEND=x11
F=build-docs/_deps/fltk-build
for p in parse_bench first_widget; do
  g++ -std=c++20 -O3 -DNDEBUG $H/$p.cpp -o $H/$p \
    -Icore/include -Ithird_party -Irenderer/fltk -I$F -Ibuild-docs/_deps/fltk-src \
    build-docs/libopenui_fltk.a build-docs/host/libopensurface_host.a \
    build-docs/libopenui_core.a $($F/fltk-config --ldflags)
done
```

(This time FLTK came from the GitHub download, so `build-docs/_deps/fltk-src` is a git checkout of tag
`release-1.4.5`, revision `a9b1113516ffd15fc7602a6d425a317df30f4720`.)

## Summary (medians)

| Measurement | Execution B at `7beae10` | Execution A | Previous page (`f3f5e90`, not re-measured here) |
|---|---|---|---|
| Stream analysis, largest scene stream (1,897 bytes), whole text at once | 338 µs, 5.6 MB/s | 353 µs | 354 µs |
| Same stream, re-analyzed after each of its 51 chunks | 9.2 ms in total, 0.21 MB/s | 9.7 ms | 10.6 ms |
| First byte fed to first widget drawn, system-monitor scene | 6.2 ms | 6.2 ms | 8.1 ms |
| Conformance run, 59 cases with `--chunks 100` | 648.5 ms | 621.5 ms | 684 ms |
| `opensurface` binary | 4,802,352 bytes (4.6 MiB); 3,997,400 stripped | same file | 4,754,408; 3,956,440 stripped |
| Resident memory, window up / after the system-monitor replay | 22,378 KiB / 23,084 KiB | 22,374 / 23,136 KiB | 22,184 / 22,938 KiB |

The engine figures (stream analysis, first widget, conformance) come from code that did not change between
the two commits, so a difference between the pages is a difference of machine state, build or run, not of
code. The first-widget time is lower than on the previous page (6.2 ms against 8.1 ms) by more than the
spread between A and B; its cause was **not investigated**, and the previous page's range (6.9 to 10.6 ms) and
this one (5.8 to 11.8 ms) overlap. The binary is 47,944 bytes larger than on the previous page; the `cli/`
changes (idle timeout, `--stream`, help) are the only code difference, but the size effect of each was not
measured.

## 1. Stream analysis throughput

Input: the two upstream scene streams `scenes-upstream/02-signup-form` (the largest scene stream in the
commit measured, 1,897 bytes) and `scenes-upstream/05-system-monitor` (766 bytes), with the default library.
`Stream::feed` only buffers text; lexing, parsing, evaluation and validation run in `snapshot()` and
`end()`. Two cases are therefore timed:

- **one-shot**: one `feed` of the whole text, then `end()`;
- **streamed**: the text cut into chunks of 8 to 64 bytes (seed 1), `snapshot()` after each chunk, then
  `end()`. This is the work a renderer asks for while text arrives. The `demo` command's own default is
  now 8 to 32 bytes; the harness keeps 8 to 64 so that the figure stays comparable with the previous
  pages (the comment in the source below, "same chunking as `opensurface demo`", is out of date).

Repetitions: 10 processes of 101 timed iterations each (after 5 warm-up iterations), per execution. The value
given is the median of the 10 process medians, with their range.

```bash
for s in 02-signup-form 05-system-monitor; do
  for i in $(seq 10); do
    $H/parse_bench libraries/openui-default.library.json scenes-upstream/$s/stream.oui 101
  done
done
```

| Stream | Case | B: median (range of the 10 medians) | A: median (range) | Throughput (B) |
|---|---|---|---|---|
| signup-form, 1,897 bytes | one-shot | 338 µs (333 to 347) | 353 µs (342 to 357) | 5,616,000 bytes/s |
| signup-form, 51 chunks | streamed | 9,200 µs (8,901 to 9,362) | 9,701 µs (9,411 to 9,964) | 206,000 bytes/s |
| system-monitor, 766 bytes | one-shot | 96 µs (94 to 100) | 96 µs (94 to 103) | 8,000,000 bytes/s |
| system-monitor, 23 chunks | streamed | 1,029 µs (1,020 to 1,050) | 1,027 µs (1,021 to 1,084) | 744,000 bytes/s |

The streamed case is slower because each `snapshot()` analyzes the whole buffer again, so its cost grows
with the square of the stream length. On these streams it averages about 0.18 ms (signup-form) and 0.045 ms
(system-monitor) per chunk (execution B). No larger stream was measured.

## 2. From the first byte to the first widget, on replay

A window and a `Surface` are created and drawn first. The clock starts just before the first chunk is fed.
Each chunk goes through `Surface::feed` and `refresh(false)`; the clock stops at the first refresh that
leaves a visible text, after `Fl::flush` and `XSync` (the X server has processed the drawing; no physical
screen is involved). **Chunks are fed back to back**, so this is the cost of the engine, not of a network
and not of the demo's pacing.

Repetitions: 30 processes, one measurement each, per scene and per execution.

```bash
for s in 05-system-monitor 02-signup-form; do
  for i in $(seq 30); do
    $H/first_widget libraries/openui-default.library.json scenes-upstream/$s/stream.oui
  done
done
```

| Scene | B: first widget, median (min to max) | A: first widget | Arrives with | B: complete final rendering | A: complete |
|---|---|---|---|---|---|
| system-monitor | 6.2 ms (5.8 to 11.8) | 6.2 ms (5.8 to 35.8) | chunk 8 of 23, 317 bytes | 13.7 ms (13.2 to 24.5) | 13.9 ms (13.0 to 43.8) |
| signup-form | 5.1 ms (4.7 to 8.4) | 5.4 ms (4.7 to 8.1) | chunk 2 of 51, 95 bytes | 28.5 ms (26.9 to 34.3) | 29.5 ms (27.2 to 40.6) |

**Execution A had one failed process**: one of the 60 `first_widget` launches printed `Can't open display:
:150` and produced no line, so the signup-form series has 29 samples (the driver of A did not record exit
codes; the cause is unknown, the other 59 launches on the same display worked). The first sample of the
system-monitor series, 35.8 ms, is the maximum of that series; it is probably a cold start, which was not
checked. The driver was changed to count failed launches and to wait one more
second for the Xvfb; execution B has 30 samples for each scene and 0 failed launches.

The system-monitor program declares its four queries before `root`, which is why nothing can be drawn
before byte 317.

The `demo` window feeds one chunk every 0.10 s divided by the speed (x1 by default; x0.25 to x8), with
chunks of 8 to 32 bytes by default, so x1 is about 200 bytes per second (`cli/demo_playlist.hpp`). Computed,
not timed: the 766 bytes of system-monitor take about 3.8 s at x1, and the first 317 bytes about 1.6 s.

## 3. Conformance run

The whole upstream 1.0 fixture set: 59 cases, with 100 random chunkings per case where the case is chunked
(5,800 chunkings reported by the tool). Wall time of the process, 30 runs per execution.

```bash
for i in $(seq 30); do
  s=$(date +%s%N)
  ./build-docs/conformance fixtures/upstream-1.0 --chunks 100 >/dev/null
  e=$(date +%s%N); echo $(( (e-s)/1000000 ))
done | sort -n | awk '{a[NR]=$1} END{print "median",(a[int((NR+1)/2)]+a[int(NR/2)+1])/2,"ms, min",a[1],"max",a[NR]}'
```

Result: **B median 648.5 ms** (min 615, max 2,547: one slow run, the other 29 are between 615 and 667 ms); **A median
621.5 ms** (min 586, max 729). All 60 runs exit 0 (the driver checks the exit code of each run). This
exercises the core (`core/`), not the FLTK widgets.

## 4. Binary size

One Release build; the size does not vary between runs.

```bash
stat -c '%s %n' build-docs/opensurface
cp build-docs/opensurface <scratch>/opensurface.stripped && strip <scratch>/opensurface.stripped
stat -c '%s %n' <scratch>/opensurface.stripped
```

Result: **4,802,352 bytes** (4.6 MiB), **3,997,400 bytes** (3.8 MiB) stripped. FLTK is inside the binary;
the system libraries it uses (X11, Wayland, Pango, Cairo and others) are loaded dynamically and are not
counted (`ldd` lists them; none was missing on this machine).

## 5. Resident memory

The real `opensurface` binary, sampled from `/proc/<pid>/status` (`VmRSS`), with an empty config directory.
Resident memory includes the pages of shared libraries that are mapped in. 10 runs per execution.

```bash
bash $H/rss.sh 10
```

| Moment | B: median (min to max), KiB | A: median (min to max), KiB |
|---|---|---|
| `demo` of one scene, 0.3 s after the window appears | 22,378 (22,164 to 22,568) | 22,374 (22,104 to 22,552) |
| `demo`, 8 s later (the system-monitor replay is over) | 23,084 (22,932 to 23,328) | 23,136 (22,928 to 23,316) |
| `demo`, peak (`VmHWM`) | 23,084 (22,932 to 23,328) | 23,136 (22,928 to 23,316) |
| pinned widget window (`run`), 5 s after start | 22,186 (21,852 to 22,488) | 22,214 (22,096 to 22,424) |

The script comments say the first sample is taken "before the scene's first widget" and that the replay
lasts "23 chunks at 150 ms"; both predate the demo pacing (see section 2) and were not re-checked.
What is measured is the process 0.3 s after its window exists, and 8 s after that. Two changes were made to
the script for this run: the temporary configuration directory is created in the scratch directory and is
not deleted at the end, and the binary path can be overridden (`OSBIN`, unused here).

## Not measured

A physical display or GPU, a Linux desktop outside WSL2, Windows, macOS, a real LLM stream, CPU usage over
time, the new full-screen terminal interface, the connectors, the `--stream` console echo, the idle timeout
clock, and programs larger than the scenes above.

## Harness sources

These are the files that ran, extracted from this page without change except for `rss.sh` (see section 5).

### `parse_bench.cpp`

```cpp
// Stream analysis time: parse_bench <library.json> <stream.oui> [repetitions]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>
#include <vector>

#include "components/bindings.hpp"
#include "openui/core.hpp"

static std::string slurp(const char* p) {
  std::ifstream f(p, std::ios::binary);
  std::ostringstream s;
  s << f.rdbuf();
  return s.str();
}

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const auto spec = openui::json::parse(slurp(argv[1]));
  auto lib = openui::Library::fromJson(spec);
  openui_fltk::bindSignatureProps(lib, spec);
  const std::string src = slurp(argv[2]);
  const int reps = argc > 3 ? std::atoi(argv[3]) : 101;

  // Same chunking as `opensurface demo`: seed 1, 8 to 64 bytes.
  std::vector<std::string_view> chunks;
  std::mt19937 rng(1);
  std::uniform_int_distribution<int> dist(8, 64);
  for (size_t pos = 0; pos < src.size();) {
    const size_t n = std::min<size_t>(dist(rng), src.size() - pos);
    chunks.push_back(std::string_view(src).substr(pos, n));
    pos += n;
  }

  auto run = [&](bool streamed) {
    std::vector<double> us;
    for (int i = -5; i < reps; ++i) {  // 5 warm-up iterations, not recorded
      const auto t0 = std::chrono::steady_clock::now();
      openui::Stream s(lib);
      if (streamed) {
        for (auto c : chunks) {
          s.feed(c);
          s.snapshot();
        }
      } else {
        s.feed(src);
      }
      const openui::Result r = s.end();
      const auto t1 = std::chrono::steady_clock::now();
      if (!r.hasRoot || !r.errors.empty()) {
        std::fprintf(stderr, "stream does not parse cleanly\n");
        std::exit(1);
      }
      if (i >= 0) us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    std::sort(us.begin(), us.end());
    const double med = us[us.size() / 2];
    std::printf("%-8s bytes=%zu chunks=%zu reps=%d median=%.1f us min=%.1f max=%.1f  %.2f MB/s\n",
                streamed ? "streamed" : "one-shot", src.size(), streamed ? chunks.size() : size_t{1}, reps, med,
                us.front(), us.back(), src.size() / med);
  };
  run(false);
  run(true);
}
```

### `first_widget.cpp`

```cpp
// First byte fed -> first widget drawn: first_widget <library.json> <stream.oui>
// One process = one measurement. Chunks are fed back to back (no replay pacing).
#include <FL/Fl.H>
#include <FL/Fl_Double_Window.H>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

#include "components/bindings.hpp"
#include "openui_fltk.hpp"
#include <FL/platform.H>  // last: X11 #defines Bool

static std::string slurp(const char* p) {
  std::ifstream f(p, std::ios::binary);
  std::ostringstream s;
  s << f.rdbuf();
  return s.str();
}

static void present() {  // draw pending damage and wait until the X server has processed it
  Fl::check();
  Fl::flush();
  XSync(fl_x11_display(), False);
}

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const auto spec = openui::json::parse(slurp(argv[1]));
  auto lib = openui::Library::fromJson(spec);
  openui_fltk::bindSignatureProps(lib, spec);
  const std::string src = slurp(argv[2]);

  Fl_Double_Window win(790, 594, "first-widget");
  openui::Stream stream(lib);
  openui_fltk::Surface surface(&win, stream);
  surface.useLibrary(lib);
  win.end();
  win.show();
  win.wait_for_expose();
  present();
  if (!fl_x11_display()) return 1;

  std::mt19937 rng(1);
  std::uniform_int_distribution<int> dist(8, 64);
  using Clock = std::chrono::steady_clock;
  auto ms = [](Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
  };
  double first = -1;
  size_t pos = 0, firstBytes = 0;
  int chunk = 0, firstChunk = 0;
  const auto t0 = Clock::now();
  while (pos < src.size()) {
    const size_t n = std::min<size_t>(dist(rng), src.size() - pos);
    surface.feed(std::string_view(src).substr(pos, n));
    pos += n;
    ++chunk;
    surface.refresh(false);
    if (first < 0 && !surface.visibleTexts().empty()) {
      present();
      first = ms(t0, Clock::now());
      firstBytes = pos;
      firstChunk = chunk;
    }
  }
  surface.refresh(true);
  present();
  const double full = ms(t0, Clock::now());
  std::printf("first_ms=%.3f full_ms=%.3f first_chunk=%d first_bytes=%zu chunks=%d bytes=%zu\n", first, full,
              firstChunk, firstBytes, chunk, src.size());
}
```

### `rss.sh`

```bash
#!/usr/bin/env bash
# Resident memory of the real binary. Run from the repository root with DISPLAY set to an Xvfb.
#   rss.sh [runs]
set -eu
bin=./build-docs/opensurface
cfg=$(mktemp -d)  # empty config: defaults, the user's own config is not read
export XDG_CONFIG_HOME=$cfg FLTK_BACKEND=x11
field() { awk -v k="$2:" '$1==k{print $2}' "/proc/$1/status"; }
median() { sort -n | awk '{a[NR]=$1} END{printf "median %d min %d max %d (KiB, %d runs)\n", (a[int((NR+1)/2)]+a[int(NR/2)+1])/2, a[1], a[NR], NR}'; }
start=""; after=""; peak=""
for _ in $(seq "${1:-10}"); do
  $bin demo 05-system-monitor --scenes scenes-upstream >/dev/null 2>&1 &
  pid=$!
  until xwininfo -name "OpenSurface - demo" >/dev/null 2>&1; do sleep 0.02; done
  sleep 0.3   # window drawn; the scene's first widget only arrives at chunk 8 (1.2 s)
  start+="$(field $pid VmRSS)"$'\n'
  sleep 8     # 23 chunks at 150 ms: the replay is over
  after+="$(field $pid VmRSS)"$'\n'
  peak+="$(field $pid VmHWM)"$'\n'
  kill $pid; wait $pid 2>/dev/null || true
done
printf 'startup (window up, no widget yet): '; printf %s "$start" | median
printf 'after system-monitor replay:        '; printf %s "$after" | median
printf 'peak (VmHWM):                       '; printf %s "$peak" | median
# The pinned floating widget (the same scene, saved as .owidget and reopened by `run`).
$bin pin 05-system-monitor --scenes scenes-upstream >/dev/null
widget=$cfg/opensurface/widgets/05-system-monitor.owidget
sleep 1; pkill -f "run $widget"   # the window `pin` detached, found by this run's temp path
pinned=""
for _ in $(seq "${1:-10}"); do
  $bin run "$widget" >/dev/null 2>&1 &
  pid=$!
  sleep 5
  pinned+="$(field $pid VmRSS)"$'\n'
  kill $pid; wait $pid 2>/dev/null || true
done
printf 'pinned widget window (run):         '; printf %s "$pinned" | median
rm -rf "$cfg"
```

### `measure.sh` (the driver, as run for execution B)

The two executions used this script. Execution A used the same script without the failed-launch counter and
without the extra one-second wait after the Xvfb answers. The scratch directory of the session, a
path outside the repository, is written `$SCRATCH` here, and the repository directory `$REPO`.

```bash
#!/usr/bin/env bash
# Measurement driver (docs/measurements.md protocol). Run from the repository root of the os-integ worktree.
S=${SCRATCH:?}
H=$S/H
cd "$REPO" || exit 2
load() { awk '{print $1" / "$2" / "$3" (1/5/15 min)"}' /proc/loadavg; }
busy() { pgrep -l -x 'cc1plus|ld|cmake|make|ninja|c++|g++' | head -3; }
median() { sort -n | awk '{a[NR]=$1} END{printf "median %.1f min %.1f max %.1f (n=%d)\n", (a[int((NR+1)/2)]+a[int(NR/2)+1])/2, a[1], a[NR], NR}'; }

echo "commit: $(git rev-parse HEAD)"
echo "start $(date +%T), load before: $(load)"
echo "build tools running: [$(busy)]"

echo "== series 1: parse_bench (10 processes x 101 iterations), load at start $(load)"
for s in 02-signup-form 05-system-monitor; do
  for i in $(seq 10); do
    $H/parse_bench libraries/openui-default.library.json scenes-upstream/$s/stream.oui 101 | sed "s/^/$s /"
  done
done
echo "load at end of series 1: $(load)"

echo "== series 3: conformance, 30 runs (ms), load at start $(load)"
for i in $(seq 30); do
  a=$(date +%s%N)
  ./build-docs/conformance fixtures/upstream-1.0 --chunks 100 >/dev/null
  rc=$?
  b=$(date +%s%N)
  echo "$(( (b-a)/1000000 )) rc=$rc"
done > $S/meas-conf.txt
awk '{print $1}' $S/meas-conf.txt | median
grep -vc "rc=0" $S/meas-conf.txt
echo "load at end of series 3: $(load)"

echo "== series 4: binary size"
stat -c '%s %n' build-docs/opensurface
cp build-docs/opensurface $S/opensurface.stripped && strip $S/opensurface.stripped
stat -c '%s %n' $S/opensurface.stripped

# Private Xvfb on a free display number.
N=
for n in $(seq 150 190); do
  if ! xdpyinfo -display ":$n" >/dev/null 2>&1 && [ ! -e "/tmp/.X$n-lock" ]; then N=$n; break; fi
done
Xvfb ":$N" -screen 0 1280x800x24 -nolisten tcp >$S/xvfb-meas.log 2>&1 &
XP=$!
for i in $(seq 100); do xdpyinfo -display ":$N" >/dev/null 2>&1 && break; sleep 0.1; done
sleep 1
export DISPLAY=:$N FLTK_BACKEND=x11
echo "Xvfb :$N (pid $XP)"

echo "== series 2: first_widget (30 processes each), load at start $(load)"
FAILS=0
for s in 05-system-monitor 02-signup-form; do
  for i in $(seq 30); do
    out=$($H/first_widget libraries/openui-default.library.json scenes-upstream/$s/stream.oui 2>&1); rc=$?
    if [ $rc -ne 0 ]; then FAILS=$((FAILS+1)); echo "first_widget FAILED rc=$rc ($s run $i): $out" >&2; else echo "$s $out"; fi
  done
done > $S/meas-first.txt
echo "first_widget failed processes: $FAILS"
for s in 05-system-monitor 02-signup-form; do
  echo "$s first_ms: $(grep "^$s " $S/meas-first.txt | sed 's/.*first_ms=\([0-9.]*\).*/\1/' | median)"
  echo "$s full_ms:  $(grep "^$s " $S/meas-first.txt | sed 's/.*full_ms=\([0-9.]*\).*/\1/' | median)"
  grep "^$s " $S/meas-first.txt | head -1
done
echo "load at end of series 2: $(load)"

echo "== series 5: rss.sh 10 runs, load at start $(load)"
bash $H/rss.sh 10
echo "load at end of series 5: $(load)"

kill $XP 2>/dev/null; wait $XP 2>/dev/null
echo "end $(date +%T)"
```
