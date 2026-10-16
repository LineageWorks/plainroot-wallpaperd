#include "vulkan_renderer.hpp"

#include <vulkan/vulkan_wayland.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace plainroot::graphics {
namespace {

void write_error(std::string* error, const char* message) {
  if (error != nullptr) *error = message;
}

plainroot_gfx_vulkan_settings_v1 convert_settings(
    const std::string* name, const config::WallpaperSettings& source) {
  plainroot_gfx_vulkan_settings_v1 result{};
  result.struct_size = sizeof(result);
  result.target_name = name != nullptr ? name->c_str() : nullptr;
  std::copy(source.clear_color.begin(), source.clear_color.end(),
            result.clear_color);
  result.audio_reactive = source.audio_reactive ? 1U : 0U;
  result.audio_gain = source.audio_gain;
  return result;
}

}  // namespace

VulkanRenderer::VulkanRenderer(
    wayland::WallpaperSurfaceManager& surfaces,
    const config::WallpaperConfig& config,
    const std::map<std::uint32_t, image::Image>& images)
    : surfaces_(surfaces),
      renderer_(nullptr, plainroot_gfx_vulkan_renderer_destroy) {
  auto default_settings = convert_settings(nullptr, config.defaults);
  std::map<std::string, plainroot::config::WallpaperSettings> outputs =
      config.outputs;
  for (const auto& [name, setting] : config.runtime_output_overrides)
    outputs[name] = setting;
  settings_.reserve(outputs.size());
  for (const auto& [name, setting] : outputs)
    settings_.push_back(convert_settings(&name, setting));

  image_views_.reserve(images.size());
  for (const auto& [target_id, image] : images) {
    plainroot_gfx_vulkan_image_v1 view{};
    view.struct_size = sizeof(view);
    view.target_id = target_id;
    view.width = image.width();
    view.height = image.height();
    view.rgba = image.rgba();
    view.byte_count = image.byte_count();
    image_views_.push_back(view);
  }
  font_paths_.reserve(config.fonts.size());
  for (const auto& path : config.fonts) font_paths_.push_back(path.c_str());
  instance_extensions_ = {VK_KHR_SURFACE_EXTENSION_NAME,
                          VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME};

  plainroot_gfx_vulkan_options_v1 options{};
  options.struct_size = sizeof(options);
  options.default_settings = default_settings;
  options.settings = settings_.data();
  options.settings_count = settings_.size();
  options.images = image_views_.data();
  options.image_count = image_views_.size();
  options.font_paths = font_paths_.data();
  options.font_count = font_paths_.size();
  options.instance_extensions = instance_extensions_.data();
  options.instance_extension_count = instance_extensions_.size();

  plainroot_gfx_vulkan_surface_provider_v1 provider{};
  provider.struct_size = sizeof(provider);
  provider.user_data = this;
  provider.target_count = target_count;
  provider.get_target = get_target;
  provider.create_surface = create_surface;
  std::array<char, 512> error{};
  renderer_.reset(plainroot_gfx_vulkan_renderer_create(
      &options, &provider, error.data(), error.size()));
  create_error_ = error.data();
}

VulkanRenderer::~VulkanRenderer() { shutdown(); }

bool VulkanRenderer::initialize(std::string* error) {
  if (!renderer_) {
    write_error(error, create_error_.empty() ? "unable to create shared Vulkan renderer"
                                             : create_error_.c_str());
    return false;
  }
  std::array<char, 512> message{};
  if (plainroot_gfx_vulkan_renderer_initialize(renderer_.get(), message.data(),
                                              message.size()))
    return true;
  write_error(error, message.data());
  return false;
}

bool VulkanRenderer::update_scene(const scene::SceneFrame& frame,
                                  std::string* error) {
  if (!renderer_) return false;
  std::array<char, 512> message{};
  if (plainroot_gfx_vulkan_renderer_set_audio_level(
          renderer_.get(), frame.audio_level, message.data(), message.size()))
    return true;
  write_error(error, message.data());
  return false;
}

bool VulkanRenderer::update_commands(
    const render::CommandListV2& commands, std::string* error) {
  if (!renderer_) return false;
  size_t count = 0;
  if (!target_count(this, &count)) {
    write_error(error, "unable to enumerate Vulkan render targets");
    return false;
  }

  for (size_t index = 0; index < count; ++index) {
    plainroot_gfx_vulkan_target_v1 target{};
    target.struct_size = sizeof(target);
    if (!get_target(this, index, &target)) {
      write_error(error, "unable to read Vulkan render target");
      return false;
    }

    render::CommandListV2 target_commands;
    if (!target_commands.valid()) {
      write_error(error, "unable to allocate target render commands");
      return false;
    }
    for (size_t command_index = 0; command_index < commands.size();
         ++command_index) {
      render::CommandV2 command{};
      if (!commands.get(command_index, &command)) {
        write_error(error, "unable to read render command");
        return false;
      }

      const bool matches_target =
          command.base.user_tag != nullptr
              ? command.base.user_tag == target.user_tag
              : target.user_tag == nullptr &&
                    (command.base.target_id == 0 ||
                     command.base.target_id == target.target_id);
      if (matches_target) {
        command.base.target_id = target.target_id;
        command.base.user_tag = target.user_tag;
        if (!target_commands.emit(command)) {
          write_error(error, "unable to copy render command for target");
          return false;
        }
      }
    }

    plainroot_gfx_vulkan_frame_v2 frame{};
    frame.struct_size = sizeof(frame);
    frame.target_id = target.target_id;
    frame.target_generation = target.generation;
    frame.user_tag = target.user_tag;
    frame.scale = 1.0F;
    frame.commands = target_commands.native_handle();
    std::array<char, 512> message{};
    if (!plainroot_gfx_vulkan_renderer_submit_frame_v2(
            renderer_.get(), &frame, message.data(), message.size())) {
      write_error(error, message.data());
      return false;
    }
  }
  return true;
}

bool VulkanRenderer::reconcile(std::string* error) {
  if (!renderer_) return false;
  std::array<char, 512> message{};
  if (plainroot_gfx_vulkan_renderer_reconcile(renderer_.get(), message.data(),
                                             message.size()))
    return true;
  write_error(error, message.data());
  return false;
}

bool VulkanRenderer::needs_recreate() const {
  return renderer_ &&
         plainroot_gfx_vulkan_renderer_needs_recreate(renderer_.get()) != 0;
}

void VulkanRenderer::shutdown() {
  if (renderer_) plainroot_gfx_vulkan_renderer_shutdown(renderer_.get());
}

bool VulkanRenderer::render_frame(std::string* error) {
  if (!renderer_) return false;
  std::array<char, 512> message{};
  if (plainroot_gfx_vulkan_renderer_render_frame(renderer_.get(), message.data(),
                                                message.size()))
    return true;
  write_error(error, message.data());
  return false;
}

int VulkanRenderer::target_count(void* user_data, size_t* count) {
  if (user_data == nullptr || count == nullptr) return 0;
  const auto& surfaces = static_cast<VulkanRenderer*>(user_data)->surfaces_;
  *count = surfaces.surfaces().size() + surfaces.plugin_surfaces().size();
  return 1;
}

int VulkanRenderer::get_target(void* user_data, size_t index,
                               plainroot_gfx_vulkan_target_v1* target) {
  if (target == nullptr || target->struct_size < sizeof(*target)) return 0;
  auto& surfaces = static_cast<VulkanRenderer*>(user_data)->surfaces_;
  const auto regular_count = surfaces.surfaces().size();
  if (index < regular_count) {
    auto item = surfaces.surfaces().begin();
    std::advance(item, static_cast<std::ptrdiff_t>(index));
    target->target_id = item->first;
    target->user_tag = nullptr;
    const auto output = surfaces.outputs().outputs().find(item->first);
    target->target_name = output == surfaces.outputs().outputs().end()
                              ? ""
                              : output->second.name.c_str();
    target->width = item->second.width;
    target->height = item->second.height;
    target->generation = item->second.generation;
    target->flags = (item->second.configured
                         ? static_cast<std::uint32_t>(
                               PLAINROOT_GFX_VULKAN_TARGET_CONFIGURED)
                         : 0U) |
                    (item->second.closed
                         ? static_cast<std::uint32_t>(
                               PLAINROOT_GFX_VULKAN_TARGET_CLOSED)
                         : 0U);
    return 1;
  }
  index -= regular_count;
  if (index >= surfaces.plugin_surfaces().size()) return 0;
  auto item = surfaces.plugin_surfaces().begin();
  std::advance(item, static_cast<std::ptrdiff_t>(index));
  const auto& info = item->second;
  target->target_id = info.output_global_name;
  target->user_tag = info.handle;
  const auto output = surfaces.outputs().outputs().find(info.output_global_name);
  target->target_name = output == surfaces.outputs().outputs().end()
                            ? ""
                            : output->second.name.c_str();
  target->width = info.width;
  target->height = info.height;
  target->generation = surfaces.revision();
  target->flags = static_cast<std::uint32_t>(
                      PLAINROOT_GFX_VULKAN_TARGET_TRANSPARENT) |
                  (info.configured
                       ? static_cast<std::uint32_t>(
                             PLAINROOT_GFX_VULKAN_TARGET_CONFIGURED)
                       : 0U) |
                  (info.closed
                       ? static_cast<std::uint32_t>(
                             PLAINROOT_GFX_VULKAN_TARGET_CLOSED)
                       : 0U);
  return 1;
}

int VulkanRenderer::create_surface(
    void* user_data, VkInstance instance,
    const plainroot_gfx_vulkan_target_v1* target, VkSurfaceKHR* surface) {
  if (target == nullptr || surface == nullptr) return 0;
  auto& manager = static_cast<VulkanRenderer*>(user_data)->surfaces_;
  wl_surface* wayland_surface = nullptr;
  if ((target->flags & PLAINROOT_GFX_VULKAN_TARGET_TRANSPARENT) != 0) {
    const auto plugin = manager.plugin_surfaces().find(target->user_tag);
    if (plugin != manager.plugin_surfaces().end())
      wayland_surface = plugin->second.surface;
  } else {
    wayland_surface =
        manager.surface_object(static_cast<std::uint32_t>(target->target_id));
  }
  if (wayland_surface == nullptr) return 0;
  VkWaylandSurfaceCreateInfoKHR create_info{
      VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR};
  create_info.display = manager.outputs().display();
  create_info.surface = wayland_surface;
  return vkCreateWaylandSurfaceKHR(instance, &create_info, nullptr, surface) ==
                 VK_SUCCESS
             ? 1
             : 0;
}

}  // namespace plainroot::graphics
