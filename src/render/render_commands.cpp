#include "render_commands.hpp"

#include <algorithm>

namespace lattice::render {

bool RenderCommandList::emit(const RenderCommand& command) {
  if (command.type != CommandType::clear_color) return false;
  if (!std::all_of(command.color.begin(), command.color.end(),
                  [](float value) { return value >= 0.0F && value <= 1.0F; }))
    return false;
  commands_.push_back(command);
  return true;
}

}  // namespace lattice::render
