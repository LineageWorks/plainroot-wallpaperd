#!/bin/sh
set -eu

daemon=$1

# These checks require a live compositor and PipeWire session. Meson treats
# exit 77 as skipped when run outside a desktop session.
if [ -z "${WAYLAND_DISPLAY:-}" ]; then
  exit 77
fi

if ! outputs=$($daemon --list-outputs 2>/tmp/plainroot-runtime-wayland-error); then
  if grep -q 'unable to connect to the Wayland display' /tmp/plainroot-runtime-wayland-error; then
    rm -f /tmp/plainroot-runtime-wayland-error
    exit 77
  fi
  cat /tmp/plainroot-runtime-wayland-error >&2
  rm -f /tmp/plainroot-runtime-wayland-error
  exit 1
fi
rm -f /tmp/plainroot-runtime-wayland-error
printf '%s\n' "$outputs" | grep -q 'output-\|eDP-\|HDMI-\|DP-'

log=$(mktemp)
trap 'rm -f "$log"' EXIT
set +e
timeout 3s "$daemon" --audio-test --debug >"$log" 2>&1
status=$?
set -e

# timeout is expected; startup and capture initialization are the assertions.
if [ "$status" -ne 124 ] && [ "$status" -ne 0 ]; then
  cat "$log" >&2
  exit "$status"
fi
grep -q 'audio test running' "$log"
grep -q 'PipeWire capture' "$log"
