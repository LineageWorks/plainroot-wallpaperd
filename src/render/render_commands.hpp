#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace lattice::render {

enum class CommandType : std::uint32_t {
  clear_color = 1,
};

struct RenderCommand {
  CommandType type = CommandType::clear_color;
  std::uint32_t output_global = 0;
  void* surface_handle = nullptr;
  std::array<float, 4> color{0.0F, 0.0F, 0.0F, 1.0F};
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
