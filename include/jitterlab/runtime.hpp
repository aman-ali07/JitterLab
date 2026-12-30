#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>

#include "jitterlab/impairment.hpp"
#include "jitterlab/report.hpp"
#include "jitterlab/transport.hpp"

namespace jitterlab {

// First fatal error wins; later errors never overwrite it. Thread-safe.
class ErrorSlot {
 public:
  void set(const std::string& role, const std::string& message);
  bool has_error() const;
  std::string role() const;
  std::string message() const;
  std::string describe() const;  // "<role>: <message>" or empty when unset
  void clear();

 private:
  mutable std::mutex mutex_;
  bool has_error_ = false;
  std::string role_;
  std::string message_;
};

// Bounded multi-producer/multi-consumer queue guarded by mutex + condition variable.
// Producers use try_push only; close() is called only after all producers have joined.
template <typename T>
class BoundedQueue {
 public:
  explicit BoundedQueue(std::size_t capacity) : capacity_(capacity) {}

  BoundedQueue(const BoundedQueue&) = delete;
  BoundedQueue& operator=(const BoundedQueue&) = delete;

  bool try_push(const T& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_ || items_.size() >= capacity_) {
      return false;
    }
    items_.push_back(value);
    not_empty_.notify_one();
    return true;
  }

  bool try_pop(T& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (items_.empty()) {
      return false;
    }
    out = std::move(items_.front());
    items_.pop_front();
    return true;
  }

  // Waits until an item is available, the queue is closed and drained, or stop becomes true.
  // stop is a plain atomic set from outside the queue, so poll it with a short bounded wait;
  // push/close still wake immediately through not_empty_.
  bool wait_pop(T& out, const std::atomic<bool>& stop) {
    std::unique_lock<std::mutex> lock(mutex_);
    while (items_.empty() && !closed_ && !stop.load()) {
      not_empty_.wait_for(lock, std::chrono::milliseconds(5));
    }
    if (items_.empty()) {
      return false;
    }
    out = std::move(items_.front());
    items_.pop_front();
    return true;
  }

  void close() {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    not_empty_.notify_all();
  }

  void wake_all() { not_empty_.notify_all(); }

  bool closed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return closed_;
  }

  std::size_t size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return items_.size();
  }

  std::size_t capacity() const { return capacity_; }

 private:
  mutable std::mutex mutex_;
  std::condition_variable not_empty_;
  std::deque<T> items_;
  std::size_t capacity_;
  bool closed_ = false;
};

// Process-wide SIGINT/SIGTERM handling. The signal handler only writes a lock-free flag
// and ignores SIGPIPE; a second signal calls _exit(128 + sig). The orchestrator polls
// pending_signal() and owns a RunControl; workers only read the stop flag.
bool install_signal_handlers(std::string* error = nullptr);
int pending_signal();  // 0 when no signal has been received
void reset_signal_state();  // test seam only

// First terminal cause wins for a benchmark/sender/receiver run.
enum class TerminalCause {
  kNone,
  kCompleted,
  kCancelled,
  kSignal,
  kRuntimeError,
};

// Single orchestrator-owned run control. Worker threads share only the immutable stop flag;
// all mutable cause/error state is guarded here. Waiters use bounded <=5 ms polls and the
// orchestrator calls wake_all() on stop.
class RunControl {
 public:
  void request_stop();
  bool stop_requested() const;
  const std::atomic<bool>* stop_flag() const;
  void wake_all();
  // Waits up to timeout for a wake; returns stop_requested(). Callers recheck their own
  // state after waking.
  bool wait_for(std::chrono::nanoseconds timeout);

  ErrorSlot& errors();
  const ErrorSlot& errors() const;

  void set_terminal_cause(TerminalCause cause, const std::string& detail = std::string());
  TerminalCause terminal_cause() const;
  std::string terminal_detail() const;

 private:
  std::atomic<bool> stop_{false};
  ErrorSlot errors_;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  TerminalCause terminal_cause_ = TerminalCause::kNone;
  std::string terminal_detail_;
};

bool validate_benchmark_config(const ReportConfig& config, std::string* error = nullptr);

struct BenchmarkRun {
  Report report;
  bool runtime_error = false;  // socket/thread/system failure (CLI exit class 2)
  std::string error;
};

// Runs one real IPv4 loopback benchmark with sender-side impairment, real UDP sockets, and
// 3 worker threads (raw) or 4 worker threads (buffered playout). On cancellation the partial
// report is marked aborted; otherwise it is completed or incomplete based on accounting checks.
BenchmarkRun run_benchmark(const ReportConfig& config,
                           const std::atomic<bool>* cancel = nullptr,
                           RunControl* control = nullptr);

struct SenderConfig {
  std::string host = "127.0.0.1";
  std::uint16_t port = 0;
  std::optional<std::uint32_t> duration_s;  // nullopt = run until cancelled
  std::uint32_t payload_bytes = 256;
  ImpairmentParams impairment;  // impairment.rate_pps is the send rate
  std::optional<std::uint64_t> session_id;  // nullopt = CSPRNG nonzero ID
};

struct SenderSummary {
  std::uint64_t session_id = 0;
  std::uint64_t offered = 0;
  std::uint64_t planned_loss_drops = 0;
  std::uint64_t planned_burst_drops = 0;
  std::uint64_t planned_reorder_eligible_pairs = 0;
  std::uint64_t planned_reorder_pairs = 0;
  std::uint64_t send_attempts = 0;
  std::uint64_t sent_ok = 0;
  std::uint64_t send_errors = 0;
  std::uint64_t scheduler_late_sends = 0;
  std::optional<double> scheduler_lateness_mean_ns;
  std::optional<std::uint64_t> scheduler_lateness_max_ns;
};

struct SenderRun {
  bool ok = false;
  bool runtime_error = false;
  bool interrupted = false;
  std::string error;
  SenderSummary summary;
};

// raw_socket may be a caller-owned (orchestrator-owned) socket; null opens a private one.
SenderRun run_sender(const SenderConfig& config, const std::atomic<bool>* cancel = nullptr,
                     UdpSocket* raw_socket = nullptr);

struct ReceiverConfig {
  std::string bind_host = "127.0.0.1";
  std::uint16_t port = 0;
  std::optional<std::uint32_t> duration_s;  // timing starts at first accepted valid packet
  std::uint64_t playout_delay_ns = 0;       // 0 = raw; >0 requires rate_pps > 0
  std::uint32_t rate_pps = 0;
  std::uint32_t buffer_capacity_packets = 4096;
  std::optional<std::uint64_t> session_id;  // nullopt = latch first valid session
};

struct ReceiverSummary {
  bool buffered = false;
  bool has_session = false;
  std::uint64_t session_id = 0;
  std::uint64_t datagrams_total = 0;
  std::uint64_t invalid_short = 0;
  std::uint64_t invalid_magic = 0;
  std::uint64_t invalid_version = 0;
  std::uint64_t invalid_flags = 0;
  std::uint64_t invalid_oversized = 0;
  std::uint64_t invalid_payload_size = 0;
  std::uint64_t foreign_session = 0;
  std::uint64_t valid_datagrams = 0;
  std::uint64_t unique_arrivals = 0;
  std::uint64_t duplicates = 0;
  std::uint64_t out_of_order = 0;
  std::uint64_t stale_outside_window = 0;
  std::uint64_t admission_drops = 0;
  std::uint64_t clock_violations = 0;

  std::uint64_t delivered = 0;
  std::uint64_t delivered_out_of_order = 0;
  std::optional<double> ordered_delivery_ratio;
  std::uint64_t buffer_admitted = 0;
  std::uint64_t buffer_late_dropped = 0;
  std::uint64_t buffer_overflow_dropped = 0;
  std::uint64_t buffer_expired_missing = 0;
  std::optional<std::uint64_t> occupancy_peak_packets;
  std::optional<double> occupancy_mean_packets;
  std::optional<std::uint64_t> occupancy_end_packets;

  bool percentiles_valid = true;
  std::uint64_t wire_samples = 0;
  std::optional<double> wire_mean_ns;
  std::optional<std::uint64_t> wire_p50_ns;
  std::optional<std::uint64_t> wire_p95_ns;
  std::optional<std::uint64_t> wire_p99_ns;
  std::optional<std::uint64_t> wire_max_ns;
  std::uint64_t delivery_samples = 0;
  std::optional<double> delivery_mean_ns;
  std::optional<std::uint64_t> delivery_p50_ns;
  std::optional<std::uint64_t> delivery_p95_ns;
  std::optional<std::uint64_t> delivery_p99_ns;
  std::optional<std::uint64_t> delivery_max_ns;
  std::uint64_t wire_jitter_samples = 0;
  std::optional<std::uint64_t> wire_jitter_ns;
};

struct ReceiverRun {
  bool ok = false;
  bool runtime_error = false;
  bool interrupted = false;
  std::string error;
  ReceiverSummary summary;
};

ReceiverRun run_receiver(const ReceiverConfig& config, const std::atomic<bool>* cancel = nullptr);

}  // namespace jitterlab
