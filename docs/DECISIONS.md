# JitterLab Architecture Decision Records (ADRs)

Accepted decisions for v1. An ADR resolves PRD ambiguity or records a scope boundary; it never contradicts `PRD.md`. To change an accepted decision, add a new ADR that supersedes the old one and update affected specs and tests.

Format: **Status**, **Context**, **Decision**, **Consequences**.

---

## ADR-001 — Rename project to JitterLab

**Status:** Accepted (2026-12-29)

**Context:** The project's original working name was replaced by user request before implementation began, so no compatibility with the old name is needed.

**Decision:** Canonical brand/project name is **JitterLab**; CLI binary and lowercase identifiers use `jitterlab`; C++ namespace is `jitterlab`; CMake project `JitterLab`; packet magic is `0x4A4C` (wire bytes `4A 4C`, "JL"). The root `PRD.md` and `docs/PRD.md` are renamed accordingly. No functional identifier or doc uses the legacy working name.

**Consequences:** Root PRD and project docs agree. Tests and docs must use the JitterLab name only. The packet magic is not wire-compatible with any earlier prototype (none exists).

---

## ADR-002 — Sender-side impairment before `sendto`

**Status:** Accepted

**Context:** PRD §4C allows a controlled sender-side or receiver-side impairment layer and requires clear separation from actual measurements.

**Decision:** Apply loss, bursts, delay, jitter, and reordering only on the sender path before the real `sendto`. Receiver and loopback sockets remain real. Do not implement a second receiver-side impairment mode in v1.

**Consequences:** Dropped packets leave genuine gaps; the receiver observes real kernel/loopback effects. Planned drops are never counted as sent or wire-lost. Artificial delay is included in latency because `tx_time_ns` is captured before impairment. Receiver-side mode would require duplicate counter paths and is deferred.

---

## ADR-003 — Explicit 24-byte network-order packet header

**Status:** Accepted

**Context:** PRD §6 requires a defined packet format in network byte order and forbids relying on compiler-specific struct layout.

**Decision:** One data-packet type with a 24-byte header: magic (2), version (1), flags (1), session ID (8), sequence (4), tx timestamp (8), followed by 0–1428 payload bytes. Serialize field-by-field with explicit big-endian helpers; no packed structs. See `PROTOCOL.md`.

**Consequences:** Golden byte tests and Wireshark inspection are straightforward; 1428 payload max avoids IP fragmentation. No extensions/negotiation/authentication in v1.

---

## ADR-004 — One-sided jitter with stateless purpose-separated keyed RNG

**Status:** Accepted

**Context:** FR-03 requires configurable delay, jitter, reordering, and reproducible seeds. Library RNG distributions are not portable bit-for-bit, and one shared stateful stream couples unrelated settings.

**Decision:** `--jitter J` adds an integer offset uniformly in `[0, J]`; `t_due = slot + delay + jitter`. Decisions use pure `draw(seed, purpose, index)` built from SplitMix64 with fixed purpose constants and basis-point/integer-modulo mapping (exact algorithm in `IMPAIRMENT.md`). `std::uniform_*` and a shared mutable RNG stream are forbidden.

**Consequences:** Delay alone is a deterministic baseline; jitter is non-negative. Tests can compute a single decision from the seed without replaying prior draws. Changing jitter does not perturb loss/reorder draws. Reproducibility means identical plan decisions, not identical OS timing.

---

## ADR-005 — Reordering by adjacent-survivor pair inversion

**Status:** Accepted

**Context:** PRD FR-03 requires configurable reordering probability, and reproduction of reordering must actually change arrival order, not just add noise.

**Decision:** After loss/burst decisions, pair consecutive surviving packets. With probability `--reorder`, delay the earlier sequence's due time to `max(a.due, b.due) + 1 ns` while leaving `b.due` unchanged, forcing `b` before `a`. With `J=0`, untriggered pairs keep order and triggered pairs always invert. Earlier sequence wins exact due-time ties for untriggered pairs.

**Consequences:** One user knob, deterministic tests, no reorder-delay parameter. Jitter > 0 can also reorder naturally. `--reorder` is probability per eligible pair, not an exact observed fraction. Reorder-hold policies and Markov/loss correlations are deferred. Survivor pairing depends on loss (changing loss can change which pairs exist).

---

## ADR-006 — Fixed-length burst runs, precedence over independent loss

**Status:** Accepted

**Context:** Burst loss must be reproducible and hand-testable without introducing a full Markov model.

**Decision:** A burst trigger at an offered packet drops that packet and the next `L-1` offered packets as `burst`. While a burst is active it takes precedence; independent loss applies only outside bursts. No double classification.

**Consequences:** Exact burst lengths are easy to test; `--burst-loss q` is a per-eligible-packet trigger probability, not a target loss fraction. Markov/Gilbert–Elliott bursts and burst-loss correlation metrics are deferred.

---

## ADR-007 — Anchor-based jitter buffer, disabled by default in benchmark

**Status:** Accepted

**Context:** FR-04 requires bounded storage, sequence ordering, configurable playout delay, late handling, and stats. Per-packet `arrival + playout_delay` cannot decide when a missing lower sequence has expired.

**Decision:** Raw mode (`--playout-delay 0`, benchmark default) bypasses the buffer. When enabled, an initial playout window of `playout_delay` holds arrivals; at first release, `anchor_seq` is the lowest sequence seen in the window and `anchor_time` is the first arrival. Deadline for `s = anchor_seq + k` is `anchor_time + playout_delay + k * interval` (`interval` from required `--rate`). Release present head at deadline; expire missing head at its deadline and advance; packets behind `next_seq` or after their deadline are late; capacity overflow drops the incoming packet. Benchmark drains through known `N`; standalone receiver does not invent trailing missing sequences.

**Consequences:** Reordered packets can be restored to sequence order, missing sequences expire predictably, and playout delay is explicit. Buffered mode adds latency and can drop packets when playout < jitter; default raw runs isolate network behavior. Adaptive playout and eviction policies are deferred.

---

## ADR-008 — Exact nearest-rank percentiles with explicit sample bound

**Status:** Accepted

**Context:** FR-05 requires average and p50/p95/p99 latency, while PRD §7 requires bounded memory. Exact percentiles over an unbounded sample stream need storage proportional to the sample count.

**Decision:** Use nearest-rank percentiles over all stored samples for each latency scope. Benchmark knows `N = rate * duration` and reserves `N` samples; configured `rate * duration` is capped at 10,000,000. Standalone receiver caps at 1,000,000 samples; if exceeded, stop storing and report `percentiles_valid=false` with percentile/mean fields `null` and mark the run incomplete. No approximate sketch in v1.

**Consequences:** Complete benchmark reports have exact percentiles and bounded-by-config memory. Truncated standalone runs are visibly invalid rather than subtly wrong. Empty sample sets yield `null`, never zero.

---

## ADR-009 — Real topologies instead of fake `--rx-workers`

**Status:** Accepted

**Context:** PRD §8 lists performance tests over "different thread configurations." Adding a configurable receiver worker pool would require ordered sequence restoration, extra queues/shutdown states, and a scalability claim we have not measured.

**Decision:** v1 exposes no `--rx-workers`. It runs two genuine topologies: raw (sender, receiver, collector = 3 threads) and buffered (plus jitter stage = 4 threads), selected by `--playout-delay`. Report records topology and thread count. Ordered multi-worker validation is deferred until profiling justifies it.

**Consequences:** Performance tests exercise a meaningful architectural difference without a fake knob. Receiver sequence ordering stays single-owner and simple.

---

## ADR-010 — Baseline vs candidate is raw vs buffered playout

**Status:** Accepted

**Context:** PRD §4F requires comparison of baseline and improved implementations, but no alternative transport/algorithm is defined.

**Decision:** Compare a raw-playout baseline (`--playout-delay 0`) with a buffered-playout candidate (`--playout-delay D`) using the same sender, impairment plan, receiver, and report code. `report --compare` validates scenario compatibility and reports deltas. Documentation presents the ordering vs latency/drop trade-off; it does not claim buffering is universally better. Adaptive playout and drop-oldest policies are v2 candidates.

**Consequences:** Comparison is reproducible and meaningful without adding a second engine. "Improved" is not hardcoded; it is interpreted per metric (e.g. fewer out-of-order deliveries may cost higher latency).

---

## ADR-011 — Documentation-only bootstrap; no implementation before M0

**Status:** Accepted

**Context:** The project directory was empty aside from the PRD. The user requested naming, orchestration docs, and `/tmp` cleanup before asking for engine implementation.

**Decision:** Create docs/orchestration pack first, with all milestones and gates recorded but no placeholder C++ code. `PROGRESS.md` explicitly states no code/tests exist. Implementation begins with M0-T1 in a later agent turn.

**Consequences:** No misleading build artifacts or stub code. Docs are the contract; the first coding task is CMake + GTest + smoke test.

---

## ADR-012 — Build outside `/home`

**Status:** Accepted

**Context:** `/home` is ~99% full (~2 GB free); `/` has ~64 GB free. Build trees and fetched dependencies can consume substantial space.

**Decision:** Source and docs live under `/home/aman/projects/jitterlab`; all CMake build directories, FetchContent downloads, and generated run artifacts go under `/tmp/opencode/jitterlab-build*` / `/tmp/opencode/...`. Never download dependencies or leave build output in the project tree.

**Consequences:** `/home` stays usable; benchmark artifacts needed for deliverables can be copied selectively (small JSON/CSV/MD) after verification. Temporary `/tmp` files are disposable.

---

## ADR-013 — GoogleTest resolution with pinned fallback

**Status:** Accepted

**Context:** GoogleTest is required by PRD §6, but it is not installed on the host and `sudo` requires a password. Network access to GitHub was verified.

**Decision:** CMake tries `find_package(GTest CONFIG QUIET)` first. If missing, use `FetchContent` pinned to GoogleTest `v1.14.0` (immutable release tag/commit; add URL/tarball hash if feasible) and link `GTest::gtest_main`. No custom test harness fallback is required in v1. Record which path was used in `PROGRESS.md`.

**Consequences:** Configure works without root; build requires network only on the fallback path. No unpinned `master` dependency. A user-installed `libgtest-dev` avoids the download.

---

## ADR-014 — Canonical JSON without wall-clock metadata; fixed decimal formatting

**Status:** Accepted

**Context:** Reports are both human output and machine-readable evidence. Locale/time-dependent formatting would make identical plans produce needlessly different files.

**Decision:** JSON has fixed keys/order, integer nanoseconds/basis points/counts, fixed 6-decimal ratios/means/throughput, `null` for unavailable values, and no wall-clock generation timestamp or random run ID. CSV is export-only with fixed header; null → empty. Report parser is strict.

**Consequences:** Same-seed runs have identical config/plan blocks; timing/metric fields vary only because real measurements vary. Diffing reports is meaningful. Logging timestamps belong to console/CI output, not canonical report data. Session IDs are likewise omitted from canonical reports; see ADR-015.

---

## ADR-015 — Report schema v1 freeze, canonical ordering, and metrics

**Status:** Accepted (2026-12-30)

**Context:** Concurrent implementation exposed conflicting draft claims about environment metadata, invalid-session accounting, percentile validity, CSV column names, and comparison deltas. This ADR supersedes the draft schema assumptions (including old ADR-015/ADR-016 schema text); the v1 report, CSV, and comparison contract must be one deterministic shape.

**Decision:**

- Fixed versions: `schema_version = 1`, `model_version = 1`, `protocol_version = 1`.
- Exactly four required added fields compared to the prior draft schema: `traffic.planned_reorder_eligible_pairs`, `traffic.planned_reorder_pairs`, `delivery.delivered_out_of_order`, and `delivery.ordered_delivery_ratio`. All are required in JSON and CSV.
- Canonical report JSON/CSV excludes `session_id`, `method.build_id`, any top-level `environment` block, repetition metadata, timestamps, hostname, PID, and random IDs. Provenance lives in the external evidence bundle (ADR-016). There is no top-level `environment`; no `completeness.percentiles_valid` (`latency.percentiles_valid` is the single authority, and the CSV `percentiles_valid` column maps from it); and no `invalid_session` counter (zero-session packets are `foreign_session` and are never latched; ADR-017).
- Numeric representation: counts, latency percentiles/max/sample counts, and lateness max are integers; ratios, means, throughput, and mean occupancy are exact rationals rounded half-up/away-from-zero to six decimals with no `-0.000000`. Unavailable values are `null` (JSON) / empty (CSV). Definitions of delivery-order and accounting metrics are in ADR-018 and `METRICS_AND_REPORTS.md`.
- CSV renames the delivery overflow column to `delivery_buffer_overflow_dropped` (the buffer block keeps `buffer_overflow_dropped`), adds the new fields, and asserts a unique header (no duplicate column names). Null serializes as empty; booleans are lowercase; no locale-dependent or scientific formatting.
- Comparison deltas are exactly 30 keys shared by JSON and table: the existing 27 plus `admission_drops` (integer), `delivered_out_of_order` (integer), and `ordered_delivery_ratio` (decimal). Deltas are candidate minus baseline, `null` if either side is `null`; integer deltas serialize as exact signed decimal text and decimal deltas as fixed-6 text.

**Consequences:** JSON and CSV carry one deterministic, provenance-free schema; same-seed reports remain diffable. Provenance and environment claims move to the evidence bundle (ADR-016). Existing parsers must accept the four added fields and updated CSV header, and stop expecting `environment`, `invalid_session`, or `completeness.percentiles_valid`.

---

## ADR-016 — External evidence bundle and publication

**Status:** Accepted (2026-12-30)

**Context:** Canonical reports must stay deterministic and free of environment/invocation metadata, yet benchmark evidence still needs provenance, commands, and exact reproducibility binding.

**Decision:**

- Evidence is staged as an external bundle: `manifest.json`, `environment.json`, `commands.txt`, and canonical reports/CSVs. `environment.json` records the stable host/build fields; `commands.txt` records exact invocations/repetition; the MANIFEST records provenance. None of this is embedded in the canonical report.
- `manifest.json` binds each report one-way via `report_file` and `report_sha256` (the manifest references the report and its hash; the report does not reference the manifest).
- `jitterlab benchmark --json-out` defaults to CWD-relative `results.json`; `--csv-out` remains optional.
- Benchmark scripts stage raw outputs under `/tmp/opencode/jitterlab-results/`.
- Only an allowlisted, verified bundle (reports validated, hashes verified, no stray/unlisted files) is published to `benchmarks/results/v1/`.
- The results MANIFEST provenance lives in the bundle, not in the canonical report.

**Consequences:** Reports remain deterministic and portable; provenance is auditable without contaminating canonical JSON/CSV. Publishers must hash and allowlist explicitly; unverified or ad-hoc artifacts never land in the published results tree.

---

## ADR-017 — Protocol validation, zero-session, and tracking window

**Status:** Accepted (2026-12-30)

**Context:** Draft protocol text had a zero-session structural category, a receiver-sized tracking window, and ambiguous stale/duplicate precedence. These produced non-uniform counters and possible misclassification of zero-session and out-of-range packets.

**Decision:**

- Validation order is stop-at-first: `invalid_short` → `invalid_oversized` → `invalid_magic` → `invalid_version` → `invalid_flags` → `invalid_payload_size` → `foreign_session` → `valid`. There is no `invalid_session` category.
- Zero session is never latched and is classified as `foreign_session` (as is a nonzero session that does not match the accepted/latched session). CLI `--session-id 0` is a usage error; `--session-id` exists only on `sender` and `receiver`, never on `benchmark`.
- The tracking window is fixed at `W = 2^24` sequences (not `2^20`, not sized from `N`). Benchmark receivers additionally know the expected sequence range `[0, N)`; out-of-range sequences are stale. A complete benchmark run requires `stale_outside_window == 0`.
- Classification precedence: stale check before duplicate check (stale takes precedence over duplicate). A gap-filling arrival behind the highest sequence seen is `out_of_order` (unique), not duplicate.
- Replace "never reused" wording with: sequences are consumed once per offered packet and wrap modulo `2^32` only after `2^32` offers; a new session starts at sequence 0 with a new session ID.
- Define modular `seq_diff(a, b)` safely without signed overflow or implementation-defined casts: `d = uint32(a - b); d <= 0x7FFFFFFF ? int32(d) : -int32(0x100000000ULL - d)`. Exact half-range (`0x80000000`) is unordered and treated as stale.
- Clock sign rule: a violation is `t_recv < t_tx` (compare unsigned timestamps before subtraction). Violating unique arrivals are excluded from wire latency, delivery latency, and jitter, counted once per unique violating arrival in `clock_violations`, and mark the run incomplete. A complete report requires `clock_violations == 0`.

**Consequences:** One validation taxonomy and one tracking window apply to standalone and benchmark receivers; zero-session traffic cannot poison session statistics; stale/duplicate/out-of-order outcomes are deterministic under wraparound and expected-range limits.

---

## ADR-018 — Runtime ownership, signals, deadlines, outcomes, and accounting

**Status:** Accepted (2026-12-30)

**Context:** The runtime needs one cancellation authority, deterministic terminal outcomes, bounded teardown, and unambiguous packet accounting across sender, receiver, buffer, and collector. This supersedes the deferred-watchdog position of the old ADR-017; v1 now has derived bounded deadlines rather than an unbounded drain.

**Decision:**

- A single orchestrator-owned `RunControl` owns stop/cancel state, the first terminal cause, and error reporting. Signal handlers only set a lock-free signal flag; the orchestrator polls it, owns `RunControl`, and calls `wake_all()`. A second signal calls `_exit(128 + sig)`. `SIGPIPE` is ignored.
- All waiting is bounded to at most 5 ms polls plus `wake_all()`; readiness barriers precede sender start; joins are producer-first (sender → receiver → jitter → collector). The benchmark orchestrator owns and closes the sockets; workers never close another thread's socket. First terminal cause wins.
- Derived deadlines: sender stops at `max_due + 5 s`; receiver stops 500 ms after sender completion (post-sender grace); jitter stops at `last_deadline + 5 s`. These bound drain/teardown without assuming an unbounded wait.
- A finalized run always writes JSON (including aborted/signal outcomes); CSV is written only for a `completed` run with clean checks.
- Send accounting per surviving packet: `send_attempts = sent_ok + send_errors`. `EINTR`/`EAGAIN` readiness retries do not add attempts. Fatal send errors abort the run with exit 2. Completed runs require `send_errors == 0`; transient errors such as `ENOBUFS` increment `send_errors`, prevent a completed verdict, and leave the run incomplete.
- Scheduler lateness is computed over all send attempts including failed sends, clamps at 0 (`max(0, t_send - t_due)`), and is `null` only when `send_attempts == 0`.
- `expired_missing` is a buffer-view count only; it is never added to `lost`. Occupancy mean is time-weighted only from first admission to the release that empties the buffer, and is `null` if there was no admission or a residual remains. Throughput numerators include packets drained after the offer window.
- `delivered_out_of_order` counts delivered packets whose sequence is before the then-highest delivered sequence (raw delivery matches `out_of_order`; buffered delivery is 0 because playout releases in order). `ordered_delivery_ratio = (delivered - delivered_out_of_order) / delivered`, `null` when `delivered == 0`.
- A complete report requires `status == "completed"`, `stale_outside_window == 0`, `clock_violations == 0`, `send_errors == 0`, `all_offers_resolved == true`, `stats_queue_overflow == false`, `latency.percentiles_valid == true`, and an empty `completeness.checks` recomputed by validation.

**Consequences:** Teardown is bounded and race-free; signals and errors resolve to one terminal cause; accounting identities and completion checks agree across JSON, CSV, table, and compare. The old watcher-thread/sigtimedwait design is superseded by the handler-only flag.

---

## ADR-019 — Jitter scheduling (ADR-007 clarification) and CLI/report UX contract

**Status:** Accepted (2026-12-30)

**Context:** ADR-007 left integer-interval truncation drift and expiry-bound wording ambiguous, while the CLI/report surface needed a precise grammar, presentation, exit precedence, parser limits, and comparison contract.

**Decision:**

- **Jitter scheduling (clarifies ADR-007):** cumulative rational deadlines are `anchor_time + playout_delay + floor(k * 1e9 / rate_pps)`. This replaces the `k * interval` wording in ADR-007 (exact only when the rate divides 1e9). The buffer uses a unified expiry bound: `known_end_sequence_exclusive` in benchmark mode and the observed frontier standalone. `BufferConfig.known_end_sequence_exclusive` is retained source-compatibly. Buffer event times are scheduled deadlines, not wall-clock observations. The initial playout window is half-open `[first_arrival, first_arrival + playout_delay)`; deadlines are processed before arrivals at an equal timestamp, so an arrival at `t_recv == deadline` is late/duplicate and is never admitted. Standalone stop leaves residual occupancy without flush or trailing-sequence invention.
- **CLI/UX:** strict long-option grammar (`--name value`, documented long names only, no short options, no abbreviations, no `--name=value`, no positional operands; duplicate options rejected). Exact percent, millisecond-integer, and strict loopback IPv4 literal validation. `--help`, `COMMAND --help`, and `--version` are supported; `-h`, `-V`, and the `help` alias/command are removed. Primary results go to stdout; diagnostics/progress go to stderr. Output is ASCII-only, at most 79 columns, no ANSI/color. Table formatting shows `n/a` for nulls, 2 decimal places for percentages, and 3 decimal places for milliseconds, throughput, and mean occupancy; JSON/CSV keep canonical integer/fixed-6 forms.
- **Report exit precedence:** usage 1 (including `--format csv --compare`, checked before reads) → read I/O 2 → schema/limits 3 → incomplete/inconsistent 3 → incompatible compare 1 (only after both inputs are valid) → success 0. Stdout is empty on every nonzero exit. A table failure block is emitted only for `--format table`; JSON/CSV emit nothing on exit 3. There is no `compatible:false` JSON: incompatible comparisons emit nothing and exit 1.
- **Comparison:** `report --compare` accepts canonical JSON only; direction is raw baseline (`--compare`) → buffered candidate (`--input`). Must-match fields: all scenario fields (config except `playout_delay_ns` and `buffer_capacity_packets`), all `method` fields, and planned loss/burst/reorder counts. Evidence-grade comparisons additionally require matching manifest, binary, and `environment.json` stable fields from the evidence bundle (not the canonical report).
- **Parser limits and decimal grammar:** 1 MiB input, depth 64, 4096-byte decoded strings, 64-byte number tokens, 32 object members, 64 array elements; strict UTF-8; reject BOM, duplicate decoded keys, unknown/missing keys, and trailing content. Integer fields require strict integer tokens. Six-decimal fields accept finite nonnegative JSON numbers whose exact decimal value is a multiple of `0.000001` (for example `0`, `0.0`, `0.95`, `9.5e-1`), normalized to fixed-6; reject higher precision, negative values, and overflowing lexemes. The parser accepts structurally valid incomplete/aborted/failed-check reports; `validate_report` recomputes checks from the model without trusting stored status/checks.
- **Jitter samples:** `samples = max(0, n - 1)` where `n` is the non-violating unique arrival count; complete runs have zero clock violations, so this equals `max(0, unique_arrivals - 1)`.
- **M0 gate and verification baseline:** M0 requires configure+build+run in Debug, ASan/UBSan, and TSan; `gtest_discover_tests` with `PRE_TEST`; `enable_testing()`; `-fno-sanitize-recover=all`; `-Werror` for project targets; GCC sanitizer builds; TSan run via `setarch "$(uname -m)" -R ctest ...`; and CMake presets `debug`, `asan-ubsan`, `tsan`. Verification oracles are golden literal JSON/CSV fixtures, an independent Python SplitMix64/`draw` reference, hand-derived accounting fixtures/tamper tests, an OS `/proc/self/task` thread-count oracle, and a fake-clock wait seam. Every behavior test is classified as `OBSERVED red→green` or `never-seen-red`.

**Consequences:** Buffer deadlines match the sender's exact rational slot formula and avoid cumulative drift; expiry behavior is consistent between benchmark and standalone modes. CLI parsing, table layout, exit codes, and report validation have one testable contract, and comparison claims distinguish canonical compatibility from evidence-grade bundle compatibility.
