#include <cava/cavacore.h>
#include <pipewire/pipewire.h>
#include <vulkan/vulkan.h>
#include <wayland-client-core.h>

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

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--version") == 0) {
    std::puts("lattice-wallpaperd 0.1.0");
    return 0;
  }

  if (argc > 1 && std::strcmp(argv[1], "--check-dependencies") == 0) {
    return dependency_smoke_test();
  }

  std::puts("lattice-wallpaperd: implementation not started");
  std::puts("use --check-dependencies to verify the required platform libraries");
  return 0;
}
