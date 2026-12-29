#pragma once

#include <cstdint>

namespace jitterlab {

// Single monotonic clock domain for scheduling, deadlines, and latency (ARCHITECTURE.md §8).
class Clock {
 public:
  virtual ~Clock() = default;
  virtual std::uint64_t now_ns() const = 0;
};

class SystemClock final : public Clock {
 public:
  std::uint64_t now_ns() const override;
};

}  // namespace jitterlab
