#include "text_rasterizer.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>

namespace lattice::text {

namespace {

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
  if (face != nullptr)
    hb_font_ = hb_ft_font_create(face, nullptr);
}

TextRasterizer::~TextRasterizer() {
  if (hb_font_ != nullptr) hb_font_destroy(static_cast<hb_font_t*>(hb_font_));
  if (face_ != nullptr) FT_Done_Face(static_cast<FT_Face>(face_));
  if (library_ != nullptr) FT_Done_FreeType(static_cast<FT_Library>(library_));
}

bool TextRasterizer::rasterize(const render::RenderCommand& command,
                               std::vector<render::RenderCommand>* rectangles) const {
  if (face_ == nullptr || hb_font_ == nullptr || rectangles == nullptr ||
      command.text.empty() ||
      command.font_size <= 0.0F)
    return false;
  const auto pixel_size = static_cast<FT_UInt>(command.font_size);
  const std::string cache_key = std::to_string(pixel_size) + ":" + command.text;
  auto text_runs = text_runs_.find(cache_key);
  if (text_runs == text_runs_.end()) {
    auto* face = static_cast<FT_Face>(face_);
    if (FT_Set_Pixel_Sizes(face, 0, pixel_size) != 0) return false;
    auto* hb_font = static_cast<hb_font_t*>(hb_font_);
    hb_font_set_scale(hb_font, static_cast<int>(pixel_size * 64),
                      static_cast<int>(pixel_size * 64));
    hb_buffer_t* buffer = hb_buffer_create();
    hb_buffer_add_utf8(buffer, command.text.c_str(), -1, 0, -1);
    hb_buffer_guess_segment_properties(buffer);
    hb_shape(hb_font, buffer, nullptr, 0);
    const auto* infos = hb_buffer_get_glyph_infos(buffer, nullptr);
    const auto* positions = hb_buffer_get_glyph_positions(buffer, nullptr);
    const unsigned int glyph_count = hb_buffer_get_length(buffer);
    std::vector<CachedRun> runs;
    float pen_x = 0.0F;
    for (unsigned int glyph_index = 0; glyph_index < glyph_count; ++glyph_index) {
      const auto glyph_id = infos[glyph_index].codepoint;
      const auto glyph_key = (static_cast<std::uint64_t>(pixel_size) << 32) | glyph_id;
      auto cached = glyphs_.find(glyph_key);
      if (cached == glyphs_.end()) {
        CachedGlyph glyph;
        if (FT_Load_Glyph(face, glyph_id, FT_LOAD_RENDER) != 0) continue;
        glyph.left = face->glyph->bitmap_left;
        glyph.top = face->glyph->bitmap_top;
        glyph.advance = face->glyph->advance.x;
        glyph.width = face->glyph->bitmap.width;
        glyph.rows = face->glyph->bitmap.rows;
        glyph.bitmap.resize(static_cast<std::size_t>(glyph.width) * glyph.rows);
        for (unsigned int row = 0; row < glyph.rows; ++row) {
          const auto* source = face->glyph->bitmap.buffer + row * face->glyph->bitmap.pitch;
          std::copy(source, source + glyph.width,
                    glyph.bitmap.begin() + row * glyph.width);
        }
        cached = glyphs_.emplace(glyph_key, std::move(glyph)).first;
      }
      const auto& glyph = cached->second;
      for (unsigned int row = 0; row < glyph.rows; ++row) {
        const auto* pixels = glyph.bitmap.data() + row * glyph.width;
        unsigned int column = 0;
        while (column < glyph.width) {
          while (column < glyph.width && pixels[column] == 0) ++column;
          const unsigned int start = column;
          while (column < glyph.width && pixels[column] != 0) ++column;
          if (start == column) continue;
          const unsigned int count = column - start;
          float coverage = 0.0F;
          for (unsigned int value = start; value < column; ++value)
            coverage += static_cast<float>(pixels[value]) / 255.0F;
          coverage /= static_cast<float>(count);
          runs.push_back({pen_x + static_cast<float>(glyph.left + start) +
                              static_cast<float>(positions[glyph_index].x_offset) / 64.0F,
                          static_cast<float>(pixel_size) -
                              static_cast<float>(glyph.top) + row -
                              static_cast<float>(positions[glyph_index].y_offset) / 64.0F,
                          static_cast<float>(count), 1.0F, coverage});
        }
      }
      pen_x += static_cast<float>(positions[glyph_index].x_advance) / 64.0F;
    }
    hb_buffer_destroy(buffer);
    if (text_runs_.size() >= 256) text_runs_.clear();
    text_runs = text_runs_.emplace(cache_key, std::move(runs)).first;
  }
  for (const auto& run : text_runs->second) {
    render::RenderCommand rectangle;
    rectangle.type = render::CommandType::rectangle;
    rectangle.surface_handle = command.surface_handle;
    rectangle.output_global = command.output_global;
    rectangle.x = command.x + run.x;
    rectangle.y = command.y + run.y;
    rectangle.width = run.width;
    rectangle.height = run.height;
    rectangle.color = command.color;
    rectangle.color[3] *= run.coverage;
    rectangles->push_back(rectangle);
  }
  return true;
}

}  // namespace lattice::text
