#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <lattice/render/render.h>

namespace lattice::render {

enum class CommandType : std::uint32_t {
  clear_color = 1,
  rectangle = 2,
  text = 3,
  spectrum_bars = 4,
};

struct RenderCommand {
  CommandType type = CommandType::clear_color;
  std::uint32_t output_global = 0;
  void* surface_handle = nullptr;
  std::array<float, 4> color{0.0F, 0.0F, 0.0F, 1.0F};
  float x = 0.0F;
  float y = 0.0F;
  float width = 0.0F;
  float height = 0.0F;
  std::string text;
  float font_size = 0.0F;
  bool has_clip = false;
  float clip_x = 0.0F;
  float clip_y = 0.0F;
  float clip_width = 0.0F;
  float clip_height = 0.0F;
  std::uint32_t bar_count = 0;
  std::uint32_t bar_channel = 0;
  float bar_gap = 0.0F;
  float corner_radius = 0.0F;
  std::vector<double> spectrum;
};

class RenderCommandList final {
 public:
  bool emit(const RenderCommand& command);
  void clear() { commands_.clear(); }
  const std::vector<RenderCommand>& commands() const { return commands_; }

 private:
  std::vector<RenderCommand> commands_;
};

}  // namespace lattice::render
