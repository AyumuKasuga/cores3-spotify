#pragma once

#include <cstdint>

class PlaybackStandby {
 public:
  void reset() { waiting = false; }

  bool shouldSleep(uint32_t now, bool confirmedEmpty) {
    if (!confirmedEmpty) {
      reset();
      return false;
    }
    if (!waiting) {
      emptySince = now;
      waiting = true;
    }
    return now - emptySince >= 30000;
  }

 private:
  uint32_t emptySince = 0;
  bool waiting = false;
};
