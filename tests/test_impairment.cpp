#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "jitterlab/impairment.hpp"

namespace {

using jitterlab::build_plan;
using jitterlab::DropKind;
using jitterlab::draw;
using jitterlab::ImpairmentParams;
using jitterlab::ImpairmentPlan;
using jitterlab::PlannedPacket;
using jitterlab::planned_release_order;
using jitterlab::Purpose;

void expect_plans_equal(const ImpairmentPlan& a, const ImpairmentPlan& b) {
  EXPECT_EQ(a.seed, b.seed);
  EXPECT_EQ(a.offered, b.offered);
  EXPECT_EQ(a.planned_loss_drops, b.planned_loss_drops);
  EXPECT_EQ(a.planned_burst_drops, b.planned_burst_drops);
  EXPECT_EQ(a.surviving, b.surviving);

  ASSERT_EQ(a.packets.size(), b.packets.size());
  for (std::size_t i = 0; i < a.packets.size(); ++i) {
    EXPECT_EQ(a.packets[i].sequence, b.packets[i].sequence);
    EXPECT_EQ(a.packets[i].slot_offset_ns, b.packets[i].slot_offset_ns);
    EXPECT_EQ(a.packets[i].drop, b.packets[i].drop);
    EXPECT_EQ(a.packets[i].jitter_ns, b.packets[i].jitter_ns);
    EXPECT_EQ(a.packets[i].due_offset_ns, b.packets[i].due_offset_ns);
    EXPECT_EQ(a.packets[i].reorder_delayed, b.packets[i].reorder_delayed);
  }

  ASSERT_EQ(a.reorder_pairs.size(), b.reorder_pairs.size());
  for (std::size_t i = 0; i < a.reorder_pairs.size(); ++i) {
    EXPECT_EQ(a.reorder_pairs[i].first, b.reorder_pairs[i].first);
    EXPECT_EQ(a.reorder_pairs[i].second, b.reorder_pairs[i].second);
  }
}

std::uint32_t seq_of(const PlannedPacket& packet) { return packet.sequence; }

}  // namespace

TEST(Rng, GoldenDraws) {
  // Expected values computed independently from IMPAIRMENT.md section 4.
  EXPECT_EQ(jitterlab::splitmix64(0), 16294208416658607535ULL);
  EXPECT_EQ(jitterlab::splitmix64(1), 10451216379200822465ULL);

  EXPECT_EQ(draw(1, Purpose::kLoss, 0), 13272591178938020533ULL);
  EXPECT_EQ(draw(1, Purpose::kBurst, 0), 5977100504714973352ULL);
  EXPECT_EQ(draw(1, Purpose::kJitter, 0), 5959270612845719302ULL);
  EXPECT_EQ(draw(1, Purpose::kReorder, 0), 3218633225170185991ULL);
  EXPECT_EQ(draw(1, Purpose::kLoss, 1), 15531872402816735194ULL);
  EXPECT_EQ(draw(42, Purpose::kLoss, 0), 7252481376422583655ULL);
  EXPECT_EQ(draw(42, Purpose::kJitter, 7), 1805169798740680089ULL);
  EXPECT_EQ(draw(0, Purpose::kBurst, 0), 3063610478055716138ULL);
  EXPECT_EQ(draw(0x123456789abcdef0ULL, Purpose::kReorder, 99), 5659231744965612783ULL);
  EXPECT_EQ(draw(1, Purpose::kJitter, 999), 16503717937410410161ULL);

  // Basis-point and jitter modulo mappings.
  EXPECT_EQ(draw(1, Purpose::kLoss, 0) % 10000ULL, 533ULL);
  EXPECT_EQ(draw(1, Purpose::kReorder, 0) % 10000ULL, 5991ULL);
  EXPECT_EQ(draw(1, Purpose::kJitter, 0) % 101ULL, 71ULL);
}

TEST(Rng, PurposeSeparation) {
  const std::uint64_t seeds[] = {0ULL, 1ULL, 42ULL, 0xdeadbeefULL};
  for (const std::uint64_t seed : seeds) {
    for (std::uint64_t i = 0; i < 10; ++i) {
      const std::uint64_t loss = draw(seed, Purpose::kLoss, i);
      const std::uint64_t burst = draw(seed, Purpose::kBurst, i);
      const std::uint64_t jitter = draw(seed, Purpose::kJitter, i);
      const std::uint64_t reorder = draw(seed, Purpose::kReorder, i);

      EXPECT_NE(loss, burst);
      EXPECT_NE(loss, jitter);
      EXPECT_NE(loss, reorder);
      EXPECT_NE(burst, jitter);
      EXPECT_NE(burst, reorder);
      EXPECT_NE(jitter, reorder);

      // Drawing another purpose does not perturb a later draw (no shared stream).
      (void)draw(seed, Purpose::kJitter, i);
      EXPECT_EQ(draw(seed, Purpose::kLoss, i), loss);
      EXPECT_EQ(draw(seed, Purpose::kBurst, i), burst);
      EXPECT_EQ(draw(seed, Purpose::kReorder, i), reorder);
      EXPECT_EQ(draw(seed, Purpose::kJitter, i), jitter);
    }
  }
}

TEST(Impairment, SlotsUseIntegerTime) {
  const std::uint64_t start = 1000;
  const std::uint64_t expected[] = {
      1000ULL,        333334333ULL,  666667666ULL,  1000001000ULL,
      1333334333ULL,  1666667666ULL, 2000001000ULL,
  };

  for (std::uint64_t i = 0; i < 7; ++i) {
    EXPECT_EQ(jitterlab::offer_slot_ns(start, i, 3), expected[i]);
    EXPECT_EQ(jitterlab::offer_slot_offset_ns(i, 3), expected[i] - start);
  }

  ImpairmentParams params;
  params.seed = 7;
  params.rate_pps = 3;
  const ImpairmentPlan plan = build_plan(params, 7);
  ASSERT_EQ(plan.packets.size(), 7u);
  for (std::size_t i = 0; i < plan.packets.size(); ++i) {
    EXPECT_EQ(plan.packets[i].slot_offset_ns, expected[i] - start);
  }
  EXPECT_EQ(plan.packets[6].slot_offset_ns - plan.packets[0].slot_offset_ns,
            2000000000ULL);
}

TEST(Impairment, LossBoundaries) {
  ImpairmentParams zero;
  zero.seed = 1;
  zero.rate_pps = 1000;
  const ImpairmentPlan none = build_plan(zero, 100);
  EXPECT_EQ(none.surviving, 100u);
  EXPECT_EQ(none.planned_loss_drops, 0u);
  EXPECT_EQ(none.planned_burst_drops, 0u);
  for (const PlannedPacket& packet : none.packets) {
    EXPECT_TRUE(packet.survives());
    EXPECT_EQ(packet.drop, DropKind::kNone);
  }

  ImpairmentParams all;
  all.seed = 1;
  all.loss_bp = 10000;
  all.rate_pps = 1000;
  const ImpairmentPlan dropped = build_plan(all, 5);
  EXPECT_EQ(dropped.surviving, 0u);
  EXPECT_EQ(dropped.planned_loss_drops, 5u);
  EXPECT_EQ(dropped.planned_burst_drops, 0u);
  for (const PlannedPacket& packet : dropped.packets) {
    EXPECT_EQ(packet.drop, DropKind::kLoss);
    EXPECT_EQ(packet.jitter_ns, 0u);
    EXPECT_EQ(packet.due_offset_ns, packet.slot_offset_ns);
  }

  // Hand replay with seed 1 and loss_bp 1000: LOSS draws % 10000 are
  // 533, 5194, 981, 549, 3550, 2207, 7937, 2552, 9648, 8217, 38, 8160.
  ImpairmentParams hand;
  hand.seed = 1;
  hand.loss_bp = 1000;
  hand.rate_pps = 1000;
  const ImpairmentPlan replayed = build_plan(hand, 12);
  const std::uint32_t expected_dropped[] = {0, 2, 3, 10};
  std::vector<std::uint32_t> actual_dropped;
  for (const PlannedPacket& packet : replayed.packets) {
    if (packet.drop == DropKind::kLoss) {
      actual_dropped.push_back(seq_of(packet));
      EXPECT_EQ(packet.jitter_ns, 0u);
      EXPECT_EQ(packet.due_offset_ns, packet.slot_offset_ns);
    } else {
      EXPECT_TRUE(packet.survives());
    }
  }
  ASSERT_EQ(actual_dropped.size(), 4u);
  for (std::size_t i = 0; i < 4; ++i) {
    EXPECT_EQ(actual_dropped[i], expected_dropped[i]);
  }
  EXPECT_EQ(replayed.planned_loss_drops, 4u);
  EXPECT_EQ(replayed.planned_burst_drops, 0u);
  EXPECT_EQ(replayed.surviving, 8u);
}

TEST(Impairment, FixedBurstExactLength) {
  // Seed 42: BURST draws % 10000: 3003, 8578, 1880, 3554, 9260, 7774, 5879,
  // 8336, 6818, 3103. LOSS draws % 10000: 3655, 9343, 2459, 5304, 804, 3089,
  // 5796, 5579, 5123, 1188.
  // i0 triggers a 3-packet burst (0,1,2). At i2 both BURST (1880) and LOSS
  // (2459) would trigger, but the active burst takes precedence and neither
  // draw is used, so it is counted only as burst. Independent loss then hits
  // 4, 5, 9; packets 3, 6, 7, 8 survive.
  ImpairmentParams params;
  params.seed = 42;
  params.burst_loss_bp = 3100;
  params.burst_length = 3;
  params.loss_bp = 5000;
  params.rate_pps = 1000;
  const ImpairmentPlan plan = build_plan(params, 10);

  const DropKind expected[] = {
      DropKind::kBurst, DropKind::kBurst, DropKind::kBurst, DropKind::kNone,
      DropKind::kLoss,  DropKind::kLoss,  DropKind::kNone,  DropKind::kNone,
      DropKind::kNone,  DropKind::kLoss,
  };
  ASSERT_EQ(plan.packets.size(), 10u);
  for (std::size_t i = 0; i < plan.packets.size(); ++i) {
    EXPECT_EQ(plan.packets[i].drop, expected[i]);
    if (plan.packets[i].drop != DropKind::kNone) {
      EXPECT_EQ(plan.packets[i].jitter_ns, 0u);
      EXPECT_EQ(plan.packets[i].due_offset_ns, plan.packets[i].slot_offset_ns);
    }
  }
  EXPECT_EQ(plan.planned_burst_drops, 3u);
  EXPECT_EQ(plan.planned_loss_drops, 3u);
  EXPECT_EQ(plan.surviving, 4u);
  EXPECT_EQ(plan.planned_burst_drops + plan.planned_loss_drops + plan.surviving,
            plan.offered);
}

TEST(Impairment, BurstFullTriggerAndPrecedence) {
  ImpairmentParams params;
  params.seed = 42;
  params.burst_loss_bp = 10000;
  params.burst_length = 2;
  params.loss_bp = 10000;
  params.rate_pps = 1000;
  const ImpairmentPlan plan = build_plan(params, 5);

  // Triggers at 0, 2, 4; carried at 1, 3.
  for (const PlannedPacket& packet : plan.packets) {
    EXPECT_EQ(packet.drop, DropKind::kBurst);
    EXPECT_EQ(packet.jitter_ns, 0u);
    EXPECT_EQ(packet.due_offset_ns, packet.slot_offset_ns);
  }
  EXPECT_EQ(plan.planned_burst_drops, 5u);
  EXPECT_EQ(plan.planned_loss_drops, 0u);
  EXPECT_EQ(plan.surviving, 0u);
}

TEST(Impairment, JitterOneSided) {
  ImpairmentParams no_jitter;
  no_jitter.seed = 1;
  no_jitter.rate_pps = 1000;
  no_jitter.delay_ns = 5000000ULL;
  no_jitter.jitter_ns = 0;
  const ImpairmentPlan zero = build_plan(no_jitter, 5);
  ASSERT_EQ(zero.packets.size(), 5u);
  for (const PlannedPacket& packet : zero.packets) {
    EXPECT_TRUE(packet.survives());
    EXPECT_EQ(packet.jitter_ns, 0u);
    EXPECT_EQ(packet.due_offset_ns, packet.slot_offset_ns + no_jitter.delay_ns);
  }

  // JITTER draws % 10000 for seed 1: 9302, 4192, 7520, 3951, 5039, 5840,
  // 7026, 3821. Modulo (10,000,000 + 1) gives the offsets below.
  ImpairmentParams jitter;
  jitter.seed = 1;
  jitter.rate_pps = 1000;
  jitter.delay_ns = 2000000ULL;
  jitter.jitter_ns = 10000000ULL;
  const ImpairmentPlan plan = build_plan(jitter, 8);
  const std::uint64_t expected_jitter[] = {
      8717611ULL, 8773379ULL, 2875312ULL, 8296350ULL,
      2754417ULL, 4574952ULL, 7329510ULL, 4206492ULL,
  };
  ASSERT_EQ(plan.packets.size(), 8u);
  for (std::size_t i = 0; i < plan.packets.size(); ++i) {
    const PlannedPacket& packet = plan.packets[i];
    EXPECT_TRUE(packet.survives());
    EXPECT_EQ(packet.jitter_ns, expected_jitter[i]);
    EXPECT_LE(packet.jitter_ns, jitter.jitter_ns);
    EXPECT_EQ(packet.due_offset_ns,
              packet.slot_offset_ns + jitter.delay_ns + expected_jitter[i]);
  }
  EXPECT_EQ(plan.surviving, 8u);
}

TEST(Impairment, ReorderPairInversion) {
  // All pairs trigger: (0,1) and (2,3) with J = 0.
  ImpairmentParams all;
  all.seed = 1;
  all.rate_pps = 1000;
  all.reorder_bp = 10000;
  const ImpairmentPlan forced = build_plan(all, 4);
  ASSERT_EQ(forced.reorder_pairs.size(), 2u);
  EXPECT_EQ(forced.reorder_pairs[0].first, 0u);
  EXPECT_EQ(forced.reorder_pairs[0].second, 1u);
  EXPECT_EQ(forced.reorder_pairs[1].first, 2u);
  EXPECT_EQ(forced.reorder_pairs[1].second, 3u);
  EXPECT_EQ(forced.packets[0].due_offset_ns, 1000001ULL);
  EXPECT_EQ(forced.packets[1].due_offset_ns, 1000000ULL);
  EXPECT_EQ(forced.packets[2].due_offset_ns, 3000001ULL);
  EXPECT_EQ(forced.packets[3].due_offset_ns, 3000000ULL);
  EXPECT_TRUE(forced.packets[0].reorder_delayed);
  EXPECT_FALSE(forced.packets[1].reorder_delayed);
  EXPECT_TRUE(forced.packets[2].reorder_delayed);
  EXPECT_FALSE(forced.packets[3].reorder_delayed);
  const std::uint32_t forced_order[] = {1, 0, 3, 2};
  EXPECT_EQ(planned_release_order(forced),
            std::vector<std::uint32_t>(std::begin(forced_order), std::end(forced_order)));

  // Reorder disabled: no inversions and due times equal slots.
  ImpairmentParams none;
  none.seed = 1;
  none.rate_pps = 1000;
  none.reorder_bp = 0;
  const ImpairmentPlan plain = build_plan(none, 4);
  EXPECT_TRUE(plain.reorder_pairs.empty());
  for (std::size_t i = 0; i < plain.packets.size(); ++i) {
    EXPECT_FALSE(plain.packets[i].reorder_delayed);
    EXPECT_EQ(plain.packets[i].due_offset_ns, i * 1000000ULL);
  }
  const std::uint32_t plain_order[] = {0, 1, 2, 3};
  EXPECT_EQ(planned_release_order(plain),
            std::vector<std::uint32_t>(std::begin(plain_order), std::end(plain_order)));

  // Seed 1 REORDER draws % 10000: ordinal 0 -> 5991, ordinal 2 -> 7011, ordinal
  // 3 -> 436. Pair (0,1) triggers at reorder_bp 6000; pair (2,3) does not;
  // survivor 4 is unpaired. Using the first packet's offered ordinal (0, 2)
  // rather than the second's (1, 3) selects exactly (0,1).
  ImpairmentParams partial;
  partial.seed = 1;
  partial.rate_pps = 1000;
  partial.reorder_bp = 6000;
  const ImpairmentPlan mixed = build_plan(partial, 5);
  ASSERT_EQ(mixed.reorder_pairs.size(), 1u);
  EXPECT_EQ(mixed.reorder_pairs[0].first, 0u);
  EXPECT_EQ(mixed.reorder_pairs[0].second, 1u);
  EXPECT_TRUE(mixed.packets[0].reorder_delayed);
  EXPECT_FALSE(mixed.packets[1].reorder_delayed);
  EXPECT_FALSE(mixed.packets[2].reorder_delayed);
  EXPECT_FALSE(mixed.packets[3].reorder_delayed);
  EXPECT_FALSE(mixed.packets[4].reorder_delayed);
  EXPECT_EQ(mixed.packets[0].due_offset_ns, 1000001ULL);
  EXPECT_EQ(mixed.packets[1].due_offset_ns, 1000000ULL);
  EXPECT_EQ(mixed.packets[2].due_offset_ns, 2000000ULL);
  EXPECT_EQ(mixed.packets[3].due_offset_ns, 3000000ULL);
  EXPECT_EQ(mixed.packets[4].due_offset_ns, 4000000ULL);
  const std::uint32_t mixed_order[] = {1, 0, 2, 3, 4};
  EXPECT_EQ(planned_release_order(mixed),
            std::vector<std::uint32_t>(std::begin(mixed_order), std::end(mixed_order)));
}

TEST(Impairment, SameSeedSamePlan) {
  ImpairmentParams params;
  params.seed = 987654321ULL;
  params.loss_bp = 700;
  params.burst_loss_bp = 1200;
  params.burst_length = 4;
  params.delay_ns = 3000000ULL;
  params.jitter_ns = 5000000ULL;
  params.reorder_bp = 2500;
  params.rate_pps = 500;

  const ImpairmentPlan first = build_plan(params, 60);
  const ImpairmentPlan second = build_plan(params, 60);
  EXPECT_EQ(first.seed, params.seed);
  EXPECT_EQ(first.offered, 60u);
  ASSERT_EQ(first.packets.size(), 60u);
  expect_plans_equal(first, second);
}

TEST(Impairment, JitterConfigDoesNotChangeLossOrBurst) {
  ImpairmentParams base;
  base.seed = 42;
  base.loss_bp = 5000;
  base.burst_loss_bp = 3100;
  base.burst_length = 3;
  base.delay_ns = 1000000ULL;
  base.reorder_bp = 4000;
  base.rate_pps = 1000;
  base.jitter_ns = 0;

  ImpairmentParams with_jitter = base;
  with_jitter.jitter_ns = 25000000ULL;

  const ImpairmentPlan plain = build_plan(base, 20);
  const ImpairmentPlan jittered = build_plan(with_jitter, 20);

  ASSERT_EQ(plain.packets.size(), jittered.packets.size());
  bool any_jitter_changed = false;
  for (std::size_t i = 0; i < plain.packets.size(); ++i) {
    EXPECT_EQ(plain.packets[i].drop, jittered.packets[i].drop);
    EXPECT_EQ(plain.packets[i].slot_offset_ns, jittered.packets[i].slot_offset_ns);
    if (plain.packets[i].jitter_ns != jittered.packets[i].jitter_ns) {
      any_jitter_changed = true;
    }
  }
  EXPECT_TRUE(any_jitter_changed);
  EXPECT_EQ(plain.planned_loss_drops, jittered.planned_loss_drops);
  EXPECT_EQ(plain.planned_burst_drops, jittered.planned_burst_drops);
  EXPECT_EQ(plain.surviving, jittered.surviving);

  ASSERT_EQ(plain.reorder_pairs.size(), jittered.reorder_pairs.size());
  for (std::size_t i = 0; i < plain.reorder_pairs.size(); ++i) {
    EXPECT_EQ(plain.reorder_pairs[i].first, jittered.reorder_pairs[i].first);
    EXPECT_EQ(plain.reorder_pairs[i].second, jittered.reorder_pairs[i].second);
  }
}

TEST(Impairment, ReorderConfigDoesNotChangeJitterOrLoss) {
  ImpairmentParams base;
  base.seed = 42;
  base.loss_bp = 500;
  base.burst_loss_bp = 800;
  base.burst_length = 2;
  base.delay_ns = 1500000ULL;
  base.jitter_ns = 3000000ULL;
  base.reorder_bp = 0;
  base.rate_pps = 1000;

  ImpairmentParams with_reorder = base;
  with_reorder.reorder_bp = 10000;

  const ImpairmentPlan plain = build_plan(base, 30);
  const ImpairmentPlan mixed = build_plan(with_reorder, 30);
  ASSERT_EQ(plain.packets.size(), mixed.packets.size());
  ASSERT_EQ(mixed.reorder_pairs.size(), mixed.surviving / 2);
  EXPECT_GT(mixed.reorder_pairs.size(), 0u);
  EXPECT_TRUE(plain.reorder_pairs.empty());

  std::vector<std::uint64_t> base_due(plain.packets.size());
  for (std::size_t i = 0; i < plain.packets.size(); ++i) {
    EXPECT_EQ(plain.packets[i].drop, mixed.packets[i].drop);
    EXPECT_EQ(plain.packets[i].slot_offset_ns, mixed.packets[i].slot_offset_ns);
    EXPECT_EQ(plain.packets[i].jitter_ns, mixed.packets[i].jitter_ns);
    if (plain.packets[i].survives()) {
      base_due[i] = plain.packets[i].slot_offset_ns + base.delay_ns +
                    plain.packets[i].jitter_ns;
      EXPECT_EQ(plain.packets[i].due_offset_ns, base_due[i]);
    }
  }
  EXPECT_EQ(plain.planned_loss_drops, mixed.planned_loss_drops);
  EXPECT_EQ(plain.planned_burst_drops, mixed.planned_burst_drops);
  EXPECT_EQ(plain.surviving, mixed.surviving);

  // Reorder only raises the earlier packet's due time to max(a, b) + 1.
  std::vector<bool> delayed(plain.packets.size(), false);
  for (const jitterlab::ReorderPair& pair : mixed.reorder_pairs) {
    const std::size_t a = pair.first;
    const std::size_t b = pair.second;
    EXPECT_TRUE(mixed.packets[a].survives());
    EXPECT_TRUE(mixed.packets[b].survives());
    EXPECT_TRUE(mixed.packets[a].reorder_delayed);
    EXPECT_FALSE(mixed.packets[b].reorder_delayed);
    EXPECT_EQ(mixed.packets[a].due_offset_ns, std::max(base_due[a], base_due[b]) + 1);
    EXPECT_EQ(mixed.packets[b].due_offset_ns, base_due[b]);
    delayed[a] = true;
  }
  for (std::size_t i = 0; i < plain.packets.size(); ++i) {
    if (plain.packets[i].survives()) {
      EXPECT_EQ(mixed.packets[i].reorder_delayed, delayed[i]);
    }
  }
}

TEST(Impairment, DueIncludesDelay) {
  ImpairmentParams params;
  params.seed = 3;
  params.rate_pps = 4;
  params.delay_ns = 2500000ULL;
  const ImpairmentPlan plan = build_plan(params, 5);
  ASSERT_EQ(plan.packets.size(), 5u);
  for (std::uint64_t i = 0; i < 5; ++i) {
    const std::uint64_t slot = (i * 1000000000ULL) / 4;
    const PlannedPacket& packet = plan.packets[static_cast<std::size_t>(i)];
    EXPECT_EQ(packet.slot_offset_ns, slot);
    EXPECT_EQ(packet.jitter_ns, 0u);
    EXPECT_EQ(packet.due_offset_ns, slot + params.delay_ns);
  }
}

TEST(Impairment, PlanIndependentOfEpoch) {
  ImpairmentParams params;
  params.seed = 1;
  params.rate_pps = 1000;
  params.delay_ns = 5000000ULL;
  params.jitter_ns = 100000ULL;
  params.reorder_bp = 5000;

  const ImpairmentPlan first = build_plan(params, 8);
  const ImpairmentPlan second = build_plan(params, 8);
  expect_plans_equal(first, second);

  ASSERT_EQ(first.packets.size(), 8u);
  // Offsets are hand-computed relative to the (absent) epoch: first slot is 0
  // and slots step by 1e6 ns at 1000 pps.
  for (std::size_t i = 0; i < first.packets.size(); ++i) {
    const PlannedPacket& packet = first.packets[i];
    EXPECT_EQ(packet.slot_offset_ns, i * 1000000ULL);
    if (packet.survives() && !packet.reorder_delayed) {
      EXPECT_EQ(packet.due_offset_ns,
                packet.slot_offset_ns + params.delay_ns + packet.jitter_ns);
    } else if (!packet.survives()) {
      EXPECT_EQ(packet.due_offset_ns, packet.slot_offset_ns);
    }
  }

  // A runtime epoch only shifts absolute slots; the offset difference is
  // always exactly the plan's relative slot offset, for any epoch.
  const std::uint64_t epochs[] = {0ULL, 1ULL, 123456789ULL, 900000000000000000ULL};
  for (const std::uint64_t epoch : epochs) {
    for (std::size_t i = 0; i < first.packets.size(); ++i) {
      EXPECT_EQ(jitterlab::offer_slot_ns(epoch, i, params.rate_pps) - epoch,
                first.packets[i].slot_offset_ns);
    }
  }
}

TEST(Impairment, ReleaseOrderTiesBySequence) {
  ImpairmentPlan plan;
  PlannedPacket seq5;
  seq5.sequence = 5;
  seq5.due_offset_ns = 100;
  seq5.slot_offset_ns = 10;
  PlannedPacket seq2;
  seq2.sequence = 2;
  seq2.due_offset_ns = 100;
  seq2.slot_offset_ns = 20;
  PlannedPacket seq9;
  seq9.sequence = 9;
  seq9.due_offset_ns = 50;
  seq9.slot_offset_ns = 30;
  PlannedPacket dropped;
  dropped.sequence = 7;
  dropped.due_offset_ns = 10;
  dropped.slot_offset_ns = 40;
  dropped.drop = DropKind::kLoss;
  plan.packets = {seq5, seq2, seq9, dropped};

  const std::vector<std::uint32_t> order = planned_release_order(plan);
  const std::vector<std::uint32_t> expected = {9, 2, 5};
  EXPECT_EQ(order, expected);
}

TEST(Impairment, InvalidConfigRejected) {
  ImpairmentParams valid;
  std::string error;
  EXPECT_TRUE(jitterlab::validate_impairment(valid, &error));
  EXPECT_TRUE(jitterlab::validate_impairment(valid, nullptr));

  ImpairmentParams boundary;
  boundary.loss_bp = 10000;
  boundary.burst_loss_bp = 10000;
  boundary.reorder_bp = 10000;
  boundary.burst_length = 1000;
  boundary.delay_ns = jitterlab::kMaxDelayNs;
  boundary.jitter_ns = jitterlab::kMaxDelayNs;
  boundary.rate_pps = 100000;
  EXPECT_TRUE(jitterlab::validate_impairment(boundary, &error));
  boundary.burst_length = 1;
  boundary.rate_pps = 1;
  EXPECT_TRUE(jitterlab::validate_impairment(boundary, &error));

  const auto expect_invalid = [](const ImpairmentParams& params) {
    std::string message;
    EXPECT_FALSE(jitterlab::validate_impairment(params, &message));
    EXPECT_FALSE(message.empty());
    EXPECT_FALSE(jitterlab::validate_impairment(params, nullptr));
  };

  ImpairmentParams bad;
  bad = valid;
  bad.loss_bp = 10001;
  expect_invalid(bad);
  bad = valid;
  bad.burst_loss_bp = 10001;
  expect_invalid(bad);
  bad = valid;
  bad.reorder_bp = 10001;
  expect_invalid(bad);
  bad = valid;
  bad.burst_loss_bp = 100;
  bad.burst_length = 0;
  expect_invalid(bad);
  bad.burst_length = 1001;
  expect_invalid(bad);
  bad = valid;
  bad.delay_ns = jitterlab::kMaxDelayNs + 1;
  expect_invalid(bad);
  bad = valid;
  bad.jitter_ns = jitterlab::kMaxDelayNs + 1;
  expect_invalid(bad);
  bad = valid;
  bad.rate_pps = 0;
  expect_invalid(bad);
  bad = valid;
  bad.rate_pps = 100001;
  expect_invalid(bad);

  EXPECT_TRUE(jitterlab::validate_offer_count(1, nullptr));
  EXPECT_TRUE(jitterlab::validate_offer_count(jitterlab::kMaxOfferedPackets, nullptr));
  std::string count_error;
  EXPECT_FALSE(jitterlab::validate_offer_count(0, &count_error));
  EXPECT_FALSE(count_error.empty());
  count_error.clear();
  EXPECT_FALSE(
      jitterlab::validate_offer_count(jitterlab::kMaxOfferedPackets + 1, &count_error));
  EXPECT_FALSE(count_error.empty());
  EXPECT_FALSE(jitterlab::validate_offer_count(0, nullptr));

  ImpairmentParams bad_params = valid;
  bad_params.rate_pps = 0;
  EXPECT_THROW(build_plan(bad_params, 5), std::invalid_argument);
  EXPECT_THROW(build_plan(valid, 0), std::invalid_argument);
  EXPECT_THROW(build_plan(valid, jitterlab::kMaxOfferedPackets + 1),
               std::invalid_argument);
  try {
    (void)build_plan(bad_params, 5);
    FAIL() << "expected std::invalid_argument";
  } catch (const std::invalid_argument& exception) {
    EXPECT_FALSE(std::string(exception.what()).empty());
  }
}
