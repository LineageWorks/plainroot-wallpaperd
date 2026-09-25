#pragma once

#include <cstdint>

namespace lattice::audio {
struct AudioSnapshot;
}

namespace lattice::scene {

struct SceneFrame {
  double audio_level = 0.0;
};

class AudioReactiveScene final {
 public:
  SceneFrame update(const audio::AudioSnapshot& snapshot);
  void reset();

 private:
  double smoothed_level_ = 0.0;
  std::uint64_t last_timestamp_ns_ = 0;
};

}  // namespace lattice::scene
