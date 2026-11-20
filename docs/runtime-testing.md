# Runtime testing

Build and deterministic tests do not require a compositor:

```sh
meson compile -C builddir
meson test -C builddir --print-errorlogs
```

`runtime integration` creates wallpaper surfaces, so it is opt-in and should
only run from an isolated nested Wayland session with its private Settingsd.
Launch a nested debug session with wallpaperd startup skipped, then run:

```sh
PLAINROOT_RUN_LIVE_TESTS=1 meson test -C builddir --print-errorlogs
```

The live test checks output discovery, rejection of retired runtime config
options, config-free startup, PID status, and graceful shutdown. It also runs
the `--audio-test` capture diagnostic when PipeWire is available; absence of a
PipeWire server skips only that diagnostic.

For manual wallpaper checks in the same isolated session:

1. Start wallpaperd with debug logging:

   ```sh
   ./builddir/plainroot-wallpaperd --run --debug
   ```

2. In Appearance or with `plainroot-ctl`, assign an image, a solid color, then
   `none`. Confirm that `none` is opaque black. Try a missing image and confirm
   the output remains black while the saved assignment is unchanged.

3. Stop Settingsd. Existing outputs should keep their last valid frame. Add an
   output and confirm it starts black. Restart Settingsd and confirm wallpaperd
   reads its latest saved assignments without restarting.

4. Add and remove an output. Confirm wallpaper surfaces and Vulkan resources
   follow the output lifecycle.

5. Enable wallpaper brightness reactivity for one output in Appearance. Confirm
   only wallpaper brightness responds to the audio level. Disable it and confirm
   wallpaperd stops its PipeWire capture. If PipeWire stops while enabled,
   static wallpaper rendering should continue and capture should retry.

The spectrum/bar visualizer is a separate service and should be checked independently:
change its selected source and view in Appearance, toggle it, stop PipeWire,
and restart the overlay process. Wallpaperd must remain active and the overlay
must recover when its service dependency returns.

Useful wallpaperd process commands are:

```sh
./builddir/plainroot-wallpaperd --status
./builddir/plainroot-wallpaperd --stop
```

Use the same `PLAINROOT_WALLPAPERD_INSTANCE_ID` when checking a namespaced
development instance. The old `--config`, `--check-config`, and `--reload`
runtime options are retired; use `plainroot-wallpaperd-migrate` to inspect an
old configuration without executing it.
