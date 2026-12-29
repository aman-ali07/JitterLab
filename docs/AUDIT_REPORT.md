# JitterLab — Prioritized Audit & Oracle Verification Report

**Date:** 2026-12-29
**Scope:** `/home/aman/projects/jitterlab` (binding docs and, where present during verification, frozen headers and partial implementation).
**Method:** 14 independent read-only `explorer` units followed by 7 parallel read-only `oracle` verification clusters. No audit agent edited repository files.

> **Live-workspace caveat:** implementation files and `docs/PROGRESS.md` changed while the audit was running (a concurrent implementation swarm is active). Findings below are verified against the binding docs and the partial headers/code observed by the oracles. Re-check code line numbers against the final merged tree; the documentation contracts are unchanged.

## 1. Verdict Summary

- **14 explorer units completed:** PRD, protocol, impairment, metrics/reports, architecture/buffer, CLI, testing, roadmap, ADRs, orchestration, M0 environment, cross-doc consistency, benchmark reproducibility, and boundary robustness.
- **7 oracle verification clusters completed:** report/schema, runtime architecture, roadmap/ownership, impairment determinism, CLI/robustness, benchmark reproducibility, and protocol validation.
- **No critical runtime defect was observed** (implementation was incomplete during verification). The audit found **contract-level blockers** that would force implementing agents to guess or would make required evidence unproducible.
- **Highest-risk themes:**
  1. Protocol validation and sequence-tracking semantics are under-specified (clock sign inversion, zero-session gap, undefined window, validation precedence).
  2. Report/metrics accounting has contradictory identities (`stale_outside_window` vs `lost`, `expired_missing`, clock-violation counting, CSV/schema collisions, jitter recurrence).
  3. Buffered runtime has no wire-arrival telemetry path, and drain/grace/shutdown/memory contracts are incomplete.
  4. Impairment "exact plan" includes absolute `start_ns`, which is not reproducible across runs.
  5. Schema lacks required plan/environment/mean/delta contracts before it is frozen.
  6. Roadmap/orchestration still contain stale task IDs, circular freeze timing, and ownership/build-directory gaps even though live `PROGRESS.md` already deviates to work around them.

## 2. P0 — Fix Before Freezing Interfaces/Schema or Merging Runtime

### P0-1. Protocol validation and sequence tracking

| Finding | Severity | Oracle verdict | Evidence | Concrete resolution |
|---|---|---|---|---|
| Clock-violation predicate is inverted | High | Confirmed | `docs/PROTOCOL.md:68` calls negative `tx_ns - rx_ns` a violation; normal packets have `rx_ns > tx_ns`. Contradicts `docs/METRICS_AND_REPORTS.md:46,81` (`t_recv < t_tx`). | State: compare unsigned first; `t_recv < t_tx` (equivalently `tx_ns > rx_ns`) is a violation. Count **once per unique packet**, exclude from wire latency, wire jitter, and delivery latency. Never subtract before comparing. Add tie/count tests. |
| Zero `session_id` has no receiver category; CLI allows it | Medium–High | Confirmed | `docs/PROTOCOL.md:16` requires nonzero; `:76-84` has no zero row/counter; `docs/CLI.md:8,22,36,42` accepts any U64. Current protocol code rejects zero only on encode, not decode. | Add structural category `invalid_session` (checked before session filtering), update `invalid_total`/JSON/CSV/`ValidationError`/tests, reject `--session-id 0` at CLI (exit 1) for sender and receiver. |
| Active tracking window is undefined and ambiguous | High | Confirmed; existing header defaults to `1<<20` | `docs/PROTOCOL.md:55-62` only says "e.g. half-range / configured window"; no ordering for stale check; aged-out duplicates can become `out_of_order`. `protocol.hpp:82-91` de facto uses `2^20`. | Specify a fixed/protocol window `W` (recommended `2^20`; benchmark may size from `N`) and a ring/bitmap with portable `seq_diff`. Order: ahead → stale (`age >= W`, including half-range tie and aged-out duplicates) → duplicate → out-of-order → in-order. Add boundary tests. |
| Validation precedence vs disjoint counters | Medium | Confirmed in docs; current code already separates session filter | `docs/PROTOCOL.md:74-84` lists stateful `foreign_session` inside "stateless" validation and gives no first-match precedence; `docs/METRICS_AND_REPORTS.md:38-48` requires disjoint categories. | Publish ordered first-failure-wins pipeline: `short → oversized → magic → version → flags → zero session → configured payload size → (post-structural) session filter`. Malformed foreign packets get their structural category. Add compound-fault vectors. |
| `invalid_payload_size` enforcement is optional/ambiguous | Medium | Confirmed | `docs/PROTOCOL.md:84` hedges "if a fixed payload size is enforced"; `docs/CLI.md:34-44` has no receiver `--payload`; `docs/TESTING.md:40` expects mismatch counter. Oversized wording could be misread as `24 + configured payload`. | State oversized is strictly `> 1452` (`kMaxPayload = 1428`, never configured payload). Benchmark enforces expected `--payload`; standalone receiver enforces nothing in v1 (`invalid_payload_size` always 0). Align tests. |
| "Sequence never reused" contradicts modulo-2^32 wrap | Low | Confirmed (only >2^32-offer standalone runs) | `docs/PROTOCOL.md:49` vs `:17,53`; benchmark cap 10M cannot wrap. | State sequence = offered ordinal mod 2^32 and cap a valid session at 2^32 offers; standalone sender must end session or require new receiver/ID before reuse. |
| `diff(a,b)=static_cast<int32_t>(a-b)` is implementation-defined in C++17 | Low | Confirmed (not UB) | `docs/PROTOCOL.md:51-52`; half-range tie untested (`TESTING.md:42`). | Specify portable modulo-2^32 to signed-range conversion; exact half-range (`0x80000000`) is unordered and classified stale by the window rule. Add boundary tests. |
| CSPRNG failure/EINTR/short-read and explicit-ID reuse lifecycle missing | Medium | Confirmed | `docs/PROTOCOL.md:41-45`; `docs/CLI.md:8,22,28`. | Loop `getrandom` for 8 bytes, retry `EINTR`, redraw zero; on failure abort startup (exit 2), never fall back to weak PRNG. Document that reusing `--session-id` against a latched receiver is unsupported; use a new ID or receiver. |
| Zero-length datagram / `MSG_TRUNC` semantics missing | Medium | Confirmed (truncation largely already specified) | `docs/PROTOCOL.md:87`; `docs/ARCHITECTURE.md:111,137`. | `recvfrom` returning 0 is a zero-length datagram: capture `t_recv`, increment `datagrams_total`, classify `invalid_short`, continue. With `MSG_TRUNC`, classify using kernel-reported true length; never validate a truncated prefix; drain until `EAGAIN`, retry `EINTR`. |

### P0-2. Report schema, metrics, and accounting

| Finding | Severity | Oracle verdict | Evidence | Concrete resolution |
|---|---|---|---|---|
| `expired_missing` falsely equated with wire loss; range/reconciliation undefined | High | Confirmed | `docs/METRICS_AND_REPORTS.md:56,61`; `docs/IMPAIRMENT.md:19-21`; `docs/DECISIONS.md:87`. Planned drops, admission drops, and later `late_dropped` arrivals can all appear in `expired_missing`. | Define `expired_missing` as buffer missing-head expiries over `[anchor_seq, N-1]` for benchmark drain (0 when no anchor). Remove "correspond to wire-lost"; define late-after-expiry both counted; keep unique-arrival fate identity at `:61` only. |
| `stale_outside_window` contradiction with `lost` | High | Confirmed | `docs/METRICS_AND_REPORTS.md:44,48,55`; `docs/PROTOCOL.md:55,62`; `docs/TESTING.md:129`. Stale valid arrivals are excluded from `unique_arrivals`, so residual `lost = sent_ok - unique_arrivals` counts them as lost. | Make `stale_outside_window == 0` mandatory for complete benchmark claims (size window to cover `N`, else incomplete/exit 3). Use `lost = sent_ok - unique_arrivals` only for complete runs with zero stale arrivals. |
| Jitter recurrence has a truncation dead-zone; `n=0` underflows | High | Confirmed | `docs/METRICS_AND_REPORTS.md:103-110`; `docs/TESTING.md:82`. | Use exact integer fixed-point: `samples = n>=2 ? n-1 : 0`; `S=16*J` starting 0; per transition `A=abs(transit_i-transit_{i-1})`, `dec=(S+8)>>4`, `S=S+A-dec`; report `J=(S+8)>>4`; null when `n<2`. No signed division/float. |
| `session_id` required by PROTOCOL but absent from deterministic report schema | Medium | Confirmed (ADR-014 nuance) | `docs/PROTOCOL.md:45` vs canonical JSON/CSV `docs/METRICS_AND_REPORTS.md:130-203,215-232`; `docs/DECISIONS.md:171`. | Minimal resolution: amend `PROTOCOL.md:45` so canonical benchmark JSON/CSV do not include random `session_id`; print it only in human/sender diagnostics. (Alternative: add a non-compared provenance field, but that breaks ADR-014 same-seed diffability unless explicit `--session-id` is required.) |
| CSV duplicate column and undefined `buffer.admitted` / overlapping JSON fields | High | Confirmed | `docs/METRICS_AND_REPORTS.md:170,174,193,223,230`. | Rename delivery `buffer_overflow_dropped` to `overflow_dropped`; define `buffer.admitted = unique_arrivals - admission_drops`; require exact aliases `buffer.delivered == delivery.delivered`, etc.; raw mode buffer fields null; fix parser/check tests. |
| Mean/rounding representation conflict and formatting ambiguity | High | Confirmed (cross-doc) | `docs/DECISIONS.md:171`, `docs/METRICS_AND_REPORTS.md:82,127,162,180-183,187-189`. ADR says all means 6-decimal; metrics says latency integer ns; example uses `0.0`. | Freeze per-field table: counts/ns integers, ratio/throughput/mean-occupancy fixed 6 decimals, latency/lateness means explicitly integer or 6-decimal; define exact integer/rational tie rounding and canonical lexical formatting; update example/tests. |
| Completeness/status/check set not enumerated | High | Confirmed | `docs/METRICS_AND_REPORTS.md:198-209`; `docs/CLI.md:88,106-109`; `docs/ARCHITECTURE.md:136`. | Add normative status precedence (`aborted` > `incomplete` > `completed`), exhaustive ordered check identifiers/predicates/strings, identity checks, flag/check consistency, and error-text representation (stderr-only or schema field). |
| Compare/invalid-report behavior and delta schema under-specified | Medium | Confirmed (partly) | `docs/METRICS_AND_REPORTS.md:207-213,238-257`; `docs/CLI.md:97-110`. | Order: read error 2 → schema/status/check failure 3 → scenario incompatibility 1 → success 0. Define per-format failure stdout/stderr; allow only completed clean reports; enumerate fixed delta keys/types/order (`candidate - baseline`, null propagation); emit no `compatible:false` JSON unless defined. |
| Planned reorder count/plan summary missing | High | Confirmed | `docs/IMPAIRMENT.md:115,126`; `docs/TESTING.md:119`; `docs/METRICS_AND_REPORTS.md:159-164`; only loss/burst counts exist. | Add `planned_reorder_pairs` (selected/triggered pairs) to traffic JSON + CSV + parser; no full per-packet dump needed. Optionally a compact `plan` summary block. |
| Environment metadata required but absent from report schema | High | Confirmed | `docs/IMPAIRMENT.md:128`; `docs/ROADMAP.md:90`; `docs/TESTING.md:133,160`; canonical schema has no environment block. | Add deterministic fixed-key `environment` block (OS/kernel/arch/CPU/logical CPUs/compiler/build type/sanitizers) — no timestamps/random IDs; parse/write/compare rules explicitly exclude it from compatibility matching. |
| Repetition/command traceability absent | Medium | Confirmed | `docs/ORCHESTRATION.md:138-139`; `docs/TESTING.md:133,145`; no `argv`/repetition field. | Add deterministic `invocation` (`argv`, `repetition_index`, `repetition_count`) or a validated manifest; add `--repetition-index`/`--repetition-count` with range validation. |

### P0-3. Runtime architecture and lifecycle

| Finding | Severity | Oracle verdict | Evidence | Concrete resolution |
|---|---|---|---|---|
| Buffered topology has no wire-arrival telemetry path | High | Confirmed | `docs/ARCHITECTURE.md:37,94-95` vs `docs/METRICS_AND_REPORTS.md:41-48,78,97,101`. Admission-dropped arrivals never reach jitter; delivery order is not arrival order. | Receiver emits `WireArrival{seq,t_recv,t_tx,arrival_ordinal}` to `stats_q` for every unique arrival in both topologies, before/independent of `recv_q` admission. Collector computes wire latency/jitter only from these events. Add buffered test. |
| Jitter input/config, `t_playout`, and deadline ties undefined | High (timing) / Medium (docs) | Partly confirmed | `docs/ARCHITECTURE.md:95,127,150`; `docs/DECISIONS.md:87`; `docs/METRICS_AND_REPORTS.md:57,79,122`. Known `N` is absent; delivery timestamp not defined; exact-deadline tie undefined. | Pass immutable `BufferConfig` + known end range; receiver owns `t_recv`, jitter never re-timestamps. Define `t_playout` (prefer scheduled deadline, consistent with header) and occupancy endpoints; process arrivals at `t_recv == deadline` before expiry/release; order ready entries by `(deadline, sequence)`. |
| Drain/grace/watchdog definitions conflict/undefined | High | Confirmed | `docs/ARCHITECTURE.md:125-126`; `docs/IMPAIRMENT.md:133`; `docs/METRICS_AND_REPORTS.md:55`; `docs/CLI.md:109`. "Configured drain deadline" and "watchdog" have no values; sender abandonment breaks `offered` identity; receiver grace formulas differ. | Normal path: sender drains heap to empty; no silent abandonment. Bound `max_due_offset = slot_(N-1)+delay+jitter+1ns`. Define receiver post-join grace as bounded fixed/quiet window (e.g., 100ms or derived) and let jitter drain playout deadlines. Define optional watchdog formula/owner/state and exit 3 on expiry. |
| Single stop flag conflates drain/cancel/error; signal wakeups unsafe; error-path finalization unspecified | High | Confirmed; normal order sound if literal | `docs/ARCHITECTURE.md:93-95,109-111,126-136`; `docs/CLI.md:11`; frozen `runtime.hpp` has one `cancel` atomic and untimed queue waits. | Separate `cancel` from per-stage drain/close; add controller that sets reason under mutex and notifies all. Normal order producer-first as documented; error order: ErrorSlot → cancel/wake → join sender/receiver/jitter → close queues → collector finalize → join collector. Signal handler only writes flag/self-pipe; monitor thread performs wake. |
| Memory bounds/handling under max legal config unspecified | High worst-case / Medium generally | Partly confirmed | `docs/ARCHITECTURE.md:11,93-95,162`; `docs/IMPAIRMENT.md:37,47`; `docs/DECISIONS.md:99`; `docs/CLI.md:44,77`. Full `ImpairmentPlan` ~480MB at 10M, sample reserves ~160MB; sender due-heap full-datagram retention could reach GBs. | Specify compact runtime records (no duplicated payloads in due heap/queues/buffer; token/template only), document/budget worst-case memory, validate before run, and catch `std::bad_alloc` in threads → ErrorSlot/aborted report/exit 2. |
| `recv_q` 4096 ingress capacity hidden from CLI | Medium | Partly confirmed | `docs/ARCHITECTURE.md:27,107`; `docs/CLI.md:41-44,76-77`. Documented internally, missing from CLI/help; transient backpressure, not a hard admission cap. | State fixed ingress capacity/admission-drop behavior in CLI/`--help`, or size it from `--buffer-capacity` with documented memory trade-off. |
| `clock.cpp` failure semantics / `metrics.cpp:225` tautology | Medium (code defect) | Oracle-observed in partial code | Oracle noted `src/metrics.cpp:225` compares `inputs.buffer_overflow_dropped != inputs.buffer_overflow_dropped`; `src/clock.cpp` failure path needs review. | Replace tautology with real reconciliation between delivery/buffer values and add a regression test; re-verify clock failure handling in final merged code. |

### P0-4. Impairment determinism

| Finding | Severity | Oracle verdict | Evidence | Concrete resolution |
|---|---|---|---|---|
| Absolute `t_due` using runtime `start_ns` breaks exact-plan reproducibility | High | Valid | `docs/IMPAIRMENT.md:41,44,126`; `docs/TESTING.md:58`; partial `src/impairment.cpp:72,80,109`. Same-seed runs start at different monotonic epochs. | Define canonical plan as offsets from epoch: `slot_offset_i=(i*1e9ULL)/rate`, `due_offset_i=slot_offset_i+delay+jitter`. Reproducibility compares offsets/decisions/pairs/counts, never absolute timestamps. Runtime adds `start_ns`. |
| Reorder requires lookahead/full pre-pass; order unspecified | Medium | Valid | `docs/IMPAIRMENT.md:79,99,104,47`; `docs/ARCHITECTURE.md:93`. Releasing `a` needs survival/jitter of `b`. | State planning is a pure pre-pass finalizing all `N` decisions/pairs before first offer; executor only schedules. Document O(N) plan memory (~480MB at 10M) and finite-`N` standalone limitation (or define streaming lookahead with buffer budget). |
| Scheduler lateness self-contradictory; denominator undefined | Medium | Valid | `docs/IMPAIRMENT.md:16`; `docs/METRICS_AND_REPORTS.md:28-29`. "clamped at 0... signed or non-negative as specified"; mean population unclear. | Freeze formula: `late_ns=max(0,t_send-t_due)`, `scheduler_late_sends=count(t_send>t_due)`, mean/max over all send attempts (include failed attempts), null iff attempts==0; delete signed option. |
| Percentage grammar/conversion unspecified | Low | Partially valid; current code exact | `docs/IMPAIRMENT.md:28-37`; `docs/CLI.md:8-9`; `src/cli.cpp` already parses integer bp. | Document bare-decimal grammar (e.g. `^[0-9]+(\.[0-9]{1,2})?$` + range check) and exact integer conversion (`whole*100+frac_bp`); no float, no `%` suffix; reject >2 decimals/signs/exponents/NaN/inf/whitespace. Do not use `floor(stod*100)` (`0.29*100=28.999...`). |
| Slot arithmetic wording / overdue catch-up ambiguity | Medium (overdue) / Low (wording) | Partially valid; current arithmetic correct | `docs/IMPAIRMENT.md:41,47,106`; `src/impairment.cpp` uses 64-bit integer. | Document `uint64_t` formula explicitly (no `1e9` double/32-bit). Define scheduler: release all due entries (`due<=now`) in `(due, offer_ordinal)` order, never shift future due times; "no catch-up burst" means future slots not compressed, not one-send-per-wake. |
| 32-bit RNG index / raw sequence tie-break at wrap | Low | Latent spec issue only (unreachable under 10M cap) | `docs/IMPAIRMENT.md:71,106`; `src/impairment.cpp:147-154`. | Use 64-bit offered ordinal consistently for RNG and tie-breaking; map to wire sequence only at encode. This changes no golden test under the 10M cap and remains valid for unbounded sessions. |

## 3. P1 — Process, CLI, and Benchmark Contracts

### P1-1. Roadmap, task graph, and ownership

- **Task IDs drift from `PROGRESS.md`:** `ROADMAP.md:20-23,32-35,43-44` vs initial `PROGRESS.md:35-39`. Make ROADMAP the canonical task table and copy IDs/scopes verbatim. `M3-T3` and `M1-T5` are not cleanly assigned in the live board.
- **Circular freeze / missing report dependency:** `ROADMAP.md:35` freezes headers after M1 implementation; `ROADMAP.md:66` needs a `Report` model before `ROADMAP.md:77` creates it; `ORCHESTRATION.md:17-31` omits lane D from the graph. Add an explicit M0 contract-freeze gate; split D1 report core (before M4) from D2 renderers/compare; split oversized `M4-T3`, `M5-T1`, `M5-T2`.
- **Ownership/build isolation:** `main.cpp`, `test_cli.cpp`, `benchmark.cpp`, `tests/support/fake_clock.hpp`, `fake_transport.hpp`, verifier-owned test file, demo/docs owner, and sanitizer CMake ownership are inconsistent across AGENTS/ORCH/ROADMAP. Name a single CMake/progress integrator, give each lane its own build dir `/tmp/opencode/jitterlab-build-<lane>`, and isolate lanes with branches/worktrees. Add verifier tasks (M1-V…M6-V).
- **Deferred list incomplete:** `ORCHESTRATION.md:143-152` omits receiver-side impairment, drop-oldest/eviction, standalone report merging, `--count`/capture/CSV-input flags, Lua/tshark dissector, and auth/MAC recorded elsewhere.
- **Governance:** revert live process drift that started E/M4 before M0 and pure-core gates are complete; do not let runtime success mask ungated core. Clarify AGENTS: parallel agents return handoff only and never edit `PROGRESS.md`.

### P1-2. CLI and transport contracts

- **CLI global grammar missing:** add `--help/-h` (stdout, exit 0), `--version` (stdout, exit 0), no-args/unknown command (stderr, exit 1), per-command help. `cli.hpp:11` already assumes `--help`.
- **Port/host policy missing:** port decimal `1..65535` (standalone reject 0; benchmark internally binds ephemeral 0); host/bind IPv4 literal only via `inet_pton`, reject hostnames/IPv6/non-loopback (matches same-host clock contract). Reject `--session-id 0`.
- **Inert vs conflicting flags:** validate every supplied flag; valid inert flags are accepted/recorded (raw `--buffer-capacity`, receiver raw `--rate`, `--burst-length` with `--burst-loss 0`), while genuinely conflicting identical `--json-out`/`--csv-out` paths are usage error 1. Decide/allow self-comparison (`--input == --compare`) explicitly.
- **Exit precedence and report failure formats:** benchmark usage 1 (no report) → signal 130/143 → runtime/I/O/write failure 2 → integrity 3 → 0; launched runs always attempt JSON; CSV only on completed exit 0 and ideally atomic. `report`: usage 1 → read 2 → schema/status/check 3 → incompatibility 1 → output I/O 2 → 0. Define no-normal-stdout on exit 3 and stderr diagnostics.
- **Transport errno policy:** `EINTR` retry; `EAGAIN`/`EWOULDBLOCK` poll/wait; per-packet `ENOBUFS` increments `send_errors` and continues (state whether nonzero makes incomplete — docs imply not); setup/descriptor/poll/permanent errors (`EBADF`, `ENOTSOCK`, `EACCES`, `EPERM`, `EMSGSIZE`, `EPIPE`) fatal via ErrorSlot/exit 2. Ignore/handle SIGPIPE; don't rely on SIGPIPE exit 141.
- **Standalone lifecycle:** define sender/receiver status and exit mapping for `send_errors`, `clock_violations`, sample cap, signal aborts; receiver `--duration` with zero packets currently waits forever (`CLI.md:40`) — document or bound it.
- **Output paths:** keep default `--json-out results.json` for PRD compatibility but state it is CWD-relative and document all examples with `/tmp/opencode/...`; reconcile M6 `benchmarks/results/` as a curated copy from `/tmp/opencode/jitterlab-results/` per ADR-012.

### P1-3. Benchmark, demo, and tests

- **Compare example is guaranteed to fail:** `docs/CLI.md:123-126` candidate has `--duration 30`, loss 0, jitter 0 vs baseline `60`, loss 5, jitter 20; `METRICS_AND_REPORTS.md:239` requires match. Fix to identical scenario/seed, differing only in playout/topology.
- **Demo duration:** `PRD.md:289`/`ROADMAP.md:93` require 60–90s; `TESTING.md:143` and CLI example imply two 60s runs (>120s). Define **15s × 2** demo commands explicitly in ROADMAP/TESTING/CLI and keep 60s as a separate validity example.
- **Matrix:** "suggested" values in `TESTING.md:135-145` leave scope/time unbounded. Freeze a minimal OFAT matrix (oracle example: 20 runs × 10s, seed 1, Release build, one reproducibility pair with identical impairment config); label extra sweeps optional and record a time budget.
- **Reproducibility pass/fail:** define exact equality for config/method/threading (plus environment for same host/binary) and plan summary counts; observed counters/latency/jitter/throughput may differ and are never equality-gated. Remove "within documented tolerance" (`ORCHESTRATION.md:138`) or replace with "no numeric timing tolerance."
- **Release build:** benchmark/demo/matrix must use `-DCMAKE_BUILD_TYPE=Release` (`/tmp/opencode/jitterlab-build-release`); Debug only for tests. Record build type/sanitizers in environment metadata. CMake currently sets no default build type.
- **Test gaps to add:** RNG golden vectors (published fixed cases), sample-cap incomplete path, clock-violation/negative-latency path, induced jitter and reorder loopback tests, standalone no-invented-trailing test, buffered-receiver-requires-rate, queue-full tests with injected small capacity, SIGTERM 143/atomic write failure/malformed JSON parser limits, sanitizer `-fno-sanitize-recover=all` + halt options, per-test ctest timeouts, soak script definition, canonical JSON golden fixture/byte-stability, singleton metrics, and CSV/JSON mapped-field equality scope.
- **Matrix artifact policy:** generate raw artifacts under `/tmp/opencode/jitterlab-results/`; copy only curated small verified JSON/CSV/manifest to `benchmarks/results/`.

## 4. Oracle Corrections to Initial Explorer Claims

Several first-pass findings were narrowed or refuted by verification; do not propagate the overstatements:

1. **Tracking window is not "unbounded"**: frozen `protocol.hpp` defaults to `2^20`; real issues are the undocumented default and whether it covers legal max delay/jitter span (~12M sequences at 100k pps) and stale accounting.
2. **Jitter buffer payload retention is unsupported by the frozen API**: `jitter_buffer.hpp` passes only tokens/metadata; GB-scale risk is mainly sender due-heap/full-plan representation if it stores datagrams.
3. **Normal teardown order is sound if implemented literally**: the concrete race is the forced-stop/error path, single stop predicate, and collector exiting on stop before queue close; signal wakeups lack a safe controller path.
4. **Jitter "omits config" is mostly a docs table omission**; the genuinely missing runtime datum is known `N`/drain range and timing semantics.
5. **`recv_q` 4096 is documented in architecture/metrics**, just missing from CLI/help; it is transient backpressure, not a hard admission cap.
6. **`session_id` is not explicitly named by ADR-014**; the conflict is that a CSPRNG-random per-run ID cannot sit in a deterministic canonical report.
7. **Percentage float risk is not in current code** (`cli.cpp` parses integer basis points); it is a spec/implementation-hazard note only.
8. **`diff` cast is implementation-defined, not UB**, and target compilers behave as intended.
9. **Truncation is already mostly specified** (`PROTOCOL.md:87`, `transport.hpp:25-27`); zero-length datagrams and errno policy are the substantive gaps.
10. **`main.cpp` and `benchmark.cpp` are not ownerless in AGENTS**; they are omitted/misassigned across ORCH/ROADMAP/M5 tasks.
11. **The 60–90s demo issue is a cross-doc contradiction**, not literal ROADMAP text mandating two 60s runs; the full Cartesian matrix is also not mandated ("suggested").
12. **`results.json` default is CWD-relative**, not an unconditional repo write; fixing via documented invocation paths preserves PRD compatibility.
13. **`--input == --compare` is a valid zero-delta self-comparison**, not inherently conflicting; define/allow it.
14. **Current protocol code already defines validation precedence and separates session filtering**; that is doc-vs-code drift, and zero-session is rejected on encode but not decode.
15. **Plan schema needs summary `planned_reorder_pairs`, not a full per-packet plan dump**; ROADMAP explicitly defers a digest.
16. **IMPLEMENTATION drift observed during audit:** `src/metrics.cpp:225` tautology and encode-only zero-session rejection are concrete partial-code issues to fix/re-verify after merge.

## 5. What Is Already Solid

- 24-byte header layout, bounds (`24/1428/1452`), big-endian encoding, golden vector, explicit version rejection, and no-struct-serialization rule.
- SplitMix64 keyed RNG structure, purpose separation, probability boundary semantics (`% 10000 < pct_bp`), delay/jitter units, loss/burst precedence and identities, pair-inversion rule, and simulated-vs-measured separation.
- Raw 3-worker / buffered 4-worker topology design (with `thread_count` explicitly defined as worker threads excluding main).
- Real-execution-only rule and prohibition on claiming RTP/guaranteed transport/recovery/congestion control.
- Most final architecture and data-flow direction is coherent; the gaps are contract precision and a few missing schema/runtime pieces.

## 6. Recommended Resolution Order

1. **P0 protocol + report schema freeze fixes** (clock sign, zero-session, window rule, validation precedence; `expired_missing`, stale/lost, jitter recurrence, CSV/aliases, means/rounding, `planned_reorder_pairs`, environment, compare/status rules).
2. **P0 runtime/impairment contract fixes** (buffered wire telemetry, config/N/timing ties, drain/grace/watchdog, controller/cancel/finalize, memory/error policy; relative due offsets, pre-pass planning, lateness/overdue semantics).
3. **Reconcile ROADMAP/ORCH/AGENTS/PROGRESS and gate lanes**; enforce single writer, task IDs, ownership, build dirs/worktrees, verifier gates.
4. **P1 CLI/transport/benchmark/demo/test contracts**, then run the clean build + normal/ASan/UBSan/TSan + loopback + CLI + report + matrix gates.
5. **Final verification pass** against the merged implementation for every oracle-observed code defect (`metrics.cpp` tautology, zero-session decode, exact plan offsets, CLI/write behavior).

## 7. Audit Evidence Index

- Explorer units: 1 PRD, 2 protocol, 3 impairment, 4 metrics/reports, 5 architecture/buffer, 6 CLI, 7 testing, 8 roadmap, 9 ADRs, 10 orchestration, 11 M0 environment, 12 cross-doc consistency, 13 benchmark reproducibility, 14 boundary robustness — all completed read-only.
- Oracle clusters: report/schema, runtime architecture, roadmap/ownership, impairment determinism, CLI/robustness, benchmark reproducibility, protocol validation — all completed read-only.
- Environment finding (unit 11): toolchain complete (`cmake 3.28.3`, `ninja 1.11.1`, `g++ 13.3.0`, `clang++ 18.1.3`), sanitizer runtimes present, `/tmp` writable with ~63 GiB free, `/home` ~1.9 GB free (100% used). GoogleTest absent; M0 test build requires network FetchContent pinned `v1.14.0` unless `libgtest-dev` is installed.
- Workspace integrity: audit agents made no repository edits; this report is the only new audit artifact. A concurrent implementation swarm was active during verification and must be re-audited after merge.
