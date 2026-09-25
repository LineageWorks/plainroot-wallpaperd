#pragma once

#include "../layout/layout.hpp"
#include "../render/render_commands.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace lattice::ui {

using NodeId = std::uint64_t;

struct Visual {
  bool visible = true;
  bool clip_children = false;
  bool draw_rectangle = false;
  std::array<float, 4> rectangle_color{0.0F, 0.0F, 0.0F, 0.0F};
  std::array<float, 4> text_color{1.0F, 1.0F, 1.0F, 1.0F};
  const char* text = nullptr;
  float font_size = 0.0F;
  std::uint32_t z_index = 0;
};

class Node final {
 public:
  Node(NodeId id, layout::Direction direction = layout::Direction::overlay,
       layout::Style style = {});
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;

  Node& emplace_child(NodeId id,
                      layout::Direction direction = layout::Direction::overlay,
                      layout::Style style = {});
  void clear_children();
  void set_style(layout::Style style);
  void set_visual(Visual visual);

  NodeId id() const { return id_; }
  const layout::Rect& bounds() const { return layout_node_->bounds(); }
  const Visual& visual() const { return visual_; }
  const std::vector<std::unique_ptr<Node>>& children() const { return children_; }

  void layout(layout::Rect bounds, std::vector<layout::Rect>* damage = nullptr);
  bool emit(render::RenderCommandList* commands, std::uint32_t output_global,
            void* surface_handle = nullptr);

 private:
  void collect_visual_damage(std::vector<layout::Rect>* damage);
  bool emit_node(render::RenderCommandList* commands,
                 std::uint32_t output_global, void* surface_handle,
                 const layout::Rect* clip) const;
  bool emit_primitive(render::RenderCommandList* commands,
                      std::uint32_t output_global, void* surface_handle,
                      const layout::Rect* clip) const;

  NodeId id_ = 0;
  layout::Node layout_;
  layout::Node* layout_node_ = nullptr;
  Visual visual_{};
  bool visual_dirty_ = true;
  std::vector<std::unique_ptr<Node>> children_;
};

class Scene final {
 public:
  Scene();
  Scene(const Scene&) = delete;
  Scene& operator=(const Scene&) = delete;

  Node& root() { return root_; }
  void set_background(std::array<float, 4> color);
  void layout(layout::Rect bounds);
  bool render(render::RenderCommandList* commands,
              std::uint32_t output_global = 0,
              void* surface_handle = nullptr);
  const std::vector<layout::Rect>& damage() const { return damage_; }
  void clear_damage() { damage_.clear(); }

 private:
  Node root_;
  std::array<float, 4> background_{0.0F, 0.0F, 0.0F, 0.0F};
  bool background_dirty_ = true;
  std::vector<layout::Rect> damage_;
};

}  // namespace lattice::ui
