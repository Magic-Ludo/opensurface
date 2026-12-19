#!/usr/bin/env bash
# Pin test under X11: starts its own Xvfb and the EWMH stub window manager, runs floatwin_selftest
# with --x11-check, then reads _NET_WM_STATE of the live window with xprop (pinned, then unpinned).
#
#   renderer/fltk/tests/pin_x11.sh [build-dir]        needs: Xvfb, xprop
#
# On a machine with Wayland (WSLg...) FLTK would ignore DISPLAY, so WAYLAND_DISPLAY is unset and
# FLTK_BACKEND=x11 is set. Only the processes started here are stopped.
set -u
BUILD="${1:-build}"
DISP=":97"
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; wait 2>/dev/null; rm -f "$TMP"; }
TMP="$(mktemp)"
trap cleanup EXIT

for tool in Xvfb xprop; do command -v "$tool" >/dev/null || { echo "missing tool: $tool" >&2; exit 2; }; done
for bin in floatwin_selftest ewmh_stub_wm; do [ -x "$BUILD/$bin" ] || { echo "missing $BUILD/$bin (build first)" >&2; exit 2; }; done

Xvfb "$DISP" -screen 0 1280x900x24 -nolisten tcp >/dev/null 2>&1 &
PIDS+=($!)
for _ in $(seq 50); do xprop -display "$DISP" -root >/dev/null 2>&1 && break; sleep 0.1; done
xprop -display "$DISP" -root >/dev/null 2>&1 || { echo "Xvfb did not start on $DISP" >&2; exit 2; }

export DISPLAY="$DISP" FLTK_BACKEND=x11
unset WAYLAND_DISPLAY

"$BUILD/ewmh_stub_wm" >/dev/null 2>&1 &
PIDS+=($!)
sleep 0.3

status=0
for mode in pinned unpinned; do
  extra=""; [ "$mode" = unpinned ] && extra="--unpinned"
  echo "== $mode =="
  "$BUILD/floatwin_selftest" --x11-check $extra --hold 2 >"$TMP" 2>&1 &
  test_pid=$!
  xid=""
  for _ in $(seq 100); do
    xid="$(sed -n 's/.*xid=\(0x[0-9a-f]*\).*/\1/p' "$TMP" | head -1)"
    grep -q '^holding' "$TMP" && break
    sleep 0.1
  done
  if [ -n "$xid" ] && [ "$xid" != 0x0 ]; then
    echo "xprop -id $xid _NET_WM_STATE ->  $(xprop -id "$xid" _NET_WM_STATE 2>&1)"
    case "$mode" in
      pinned)   xprop -id "$xid" _NET_WM_STATE | grep -q '_NET_WM_STATE_ABOVE' && echo "PASS xprop shows ABOVE" || { echo "FAIL xprop: no ABOVE"; status=1; } ;;
      unpinned) xprop -id "$xid" _NET_WM_STATE | grep -q '_NET_WM_STATE_BELOW' && echo "PASS xprop shows BELOW" || { echo "FAIL xprop: no BELOW"; status=1; } ;;
    esac
  else
    echo "FAIL could not find the window id"; status=1
  fi
  wait "$test_pid" || status=1
  cat "$TMP"
done

# Negative control: a window manager that announces ABOVE/BELOW but never applies them. The same
# checks must FAIL, otherwise they would prove nothing.
echo "== negative control (deaf window manager) =="
kill "${PIDS[-1]}" 2>/dev/null; wait "${PIDS[-1]}" 2>/dev/null
"$BUILD/ewmh_stub_wm" --deaf >/dev/null 2>&1 &
PIDS+=($!)
sleep 0.3
if "$BUILD/floatwin_selftest" --x11-check >"$TMP" 2>&1; then
  echo "FAIL the checks passed although the window manager ignores the requests"; status=1
else
  echo "PASS the checks fail when the window manager ignores the requests ($(grep -c '^FAIL' "$TMP") failing check(s))"
fi
exit $status
