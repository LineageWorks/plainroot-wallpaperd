project(
  'lattice-wallpaperd',
  'cpp',
  version: '0.1.0',
  meson_version: '>= 1.3.0',
  default_options: [
    'warning_level=3',
    'cpp_std=c++23',
  ],
)

wayland_dep = dependency('wayland-client', version: '>= 1.22')
vulkan_dep = dependency('vulkan', version: '>= 1.2')
pipewire_dep = dependency('libpipewire-0.3', version: '>= 0.3')
cava_dep = dependency(
  'cava',
  version: '>= 0.10.6',
  not_found_message: 'Cava development files are required for lattice-wallpaperd',
)
lua_dep = dependency(
  'lua',
  version: '>= 5.4',
  not_found_message: 'Lua 5.4 development files are required for lattice-wallpaperd',
)

wallpaperd = executable(
  'lattice-wallpaperd',
  [
    'src/main.cpp',
    'src/wayland/wayland_outputs.cpp',
  ],
  dependencies: [wayland_dep, vulkan_dep, pipewire_dep, cava_dep, lua_dep],
  install: true,
)

test('dependency smoke test', wallpaperd, args: ['--check-dependencies'])
