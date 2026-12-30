#include "jitterlab/jitter_buffer.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include "jitterlab/protocol.hpp"

namespace jitterlab {

namespace {

__extension__ typedef unsigned __int128 u128;

constexpr std::uint64_t kNsPerSecond = 1'000'000'000ULL;
constexpr std::uint32_t kMaxRatePps = 100'000;

std::uint64_t clamp_to_u64(u128 value) {
  const u128 max = static_cast<u128>(std::numeric_limits<std::uint64_t>::max());
  return value > max ? std::numeric_limits<std::uint64_t>::max()
                     : static_cast<std::uint64_t>(value);
}

std::uint64_t saturating_add(std::uint64_t a, std::uint64_t b) {
  return clamp_to_u64(static_cast<u128>(a) + static_cast<u128>(b));
}

}  // namespace

std::uint64_t buffer_deadline_ns(std::uint64_t anchor_time_ns, std::uint64_t playout_delay_ns,
                                 std::uint32_t rate_pps, std::uint64_t relative_index) {
  if (rate_pps == 0 || rate_pps > kMaxRatePps) {
    throw std::invalid_argument("rate_pps must be in [1, 100000]");
  }
  const u128 interval_offset =
      (static_cast<u128>(relative_index) * kNsPerSecond) / rate_pps;
  const u128 deadline =
      static_cast<u128>(anchor_time_ns) + playout_delay_ns + interval_offset;
  return clamp_to_u64(deadline);
}

struct JitterBuffer::Impl {
  struct Entry {
    std::uint64_t token = 0;
  };

  explicit Impl(BufferConfig cfg) : config(cfg) {
    if (config.playout_delay_ns == 0) {
      throw std::invalid_argument("playout_delay_ns must be > 0");
    }
    if (config.rate_pps == 0 || config.rate_pps > kMaxRatePps) {
      throw std::invalid_argument("rate_pps must be in [1, 100000]");
    }
    if (config.capacity_packets == 0) {
      throw std::invalid_argument("capacity_packets must be >= 1");
    }
  }

  std::uint64_t deadline(std::uint64_t relative_index) const {
    return buffer_deadline_ns(anchor_time_ns, config.playout_delay_ns, config.rate_pps,
                              relative_index);
  }

  std::uint32_t sequence_at(std::uint64_t relative_index) const {
    return static_cast<std::uint32_t>(anchor_seq + static_cast<std::uint32_t>(relative_index));
  }

  bool anchor_ready(std::uint64_t now_ns) const {
    const u128 release = static_cast<u128>(anchor_time_ns) + config.playout_delay_ns;
    return static_cast<u128>(now_ns) >= release;
  }

  // Largest relative index k with deadline(k) <= now_ns. Returns false if deadline(0) > now_ns.
  bool due_max_index(std::uint64_t now_ns, std::uint64_t& max_index) const {
    const u128 base = static_cast<u128>(anchor_time_ns) + config.playout_delay_ns;
    if (static_cast<u128>(now_ns) < base) {
      return false;
    }
    const std::uint64_t elapsed = now_ns - static_cast<std::uint64_t>(base);
    // floor(k * 1e9 / rate) <= elapsed  <=>  k <= ((elapsed + 1) * rate - 1) / 1e9.
    const u128 numerator =
        (static_cast<u128>(elapsed) + 1) * config.rate_pps - 1;
    max_index = static_cast<std::uint64_t>(numerator / kNsPerSecond);
    return true;
  }

  // Integrates the previous occupancy count through event_time and applies new_count.
  // The mean interval runs from the first actual admission to the first time occupancy
  // reaches zero; after that it is frozen, so later refills only update peak/current/end.
  // Callers guarantee nondecreasing event times; clamp defensively so the integral never
  // regresses if internal release timestamps precede the latest recorded arrival.
  void update_occupancy(std::uint64_t new_count, std::uint64_t event_time) {
    if (!stats.has_active_interval) {
      stats.has_active_interval = true;
      stats.first_active_ns = event_time;
      occupancy_last_update_ns = event_time;
      current_occupancy = new_count;
      stats.occupancy_end_packets = new_count;
      if (new_count > stats.occupancy_peak_packets) {
        stats.occupancy_peak_packets = new_count;
      }
      if (new_count == 0) {
        stats.last_active_ns = event_time;
        interval_frozen = true;
      }
      return;
    }
    if (interval_frozen) {
      current_occupancy = new_count;
      stats.occupancy_end_packets = new_count;
      if (new_count > stats.occupancy_peak_packets) {
        stats.occupancy_peak_packets = new_count;
      }
      return;
    }
    if (event_time < occupancy_last_update_ns) {
      event_time = occupancy_last_update_ns;
    }
    if (event_time > occupancy_last_update_ns) {
      const u128 delta = static_cast<u128>(current_occupancy) *
                         static_cast<u128>(event_time - occupancy_last_update_ns);
      stats.occupancy_integral_packet_ns = clamp_to_u64(
          static_cast<u128>(stats.occupancy_integral_packet_ns) + delta);
      occupancy_last_update_ns = event_time;
    }
    current_occupancy = new_count;
    stats.occupancy_end_packets = new_count;
    if (new_count > stats.occupancy_peak_packets) {
      stats.occupancy_peak_packets = new_count;
    }
    if (new_count == 0) {
      // First emptying release completes the occupancy mean interval.
      stats.last_active_ns = occupancy_last_update_ns;
      interval_frozen = true;
    }
  }

  void append_expired(std::uint32_t first_sequence, std::uint64_t count, std::uint64_t time_ns,
                      std::vector<BufferEvent>& out) {
    BufferEvent event;
    event.kind = BufferEventKind::kExpiredMissing;
    event.sequence = first_sequence;
    event.token = 0;
    event.time_ns = time_ns;
    event.count = count;
    out.push_back(event);
    stats.expired_missing = saturating_add(stats.expired_missing, count);
  }

  void append_rejected(BufferEventKind kind, std::uint32_t sequence, std::uint64_t token,
                       std::uint64_t time_ns, std::vector<BufferEvent>& out) {
    BufferEvent event;
    event.kind = kind;
    event.sequence = sequence;
    event.token = token;
    event.time_ns = time_ns;
    event.count = 1;
    out.push_back(event);
    if (kind == BufferEventKind::kLateDropped) {
      ++stats.late_dropped;
    } else {
      ++stats.overflow_dropped;
    }
  }

  void establish_anchor() {
    std::uint32_t lowest = pending.begin()->first;
    for (const auto& item : pending) {
      if (seq_before(item.first, lowest)) {
        lowest = item.first;
      }
    }
    anchor_seq = lowest;
    next_seq = lowest;
    observed_highest_index = 0;
    bool have_observed = false;
    for (const auto& item : pending) {
      const std::int32_t relative = seq_diff(item.first, lowest);
      if (relative < 0) {
        // Unreachable for valid pending ranges within the modular ordering window;
        // skip defensively rather than placing an out-of-window entry.
        continue;
      }
      const std::uint64_t index = static_cast<std::uint64_t>(relative);
      held.emplace(index, item.second);
      if (!have_observed || index > observed_highest_index) {
        observed_highest_index = index;
        have_observed = true;
      }
    }
    pending.clear();
    anchored = true;
  }

  void advance(std::uint64_t now_ns, std::vector<BufferEvent>& out) {
    if (!anchored) {
      if (pending.empty() || !anchor_ready(now_ns)) {
        return;
      }
      establish_anchor();
    }

    // Unified expiry bound: known offered range when configured, otherwise the highest
    // sequence observed so far (observed frontier, exclusive = highest + 1). Idle time
    // never invents trailing missing sequences past the frontier.
    std::uint64_t bound_exclusive = 0;
    if (config.known_end_sequence_exclusive != 0) {
      const std::int32_t end_relative =
          seq_diff(config.known_end_sequence_exclusive, anchor_seq);
      if (end_relative <= 0) {
        return;
      }
      bound_exclusive = static_cast<std::uint64_t>(end_relative);
    } else {
      bound_exclusive = observed_highest_index + 1;
    }

    for (;;) {
      const std::int32_t next_relative = seq_diff(next_seq, anchor_seq);
      if (next_relative < 0) {
        // Sequence range exceeded the supported half-range window; stop defensively.
        return;
      }
      const std::uint64_t next_index = static_cast<std::uint64_t>(next_relative);
      if (next_index >= bound_exclusive) {
        return;
      }

      if (held.empty()) {
        std::uint64_t max_index = 0;
        if (!due_max_index(now_ns, max_index)) {
          return;
        }
        if (max_index >= bound_exclusive) {
          max_index = bound_exclusive - 1;
        }
        if (max_index < next_index) {
          return;
        }
        const std::uint64_t count = max_index - next_index + 1;
        // Batch event time is the deadline of the last missing sequence in the batch:
        // the instant by which the whole batch has expired (<= now_ns).
        append_expired(sequence_at(next_index), count, deadline(max_index), out);
        next_seq = sequence_at(max_index + 1);
        return;
      }

      const auto head = held.begin();
      const std::uint64_t head_index = head->first;
      const std::uint64_t head_deadline = deadline(head_index);

      if (head_index == next_index) {
        if (head_deadline > now_ns) {
          return;
        }
        BufferEvent event;
        event.kind = BufferEventKind::kDelivered;
        event.sequence = sequence_at(head_index);
        event.token = head->second.token;
        event.time_ns = head_deadline;
        event.count = 1;
        out.push_back(event);
        ++stats.delivered;
        held.erase(head);
        next_seq = sequence_at(head_index + 1);
        update_occupancy(held.size(), head_deadline);
        continue;
      }

      // Missing prefix [next_index, head_index - 1]: expire whatever is due by now_ns
      // in a single batch, capped just before the present head and the known end.
      std::uint64_t max_index = 0;
      if (!due_max_index(now_ns, max_index) || max_index < next_index) {
        return;
      }
      std::uint64_t gap_limit = head_index - 1;
      if (gap_limit >= bound_exclusive) {
        gap_limit = bound_exclusive - 1;
      }
      const std::uint64_t gap_end = std::min(max_index, gap_limit);
      if (gap_end < next_index) {
        return;
      }
      const std::uint64_t count = gap_end - next_index + 1;
      append_expired(sequence_at(next_index), count, deadline(gap_end), out);
      next_seq = sequence_at(gap_end + 1);
    }
  }

  void insert(std::uint32_t sequence, std::uint64_t arrival_ns, std::uint64_t token,
              std::vector<BufferEvent>& out) {
    // admitted counts every unique arrival reaching the buffer, including later rejects.
    ++stats.admitted;

    // Deadlines are processed through arrival_ns before the arrival itself, so an arrival
    // at t_recv == its deadline is late (or duplicate), never admitted. When unanchored,
    // this also anchors from pre-release packets before an arrival at/after release, which
    // is therefore excluded from anchor selection (half-open initial window).
    advance(arrival_ns, out);

    if (anchored) {
      if (seq_diff(sequence, next_seq) < 0) {
        append_rejected(BufferEventKind::kLateDropped, sequence, token, arrival_ns, out);
        return;
      }
      const std::int32_t relative = seq_diff(sequence, anchor_seq);
      if (relative < 0) {
        append_rejected(BufferEventKind::kLateDropped, sequence, token, arrival_ns, out);
        return;
      }
      const std::uint64_t index = static_cast<std::uint64_t>(relative);
      if (held.find(index) != held.end()) {
        append_rejected(BufferEventKind::kLateDropped, sequence, token, arrival_ns, out);
        return;
      }
      if (arrival_ns >= deadline(index)) {
        append_rejected(BufferEventKind::kLateDropped, sequence, token, arrival_ns, out);
        return;
      }
      if (held.size() >= config.capacity_packets) {
        append_rejected(BufferEventKind::kOverflowDropped, sequence, token, arrival_ns, out);
        return;
      }
      held.emplace(index, Entry{token});
      if (index > observed_highest_index) {
        observed_highest_index = index;
      }
      update_occupancy(held.size(), arrival_ns);
      return;
    }

    // Still unanchored (before anchor release, or first pending arrival): rejected
    // arrivals leave pending untouched.
    if (pending.find(sequence) != pending.end()) {
      append_rejected(BufferEventKind::kLateDropped, sequence, token, arrival_ns, out);
      return;
    }
    if (pending.size() >= config.capacity_packets) {
      append_rejected(BufferEventKind::kOverflowDropped, sequence, token, arrival_ns, out);
      return;
    }
    if (!first_arrival_recorded) {
      anchor_time_ns = arrival_ns;
      first_arrival_recorded = true;
    }
    pending.emplace(sequence, Entry{token});
    update_occupancy(pending.size(), arrival_ns);
  }

  void drain_known(std::uint32_t end_sequence_exclusive, std::uint64_t now_ns,
                   std::vector<BufferEvent>& out) {
    if (!anchored) {
      return;
    }
    // Do not call advance(now_ns) here: once held becomes empty, advance's unbounded
    // empty-buffer branch would expire missing sequences past end_sequence_exclusive.
    // Each remaining held packet and gap is instead released below at max(now_ns, deadline)
    // and capped strictly at end_sequence_exclusive - 1.
    const std::int32_t end_relative = seq_diff(end_sequence_exclusive, anchor_seq);
    if (end_relative <= 0) {
      // Empty or inverted known range: defensively leave held packets untouched.
      return;
    }
    const std::uint64_t end_index = static_cast<std::uint64_t>(end_relative);

    while (!held.empty()) {
      const auto head = held.begin();
      const std::uint64_t head_index = head->first;
      if (head_index >= end_index) {
        // Out-of-range held packet: leave it buffered (defensive).
        break;
      }
      const std::int32_t next_relative = seq_diff(next_seq, anchor_seq);
      if (next_relative < 0) {
        return;
      }
      const std::uint64_t next_index = static_cast<std::uint64_t>(next_relative);
      if (head_index < next_index) {
        // Unreachable under normal accounting; stop to avoid destroying tokens silently.
        break;
      }
      // Drain accelerates remaining releases after now_ns, but never timestamps an event
      // before now_ns: missing gaps expire at max(now, last missing deadline) and present
      // packets deliver at max(now, own deadline). Gaps before a present packet therefore
      // stay at or before that packet's delivery time because deadlines are monotonic.
      if (head_index > next_index) {
        const std::uint64_t last_missing = head_index - 1;
        const std::uint64_t missing_time = std::max(now_ns, deadline(last_missing));
        append_expired(sequence_at(next_index), head_index - next_index, missing_time, out);
        next_seq = sequence_at(head_index);
      }

      const std::uint64_t delivery_time = std::max(now_ns, deadline(head_index));
      BufferEvent event;
      event.kind = BufferEventKind::kDelivered;
      event.sequence = sequence_at(head_index);
      event.token = head->second.token;
      event.time_ns = delivery_time;
      event.count = 1;
      out.push_back(event);
      ++stats.delivered;
      held.erase(head);
      next_seq = sequence_at(head_index + 1);
      update_occupancy(held.size(), delivery_time);
    }

    // Trailing missing sequences through end-1; intentional only for drain_known.
    const std::int32_t next_relative = seq_diff(next_seq, anchor_seq);
    if (next_relative >= 0) {
      const std::uint64_t next_index = static_cast<std::uint64_t>(next_relative);
      if (next_index < end_index) {
        const std::uint64_t last_missing = end_index - 1;
        const std::uint64_t missing_time = std::max(now_ns, deadline(last_missing));
        append_expired(sequence_at(next_index), end_index - next_index, missing_time, out);
        next_seq = sequence_at(end_index);
      }
    }
  }

  BufferConfig config;
  BufferStats stats;
  bool anchored = false;
  bool first_arrival_recorded = false;
  std::uint32_t anchor_seq = 0;
  std::uint32_t next_seq = 0;
  std::uint64_t anchor_time_ns = 0;
  std::uint64_t occupancy_last_update_ns = 0;
  std::uint64_t current_occupancy = 0;
  // Highest relative index observed (accepted unique) since anchoring; bounds expiry
  // when no known_end_sequence_exclusive is configured.
  std::uint64_t observed_highest_index = 0;
  bool interval_frozen = false;

  // Before the anchor is established, arrivals are held keyed by raw sequence.
  std::unordered_map<std::uint32_t, Entry> pending;
  // After anchoring, entries are keyed by relative index from anchor_seq.
  std::map<std::uint64_t, Entry> held;
};

JitterBuffer::JitterBuffer(BufferConfig config)
    : impl_(std::make_unique<Impl>(config)) {}

JitterBuffer::~JitterBuffer() = default;
JitterBuffer::JitterBuffer(JitterBuffer&&) noexcept = default;
JitterBuffer& JitterBuffer::operator=(JitterBuffer&&) noexcept = default;

void JitterBuffer::insert(std::uint32_t sequence, std::uint64_t arrival_ns, std::uint64_t token,
                          std::vector<BufferEvent>& out) {
  impl_->insert(sequence, arrival_ns, token, out);
}

void JitterBuffer::advance(std::uint64_t now_ns, std::vector<BufferEvent>& out) {
  impl_->advance(now_ns, out);
}

void JitterBuffer::drain_known(std::uint32_t end_sequence_exclusive, std::uint64_t now_ns,
                               std::vector<BufferEvent>& out) {
  impl_->drain_known(end_sequence_exclusive, now_ns, out);
}

const BufferStats& JitterBuffer::stats() const { return impl_->stats; }

bool JitterBuffer::empty() const { return impl_->held.empty() && impl_->pending.empty(); }

bool JitterBuffer::anchored() const { return impl_->anchored; }

std::uint32_t JitterBuffer::anchor_seq() const { return impl_->anchor_seq; }

std::uint32_t JitterBuffer::next_seq() const { return impl_->next_seq; }

std::uint64_t JitterBuffer::anchor_time_ns() const { return impl_->anchor_time_ns; }

const BufferConfig& JitterBuffer::config() const { return impl_->config; }

}  // namespace jitterlab
