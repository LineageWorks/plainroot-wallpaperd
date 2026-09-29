# Runtime testing

These checks require a live Wayland compositor and PipeWire/WirePlumber
session. They are intentionally separate from deterministic build and unit
tests.

The `runtime integration` test is enabled automatically inside a Wayland and
PipeWire session. It verifies output discovery and audio-capture startup. It
is skipped outside a desktop session.

Monitor hotplug and PipeWire reconnect remain hardware/session-dependent. Test
them manually while running with `--debug`:

1. Validate the configuration:

   ```sh
   ./builddir/lattice-wallpaperd --check-config \
     ~/.config/lattice-wallpaperd/config.lua
   ```

2. Start the daemon in the foreground:

   ```sh
   ./builddir/lattice-wallpaperd --run --debug \
     --config ~/.config/lattice-wallpaperd/config.lua
   ```

3. Unplug and reconnect an output; confirm output removal/addition messages
   and resource reconciliation. Some compositors report a connector change
   only after the replacement output is announced.

4. Restart or suspend the PipeWire server; confirm capture reconnects and
   streaming resumes without stopping wallpaper rendering.

For service integration, inspect the foreground user unit with:

```sh
systemctl --user status lattice-wallpaperd.service
journalctl --user -u lattice-wallpaperd.service -f
```

Useful control commands while testing are:

```sh
./builddir/lattice-wallpaperd --status
./builddir/lattice-wallpaperd --reload
./builddir/lattice-wallpaperd --stop
```

The PID file is runtime state. If a process was killed rather than shut down
cleanly, verify its recorded PID before removing a stale PID file.
