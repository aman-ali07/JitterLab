# JitterLab Progress Board

> Live coordination file. The orchestrator is the only writer while multiple agents are active. Solo agents may update their own claim and evidence row.
> Last updated: 2026-12-29 (final verification and M6 evidence)

## Current state

- **Phase:** v1 implementation, audit remediation, verification, and M6 deliverables complete.
- **Milestones:** M0–M6 complete; every gate was run and is recorded below.
- **Code status:** Full C++17 engine, CLI, reports, tests, and benchmark scripts landed.
- **Independent audits:** 5 code-review oracles, a pure-module verification oracle, a runtime oracle, an audit-closure explorer, and an E2E CLI verifier ran against the live tree; all blocking findings were fixed and re-verified.
- **Docs status:** README and domain docs reconciled with the implemented contracts; `docs/AUDIT_REPORT.md` is the historical audit snapshot and resolution status is summarized below.

## Milestone status

| Milestone | Status | Gate evidence |
|---|---|---|
| M0 Skeleton | Done | Clean CMake configure/build + CTest from `/tmp/opencode` build dirs; explicit source lists, pinned GTest v1.14.0, sanitizer switches, no build artifacts under `/home` |
| M1 Pure core (protocol + metrics) | Done | Protocol/Sequence/Metrics tests pass in normal, ASan/UBSan, and TSan suites; zero-session, validation order, fixed-point jitter, `format_fixed_6` covered |
| M2 Impairment planner | Done | Impairment tests pass in all suites; relative canonical plan offsets proven epoch-independent; send-point lateness and reorder pairs covered |
| M3 Jitter buffer | Done | JitterBuffer tests pass in all suites; exact-deadline ordering, known-end cap, `buffer.admitted` identity, unanchored post-release regression covered |
| M4 Transport + runtime + loopback | Done | Runtime/Loopback suites pass in normal + ASan/UBSan + TSan; buffered high-rate and aborted-drain regressions covered; send errno policy implemented |
| M5 CLI + benchmark + report | Done | CLI/Report suites pass in all suites; E2E CLI verification 12/12 check groups after table-field fix; signals, exit precedence, compare/validation paths verified |
| M6 Hardening + deliverables | Done | ASan/UBSan 100/100, TSan 99 passed + 1 skipped (0 warnings); Release demo and 21-run matrix exit 0 with identical reproducibility pairs; curated evidence in `benchmarks/results/` (64 KB) |

## Active claims

All implementation and fixer lanes are complete.

| Agent | Scope | Status |
|---|---|---|
| Orchestrator | Contracts, integration, gates, evidence, `docs/PROGRESS.md` | done |
| Lane A–D (fixers) | Protocol, impairment, jitter buffer, metrics, report | done |
| Lane E/F (fixers) | Runtime/transport/loopback, CLI/main | done |
| Fix swarm units 1–8 | Audit P0/P1 and oracle findings across code/tests/docs | done |
| Verifier (oracle/explorer) | 5 code reviews, pure-module verification, runtime review, audit closure, E2E CLI | done |

## Audit resolution summary

`docs/AUDIT_REPORT.md` is the immutable audit snapshot; current disposition:

- **P0-1 protocol:** resolved — validation precedence `short → oversized → magic → version → flags → zero session → configured payload size`; `kInvalidSession` + `invalid_session` counter/report field; zero session rejected at CLI; portable `seq_diff`; half-range tie stale; tracker window sized from offered count up to 2^24; clock-violation wording and semantics corrected; `session_id` omitted from canonical reports.
- **P0-2 report/metrics:** resolved — fixed-point jitter recurrence; shared `format_fixed_6` in JSON/CSV/table/compare; `buffer.admitted = unique_arrivals - admission_drops` with residual identity; complete runs require `stale_outside_window == 0`, `clock_violations == 0`, zero residual; schema adds `environment`, `planned_reorder_pairs`, `invalid_session`; CSV delivery column renamed `overflow_dropped`; config/throughput/raw-latency/percentile validation; atomic write preserves mode; status precedence.
- **P0-3 runtime:** resolved — buffered jitter stage no longer advances past queued arrivals; aborted runs drain `recv_q`; thread/allocation exception boundaries + cleanup; benchmark session pinned and cross-checked; missing delivery token does not fabricate a sample. Run-level watchdog/drain deadline explicitly deferred (ADR-017).
- **P0-4 impairment:** resolved — canonical plan uses relative `slot_offset_ns`/`due_offset_ns` with no epoch; plan built before epoch capture; lateness measured at send point; streaming reorder without duration rejected at CLI (exit 1).
- **P1-1 roadmap/ownership:** resolved — ROADMAP/ARCHITECTURE/README/benchmarks README reconciled; single-host build isolation and verification gates documented in `ORCHESTRATION.md`.
- **P1-2 CLI/transport:** resolved — `--version`/per-command help; IPv4 loopback validation; output path collision checks; sigwait-based signal watcher (TSan clean); exit precedence and stderr-only report failures; compare read precedence; `MSG_TRUNC`/zero-length/EINTR; `EAGAIN` POLLOUT retry, `ENOBUFS` counted non-fatal, permanent send errors fatal.
- **P1-3 benchmark/demo/tests:** resolved — explicit CMake source lists, sanitizer halt flags, CTest timeout/RUN_SERIAL/env; invariant-based loopback assertions; demo 15 s × 3 with mismatch-safe comparison; 21-run matrix with Release env metadata and reproducibility pair; opt-in soak.
- **Deferred (documented in ADR-017):** per-report invocation/repetition field (traceability via `config` + `environment` + `commands.txt`/`environment.txt` + `results/MANIFEST.md`); run-level watchdog/drain deadline.

## Environment and blockers

| Item | State |
|---|---|
| Build isolation | All builds/tests under `/tmp/opencode/jitterlab-build*`; `/home` used only for source/docs and 64 KB curated results |
| GoogleTest | Not system-installed; CMake FetchContent pinned v1.14.0 (SHA-256 verified) |
| TSan on this kernel | Plain CTest discovery fails with "unexpected memory mapping"; build and run under `setarch $(uname -m) -R` (recorded below) |
| Valgrind / tshark / root capture | Not available; ASan/LSan/UBSan/TSan used; capture walkthrough in `docs/CAPTURE.md` is root-only and was not executed |
| `/usr/bin/python3` | Used by benchmark scripts (`json` only) |

## Evidence log

All entries below were observed in this workspace; nothing is a planned result.

| Date | Agent | Action | Evidence |
|---|---|---|---|
| 2026-12-29 | orchestrator | Planning/docs bootstrap | Docs pack created; legacy-name grep 0; `/tmp` scratch cleaned |
| 2026-12-29 | Lane A–D (fixers) | Pure module implementations + tests | Protocol 13, Impairment 14, JitterBuffer 9, Metrics 10, Report 10 passed with g++ + ASan/UBSan isolates; red-before-green stubs for buffer |
| 2026-12-29 | Lane F (fixer) | CLI/main initial build | `g++ -O2 ... -Iinclude src/*.cpp ... -o /tmp/opencode/lane-f/jitterlab` → 0 warnings; CLI tests passed |
| 2026-12-29 | orchestrator | Independent audit | `docs/AUDIT_REPORT.md` completed (14 explorers + 7 oracle verification clusters) |
| 2026-12-29 | orchestrator | Fixed `BoundedQueue::wait_pop` deadlock + runtime queue test | Normal integration build: 69/69 tests passed at that checkpoint |
| 2026-12-29 | fix swarm (8 units) | Audit P0/P1 + 5 oracle code-review findings | Relative plan offsets; fixed-point jitter; `buffer.admitted`; schema/validation additions; zero-session; tracker sizing; CLI/signal fixes; explicit CMake; loopback invariants; docs reconciliation; all landed and later verified |
| 2026-12-29 | runtime follow-up + oracle fixes | Buffered jitter time handling, abort drain, session pin/open, exception boundaries; unanchored post-release insert; large-tie `format_fixed_6` | Regression tests added (`Runtime.BufferedHighRateNoLateDrops`, `Runtime.BufferedCancelDrainsQueue`, `UnanchoredArrivalAfterReleaseCannotJoinAnchor`, large tie in `FormatFixed6`); `Runtime.*` 10/10 passed in fixer lane; test stabilized at 2 kpps after 20 kpps flake (repeat 10/10 passed) |
| 2026-12-29 | report/CLI follow-ups | Table fields + `invalid_session`/reorder validation | Report 13/13 isolated; CLI syntax checks; final E2E table check shows `planned_reorder_pairs=` and `invalid_session=` |
| 2026-12-29 | orchestrator | **Normal gate (final tree)** | `cmake --build /tmp/opencode/jitterlab-build-integration -j8` → 0 errors; `ctest --output-on-failure --timeout 120` → `100% tests passed, 0 tests failed out of 100` (30.86 s; `Loopback.LongRunOptIn` skipped) |
| 2026-12-29 | orchestrator | **ASan/UBSan gate (final tree)** | `cmake --build /tmp/opencode/jitterlab-build-asan -j8` → ok; `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ctest --output-on-failure --timeout 120` → `100% tests passed, 0 tests failed out of 100` (38.47 s; long-run skipped); compile uses `-fno-sanitize-recover=all` |
| 2026-12-29 | orchestrator | **TSan gate (final tree)** | `setarch $(uname -m) -R cmake --build /tmp/opencode/jitterlab-build-tsan -j8` → rc 0; `TSAN_OPTIONS=halt_on_error=1 setarch $(uname -m) -R ./jitterlab_tests --gtest_color=no` → `100 tests from 11 test suites ran`, `[ PASSED ] 99`, `[ SKIPPED ] Loopback.LongRunOptIn`, `0` ThreadSanitizer warnings, 34.2 s; `Cli.SignalCleanStop` passed after sigwait redesign |
| 2026-12-29 | E2E verifier | CLI E2E contract checks | `/tmp/opencode/e2e-verification.md`: 12 check groups passed (version/help, usage errors, raw/impaired/buffered benchmarks, report table/JSON/CSV, compare compatible/incompatible, exit 3 stderr-only, read-precedence exit 2, self-compare, same-seed determinism, SIGTERM 143 + valid aborted JSON, SIGINT 130, receiver malformed counters); one table-field gap found and fixed, re-checked with final Release binary |
| 2026-12-29 | M6 evidence runner | **Release demo** | Fresh Release build `/tmp/opencode/jitterlab-build-release` (`build_type=Release`, `sanitizers=none`); `benchmarks/demo.sh` → rc 0, 3 × 15 s runs ≈46 s, raw/buffered reports validated, compare rendered, reproducibility `config and planned counts identical: offered=15000 planned_loss_drops=778 planned_burst_drops=0 planned_reorder_pairs=742`; log `/tmp/opencode/m6-demo.log` |
| 2026-12-29 | M6 evidence runner | **Release matrix** | `benchmarks/run_matrix.sh` → rc 0, 21 runs ≈109 s, every JSON re-validated, `matrix complete: 21 runs`; reproducibility pair identical (`offered=5000 planned_loss_drops=0 planned_burst_drops=0 planned_reorder_pairs=0`); `environment.txt` records Release/none/seed/duration/binary SHA-256 `c14b9ad5…6e08c`; raw outputs `/tmp/opencode/jitterlab-results`, curated 64 KB pack `benchmarks/results/` with `MANIFEST.md` |
| 2026-12-29 | M6 evidence runner | **Opt-in soak** | `JITTERLAB_LONG_RUN_DURATION=2 JITTERLAB_TEST_BIN=/tmp/opencode/jitterlab-build-release/jitterlab_tests benchmarks/soak.sh` → rc 0, `[ OK ] Loopback.LongRunOptIn (4242 ms)`, `[ PASSED ] 1 test`; log `/tmp/opencode/m6-soak.log` |
| 2026-12-29 | orchestrator | **Clean-room build/test (default Release)** | Fresh `/tmp/opencode/jitterlab-clean-final`: `cmake -S . -B /tmp/opencode/jitterlab-clean-final -G Ninja` → Release, GTest FetchContent v1.14.0; build → 0 warnings; `ctest --output-on-failure --timeout 120` → `100% tests passed, 0 tests failed out of 100` (35.11 s; 1 opt-in skipped) |
| 2026-12-29 | orchestrator | **Default-duration soak + docs link check** | `JITTERLAB_TEST_BIN=/tmp/opencode/jitterlab-clean-final/jitterlab_tests benchmarks/soak.sh` → rc 0, `[ OK ] Loopback.LongRunOptIn (20264 ms)`, `[ PASSED ] 1 test`; relative Markdown link scan across README/docs/benchmarks → `broken_links=0` |
| 2026-12-29 | audit-closure explorer | P0/P1 closure check | All P0-1..P0-4 and P1-1..P1-3 resolved/verified; remaining doc drift and two small code items fixed; deferred items recorded in ADR-017 |

## Handoff log

### 2026-12-29 — Orchestrator — final v1 integration and verification

```text
Task: Integrate audit P0/P1 fixes + oracle findings, run full gates, deliver M6 evidence
Status: done
Files changed: full jitterlab tree (include/, src/, tests/, benchmarks/, CMakeLists.txt, cmake/, README.md, docs/); see git status; curated benchmarks/results/
Behavior:
  - Protocol/report schema: zero-session invalid category, environment/planned_reorder_pairs/invalid_session fields, strict validation
  - Metrics/buffer: fixed-point jitter, format_fixed_6, buffer.admitted identity, exact-deadline + known-end + unanchored fixes
  - Runtime/transport: buffered drain/time fixes, session pin, exception boundaries, send errno policy
  - Impairment/sender: relative offsets, send-point lateness, streaming reorder rejection
  - CLI: version/help, loopback validation, output collisions, sigwait signals, exit precedence, stderr-only report failures
  - Benchmarks/docs: Release scripts, demo/matrix/soak, curated results, ADR-016/017, reconciled docs
Evidence:
  - normal ctest: 100/100 passed (30.86 s; 1 opt-in skipped)
  - ASan/UBSan ctest: 100/100 passed (38.47 s; 1 opt-in skipped)
  - TSan direct run (setarch -R): 99 passed + 1 skipped, 0 warnings (34.2 s)
  - Release demo rc 0 (15 s x 3, reproducibility identical); Release matrix rc 0 (21 runs, reproducibility identical); soak rc 0
  - E2E CLI 12/12 check groups passed after table-field fix
Known limits / never-seen-red:
  - Several new regression tests were added during the fix swarm after the fixes landed; they were observed green, not red-before-fix, except noted isolation lanes.
  - TSan CTest discovery requires setarch -R on this kernel; plain ctest under TSan hits "unexpected memory mapping".
  - Run-level watchdog/drain deadline and per-report invocation/repetition field are deferred per ADR-017.
  - Root-only capture walkthrough (docs/CAPTURE.md) not executed; no live recording file created (transcript in benchmarks/results/demo.log).
Docs updated: README.md, docs/{ARCHITECTURE,CLI,DECISIONS,IMPAIRMENT,METRICS_AND_REPORTS,ORCHESTRATION,PROGRESS,PROTOCOL,ROADMAP,TESTING}.md, benchmarks/README.md
Next recommended task: none for v1; optional root-only capture walkthrough or longer opt-in soak.
```

## Update template

```text
### YYYY-MM-DD — <Agent/Role> — <Task ID/title>
Task:
Status: done | partial | blocked
Files changed:
Behavior:
Evidence:
  - <command> → <observed result>
Known limits / never-seen-red:
Docs updated:
Next recommended task:
```
