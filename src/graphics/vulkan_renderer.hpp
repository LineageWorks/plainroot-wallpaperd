#pragma once

#include <plainroot/image/image.hpp>
#include "../scene/scene.hpp"
#include "../settings/wallpaper_state.hpp"
#include "../wayland/wallpaper_surfaces.hpp"

#include <plainroot/gfx/vulkan.h>
#include <plainroot/render/render.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace plainroot::graphics {

class VulkanRenderer final {
 public:
  VulkanRenderer(wayland::WallpaperSurfaceManager& surfaces,
                 const plainroot::wallpaperd::settings::WallpaperState& state,
                 const std::map<std::uint32_t, image::Image>& images);
  VulkanRenderer(const VulkanRenderer&) = delete;
  VulkanRenderer& operator=(const VulkanRenderer&) = delete;
  ~VulkanRenderer();

  bool initialize(std::string* error);
  bool update_scene(const scene::SceneFrame& frame, std::string* error);
  bool update_commands(const render::CommandListV2& commands,
                       std::string* error);
  bool reconcile(std::string* error);
  bool needs_recreate() const;
  void shutdown();
  bool render_frame(std::string* error);
  bool render_frame(std::uint32_t* result_flags, std::string* error);

 private:
  static int target_count(void* user_data, size_t* count);
  static int get_target(void* user_data, size_t index,
                        plainroot_gfx_vulkan_target_v1* target);
  static int create_surface(void* user_data, VkInstance instance,
                            const plainroot_gfx_vulkan_target_v1* target,
                            VkSurfaceKHR* surface);

  wayland::WallpaperSurfaceManager& surfaces_;
  std::vector<plainroot_gfx_vulkan_settings_v1> settings_;
  std::vector<plainroot_gfx_vulkan_image_v1> image_views_;
  std::vector<const char*> instance_extensions_;
  std::string create_error_;
  std::unique_ptr<plainroot_gfx_vulkan_renderer,
                  void (*)(plainroot_gfx_vulkan_renderer*)> renderer_;
};

}  // namespace plainroot::graphics
