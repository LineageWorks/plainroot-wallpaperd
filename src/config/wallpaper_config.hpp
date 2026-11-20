#pragma once

#include <array>
#include <map>
#include <string>
#include <vector>

namespace plainroot::config {

struct WallpaperSettings {
  std::array<float, 4> clear_color{0.025F, 0.035F, 0.06F, 1.0F};
  std::string image_path;
  bool image_enabled = true;
  bool audio_reactive = false;
  float audio_gain = 1.0F;
  // Preserve which values came from Lua so the migration utility can
  // distinguish an implicit renderer default from an intentional choice.
  bool background_configured = false;
  bool image_configured = false;
  bool audio_reactive_configured = false;
  bool audio_gain_configured = false;
};

struct PluginSpec {
  std::string path;
  std::map<std::string, std::string> settings;
};

struct WallpaperConfig {
  WallpaperSettings defaults;
  std::map<std::string, WallpaperSettings> outputs;
  std::map<std::string, WallpaperSettings> runtime_output_overrides;
  std::vector<PluginSpec> plugins;
  std::vector<std::string> fonts;

  const WallpaperSettings& for_output(const std::string& name) const;
};

class WallpaperConfigLoader final {
 public:
  static bool load_file(const std::string& path, WallpaperConfig* config,
                        std::string* error);
};

}  // namespace plainroot::config
