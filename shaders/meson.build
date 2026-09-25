wallpaper_vertex_shader = custom_target(
  'wallpaper-vertex-shader',
  input: 'wallpaper.vert',
  output: 'wallpaper.vert.spv',
  command: [find_program('glslc'), '-o', '@OUTPUT@', '@INPUT@'],
  install: true,
  install_dir: get_option('datadir') / 'lattice-wallpaperd' / 'shaders',
)
wallpaper_fragment_shader = custom_target(
  'wallpaper-fragment-shader',
  input: 'wallpaper.frag',
  output: 'wallpaper.frag.spv',
  command: [find_program('glslc'), '-o', '@OUTPUT@', '@INPUT@'],
  install: true,
  install_dir: get_option('datadir') / 'lattice-wallpaperd' / 'shaders',
)
wallpaper_shader_targets = [wallpaper_vertex_shader, wallpaper_fragment_shader]
solid_vertex_shader = custom_target(
  'solid-vertex-shader',
  input: 'solid.vert',
  output: 'solid.vert.spv',
  command: [find_program('glslc'), '-o', '@OUTPUT@', '@INPUT@'],
  install: true,
  install_dir: get_option('datadir') / 'lattice-wallpaperd' / 'shaders',
)
solid_fragment_shader = custom_target(
  'solid-fragment-shader',
  input: 'solid.frag',
  output: 'solid.frag.spv',
  command: [find_program('glslc'), '-o', '@OUTPUT@', '@INPUT@'],
  install: true,
  install_dir: get_option('datadir') / 'lattice-wallpaperd' / 'shaders',
)
wallpaper_shader_targets += [solid_vertex_shader, solid_fragment_shader]
text_vertex_shader = custom_target(
  'text-vertex-shader', input: 'text.vert', output: 'text.vert.spv',
  command: [find_program('glslc'), '-o', '@OUTPUT@', '@INPUT@'],
  install: true, install_dir: get_option('datadir') / 'lattice-wallpaperd' / 'shaders',
)
text_fragment_shader = custom_target(
  'text-fragment-shader', input: 'text.frag', output: 'text.frag.spv',
  command: [find_program('glslc'), '-o', '@OUTPUT@', '@INPUT@'],
  install: true, install_dir: get_option('datadir') / 'lattice-wallpaperd' / 'shaders',
)
wallpaper_shader_targets += [text_vertex_shader, text_fragment_shader]
