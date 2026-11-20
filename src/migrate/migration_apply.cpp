#include "migration.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace plainroot::wallpaperd::migration {
namespace {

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

bool rollback(plainroot_settings_client* client, Plan* plan,
              const std::vector<std::pair<bool, std::size_t>>& applied) {
  bool ok = true;
  std::array<char, 512> error{};
  for (auto it = applied.rbegin(); it != applied.rend(); ++it) {
    if (it->first) {
      auto& change = *plan->visualizer;
      auto state = change.before;
      state.update_mask = PLAINROOT_SETTINGS_VISUALIZER_FIELD_ALL;
      state.revision = change.committed_revision;
      std::uint64_t restored_revision = 0;
      error.fill('\0');
      const auto result = plainroot_settings_client_apply_visualizer_state_v1(
          client, &state, change.before_output.c_str(),
          change.before_source_node.c_str(), change.before_accent.c_str(),
          &restored_revision, error.data(), error.size());
      if (result != PLAINROOT_SETTINGS_RESULT_OK) {
        std::cerr << "Rollback failed for visualizer state: " << error.data()
                  << '\n';
        ok = false;
      }
    } else {
      auto& change = plan->wallpaper[it->second];
      auto state = change.before;
      state.revision = change.committed_revision;
      std::uint64_t restored_revision = 0;
      error.fill('\0');
      const auto result = plainroot_settings_client_apply_wallpaper_state_v1(
          client, change.output.c_str(), &state, change.before_image.c_str(),
          change.before_color.c_str(), &restored_revision, error.data(),
          error.size());
      if (result != PLAINROOT_SETTINGS_RESULT_OK) {
        std::cerr << "Rollback failed for wallpaper " << change.output << ": "
                  << error.data() << '\n';
        ok = false;
      }
    }
  }
  return ok;
}

}  // namespace

void print_plan(const Options& options, const Plan& plan) {
  std::cout << "Configuration: " << options.config_path << '\n'
            << "Mode: " << (options.apply ? "apply" : "dry run") << '\n';
  for (const auto& change : plan.wallpaper) {
    std::cout << "Wallpaper " << change.output << ": "
              << assignment_name(change.before.assignment_kind) << " -> "
              << assignment_name(change.after.assignment_kind);
    if (change.after.assignment_kind == PLAINROOT_SETTINGS_WALLPAPER_IMAGE)
      std::cout << " (" << change.after_image << ')';
    else if (change.after.assignment_kind == PLAINROOT_SETTINGS_WALLPAPER_SOLID)
      std::cout << " (" << change.after_color << ')';
    std::cout << "; reactive=" << (change.after.audio_reactive_enabled ? "on" : "off")
              << ", gain=" << change.after.audio_gain
              << (change.changed ? (change.conflict ? " [existing value]" : " [change]")
                                 : " [unchanged]")
              << '\n';
  }
  if (plan.visualizer != nullptr) {
    const auto& change = *plan.visualizer;
    std::cout << "Visualizer: "
              << (change.before.enabled ? "enabled" : "disabled") << " -> "
              << (change.after.enabled ? "enabled" : "disabled");
    if (change.after.update_mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_OUTPUT)
      std::cout << ", output=" << change.after_output;
    if (change.after.update_mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_VIEW)
      std::cout << ", view=" << visualizer_view_name(change.after.view);
    if (change.after.update_mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_GAIN)
      std::cout << ", gain=" << change.after.gain;
    if (change.after.update_mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_ACCENT_COLOR)
      std::cout << ", accent=" << change.after_accent;
    if (change.after.update_mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_BAR_COUNT)
      std::cout << ", bars=" << change.after.bar_count;
    std::cout << (change.changed ?
        (change.conflict ? " [existing value]" : " [change]") : " [unchanged]")
              << '\n';
  }
  for (const auto& notice : plan.notices)
    std::cout << "Note: " << notice << '\n';
  for (const auto& issue : plan.issues)
    std::cout << "Unmapped " << issue.source << ": " << issue.message << '\n';
  if (!options.apply)
    std::cout << "Dry run complete; Settingsd was not changed.\n";
}
bool apply_plan(plainroot_settings_client* client, Plan* plan,
                const Options& options) {
  const bool conflict = std::any_of(plan->wallpaper.begin(), plan->wallpaper.end(),
      [](const WallpaperChange& change) { return change.conflict; }) ||
      (plan->visualizer != nullptr && plan->visualizer->conflict);
  if (conflict && !options.replace) {
    std::cerr << "Apply stopped: edited Settingsd values exist. Review the dry run, then use --replace to overwrite mapped fields. No settings were changed.\n";
    return false;
  }
  if (!plan->issues.empty() && !options.allow_unmapped) {
    std::cerr << "Apply stopped: the source contains settings this migration cannot represent. Review the report, then use --allow-unmapped to migrate only the supported fields. No settings were changed.\n";
    return false;
  }

  std::vector<std::pair<bool, std::size_t>> applied;
  std::array<char, 512> error{};
  for (std::size_t index = 0; index < plan->wallpaper.size(); ++index) {
    auto& change = plan->wallpaper[index];
    if (!change.changed) continue;
    std::uint64_t revision = 0;
    error.fill('\0');
    const auto result = plainroot_settings_client_apply_wallpaper_state_v1(
        client, change.output.c_str(), &change.after,
        change.after_image.c_str(), change.after_color.c_str(), &revision,
        error.data(), error.size());
    if (result != PLAINROOT_SETTINGS_RESULT_OK) {
      std::cerr << "Could not migrate wallpaper " << change.output << ": "
                << error.data() << '\n';
      if (!rollback(client, plan, applied))
        std::cerr << "Some earlier writes could not be rolled back; inspect Settingsd state before retrying.\n";
      return false;
    }
    change.committed_revision = revision;
    if (revision != change.before.revision)
      applied.emplace_back(false, index);
  }

  if (plan->visualizer != nullptr && plan->visualizer->changed) {
    auto& change = *plan->visualizer;
    std::uint64_t revision = 0;
    error.fill('\0');
    const auto result = plainroot_settings_client_apply_visualizer_state_v1(
        client, &change.after, change.after_output.c_str(),
        change.after_source_node.c_str(), change.after_accent.c_str(),
        &revision, error.data(), error.size());
    if (result != PLAINROOT_SETTINGS_RESULT_OK) {
      std::cerr << "Could not migrate visualizer preferences: " << error.data()
                << '\n';
      if (!rollback(client, plan, applied))
        std::cerr << "Some earlier writes could not be rolled back; inspect Settingsd state before retrying.\n";
      return false;
    }
    change.committed_revision = revision;
    if (revision != change.before.revision) applied.emplace_back(true, 0);
  }
  std::cout << "Migration applied. The source configuration was left unchanged.\n";
  return true;
}

}  // namespace plainroot::wallpaperd::migration
