# JitterLab

**JitterLab** is a C++17 / Linux UDP network diagnostics engine for studying how real-time traffic behaves under loss, delay, jitter, reordering, and burst loss.

It is a greenfield engineering project: the specification and AI-orchestration pack are complete, and implementation starts at milestone **M0** in [`docs/ROADMAP.md`](docs/ROADMAP.md).

> The project was renamed to **JitterLab** before implementation began. All docs, the CLI (`jitterlab`), namespace, and targets use the new name.

## What JitterLab will be

- A real **POSIX UDP sender and receiver** with a versioned, network-byte-order packet format.
- A deterministic **sender-side impairment simulator** for loss, fixed bursts, delay, jitter, and reordering.
- A bounded **jitter buffer** with anchor-based playout, expiry, late-packet, and overflow handling.
- A **metrics collector** for delivery, loss, latency percentiles, jitter, throughput, and buffer occupancy.
- A **benchmark CLI** producing canonical JSON/CSV from actual loopback UDP runs.
- **Evidence-backed verification**: deterministic unit tests, real loopback integration tests, sanitizer runs, and a reproducible benchmark matrix.

It is **not** an RTP implementation, a guaranteed-delivery system, a congestion-control algorithm, or a dashboard fed by simulated results. Every reported number must come from a real execution (PRD §10, §12).

## Current status

| Item | State |
|---|---|
| Specification | Complete — [`docs/PRD.md`](docs/PRD.md) |
| AI orchestration pack | Complete — start at [`AGENTS.md`](AGENTS.md) |
| C++ source, build, tests | Not started — first task is M0 in [`docs/ROADMAP.md`](docs/ROADMAP.md) |
| Benchmarks / demo | Not started |

## Read this first

| If you are… | Read, in order |
|---|---|
| An AI agent picking up work | [`AGENTS.md`](AGENTS.md) → [`docs/PROGRESS.md`](docs/PROGRESS.md) → task-specific doc |
| New to the project | This README → [`docs/PRD.md`](docs/PRD.md) → [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) |
| Coordinating multiple agents | [`docs/ORCHESTRATION.md`](docs/ORCHESTRATION.md) |
| Implementing protocol code | [`docs/PROTOCOL.md`](docs/PROTOCOL.md) |
| Implementing impairment or benchmarks | [`docs/IMPAIRMENT.md`](docs/IMPAIRMENT.md) |
| Implementing metrics, reports, or CLI | [`docs/METRICS_AND_REPORTS.md`](docs/METRICS_AND_REPORTS.md), [`docs/CLI.md`](docs/CLI.md) |
| Writing or reviewing tests | [`docs/TESTING.md`](docs/TESTING.md) |
| Checking why a design choice was made | [`docs/DECISIONS.md`](docs/DECISIONS.md) |

## Documentation map

```text
jitterlab/
├── AGENTS.md                     # Entry contract for every AI agent
├── README.md                     # This file
└── docs/
    ├── PRD.md                    # Canonical product requirements (JitterLab)
    ├── ARCHITECTURE.md           # Modules, threads, queues, lifecycle, invariants
    ├── PROTOCOL.md               # 24-byte wire format and validation rules
    ├── IMPAIRMENT.md             # Seeded loss/jitter/reorder/burst model
    ├── METRICS_AND_REPORTS.md    # Metric definitions, JSON/CSV schema, compare rules
    ├── CLI.md                    # Commands, flags, defaults, exit codes
    ├── TESTING.md                # Verification matrix and evidence standards
    ├── ROADMAP.md                # Milestones M0–M6 with acceptance gates
    ├── DECISIONS.md              # Accepted architecture decision records (ADRs)
    ├── ORCHESTRATION.md          # Parallel-agent playbook, ownership, handoffs
    └── PROGRESS.md               # Live board: state, claims, blockers, evidence log
```

## Target layout once implementation starts

```text
jitterlab/
├── CMakeLists.txt
├── cmake/                  # sanitizer helpers
├── include/jitterlab/      # public headers (protocol, clock, transport, impairment, buffer, metrics, report, runtime, cli)
├── src/                    # implementations + main.cpp
├── tests/                  # GoogleTest suites + fake clock/transport
├── benchmarks/             # matrix runner (real executions only)
├── docs/                   # this documentation pack
├── README.md
└── AGENTS.md
```

The PRD's suggested directory tree is indicative. [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) is the binding module layout; it consolidates tiny per-metric files so each module has one clear owner.

## Environment notes

Verified on this machine on 2026-12-29:

- Linux Mint 22.3, x86_64; `g++` 13.3.0, `clang++` 18.1.3, CMake 3.28.3, Ninja 1.11.1.
- **GoogleTest is not installed.** CMake must use `find_package(GTest)` first, then a pinned FetchContent fallback (see ADR-013).
- **`/home` is ~99% full (≈2 GB free).** Keep source under `/home/aman/projects/jitterlab`; build in `/tmp/opencode/jitterlab-build*`.
- Wireshark/tshark are absent and packet capture needs root. Automated tests must not depend on privileged capture.
- Valgrind is absent; use ASan/UBSan/TSan build variants.

Planned build commands once M0 exists:

```sh
cmake -S /home/aman/projects/jitterlab \
      -B /tmp/opencode/jitterlab-build \
      -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/opencode/jitterlab-build
ctest --test-dir /tmp/opencode/jitterlab-build --output-on-failure
```

## Source-of-truth order

1. [`docs/PRD.md`](docs/PRD.md) — the product requirements. Never contradict it.
2. Accepted ADRs in [`docs/DECISIONS.md`](docs/DECISIONS.md) — binding resolutions of PRD ambiguities.
3. Domain specs: `PROTOCOL`, `IMPAIRMENT`, `METRICS_AND_REPORTS`, `ARCHITECTURE`, `CLI`.
4. [`docs/ROADMAP.md`](docs/ROADMAP.md) and [`docs/PROGRESS.md`](docs/PROGRESS.md) — what to do now and what is already done.

If two documents conflict, stop and record an ADR proposal; do not silently pick one.
# JitterLab
