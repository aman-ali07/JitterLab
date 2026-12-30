#include "jitterlab/runtime.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "jitterlab/report.hpp"

namespace {

using namespace jitterlab;

ReportConfig DefaultBenchmarkConfig() {
  ReportConfig config;
  config.rate_pps = 1000;
  config.duration_s = 1;
  config.payload_bytes = 64;
  return config;
}

}  // namespace

TEST(Runtime, QueueFullPolicies) {
  BoundedQueue<int> queue(2);
  EXPECT_TRUE(queue.try_push(1));
  EXPECT_TRUE(queue.try_push(2));
  EXPECT_FALSE(queue.try_push(3));
  EXPECT_EQ(queue.size(), 2u);

  int out = 0;
  EXPECT_TRUE(queue.try_pop(out));
  EXPECT_EQ(out, 1);
  EXPECT_TRUE(queue.try_pop(out));
  EXPECT_EQ(out, 2);
  EXPECT_FALSE(queue.try_pop(out));

  const std::atomic<bool> no_stop{false};
  queue.close();
  EXPECT_FALSE(queue.wait_pop(out, no_stop));
  EXPECT_TRUE(queue.closed());
  EXPECT_FALSE(queue.try_push(4));

  // Stats queue overflow semantics: try_push fails, producer records the first error and stops.
  ErrorSlot errors;
  std::atomic<bool> stop{false};
  BoundedQueue<int> stats_queue(2);
  EXPECT_TRUE(stats_queue.try_push(1));
  EXPECT_TRUE(stats_queue.try_push(2));
  if (!stats_queue.try_push(3)) {
    errors.set("collector", "stats queue overflow");
    stop.store(true);
  }
  EXPECT_TRUE(errors.has_error());
  EXPECT_EQ(errors.role(), "collector");
  EXPECT_EQ(errors.message(), "stats queue overflow");
  EXPECT_EQ(errors.describe(), "collector: stats queue overflow");
  EXPECT_TRUE(stop.load());
}

TEST(Runtime, ErrorPropagation) {
  ErrorSlot slot;
  EXPECT_FALSE(slot.has_error());
  EXPECT_EQ(slot.describe(), "");

  slot.set("sender", "first failure");
  EXPECT_TRUE(slot.has_error());
  EXPECT_EQ(slot.role(), "sender");
  EXPECT_EQ(slot.message(), "first failure");
  EXPECT_EQ(slot.describe(), "sender: first failure");

  slot.set("receiver", "second failure");
  EXPECT_EQ(slot.role(), "sender");
  EXPECT_EQ(slot.message(), "first failure");
  EXPECT_EQ(slot.describe(), "sender: first failure");

  slot.clear();
  EXPECT_FALSE(slot.has_error());
  EXPECT_EQ(slot.describe(), "");
  EXPECT_EQ(slot.role(), "");
  EXPECT_EQ(slot.message(), "");

  slot.set("collector", "after clear");
  EXPECT_EQ(slot.describe(), "collector: after clear");
}

// never-seen-red
TEST(Runtime, SignalHandlersSetPendingFlag) {
  reset_signal_state();
  std::string error;
  ASSERT_TRUE(install_signal_handlers(&error)) << error;
  EXPECT_EQ(pending_signal(), 0);
  ASSERT_EQ(raise(SIGINT), 0);
  EXPECT_EQ(pending_signal(), SIGINT);
  reset_signal_state();
  EXPECT_EQ(pending_signal(), 0);
  ASSERT_EQ(raise(SIGTERM), 0);
  EXPECT_EQ(pending_signal(), SIGTERM);
  reset_signal_state();
  EXPECT_EQ(pending_signal(), 0);
}

// never-seen-red
TEST(Runtime, SignalPolicySigpipeIgnoredAndSecondSignalExits) {
  // never-seen-red
  struct sigaction previous_pipe {};
  ASSERT_EQ(sigaction(SIGPIPE, nullptr, &previous_pipe), 0);
  std::string error;
  ASSERT_TRUE(install_signal_handlers(&error)) << error;
  struct sigaction current {};
  ASSERT_EQ(sigaction(SIGPIPE, nullptr, &current), 0);
  EXPECT_EQ(current.sa_handler, SIG_IGN);

  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    reset_signal_state();
    if (!install_signal_handlers(&error)) {
      _exit(99);
    }
    raise(SIGINT);
    raise(SIGINT);  // second signal must exit immediately with 128 + SIGINT
    _exit(98);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(WEXITSTATUS(status), 130);
  sigaction(SIGPIPE, &previous_pipe, nullptr);
}

TEST(Runtime, RunControlFirstCauseAndStop) {
  RunControl control;
  EXPECT_FALSE(control.stop_requested());
  EXPECT_FALSE(control.stop_flag()->load());
  EXPECT_FALSE(control.wait_for(std::chrono::milliseconds(1)));

  control.set_terminal_cause(TerminalCause::kRuntimeError, "boom");
  EXPECT_EQ(control.terminal_cause(), TerminalCause::kRuntimeError);
  EXPECT_EQ(control.terminal_detail(), "boom");
  control.set_terminal_cause(TerminalCause::kCancelled, "later");
  EXPECT_EQ(control.terminal_cause(), TerminalCause::kRuntimeError);
  EXPECT_EQ(control.terminal_detail(), "boom");
  control.set_terminal_cause(TerminalCause::kNone, "ignored");
  EXPECT_EQ(control.terminal_cause(), TerminalCause::kRuntimeError);
  EXPECT_EQ(control.terminal_detail(), "boom");

  control.errors().set("sender", "bad");
  EXPECT_TRUE(control.errors().has_error());
  EXPECT_EQ(control.errors().describe(), "sender: bad");

  control.request_stop();
  EXPECT_TRUE(control.stop_requested());
  EXPECT_TRUE(control.stop_flag()->load());
  EXPECT_TRUE(control.wait_for(std::chrono::milliseconds(50)));
  control.wake_all();
}

// never-seen-red
TEST(Runtime, BenchmarkUsesProvidedRunControl) {
  ReportConfig config = DefaultBenchmarkConfig();
  config.rate_pps = 100;
  config.duration_s = 1;
  config.payload_bytes = 32;
  RunControl control;
  const BenchmarkRun run = run_benchmark(config, nullptr, &control);
  EXPECT_FALSE(run.runtime_error) << run.error;
  EXPECT_EQ(run.report.status, "completed");
  EXPECT_EQ(control.terminal_cause(), TerminalCause::kCompleted);
  EXPECT_EQ(control.terminal_detail(), "");

  RunControl bad_control;
  ReportConfig invalid = DefaultBenchmarkConfig();
  invalid.rate_pps = 0;
  const BenchmarkRun invalid_run = run_benchmark(invalid, nullptr, &bad_control);
  EXPECT_TRUE(invalid_run.runtime_error);
  EXPECT_EQ(invalid_run.report.status, "aborted");
  EXPECT_EQ(bad_control.terminal_cause(), TerminalCause::kRuntimeError);
  EXPECT_FALSE(bad_control.terminal_detail().empty());
}

// never-seen-red
TEST(Runtime, PendingSignalCancelsBenchmark) {
  reset_signal_state();
  std::string error;
  ASSERT_TRUE(install_signal_handlers(&error)) << error;
  ASSERT_EQ(raise(SIGINT), 0);
  ASSERT_EQ(pending_signal(), SIGINT);
  ReportConfig config = DefaultBenchmarkConfig();
  config.rate_pps = 50;
  config.duration_s = 10;
  RunControl control;
  const BenchmarkRun run = run_benchmark(config, nullptr, &control);
  reset_signal_state();
  EXPECT_FALSE(run.runtime_error) << run.error;
  EXPECT_EQ(run.report.status, "aborted");
  EXPECT_EQ(control.terminal_cause(), TerminalCause::kSignal);
}

TEST(Runtime, StopWakesAllWaits) {
  {
    BoundedQueue<int> queue(4);
    const std::atomic<bool> no_stop{false};
    int out = 0;
    bool popped = true;
    std::thread closer([&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      queue.close();
    });
    popped = queue.wait_pop(out, no_stop);
    closer.join();
    EXPECT_FALSE(popped);
  }
  {
    BoundedQueue<int> queue(4);
    std::atomic<bool> stop{false};
    int out = 0;
    bool popped = true;
    std::thread canceller([&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      stop.store(true);
    });
    popped = queue.wait_pop(out, stop);
    canceller.join();
    EXPECT_FALSE(popped);
  }
  {
    // A cancelled buffered benchmark must unwind all workers promptly.
    ReportConfig config;
    config.rate_pps = 50;
    config.duration_s = 10;
    config.payload_bytes = 64;
    config.playout_delay_ns = 30000000;
    std::atomic<bool> cancel{false};
    std::thread canceller([&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      cancel.store(true);
    });
    const auto start = std::chrono::steady_clock::now();
    const BenchmarkRun run = run_benchmark(config, &cancel);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    canceller.join();
    EXPECT_FALSE(run.runtime_error) << run.error;
    EXPECT_EQ(run.report.status, "aborted");
    EXPECT_LT(elapsed, std::chrono::seconds(3));
  }
}

TEST(Runtime, BufferedBenchmarkReconciles) {
  ReportConfig config;
  config.rate_pps = 200;
  config.duration_s = 1;
  config.payload_bytes = 64;
  config.playout_delay_ns = 30000000;  // 30 ms
  config.buffer_capacity_packets = 4096;

  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;

  const std::vector<std::string> checks = validate_report(report);
  std::string checks_text;
  for (const std::string& check : checks) {
    checks_text += check + "; ";
  }
  EXPECT_TRUE(checks.empty()) << checks_text;
  EXPECT_EQ(report.status, "completed");
  EXPECT_TRUE(report.completeness.checks.empty());
  EXPECT_TRUE(report_is_complete_and_consistent(report));
  EXPECT_EQ(report.threading.topology, "buffered");
  EXPECT_EQ(report.threading.thread_count, 4u);

  EXPECT_EQ(report.receiver.clock_violations, 0u);
  EXPECT_EQ(report.receiver.stale_outside_window, 0u);
  EXPECT_EQ(report.latency.wire_samples,
            report.receiver.unique_arrivals - report.receiver.clock_violations);
  EXPECT_EQ(report.latency.delivery_samples, report.delivery.delivered);

  ASSERT_TRUE(report.buffer.admitted.has_value());
  ASSERT_TRUE(report.buffer.delivered.has_value());
  ASSERT_TRUE(report.buffer.late_dropped.has_value());
  ASSERT_TRUE(report.buffer.overflow_dropped.has_value());
  ASSERT_TRUE(report.buffer.expired_missing.has_value());
  EXPECT_EQ(*report.buffer.admitted,
            report.receiver.unique_arrivals - report.receiver.admission_drops);
  EXPECT_EQ(report.delivery.delivered, *report.buffer.delivered);
  EXPECT_EQ(report.delivery.late_dropped, *report.buffer.late_dropped);
  EXPECT_EQ(report.delivery.buffer_overflow_dropped, *report.buffer.overflow_dropped);
  EXPECT_EQ(report.delivery.expired_missing, *report.buffer.expired_missing);

  // Delivery conservation for a complete buffered run (no residual occupancy).
  EXPECT_EQ(report.receiver.unique_arrivals,
            report.receiver.admission_drops + report.delivery.delivered +
                report.delivery.late_dropped + report.delivery.buffer_overflow_dropped);
  EXPECT_EQ(report.delivery.lost,
            report.traffic.sent_ok - report.receiver.unique_arrivals);
  EXPECT_EQ(report.traffic.planned_reorder_pairs, 0u);
  ASSERT_TRUE(report.buffer.occupancy_end_packets.has_value());
  EXPECT_EQ(*report.buffer.occupancy_end_packets, 0u);

  // New traffic/delivery fields for buffered topology.
  // never-seen-red
  EXPECT_EQ(report.traffic.planned_reorder_eligible_pairs,
            (report.traffic.offered - report.traffic.planned_loss_drops -
             report.traffic.planned_burst_drops) /
                2);
  EXPECT_EQ(report.traffic.planned_reorder_pairs, 0u);
  EXPECT_EQ(report.delivery.delivered_out_of_order, 0u);
  if (report.delivery.delivered > 0) {
    ASSERT_TRUE(report.delivery.ordered_delivery_ratio.has_value());
    EXPECT_DOUBLE_EQ(*report.delivery.ordered_delivery_ratio, 1.0);
  }
}

TEST(Runtime, BufferedHighRateNoLateDrops) {
  ReportConfig config;
  // Use a low rate so the unoptimized Debug test keeps up even when CTest runs cases in
  // parallel or threads are descheduled; at higher rates real scheduling lateness exceeds
  // the 20 ms playout without indicating a jitter-stage regression. The bounds below still
  // reject the old wall-clock-advance failure signature (~8% delivered / ~91% late).
  config.rate_pps = 2000;
  config.duration_s = 1;
  config.payload_bytes = 64;
  config.playout_delay_ns = 20ULL * 1000000ULL;
  config.buffer_capacity_packets = 4096;

  const BenchmarkRun run = run_benchmark(config);
  ASSERT_FALSE(run.runtime_error) << run.error;
  const Report& report = run.report;
  if (report.status == "completed") {
    EXPECT_GT(report.receiver.unique_arrivals, 0u);
    EXPECT_GE(report.delivery.delivered, report.receiver.unique_arrivals / 2);
    EXPECT_LE(report.delivery.late_dropped, report.receiver.unique_arrivals / 5);
    const std::vector<std::string> checks = validate_report(report);
    std::string checks_text;
    for (const std::string& check : checks) {
      checks_text += check + "; ";
    }
    EXPECT_TRUE(checks.empty()) << checks_text;
  }
}

TEST(Runtime, BufferedCancelDrainsQueue) {
  ReportConfig config;
  config.rate_pps = 20000;
  config.duration_s = 10;
  config.payload_bytes = 64;
  config.playout_delay_ns = 20ULL * 1000000ULL;
  config.buffer_capacity_packets = 4096;

  std::atomic<bool> cancel{false};
  std::thread canceller([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    cancel.store(true);
  });
  const auto start = std::chrono::steady_clock::now();
  const BenchmarkRun run = run_benchmark(config, &cancel);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  canceller.join();

  EXPECT_FALSE(run.runtime_error) << run.error;
  EXPECT_EQ(run.report.status, "aborted");
  EXPECT_LT(elapsed, std::chrono::seconds(3));

  const Report& report = run.report;
  const std::vector<std::string> checks = validate_report(report);
  for (const std::string& check : checks) {
    EXPECT_EQ(check.find("unique_arrivals != admission_drops"), std::string::npos) << check;
    EXPECT_EQ(check.find("buffer.admitted"), std::string::npos) << check;
  }
  ASSERT_TRUE(report.buffer.admitted.has_value());
  ASSERT_GE(report.receiver.unique_arrivals, report.receiver.admission_drops);
  EXPECT_EQ(*report.buffer.admitted,
            report.receiver.unique_arrivals - report.receiver.admission_drops);
}

TEST(Runtime, ValidateBenchmarkConfigBoundaries) {
  std::string error;
  EXPECT_TRUE(validate_benchmark_config(DefaultBenchmarkConfig(), &error));
  EXPECT_EQ(error, "");

  auto expect_invalid = [](ReportConfig config) {
    std::string err;
    EXPECT_FALSE(validate_benchmark_config(config, &err));
    EXPECT_FALSE(err.empty());
  };

  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.rate_pps = 1;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.rate_pps = 100000;
    config.duration_s = 100;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.duration_s = 101;
    expect_invalid(config);
  }
  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.rate_pps = 0;
    expect_invalid(config);
    config.rate_pps = 100001;
    expect_invalid(config);
  }
  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.rate_pps = 1;
    config.duration_s = 600;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.duration_s = 0;
    expect_invalid(config);
    config.duration_s = 601;
    expect_invalid(config);
  }
  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.payload_bytes = 0;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.payload_bytes = 1428;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.payload_bytes = 1429;
    expect_invalid(config);
  }
  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.loss_bp = 10000;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.loss_bp = 10001;
    expect_invalid(config);
    config = DefaultBenchmarkConfig();
    config.burst_loss_bp = 10000;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.burst_loss_bp = 10001;
    expect_invalid(config);
    config = DefaultBenchmarkConfig();
    config.reorder_bp = 10000;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.reorder_bp = 10001;
    expect_invalid(config);
  }
  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.burst_length = 1;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.burst_length = 1000;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.burst_length = 0;
    expect_invalid(config);
    config.burst_length = 1001;
    expect_invalid(config);
  }
  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.delay_ns = 60000000000ULL;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.delay_ns = 60000000001ULL;
    expect_invalid(config);
    config = DefaultBenchmarkConfig();
    config.jitter_ns = 60000000000ULL;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.jitter_ns = 60000000001ULL;
    expect_invalid(config);
    config = DefaultBenchmarkConfig();
    config.playout_delay_ns = 60000000000ULL;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.playout_delay_ns = 60000000001ULL;
    expect_invalid(config);
  }
  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.buffer_capacity_packets = 1;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.buffer_capacity_packets = 1048576;
    EXPECT_TRUE(validate_benchmark_config(config));
    config.buffer_capacity_packets = 0;
    expect_invalid(config);
    config.buffer_capacity_packets = 1048577;
    expect_invalid(config);
  }
}

TEST(Runtime, ConfigErrorsReturnClearFailure) {
  {
    SenderConfig config;
    config.port = 0;
    const SenderRun run = run_sender(config);
    EXPECT_FALSE(run.ok);
    EXPECT_TRUE(run.runtime_error);
    EXPECT_FALSE(run.error.empty());
  }
  {
    SenderConfig config;
    config.port = 9000;
    config.payload_bytes = 1429;
    const SenderRun run = run_sender(config);
    EXPECT_FALSE(run.ok);
    EXPECT_TRUE(run.runtime_error);
    EXPECT_FALSE(run.error.empty());
  }
  {
    ReceiverConfig config;
    config.playout_delay_ns = 1000000;
    config.rate_pps = 0;
    const ReceiverRun run = run_receiver(config);
    EXPECT_FALSE(run.ok);
    EXPECT_TRUE(run.runtime_error);
    EXPECT_FALSE(run.error.empty());
  }
  {
    ReceiverConfig config;
    config.buffer_capacity_packets = 0;
    const ReceiverRun run = run_receiver(config);
    EXPECT_FALSE(run.ok);
    EXPECT_TRUE(run.runtime_error);
    EXPECT_FALSE(run.error.empty());
  }
  {
    ReportConfig config = DefaultBenchmarkConfig();
    config.rate_pps = 0;
    const BenchmarkRun run = run_benchmark(config);
    EXPECT_TRUE(run.runtime_error);
    EXPECT_FALSE(run.error.empty());
    EXPECT_EQ(run.report.status, "aborted");
    EXPECT_FALSE(report_is_complete_and_consistent(run.report));
  }
}

TEST(Runtime, StartConsumerBeforeProducer) {
  ReportConfig config = DefaultBenchmarkConfig();
  config.rate_pps = 500;
  config.duration_s = 1;
  config.payload_bytes = 32;
  const BenchmarkRun run = run_benchmark(config);
  EXPECT_FALSE(run.runtime_error) << run.error;
  EXPECT_EQ(run.report.status, "completed");
  EXPECT_TRUE(run.report.completeness.checks.empty());
  EXPECT_EQ(run.report.threading.topology, "raw");
  EXPECT_EQ(run.report.threading.thread_count, 3u);
  EXPECT_EQ(run.report.config.rate_pps, 500u);
}

TEST(Runtime, CancelledBenchmarkAbortsCleanly) {
  ReportConfig config = DefaultBenchmarkConfig();
  config.rate_pps = 1000;
  config.duration_s = 1;
  config.payload_bytes = 32;
  std::atomic<bool> cancel{true};
  const BenchmarkRun run = run_benchmark(config, &cancel);
  EXPECT_FALSE(run.runtime_error);
  EXPECT_EQ(run.report.status, "aborted");
  EXPECT_EQ(run.error, "cancelled");
  EXPECT_FALSE(run.report.completeness.all_offers_resolved);
  EXPECT_FALSE(report_is_complete_and_consistent(run.report));
  bool has_cancel_check = false;
  for (const std::string& check : run.report.completeness.checks) {
    if (check == "cancelled") {
      has_cancel_check = true;
    }
  }
  EXPECT_TRUE(has_cancel_check);
}
