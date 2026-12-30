#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "jitterlab/jitter_buffer.hpp"
#include "jitterlab/metrics.hpp"
#include "jitterlab/protocol.hpp"
#include "jitterlab/report.hpp"
#include "jitterlab/runtime.hpp"

namespace jitterlab {
namespace internal {
namespace {

constexpr std::size_t kStatsQueueCapacity = 65536;
constexpr std::uint64_t kMaxCollectorSamples = 10000000ULL;
constexpr const char* kStatsOverflowMessage = "stats queue overflow";

enum class StatsEventKind {
  kArrival,
  kDelivery,
  kLateDropped,
  kOverflowDropped,
  kExpiredMissing,
  kSenderSnapshot,
  kReceiverSnapshot,
  kBufferSnapshot,
};

struct SnapshotData {
  SenderSummary sender;
  ReceiverSummary receiver;
  BufferStats buffer;
  bool has_buffer = false;
};

struct StatsEvent {
  StatsEventKind kind = StatsEventKind::kArrival;
  std::uint32_t sequence = 0;
  std::uint64_t tx_ns = 0;
  std::uint64_t rx_ns = 0;
  std::uint64_t count = 0;
  bool valid_latency = true;
  std::shared_ptr<const SnapshotData> snapshot;
};

const std::atomic<bool> kNeverStop{false};

}  // namespace

struct Collector {
  Collector(const ReportConfig& config, RunControl* control)
      : config(config), control(control), queue(kStatsQueueCapacity) {}

  void mark_overflow() {
    const bool first = !overflow.exchange(true);
    if (first && control != nullptr) {
      control->errors().set("collector", kStatsOverflowMessage);
      control->request_stop();
    }
  }

  bool push(const StatsEvent& event) {
    if (queue.try_push(event)) {
      return true;
    }
    mark_overflow();
    return false;
  }

  // Delivery order for the report: raw deliveries follow unique arrival order; buffered
  // deliveries are processed in the buffer's delivery order.
  void observe_delivery(std::uint32_t sequence) {
    if (!have_highest_delivered) {
      have_highest_delivered = true;
      highest_delivered = sequence;
      return;
    }
    if (seq_before(sequence, highest_delivered)) {
      ++delivered_out_of_order;
    } else if (seq_after(sequence, highest_delivered)) {
      highest_delivered = sequence;
    }
  }

  void process_event(const StatsEvent& event) {
    switch (event.kind) {
      case StatsEventKind::kArrival: {
        const bool valid_latency = event.valid_latency && event.rx_ns >= event.tx_ns;
        if (valid_latency) {
          const std::uint64_t transit = event.rx_ns - event.tx_ns;
          jitter.observe(transit);
          if (wire_samples.size() < kMaxCollectorSamples) {
            wire_samples.push_back(transit);
          } else {
            percentiles_valid = false;
          }
          if (!buffered) {
            if (delivery_samples.size() < kMaxCollectorSamples) {
              delivery_samples.push_back(transit);
            } else {
              percentiles_valid = false;
            }
          }
        }
        if (!buffered) {
          observe_delivery(event.sequence);
          ++delivered_count;
        }
        break;
      }
      case StatsEventKind::kDelivery: {
        observe_delivery(event.sequence);
        ++delivered_count;
        if (event.valid_latency && event.rx_ns >= event.tx_ns) {
          const std::uint64_t latency = event.rx_ns - event.tx_ns;
          if (delivery_samples.size() < kMaxCollectorSamples) {
            delivery_samples.push_back(latency);
          } else {
            percentiles_valid = false;
          }
        }
        break;
      }
      case StatsEventKind::kLateDropped:
        late_events += event.count;
        break;
      case StatsEventKind::kOverflowDropped:
        overflow_events += event.count;
        break;
      case StatsEventKind::kExpiredMissing:
        expired_events += event.count;
        break;
      case StatsEventKind::kSenderSnapshot:
      case StatsEventKind::kReceiverSnapshot:
      case StatsEventKind::kBufferSnapshot:
        if (event.snapshot != nullptr && snapshot == nullptr) {
          snapshot = event.snapshot;
        }
        break;
    }
  }

  void record_failure(const char* message) {
    const char* text = message == nullptr ? "unknown exception" : message;
    try {
      if (control != nullptr) {
        control->errors().set("collector", text);
        control->set_terminal_cause(TerminalCause::kRuntimeError,
                                    std::string("collector: ") + text);
        control->request_stop();
      }
    } catch (...) {
    }
  }

  void make_fallback_report() {
    try {
      Report report;
      report.config = config;
      report.status = "aborted";
      report.threading.topology = buffered ? "buffered" : "raw";
      report.threading.thread_count = buffered ? 4 : 3;
      report.completeness.all_offers_resolved = false;
      report.completeness.checks.push_back("collector finalize failed");
      report_ = std::move(report);
    } catch (...) {
    }
  }

  void run() {
    try {
      const std::uint64_t offered =
          static_cast<std::uint64_t>(config.rate_pps) *
          static_cast<std::uint64_t>(config.duration_s);
      if (offered > 0 && offered <= kMaxCollectorSamples) {
        wire_samples.reserve(static_cast<std::size_t>(offered));
        delivery_samples.reserve(static_cast<std::size_t>(offered));
      }
      StatsEvent event;
      while (queue.wait_pop(event, kNeverStop)) {
        process_event(event);
      }
    } catch (const std::exception& exception) {
      record_failure(exception.what());
    } catch (...) {
      record_failure("unknown exception");
    }
    try {
      finalize();
    } catch (const std::exception& exception) {
      record_failure(exception.what());
      make_fallback_report();
    } catch (...) {
      record_failure("unknown exception");
      make_fallback_report();
    }
  }

  void finalize() {
    bool cancelled = false;
    bool runtime_error = false;
    bool all_offers_resolved = false;
    std::string abort_reason;
    {
      std::lock_guard<std::mutex> lock(finish_mutex);
      cancelled = finish_cancelled;
      runtime_error = finish_runtime_error;
      all_offers_resolved = finish_all_offers_resolved;
      abort_reason = finish_abort_reason;
    }

    const SenderSummary sender = snapshot != nullptr ? snapshot->sender : SenderSummary{};
    const ReceiverSummary receiver =
        snapshot != nullptr ? snapshot->receiver : ReceiverSummary{};
    const bool has_buffer = snapshot != nullptr && snapshot->has_buffer;
    const BufferStats buffer = has_buffer ? snapshot->buffer : BufferStats{};

    Report report;
    report.config = config;
    report.method = ReportMethod{};
    report.threading.topology = buffered ? "buffered" : "raw";
    report.threading.thread_count = buffered ? 4 : 3;

    report.traffic.offered = sender.offered;
    report.traffic.planned_loss_drops = sender.planned_loss_drops;
    report.traffic.planned_burst_drops = sender.planned_burst_drops;
    report.traffic.planned_reorder_eligible_pairs = sender.planned_reorder_eligible_pairs;
    report.traffic.planned_reorder_pairs = sender.planned_reorder_pairs;
    report.traffic.send_attempts = sender.send_attempts;
    report.traffic.sent_ok = sender.sent_ok;
    report.traffic.send_errors = sender.send_errors;
    report.traffic.scheduler_late_sends = sender.scheduler_late_sends;
    report.traffic.scheduler_lateness_mean_ns = sender.scheduler_lateness_mean_ns;
    report.traffic.scheduler_lateness_max_ns = sender.scheduler_lateness_max_ns;

    report.receiver.datagrams_total = receiver.datagrams_total;
    report.receiver.invalid_short = receiver.invalid_short;
    report.receiver.invalid_magic = receiver.invalid_magic;
    report.receiver.invalid_version = receiver.invalid_version;
    report.receiver.invalid_flags = receiver.invalid_flags;
    report.receiver.invalid_oversized = receiver.invalid_oversized;
    report.receiver.invalid_payload_size = receiver.invalid_payload_size;
    report.receiver.foreign_session = receiver.foreign_session;
    report.receiver.valid_datagrams = receiver.valid_datagrams;
    report.receiver.unique_arrivals = receiver.unique_arrivals;
    report.receiver.duplicates = receiver.duplicates;
    report.receiver.out_of_order = receiver.out_of_order;
    report.receiver.stale_outside_window = receiver.stale_outside_window;
    report.receiver.admission_drops = buffered ? receiver.admission_drops : 0;
    report.receiver.clock_violations = receiver.clock_violations;

    const std::uint64_t unique = receiver.unique_arrivals;
    const std::uint64_t delivered = delivered_count;
    report.delivery.delivered = delivered;
    report.delivery.lost = sender.sent_ok >= unique ? sender.sent_ok - unique : 0;
    if (buffered) {
      report.delivery.expired_missing = buffer.expired_missing;
      report.delivery.late_dropped = buffer.late_dropped;
      report.delivery.buffer_overflow_dropped = buffer.overflow_dropped;
      report.delivery.admission_drops = receiver.admission_drops;
    } else {
      report.delivery.expired_missing = 0;
      report.delivery.late_dropped = 0;
      report.delivery.buffer_overflow_dropped = 0;
      report.delivery.admission_drops = 0;
    }
    report.delivery.delivered_out_of_order = delivered_out_of_order;
    report.delivery.ordered_delivery_ratio =
        delivered == 0 ? std::nullopt
                       : safe_ratio(delivered - delivered_out_of_order, delivered);
    report.delivery.wire_loss_ratio = safe_ratio(report.delivery.lost, sender.sent_ok);
    report.delivery.wire_delivery_ratio = safe_ratio(unique, sender.sent_ok);
    const std::uint64_t offered_loss_numerator =
        report.traffic.offered > unique ? report.traffic.offered - unique : 0;
    report.delivery.offered_loss_ratio =
        safe_ratio(offered_loss_numerator, report.traffic.offered);
    report.delivery.delivery_ratio = safe_ratio(delivered, report.traffic.offered);

    LatencySummary wire_summary = summarize_latency(std::move(wire_samples));
    LatencySummary delivery_summary = summarize_latency(std::move(delivery_samples));
    report.latency.unit = "ns";
    report.latency.percentiles_valid = percentiles_valid;
    report.latency.wire_samples = wire_summary.samples;
    report.latency.delivery_samples = delivery_summary.samples;
    if (percentiles_valid) {
      report.latency.wire_mean = wire_summary.mean_ns;
      report.latency.wire_p50 = wire_summary.p50_ns;
      report.latency.wire_p95 = wire_summary.p95_ns;
      report.latency.wire_p99 = wire_summary.p99_ns;
      report.latency.wire_max = wire_summary.max_ns;
      report.latency.delivery_mean = delivery_summary.mean_ns;
      report.latency.delivery_p50 = delivery_summary.p50_ns;
      report.latency.delivery_p95 = delivery_summary.p95_ns;
      report.latency.delivery_p99 = delivery_summary.p99_ns;
      report.latency.delivery_max = delivery_summary.max_ns;
    } else {
      report.latency.wire_mean.reset();
      report.latency.wire_p50.reset();
      report.latency.wire_p95.reset();
      report.latency.wire_p99.reset();
      report.latency.wire_max.reset();
      report.latency.delivery_mean.reset();
      report.latency.delivery_p50.reset();
      report.latency.delivery_p95.reset();
      report.latency.delivery_p99.reset();
      report.latency.delivery_max.reset();
    }

    report.jitter.unit = "ns";
    report.jitter.samples = jitter.samples();
    report.jitter.wire_smoothed = jitter.value();

    const ThroughputSummary throughput =
        compute_throughput(sender.sent_ok, delivered, config.payload_bytes, config.duration_s);
    report.throughput.window_s = throughput.window_s;
    report.throughput.sent_payload_bytes_per_s = throughput.sent_payload_bytes_per_s;
    report.throughput.delivered_payload_bytes_per_s = throughput.delivered_payload_bytes_per_s;
    report.throughput.sent_packets_per_s = throughput.sent_packets_per_s;
    report.throughput.delivered_packets_per_s = throughput.delivered_packets_per_s;

    if (buffered) {
      report.buffer.enabled = true;
      report.buffer.capacity_packets = config.buffer_capacity_packets;
      report.buffer.playout_delay_ns = config.playout_delay_ns;
      report.buffer.admitted = buffer.admitted;
      report.buffer.delivered = buffer.delivered;
      report.buffer.late_dropped = buffer.late_dropped;
      report.buffer.overflow_dropped = buffer.overflow_dropped;
      report.buffer.expired_missing = buffer.expired_missing;
      report.buffer.occupancy_peak_packets = buffer.occupancy_peak_packets;
      report.buffer.occupancy_end_packets = buffer.occupancy_end_packets;
      if (buffer.has_active_interval && buffer.occupancy_end_packets == 0 &&
          buffer.last_active_ns > buffer.first_active_ns) {
        report.buffer.occupancy_mean_packets =
            mean_occupancy(buffer.occupancy_integral_packet_ns,
                           buffer.last_active_ns - buffer.first_active_ns);
      } else {
        report.buffer.occupancy_mean_packets.reset();
      }
    } else {
      report.buffer.enabled = false;
      report.buffer.capacity_packets.reset();
      report.buffer.playout_delay_ns = config.playout_delay_ns;
      report.buffer.admitted.reset();
      report.buffer.delivered.reset();
      report.buffer.late_dropped.reset();
      report.buffer.overflow_dropped.reset();
      report.buffer.expired_missing.reset();
      report.buffer.occupancy_peak_packets.reset();
      report.buffer.occupancy_mean_packets.reset();
      report.buffer.occupancy_end_packets.reset();
    }

    report.completeness.all_offers_resolved = all_offers_resolved;
    report.completeness.stats_queue_overflow = overflow.load();

    const bool not_completed_reason = report.completeness.stats_queue_overflow ||
                                      !all_offers_resolved || !percentiles_valid;
    if (cancelled || runtime_error) {
      report.status = "aborted";
    } else if (not_completed_reason) {
      report.status = "incomplete";
    } else {
      report.status = "completed";
    }
    report.completeness.checks = validate_report(report);

    if (report.completeness.stats_queue_overflow) {
      report.completeness.checks.push_back(kStatsOverflowMessage);
    }
    if (buffered && has_buffer && !overflow.load()) {
      if (late_events != buffer.late_dropped || overflow_events != buffer.overflow_dropped ||
          expired_events != buffer.expired_missing) {
        report.completeness.checks.push_back(
            "buffer event counts != buffer snapshot");
      }
    }
    if (!percentiles_valid) {
      report.completeness.checks.push_back("latency sample cap exceeded");
    }

    if (cancelled || runtime_error) {
      report.status = "aborted";
      if (runtime_error) {
        report.completeness.checks.push_back(abort_reason.empty()
                                                 ? std::string("runtime error")
                                                 : "runtime error: " + abort_reason);
      } else {
        report.completeness.checks.push_back("cancelled");
      }
    } else if (!report.completeness.checks.empty() || not_completed_reason) {
      report.status = "incomplete";
    } else {
      report.status = "completed";
    }
    report_ = std::move(report);
  }

  ReportConfig config;
  RunControl* control = nullptr;
  std::atomic<bool> overflow{false};
  BoundedQueue<StatsEvent> queue;
  std::thread thread;

  bool buffered = false;
  std::vector<std::uint64_t> wire_samples;
  std::vector<std::uint64_t> delivery_samples;
  JitterEstimator jitter;
  std::uint64_t delivered_count = 0;
  bool have_highest_delivered = false;
  std::uint32_t highest_delivered = 0;
  std::uint64_t delivered_out_of_order = 0;
  std::uint64_t late_events = 0;
  std::uint64_t overflow_events = 0;
  std::uint64_t expired_events = 0;
  bool percentiles_valid = true;
  std::shared_ptr<const SnapshotData> snapshot;

  std::mutex finish_mutex;
  bool finish_cancelled = false;
  bool finish_runtime_error = false;
  bool finish_all_offers_resolved = false;
  std::string finish_abort_reason;

  Report report_;
};

Collector* collector_create(const ReportConfig& config, RunControl* control,
                            std::string* error) {
  if (error != nullptr) {
    error->clear();
  }
  auto* collector = new Collector(config, control);
  collector->buffered = config.playout_delay_ns > 0;
  try {
    collector->thread = std::thread(&Collector::run, collector);
  } catch (const std::exception& exception) {
    if (error != nullptr) {
      *error = std::string("failed to start collector thread: ") + exception.what();
    }
    delete collector;
    return nullptr;
  }
  return collector;
}

void collector_destroy(Collector* collector) {
  if (collector == nullptr) {
    return;
  }
  if (collector->thread.joinable()) {
    collector->queue.close();
    collector->thread.join();
  }
  delete collector;
}

bool collector_push_arrival(Collector* collector, std::uint32_t seq, std::uint64_t tx_ns,
                            std::uint64_t rx_ns) {
  StatsEvent event;
  event.kind = StatsEventKind::kArrival;
  event.sequence = seq;
  event.tx_ns = tx_ns;
  event.rx_ns = rx_ns;
  event.valid_latency = rx_ns >= tx_ns;
  return collector->push(event);
}

bool collector_push_delivery(Collector* collector, std::uint32_t seq, std::uint64_t tx_ns,
                             std::uint64_t playout_ns, bool valid_latency) {
  StatsEvent event;
  event.kind = StatsEventKind::kDelivery;
  event.sequence = seq;
  event.tx_ns = tx_ns;
  event.rx_ns = playout_ns;
  event.valid_latency = valid_latency;
  return collector->push(event);
}

bool collector_push_buffer_event(Collector* collector, int kind, std::uint64_t count) {
  StatsEvent event;
  event.kind = kind == 0   ? StatsEventKind::kLateDropped
               : kind == 1 ? StatsEventKind::kOverflowDropped
                           : StatsEventKind::kExpiredMissing;
  event.count = count;
  return collector->push(event);
}

bool collector_overflowed(const Collector* collector) { return collector->overflow.load(); }

bool collector_submit_snapshots(Collector* collector, const SenderSummary& sender,
                                const ReceiverSummary& receiver, const BufferStats* buffer) {
  try {
    auto data = std::make_shared<SnapshotData>();
    data->sender = sender;
    data->receiver = receiver;
    if (buffer != nullptr) {
      data->buffer = *buffer;
      data->has_buffer = true;
    }
    bool ok = true;
    const StatsEventKind kinds[3] = {StatsEventKind::kSenderSnapshot,
                                     StatsEventKind::kReceiverSnapshot,
                                     StatsEventKind::kBufferSnapshot};
    for (const StatsEventKind kind : kinds) {
      StatsEvent event;
      event.kind = kind;
      event.snapshot = data;
      if (!collector->push(event)) {
        ok = false;
      }
    }
    return ok;
  } catch (const std::exception& exception) {
    collector->record_failure(exception.what());
    return false;
  } catch (...) {
    collector->record_failure("snapshot submission exception");
    return false;
  }
}

Report collector_finish(Collector* collector, bool cancelled, bool runtime_error,
                        bool all_offers_resolved, const std::string& abort_reason) {
  {
    std::lock_guard<std::mutex> lock(collector->finish_mutex);
    collector->finish_cancelled = cancelled;
    collector->finish_runtime_error = runtime_error;
    collector->finish_all_offers_resolved = all_offers_resolved;
    collector->finish_abort_reason = abort_reason;
  }
  collector->queue.close();
  if (collector->thread.joinable()) {
    collector->thread.join();
  }
  return collector->report_;
}

}  // namespace internal
}  // namespace jitterlab
