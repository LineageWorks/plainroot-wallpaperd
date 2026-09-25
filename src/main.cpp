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
#include <cstdarg>
#include <cstring>
#include <cerrno>
#include <csignal>
#include <algorithm>
#include <map>
#include <set>

namespace {

volatile std::sig_atomic_t reload_requested = 0;

void request_reload(int signal_number) {
  if (signal_number == SIGHUP) reload_requested = 1;
}

void debug_log(bool enabled, const char* format, ...) {
  if (!enabled) return;
  std::fputs("lattice-wallpaperd: debug: ", stderr);
  va_list arguments;
  va_start(arguments, format);
  std::vfprintf(stderr, format, arguments);
  va_end(arguments);
  std::fputc('\n', stderr);
}

bool validate_config_images(const lattice::config::WallpaperConfig& config,
                            std::string* error) {
  std::set<std::string> paths;
  if (!config.defaults.image_path.empty()) paths.insert(config.defaults.image_path);
  for (const auto& [name, settings] : config.outputs) {
    (void)name;
    if (!settings.image_path.empty()) paths.insert(settings.image_path);
  }
  for (const auto& path : paths) {
    lattice::assets::LoadedImage image;
    std::string image_error;
    if (!lattice::assets::load_image(path, &image, &image_error)) {
      if (error != nullptr) *error = image_error;
      return false;
    }
  }
  return true;
}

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

int run_renderer(bool continuous, bool debug,
                 lattice::config::WallpaperConfig config,
                 const std::string& config_path) {
  if (continuous && !config_path.empty()) std::signal(SIGHUP, request_reload);
  lattice::wayland::OutputManager outputs;
  outputs.set_debug(debug);
  std::string error;
  if (!outputs.initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  lattice::wayland::WallpaperSurfaceManager surfaces(outputs);
  surfaces.set_debug(debug);
  if (!surfaces.create_for_all_outputs(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  for (const auto& [name, settings] : config.outputs) {
    (void)settings;
    const auto connected = std::any_of(
        outputs.outputs().begin(), outputs.outputs().end(),
        [&name](const auto& entry) { return entry.second.name == name; });
    if (!connected)
      std::fprintf(stderr,
                   "lattice-wallpaperd: warning: configured output is not connected: %s\n",
                   name.c_str());
  }
  std::map<std::uint32_t, lattice::assets::LoadedImage> images;
  const auto load_images = [&]() -> bool {
    images.clear();
    debug_log(debug, "loading images for %zu output(s)", outputs.outputs().size());
    for (const auto& [global_name, output] : outputs.outputs()) {
      const auto& settings = config.for_output(output.name);
      if (settings.image_path.empty()) {
        debug_log(debug, "output %u (%s): solid color fallback", global_name,
                  output.name.c_str());
        continue;
      }
      debug_log(debug, "output %u (%s): loading %s", global_name,
                output.name.c_str(), settings.image_path.c_str());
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
  debug_log(debug, "Vulkan renderer initialized for %zu output(s)",
            outputs.outputs().size());
  std::uint64_t output_revision = outputs.revision();
  std::uint64_t surface_revision = surfaces.revision();
  std::map<std::uint32_t, std::string> known_outputs;
  for (const auto& [global_name, output] : outputs.outputs())
    known_outputs.emplace(global_name, output.name);
  do {
    if (!renderer.render_frame(&error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    if (!continuous) break;
    if (wl_display_dispatch(outputs.display()) < 0 && errno != EINTR) {
      std::fprintf(stderr, "lattice-wallpaperd: Wayland event dispatch failed\n");
      return 1;
    }
    if (reload_requested != 0) {
      reload_requested = 0;
      lattice::config::WallpaperConfig replacement;
      std::string reload_error;
      if (!lattice::config::WallpaperConfigLoader::load_file(
              config_path, &replacement, &reload_error) ||
          !validate_config_images(replacement, &reload_error)) {
        std::fprintf(stderr, "lattice-wallpaperd: configuration reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }
      debug_log(debug, "reloading configuration from %s", config_path.c_str());
      config = std::move(replacement);
      renderer.update_configuration(config);
      renderer.shutdown();
      if (!load_images() || !renderer.initialize(&error)) {
        std::fprintf(stderr, "lattice-wallpaperd: configuration reload failed: %s\n",
                     error.c_str());
        return 1;
      }
      debug_log(debug, "configuration reload complete");
      output_revision = outputs.revision();
      surface_revision = surfaces.revision();
      continue;
    }
    const bool output_changed = outputs.revision() != output_revision;
    const bool surface_changed = surfaces.revision() != surface_revision;
    if (!output_changed && !surface_changed) continue;
    for (const auto& [global_name, name] : known_outputs) {
      if (outputs.outputs().find(global_name) == outputs.outputs().end())
        debug_log(debug, "monitor disconnected: %s (global %u)",
                  name.empty() ? "unnamed output" : name.c_str(), global_name);
    }
    for (const auto& [global_name, output] : outputs.outputs()) {
      if (known_outputs.find(global_name) == known_outputs.end())
        debug_log(debug, "monitor connected: %s (global %u)",
                  output.name.empty() ? "unnamed output" : output.name.c_str(),
                  global_name);
    }
    known_outputs.clear();
    for (const auto& [global_name, output] : outputs.outputs())
      known_outputs.emplace(global_name, output.name);
    debug_log(debug, "Wayland lifecycle change: output revision %llu, surface revision %llu",
              static_cast<unsigned long long>(outputs.revision()),
              static_cast<unsigned long long>(surfaces.revision()));
    debug_log(debug, "reconciling wallpaper resources after lifecycle change");
    // Remove Vulkan objects for outputs that are already gone/closed before
    // the corresponding Wayland surfaces are destroyed by sync().
    if (!renderer.reconcile(&error) || !surfaces.sync(&error) ||
        !load_images() || !renderer.reconcile(&error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    output_revision = outputs.revision();
    surface_revision = surfaces.revision();
    debug_log(debug, "wallpaper resources reconciled for %zu output(s)",
              outputs.outputs().size());
  } while (continuous);
  return 0;
}

bool load_config_argument(int argc, char** argv,
                          lattice::config::WallpaperConfig* config,
                          bool require_path, std::string* error,
                          std::string* loaded_path = nullptr) {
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
  if (loaded_path != nullptr) *loaded_path = path;
  return lattice::config::WallpaperConfigLoader::load_file(path, config, error);
}

bool has_argument(int argc, char** argv, const char* wanted) {
  for (int i = 1; i < argc; ++i)
    if (std::strcmp(argv[i], wanted) == 0) return true;
  return false;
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
    std::string config_path;
    std::string error;
    if (!load_config_argument(argc, argv, &config, false, &error, &config_path)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    return run_renderer(true, has_argument(argc, argv, "--debug"),
                        std::move(config), config_path);
  }

  if (argc > 1 && std::strcmp(argv[1], "--render-frame") == 0) {
    lattice::config::WallpaperConfig config;
    std::string config_path;
    std::string error;
    if (!load_config_argument(argc, argv, &config, false, &error, &config_path)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    return run_renderer(false, has_argument(argc, argv, "--debug"),
                        std::move(config), config_path);
  }

  if (argc > 1 && std::strcmp(argv[1], "--check-config") == 0) {
    lattice::config::WallpaperConfig config;
    std::string error;
    if (!load_config_argument(argc, argv, &config, true, &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: invalid configuration: %s\n",
                   error.c_str());
      return 1;
    }
    if (!validate_config_images(config, &error)) {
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
