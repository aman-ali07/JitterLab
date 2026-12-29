#include "jitterlab/runtime.hpp"

#include <sys/random.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "jitterlab/clock.hpp"
#include "jitterlab/jitter_buffer.hpp"
#include "jitterlab/metrics.hpp"
#include "jitterlab/protocol.hpp"
#include "jitterlab/report.hpp"
#include "jitterlab/transport.hpp"

#ifndef JITTERLAB_BUILD_TYPE
#define JITTERLAB_BUILD_TYPE "unknown"
#endif
#ifndef JITTERLAB_SANITIZERS
#define JITTERLAB_SANITIZERS "none"
#endif

namespace jitterlab {
namespace internal {

struct Collector;
struct RecvQueue;

RecvQueue* recv_queue_create(std::size_t capacity);
void recv_queue_destroy(RecvQueue* queue);
bool recv_queue_wait_pop(RecvQueue* queue, std::uint32_t* seq, std::uint64_t* tx_ns,
                         std::uint64_t* rx_ns, int timeout_ms,
                         const std::atomic<bool>* stop);
void recv_queue_close(RecvQueue* queue);
std::size_t recv_queue_size(RecvQueue* queue);
bool recv_queue_closed(RecvQueue* queue);
bool recv_queue_try_pop(RecvQueue* queue, std::uint32_t* seq, std::uint64_t* tx_ns,
                        std::uint64_t* rx_ns);

Collector* collector_create(const ReportConfig& config, ErrorSlot* errors,
                            std::atomic<bool>* stop, std::string* error);
void collector_destroy(Collector* collector);
bool collector_push_delivery(Collector* collector, std::uint32_t seq, std::uint64_t tx_ns,
                             std::uint64_t playout_ns, bool valid_latency);
bool collector_push_buffer_event(Collector* collector, int kind, std::uint64_t count);
bool collector_overflowed(const Collector* collector);
bool collector_submit_snapshots(Collector* collector, const SenderSummary& sender,
                                const ReceiverSummary& receiver, const BufferStats* buffer);
Report collector_finish(Collector* collector, bool cancelled, bool runtime_error,
                        bool all_offers_resolved, const std::string& abort_reason);

void run_benchmark_receiver(UdpSocket* socket, const ReportConfig& config,
                            std::uint64_t session_id, Collector* collector, RecvQueue* recv_q,
                            ErrorSlot* errors, std::atomic<bool>* stop,
                            const std::atomic<bool>* graceful_stop, ReceiverSummary* summary);

}  // namespace internal

namespace {

constexpr std::uint64_t kGraceMarginNs = 100000000ULL;
constexpr int kRecvQueueCapacity = 4096;

std::string non_empty_or_unknown(const char* value) {
  if (value == nullptr || value[0] == '\0') {
    return "unknown";
  }
  return std::string(value);
}

bool random_nonzero_u64(std::uint64_t* value_out, std::string* error) {
  for (;;) {
    std::uint64_t value = 0;
    const ssize_t got = getrandom(&value, sizeof(value), 0);
    if (got < 0) {
      const int saved = errno;
      if (saved == EINTR) {
        continue;
      }
      if (error != nullptr) {
        *error = std::string("getrandom failed: ") + std::strerror(saved);
      }
      return false;
    }
    if (static_cast<std::size_t>(got) != sizeof(value)) {
      continue;
    }
    if (value == 0) {
      continue;
    }
    *value_out = value;
    return true;
  }
}

ReportEnvironment collect_environment() {
  ReportEnvironment env;
  utsname info{};
  if (uname(&info) == 0) {
    env.os = non_empty_or_unknown(info.sysname);
    env.kernel = non_empty_or_unknown(info.release);
    env.arch = non_empty_or_unknown(info.machine);
  }
  const long logical_cpus = sysconf(_SC_NPROCESSORS_ONLN);
  env.logical_cpus = logical_cpus > 0 ? static_cast<std::uint32_t>(logical_cpus) : 1u;
#ifdef __clang__
  env.compiler = non_empty_or_unknown(__clang_version__);
#else
  env.compiler = non_empty_or_unknown(__VERSION__);
#endif
  env.build_type = non_empty_or_unknown(JITTERLAB_BUILD_TYPE);
  const std::string sanitizers = JITTERLAB_SANITIZERS;
  env.sanitizers = (sanitizers.empty() || sanitizers == "none") ? "none" : sanitizers;
  return env;
}

Report make_aborted_report(const ReportConfig& config, const std::string& reason) {
  Report report;
  report.config = config;
  report.environment = collect_environment();
  report.method = ReportMethod{};
  const bool buffered = config.playout_delay_ns > 0;
  report.threading.topology = buffered ? "buffered" : "raw";
  report.threading.thread_count = buffered ? 4 : 3;
  report.buffer.enabled = buffered;
  report.buffer.playout_delay_ns = config.playout_delay_ns;
  report.throughput.window_s = config.duration_s;
  if (config.duration_s >= 1) {
    const ThroughputSummary throughput =
        compute_throughput(0, 0, config.payload_bytes, config.duration_s);
    report.throughput.window_s = throughput.window_s;
    report.throughput.sent_payload_bytes_per_s = throughput.sent_payload_bytes_per_s;
    report.throughput.delivered_payload_bytes_per_s = throughput.delivered_payload_bytes_per_s;
    report.throughput.sent_packets_per_s = throughput.sent_packets_per_s;
    report.throughput.delivered_packets_per_s = throughput.delivered_packets_per_s;
  }
  if (buffered) {
    report.buffer.capacity_packets = config.buffer_capacity_packets;
    report.buffer.admitted = 0;
    report.buffer.delivered = 0;
    report.buffer.late_dropped = 0;
    report.buffer.overflow_dropped = 0;
    report.buffer.expired_missing = 0;
    report.buffer.occupancy_peak_packets = 0;
    report.buffer.occupancy_end_packets = 0;
  }
  report.status = "aborted";
  report.completeness.all_offers_resolved = false;
  report.completeness.checks.push_back("runtime error: " + reason);
  return report;
}

void run_jitter_stage(const ReportConfig& config, internal::RecvQueue* recv_q,
                      internal::Collector* collector, ErrorSlot* errors,
                      std::atomic<bool>* stop, BufferStats* buffer_stats_out) {
  BufferStats stats_result;
  try {
    const std::uint64_t offered_count =
        static_cast<std::uint64_t>(config.rate_pps) *
        static_cast<std::uint64_t>(config.duration_s);
    BufferConfig buffer_config;
    buffer_config.playout_delay_ns = config.playout_delay_ns;
    buffer_config.rate_pps = config.rate_pps;
    buffer_config.capacity_packets = config.buffer_capacity_packets;
    buffer_config.known_end_sequence_exclusive = static_cast<std::uint32_t>(offered_count);
    JitterBuffer buffer(buffer_config);
    SystemClock clock;
    struct TokenInfo {
      std::uint64_t tx_ns = 0;
      bool valid_latency = true;
    };
    std::unordered_map<std::uint64_t, TokenInfo> tx_by_token;
    std::uint64_t next_token = 1;

    auto handle_events = [&](const std::vector<BufferEvent>& events) {
      for (const BufferEvent& event : events) {
        switch (event.kind) {
          case BufferEventKind::kDelivered: {
            auto it = tx_by_token.find(event.token);
            std::uint64_t tx_ns = event.time_ns;
            // A missing token must never fabricate a 0-latency sample; exclude it from latency
            // while still counting the delivery.
            bool valid_latency = false;
            if (it != tx_by_token.end()) {
              tx_ns = it->second.tx_ns;
              valid_latency = it->second.valid_latency;
              tx_by_token.erase(it);
            }
            internal::collector_push_delivery(collector, event.sequence, tx_ns, event.time_ns,
                                              valid_latency);
            break;
          }
          case BufferEventKind::kLateDropped: {
            auto it = tx_by_token.find(event.token);
            if (it != tx_by_token.end()) {
              tx_by_token.erase(it);
            }
            internal::collector_push_buffer_event(collector, 0, 1);
            break;
          }
          case BufferEventKind::kOverflowDropped: {
            auto it = tx_by_token.find(event.token);
            if (it != tx_by_token.end()) {
              tx_by_token.erase(it);
            }
            internal::collector_push_buffer_event(collector, 1, 1);
            break;
          }
          case BufferEventKind::kExpiredMissing:
            internal::collector_push_buffer_event(collector, 2, event.count);
            break;
        }
      }
    };

    // Once anchored, never advance past the deadline of the last offered sequence. Otherwise the
    // idle grace window would let advance() count missing sequences beyond [0, offered_count).
    auto capped_advance_time = [&](std::uint64_t now_ns) -> std::uint64_t {
      if (!buffer.anchored()) {
        return now_ns;
      }
      const std::int32_t end_relative =
          seq_diff(static_cast<std::uint32_t>(offered_count), buffer.anchor_seq());
      if (end_relative <= 0) {
        return now_ns;
      }
      const std::uint64_t last_index = static_cast<std::uint64_t>(end_relative - 1);
      const std::uint64_t last_deadline = buffer_deadline_ns(
          buffer.anchor_time_ns(), config.playout_delay_ns, config.rate_pps, last_index);
      return std::min(now_ns, last_deadline);
    };

    // Buffer timestamps must never regress: insert() advances internally to the arrival time,
    // so any later idle advance must be at least that time and no queued arrival may be
    // processed with an arrival timestamp earlier than the buffer has already advanced to.
    std::uint64_t last_time_ns = 0;

    auto advance_idle = [&](std::uint64_t now_ns) {
      const std::uint64_t target =
          std::max(last_time_ns, capped_advance_time(std::max(last_time_ns, now_ns)));
      last_time_ns = target;
      std::vector<BufferEvent> events;
      buffer.advance(target, events);
      handle_events(events);
    };

    auto process_arrival = [&](std::uint32_t sequence, std::uint64_t tx_ns,
                               std::uint64_t rx_ns) {
      const std::uint64_t token = next_token++;
      tx_by_token.emplace(token, TokenInfo{tx_ns, rx_ns >= tx_ns});
      const std::uint64_t arrival_ns = std::max(last_time_ns, rx_ns);
      last_time_ns = arrival_ns;
      std::vector<BufferEvent> events;
      buffer.insert(sequence, arrival_ns, token, events);
      handle_events(events);
    };

    bool aborted = false;
    for (;;) {
      if (stop != nullptr && stop->load()) {
        aborted = true;
        // Drain all queued arrivals even on abort; main joins the receiver and closes recv_q
        // before joining us, so the queue eventually becomes closed and empty.
        std::uint32_t sequence = 0;
        std::uint64_t tx_ns = 0;
        std::uint64_t rx_ns = 0;
        if (internal::recv_queue_try_pop(recv_q, &sequence, &tx_ns, &rx_ns)) {
          process_arrival(sequence, tx_ns, rx_ns);
          continue;
        }
        if (internal::recv_queue_closed(recv_q) && internal::recv_queue_size(recv_q) == 0) {
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }
      std::uint32_t sequence = 0;
      std::uint64_t tx_ns = 0;
      std::uint64_t rx_ns = 0;
      const bool got = internal::recv_queue_wait_pop(recv_q, &sequence, &tx_ns, &rx_ns, 2, stop);
      if (got) {
        process_arrival(sequence, tx_ns, rx_ns);
        continue;
      }
      if (stop != nullptr && stop->load()) {
        continue;
      }
      if (internal::recv_queue_size(recv_q) != 0) {
        // Backlog still present: never advance wall clock while queued arrivals wait.
        continue;
      }
      if (internal::recv_queue_closed(recv_q)) {
        break;
      }
      // Idle: no ready queued arrival, so advancing the wall clock cannot expire backlog.
      advance_idle(clock.now_ns());
    }

    if (stop != nullptr && stop->load()) {
      aborted = true;
    }
    if (!aborted) {
      // Normal end: release held packets and expire remaining gaps up to the offered end.
      const std::uint64_t drain_now = std::max(last_time_ns, clock.now_ns());
      last_time_ns = drain_now;
      if (offered_count > 0) {
        std::vector<BufferEvent> events;
        buffer.drain_known(static_cast<std::uint32_t>(offered_count), drain_now, events);
        handle_events(events);
      }
    } else {
      // Aborted: release what is already due, leaving any remaining occupancy as the residual
      // reported for an incomplete/aborted buffered run (no invented trailing expiries).
      advance_idle(clock.now_ns());
    }
    stats_result = buffer.stats();
  } catch (const std::exception& exception) {
    if (errors != nullptr) {
      try {
        errors->set("jitter", exception.what());
      } catch (...) {
      }
    }
    if (stop != nullptr) {
      stop->store(true);
    }
  } catch (...) {
    if (errors != nullptr) {
      try {
        errors->set("jitter", "unknown exception");
      } catch (...) {
      }
    }
    if (stop != nullptr) {
      stop->store(true);
    }
  }
  *buffer_stats_out = stats_result;
}

}  // namespace

BenchmarkRun run_benchmark(const ReportConfig& config, const std::atomic<bool>* cancel) {
  BenchmarkRun run;
  run.report.config = config;

  std::string config_error;
  if (!validate_benchmark_config(config, &config_error)) {
    run.runtime_error = true;
    run.error = "invalid benchmark config: " + config_error;
    run.report = make_aborted_report(config, run.error);
    return run;
  }

  const bool buffered = config.playout_delay_ns > 0;
  const std::uint64_t offered_count =
      static_cast<std::uint64_t>(config.rate_pps) *
      static_cast<std::uint64_t>(config.duration_s);

  // Pin one nonzero session id for both sender and receiver so the benchmark run can only
  // accept its own packets and mismatch is detectable after joins.
  std::uint64_t session_value = 0;
  std::string session_error;
  if (!random_nonzero_u64(&session_value, &session_error)) {
    run.runtime_error = true;
    run.error = "session id: " + session_error;
    run.report = make_aborted_report(config, run.error);
    return run;
  }

  std::string bind_error;
  std::unique_ptr<UdpSocket> receiver_socket =
      UdpSocket::bind_ipv4("127.0.0.1", 0, &bind_error);
  if (receiver_socket == nullptr) {
    run.runtime_error = true;
    run.error = "receiver bind: " + bind_error;
    run.report = make_aborted_report(config, run.error);
    return run;
  }
  const std::uint16_t port = receiver_socket->local_port();

  ErrorSlot errors;
  std::atomic<bool> stop{false};
  std::atomic<bool> receiver_graceful_stop{false};

  std::string collector_error;
  internal::Collector* collector =
      internal::collector_create(config, &errors, &stop, &collector_error);
  if (collector == nullptr) {
    run.runtime_error = true;
    run.error = "collector start: " + collector_error;
    run.report = make_aborted_report(config, run.error);
    return run;
  }

  internal::RecvQueue* recv_q = nullptr;

  ReceiverSummary receiver_summary;
  BufferStats buffer_stats;
  SenderRun sender_run;
  std::mutex wait_mutex;
  std::condition_variable wait_cv;
  bool sender_done = false;

  std::thread jitter_thread;
  std::thread receiver_thread;
  std::thread sender_thread;
  bool jitter_started = false;
  bool receiver_started = false;
  bool sender_started = false;

  auto cleanup = [&]() {
    if (recv_q != nullptr) {
      internal::recv_queue_destroy(recv_q);
      recv_q = nullptr;
    }
    internal::collector_destroy(collector);
    collector = nullptr;
  };

  try {
    if (buffered) {
      recv_q = internal::recv_queue_create(kRecvQueueCapacity);
      jitter_thread = std::thread(run_jitter_stage, std::cref(config), recv_q, collector,
                                  &errors, &stop, &buffer_stats);
      jitter_started = true;
    }
    receiver_thread = std::thread(internal::run_benchmark_receiver, receiver_socket.get(),
                                  std::cref(config), session_value, collector, recv_q, &errors,
                                  &stop, &receiver_graceful_stop, &receiver_summary);
    receiver_started = true;
    sender_thread = std::thread([&]() {
      try {
        SenderConfig sender_config;
        sender_config.host = "127.0.0.1";
        sender_config.port = port;
        sender_config.duration_s = config.duration_s;
        sender_config.payload_bytes = config.payload_bytes;
        sender_config.impairment.seed = config.seed;
        sender_config.impairment.loss_bp = config.loss_bp;
        sender_config.impairment.burst_loss_bp = config.burst_loss_bp;
        sender_config.impairment.burst_length = config.burst_length;
        sender_config.impairment.delay_ns = config.delay_ns;
        sender_config.impairment.jitter_ns = config.jitter_ns;
        sender_config.impairment.reorder_bp = config.reorder_bp;
        sender_config.impairment.rate_pps = config.rate_pps;
        sender_config.session_id = session_value;
        sender_run = run_sender(sender_config, &stop);
      } catch (const std::exception& exception) {
        sender_run.ok = false;
        sender_run.runtime_error = true;
        sender_run.error = std::string("sender exception: ") + exception.what();
      } catch (...) {
        sender_run.ok = false;
        sender_run.runtime_error = true;
        sender_run.error = "sender unknown exception";
      }
      {
        std::lock_guard<std::mutex> lock(wait_mutex);
        sender_done = true;
      }
      if (sender_run.runtime_error) {
        errors.set("sender", sender_run.error);
        stop.store(true);
      }
      wait_cv.notify_all();
    });
    sender_started = true;
  } catch (const std::exception& exception) {
    const std::string reason =
        std::string("failed to start worker thread: ") + exception.what();
    stop.store(true);
    if (sender_started && sender_thread.joinable()) {
      sender_thread.join();
      sender_started = false;
    }
    if (receiver_started && receiver_thread.joinable()) {
      receiver_thread.join();
      receiver_started = false;
    }
    if (recv_q != nullptr) {
      internal::recv_queue_close(recv_q);
    }
    if (jitter_started && jitter_thread.joinable()) {
      jitter_thread.join();
      jitter_started = false;
    }
    errors.set("runtime", reason);
    try {
      internal::collector_submit_snapshots(collector, sender_run.summary, receiver_summary,
                                           buffered ? &buffer_stats : nullptr);
      Report report =
          internal::collector_finish(collector, false, true, false, reason);
      run.report = std::move(report);
      run.report.environment = collect_environment();
    } catch (...) {
      run.report = make_aborted_report(config, reason);
    }
    run.runtime_error = true;
    run.error = reason;
    cleanup();
    return run;
  }

  auto join_workers_for_abort = [&]() {
    if (sender_started && sender_thread.joinable()) {
      sender_thread.join();
      sender_started = false;
    }
    if (receiver_started && receiver_thread.joinable()) {
      receiver_thread.join();
      receiver_started = false;
    }
    if (recv_q != nullptr) {
      internal::recv_queue_close(recv_q);
    }
    if (jitter_started && jitter_thread.joinable()) {
      jitter_thread.join();
      jitter_started = false;
    }
    cleanup();
  };

  auto finish_with_exception = [&](const char* message) -> BenchmarkRun {
    stop.store(true);
    join_workers_for_abort();
    std::string reason;
    try {
      reason = std::string("benchmark exception: ") + message;
    } catch (...) {
      reason = "benchmark exception";
    }
    run.runtime_error = true;
    run.error = reason;
    try {
      run.report = make_aborted_report(config, reason);
    } catch (...) {
      run.report = Report{};
      run.report.config = config;
      run.report.status = "aborted";
    }
    return run;
  };

  try {
    std::unique_lock<std::mutex> lock(wait_mutex);
    for (;;) {
      if (cancel != nullptr && cancel->load()) {
        stop.store(true);
        break;
      }
      if (sender_done) {
        break;
      }
      if (stop.load()) {
        break;
      }
      wait_cv.wait_for(lock, std::chrono::milliseconds(5), [&] {
        return sender_done || stop.load() || (cancel != nullptr && cancel->load());
      });
    }
    lock.unlock();

    bool cancelled = cancel != nullptr && cancel->load();
    if (sender_started && sender_thread.joinable()) {
      sender_thread.join();
      sender_started = false;
    }

    bool stats_overflow = internal::collector_overflowed(collector);
    bool real_error = errors.has_error() && !(stats_overflow && errors.role() == "collector");
    bool runtime_error = real_error;
    std::string error_text = real_error ? errors.describe() : std::string();
    if (cancel != nullptr && cancel->load()) {
      cancelled = true;
    }

    if (!cancelled && !runtime_error) {
      if (!sender_run.ok && !sender_run.interrupted) {
        runtime_error = true;
        error_text = sender_run.error.empty() ? "sender did not complete" : sender_run.error;
      }
    }

    if (!cancelled && !runtime_error && !stats_overflow && !stop.load()) {
      const std::uint64_t grace_ns =
          config.delay_ns + config.jitter_ns + 1ULL + config.playout_delay_ns + kGraceMarginNs;
      const SystemClock clock;
      const std::uint64_t grace_end = clock.now_ns() + grace_ns;
      for (;;) {
        if (cancel != nullptr && cancel->load()) {
          cancelled = true;
          stop.store(true);
          break;
        }
        if (stop.load()) {
          break;
        }
        const std::uint64_t now = clock.now_ns();
        if (now >= grace_end) {
          break;
        }
        const std::uint64_t remaining = grace_end - now;
        const std::uint64_t chunk = std::min<std::uint64_t>(remaining, 10000000ULL);
        std::unique_lock<std::mutex> grace_lock(wait_mutex);
        wait_cv.wait_for(grace_lock, std::chrono::nanoseconds(chunk), [&] {
          return stop.load() || (cancel != nullptr && cancel->load());
        });
      }
    }

    if (cancel != nullptr && cancel->load()) {
      cancelled = true;
      stop.store(true);
    }
    stats_overflow = internal::collector_overflowed(collector);
    real_error = errors.has_error() && !(stats_overflow && errors.role() == "collector");
    if (real_error && !runtime_error) {
      runtime_error = true;
      if (error_text.empty()) {
        error_text = errors.describe();
      }
    }

    const bool abrupt = cancelled || runtime_error || stop.load();
    if (abrupt) {
      stop.store(true);
    } else {
      receiver_graceful_stop.store(true);
    }

    if (receiver_started && receiver_thread.joinable()) {
      receiver_thread.join();
      receiver_started = false;
    }
    if (recv_q != nullptr) {
      internal::recv_queue_close(recv_q);
    }
    if (jitter_started && jitter_thread.joinable()) {
      jitter_thread.join();
      jitter_started = false;
    }

    if (cancel != nullptr && cancel->load()) {
      cancelled = true;
    }
    stats_overflow = internal::collector_overflowed(collector);
    real_error = errors.has_error() && !(stats_overflow && errors.role() == "collector");
    if (real_error && !runtime_error) {
      runtime_error = true;
      if (error_text.empty()) {
        error_text = errors.describe();
      }
    }

    if (sender_run.summary.session_id != receiver_summary.session_id ||
        receiver_summary.session_id != session_value) {
      runtime_error = true;
      if (error_text.empty()) {
        error_text = "session id mismatch: sender=" +
                     std::to_string(sender_run.summary.session_id) +
                     " receiver=" + std::to_string(receiver_summary.session_id) +
                     " expected=" + std::to_string(session_value);
      }
    }

    const bool snapshots_ok = internal::collector_submit_snapshots(
        collector, sender_run.summary, receiver_summary, buffered ? &buffer_stats : nullptr);
    stats_overflow = stats_overflow || internal::collector_overflowed(collector);
    if (!snapshots_ok && !stats_overflow && !runtime_error) {
      runtime_error = true;
      if (error_text.empty()) {
        error_text =
            errors.has_error() ? errors.describe() : std::string("collector snapshot failed");
      }
    }
    const bool all_offers_resolved = !cancelled && !runtime_error && sender_run.ok &&
                                     sender_run.summary.offered == offered_count;
    const std::string abort_reason =
        runtime_error ? error_text : (cancelled ? std::string("cancelled") : std::string());
    Report report = internal::collector_finish(collector, cancelled, runtime_error,
                                               all_offers_resolved, abort_reason);
    const bool overflow_flagged = report.completeness.stats_queue_overflow;

    run.report = std::move(report);
    run.report.environment = collect_environment();
    run.runtime_error = runtime_error;
    if (runtime_error) {
      run.error = error_text;
    } else if (cancelled) {
      run.error = "cancelled";
    } else if (overflow_flagged) {
      run.error = "stats queue overflow";
    } else {
      run.error.clear();
    }
    cleanup();
    return run;
  } catch (const std::exception& exception) {
    return finish_with_exception(exception.what());
  } catch (...) {
    return finish_with_exception("unknown exception");
  }
}

}  // namespace jitterlab
