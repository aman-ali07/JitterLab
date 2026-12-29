# JitterLab

**JitterLab** is a C++17 / Linux UDP network diagnostics engine for studying how real-time traffic behaves under loss, delay, jitter, reordering, and burst loss.

The implementation follows the specification and AI-orchestration pack under [`docs/`](docs/ROADMAP.md).

> The project was renamed to **JitterLab** before implementation began. All docs, the CLI (`jitterlab`), namespace, and targets use the new name.

## What JitterLab provides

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
| Local skills | Installed — [`.opencode/skills/karpathy-guidelines/`](.opencode/skills/karpathy-guidelines/SKILL.md) (vendored, pinned) |
| C++17 engine, UDP runtime, CLI | Implemented under `include/jitterlab/`, `src/`, `tests/` |
| Build and tests | Clean out-of-tree CMake/Ninja build with GoogleTest; 100 tests (99 passed, 1 opt-in skip). Full ASan/UBSan and TSan suites also green (99 passed, 1 skip each); see [`docs/PROGRESS.md`](docs/PROGRESS.md) |
| Benchmarks / demo | Executed on a Release build: 21-run matrix and 15 s × 3 live demo; curated verified artifacts in [`benchmarks/results/`](benchmarks/results/MANIFEST.md), raw outputs under `/tmp/opencode/` |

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
├── .opencode/
│   └── skills/
│       └── karpathy-guidelines/  # vendored local skill: SKILL.md, EXAMPLES.md, SOURCE.md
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
    ├── AUDIT_REPORT.md           # Historical pre-implementation audit snapshot (not live status)
    ├── CAPTURE.md                # Optional root-only packet capture walkthrough
    └── PROGRESS.md               # Live board: state, claims, blockers, evidence log
```

## Layout

```text
jitterlab/
├── .opencode/skills/       # project-local agent skills (auto-discovered by OpenCode)
├── CMakeLists.txt
├── cmake/                  # sanitizer helpers
├── include/jitterlab/      # public headers (protocol, clock, transport, impairment, buffer, metrics, report, runtime, cli)
├── src/                    # implementations + main.cpp
├── tests/                  # GoogleTest suites + fake clock/transport
├── benchmarks/             # common.sh, demo.sh, run_matrix.sh, soak.sh, README.md (real executions only)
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

## Build and test

Build out of tree under `/tmp/opencode` (do not put build artifacts in the repository).

Debug test build:

```sh
cmake -S /home/aman/projects/jitterlab \
      -B /tmp/opencode/jitterlab-build \
      -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/opencode/jitterlab-build
ctest --test-dir /tmp/opencode/jitterlab-build --output-on-failure
```

Release build for benchmarks, demo, and matrix runs:

```sh
cmake -S /home/aman/projects/jitterlab \
      -B /tmp/opencode/jitterlab-build-release \
      -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/jitterlab-build-release
```

GoogleTest is resolved with `find_package(GTest CONFIG QUIET)` and falls back to a pinned
FetchContent v1.14.0 archive when no system package is present.

Sanitizer builds use separate out-of-tree directories under `/tmp/opencode`:

```sh
cmake -S /home/aman/projects/jitterlab -B /tmp/opencode/jitterlab-build-asan -G Ninja \
      -DCMAKE_BUILD_TYPE=Debug -DJITTERLAB_SANITIZE=address,undefined
cmake --build /tmp/opencode/jitterlab-build-asan
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir /tmp/opencode/jitterlab-build-asan --output-on-failure

cmake -S /home/aman/projects/jitterlab -B /tmp/opencode/jitterlab-build-tsan -G Ninja \
      -DCMAKE_BUILD_TYPE=Debug -DJITTERLAB_SANITIZE=thread
cmake --build /tmp/opencode/jitterlab-build-tsan
# Container ASLR mapping may require setarch for TSan; direct binary run:
setarch $(uname -m) -R /tmp/opencode/jitterlab-build-tsan/jitterlab_tests \
  --gtest_filter='Loopback.*:Runtime.*'
```

## Quick usage

All commands operate on real IPv4 loopback UDP sockets (or saved canonical reports, for
`report`). Host/bind accept loopback IPv4 literals only (`127.0.0.0/8`). Use `jitterlab --version`,
`jitterlab --help`, and `jitterlab <command> --help` for version and per-command options; see
[`docs/CLI.md`](docs/CLI.md) for every option, default, range, and exit code.

```sh
BIN=/tmp/opencode/jitterlab-build-release/jitterlab
"$BIN" --version
"$BIN" benchmark --help

# Seeded benchmark with sender-side impairment; writes canonical JSON and optionally CSV
"$BIN" benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --json-out /tmp/opencode/raw.json --csv-out /tmp/opencode/raw.csv

# Buffered playout candidate with the same traffic/impairment/seed
"$BIN" benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --playout-delay 40 --json-out /tmp/opencode/buffered.json

# Render and compare saved reports (no re-run)
"$BIN" report --input /tmp/opencode/buffered.json
"$BIN" report --input /tmp/opencode/buffered.json --compare /tmp/opencode/raw.json

# Standalone sender/receiver use a real bound UDP port
"$BIN" receiver --port 19000 --duration 5 --playout-delay 40 --rate 200
"$BIN" sender --port 19000 --rate 200 --duration 2 --loss 2 --seed 7
```

A raw report measures what the network delivered; the buffered topology adds anchor-based
playout, which can trade added latency and late/expired drops for ordering. Buffering is not
universally better. Every reported value comes from the recorded run; configured impairment is
simulated at the sender before `sendto` and is labelled as such in reports.

## Benchmarks, demo, and evidence

```sh
# Raw generated outputs go under /tmp/opencode; curated verified copies live in benchmarks/results/
JITTERLAB_BIN=/tmp/opencode/jitterlab-build-release/jitterlab \
JITTERLAB_RESULTS_DIR=/tmp/opencode/jitterlab-results \
  benchmarks/run_matrix.sh

# Live demo: 15 s per run (raw, buffered, raw repeat, ~45-50 s total, fits 60-90 s)
JITTERLAB_BUILD_DIR=/tmp/opencode/jitterlab-build-release benchmarks/demo.sh

# Optional longer soak run (not part of ctest)
benchmarks/soak.sh
```

`benchmarks/results/` holds curated, verified artifacts (JSON/CSV/tables, commands, environment);
raw generated outputs go to `/tmp/opencode/jitterlab-results` unless `JITTERLAB_RESULTS_DIR` is set.
See [`benchmarks/README.md`](benchmarks/README.md) for matrix coverage and artifact layout.
Verification claims and observed command/test outputs live in
[`docs/PROGRESS.md`](docs/PROGRESS.md), with required coverage in
[`docs/TESTING.md`](docs/TESTING.md).

## AI orchestration setup

- Open OpenCode with `/home/aman/projects/jitterlab` as the project/workspace directory so project-local skills and `AGENTS.md` are in scope.
- The **Karpathy guidelines** skill is vendored at `.opencode/skills/karpathy-guidelines/SKILL.md` and is available by ID `karpathy-guidelines`. It is copied verbatim from [`multica-ai/andrej-karpathy-skills`](https://github.com/multica-ai/andrej-karpathy-skills) at commit `2c606141936f1eeef17fa3043a72095b4765b9c2`; see `.opencode/skills/karpathy-guidelines/SOURCE.md` for provenance and checksums.
- `jitterlab/.opencode/skills` takes precedence over a global skill with the same ID when working in this project.

## Source-of-truth order

1. [`docs/PRD.md`](docs/PRD.md) — the product requirements. Never contradict it.
2. Accepted ADRs in [`docs/DECISIONS.md`](docs/DECISIONS.md) — binding resolutions of PRD ambiguities.
3. Domain specs: `PROTOCOL`, `IMPAIRMENT`, `METRICS_AND_REPORTS`, `ARCHITECTURE`, `CLI`.
4. [`docs/ROADMAP.md`](docs/ROADMAP.md) and [`docs/PROGRESS.md`](docs/PROGRESS.md) — what to do now and what is already done.

If two documents conflict, stop and record an ADR proposal; do not silently pick one.
