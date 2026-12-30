#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "jitterlab/metrics.hpp"

namespace {

using jitterlab::AccountingInputs;
using jitterlab::JitterEstimator;
using jitterlab::LatencySummary;
using jitterlab::ThroughputSummary;

AccountingInputs raw_fixture() {
  AccountingInputs in;
  in.offered = 100;
  in.planned_loss_drops = 5;
  in.planned_burst_drops = 5;
  in.send_attempts = 90;
  in.sent_ok = 88;
  in.send_errors = 2;

  in.datagrams_total = 88;
  in.invalid_short = 1;
  in.invalid_magic = 1;
  in.invalid_version = 1;
  in.invalid_flags = 1;
  in.invalid_oversized = 1;
  in.invalid_payload_size = 1;
  in.foreign_session = 2;
  in.valid_datagrams = 80;
  in.unique_arrivals = 75;
  in.duplicates = 5;
  in.stale_outside_window = 0;
  in.admission_drops = 0;
  in.clock_violations = 0;

  in.delivered = 75;
  in.lost = 13;
  in.expired_missing = 0;
  in.late_dropped = 0;
  in.buffer_overflow_dropped = 0;
  in.buffer_enabled = false;
  in.complete = true;
  return in;
}

AccountingInputs buffered_fixture() {
  AccountingInputs in;
  in.offered = 200;
  in.planned_loss_drops = 10;
  in.planned_burst_drops = 10;
  in.send_attempts = 180;
  in.sent_ok = 178;
  in.send_errors = 2;

  in.datagrams_total = 180;
  in.invalid_short = 1;
  in.invalid_magic = 1;
  in.invalid_version = 1;
  in.invalid_flags = 1;
  in.invalid_oversized = 1;
  in.invalid_payload_size = 1;
  in.foreign_session = 4;
  in.valid_datagrams = 170;
  in.unique_arrivals = 160;
  in.duplicates = 10;
  in.stale_outside_window = 0;
  in.admission_drops = 5;
  in.clock_violations = 0;

  in.delivered = 140;
  in.lost = 18;
  in.expired_missing = 20;
  in.late_dropped = 10;
  in.buffer_overflow_dropped = 5;
  in.buffer_enabled = true;
  in.complete = true;

  // admitted counts every unique arrival reaching the buffer:
  // unique_arrivals - admission_drops = delivered + late + overflow + residual.
  in.buffer_admitted = 155;
  in.buffer_delivered = 140;
  in.buffer_late_dropped = 10;
  in.buffer_block_overflow_dropped = 5;
  in.buffer_expired_missing = 20;
  in.buffer_occupancy_end_packets = 0;
  return in;
}

}  // namespace

TEST(Metrics, NearestRankPercentiles) {
  // Values in ms for readability; the helper is unit-agnostic.
  const std::vector<std::uint64_t> samples = {10, 20, 30, 40};
  // p50: ceil(50*4/100)-1 = 2-1 = 1 -> 20
  const auto p50 = jitterlab::nearest_rank_percentile(samples, 50);
  ASSERT_TRUE(p50.has_value());
  EXPECT_EQ(*p50, 20u);
  // p95: ceil(95*4/100)-1 = 4-1 = 3 -> 40
  const auto p95 = jitterlab::nearest_rank_percentile(samples, 95);
  ASSERT_TRUE(p95.has_value());
  EXPECT_EQ(*p95, 40u);
  // p99: ceil(99*4/100)-1 = 4-1 = 3 -> 40
  const auto p99 = jitterlab::nearest_rank_percentile(samples, 99);
  ASSERT_TRUE(p99.has_value());
  EXPECT_EQ(*p99, 40u);
}

TEST(Metrics, PercentileBoundaries) {
  std::vector<std::uint64_t> samples;
  for (std::uint64_t value = 1; value <= 100; ++value) {
    samples.push_back(value);
  }
  // p1: ceil(1*100/100)-1 = 0 -> 1
  EXPECT_EQ(jitterlab::nearest_rank_percentile(samples, 1), 1u);
  // p0 clamps to index 0.
  EXPECT_EQ(jitterlab::nearest_rank_percentile(samples, 0), 1u);
  // p100: ceil(100*100/100)-1 = 99 -> 100
  EXPECT_EQ(jitterlab::nearest_rank_percentile(samples, 100), 100u);
  // p50: ceil(50)-1 = 49 -> 50
  EXPECT_EQ(jitterlab::nearest_rank_percentile(samples, 50), 50u);
  // p99: ceil(99)-1 = 98 -> 99
  EXPECT_EQ(jitterlab::nearest_rank_percentile(samples, 99), 99u);

  // Singleton: every percentile resolves to the only sample.
  const std::vector<std::uint64_t> singleton = {42};
  EXPECT_EQ(jitterlab::nearest_rank_percentile(singleton, 0), 42u);
  EXPECT_EQ(jitterlab::nearest_rank_percentile(singleton, 1), 42u);
  EXPECT_EQ(jitterlab::nearest_rank_percentile(singleton, 50), 42u);
  EXPECT_EQ(jitterlab::nearest_rank_percentile(singleton, 100), 42u);

  // Empty input is null for any percentile, including boundaries.
  const std::vector<std::uint64_t> empty;
  EXPECT_FALSE(jitterlab::nearest_rank_percentile(empty, 0).has_value());
  EXPECT_FALSE(jitterlab::nearest_rank_percentile(empty, 50).has_value());
  EXPECT_FALSE(jitterlab::nearest_rank_percentile(empty, 100).has_value());
}

TEST(Metrics, EmptySamplesAreNull) {
  const LatencySummary summary = jitterlab::summarize_latency({});
  EXPECT_EQ(summary.samples, 0u);
  EXPECT_FALSE(summary.mean_ns.has_value());
  EXPECT_FALSE(summary.p50_ns.has_value());
  EXPECT_FALSE(summary.p95_ns.has_value());
  EXPECT_FALSE(summary.p99_ns.has_value());
  EXPECT_FALSE(summary.max_ns.has_value());
}

TEST(Metrics, SingletonSamples) {
  const LatencySummary summary = jitterlab::summarize_latency({7});
  EXPECT_EQ(summary.samples, 1u);
  ASSERT_TRUE(summary.mean_ns.has_value());
  EXPECT_DOUBLE_EQ(*summary.mean_ns, 7.0);
  EXPECT_EQ(summary.p50_ns, 7u);
  EXPECT_EQ(summary.p95_ns, 7u);
  EXPECT_EQ(summary.p99_ns, 7u);
  EXPECT_EQ(summary.max_ns, 7u);
}

TEST(Metrics, LatencyAndThroughput) {
  // Unsorted input must be sorted by summarize_latency.
  const LatencySummary summary =
      jitterlab::summarize_latency({40, 10, 30, 20});
  EXPECT_EQ(summary.samples, 4u);
  ASSERT_TRUE(summary.mean_ns.has_value());
  EXPECT_DOUBLE_EQ(*summary.mean_ns, 25.0);
  ASSERT_TRUE(summary.p50_ns.has_value());
  EXPECT_EQ(*summary.p50_ns, 20u);
  ASSERT_TRUE(summary.p95_ns.has_value());
  EXPECT_EQ(*summary.p95_ns, 40u);
  ASSERT_TRUE(summary.p99_ns.has_value());
  EXPECT_EQ(*summary.p99_ns, 40u);
  ASSERT_TRUE(summary.max_ns.has_value());
  EXPECT_EQ(*summary.max_ns, 40u);

  // payload_bytes is payload only (excludes the 24-byte JitterLab header).
  const ThroughputSummary throughput =
      jitterlab::compute_throughput(1000, 900, 256, 10);
  EXPECT_EQ(throughput.window_s, 10u);
  EXPECT_DOUBLE_EQ(throughput.sent_payload_bytes_per_s, 25600.0);
  EXPECT_DOUBLE_EQ(throughput.delivered_payload_bytes_per_s, 23040.0);
  EXPECT_DOUBLE_EQ(throughput.sent_packets_per_s, 100.0);
  EXPECT_DOUBLE_EQ(throughput.delivered_packets_per_s, 90.0);

  // Fractional rates remain exact doubles.
  const ThroughputSummary fractional =
      jitterlab::compute_throughput(3, 0, 10, 2);
  EXPECT_DOUBLE_EQ(fractional.sent_payload_bytes_per_s, 15.0);
  EXPECT_DOUBLE_EQ(fractional.delivered_payload_bytes_per_s, 0.0);
  EXPECT_DOUBLE_EQ(fractional.sent_packets_per_s, 1.5);
  EXPECT_DOUBLE_EQ(fractional.delivered_packets_per_s, 0.0);

  // never-seen-red: every throughput value is exact-rational rounded to 6 decimals.
  const ThroughputSummary rounded =
      jitterlab::compute_throughput(1, 2, 5, 3);
  EXPECT_DOUBLE_EQ(rounded.sent_payload_bytes_per_s, 1.666667);
  EXPECT_DOUBLE_EQ(rounded.delivered_payload_bytes_per_s, 3.333333);
  EXPECT_DOUBLE_EQ(rounded.sent_packets_per_s, 0.333333);
  EXPECT_DOUBLE_EQ(rounded.delivered_packets_per_s, 0.666667);

  EXPECT_THROW(jitterlab::compute_throughput(10, 10, 64, 0),
               std::invalid_argument);
}

TEST(Metrics, JitterRecurrence) {
  JitterEstimator estimator;
  EXPECT_EQ(estimator.samples(), 0u);
  EXPECT_FALSE(estimator.value().has_value());

  // First observation only stores the transit; no transition yet.
  estimator.observe(1000);
  EXPECT_EQ(estimator.samples(), 0u);
  EXPECT_FALSE(estimator.value().has_value());

  // Fixed-point state S = 16*J: dec = (S+8)>>4; S += |D| - dec; J = (S+8)>>4.
  // i=1: A=256, dec=(0+8)>>4=0, S=256, J=(256+8)>>4=16
  estimator.observe(1256);
  EXPECT_EQ(estimator.samples(), 1u);
  ASSERT_TRUE(estimator.value().has_value());
  EXPECT_EQ(*estimator.value(), 16u);

  // i=2: A=0, dec=(256+8)>>4=16, S=240, J=(240+8)>>4=15
  estimator.observe(1256);
  EXPECT_EQ(estimator.samples(), 2u);
  EXPECT_EQ(estimator.value(), 15u);

  // i=3: A=56, dec=(240+8)>>4=15, S=281, J=(281+8)>>4=18
  estimator.observe(1200);
  EXPECT_EQ(estimator.samples(), 3u);
  EXPECT_EQ(estimator.value(), 18u);

  // i=4: A=0, dec=(281+8)>>4=18, S=263, J=(263+8)>>4=16
  estimator.observe(1200);
  EXPECT_EQ(estimator.samples(), 4u);
  EXPECT_EQ(estimator.value(), 16u);

  // Reset clears stored transit, jitter, and sample count.
  estimator.reset();
  EXPECT_EQ(estimator.samples(), 0u);
  EXPECT_FALSE(estimator.value().has_value());
  estimator.observe(500);
  EXPECT_EQ(estimator.samples(), 0u);
  EXPECT_FALSE(estimator.value().has_value());

  // No 1-ns dead zone: constant |D|=15 from J=0 grows past zero via fixed point.
  // transits 0,15,30,45,60,75 -> A=15 each step:
  // S: 15, 29, 42, 54, 66 -> J: 1, 2, 3, 3, 4.
  estimator.reset();
  estimator.observe(0);
  estimator.observe(15);
  EXPECT_EQ(estimator.value(), 1u);
  estimator.observe(30);
  EXPECT_EQ(estimator.value(), 2u);
  estimator.observe(45);
  EXPECT_EQ(estimator.value(), 3u);
  estimator.observe(60);
  EXPECT_EQ(estimator.value(), 3u);
  estimator.observe(75);
  EXPECT_EQ(estimator.samples(), 5u);
  EXPECT_EQ(estimator.value(), 4u);

  // J=15 (S=240) with constant |D|=14 decays through the fractional fixed-point state
  // instead of sticking: dec=15 shrinks S by 1 per transition until rounding drops.
  // Initial: observe(0), observe(240): A=240, S=240, J=15.
  // Then A=14 ten times: S goes 239,238,...,231,231; J stays 15 for 8, then 14,14.
  estimator.reset();
  estimator.observe(0);
  estimator.observe(240);
  EXPECT_EQ(estimator.samples(), 1u);
  EXPECT_EQ(estimator.value(), 15u);
  const std::uint64_t decay_expected[] = {15, 15, 15, 15, 15,
                                          15, 15, 15, 14, 14};
  std::uint64_t transit = 240;
  for (std::size_t i = 0; i < 10; ++i) {
    transit = (i % 2 == 0) ? 254 : 240;
    estimator.observe(transit);
    ASSERT_TRUE(estimator.value().has_value());
    EXPECT_EQ(*estimator.value(), decay_expected[i]);
  }
  EXPECT_EQ(estimator.samples(), 11u);

  // Extreme transit delta must not overflow uint64 or signed arithmetic.
  estimator.reset();
  estimator.observe(0);
  estimator.observe(std::numeric_limits<std::uint64_t>::max());
  // S = 2^64-1; J = (S+8)>>4 = 2^60 = 1152921504606846976.
  ASSERT_TRUE(estimator.value().has_value());
  EXPECT_EQ(*estimator.value(), 1152921504606846976ULL);
  estimator.observe(0);
  // dec = 2^60; S = 2*(2^64-1) - 2^60; J = (S+8)>>4 = 2233785415175766016.
  ASSERT_TRUE(estimator.value().has_value());
  EXPECT_EQ(*estimator.value(), 2233785415175766016ULL);
}

TEST(Metrics, RatioDenominators) {
  const auto ratio = jitterlab::safe_ratio(3, 4);
  ASSERT_TRUE(ratio.has_value());
  EXPECT_DOUBLE_EQ(*ratio, 0.75);

  const auto zero_numerator = jitterlab::safe_ratio(0, 5);
  ASSERT_TRUE(zero_numerator.has_value());
  EXPECT_DOUBLE_EQ(*zero_numerator, 0.0);

  // Zero denominators (including 0/0) are null, never zero.
  EXPECT_FALSE(jitterlab::safe_ratio(5, 0).has_value());
  EXPECT_FALSE(jitterlab::safe_ratio(0, 0).has_value());

  // never-seen-red: safe_ratio rounds the exact rational to 6 decimals (half away).
  const auto third = jitterlab::safe_ratio(1, 3);
  ASSERT_TRUE(third.has_value());
  EXPECT_DOUBLE_EQ(*third, 0.333333);
  const auto two_thirds = jitterlab::safe_ratio(2, 3);
  ASSERT_TRUE(two_thirds.has_value());
  EXPECT_DOUBLE_EQ(*two_thirds, 0.666667);
}

TEST(Metrics, MeanRounding) {
  // never-seen-red: mean is exact u128 sum/count rounded half-away to 6 decimals.
  // Mean of {10, 10, 11} = 31/3 = 10.333333... -> 10.333333.
  const LatencySummary summary =
      jitterlab::summarize_latency({10, 10, 11});
  ASSERT_TRUE(summary.mean_ns.has_value());
  EXPECT_DOUBLE_EQ(*summary.mean_ns, 10.333333);
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(*summary.mean_ns), 10.333333);

  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(1.0 / 3.0), 0.333333);
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(1.23456789), 1.234568);
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(-1.23456789), -1.234568);

  // Negative zero must normalize to positive zero.
  const double neg = jitterlab::round_to_6_decimals(-0.0000001);
  EXPECT_DOUBLE_EQ(neg, 0.0);
  EXPECT_FALSE(std::signbit(neg));
}

TEST(Metrics, FormatFixed6) {
  EXPECT_EQ(jitterlab::format_fixed_6(0.0), "0.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(-0.0), "0.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(0.5), "0.500000");
  EXPECT_EQ(jitterlab::format_fixed_6(0.25), "0.250000");
  EXPECT_EQ(jitterlab::format_fixed_6(1500000.25), "1500000.250000");
  EXPECT_EQ(jitterlab::format_fixed_6(123.456789), "123.456789");
  EXPECT_EQ(jitterlab::format_fixed_6(1.23456789), "1.234568");
  EXPECT_EQ(jitterlab::format_fixed_6(-1.23456789), "-1.234568");
  EXPECT_EQ(jitterlab::format_fixed_6(999999.9999996), "1000000.000000");
  // never-seen-red: large values follow exact binary-rational rounding/formatting,
  // including the fallback path beyond u128 scaled range.
  EXPECT_EQ(jitterlab::format_fixed_6(1e15), "1000000000000000.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(-1e15), "-1000000000000000.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(1e20), "100000000000000000000.000000");
  // 2^107 exceeds the u128 scaled path; it is an exact integer.
  EXPECT_EQ(jitterlab::format_fixed_6(std::ldexp(1.0, 107)),
            "162259276829213363391578010288128.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(-std::ldexp(1.0, 107)),
            "-162259276829213363391578010288128.000000");
  // Large exact tie: 1/128 = 0.0078125 -> 7812.5 at 6 decimals; half-away gives .007813.
  EXPECT_EQ(jitterlab::format_fixed_6(10000001100000.0078125L),
            "10000001100000.007813");
  // Non-finite values never emit "nan"/"inf".
  EXPECT_EQ(jitterlab::format_fixed_6(std::numeric_limits<double>::quiet_NaN()),
            "0.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(std::numeric_limits<double>::infinity()),
            "0.000000");
}

TEST(Metrics, ExactBinaryRounding) {
  // never-seen-red: format_fixed_6 and round_to_6_decimals treat the double's exact
  // binary rational (half away from zero at the 6th decimal). Decimal ties whose
  // nearest double lies just below the half boundary therefore round down.
  EXPECT_EQ(jitterlab::format_fixed_6(5e-7), "0.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(-5e-7), "0.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(0.0001245), "0.000124");
  EXPECT_EQ(jitterlab::format_fixed_6(-0.0001245), "-0.000124");

  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(5e-7), 0.0);
  const double neg_zero = jitterlab::round_to_6_decimals(-5e-7);
  EXPECT_DOUBLE_EQ(neg_zero, 0.0);
  EXPECT_FALSE(std::signbit(neg_zero));
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(0.0001245), 0.000124);
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(-0.0001245), -0.000124);

  // Preserve exact ties at binary boundaries and below-tie behavior.
  EXPECT_EQ(jitterlab::format_fixed_6(0.0000015), "0.000002");
  EXPECT_EQ(jitterlab::format_fixed_6(-0.0000015), "-0.000002");
  EXPECT_EQ(jitterlab::format_fixed_6(1.2345675), "1.234568");
  EXPECT_EQ(jitterlab::format_fixed_6(-1.2345675), "-1.234568");
  EXPECT_EQ(jitterlab::format_fixed_6(0.1), "0.100000");
  EXPECT_EQ(jitterlab::format_fixed_6(0.0000004), "0.000000");
  EXPECT_EQ(jitterlab::format_fixed_6(-0.0000004), "0.000000");
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(0.0000015), 0.000002);
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(-0.0000015), -0.000002);
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(1.2345675), 1.234568);
  EXPECT_DOUBLE_EQ(jitterlab::round_to_6_decimals(-1.2345675), -1.234568);
}

TEST(Metrics, RationalFormattingHalfAway) {
  // never-seen-red: exact rational formatting/rounding uses __int128 arithmetic,
  // half away from zero, always six decimals.
  EXPECT_EQ(jitterlab::format_rational_fixed_6(1, 3), "0.333333");
  EXPECT_EQ(jitterlab::format_rational_fixed_6(2, 3), "0.666667");
  EXPECT_EQ(jitterlab::format_rational_fixed_6(5, 10000000), "0.000001");
  EXPECT_EQ(jitterlab::format_rational_fixed_6(1, 2000000), "0.000001");
  EXPECT_EQ(jitterlab::format_rational_fixed_6(1, 4), "0.250000");
  EXPECT_EQ(jitterlab::format_rational_fixed_6(0, 7), "0.000000");
  EXPECT_EQ(jitterlab::format_rational_fixed_6(1000000, 1), "1000000.000000");

  EXPECT_DOUBLE_EQ(jitterlab::round_rational_to_6_decimals(1, 3), 0.333333);
  EXPECT_DOUBLE_EQ(jitterlab::round_rational_to_6_decimals(2, 3), 0.666667);
  EXPECT_DOUBLE_EQ(jitterlab::round_rational_to_6_decimals(5, 10000000),
                   0.000001);
  EXPECT_DOUBLE_EQ(jitterlab::round_rational_to_6_decimals(1, 2000000),
                   0.000001);
  EXPECT_DOUBLE_EQ(jitterlab::round_rational_to_6_decimals(1, 4), 0.25);

  EXPECT_THROW(jitterlab::format_rational_fixed_6(1, 0),
               std::invalid_argument);
  EXPECT_THROW(jitterlab::round_rational_to_6_decimals(1, 0),
               std::invalid_argument);
}

TEST(Metrics, OccupancyMean) {
  const auto mean = jitterlab::mean_occupancy(1000, 100);
  ASSERT_TRUE(mean.has_value());
  EXPECT_DOUBLE_EQ(*mean, 10.0);

  const auto fractional = jitterlab::mean_occupancy(5, 2);
  ASSERT_TRUE(fractional.has_value());
  EXPECT_DOUBLE_EQ(*fractional, 2.5);

  const auto zero_integral = jitterlab::mean_occupancy(0, 100);
  ASSERT_TRUE(zero_integral.has_value());
  EXPECT_DOUBLE_EQ(*zero_integral, 0.0);

  // never-seen-red: mean occupancy is exact rational rounded to 6 decimals.
  const auto two_thirds = jitterlab::mean_occupancy(2, 3);
  ASSERT_TRUE(two_thirds.has_value());
  EXPECT_DOUBLE_EQ(*two_thirds, 0.666667);
  const auto one_third = jitterlab::mean_occupancy(1, 3);
  ASSERT_TRUE(one_third.has_value());
  EXPECT_DOUBLE_EQ(*one_third, 0.333333);
  const auto exact_half_unit = jitterlab::mean_occupancy(1, 2000000);
  ASSERT_TRUE(exact_half_unit.has_value());
  EXPECT_DOUBLE_EQ(*exact_half_unit, 0.000001);

  // Zero active duration has no defined mean.
  EXPECT_FALSE(jitterlab::mean_occupancy(1000, 0).has_value());
  EXPECT_FALSE(jitterlab::mean_occupancy(0, 0).has_value());
}

TEST(Metrics, AccountingIdentities) {
  // Valid fixtures pass with no messages.
  EXPECT_TRUE(jitterlab::check_accounting(raw_fixture()).empty());
  EXPECT_TRUE(jitterlab::check_accounting(buffered_fixture()).empty());

  // (1) offered == planned_loss_drops + planned_burst_drops + send_attempts
  {
    AccountingInputs in = raw_fixture();
    in.offered += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = raw_fixture();
    in.planned_burst_drops += 1;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }

  // (2) send_attempts == sent_ok + send_errors
  {
    AccountingInputs in = raw_fixture();
    in.send_errors += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }

  // (3) datagrams_total == sum(invalid_*) + foreign_session + valid_datagrams
  // (never-seen-red: the former invalid_session category was removed; zero sessions
  // are foreign_session and are covered by the foreign_session term.)
  {
    AccountingInputs in = raw_fixture();
    in.datagrams_total += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = raw_fixture();
    in.invalid_magic += 1;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }
  {
    AccountingInputs in = raw_fixture();
    in.foreign_session += 1;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }
  // (4) valid_datagrams == unique_arrivals + duplicates + stale_outside_window
  {
    AccountingInputs in = raw_fixture();
    in.duplicates += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = raw_fixture();
    in.stale_outside_window += 1;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }

  // (5) complete: sent_ok == unique_arrivals + lost
  {
    AccountingInputs in = raw_fixture();
    in.lost += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = buffered_fixture();
    in.lost += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }

  // (6) raw topology: delivered == unique_arrivals; other delivery/buffer
  // counters must be zero.
  {
    AccountingInputs in = raw_fixture();
    in.delivered += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = raw_fixture();
    in.expired_missing = 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = raw_fixture();
    in.late_dropped = 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = raw_fixture();
    in.buffer_overflow_dropped = 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = raw_fixture();
    in.admission_drops = 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }

  // (7) buffered: unique_arrivals == admission_drops + delivered +
  // late_dropped + buffer_overflow_dropped; delivery counts match buffer block.
  {
    AccountingInputs in = buffered_fixture();
    in.admission_drops += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = buffered_fixture();
    in.delivered += 1;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }
  {
    AccountingInputs in = buffered_fixture();
    in.late_dropped += 1;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }
  {
    AccountingInputs in = buffered_fixture();
    in.buffer_overflow_dropped += 1;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }
  {
    AccountingInputs in = buffered_fixture();
    in.buffer_delivered += 1;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }
  {
    // Alias mismatch and admitted identity both fail for the non-admitted counters.
    AccountingInputs in = buffered_fixture();
    in.buffer_late_dropped += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 2u);
  }
  {
    AccountingInputs in = buffered_fixture();
    in.buffer_block_overflow_dropped += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 2u);
  }
  {
    // New admitted definition includes late/overflow rejects: using the old
    // admitted = delivered + residual identity must fail explicitly.
    AccountingInputs in = buffered_fixture();
    in.buffer_admitted = in.buffer_delivered;
    const auto failures = jitterlab::check_accounting(in);
    ASSERT_EQ(failures.size(), 1u);
    EXPECT_EQ(failures[0],
              "buffer.admitted != buffer.delivered + buffer.late_dropped + "
              "buffer.overflow_dropped + residual buffered packets");
  }
  {
    AccountingInputs in = buffered_fixture();
    in.buffer_expired_missing += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = buffered_fixture();
    in.buffer_admitted += 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }
  {
    AccountingInputs in = buffered_fixture();
    in.buffer_occupancy_end_packets = 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }

  // (8) complete run with clock violations fails.
  {
    AccountingInputs in = raw_fixture();
    in.clock_violations = 1;
    const auto failures = jitterlab::check_accounting(in);
    EXPECT_EQ(failures.size(), 1u);
  }

  // Complete run with stale_outside_window > 0 fails even if structural identities hold.
  {
    AccountingInputs in = raw_fixture();
    in.unique_arrivals -= 1;
    in.delivered -= 1;
    in.lost += 1;
    in.stale_outside_window += 1;
    const auto failures = jitterlab::check_accounting(in);
    ASSERT_EQ(failures.size(), 1u);
    EXPECT_EQ(failures[0], "complete run: stale_outside_window > 0");

    in.complete = false;
    EXPECT_TRUE(jitterlab::check_accounting(in).empty());
  }

  // Incomplete raw report: complete-only checks (loss identity, clock
  // violations) are skipped; structural identities still hold.
  {
    AccountingInputs in = raw_fixture();
    in.complete = false;
    in.lost += 5;
    in.clock_violations = 2;
    EXPECT_TRUE(jitterlab::check_accounting(in).empty());
  }

  // Incomplete buffered report: residual buffered packets are allowed and
  // reconciled through occupancy_end_packets (including nonzero late/overflow).
  {
    AccountingInputs in = buffered_fixture();
    in.complete = false;
    in.delivered = 120;
    in.buffer_delivered = 120;
    in.buffer_occupancy_end_packets = 20;
    in.lost = 0;
    // residual 20: unique 160 = 5 + 120 + 10 + 5 + 20;
    // buffer.admitted 155 = 120 + 10 + 5 + 20.
    EXPECT_TRUE(jitterlab::check_accounting(in).empty());
  }
  {
    AccountingInputs in = buffered_fixture();
    in.complete = false;
    in.delivered = 120;
    in.buffer_delivered = 120;
    in.buffer_occupancy_end_packets = 0;
    EXPECT_FALSE(jitterlab::check_accounting(in).empty());
  }
}
