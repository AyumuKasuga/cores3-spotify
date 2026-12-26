#pragma once

// Notices background tasks that stopped looping, for example inside a network call that never returns.
#include <Arduino.h>
#include <atomic>

enum class Worker { Network, Discovery, Spotify, Count };

// Far longer than any wait these tasks have on purpose. The longest is a Wi-Fi scan that gets no answer
// (60 seconds) followed by a join (15 seconds).
constexpr int32_t StalledMs = 180000;

inline std::atomic<uint32_t> pulses[size_t(Worker::Count)];
// Each task calls this for every pass of its loop.
inline void pulse(Worker worker) { pulses[size_t(worker)].store(millis() | 1); }
inline bool workerStalled() {
  const uint32_t now = millis();
  for (const auto& last : pulses) {
    const uint32_t at = last.load();
    if (at && int32_t(now - at) > StalledMs) return true;
  }
  return false;
}
