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

bool read_settings(lua_State* lua, int table_index,
                   WallpaperSettings* settings, const std::string& context,
                   const std::string& config_path, std::string* error) {
  table_index = lua_absindex(lua, table_index);
  lua_getfield(lua, table_index, "background");
  if (!lua_isnil(lua, -1)) {
    if (!lua_istable(lua, -1)) {
      if (error != nullptr) *error = context + ".background must be a table";
      lua_pop(lua, 1);
      return false;
    }
    const bool valid =
        read_color_component(lua, "r", &settings->clear_color[0], error) &&
        read_color_component(lua, "g", &settings->clear_color[1], error) &&
        read_color_component(lua, "b", &settings->clear_color[2], error) &&
        read_color_component(lua, "a", &settings->clear_color[3], error);
    if (!valid) {
      lua_pop(lua, 1);
      return false;
    }
  }
  lua_pop(lua, 1);

  lua_getfield(lua, table_index, "audio_reactive");
  if (!lua_isnil(lua, -1)) {
    if (!lua_isboolean(lua, -1)) {
      if (error != nullptr)
        *error = context + ".audio_reactive must be a boolean";
      lua_pop(lua, 1);
      return false;
    }
    settings->audio_reactive = lua_toboolean(lua, -1) != 0;
  }
  lua_pop(lua, 1);

  lua_getfield(lua, table_index, "audio_gain");
  if (!lua_isnil(lua, -1)) {
    if (!lua_isnumber(lua, -1)) {
      if (error != nullptr) *error = context + ".audio_gain must be a number";
      lua_pop(lua, 1);
      return false;
    }
    const double gain = lua_tonumber(lua, -1);
    if (!std::isfinite(gain) || gain < 0.0 || gain > 10.0) {
      if (error != nullptr)
        *error = context + ".audio_gain must be finite and between 0 and 10";
      lua_pop(lua, 1);
      return false;
    }
    settings->audio_gain = static_cast<float>(gain);
  }
  lua_pop(lua, 1);

  lua_getfield(lua, table_index, "image");
  if (!lua_isnil(lua, -1)) {
    if (lua_isboolean(lua, -1)) {
      if (lua_toboolean(lua, -1) != 0) {
        if (error != nullptr)
          *error = context + ".image must be a string or false";
        lua_pop(lua, 1);
        return false;
      }
      settings->image_path.clear();
      settings->image_enabled = false;
      lua_pop(lua, 1);
      return true;
    }
    if (!lua_isstring(lua, -1)) {
      if (error != nullptr) *error = context + ".image must be a string";
      lua_pop(lua, 1);
      return false;
    }
    const char* image_path = lua_tostring(lua, -1);
    if (image_path == nullptr || image_path[0] == '\0') {
      if (error != nullptr) *error = context + ".image must not be empty";
      lua_pop(lua, 1);
      return false;
    }
    std::filesystem::path resolved(image_path);
    if (resolved.is_relative())
      resolved = std::filesystem::path(config_path).parent_path() / resolved;
    settings->image_path = std::filesystem::weakly_canonical(resolved).string();
    settings->image_enabled = true;
  }
  lua_pop(lua, 1);
  return true;
}

}  // namespace

const WallpaperSettings& WallpaperConfig::for_output(
    const std::string& name) const {
  const auto it = outputs.find(name);
  return it == outputs.end() ? defaults : it->second;
}

bool WallpaperConfigLoader::load_file(const std::string& path,
                                       WallpaperConfig* config,
                                       std::string* error) {
  if (config == nullptr) {
    if (error != nullptr) *error = "configuration output is null";
    return false;
  }
  WallpaperConfig* destination = config;
  WallpaperConfig candidate;
  config = &candidate;
  config->fonts.clear();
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

  const int root = lua_absindex(lua, -1);
  lua_getfield(lua, root, "fonts");
  if (!lua_isnil(lua, -1)) {
    if (!lua_istable(lua, -1)) {
      if (error != nullptr) *error = "fonts must be an array of paths";
      lua_close(lua);
      return false;
    }
    const int fonts_table = lua_absindex(lua, -1);
    const std::size_t font_count = lua_rawlen(lua, fonts_table);
    for (std::size_t index = 1; index <= font_count; ++index) {
      lua_rawgeti(lua, fonts_table, static_cast<lua_Integer>(index));
      if (!lua_isstring(lua, -1)) {
        if (error != nullptr) *error = "fonts must contain path strings";
        lua_close(lua);
        return false;
      }
      const char* font_path = lua_tostring(lua, -1);
      if (font_path == nullptr || font_path[0] == '\0') {
        if (error != nullptr) *error = "font paths must not be empty";
        lua_close(lua);
        return false;
      }
      std::filesystem::path resolved(font_path);
      if (resolved.is_relative())
        resolved = std::filesystem::path(path).parent_path() / resolved;
      config->fonts.push_back(std::filesystem::weakly_canonical(resolved).string());
      lua_pop(lua, 1);
    }
  }
  lua_pop(lua, 1);
  lua_getfield(lua, root, "default");
  if (lua_isnil(lua, -1)) {
    lua_pop(lua, 1);
    if (!read_settings(lua, root, &config->defaults, "default", path, error)) {
      lua_close(lua);
      return false;
    }
  } else {
    if (!lua_istable(lua, -1)) {
      if (error != nullptr) *error = "default must be a table";
      lua_close(lua);
      return false;
    }
    if (!read_settings(lua, -1, &config->defaults, "default", path, error)) {
      lua_close(lua);
      return false;
    }
    lua_pop(lua, 1);
  }

  lua_getfield(lua, root, "outputs");
  if (!lua_isnil(lua, -1)) {
    if (!lua_istable(lua, -1)) {
      if (error != nullptr) *error = "outputs must be a table";
      lua_close(lua);
      return false;
    }
    const int outputs_table = lua_absindex(lua, -1);
    lua_pushnil(lua);
    while (lua_next(lua, outputs_table) != 0) {
      if (!lua_isstring(lua, -2) || !lua_istable(lua, -1)) {
        if (error != nullptr)
          *error = "outputs must map connector names to tables";
        lua_close(lua);
        return false;
      }
      const std::string name = lua_tostring(lua, -2);
      WallpaperSettings settings = config->defaults;
      if (!read_settings(lua, -1, &settings, "outputs." + name, path, error)) {
        lua_close(lua);
        return false;
      }
      config->outputs[name] = std::move(settings);
      lua_pop(lua, 1);
    }
  }
  lua_pop(lua, 1);

  config->plugins.clear();
  lua_getfield(lua, root, "plugins");
  if (!lua_isnil(lua, -1)) {
    if (!lua_istable(lua, -1)) {
      if (error != nullptr) *error = "plugins must be an array of paths";
      lua_close(lua);
      return false;
    }
    const int plugins_table = lua_absindex(lua, -1);
    const std::size_t plugin_count = lua_rawlen(lua, plugins_table);
    for (std::size_t index = 1; index <= plugin_count; ++index) {
      lua_rawgeti(lua, plugins_table, static_cast<lua_Integer>(index));
      PluginSpec plugin;
      if (lua_isstring(lua, -1)) {
        plugin.path = lua_tostring(lua, -1);
      } else if (lua_istable(lua, -1)) {
        const int plugin_table = lua_absindex(lua, -1);
        lua_getfield(lua, plugin_table, "path");
        if (!lua_isstring(lua, -1)) {
          if (error != nullptr) *error = "plugin.path must be a string";
          lua_close(lua);
          return false;
        }
        plugin.path = lua_tostring(lua, -1);
        lua_pop(lua, 1);
        lua_getfield(lua, plugin_table, "settings");
        if (!lua_isnil(lua, -1)) {
          if (!lua_istable(lua, -1)) {
            if (error != nullptr) *error = "plugin.settings must be a table";
            lua_close(lua);
            return false;
          }
          const int settings_table = lua_absindex(lua, -1);
          lua_pushnil(lua);
          while (lua_next(lua, settings_table) != 0) {
            if (!lua_isstring(lua, -2) ||
                (!lua_isstring(lua, -1) && !lua_isnumber(lua, -1) &&
                 !lua_isboolean(lua, -1))) {
              if (error != nullptr)
                *error = "plugin.settings must contain scalar key/value pairs";
              lua_close(lua);
              return false;
            }
            const std::string key = lua_tostring(lua, -2);
            const std::string value = lua_isboolean(lua, -1)
                                          ? (lua_toboolean(lua, -1) ? "true" : "false")
                                          : lua_tostring(lua, -1);
            plugin.settings.emplace(key, value);
            lua_pop(lua, 1);
          }
        }
        lua_pop(lua, 1);
      } else {
        if (error != nullptr)
          *error = "plugins must contain paths or plugin tables";
        lua_close(lua);
        return false;
      }
      if (plugin.path.empty()) {
        if (error != nullptr) *error = "plugin path must not be empty";
        lua_close(lua);
        return false;
      }
      std::filesystem::path resolved(plugin.path);
      if (resolved.is_relative())
        resolved = std::filesystem::path(path).parent_path() / resolved;
      plugin.path = std::filesystem::weakly_canonical(resolved).string();
      config->plugins.push_back(std::move(plugin));
      lua_pop(lua, 1);
    }
  }
  lua_pop(lua, 1);
  lua_close(lua);
  *destination = std::move(candidate);
  return true;
}

}  // namespace lattice::config
