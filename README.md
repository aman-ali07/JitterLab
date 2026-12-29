<div align="center">

<img src="assets/logo.svg" alt="JitterLab — UDP impairment and jitter diagnostics" width="760">

### A C++17 / Linux UDP diagnostics engine that reproduces network impairment, measures it honestly, and proves it with evidence.

<br>

[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus&logoColor=white)](https://isocpp.org/)
[![Platform](https://img.shields.io/badge/platform-Linux%20%C2%B7%20POSIX%20UDP-0B1220?style=flat-square&logo=linux&logoColor=white)](#quick-start)
[![Tests](https://img.shields.io/badge/tests-99%20passed%20%C2%B7%201%20opt--in%20skip-22D3EE?style=flat-square)](#verification--evidence)
[![Sanitizers](https://img.shields.io/badge/ASan%20%C2%B7%20UBSan%20%C2%B7%20TSan-clean-22D3EE?style=flat-square)](#verification--evidence)
[![Build](https://img.shields.io/badge/CMake%20%2B%20Ninja-Release%20%2F%20Debug-F59E0B?style=flat-square&logo=cmake&logoColor=white)](#quick-start)

</div>

---

**JitterLab** sends real UDP packets over Linux loopback through a deterministic, seeded impairment model — packet loss, burst loss, delay, jitter, and reordering — then measures what actually arrives on the wire. It separates *configured* impairment from *observed* delivery, runs an anchor-based jitter buffer as a comparison topology, and writes canonical JSON/CSV reports that are validated by the same binary that produced them.

It is a small systems project with a large obsession: **every number in this repository came from a real execution.**

## Why this project is worth a look

| | |
|---|---|
| **Real wire, not a simulation wrapper** | Sender and receiver talk through genuine `sendto`/`recvfrom` on IPv4 loopback sockets with a versioned, big-endian 24-byte packet format. |
| **Deterministic impairment** | Every loss, burst, delay, reorder, and jitter decision comes from a seeded basis-point planner — same seed, same plan, reproducible runs. |
| **Concurrency with clear ownership** | 3-thread (raw) and 4-thread (buffered) pipelines with single-writer state, bounded queues, and clean cancellation on `SIGINT`/`SIGTERM`. |
| **Honest measurement** | Simulated sender drops, wire-invalid traffic, buffer drops, and missing packets are tracked in separate fields. Reports fail closed (`exit 3`) if accounting identities don't hold. |
| **Verified three ways** | 100 GoogleTest cases, ASan/UBSan/TSan clean runs, and a 21-run Release benchmark matrix with a reproducibility pair and curated evidence pack. |
| **Built with an AI-agent workflow** | Planned, implemented, audited, and verified with a repo-native agent contract (`AGENTS.md`), parallel work lanes, and recorded evidence — documented, not hand-waved. |

## At a glance

```text
  offered packets ──► impairment planner ──► sender thread ──► UDP loopback
  (paced, seeded)     loss · burst · delay     min-heap due       │
                      jitter · reorder         sendto()           ▼
                                                          receiver thread
                                                          validate 24-B header,
                                                          dedupe/reorder track
                                                              │             │
                                                     raw topology      buffered topology
                                                     (direct)          (bounded recv_q)
                                                              │             ▼
                                                              │      jitter stage: anchor
                                                              │      playout · expiry · late
                                                              ▼             ▼
                                                       stats collector (bounded queue)
                                                                   │
                                                        canonical JSON · CSV · tables
                                                        + report/compare renderer
```

## Sample evidence

Real output, Release build, seed `20261229`, 1000 pps, 256 B payload, 5 s. Full artifacts live in [`benchmarks/results/`](benchmarks/results/MANIFEST.md).

| Metric | Baseline `raw` | Impaired + `buffered` (40 ms playout) |
|---|---:|---:|
| Offered packets | 5,000 | 5,000 |
| Planned loss drops / reorder pairs | 0 / 0 | 256 / 224 |
| Sent OK | 5,000 | 4,744 |
| Delivered | 5,000 | 4,744 |
| Expired / missing | 0 | 256 |
| Out-of-order arrivals | 0 | 3,356 |
| Delivery latency p50 | 82.051 µs | 44.040 ms |
| Delivery latency p99 | 108.579 µs | 44.118 ms |
| RFC 3550–style smoothed jitter (wire) | 17.782 µs | 6.474 ms |
| Buffer occupancy peak | — | 40 packets |
| Offered loss ratio | 0.000 | 0.0512 |
| Result | `COMPLETE` | `COMPLETE` |

Impairment scenario for the buffered column: **5% loss, 20 ms jitter, 10% reorder, 40 ms playout delay**.
Adding a playout buffer buys ordering and steadier delivery at the cost of ~44 ms of latency — it is a trade-off, not a free win. The baseline and reproducibility runs share identical config and planned counts; [commands and raw artifacts](benchmarks/results/MANIFEST.md) are retained verbatim.

## What's inside

### Wire protocol
- One UDP datagram = one packet: **24-byte header** + `0..1428` bytes payload, serialized field-by-field in network byte order (no `memcpy` of structs, no `#pragma pack`).
- Header: magic `0x4A4C` ("JL"), version, flags, 64-bit session ID, 32-bit sequence, 64-bit monotonic transmit timestamp.
- Strict, ordered validation (`short → oversized → magic → version → flags → zero session → payload size`) feeding explicit invalid-packet counters.
- Wrap-safe sequence arithmetic on `uint32_t` with half-range tie rules and a bounded duplicate/reorder tracker.

### Impairment engine
- Seeded keyed RNG and a planner that decides loss, bursts, delay, jitter, and reorder pairs **before** the send point, using relative offsets so plans are epoch-independent.
- Probabilities stored as exact basis points; units parsed and validated once at the CLI boundary.
- Sender pacing via a due min-heap; lateness measured at the actual send point.

### Jitter buffer
- Pure, clock-injected anchor/deadline state machine: exact-deadline ordering, late drops, expiry, overflow, and bounded capacity.
- `admitted = unique_arrivals − admission_drops`; every dropped packet is accounted for in exactly one bucket.

### Metrics & reporting
- Nearest-rank latency percentiles, fixed-point RFC 3550–style smoothed jitter, throughput, buffer occupancy, and delivery/loss ratios.
- Canonical JSON with schema/model versions, a `config` block, and an `environment` block (compiler, build type, sanitizer flags).
- CSV export, aligned table renderer, and `report --compare` for two compatible saved reports — no re-run required.

### CLI & lifecycle
- Commands: `benchmark`, `sender`, `receiver`, `report`; strict loopback-only IPv4 validation (`127.0.0.0/8`).
- Output-path collision checks, atomic report writes, stderr-only errors, documented exit-code precedence (`0` success, `1` usage, `2` runtime/I/O, `3` integrity/incomplete, `130`/`143` signal).
- `SIGINT`/`SIGTERM` consumed synchronously via `sigwait`/`sigtimedwait`; runs drain queues, join threads, and still emit an `aborted` JSON report where applicable.

## Verification & evidence

Every gate was run against the final tree; observed outputs are recorded in [`docs/PROGRESS.md`](docs/PROGRESS.md).

| Gate | Result |
|---|---|
| Debug CTest (`ctest --output-on-failure`) | **99 passed, 1 opt-in skipped, 0 failed** — 100 tests / 11 suites, 30.86 s |
| Clean-room default (Release) build + CTest | **100 total**, 99 passed + 1 skipped, 0 warnings, 35.11 s |
| ASan + LSan + UBSan (`-fno-sanitize-recover=all`) | **100 total**, 99 passed + 1 skipped, 38.47 s |
| TSan (`setarch -R`, full suite) | **99 passed + 1 skipped**, **0 warnings**, 34.2 s |
| CLI end-to-end contract checks | **12/12** groups passed (help/version, errors, exit codes, signals, imports/exports, compare) |
| Release benchmark matrix | **21 runs, rc 0**, every JSON re-validated, reproducibility pair identical |
| Live demo (`benchmarks/demo.sh`) | 15 s × 3 runs, rc 0, compare rendered, reproducibility check passed |
| Opt-in soak (`Loopback.LongRunOptIn`) | **120 s** total (60 s raw + 60 s buffered), rc 0 |
| Markdown link scan | 0 broken relative links |

> **Note on TSan:** this kernel needs `setarch $(uname -m) -R` for ThreadSanitizer's address-space layout. The exact command is in [`docs/PROGRESS.md`](docs/PROGRESS.md).

## Quick start

Requirements: Linux, CMake ≥ 3.20, Ninja, a C++17 compiler, and Python 3 (benchmark scripts only). GoogleTest is resolved via `find_package` with a pinned FetchContent fallback (v1.14.0), so no system install is needed.

```sh
# 1. Build out of tree (Release is recommended; tests run in any build type)
cmake -S . -B /tmp/jitterlab-build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/jitterlab-build

# 2. Run the test suite
ctest --test-dir /tmp/jitterlab-build --output-on-failure

# 3. Run a seeded benchmark with sender-side impairment
BIN=/tmp/jitterlab-build/jitterlab
"$BIN" benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --json-out /tmp/jitterlab-raw.json --csv-out /tmp/jitterlab-raw.csv

# 4. Same traffic + impairment, with an anchor-based 40 ms playout buffer
"$BIN" benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --playout-delay 40 --json-out /tmp/jitterlab-buffered.json

# 5. Render and compare saved reports (no re-run)
"$BIN" report --input /tmp/jitterlab-buffered.json
"$BIN" report --input /tmp/jitterlab-buffered.json --compare /tmp/jitterlab-raw.json

# 6. Standalone sender / receiver over a real bound UDP port
"$BIN" receiver --port 19000 --duration 5 --playout-delay 40 --rate 200 &
"$BIN" sender  --port 19000 --rate 200 --duration 2 --loss 2 --seed 7
```

Every option, default, range, and exit code is specified in [`docs/CLI.md`](docs/CLI.md). `jitterlab --version`, `jitterlab --help`, and `jitterlab <command> --help` are always available.

### Benchmarks & demo

```sh
# 21-run OFAT matrix (baseline, loss/jitter/reorder/burst, rate, payload, playout, capacity, repro)
benchmarks/run_matrix.sh

# 15 s × 3 live demo (raw, buffered, repeat, report + compare)
benchmarks/demo.sh

# Opt-in long-run bounded-memory check
benchmarks/soak.sh
```

Scripts write generated artifacts under `/tmp/jitterlab-results` by default and copy only verified, curated evidence into [`benchmarks/results/`](benchmarks/results/MANIFEST.md). See [`benchmarks/README.md`](benchmarks/README.md).

## Project layout

```text
jitterlab/
├── assets/logo.svg            # brand mark (this README)
├── CMakeLists.txt             # explicit source lists, sanitizer switches, pinned GTest fallback
├── cmake/Sanitizers.cmake
├── include/jitterlab/         # public interfaces
│   ├── protocol.hpp           # 24-byte header, encode/decode/validate, wrap-safe seq math
│   ├── clock.hpp              # injectable clock + deadline helpers
│   ├── transport.hpp          # send/recv/wait seam (fake transport for tests)
│   ├── impairment.hpp         # keyed RNG, planner, due-order
│   ├── jitter_buffer.hpp      # pure anchor/deadline state machine
│   ├── metrics.hpp            # pure percentile/jitter/throughput/occupancy math
│   ├── report.hpp             # canonical model, JSON, CSV, table, compare
│   ├── runtime.hpp            # bounded queues, worker loops, topologies
│   └── cli.hpp                # parsing + command dispatch
├── src/                       # implementations + main.cpp
├── tests/                     # 100 GoogleTest cases + fake clock/transport
├── benchmarks/                # matrix, demo, soak scripts + curated results/
├── docs/                      # PRD, architecture, protocol, CLI, testing, ADRs, progress board
├── AGENTS.md                  # AI-agent operating contract used to build the project
└── README.md
```

## Design principles

1. **Simulated ≠ measured.** Configured impairment and wire observations are separate, labelled fields. Nothing labels a simulated drop as network loss.
2. **Pure core, imperative shell.** Protocol math, impairment planning, buffer state, and metrics are deterministic and testable without sockets or sleeps; socket/thread code sits at the edges.
3. **Validate at the boundary.** Every flag, range, path, and packet header is rejected loudly with a specific counter or exit code — never silently coerced.
4. **Fail closed.** A run that cannot prove its own accounting completes as `INCOMPLETE`/integrity error, not as a success.
5. **Smallest change that satisfies the contract.** No speculative frameworks; the repo's decisions are captured as ADRs in [`docs/DECISIONS.md`](docs/DECISIONS.md).

## Limits & non-goals

Good engineering includes saying what a thing is *not*:

- **Not an RTP stack**, guaranteed-delivery transport, recovery mechanism, or congestion controller.
- Loopback IPv4 only (`127.0.0.0/8`); IPv6 and non-loopback hosts are rejected by design.
- No live dashboard; reports are static canonical artifacts by design.
- A jitter buffer trades latency for ordering — the project measures that trade-off rather than claiming a win.
- Root-only packet capture (`docs/CAPTURE.md`) is a documented walkthrough and was not executed here; Valgrind and tshark were unavailable, so ASan/UBSan/TSan cover memory/UB/race checking.
- Deferred items are tracked explicitly: run-level watchdog/drain deadline and per-report invocation metadata (ADR-017).

## Documentation map

| Document | What it answers |
|---|---|
| [`docs/PRD.md`](docs/PRD.md) | Canonical product requirements |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Modules, threads, queues, lifecycle, invariants |
| [`docs/PROTOCOL.md`](docs/PROTOCOL.md) | 24-byte wire format, validation order, sequence arithmetic |
| [`docs/IMPAIRMENT.md`](docs/IMPAIRMENT.md) | Seeded loss/burst/delay/jitter/reorder model |
| [`docs/METRICS_AND_REPORTS.md`](docs/METRICS_AND_REPORTS.md) | Metric definitions, JSON/CSV schema, compare rules |
| [`docs/CLI.md`](docs/CLI.md) | Commands, flags, defaults, exit codes |
| [`docs/TESTING.md`](docs/TESTING.md) | Verification matrix and evidence standards |
| [`docs/DECISIONS.md`](docs/DECISIONS.md) | Accepted ADRs and trade-offs |
| [`docs/ORCHESTRATION.md`](docs/ORCHESTRATION.md) | Parallel-agent workflow and ownership |
| [`docs/PROGRESS.md`](docs/PROGRESS.md) | Live progress board, claims, evidence log |
| [`AGENTS.md`](AGENTS.md) | Agent operating contract (read order, verification loop) |

## About

Built by **[Aman Ali](https://github.com/aman-ali07)** — I like systems work where correctness is observable: byte-level protocols, concurrency, deterministic simulation, and measurements you can reproduce.

If you're hiring for C++ systems, networking, or developer-tooling roles, the most interesting parts to poke at are [`src/runtime.cpp`](src/runtime.cpp), [`src/jitter_buffer.cpp`](src/jitter_buffer.cpp), [`src/impairment.cpp`](src/impairment.cpp), and the evidence trail in [`docs/PROGRESS.md`](docs/PROGRESS.md).
