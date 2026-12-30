# JitterLab
## Product Requirements Document (PRD)

**Version:** 1.0  
**Category:** Systems Programming / Computer Networks / Real-Time Communication  
**Primary Language:** C++  
**Platform:** Linux (linux mint xfce)
**Project Type:** Engineering portfolio flagship

---

## 1. Product Vision

JitterLab is a high-performance network communication and diagnostics engine designed to investigate how real-time network applications behave under unreliable network conditions.

The system will implement a UDP-based packet transport pipeline with sequence tracking, packet-loss detection, packet reordering, jitter buffering and performance analysis.

Its primary objective is to demonstrate practical understanding of:

- C++ systems programming.
- Linux networking APIs.
- UDP socket communication.
- Multithreading and synchronisation.
- Memory management.
- Real-time communication concepts.
- Network performance measurement.

This must be an actual working networking engine, not a dashboard that displays simulated results.

## 2. Problem Statement

Real-time communication applications experience performance degradation because of:

- Network jitter.
- Packet loss.
- Packet reordering.
- Variable transmission delays.
- Congestion.
- Receiver-side buffering problems.

JitterLab will reproduce these conditions, measure their impact and evaluate different buffering and recovery strategies.

## 3. Target Users

1. Software engineers studying networking internals.
2. Embedded and systems software developers.
3. Engineers investigating real-time communication performance.
4. Interviewers evaluating systems programming knowledge.

## 4. Core Architecture

### Components

**A. Packet Sender**
- UDP socket creation.
- Configurable transmission rate.
- Packet sequence numbering.
- Timestamp generation.
- Configurable payload size.
- Session identification.

**B. Packet Receiver**
- UDP socket reception.
- Packet header validation.
- Sequence number tracking.
- Duplicate packet detection.
- Out-of-order packet detection.
- Arrival timestamp collection.

**C. Network Impairment Simulator**
- Configurable packet loss.
- Artificial network delay.
- Random jitter.
- Packet reordering.
- Burst-loss simulation.

Use a controlled sender-side or receiver-side impairment layer. Clearly distinguish simulated impairment from actual network measurements.

**D. Jitter Buffer**
- Packet queue management.
- Sequence-aware ordering.
- Configurable buffer duration.
- Late-packet detection.
- Buffer overflow handling.
- Packet expiration.

**E. Performance Analyzer**
- Packet loss ratio.
- Inter-arrival jitter.
- Average latency.
- p50, p95 and p99 latency.
- Throughput.
- Out-of-order packet count.
- Duplicate packet count.
- Buffer occupancy.

**F. Benchmark Engine**
- Repeatable test scenarios.
- Configurable packet rates.
- Multiple payload sizes.
- CSV/JSON export.
- Comparison of baseline and improved implementations.

## 5. Functional Requirements

### FR-01: Packet Transmission

Implement a UDP sender that:
- Creates a socket using POSIX APIs.
- Sends packets at a configurable interval.
- Generates monotonically increasing sequence numbers.
- Includes transmission timestamps.
- Supports configurable payload size.

### FR-02: Packet Reception

The receiver must:
- Receive packets using UDP sockets.
- Validate packet structure.
- Detect missing sequence numbers.
- Identify duplicate packets.
- Detect reordered packets.
- Record arrival timestamps.

### FR-03: Network Impairment

Support:
- 0%, 1%, 2%, 5% and 10% configurable packet loss.
- Configurable delay.
- Configurable jitter.
- Configurable reordering probability.

The impairment engine must use reproducible random seeds for repeatable tests.

### FR-04: Jitter Buffer

Implement:
- Bounded packet storage.
- Sequence-based ordering.
- Configurable playout delay.
- Late-packet handling.
- Buffer statistics.

### FR-05: Performance Reporting

Generate reports containing:
- Packets transmitted.
- Packets received.
- Packets lost.
- Packet delivery ratio.
- Average and percentile latency.
- Jitter.
- Throughput.
- Buffer occupancy.

### FR-06: Concurrency

Use separate execution responsibilities for:
- Packet transmission.
- Packet reception.
- Buffer management.
- Statistics collection.

Implement safe synchronisation using appropriate mutexes, condition variables or lock-free structures only where justified.

### FR-07: CLI

Example commands:

`jitterlab sender --host 127.0.0.1 --port 9000 --rate 1000`

`jitterlab receiver --port 9000`

`jitterlab benchmark --loss 5 --jitter 20 --duration 60`

`jitterlab report --input results.json`

## 6. Technical Architecture

Recommended structure:

```text
jitterlab/
├── src/
│   ├── network/
│   │   ├── udp_sender.cpp
│   │   ├── udp_receiver.cpp
│   │   └── socket_manager.cpp
│   ├── packet/
│   │   ├── packet_header.cpp
│   │   ├── sequence_tracker.cpp
│   │   └── packet_validator.cpp
│   ├── buffer/
│   │   └── jitter_buffer.cpp
│   ├── impairment/
│   │   └── network_simulator.cpp
│   ├── metrics/
│   │   ├── latency.cpp
│   │   ├── jitter.cpp
│   │   └── throughput.cpp
│   └── main.cpp
├── include/
├── tests/
├── benchmarks/
├── docs/
├── CMakeLists.txt
└── README.md
```

### Technology

- C++17.
- Linux POSIX socket APIs.
- UDP.
- CMake.
- GoogleTest.
- Wireshark for packet inspection.
- Python for optional benchmark visualisation.

Use a clearly defined packet format with network byte order. Avoid relying on compiler-specific struct layout for wire transmission.

## 7. Non-Functional Requirements

- No memory leaks.
- Safe concurrent access.
- Bounded packet-buffer memory.
- Graceful socket error handling.
- Reproducible benchmarks.
- Clear separation between packet processing and metrics.
- Build reproducibility on Linux.

## 8. Testing Requirements

Unit tests:
- Sequence-number wraparound.
- Packet validation.
- Duplicate detection.
- Reordering.
- Buffer overflow.
- Buffer expiration.
- Latency calculations.

Integration tests:
- Local sender and receiver.
- Packet-loss simulation.
- Jitter simulation.
- Reordering simulation.
- Long-duration transmission.

Performance tests:
- Different packet rates.
- Different payload sizes.
- Different buffer capacities.
- Different thread configurations.

## 9. Success Criteria

The project is complete when:

1. Sender and receiver communicate successfully.
2. Packet sequence tracking works.
3. Packet loss and reordering are detected correctly.
4. Jitter buffer behaves correctly under tested conditions.
5. Metrics match independently calculated test expectations.
6. Benchmark results can be reproduced.
7. Automated tests pass.
8. Architecture and performance documentation are available.

## 10. Explicit Non-Goals

Do not claim:
- A production-grade RTP implementation.
- Guaranteed real-time delivery.
- Guaranteed packet recovery.
- Production-grade congestion control.
- Hardware acceleration.

These can be future extensions. Evidence that v1 enforces and makes no claims beyond these
limits is recorded in [`NON_GOALS.md`](NON_GOALS.md).

## 11. Final Deliverables

- Working C++ source code.
- Automated tests.
- Benchmark reports.
- Architecture diagram.
- Packet-format documentation.
- Terminal demonstration.
- README with build and run instructions.
- 60–90 second demonstration recording.

## 12. Engineering Standard

The project must prioritise correctness, reproducibility and measurable performance over visual polish.

Every benchmark result must be generated from actual program execution. Never hardcode demonstration metrics.

