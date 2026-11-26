#include "wallpaper_surfaces.hpp"

#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#include <wayland-client-protocol.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace plainroot::wayland {

struct WallpaperSurfaceManager::SurfaceState {
  WallpaperSurfaceManager* manager = nullptr;
  std::uint32_t output_global_name = 0;
  wl_surface* surface = nullptr;
  zwlr_layer_surface_v1* layer_surface = nullptr;
  wl_callback* frame_callback = nullptr;
};

WallpaperSurfaceManager::WallpaperSurfaceManager(OutputManager& outputs)
    : outputs_(outputs) {}

WallpaperSurfaceManager::~WallpaperSurfaceManager() {
  while (!states_.empty()) destroy_surface(states_.begin()->first);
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

  for (const auto& [global_name, output] : outputs_.outputs()) {
    (void)output;
    if (states_.find(global_name) == states_.end() &&
        outputs_.output_object(global_name) != nullptr &&
        !create_for_output(global_name, error))
      return false;
  }

  if (wl_display_roundtrip(outputs_.display()) < 0) {
    if (error != nullptr)
      *error = "layer-shell configure roundtrip failed: " +
               std::string(std::strerror(errno));
    return false;
  }
  return true;
}

bool WallpaperSurfaceManager::sync(std::string* error) {
  for (auto it = states_.begin(); it != states_.end();) {
    const auto global_name = it->first;
    const auto output = outputs_.outputs().find(global_name);
    const auto surface = surfaces_.find(global_name);
    if (output == outputs_.outputs().end() || surface == surfaces_.end() ||
        surface->second.closed) {
      ++it;
      destroy_surface(global_name);
      it = states_.lower_bound(global_name);
      continue;
    }
    ++it;
  }
  for (const auto& [global_name, output] : outputs_.outputs()) {
    (void)output;
    if (states_.find(global_name) != states_.end()) continue;
    if (outputs_.output_object(global_name) == nullptr) continue;
    if (!create_for_output(global_name, error)) return false;
  }
  if (wl_display_roundtrip(outputs_.display()) < 0) {
    if (error != nullptr)
      *error = "layer-shell configure roundtrip failed: " +
               std::string(std::strerror(errno));
    return false;
  }
  return true;
}

bool WallpaperSurfaceManager::request_frame_callbacks() {
  static const wl_callback_listener listener = {frame_done};
  for (auto& [global_name, state] : states_) {
    auto surface = surfaces_.find(global_name);
    if (surface == surfaces_.end() || surface->second.closed) continue;
    if (state->frame_callback != nullptr) continue;
    state->frame_callback = wl_surface_frame(state->surface);
    if (state->frame_callback == nullptr) return false;
    wl_callback_add_listener(state->frame_callback, &listener, state.get());
    surface->second.frame_ready = false;
  }
  return true;
}

bool WallpaperSurfaceManager::ready_for_frame() const {
  // Clean outputs can hold an uncommitted callback while a dirty one presents.
  for (const auto& [global_name, state] : states_) {
    (void)state;
    const auto surface = surfaces_.find(global_name);
    if (surface != surfaces_.end() && !surface->second.closed &&
        surface->second.frame_ready)
      return true;
  }
  return false;
}

bool WallpaperSurfaceManager::create_for_output(std::uint32_t global_name,
                                                std::string* error) {
  static const zwlr_layer_surface_v1_listener listener = {
      configure,
      closed,
  };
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
      ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "plainroot-wallpaperd");
  if (state->layer_surface == nullptr) {
    if (error != nullptr) *error = "unable to create a layer-shell surface";
    wl_surface_destroy(state->surface);
    return false;
  }
  zwlr_layer_surface_v1_add_listener(state->layer_surface, &listener, state.get());
  zwlr_layer_surface_v1_set_anchor(
      state->layer_surface,
      ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
          ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
          ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
          ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
  zwlr_layer_surface_v1_set_exclusive_zone(state->layer_surface, -1);
  zwlr_layer_surface_v1_set_keyboard_interactivity(
      state->layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
  wl_surface_commit(state->surface);
  surfaces_[global_name].output_global_name = global_name;
  surfaces_[global_name].generation = ++revision_;
  states_.emplace(global_name, std::move(state));
  if (debug_)
    std::fprintf(stderr,
                 "plainroot-wallpaperd: debug: wallpaper surface created: %u\n",
                 global_name);
  return true;
}

void WallpaperSurfaceManager::destroy_surface(std::uint32_t global_name) {
  const auto it = states_.find(global_name);
  if (it == states_.end()) return;
  auto& state = it->second;
  if (state->frame_callback != nullptr)
    wl_callback_destroy(state->frame_callback);
  if (state->layer_surface != nullptr)
    zwlr_layer_surface_v1_destroy(state->layer_surface);
  if (state->surface != nullptr) wl_surface_destroy(state->surface);
  if (debug_)
    std::fprintf(stderr,
                 "plainroot-wallpaperd: debug: wallpaper surface destroyed: %u\n",
                 global_name);
  states_.erase(it);
  surfaces_.erase(global_name);
  ++revision_;
}

void WallpaperSurfaceManager::configure(void* data, zwlr_layer_surface_v1* surface,
                                         std::uint32_t serial,
                                         std::uint32_t width,
                                         std::uint32_t height) {
  auto* state = static_cast<SurfaceState*>(data);
  zwlr_layer_surface_v1_ack_configure(surface, serial);
  auto& info = state->manager->surfaces_[state->output_global_name];
  const bool changed = !info.configured || info.width != width ||
                       info.height != height;
  info.width = width;
  info.height = height;
  info.configured = true;
  info.frame_ready = true;
  if (changed) ++state->manager->revision_;
}

void WallpaperSurfaceManager::closed(void* data, zwlr_layer_surface_v1*) {
  auto* state = static_cast<SurfaceState*>(data);
  state->manager->surfaces_[state->output_global_name].closed = true;
  ++state->manager->revision_;
  if (state->manager->debug_)
    std::fprintf(stderr,
                 "plainroot-wallpaperd: debug: wallpaper surface closed: %u\n",
                 state->output_global_name);
}

void WallpaperSurfaceManager::frame_done(void* data, wl_callback* callback,
                                          std::uint32_t callback_data) {
  (void)callback_data;
  auto* state = static_cast<SurfaceState*>(data);
  if (state->frame_callback == callback) state->frame_callback = nullptr;
  wl_callback_destroy(callback);
  auto& info = state->manager->surfaces_[state->output_global_name];
  info.frame_ready = true;
}

}  // namespace plainroot::wayland
