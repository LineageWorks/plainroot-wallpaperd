# Current project state

## Ownership

`plainroot-wallpaperd` is a config-free Wayland wallpaper renderer. It reads
applied per-output wallpaper assignments through Settings Client, presents
images or solid colors with Vulkan, and uses opaque black for unassigned or
unavailable assignments. It does not load Lua configuration or plugin modules.
It captures PipeWire audio only while a connected output requests the typed
wallpaper brightness-reactivity effect; capture failure leaves static wallpaper
rendering active. The effect only brightens the assigned wallpaper, with a
maximum boost of 25% over its normal brightness.

`plainroot-settingsd` owns applied wallpaper, brightness-reactivity, and
visualizer preferences. Appearance and `plainroot-ctl` edit wallpaper
assignments and brightness reactivity. Use `plainroot-ctl visualizer` for
overlay preferences. Wallpaperd follows wallpaper changes, preserves an
existing frame during Settingsd outages, and uses black for newly connected
outputs until state can be read.

`plainroot-audio-visualizer-overlay` is an independent process and user service.
It reads visualizer selection, theme, and output state from Settingsd, captures
its selected PipeWire source, and draws a transparent click-through surface.
Its restart and capture failures do not stop wallpaperd. The overlay is still
built in this repository. It uses the built-in visualizer through the internal
C plugin interface and draws bundled Lua Canvas views. The planned desktop
plugin package will take ownership of the overlay.

## Migration

`plainroot-wallpaperd-migrate` is the only remaining consumer of the legacy
wallpaperd Lua configuration schema. It uses the constrained loader for a
read-only dry run, maps supported wallpaper and built-in visualizer values into
Settingsd, reports unsupported fields, and does not execute plugin or custom
view code. Apply requires explicit flags for replacement or unmapped values.
The source file is preserved.

The daemon CLI no longer supports `--config`, `--check-config`, or `--reload`.
`--audio-test` remains an explicit capture diagnostic. Runtime process
management is limited to `--status` and `--stop`;
`PLAINROOT_WALLPAPERD_INSTANCE_ID` namespaces PID and log files for isolated
development sessions.

## Acceptance evidence

- Config-free startup renders black without Settingsd, preserves an existing
  wallpaper across Settingsd restart, and applies rapid color and clear-to-black
  updates.
- With Settingsd unavailable, hotplugging a new headless output produced an
  opaque-black frame while existing wallpaper surfaces remained active.
- The separate overlay passed source/view selection, enable/disable, output
  changes and removal, process restart, pointer pass-through, Settingsd
  recovery, and static wallpaper behavior during PipeWire failure.
- The installed overlay unit was exercised through the user systemd manager;
  forced termination triggered restart and restored the layer.
- With the legacy visualizer active, the overlay waited on the shared lock. A
  successful config reload that removed the legacy plugin transferred lock and
  surface ownership to the overlay without duplicate layers.
- Migration dry-run, apply, idempotence, conflict refusal, explicit replace,
  unmapped-value handling, source preservation, and revision-checked rollback
  have been verified in isolated Settingsd instances. Unit coverage exercises
  relative and per-output data mapping, invalid-value rejection, unmapped
  fields, inert plugin paths, conflict refusal, and rollback paths.

## Build and tests

The wallpaperd executable depends on Wayland, Vulkan, image/render libraries,
Settings Client, core utilities, and `plainroot-audio` for the typed wallpaper
brightness-reactivity effect. Lua config parsing is linked only into the
migration utility. Audio visualization and Canvas Lua are used only by the
separate overlay.

Meson tests cover configuration parsing for migration, migration dry-run
fixtures and apply/rollback, wallpaper brightness scene behavior, the overlay's
built-in plugin behavior, Canvas theme resolution, CLI retirement, and dependency checks. The
live runtime integration is opt-in and
should run only inside an isolated nested Wayland/Settingsd session. See
[`runtime-testing.md`](runtime-testing.md).
