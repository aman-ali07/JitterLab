# JitterLab Testing and Verification Plan

Binding evidence standard for all milestones. Implements PRD §8 and success criteria §9. No test or benchmark result counts unless the command that produced it was actually run and its output recorded.

## 1. Evidence principles

1. **Deterministic logic is tested deterministically.** Protocol, RNG/impairment planning, jitter buffer, and metrics use fake clocks, injected inputs, and pure functions. Exact nanoseconds, counters, and bytes are allowed and expected there.
2. **Real loopback proves integration.** Sender and receiver use real UDP sockets on `127.0.0.1` with ephemeral ports. Loopback tests assert protocol correctness, accounting, clean shutdown, and clearly induced effects (e.g. a large delay forces overtaking). They must not assert exact wall-clock latency or exact non-drop delivery under arbitrary load.
3. **Kernel loss is real loss.** If the kernel drops a loopback datagram, report it as `lost` — never retry, hide, or relabel it as simulated loss.
4. **Hand-computed expectations.** Expected metric values are computed by hand (expanded formula/index arithmetic) in the test, not by calling another production helper or copying the implementation.
5. **Red → green.** Every new or changed behavior test must be observed failing before the implementation change and passing after, or explicitly marked `never-seen-red` in the handoff. A planned test or gate is never reported as passed.
6. **No tautological tests.** Do not assert on mocks you set up in the same test with no behavior in between. Test observable state transitions, returned values, wire bytes, counters, or report contents.
7. **No sleep-based timing assertions.** Scheduling and buffer tests use a fake clock. Integration tests use generous bounds/clearly induced holds only.
8. **Independent oracles.** Prefer oracles that do not share production code: literal golden JSON/CSV fixtures, an independent Python SplitMix64/draw reference, hand-derived accounting fixtures and single-field tamper cases, the OS `/proc/self/task` thread-count oracle, and a fake-clock wait seam.

## 2. Test infrastructure

- GoogleTest resolved via `find_package(GTest CONFIG QUIET)` then pinned FetchContent (ADR-013). Test binary `jitterlab_tests`; CMake calls `enable_testing()` and registers cases with `gtest_discover_tests(... PRE_TEST ...)` (or `add_test` only where discovery is unavailable). `gtest_discover_tests` must run `PRE_TEST` so test listing does not execute test code during build.
- Project targets compile with `-Wall -Wextra -Wpedantic -Werror` (warnings are defects). Third-party code is not compiled with project `-Werror`.
- Build presets: `CMakePresets.json` must define `debug`, `asan-ubsan`, and `tsan` presets. The M0 gate runs configure + build + tests in all three (see §6 and §8). Sanitizers are built with GCC; address/undefined and thread builds use `-fno-sanitize-recover=all`.
- `tests/support/fake_clock.hpp`: controllable monotonic time; advance manually; no real sleeping.
- `tests/support/fake_transport.hpp`: in-memory transport for runtime/loopback-independent deterministic tests (never used by benchmark or real loopback tests).
- A fake-clock wait seam exercises bounded waits (`<= 5 ms`), `wake_all()`, and `RunControl` transitions without real-time sleeps.
- Build/test commands and build directory are in `AGENTS.md` §8. Debug test build directory: `/tmp/opencode/jitterlab-build`; Release benchmark/demo build: `/tmp/opencode/jitterlab-build-release`. Sanitizer build directories: `/tmp/opencode/jitterlab-build-asan`, `/tmp/opencode/jitterlab-build-tsan` (see §6 for exact commands and environment variables).
- Scripts under `benchmarks/` exist: `demo.sh`, `run_matrix.sh`, `soak.sh`. `Loopback.LongRunOptIn` is exercised only when explicitly opted in (`JITTERLAB_LONG_RUN=1` / `benchmarks/soak.sh`), not in every `ctest` run; it asserts bounded memory, clean finalize/drain, and no unbounded growth.
- Tests must run unprivileged. No Wireshark/tshark/tcpdump/root/network dependency in `ctest`.
- Oracle details:
  - Canonical JSON/CSV fixtures are literal files/strings written by hand; tests compare exact bytes/parse results independently of the writer.
  - The independent Python reference implements SplitMix64 and the documented draw/plan rules from `IMPAIRMENT.md` without importing C++ code; tests compare hand-derived expected draws/counts.
  - Tamper tests start from a valid hand-derived report and mutate one field at a time to prove `validate_report` recomputes identities rather than trusting `status` or `completeness.checks`.
  - Thread counts are observed through `/proc/self/task` (or an equivalent OS task listing) for the raw (3) and buffered (4) topologies.
  - The fake-clock wait seam covers waits/wakeups that would otherwise require real sleeping.

## 3. Coverage matrix (PRD requirement → evidence)

Names below are the actual GoogleTest catalogue (plus the procedural build/sanitizer checks) for v1. No placeholder `target` test names are listed. Where a requirement is covered inside a broader test or has no distinct named test, the row says so explicitly. Every new or changed case must be observed red → green or explicitly marked `never-seen-red` in the handoff.

### FR-01 Packet transmission

| Test | Type | Expectation |
|---|---|---|
| `Protocol.EncodeGoldenVector` | Unit | Exact 26-byte vector from `PROTOCOL.md` for known header + `"hi"` payload |
| `Protocol.RoundTripHeaderFields` | Unit | Encode→decode returns identical fields across boundary values (0, max u32, max u64, session nonzero) |
| `Protocol.PayloadSizeLimits`, `Protocol.EncodeRejectsInvalidFields` | Unit | 0 and 1428 accepted; 1429 rejected at config/encode; invalid fields rejected; zero session is rejected as `foreign_session` on validate (see FR-02) |
| `Impairment.SlotsUseIntegerTime` | Unit | Hand-derived slot times for rate 3 pps / few packets, no drift |
| `Loopback.SenderReceiverSmoke` | Integration | Real ephemeral-port run: receiver observes packets, sender summary matches status, clean exit |
| `Loopback.DelayedSenderDrains` | Integration | Last delayed packet is released and accounted before benchmark ends |
| `Smoke.SystemClockAdvances` | Unit (smoke) | `SystemClock` returns positive monotonic nanosecond timestamps |

### FR-02 Packet reception and sequence tracking

| Test | Type | Expectation |
|---|---|---|
| `Protocol.RejectMalformed` (table), `Protocol.ZeroSessionRejected`, `Protocol.ZeroSessionPrecedence` | Unit | Exact order `invalid_short → invalid_oversized → invalid_magic → invalid_version → invalid_flags → invalid_payload_size → foreign_session`, stopping at the first match; a zero packet session is classed `foreign_session` and never latched or treated as a structural invalid category |
| `Protocol.ValidationErrorNames` | Unit | Invalid/foreign category names match report counters (no `invalid_session` category) |
| `Protocol.ReceiveBufferNoTruncation` | Unit/integration | Oversized datagram is rejected using true length (`MSG_TRUNC`), not silently truncated into a valid-looking packet |
| `Sequence.WraparoundAcrossUint32`, `Sequence.ModularArithmetic` | Unit | `0xFFFFFFFE, 0xFFFFFFFF, 0, 1, 2, 3` ordered correctly; gaps/duplicates classified identically to unwrapped offsets |
| `Sequence.DuplicateDetected`, `Sequence.StaleTakesPrecedenceOverDuplicateBit` | Unit | Second occurrence in-window counted duplicate; stale is classified before duplicate so an aged-out sequence is never counted as duplicate |
| `Sequence.OutOfOrderDetected` | Unit | Arrival `1,3,2` → `out_of_order == 1`; `2` still unique and not lost; filling a gap behind the highest seen counts `out_of_order` |
| `Sequence.StaleOutsideWindow`, `Sequence.HalfRangeTieIsStale`, `Sequence.DefaultWindowIsBounded`, `Sequence.BenchmarkWindowSizesAllowed`, `Sequence.ExpectedCountBoundsRange` | Unit | Fixed tracking window is `2^24`; benchmark valid range is `[0, N)` and any sequence outside `[0, N)` is stale and never mutates the window; half-range tie and aged-out sequences counted stale; complete benchmark requires `stale_outside_window == 0` |
| `Loopback.MalformedPacketsSeparated` | Integration | Malformed/foreign datagrams counted separately; valid traffic still accounted |

### FR-03 Network impairment

| Test | Type | Expectation |
|---|---|---|
| `Rng.GoldenDraws` | Unit | Hand-computed draws for documented seed/purpose/64-bit offered ordinal, cross-checked against the independent Python SplitMix64 reference |
| `Rng.PurposeSeparation` | Unit | Changing jitter draw does not change loss/burst/reorder draw for same seed/index |
| `Impairment.LossBoundaries`, `Impairment.FixedBurstExactLength`, `Impairment.BurstFullTriggerAndPrecedence` | Unit | 0% never drops; 100% drops all; known-seed counts match hand replay; burst drops exactly `L` consecutive offered packets; no double count with independent loss |
| `Impairment.JitterOneSided`, `Impairment.DueIncludesDelay`, `Impairment.SlotsUseIntegerTime` | Unit | Offsets in `[0, J]`; `J=0` gives zero offset; relative due offset = slot offset + delay + jitter; exact integer slots |
| `Impairment.PlanIndependentOfEpoch`, `Impairment.ReleaseOrderTiesBySequence` | Unit | Plan stores relative offsets only; start epoch does not change plan; ties break by 64-bit offered ordinal |
| `Impairment.ReorderPairInversion`, `Impairment.JitterConfigDoesNotChangeLossOrBurst`, `Impairment.ReorderConfigDoesNotChangeJitterOrLoss` | Unit | `J=0`, triggered pair always has `b` before `a`; untriggered stays ordered; changing one dimension does not perturb unrelated draws |
| `Loopback.ReorderPlanAccounting`, `Loopback.InducedReorderObserved`, `Report.SchemaV1Strictness` | Unit/integration | `traffic.planned_reorder_eligible_pairs` counts all eligible survivor pairs before the reorder draw; `traffic.planned_reorder_pairs` counts triggered pairs; both are carried to report validation |
| `Impairment.SameSeedSamePlan`, `Impairment.InvalidConfigRejected` | Unit | Identical config/seed → identical drop flags, jitter offsets, reorder pairs, relative due offsets; negative/out-of-range/precision-invalid/`rate*duration` overflow rejected |
| `Loopback.InducedLossObserved`, `Loopback.ReorderPlanAccounting`, `Loopback.InducedReorderObserved` | Integration | Fixed seed and high enough finite count: receiver missing sequences reconcile with planned drops/accounting; reorder runs account `planned_reorder_eligible_pairs`/`planned_reorder_pairs` and sender/receiver ledgers; `Loopback.InducedReorderObserved` (assigned M4-T5) shows an induced reorder produces `out_of_order > 0` with `delivery.delivered_out_of_order` matching `out_of_order` in raw and `0` in buffered |

### FR-04 Jitter buffer

| Test | Type | Expectation |
|---|---|---|
| `JitterBuffer.AnchorOrdersSwappedFirstPair`, `JitterBuffer.ArrivalAtExactAnchorReleaseExcludedFromAnchor`, `JitterBuffer.UnanchoredArrivalAfterReleaseCannotJoinAnchor`, `JitterBuffer.ArrivalAtExactDeadlineIsLate`, `JitterBuffer.AheadArrivalAtExactDeadlineIsLate`, `JitterBuffer.RejectedPreAnchorArrivalsDoNotCorruptPending` | Unit (fake clock) | Swapped first anchor arrivals release in sequence order; initial playout window is half-open `[first_arrival, first_arrival + playout_delay_ns)` so arrivals at/after release do not join anchor selection; equal-deadline ordering processes deadlines before same-time arrivals, so arrival at `t_recv == deadline` is late (or duplicate), never admitted |
| `JitterBuffer.MissingSequenceExpires`, `JitterBuffer.GiantGapNoPerSequenceLoop`, `JitterBuffer.KnownEndCapsAdvanceExpiry`, `JitterBuffer.DrainDoesNotInventBeyondKnownEnd`, `Loopback.StandaloneBufferedNoTrailingMissing` | Unit | Missing head sequence expires at its deadline; next present sequence proceeds; no per-sequence loop for huge gaps; benchmark known end `[0, N)` bounds expiry/drain; standalone expiry is bounded by the highest observed sequence (frontier) and never invents trailing missing sequences |
| `JitterBuffer.LatePacketRejected`, `JitterBuffer.ArrivalAtExactDeadlineIsLate` | Unit | Arrival after its deadline or behind `next_seq` counted late, not delivered; arrival at the exact deadline is late |
| `JitterBuffer.OverflowDropsArrival`, `JitterBuffer.CapacityAndDrain`, `Loopback.BufferedRunDetectsLateOrDrop`, `Metrics.AccountingIdentities` | Unit/integration | At capacity, incoming dropped/overflow counted; overflow never added to wire `lost`; occupancy never exceeds capacity; buffer empty after drain |
| `JitterBuffer.WraparoundPlayOrder` | Unit | Same scenario shifted across `0xFFFFFFFF→0` produces identical outcomes/stats |
| `JitterBuffer.OccupancyMetrics`, `JitterBuffer.OccupancyFirstIntervalFrozenAfterEmpty`, `JitterBuffer.InvalidConfigAndDeadlineFormula` | Unit | Peak and time-weighted mean match hand-computed timeline; mean covers only first admission through the emptying release, and is null if there was no admission or residual occupancy remains; cumulative rational deadline formula and invalid config checked |
| `Loopback.BufferedWireTelemetry`, `Report.ValidationRejectsRawAndBufferInconsistencies` | Unit/integration | `expired_missing` is the buffer missing-head view over the benchmark range and is never added to `lost` as a second loss cause |
| `Loopback.BufferedRunDetectsLateOrDrop`, `Loopback.BufferedFiniteLossExpiryBounded`, `Loopback.BufferedWireTelemetry`, `Loopback.StandaloneBufferedNoTrailingMissing` | Integration | Playout delay smaller than injected jitter produces observable late/expired without false labels; buffered wire telemetry reconciles with ledgers; standalone receiver does not invent trailing missing sequences |

### FR-05 Performance reporting

| Test | Type | Expectation |
|---|---|---|
| `Metrics.NearestRankPercentiles`, `Metrics.PercentileBoundaries`, `Metrics.SingletonSamples` | Unit | For `{10,20,30,40}` ms, p50=20, p95=40, p99=40 by index arithmetic; singleton/boundary cases exact |
| `Metrics.EmptySamplesAreNull` | Unit | Zero samples → mean/percentiles null, no NaN/div-by-zero; samples recorded |
| `Metrics.LatencyAndThroughput`, `Metrics.RationalFormattingHalfAway`, `Metrics.MeanRounding`, `Metrics.FormatFixed6`, `Metrics.ExactBinaryRounding` | Unit | Hand-computed average/throughput; payload excludes 24-byte header; window excludes drain but throughput numerator includes drained packets; exact rational half-up/away-from-zero at 6 decimals, no double-rounding drift, no `-0.000000` |
| `Metrics.JitterRecurrence`, `Loopback.BufferedWireTelemetry`, `Loopback.ReportAgreesWithLedgers` | Unit/integration | Hand-expanded fixed-point recurrence (`S=16J`, `dec=(S+8)>>4`, `S=S+A-dec`, report `(S+8)>>4`) matches exact integer nanoseconds; `jitter.samples = max(0, unique_arrivals - 1)` excluding clock-violating arrivals; null when samples == 0 |
| `Report.ValidationNewInvariants` (sender formula has no distinct named unit test) | Unit/report | Means/max lateness use `max(0, t_send - t_due)` over all send attempts (including failed sends); denominator includes failed sends; null iff `send_attempts == 0`. Report-side bounds are validated; the sender-side formula is exercised indirectly by loopback runs |
| `Metrics.RatioDenominators`, `Metrics.AccountingIdentities`, `Metrics.OccupancyMean`, `Loopback.InducedReorderObserved`, `Report.SchemaV1Strictness` | Unit/integration | Wire loss uses `sent_ok`; offered loss uses `offered`; zero denominators → null; all identities in `METRICS_AND_REPORTS.md` hold on a hand-built trace; raw `delivery.delivered_out_of_order == receiver.out_of_order`, buffered is 0; `ordered_delivery_ratio = (delivered - delivered_out_of_order) / delivered`, null when `delivered == 0` |
| `Loopback.BufferedWireTelemetry` (wire/jitter sample identity), `Report.ValidationNewInvariants`, `Metrics.AccountingIdentities` | Unit/integration | `t_recv < t_tx` excluded from wire latency/jitter and delivery latency, counted once per unique arrival, includes arrival in completeness (incomplete). Receiver-side future-timestamp injection has no distinct named test; validation rejects a complete report with violations and telemetry ties sample counts to `unique_arrivals - clock_violations` |
| `Report.JsonRoundTripAndCanonical`, `Report.SchemaV1Strictness`, `Report.JsonEscapingAndUnicode`, `Report.JsonRejectsNonFiniteSerialization`, `Report.IncompleteNotRenderedAsComplete` | Unit | Literal golden JSON fixture and writer output parse back; fixed key order; schema v1 required fields include exactly the four additions `traffic.planned_reorder_eligible_pairs`, `traffic.planned_reorder_pairs`, `delivery.delivered_out_of_order`, `delivery.ordered_delivery_ratio`; no top-level `environment`, no `receiver.invalid_session`, no `completeness.percentiles_valid` (single authority is `latency.percentiles_valid`); booleans lowercase, nulls as JSON null, fixed 6-decimal strings; ASCII table `<= 79` columns |
| `Report.ParserLimitsUtf8AndDecimalGrammar` | Unit | Parser enforces 1 MiB input, depth 64, 4096-byte decoded strings, 64-byte number tokens, 32 object members, 64 array elements; strict UTF-8; rejects BOM, duplicate decoded keys, unknown/missing keys, trailing content; decimal fields must be exact non-negative lexemes that are multiples of `0.000001`; parser and accounting validator are separate surfaces |
| `Report.RejectInvalidSchema`, `Report.ValidationRejectsRawAndBufferInconsistencies`, `Report.ValidationNewInvariants`, `Report.CompareCompatibility`, `Report.LoadReportFileErrors` | Unit | Unknown version, missing/extra fields, wrong types, non-finite numbers, inconsistent counts and buffer/delivery/status invariants rejected; tamper suite mutates one hand-derived field at a time and expects rejection; load errors distinguish I/O vs schema |
| `Report.CsvMatchesJson`, `Report.AtomicWriteSuccessAndFailure`, `Report.FormatFixed6Usage` | Unit | CSV row values equal JSON after unit conversion; one unique header; delivery column is `delivery_buffer_overflow_dropped` while buffer block keeps `buffer_overflow_dropped`; booleans lowercase, null → empty, fixed 6 decimals, no `-0.000000`; atomic write temp+rename |
| `Report.CompareCompatibility`, `Cli.CompareCsvRejected`, `Cli.ExitCodes` | Unit/integration | Comparison direction is raw baseline (`--compare`) to buffered candidate (`--input`); must match all method fields plus planned loss/burst/eligible/triggered counts; buffer/playout/topology difference allowed; evidence-grade compare requires matching manifest/binary/environment stable fields; deltas are candidate - baseline over exactly 30 keys: `admission_drops`, `delivered_out_of_order`, and `ordered_delivery_ratio`, plus the previously defined integer/fixed-6 metric keys; incompatible compare exits 1 and emits no comparison JSON object |
| `Report.IncompleteNotRenderedAsComplete`, `Cli.ExitCodes` | Unit/integration | Incomplete/aborted/failed-check report shows failure; failure block appears only for `--format table`; JSON/CSV emit nothing on exit 3 |
| `Loopback.ReportAgreesWithLedgers` | Integration | Benchmark JSON counts reconcile with sender/receiver/jitter snapshots |

### FR-06 Concurrency

| Test | Type | Expectation |
|---|---|---|
| `Runtime.StartConsumerBeforeProducer`, `Runtime.StopWakesAllWaits`, `Runtime.ErrorPropagation`, `Runtime.ConfigErrorsReturnClearFailure`, `Runtime.CancelledBenchmarkAbortsCleanly`, `Runtime.BenchmarkUsesProvidedRunControl`, `Runtime.PendingSignalCancelsBenchmark` | Unit/integration | Readiness barrier completes before sender starts; raw benchmark starts through the normal consumer-first path and completes with expected topology; cancelling wakes all waits (`wake_all`) and joins promptly with bounded `<= 5 ms` waits; `ErrorSlot` first error wins and clears; invalid configs fail before/with clean abort |
| `Runtime.SignalHandlersSetPendingFlag`, `Runtime.SignalPolicySigpipeIgnoredAndSecondSignalExits`, `Runtime.RunControlFirstCauseAndStop`, `Loopback.DelayedSenderDrains`, `Loopback.BufferedFiniteLossExpiryBounded` | Unit/integration | `RunControl` is orchestrator-owned; handler writes only a lock-free signal flag; a second signal calls `_exit(128 + sig)`; SIGPIPE is ignored; waits are bounded `<= 5 ms` and woken with `wake_all()`; derived deadlines are sender `max_due + 5 s`, receiver `500 ms` post-sender grace, and jitter `last_deadline + 5 s`; first terminal cause wins |
| `Runtime.QueueFullPolicies`, `Runtime.ValidateBenchmarkConfigBoundaries`, `Runtime.BufferedBenchmarkReconciles`, `Runtime.BufferedHighRateNoLateDrops`, `Runtime.BufferedCancelDrainsQueue`, `Runtime.CancelledBenchmarkAbortsCleanly` | Unit/integration | `BoundedQueue` full/close policies (`try_push` failure leaves queue intact; closed queue rejects/wakes), `ErrorSlot` + stop sets overflow failure; config boundaries checked; buffered run reconciles ledgers; 2k pps buffered run completes with at least half of unique arrivals delivered and late drops at most 20% of unique arrivals (tolerant of Debug/sanitizer scheduling, still rejects the old wall-clock-advance failure signature); cancellation drains queued packets and preserves `buffer.admitted` identity promptly; producer joins first; orchestrator owns sockets; JSON written for finalized runs, CSV only for completed/clean runs |
| `Loopback.RawTopologyThreads`, `Loopback.ThreadCountOracle` | Integration | Raw run reports 3 threads; buffered run reports 4; thread count is cross-checked against the OS `/proc/self/task` count |
| Sanitizer runs (procedural — not GoogleTest names) | TSan / ASan+UBSan+LSan | Loopback raw+buffered tests clean under ThreadSanitizer; unit + loopback tests clean under ASan/UBSan; leaks reported by LSan; all via the `debug`, `asan-ubsan`, and `tsan` presets |
| `Loopback.LongRunOptIn` | Integration (opt-in script `benchmarks/soak.sh`, `JITTERLAB_LONG_RUN=1`, M6-T7) | Raw + buffered long runs complete with clean finalize/drain and accounting; process `VmRSS` growth across both runs stays below 128 MiB (gtest records `rss_growth_bytes`; warns/skips only if `/proc/self/status` unavailable); not part of every `ctest` |

### FR-07 CLI

| Test | Type | Expectation |
|---|---|---|
| `Cli.RequiredAndDefaults` | Unit (table) | Help/defaults/ranges match `CLI.md`; only strict long options are accepted; short aliases and `help` are rejected; `--help`, `COMMAND --help`, and `--version` work; duplicate options rejected; `--session-id 0` is a usage error and `--session-id` is unavailable on benchmark; unknown/conflicting flags exit 1; table is ASCII `<= 79` columns; n/a shown as nulls, 2dp percent, 3dp ms/throughput/mean occupancy |
| `Cli.FourPrdCommandsFinite`, `Cli.BenchmarkDefaultJsonOut`, `Cli.SenderReorderRequiresDuration` | Integration | Sender/receiver/benchmark/report commands run in finite form; report file can be fed to `report`; default `--json-out` is CWD `results.json`; streaming sender rejects reorder without duration |
| `Cli.ExitCodes` | Integration | Exit precedence: usage 1 → read I/O 2 → schema/limits 3 → incomplete/inconsistent 3 → incompatible compare 1 → success 0; stdout empty on any nonzero; table failure block only for `--format table`; JSON/CSV emit nothing on exit 3 |
| `Cli.CompareCsvRejected`, `Report.CompareCompatibility` | Unit | `--format csv --compare` exits 1; comparison direction is baseline `--compare` to candidate `--input` |
| `Cli.SignalCleanStop` | Integration | SIGINT during standalone run stops cleanly through RunControl; exit 130; no hang; second signal `_exit(128 + sig)` path covered where feasible; `SIGPIPE` ignored |

### Build and tooling

| Check | Type | Expectation |
|---|---|---|
| `Build.PresetDefinitions` | CMake/procedural | `CMakePresets.json` defines `debug`, `asan-ubsan`, and `tsan`; configure + build + CTest executes in all three; `enable_testing()` is called and `gtest_discover_tests` uses `PRE_TEST` |
| `Build.WarningAndSanitizerFlags` | CMake/procedural | Project targets use `-Wall -Wextra -Wpedantic -Werror`; GCC sanitizer builds are selected by `JITTERLAB_SANITIZE` and compile with `-fno-sanitize-recover=all`; TSan CTest runs through `setarch "$(uname -m)" -R ctest ...` |

### Reproducibility and non-functional requirements

| Claim | Evidence |
|---|---|
| Same config+seed reproduces planned impairment | `Impairment.SameSeedSamePlan` + two identical loopback benchmark runs compared on equal config, planned drop/burst/reorder counts (including `planned_reorder_eligible_pairs` and `planned_reorder_pairs`) and identical relative plan; timing values may differ |
| Benchmarks come from real execution | Demo/benchmark artifacts include the exact command, JSON report, and matching live table; no hand-entered values |
| No memory leaks | ASan + LSan run over all tests and sanitizer loopback run; record results; Valgrind unavailable |
| Reproducible build | C++17, pinned GTest tag/hash, CMake presets and explicit configure/build commands documented, no build artifacts under `/home` |
| Docs exist and are accurate | Architecture, packet format, metrics/methodology, testing, README, PERFORMANCE/DEMO, non-goal evidence (M6); link check and command smoke test |

## 4. Deterministic vs noisy checks (do not blur)

- **Allowed exact assertions:** golden packet bytes, modular sequence outcomes, RNG draws/plan, jitter-buffer dispositions/deadline at fake times, metric formulas on fixed traces, JSON/CSV structure, exit-code semantics on parse/config errors.
- **Not allowed exact assertions on real loopback:** exact zero-loss or exact delivery of every non-dropped packet, latency equal to configured delay, exact out-of-order count when jitter is enabled, exact throughput, exact wall time.
- For loopback, assert invariants and accounting reconciliation only: `offered = planned_loss_drops + planned_burst_drops + send_attempts`, `send_attempts = sent_ok + send_errors`, `sent_ok = unique_arrivals + lost` (complete runs with zero stale), `datagrams_total = sum(invalid_* 6) + foreign_session + valid_datagrams`, `valid_datagrams = unique_arrivals + duplicates + stale_outside_window`, buffer drain empty, `expired_missing` is a buffer view and never added to `lost`, raw `delivery.delivered_out_of_order == receiver.out_of_order` and buffered `delivery.delivered_out_of_order == 0`, exit status semantics. Duplicates are extra arrivals and are never subtracted from `unique_arrivals`/`lost`. `stale_outside_window == 0` is required for a complete benchmark. Clearly induced holds (e.g. 200 ms delay/jitter) may be tested with ordering assertions, not exact timestamps. `Loopback.LongRunOptIn` runs only via `JITTERLAB_LONG_RUN=1` / `benchmarks/soak.sh` (M6-T7).

## 5. Performance test matrix (PRD §8)

Run via the existing `benchmarks/run_matrix.sh` against a Release build (`/tmp/opencode/jitterlab-build-release`); every result is generated at run time and saved with its config/seed and external provenance files (canonical reports have no environment block).

Minimal frozen OFAT matrix: **20 distinct configurations / 21 benchmark executions** including the same-config reproducibility repeat, default **5 s per run** (Release build, ~100–120 s total). The reproducibility pair is compared on config and planned counts, including `planned_reorder_eligible_pairs` and `planned_reorder_pairs` (timing metrics may differ). Evidence-grade comparisons also require matching manifest, binary, and environment stable fields recorded outside the canonical report. Factors covered:

| Factor | Values |
|---|---|
| Packet rate | 100, 1000, 5000 pps (within configured limits) |
| Payload size | 64, 256, 1000, 1428 bytes |
| Buffer capacity | 64, 4096, 65536 (buffered topology) |
| Thread topology | raw (3 threads, `--playout-delay 0`) vs buffered (4 threads, e.g. `--playout-delay 40`) |
| Buffer playout delay | 0, 20, 40, 80 ms on a fixed impairment scenario |
| Impairment scenarios | baseline no impairment, loss 0/1/2/5/10%, jitter 20 ms, reorder 10%, burst loss 5%/length 4 (same seeds for A/B comparison) |
| Duration | 5 s default for matrix runs; 60 s is a separate longer validity example, not part of the minimal matrix |

Raw matrix outputs go under `/tmp/opencode/jitterlab-results` (e.g. `JITTERLAB_RESULTS_DIR=/tmp/opencode/jitterlab-results`); only curated, verified copies are placed under `benchmarks/results/`. No numeric throughput/p99 gate is invented in the PRD, so performance tests gate on **invariants, completion, and reproducibility of the plan**, not absolute speed. Record environment and repetitions in external provenance; use same-machine sequential runs for comparisons. Long-duration soak (M6-T7: 60 s per topology via `benchmarks/soak.sh`) is opt-in, not part of every `ctest`.

## 6. Sanitizers and tooling

- `CMakePresets.json` defines `debug`, `asan-ubsan`, and `tsan` presets; sanitizer builds use GCC and all sanitizer builds compile with `-g -O1 -fno-omit-frame-pointer -fno-sanitize-recover=all`. Project targets use `-Werror`. Configure/build/test must run in Debug, ASan/UBSan, and TSan for the M0 gate and for affected milestones.
- Exact Debug preset commands:

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

- Exact ASan/UBSan preset commands (build directory `/tmp/opencode/jitterlab-build-asan`; the test preset sets `ASAN_OPTIONS` and `UBSAN_OPTIONS`):

```sh
cmake --preset asan-ubsan
cmake --build --preset asan-ubsan
ctest --preset asan-ubsan
```

- Exact TSan preset commands (build directory `/tmp/opencode/jitterlab-build-tsan`; the test preset sets `TSAN_OPTIONS`). The container's ASLR mapping can prevent TSan startup, so run CTest through `setarch "$(uname -m)" -R`:

```sh
cmake --preset tsan
cmake --build --preset tsan
setarch "$(uname -m)" -R ctest --preset tsan
```

- Run the full `ctest` suite in Debug, ASan/UBSan, and TSan builds. Record exact command + summarized output (all pass, no sanitizer reports) in `PROGRESS.md`; a planned run is not evidence.
- `-Wall -Wextra -Wpedantic -Werror` applies to project targets.
- Optional root-only Wireshark capture is a manual deliverable aid, not a test dependency. A custom dissector is deferred; capture can show the 24-byte header as UDP payload bytes matching `PROTOCOL.md`.

## 7. Demo budget and final evidence pack (M6 gate)

- **Live demo budget:** `benchmarks/demo.sh` defaults to 15 s per benchmark across three runs — raw baseline, buffered candidate, and a raw repeat for reproducibility (≈45–50 s with build/report/compare overhead, fitting the 60–90 s demo). The repeat compares config + planned counts (`planned_reorder_eligible_pairs` and `planned_reorder_pairs` included). Duration/output are overridable via environment (`JITTERLAB_DEMO_DURATION`, clamped 1–60; `JITTERLAB_DEMO_OUT`). It writes only under `/tmp/opencode/jitterlab-results/demo` by default and uses the Release build.
- Final evidence pack items (planned until recorded in `PROGRESS.md`):

1. Build/test output: Debug, ASan/UBSan, TSan runs green via the presets.
2. Unit + loopback `ctest` summary.
3. Two same-seed benchmark runs showing identical plan/config/drops and honest timing variation (including `planned_reorder_eligible_pairs` and `planned_reorder_pairs` equality).
4. Raw vs buffered comparison output from real runs with trade-off explanation (baseline `--compare`, candidate `--input`).
5. Benchmark matrix CSV/JSON files plus external environment/provenance metadata (curated verified copies under `benchmarks/results/`; raw outputs under `/tmp/opencode/jitterlab-results`).
6. README command smoke test and docs links verified; `docs/PERFORMANCE.md`, `docs/DEMO.md`, and PRD §10 non-goal evidence present and linked.
7. 60–90 second demo script/recording showing a live run and `report` output (15 s per run, three runs by default).
8. M6-T7 soak evidence (60 s per topology, opt-in) and `PROGRESS.md` evidence log complete; no open blocking handoff.

## 8. Post-synthesis verification gates

These gates must be observed and recorded after the approved v1 synthesis lands; none may be claimed from pre-synthesis evidence:

1. **M0 build gate:** `cmake --preset debug`, `asan-ubsan`, `tsan` configure + build + run; `enable_testing()`, `gtest_discover_tests` `PRE_TEST`, `-Werror` project targets, GCC sanitizer builds, TSan under `setarch "$(uname -m)" -R`.
2. **Header/schema freeze:** public header and report schema v1 freeze precedes ML lane work; schema v1 tests prove the four required added fields and the removal of legacy top-level `environment`, `receiver.invalid_session`, and `completeness.percentiles_valid`.
3. **Protocol conformance:** validation order, zero-session as `foreign_session` never latched, fixed `2^24` window, benchmark range `[0, N)`, stale-before-duplicate, gap-fill out-of-order, clock-violation exclusion.
4. **Metrics conformance:** exact rational 6-decimal rounding, jitter sample count, scheduler lateness denominator/clamp, throughput drained numerator, occupancy interval/null rules, ordered delivery fields.
5. **Parser/validator separation:** parser limits, strict UTF-8/JSON, decimal lexeme grammar, tamper validation.
6. **Runtime/CLI:** RunControl ownership, signal flag/second-signal/SIGPIPE, bounded waits, derived deadlines, readiness barrier, producer-first joins, first terminal cause, report exit precedence, strict options/help/version, stdout/stderr and output-file rules.
7. **Red → green accounting:** every new/changed behavior test is either seen failing then passing or explicitly marked `never-seen-red` in the handoff.
