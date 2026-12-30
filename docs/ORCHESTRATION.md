# JitterLab AI Orchestration Playbook

This playbook defines how to run multiple AI agents on JitterLab without file collisions, contract drift, or fake progress. It complements `AGENTS.md` (per-agent contract) and `PROGRESS.md` (live board).

## 1. Principles

1. **Contract first, integration later.** Freeze shared headers/schemas before parallel lanes implement against them.
2. **One writer per file at a time.** Parallel agents work in disjoint directories/files. Shared files are edited by one named owner.
3. **Pure core, thin runtime.** Protocol, impairment, buffer, and metrics logic must be testable with fake clocks/inputs before threads and sockets are wired.
4. **Verifier ≠ author.** The agent that reviews/verifies a milestone is not the only agent who wrote it. Verification checks evidence, not intentions.
5. **Small batches, hard gates.** Finish and gate M1–M3 before serious runtime integration. Do not start CLI polish before the core is proven.
6. **Evidence ledger or it did not happen.** Every claim links to a command and observed result in `PROGRESS.md`.
7. **No speculative parallelism.** If two lanes need the same interface, stop and freeze the interface instead of letting both invent it.
8. **Governance is a lane.** The orchestrator lane (O) owns ADR acceptance, header freeze, integration, and publication approval; it writes no feature code while serializing conflicts.

## 2. Dependency graph and lanes

```text
M0 Skeleton + CMakePresets + M0-T6 header-freeze gate (O)
  ├── A: Protocol + sequence math
  ├── B: Impairment planner + RNG
  ├── C1: Jitter buffer (pure state machine)
  ├── C2: Metrics math (pure functions)
  └── D: Report schema/JSON/CSV/table/compare (after M0-T6 schema freeze)
             │
             ▼
      M4 E Runtime/transport: RunControl, transport, queues, threads, loopback
                  (needs frozen contracts from A/B/C1/C2/D; emits the D report model)
             │
             ▼
      M5 F CLI/main: arg parsing, signals/RunControl wiring, benchmark/report commands, exit codes
             │
             ▼
      M6 V: hardening, soak, docs, benchmark matrix, publisher, demo
```

Lane details:

| Lane | Scope | Owned files (target) | Depends on | Parallel-safe with |
|---|---|---|---|---|
| **O — Orchestrator** | Governance: ADR acceptance, contract/header freeze (M0-T6), task graph, `PROGRESS.md`, integration review, publication allowlist approval | `docs/PROGRESS.md`, `docs/DECISIONS.md`, `docs/ORCHESTRATION.md`, freeze declarations; approves publisher manifest | — | Serializes all conflicts |
| **A — Protocol** | 24-byte header, encode/decode, stop-at-first validation, zero-session foreign, modular sequence helpers, fixed-window classifier | `include/jitterlab/protocol.hpp`, `src/protocol.cpp`, `tests/test_protocol.cpp` | Frozen O contract (M0-T6) | B, C1, C2, D |
| **B — Impairment** | Keyed RNG, loss/burst/jitter/reorder plan, due-time model, eligible/selected reorder pair counts | `include/jitterlab/impairment.hpp`, `src/impairment.cpp`, `tests/test_impairment.cpp` | Frozen RNG/impairment ADRs, A seq helper | A, C1, C2, D |
| **C1 — Jitter buffer** | Anchor playout state machine, cumulative rational deadlines, half-open window, unified expiry bound, occupancy | `include/jitterlab/jitter_buffer.hpp`, `src/jitter_buffer.cpp`, `tests/test_jitter_buffer.cpp` | Protocol seq contract, ADR-007/019 | A, B, C2, D |
| **C2 — Metrics** | Pure metric functions, nearest-rank percentiles, jitter recurrence, throughput, occupancy, delivery-order/ratio math, exact rounding | `include/jitterlab/metrics.hpp`, `src/metrics.cpp`, `tests/test_metrics.cpp` | Protocol seq contract, ADR-008/015/018/019 | A, B, C1, D |
| **D — Report** | Canonical JSON model/writer/parser, CSV, table, compare, parser limits, validation split, 30-key deltas | `include/jitterlab/report.hpp`, `src/report*.cpp`, `tests/test_report.cpp` | Schema frozen at M0-T6 (ADR-015/019) | A, B, C1, C2 |
| **E — Runtime/transport** | `UdpSocket`, `Clock`/`Transport` seams, bounded queues, `RunControl`/`ErrorSlot`, signal flag, sender/receiver/jitter/collector loops, orchestrator, loopback tests | `include/jitterlab/{clock,transport,runtime}.hpp`, `src/transport_udp.cpp`, `src/{runtime,collector,sender,receiver,benchmark}.cpp`, `tests/test_loopback.cpp`, `tests/test_runtime.cpp` | A, B, C1, C2 contracts; D report model; ADR-017/018 | Only one owner for runtime core |
| **F — CLI/main** | Strict long-option parsing/validation, commands, help/version, exit codes, signal/RunControl wiring, benchmark/report command wiring, table/format policy | `include/jitterlab/cli.hpp`, `src/cli.cpp`, `src/main.cpp`, `tests/test_cli.cpp` | Runtime (E) and report (D) contracts | V |
| **V — Verification/docs** | Test plan audit, sanitizer runs, benchmark matrix scripts and bundle publisher/allowlist, README/PERFORMANCE/DEMO accuracy, soak, demo script, verification report; proposes doc fixes | `docs/TESTING.md`, `benchmarks/` (scripts, publisher, results bundle), verification report | Runnable code (M1+ pure, M4+ loopback) | All lanes (read-only during review) |

**Suggested maximum parallel swarm**: 4 implementation lanes (A, B, C1, C2) during M1–M3; D runs when M0-T6 freezes the report schema; then 1 runtime owner (E) + 1 independent verifier (V) during M4; then 2 lanes (F CLI/main and V verification/docs) during M5–M6. More agents than independent surfaces creates merge conflicts and duplicated thought.

## 3. Phase plan and parallelism

| Phase | Parallelism | Orchestrator action |
|---|---|---|
| **M0** | O + 1 build agent | Create CMake skeleton, test dependency path, sanitizer options, CMakePresets (`debug`, `asan-ubsan`, `tsan`), smoke test, directory skeleton; complete **M0-T6 header/schema freeze gate** before M1. Gate build before releasing lanes. |
| **M1–M3** | Up to 4 lanes (A, B, C1, C2) + D after M0-T6 | Freeze headers at M0-T6. Spawn A, B, C1, C2 in parallel; D starts once the report schema is frozen. **M1-T5 is repurposed as the conformance gate**: each lane proves its public headers and behavior conform to the frozen contracts (signatures + semantics, wraparound, window, rounding, error policy) rather than merely noting a freeze. Run tests per lane. |
| **M4** | E runtime owner + V verifier | Integrate pure modules over real UDP loopback with `RunControl`, bounded waits, readiness barrier, producer-first joins, and derived deadlines. M4-T5 owns `Loopback.InducedReorderObserved` (real loopback-induced reordering observed and counted). Verifier writes independent loopback checks and reviews teardown/accounting. |
| **M5** | F CLI/main owner + V | End-to-end CLI (strict long options), JSON/CSV/table, `report --compare`, exit codes/precedence, parser limits, PRD command smoke tests. |
| **M6** | V docs/verifier + benchmark runner/publisher | Sanitizers, performance matrix, **M6-T7 soak**, bundle publication (`benchmarks/results/v1/`), deliverable audit, 60–90 s demo based on a live run. Ownership of final evidence artifacts is assigned in M6: README accuracy, `PERFORMANCE` summary, DEMO transcript/recording, and PRD §10 non-goal evidence all land here. |

**M0 gate requirements:** configure + build + run in Debug, ASan/UBSan, and TSan; `gtest_discover_tests` with `PRE_TEST`; `enable_testing()`; `-fno-sanitize-recover=all`; `-Werror` for project targets; GCC sanitizer builds; TSan run via `setarch "$(uname -m)" -R ctest ...`; CMake presets `debug`, `asan-ubsan`, `tsan`. M0-T6 freezes public headers and the report schema before M1 begins.

**M6 evidence assignments:** README (build/run accuracy), PERFORMANCE (performance claims grounded in generated results), DEMO (live-run transcript/recording), and PRD §10 non-goal evidence (no RTP/real-time/recovery/congestion claims) are explicitly M6 deliverables; each must link to commands/artifacts recorded in `PROGRESS.md`.

**Single-host build/ownership isolation (P1-1):** Builds and temporary raw outputs stay under `/tmp/opencode/jitterlab-build*` and `/tmp/opencode/jitterlab-results/`; no build trees or downloaded dependencies are written under `/home`, and the repository working tree holds only source, docs, and curated verified evidence bundles under `benchmarks/results/v1/`. No separate worktrees were used. Verification gates use normal unit/loopback `ctest`, ASan/UBSan, TSan (`setarch`), end-to-end CLI/report smoke tests, the live demo, the benchmark matrix, and the opt-in soak, each recorded with command evidence in `PROGRESS.md`.

Do not run two agents on `CMakeLists.txt`, `src/runtime.cpp`, `src/benchmark.cpp`, `src/main.cpp`, `docs/PROGRESS.md`, or any frozen header simultaneously.

## 4. Orchestrator checklist per phase

Before spawning a swarm:

- [ ] Read `docs/PROGRESS.md`, `docs/ROADMAP.md`, and the relevant domain specs.
- [ ] Freeze interfaces at M0-T6: list exact header signatures and schema fields each lane may rely on.
- [ ] Assign disjoint file ownership and record it in `PROGRESS.md`.
- [ ] Write acceptance criteria and verification command for each lane.
- [ ] Confirm non-goals so agents do not add deferred features.

After agents return:

- [ ] Verify each handoff includes command evidence.
- [ ] Review diffs for scope, invariants, bounds, and error handling.
- [ ] Run the milestone gate commands yourself.
- [ ] Update `PROGRESS.md` evidence log and unblock next phase.
- [ ] Record any changed decisions as ADRs in `DECISIONS.md`.
- [ ] Approve publication only for an allowlisted, verified evidence bundle.

## 5. Agent prompt template

Use this when spawning an implementation or verification agent:

```text
You are the <role> agent for JitterLab.

Project root: /home/aman/projects/jitterlab
Read first: AGENTS.md → docs/PROGRESS.md → docs/PRD.md → <domain docs> → docs/ROADMAP.md (milestone <Mx>).

Task: <task id + precise behavior>
Owned files (edit only these): <paths>
Frozen interfaces you may rely on: <headers/signatures/schema>
Non-goals (do not implement): <deferred items relevant to task>

Acceptance criteria:
- <behavior 1>
- <behavior 2>
- Tests: <test names / what must fail before and pass after>
- Evidence required: <commands and expected observations>

Rules:
- Follow AGENTS.md and accepted ADRs. Do not modify files outside your ownership.
- Do not use mocks to fake a real path; deterministic tests must use fake clock/transport seams.
- Do not report unrun checks as passed.
- Classify every behavior test as OBSERVED red→green or never-seen-red.
- Return the handoff block from AGENTS.md §10, including evidence and any blockers.
```

For a verifier agent, add: "Do not fix production code yourself; report findings with file/line, severity, and evidence. You may add test files in the verifier lane only if ownership is granted."

## 6. Handoff and review protocol

Every implementation handoff must include:

```text
Task:
Status: done | partial | blocked
Files changed:
Behavior:
Evidence:
  - <cmd> → <observed>
  - <new test> → red before, green after (or never-seen-red)
Known limits:
Next task:
```

Reviewer checks, in order:

1. **Contract compliance** — matches `PROTOCOL.md`, `IMPAIRMENT.md`, `METRICS_AND_REPORTS.md`, `ARCHITECTURE.md`, `CLI.md`; no silent divergence.
2. **Scope** — diff contains only assigned task. Reject opportunistic refactors or deferred features.
3. **Correctness edge cases** — sequence wraparound, zero-session/foreign, fixed window and expected range, zero/empty inputs, full queues, deadline expiry/tie ordering, cancellation, malformed packets, invalid CLI config.
4. **Accounting** — every packet category is single-assignment; no double counting; no false loss; no dropped telemetry; send/errors/completion rules respected.
5. **Concurrency** — single writer, bounded queues, `RunControl` ownership, handler-only signal flag, bounded waits/`wake_all`, producer-first join order, no use-after-close.
6. **Evidence** — command outputs actually show the required gate passing; tests are not tautological; new tests were seen red first or marked never-seen-red.
7. **Docs/ADR** — docs updated for changed behavior; no stale legacy project name or superseded contract text.

Review verdicts: **accept**, **accept with follow-up (non-blocking)**, **request changes (blocking)**, **escalate to ADR/user**.

## 7. Evidence standards

- Unit/pure tests: exact expected values, golden bytes, fake clock; no sleeps.
- Loopback tests: ephemeral ports (`127.0.0.1:0`), clear induced effects, no exact wall-clock assertions; account for kernel loss. `Loopback.InducedReorderObserved` belongs to M4-T5.
- Reproducibility: identical config + seed → identical plan/drop/reorder decisions and counts; timing values may differ. Never promise bit-identical timestamps.
- Verification oracles: golden literal JSON/CSV fixtures, an independent Python SplitMix64/`draw` reference, hand-derived accounting fixtures/tamper tests, an OS `/proc/self/task` thread-count oracle, and a fake-clock wait seam. Every behavior test is classified as `OBSERVED red→green` or `never-seen-red`.
- Benchmarks: generated by `jitterlab benchmark` / matrix script; canonical reports/CSVs stay provenance-free, with `manifest.json` (one-way `report_file` + `report_sha256`), `environment.json`, and `commands.txt` in the same bundle. Raw outputs stage under `/tmp/opencode/jitterlab-results/`; only the allowlisted, verified bundle is published to `benchmarks/results/v1/`.
- Demo: record or script a live run and show resulting JSON/table, not precomputed output; README/PERFORMANCE/DEMO/§10 non-goal evidence is an M6 deliverable.
- Sanitizers: ASan/UBSan for memory/UB; TSan for threaded integration with `setarch "$(uname -m)" -R ctest ...`. If unavailable, record the blocker instead of claiming clean.
- Soak: M6-T7 is an opt-in bounded-memory/long-run check; do not report it as run unless observed.

## 8. Deferred features (do not add without an accepted ADR)

- Ordered multi-worker receiver validation pool or `--rx-workers`.
- Receiver-side impairment (all impairment is applied at the sender before `sendto`).
- Drop-oldest jitter-buffer eviction policy (v1 drops the arriving packet on overflow).
- Merging standalone receiver runs into the canonical report schema.
- `--count`, raw packet-capture, and CSV-input modes.
- Lua Wireshark dissector (optional external capture walkthrough only).
- Authentication/MAC or encryption.
- Lock-free queues, zero-copy, CPU affinity, huge pages.
- Markov/Gilbert–Elliott bursts, configurable reorder hold, adaptive playout.
- Retransmission, FEC, recovery, congestion control, RTP compatibility claims.
- Cross-host clock sync, kernel receive timestamps, IPv6-specific behavior, multi-session multiplexing.
- Approximate quantile sketches (t-digest/histogram) in v1.
- HTML dashboards, Python visualization, plotting dependencies.
- Any performance claim not generated on this machine by this engine.

## 9. Conflict and escalation rules

- **File conflict:** orchestrator serializes; never overwrite another agent's uncommitted work.
- **Contract conflict:** stop both lanes; orchestrator records an ADR (Proposed → Accepted) and updates docs before work resumes.
- **Metric disagreement:** cite the formula in `METRICS_AND_REPORTS.md`; if the doc is ambiguous, add an ADR with a hand-computed example test.
- **Test conflict/flake:** deterministic tests must be stable; loopback flakiness is investigated as a design/evidence problem, not hidden with sleeps/retries.
- **Impossible requirement:** report to user with evidence; do not simulate success.
