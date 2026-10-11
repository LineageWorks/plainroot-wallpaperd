# plainroot-wallpaperd

## Project role

This repository is the starting project for `plainroot-wallpaperd`, a Wayland
wallpaper and ambient-scene daemon for PlainrootOS and PlainrootDE.

The first implementation stays focused on wallpaperd. The render command API
and Vulkan renderer are provided by the sibling `plainroot-render` and
`plainroot-gfx-vulkan` shared libraries. Wallpaperd owns Wayland surface
management and adapts those surfaces to the backend; configuration, Wayland
integration, and UI remain application-owned. Audio capture and analysis come
from the shared `plainroot-audio` library.

## Current priorities

1. Establish a clean, testable wallpaperd implementation.
2. Use one coordinated daemon process for all outputs.
3. Consume shared PipeWire capture and required Cava DSP support from
   `plainroot-audio`.
4. Keep configuration typed, validated, reloadable, and transaction-safe.
5. Keep rendering, Wayland, audio, configuration, and plugin responsibilities
   separated so remaining subsystems can become shared libraries without
   redesigning the application around them.

## Current implementation state

- The daemon is a single-process Wayland application using layer-shell, the
  shared Vulkan backend, `plainroot-audio`, Lua 5.4, and required Cava DSP
  support.
- Wallpaper surfaces occupy the background layer. Plugin views own their
  layer-shell surfaces and are configured as part of the plugin lifecycle;
  views are not loaded as separate modules.
- PipeWire captures the default sink monitor through WirePlumber's
  `PW_KEY_STREAM_CAPTURE_SINK` and `PW_KEY_STREAM_MONITOR` properties.
- Cava configuration is applied from plugin settings. `sample_count` selects
  analyzer resolution up to 2048 bins, while `bar_count` selects the number of
  rendered bars up to 1024. Cava processing is performed in 4096-frame chunks.
- The visualizer aggregates complete frequency bands into bars, supports
  configurable geometry and colors, restores the amplitude-based gradient, and
  renders on the bottom layer above the wallpaper background.
- Configuration is loaded through `plainroot-config`, with constrained Lua 5.4
  execution and typed values; use `include` for shared Lua configuration.
  Persistent desktop settings belong in the shared settings daemon rather than
  duplicated application files.
- Output add/remove and PipeWire reconnect paths are implemented and emit
  debug diagnostics when enabled. Runtime integration still requires a live
  Wayland compositor and is skipped in headless test environments.

## Installation state

Meson installs the executable, the sound visualizer plugin, examples,
developer documentation, and a generated user systemd unit. The shared
`plainroot-gfx-vulkan` library installs Vulkan SPIR-V shaders and must be
installed before wallpaperd.
The service runs in the foreground under systemd and reads
`%h/.config/plainroot/wallpaperd/config.lua`; it must run inside a graphical
Wayland user session. Shader lookup is compiled against the configured Meson
prefix, with development-tree and current-directory fallbacks retained.

## Runtime architecture

The daemon should own one Wayland connection, one graphics runtime, and one
audio runtime. Each monitor is represented by an output context containing its
layer-shell surface, swapchain, viewport, scale, and presentation state.

Configuration reloads must follow this lifecycle:

```text
watch → parse → validate → resolve assets/plugins → prepare → publish snapshot
      → retire the previous snapshot at a safe frame boundary
```

If parsing, validation, asset loading, or plugin preparation fails, the active
runtime remains unchanged and the error is reported clearly.

## Boundaries to preserve

### Wayland

- Maintain one non-blocking event loop.
- Track output creation, removal, scale, transform, geometry, and refresh.
- Keep layer-shell protocol code isolated from scene and graphics code.
- Use frame callbacks for pacing.
- Handle compositor closure and protocol errors centrally.

### Graphics

- Encapsulate Vulkan resources and deterministic lifetimes.
- Keep swapchain state per output.
- Recreate swapchains safely after resize, scale, or presentation changes.
- Keep Vulkan types out of configuration, scene, audio, and plugin interfaces.
- Keep backend implementation and shaders in `plainroot-gfx-vulkan`; wallpaperd
  supplies surface-provider callbacks and scene resources through its public C
  API.
- Use typed render commands instead of overloaded generic parameter records.

Initial scene primitives should include images, gradients, rectangles, rounded
rectangles, circles, lines, polygons, text, waveforms, and spectrum bars.

### Audio and DSP

`plainroot-audio` owns PipeWire capture, normalized PCM waveform snapshots,
bounded real-time handoff, reconnect behavior, and Cava spectrum analysis.
Wallpaperd configures capture through its public API and does not depend on
Cava's internal capture backend.

The audio path must handle source selection, format negotiation, silence,
underruns, PipeWire reconnects, sample-rate changes, and analyzer reset.

### Configuration

Use `plainroot-config` for constrained Lua 5.4 loading, typed values, includes,
and schema validation. Convert its generic value tree into wallpaperd-owned
runtime models, then publish complete candidates transactionally. Keep
application schemas in wallpaperd. Persistent desktop-wide preferences belong
to the settings daemon.

### Plugins

The plugin ABI must be explicitly versioned and must not expose private host
objects, raw Vulkan handles, Wayland objects, or the Lua runtime. It should
provide metadata, capability flags, lifecycle functions, configuration
validation, structured errors, and a narrow render context.

## Initial repository shape

Keep responsibilities visibly separated even while the code is in one
repository:

```text
app/       daemon lifecycle and command line
config/    Lua loading, schema, typed models, reload
scene/     scene graph, layout, clipping, render commands
graphics/  wallpaperd adapter for the shared Vulkan renderer
wayland/   display, registry, outputs, layer-shell
audio/     wallpaperd adapter for shared capture snapshots
plugins/   ABI, loader, registry, built-ins
tests/     unit, integration, and graphics tests
docs/      user and developer documentation
assets/    development assets and examples
```

The exact filenames may evolve, but subsystem ownership must remain clear.

## Required checks

Meaningful changes must be tested and committed. Before each commit:

- run `git diff --check`;
- run the relevant build and tests;
- inspect the staged diff;
- keep the commit focused on one coherent change;
- record unavailable or failed verification in the handoff.

Preserve unrelated user changes. Do not mix cleanup with features or fixes.

### AI credit

When an AI agent materially contributes to a commit, preserve the human Git
author and add this trailer to the commit message:

```text
AI-Assisted-By: Codex (GPT-5)
```

Use the actual agent name when a different agent performs the work. This is a
general project rule and applies to every AI-assisted commit in this project.

## Definition of the first useful milestone

The first milestone is complete when one daemon process can render a valid
configured scene on one or more Wayland outputs, reload configuration without
losing the previous valid state, capture audio through PipeWire, produce Cava
spectrum data, and recover from output or audio reconnection events.
