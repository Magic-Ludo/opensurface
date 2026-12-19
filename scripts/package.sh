#!/usr/bin/env bash
# package.sh — produces dist/opensurface-linux.tar.gz and dist/opensurface-windows.zip
# Each archive includes the binary, LICENSE, THIRD_PARTY_NOTICES.md, README.txt, the playlist, scenes,
# libraries, example widgets and docs/cli-help.md (when the file exists).
# Resource paths are relative to the executable. --scenes and --lib select alternatives.
# No secret in the archives; the --live key only goes through OPENSURFACE_LLM_API_KEY.
# scripts/test-package.sh checks the result by listing both archives.
#
# Optional environment (the defaults are the historical fixed paths):
#   OPENSURFACE_BUILD_DIR            Linux build directory      (default: <repo>/build)
#   OPENSURFACE_WIN_BUILD_DIR        mingw build directory      (default: <repo>/build-win)
#   OPENSURFACE_PACKAGE_DIST         output directory           (default: <repo>/dist)
#   OPENSURFACE_PACKAGE_NO_BUILD=1   package the binaries as they are, without running cmake
#   OPENSURFACE_MINGW_ROOT           mingw-w64 install whose bin/ is put first on PATH
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIST="${OPENSURFACE_PACKAGE_DIST:-$ROOT/dist}"
BUILD_LINUX="${OPENSURFACE_BUILD_DIR:-$ROOT/build}"
BUILD_WIN="${OPENSURFACE_WIN_BUILD_DIR:-$ROOT/build-win}"
LIB_SRC="$ROOT/fixtures/upstream-1.0/library.json"

# mingw (Windows build): when OPENSURFACE_MINGW_ROOT is given, its tools first.
if [ -n "${OPENSURFACE_MINGW_ROOT:-}" ]; then
  export PATH="$OPENSURFACE_MINGW_ROOT/bin:$PATH"
fi

if [ "${OPENSURFACE_PACKAGE_NO_BUILD:-0}" = 1 ]; then
  echo "== build skipped (OPENSURFACE_PACKAGE_NO_BUILD=1): packaging the existing binaries"
else
  echo "== build Linux ($BUILD_LINUX/opensurface)"
  cmake -S "$ROOT" -B "$BUILD_LINUX" -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build "$BUILD_LINUX" -j --target opensurface

  echo "== build Windows ($BUILD_WIN/opensurface.exe, mingw-w64)"
  if [ ! -f "$BUILD_WIN/CMakeCache.txt" ]; then
    cmake -S "$ROOT" -B "$BUILD_WIN" \
      -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/toolchain-mingw.cmake" \
      ${OPENSURFACE_MINGW_ROOT:+-DOPENSURFACE_MINGW_ROOT="$OPENSURFACE_MINGW_ROOT"} >/dev/null
  fi
  cmake --build "$BUILD_WIN" -j --target opensurface
fi

[ -x "$BUILD_LINUX/opensurface" ] || { echo "ERROR: $BUILD_LINUX/opensurface missing" >&2; exit 1; }
[ -f "$BUILD_WIN/opensurface.exe" ] || { echo "ERROR: $BUILD_WIN/opensurface.exe missing" >&2; exit 1; }
[ -f "$LIB_SRC" ] || { echo "ERROR: $LIB_SRC missing" >&2; exit 1; }
# The archives ship the license texts: a missing one is a packaging error, not something to skip.
for f in LICENSE THIRD_PARTY_NOTICES.md; do
  [ -f "$ROOT/$f" ] || { echo "ERROR: $ROOT/$f missing" >&2; exit 1; }
done

write_readme() {
  cat > "$1/README.txt" <<'EOF'
OpenSurface — native C++20 + FLTK rendering of OpenUI Lang (no WebView, no shell from a widget).

Run from this folder (the executable resolves the bundled assets relative to its own directory).
On Linux type ./opensurface, on Windows opensurface.exe; the commands below are written
without the prefix.

Widgets, no network
  opensurface demo                  replay the playlist in scenes/playlist.json
  opensurface demo --stream         also write the replayed source text to stderr as it streams
  opensurface demo --selftest       self-test (a display is required, Xvfb works)
  opensurface demo --selftest-core  core only, no display
  opensurface pin 01-system-monitor / list / run <file.owidget> / unpin <name>
  opensurface pin examples/widgets/06-todo.owidget

Language model, network (OpenRouter, a compatible URL or a local server; through curl)
  OPENSURFACE_LLM_API_KEY="..." opensurface "A system monitor" --live
  OPENSURFACE_LLM_API_KEY="..." opensurface "A system monitor" --live --stream
  OPENSURFACE_LLM_API_KEY="..." opensurface "A system monitor" --live --timeout 90
  opensurface edit <name> "<change>"   patch a pinned widget (same options)
  --stream     shows the text as it streams, on stderr.
  --timeout N  idle timeout of the model in seconds, 1 to 600; it can also be set with
               opensurface setup, which stores it in config.json.

Configuration
  opensurface setup       guided configuration in 4 steps (model, host tools, display, calendar);
                          writes config.json, never a key. --yes keeps the current values.
  opensurface doctor      checks every module and prints OK, WARN or FAIL with a repair hint;
                          changes nothing. --test-connection also tests the model and connectors.
  opensurface reset       restores the modules to their defaults.
  opensurface --help      all commands; opensurface <command> --help for one command.
  docs/cli-help.md        the same help pages, as printed by the binary.
  The configuration lives in $XDG_CONFIG_HOME/opensurface (fallback $HOME/.config/opensurface),
  or %APPDATA%\opensurface on Windows.

Forced paths: --scenes DIR, --lib FILE. API key: only through the environment variable
OPENSURFACE_LLM_API_KEY (for openrouter.ai only, OPENROUTER_API_KEY is the fallback), never as an
argument or in a file.

LICENSE and THIRD_PARTY_NOTICES.md are in this folder.
EOF
}

# Editor backups, version-control leftovers, and user configuration or key files must never ship, even if
# they sit in a source directory that is copied whole. Each removal is printed.
prune_junk() {  # $1=directory to clean
  local junk=( \( -name '.git*' -o -name '*.bak' -o -name '*.orig' -o -name '*.rej' -o -name '*.swp'
                 -o -name '*~' -o -name '.DS_Store' -o -name 'config.json' -o -name '.config.json.tmp'
                 -o -name '.env*' -o -name '*.pem' -o -name '*.key' \) )
  find "$1" "${junk[@]}" -print | sort | while IFS= read -r f; do
    echo "pruned from the archive: ${f#"$1"/}"
  done
  find "$1" "${junk[@]}" -prune -exec rm -rf {} +
}

stage() {  # $1=stage dir, $2=source binary, $3=delivered binary name
  rm -rf "$1"
  mkdir -p "$1/opensurface"
  cp "$2" "$1/opensurface/$3"
  cp -r "$ROOT/scenes" "$ROOT/scenes-upstream" "$ROOT/libraries" "$1/opensurface/"
  mkdir -p "$1/opensurface/examples"
  cp -r "$ROOT/examples/widgets" "$1/opensurface/examples/"
  cp "$LIB_SRC" "$1/opensurface/library.json"
  cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_NOTICES.md" "$1/opensurface/"
  if [ -f "$ROOT/docs/cli-help.md" ]; then
    mkdir -p "$1/opensurface/docs"
    cp "$ROOT/docs/cli-help.md" "$1/opensurface/docs/"
  fi
  prune_junk "$1/opensurface"
  write_readme "$1/opensurface"
}

mkdir -p "$DIST"
STAGE_LINUX="$DIST/.stage-linux"
STAGE_WIN="$DIST/.stage-windows"
trap 'rm -rf "$STAGE_LINUX" "$STAGE_WIN"' EXIT

stage "$STAGE_LINUX" "$BUILD_LINUX/opensurface" opensurface
chmod +x "$STAGE_LINUX/opensurface/opensurface"
tar -czf "$STAGE_LINUX/opensurface-linux.tar.gz" -C "$STAGE_LINUX" opensurface
mv "$STAGE_LINUX/opensurface-linux.tar.gz" "$DIST/opensurface-linux.tar.gz"
echo "OK $DIST/opensurface-linux.tar.gz"

stage "$STAGE_WIN" "$BUILD_WIN/opensurface.exe" opensurface.exe
if command -v zip >/dev/null 2>&1; then
  (cd "$STAGE_WIN" && zip -qr "$STAGE_WIN/opensurface-windows.zip" opensurface)
else
  python3 - "$STAGE_WIN" "$STAGE_WIN/opensurface-windows.zip" <<'PY'
import pathlib, sys, zipfile
stage, out = pathlib.Path(sys.argv[1]), sys.argv[2]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for p in sorted((stage / "opensurface").rglob("*")):
        if p.is_file():
            z.write(p, p.relative_to(stage))
PY
fi
mv "$STAGE_WIN/opensurface-windows.zip" "$DIST/opensurface-windows.zip"
echo "OK $DIST/opensurface-windows.zip"
