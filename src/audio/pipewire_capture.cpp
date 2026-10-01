#include "pipewire_capture.hpp"

#include <pipewire/context.h>
#include <pipewire/core.h>
#include <pipewire/pipewire.h>
#include <pipewire/stream.h>
#include <pipewire/thread-loop.h>
#include <pipewire/loop.h>
#include <spa/param/audio/raw-utils.h>
#include <spa/param/audio/raw.h>
#include <spa/param/param.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace lattice::audio {

namespace {

constexpr unsigned int sample_rate = 48000;
constexpr unsigned int channels = 2;

}  // namespace

PipeWireCapture::~PipeWireCapture() {
  stop();
}

bool PipeWireCapture::start(std::string* error) {
  if (initialized_) return true;
  stopping_.store(false, std::memory_order_release);
  std::string analyzer_error;
  if (!analyzer_.initialize(&analyzer_error)) {
    if (error != nullptr) *error = analyzer_error;
    return false;
  }
  for (auto& snapshot : snapshots_) {
    snapshot.waveform.assign(waveform_samples, 0.0F);
    snapshot.spectrum.reserve(2048 * 2);
    snapshot.spectrum.assign(analyzer_.bars() * analyzer_.channels(), 0.0);
    snapshot.spectrum_channels = analyzer_.channels();
  }
  published_snapshot_.store(0, std::memory_order_release);
  next_snapshot_ = 1;
  sequence_ = 0;
  underrun_.store(false, std::memory_order_release);
  pw_init(nullptr, nullptr);
  pw_initialized_ = true;
  loop_ = pw_thread_loop_new("lattice-audio", nullptr);
  if (loop_ == nullptr) {
    if (error != nullptr) *error = "unable to create PipeWire thread loop";
    pw_deinit();
    pw_initialized_ = false;
    return false;
  }
  context_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
  if (context_ == nullptr) {
    if (error != nullptr) *error = "unable to create PipeWire context";
    stop();
    return false;
  }
  core_ = pw_context_connect(context_, nullptr, 0);
  if (core_ == nullptr) {
    if (error != nullptr) *error = "unable to connect to PipeWire";
    stop();
    return false;
  }
  if (pw_thread_loop_start(loop_) < 0) {
    if (error != nullptr) *error = "unable to start PipeWire thread loop";
    stop();
    return false;
  }
  pw_thread_loop_lock(loop_);
  reconnect_source_ = pw_loop_add_event(
      pw_thread_loop_get_loop(loop_), on_reconnect_event, this);
  const bool connected = connect_stream(error);
  pw_thread_loop_unlock(loop_);
  if (reconnect_source_ == nullptr || !connected) {
    if (error != nullptr && reconnect_source_ == nullptr)
      *error = "unable to create PipeWire reconnect event";
    stop();
    return false;
  }
  initialized_ = true;
  log_state("PipeWire capture started");
  return true;
}

bool PipeWireCapture::configure_spectrum(std::size_t sample_count, int autosens,
                                         double noise_reduction, int low_cutoff,
                                         int high_cutoff, std::string* error) {
  return analyzer_.configure(sample_count, autosens, noise_reduction,
                             low_cutoff, high_cutoff, error);
}

bool PipeWireCapture::connect_stream(std::string* error) {
  pw_properties* properties = pw_properties_new(
      PW_KEY_MEDIA_TYPE, "Audio",
      PW_KEY_MEDIA_CATEGORY, "Capture",
      PW_KEY_MEDIA_ROLE, "DSP",
      PW_KEY_NODE_NAME, "lattice-wallpaperd-audio",
      PW_KEY_STREAM_CAPTURE_SINK, "true",
      PW_KEY_STREAM_MONITOR, "true",
      PW_KEY_NODE_LATENCY, "512/48000",
      nullptr);
  stream_ = pw_stream_new(core_, "lattice-wallpaperd audio capture", properties);
  if (stream_ == nullptr) {
    if (error != nullptr) *error = "unable to create PipeWire capture stream";
    return false;
  }
  static const pw_stream_events events = {
      PW_VERSION_STREAM_EVENTS,
      on_stream_destroy,
      on_stream_state_changed,
      nullptr,
      nullptr,
      on_stream_param_changed,
      nullptr,
      nullptr,
      on_stream_process,
      on_stream_drained,
      nullptr,
      nullptr,
  };
  static spa_hook listener;
  stream_listener_ = &listener;
  pw_stream_add_listener(stream_, stream_listener_, &events, this);

  spa_audio_info_raw format{};
  format.format = SPA_AUDIO_FORMAT_F32;
  format.rate = sample_rate;
  format.channels = channels;
  format.position[0] = SPA_AUDIO_CHANNEL_FL;
  format.position[1] = SPA_AUDIO_CHANNEL_FR;
  std::uint8_t pod_buffer[1024];
  spa_pod_builder builder = SPA_POD_BUILDER_INIT(pod_buffer, sizeof(pod_buffer));
  const spa_pod* params[] = {
      spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &format),
  };
  const int result = pw_stream_connect(
      stream_, PW_DIRECTION_INPUT, PW_ID_ANY,
      static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT |
                                   PW_STREAM_FLAG_MAP_BUFFERS),
      params, 1);
  if (result < 0) {
    if (error != nullptr)
      *error = "unable to connect PipeWire capture stream: " +
               std::string(std::strerror(-result));
    return false;
  }
  return true;
}

void PipeWireCapture::stop() {
  stopping_.store(true, std::memory_order_release);
  streaming_.store(false, std::memory_order_release);
  if (loop_ != nullptr && core_ != nullptr) {
    pw_thread_loop_lock(loop_);
    if (stream_ != nullptr) {
      pw_stream_disconnect(stream_);
      pw_stream_destroy(stream_);
      stream_ = nullptr;
    }
    if (reconnect_source_ != nullptr) {
      pw_loop_destroy_source(pw_thread_loop_get_loop(loop_), reconnect_source_);
      reconnect_source_ = nullptr;
    }
    pw_core_disconnect(core_);
    core_ = nullptr;
    pw_thread_loop_unlock(loop_);
  }
  if (loop_ != nullptr) {
    pw_thread_loop_stop(loop_);
    if (context_ != nullptr) {
      pw_context_destroy(context_);
      context_ = nullptr;
    }
    pw_thread_loop_destroy(loop_);
    loop_ = nullptr;
  }
  if (initialized_) log_state("PipeWire capture stopped");
  initialized_ = false;
  if (pw_initialized_) {
    pw_deinit();
    pw_initialized_ = false;
  }
}

void PipeWireCapture::on_stream_destroy(void* data) {
  auto* capture = static_cast<PipeWireCapture*>(data);
  capture->stream_ = nullptr;
}

void PipeWireCapture::on_stream_state_changed(void* data,
                                              enum pw_stream_state old_state,
                                              enum pw_stream_state state,
                                              const char* error) {
  auto* capture = static_cast<PipeWireCapture*>(data);
  (void)old_state;
  capture->streaming_.store(state == PW_STREAM_STATE_STREAMING,
                            std::memory_order_release);
  if (state != PW_STREAM_STATE_STREAMING)
    capture->underrun_.store(true, std::memory_order_release);
  if (capture->debug_) {
    std::fprintf(stderr, "lattice-wallpaperd: debug: PipeWire capture state: %s",
                 pw_stream_state_as_string(state));
    if (error != nullptr) std::fprintf(stderr, " (%s)", error);
    std::fputc('\n', stderr);
  }
  if (!capture->stopping_.load(std::memory_order_acquire) &&
      (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) &&
      capture->reconnect_source_ != nullptr)
    pw_loop_signal_event(pw_thread_loop_get_loop(capture->loop_),
                         capture->reconnect_source_);
}

void PipeWireCapture::on_stream_param_changed(void* data, std::uint32_t id,
                                              const struct spa_pod* param) {
  if (id == SPA_PARAM_Format && param != nullptr)
    static_cast<PipeWireCapture*>(data)->handle_format(param);
}

void PipeWireCapture::on_stream_process(void* data) {
  static_cast<PipeWireCapture*>(data)->process();
}

void PipeWireCapture::on_stream_drained(void* data) {
  (void)data;
}

void PipeWireCapture::on_reconnect_event(void* data, std::uint64_t count) {
  (void)count;
  auto* capture = static_cast<PipeWireCapture*>(data);
  if (capture->stopping_.load(std::memory_order_acquire)) return;
  if (capture->stream_ != nullptr) {
    pw_stream_disconnect(capture->stream_);
    pw_stream_destroy(capture->stream_);
    capture->stream_ = nullptr;
  }
  std::string error;
  if (!capture->connect_stream(&error)) {
    capture->streaming_.store(false, std::memory_order_release);
    if (capture->debug_)
      std::fprintf(stderr, "lattice-wallpaperd: debug: PipeWire reconnect failed: %s\n",
                   error.c_str());
    return;
  }
  capture->log_state("PipeWire capture reconnected");
}

void PipeWireCapture::handle_format(const struct spa_pod* param) {
  spa_audio_info_raw format{};
  if (spa_format_audio_raw_parse(param, &format) < 0) return;
  if (format.format != SPA_AUDIO_FORMAT_F32 || format.channels == 0 ||
      format.channels > 2 || format.rate == 0) {
    if (debug_)
      std::fprintf(stderr,
                   "lattice-wallpaperd: debug: unsupported PipeWire audio format\n");
    return;
  }
  if (format.rate == negotiated_rate_ &&
      format.channels == negotiated_channels_)
    return;
  std::string error;
  if (!analyzer_.reconfigure(format.rate, static_cast<int>(format.channels),
                             &error)) {
    if (debug_)
      std::fprintf(stderr, "lattice-wallpaperd: debug: Cava reconfigure failed: %s\n",
                   error.c_str());
    return;
  }
  negotiated_rate_ = format.rate;
  negotiated_channels_ = format.channels;
  if (debug_)
    std::fprintf(stderr, "lattice-wallpaperd: debug: PipeWire format changed: %u Hz, %u channel(s)\n",
                 negotiated_rate_, negotiated_channels_);
}

void PipeWireCapture::process() {
  pw_buffer* buffer = pw_stream_dequeue_buffer(stream_);
  if (buffer == nullptr) return;
  if (buffer->buffer == nullptr || buffer->buffer->n_datas == 0) {
    pw_stream_queue_buffer(stream_, buffer);
    return;
  }
  spa_data& data = buffer->buffer->datas[0];
  if (data.data == nullptr || data.chunk == nullptr) {
    pw_stream_queue_buffer(stream_, buffer);
    return;
  }
  const std::size_t stride = data.chunk->stride > 0
                                 ? static_cast<std::size_t>(data.chunk->stride)
                                 : sizeof(float) * channels;
  const std::size_t available = data.chunk->size / stride;
  const auto* source = static_cast<const std::byte*>(data.data) + data.chunk->offset;
  if (available == 0) {
    underrun_.store(true, std::memory_order_release);
    publish_snapshot(nullptr, 0, buffer->time);
    pw_stream_queue_buffer(stream_, buffer);
    return;
  }
  underrun_.store(false, std::memory_order_release);
  std::size_t offset = 0;
  while (offset < available) {
    const std::size_t count = std::min<std::size_t>(
        conversion_buffer_.size() / negotiated_channels_, available - offset);
    for (std::size_t frame = 0; frame < count; ++frame) {
      const auto* values = reinterpret_cast<const float*>(source +
          (offset + frame) * stride);
      conversion_buffer_[frame * negotiated_channels_] = values[0];
      if (negotiated_channels_ == 2)
        conversion_buffer_[frame * negotiated_channels_ + 1] = values[1];
    }
    analyzer_.process(std::span<const float>(conversion_buffer_.data(),
                                             count * negotiated_channels_));
    publish_snapshot(conversion_buffer_.data(), count, buffer->time);
    offset += count;
  }
  pw_stream_queue_buffer(stream_, buffer);
}

void PipeWireCapture::publish_snapshot(const float* samples, std::size_t frames,
                                       std::uint64_t timestamp_ns) {
  const unsigned int current = published_snapshot_.load(std::memory_order_acquire);
  unsigned int next = snapshot_count;
  for (unsigned int offset = 0; offset < snapshot_count; ++offset) {
    const unsigned int candidate = (next_snapshot_ + offset) % snapshot_count;
    if (candidate == current) continue;
    std::uint32_t expected = 0;
    if (snapshot_readers_[candidate].compare_exchange_strong(
            expected, snapshot_writer, std::memory_order_acquire,
            std::memory_order_relaxed)) {
      next = candidate;
      break;
    }
  }
  // Never wait in PipeWire's real-time callback. With three slots, a reader
  // holding an older snapshot still leaves a writable slot in normal use.
  if (next == snapshot_count) return;
  auto& snapshot = snapshots_[next];
  const std::size_t spectrum_size = analyzer_.bars() * analyzer_.channels();
  if (snapshot.spectrum.size() != spectrum_size)
    snapshot.spectrum.resize(spectrum_size);
  snapshot.spectrum_channels = analyzer_.channels();
  std::fill(snapshot.waveform.begin(), snapshot.waveform.end(), 0.0F);
  const std::size_t count = std::min(frames, waveform_samples);
  float peak = 0.0F;
  for (std::size_t frame = 0; frame < count; ++frame) {
    float value = 0.0F;
    for (unsigned int channel = 0; channel < negotiated_channels_; ++channel)
      value += samples[frame * negotiated_channels_ + channel];
    value /= static_cast<float>(negotiated_channels_);
    snapshot.waveform[frame] = value;
    peak = std::max(peak, std::abs(value));
  }
  analyzer_.copy_latest(snapshot.spectrum);
  snapshot.sequence = ++sequence_;
  snapshot.timestamp_ns = timestamp_ns;
  snapshot.silent = peak < 0.0001F;
  snapshot.underrun = underrun_.load(std::memory_order_acquire);
  snapshot_readers_[next].store(0, std::memory_order_release);
  published_snapshot_.store(next, std::memory_order_release);
  next_snapshot_ = (next + 1) % snapshot_count;
}

AudioSnapshot PipeWireCapture::latest_snapshot() const {
  for (;;) {
    const unsigned int current = published_snapshot_.load(std::memory_order_acquire);
    auto state = snapshot_readers_[current].load(std::memory_order_relaxed);
    if ((state & snapshot_writer) != 0 || state == snapshot_writer - 1) continue;
    if (!snapshot_readers_[current].compare_exchange_weak(
            state, state + 1, std::memory_order_acquire,
            std::memory_order_relaxed))
      continue;
    if (published_snapshot_.load(std::memory_order_acquire) != current) {
      snapshot_readers_[current].fetch_sub(1, std::memory_order_release);
      continue;
    }
    AudioSnapshot result = snapshots_[current];
    snapshot_readers_[current].fetch_sub(1, std::memory_order_release);
    return result;
  }
}

void PipeWireCapture::log_state(const char* message) const {
  if (debug_) std::fprintf(stderr, "lattice-wallpaperd: debug: %s\n", message);
}

}  // namespace lattice::audio
