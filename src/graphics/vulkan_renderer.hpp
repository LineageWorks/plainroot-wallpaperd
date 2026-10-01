#pragma once

#include "../assets/image.hpp"
#include "../config/wallpaper_config.hpp"
#include "../scene/scene.hpp"
#include "../wayland/wallpaper_surfaces.hpp"

#include <lattice/gfx/vulkan.h>
#include <lattice/render/render.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace lattice::graphics {

class VulkanRenderer final {
 public:
  VulkanRenderer(wayland::WallpaperSurfaceManager& surfaces,
                 const config::WallpaperConfig& config,
                 const std::map<std::uint32_t, assets::LoadedImage>& images,
                 const std::vector<std::string>& plugin_ids);
  VulkanRenderer(const VulkanRenderer&) = delete;
  VulkanRenderer& operator=(const VulkanRenderer&) = delete;
  ~VulkanRenderer();

  bool initialize(std::string* error);
  void update_scene(const scene::SceneFrame& frame);
  void update_plugin_commands(const render::CommandList& commands);
  bool reconcile(std::string* error);
  bool needs_recreate() const;
  void shutdown();
  bool render_frame(std::string* error);

 private:
  static size_t target_count(void* user_data);
  static int get_target(void* user_data, size_t index,
                        lattice_gfx_vulkan_target_v1* target);
  static int create_surface(void* user_data, VkInstance instance,
                            const lattice_gfx_vulkan_target_v1* target,
                            VkSurfaceKHR* surface);

  wayland::WallpaperSurfaceManager& surfaces_;
  std::vector<lattice_gfx_vulkan_settings_v1> settings_;
  std::vector<lattice_gfx_vulkan_image_v1> image_views_;
  std::vector<const char*> font_paths_;
  std::vector<const char*> plugin_ids_;
  std::vector<const char*> instance_extensions_;
  std::string create_error_;
  std::unique_ptr<lattice_gfx_vulkan_renderer,
                  void (*)(lattice_gfx_vulkan_renderer*)> renderer_;
};

}  // namespace lattice::graphics
