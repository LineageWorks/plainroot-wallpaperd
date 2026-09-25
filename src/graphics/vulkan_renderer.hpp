#pragma once

#include "../wayland/wallpaper_surfaces.hpp"
#include "../assets/image.hpp"
#include "../config/wallpaper_config.hpp"
#include "../scene/audio_reactive_scene.hpp"
#include "../render/render_commands.hpp"
#include "../text/text_atlas.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <array>
#include <memory>
#include <string>
#include <vector>
#include <map>

namespace lattice::graphics {

class VulkanRenderer final {
 public:
  VulkanRenderer(wayland::WallpaperSurfaceManager& surfaces,
                 const config::WallpaperConfig& config,
                 const std::map<std::uint32_t, assets::LoadedImage>& images);
  VulkanRenderer(const VulkanRenderer&) = delete;
  VulkanRenderer& operator=(const VulkanRenderer&) = delete;
  ~VulkanRenderer();

  bool initialize(std::string* error);
  void update_configuration(const config::WallpaperConfig& config) {
    config_ = &config;
  }
  void update_scene(const scene::SceneFrame& frame) {
    audio_level_ = frame.audio_level;
  }
  void update_plugin_commands(const render::RenderCommandList& commands);
  bool reconcile(std::string* error);
  void shutdown();
  bool render_frame(std::string* error);

 private:
  struct OutputFrame;

  bool create_instance(std::string* error);
  bool create_surfaces(std::string* error);
  bool create_surface(std::uint32_t global_name, std::string* error);
  bool create_plugin_surface(void* handle, std::uint32_t global_name,
                             wl_surface* surface, std::string* error);
  bool select_device(std::string* error);
  bool create_device(std::string* error);
  bool create_command_pool(std::string* error);
  bool create_output_frames(std::string* error);
  bool create_output_frame(std::uint32_t global_name,
                           VkSurfaceKHR surface, std::string* error);
  bool create_plugin_output_frame(void* handle, std::uint32_t global_name,
                                  VkSurfaceKHR surface, std::string* error);
  bool create_staging_buffer(OutputFrame& output, std::string* error);
  bool create_image_resources(OutputFrame& output, std::string* error);
  bool create_solid_resources(OutputFrame& output, std::string* error);
  bool create_text_resources(OutputFrame& output, std::string* error);
  bool create_text_atlas(std::string* error);
  bool upload_text_atlas(std::string* error);
  bool render_output(OutputFrame& output, std::string* error);
  void destroy_output_frame(OutputFrame& output);
  void fail(std::string* error, const char* operation, VkResult result) const;

  wayland::WallpaperSurfaceManager& surfaces_;
  const config::WallpaperConfig* config_ = nullptr;
  const std::map<std::uint32_t, assets::LoadedImage>& images_;
  VkInstance instance_ = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
  VkDevice device_ = VK_NULL_HANDLE;
  VkQueue queue_ = VK_NULL_HANDLE;
  std::uint32_t queue_family_ = 0;
  VkCommandPool command_pool_ = VK_NULL_HANDLE;
  double audio_level_ = 0.0;
  bool plugin_clear_color_valid_ = false;
  std::array<float, 4> plugin_clear_color_{0.0F, 0.0F, 0.0F, 1.0F};
  std::map<std::uint32_t, std::array<float, 4>> plugin_output_colors_;
  std::map<void*, std::array<float, 4>> plugin_surface_colors_;
  std::vector<render::RenderCommand> plugin_rectangles_;
  std::map<std::uint32_t, std::vector<render::RenderCommand>>
      plugin_output_rectangles_;
  std::map<void*, std::vector<render::RenderCommand>> plugin_surface_rectangles_;
  std::vector<text::TextQuad> plugin_text_quads_;
  std::map<std::uint32_t, std::vector<text::TextQuad>> plugin_output_text_quads_;
  std::map<void*, std::vector<text::TextQuad>> plugin_surface_text_quads_;
  text::TextAtlas text_atlas_;
  VkImage text_atlas_image_ = VK_NULL_HANDLE;
  VkDeviceMemory text_atlas_memory_ = VK_NULL_HANDLE;
  VkImageView text_atlas_view_ = VK_NULL_HANDLE;
  VkSampler text_atlas_sampler_ = VK_NULL_HANDLE;
  VkBuffer text_atlas_staging_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory text_atlas_staging_memory_ = VK_NULL_HANDLE;
  std::uint64_t uploaded_text_atlas_generation_ = 0;
  std::vector<std::unique_ptr<OutputFrame>> outputs_;
};

}  // namespace lattice::graphics
