# Runtime testing

These checks require a live Wayland compositor and PipeWire/WirePlumber
session. They are intentionally separate from deterministic build and unit
tests.

The `runtime integration` test is enabled automatically inside a Wayland and
PipeWire session. It verifies output discovery and audio-capture startup. It
is skipped outside a desktop session.

Monitor hotplug and PipeWire reconnect remain hardware/session-dependent. Test
them manually while running with `--debug`:

1. Start the config-free daemon with Settingsd active:

   ```sh
   ./builddir/plainroot-wallpaperd --run --debug
   ```

2. In Appearance or with `plainroot-ctl`, set an image, solid color, and
   `none` assignment. Confirm each state appears, that `none` is opaque black,
   and that live changes update without restarting wallpaperd. Try a missing
   image and verify it stays black while retaining the saved assignment.

3. Unplug and reconnect an output; confirm output removal/addition messages
   and resource reconciliation. Some compositors report a connector change
   only after the replacement output is announced.

4. Enable wallpaper brightness-reactivity, then stop and restart PipeWire;
   static image/color rendering must continue through capture failure and
   capture must resume without restarting wallpaperd.
5. Stop and restart Settingsd; existing outputs must retain their last frame
   during the outage and reload the latest saved assignments after it returns.

The legacy Lua/plugin runtime is still available by passing `--config PATH`.
Use `--check-config PATH` before testing a legacy file; config-free operation
does not consult it.

For service integration, inspect the foreground user unit with:

```sh
systemctl --user status plainroot-wallpaperd.service
journalctl --user -u plainroot-wallpaperd.service -f
```

Useful control commands while testing are:

```sh
./builddir/plainroot-wallpaperd --status
./builddir/plainroot-wallpaperd --reload
./builddir/plainroot-wallpaperd --stop
```

The PID file is runtime state. If a process was killed rather than shut down
cleanly, verify its recorded PID before removing a stale PID file.
