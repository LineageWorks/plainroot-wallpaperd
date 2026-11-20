#pragma once

#include "../config/wallpaper_config.hpp"

#include <plainroot/settings/client.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace plainroot::wallpaperd::migration {

struct Options {
  std::string config_path;
  bool apply = false;
  bool replace = false;
  bool allow_unmapped = false;
};

struct Issue {
  std::string source;
  std::string message;
};

struct WallpaperChange {
  std::string output;
  plainroot_settings_wallpaper_state_v1 before{};
  plainroot_settings_wallpaper_state_v1 after{};
  std::string before_image;
  std::string before_color;
  std::string after_image;
  std::string after_color;
  std::uint64_t committed_revision = 0;
  bool conflict = false;
  bool changed = false;
};

struct VisualizerChange {
  plainroot_settings_visualizer_state_v1 before{};
  plainroot_settings_visualizer_state_v1 after{};
  std::string before_output;
  std::string before_source_node;
  std::string before_accent;
  std::string after_output;
  std::string after_source_node;
  std::string after_accent;
  std::uint64_t committed_revision = 0;
  bool conflict = false;
  bool changed = false;
};

struct Plan {
  std::vector<WallpaperChange> wallpaper;
  std::unique_ptr<VisualizerChange> visualizer;
  std::vector<Issue> issues;
  std::vector<std::string> notices;
};

bool read_config(const Options& options,
                 plainroot::config::WallpaperConfig* config, Plan* plan,
                 std::string* error);
bool build_plan(const plainroot::config::WallpaperConfig& config,
                plainroot_settings_client* client, Plan* plan,
                std::string* error);
void print_plan(const Options& options, const Plan& plan);
bool apply_plan(plainroot_settings_client* client, Plan* plan,
                const Options& options);

}  // namespace plainroot::wallpaperd::migration
