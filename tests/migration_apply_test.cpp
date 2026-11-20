#include "../src/migrate/migration.hpp"

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>

struct plainroot_settings_client {
  int unused = 0;
};

namespace {

using plainroot::wallpaperd::migration::Options;
using plainroot::wallpaperd::migration::Plan;
using plainroot::wallpaperd::migration::VisualizerChange;
using plainroot::wallpaperd::migration::WallpaperChange;

plainroot_settings_client fake_client;
std::string wallpaper_color;
std::uint64_t wallpaper_revision = 0;
std::uint64_t visualizer_revision = 0;
std::uint32_t visualizer_enabled = 0;
std::uint32_t wallpaper_apply_calls = 0;
std::uint32_t visualizer_apply_calls = 0;
bool fail_visualizer_apply = false;

void reset_fake_settings() {
  wallpaper_color = "#112233";
  wallpaper_revision = 10;
  visualizer_revision = 20;
  visualizer_enabled = 0;
  wallpaper_apply_calls = 0;
  visualizer_apply_calls = 0;
  fail_visualizer_apply = false;
}

WallpaperChange wallpaper_change() {
  WallpaperChange change;
  change.output = "WAYLAND-1";
  change.before.struct_size = sizeof(change.before);
  change.before.assignment_kind = PLAINROOT_SETTINGS_WALLPAPER_SOLID;
  change.before.revision = wallpaper_revision;
  change.after = change.before;
  change.after_color = "#4080BF";
  change.before_color = wallpaper_color;
  change.changed = true;
  return change;
}

VisualizerChange visualizer_change() {
  VisualizerChange change;
  change.before.struct_size = sizeof(change.before);
  change.before.enabled = 0;
  change.before.revision = visualizer_revision;
  change.after = change.before;
  change.after.update_mask = PLAINROOT_SETTINGS_VISUALIZER_FIELD_ENABLED;
  change.after.enabled = 1;
  change.after_output = "WAYLAND-1";
  change.changed = true;
  return change;
}

bool check(bool condition, const char* message) {
  if (condition) return true;
  std::cerr << "migration apply test failed: " << message << '\n';
  return false;
}

bool conflict_does_not_write() {
  reset_fake_settings();
  Plan plan;
  auto change = wallpaper_change();
  change.conflict = true;
  plan.wallpaper.push_back(std::move(change));

  Options options;
  options.apply = true;
  const bool applied = plainroot::wallpaperd::migration::apply_plan(
      &fake_client, &plan, options);
  return check(!applied, "a conflict without --replace must fail") &&
         check(wallpaper_apply_calls == 0,
               "a conflict must be rejected before the first write") &&
         check(wallpaper_color == "#112233",
               "a conflict must preserve the existing value");
}

bool visualizer_failure_rolls_back_wallpaper() {
  reset_fake_settings();
  fail_visualizer_apply = true;
  Plan plan;
  plan.wallpaper.push_back(wallpaper_change());
  plan.visualizer = std::make_unique<VisualizerChange>(visualizer_change());

  Options options;
  options.apply = true;
  options.replace = true;
  options.allow_unmapped = true;
  const bool applied = plainroot::wallpaperd::migration::apply_plan(
      &fake_client, &plan, options);
  return check(!applied, "a failed visualizer write must fail the migration") &&
         check(visualizer_apply_calls == 1,
               "the injected visualizer failure must be reached") &&
         check(wallpaper_apply_calls == 2,
               "rollback must restore the earlier wallpaper write") &&
         check(wallpaper_color == "#112233",
               "rollback must restore the original wallpaper value") &&
         check(wallpaper_revision == 12,
               "rollback must commit a new revision after the first write") &&
         check(visualizer_enabled == 0,
               "the failed visualizer write must not change its state");
}

}  // namespace

extern "C" plainroot_settings_result_v1
plainroot_settings_client_apply_wallpaper_state_v1(
    plainroot_settings_client* client, const char*,
    const plainroot_settings_wallpaper_state_v1* state, const char*,
    const char* solid_color, std::uint64_t* new_revision, char* error_buffer,
    std::size_t error_buffer_size) {
  if (client != &fake_client || state == nullptr || new_revision == nullptr)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  ++wallpaper_apply_calls;
  if (state->revision != wallpaper_revision) {
    if (error_buffer != nullptr && error_buffer_size > 0)
      std::snprintf(error_buffer, error_buffer_size, "revision conflict");
    return PLAINROOT_SETTINGS_RESULT_CONFLICT;
  }
  wallpaper_color = state->assignment_kind == PLAINROOT_SETTINGS_WALLPAPER_SOLID
                        ? (solid_color == nullptr ? "" : solid_color)
                        : "";
  *new_revision = ++wallpaper_revision;
  return PLAINROOT_SETTINGS_RESULT_OK;
}

extern "C" plainroot_settings_result_v1
plainroot_settings_client_apply_visualizer_state_v1(
    plainroot_settings_client* client,
    const plainroot_settings_visualizer_state_v1* state, const char*,
    const char*, const char*, std::uint64_t* new_revision, char* error_buffer,
    std::size_t error_buffer_size) {
  if (client != &fake_client || state == nullptr || new_revision == nullptr)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  ++visualizer_apply_calls;
  if (fail_visualizer_apply) {
    if (error_buffer != nullptr && error_buffer_size > 0)
      std::snprintf(error_buffer, error_buffer_size,
                    "injected visualizer write failure");
    return PLAINROOT_SETTINGS_RESULT_STORAGE_FAILURE;
  }
  if (state->revision != visualizer_revision) {
    if (error_buffer != nullptr && error_buffer_size > 0)
      std::snprintf(error_buffer, error_buffer_size, "revision conflict");
    return PLAINROOT_SETTINGS_RESULT_CONFLICT;
  }
  visualizer_enabled = state->enabled;
  *new_revision = ++visualizer_revision;
  return PLAINROOT_SETTINGS_RESULT_OK;
}

int main() {
  return conflict_does_not_write() && visualizer_failure_rolls_back_wallpaper()
             ? 0
             : 1;
}
