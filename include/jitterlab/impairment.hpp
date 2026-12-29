#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace jitterlab {

enum class Purpose : std::uint64_t {
  kLoss = 1,
  kBurst = 2,
  kJitter = 3,
  kReorder = 4,
};

constexpr std::uint64_t splitmix64(std::uint64_t x);
constexpr std::uint64_t draw(std::uint64_t seed, Purpose purpose, std::uint64_t index);

struct ImpairmentParams {
  std::uint64_t seed = 1;
  std::uint32_t loss_bp = 0;
  std::uint32_t burst_loss_bp = 0;
  std::uint32_t burst_length = 4;
  std::uint64_t delay_ns = 0;
  std::uint64_t jitter_ns = 0;
  std::uint32_t reorder_bp = 0;
  std::uint32_t rate_pps = 1000;
};

inline constexpr std::uint64_t kMaxDelayNs = 60000ULL * 1000000ULL;
inline constexpr std::uint64_t kMaxOfferedPackets = 10000000ULL;

bool validate_impairment(const ImpairmentParams& params, std::string* error = nullptr);
bool validate_offer_count(std::uint64_t offered_count, std::string* error = nullptr);

// slot offset_i = floor(i * 1e9 / rate_pps), relative to the run's offer epoch.
std::uint64_t offer_slot_offset_ns(std::uint64_t index, std::uint32_t rate_pps);

// slot_i = start_ns + floor(i * 1e9 / rate_pps)
std::uint64_t offer_slot_ns(std::uint64_t start_ns, std::uint64_t index,
                            std::uint32_t rate_pps);

enum class DropKind : std::uint8_t {
  kNone,
  kLoss,
  kBurst,
};

struct PlannedPacket {
  std::uint32_t sequence = 0;
  std::uint64_t slot_offset_ns = 0;
  DropKind drop = DropKind::kNone;
  std::uint64_t jitter_ns = 0;
  std::uint64_t due_offset_ns = 0;
  bool reorder_delayed = false;

  bool survives() const { return drop == DropKind::kNone; }
};

struct ReorderPair {
  std::uint32_t first = 0;
  std::uint32_t second = 0;
};

struct ImpairmentPlan {
  std::uint64_t seed = 1;
  std::uint64_t offered = 0;
  std::vector<PlannedPacket> packets;
  std::vector<ReorderPair> reorder_pairs;
  std::uint64_t planned_loss_drops = 0;
  std::uint64_t planned_burst_drops = 0;
  std::uint64_t surviving = 0;
};

// Builds the deterministic plan with offsets relative to the offer epoch, so the plan is
// independent of wall-clock time. Throws std::invalid_argument when params or offered_count
// are invalid.
ImpairmentPlan build_plan(const ImpairmentParams& params, std::uint64_t offered_count);

// Surviving sequence numbers sorted by (due_offset_ns, sequence).
std::vector<std::uint32_t> planned_release_order(const ImpairmentPlan& plan);

// Definitions from IMPAIRMENT.md §4, inline so tests and production share the exact algorithm.
constexpr std::uint64_t splitmix64(std::uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL;
  std::uint64_t z = x;
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31);
}

constexpr std::uint64_t draw(std::uint64_t seed, Purpose purpose, std::uint64_t index) {
  const std::uint64_t key =
      seed ^ (static_cast<std::uint64_t>(purpose) * 0xA24BAED4963EE407ULL) ^
      ((index + 1ULL) * 0x9FB21C651E98DF25ULL);
  return splitmix64(key);
}

}  // namespace jitterlab
