#include "text_rasterizer.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>

namespace lattice::text {

namespace {

std::uint32_t next_codepoint(const std::string& text, std::size_t* index) {
  const auto byte = static_cast<unsigned char>(text[(*index)++]);
  const auto continuation = [&]() {
    if (*index >= text.size()) return 0U;
    return static_cast<unsigned char>(text[(*index)++]) & 0x3fU;
  };
  if (byte < 0x80) return byte;
  if ((byte & 0xe0) == 0xc0) return ((byte & 0x1f) << 6) | continuation();
  if ((byte & 0xf0) == 0xe0) {
    const auto first = continuation();
    const auto second = continuation();
    return ((byte & 0x0f) << 12) | (first << 6) | second;
  }
  if ((byte & 0xf8) == 0xf0) {
    const auto first = continuation();
    const auto second = continuation();
    const auto third = continuation();
    return ((byte & 0x07) << 18) | (first << 12) |
           (second << 6) | third;
  }
  return 0xfffd;
}

}  // namespace

TextRasterizer::TextRasterizer() {
  FT_Library library = nullptr;
  if (FT_Init_FreeType(&library) != 0) return;
  library_ = library;
  static constexpr const char* fonts[] = {
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
  };
  FT_Face face = nullptr;
  for (const char* path : fonts) {
    if (std::filesystem::exists(path) &&
        FT_New_Face(library, path, 0, &face) == 0)
      break;
  }
  face_ = face;
}

TextRasterizer::~TextRasterizer() {
  if (face_ != nullptr) FT_Done_Face(static_cast<FT_Face>(face_));
  if (library_ != nullptr) FT_Done_FreeType(static_cast<FT_Library>(library_));
}

bool TextRasterizer::rasterize(const render::RenderCommand& command,
                               std::vector<render::RenderCommand>* rectangles) const {
  if (face_ == nullptr || rectangles == nullptr || command.text.empty() ||
      command.font_size <= 0.0F)
    return false;
  auto* face = static_cast<FT_Face>(face_);
  if (FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(command.font_size)) != 0)
    return false;
  float pen_x = command.x;
  const float baseline = command.y + command.font_size;
  std::size_t index = 0;
  while (index < command.text.size()) {
    const auto codepoint = next_codepoint(command.text, &index);
    if (FT_Load_Char(face, codepoint, FT_LOAD_RENDER) != 0) continue;
    const auto& glyph = face->glyph;
    const auto& bitmap = glyph->bitmap;
    for (unsigned int row = 0; row < bitmap.rows; ++row) {
      const auto* pixels = bitmap.buffer + row * bitmap.pitch;
      unsigned int column = 0;
      while (column < bitmap.width) {
        while (column < bitmap.width && pixels[column] == 0) ++column;
        const unsigned int start = column;
        while (column < bitmap.width && pixels[column] != 0) ++column;
        if (start == column) continue;
        const unsigned int count = column - start;
        float coverage = 0.0F;
        for (unsigned int value = start; value < column; ++value)
          coverage += static_cast<float>(pixels[value]) / 255.0F;
        coverage /= static_cast<float>(count);
        render::RenderCommand rectangle;
        rectangle.type = render::CommandType::rectangle;
        rectangle.surface_handle = command.surface_handle;
        rectangle.output_global = command.output_global;
        rectangle.x = pen_x + static_cast<float>(glyph->bitmap_left + start);
        rectangle.y = baseline - static_cast<float>(glyph->bitmap_top) + row;
        rectangle.width = static_cast<float>(count);
        rectangle.height = 1.0F;
        rectangle.color = command.color;
        rectangle.color[3] *= coverage;
        rectangles->push_back(rectangle);
      }
    }
    pen_x += static_cast<float>(glyph->advance.x) / 64.0F;
  }
  return true;
}

}  // namespace lattice::text
