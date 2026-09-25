# Runtime testing

The `runtime integration` test is enabled automatically inside a Wayland and
PipeWire session. It verifies output discovery and audio-capture startup. It
is skipped outside a desktop session.

Monitor hotplug and PipeWire reconnect remain hardware/session-dependent. Test
them manually while running with `--debug`:

1. Start `lattice-wallpaperd --run --debug`.
2. Unplug and reconnect an output; confirm output removal/addition messages and
   resource reconciliation.
3. Restart or suspend the PipeWire server; confirm capture reconnects and
   streaming resumes without stopping wallpaper rendering.
