#include "../src/plugins/plugin_loader.hpp"

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int created_surfaces = 0;
int destroyed_surfaces = 0;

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
      options->layer != LATTICE_PLUGIN_LAYER_TOP || options->width != 480 ||
      options->height != 80 || surface == nullptr)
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
  assert(argc == 2);
  lattice::plugins::PluginRegistry registry;
  std::string error;
  assert(registry.load(argv[1], &error));
  assert(error.empty());
  assert(registry.size() == 1);
  const auto* module = registry.find("test-plugin");
  assert(module != nullptr);
  assert(module->descriptor().view_count == 1);
  assert(std::string(module->descriptor().views[0].id) == "test-view");

  const lattice_plugin_host_v1 host = {
      sizeof(lattice_plugin_host_v1), LATTICE_PLUGIN_ABI_VERSION, nullptr,
      nullptr, output_count, get_output, create_surface, destroy_surface};
  auto instance = module->create(&host, &error);
  assert(instance != nullptr);
  assert(instance->view_count() == 1);
  const lattice_plugin_frame_v1 frame = {sizeof(lattice_plugin_frame_v1), 42, 0.5};
  assert(instance->update(frame, &error));
  lattice::render::RenderCommandList commands;
  assert(instance->render(frame, &commands, &error));
  assert(commands.commands().size() == 3);
  assert(commands.commands()[0].output_global == 0);
  assert(commands.commands()[0].surface_handle != nullptr);
  assert(commands.commands()[0].color[2] == 0.3F);
  assert(commands.commands()[1].type == lattice::render::CommandType::rectangle);
  assert(commands.commands()[1].width == 200.0F);
  assert(commands.commands()[1].height == 60.0F);
  assert(commands.commands()[1].has_clip);
  assert(commands.commands()[1].clip_width == 240.0F);
  assert(commands.commands()[2].type == lattice::render::CommandType::text);
  assert(commands.commands()[2].text == "Lattice");
  assert(commands.commands()[2].font_size == 24.0F);
  instance.reset();
  assert(created_surfaces == 1);
  assert(destroyed_surfaces == 1);
  lattice::render::RenderCommandList invalid_commands;
  lattice::render::RenderCommand invalid_rectangle;
  invalid_rectangle.type = lattice::render::CommandType::rectangle;
  invalid_rectangle.width = 0.0F;
  invalid_rectangle.height = 10.0F;
  assert(!invalid_commands.emit(invalid_rectangle));
  lattice::render::RenderCommand clipped_rectangle;
  clipped_rectangle.type = lattice::render::CommandType::rectangle;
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
  assert(error == "duplicate plugin id: test-plugin");
  return 0;
}
