#pragma once

#include "../dsp/cava_analyzer.hpp"

#include <pipewire/stream.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct pw_context;
struct pw_core;
struct pw_thread_loop;
struct spa_source;
struct spa_hook;
struct spa_pod;

namespace lattice::audio {

struct AudioSnapshot {
  std::vector<float> waveform;
  std::vector<double> spectrum;
  std::uint32_t spectrum_channels = 0;
  std::uint64_t sequence = 0;
  std::uint64_t timestamp_ns = 0;
  bool silent = true;
  bool underrun = false;
};

class PipeWireCapture final {
 public:
  PipeWireCapture() = default;
  PipeWireCapture(const PipeWireCapture&) = delete;
  PipeWireCapture& operator=(const PipeWireCapture&) = delete;
  ~PipeWireCapture();

  bool start(std::string* error);
  bool configure_spectrum(std::size_t sample_count, int autosens,
                          double noise_reduction, int low_cutoff,
                          int high_cutoff, std::string* error);
  void stop();
  void set_debug(bool enabled) { debug_ = enabled; }
  bool streaming() const { return streaming_.load(std::memory_order_acquire); }
  AudioSnapshot latest_snapshot() const;

 private:
  static void on_stream_destroy(void* data);
  static void on_stream_state_changed(void* data, enum pw_stream_state old_state,
                                      enum pw_stream_state state, const char* error);
  static void on_stream_param_changed(void* data, std::uint32_t id,
                                      const struct spa_pod* param);
  static void on_stream_process(void* data);
  static void on_stream_drained(void* data);
  static void on_reconnect_event(void* data, std::uint64_t count);

  bool connect_stream(std::string* error);
  void handle_format(const struct spa_pod* param);
  void process();
  void publish_snapshot(const float* samples, std::size_t frames,
                        std::uint64_t timestamp_ns);
  void log_state(const char* message) const;

  pw_thread_loop* loop_ = nullptr;
  pw_context* context_ = nullptr;
  pw_core* core_ = nullptr;
  pw_stream* stream_ = nullptr;
  spa_source* reconnect_source_ = nullptr;
  spa_hook* stream_listener_ = nullptr;
  lattice::dsp::CavaAnalyzer analyzer_;
  std::array<float, 4096 * 2> conversion_buffer_{};
  static constexpr std::size_t waveform_samples = 512;
  static constexpr unsigned int snapshot_count = 3;
  static constexpr std::uint32_t snapshot_writer = 1u << 31;
  AudioSnapshot snapshots_[snapshot_count];
  mutable std::atomic<std::uint32_t> snapshot_readers_[snapshot_count]{};
  std::atomic<unsigned int> published_snapshot_{0};
  unsigned int next_snapshot_ = 0;
  std::uint64_t sequence_ = 0;
  std::atomic<bool> streaming_{false};
  std::atomic<bool> underrun_{false};
  std::atomic<bool> stopping_{false};
  bool debug_ = false;
  bool pw_initialized_ = false;
  bool initialized_ = false;
  unsigned int negotiated_rate_ = 48000;
  unsigned int negotiated_channels_ = 2;
};

}  // namespace lattice::audio
