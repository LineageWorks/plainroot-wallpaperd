#include "../src/config/wallpaper_config.hpp"

#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

std::filesystem::path write_config(const std::string& name,
                                   const std::string& contents) {
  const auto directory = std::filesystem::temp_directory_path() /
                         "plainroot-wallpaperd-config-tests";
  std::filesystem::create_directories(directory);
  const auto path = directory / name;
  std::ofstream file(path);
  assert(file);
  file << contents;
  return path;
}

void test_defaults_and_output_inheritance() {
  const auto path = write_config(
      "inheritance.lua",
      "return {\n"
      "  fonts = { 'fonts/Primary.ttf', 'fonts/Fallback.ttf' },\n"
      "  default = { background = { r = 0.2, g = 0.3, b = 0.4, a = 1 }, "
      "audio_reactive = true, audio_gain = 2 },\n"
      "  plugins = { { path = 'effects/ambient.so', settings = { mode = 'pulse', "
      "gain = 2, enabled = true } } },\n"
      "  outputs = { ['HDMI-A-1'] = { image = 'wallpaper.png', "
      "audio_gain = 4 } }\n"
      "}\n");

  plainroot::config::WallpaperConfig config;
  std::string error;
  assert(plainroot::config::WallpaperConfigLoader::load_file(
      path.string(), &config, &error));
  assert(error.empty());
  assert(config.fonts.size() == 2);
  assert(config.fonts[0] == (path.parent_path() / "fonts/Primary.ttf").string());
  assert(config.fonts[1] == (path.parent_path() / "fonts/Fallback.ttf").string());
  assert(std::abs(config.defaults.clear_color[0] - 0.2F) < 0.001F);
  assert(config.defaults.audio_reactive);
  assert(std::abs(config.defaults.audio_gain - 2.0F) < 0.001F);
  assert(config.plugins.size() == 1);
  assert(config.plugins[0].path ==
         (path.parent_path() / "effects/ambient.so").string());
  assert(config.plugins[0].settings.at("mode") == "pulse");
  assert(config.plugins[0].settings.at("gain") == "2");
  assert(config.plugins[0].settings.at("enabled") == "true");

  const auto& output = config.for_output("HDMI-A-1");
  assert(output.image_path == (path.parent_path() / "wallpaper.png").string());
  assert(output.audio_reactive);
  assert(std::abs(output.audio_gain - 4.0F) < 0.001F);
  assert(&config.for_output("eDP-1") == &config.defaults);
}

void test_invalid_value_is_rejected() {
  const auto path = write_config(
      "invalid.lua",
      "return { default = { audio_gain = 11 } }\n");

  plainroot::config::WallpaperConfig config;
  std::string error;
  assert(!plainroot::config::WallpaperConfigLoader::load_file(
      path.string(), &config, &error));
  assert(error.find("audio_gain") != std::string::npos);
}

void test_failed_load_preserves_previous_config() {
  const auto valid = write_config(
      "valid-preserved.lua",
      "return { default = { audio_gain = 3 }, outputs = "
      "{ ['HDMI-A-1'] = { image = false } } }\n");
  const auto invalid = write_config(
      "invalid-preserved.lua", "return { default = { audio_gain = 99 } }\n");
  plainroot::config::WallpaperConfig config;
  std::string error;
  assert(plainroot::config::WallpaperConfigLoader::load_file(
      valid.string(), &config, &error));
  assert(std::abs(config.defaults.audio_gain - 3.0F) < 0.001F);
  assert(!plainroot::config::WallpaperConfigLoader::load_file(
      invalid.string(), &config, &error));
  assert(std::abs(config.defaults.audio_gain - 3.0F) < 0.001F);
  assert(!config.for_output("HDMI-A-1").image_enabled);
}

void test_output_can_disable_inherited_image() {
  const auto path = write_config(
      "disable-image.lua",
      "return { default = { image = 'wallpaper.png' }, outputs = "
      "{ ['HDMI-A-1'] = { image = false } } }\n");
  plainroot::config::WallpaperConfig config;
  std::string error;
  assert(plainroot::config::WallpaperConfigLoader::load_file(
      path.string(), &config, &error));
  const auto& output = config.for_output("HDMI-A-1");
  assert(!output.image_enabled);
  assert(output.image_path.empty());
}

void test_non_table_is_rejected() {
  const auto path = write_config("not-a-table.lua", "return true\n");

  plainroot::config::WallpaperConfig config;
  std::string error;
  assert(!plainroot::config::WallpaperConfigLoader::load_file(
      path.string(), &config, &error));
  assert(error == "configuration must return a table");
}

}  // namespace

int main() {
  test_defaults_and_output_inheritance();
  test_invalid_value_is_rejected();
  test_output_can_disable_inherited_image();
  test_failed_load_preserves_previous_config();
  test_non_table_is_rejected();
  return 0;
}
