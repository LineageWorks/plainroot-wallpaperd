#include "render_commands.hpp"

#include <algorithm>

namespace lattice::render {

bool RenderCommandList::emit(const RenderCommand& command) {
  if (command.spectrum.size() > UINT32_MAX) return false;
  lattice_render_command_v1 abi_command{};
  abi_command.struct_size = sizeof(abi_command);
  abi_command.type = static_cast<std::uint32_t>(command.type);
  std::copy(command.color.begin(), command.color.end(), abi_command.color);
  abi_command.x = command.x;
  abi_command.y = command.y;
  abi_command.width = command.width;
  abi_command.height = command.height;
  abi_command.text = command.text.c_str();
  abi_command.font_size = command.font_size;
  abi_command.has_clip = command.has_clip ? 1u : 0u;
  abi_command.clip_x = command.clip_x;
  abi_command.clip_y = command.clip_y;
  abi_command.clip_width = command.clip_width;
  abi_command.clip_height = command.clip_height;
  abi_command.bar_count = command.bar_count;
  abi_command.bar_channel = command.bar_channel;
  abi_command.bar_gap = command.bar_gap;
  abi_command.corner_radius = command.corner_radius;
  abi_command.spectrum = command.spectrum.data();
  abi_command.spectrum_count = static_cast<std::uint32_t>(command.spectrum.size());
  if (!lattice_render_command_validate_v1(&abi_command)) return false;
  commands_.push_back(command);
  return true;
}

}  // namespace lattice::render
