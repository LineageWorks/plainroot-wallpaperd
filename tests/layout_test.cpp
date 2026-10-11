#include "../src/layout/layout.hpp"

#include <cassert>
#include <cmath>

namespace {

void assert_close(float actual, float expected) {
  assert(std::abs(actual - expected) < 0.001F);
}

void test_row_layout_and_damage() {
  plainroot::layout::Style root_style;
  root_style.padding = {10.0F, 20.0F, 10.0F, 20.0F};
  root_style.spacing = 5.0F;
  plainroot::layout::Node root(plainroot::layout::Direction::row, root_style);
  plainroot::layout::Style fixed;
  fixed.width = 100.0F;
  fixed.height = 40.0F;
  fixed.align = plainroot::layout::Alignment::center;
  auto& first = root.emplace_child(plainroot::layout::Direction::overlay, fixed);
  auto& second = root.emplace_child();
  std::vector<plainroot::layout::Rect> damage;
  root.layout({0.0F, 0.0F, 400.0F, 100.0F}, &damage);
  assert(!damage.empty());
  assert_close(first.bounds().x, 20.0F);
  assert_close(first.bounds().y, 30.0F);
  assert_close(second.bounds().x, 125.0F);
  assert_close(second.bounds().width, 255.0F);
  damage.clear();
  root.layout({0.0F, 0.0F, 400.0F, 100.0F}, &damage);
  assert(damage.empty());
  fixed.width = 140.0F;
  first.set_style(fixed);
  root.layout({0.0F, 0.0F, 400.0F, 100.0F}, &damage);
  assert(!damage.empty());
  assert_close(second.bounds().x, 165.0F);
}

void test_nested_overlay_and_removed_damage() {
  plainroot::layout::Node root;
  auto& overlay = root.emplace_child(plainroot::layout::Direction::overlay);
  plainroot::layout::Style child_style;
  child_style.width = 50.0F;
  child_style.height = 20.0F;
  auto& child = overlay.emplace_child(plainroot::layout::Direction::overlay, child_style);
  std::vector<plainroot::layout::Rect> damage;
  root.layout({0.0F, 0.0F, 200.0F, 100.0F}, &damage);
  assert_close(child.bounds().width, 50.0F);
  damage.clear();
  overlay.clear_children();
  root.layout({0.0F, 0.0F, 200.0F, 100.0F}, &damage);
  assert(!damage.empty());
}

}  // namespace

int main() {
  test_row_layout_and_damage();
  test_nested_overlay_and_removed_damage();
  return 0;
}
