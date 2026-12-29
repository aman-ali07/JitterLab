#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace jitterlab {

inline constexpr std::uint32_t kReportSchemaVersion = 1;
inline constexpr std::uint32_t kProtocolVersionV1 = 1;
inline constexpr std::uint32_t kModelVersionV1 = 1;

struct ReportConfig {
  std::uint32_t rate_pps = 1000;
  std::uint32_t duration_s = 10;
  std::uint32_t payload_bytes = 256;
  std::uint64_t seed = 1;
  std::uint32_t loss_bp = 0;
  std::uint32_t burst_loss_bp = 0;
  std::uint32_t burst_length = 4;
  std::uint64_t delay_ns = 0;
  std::uint64_t jitter_ns = 0;
  std::uint32_t reorder_bp = 0;
  std::uint64_t playout_delay_ns = 0;
  std::uint32_t buffer_capacity_packets = 4096;
};

struct ReportMethod {
  std::string network_path = "ipv4_loopback";
  std::string impairment_placement = "sender_before_sendto";
  std::string clock = "clock_monotonic_same_host";
  std::string percentile_method = "nearest_rank";
  std::string jitter_estimator = "rfc3550_smoothed_transit_v1";
  std::uint32_t protocol_version = kProtocolVersionV1;
  std::uint32_t model_version = kModelVersionV1;
};

// Deterministic build/host metadata only; never timestamps or random IDs. Excluded from
// compare_reports compatibility matching.
struct ReportEnvironment {
  std::string os = "linux";
  std::string kernel = "unknown";
  std::string arch = "unknown";
  std::uint32_t logical_cpus = 1;
  std::string compiler = "unknown";
  std::string build_type = "unknown";
  std::string sanitizers = "none";
};

struct ReportThreading {
  std::string topology = "raw";  // "raw" or "buffered"
  std::uint32_t thread_count = 3;
};

struct ReportTraffic {
  std::uint64_t offered = 0;
  std::uint64_t planned_loss_drops = 0;
  std::uint64_t planned_burst_drops = 0;
  std::uint64_t planned_reorder_pairs = 0;
  std::uint64_t send_attempts = 0;
  std::uint64_t sent_ok = 0;
  std::uint64_t send_errors = 0;
  std::uint64_t scheduler_late_sends = 0;
  std::optional<double> scheduler_lateness_mean_ns;
  std::optional<std::uint64_t> scheduler_lateness_max_ns;
};

struct ReportReceiver {
  std::uint64_t datagrams_total = 0;
  std::uint64_t invalid_short = 0;
  std::uint64_t invalid_magic = 0;
  std::uint64_t invalid_version = 0;
  std::uint64_t invalid_flags = 0;
  std::uint64_t invalid_session = 0;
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
};

struct ReportDelivery {
  std::uint64_t delivered = 0;
  std::uint64_t lost = 0;
  std::uint64_t expired_missing = 0;
  std::uint64_t late_dropped = 0;
  std::uint64_t buffer_overflow_dropped = 0;
  std::uint64_t admission_drops = 0;
  std::optional<double> wire_loss_ratio;
  std::optional<double> wire_delivery_ratio;
  std::optional<double> offered_loss_ratio;
  std::optional<double> delivery_ratio;
};

struct ReportLatency {
  std::string unit = "ns";
  bool percentiles_valid = true;
  std::uint64_t wire_samples = 0;
  std::optional<double> wire_mean;
  std::optional<std::uint64_t> wire_p50;
  std::optional<std::uint64_t> wire_p95;
  std::optional<std::uint64_t> wire_p99;
  std::optional<std::uint64_t> wire_max;
  std::uint64_t delivery_samples = 0;
  std::optional<double> delivery_mean;
  std::optional<std::uint64_t> delivery_p50;
  std::optional<std::uint64_t> delivery_p95;
  std::optional<std::uint64_t> delivery_p99;
  std::optional<std::uint64_t> delivery_max;
};

struct ReportJitter {
  std::string unit = "ns";
  std::uint64_t samples = 0;
  std::optional<std::uint64_t> wire_smoothed;
};

struct ReportThroughput {
  std::uint32_t window_s = 0;
  double sent_payload_bytes_per_s = 0.0;
  double delivered_payload_bytes_per_s = 0.0;
  double sent_packets_per_s = 0.0;
  double delivered_packets_per_s = 0.0;
};

struct ReportBuffer {
  bool enabled = false;
  std::optional<std::uint64_t> capacity_packets;
  std::uint64_t playout_delay_ns = 0;
  std::optional<std::uint64_t> admitted;
  std::optional<std::uint64_t> delivered;
  std::optional<std::uint64_t> late_dropped;
  std::optional<std::uint64_t> overflow_dropped;
  std::optional<std::uint64_t> expired_missing;
  std::optional<std::uint64_t> occupancy_peak_packets;
  std::optional<double> occupancy_mean_packets;
  std::optional<std::uint64_t> occupancy_end_packets;
};

struct ReportCompleteness {
  bool all_offers_resolved = true;
  bool stats_queue_overflow = false;
  bool percentiles_valid = true;
  std::vector<std::string> checks;
};

struct Report {
  std::uint32_t schema_version = kReportSchemaVersion;
  std::string kind = "jitterlab.benchmark";
  std::string status = "completed";  // "completed", "incomplete", "aborted"
  ReportConfig config;
  ReportMethod method;
  ReportEnvironment environment;
  ReportThreading threading;
  ReportTraffic traffic;
  ReportReceiver receiver;
  ReportDelivery delivery;
  ReportLatency latency;
  ReportJitter jitter;
  ReportThroughput throughput;
  ReportBuffer buffer;
  ReportCompleteness completeness;
};

// ----- Canonical JSON -----

// Writes fixed key order (top-level includes the deterministic environment block, which carries
// no timestamps or random IDs and is excluded from comparison compatibility), fixed 6-decimal
// ratios/means/throughput, null for unavailable values, no wall-clock metadata. Never emits
// non-finite numbers (throws std::logic_error if present).
std::string serialize_report_json(const Report& report);

struct ReportParseResult {
  bool ok = false;
  Report report;
  std::string error;
};

// Strict schema parser. Rejects unknown/missing keys, wrong types, non-finite numbers, bad
// schema_version/kind/topology, and invalid status values. Does not reject reports merely because
// their status is incomplete or their accounting checks failed; callers validate those.
ReportParseResult parse_report_json(const std::string& json);

enum class ReportErrorKind {
  kNone,
  kIo,
  kSchema,
};

struct ReportLoadResult {
  bool ok = false;
  Report report;
  std::string error;
  ReportErrorKind error_kind = ReportErrorKind::kNone;
};

// Reads a file and parses canonical JSON. Unreadable file => kIo; invalid content => kSchema.
ReportLoadResult load_report_file(const std::string& path);

// ----- Validation -----

// Returns all failed accounting/integrity checks for the report's model values. Empty means valid.
// This is pure and does not depend on status or completeness.checks.
std::vector<std::string> validate_report(const Report& report);

// True only for status == "completed", completeness.checks empty, completeness flags all good,
// and validate_report empty.
bool report_is_complete_and_consistent(const Report& report);

// ----- Renderers -----

// Human-readable summary. Incomplete/aborted or failed-check reports are visibly marked as such
// and never rendered as normal complete results.
std::string render_report_table(const Report& report);

// One flat CSV row plus header per METRICS_AND_REPORTS.md §7. Null values become empty fields.
std::string render_report_csv(const Report& report);

// ----- Comparison -----

// Deltas are candidate - baseline. Count/percentile/jitter keys are marked integer=true; ratio,
// mean, throughput, and mean-occupancy keys are integer=false. null when either side is null.
struct ComparisonDelta {
  std::string field;
  bool integer = false;
  std::optional<double> value;
};

struct ComparisonResult {
  bool compatible = false;
  std::string error;
  Report baseline;
  Report candidate;
  std::vector<ComparisonDelta> deltas;
};

// Both reports must be complete/consistent and match on all scenario fields except
// playout_delay_ns, buffer_capacity_packets, threading.topology/thread_count.
ComparisonResult compare_reports(const Report& baseline, const Report& candidate);

std::string render_comparison_table(const ComparisonResult& comparison);
std::string serialize_comparison_json(const ComparisonResult& comparison);

// Atomic UTF-8 file write: temp file in the same directory, then rename. Returns false and fills
// error on failure; removes any temporary file it created.
bool write_text_file_atomic(const std::string& path, const std::string& content,
                            std::string* error = nullptr);

}  // namespace jitterlab
