#pragma once

#include "scene.hpp"

namespace plainroot::scene {

class AudioReactiveScene final : public SceneEffect {
 public:
  SceneFrame update(const SceneInput& input) override;
  void reset();

 private:
  double smoothed_level_ = 0.0;
  std::uint64_t last_timestamp_ns_ = 0;
};

}  // namespace plainroot::scene
