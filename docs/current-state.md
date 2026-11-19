# Current project state

This document records the current implementation boundary and decisions that
should survive the rewrite. It is a project state note, not a historical log.

## Working daemon

`plainroot-wallpaperd` is a single-process Wayland daemon. It owns one Wayland
connection, discovers outputs, creates background layer-shell wallpaper
surfaces, and presents scenes through Vulkan. Plugin views are part of their
plugin's lifecycle and may own separate layer-shell surfaces; a view is not a
second module loaded after the plugin.

The daemon currently supports:

- Constrained Lua 5.4 loading and typed configuration values through
  `plainroot-config`; wallpaperd validates and applies configuration
  candidates.
- Per-output images or solid-color backgrounds.
- Output add/remove reconciliation and compositor-driven lifecycle changes.
- Plugin-owned views, with rectangle, ellipse, polyline, text, and batched
  spectrum-bar render commands available through the current plugin ABI.
- A built-in sound visualizer using batched spectrum bars.
- PipeWire capture from the default sink monitor through WirePlumber.
- Required Cava DSP integration.
- `--run`, `--headless`, `--reload`, `--stop`, `--status`, and `--debug`.
- Optional `PLAINROOT_WALLPAPERD_INSTANCE_ID` namespacing for isolated runtime
  PID and log files.

## Audio and visualizer decisions

`plainroot-audio` owns PipeWire capture and Cava analysis; wallpaperd configures
and reads its versioned C API. The daemon does not use Cava's capture backend.
The current high-resolution analyzer setup is 2048 samples/bins with 4096-frame
processing chunks. Lua views receive the current normalized PCM waveform and
spectrum levels. They can request up to 1024 rendered bars; the plugin's
`bar_count` setting caps that request.

The `plainroot-audio-visualizer` library aggregates complete frequency bands
into normalized bar levels. The wallpaperd plugin owns its view geometry, color,
and rendering, and requests a host-managed layer-shell surface for drawing the
shared levels above wallpaperd's background layer. The audio host captures the
default sink monitor only when a configured wallpaper or plugin needs audio;
the visualizer's `output` setting selects its display output. Its negative
exclusive zone keeps the surface aligned with output-pixel coordinates even
when another layer surface reserves screen space. Analyzer settings are passed
to `plainroot-audio` from the `sound-visualizer` plugin settings. When Settingsd
is available, wallpaperd reads the selected generated theme bundle and
validates it with `plainroot-ui`. The plugin host
passes a copied semantic palette to Canvas views and follows active-theme and
color-scheme changes. If a requested light/dark snapshot is absent or invalid,
wallpaperd tries the bundle's active snapshot. If no valid snapshot is
available, the plugin uses its complete dark fallback palette. Configured
visualizer accent channels override only their matching semantic theme
channels; unspecified channels remain theme-aware. Contrast against arbitrary
wallpaper images remains subject to live visual review.

The transition also builds `plainroot-audio-visualizer-overlay` and installs a
separate user service. It reads the typed visualizer state, theme, color scheme,
and default output from Settingsd, then captures the selected PipeWire source
inside the overlay process. Its full-screen transparent surface has an empty
input region so pointer input passes through. The wallpaperd plugin and overlay
share an advisory runtime lock: wallpaperd's legacy visualizer becomes dormant
when the overlay owns it, and the overlay waits while wallpaperd still owns it.
Wallpaperd releases the lock after a successful configuration reload removes
the legacy visualizer. The overlay still reuses the built-in plugin and Lua
view templates, so this is not the final Lua/plugin-runtime retirement. The
service is installed but is not automatically enabled, and its runtime
acceptance checks remain outstanding.

## Configuration and installation

Repository examples are:

- `config.lua.example`: minimal valid solid-color configuration.
- `config.plugin-test.lua.example`: development ABI fixture.
- `config.sound-visualizer.lua.example`: installed visualizer and audio setup.

Installed examples and documentation are placed below the configured Meson
prefix. The generated user systemd unit runs the daemon in the foreground and
reads:

```text
%h/.config/plainroot/wallpaperd/config.lua
```

Shared desktop settings belong in the settings daemon. Wallpaperd uses
`plainroot-config` for constrained Lua loading and typed values; `include(path)`
shares application configuration deliberately.

## Test coverage and runtime checks

Meson defines deterministic tests for configuration parsing, audio-reactive
scenes, plugin loading, Canvas theme resolution and palette propagation,
example-configuration validation, and the shared-library dependency check. Its
runtime integration test needs a live Wayland and PipeWire
session; see
`docs/runtime-testing.md`. Output hotplug, PipeWire reconnect, installed shader
lookup, and systemd behavior still require manual checks in the target desktop
session. This note describes available coverage; test results depend on the
build and session being checked.

## Render library boundary

The platform-independent render command model, command-list ownership, and
validation live in `plainroot-render`. The separate `plainroot-gfx-vulkan`
library owns Vulkan resources, shaders, swapchains, text rendering, and frame
scheduling. Its public C API accepts host-provided surface callbacks and does
not depend on wallpaperd or Wayland headers. Wallpaperd keeps Wayland output
and layer-shell surface management and adapts those surfaces into the shared
renderer. Audio capture and DSP, image decoding, visualization transforms, and
Lua configuration loading already use shared libraries.
