#pragma once

// What the chimes sound like and when they play. No hardware here, so scripts/test covers it.
#include <cstddef>
#include <cstdint>

enum class Chime { None, Found, Wake, WifiLost, WifiBack, Saved, Trouble };

constexpr uint32_t ChimeRate = 24000;
constexpr size_t MaxChimeSamples = ChimeRate * 11 / 10;

// Renders a chime as mono samples and returns how many were written, at most MaxChimeSamples.
size_t renderChime(Chime chime, int16_t* samples);

// Picks the chime for changes seen by the display loop.
class ChimeCues {
 public:
  struct View {
    uint32_t now = 0;
    bool asleep = false, touched = false;
    bool online = false;
    bool receiver = false;                   // A local receiver is listed.
    bool output = false, noOutputs = false;  // What Spotify last confirmed about its outputs.
  };
  // Call this for every pass of the loop. Returns None unless something just changed.
  Chime next(const View& view);

 private:
  // Short gaps are normal while receivers and Wi-Fi reconnect.
  static constexpr uint32_t AwayMs = 20000, OfflineMs = 8000;
  bool wasAsleep = false;
  // Nobody has touched the screen since it slept, so Wi-Fi trouble stays silent.
  bool resting = false;
  bool here = false, everHere = false, timingAway = false, sawNoOutputs = false;
  bool everOnline = false, timingOffline = false, lost = false;
  uint32_t awaySince = 0, offlineSince = 0;

  bool arrived(const View& view);
};
