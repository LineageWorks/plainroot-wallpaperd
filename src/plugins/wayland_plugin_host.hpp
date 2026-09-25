#pragma once

#include "plugin_api.h"

#include "../wayland/wayland_outputs.hpp"

#include <cstdint>

namespace lattice::plugins {

class WaylandPluginHost final {
 public:
  explicit WaylandPluginHost(wayland::OutputManager& outputs);

  const lattice_plugin_host_v1* api() const { return &api_; }

 private:
  static std::uint32_t output_count(const lattice_plugin_host_v1* host);
  static int get_output(const lattice_plugin_host_v1* host, std::uint32_t index,
                        lattice_plugin_output_v1* output);

  wayland::OutputManager& outputs_;
  lattice_plugin_host_v1 api_{};
};

}  // namespace lattice::plugins
