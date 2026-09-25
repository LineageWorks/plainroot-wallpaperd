#include <cava/cavacore.h>
#include <pipewire/pipewire.h>
#include <vulkan/vulkan.h>
#include <wayland-client-core.h>

#include "wayland/wayland_outputs.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <cstdio>
#include <cstring>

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

  std::puts("lattice-wallpaperd: implementation not started");
  std::puts("use --check-dependencies or --list-outputs to inspect the runtime");
  return 0;
}
