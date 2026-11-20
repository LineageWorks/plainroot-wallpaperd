#include "migration.hpp"

#include <plainroot/settings/client.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

namespace {
using plainroot::wallpaperd::migration::Options;
using plainroot::wallpaperd::migration::Plan;

void usage(FILE* stream) {
  std::fprintf(stream,
      "Usage: plainroot-wallpaperd-migrate --config FILE [--apply] [--replace] [--allow-unmapped]\n"
      "\n"
      "Without --apply, reads the constrained Lua config and prints a dry run.\n"
      "--replace       Allow migrated fields to replace edited Settingsd values.\n"
      "--allow-unmapped Continue with representable fields while leaving reported\n"
      "                legacy settings in the unchanged source file.\n");
}

bool parse_options(int argc, char** argv, Options* options) {
  for (int index = 1; index < argc; ++index) {
    const std::string_view arg(argv[index]);
    if (arg == "--help" || arg == "-h") {
      usage(stdout);
      std::exit(0);
    } else if (arg == "--config") {
      if (index + 1 >= argc || !options->config_path.empty()) {
        usage(stderr);
        return false;
      }
      options->config_path = argv[++index];
    } else if (arg == "--apply") {
      options->apply = true;
    } else if (arg == "--replace") {
      options->replace = true;
    } else if (arg == "--allow-unmapped") {
      options->allow_unmapped = true;
    } else {
      std::fprintf(stderr, "unknown argument: %s\n", argv[index]);
      usage(stderr);
      return false;
    }
  }
  if (options->config_path.empty() ||
      ((options->replace || options->allow_unmapped) && !options->apply)) {
    usage(stderr);
    return false;
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  Options options;
  if (!parse_options(argc, argv, &options)) return 2;

  Plan plan;
  plainroot::config::WallpaperConfig config;
  std::string error;
  if (!plainroot::wallpaperd::migration::read_config(
          options, &config, &plan, &error)) {
    std::cerr << "Unable to read legacy configuration: " << error << '\n';
    return 1;
  }

  std::array<char, 512> settings_error{};
  std::unique_ptr<plainroot_settings_client,
                  decltype(&plainroot_settings_client_destroy)> client(
      plainroot_settings_client_create_v1(settings_error.data(),
                                          settings_error.size()),
      plainroot_settings_client_destroy);
  if (client == nullptr) {
    std::cerr << "Settingsd is unavailable: " << settings_error.data() << '\n';
    return 1;
  }

  if (!plainroot::wallpaperd::migration::build_plan(
          config, client.get(), &plan, &error)) {
    std::cerr << "Unable to prepare migration: " << error << '\n';
    return 1;
  }
  plainroot::wallpaperd::migration::print_plan(options, plan);
  if (!options.apply) return 0;
  return plainroot::wallpaperd::migration::apply_plan(client.get(), &plan,
                                                       options) ? 0 : 1;
}
