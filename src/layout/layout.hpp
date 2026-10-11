#pragma once

#include <memory>
#include <vector>

namespace plainroot::layout {

struct Rect {
  float x = 0.0F;
  float y = 0.0F;
  float width = 0.0F;
  float height = 0.0F;
};

struct Insets {
  float top = 0.0F;
  float right = 0.0F;
  float bottom = 0.0F;
  float left = 0.0F;
};

enum class Direction {
  overlay,
  row,
  column,
};

enum class Alignment {
  start,
  center,
  end,
  stretch,
};

struct Style {
  // Negative dimensions are automatic and consume available space.
  float width = -1.0F;
  float height = -1.0F;
  Insets margin{};
  Insets padding{};
  float spacing = 0.0F;
  Alignment align = Alignment::stretch;
};

class Node final {
 public:
  explicit Node(Direction direction = Direction::overlay, Style style = {});
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;

  Node& emplace_child(Direction direction = Direction::overlay,
                      Style style = {});
  void clear_children();
  void set_direction(Direction direction);
  void set_style(Style style);

  void layout(Rect bounds, std::vector<Rect>* damage = nullptr);
  const Rect& bounds() const { return bounds_; }
  Direction direction() const { return direction_; }
  const Style& style() const { return style_; }
  const std::vector<std::unique_ptr<Node>>& children() const { return children_; }

 private:
  void layout_node(Rect bounds, std::vector<Rect>* damage);
  void append_damage(Rect rect, std::vector<Rect>* damage);

  Direction direction_ = Direction::overlay;
  Style style_{};
  Rect bounds_{};
  bool has_layout_ = false;
  bool dirty_ = true;
  std::vector<Rect> pending_damage_;
  std::vector<std::unique_ptr<Node>> children_;
};

}  // namespace plainroot::layout
