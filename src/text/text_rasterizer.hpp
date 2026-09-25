#pragma once

#include "../render/render_commands.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace lattice::text {

class TextRasterizer final {
 public:
  TextRasterizer();
  ~TextRasterizer();
  TextRasterizer(const TextRasterizer&) = delete;
  TextRasterizer& operator=(const TextRasterizer&) = delete;

  bool available() const { return face_ != nullptr; }
  bool rasterize(const render::RenderCommand& command,
                 std::vector<render::RenderCommand>* rectangles) const;

 private:
  struct CachedGlyph {
    int left = 0;
    int top = 0;
    int advance = 0;
    unsigned int width = 0;
    unsigned int rows = 0;
    std::vector<unsigned char> bitmap;
  };
  struct CachedRun {
    float x = 0.0F;
    float y = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
    float coverage = 0.0F;
  };

  void* library_ = nullptr;
  void* face_ = nullptr;
  void* hb_font_ = nullptr;
  mutable std::unordered_map<std::uint64_t, CachedGlyph> glyphs_;
  mutable std::unordered_map<std::string, std::vector<CachedRun>> text_runs_;
};

}  // namespace lattice::text
