#include <vulkan/vulkan.h>
#include <wayland-client-core.h>

#include "audio/pipewire_capture.hpp"
#include "graphics/vulkan_renderer.hpp"
#include "runtime_control.hpp"
#include "scene/audio_reactive_scene.hpp"
#include "settings/wallpaper_state.hpp"
#include "wayland/wallpaper_surfaces.hpp"
#include "wayland/wayland_outputs.hpp"

#include <plainroot/image/image.hpp>
#include <plainroot/audio/audio.h>
#include <plainroot/settings/client.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <poll.h>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t stop_requested = 0;

void request_stop(int signal_number) {
  if (signal_number == SIGINT || signal_number == SIGTERM)
    stop_requested = 1;
}

bool install_stop_handlers() {
  struct sigaction action {};
  action.sa_handler = request_stop;
  sigemptyset(&action.sa_mask);
  return sigaction(SIGINT, &action, nullptr) == 0 &&
         sigaction(SIGTERM, &action, nullptr) == 0;
}

bool has_argument(int argc, char** argv, const char* wanted) {
  for (int i = 1; i < argc; ++i)
    if (std::strcmp(argv[i], wanted) == 0) return true;
  return false;
}

void debug_log(bool enabled, const char* format, ...) {
  if (!enabled) return;
  std::fputs("plainroot-wallpaperd: debug: ", stderr);
  va_list arguments;
  va_start(arguments, format);
  std::vfprintf(stderr, format, arguments);
  va_end(arguments);
  std::fputc('\n', stderr);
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
  struct pollfd descriptor {fd, POLLIN, 0};
  const int result = poll(&descriptor, 1, 100);
  if (result < 0) {
    if (errno == EINTR) return true;
    if (error != nullptr) *error = "Wayland event wait failed";
    return false;
  }
  if (result == 0) return true;
  if ((descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
    if (error != nullptr) *error = "Wayland display connection was closed";
    return false;
  }
  if (wl_display_dispatch(display) < 0) {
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

void wallpaper_state_changed(void* user_data, const char* output_name,
                             std::uint64_t revision) {
  auto* queue = static_cast<WallpaperSettingQueue*>(user_data);
  if (queue == nullptr || output_name == nullptr) return;
  try {
    queue->updates.push_back({output_name, revision});
  } catch (...) {
  }
}

int dependency_smoke_test() {
  std::uint32_t vulkan_version = VK_MAKE_API_VERSION(0, 1, 0, 0);
  if (vkEnumerateInstanceVersion(&vulkan_version) != VK_SUCCESS) {
    std::fprintf(stderr, "plainroot-wallpaperd: Vulkan is unavailable\n");
    return 1;
  }
  return 0;
}

int audio_test(bool debug) {
  stop_requested = 0;
  if (!install_stop_handlers()) {
    std::fprintf(stderr,
                 "plainroot-wallpaperd: unable to install signal handlers\n");
    return 1;
  }
  plainroot::audio::PipeWireCapture capture;
  capture.set_debug(debug);
  std::string error;
  if (!capture.start(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  std::puts("plainroot-wallpaperd: audio test running; press Ctrl-C to stop");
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
    std::printf("%u: %s (%dx%d, scale %d)\n", global_name,
                display_name.c_str(), output.width, output.height,
                output.scale);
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
  for (const auto& [global_name, surface] : surfaces.surfaces())
    std::printf("surface for output %u configured at %ux%u\n", global_name,
                surface.width, surface.height);
  return 0;
}

using WallpaperState = plainroot::wallpaperd::settings::WallpaperState;
using WallpaperRenderSettings =
    plainroot::wallpaperd::settings::WallpaperRenderSettings;
using WallpaperSnapshot = plainroot::wallpaperd::settings::WallpaperSnapshot;

std::set<std::string> connected_output_names(
    const plainroot::wayland::OutputManager& outputs) {
  std::set<std::string> names;
  for (const auto& [global_name, output] : outputs.outputs()) {
    (void)global_name;
    if (!output.name.empty()) names.insert(output.name);
  }
  return names;
}

void enqueue_connected_outputs(const plainroot::wayland::OutputManager& outputs,
                               WallpaperSettingQueue* queue) {
  if (queue == nullptr) return;
  try {
    for (const auto& [global_name, output] : outputs.outputs()) {
      (void)global_name;
      if (!output.name.empty()) queue->updates.push_back({output.name, 0});
    }
  } catch (...) {
  }
}

bool refresh_wallpaper_state(plainroot_settings_client* client,
                             const std::set<std::string>& output_names,
                             const std::set<std::string>& connected_names,
                             WallpaperState* current,
                             bool* connected_render_changed,
                             bool debug) {
  if (current == nullptr || connected_render_changed == nullptr) return false;
  *connected_render_changed = false;
  if (client == nullptr) return true;
  for (const auto& output_name : output_names) {
    if (output_name.empty()) continue;
    WallpaperSnapshot snapshot;
    std::string error;
    if (!plainroot::wallpaperd::settings::read_wallpaper_snapshot(
            client, output_name, &snapshot, &error)) {
      std::fprintf(stderr,
                   "plainroot-wallpaperd: cannot refresh wallpaper state for %s; keeping last rendered state: %s\n",
                   output_name.c_str(), error.c_str());
      continue;
    }
    const auto& previous = current->for_output(output_name);
    const bool changed =
        !plainroot::wallpaperd::settings::same_render_settings(
            previous, snapshot.render_settings);
    if (connected_names.contains(output_name) && changed)
      *connected_render_changed = true;
    current->outputs[output_name] = std::move(snapshot.render_settings);
    debug_log(debug, "refreshed Settingsd wallpaper state for %s at revision %llu",
              output_name.c_str(),
              static_cast<unsigned long long>(snapshot.state.revision));
  }
  return true;
}

int run_renderer(bool continuous, bool debug, bool headless) {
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
  if (continuous && !install_stop_handlers()) {
    std::fprintf(stderr,
                 "plainroot-wallpaperd: unable to install signal handlers\n");
    return 1;
  }

  plainroot::wayland::OutputManager outputs;
  outputs.set_debug(debug);
  std::string error;
  if (!outputs.initialize(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }

  std::array<char, 512> settings_error {};
  using SettingsClientPtr = std::unique_ptr<
      plainroot_settings_client, decltype(&plainroot_settings_client_destroy)>;
  SettingsClientPtr settings_client(
      plainroot_settings_client_create_v1(settings_error.data(),
                                          settings_error.size()),
      plainroot_settings_client_destroy);
  WallpaperState state;
  WallpaperSettingQueue setting_updates;
  if (settings_client == nullptr) {
    std::fprintf(stderr,
                 "plainroot-wallpaperd: Settingsd unavailable; unassigned outputs remain black: %s\n",
                 settings_error.data());
  } else {
    if (plainroot_settings_client_subscribe_wallpaper_state_changes_v1(
            settings_client.get(), wallpaper_state_changed, &setting_updates) !=
        PLAINROOT_SETTINGS_RESULT_OK)
      std::fprintf(stderr,
                   "plainroot-wallpaperd: unable to subscribe to wallpaper state changes\n");
    bool connected_changed = false;
    const auto names = connected_output_names(outputs);
    refresh_wallpaper_state(settings_client.get(), names, names, &state,
                            &connected_changed, debug);
  }

  plainroot::wayland::WallpaperSurfaceManager surfaces(outputs);
  surfaces.set_debug(debug);
  if (!surfaces.create_for_all_outputs(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }

  std::map<std::uint32_t, plainroot::image::Image> images;
  const auto load_images = [&](const WallpaperState& settings_state,
                               std::map<std::uint32_t,
                                        plainroot::image::Image>* destination) {
    if (destination == nullptr) return false;
    auto& target = *destination;
    for (auto it = target.begin(); it != target.end();) {
      const auto output = outputs.outputs().find(it->first);
      if (output == outputs.outputs().end() ||
          settings_state.for_output(output->second.name).image_path.empty())
        it = target.erase(it);
      else
        ++it;
    }
    debug_log(debug, "loading images for %zu output(s)", outputs.outputs().size());
    for (const auto& [global_name, output] : outputs.outputs()) {
      const auto& settings = settings_state.for_output(output.name);
      if (settings.image_path.empty()) {
        debug_log(debug, "output %u (%s): solid color fallback", global_name,
                  output.name.c_str());
        continue;
      }
      if (target.contains(global_name)) continue;
      plainroot::image::Image image;
      std::string image_error;
      if (!plainroot::image::Image::load_file(settings.image_path, &image,
                                              &image_error)) {
        std::fprintf(stderr,
                     "plainroot-wallpaperd: output %s remains black: %s\n",
                     output.name.c_str(), image_error.c_str());
        continue;
      }
      target.emplace(global_name, std::move(image));
      debug_log(debug, "output %u (%s): loaded %s", global_name,
                output.name.c_str(), settings.image_path.c_str());
    }
    return true;
  };

  if (!load_images(state, &images)) return 1;
  auto renderer = std::make_unique<plainroot::graphics::VulkanRenderer>(
      surfaces, state, images);
  if (!renderer->initialize(&error)) {
    std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  debug_log(debug, "Vulkan renderer initialized for %zu output(s)",
            outputs.outputs().size());

  std::unique_ptr<plainroot::audio::PipeWireCapture> audio_capture;
  plainroot::scene::AudioReactiveScene scene;
  auto next_audio_retry = std::chrono::steady_clock::time_point{};
  auto audio_nonstreaming_since = std::chrono::steady_clock::time_point{};
  const auto sync_audio_capture = [&](const WallpaperState& settings_state) {
    bool audio_needed = false;
    for (const auto& [global_name, output] : outputs.outputs()) {
      (void)global_name;
      if (settings_state.for_output(output.name).audio_reactive) {
        audio_needed = true;
        break;
      }
    }
    if (!continuous || !audio_needed) {
      audio_capture.reset();
      audio_nonstreaming_since = {};
      next_audio_retry = {};
      return;
    }
    if (audio_capture != nullptr ||
        std::chrono::steady_clock::now() < next_audio_retry)
      return;
    auto candidate = std::make_unique<plainroot::audio::PipeWireCapture>();
    candidate->set_debug(debug);
    std::string capture_error;
    if (!candidate->start(&capture_error)) {
      std::fprintf(stderr,
                   "plainroot-wallpaperd: wallpaper brightness reactivity is inactive: %s\n",
                   capture_error.c_str());
      next_audio_retry = std::chrono::steady_clock::now() +
                         std::chrono::seconds(5);
      return;
    }
    audio_capture = std::move(candidate);
    audio_nonstreaming_since = std::chrono::steady_clock::now();
    next_audio_retry = {};
    debug_log(debug, "started PipeWire capture for wallpaper brightness reactivity");
  };
  sync_audio_capture(state);

  const auto reconnect_settings_client = [&]() {
    if (settings_client != nullptr) return;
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
    enqueue_connected_outputs(outputs, &setting_updates);
    debug_log(debug, "connected to Settingsd; refreshing output assignments");
  };

  auto output_revision = outputs.revision();
  auto surface_revision = surfaces.revision();
  bool immediate_redraw_pending = false;
  std::map<std::uint32_t, std::string> known_outputs;
  for (const auto& [global_name, output] : outputs.outputs())
    known_outputs.emplace(global_name, output.name);

  const auto rebuild_renderer = [&]() {
    renderer->shutdown();
    if (!surfaces.sync(&error)) return false;
    images.clear();
    if (!load_images(state, &images)) {
      if (error.empty()) error = "unable to reload wallpaper images after output change";
      return false;
    }
    auto replacement = std::make_unique<plainroot::graphics::VulkanRenderer>(
        surfaces, state, images);
    if (!replacement->initialize(&error)) return false;
    renderer = std::move(replacement);
    output_revision = outputs.revision();
    surface_revision = surfaces.revision();
    known_outputs.clear();
    for (const auto& [global_name, output] : outputs.outputs())
      known_outputs.emplace(global_name, output.name);
    sync_audio_capture(state);
    return true;
  };

  const auto apply_state = [&](WallpaperState replacement_state,
                               std::string_view reason) {
    std::map<std::uint32_t, plainroot::image::Image> replacement_images;
    if (!load_images(replacement_state, &replacement_images)) return false;
    auto replacement_renderer =
        std::make_unique<plainroot::graphics::VulkanRenderer>(
            surfaces, replacement_state, replacement_images);
    renderer->shutdown();
    std::string replacement_error;
    if (!replacement_renderer->initialize(&replacement_error)) {
      std::string restore_error;
      if (!renderer->initialize(&restore_error)) {
        error = "unable to apply wallpaper state after " +
                std::string(reason) + ": " + replacement_error +
                "; unable to restore the current renderer: " + restore_error;
        return false;
      }
      std::fprintf(stderr,
                   "plainroot-wallpaperd: unable to apply wallpaper state after %.*s: %s\n",
                   static_cast<int>(reason.size()), reason.data(),
                   replacement_error.c_str());
      return true;
    }
    state = std::move(replacement_state);
    images = std::move(replacement_images);
    renderer = std::move(replacement_renderer);
    immediate_redraw_pending = true;
    sync_audio_capture(state);
    debug_log(debug, "applied Settingsd wallpaper changes after %.*s",
              static_cast<int>(reason.size()), reason.data());
    return true;
  };

  auto next_settings_refresh = std::chrono::steady_clock::now() +
                               std::chrono::seconds(5);
  bool awaiting_frame = false;
  do {
    const bool immediate_redraw = immediate_redraw_pending;
    if (!continuous || immediate_redraw || !awaiting_frame ||
        surfaces.ready_for_frame()) {
      plainroot::scene::SceneInput input;
      input.timestamp_ns = static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(
              std::chrono::steady_clock::now().time_since_epoch())
              .count());
      input.silent = true;
      if (audio_capture != nullptr) {
        const auto snapshot = audio_capture->latest_snapshot();
        input.timestamp_ns = snapshot.timestamp_ns != 0
                                 ? snapshot.timestamp_ns
                                 : input.timestamp_ns;
        input.silent = snapshot.silent;
        input.underrun = snapshot.underrun;
        for (const double value : snapshot.spectrum)
          input.audio_level = std::max(input.audio_level, value);
      }
      const auto scene_frame = scene.update(input);
      if (!renderer->update_scene(scene_frame, &error)) {
        std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
        return 1;
      }
      if (!continuous || surfaces.request_frame_callbacks()) {
        immediate_redraw_pending = false;
        std::uint32_t frame_result_flags = 0;
        if (!renderer->render_frame(&frame_result_flags, &error)) {
          std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
          return 1;
        }
        // A skipped render leaves the frame request pending for the next
        // surface commit. Keep polling so fresh audio can produce that commit.
        awaiting_frame =
            (frame_result_flags & PLAINROOT_GFX_VULKAN_FRAME_RESULT_PRESENTED) != 0;
        if (immediate_redraw)
          debug_log(debug,
                    "redrew after Settingsd update (presented=%u flags=0x%08x)",
                    awaiting_frame ? 1U : 0U,
                    frame_result_flags);
        if (renderer->needs_recreate() && !rebuild_renderer()) {
          std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
          return 1;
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
    const auto now = std::chrono::steady_clock::now();
    if (audio_capture != nullptr) {
      if (audio_capture->streaming()) {
        audio_nonstreaming_since = {};
      } else {
        if (audio_nonstreaming_since ==
            std::chrono::steady_clock::time_point{})
          audio_nonstreaming_since = now;
        if (now - audio_nonstreaming_since >= std::chrono::seconds(5)) {
          audio_capture.reset();
          audio_nonstreaming_since = {};
          next_audio_retry = now + std::chrono::seconds(5);
          std::fprintf(stderr,
                       "plainroot-wallpaperd: PipeWire capture stayed unavailable for 5 seconds; retrying while static wallpaper rendering continues\n");
        }
      }
    }
    if (audio_capture == nullptr) sync_audio_capture(state);

    if (now >= next_settings_refresh) {
      if (settings_client == nullptr) {
        reconnect_settings_client();
      } else {
        enqueue_connected_outputs(outputs, &setting_updates);
      }
      next_settings_refresh = now + std::chrono::seconds(5);
    }

    if (stop_requested != 0) break;
    if (!setting_updates.updates.empty() && settings_client != nullptr) {
      auto updates = std::move(setting_updates.updates);
      setting_updates.updates.clear();
      std::set<std::string> names;
      for (const auto& update : updates) names.insert(update.output_name);
      auto replacement_state = state;
      bool connected_render_changed = false;
      const auto connected_names = connected_output_names(outputs);
      refresh_wallpaper_state(settings_client.get(), names, connected_names,
                              &replacement_state, &connected_render_changed,
                              debug);
      if (connected_render_changed) {
        if (!apply_state(std::move(replacement_state), "a Settingsd update"))
          return 1;
      } else {
        state = std::move(replacement_state);
        sync_audio_capture(state);
      }
      continue;
    }

    if (outputs.revision() == output_revision &&
        surfaces.revision() == surface_revision)
      continue;

    for (const auto& [global_name, name] : known_outputs) {
      if (!outputs.outputs().contains(global_name))
        debug_log(debug, "monitor disconnected: %s (global %u)",
                  name.empty() ? "unnamed output" : name.c_str(), global_name);
    }
    for (const auto& [global_name, output] : outputs.outputs()) {
      if (!known_outputs.contains(global_name))
        debug_log(debug, "monitor connected: %s (global %u)",
                  output.name.empty() ? "unnamed output" : output.name.c_str(),
                  global_name);
    }

    auto replacement_state = state;
    const auto connected_names = connected_output_names(outputs);
    for (auto it = replacement_state.outputs.begin();
         it != replacement_state.outputs.end();) {
      if (!connected_names.contains(it->first))
        it = replacement_state.outputs.erase(it);
      else
        ++it;
    }
    for (const auto& [global_name, output] : outputs.outputs()) {
      const auto old = known_outputs.find(global_name);
      if (!output.name.empty() &&
          (old == known_outputs.end() || old->second != output.name))
        replacement_state.outputs.erase(output.name);
    }
    bool connected_render_changed = false;
    if (settings_client != nullptr)
      refresh_wallpaper_state(settings_client.get(), connected_names,
                              connected_names, &replacement_state,
                              &connected_render_changed, debug);
    state = std::move(replacement_state);
    sync_audio_capture(state);
    debug_log(debug,
              "Wayland lifecycle change: output revision %llu, surface revision %llu",
              static_cast<unsigned long long>(outputs.revision()),
              static_cast<unsigned long long>(surfaces.revision()));
    if (!rebuild_renderer()) {
      std::fprintf(stderr, "plainroot-wallpaperd: %s\n", error.c_str());
      return 1;
    }
  } while (continuous);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--version") == 0) {
    std::puts("plainroot-wallpaperd 0.1.0");
    return 0;
  }
  if (argc > 1 && std::strcmp(argv[1], "--check-dependencies") == 0)
    return dependency_smoke_test();
  if (argc > 1 && std::strcmp(argv[1], "--audio-test") == 0)
    return audio_test(has_argument(argc, argv, "--debug"));
  if (argc > 1 && std::strcmp(argv[1], "--status") == 0)
    return plainroot::wallpaperd::runtime::status_running_instance();
  if (argc > 1 && std::strcmp(argv[1], "--stop") == 0)
    return plainroot::wallpaperd::runtime::stop_running_instance();
  if (argc > 1 && std::strcmp(argv[1], "--list-outputs") == 0)
    return list_outputs();
  if (argc > 1 && std::strcmp(argv[1], "--create-surfaces") == 0)
    return create_wallpaper_surfaces();
  if (argc > 1 && std::strcmp(argv[1], "--run") == 0) {
    if (has_argument(argc, argv, "--config")) {
      std::fprintf(stderr,
                   "plainroot-wallpaperd: --config has been retired; run plainroot-wallpaperd-migrate to move settings into Settingsd\n");
      return 2;
    }
    return run_renderer(true, has_argument(argc, argv, "--debug"),
                        has_argument(argc, argv, "--headless"));
  }
  if (argc > 1 && std::strcmp(argv[1], "--render-frame") == 0) {
    if (has_argument(argc, argv, "--config")) {
      std::fprintf(stderr,
                   "plainroot-wallpaperd: --config has been retired; run plainroot-wallpaperd-migrate to move settings into Settingsd\n");
      return 2;
    }
    return run_renderer(false, has_argument(argc, argv, "--debug"), false);
  }

  std::puts("usage: plainroot-wallpaperd --run [--headless] [--debug]");
  std::puts("       plainroot-wallpaperd --render-frame [--debug]");
  std::puts("       plainroot-wallpaperd --audio-test [--debug]");
  std::puts("       plainroot-wallpaperd --list-outputs | --create-surfaces");
  std::puts("       plainroot-wallpaperd --status | --stop");
  return argc > 1 ? 2 : 0;
}
