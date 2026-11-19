#pragma once

#include "wayland_outputs.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>

struct zwlr_layer_surface_v1;
struct wl_callback;
struct wl_surface;

namespace plainroot::wayland {

struct WallpaperSurfaceInfo {
  std::uint32_t output_global_name = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint64_t generation = 0;
  bool configured = false;
  bool closed = false;
  bool frame_ready = true;
};

struct PluginSurfaceInfo {
  void* handle = nullptr;
  std::string plugin_id;
  std::uint32_t output_global_name = 0;
  wl_surface* surface = nullptr;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool configured = false;
  bool closed = false;
  bool frame_ready = true;
};

class WallpaperSurfaceManager final {
 public:
  explicit WallpaperSurfaceManager(OutputManager& outputs);
  WallpaperSurfaceManager(const WallpaperSurfaceManager&) = delete;
  WallpaperSurfaceManager& operator=(const WallpaperSurfaceManager&) = delete;
  ~WallpaperSurfaceManager();

  bool create_for_all_outputs(std::string* error);
  bool sync_plugin_surfaces(std::string* error);
  bool sync(std::string* error);
  bool request_frame_callbacks();
  bool ready_for_frame() const;
  bool request_plugin_frame_callbacks();
  bool ready_for_plugin_frame() const;
  void* create_plugin_surface(std::uint32_t output_global_name,
                              const char* plugin_id, const char* view_id,
                              std::uint32_t layer, std::uint32_t anchors,
                              std::int32_t exclusive_zone,
                              std::uint32_t keyboard_interactivity,
                              std::uint32_t width, std::uint32_t height);
  void destroy_plugin_surface(void* handle);
  void set_debug(bool enabled) { debug_ = enabled; }
  std::uint64_t revision() const { return revision_; }
  const std::map<std::uint32_t, WallpaperSurfaceInfo>& surfaces() const {
    return surfaces_;
  }
  const std::map<void*, PluginSurfaceInfo>& plugin_surfaces() const {
    return plugin_surfaces_info_;
  }
  wl_surface* surface_object(std::uint32_t output_global_name) const;
  OutputManager& outputs() const { return outputs_; }

 private:
  struct SurfaceState;
  struct PluginSurfaceState;

  static void configure(void* data, zwlr_layer_surface_v1* surface,
                        std::uint32_t serial, std::uint32_t width,
                        std::uint32_t height);
  static void closed(void* data, zwlr_layer_surface_v1* surface);
  static void frame_done(void* data, wl_callback* callback,
                         std::uint32_t callback_data);
  static void plugin_surface_configure(void* data,
                                       zwlr_layer_surface_v1* surface,
                                       std::uint32_t serial,
                                       std::uint32_t width,
                                       std::uint32_t height);
  static void plugin_surface_closed(void* data, zwlr_layer_surface_v1* surface);
  static void plugin_frame_done(void* data, wl_callback* callback,
                                std::uint32_t callback_data);
  bool create_for_output(std::uint32_t global_name, std::string* error);
  void destroy_surface(std::uint32_t global_name);

  OutputManager& outputs_;
  std::map<std::uint32_t, std::unique_ptr<SurfaceState>> states_;
  std::map<void*, std::unique_ptr<PluginSurfaceState>> plugin_surfaces_;
  std::map<void*, PluginSurfaceInfo> plugin_surfaces_info_;
  std::map<std::uint32_t, WallpaperSurfaceInfo> surfaces_;
  std::uint64_t revision_ = 0;
  bool debug_ = false;
};

}  // namespace plainroot::wayland
