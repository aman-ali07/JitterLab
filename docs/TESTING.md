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
- Build/test commands and build directory are in `AGENTS.md` §8. Sanitizer build directories: `/tmp/opencode/jitterlab-build-asan`, `/tmp/opencode/jitterlab-build-tsan`.
- Tests must run unprivileged. No Wireshark/tshark/tcpdump/root/network dependency in `ctest`.

## 3. Coverage matrix (PRD requirement → evidence)

### FR-01 Packet transmission

| Test | Type | Expectation |
|---|---|---|
| `Protocol.EncodeGoldenVector` | Unit | Exact 26-byte vector from `PROTOCOL.md` for known header + `"hi"` payload |
| `Protocol.RoundTripHeaderFields` | Unit | Encode→decode returns identical fields across boundary values (0, max u32, max u64, session nonzero) |
| `Protocol.PayloadSizeLimits` | Unit | 0 and 1428 accepted; 1429 rejected at config/encode |
| `Impairment.SlotsUseIntegerTime` | Unit | Hand-derived slot times for rate 3 pps / few packets, no drift |
| `Loopback.SenderReceiverSmoke` | Integration | Real ephemeral-port run: receiver observes packets, sender summary matches status, clean exit |
| `Loopback.DelayedSenderDrains` | Integration | Last delayed packet is released and accounted before benchmark ends |

### FR-02 Packet reception and sequence tracking

| Test | Type | Expectation |
|---|---|---|
| `Protocol.RejectMalformed` (table) | Unit | Short, bad magic, version, flags, oversized, payload-size mismatch → distinct invalid counters |
| `Protocol.ReceiveBufferNoTruncation` | Unit/integration | Oversized datagram is rejected, not silently truncated into a valid-looking packet |
| `Sequence.WraparoundAcrossUint32` | Unit | `0xFFFFFFFE, 0xFFFFFFFF, 0, 1, 2, 3` ordered correctly; gaps/duplicates classified identically to unwrapped offsets |
| `Sequence.DuplicateDetected` | Unit | Second occurrence counted duplicate, not unique |
| `Sequence.OutOfOrderDetected` | Unit | Arrival `1,3,2` → `out_of_order == 1`; `2` still unique and not lost |
| `Sequence.StaleOutsideWindow` | Unit | Old/out-of-window sequence counted stale, never guessed lost/duplicate |
| `Loopback.MalformedPacketsSeparated` | Integration | Malformed/foreign datagrams counted separately; valid traffic still accounted |

### FR-03 Network impairment

| Test | Type | Expectation |
|---|---|---|
| `Rng.GoldenDraws` | Unit | Hand-computed draws for documented seed/purpose/index |
| `Rng.PurposeSeparation` | Unit | Changing jitter draw does not change loss/burst/reorder draw for same seed/index |
| `Impairment.LossBoundaries` | Unit | 0% never drops; 100% drops all; known-seed counts match hand replay |
| `Impairment.FixedBurstExactLength` | Unit | Burst drops exactly `L` consecutive offered packets; no double count with independent loss |
| `Impairment.JitterOneSided` | Unit | Offsets in `[0, J]`; `J=0` gives zero offset; due = slot + delay + jitter |
| `Impairment.ReorderPairInversion` | Unit | `J=0`, triggered pair always has `b` before `a`; untriggered stays ordered |
| `Impairment.SameSeedSamePlan` | Unit | Identical config/seed → identical drop flags, jitter offsets, reorder pairs, due times |
| `Impairment.InvalidConfigRejected` | Unit | Negative/out-of-range/precision-invalid/`rate*duration` overflow rejected |
| `Loopback.InducedLossObserved` | Integration | Fixed seed and high enough finite count: receiver missing sequences reconcile with planned drops/accounting |

### FR-04 Jitter buffer

| Test | Type | Expectation |
|---|---|---|
| `JitterBuffer.AnchorOrdersSwappedFirstPair` | Unit (fake clock) | Swapped first arrivals release in sequence order at anchor deadlines |
| `JitterBuffer.MissingSequenceExpires` | Unit | Missing head sequence expires at its deadline; next present sequence proceeds; no per-sequence loop for huge gaps |
| `JitterBuffer.LatePacketRejected` | Unit | Arrival after its deadline or behind `next_seq` counted late, not delivered |
| `JitterBuffer.OverflowDropsArrival` | Unit | At capacity, incoming dropped/overflow counted; occupancy never exceeds capacity |
| `JitterBuffer.CapacityAndDrain` | Unit | All expected missing through benchmark range expire; buffer empty after drain |
| `JitterBuffer.WraparoundPlayOrder` | Unit | Same scenario shifted across `0xFFFFFFFF→0` produces identical outcomes/stats |
| `JitterBuffer.OccupancyMetrics` | Unit | Peak and time-weighted mean match hand-computed timeline |
| `Loopback.BufferedRunDetectsLateOrDrop` | Integration | Playout delay smaller than injected jitter produces observable late/expired without false labels |

### FR-05 Performance reporting

| Test | Type | Expectation |
|---|---|---|
| `Metrics.NearestRankPercentiles` | Unit | For `{10,20,30,40}` ms, p50=20, p95=40, p99=40 by index arithmetic |
| `Metrics.EmptySamplesAreNull` | Unit | Zero samples → mean/percentiles null, no NaN/div-by-zero; samples recorded |
| `Metrics.LatencyAndThroughput` | Unit | Hand-computed average/throughput; payload excludes 24-byte header; window excludes drain |
| `Metrics.JitterRecurrence` | Unit | Hand-expanded `J += (|D|-J)/16` over 4 transitions matches exact integer nanoseconds |
| `Metrics.RatioDenominators` | Unit | Wire loss uses `sent_ok`; offered loss uses `offered`; zero denominators → null |
| `Metrics.AccountingIdentities` | Unit | All identities in `METRICS_AND_REPORTS.md` hold on a hand-built trace |
| `Report.JsonRoundTripAndCanonical` | Unit | Writer output parses back structurally; fixed key order; no locale-dependent output |
| `Report.RejectInvalidSchema` | Unit | Unknown version, missing fields, wrong types, inconsistent counts rejected |
| `Report.CsvMatchesJson` | Unit | CSV row values equal JSON after unit conversion; null → empty |
| `Report.CompareCompatibility` | Unit | Same scenario compares; changed seed/traffic/impairment rejected; buffer/topology difference allowed |
| `Report.IncompleteNotRenderedAsComplete` | Unit | Incomplete/aborted report shows failure, exit code 3 in CLI test |
| `Loopback.ReportAgreesWithLedgers` | Integration | Benchmark JSON counts reconcile with sender/receiver/jitter snapshots |

### FR-06 Concurrency

| Test | Type | Expectation |
|---|---|---|
| `Runtime.StartConsumerBeforeProducer` | Unit | Startup order and failure rollback leave no live threads |
| `Runtime.QueueFullPolicies` | Unit | `recv_q` full → admission drop, nonblocking; `stats_q` full → ErrorSlot, incomplete run |
| `Runtime.StopWakesAllWaits` | Unit/integration | Cancellation while sender pending/jitter waiting/receiver polling joins promptly; no detached threads |
| `Runtime.ErrorPropagation` | Unit | First error wins; no overwrite; normal shutdown joins producer-first |
| `Loopback.RawTopologyThreads` | Integration | Raw run reports 3 threads; buffered run reports 4 |
| `Sanitizer.ThreadedIntegration` | TSAN | Loopback raw+buffered tests clean under ThreadSanitizer |
| `Sanitizer.MemoryIntegration` | ASAN/UBSAN | Unit + loopback tests clean; leaks reported by LSan |
| `Loopback.LongRunOptIn` | Integration (opt-in script) | Bounded memory, clean finalize, drain, no unbounded growth |

### FR-07 CLI

| Test | Type | Expectation |
|---|---|---|
| `Cli.RequiredAndDefaults` | Unit (table) | Help/defaults/ranges match `CLI.md`; unknown/conflicting flags exit 1 |
| `Cli.FourPrdCommandsFinite` | Integration | Sender/receiver/benchmark/report commands run in finite form; report file can be fed to `report` |
| `Cli.ExitCodes` | Integration | 0/1/2/3 mapping verified for success, bad args, bind/write failure, incomplete report |
| `Cli.CompareCsvRejected` | Unit | `--format csv --compare` exits 1 |
| `Cli.SignalCleanStop` | Integration | SIGINT during standalone run stops cleanly; exit 130; no hang |

### Reproducibility and non-functional requirements

| Claim | Evidence |
|---|---|
| Same config+seed reproduces planned impairment | `Impairment.SameSeedSamePlan` + two identical loopback benchmark runs with equal planned drop/burst/reorder counts and identical config block; timing values may differ |
| Benchmarks come from real execution | Demo/benchmark artifacts include the exact command, JSON report, and matching live table; no hand-entered values |
| No memory leaks | ASan + LSan run over all tests and sanitizer loopback run; record results; Valgrind unavailable |
| Reproducible build | C++17, pinned GTest tag/hash, CMake presets documented, no build artifacts under `/home` |
| Docs exist and are accurate | Architecture, packet format, metrics/methodology, testing, README, demo script/recording; link check and command smoke test |

## 4. Deterministic vs noisy checks (do not blur)

- **Allowed exact assertions:** golden packet bytes, modular sequence outcomes, RNG draws/plan, jitter-buffer dispositions/deadline at fake times, metric formulas on fixed traces, JSON/CSV structure, exit-code semantics on parse/config errors.
- **Not allowed exact assertions on real loopback:** latency must equal configured delay, every non-dropped packet must arrive, exact out-of-order count when jitter is enabled, exact throughput, exact wall time.
- For loopback, assert invariants and reconciliation: `offered = planned_drops + send_attempts`, `send_attempts = sent_ok + send_errors`, `sent_ok = unique_arrivals + lost`, `valid_datagrams = unique_arrivals + duplicates + stale_outside_window`, buffer drain empty, exit status semantics. Duplicates are extra arrivals and are never subtracted from `unique_arrivals`/`lost`. Clearly induced holds (e.g. 200 ms delay/jitter) may be tested with ordering assertions, not exact timestamps.

## 5. Performance test matrix (PRD §8)

Run via `benchmarks/run_matrix.sh` (created in M6) against the built binary; every result is generated at run time and saved with its config/seed/environment.

| Factor | Values (suggested) |
|---|---|
| Packet rate | 100, 1000, 5000 pps (within configured limits) |
| Payload size | 64, 256, 1000, 1428 bytes |
| Buffer capacity | 64, 4096, 65536 (buffered topology) |
| Thread topology | raw (3 threads, `--playout-delay 0`) vs buffered (4 threads, e.g. `--playout-delay 40`) |
| Buffer playout delay | 0, 20, 40, 80 ms on a fixed impairment scenario |
| Impairment scenarios | baseline no impairment, loss 0/1/2/5/10%, jitter 20 ms, reorder 10% (same seeds for A/B comparison) |
| Duration | short matrix runs (e.g. 5–10 s) for iteration; 60 s runs for documented reports/demo |

No numeric throughput/p99 gate is invented in the PRD, so performance tests gate on **invariants, completion, and reproducibility of the plan**, not absolute speed. Report environment and repetitions; use same-machine sequential runs for comparisons. Long-duration soak (e.g. several minutes) is an opt-in script, not part of every `ctest`.

## 6. Sanitizers and tooling

- CMake option `-DJITTERLAB_SANITIZE=address,undefined` and `=thread` (implemented in M0 via `cmake/Sanitizers.cmake`); GCC/Clang flags appropriate for the selected sanitizer; compile with `-g -O1` for usable stacks in sanitizer builds.
- Run the full `ctest` suite in both sanitizer builds; run the loopback suite specifically under TSan. Record command + summarized output (all pass, no sanitizer reports) in `PROGRESS.md`.
- `-Wall -Wextra -Wpedantic` warnings are treated as defects for new code (not necessarily `-Werror` globally until M0 decides).
- Optional root-only Wireshark capture is a manual deliverable aid, not a test dependency. A custom dissector is deferred; capture can show the 24-byte header as UDP payload bytes matching `PROTOCOL.md`.

## 7. Final evidence pack (M6 gate)

1. Build/test output: normal, ASan/UBSan, TSan runs green.
2. Unit + loopback `ctest` summary.
3. Two same-seed benchmark runs showing identical plan/config/drops and honest timing variation.
4. Raw vs buffered comparison output from real runs with trade-off explanation.
5. Benchmark matrix CSV/JSON files plus environment metadata.
6. README command smoke test and docs links verified.
7. 60–90 second demo script/recording showing a live run and `report` output.
8. `PROGRESS.md` evidence log complete; no open blocking handoff.
