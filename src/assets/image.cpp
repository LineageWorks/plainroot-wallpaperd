#include "image.hpp"

#include <png.h>

#include <cstdio>
#include <limits>
#include <memory>

namespace lattice::assets {

namespace {

struct FileCloser {
  void operator()(FILE* file) const {
    if (file != nullptr) std::fclose(file);
  }
};

}  // namespace

bool load_png(const std::string& path, LoadedImage* image, std::string* error) {
  if (image == nullptr) {
    if (error != nullptr) *error = "image output is null";
    return false;
  }

  std::unique_ptr<FILE, FileCloser> file(std::fopen(path.c_str(), "rb"));
  if (!file) {
    if (error != nullptr) *error = "unable to open image: " + path;
    return false;
  }

  unsigned char signature[8]{};
  if (std::fread(signature, 1, sizeof(signature), file.get()) !=
          sizeof(signature) ||
      png_sig_cmp(signature, 0, sizeof(signature)) != 0) {
    if (error != nullptr) *error = "image is not a PNG file: " + path;
    return false;
  }

  png_struct* reader =
      png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!reader) {
    if (error != nullptr) *error = "unable to initialize PNG reader";
    return false;
  }
  png_info* info = png_create_info_struct(reader);
  if (!info) {
    png_destroy_read_struct(&reader, nullptr, nullptr);
    if (error != nullptr) *error = "unable to initialize PNG metadata";
    return false;
  }
  if (setjmp(png_jmpbuf(reader)) != 0) {
    png_destroy_read_struct(&reader, &info, nullptr);
    if (error != nullptr) *error = "PNG decoding failed: " + path;
    return false;
  }

  png_init_io(reader, file.get());
  png_set_sig_bytes(reader, sizeof(signature));
  png_read_info(reader, info);

  const png_uint_32 width = png_get_image_width(reader, info);
  const png_uint_32 height = png_get_image_height(reader, info);
  const int bit_depth = png_get_bit_depth(reader, info);
  const int color_type = png_get_color_type(reader, info);
  constexpr png_uint_32 max_dimension = 16384;
  constexpr std::uint64_t max_pixels = 64ULL * 1024ULL * 1024ULL;
  if (width == 0 || height == 0 || width > max_dimension ||
      height > max_dimension ||
      static_cast<std::uint64_t>(width) * height > max_pixels) {
    if (error != nullptr) *error = "PNG dimensions are too large";
    return false;
  }

  if (bit_depth == 16) png_set_strip_16(reader);
  if (color_type == PNG_COLOR_TYPE_PALETTE)
    png_set_palette_to_rgb(reader);
  if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
    png_set_expand_gray_1_2_4_to_8(reader);
  if (png_get_valid(reader, info, PNG_INFO_tRNS) != 0)
    png_set_tRNS_to_alpha(reader);
  if (color_type == PNG_COLOR_TYPE_GRAY ||
      color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
    png_set_gray_to_rgb(reader);
  if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY ||
      color_type == PNG_COLOR_TYPE_PALETTE)
    png_set_filler(reader, 0xff, PNG_FILLER_AFTER);
  png_read_update_info(reader, info);

  const png_size_t row_bytes = png_get_rowbytes(reader, info);
  if (row_bytes < static_cast<png_size_t>(width) * 4) {
    if (error != nullptr) *error = "PNG decoder produced an invalid row size";
    return false;
  }
  image->width = width;
  image->height = height;
  image->rgba.resize(static_cast<std::size_t>(width) * height * 4);
  std::vector<png_bytep> rows(height);
  for (png_uint_32 y = 0; y < height; ++y)
    rows[y] = image->rgba.data() + static_cast<std::size_t>(y) * width * 4;
  png_read_image(reader, rows.data());
  png_read_end(reader, nullptr);
  png_destroy_read_struct(&reader, &info, nullptr);
  return true;
}

}  // namespace lattice::assets
