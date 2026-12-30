<div align="center">

<img src="assets/logo.svg" alt="JitterLab — UDP impairment and jitter diagnostics" width="760">

### A C++17 / Linux UDP diagnostics engine that reproduces network impairment, measures it honestly, and proves it with evidence.

<br>

[![Release](https://img.shields.io/github/v/release/aman-ali07/JitterLab?style=flat-square&color=22D3EE)](https://github.com/aman-ali07/JitterLab/releases/tag/v1.0.0)
[![CI](https://github.com/aman-ali07/JitterLab/actions/workflows/ci.yml/badge.svg)](https://github.com/aman-ali07/JitterLab/actions/workflows/ci.yml)
[![Website](https://img.shields.io/badge/website-live-D9FF9A?style=flat-square)](https://aman-ali07.github.io/JitterLab/)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus&logoColor=white)](https://isocpp.org/)
[![Platform](https://img.shields.io/badge/platform-Linux%20%C2%B7%20POSIX%20UDP-0B1220?style=flat-square&logo=linux&logoColor=white)](#quick-start)
[![Tests](https://img.shields.io/badge/tests-115%20GoogleTest%20cases-22D3EE?style=flat-square)](#verification--evidence)
[![Sanitizers](https://img.shields.io/badge/gates-Debug%20%C2%B7%20ASan%2FUBSan%20%C2%B7%20TSan-22D3EE?style=flat-square)](#verification--evidence)
[![License](https://img.shields.io/badge/license-MIT-0B1220?style=flat-square)](LICENSE)

</div>

---

**JitterLab** sends real UDP packets over Linux loopback through a deterministic, seeded impairment model — packet loss, burst loss, delay, jitter, and reordering — then measures what actually arrives on the wire. It separates *configured* impairment from *observed* delivery, runs an anchor-based jitter buffer as a comparison topology, and writes canonical JSON/CSV reports that are validated by the same binary that produced them.

It is a small systems project with a large obsession: **every number in this repository came from a real execution.**

> **New here?** Start with the [Beginner's Guide](docs/BEGINNER_GUIDE.md) — plain-English instructions, a 15-second walkthrough, and definitions for every number in the output. No networking background needed.

> **At a glance:** 21k lines of C++17/CMake/tests · 115 GoogleTest cases · Debug + ASan/UBSan/LSan + TSan clean · 21-run reproducible benchmark matrix · 60 s soak · zero hand-entered results.

## Contents

- [Live website](https://aman-ali07.github.io/JitterLab/)
- [Why JitterLab](#why-jitterlab)
- [Install](#install)
- [Beginner's guide](docs/BEGINNER_GUIDE.md)
- [See it in action](#see-it-in-action)
- [How it works](#how-it-works)
- [Verification & evidence](#verification--evidence)
- [Sample benchmark results](#sample-benchmark-results)
- [Implementation notes](#implementation-notes)
- [Design principles](#design-principles)
- [Limits & non-goals](#limits--non-goals)
- [Project layout](#project-layout)
- [Documentation map](#documentation-map)
- [Contributing](#contributing)
- [License](#license)

## Why JitterLab

| | |
|---|---|
| **Real wire, not a simulation wrapper** | Sender and receiver talk through genuine `sendto`/`recvfrom` on IPv4 loopback sockets with a versioned, big-endian 24-byte packet format. |
| **Deterministic impairment** | Every loss, burst, delay, reorder, and jitter decision comes from a seeded basis-point planner — same seed, same plan, reproducible runs. |
| **Concurrency with clear ownership** | 3-thread (raw) and 4-thread (buffered) pipelines with single-writer state, bounded queues, and clean cancellation on `SIGINT`/`SIGTERM`. |
| **Honest measurement** | Simulated sender drops, wire-invalid traffic, buffer drops, and missing packets are tracked in separate fields. Reports fail closed (`exit 3`) if accounting identities don't hold. |
| **Verified three ways** | GoogleTest catalog, Debug/ASan/UBSan/TSan verification gates, and a benchmark matrix + demo + opt-in soak toolkit; observed results are recorded in [`docs/PROGRESS.md`](docs/PROGRESS.md). |
| **Built with an evidence-driven agent workflow** | Planned, implemented, audited, and verified against a repo-native contract (`AGENTS.md`), with parallel work lanes and recorded evidence — documented, not hand-waved. |

## Install

### Debian / Ubuntu package

```sh
curl -fL --connect-timeout 15 --retry 3 -O \
  https://github.com/aman-ali07/JitterLab/releases/download/v1.0.0/jitterlab_1.0.0_amd64.deb
sudo apt install ./jitterlab_1.0.0_amd64.deb
jitterlab --version
```

### Prebuilt binary tarball

```sh
curl -fL --connect-timeout 15 --retry 3 -O \
  https://github.com/aman-ali07/JitterLab/releases/download/v1.0.0/jitterlab-1.0.0-Linux-x86_64.tar.gz
tar -xzf jitterlab-1.0.0-Linux-x86_64.tar.gz
sudo install -m 0755 jitterlab-1.0.0-Linux-x86_64/bin/jitterlab /usr/local/bin/jitterlab
jitterlab --version
```

The release's `jitterlab-v1.0.0-evidence.tar.gz` is the **benchmark evidence bundle** (JSON/CSV
reports and docs), not an installer — extract it to inspect the published measurements.

### Build from source

Requirements: Linux, CMake ≥ 3.20, Ninja, a C++17 compiler, and Python 3 (benchmark scripts only). GoogleTest is resolved via `find_package` with a pinned FetchContent fallback (v1.14.0), so no system install is needed. Presets build out of tree under `/tmp/opencode`, keeping the repository clean.

```sh
git clone https://github.com/aman-ali07/JitterLab.git
cd JitterLab

# 1. Configure, build, and run the full test suite (Debug)
cmake --preset debug
cmake --build --preset debug
ctest --preset debug

# 2. Run a seeded benchmark with sender-side impairment
BIN=/tmp/opencode/jitterlab-build/jitterlab
"$BIN" benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --json-out /tmp/opencode/jitterlab-raw.json --csv-out /tmp/opencode/jitterlab-raw.csv

# 3. Same traffic + impairment, with an anchor-based 40 ms playout buffer
"$BIN" benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --playout-delay 40 --json-out /tmp/opencode/jitterlab-buffered.json

# 4. Render and compare saved reports (no re-run; delta = candidate − baseline)
"$BIN" report --input /tmp/opencode/jitterlab-buffered.json
"$BIN" report --input /tmp/opencode/jitterlab-buffered.json \
  --compare /tmp/opencode/jitterlab-raw.json

# 5. Standalone sender / receiver over a real bound UDP port
"$BIN" receiver --port 19000 --duration 5 --playout-delay 40 --rate 200 &
"$BIN" sender  --port 19000 --rate 200 --duration 2 --loss 2 --seed 7
```

Omitting `--json-out` writes `results.json` in the current working directory. Every option, default, range, and exit code is specified in [`docs/CLI.md`](docs/CLI.md). `jitterlab --version`, `jitterlab --help`, and `jitterlab <command> --help` are always available; short option aliases are not accepted.

### Build a package yourself

```sh
cmake -S . -B /tmp/opencode/jitterlab-build-pkg -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DJITTERLAB_BUILD_TESTS=OFF
cmake --build /tmp/opencode/jitterlab-build-pkg -j2
cd /tmp/opencode/jitterlab-build-pkg && cpack -G DEB && cpack -G TGZ
```

### Benchmarks & demo

```sh
# 21-run OFAT matrix (baseline, loss/jitter/reorder/burst, rate, payload, playout, capacity, repro)
benchmarks/run_matrix.sh

# 15 s × 3 live demo (raw, buffered, repeat, report + compare)
benchmarks/demo.sh

# Opt-in long-run bounded-memory check (default 10 s per topology;
# set JITTERLAB_LONG_RUN_DURATION=60 for the 60 s soak)
benchmarks/soak.sh
```

Scripts write generated artifacts under `/tmp/opencode/jitterlab-results` by default and publish only verified evidence into [`benchmarks/results/v1/`](benchmarks/results/v1/manifest.json). See [`benchmarks/README.md`](benchmarks/README.md).

## See it in action

`benchmarks/demo.sh` runs a real 15 s × 3 scenario at 1000 pps with 5% loss, 20 ms jitter, and 10% reorder — raw baseline, buffered candidate (40 ms playout), and a raw repeat.

Observed from the final demo run:

| Metric | Raw baseline | Buffered (40 ms playout) |
|---|---:|---:|
| Offered / planned loss / planned reorder pairs | 15,000 / 778 / 742 | 15,000 / 778 / 742 |
| Sent / delivered | 14,222 / 14,222 | 14,222 / 14,222 |
| Delivered out of order | 10,131 | **0** |
| Ordered delivery ratio | 0.287653 | **1.000000** |
| Delivery latency p50 / p99 | 10.308 / 20.059 ms | 44.061 / 44.134 ms |
| Buffer occupancy peak | — | 40 packets |
| Reproducibility (same seed) | identical config + planned counts | identical config + planned counts |

From the published v1 bundle, the actual `report --compare` output shows the trade-off the tool is built to expose — ordering restored at the cost of added latency:

```text
Metric                                Baseline       Candidate           Delta
------------------------------------------------------------------------------
delivered_out_of_order                    3356               0           -3356
delivery_p50_ns                       10296135        44095618        33799483
delivery_p99_ns                       20032981        44165096        24132115
ordered_delivery_ratio                0.292580        1.000000        0.707420
occupancy_peak_packets                    null              40            null
```

No precomputed numbers are used in the demo: the script generates, validates, renders, and compares the reports on every run. See [`docs/DEMO.md`](docs/DEMO.md) for the full scenario and provenance.

## How it works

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

- **Pure core, imperative shell.** Protocol math, impairment planning, buffer state, and metrics are deterministic and testable without sockets or sleeps; socket/thread code sits at the edges.
- **Single writer per mutable state.** Threads own their state; shared data crosses bounded queues or immutable snapshots. The orchestrator owns `RunControl` and sockets.
- **Bounded waits, clean shutdown.** Waits are `<= 5 ms` and woken via `wake_all()`; derived deadlines are sender `max_due + 5 s`, receiver `500 ms` post-sender grace, and jitter `last_deadline + 5 s`; first terminal cause wins.
- **Fail closed.** A run that cannot prove its own accounting completes as `INCOMPLETE`/integrity error, not as a success.

More detail: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) and [`docs/DECISIONS.md`](docs/DECISIONS.md) (accepted ADRs).

## Verification & evidence

Gates are defined in [`docs/TESTING.md`](docs/TESTING.md) and recorded with exact command output in [`docs/PROGRESS.md`](docs/PROGRESS.md).

| Gate | Observed result |
|---|---|
| Debug configure + build + CTest | `cmake --preset debug` / `cmake --build --preset debug` / `ctest --preset debug`: 115 tests, 114 passed + 1 opt-in skipped (48.75 s), 0 warnings |
| ASan/UBSan/LSan with `-fno-sanitize-recover=all` | `ctest --preset asan-ubsan`: 115 tests, 114 passed + 1 skipped (57.50 s), 0 sanitizer reports |
| TSan via `setarch "$(uname -m)" -R ctest --preset tsan` | 115 tests, 114 passed + 1 skipped (56.97 s), 0 ThreadSanitizer warnings |
| CLI end-to-end contract checks | `Cli.*` and `Report.*` suites passed in Debug, ASan/UBSan, and TSan |
| Release benchmark matrix (21 runs) | 21 runs, every JSON re-validated, reproducibility pair identical; bundle published to `benchmarks/results/v1/` with SHA-256 manifest |
| Live demo (`benchmarks/demo.sh`) | Exit 0; 15 s × 3 runs, report + compare rendered, reproducibility checked |
| Opt-in soak (`Loopback.LongRunOptIn`) | 60 s raw + 60 s buffered, `Loopback.LongRunOptIn (121059 ms)`, 1 passed |
| Docs link scan | Relative Markdown links verified (0 broken) |

> **Note on TSan:** this kernel needs `setarch "$(uname -m)" -R` for ThreadSanitizer's address-space layout. Exact gate commands are in [`docs/TESTING.md`](docs/TESTING.md).

### Evidence bundle

[`benchmarks/results/v1/`](benchmarks/results/v1/manifest.json) contains the published v1 evidence from the Release binary: `manifest.json` (SHA-256 bindings), `environment.json`, `commands.txt`, and 21 canonical JSON reports with CSV exports. Canonical reports contain no environment metadata (schema v1); provenance lives externally and is hash-bound. See [`benchmarks/results/MANIFEST.md`](benchmarks/results/MANIFEST.md) and [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md).

## Sample benchmark results

Release build, seed `20261229`, 1000 pps, 256 B payload, 5 s. Observed v1 synthesis runs from the verified bundle; see [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md) for the full 21-run matrix.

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

Impairment scenario for the buffered column: **5% loss, 20 ms jitter, 10% reorder, 40 ms playout delay**. Adding a playout buffer buys ordering and steadier delivery at the cost of ~44 ms of latency — it is a trade-off, not a free win. Baseline and reproducibility runs share identical config and planned counts; [commands and raw artifacts](benchmarks/results/MANIFEST.md) are retained verbatim.

## Implementation notes

<details>
<summary><strong>Wire protocol</strong></summary>

- One UDP datagram = one packet: **24-byte header** + `0..1428` bytes payload, serialized field-by-field in network byte order (no `memcpy` of structs, no `#pragma pack`).
- Header: magic `0x4A4C` ("JL"), version, flags, 64-bit session ID, 32-bit sequence, 64-bit monotonic transmit timestamp.
- Strict, ordered validation (`short → oversized → magic → version → flags → payload size → foreign session`) feeding explicit counters. A zero packet session is `foreign_session` and is never latched; `invalid_total` covers only the six structural categories.
- Wrap-safe sequence arithmetic on `uint32_t` with half-range tie rules, a fixed `2^24` tracking window, benchmark valid range `[0, N)` (out-of-range sequences are stale), stale-before-duplicate classification, and gap-fill-behind-highest `out_of_order` accounting.

</details>

<details>
<summary><strong>Impairment engine</strong></summary>

- Seeded keyed RNG and a planner that decides loss, bursts, delay, jitter, and reorder pairs **before** the send point, using relative offsets so plans are epoch-independent.
- Reorder planning reports both `traffic.planned_reorder_eligible_pairs` (eligible survivor pairs) and `traffic.planned_reorder_pairs` (triggered pairs), carried into report validation.
- Probabilities stored as exact basis points; units parsed and validated once at the CLI boundary.
- Sender pacing via a due min-heap; lateness measured at the actual send point and clamped at zero, with the denominator including failed sends.

</details>

<details>
<summary><strong>Jitter buffer</strong></summary>

- Pure, clock-injected anchor/deadline state machine: half-open initial anchor window, deadline-before-arrival tie handling, late drops, expiry, overflow, and bounded capacity.
- Benchmark expiry is bounded by the known offered end; standalone expiry is bounded by the observed frontier and never invents trailing missing sequences.
- `expired_missing` is a buffer view and is never added to wire `lost`; occupancy mean covers first admission through the emptying release (null if no admission or residual occupancy).
- `admitted = unique_arrivals − admission_drops`; every dropped packet is accounted for in exactly one bucket.

</details>

<details>
<summary><strong>Metrics & reporting</strong></summary>

- Exact rational six-decimal formatting (round half away from zero, never `-0.000000`), nearest-rank latency percentiles, fixed-point RFC 3550–style smoothed jitter, throughput including drained packets, buffer occupancy, and delivery/loss ratios.
- Delivery observability adds `delivery.delivered_out_of_order` (raw matches `receiver.out_of_order`, buffered is `0`) and `delivery.ordered_delivery_ratio = (delivered − delivered_out_of_order) / delivered` (null when `delivered == 0`).
- Canonical JSON schema v1 with fixed key order and strict bounded parsing (1 MiB, depth 64, 4096-byte strings, 64-byte number tokens, 32 members, 64 elements; strict UTF-8; no BOM/duplicates/unknown/missing/trailing; decimal lexemes exact multiples of `0.000001`; parser and validator split). Schema v1 adds exactly `traffic.planned_reorder_eligible_pairs`, `traffic.planned_reorder_pairs`, `delivery.delivered_out_of_order`, `delivery.ordered_delivery_ratio`; it has no top-level `environment` block, no `receiver.invalid_session`, and no `completeness.percentiles_valid` (`latency.percentiles_valid` is the single authority).
- CSV export: unique header, delivery column `delivery_buffer_overflow_dropped` (buffer block keeps `buffer_overflow_dropped`), lowercase booleans, empty nulls, fixed 6 decimals. Table output is ASCII `<= 79` columns.
- `report --compare` renders baseline (`--compare`) to candidate (`--input`) with 30 deltas (candidate − baseline): the previously defined keys plus `admission_drops`, `delivered_out_of_order`, and `ordered_delivery_ratio`. Compatibility must match all method fields and planned loss/burst/reorder counts; evidence-grade comparison additionally requires matching manifest/binary/environment stable fields recorded outside the report. Incompatible comparisons exit 1 and emit no comparison JSON.

</details>

<details>
<summary><strong>CLI & lifecycle</strong></summary>

- Commands: `benchmark`, `sender`, `receiver`, `report`; strict loopback-only IPv4 validation (`127.0.0.0/8`). Only long options are accepted: `--help`, `COMMAND --help`, and `--version` (no short aliases or `help` subcommand); duplicate options are rejected; `--session-id 0` is a usage error and `--session-id` is unavailable on `benchmark`.
- `--json-out` defaults to `results.json` in the current working directory; output-path collision checks, atomic writes, stderr-only errors, and documented exit precedence (usage `1` → read I/O `2` → schema/limits `3` → incomplete/inconsistent `3` → incompatible compare `1` → success `0`, plus `130`/`143` signal).
- Stdout is empty on any nonzero exit; the failure block appears only for `--format table`; JSON/CSV emit nothing on exit 3. Benchmark JSON is written for finalized runs (including aborted); CSV only for completed/clean runs.
- Orchestrator-owned `RunControl` and sockets: the signal handler only writes a lock-free flag (second signal `_exit(128 + sig)`; `SIGPIPE` ignored), waits are bounded `<= 5 ms` with `wake_all()`, a readiness barrier precedes the sender, joins are producer-first, and the first terminal cause wins.
- Derived deadlines: sender `max_due + 5 s`, receiver `500 ms` post-sender grace, jitter `last_deadline + 5 s`. Runs drain queues, join threads, and emit an `aborted` JSON report where applicable.

</details>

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
- Single-host loopback measurements do not claim physical-network loss, congestion, or jitter behavior.
- Root-only packet capture (`docs/CAPTURE.md`) is a documented walkthrough and was not executed here; Valgrind and tshark were unavailable, so ASan/UBSan/TSan cover memory/UB/race checking.
- Per-report invocation metadata is deferred per ADR-017; run-level waits use derived deadlines rather than unbounded drains.
- Evidence-grade PRD §10 non-goal boundaries are recorded in [`docs/NON_GOALS.md`](docs/NON_GOALS.md).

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
├── site/                      # single-page component explainer (Next.js static export)
├── docs/                      # PRD, architecture, protocol, CLI, testing, ADRs, progress board
├── AGENTS.md                  # AI-agent operating contract used to build the project
├── LICENSE                    # MIT
└── README.md
```

## Documentation map

| Document | What it answers |
|---|---|
| [`docs/PRD.md`](docs/PRD.md) | Canonical product requirements |
| [`docs/BEGINNER_GUIDE.md`](docs/BEGINNER_GUIDE.md) | Plain-English intro, first run, and glossary for non-specialists |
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

## Contributing

Contributions are welcome. Read [`CONTRIBUTING.md`](CONTRIBUTING.md) for setup,
test expectations, and scope rules, and [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md)
for community standards. Security reports go through
[`SECURITY.md`](SECURITY.md) (private GitHub advisory), not public issues.

## License

MIT — see [`LICENSE`](LICENSE).

## About

Built by **[Aman Ali](https://github.com/aman-ali07)** — I like systems work where correctness is observable: byte-level protocols, concurrency, deterministic simulation, and measurements you can reproduce.

If you're hiring for C++ systems, networking, or developer-tooling roles, the most interesting parts to poke at are [`src/runtime.cpp`](src/runtime.cpp), [`src/jitter_buffer.cpp`](src/jitter_buffer.cpp), [`src/impairment.cpp`](src/impairment.cpp), [`src/report.cpp`](src/report.cpp), and the evidence trail in [`docs/PROGRESS.md`](docs/PROGRESS.md).
