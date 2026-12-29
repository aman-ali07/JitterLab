#pragma once

#include <cstdint>

#include "jitterlab/clock.hpp"

namespace jitterlab::test {

class FakeClock final : public Clock {
 public:
  explicit FakeClock(std::uint64_t start_ns = 0) : now_ns_(start_ns) {}

  std::uint64_t now_ns() const override { return now_ns_; }
  void set_ns(std::uint64_t value) { now_ns_ = value; }
  void advance_ns(std::uint64_t delta) { now_ns_ += delta; }

 private:
  std::uint64_t now_ns_;
};

}  // namespace jitterlab::test
