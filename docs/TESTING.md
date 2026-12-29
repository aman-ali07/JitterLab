# JitterLab Testing and Verification Plan

Binding evidence standard for all milestones. Implements PRD §8 and success criteria §9. No test or benchmark result counts unless the command that produced it was actually run and its output recorded.

## 1. Evidence principles

1. **Deterministic logic is tested deterministically.** Protocol, RNG/impairment planning, jitter buffer, and metrics use fake clocks, injected inputs, and pure functions. Exact nanoseconds, counters, and bytes are allowed and expected there.
2. **Real loopback proves integration.** Sender and receiver use real UDP sockets on `127.0.0.1` with ephemeral ports. Loopback tests assert protocol correctness, accounting, clean shutdown, and clearly induced effects (e.g. a large delay forces overtaking). They must not assert exact wall-clock latency or exact non-drop delivery under arbitrary load.
3. **Kernel loss is real loss.** If the kernel drops a loopback datagram, report it as `lost` — never retry, hide, or relabel it as simulated loss.
4. **Hand-computed expectations.** Expected metric values are computed by hand (expanded formula/index arithmetic) in the test, not by calling another production helper or copying the implementation.
5. **Red → green.** Every new behavior test must be observed failing before the implementation change and passing after, or explicitly marked `never-seen-red` in the handoff.
6. **No tautological tests.** Do not assert on mocks you set up in the same test with no behavior in between. Test observable state transitions, returned values, wire bytes, counters, or report contents.
7. **No sleep-based timing assertions.** Scheduling and buffer tests use a fake clock. Integration tests use generous bounds/clearly induced holds only.

## 2. Test infrastructure

- GoogleTest resolved via `find_package(GTest CONFIG QUIET)` then pinned FetchContent (ADR-013). Test binary `jitterlab_tests`, discovered with `gtest_discover_tests` or registered via `add_test`.
- `tests/support/fake_clock.hpp`: controllable monotonic time; advance manually; no real sleeping.
- `tests/support/fake_transport.hpp`: in-memory transport for runtime/loopback-independent deterministic tests (never used by benchmark or real loopback tests).
- Build/test commands and build directory are in `AGENTS.md` §8. Debug test build directory: `/tmp/opencode/jitterlab-build`; Release benchmark/demo build: `/tmp/opencode/jitterlab-build-release`. Sanitizer build directories: `/tmp/opencode/jitterlab-build-asan`, `/tmp/opencode/jitterlab-build-tsan` (see §6 for exact commands and environment variables).
- Scripts under `benchmarks/` exist: `demo.sh`, `run_matrix.sh`, `soak.sh`. `Loopback.LongRunOptIn` is exercised only when explicitly opted in (`JITTERLAB_LONG_RUN=1` / `benchmarks/soak.sh`), not in every `ctest` run; it asserts bounded memory, clean finalize/drain, and no unbounded growth.
- Tests must run unprivileged. No Wireshark/tshark/tcpdump/root/network dependency in `ctest`.

## 3. Coverage matrix (PRD requirement → evidence)

### FR-01 Packet transmission

| Test | Type | Expectation |
|---|---|---|
| `Protocol.EncodeGoldenVector` | Unit | Exact 26-byte vector from `PROTOCOL.md` for known header + `"hi"` payload |
| `Protocol.RoundTripHeaderFields` | Unit | Encode→decode returns identical fields across boundary values (0, max u32, max u64, session nonzero) |
| `Protocol.PayloadSizeLimits`, `Protocol.EncodeRejectsInvalidFields` | Unit | 0 and 1428 accepted; 1429 rejected at config/encode; invalid fields (including zero session) rejected |
| `Impairment.SlotsUseIntegerTime` | Unit | Hand-derived slot times for rate 3 pps / few packets, no drift |
| `Loopback.SenderReceiverSmoke` | Integration | Real ephemeral-port run: receiver observes packets, sender summary matches status, clean exit |
| `Loopback.DelayedSenderDrains` | Integration | Last delayed packet is released and accounted before benchmark ends |
| `Smoke.SystemClockAdvances` | Unit (smoke) | `SystemClock` returns positive monotonic nanosecond timestamps |

### FR-02 Packet reception and sequence tracking

| Test | Type | Expectation |
|---|---|---|
| `Protocol.RejectMalformed` (table), `Protocol.ZeroSessionRejected`, `Protocol.ZeroSessionPrecedence` | Unit | Short, oversized, magic, version, flags, zero session, payload-size mismatch → distinct invalid counters in the documented order; zero session precedes payload-size check and session filter |
| `Protocol.ValidationErrorNames` | Unit | Invalid category names match report counters |
| `Protocol.ReceiveBufferNoTruncation` | Unit/integration | Oversized datagram is rejected using true length (`MSG_TRUNC`), not silently truncated into a valid-looking packet |
| `Sequence.WraparoundAcrossUint32`, `Sequence.ModularArithmetic` | Unit | `0xFFFFFFFE, 0xFFFFFFFF, 0, 1, 2, 3` ordered correctly; gaps/duplicates classified identically to unwrapped offsets |
| `Sequence.DuplicateDetected` | Unit | Second occurrence counted duplicate, not unique |
| `Sequence.OutOfOrderDetected` | Unit | Arrival `1,3,2` → `out_of_order == 1`; `2` still unique and not lost |
| `Sequence.StaleOutsideWindow`, `Sequence.HalfRangeTieIsStale`, `Sequence.DefaultWindowIsBounded`, `Sequence.BenchmarkWindowSizesAllowed` | Unit | Old/out-of-window/aged-out/half-range sequences counted stale, never guessed lost/duplicate; default window bounded at `2²⁰`; benchmark window sizes from `N` (max `2²⁴`) |
| `Loopback.MalformedPacketsSeparated` | Integration | Malformed/foreign datagrams counted separately; valid traffic still accounted |

### FR-03 Network impairment

| Test | Type | Expectation |
|---|---|---|
| `Rng.GoldenDraws` | Unit | Hand-computed draws for documented seed/purpose/64-bit offered ordinal |
| `Rng.PurposeSeparation` | Unit | Changing jitter draw does not change loss/burst/reorder draw for same seed/index |
| `Impairment.LossBoundaries`, `Impairment.FixedBurstExactLength`, `Impairment.BurstFullTriggerAndPrecedence` | Unit | 0% never drops; 100% drops all; known-seed counts match hand replay; burst drops exactly `L` consecutive offered packets; no double count with independent loss |
| `Impairment.JitterOneSided`, `Impairment.DueIncludesDelay`, `Impairment.SlotsUseIntegerTime` | Unit | Offsets in `[0, J]`; `J=0` gives zero offset; relative due offset = slot offset + delay + jitter; exact integer slots |
| `Impairment.PlanIndependentOfEpoch`, `Impairment.ReleaseOrderTiesBySequence` | Unit | Plan stores relative offsets only; start epoch does not change plan; ties break by 64-bit offered ordinal |
| `Impairment.ReorderPairInversion`, `Impairment.JitterConfigDoesNotChangeLossOrBurst`, `Impairment.ReorderConfigDoesNotChangeJitterOrLoss` | Unit | `J=0`, triggered pair always has `b` before `a`; untriggered stays ordered; changing one dimension does not perturb unrelated draws |
| `Impairment.SameSeedSamePlan`, `Impairment.InvalidConfigRejected` | Unit | Identical config/seed → identical drop flags, jitter offsets, reorder pairs, relative due offsets; negative/out-of-range/precision-invalid/`rate*duration` overflow rejected |
| `Loopback.InducedLossObserved`, `Loopback.ReorderPlanAccounting` | Integration | Fixed seed and high enough finite count: receiver missing sequences reconcile with planned drops/accounting; reorder runs account `planned_reorder_pairs` and sender/receiver ledgers |

### FR-04 Jitter buffer

| Test | Type | Expectation |
|---|---|---|
| `JitterBuffer.AnchorOrdersSwappedFirstPair`, `JitterBuffer.ArrivalAtExactAnchorReleaseParticipatesInAnchor` | Unit (fake clock) | Swapped first arrivals release in sequence order at anchor deadlines; exact-deadline arrival ordering is deterministic |
| `JitterBuffer.MissingSequenceExpires`, `JitterBuffer.GiantGapNoPerSequenceLoop`, `JitterBuffer.KnownEndCapsAdvanceExpiry`, `JitterBuffer.DrainDoesNotInventBeyondKnownEnd` | Unit | Missing head sequence expires at its deadline; next present sequence proceeds; no per-sequence loop for huge gaps; benchmark known end bounds expiry/drain |
| `JitterBuffer.LatePacketRejected`, `JitterBuffer.ArrivalAtExactDeadlineIsOnTime` | Unit | Arrival after its deadline or behind `next_seq` counted late, not delivered; exact deadline arrival is on time |
| `JitterBuffer.OverflowDropsArrival`, `JitterBuffer.CapacityAndDrain` | Unit | At capacity, incoming dropped/overflow counted; occupancy never exceeds capacity; buffer empty after drain |
| `JitterBuffer.WraparoundPlayOrder` | Unit | Same scenario shifted across `0xFFFFFFFF→0` produces identical outcomes/stats |
| `JitterBuffer.OccupancyMetrics`, `JitterBuffer.InvalidConfigAndDeadlineFormula` | Unit | Peak and time-weighted mean match hand-computed timeline; cumulative rational deadline formula and invalid config checked |
| `Loopback.BufferedRunDetectsLateOrDrop`, `Loopback.BufferedFiniteLossExpiryBounded`, `Loopback.BufferedWireTelemetry`, `Loopback.StandaloneBufferedNoTrailingMissing` | Integration | Playout delay smaller than injected jitter produces observable late/expired without false labels; buffered wire telemetry reconciles with ledgers; standalone receiver does not invent trailing missing sequences |

### FR-05 Performance reporting

| Test | Type | Expectation |
|---|---|---|
| `Metrics.NearestRankPercentiles`, `Metrics.PercentileBoundaries`, `Metrics.SingletonSamples` | Unit | For `{10,20,30,40}` ms, p50=20, p95=40, p99=40 by index arithmetic; singleton/boundary cases exact |
| `Metrics.EmptySamplesAreNull` | Unit | Zero samples → mean/percentiles null, no NaN/div-by-zero; samples recorded |
| `Metrics.LatencyAndThroughput`, `Metrics.OccupancyMean`, `Metrics.MeanRounding`, `Metrics.FormatFixed6` | Unit | Hand-computed average/throughput; payload excludes 24-byte header; window excludes drain; means/ratios 6-decimal half-away-from-zero; no `-0.000000` |
| `Metrics.JitterRecurrence` | Unit | Hand-expanded fixed-point recurrence (`S=16J`, `dec=(S+8)>>4`, `S=S+A-dec`, report `(S+8)>>4`) over transitions matches exact integer nanoseconds; null when n<2 |
| `Metrics.RatioDenominators`, `Metrics.AccountingIdentities` | Unit | Wire loss uses `sent_ok`; offered loss uses `offered`; zero denominators → null; all identities in `METRICS_AND_REPORTS.md` hold on a hand-built trace |
| `Report.JsonRoundTripAndCanonical`, `Report.JsonEscapingAndUnicode`, `Report.JsonRejectsNonFiniteSerialization`, `Report.EnvironmentAndSchemaExtensions` | Unit | Writer output parses back structurally; fixed key order (including `environment` and `planned_reorder_pairs`); environment block serialized/parsed; no locale-dependent output; non-finite rejected |
| `Report.RejectInvalidSchema`, `Report.ValidationRejectsRawAndBufferInconsistencies`, `Report.ValidationNewInvariants`, `Report.LoadReportFileErrors` | Unit | Unknown version, missing fields (including `environment`), wrong types, inconsistent counts and new buffer/delivery/status invariants rejected; load error kinds distinguish I/O vs schema |
| `Report.CsvMatchesJson`, `Report.AtomicWriteSuccessAndFailure`, `Report.FormatFixed6Usage` | Unit | CSV row values equal JSON after unit conversion; null → empty; columns match §7 including `planned_reorder_pairs` and delivery `overflow_dropped`; fixed 6-decimal half-away rounding/no `-0.000000`; atomic write temp+rename |
| `Report.CompareCompatibility` | Unit | Same scenario compares; changed seed/traffic/impairment rejected; buffer/topology difference allowed; `environment` excluded |
| `Report.IncompleteNotRenderedAsComplete` | Unit | Incomplete/aborted report shows failure, exit code 3 in CLI test |
| `Loopback.ReportAgreesWithLedgers` | Integration | Benchmark JSON counts reconcile with sender/receiver/jitter snapshots |

### FR-06 Concurrency

| Test | Type | Expectation |
|---|---|---|
| `Runtime.StartConsumerBeforeProducer`, `Runtime.StopWakesAllWaits`, `Runtime.ErrorPropagation`, `Runtime.ConfigErrorsReturnClearFailure`, `Runtime.CancelledBenchmarkAbortsCleanly` | Unit/integration | Raw benchmark starts through the normal consumer-first path and completes with the expected topology/thread count; cancellation wakes all waits and joins promptly; `ErrorSlot` first error wins and clears; invalid configs fail before/with clean abort |
| `Runtime.QueueFullPolicies`, `Runtime.ValidateBenchmarkConfigBoundaries`, `Runtime.BufferedBenchmarkReconciles`, `Runtime.BufferedHighRateNoLateDrops`, `Runtime.BufferedCancelDrainsQueue` | Unit/integration | `BoundedQueue` full/close policies (`try_push` failure leaves queue intact; closed queue rejects/wakes), `ErrorSlot` + stop sets overflow failure; config boundaries checked; buffered run reconciles ledgers; 2k pps buffered run completes with at least half of unique arrivals delivered and late drops at most 20% of unique arrivals (tolerant of Debug/sanitizer scheduling, still rejects the old wall-clock-advance failure signature); cancellation drains queued packets and preserves `buffer.admitted` identity promptly |
| `Loopback.RawTopologyThreads` | Integration | Raw run reports 3 threads; buffered run reports 4 |
| Sanitizer runs (`Sanitizer.ThreadedIntegration` / `Sanitizer.MemoryIntegration`, procedural — not gtest names) | TSan / ASan+UBSan+LSan | Loopback raw+buffered tests clean under ThreadSanitizer; unit + loopback tests clean under ASan/UBSan; leaks reported by LSan |
| `Loopback.LongRunOptIn` | Integration (opt-in script `benchmarks/soak.sh`, `JITTERLAB_LONG_RUN=1`) | Raw + buffered long runs complete with clean finalize/drain and accounting; process `VmRSS` growth across both runs stays below 128 MiB (gtest records `rss_growth_bytes`; warns/skips only if `/proc/self/status` unavailable); not part of every `ctest` |

### FR-07 CLI

| Test | Type | Expectation |
|---|---|---|
| `Cli.RequiredAndDefaults` | Unit (table) | Help/defaults/ranges match `CLI.md`; unknown/conflicting flags exit 1 |
| `Cli.FourPrdCommandsFinite` | Integration | Sender/receiver/benchmark/report commands run in finite form; report file can be fed to `report` |
| `Cli.ExitCodes` | Integration | 0/1/2/3 mapping verified for success, bad args, bind/write failure, incomplete report |
| `Cli.CompareCsvRejected` | Unit | `--format csv --compare` exits 1 |
| `Cli.SignalCleanStop` | Integration | SIGINT during standalone run stops cleanly; exit 130; no hang; blocked-signal/`sigtimedwait` watcher path verified |

### Reproducibility and non-functional requirements

| Claim | Evidence |
|---|---|
| Same config+seed reproduces planned impairment | `Impairment.SameSeedSamePlan` + two identical loopback benchmark runs compared on equal config, planned drop/burst/reorder counts (including `planned_reorder_pairs`) and identical relative plan; timing values may differ |
| Benchmarks come from real execution | Demo/benchmark artifacts include the exact command, JSON report, and matching live table; no hand-entered values |
| No memory leaks | ASan + LSan run over all tests and sanitizer loopback run; record results; Valgrind unavailable |
| Reproducible build | C++17, pinned GTest tag/hash, CMake configure/build commands documented, no build artifacts under `/home` |
| Docs exist and are accurate | Architecture, packet format, metrics/methodology, testing, README, demo script/recording; link check and command smoke test |

## 4. Deterministic vs noisy checks (do not blur)

- **Allowed exact assertions:** golden packet bytes, modular sequence outcomes, RNG draws/plan, jitter-buffer dispositions/deadline at fake times, metric formulas on fixed traces, JSON/CSV structure, exit-code semantics on parse/config errors.
- **Not allowed exact assertions on real loopback:** exact zero-loss or exact delivery of every non-dropped packet, latency equal to configured delay, exact out-of-order count when jitter is enabled, exact throughput, exact wall time.
- For loopback, assert invariants and accounting reconciliation only: `offered = planned_drops + send_attempts`, `send_attempts = sent_ok + send_errors`, `sent_ok = unique_arrivals + lost` (complete runs with zero stale), `datagrams_total = sum(invalid_* 7) + foreign_session + valid_datagrams`, `valid_datagrams = unique_arrivals + duplicates + stale_outside_window`, buffer drain empty, exit status semantics. Duplicates are extra arrivals and are never subtracted from `unique_arrivals`/`lost`. Clearly induced holds (e.g. 200 ms delay/jitter) may be tested with ordering assertions, not exact timestamps. `Loopback.LongRunOptIn` runs only via `JITTERLAB_LONG_RUN=1` / `benchmarks/soak.sh`.

## 5. Performance test matrix (PRD §8)

Run via the existing `benchmarks/run_matrix.sh` against a Release build (`/tmp/opencode/jitterlab-build-release`); every result is generated at run time and saved with its config/seed/environment.

Minimal frozen OFAT matrix: **20 distinct configurations / 21 benchmark executions** including the same-config reproducibility repeat, default **5 s per run** (Release build, ~100–120 s total). The reproducibility pair is compared on config and planned counts, including `planned_reorder_pairs` (timing metrics may differ). Factors covered:

| Factor | Values |
|---|---|
| Packet rate | 100, 1000, 5000 pps (within configured limits) |
| Payload size | 64, 256, 1000, 1428 bytes |
| Buffer capacity | 64, 4096, 65536 (buffered topology) |
| Thread topology | raw (3 threads, `--playout-delay 0`) vs buffered (4 threads, e.g. `--playout-delay 40`) |
| Buffer playout delay | 0, 20, 40, 80 ms on a fixed impairment scenario |
| Impairment scenarios | baseline no impairment, loss 0/1/2/5/10%, jitter 20 ms, reorder 10%, burst loss 5%/length 4 (same seeds for A/B comparison) |
| Duration | 5 s default for matrix runs; 60 s is a separate longer validity example, not part of the minimal matrix |

Raw matrix outputs go under `/tmp/opencode/jitterlab-results` (e.g. `JITTERLAB_RESULTS_DIR=/tmp/opencode/jitterlab-results`); only curated, verified copies are placed under `benchmarks/results/`. No numeric throughput/p99 gate is invented in the PRD, so performance tests gate on **invariants, completion, and reproducibility of the plan**, not absolute speed. Report environment and repetitions; use same-machine sequential runs for comparisons. Long-duration soak (e.g. several minutes) is an opt-in script (`benchmarks/soak.sh`), not part of every `ctest`.

## 6. Sanitizers and tooling

- CMake option `-DJITTERLAB_SANITIZE=address,undefined` and `=thread` (implemented via `cmake/Sanitizers.cmake`); GCC/Clang flags appropriate for the selected sanitizer; sanitizer builds compile with `-g -O1` and `-fno-omit-frame-pointer`. For address/undefined, `Sanitizers.cmake` also adds `-fno-sanitize-recover=all` so findings fail the run instead of continuing.
- Exact ASan/UBSan build and test commands (Debug build under `/tmp/opencode/jitterlab-build-asan`):

```sh
cmake -S /home/aman/projects/jitterlab -B /tmp/opencode/jitterlab-build-asan -G Ninja \
      -DCMAKE_BUILD_TYPE=Debug -DJITTERLAB_SANITIZE=address,undefined
cmake --build /tmp/opencode/jitterlab-build-asan
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir /tmp/opencode/jitterlab-build-asan --output-on-failure
```

- Exact TSan build and loopback run commands (Debug build under `/tmp/opencode/jitterlab-build-tsan`). The container's ASLR mapping can prevent TSan startup; run the test binary directly through `setarch $(uname -m) -R` (ctest under TSan may need the same wrapper):

```sh
cmake -S /home/aman/projects/jitterlab -B /tmp/opencode/jitterlab-build-tsan -G Ninja \
      -DCMAKE_BUILD_TYPE=Debug -DJITTERLAB_SANITIZE=thread
cmake --build /tmp/opencode/jitterlab-build-tsan
setarch $(uname -m) -R /tmp/opencode/jitterlab-build-tsan/jitterlab_tests --gtest_filter='Loopback.*:Runtime.*'
```

- Run the full `ctest` suite in the ASan/UBSan build (and the full suite or loopback+runtime suite under TSan as applicable). Record exact command + summarized output (all pass, no sanitizer reports) in `PROGRESS.md`.
- `-Wall -Wextra -Wpedantic` warnings are treated as defects for new code (not necessarily `-Werror` globally until M0 decides).
- Optional root-only Wireshark capture is a manual deliverable aid, not a test dependency. A custom dissector is deferred; capture can show the 24-byte header as UDP payload bytes matching `PROTOCOL.md`.

## 7. Demo budget and final evidence pack (M6 gate)

- **Live demo budget:** `benchmarks/demo.sh` defaults to 15 s per benchmark across three runs — raw baseline, buffered candidate, and a raw repeat for reproducibility (≈45–50 s with build/report/compare overhead, fitting the 60–90 s demo). The repeat compares config + planned counts (`planned_reorder_pairs` included). Duration/output are overridable via environment (`JITTERLAB_DEMO_DURATION`, clamped 1–60; `JITTERLAB_DEMO_OUT`). It writes only under `/tmp/opencode/jitterlab-demo` by default and uses the Release build.
- Final evidence pack items:

1. Build/test output: normal, ASan/UBSan, TSan runs green.
2. Unit + loopback `ctest` summary.
3. Two same-seed benchmark runs showing identical plan/config/drops and honest timing variation (including `planned_reorder_pairs` equality).
4. Raw vs buffered comparison output from real runs with trade-off explanation.
5. Benchmark matrix CSV/JSON files plus environment metadata (curated verified copies under `benchmarks/results/`; raw outputs under `/tmp/opencode/jitterlab-results`).
6. README command smoke test and docs links verified.
7. 60–90 second demo script/recording showing a live run and `report` output (15 s per run, three runs by default).
8. `PROGRESS.md` evidence log complete; no open blocking handoff.
