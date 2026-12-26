#pragma once

#include <cstdint>

// A wait measured with millis(), which wraps around after 49.7 days. Comparing a stored end time with
// `int32_t(until - now) > 0` breaks sooner: once 24.9 days have passed, the end seems to lie ahead again.
class Countdown {
 public:
  void start(uint32_t now, uint32_t duration) {
    began = now;
    length = duration;
    over = false;
  }
  void stop() { length = 0; }
  // Milliseconds left, or 0 once it is over. Stays 0 until the next start.
  uint32_t left(uint32_t now) const {
    if (over || now - began >= length) {
      over = true;
      return 0;
    }
    return length - (now - began);
  }
  // Whether there was anything to wait for. Stays true after the wait is over, until stop().
  bool started() const { return length != 0; }

 private:
  uint32_t began = 0, length = 0;
  mutable bool over = false;
};
