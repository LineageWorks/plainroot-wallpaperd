#pragma once

#include <cstdint>

namespace plainroot::scene {

struct SceneInput {
  double audio_level = 0.0;
  std::uint64_t timestamp_ns = 0;
  bool silent = false;
  bool underrun = false;
};

struct SceneFrame {
  double audio_level = 0.0;
};

class SceneEffect {
 public:
  virtual ~SceneEffect() = default;
  virtual SceneFrame update(const SceneInput& input) = 0;
};

}  // namespace plainroot::scene
