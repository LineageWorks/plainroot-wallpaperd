#include "../src/plugins/plugin_loader.hpp"

#include <lattice/audio/audio.h>

#include <cassert>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace {

int created_surfaces = 0;
int destroyed_surfaces = 0;
bool expected_sound_visualizer = false;

std::uint32_t output_count(const lattice_plugin_host_v1*) { return 1; }

std::uint32_t no_outputs(const lattice_plugin_host_v1*) { return 0; }

int get_output(const lattice_plugin_host_v1*, std::uint32_t index,
               lattice_plugin_output_v1* output) {
  if (index != 0 || output == nullptr) return 0;
  output->global_name = 7;
  output->name = "test-output";
  output->width = 1920;
  output->height = 1080;
  output->scale = 1;
  return 1;
}

int create_surface(const lattice_plugin_host_v1*, const char*, const char*,
                   std::uint32_t output_global,
                   const lattice_plugin_surface_options_v1* options,
                   lattice_plugin_surface_v1* surface) {
  if (output_global != 7 || options == nullptr ||
      options->layer != (expected_sound_visualizer
                             ? LATTICE_PLUGIN_LAYER_BOTTOM
                             : LATTICE_PLUGIN_LAYER_BACKGROUND) ||
      options->width != (expected_sound_visualizer ? 0u : 480u) ||
      options->height != (expected_sound_visualizer ? 0u : 80u) ||
      surface == nullptr)
    return 0;
  surface->handle = std::malloc(1);
  if (surface->handle != nullptr) ++created_surfaces;
  return surface->handle != nullptr;
}

void destroy_surface(const lattice_plugin_host_v1*, lattice_plugin_surface_v1* surface) {
  if (surface == nullptr) return;
  std::free(surface->handle);
  surface->handle = nullptr;
  ++destroyed_surfaces;
}

}  // namespace

int main(int argc, char** argv) {
  assert(argc == 2 || argc == 3 || argc == 4);
  const bool sound_visualizer = argc >= 3;
  const bool waveform_view = argc == 4;
  assert(!waveform_view || sound_visualizer);
  expected_sound_visualizer = sound_visualizer;
  lattice::plugins::PluginRegistry registry;
  std::string error;
  assert(registry.load(argv[1], &error));
  assert(error.empty());
  assert(registry.size() == 1);
  const auto* module = registry.find(sound_visualizer ? "sound-visualizer" : "test-plugin");
  assert(module != nullptr);
  assert(module->descriptor().view_count == 1);
  assert(std::string(module->descriptor().views[0].id) ==
         (sound_visualizer ? "bars" : "test-view"));

  const lattice_plugin_host_v1 host = {
      sizeof(lattice_plugin_host_v1), LATTICE_PLUGIN_ABI_VERSION, nullptr,
      nullptr, output_count, get_output, create_surface, destroy_surface};
  auto invalid_settings_instance = module->create(&host, &error);
  assert(invalid_settings_instance != nullptr);
  error.clear();
  assert(!invalid_settings_instance->configure({{"", "value"}}, &error));
  assert(error.find("setting key") != std::string::npos);
  auto instance = module->create(&host, &error);
  assert(instance != nullptr);
  std::map<std::string, std::string> settings;
  if (waveform_view) settings.emplace("view", argv[3]);
  assert(instance->configure(settings, &error));
  assert(instance->create_views(&host, &error));
  assert(instance->view_count() == 1);
  double spectrum[48] = {};
  float waveform[LATTICE_AUDIO_WAVEFORM_FRAMES] = {};
  for (std::size_t index = 0; index < 48; ++index)
    spectrum[index] = static_cast<double>(index % 24) / 24.0;
  for (std::size_t index = 0; index < LATTICE_AUDIO_WAVEFORM_FRAMES; ++index)
    waveform[index] = static_cast<float>(std::sin(index * 0.05));
  const lattice_plugin_frame_v1 frame = {
      sizeof(lattice_plugin_frame_v1), 42, 0.5,
      sound_visualizer ? spectrum : nullptr, sound_visualizer ? 48u : 0u,
      sound_visualizer ? 2u : 0u,
      waveform_view ? waveform : nullptr,
      waveform_view ? LATTICE_AUDIO_WAVEFORM_FRAMES : 0u};
  assert(instance->update(frame, &error));
  lattice::render::CommandList commands;
  assert(instance->render(frame, &commands, &error));
  if (sound_visualizer) {
    // bars.lua emits 24 bars; the waveform views consume PCM samples instead.
    assert(commands.size() > 0);
    if (!waveform_view) assert(commands.size() == 24);
    for (std::size_t index = 0; index < commands.size(); ++index) {
      lattice::render::Command command{};
      assert(commands.get(index, &command));
      assert(command.type == LATTICE_RENDER_COMMAND_RECTANGLE);
      assert(command.target_id == 7);
      assert(command.user_tag != nullptr);
      assert(command.width > 0.0F);
      assert(command.height > 0.0F);
      assert(command.color[3] > 0.0F);
    }
  } else {
    assert(commands.size() == 1);
    lattice::render::Command command{};
    assert(commands.get(0, &command));
    assert(command.type == LATTICE_RENDER_COMMAND_TEXT);
    assert(std::strcmp(command.text, "Lattice") == 0);
    assert(command.font_size == 24.0F);
  }
  instance.reset();
  assert(created_surfaces == 1);
  assert(destroyed_surfaces == 1);
  lattice::render::CommandList invalid_commands;
  lattice::render::Command invalid_rectangle{};
  invalid_rectangle.type = LATTICE_RENDER_COMMAND_RECTANGLE;
  invalid_rectangle.width = 0.0F;
  invalid_rectangle.height = 10.0F;
  assert(!invalid_commands.emit(invalid_rectangle));
  lattice::render::Command clipped_rectangle{};
  clipped_rectangle.type = LATTICE_RENDER_COMMAND_RECTANGLE;
  clipped_rectangle.width = 10.0F;
  clipped_rectangle.height = 10.0F;
  clipped_rectangle.has_clip = true;
  clipped_rectangle.clip_width = 0.0F;
  clipped_rectangle.clip_height = 10.0F;
  assert(!invalid_commands.emit(clipped_rectangle));

  const lattice_plugin_host_v1 empty_host = {
      sizeof(lattice_plugin_host_v1), LATTICE_PLUGIN_ABI_VERSION, nullptr,
      nullptr, no_outputs, get_output, nullptr, nullptr};
  error.clear();
  const std::vector<lattice::config::PluginSpec> plugins = {{argv[1], {}}};
  auto failed_runtime = lattice::plugins::PluginRuntime::prepare(
      plugins, &empty_host, &error);
  assert(failed_runtime == nullptr);
  assert(error.find("view creation failed") != std::string::npos);

  assert(!registry.load(argv[1], &error));
  assert(error == (sound_visualizer ? "duplicate plugin id: sound-visualizer"
                                    : "duplicate plugin id: test-plugin"));
  return 0;
}
