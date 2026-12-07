#pragma once

#include <cstdint>

class PlaybackStandby {
 public:
  static constexpr uint32_t DefaultIdleTimeout = 60 * 60 * 1000;

  // 0 turns idle standby off.
  void setIdleTimeout(uint32_t timeout) { idleTimeout = timeout; }

  void reset() {
    empty.waiting = idle.waiting = idleAsleep = false;
  }

  bool shouldSleep(uint32_t now, bool confirmedEmpty, bool confirmedIdle) {
    if (idleAsleep) return true;
    idleAsleep = idle.elapsed(now, confirmedIdle && idleTimeout, idleTimeout);
    return empty.elapsed(now, confirmedEmpty, 30000) || idleAsleep;
  }

 private:
  struct Timer {
    uint32_t since = 0;
    bool waiting = false;

    bool elapsed(uint32_t now, bool condition, uint32_t timeout) {
      if (!condition) {
        waiting = false;
        return false;
      }
      if (!waiting) {
        since = now;
        waiting = true;
      }
      return now - since >= timeout;
    }
  };

  Timer empty, idle;
  bool idleAsleep = false;
  uint32_t idleTimeout = DefaultIdleTimeout;
};
