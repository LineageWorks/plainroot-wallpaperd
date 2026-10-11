#include "layout.hpp"

#include <algorithm>
#include <cmath>

namespace plainroot::layout {

namespace {

float nonnegative(float value) {
  return std::max(0.0F, value);
}

Rect inset(Rect rect, Insets insets) {
  rect.x += insets.left;
  rect.y += insets.top;
  rect.width = nonnegative(rect.width - insets.left - insets.right);
  rect.height = nonnegative(rect.height - insets.top - insets.bottom);
  return rect;
}

float margin_main(const Insets& margin, bool horizontal) {
  return horizontal ? margin.left + margin.right : margin.top + margin.bottom;
}

float margin_cross(const Insets& margin, bool horizontal) {
  return horizontal ? margin.top + margin.bottom : margin.left + margin.right;
}

float child_position(float start, float available, float size,
                     float before_margin, float after_margin,
                     Alignment alignment) {
  const float occupied = size + before_margin + after_margin;
  const float free = nonnegative(available - occupied);
  const float alignment_offset = alignment == Alignment::center
                                     ? free / 2.0F
                                     : alignment == Alignment::end ? free : 0.0F;
  return start + alignment_offset + before_margin;
}

}  // namespace

Node::Node(Direction direction, Style style)
    : direction_(direction), style_(style) {}

Node& Node::emplace_child(Direction direction, Style style) {
  children_.push_back(std::make_unique<Node>(direction, style));
  dirty_ = true;
  return *children_.back();
}

void Node::clear_children() {
  for (const auto& child : children_)
    if (child->has_layout_) pending_damage_.push_back(child->bounds_);
  children_.clear();
  dirty_ = true;
}

void Node::set_direction(Direction direction) {
  if (direction_ == direction) return;
  direction_ = direction;
  dirty_ = true;
}

void Node::set_style(Style style) {
  style_ = style;
  dirty_ = true;
}

void Node::append_damage(Rect rect, std::vector<Rect>* damage) {
  if (rect.width <= 0.0F || rect.height <= 0.0F) return;
  if (damage != nullptr) damage->push_back(rect);
}

void Node::layout(Rect bounds, std::vector<Rect>* damage) {
  for (const auto& rect : pending_damage_) append_damage(rect, damage);
  pending_damage_.clear();
  layout_node(bounds, damage);
}

void Node::layout_node(Rect bounds, std::vector<Rect>* damage) {
  const bool changed = !has_layout_ || bounds.x != bounds_.x || bounds.y != bounds_.y ||
                       bounds.width != bounds_.width || bounds.height != bounds_.height;
  if (changed || dirty_) {
    if (has_layout_) {
      append_damage({std::min(bounds_.x, bounds.x), std::min(bounds_.y, bounds.y),
                     std::max(bounds_.x + bounds_.width, bounds.x + bounds.width) -
                         std::min(bounds_.x, bounds.x),
                     std::max(bounds_.y + bounds_.height, bounds.y + bounds.height) -
                         std::min(bounds_.y, bounds.y)},
                    damage);
    } else {
      append_damage(bounds, damage);
    }
  }
  bounds_ = bounds;
  has_layout_ = true;
  dirty_ = false;

  const Rect content = inset(bounds, style_.padding);
  if (children_.empty()) return;
  if (direction_ == Direction::overlay) {
    for (auto& child : children_) {
      const auto& style = child->style_;
      const float width = style.width >= 0.0F
                              ? style.width
                              : nonnegative(content.width - style.margin.left - style.margin.right);
      const float height = style.height >= 0.0F
                               ? style.height
                               : nonnegative(content.height - style.margin.top - style.margin.bottom);
      const float x = child_position(content.x, content.width, width,
                                     style.margin.left, style.margin.right,
                                     style.align);
      const float y = child_position(content.y, content.height, height,
                                     style.margin.top, style.margin.bottom,
                                     style.align);
      child->layout_node({x, y, width, height}, damage);
    }
    return;
  }

  const bool horizontal = direction_ == Direction::row;
  const float main_size = horizontal ? content.width : content.height;
  const float cross_size = horizontal ? content.height : content.width;
  float fixed = 0.0F;
  std::size_t flexible = 0;
  for (const auto& child : children_) {
    const auto& style = child->style_;
    const float size = horizontal ? style.width : style.height;
    if (size >= 0.0F) fixed += size;
    else ++flexible;
    fixed += margin_main(style.margin, horizontal);
  }
  fixed += style_.spacing * (children_.size() > 1 ? children_.size() - 1 : 0);
  const float flexible_size = flexible == 0
                                  ? 0.0F
                                  : nonnegative(main_size - fixed) /
                                        static_cast<float>(flexible);
  float cursor = horizontal ? content.x : content.y;
  for (const auto& child : children_) {
    const auto& style = child->style_;
    const float main = (horizontal ? style.width : style.height) >= 0.0F
                           ? (horizontal ? style.width : style.height)
                           : flexible_size;
    const float cross = (horizontal ? style.height : style.width) >= 0.0F
                            ? (horizontal ? style.height : style.width)
                            : nonnegative(cross_size - margin_cross(style.margin, horizontal));
    const float before_main = horizontal ? style.margin.left : style.margin.top;
    const float after_main = horizontal ? style.margin.right : style.margin.bottom;
    const float before_cross = horizontal ? style.margin.top : style.margin.left;
    const float after_cross = horizontal ? style.margin.bottom : style.margin.right;
    const float cross_start = horizontal ? content.y : content.x;
    const float position_cross = child_position(
        cross_start, cross_size, cross, before_cross, after_cross, style.align);
    const Rect child_bounds = horizontal
                                  ? Rect{cursor + before_main, position_cross, main, cross}
                                  : Rect{position_cross, cursor + before_main, cross, main};
    child->layout_node(child_bounds, damage);
    cursor += before_main + main + after_main + style_.spacing;
  }
}

}  // namespace plainroot::layout
