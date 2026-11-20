#include "wallpaper_config.hpp"

#include <plainroot/config/config.hpp>

#include <cmath>
#include <filesystem>
#include <sstream>

namespace plainroot::config {
namespace {

using plainroot::config::ValueView;

bool is_table(ValueView value) {
  return value.type() == PLAINROOT_CONFIG_VALUE_OBJECT ||
         value.type() == PLAINROOT_CONFIG_VALUE_EMPTY_TABLE;
}

bool read_number(ValueView table, std::string_view name, double minimum,
                 double maximum, double *output, std::string_view context,
                 std::string *error) {
  const auto value = table.get(name);
  if (!value.valid()) return true;
  double number = 0.0;
  if (!value.number(&number) || !std::isfinite(number) || number < minimum ||
      number > maximum) {
    if (error != nullptr) {
      *error = std::string(context) + "." + std::string(name) +
               " must be a finite number between " + std::to_string(minimum) +
               " and " + std::to_string(maximum);
    }
    return false;
  }
  *output = number;
  return true;
}

bool read_settings(ValueView value, WallpaperSettings *settings,
                   const std::string &context, const Document &document,
                   std::string *error) {
  if (!is_table(value)) {
    if (error != nullptr) *error = context + " must be a table";
    return false;
  }
  const auto background = value.get("background");
  if (background.valid()) {
    settings->background_configured = true;
    if (!is_table(background)) {
      if (error != nullptr) *error = context + ".background must be a table";
      return false;
    }
    constexpr std::array<std::string_view, 4> components{"r", "g", "b", "a"};
    for (size_t i = 0; i < components.size(); ++i) {
      double component = settings->clear_color[i];
      if (!read_number(background, components[i], 0.0, 1.0, &component,
                       context + ".background", error)) return false;
      settings->clear_color[i] = static_cast<float>(component);
    }
  }

  const auto reactive = value.get("audio_reactive");
  if (reactive.valid()) {
    if (!reactive.boolean(&settings->audio_reactive)) {
      if (error != nullptr) *error = context + ".audio_reactive must be a boolean";
      return false;
    }
    settings->audio_reactive_configured = true;
  }
  double gain = settings->audio_gain;
  if (!read_number(value, "audio_gain", 0.0, 10.0, &gain, context, error)) return false;
  settings->audio_gain_configured = value.get("audio_gain").valid();
  settings->audio_gain = static_cast<float>(gain);

  const auto image = value.get("image");
  if (image.valid()) {
    settings->image_configured = true;
    if (image.type() == PLAINROOT_CONFIG_VALUE_BOOLEAN) {
      bool enabled = true;
      image.boolean(&enabled);
      if (enabled) {
        if (error != nullptr) *error = context + ".image must be a path string or false";
        return false;
      }
      settings->image_path.clear();
      settings->image_enabled = false;
    } else if (image.type() == PLAINROOT_CONFIG_VALUE_STRING) {
      const std::string path(image.string());
      if (path.empty()) {
        if (error != nullptr) *error = context + ".image must not be empty";
        return false;
      }
      settings->image_path = resolve_path(document, path);
      settings->image_enabled = true;
    } else {
      if (error != nullptr) *error = context + ".image must be a path string or false";
      return false;
    }
  }
  return true;
}

bool read_path_array(ValueView value, const char *name, const Document &document,
                     std::vector<std::string> *paths, std::string *error) {
  value = value.get(name);
  if (!value.valid()) return true;
  if (value.type() != PLAINROOT_CONFIG_VALUE_ARRAY && !is_table(value)) {
    if (error != nullptr) *error = std::string(name) + " must be an array of paths";
    return false;
  }
  for (size_t i = 0; i < value.size(); ++i) {
    const auto item = value.at(i);
    if (item.type() != PLAINROOT_CONFIG_VALUE_STRING || item.string().empty()) {
      if (error != nullptr) *error = std::string(name) + " must contain non-empty path strings";
      return false;
    }
    paths->push_back(resolve_path(document, item.string()));
  }
  return true;
}

bool scalar_string(ValueView value, std::string *output) {
  if (value.type() == PLAINROOT_CONFIG_VALUE_STRING) {
    *output = value.string();
    return true;
  }
  if (value.type() == PLAINROOT_CONFIG_VALUE_BOOLEAN) {
    bool boolean = false;
    value.boolean(&boolean);
    *output = boolean ? "true" : "false";
    return true;
  }
  double number = 0.0;
  if (value.number(&number) && std::isfinite(number)) {
    std::ostringstream stream;
    stream << number;
    *output = stream.str();
    return true;
  }
  return false;
}

bool read_plugins(ValueView root, const Document &document,
                  std::vector<PluginSpec> *plugins, std::string *error) {
  const auto list = root.get("plugins");
  if (!list.valid()) return true;
  if (list.type() != PLAINROOT_CONFIG_VALUE_ARRAY && !is_table(list)) {
    if (error != nullptr) *error = "plugins must be an array of paths or plugin tables";
    return false;
  }
  for (size_t i = 0; i < list.size(); ++i) {
    const auto item = list.at(i);
    PluginSpec plugin;
    if (item.type() == PLAINROOT_CONFIG_VALUE_STRING) {
      plugin.path = item.string();
    } else if (is_table(item)) {
      const auto path = item.get("path");
      if (path.type() != PLAINROOT_CONFIG_VALUE_STRING) {
        if (error != nullptr) *error = "plugins[" + std::to_string(i + 1) + "].path must be a string";
        return false;
      }
      plugin.path = path.string();
      const auto settings = item.get("settings");
      if (settings.valid()) {
        if (!is_table(settings)) {
          if (error != nullptr) *error = "plugins[" + std::to_string(i + 1) + "].settings must be a table";
          return false;
        }
        for (size_t n = 0; n < settings.size(); ++n) {
          const std::string key(settings.key_at(n));
          std::string value_text;
          if (!scalar_string(settings.member_at(n), &value_text)) {
            if (error != nullptr) *error = "plugin settings must contain scalar values";
            return false;
          }
          plugin.settings.emplace(key, std::move(value_text));
        }
      }
    } else {
      if (error != nullptr) *error = "plugins must contain paths or plugin tables";
      return false;
    }
    if (plugin.path.empty()) {
      if (error != nullptr) *error = "plugin path must not be empty";
      return false;
    }
    plugin.path = resolve_path(document, plugin.path);
    plugins->push_back(std::move(plugin));
  }
  return true;
}

}  // namespace

const WallpaperSettings &WallpaperConfig::for_output(const std::string &name) const {
  const auto runtime = runtime_output_overrides.find(name);
  if (runtime != runtime_output_overrides.end()) return runtime->second;
  const auto it = outputs.find(name);
  return it == outputs.end() ? defaults : it->second;
}

bool WallpaperConfigLoader::load_file(const std::string &path,
                                      WallpaperConfig *config,
                                      std::string *error) {
  if (config == nullptr) {
    if (error != nullptr) *error = "configuration output is null";
    return false;
  }
  Document document;
  if (!Document::load_lua(path, &document, error)) return false;
  const auto root = document.root();
  if (!is_table(root)) {
    if (error != nullptr) *error = "configuration must return a table";
    return false;
  }

  WallpaperConfig candidate;
  if (!read_path_array(root, "fonts", document, &candidate.fonts, error) ||
      !read_plugins(root, document, &candidate.plugins, error)) return false;
  const auto defaults = root.get("default");
  if (defaults.valid()) {
    if (!read_settings(defaults, &candidate.defaults, "default", document, error)) return false;
  } else if (!read_settings(root, &candidate.defaults, "default", document, error)) {
    return false;
  }

  const auto outputs = root.get("outputs");
  if (outputs.valid()) {
    if (!is_table(outputs)) {
      if (error != nullptr) *error = "outputs must map connector names to tables";
      return false;
    }
    for (size_t i = 0; i < outputs.size(); ++i) {
      const std::string name(outputs.key_at(i));
      WallpaperSettings settings = candidate.defaults;
      if (!read_settings(outputs.member_at(i), &settings,
                         "outputs[" + name + "]", document, error)) return false;
      candidate.outputs.emplace(name, std::move(settings));
    }
  }
  *config = std::move(candidate);
  if (error != nullptr) error->clear();
  return true;
}

}  // namespace plainroot::config
