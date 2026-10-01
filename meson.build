project(
  'lattice-wallpaperd',
  ['c', 'cpp'],
  version: '0.1.0',
  meson_version: '>= 1.3.0',
  default_options: [
    'warning_level=3',
    'c_std=c11',
    'cpp_std=c++23',
  ],
)

cc = meson.get_compiler('cpp')
dl_dep = cc.find_library('dl', required: false)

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
png_dep = dependency('libpng', version: '>= 1.6')
jpeg_dep = dependency('libjpeg', version: '>= 3.0')
freetype_dep = dependency('freetype2', version: '>= 2.10')
harfbuzz_dep = dependency('harfbuzz', version: '>= 2.6')
render_dep = dependency('lattice-render', version: '>= 0.1.0')

wayland_scanner = find_program('wayland-scanner')
wayland_protocols_dep = dependency('wayland-protocols', version: '>= 1.31')
shader_install_dir = get_option('prefix') / get_option('datadir') / 'lattice-wallpaperd' / 'shaders'
plugin_install_dir = get_option('libdir') / 'lattice-wallpaperd' / 'plugins'
wallpaperd_cpp_args = ['-DLATTICE_WALLPAPERD_SHADER_DIR="' + shader_install_dir + '"']
subdir('shaders')
xdg_shell_xml = files(
  wayland_protocols_dep.get_variable('pkgdatadir') / 'stable/xdg-shell/xdg-shell.xml',
)
layer_shell_xml = files('protocols/wlr-layer-shell-unstable-v1.xml')
xdg_shell_code = custom_target(
  'xdg-shell-private-code',
  input: xdg_shell_xml,
  output: 'xdg-shell-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)
layer_shell_header = custom_target(
  'layer-shell-client-header',
  input: layer_shell_xml,
  output: 'wlr-layer-shell-unstable-v1-client-protocol.h',
  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
layer_shell_code = custom_target(
  'layer-shell-private-code',
  input: layer_shell_xml,
  output: 'wlr-layer-shell-unstable-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

wallpaperd = executable(
  'lattice-wallpaperd',
  [
    'src/main.cpp',
    'src/assets/image.cpp',
    'src/audio/pipewire_capture.cpp',
    'src/config/wallpaper_config.cpp',
    'src/dsp/cava_analyzer.cpp',
    'src/graphics/vulkan_context.cpp',
    'src/graphics/vulkan_renderer.cpp',
    'src/layout/layout.cpp',
    'src/plugins/plugin_loader.cpp',
    'src/plugins/wayland_plugin_host.cpp',
    'src/render/render_commands.cpp',
    'src/scene/audio_reactive_scene.cpp',
    'src/text/text_atlas.cpp',
    'src/ui/ui_scene.cpp',
    'src/wayland/wayland_outputs.cpp',
    'src/wayland/wallpaper_surfaces.cpp',
    wallpaper_shader_targets,
    xdg_shell_code,
    layer_shell_header,
    layer_shell_code,
  ],
  dependencies: [wayland_dep, vulkan_dep, pipewire_dep, cava_dep, lua_dep,
                 png_dep, jpeg_dep, freetype_dep, harfbuzz_dep, render_dep, dl_dep],
  cpp_args: wallpaperd_cpp_args,
  install: true,
)

test('dependency smoke test', wallpaperd, args: ['--check-dependencies'])

config_tests = executable(
  'lattice-wallpaperd-config-tests',
  ['tests/config_test.cpp', 'src/config/wallpaper_config.cpp'],
  dependencies: [lua_dep],
)

test('configuration parsing', config_tests)

scene_tests = executable(
  'lattice-wallpaperd-scene-tests',
  ['tests/scene_test.cpp', 'src/scene/audio_reactive_scene.cpp'],
)

test('scene effects', scene_tests)

layout_tests = executable(
  'lattice-wallpaperd-layout-tests',
  ['tests/layout_test.cpp', 'src/layout/layout.cpp'],
)

test('layout engine', layout_tests)

ui_scene_tests = executable(
  'lattice-wallpaperd-ui-scene-tests',
  ['tests/ui_scene_test.cpp', 'src/ui/ui_scene.cpp',
   'src/layout/layout.cpp', 'src/render/render_commands.cpp'],
  dependencies: [render_dep],
)

test('ui scene', ui_scene_tests)

text_tests = executable(
  'lattice-wallpaperd-text-tests',
  ['tests/text_test.cpp', 'src/text/text_atlas.cpp',
   'src/render/render_commands.cpp'],
  dependencies: [freetype_dep, harfbuzz_dep, render_dep],
)

test('text atlas', text_tests)

example_plugin = shared_module(
  'lattice-example-plugin',
  'examples/example_plugin.c',
  include_directories: include_directories('src'),
  install: false,
)

sound_visualizer_plugin = shared_module(
  'lattice-sound-visualizer',
  'examples/sound_visualizer.c',
  include_directories: include_directories('src'),
  install: true,
  install_dir: plugin_install_dir,
)

install_data(
  'config.lua.example',
  'config.sound-visualizer.lua.example',
  install_dir: get_option('datadir') / 'lattice-wallpaperd' / 'examples',
)
install_data(
  'README.md',
  'docs/current-state.md',
  'docs/plugin-abi.md',
  'docs/runtime-testing.md',
  install_dir: get_option('datadir') / 'doc' / 'lattice-wallpaperd',
)
systemd_service_config = configuration_data()
systemd_service_config.set('BINDIR', get_option('prefix') / get_option('bindir'))
configure_file(
  input: 'systemd/lattice-wallpaperd.service.in',
  output: 'lattice-wallpaperd.service',
  configuration: systemd_service_config,
  install: true,
  install_dir: get_option('datadir') / 'systemd' / 'user',
)

plugin_loader_tests = executable(
  'lattice-wallpaperd-plugin-loader-tests',
  ['tests/plugin_loader_test.cpp', 'src/plugins/plugin_loader.cpp',
   'src/render/render_commands.cpp'],
  dependencies: [dl_dep, render_dep],
)

test('plugin loader', plugin_loader_tests, args: [example_plugin.full_path()])
test('sound visualizer plugin loader', plugin_loader_tests,
     args: [sound_visualizer_plugin.full_path(), 'sound-visualizer'])

test('example configuration validation', wallpaperd,
     args: ['--check-config', files('config.plugin-test.lua.example')])

runtime_integration = files('tests/runtime_integration.sh')
test('runtime integration', find_program('tests/runtime_integration.sh'),
     args: [wallpaperd.full_path()])
