# plainroot-wallpaperd

## Project role

This repository contains `plainroot-wallpaperd`, the Wayland wallpaper and
ambient-scene daemon for PlainrootOS and PlainrootDE. It is a consumer of the
shared platform libraries, not the home for general-purpose UI or rendering
foundations.

`plainroot-render` defines render commands and `plainroot-gfx-vulkan` owns the
Vulkan backend. Wallpaperd owns its daemon lifecycle, Wayland outputs and
background surfaces, and rendering of the typed wallpaper state from
`plainroot-settings-client`. `plainroot-image` decodes images and
`plainroot-audio` supplies capture for the optional brightness effect.

The standalone visualizer overlay is a separate executable and user service
built in this repository. It owns audio capture for visualization and uses
`plainroot-audio-visualizer` and the bundled Canvas Lua views for presentation.
The planned desktop plugin project will take ownership of the overlay.

## Current priorities

1. Preserve reliable rendering across output add/remove, scale changes, and
   Settingsd outages.
2. Keep wallpaperd adapters thin and use the shared libraries for rendering,
   image decoding, and audio capture.
3. Keep legacy config parsing in the explicit migrator. Report unmapped plugin
   and custom view configuration without executing it.
4. Keep wallpaper and overlay delivery and failure handling independent.

## Installation and runtime

Meson installs the daemon, standalone visualizer overlay, one-shot migrator,
documentation, and separate foreground user systemd units. The daemon runs
inside a graphical Wayland session and uses the shaders supplied by
`plainroot-gfx-vulkan`.

Wallpaperd starts without a configuration file. It follows saved per-output
image, solid color, and brightness reactivity settings. Unassigned or
unavailable wallpapers display opaque black. When capture is unavailable,
static wallpaper rendering continues.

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

### Configuration and plugins

Settingsd owns wallpaper and overlay preferences. Appearance and
`plainroot-ctl` edit wallpaper settings. The overlay preferences are managed
through `plainroot-ctl visualizer`. Use `plainroot-config` only in the legacy
migration path.

The remaining C-compatible v1 plugin interface is internal to the overlay and
its tests. See `docs/plugin-abi.md` for the original host contract. The
wallpaper daemon does not load plugin modules.

## Repository structure

Keep daemon-specific responsibilities visibly separated:

```text
src/main.cpp                         daemon lifecycle and event loop
src/runtime_control.*                process control and IPC
src/config/, src/migrate/            legacy configuration reader and migrator
src/scene/                           wallpaperd-owned scene behavior
src/graphics/                        adapter for shared Vulkan rendering
src/wayland/                         outputs and layer-shell surfaces
src/audio/                           adapter for shared audio capture
src/plugins/                         standalone overlay's internal plugin code
tests/                               unit and runtime integration coverage
docs/, examples/                     documentation and fixtures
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
reconciliation, live wallpaper updates through Settingsd, and static wallpaper
rendering during PipeWire outages. Keep legacy migration explicit and keep
the overlay independently supervised.
