#!/bin/sh
set -eu

daemon=$1
visualizer_plugin=$2
bars_view=$3

# These checks require a live compositor and PipeWire session. Meson treats
# exit 77 as skipped when run outside a desktop session.
if [ -z "${WAYLAND_DISPLAY:-}" ]; then
  exit 77
fi

scratch=$(mktemp -d "${TMPDIR:-/tmp}/plainroot-wallpaperd-runtime.XXXXXX")
trap 'rm -rf "$scratch"' EXIT
wayland_error=$scratch/wayland-error

if ! outputs=$($daemon --list-outputs 2>"$wayland_error"); then
  if grep -q 'unable to connect to the Wayland display' "$wayland_error"; then
    exit 77
  fi
  cat "$wayland_error" >&2
  exit 1
fi
printf '%s\n' "$outputs" | grep -q '^[0-9][0-9]*: '

log=$scratch/audio.log
set +e
timeout 3s "$daemon" --audio-test --debug >"$log" 2>&1
status=$?
set -e

# timeout is expected; startup and capture initialization are the assertions.
if [ "$status" -ne 124 ] && [ "$status" -ne 0 ]; then
  if grep -Eq 'unable to connect to PipeWire|unable to connect PipeWire capture stream' "$log"; then
    exit 77
  fi
  cat "$log" >&2
  exit "$status"
fi
grep -q 'audio test running' "$log"
grep -q 'PipeWire capture' "$log"

# Exercise the live reload boundary with an absolute-path Canvas view. An
# invalid replacement must leave the current renderer and plugin instance
# alive, and a subsequent valid replacement must still reload successfully.
reload_dir=$scratch/reload
mkdir "$reload_dir"
reload_log=$reload_dir/wallpaperd.log
reload_config=$reload_dir/config.lua
reload_view=$reload_dir/view.lua
PLAINROOT_WALLPAPERD_INSTANCE_ID=runtime-integration-canvas-reload-$$
export PLAINROOT_WALLPAPERD_INSTANCE_ID

lua_quote() {
  printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g'
}

plugin_lua=$(lua_quote "$visualizer_plugin")
view_lua=$(lua_quote "$reload_view")
cp "$bars_view" "$reload_view"
cat >"$reload_config" <<EOF
return {
  default = { image = false, audio_reactive = false },
  plugins = {
    { path = "$plugin_lua", settings = { view = "$view_lua" } },
  },
}
EOF

reload_pid=
cleanup_reload_test() {
  if [ -n "$reload_pid" ]; then
    "$daemon" --stop >/dev/null 2>&1 || kill -TERM "$reload_pid" 2>/dev/null || true
    wait "$reload_pid" 2>/dev/null || true
    reload_pid=
  fi
}
trap 'cleanup_reload_test; rm -rf "$scratch"' EXIT

"$daemon" --run --debug --config "$reload_config" >"$reload_log" 2>&1 &
reload_pid=$!
attempt=0
while ! "$daemon" --status >/dev/null 2>&1; do
  if ! kill -0 "$reload_pid" 2>/dev/null; then
    cat "$reload_log" >&2
    exit 1
  fi
  attempt=$((attempt + 1))
  if [ "$attempt" -ge 100 ]; then
    cat "$reload_log" >&2
    exit 1
  fi
  sleep 0.1
done

attempt=0
while ! grep -q 'plugin render:' "$reload_log"; do
  if ! kill -0 "$reload_pid" 2>/dev/null; then
    cat "$reload_log" >&2
    exit 1
  fi
  attempt=$((attempt + 1))
  if [ "$attempt" -ge 100 ]; then
    cat "$reload_log" >&2
    exit 1
  fi
  sleep 0.1
done
render_count_before=$(grep -c 'plugin render:' "$reload_log" || true)

cat >"$reload_view" <<'EOF'
this is not a valid Canvas Lua view
EOF
"$daemon" --reload >/dev/null
attempt=0
while ! grep -q 'configuration reload failed: plugin' "$reload_log"; do
  if ! kill -0 "$reload_pid" 2>/dev/null; then
    cat "$reload_log" >&2
    exit 1
  fi
  attempt=$((attempt + 1))
  if [ "$attempt" -ge 100 ]; then
    cat "$reload_log" >&2
    exit 1
  fi
  sleep 0.1
done

if grep -q 'unable to restore the active runtime' "$reload_log"; then
  cat "$reload_log" >&2
  exit 1
fi
"$daemon" --status >/dev/null
attempt=0
while [ "$(grep -c 'plugin render:' "$reload_log" || true)" -le "$render_count_before" ]; do
  if ! kill -0 "$reload_pid" 2>/dev/null; then
    cat "$reload_log" >&2
    exit 1
  fi
  attempt=$((attempt + 1))
  if [ "$attempt" -ge 100 ]; then
    cat "$reload_log" >&2
    exit 1
  fi
  sleep 0.1
done

cp "$bars_view" "$reload_view"
"$daemon" --reload >/dev/null
attempt=0
while ! grep -q 'configuration reload complete' "$reload_log"; do
  if ! kill -0 "$reload_pid" 2>/dev/null; then
    cat "$reload_log" >&2
    exit 1
  fi
  attempt=$((attempt + 1))
  if [ "$attempt" -ge 100 ]; then
    cat "$reload_log" >&2
    exit 1
  fi
  sleep 0.1
done
"$daemon" --status >/dev/null
cleanup_reload_test
reload_pid=
