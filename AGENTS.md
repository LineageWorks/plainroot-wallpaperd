# lattice-wallpaperd

## Project role

This repository is the starting project for `lattice-wallpaperd`, a Wayland
wallpaper and ambient-scene daemon for PraxionLinux and LatticeDesktop.

The first implementation must stay focused on wallpaperd. Shared libraries
for rendering, audio, configuration, Wayland integration, and UI are planned
for later extraction into sibling projects under the parent directory.

## Current priorities

1. Establish a clean, testable wallpaperd implementation.
2. Use one coordinated daemon process for all outputs.
3. Use a project-owned PipeWire capture path and required Cava DSP support.
4. Keep configuration typed, validated, reloadable, and transaction-safe.
5. Keep rendering, Wayland, audio, configuration, and plugin responsibilities
   separated so they can later become shared libraries without redesigning the
   application around them.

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
- Use typed render commands instead of overloaded generic parameter records.

Initial scene primitives should include images, gradients, rectangles, rounded
rectangles, circles, lines, polygons, text, waveforms, and spectrum bars.

### Audio and DSP

Audio capture is project-owned and should produce normalized PCM frames through
a bounded, real-time-safe handoff. Cava is required at build time and is used
through its public analyzer interface for spectrum data. Do not depend on
Cava's internal capture backend.

The audio path must handle source selection, format negotiation, silence,
underruns, PipeWire reconnects, sample-rate changes, and analyzer reset.

### Configuration

The first wallpaperd configuration implementation may contain its own Lua
loader, but it must use typed models, explicit validation, useful source
locations, and transactional reloads. Avoid ad-hoc serialized intermediary
formats. The design must leave a clean extraction boundary for a future shared
configuration library.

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
graphics/  Vulkan context, resources, output rendering
wayland/   display, registry, outputs, layer-shell
audio/     PipeWire capture and frame distribution
dsp/       Cava integration and post-processing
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
