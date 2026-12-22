#!/usr/bin/env bash
set -euo pipefail

# Launch the built NOW UI inside disposable X11 and home directories.
# This is a UI startup smoke test, not a Wolf or Moonlight integration test.
cd "$(dirname "$0")/.."
# Set NOW_BINARY to validate a package installed under /usr/bin instead of a build artifact.
export NOW_BINARY="${NOW_BINARY:-./build/optiplex-desk}"
tmp="$(mktemp -d -t now-gtk-smoke.XXXXXX)"
# gvfsd-fuse can outlive dbus-run-session briefly. Never recurse into an
# attached FUSE mount as part of a throwaway smoke-test cleanup.
cleanup_tmp() {
  local gvfs="$tmp/runtime/gvfs"
  for attempt in 1 2 3 4 5; do
    if ! mountpoint -q "$gvfs" 2>/dev/null; then break; fi
    if command -v fusermount3 >/dev/null 2>&1; then
      fusermount3 -u "$gvfs" 2>/dev/null || true
    elif command -v fusermount >/dev/null 2>&1; then
      fusermount -u "$gvfs" 2>/dev/null || true
    fi
    sleep 0.2
  done
  if mountpoint -q "$gvfs" 2>/dev/null; then
    echo "GTK smoke: GVFS still mounted; leaving disposable runtime for runner cleanup" >&2
    return 0
  fi
  rm -rf -- "$tmp"
}
trap cleanup_tmp EXIT
mkdir -p "$tmp/home" "$tmp/config" "$tmp/runtime"
chmod 700 "$tmp/runtime"

HOME="$tmp/home" \
XDG_CONFIG_HOME="$tmp/config" \
XDG_RUNTIME_DIR="$tmp/runtime" \
xvfb-run -a dbus-run-session -- bash -c '
  set -euo pipefail
  "$NOW_BINARY" > "$1/stdout.log" 2> "$1/stderr.log" &
  pid=$!
  trap "kill $pid 2>/dev/null || true; wait $pid 2>/dev/null || true" EXIT
  for ((i=0;i<25;i++)); do
    if ! kill -0 "$pid" 2>/dev/null; then
      echo "NOW GTK application exited before a window opened" >&2
      tail -40 "$1/stderr.log" >&2 || true
      exit 1
    fi
    if xwininfo -root -tree 2>/dev/null | grep -F "Bruiser" >/dev/null; then
      echo "NOW GTK window appeared under isolated Xvfb display."
      break
    fi
    sleep .2
  done
  # Personal clients show the dashboard immediately, never an onboarding
  # wizard. Without a connected Tailscale host this disposable profile stays
  # disconnected and must not invent a server or credentials.
  for ((i=0;i<15;i++)); do
    if ! kill -0 "$pid" 2>/dev/null; then
      echo "Bruiser exited during first-launch discovery" >&2
      tail -40 "$1/stderr.log" >&2 || true
      exit 1
    fi
    tree="$(xwininfo -root -tree 2>/dev/null)"
    if grep -F "Bruiser Setup:" <<< "$tree" >/dev/null; then
      echo "Unexpected setup wizard on a personal client" >&2
      exit 1
    fi
    sleep .2
  done
  if ! grep -F "Bruiser" <<< "$tree" >/dev/null; then
    echo "Bruiser dashboard unavailable" >&2
    exit 1
  fi
  hints="$(xprop -name "Bruiser" WM_NORMAL_HINTS 2>/dev/null || true)"
  min_width="$(printf "%s\n" "$hints" | sed -nE "s/.*minimum size: ([0-9]+) by [0-9]+.*/\\1/p" | head -1)"
  if [[ -n "$min_width" ]] && (( min_width > 560 )); then
    echo "Dashboard window minimum width is too large for 2x2 power layout" >&2
    exit 1
  fi
  echo "Personal first launch: dashboard visible, no setup wizard."
' bash "$tmp"
