# plainroot-wallpaperd

## Project role

This repository contains `plainroot-wallpaperd`, the Wayland wallpaper and
ambient-scene daemon for PlainrootOS and PlainrootDE. It is a consumer of the
shared platform libraries, not the home for general-purpose UI or rendering
foundations.

`plainroot-render` defines render commands and `plainroot-gfx-vulkan` owns the
Vulkan backend. `plainroot-config` loads and validates configuration;
`plainroot-audio` owns PipeWire capture and Cava analysis; `plainroot-image`
decodes images; and `plainroot-audio-visualizer` transforms analyzer snapshots.
Wallpaperd owns its daemon lifecycle, Wayland output and layer-shell surface
management, configuration-to-runtime mapping, scene behavior, and plugin host.
Interactive application UI belongs in `plainroot-ui` and `plainroot-toolkit`.

## Current priorities

1. Preserve reliable one-process management of all Wayland outputs.
2. Keep wallpaperd adapters thin and use the shared libraries for rendering,
   configuration, image decoding, audio capture, and visualization.
3. Validate configuration and assets before replacing active runtime state.
   Reload restoration is best-effort because Wayland FIFO presentation limits
   how old and replacement renderers can overlap.
4. Keep daemon-specific scenes, output management, and plugin hosting in this
   repository; put reusable UI and platform behavior in their owning projects.
5. Maintain focused runtime and library boundaries with tests appropriate to
   the headless or live-session requirements.

## Current implementation state

- The daemon is a single-process Wayland application using layer-shell, the
  shared Vulkan backend, `plainroot-audio`, constrained Lua configuration via
  `plainroot-config`, and required Cava DSP support.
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
- Image decoding, platform-neutral render commands, Vulkan rendering, and audio
  visualization are supplied by their corresponding shared libraries.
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

The daemon owns one Wayland connection, one graphics runtime, and one audio
runtime. Each monitor is represented by an output context containing its
layer-shell surface, swapchain, viewport, scale, and presentation state.

Configuration reload follows this lifecycle:

```text
watch/request → parse → validate → resolve assets → retire active runtime
              → prepare replacement plugins and renderer → publish replacement
```

Wayland FIFO presentation permits only one active FIFO per surface, so the old
and replacement renderers cannot be held live concurrently on the same
surfaces. If replacement preparation fails after retirement, wallpaperd tries
to recreate the prior plugin and renderer runtime. The previous runtime remains
available only if that restoration succeeds; if restoration also fails, the
daemon exits with both errors. Report parse and asset errors before retiring
the active renderer whenever possible.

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
runtime models. Validate configuration and referenced assets before renderer
retirement; after retirement, replacement and restoration follow the FIFO
constraint described above. Keep application schemas in wallpaperd. Persistent
desktop-wide preferences belong to the settings daemon.

### Plugins

The internal C-compatible plugin ABI v1 is declared in
`src/plugins/plugin_api.h` and is not installed as a third-party extension
contract. It exposes plugin and view descriptors, lifecycle callbacks,
string-keyed settings, audio snapshots, opaque surface handles, output queries,
logging, and typed render commands. Do not expose private host objects, raw
Vulkan handles, Wayland objects, or the Lua runtime. Plugin code validates its
own settings; schema introspection and structured error records are not part of
ABI v1. Update `docs/plugin-abi.md` when changing this boundary.

## Repository structure

Keep daemon-specific responsibilities visibly separated:

```text
src/main.cpp                         daemon lifecycle and event loop
src/runtime_control.*                process control and IPC
src/config/                          configuration-to-runtime models
src/scene/                           wallpaperd-owned scene behavior
src/graphics/                        adapter for shared Vulkan rendering
src/wayland/                         outputs and layer-shell surfaces
src/audio/                           adapter for shared audio capture
src/plugins/                         internal ABI, loader, and built-in plugin
tests/                               unit and runtime integration coverage
docs/, examples/, config*.lua.example user/developer docs and fixtures
```

General-purpose layout and interactive UI are owned by `plainroot-ui` and
`plainroot-toolkit`; do not reintroduce unused prototypes here.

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
AI-Assisted-By: Codex (GPT-6)
```

Use the actual agent name when a different agent performs the work. This is a
general project rule and applies to every AI-assisted commit in this project.

## Runtime guarantees

Preserve one daemon process for all outputs, compositor-driven output
reconciliation, configured wallpaper rendering through the shared backend, and
PipeWire/Cava reconnect handling. Keep reload failures diagnosable and attempt
to restore the previous configuration after a replacement failure; because of
the Wayland FIFO surface constraint, do not document reload as uninterrupted
or fully transactional.
