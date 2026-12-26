#include "check.h"
#include "Countdown.h"

namespace {
constexpr uint32_t Day = 24 * 60 * 60 * 1000;
}

TEST(countdown_runs_out_once) {
  Countdown wait;
  CHECK(wait.left(0) == 0);
  wait.start(1000, 5000);
  CHECK(wait.left(1000) == 5000);
  CHECK(wait.left(5999) == 1);
  CHECK(wait.left(6000) == 0);
  wait.start(7000, 5000);
  wait.stop();
  CHECK(wait.left(7001) == 0);
}

TEST(countdown_stays_over_for_weeks) {
  // A signed comparison with the end time turns true again after 24.9 days.
  Countdown checked, unchecked, never;
  checked.start(1000, 15000);
  unchecked.start(1000, 15000);
  for (uint32_t day = 1; day <= 49; ++day) CHECK(checked.left(day * Day) == 0);
  CHECK(unchecked.left(26 * Day) == 0);
  CHECK(never.left(26 * Day) == 0);
  // Once it has been seen to end, even a full trip around the clock doesn't bring it back.
  CHECK(checked.left(2000) == 0);
}

TEST(countdown_survives_millis_wraparound) {
  Countdown wait;
  wait.start(0xFFFFF000, 0x2000);
  CHECK(wait.left(0xFFFFFFFF) == 0x1001);
  CHECK(wait.left(0xFFF) == 1);
  CHECK(wait.left(0x1000) == 0);
}
