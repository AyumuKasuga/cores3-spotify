#include "ChimeTones.h"

#include <algorithm>
#include <cmath>
#include <new>

namespace {
struct Note {
  uint16_t start;   // Milliseconds.
  float frequency;  // Hz.
  float level;
  uint16_t decay;  // Milliseconds to fall to about a third.
};
struct Tune {
  const Note* notes;
  size_t count;
  uint16_t length;  // Milliseconds.
  float peak;       // Of full scale, before the volume setting.
};

constexpr float C5 = 523.25f, D5 = 587.33f, G5 = 783.99f, A5 = 880.0f, C6 = 1046.5f, D6 = 1174.66f,
                E6 = 1318.51f, G6 = 1567.98f, C7 = 2093.0f;

// All notes belong to C major pentatonic, so the chimes sound like one family.
constexpr Note Found[] = {{0, G5, 0.7f, 200}, {120, C6, 0.8f, 220}, {240, E6, 1.0f, 300}};  // An opening arpeggio.
constexpr Note Wake[] = {{0, A5, 0.6f, 160}, {55, E6, 1.0f, 230}};                          // A quick bright blink.
constexpr Note WifiLost[] = {{0, E6, 0.8f, 170}, {190, C6, 0.8f, 190}, {380, G5, 0.9f, 260}};  // Walks down.
constexpr Note WifiBack[] = {{0, G5, 0.8f, 150}, {150, D6, 1.0f, 260}, {150, G6, 0.35f, 200}};  // Lands on a chord.
constexpr Note Saved[] = {{0, E6, 0.7f, 90}, {65, G6, 0.8f, 110}, {130, C7, 0.9f, 190}};    // A tiny sparkle.
constexpr Note Trouble[] = {{0, D5, 1.0f, 80}, {150, C5, 0.9f, 140}};                       // A soft "uh-oh".

template <size_t N>
constexpr Tune tune(const Note (&notes)[N], uint16_t length, float peak) { return {notes, N, length, peak}; }

Tune tuneFor(Chime chime) {
  switch (chime) {
    case Chime::Found: return tune(Found, 1050, 0.9f);
    case Chime::Wake: return tune(Wake, 750, 0.7f);
    case Chime::WifiLost: return tune(WifiLost, 1050, 0.8f);
    case Chime::WifiBack: return tune(WifiBack, 850, 0.8f);
    case Chime::Saved: return tune(Saved, 650, 0.55f);
    case Chime::Trouble: return tune(Trouble, 550, 0.8f);
    case Chime::None: break;
  }
  return {nullptr, 0, 0, 0};
}

// Adds a decaying sine using a two-term recurrence, which avoids calling sin() for every sample.
void addPartial(float* mix, size_t count, float frequency, float level, float decayMs) {
  const float step = 2 * float(M_PI) * frequency / ChimeRate;
  const float turn = 2 * cosf(step);
  const float fade = expf(-1000.0f / (decayMs * ChimeRate));
  constexpr size_t Attack = ChimeRate * 6 / 1000;
  float previous = -sinf(step), current = 0, volume = level;
  for (size_t i = 0; i < count; ++i) {
    // A rounded attack keeps notes from clicking.
    const float ramp = i < Attack ? float(i) / Attack : 1;
    mix[i] += current * volume * ramp * ramp * (3 - 2 * ramp);
    const float next = turn * current - previous;
    previous = current;
    current = next;
    volume *= fade;
  }
}
}  // namespace

size_t renderChime(Chime chime, int16_t* samples) {
  const Tune tune = tuneFor(chime);
  const size_t count = std::min<size_t>(MaxChimeSamples, size_t(tune.length) * ChimeRate / 1000);
  float* mix = count ? new (std::nothrow) float[count]() : nullptr;
  if (!mix) return 0;
  for (size_t i = 0; i < tune.count; ++i) {
    const Note& note = tune.notes[i];
    const size_t start = size_t(note.start) * ChimeRate / 1000;
    // Like a kalimba: a warm fundamental and faint overtones that die away first.
    addPartial(mix + start, count - start, note.frequency, note.level, note.decay);
    addPartial(mix + start, count - start, note.frequency * 2, note.level * 0.16f, note.decay * 0.5f);
    addPartial(mix + start, count - start, note.frequency * 3.01f, note.level * 0.07f, note.decay * 0.25f);
  }
  float highest = 0;
  for (size_t i = 0; i < count; ++i) highest = std::max(highest, fabsf(mix[i]));
  const float scale = highest > 0 ? tune.peak * 32767 / highest : 0;
  constexpr size_t Release = ChimeRate * 60 / 1000;
  for (size_t i = 0; i < count; ++i) {
    const float release = count - 1 - i < Release ? float(count - 1 - i) / Release : 1;
    samples[i] = int16_t(lroundf(mix[i] * scale * release));
  }
  delete[] mix;
  return count;
}

bool ChimeCues::arrived(const View& view) {
  if (!view.online) {
    // Receivers disappear with Wi-Fi, so that time doesn't count as being away.
    timingAway = here = false;
    return false;
  }
  if (view.receiver || view.output) {
    // Spotify's list can be unknown for a while after an error. Only a confirmed empty list counts.
    const bool fresh = !here && (!everHere || (timingAway && view.now - awaySince >= AwayMs &&
                                               (view.receiver || sawNoOutputs)));
    here = everHere = true;
    timingAway = false;
    return fresh;
  }
  if (!timingAway) {
    timingAway = true;
    sawNoOutputs = false;
    awaySince = view.now;
  }
  here = false;
  sawNoOutputs |= view.noOutputs;
  return false;
}

Chime ChimeCues::next(const View& view) {
  const bool woke = wasAsleep && !view.asleep;
  wasAsleep = view.asleep;
  if (view.asleep) resting = true;
  else if (view.touched) resting = false;

  const bool found = arrived(view);
  Chime wifi = Chime::None;
  if (view.online) {
    everOnline = true;
    timingOffline = false;
    if (lost) wifi = Chime::WifiBack;
    lost = false;
  } else if (everOnline && !lost) {
    if (!timingOffline) {
      timingOffline = true;
      offlineSince = view.now;
    }
    // While resting, the chime waits: touching the screen later still reports an ongoing outage.
    if (view.now - offlineSince >= OfflineMs && !resting) {
      lost = true;
      wifi = Chime::WifiLost;
    }
  }

  if (view.asleep) return Chime::None;
  if (found) {
    resting = false;
    return Chime::Found;
  }
  if (resting) return Chime::None;
  if (wifi != Chime::None) return wifi;
  return woke && view.touched ? Chime::Wake : Chime::None;
}
