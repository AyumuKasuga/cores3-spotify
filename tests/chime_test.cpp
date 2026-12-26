#include "check.h"
#include "ChimeTones.h"

#include <vector>

namespace {
constexpr Chime All[] = {Chime::Found, Chime::Wake, Chime::WifiLost, Chime::WifiBack, Chime::Saved, Chime::Trouble};

struct Scene {
  ChimeCues cues;
  ChimeCues::View view;
  // Advances the clock and returns the chimes heard on the way, checking 4 times a second.
  std::vector<Chime> wait(uint32_t ms) {
    std::vector<Chime> heard;
    for (uint32_t passed = 0; passed < ms; passed += 250) {
      view.now += 250;
      const Chime chime = cues.next(view);
      if (chime != Chime::None) heard.push_back(chime);
      view.touched = false;
    }
    return heard;
  }
};
using Heard = std::vector<Chime>;
}  // namespace

TEST(chimes_are_short_distinct_and_start_and_end_silently) {
  std::vector<std::vector<int16_t>> rendered;
  for (const Chime chime : All) {
    std::vector<int16_t> samples(MaxChimeSamples);
    samples.resize(renderChime(chime, samples.data()));
    CHECK(samples.size() > ChimeRate / 3 && samples.size() <= MaxChimeSamples);
    CHECK(samples.front() == 0 && samples.back() == 0);
    int peak = 0, jump = 0;
    for (size_t i = 1; i < samples.size(); ++i) {
      peak = std::max(peak, abs(samples[i]));
      jump = std::max(jump, abs(samples[i] - samples[i - 1]));
    }
    CHECK(peak > 16000 && peak < 30000);
    CHECK(jump < 16000);
    for (const auto& other : rendered) CHECK(other != samples);
    rendered.push_back(samples);
  }
  int16_t none = 0;
  CHECK(renderChime(Chime::None, &none) == 0);
}

TEST(first_receiver_chimes_once_after_startup) {
  Scene scene;
  CHECK(scene.wait(15000).empty());
  scene.view.online = true;
  CHECK(scene.wait(3000).empty());
  scene.view.receiver = true;
  CHECK(scene.wait(60000) == Heard{Chime::Found});
}

TEST(receivers_chime_again_only_after_a_real_absence) {
  Scene scene;
  scene.view.online = scene.view.receiver = true;
  scene.wait(1000);
  scene.view.receiver = false;
  scene.wait(5000);
  scene.view.receiver = true;
  CHECK(scene.wait(5000).empty());
  scene.view.receiver = false;
  scene.wait(30000);
  scene.view.receiver = true;
  CHECK(scene.wait(5000) == Heard{Chime::Found});
}

TEST(spotify_outputs_need_a_confirmed_empty_list) {
  Scene scene;
  scene.view.online = scene.view.output = true;
  scene.wait(1000);
  scene.view.output = false;
  scene.wait(60000);
  scene.view.output = true;
  CHECK(scene.wait(1000).empty());
  scene.view.output = false;
  scene.view.noOutputs = true;
  scene.wait(30000);
  scene.view.asleep = true;
  scene.wait(60000);
  // The output wakes the screen by itself, which plays the arrival chime and no wake chime.
  scene.view.asleep = scene.view.noOutputs = false;
  scene.view.output = true;
  CHECK(scene.wait(5000) == Heard{Chime::Found});
}

TEST(touching_a_sleeping_screen_chimes) {
  Scene scene;
  scene.view.online = scene.view.receiver = true;
  scene.wait(1000);
  scene.view.asleep = true;
  CHECK(scene.wait(5000).empty());
  scene.view.asleep = false;
  scene.view.touched = true;
  CHECK(scene.wait(5000) == Heard{Chime::Wake});
  scene.view.touched = true;
  CHECK(scene.wait(5000).empty());
}

TEST(wifi_chimes_skip_short_drops_and_pair_up) {
  Scene scene;
  scene.view.online = scene.view.receiver = true;
  scene.wait(1000);
  scene.view.online = scene.view.receiver = false;
  CHECK(scene.wait(5000).empty());
  scene.view.online = true;
  CHECK(scene.wait(1000).empty());
  scene.view.online = false;
  CHECK(scene.wait(60000) == Heard{Chime::WifiLost});
  scene.view.online = true;
  CHECK(scene.wait(5000) == Heard{Chime::WifiBack});
  // Receivers coming back with Wi-Fi don't add a second chime.
  scene.view.receiver = true;
  CHECK(scene.wait(5000).empty());
}

TEST(wifi_stays_silent_after_sleep_until_a_touch) {
  Scene scene;
  scene.view.online = scene.view.receiver = true;
  scene.wait(1000);
  scene.view.asleep = true;
  scene.wait(1000);
  scene.view.online = scene.view.receiver = false;
  scene.wait(60000);
  // Losing Wi-Fi can end the no-output standby, which wakes the screen without a touch.
  scene.view.asleep = false;
  CHECK(scene.wait(60000).empty());
  scene.view.online = true;
  CHECK(scene.wait(5000).empty());
}
