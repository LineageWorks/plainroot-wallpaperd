#pragma once

#include "../render/render_commands.hpp"

#include <string>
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
  void* library_ = nullptr;
  void* face_ = nullptr;
};

}  // namespace lattice::text
