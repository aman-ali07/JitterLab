#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace jitterlab {

enum class BufferEventKind {
  kDelivered,
  kLateDropped,
  kOverflowDropped,
  kExpiredMissing,
};

struct BufferEvent {
  BufferEventKind kind = BufferEventKind::kDelivered;
  std::uint32_t sequence = 0;  // delivered/late/overflow: packet seq; expired: first missing seq
  std::uint64_t token = 0;     // caller token from the arrival (0 for expired gaps)
  std::uint64_t time_ns = 0;   // event time (deadline for deliveries/expiry, arrival for rejects)
  std::uint64_t count = 0;     // 1 for packet events, number of missing sequences for expiry
};

struct BufferConfig {
  std::uint64_t playout_delay_ns = 0;
  std::uint32_t rate_pps = 0;
  std::uint64_t capacity_packets = 0;
  // Known offered range [0, known_end_sequence_exclusive); 0 means unknown/unbounded.
  // When nonzero, advance() never expires missing heads at or beyond this end.
  std::uint32_t known_end_sequence_exclusive = 0;
};

struct BufferStats {
  std::uint64_t admitted = 0;
  std::uint64_t delivered = 0;
  std::uint64_t late_dropped = 0;
  std::uint64_t overflow_dropped = 0;
  std::uint64_t expired_missing = 0;
  std::uint64_t occupancy_peak_packets = 0;
  std::uint64_t occupancy_integral_packet_ns = 0;
  std::uint64_t first_active_ns = 0;
  std::uint64_t last_active_ns = 0;
  std::uint64_t occupancy_end_packets = 0;
  bool has_active_interval = false;
};

// Deadline for anchor_seq + relative_index:
// anchor_time_ns + playout_delay_ns + floor(relative_index * 1e9 / rate_pps).
std::uint64_t buffer_deadline_ns(std::uint64_t anchor_time_ns,
                                 std::uint64_t playout_delay_ns,
                                 std::uint32_t rate_pps,
                                 std::uint64_t relative_index);

// Pure anchor-based jitter buffer state machine (ADR-007, METRICS_AND_REPORTS.md).
//
// The initial playout window is half-open [first_arrival, first_arrival + playout_delay_ns):
// arrivals at or after the release instant are not part of anchor selection. At the first
// advance at/after release, anchor_seq is the lowest sequence held before release, anchor_time
// is the first arrival time, and next_seq starts at anchor_seq. Deadlines are processed before
// arrivals at the same timestamp, so an arrival at t_recv == deadline is late (or duplicate),
// never admitted. Arrivals behind next_seq or later than their own deadline are late. Missing
// heads expire at their deadlines without per-sequence iteration across giant gaps. A full
// buffer drops the incoming arrival. Expiry is bounded by known_end_sequence_exclusive when
// configured (benchmark), otherwise by the highest sequence observed so far (standalone
// frontier), so idle time never invents trailing missing sequences.
//
// Event timestamps supplied to insert(), advance(), and drain_known() (arrival_ns/now_ns)
// must be nondecreasing; callers guarantee this monotonicity.
class JitterBuffer {
 public:
  explicit JitterBuffer(BufferConfig config);
  ~JitterBuffer();
  JitterBuffer(JitterBuffer&&) noexcept;
  JitterBuffer& operator=(JitterBuffer&&) noexcept;
  JitterBuffer(const JitterBuffer&) = delete;
  JitterBuffer& operator=(const JitterBuffer&) = delete;

  // Processes deadlines through arrival_ns first, then records the arrival and appends any
  // dispositions due at that instant to out. Deadlines win ties against same-time arrivals.
  void insert(std::uint32_t sequence, std::uint64_t arrival_ns, std::uint64_t token,
              std::vector<BufferEvent>& out);

  // Releases present headers at/after their deadlines and expires due missing heads through now_ns.
  void advance(std::uint64_t now_ns, std::vector<BufferEvent>& out);

  // Benchmark-only finalization for known offered range [0, end_sequence_exclusive). Releases all
  // remaining present packets in sequence order and expires all remaining missing sequences up to
  // the known end. The buffer is empty afterwards. Requires an established anchor (otherwise no-op).
  // Standalone receivers must not call this: stopping leaves residual occupancy without flush.
  void drain_known(std::uint32_t end_sequence_exclusive, std::uint64_t now_ns,
                   std::vector<BufferEvent>& out);

  const BufferStats& stats() const;
  bool empty() const;
  bool anchored() const;
  std::uint32_t anchor_seq() const;
  std::uint32_t next_seq() const;
  std::uint64_t anchor_time_ns() const;
  const BufferConfig& config() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace jitterlab
