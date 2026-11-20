#include <vulkan/vulkan.h>
#include <wayland-client-core.h>

#include "wayland/wayland_outputs.hpp"
#include "wayland/wallpaper_surfaces.hpp"
#include "graphics/vulkan_renderer.hpp"
#include "config/wallpaper_config.hpp"
#include <plainroot/image/image.hpp>
#include "audio/pipewire_capture.hpp"
#include "scene/audio_reactive_scene.hpp"
#include "plugins/wayland_plugin_host.hpp"
#include "plugins/canvas_theme.hpp"
#include "plugins/plugin_loader.hpp"
#include "runtime_control.hpp"
#include "settings/wallpaper_state.hpp"

#include <plainroot/render/render.h>
#include <plainroot/settings/client.h>
#include <plainroot/audio/audio.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <cmath>
#include <chrono>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <vector>
#include <poll.h>

namespace {

volatile std::sig_atomic_t reload_requested = 0;
volatile std::sig_atomic_t stop_requested = 0;

void request_reload(int signal_number) {
  if (signal_number == SIGHUP) reload_requested = 1;
  if (signal_number == SIGINT || signal_number == SIGTERM) stop_requested = 1;
}

bool install_signal_handler(int signal_number) {
  struct sigaction action{};
  action.sa_handler = request_reload;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  return sigaction(signal_number, &action, nullptr) == 0;
}

bool wait_for_wayland_events(wl_display* display, std::string* error) {
  if (display == nullptr) {
    if (error != nullptr) *error = "Wayland display is not available";
    return false;
  }
  const int fd = wl_display_get_fd(display);
  if (fd < 0) {
    if (error != nullptr) *error = "unable to get Wayland display file descriptor";
    return false;
  }
  struct pollfd descriptor{fd, POLLIN, 0};
  const int result = poll(&descriptor, 1, 100);
  if (result < 0) {
    // Signals such as SIGHUP are handled by setting a flag. Let the main
    // loop observe it instead of treating an interrupted wait as a failure.
    if (errno == EINTR) return true;
    if (error != nullptr) *error = "Wayland event wait failed";
    return false;
  }
  if (result == 0) return true;
  if (wl_display_dispatch(display) < 0) {
    // SIGHUP can arrive after poll reports Wayland data but while libwayland
    // is dispatching it. That interruption is expected; the next main-loop
    // iteration will process the pending reload request.
    if (errno == EINTR) return true;
    if (error != nullptr) *error = "Wayland event dispatch failed";
    return false;
  }
  return true;
}

struct WallpaperSettingUpdate {
  std::string output_name;
  std::uint64_t revision = 0;
};

struct WallpaperSettingQueue {
  std::vector<WallpaperSettingUpdate> updates;
};

void wallpaper_setting_changed(void* user_data, const char* output_name,
                               const char* wallpaper_path) {
  auto* queue = static_cast<WallpaperSettingQueue*>(user_data);
  if (queue == nullptr || output_name == nullptr || wallpaper_path == nullptr)
    return;
  try {
    queue->updates.push_back({output_name, 0});
  } catch (...) {
  }
}

void wallpaper_state_changed(void* user_data, const char* output_name,
                             std::uint64_t revision) {
  auto* queue = static_cast<WallpaperSettingQueue*>(user_data);
  if (queue == nullptr || output_name == nullptr) return;
  try {
    queue->updates.push_back({output_name, revision});
  } catch (...) {
  }
}

struct ThemeSettingQueue {
  bool changed = false;
};

void theme_setting_changed(void* user_data, plainroot_settings_key_v1 key,
                           const char* value) {
  auto* queue = static_cast<ThemeSettingQueue*>(user_data);
  if (queue == nullptr || value == nullptr ||
      (key != PLAINROOT_SETTINGS_KEY_ACTIVE_THEME &&
       key != PLAINROOT_SETTINGS_KEY_COLOR_SCHEME))
    return;
  queue->changed = true;
}

bool read_selected_canvas_theme(
    plainroot_settings_client* settings_client,
    plainroot_plugin_canvas_theme_v1* theme, std::string* error) {
  if (settings_client == nullptr || theme == nullptr) {
    if (error != nullptr) *error = "settings client or theme output is null";
    return false;
  }
  std::array<char, 1024> active_theme{};
  std::array<char, 64> color_scheme{};
  std::array<char, 256> default_output{};
  std::array<char, 512> settings_error{};
  const auto result = plainroot_settings_client_get_selection_snapshot_v1(
      settings_client, active_theme.data(), active_theme.size(),
      color_scheme.data(), color_scheme.size(), default_output.data(),
      default_output.size(), settings_error.data(), settings_error.size());
  if (result != PLAINROOT_SETTINGS_RESULT_OK) {
    if (error != nullptr) *error = settings_error.data();
    return false;
  }
  return plainroot::plugins::load_canvas_theme(active_theme.data(),
                                               color_scheme.data(), theme,
                                               error);
}

bool has_argument(int argc, char** argv, const char* wanted);

void debug_log(bool enabled, const char* format, ...) {
  if (!enabled) return;
  std::fputs("plainroot-wallpaperd: debug: ", stderr);
  va_list arguments;
  va_start(arguments, format);
  std::vfprintf(stderr, format, arguments);
  va_end(arguments);
  std::fputc('\n', stderr);
}

bool validate_config_images(const plainroot::config::WallpaperConfig& config,
                            std::string* error) {
  std::set<std::string> paths;
  if (!config.defaults.image_path.empty()) paths.insert(config.defaults.image_path);
  for (const auto& [name, settings] : config.outputs) {
    (void)name;
    if (!settings.image_path.empty()) paths.insert(settings.image_path);
  }
  for (const auto& [name, settings] : config.runtime_output_overrides) {
    (void)name;
    if (!settings.image_path.empty()) paths.insert(settings.image_path);
  }
  for (const auto& path : paths) {
    plainroot::image::Image image;
    std::string image_error;
    if (!plainroot::image::Image::load_file(path, &image, &image_error)) {
      if (error != nullptr) *error = image_error;
      return false;
    }
  }
  return true;
}

bool validate_config_plugins(const plainroot::config::WallpaperConfig& config,
                             std::string* error) {
  plainroot::plugins::PluginRegistry registry;
  for (const auto& plugin : config.plugins) {
    if (!registry.load(plugin.path, error)) return false;
  }
  return true;
}

int dependency_smoke_test() {
  lua_State* lua = luaL_newstate();
  if (lua == nullptr) {
    std::fprintf(stderr, "plainroot-wallpaperd: Lua initialization failed\n");
    return 1;
  }

  uint32_t vulkan_version = VK_MAKE_API_VERSION(0, 1, 0, 0);
  if (vkEnumerateInstanceVersion(&vulkan_version) != VK_SUCCESS) {
    std::fprintf(stderr, "plainroot-wallpaperd: Vulkan is unavailable\n");
    lua_close(lua);
    return 1;
  }

  plainroot_audio_options_v1 audio_options{};
  plainroot_audio_capture* audio_capture = nullptr;
  char audio_error[512]{};
  if (plainroot_audio_options_default_v1(&audio_options) !=
          PLAINROOT_AUDIO_RESULT_OK ||
      plainroot_audio_capture_create_v1(&audio_options, &audio_capture,
                                      audio_error, sizeof(audio_error)) !=
          PLAINROOT_AUDIO_RESULT_OK) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", audio_error);
    lua_close(lua);
    return 1;
  }
  plainroot_audio_capture_destroy_v1(audio_capture);

  lua_close(lua);
  return 0;
}

int audio_test(bool debug) {
  stop_requested = 0;
  if (!install_signal_handler(SIGINT) || !install_signal_handler(SIGTERM)) {
    std::fprintf(stderr, "plainroot-wallpaperd: unable to install signal handlers\n");
    return 1;
  }
  plainroot::audio::PipeWireCapture capture;
  capture.set_debug(debug);
  std::string error;
  if (!capture.start(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  std::printf("plainroot-wallpaperd: audio test running; press Ctrl-C to stop\n");
  std::uint64_t last_sequence = 0;
  while (stop_requested == 0) {
    const auto snapshot = capture.latest_snapshot();
    if (snapshot.sequence != last_sequence) {
      last_sequence = snapshot.sequence;
      float waveform_peak = 0.0F;
      for (const float value : snapshot.waveform)
        waveform_peak = std::max(waveform_peak, std::abs(value));
      double spectrum_peak = 0.0;
      for (const double value : snapshot.spectrum)
        spectrum_peak = std::max(spectrum_peak, value);
      std::printf("audio: state=%s sequence=%llu timestamp=%llu peak=%0.3f "
                  "spectrum=%0.3f%s%s\n",
                  capture.streaming() ? "streaming" : "waiting",
                  static_cast<unsigned long long>(snapshot.sequence),
                  static_cast<unsigned long long>(snapshot.timestamp_ns),
                  waveform_peak, spectrum_peak,
                  snapshot.silent ? " silent" : "",
                  snapshot.underrun ? " underrun" : "");
      std::fflush(stdout);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  capture.stop();
  return 0;
}

int list_outputs() {
  plainroot::wayland::OutputManager manager;
  std::string error;
  if (!manager.initialize(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }

  for (const auto& [global_name, output] : manager.outputs()) {
    const std::string fallback_name =
        output.make.empty() && output.model.empty()
            ? "output-" + std::to_string(global_name)
            : output.make.empty()
                  ? output.model
                  : output.model.empty() ? output.make
                                         : output.make + " " + output.model;
    const std::string& display_name =
        output.name.empty() ? fallback_name : output.name;
    std::printf("%u: %s (%dx%d, scale %d)\n", global_name, display_name.c_str(),
                output.width, output.height, output.scale);
  }
  return 0;
}

int create_wallpaper_surfaces() {
  plainroot::wayland::OutputManager outputs;
  std::string error;
  if (!outputs.initialize(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  plainroot::wayland::WallpaperSurfaceManager surfaces(outputs);
  if (!surfaces.create_for_all_outputs(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  for (const auto& [global_name, surface] : surfaces.surfaces()) {
    std::printf("surface for output %u configured at %ux%u\n", global_name,
                surface.width, surface.height);
  }
  return 0;
}

int run_renderer(bool continuous, bool debug, bool headless,
                 plainroot::config::WallpaperConfig config,
                 const std::string& config_path) {
  const bool settings_backed = continuous && config_path.empty();
  if (settings_backed) {
    config.defaults.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
    config.defaults.image_path.clear();
    config.defaults.image_enabled = false;
    config.defaults.audio_reactive = false;
    config.defaults.audio_gain = 1.0F;
  }
  std::string detach_error;
  if (headless &&
      !plainroot::wallpaperd::runtime::daemonize(&detach_error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", detach_error.c_str());
    return 1;
  }
  plainroot::wallpaperd::runtime::PidFile pid_file;
  if (continuous && !pid_file.create(&detach_error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", detach_error.c_str());
    return 1;
  }
  debug_log(debug, "configuration file: %s",
            config_path.empty() ? "<built-in defaults>" : config_path.c_str());
  if (continuous) {
    if (!install_signal_handler(SIGINT) || !install_signal_handler(SIGTERM) ||
        (!config_path.empty() && !install_signal_handler(SIGHUP))) {
      std::fprintf(stderr, "plainroot-wallpaperd: unable to install signal handlers\n");
      return 1;
    }
  }
  plainroot::wayland::OutputManager outputs;
  outputs.set_debug(debug);
  std::string error;
  if (!outputs.initialize(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  std::array<char, 512> settings_error{};
  using SettingsClientPtr = std::unique_ptr<
      plainroot_settings_client,
      decltype(&plainroot_settings_client_destroy)>;
  SettingsClientPtr settings_client(
      plainroot_settings_client_create_v1(settings_error.data(),
                                        settings_error.size()),
      plainroot_settings_client_destroy);
  WallpaperSettingQueue setting_updates;
  ThemeSettingQueue theme_setting_updates;
  plainroot_plugin_canvas_theme_v1 selected_canvas_theme{};
  bool have_selected_canvas_theme = false;
  const bool settings_available = settings_client != nullptr;
  if (!settings_available) {
    if (settings_backed) {
      std::fprintf(stderr,
                   "plainroot-wallpaperd: Settingsd unavailable; unassigned outputs remain black: %s\n",
                   settings_error.data());
    } else {
      std::fprintf(stderr,
                   "plainroot-wallpaperd: settings service unavailable; using Lua wallpaper configuration: %s\n",
                   settings_error.data());
    }
  } else {
    if (settings_backed) {
      const auto subscribe_result =
          plainroot_settings_client_subscribe_wallpaper_state_changes_v1(
              settings_client.get(), wallpaper_state_changed, &setting_updates);
      if (subscribe_result != PLAINROOT_SETTINGS_RESULT_OK)
        std::fprintf(stderr,
                     "plainroot-wallpaperd: unable to subscribe to wallpaper state changes\n");
    } else {
      (void)plainroot_settings_client_subscribe_wallpaper_changes_v1(
          settings_client.get(), wallpaper_setting_changed, &setting_updates);
    }
    if (plainroot_settings_client_subscribe_changes_v1(
            settings_client.get(), theme_setting_changed,
            &theme_setting_updates) != PLAINROOT_SETTINGS_RESULT_OK)
      std::fprintf(stderr,
                   "plainroot-wallpaperd: unable to subscribe to theme changes; using the visualizer fallback palette\n");
    std::string theme_error;
    have_selected_canvas_theme = read_selected_canvas_theme(
        settings_client.get(), &selected_canvas_theme, &theme_error);
    if (!have_selected_canvas_theme)
      std::fprintf(stderr,
                   "plainroot-wallpaperd: Canvas theme unavailable; using the visualizer fallback palette: %s\n",
                   theme_error.c_str());
    if (settings_backed) {
      for (const auto& [global_name, output] : outputs.outputs()) {
        (void)global_name;
        if (output.name.empty()) continue;
        plainroot::wallpaperd::settings::WallpaperSnapshot snapshot;
        std::string wallpaper_error;
        if (!plainroot::wallpaperd::settings::read_wallpaper_snapshot(
                settings_client.get(), output.name, &snapshot,
                &wallpaper_error)) {
          std::fprintf(stderr,
                       "plainroot-wallpaperd: cannot read wallpaper state for %s; keeping black: %s\n",
                       output.name.c_str(), wallpaper_error.c_str());
          continue;
        }
        config.runtime_output_overrides[output.name] =
            std::move(snapshot.render_settings);
        debug_log(debug, "loaded Settingsd wallpaper state for %s at revision %llu",
                  output.name.c_str(),
                  static_cast<unsigned long long>(snapshot.state.revision));
      }
    } else {
      for (const auto& [global_name, output] : outputs.outputs()) {
        (void)global_name;
        if (output.name.empty()) continue;
        std::array<char, 4096> wallpaper_path{};
        settings_error.fill('\0');
        const auto result =
            plainroot_settings_client_get_wallpaper_for_output_v1(
                settings_client.get(), output.name.c_str(), wallpaper_path.data(),
                wallpaper_path.size(), settings_error.data(),
                settings_error.size());
        if (result != PLAINROOT_SETTINGS_RESULT_OK) {
          std::fprintf(stderr,
                       "plainroot-wallpaperd: unable to read appearance settings; using Lua wallpaper configuration: %s\n",
                       settings_error.data());
          break;
        }
        if (wallpaper_path[0] == '\0') continue;
        auto runtime_settings = config.for_output(output.name);
        // Persistent appearance settings own the wallpaper path only. Keep the
        // Lua plugin list and its settings unchanged for this runtime.
        runtime_settings.image_path = wallpaper_path.data();
        runtime_settings.image_enabled = true;
        plainroot::image::Image image_check;
        std::string image_error;
        if (!plainroot::image::Image::load_file(runtime_settings.image_path,
                                              &image_check, &image_error)) {
          std::fprintf(stderr,
                       "plainroot-wallpaperd: ignoring invalid appearance wallpaper for %s: %s\n",
                       output.name.c_str(), image_error.c_str());
          continue;
        }
        config.runtime_output_overrides[output.name] =
            std::move(runtime_settings);
        debug_log(debug, "appearance wallpaper for %s: %s",
                  output.name.c_str(), wallpaper_path.data());
      }
    }
  }
  const auto reconnect_settings_client = [&]() {
    if (settings_client != nullptr || !settings_backed) return;
    settings_error.fill('\0');
    settings_client.reset(plainroot_settings_client_create_v1(
        settings_error.data(), settings_error.size()));
    if (settings_client == nullptr) {
      std::fprintf(stderr,
                   "plainroot-wallpaperd: Settingsd connection unavailable; outputs remain black: %s\n",
                   settings_error.data());
      return;
    }
    if (plainroot_settings_client_subscribe_wallpaper_state_changes_v1(
            settings_client.get(), wallpaper_state_changed,
            &setting_updates) != PLAINROOT_SETTINGS_RESULT_OK)
      std::fprintf(stderr,
                   "plainroot-wallpaperd: unable to subscribe to wallpaper state changes\n");
    if (plainroot_settings_client_subscribe_changes_v1(
            settings_client.get(), theme_setting_changed,
            &theme_setting_updates) != PLAINROOT_SETTINGS_RESULT_OK)
      std::fprintf(stderr,
                   "plainroot-wallpaperd: unable to subscribe to theme changes\n");
    for (const auto& [global_name, output] : outputs.outputs()) {
      (void)global_name;
      if (!output.name.empty()) setting_updates.updates.push_back({output.name, 0});
    }
    debug_log(debug, "connected to Settingsd; refreshing output assignments");
  };
  plainroot::wayland::WallpaperSurfaceManager surfaces(outputs);
  surfaces.set_debug(debug);
  if (!surfaces.create_for_all_outputs(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  plainroot::audio::VisualizerProcessLock visualizer_lock;
  plainroot::plugins::WaylandPluginHost plugin_host(surfaces,
                                                     visualizer_lock);
  if (have_selected_canvas_theme &&
      !plugin_host.set_canvas_theme(selected_canvas_theme)) {
    have_selected_canvas_theme = false;
    std::fprintf(stderr,
                 "plainroot-wallpaperd: selected Canvas theme was rejected; using the visualizer fallback palette\n");
  }
  std::string plugin_error;
  auto plugin_runtime = plainroot::plugins::PluginRuntime::prepare(
      config.plugins, plugin_host.api(), &plugin_error);
  if (plugin_runtime == nullptr) {
    std::fprintf(stderr, "plainroot-wallpaperd: plugin startup failed: %s\n",
                 plugin_error.c_str());
    return 1;
  }
  if (!surfaces.sync_plugin_surfaces(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  debug_log(debug, "prepared %zu plugin(s)", plugin_runtime->size());
  for (const auto& plugin_id : plugin_runtime->plugin_ids())
    debug_log(debug, "loaded plugin: %s", plugin_id.c_str());
  for (const auto& [name, settings] : config.outputs) {
    (void)settings;
    const auto connected = std::any_of(
        outputs.outputs().begin(), outputs.outputs().end(),
        [&name](const auto& entry) { return entry.second.name == name; });
    if (!connected)
      std::fprintf(stderr,
                   "plainroot-wallpaperd: warning: configured output is not connected: %s\n",
                   name.c_str());
  }
  std::map<std::uint32_t, plainroot::image::Image> images;
  const auto load_images = [&](const plainroot::config::WallpaperConfig& settings_config,
                               std::map<std::uint32_t,
                                        plainroot::image::Image>* destination)
      -> bool {
    if (destination == nullptr) return false;
    auto& target = *destination;
    for (auto it = target.begin(); it != target.end();) {
      if (outputs.outputs().find(it->first) == outputs.outputs().end() ||
          settings_config.for_output(outputs.outputs().at(it->first).name)
              .image_path.empty())
        it = target.erase(it);
      else
        ++it;
    }
    debug_log(debug, "loading images for %zu output(s)", outputs.outputs().size());
    for (const auto& [global_name, output] : outputs.outputs()) {
      const auto& settings = settings_config.for_output(output.name);
      if (settings.image_path.empty()) {
        debug_log(debug, "output %u (%s): solid color fallback", global_name,
                  output.name.c_str());
        continue;
      }
      if (target.find(global_name) != target.end()) {
        debug_log(debug, "output %u (%s): preserving loaded image", global_name,
                  output.name.c_str());
        continue;
      }
      debug_log(debug, "output %u (%s): loading %s", global_name,
                output.name.c_str(), settings.image_path.c_str());
      plainroot::image::Image image;
      std::string image_error;
      if (!plainroot::image::Image::load_file(settings.image_path, &image,
                                            &image_error)) {
        std::fprintf(stderr, "plainroot-wallpaperd: output %s: %s\n",
                     output.name.c_str(), image_error.c_str());
        if (settings_backed) continue;
        return false;
      }
      target.emplace(global_name, std::move(image));
    }
    return true;
  };
  const auto refresh_settings_config = [&outputs, &settings_client,
                                        settings_backed, debug](
      const plainroot::config::WallpaperConfig& current,
      const std::set<std::string>& output_names,
      plainroot::config::WallpaperConfig* replacement,
      bool* connected_output_changed) {
    if (replacement == nullptr || connected_output_changed == nullptr)
      return;
    *replacement = current;
    *connected_output_changed = false;
    if (!settings_backed || settings_client == nullptr) return;
    for (const auto& output_name : output_names) {
      if (output_name.empty()) continue;
      plainroot::wallpaperd::settings::WallpaperSnapshot snapshot;
      std::string wallpaper_error;
      if (!plainroot::wallpaperd::settings::read_wallpaper_snapshot(
              settings_client.get(), output_name, &snapshot,
              &wallpaper_error)) {
        std::fprintf(stderr,
                     "plainroot-wallpaperd: cannot refresh wallpaper state for %s; keeping last rendered state: %s\n",
                     output_name.c_str(), wallpaper_error.c_str());
        continue;
      }
      const auto& previous = current.for_output(output_name);
      const bool changed =
          !plainroot::wallpaperd::settings::same_render_settings(
              previous, snapshot.render_settings);
      const bool connected = std::any_of(
          outputs.outputs().begin(), outputs.outputs().end(),
          [&output_name](const auto& entry) {
            return entry.second.name == output_name;
          });
      if (connected && changed) *connected_output_changed = true;
      replacement->runtime_output_overrides[output_name] =
          std::move(snapshot.render_settings);
      debug_log(debug, "refreshed Settingsd wallpaper state for %s at revision %llu",
                output_name.c_str(),
                static_cast<unsigned long long>(snapshot.state.revision));
    }
  };
  if (!load_images(config, &images)) return 1;
  auto renderer = std::make_unique<plainroot::graphics::VulkanRenderer>(
      surfaces, config, images);
  if (!renderer->initialize(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  debug_log(debug, "Vulkan renderer initialized for %zu output(s)",
            outputs.outputs().size());
  std::unique_ptr<plainroot::audio::PipeWireCapture> audio_capture;
  plainroot::wallpaperd::runtime::StatusFile status_file;
  plainroot::scene::AudioReactiveScene scene;
  const auto config_requires_audio = [&outputs](
      const plainroot::config::WallpaperConfig& candidate,
      const plainroot::plugins::PluginRuntime& runtime) {
    if (runtime.requires_audio()) return true;
    for (const auto& [global_name, output] : outputs.outputs()) {
      (void)global_name;
      if (candidate.for_output(output.name).audio_reactive) return true;
    }
    return false;
  };
  const auto create_audio_capture =
      [&](const plainroot::plugins::PluginRuntime& runtime,
          std::string* capture_error)
      -> std::unique_ptr<plainroot::audio::PipeWireCapture> {
    if (capture_error != nullptr) capture_error->clear();
    auto capture = std::make_unique<plainroot::audio::PipeWireCapture>();
    capture->set_debug(debug);
    std::size_t spectrum_samples = 2048;
    int spectrum_autosens = 1;
    double spectrum_noise_reduction = 0.35;
    int spectrum_low_cutoff = 50;
    int spectrum_high_cutoff = 10000;
    const auto* settings = runtime.settings_for_plugin("sound-visualizer");
    bool settings_valid = true;
    auto setting_number = [&](const std::string& key, double fallback) {
      if (settings == nullptr) return fallback;
      const auto found = settings->find(key);
      if (found == settings->end()) return fallback;
      char* end = nullptr;
      const double value = std::strtod(found->second.c_str(), &end);
      if (end == found->second.c_str() || *end != '\0' ||
          !std::isfinite(value)) {
        if (capture_error != nullptr)
          *capture_error = "sound-visualizer setting " + key +
                           " must be a finite number";
        settings_valid = false;
        return fallback;
      }
      return value;
    };
    spectrum_samples = static_cast<std::size_t>(std::clamp(
        setting_number("sample_count", 2048.0), 1.0, 2048.0));
    spectrum_autosens = setting_number("spectrum_autosens", 1.0) >= 0.5 ? 1 : 0;
    spectrum_noise_reduction = std::clamp(
        setting_number("spectrum_noise_reduction", 0.35), 0.0, 1.0);
    spectrum_low_cutoff = static_cast<int>(std::max(
        1.0, setting_number("spectrum_low_cutoff", 50.0)));
    spectrum_high_cutoff = static_cast<int>(std::max(
        static_cast<double>(spectrum_low_cutoff + 1),
        setting_number("spectrum_high_cutoff", 10000.0)));
    if (!settings_valid) return nullptr;
    if (!capture->configure_spectrum(
            spectrum_samples, spectrum_autosens, spectrum_noise_reduction,
            spectrum_low_cutoff, spectrum_high_cutoff, capture_error)) {
      return nullptr;
    }
    debug_log(debug, "Cava configured: %zu bins, autosens %d, noise reduction %.2f, "
                    "cutoffs %d-%d Hz",
              spectrum_samples, spectrum_autosens, spectrum_noise_reduction,
              spectrum_low_cutoff, spectrum_high_cutoff);
    if (!capture->start(capture_error))
      return nullptr;
    return capture;
  };
  if (continuous && config_requires_audio(config, *plugin_runtime)) {
    audio_capture = create_audio_capture(*plugin_runtime, &error);
    if (audio_capture == nullptr) {
      if (settings_backed) {
        std::fprintf(stderr,
                     "plainroot-wallpaperd: audio-reactive wallpaper is disabled until PipeWire is available: %s\n",
                     error.c_str());
      } else {
        std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
        return 1;
      }
    }
  }
  const auto sync_audio_capture_for_settings =
      [&](const plainroot::config::WallpaperConfig& settings_config) {
        if (!settings_backed || !continuous) return;
        if (config_requires_audio(settings_config, *plugin_runtime)) {
          if (audio_capture != nullptr) return;
          std::string capture_error;
          audio_capture = create_audio_capture(*plugin_runtime,
                                               &capture_error);
          if (audio_capture == nullptr)
            std::fprintf(stderr,
                         "plainroot-wallpaperd: audio-reactive wallpaper remains inactive: %s\n",
                         capture_error.c_str());
        } else {
          audio_capture.reset();
        }
      };
  if (continuous) {
    std::string status_error;
    if (!status_file.publish(config_path, plugin_runtime->plugin_ids(),
                             &status_error)) {
      std::fprintf(stderr,
                   "plainroot-wallpaperd: unable to publish runtime status: %s\n",
                   status_error.c_str());
    }
  }
  std::uint64_t output_revision = outputs.revision();
  std::uint64_t surface_revision = surfaces.revision();
  std::map<std::uint32_t, std::string> known_outputs;
  for (const auto& [global_name, output] : outputs.outputs())
    known_outputs.emplace(global_name, output.name);
  const auto rebuild_render_runtime = [&]() {
    // Retire Vulkan presentation resources before changing native Wayland
    // surfaces, then recreate views against current output geometry.
    renderer.reset();
    plugin_runtime.reset();
    if (!surfaces.sync(&error)) return false;
    if (settings_backed) images.clear();
    if (!load_images(config, &images)) {
      if (error.empty()) error = "unable to reload images after output change";
      return false;
    }
    auto replacement_plugins = plainroot::plugins::PluginRuntime::prepare(
        config.plugins, plugin_host.api(), &error);
    if (replacement_plugins == nullptr ||
        !surfaces.sync_plugin_surfaces(&error))
      return false;
    auto replacement_renderer =
        std::make_unique<plainroot::graphics::VulkanRenderer>(
            surfaces, config, images);
    if (!replacement_renderer->initialize(&error)) return false;
    plugin_runtime = std::move(replacement_plugins);
    renderer = std::move(replacement_renderer);
    output_revision = outputs.revision();
    surface_revision = surfaces.revision();
    known_outputs.clear();
    for (const auto& [global_name, output] : outputs.outputs())
      known_outputs.emplace(global_name, output.name);
    return true;
  };
  const auto replace_settings_renderer =
      [&](plainroot::config::WallpaperConfig replacement_config,
          std::string_view reason) {
        std::map<std::uint32_t, plainroot::image::Image> replacement_images;
        if (!load_images(replacement_config, &replacement_images)) {
          std::fprintf(stderr,
                       "plainroot-wallpaperd: unable to load wallpaper state after %.*s\n",
                       static_cast<int>(reason.size()), reason.data());
          return false;
        }
        auto replacement_renderer =
            std::make_unique<plainroot::graphics::VulkanRenderer>(
                surfaces, replacement_config, replacement_images);
        renderer->shutdown();
        std::string replacement_error;
        if (!replacement_renderer->initialize(&replacement_error)) {
          std::string restore_error;
          if (!renderer->initialize(&restore_error)) {
            error = "unable to apply wallpaper state after " +
                    std::string(reason) + ": " + replacement_error +
                    "; unable to restore the current renderer: " +
                    restore_error;
            return false;
          }
          std::fprintf(stderr,
                       "plainroot-wallpaperd: unable to apply wallpaper state after %.*s: %s\n",
                       static_cast<int>(reason.size()), reason.data(),
                       replacement_error.c_str());
          return true;
        }
        std::swap(config, replacement_config);
        images.swap(replacement_images);
        renderer = std::move(replacement_renderer);
        sync_audio_capture_for_settings(config);
        debug_log(debug, "applied Settingsd wallpaper changes after %.*s",
                  static_cast<int>(reason.size()), reason.data());
        return true;
      };
  auto next_settings_refresh = std::chrono::steady_clock::now() +
                              std::chrono::seconds(5);
  do {
    if (!continuous || surfaces.ready_for_frame()) {
      plainroot_plugin_frame_v1 plugin_frame{
          sizeof(plainroot_plugin_frame_v1),
          static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
              std::chrono::steady_clock::now().time_since_epoch()).count()),
          0.0, nullptr, 0, 0, nullptr, 0};
      plainroot::audio::AudioSnapshot audio_snapshot;
      if (audio_capture) {
        audio_snapshot = audio_capture->latest_snapshot();
        const auto& snapshot = audio_snapshot;
        static auto last_spectrum_debug = std::chrono::steady_clock::time_point{};
        const auto now = std::chrono::steady_clock::now();
        if (debug && now - last_spectrum_debug >= std::chrono::seconds(1)) {
          last_spectrum_debug = now;
          std::size_t active = 0;
          std::size_t peak_index = 0;
          double peak_value = 0.0;
          for (std::size_t index = 0; index < snapshot.spectrum.size(); ++index) {
            const double value = snapshot.spectrum[index];
            if (std::isfinite(value) && value > 0.001) ++active;
            if (std::isfinite(value) && value > peak_value) {
              peak_value = value;
              peak_index = index;
            }
          }
          std::ostringstream values;
          values << "[";
          const std::size_t channels = snapshot.spectrum_channels > 0
                                           ? snapshot.spectrum_channels : 1;
          const std::size_t bins = snapshot.spectrum.size() / channels;
          for (std::size_t index = 0; index < 24; ++index) {
            if (index != 0) values << ",";
            const std::size_t source = bins <= 1
                                           ? 0
                                           : (index * (bins - 1)) / 23;
            double value = 0.0;
            std::size_t samples = 0;
            for (std::size_t channel = 0; channel < channels; ++channel) {
              const std::size_t source_index = channel * bins + source;
              if (source_index < snapshot.spectrum.size() &&
                  std::isfinite(snapshot.spectrum[source_index])) {
                value += snapshot.spectrum[source_index];
                ++samples;
              }
            }
            values << (samples > 0 ? value / static_cast<double>(samples) : 0.0);
          }
          values << "]";
          debug_log(debug, "audio spectrum: count=%zu channels=%u active=%zu peak=%0.3f "
                          "index=%zu bars=%s",
                    snapshot.spectrum.size(), snapshot.spectrum_channels, active,
                    peak_value, peak_index, values.str().c_str());
        }
        plainroot::scene::SceneInput input;
        input.timestamp_ns = snapshot.timestamp_ns;
        input.silent = snapshot.silent;
        input.underrun = snapshot.underrun;
        for (const double value : snapshot.spectrum)
          input.audio_level = std::max(input.audio_level, value);
        const auto scene_frame = scene.update(input);
        if (!renderer->update_scene(scene_frame, &error)) {
          std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
          return 1;
        }
        plugin_frame.timestamp_ns = snapshot.timestamp_ns;
        plugin_frame.audio_level = scene_frame.audio_level;
        plugin_frame.spectrum = snapshot.spectrum.data();
        plugin_frame.spectrum_count = static_cast<std::uint32_t>(snapshot.spectrum.size());
        plugin_frame.spectrum_channels = snapshot.spectrum_channels;
        plugin_frame.waveform = snapshot.waveform.data();
        plugin_frame.waveform_frames =
            static_cast<std::uint32_t>(snapshot.waveform.size());
      }
      if (!plugin_runtime->update(plugin_frame, &error)) {
        std::fprintf(stderr, "plainroot-wallpaperd: plugin frame failed: %s\n",
                     error.c_str());
        return 1;
      }
      plainroot::render::CommandListV2 plugin_commands;
      if (!plugin_runtime->render(plugin_frame, &plugin_commands, &error)) {
        std::fprintf(stderr, "plainroot-wallpaperd: plugin render failed: %s\n",
                     error.c_str());
        return 1;
      }
      static auto last_plugin_render_debug =
          std::chrono::steady_clock::time_point{};
      const auto plugin_render_now = std::chrono::steady_clock::now();
      if (debug && plugin_render_now - last_plugin_render_debug >=
                       std::chrono::seconds(1)) {
        last_plugin_render_debug = plugin_render_now;
        plainroot::render::CommandV2 first_command{};
        if (plugin_commands.size() != 0 &&
            plugin_commands.get(0, &first_command)) {
          debug_log(debug,
                    "plugin render: commands=%zu first={type=%u target=%llu "
                    "tag=%p rect=%0.1f,%0.1f %0.1fx%0.1f rgba=%0.2f,%0.2f,%0.2f,%0.2f}",
                    plugin_commands.size(), first_command.base.type,
                    static_cast<unsigned long long>(first_command.base.target_id),
                    first_command.base.user_tag, first_command.base.x,
                    first_command.base.y, first_command.base.width,
                    first_command.base.height, first_command.base.color[0],
                    first_command.base.color[1], first_command.base.color[2],
                    first_command.base.color[3]);
        } else {
          debug_log(debug, "plugin render: commands=%zu",
                    plugin_commands.size());
        }
      }
      if (!renderer->update_commands(plugin_commands, &error)) {
        std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
        return 1;
      }
      if (!continuous || surfaces.request_frame_callbacks()) {
        if (!renderer->render_frame(&error)) {
          std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
          return 1;
        }
        if (renderer->needs_recreate()) {
          if (!rebuild_render_runtime()) {
            std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
            return 1;
          }
        }
      } else {
        std::fprintf(stderr,
                     "plainroot-wallpaperd: unable to request Wayland frame callback\n");
        return 1;
      }
    }
    if (!continuous) break;
    if (!wait_for_wayland_events(outputs.display(), &error)) {
      std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    if (settings_client != nullptr)
      plainroot_settings_client_dispatch_v1(settings_client.get());
    if (settings_backed &&
        std::chrono::steady_clock::now() >= next_settings_refresh) {
      if (settings_client == nullptr) {
        reconnect_settings_client();
      } else {
        for (const auto& [global_name, output] : outputs.outputs()) {
          (void)global_name;
          if (!output.name.empty())
            setting_updates.updates.push_back({output.name, 0});
        }
      }
      next_settings_refresh = std::chrono::steady_clock::now() +
                              std::chrono::seconds(5);
    }
    if (theme_setting_updates.changed && settings_client != nullptr) {
      theme_setting_updates.changed = false;
      plainroot_plugin_canvas_theme_v1 updated_theme{};
      std::string theme_error;
      if (!read_selected_canvas_theme(settings_client.get(), &updated_theme,
                                      &theme_error)) {
        std::fprintf(stderr,
                     "plainroot-wallpaperd: theme change ignored; keeping the current Canvas palette: %s\n",
                     theme_error.c_str());
      } else if (!plugin_host.set_canvas_theme(updated_theme)) {
        std::fprintf(stderr,
                     "plainroot-wallpaperd: theme change ignored; plugin host rejected the Canvas palette\n");
      }
    }
    if (stop_requested != 0) break;
    if (!setting_updates.updates.empty()) {
      auto updates = std::move(setting_updates.updates);
      setting_updates.updates.clear();
      if (settings_backed) {
        std::set<std::string> output_names;
        for (const auto& update : updates)
          output_names.insert(update.output_name);
        plainroot::config::WallpaperConfig replacement_config;
        bool connected_output_changed = false;
        refresh_settings_config(config, output_names, &replacement_config,
                                &connected_output_changed);
        if (connected_output_changed) {
          if (!replace_settings_renderer(std::move(replacement_config),
                                         "a Settingsd update"))
            return 1;
        } else {
          config = std::move(replacement_config);
          sync_audio_capture_for_settings(config);
        }
        continue;
      }
      for (const auto& update : updates) {
        plainroot::config::WallpaperConfig replacement_config = config;
        std::array<char, 4096> wallpaper_path{};
        settings_error.fill('\0');
        if (settings_client == nullptr ||
            plainroot_settings_client_get_wallpaper_for_output_v1(
                settings_client.get(), update.output_name.c_str(),
                wallpaper_path.data(), wallpaper_path.size(),
                settings_error.data(), settings_error.size()) !=
                PLAINROOT_SETTINGS_RESULT_OK) {
          std::fprintf(stderr,
                       "plainroot-wallpaperd: unable to refresh appearance wallpaper for %s: %s\n",
                       update.output_name.c_str(), settings_error.data());
          continue;
        }
        if (wallpaper_path[0] == '\0') {
          replacement_config.runtime_output_overrides.erase(
              update.output_name);
        } else {
          auto runtime_settings = replacement_config.for_output(
              update.output_name);
          runtime_settings.image_path = wallpaper_path.data();
          runtime_settings.image_enabled = true;
          plainroot::image::Image image_check;
          std::string image_error;
          if (!plainroot::image::Image::load_file(wallpaper_path.data(),
                                                &image_check,
                                                &image_error)) {
            std::fprintf(stderr,
                         "plainroot-wallpaperd: ignoring invalid appearance wallpaper for %s: %s\n",
                         update.output_name.c_str(), image_error.c_str());
            continue;
          }
          replacement_config.runtime_output_overrides[update.output_name] =
              std::move(runtime_settings);
        }
        const auto output = std::find_if(
            outputs.outputs().begin(), outputs.outputs().end(),
            [&update](const auto& entry) {
              return entry.second.name == update.output_name;
            });
        if (output == outputs.outputs().end()) {
          config.runtime_output_overrides =
              std::move(replacement_config.runtime_output_overrides);
          continue;
        }
        std::map<std::uint32_t, plainroot::image::Image> replacement_images;
        if (!load_images(replacement_config, &replacement_images)) {
          std::fprintf(stderr,
                       "plainroot-wallpaperd: could not load wallpaper update for %s\n",
                       update.output_name.c_str());
          continue;
        }
        auto replacement_renderer =
            std::make_unique<plainroot::graphics::VulkanRenderer>(
                surfaces, replacement_config, replacement_images);
        std::string replacement_error;
        // A Wayland surface can have only one active Vulkan FIFO/swapchain.
        // Retire the current renderer before preparing its replacement.
        renderer->shutdown();
        if (!replacement_renderer->initialize(&replacement_error)) {
          std::string restore_error;
          if (!renderer->initialize(&restore_error)) {
            std::fprintf(stderr,
                         "plainroot-wallpaperd: unable to prepare wallpaper update: %s\n"
                         "plainroot-wallpaperd: unable to restore the active renderer: %s\n",
                         replacement_error.c_str(), restore_error.c_str());
            return 1;
          }
          std::fprintf(stderr,
                       "plainroot-wallpaperd: unable to prepare wallpaper update: %s\n",
                       replacement_error.c_str());
          continue;
        }
        std::swap(config, replacement_config);
        images.swap(replacement_images);
        renderer = std::move(replacement_renderer);
        debug_log(debug, "applied appearance wallpaper update to %s",
                  update.output_name.c_str());
      }
      continue;
    }
    if (reload_requested != 0) {
      reload_requested = 0;
      plainroot::config::WallpaperConfig replacement;
      std::string reload_error;
      if (!plainroot::config::WallpaperConfigLoader::load_file(
              config_path, &replacement, &reload_error)) {
        std::fprintf(stderr, "plainroot-wallpaperd: configuration reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }
      replacement.runtime_output_overrides = config.runtime_output_overrides;
      if (!validate_config_images(replacement, &reload_error)) {
        std::fprintf(stderr, "plainroot-wallpaperd: configuration reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }
      std::map<std::uint32_t, plainroot::image::Image> replacement_images;
      if (!load_images(replacement, &replacement_images)) {
        std::fprintf(stderr,
                     "plainroot-wallpaperd: configuration reload failed while loading images\n");
        continue;
      }

      // Prepare plugin instances before retiring the active runtime. Plugin
      // configuration includes loading custom Canvas scripts, which can fail
      // after a user replaces a view on disk. Keep the last-good runtime and
      // renderer alive until that validation has succeeded.
      auto replacement_plugins = plainroot::plugins::PluginRuntime::prepare(
          replacement.plugins, plugin_host.api(), &reload_error);
      if (replacement_plugins == nullptr) {
        std::fprintf(stderr, "plainroot-wallpaperd: configuration reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }

      std::unique_ptr<plainroot::audio::PipeWireCapture>
          replacement_audio_capture;
      if (continuous &&
          config_requires_audio(replacement, *replacement_plugins)) {
        replacement_audio_capture = create_audio_capture(
            *replacement_plugins, &reload_error);
        if (replacement_audio_capture == nullptr) {
          std::fprintf(stderr,
                       "plainroot-wallpaperd: configuration reload failed while preparing audio capture: %s\n",
                       reload_error.c_str());
          continue;
        }
      }

      // Vulkan's Wayland FIFO protocol permits one active FIFO per surface.
      // Retire the old renderer and plugin surfaces before preparing their
      // replacement renderer; otherwise an unchanged reload attempts to install
      // a second FIFO on every existing surface.
      renderer->shutdown();
      plugin_runtime.reset();
      auto restore_active_runtime = [&](const std::string& cause) {
        std::string restore_error;
        auto restored_plugins = plainroot::plugins::PluginRuntime::prepare(
            config.plugins, plugin_host.api(), &restore_error);
        if (restored_plugins == nullptr ||
            !surfaces.sync_plugin_surfaces(&restore_error) ||
            !renderer->initialize(&restore_error)) {
          std::fprintf(stderr,
                       "plainroot-wallpaperd: configuration reload failed: %s\n"
                       "plainroot-wallpaperd: unable to restore the active runtime: %s\n",
                       cause.c_str(), restore_error.c_str());
          return false;
        }
        plugin_runtime = std::move(restored_plugins);
        const auto restored_plugin_ids = plugin_runtime->plugin_ids();
        if (std::find(restored_plugin_ids.begin(), restored_plugin_ids.end(),
                      "sound-visualizer") == restored_plugin_ids.end())
          visualizer_lock.release();
        std::fprintf(stderr,
                     "plainroot-wallpaperd: configuration reload failed: %s\n",
                     cause.c_str());
        return true;
      };

      if (!surfaces.sync_plugin_surfaces(&reload_error)) {
        replacement_plugins.reset();
        if (!restore_active_runtime(reload_error)) return 1;
        continue;
      }
      auto replacement_renderer =
          std::make_unique<plainroot::graphics::VulkanRenderer>(
              surfaces, replacement, replacement_images);
      if (!replacement_renderer->initialize(&reload_error)) {
        replacement_renderer.reset();
        replacement_plugins.reset();
        if (!restore_active_runtime(reload_error)) return 1;
        continue;
      }

      std::swap(config, replacement);
      images.swap(replacement_images);
      renderer = std::move(replacement_renderer);
      plugin_runtime = std::move(replacement_plugins);
      const auto active_plugin_ids = plugin_runtime->plugin_ids();
      if (std::find(active_plugin_ids.begin(), active_plugin_ids.end(),
                    "sound-visualizer") == active_plugin_ids.end())
        visualizer_lock.release();
      audio_capture = std::move(replacement_audio_capture);
      std::string status_error;
      if (!status_file.publish(config_path, plugin_runtime->plugin_ids(),
                               &status_error)) {
        std::fprintf(stderr,
                     "plainroot-wallpaperd: unable to update runtime status: %s\n",
                     status_error.c_str());
      }
      debug_log(debug, "reloading configuration from %s", config_path.c_str());
      debug_log(debug, "configuration reload complete");
      output_revision = outputs.revision();
      surface_revision = surfaces.revision();
      continue;
    }
    const bool output_changed = outputs.revision() != output_revision;
    const bool surface_changed = surfaces.revision() != surface_revision;
    if (!output_changed && !surface_changed) continue;
    for (const auto& [global_name, name] : known_outputs) {
      if (outputs.outputs().find(global_name) == outputs.outputs().end())
        debug_log(debug, "monitor disconnected: %s (global %u)",
                  name.empty() ? "unnamed output" : name.c_str(), global_name);
    }
    for (const auto& [global_name, output] : outputs.outputs()) {
      if (known_outputs.find(global_name) == known_outputs.end())
        debug_log(debug, "monitor connected: %s (global %u)",
                  output.name.empty() ? "unnamed output" : output.name.c_str(),
                  global_name);
    }
    known_outputs.clear();
    for (const auto& [global_name, output] : outputs.outputs())
      known_outputs.emplace(global_name, output.name);
    if (settings_backed && settings_client != nullptr) {
      std::set<std::string> output_names;
      for (const auto& [global_name, output] : outputs.outputs()) {
        (void)global_name;
        if (!output.name.empty()) output_names.insert(output.name);
      }
      plainroot::config::WallpaperConfig replacement_config;
      bool connected_output_changed = false;
      refresh_settings_config(config, output_names, &replacement_config,
                              &connected_output_changed);
      config = std::move(replacement_config);
    }
    debug_log(debug, "Wayland lifecycle change: output revision %llu, surface revision %llu",
              static_cast<unsigned long long>(outputs.revision()),
              static_cast<unsigned long long>(surfaces.revision()));
    debug_log(debug, "reconciling wallpaper resources after lifecycle change");
    if (!rebuild_render_runtime()) {
      std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    sync_audio_capture_for_settings(config);
    debug_log(debug, "wallpaper resources reconciled for %zu output(s)",
              outputs.outputs().size());
  } while (continuous);
  return 0;
}

bool load_config_argument(int argc, char** argv,
                          plainroot::config::WallpaperConfig* config,
                          bool require_path, std::string* error,
                          std::string* loaded_path = nullptr) {
  std::string path;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--config") != 0) continue;
    if (i + 1 >= argc) {
      if (error != nullptr) *error = "--config requires a path";
      return false;
    }
    if (argv[i + 1][0] == '-') {
      if (error != nullptr) *error = "--config requires a path";
      return false;
    }
    path = argv[++i];
  }
  if (path.empty() && require_path && argc > 2 && argv[2][0] != '-')
    path = argv[2];
  if (path.empty()) {
    if (require_path) {
      if (error != nullptr) *error = "a configuration path is required";
      return false;
    }
    return true;
  }
  const std::string absolute_path = std::filesystem::absolute(path).string();
  if (loaded_path != nullptr) *loaded_path = absolute_path;
  return plainroot::config::WallpaperConfigLoader::load_file(
      absolute_path, config, error);
}

bool has_argument(int argc, char** argv, const char* wanted) {
  for (int i = 1; i < argc; ++i)
    if (std::strcmp(argv[i], wanted) == 0) return true;
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--version") == 0) {
    std::puts("plainroot-wallpaperd 0.1.0");
    return 0;
  }

  if (argc > 1 && std::strcmp(argv[1], "--check-dependencies") == 0) {
    return dependency_smoke_test();
  }

  if (argc > 1 && std::strcmp(argv[1], "--audio-test") == 0)
    return audio_test(has_argument(argc, argv, "--debug"));

  if (argc > 1 && std::strcmp(argv[1], "--reload") == 0)
    return plainroot::wallpaperd::runtime::reload_running_instance();

  if (argc > 1 && std::strcmp(argv[1], "--status") == 0)
    return plainroot::wallpaperd::runtime::status_running_instance();

  if (argc > 1 && std::strcmp(argv[1], "--stop") == 0)
    return plainroot::wallpaperd::runtime::stop_running_instance();

  if (argc > 1 && std::strcmp(argv[1], "--list-outputs") == 0) {
    return list_outputs();
  }

  if (argc > 1 && std::strcmp(argv[1], "--create-surfaces") == 0) {
    return create_wallpaper_surfaces();
  }

  if (argc > 1 && std::strcmp(argv[1], "--run") == 0) {
    plainroot::config::WallpaperConfig config;
    std::string config_path;
    std::string error;
    const bool has_config = has_argument(argc, argv, "--config") ||
        (argc > 2 && argv[2][0] != '-');
    if (has_config &&
        !load_config_argument(argc, argv, &config, true, &error, &config_path)) {
      std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    return run_renderer(true, has_argument(argc, argv, "--debug"),
                        has_argument(argc, argv, "--headless"),
                        std::move(config), config_path);
  }

  if (argc > 1 && std::strcmp(argv[1], "--render-frame") == 0) {
    plainroot::config::WallpaperConfig config;
    std::string config_path;
    std::string error;
    if (!load_config_argument(argc, argv, &config, false, &error, &config_path)) {
      std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    return run_renderer(false, has_argument(argc, argv, "--debug"), false,
                        std::move(config), config_path);
  }

  if (argc > 1 && std::strcmp(argv[1], "--check-config") == 0) {
    plainroot::config::WallpaperConfig config;
    std::string error;
    if (!load_config_argument(argc, argv, &config, true, &error)) {
      std::fprintf(stderr, "plainroot-wallpaperd: invalid configuration: %s\n",
                   error.c_str());
      return 1;
    }
    if (!validate_config_images(config, &error)) {
      std::fprintf(stderr, "plainroot-wallpaperd: invalid configuration: %s\n",
                   error.c_str());
      return 1;
    }
    if (!validate_config_plugins(config, &error)) {
      std::fprintf(stderr, "plainroot-wallpaperd: invalid configuration: %s\n",
                   error.c_str());
      return 1;
    }
    std::printf("configuration valid; %zu output override(s), default %s\n",
                config.outputs.size(),
                config.defaults.image_path.empty() ? "color" : "image");
    return 0;
  }

  std::puts("plainroot-wallpaperd: implementation not started");
  std::puts("use --check-dependencies, --list-outputs, --create-surfaces,");
  std::puts("--render-frame, --run [--config PATH] [--headless], --audio-test,");
  std::puts("--reload, --status, or --stop");
  return 0;
}
