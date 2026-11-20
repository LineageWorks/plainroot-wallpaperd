# plainroot-wallpaperd

`plainroot-wallpaperd` is the PlainrootDE wallpaper and ambient-scene daemon.
It manages Wayland outputs and background layer-shell surfaces, renders with
Vulkan, and reads applied wallpaper preferences from Settingsd. During the
migration window it can also run an explicitly selected legacy Lua
configuration and its plugins.

## Required development dependencies

- C++23 compiler
- Meson 1.3 or newer
- Ninja
- `pkg-config` or `pkgconf`
- Wayland client development files (1.22 or newer)
- Vulkan development files (1.2 or newer)
- Wayland protocols (1.31 or newer), `wayland-scanner`, and `glslc`
- The sibling libraries `plainroot-core`, `plainroot-config`,
  `plainroot-audio`, `plainroot-image`, `plainroot-render`,
  `plainroot-gfx-vulkan`, `plainroot-settings-client`,
  `plainroot-audio-visualizer`, and `plainroot-canvas-lua`
- The native dependencies of those libraries: spdlog, Lua 5.4, libpng,
  libjpeg, giflib, libwebp, libjxl, libtiff, librsvg, libavif, libheif,
  OpenJPEG, LibRaw, OpenEXR, HarfBuzz, FriBidi, FreeType, PipeWire, Cava, and
  GLib/GIO

`plainroot-audio` owns the required PipeWire capture and Cava analysis path.
`plainroot-config` and `plainroot-canvas-lua` use Lua 5.4. Image decoding is
provided by `plainroot-image`; its codec dependencies are private to that
library. See the [image library README](../plainroot-image/README.md) for its
supported formats, profile limits, and decoder build requirements. Text
rendering requires HarfBuzz, FriBidi, and FreeType; the Vulkan shader build
uses `glslc`.

## Build

Build and install the sibling libraries first so Meson can find their pkg-config
modules and shared libraries. Run this from the `plainroot-wallpaperd` source
directory; each command names both the sibling source and its build directory:

```sh
for project in \
  plainroot-core \
  plainroot-config \
  plainroot-audio \
  plainroot-image \
  plainroot-render \
  plainroot-audio-visualizer \
  plainroot-canvas-lua \
  plainroot-gfx-vulkan \
  plainroot-settings-client
do
  meson setup "../$project/builddir" "../$project" --prefix=/usr/local
  meson compile -C "../$project/builddir"
  meson install -C "../$project/builddir"
done
```

Then configure wallpaperd with the same prefix if it is not already in the
system pkg-config search path:

```sh
meson setup builddir --pkg-config-path=/usr/local/lib/pkgconfig \
  --prefix=/usr/local
meson compile -C builddir
meson test -C builddir --print-errorlogs
```

Install the daemon, built-in visualizer plugin, migration utility, examples,
and the user systemd units with the configured Meson prefix. Install the
sibling libraries above with that prefix first. `plainroot-gfx-vulkan` owns
shader installation:

```sh
meson install -C builddir
```

The installed plugin is placed under `lib/plainroot-wallpaperd/plugins`, and
shared shaders under `share/plainroot-gfx-vulkan/shaders`. Enable the
config-free service:

```sh
systemctl --user daemon-reload
systemctl --user enable --now plainroot-wallpaperd.service
```

The service stays in the foreground so systemd supervises the real daemon
process. It expects a Wayland session and Settingsd. Unassigned outputs show
opaque black. Use Appearance or `plainroot-ctl wallpaper` to apply an image or
solid color. To exercise the legacy Lua runtime explicitly, pass
`--config PATH` or set `PLAINROOT_WALLPAPERD_CONFIG` in the development
launchers.

The example path above assumes a `/usr` install prefix. For another prefix,
replace `/usr/share` with that prefix's share directory.

The executable provides dependency checking, output discovery, background
layer-shell surfaces, Vulkan presentation, Settingsd wallpaper rendering, and
an explicit legacy Lua/plugin compatibility path. `plainroot-audio` provides
PipeWire capture and Cava spectrum data. The
sound visualizer plugin uses `plainroot-audio-visualizer` to convert analyzer
snapshots into normalized bar levels, then renders the bundled
`plainroot-audio-visualizer/views/bars.lua` canvas view and passes levels to the
view script. The legacy in-process plugin captures the default sink monitor;
its `output` setting selects the display output. The standalone overlay uses
the selected PipeWire source from Settingsd.
Wallpaperd starts PipeWire only when a configured wallpaper or plugin needs
audio. When `plainroot-settingsd` is available, wallpaperd loads the selected
generated theme bundle, validates its semantic
snapshot through `plainroot-ui`, and passes a copied palette through the
optional Canvas theme callback in the plugin host ABI. It follows later theme
and light/dark scheme changes. If a requested light/dark snapshot is absent or
invalid, wallpaperd falls back to the bundle's active snapshot; if no valid
snapshot is available, the plugin keeps a complete dark fallback. Configured
visualizer accent channels override their corresponding semantic theme
channels, while unspecified channels keep following the theme. Contrast
against arbitrary image wallpapers still needs live visual review.

## Standalone visualizer overlay (transition)

The `plainroot-audio-visualizer-overlay` executable and
`plainroot-audio-visualizer.service` are installed as the first standalone
visualizer slice. The overlay reads visualizer preferences and theme changes
from Settingsd, captures the selected PipeWire source locally, and draws on a
transparent, click-through bottom layer. It stays idle while visualizer state
is disabled. It needs a running Settingsd session service.

Enable the user service after installing the updated package:

```sh
systemctl --user daemon-reload
systemctl --user enable --now plainroot-audio-visualizer.service
```

During the transition, the overlay and wallpaperd use an advisory lock in
`$XDG_RUNTIME_DIR` to prevent duplicate visualizer surfaces. If wallpaperd
already loaded `sound-visualizer` from Lua, the overlay waits. Remove that
plugin from the wallpaperd configuration and reload wallpaperd to hand off
ownership. Wallpaperd remains running if the overlay starts, stops, or fails.
The Lua plugin remains available for compatibility until the overlay passes
pointer pass-through, installed user-systemd unit, and legacy lock/config-reload
handoff acceptance. Nested-session checks have covered source and view changes,
enable/disable, process restart, output selection, and output hotplug. A
temporary user-systemd unit also restarted the overlay after a forced process
failure; the generated installed unit itself still needs manager-level
acceptance. The transitional service is not enabled automatically by
installation.

## Migrating a Lua configuration

The standalone `plainroot-wallpaperd-migrate` utility reads the old file with
the constrained config loader and never loads a plugin module or custom Lua
view. Start with a dry run:

```sh
plainroot-wallpaperd-migrate --config ~/.config/plainroot/wallpaperd/config.lua
```

When the report is correct, apply the representable fields:

```sh
plainroot-wallpaperd-migrate --config ~/.config/plainroot/wallpaperd/config.lua --apply
```

Edited Settingsd records are preserved by default. Review the dry run before
using `--replace` to overwrite mapped fields. Unknown plugins, custom views,
unsupported geometry or analyzer settings, and other unmappable values stop an
apply unless `--allow-unmapped` is supplied. The utility leaves the Lua file in
place in every mode. Normal daemon launches are now config-free; keep the old
file until you have reviewed unmapped items. The explicit compatibility
runtime remains until its retirement gate passes.

Relative image paths resolve against the Lua file. Default settings are mapped
to connected outputs and Settingsd's saved default output; explicitly named
output settings are included even if that output is disconnected. An implicit
legacy renderer color is not migrated as a user-selected color.

In config-free mode, wallpaperd reads the per-output image, solid color,
brightness-reactivity, and gain from Settingsd and watches for changes while
running. `none` means opaque black. Missing or undecodable images remain black
without changing the saved choice. If Settingsd is unavailable, existing
assignments remain rendered and unassigned or newly connected outputs stay
black. With an explicit legacy config, path-only compatibility updates
continue to override that output's Lua image.

When a Wayland session is available, output discovery can be inspected with:

```sh
./builddir/plainroot-wallpaperd --list-outputs
```

Layer-shell surface creation can be checked with:

```sh
./builddir/plainroot-wallpaperd --create-surfaces
```

The surfaces are configured on the background layer and extend beneath other
layer-shell surfaces. In config-free mode, an output without an image or solid
color presents opaque black.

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
messages. Without `--config`, wallpaperd uses typed Settingsd state and renders
black for unassigned outputs:

```sh
./builddir/plainroot-wallpaperd --run --debug
```

An explicit `--config config.lua` keeps the old Lua/plugin runtime available
while existing installations migrate. Settingsd wallpaper state is not used
as a Lua fallback in config-free mode.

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
./builddir/plainroot-wallpaperd --run --headless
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

`--run` needs no configuration file. `just run-staged` and `just debug-session`
also start config-free by default. Set `PLAINROOT_WALLPAPERD_CONFIG` or pass
`--config PATH` to use a legacy file explicitly; this compatibility path stays
until the runtime-retirement acceptance gate passes.

The legacy background color can still be configured with a Lua file during
migration:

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
plugin routes rectangle, ellipse, and polyline commands from custom views.
`ctx.theme.dark` follows the active palette when available. Its semantic roles
are `canvas`, `surface`, `surface_variant`, `text_primary`, `text_secondary`,
`accent`, `on_accent`, `focus`, and `danger`.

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

Before startup or reload uses a configuration, every configured plugin must
load, accept its settings, and create all of its views. If reload preparation
fails, wallpaperd attempts to rebuild the previous plugin runtime and renderer.
It exits with an error if that restoration also fails.

The example plugin fixture exercises a real plugin-owned layer-shell surface
and Vulkan target:

```sh
./builddir/plainroot-wallpaperd --render-frame \
  --config config.plugin-test.lua.example --debug
```

The debug output should show the plugin surface being created, configured,
rendered, and destroyed. This example uses the example module produced in
`builddir` and is intended for development validation only.

The plugin render ABI currently supports clear colors, rectangles, ellipses,
polylines, text, and batched Cava spectrum bars. The bars are expanded by the
Vulkan renderer into rounded bars, keeping the plugin-side command list compact.
Text is shaped with HarfBuzz, rasterized through a configured font chain, and
kept in a persistent glyph cache before being emitted as alpha-covered
rectangles backed by a shared GPU glyph atlas. Missing glyphs fall back to the
next configured font. New glyphs are uploaded only when they first appear.
Draw commands retain plugin emission order for predictable layering. A
complete audio visualizer example is available in
`config.sound-visualizer.lua.example`; after building, validate it with:

```sh
./builddir/plainroot-wallpaperd --check-config config.sound-visualizer.lua.example
```

Text command coordinates use output pixel space with a bottom-origin `y`: `x`
is the left edge and `y` is the glyph baseline.

`--check-config` also decodes every configured image, including images for
outputs that are not currently connected. Runtime startup warns about
configured connector names that are not present.

Images are decoded by `plainroot-image`; see its
[README](../plainroot-image/README.md) for supported formats and per-format
limits. System wallpapers are stored under `/usr/share/backgrounds`. Add an
`image` path to the Lua table to center-crop and present it on every output.
Absolute paths can point directly into the system wallpaper directory; relative
paths are resolved from the configuration file:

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
