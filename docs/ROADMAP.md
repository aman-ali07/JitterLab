# JitterLab Roadmap and Milestones

Implementation roadmap from greenfield docs to a portfolio-ready v1. Each milestone ends with a hard verification gate. Status is tracked live in `docs/PROGRESS.md`.

Effort estimates are relative for one focused implementer: **S** ≈ half day, **M** ≈ 1–1.5 days, **L** ≈ 3 days. They are planning aids, not commitments.

## Planning artifacts (complete)

- [x] Run planning swarm and resolve architecture (see `DECISIONS.md`).
- [x] Rename project/PRD to JitterLab.
- [x] Create `AGENTS.md`, `README.md`, and domain/orchestration docs.
- [x] Remove `/tmp/opencode/resume` scratch data (~351 MB).
- [x] Record environment blockers and working agreements (`PROGRESS.md`).

## M0 — Skeleton (S)

Goal: a compiling C++17 project with test discovery and sanitizer switches, built outside `/home`.

- [ ] M0-T1: Create directory skeleton (`include/jitterlab`, `src`, `tests/support`, `benchmarks`) and `CMakeLists.txt` with `jitterlab_core` static lib, `jitterlab` executable, `jitterlab_tests`, C++17 (extensions off), `-Wall -Wextra -Wpedantic`, tests option ON.
- [ ] M0-T2: Add GoogleTest resolution: `find_package(GTest CONFIG QUIET)`, else pinned FetchContent fallback (v1.14.0, immutable tag/commit/hash as feasible); document which path was used in `PROGRESS.md`.
- [ ] M0-T3: Add `cmake/Sanitizers.cmake` supporting `-DJITTERLAB_SANITIZE=address,undefined` and `=thread`.
- [ ] M0-T4: Add one smoke test (fails before stub fix if practical) and register with `ctest`.
- [ ] M0-T5: Verify configure/build/test from empty `/tmp/opencode/jitterlab-build` and record output.

**Gate:** configure + build + `ctest` pass from a clean `/tmp` build dir under normal flags; no build artifacts under `/home`; sanitizer configure/build option at least compiles the smoke test.

## M1 — Pure core: protocol + metrics math (M)

Goal: wire format and metric formulas are proven without sockets.

- [ ] M1-T1: `protocol.hpp/.cpp` — constants, encode/decode, structural validation, session validation helpers, modular sequence compare/diff.
- [ ] M1-T2: Protocol tests — golden vector, round-trip boundary fields, malformed categories, payload bounds, wraparound ordering, duplicate/out-of-order/stale classification helpers.
- [ ] M1-T3: `metrics.hpp/.cpp` — nearest-rank percentiles, mean/min/max, jitter recurrence, ratio helpers, throughput helpers, occupancy math.
- [ ] M1-T4: Metrics tests — all hand-computed cases from `TESTING.md` §FR-05 (including empty/singleton, exact integer jitter, zero denominators).
- [ ] M1-T5: Freeze public headers used by later lanes and note signatures in `PROGRESS.md`.

**Gate:** protocol and metrics unit tests pass normal + ASan/UBSan; golden bytes match `PROTOCOL.md`; all expectations hand-computed.

## M2 — Impairment planner (M)

Goal: deterministic stimulus independent of threads/sockets.

- [ ] M2-T1: `impairment.hpp/.cpp` — SplitMix64 keyed `draw`, config parsing types/validation helpers, plan representation (drop kind, jitter offset, due_ns, selected reorder pairs).
- [ ] M2-T2: Implement loss → fixed bursts → jitter → survivor-pair reorder planning exactly per `IMPAIRMENT.md` §4–6.
- [ ] M2-T3: Tests — golden draws, purpose separation, 0/100% boundaries, exact burst runs, one-sided jitter, pair inversion at `J=0`, same-seed identical plan, invalid config rejection.
- [ ] M2-T4: Define deterministic plan summary fields/counts to be carried into report config/validation (no digest required in v1).

**Gate:** all M2 tests pass normal + sanitizers; replaying hand-derived seed cases matches exactly; changing settings does not perturb unrelated draws as specified.

## M3 — Jitter buffer (M)

Goal: bounded, anchor-scheduled playout proven with fake time.

- [ ] M3-T1: `jitter_buffer.hpp/.cpp` — bounded sequence-indexed storage, anchor window, per-sequence deadlines, release/expire/late/overflow, occupancy stats, drain for known range.
- [ ] M3-T2: Tests from `TESTING.md` §FR-04: swapped first pair, missing expiry, late, overflow/capacity, wraparound play order, occupancy, no giant-gap per-sequence loop, clean drain.
- [ ] M3-T3: Confirm standalone mode behavior (trailing missing sequences not invented; `--rate` required when buffered) in pure API.

**Gate:** fake-clock tests pass normal + ASan/UBSan; occupancy bound and disposition identities checked.

## M4 — Transport, runtime, loopback (L)

Goal: the real engine runs with real UDP and threads.

- [ ] M4-T1: `clock.hpp`, `transport.hpp`, `transport_udp.cpp` (RAII socket, nonblocking, poll, bind ephemeral, `getsockname`, send/recv error handling).
- [ ] M4-T2: Bounded queues + `ErrorSlot` + cancellation primitives.
- [ ] M4-T3: Sender runtime (offer scheduling, due min-heap, drain, lateness stats), receiver runtime (session latch, validation, tracking, raw/buffered output), jitter stage loop, collector (events/snapshots, checks, final Report model).
- [ ] M4-T4: Benchmark composition: bind first, start consumers before producer, sender drain, receiver grace window, producer-first join, finalize.
- [ ] M4-T5: Loopback tests — smoke, induced loss, induced reorder/delay, raw vs buffered topology, malformed separation, clean cancellation, accounting reconciliation.
- [ ] M4-T6: Run loopback suite under ASan/UBSan and TSan; fix all findings.

**Gate:** loopback tests pass normal + ASan/UBSan + TSan; thread counts reported correctly; no hangs; incomplete conditions set exit status through runtime API.

## M5 — CLI, reports, benchmark, compare (L)

Goal: every PRD command works end to end and outputs canonical reports.

- [ ] M5-T1: `report.hpp`, `report_json.cpp`, `report.cpp` — canonical writer, strict parser, table/CSV renderers, compare compatibility/deltas.
- [ ] M5-T2: `cli.hpp/.cpp`, `main.cpp` — parse/validate `sender`, `receiver`, `benchmark`, `report`; exit codes; signals.
- [ ] M5-T3: Wire benchmark JSON/CSV atomic writes; report validation rejects incomplete/inconsistent data.
- [ ] M5-T4: Tests — CLI table tests, JSON round-trip/canonical order, CSV vs JSON, compare compatibility, incomplete rendering, PRD commands in finite form, signals.
- [ ] M5-T5: Manual smoke run of all four PRD-style commands; keep generated artifacts under `/tmp` and log evidence.

**Gate:** CLI/report tests pass normal + sanitizers; all four commands work; generated JSON accepted by `report`; same-seed benchmark reproduces planned counts; incompatible compare rejected.

## M6 — Hardening, docs, benchmarks, demo (M)

Goal: meet PRD §11 deliverables and §9 success criteria with evidence.

- [ ] M6-T1: Full ASan/UBSan and TSan test suites green; record output.
- [ ] M6-T2: `benchmarks/run_matrix.sh` + run matrix (rates, payloads, capacities, raw vs buffered); save JSON/CSV + environment metadata under `benchmarks/results/` (generated only).
- [ ] M6-T3: Documentation audit: `docs/ARCHITECTURE.md` diagram matches code; `PROTOCOL.md` matches bytes; metrics definitions match implementation; README build/run commands verified; no stale legacy-name references.
- [ ] M6-T4: Optional Wireshark/tshark capture instructions and example header inspection (root-only manual step; not a test dependency).
- [ ] M6-T5: Create and record 60–90 s live demo: build already done, run benchmark raw + buffered with fixed seed, show `report` and compare, explain simulated impairment vs observed measurements. No precomputed numbers.
- [ ] M6-T6: Final accounting reconciliation + update `PROGRESS.md` evidence log and handoff.

**Gate:** success criteria §9.1–9.8 each have linked evidence; clean build/test from docs; demo is live; benchmark results are generated files from executed commands.

## PRD deliverables mapping

| PRD §11 deliverable | Where it lands | Milestone |
|---|---|---|
| Working C++ source code | `include/jitterlab`, `src` | M1–M5 |
| Automated tests | `tests/` + sanitizer runs | M1–M6 |
| Benchmark reports | `benchmarks/results/` generated by matrix/demo runs | M6 |
| Architecture diagram | `docs/ARCHITECTURE.md` (text diagram; optionally export later) | M0/M6 audit |
| Packet-format documentation | `docs/PROTOCOL.md` | Done (verify against code in M6) |
| Terminal demonstration | Demo script + live output in `docs/demo` or README | M6 |
| README with build/run instructions | `README.md` (verify commands in M6) | M0/M6 |
| 60–90 second recording | Demo recording referenced from README/PROGRESS (not yet created) | M6 |

## Immediate next five tasks

1. **M0-T1** — CMake skeleton + directory layout.
2. **M0-T2** — GTest resolution + smoke test.
3. **M1-T1** — `protocol.hpp/.cpp` (header + validation + sequence helpers).
4. **M1-T2** — Protocol tests with golden vector and wraparound cases.
5. **M2-T1** — `impairment.hpp` with keyed RNG contract and golden draws.

## Release criteria (v1 complete)

All boxes in M0–M6 checked, `PROGRESS.md` evidence log complete, no blocking checks, and PRD §9 success criteria each satisfied by recorded evidence. Deferred items in `ORCHESTRATION.md` §8 remain out of v1.
