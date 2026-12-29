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

**Consequences:** Same-seed runs have identical config/plan blocks; timing/metric fields vary only because real measurements vary. Diffing reports is meaningful. Logging timestamps belong to console/CI output, not canonical report data.
