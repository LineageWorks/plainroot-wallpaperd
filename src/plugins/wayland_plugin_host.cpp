#include "wayland_plugin_host.hpp"

#include <algorithm>
#include <iterator>

namespace lattice::plugins {

WaylandPluginHost::WaylandPluginHost(wayland::OutputManager& outputs)
    : outputs_(outputs) {
  api_.abi_version = LATTICE_PLUGIN_ABI_VERSION;
  api_.struct_size = sizeof(api_);
  api_.user_data = this;
  api_.output_count = output_count;
  api_.get_output = get_output;
}

std::uint32_t WaylandPluginHost::output_count(const lattice_plugin_host_v1* host) {
  if (host == nullptr || host->user_data == nullptr) return 0;
  const auto* self = static_cast<const WaylandPluginHost*>(host->user_data);
  return static_cast<std::uint32_t>(self->outputs_.outputs().size());
}

int WaylandPluginHost::get_output(const lattice_plugin_host_v1* host,
                                  std::uint32_t index,
                                  lattice_plugin_output_v1* output) {
  if (host == nullptr || host->user_data == nullptr || output == nullptr ||
      output->struct_size < sizeof(lattice_plugin_output_v1))
    return 0;
  const auto* self = static_cast<const WaylandPluginHost*>(host->user_data);
  if (index >= self->outputs_.outputs().size()) return 0;
  auto it = self->outputs_.outputs().begin();
  std::advance(it, index);
  const auto& info = it->second;
  output->global_name = info.global_name;
  output->name = info.name.c_str();
  output->width = info.width > 0 ? static_cast<std::uint32_t>(info.width) : 0;
  output->height = info.height > 0 ? static_cast<std::uint32_t>(info.height) : 0;
  output->scale = std::max(info.scale, 1);
  return 1;
}

}  // namespace lattice::plugins
