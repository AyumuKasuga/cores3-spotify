#include "check.h"
#include "PlaybackStandby.h"

TEST(standby_sleeps_after_30_seconds_without_outputs) {
  PlaybackStandby standby;
  CHECK(!standby.shouldSleep(1000, true, false));
  CHECK(!standby.shouldSleep(30999, true, false));
  CHECK(standby.shouldSleep(31000, true, false));
  // An output returning wakes the display.
  CHECK(!standby.shouldSleep(32000, false, false));
}

TEST(idle_standby_stays_asleep_until_reset) {
  PlaybackStandby standby;
  const uint32_t hour = PlaybackStandby::DefaultIdleTimeout;
  CHECK(!standby.shouldSleep(0, false, true));
  CHECK(!standby.shouldSleep(hour - 1, false, true));
  CHECK(standby.shouldSleep(hour, false, true));
  // Playback resuming doesn't wake an idle sleep; only a touch (reset) does.
  CHECK(standby.shouldSleep(hour + 5000, false, false));
  standby.reset();
  CHECK(!standby.shouldSleep(hour + 6000, false, false));
}

TEST(idle_timer_restarts_when_activity_returns) {
  PlaybackStandby standby;
  const uint32_t hour = PlaybackStandby::DefaultIdleTimeout;
  CHECK(!standby.shouldSleep(0, false, true));
  CHECK(!standby.shouldSleep(hour / 2, false, false));
  CHECK(!standby.shouldSleep(hour / 2 + 1, false, true));
  CHECK(!standby.shouldSleep(hour, false, true));
  CHECK(standby.shouldSleep(hour / 2 + 1 + hour, false, true));
}

TEST(standby_timers_survive_millis_wraparound) {
  PlaybackStandby standby;
  const uint32_t start = 0xFFFFF000;
  CHECK(!standby.shouldSleep(start, true, false));
  CHECK(standby.shouldSleep(start + 30000, true, false));
}

TEST(idle_standby_can_be_turned_off_or_shortened) {
  PlaybackStandby never;
  never.setIdleTimeout(0);
  CHECK(!never.shouldSleep(0, false, true));
  CHECK(!never.shouldSleep(PlaybackStandby::DefaultIdleTimeout * 3, false, true));
  // The no-output standby still works.
  CHECK(!never.shouldSleep(PlaybackStandby::DefaultIdleTimeout * 3 + 1, true, false));
  CHECK(never.shouldSleep(PlaybackStandby::DefaultIdleTimeout * 3 + 30001, true, false));
  PlaybackStandby quarter;
  quarter.setIdleTimeout(15 * 60 * 1000);
  CHECK(!quarter.shouldSleep(0, false, true));
  CHECK(quarter.shouldSleep(15 * 60 * 1000, false, true));
}
