# JitterLab Architecture

This document is the binding module, threading, and lifecycle design for v1. It refines PRD §4 and §6; where the PRD's suggested tree differs, this document wins (see ADR-001, ADR-009, ADR-012).

## 1. Design goals

- A **real UDP path** for benchmarks and integration tests: sender and receiver communicate over loopback sockets, not direct function calls.
- **Pure, deterministic core** modules (protocol, impairment, jitter buffer, metrics) that accept explicit inputs/clock values and can be tested without sockets or sleeps.
- **Single-owner mutable state** per thread; bounded queues between stages; simple synchronization (mutex + condition variable).
- **Honest accounting** separating simulated drops, wire losses, invalid traffic, buffer drops, and incomplete runs.
- **Bounded memory and clean shutdown** under normal completion, cancellation, and errors.

## 2. High-level data flow

```text
                      JitterLab benchmark orchestrator (main thread)
                      owns config, sockets, lifecycle, final report write
                                         │
        ┌────────────────────────────────┼────────────────────────────────┐
        ▼                                ▼                                ▼
  Sender thread                   Receiver thread                 Stats collector thread
  - pace N offers                 - recvfrom (nonblocking + poll) - sole writer of report
  - impairment plan               - timestamp at arrival          - receives arrival/delivery
  - due min-heap                  - validate header               - events + final snapshots
  - sendto when due               - session latch / seq tracker   - exact metrics / checks
        │                                │
        │ UDP loopback                   │ recv_q (bounded SPSC, capacity 4096, buffered only)
        ▼                                │
  [kernel socket]  ──────────────► Receiver: unique-arrival events ──► stats_q (wire telemetry)
                                   Jitter stage thread (only if playout-delay > 0)
                                   - anchor-based sequence schedule
                                   - release / expire / late / overflow
                                         │
                                         ▼
                                    stats_q (bounded MPSC, capacity 65536)
```

Raw topology (`--playout-delay 0`, benchmark default): receiver emits unique-arrival events directly to `stats_q`; no jitter thread exists. Buffered topology (`--playout-delay > 0`): the receiver emits each unique-arrival event to `stats_q` (wire latency/jitter telemetry) **and** pushes the packet into `recv_q` for the jitter stage; the jitter stage emits delivery/late/overflow events to `stats_q`. The collector therefore receives wire-arrival telemetry for both topologies and delivery events only from the jitter stage in buffered runs.

## 3. Module layout

```text
CMakeLists.txt
cmake/Sanitizers.cmake
include/jitterlab/
  protocol.hpp        # constants, 24-byte header, encode/decode/validate, modular seq compare
  clock.hpp           # Clock interface, SystemClock, deadline helpers
  transport.hpp       # abstract send/recv/wait transport seam (not a plugin system)
  impairment.hpp      # keyed RNG, impairment config, planner, due order (relative offsets)
  jitter_buffer.hpp   # pure anchor/deadline state machine
  metrics.hpp         # pure latency/percentile/jitter/throughput/occupancy math
  report.hpp          # canonical JSON model, parser/writer, CSV/table, compare
  runtime.hpp         # queues, ErrorSlot, sender/receiver/jitter/collector loops, topology
  cli.hpp             # argument parsing and command dispatch types
src/
  protocol.cpp
  transport_udp.cpp
  impairment.cpp
  jitter_buffer.cpp
  metrics.cpp
  clock.cpp
  report_json.cpp
  report.cpp
  collector.cpp
  runtime.cpp
  sender.cpp
  receiver.cpp
  benchmark.cpp
  cli.cpp
  main.cpp
tests/
  test_smoke.cpp
  test_protocol.cpp
  test_impairment.cpp
  test_jitter_buffer.cpp
  test_metrics.cpp
  test_report.cpp
  test_cli.cpp
  test_runtime.cpp
  test_loopback.cpp
  support/ctest_environment.cmake
  support/fake_clock.hpp
  support/fake_transport.hpp
docs/                  # this pack
benchmarks/
  common.sh            # shared script helpers (path guard, Release build, report validation/compare)
  demo.sh              # live demo (15 s/run: raw + buffered + raw repeat + report/compare)
  run_matrix.sh        # minimal OFAT benchmark matrix (20 configs / 21 runs), raw outputs under /tmp
  soak.sh              # opt-in long-run bounded-memory check
  README.md            # benchmark scripts and artifact layout
```

Rules:

- C++ namespace is `jitterlab`; test target is `jitterlab_tests`; core library is `jitterlab_core`; CLI binary is `jitterlab`.
- Files are grouped by responsibility, not by one-file-per-formula. `metrics.cpp` owns all pure metric calculations (PRD §7 requires separation from packet processing, not tiny translation units).
- `transport.hpp` exists so deterministic runtime tests can inject a fake transport without real sockets. It is not a public plugin API and has one production implementation: `UdpSocket`.
- No third-party JSON library. The report schema is internal; implement a small canonical writer and a strict parser, tested against hand-written fixtures.

## 4. Threads and ownership

| Owner | Exclusive mutable state | Inputs | Outputs |
|---|---|---|---|
| **Main / orchestrator** | Config, socket lifetime, lifecycle decisions, final report | CLI, signals, ErrorSlot | Thread start/stop, final file/table export |
| **Sender thread** | Send socket, sequence generator, due min-heap, burst state, sender counters | Absolute schedule/deadlines, stop flag | UDP datagrams via `sendto`; final sender snapshot |
| **Receiver thread** | Receive socket, session latch, parser/validator, duplicate/reorder tracker, receiver counters | UDP readiness, stop flag | Unique-arrival events to `stats_q` (always, for wire telemetry); `recv_q` packets (buffered only; admission drops counted by receiver); final receiver snapshot |
| **Jitter stage thread** (buffered only) | Buffer entries, `anchor_seq`, `next_seq`, deadlines, occupancy, buffer counters, `known_end_sequence_exclusive` (benchmark sets `N`) | `recv_q`, clock, stop flag | Delivery/late/overflow/expiry events to `stats_q`; final buffer snapshot |
| **Stats collector thread** | All report accumulators, latency samples, jitter state, completeness checks | `stats_q` events and snapshots | Final `Report` to main |

There is no thread pool, no sharded receiver, and no detached worker. Thread counts are:

- **Raw topology:** 3 worker threads (sender, receiver, collector).
- **Buffered topology:** 4 worker threads (sender, receiver, jitter, collector).

The topology is reported (`threading.topology`, `threading.thread_count`). These are the "different thread configurations" exercised by performance tests (PRD §8). Do not add `--rx-workers` in v1 (ADR-009).

## 5. Queues and synchronization

- **`recv_q`** — bounded SPSC queue, capacity 4096, receiver → jitter. Producer uses `try_push` only. If full, receiver drops admission (does not block socket intake) and increments `admission_drops`. This is a local overload signal, not configured loss. The receiver's sequence tracker window is sized from `N` (max `2²⁴`) in benchmarks so complete runs have zero stale arrivals.
- **`JitterBuffer`** — benchmark config provides `known_end_sequence_exclusive = N` for drain/expiry (`drain_known`); exact-deadline arrivals are ordered deterministically (arrivals at the deadline are on time before release/expiry). `buffer.admitted` counts every insert/reaching-buffer unique arrival (including arrivals later rejected as late/overflow) = `unique_arrivals - admission_drops`.
- **`stats_q`** — bounded MPSC queue under a mutex + condition variable, capacity 65536, carrying arrival events, delivery events, and final per-thread snapshots. Producers use `try_push`; on full, set `ErrorSlot` and stop the run. Silently dropping telemetry is forbidden. A full `stats_q` makes the run incomplete.
- **`ErrorSlot`** — first fatal error wins, with thread role and message; wakes all waiters. Later errors do not overwrite the first.
- **Stop flag / cancellation** — set by orchestrator or signal watcher. Blocking waits use a predicate protected by the queue/controller mutex (or a timed wait bounded by the next absolute deadline), so wakeups cannot be lost. The CLI blocks `SIGINT`/`SIGTERM` and consumes them synchronously in a joinable watcher thread via `sigtimedwait`, avoiding an async signal-handler flag race.
- **Sockets** are nonblocking and driven by `poll` with a short bounded timeout; every wait checks stop and deadline. Never close a socket from another thread to interrupt a syscall.

Do not introduce lock-free queues, per-packet atomics for aggregates, or callbacks that run report I/O on a producer thread.

## 6. Lifecycle

### Normal startup (consumer before producer)

1. Validate config and resolve effective defaults; derive the finite offer count `N` and impairment plan parameters (M0/M2).
2. Bind receiver socket to `127.0.0.1:0` in benchmark (ephemeral port avoids collisions); read port with `getsockname`. Start collector, then jitter (if any), then receiver, then sender. If thread creation fails, stop/join anything already started and return an internal failure.
3. Signal ready only after consumers are running.

### Normal shutdown

1. Stop generation after exactly `N` offers; sender flushes its due min-heap until all surviving packets are due and released (the plan is finite). Delayed packets are never abandoned just because the offer window ended. There is no send-side drain deadline or run-level watchdog in v1; interruption cancels promptly (see ADR-017).
2. Sender joins. Receiver continues until a quiet grace window after sender completion covering the maximum delay/jitter/reorder horizon, then stops and joins.
3. Close `recv_q` only after receiver has joined; jitter drains known deadlines (expiring missing sequences through the known range in benchmark), then stops and joins.
4. After every event producer has joined, close `stats_q`; collector drains remaining events, finalizes, runs completeness/accounting checks, and returns the report.
5. Main writes/prints the report only if checks pass; otherwise marks incomplete and exits with the documented code.

The receiver does not wait for a sentinel packet: UDP provides no end-of-stream marker. Duration defines the offer window, not a wall-clock abort that discards packets still in the impairment queue.

### Error / forced stop

- Report the first error, skip graceful drain, set cancel/stop, wake all waits, and join **producer-first** (sender → receiver → jitter → collector) to avoid closing a queue while a producer can still push.
- Mark the report aborted/incomplete with the error text; never emit a complete-looking report for a failed run.
- Socket/config/I/O failures are errors, not simulated drops. Malformed/short datagrams and foreign-session packets are per-packet counters, not fatal errors. `EINTR` and `EAGAIN` are control flow; `ENOBUFS` increments `send_errors` and continues, while other permanent `sendto` errors or short sends abort.

## 7. Benchmark composition

- `jitterlab benchmark` coordinates **one sender and one receiver in one process** over **real IPv4 loopback UDP** (ephemeral port). It uses the same library components as standalone `sender`/`receiver`; it does not duplicate packet logic.
- The sender's impairment layer runs before `sendto`. The receiver observes actual socket arrivals. Statistics come from observed events; the sender plan is used only for stimulus verification and traffic accounting, never to tell the receiver what to count as arrived.
- The benchmark fills `Report.environment` deterministically from `uname`, `sysconf` (logical CPU count), compiler version, and build-type/sanitizer compile-time macros — no timestamps or random IDs.
- Baseline/compare runs execute **sequentially** with identical traffic/impairment/seed settings. Simultaneous benchmark processes contend for the machine and are not comparable.
- Standalone `sender` and `receiver` do not merge reports: there is no control/report-exchange protocol in v1. A standalone receiver cannot know trailing missing sequence numbers, so it does not claim a complete delivery ratio.

## 8. Clock and transport seams

- `Clock` supplies monotonic time (`steady_clock` / `CLOCK_MONOTONIC` in production). All scheduling, buffer deadlines, and latency arithmetic use this one monotonic domain. No wall-clock time in intervals or latency.
- `Transport` is a small abstraction over send/recv/poll for deterministic runtime tests. It is not used to bypass sockets in benchmark or loopback tests.
- Sender timestamps are taken when a packet is constructed **before** impairment delay; receiver timestamps are taken immediately after `recvfrom` returns (user space). Cross-host latency is unsupported in v1; same-host clock domain is required and documented in every report.

## 9. Invariants (review checklist)

1. Every socket is used by one worker after setup and closed only after that worker joins.
2. Sequence tracker, jitter buffer, impairment state, latency samples, and report aggregates each have exactly one writer thread.
3. No packet-processing thread blocks on a full queue or performs report/file I/O.
4. Every blocking wait is bounded by a deadline or explicit stop/close predicate and rechecks its predicate.
5. A queue is closed only after its producer has joined; `stats_q` is closed only after all event producers have joined.
6. A full `stats_q` invalidates the run; it never produces a report with missing telemetry.
7. Every packet has one sender disposition and at most one receiver/delivery fate; `lost` and `expired` are different views and are not added as if they were disjoint loss causes (see `METRICS_AND_REPORTS.md`).
8. Sequence arithmetic uses modular comparison everywhere, including wraparound (PRD §8).
9. Jitter buffer occupancy never exceeds capacity; sample storage never exceeds its cap.
10. Configured values, seeded plan decisions, and observed measurements are separate report fields.

## 10. Module ownership

| Module | Depends on | Never does |
|---|---|---|
| `protocol` | Standard library only | Sockets, clocks, threads, metrics policy |
| `impairment` | `protocol` sequence helpers, integer math | Sockets, threads, wall-clock reads, mutation of shared RNG state |
| `jitter_buffer` | `protocol` sequence helpers, explicit time values | Socket I/O, statistic formatting |
| `metrics` | Standard library / plain values | Sockets, clock reads, buffer mutation |
| `report` | Report model, standard library | Network, benchmark execution |
| `runtime` | protocol, impairment, buffer, metrics, clock, transport, report model | Report formatting policy, CLI parsing |
| `cli` | report, runtime entry points | Direct socket/thread logic |
