#include "vulkan_renderer.hpp"

#include <vulkan/vulkan_wayland.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <limits>
#include <sstream>

namespace lattice::graphics {

struct DamageRegion {
  bool valid = false;
  float left = 0.0F;
  float top = 0.0F;
  float right = 0.0F;
  float bottom = 0.0F;
};

struct VulkanRenderer::OutputFrame {
  std::uint32_t global_name = 0;
  void* plugin_handle = nullptr;
  bool plugin_surface = false;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent2D extent{};
  std::vector<VkImage> images;
  std::vector<bool> initialized;
  VkCommandBuffer command_buffer = VK_NULL_HANDLE;
  VkSemaphore image_available = VK_NULL_HANDLE;
  VkSemaphore render_finished = VK_NULL_HANDLE;
  VkFence in_flight = VK_NULL_HANDLE;
  VkBuffer staging_buffer = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
  std::uint64_t surface_generation = 0;
  VkImage texture = VK_NULL_HANDLE;
  VkDeviceMemory texture_memory = VK_NULL_HANDLE;
  VkImageView texture_view = VK_NULL_HANDLE;
  VkSampler texture_sampler = VK_NULL_HANDLE;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkPipelineLayout solid_pipeline_layout = VK_NULL_HANDLE;
  VkPipeline solid_pipeline = VK_NULL_HANDLE;
  VkPipelineLayout text_pipeline_layout = VK_NULL_HANDLE;
  VkPipeline text_pipeline = VK_NULL_HANDLE;
  VkDescriptorSetLayout text_descriptor_set_layout = VK_NULL_HANDLE;
  VkDescriptorPool text_descriptor_pool = VK_NULL_HANDLE;
  VkDescriptorSet text_descriptor_set = VK_NULL_HANDLE;
  VkDescriptorSetLayout descriptor_set_layout = VK_NULL_HANDLE;
  VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
  VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
  std::vector<VkImageView> swapchain_views;
  std::vector<VkFramebuffer> framebuffers;
  // xy: center-crop scale, z: scene brightness, w: reserved.
  std::array<float, 4> scene_parameters{1.0F, 1.0F, 1.0F, 0.0F};
  bool texture_uploaded = false;
  bool dirty = true;
  bool frame_submitted = false;
  DamageRegion damage{};
  std::array<float, 4> clear_color{0.025F, 0.035F, 0.06F, 1.0F};
  bool audio_reactive = false;
  float audio_gain = 1.0F;
  const assets::LoadedImage* image = nullptr;
};

namespace {

const char* result_name(VkResult result) {
  switch (result) {
    case VK_SUCCESS: return "success";
    case VK_NOT_READY: return "not ready";
    case VK_TIMEOUT: return "timeout";
    case VK_ERROR_INITIALIZATION_FAILED: return "initialization failed";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "extension not present";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "feature not present";
    case VK_ERROR_OUT_OF_DATE_KHR: return "out of date";
    case VK_SUBOPTIMAL_KHR: return "suboptimal";
    default: return "unknown Vulkan error";
  }
}

bool has_device_extension(VkPhysicalDevice device, const char* wanted) {
  std::uint32_t count = 0;
  if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) !=
      VK_SUCCESS)
    return false;
  std::vector<VkExtensionProperties> extensions(count);
  if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count,
                                           extensions.data()) != VK_SUCCESS)
    return false;
  return std::any_of(extensions.begin(), extensions.end(),
                     [wanted](const VkExtensionProperties& extension) {
                       return std::strcmp(extension.extensionName, wanted) == 0;
                     });
}

VkSurfaceFormatKHR choose_format(const std::vector<VkSurfaceFormatKHR>& formats) {
  for (const auto& format : formats) {
    if (format.format == VK_FORMAT_B8G8R8A8_UNORM &&
        format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
      return format;
  }
  return formats.front();
}

std::uint32_t find_memory_type(VkPhysicalDevice physical_device,
                               std::uint32_t type_bits,
                               VkMemoryPropertyFlags properties) {
  VkPhysicalDeviceMemoryProperties memory_properties{};
  vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
  for (std::uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i) {
    if ((type_bits & (1u << i)) != 0 &&
        (memory_properties.memoryTypes[i].propertyFlags & properties) ==
            properties)
      return i;
  }
  return std::numeric_limits<std::uint32_t>::max();
}

VkCompositeAlphaFlagBitsKHR choose_composite_alpha(
    VkCompositeAlphaFlagsKHR supported, bool transparent) {
  constexpr std::array<VkCompositeAlphaFlagBitsKHR, 3> transparent_choices = {
      VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
      VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
      VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
  };
  constexpr std::array<VkCompositeAlphaFlagBitsKHR, 1> opaque_choices = {
      VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR};
  if (transparent) {
    for (const auto choice : transparent_choices)
      if ((supported & choice) != 0) return choice;
  } else if ((supported & opaque_choices[0]) != 0) {
    return opaque_choices[0];
  }
  return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

bool read_shader(const char* name, std::vector<std::uint32_t>* code,
                std::string* error) {
  std::vector<std::filesystem::path> candidates;
  std::error_code filesystem_error;
  const auto executable = std::filesystem::read_symlink(
      "/proc/self/exe", filesystem_error);
  if (!filesystem_error) candidates.push_back(executable.parent_path() / "shaders" / name);
  candidates.push_back(std::filesystem::current_path() / "shaders" / name);
  candidates.emplace_back(std::filesystem::path(LATTICE_WALLPAPERD_SHADER_DIR) /
                          name);
  for (const auto& path : candidates) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) continue;
    const auto size = file.tellg();
    if (size <= 0 || size % static_cast<std::streamoff>(sizeof(std::uint32_t)) != 0)
      continue;
    code->resize(static_cast<std::size_t>(size) / sizeof(std::uint32_t));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code->data()), size);
    if (file) return true;
  }
  if (error != nullptr) *error = "unable to find Vulkan shader: " + std::string(name);
  return false;
}

bool render_command_equal(const render::RenderCommand& left,
                          const render::RenderCommand& right) {
  return left.type == right.type && left.output_global == right.output_global &&
         left.surface_handle == right.surface_handle && left.color == right.color &&
         left.x == right.x && left.y == right.y && left.width == right.width &&
         left.height == right.height && left.text == right.text &&
         left.font_size == right.font_size && left.has_clip == right.has_clip &&
         left.clip_x == right.clip_x && left.clip_y == right.clip_y &&
         left.clip_width == right.clip_width && left.clip_height == right.clip_height &&
         left.bar_count == right.bar_count && left.bar_channel == right.bar_channel &&
         left.bar_gap == right.bar_gap && left.corner_radius == right.corner_radius &&
         left.spectrum == right.spectrum;
}

bool render_commands_equal(const std::vector<render::RenderCommand>& left,
                           const std::vector<render::RenderCommand>& right) {
  if (left.size() != right.size()) return false;
  return std::equal(left.begin(), left.end(), right.begin(), render_command_equal);
}

template <typename Output>
void mark_full_damage(Output& output) {
  output.dirty = true;
  output.damage = {true, 0.0F, 0.0F, static_cast<float>(output.extent.width),
                   static_cast<float>(output.extent.height)};
}

template <typename Output>
void union_damage(Output& output, float left, float top, float right,
                  float bottom) {
  if (right <= left || bottom <= top) return;
  if (!output.damage.valid) {
    output.damage = {true, left, top, right, bottom};
  } else {
    output.damage.left = std::min(output.damage.left, left);
    output.damage.top = std::min(output.damage.top, top);
    output.damage.right = std::max(output.damage.right, right);
    output.damage.bottom = std::max(output.damage.bottom, bottom);
  }
  output.dirty = true;
}

template <typename Output>
bool command_targets_output(const render::RenderCommand& command,
                            const Output& output) {
  if (command.surface_handle != nullptr)
    return output.plugin_handle == command.surface_handle;
  if (output.plugin_handle != nullptr) return false;
  return command.output_global == 0 || command.output_global == output.global_name;
}

template <typename Output>
void mark_command_damage(const render::RenderCommand& command, Output& output) {
  if (!command_targets_output(command, output)) return;
  if (command.type == render::CommandType::clear_color) {
    mark_full_damage(output);
    return;
  }
  if (command.type == render::CommandType::text) {
    if (command.has_clip)
      union_damage(output, command.clip_x, command.clip_y,
                   command.clip_x + command.clip_width,
                   command.clip_y + command.clip_height);
    else
      mark_full_damage(output);
    return;
  }
  float left = command.x;
  float top = command.y;
  float right = command.x + command.width;
  float bottom = command.y + command.height;
  if (command.has_clip) {
    left = std::max(left, command.clip_x);
    top = std::max(top, command.clip_y);
    right = std::min(right, command.clip_x + command.clip_width);
    bottom = std::min(bottom, command.clip_y + command.clip_height);
  }
  union_damage(output, left, top, right, bottom);
}

}  // namespace

VulkanRenderer::VulkanRenderer(
    wayland::WallpaperSurfaceManager& surfaces,
    const config::WallpaperConfig& config,
    const std::map<std::uint32_t, assets::LoadedImage>& images,
    const std::vector<std::string>& plugin_ids)
    : surfaces_(surfaces), config_(&config), images_(&images),
      plugin_ids_(plugin_ids.begin(), plugin_ids.end()) {}

VulkanRenderer::~VulkanRenderer() {
  shutdown();
}

void VulkanRenderer::update_configuration(const config::WallpaperConfig& config) {
  config_ = &config;
  for (auto& output : outputs_) mark_full_damage(*output);
}

void VulkanRenderer::update_assets(
    const std::map<std::uint32_t, assets::LoadedImage>& images) {
  images_ = &images;
}

void VulkanRenderer::update_scene(const scene::SceneFrame& frame) {
  if (audio_level_ == frame.audio_level) return;
  audio_level_ = frame.audio_level;
  for (auto& output : outputs_) mark_full_damage(*output);
}

void VulkanRenderer::update_plugin_commands(
    const render::RenderCommandList& commands) {
  if (render_commands_equal(plugin_command_snapshot_, commands.commands())) return;
  for (const auto& command : plugin_command_snapshot_)
    for (auto& output : outputs_) mark_command_damage(command, *output);
  for (const auto& command : commands.commands())
    for (auto& output : outputs_) mark_command_damage(command, *output);
  plugin_command_snapshot_ = commands.commands();
  plugin_clear_color_valid_ = false;
  plugin_output_colors_.clear();
  plugin_surface_colors_.clear();
  plugin_commands_.clear();
  for (const auto& command : commands.commands()) {
    PreparedPluginCommand prepared;
    prepared.command = command;
    if (command.type == render::CommandType::text) {
      if (!text_atlas_.layout(command, &prepared.text_quads)) continue;
    }
    if (command.type == render::CommandType::clear_color) {
      if (command.surface_handle != nullptr) {
        plugin_surface_colors_[command.surface_handle] = command.color;
      } else if (command.output_global == 0) {
        plugin_clear_color_ = command.color;
        plugin_clear_color_valid_ = true;
      } else {
        plugin_output_colors_[command.output_global] = command.color;
      }
      plugin_commands_.push_back(std::move(prepared));
      continue;
    }
    if (command.type != render::CommandType::rectangle &&
        command.type != render::CommandType::text &&
        command.type != render::CommandType::spectrum_bars)
      continue;
    plugin_commands_.push_back(std::move(prepared));
  }
}

void VulkanRenderer::shutdown() {
  if (device_ != VK_NULL_HANDLE) vkDeviceWaitIdle(device_);
  for (auto& output : outputs_) destroy_output_frame(*output);
  outputs_.clear();
  if (text_atlas_staging_buffer_ != VK_NULL_HANDLE)
    vkDestroyBuffer(device_, text_atlas_staging_buffer_, nullptr);
  if (text_atlas_staging_memory_ != VK_NULL_HANDLE)
    vkFreeMemory(device_, text_atlas_staging_memory_, nullptr);
  if (text_atlas_sampler_ != VK_NULL_HANDLE)
    vkDestroySampler(device_, text_atlas_sampler_, nullptr);
  if (text_atlas_view_ != VK_NULL_HANDLE)
    vkDestroyImageView(device_, text_atlas_view_, nullptr);
  if (text_atlas_image_ != VK_NULL_HANDLE)
    vkDestroyImage(device_, text_atlas_image_, nullptr);
  if (text_atlas_memory_ != VK_NULL_HANDLE)
    vkFreeMemory(device_, text_atlas_memory_, nullptr);
  if (command_pool_ != VK_NULL_HANDLE)
    vkDestroyCommandPool(device_, command_pool_, nullptr);
  if (device_ != VK_NULL_HANDLE) vkDestroyDevice(device_, nullptr);
  if (instance_ != VK_NULL_HANDLE) vkDestroyInstance(instance_, nullptr);
  command_pool_ = VK_NULL_HANDLE;
  device_ = VK_NULL_HANDLE;
  instance_ = VK_NULL_HANDLE;
  physical_device_ = VK_NULL_HANDLE;
  queue_ = VK_NULL_HANDLE;
}

void VulkanRenderer::fail(std::string* error, const char* operation,
                          VkResult result) const {
  if (error == nullptr) return;
  *error = std::string(operation) + " failed: " + result_name(result);
}

bool VulkanRenderer::initialize(std::string* error) {
  needs_recreate_ = false;
  if (!create_instance(error) || !create_surfaces(error) ||
      !select_device(error) || !create_device(error) ||
      !create_command_pool(error) || !create_text_atlas(error) ||
      !create_output_frames(error)) {
    return false;
  }
  return true;
}

bool VulkanRenderer::reconcile(std::string* error) {
  if (device_ == VK_NULL_HANDLE) {
    if (error != nullptr) *error = "cannot reconcile an uninitialized renderer";
    return false;
  }
  if (vkDeviceWaitIdle(device_) != VK_SUCCESS) {
    if (error != nullptr) *error = "unable to idle Vulkan before output update";
    return false;
  }

  for (auto it = outputs_.begin(); it != outputs_.end();) {
    const auto output = surfaces_.outputs().outputs().find((*it)->global_name);
    const auto surface = surfaces_.surfaces().find((*it)->global_name);
    const bool stale = output == surfaces_.outputs().outputs().end() ||
                       surface == surfaces_.surfaces().end() ||
                       surface->second.closed ||
                       (*it)->surface_generation != surface->second.generation;
    if (!stale) {
      ++it;
      continue;
    }
    destroy_output_frame(*(*it));
    it = outputs_.erase(it);
  }

  for (const auto& [global_name, info] : surfaces_.surfaces()) {
    (void)info;
    if (surfaces_.outputs().outputs().find(global_name) ==
        surfaces_.outputs().outputs().end())
      continue;
    const auto existing = std::find_if(
        outputs_.begin(), outputs_.end(),
        [global_name](const auto& output) {
          return output->global_name == global_name;
        });
    if (existing != outputs_.end()) continue;
    if (!create_surface(global_name, error)) return false;
    if (!create_output_frame(global_name, outputs_.back()->surface, error))
      return false;
  }
  return true;
}

bool VulkanRenderer::create_instance(std::string* error) {
  const char* extensions[] = {
      VK_KHR_SURFACE_EXTENSION_NAME,
      VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
  };
  VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  application.pApplicationName = "lattice-wallpaperd";
  application.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
  application.pEngineName = "lattice";
  application.engineVersion = VK_MAKE_VERSION(0, 1, 0);
  application.apiVersion = VK_API_VERSION_1_0;

  VkInstanceCreateInfo create_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  create_info.pApplicationInfo = &application;
  create_info.enabledExtensionCount = 2;
  create_info.ppEnabledExtensionNames = extensions;
  const VkResult result = vkCreateInstance(&create_info, nullptr, &instance_);
  if (result != VK_SUCCESS) fail(error, "vkCreateInstance", result);
  return result == VK_SUCCESS;
}

bool VulkanRenderer::create_surfaces(std::string* error) {
  for (const auto& [global_name, info] : surfaces_.surfaces()) {
    (void)info;
    if (!create_surface(global_name, error)) return false;
  }
  for (const auto& [handle, info] : surfaces_.plugin_surfaces()) {
    if (!plugin_ids_.contains(info.plugin_id)) continue;
    if (!create_plugin_surface(handle, info.output_global_name, info.surface,
                               error))
      return false;
  }
  return !outputs_.empty();
}

bool VulkanRenderer::create_surface(std::uint32_t global_name,
                                    std::string* error) {
    wl_surface* wl_surface = surfaces_.surface_object(global_name);
    if (wl_surface == nullptr) {
      if (error != nullptr) *error = "missing Wayland surface for output";
      return false;
    }
    VkWaylandSurfaceCreateInfoKHR create_info{
        VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR};
    create_info.display = surfaces_.outputs().display();
    create_info.surface = wl_surface;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    const VkResult result =
        vkCreateWaylandSurfaceKHR(instance_, &create_info, nullptr, &surface);
    if (result != VK_SUCCESS) {
      fail(error, "vkCreateWaylandSurfaceKHR", result);
      return false;
    }
    // The output frame is created after device selection, but retain the WSI
    // surface in a temporary frame so every output participates in selection.
    auto frame = std::make_unique<OutputFrame>();
    frame->global_name = global_name;
    frame->surface = surface;
  outputs_.push_back(std::move(frame));
  return true;
}

bool VulkanRenderer::create_plugin_surface(void* handle,
                                           std::uint32_t global_name,
                                           wl_surface* wl_surface,
                                           std::string* error) {
  if (wl_surface == nullptr) {
    if (error != nullptr) *error = "missing plugin Wayland surface";
    return false;
  }
  VkWaylandSurfaceCreateInfoKHR create_info{
      VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR};
  create_info.display = surfaces_.outputs().display();
  create_info.surface = wl_surface;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  const VkResult result =
      vkCreateWaylandSurfaceKHR(instance_, &create_info, nullptr, &surface);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateWaylandSurfaceKHR", result);
    return false;
  }
  auto frame = std::make_unique<OutputFrame>();
  frame->global_name = global_name;
  frame->plugin_handle = handle;
  frame->plugin_surface = true;
  frame->surface = surface;
  outputs_.push_back(std::move(frame));
  return true;
}

bool VulkanRenderer::select_device(std::string* error) {
  std::uint32_t count = 0;
  VkResult result = vkEnumeratePhysicalDevices(instance_, &count, nullptr);
  if (result != VK_SUCCESS || count == 0) {
    if (result != VK_SUCCESS) fail(error, "vkEnumeratePhysicalDevices", result);
    else if (error != nullptr) *error = "no Vulkan physical device is available";
    return false;
  }
  std::vector<VkPhysicalDevice> devices(count);
  result = vkEnumeratePhysicalDevices(instance_, &count, devices.data());
  if (result != VK_SUCCESS) {
    fail(error, "vkEnumeratePhysicalDevices", result);
    return false;
  }

  for (const auto device : devices) {
    if (!has_device_extension(device, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
    std::uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, families.data());
    for (std::uint32_t family = 0; family < family_count; ++family) {
      if ((families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) continue;
      bool presents_everywhere = true;
      for (const auto& output : outputs_) {
        VkBool32 supports_present = VK_FALSE;
        result = vkGetPhysicalDeviceSurfaceSupportKHR(
            device, family, output->surface, &supports_present);
        if (result != VK_SUCCESS || supports_present == VK_FALSE) {
          presents_everywhere = false;
          break;
        }
      }
      if (presents_everywhere) {
        physical_device_ = device;
        queue_family_ = family;
        return true;
      }
    }
  }
  if (error != nullptr)
    *error = "no Vulkan graphics queue can present to every Wayland output";
  return false;
}

bool VulkanRenderer::create_device(std::string* error) {
  constexpr float priority = 1.0F;
  VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  queue_info.queueFamilyIndex = queue_family_;
  queue_info.queueCount = 1;
  queue_info.pQueuePriorities = &priority;
  const char* extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  VkDeviceCreateInfo create_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  create_info.queueCreateInfoCount = 1;
  create_info.pQueueCreateInfos = &queue_info;
  create_info.enabledExtensionCount = 1;
  create_info.ppEnabledExtensionNames = extensions;
  const VkResult result =
      vkCreateDevice(physical_device_, &create_info, nullptr, &device_);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateDevice", result);
    return false;
  }
  vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
  return true;
}

bool VulkanRenderer::create_command_pool(std::string* error) {
  VkCommandPoolCreateInfo create_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  create_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  create_info.queueFamilyIndex = queue_family_;
  const VkResult result =
      vkCreateCommandPool(device_, &create_info, nullptr, &command_pool_);
  if (result != VK_SUCCESS) fail(error, "vkCreateCommandPool", result);
  return result == VK_SUCCESS;
}

bool VulkanRenderer::create_text_atlas(std::string* error) {
  if (!text_atlas_.configure(config_->fonts, error)) return false;
  VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  image_info.extent = {text::TextAtlas::width, text::TextAtlas::height, 1};
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  image_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkResult result = vkCreateImage(device_, &image_info, nullptr, &text_atlas_image_);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateImage", result);
    return false;
  }
  VkMemoryRequirements image_requirements{};
  vkGetImageMemoryRequirements(device_, text_atlas_image_, &image_requirements);
  const auto device_memory = find_memory_type(
      physical_device_, image_requirements.memoryTypeBits,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (device_memory == std::numeric_limits<std::uint32_t>::max()) {
    if (error != nullptr) *error = "no device-local memory for text atlas";
    return false;
  }
  VkMemoryAllocateInfo image_allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  image_allocation.allocationSize = image_requirements.size;
  image_allocation.memoryTypeIndex = device_memory;
  result = vkAllocateMemory(device_, &image_allocation, nullptr, &text_atlas_memory_);
  if (result != VK_SUCCESS) {
    fail(error, "vkAllocateMemory", result);
    return false;
  }
  result = vkBindImageMemory(device_, text_atlas_image_, text_atlas_memory_, 0);
  if (result != VK_SUCCESS) {
    fail(error, "vkBindImageMemory", result);
    return false;
  }
  VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view_info.image = text_atlas_image_;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  view_info.subresourceRange.levelCount = 1;
  view_info.subresourceRange.layerCount = 1;
  result = vkCreateImageView(device_, &view_info, nullptr, &text_atlas_view_);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateImageView", result);
    return false;
  }
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = VK_FILTER_LINEAR;
  sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 1.0F;
  result = vkCreateSampler(device_, &sampler_info, nullptr, &text_atlas_sampler_);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateSampler", result);
    return false;
  }
  VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  buffer_info.size = text::TextAtlas::width * text::TextAtlas::height * 4;
  buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  result = vkCreateBuffer(device_, &buffer_info, nullptr,
                          &text_atlas_staging_buffer_);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateBuffer", result);
    return false;
  }
  VkMemoryRequirements buffer_requirements{};
  vkGetBufferMemoryRequirements(device_, text_atlas_staging_buffer_,
                                &buffer_requirements);
  const auto host_memory = find_memory_type(
      physical_device_, buffer_requirements.memoryTypeBits,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (host_memory == std::numeric_limits<std::uint32_t>::max()) {
    if (error != nullptr) *error = "no host-visible memory for text atlas";
    return false;
  }
  VkMemoryAllocateInfo buffer_allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  buffer_allocation.allocationSize = buffer_requirements.size;
  buffer_allocation.memoryTypeIndex = host_memory;
  result = vkAllocateMemory(device_, &buffer_allocation, nullptr,
                            &text_atlas_staging_memory_);
  if (result != VK_SUCCESS) {
    fail(error, "vkAllocateMemory", result);
    return false;
  }
  result = vkBindBufferMemory(device_, text_atlas_staging_buffer_,
                              text_atlas_staging_memory_, 0);
  if (result != VK_SUCCESS) {
    fail(error, "vkBindBufferMemory", result);
    return false;
  }
  return true;
}

bool VulkanRenderer::upload_text_atlas(std::string* error) {
  if (uploaded_text_atlas_generation_ == text_atlas_.generation()) return true;
  if (vkDeviceWaitIdle(device_) != VK_SUCCESS) {
    if (error != nullptr) *error = "unable to idle Vulkan before text atlas upload";
    return false;
  }
  void* mapped = nullptr;
  VkResult result = vkMapMemory(device_, text_atlas_staging_memory_, 0,
                                text_atlas_.pixels().size(), 0, &mapped);
  if (result != VK_SUCCESS) {
    fail(error, "vkMapMemory", result);
    return false;
  }
  std::memcpy(mapped, text_atlas_.pixels().data(), text_atlas_.pixels().size());
  vkUnmapMemory(device_, text_atlas_staging_memory_);
  VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  allocation.commandPool = command_pool_;
  allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocation.commandBufferCount = 1;
  VkCommandBuffer command = VK_NULL_HANDLE;
  result = vkAllocateCommandBuffers(device_, &allocation, &command);
  if (result != VK_SUCCESS) {
    fail(error, "vkAllocateCommandBuffers", result);
    return false;
  }
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  vkBeginCommandBuffer(command, &begin);
  VkImageMemoryBarrier to_transfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_transfer.oldLayout = uploaded_text_atlas_generation_ == 0
                              ? VK_IMAGE_LAYOUT_UNDEFINED
                              : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to_transfer.image = text_atlas_image_;
  to_transfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  to_transfer.subresourceRange.levelCount = 1;
  to_transfer.subresourceRange.layerCount = 1;
  vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &to_transfer);
  VkBufferImageCopy copy{};
  copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  copy.imageSubresource.layerCount = 1;
  copy.imageExtent = {text::TextAtlas::width, text::TextAtlas::height, 1};
  vkCmdCopyBufferToImage(command, text_atlas_staging_buffer_, text_atlas_image_,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  VkImageMemoryBarrier to_shader = to_transfer;
  to_shader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_shader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  to_shader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to_shader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &to_shader);
  vkEndCommandBuffer(command);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &command;
  result = vkQueueSubmit(queue_, 1, &submit, VK_NULL_HANDLE);
  if (result == VK_SUCCESS) result = vkQueueWaitIdle(queue_);
  vkFreeCommandBuffers(device_, command_pool_, 1, &command);
  if (result != VK_SUCCESS) {
    fail(error, "text atlas upload", result);
    return false;
  }
  uploaded_text_atlas_generation_ = text_atlas_.generation();
  return true;
}

bool VulkanRenderer::create_output_frames(std::string* error) {
  for (auto& output : outputs_) {
    const bool created = output->plugin_surface
                             ? create_plugin_output_frame(
                                   output->plugin_handle, output->global_name,
                                   output->surface, error)
                             : create_output_frame(output->global_name,
                                                   output->surface, error);
    if (!created) return false;
  }
  return true;
}

bool VulkanRenderer::create_plugin_output_frame(void* handle,
                                                std::uint32_t global_name,
                                                VkSurfaceKHR surface,
                                                std::string* error) {
  OutputFrame* output = nullptr;
  for (auto& candidate : outputs_)
    if (candidate->plugin_handle == handle) output = candidate.get();
  if (output == nullptr) return false;
  output->global_name = global_name;
  output->plugin_handle = handle;
  output->plugin_surface = true;
  return create_output_frame(global_name, surface, error);
}

bool VulkanRenderer::create_output_frame(std::uint32_t global_name,
                                         VkSurfaceKHR surface,
                                         std::string* error) {
  OutputFrame* output = nullptr;
  for (auto& candidate : outputs_)
    if (candidate->surface == surface) output = candidate.get();
  if (output == nullptr) return false;
  const auto& output_info = surfaces_.outputs().outputs().at(global_name);
  const auto& settings = config_->for_output(output_info.name);
  output->clear_color = settings.clear_color;
  output->audio_reactive = settings.audio_reactive;
  output->audio_gain = settings.audio_gain;
  if (!output->plugin_surface) {
    output->surface_generation = surfaces_.surfaces().at(global_name).generation;
    const auto image = images_->find(global_name);
    output->image = image == images_->end() ? nullptr : &image->second;
  }

  VkSurfaceCapabilitiesKHR capabilities{};
  VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
      physical_device_, surface, &capabilities);
  if (result != VK_SUCCESS) {
    fail(error, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", result);
    return false;
  }
  constexpr VkImageUsageFlags required_usage =
      VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  if ((capabilities.supportedUsageFlags & required_usage) != required_usage) {
    if (error != nullptr)
      *error = "Wayland surface does not support wallpaper rendering";
    return false;
  }

  std::uint32_t format_count = 0;
  result = vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface,
                                                &format_count, nullptr);
  if (result != VK_SUCCESS || format_count == 0) {
    if (result != VK_SUCCESS) fail(error, "vkGetPhysicalDeviceSurfaceFormatsKHR", result);
    else if (error != nullptr) *error = "Wayland surface has no Vulkan formats";
    return false;
  }
  std::vector<VkSurfaceFormatKHR> formats(format_count);
  result = vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface,
                                                &format_count, formats.data());
  if (result != VK_SUCCESS) {
    fail(error, "vkGetPhysicalDeviceSurfaceFormatsKHR", result);
    return false;
  }
  const VkSurfaceFormatKHR format = choose_format(formats);
  output->format = format.format;
  output->extent = capabilities.currentExtent;
  if (output->extent.width == std::numeric_limits<std::uint32_t>::max()) {
    const auto width = output->plugin_surface
                           ? surfaces_.plugin_surfaces().at(output->plugin_handle).width
                           : surfaces_.surfaces().at(global_name).width;
    const auto height = output->plugin_surface
                            ? surfaces_.plugin_surfaces().at(output->plugin_handle).height
                            : surfaces_.surfaces().at(global_name).height;
    output->extent.width = std::clamp(width, capabilities.minImageExtent.width,
                                      capabilities.maxImageExtent.width);
    output->extent.height = std::clamp(height, capabilities.minImageExtent.height,
                                       capabilities.maxImageExtent.height);
  }
  if (output->image != nullptr) {
    const double source_aspect = static_cast<double>(output->image->width) /
                                 static_cast<double>(output->image->height);
    const double target_aspect = static_cast<double>(output->extent.width) /
                                 static_cast<double>(output->extent.height);
    if (source_aspect > target_aspect)
      output->scene_parameters[0] = static_cast<float>(target_aspect / source_aspect);
    else if (source_aspect < target_aspect)
      output->scene_parameters[1] = static_cast<float>(source_aspect / target_aspect);
  }
  mark_full_damage(*output);

  std::uint32_t image_count = std::max(2u, capabilities.minImageCount);
  if (capabilities.maxImageCount != 0)
    image_count = std::min(image_count, capabilities.maxImageCount);
  VkSwapchainCreateInfoKHR swapchain_info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
  swapchain_info.surface = surface;
  swapchain_info.minImageCount = image_count;
  swapchain_info.imageFormat = format.format;
  swapchain_info.imageColorSpace = format.colorSpace;
  swapchain_info.imageExtent = output->extent;
  swapchain_info.imageArrayLayers = 1;
  swapchain_info.imageUsage = required_usage;
  swapchain_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  swapchain_info.preTransform = capabilities.currentTransform;
  swapchain_info.compositeAlpha = choose_composite_alpha(
      capabilities.supportedCompositeAlpha, output->plugin_surface);
  swapchain_info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
  swapchain_info.clipped = VK_TRUE;
  result = vkCreateSwapchainKHR(device_, &swapchain_info, nullptr,
                                &output->swapchain);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateSwapchainKHR", result);
    return false;
  }
  std::uint32_t swapchain_image_count = 0;
  result = vkGetSwapchainImagesKHR(device_, output->swapchain,
                                   &swapchain_image_count, nullptr);
  if (result != VK_SUCCESS || swapchain_image_count == 0) {
    if (result != VK_SUCCESS) fail(error, "vkGetSwapchainImagesKHR", result);
    else if (error != nullptr) *error = "Vulkan swapchain has no images";
    return false;
  }
  output->images.resize(swapchain_image_count);
  result = vkGetSwapchainImagesKHR(device_, output->swapchain,
                                   &swapchain_image_count, output->images.data());
  if (result != VK_SUCCESS) {
    fail(error, "vkGetSwapchainImagesKHR", result);
    return false;
  }
  output->initialized.assign(output->images.size(), false);

  VkCommandBufferAllocateInfo command_info{
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  command_info.commandPool = command_pool_;
  command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  command_info.commandBufferCount = 1;
  result = vkAllocateCommandBuffers(device_, &command_info, &output->command_buffer);
  if (result != VK_SUCCESS) {
    fail(error, "vkAllocateCommandBuffers", result);
    return false;
  }
  VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  result = vkCreateSemaphore(device_, &semaphore_info, nullptr,
                             &output->image_available);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateSemaphore", result);
    return false;
  }
  result = vkCreateSemaphore(device_, &semaphore_info, nullptr,
                             &output->render_finished);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateSemaphore", result);
    return false;
  }
  VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
  result = vkCreateFence(device_, &fence_info, nullptr, &output->in_flight);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateFence", result);
    return false;
  }
  if (output->image) {
    if (!create_staging_buffer(*output, error) ||
        !create_image_resources(*output, error))
      return false;
  } else if (!create_solid_resources(*output, error)) {
    return false;
  }
  return create_text_resources(*output, error);
}

bool VulkanRenderer::create_staging_buffer(OutputFrame& output,
                                           std::string* error) {
  const std::size_t size = output.image->rgba.size();

  VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  buffer_info.size = size;
  buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkResult result = vkCreateBuffer(device_, &buffer_info, nullptr,
                                   &output.staging_buffer);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateBuffer", result);
    return false;
  }
  VkMemoryRequirements requirements{};
  vkGetBufferMemoryRequirements(device_, output.staging_buffer, &requirements);
  const std::uint32_t memory_type = find_memory_type(
      physical_device_, requirements.memoryTypeBits,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (memory_type == std::numeric_limits<std::uint32_t>::max()) {
    if (error != nullptr) *error = "no host-visible Vulkan memory for image upload";
    return false;
  }
  VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocation.allocationSize = requirements.size;
  allocation.memoryTypeIndex = memory_type;
  result = vkAllocateMemory(device_, &allocation, nullptr, &output.staging_memory);
  if (result != VK_SUCCESS) {
    fail(error, "vkAllocateMemory", result);
    return false;
  }
  result = vkBindBufferMemory(device_, output.staging_buffer,
                              output.staging_memory, 0);
  if (result != VK_SUCCESS) {
    fail(error, "vkBindBufferMemory", result);
    return false;
  }
  void* mapped = nullptr;
  result = vkMapMemory(device_, output.staging_memory, 0, size, 0, &mapped);
  if (result != VK_SUCCESS) {
    fail(error, "vkMapMemory", result);
    return false;
  }
  std::memcpy(mapped, output.image->rgba.data(), size);
  vkUnmapMemory(device_, output.staging_memory);
  return true;
}

bool VulkanRenderer::create_solid_resources(OutputFrame& output,
                                            std::string* error) {
  output.swapchain_views.resize(output.images.size());
  for (std::size_t i = 0; i < output.images.size(); ++i) {
    VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = output.images[i];
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = output.format;
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.levelCount = 1;
    view_info.subresourceRange.layerCount = 1;
    const VkResult result = vkCreateImageView(device_, &view_info, nullptr,
                                              &output.swapchain_views[i]);
    if (result != VK_SUCCESS) {
      fail(error, "vkCreateImageView", result);
      return false;
    }
  }

  VkAttachmentDescription attachment{};
  attachment.format = output.format;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = output.plugin_surface ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                             : VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  VkAttachmentReference color_reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &color_reference;
  VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  render_pass_info.attachmentCount = 1;
  render_pass_info.pAttachments = &attachment;
  render_pass_info.subpassCount = 1;
  render_pass_info.pSubpasses = &subpass;
  VkResult result = vkCreateRenderPass(device_, &render_pass_info, nullptr,
                                       &output.render_pass);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateRenderPass", result);
    return false;
  }
  output.framebuffers.resize(output.swapchain_views.size());
  for (std::size_t i = 0; i < output.swapchain_views.size(); ++i) {
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = output.render_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &output.swapchain_views[i];
    framebuffer_info.width = output.extent.width;
    framebuffer_info.height = output.extent.height;
    framebuffer_info.layers = 1;
    result = vkCreateFramebuffer(device_, &framebuffer_info, nullptr,
                                 &output.framebuffers[i]);
    if (result != VK_SUCCESS) {
      fail(error, "vkCreateFramebuffer", result);
      return false;
    }
  }

  std::vector<std::uint32_t> vertex_code;
  std::vector<std::uint32_t> fragment_code;
  if (!read_shader("solid.vert.spv", &vertex_code, error) ||
      !read_shader("solid.frag.spv", &fragment_code, error))
    return false;
  VkShaderModuleCreateInfo vertex_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  vertex_info.codeSize = vertex_code.size() * sizeof(std::uint32_t);
  vertex_info.pCode = vertex_code.data();
  VkShaderModule vertex_module = VK_NULL_HANDLE;
  result = vkCreateShaderModule(device_, &vertex_info, nullptr, &vertex_module);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateShaderModule", result);
    return false;
  }
  VkShaderModuleCreateInfo fragment_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  fragment_info.codeSize = fragment_code.size() * sizeof(std::uint32_t);
  fragment_info.pCode = fragment_code.data();
  VkShaderModule fragment_module = VK_NULL_HANDLE;
  result = vkCreateShaderModule(device_, &fragment_info, nullptr, &fragment_module);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkCreateShaderModule", result);
    return false;
  }
  VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  VkPushConstantRange push_constants{};
  push_constants.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  push_constants.size = sizeof(float) * 12;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push_constants;
  result = vkCreatePipelineLayout(device_, &layout_info, nullptr,
                                  &output.solid_pipeline_layout);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, fragment_module, nullptr);
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkCreatePipelineLayout", result);
    return false;
  }
  VkPipelineShaderStageCreateInfo stages[2] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
       VK_SHADER_STAGE_VERTEX_BIT, vertex_module, "main", nullptr},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
       VK_SHADER_STAGE_FRAGMENT_BIT, fragment_module, "main", nullptr}};
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo input_assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkViewport viewport{0, 0, static_cast<float>(output.extent.width),
                      static_cast<float>(output.extent.height), 0, 1};
  VkRect2D scissor{{0, 0}, output.extent};
  VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport_state.viewportCount = 1;
  viewport_state.pViewports = &viewport;
  viewport_state.scissorCount = 1;
  viewport_state.pScissors = &scissor;
  VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rasterization.lineWidth = 1.0F;
  rasterization.polygonMode = VK_POLYGON_MODE_FILL;
  rasterization.cullMode = VK_CULL_MODE_NONE;
  rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.blendEnable = VK_TRUE;
  blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
  blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
  blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &blend_attachment;
  VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamic_states;
  VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  pipeline_info.stageCount = 2;
  pipeline_info.pStages = stages;
  pipeline_info.pVertexInputState = &vertex_input;
  pipeline_info.pInputAssemblyState = &input_assembly;
  pipeline_info.pViewportState = &viewport_state;
  pipeline_info.pRasterizationState = &rasterization;
  pipeline_info.pMultisampleState = &multisample;
  pipeline_info.pColorBlendState = &blend;
  pipeline_info.pDynamicState = &dynamic;
  pipeline_info.layout = output.solid_pipeline_layout;
  pipeline_info.renderPass = output.render_pass;
  result = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipeline_info,
                                      nullptr, &output.solid_pipeline);
  vkDestroyShaderModule(device_, fragment_module, nullptr);
  vkDestroyShaderModule(device_, vertex_module, nullptr);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateGraphicsPipelines", result);
    return false;
  }
  return true;
}

bool VulkanRenderer::create_text_resources(OutputFrame& output,
                                           std::string* error) {
  std::vector<std::uint32_t> vertex_code;
  std::vector<std::uint32_t> fragment_code;
  if (!read_shader("text.vert.spv", &vertex_code, error) ||
      !read_shader("text.frag.spv", &fragment_code, error))
    return false;
  VkShaderModuleCreateInfo vertex_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  vertex_info.codeSize = vertex_code.size() * sizeof(std::uint32_t);
  vertex_info.pCode = vertex_code.data();
  VkShaderModule vertex_module = VK_NULL_HANDLE;
  VkResult result = vkCreateShaderModule(device_, &vertex_info, nullptr,
                                         &vertex_module);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateShaderModule", result);
    return false;
  }
  VkShaderModuleCreateInfo fragment_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  fragment_info.codeSize = fragment_code.size() * sizeof(std::uint32_t);
  fragment_info.pCode = fragment_code.data();
  VkShaderModule fragment_module = VK_NULL_HANDLE;
  result = vkCreateShaderModule(device_, &fragment_info, nullptr, &fragment_module);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkCreateShaderModule", result);
    return false;
  }
  VkDescriptorSetLayoutBinding binding{};
  binding.binding = 0;
  binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  binding.descriptorCount = 1;
  binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutCreateInfo descriptor_info{
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  descriptor_info.bindingCount = 1;
  descriptor_info.pBindings = &binding;
  result = vkCreateDescriptorSetLayout(device_, &descriptor_info, nullptr,
                                       &output.text_descriptor_set_layout);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, fragment_module, nullptr);
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkCreateDescriptorSetLayout", result);
    return false;
  }
  VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &pool_size;
  result = vkCreateDescriptorPool(device_, &pool_info, nullptr,
                                  &output.text_descriptor_pool);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateDescriptorPool", result);
    return false;
  }
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = output.text_descriptor_pool;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &output.text_descriptor_set_layout;
  result = vkAllocateDescriptorSets(device_, &allocate,
                                    &output.text_descriptor_set);
  if (result != VK_SUCCESS) {
    fail(error, "vkAllocateDescriptorSets", result);
    return false;
  }
  VkDescriptorImageInfo image_info{text_atlas_sampler_, text_atlas_view_,
                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = output.text_descriptor_set;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &image_info;
  vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
  VkPushConstantRange push_constants{};
  push_constants.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  push_constants.size = sizeof(float) * 12;
  VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &output.text_descriptor_set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push_constants;
  result = vkCreatePipelineLayout(device_, &layout_info, nullptr,
                                  &output.text_pipeline_layout);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreatePipelineLayout", result);
    return false;
  }
  VkPipelineShaderStageCreateInfo stages[2] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
       VK_SHADER_STAGE_VERTEX_BIT, vertex_module, "main", nullptr},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
       VK_SHADER_STAGE_FRAGMENT_BIT, fragment_module, "main", nullptr}};
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo input_assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkViewport viewport{0, 0, static_cast<float>(output.extent.width),
                      static_cast<float>(output.extent.height), 0, 1};
  VkRect2D scissor{{0, 0}, output.extent};
  VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport_state.viewportCount = 1;
  viewport_state.pViewports = &viewport;
  viewport_state.scissorCount = 1;
  viewport_state.pScissors = &scissor;
  VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rasterization.lineWidth = 1.0F;
  rasterization.polygonMode = VK_POLYGON_MODE_FILL;
  rasterization.cullMode = VK_CULL_MODE_NONE;
  rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.blendEnable = VK_TRUE;
  blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
  blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
  blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &blend_attachment;
  VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamic_states;
  VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  pipeline_info.stageCount = 2;
  pipeline_info.pStages = stages;
  pipeline_info.pVertexInputState = &vertex_input;
  pipeline_info.pInputAssemblyState = &input_assembly;
  pipeline_info.pViewportState = &viewport_state;
  pipeline_info.pRasterizationState = &rasterization;
  pipeline_info.pMultisampleState = &multisample;
  pipeline_info.pColorBlendState = &blend;
  pipeline_info.pDynamicState = &dynamic;
  pipeline_info.layout = output.text_pipeline_layout;
  pipeline_info.renderPass = output.render_pass;
  result = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipeline_info,
                                      nullptr, &output.text_pipeline);
  vkDestroyShaderModule(device_, fragment_module, nullptr);
  vkDestroyShaderModule(device_, vertex_module, nullptr);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateGraphicsPipelines", result);
    return false;
  }
  return true;
}

bool VulkanRenderer::create_image_resources(OutputFrame& output,
                                            std::string* error) {
  const VkExtent3D image_extent{output.image->width, output.image->height, 1};
  VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  image_info.extent = image_extent;
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  image_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkResult result = vkCreateImage(device_, &image_info, nullptr, &output.texture);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateImage", result);
    return false;
  }
  VkMemoryRequirements image_requirements{};
  vkGetImageMemoryRequirements(device_, output.texture, &image_requirements);
  const std::uint32_t memory_type = find_memory_type(
      physical_device_, image_requirements.memoryTypeBits,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (memory_type == std::numeric_limits<std::uint32_t>::max()) {
    if (error != nullptr) *error = "no device-local Vulkan memory for wallpaper";
    return false;
  }
  VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocation.allocationSize = image_requirements.size;
  allocation.memoryTypeIndex = memory_type;
  result = vkAllocateMemory(device_, &allocation, nullptr, &output.texture_memory);
  if (result != VK_SUCCESS) {
    fail(error, "vkAllocateMemory", result);
    return false;
  }
  result = vkBindImageMemory(device_, output.texture, output.texture_memory, 0);
  if (result != VK_SUCCESS) {
    fail(error, "vkBindImageMemory", result);
    return false;
  }

  VkImageViewCreateInfo texture_view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  texture_view_info.image = output.texture;
  texture_view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  texture_view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  texture_view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  texture_view_info.subresourceRange.levelCount = 1;
  texture_view_info.subresourceRange.layerCount = 1;
  result = vkCreateImageView(device_, &texture_view_info, nullptr,
                             &output.texture_view);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateImageView", result);
    return false;
  }
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = VK_FILTER_LINEAR;
  sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 1.0F;
  result = vkCreateSampler(device_, &sampler_info, nullptr, &output.texture_sampler);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateSampler", result);
    return false;
  }

  output.swapchain_views.resize(output.images.size());
  for (std::size_t i = 0; i < output.images.size(); ++i) {
    VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = output.images[i];
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = output.format;
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.levelCount = 1;
    view_info.subresourceRange.layerCount = 1;
    result = vkCreateImageView(device_, &view_info, nullptr,
                               &output.swapchain_views[i]);
    if (result != VK_SUCCESS) {
      fail(error, "vkCreateImageView", result);
      return false;
    }
  }

  VkAttachmentDescription attachment{};
  attachment.format = output.format;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  VkAttachmentReference color_reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &color_reference;
  VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  render_pass_info.attachmentCount = 1;
  render_pass_info.pAttachments = &attachment;
  render_pass_info.subpassCount = 1;
  render_pass_info.pSubpasses = &subpass;
  result = vkCreateRenderPass(device_, &render_pass_info, nullptr,
                              &output.render_pass);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateRenderPass", result);
    return false;
  }
  output.framebuffers.resize(output.swapchain_views.size());
  for (std::size_t i = 0; i < output.swapchain_views.size(); ++i) {
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = output.render_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &output.swapchain_views[i];
    framebuffer_info.width = output.extent.width;
    framebuffer_info.height = output.extent.height;
    framebuffer_info.layers = 1;
    result = vkCreateFramebuffer(device_, &framebuffer_info, nullptr,
                                 &output.framebuffers[i]);
    if (result != VK_SUCCESS) {
      fail(error, "vkCreateFramebuffer", result);
      return false;
    }
  }

  std::vector<std::uint32_t> vertex_code;
  std::vector<std::uint32_t> fragment_code;
  if (!read_shader("wallpaper.vert.spv", &vertex_code, error) ||
      !read_shader("wallpaper.frag.spv", &fragment_code, error))
    return false;
  VkShaderModuleCreateInfo vertex_module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  vertex_module_info.codeSize = vertex_code.size() * sizeof(std::uint32_t);
  vertex_module_info.pCode = vertex_code.data();
  VkShaderModule vertex_module = VK_NULL_HANDLE;
  result = vkCreateShaderModule(device_, &vertex_module_info, nullptr, &vertex_module);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateShaderModule", result);
    return false;
  }
  VkShaderModuleCreateInfo fragment_module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  fragment_module_info.codeSize = fragment_code.size() * sizeof(std::uint32_t);
  fragment_module_info.pCode = fragment_code.data();
  VkShaderModule fragment_module = VK_NULL_HANDLE;
  result = vkCreateShaderModule(device_, &fragment_module_info, nullptr, &fragment_module);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkCreateShaderModule", result);
    return false;
  }
  VkDescriptorSetLayoutBinding sampler_binding{};
  sampler_binding.binding = 0;
  sampler_binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  sampler_binding.descriptorCount = 1;
  sampler_binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutCreateInfo descriptor_layout_info{
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  descriptor_layout_info.bindingCount = 1;
  descriptor_layout_info.pBindings = &sampler_binding;
  result = vkCreateDescriptorSetLayout(device_, &descriptor_layout_info, nullptr,
                                       &output.descriptor_set_layout);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, fragment_module, nullptr);
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkCreateDescriptorSetLayout", result);
    return false;
  }
  VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &pool_size;
  result = vkCreateDescriptorPool(device_, &pool_info, nullptr, &output.descriptor_pool);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, fragment_module, nullptr);
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkCreateDescriptorPool", result);
    return false;
  }
  VkDescriptorSetAllocateInfo descriptor_allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  descriptor_allocate.descriptorPool = output.descriptor_pool;
  descriptor_allocate.descriptorSetCount = 1;
  descriptor_allocate.pSetLayouts = &output.descriptor_set_layout;
  result = vkAllocateDescriptorSets(device_, &descriptor_allocate, &output.descriptor_set);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, fragment_module, nullptr);
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkAllocateDescriptorSets", result);
    return false;
  }
  VkDescriptorImageInfo descriptor_image{output.texture_sampler, output.texture_view,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet descriptor_write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  descriptor_write.dstSet = output.descriptor_set;
  descriptor_write.dstBinding = 0;
  descriptor_write.descriptorCount = 1;
  descriptor_write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  descriptor_write.pImageInfo = &descriptor_image;
  vkUpdateDescriptorSets(device_, 1, &descriptor_write, 0, nullptr);
  VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &output.descriptor_set_layout;
  VkPushConstantRange push_constants{};
  push_constants.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  push_constants.size = sizeof(output.scene_parameters);
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push_constants;
  result = vkCreatePipelineLayout(device_, &layout_info, nullptr, &output.pipeline_layout);
  if (result != VK_SUCCESS) {
    vkDestroyShaderModule(device_, fragment_module, nullptr);
    vkDestroyShaderModule(device_, vertex_module, nullptr);
    fail(error, "vkCreatePipelineLayout", result);
    return false;
  }
  VkPipelineShaderStageCreateInfo stages[2] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
       VK_SHADER_STAGE_VERTEX_BIT, vertex_module, "main", nullptr},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
       VK_SHADER_STAGE_FRAGMENT_BIT, fragment_module, "main", nullptr}};
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo input_assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkViewport viewport{0, 0, static_cast<float>(output.extent.width),
                      static_cast<float>(output.extent.height), 0, 1};
  VkRect2D scissor{{0, 0}, output.extent};
  VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport_state.viewportCount = 1;
  viewport_state.pViewports = &viewport;
  viewport_state.scissorCount = 1;
  viewport_state.pScissors = &scissor;
  VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rasterization.lineWidth = 1.0F;
  rasterization.polygonMode = VK_POLYGON_MODE_FILL;
  rasterization.cullMode = VK_CULL_MODE_NONE;
  rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &blend_attachment;
  VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamic_states;
  VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  pipeline_info.stageCount = 2;
  pipeline_info.pStages = stages;
  pipeline_info.pVertexInputState = &vertex_input;
  pipeline_info.pInputAssemblyState = &input_assembly;
  pipeline_info.pViewportState = &viewport_state;
  pipeline_info.pRasterizationState = &rasterization;
  pipeline_info.pMultisampleState = &multisample;
  pipeline_info.pColorBlendState = &blend;
  pipeline_info.pDynamicState = &dynamic;
  pipeline_info.layout = output.pipeline_layout;
  pipeline_info.renderPass = output.render_pass;
  result = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipeline_info,
                                      nullptr, &output.pipeline);
  vkDestroyShaderModule(device_, fragment_module, nullptr);
  vkDestroyShaderModule(device_, vertex_module, nullptr);
  if (result != VK_SUCCESS) {
    fail(error, "vkCreateGraphicsPipelines", result);
    return false;
  }
  return true;
}

bool VulkanRenderer::render_output(OutputFrame& output, std::string* error) {
  output.frame_submitted = false;
  VkResult result = vkWaitForFences(device_, 1, &output.in_flight, VK_TRUE,
                                    std::numeric_limits<std::uint64_t>::max());
  if (result != VK_SUCCESS) {
    fail(error, "vkWaitForFences", result);
    return false;
  }
  std::uint32_t image_index = 0;
  result = vkAcquireNextImageKHR(device_, output.swapchain,
                                 std::numeric_limits<std::uint64_t>::max(),
                                 output.image_available, VK_NULL_HANDLE,
                                 &image_index);
  if (result == VK_ERROR_OUT_OF_DATE_KHR) {
    needs_recreate_ = true;
    return true;
  }
  if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
    fail(error, "vkAcquireNextImageKHR", result);
    return false;
  }
  result = vkResetFences(device_, 1, &output.in_flight);
  if (result != VK_SUCCESS) {
    fail(error, "vkResetFences", result);
    return false;
  }
  result = vkResetCommandBuffer(output.command_buffer, 0);
  if (result != VK_SUCCESS) {
    fail(error, "vkResetCommandBuffer", result);
    return false;
  }
  VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  result = vkBeginCommandBuffer(output.command_buffer, &begin_info);
  if (result != VK_SUCCESS) {
    fail(error, "vkBeginCommandBuffer", result);
    return false;
  }
  if (output.image != nullptr || output.solid_pipeline != VK_NULL_HANDLE) {
    if (output.image != nullptr && !output.texture_uploaded) {
      VkImageMemoryBarrier texture_to_transfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
      texture_to_transfer.srcAccessMask = 0;
      texture_to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      texture_to_transfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      texture_to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      texture_to_transfer.image = output.texture;
      texture_to_transfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      texture_to_transfer.subresourceRange.levelCount = 1;
      texture_to_transfer.subresourceRange.layerCount = 1;
      vkCmdPipelineBarrier(output.command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &texture_to_transfer);
      VkBufferImageCopy copy{};
      copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      copy.imageSubresource.layerCount = 1;
      copy.imageExtent = {output.image->width, output.image->height, 1};
      vkCmdCopyBufferToImage(output.command_buffer, output.staging_buffer,
                             output.texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             1, &copy);
      VkImageMemoryBarrier texture_to_shader = texture_to_transfer;
      texture_to_shader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      texture_to_shader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      texture_to_shader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      texture_to_shader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      vkCmdPipelineBarrier(output.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &texture_to_shader);
      output.texture_uploaded = true;
    }
    if (!output.initialized[image_index]) {
      VkImageMemoryBarrier to_clear{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
      to_clear.srcAccessMask = 0;
      to_clear.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      to_clear.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      to_clear.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      to_clear.image = output.images[image_index];
      to_clear.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      to_clear.subresourceRange.levelCount = 1;
      to_clear.subresourceRange.layerCount = 1;
      vkCmdPipelineBarrier(output.command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &to_clear);
      const VkClearColorValue clear_color = {{0.0F, 0.0F, 0.0F, 0.0F}};
      const VkImageSubresourceRange range = {
          VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vkCmdClearColorImage(output.command_buffer, output.images[image_index],
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear_color,
                           1, &range);
      to_clear.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      to_clear.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      to_clear.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      to_clear.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      vkCmdPipelineBarrier(output.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &to_clear);
    } else {
      VkImageMemoryBarrier to_color{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
      to_color.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      to_color.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      to_color.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
      to_color.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      to_color.image = output.images[image_index];
      to_color.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      to_color.subresourceRange.levelCount = 1;
      to_color.subresourceRange.layerCount = 1;
      vkCmdPipelineBarrier(output.command_buffer,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &to_color);
    }
    VkRenderPassBeginInfo render_pass_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_pass_begin.renderPass = output.render_pass;
    render_pass_begin.framebuffer = output.framebuffers[image_index];
    VkClearValue render_clear{};
    render_clear.color = {{0.0F, 0.0F, 0.0F, 0.0F}};
    if (output.plugin_surface) {
      render_pass_begin.clearValueCount = 1;
      render_pass_begin.pClearValues = &render_clear;
    }
    const auto damage_left = std::clamp(output.damage.left, 0.0F,
                                        static_cast<float>(output.extent.width));
    const auto damage_top = std::clamp(output.damage.top, 0.0F,
                                       static_cast<float>(output.extent.height));
    const auto damage_right = std::clamp(output.damage.right, damage_left,
                                         static_cast<float>(output.extent.width));
    const auto damage_bottom = std::clamp(output.damage.bottom, damage_top,
                                          static_cast<float>(output.extent.height));
    const VkRect2D damage_scissor{
        {static_cast<std::int32_t>(damage_left), static_cast<std::int32_t>(damage_top)},
        {static_cast<std::uint32_t>(damage_right - damage_left),
         static_cast<std::uint32_t>(damage_bottom - damage_top)}};
    render_pass_begin.renderArea = damage_scissor;
    vkCmdBeginRenderPass(output.command_buffer, &render_pass_begin,
                         VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0, 0, static_cast<float>(output.extent.width),
                        static_cast<float>(output.extent.height), 0, 1};
    VkRect2D scissor = damage_scissor;
    vkCmdSetViewport(output.command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(output.command_buffer, 0, 1, &scissor);
    const auto set_draw_scissor = [&](bool has_clip, float x, float y,
                                      float width, float height) {
      if (!has_clip) {
        vkCmdSetScissor(output.command_buffer, 0, 1, &scissor);
        return false;
      }
      const auto left = std::max(static_cast<float>(scissor.offset.x), x);
      const auto top = std::max(static_cast<float>(scissor.offset.y), y);
      const auto right = std::min(
          static_cast<float>(scissor.offset.x + scissor.extent.width), x + width);
      const auto bottom = std::min(
          static_cast<float>(scissor.offset.y + scissor.extent.height), y + height);
      VkRect2D clipped{
          {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top)},
          {right > left ? static_cast<std::uint32_t>(right - left) : 0,
           bottom > top ? static_cast<std::uint32_t>(bottom - top) : 0}};
      vkCmdSetScissor(output.command_buffer, 0, 1, &clipped);
      return clipped.extent.width == 0 || clipped.extent.height == 0;
    };
    const auto draw_text_quads = [&](const std::vector<text::TextQuad>& quads) {
      if (output.text_pipeline == VK_NULL_HANDLE || quads.empty()) return;
      vkCmdBindPipeline(output.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                        output.text_pipeline);
      vkCmdBindDescriptorSets(output.command_buffer,
                              VK_PIPELINE_BIND_POINT_GRAPHICS,
                              output.text_pipeline_layout, 0, 1,
                              &output.text_descriptor_set, 0, nullptr);
      for (const auto& quad : quads) {
        if (set_draw_scissor(quad.has_clip, quad.clip_x, quad.clip_y,
                             quad.clip_width, quad.clip_height))
          continue;
        const float rectangle[12] = {
            2.0F * quad.x / static_cast<float>(output.extent.width) - 1.0F,
            2.0F * quad.y / static_cast<float>(output.extent.height) - 1.0F,
            2.0F * quad.width / static_cast<float>(output.extent.width),
            2.0F * quad.height / static_cast<float>(output.extent.height),
            quad.uv[0], quad.uv[1], quad.uv[2], quad.uv[3],
            quad.color[0], quad.color[1], quad.color[2], quad.color[3]};
        vkCmdPushConstants(
            output.command_buffer, output.text_pipeline_layout,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
            sizeof(rectangle), rectangle);
        vkCmdDraw(output.command_buffer, 6, 1, 0, 0);
      }
      vkCmdSetScissor(output.command_buffer, 0, 1, &scissor);
    };
    const auto draw_rectangle = [&](const render::RenderCommand& command) {
      if (set_draw_scissor(command.has_clip, command.clip_x, command.clip_y,
                           command.clip_width, command.clip_height))
        return;
      const float x = 2.0F * command.x / static_cast<float>(output.extent.width) - 1.0F;
      const float y = 2.0F * command.y /
                          static_cast<float>(output.extent.height) -
                      1.0F;
      const float width = 2.0F * command.width /
                          static_cast<float>(output.extent.width);
      const float height = 2.0F * command.height /
                           static_cast<float>(output.extent.height);
      const float radius = std::min(command.corner_radius,
                                    0.5F * std::min(command.width, command.height));
      const float rectangle[12] = {
          x, y, width, height, command.color[0], command.color[1],
          command.color[2], command.color[3],
          command.width > 0.0F ? radius / command.width : 0.0F,
          command.height > 0.0F ? radius / command.height : 0.0F, 0.0F, 0.0F};
      vkCmdPushConstants(output.command_buffer, output.solid_pipeline_layout,
                         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                         0, sizeof(rectangle), rectangle);
      vkCmdDraw(output.command_buffer, 6, 1, 0, 0);
      vkCmdSetScissor(output.command_buffer, 0, 1, &scissor);
    };
    const auto draw_spectrum_bars = [&](const render::RenderCommand& command) {
      if (command.bar_count == 0 || command.spectrum.size() < command.bar_count) return;
      const float usable_width = command.width - command.bar_gap *
          static_cast<float>(command.bar_count - 1);
      const float bar_width = usable_width / static_cast<float>(command.bar_count);
      if (bar_width <= 0.0F) return;
      for (std::uint32_t index = 0; index < command.bar_count; ++index) {
        const double value = std::clamp(command.spectrum[index], 0.0, 1.0);
        render::RenderCommand bar;
        bar.type = render::CommandType::rectangle;
        bar.output_global = command.output_global;
        bar.surface_handle = command.surface_handle;
        // Match the legacy visualizer's amplitude-based gradient: quiet bars
        // are deep blue and energetic bars become brighter cyan.
        bar.color = command.color;
        bar.color[0] *= 0.18F + 0.72F * static_cast<float>(value);
        bar.color[1] *= 0.35F + 0.45F * static_cast<float>(value);
        bar.color[2] *= 1.0F - static_cast<float>(value);
        bar.x = command.x + static_cast<float>(index) * (bar_width + command.bar_gap);
        bar.height = std::max(3.0F, command.height * static_cast<float>(value));
        bar.y = command.y + command.height - bar.height;
        bar.width = bar_width;
        bar.corner_radius = command.corner_radius;
        bar.has_clip = command.has_clip;
        bar.clip_x = command.clip_x;
        bar.clip_y = command.clip_y;
        bar.clip_width = command.clip_width;
        bar.clip_height = command.clip_height;
        draw_rectangle(bar);
      }
    };
    const auto draw_target_commands = [&](bool draw_rectangles) {
      for (const auto& prepared : plugin_commands_) {
        const auto& command = prepared.command;
        if (!command_targets_output(command, output) ||
            command.type == render::CommandType::clear_color)
          continue;
        if (command.type == render::CommandType::rectangle) {
          if (draw_rectangles) draw_rectangle(command);
        } else if (command.type == render::CommandType::spectrum_bars) {
          if (draw_rectangles) draw_spectrum_bars(command);
        } else if (command.type == render::CommandType::text) {
          draw_text_quads(prepared.text_quads);
        }
      }
    };
    if (output.image != nullptr) {
      vkCmdBindPipeline(output.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                        output.pipeline);
      vkCmdBindDescriptorSets(output.command_buffer,
                              VK_PIPELINE_BIND_POINT_GRAPHICS,
                              output.pipeline_layout, 0, 1,
                              &output.descriptor_set, 0, nullptr);
      const double level = output.audio_reactive
                               ? std::clamp(audio_level_ * output.audio_gain, 0.0, 1.0)
                               : 0.0;
      output.scene_parameters[2] = static_cast<float>(1.0 + level);
      vkCmdPushConstants(output.command_buffer, output.pipeline_layout,
                         VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                         sizeof(output.scene_parameters),
                         output.scene_parameters.data());
      vkCmdDraw(output.command_buffer, 6, 1, 0, 0);
      draw_target_commands(false);
    } else {
      vkCmdBindPipeline(output.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                        output.solid_pipeline);
      if (!output.plugin_surface) {
        const auto surface_color = plugin_surface_colors_.find(output.plugin_handle);
        const auto output_color = plugin_output_colors_.find(output.global_name);
        const auto& base_color = surface_color != plugin_surface_colors_.end()
                                     ? surface_color->second
                                     : output_color != plugin_output_colors_.end()
                                           ? output_color->second
                                           : plugin_clear_color_valid_ ? plugin_clear_color_
                                                                        : output.clear_color;
        const float base_rect[12] = {
            -1.0F, -1.0F, 2.0F, 2.0F, base_color[0], base_color[1],
            base_color[2], base_color[3], 0.0F, 0.0F, 0.0F, 0.0F};
        vkCmdPushConstants(output.command_buffer, output.solid_pipeline_layout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(base_rect), base_rect);
        vkCmdDraw(output.command_buffer, 6, 1, 0, 0);
      }
      draw_target_commands(true);
    }
    vkCmdEndRenderPass(output.command_buffer);
    result = vkEndCommandBuffer(output.command_buffer);
    if (result != VK_SUCCESS) {
      fail(error, "vkEndCommandBuffer", result);
      return false;
    }
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &output.image_available;
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &output.command_buffer;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &output.render_finished;
    result = vkQueueSubmit(queue_, 1, &submit, output.in_flight);
    if (result != VK_SUCCESS) {
      fail(error, "vkQueueSubmit", result);
      return false;
    }
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &output.render_finished;
    present.swapchainCount = 1;
    present.pSwapchains = &output.swapchain;
    present.pImageIndices = &image_index;
    result = vkQueuePresentKHR(queue_, &present);
    output.initialized[image_index] = true;
    output.frame_submitted = true;
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR &&
        result != VK_ERROR_OUT_OF_DATE_KHR) {
      fail(error, "vkQueuePresentKHR", result);
      return false;
    }
    if (result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR)
      needs_recreate_ = true;
    return true;
  }
  VkImageMemoryBarrier to_transfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  to_transfer.srcAccessMask = 0;
  to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_transfer.oldLayout = output.initialized[image_index]
                              ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
                              : VK_IMAGE_LAYOUT_UNDEFINED;
  to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to_transfer.image = output.images[image_index];
  to_transfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  to_transfer.subresourceRange.levelCount = 1;
  to_transfer.subresourceRange.layerCount = 1;
  vkCmdPipelineBarrier(output.command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &to_transfer);
  if (output.staging_buffer != VK_NULL_HANDLE) {
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {output.extent.width, output.extent.height, 1};
    vkCmdCopyBufferToImage(output.command_buffer, output.staging_buffer,
                           output.images[image_index],
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  } else {
    const double level = output.audio_reactive
                             ? std::clamp(audio_level_ * output.audio_gain, 0.0, 1.0)
                             : 0.0;
    const float brightness = static_cast<float>(1.0 + level);
    const auto surface_color = plugin_surface_colors_.find(output.plugin_handle);
    const auto output_color = plugin_output_colors_.find(output.global_name);
    const auto& base_color = surface_color != plugin_surface_colors_.end()
                                 ? surface_color->second
                                 : output_color != plugin_output_colors_.end()
                                       ? output_color->second
                                       : plugin_clear_color_valid_ ? plugin_clear_color_
                                                                    : output.clear_color;
    const VkClearColorValue color = {{
        std::min(base_color[0] * brightness, 1.0F),
        std::min(base_color[1] * brightness, 1.0F),
        std::min(base_color[2] * brightness, 1.0F),
        base_color[3]}};
    const VkImageSubresourceRange range = {
        VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(output.command_buffer, output.images[image_index],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
  }
  VkImageMemoryBarrier to_present = to_transfer;
  to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_present.dstAccessMask = 0;
  to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  vkCmdPipelineBarrier(output.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &to_present);
  result = vkEndCommandBuffer(output.command_buffer);
  if (result != VK_SUCCESS) {
    fail(error, "vkEndCommandBuffer", result);
    return false;
  }
  VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.waitSemaphoreCount = 1;
  submit.pWaitSemaphores = &output.image_available;
  submit.pWaitDstStageMask = &wait_stage;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &output.command_buffer;
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = &output.render_finished;
  result = vkQueueSubmit(queue_, 1, &submit, output.in_flight);
  if (result != VK_SUCCESS) {
    fail(error, "vkQueueSubmit", result);
    return false;
  }
  VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  present.waitSemaphoreCount = 1;
  present.pWaitSemaphores = &output.render_finished;
  present.swapchainCount = 1;
  present.pSwapchains = &output.swapchain;
  present.pImageIndices = &image_index;
  result = vkQueuePresentKHR(queue_, &present);
  output.initialized[image_index] = true;
  if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR &&
      result != VK_ERROR_OUT_OF_DATE_KHR) {
    fail(error, "vkQueuePresentKHR", result);
    return false;
  }
  if (result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR)
    needs_recreate_ = true;
  return true;
}

bool VulkanRenderer::render_frame(std::string* error) {
  if (!upload_text_atlas(error)) return false;
  for (auto& output : outputs_) {
    if (!output->dirty) continue;
    if (!render_output(*output, error)) return false;
    if (output->frame_submitted) {
      output->dirty = false;
      output->damage.valid = false;
    }
  }
  return true;
}

void VulkanRenderer::destroy_output_frame(OutputFrame& output) {
  if (device_ == VK_NULL_HANDLE) {
    if (instance_ != VK_NULL_HANDLE && output.surface != VK_NULL_HANDLE)
      vkDestroySurfaceKHR(instance_, output.surface, nullptr);
    output = {};
    return;
  }
  for (const auto framebuffer : output.framebuffers)
    if (framebuffer != VK_NULL_HANDLE)
      vkDestroyFramebuffer(device_, framebuffer, nullptr);
  for (const auto view : output.swapchain_views)
    if (view != VK_NULL_HANDLE) vkDestroyImageView(device_, view, nullptr);
  if (output.pipeline != VK_NULL_HANDLE)
    vkDestroyPipeline(device_, output.pipeline, nullptr);
  if (output.solid_pipeline != VK_NULL_HANDLE)
    vkDestroyPipeline(device_, output.solid_pipeline, nullptr);
  if (output.text_pipeline != VK_NULL_HANDLE)
    vkDestroyPipeline(device_, output.text_pipeline, nullptr);
  if (output.pipeline_layout != VK_NULL_HANDLE)
    vkDestroyPipelineLayout(device_, output.pipeline_layout, nullptr);
  if (output.solid_pipeline_layout != VK_NULL_HANDLE)
    vkDestroyPipelineLayout(device_, output.solid_pipeline_layout, nullptr);
  if (output.text_pipeline_layout != VK_NULL_HANDLE)
    vkDestroyPipelineLayout(device_, output.text_pipeline_layout, nullptr);
  if (output.text_descriptor_pool != VK_NULL_HANDLE)
    vkDestroyDescriptorPool(device_, output.text_descriptor_pool, nullptr);
  if (output.text_descriptor_set_layout != VK_NULL_HANDLE)
    vkDestroyDescriptorSetLayout(device_, output.text_descriptor_set_layout, nullptr);
  if (output.descriptor_pool != VK_NULL_HANDLE)
    vkDestroyDescriptorPool(device_, output.descriptor_pool, nullptr);
  if (output.descriptor_set_layout != VK_NULL_HANDLE)
    vkDestroyDescriptorSetLayout(device_, output.descriptor_set_layout, nullptr);
  if (output.render_pass != VK_NULL_HANDLE)
    vkDestroyRenderPass(device_, output.render_pass, nullptr);
  if (output.texture_sampler != VK_NULL_HANDLE)
    vkDestroySampler(device_, output.texture_sampler, nullptr);
  if (output.texture_view != VK_NULL_HANDLE)
    vkDestroyImageView(device_, output.texture_view, nullptr);
  if (output.texture != VK_NULL_HANDLE)
    vkDestroyImage(device_, output.texture, nullptr);
  if (output.texture_memory != VK_NULL_HANDLE)
    vkFreeMemory(device_, output.texture_memory, nullptr);
  if (output.in_flight != VK_NULL_HANDLE)
    vkDestroyFence(device_, output.in_flight, nullptr);
  if (output.render_finished != VK_NULL_HANDLE)
    vkDestroySemaphore(device_, output.render_finished, nullptr);
  if (output.image_available != VK_NULL_HANDLE)
    vkDestroySemaphore(device_, output.image_available, nullptr);
  if (output.command_buffer != VK_NULL_HANDLE)
    vkFreeCommandBuffers(device_, command_pool_, 1, &output.command_buffer);
  if (output.swapchain != VK_NULL_HANDLE)
    vkDestroySwapchainKHR(device_, output.swapchain, nullptr);
  if (output.staging_buffer != VK_NULL_HANDLE)
    vkDestroyBuffer(device_, output.staging_buffer, nullptr);
  if (output.staging_memory != VK_NULL_HANDLE)
    vkFreeMemory(device_, output.staging_memory, nullptr);
  if (output.surface != VK_NULL_HANDLE)
    vkDestroySurfaceKHR(instance_, output.surface, nullptr);
  output = {};
}

}  // namespace lattice::graphics
