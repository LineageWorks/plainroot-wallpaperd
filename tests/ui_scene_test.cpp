#include "../src/ui/ui_scene.hpp"

#include <cassert>

int main() {
  plainroot::ui::Scene scene;
  scene.set_background({0.1F, 0.1F, 0.1F, 1.0F});
  auto& back = scene.root().emplace_child(2);
  plainroot::ui::Visual back_visual;
  back_visual.draw_rectangle = true;
  back_visual.rectangle_color = {0.2F, 0.3F, 0.4F, 1.0F};
  back_visual.z_index = 1;
  back.set_visual(back_visual);
  auto& front = scene.root().emplace_child(3);
  plainroot::layout::Style front_style;
  front_style.width = 80.0F;
  front_style.height = 30.0F;
  front_style.align = plainroot::layout::Alignment::center;
  front.set_style(front_style);
  plainroot::ui::Visual front_visual;
  front_visual.draw_rectangle = true;
  front_visual.rectangle_color = {0.8F, 0.2F, 0.1F, 1.0F};
  front_visual.text = "PlainrootDE";
  front_visual.font_size = 18.0F;
  front_visual.z_index = 2;
  front_visual.clip_children = true;
  front.set_visual(front_visual);

  scene.layout({0.0F, 0.0F, 200.0F, 100.0F});
  assert(!scene.damage().empty());
  plainroot::render::CommandList commands;
  assert(scene.render(&commands, 7));
  assert(commands.size() == 4);
  plainroot::render::Command command{};
  assert(commands.get(0, &command));
  assert(command.type == PLAINROOT_RENDER_COMMAND_CLEAR_COLOR);
  assert(commands.get(1, &command));
  assert(command.user_tag == nullptr);
  assert(command.color[0] == 0.2F);
  assert(commands.get(2, &command));
  assert(command.color[0] == 0.8F);
  assert(command.target_id == 7);
  assert(commands.get(3, &command));
  assert(command.type == PLAINROOT_RENDER_COMMAND_TEXT);
  assert(command.has_clip);

  scene.clear_damage();
  scene.layout({0.0F, 0.0F, 200.0F, 100.0F});
  assert(scene.damage().empty());
  return 0;
}
