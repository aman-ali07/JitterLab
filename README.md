<div align="center">

<img src="assets/logo.svg" alt="JitterLab — UDP impairment and jitter diagnostics" width="760">

### A C++17 / Linux UDP diagnostics engine that reproduces network impairment, measures it honestly, and proves it with evidence.

<br>

[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus&logoColor=white)](https://isocpp.org/)
[![Platform](https://img.shields.io/badge/platform-Linux%20%C2%B7%20POSIX%20UDP-0B1220?style=flat-square&logo=linux&logoColor=white)](#quick-start)
[![Tests](https://img.shields.io/badge/tests-GoogleTest%20suites-22D3EE?style=flat-square)](#verification--evidence)
[![Sanitizers](https://img.shields.io/badge/gates-Debug%20%C2%B7%20ASan%2FUBSan%20%C2%B7%20TSan-22D3EE?style=flat-square)](#verification--evidence)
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
| **Verified three ways** | GoogleTest catalog, Debug/ASan/UBSan/TSan verification gates, and a benchmark matrix + demo + opt-in soak toolkit; observed results are recorded in [`docs/PROGRESS.md`](docs/PROGRESS.md). |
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

Release build, seed `20261229`, 1000 pps, 256 B payload, 5 s. Observed v1 synthesis runs from the verified bundle in [`benchmarks/results/v1/`](benchmarks/results/v1/manifest.json); see [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md) for the full matrix and provenance.

| Metric | Baseline `raw` | Impaired + `buffered` (40 ms playout) |
|---|---:|---:|
| Offered packets | 5,000 | 5,000 |
| Planned loss drops / reorder pairs | 0 / 0 | 256 / 224 |
| Sent OK | 5,000 | 4,744 |
| Delivered | 5,000 | 4,744 |
| Expired / missing | 0 | 256 |
| Out-of-order arrivals | 0 | 3,356 |
| Delivered out of order | 0 | 0 |
| Ordered delivery ratio | 1.000000 | 1.000000 |
| Delivery latency p50 | 0.074 ms | 44.096 ms |
| Delivery latency p99 | 0.460 ms | 44.165 ms |
| RFC 3550–style smoothed jitter (wire) | 0.037 ms | 6.245 ms |
| Buffer occupancy peak | — | 40 packets |
| Offered loss ratio | 0.000000 | 0.051200 |
| Result | `COMPLETE` | `COMPLETE` |

Impairment scenario for the buffered column: **5% loss, 20 ms jitter, 10% reorder, 40 ms playout delay**.
Adding a playout buffer buys ordering and steadier delivery at the cost of ~44 ms of latency — it is a trade-off, not a free win. The baseline and reproducibility runs share identical config and planned counts; [commands and raw artifacts](benchmarks/results/MANIFEST.md) are retained verbatim.

## What's inside

### Wire protocol
- One UDP datagram = one packet: **24-byte header** + `0..1428` bytes payload, serialized field-by-field in network byte order (no `memcpy` of structs, no `#pragma pack`).
- Header: magic `0x4A4C` ("JL"), version, flags, 64-bit session ID, 32-bit sequence, 64-bit monotonic transmit timestamp.
- Strict, ordered validation (`short → oversized → magic → version → flags → payload size → foreign session`) feeding explicit counters. A zero packet session is `foreign_session` and is never latched; `invalid_total` covers only the six structural categories.
- Wrap-safe sequence arithmetic on `uint32_t` with half-range tie rules, a fixed `2^24` tracking window, benchmark valid range `[0, N)` (out-of-range sequences are stale), stale-before-duplicate classification, and gap-fill-behind-highest `out_of_order` accounting.

### Impairment engine
- Seeded keyed RNG and a planner that decides loss, bursts, delay, jitter, and reorder pairs **before** the send point, using relative offsets so plans are epoch-independent.
- Reorder planning reports both `traffic.planned_reorder_eligible_pairs` (eligible survivor pairs) and `traffic.planned_reorder_pairs` (triggered pairs), carried into report validation.
- Probabilities stored as exact basis points; units parsed and validated once at the CLI boundary.
- Sender pacing via a due min-heap; lateness measured at the actual send point and clamped at zero, with the denominator including failed sends.

### Jitter buffer
- Pure, clock-injected anchor/deadline state machine: half-open initial anchor window, deadline-before-arrival tie handling, late drops, expiry, overflow, and bounded capacity.
- Benchmark expiry is bounded by the known offered end; standalone expiry is bounded by the observed frontier and never invents trailing missing sequences.
- `expired_missing` is a buffer view and is never added to wire `lost`; occupancy mean covers first admission through the emptying release (null if no admission or residual occupancy).
- `admitted = unique_arrivals − admission_drops`; every dropped packet is accounted for in exactly one bucket.

### Metrics & reporting
- Exact rational six-decimal formatting (round half away from zero, never `-0.000000`), nearest-rank latency percentiles, fixed-point RFC 3550–style smoothed jitter, throughput including drained packets, buffer occupancy, and delivery/loss ratios.
- Delivery observability adds `delivery.delivered_out_of_order` (raw matches `receiver.out_of_order`, buffered is `0`) and `delivery.ordered_delivery_ratio = (delivered − delivered_out_of_order) / delivered` (null when `delivered == 0`).
- Canonical JSON schema v1 with fixed key order and strict bounded parsing (1 MiB, depth 64, 4096-byte strings, 64-byte number tokens, 32 members, 64 elements; strict UTF-8; no BOM/duplicates/unknown/missing/trailing; decimal lexemes exact multiples of `0.000001`; parser and validator split). Schema v1 adds exactly `traffic.planned_reorder_eligible_pairs`, `traffic.planned_reorder_pairs`, `delivery.delivered_out_of_order`, `delivery.ordered_delivery_ratio`; it has no top-level `environment` block, no `receiver.invalid_session`, and no `completeness.percentiles_valid` (`latency.percentiles_valid` is the single authority).
- CSV export: unique header, delivery column `delivery_buffer_overflow_dropped` (buffer block keeps `buffer_overflow_dropped`), lowercase booleans, empty nulls, fixed 6 decimals. Table output is ASCII `<= 79` columns.
- `report --compare` renders baseline (`--compare`) to candidate (`--input`) with 30 deltas (candidate − baseline): the previously defined keys plus `admission_drops`, `delivered_out_of_order`, and `ordered_delivery_ratio`. Compatibility must match all method fields and planned loss/burst/reorder counts; evidence-grade comparison additionally requires matching manifest/binary/environment stable fields recorded outside the report. Incompatible comparisons exit 1 and emit no comparison JSON.

### CLI & lifecycle
- Commands: `benchmark`, `sender`, `receiver`, `report`; strict loopback-only IPv4 validation (`127.0.0.0/8`). Only long options are accepted: `--help`, `COMMAND --help`, and `--version` (no short aliases or `help` subcommand); duplicate options are rejected; `--session-id 0` is a usage error and `--session-id` is unavailable on `benchmark`.
- `--json-out` defaults to `results.json` in the current working directory; output-path collision checks, atomic writes, stderr-only errors, and documented exit precedence (usage `1` → read I/O `2` → schema/limits `3` → incomplete/inconsistent `3` → incompatible compare `1` → success `0`, plus `130`/`143` signal).
- Stdout is empty on any nonzero exit; the failure block appears only for `--format table`; JSON/CSV emit nothing on exit 3. Benchmark JSON is written for finalized runs (including aborted); CSV only for completed/clean runs.
- Orchestrator-owned `RunControl` and sockets: the signal handler only writes a lock-free flag (second signal `_exit(128 + sig)`; `SIGPIPE` ignored), waits are bounded `<= 5 ms` with `wake_all()`, a readiness barrier precedes the sender, joins are producer-first, and the first terminal cause wins.
- Derived deadlines: sender `max_due + 5 s`, receiver `500 ms` post-sender grace, jitter `last_deadline + 5 s`. Runs drain queues, join threads, and emit an `aborted` JSON report where applicable.

## Verification & evidence

Post-synthesis gates are defined in [`docs/TESTING.md`](docs/TESTING.md) §6/§8 and tracked in [`docs/PROGRESS.md`](docs/PROGRESS.md); the post-synthesis runs below are recorded there with exact command output.

| Gate (required) | State |
|---|---|
| Debug configure + build + CTest | Passed via `cmake --preset debug` / `cmake --build --preset debug` / `ctest --preset debug`: 115 tests, 114 passed + 1 opt-in skipped (48.75 s) |
| ASan/UBSan/LSan with `-fno-sanitize-recover=all` | Passed via `ctest --preset asan-ubsan`: 115 tests, 114 passed + 1 skipped (57.50 s), no sanitizer reports |
| TSan via `setarch "$(uname -m)" -R ctest --preset tsan` | Passed: 115 tests, 114 passed + 1 skipped (56.97 s), 0 ThreadSanitizer warnings |
| CLI end-to-end contract checks | Post-synthesis `Cli.*` and `Report.*` suites passed in Debug, ASan/UBSan, and TSan (see `docs/PROGRESS.md`) |
| Release benchmark matrix (21 runs) | Passed: 21 runs, every JSON re-validated, reproducibility pair identical; verified bundle published to `benchmarks/results/v1/` |
| Live demo (`benchmarks/demo.sh`) | Passed: 15 s × 3 runs, report + compare rendered, reproducibility check passed; see `docs/DEMO.md` |
| Opt-in soak (`Loopback.LongRunOptIn`, 60 s per topology) | Passed: 60 s raw + 60 s buffered, `Loopback.LongRunOptIn (121059 ms)`, 1 passed |
| Docs link scan | Passed: relative Markdown links verified (0 broken) |

> **Note on TSan:** this kernel needs `setarch "$(uname -m)" -R` for ThreadSanitizer's address-space layout. The exact gate commands are in [`docs/TESTING.md`](docs/TESTING.md) §6.

## Quick start

Requirements: Linux, CMake ≥ 3.20, Ninja, a C++17 compiler, and Python 3 (benchmark scripts only). GoogleTest is resolved via `find_package` with a pinned FetchContent fallback (v1.14.0), so no system install is needed.

```sh
# 1. Build out of tree under /tmp/opencode using the verification presets
#    (debug for tests; see the release build in benchmarks)
cmake --preset debug
cmake --build --preset debug

# 2. Run the test suite
ctest --preset debug

# 3. Run a seeded benchmark with sender-side impairment
BIN=/tmp/opencode/jitterlab-build/jitterlab
"$BIN" benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --json-out /tmp/opencode/jitterlab-raw.json --csv-out /tmp/opencode/jitterlab-raw.csv

# 4. Same traffic + impairment, with an anchor-based 40 ms playout buffer
"$BIN" benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --playout-delay 40 --json-out /tmp/opencode/jitterlab-buffered.json

# 5. Render and compare saved reports (no re-run)
#    deltas are candidate (--input) minus baseline (--compare)
"$BIN" report --input /tmp/opencode/jitterlab-buffered.json
"$BIN" report --input /tmp/opencode/jitterlab-buffered.json \
  --compare /tmp/opencode/jitterlab-raw.json

# 6. Standalone sender / receiver over a real bound UDP port
"$BIN" receiver --port 19000 --duration 5 --playout-delay 40 --rate 200 &
"$BIN" sender  --port 19000 --rate 200 --duration 2 --loss 2 --seed 7
```

Omitting `--json-out` writes `results.json` in the current working directory. Every option, default, range, and exit code is specified in [`docs/CLI.md`](docs/CLI.md). `jitterlab --version`, `jitterlab --help`, and `jitterlab <command> --help` are always available; short option aliases are not accepted. The M0 gate uses `CMakePresets.json` presets `debug`, `asan-ubsan`, and `tsan`; the sanitizer build commands are in [`docs/TESTING.md`](docs/TESTING.md) §6.

### Benchmarks & demo

```sh
# 21-run OFAT matrix (baseline, loss/jitter/reorder/burst, rate, payload, playout, capacity, repro)
benchmarks/run_matrix.sh

# 15 s × 3 live demo (raw, buffered, repeat, report + compare)
benchmarks/demo.sh

# Opt-in long-run bounded-memory check
benchmarks/soak.sh
```

Scripts write generated artifacts under `/tmp/opencode/jitterlab-results` by default and copy only verified, curated evidence into [`benchmarks/results/`](benchmarks/results/MANIFEST.md). See [`benchmarks/README.md`](benchmarks/README.md).

## Project layout

```text
jitterlab/
├── assets/logo.svg            # brand mark (this README)
├── CMakeLists.txt             # explicit source lists, sanitizer switches, pinned GTest fallback
├── CMakePresets.json          # debug / asan-ubsan / tsan verification presets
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
├── tests/                     # GoogleTest suites + fake clock/transport/wait seam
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
- Evidence-grade PRD §10 non-goal boundaries are recorded in [`docs/NON_GOALS.md`](docs/NON_GOALS.md).
- Per-report invocation metadata is deferred per ADR-017; run-level waits use derived deadlines (sender `max_due + 5 s`, receiver `500 ms` post-sender grace, jitter `last_deadline + 5 s`) rather than unbounded drains.

## Documentation map

| Document | What it answers |
|---|---|
| [`docs/PRD.md`](docs/PRD.md) | Canonical product requirements |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Modules, threads, queues, lifecycle, invariants |
| [`docs/PROTOCOL.md`](docs/PROTOCOL.md) | 24-byte wire format, validation order, sequence arithmetic |
| [`docs/IMPAIRMENT.md`](docs/IMPAIRMENT.md) | Seeded loss/burst/delay/jitter/reorder model |
| [`docs/METRICS_AND_REPORTS.md`](docs/METRICS_AND_REPORTS.md) | Metric definitions, JSON/CSV schema, compare rules |
| [`docs/CLI.md`](docs/CLI.md) | Commands, flags, defaults, exit codes |
| [`docs/TESTING.md`](docs/TESTING.md) | Verification matrix, post-synthesis gates, evidence standards |
| [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md) | Measured matrix results, raw vs buffered trade-off, reproducibility |
| [`docs/DEMO.md`](docs/DEMO.md) | Live demo command, scenario, and observed transcript highlights |
| [`docs/NON_GOALS.md`](docs/NON_GOALS.md) | PRD §10 non-goal boundary evidence |
| [`docs/DECISIONS.md`](docs/DECISIONS.md) | Accepted ADRs and trade-offs |
| [`docs/ORCHESTRATION.md`](docs/ORCHESTRATION.md) | Parallel-agent workflow and ownership |
| [`docs/PROGRESS.md`](docs/PROGRESS.md) | Live progress board, claims, evidence log |
| [`AGENTS.md`](AGENTS.md) | Agent operating contract (read order, verification loop) |

## About

Built by **[Aman Ali](https://github.com/aman-ali07)** — I like systems work where correctness is observable: byte-level protocols, concurrency, deterministic simulation, and measurements you can reproduce.

If you're hiring for C++ systems, networking, or developer-tooling roles, the most interesting parts to poke at are [`src/runtime.cpp`](src/runtime.cpp), [`src/jitter_buffer.cpp`](src/jitter_buffer.cpp), [`src/impairment.cpp`](src/impairment.cpp), and the evidence trail in [`docs/PROGRESS.md`](docs/PROGRESS.md).
