# AGENTS.md — JitterLab AI operating contract

This file is the entry point for every AI agent working in `/home/aman/projects/jitterlab`. Read it fully before editing anything.

## 1. Mission and non-negotiables

Build **JitterLab**: a real C++17 Linux UDP networking engine that reproduces impairment, measures it honestly, and proves correctness with tests and reproducible runs.

Non-negotiables:

1. **Real execution only.** Every benchmark result must come from an actual JitterLab run. Never hardcode, infer, or fabricate demonstration metrics (PRD §12).
2. **Simulated ≠ measured.** Keep configured values, seeded plan decisions, and receiver observations in separate report fields.
3. **Correctness and reproducibility over visual polish.**
4. **Smallest change that satisfies the assigned task.** No speculative features, abstractions, or "while I'm here" refactors.
5. **No unsupported claims.** Do not call JitterLab an RTP stack, guaranteed real-time transport, recovery mechanism, or congestion controller (PRD §10).
6. **Do not touch unrelated projects** under `/home/aman/projects/*`.

## 2. Read order (context routing)

Read only what your task needs, in this order:

1. `AGENTS.md` (this file)
2. `.opencode/skills/karpathy-guidelines/SKILL.md` — load it with the `skill` tool (ID: `karpathy-guidelines`) before writing, reviewing, or refactoring code; the vendored copy is authoritative (provenance in `SOURCE.md`)
3. `docs/PROGRESS.md` — current milestone, claims, blockers, evidence log
4. `docs/PRD.md` — canonical requirements (renamed to JitterLab)
5. `docs/DECISIONS.md` — accepted ADRs that resolve ambiguities
6. Your domain spec:
   - Protocol → `docs/PROTOCOL.md`
   - Impairment / RNG / scheduling → `docs/IMPAIRMENT.md`
   - Buffer / metrics / JSON / CSV / compare → `docs/METRICS_AND_REPORTS.md`
   - Threads / queues / lifecycle / modules → `docs/ARCHITECTURE.md`
   - CLI / flags / exit codes → `docs/CLI.md`
   - Tests / sanitizers / evidence → `docs/TESTING.md`
7. `docs/ROADMAP.md` — the milestone and acceptance gate containing your task

Do not re-derive the design from scratch. If the docs leave a real gap, record it and raise it before inventing a convention.

## 3. Source-of-truth precedence

`PRD.md` > accepted ADRs in `DECISIONS.md` > domain specs > `ROADMAP.md` / `PROGRESS.md`.

If a required change contradicts the PRD, stop and report it. If it clarifies an unspecified detail, propose an ADR entry first. Never silently diverge from a binding document.

## 4. Current project state

- The repository contains the C++17 implementation under `include/jitterlab/` and `src/`,
  GoogleTest suites under `tests/`, CMake + sanitizer helpers, `benchmarks/` scripts, and the
  documentation pack under `docs/`.
- The approved v1 synthesis has been applied across report schema, protocol, runtime, CLI,
  metrics, build verification, and docs. Canonical report schema v1 has exactly four required
  added fields (`traffic.planned_reorder_eligible_pairs`, `traffic.planned_reorder_pairs`,
  `delivery.delivered_out_of_order`, `delivery.ordered_delivery_ratio`); it has no top-level
  `environment` block, no `receiver.invalid_session`, and no `completeness.percentiles_valid`
  (`latency.percentiles_valid` is the single authority). CSV delivery column is
  `delivery_buffer_overflow_dropped`; compare emits 30 deltas. See `METRICS_AND_REPORTS.md`,
  `PROTOCOL.md`, `CLI.md`, `ARCHITECTURE.md`, and `TESTING.md` for the binding spec.
- Milestones M0–M6, including post-synthesis gates (M0-T6 header/schema freeze and
  Debug/ASan-UBSan/TSan presets, M1-T5 conformance, M4-T4/M4-T5 runtime semantics and
  `Loopback.InducedReorderObserved`, M6-T7 soak, M6-T8 deliverable evidence), are complete
  with observed evidence recorded in `docs/PROGRESS.md`. Verified benchmark evidence is under
  `benchmarks/results/v1/`; performance/demo/non-goal evidence is in `docs/PERFORMANCE.md`,
  `docs/DEMO.md`, and `docs/NON_GOALS.md`.
- New work should follow `docs/ROADMAP.md` and record evidence in `docs/PROGRESS.md` (or its
  handoff if running as a parallel lane).

## 5. Orchestration workflow

Every task follows this loop:

1. **Orient** — read the relevant docs; confirm the task is unclaimed or assigned to you.
2. **Claim** — add/update your row in `docs/PROGRESS.md` (Agent, Milestone/Task, Files, Status, Started). Only the orchestrator edits `PROGRESS.md` when multiple agents run in parallel; a solo agent updates it directly.
3. **Implement inside your lane** — edit only files you own or were assigned. If you need a change in another lane, request it; do not make it silently.
4. **Verify** — run the gate commands for your task. For any new test, prove it failed before the change and passes after, or mark it explicitly as never-seen-red.
5. **Record evidence** — append the exact command and result summary to the evidence log in `PROGRESS.md` (or your handoff report).
6. **Handoff** — update status and use the handoff format below.

For multi-agent work, the orchestrator follows `docs/ORCHESTRATION.md` for lanes, dependency order, and review.

## 6. Roles and file ownership

| Role | Owns | May read everything |
|---|---|---|
| **Orchestrator** | `docs/PROGRESS.md`, task graph, integration decisions, ADR acceptance | Yes |
| **Protocol agent** | `protocol.hpp/.cpp`, protocol tests | Yes |
| **Impairment agent** | `impairment.hpp/.cpp`, impairment tests | Yes |
| **Buffer/metrics agent** | `jitter_buffer.*`, `metrics.*`, buffer and metrics tests | Yes |
| **Runtime/transport agent** | `transport_udp.*`, `runtime.*`, collector, `benchmark.cpp`, loopback tests | Yes |
| **CLI/report agent** | `report*`, `cli.*`, `main.cpp`, CLI/report tests | Yes |
| **Verifier** | test plan, sanitizer scripts, review report, evidence audit; does not rewrite production code during review | Yes |

Shared files — `CMakeLists.txt`, `include/jitterlab/clock.hpp`, public header signatures, the canonical report schema v1, and `CMakePresets.json` — are frozen by the orchestrator before parallel lanes depend on them. Only the orchestrator (or a single named owner) changes a frozen interface. The report schema v1 freeze is M0-T6 and must precede M1 lane work.

## 7. Engineering guardrails

The Karpathy guidelines are vendored locally at `.opencode/skills/karpathy-guidelines/SKILL.md` and must be loaded before coding. Apply them together with these craft rules:

- **Think before coding.** State assumptions; if a task is ambiguous after reading the docs, ask the orchestrator/user.
- **Simplicity first.** No abstraction until it has at least two or three real call sites. No plugin systems, generic worker pools, or virtual transport wrappers.
- **Single writer per mutable state.** Threads own their state; shared data crosses bounded queues or immutable snapshots.
- **RunControl ownership.** The orchestrator owns `RunControl` and sockets. A signal handler only writes a lock-free signal flag (a second signal calls `_exit(128 + sig)`; `SIGPIPE` is ignored). Workers read only the immutable stop flag. Waits are bounded `<= 5 ms` and woken with `wake_all()`; derived deadlines are sender `max_due + 5 s`, receiver `500 ms` post-sender grace, and jitter `last_deadline + 5 s`; the first terminal cause wins.
- **No lock-free queues** unless profiling justifies them. Mutex + condition variable is the default; the signal flag is the only lock-free coordination primitive.
- **Validate at the boundary.** CLI arguments, wire packets, JSON input, and config are validated once at their edges. Never swallow errors. Keep the bounded strict JSON parser separate from accounting validation (parser/validator split).
- **Strict CLI surface.** Long options only; short aliases and a `help` subcommand are rejected. `--help`, `COMMAND --help`, and `--version` are the only help/version forms; duplicate options are rejected; `--session-id 0` is a usage error and `--session-id` is unavailable on `benchmark`.
- **Canonical report v1.** No top-level `environment` block, no `receiver.invalid_session`, no `completeness.percentiles_valid`; `latency.percentiles_valid` is the single authority. CSV delivery column is `delivery_buffer_overflow_dropped`; comparison JSON has 30 delta keys and no failure JSON object.
- **No blocking waits without a stop/deadline predicate.** No detached threads. No closing another thread's socket.
- **No library-dependent randomness or unstated float rounding.** Use the keyed integer RNG in `docs/IMPAIRMENT.md`; define rounding explicitly.
- **No new dependency without pinning and justification** (GoogleTest is the only planned test dependency). Never download into `/home`.
- **Memory bounds are structural.** Jitter buffer capacity, queues, and latency sample caps must be explicit and tested.
- **Do not add deferred features** listed in `docs/ORCHESTRATION.md` §8 without a new accepted ADR.

## 8. Verification commands

Build and test in `/tmp`, never under `/home`. The M0 gate requires configure + build + run in Debug, ASan/UBSan, and TSan. `CMakePresets.json` must define the `debug`, `asan-ubsan`, and `tsan` presets (GCC sanitizer builds, `-fno-sanitize-recover=all`, `-Werror` for project targets, `enable_testing()`, `gtest_discover_tests(... PRE_TEST ...)`); use the presets when present, or the equivalent explicit commands below, and record the exact command.

Debug:

```sh
cmake -S /home/aman/projects/jitterlab -B /tmp/opencode/jitterlab-build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/opencode/jitterlab-build
ctest --test-dir /tmp/opencode/jitterlab-build --output-on-failure
```

Sanitizer builds:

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
setarch "$(uname -m)" -R ctest --test-dir /tmp/opencode/jitterlab-build-tsan --output-on-failure
```

TSan needs `setarch "$(uname -m)" -R` on this kernel/container; a plain CTest run can fail at startup with an address-space layout error. If a command cannot run because the code does not exist yet, say so explicitly. Never report planned checks as passed.

## 9. Definition of Done

A task is done only when all applicable boxes are honestly true:

- [ ] Diff matches the assigned task; nothing extra.
- [ ] Relevant docs/ADRs updated if behavior or interfaces changed.
- [ ] New behavior has a test that failed before the change and passes after (or is marked never-seen-red).
- [ ] Existing tests pass; sanitizer gate for the milestone passes where applicable.
- [ ] No hardcoded metrics, no silent error swallowing, no unbounded state.
- [ ] Thread/shared-state rules respected; no new shared mutable state without a single owner.
- [ ] Evidence (command + result) recorded in `docs/PROGRESS.md` or handoff.
- [ ] `PROGRESS.md` status updated.

If you cannot check a box, say so and mark the task partial.

## 10. Handoff format

End every task with:

```text
Task: <milestone/task id and title>
Status: done | partial | blocked
Files changed: <paths>
Behavior: <what changed / what now works>
Evidence:
  - <command> → <result summary>
  - <test name> → red before, green after
Known limits / never-seen-red: <...>
Docs updated: <...>
Next recommended task: <task id>
```

## 11. When blocked

Report the blocker with the exact error and what you tried. Do not install system packages, run privileged captures, delete other projects' files, or change system settings without the user's explicit approval. Do not fabricate a workaround that weakens verification.
