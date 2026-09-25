#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>

struct wl_display;
struct wl_output;
struct wl_registry;

namespace lattice::wayland {

struct OutputInfo {
  std::uint32_t global_name = 0;
  std::string name;
  std::string description;
  std::string make;
  std::string model;
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::int32_t width = 0;
  std::int32_t height = 0;
  std::int32_t refresh_millihertz = 0;
  std::int32_t scale = 1;
  std::int32_t transform = 0;
  bool current_mode = false;
  bool ready = false;
};

class OutputManager final {
 public:
  OutputManager();
  OutputManager(const OutputManager&) = delete;
  OutputManager& operator=(const OutputManager&) = delete;
  ~OutputManager();

  bool initialize(std::string* error);
  bool roundtrip(std::string* error);

  const std::map<std::uint32_t, OutputInfo>& outputs() const { return outputs_; }

 private:
  struct OutputState;

  static void registry_global(void* data, wl_registry* registry,
                              std::uint32_t name, const char* interface,
                              std::uint32_t version);
  static void registry_global_remove(void* data, wl_registry* registry,
                                     std::uint32_t name);

  static void output_geometry(void* data, wl_output* output, std::int32_t x,
                              std::int32_t y, std::int32_t physical_width,
                              std::int32_t physical_height, std::int32_t subpixel,
                              const char* make, const char* model,
                              std::int32_t transform);
  static void output_mode(void* data, wl_output* output, std::uint32_t flags,
                          std::int32_t width, std::int32_t height,
                          std::int32_t refresh);
  static void output_done(void* data, wl_output* output);
  static void output_scale(void* data, wl_output* output, std::int32_t factor);
  static void output_name(void* data, wl_output* output, const char* name);
  static void output_description(void* data, wl_output* output,
                                 const char* description);

  void remove_output(std::uint32_t name);

  wl_display* display_ = nullptr;
  wl_registry* registry_ = nullptr;
  std::map<std::uint32_t, std::unique_ptr<OutputState>> states_;
  std::map<std::uint32_t, OutputInfo> outputs_;
};

}  // namespace lattice::wayland
