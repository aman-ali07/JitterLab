#include "jitterlab/cli.hpp"

#include <arpa/inet.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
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
constexpr std::size_t kOutputWidth = 79;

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

std::string signal_name(int sig) {
  if (sig == SIGINT) {
    return "SIGINT";
  }
  if (sig == SIGTERM) {
    return "SIGTERM";
  }
  return "signal " + std::to_string(sig);
}

void write_wrapped_line(std::ostream& out, const std::string& line, std::size_t width) {
  if (line.size() <= width) {
    out << line << '\n';
    return;
  }
  std::size_t pos = 0;
  while (pos < line.size()) {
    if (line.size() - pos <= width) {
      out << line.substr(pos) << '\n';
      return;
    }
    const std::size_t limit = pos + width;
    std::size_t cut = line.rfind(' ', limit);
    if (cut == std::string::npos || cut <= pos) {
      cut = limit;
    }
    out << line.substr(pos, cut - pos) << '\n';
    pos = cut;
    while (pos < line.size() && line[pos] == ' ') {
      ++pos;
    }
  }
  if (line.empty()) {
    out << '\n';
  }
}

// Emits human-readable text with every line kept within the 79-column ASCII limit.
void emit_wrapped(std::ostream& out, const std::string& text, std::size_t width = kOutputWidth) {
  std::size_t pos = 0;
  while (pos <= text.size()) {
    const std::size_t newline = text.find('\n', pos);
    if (newline == std::string::npos) {
      if (pos < text.size()) {
        write_wrapped_line(out, text.substr(pos), width);
      }
      break;
    }
    write_wrapped_line(out, text.substr(pos, newline - pos), width);
    pos = newline + 1;
    if (pos == text.size()) {
      break;
    }
  }
}

using RawValues = std::map<std::string, std::string>;

int usage_error(const std::string& message) {
  emit_wrapped(std::cerr, "jitterlab: " + message);
  emit_wrapped(std::cerr, "Run 'jitterlab --help' for usage.");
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
      *error = "duplicate flag: " + arg;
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

std::string format_decimal(double value, int precision) {
  if (!std::isfinite(value)) {
    return "n/a";
  }
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::fixed << std::setprecision(precision) << value;
  return out.str();
}

std::string format_opt_double(const std::optional<double>& value, int precision) {
  return value ? format_decimal(*value, precision) : std::string("n/a");
}

std::string format_opt_u64(const std::optional<std::uint64_t>& value) {
  return value ? std::to_string(*value) : std::string("n/a");
}

std::string format_mean_ns_ms(const std::optional<double>& value_ns) {
  if (!value_ns || !std::isfinite(*value_ns)) {
    return "n/a";
  }
  return format_decimal(*value_ns / 1e6, 3);
}

std::string format_u64_ns_ms(const std::optional<std::uint64_t>& value_ns) {
  if (!value_ns) {
    return "n/a";
  }
  return format_decimal(static_cast<double>(*value_ns) / 1e6, 3);
}

std::string format_ratio_percent(const std::optional<double>& ratio) {
  if (!ratio || !std::isfinite(*ratio)) {
    return "n/a";
  }
  return format_decimal(*ratio * 100.0, 2) + "%";
}

void print_sender_summary(const SenderSummary& summary) {
  emit_wrapped(std::cout,
               "JitterLab sender summary (sender-side impairment before sendto; no delivery "
               "or wire-loss claim)\n");
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << "session_id: " << summary.session_id << '\n'
      << "offered: " << summary.offered << '\n'
      << "planned_loss_drops: " << summary.planned_loss_drops << '\n'
      << "planned_burst_drops: " << summary.planned_burst_drops << '\n'
      << "planned_reorder_eligible_pairs: " << summary.planned_reorder_eligible_pairs << '\n'
      << "planned_reorder_pairs: " << summary.planned_reorder_pairs << '\n'
      << "send_attempts: " << summary.send_attempts << '\n'
      << "sent_ok: " << summary.sent_ok << '\n'
      << "send_errors: " << summary.send_errors << '\n'
      << "scheduler_late_sends: " << summary.scheduler_late_sends << '\n'
      << "scheduler_lateness_mean_ms: " << format_mean_ns_ms(summary.scheduler_lateness_mean_ns)
      << '\n'
      << "scheduler_lateness_max_ms: " << format_u64_ns_ms(summary.scheduler_lateness_max_ns)
      << '\n';
  emit_wrapped(std::cout, out.str());
}

void print_receiver_summary(const ReceiverSummary& summary,
                            const std::uint32_t* configured_duration_s,
                            const std::string& stop_reason) {
  // Sum of the six structural invalid categories (no separate invalid_session field).
  const std::uint64_t invalid_total =
      summary.invalid_short + summary.invalid_magic + summary.invalid_version +
      summary.invalid_flags + summary.invalid_oversized + summary.invalid_payload_size;
  emit_wrapped(std::cout,
               "JitterLab receiver summary (standalone, observational; sequence gaps are not "
               "loss and no end-to-end ratio is claimed)\n");
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << "topology: " << (summary.buffered ? "buffered" : "raw") << '\n'
      << "session_id: "
      << (summary.has_session ? std::to_string(summary.session_id) : std::string("n/a")) << '\n'
      << "configured_duration_s: "
      << (configured_duration_s != nullptr ? std::to_string(*configured_duration_s)
                                           : std::string("n/a"))
      << '\n'
      << "stop_reason: " << stop_reason << '\n'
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
      << "foreign_session: " << summary.foreign_session << '\n'
      << "admission_drops: " << summary.admission_drops << '\n'
      << "clock_violations: " << summary.clock_violations << '\n';
  if (summary.buffered) {
    out << "delivered: " << summary.delivered << '\n'
        << "delivered_out_of_order: " << summary.delivered_out_of_order << '\n'
        << "ordered_delivery_ratio: " << format_ratio_percent(summary.ordered_delivery_ratio)
        << '\n'
        << "buffer_admitted: " << summary.buffer_admitted << '\n'
        << "buffer_late_dropped: " << summary.buffer_late_dropped << '\n'
        << "buffer_overflow_dropped: " << summary.buffer_overflow_dropped << '\n'
        << "buffer_expired_missing: " << summary.buffer_expired_missing << '\n'
        << "buffer_occupancy_peak_packets: " << format_opt_u64(summary.occupancy_peak_packets)
        << '\n'
        << "buffer_occupancy_mean_packets: "
        << format_opt_double(summary.occupancy_mean_packets, 3) << '\n'
        << "buffer_occupancy_end_packets: " << format_opt_u64(summary.occupancy_end_packets)
        << '\n';
  }
  out << "percentiles_valid: " << (summary.percentiles_valid ? "true" : "false") << '\n'
      << "wire_latency_samples: " << summary.wire_samples << '\n'
      << "wire_latency_mean_ms: " << format_mean_ns_ms(summary.wire_mean_ns) << '\n'
      << "wire_latency_p50_ms: " << format_u64_ns_ms(summary.wire_p50_ns) << '\n'
      << "wire_latency_p95_ms: " << format_u64_ns_ms(summary.wire_p95_ns) << '\n'
      << "wire_latency_p99_ms: " << format_u64_ns_ms(summary.wire_p99_ns) << '\n'
      << "wire_latency_max_ms: " << format_u64_ns_ms(summary.wire_max_ns) << '\n';
  if (summary.buffered) {
    out << "delivery_latency_samples: " << summary.delivery_samples << '\n'
        << "delivery_latency_mean_ms: " << format_mean_ns_ms(summary.delivery_mean_ns) << '\n'
        << "delivery_latency_p50_ms: " << format_u64_ns_ms(summary.delivery_p50_ns) << '\n'
        << "delivery_latency_p95_ms: " << format_u64_ns_ms(summary.delivery_p95_ns) << '\n'
        << "delivery_latency_p99_ms: " << format_u64_ns_ms(summary.delivery_p99_ns) << '\n'
        << "delivery_latency_max_ms: " << format_u64_ns_ms(summary.delivery_max_ns) << '\n';
  }
  out << "wire_jitter_samples: " << summary.wire_jitter_samples << '\n'
      << "wire_jitter_ms: " << format_u64_ns_ms(summary.wire_jitter_ns) << '\n';
  emit_wrapped(std::cout, out.str());
}

// Prints failed checks for a report that cannot be rendered as a normal complete result.
void print_report_failures(const std::string& label, const Report& report) {
  const std::vector<std::string> model_checks = validate_report(report);
  std::ostringstream out;
  out << "jitterlab " << label << ": report is not complete and consistent";
  if (report.status != "completed") {
    out << " (status: " << report.status << ")";
  }
  out << '\n';
  for (const auto& check : report.completeness.checks) {
    out << "  failed check: " << check << '\n';
  }
  for (const auto& check : model_checks) {
    out << "  failed check: " << check << '\n';
  }
  if (report.completeness.checks.empty() && model_checks.empty()) {
    out << "  completeness flags: all_offers_resolved="
        << (report.completeness.all_offers_resolved ? "true" : "false")
        << " stats_queue_overflow="
        << (report.completeness.stats_queue_overflow ? "true" : "false")
        << " percentiles_valid=" << (report.latency.percentiles_valid ? "true" : "false")
        << '\n';
  }
  emit_wrapped(std::cerr, out.str());
}

// Runs a blocking runtime call on a worker thread while the orchestrator polls the process-wide
// signal flag and owns the RunControl. On SIGINT/SIGTERM the handler only sets a flag; this
// loop requests stop, wakes all waits, records kSignal (first cause wins), and exits 130/143.
template <typename Fn>
auto run_cancellable(RunControl& control, Fn&& call, int* seen_signal)
    -> std::decay_t<decltype(call(control.stop_flag()))> {
  using Result = std::decay_t<decltype(call(control.stop_flag()))>;
  Result result{};
  bool have_result = false;
  std::exception_ptr failure;
  std::atomic<bool> done{false};
  std::thread worker([&] {
    try {
      result = call(control.stop_flag());
      have_result = true;
    } catch (...) {
      failure = std::current_exception();
    }
    done.store(true, std::memory_order_release);
  });

  int detected = 0;
  while (!done.load(std::memory_order_acquire)) {
    const int sig = pending_signal();
    if (sig != 0) {
      detected = sig;
      control.set_terminal_cause(TerminalCause::kSignal, "signal " + signal_name(sig));
      control.request_stop();
      control.wake_all();
      break;
    }
    control.wait_for(std::chrono::milliseconds(5));
  }
  worker.join();
  *seen_signal = detected;
  if (failure) {
    std::rethrow_exception(failure);
  }
  if (!have_result) {
    throw std::runtime_error("runtime call produced no result");
  }
  return result;
}

void settle_sender_cause(RunControl& control, const SenderRun& run) {
  if (control.terminal_cause() != TerminalCause::kNone) {
    return;
  }
  if (run.runtime_error) {
    control.set_terminal_cause(TerminalCause::kRuntimeError, run.error);
  } else if (run.interrupted) {
    control.set_terminal_cause(TerminalCause::kCancelled, run.error);
  } else if (run.ok) {
    control.set_terminal_cause(TerminalCause::kCompleted);
  } else {
    control.set_terminal_cause(TerminalCause::kRuntimeError, run.error);
  }
}

void settle_receiver_cause(RunControl& control, const ReceiverRun& run) {
  if (control.terminal_cause() != TerminalCause::kNone) {
    return;
  }
  if (run.runtime_error) {
    control.set_terminal_cause(TerminalCause::kRuntimeError, run.error);
  } else if (run.interrupted) {
    control.set_terminal_cause(TerminalCause::kCancelled, run.error);
  } else if (run.ok) {
    control.set_terminal_cause(TerminalCause::kCompleted);
  } else {
    control.set_terminal_cause(TerminalCause::kRuntimeError, run.error);
  }
}

void settle_benchmark_cause(RunControl& control, const BenchmarkRun& run) {
  if (control.terminal_cause() != TerminalCause::kNone) {
    return;
  }
  if (run.runtime_error) {
    control.set_terminal_cause(TerminalCause::kRuntimeError, run.error);
  } else if (run.report.status == "aborted") {
    control.set_terminal_cause(TerminalCause::kCancelled);
  } else {
    control.set_terminal_cause(TerminalCause::kCompleted);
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

  RunControl control;
  int sig = 0;
  const SenderRun run = run_cancellable(
      control,
      [&](const std::atomic<bool>* cancel) { return run_sender(config, cancel); }, &sig);
  settle_sender_cause(control, run);

  if (run.runtime_error) {
    emit_wrapped(std::cerr,
                 "jitterlab sender: " +
                     (run.error.empty() ? std::string("runtime error") : run.error));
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
      emit_wrapped(std::cerr, "jitterlab sender: " + run.error);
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

  RunControl control;
  int sig = 0;
  const ReceiverRun run = run_cancellable(
      control,
      [&](const std::atomic<bool>* cancel) { return run_receiver(config, cancel); }, &sig);
  settle_receiver_cause(control, run);

  std::string stop_reason;
  if (sig != 0) {
    stop_reason = "signal " + signal_name(sig);
  } else if (run.runtime_error) {
    stop_reason = "runtime error";
  } else if (run.interrupted) {
    stop_reason = "stopped";
  } else if (run.ok) {
    stop_reason = "completed";
  } else {
    stop_reason = "incomplete";
  }

  if (run.runtime_error) {
    emit_wrapped(std::cerr,
                 "jitterlab receiver: " +
                     (run.error.empty() ? std::string("runtime error") : run.error));
  } else {
    print_receiver_summary(run.summary, config.duration_s ? &*config.duration_s : nullptr,
                           stop_reason);
  }
  if (sig != 0) {
    return signal_exit_code(sig);
  }
  if (run.runtime_error) {
    return kExitRuntime;
  }
  if (!run.ok) {
    if (!run.error.empty()) {
      emit_wrapped(std::cerr, "jitterlab receiver: " + run.error);
    }
    return kExitRuntime;
  }
  if (!run.summary.percentiles_valid) {
    emit_wrapped(std::cerr,
                 "jitterlab receiver: latency sample cap exceeded; percentiles invalid and "
                 "measurement incomplete");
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

  RunControl control;
  int sig = 0;
  const BenchmarkRun run = run_cancellable(
      control,
      [&](const std::atomic<bool>* cancel) { return run_benchmark(config, cancel, &control); },
      &sig);
  settle_benchmark_cause(control, run);

  print_rendered(render_report_table(run.report));
  std::string runtime_error = run.error;
  if (runtime_error.empty() && control.errors().has_error()) {
    runtime_error = control.errors().describe();
  }
  if (run.runtime_error) {
    emit_wrapped(std::cerr,
                 "jitterlab benchmark: " +
                     (runtime_error.empty() ? std::string("runtime error") : runtime_error));
  }

  // The canonical JSON report is always attempted for finalized runs, even for
  // aborted/incomplete/error runs, so the status is never hidden.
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
    emit_wrapped(std::cerr, "jitterlab benchmark: failed to write JSON report '" + json_out +
                                "': " + json_error);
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
  // CSV is written only for a completed, consistent report whose exit status is 0.
  if (has_csv_out) {
    std::string csv_error;
    if (!write_text_file_atomic(csv_out, render_report_csv(run.report), &csv_error)) {
      emit_wrapped(std::cerr, "jitterlab benchmark: failed to write CSV report '" + csv_out +
                                  "': " + csv_error);
      return kExitRuntime;
    }
  }
  return kExitOk;
}

int report_load_error_exit(const ReportLoadResult& result, const std::string& path) {
  if (result.error_kind == ReportErrorKind::kIo) {
    emit_wrapped(std::cerr, "jitterlab report: cannot read report '" + path + "': " +
                                result.error);
    return kExitRuntime;
  }
  emit_wrapped(std::cerr, "jitterlab report: invalid report '" + path + "': " + result.error);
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

  const bool table_format = format == "table";
  if (has_compare) {
    const bool candidate_valid = report_is_complete_and_consistent(candidate.report);
    const bool baseline_valid = report_is_complete_and_consistent(baseline.report);
    if (!candidate_valid || !baseline_valid) {
      // Table reports render an explicit warning block; JSON/CSV emit no stdout on exit 3.
      if (table_format) {
        if (!candidate_valid) {
          print_rendered(render_report_table(candidate.report));
        }
        if (!baseline_valid) {
          print_rendered(render_report_table(baseline.report));
        }
      }
      if (!candidate_valid) {
        print_report_failures("report", candidate.report);
      }
      if (!baseline_valid) {
        print_report_failures("report baseline", baseline.report);
      }
      return kExitIntegrity;
    }
    // --compare is the baseline; --input is the candidate (README/CLI synthesis direction).
    const ComparisonResult comparison = compare_reports(baseline.report, candidate.report);
    if (!comparison.compatible) {
      emit_wrapped(std::cerr,
                   "jitterlab report: reports are not comparable: " + comparison.error);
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
    if (table_format) {
      print_rendered(render_report_table(candidate.report));
    }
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
      "  --host ADDR          Loopback IPv4 destination (default 127.0.0.1)\n"
      "  --port P             Destination UDP port, 1-65535 (required)\n"
      "  --rate N             Send rate, 1-100000 pps (required)\n"
      "  --duration S         Finite length 1-600 s (default: until SIGINT/SIGTERM)\n"
      "  --payload B          Payload bytes, 0-1428 (default 256)\n"
      "  --loss PCT           Independent loss probability, 0-100 (default 0)\n"
      "  --burst-loss PCT     Burst trigger probability, 0-100 (default 0)\n"
      "  --burst-length L     Burst length, 1-1000 (default 4)\n"
      "  --delay MS           Base sender-side delay, 0-60000 ms (default 0)\n"
      "  --jitter MS          One-sided jitter range, 0-60000 ms (default 0)\n"
      "  --reorder PCT        Reorder pair probability, 0-100 (default 0)\n"
      "  --seed U64           Impairment plan seed (default 1)\n"
      "  --session-id U64     Session ID, nonzero (default: random nonzero ID)\n"
      "  Constraint: rate * duration <= 10000000 offered packets when finite.\n"
      "  Prints the session ID and sender summary; never claims delivery or loss.\n";
}

std::string receiver_help_section() {
  return
      "receiver options:\n"
      "  --port P             Local UDP port to bind, 1-65535 (required)\n"
      "  --bind ADDR          Loopback IPv4 bind address (default 127.0.0.1)\n"
      "  --duration S         Window 1-600 s (default: until SIGINT/SIGTERM); timer\n"
      "                       starts at first accepted valid packet\n"
      "  --playout-delay MS   0 = raw (default), 1-60000 = buffered playout\n"
      "  --rate N             Nominal rate 1-100000 pps; required if delay > 0\n"
      "  --buffer-capacity C  Jitter buffer capacity, 1-1048576 (default 4096)\n"
      "  --session-id U64     Filter to one session, nonzero (default: latch first)\n"
      "  With --playout-delay 0, --rate and --buffer-capacity are accepted, inert.\n"
      "  Prints observational counters and latency/jitter/buffer stats only.\n";
}

std::string benchmark_help_section() {
  return
      "benchmark options (in-process sender + receiver over real loopback UDP):\n"
      "  --loss PCT           Independent loss probability, 0-100 (default 0)\n"
      "  --burst-loss PCT     Burst trigger probability, 0-100 (default 0)\n"
      "  --burst-length L     Burst length, 1-1000 (default 4)\n"
      "  --delay MS           Base sender-side delay, 0-60000 ms (default 0)\n"
      "  --jitter MS          One-sided jitter range, 0-60000 ms (default 0)\n"
      "  --reorder PCT        Reorder pair probability, 0-100 (default 0)\n"
      "  --rate N             Send rate, 1-100000 pps (default 1000)\n"
      "  --duration S         Offer window 1-600 s (default 10)\n"
      "  --payload B          Payload bytes, 0-1428 (default 256)\n"
      "  --seed U64           Impairment plan seed (default 1)\n"
      "  --playout-delay MS   0 = raw (default), 1-60000 = buffered playout\n"
      "  --buffer-capacity C  Jitter buffer capacity, 1-1048576 (default 4096)\n"
      "  --json-out FILE      JSON report path (default results.json, CWD-relative)\n"
      "  --csv-out FILE       Optional CSV; written only on completed clean run\n"
      "  Prints a summary table to stdout; writes JSON for finalized runs.\n";
}

std::string report_help_section() {
  return
      "report options:\n"
      "  --input FILE         Canonical JitterLab JSON report (required)\n"
      "  --compare FILE       Baseline JSON report compared with --input candidate\n"
      "  --format FMT         table (default), json, or csv; csv + --compare is\n"
      "                       a usage error (exit 1)\n"
      "  Exit precedence: usage 1, read I/O 2, schema/check failure 3,\n"
      "  incompatibility 1, success 0. On failure JSON/CSV emit no stdout; table\n"
      "  shows a warning block for incomplete reports.\n";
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
    emit_wrapped(std::cerr, "jitterlab: missing command\n\n" + cli_help_text());
    return kExitUsage;
  }
  const std::string command = argv[1];
  if (command == "--help") {
    if (argc > 2) {
      return usage_error("unexpected argument: " + std::string(argv[2]));
    }
    std::cout << cli_help_text();
    return kExitOk;
  }
  if (command == "--version") {
    if (argc > 2) {
      return usage_error("unexpected argument: " + std::string(argv[2]));
    }
    std::cout << "jitterlab " << kVersion << '\n';
    return kExitOk;
  }
  const bool known_command =
      command == "sender" || command == "receiver" || command == "benchmark" || command == "report";
  if (known_command && argc > 2 && std::string(argv[2]) == "--help") {
    if (argc > 3) {
      return usage_error("unexpected argument: " + std::string(argv[3]));
    }
    std::cout << command_help_text(command);
    return kExitOk;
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
  emit_wrapped(std::cerr, "jitterlab: unknown command: " + command + "\n\n" + cli_help_text());
  return kExitUsage;
}

}  // namespace

std::string cli_help_text() {
  return
      "JitterLab v1 - real IPv4 loopback UDP transport, impairment and jitter buffer\n"
      "\n"
      "Usage:\n"
      "  jitterlab sender    --port P --rate N [options]\n"
      "  jitterlab receiver  --port P [options]\n"
      "  jitterlab benchmark [options]\n"
      "  jitterlab report    --input FILE [--compare FILE] [--format table|json|csv]\n"
      "  jitterlab --help\n"
      "  jitterlab --version\n"
      "  jitterlab <command> --help\n"
      "\n"
      "Options use `--name value` only; short flags, `help`, duplicate flags,\n"
      "unknown flags, missing values and positional arguments are usage errors.\n"
      "Default host/bind is 127.0.0.1; only 127.0.0.0/8 IPv4 literals are accepted.\n"
      "Units: probabilities are percent 0.00-100.00 (at most 2 decimals, stored as\n"
      "basis points); --delay, --jitter, --playout-delay are milliseconds; --rate\n"
      "is packets/second; --payload is bytes 0-1428 excluding the 24-byte header;\n"
      "--duration is seconds; --seed and --session-id are unsigned 64-bit decimal.\n"
      "Numbers are unsigned decimal without signs, spaces, exponents or trailing junk.\n"
      "\n" +
      sender_help_section() + "\n" + receiver_help_section() + "\n" + benchmark_help_section() +
      "\n" + report_help_section() +
      "\n"
      "Exit codes:\n"
      "  0    success: benchmark completed cleanly, report rendered, or finite\n"
      "       standalone run completed (100% loss may still exit 0 if checks pass)\n"
      "  1    usage/config error: unknown/duplicate flag, bad value/range/precision,\n"
      "       conflicting modes, incompatible comparison, --compare with CSV\n"
      "  2    runtime I/O or system failure: socket/thread failure, unreadable input\n"
      "       file, output write failure\n"
      "  3    incomplete measurement or report integrity failure: failed checks,\n"
      "       invalid report schema/status\n"
      "  130  interrupted by SIGINT after orderly cancellation\n"
      "  143  interrupted by SIGTERM after orderly cancellation\n";
}

int run_cli(int argc, char** argv) {
  std::string signal_error;
  if (!install_signal_handlers(&signal_error)) {
    emit_wrapped(std::cerr, "jitterlab: failed to install signal handlers: " + signal_error);
    return kExitRuntime;
  }
  try {
    return run_cli_impl(argc, argv);
  } catch (const std::exception& e) {
    emit_wrapped(std::cerr, "jitterlab: internal error: " + std::string(e.what()));
    return kExitRuntime;
  }
}

}  // namespace jitterlab
