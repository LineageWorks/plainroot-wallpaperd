# Current project state

This document records the current implementation boundary and decisions that
should survive the rewrite. It is a project state note, not a historical log.

## Working daemon

`lattice-wallpaperd` is a single-process Wayland daemon. It owns one Wayland
connection, discovers outputs, creates background layer-shell wallpaper
surfaces, and presents scenes through Vulkan. Plugin views are part of their
plugin's lifecycle and may own separate layer-shell surfaces; a view is not a
second module loaded after the plugin.

The daemon currently supports:

- Lua 5.4 configuration with validation and transactional reloads.
- Per-output images or solid-color backgrounds.
- Output add/remove reconciliation and compositor-driven lifecycle changes.
- Plugin-owned text and rectangle views.
- A built-in sound visualizer using batched spectrum bars.
- PipeWire capture from the default sink monitor through WirePlumber.
- Required Cava DSP integration.
- `--run`, `--headless`, `--reload`, `--stop`, `--status`, and `--debug`.

## Audio and visualizer decisions

PipeWire is the capture transport and Cava is the analyzer. The daemon does
not use Cava's capture backend. The current high-resolution analyzer setup is
2048 samples/bins with 4096-frame processing chunks. `bar_count` controls the
rendered bars independently and is limited by the host to 512.

The visualizer aggregates complete frequency bands, applies configured bar
geometry and gradient, and renders on the background layer by default. Its
plugin settings live in plugin configuration while analyzer settings are
passed to the host's Cava path.

## Configuration and installation

Repository examples are:

- `config.lua.example`: minimal valid solid-color configuration.
- `config.plugin-test.lua.example`: development ABI fixture.
- `config.sound-visualizer.lua.example`: installed visualizer and audio setup.

Installed examples and documentation are placed below the configured Meson
prefix. The generated user systemd unit runs the daemon in the foreground and
reads:

```text
%h/.config/lattice-wallpaperd/config.lua
```

Shared desktop settings may later move into a common settings daemon. Until
that extraction exists, Lua remains the application-facing configuration
boundary and `dofile` may be used to share visualizer settings deliberately.

## Verification status

The deterministic test suite passes in the build tree. Runtime integration is
skipped when no live Wayland/PipeWire session is available. Output hotplug,
PipeWire reconnect, installed shader lookup, and systemd behavior require
manual checks in the target desktop session; see `docs/runtime-testing.md`.

## Render library boundary

The platform-independent render command model, command-list ownership, and
validation now live in the sibling `lattice-render` shared library. Wallpaperd
uses that command API directly from its scene, plugin, text, and Vulkan code.
The library's versioned C API exposes no Vulkan or Wayland types. The Vulkan
backend remains application-owned because it still depends on wallpaperd's
Wayland surfaces, image assets, and configuration. Future extraction
candidates include audio capture and DSP, configuration loading/validation,
and Wayland output handling, each with a similarly narrow public boundary.
