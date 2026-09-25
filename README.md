# lattice-wallpaperd

The first project in the LatticeDesktop project family. This repository will
develop the wallpaper and ambient-scene daemon before shared libraries are
extracted for later applications.

## Required development dependencies

- C++23 compiler
- Meson 1.3 or newer
- Ninja
- Wayland client development files
- Vulkan development files
- PipeWire 0.3 development files
- Cava development files
- Wayland protocols development files

Cava is a required dependency, not an optional feature.

## Build

```sh
meson setup builddir
meson compile -C builddir
meson test -C builddir --print-errorlogs
```

The initial executable is a dependency smoke test. The daemon runtime will be
implemented as the first vertical slice in the next phase.

When a Wayland session is available, output discovery can be inspected with:

```sh
./builddir/lattice-wallpaperd --list-outputs
```

Layer-shell surface creation can be checked with:

```sh
./builddir/lattice-wallpaperd --create-surfaces
```

The initial surfaces are configured on the background layer but do not yet
contain Vulkan content. Rendering content is the next implementation phase.
