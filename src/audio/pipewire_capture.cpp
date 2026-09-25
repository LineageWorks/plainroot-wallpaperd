#include "pipewire_capture.hpp"

#include <pipewire/context.h>
#include <pipewire/core.h>
#include <pipewire/pipewire.h>
#include <pipewire/stream.h>
#include <pipewire/thread-loop.h>
#include <spa/param/audio/raw-utils.h>
#include <spa/param/audio/raw.h>
#include <spa/param/param.h>

#include <algorithm>
#include <cerrno>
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
  std::string analyzer_error;
  if (!analyzer_.initialize(&analyzer_error)) {
    if (error != nullptr) *error = analyzer_error;
    return false;
  }
  pw_init(nullptr, nullptr);
  loop_ = pw_thread_loop_new("lattice-audio", nullptr);
  if (loop_ == nullptr) {
    if (error != nullptr) *error = "unable to create PipeWire thread loop";
    pw_deinit();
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
  if (!connect_stream(error)) {
    stop();
    return false;
  }
  initialized_ = true;
  log_state("PipeWire capture started");
  return true;
}

bool PipeWireCapture::connect_stream(std::string* error) {
  pw_thread_loop_lock(loop_);
  pw_properties* properties = pw_properties_new(
      PW_KEY_MEDIA_TYPE, "Audio",
      PW_KEY_MEDIA_CATEGORY, "Capture",
      PW_KEY_MEDIA_ROLE, "DSP",
      PW_KEY_NODE_NAME, "lattice-wallpaperd-audio",
      nullptr);
  stream_ = pw_stream_new(core_, "lattice-wallpaperd audio capture", properties);
  if (stream_ == nullptr) {
    pw_thread_loop_unlock(loop_);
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
  pw_thread_loop_unlock(loop_);
  if (result < 0) {
    if (error != nullptr)
      *error = "unable to connect PipeWire capture stream: " +
               std::string(std::strerror(-result));
    return false;
  }
  return true;
}

void PipeWireCapture::stop() {
  streaming_.store(false, std::memory_order_release);
  if (loop_ != nullptr && core_ != nullptr) {
    pw_thread_loop_lock(loop_);
    if (stream_ != nullptr) {
      pw_stream_disconnect(stream_);
      pw_stream_destroy(stream_);
      stream_ = nullptr;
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
  pw_deinit();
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
  if (capture->debug_) {
    std::fprintf(stderr, "lattice-wallpaperd: debug: PipeWire capture state: %s",
                 pw_stream_state_as_string(state));
    if (error != nullptr) std::fprintf(stderr, " (%s)", error);
    std::fputc('\n', stderr);
  }
}

void PipeWireCapture::on_stream_param_changed(void* data, std::uint32_t id,
                                              const struct spa_pod* param) {
  (void)data;
  (void)id;
  (void)param;
}

void PipeWireCapture::on_stream_process(void* data) {
  static_cast<PipeWireCapture*>(data)->process();
}

void PipeWireCapture::on_stream_drained(void* data) {
  (void)data;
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
  std::size_t offset = 0;
  while (offset < available) {
    const std::size_t count = std::min<std::size_t>(
        conversion_buffer_.size() / channels, available - offset);
    for (std::size_t frame = 0; frame < count; ++frame) {
      const auto* values = reinterpret_cast<const float*>(source +
          (offset + frame) * stride);
      conversion_buffer_[frame * channels] = values[0];
      conversion_buffer_[frame * channels + 1] = values[1];
    }
    analyzer_.process(std::span<const float>(conversion_buffer_.data(),
                                             count * channels));
    offset += count;
  }
  pw_stream_queue_buffer(stream_, buffer);
}

void PipeWireCapture::log_state(const char* message) const {
  if (debug_) std::fprintf(stderr, "lattice-wallpaperd: debug: %s\n", message);
}

}  // namespace lattice::audio
