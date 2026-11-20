#include "../src/migrate/migration.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

std::filesystem::path write_config(const std::string& name,
                                   const std::string& contents) {
  const auto directory = std::filesystem::temp_directory_path() /
                         "plainroot-wallpaperd-migration-read-tests";
  std::filesystem::create_directories(directory);
  const auto path = directory / name;
  std::ofstream file(path);
  assert(file);
  file << contents;
  return path;
}

bool has_issue(const plainroot::wallpaperd::migration::Plan& plan,
               const std::string& source) {
  for (const auto& issue : plan.issues)
    if (issue.source == source) return true;
  return false;
}

void test_dry_read_maps_data_without_loading_plugin_paths() {
  const std::string source =
      "return {\n"
      "  default = { image = 'images/default.png', audio_reactive = true, "
      "audio_gain = 2.5 },\n"
      "  outputs = { ['HDMI-A-1'] = { image = false, audio_gain = 1.25 } },\n"
      "  plugins = { '/tmp/plainroot-migration-test-missing-plugin.so' },\n"
      "  fonts = { 'fonts/Primary.ttf' },\n"
      "  unknown_option = 'preserve and report'\n"
      "}\n";
  const auto path = write_config("supported-values.lua", source);

  plainroot::wallpaperd::migration::Options options;
  options.config_path = path.string();
  plainroot::wallpaperd::migration::Plan plan;
  plainroot::config::WallpaperConfig config;
  std::string error;
  assert(plainroot::wallpaperd::migration::read_config(
      options, &config, &plan, &error));
  assert(error.empty());
  assert(config.defaults.image_path ==
         (path.parent_path() / "images/default.png").string());
  assert(config.defaults.audio_reactive);
  assert(config.defaults.audio_gain == 2.5F);
  const auto& output = config.for_output("HDMI-A-1");
  assert(!output.image_enabled);
  assert(output.audio_gain == 1.25F);
  assert(config.plugins.size() == 1);
  assert(config.plugins.front().path ==
         "/tmp/plainroot-migration-test-missing-plugin.so");
  assert(!std::filesystem::exists(config.plugins.front().path));
  assert(config.fonts.front() ==
         (path.parent_path() / "fonts/Primary.ttf").string());
  assert(has_issue(plan, "fonts"));
  assert(has_issue(plan, "config.unknown_option"));
  assert(std::filesystem::exists(path));
  std::ifstream migrated_source(path);
  assert(std::string(std::istreambuf_iterator<char>(migrated_source), {}) ==
         source);
}

void test_invalid_supported_value_fails_without_mutating_destination() {
  const auto path = write_config(
      "invalid-image.lua", "return { default = { image = 42 } }\n");

  plainroot::wallpaperd::migration::Options options;
  options.config_path = path.string();
  plainroot::wallpaperd::migration::Plan plan;
  plainroot::config::WallpaperConfig config;
  config.defaults.audio_gain = 3.0F;
  std::string error;
  assert(!plainroot::wallpaperd::migration::read_config(
      options, &config, &plan, &error));
  assert(error.find("image") != std::string::npos);
  assert(config.defaults.audio_gain == 3.0F);
  assert(plan.issues.empty());
}

}  // namespace

int main() {
  test_dry_read_maps_data_without_loading_plugin_paths();
  test_invalid_supported_value_fails_without_mutating_destination();
  return 0;
}
