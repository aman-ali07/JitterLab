#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <locale>
#include <optional>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "jitterlab/metrics.hpp"
#include "jitterlab/report.hpp"

namespace jitterlab {
namespace {

// ------------------------------ Fixture helpers ------------------------------

Report make_buffered_report() {
  Report r;
  r.status = "completed";

  r.config.rate_pps = 1000;
  r.config.duration_s = 10;
  r.config.payload_bytes = 256;
  r.config.seed = 42;
  r.config.loss_bp = 500;
  r.config.burst_loss_bp = 100;
  r.config.burst_length = 4;
  r.config.delay_ns = 5000000;
  r.config.jitter_ns = 1000000;
  r.config.reorder_bp = 50;
  r.config.playout_delay_ns = 40000000;
  r.config.buffer_capacity_packets = 4096;

  r.threading.topology = "buffered";
  r.threading.thread_count = 4;

  r.traffic.offered = 10000;
  r.traffic.planned_loss_drops = 30;
  r.traffic.planned_burst_drops = 30;
  r.traffic.planned_reorder_eligible_pairs = 40;
  r.traffic.planned_reorder_pairs = 25;
  r.traffic.send_attempts = 9940;
  r.traffic.sent_ok = 9940;
  r.traffic.send_errors = 0;
  r.traffic.scheduler_late_sends = 3;
  r.traffic.scheduler_lateness_mean_ns = 1234.5;
  r.traffic.scheduler_lateness_max_ns = 2000;

  r.receiver.datagrams_total = 9925;
  r.receiver.invalid_short = 1;
  r.receiver.invalid_magic = 2;
  r.receiver.invalid_version = 0;
  r.receiver.invalid_flags = 1;
  r.receiver.invalid_oversized = 0;
  r.receiver.invalid_payload_size = 2;
  r.receiver.foreign_session = 4;
  r.receiver.valid_datagrams = 9915;
  r.receiver.unique_arrivals = 9900;
  r.receiver.duplicates = 15;
  r.receiver.out_of_order = 25;
  r.receiver.stale_outside_window = 0;
  r.receiver.admission_drops = 6;
  r.receiver.clock_violations = 0;

  r.delivery.delivered = 9850;
  r.delivery.lost = 40;
  r.delivery.expired_missing = 40;
  r.delivery.late_dropped = 20;
  r.delivery.buffer_overflow_dropped = 24;
  r.delivery.admission_drops = 6;
  r.delivery.delivered_out_of_order = 10;
  r.delivery.ordered_delivery_ratio = 0.998985;   // (9850 - 10) / 9850
  r.delivery.wire_loss_ratio = 0.004024;          // 40 / 9940 rounded to 6 places
  r.delivery.wire_delivery_ratio = 0.995976;      // 9900 / 9940 rounded to 6 places
  r.delivery.offered_loss_ratio = 0.01;           // (10000 - 9900) / 10000
  r.delivery.delivery_ratio = 0.985;              // 9850 / 10000

  r.latency.unit = "ns";
  r.latency.percentiles_valid = true;
  r.latency.wire_samples = 9900;
  r.latency.wire_mean = 1500000.25;
  r.latency.wire_p50 = 1000000;
  r.latency.wire_p95 = 2500000;
  r.latency.wire_p99 = 4000000;
  r.latency.wire_max = 6000000;
  r.latency.delivery_samples = 9850;
  r.latency.delivery_mean = 40500000.5;
  r.latency.delivery_p50 = 40000000;
  r.latency.delivery_p95 = 41000000;
  r.latency.delivery_p99 = 42000000;
  r.latency.delivery_max = 45000000;

  r.jitter.unit = "ns";
  r.jitter.samples = 9899;  // unique_arrivals - 1
  r.jitter.wire_smoothed = 123456;

  r.throughput.window_s = 10;
  r.throughput.sent_payload_bytes_per_s = 254464.0;     // 9940 * 256 / 10
  r.throughput.delivered_payload_bytes_per_s = 252160.0;  // 9850 * 256 / 10
  r.throughput.sent_packets_per_s = 994.0;              // 9940 / 10
  r.throughput.delivered_packets_per_s = 985.0;         // 9850 / 10

  r.buffer.enabled = true;
  r.buffer.capacity_packets = 4096;
  r.buffer.playout_delay_ns = 40000000;
  r.buffer.admitted = 9894;  // unique_arrivals - admission_drops
  r.buffer.delivered = 9850;
  r.buffer.late_dropped = 20;
  r.buffer.overflow_dropped = 24;
  r.buffer.expired_missing = 40;
  r.buffer.occupancy_peak_packets = 120;
  r.buffer.occupancy_mean_packets = 37.5;
  r.buffer.occupancy_end_packets = 0;

  r.completeness.all_offers_resolved = true;
  r.completeness.stats_queue_overflow = false;
  r.completeness.checks.clear();
  return r;
}

Report make_raw_report() {
  Report r;
  r.status = "completed";

  r.config.rate_pps = 1000;
  r.config.duration_s = 10;
  r.config.payload_bytes = 256;
  r.config.seed = 42;
  r.config.loss_bp = 500;
  r.config.burst_loss_bp = 100;
  r.config.burst_length = 4;
  r.config.delay_ns = 5000000;
  r.config.jitter_ns = 1000000;
  r.config.reorder_bp = 50;
  r.config.playout_delay_ns = 0;
  r.config.buffer_capacity_packets = 4096;

  r.threading.topology = "raw";
  r.threading.thread_count = 3;

  r.traffic.offered = 10000;
  r.traffic.planned_loss_drops = 30;
  r.traffic.planned_burst_drops = 30;
  r.traffic.planned_reorder_eligible_pairs = 40;
  r.traffic.planned_reorder_pairs = 25;
  r.traffic.send_attempts = 9940;
  r.traffic.sent_ok = 9940;
  r.traffic.send_errors = 0;
  r.traffic.scheduler_late_sends = 3;
  r.traffic.scheduler_lateness_mean_ns = 1234.5;
  r.traffic.scheduler_lateness_max_ns = 2000;

  r.receiver.datagrams_total = 9925;
  r.receiver.invalid_short = 1;
  r.receiver.invalid_magic = 2;
  r.receiver.invalid_version = 0;
  r.receiver.invalid_flags = 1;
  r.receiver.invalid_oversized = 0;
  r.receiver.invalid_payload_size = 2;
  r.receiver.foreign_session = 4;
  r.receiver.valid_datagrams = 9915;
  r.receiver.unique_arrivals = 9900;
  r.receiver.duplicates = 15;
  r.receiver.out_of_order = 25;
  r.receiver.stale_outside_window = 0;
  r.receiver.admission_drops = 0;
  r.receiver.clock_violations = 0;

  r.delivery.delivered = 9900;
  r.delivery.lost = 40;
  r.delivery.expired_missing = 0;
  r.delivery.late_dropped = 0;
  r.delivery.buffer_overflow_dropped = 0;
  r.delivery.admission_drops = 0;
  r.delivery.delivered_out_of_order = 20;
  r.delivery.ordered_delivery_ratio = 0.997980;   // (9900 - 20) / 9900
  r.delivery.wire_loss_ratio = 0.004024;
  r.delivery.wire_delivery_ratio = 0.995976;
  r.delivery.offered_loss_ratio = 0.01;
  r.delivery.delivery_ratio = 0.99;  // 9900 / 10000

  r.latency.unit = "ns";
  r.latency.percentiles_valid = true;
  r.latency.wire_samples = 9900;
  r.latency.wire_mean = 1500000.25;
  r.latency.wire_p50 = 1000000;
  r.latency.wire_p95 = 2500000;
  r.latency.wire_p99 = 4000000;
  r.latency.wire_max = 6000000;
  r.latency.delivery_samples = 9900;
  r.latency.delivery_mean = 1500000.25;
  r.latency.delivery_p50 = 1000000;
  r.latency.delivery_p95 = 2500000;
  r.latency.delivery_p99 = 4000000;
  r.latency.delivery_max = 6000000;

  r.jitter.unit = "ns";
  r.jitter.samples = 9899;
  r.jitter.wire_smoothed = 123456;

  r.throughput.window_s = 10;
  r.throughput.sent_payload_bytes_per_s = 254464.0;
  r.throughput.delivered_payload_bytes_per_s = 253440.0;  // 9900 * 256 / 10
  r.throughput.sent_packets_per_s = 994.0;
  r.throughput.delivered_packets_per_s = 990.0;  // 9900 / 10

  r.buffer.enabled = false;
  r.buffer.capacity_packets = std::nullopt;
  r.buffer.playout_delay_ns = 0;
  r.buffer.admitted = std::nullopt;
  r.buffer.delivered = std::nullopt;
  r.buffer.late_dropped = std::nullopt;
  r.buffer.overflow_dropped = std::nullopt;
  r.buffer.expired_missing = std::nullopt;
  r.buffer.occupancy_peak_packets = std::nullopt;
  r.buffer.occupancy_mean_packets = std::nullopt;
  r.buffer.occupancy_end_packets = std::nullopt;

  r.completeness.all_offers_resolved = true;
  r.completeness.stats_queue_overflow = false;
  r.completeness.checks.clear();
  return r;
}

std::string join_failures(const std::vector<std::string>& failures) {
  std::string out;
  for (const std::string& failure : failures) {
    if (!out.empty()) {
      out += " | ";
    }
    out += failure;
  }
  return out;
}

bool has_failure(const std::vector<std::string>& failures, const std::string& needle) {
  for (const std::string& failure : failures) {
    if (failure.find(needle) != std::string::npos) {
      return true;
    }
  }
  return false;
}

std::string replace_first(std::string text, const std::string& from, const std::string& to) {
  const std::size_t pos = text.find(from);
  if (pos == std::string::npos) {
    ADD_FAILURE() << "fixture fragment not found: " << from;
    return text;
  }
  text.replace(pos, from.size(), to);
  return text;
}

class CommaPunct : public std::numpunct<char> {
 protected:
  char do_decimal_point() const override { return ','; }
  char do_thousands_sep() const override { return '.'; }
  std::string do_grouping() const override { return "\3"; }
};

class CommaLocaleGuard {
 public:
  CommaLocaleGuard() : previous_(std::locale()) {
    std::locale::global(std::locale(std::locale::classic(), new CommaPunct));
  }
  ~CommaLocaleGuard() { std::locale::global(previous_); }
  CommaLocaleGuard(const CommaLocaleGuard&) = delete;
  CommaLocaleGuard& operator=(const CommaLocaleGuard&) = delete;

 private:
  std::locale previous_;
};

const char* const kExpectedCsvHeader =
    "schema_version,status,topology,thread_count,protocol_version,model_version,"
    "rate_pps,duration_s,payload_bytes,seed,loss_bp,burst_loss_bp,burst_length,"
    "delay_ns,jitter_ns,reorder_bp,playout_delay_ns,buffer_capacity_packets,"
    "offered,planned_loss_drops,planned_burst_drops,planned_reorder_eligible_pairs,"
    "planned_reorder_pairs,send_attempts,"
    "sent_ok,send_errors,scheduler_late_sends,scheduler_lateness_mean_ns,"
    "scheduler_lateness_max_ns,"
    "datagrams_total,invalid_total,foreign_session,valid_datagrams,unique_arrivals,"
    "duplicates,out_of_order,stale_outside_window,admission_drops,clock_violations,"
    "delivered,lost,expired_missing,late_dropped,delivery_buffer_overflow_dropped,"
    "delivered_out_of_order,ordered_delivery_ratio,"
    "wire_loss_ratio,wire_delivery_ratio,offered_loss_ratio,delivery_ratio,"
    "wire_samples,wire_mean_ns,wire_p50_ns,wire_p95_ns,wire_p99_ns,wire_max_ns,"
    "delivery_samples,delivery_mean_ns,delivery_p50_ns,delivery_p95_ns,delivery_p99_ns,delivery_max_ns,"
    "jitter_samples,wire_jitter_ns,throughput_window_s,sent_payload_bytes_per_s,"
    "delivered_payload_bytes_per_s,sent_packets_per_s,delivered_packets_per_s,"
    "buffer_enabled,buffer_admitted,buffer_delivered,buffer_late_dropped,"
    "buffer_overflow_dropped,buffer_expired_missing,buffer_occupancy_peak_packets,"
    "buffer_occupancy_mean_packets,buffer_occupancy_end_packets,percentiles_valid";

std::vector<std::string> split_fields(const std::string& line) {
  std::vector<std::string> fields;
  std::string current;
  for (const char c : line) {
    if (c == ',') {
      fields.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  fields.push_back(current);
  return fields;
}

std::size_t column_index(const std::vector<std::string>& header, const std::string& name,
                         std::size_t occurrence = 0) {
  std::size_t seen = 0;
  for (std::size_t i = 0; i < header.size(); ++i) {
    if (header[i] == name) {
      if (seen == occurrence) {
        return i;
      }
      ++seen;
    }
  }
  return header.size();
}

std::string csv_value(const std::vector<std::string>& header,
                      const std::vector<std::string>& row, const std::string& name,
                      std::size_t occurrence = 0) {
  const std::size_t index = column_index(header, name, occurrence);
  if (index >= row.size()) {
    return "<missing column " + name + ">";
  }
  return row[index];
}

struct CsvTable {
  std::vector<std::string> header;
  std::vector<std::string> row;
};

CsvTable parse_csv(const std::string& csv) {
  CsvTable table;
  const std::size_t first_nl = csv.find('\n');
  if (first_nl == std::string::npos) {
    return table;
  }
  const std::size_t second_nl = csv.find('\n', first_nl + 1);
  const std::string header_line = csv.substr(0, first_nl);
  const std::string row_line =
      second_nl == std::string::npos
          ? csv.substr(first_nl + 1)
          : csv.substr(first_nl + 1, second_nl - first_nl - 1);
  table.header = split_fields(header_line);
  table.row = split_fields(row_line);
  return table;
}

const ComparisonDelta* find_delta(const ComparisonResult& result, const std::string& field) {
  for (const ComparisonDelta& delta : result.deltas) {
    if (delta.field == field) {
      return &delta;
    }
  }
  return nullptr;
}

std::string read_file(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  std::string content;
  char c = 0;
  while (file.get(c)) {
    content.push_back(c);
  }
  return content;
}

std::string unindent_embedded_report(const std::string& block) {
  std::string out;
  std::size_t pos = 0;
  bool first = true;
  while (pos < block.size()) {
    const std::size_t nl = block.find('\n', pos);
    std::string line = nl == std::string::npos ? block.substr(pos)
                                               : block.substr(pos, nl - pos);
    if (!first && line.size() >= 2 && line[0] == ' ' && line[1] == ' ') {
      line = line.substr(2);
    }
    out += line;
    if (nl == std::string::npos) {
      break;
    }
    out += '\n';
    first = false;
    pos = nl + 1;
  }
  return out;
}

}  // namespace

// ------------------------- Report.JsonRoundTripAndCanonical -------------------

TEST(Report, JsonRoundTripAndCanonical) {
  const Report buffered = make_buffered_report();
  const Report raw = make_raw_report();

  const std::string json = serialize_report_json(buffered);
  ReportParseResult parsed = parse_report_json(json);
  ASSERT_TRUE(parsed.ok) << parsed.error;
  EXPECT_EQ(serialize_report_json(parsed.report), json);
  EXPECT_EQ(parsed.report.config.seed, 42u);
  EXPECT_EQ(parsed.report.traffic.offered, 10000u);
  EXPECT_EQ(parsed.report.traffic.planned_reorder_eligible_pairs, 40u);
  EXPECT_EQ(parsed.report.traffic.planned_reorder_pairs, 25u);
  EXPECT_EQ(parsed.report.buffer.occupancy_peak_packets, 120u);
  EXPECT_EQ(parsed.report.delivery.delivered_out_of_order, 10u);
  EXPECT_EQ(parsed.report.delivery.delivery_ratio, 0.985);
  EXPECT_EQ(parsed.report.delivery.ordered_delivery_ratio, 0.998985);
  EXPECT_EQ(parsed.report.completeness.checks.size(), 0u);

  // Parsing accepts surrounding whitespace.
  const std::string padded = "\n\t  " + json + " \r\n";
  parsed = parse_report_json(padded);
  ASSERT_TRUE(parsed.ok) << parsed.error;

  // 64-bit unsigned values survive the round trip exactly.
  const std::string max_seed =
      replace_first(json, "\"seed\": 42", "\"seed\": 18446744073709551615");
  parsed = parse_report_json(max_seed);
  ASSERT_TRUE(parsed.ok) << parsed.error;
  EXPECT_EQ(parsed.report.config.seed, std::numeric_limits<std::uint64_t>::max());

  // Pretty-printed, deterministic 2-space layout.
  EXPECT_NE(json.find("{\n  \"schema_version\": 1,\n"), std::string::npos);
  EXPECT_NE(json.find("  \"config\": {\n    \"rate_pps\": 1000,\n"),
            std::string::npos);
  EXPECT_EQ(json.back(), '\n');

  // Fixed 6 decimals for ratios, means, throughput, and mean occupancy.
  EXPECT_EQ(json.find("\"environment\""), std::string::npos);
  EXPECT_EQ(json.find("\"invalid_session\""), std::string::npos);
  EXPECT_NE(json.find("\"planned_reorder_eligible_pairs\": 40"), std::string::npos);
  EXPECT_NE(json.find("\"planned_reorder_pairs\": 25"), std::string::npos);
  EXPECT_NE(json.find("\"delivered_out_of_order\": 10"), std::string::npos);
  EXPECT_NE(json.find("\"ordered_delivery_ratio\": 0.998985"), std::string::npos);
  EXPECT_NE(json.find("\"scheduler_lateness_mean_ns\": 1234.500000"), std::string::npos);
  EXPECT_NE(json.find("\"wire_loss_ratio\": 0.004024"), std::string::npos);
  EXPECT_NE(json.find("\"wire_delivery_ratio\": 0.995976"), std::string::npos);
  EXPECT_NE(json.find("\"offered_loss_ratio\": 0.010000"), std::string::npos);
  EXPECT_NE(json.find("\"delivery_ratio\": 0.985000"), std::string::npos);
  EXPECT_NE(json.find("\"wire_mean\": 1500000.250000"), std::string::npos);
  EXPECT_NE(json.find("\"delivery_mean\": 40500000.500000"), std::string::npos);
  EXPECT_NE(json.find("\"occupancy_mean_packets\": 37.500000"), std::string::npos);
  EXPECT_NE(json.find("\"sent_payload_bytes_per_s\": 254464.000000"), std::string::npos);
  EXPECT_NE(json.find("\"delivered_payload_bytes_per_s\": 252160.000000"),
            std::string::npos);
  EXPECT_NE(json.find("\"sent_packets_per_s\": 994.000000"), std::string::npos);
  EXPECT_NE(json.find("\"delivered_packets_per_s\": 985.000000"), std::string::npos);
  // Integer fields stay integers.
  EXPECT_NE(json.find("\"offered\": 10000,"), std::string::npos);
  EXPECT_EQ(json.find("\"offered\": 10000.000000"), std::string::npos);

  // Top-level key order (no environment block).
  const std::vector<std::string> top_order = {
      "\"schema_version\"", "\"kind\"",        "\"status\"",     "  \"config\": {",
      "  \"method\": {",    "  \"threading\": {", "  \"traffic\": {",
      "  \"receiver\": {",  "  \"delivery\": {",  "  \"latency\": {",  "  \"jitter\": {",
      "  \"throughput\": {", "  \"buffer\": {",    "  \"completeness\": {"};
  for (std::size_t i = 0; i + 1 < top_order.size(); ++i) {
    const std::size_t a = json.find(top_order[i]);
    const std::size_t b = json.find(top_order[i + 1]);
    ASSERT_NE(a, std::string::npos) << top_order[i];
    ASSERT_NE(b, std::string::npos) << top_order[i + 1];
    EXPECT_LT(a, b) << top_order[i] << " should precede " << top_order[i + 1];
  }

  // Nested key order for config, traffic, buffer, completeness, scoped to each object.
  auto section = [&](const std::string& start_anchor, const std::string& end_anchor) {
    const std::size_t start = json.find(start_anchor);
    const std::size_t end = json.find(end_anchor, start == std::string::npos ? 0 : start);
    if (start == std::string::npos || end == std::string::npos) {
      ADD_FAILURE() << "missing section anchors " << start_anchor << " / " << end_anchor;
      return std::string();
    }
    return json.substr(start, end - start);
  };
  auto expect_before = [&](const std::string& block, const std::vector<std::string>& anchors) {
    for (std::size_t i = 0; i + 1 < anchors.size(); ++i) {
      const std::size_t a = block.find(anchors[i]);
      const std::size_t b = block.find(anchors[i + 1]);
      ASSERT_NE(a, std::string::npos) << anchors[i];
      ASSERT_NE(b, std::string::npos) << anchors[i + 1];
      EXPECT_LT(a, b) << anchors[i] << " should precede " << anchors[i + 1];
    }
  };
  expect_before(section("  \"config\": {", "  \"method\": {"),
                {"    \"rate_pps\"", "    \"duration_s\"", "    \"payload_bytes\"",
                 "    \"seed\"", "    \"loss_bp\"", "    \"burst_loss_bp\"",
                 "    \"burst_length\"", "    \"delay_ns\"", "    \"jitter_ns\"",
                 "    \"reorder_bp\"", "    \"playout_delay_ns\"",
                 "    \"buffer_capacity_packets\""});
  expect_before(section("  \"traffic\": {", "  \"receiver\": {"),
                {"    \"offered\"", "    \"planned_loss_drops\"",
                 "    \"planned_burst_drops\"",
                 "    \"planned_reorder_eligible_pairs\"",
                 "    \"planned_reorder_pairs\"",
                 "    \"send_attempts\"", "    \"sent_ok\"", "    \"send_errors\"",
                 "    \"scheduler_late_sends\"", "    \"scheduler_lateness_mean_ns\"",
                 "    \"scheduler_lateness_max_ns\""});
  expect_before(section("  \"receiver\": {", "  \"delivery\": {"),
                {"    \"datagrams_total\"", "    \"invalid_short\"", "    \"invalid_magic\"",
                 "    \"invalid_version\"", "    \"invalid_flags\"",
                 "    \"invalid_oversized\"", "    \"invalid_payload_size\"",
                 "    \"foreign_session\"", "    \"valid_datagrams\"",
                 "    \"unique_arrivals\"", "    \"duplicates\"", "    \"out_of_order\"",
                 "    \"stale_outside_window\"", "    \"admission_drops\"",
                 "    \"clock_violations\""});
  expect_before(section("  \"delivery\": {", "  \"latency\": {"),
                {"    \"delivered\"", "    \"lost\"", "    \"expired_missing\"",
                 "    \"late_dropped\"", "    \"buffer_overflow_dropped\"",
                 "    \"admission_drops\"", "    \"delivered_out_of_order\"",
                 "    \"ordered_delivery_ratio\"", "    \"wire_loss_ratio\"",
                 "    \"wire_delivery_ratio\"", "    \"offered_loss_ratio\"",
                 "    \"delivery_ratio\""});
  expect_before(section("  \"buffer\": {", "  \"completeness\": {"),
                {"    \"enabled\"", "    \"capacity_packets\"", "    \"playout_delay_ns\"",
                 "    \"admitted\"", "    \"delivered\"", "    \"late_dropped\"",
                 "    \"overflow_dropped\"", "    \"expired_missing\"",
                 "    \"occupancy_peak_packets\"", "    \"occupancy_mean_packets\"",
                 "    \"occupancy_end_packets\""});
  expect_before(section("  \"completeness\": {", "\n}"),
                {"    \"all_offers_resolved\"", "    \"stats_queue_overflow\"",
                 "    \"checks\""});

  // Raw report round-trips and emits null for disabled buffer statistics.
  const std::string raw_json = serialize_report_json(raw);
  parsed = parse_report_json(raw_json);
  ASSERT_TRUE(parsed.ok) << parsed.error;
  EXPECT_EQ(serialize_report_json(parsed.report), raw_json);
  EXPECT_NE(raw_json.find("\"capacity_packets\": null"), std::string::npos);
  EXPECT_NE(raw_json.find("\"admitted\": null"), std::string::npos);
  EXPECT_NE(raw_json.find("\"occupancy_mean_packets\": null"), std::string::npos);
  EXPECT_NE(raw_json.find("\"enabled\": false"), std::string::npos);

  // Output must not depend on the active C++ locale.
  {
    CommaLocaleGuard guard;
    EXPECT_EQ(serialize_report_json(buffered), json);
    EXPECT_EQ(serialize_report_json(raw), raw_json);
  }
}

TEST(Report, JsonEscapingAndUnicode) {
  Report r = make_buffered_report();
  r.method.network_path = "ipv4 \"loop\"\\back/slash\nline\tctrl\x01 caf\xC3\xA9";
  r.completeness.checks = {"check with \"quote\" and \\ backslash\nnewline"};

  const std::string json = serialize_report_json(r);
  EXPECT_NE(json.find("ipv4 \\\"loop\\\"\\\\back/slash\\nline\\tctrl\\u0001"),
            std::string::npos);
  EXPECT_NE(json.find("caf\xC3\xA9"), std::string::npos);
  EXPECT_NE(json.find("check with \\\"quote\\\" and \\\\ backslash\\nnewline"),
            std::string::npos);

  ReportParseResult parsed = parse_report_json(json);
  ASSERT_TRUE(parsed.ok) << parsed.error;
  EXPECT_EQ(parsed.report.method.network_path, r.method.network_path);
  ASSERT_EQ(parsed.report.completeness.checks.size(), 1u);
  EXPECT_EQ(parsed.report.completeness.checks[0], r.completeness.checks[0]);

  // \uXXXX escapes (BMP and surrogate pair) decode to UTF-8.
  Report base = make_buffered_report();
  base.method.network_path = "A";
  const std::string base_json = serialize_report_json(base);
  const std::string escaped_json = replace_first(
      base_json, "\"network_path\": \"A\"",
      "\"network_path\": \"A\\u00e9\\u20ac\\ud83d\\ude00\\/\"");
  parsed = parse_report_json(escaped_json);
  ASSERT_TRUE(parsed.ok) << parsed.error;
  EXPECT_EQ(parsed.report.method.network_path,
            "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80/");
}

// ----------------------------- Report.RejectInvalidSchema --------------------

TEST(Report, RejectInvalidSchema) {
  const std::string base = serialize_report_json(make_buffered_report());
  ASSERT_TRUE(parse_report_json(base).ok) << "base fixture must parse";

  std::vector<std::pair<std::string, std::string>> cases;
  cases.emplace_back(
      "unknown schema_version",
      replace_first(base, "\"schema_version\": 1", "\"schema_version\": 2"));
  cases.emplace_back(
      "missing required field",
      replace_first(base, "    \"rate_pps\": 1000,\n", ""));
  cases.emplace_back(
      "extra top-level field",
      replace_first(base, "{\n  \"schema_version\"",
                    "{\n  \"extra\": 1,\n  \"schema_version\""));
  cases.emplace_back(
      "extra nested field",
      replace_first(base, "  \"config\": {\n    \"rate_pps\"",
                    "  \"config\": {\n    \"bogus\": 1,\n    \"rate_pps\""));
  cases.emplace_back(
      "missing nested field",
      replace_first(base, "    \"capacity_packets\": 4096,\n", ""));
  cases.emplace_back(
      "unexpected environment block",
      replace_first(base, "  \"threading\": {",
                    "  \"environment\": {\n    \"os\": \"linux\"\n  },\n"
                    "  \"threading\": {"));
  cases.emplace_back(
      "unexpected invalid_session field",
      replace_first(base, "    \"invalid_oversized\": 0,\n",
                    "    \"invalid_oversized\": 0,\n    \"invalid_session\": 2,\n"));
  cases.emplace_back(
      "missing planned_reorder_eligible_pairs",
      replace_first(base, "    \"planned_reorder_eligible_pairs\": 40,\n", ""));
  cases.emplace_back(
      "missing planned_reorder_pairs",
      replace_first(base, "    \"planned_reorder_pairs\": 25,\n", ""));
  cases.emplace_back(
      "missing delivered_out_of_order",
      replace_first(base, "    \"delivered_out_of_order\": 10,\n", ""));
  cases.emplace_back(
      "missing ordered_delivery_ratio",
      replace_first(base, "    \"ordered_delivery_ratio\": 0.998985,\n", ""));
  cases.emplace_back(
      "unexpected completeness percentiles_valid",
      replace_first(base, "    \"checks\": []\n",
                    "    \"percentiles_valid\": true,\n    \"checks\": []\n"));
  cases.emplace_back("wrong type for integer",
                     replace_first(base, "\"rate_pps\": 1000", "\"rate_pps\": \"1000\""));
  cases.emplace_back("wrong type for boolean",
                     replace_first(base, "\"enabled\": true", "\"enabled\": 1"));
  cases.emplace_back("fraction for integer",
                     replace_first(base, "\"offered\": 10000", "\"offered\": 10000.5"));
  cases.emplace_back("negative for unsigned",
                     replace_first(base, "\"offered\": 10000", "\"offered\": -1"));
  cases.emplace_back("u32 out of range",
                     replace_first(base, "\"rate_pps\": 1000", "\"rate_pps\": 4294967296"));
  cases.emplace_back("u64 out of range",
                     replace_first(base, "\"seed\": 42",
                                   "\"seed\": 18446744073709551616"));
  cases.emplace_back("non-finite overflow",
                     replace_first(base, "\"wire_mean\": 1500000.250000",
                                   "\"wire_mean\": 1e999"));
  cases.emplace_back("non-finite literal NaN",
                     replace_first(base, "\"wire_mean\": 1500000.250000",
                                   "\"wire_mean\": NaN"));
  cases.emplace_back(
      "duplicate top-level key",
      replace_first(base, "{\n  \"schema_version\": 1,\n",
                    "{\n  \"schema_version\": 1,\n  \"schema_version\": 1,\n"));
  cases.emplace_back(
      "duplicate nested key",
      replace_first(base, "    \"rate_pps\": 1000,\n",
                    "    \"rate_pps\": 1000,\n    \"rate_pps\": 1000,\n"));
  cases.emplace_back("trailing garbage", base + "extra\n");
  cases.emplace_back("truncated object", base.substr(0, base.size() - 2));
  cases.emplace_back("bad kind", replace_first(base, "\"kind\": \"jitterlab.benchmark\"",
                                               "\"kind\": \"jitterlab.other\""));
  cases.emplace_back("bad status", replace_first(base, "\"status\": \"completed\"",
                                                 "\"status\": \"ok\""));
  cases.emplace_back("bad topology", replace_first(base, "\"topology\": \"buffered\"",
                                                   "\"topology\": \"weird\""));
  cases.emplace_back("bad thread count",
                     replace_first(base, "\"thread_count\": 4", "\"thread_count\": 3"));
  cases.emplace_back("buffer enabled mismatch",
                     replace_first(base, "\"enabled\": true", "\"enabled\": false"));
  cases.emplace_back("throughput window mismatch",
                     replace_first(base, "\"window_s\": 10", "\"window_s\": 11"));
  cases.emplace_back("bad latency unit",
                     replace_first(base, "\"latency\": {\n    \"unit\": \"ns\"",
                                   "\"latency\": {\n    \"unit\": \"ms\""));
  cases.emplace_back("bad jitter unit",
                     replace_first(base, "\"jitter\": {\n    \"unit\": \"ns\"",
                                   "\"jitter\": {\n    \"unit\": \"ms\""));
  cases.emplace_back("invalid escape",
                     replace_first(base, "\"network_path\": \"ipv4_loopback\"",
                                   "\"network_path\": \"bad\\q\""));
  cases.emplace_back("unescaped control character",
                     replace_first(base, "\"network_path\": \"ipv4_loopback\"",
                                   "\"network_path\": \"bad\nline\""));
  cases.emplace_back("unpaired surrogate",
                     replace_first(base, "\"network_path\": \"ipv4_loopback\"",
                                   "\"network_path\": \"\\ud800\""));
  cases.emplace_back("leading zero number",
                     replace_first(base, "\"offered\": 10000", "\"offered\": 010000"));
  cases.emplace_back("trailing comma",
                     replace_first(base, "    \"checks\": []\n  }\n}",
                                   "    \"checks\": [],\n  }\n}"));
  cases.emplace_back("root array", "[]");
  cases.emplace_back("empty input", "");
  cases.emplace_back("missing end", "{\"schema_version\": 1");

  for (const auto& test_case : cases) {
    SCOPED_TRACE(test_case.first);
    ReportParseResult parsed = parse_report_json(test_case.second);
    EXPECT_FALSE(parsed.ok);
    EXPECT_FALSE(parsed.error.empty());
  }
}

TEST(Report, JsonRejectsNonFiniteSerialization) {
  Report r = make_buffered_report();
  r.throughput.sent_packets_per_s = std::numeric_limits<double>::quiet_NaN();
  EXPECT_THROW(serialize_report_json(r), std::logic_error);

  r = make_buffered_report();
  r.throughput.delivered_payload_bytes_per_s = std::numeric_limits<double>::infinity();
  EXPECT_THROW(serialize_report_json(r), std::logic_error);

  r = make_buffered_report();
  r.latency.wire_mean = std::numeric_limits<double>::infinity();
  EXPECT_THROW(serialize_report_json(r), std::logic_error);

  r = make_buffered_report();
  r.buffer.occupancy_mean_packets = -std::numeric_limits<double>::infinity();
  EXPECT_THROW(serialize_report_json(r), std::logic_error);

  r = make_buffered_report();
  r.delivery.delivery_ratio = std::numeric_limits<double>::quiet_NaN();
  EXPECT_THROW(serialize_report_json(r), std::logic_error);
}

// ------------------------------ Report.CsvMatchesJson ------------------------

TEST(Report, CsvMatchesJson) {
  const Report buffered = make_buffered_report();
  const std::string csv = render_report_csv(buffered);
  const CsvTable table = parse_csv(csv);

  // Schema v1 synthesis header has 79 columns with unique names.
  EXPECT_EQ(std::string(kExpectedCsvHeader), csv.substr(0, csv.find('\n')));
  EXPECT_EQ(table.header.size(), 79u);
  ASSERT_EQ(table.row.size(), 79u);
  EXPECT_EQ(table.header, split_fields(kExpectedCsvHeader));
  {
    std::vector<std::string> sorted = table.header;
    std::sort(sorted.begin(), sorted.end());
    EXPECT_EQ(std::unique(sorted.begin(), sorted.end()), sorted.end());
  }
  for (const char* absent : {"environment", "invalid_session", "overflow_dropped"}) {
    EXPECT_EQ(column_index(table.header, absent), table.header.size()) << absent;
  }
  EXPECT_EQ(csv.find('\n', csv.find('\n', 0) + 1), csv.size() - 1);

  auto value = [&](const std::string& name, std::size_t occurrence = 0) {
    return csv_value(table.header, table.row, name, occurrence);
  };

  const std::string json = serialize_report_json(buffered);
  ReportParseResult parsed = parse_report_json(json);
  ASSERT_TRUE(parsed.ok) << parsed.error;

  // Identity/configuration columns.
  EXPECT_EQ(value("schema_version"), "1");
  EXPECT_EQ(value("status"), "completed");
  EXPECT_EQ(value("topology"), "buffered");
  EXPECT_EQ(value("thread_count"), "4");
  EXPECT_EQ(value("protocol_version"), "1");
  EXPECT_EQ(value("model_version"), "1");
  EXPECT_EQ(value("rate_pps"), "1000");
  EXPECT_EQ(value("duration_s"), "10");
  EXPECT_EQ(value("payload_bytes"), "256");
  EXPECT_EQ(value("seed"), "42");
  EXPECT_EQ(value("loss_bp"), "500");
  EXPECT_EQ(value("burst_loss_bp"), "100");
  EXPECT_EQ(value("burst_length"), "4");
  EXPECT_EQ(value("delay_ns"), "5000000");
  EXPECT_EQ(value("jitter_ns"), "1000000");
  EXPECT_EQ(value("reorder_bp"), "50");
  EXPECT_EQ(value("playout_delay_ns"), "40000000");
  EXPECT_EQ(value("buffer_capacity_packets"), "4096");

  // Traffic, receiver, delivery.
  EXPECT_EQ(value("offered"), "10000");
  EXPECT_EQ(value("planned_loss_drops"), "30");
  EXPECT_EQ(value("planned_burst_drops"), "30");
  EXPECT_EQ(value("planned_reorder_eligible_pairs"), "40");
  EXPECT_EQ(value("planned_reorder_pairs"), "25");
  EXPECT_EQ(value("send_attempts"), "9940");
  EXPECT_EQ(value("sent_ok"), "9940");
  EXPECT_EQ(value("send_errors"), "0");
  EXPECT_EQ(value("scheduler_late_sends"), "3");
  EXPECT_EQ(value("scheduler_lateness_mean_ns"), "1234.500000");
  EXPECT_EQ(value("scheduler_lateness_max_ns"), "2000");
  EXPECT_EQ(value("datagrams_total"), "9925");
  EXPECT_EQ(value("invalid_total"), "6");
  EXPECT_EQ(value("foreign_session"), "4");
  EXPECT_EQ(value("valid_datagrams"), "9915");
  EXPECT_EQ(value("unique_arrivals"), "9900");
  EXPECT_EQ(value("duplicates"), "15");
  EXPECT_EQ(value("out_of_order"), "25");
  EXPECT_EQ(value("stale_outside_window"), "0");
  EXPECT_EQ(value("admission_drops"), "6");
  EXPECT_EQ(value("clock_violations"), "0");
  EXPECT_EQ(value("delivered"), "9850");
  EXPECT_EQ(value("lost"), "40");
  EXPECT_EQ(value("expired_missing"), "40");
  EXPECT_EQ(value("late_dropped"), "20");
  EXPECT_EQ(value("delivery_buffer_overflow_dropped"), "24");
  EXPECT_EQ(value("buffer_overflow_dropped"), "24");
  EXPECT_EQ(value("delivered_out_of_order"), "10");
  EXPECT_EQ(value("ordered_delivery_ratio"), "0.998985");
  EXPECT_EQ(value("wire_loss_ratio"), "0.004024");
  EXPECT_EQ(value("wire_delivery_ratio"), "0.995976");
  EXPECT_EQ(value("offered_loss_ratio"), "0.010000");
  EXPECT_EQ(value("delivery_ratio"), "0.985000");

  // Latency, jitter, throughput, buffer, completeness.
  EXPECT_EQ(value("wire_samples"), "9900");
  EXPECT_EQ(value("wire_mean_ns"), "1500000.250000");
  EXPECT_EQ(value("wire_p50_ns"), "1000000");
  EXPECT_EQ(value("wire_p95_ns"), "2500000");
  EXPECT_EQ(value("wire_p99_ns"), "4000000");
  EXPECT_EQ(value("wire_max_ns"), "6000000");
  EXPECT_EQ(value("delivery_samples"), "9850");
  EXPECT_EQ(value("delivery_mean_ns"), "40500000.500000");
  EXPECT_EQ(value("delivery_p50_ns"), "40000000");
  EXPECT_EQ(value("delivery_p95_ns"), "41000000");
  EXPECT_EQ(value("delivery_p99_ns"), "42000000");
  EXPECT_EQ(value("delivery_max_ns"), "45000000");
  EXPECT_EQ(value("jitter_samples"), "9899");
  EXPECT_EQ(value("wire_jitter_ns"), "123456");
  EXPECT_EQ(value("throughput_window_s"), "10");
  EXPECT_EQ(value("sent_payload_bytes_per_s"), "254464.000000");
  EXPECT_EQ(value("delivered_payload_bytes_per_s"), "252160.000000");
  EXPECT_EQ(value("sent_packets_per_s"), "994.000000");
  EXPECT_EQ(value("delivered_packets_per_s"), "985.000000");
  EXPECT_EQ(value("buffer_enabled"), "true");
  EXPECT_EQ(value("buffer_admitted"), "9894");
  EXPECT_EQ(value("buffer_delivered"), "9850");
  EXPECT_EQ(value("buffer_late_dropped"), "20");
  EXPECT_EQ(value("buffer_expired_missing"), "40");
  EXPECT_EQ(value("buffer_occupancy_peak_packets"), "120");
  EXPECT_EQ(value("buffer_occupancy_mean_packets"), "37.500000");
  EXPECT_EQ(value("buffer_occupancy_end_packets"), "0");
  EXPECT_EQ(value("percentiles_valid"), "true");

  // CSV values agree with the canonical JSON text for the same fields.
  EXPECT_NE(json.find("\"offered\": " + value("offered") + ","), std::string::npos);
  EXPECT_NE(json.find("\"wire_loss_ratio\": " + value("wire_loss_ratio") + ","),
            std::string::npos);
  EXPECT_NE(json.find("\"delivery_ratio\": " + value("delivery_ratio") + "\n"),
            std::string::npos);
  EXPECT_NE(json.find("\"wire_mean\": " + value("wire_mean_ns") + ","), std::string::npos);
  EXPECT_NE(json.find("\"occupancy_mean_packets\": " +
                      value("buffer_occupancy_mean_packets") + ","),
            std::string::npos);
  EXPECT_NE(json.find("\"sent_payload_bytes_per_s\": " +
                      value("sent_payload_bytes_per_s") + ","),
            std::string::npos);

  // Raw report: null buffer statistics serialize as empty fields, never 0 or "null".
  const Report raw = make_raw_report();
  const CsvTable raw_table = parse_csv(render_report_csv(raw));
  ASSERT_EQ(raw_table.row.size(), 79u);
  for (const char* null_column :
       {"buffer_admitted", "buffer_delivered", "buffer_late_dropped",
        "buffer_expired_missing", "buffer_occupancy_peak_packets",
        "buffer_occupancy_mean_packets", "buffer_occupancy_end_packets"}) {
    EXPECT_EQ(csv_value(raw_table.header, raw_table.row, null_column), "")
        << null_column;
  }
  // Buffer-block overflow is empty; delivery overflow is still 0.
  EXPECT_EQ(csv_value(raw_table.header, raw_table.row, "buffer_overflow_dropped"), "");
  EXPECT_EQ(csv_value(raw_table.header, raw_table.row,
                      "delivery_buffer_overflow_dropped"),
            "0");
  EXPECT_EQ(csv_value(raw_table.header, raw_table.row, "buffer_enabled"), "false");
  EXPECT_EQ(csv_value(raw_table.header, raw_table.row, "delivered_out_of_order"), "20");
  EXPECT_EQ(csv_value(raw_table.header, raw_table.row, "ordered_delivery_ratio"),
            "0.997980");

  // Optional nulls anywhere become empty fields.
  Report nulls = make_buffered_report();
  nulls.delivery.wire_loss_ratio = std::nullopt;
  nulls.latency.wire_mean = std::nullopt;
  nulls.traffic.scheduler_lateness_mean_ns = std::nullopt;
  const CsvTable nulls_table = parse_csv(render_report_csv(nulls));
  EXPECT_EQ(csv_value(nulls_table.header, nulls_table.row, "wire_loss_ratio"), "");
  EXPECT_EQ(csv_value(nulls_table.header, nulls_table.row, "wire_mean_ns"), "");
  EXPECT_EQ(csv_value(nulls_table.header, nulls_table.row, "scheduler_lateness_mean_ns"),
            "");

  // CSV strings are quoted according to ordinary CSV rules.
  Report weird = make_buffered_report();
  weird.status = "incomplete, \"quoted\"";
  const std::string weird_csv = render_report_csv(weird);
  EXPECT_NE(weird_csv.find("\n1,\"incomplete, \"\"quoted\"\"\",buffered,"),
            std::string::npos);
}

// --------------------------- Report.CompareCompatibility ---------------------

TEST(Report, CompareCompatibility) {
  const Report raw = make_raw_report();
  const Report buffered = make_buffered_report();
  ASSERT_TRUE(report_is_complete_and_consistent(raw)) << join_failures(validate_report(raw));
  ASSERT_TRUE(report_is_complete_and_consistent(buffered))
      << join_failures(validate_report(buffered));

  // Same scenario, raw baseline vs buffered candidate (the comparison factor).
  ComparisonResult same = compare_reports(raw, buffered);
  ASSERT_TRUE(same.compatible) << same.error;
  EXPECT_TRUE(same.error.empty());
  EXPECT_EQ(same.deltas.size(), 30u);

  const std::vector<std::string> integer_keys = {
      "offered", "sent_ok", "delivered", "lost", "expired_missing", "late_dropped",
      "buffer_overflow_dropped", "admission_drops", "delivered_out_of_order",
      "wire_p50_ns", "wire_p95_ns", "wire_p99_ns",
      "delivery_p50_ns", "delivery_p95_ns", "delivery_p99_ns", "wire_jitter_ns",
      "occupancy_peak_packets", "occupancy_end_packets"};
  const std::vector<std::string> double_keys = {
      "wire_loss_ratio", "wire_delivery_ratio", "offered_loss_ratio", "delivery_ratio",
      "ordered_delivery_ratio",
      "wire_mean_ns", "delivery_mean_ns", "sent_payload_bytes_per_s",
      "delivered_payload_bytes_per_s", "sent_packets_per_s", "delivered_packets_per_s",
      "occupancy_mean_packets"};
  EXPECT_EQ(integer_keys.size() + double_keys.size(), 30u);
  for (const std::string& key : integer_keys) {
    const ComparisonDelta* delta = find_delta(same, key);
    ASSERT_NE(delta, nullptr) << key;
    EXPECT_TRUE(delta->integer) << key;
  }
  for (const std::string& key : double_keys) {
    const ComparisonDelta* delta = find_delta(same, key);
    ASSERT_NE(delta, nullptr) << key;
    EXPECT_FALSE(delta->integer) << key;
  }

  auto expect_delta = [&](const std::string& field, const std::string& expected) {
    const ComparisonDelta* delta = find_delta(same, field);
    ASSERT_NE(delta, nullptr) << field;
    ASSERT_TRUE(delta->value.has_value()) << field;
    EXPECT_EQ(*delta->value, expected) << field;
  };
  auto expect_null_delta = [&](const std::string& field) {
    const ComparisonDelta* delta = find_delta(same, field);
    ASSERT_NE(delta, nullptr) << field;
    EXPECT_FALSE(delta->value.has_value()) << field;
  };
  expect_delta("offered", "0");
  expect_delta("sent_ok", "0");
  expect_delta("delivered", "-50");
  expect_delta("lost", "0");
  expect_delta("expired_missing", "40");
  expect_delta("late_dropped", "20");
  expect_delta("buffer_overflow_dropped", "24");
  expect_delta("admission_drops", "6");
  expect_delta("delivered_out_of_order", "-10");
  expect_delta("wire_p50_ns", "0");
  expect_delta("wire_p95_ns", "0");
  expect_delta("wire_p99_ns", "0");
  expect_delta("delivery_p50_ns", "39000000");
  expect_delta("delivery_p95_ns", "38500000");
  expect_delta("delivery_p99_ns", "38000000");
  expect_delta("wire_jitter_ns", "0");
  expect_null_delta("occupancy_peak_packets");
  expect_null_delta("occupancy_end_packets");
  expect_delta("wire_loss_ratio", "0.000000");
  expect_delta("wire_delivery_ratio", "0.000000");
  expect_delta("offered_loss_ratio", "0.000000");
  expect_delta("delivery_ratio", "-0.005000");
  expect_delta("ordered_delivery_ratio", "0.001005");
  expect_delta("wire_mean_ns", "0.000000");
  expect_delta("delivery_mean_ns", "39000000.250000");
  expect_delta("sent_payload_bytes_per_s", "0.000000");
  expect_delta("delivered_payload_bytes_per_s", "-1280.000000");
  expect_delta("sent_packets_per_s", "0.000000");
  expect_delta("delivered_packets_per_s", "-5.000000");
  expect_null_delta("occupancy_mean_packets");

  // Reversed comparison flips the signs and never emits negative zero.
  ComparisonResult reversed = compare_reports(buffered, raw);
  ASSERT_TRUE(reversed.compatible) << reversed.error;
  const ComparisonDelta* reversed_delivered = find_delta(reversed, "delivered");
  ASSERT_NE(reversed_delivered, nullptr);
  ASSERT_TRUE(reversed_delivered->value.has_value());
  EXPECT_EQ(*reversed_delivered->value, "50");
  const ComparisonDelta* reversed_ordered =
      find_delta(reversed, "ordered_delivery_ratio");
  ASSERT_NE(reversed_ordered, nullptr);
  ASSERT_TRUE(reversed_ordered->value.has_value());
  EXPECT_EQ(*reversed_ordered->value, "-0.001005");
  const ComparisonDelta* zero_ratio = find_delta(reversed, "wire_loss_ratio");
  ASSERT_NE(zero_ratio, nullptr);
  ASSERT_TRUE(zero_ratio->value.has_value());
  EXPECT_EQ(*zero_ratio->value, "0.000000");

  // Comparison JSON shape and key order.
  const std::string cj = serialize_comparison_json(same);
  EXPECT_NE(cj.find("\"schema_version\": 1,\n"), std::string::npos);
  EXPECT_NE(cj.find("\"kind\": \"jitterlab.comparison\","), std::string::npos);
  EXPECT_NE(cj.find("\"compatible\": true,"), std::string::npos);
  const std::size_t p_baseline = cj.find("  \"baseline\": {");
  const std::size_t p_candidate = cj.find("  \"candidate\": {");
  const std::size_t p_deltas = cj.find("  \"deltas\": {");
  ASSERT_NE(p_baseline, std::string::npos);
  ASSERT_NE(p_candidate, std::string::npos);
  ASSERT_NE(p_deltas, std::string::npos);
  EXPECT_LT(p_baseline, p_candidate);
  EXPECT_LT(p_candidate, p_deltas);
  EXPECT_NE(cj.find("  \"baseline\": {\n    \"schema_version\": 1,"), std::string::npos);
  EXPECT_NE(cj.find("  \"candidate\": {\n    \"schema_version\": 1,"), std::string::npos);

  const std::string deltas_block = cj.substr(p_deltas);
  EXPECT_NE(deltas_block.find("    \"offered\": 0,\n"), std::string::npos);
  EXPECT_NE(deltas_block.find("    \"sent_ok\": 0,\n"), std::string::npos);
  EXPECT_NE(deltas_block.find("    \"delivered\": -50,\n"), std::string::npos);
  EXPECT_NE(deltas_block.find("    \"expired_missing\": 40,\n"), std::string::npos);
  EXPECT_NE(deltas_block.find("    \"buffer_overflow_dropped\": 24,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"admission_drops\": 6,\n"), std::string::npos);
  EXPECT_NE(deltas_block.find("    \"delivered_out_of_order\": -10,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"delivery_p50_ns\": 39000000,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"occupancy_peak_packets\": null,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"occupancy_mean_packets\": null\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"wire_loss_ratio\": 0.000000,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"delivery_ratio\": -0.005000,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"ordered_delivery_ratio\": 0.001005,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"delivery_mean_ns\": 39000000.250000,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"delivered_payload_bytes_per_s\": -1280.000000,\n"),
            std::string::npos);
  EXPECT_NE(deltas_block.find("    \"delivered_packets_per_s\": -5.000000,\n"),
            std::string::npos);
  EXPECT_EQ(deltas_block.find("-0.000000"), std::string::npos);

  // Delta key order matches the specification (30 keys).
  const std::vector<std::string> delta_order = {
      "\"offered\"", "\"sent_ok\"", "\"delivered\"", "\"lost\"",
      "\"expired_missing\"", "\"late_dropped\"", "\"buffer_overflow_dropped\"",
      "\"admission_drops\"", "\"delivered_out_of_order\"",
      "\"wire_p50_ns\"", "\"wire_p95_ns\"", "\"wire_p99_ns\"", "\"delivery_p50_ns\"",
      "\"delivery_p95_ns\"", "\"delivery_p99_ns\"", "\"wire_jitter_ns\"",
      "\"occupancy_peak_packets\"", "\"occupancy_end_packets\"", "\"wire_loss_ratio\"",
      "\"wire_delivery_ratio\"", "\"offered_loss_ratio\"", "\"delivery_ratio\"",
      "\"ordered_delivery_ratio\"", "\"wire_mean_ns\"", "\"delivery_mean_ns\"",
      "\"sent_payload_bytes_per_s\"",
      "\"delivered_payload_bytes_per_s\"", "\"sent_packets_per_s\"",
      "\"delivered_packets_per_s\"", "\"occupancy_mean_packets\""};
  ASSERT_EQ(delta_order.size(), 30u);
  std::size_t cursor = 0;
  for (const std::string& key : delta_order) {
    const std::size_t pos = deltas_block.find(key);
    ASSERT_NE(pos, std::string::npos) << key;
    EXPECT_LT(cursor, pos + 1) << key;
    cursor = pos;
  }

  // Embedded baseline/candidate are complete canonical reports and parse back identically.
  const std::string baseline_marker = "  \"baseline\": ";
  const std::string candidate_marker = ",\n  \"candidate\": ";
  const std::string deltas_marker = ",\n  \"deltas\": ";
  const std::size_t b_start = cj.find(baseline_marker) + baseline_marker.size();
  const std::size_t c_start = cj.find(candidate_marker, b_start);
  const std::size_t d_start = cj.find(deltas_marker, c_start);
  const std::string embedded_baseline =
      unindent_embedded_report(cj.substr(b_start, c_start - b_start));
  const std::string embedded_candidate = unindent_embedded_report(
      cj.substr(c_start + candidate_marker.size(),
                d_start - (c_start + candidate_marker.size())));
  ReportParseResult parsed_baseline = parse_report_json(embedded_baseline);
  ASSERT_TRUE(parsed_baseline.ok) << parsed_baseline.error;
  EXPECT_EQ(serialize_report_json(parsed_baseline.report), serialize_report_json(raw));
  ReportParseResult parsed_candidate = parse_report_json(embedded_candidate);
  ASSERT_TRUE(parsed_candidate.ok) << parsed_candidate.error;
  EXPECT_EQ(serialize_report_json(parsed_candidate.report), serialize_report_json(buffered));

  // Changed scenario fields are incompatible.
  using Mutation = std::function<void(Report&)>;
  const std::vector<std::pair<std::string, std::pair<std::string, Mutation>>> mutations = {
      {"schema version",
       {"schema_version", [](Report& r) { r.schema_version = 2; }}},
      {"seed", {"seed", [](Report& r) { r.config.seed = 43; }}},
      {"rate", {"rate_pps", [](Report& r) { r.config.rate_pps = 2000; }}},
      {"payload",
       {"payload_bytes",
        [](Report& r) {
          r.config.payload_bytes = 512;
          r.throughput.sent_payload_bytes_per_s = 508928.0;     // 9940 * 512 / 10
          r.throughput.delivered_payload_bytes_per_s = 504320.0;  // 9850 * 512 / 10
        }}},
      {"loss", {"loss_bp", [](Report& r) { r.config.loss_bp = 600; }}},
      {"burst loss", {"burst_loss_bp", [](Report& r) { r.config.burst_loss_bp = 200; }}},
      {"burst length", {"burst_length", [](Report& r) { r.config.burst_length = 5; }}},
      {"delay", {"delay_ns", [](Report& r) { r.config.delay_ns = 6000000; }}},
      {"jitter", {"jitter_ns", [](Report& r) { r.config.jitter_ns = 2000000; }}},
      {"reorder", {"reorder_bp", [](Report& r) { r.config.reorder_bp = 60; }}},
      {"network path",
       {"method.network_path", [](Report& r) { r.method.network_path = "ipv4_other"; }}},
      {"impairment placement",
       {"method.impairment_placement",
        [](Report& r) { r.method.impairment_placement = "receiver_after_recvfrom"; }}},
      {"clock", {"method.clock", [](Report& r) { r.method.clock = "clock_realtime"; }}},
      {"percentile method",
       {"method.percentile_method",
        [](Report& r) { r.method.percentile_method = "linear"; }}},
      {"jitter estimator",
       {"method.jitter_estimator",
        [](Report& r) { r.method.jitter_estimator = "other_v1"; }}},
      {"protocol version",
       {"method.protocol_version", [](Report& r) { r.method.protocol_version = 2; }}},
      {"model version",
       {"method.model_version", [](Report& r) { r.method.model_version = 2; }}},
      {"planned loss drops",
       {"planned_loss_drops",
        [](Report& r) {
          r.traffic.planned_loss_drops += 1;
          r.traffic.planned_burst_drops -= 1;
        }}},
      {"planned burst drops",
       {"planned_burst_drops",
        [](Report& r) {
          r.traffic.planned_burst_drops += 1;
          r.traffic.planned_loss_drops -= 1;
        }}},
      {"planned reorder eligible pairs",
       {"planned_reorder_eligible_pairs",
        [](Report& r) { r.traffic.planned_reorder_eligible_pairs += 1; }}},
      {"planned reorder pairs",
       {"planned_reorder_pairs",
        [](Report& r) { r.traffic.planned_reorder_pairs += 1; }}},
  };
  for (const auto& entry : mutations) {
    SCOPED_TRACE(entry.first);
    Report candidate = buffered;
    entry.second.second(candidate);
    ASSERT_TRUE(report_is_complete_and_consistent(candidate))
        << join_failures(validate_report(candidate));
    ComparisonResult incompatible = compare_reports(raw, candidate);
    EXPECT_FALSE(incompatible.compatible);
    EXPECT_FALSE(incompatible.error.empty());
    EXPECT_NE(incompatible.error.find(entry.second.first), std::string::npos)
        << incompatible.error;
    EXPECT_TRUE(incompatible.deltas.empty());
    const std::string table = render_comparison_table(incompatible);
    EXPECT_NE(table.find("INCOMPATIBLE"), std::string::npos);
    EXPECT_NE(table.find(entry.second.first), std::string::npos);
  }

  // Allowed differences: playout delay, buffer capacity, topology/thread count.
  Report allowed = buffered;
  allowed.config.playout_delay_ns = 50000000;
  allowed.buffer.playout_delay_ns = 50000000;
  allowed.config.buffer_capacity_packets = 8192;
  allowed.buffer.capacity_packets = 8192;
  ASSERT_TRUE(report_is_complete_and_consistent(allowed))
      << join_failures(validate_report(allowed));
  ComparisonResult allowed_result = compare_reports(raw, allowed);
  EXPECT_TRUE(allowed_result.compatible) << allowed_result.error;
  EXPECT_TRUE(allowed_result.error.empty());
  EXPECT_EQ(allowed_result.deltas.size(), 30u);

  // Incomplete/inconsistent reports are incomparable.
  Report incomplete_baseline = raw;
  incomplete_baseline.status = "incomplete";
  ComparisonResult incomplete = compare_reports(incomplete_baseline, buffered);
  EXPECT_FALSE(incomplete.compatible);
  EXPECT_NE(incomplete.error.find("baseline"), std::string::npos);

  Report failed_candidate = buffered;
  failed_candidate.receiver.valid_datagrams += 1;
  ComparisonResult failed = compare_reports(raw, failed_candidate);
  EXPECT_FALSE(failed.compatible);
  EXPECT_NE(failed.error.find("candidate"), std::string::npos);

  Report check_candidate = buffered;
  check_candidate.completeness.checks.push_back("synthetic failed check");
  ComparisonResult checked = compare_reports(raw, check_candidate);
  EXPECT_FALSE(checked.compatible);
  EXPECT_NE(checked.error.find("candidate"), std::string::npos);

  Report overflow_candidate = buffered;
  overflow_candidate.completeness.stats_queue_overflow = true;
  ComparisonResult overflow = compare_reports(raw, overflow_candidate);
  EXPECT_FALSE(overflow.compatible);
  EXPECT_NE(overflow.error.find("candidate"), std::string::npos);

  Report failed_baseline = raw;
  failed_baseline.receiver.valid_datagrams += 1;
  ComparisonResult failed_base = compare_reports(failed_baseline, buffered);
  EXPECT_FALSE(failed_base.compatible);
  EXPECT_NE(failed_base.error.find("baseline"), std::string::npos);

  // Incompatible comparison JSON is not emitted at all.
  EXPECT_THROW(serialize_comparison_json(incomplete), std::logic_error);

  // Comparison table for a compatible result.
  const std::string table = render_comparison_table(same);
  EXPECT_NE(table.find("JitterLab comparison"), std::string::npos);
  EXPECT_NE(table.find("Baseline:"), std::string::npos);
  EXPECT_NE(table.find("Candidate:"), std::string::npos);
  EXPECT_NE(table.find("Metric"), std::string::npos);
  EXPECT_NE(table.find("Delta"), std::string::npos);
  const std::size_t delivered_row = table.find("delivered");
  ASSERT_NE(delivered_row, std::string::npos);
  EXPECT_NE(table.substr(delivered_row, table.find('\n', delivered_row) - delivered_row)
                .find("-50"),
            std::string::npos);
  const std::size_t occupancy_row = table.find("occupancy_peak_packets");
  ASSERT_NE(occupancy_row, std::string::npos);
  const std::string occupancy_line =
      table.substr(occupancy_row, table.find('\n', occupancy_row) - occupancy_row);
  EXPECT_NE(occupancy_line.find("120"), std::string::npos);
  EXPECT_NE(occupancy_line.find("null"), std::string::npos);
  const std::size_t delivery_p50_row = table.find("delivery_p50_ns");
  ASSERT_NE(delivery_p50_row, std::string::npos);
  const std::string p50_line =
      table.substr(delivery_p50_row, table.find('\n', delivery_p50_row) - delivery_p50_row);
  EXPECT_NE(p50_line.find("1000000"), std::string::npos);
  EXPECT_NE(p50_line.find("40000000"), std::string::npos);
  EXPECT_NE(p50_line.find("39000000"), std::string::npos);
  EXPECT_NE(table.find("ordered_delivery_ratio"), std::string::npos);
  EXPECT_NE(table.find("admission_drops"), std::string::npos);

  // Wide decimal values must keep a separator between numeric columns.
  Report wide = raw;
  wide.latency.wire_mean = 10226511.013781;
  ComparisonResult wide_result;
  wide_result.compatible = true;
  wide_result.baseline = wide;
  wide_result.candidate = wide;
  wide_result.deltas.push_back({"wire_mean_ns", false, "0.000000"});
  const std::string wide_table = render_comparison_table(wide_result);
  EXPECT_NE(wide_table.find("10226511.013781 10226511.013781"),
            std::string::npos);
}

// ------------------------ Report.IncompleteNotRenderedAsComplete -------------

TEST(Report, IncompleteNotRenderedAsComplete) {
  const Report raw = make_raw_report();
  const Report buffered = make_buffered_report();

  // A clean completed report renders as complete with provenance labels.
  const std::string clean_table = render_report_table(buffered);
  EXPECT_NE(clean_table.find("Status: completed"), std::string::npos);
  EXPECT_NE(clean_table.find("Result: COMPLETE"), std::string::npos);
  EXPECT_EQ(clean_table.find("NOT A VALID COMPLETE RESULT"), std::string::npos);
  EXPECT_NE(clean_table.find("sender-side simulated impairment"), std::string::npos);
  EXPECT_NE(clean_table.find("same-host monotonic latency"), std::string::npos);
  EXPECT_NE(clean_table.find("buffered: jitter buffer enabled"), std::string::npos);
  EXPECT_NE(clean_table.find("Topology: buffered (4 threads"), std::string::npos);
  EXPECT_NE(clean_table.find("planned_reorder_eligible_pairs=40"), std::string::npos);
  EXPECT_NE(clean_table.find("planned_reorder_pairs=25"), std::string::npos);
  EXPECT_EQ(clean_table.find("invalid_session"), std::string::npos);
  EXPECT_NE(clean_table.find("delivered=9850"), std::string::npos);
  EXPECT_NE(clean_table.find("delivered_out_of_order=10"), std::string::npos);
  EXPECT_NE(clean_table.find("wire_loss_ratio=0.40%"), std::string::npos);
  EXPECT_NE(clean_table.find("delivery_ratio=98.50%"), std::string::npos);
  EXPECT_NE(clean_table.find("ordered_delivery_ratio=99.90%"), std::string::npos);
  EXPECT_NE(clean_table.find("occupancy_mean_packets=37.500"), std::string::npos);
  EXPECT_EQ(clean_table.find("Completeness failures"), std::string::npos);

  const std::string raw_table = render_report_table(raw);
  EXPECT_NE(raw_table.find("Result: COMPLETE"), std::string::npos);
  EXPECT_NE(raw_table.find("raw: no jitter buffer"), std::string::npos);
  EXPECT_NE(raw_table.find("enabled=false"), std::string::npos);
  EXPECT_NE(raw_table.find("capacity_packets=n/a"), std::string::npos);
  EXPECT_NE(raw_table.find("occupancy_peak_packets=n/a"), std::string::npos);

  // Table is ASCII-only and <=79 columns on every line.
  auto check_table_shape = [](const std::string& table) {
    std::size_t line_start = 0;
    while (line_start < table.size()) {
      const std::size_t newline = table.find('\n', line_start);
      const std::size_t line_end =
          newline == std::string::npos ? table.size() : newline;
      const std::string line_of_table = table.substr(line_start, line_end - line_start);
      EXPECT_LE(line_of_table.size(), 79u) << line_of_table;
      for (const char ch : line_of_table) {
        const unsigned char c = static_cast<unsigned char>(ch);
        EXPECT_TRUE(c >= 0x20 && c <= 0x7e) << "non-ASCII char in: " << line_of_table;
      }
      if (newline == std::string::npos) {
        break;
      }
      line_start = newline + 1;
    }
  };
  check_table_shape(clean_table);
  check_table_shape(raw_table);

  // Incomplete report: visibly marked, failed checks rendered.
  Report incomplete = buffered;
  incomplete.status = "incomplete";
  incomplete.completeness.stats_queue_overflow = true;
  incomplete.completeness.checks = {"stats queue overflow"};
  EXPECT_FALSE(report_is_complete_and_consistent(incomplete));
  const std::string incomplete_table = render_report_table(incomplete);
  EXPECT_NE(incomplete_table.find("Status: incomplete"), std::string::npos);
  EXPECT_NE(incomplete_table.find("NOT A VALID COMPLETE RESULT"), std::string::npos);
  EXPECT_NE(incomplete_table.find("WARNING"), std::string::npos);
  EXPECT_EQ(incomplete_table.find("Result: COMPLETE"), std::string::npos);
  EXPECT_NE(incomplete_table.find("stats_queue_overflow is true"), std::string::npos);
  EXPECT_NE(incomplete_table.find("stats queue overflow"), std::string::npos);
  EXPECT_NE(incomplete_table.find("Completeness failures:\n  - "), std::string::npos);
  check_table_shape(incomplete_table);
  EXPECT_NE(render_report_csv(incomplete).find("1,incomplete,buffered,"), std::string::npos);

  // Aborted report.
  Report aborted = raw;
  aborted.status = "aborted";
  EXPECT_FALSE(report_is_complete_and_consistent(aborted));
  const std::string aborted_table = render_report_table(aborted);
  EXPECT_NE(aborted_table.find("Status: aborted"), std::string::npos);
  EXPECT_NE(aborted_table.find("NOT A VALID COMPLETE RESULT"), std::string::npos);
  EXPECT_EQ(aborted_table.find("Result: COMPLETE"), std::string::npos);
  check_table_shape(aborted_table);

  // Completed status but failed accounting check.
  Report failed = buffered;
  failed.receiver.valid_datagrams += 1;
  const std::vector<std::string> failed_checks = validate_report(failed);
  ASSERT_FALSE(failed_checks.empty());
  EXPECT_TRUE(has_failure(failed_checks, "valid_datagrams"));
  EXPECT_FALSE(report_is_complete_and_consistent(failed));
  const std::string failed_table = render_report_table(failed);
  EXPECT_NE(failed_table.find("Status: completed"), std::string::npos);
  EXPECT_NE(failed_table.find("NOT A VALID COMPLETE RESULT"), std::string::npos);
  EXPECT_EQ(failed_table.find("Result: COMPLETE"), std::string::npos);
  EXPECT_NE(failed_table.find("valid_datagrams != unique_arrivals"), std::string::npos);
  EXPECT_NE(failed_table.find("Completeness failures:\n  - "), std::string::npos);
  check_table_shape(failed_table);

  // Completed status but non-empty completeness.checks.
  Report checked = buffered;
  checked.completeness.checks = {"manual failed check"};
  EXPECT_FALSE(report_is_complete_and_consistent(checked));
  const std::string checked_table = render_report_table(checked);
  EXPECT_NE(checked_table.find("NOT A VALID COMPLETE RESULT"), std::string::npos);
  EXPECT_NE(checked_table.find("manual failed check"), std::string::npos);
  EXPECT_EQ(checked_table.find("Result: COMPLETE"), std::string::npos);

  // Each completeness flag independently blocks completion.
  Report flag_fail = buffered;
  flag_fail.completeness.all_offers_resolved = false;
  EXPECT_FALSE(report_is_complete_and_consistent(flag_fail));
  flag_fail = buffered;
  flag_fail.completeness.stats_queue_overflow = true;
  EXPECT_FALSE(report_is_complete_and_consistent(flag_fail));
  flag_fail = buffered;
  flag_fail.latency.percentiles_valid = false;
  flag_fail.latency.wire_mean = std::nullopt;
  flag_fail.latency.wire_p50 = std::nullopt;
  flag_fail.latency.wire_p95 = std::nullopt;
  flag_fail.latency.wire_p99 = std::nullopt;
  flag_fail.latency.wire_max = std::nullopt;
  flag_fail.latency.delivery_mean = std::nullopt;
  flag_fail.latency.delivery_p50 = std::nullopt;
  flag_fail.latency.delivery_p95 = std::nullopt;
  flag_fail.latency.delivery_p99 = std::nullopt;
  flag_fail.latency.delivery_max = std::nullopt;
  EXPECT_FALSE(report_is_complete_and_consistent(flag_fail));
  const std::string flag_table = render_report_table(flag_fail);
  EXPECT_NE(flag_table.find("NOT A VALID COMPLETE RESULT"), std::string::npos);
  EXPECT_NE(flag_table.find("latency.percentiles_valid is false"), std::string::npos);

  // Parser accepts structurally valid incomplete reports; validation decides.
  const std::string incomplete_json = serialize_report_json(incomplete);
  ReportParseResult parsed = parse_report_json(incomplete_json);
  ASSERT_TRUE(parsed.ok) << parsed.error;
  EXPECT_EQ(parsed.report.status, "incomplete");
  EXPECT_FALSE(report_is_complete_and_consistent(parsed.report));

  // Rendering never throws on an incomplete report with unavailable statistics.
  Report sparse = buffered;
  sparse.status = "incomplete";
  sparse.latency.percentiles_valid = false;
  sparse.latency.wire_samples = 0;
  sparse.latency.wire_mean = std::nullopt;
  sparse.latency.wire_p50 = std::nullopt;
  sparse.latency.wire_p95 = std::nullopt;
  sparse.latency.wire_p99 = std::nullopt;
  sparse.latency.wire_max = std::nullopt;
  sparse.latency.delivery_samples = 0;
  sparse.latency.delivery_mean = std::nullopt;
  sparse.latency.delivery_p50 = std::nullopt;
  sparse.latency.delivery_p95 = std::nullopt;
  sparse.latency.delivery_p99 = std::nullopt;
  sparse.latency.delivery_max = std::nullopt;
  sparse.jitter.samples = 0;
  sparse.jitter.wire_smoothed = std::nullopt;
  sparse.delivery.wire_loss_ratio = std::nullopt;
  sparse.delivery.wire_delivery_ratio = std::nullopt;
  sparse.delivery.offered_loss_ratio = std::nullopt;
  sparse.delivery.delivery_ratio = std::nullopt;
  sparse.delivery.ordered_delivery_ratio = std::nullopt;
  sparse.buffer.occupancy_mean_packets = std::nullopt;
  std::string sparse_table;
  std::string sparse_csv;
  EXPECT_NO_THROW(sparse_table = render_report_table(sparse));
  EXPECT_NO_THROW(sparse_csv = render_report_csv(sparse));
  EXPECT_NE(sparse_table.find("NOT A VALID COMPLETE RESULT"), std::string::npos);
  EXPECT_NE(sparse_table.find("wire: samples=0 mean=n/a p50=n/a"), std::string::npos);
  check_table_shape(sparse_table);
  const CsvTable sparse_table_csv = parse_csv(sparse_csv);
  EXPECT_EQ(sparse_table_csv.header.size(), 79u);
  EXPECT_EQ(sparse_table_csv.row.size(), 79u);
  EXPECT_EQ(csv_value(sparse_table_csv.header, sparse_table_csv.row, "percentiles_valid"),
            "false");
}

// -------------------------- Validation invariant tests -----------------------

TEST(Report, ValidationRejectsRawAndBufferInconsistencies) {
  const Report raw = make_raw_report();
  const Report buffered = make_buffered_report();
  const std::vector<std::string> raw_failures = validate_report(raw);
  ASSERT_TRUE(raw_failures.empty()) << join_failures(raw_failures);
  const std::vector<std::string> buffered_failures = validate_report(buffered);
  ASSERT_TRUE(buffered_failures.empty()) << join_failures(buffered_failures);
  EXPECT_TRUE(report_is_complete_and_consistent(raw));
  EXPECT_TRUE(report_is_complete_and_consistent(buffered));

  auto expect_failure = [&](const Report& report, const std::string& needle) {
    const std::vector<std::string> failures = validate_report(report);
    EXPECT_TRUE(has_failure(failures, needle)) << "missing \"" << needle
                                               << "\" in: " << join_failures(failures);
  };

  // Raw topology buffer block must be disabled and null.
  Report m = raw;
  m.buffer.admitted = 5;
  expect_failure(m, "buffer.admitted must be null");

  m = raw;
  m.buffer.capacity_packets = 4096;
  expect_failure(m, "buffer.capacity_packets must be null");

  m = raw;
  m.buffer.occupancy_peak_packets = 0;
  expect_failure(m, "buffer.occupancy_peak_packets must be null");

  m = raw;
  m.buffer.enabled = true;
  expect_failure(m, "buffer.enabled is true");

  m = raw;
  m.config.playout_delay_ns = 5;
  m.buffer.playout_delay_ns = 5;
  expect_failure(m, "config.playout_delay_ns != 0");

  m = raw;
  m.threading.thread_count = 4;
  expect_failure(m, "thread_count != 3");

  // Buffered topology block must be enabled and populated.
  m = buffered;
  m.buffer.enabled = false;
  expect_failure(m, "buffer.enabled is false");

  m = buffered;
  m.config.playout_delay_ns = 0;
  m.buffer.playout_delay_ns = 0;
  expect_failure(m, "config.playout_delay_ns must be > 0");

  m = buffered;
  m.threading.thread_count = 3;
  expect_failure(m, "thread_count != 4");

  m = buffered;
  m.buffer.capacity_packets = std::nullopt;
  expect_failure(m, "buffer.capacity_packets must not be null");

  m = buffered;
  m.buffer.capacity_packets = 5000;
  expect_failure(m, "capacity_packets != config.buffer_capacity_packets");

  m = buffered;
  m.buffer.occupancy_peak_packets = 5000;
  expect_failure(m, "occupancy_peak_packets > buffer.capacity_packets");

  m = buffered;
  m.buffer.delivered = 9849;
  expect_failure(m, "delivery.delivered != buffer.delivered");

  m = buffered;
  m.delivery.expired_missing = 41;
  expect_failure(m, "delivery.expired_missing != buffer.expired_missing");

  m = buffered;
  m.buffer.overflow_dropped = 25;
  expect_failure(m, "delivery.buffer_overflow_dropped != buffer.overflow_dropped");

  m = buffered;
  m.buffer.playout_delay_ns = 39000000;
  expect_failure(m, "buffer.playout_delay_ns != config.playout_delay_ns");

  m = buffered;
  m.delivery.admission_drops = 7;
  expect_failure(m, "receiver.admission_drops != delivery.admission_drops");

  // Clock violations: rejected for complete runs, allowed for incomplete/aborted.
  m = buffered;
  m.receiver.clock_violations = 1;
  expect_failure(m, "clock_violations");

  m = buffered;
  m.status = "incomplete";
  m.receiver.clock_violations = 1;
  const std::vector<std::string> incomplete_clock_failures = validate_report(m);
  EXPECT_FALSE(has_failure(incomplete_clock_failures, "clock_violations"))
      << join_failures(incomplete_clock_failures);
  EXPECT_FALSE(report_is_complete_and_consistent(m));

  // An incomplete report skips complete-only identities.
  m = raw;
  m.status = "incomplete";
  m.delivery.lost = 41;
  m.delivery.wire_loss_ratio = 0.004125;  // 41 / 9940 rounded to 6 places
  const std::vector<std::string> incomplete_raw_failures = validate_report(m);
  EXPECT_TRUE(incomplete_raw_failures.empty())
      << join_failures(incomplete_raw_failures);
  EXPECT_FALSE(report_is_complete_and_consistent(m));

  // Latency and jitter invariants.
  m = buffered;
  m.latency.wire_samples = 9899;
  expect_failure(m, "latency.wire_samples != receiver.unique_arrivals");

  m = buffered;
  m.latency.delivery_samples = 9849;
  expect_failure(m, "latency.delivery_samples != delivery.delivered");

  m = raw;
  m.latency.delivery_samples = 9899;
  expect_failure(m, "latency.wire_samples != latency.delivery_samples");

  m = buffered;
  m.latency.percentiles_valid = false;
  expect_failure(m, "invalid percentiles require null mean and percentile fields");

  m = buffered;
  m.latency.wire_mean = std::nullopt;
  expect_failure(m, "non-empty valid samples require mean and percentile fields");

  m = buffered;
  m.jitter.samples = 9898;
  expect_failure(m, "jitter.samples != unique_arrivals - 1");

  m = buffered;
  m.jitter.samples = 0;
  expect_failure(m, "jitter.wire_smoothed must be null when samples == 0");

  m = buffered;
  m.jitter.wire_smoothed = std::nullopt;
  expect_failure(m, "jitter.wire_smoothed must be present when samples > 0");

  m = buffered;
  m.latency.unit = "us";
  expect_failure(m, "latency.unit");
  m = buffered;
  m.jitter.unit = "us";
  expect_failure(m, "jitter.unit");

  // Throughput and ratio invariants.
  m = buffered;
  m.throughput.window_s = 11;
  expect_failure(m, "throughput.window_s != config.duration_s");

  m = buffered;
  m.delivery.wire_loss_ratio = std::nullopt;
  expect_failure(m, "delivery.wire_loss_ratio");

  m = buffered;
  m.delivery.wire_loss_ratio = 0.5;
  expect_failure(m, "delivery.wire_loss_ratio does not match");

  m = buffered;
  m.delivery.delivery_ratio = 0.5;
  expect_failure(m, "delivery.delivery_ratio does not match");

  m = buffered;
  m.throughput.sent_packets_per_s = std::numeric_limits<double>::quiet_NaN();
  expect_failure(m, "non-finite");

  m = buffered;
  m.latency.wire_mean = std::numeric_limits<double>::infinity();
  expect_failure(m, "non-finite mean");

  // Count identities: parser accepts structurally, validation rejects.
  m = buffered;
  m.receiver.valid_datagrams += 1;
  expect_failure(m, "valid_datagrams != unique_arrivals + duplicates + stale_outside_window");

  m = raw;
  m.delivery.delivered = 9899;
  expect_failure(m, "raw topology: delivered != unique_arrivals");

  m = buffered;
  m.receiver.unique_arrivals = 10001;  // > offered
  m.receiver.valid_datagrams = 10016;
  m.receiver.datagrams_total = 10026;
  expect_failure(m, "receiver.unique_arrivals > traffic.offered");

  m = buffered;
  m.receiver.clock_violations = 0;
  m.traffic.offered = 9999;
  expect_failure(m, "offered != planned_loss_drops");
}

// ------------------------- Schema/validation extensions ----------------------

TEST(Report, SchemaV1Strictness) {
  // never-seen-red
  Report r = make_buffered_report();
  const std::vector<std::string> failures = validate_report(r);
  ASSERT_TRUE(failures.empty()) << join_failures(failures);

  const std::string json = serialize_report_json(r);
  EXPECT_EQ(json.find("\"environment\""), std::string::npos);
  EXPECT_EQ(json.find("\"invalid_session\""), std::string::npos);
  EXPECT_EQ(json.find("\"completeness\": {\n    \"all_offers_resolved\"") ==
                std::string::npos,
            false);
  EXPECT_EQ(json.find("percentiles_valid"), json.rfind("percentiles_valid"));

  // Removed fields are unknown keys and rejected by the strict parser.
  const std::string with_environment = "{\"environment\": {}," + json.substr(1);
  ReportParseResult parsed = parse_report_json(with_environment);
  EXPECT_FALSE(parsed.ok);
  EXPECT_NE(parsed.error.find("environment"), std::string::npos) << parsed.error;

  // New reorder-plan and delivery-order invariants are recomputed by the validator.
  Report m = r;
  m.traffic.planned_reorder_eligible_pairs = 5001;  // > offered / 2
  EXPECT_TRUE(has_failure(validate_report(m),
                          "traffic.planned_reorder_eligible_pairs"));

  m = r;
  m.traffic.planned_reorder_eligible_pairs = 40;
  m.traffic.planned_reorder_pairs = 41;
  EXPECT_TRUE(has_failure(validate_report(m), "traffic.planned_reorder_pairs"));

  m = r;
  m.delivery.delivered_out_of_order = m.delivery.delivered + 1;
  EXPECT_TRUE(has_failure(validate_report(m), "delivery.delivered_out_of_order"));

  m = r;
  m.delivery.ordered_delivery_ratio = 0.5;
  EXPECT_TRUE(has_failure(validate_report(m), "delivery.ordered_delivery_ratio"));

  // Residual occupancy makes the mean unavailable.
  m = r;
  m.buffer.occupancy_end_packets = 1;
  EXPECT_TRUE(has_failure(validate_report(m), "buffer.occupancy_mean_packets"));
}

TEST(Report, ValidationNewInvariants) {
  const Report raw = make_raw_report();
  const Report buffered = make_buffered_report();
  ASSERT_TRUE(validate_report(raw).empty()) << join_failures(validate_report(raw));
  ASSERT_TRUE(validate_report(buffered).empty())
      << join_failures(validate_report(buffered));

  auto expect_failure = [&](const Report& report, const std::string& needle) {
    const std::vector<std::string> failures = validate_report(report);
    EXPECT_TRUE(has_failure(failures, needle)) << "missing \"" << needle
                                               << "\" in: " << join_failures(failures);
  };

  // Complete runs require stale_outside_window == 0; incomplete runs may retain stale data.
  Report m = buffered;
  m.receiver.stale_outside_window = 1;
  m.receiver.valid_datagrams += 1;
  m.receiver.datagrams_total += 1;
  expect_failure(m, "stale_outside_window");
  Report incomplete_stale = m;
  incomplete_stale.status = "incomplete";
  EXPECT_FALSE(
      has_failure(validate_report(incomplete_stale), "stale_outside_window"));

  // Config ranges mirror validate_benchmark_config.
  const std::vector<std::pair<std::string, std::function<void(Report&)>>> config_mutations = {
      {"rate too low", [](Report& r) { r.config.rate_pps = 0; }},
      {"rate too high", [](Report& r) { r.config.rate_pps = 100001; }},
      {"duration too low", [](Report& r) { r.config.duration_s = 0; }},
      {"duration too high", [](Report& r) { r.config.duration_s = 601; }},
      {"rate*duration too high",
       [](Report& r) {
         r.config.rate_pps = 100000;
         r.config.duration_s = 600;
       }},
      {"payload too high", [](Report& r) { r.config.payload_bytes = 999999; }},
      {"loss too high", [](Report& r) { r.config.loss_bp = 99999; }},
      {"burst loss too high", [](Report& r) { r.config.burst_loss_bp = 10001; }},
      {"reorder too high", [](Report& r) { r.config.reorder_bp = 10001; }},
      {"burst length too low", [](Report& r) { r.config.burst_length = 0; }},
      {"burst length too high", [](Report& r) { r.config.burst_length = 1001; }},
      {"delay too high", [](Report& r) { r.config.delay_ns = 60000000001ULL; }},
      {"jitter too high", [](Report& r) { r.config.jitter_ns = 60000000001ULL; }},
      {"playout too high",
       [](Report& r) {
         r.config.playout_delay_ns = 60000000001ULL;
         r.buffer.playout_delay_ns = 60000000001ULL;
       }},
      {"buffer capacity too low", [](Report& r) { r.config.buffer_capacity_packets = 0; }},
      {"buffer capacity too high",
       [](Report& r) { r.config.buffer_capacity_packets = 1048577; }},
  };
  const std::vector<std::string> config_needles = {
      "config: rate_pps",        "config: rate_pps",
      "config: duration_s",      "config: duration_s",
      "config: rate_pps * duration_s",
      "config: payload_bytes",   "config: loss_bp",
      "config: burst_loss_bp",   "config: reorder_bp",
      "config: burst_length",    "config: burst_length",
      "config: delay_ns",        "config: jitter_ns",
      "config: playout_delay_ns", "config: buffer_capacity_packets",
      "config: buffer_capacity_packets"};
  ASSERT_EQ(config_mutations.size(), config_needles.size());
  for (std::size_t i = 0; i < config_mutations.size(); ++i) {
    SCOPED_TRACE(config_mutations[i].first);
    Report mutated = buffered;
    config_mutations[i].second(mutated);
    expect_failure(mutated, config_needles[i]);
  }

  // Scheduler lateness rules.
  m = buffered;
  m.traffic.scheduler_lateness_mean_ns = -1.0;
  expect_failure(m, "scheduler_lateness_mean_ns must be >= 0");

  m = buffered;
  m.traffic.scheduler_lateness_mean_ns = 2000.5;
  expect_failure(m, "scheduler_lateness_mean_ns > traffic.scheduler_lateness_max_ns");

  m = buffered;
  m.traffic.scheduler_lateness_mean_ns = 2000.0000005;  // within 1e-6 tolerance
  EXPECT_FALSE(has_failure(validate_report(m), "scheduler_lateness_mean_ns"));

  m = buffered;
  m.traffic.scheduler_lateness_max_ns = std::nullopt;
  expect_failure(m, "scheduler_lateness_max_ns must be present");

  m = buffered;
  m.traffic.scheduler_lateness_mean_ns = std::nullopt;
  expect_failure(m, "scheduler_lateness_mean_ns must be present");

  m = buffered;
  m.traffic.send_attempts = 0;  // no sends: lateness must be null
  expect_failure(m, "send_attempts == 0 requires null scheduler_lateness fields");

  // scheduler_late_sends is a subset of send attempts.
  m = buffered;
  m.traffic.scheduler_late_sends = m.traffic.send_attempts + 1;
  expect_failure(m, "traffic.scheduler_late_sends > traffic.send_attempts");

  m = buffered;
  m.traffic.send_attempts = 0;
  m.traffic.scheduler_late_sends = 1;
  m.traffic.scheduler_lateness_mean_ns = std::nullopt;
  m.traffic.scheduler_lateness_max_ns = std::nullopt;
  expect_failure(m, "traffic.send_attempts == 0 requires traffic.scheduler_late_sends == 0");

  // Zero late sends with attempts requires zero lateness mean and max.
  m = buffered;
  m.traffic.scheduler_late_sends = 0;
  m.traffic.scheduler_lateness_mean_ns = 5.0;
  expect_failure(m, "traffic.scheduler_late_sends == 0 requires zero scheduler_lateness_mean_ns/max_ns");

  m = buffered;
  m.traffic.scheduler_late_sends = 0;
  m.traffic.scheduler_lateness_mean_ns = 0.0;
  m.traffic.scheduler_lateness_max_ns = 5;
  expect_failure(m, "traffic.scheduler_late_sends == 0 requires zero scheduler_lateness_mean_ns/max_ns");

  m = buffered;
  m.traffic.scheduler_late_sends = 0;
  m.traffic.scheduler_lateness_mean_ns = 0.0;
  m.traffic.scheduler_lateness_max_ns = 0;
  const std::vector<std::string> zero_lateness_failures = validate_report(m);
  EXPECT_TRUE(zero_lateness_failures.empty())
      << join_failures(zero_lateness_failures);

  // Raw fixture with zero late sends is likewise valid.
  m = raw;
  m.traffic.scheduler_late_sends = 0;
  m.traffic.scheduler_lateness_mean_ns = 0.0;
  m.traffic.scheduler_lateness_max_ns = 0;
  const std::vector<std::string> raw_zero_lateness_failures = validate_report(m);
  EXPECT_TRUE(raw_zero_lateness_failures.empty())
      << join_failures(raw_zero_lateness_failures);

  // Throughput recomputation.
  m = buffered;
  m.throughput.sent_packets_per_s = 995.0;
  expect_failure(m, "throughput.sent_packets_per_s");

  m = buffered;
  m.throughput.delivered_payload_bytes_per_s = 252160.5;
  expect_failure(m, "throughput.delivered_payload_bytes_per_s");

  m = buffered;
  m.throughput.sent_packets_per_s = 994.0000004;  // within 1e-6 absolute
  EXPECT_FALSE(has_failure(validate_report(m), "throughput.sent_packets_per_s"));

  // Raw topology requires wire and delivery latency summaries to match.
  m = raw;
  m.latency.delivery_mean = 1500000.5;
  expect_failure(m, "latency.wire_mean != latency.delivery_mean");

  m = raw;
  m.latency.delivery_p50 = 1000001;
  expect_failure(m, "latency.wire_p50 != latency.delivery_p50");

  m = raw;
  m.latency.delivery_max = 6000001;
  expect_failure(m, "latency.wire_max != latency.delivery_max");

  // Invalid percentiles require all fields null, including max.
  m = buffered;
  m.latency.percentiles_valid = false;
  m.latency.wire_mean = std::nullopt;
  m.latency.wire_p50 = std::nullopt;
  m.latency.wire_p95 = std::nullopt;
  m.latency.wire_p99 = std::nullopt;
  m.latency.delivery_mean = std::nullopt;
  m.latency.delivery_p50 = std::nullopt;
  m.latency.delivery_p95 = std::nullopt;
  m.latency.delivery_p99 = std::nullopt;
  m.latency.delivery_max = std::nullopt;
  expect_failure(m, "invalid percentiles require null mean and percentile fields");

  // Buffer admitted identity and receiver datagram accounting.
  m = buffered;
  m.buffer.admitted = 9893;  // != unique_arrivals - admission_drops
  expect_failure(m, "buffer.admitted");

  m = buffered;
  m.receiver.foreign_session += 1;  // datagrams_total no longer balances
  expect_failure(m, "datagrams_total");
}

TEST(Report, ParserLimitsUtf8AndDecimalGrammar) {
  // never-seen-red
  const std::string json = serialize_report_json(make_buffered_report());

  auto expect_parse_error = [](const std::string& input, const std::string& needle) {
    const ReportParseResult parsed = parse_report_json(input);
    EXPECT_FALSE(parsed.ok);
    EXPECT_NE(parsed.error.find(needle), std::string::npos) << parsed.error;
  };

  // Input size (1 MiB), BOM, and strict UTF-8.
  expect_parse_error(std::string(1024 * 1024 + 1, ' '), "1 MiB");
  expect_parse_error("\xEF\xBB\xBF" + json, "BOM");
  expect_parse_error(std::string("{\"a\":\"") + "\xE0\x80\x80" + "\"}", "overlong");
  expect_parse_error(std::string("{\"a\":\"") + "\xED\xA0\x80" + "\"}", "surrogate");
  expect_parse_error(std::string("{\"a\":\"") + "\xF4\x90\x80\x80" + "\"}", "out of range");
  expect_parse_error(std::string("{\"a\":\"") + "\xE2\x82", "truncated");
  expect_parse_error(std::string("{\"a\":\"") + "\xC2\x20" + "\"}", "continuation");

  // Duplicate keys are detected after escape decoding.
  expect_parse_error("{\"a\":1,\"\\u0061\":2}", "duplicate key");
  // Nesting, string, number, object-member, and array-element limits.
  expect_parse_error(std::string(70, '[') + std::string(70, ']'), "nesting");
  expect_parse_error(std::string("{\"") + std::string(4097, 'a') + "\":0}",
                     "4096");
  expect_parse_error(std::string("{\"a\":") + std::string(65, '1') + "}", "64 bytes");
  {
    std::string members = "{";
    for (int i = 0; i < 33; ++i) {
      if (i != 0) {
        members += ",";
      }
      members += "\"k" + std::to_string(i) + "\":0";
    }
    members += "}";
    expect_parse_error(members, "32");
  }
  {
    std::string elements = "[";
    for (int i = 0; i < 65; ++i) {
      if (i != 0) {
        elements += ",";
      }
      elements += "0";
    }
    elements += "]";
    expect_parse_error(elements, "64");
  }

  // Six-decimal fields accept exact multiples of 0.000001 written as any valid JSON
  // number; higher precision, negative values, and overflow are rejected.
  const std::string ratio_anchor = "\"delivery_ratio\": 0.985000";
  ASSERT_NE(json.find(ratio_anchor), std::string::npos);
  struct DecimalCase {
    const char* lexeme;
    double expected;
  };
  const DecimalCase accepted[] = {
      {"0", 0.0},       {"0.0", 0.0},      {"0.985", 0.985},
      {"0.9850", 0.985}, {"9.85e-1", 0.985}, {"98.5e-2", 0.985},
      {"985000e-6", 0.985}, {"9.5e-1", 0.95}, {"98.5000000e-2", 0.985},
  };
  for (const DecimalCase& test_case : accepted) {
    SCOPED_TRACE(test_case.lexeme);
    const std::string mutated =
        replace_first(json, ratio_anchor,
                      std::string("\"delivery_ratio\": ") + test_case.lexeme);
    ReportParseResult parsed = parse_report_json(mutated);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    ASSERT_TRUE(parsed.report.delivery.delivery_ratio.has_value());
    EXPECT_DOUBLE_EQ(*parsed.report.delivery.delivery_ratio, test_case.expected);
  }
  const char* const rejected[] = {
      "0.9850001", "-0.985", "1e999", "1.0000005", "0.0000001", "9.8500001e-1",
      "0.9850000000000000000000000000000000000000000000000000000000000000000000001"};
  for (const char* lexeme : rejected) {
    SCOPED_TRACE(lexeme);
    const std::string mutated =
        replace_first(json, ratio_anchor, std::string("\"delivery_ratio\": ") + lexeme);
    const ReportParseResult parsed = parse_report_json(mutated);
    EXPECT_FALSE(parsed.ok) << lexeme;
    EXPECT_FALSE(parsed.error.empty());
  }
  // Integer fields stay strict integer tokens (no fraction or exponent).
  expect_parse_error(replace_first(json, "\"offered\": 10000", "\"offered\": 1e4"),
                     "integer");
  expect_parse_error(replace_first(json, "\"offered\": 10000", "\"offered\": 10000.0"),
                     "integer");
}

TEST(Report, FormatFixed6Usage) {
  EXPECT_EQ(format_fixed_6(0.0), "0.000000");
  EXPECT_EQ(format_fixed_6(-0.0), "0.000000");
  EXPECT_EQ(format_fixed_6(37.5), "37.500000");
  EXPECT_EQ(format_fixed_6(254464.0), "254464.000000");
  // Half-away-from-zero ties.
  EXPECT_EQ(format_fixed_6(0.0000015), "0.000002");
  EXPECT_EQ(format_fixed_6(-0.0000015), "-0.000002");
  EXPECT_EQ(format_fixed_6(1.2345675), "1.234568");
  EXPECT_EQ(format_fixed_6(-1.2345675), "-1.234568");
  EXPECT_FALSE(format_fixed_6(std::numeric_limits<double>::quiet_NaN()).empty());

  Report r = make_buffered_report();
  r.latency.wire_mean = 1.2345675;
  const std::string json = serialize_report_json(r);
  EXPECT_NE(json.find("\"wire_mean\": 1.234568,"), std::string::npos);
  const CsvTable table = parse_csv(render_report_csv(r));
  EXPECT_EQ(csv_value(table.header, table.row, "wire_mean_ns"), "1.234568");
  // Human tables render latency as milliseconds with 3 decimals.
  r.latency.wire_mean = 1234567.5;
  const std::string rendered = render_report_table(r);
  EXPECT_NE(rendered.find("mean=1.235 "), std::string::npos);

  // -0.0 is normalized to 0.000000 in JSON/CSV/table output.
  r = make_buffered_report();
  r.latency.wire_mean = -0.0;
  const std::string zero_json = serialize_report_json(r);
  EXPECT_NE(zero_json.find("\"wire_mean\": 0.000000,"), std::string::npos);
  EXPECT_EQ(zero_json.find("-0.000000"), std::string::npos);
  const CsvTable zero_table = parse_csv(render_report_csv(r));
  EXPECT_EQ(csv_value(zero_table.header, zero_table.row, "wire_mean_ns"), "0.000000");
}

// ------------------------------- Atomic writes -------------------------------

TEST(Report, AtomicWriteSuccessAndFailure) {
  std::string tmpl = "/tmp/opencode/lane-d-atomic-XXXXXX";
  std::vector<char> buffer(tmpl.begin(), tmpl.end());
  buffer.push_back('\0');
  char* created = ::mkdtemp(buffer.data());
  ASSERT_NE(created, nullptr);
  const std::string dir(created);

  auto directory_entries = [&]() {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
      names.push_back(entry.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    return names;
  };

  // Success: content written, no temp file left behind.
  const std::string target = dir + "/report.json";
  const std::string content = "{\"schema_version\": 1}\nline2 caf\xC3\xA9\n";
  std::string error = "unchanged";
  EXPECT_TRUE(write_text_file_atomic(target, content, &error));
  EXPECT_EQ(error, "unchanged");
  EXPECT_EQ(read_file(target), content);
  EXPECT_EQ(directory_entries(), std::vector<std::string>{"report.json"});

  // Overwrite replaces content atomically.
  const std::string content2 = "second version\n";
  error.clear();
  EXPECT_TRUE(write_text_file_atomic(target, content2, &error));
  EXPECT_TRUE(error.empty());
  EXPECT_EQ(read_file(target), content2);
  EXPECT_EQ(directory_entries(), std::vector<std::string>{"report.json"});

  // Overwriting an existing file preserves its mode.
  ASSERT_EQ(::chmod(target.c_str(), 0640), 0);
  error.clear();
  EXPECT_TRUE(write_text_file_atomic(target, "third version\n", &error));
  struct stat target_stat {};
  ASSERT_EQ(::stat(target.c_str(), &target_stat), 0);
  EXPECT_EQ(static_cast<unsigned>(target_stat.st_mode & 0777u), 0640u);

  // Failure: missing parent directory, no file/dir created, no temp left.
  const std::string missing = dir + "/missing/out.json";
  error.clear();
  EXPECT_FALSE(write_text_file_atomic(missing, "data", &error));
  EXPECT_FALSE(error.empty());
  EXPECT_FALSE(std::filesystem::exists(dir + "/missing"));
  EXPECT_EQ(directory_entries(), std::vector<std::string>{"report.json"});

  // Failure during rename (target is an existing directory): temp file removed.
  ASSERT_TRUE(std::filesystem::create_directory(dir + "/targetdir"));
  error.clear();
  EXPECT_FALSE(write_text_file_atomic(dir + "/targetdir", "data", &error));
  EXPECT_FALSE(error.empty());
  EXPECT_EQ(directory_entries(), (std::vector<std::string>{"report.json", "targetdir"}));

  // Failure: empty path.
  error.clear();
  EXPECT_FALSE(write_text_file_atomic("", "data", &error));
  EXPECT_FALSE(error.empty());

  // Null error pointer is accepted.
  EXPECT_TRUE(write_text_file_atomic(dir + "/no_error_ptr.txt", "ok", nullptr));
  EXPECT_EQ(read_file(dir + "/no_error_ptr.txt"), "ok");

  std::filesystem::remove_all(dir);
}

// ------------------------------ Local file load ------------------------------

TEST(Report, LoadReportFileErrors) {
  std::string tmpl = "/tmp/opencode/lane-d-load-XXXXXX";
  std::vector<char> buffer(tmpl.begin(), tmpl.end());
  buffer.push_back('\0');
  char* created = ::mkdtemp(buffer.data());
  ASSERT_NE(created, nullptr);
  const std::string dir(created);

  const std::string good_path = dir + "/good.json";
  const Report good = make_raw_report();
  ASSERT_TRUE(write_text_file_atomic(good_path, serialize_report_json(good), nullptr));
  ReportLoadResult loaded = load_report_file(good_path);
  EXPECT_TRUE(loaded.ok);
  EXPECT_EQ(loaded.error_kind, ReportErrorKind::kNone);
  EXPECT_TRUE(loaded.error.empty());
  EXPECT_EQ(serialize_report_json(loaded.report), serialize_report_json(good));

  const std::string bad_path = dir + "/bad.json";
  ASSERT_TRUE(write_text_file_atomic(bad_path, "{\"schema_version\": 1}", nullptr));
  loaded = load_report_file(bad_path);
  EXPECT_FALSE(loaded.ok);
  EXPECT_EQ(loaded.error_kind, ReportErrorKind::kSchema);
  EXPECT_FALSE(loaded.error.empty());

  loaded = load_report_file(dir + "/does_not_exist.json");
  EXPECT_FALSE(loaded.ok);
  EXPECT_EQ(loaded.error_kind, ReportErrorKind::kIo);
  EXPECT_FALSE(loaded.error.empty());

  // Opening a directory fails at read time as an I/O error.
  loaded = load_report_file(dir);
  EXPECT_FALSE(loaded.ok);
  EXPECT_EQ(loaded.error_kind, ReportErrorKind::kIo);
  EXPECT_FALSE(loaded.error.empty());

  std::filesystem::remove_all(dir);
}

}  // namespace jitterlab
