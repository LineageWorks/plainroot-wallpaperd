#include "render_commands.hpp"

#include <algorithm>
#include <cmath>

namespace lattice::render {

bool RenderCommandList::emit(const RenderCommand& command) {
  if (command.type != CommandType::clear_color &&
      command.type != CommandType::rectangle)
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
  commands_.push_back(command);
  return true;
}

}  // namespace lattice::render
