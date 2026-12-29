#include "jitterlab/impairment.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>

namespace jitterlab {
namespace {

constexpr std::uint64_t kBasisPoints = 10000ULL;
constexpr std::uint64_t kNanosPerSecond = 1000000000ULL;

bool reject(std::string* error, const std::string& message) {
  if (error != nullptr) {
    *error = message;
  }
  return false;
}

}  // namespace

bool validate_impairment(const ImpairmentParams& params, std::string* error) {
  if (params.loss_bp > kBasisPoints) {
    return reject(error, "loss basis points must be in [0, 10000]");
  }
  if (params.burst_loss_bp > kBasisPoints) {
    return reject(error, "burst loss basis points must be in [0, 10000]");
  }
  if (params.reorder_bp > kBasisPoints) {
    return reject(error, "reorder basis points must be in [0, 10000]");
  }
  if (params.burst_length < 1 || params.burst_length > 1000) {
    return reject(error, "burst length must be in [1, 1000]");
  }
  if (params.delay_ns > kMaxDelayNs) {
    return reject(error, "delay must not exceed 60000 ms");
  }
  if (params.jitter_ns > kMaxDelayNs) {
    return reject(error, "jitter must not exceed 60000 ms");
  }
  if (params.rate_pps < 1 || params.rate_pps > 100000) {
    return reject(error, "rate must be in [1, 100000] packets per second");
  }
  return true;
}

bool validate_offer_count(std::uint64_t offered_count, std::string* error) {
  if (offered_count < 1 || offered_count > kMaxOfferedPackets) {
    return reject(error, "offered packet count must be in [1, 10000000]");
  }
  return true;
}

std::uint64_t offer_slot_offset_ns(std::uint64_t index, std::uint32_t rate_pps) {
  // Max index is 1e7 and 1e9 ns/s, so index * kNanosPerSecond <= 1e16 fits u64.
  return (index * kNanosPerSecond) / rate_pps;
}

std::uint64_t offer_slot_ns(std::uint64_t start_ns, std::uint64_t index,
                            std::uint32_t rate_pps) {
  return start_ns + offer_slot_offset_ns(index, rate_pps);
}

ImpairmentPlan build_plan(const ImpairmentParams& params, std::uint64_t offered_count) {
  std::string error;
  if (!validate_impairment(params, &error)) {
    throw std::invalid_argument(error);
  }
  if (!validate_offer_count(offered_count, &error)) {
    throw std::invalid_argument(error);
  }

  ImpairmentPlan plan;
  plan.seed = params.seed;
  plan.offered = offered_count;
  plan.packets.resize(static_cast<std::size_t>(offered_count));

  std::uint64_t burst_remaining = 0;
  for (std::uint64_t i = 0; i < offered_count; ++i) {
    PlannedPacket& packet = plan.packets[static_cast<std::size_t>(i)];
    packet.sequence = static_cast<std::uint32_t>(i);
    packet.slot_offset_ns = offer_slot_offset_ns(i, params.rate_pps);

    DropKind drop = DropKind::kNone;
    if (burst_remaining > 0) {
      drop = DropKind::kBurst;
      --burst_remaining;
    } else if (draw(params.seed, Purpose::kBurst, i) % kBasisPoints <
               params.burst_loss_bp) {
      drop = DropKind::kBurst;
      burst_remaining = params.burst_length - 1;
    } else if (draw(params.seed, Purpose::kLoss, i) % kBasisPoints <
               params.loss_bp) {
      drop = DropKind::kLoss;
    }

    if (drop != DropKind::kNone) {
      packet.drop = drop;
      packet.jitter_ns = 0;
      packet.due_offset_ns = packet.slot_offset_ns;
      if (drop == DropKind::kBurst) {
        ++plan.planned_burst_drops;
      } else {
        ++plan.planned_loss_drops;
      }
      continue;
    }

    ++plan.surviving;
    packet.jitter_ns = draw(params.seed, Purpose::kJitter, i) % (params.jitter_ns + 1);
    packet.due_offset_ns = packet.slot_offset_ns + params.delay_ns + packet.jitter_ns;
  }

  // Pair consecutive survivors (0,1), (2,3), ... and invert triggered pairs.
  bool have_first = false;
  std::size_t first_index = 0;
  for (std::size_t i = 0; i < plan.packets.size(); ++i) {
    if (!plan.packets[i].survives()) {
      continue;
    }
    if (!have_first) {
      first_index = i;
      have_first = true;
      continue;
    }
    PlannedPacket& a = plan.packets[first_index];
    const PlannedPacket& b = plan.packets[i];
    if (draw(params.seed, Purpose::kReorder, first_index) % kBasisPoints <
        params.reorder_bp) {
      a.due_offset_ns = std::max(a.due_offset_ns, b.due_offset_ns) + 1;
      a.reorder_delayed = true;
      plan.reorder_pairs.push_back(ReorderPair{a.sequence, b.sequence});
    }
    have_first = false;
  }

  return plan;
}

std::vector<std::uint32_t> planned_release_order(const ImpairmentPlan& plan) {
  std::vector<std::size_t> indices;
  indices.reserve(plan.packets.size());
  for (std::size_t i = 0; i < plan.packets.size(); ++i) {
    if (plan.packets[i].survives()) {
      indices.push_back(i);
    }
  }

  std::sort(indices.begin(), indices.end(), [&plan](std::size_t lhs, std::size_t rhs) {
    const PlannedPacket& a = plan.packets[lhs];
    const PlannedPacket& b = plan.packets[rhs];
    if (a.due_offset_ns != b.due_offset_ns) {
      return a.due_offset_ns < b.due_offset_ns;
    }
    return a.sequence < b.sequence;
  });

  std::vector<std::uint32_t> order;
  order.reserve(indices.size());
  for (const std::size_t index : indices) {
    order.push_back(plan.packets[index].sequence);
  }
  return order;
}

}  // namespace jitterlab
