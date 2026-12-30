#include "jitterlab/runtime.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "jitterlab/clock.hpp"
#include "jitterlab/jitter_buffer.hpp"
#include "jitterlab/metrics.hpp"
#include "jitterlab/protocol.hpp"
#include "jitterlab/transport.hpp"

namespace jitterlab {
namespace internal {

struct Collector;
struct RecvQueue;

bool collector_push_arrival(Collector* collector, std::uint32_t seq, std::uint64_t tx_ns,
                            std::uint64_t rx_ns);
bool recv_queue_try_push(RecvQueue* queue, std::uint32_t seq, std::uint64_t tx_ns,
                         std::uint64_t rx_ns);

}  // namespace internal

namespace {

constexpr std::size_t kReceiverSampleCap = 1000000;

struct ReceiveOutcome {
  std::uint32_t sequence = 0;
  std::uint64_t tx_ns = 0;
  std::uint64_t rx_ns = 0;
  bool valid_latency = false;
};

// Tracks delivery order (not arrival order): a delivered sequence behind the highest
// delivered sequence so far is counted out-of-order.
struct DeliveryOrderTracker {
  bool have_highest = false;
  std::uint32_t highest = 0;
  std::uint64_t out_of_order = 0;

  void observe(std::uint32_t sequence) {
    if (!have_highest) {
      have_highest = true;
      highest = sequence;
      return;
    }
    if (seq_before(sequence, highest)) {
      ++out_of_order;
    } else if (seq_after(sequence, highest)) {
      highest = sequence;
    }
  }
};

class ReceiverCore {
 public:
  ReceiverCore(std::size_t expected_payload_size, bool has_session_filter,
               std::uint64_t session_filter, bool buffered,
               std::uint32_t expected_count = 0)
      : expected_payload_size_(expected_payload_size),
        has_session_(has_session_filter),
        session_(session_filter),
        tracker_(SequenceTracker::kDefaultWindowSize, expected_count) {
    summary_.buffered = buffered;
    if (has_session_filter) {
      summary_.has_session = true;
      summary_.session_id = session_filter;
    }
  }

  bool process(const std::uint8_t* data, std::size_t length, std::uint64_t t_recv,
               ReceiveOutcome* out) {
    ++summary_.datagrams_total;
    const ValidationError validation = validate_packet(data, length, expected_payload_size_);
    if (validation != ValidationError::kNone) {
      count_invalid(validation);
      return false;
    }
    PacketHeader header;
    ValidationError decode_error = ValidationError::kNone;
    if (!decode_header(data, length, header, &decode_error)) {
      count_invalid(decode_error);
      return false;
    }
    // validate_packet rejects a zero session as foreign; guard the latch defensively so a
    // zero session can never become the accepted id.
    if (header.session_id == 0) {
      ++summary_.foreign_session;
      return false;
    }
    if (!has_session_) {
      has_session_ = true;
      session_ = header.session_id;
      summary_.has_session = true;
      summary_.session_id = session_;
    } else if (header.session_id != session_) {
      ++summary_.foreign_session;
      return false;
    }
    ++summary_.valid_datagrams;
    const ArrivalKind kind = tracker_.observe(header.sequence);
    switch (kind) {
      case ArrivalKind::kDuplicate:
        ++summary_.duplicates;
        return false;
      case ArrivalKind::kStaleOutsideWindow:
        ++summary_.stale_outside_window;
        return false;
      case ArrivalKind::kOutOfOrderUnique:
        ++summary_.out_of_order;
        break;
      case ArrivalKind::kInOrderUnique:
        break;
    }
    ++summary_.unique_arrivals;
    out->sequence = header.sequence;
    out->tx_ns = header.tx_time_ns;
    out->rx_ns = t_recv;
    out->valid_latency = t_recv >= header.tx_time_ns;
    if (!out->valid_latency) {
      ++summary_.clock_violations;
    }
    return true;
  }

  ReceiverSummary summary_;

 private:
  void count_invalid(ValidationError error) {
    switch (error) {
      case ValidationError::kInvalidShort:
        ++summary_.invalid_short;
        break;
      case ValidationError::kInvalidMagic:
        ++summary_.invalid_magic;
        break;
      case ValidationError::kInvalidVersion:
        ++summary_.invalid_version;
        break;
      case ValidationError::kInvalidFlags:
        ++summary_.invalid_flags;
        break;
      case ValidationError::kInvalidOversized:
        ++summary_.invalid_oversized;
        break;
      case ValidationError::kInvalidPayloadSize:
        ++summary_.invalid_payload_size;
        break;
      case ValidationError::kForeignSession:
        ++summary_.foreign_session;
        break;
      case ValidationError::kNone:
        break;
    }
  }

  std::size_t expected_payload_size_;
  bool has_session_;
  std::uint64_t session_;
  SequenceTracker tracker_;
};

class SampleStore {
 public:
  void add(std::uint64_t value) {
    if (samples.size() < kReceiverSampleCap) {
      samples.push_back(value);
    } else {
      overflowed = true;
    }
  }

  std::vector<std::uint64_t> samples;
  bool overflowed = false;
};

void fill_latency_summary(const SampleStore& wire_store, const SampleStore& delivery_store,
                          ReceiverSummary* summary) {
  const bool valid = !wire_store.overflowed && !delivery_store.overflowed;
  summary->percentiles_valid = valid;
  std::vector<std::uint64_t> wire = wire_store.samples;
  std::vector<std::uint64_t> delivery = delivery_store.samples;
  const LatencySummary wire_summary = summarize_latency(std::move(wire));
  const LatencySummary delivery_summary = summarize_latency(std::move(delivery));
  summary->wire_samples = wire_summary.samples;
  summary->delivery_samples = delivery_summary.samples;
  if (!valid) {
    summary->wire_mean_ns.reset();
    summary->wire_p50_ns.reset();
    summary->wire_p95_ns.reset();
    summary->wire_p99_ns.reset();
    summary->wire_max_ns.reset();
    summary->delivery_mean_ns.reset();
    summary->delivery_p50_ns.reset();
    summary->delivery_p95_ns.reset();
    summary->delivery_p99_ns.reset();
    summary->delivery_max_ns.reset();
    return;
  }
  summary->wire_mean_ns = wire_summary.mean_ns;
  summary->wire_p50_ns = wire_summary.p50_ns;
  summary->wire_p95_ns = wire_summary.p95_ns;
  summary->wire_p99_ns = wire_summary.p99_ns;
  summary->wire_max_ns = wire_summary.max_ns;
  summary->delivery_mean_ns = delivery_summary.mean_ns;
  summary->delivery_p50_ns = delivery_summary.p50_ns;
  summary->delivery_p95_ns = delivery_summary.p95_ns;
  summary->delivery_p99_ns = delivery_summary.p99_ns;
  summary->delivery_max_ns = delivery_summary.max_ns;
}

void fill_buffer_summary(const BufferStats& stats, ReceiverSummary* summary) {
  summary->buffer_admitted = stats.admitted;
  summary->buffer_late_dropped = stats.late_dropped;
  summary->buffer_overflow_dropped = stats.overflow_dropped;
  summary->buffer_expired_missing = stats.expired_missing;
  summary->delivered = stats.delivered;
  summary->occupancy_peak_packets = stats.occupancy_peak_packets;
  summary->occupancy_end_packets = stats.occupancy_end_packets;
  // Mean occupancy is only meaningful over a complete active interval that emptied.
  if (stats.has_active_interval && stats.occupancy_end_packets == 0 &&
      stats.last_active_ns > stats.first_active_ns) {
    summary->occupancy_mean_packets =
        mean_occupancy(stats.occupancy_integral_packet_ns,
                       stats.last_active_ns - stats.first_active_ns);
  } else {
    summary->occupancy_mean_packets.reset();
  }
}

bool validate_receiver_config(const ReceiverConfig& config, std::string* error) {
  auto fail = [&](const std::string& message) {
    if (error != nullptr) {
      *error = message;
    }
    return false;
  };
  if (error != nullptr) {
    error->clear();
  }
  if (config.bind_host.empty()) {
    return fail("bind_host must not be empty");
  }
  if (config.session_id.has_value() && *config.session_id == 0) {
    return fail("session_id must be nonzero");
  }
  if (config.duration_s.has_value() && (*config.duration_s < 1 || *config.duration_s > 600)) {
    return fail("duration_s must be in [1, 600]");
  }
  if (config.buffer_capacity_packets < 1 || config.buffer_capacity_packets > 1048576) {
    return fail("buffer_capacity_packets must be in [1, 1048576]");
  }
  if (config.playout_delay_ns > kMaxDelayNs) {
    return fail("playout_delay_ns must not exceed 60000000000");
  }
  if (config.playout_delay_ns > 0) {
    if (config.rate_pps < 1 || config.rate_pps > 100000) {
      return fail("buffered receiver requires rate_pps in [1, 100000]");
    }
  } else if (config.rate_pps > 100000) {
    return fail("rate_pps must be in [0, 100000]");
  }
  return true;
}

struct TokenInfo {
  std::uint64_t tx_ns = 0;
  bool valid_latency = false;
};

struct StandaloneState {
  StandaloneState(std::size_t expected_payload_size, bool has_filter,
                  std::uint64_t filter, bool buffered)
      : core(expected_payload_size, has_filter, filter, buffered) {}

  SystemClock clock;
  ReceiverCore core;
  SampleStore wire_samples;
  SampleStore delivery_samples;
  JitterEstimator wire_jitter;
  std::unique_ptr<JitterBuffer> buffer;
  std::unordered_map<std::uint64_t, TokenInfo> tx_by_token;
  DeliveryOrderTracker delivery_order;
  std::uint64_t next_token = 1;
};

void handle_buffer_events(const std::vector<BufferEvent>& events,
                          std::unordered_map<std::uint64_t, TokenInfo>& tx_by_token,
                          SampleStore* delivery_samples,
                          DeliveryOrderTracker* delivery_order) {
  for (const BufferEvent& event : events) {
    switch (event.kind) {
      case BufferEventKind::kDelivered: {
        if (delivery_order != nullptr) {
          delivery_order->observe(event.sequence);
        }
        auto it = tx_by_token.find(event.token);
        if (it != tx_by_token.end()) {
          const TokenInfo info = it->second;
          tx_by_token.erase(it);
          // A packet whose arrival already violated the clock cannot yield a valid
          // delivery latency later.
          if (info.valid_latency && event.time_ns >= info.tx_ns) {
            delivery_samples->add(event.time_ns - info.tx_ns);
          }
        }
        break;
      }
      case BufferEventKind::kLateDropped:
      case BufferEventKind::kOverflowDropped: {
        auto it = tx_by_token.find(event.token);
        if (it != tx_by_token.end()) {
          tx_by_token.erase(it);
        }
        break;
      }
      case BufferEventKind::kExpiredMissing:
        break;
    }
  }
}

void handle_standalone_unique(StandaloneState& state, const ReceiveOutcome& outcome,
                              bool buffered) {
  if (outcome.valid_latency) {
    const std::uint64_t latency = outcome.rx_ns - outcome.tx_ns;
    state.wire_samples.add(latency);
    state.wire_jitter.observe(latency);
  }
  if (!buffered) {
    if (outcome.valid_latency) {
      state.delivery_samples.add(outcome.rx_ns - outcome.tx_ns);
    }
    state.delivery_order.observe(outcome.sequence);
    return;
  }
  const std::uint64_t token = state.next_token++;
  state.tx_by_token.emplace(
      token, TokenInfo{outcome.tx_ns, outcome.valid_latency});
  std::vector<BufferEvent> events;
  state.buffer->insert(outcome.sequence, outcome.rx_ns, token, events);
  handle_buffer_events(events, state.tx_by_token, &state.delivery_samples,
                       &state.delivery_order);
}

}  // namespace

ReceiverRun run_receiver(const ReceiverConfig& config, const std::atomic<bool>* cancel) {
  ReceiverRun run;
  std::string config_error;
  if (!validate_receiver_config(config, &config_error)) {
    run.runtime_error = true;
    run.error = "invalid receiver config: " + config_error;
    return run;
  }

  std::string bind_error;
  std::unique_ptr<UdpSocket> socket =
      UdpSocket::bind_ipv4(config.bind_host, config.port, &bind_error);
  if (socket == nullptr) {
    run.runtime_error = true;
    run.error = "receiver socket: " + bind_error;
    return run;
  }

  const bool buffered = config.playout_delay_ns > 0;
  const bool has_filter = config.session_id.has_value();
  const std::uint64_t filter = has_filter ? *config.session_id : 0;
  StandaloneState state(kNoPayloadSizeCheck, has_filter, filter, buffered);
  if (buffered) {
    BufferConfig buffer_config;
    buffer_config.playout_delay_ns = config.playout_delay_ns;
    buffer_config.rate_pps = config.rate_pps;
    buffer_config.capacity_packets = config.buffer_capacity_packets;
    state.buffer = std::make_unique<JitterBuffer>(buffer_config);
  }

  std::array<std::uint8_t, kMaxUdpDatagram> receive_buffer{};
  bool have_first_valid = false;
  std::uint64_t first_valid_ns = 0;
  bool have_first_unique_rx = false;
  std::uint64_t first_unique_rx_ns = 0;
  bool have_highest_seq = false;
  std::uint32_t highest_observed_seq = 0;
  bool interrupted = false;
  bool runtime_error = false;
  std::string error;

  // Standalone receivers have no known offered count. Never advance past the deadline of the
  // highest observed unique sequence, otherwise idle time invents trailing missing sequences.
  auto advance_buffer = [&](std::uint64_t now_ns) {
    if (!buffered) {
      return;
    }
    std::vector<BufferEvent> events;
    if (!state.buffer->anchored()) {
      if (!have_first_unique_rx) {
        return;
      }
      // Anchor release only; cap at the exact playout release instant so poll granularity
      // cannot expire sequences beyond the observed arrivals.
      const std::uint64_t release_ns = first_unique_rx_ns + config.playout_delay_ns;
      const std::uint64_t call_now = std::min(now_ns, release_ns);
      state.buffer->advance(call_now, events);
      handle_buffer_events(events, state.tx_by_token, &state.delivery_samples,
                           &state.delivery_order);
      return;
    }
    if (!have_highest_seq) {
      return;
    }
    const std::int32_t relative =
        seq_diff(highest_observed_seq, state.buffer->anchor_seq());
    if (relative < 0) {
      return;
    }
    const std::uint64_t highest_deadline = buffer_deadline_ns(
        state.buffer->anchor_time_ns(), config.playout_delay_ns, config.rate_pps,
        static_cast<std::uint64_t>(relative));
    const std::uint64_t call_now = std::min(now_ns, highest_deadline);
    state.buffer->advance(call_now, events);
    handle_buffer_events(events, state.tx_by_token, &state.delivery_samples,
                         &state.delivery_order);
  };

  for (;;) {
    if ((cancel != nullptr && cancel->load())) {
      interrupted = true;
      break;
    }
    std::uint64_t now = state.clock.now_ns();
    if (buffered) {
      advance_buffer(now);
    }
    if (config.duration_s.has_value() && have_first_valid) {
      const std::uint64_t duration_ns =
          static_cast<std::uint64_t>(*config.duration_s) * 1000000000ULL;
      if (now >= first_valid_ns + duration_ns) {
        break;
      }
    }
    std::string wait_error;
    const bool readable = socket->wait_readable(5, &wait_error);
    if (!readable) {
      if (!wait_error.empty()) {
        runtime_error = true;
        error = "wait_readable: " + wait_error;
        break;
      }
      continue;
    }
    for (;;) {
      if ((cancel != nullptr && cancel->load())) {
        interrupted = true;
        break;
      }
      std::string recv_error;
      std::size_t received = 0;
      const IoStatus status =
          socket->recv(receive_buffer.data(), receive_buffer.size(), received, &recv_error);
      if (status == IoStatus::kWouldBlock || status == IoStatus::kInterrupted) {
        break;
      }
      if (status == IoStatus::kError) {
        runtime_error = true;
        error = "recv: " + recv_error;
        break;
      }
      const std::uint64_t t_recv = state.clock.now_ns();
      const std::uint64_t valid_before = state.core.summary_.valid_datagrams;
      ReceiveOutcome outcome;
      const bool unique = state.core.process(receive_buffer.data(), received, t_recv, &outcome);
      if (!have_first_valid && state.core.summary_.valid_datagrams > valid_before) {
        have_first_valid = true;
        first_valid_ns = t_recv;
      }
      if (unique) {
        if (!have_first_unique_rx) {
          have_first_unique_rx = true;
          first_unique_rx_ns = outcome.rx_ns;
        }
        if (!have_highest_seq || seq_after(outcome.sequence, highest_observed_seq)) {
          have_highest_seq = true;
          highest_observed_seq = outcome.sequence;
        }
        handle_standalone_unique(state, outcome, buffered);
      }
    }
    if (runtime_error || interrupted) {
      break;
    }
  }

  // Stopping leaves residual occupancy without flush or trailing missing sequences.
  ReceiverSummary summary = state.core.summary_;
  if (buffered) {
    fill_buffer_summary(state.buffer->stats(), &summary);
  } else {
    summary.delivered = summary.unique_arrivals;
  }
  summary.delivered_out_of_order = state.delivery_order.out_of_order;
  if (summary.delivered > 0) {
    summary.ordered_delivery_ratio =
        safe_ratio(summary.delivered - summary.delivered_out_of_order, summary.delivered);
  } else {
    summary.ordered_delivery_ratio.reset();
  }
  fill_latency_summary(state.wire_samples, state.delivery_samples, &summary);
  summary.wire_jitter_samples = state.wire_jitter.samples();
  summary.wire_jitter_ns = state.wire_jitter.value();

  run.summary = summary;
  if (runtime_error) {
    run.runtime_error = true;
    run.error = error;
    run.ok = false;
  } else if (interrupted) {
    run.interrupted = true;
    run.ok = !config.duration_s.has_value();
  } else {
    run.ok = true;
  }
  return run;
}

namespace internal {

void run_benchmark_receiver(UdpSocket* socket, const ReportConfig& config,
                            std::uint64_t session_id, Collector* collector, RecvQueue* recv_q,
                            RunControl* control, std::atomic<bool>* ready,
                            const std::atomic<bool>* graceful_stop, ReceiverSummary* summary) {
  std::unique_ptr<ReceiverCore> core;
  const std::atomic<bool>* stop = control->stop_flag();
  auto record_failure = [&](const std::string& message) {
    control->errors().set("receiver", message);
    control->set_terminal_cause(TerminalCause::kRuntimeError, message);
    control->request_stop();
  };
  try {
    const bool buffered = config.playout_delay_ns > 0;
    // Benchmark runs offer sequences [0, offered); pin the session id and fixed 2^24 window.
    const std::uint64_t offered = static_cast<std::uint64_t>(config.rate_pps) *
                                  static_cast<std::uint64_t>(config.duration_s);
    const std::uint32_t expected_count = static_cast<std::uint32_t>(offered);
    core = std::make_unique<ReceiverCore>(config.payload_bytes, true, session_id, buffered,
                                          expected_count);
    // Readiness barrier: the orchestrator starts the sender only after this store.
    if (ready != nullptr) {
      ready->store(true, std::memory_order_release);
    }
    SystemClock clock;
    std::array<std::uint8_t, kMaxUdpDatagram> receive_buffer{};
    bool fatal = false;

    auto drain_available = [&]() {
      for (;;) {
        if (stop != nullptr && stop->load()) {
          return;
        }
        std::string recv_error;
        std::size_t received = 0;
        const IoStatus status =
            socket->recv(receive_buffer.data(), receive_buffer.size(), received, &recv_error);
        if (status == IoStatus::kWouldBlock || status == IoStatus::kInterrupted) {
          return;
        }
        if (status == IoStatus::kError) {
          record_failure("receiver recv: " + recv_error);
          fatal = true;
          return;
        }
        const std::uint64_t t_recv = clock.now_ns();
        ReceiveOutcome outcome;
        const bool unique = core->process(receive_buffer.data(), received, t_recv, &outcome);
        if (!unique) {
          continue;
        }
        if (!collector_push_arrival(collector, outcome.sequence, outcome.tx_ns, outcome.rx_ns)) {
          fatal = true;
          return;
        }
        if (buffered) {
          if (!recv_queue_try_push(recv_q, outcome.sequence, outcome.tx_ns, outcome.rx_ns)) {
            ++core->summary_.admission_drops;
          }
        }
      }
    };

    for (;;) {
      if (stop != nullptr && stop->load()) {
        break;
      }
      if (graceful_stop != nullptr && graceful_stop->load()) {
        // Post-sender grace: drain everything currently queued without dropping packets.
        drain_available();
        break;
      }
      std::string wait_error;
      const bool readable = socket->wait_readable(5, &wait_error);
      if (!readable) {
        if (!wait_error.empty()) {
          record_failure("receiver wait_readable: " + wait_error);
          break;
        }
        continue;
      }
      drain_available();
      if (fatal) {
        break;
      }
    }
  } catch (const std::exception& exception) {
    try {
      record_failure(exception.what());
    } catch (...) {
    }
  } catch (...) {
    try {
      record_failure("unknown exception");
    } catch (...) {
    }
  }
  *summary = core != nullptr ? core->summary_ : ReceiverSummary{};
}
}  // namespace internal
}  // namespace jitterlab
