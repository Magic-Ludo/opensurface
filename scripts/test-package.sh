#!/usr/bin/env bash
# Checks scripts/package.sh: builds both archives and verifies their contents by listing.
#
#   scripts/test-package.sh [--no-build]
#
# Scenario 1 runs the real scripts/package.sh on this working tree (it builds build/ and build-win/ unless
# --no-build is given, in which case the existing binaries are packaged) and writes the archives to a
# temporary directory, never to dist/.
# Scenario 2 runs a copy of package.sh in a throw-away tree that contains stray junk (a .bak file, a user
# config.json, a key file) and checks that none of it reaches an archive.
# Scenario 3 checks the checker itself: doctored copies of the real archive must be rejected.
#
# Each archive must contain: LICENSE, THIRD_PARTY_NOTICES.md, README.txt, scenes/ with playlist.json,
# scenes-upstream/, libraries/, examples/widgets/, library.json, the binary, and docs/cli-help.md when that
# file exists in the repository. It must not contain: .git*, build or dist directories, a user configuration
# or key file, backup files, or anything that looks like an API key. README.txt must mention
# `--live --stream`, `--timeout`, `opensurface setup` and `opensurface doctor`.
set -u
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
NO_BUILD=0
[[ ${1:-} == --no-build ]] && NO_BUILD=1
TMP=$(mktemp -d "${TMPDIR:-/tmp}/test-package.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
pass=0; fail=0
CHECK_FAILS=0    # failures reported by the last check_archive call

ok()  { echo "PASS $1"; ((pass++)); }
bad() { echo "FAIL $1"; ((fail++)); }
check() { if (($2 == 0)); then ok "$1"; else bad "$1"; fi; }

# ---- archive access (tar.gz and zip through one interface) ------------------------------------------------
# list_entries <archive>: one path per line, directories without trailing slash, leading "./" removed.
list_entries() {
  case $1 in
    *.tar.gz) tar -tzf "$1" | sed -e 's#^\./##' -e 's#/$##' ;;
    *.zip) python3 -I - "$1" <<'PY'
import sys, zipfile
for n in zipfile.ZipFile(sys.argv[1]).namelist():
    print(n.rstrip("/"))
PY
    ;;
  esac
}
# list_files <archive>: regular files only.
list_files() {
  case $1 in
    *.tar.gz) tar -tzf "$1" | grep -v '/$' | sed 's#^\./##' ;;
    *.zip) python3 -I - "$1" <<'PY'
import sys, zipfile
for i in zipfile.ZipFile(sys.argv[1]).infolist():
    if not i.filename.endswith("/"):
        print(i.filename)
PY
    ;;
  esac
}
# read_member <archive> <path>: content of one member on stdout.
read_member() {
  case $1 in
    *.tar.gz) tar -xzOf "$1" "$2" 2>/dev/null ;;
    *.zip) python3 -I - "$1" "$2" <<'PY'
import sys, zipfile
try:
    sys.stdout.buffer.write(zipfile.ZipFile(sys.argv[1]).read(sys.argv[2]))
except KeyError:
    sys.exit(1)
PY
    ;;
  esac
}
integrity() { # integrity <archive>
  case $1 in
    *.tar.gz) gzip -t "$1" && tar -tzf "$1" >/dev/null ;;
    *.zip) python3 -I - "$1" <<'PY'
import sys, zipfile
bad = zipfile.ZipFile(sys.argv[1]).testzip()
sys.exit(1 if bad else 0)
PY
    ;;
  esac
}

# check_archive <label> <archive> <binary-name> <repo-root>: prints PASS/FAIL lines, sets CHECK_FAILS.
check_archive() {
  local label=$1 archive=$2 binname=$3 repo=$4
  local before=$fail entries files p readme
  entries=$(list_entries "$archive") || entries=
  files=$(list_files "$archive") || files=
  local top=opensurface

  has_file() { grep -qxF -- "$top/$1" <<<"$files"; }
  has_under() { grep -q -- "^$top/$1/." <<<"$files"; }

  check "$label: integrity test" "$(integrity "$archive" >/dev/null 2>&1; echo $?)"
  # Every entry lives under the single top-level directory, with no absolute or parent-relative path.
  check "$label: single top-level directory, no absolute or .. path" \
    "$(! grep -vE "^$top(/|\$)" <<<"$entries" | grep -q . && ! grep -qE '(^/|(^|/)\.\.(/|$))' <<<"$entries"; echo $?)"

  for p in LICENSE THIRD_PARTY_NOTICES.md README.txt library.json "$binname" scenes/playlist.json; do
    check "$label: contains $p" "$(has_file "$p"; echo $?)"
  done
  for p in scenes scenes-upstream libraries examples/widgets; do
    check "$label: contains files under $p/" "$(has_under "$p"; echo $?)"
  done
  if [[ -f $repo/docs/cli-help.md ]]; then
    check "$label: contains docs/cli-help.md" "$(has_file docs/cli-help.md; echo $?)"
  fi
  # The packaged files are the repository files, not empty placeholders.
  for p in LICENSE THIRD_PARTY_NOTICES.md; do
    check "$label: $p is non-empty and identical to the repository file" \
      "$(cmp -s <(read_member "$archive" "$top/$p") "$repo/$p"; echo $?)"
  done

  # Forbidden content, matched on every path component.
  local junk
  junk=$(grep -E '(^|/)(\.git[^/]*|build[^/]*|dist|\.stage[^/]*|config\.json|\.config\.json\.tmp|\.env[^/]*|[^/]*\.(bak|orig|rej|swp|pem|key)|[^/]*~|\.DS_Store|id_rsa[^/]*|api[_-]?key[^/]*)$' <<<"$entries" || true)
  check "$label: no .git, build, dist, user configuration, key or backup file${junk:+ (found: $(tr '\n' ' ' <<<"$junk"))}" \
    "$([[ -z $junk ]]; echo $?)"

  # README.txt must describe the current command line.
  readme=$(read_member "$archive" "$top/README.txt")
  for p in '--live --stream' '--timeout' 'opensurface setup' 'opensurface doctor'; do
    check "$label: README.txt mentions \`$p\`" "$(grep -qF -- "$p" <<<"$readme"; echo $?)"
  done

  # No file in the archive carries something that looks like an API key (text files only).
  local x=$TMP/scan.$$
  rm -rf "$x"; mkdir -p "$x"
  case $archive in
    *.tar.gz) tar -xzf "$archive" -C "$x" ;;
    *.zip) python3 -I -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' "$archive" "$x" ;;
  esac
  check "$label: no API-key-looking string in any text file" \
    "$(! grep -rIlE 'sk-[A-Za-z0-9_-]{20,}|Bearer [A-Za-z0-9._-]{20,}' "$x" | grep -q .; echo $?)"
  rm -rf "$x"

  CHECK_FAILS=$((fail - before))
  echo "INFO $label: $(grep -c . <<<"$files") files, $(grep -c . <<<"$entries") entries"
}

# ---- scenario 1: the real script on this tree -------------------------------------------------------------
echo "== scenario 1: scripts/package.sh on this working tree"
D1=$TMP/dist1
dist_before=$(ls -la --time-style=full-iso "$ROOT/dist" 2>/dev/null | md5sum)
env_build=()
((NO_BUILD)) && env_build=(OPENSURFACE_PACKAGE_NO_BUILD=1)
env ${env_build[@]+"${env_build[@]}"} OPENSURFACE_PACKAGE_DIST="$D1" "$ROOT/scripts/package.sh" >"$TMP/package1.log" 2>&1
rc=$?
check "package.sh exits 0 (log: package1.log, last line: $(tail -n 1 "$TMP/package1.log"))" "$rc"
if ((rc != 0)); then tail -n 20 "$TMP/package1.log"; fi
check "package.sh leaves dist/ of the repository untouched when OPENSURFACE_PACKAGE_DIST is set" \
  "$([[ $(ls -la --time-style=full-iso "$ROOT/dist" 2>/dev/null | md5sum) == "$dist_before" ]]; echo $?)"
LIN=$D1/opensurface-linux.tar.gz
WIN=$D1/opensurface-windows.zip
check "linux archive exists" "$([[ -f $LIN ]]; echo $?)"
check "windows archive exists" "$([[ -f $WIN ]]; echo $?)"
if [[ -f $LIN && -f $WIN ]]; then
  check_archive linux "$LIN" opensurface "$ROOT"
  check_archive windows "$WIN" opensurface.exe "$ROOT"
  check "linux binary is executable in the tarball" \
    "$(tar -tvzf "$LIN" | grep -E '^-[rwx-]*x[rwx-]* .* opensurface/opensurface$' >/dev/null; echo $?)"
fi

# ---- scenario 2: junk in the source tree must not reach the archives --------------------------------------
echo "== scenario 2: stray files in the source tree"
R2=$TMP/tree
mkdir -p "$R2/scripts" "$R2/fixtures/upstream-1.0" "$R2/docs" "$R2/examples" "$R2/stub-build" "$R2/stub-win"
cp "$ROOT/scripts/package.sh" "$R2/scripts/"
cp -r "$ROOT/scenes" "$ROOT/scenes-upstream" "$ROOT/libraries" "$R2/"
cp -r "$ROOT/examples/widgets" "$R2/examples/"
cp "$ROOT/fixtures/upstream-1.0/library.json" "$R2/fixtures/upstream-1.0/"
cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_NOTICES.md" "$R2/"
cp "$ROOT/docs/cli-help.md" "$R2/docs/" 2>/dev/null
printf 'x' >"$R2/scenes/playlist.json.bak"
printf '{}' >"$R2/scenes/config.json"
printf 'k' >"$R2/libraries/private.pem"
printf 'k' >"$R2/examples/widgets/.env"
printf 'k' >"$R2/scenes/01-system-monitor/stream.oui~"
printf '#!/bin/sh\n' >"$R2/stub-build/opensurface"; chmod +x "$R2/stub-build/opensurface"
printf 'MZ' >"$R2/stub-win/opensurface.exe"
D2=$TMP/dist2
OPENSURFACE_PACKAGE_NO_BUILD=1 OPENSURFACE_BUILD_DIR="$R2/stub-build" OPENSURFACE_WIN_BUILD_DIR="$R2/stub-win" \
  OPENSURFACE_PACKAGE_DIST="$D2" "$R2/scripts/package.sh" >"$TMP/package2.log" 2>&1
rc2=$?
check "package.sh on the junk tree exits 0 (last line: $(tail -n 1 "$TMP/package2.log"))" "$rc2"
if [[ -f $D2/opensurface-linux.tar.gz && -f $D2/opensurface-windows.zip ]]; then
  check_archive "junk-tree linux" "$D2/opensurface-linux.tar.gz" opensurface "$R2"
  check_archive "junk-tree windows" "$D2/opensurface-windows.zip" opensurface.exe "$R2"
else
  bad "junk-tree archives were not produced"
fi

# ---- scenario 3: the checker must reject doctored archives ------------------------------------------------
echo "== scenario 3: the checker rejects bad archives"
if [[ -f $LIN ]]; then
  doctor() { # doctor <name> <shell snippet run inside the extracted tree> -> $TMP/<name>.tar.gz
    local d=$TMP/doc-$1
    rm -rf "$d"; mkdir -p "$d"
    tar -xzf "$LIN" -C "$d"
    (cd "$d/opensurface" && eval "$2") 2>/dev/null
    tar -czf "$TMP/$1.tar.gz" -C "$d" opensurface
  }
  expect_rejected() { # expect_rejected <name> <snippet>
    doctor "$1" "$2"
    local f0=$fail p0=$pass
    check_archive "doctored($1)" "$TMP/$1.tar.gz" opensurface "$ROOT" >"$TMP/doctored-$1.out"
    local n=$CHECK_FAILS
    # The checker's own FAIL lines are expected here: do not count them as test failures.
    fail=$f0; pass=$p0
    check "doctored archive '$1' is rejected ($n check(s) failed)" "$((n > 0 ? 0 : 1))"
  }
  expect_rejected no-license 'rm LICENSE'
  expect_rejected no-notices 'rm THIRD_PARTY_NOTICES.md'
  expect_rejected no-playlist 'rm scenes/playlist.json'
  expect_rejected no-cli-help 'rm -f docs/cli-help.md'
  expect_rejected empty-license ': > LICENSE'
  expect_rejected with-bak 'touch scenes/x.bak'
  expect_rejected with-git 'mkdir .git && touch .git/config'
  expect_rejected with-build-dir 'mkdir build && touch build/CMakeCache.txt'
  expect_rejected with-user-config 'echo "{}" > config.json'
  expect_rejected with-key-file 'touch libraries/id.pem'
  expect_rejected with-api-key 'echo "OPENSURFACE_LLM_API_KEY=sk-abcdefghijklmnopqrstuvwxyz0123" >> README.txt'
  expect_rejected readme-without-stream 'grep -v -e "--live --stream" README.txt > r && mv r README.txt'
  expect_rejected readme-without-timeout 'grep -v -e "--timeout" README.txt > r && mv r README.txt'
  expect_rejected readme-without-setup 'grep -v -e "opensurface setup" README.txt > r && mv r README.txt'
  expect_rejected readme-without-doctor 'grep -v -e "opensurface doctor" README.txt > r && mv r README.txt'
  expect_rejected no-examples 'rm -rf examples'
else
  bad "scenario 3 skipped: no linux archive"
fi

echo
echo "test-package: $pass passed, $fail failed"
((fail == 0))
