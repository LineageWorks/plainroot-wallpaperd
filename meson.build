project(
  'plainroot-wallpaperd',
  ['c', 'cpp'],
  version: '0.1.0',
  license: 'GPL-3.0-or-later',
  license_files: ['LICENSE'],
  meson_version: '>= 1.3.0',
  default_options: [
    'warning_level=3',
    'c_std=c11',
    'cpp_std=c++23',
  ],
)

wayland_dep = dependency('wayland-client', version: '>= 1.22')
vulkan_dep = dependency('vulkan', version: '>= 1.2')
audio_dep = dependency('plainroot-audio', version: '>= 0.1.0')
config_dep = dependency('plainroot-config', version: '>= 0.1.0')
image_dep = dependency('plainroot-image', version: '>= 0.1.0')
render_dep = dependency('plainroot-render', version: '>= 0.1.0')
gfx_vulkan_dep = dependency('plainroot-gfx-vulkan', version: '>= 0.1.0')
settings_client_dep = dependency('plainroot-settings-client', version: '>= 0.1.0')
wayland_api_dep = dependency('plainroot-wayland', version: '>= 0.1.0')
core_dep = dependency('plainroot-core', version: '>= 0.3.0')

wayland_scanner = find_program('wayland-scanner')
wayland_protocols_dep = dependency('wayland-protocols', version: '>= 1.31')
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
  'plainroot-wallpaperd',
  [
    'src/main.cpp',
    'src/runtime_control.cpp',
    'src/audio/pipewire_capture.cpp',
    'src/graphics/vulkan_renderer.cpp',
    'src/scene/audio_reactive_scene.cpp',
    'src/settings/wallpaper_state.cpp',
    'src/wayland/wayland_outputs.cpp',
    'src/wayland/wallpaper_surfaces.cpp',
    xdg_shell_code,
    layer_shell_header,
    layer_shell_code,
  ],
  dependencies: [wayland_dep, vulkan_dep, audio_dep,
                 image_dep, render_dep, gfx_vulkan_dep, settings_client_dep,
                 core_dep],
  install: true,
)

wallpaperd_migrate = executable(
  'plainroot-wallpaperd-migrate',
  [
    'src/migrate/main.cpp',
    'src/migrate/migration_plan.cpp',
    'src/migrate/migration_apply.cpp',
    'src/config/wallpaper_config.cpp',
  ],
  dependencies: [config_dep, settings_client_dep, wayland_api_dep],
  install: true,
)

test('dependency smoke test', wallpaperd, args: ['--check-dependencies'])

test('retired runtime CLI', find_program('tests/cli_behavior.sh'),
     args: [wallpaperd.full_path()])

config_tests = executable(
  'plainroot-wallpaperd-config-tests',
  ['tests/config_test.cpp', 'src/config/wallpaper_config.cpp'],
  dependencies: [config_dep],
  build_by_default: get_option('build_tests'),
)

test('configuration parsing', config_tests)

scene_tests = executable(
  'plainroot-wallpaperd-scene-tests',
  ['tests/scene_test.cpp', 'src/scene/audio_reactive_scene.cpp'],
  build_by_default: get_option('build_tests'),
)
test('scene effects', scene_tests)

migration_apply_tests = executable(
  'plainroot-wallpaperd-migration-apply-tests',
  ['tests/migration_apply_test.cpp', 'src/migrate/migration_apply.cpp'],
  dependencies: [settings_client_dep],
  build_by_default: get_option('build_tests'),
)
test('migration conflict and rollback', migration_apply_tests)

migration_read_config_tests = executable(
  'plainroot-wallpaperd-migration-read-config-tests',
  ['tests/migration_read_config_test.cpp', 'src/migrate/migration_plan.cpp',
   'src/config/wallpaper_config.cpp'],
  dependencies: [config_dep, settings_client_dep, wayland_api_dep],
  build_by_default: get_option('build_tests'),
)
test('migration dry-run parsing and unmapped values',
     migration_read_config_tests)

install_data(
  'README.md',
  'docs/current-state.md',
  'docs/runtime-testing.md',
  install_dir: get_option('datadir') / 'doc' / 'plainroot-wallpaperd',
)
systemd_service_config = configuration_data()
systemd_service_config.set('BINDIR', get_option('prefix') / get_option('bindir'))
configure_file(
  input: 'systemd/plainroot-wallpaperd.service.in',
  output: 'plainroot-wallpaperd.service',
  configuration: systemd_service_config,
  install: true,
  install_dir: get_option('datadir') / 'systemd' / 'user',
)
runtime_integration = files('tests/runtime_integration.sh')
test('runtime integration', find_program('tests/runtime_integration.sh'),
     args: [wallpaperd.full_path()])
