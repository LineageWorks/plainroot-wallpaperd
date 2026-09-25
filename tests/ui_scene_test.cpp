#include "../src/ui/ui_scene.hpp"

#include <cassert>

int main() {
  lattice::ui::Scene scene;
  scene.set_background({0.1F, 0.1F, 0.1F, 1.0F});
  auto& back = scene.root().emplace_child(2);
  lattice::ui::Visual back_visual;
  back_visual.draw_rectangle = true;
  back_visual.rectangle_color = {0.2F, 0.3F, 0.4F, 1.0F};
  back_visual.z_index = 1;
  back.set_visual(back_visual);
  auto& front = scene.root().emplace_child(3);
  lattice::layout::Style front_style;
  front_style.width = 80.0F;
  front_style.height = 30.0F;
  front_style.align = lattice::layout::Alignment::center;
  front.set_style(front_style);
  lattice::ui::Visual front_visual;
  front_visual.draw_rectangle = true;
  front_visual.rectangle_color = {0.8F, 0.2F, 0.1F, 1.0F};
  front_visual.text = "Lattice";
  front_visual.font_size = 18.0F;
  front_visual.z_index = 2;
  front_visual.clip_children = true;
  front.set_visual(front_visual);

  scene.layout({0.0F, 0.0F, 200.0F, 100.0F});
  assert(!scene.damage().empty());
  lattice::render::RenderCommandList commands;
  assert(scene.render(&commands, 7));
  assert(commands.commands().size() == 4);
  assert(commands.commands()[0].type == lattice::render::CommandType::clear_color);
  assert(commands.commands()[1].surface_handle == nullptr);
  assert(commands.commands()[1].color[0] == 0.2F);
  assert(commands.commands()[2].color[0] == 0.8F);
  assert(commands.commands()[3].type == lattice::render::CommandType::text);
  assert(commands.commands()[3].has_clip);
  assert(commands.commands()[2].output_global == 7);

  scene.clear_damage();
  scene.layout({0.0F, 0.0F, 200.0F, 100.0F});
  assert(scene.damage().empty());
  return 0;
}
