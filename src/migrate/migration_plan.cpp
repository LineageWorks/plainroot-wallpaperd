#include "migration.hpp"

#include <plainroot/config/config.hpp>
#include <plainroot/settings/client.h>
#include <plainroot/wayland/wayland.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace plainroot::wallpaperd::migration {
namespace {

using plainroot::config::ValueView;
bool is_table(ValueView value) {
  return value.type() == PLAINROOT_CONFIG_VALUE_OBJECT ||
         value.type() == PLAINROOT_CONFIG_VALUE_EMPTY_TABLE;
}

bool valid_output_name(std::string_view name) {
  if (name.empty() || name.size() > 255) return false;
  return std::all_of(name.begin(), name.end(), [](unsigned char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
           ch == '.' || ch == ':';
  });
}

void add_issue(Plan* plan, std::string source, std::string message) {
  plan->issues.push_back({std::move(source), std::move(message)});
}

void inspect_unknown_keys(ValueView table,
                          const std::set<std::string_view>& known,
                          std::string_view context, Plan* plan) {
  if (!is_table(table)) return;
  for (std::size_t index = 0; index < table.size(); ++index) {
    const std::string key(table.key_at(index));
    if (!known.contains(key))
      add_issue(plan, std::string(context) + "." + key,
                "this value has no equivalent in typed Settingsd preferences");
  }
}

void inspect_background(ValueView settings, std::string_view context,
                        Plan* plan) {
  const auto background = settings.get("background");
  if (!background.valid() || !is_table(background)) return;
  static const std::set<std::string_view> components{"r", "g", "b", "a"};
  inspect_unknown_keys(background, components,
                       std::string(context) + ".background", plan);
}

void inspect_settings_table(ValueView settings, std::string_view context,
                            Plan* plan) {
  static const std::set<std::string_view> fields{
      "background", "image", "audio_reactive", "audio_gain"};
  inspect_unknown_keys(settings, fields, context, plan);
  inspect_background(settings, context, plan);
}

void inspect_config(const plainroot::config::Document& document, Plan* plan) {
  const auto root = document.root();
  static const std::set<std::string_view> root_fields{
      "default", "outputs", "plugins", "fonts", "background", "image",
      "audio_reactive", "audio_gain"};
  inspect_unknown_keys(root, root_fields, "config", plan);

  const auto defaults = root.get("default");
  if (defaults.valid()) {
    inspect_settings_table(defaults, "default", plan);
    for (const auto key : {"background", "image", "audio_reactive",
                           "audio_gain"}) {
      if (root.get(key).valid())
        add_issue(plan, std::string("config.") + key,
                  "root-level wallpaper fields are ignored when a default table is present");
    }
  } else {
    inspect_background(root, "default", plan);
  }

  const auto outputs = root.get("outputs");
  if (outputs.valid() && is_table(outputs)) {
    for (std::size_t index = 0; index < outputs.size(); ++index) {
      const std::string name(outputs.key_at(index));
      inspect_settings_table(outputs.member_at(index),
                             "outputs[" + name + "]", plan);
    }
  }

  const auto fonts = root.get("fonts");
  if (fonts.valid() && fonts.size() != 0)
    add_issue(plan, "fonts",
              "font registration belongs to the old wallpaperd runtime and is not migrated");
}

bool parse_number(std::string_view text, double* value) {
  if (text.empty() || value == nullptr) return false;
  double parsed = 0.0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(),
                                      parsed, std::chars_format::general);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
      !std::isfinite(parsed))
    return false;
  *value = parsed;
  return true;
}

bool parse_uint(std::string_view text, std::uint32_t* value) {
  if (text.empty() || value == nullptr) return false;
  std::uint32_t parsed = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(),
                                      parsed, 10);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
    return false;
  *value = parsed;
  return true;
}

std::string to_hex_byte(float value) {
  const int channel = static_cast<int>(std::lround(
      std::clamp(static_cast<double>(value), 0.0, 1.0) * 255.0));
  std::ostringstream result;
  result << std::uppercase << std::hex << std::setw(2) << std::setfill('0')
         << channel;
  return result.str();
}

std::string background_color(const plainroot::config::WallpaperSettings& settings) {
  return "#" + to_hex_byte(settings.clear_color[0]) +
         to_hex_byte(settings.clear_color[1]) +
         to_hex_byte(settings.clear_color[2]);
}

std::string assignment_name(std::uint32_t kind) {
  switch (kind) {
    case PLAINROOT_SETTINGS_WALLPAPER_IMAGE: return "image";
    case PLAINROOT_SETTINGS_WALLPAPER_SOLID: return "solid color";
    default: return "unassigned (black)";
  }
}

const char* visualizer_view_name(std::uint32_t view) {
  switch (view) {
    case PLAINROOT_SETTINGS_VISUALIZER_VIEW_BARS: return "bars";
    case PLAINROOT_SETTINGS_VISUALIZER_VIEW_WAVE: return "wave";
    case PLAINROOT_SETTINGS_VISUALIZER_VIEW_WAVE_LINE: return "wave_line";
    case PLAINROOT_SETTINGS_VISUALIZER_VIEW_SPECTRUM_WAVES:
      return "spectrum_waves";
    default: return "unknown";
  }
}

bool read_wallpaper_state(plainroot_settings_client* client,
                          std::string_view output,
                          WallpaperChange* change, std::string* error) {
  std::array<char, 4096> image{};
  std::array<char, 32> color{};
  std::array<char, 512> message{};
  change->before.struct_size = sizeof(change->before);
  const auto result = plainroot_settings_client_get_wallpaper_state_v1(
      client, std::string(output).c_str(), &change->before,
      image.data(), image.size(), color.data(), color.size(),
      message.data(), message.size());
  if (result != PLAINROOT_SETTINGS_RESULT_OK) {
    if (error != nullptr) *error = message.data();
    return false;
  }
  change->before_image = image.data();
  change->before_color = color.data();
  change->after = change->before;
  change->after_image = change->before_image;
  change->after_color = change->before_color;
  change->output = output;
  return true;
}

bool read_visualizer_state(plainroot_settings_client* client,
                           VisualizerChange* change, std::string* error) {
  std::array<char, 512> output{};
  std::array<char, 512> source_node{};
  std::array<char, 32> accent{};
  std::array<char, 512> message{};
  change->before.struct_size = sizeof(change->before);
  const auto result = plainroot_settings_client_get_visualizer_state_v1(
      client, &change->before, output.data(), output.size(), source_node.data(),
      source_node.size(), accent.data(), accent.size(), message.data(),
      message.size());
  if (result != PLAINROOT_SETTINGS_RESULT_OK) {
    if (error != nullptr) *error = message.data();
    return false;
  }
  change->before_output = output.data();
  change->before_source_node = source_node.data();
  change->before_accent = accent.data();
  change->after = change->before;
  change->after_output = change->before_output;
  change->after_source_node = change->before_source_node;
  change->after_accent = change->before_accent;
  return true;
}

std::set<std::string> connected_outputs(std::vector<std::string>* notices) {
  std::set<std::string> outputs;
  plainroot_wayland_display* display = nullptr;
  std::array<char, 512> error{};
  if (!plainroot_wayland_display_create(nullptr, &display, error.data(),
                                        error.size())) {
    notices->push_back(std::string("could not enumerate Wayland outputs: ") +
                       error.data());
    return outputs;
  }
  const std::size_t count = plainroot_wayland_display_output_count(display);
  for (std::size_t index = 0; index < count; ++index) {
    plainroot_wayland_output_v1 output{};
    output.struct_size = sizeof(output);
    if (plainroot_wayland_display_get_output(display, index, &output) &&
        output.name[0] != '\0')
      outputs.emplace(output.name);
  }
  plainroot_wayland_display_destroy(display);
  return outputs;
}

bool get_default_output(plainroot_settings_client* client,
                        std::string* output, std::string* error) {
  std::array<char, 1024> theme{};
  std::array<char, 64> scheme{};
  std::array<char, 512> default_output{};
  std::array<char, 512> message{};
  const auto result = plainroot_settings_client_get_selection_snapshot_v1(
      client, theme.data(), theme.size(), scheme.data(), scheme.size(),
      default_output.data(), default_output.size(), message.data(),
      message.size());
  if (result != PLAINROOT_SETTINGS_RESULT_OK) {
    if (error != nullptr) *error = message.data();
    return false;
  }
  *output = default_output.data();
  return true;
}

bool has_wallpaper_source(const plainroot::config::WallpaperSettings& settings) {
  return settings.background_configured || settings.image_configured ||
         settings.audio_reactive_configured || settings.audio_gain_configured;
}

bool plan_wallpaper(const plainroot::config::WallpaperSettings& settings,
                    WallpaperChange* change, Plan* plan) {
  if (settings.background_configured && settings.clear_color[3] < 0.99999F) {
    add_issue(plan, "outputs[" + change->output + "].background.a",
              "transparent wallpaper colors cannot be represented by the opaque solid-color assignment");
  }

  const bool assignment_configured = settings.image_configured ||
                                     settings.background_configured;
  if (settings.image_configured && settings.image_enabled &&
      !settings.image_path.empty()) {
    if (settings.background_configured) {
      add_issue(plan, "outputs[" + change->output + "]",
                "the configured background is a fallback behind the image and cannot be stored with the single image assignment; the image will be migrated");
    }
    change->after.assignment_kind = PLAINROOT_SETTINGS_WALLPAPER_IMAGE;
    change->after_image = settings.image_path;
    change->after_color.clear();
    std::error_code filesystem_error;
    if (!std::filesystem::exists(settings.image_path, filesystem_error))
      plan->notices.push_back("image does not currently exist: " +
                              settings.image_path);
  } else if (settings.background_configured) {
    if (settings.clear_color[3] >= 0.99999F) {
      change->after.assignment_kind = PLAINROOT_SETTINGS_WALLPAPER_SOLID;
      change->after_image.clear();
      change->after_color = background_color(settings);
    }
  } else if (settings.image_configured && !settings.image_enabled) {
    change->after.assignment_kind = PLAINROOT_SETTINGS_WALLPAPER_NONE;
    change->after_image.clear();
    change->after_color.clear();
  }

  if (settings.audio_reactive_configured)
    change->after.audio_reactive_enabled = settings.audio_reactive ? 1u : 0u;
  if (settings.audio_gain_configured)
    change->after.audio_gain = settings.audio_gain;
  change->changed =
      change->after.assignment_kind != change->before.assignment_kind ||
      change->after.audio_reactive_enabled != change->before.audio_reactive_enabled ||
      change->after.audio_gain != change->before.audio_gain ||
      change->after_image != change->before_image ||
      change->after_color != change->before_color;
  change->conflict = change->changed && change->before.revision != 0;
  if (!assignment_configured && !settings.audio_reactive_configured &&
      !settings.audio_gain_configured)
    return false;
  return true;
}

bool plugin_is_builtin_visualizer(const plainroot::config::PluginSpec& plugin) {
  return std::filesystem::path(plugin.path).filename() ==
         "libplainroot-sound-visualizer.so";
}

void plan_visualizer(const plainroot::config::WallpaperConfig& config,
                     VisualizerChange* change, Plan* plan) {
  const plainroot::config::PluginSpec* visualizer = nullptr;
  for (const auto& plugin : config.plugins) {
    if (!plugin_is_builtin_visualizer(plugin)) {
      add_issue(plan, plugin.path,
                "plugin modules are not loaded or migrated; inspect this module manually");
      continue;
    }
    if (visualizer != nullptr) {
      add_issue(plan, plugin.path,
                "multiple in-process visualizer plugins cannot be represented by one overlay preference set");
      return;
    }
    visualizer = &plugin;
  }
  if (visualizer == nullptr) return;

  std::uint32_t mask = PLAINROOT_SETTINGS_VISUALIZER_FIELD_ENABLED;
  change->after.enabled = 1;
  const auto& settings = visualizer->settings;
  for (const auto& [key, value] : settings) {
    if (key == "output") {
      if (value.empty()) {
        add_issue(plan, "plugins.sound-visualizer.output",
                  "an empty output is not a stable output selection");
        continue;
      }
      change->after_output = value;
      mask |= PLAINROOT_SETTINGS_VISUALIZER_FIELD_OUTPUT;
    } else if (key == "view") {
      std::uint32_t view = PLAINROOT_SETTINGS_VISUALIZER_VIEW_BARS;
      if (value == "bars") view = PLAINROOT_SETTINGS_VISUALIZER_VIEW_BARS;
      else if (value == "wave") view = PLAINROOT_SETTINGS_VISUALIZER_VIEW_WAVE;
      else if (value == "wave_line") view = PLAINROOT_SETTINGS_VISUALIZER_VIEW_WAVE_LINE;
      else if (value == "spectrum_waves")
        view = PLAINROOT_SETTINGS_VISUALIZER_VIEW_SPECTRUM_WAVES;
      else {
        add_issue(plan, "plugins.sound-visualizer.view",
                  "custom or unknown Lua views are not migrated; choose a built-in view after migration");
        continue;
      }
      change->after.view = view;
      mask |= PLAINROOT_SETTINGS_VISUALIZER_FIELD_VIEW;
    } else if (key == "bar_count") {
      std::uint32_t count = 0;
      if (!parse_uint(value, &count) || count < 1 || count > 1024) {
        add_issue(plan, "plugins.sound-visualizer.bar_count",
                  "bar_count must be an integer from 1 to 1024");
        continue;
      }
      change->after.bar_count = count;
      mask |= PLAINROOT_SETTINGS_VISUALIZER_FIELD_BAR_COUNT;
    } else if (key == "gain") {
      double gain = 0.0;
      if (!parse_number(value, &gain) || gain < 0.0 || gain > 10.0) {
        add_issue(plan, "plugins.sound-visualizer.gain",
                  "gain must be finite and from 0 to 10");
        continue;
      }
      change->after.gain = gain;
      mask |= PLAINROOT_SETTINGS_VISUALIZER_FIELD_GAIN;
    } else if (key == "color_r" || key == "color_g" || key == "color_b") {
      continue;
    } else if (key == "color_a") {
      double alpha = 0.0;
      if (!parse_number(value, &alpha) || std::abs(alpha - 1.0) > 0.00001)
        add_issue(plan, "plugins.sound-visualizer.color_a",
                  "the overlay preference model has no alpha channel");
    } else {
      add_issue(plan, "plugins.sound-visualizer." + key,
                "this geometry, analyzer, or custom-view setting is not part of visualizer preference v1");
    }
  }

  const auto red = settings.find("color_r");
  const auto green = settings.find("color_g");
  const auto blue = settings.find("color_b");
  const unsigned color_components = static_cast<unsigned>(red != settings.end()) +
                                    static_cast<unsigned>(green != settings.end()) +
                                    static_cast<unsigned>(blue != settings.end());
  if (color_components != 0 && color_components != 3) {
    add_issue(plan, "plugins.sound-visualizer.color_r/g/b",
              "an explicit accent requires all three RGB channels; the current theme accent will be retained");
  } else if (color_components == 3) {
    double channels[3]{};
    if (!parse_number(red->second, &channels[0]) ||
        !parse_number(green->second, &channels[1]) ||
        !parse_number(blue->second, &channels[2]) ||
        std::any_of(std::begin(channels), std::end(channels),
                    [](double channel) { return channel < 0.0 || channel > 1.0; })) {
      add_issue(plan, "plugins.sound-visualizer.color_r/g/b",
                "RGB channels must be finite numbers from 0 to 1");
    } else {
      const std::string accent = "#" + to_hex_byte(static_cast<float>(channels[0])) +
          to_hex_byte(static_cast<float>(channels[1])) +
          to_hex_byte(static_cast<float>(channels[2]));
      change->after_accent = accent;
      mask |= PLAINROOT_SETTINGS_VISUALIZER_FIELD_ACCENT_COLOR;
    }
  }

  change->after.update_mask = mask;
  const auto& before = change->before;
  const auto& after = change->after;
  change->changed =
      (((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_ENABLED) != 0) &&
       after.enabled != before.enabled) ||
      (((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_OUTPUT) != 0) &&
       change->after_output != change->before_output) ||
      (((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_SOURCE) != 0) &&
       after.source_kind != before.source_kind) ||
      (((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_VIEW) != 0) &&
       after.view != before.view) ||
      (((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_GAIN) != 0) &&
       after.gain != before.gain) ||
      (((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_ACCENT_COLOR) != 0) &&
       change->after_accent != change->before_accent) ||
      (((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_BAR_COUNT) != 0) &&
       after.bar_count != before.bar_count);
  change->conflict = change->changed && before.revision != 0;
}

}  // namespace

bool read_config(const Options& options,
                 plainroot::config::WallpaperConfig* config, Plan* plan,
                 std::string* error) {
  if (!plainroot::config::WallpaperConfigLoader::load_file(
          options.config_path, config, error))
    return false;
  plainroot::config::Document document;
  if (!plainroot::config::Document::load_lua(options.config_path, &document,
                                             error))
    return false;
  inspect_config(document, plan);
  return true;
}

bool build_plan(const plainroot::config::WallpaperConfig& config,
                plainroot_settings_client* client, Plan* plan,
                std::string* error) {
  std::string default_output;
  if (!get_default_output(client, &default_output, error)) return false;

  auto outputs = connected_outputs(&plan->notices);
  if (!default_output.empty()) outputs.insert(default_output);
  for (const auto& [name, unused] : config.outputs) {
    (void)unused;
    outputs.insert(name);
  }

  if ((has_wallpaper_source(config.defaults)) && outputs.empty()) {
    add_issue(plan, "default",
              "default wallpaper settings cannot be mapped because no connected or saved default output is available");
  }

  for (const auto& output : outputs) {
    if (!valid_output_name(output)) {
      add_issue(plan, "outputs[" + output + "]",
                "output name is not accepted by Settingsd");
      continue;
    }
    const auto& settings = config.for_output(output);
    if (!has_wallpaper_source(settings)) continue;
    WallpaperChange change;
    if (!read_wallpaper_state(client, output, &change, error)) return false;
    if (plan_wallpaper(settings, &change, plan))
      plan->wallpaper.push_back(std::move(change));
  }

  const bool has_visualizer = std::any_of(
      config.plugins.begin(), config.plugins.end(), plugin_is_builtin_visualizer);
  if (has_visualizer) {
    plan->visualizer = std::make_unique<VisualizerChange>();
    if (!read_visualizer_state(client, plan->visualizer.get(), error))
      return false;
    plan_visualizer(config, plan->visualizer.get(), plan);
  } else {
    for (const auto& plugin : config.plugins) {
      if (!plugin_is_builtin_visualizer(plugin))
        add_issue(plan, plugin.path,
                  "plugin modules are not loaded or migrated; inspect this module manually");
    }
  }
  return true;
}

}  // namespace plainroot::wallpaperd::migration
