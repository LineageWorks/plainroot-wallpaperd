# Example plugin fixture

`config.plugin-test.lua.example` and the `lattice-example-plugin` build target
provide a small plugin fixture for validating the versioned plugin ABI. It
creates one background-layer view, targets a configured output, and emits
text. It is intentionally minimal; production desktop components should live
in their own plugin projects.
