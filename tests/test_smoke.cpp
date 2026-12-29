#include <gtest/gtest.h>

#include "jitterlab/clock.hpp"

TEST(Smoke, SystemClockAdvances) {
  jitterlab::SystemClock clock;
  const auto first = clock.now_ns();
  const auto second = clock.now_ns();
  EXPECT_GT(first, 0u);
  EXPECT_GE(second, first);
}
