#include "audio_reactive_scene.hpp"

#include "../audio/pipewire_capture.hpp"

#include <algorithm>
#include <cmath>

namespace lattice::scene {

SceneFrame AudioReactiveScene::update(const audio::AudioSnapshot& snapshot) {
  double target = 0.0;
  for (const double value : snapshot.spectrum)
    target = std::max(target, value);
  target = std::clamp(target, 0.0, 1.0);
  if (snapshot.silent || snapshot.underrun) target = 0.0;

  double delta_seconds = 1.0 / 60.0;
  if (last_timestamp_ns_ != 0 && snapshot.timestamp_ns > last_timestamp_ns_)
    delta_seconds = std::clamp(
        static_cast<double>(snapshot.timestamp_ns - last_timestamp_ns_) / 1'000'000'000.0,
        0.001, 0.25);
  last_timestamp_ns_ = snapshot.timestamp_ns;

  const double response_seconds = target >= smoothed_level_ ? 0.08 : 0.24;
  const double blend = 1.0 - std::exp(-delta_seconds / response_seconds);
  smoothed_level_ += (target - smoothed_level_) * blend;
  return SceneFrame{std::clamp(smoothed_level_, 0.0, 1.0)};
}

void AudioReactiveScene::reset() {
  smoothed_level_ = 0.0;
  last_timestamp_ns_ = 0;
}

}  // namespace lattice::scene
