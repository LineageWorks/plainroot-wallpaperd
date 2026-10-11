# plainroot-wallpaperd

The first project in the PlainrootDE project family. This repository will
develop the wallpaper and ambient-scene daemon and consume shared libraries
extracted for later applications.

## Required development dependencies

- C++23 compiler
- Meson 1.3 or newer
- Ninja
- Wayland client development files
- Vulkan development files
- FreeType development files
- Wayland protocols development files
- `plainroot-render` 0.1.0 or newer
- `plainroot-image` 0.1.0 or newer
- `plainroot-settings-client` 0.1.0 or newer
- `plainroot-audio-visualizer` 0.1.0 or newer
- `plainroot-audio` 0.1.0 or newer

`plainroot-audio` owns the required PipeWire capture and Cava analysis path.

## Build

Build and install the sibling `plainroot-render`, `plainroot-image`,
`plainroot-audio`, and `plainroot-audio-visualizer` projects first so Meson can find
their pkg-config modules and shared libraries:

```sh
meson setup ../plainroot-render/builddir --prefix=/usr/local
meson compile -C ../plainroot-render/builddir
meson install -C ../plainroot-render/builddir
meson setup ../plainroot-image/builddir --prefix=/usr/local
meson compile -C ../plainroot-image/builddir
meson install -C ../plainroot-image/builddir
meson setup ../plainroot-audio/builddir --prefix=/usr/local
meson compile -C ../plainroot-audio/builddir
meson install -C ../plainroot-audio/builddir
meson setup ../plainroot-audio-visualizer/builddir --prefix=/usr/local
meson compile -C ../plainroot-audio-visualizer/builddir
meson install -C ../plainroot-audio-visualizer/builddir
meson setup ../plainroot-settings-client/builddir --prefix=/usr/local
meson compile -C ../plainroot-settings-client/builddir
meson install -C ../plainroot-settings-client/builddir
```

Then configure wallpaperd with the same prefix if it is not already in the
system pkg-config search path:

```sh
meson setup builddir --pkg-config-path=/usr/local/lib/pkgconfig \
  --prefix=/usr/local
meson compile -C builddir
meson test -C builddir --print-errorlogs
```

Install the daemon, built-in visualizer plugin, examples, and the user systemd
unit with the configured Meson prefix. Install `plainroot-render`,
`plainroot-image`, `plainroot-audio`, `plainroot-audio-visualizer`,
`plainroot-settings-client`, and `plainroot-gfx-vulkan` with that prefix first; the
shared Vulkan library owns shader installation:

```sh
meson install -C builddir
```

The installed plugin is placed under `lib/plainroot-wallpaperd/plugins`, and
shared shaders under `share/plainroot-gfx-vulkan/shaders`. Copy an example into the
user configuration directory before enabling the service:

```sh
install -Dm644 /usr/share/plainroot-wallpaperd/examples/config.lua.example \
  ~/.config/plainroot/wallpaperd/config.lua
systemctl --user daemon-reload
systemctl --user enable --now plainroot-wallpaperd.service
```

The service stays in the foreground so systemd supervises the real daemon
process. It expects a Wayland user session and reads
`~/.config/plainroot/wallpaperd/config.lua`.

The example path above assumes a `/usr` install prefix. For another prefix,
replace `/usr/share` with that prefix's share directory.

The executable provides dependency checking, output discovery, background
layer-shell surfaces, Vulkan presentation, Lua configuration, and plugin-owned
views. `plainroot-audio` provides PipeWire capture and Cava spectrum data. The
sound visualizer plugin uses `plainroot-audio-visualizer` to convert analyzer
snapshots into normalized bar levels, then renders the bundled
`plainroot-audio-visualizer/views/bars.lua` canvas view. It owns source selection
and passes the levels and theme colors to the view script.

When `plainroot-settingsd` is available, wallpaperd reads per-output wallpaper
assignments by stable Wayland output name and watches for changes while
running. A settingsd assignment overrides that output's Lua image; clearing
the assignment returns it to the Lua per-output/default configuration. If the
settings service is unavailable, wallpaperd runs from Lua configuration
alone.

When a Wayland session is available, output discovery can be inspected with:

```sh
./builddir/plainroot-wallpaperd --list-outputs
```

Layer-shell surface creation can be checked with:

```sh
./builddir/plainroot-wallpaperd --create-surfaces
```

The surfaces are configured on the background layer and extend beneath other
layer-shell surfaces. Without an image they present a solid dark color.

Vulkan presentation can be tested with one frame:

```sh
./builddir/plainroot-wallpaperd --render-frame
```

Use `--run` to keep the wallpaper surfaces alive until the process is
interrupted. The daemon waits for Wayland events and reconciles only affected
surfaces and Vulkan swapchains when outputs are added, removed, resized, or
scaled.

Test the PipeWire and Cava audio path independently of Wayland rendering:

```sh
./builddir/plainroot-wallpaperd --audio-test --debug
```

The diagnostic reports stream state, snapshot sequence, capture timestamp,
waveform peak, spectrum peak, silence, and underrun state. Press Ctrl-C to
stop it.

Pass `--debug` to show output lifecycle, image loading, and Vulkan rebuild
messages:

```sh
./builddir/plainroot-wallpaperd --run --debug --config config.lua
```

Set `PLAINROOT_WALLPAPERD_INSTANCE_ID` to give a development instance its own
PID, status, and log files under `XDG_RUNTIME_DIR`. Use the same value with
`--status`, `--reload`, and `--stop`. This lets a debug compositor run its own
wallpaperd without conflicting with the regular session instance.

Use `--headless` to detach `--run` from the terminal. Logs are written to
`$XDG_RUNTIME_DIR/plainroot-wallpaperd.log` when that directory is available.
When `PLAINROOT_WALLPAPERD_INSTANCE_ID` is set, the log, PID, and status files
include that instance identifier (for example,
`plainroot-wallpaperd.plainroot-debug.log`).
Without `--headless`, `--run` remains attached to the terminal and debug
messages are printed to standard error.

```sh
./builddir/plainroot-wallpaperd --run --headless --config config.lua
```

While running with a configuration file, send `SIGHUP` to reload the Lua
configuration, plugins, and assets without restarting the daemon:

```sh
kill -HUP $(pidof plainroot-wallpaperd)
```

The same reload can be requested through the runtime PID file:

```sh
./builddir/plainroot-wallpaperd --reload
```

The PID file also supports simple service-management commands:

```sh
./builddir/plainroot-wallpaperd --status
./builddir/plainroot-wallpaperd --stop
```

`--status` reports the running process ID, its active configuration
path, and the plugin IDs loaded by that process. It returns `0` when
running and `3` when stopped. During startup, the configuration and
plugin fields are marked unavailable until initialization completes.
`--stop` is idempotent and waits for graceful termination.

`--run` requires an explicit `--config PATH`. This keeps the
configuration being inspected clear when multiple configuration files are
available. The workspace `just run-staged` launcher supplies
`.stage/etc/plainroot/wallpaperd-config.lua` when it launches `--run` without a
config argument; an explicit `--config` always takes precedence.

The background color can be configured with a Lua file:

```sh
./builddir/plainroot-wallpaperd --check-config config.lua
./builddir/plainroot-wallpaperd --run --config config.lua
```

See [config.lua.example](config.lua.example) for the initial schema and
[config.sound-visualizer.lua.example](config.sound-visualizer.lua.example) for
the PipeWire/Cava visualizer path. The visualizer example is also the
reference for `sample_count`, `bar_count`, and spectrum tuning.

Set the visualizer's `view` setting to a built-in Lua view name such as
`"bars"`, `"wave"`, `"wave_line"`, or `"spectrum_waves"`. A `.lua` suffix is
optional. Set it to an absolute path to load a user-owned Lua view. For example,
copy `/usr/share/plainroot-audio-visualizer/views/spectrum_waves.lua` into your
configuration directory and set `view` to that file's absolute path. Views
receive `ctx.data.bars`, `ctx.data.waveform`, `ctx.data.gap`, and
`ctx.data.corner_radius`; `bar_count` selects up to 1024 spectrum bars. The
plugin routes solid rectangle and ellipse commands from custom views.

Plugin modules can be listed with absolute paths or paths relative to the Lua
configuration file. Each entry may include namespaced scalar settings:

```lua
return {
  plugins = {
    {
      path = "plugins/example.so",
      settings = { mode = "ambient", gain = 1.0 },
    },
  },
}
```

Every configured plugin, its configuration callback, and all of its views must
complete successfully before a configuration is published. A failed startup
or reload keeps the previous active configuration and plugin runtime.

The example plugin fixture exercises a real plugin-owned layer-shell surface
and Vulkan target:

```sh
./builddir/plainroot-wallpaperd --render-frame \
  --config config.plugin-test.lua.example --debug
```

The debug output should show the plugin surface being created, configured,
rendered, and destroyed. This example uses the example module produced in
`builddir` and is intended for development validation only.

The plugin render ABI currently supports solid colors, rectangles, ellipses, text, and
batched Cava spectrum bars. The bars are expanded by the Vulkan renderer into
rounded bars, keeping the plugin-side command list compact.
Text is shaped with HarfBuzz, rasterized through a configured font chain, and
kept in a persistent glyph cache before being emitted as alpha-covered
rectangles backed by a shared GPU glyph atlas. Missing glyphs fall back to the
next configured font. New glyphs are uploaded only when they first appear.
Rectangle and text commands retain plugin emission order for predictable
layering. A complete audio visualizer example is available in
`config.sound-visualizer.lua.example`; after building, validate it with:

```sh
./builddir/plainroot-wallpaperd --check-config config.sound-visualizer.lua.example
```

Text command coordinates use output pixel space with a bottom-origin `y`: `x`
is the left edge and `y` is the bottom of the line box.

`--check-config` also decodes every configured image, including images for
outputs that are not currently connected. Runtime startup warns about
configured connector names that are not present.

PNG and JPEG images are supported. System wallpapers are stored under
`/usr/share/backgrounds`. Add an `image` path to the Lua table to center-crop
and present it on every output. Absolute paths can point directly into the
system wallpaper directory; relative paths are resolved from the configuration
file:

Use `image = false` on an output to disable an inherited image and render its
solid background instead.

Backgrounds can react to the Cava spectrum by enabling `audio_reactive`;
`audio_gain` controls the brightness response from 0 to 10. The current effect
brightens both solid-color and image wallpapers:

```lua
return {
default = {
  image = "/usr/share/backgrounds/wallpaper.png",
  background = { r = 0.025, g = 0.035, b = 0.060, a = 1.0 },
  audio_reactive = true,
  audio_gain = 1.0,
},
outputs = {
  ["eDP-1"] = { image = "/usr/share/backgrounds/laptop.png" },
  ["HDMI-A-1"] = { image = "/usr/share/backgrounds/external.png" },
},
}
```

The optional root-level `fonts` array selects the primary font and fallback
fonts for plugin text. Relative paths are resolved from the configuration
file. If it is omitted, the daemon searches common DejaVu Sans, Sans Mono, and
Serif locations.

Output names are the compositor-provided connector names. Unconfigured
outputs inherit `default`; geometry, scale, and transform remain controlled by
Wayland.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU General Public License, version 3 or any later version. See [LICENSE](LICENSE).
