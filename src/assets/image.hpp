#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace lattice::assets {

struct LoadedImage {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> rgba;
};

bool load_image(const std::string& path, LoadedImage* image, std::string* error);
bool load_png(const std::string& path, LoadedImage* image, std::string* error);
bool load_jpeg(const std::string& path, LoadedImage* image, std::string* error);

}  // namespace lattice::assets
