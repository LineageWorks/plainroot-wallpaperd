#pragma once

#include <array>
#include <string>

namespace lattice::config {

struct WallpaperConfig {
  std::array<float, 4> clear_color{0.025F, 0.035F, 0.06F, 1.0F};
};

class WallpaperConfigLoader final {
 public:
  static bool load_file(const std::string& path, WallpaperConfig* config,
                        std::string* error);
};

}  // namespace lattice::config
