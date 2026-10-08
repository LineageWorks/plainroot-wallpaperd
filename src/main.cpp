#include <vulkan/vulkan.h>
#include <wayland-client-core.h>

#include "wayland/wayland_outputs.hpp"
#include "wayland/wallpaper_surfaces.hpp"
#include "graphics/vulkan_renderer.hpp"
#include "config/wallpaper_config.hpp"
#include <lattice/image/image.hpp>
#include "audio/pipewire_capture.hpp"
#include "scene/audio_reactive_scene.hpp"
#include "plugins/wayland_plugin_host.hpp"
#include "plugins/plugin_loader.hpp"

#include <lattice/render/render.h>
#include <lattice/settings/client.h>
#include <lattice/audio/audio.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cerrno>
#include <csignal>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <cmath>
#include <chrono>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <vector>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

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
    if (errno == EINTR) return true;
    if (error != nullptr) *error = "Wayland event wait failed";
    return false;
  }
  if (result == 0) return true;
  if (wl_display_dispatch(display) < 0) {
    if (error != nullptr) *error = "Wayland event dispatch failed";
    return false;
  }
  return true;
}

struct WallpaperSettingUpdate {
  std::string output_name;
  std::string wallpaper_path;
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
    queue->updates.push_back({output_name, wallpaper_path});
  } catch (...) {
  }
}

bool has_argument(int argc, char** argv, const char* wanted);

std::string runtime_file(const char* suffix) {
  const char* runtime_directory = std::getenv("XDG_RUNTIME_DIR");
  const std::string directory =
      runtime_directory != nullptr && runtime_directory[0] != '\0'
          ? runtime_directory
          : "/tmp";
  std::string instance_suffix;
  const char* instance = std::getenv("LATTICE_WALLPAPERD_INSTANCE_ID");
  if (instance != nullptr && instance[0] != '\0') {
    instance_suffix = ".";
    for (const unsigned char character : std::string(instance)) {
      const bool safe = (character >= 'a' && character <= 'z') ||
                        (character >= 'A' && character <= 'Z') ||
                        (character >= '0' && character <= '9') ||
                        character == '_' || character == '-';
      instance_suffix.push_back(safe ? static_cast<char>(character) : '_');
    }
  }
  return directory + "/lattice-wallpaperd" + instance_suffix + "." + suffix;
}

struct PidRecord {
  pid_t pid = 0;
  unsigned long long start_time = 0;
};

bool process_start_time(pid_t pid, unsigned long long* start_time) {
  std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
  std::string stat;
  if (!file || !std::getline(file, stat)) return false;
  const auto command_end = stat.rfind(')');
  if (command_end == std::string::npos) return false;
  std::istringstream fields(stat.substr(command_end + 2));
  char state = 0;
  if (!(fields >> state)) return false;
  for (int field = 4; field <= 22; ++field) {
    unsigned long long value = 0;
    if (!(fields >> value)) return false;
    if (field == 22) *start_time = value;
  }
  return true;
}

bool process_is_wallpaperd(pid_t pid) {
  std::ifstream file("/proc/" + std::to_string(pid) + "/cmdline",
                     std::ios::binary);
  std::string command;
  if (!file || !std::getline(file, command, '\0')) return false;
  return command.find("lattice-wallpaperd") != std::string::npos;
}

bool process_matches(const PidRecord& record) {
  if (record.pid <= 0 || (kill(record.pid, 0) != 0 && errno != EPERM)) return false;
  unsigned long long current_start_time = 0;
  if (record.start_time != 0)
    return process_start_time(record.pid, &current_start_time) &&
           current_start_time == record.start_time;
  return process_is_wallpaperd(record.pid);
}

bool daemonize(std::string* error) {
  const pid_t first_fork = fork();
  if (first_fork < 0) {
    if (error != nullptr) *error = "unable to detach: fork failed";
    return false;
  }
  if (first_fork > 0) std::exit(0);
  if (setsid() < 0) {
    if (error != nullptr) *error = "unable to detach: setsid failed";
    return false;
  }
  const pid_t second_fork = fork();
  if (second_fork < 0) {
    if (error != nullptr) *error = "unable to detach: second fork failed";
    return false;
  }
  if (second_fork > 0) std::exit(0);
  umask(0);
  if (chdir("/") != 0) {
    if (error != nullptr) *error = "unable to detach: chdir failed";
    return false;
  }
  const int input = open("/dev/null", O_RDONLY);
  const std::string log_path = runtime_file("log");
  const int log = open(log_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
  if (input < 0 || log < 0 || dup2(input, STDIN_FILENO) < 0 ||
      dup2(log, STDOUT_FILENO) < 0 || dup2(log, STDERR_FILENO) < 0) {
    if (error != nullptr) *error = "unable to detach: standard stream setup failed";
    return false;
  }
  close(input);
  close(log);
  return true;
}

class PidFile final {
 public:
  bool create(std::string* error) {
    path_ = runtime_file("pid");
    FILE* existing = std::fopen(path_.c_str(), "r");
    if (existing != nullptr) {
      long pid = 0;
      unsigned long long start_time = 0;
      const bool parsed = std::fscanf(existing, "%ld %llu", &pid, &start_time) >= 1;
      std::fclose(existing);
      if (parsed && process_matches({static_cast<pid_t>(pid), start_time})) {
        if (error != nullptr) *error = "lattice-wallpaperd is already running";
        return false;
      }
      std::remove(path_.c_str());
    }
    FILE* file = std::fopen(path_.c_str(), "w");
    if (file == nullptr) {
      if (error != nullptr) *error = "unable to create PID file: " + path_;
      return false;
    }
    unsigned long long start_time = 0;
    if (!process_start_time(getpid(), &start_time)) {
      std::fclose(file);
      std::remove(path_.c_str());
      if (error != nullptr) *error = "unable to determine process start time";
      return false;
    }
    std::fprintf(file, "%ld %llu\n", static_cast<long>(getpid()), start_time);
    std::fclose(file);
    active_ = true;
    return true;
  }

  ~PidFile() {
    if (active_) std::remove(path_.c_str());
  }

 private:
  std::string path_;
  bool active_ = false;
};

int reload_running_instance() {
  const std::string path = runtime_file("pid");
  FILE* file = std::fopen(path.c_str(), "r");
  if (file == nullptr) {
    std::fprintf(stderr, "lattice-wallpaperd: no running instance found\n");
    return 1;
  }
  long pid = 0;
  unsigned long long start_time = 0;
  const bool parsed = std::fscanf(file, "%ld %llu", &pid, &start_time) >= 1;
  std::fclose(file);
  const PidRecord record{static_cast<pid_t>(pid), start_time};
  const bool matches = parsed && process_matches(record);
  if (!matches || kill(record.pid, SIGHUP) != 0) {
    if (!matches || errno == ESRCH) std::remove(path.c_str());
    std::fprintf(stderr, "lattice-wallpaperd: unable to reload running instance\n");
    return 1;
  }
  std::printf("lattice-wallpaperd: reload requested\n");
  return 0;
}

bool read_running_pid(PidRecord* record) {
  FILE* file = std::fopen(runtime_file("pid").c_str(), "r");
  if (file == nullptr) return false;
  long value = 0;
  unsigned long long start_time = 0;
  const bool parsed = std::fscanf(file, "%ld %llu", &value, &start_time) >= 1;
  std::fclose(file);
  if (!parsed || value <= 0) return false;
  record->pid = static_cast<pid_t>(value);
  record->start_time = start_time;
  return true;
}

int status_running_instance() {
  PidRecord record;
  if (read_running_pid(&record) && process_matches(record)) {
    std::printf("lattice-wallpaperd is running (pid %ld)\n",
                static_cast<long>(record.pid));
    return 0;
  }
  std::remove(runtime_file("pid").c_str());
  std::puts("lattice-wallpaperd is not running");
  return 3;
}

int stop_running_instance() {
  PidRecord record;
  if (!read_running_pid(&record) || !process_matches(record)) {
    std::remove(runtime_file("pid").c_str());
    std::puts("lattice-wallpaperd is not running");
    return 0;
  }
  if (kill(record.pid, SIGTERM) != 0) {
    std::fprintf(stderr, "lattice-wallpaperd: unable to stop process %ld\n",
                 static_cast<long>(record.pid));
    return 1;
  }
  for (int attempt = 0; attempt < 100; ++attempt) {
    if (!process_matches(record) ||
        !std::filesystem::exists(runtime_file("pid"))) {
      std::remove(runtime_file("pid").c_str());
      std::printf("lattice-wallpaperd stopped (pid %ld)\n",
                  static_cast<long>(record.pid));
      return 0;
    }
    usleep(20'000);
  }
  std::fprintf(stderr, "lattice-wallpaperd: process %ld did not stop\n",
               static_cast<long>(record.pid));
  return 1;
}

void debug_log(bool enabled, const char* format, ...) {
  if (!enabled) return;
  std::fputs("lattice-wallpaperd: debug: ", stderr);
  va_list arguments;
  va_start(arguments, format);
  std::vfprintf(stderr, format, arguments);
  va_end(arguments);
  std::fputc('\n', stderr);
}

bool validate_config_images(const lattice::config::WallpaperConfig& config,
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
    lattice::image::Image image;
    std::string image_error;
    if (!lattice::image::Image::load_file(path, &image, &image_error)) {
      if (error != nullptr) *error = image_error;
      return false;
    }
  }
  return true;
}

bool validate_config_plugins(const lattice::config::WallpaperConfig& config,
                             std::string* error) {
  lattice::plugins::PluginRegistry registry;
  for (const auto& plugin : config.plugins) {
    if (!registry.load(plugin.path, error)) return false;
  }
  return true;
}

int dependency_smoke_test() {
  lua_State* lua = luaL_newstate();
  if (lua == nullptr) {
    std::fprintf(stderr, "lattice-wallpaperd: Lua initialization failed\n");
    return 1;
  }

  uint32_t vulkan_version = VK_MAKE_API_VERSION(0, 1, 0, 0);
  if (vkEnumerateInstanceVersion(&vulkan_version) != VK_SUCCESS) {
    std::fprintf(stderr, "lattice-wallpaperd: Vulkan is unavailable\n");
    lua_close(lua);
    return 1;
  }

  lattice_audio_options_v1 audio_options{};
  lattice_audio_capture* audio_capture = nullptr;
  char audio_error[512]{};
  if (lattice_audio_options_default_v1(&audio_options) !=
          LATTICE_AUDIO_RESULT_OK ||
      lattice_audio_capture_create_v1(&audio_options, &audio_capture,
                                      audio_error, sizeof(audio_error)) !=
          LATTICE_AUDIO_RESULT_OK) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", audio_error);
    lua_close(lua);
    return 1;
  }
  lattice_audio_capture_destroy_v1(audio_capture);

  lua_close(lua);
  return 0;
}

int audio_test(bool debug) {
  stop_requested = 0;
  if (!install_signal_handler(SIGINT) || !install_signal_handler(SIGTERM)) {
    std::fprintf(stderr, "lattice-wallpaperd: unable to install signal handlers\n");
    return 1;
  }
  lattice::audio::PipeWireCapture capture;
  capture.set_debug(debug);
  std::string error;
  if (!capture.start(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  std::printf("lattice-wallpaperd: audio test running; press Ctrl-C to stop\n");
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
  lattice::wayland::OutputManager manager;
  std::string error;
  if (!manager.initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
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
  lattice::wayland::OutputManager outputs;
  std::string error;
  if (!outputs.initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  lattice::wayland::WallpaperSurfaceManager surfaces(outputs);
  if (!surfaces.create_for_all_outputs(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  for (const auto& [global_name, surface] : surfaces.surfaces()) {
    std::printf("surface for output %u configured at %ux%u\n", global_name,
                surface.width, surface.height);
  }
  return 0;
}

int run_renderer(bool continuous, bool debug, bool headless,
                 lattice::config::WallpaperConfig config,
                 const std::string& config_path) {
  debug_log(debug, "configuration file: %s",
            config_path.empty() ? "<default>" : config_path.c_str());
  for (const auto& plugin : config.plugins)
    debug_log(debug, "configured plugin module: %s", plugin.path.c_str());
  std::string detach_error;
  if (headless && !daemonize(&detach_error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", detach_error.c_str());
    return 1;
  }
  PidFile pid_file;
  if (continuous && !pid_file.create(&detach_error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", detach_error.c_str());
    return 1;
  }
  if (continuous) {
    if (!install_signal_handler(SIGINT) || !install_signal_handler(SIGTERM) ||
        (!config_path.empty() && !install_signal_handler(SIGHUP))) {
      std::fprintf(stderr, "lattice-wallpaperd: unable to install signal handlers\n");
      return 1;
    }
  }
  lattice::wayland::OutputManager outputs;
  outputs.set_debug(debug);
  std::string error;
  if (!outputs.initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  std::array<char, 512> settings_error{};
  using SettingsClientPtr = std::unique_ptr<
      lattice_settings_client,
      decltype(&lattice_settings_client_destroy)>;
  SettingsClientPtr settings_client(
      lattice_settings_client_create_v1(settings_error.data(),
                                        settings_error.size()),
      lattice_settings_client_destroy);
  WallpaperSettingQueue setting_updates;
  bool settings_available = settings_client != nullptr;
  if (!settings_available) {
    std::fprintf(stderr,
                 "lattice-wallpaperd: settings service unavailable; using Lua wallpaper configuration: %s\n",
                 settings_error.data());
  } else {
    (void)lattice_settings_client_subscribe_wallpaper_changes_v1(
        settings_client.get(), wallpaper_setting_changed, &setting_updates);
    for (const auto& [global_name, output] : outputs.outputs()) {
      (void)global_name;
      if (output.name.empty()) continue;
      std::array<char, 4096> wallpaper_path{};
      settings_error.fill('\0');
      const auto result =
          lattice_settings_client_get_wallpaper_for_output_v1(
              settings_client.get(), output.name.c_str(), wallpaper_path.data(),
              wallpaper_path.size(), settings_error.data(),
              settings_error.size());
      if (result != LATTICE_SETTINGS_RESULT_OK) {
        std::fprintf(stderr,
                     "lattice-wallpaperd: unable to read appearance settings; using Lua wallpaper configuration: %s\n",
                     settings_error.data());
        settings_available = false;
        break;
      }
      if (wallpaper_path[0] == '\0') continue;
      auto runtime_settings = config.for_output(output.name);
      // Persistent appearance settings own the wallpaper path only. Keep the
      // Lua plugin list and its settings unchanged for this runtime.
      runtime_settings.image_path = wallpaper_path.data();
      runtime_settings.image_enabled = true;
      lattice::image::Image image_check;
      std::string image_error;
      if (!lattice::image::Image::load_file(runtime_settings.image_path,
                                            &image_check, &image_error)) {
        std::fprintf(stderr,
                     "lattice-wallpaperd: ignoring invalid appearance wallpaper for %s: %s\n",
                     output.name.c_str(), image_error.c_str());
        continue;
      }
      config.runtime_output_overrides[output.name] =
          std::move(runtime_settings);
      debug_log(debug, "appearance wallpaper for %s: %s",
                output.name.c_str(), wallpaper_path.data());
    }
  }
  lattice::wayland::WallpaperSurfaceManager surfaces(outputs);
  surfaces.set_debug(debug);
  if (!surfaces.create_for_all_outputs(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  lattice::plugins::WaylandPluginHost plugin_host(surfaces);
  std::string plugin_error;
  auto plugin_runtime = lattice::plugins::PluginRuntime::prepare(
      config.plugins, plugin_host.api(), &plugin_error);
  if (plugin_runtime == nullptr) {
    std::fprintf(stderr, "lattice-wallpaperd: plugin startup failed: %s\n",
                 plugin_error.c_str());
    return 1;
  }
  if (!surfaces.sync_plugin_surfaces(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  debug_log(debug, "prepared %zu plugin(s)", plugin_runtime->size());
  for (const auto& [name, settings] : config.outputs) {
    (void)settings;
    const auto connected = std::any_of(
        outputs.outputs().begin(), outputs.outputs().end(),
        [&name](const auto& entry) { return entry.second.name == name; });
    if (!connected)
      std::fprintf(stderr,
                   "lattice-wallpaperd: warning: configured output is not connected: %s\n",
                   name.c_str());
  }
  std::map<std::uint32_t, lattice::image::Image> images;
  const auto load_images = [&](const lattice::config::WallpaperConfig& settings_config,
                               std::map<std::uint32_t,
                                        lattice::image::Image>* destination)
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
      lattice::image::Image image;
      std::string image_error;
      if (!lattice::image::Image::load_file(settings.image_path, &image,
                                            &image_error)) {
        std::fprintf(stderr, "lattice-wallpaperd: output %s: %s\n",
                     output.name.c_str(), image_error.c_str());
        return false;
      }
      target.emplace(global_name, std::move(image));
    }
    return true;
  };
  if (!load_images(config, &images)) return 1;
  auto renderer = std::make_unique<lattice::graphics::VulkanRenderer>(
      surfaces, config, images);
  if (!renderer->initialize(&error)) {
    std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
    return 1;
  }
  debug_log(debug, "Vulkan renderer initialized for %zu output(s)",
            outputs.outputs().size());
  std::unique_ptr<lattice::audio::PipeWireCapture> audio_capture;
  lattice::scene::AudioReactiveScene scene;
  if (continuous) {
    audio_capture = std::make_unique<lattice::audio::PipeWireCapture>();
    audio_capture->set_debug(debug);
    std::size_t spectrum_samples = 256;
    int spectrum_autosens = 1;
    double spectrum_noise_reduction = 0.35;
    int spectrum_low_cutoff = 50;
    int spectrum_high_cutoff = 10000;
    auto setting_number = [&](const std::string& key, double fallback) {
      for (const auto& plugin : config.plugins) {
        const auto found = plugin.settings.find(key);
        if (found == plugin.settings.end()) continue;
        char* end = nullptr;
        const double value = std::strtod(found->second.c_str(), &end);
        if (end != found->second.c_str() && *end == '\0' &&
            std::isfinite(value))
          return value;
      }
      return fallback;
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
    if (!audio_capture->configure_spectrum(
            spectrum_samples, spectrum_autosens, spectrum_noise_reduction,
            spectrum_low_cutoff, spectrum_high_cutoff, &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    debug_log(debug, "Cava configured: %zu bins, autosens %d, noise reduction %.2f, "
                    "cutoffs %d-%d Hz",
              spectrum_samples, spectrum_autosens, spectrum_noise_reduction,
              spectrum_low_cutoff, spectrum_high_cutoff);
    if (!audio_capture->start(&error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
  }
  std::uint64_t output_revision = outputs.revision();
  std::uint64_t surface_revision = surfaces.revision();
  std::uint64_t rendered_audio_sequence = 0;
  std::map<std::uint32_t, std::string> known_outputs;
  for (const auto& [global_name, output] : outputs.outputs())
    known_outputs.emplace(global_name, output.name);
  do {
    bool audio_update_ready = false;
    if (audio_capture)
      audio_update_ready =
          audio_capture->latest_snapshot().sequence != rendered_audio_sequence;
    if (!continuous || surfaces.ready_for_frame() || audio_update_ready) {
      lattice_plugin_frame_v1 plugin_frame{
          sizeof(lattice_plugin_frame_v1),
          static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
              std::chrono::steady_clock::now().time_since_epoch()).count()),
          0.0, nullptr, 0, 0};
      if (audio_capture) {
        const auto snapshot = audio_capture->latest_snapshot();
        rendered_audio_sequence = snapshot.sequence;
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
        lattice::scene::SceneInput input;
        input.timestamp_ns = snapshot.timestamp_ns;
        input.silent = snapshot.silent;
        input.underrun = snapshot.underrun;
        for (const double value : snapshot.spectrum)
          input.audio_level = std::max(input.audio_level, value);
        const auto scene_frame = scene.update(input);
        if (!renderer->update_scene(scene_frame, &error)) {
          std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
          return 1;
        }
        plugin_frame.timestamp_ns = snapshot.timestamp_ns;
        plugin_frame.audio_level = scene_frame.audio_level;
        plugin_frame.spectrum = snapshot.spectrum.data();
        plugin_frame.spectrum_count = static_cast<std::uint32_t>(snapshot.spectrum.size());
        plugin_frame.spectrum_channels = snapshot.spectrum_channels;
      }
      if (!plugin_runtime->update(plugin_frame, &error)) {
        std::fprintf(stderr, "lattice-wallpaperd: plugin frame failed: %s\n",
                     error.c_str());
        return 1;
      }
      lattice::render::CommandList plugin_commands;
      if (!plugin_runtime->render(plugin_frame, &plugin_commands, &error)) {
        std::fprintf(stderr, "lattice-wallpaperd: plugin render failed: %s\n",
                     error.c_str());
        return 1;
      }
      static auto last_plugin_render_debug =
          std::chrono::steady_clock::time_point{};
      const auto plugin_render_now = std::chrono::steady_clock::now();
      if (debug && plugin_render_now - last_plugin_render_debug >=
                       std::chrono::seconds(1)) {
        last_plugin_render_debug = plugin_render_now;
        lattice::render::Command first_command{};
        if (plugin_commands.size() != 0 &&
            plugin_commands.get(0, &first_command)) {
          debug_log(debug,
                    "plugin render: commands=%zu first={type=%u target=%llu "
                    "tag=%p rect=%0.1f,%0.1f %0.1fx%0.1f rgba=%0.2f,%0.2f,%0.2f,%0.2f}",
                    plugin_commands.size(), first_command.type,
                    static_cast<unsigned long long>(first_command.target_id),
                    first_command.user_tag, first_command.x, first_command.y,
                    first_command.width, first_command.height,
                    first_command.color[0], first_command.color[1],
                    first_command.color[2], first_command.color[3]);
        } else {
          debug_log(debug, "plugin render: commands=%zu",
                    plugin_commands.size());
        }
      }
      if (!renderer->update_commands(plugin_commands, &error)) {
        std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
        return 1;
      }
      if (!continuous || surfaces.request_frame_callbacks()) {
        if (!renderer->render_frame(&error)) {
          std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
          return 1;
        }
        if (renderer->needs_recreate()) {
          renderer->shutdown();
          if (!surfaces.sync(&error) || !load_images(config, &images) ||
              !renderer->initialize(&error)) {
            std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
            return 1;
          }
          output_revision = outputs.revision();
          surface_revision = surfaces.revision();
          known_outputs.clear();
          for (const auto& [global_name, output] : outputs.outputs())
            known_outputs.emplace(global_name, output.name);
        }
      } else {
        std::fprintf(stderr,
                     "lattice-wallpaperd: unable to request Wayland frame callback\n");
        return 1;
      }
    }
    if (!continuous) break;
    if (!wait_for_wayland_events(outputs.display(), &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    if (settings_available)
      lattice_settings_client_dispatch_v1(settings_client.get());
    if (stop_requested != 0) break;
    if (!setting_updates.updates.empty()) {
      auto updates = std::move(setting_updates.updates);
      setting_updates.updates.clear();
      for (const auto& update : updates) {
        lattice::config::WallpaperConfig replacement_config = config;
        if (update.wallpaper_path.empty()) {
          replacement_config.runtime_output_overrides.erase(
              update.output_name);
        } else {
          auto runtime_settings = replacement_config.for_output(
              update.output_name);
          runtime_settings.image_path = update.wallpaper_path;
          runtime_settings.image_enabled = true;
          lattice::image::Image image_check;
          std::string image_error;
          if (!lattice::image::Image::load_file(update.wallpaper_path,
                                                &image_check,
                                                &image_error)) {
            std::fprintf(stderr,
                         "lattice-wallpaperd: ignoring invalid appearance wallpaper for %s: %s\n",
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
        std::map<std::uint32_t, lattice::image::Image> replacement_images;
        if (!load_images(replacement_config, &replacement_images)) {
          std::fprintf(stderr,
                       "lattice-wallpaperd: could not load wallpaper update for %s\n",
                       update.output_name.c_str());
          continue;
        }
        auto replacement_renderer =
            std::make_unique<lattice::graphics::VulkanRenderer>(
                surfaces, replacement_config, replacement_images);
        std::string replacement_error;
        // A Wayland surface can have only one active Vulkan FIFO/swapchain.
        // Retire the current renderer before preparing its replacement.
        renderer->shutdown();
        if (!replacement_renderer->initialize(&replacement_error)) {
          std::string restore_error;
          if (!renderer->initialize(&restore_error)) {
            std::fprintf(stderr,
                         "lattice-wallpaperd: unable to prepare wallpaper update: %s\n"
                         "lattice-wallpaperd: unable to restore the active renderer: %s\n",
                         replacement_error.c_str(), restore_error.c_str());
            return 1;
          }
          std::fprintf(stderr,
                       "lattice-wallpaperd: unable to prepare wallpaper update: %s\n",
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
      lattice::config::WallpaperConfig replacement;
      std::string reload_error;
      if (!lattice::config::WallpaperConfigLoader::load_file(
              config_path, &replacement, &reload_error)) {
        std::fprintf(stderr, "lattice-wallpaperd: configuration reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }
      replacement.runtime_output_overrides = config.runtime_output_overrides;
      if (!validate_config_images(replacement, &reload_error)) {
        std::fprintf(stderr, "lattice-wallpaperd: configuration reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }
      auto replacement_plugins = lattice::plugins::PluginRuntime::prepare(
          replacement.plugins, plugin_host.api(), &reload_error);
      if (replacement_plugins == nullptr) {
        std::fprintf(stderr,
                     "lattice-wallpaperd: plugin configuration reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }
      if (!surfaces.sync_plugin_surfaces(&reload_error)) {
        std::fprintf(stderr,
                     "lattice-wallpaperd: plugin surface reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }
      std::map<std::uint32_t, lattice::image::Image> replacement_images;
      if (!load_images(replacement, &replacement_images)) {
        std::fprintf(stderr,
                     "lattice-wallpaperd: configuration reload failed while loading images\n");
        continue;
      }
      auto replacement_renderer =
          std::make_unique<lattice::graphics::VulkanRenderer>(
              surfaces, replacement, replacement_images);
      if (!replacement_renderer->initialize(&reload_error)) {
        std::fprintf(stderr,
                     "lattice-wallpaperd: configuration reload failed: %s\n",
                     reload_error.c_str());
        continue;
      }

      // Prepare the complete replacement renderer while the active runtime is
      // still intact. Only retire the old Vulkan resources after preparation
      // succeeds, and retire them before destroying their plugin surfaces.
      renderer->shutdown();
      std::swap(config, replacement);
      images.swap(replacement_images);
      renderer = std::move(replacement_renderer);
      plugin_runtime = std::move(replacement_plugins);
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
    debug_log(debug, "Wayland lifecycle change: output revision %llu, surface revision %llu",
              static_cast<unsigned long long>(outputs.revision()),
              static_cast<unsigned long long>(surfaces.revision()));
    debug_log(debug, "reconciling wallpaper resources after lifecycle change");
    // Recreate swapchains after any output metadata or layer-surface change.
    // Destroy Vulkan WSI resources before sync() destroys native surfaces.
    renderer->shutdown();
    if (!surfaces.sync(&error) || !load_images(config, &images) ||
        !renderer->initialize(&error)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    output_revision = outputs.revision();
    surface_revision = surfaces.revision();
    debug_log(debug, "wallpaper resources reconciled for %zu output(s)",
              outputs.outputs().size());
  } while (continuous);
  return 0;
}

bool load_config_argument(int argc, char** argv,
                          lattice::config::WallpaperConfig* config,
                          bool require_path, std::string* error,
                          std::string* loaded_path = nullptr) {
  std::string path;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--config") != 0) continue;
    if (i + 1 >= argc) {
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
  return lattice::config::WallpaperConfigLoader::load_file(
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
    std::puts("lattice-wallpaperd 0.1.0");
    return 0;
  }

  if (argc > 1 && std::strcmp(argv[1], "--check-dependencies") == 0) {
    return dependency_smoke_test();
  }

  if (argc > 1 && std::strcmp(argv[1], "--audio-test") == 0)
    return audio_test(has_argument(argc, argv, "--debug"));

  if (argc > 1 && std::strcmp(argv[1], "--reload") == 0)
    return reload_running_instance();

  if (argc > 1 && std::strcmp(argv[1], "--status") == 0)
    return status_running_instance();

  if (argc > 1 && std::strcmp(argv[1], "--stop") == 0)
    return stop_running_instance();

  if (argc > 1 && std::strcmp(argv[1], "--list-outputs") == 0) {
    return list_outputs();
  }

  if (argc > 1 && std::strcmp(argv[1], "--create-surfaces") == 0) {
    return create_wallpaper_surfaces();
  }

  if (argc > 1 && std::strcmp(argv[1], "--run") == 0) {
    lattice::config::WallpaperConfig config;
    std::string config_path;
    std::string error;
    if (!load_config_argument(argc, argv, &config, false, &error, &config_path)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    return run_renderer(true, has_argument(argc, argv, "--debug"),
                        has_argument(argc, argv, "--headless"),
                        std::move(config), config_path);
  }

  if (argc > 1 && std::strcmp(argv[1], "--render-frame") == 0) {
    lattice::config::WallpaperConfig config;
    std::string config_path;
    std::string error;
    if (!load_config_argument(argc, argv, &config, false, &error, &config_path)) {
      std::fprintf(stderr, "lattice-wallpaperd: %s\n", error.c_str());
      return 1;
    }
    return run_renderer(false, has_argument(argc, argv, "--debug"), false,
                        std::move(config), config_path);
  }

  if (argc > 1 && std::strcmp(argv[1], "--check-config") == 0) {
    lattice::config::WallpaperConfig config;
    std::string error;
    if (!load_config_argument(argc, argv, &config, true, &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: invalid configuration: %s\n",
                   error.c_str());
      return 1;
    }
    if (!validate_config_images(config, &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: invalid configuration: %s\n",
                   error.c_str());
      return 1;
    }
    if (!validate_config_plugins(config, &error)) {
      std::fprintf(stderr, "lattice-wallpaperd: invalid configuration: %s\n",
                   error.c_str());
      return 1;
    }
    std::printf("configuration valid; %zu output override(s), default %s\n",
                config.outputs.size(),
                config.defaults.image_path.empty() ? "color" : "image");
    return 0;
  }

  std::puts("lattice-wallpaperd: implementation not started");
  std::puts("use --check-dependencies, --list-outputs, --create-surfaces,");
  std::puts("--render-frame, --run [--headless], --audio-test, --reload, --status, or --stop");
  return 0;
}
