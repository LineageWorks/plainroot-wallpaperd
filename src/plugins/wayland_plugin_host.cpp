#include "wayland_plugin_host.hpp"

#include <wayland-client-protocol.h>

#include <algorithm>
#include <iterator>

namespace plainroot::plugins {

WaylandPluginHost::WaylandPluginHost(wayland::WallpaperSurfaceManager& surfaces)
    : surfaces_(surfaces) {
  api_.abi_version = PLAINROOT_PLUGIN_ABI_VERSION;
  api_.struct_size = sizeof(api_);
  api_.user_data = this;
  api_.output_count = output_count;
  api_.get_output = get_output;
  api_.create_surface = create_surface;
  api_.destroy_surface = destroy_surface;
}

std::uint32_t WaylandPluginHost::output_count(const plainroot_plugin_host_v1* host) {
  if (host == nullptr || host->user_data == nullptr) return 0;
  const auto* self = static_cast<const WaylandPluginHost*>(host->user_data);
  return static_cast<std::uint32_t>(self->surfaces_.outputs().outputs().size());
}

int WaylandPluginHost::get_output(const plainroot_plugin_host_v1* host,
                                  std::uint32_t index,
                                  plainroot_plugin_output_v1* output) {
  if (host == nullptr || host->user_data == nullptr || output == nullptr ||
      output->struct_size < sizeof(plainroot_plugin_output_v1))
    return 0;
  const auto* self = static_cast<const WaylandPluginHost*>(host->user_data);
  if (index >= self->surfaces_.outputs().outputs().size()) return 0;
  auto it = self->surfaces_.outputs().outputs().begin();
  std::advance(it, index);
  const auto& info = it->second;
  output->global_name = info.global_name;
  output->name = info.name.c_str();
  std::uint32_t width = info.width > 0
      ? static_cast<std::uint32_t>(info.width) : 0;
  std::uint32_t height = info.height > 0
      ? static_cast<std::uint32_t>(info.height) : 0;
  const bool quarter_turn =
      info.transform == WL_OUTPUT_TRANSFORM_90 ||
      info.transform == WL_OUTPUT_TRANSFORM_270 ||
      info.transform == WL_OUTPUT_TRANSFORM_FLIPPED_90 ||
      info.transform == WL_OUTPUT_TRANSFORM_FLIPPED_270;
  if (quarter_turn) std::swap(width, height);
  output->scale = std::max(info.scale, 1);
  output->width = width / static_cast<std::uint32_t>(output->scale);
  output->height = height / static_cast<std::uint32_t>(output->scale);
  return 1;
}

int WaylandPluginHost::create_surface(const plainroot_plugin_host_v1* host,
                                      const char* plugin_id,
                                      const char* view_id,
                                      std::uint32_t output_global,
                                      const plainroot_plugin_surface_options_v1* options,
                                      plainroot_plugin_surface_v1* surface) {
  if (host == nullptr || host->user_data == nullptr || surface == nullptr ||
      surface->struct_size < sizeof(plainroot_plugin_surface_v1) || options == nullptr ||
      options->struct_size < sizeof(plainroot_plugin_surface_options_v1) ||
      options->layer > PLAINROOT_PLUGIN_LAYER_OVERLAY ||
      (options->anchors & ~(PLAINROOT_PLUGIN_ANCHOR_TOP |
                            PLAINROOT_PLUGIN_ANCHOR_RIGHT |
                            PLAINROOT_PLUGIN_ANCHOR_BOTTOM |
                            PLAINROOT_PLUGIN_ANCHOR_LEFT)) != 0 ||
      options->keyboard_interactivity > 2)
    return 0;
  const bool horizontal_stretched =
      (options->anchors & (PLAINROOT_PLUGIN_ANCHOR_LEFT |
                           PLAINROOT_PLUGIN_ANCHOR_RIGHT)) ==
      (PLAINROOT_PLUGIN_ANCHOR_LEFT | PLAINROOT_PLUGIN_ANCHOR_RIGHT);
  const bool vertical_stretched =
      (options->anchors & (PLAINROOT_PLUGIN_ANCHOR_TOP |
                           PLAINROOT_PLUGIN_ANCHOR_BOTTOM)) ==
      (PLAINROOT_PLUGIN_ANCHOR_TOP | PLAINROOT_PLUGIN_ANCHOR_BOTTOM);
  if ((options->width == 0 && !horizontal_stretched) ||
      (options->height == 0 && !vertical_stretched))
    return 0;
  auto* self = static_cast<WaylandPluginHost*>(host->user_data);
  surface->handle = self->surfaces_.create_plugin_surface(
      output_global, plugin_id, view_id, options->layer, options->anchors,
      options->exclusive_zone, options->keyboard_interactivity, options->width,
      options->height);
  return surface->handle != nullptr;
}

void WaylandPluginHost::destroy_surface(const plainroot_plugin_host_v1* host,
                                        plainroot_plugin_surface_v1* surface) {
  if (host == nullptr || host->user_data == nullptr || surface == nullptr) return;
  auto* self = static_cast<WaylandPluginHost*>(host->user_data);
  self->surfaces_.destroy_plugin_surface(surface->handle);
  surface->handle = nullptr;
}

}  // namespace plainroot::plugins
