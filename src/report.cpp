#include "jitterlab/report.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include "jitterlab/metrics.hpp"

namespace jitterlab {
namespace {

// Locale-independent fixed 6-decimal formatting for human/CSV output, delegated to the
// deterministic metrics helper. Non-finite values cannot come from a parsed report; render them
// as a visible marker rather than throwing.
std::string fmt6(double value) {
  if (!std::isfinite(value)) {
    return "non-finite";
  }
  if (value == 0.0) {
    value = 0.0;  // Normalize negative zero.
  }
  return format_fixed_6(value);
}

std::string opt_u64_text(const std::optional<std::uint64_t>& value) {
  return value ? std::to_string(*value) : "null";
}

std::string opt_double_text(const std::optional<double>& value) {
  return value ? fmt6(*value) : "null";
}

std::string bool_text(bool value) { return value ? "true" : "false"; }

bool opt_finite(const std::optional<double>& value) {
  return !value.has_value() || std::isfinite(*value);
}

// ------------------------------- Validation ----------------------------------

std::vector<std::string> collect_display_failures(const Report& report) {
  std::vector<std::string> failures;
  if (report.status != "completed") {
    failures.push_back("status: " + report.status + " (not a completed run)");
  }
  if (!report.completeness.all_offers_resolved) {
    failures.push_back("completeness.all_offers_resolved is false");
  }
  if (report.completeness.stats_queue_overflow) {
    failures.push_back("completeness.stats_queue_overflow is true");
  }
  if (!report.completeness.percentiles_valid) {
    failures.push_back("completeness.percentiles_valid is false");
  }
  for (const std::string& check : report.completeness.checks) {
    if (std::find(failures.begin(), failures.end(), check) == failures.end()) {
      failures.push_back(check);
    }
  }
  for (const std::string& check : validate_report(report)) {
    if (std::find(failures.begin(), failures.end(), check) == failures.end()) {
      failures.push_back(check);
    }
  }
  return failures;
}

// -------------------------------- CSV output ---------------------------------

const char* const kCsvHeader =
    "schema_version,status,topology,thread_count,protocol_version,model_version,"
    "rate_pps,duration_s,payload_bytes,seed,loss_bp,burst_loss_bp,burst_length,"
    "delay_ns,jitter_ns,reorder_bp,playout_delay_ns,buffer_capacity_packets,"
    "offered,planned_loss_drops,planned_burst_drops,planned_reorder_pairs,"
    "send_attempts,sent_ok,send_errors,"
    "scheduler_late_sends,scheduler_lateness_mean_ns,scheduler_lateness_max_ns,"
    "datagrams_total,invalid_total,foreign_session,valid_datagrams,unique_arrivals,"
    "duplicates,out_of_order,stale_outside_window,admission_drops,clock_violations,"
    "delivered,lost,expired_missing,late_dropped,overflow_dropped,"
    "wire_loss_ratio,wire_delivery_ratio,offered_loss_ratio,delivery_ratio,"
    "wire_samples,wire_mean_ns,wire_p50_ns,wire_p95_ns,wire_p99_ns,wire_max_ns,"
    "delivery_samples,delivery_mean_ns,delivery_p50_ns,delivery_p95_ns,delivery_p99_ns,delivery_max_ns,"
    "jitter_samples,wire_jitter_ns,throughput_window_s,sent_payload_bytes_per_s,"
    "delivered_payload_bytes_per_s,sent_packets_per_s,delivered_packets_per_s,"
    "buffer_enabled,buffer_admitted,buffer_delivered,buffer_late_dropped,"
    "buffer_overflow_dropped,buffer_expired_missing,buffer_occupancy_peak_packets,"
    "buffer_occupancy_mean_packets,buffer_occupancy_end_packets,percentiles_valid";

std::string csv_text(const std::string& value) {
  bool needs_quotes = false;
  for (const char c : value) {
    if (c == ',' || c == '"' || c == '\n' || c == '\r') {
      needs_quotes = true;
      break;
    }
  }
  if (!needs_quotes) {
    return value;
  }
  std::string out;
  out.reserve(value.size() + 2);
  out.push_back('"');
  for (const char c : value) {
    if (c == '"') {
      out += "\"\"";
    } else {
      out.push_back(c);
    }
  }
  out.push_back('"');
  return out;
}

std::string csv_opt_u64(const std::optional<std::uint64_t>& value) {
  return value ? std::to_string(*value) : "";
}

std::string csv_opt_double(const std::optional<double>& value) {
  return value ? fmt6(*value) : "";
}

// ------------------------------- Comparison ----------------------------------

std::optional<double> delta_opt_u64(const std::optional<std::uint64_t>& baseline,
                                    const std::optional<std::uint64_t>& candidate) {
  if (!baseline.has_value() || !candidate.has_value()) {
    return std::nullopt;
  }
  return static_cast<double>(*candidate) - static_cast<double>(*baseline);
}

std::optional<double> delta_opt_double(const std::optional<double>& baseline,
                                       const std::optional<double>& candidate) {
  if (!baseline.has_value() || !candidate.has_value()) {
    return std::nullopt;
  }
  return *candidate - *baseline;
}

std::optional<double> delta_u64(std::uint64_t baseline, std::uint64_t candidate) {
  return static_cast<double>(candidate) - static_cast<double>(baseline);
}

std::optional<double> delta_double(double baseline, double candidate) {
  return candidate - baseline;
}

std::vector<ComparisonDelta> compute_deltas(const Report& baseline,
                                            const Report& candidate) {
  std::vector<ComparisonDelta> deltas;
  deltas.reserve(27);
  const Report& b = baseline;
  const Report& c = candidate;

  // Integer/count/percentile/jitter/occupancy keys.
  deltas.push_back({"offered", true, delta_u64(b.traffic.offered, c.traffic.offered)});
  deltas.push_back({"sent_ok", true, delta_u64(b.traffic.sent_ok, c.traffic.sent_ok)});
  deltas.push_back({"delivered", true, delta_u64(b.delivery.delivered, c.delivery.delivered)});
  deltas.push_back({"lost", true, delta_u64(b.delivery.lost, c.delivery.lost)});
  deltas.push_back({"expired_missing", true,
                    delta_u64(b.delivery.expired_missing, c.delivery.expired_missing)});
  deltas.push_back({"late_dropped", true,
                    delta_u64(b.delivery.late_dropped, c.delivery.late_dropped)});
  deltas.push_back({"buffer_overflow_dropped", true,
                    delta_u64(b.delivery.buffer_overflow_dropped,
                              c.delivery.buffer_overflow_dropped)});
  deltas.push_back({"wire_p50_ns", true, delta_opt_u64(b.latency.wire_p50, c.latency.wire_p50)});
  deltas.push_back({"wire_p95_ns", true, delta_opt_u64(b.latency.wire_p95, c.latency.wire_p95)});
  deltas.push_back({"wire_p99_ns", true, delta_opt_u64(b.latency.wire_p99, c.latency.wire_p99)});
  deltas.push_back({"delivery_p50_ns", true,
                    delta_opt_u64(b.latency.delivery_p50, c.latency.delivery_p50)});
  deltas.push_back({"delivery_p95_ns", true,
                    delta_opt_u64(b.latency.delivery_p95, c.latency.delivery_p95)});
  deltas.push_back({"delivery_p99_ns", true,
                    delta_opt_u64(b.latency.delivery_p99, c.latency.delivery_p99)});
  deltas.push_back({"wire_jitter_ns", true,
                    delta_opt_u64(b.jitter.wire_smoothed, c.jitter.wire_smoothed)});
  deltas.push_back({"occupancy_peak_packets", true,
                    delta_opt_u64(b.buffer.occupancy_peak_packets,
                                  c.buffer.occupancy_peak_packets)});
  deltas.push_back({"occupancy_end_packets", true,
                    delta_opt_u64(b.buffer.occupancy_end_packets,
                                  c.buffer.occupancy_end_packets)});

  // Ratio/mean/throughput/mean-occupancy keys.
  deltas.push_back({"wire_loss_ratio", false,
                    delta_opt_double(b.delivery.wire_loss_ratio,
                                     c.delivery.wire_loss_ratio)});
  deltas.push_back({"wire_delivery_ratio", false,
                    delta_opt_double(b.delivery.wire_delivery_ratio,
                                     c.delivery.wire_delivery_ratio)});
  deltas.push_back({"offered_loss_ratio", false,
                    delta_opt_double(b.delivery.offered_loss_ratio,
                                     c.delivery.offered_loss_ratio)});
  deltas.push_back({"delivery_ratio", false,
                    delta_opt_double(b.delivery.delivery_ratio,
                                     c.delivery.delivery_ratio)});
  deltas.push_back({"wire_mean_ns", false,
                    delta_opt_double(b.latency.wire_mean, c.latency.wire_mean)});
  deltas.push_back({"delivery_mean_ns", false,
                    delta_opt_double(b.latency.delivery_mean, c.latency.delivery_mean)});
  deltas.push_back({"sent_payload_bytes_per_s", false,
                    delta_double(b.throughput.sent_payload_bytes_per_s,
                                 c.throughput.sent_payload_bytes_per_s)});
  deltas.push_back({"delivered_payload_bytes_per_s", false,
                    delta_double(b.throughput.delivered_payload_bytes_per_s,
                                 c.throughput.delivered_payload_bytes_per_s)});
  deltas.push_back({"sent_packets_per_s", false,
                    delta_double(b.throughput.sent_packets_per_s,
                                 c.throughput.sent_packets_per_s)});
  deltas.push_back({"delivered_packets_per_s", false,
                    delta_double(b.throughput.delivered_packets_per_s,
                                 c.throughput.delivered_packets_per_s)});
  deltas.push_back({"occupancy_mean_packets", false,
                    delta_opt_double(b.buffer.occupancy_mean_packets,
                                     c.buffer.occupancy_mean_packets)});
  return deltas;
}

bool lookup_metric(const Report& r, const std::string& field,
                   std::optional<double>& out) {
  if (field == "offered") {
    out = static_cast<double>(r.traffic.offered);
  } else if (field == "sent_ok") {
    out = static_cast<double>(r.traffic.sent_ok);
  } else if (field == "delivered") {
    out = static_cast<double>(r.delivery.delivered);
  } else if (field == "lost") {
    out = static_cast<double>(r.delivery.lost);
  } else if (field == "expired_missing") {
    out = static_cast<double>(r.delivery.expired_missing);
  } else if (field == "late_dropped") {
    out = static_cast<double>(r.delivery.late_dropped);
  } else if (field == "buffer_overflow_dropped") {
    out = static_cast<double>(r.delivery.buffer_overflow_dropped);
  } else if (field == "wire_p50_ns") {
    out = r.latency.wire_p50 ? std::optional<double>(static_cast<double>(*r.latency.wire_p50))
                             : std::nullopt;
  } else if (field == "wire_p95_ns") {
    out = r.latency.wire_p95 ? std::optional<double>(static_cast<double>(*r.latency.wire_p95))
                             : std::nullopt;
  } else if (field == "wire_p99_ns") {
    out = r.latency.wire_p99 ? std::optional<double>(static_cast<double>(*r.latency.wire_p99))
                             : std::nullopt;
  } else if (field == "delivery_p50_ns") {
    out = r.latency.delivery_p50
              ? std::optional<double>(static_cast<double>(*r.latency.delivery_p50))
              : std::nullopt;
  } else if (field == "delivery_p95_ns") {
    out = r.latency.delivery_p95
              ? std::optional<double>(static_cast<double>(*r.latency.delivery_p95))
              : std::nullopt;
  } else if (field == "delivery_p99_ns") {
    out = r.latency.delivery_p99
              ? std::optional<double>(static_cast<double>(*r.latency.delivery_p99))
              : std::nullopt;
  } else if (field == "wire_jitter_ns") {
    out = r.jitter.wire_smoothed
              ? std::optional<double>(static_cast<double>(*r.jitter.wire_smoothed))
              : std::nullopt;
  } else if (field == "occupancy_peak_packets") {
    out = r.buffer.occupancy_peak_packets
              ? std::optional<double>(static_cast<double>(*r.buffer.occupancy_peak_packets))
              : std::nullopt;
  } else if (field == "occupancy_end_packets") {
    out = r.buffer.occupancy_end_packets
              ? std::optional<double>(static_cast<double>(*r.buffer.occupancy_end_packets))
              : std::nullopt;
  } else if (field == "wire_loss_ratio") {
    out = r.delivery.wire_loss_ratio;
  } else if (field == "wire_delivery_ratio") {
    out = r.delivery.wire_delivery_ratio;
  } else if (field == "offered_loss_ratio") {
    out = r.delivery.offered_loss_ratio;
  } else if (field == "delivery_ratio") {
    out = r.delivery.delivery_ratio;
  } else if (field == "wire_mean_ns") {
    out = r.latency.wire_mean;
  } else if (field == "delivery_mean_ns") {
    out = r.latency.delivery_mean;
  } else if (field == "sent_payload_bytes_per_s") {
    out = r.throughput.sent_payload_bytes_per_s;
  } else if (field == "delivered_payload_bytes_per_s") {
    out = r.throughput.delivered_payload_bytes_per_s;
  } else if (field == "sent_packets_per_s") {
    out = r.throughput.sent_packets_per_s;
  } else if (field == "delivered_packets_per_s") {
    out = r.throughput.delivered_packets_per_s;
  } else if (field == "occupancy_mean_packets") {
    out = r.buffer.occupancy_mean_packets;
  } else {
    return false;
  }
  return true;
}

std::string format_metric_value(bool integer, const std::optional<double>& value) {
  if (!value.has_value()) {
    return "null";
  }
  if (integer) {
    return std::to_string(static_cast<long long>(std::llround(*value)));
  }
  return fmt6(*value);
}

std::atomic<unsigned long long> g_atomic_write_counter{0};

}  // namespace

// -------------------------------- Validation ---------------------------------

std::vector<std::string> validate_report(const Report& r) {
  std::vector<std::string> failures;
  const bool complete = (r.status == "completed");

  AccountingInputs inputs;
  inputs.offered = r.traffic.offered;
  inputs.planned_loss_drops = r.traffic.planned_loss_drops;
  inputs.planned_burst_drops = r.traffic.planned_burst_drops;
  inputs.send_attempts = r.traffic.send_attempts;
  inputs.sent_ok = r.traffic.sent_ok;
  inputs.send_errors = r.traffic.send_errors;

  inputs.datagrams_total = r.receiver.datagrams_total;
  inputs.invalid_short = r.receiver.invalid_short;
  inputs.invalid_magic = r.receiver.invalid_magic;
  inputs.invalid_version = r.receiver.invalid_version;
  inputs.invalid_flags = r.receiver.invalid_flags;
  inputs.invalid_session = r.receiver.invalid_session;
  inputs.invalid_oversized = r.receiver.invalid_oversized;
  inputs.invalid_payload_size = r.receiver.invalid_payload_size;
  inputs.foreign_session = r.receiver.foreign_session;
  inputs.valid_datagrams = r.receiver.valid_datagrams;
  inputs.unique_arrivals = r.receiver.unique_arrivals;
  inputs.duplicates = r.receiver.duplicates;
  inputs.stale_outside_window = r.receiver.stale_outside_window;
  inputs.admission_drops = r.receiver.admission_drops;
  inputs.clock_violations = r.receiver.clock_violations;

  inputs.delivered = r.delivery.delivered;
  inputs.lost = r.delivery.lost;
  inputs.expired_missing = r.delivery.expired_missing;
  inputs.late_dropped = r.delivery.late_dropped;
  inputs.buffer_overflow_dropped = r.delivery.buffer_overflow_dropped;

  inputs.buffer_enabled = r.buffer.enabled;
  inputs.complete = complete;
  inputs.buffer_admitted = r.buffer.admitted.value_or(0);
  inputs.buffer_delivered = r.buffer.delivered.value_or(0);
  inputs.buffer_late_dropped = r.buffer.late_dropped.value_or(0);
  inputs.buffer_block_overflow_dropped = r.buffer.overflow_dropped.value_or(0);
  inputs.buffer_expired_missing = r.buffer.expired_missing.value_or(0);
  inputs.buffer_occupancy_end_packets = r.buffer.occupancy_end_packets.value_or(0);

  {
    const std::vector<std::string> accounting = check_accounting(inputs);
    failures.insert(failures.end(), accounting.begin(), accounting.end());
  }

  // ------------------------- Report-model invariants -------------------------
  if (r.status != "completed" && r.status != "incomplete" && r.status != "aborted") {
    failures.push_back("status is not one of completed/incomplete/aborted");
  }

  // Config ranges mirror runtime validate_benchmark_config.
  if (r.config.rate_pps < 1 || r.config.rate_pps > 100000) {
    failures.push_back("config: rate_pps must be in [1, 100000]");
  }
  if (r.config.duration_s < 1 || r.config.duration_s > 600) {
    failures.push_back("config: duration_s must be in [1, 600]");
  }
  {
    const std::uint64_t configured_offers =
        static_cast<std::uint64_t>(r.config.rate_pps) *
        static_cast<std::uint64_t>(r.config.duration_s);
    if (configured_offers > 10000000ULL) {
      failures.push_back("config: rate_pps * duration_s must not exceed 10000000");
    }
  }
  if (r.config.payload_bytes > 1428) {
    failures.push_back("config: payload_bytes must be in [0, 1428]");
  }
  if (r.config.loss_bp > 10000) {
    failures.push_back("config: loss_bp must be in [0, 10000]");
  }
  if (r.config.burst_loss_bp > 10000) {
    failures.push_back("config: burst_loss_bp must be in [0, 10000]");
  }
  if (r.config.reorder_bp > 10000) {
    failures.push_back("config: reorder_bp must be in [0, 10000]");
  }
  if (r.config.burst_length < 1 || r.config.burst_length > 1000) {
    failures.push_back("config: burst_length must be in [1, 1000]");
  }
  if (r.config.delay_ns > 60000000000ULL) {
    failures.push_back("config: delay_ns must not exceed 60000000000");
  }
  if (r.config.jitter_ns > 60000000000ULL) {
    failures.push_back("config: jitter_ns must not exceed 60000000000");
  }
  if (r.config.playout_delay_ns > 60000000000ULL) {
    failures.push_back("config: playout_delay_ns must not exceed 60000000000");
  }
  if (r.config.buffer_capacity_packets < 1 ||
      r.config.buffer_capacity_packets > 1048576) {
    failures.push_back("config: buffer_capacity_packets must be in [1, 1048576]");
  }

  // Environment metadata must be present and non-empty.
  auto require_environment_field = [&](const char* name, const std::string& value) {
    if (value.empty()) {
      failures.push_back(std::string("environment: ") + name + " must not be empty");
    }
  };
  require_environment_field("os", r.environment.os);
  require_environment_field("kernel", r.environment.kernel);
  require_environment_field("arch", r.environment.arch);
  require_environment_field("compiler", r.environment.compiler);
  require_environment_field("build_type", r.environment.build_type);
  require_environment_field("sanitizers", r.environment.sanitizers);
  if (r.environment.logical_cpus < 1) {
    failures.push_back("environment: logical_cpus must be >= 1");
  }

  // Scheduling plan and lateness consistency.
  if (r.traffic.planned_reorder_pairs > r.traffic.offered / 2) {
    failures.push_back("traffic.planned_reorder_pairs > traffic.offered / 2");
  }
  // scheduler_late_sends counts a subset of send attempts (t_send > t_due).
  if (r.traffic.scheduler_late_sends > r.traffic.send_attempts) {
    failures.push_back("traffic.scheduler_late_sends > traffic.send_attempts");
  }
  if (r.traffic.send_attempts == 0) {
    if (r.traffic.scheduler_late_sends != 0) {
      failures.push_back(
          "traffic.send_attempts == 0 requires traffic.scheduler_late_sends == 0");
    }
    if (r.traffic.scheduler_lateness_mean_ns.has_value() ||
        r.traffic.scheduler_lateness_max_ns.has_value()) {
      failures.push_back(
          "traffic.send_attempts == 0 requires null scheduler_lateness fields");
    }
  } else {
    if (!r.traffic.scheduler_lateness_max_ns.has_value()) {
      failures.push_back(
          "traffic.scheduler_lateness_max_ns must be present when send_attempts > 0");
    }
    if (!r.traffic.scheduler_lateness_mean_ns.has_value()) {
      failures.push_back(
          "traffic.scheduler_lateness_mean_ns must be present when send_attempts > 0");
    } else {
      const double lateness_mean = *r.traffic.scheduler_lateness_mean_ns;
      if (std::isfinite(lateness_mean) && lateness_mean < 0.0) {
        failures.push_back("traffic.scheduler_lateness_mean_ns must be >= 0");
      }
      if (r.traffic.scheduler_lateness_max_ns.has_value() && std::isfinite(lateness_mean) &&
          lateness_mean >
              static_cast<double>(*r.traffic.scheduler_lateness_max_ns) + 1e-6) {
        failures.push_back(
            "traffic.scheduler_lateness_mean_ns > traffic.scheduler_lateness_max_ns");
      }
    }
    // No late sends means no observed lateness at all.
    if (r.traffic.scheduler_late_sends == 0) {
      const bool mean_nonzero = r.traffic.scheduler_lateness_mean_ns.has_value() &&
                                *r.traffic.scheduler_lateness_mean_ns != 0.0;
      const bool max_nonzero = r.traffic.scheduler_lateness_max_ns.has_value() &&
                               *r.traffic.scheduler_lateness_max_ns != 0;
      if (mean_nonzero || max_nonzero) {
        failures.push_back(
            "traffic.scheduler_late_sends == 0 requires zero "
            "scheduler_lateness_mean_ns/max_ns");
      }
    }
  }

  const bool raw = r.threading.topology == "raw";
  const bool buffered = r.threading.topology == "buffered";
  if (!raw && !buffered) {
    failures.push_back("threading.topology is not raw or buffered");
  }
  if (raw && r.threading.thread_count != 3) {
    failures.push_back("raw topology: thread_count != 3");
  }
  if (buffered && r.threading.thread_count != 4) {
    failures.push_back("buffered topology: thread_count != 4");
  }
  if (raw && r.buffer.enabled) {
    failures.push_back("raw topology: buffer.enabled is true");
  }
  if (buffered && !r.buffer.enabled) {
    failures.push_back("buffered topology: buffer.enabled is false");
  }
  if (buffered && r.config.playout_delay_ns == 0) {
    failures.push_back("buffered topology: config.playout_delay_ns must be > 0");
  }

  if (r.receiver.admission_drops != r.delivery.admission_drops) {
    failures.push_back("receiver.admission_drops != delivery.admission_drops");
  }
  if (r.buffer.playout_delay_ns != r.config.playout_delay_ns) {
    failures.push_back("buffer.playout_delay_ns != config.playout_delay_ns");
  }

  if (raw) {
    if (r.config.playout_delay_ns != 0) {
      failures.push_back("raw topology: config.playout_delay_ns != 0");
    }
    if (r.buffer.capacity_packets.has_value()) {
      failures.push_back("raw topology: buffer.capacity_packets must be null");
    }
    if (r.buffer.admitted.has_value()) {
      failures.push_back("raw topology: buffer.admitted must be null");
    }
    if (r.buffer.delivered.has_value()) {
      failures.push_back("raw topology: buffer.delivered must be null");
    }
    if (r.buffer.late_dropped.has_value()) {
      failures.push_back("raw topology: buffer.late_dropped must be null");
    }
    if (r.buffer.overflow_dropped.has_value()) {
      failures.push_back("raw topology: buffer.overflow_dropped must be null");
    }
    if (r.buffer.expired_missing.has_value()) {
      failures.push_back("raw topology: buffer.expired_missing must be null");
    }
    if (r.buffer.occupancy_peak_packets.has_value()) {
      failures.push_back("raw topology: buffer.occupancy_peak_packets must be null");
    }
    if (r.buffer.occupancy_mean_packets.has_value()) {
      failures.push_back("raw topology: buffer.occupancy_mean_packets must be null");
    }
    if (r.buffer.occupancy_end_packets.has_value()) {
      failures.push_back("raw topology: buffer.occupancy_end_packets must be null");
    }
  }

  if (buffered) {
    if (!r.buffer.capacity_packets.has_value()) {
      failures.push_back("buffered topology: buffer.capacity_packets must not be null");
    }
    if (!r.buffer.admitted.has_value()) {
      failures.push_back("buffered topology: buffer.admitted must not be null");
    }
    if (!r.buffer.delivered.has_value()) {
      failures.push_back("buffered topology: buffer.delivered must not be null");
    }
    if (!r.buffer.late_dropped.has_value()) {
      failures.push_back("buffered topology: buffer.late_dropped must not be null");
    }
    if (!r.buffer.overflow_dropped.has_value()) {
      failures.push_back("buffered topology: buffer.overflow_dropped must not be null");
    }
    if (!r.buffer.expired_missing.has_value()) {
      failures.push_back("buffered topology: buffer.expired_missing must not be null");
    }
    if (!r.buffer.occupancy_peak_packets.has_value()) {
      failures.push_back(
          "buffered topology: buffer.occupancy_peak_packets must not be null");
    }
    if (!r.buffer.occupancy_end_packets.has_value()) {
      failures.push_back("buffered topology: buffer.occupancy_end_packets must not be null");
    }
    if (r.buffer.capacity_packets.has_value()) {
      const std::uint64_t capacity = *r.buffer.capacity_packets;
      if (capacity == 0) {
        failures.push_back("buffered topology: buffer.capacity_packets must be > 0");
      }
      if (capacity != r.config.buffer_capacity_packets) {
        failures.push_back("buffer.capacity_packets != config.buffer_capacity_packets");
      }
      if (r.buffer.occupancy_peak_packets.has_value() &&
          *r.buffer.occupancy_peak_packets > capacity) {
        failures.push_back("buffer.occupancy_peak_packets > buffer.capacity_packets");
      }
    }
  }

  // Latency and jitter model invariants.
  if (r.latency.unit != "ns") {
    failures.push_back("latency.unit != \"ns\"");
  }
  if (r.jitter.unit != "ns") {
    failures.push_back("jitter.unit != \"ns\"");
  }
  if (r.latency.percentiles_valid != r.completeness.percentiles_valid) {
    failures.push_back("latency.percentiles_valid != completeness.percentiles_valid");
  }

  auto check_scope = [&](const char* scope, std::uint64_t samples, bool percentiles_valid,
                         const std::optional<double>& mean,
                         const std::optional<std::uint64_t>& p50,
                         const std::optional<std::uint64_t>& p95,
                         const std::optional<std::uint64_t>& p99,
                         const std::optional<std::uint64_t>& max) {
    const std::string prefix(scope);
    if (samples == 0) {
      if (mean.has_value() || p50.has_value() || p95.has_value() || p99.has_value() ||
          max.has_value()) {
        failures.push_back(prefix +
                           ": empty samples require null mean and percentile fields");
      }
      return;
    }
    if (percentiles_valid) {
      if (!mean.has_value() || !p50.has_value() || !p95.has_value() || !p99.has_value() ||
          !max.has_value()) {
        failures.push_back(prefix +
                           ": non-empty valid samples require mean and percentile fields");
      } else if (*p50 > *p95 || *p95 > *p99 || *p99 > *max) {
        failures.push_back(prefix + ": percentile fields are not ordered");
      }
    } else if (mean.has_value() || p50.has_value() || p95.has_value() || p99.has_value() ||
               max.has_value()) {
      failures.push_back(prefix +
                         ": invalid percentiles require null mean and percentile fields");
    }
  };
  check_scope("latency.wire", r.latency.wire_samples, r.latency.percentiles_valid,
              r.latency.wire_mean, r.latency.wire_p50, r.latency.wire_p95,
              r.latency.wire_p99, r.latency.wire_max);
  check_scope("latency.delivery", r.latency.delivery_samples,
              r.latency.percentiles_valid, r.latency.delivery_mean,
              r.latency.delivery_p50, r.latency.delivery_p95, r.latency.delivery_p99,
              r.latency.delivery_max);

  if (complete) {
    if (r.latency.wire_samples != r.receiver.unique_arrivals) {
      failures.push_back("complete run: latency.wire_samples != receiver.unique_arrivals");
    }
    if (r.latency.delivery_samples != r.delivery.delivered) {
      failures.push_back("complete run: latency.delivery_samples != delivery.delivered");
    }
    const std::uint64_t expected_jitter_samples =
        r.receiver.unique_arrivals == 0 ? 0 : r.receiver.unique_arrivals - 1;
    if (r.jitter.samples != expected_jitter_samples) {
      failures.push_back("complete run: jitter.samples != unique_arrivals - 1");
    }
  }
  if (raw && r.latency.wire_samples != r.latency.delivery_samples) {
    failures.push_back("raw topology: latency.wire_samples != latency.delivery_samples");
  }
  if (raw) {
    auto optional_double_close = [](const std::optional<double>& a,
                                    const std::optional<double>& b) {
      if (a.has_value() != b.has_value()) {
        return false;
      }
      if (!a.has_value()) {
        return true;
      }
      return std::fabs(*a - *b) <= 1e-6;
    };
    if (!optional_double_close(r.latency.wire_mean, r.latency.delivery_mean)) {
      failures.push_back("raw topology: latency.wire_mean != latency.delivery_mean");
    }
    if (r.latency.wire_p50 != r.latency.delivery_p50) {
      failures.push_back("raw topology: latency.wire_p50 != latency.delivery_p50");
    }
    if (r.latency.wire_p95 != r.latency.delivery_p95) {
      failures.push_back("raw topology: latency.wire_p95 != latency.delivery_p95");
    }
    if (r.latency.wire_p99 != r.latency.delivery_p99) {
      failures.push_back("raw topology: latency.wire_p99 != latency.delivery_p99");
    }
    if (r.latency.wire_max != r.latency.delivery_max) {
      failures.push_back("raw topology: latency.wire_max != latency.delivery_max");
    }
  }
  if (r.jitter.samples == 0) {
    if (r.jitter.wire_smoothed.has_value()) {
      failures.push_back("jitter.wire_smoothed must be null when samples == 0");
    }
  } else if (!r.jitter.wire_smoothed.has_value()) {
    failures.push_back("jitter.wire_smoothed must be present when samples > 0");
  }

  if (r.throughput.window_s != r.config.duration_s) {
    failures.push_back("throughput.window_s != config.duration_s");
  }

  // Recompute throughput from counts and config; reported values are rounded to 6 decimals.
  if (r.config.duration_s > 0) {
    const ThroughputSummary expected =
        compute_throughput(r.traffic.sent_ok, r.delivery.delivered, r.config.payload_bytes,
                           r.config.duration_s);
    auto check_throughput_value = [&](double actual, double expected_value, const char* path) {
      if (!std::isfinite(actual)) {
        return;  // Reported by the non-finite check below.
      }
      const double tolerance = std::max(1e-6, 1e-9 * std::fabs(expected_value));
      if (std::fabs(actual - expected_value) > tolerance) {
        failures.push_back(std::string(path) +
                           " does not match compute_throughput(sent_ok, delivered, "
                           "payload_bytes, duration_s)");
      }
    };
    check_throughput_value(r.throughput.sent_payload_bytes_per_s,
                           expected.sent_payload_bytes_per_s,
                           "throughput.sent_payload_bytes_per_s");
    check_throughput_value(r.throughput.delivered_payload_bytes_per_s,
                           expected.delivered_payload_bytes_per_s,
                           "throughput.delivered_payload_bytes_per_s");
    check_throughput_value(r.throughput.sent_packets_per_s, expected.sent_packets_per_s,
                           "throughput.sent_packets_per_s");
    check_throughput_value(r.throughput.delivered_packets_per_s,
                           expected.delivered_packets_per_s,
                           "throughput.delivered_packets_per_s");
  }

  // Non-finite values are never valid report numbers.
  if (!std::isfinite(r.throughput.sent_payload_bytes_per_s) ||
      !std::isfinite(r.throughput.delivered_payload_bytes_per_s) ||
      !std::isfinite(r.throughput.sent_packets_per_s) ||
      !std::isfinite(r.throughput.delivered_packets_per_s)) {
    failures.push_back("throughput contains a non-finite value");
  }
  if (!opt_finite(r.traffic.scheduler_lateness_mean_ns)) {
    failures.push_back("traffic.scheduler_lateness_mean_ns is non-finite");
  }
  if (!opt_finite(r.delivery.wire_loss_ratio) ||
      !opt_finite(r.delivery.wire_delivery_ratio) ||
      !opt_finite(r.delivery.offered_loss_ratio) ||
      !opt_finite(r.delivery.delivery_ratio)) {
    failures.push_back("delivery contains a non-finite ratio");
  }
  if (!opt_finite(r.latency.wire_mean) || !opt_finite(r.latency.delivery_mean)) {
    failures.push_back("latency contains a non-finite mean");
  }
  if (!opt_finite(r.buffer.occupancy_mean_packets)) {
    failures.push_back("buffer.occupancy_mean_packets is non-finite");
  }

  // Ratio identities: null exactly when the denominator is zero, otherwise matching the
  // documented formula within the 6-decimal serialization rounding.
  if (r.receiver.unique_arrivals > r.traffic.offered) {
    failures.push_back("receiver.unique_arrivals > traffic.offered");
  }
  auto check_ratio = [&](const std::optional<double>& actual,
                         const std::optional<double>& expected, const char* path,
                         const char* formula) {
    if (actual.has_value() != expected.has_value()) {
      failures.push_back(std::string(path) + ": must be " +
                         (expected.has_value() ? "present" : "null") + " for " + formula);
      return;
    }
    if (actual.has_value() && expected.has_value() &&
        std::fabs(*actual - *expected) > 6e-7 + 1e-12) {
      failures.push_back(std::string(path) + " does not match " + formula);
    }
  };
  check_ratio(r.delivery.wire_loss_ratio,
              safe_ratio(r.delivery.lost, r.traffic.sent_ok), "delivery.wire_loss_ratio",
              "lost / sent_ok");
  check_ratio(r.delivery.wire_delivery_ratio,
              safe_ratio(r.receiver.unique_arrivals, r.traffic.sent_ok),
              "delivery.wire_delivery_ratio", "unique_arrivals / sent_ok");
  std::optional<double> offered_loss;
  if (r.traffic.offered > 0) {
    const double offered = static_cast<double>(r.traffic.offered);
    const double unique = static_cast<double>(r.receiver.unique_arrivals);
    offered_loss = (offered - unique) / offered;
  }
  check_ratio(r.delivery.offered_loss_ratio, offered_loss, "delivery.offered_loss_ratio",
              "(offered - unique_arrivals) / offered");
  check_ratio(r.delivery.delivery_ratio,
              safe_ratio(r.delivery.delivered, r.traffic.offered),
              "delivery.delivery_ratio", "delivered / offered");

  return failures;
}

bool report_is_complete_and_consistent(const Report& report) {
  if (report.status != "completed") {
    return false;
  }
  if (!report.completeness.all_offers_resolved) {
    return false;
  }
  if (report.completeness.stats_queue_overflow) {
    return false;
  }
  if (!report.completeness.percentiles_valid) {
    return false;
  }
  if (!report.completeness.checks.empty()) {
    return false;
  }
  return validate_report(report).empty();
}

// -------------------------------- Renderers ----------------------------------

std::string render_report_table(const Report& r) {
  const bool clean = report_is_complete_and_consistent(r);
  const std::vector<std::string> failures = collect_display_failures(r);

  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << "JitterLab benchmark report\n";
  out << "Status: " << r.status << "\n";
  if (clean) {
    out << "Result: COMPLETE\n";
  } else {
    out << "Result: NOT A VALID COMPLETE RESULT\n";
    out << "WARNING: do not treat this output as a completed benchmark result";
    if (r.status != "completed") {
      out << " (status: " << r.status << ")";
    }
    if (!failures.empty()) {
      out << " (" << failures.size() << " failed check"
          << (failures.size() == 1 ? "" : "s") << ")";
    }
    out << "\n";
  }
  out << "\n";

  out << "Provenance:\n";
  out << "  Network path: " << r.method.network_path << "\n";
  out << "  Impairment: " << r.method.impairment_placement
      << " (sender-side simulated impairment before sendto, not a measured network effect)\n";
  out << "  Clock: " << r.method.clock
      << " (same-host monotonic latency; includes simulated delay/jitter/queueing)\n";
  out << "  Topology: " << r.threading.topology << " (" << r.threading.thread_count
      << " threads";
  if (r.threading.topology == "raw") {
    out << "; raw: no jitter buffer, unique arrivals delivered at t_recv)\n";
  } else {
    out << "; buffered: jitter buffer enabled, delivery latency includes playout delay)\n";
  }
  out << "  Percentiles: " << r.method.percentile_method
      << "; jitter estimator: " << r.method.jitter_estimator << "\n";
  out << "  Protocol version: " << r.method.protocol_version
      << "; model version: " << r.method.model_version
      << "; schema version: " << r.schema_version << "\n";
  out << "\n";

  out << "Configuration:\n";
  out << "  rate_pps=" << r.config.rate_pps << " duration_s=" << r.config.duration_s
      << " payload_bytes=" << r.config.payload_bytes << " seed=" << r.config.seed << "\n";
  out << "  loss_bp=" << r.config.loss_bp << " burst_loss_bp=" << r.config.burst_loss_bp
      << " burst_length=" << r.config.burst_length << " delay_ns=" << r.config.delay_ns
      << " jitter_ns=" << r.config.jitter_ns << " reorder_bp=" << r.config.reorder_bp
      << "\n";
  out << "  playout_delay_ns=" << r.config.playout_delay_ns
      << " buffer_capacity_packets=" << r.config.buffer_capacity_packets << "\n";
  out << "\n";

  out << "Traffic (sender):\n";
  out << "  offered=" << r.traffic.offered
      << " planned_loss_drops=" << r.traffic.planned_loss_drops
      << " planned_burst_drops=" << r.traffic.planned_burst_drops
      << " planned_reorder_pairs=" << r.traffic.planned_reorder_pairs
      << " send_attempts=" << r.traffic.send_attempts << "\n";
  out << "  sent_ok=" << r.traffic.sent_ok << " send_errors=" << r.traffic.send_errors
      << " scheduler_late_sends=" << r.traffic.scheduler_late_sends << "\n";
  out << "  scheduler_lateness_mean_ns="
      << opt_double_text(r.traffic.scheduler_lateness_mean_ns)
      << " scheduler_lateness_max_ns="
      << opt_u64_text(r.traffic.scheduler_lateness_max_ns) << "\n";
  out << "\n";

  out << "Receiver (wire):\n";
  out << "  datagrams_total=" << r.receiver.datagrams_total
      << " invalid_short=" << r.receiver.invalid_short
      << " invalid_magic=" << r.receiver.invalid_magic
      << " invalid_version=" << r.receiver.invalid_version << "\n";
  out << "  invalid_flags=" << r.receiver.invalid_flags
      << " invalid_session=" << r.receiver.invalid_session
      << " invalid_oversized=" << r.receiver.invalid_oversized
      << " invalid_payload_size=" << r.receiver.invalid_payload_size
      << " foreign_session=" << r.receiver.foreign_session << "\n";
  out << "  valid_datagrams=" << r.receiver.valid_datagrams
      << " unique_arrivals=" << r.receiver.unique_arrivals
      << " duplicates=" << r.receiver.duplicates
      << " out_of_order=" << r.receiver.out_of_order << "\n";
  out << "  stale_outside_window=" << r.receiver.stale_outside_window
      << " admission_drops=" << r.receiver.admission_drops
      << " clock_violations=" << r.receiver.clock_violations << "\n";
  out << "\n";

  out << "Delivery:\n";
  out << "  delivered=" << r.delivery.delivered << " lost=" << r.delivery.lost
      << " expired_missing=" << r.delivery.expired_missing
      << " late_dropped=" << r.delivery.late_dropped << "\n";
  out << "  buffer_overflow_dropped=" << r.delivery.buffer_overflow_dropped
      << " admission_drops=" << r.delivery.admission_drops << "\n";
  out << "  wire_loss_ratio=" << opt_double_text(r.delivery.wire_loss_ratio)
      << " wire_delivery_ratio=" << opt_double_text(r.delivery.wire_delivery_ratio)
      << " offered_loss_ratio=" << opt_double_text(r.delivery.offered_loss_ratio)
      << " delivery_ratio=" << opt_double_text(r.delivery.delivery_ratio) << "\n";
  out << "\n";

  out << "Latency (" << r.latency.unit << "):\n";
  out << "  percentiles_valid=" << bool_text(r.latency.percentiles_valid) << "\n";
  out << "  wire: samples=" << r.latency.wire_samples
      << " mean=" << opt_double_text(r.latency.wire_mean)
      << " p50=" << opt_u64_text(r.latency.wire_p50)
      << " p95=" << opt_u64_text(r.latency.wire_p95)
      << " p99=" << opt_u64_text(r.latency.wire_p99)
      << " max=" << opt_u64_text(r.latency.wire_max) << "\n";
  out << "  delivery: samples=" << r.latency.delivery_samples
      << " mean=" << opt_double_text(r.latency.delivery_mean)
      << " p50=" << opt_u64_text(r.latency.delivery_p50)
      << " p95=" << opt_u64_text(r.latency.delivery_p95)
      << " p99=" << opt_u64_text(r.latency.delivery_p99)
      << " max=" << opt_u64_text(r.latency.delivery_max) << "\n";
  out << "\n";

  out << "Jitter (" << r.jitter.unit << "):\n";
  out << "  samples=" << r.jitter.samples
      << " wire_smoothed=" << opt_u64_text(r.jitter.wire_smoothed) << "\n";
  out << "\n";

  out << "Throughput:\n";
  out << "  window_s=" << r.throughput.window_s << "\n";
  out << "  sent_payload_bytes_per_s=" << fmt6(r.throughput.sent_payload_bytes_per_s)
      << " delivered_payload_bytes_per_s="
      << fmt6(r.throughput.delivered_payload_bytes_per_s) << "\n";
  out << "  sent_packets_per_s=" << fmt6(r.throughput.sent_packets_per_s)
      << " delivered_packets_per_s=" << fmt6(r.throughput.delivered_packets_per_s) << "\n";
  out << "\n";

  out << "Buffer:\n";
  out << "  enabled=" << bool_text(r.buffer.enabled)
      << " capacity_packets=" << opt_u64_text(r.buffer.capacity_packets)
      << " playout_delay_ns=" << r.buffer.playout_delay_ns << "\n";
  out << "  admitted=" << opt_u64_text(r.buffer.admitted)
      << " delivered=" << opt_u64_text(r.buffer.delivered)
      << " late_dropped=" << opt_u64_text(r.buffer.late_dropped)
      << " overflow_dropped=" << opt_u64_text(r.buffer.overflow_dropped)
      << " expired_missing=" << opt_u64_text(r.buffer.expired_missing) << "\n";
  out << "  occupancy_peak_packets=" << opt_u64_text(r.buffer.occupancy_peak_packets)
      << " occupancy_mean_packets=" << opt_double_text(r.buffer.occupancy_mean_packets)
      << " occupancy_end_packets=" << opt_u64_text(r.buffer.occupancy_end_packets) << "\n";
  out << "\n";

  out << "Completeness:\n";
  out << "  all_offers_resolved=" << bool_text(r.completeness.all_offers_resolved)
      << " stats_queue_overflow=" << bool_text(r.completeness.stats_queue_overflow)
      << " percentiles_valid=" << bool_text(r.completeness.percentiles_valid) << "\n";
  out << "Completeness failures:\n";
  if (failures.empty()) {
    out << "  none\n";
  } else {
    for (const std::string& failure : failures) {
      out << "  - " << failure << "\n";
    }
  }
  return out.str();
}

std::string render_report_csv(const Report& r) {
  const std::uint64_t invalid_total = r.receiver.invalid_short + r.receiver.invalid_magic +
                                      r.receiver.invalid_version + r.receiver.invalid_flags +
                                      r.receiver.invalid_session +
                                      r.receiver.invalid_oversized +
                                      r.receiver.invalid_payload_size;
  std::vector<std::string> fields;
  fields.reserve(76);
  fields.push_back(std::to_string(r.schema_version));
  fields.push_back(csv_text(r.status));
  fields.push_back(csv_text(r.threading.topology));
  fields.push_back(std::to_string(r.threading.thread_count));
  fields.push_back(std::to_string(r.method.protocol_version));
  fields.push_back(std::to_string(r.method.model_version));
  fields.push_back(std::to_string(r.config.rate_pps));
  fields.push_back(std::to_string(r.config.duration_s));
  fields.push_back(std::to_string(r.config.payload_bytes));
  fields.push_back(std::to_string(r.config.seed));
  fields.push_back(std::to_string(r.config.loss_bp));
  fields.push_back(std::to_string(r.config.burst_loss_bp));
  fields.push_back(std::to_string(r.config.burst_length));
  fields.push_back(std::to_string(r.config.delay_ns));
  fields.push_back(std::to_string(r.config.jitter_ns));
  fields.push_back(std::to_string(r.config.reorder_bp));
  fields.push_back(std::to_string(r.config.playout_delay_ns));
  fields.push_back(std::to_string(r.config.buffer_capacity_packets));

  fields.push_back(std::to_string(r.traffic.offered));
  fields.push_back(std::to_string(r.traffic.planned_loss_drops));
  fields.push_back(std::to_string(r.traffic.planned_burst_drops));
  fields.push_back(std::to_string(r.traffic.planned_reorder_pairs));
  fields.push_back(std::to_string(r.traffic.send_attempts));
  fields.push_back(std::to_string(r.traffic.sent_ok));
  fields.push_back(std::to_string(r.traffic.send_errors));
  fields.push_back(std::to_string(r.traffic.scheduler_late_sends));
  fields.push_back(csv_opt_double(r.traffic.scheduler_lateness_mean_ns));
  fields.push_back(csv_opt_u64(r.traffic.scheduler_lateness_max_ns));

  fields.push_back(std::to_string(r.receiver.datagrams_total));
  fields.push_back(std::to_string(invalid_total));
  fields.push_back(std::to_string(r.receiver.foreign_session));
  fields.push_back(std::to_string(r.receiver.valid_datagrams));
  fields.push_back(std::to_string(r.receiver.unique_arrivals));
  fields.push_back(std::to_string(r.receiver.duplicates));
  fields.push_back(std::to_string(r.receiver.out_of_order));
  fields.push_back(std::to_string(r.receiver.stale_outside_window));
  fields.push_back(std::to_string(r.receiver.admission_drops));
  fields.push_back(std::to_string(r.receiver.clock_violations));

  fields.push_back(std::to_string(r.delivery.delivered));
  fields.push_back(std::to_string(r.delivery.lost));
  fields.push_back(std::to_string(r.delivery.expired_missing));
  fields.push_back(std::to_string(r.delivery.late_dropped));
  fields.push_back(std::to_string(r.delivery.buffer_overflow_dropped));
  fields.push_back(csv_opt_double(r.delivery.wire_loss_ratio));
  fields.push_back(csv_opt_double(r.delivery.wire_delivery_ratio));
  fields.push_back(csv_opt_double(r.delivery.offered_loss_ratio));
  fields.push_back(csv_opt_double(r.delivery.delivery_ratio));

  fields.push_back(std::to_string(r.latency.wire_samples));
  fields.push_back(csv_opt_double(r.latency.wire_mean));
  fields.push_back(csv_opt_u64(r.latency.wire_p50));
  fields.push_back(csv_opt_u64(r.latency.wire_p95));
  fields.push_back(csv_opt_u64(r.latency.wire_p99));
  fields.push_back(csv_opt_u64(r.latency.wire_max));
  fields.push_back(std::to_string(r.latency.delivery_samples));
  fields.push_back(csv_opt_double(r.latency.delivery_mean));
  fields.push_back(csv_opt_u64(r.latency.delivery_p50));
  fields.push_back(csv_opt_u64(r.latency.delivery_p95));
  fields.push_back(csv_opt_u64(r.latency.delivery_p99));
  fields.push_back(csv_opt_u64(r.latency.delivery_max));

  fields.push_back(std::to_string(r.jitter.samples));
  fields.push_back(csv_opt_u64(r.jitter.wire_smoothed));

  fields.push_back(std::to_string(r.throughput.window_s));
  fields.push_back(fmt6(r.throughput.sent_payload_bytes_per_s));
  fields.push_back(fmt6(r.throughput.delivered_payload_bytes_per_s));
  fields.push_back(fmt6(r.throughput.sent_packets_per_s));
  fields.push_back(fmt6(r.throughput.delivered_packets_per_s));

  fields.push_back(bool_text(r.buffer.enabled));
  fields.push_back(csv_opt_u64(r.buffer.admitted));
  fields.push_back(csv_opt_u64(r.buffer.delivered));
  fields.push_back(csv_opt_u64(r.buffer.late_dropped));
  fields.push_back(csv_opt_u64(r.buffer.overflow_dropped));
  fields.push_back(csv_opt_u64(r.buffer.expired_missing));
  fields.push_back(csv_opt_u64(r.buffer.occupancy_peak_packets));
  fields.push_back(csv_opt_double(r.buffer.occupancy_mean_packets));
  fields.push_back(csv_opt_u64(r.buffer.occupancy_end_packets));

  fields.push_back(bool_text(r.latency.percentiles_valid));

  std::string row;
  for (std::size_t i = 0; i < fields.size(); ++i) {
    if (i != 0) {
      row.push_back(',');
    }
    row += fields[i];
  }
  return std::string(kCsvHeader) + "\n" + row + "\n";
}

// ------------------------------- Comparison ----------------------------------

ComparisonResult compare_reports(const Report& baseline, const Report& candidate) {
  ComparisonResult result;
  result.baseline = baseline;
  result.candidate = candidate;

  if (!report_is_complete_and_consistent(baseline)) {
    result.error = "baseline report is not complete and consistent";
    return result;
  }
  if (!report_is_complete_and_consistent(candidate)) {
    result.error = "candidate report is not complete and consistent";
    return result;
  }

  std::vector<std::string> mismatches;
  auto check_equal_u32 = [&](const char* name, std::uint32_t b, std::uint32_t c) {
    if (b != c) {
      mismatches.push_back(name);
    }
  };
  auto check_equal_u64 = [&](const char* name, std::uint64_t b, std::uint64_t c) {
    if (b != c) {
      mismatches.push_back(name);
    }
  };
  check_equal_u32("rate_pps", baseline.config.rate_pps, candidate.config.rate_pps);
  check_equal_u32("duration_s", baseline.config.duration_s, candidate.config.duration_s);
  check_equal_u32("payload_bytes", baseline.config.payload_bytes,
                  candidate.config.payload_bytes);
  check_equal_u64("seed", baseline.config.seed, candidate.config.seed);
  check_equal_u32("loss_bp", baseline.config.loss_bp, candidate.config.loss_bp);
  check_equal_u32("burst_loss_bp", baseline.config.burst_loss_bp,
                  candidate.config.burst_loss_bp);
  check_equal_u32("burst_length", baseline.config.burst_length,
                  candidate.config.burst_length);
  check_equal_u64("delay_ns", baseline.config.delay_ns, candidate.config.delay_ns);
  check_equal_u64("jitter_ns", baseline.config.jitter_ns, candidate.config.jitter_ns);
  check_equal_u32("reorder_bp", baseline.config.reorder_bp, candidate.config.reorder_bp);
  check_equal_u32("method.protocol_version", baseline.method.protocol_version,
                  candidate.method.protocol_version);
  check_equal_u32("method.model_version", baseline.method.model_version,
                  candidate.method.model_version);

  if (!mismatches.empty()) {
    std::string list;
    for (std::size_t i = 0; i < mismatches.size(); ++i) {
      if (i != 0) {
        list += ", ";
      }
      list += mismatches[i];
    }
    result.error = "incompatible scenarios (must match): " + list;
    return result;
  }

  result.compatible = true;
  result.deltas = compute_deltas(baseline, candidate);
  return result;
}

std::string render_comparison_table(const ComparisonResult& comparison) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  if (!comparison.compatible) {
    out << "JitterLab comparison: INCOMPATIBLE\n";
    out << "No comparison was produced.\n";
    out << "Error: " << comparison.error << "\n";
    return out.str();
  }

  const Report& b = comparison.baseline;
  const Report& c = comparison.candidate;
  out << "JitterLab comparison (delta = candidate - baseline)\n";
  out << "Baseline: status=" << b.status << " topology=" << b.threading.topology << " ("
      << b.threading.thread_count << " threads) playout_delay_ns="
      << b.config.playout_delay_ns
      << " buffer_capacity_packets=" << b.config.buffer_capacity_packets
      << " seed=" << b.config.seed << "\n";
  out << "Candidate: status=" << c.status << " topology=" << c.threading.topology << " ("
      << c.threading.thread_count << " threads) playout_delay_ns="
      << c.config.playout_delay_ns
      << " buffer_capacity_packets=" << c.config.buffer_capacity_packets
      << " seed=" << c.config.seed << "\n";
  out << "Note: delta = candidate - baseline; null when either side is null.\n";
  out << "Note: buffering trades ordering for added latency and possible drops; it is not a "
         "universal improvement.\n\n";

  out << std::left << std::setw(34) << "Metric" << std::right << std::setw(18)
      << "Baseline" << std::setw(18) << "Candidate" << std::setw(18) << "Delta" << "\n";
  out << std::string(88, '-') << "\n";
  for (const ComparisonDelta& delta : comparison.deltas) {
    std::optional<double> baseline_value;
    std::optional<double> candidate_value;
    const bool found_baseline = lookup_metric(b, delta.field, baseline_value);
    const bool found_candidate = lookup_metric(c, delta.field, candidate_value);
    const std::string baseline_text =
        found_baseline ? format_metric_value(delta.integer, baseline_value) : "?";
    const std::string candidate_text =
        found_candidate ? format_metric_value(delta.integer, candidate_value) : "?";
    out << std::left << std::setw(34) << delta.field << std::right << std::setw(18)
        << baseline_text << std::setw(18) << candidate_text << std::setw(18)
        << format_metric_value(delta.integer, delta.value) << "\n";
  }
  return out.str();
}

// ------------------------------- Atomic write --------------------------------

bool write_text_file_atomic(const std::string& path, const std::string& content,
                            std::string* error) {
  auto set_error = [&](const std::string& message) {
    if (error != nullptr) {
      *error = message;
    }
  };
  if (path.empty()) {
    set_error("cannot write file: path is empty");
    return false;
  }

  const std::size_t slash = path.find_last_of('/');
  std::string directory = ".";
  if (slash == 0) {
    directory = "/";
  } else if (slash != std::string::npos) {
    directory = path.substr(0, slash);
  }

  const std::string temp_template =
      directory + (directory.back() == '/' ? "" : "/") + ".jitterlab_tmp_" +
      std::to_string(static_cast<long long>(::getpid())) + "_" +
      std::to_string(g_atomic_write_counter.fetch_add(1)) + "_XXXXXX";
  std::vector<char> temp_buffer(temp_template.begin(), temp_template.end());
  temp_buffer.push_back('\0');

  const int fd = ::mkstemp(temp_buffer.data());
  if (fd < 0) {
    const int saved = errno;
    set_error("cannot create temporary file in " + directory + ": " +
              std::strerror(saved));
    return false;
  }
  const std::string temp_path(temp_buffer.data());

  // Preserve an existing target's permissions; otherwise apply the process umask to the
  // usual mkstemp 0600 mode so a new report file gets conventional permissions.
  struct stat target_stat {};
  const bool target_is_regular =
      ::stat(path.c_str(), &target_stat) == 0 && S_ISREG(target_stat.st_mode);
  mode_t desired_mode = 0;
  if (target_is_regular) {
    desired_mode = target_stat.st_mode & 0777;
  } else {
    const mode_t mask = ::umask(0);
    ::umask(mask);
    desired_mode = static_cast<mode_t>(0666 & ~mask);
  }
  if (::fchmod(fd, desired_mode) != 0) {
    const int saved = errno;
    ::close(fd);
    ::unlink(temp_path.c_str());
    set_error("cannot set permissions on temporary file: " +
              std::string(std::strerror(saved)));
    return false;
  }

  std::size_t written = 0;
  while (written < content.size()) {
    const ssize_t result =
        ::write(fd, content.data() + written, content.size() - written);
    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }
      const int saved = errno;
      ::close(fd);
      ::unlink(temp_path.c_str());
      set_error("cannot write temporary file: " + std::string(std::strerror(saved)));
      return false;
    }
    if (result == 0) {
      ::close(fd);
      ::unlink(temp_path.c_str());
      set_error("cannot write temporary file: short write");
      return false;
    }
    written += static_cast<std::size_t>(result);
  }

  if (::fsync(fd) != 0) {
    const int saved = errno;
    ::close(fd);
    ::unlink(temp_path.c_str());
    set_error("cannot fsync temporary file: " + std::string(std::strerror(saved)));
    return false;
  }
  if (::close(fd) != 0) {
    const int saved = errno;
    ::unlink(temp_path.c_str());
    set_error("cannot close temporary file: " + std::string(std::strerror(saved)));
    return false;
  }
  if (::rename(temp_path.c_str(), path.c_str()) != 0) {
    const int saved = errno;
    ::unlink(temp_path.c_str());
    set_error("cannot replace " + path + ": " + std::strerror(saved));
    return false;
  }
  return true;
}

}  // namespace jitterlab
