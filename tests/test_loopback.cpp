#include "jitterlab/runtime.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "jitterlab/clock.hpp"
#include "jitterlab/protocol.hpp"
#include "jitterlab/report.hpp"
#include "jitterlab/transport.hpp"

namespace {

using namespace jitterlab;

ReportConfig BaseConfig() {
  ReportConfig config;
  config.rate_pps = 500;
  config.duration_s = 1;
  config.payload_bytes = 64;
  config.seed = 12345;
  config.burst_length = 4;
  config.buffer_capacity_packets = 4096;
  return config;
}

std::size_t CountProcessTasks() {
  std::error_code error;
  std::size_t count = 0;
  for (std::filesystem::directory_iterator it("/proc/self/task", error), end;
       !error && it != end; it.increment(error)) {
    ++count;
  }
  return count;
}

// Samples /proc/self/task at 1 ms while a benchmark runs. The sampler thread itself is
// included in the measured baseline so the peak delta is the benchmark worker count.
class TaskCountSampler {
 public:
  TaskCountSampler()
      : thread_([this]() {
          started_.store(true);
          while (!stop_.load(std::memory_order_relaxed)) {
            const std::size_t count = CountProcessTasks();
            std::size_t peak = peak_.load(std::memory_order_relaxed);
            while (count > peak &&
                   !peak_.compare_exchange_weak(peak, count, std::memory_order_relaxed)) {
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
        }) {
    while (!started_.load()) {
      std::this_thread::yield();
    }
  }

  ~TaskCountSampler() {
    stop_.store(true);
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  TaskCountSampler(const TaskCountSampler&) = delete;
  TaskCountSampler& operator=(const TaskCountSampler&) = delete;

  std::size_t peak() const { return peak_.load(); }
  void reset_peak() { peak_.store(CountProcessTasks()); }

 private:
  std::atomic<bool> stop_{false};
  std::atomic<bool> started_{false};
  std::atomic<std::size_t> peak_{0};
  std::thread thread_;
};

std::uint16_t PickEphemeralPort() {
  std::string error;
  std::unique_ptr<UdpSocket> probe = UdpSocket::bind_ipv4("127.0.0.1", 0, &error);
  if (probe == nullptr) {
    return 0;
  }
  return probe->local_port();
}

std::vector<std::uint8_t> MakePacket(std::uint64_t session, std::uint32_t sequence,
                                     std::uint64_t tx_time_ns, std::size_t payload_bytes) {
  PacketHeader header;
  header.magic = kProtocolMagic;
  header.version = kProtocolVersion;
  header.flags = 0;
  header.session_id = session;
  header.sequence = sequence;
  header.tx_time_ns = tx_time_ns;
  std::vector<std::uint8_t> payload(payload_bytes, 0x5A);
  return encode_packet(header, payload.data(), payload.size());
}

// Sender ledger identities and bounds (never exact wire delivery on real loopback).
void ExpectSenderLedger(const Report& report, const ReportConfig& config) {
  const ReportTraffic& traffic = report.traffic;
  EXPECT_EQ(traffic.offered,
            static_cast<std::uint64_t>(config.rate_pps) * config.duration_s);
  EXPECT_EQ(traffic.offered,
            traffic.planned_loss_drops + traffic.planned_burst_drops +
                traffic.send_attempts);
  EXPECT_EQ(traffic.send_attempts, traffic.sent_ok + traffic.send_errors);
  EXPECT_LE(traffic.send_attempts, traffic.offered);
  EXPECT_LE(traffic.sent_ok, traffic.send_attempts);
  EXPECT_LE(traffic.sent_ok, traffic.offered);
  // never-seen-red
  EXPECT_EQ(traffic.planned_reorder_eligible_pairs,
            (traffic.offered - traffic.planned_loss_drops - traffic.planned_burst_drops) / 2);
  EXPECT_LE(traffic.planned_reorder_pairs, traffic.planned_reorder_eligible_pairs);
}

// Receiver accounting identities; completion checks only apply to completed reports.
void ExpectReceiverLedger(const Report& report) {
  const ReportReceiver& rx = report.receiver;
  EXPECT_EQ(rx.datagrams_total,
            rx.invalid_short + rx.invalid_magic + rx.invalid_version + rx.invalid_flags +
                rx.invalid_oversized + rx.invalid_payload_size + rx.foreign_session +
                rx.valid_datagrams);
  EXPECT_EQ(rx.valid_datagrams,
            rx.unique_arrivals + rx.duplicates + rx.stale_outside_window);
  EXPECT_LE(rx.unique_arrivals, report.traffic.sent_ok);
  EXPECT_LE(rx.clock_violations, rx.unique_arrivals);
  if (report.status == "completed") {
    EXPECT_TRUE(report.completeness.checks.empty());
    EXPECT_TRUE(validate_report(report).empty());
    EXPECT_TRUE(report_is_complete_and_consistent(report));
    EXPECT_EQ(report.traffic.sent_ok, rx.unique_arrivals + report.delivery.lost);
    EXPECT_EQ(rx.stale_outside_window, 0u);
    EXPECT_EQ(rx.clock_violations, 0u);
  }
}

void ExpectRawLedger(const Report& report) {
  EXPECT_FALSE(report.buffer.enabled);
  EXPECT_FALSE(report.buffer.capacity_packets.has_value());
  EXPECT_FALSE(report.buffer.admitted.has_value());
  EXPECT_FALSE(report.buffer.delivered.has_value());
  EXPECT_FALSE(report.buffer.late_dropped.has_value());
  EXPECT_FALSE(report.buffer.overflow_dropped.has_value());
  EXPECT_FALSE(report.buffer.expired_missing.has_value());
  EXPECT_FALSE(report.buffer.occupancy_end_packets.has_value());
  EXPECT_EQ(report.delivery.delivered, report.receiver.unique_arrivals);
  EXPECT_EQ(report.delivery.lost,
            report.traffic.sent_ok >= report.receiver.unique_arrivals
                ? report.traffic.sent_ok - report.receiver.unique_arrivals
                : 0u);
  EXPECT_EQ(report.delivery.late_dropped, 0u);
  EXPECT_EQ(report.delivery.buffer_overflow_dropped, 0u);
  EXPECT_EQ(report.delivery.expired_missing, 0u);
  EXPECT_EQ(report.delivery.admission_drops, 0u);
  EXPECT_EQ(report.receiver.admission_drops, 0u);
  // Raw delivery order is unique arrival order.
  // never-seen-red
  EXPECT_EQ(report.delivery.delivered_out_of_order, report.receiver.out_of_order);
  EXPECT_LE(report.delivery.delivered_out_of_order, report.delivery.delivered);
  if (report.delivery.delivered == 0) {
    EXPECT_FALSE(report.delivery.ordered_delivery_ratio.has_value());
  } else {
    ASSERT_TRUE(report.delivery.ordered_delivery_ratio.has_value());
    EXPECT_NEAR(*report.delivery.ordered_delivery_ratio,
                static_cast<double>(report.delivery.delivered -
                                    report.delivery.delivered_out_of_order) /
                    static_cast<double>(report.delivery.delivered),
                5.1e-7);
  }
}

void ExpectBufferedLedger(const Report& report) {
  ASSERT_TRUE(report.buffer.enabled);
  ASSERT_TRUE(report.buffer.admitted.has_value());
  ASSERT_TRUE(report.buffer.delivered.has_value());
  ASSERT_TRUE(report.buffer.late_dropped.has_value());
  ASSERT_TRUE(report.buffer.overflow_dropped.has_value());
  ASSERT_TRUE(report.buffer.expired_missing.has_value());
  ASSERT_TRUE(report.buffer.occupancy_end_packets.has_value());
  EXPECT_EQ(report.receiver.admission_drops, report.delivery.admission_drops);
  EXPECT_EQ(report.delivery.delivered, *report.buffer.delivered);
  EXPECT_EQ(report.delivery.late_dropped, *report.buffer.late_dropped);
  EXPECT_EQ(report.delivery.buffer_overflow_dropped, *report.buffer.overflow_dropped);
  EXPECT_EQ(report.delivery.expired_missing, *report.buffer.expired_missing);

  // Buffered deliveries leave the buffer in increasing sequence order.
  // never-seen-red
  EXPECT_EQ(report.delivery.delivered_out_of_order, 0u);
  EXPECT_LE(report.delivery.delivered_out_of_order, report.delivery.delivered);
  if (report.delivery.delivered == 0) {
    EXPECT_FALSE(report.delivery.ordered_delivery_ratio.has_value());
  } else {
    ASSERT_TRUE(report.delivery.ordered_delivery_ratio.has_value());
    EXPECT_DOUBLE_EQ(*report.delivery.ordered_delivery_ratio, 1.0);
  }

  const std::uint64_t residual =
      report.status == "completed" ? 0u : *report.buffer.occupancy_end_packets;
  EXPECT_GE(report.receiver.unique_arrivals, report.receiver.admission_drops);
  EXPECT_EQ(*report.buffer.admitted,
            report.receiver.unique_arrivals - report.receiver.admission_drops);
  EXPECT_EQ(*report.buffer.admitted, report.delivery.delivered + report.delivery.late_dropped +
                                         report.delivery.buffer_overflow_dropped + residual);
  EXPECT_EQ(report.receiver.unique_arrivals,
            report.receiver.admission_drops + report.delivery.delivered +
                report.delivery.late_dropped + report.delivery.buffer_overflow_dropped +
                residual);
  if (report.status == "completed") {
    EXPECT_EQ(*report.buffer.occupancy_end_packets, 0u);
  }
}

// Wire latency/jitter telemetry only observes non-clock-violating unique arrivals.
void ExpectWireTelemetry(const Report& report) {
  ASSERT_GE(report.receiver.unique_arrivals, report.receiver.clock_violations);
  const std::uint64_t expected_wire =
      report.receiver.unique_arrivals - report.receiver.clock_violations;
  EXPECT_EQ(report.latency.wire_samples, expected_wire);
  EXPECT_LE(report.latency.delivery_samples, report.delivery.delivered);
  EXPECT_EQ(report.jitter.samples, expected_wire > 0 ? expected_wire - 1 : 0u);
}

std::uint32_t ParseLongRunDuration() {
  const char* raw = std::getenv("JITTERLAB_LONG_RUN_DURATION");
  if (raw == nullptr || *raw == '\0') {
    return 10;
  }
  errno = 0;
  char* end = nullptr;
  const unsigned long value = std::strtoul(raw, &end, 10);
  if (errno != 0 || end == raw || *end != '\0' || value < 1 || value > 600) {
    return 0;
  }
  return static_cast<std::uint32_t>(value);
}

// Generous fixed ceiling: the long soak must stay O(1) in memory regardless of duration, so
// 128 MiB leaves ample allocator/sample headroom while still catching an unbounded leak over
// the default 10 s run (and longer runs).
constexpr std::uint64_t kLongRunMaxRssGrowthBytes = 128ULL * 1024ULL * 1024ULL;

// Reads this process's resident set size from /proc/self/status. Returns nullopt when the
// pseudo-file is unavailable or the VmRSS line cannot be parsed safely.
std::optional<std::uint64_t> ReadVmRssBytes() {
  std::ifstream status("/proc/self/status");
  if (!status.is_open()) {
    return std::nullopt;
  }
  std::string line;
  while (std::getline(status, line)) {
    constexpr const char* kPrefix = "VmRSS:";
    if (line.compare(0, 6, kPrefix) != 0) {
      continue;
    }
    std::istringstream fields(line.substr(6));
    unsigned long long value_kb = 0;
    std::string unit;
    if (!(fields >> value_kb >> unit) || unit != "kB") {
      return std::nullopt;
    }
    if (value_kb > std::numeric_limits<std::uint64_t>::max() / 1024ULL) {
      return std::nullopt;
    }
    return static_cast<std::uint64_t>(value_kb) * 1024ULL;
  }
  return std::nullopt;
}

}  // namespace

TEST(Loopback, SenderReceiverSmoke) {
  const ReportConfig config = BaseConfig();
  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;

  EXPECT_EQ(report.threading.topology, "raw");
  EXPECT_EQ(report.threading.thread_count, 3u);
  ExpectSenderLedger(report, config);
  ExpectReceiverLedger(report);
  ExpectRawLedger(report);
  ExpectWireTelemetry(report);

  EXPECT_EQ(report.traffic.planned_loss_drops, 0u);
  EXPECT_EQ(report.traffic.planned_burst_drops, 0u);
  EXPECT_EQ(report.traffic.planned_reorder_pairs, 0u);
  EXPECT_EQ(report.traffic.send_attempts, report.traffic.offered);
  EXPECT_EQ(report.status, "completed");
  EXPECT_EQ(report.throughput.window_s, config.duration_s);
  if (report.traffic.sent_ok > 0) {
    EXPECT_TRUE(report.delivery.wire_delivery_ratio.has_value());
    EXPECT_TRUE(report.delivery.wire_loss_ratio.has_value());
  }
}

TEST(Loopback, DelayedSenderDrains) {
  ReportConfig config = BaseConfig();
  config.rate_pps = 200;
  config.duration_s = 1;
  config.delay_ns = 20ULL * 1000000ULL;
  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;

  EXPECT_EQ(report.threading.topology, "raw");
  EXPECT_EQ(report.threading.thread_count, 3u);
  ExpectSenderLedger(report, config);
  ExpectReceiverLedger(report);
  ExpectRawLedger(report);
  ExpectWireTelemetry(report);
  EXPECT_EQ(report.status, "completed");
  if (report.latency.wire_samples > 0) {
    ASSERT_TRUE(report.latency.wire_p50.has_value());
    // t_tx is captured at offer time (slightly after the nominal slot), so the measured transit
    // is the configured delay minus small scheduler lateness; assert the hold is clearly present.
    EXPECT_GE(*report.latency.wire_p50, config.delay_ns / 2);
  }
}

TEST(Loopback, MalformedPacketsSeparated) {
  const std::uint16_t port = PickEphemeralPort();
  ASSERT_NE(port, 0);

  std::atomic<bool> cancel{false};
  ReceiverConfig config;
  config.bind_host = "127.0.0.1";
  config.port = port;
  config.duration_s = std::nullopt;
  config.playout_delay_ns = 0;
  config.rate_pps = 0;
  config.session_id = 0x1111222233334444ULL;

  ReceiverRun receiver_run;
  std::thread receiver_thread([&]() { receiver_run = run_receiver(config, &cancel); });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  std::string socket_error;
  std::unique_ptr<UdpSocket> sender =
      UdpSocket::sender_ipv4("127.0.0.1", port, &socket_error);
  ASSERT_NE(sender, nullptr) << socket_error;
  SystemClock clock;

  auto send_bytes = [&](const std::vector<std::uint8_t>& bytes) {
    std::string send_error;
    ASSERT_TRUE(sender->send(bytes.data(), bytes.size(), &send_error)) << send_error;
  };

  // Short datagram.
  send_bytes(std::vector<std::uint8_t>(10, 0));

  // Bad magic.
  {
    std::vector<std::uint8_t> packet =
        MakePacket(0x1111222233334444ULL, 0, clock.now_ns(), 8);
    packet[0] = 0;
    packet[1] = 0;
    send_bytes(packet);
  }
  // Bad version.
  {
    std::vector<std::uint8_t> packet =
        MakePacket(0x1111222233334444ULL, 0, clock.now_ns(), 8);
    packet[2] = 99;
    send_bytes(packet);
  }
  // Bad flags.
  {
    std::vector<std::uint8_t> packet =
        MakePacket(0x1111222233334444ULL, 0, clock.now_ns(), 8);
    packet[3] = 0x01;
    send_bytes(packet);
  }
  // Oversized datagram (length > kMaxDatagram).
  {
    std::vector<std::uint8_t> oversized(kMaxDatagram + 1, 0);
    send_bytes(oversized);
  }
  // Foreign session (structurally valid).
  send_bytes(MakePacket(0x9999888877776666ULL, 0, clock.now_ns(), 8));

  // Valid packets for the accepted session.
  for (std::uint32_t sequence = 0; sequence < 10; ++sequence) {
    send_bytes(MakePacket(0x1111222233334444ULL, sequence, clock.now_ns(), 8));
  }

  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  cancel.store(true);
  receiver_thread.join();

  const ReceiverSummary& summary = receiver_run.summary;
  EXPECT_TRUE(receiver_run.interrupted);
  EXPECT_FALSE(receiver_run.runtime_error) << receiver_run.error;
  EXPECT_EQ(summary.invalid_short, 1u);
  EXPECT_EQ(summary.invalid_magic, 1u);
  EXPECT_EQ(summary.invalid_version, 1u);
  EXPECT_EQ(summary.invalid_flags, 1u);
  EXPECT_EQ(summary.invalid_oversized, 1u);
  EXPECT_EQ(summary.foreign_session, 1u);
  EXPECT_LE(summary.valid_datagrams, 10u);
  EXPECT_EQ(summary.valid_datagrams,
            summary.unique_arrivals + summary.duplicates +
                summary.stale_outside_window);
  EXPECT_EQ(summary.delivered, summary.unique_arrivals);
  EXPECT_EQ(summary.datagrams_total,
            summary.invalid_short + summary.invalid_magic + summary.invalid_version +
                summary.invalid_flags + summary.invalid_oversized +
                summary.invalid_payload_size + summary.foreign_session +
                summary.valid_datagrams);
}

TEST(Loopback, InducedLossObserved) {
  ReportConfig config = BaseConfig();
  config.rate_pps = 500;
  config.duration_s = 1;
  config.payload_bytes = 64;
  config.seed = 42;
  config.loss_bp = 3000;
  config.burst_loss_bp = 1000;
  config.burst_length = 3;
  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;

  EXPECT_TRUE(report.status == "completed" || report.status == "incomplete");
  EXPECT_EQ(report.threading.topology, "raw");
  EXPECT_EQ(report.threading.thread_count, 3u);
  ExpectSenderLedger(report, config);
  ExpectReceiverLedger(report);
  ExpectRawLedger(report);
  ExpectWireTelemetry(report);

  EXPECT_GT(report.traffic.planned_loss_drops + report.traffic.planned_burst_drops, 0u);
  EXPECT_LT(report.traffic.send_attempts, report.traffic.offered);
}

TEST(Loopback, BufferedRunDetectsLateOrDrop) {
  ReportConfig config = BaseConfig();
  config.rate_pps = 500;
  config.duration_s = 1;
  config.seed = 7;
  config.jitter_ns = 20ULL * 1000000ULL;
  config.playout_delay_ns = 2ULL * 1000000ULL;
  config.buffer_capacity_packets = 4096;
  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;

  EXPECT_TRUE(report.status == "completed" || report.status == "incomplete");
  EXPECT_EQ(report.threading.topology, "buffered");
  EXPECT_EQ(report.threading.thread_count, 4u);
  ExpectSenderLedger(report, config);
  ExpectReceiverLedger(report);
  ExpectBufferedLedger(report);
  ExpectWireTelemetry(report);
  ASSERT_TRUE(report.buffer.capacity_packets.has_value());
  EXPECT_EQ(*report.buffer.capacity_packets, config.buffer_capacity_packets);

  const std::uint64_t non_delivered = report.delivery.late_dropped +
                                      report.delivery.buffer_overflow_dropped +
                                      report.delivery.expired_missing;
  EXPECT_GT(non_delivered, 0u);
}

TEST(Loopback, BufferedWireTelemetry) {
  ReportConfig config = BaseConfig();
  config.rate_pps = 400;
  config.duration_s = 1;
  config.payload_bytes = 64;
  config.seed = 11;
  config.jitter_ns = 5ULL * 1000000ULL;
  config.playout_delay_ns = 20ULL * 1000000ULL;
  config.loss_bp = 500;
  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;

  EXPECT_TRUE(report.status == "completed" || report.status == "incomplete");
  EXPECT_EQ(report.threading.topology, "buffered");
  EXPECT_EQ(report.threading.thread_count, 4u);
  EXPECT_TRUE(report.buffer.enabled);
  ExpectSenderLedger(report, config);
  ExpectReceiverLedger(report);
  ExpectBufferedLedger(report);
  ExpectWireTelemetry(report);
  EXPECT_EQ(report.receiver.stale_outside_window, 0u);
  EXPECT_GT(report.traffic.planned_loss_drops + report.traffic.planned_burst_drops, 0u);
}

TEST(Loopback, BufferedFiniteLossExpiryBounded) {
  ReportConfig config = BaseConfig();
  config.rate_pps = 200;
  config.duration_s = 1;
  config.seed = 7;
  config.payload_bytes = 64;
  config.loss_bp = 500;
  config.playout_delay_ns = 40ULL * 1000000ULL;
  config.buffer_capacity_packets = 4096;
  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;

  EXPECT_EQ(report.status, "completed");
  EXPECT_TRUE(report.completeness.checks.empty());
  EXPECT_TRUE(report_is_complete_and_consistent(report));
  ExpectSenderLedger(report, config);
  ExpectReceiverLedger(report);
  ExpectBufferedLedger(report);
  ExpectWireTelemetry(report);
  EXPECT_GT(report.traffic.planned_loss_drops, 0u);
  // Trailing expiry beyond the offered range would push this above planned losses.
  EXPECT_LE(report.delivery.expired_missing, report.traffic.planned_loss_drops);
  EXPECT_EQ(report.delivery.late_dropped, 0u);
  EXPECT_EQ(report.delivery.buffer_overflow_dropped, 0u);
  EXPECT_EQ(report.delivery.admission_drops, 0u);
}

TEST(Loopback, StandaloneBufferedNoTrailingMissing) {
  const std::uint16_t port = PickEphemeralPort();
  ASSERT_NE(port, 0);

  ReceiverConfig receiver_config;
  receiver_config.bind_host = "127.0.0.1";
  receiver_config.port = port;
  receiver_config.duration_s = 2;
  receiver_config.playout_delay_ns = 40ULL * 1000000ULL;
  receiver_config.rate_pps = 50;
  receiver_config.buffer_capacity_packets = 4096;

  std::atomic<bool> cancel{false};
  ReceiverRun receiver_run;
  std::thread receiver_thread([&]() { receiver_run = run_receiver(receiver_config, &cancel); });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  SenderConfig sender_config;
  sender_config.host = "127.0.0.1";
  sender_config.port = port;
  sender_config.duration_s = 1;
  sender_config.payload_bytes = 64;
  sender_config.session_id = 0x123456789ABCDEF0ULL;
  sender_config.impairment.seed = 1;
  sender_config.impairment.rate_pps = 50;
  sender_config.impairment.loss_bp = 0;
  sender_config.impairment.burst_loss_bp = 0;
  sender_config.impairment.burst_length = 1;
  sender_config.impairment.delay_ns = 0;
  sender_config.impairment.jitter_ns = 0;
  sender_config.impairment.reorder_bp = 0;

  const SenderRun sender_run = run_sender(sender_config, nullptr);
  receiver_thread.join();

  ASSERT_FALSE(sender_run.runtime_error) << sender_run.error;
  EXPECT_TRUE(sender_run.ok);
  ASSERT_FALSE(receiver_run.runtime_error) << receiver_run.error;
  EXPECT_TRUE(receiver_run.ok);
  EXPECT_FALSE(receiver_run.interrupted);

  const ReceiverSummary& summary = receiver_run.summary;
  EXPECT_TRUE(summary.buffered);
  EXPECT_EQ(summary.unique_arrivals, sender_run.summary.sent_ok);
  // Idle time until the duration timer expires must not invent trailing missing sequences.
  EXPECT_LT(summary.buffer_expired_missing, 5u);
  EXPECT_EQ(summary.buffer_overflow_dropped, 0u);
  ASSERT_TRUE(summary.occupancy_end_packets.has_value());
  EXPECT_EQ(*summary.occupancy_end_packets, 0u);
  EXPECT_EQ(summary.delivered + summary.buffer_late_dropped +
                summary.buffer_overflow_dropped,
            summary.unique_arrivals);
}

TEST(Loopback, RawTopologyThreads) {
  {
    ReportConfig config = BaseConfig();
    config.rate_pps = 200;
    config.duration_s = 1;
    config.playout_delay_ns = 0;
    const BenchmarkRun run = run_benchmark(config);
    ASSERT_FALSE(run.runtime_error) << run.error;
    EXPECT_EQ(run.report.threading.topology, "raw");
    EXPECT_EQ(run.report.threading.thread_count, 3u);
    EXPECT_FALSE(run.report.buffer.enabled);
  }
  {
    ReportConfig config = BaseConfig();
    config.rate_pps = 200;
    config.duration_s = 1;
    config.playout_delay_ns = 20ULL * 1000000ULL;
    const BenchmarkRun run = run_benchmark(config);
    ASSERT_FALSE(run.runtime_error) << run.error;
    EXPECT_EQ(run.report.threading.topology, "buffered");
    EXPECT_EQ(run.report.threading.thread_count, 4u);
    EXPECT_TRUE(run.report.buffer.enabled);
  }
}

TEST(Loopback, ThreadCountOracle) {
  // never-seen-red: added as an independent OS task-count oracle after the runtime
  // thread ownership/readiness work; catalogued in docs/TESTING.md.
  ASSERT_TRUE(std::filesystem::exists("/proc/self/task"));
  TaskCountSampler sampler;
  const std::size_t baseline = CountProcessTasks();
  ASSERT_GE(baseline, 2u);  // main test thread + sampler thread

  ReportConfig raw = BaseConfig();
  raw.rate_pps = 100;
  raw.duration_s = 1;
  raw.playout_delay_ns = 0;
  const BenchmarkRun raw_run = run_benchmark(raw);
  ASSERT_FALSE(raw_run.runtime_error) << raw_run.error;
  EXPECT_EQ(raw_run.report.threading.topology, "raw");
  EXPECT_EQ(raw_run.report.threading.thread_count, 3u);
  ASSERT_GT(sampler.peak(), baseline);
  EXPECT_EQ(sampler.peak() - baseline, raw_run.report.threading.thread_count);

  sampler.reset_peak();
  ReportConfig buffered = raw;
  buffered.playout_delay_ns = 20ULL * 1000000ULL;
  const BenchmarkRun buffered_run = run_benchmark(buffered);
  ASSERT_FALSE(buffered_run.runtime_error) << buffered_run.error;
  EXPECT_EQ(buffered_run.report.threading.topology, "buffered");
  EXPECT_EQ(buffered_run.report.threading.thread_count, 4u);
  ASSERT_GT(sampler.peak(), baseline);
  EXPECT_EQ(sampler.peak() - baseline, buffered_run.report.threading.thread_count);
}

TEST(Loopback, ReorderPlanAccounting) {
  ReportConfig config = BaseConfig();
  config.rate_pps = 300;
  config.duration_s = 1;
  config.payload_bytes = 64;
  config.seed = 11;
  config.reorder_bp = 5000;
  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;

  EXPECT_TRUE(report.status == "completed" || report.status == "incomplete");
  EXPECT_EQ(report.threading.topology, "raw");
  EXPECT_EQ(report.threading.thread_count, 3u);
  EXPECT_EQ(report.config.reorder_bp, 5000u);
  EXPECT_GT(report.traffic.planned_reorder_pairs, 0u);
  ExpectSenderLedger(report, config);
  ExpectReceiverLedger(report);
  ExpectRawLedger(report);
  ExpectWireTelemetry(report);
}

TEST(Loopback, InducedReorderObserved) {
  ReportConfig raw = BaseConfig();
  raw.rate_pps = 200;
  raw.duration_s = 1;
  raw.payload_bytes = 64;
  raw.seed = 7;
  raw.reorder_bp = 10000;
  raw.playout_delay_ns = 0;
  const BenchmarkRun raw_run = run_benchmark(raw);
  ASSERT_FALSE(raw_run.runtime_error) << raw_run.error;
  const Report& raw_report = raw_run.report;
  EXPECT_EQ(raw_report.threading.topology, "raw");
  EXPECT_EQ(raw_report.traffic.planned_reorder_eligible_pairs, 100u);
  EXPECT_EQ(raw_report.traffic.planned_reorder_pairs, 100u);
  EXPECT_GT(raw_report.receiver.out_of_order, 0u);
  EXPECT_EQ(raw_report.delivery.delivered_out_of_order,
            raw_report.receiver.out_of_order);
  ASSERT_TRUE(raw_report.delivery.ordered_delivery_ratio.has_value());
  EXPECT_LT(*raw_report.delivery.ordered_delivery_ratio, 1.0);
  EXPECT_TRUE(validate_report(raw_report).empty());

  ReportConfig buffered = raw;
  buffered.playout_delay_ns = 20ULL * 1000000ULL;
  const BenchmarkRun buffered_run = run_benchmark(buffered);
  ASSERT_FALSE(buffered_run.runtime_error) << buffered_run.error;
  const Report& buffered_report = buffered_run.report;
  EXPECT_EQ(buffered_report.threading.topology, "buffered");
  EXPECT_EQ(buffered_report.traffic.planned_reorder_pairs, 100u);
  EXPECT_GT(buffered_report.receiver.out_of_order, 0u);
  EXPECT_EQ(buffered_report.delivery.delivered_out_of_order, 0u);
  ASSERT_TRUE(buffered_report.delivery.ordered_delivery_ratio.has_value());
  EXPECT_DOUBLE_EQ(*buffered_report.delivery.ordered_delivery_ratio, 1.0);
  EXPECT_TRUE(validate_report(buffered_report).empty());
}

TEST(Loopback, ReportAgreesWithLedgers) {
  ReportConfig config = BaseConfig();
  config.rate_pps = 300;
  config.duration_s = 1;
  config.seed = 77;
  config.payload_bytes = 32;
  config.loss_bp = 1500;
  config.burst_loss_bp = 500;
  config.burst_length = 2;
  config.reorder_bp = 1000;

  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;
  EXPECT_TRUE(report.status == "completed" || report.status == "incomplete");

  // Sender and receiver ledger identities.
  ExpectSenderLedger(report, config);
  ExpectReceiverLedger(report);
  ExpectRawLedger(report);
  ExpectWireTelemetry(report);

  EXPECT_EQ(report.throughput.window_s, config.duration_s);
  EXPECT_DOUBLE_EQ(report.throughput.sent_packets_per_s,
                   static_cast<double>(report.traffic.sent_ok) /
                       static_cast<double>(config.duration_s));

  // Canonical JSON round-trip preserves every count.
  const std::string json = serialize_report_json(report);
  const ReportParseResult parsed = parse_report_json(json);
  ASSERT_TRUE(parsed.ok) << parsed.error;
  EXPECT_EQ(serialize_report_json(parsed.report), json);
  EXPECT_EQ(parsed.report.traffic.offered, report.traffic.offered);
  EXPECT_EQ(parsed.report.traffic.planned_loss_drops, report.traffic.planned_loss_drops);
  EXPECT_EQ(parsed.report.traffic.planned_burst_drops, report.traffic.planned_burst_drops);
  // never-seen-red
  EXPECT_EQ(parsed.report.traffic.planned_reorder_eligible_pairs,
            report.traffic.planned_reorder_eligible_pairs);
  EXPECT_EQ(parsed.report.traffic.planned_reorder_pairs,
            report.traffic.planned_reorder_pairs);
  EXPECT_EQ(parsed.report.receiver.unique_arrivals, report.receiver.unique_arrivals);
  EXPECT_EQ(parsed.report.delivery.delivered, report.delivery.delivered);
  EXPECT_EQ(parsed.report.delivery.delivered_out_of_order,
            report.delivery.delivered_out_of_order);
  EXPECT_EQ(parsed.report.delivery.lost, report.delivery.lost);

  // Same seed reproduces the planned impairment counts exactly.
  const BenchmarkRun second = run_benchmark(config);
  ASSERT_FALSE(second.runtime_error) << second.error;
  EXPECT_EQ(second.report.config.seed, report.config.seed);
  EXPECT_EQ(second.report.traffic.offered, report.traffic.offered);
  EXPECT_EQ(second.report.traffic.planned_loss_drops, report.traffic.planned_loss_drops);
  EXPECT_EQ(second.report.traffic.planned_burst_drops,
            report.traffic.planned_burst_drops);
  EXPECT_EQ(second.report.traffic.planned_reorder_pairs,
            report.traffic.planned_reorder_pairs);
  EXPECT_EQ(second.report.traffic.send_attempts, report.traffic.send_attempts);
}

TEST(Loopback, LongRunOptIn) {
  const char* opt_in = std::getenv("JITTERLAB_LONG_RUN");
  if (opt_in == nullptr || std::string(opt_in) != "1") {
    GTEST_SKIP() << "set JITTERLAB_LONG_RUN=1 to run the opt-in soak";
  }
  const std::uint32_t duration_s = ParseLongRunDuration();
  ASSERT_GE(duration_s, 1u)
      << "JITTERLAB_LONG_RUN_DURATION must be an integer in [1, 600]";

  const std::optional<std::uint64_t> rss_before = ReadVmRssBytes();

  ReportConfig base;
  base.rate_pps = 1000;
  base.duration_s = duration_s;
  base.payload_bytes = 256;
  base.seed = 20261229;
  base.loss_bp = 100;
  base.reorder_bp = 500;
  base.jitter_ns = 5ULL * 1000000ULL;
  base.buffer_capacity_packets = 4096;

  {
    const BenchmarkRun run = run_benchmark(base);
    ASSERT_FALSE(run.runtime_error) << run.error;
    const Report& report = run.report;
    EXPECT_EQ(report.status, "completed");
    EXPECT_TRUE(report.completeness.checks.empty());
    EXPECT_TRUE(validate_report(report).empty());
    EXPECT_TRUE(report_is_complete_and_consistent(report));
    EXPECT_EQ(report.threading.topology, "raw");
    ExpectSenderLedger(report, base);
    ExpectReceiverLedger(report);
    ExpectRawLedger(report);
    ExpectWireTelemetry(report);
  }
  {
    ReportConfig buffered = base;
    buffered.playout_delay_ns = 20ULL * 1000000ULL;
    const BenchmarkRun run = run_benchmark(buffered);
    ASSERT_FALSE(run.runtime_error) << run.error;
    const Report& report = run.report;
    EXPECT_EQ(report.status, "completed");
    EXPECT_TRUE(report.completeness.checks.empty());
    EXPECT_TRUE(validate_report(report).empty());
    EXPECT_TRUE(report_is_complete_and_consistent(report));
    EXPECT_EQ(report.threading.topology, "buffered");
    ExpectSenderLedger(report, buffered);
    ExpectReceiverLedger(report);
    ExpectBufferedLedger(report);
    ExpectWireTelemetry(report);
  }

  const std::optional<std::uint64_t> rss_after = ReadVmRssBytes();
  if (!rss_before.has_value() || !rss_after.has_value()) {
    std::cerr << "[WARNING] Loopback.LongRunOptIn: skipping RSS growth assertion because "
                 "/proc/self/status VmRSS is unavailable or unparseable\n";
    RecordProperty("rss_growth_check", "skipped: VmRSS unavailable or unparseable");
  } else {
    const std::uint64_t rss_growth =
        *rss_after > *rss_before ? *rss_after - *rss_before : 0u;
    EXPECT_LT(rss_growth, kLongRunMaxRssGrowthBytes)
        << "VmRSS grew by " << rss_growth << " bytes across raw+buffered long runs";
    RecordProperty("rss_growth_bytes", std::to_string(rss_growth));
  }
}
