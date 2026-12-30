# JitterLab Progress Board

> Live coordination file. The orchestrator is the only writer while multiple agents are active. Solo agents may update their own claim and evidence row.
> Last updated: 2026-12-30 (post-synthesis v1 verification and deliverables complete)

## Current state

- **Phase:** v1 implementation, approved synthesis, verification, and M6 deliverables complete.
- **Milestones:** M0–M6 complete, including post-synthesis gates M0-T6, M1-T5, M4-T4/M4-T5, M6-T7, and M6-T8; every gate was observed and is recorded below.
- **Code status:** Full C++17 engine, CLI, reports, tests, benchmark scripts, and CMake presets
  landed. Report schema v1, protocol validation/window semantics, jitter scheduling, exact
  rational metrics, runtime ownership/signals/deadlines, and CLI/report UX follow ADR-015–019.
- **Evidence status:** Debug/ASan/UBSan/TSan presets green (115 discovered tests, 114 passed +
  1 opt-in skipped each); Release matrix 21/21 runs validated and published to
  `benchmarks/results/v1/`; live demo exit 0; 60 s-per-topology soak pass.
- **Docs status:** README/domain docs reconciled with v1; `docs/PERFORMANCE.md`,
  `docs/DEMO.md`, `docs/NON_GOALS.md`, and `benchmarks/results/MANIFEST.md` added/updated;
  `docs/AUDIT_REPORT.md` remains the immutable historical snapshot.

## Milestone status

| Milestone | Status | Gate evidence |
|---|---|---|
| M0 Skeleton | Done | Presets `debug`, `asan-ubsan`, `tsan`; `enable_testing()`, `gtest_discover_tests(... PRE_TEST)`, `-Werror` project targets, GCC sanitizers with `-fno-sanitize-recover=all`; all three configure+build+test runs passed post-synthesis (M0-T6) |
| M1 Pure core (protocol + metrics) | Done | Protocol/Sequence/Metrics conformance tests pass all presets; validation order, zero-session foreign handling, `2^24` window, `[0,N)` range, stale-before-duplicate, exact rational 6-decimal metrics, jitter sample count, scheduler lateness denominator, throughput drained numerator, occupancy null/interval rules (M1-T5) |
| M2 Impairment planner | Done | Deterministic plan/relative offsets and planned reorder eligible/triggered pair counts covered; matrix reproducibility pair identical |
| M3 Jitter buffer | Done | Known-end/observed-frontier expiry, half-open anchor window, deadline-before-arrival ties, occupancy intervals, rejected pre-anchor arrivals, standalone no trailing invention covered; all pass all presets |
| M4 Transport + runtime + loopback | Done | Benchmark composition/runtime ownership/signals/derived deadlines/producer-first joins/first-cause accounting landed (M4-T4); loopback suite includes `Loopback.InducedReorderObserved` (observed red→green) and `Loopback.ThreadCountOracle` (OS `/proc/self/task` oracle); all pass all presets (M4-T5) |
| M5 CLI + benchmark + report | Done | Strict long options/help/version, report exit precedence, stdout/stderr rules, schema v1 parser/validator split, CSV header, 30-key compare, output paths verified via `Cli.*`/`Report.*` tests and live demo |
| M6 Hardening + deliverables | Done | Sanitizer gates green; Release matrix 21 runs published as verified v1 bundle; demo 15 s × 3 exit 0; soak 60 s per topology pass (M6-T7); docs/PERFORMANCE/DEMO/NON_GOALS and link scan complete (M6-T8) |

## Active claims

All implementation, fixer, verification, and documentation lanes are complete.

| Agent | Scope | Status |
|---|---|---|
| Orchestrator | Contracts, integration, gates, evidence, `docs/PROGRESS.md` | done |
| Synthesis fixers | Report schema v1, protocol/metrics/jitter, runtime/transport, CLI/CMake presets, docs | done |
| Verification oracles | Decimal grammar, provenance contract, runtime shutdown, verification strategy | done |
| Final verification | Debug/ASan/TSan presets, Release matrix/publish, demo, soak, docs link/stale scans | done |

## v1 synthesis disposition

`docs/AUDIT_REPORT.md` is the immutable pre-synthesis audit snapshot. The approved synthesis
(ADR-015–019 in `docs/DECISIONS.md`) supersedes the old draft assumptions:

- **Report schema v1:** fixed `schema_version=1`, `model_version=1`, `protocol_version=1`;
  exactly four required added fields (`traffic.planned_reorder_eligible_pairs`,
  `traffic.planned_reorder_pairs`, `delivery.delivered_out_of_order`,
  `delivery.ordered_delivery_ratio`); removed top-level `environment`,
  `receiver.invalid_session`, and `completeness.percentiles_valid`; canonical JSON/CSV carry no
  session/build/environment/timestamp metadata; parser limits and strict decimal/UTF-8 rules;
  parser/validator split; CSV delivery column `delivery_buffer_overflow_dropped`; 30 compare
  deltas; external evidence bundle and `benchmarks/results/v1/`.
- **Protocol:** validation order stops at first match; zero session is `foreign_session` and
  never latched (no `invalid_session` category); fixed `2^24` window; benchmark range `[0,N)`;
  out-of-range sequences stale; stale precedence over duplicate; gap-fill behind highest is
  `out_of_order`; safe modular `seq_diff`; clock violation is `t_recv < t_tx` compared unsigned,
  excluded from latency/jitter, counted once per unique violating arrival, marks incomplete.
- **Jitter/metrics:** unified expiry bound (known end for benchmarks, observed frontier
  standalone), half-open initial window, deadlines before arrivals at equal timestamps; exact
  rational half-away 6-decimal formatting; jitter samples `max(0, unique_arrivals − 1)`;
  scheduler lateness denominator includes failed sends and clamps at 0; `expired_missing` buffer
  view never added to `lost`; occupancy mean first admission→emptying release/null if no
  admission or residual; throughput numerator includes drained packets.
- **Runtime/CLI:** single orchestrator `RunControl`; handler-only flag; bounded ≤5 ms waits with
  `wake_all()`; second signal `_exit(128+sig)`; `SIGPIPE` ignored; readiness barrier before
  sender; orchestrator-owned sockets; derived deadlines; producer-first joins; first terminal
  cause wins; send accounting/retry policy; exit precedence and output rules; strict long-option
  grammar, help/version, duplicate rejection, no short aliases; ASCII ≤79-column tables.
- **Evidence/publication:** staged under `/tmp/opencode/jitterlab-results/`; publisher validates
  allowlisted reports/CSVs and `environment.json`, binds SHA-256 hashes in `manifest.json`, and
  publishes only to `benchmarks/results/v1/`.
- **Deferred:** per-report invocation/repetition metadata (provenance lives externally) and any
  work beyond the approved synthesis; root-only capture walkthrough was not executed.

## Environment and blockers

| Item | State |
|---|---|
| Build isolation | All builds/tests/scratch under `/tmp/opencode/`; `/home` used only for source/docs and the curated `benchmarks/results/v1/` bundle |
| GoogleTest | Not system-installed; CMake FetchContent pinned v1.14.0 (SHA-256 verified) |
| TSan on this kernel | Plain CTest discovery/startup needs `setarch "$(uname -m)" -R`; final TSan gate ran via `setarch "$(uname -m)" -R ctest --preset tsan` |
| Valgrind / tshark / root capture | Valgrind and tshark are not installed; `tcpdump` unprivileged fails; ASan/LSan/UBSan/TSan used; capture walkthrough in `docs/CAPTURE.md` is root-only and was not executed |
| Live video recording | No video file created; scripted live demo transcript/log recorded in `docs/DEMO.md` and `/tmp/opencode/m6-demo-final.log` |

## Evidence log

All entries below were observed in this workspace; nothing is a planned result. Pre-synthesis
entries are kept for history; post-synthesis entries start 2026-12-30.

| Date | Agent | Action | Evidence |
|---|---|---|---|
| 2026-12-29 | orchestrator | Planning/docs bootstrap | Docs pack created; legacy-name grep 0; `/tmp` scratch cleaned |
| 2026-12-29 | Lane A–D (fixers) | Pure module implementations + tests | Protocol, Impairment, JitterBuffer, Metrics, Report isolated tests passed; red-before-green stubs for buffer |
| 2026-12-29 | orchestrator | Audit + pre-synthesis fixes | `docs/AUDIT_REPORT.md` completed; audit P0/P1 fixes landed; prior gates: 100 tests (99 passed + 1 opt-in skipped) in normal/ASan/TSan; pre-synthesis demo/matrix/soak logs existed |
| 2026-12-29 | orchestrator | Pre-synthesis baseline | `main` commits `4f91ba0`, `0739bcf`, `f9f91ef`, `30b1175`; synthesis work began on clean baseline build `/tmp/opencode/jitterlab-baseline` (100/100 tests passed) |
| 2026-12-30 | synthesis fixers | Schema v1, protocol, metrics, buffer, runtime, CLI, presets, docs | Landed across `include/jitterlab/`, `src/`, `tests/`, `benchmarks/`, `CMakeLists.txt`, `cmake/`, `CMakePresets.json`, `README.md`, `docs/`; added `Report.ParserLimitsUtf8AndDecimalGrammar`, `Loopback.ThreadCountOracle`, `Runtime.SignalPolicySigpipeIgnoredAndSecondSignalExits`, `Loopback.InducedReorderObserved`; red→green observed for `Loopback.InducedReorderObserved` after sender reorder scheduling fix |
| 2026-12-30 | orchestrator | Compare table separator regression | Added wide-decimal check to `Report.CompareCompatibility`; observed red on old spacing (`/tmp/opencode/red-table.log`), then green after 78-column separated comparison rows (`/tmp/opencode/green-table2.log`) |
| 2026-12-30 | orchestrator | **Debug preset gate (final tree)** | `cmake --preset debug && cmake --build --preset debug -j2 && ctest --preset debug` → rc 0; `100% tests passed, 0 tests failed out of 115` (114 passed + `Loopback.LongRunOptIn` skipped, 48.75 s); debug build log warning count 0 (`/tmp/opencode/ctest-debug-final.log`) |
| 2026-12-30 | orchestrator | **ASan/UBSan preset gate (final tree)** | `cmake --preset asan-ubsan && cmake --build --preset asan-ubsan -j2 && ctest --preset asan-ubsan` → rc 0; `100% tests passed, 0 tests failed out of 115` (114 passed + 1 skipped, 57.50 s); 0 build warnings; 0 ASan/UBSan reports; LSan enabled by preset (`/tmp/opencode/ctest-asan-final.log`) |
| 2026-12-30 | orchestrator | **TSan preset gate (final tree)** | `cmake --preset tsan && cmake --build --preset tsan -j2 && setarch "$(uname -m)" -R ctest --preset tsan` → rc 0; `100% tests passed, 0 tests failed out of 115` (114 passed + 1 skipped, 56.97 s); 0 build warnings; 0 ThreadSanitizer warnings (`/tmp/opencode/ctest-tsan-final.log`) |
| 2026-12-30 | orchestrator | **Release matrix (final tree)** | `JITTERLAB_REBUILD=1 benchmarks/run_matrix.sh` → rc 0, Release binary SHA-256 `365eaffeb61d55a4fd85cd2db6a0c2a855584abceff8d25d2a70b8b20a4a0a1e`, 21 runs each re-validated, `matrix complete: 21 runs`; reproducibility identical (`offered=5000 planned_loss_drops=0 planned_burst_drops=0 planned_reorder_eligible_pairs=2500 planned_reorder_pairs=0`); log `/tmp/opencode/m6-matrix-final.log` |
| 2026-12-30 | orchestrator | **Bundle publication** | `benchmarks/publish_results.sh` → rc 0, `published verified bundle: /home/aman/projects/jitterlab/benchmarks/results/v1 (21 reports + CSVs)`; manifest has allowlisted file/report hashes; source `/tmp/opencode/jitterlab-results`, log `/tmp/opencode/m6-publish-final.log` |
| 2026-12-30 | orchestrator | **Live demo (final tree)** | `benchmarks/demo.sh` → rc 0, 15 s × 3 runs (raw, buffered playout 40 ms, raw repeat), both JSON validated, table + 30-key compare rendered with separated columns, reproducibility `offered=15000 planned_loss_drops=778 planned_burst_drops=0 planned_reorder_eligible_pairs=7111 planned_reorder_pairs=742`; log `/tmp/opencode/m6-demo-final.log`; artifacts `/tmp/opencode/jitterlab-results/demo/` |
| 2026-12-30 | orchestrator | **Opt-in soak (M6-T7)** | `JITTERLAB_TEST_BIN=/tmp/opencode/jitterlab-build-release/jitterlab_tests JITTERLAB_LONG_RUN_DURATION=60 JITTERLAB_SOAK_LOG=/tmp/opencode/jitterlab-soak-final.log benchmarks/soak.sh` → rc 0, `[ OK ] Loopback.LongRunOptIn (121059 ms)`, `[ PASSED ] 1 test` (60 s raw + 60 s buffered); log `/tmp/opencode/m6-soak-final.log` |
| 2026-12-30 | orchestrator | **Docs deliverables + scans** | Added `docs/PERFORMANCE.md`, `docs/DEMO.md`, `docs/NON_GOALS.md` (linked from PRD §10); updated README/TESTING/ROADMAP/AGENTS/benchmarks README/MANIFEST; removed stale pre-synthesis top-level result files; relative Markdown link scan 0 broken; schema-v1 stale-term grep only explicit negations/historical records; exact report assertions rechecked by test suite |
| 2026-12-30 | website | **Single-page component explainer + Pages** | `site/` Next.js 16 static export built in `/tmp/opencode/jitterlab-site` (`NEXT_PUBLIC_BASE_PATH=/JitterLab npm run build`); Playwright desktop/mobile checks: 16 component cards, 9 pipeline stages, 3 report views, 3 install tabs, copy-to-clipboard, mobile menu, no overflow/console errors, WebGL shader `glError=0`; live at <https://aman-ali07.github.io/JitterLab/> via `.github/workflows/pages.yml` (run 52760617938 success); live check: title, shader, fonts, 16 cards, 9 stages, 0 errors |
| 2026-12-30 | website | **Spacing/alignment polish pass** | CSS-only edits in `site/app/globals.css` (hero padding/stat insets, section vs hero padding, mobile menu inset matching `.wrap`, terminal/codeblock head-body insets, verify-item baseline alignment, 8px tab gap, mobile limits stacking); Playwright measurements at 1440/1280/390: hero 1000px at 1440×1000, section/hero edges align, terminal head/body 20px, codeblock 16px, mobile menu links at x=18 matching wrap, 0 console errors, no page overflow; functional recheck 16 cards / filter 5-5-4-2 / 9 stages / 3 report views / clipboard copy green |
| 2026-12-30 | website | **Hero spacing fix** | Removed bottom-anchored flex layout and oversized nested hero paddings; hero now flows top-down with `min-height: min(100svh, 900px)`, `padding: clamp(132px,17vh,176px) 0 clamp(44px,5vh,60px)`, uniform 24/24/30/14/36px internal rhythm, mobile padding 92/28 with 20/20/26/12/28 rhythm. Playwright geometry: 1366×768 hero 809 (kicker 132, stats 659–764 fully above fold); 1440×1000 hero 900 (kicker 170, stats 704–809); 1920×1080 hero 900; 390×844 hero 844 exactly with all stats visible; functional recheck 16 cards / 9 stages / report tabs / clipboard / 0 console errors green |

## Test classification (M0-T6 / synthesis)

Every new or changed behavior test is classified below:

- **OBSERVED red→green:**
  - `Loopback.InducedReorderObserved` — observed red before the sender reorder scheduling fix
    (no positive `out_of_order` under the induced scenario) and green after (raw
    `out_of_order > 0`, `delivery.delivered_out_of_order` matches, buffered `0`).
  - `Report.CompareCompatibility` (new wide-decimal separator assertion) — observed red on the
    old 15-column spacing (`/tmp/opencode/red-table.log`) and green after separated 78-column
    rows (`/tmp/opencode/green-table2.log`).
- **never-seen-red (implementation and test updates landed together in the synthesis; observed
  green in Debug, ASan/UBSan, and TSan only):**
  - New cases: `Cli.BenchmarkDefaultJsonOut`, `JitterBuffer.ArrivalAtExactDeadlineIsLate`,
    `JitterBuffer.AheadArrivalAtExactDeadlineIsLate`,
    `JitterBuffer.ArrivalAtExactAnchorReleaseExcludedFromAnchor`,
    `JitterBuffer.OccupancyFirstIntervalFrozenAfterEmpty`,
    `JitterBuffer.RejectedPreAnchorArrivalsDoNotCorruptPending`,
    `Loopback.ThreadCountOracle`, `Metrics.ExactBinaryRounding`,
    `Metrics.RationalFormattingHalfAway`, `Sequence.ExpectedCountBoundsRange`,
    `Sequence.StaleTakesPrecedenceOverDuplicateBit`, `Report.SchemaV1Strictness`,
    `Report.ParserLimitsUtf8AndDecimalGrammar`, `Runtime.SignalHandlersSetPendingFlag`,
    `Runtime.SignalPolicySigpipeIgnoredAndSecondSignalExits`,
    `Runtime.RunControlFirstCauseAndStop`, `Runtime.BenchmarkUsesProvidedRunControl`,
    `Runtime.PendingSignalCancelsBenchmark`.
  - Modified/extended cases: `Cli.RequiredAndDefaults`, `Cli.FourPrdCommandsFinite`,
    `Cli.ExitCodes`, `Cli.CompareCsvRejected`, `Cli.SenderReorderRequiresDuration`,
    `Cli.SignalCleanStop`, `JitterBuffer.LatePacketRejected`,
    `JitterBuffer.GiantGapNoPerSequenceLoop`, `JitterBuffer.InvalidConfigAndDeadlineFormula`,
    `JitterBuffer.UnanchoredArrivalAfterReleaseCannotJoinAnchor`,
    `Loopback.MalformedPacketsSeparated`, `Loopback.RawTopologyThreads`,
    `Loopback.ReorderPlanAccounting`, `Loopback.ReportAgreesWithLedgers`, `Metrics.*`
    synthesis assertions, `Protocol.ZeroSessionRejected`, `Protocol.ZeroSessionPrecedence`,
    `Protocol.ValidationErrorNames`, `Sequence.BenchmarkWindowSizesAllowed`,
    `Sequence.DefaultWindowIsBounded`, `Report.*` schema v1/parser/validator/compare/table
    assertions, and `Runtime.*` synthesis assertions.
  - Inline comments in the test files mark the never-seen-red cases where useful; this list is
    the authoritative handoff classification.

## Handoff log

### 2026-12-30 — Website lane — single-page component explainer

```text
Task: Website (out-of-roadmap) — explain every JitterLab component
Status: done
Files changed: site/**, .github/workflows/pages.yml, README.md, docs/PROGRESS.md
Behavior: Static-export Next.js 16 single page using the supplied ShaderBackground WebGL
  component; 9-stage pipeline, 16-card filterable atlas, verified-v1 report views (raw /
  buffered / compare), verification grid, scope limits, install tabs. Deployed to GitHub
  Pages at https://aman-ali07.github.io/JitterLab/.
Evidence:
  - NEXT_PUBLIC_BASE_PATH=/JitterLab npm run build (in /tmp/opencode/jitterlab-site) → rc 0
  - Playwright desktop + mobile: 16 cards, 9 stages, filter counts 5/5/4/2/16, report tabs,
    3 install tabs, clipboard copy, mobile menu, no horizontal overflow, 0 console errors,
    shader glError=0
  - Deploy website workflow 52760617938 → success; live check → 200, title, fonts, shader,
    16 cards, 9 stages, 0 errors
Known limits / never-seen-red: Site content is static text authored from committed docs;
  no automated content-drift test against docs/PERFORMANCE.md.
Docs updated: README.md, docs/PROGRESS.md, site/README.md
Next recommended task: none required for v1
```

### 2026-12-30 — Website lane — spacing and alignment pass

```text
Task: Website (out-of-roadmap) — spacing/alignment polish only (stageshow craft rules)
Status: done
Files changed: site/app/globals.css, docs/PROGRESS.md
Behavior: Layout-only spacing/alignment fixes: uniform hero-stat horizontal insets with
  first-left/last-right zero and matching mobile 2x2 pads; hero bottom padding so it fits
  100svh without double padding; mobile menu inset matches .wrap gutter; terminal head/body
  share 20px inset; codeblock head/pre share 16px inset; verify-item cards flex so command
  lines bottom-align; component-top baseline align; 8px install tab gap; limits list stacks
  label/value on mobile. No color, type, copy, or interaction changes.
Evidence:
  - Rebuilt export in /tmp/opencode/jitterlab-site → rc 0; served at 127.0.0.1:4321
  - Playwright measure 1440×1000: hero height 1000, stats end 40px above border; head/body
    insets 20px/20px; codeblock 16px/16px; mobile menu link x=18 = brand x=18
  - Playwright functional recheck: 16 cards, filters 5/5/4/2/16, 9 stages, 3 report views,
    3 install tabs, clipboard copy, 0 console errors, no page horizontal overflow
Known limits / never-seen-red: Visual review by Playwright screenshots, not a pixel-diff test.
Docs updated: docs/PROGRESS.md
Next recommended task: none required for v1
```

### 2026-12-30 — Website lane — hero layout spacing fix

```text
Task: Website (out-of-roadmap) — fix hero spacing/alignment
Status: done
Files changed: site/app/globals.css, docs/PROGRESS.md
Behavior: Replaced flex-end + nested 150/44px paddings with top-down flow: hero
  min-height min(100svh, 900px), outer padding clamp(132px,17vh,176px)/clamp(44px,5vh,60px),
  internal rhythm 24/24/30/14/36, mobile 92/28 with 20/20/26/12/28. All hero content and
  stats stay above the fold at 1366×768 and 390×844; no oversized top gap on 1920×1080.
Evidence:
  - Rebuilt in /tmp/opencode/jitterlab-site → rc 0
  - Playwright geometry: 1366×768 hero 809, stats 659–764; 1440×1000 hero 900, stats
    704–809; 1920×1080 hero 900; 390×844 hero 844, stats 568–788
  - Playwright functional recheck: 16 cards, 9 stages, report tabs, clipboard copy,
    0 console errors
Known limits / never-seen-red: Visual check from Playwright screenshots only.
Docs updated: docs/PROGRESS.md
Next recommended task: none required for v1
```

### 2026-12-30 — Orchestrator — final v1 synthesis verification and delivery

```text
Task: Apply approved v1 synthesis, verify all presets and deliverables, publish evidence bundle
Status: done
Files changed: include/jitterlab/, src/, tests/, CMakeLists.txt, cmake/Sanitizers.cmake,
  CMakePresets.json, benchmarks/{common,run_matrix,demo,soak,publish_results}.sh,
  benchmarks/README.md, benchmarks/results/MANIFEST.md, benchmarks/results/v1/*,
  README.md, AGENTS.md, docs/{ARCHITECTURE,CLI,DECISIONS,DEMO,IMPAIRMENT,METRICS_AND_REPORTS,
  NON_GOALS,ORCHESTRATION,PERFORMANCE,PRD,PROGRESS,PROTOCOL,ROADMAP,TESTING}.md
Behavior:
  - Report schema v1 freeze, strict parser/validator split, CSV/table/compare contracts
  - Protocol validation order/zero-session/window/clock rule; jitter scheduling; exact metrics
  - Runtime RunControl/signal/deadline/accounting semantics; CLI options/help/exit precedence
  - CMake presets and sanitizer flags; evidence publisher; docs/performance/demo/non-goal evidence
Evidence:
  - Debug preset: 115 tests, 114 passed + 1 opt-in skipped (48.75 s), 0 warnings
  - ASan/UBSan preset: 115 tests, 114 passed + 1 skipped (57.50 s), 0 sanitizer reports
  - TSan preset (setarch -R): 115 tests, 114 passed + 1 skipped (56.97 s), 0 warnings
  - Release matrix: 21/21 runs, every JSON validated, reproducibility pair identical
  - Verified bundle published: benchmarks/results/v1/ (21 reports + CSVs + manifest)
  - Live demo: 15 s x 3, exit 0, 30-delta compare and reproducibility checked
  - Soak: 60 s raw + 60 s buffered, [ OK ] Loopback.LongRunOptIn (121059 ms)
  - Docs links: 0 broken; schema-v1/stale-term scan clean
Known limits / never-seen-red:
  - All new/changed behavior tests except Loopback.InducedReorderObserved and the wide-column
    assertion in Report.CompareCompatibility were never seen red (listed above).
  - TSan requires setarch "$(uname -m)" -R on this kernel.
  - Root-only capture walkthrough not executed; no video recording file created (scripted live
    demo log and docs/DEMO.md transcript highlights exist).
  - Per-report invocation metadata deferred to external provenance; no claims beyond PRD §10.
Docs updated: README.md, AGENTS.md, docs/{PERFORMANCE,DEMO,NON_GOALS,PROGRESS,ROADMAP,TESTING,
  PRD,PROTOCOL,METRICS_AND_REPORTS,CLI,ARCHITECTURE,IMPAIRMENT,ORCHESTRATION,DECISIONS}.md,
  benchmarks/README.md, benchmarks/results/MANIFEST.md
Next recommended task: none for v1; optional root-only capture walkthrough or video recording
of benchmarks/demo.sh on a host with display/capture tools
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
