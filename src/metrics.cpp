#include "jitterlab/metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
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

constexpr std::uint64_t kScale6 = 1'000'000;

std::string u128_to_decimal(u128 value) {
  if (value == 0) {
    return "0";
  }
  std::string digits;
  while (value != 0) {
    digits.push_back(static_cast<char>('0' + static_cast<unsigned>(value % 10)));
    value /= 10;
  }
  std::reverse(digits.begin(), digits.end());
  return digits;
}

// Rounds num/den to an integer count of 1e-6 units, half away from zero.
u128 round_scaled_6(u128 num, u128 den) {
  const u128 scaled = num * kScale6;
  u128 quotient = scaled / den;
  const u128 remainder = scaled % den;
  // r >= den - r is equivalent to 2*r >= den without overflowing u128.
  if (remainder >= den - remainder) {
    ++quotient;
  }
  return quotient;
}

// Nearest double to the exact 6-decimal value q / 1e6.
double scaled_6_to_double(u128 q) {
  return static_cast<double>(static_cast<long double>(q) / 1.0e6L);
}

double round_ratio_u128(u128 num, u128 den) {
  return scaled_6_to_double(round_scaled_6(num, den));
}

std::string format_scaled_6(u128 q) {
  const u128 whole = q / kScale6;
  const unsigned fraction = static_cast<unsigned>(q % kScale6);
  char digits[7];
  std::snprintf(digits, sizeof(digits), "%06u", fraction);
  return u128_to_decimal(whole) + "." + digits;
}

struct BinaryDecomposition {
  bool negative = false;
  bool zero = false;
  std::uint64_t mantissa = 0;  // abs(value) == mantissa * 2^exponent
  int exponent = 0;
};

BinaryDecomposition decompose_double(double value) {
  std::uint64_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  BinaryDecomposition out;
  out.negative = (bits >> 63) != 0;
  const std::uint64_t exponent_field = (bits >> 52) & 0x7FFu;
  const std::uint64_t fraction = bits & 0x000FFFFFFFFFFFFFULL;
  if (exponent_field == 0) {
    if (fraction == 0) {
      out.zero = true;
      return out;
    }
    out.mantissa = fraction;
    out.exponent = -1074;
  } else {
    out.mantissa = fraction | 0x0010000000000000ULL;
    out.exponent = static_cast<int>(exponent_field) - 1023 - 52;
  }
  return out;
}

// Computes the exact round-half-away-from-zero count of 1e-6 units for the
// decomposed magnitude. Returns false when the value is a large integer whose
// scaled representation exceeds u128; such doubles have no fractional part.
bool scaled_6_of_decomposed(const BinaryDecomposition& decomposition, u128& q) {
  if (decomposition.exponent >= 0) {
    // mantissa has at most 53 bits; 53 + exponent + 20 must stay within 128.
    if (decomposition.exponent > 54) {
      return false;
    }
    q = (static_cast<u128>(decomposition.mantissa) << decomposition.exponent) *
        kScale6;
    return true;
  }
  const int shift = -decomposition.exponent;
  const u128 scaled_mantissa =
      static_cast<u128>(decomposition.mantissa) * kScale6;
  if (shift >= 128) {
    // scaled_mantissa is below 2^73, far below half of 2^shift.
    q = 0;
    return true;
  }
  q = scaled_mantissa >> shift;
  const u128 remainder =
      scaled_mantissa & ((static_cast<u128>(1) << shift) - 1);
  const u128 half = static_cast<u128>(1) << (shift - 1);
  if (remainder >= half) {
    ++q;
  }
  return true;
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
  u128 sum = 0;
  for (const std::uint64_t sample : samples) {
    sum += static_cast<u128>(sample);
  }
  summary.mean_ns =
      scaled_6_to_double(round_scaled_6(sum, static_cast<u128>(samples.size())));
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
  return round_ratio_u128(numerator, denominator);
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
  const u128 window = static_cast<u128>(window_s);
  const u128 payload = static_cast<u128>(payload_bytes);
  ThroughputSummary summary;
  summary.window_s = window_s;
  summary.sent_payload_bytes_per_s =
      round_ratio_u128(static_cast<u128>(sent_ok) * payload, window);
  summary.delivered_payload_bytes_per_s =
      round_ratio_u128(static_cast<u128>(delivered) * payload, window);
  summary.sent_packets_per_s =
      round_ratio_u128(static_cast<u128>(sent_ok), window);
  summary.delivered_packets_per_s =
      round_ratio_u128(static_cast<u128>(delivered), window);
  return summary;
}

std::optional<double> mean_occupancy(std::uint64_t occupancy_integral_packet_ns,
                                     std::uint64_t active_duration_ns) {
  if (active_duration_ns == 0) {
    return std::nullopt;
  }
  return round_ratio_u128(occupancy_integral_packet_ns, active_duration_ns);
}

std::string format_rational_fixed_6(std::uint64_t numerator,
                                    std::uint64_t denominator) {
  if (denominator == 0) {
    throw std::invalid_argument("format_rational_fixed_6: denominator must be > 0");
  }
  return format_scaled_6(round_scaled_6(numerator, denominator));
}

double round_rational_to_6_decimals(std::uint64_t numerator,
                                    std::uint64_t denominator) {
  if (denominator == 0) {
    throw std::invalid_argument(
        "round_rational_to_6_decimals: denominator must be > 0");
  }
  return round_ratio_u128(numerator, denominator);
}

double round_to_6_decimals(double value) {
  if (!std::isfinite(value)) {
    return value;
  }
  const BinaryDecomposition decomposition = decompose_double(value);
  if (decomposition.zero) {
    return 0.0;
  }
  u128 q = 0;
  if (!scaled_6_of_decomposed(decomposition, q)) {
    return value;
  }
  if (q == 0) {
    return 0.0;
  }
  const double magnitude = scaled_6_to_double(q);
  return decomposition.negative ? -magnitude : magnitude;
}

std::string format_fixed_6(double value) {
  if (!std::isfinite(value)) {
    return "0.000000";
  }
  const BinaryDecomposition decomposition = decompose_double(value);
  if (decomposition.zero) {
    return "0.000000";
  }
  u128 q = 0;
  if (scaled_6_of_decomposed(decomposition, q)) {
    if (q == 0) {
      return "0.000000";
    }
    std::string out;
    if (decomposition.negative) {
      out.push_back('-');
    }
    out += format_scaled_6(q);
    return out;
  }
  // Large finite doubles are integers; print their exact integer value.
  char integer_buffer[400];
  const int written =
      std::snprintf(integer_buffer, sizeof(integer_buffer), "%.0f", std::fabs(value));
  if (written < 0 || static_cast<std::size_t>(written) >= sizeof(integer_buffer)) {
    return "0.000000";
  }
  std::string out;
  if (decomposition.negative) {
    out.push_back('-');
  }
  out.append(integer_buffer, static_cast<std::size_t>(written));
  out += ".000000";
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
                   inputs.foreign_session, inputs.valid_datagrams})) {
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
