#!/bin/sh
set -eu

daemon=$1
export PLAINROOT_WALLPAPERD_INSTANCE_ID="runtime-integration-$$"

rejection_log="${TMPDIR:-/tmp}/wallpaperd-config-rejection-$$.log"
if "$daemon" --run --config /tmp/retired-wallpaperd-config.lua \
    >"$rejection_log" 2>&1; then
  rm -f "$rejection_log"
  echo "wallpaperd unexpectedly accepted --config" >&2
  exit 1
fi
grep -q 'has been retired' "$rejection_log"
rm -f "$rejection_log"
if "$daemon" --reload >/dev/null 2>&1; then
  echo "wallpaperd unexpectedly accepted --reload" >&2
  exit 1
fi

# Live checks create wallpaper surfaces. Keep them opt-in so a routine test
# run never draws on the desktop that launched the build.
if [ "${PLAINROOT_RUN_LIVE_TESTS:-0}" != 1 ]; then exit 77; fi
if [ -z "${WAYLAND_DISPLAY:-}" ]; then exit 77; fi
scratch=$(mktemp -d "${TMPDIR:-/tmp}/plainroot-wallpaperd-runtime.XXXXXX")
pid=
cleanup() {
  if [ -n "$pid" ]; then
    "$daemon" --stop >/dev/null 2>&1 || kill -TERM "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
  fi
  rm -rf "$scratch"
}
trap cleanup EXIT HUP INT TERM

if ! outputs=$("$daemon" --list-outputs 2>"$scratch/wayland-error"); then
  if grep -q 'unable to connect to the Wayland display' "$scratch/wayland-error"; then
    exit 77
  fi
  cat "$scratch/wayland-error" >&2
  exit 1
fi
printf '%s\n' "$outputs" | grep -q '^[0-9][0-9]*: '

# Exercise the retained PipeWire diagnostic when the nested session has an
# audio server. Missing PipeWire skips only this optional diagnostic.
audio_log=$scratch/audio.log
set +e
timeout 3s "$daemon" --audio-test --debug >"$audio_log" 2>&1
audio_status=$?
set -e
if [ "$audio_status" -ne 124 ] && [ "$audio_status" -ne 0 ]; then
  if ! grep -Eq 'unable to connect to PipeWire|unable to connect PipeWire capture stream' "$audio_log"; then
    cat "$audio_log" >&2
    exit "$audio_status"
  fi
  echo "runtime integration: PipeWire diagnostic skipped (server unavailable)"
else
  grep -q 'audio test running' "$audio_log"
  grep -q 'PipeWire capture' "$audio_log"
fi

"$daemon" --run --debug >"$scratch/wallpaperd.log" 2>&1 &
pid=$!
attempt=0
while ! "$daemon" --status >"$scratch/status" 2>&1; do
  if ! kill -0 "$pid" 2>/dev/null; then
    cat "$scratch/wallpaperd.log" >&2
    exit 1
  fi
  attempt=$((attempt + 1))
  if [ "$attempt" -ge 100 ]; then
    cat "$scratch/wallpaperd.log" >&2
    exit 1
  fi
  sleep 0.1
done
grep -q 'plainroot-wallpaperd is running (pid ' "$scratch/status"
"$daemon" --stop >/dev/null
wait "$pid"
pid=
if "$daemon" --status >/dev/null 2>&1; then
  echo "wallpaperd remained running after --stop" >&2
  exit 1
fi
