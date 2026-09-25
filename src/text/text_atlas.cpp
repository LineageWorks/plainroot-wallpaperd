#include "text_atlas.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb.h>

#include <algorithm>
#include <filesystem>

namespace lattice::text {

TextAtlas::TextAtlas()
    : pixels_(static_cast<std::size_t>(width) * height * 4, 0) {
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
  if (face_ != nullptr) hb_font_ = hb_ft_font_create(face, nullptr);
}

TextAtlas::~TextAtlas() {
  if (hb_font_ != nullptr) hb_font_destroy(static_cast<hb_font_t*>(hb_font_));
  if (face_ != nullptr) FT_Done_Face(static_cast<FT_Face>(face_));
  if (library_ != nullptr) FT_Done_FreeType(static_cast<FT_Library>(library_));
}

bool TextAtlas::ensure_glyph(std::uint32_t size, std::uint32_t glyph_id,
                             Glyph* result) {
  const auto key = (static_cast<std::uint64_t>(size) << 32) | glyph_id;
  const auto found = glyphs_.find(key);
  if (found != glyphs_.end()) {
    *result = found->second;
    return true;
  }
  auto* face = static_cast<FT_Face>(face_);
  if (FT_Set_Pixel_Sizes(face, 0, size) != 0 ||
      FT_Load_Glyph(face, glyph_id, FT_LOAD_RENDER) != 0)
    return false;
  const auto& bitmap = face->glyph->bitmap;
  if (bitmap.width + 2 > width || bitmap.rows + 2 > height) return false;
  if (pack_x_ + bitmap.width + 1 > width) {
    pack_x_ = 1;
    pack_y_ += pack_row_height_ + 1;
    pack_row_height_ = 0;
  }
  if (pack_y_ + bitmap.rows + 1 > height) return false;
  Glyph glyph;
  glyph.left = face->glyph->bitmap_left;
  glyph.top = face->glyph->bitmap_top;
  glyph.width = bitmap.width;
  glyph.rows = bitmap.rows;
  glyph.u0 = static_cast<float>(pack_x_) / width;
  glyph.v0 = static_cast<float>(pack_y_) / height;
  glyph.u1 = static_cast<float>(pack_x_ + bitmap.width) / width;
  glyph.v1 = static_cast<float>(pack_y_ + bitmap.rows) / height;
  for (unsigned int row = 0; row < bitmap.rows; ++row) {
    const auto* source = bitmap.buffer + row * bitmap.pitch;
    auto* target = pixels_.data() +
                   (static_cast<std::size_t>(pack_y_ + row) * width + pack_x_) * 4;
    for (unsigned int column = 0; column < bitmap.width; ++column) {
      target[column * 4 + 0] = 255;
      target[column * 4 + 1] = 255;
      target[column * 4 + 2] = 255;
      target[column * 4 + 3] = source[column];
    }
  }
  pack_x_ += bitmap.width + 1;
  pack_row_height_ = std::max(pack_row_height_, bitmap.rows);
  ++generation_;
  *result = glyph;
  glyphs_.emplace(key, glyph);
  return true;
}

bool TextAtlas::layout(const render::RenderCommand& command,
                       std::vector<TextQuad>* quads) {
  if (!available() || quads == nullptr || command.text.empty() ||
      command.font_size < 1.0F || command.font_size > 512.0F)
    return false;
  const auto size = static_cast<std::uint32_t>(command.font_size);
  auto* hb_font = static_cast<hb_font_t*>(hb_font_);
  hb_font_set_scale(hb_font, static_cast<int>(size * 64),
                    static_cast<int>(size * 64));
  hb_buffer_t* buffer = hb_buffer_create();
  hb_buffer_add_utf8(buffer, command.text.c_str(), -1, 0, -1);
  hb_buffer_guess_segment_properties(buffer);
  hb_shape(hb_font, buffer, nullptr, 0);
  const auto* infos = hb_buffer_get_glyph_infos(buffer, nullptr);
  const auto* positions = hb_buffer_get_glyph_positions(buffer, nullptr);
  const auto glyph_count = hb_buffer_get_length(buffer);
  float pen_x = command.x;
  const float baseline = command.y + command.font_size;
  for (unsigned int index = 0; index < glyph_count; ++index) {
    Glyph glyph;
    if (!ensure_glyph(size, infos[index].codepoint, &glyph)) continue;
    if (glyph.width != 0 && glyph.rows != 0) {
      TextQuad quad;
      quad.x = pen_x + glyph.left + positions[index].x_offset / 64.0F;
      quad.y = baseline - glyph.top - positions[index].y_offset / 64.0F;
      quad.width = static_cast<float>(glyph.width);
      quad.height = static_cast<float>(glyph.rows);
      quad.uv = {glyph.u0, glyph.v0, glyph.u1, glyph.v1};
      quad.color = command.color;
      quad.has_clip = command.has_clip;
      quad.clip_x = command.clip_x;
      quad.clip_y = command.clip_y;
      quad.clip_width = command.clip_width;
      quad.clip_height = command.clip_height;
      quads->push_back(quad);
    }
    pen_x += positions[index].x_advance / 64.0F;
  }
  hb_buffer_destroy(buffer);
  return true;
}

}  // namespace lattice::text
