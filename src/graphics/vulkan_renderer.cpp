#include "vulkan_renderer.hpp"

#include <vulkan/vulkan_wayland.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <sstream>

namespace lattice::graphics {

struct VulkanRenderer::OutputFrame {
  std::uint32_t global_name = 0;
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
  std::array<float, 4> clear_color{0.025F, 0.035F, 0.06F, 1.0F};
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

VkCompositeAlphaFlagBitsKHR choose_composite_alpha(VkCompositeAlphaFlagsKHR supported) {
  constexpr std::array<VkCompositeAlphaFlagBitsKHR, 4> choices = {
      VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
      VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
      VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
      VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
  };
  for (const auto choice : choices)
    if ((supported & choice) != 0) return choice;
  return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

}  // namespace

VulkanRenderer::VulkanRenderer(
    wayland::WallpaperSurfaceManager& surfaces,
    const config::WallpaperConfig& config,
    const std::map<std::uint32_t, assets::LoadedImage>& images)
    : surfaces_(surfaces), config_(&config), images_(images) {}

VulkanRenderer::~VulkanRenderer() {
  shutdown();
}

void VulkanRenderer::shutdown() {
  if (device_ != VK_NULL_HANDLE) vkDeviceWaitIdle(device_);
  for (auto& output : outputs_) destroy_output_frame(*output);
  outputs_.clear();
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
  if (!create_instance(error) || !create_surfaces(error) ||
      !select_device(error) || !create_device(error) ||
      !create_command_pool(error) || !create_output_frames(error)) {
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

bool VulkanRenderer::create_output_frames(std::string* error) {
  for (auto& output : outputs_)
    if (!create_output_frame(output->global_name, output->surface, error))
      return false;
  return true;
}

bool VulkanRenderer::create_output_frame(std::uint32_t global_name,
                                         VkSurfaceKHR surface,
                                         std::string* error) {
  OutputFrame* output = nullptr;
  for (auto& candidate : outputs_)
    if (candidate->global_name == global_name) output = candidate.get();
  if (output == nullptr) return false;
  output->surface_generation = surfaces_.surfaces().at(global_name).generation;
  const auto& output_info = surfaces_.outputs().outputs().at(global_name);
  const auto& settings = config_->for_output(output_info.name);
  output->clear_color = settings.clear_color;
  const auto image = images_.find(global_name);
  output->image = image == images_.end() ? nullptr : &image->second;

  VkSurfaceCapabilitiesKHR capabilities{};
  VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
      physical_device_, surface, &capabilities);
  if (result != VK_SUCCESS) {
    fail(error, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", result);
    return false;
  }
  if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0) {
    if (error != nullptr) *error = "Wayland surface does not support transfer clears";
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
    const auto& info = surfaces_.surfaces().at(global_name);
    output->extent.width = std::clamp(info.width, capabilities.minImageExtent.width,
                                      capabilities.maxImageExtent.width);
    output->extent.height = std::clamp(info.height, capabilities.minImageExtent.height,
                                       capabilities.maxImageExtent.height);
  }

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
  swapchain_info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  swapchain_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  swapchain_info.preTransform = capabilities.currentTransform;
  swapchain_info.compositeAlpha = choose_composite_alpha(
      capabilities.supportedCompositeAlpha);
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
  if (output->image && !create_staging_buffer(*output, error)) return false;
  return result == VK_SUCCESS;
}

bool VulkanRenderer::create_staging_buffer(OutputFrame& output,
                                           std::string* error) {
  const std::size_t size = static_cast<std::size_t>(output.extent.width) *
                           output.extent.height * 4;
  std::vector<std::uint8_t> pixels(size);
  const double source_aspect = static_cast<double>(output.image->width) /
                               static_cast<double>(output.image->height);
  const double target_aspect = static_cast<double>(output.extent.width) /
                               static_cast<double>(output.extent.height);
  std::uint32_t crop_x = 0, crop_y = 0, crop_width = output.image->width,
                crop_height = output.image->height;
  if (source_aspect > target_aspect) {
    crop_width = static_cast<std::uint32_t>(output.image->height * target_aspect);
    crop_x = (output.image->width - crop_width) / 2;
  } else if (source_aspect < target_aspect) {
    crop_height = static_cast<std::uint32_t>(output.image->width / target_aspect);
    crop_y = (output.image->height - crop_height) / 2;
  }
  const bool blue_first = output.format == VK_FORMAT_B8G8R8A8_UNORM;
  for (std::uint32_t y = 0; y < output.extent.height; ++y) {
    const std::uint32_t source_y = crop_y +
        static_cast<std::uint64_t>(y) * crop_height / output.extent.height;
    for (std::uint32_t x = 0; x < output.extent.width; ++x) {
      const std::uint32_t source_x = crop_x +
          static_cast<std::uint64_t>(x) * crop_width / output.extent.width;
      const auto* source = output.image->rgba.data() +
          (static_cast<std::size_t>(source_y) * output.image->width + source_x) * 4;
      auto* destination = pixels.data() +
          (static_cast<std::size_t>(y) * output.extent.width + x) * 4;
      destination[0] = source[blue_first ? 2 : 0];
      destination[1] = source[1];
      destination[2] = source[blue_first ? 0 : 2];
      destination[3] = source[3];
    }
  }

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
  std::memcpy(mapped, pixels.data(), size);
  vkUnmapMemory(device_, output.staging_memory);
  return true;
}

bool VulkanRenderer::render_output(OutputFrame& output, std::string* error) {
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
  if (result == VK_ERROR_OUT_OF_DATE_KHR) return true;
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
    const VkClearColorValue color = {{output.clear_color[0], output.clear_color[1],
                                      output.clear_color[2], output.clear_color[3]}};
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
  return true;
}

bool VulkanRenderer::render_frame(std::string* error) {
  for (auto& output : outputs_)
    if (!render_output(*output, error)) return false;
  return true;
}

void VulkanRenderer::destroy_output_frame(OutputFrame& output) {
  if (device_ == VK_NULL_HANDLE) return;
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
