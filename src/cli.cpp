#include "jitterlab/cli.hpp"

#include <arpa/inet.h>
#include <pthread.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "jitterlab/impairment.hpp"
#include "jitterlab/report.hpp"
#include "jitterlab/runtime.hpp"

namespace jitterlab {
namespace {

constexpr int kExitOk = 0;
constexpr int kExitUsage = 1;
constexpr int kExitRuntime = 2;
constexpr int kExitIntegrity = 3;
constexpr int kExitSigint = 130;
constexpr int kExitSigterm = 143;

constexpr std::uint64_t kNsPerMs = 1000000ULL;
constexpr const char* kVersion = "1.0.0";

int signal_exit_code(int sig) {
  if (sig == SIGINT) {
    return kExitSigint;
  }
  if (sig == SIGTERM) {
    return kExitSigterm;
  }
  return 0;
}

// Blocks SIGINT/SIGTERM in the calling thread (and threads spawned afterwards, which inherit the
// mask) and consumes them synchronously in a joinable watcher thread via sigtimedwait. Avoids
// reading signal-handler state from another thread (no data race).
class SignalWatcher {
 public:
  SignalWatcher() {
    sigemptyset(&signal_set_);
    sigaddset(&signal_set_, SIGINT);
    sigaddset(&signal_set_, SIGTERM);
    if (pthread_sigmask(SIG_BLOCK, &signal_set_, &old_mask_) != 0) {
      throw std::runtime_error("failed to block SIGINT/SIGTERM");
    }
    try {
      watcher_ = std::thread([this] { watch(); });
    } catch (...) {
      pthread_sigmask(SIG_SETMASK, &old_mask_, nullptr);
      throw;
    }
  }

  ~SignalWatcher() { stop(); }

  SignalWatcher(const SignalWatcher&) = delete;
  SignalWatcher& operator=(const SignalWatcher&) = delete;

  const std::atomic<bool>* cancel_flag() const { return &cancel_; }

  int signal() const { return seen_signal_.load(); }

  void stop() {
    if (stopped_) {
      return;
    }
    stop_.store(true);
    if (watcher_.joinable()) {
      watcher_.join();
    }
    pthread_sigmask(SIG_SETMASK, &old_mask_, nullptr);
    stopped_ = true;
  }

 private:
  void watch() {
    const timespec timeout{0, 5 * 1000 * 1000};  // 5 ms poll so stop() is noticed promptly.
    while (!stop_.load()) {
      siginfo_t info{};
      const int sig = sigtimedwait(&signal_set_, &info, &timeout);
      if (sig == SIGINT || sig == SIGTERM) {
        seen_signal_.store(sig);
        cancel_.store(true);
        return;
      }
      if (sig < 0 && (errno == EINTR || errno == EAGAIN)) {
        continue;
      }
      if (sig < 0) {
        return;
      }
    }
  }

  sigset_t signal_set_{};
  sigset_t old_mask_{};
  bool stopped_ = false;
  std::atomic<bool> cancel_ {false};
  std::atomic<int> seen_signal_ {0};
  std::atomic<bool> stop_ {false};
  std::thread watcher_;
};

using RawValues = std::map<std::string, std::string>;

int usage_error(const std::string& message) {
  std::cerr << "jitterlab: " << message << '\n'
            << "Run 'jitterlab --help' for usage.\n";
  return kExitUsage;
}

void print_rendered(const std::string& text) {
  std::cout << text;
  if (text.empty() || text.back() != '\n') {
    std::cout << '\n';
  }
}

bool parse_raw_args(int argc, char** argv, int start, const std::set<std::string>& allowed,
                    RawValues* out, std::string* error) {
  for (int i = start; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg.size() < 3 || arg.compare(0, 2, "--") != 0) {
      *error = "unexpected argument: " + arg;
      return false;
    }
    const std::string name = arg.substr(2);
    if (allowed.find(name) == allowed.end()) {
      *error = "unknown flag: " + arg;
      return false;
    }
    if (out->find(name) != out->end()) {
      *error = "duplicate flag (conflicting values): " + arg;
      return false;
    }
    if (i + 1 >= argc) {
      *error = "missing value for " + arg;
      return false;
    }
    const std::string value = argv[++i];
    if (value.compare(0, 2, "--") == 0) {
      *error = "missing value for " + arg;
      return false;
    }
    (*out)[name] = value;
  }
  return true;
}

// Unsigned decimal digits only: rejects signs, whitespace, trailing junk, and overflow.
bool parse_u64_decimal(const std::string& text, std::uint64_t* out) {
  if (text.empty()) {
    return false;
  }
  std::uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return false;
    }
    const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
    if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10ULL) {
      return false;
    }
    value = value * 10ULL + digit;
  }
  *out = value;
  return true;
}

bool read_u64(const RawValues& values, const char* name, bool required, std::uint64_t def,
              std::uint64_t min_value, std::uint64_t max_value, std::uint64_t* out,
              std::string* error) {
  const auto it = values.find(name);
  if (it == values.end()) {
    if (required) {
      *error = std::string("missing required flag --") + name;
      return false;
    }
    *out = def;
    return true;
  }
  std::uint64_t parsed = 0;
  if (!parse_u64_decimal(it->second, &parsed)) {
    *error = std::string("invalid value for --") + name + ": '" + it->second +
             "' (expected unsigned decimal integer)";
    return false;
  }
  if (parsed < min_value || parsed > max_value) {
    std::ostringstream message;
    message << "value for --" << name << " out of range: " << it->second << " (expected "
            << min_value << ".." << max_value << ")";
    *error = message.str();
    return false;
  }
  *out = parsed;
  return true;
}

bool read_optional_u64(const RawValues& values, const char* name, std::uint64_t min_value,
                       std::uint64_t max_value, std::optional<std::uint64_t>* out,
                       std::string* error) {
  const auto it = values.find(name);
  if (it == values.end()) {
    out->reset();
    return true;
  }
  std::uint64_t parsed = 0;
  if (!parse_u64_decimal(it->second, &parsed)) {
    *error = std::string("invalid value for --") + name + ": '" + it->second +
             "' (expected unsigned decimal integer)";
    return false;
  }
  if (parsed < min_value || parsed > max_value) {
    std::ostringstream message;
    message << "value for --" << name << " out of range: " << it->second << " (expected "
            << min_value << ".." << max_value << ")";
    *error = message.str();
    return false;
  }
  *out = parsed;
  return true;
}

bool read_string(const RawValues& values, const char* name, bool required,
                 const std::string& def, std::string* out, std::string* error) {
  const auto it = values.find(name);
  if (it == values.end()) {
    if (required) {
      *error = std::string("missing required flag --") + name;
      return false;
    }
    *out = def;
    return true;
  }
  *out = it->second;
  return true;
}

// Percentage string: 0..100 with at most two fractional digits, converted exactly to basis points.
bool parse_percent_bp(const std::string& text, std::uint32_t* out) {
  const std::size_t dot = text.find('.');
  const std::string whole_part = dot == std::string::npos ? text : text.substr(0, dot);
  std::uint64_t whole = 0;
  if (!parse_u64_decimal(whole_part, &whole)) {
    return false;
  }
  std::uint64_t frac = 0;
  if (dot != std::string::npos) {
    const std::string frac_part = text.substr(dot + 1);
    if (frac_part.empty() || frac_part.size() > 2) {
      return false;
    }
    for (const char c : frac_part) {
      if (c < '0' || c > '9') {
        return false;
      }
      frac = frac * 10ULL + static_cast<std::uint64_t>(c - '0');
    }
    if (frac_part.size() == 1) {
      frac *= 10ULL;
    }
  }
  if (whole > 100 || (whole == 100 && frac != 0)) {
    return false;
  }
  const std::uint64_t bp = whole * 100ULL + frac;
  if (bp > 10000ULL) {
    return false;
  }
  *out = static_cast<std::uint32_t>(bp);
  return true;
}

bool read_percent_bp(const RawValues& values, const char* name, std::uint32_t* out,
                     std::string* error) {
  const auto it = values.find(name);
  if (it == values.end()) {
    *out = 0;
    return true;
  }
  std::uint32_t parsed = 0;
  if (!parse_percent_bp(it->second, &parsed)) {
    *error = std::string("invalid percentage for --") + name + ": '" + it->second +
             "' (expected 0-100 with at most 2 decimal digits)";
    return false;
  }
  *out = parsed;
  return true;
}

bool read_ms(const RawValues& values, const char* name, std::uint64_t* out_ns,
             std::string* error) {
  std::uint64_t ms = 0;
  if (!read_u64(values, name, false, 0, 0, 60000, &ms, error)) {
    return false;
  }
  *out_ns = ms * kNsPerMs;
  return true;
}

// v1 supports IPv4 loopback only: an IPv4 literal whose first octet is 127.
bool validate_loopback_ipv4(const std::string& text, const char* flag, std::string* error) {
  in_addr address {};
  if (text.empty() || inet_pton(AF_INET, text.c_str(), &address) != 1) {
    *error = std::string("invalid IPv4 address for --") + flag + ": '" + text + "'";
    return false;
  }
  if ((ntohl(address.s_addr) >> 24) != 127) {
    *error = std::string("non-loopback IPv4 address for --") + flag + ": '" + text +
             "' (loopback 127.0.0.0/8 required)";
    return false;
  }
  return true;
}

// True when both output flags refer to the same path (raw or lexically normalized absolute).
// Sets error when a path cannot be resolved to an absolute path.
bool same_output_path(const std::string& first, const std::string& second, std::string* error) {
  if (first == second) {
    return true;
  }
  std::error_code first_error;
  std::error_code second_error;
  const std::filesystem::path first_path = std::filesystem::absolute(first, first_error);
  const std::filesystem::path second_path = std::filesystem::absolute(second, second_error);
  if (first_error || second_error) {
    const std::error_code& failed = first_error ? first_error : second_error;
    *error = "cannot resolve output path: " + failed.message();
    return false;
  }
  return first_path.lexically_normal() == second_path.lexically_normal();
}

// Overflow-safe check of rate * duration <= kMaxOfferedPackets (duration >= 1 validated).
bool check_offered_cap(std::uint64_t rate, std::uint64_t duration, std::string* error) {
  if (duration == 0 || rate > kMaxOfferedPackets / duration) {
    *error = "rate * duration must not exceed 10000000 offered packets";
    return false;
  }
  return true;
}

std::string format_opt_double(const std::optional<double>& value, int precision) {
  if (!value) {
    return "null";
  }
  std::ostringstream out;
  out << std::fixed << std::setprecision(precision) << *value;
  return out.str();
}

std::string format_opt_u64(const std::optional<std::uint64_t>& value) {
  return value ? std::to_string(*value) : std::string("null");
}

void print_sender_summary(const SenderSummary& summary) {
  std::cout << "JitterLab sender summary (sender-side impairment before sendto; no delivery "
               "or wire-loss claim)\n"
            << "session_id: " << summary.session_id << '\n'
            << "offered: " << summary.offered << '\n'
            << "planned_loss_drops: " << summary.planned_loss_drops << '\n'
            << "planned_burst_drops: " << summary.planned_burst_drops << '\n'
            << "send_attempts: " << summary.send_attempts << '\n'
            << "sent_ok: " << summary.sent_ok << '\n'
            << "send_errors: " << summary.send_errors << '\n'
            << "scheduler_late_sends: " << summary.scheduler_late_sends << '\n'
            << "scheduler_lateness_mean_ns: "
            << format_opt_double(summary.scheduler_lateness_mean_ns, 2) << '\n'
            << "scheduler_lateness_max_ns: " << format_opt_u64(summary.scheduler_lateness_max_ns)
            << '\n';
}

void print_receiver_summary(const ReceiverSummary& summary) {
  const std::uint64_t invalid_total =
      summary.invalid_short + summary.invalid_magic + summary.invalid_version +
      summary.invalid_flags + summary.invalid_oversized + summary.invalid_payload_size +
      summary.invalid_session;
  std::cout << "JitterLab receiver observational summary (standalone; sequence gaps are not "
               "counted as packet loss and no end-to-end fraction is claimed)\n"
            << "topology: " << (summary.buffered ? "buffered" : "raw") << '\n'
            << "session_id: "
            << (summary.has_session ? std::to_string(summary.session_id) : std::string("none"))
            << '\n'
            << "datagrams_total: " << summary.datagrams_total << '\n'
            << "valid_datagrams: " << summary.valid_datagrams << '\n'
            << "unique_arrivals: " << summary.unique_arrivals << '\n'
            << "duplicates: " << summary.duplicates << '\n'
            << "out_of_order: " << summary.out_of_order << '\n'
            << "stale_outside_window: " << summary.stale_outside_window << '\n'
            << "invalid_total: " << invalid_total << '\n'
            << "invalid_short: " << summary.invalid_short << '\n'
            << "invalid_magic: " << summary.invalid_magic << '\n'
            << "invalid_version: " << summary.invalid_version << '\n'
            << "invalid_flags: " << summary.invalid_flags << '\n'
            << "invalid_oversized: " << summary.invalid_oversized << '\n'
            << "invalid_payload_size: " << summary.invalid_payload_size << '\n'
            << "invalid_session: " << summary.invalid_session << '\n'
            << "foreign_session: " << summary.foreign_session << '\n'
            << "admission_drops: " << summary.admission_drops << '\n'
            << "clock_violations: " << summary.clock_violations << '\n';
  if (summary.buffered) {
    std::cout << "delivered: " << summary.delivered << '\n'
              << "buffer_admitted: " << summary.buffer_admitted << '\n'
              << "buffer_late_dropped: " << summary.buffer_late_dropped << '\n'
              << "buffer_overflow_dropped: " << summary.buffer_overflow_dropped << '\n'
              << "buffer_expired_missing: " << summary.buffer_expired_missing << '\n'
              << "buffer_occupancy_peak_packets: "
              << format_opt_u64(summary.occupancy_peak_packets) << '\n'
              << "buffer_occupancy_mean_packets: "
              << format_opt_double(summary.occupancy_mean_packets, 3) << '\n'
              << "buffer_occupancy_end_packets: "
              << format_opt_u64(summary.occupancy_end_packets) << '\n';
  }
  std::cout << "percentiles_valid: " << (summary.percentiles_valid ? "true" : "false") << '\n'
            << "wire_latency_samples: " << summary.wire_samples << '\n'
            << "wire_latency_mean_ns: " << format_opt_double(summary.wire_mean_ns, 2) << '\n'
            << "wire_latency_p50_ns: " << format_opt_u64(summary.wire_p50_ns) << '\n'
            << "wire_latency_p95_ns: " << format_opt_u64(summary.wire_p95_ns) << '\n'
            << "wire_latency_p99_ns: " << format_opt_u64(summary.wire_p99_ns) << '\n'
            << "wire_latency_max_ns: " << format_opt_u64(summary.wire_max_ns) << '\n';
  if (summary.buffered) {
    std::cout << "delivery_latency_samples: " << summary.delivery_samples << '\n'
              << "delivery_latency_mean_ns: " << format_opt_double(summary.delivery_mean_ns, 2)
              << '\n'
              << "delivery_latency_p50_ns: " << format_opt_u64(summary.delivery_p50_ns) << '\n'
              << "delivery_latency_p95_ns: " << format_opt_u64(summary.delivery_p95_ns) << '\n'
              << "delivery_latency_p99_ns: " << format_opt_u64(summary.delivery_p99_ns) << '\n'
              << "delivery_latency_max_ns: " << format_opt_u64(summary.delivery_max_ns) << '\n';
  }
  std::cout << "wire_jitter_samples: " << summary.wire_jitter_samples << '\n'
            << "wire_jitter_ns: " << format_opt_u64(summary.wire_jitter_ns) << '\n';
}

// Prints the failed checks for a report that cannot be rendered as a normal result.
void print_report_failures(const std::string& label, const Report& report) {
  const std::vector<std::string> model_checks = validate_report(report);
  std::cerr << "jitterlab " << label << ": report is not complete and consistent";
  if (report.status != "completed") {
    std::cerr << " (status: " << report.status << ")";
  }
  std::cerr << '\n';
  for (const auto& check : report.completeness.checks) {
    std::cerr << "  failed check: " << check << '\n';
  }
  for (const auto& check : model_checks) {
    std::cerr << "  failed check: " << check << '\n';
  }
  if (report.completeness.checks.empty() && model_checks.empty()) {
    std::cerr << "  completeness flags: all_offers_resolved="
              << (report.completeness.all_offers_resolved ? "true" : "false")
              << " stats_queue_overflow="
              << (report.completeness.stats_queue_overflow ? "true" : "false")
              << " percentiles_valid="
              << (report.completeness.percentiles_valid ? "true" : "false") << '\n';
  }
}

int run_sender_command(int argc, char** argv) {
  const std::set<std::string> allowed = {"host",     "port",   "rate",     "duration",
                                         "payload",  "loss",   "delay",    "jitter",
                                         "reorder",  "burst-loss", "burst-length", "seed",
                                         "session-id"};
  RawValues raw;
  std::string error;
  if (!parse_raw_args(argc, argv, 2, allowed, &raw, &error)) {
    return usage_error(error);
  }

  std::uint64_t port = 0;
  std::uint64_t rate = 0;
  std::uint64_t payload = 0;
  std::uint64_t burst_length = 0;
  std::uint64_t seed = 0;
  std::optional<std::uint64_t> duration_s;
  std::optional<std::uint64_t> session_id;
  SenderConfig config;
  if (!read_string(raw, "host", false, "127.0.0.1", &config.host, &error) ||
      !read_u64(raw, "port", true, 0, 1, 65535, &port, &error) ||
      !read_u64(raw, "rate", true, 0, 1, 100000, &rate, &error) ||
      !read_optional_u64(raw, "duration", 1, 600, &duration_s, &error) ||
      !read_u64(raw, "payload", false, 256, 0, 1428, &payload, &error) ||
      !read_u64(raw, "burst-length", false, 4, 1, 1000, &burst_length, &error) ||
      !read_u64(raw, "seed", false, 1, 0, std::numeric_limits<std::uint64_t>::max(), &seed,
                &error) ||
      !read_optional_u64(raw, "session-id", 1, std::numeric_limits<std::uint64_t>::max(),
                         &session_id, &error) ||
      !read_percent_bp(raw, "loss", &config.impairment.loss_bp, &error) ||
      !read_percent_bp(raw, "burst-loss", &config.impairment.burst_loss_bp, &error) ||
      !read_percent_bp(raw, "reorder", &config.impairment.reorder_bp, &error) ||
      !read_ms(raw, "delay", &config.impairment.delay_ns, &error) ||
      !read_ms(raw, "jitter", &config.impairment.jitter_ns, &error)) {
    return usage_error(error);
  }
  if (!validate_loopback_ipv4(config.host, "host", &error)) {
    return usage_error(error);
  }
  if (duration_s && !check_offered_cap(rate, *duration_s, &error)) {
    return usage_error(error);
  }
  if (config.impairment.reorder_bp > 0 && !duration_s) {
    return usage_error("--reorder requires a finite --duration");
  }

  config.port = static_cast<std::uint16_t>(port);
  config.payload_bytes = static_cast<std::uint32_t>(payload);
  config.impairment.seed = seed;
  config.impairment.burst_length = static_cast<std::uint32_t>(burst_length);
  config.impairment.rate_pps = static_cast<std::uint32_t>(rate);
  config.session_id = session_id;
  if (duration_s) {
    config.duration_s = static_cast<std::uint32_t>(*duration_s);
  }
  if (!validate_impairment(config.impairment, &error)) {
    return usage_error(error);
  }

  SignalWatcher watcher;
  const SenderRun run = run_sender(config, watcher.cancel_flag());
  watcher.stop();
  const int sig = watcher.signal();

  if (run.runtime_error) {
    std::cerr << "jitterlab sender: "
              << (run.error.empty() ? std::string("runtime error") : run.error) << '\n';
  } else {
    print_sender_summary(run.summary);
  }
  if (sig != 0) {
    return signal_exit_code(sig);
  }
  if (run.runtime_error) {
    return kExitRuntime;
  }
  if (!run.ok) {
    if (!run.error.empty()) {
      std::cerr << "jitterlab sender: " << run.error << '\n';
    }
    return kExitRuntime;
  }
  return kExitOk;
}

int run_receiver_command(int argc, char** argv) {
  const std::set<std::string> allowed = {"port",    "bind",            "duration",
                                         "playout-delay", "rate",   "buffer-capacity",
                                         "session-id"};
  RawValues raw;
  std::string error;
  if (!parse_raw_args(argc, argv, 2, allowed, &raw, &error)) {
    return usage_error(error);
  }

  std::uint64_t port = 0;
  std::uint64_t buffer_capacity = 0;
  std::optional<std::uint64_t> duration_s;
  std::optional<std::uint64_t> session_id;
  std::optional<std::uint64_t> rate_pps;
  ReceiverConfig config;
  if (!read_string(raw, "bind", false, "127.0.0.1", &config.bind_host, &error) ||
      !read_u64(raw, "port", true, 0, 1, 65535, &port, &error) ||
      !read_optional_u64(raw, "duration", 1, 600, &duration_s, &error) ||
      !read_ms(raw, "playout-delay", &config.playout_delay_ns, &error) ||
      !read_optional_u64(raw, "rate", 1, 100000, &rate_pps, &error) ||
      !read_u64(raw, "buffer-capacity", false, 4096, 1, 1048576, &buffer_capacity, &error) ||
      !read_optional_u64(raw, "session-id", 1, std::numeric_limits<std::uint64_t>::max(),
                         &session_id, &error)) {
    return usage_error(error);
  }
  if (!validate_loopback_ipv4(config.bind_host, "bind", &error)) {
    return usage_error(error);
  }
  if (config.playout_delay_ns > 0 && !rate_pps) {
    return usage_error("--rate is required when --playout-delay > 0");
  }

  config.port = static_cast<std::uint16_t>(port);
  config.buffer_capacity_packets = static_cast<std::uint32_t>(buffer_capacity);
  config.session_id = session_id;
  if (duration_s) {
    config.duration_s = static_cast<std::uint32_t>(*duration_s);
  }
  if (rate_pps) {
    config.rate_pps = static_cast<std::uint32_t>(*rate_pps);
  }

  SignalWatcher watcher;
  const ReceiverRun run = run_receiver(config, watcher.cancel_flag());
  watcher.stop();
  const int sig = watcher.signal();

  if (run.runtime_error) {
    std::cerr << "jitterlab receiver: "
              << (run.error.empty() ? std::string("runtime error") : run.error) << '\n';
  } else {
    print_receiver_summary(run.summary);
  }
  if (sig != 0) {
    return signal_exit_code(sig);
  }
  if (run.runtime_error) {
    return kExitRuntime;
  }
  if (!run.ok) {
    if (!run.error.empty()) {
      std::cerr << "jitterlab receiver: " << run.error << '\n';
    }
    return kExitRuntime;
  }
  if (!run.summary.percentiles_valid) {
    std::cerr << "jitterlab receiver: latency sample cap exceeded; percentiles invalid and "
                 "measurement incomplete\n";
    return kExitIntegrity;
  }
  return kExitOk;
}

int run_benchmark_command(int argc, char** argv) {
  const std::set<std::string> allowed = {"loss",          "delay",       "jitter",
                                         "reorder",       "burst-loss",  "burst-length",
                                         "rate",          "duration",    "payload",
                                         "seed",          "playout-delay", "buffer-capacity",
                                         "json-out",      "csv-out"};
  RawValues raw;
  std::string error;
  if (!parse_raw_args(argc, argv, 2, allowed, &raw, &error)) {
    return usage_error(error);
  }

  ReportConfig config;
  std::uint64_t rate = 0;
  std::uint64_t duration = 0;
  std::uint64_t payload = 0;
  std::uint64_t seed = 0;
  std::uint64_t burst_length = 0;
  std::uint64_t buffer_capacity = 0;
  std::string json_out;
  std::string csv_out;
  const bool has_csv_out = raw.find("csv-out") != raw.end();
  if (!read_u64(raw, "rate", false, 1000, 1, 100000, &rate, &error) ||
      !read_u64(raw, "duration", false, 10, 1, 600, &duration, &error) ||
      !read_u64(raw, "payload", false, 256, 0, 1428, &payload, &error) ||
      !read_u64(raw, "seed", false, 1, 0, std::numeric_limits<std::uint64_t>::max(), &seed,
                &error) ||
      !read_u64(raw, "burst-length", false, 4, 1, 1000, &burst_length, &error) ||
      !read_u64(raw, "buffer-capacity", false, 4096, 1, 1048576, &buffer_capacity, &error) ||
      !read_percent_bp(raw, "loss", &config.loss_bp, &error) ||
      !read_percent_bp(raw, "burst-loss", &config.burst_loss_bp, &error) ||
      !read_percent_bp(raw, "reorder", &config.reorder_bp, &error) ||
      !read_ms(raw, "delay", &config.delay_ns, &error) ||
      !read_ms(raw, "jitter", &config.jitter_ns, &error) ||
      !read_ms(raw, "playout-delay", &config.playout_delay_ns, &error) ||
      !read_string(raw, "json-out", false, "results.json", &json_out, &error) ||
      !read_string(raw, "csv-out", false, "", &csv_out, &error) ||
      !check_offered_cap(rate, duration, &error)) {
    return usage_error(error);
  }
  config.rate_pps = static_cast<std::uint32_t>(rate);
  config.duration_s = static_cast<std::uint32_t>(duration);
  config.payload_bytes = static_cast<std::uint32_t>(payload);
  config.seed = seed;
  config.burst_length = static_cast<std::uint32_t>(burst_length);
  config.buffer_capacity_packets = static_cast<std::uint32_t>(buffer_capacity);
  if (!validate_benchmark_config(config, &error)) {
    return usage_error(error);
  }
  if (json_out.empty()) {
    return usage_error("--json-out must not be empty");
  }
  if (has_csv_out) {
    if (csv_out.empty()) {
      return usage_error("--csv-out must not be empty");
    }
    std::string path_error;
    if (same_output_path(json_out, csv_out, &path_error)) {
      return usage_error("--json-out and --csv-out must not refer to the same file");
    }
    if (!path_error.empty()) {
      return usage_error(path_error);
    }
  }

  SignalWatcher watcher;
  const BenchmarkRun run = run_benchmark(config, watcher.cancel_flag());
  watcher.stop();
  const int sig = watcher.signal();

  print_rendered(render_report_table(run.report));
  if (run.runtime_error) {
    std::cerr << "jitterlab benchmark: "
              << (run.error.empty() ? std::string("runtime error") : run.error) << '\n';
  }

  // The canonical JSON report is always attempted, even for aborted/incomplete/error runs.
  std::string json_error;
  bool json_written = false;
  try {
    const std::string json_text = serialize_report_json(run.report);
    json_written = write_text_file_atomic(json_out, json_text, &json_error);
  } catch (const std::exception& e) {
    json_error = e.what();
    json_written = false;
  }
  bool json_write_failed = false;
  if (!json_written) {
    std::cerr << "jitterlab benchmark: failed to write JSON report '" << json_out
              << "': " << json_error << '\n';
    json_write_failed = true;
  }

  // Precedence: signal (130/143) > runtime/write failure (2) > integrity (3) > success (0).
  if (sig != 0) {
    return signal_exit_code(sig);
  }
  if (json_write_failed) {
    return kExitRuntime;
  }
  if (run.runtime_error) {
    return kExitRuntime;
  }
  if (!report_is_complete_and_consistent(run.report)) {
    print_report_failures("benchmark", run.report);
    return kExitIntegrity;
  }
  // CSV is written only for a completed report whose exit status would be 0.
  if (has_csv_out) {
    std::string csv_error;
    if (!write_text_file_atomic(csv_out, render_report_csv(run.report), &csv_error)) {
      std::cerr << "jitterlab benchmark: failed to write CSV report '" << csv_out
                << "': " << csv_error << '\n';
      return kExitRuntime;
    }
  }
  return kExitOk;
}

int report_load_error_exit(const ReportLoadResult& result, const std::string& path) {
  if (result.error_kind == ReportErrorKind::kIo) {
    std::cerr << "jitterlab report: cannot read report '" << path << "': " << result.error
              << '\n';
    return kExitRuntime;
  }
  std::cerr << "jitterlab report: invalid report '" << path << "': " << result.error << '\n';
  return kExitIntegrity;
}

int run_report_command(int argc, char** argv) {
  const std::set<std::string> allowed = {"input", "compare", "format"};
  RawValues raw;
  std::string error;
  if (!parse_raw_args(argc, argv, 2, allowed, &raw, &error)) {
    return usage_error(error);
  }

  std::string input_path;
  std::string compare_path;
  std::string format;
  const bool has_compare = raw.find("compare") != raw.end();
  if (!read_string(raw, "input", true, "", &input_path, &error) ||
      !read_string(raw, "format", false, "table", &format, &error)) {
    return usage_error(error);
  }
  if (has_compare && !read_string(raw, "compare", true, "", &compare_path, &error)) {
    return usage_error(error);
  }
  if (format != "table" && format != "json" && format != "csv") {
    return usage_error("invalid --format: '" + format + "' (expected table|json|csv)");
  }
  if (format == "csv" && has_compare) {
    return usage_error("--format csv is not supported with --compare");
  }

  // Read both inputs before any schema/validity decision: an I/O failure (exit 2) on either file
  // takes precedence over a schema/validity failure (exit 3) on the other.
  const ReportLoadResult candidate = load_report_file(input_path);
  ReportLoadResult baseline;
  if (has_compare) {
    baseline = load_report_file(compare_path);
  }
  if (!candidate.ok && candidate.error_kind == ReportErrorKind::kIo) {
    return report_load_error_exit(candidate, input_path);
  }
  if (has_compare && !baseline.ok && baseline.error_kind == ReportErrorKind::kIo) {
    return report_load_error_exit(baseline, compare_path);
  }
  if (!candidate.ok) {
    return report_load_error_exit(candidate, input_path);
  }
  if (has_compare && !baseline.ok) {
    return report_load_error_exit(baseline, compare_path);
  }

  if (has_compare) {
    const bool candidate_valid = report_is_complete_and_consistent(candidate.report);
    const bool baseline_valid = report_is_complete_and_consistent(baseline.report);
    if (!candidate_valid || !baseline_valid) {
      // Failed-check diagnostics go to stderr only; stdout stays empty on exit 3.
      if (!candidate_valid) {
        print_report_failures("report", candidate.report);
      }
      if (!baseline_valid) {
        print_report_failures("report baseline", baseline.report);
      }
      return kExitIntegrity;
    }
    const ComparisonResult comparison = compare_reports(baseline.report, candidate.report);
    if (!comparison.compatible) {
      std::cerr << "jitterlab report: reports are not comparable: " << comparison.error << '\n';
      return kExitUsage;
    }
    if (format == "json") {
      print_rendered(serialize_comparison_json(comparison));
    } else {
      print_rendered(render_comparison_table(comparison));
    }
    return kExitOk;
  }

  if (!report_is_complete_and_consistent(candidate.report)) {
    print_report_failures("report", candidate.report);
    return kExitIntegrity;
  }
  if (format == "json") {
    print_rendered(serialize_report_json(candidate.report));
  } else if (format == "csv") {
    print_rendered(render_report_csv(candidate.report));
  } else {
    print_rendered(render_report_table(candidate.report));
  }
  return kExitOk;
}

std::string sender_help_section() {
  return
      "sender options:\n"
      "  --host ADDR          Loopback IPv4 destination, 127.0.0.0/8 (default 127.0.0.1)\n"
      "  --port P             Destination UDP port, 1-65535 (required)\n"
      "  --rate N             Send rate, 1-100000 pps (required)\n"
      "  --duration S         Finite run length, 1-600 s (default: run until SIGINT/SIGTERM)\n"
      "  --payload B          Payload bytes, 0-1428 (default 256)\n"
      "  --loss PCT           Independent loss probability, 0-100 (default 0)\n"
      "  --burst-loss PCT     Burst trigger probability, 0-100 (default 0)\n"
      "  --burst-length L     Burst length, 1-1000 (default 4)\n"
      "  --delay MS           Base sender-side delay, 0-60000 ms (default 0)\n"
      "  --jitter MS          One-sided jitter range, 0-60000 ms (default 0)\n"
      "  --reorder PCT        Reorder pair probability, 0-100 (default 0)\n"
      "  --seed U64           Impairment plan seed (default 1)\n"
      "  --session-id U64     Session ID, nonzero (default: random nonzero ID, printed)\n"
      "  Constraint: rate * duration <= 10000000 offered packets when --duration is given.\n"
      "  Prints the session ID and sender summary (offered, planned drops, sent_ok,\n"
      "  send_errors, late sends, lateness); never claims delivery or wire loss.\n";
}

std::string receiver_help_section() {
  return
      "receiver options:\n"
      "  --port P             Local UDP port to bind, 1-65535 (required)\n"
      "  --bind ADDR          Loopback IPv4 bind address, 127.0.0.0/8 (default 127.0.0.1)\n"
      "  --duration S         Measurement window, 1-600 s (default: until SIGINT/SIGTERM);\n"
      "                       the timer starts at the first accepted valid packet\n"
      "  --playout-delay MS   0 = raw topology (default), 1-60000 = buffered playout\n"
      "  --rate N             Nominal packet rate, 1-100000 pps; required when\n"
      "                       --playout-delay > 0\n"
      "  --buffer-capacity C  Jitter buffer capacity, 1-1048576 packets (default 4096)\n"
      "  --session-id U64     Filter to one session, nonzero (default: latch first valid)\n"
      "  With --playout-delay 0, --rate and --buffer-capacity are accepted but inert.\n"
      "  Prints observational counters and latency/jitter/buffer stats only; it does not\n"
      "  print a delivery ratio or claim loss from sequence gaps.\n";
}

std::string benchmark_help_section() {
  return
      "benchmark options (one in-process sender + receiver over real loopback UDP):\n"
      "  --loss PCT           Independent loss probability, 0-100 (default 0)\n"
      "  --burst-loss PCT     Burst trigger probability, 0-100 (default 0)\n"
      "  --burst-length L     Burst length, 1-1000 (default 4)\n"
      "  --delay MS           Base sender-side delay, 0-60000 ms (default 0)\n"
      "  --jitter MS          One-sided jitter range, 0-60000 ms (default 0)\n"
      "  --reorder PCT        Reorder pair probability, 0-100 (default 0)\n"
      "  --rate N             Send rate, 1-100000 pps (default 1000)\n"
      "  --duration S         Offer window, 1-600 s (default 10); rate * duration <= 10000000\n"
      "  --payload B          Payload bytes, 0-1428 (default 256)\n"
      "  --seed U64           Impairment plan seed (default 1)\n"
      "  --playout-delay MS   0 = raw topology (default), 1-60000 = buffered playout\n"
      "  --buffer-capacity C  Jitter buffer capacity, 1-1048576 packets (default 4096)\n"
      "  --json-out FILE      Canonical JSON report path (default results.json); written\n"
      "                       atomically for completed, incomplete, and aborted runs\n"
      "  --csv-out FILE       Optional flat CSV export; written only for a completed,\n"
      "                       consistent report (exit 0); must not be empty or match --json-out\n"
      "  Prints a summary table to stdout and always attempts the JSON report.\n";
}

std::string report_help_section() {
  return
      "report options:\n"
      "  --input FILE         Canonical JitterLab JSON report (required); CSV is not accepted\n"
      "  --compare FILE       Baseline JSON report to compare against --input (candidate)\n"
      "  --format FMT         table (default), json, or csv; --format csv with --compare is\n"
      "                       a usage error (exit 1)\n"
      "  Only complete, consistent reports render normally (exit 0). Incompatible scenarios\n"
      "  exit 1 without a comparison table; unreadable files exit 2; invalid or inconsistent\n"
      "  reports exit 3 and show failed checks on stderr (stdout stays empty).\n";
}

std::string command_help_text(const std::string& command) {
  if (command == "sender") {
    return "Usage:\n  jitterlab sender [options]\n\n" + sender_help_section();
  }
  if (command == "receiver") {
    return "Usage:\n  jitterlab receiver [options]\n\n" + receiver_help_section();
  }
  if (command == "benchmark") {
    return "Usage:\n  jitterlab benchmark [options]\n\n" + benchmark_help_section();
  }
  return "Usage:\n  jitterlab report --input FILE [--compare FILE] [--format table|json|csv]\n\n" +
         report_help_section();
}

int run_cli_impl(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "jitterlab: missing command\n\n" << cli_help_text();
    return kExitUsage;
  }
  const std::string command = argv[1];
  if (command == "--help" || command == "-h" || command == "help") {
    if (argc > 2) {
      return usage_error("unexpected argument: " + std::string(argv[2]));
    }
    std::cout << cli_help_text();
    return kExitOk;
  }
  if (command == "--version" || command == "-V") {
    if (argc > 2) {
      return usage_error("unexpected argument: " + std::string(argv[2]));
    }
    std::cout << "jitterlab " << kVersion << '\n';
    return kExitOk;
  }
  const bool known_command =
      command == "sender" || command == "receiver" || command == "benchmark" || command == "report";
  if (known_command && argc > 2) {
    const std::string first_arg = argv[2];
    if (first_arg == "--help" || first_arg == "-h") {
      if (argc > 3) {
        return usage_error("unexpected argument: " + std::string(argv[3]));
      }
      std::cout << command_help_text(command);
      return kExitOk;
    }
  }
  if (command == "sender") {
    return run_sender_command(argc, argv);
  }
  if (command == "receiver") {
    return run_receiver_command(argc, argv);
  }
  if (command == "benchmark") {
    return run_benchmark_command(argc, argv);
  }
  if (command == "report") {
    return run_report_command(argc, argv);
  }
  std::cerr << "jitterlab: unknown command: " << command << "\n\n" << cli_help_text();
  return kExitUsage;
}

}  // namespace

std::string cli_help_text() {
  return
      "JitterLab v1 - real IPv4 loopback UDP packet transport, impairment and jitter buffer\n"
      "\n"
      "Usage:\n"
      "  jitterlab sender    [options]\n"
      "  jitterlab receiver  [options]\n"
      "  jitterlab benchmark [options]\n"
      "  jitterlab report    --input FILE [--compare FILE] [--format table|json|csv]\n"
      "  jitterlab --help | -h | help\n"
      "  jitterlab --version | -V\n"
      "  jitterlab <command> --help | -h\n"
      "\n"
      "Default host/bind is loopback 127.0.0.1 (IPv4 only in v1; only 127.0.0.0/8 addresses\n"
      "are accepted for --host/--bind).\n"
      "Units: probabilities are percent 0.00-100.00 (at most 2 decimals, reported as basis\n"
      "points); times (--delay, --jitter, --playout-delay) are milliseconds; --rate is\n"
      "packets/second; --payload is bytes 0-1428 excluding the 24-byte header; --duration is\n"
      "seconds; --seed and --session-id are unsigned 64-bit decimal. JSON reports use integer\n"
      "nanoseconds and basis points. All numbers must be unsigned decimal without signs,\n"
      "spaces, exponents, or trailing junk.\n"
      "\n" +
      sender_help_section() + "\n" + receiver_help_section() + "\n" + benchmark_help_section() +
      "\n" + report_help_section() +
      "\n"
      "Exit codes:\n"
      "  0    success: benchmark completed with clean checks, report rendered, or finite\n"
      "       standalone run completed (configured 100% loss may still exit 0 if checks pass)\n"
      "  1    usage/config error: unknown/duplicate flag, bad value/range/precision,\n"
      "       conflicting modes, incompatible comparison, --compare with CSV\n"
      "  2    runtime I/O or system failure: socket/thread failure, unreadable input file,\n"
      "       output write failure\n"
      "  3    incomplete measurement or report integrity failure: failed accounting checks,\n"
      "       invalid report schema/status\n"
      "  130  interrupted by SIGINT after orderly cancellation\n"
      "  143  interrupted by SIGTERM after orderly cancellation\n";
}

int run_cli(int argc, char** argv) {
  try {
    return run_cli_impl(argc, argv);
  } catch (const std::exception& e) {
    std::cerr << "jitterlab: internal error: " << e.what() << '\n';
    return kExitRuntime;
  }
}

}  // namespace jitterlab
