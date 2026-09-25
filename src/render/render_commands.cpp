#include "render_commands.hpp"

#include <algorithm>
#include <cmath>

namespace lattice::render {

bool RenderCommandList::emit(const RenderCommand& command) {
  if (command.type != CommandType::clear_color &&
      command.type != CommandType::rectangle && command.type != CommandType::text &&
      command.type != CommandType::spectrum_bars)
    return false;
  if (!std::all_of(command.color.begin(), command.color.end(),
                  [](float value) {
                    return std::isfinite(value) && value >= 0.0F && value <= 1.0F;
                  }))
    return false;
  if (command.type == CommandType::rectangle &&
      (!std::isfinite(command.x) || !std::isfinite(command.y) ||
       !std::isfinite(command.width) || !std::isfinite(command.height) ||
       command.width <= 0.0F || command.height <= 0.0F))
    return false;
  if (command.type == CommandType::spectrum_bars &&
      (!std::isfinite(command.x) || !std::isfinite(command.y) ||
       !std::isfinite(command.width) || !std::isfinite(command.height) ||
       command.width <= 0.0F || command.height <= 0.0F ||
       command.bar_count == 0 || command.spectrum.size() < command.bar_count ||
       !std::isfinite(command.bar_gap) || command.bar_gap < 0.0F ||
       !std::isfinite(command.corner_radius) || command.corner_radius < 0.0F))
    return false;
  if (command.type == CommandType::text &&
      (command.text.empty() || command.text.size() > 4096 ||
       !std::isfinite(command.x) || !std::isfinite(command.y) ||
       !std::isfinite(command.font_size) || command.font_size < 1.0F ||
       command.font_size > 512.0F))
    return false;
  if (command.has_clip &&
      (!std::isfinite(command.clip_x) || !std::isfinite(command.clip_y) ||
       !std::isfinite(command.clip_width) || !std::isfinite(command.clip_height) ||
       command.clip_width <= 0.0F || command.clip_height <= 0.0F))
    return false;
  commands_.push_back(command);
  return true;
}

}  // namespace lattice::render
