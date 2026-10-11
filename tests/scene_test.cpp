#include "../src/scene/audio_reactive_scene.hpp"

#include <cassert>
#include <cmath>

namespace {

void test_attack_and_release_are_smoothed() {
  plainroot::scene::AudioReactiveScene effect;
  plainroot::scene::SceneInput input;
  input.timestamp_ns = 1'000'000'000;
  input.audio_level = 1.0;

  const auto attack = effect.update(input);
  assert(attack.audio_level > 0.0 && attack.audio_level < 1.0);

  input.timestamp_ns += 100'000'000;
  const auto sustained = effect.update(input);
  assert(sustained.audio_level > attack.audio_level);

  input.audio_level = 0.0;
  input.timestamp_ns += 100'000'000;
  const auto release = effect.update(input);
  assert(release.audio_level >= 0.0);
  assert(release.audio_level < sustained.audio_level);
}

void test_silence_forces_release() {
  plainroot::scene::AudioReactiveScene effect;
  plainroot::scene::SceneInput input;
  input.timestamp_ns = 1'000'000'000;
  input.audio_level = 1.0;
  effect.update(input);

  input.timestamp_ns += 100'000'000;
  input.silent = true;
  const auto frame = effect.update(input);
  assert(frame.audio_level < 1.0);
  assert(std::isfinite(frame.audio_level));
}

}  // namespace

int main() {
  test_attack_and_release_are_smoothed();
  test_silence_forces_release();
  return 0;
}
