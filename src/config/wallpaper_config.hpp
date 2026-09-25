#pragma once

#include <array>
#include <map>
#include <string>

namespace lattice::config {

struct WallpaperSettings {
  std::array<float, 4> clear_color{0.025F, 0.035F, 0.06F, 1.0F};
  std::string image_path;
  bool audio_reactive = false;
  float audio_gain = 1.0F;
};

struct WallpaperConfig {
  WallpaperSettings defaults;
  std::map<std::string, WallpaperSettings> outputs;

  const WallpaperSettings& for_output(const std::string& name) const;
};

class WallpaperConfigLoader final {
 public:
  static bool load_file(const std::string& path, WallpaperConfig* config,
                        std::string* error);
};

}  // namespace lattice::config
