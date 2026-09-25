#include "wallpaper_surfaces.hpp"

#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#include <wayland-client-protocol.h>

#include <cerrno>
#include <cstring>

namespace lattice::wayland {

struct WallpaperSurfaceManager::SurfaceState {
  WallpaperSurfaceManager* manager = nullptr;
  std::uint32_t output_global_name = 0;
  wl_surface* surface = nullptr;
  zwlr_layer_surface_v1* layer_surface = nullptr;
};

WallpaperSurfaceManager::WallpaperSurfaceManager(OutputManager& outputs)
    : outputs_(outputs) {}

WallpaperSurfaceManager::~WallpaperSurfaceManager() {
  for (auto& [global_name, state] : states_) {
    (void)global_name;
    if (state->layer_surface != nullptr)
      zwlr_layer_surface_v1_destroy(state->layer_surface);
    if (state->surface != nullptr) wl_surface_destroy(state->surface);
  }
}

wl_surface* WallpaperSurfaceManager::surface_object(
    std::uint32_t output_global_name) const {
  const auto it = states_.find(output_global_name);
  return it == states_.end() ? nullptr : it->second->surface;
}

bool WallpaperSurfaceManager::create_for_all_outputs(std::string* error) {
  if (outputs_.compositor() == nullptr || outputs_.layer_shell() == nullptr) {
    if (error != nullptr)
      *error = "the compositor and layer-shell globals are required";
    return false;
  }

  static const zwlr_layer_surface_v1_listener listener = {
      configure,
      closed,
  };

  for (const auto& [global_name, output] : outputs_.outputs()) {
    if (outputs_.output_object(global_name) == nullptr) continue;

    auto state = std::make_unique<SurfaceState>();
    state->manager = this;
    state->output_global_name = global_name;
    state->surface = wl_compositor_create_surface(outputs_.compositor());
    if (state->surface == nullptr) {
      if (error != nullptr) *error = "unable to create a Wayland surface";
      return false;
    }

    state->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        outputs_.layer_shell(), state->surface,
        outputs_.output_object(global_name),
        ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "lattice-wallpaperd");
    if (state->layer_surface == nullptr) {
      if (error != nullptr) *error = "unable to create a layer-shell surface";
      wl_surface_destroy(state->surface);
      state->surface = nullptr;
      return false;
    }

    zwlr_layer_surface_v1_add_listener(state->layer_surface, &listener,
                                       state.get());
    zwlr_layer_surface_v1_set_anchor(
        state->layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
    // A wallpaper must extend under panels and other exclusive surfaces.
    zwlr_layer_surface_v1_set_exclusive_zone(state->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        state->layer_surface,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    wl_surface_commit(state->surface);

    surfaces_[global_name].output_global_name = global_name;
    states_.emplace(global_name, std::move(state));
  }

  if (wl_display_roundtrip(outputs_.display()) < 0) {
    if (error != nullptr)
      *error = "layer-shell configure roundtrip failed: " +
               std::string(std::strerror(errno));
    return false;
  }
  return true;
}

void WallpaperSurfaceManager::configure(void* data, zwlr_layer_surface_v1* surface,
                                         std::uint32_t serial,
                                         std::uint32_t width,
                                         std::uint32_t height) {
  auto* state = static_cast<SurfaceState*>(data);
  zwlr_layer_surface_v1_ack_configure(surface, serial);
  auto& info = state->manager->surfaces_[state->output_global_name];
  info.width = width;
  info.height = height;
  info.configured = true;
}

void WallpaperSurfaceManager::closed(void* data, zwlr_layer_surface_v1*) {
  auto* state = static_cast<SurfaceState*>(data);
  state->manager->surfaces_[state->output_global_name].closed = true;
}

}  // namespace lattice::wayland
