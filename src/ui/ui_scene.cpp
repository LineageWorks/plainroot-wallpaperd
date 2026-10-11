#include "ui_scene.hpp"

#include <algorithm>

namespace plainroot::ui {

namespace {

bool valid_color(const std::array<float, 4>& color) {
  return std::all_of(color.begin(), color.end(), [](float value) {
    return value >= 0.0F && value <= 1.0F;
  });
}

layout::Rect intersect(layout::Rect left, layout::Rect right) {
  const float x = std::max(left.x, right.x);
  const float y = std::max(left.y, right.y);
  const float right_edge = std::min(left.x + left.width, right.x + right.width);
  const float bottom_edge = std::min(left.y + left.height, right.y + right.height);
  return {x, y, std::max(0.0F, right_edge - x),
          std::max(0.0F, bottom_edge - y)};
}

}  // namespace

Node::Node(NodeId id, layout::Direction direction, layout::Style style)
    : id_(id), layout_(direction, style), layout_node_(&layout_) {}

Node& Node::emplace_child(NodeId id, layout::Direction direction,
                          layout::Style style) {
  children_.push_back(std::make_unique<Node>(id, direction, style));
  auto& child_layout = layout_node_->emplace_child(direction, style);
  children_.back()->layout_node_ = &child_layout;
  return *children_.back();
}

void Node::clear_children() {
  layout_node_->clear_children();
  children_.clear();
}

void Node::set_style(layout::Style style) {
  layout_node_->set_style(style);
}

void Node::set_visual(Visual visual) {
  visual_ = visual;
  visual_dirty_ = true;
}

void Node::collect_visual_damage(std::vector<layout::Rect>* damage) {
  if (visual_dirty_ && damage != nullptr) damage->push_back(bounds());
  visual_dirty_ = false;
  for (auto& child : children_) child->collect_visual_damage(damage);
}

void Node::layout(layout::Rect bounds, std::vector<layout::Rect>* damage) {
  layout_node_->layout(bounds, damage);
  collect_visual_damage(damage);
}

bool Node::emit_primitive(render::CommandList* commands,
                          std::uint32_t output_global, void* surface_handle,
                          const layout::Rect* clip) const {
  if (commands == nullptr || !visual_.visible) return true;
  if (!valid_color(visual_.rectangle_color) || !valid_color(visual_.text_color))
    return false;
  if (visual_.draw_rectangle) {
    render::Command rectangle{};
    rectangle.type = PLAINROOT_RENDER_COMMAND_RECTANGLE;
    rectangle.target_id = output_global;
    rectangle.user_tag = surface_handle;
    std::copy(visual_.rectangle_color.begin(), visual_.rectangle_color.end(),
              rectangle.color);
    rectangle.x = bounds().x;
    rectangle.y = bounds().y;
    rectangle.width = bounds().width;
    rectangle.height = bounds().height;
    if (clip != nullptr && clip->width > 0.0F && clip->height > 0.0F) {
      rectangle.has_clip = true;
      rectangle.clip_x = clip->x;
      rectangle.clip_y = clip->y;
      rectangle.clip_width = clip->width;
      rectangle.clip_height = clip->height;
    }
    if (!commands->emit(rectangle)) return false;
  }
  if (visual_.text != nullptr && visual_.text[0] != '\0') {
    render::Command text{};
    text.type = PLAINROOT_RENDER_COMMAND_TEXT;
    text.target_id = output_global;
    text.user_tag = surface_handle;
    std::copy(visual_.text_color.begin(), visual_.text_color.end(), text.color);
    text.x = bounds().x;
    text.y = bounds().y;
    text.text = visual_.text;
    text.font_size = visual_.font_size;
    if (clip != nullptr && clip->width > 0.0F && clip->height > 0.0F) {
      text.has_clip = true;
      text.clip_x = clip->x;
      text.clip_y = clip->y;
      text.clip_width = clip->width;
      text.clip_height = clip->height;
    }
    if (!commands->emit(text)) return false;
  }
  return true;
}

bool Node::emit_node(render::CommandList* commands,
                     std::uint32_t output_global, void* surface_handle,
                     const layout::Rect* clip) const {
  if (!visual_.visible) return true;
  layout::Rect child_clip = bounds();
  const layout::Rect* next_clip = clip;
  if (visual_.clip_children) {
    child_clip = clip != nullptr ? intersect(*clip, child_clip) : child_clip;
    next_clip = &child_clip;
  }
  if (!emit_primitive(commands, output_global, surface_handle, next_clip))
    return false;
  std::vector<const Node*> ordered;
  ordered.reserve(children_.size());
  for (const auto& child : children_) ordered.push_back(child.get());
  std::stable_sort(ordered.begin(), ordered.end(), [](const Node* left,
                                                       const Node* right) {
    return left->visual_.z_index < right->visual_.z_index;
  });
  for (const auto* child : ordered)
    if (!child->emit_node(commands, output_global, surface_handle, next_clip))
      return false;
  return true;
}

bool Node::emit(render::CommandList* commands, std::uint32_t output_global,
                void* surface_handle) {
  return emit_node(commands, output_global, surface_handle, nullptr);
}

Scene::Scene() : root_(1) {}

void Scene::set_background(std::array<float, 4> color) {
  background_ = color;
  background_dirty_ = true;
}

void Scene::layout(layout::Rect bounds) {
  root_.layout(bounds, &damage_);
  if (background_dirty_) damage_.push_back(bounds);
  background_dirty_ = false;
}

bool Scene::render(render::CommandList* commands,
                   std::uint32_t output_global, void* surface_handle) {
  if (commands == nullptr || !valid_color(background_)) return false;
  render::Command background{};
  background.type = PLAINROOT_RENDER_COMMAND_CLEAR_COLOR;
  background.target_id = output_global;
  background.user_tag = surface_handle;
  std::copy(background_.begin(), background_.end(), background.color);
  return commands->emit(background) &&
         root_.emit(commands, output_global, surface_handle);
}

}  // namespace plainroot::ui
