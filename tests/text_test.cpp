#include "../src/text/text_rasterizer.hpp"

#include <cassert>

int main() {
  lattice::text::TextRasterizer rasterizer;
  assert(rasterizer.available());
  lattice::render::RenderCommand command;
  command.type = lattice::render::CommandType::text;
  command.text = "Lattice UI";
  command.font_size = 24.0F;
  command.color = {1.0F, 1.0F, 1.0F, 1.0F};
  command.x = 8.0F;
  command.y = 8.0F;
  std::vector<lattice::render::RenderCommand> first;
  std::vector<lattice::render::RenderCommand> second;
  assert(rasterizer.rasterize(command, &first));
  assert(!first.empty());
  assert(rasterizer.rasterize(command, &second));
  assert(second.size() == first.size());
  return 0;
}
