#include "jitterlab/clock.hpp"

#include <time.h>

#include <limits>

namespace jitterlab {

std::uint64_t SystemClock::now_ns() const {
  timespec ts{};
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return 0;
  }
  return static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ULL +
         static_cast<std::uint64_t>(ts.tv_nsec);
}

}  // namespace jitterlab
