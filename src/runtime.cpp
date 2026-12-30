#include "jitterlab/runtime.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

#include "jitterlab/protocol.hpp"

namespace jitterlab {

namespace {

std::atomic<int> g_pending_signal{0};
static_assert(std::atomic<int>::is_always_lock_free,
              "signal flag must be lock-free in a signal handler");

void handle_termination_signal(int sig) {
  int expected = 0;
  // A second signal exits immediately: the run already had a chance to unwind.
  if (!g_pending_signal.compare_exchange_strong(expected, sig, std::memory_order_relaxed)) {
    _exit(128 + sig);
  }
}

bool install_one_handler(int sig, std::string* error) {
  struct sigaction action {};
  action.sa_handler = handle_termination_signal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  if (sigaction(sig, &action, nullptr) != 0) {
    if (error != nullptr) {
      *error = std::string("sigaction failed: ") + std::strerror(errno);
    }
    return false;
  }
  return true;
}

}  // namespace

bool install_signal_handlers(std::string* error) {
  if (error != nullptr) {
    error->clear();
  }
  struct sigaction ignore {};
  ignore.sa_handler = SIG_IGN;
  sigemptyset(&ignore.sa_mask);
  ignore.sa_flags = 0;
  if (sigaction(SIGPIPE, &ignore, nullptr) != 0) {
    if (error != nullptr) {
      *error = std::string("sigaction(SIGPIPE) failed: ") + std::strerror(errno);
    }
    return false;
  }
  if (!install_one_handler(SIGINT, error)) {
    return false;
  }
  if (!install_one_handler(SIGTERM, error)) {
    return false;
  }
  return true;
}

int pending_signal() { return g_pending_signal.load(std::memory_order_relaxed); }

void reset_signal_state() { g_pending_signal.store(0, std::memory_order_relaxed); }

void RunControl::request_stop() {
  stop_.store(true, std::memory_order_release);
  cv_.notify_all();
}

bool RunControl::stop_requested() const { return stop_.load(std::memory_order_acquire); }

const std::atomic<bool>* RunControl::stop_flag() const { return &stop_; }

void RunControl::wake_all() { cv_.notify_all(); }

bool RunControl::wait_for(std::chrono::nanoseconds timeout) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (stop_.load(std::memory_order_acquire)) {
    return true;
  }
  // Any notify (stop or wake_all) ends the wait early; callers recheck their own state.
  cv_.wait_for(lock, timeout);
  return stop_.load(std::memory_order_acquire);
}

ErrorSlot& RunControl::errors() { return errors_; }

const ErrorSlot& RunControl::errors() const { return errors_; }

void RunControl::set_terminal_cause(TerminalCause cause, const std::string& detail) {
  if (cause == TerminalCause::kNone) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  if (terminal_cause_ != TerminalCause::kNone) {
    return;
  }
  terminal_cause_ = cause;
  terminal_detail_ = detail;
}

TerminalCause RunControl::terminal_cause() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return terminal_cause_;
}

std::string RunControl::terminal_detail() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return terminal_detail_;
}

void ErrorSlot::set(const std::string& role, const std::string& message) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (has_error_) {
    return;
  }
  has_error_ = true;
  role_ = role;
  message_ = message;
}

bool ErrorSlot::has_error() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return has_error_;
}

std::string ErrorSlot::role() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return role_;
}

std::string ErrorSlot::message() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return message_;
}

std::string ErrorSlot::describe() const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!has_error_) {
    return std::string();
  }
  if (role_.empty()) {
    return message_;
  }
  return role_ + ": " + message_;
}

void ErrorSlot::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  has_error_ = false;
  role_.clear();
  message_.clear();
}

bool validate_benchmark_config(const ReportConfig& config, std::string* error) {
  auto fail = [&](const std::string& message) {
    if (error != nullptr) {
      *error = message;
    }
    return false;
  };
  if (error != nullptr) {
    error->clear();
  }
  if (config.rate_pps < 1 || config.rate_pps > 100000) {
    return fail("rate_pps must be in [1, 100000]");
  }
  if (config.duration_s < 1 || config.duration_s > 600) {
    return fail("duration_s must be in [1, 600]");
  }
  const std::uint64_t offered = static_cast<std::uint64_t>(config.rate_pps) *
                                static_cast<std::uint64_t>(config.duration_s);
  if (offered > kMaxOfferedPackets) {
    return fail("rate_pps * duration_s must not exceed 10000000");
  }
  if (config.payload_bytes > kMaxPayload) {
    return fail("payload_bytes must be in [0, 1428]");
  }
  if (config.loss_bp > 10000) {
    return fail("loss_bp must be in [0, 10000]");
  }
  if (config.burst_loss_bp > 10000) {
    return fail("burst_loss_bp must be in [0, 10000]");
  }
  if (config.reorder_bp > 10000) {
    return fail("reorder_bp must be in [0, 10000]");
  }
  if (config.burst_length < 1 || config.burst_length > 1000) {
    return fail("burst_length must be in [1, 1000]");
  }
  if (config.delay_ns > kMaxDelayNs) {
    return fail("delay_ns must not exceed 60000000000");
  }
  if (config.jitter_ns > kMaxDelayNs) {
    return fail("jitter_ns must not exceed 60000000000");
  }
  if (config.playout_delay_ns > kMaxDelayNs) {
    return fail("playout_delay_ns must not exceed 60000000000");
  }
  if (config.buffer_capacity_packets < 1 || config.buffer_capacity_packets > 1048576) {
    return fail("buffer_capacity_packets must be in [1, 1048576]");
  }
  return true;
}

namespace internal {
namespace {

struct ArrivalItem {
  std::uint32_t sequence = 0;
  std::uint64_t tx_ns = 0;
  std::uint64_t rx_ns = 0;
};

}  // namespace

struct RecvQueue {
  explicit RecvQueue(std::size_t capacity) : capacity(capacity) {}

  bool try_push(const ArrivalItem& item) {
    std::lock_guard<std::mutex> lock(mutex);
    if (closed || items.size() >= capacity) {
      return false;
    }
    items.push_back(item);
    not_empty.notify_one();
    return true;
  }

  bool try_pop(ArrivalItem& out) {
    std::lock_guard<std::mutex> lock(mutex);
    if (items.empty()) {
      return false;
    }
    out = items.front();
    items.pop_front();
    return true;
  }

  bool wait_pop(ArrivalItem& out, int timeout_ms, const std::atomic<bool>* stop) {
    std::unique_lock<std::mutex> lock(mutex);
    const auto ready = [&] {
      return !items.empty() || closed || (stop != nullptr && stop->load());
    };
    if (timeout_ms < 0) {
      not_empty.wait(lock, ready);
    } else {
      not_empty.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready);
    }
    if (stop != nullptr && stop->load()) {
      return false;
    }
    if (items.empty()) {
      return false;
    }
    out = items.front();
    items.pop_front();
    return true;
  }

  void close() {
    std::lock_guard<std::mutex> lock(mutex);
    closed = true;
    not_empty.notify_all();
  }

  mutable std::mutex mutex;
  std::condition_variable not_empty;
  std::deque<ArrivalItem> items;
  std::size_t capacity;
  bool closed = false;
};

RecvQueue* recv_queue_create(std::size_t capacity) {
  return new RecvQueue(capacity);
}

void recv_queue_destroy(RecvQueue* queue) { delete queue; }

bool recv_queue_try_push(RecvQueue* queue, std::uint32_t seq, std::uint64_t tx_ns,
                         std::uint64_t rx_ns) {
  return queue->try_push(ArrivalItem{seq, tx_ns, rx_ns});
}

bool recv_queue_try_pop(RecvQueue* queue, std::uint32_t* seq, std::uint64_t* tx_ns,
                        std::uint64_t* rx_ns) {
  ArrivalItem item;
  if (!queue->try_pop(item)) {
    return false;
  }
  *seq = item.sequence;
  *tx_ns = item.tx_ns;
  *rx_ns = item.rx_ns;
  return true;
}

bool recv_queue_wait_pop(RecvQueue* queue, std::uint32_t* seq, std::uint64_t* tx_ns,
                         std::uint64_t* rx_ns, int timeout_ms,
                         const std::atomic<bool>* stop) {
  ArrivalItem item;
  if (!queue->wait_pop(item, timeout_ms, stop)) {
    return false;
  }
  *seq = item.sequence;
  *tx_ns = item.tx_ns;
  *rx_ns = item.rx_ns;
  return true;
}

void recv_queue_close(RecvQueue* queue) { queue->close(); }

std::size_t recv_queue_size(RecvQueue* queue) {
  std::lock_guard<std::mutex> lock(queue->mutex);
  return queue->items.size();
}

bool recv_queue_closed(RecvQueue* queue) {
  std::lock_guard<std::mutex> lock(queue->mutex);
  return queue->closed;
}

}  // namespace internal
}  // namespace jitterlab
