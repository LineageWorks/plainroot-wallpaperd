# PlainrootDE plugin ABI

This document defines the first plugin boundary for future wallpaper and
desktop components. It is a design contract, not an implementation. The
playerctl integration is intentionally out of scope.

## Ownership

A plugin owns its complete feature, including its views. A host loads one
plugin module and receives the plugin's metadata, lifecycle, configuration
schema, and view descriptors from the same entry point. The host does not load
one module and then search for a separate view module.

Each view is identified by a stable plugin-local name and may expose a
Wayland surface role, preferred layer, input policy, and render/update hooks.
The host owns compositor connections and scheduling; the plugin owns view
state and its feature-specific behavior.

View descriptors declare default layer-shell options: background, bottom, top,
or overlay layer; top/right/bottom/left anchors; exclusive zone; and keyboard
interactivity, requested width, and requested height. A zero dimension asks
the compositor to determine that dimension from the corresponding pair of
anchors. A view receives an opaque surface handle through the host when it
requests a surface for an output. The handle cannot be used to access private
Wayland objects directly.

Configured plugin surfaces are registered as independent Vulkan presentation
targets. Render commands may target every output, one output by global ID, or a
specific plugin surface through its opaque surface handle. The renderer keeps
surface ownership and presentation separate from plugin command generation.

## Boundary rules

- The ABI is C-compatible and uses fixed-width integer types.
- Every exported structure begins with an ABI version and structure size.
- Strings and arrays are borrowed for the duration of the callback unless an
  explicit copy function is provided.
- The host allocates host-owned objects; plugins release only objects returned
  through plugin-owned destroy functions.
- Plugin callbacks must not block the Wayland dispatch thread.
- High-rate audio and render data use typed host interfaces, not serialized
  configuration or ad-hoc globals.
- A plugin must report unavailable host services precisely. Required services
  such as the daemon's PipeWire/Cava audio path must fail configuration
  preparation clearly; optional plugin features may disable themselves when
  their service is unavailable.

## Module entry point

The first ABI should expose one symbol:

```c
const plainroot_plugin_descriptor_v1 *plainroot_plugin_query_v1(void);
```

The descriptor contains the plugin id, human-readable metadata, supported ABI
versions, view descriptors, and callbacks for instance creation,
configuration, and destruction. Configuration is passed as a bounded array of
namespaced string key/value pairs. Each view descriptor includes its own
create and destroy callbacks, so the loader can create all plugin-owned views
transactionally.
The descriptor is immutable after the query call. A later ABI version gets a
new symbol or an explicit versioned query function; existing hosts must not
reinterpret a newer structure.

## Lifecycle

The host lifecycle is:

1. Load the module and validate the descriptor.
2. Validate the plugin configuration without mutating the active instance.
3. Create the plugin instance and all declared views transactionally, passing
   a typed host context to the plugin. Each view receives its plugin id, view
   id, and host context through a view context structure.
4. Attach views to the host's Wayland and graphics services.
5. Deliver scene, audio, settings, and host logging services through typed
   callbacks.
6. Replace the instance only after the new configuration is fully prepared.
7. Destroy the old instance and unload the module after all views are detached.

If preparation fails, the active instance remains unchanged. This mirrors the
daemon's configuration reload guarantee.

## View model

Views should be descriptors plus instance state, not independent modules. A
descriptor declares stable identity and capabilities; the instance receives
the host surface/context when created. This supports panel, lock, settings,
terminal, and wallpaper views while keeping compositor resource ownership in
one place.

The host context exposes stable output metadata through a bounded query
callback. It must not expose Vulkan or private compositor structs. Surface
creation returns an opaque handle, and render services use small typed command
interfaces so the ABI can remain stable while the graphics implementation
evolves.

On each scheduled frame, the host sends a timestamp, normalized audio level,
and borrowed waveform and Cava spectrum snapshots to every view. Both data
pointers remain valid through the update/render cycle. Their sample or bin
counts and the spectrum channel count are supplied in the frame structure.
The view receives an update callback followed by a render callback. Rendering
failure aborts the frame with a plugin-specific error; plugin code does not
control the host's Wayland dispatch or frame pacing.

Render callbacks emit backend-neutral commands into a host-owned command list.
The initial commands include `clear_color`, `rectangle`, `ellipse`, `text`, and the
batched `spectrum_bars` command. Plugins do not receive Vulkan handles or command
buffers. The Vulkan bridge consumes `clear_color` for solid-color wallpaper
outputs and plugin surfaces, and `rectangle` for alpha-blended pixel-space
rectangles, `text` for UTF-8 text positioned in pixel space, and
`spectrum_bars` for bounded Cava bins with renderer-side bar geometry. Text uses the
output's bottom-origin pixel space: `x` is the left edge and `y` is the bottom
of the line box. The initial text implementation uses a host-side FreeType
rasterizer with HarfBuzz shaping
and a persistent glyph cache. Font selection and fallback are host-managed
through the root-level configuration `fonts` array. Commands target an output
global ID or an opaque surface handle. After the target background is
established, rectangle and text commands execute in the order emitted, so
later commands appear above earlier ones. `clear_color` establishes the target
background and is not a draw-order primitive;
an output ID of `0` with no surface handle means all outputs, while a nonzero
ID limits the command to one output. A surface handle takes precedence over
output targeting. Further image and geometry commands will be added through
later versioned command types. The built-in sound visualizer demonstrates the
complete spectrum-bars path and keeps its view in the same plugin module as
its lifecycle and configuration.

Rectangle and text commands may include an optional pixel-space clip rectangle.
The host intersects it with the output bounds and applies it only to that
primitive. A clip with a non-positive width or height is rejected. The clip
fields are an additive extension to the command structure; older plugins that
report the original structure size continue to render without clipping.

## Configuration

Plugin configuration is namespaced by plugin id and validated before publish.
The common configuration layer should own Lua loading, schema validation,
path resolution, and transactional replacement. A plugin supplies schema and
typed decode callbacks; it should not independently implement file watching
or reload signal handling.

## Compatibility and safety

The loader must reject duplicate plugin ids, unsupported ABI versions,
malformed descriptors, missing required callbacks, and view-name collisions
within a plugin. Plugin failures should disable only the affected plugin and
leave unrelated desktop components running when policy permits.
