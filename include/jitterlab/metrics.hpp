#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace jitterlab {

// Nearest-rank percentile: sort ascending, index = ceil(p/100 * n) - 1 clamped to [0, n-1].
// Expects sorted_samples in ascending order. Returns nullopt for empty input.
std::optional<std::uint64_t> nearest_rank_percentile(
    const std::vector<std::uint64_t>& sorted_samples, std::uint32_t percentile);

struct LatencySummary {
  std::uint64_t samples = 0;
  std::optional<double> mean_ns;
  std::optional<std::uint64_t> p50_ns;
  std::optional<std::uint64_t> p95_ns;
  std::optional<std::uint64_t> p99_ns;
  std::optional<std::uint64_t> max_ns;
};

// Sorts its input in place (moved by value) and computes all latency statistics.
LatencySummary summarize_latency(std::vector<std::uint64_t> samples);

// RFC 3550-style smoothed transit jitter over integer nanoseconds, using exact 1/16
// fixed-point state S = 16*J (no truncating signed division):
//   S_1 = 0
//   dec_i = (S_{i-1} + 8) >> 4
//   S_i = S_{i-1} + |D_i| - dec_i
//   J_i = (S_i + 8) >> 4   (rounded to nearest nanosecond, clamped to uint64 max)
// value() is nullopt until at least one transition (two observations) has been observed.
class JitterEstimator {
 public:
  void observe(std::uint64_t transit_ns);
  std::uint64_t samples() const;
  std::optional<std::uint64_t> value() const;
  void reset();

 private:
  bool has_last_ = false;
  std::uint64_t last_transit_ns_ = 0;
  __extension__ typedef unsigned __int128 u128;
  u128 scaled_jitter_ = 0;  // S = 16 * J
  std::uint64_t samples_ = 0;
};

std::optional<double> safe_ratio(std::uint64_t numerator, std::uint64_t denominator);

struct ThroughputSummary {
  std::uint32_t window_s = 0;
  double sent_payload_bytes_per_s = 0.0;
  double delivered_payload_bytes_per_s = 0.0;
  double sent_packets_per_s = 0.0;
  double delivered_packets_per_s = 0.0;
};

ThroughputSummary compute_throughput(std::uint64_t sent_ok, std::uint64_t delivered,
                                     std::uint32_t payload_bytes, std::uint32_t window_s);

// Time-weighted mean occupancy over [first admission, completion of drain], in packets.
// Returns nullopt when the active interval length is zero.
std::optional<double> mean_occupancy(std::uint64_t occupancy_integral_packet_ns,
                                     std::uint64_t active_duration_ns);

// Formats the exact nonnegative rational numerator/denominator with exactly 6 decimal
// places, rounding half away from zero. Throws std::invalid_argument when denominator == 0.
std::string format_rational_fixed_6(std::uint64_t numerator, std::uint64_t denominator);

// Rounds the exact nonnegative rational to 6 decimal places (half away from zero) and returns
// the double nearest that 6-decimal result. Throws when denominator == 0.
double round_rational_to_6_decimals(std::uint64_t numerator, std::uint64_t denominator);

double round_to_6_decimals(double value);

// Formats a finite value with exactly 6 decimal places by treating the double's exact binary
// rational value with deterministic round-half-away-from-zero at the 6th decimal. Negative
// zero is normalized; non-finite values defensively return "0.000000" (callers reject them
// earlier).
std::string format_fixed_6(double value);

struct AccountingInputs {
  std::uint64_t offered = 0;
  std::uint64_t planned_loss_drops = 0;
  std::uint64_t planned_burst_drops = 0;
  std::uint64_t send_attempts = 0;
  std::uint64_t sent_ok = 0;
  std::uint64_t send_errors = 0;

  std::uint64_t datagrams_total = 0;
  std::uint64_t invalid_short = 0;
  std::uint64_t invalid_magic = 0;
  std::uint64_t invalid_version = 0;
  std::uint64_t invalid_flags = 0;
  std::uint64_t invalid_oversized = 0;
  std::uint64_t invalid_payload_size = 0;
  std::uint64_t foreign_session = 0;
  std::uint64_t valid_datagrams = 0;
  std::uint64_t unique_arrivals = 0;
  std::uint64_t duplicates = 0;
  std::uint64_t stale_outside_window = 0;
  std::uint64_t admission_drops = 0;
  std::uint64_t clock_violations = 0;

  std::uint64_t delivered = 0;
  std::uint64_t lost = 0;
  std::uint64_t expired_missing = 0;
  std::uint64_t late_dropped = 0;
  std::uint64_t buffer_overflow_dropped = 0;

  bool buffer_enabled = false;
  bool complete = true;

  // Buffered-topology block values (ignored when buffer_enabled is false).
  std::uint64_t buffer_admitted = 0;
  std::uint64_t buffer_delivered = 0;
  std::uint64_t buffer_late_dropped = 0;
  std::uint64_t buffer_block_overflow_dropped = 0;
  std::uint64_t buffer_expired_missing = 0;
  std::uint64_t buffer_occupancy_end_packets = 0;
};

// Returns human-readable descriptions of failed identities; empty means all checks passed.
std::vector<std::string> check_accounting(const AccountingInputs& inputs);

}  // namespace jitterlab
