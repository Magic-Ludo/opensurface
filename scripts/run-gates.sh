#!/usr/bin/env bash
# Run every OpenSurface gate against one build directory and print the raw counts.
#
#   scripts/run-gates.sh <build-dir> [--no-build] [--keep-going] [--only a,b,...] [--win <mingw-build-dir>] [--list]
#
# What it does:
#   1. builds <build-dir> (cmake --build <build-dir> -j) unless --no-build; the directory must already be
#      configured (cmake -S . -B <build-dir> -DCMAKE_BUILD_TYPE=Release);
#   2. starts a private Xvfb on a free display number (checked with xdpyinfo and /tmp/.X<n>-lock) the first time
#      a graphical gate needs it, and stops only that Xvfb when it exits;
#   3. runs each gate in a clean environment (temporary HOME, FLTK_BACKEND=x11, no API key), writing its output
#      to <build-dir>/gates-logs/<gate>.log;
#   4. prints a table of the raw count line(s) each gate printed.
#
# A gate fails when its exit code is not 0, or when a line it must print is missing, or when it prints a line
# that is forbidden (every gate forbids an AddressSanitizer error and a UBSan "runtime error"). ASAN_OPTIONS,
# UBSAN_OPTIONS and LSAN_OPTIONS from the caller are passed to the gates; nothing else is.
# The first failure stops the run with exit code 1 (--keep-going runs the rest and still exits 1). Nothing is pass-by-default: a gate that exits 0 without printing its count line fails.
#
# --win <dir> also runs the full mingw build (cmake --build <dir> -j, no --target) as the last gate. The
# directory must already be configured with cmake/toolchain-mingw.cmake.
set -u
shopt -s inherit_errexit 2>/dev/null || true

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$ROOT" || exit 2

usage() { awk 'NR > 1 { if (/^#/) print substr($0, 3); else exit }' "${BASH_SOURCE[0]}"; }

BUILD=
DO_BUILD=1
KEEP_GOING=0
ONLY=
WIN=
LIST=0
while (($#)); do
  case $1 in
    --no-build) DO_BUILD=0 ;;
    --keep-going) KEEP_GOING=1 ;;
    --only) shift; ONLY=${1:-}; [[ -n $ONLY ]] || { echo "run-gates: --only needs a comma-separated list" >&2; exit 2; } ;;
    --win) shift; WIN=${1:-}; [[ -n $WIN ]] || { echo "run-gates: --win needs a directory" >&2; exit 2; } ;;
    --list) LIST=1 ;;
    -h|--help) usage; exit 0 ;;
    -*) echo "run-gates: unknown option $1" >&2; usage >&2; exit 2 ;;
    *) if [[ -z $BUILD ]]; then BUILD=$1; else echo "run-gates: one build directory only" >&2; exit 2; fi ;;
  esac
  shift
done
if [[ -z $BUILD ]] && ((LIST == 0)); then usage >&2; exit 2; fi
BUILD=${BUILD%/}
case $BUILD in /*) ;; *) BUILD=$ROOT/$BUILD ;; esac
if [[ -n $WIN ]]; then WIN=${WIN%/}; case $WIN in /*) ;; *) WIN=$ROOT/$WIN ;; esac; fi

LOGS=$BUILD/gates-logs
CFG=
XVFB_PID=
DISPLAY_NAME=
ROWS=()        # "gate|exit|count" lines for the final table
FAILED=0
RAN=0

cleanup() {
  if [[ -n $XVFB_PID ]]; then kill "$XVFB_PID" 2>/dev/null; wait "$XVFB_PID" 2>/dev/null; fi
  [[ -n $CFG ]] && rm -rf "$CFG"
}
trap cleanup EXIT

# ---- gate table -----------------------------------------------------------------------------------------
# gate NAME DISPLAY SPEC... -- COMMAND...
#   DISPLAY: 1 = needs the private Xvfb, 0 = runs without a display (DISPLAY is not even set)
#   SPEC:    E:<regex>  at least one output line must match (the last match is the count shown)
#            C:<regex>  count the matching lines (at least one is required; the count is shown)
#            F:<regex>  no output line may match
#   COMMAND: run from the repository root; $B is the build directory.
GATES=()
gate() { GATES+=("$(printf '%q ' "$@")"); }

B=$BUILD
gate conformance 0 'E:^[0-9]+ passed, 0 failed, 0 skipped, chunk-fuzz mismatches: 0$' -- "$B/conformance" fixtures/upstream-1.0 --chunks 100
gate scenecheck-demo 0 'C:^OK ' 'F:^FAIL' -- "$B/scenecheck" fixtures/upstream-1.0/library.json scenes
gate scenecheck-upstream 0 'C:^OK ' 'F:^FAIL' -- "$B/scenecheck" libraries/openui-default.library.json scenes-upstream
gate fuzz 0 'E:^fuzz: [0-9]+ checks passed, 0 failed; [0-9]+ randomized inputs, 0 crashes$' -- "$B/fuzz" fixtures/upstream-1.0
gate demo-selftest 1 'E:^demo checks: [0-9]+, 0 failed$' 'E:^PASS selftest: [0-9]+ scene\(s\), 0 failure\(s\)$' -- "$B/opensurface" demo --selftest
gate demo-selftest-core 0 'E:^demo checks: [0-9]+, 0 failed$' 'E:^PASS selftest: [0-9]+ scene\(s\), 0 failure\(s\)$' -- "$B/opensurface" demo --selftest-core
gate spike-demo-scenes 1 'E:^Surface action checks: [0-9]+ checks, 0 failed$' 'E:^[0-9]+ scene\(s\), 0 with failures$' -- "$B/spike" --scene scenes --selftest
gate spike-upstream-scenes 1 'E:^Surface action checks: [0-9]+ checks, 0 failed$' 'E:^[0-9]+ scene\(s\), 0 with failures$' -- "$B/spike" --scene scenes-upstream --lib libraries/openui-default.library.json --selftest
gate floatwin_selftest 1 'E:^PASS floatwin_selftest: [0-9]+ check\(s\), 0 failure\(s\)$' -- "$B/floatwin_selftest"
gate components_selftest 1 'E:^[0-9]+ checks, 0 failed$' -- "$B/components_selftest"
for t in prompt_test conversation_test config_test modules_test tui_test help_test stream_test transport_test; do
  gate "$t" 0 "E:^PASS $t: [0-9]+ checks, 0 failures\$" -- "$B/cli/$t"
done
gate live_test 1 'E:^PASS live_test: [0-9]+ checks, 0 failures$' -- "$B/cli/live_test"
for t in host_tools_test query_test connectors_test widgets_test; do
  gate "$t" 0 "E:^PASS $t: [0-9]+ checks, 0 failures\$" -- "$B/host/$t"
done
gate query_surface_test 1 'E:^PASS query_surface_test: [0-9]+ checks, 0 failures$' -- "$B/host/query_surface_test"
# The Python suites start their own private Xvfb when they need one; the two that do not need a display
# run with DISPLAY unset.
PYOK='E:^Ran [0-9]+ tests? in ' ; PYOK2='E:^OK$'
gate test_edit.py 0 "$PYOK" "$PYOK2" -- python3 tests/test_edit.py
gate test_live.py 0 "$PYOK" "$PYOK2" -- python3 tests/test_live.py
gate test_cli.py 0 "$PYOK" "$PYOK2" -- python3 tests/test_cli.py
gate test_transport.py 0 "$PYOK" "$PYOK2" -- python3 tests/test_transport.py
gate test_tui.py 0 "$PYOK" "$PYOK2" -- python3 tests/test_tui.py
gate test_ui_language.py 0 "$PYOK" "$PYOK2" -- python3 tests/test_ui_language.py
gate test_timeouts.py 0 "$PYOK" "$PYOK2" -- python3 tests/test_timeouts.py
gate test_stream.py 0 "$PYOK" "$PYOK2" -- python3 tests/test_stream.py
gate test_connectors.py 0 "$PYOK" "$PYOK2" -- python3 host/tests/test_connectors.py
gate test_widgets_gui.py 0 "$PYOK" "$PYOK2" -- python3 host/tests/test_widgets_gui.py

gate_names() { local g; for g in "${GATES[@]}"; do echo "${g%% *}"; done; }

if ((LIST)); then gate_names; echo "mingw-build (only with --win)"; exit 0; fi

selected() { # is gate $1 in --only (or is --only empty)?
  [[ -z $ONLY ]] && return 0
  case ",$ONLY," in *",$1,"*) return 0 ;; *) return 1 ;; esac
}
if [[ -n $ONLY ]]; then
  IFS=, read -ra want <<<"$ONLY"
  known=" $(gate_names | tr '\n' ' ') "
  for w in "${want[@]}"; do
    case $known in *" $w "*) ;; *) echo "run-gates: unknown gate '$w' (see --list)" >&2; exit 2 ;; esac
  done
fi

# ---- helpers --------------------------------------------------------------------------------------------
print_table() {
  local r name rc count
  printf '\n%-24s %-5s %s\n' GATE EXIT 'RAW COUNT'
  printf '%-24s %-5s %s\n' '------------------------' '-----' '---------'
  for r in "${ROWS[@]+"${ROWS[@]}"}"; do
    IFS='|' read -r name rc count <<<"$r"
    printf '%-24s %-5s %s\n' "$name" "$rc" "$count"
  done
  printf '\n%d gate(s) run, %d failed. Logs: %s\n' "$RAN" "$FAILED" "$LOGS"
}

start_xvfb() {
  [[ -n $DISPLAY_NAME ]] && return 0
  command -v Xvfb >/dev/null && command -v xdpyinfo >/dev/null || { echo "run-gates: Xvfb and xdpyinfo are required for the graphical gates" >&2; return 1; }
  local n
  for n in 99 $(seq 132 199); do
    if ! xdpyinfo -display ":$n" >/dev/null 2>&1 && [[ ! -e /tmp/.X$n-lock ]]; then
      DISPLAY_NAME=:$n
      break
    fi
  done
  [[ -n $DISPLAY_NAME ]] || { echo "run-gates: no free display number" >&2; return 1; }
  Xvfb "$DISPLAY_NAME" -screen 0 1280x800x24 -nolisten tcp >"$LOGS/xvfb.log" 2>&1 &
  XVFB_PID=$!
  local i
  for i in $(seq 1 50); do
    xdpyinfo -display "$DISPLAY_NAME" >/dev/null 2>&1 && { echo "Xvfb ready on $DISPLAY_NAME (pid $XVFB_PID)"; return 0; }
    kill -0 "$XVFB_PID" 2>/dev/null || break
    sleep 0.1
  done
  echo "run-gates: Xvfb did not start on $DISPLAY_NAME (see $LOGS/xvfb.log)" >&2
  XVFB_PID=
  DISPLAY_NAME=
  return 1
}

fail_now() { # print the table and leave
  print_table
  echo "FAILED: $1" >&2
  exit 1
}

run_gate() {
  local name=$1 disp=$2; shift 2
  local specs=() cmd=()
  while (($#)) && [[ $1 != -- ]]; do specs+=("$1"); shift; done
  shift
  cmd=("$@")
  local log=$LOGS/$name.log rc
  if [[ ! -x ${cmd[0]} ]] && ! command -v "${cmd[0]}" >/dev/null; then
    ROWS+=("$name|-|missing executable ${cmd[0]}")
    ((RAN++)); ((FAILED++))
    echo "== $name: missing executable ${cmd[0]}"
    ((KEEP_GOING)) || fail_now "$name"
    return
  fi
  local envv=(PATH="$PATH" HOME="$CFG" XDG_CONFIG_HOME="$CFG" LANG=C.UTF-8 LC_ALL=C.UTF-8 FLTK_BACKEND=x11
              PYTHONDONTWRITEBYTECODE=1 OPENSURFACE_BIN="$BUILD/opensurface" OPENSURFACE_CONNECTORS="$BUILD/connectors")
  # Sanitizer options are the only caller variables passed through (for an OPENSURFACE_SANITIZE build).
  local v
  for v in ASAN_OPTIONS UBSAN_OPTIONS LSAN_OPTIONS; do [[ -n ${!v:-} ]] && envv+=("$v=${!v}"); done
  if [[ $disp == 1 ]]; then
    start_xvfb || { ROWS+=("$name|-|no display"); ((RAN++)); ((FAILED++)); fail_now "$name (no display)"; }
    envv+=(DISPLAY="$DISPLAY_NAME")
  fi
  env -i "${envv[@]}" "${cmd[@]}" >"$log" 2>&1
  rc=$?
  ((RAN++))
  local ok=1 shown=() s kind re n why=
  # Every gate also fails on a sanitizer report: UBSan alone keeps the exit code at 0 by default.
  specs+=('F:ERROR: AddressSanitizer' 'F:: runtime error: ')
  for s in "${specs[@]+"${specs[@]}"}"; do
    kind=${s%%:*}; re=${s#*:}
    case $kind in
      E) n=$(grep -E -c -- "$re" "$log"); if ((n == 0)); then ok=0; why+="missing /$re/; "; else shown+=("$(grep -E -- "$re" "$log" | tail -1)"); fi ;;
      C) n=$(grep -E -c -- "$re" "$log"); if ((n == 0)); then ok=0; why+="missing /$re/; "; else shown+=("$n lines /$re/"); fi ;;
      F) n=$(grep -E -c -- "$re" "$log"); if ((n != 0)); then ok=0; why+="forbidden /$re/ x$n; "; fi ;;
    esac
  done
  ((rc != 0)) && { ok=0; why="exit code $rc; $why"; }
  local count= part
  for part in "${shown[@]+"${shown[@]}"}"; do count+="${count:+ ; }$part"; done
  if ((ok)); then
    ROWS+=("$name|0|$count")
    printf '== %-24s ok  %s\n' "$name" "$count"
  else
    ((FAILED++))
    ROWS+=("$name|$rc|FAILED: ${why%; } ${count:+| $count}")
    printf '== %-24s FAIL (%s)\n' "$name" "${why%; }"
    echo "-- last lines of $log:"; tail -15 "$log" | sed 's/^/   /'
    ((KEEP_GOING)) || fail_now "$name"
  fi
}

# ---- run ------------------------------------------------------------------------------------------------
if [[ ! -d $BUILD ]]; then echo "run-gates: $BUILD does not exist; configure it first: cmake -S . -B ${BUILD##*/} -DCMAKE_BUILD_TYPE=Release" >&2; exit 2; fi
mkdir -p "$LOGS" || exit 2
CFG=$(mktemp -d "${TMPDIR:-/tmp}/opensurface-gates.XXXXXX") || exit 2
rm -f "$LOGS"/*.log

if ((DO_BUILD)); then
  [[ -f $BUILD/CMakeCache.txt ]] || { echo "run-gates: $BUILD is not configured (no CMakeCache.txt)" >&2; exit 2; }
  echo "== build: cmake --build $BUILD -j"
  if cmake --build "$BUILD" -j >"$LOGS/build.log" 2>&1; then
    ROWS+=("build|0|cmake --build ${BUILD##*/} -j: exit 0, $(grep -c 'warning:' "$LOGS/build.log") warning line(s)")
    ((RAN++))
  else
    ROWS+=("build|1|cmake --build failed")
    ((RAN++)); ((FAILED++))
    tail -20 "$LOGS/build.log" | sed 's/^/   /'
    fail_now build
  fi
fi

for g in "${GATES[@]}"; do
  name=${g%% *}
  selected "$name" || continue
  eval "set -- $g"   # the words were quoted with printf %q when the gate was declared
  run_gate "$@"
done

if [[ -n $WIN ]] && selected mingw-build; then
  [[ -f $WIN/CMakeCache.txt ]] || { echo "run-gates: $WIN is not configured" >&2; exit 2; }
  echo "== mingw-build: cmake --build $WIN -j (no --target)"
  if cmake --build "$WIN" -j >"$LOGS/mingw-build.log" 2>&1; then
    ROWS+=("mingw-build|0|cmake --build ${WIN##*/} -j: exit 0, $(grep -c 'warning:' "$LOGS/mingw-build.log") warning line(s)")
    ((RAN++))
  else
    ROWS+=("mingw-build|1|cmake --build failed")
    ((RAN++)); ((FAILED++))
    tail -20 "$LOGS/mingw-build.log" | sed 's/^/   /'
    ((KEEP_GOING)) || fail_now mingw-build
  fi
fi

print_table
((FAILED == 0)) || exit 1
exit 0
