#include "wallpaper_state.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <string>

namespace plainroot::wallpaperd::settings {
namespace {

bool parse_color(std::string_view color, std::array<float, 4>* channels) {
  if (channels == nullptr || color.size() != 7 || color.front() != '#')
    return false;
  std::array<float, 4> parsed{0.0F, 0.0F, 0.0F, 1.0F};
  for (std::size_t index = 0; index < 3; ++index) {
    std::uint32_t value = 0;
    const char* first = color.data() + 1 + index * 2;
    const auto result = std::from_chars(first, first + 2, value, 16);
    if (result.ec != std::errc{} || result.ptr != first + 2 || value > 255)
      return false;
    parsed[index] = static_cast<float>(value) / 255.0F;
  }
  *channels = parsed;
  return true;
}

}  // namespace

const WallpaperRenderSettings& WallpaperState::for_output(
    std::string_view output_name) const {
  const auto found = outputs.find(std::string(output_name));
  return found == outputs.end() ? defaults : found->second;
}

bool read_wallpaper_snapshot(plainroot_settings_client* client,
                             std::string_view output_name,
                             WallpaperSnapshot* snapshot,
                             std::string* error) {
  if (client == nullptr || output_name.empty() || snapshot == nullptr) {
    if (error != nullptr) *error = "settings client, output name, or result is null";
    return false;
  }

  std::array<char, 4096> image_path{};
  std::array<char, 32> solid_color{};
  std::array<char, 512> message{};
  plainroot_settings_wallpaper_state_v1 state{};
  state.struct_size = sizeof(state);
  const std::string output(output_name);
  const auto result = plainroot_settings_client_get_wallpaper_state_v1(
      client, output.c_str(), &state, image_path.data(), image_path.size(),
      solid_color.data(), solid_color.size(), message.data(), message.size());
  if (result != PLAINROOT_SETTINGS_RESULT_OK) {
    if (error != nullptr) *error = message.data();
    return false;
  }

  WallpaperRenderSettings settings;
  settings.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
  settings.image_path.clear();
  settings.image_enabled = false;
  settings.audio_reactive = state.audio_reactive_enabled != 0;
  settings.audio_gain = static_cast<float>(state.audio_gain);
  switch (state.assignment_kind) {
    case PLAINROOT_SETTINGS_WALLPAPER_NONE:
      break;
    case PLAINROOT_SETTINGS_WALLPAPER_IMAGE:
      if (image_path[0] == '\0') {
        if (error != nullptr) *error = "image assignment has no saved path";
        return false;
      }
      settings.image_path = image_path.data();
      settings.image_enabled = true;
      break;
    case PLAINROOT_SETTINGS_WALLPAPER_SOLID:
      if (!parse_color(solid_color.data(), &settings.clear_color)) {
        if (error != nullptr) *error = "solid color assignment is malformed";
        return false;
      }
      break;
    default:
      if (error != nullptr) *error = "wallpaper assignment kind is unsupported";
      return false;
  }

  WallpaperSnapshot updated;
  updated.state = state;
  updated.image_path = image_path.data();
  updated.solid_color = solid_color.data();
  updated.render_settings = std::move(settings);
  *snapshot = std::move(updated);
  return true;
}

bool same_render_settings(const WallpaperRenderSettings& left,
                          const WallpaperRenderSettings& right) {
  return left.clear_color == right.clear_color &&
         left.image_path == right.image_path &&
         left.image_enabled == right.image_enabled &&
         left.audio_reactive == right.audio_reactive &&
         left.audio_gain == right.audio_gain;
}

}  // namespace plainroot::wallpaperd::settings
