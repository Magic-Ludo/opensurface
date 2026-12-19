#!/usr/bin/env bash
# Checks scripts/run-gates.sh itself: a sabotaged gate must make it fail, a good run must pass.
#
#   scripts/test-run-gates.sh <already-built-build-dir>
#
# The build directory is only read (its binaries are symlinked into a temporary directory, where one of
# them is replaced by a stub). Every scenario runs run-gates.sh with --no-build.
set -u
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
REAL=${1:-}
[[ -n $REAL && -x $REAL/conformance ]] || { echo "usage: $0 <built-build-dir>" >&2; exit 2; }
case $REAL in /*) ;; *) REAL=$PWD/$REAL ;; esac
GATES=$ROOT/scripts/run-gates.sh
TMP=$(mktemp -d "${TMPDIR:-/tmp}/test-run-gates.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
pass=0; fail=0

check() { # check <description> <condition-exit-code>
  if (($2 == 0)); then echo "PASS $1"; ((pass++)); else echo "FAIL $1"; ((fail++)); fi
}

# A build directory whose binaries are symlinks to the real ones; $1 = name of the directory.
fake_build() {
  local d=$TMP/$1 f
  mkdir -p "$d"
  for f in conformance scenecheck fuzz floatwin_selftest; do ln -s "$REAL/$f" "$d/$f"; done
  echo "$d"
}
stub() { # stub <build-dir> <binary> <exit-code> <output lines...>
  local d=$1 bin=$2 rc=$3; shift 3
  rm -f "$d/$bin"
  { echo '#!/usr/bin/env bash'; local l; for l in "$@"; do printf 'echo %q\n' "$l"; done; echo "exit $rc"; } >"$d/$bin"
  chmod +x "$d/$bin"
}
run() { # run <build-dir> <args...>: output in $TMP/out, exit code in $RC
  "$GATES" "$@" >"$TMP/out" 2>&1
  RC=$?
}

# 1. Real binaries, three display-less gates: exit 0 and the raw count is printed.
d=$(fake_build good)
run "$d" --no-build --only conformance,scenecheck-demo,fuzz
check "good run exits 0 (rc=$RC)" $((RC != 0))
grep -q '59 passed, 0 failed, 0 skipped' "$TMP/out"; check "the conformance count is in the table" $?
grep -q '3 gate(s) run, 0 failed' "$TMP/out"; check "the footer counts 3 gates, 0 failed" $?

# 2. The conformance gate exits 1 with a failure count: the run must fail and name the gate.
d=$(fake_build bad-exit)
stub "$d" conformance 1 "fuzz: 5800 random chunkings" "58 passed, 1 failed, 0 skipped, chunk-fuzz mismatches: 0"
run "$d" --no-build --only conformance,fuzz
check "a gate exiting 1 makes the script exit 1 (rc=$RC)" $((RC != 1))
grep -q 'FAILED: ' "$TMP/out" && grep -q '^conformance *1 ' "$TMP/out"; check "the failing gate is named in the table" $?

# 3. The first failure stops the run: the next gate never ran.
[[ ! -e $d/gates-logs/fuzz.log ]]; check "without --keep-going the later gate did not run" $?

# 4. With --keep-going the later gate runs, and the exit code is still 1.
run "$d" --no-build --keep-going --only conformance,fuzz
check "--keep-going still exits 1 (rc=$RC)" $((RC != 1))
[[ -s $d/gates-logs/fuzz.log ]]; check "--keep-going ran the later gate" $?

# 5. A gate that exits 0 but never prints its count line must not pass.
d=$(fake_build silent)
stub "$d" conformance 0 "all good, trust me"
run "$d" --no-build --only conformance
check "exit 0 without the count line fails (rc=$RC)" $((RC != 1))
grep -q 'missing /' "$TMP/out"; check "the missing count line is reported" $?

# 6. A gate that exits 0 and prints its count line, but also a forbidden line, must not pass.
d=$(fake_build forbidden)
stub "$d" scenecheck 0 "OK   01-a" "FAIL 02-b" "  errors=[]"
run "$d" --no-build --only scenecheck-demo
check "a FAIL line in scenecheck output fails the gate (rc=$RC)" $((RC != 1))

# 7. A missing binary fails the run.
d=$(fake_build missing)
rm -f "$d/fuzz"
run "$d" --no-build --only fuzz
check "a missing executable fails (rc=$RC)" $((RC != 1))

# 8. A graphical gate: Xvfb is started on a free display, the gate passes, and our Xvfb is gone afterwards.
d=$(fake_build gui)
run "$d" --no-build --only floatwin_selftest
check "graphical gate exits 0 (rc=$RC)" $((RC != 0))
disp=$(grep -o 'Xvfb ready on :[0-9]*' "$TMP/out" | grep -o ':[0-9]*$')
[[ -n $disp ]]; check "a display number was chosen (${disp:-none})" $?
if [[ -n $disp ]]; then
  sleep 0.5
  ! xdpyinfo -display "$disp" >/dev/null 2>&1; check "the script's Xvfb is stopped on exit" $?
fi

# 9. An unknown gate name and a missing build directory are usage errors (exit 2).
run "$d" --no-build --only nonexistent
check "an unknown gate name exits 2 (rc=$RC)" $((RC != 2))
run "$TMP/does-not-exist" --no-build
check "a missing build directory exits 2 (rc=$RC)" $((RC != 2))

echo
echo "test-run-gates: $pass passed, $fail failed"
((fail == 0))
