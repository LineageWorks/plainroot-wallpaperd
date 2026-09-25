#include <cava/cavacore.h>
#include <pipewire/pipewire.h>
#include <vulkan/vulkan.h>
#include <wayland-client-core.h>

#include "wayland/wayland_outputs.hpp"
#include "wayland/wallpaper_surfaces.hpp"
#include "graphics/vulkan_renderer.hpp"
#include "config/wallpaper_config.hpp"
#include "assets/image.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <cstdio>
#include <cstring>
#include <map>

namespace {

int dependency_smoke_test() {
  pw_init(nullptr, nullptr);

  lua_State* lua = luaL_newstate();
  if (lua == nullptr) {
    std::fprintf(stderr, "lattice-wallpaperd: Lua initialization failed\n");
    pw_deinit();
    return 1;
  }

  uint32_t vulkan_version = VK_MAKE_API_VERSION(0, 1, 0, 0);
  if (vkEnumerateInstanceVersion(&vulkan_version) != VK_SUCCESS) {
    std::fprintf(stderr, "lattice-wallpaperd: Vulkan is unavailable\n");
    lua_close(lua);
    pw_deinit();
    return 1;
  }

  struct cava_plan* plan = cava_init(32, 48000, 2, 0, 0.77, 50, 10000);
  if (plan == nullptr) {
    std::fprintf(stderr, "lattice-wallpaperd: Cava initialization failed\n");
    lua_close(lua);
    pw_deinit();
    return 1;
  }
  cava_destroy(plan);

  lua_close(lua);
  pw_deinit();
  return 0;
}

int list_outputs() {
  lattice::wayland::OutputManager manager;
  std::string error;
  if (!manager.initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }

  for (const auto& [global_name, output] : manager.outputs()) {
    const std::string fallback_name =
        output.make.empty() && output.model.empty()
            ? "output-" + std::to_string(global_name)
            : output.make.empty()
                  ? output.model
                  : output.model.empty() ? output.make
                                         : output.make + " " + output.model;
    const std::string& display_name =
        output.name.empty() ? fallback_name : output.name;
    std::printf("%u: %s (%dx%d, scale %d)\n", global_name, display_name.c_str(),
                output.width, output.height, output.scale);
  }
  return 0;
}

int create_wallpaper_surfaces() {
  lattice::wayland::OutputManager outputs;
  std::string error;
  if (!outputs.initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }

  lattice::wayland::WallpaperSurfaceManager surfaces(outputs);
  if (!surfaces.create_for_all_outputs(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }

  for (const auto& [global_name, surface] : surfaces.surfaces()) {
    std::printf("surface for output %u configured at %ux%u\n", global_name,
                surface.width, surface.height);
  }
  return 0;
}

int run_renderer(bool continuous, const lattice::config::WallpaperConfig& config) {
  lattice::wayland::OutputManager outputs;
  std::string error;
  if (!outputs.initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  lattice::wayland::WallpaperSurfaceManager surfaces(outputs);
  if (!surfaces.create_for_all_outputs(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  std::map<std::uint32_t, lattice::assets::LoadedImage> images;
  const auto load_images = [&]() -> bool {
    images.clear();
    for (const auto& [global_name, output] : outputs.outputs()) {
      const auto& settings = config.for_output(output.name);
      if (settings.image_path.empty()) continue;
      lattice::assets::LoadedImage image;
      std::string image_error;
      if (!lattice::assets::load_image(settings.image_path, &image, &image_error)) {
        std::fprintf(stderr, "lattice-wallpaperd: output %s: %s\n",
                     output.name.c_str(), image_error.c_str());
        return false;
      }
      images.emplace(global_name, std::move(image));
    }
    return true;
  };
  if (!load_images()) return 1;
  lattice::graphics::VulkanRenderer renderer(
      surfaces, config, images);
  if (!renderer.initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  std::uint64_t output_revision = outputs.revision();
  do {
    if (!renderer.render_frame(&error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    if (!continuous) break;
    if (wl_display_dispatch(outputs.display()) < 0) {
      std::fprintf(stderr, "lattice-wallpaperd: Wayland event dispatch failed\n");
      return 1;
    }
    if (outputs.revision() == output_revision) continue;
    renderer.shutdown();
    if (!surfaces.sync(&error) || !load_images() ||
        !renderer.initialize(&error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    output_revision = outputs.revision();
  } while (continuous);
  return 0;
}

bool load_config_argument(int argc, char** argv,
                          lattice::config::WallpaperConfig* config,
                          bool require_path, std::string* error) {
  std::string path;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--config") != 0) continue;
    if (i + 1 >= argc) {
      if (error != nullptr) *error = "--config requires a path";
      return false;
    }
    path = argv[++i];
  }
  if (path.empty() && require_path && argc > 2 && argv[2][0] != '-')
    path = argv[2];
  if (path.empty()) {
    if (require_path) {
      if (error != nullptr) *error = "a configuration path is required";
      return false;
    }
    return true;
  }
  return lattice::config::WallpaperConfigLoader::load_file(path, config, error);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--version") == 0) {
    std::puts("lattice-wallpaperd 0.1.0");
    return 0;
  }

  if (argc > 1 && std::strcmp(argv[1], "--check-dependencies") == 0) {
    return dependency_smoke_test();
  }

  if (argc > 1 && std::strcmp(argv[1], "--list-outputs") == 0) {
    return list_outputs();
  }

  if (argc > 1 && std::strcmp(argv[1], "--create-surfaces") == 0) {
    return create_wallpaper_surfaces();
  }

  if (argc > 1 && std::strcmp(argv[1], "--run") == 0) {
    lattice::config::WallpaperConfig config;
    std::string error;
    if (!load_config_argument(argc, argv, &config, false, &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    return run_renderer(true, config);
  }

  if (argc > 1 && std::strcmp(argv[1], "--render-frame") == 0) {
    lattice::config::WallpaperConfig config;
    std::string error;
    if (!load_config_argument(argc, argv, &config, false, &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    return run_renderer(false, config);
  }

  if (argc > 1 && std::strcmp(argv[1], "--check-config") == 0) {
    lattice::config::WallpaperConfig config;
    std::string error;
    if (!load_config_argument(argc, argv, &config, true, &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: invalid configuration: %s\n",
                   error.c_str());
      return 1;
    }
    std::printf("configuration valid; %zu output override(s), default %s\n",
                config.outputs.size(),
                config.defaults.image_path.empty() ? "color" : "image");
    return 0;
  }

  std::puts("lattice-wallpaperd: implementation not started");
  std::puts("use --check-dependencies, --list-outputs, --create-surfaces,");
  std::puts("--render-frame, or --run");
  return 0;
}
