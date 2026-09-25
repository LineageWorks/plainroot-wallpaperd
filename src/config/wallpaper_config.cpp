#include "wallpaper_config.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <cmath>
#include <filesystem>

namespace lattice::config {

namespace {

bool read_color_component(lua_State* lua, const char* name, float* value,
                          std::string* error) {
  lua_getfield(lua, -1, name);
  if (lua_isnil(lua, -1)) {
    lua_pop(lua, 1);
    return true;
  }
  if (!lua_isnumber(lua, -1)) {
    if (error != nullptr) *error = std::string("background.") + name +
                                    " must be a number";
    lua_pop(lua, 1);
    return false;
  }
  const double number = lua_tonumber(lua, -1);
  lua_pop(lua, 1);
  if (!std::isfinite(number) || number < 0.0 || number > 1.0) {
    if (error != nullptr) *error = std::string("background.") + name +
                                    " must be finite and between 0 and 1";
    return false;
  }
  *value = static_cast<float>(number);
  return true;
}

}  // namespace

bool WallpaperConfigLoader::load_file(const std::string& path,
                                       WallpaperConfig* config,
                                       std::string* error) {
  if (config == nullptr) {
    if (error != nullptr) *error = "configuration output is null";
    return false;
  }
  lua_State* lua = luaL_newstate();
  if (lua == nullptr) {
    if (error != nullptr) *error = "unable to create Lua state";
    return false;
  }
  luaL_openlibs(lua);

  if (luaL_loadfile(lua, path.c_str()) != LUA_OK ||
      lua_pcall(lua, 0, 1, 0) != LUA_OK) {
    if (error != nullptr) {
      const char* message = lua_tostring(lua, -1);
      *error = message != nullptr ? message : "Lua configuration failed";
    }
    lua_close(lua);
    return false;
  }
  if (!lua_istable(lua, -1)) {
    if (error != nullptr) *error = "configuration must return a table";
    lua_close(lua);
    return false;
  }

  lua_getfield(lua, -1, "background");
  if (!lua_isnil(lua, -1)) {
    if (!lua_istable(lua, -1)) {
      if (error != nullptr) *error = "background must be a table";
      lua_close(lua);
      return false;
    }
    const bool valid =
        read_color_component(lua, "r", &config->clear_color[0], error) &&
        read_color_component(lua, "g", &config->clear_color[1], error) &&
        read_color_component(lua, "b", &config->clear_color[2], error) &&
        read_color_component(lua, "a", &config->clear_color[3], error);
    if (!valid) {
      lua_close(lua);
      return false;
    }
  }
  lua_pop(lua, 1);
  lua_getfield(lua, -1, "image");
  if (!lua_isnil(lua, -1)) {
    if (!lua_isstring(lua, -1)) {
      if (error != nullptr) *error = "image must be a string";
      lua_close(lua);
      return false;
    }
    const char* image_path = lua_tostring(lua, -1);
    if (image_path == nullptr || image_path[0] == '\0') {
      if (error != nullptr) *error = "image must not be empty";
      lua_close(lua);
      return false;
    }
    std::filesystem::path resolved(image_path);
    if (resolved.is_relative())
      resolved = std::filesystem::path(path).parent_path() / resolved;
    config->image_path = std::filesystem::weakly_canonical(resolved).string();
  }
  lua_pop(lua, 1);
  lua_close(lua);
  return true;
}

}  // namespace lattice::config
