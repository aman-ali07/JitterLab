#include "jitterlab/metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <stdexcept>

namespace jitterlab {
namespace {

__extension__ typedef unsigned __int128 u128;

bool sum_equals(std::uint64_t lhs, std::initializer_list<std::uint64_t> terms) {
  u128 sum = 0;
  for (const std::uint64_t term : terms) {
    sum += static_cast<u128>(term);
  }
  return static_cast<u128>(lhs) == sum;
}

struct RoundedDecimal6 {
  long double integer_part = 0.0L;
  std::uint32_t fraction = 0;  // 0..999999
};

// Rounds a finite, non-negative double magnitude to the 6th decimal, half away
// from zero. A decimal tie such as 5e-7 can map to a double slightly below the
// half boundary; snap values within the input double's rounding error of a half
// boundary so those decimal literals still round up.
RoundedDecimal6 round_magnitude_to_6(double magnitude_value) {
  RoundedDecimal6 result;
  if (magnitude_value == 0.0) {
    return result;
  }
  const long double magnitude = static_cast<long double>(magnitude_value);
  const long double integer_floor = std::floor(magnitude);
  const long double remainder = magnitude - integer_floor;
  const long double scaled_fraction = remainder * 1'000'000.0L;
  const long double scaled_floor = std::floor(scaled_fraction);
  const long double fraction = scaled_fraction - scaled_floor;

  bool round_up = false;
  if (fraction > 0.5L) {
    round_up = true;
  } else if (fraction < 0.5L) {
    // One ulp of the input double, expressed in units of 1e-6.
    const double next = std::nextafter(
        magnitude_value, std::numeric_limits<double>::infinity());
    const long double ulp_scaled =
        static_cast<long double>(next - magnitude_value) * 1'000'000.0L;
    // When a double cannot resolve the 6th decimal (ulp >= 1 unit), snapping
    // would be ambiguous; fall back to exact binary rounding.
    if (std::isfinite(ulp_scaled) && ulp_scaled < 1.0L) {
      const long double tolerance =
          0.5L * ulp_scaled +
          8.0L * std::numeric_limits<long double>::epsilon() * scaled_fraction;
      if (0.5L - fraction <= tolerance) {
        round_up = true;
      }
    }
  } else {
    round_up = true;  // Exact half rounds away from zero.
  }

  long double rounded_fraction = scaled_floor + (round_up ? 1.0L : 0.0L);
  long double integer_part = integer_floor;
  if (rounded_fraction >= 1'000'000.0L) {
    rounded_fraction -= 1'000'000.0L;
    integer_part += 1.0L;
  }
  result.integer_part = integer_part;
  result.fraction = static_cast<std::uint32_t>(rounded_fraction);
  return result;
}

}  // namespace

std::optional<std::uint64_t> nearest_rank_percentile(
    const std::vector<std::uint64_t>& sorted_samples, std::uint32_t percentile) {
  if (sorted_samples.empty()) {
    return std::nullopt;
  }
  const u128 n = static_cast<u128>(sorted_samples.size());
  const u128 p = static_cast<u128>(percentile);
  // ceil(p * n / 100) with exact integer arithmetic; no interpolation.
  const u128 rank = (p * n + 99) / 100;
  u128 index = rank == 0 ? 0 : rank - 1;
  if (index >= n) {
    index = n - 1;
  }
  return sorted_samples[static_cast<std::size_t>(index)];
}

LatencySummary summarize_latency(std::vector<std::uint64_t> samples) {
  std::sort(samples.begin(), samples.end());
  LatencySummary summary;
  summary.samples = static_cast<std::uint64_t>(samples.size());
  if (samples.empty()) {
    return summary;
  }
  long double sum = 0.0L;
  for (const std::uint64_t sample : samples) {
    sum += static_cast<long double>(sample);
  }
  summary.mean_ns =
      static_cast<double>(sum / static_cast<long double>(samples.size()));
  summary.p50_ns = nearest_rank_percentile(samples, 50);
  summary.p95_ns = nearest_rank_percentile(samples, 95);
  summary.p99_ns = nearest_rank_percentile(samples, 99);
  summary.max_ns = samples.back();
  return summary;
}

void JitterEstimator::observe(std::uint64_t transit_ns) {
  if (!has_last_) {
    has_last_ = true;
    last_transit_ns_ = transit_ns;
    return;
  }
  const u128 abs_delta =
      transit_ns >= last_transit_ns_
          ? static_cast<u128>(transit_ns - last_transit_ns_)
          : static_cast<u128>(last_transit_ns_ - transit_ns);
  last_transit_ns_ = transit_ns;
  // Exact 1/16 fixed-point recurrence. dec = (S + 8) >> 4 is the rounded current J
  // (dec <= S for all S >= 0: dec = 0 at S = 0 and (S+8)/16 <= S for S >= 1), so
  // S + A - dec never underflows.
  const u128 dec = (scaled_jitter_ + 8) >> 4;
  scaled_jitter_ = scaled_jitter_ + abs_delta - dec;
  ++samples_;
}

std::uint64_t JitterEstimator::samples() const { return samples_; }

std::optional<std::uint64_t> JitterEstimator::value() const {
  if (samples_ == 0) {
    return std::nullopt;
  }
  const u128 rounded = (scaled_jitter_ + 8) >> 4;
  const u128 max = static_cast<u128>(std::numeric_limits<std::uint64_t>::max());
  return rounded > max ? std::numeric_limits<std::uint64_t>::max()
                       : static_cast<std::uint64_t>(rounded);
}

void JitterEstimator::reset() {
  has_last_ = false;
  last_transit_ns_ = 0;
  scaled_jitter_ = 0;
  samples_ = 0;
}

std::optional<double> safe_ratio(std::uint64_t numerator,
                                 std::uint64_t denominator) {
  if (denominator == 0) {
    return std::nullopt;
  }
  return static_cast<double>(numerator) / static_cast<double>(denominator);
}

// window_s is validated at config time to be >= 1; a zero window is a caller
// error rather than a silently zeroed rate.
ThroughputSummary compute_throughput(std::uint64_t sent_ok,
                                     std::uint64_t delivered,
                                     std::uint32_t payload_bytes,
                                     std::uint32_t window_s) {
  if (window_s == 0) {
    throw std::invalid_argument("compute_throughput: window_s must be > 0");
  }
  const double window = static_cast<double>(window_s);
  const double payload = static_cast<double>(payload_bytes);
  ThroughputSummary summary;
  summary.window_s = window_s;
  summary.sent_payload_bytes_per_s =
      static_cast<double>(sent_ok) * payload / window;
  summary.delivered_payload_bytes_per_s =
      static_cast<double>(delivered) * payload / window;
  summary.sent_packets_per_s = static_cast<double>(sent_ok) / window;
  summary.delivered_packets_per_s = static_cast<double>(delivered) / window;
  return summary;
}

std::optional<double> mean_occupancy(std::uint64_t occupancy_integral_packet_ns,
                                     std::uint64_t active_duration_ns) {
  if (active_duration_ns == 0) {
    return std::nullopt;
  }
  return static_cast<double>(occupancy_integral_packet_ns) /
         static_cast<double>(active_duration_ns);
}

double round_to_6_decimals(double value) {
  if (!std::isfinite(value) || value == 0.0) {
    return value == 0.0 ? 0.0 : value;  // Normalize -0.0; keep NaN/inf.
  }
  const bool negative = value < 0.0;
  const RoundedDecimal6 rounded =
      round_magnitude_to_6(std::fabs(value));
  if (rounded.integer_part == 0.0L && rounded.fraction == 0) {
    return 0.0;
  }
  const long double magnitude =
      rounded.integer_part +
      static_cast<long double>(rounded.fraction) / 1'000'000.0L;
  const double result =
      static_cast<double>(negative ? -magnitude : magnitude);
  return result == 0.0 ? 0.0 : result;
}

std::string format_fixed_6(double value) {
  if (!std::isfinite(value)) {
    return "0.000000";
  }
  if (value == 0.0) {
    return "0.000000";
  }
  const bool negative = value < 0.0;
  const RoundedDecimal6 rounded =
      round_magnitude_to_6(std::fabs(value));
  const bool nonzero =
      rounded.integer_part != 0.0L || rounded.fraction != 0;

  std::string out;
  if (negative && nonzero) {
    out.push_back('-');
  }

  // 2^64: largest exclusive bound representable exactly for uint64 formatting.
  const long double uint64_limit = 18446744073709551616.0L;
  if (rounded.integer_part < uint64_limit) {
    const std::uint64_t whole =
        static_cast<std::uint64_t>(rounded.integer_part);
    out += std::to_string(whole);
  } else {
    char integer_buffer[400];
    const int integer_written = std::snprintf(
        integer_buffer, sizeof(integer_buffer), "%.0Lf",
        rounded.integer_part);
    if (integer_written < 0 ||
        static_cast<std::size_t>(integer_written) >=
            sizeof(integer_buffer)) {
      return "0.000000";
    }
    out.append(integer_buffer, static_cast<std::size_t>(integer_written));
  }

  out.push_back('.');
  char digits[7];
  std::snprintf(digits, sizeof(digits), "%06u",
                static_cast<unsigned int>(rounded.fraction));
  out += digits;
  return out;
}

std::vector<std::string> check_accounting(const AccountingInputs& inputs) {
  std::vector<std::string> failures;

  if (!sum_equals(inputs.offered,
                  {inputs.planned_loss_drops, inputs.planned_burst_drops,
                   inputs.send_attempts})) {
    failures.push_back(
        "offered != planned_loss_drops + planned_burst_drops + send_attempts");
  }
  if (!sum_equals(inputs.send_attempts,
                  {inputs.sent_ok, inputs.send_errors})) {
    failures.push_back("send_attempts != sent_ok + send_errors");
  }
  if (!sum_equals(inputs.datagrams_total,
                  {inputs.invalid_short, inputs.invalid_magic,
                   inputs.invalid_version, inputs.invalid_flags,
                   inputs.invalid_oversized, inputs.invalid_payload_size,
                   inputs.invalid_session, inputs.foreign_session,
                   inputs.valid_datagrams})) {
    failures.push_back(
        "datagrams_total != sum(invalid_*) + foreign_session + valid_datagrams");
  }
  if (!sum_equals(inputs.valid_datagrams,
                  {inputs.unique_arrivals, inputs.duplicates,
                   inputs.stale_outside_window})) {
    failures.push_back(
        "valid_datagrams != unique_arrivals + duplicates + stale_outside_window");
  }

  if (inputs.complete &&
      !sum_equals(inputs.sent_ok, {inputs.unique_arrivals, inputs.lost})) {
    failures.push_back("sent_ok != unique_arrivals + lost");
  }
  if (inputs.complete && inputs.stale_outside_window != 0) {
    failures.push_back("complete run: stale_outside_window > 0");
  }

  if (!inputs.buffer_enabled) {
    if (inputs.delivered != inputs.unique_arrivals) {
      failures.push_back("raw topology: delivered != unique_arrivals");
    }
    if (inputs.expired_missing != 0) {
      failures.push_back("raw topology: expired_missing != 0");
    }
    if (inputs.late_dropped != 0) {
      failures.push_back("raw topology: late_dropped != 0");
    }
    if (inputs.buffer_overflow_dropped != 0) {
      failures.push_back("raw topology: buffer_overflow_dropped != 0");
    }
    if (inputs.admission_drops != 0) {
      failures.push_back("raw topology: admission_drops != 0");
    }
  } else {
    // An incomplete buffered run may still hold packets in the buffer; the
    // residual is the reported end-of-collection occupancy.
    const std::uint64_t residual =
        inputs.complete ? 0 : inputs.buffer_occupancy_end_packets;

    u128 unique_sum = 0;
    unique_sum += static_cast<u128>(inputs.admission_drops);
    unique_sum += static_cast<u128>(inputs.delivered);
    unique_sum += static_cast<u128>(inputs.late_dropped);
    unique_sum += static_cast<u128>(inputs.buffer_overflow_dropped);
    unique_sum += static_cast<u128>(residual);
    if (static_cast<u128>(inputs.unique_arrivals) != unique_sum) {
      failures.push_back(
          "buffered topology: unique_arrivals != admission_drops + delivered + "
          "late_dropped + buffer_overflow_dropped + residual buffer packets");
    }

    if (inputs.delivered != inputs.buffer_delivered) {
      failures.push_back("delivery.delivered != buffer.delivered");
    }
    if (inputs.late_dropped != inputs.buffer_late_dropped) {
      failures.push_back("delivery.late_dropped != buffer.late_dropped");
    }
    if (inputs.buffer_overflow_dropped != inputs.buffer_block_overflow_dropped) {
      failures.push_back(
          "delivery.buffer_overflow_dropped != buffer.overflow_dropped");
    }
    if (inputs.expired_missing != inputs.buffer_expired_missing) {
      failures.push_back("delivery.expired_missing != buffer.expired_missing");
    }

    u128 admitted_sum = 0;
    admitted_sum += static_cast<u128>(inputs.buffer_delivered);
    admitted_sum += static_cast<u128>(inputs.buffer_late_dropped);
    admitted_sum += static_cast<u128>(inputs.buffer_block_overflow_dropped);
    admitted_sum += static_cast<u128>(residual);
    if (static_cast<u128>(inputs.buffer_admitted) != admitted_sum) {
      failures.push_back(
          "buffer.admitted != buffer.delivered + buffer.late_dropped + "
          "buffer.overflow_dropped + residual buffered packets");
    }

    if (inputs.complete && inputs.buffer_occupancy_end_packets != 0) {
      failures.push_back(
          "complete buffered run: buffer.occupancy_end_packets != 0");
    }
  }

  if (inputs.complete && inputs.clock_violations > 0) {
    failures.push_back("complete run: clock_violations > 0");
  }

  return failures;
}

}  // namespace jitterlab
