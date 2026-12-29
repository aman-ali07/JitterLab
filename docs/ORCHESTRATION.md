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

## 2. Dependency graph and lanes

```text
M0 Skeleton (orchestrator)
  ├── A: Protocol + sequence math
  ├── B: Impairment planner + RNG
  └── C: Jitter buffer + metrics math
             │
             ▼
      M4 Runtime: transport + queues + threads + loopback (needs frozen contracts from A/B/C)
             │
             ▼
      M5 CLI + reports + benchmark + compare
             │
             ▼
      M6 Hardening, docs, benchmark matrix, demo
```

Lane details:

| Lane | Scope | Owned files (target) | Depends on | Parallel-safe with |
|---|---|---|---|---|
| **A — Protocol** | 24-byte header, encode/decode, validation, modular sequence helpers | `include/jitterlab/protocol.hpp`, `src/protocol.cpp`, `tests/test_protocol.cpp` | Frozen header contract | B, C |
| **B — Impairment** | Keyed RNG, loss/burst/jitter/reorder plan, due-time model | `include/jitterlab/impairment.hpp`, `src/impairment.cpp`, `tests/test_impairment.cpp` | Frozen RNG/impairment ADRs | A, C (C uses seq helper from frozen header) |
| **C — Buffer/metrics** | Anchor playout state machine, pure metric functions, percentiles, jitter, occupancy | `include/jitterlab/jitter_buffer.hpp`, `include/jitterlab/metrics.hpp`, `src/jitter_buffer.cpp`, `src/metrics.cpp`, `tests/test_jitter_buffer.cpp`, `tests/test_metrics.cpp` | Protocol seq contract | A, B |
| **D — Report/CLI** | Canonical JSON model/writer/parser, CSV, table, compare, arg parsing | `include/jitterlab/report.hpp`, `include/jitterlab/cli.hpp`, `src/report*.cpp`, `src/cli.cpp`, `tests/test_report.cpp` | Report schema frozen (can start after M1 or earlier) | A, B, C (if interfaces frozen) |
| **E — Runtime** | `UdpSocket`, `Clock`/`Transport` seams, bounded queues, `ErrorSlot`, sender/receiver/jitter/collector loops, orchestrator, loopback tests | `include/jitterlab/{clock,transport,runtime}.hpp`, `src/transport_udp.cpp`, `src/{runtime,collector,benchmark}.cpp`, `tests/test_loopback.cpp` | A, B, C contracts; D report model | Only one owner for runtime core |
| **F — Verification/docs** | Test plan audit, sanitizer runs, benchmark matrix script, README/docs accuracy, demo script | `docs/TESTING.md`, `benchmarks/`, verification report; proposes doc fixes | Runnable code (M1+ for pure tests, M4+ for loopback) | All lanes (read-only during review) |

**Suggested maximum parallel swarm**: 4 implementation lanes (A–D) during M1–M3; then 1 runtime owner (E) + 1 independent verifier (F) during M4; then 2 lanes (CLI/report polish and verification/docs) during M5–M6. More agents than independent surfaces creates merge conflicts and duplicated thought.

## 3. Phase plan and parallelism

| Phase | Parallelism | Orchestrator action |
|---|---|---|
| **M0** | 1 agent | Create CMake, test dependency path, sanitizer option, smoke test, directory skeleton. Gate build before releasing lanes. |
| **M1–M3** | Up to 4 lanes (A, B, C, D) | Freeze public headers first. Spawn A, B, C in parallel; D can start when report schema is frozen. Run tests per lane. |
| **M4** | 1 runtime owner + 1 verifier | Integrate pure modules over real UDP loopback. Verifier writes independent loopback checks and reviews teardown/accounting. |
| **M5** | CLI/report owner + verifier | End-to-end CLI, JSON/CSV, `report --compare`, exit codes, PRD command smoke tests. |
| **M6** | Docs/verifier + benchmark runner | Sanitizers, performance matrix, deliverable audit, 60–90s demo based on a live run. |

Do not run two agents on `CMakeLists.txt`, `src/runtime.cpp`, `src/benchmark.cpp`, `src/main.cpp`, `docs/PROGRESS.md`, or any frozen header simultaneously.

## 4. Orchestrator checklist per phase

Before spawning a swarm:

- [ ] Read `docs/PROGRESS.md`, `docs/ROADMAP.md`, and the relevant domain specs.
- [ ] Freeze interfaces: list exact header signatures or schema fields each lane may rely on.
- [ ] Assign disjoint file ownership and record it in `PROGRESS.md`.
- [ ] Write acceptance criteria and verification command for each lane.
- [ ] Confirm non-goals so agents do not add deferred features.

After agents return:

- [ ] Verify each handoff includes command evidence.
- [ ] Review diffs for scope, invariants, bounds, and error handling.
- [ ] Run the milestone gate commands yourself.
- [ ] Update `PROGRESS.md` evidence log and unblock next phase.
- [ ] Record any changed decisions as ADRs in `DECISIONS.md`.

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

1. **Contract compliance** — matches `PROTOCOL.md`, `IMPAIRMENT.md`, `METRICS_AND_REPORTS.md`, `ARCHITECTURE.md`; no silent divergence.
2. **Scope** — diff contains only assigned task. Reject opportunistic refactors or deferred features.
3. **Correctness edge cases** — sequence wraparound, zero/empty inputs, full queues, deadline expiry, cancellation, malformed packets, invalid CLI config.
4. **Accounting** — every packet category is single-assignment; no double counting; no false loss; no dropped telemetry.
5. **Concurrency** — single writer, bounded queues, interruption, join order, no use-after-close.
6. **Evidence** — command outputs actually show the required gate passing; tests are not tautological; new tests were seen red first.
7. **Docs/ADR** — docs updated for changed behavior; no stale legacy project name.

Review verdicts: **accept**, **accept with follow-up (non-blocking)**, **request changes (blocking)**, **escalate to ADR/user**.

## 7. Evidence standards

- Unit/pure tests: exact expected values, golden bytes, fake clock; no sleeps.
- Loopback tests: ephemeral ports (`127.0.0.1:0`), clear induced effects, no exact wall-clock assertions; account for kernel loss.
- Reproducibility: identical config + seed → identical plan/drop/reorder decisions and counts; timing values may differ within documented tolerance. Never promise bit-identical timestamps.
- Benchmarks: generated by `jitterlab benchmark` / matrix script into files; include config, seed, topology, environment, repetitions.
- Demo: record or script a live run and show resulting JSON/table, not precomputed output.
- Sanitizers: ASan/UBSan for memory/UB; TSan for threaded integration. If unavailable, record the blocker instead of claiming clean.

## 8. Deferred features (do not add without an accepted ADR)

- Ordered multi-worker receiver validation pool or `--rx-workers`.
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
