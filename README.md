# plainroot-wallpaperd

`plainroot-wallpaperd` presents the applied wallpaper on each Wayland output.
It owns background layer surfaces and Vulkan presentation. It has no Lua
configuration or plugin loader. Settingsd owns applied wallpaper assignments;
unassigned outputs and outputs whose image cannot be loaded display opaque
black. Wallpaper brightness reactivity remains a typed wallpaper preference;
wallpaperd captures audio only while a connected output requests that effect.

The audio visualizer runs separately as `plainroot-audio-visualizer-overlay`.
It is supervised by its own user systemd unit, reads visualizer preferences
from Settingsd, captures its selected PipeWire source, and renders the bundled
Canvas view. Its lifecycle and capture failures do not stop wallpaperd.
The overlay executable is still built in this repository and uses the
legacy C plugin interface internally.

## Build and install

Build the workspace with the top-level PlainrootDE build scripts, or configure
this project after its sibling libraries are available through pkg-config.
Wallpaperd uses `plainroot-core`, `plainroot-image`, `plainroot-render`,
`plainroot-gfx-vulkan`, `plainroot-settings-client`, `plainroot-wayland`, and
`plainroot-audio` for the typed wallpaper brightness-reactivity effect.
The migration utility additionally uses `plainroot-config`; the separate
visualizer overlay uses `plainroot-audio`, `plainroot-audio-visualizer`,
`plainroot-canvas-lua`, and `plainroot-ui`.

```sh
meson setup builddir --prefix=/usr/local
meson compile -C builddir
meson test -C builddir --print-errorlogs
meson install -C builddir
```

Installation provides the wallpaper daemon, the visualizer overlay, the
one-shot migration utility, and separate user systemd units. Install the
workspace libraries and shared shaders with the same prefix first. Enable the
services independently:

```sh
systemctl --user daemon-reload
systemctl --user enable --now plainroot-wallpaperd.service
systemctl --user enable --now plainroot-audio-visualizer.service
```

The wallpaper unit runs in the foreground under systemd. It retries its
Settingsd connection after outages and keeps the last valid frame for existing
outputs. New or unassigned outputs start black until an assignment is
available.

## Applied wallpaper state

Appearance and `plainroot-ctl` write wallpaper assignments through typed
Settings Client APIs. Wallpaperd follows per-output image and solid-color
updates without a restart. `none` means opaque black. Missing or undecodable
images also render black while leaving the stored assignment intact.

Appearance and `plainroot-ctl` manage wallpaper brightness reactivity through
the per-output wallpaper state; wallpaperd captures audio only while a
connected output requests that effect. Separately, Settingsd stores the visualizer's
selected source, output, view, gain, and enabled state. Use
`plainroot-ctl visualizer` to manage those preferences. PipeWire frames and
visualization data remain local to the overlay process. The overlay's surface
is transparent and passes pointer input through to applications underneath.

## Runtime commands

```sh
./builddir/plainroot-wallpaperd --run --debug
./builddir/plainroot-wallpaperd --render-frame
./builddir/plainroot-wallpaperd --list-outputs
./builddir/plainroot-wallpaperd --create-surfaces
./builddir/plainroot-wallpaperd --audio-test --debug
./builddir/plainroot-wallpaperd --status
./builddir/plainroot-wallpaperd --stop
```

`--headless` detaches `--run` and writes logs below `XDG_RUNTIME_DIR`.
`PLAINROOT_WALLPAPERD_INSTANCE_ID` gives a development process independent PID
and log paths, which is useful inside a nested debug session.

`--config`, `--check-config`, and `--reload` are retired. The daemon no longer
reads Lua. `--audio-test` remains available as an explicit PipeWire diagnostic.
To inspect an older file, use the one-shot migrator; normal runs do not fall
back to that file.

## Safe Lua migration

`plainroot-wallpaperd-migrate` reads the old schema using the constrained
configuration loader. It never executes plugin modules or custom Lua views
and never deletes or edits the source file. Start with a dry run:

```sh
plainroot-wallpaperd-migrate --config ~/.config/plainroot/wallpaperd/config.lua
```

Review the report, then apply only mapped fields:

```sh
plainroot-wallpaperd-migrate --config ~/.config/plainroot/wallpaperd/config.lua --apply
```

Existing Settingsd records are preserved unless `--replace` is specified.
Unknown plugins, custom views, unsupported geometry, and other unmapped fields
are listed; applying mapped values despite them requires `--allow-unmapped`.
The migrator preflights revisions and unmapped data before writing and attempts
revision-checked rollback if a later write fails. Keep the source file until
the dry-run report and resulting Appearance settings have been reviewed.

## Tests

```sh
meson compile -C builddir
meson test -C builddir --print-errorlogs
```

Deterministic tests cover typed state mapping, migration parsing and rollback,
dry-run fixtures, visualizer plugin internals, Canvas theme resolution, and the
retired CLI surface. The live `runtime integration` test is opt-in to avoid creating a
wallpaper surface on the desktop running the build. It also runs the audio
capture diagnostic when PipeWire is available and skips that diagnostic when
it is not. Run the test only from an
isolated nested session with its private Settingsd:

```sh
PLAINROOT_RUN_LIVE_TESTS=1 meson test -C builddir --print-errorlogs \
  --no-rebuild
```

The runtime test checks output discovery, config-free startup, PID status, and
graceful stop. Use `scripts/debug-session.sh` to inspect output hotplug and
Settingsd recovery without changing the host desktop wallpaper.
