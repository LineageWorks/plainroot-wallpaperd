# Example plugin fixture

`config.plugin-test.lua.example` and the `plainroot-example-plugin` build target
provide a small plugin fixture for validating the versioned plugin ABI. It
creates one background-layer view, targets a configured output, and emits
text. Build and run the fixture from the repository root:

```sh
meson compile -C builddir plainroot-example-plugin
./builddir/plainroot-wallpaperd --check-config config.plugin-test.lua.example
./builddir/plainroot-wallpaperd --render-frame \
  --config config.plugin-test.lua.example --debug
```

The example module is a development fixture and is not installed. The
sound-visualizer module is the installed plugin and is documented in
`config.sound-visualizer.lua.example`. Production desktop components should
live in their own plugin projects.
