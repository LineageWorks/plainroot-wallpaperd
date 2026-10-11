#include "audio_reactive_scene.hpp"

#include <algorithm>
#include <cmath>

namespace plainroot::scene {

SceneFrame AudioReactiveScene::update(const SceneInput& input) {
  double target = std::clamp(input.audio_level, 0.0, 1.0);
  if (input.silent || input.underrun) target = 0.0;

  double delta_seconds = 1.0 / 60.0;
  if (last_timestamp_ns_ != 0 && input.timestamp_ns > last_timestamp_ns_)
    delta_seconds = std::clamp(
        static_cast<double>(input.timestamp_ns - last_timestamp_ns_) / 1'000'000'000.0,
        0.001, 0.25);
  last_timestamp_ns_ = input.timestamp_ns;

  const double response_seconds = target >= smoothed_level_ ? 0.08 : 0.24;
  const double blend = 1.0 - std::exp(-delta_seconds / response_seconds);
  smoothed_level_ += (target - smoothed_level_) * blend;
  return SceneFrame{std::clamp(smoothed_level_, 0.0, 1.0)};
}

void AudioReactiveScene::reset() {
  smoothed_level_ = 0.0;
  last_timestamp_ns_ = 0;
}

}  // namespace plainroot::scene
