#pragma once

#include "../config/wallpaper_config.hpp"

#include <plainroot/settings/client.h>

#include <string>
#include <string_view>

namespace plainroot::wallpaperd::settings {

struct WallpaperSnapshot {
  plainroot_settings_wallpaper_state_v1 state{};
  std::string image_path;
  std::string solid_color;
  config::WallpaperSettings render_settings;
};

bool read_wallpaper_snapshot(plainroot_settings_client* client,
                             std::string_view output_name,
                             WallpaperSnapshot* snapshot,
                             std::string* error);

bool same_render_settings(const config::WallpaperSettings& left,
                          const config::WallpaperSettings& right);

}  // namespace plainroot::wallpaperd::settings
