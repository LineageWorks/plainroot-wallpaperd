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
