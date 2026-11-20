#pragma once

#include <plainroot/settings/client.h>

#include <array>
#include <map>
#include <string>
#include <string_view>

namespace plainroot::wallpaperd::settings {

struct WallpaperRenderSettings {
  std::array<float, 4> clear_color{0.0F, 0.0F, 0.0F, 1.0F};
  std::string image_path;
  bool image_enabled = false;
  bool audio_reactive = false;
  float audio_gain = 1.0F;
};

struct WallpaperState {
  WallpaperRenderSettings defaults;
  std::map<std::string, WallpaperRenderSettings> outputs;

  const WallpaperRenderSettings& for_output(std::string_view output_name) const;
};

struct WallpaperSnapshot {
  plainroot_settings_wallpaper_state_v1 state{};
  std::string image_path;
  std::string solid_color;
  WallpaperRenderSettings render_settings;
};

bool read_wallpaper_snapshot(plainroot_settings_client* client,
                             std::string_view output_name,
                             WallpaperSnapshot* snapshot,
                             std::string* error);

bool same_render_settings(const WallpaperRenderSettings& left,
                          const WallpaperRenderSettings& right);

}  // namespace plainroot::wallpaperd::settings
