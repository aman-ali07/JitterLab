#include <gtest/gtest.h>

#include <cstdint>
#include <stdexcept>
#include <vector>

#include "jitterlab/jitter_buffer.hpp"

namespace {

using jitterlab::BufferConfig;
using jitterlab::BufferEvent;
using jitterlab::BufferEventKind;
using jitterlab::BufferStats;
using jitterlab::JitterBuffer;
using jitterlab::buffer_deadline_ns;

void ExpectEvent(const BufferEvent& event, BufferEventKind kind, std::uint32_t sequence,
                 std::uint64_t token, std::uint64_t time_ns, std::uint64_t count) {
  EXPECT_EQ(event.kind, kind);
  EXPECT_EQ(event.sequence, sequence);
  EXPECT_EQ(event.token, token);
  EXPECT_EQ(event.time_ns, time_ns);
  EXPECT_EQ(event.count, count);
}

void ExpectStatsEqual(const BufferStats& a, const BufferStats& b) {
  EXPECT_EQ(a.admitted, b.admitted);
  EXPECT_EQ(a.delivered, b.delivered);
  EXPECT_EQ(a.late_dropped, b.late_dropped);
  EXPECT_EQ(a.overflow_dropped, b.overflow_dropped);
  EXPECT_EQ(a.expired_missing, b.expired_missing);
  EXPECT_EQ(a.occupancy_peak_packets, b.occupancy_peak_packets);
  EXPECT_EQ(a.occupancy_integral_packet_ns, b.occupancy_integral_packet_ns);
  EXPECT_EQ(a.first_active_ns, b.first_active_ns);
  EXPECT_EQ(a.last_active_ns, b.last_active_ns);
  EXPECT_EQ(a.occupancy_end_packets, b.occupancy_end_packets);
  EXPECT_EQ(a.has_active_interval, b.has_active_interval);
}

}  // namespace

TEST(JitterBuffer, AnchorOrdersSwappedFirstPair) {
  const BufferConfig config{1000, 1000, 16};  // deadline slots every 1,000,000 ns
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(11, 100, 0xA1, out);
  buffer.insert(10, 150, 0xA0, out);
  EXPECT_FALSE(buffer.anchored());
  EXPECT_TRUE(out.empty());

  buffer.advance(1099, out);
  EXPECT_FALSE(buffer.anchored());
  EXPECT_TRUE(out.empty());

  // anchor_time = 100, delay = 1000 -> anchor release time 1100.
  buffer.advance(1100, out);
  EXPECT_TRUE(buffer.anchored());
  EXPECT_EQ(buffer.anchor_seq(), 10u);
  EXPECT_EQ(buffer.next_seq(), 11u);
  EXPECT_EQ(buffer.anchor_time_ns(), 100u);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 10, 0xA0, 1100, 1);

  out.clear();
  buffer.advance(1'001'099, out);
  EXPECT_TRUE(out.empty());
  // seq 11 is relative index 1: deadline 1100 + floor(1 * 1e9 / 1000) = 1,001,100.
  buffer.advance(1'001'100, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 11, 0xA1, 1'001'100, 1);

  const BufferStats& stats = buffer.stats();
  EXPECT_EQ(stats.admitted, 2u);
  EXPECT_EQ(stats.delivered, 2u);
  EXPECT_EQ(stats.late_dropped, 0u);
  EXPECT_EQ(stats.overflow_dropped, 0u);
  EXPECT_EQ(stats.expired_missing, 0u);
  EXPECT_EQ(stats.occupancy_peak_packets, 2u);
  EXPECT_EQ(stats.first_active_ns, 100u);
  EXPECT_EQ(stats.last_active_ns, 1'001'100u);
  EXPECT_EQ(stats.occupancy_end_packets, 0u);
  EXPECT_TRUE(stats.has_active_interval);
  EXPECT_TRUE(buffer.empty());
}

TEST(JitterBuffer, MissingSequenceExpires) {
  const BufferConfig config{100, 1000, 8};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(20, 500, 200, out);
  buffer.insert(22, 550, 222, out);
  EXPECT_TRUE(out.empty());

  // anchor_time = 500, delay = 100 -> anchor release time 600.
  buffer.advance(600, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 20, 200, 600, 1);
  EXPECT_EQ(buffer.anchor_seq(), 20u);
  EXPECT_EQ(buffer.next_seq(), 21u);

  out.clear();
  buffer.advance(1'000'600, out);
  ASSERT_EQ(out.size(), 1u);
  // seq 21 is relative index 1: deadline 600 + 1,000,000 = 1,000,600.
  ExpectEvent(out[0], BufferEventKind::kExpiredMissing, 21, 0, 1'000'600, 1);
  EXPECT_EQ(buffer.next_seq(), 22u);

  out.clear();
  buffer.advance(2'000'600, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 22, 222, 2'000'600, 1);

  const BufferStats& stats = buffer.stats();
  EXPECT_EQ(stats.admitted, 2u);
  EXPECT_EQ(stats.delivered, 2u);
  EXPECT_EQ(stats.expired_missing, 1u);
  EXPECT_EQ(stats.occupancy_peak_packets, 2u);
  EXPECT_EQ(stats.last_active_ns, 2'000'600u);
  EXPECT_EQ(stats.occupancy_end_packets, 0u);
  EXPECT_TRUE(buffer.empty());
}

TEST(JitterBuffer, LatePacketRejected) {
  const BufferConfig config{100, 1000, 8};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(10, 1000, 1, out);
  buffer.advance(1100, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 10, 1, 1100, 1);
  EXPECT_EQ(buffer.next_seq(), 11u);

  out.clear();
  buffer.insert(10, 1200, 2, out);  // behind next_seq
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kLateDropped, 10, 2, 1200, 1);

  out.clear();
  buffer.insert(12, 1200, 3, out);  // admitted: deadline 2,001,100
  ASSERT_TRUE(out.empty());
  buffer.insert(12, 1300, 4, out);  // duplicate already buffered -> late
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kLateDropped, 12, 4, 1300, 1);

  out.clear();
  // Arrival after seq 11's deadline; advance first expires 11, then 12 is
  // delivered at its deadline and seq 11 as an arrival is now behind next_seq.
  buffer.insert(11, 2'001'101, 5, out);
  ASSERT_EQ(out.size(), 3u);
  ExpectEvent(out[0], BufferEventKind::kExpiredMissing, 11, 0, 1'001'100, 1);
  ExpectEvent(out[1], BufferEventKind::kDelivered, 12, 3, 2'001'100, 1);
  ExpectEvent(out[2], BufferEventKind::kLateDropped, 11, 5, 2'001'101, 1);

  const BufferStats& stats = buffer.stats();
  // admitted counts every unique arrival reaching the buffer (including late rejects).
  EXPECT_EQ(stats.admitted, 5u);
  EXPECT_EQ(stats.delivered, 2u);
  EXPECT_EQ(stats.late_dropped, 3u);
  EXPECT_EQ(stats.overflow_dropped, 0u);
  EXPECT_EQ(stats.expired_missing, 1u);
  // never-seen-red: occupancy mean interval froze at the first emptying release
  // (t=1100), not at the later refill delivery at 2,001,100.
  EXPECT_EQ(stats.occupancy_peak_packets, 1u);
  EXPECT_EQ(stats.occupancy_integral_packet_ns, 100u);
  EXPECT_EQ(stats.first_active_ns, 1000u);
  EXPECT_EQ(stats.occupancy_end_packets, 0u);
  EXPECT_EQ(stats.last_active_ns, 1100u);
}

TEST(JitterBuffer, OverflowDropsArrival) {
  const BufferConfig config{1000, 1000, 2};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(0, 0, 1, out);
  buffer.insert(2, 10, 2, out);
  EXPECT_TRUE(out.empty());
  EXPECT_EQ(buffer.stats().occupancy_peak_packets, 2u);

  buffer.insert(3, 20, 3, out);  // capacity reached before anchor
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kOverflowDropped, 3, 3, 20, 1);
  EXPECT_EQ(buffer.stats().occupancy_end_packets, 2u);
  EXPECT_LE(buffer.stats().occupancy_peak_packets, config.capacity_packets);

  out.clear();
  buffer.advance(1000, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 1, 1000, 1);

  out.clear();
  buffer.insert(1, 1000, 4, out);  // slot freed, arrival before its deadline
  EXPECT_TRUE(out.empty());
  EXPECT_EQ(buffer.stats().occupancy_end_packets, 2u);
  EXPECT_LE(buffer.stats().occupancy_end_packets, config.capacity_packets);

  buffer.insert(4, 1001, 5, out);  // full again
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kOverflowDropped, 4, 5, 1001, 1);

  const BufferStats& stats = buffer.stats();
  // admitted includes arrivals later dropped for overflow.
  EXPECT_EQ(stats.admitted, 5u);
  EXPECT_EQ(stats.delivered, 1u);
  EXPECT_EQ(stats.overflow_dropped, 2u);
  EXPECT_EQ(stats.late_dropped, 0u);
  EXPECT_EQ(stats.occupancy_peak_packets, 2u);
  EXPECT_LE(stats.occupancy_peak_packets, config.capacity_packets);
  EXPECT_LE(stats.occupancy_end_packets, config.capacity_packets);
}

TEST(JitterBuffer, CapacityAndDrain) {
  const BufferConfig config{100, 1000, 8};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(0, 0, 100, out);
  buffer.insert(4, 10, 104, out);
  buffer.advance(100, out);  // anchor at 0, anchor_time 0, delay 100
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 100, 100, 1);

  out.clear();
  buffer.drain_known(8, 200, out);
  // Drain events are emitted at max(now, own deadline), in sequence order:
  // gap 1..3 expires at deadline(3), seq 4 delivers at deadline(4),
  // trailing 5..7 expires at deadline(7).
  ASSERT_EQ(out.size(), 3u);
  ExpectEvent(out[0], BufferEventKind::kExpiredMissing, 1, 0, 3'000'100, 3);
  ExpectEvent(out[1], BufferEventKind::kDelivered, 4, 104, 4'000'100, 1);
  ExpectEvent(out[2], BufferEventKind::kExpiredMissing, 5, 0, 7'000'100, 3);

  EXPECT_TRUE(buffer.empty());
  EXPECT_EQ(buffer.next_seq(), 8u);
  const BufferStats& stats = buffer.stats();
  EXPECT_EQ(stats.admitted, 2u);
  EXPECT_EQ(stats.delivered, 2u);
  EXPECT_EQ(stats.expired_missing, 6u);
  EXPECT_EQ(stats.late_dropped, 0u);
  EXPECT_EQ(stats.overflow_dropped, 0u);
  EXPECT_EQ(stats.occupancy_peak_packets, 2u);
  EXPECT_EQ(stats.occupancy_integral_packet_ns, 4'000'190u);
  EXPECT_EQ(stats.first_active_ns, 0u);
  EXPECT_EQ(stats.last_active_ns, 4'000'100u);
  EXPECT_EQ(stats.occupancy_end_packets, 0u);
}

TEST(JitterBuffer, WraparoundPlayOrder) {
  struct RunResult {
    std::vector<BufferEvent> events;
    BufferStats stats;
    std::uint32_t next_seq = 0;
    bool empty = false;
  };

  const auto run = [](std::uint32_t base) {
    const BufferConfig config{100, 1000, 8};
    JitterBuffer buffer(config);
    std::vector<BufferEvent> out;
    buffer.insert(static_cast<std::uint32_t>(base + 2), 100, 2, out);
    buffer.insert(static_cast<std::uint32_t>(base + 0), 150, 0, out);
    buffer.insert(static_cast<std::uint32_t>(base + 1), 200, 1, out);
    buffer.insert(static_cast<std::uint32_t>(base + 4), 250, 4, out);
    buffer.advance(4'000'200, out);
    RunResult result;
    result.events = out;
    result.stats = buffer.stats();
    result.next_seq = buffer.next_seq();
    result.empty = buffer.empty();
    return result;
  };

  const RunResult plain = run(1000);
  const RunResult wrapped = run(0xFFFFFFFEu);

  const std::uint32_t expected_offsets[] = {0, 1, 2, 3, 4};
  const BufferEventKind expected_kinds[] = {
      BufferEventKind::kDelivered, BufferEventKind::kDelivered, BufferEventKind::kDelivered,
      BufferEventKind::kExpiredMissing, BufferEventKind::kDelivered};
  const std::uint64_t expected_tokens[] = {0, 1, 2, 0, 4};
  const std::uint64_t expected_times[] = {200, 1'000'200, 2'000'200, 3'000'200, 4'000'200};
  const std::uint64_t expected_counts[] = {1, 1, 1, 1, 1};

  ASSERT_EQ(plain.events.size(), 5u);
  ASSERT_EQ(wrapped.events.size(), 5u);
  for (std::size_t i = 0; i < plain.events.size(); ++i) {
    ExpectEvent(plain.events[i], expected_kinds[i],
                static_cast<std::uint32_t>(1000u + expected_offsets[i]), expected_tokens[i],
                expected_times[i], expected_counts[i]);
    ExpectEvent(wrapped.events[i], expected_kinds[i],
                static_cast<std::uint32_t>(0xFFFFFFFEu + expected_offsets[i]),
                expected_tokens[i], expected_times[i], expected_counts[i]);
    EXPECT_EQ(plain.events[i].token, wrapped.events[i].token);
    EXPECT_EQ(plain.events[i].time_ns, wrapped.events[i].time_ns);
    EXPECT_EQ(plain.events[i].count, wrapped.events[i].count);
  }
  ExpectStatsEqual(plain.stats, wrapped.stats);
  EXPECT_EQ(plain.stats.admitted, 4u);
  EXPECT_EQ(plain.stats.delivered, 4u);
  EXPECT_EQ(plain.stats.expired_missing, 1u);
  EXPECT_EQ(plain.stats.occupancy_peak_packets, 3u);
  EXPECT_EQ(plain.stats.first_active_ns, 100u);
  EXPECT_EQ(plain.stats.last_active_ns, 4'000'200u);
  EXPECT_EQ(plain.stats.occupancy_end_packets, 0u);
  EXPECT_EQ(plain.next_seq, 1005u);
  EXPECT_EQ(wrapped.next_seq, 3u);  // 0xFFFFFFFE + 5 wraps to 3
  EXPECT_TRUE(plain.empty);
  EXPECT_TRUE(wrapped.empty);
}

TEST(JitterBuffer, OccupancyMetrics) {
  const BufferConfig config{100, 1000, 8};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  // Hand-computed occupancy timeline:
  //   t=0..10    occ 0.5? no: occ 1 for 10 ns         -> 10
  //   t=10..20   occ 2 for 10 ns                      -> 20
  //   t=20..100  occ 3 for 80 ns                      -> 240
  //   t=100..1,000,100 occ 2 for 1,000,000 ns         -> 2,000,000
  //   t=1,000,100..2,000,100 occ 1 for 1,000,000 ns   -> 1,000,000
  // Total integral = 3,000,270 packet*ns over [0, 2,000,100].
  buffer.insert(0, 0, 10, out);
  buffer.insert(1, 10, 11, out);
  buffer.insert(2, 20, 12, out);
  buffer.advance(100, out);
  buffer.advance(1'000'100, out);
  buffer.advance(2'000'100, out);

  ASSERT_EQ(out.size(), 3u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 10, 100, 1);
  ExpectEvent(out[1], BufferEventKind::kDelivered, 1, 11, 1'000'100, 1);
  ExpectEvent(out[2], BufferEventKind::kDelivered, 2, 12, 2'000'100, 1);

  const BufferStats& stats = buffer.stats();
  EXPECT_EQ(stats.admitted, 3u);
  EXPECT_EQ(stats.delivered, 3u);
  EXPECT_EQ(stats.expired_missing, 0u);
  EXPECT_EQ(stats.occupancy_peak_packets, 3u);
  EXPECT_EQ(stats.occupancy_integral_packet_ns, 3'000'270u);
  EXPECT_EQ(stats.first_active_ns, 0u);
  EXPECT_EQ(stats.last_active_ns, 2'000'100u);
  EXPECT_EQ(stats.occupancy_end_packets, 0u);
  EXPECT_TRUE(stats.has_active_interval);

  const std::uint64_t active_ns = stats.last_active_ns - stats.first_active_ns;
  ASSERT_EQ(active_ns, 2'000'100u);
  const double mean_occupancy =
      static_cast<double>(stats.occupancy_integral_packet_ns) / static_cast<double>(active_ns);
  EXPECT_NEAR(mean_occupancy, 1.500059997, 1e-9);
}

TEST(JitterBuffer, GiantGapNoPerSequenceLoop) {
  // 1e9 packet slots at 1000 pps = 1e6 ns per slot.
  const BufferConfig config{100, 1000, 8};
  const std::uint64_t base = 1100;  // anchor_time 1000 + delay 100
  const std::uint64_t slot_ns = 1'000'000;
  const std::uint64_t far_deadline = base + 1'000'000'000ULL * slot_ns;

  // never-seen-red: without a known end, idle advance is bounded by the observed
  // frontier (only seq 0 was observed), so no trailing missing sequences are invented.
  {
    JitterBuffer buffer(config);
    std::vector<BufferEvent> out;
    buffer.insert(0, 1000, 1, out);
    buffer.advance(base, out);
    ASSERT_EQ(out.size(), 1u);
    ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 1, base, 1);

    out.clear();
    buffer.advance(far_deadline, out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(buffer.stats().expired_missing, 0u);
    EXPECT_EQ(buffer.next_seq(), 1u);
    EXPECT_TRUE(buffer.empty());
  }

  // With a known end, a giant missing gap still expires as one closed-form batch.
  {
    BufferConfig known_config = config;
    known_config.known_end_sequence_exclusive = 1'000'000'001u;
    JitterBuffer buffer(known_config);
    std::vector<BufferEvent> out;
    buffer.insert(0, 1000, 1, out);
    buffer.advance(base, out);
    ASSERT_EQ(out.size(), 1u);
    ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 1, base, 1);

    out.clear();
    buffer.advance(far_deadline, out);
    ASSERT_EQ(out.size(), 1u);
    // Missing heads 1..1,000,000,000 expire as one closed-form batch.
    ExpectEvent(out[0], BufferEventKind::kExpiredMissing, 1, 0, far_deadline,
                1'000'000'000ULL);
    EXPECT_EQ(buffer.stats().expired_missing, 1'000'000'000ULL);
    EXPECT_EQ(buffer.next_seq(), 1'000'000'001u);
    EXPECT_TRUE(buffer.empty());
  }

  // never-seen-red: a far observed sequence sets the frontier, so the gap before it
  // still expires in one batch and no trailing sequences past it are invented.
  {
    JitterBuffer buffer(config);
    std::vector<BufferEvent> out;
    buffer.insert(0, 1000, 1, out);
    buffer.insert(1'000'000'000u, 1001, 2, out);
    out.clear();
    buffer.advance(far_deadline, out);
    ASSERT_EQ(out.size(), 3u);
    ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 1, base, 1);
    ExpectEvent(out[1], BufferEventKind::kExpiredMissing, 1, 0,
                base + 999'999'999ULL * slot_ns, 999'999'999ULL);
    ExpectEvent(out[2], BufferEventKind::kDelivered, 1'000'000'000u, 2, far_deadline, 1);
    EXPECT_EQ(buffer.stats().expired_missing, 999'999'999ULL);
    EXPECT_EQ(buffer.next_seq(), 1'000'000'001u);
    EXPECT_TRUE(buffer.empty());
  }
}

TEST(JitterBuffer, DrainDoesNotInventBeyondKnownEnd) {
  const BufferConfig config{100, 1000, 8};

  {
    // Regression: drain_known must not call unbounded advance(now), which would
    // deliver seq 1 and then invent trailing missing sequences 2..9 as expired.
    JitterBuffer buffer(config);
    std::vector<BufferEvent> out;
    buffer.insert(0, 0, 0, out);
    buffer.insert(1, 0, 1, out);
    buffer.advance(100, out);
    ASSERT_EQ(out.size(), 1u);
    ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 0, 100, 1);

    out.clear();
    buffer.drain_known(2, 10'000'000, out);
    ASSERT_EQ(out.size(), 1u);
    ExpectEvent(out[0], BufferEventKind::kDelivered, 1, 1, 10'000'000, 1);
    EXPECT_EQ(buffer.stats().expired_missing, 0u);
    EXPECT_EQ(buffer.stats().delivered, 2u);
    EXPECT_EQ(buffer.next_seq(), 2u);
    EXPECT_EQ(buffer.stats().occupancy_end_packets, 0u);
    EXPECT_EQ(buffer.stats().last_active_ns, 10'000'000u);
    EXPECT_TRUE(buffer.empty());
  }

  {
    // Real trailing missing sequences within [anchor, end) still expire, but only
    // through end - 1 (2..3), never past it.
    JitterBuffer buffer(config);
    std::vector<BufferEvent> out;
    buffer.insert(0, 0, 0, out);
    buffer.insert(1, 0, 1, out);
    buffer.advance(100, out);
    ASSERT_EQ(out.size(), 1u);

    out.clear();
    buffer.drain_known(4, 10'000'000, out);
    ASSERT_EQ(out.size(), 2u);
    ExpectEvent(out[0], BufferEventKind::kDelivered, 1, 1, 10'000'000, 1);
    ExpectEvent(out[1], BufferEventKind::kExpiredMissing, 2, 0, 10'000'000, 2);
    EXPECT_EQ(buffer.stats().expired_missing, 2u);
    EXPECT_EQ(buffer.stats().delivered, 2u);
    EXPECT_EQ(buffer.next_seq(), 4u);
    EXPECT_EQ(buffer.stats().occupancy_end_packets, 0u);
    EXPECT_EQ(buffer.stats().last_active_ns, 10'000'000u);
    EXPECT_TRUE(buffer.empty());
  }
}

TEST(JitterBuffer, InvalidConfigAndDeadlineFormula) {
  EXPECT_THROW(JitterBuffer(BufferConfig{0, 1000, 8}), std::invalid_argument);
  EXPECT_THROW(JitterBuffer(BufferConfig{1, 0, 8}), std::invalid_argument);
  EXPECT_THROW(JitterBuffer(BufferConfig{1, 100001, 8}), std::invalid_argument);
  EXPECT_THROW(JitterBuffer(BufferConfig{1, 1000, 0}), std::invalid_argument);
  EXPECT_NO_THROW(JitterBuffer(BufferConfig{1, 1, 1}));
  EXPECT_NO_THROW(JitterBuffer(BufferConfig{1, 100000, 1}));

  EXPECT_EQ(buffer_deadline_ns(1000, 50, 3, 4), 1'333'334'383u);
  EXPECT_EQ(buffer_deadline_ns(1000, 50, 3, 0), 1050u);
  EXPECT_THROW(buffer_deadline_ns(0, 0, 0, 0), std::invalid_argument);
  EXPECT_THROW(buffer_deadline_ns(0, 0, 100001, 0), std::invalid_argument);
  EXPECT_NO_THROW(buffer_deadline_ns(0, 0, 100000, 0));
}

TEST(JitterBuffer, ArrivalAtExactDeadlineIsLate) {
  // never-seen-red: deadlines are processed before arrivals at equal timestamps, so an
  // arrival at t_recv == its deadline is late, never admitted.
  const BufferConfig config{100, 1000, 8};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(0, 0, 0, out);
  buffer.insert(2, 0, 2, out);
  buffer.advance(100, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 0, 100, 1);
  EXPECT_EQ(buffer.next_seq(), 1u);

  // seq 1 arrives exactly at its own deadline (100 + 1,000,000): deadline processing
  // expires the missing head first, then the arrival is late.
  out.clear();
  buffer.insert(1, 1'000'100, 1, out);
  ASSERT_EQ(out.size(), 2u);
  ExpectEvent(out[0], BufferEventKind::kExpiredMissing, 1, 0, 1'000'100, 1);
  ExpectEvent(out[1], BufferEventKind::kLateDropped, 1, 1, 1'000'100, 1);
  EXPECT_EQ(buffer.stats().late_dropped, 1u);
  EXPECT_EQ(buffer.stats().expired_missing, 1u);
  EXPECT_EQ(buffer.next_seq(), 2u);

  out.clear();
  buffer.advance(2'000'100, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 2, 2, 2'000'100, 1);

  const BufferStats& stats = buffer.stats();
  EXPECT_EQ(stats.admitted, 3u);
  EXPECT_EQ(stats.delivered, 2u);
  EXPECT_EQ(stats.late_dropped, 1u);
  EXPECT_EQ(stats.expired_missing, 1u);
  EXPECT_TRUE(buffer.empty());
}

TEST(JitterBuffer, AheadArrivalAtExactDeadlineIsLate) {
  // never-seen-red: an ahead arrival exactly at its own deadline is rejected even when
  // it is beyond the current observed frontier (which cannot expire it first).
  const BufferConfig config{100, 1000, 8};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(0, 0, 0, out);
  buffer.advance(100, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 0, 100, 1);

  // deadline(5) = 100 + 5,000,000 = 5,000,100.
  out.clear();
  buffer.insert(5, 5'000'100, 5, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kLateDropped, 5, 5, 5'000'100, 1);
  EXPECT_EQ(buffer.stats().expired_missing, 0u);
  EXPECT_EQ(buffer.stats().late_dropped, 1u);
  EXPECT_EQ(buffer.next_seq(), 1u);
  EXPECT_TRUE(buffer.empty());
}

TEST(JitterBuffer, ArrivalAtExactAnchorReleaseExcludedFromAnchor) {
  // never-seen-red: initial playout window is half-open [first_arrival, release).
  // An arrival exactly at the release instant is not part of anchor selection.
  const BufferConfig config{100, 1000, 8};
  {
    JitterBuffer buffer(config);
    std::vector<BufferEvent> out;

    buffer.insert(10, 0, 10, out);
    EXPECT_FALSE(buffer.anchored());
    EXPECT_TRUE(out.empty());

    // Arrival exactly at the anchor release time (0 + 100): advance anchors on seq 10
    // and delivers it first; lower seq 9 is then late and cannot become the anchor.
    buffer.insert(9, 100, 9, out);
    ASSERT_EQ(out.size(), 2u);
    ExpectEvent(out[0], BufferEventKind::kDelivered, 10, 10, 100, 1);
    ExpectEvent(out[1], BufferEventKind::kLateDropped, 9, 9, 100, 1);
    EXPECT_TRUE(buffer.anchored());
    EXPECT_EQ(buffer.anchor_seq(), 10u);
    EXPECT_EQ(buffer.next_seq(), 11u);
    EXPECT_EQ(buffer.anchor_time_ns(), 0u);

    const BufferStats& stats = buffer.stats();
    EXPECT_EQ(stats.admitted, 2u);
    EXPECT_EQ(stats.delivered, 1u);
    EXPECT_EQ(stats.late_dropped, 1u);
    EXPECT_EQ(stats.expired_missing, 0u);
    EXPECT_TRUE(buffer.empty());
  }
  {
    JitterBuffer buffer(config);
    std::vector<BufferEvent> out;

    buffer.insert(10, 0, 10, out);
    // Ahead arrival at the release instant is excluded from anchor selection but is
    // still admitted relative to the existing anchor.
    buffer.insert(12, 100, 12, out);
    ASSERT_EQ(out.size(), 1u);
    ExpectEvent(out[0], BufferEventKind::kDelivered, 10, 10, 100, 1);
    EXPECT_EQ(buffer.anchor_seq(), 10u);
    EXPECT_EQ(buffer.next_seq(), 11u);
    EXPECT_TRUE(buffer.anchored());

    out.clear();
    buffer.advance(2'000'100, out);
    ASSERT_EQ(out.size(), 2u);
    // Seq 11 was never observed and lies inside the frontier set by seq 12.
    ExpectEvent(out[0], BufferEventKind::kExpiredMissing, 11, 0, 1'000'100, 1);
    ExpectEvent(out[1], BufferEventKind::kDelivered, 12, 12, 2'000'100, 1);
    EXPECT_EQ(buffer.stats().late_dropped, 0u);
    EXPECT_TRUE(buffer.empty());
  }
}

TEST(JitterBuffer, UnanchoredArrivalAfterReleaseCannotJoinAnchor) {
  // At 100,000 pps each slot is 10,000 ns: deadline(5) = 100 + 50,000 = 50,100.
  const BufferConfig config{100, 100000, 8};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(0, 0, 100, out);
  EXPECT_FALSE(buffer.anchored());
  EXPECT_TRUE(out.empty());

  // never-seen-red: arrives strictly after anchor release (100) and after its own
  // deadline (50,100). It must not join anchor selection or be delivered at a deadline
  // preceding arrival, and because it is rejected the observed frontier stays at 0,
  // so the missing gap 1..4 is not invented.
  buffer.insert(5, 60'000, 105, out);
  ASSERT_EQ(out.size(), 2u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 100, 100, 1);
  ExpectEvent(out[1], BufferEventKind::kLateDropped, 5, 105, 60'000, 1);
  EXPECT_TRUE(buffer.anchored());
  EXPECT_EQ(buffer.anchor_seq(), 0u);
  EXPECT_EQ(buffer.next_seq(), 1u);
  EXPECT_TRUE(buffer.empty());

  const BufferStats& stats = buffer.stats();
  EXPECT_EQ(stats.admitted, 2u);
  EXPECT_EQ(stats.delivered, 1u);
  EXPECT_EQ(stats.late_dropped, 1u);
  EXPECT_EQ(stats.overflow_dropped, 0u);
  EXPECT_EQ(stats.expired_missing, 0u);
  EXPECT_EQ(stats.occupancy_end_packets, 0u);
  EXPECT_EQ(stats.admitted, stats.delivered + stats.late_dropped +
                               stats.overflow_dropped +
                               stats.occupancy_end_packets);
  // First emptying release froze the mean interval at t=100.
  EXPECT_EQ(stats.first_active_ns, 0u);
  EXPECT_EQ(stats.last_active_ns, 100u);
}

TEST(JitterBuffer, OccupancyFirstIntervalFrozenAfterEmpty) {
  // never-seen-red: occupancy mean interval runs from first admission to the first
  // emptying release; later refills update peak/current/end but not integral/first/last.
  const BufferConfig config{100, 1000, 8};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(0, 0, 0, out);
  buffer.advance(100, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 0, 100, 1);

  const BufferStats& stats = buffer.stats();
  EXPECT_TRUE(stats.has_active_interval);
  EXPECT_EQ(stats.first_active_ns, 0u);
  EXPECT_EQ(stats.last_active_ns, 100u);
  EXPECT_EQ(stats.occupancy_integral_packet_ns, 100u);
  EXPECT_EQ(stats.occupancy_peak_packets, 1u);
  EXPECT_EQ(stats.occupancy_end_packets, 0u);

  // Refill with the next two sequences after the buffer emptied.
  out.clear();
  buffer.insert(1, 200, 1, out);
  buffer.insert(2, 300, 2, out);
  EXPECT_TRUE(out.empty());
  EXPECT_EQ(stats.occupancy_peak_packets, 2u);
  EXPECT_EQ(stats.occupancy_end_packets, 2u);

  out.clear();
  buffer.advance(2'000'100, out);
  ASSERT_EQ(out.size(), 2u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 1, 1, 1'000'100, 1);
  ExpectEvent(out[1], BufferEventKind::kDelivered, 2, 2, 2'000'100, 1);

  // Frozen mean interval: integral, first, and last did not change after refill.
  EXPECT_EQ(stats.occupancy_integral_packet_ns, 100u);
  EXPECT_EQ(stats.first_active_ns, 0u);
  EXPECT_EQ(stats.last_active_ns, 100u);
  EXPECT_EQ(stats.occupancy_peak_packets, 2u);
  EXPECT_EQ(stats.occupancy_end_packets, 0u);
  EXPECT_TRUE(buffer.empty());
}

TEST(JitterBuffer, RejectedPreAnchorArrivalsDoNotCorruptPending) {
  // never-seen-red: rejected arrivals before anchoring leave pending untouched.
  const BufferConfig config{100, 1000, 2};
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  buffer.insert(0, 0, 0, out);
  EXPECT_FALSE(buffer.anchored());
  // Duplicate pending sequence is rejected.
  buffer.insert(0, 10, 99, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kLateDropped, 0, 99, 10, 1);
  // Second unique pending packet fills capacity.
  buffer.insert(1, 20, 1, out);
  EXPECT_EQ(out.size(), 1u);
  // Third unique packet overflows and is rejected.
  buffer.insert(2, 30, 2, out);
  ASSERT_EQ(out.size(), 2u);
  ExpectEvent(out[1], BufferEventKind::kOverflowDropped, 2, 2, 30, 1);
  EXPECT_FALSE(buffer.anchored());
  EXPECT_EQ(buffer.stats().occupancy_end_packets, 2u);

  out.clear();
  buffer.advance(100, out);
  ASSERT_EQ(out.size(), 1u);
  ExpectEvent(out[0], BufferEventKind::kDelivered, 0, 0, 100, 1);
  EXPECT_TRUE(buffer.anchored());
  EXPECT_EQ(buffer.anchor_seq(), 0u);
  EXPECT_EQ(buffer.next_seq(), 1u);
  EXPECT_EQ(buffer.stats().admitted, 4u);
  EXPECT_EQ(buffer.stats().late_dropped, 1u);
  EXPECT_EQ(buffer.stats().overflow_dropped, 1u);
}

TEST(JitterBuffer, KnownEndCapsAdvanceExpiry) {
  BufferConfig config{100, 1000, 32};
  config.known_end_sequence_exclusive = 10;
  JitterBuffer buffer(config);
  std::vector<BufferEvent> out;

  // Offered range [0, 10): all packets except the last offered sequence 9 arrive.
  for (std::uint32_t sequence = 0; sequence < 9; ++sequence) {
    buffer.insert(sequence, 0, 1000 + sequence, out);
  }
  EXPECT_TRUE(out.empty());

  out.clear();
  buffer.advance(20'000'000, out);
  ASSERT_EQ(out.size(), 10u);
  for (std::uint32_t index = 0; index < 9; ++index) {
    ExpectEvent(out[index], BufferEventKind::kDelivered, index, 1000 + index,
                100 + static_cast<std::uint64_t>(index) * 1'000'000ULL, 1);
  }
  // Only missing seq 9 expires; without the known-end cap seqs 9..19 would expire.
  ExpectEvent(out[9], BufferEventKind::kExpiredMissing, 9, 0, 9'000'100, 1);
  EXPECT_EQ(buffer.stats().expired_missing, 1u);
  EXPECT_EQ(buffer.next_seq(), 10u);

  // drain_known after the known end must not invent seqs 10..19.
  out.clear();
  buffer.drain_known(10, 20'000'000, out);
  EXPECT_TRUE(out.empty());
  EXPECT_EQ(buffer.stats().expired_missing, 1u);
  EXPECT_EQ(buffer.next_seq(), 10u);
  EXPECT_TRUE(buffer.empty());
}
