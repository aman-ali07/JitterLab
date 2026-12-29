# JitterLab Metrics, Report Schema, and Comparison Rules

Binding definitions for FR-05 and report interoperability (PRD §4E/F, §5). If a metric is not defined here, it is not part of the v1 report. See ADRs 007, 008, 010.

## 1. Measurement stages

- **Sender:** offered packets, planned loss/burst drops, `sendto` attempts/successes/errors, scheduler lateness.
- **Wire arrival (receiver):** timestamp `t_recv` immediately after `recvfrom`; validation, session filter, duplicate/reorder tracking, latency, wire jitter, throughput.
- **Playout (buffered topology only):** jitter-buffer release/drop events and buffer latency.
- Raw topology (`--playout-delay 0`, benchmark default): there is no buffer stage; a unique arrival is delivered immediately at `t_recv`.

The report labels the latency scope. Receiving a packet at the wire is not the same as delivering it after a jitter buffer; both are reported.

## 2. Counter definitions and accounting identities

All counts are `uint64`. Probabilities use basis points (`bp`, 0..10000 = 0..100.00%).

### Traffic (sender)

| Field | Definition |
|---|---|
| `offered` | Packets constructed for the run. In benchmark, `N = rate_pps * duration_s`. |
| `planned_loss_drops` | Offered packets dropped by independent loss. |
| `planned_burst_drops` | Offered packets dropped as part of fixed bursts. |
| `planned_reorder_pairs` | Reorder pairs selected/triggered by the planner (eligible survivor pairs whose `REORDER` draw is below `reorder_bp`). |
| `send_attempts` | Actual `sendto` outcomes for surviving packets (`sent_ok + send_errors`); `EAGAIN`/`EWOULDBLOCK` readiness retries do not count. |
| `sent_ok` | `sendto` calls that returned success. |
| `send_errors` | `sendto` attempts that returned an error (including transient `ENOBUFS` and permanent errors). `send_attempts = sent_ok + send_errors`. |
| `scheduler_late_sends` | Send attempts whose captured `t_send > t_due` (includes failed sends). |
| `scheduler_lateness_mean_ns`, `scheduler_lateness_max_ns` | Aggregate positive lateness `max(0, t_send - t_due)` over **all** send attempts (including failed); `null` iff `send_attempts == 0`. `t_send` is captured at the actual send point immediately before `sendto` after datagram construction. |

Identities: `offered = planned_loss_drops + planned_burst_drops + send_attempts`; `send_attempts = sent_ok + send_errors`. Planned drops are never counted as sent or lost on the wire.

### Receiver / wire

| Field | Definition |
|---|---|
| `datagrams_total` | Datagrams returned by the receive path (true length via `MSG_TRUNC`/large buffer; zero-length counts here and as `invalid_short`). |
| `invalid_short`, `invalid_magic`, `invalid_version`, `invalid_flags`, `invalid_oversized`, `invalid_session`, `invalid_payload_size` | Structural validation rejections (disjoint; see `PROTOCOL.md` §5 order). |
| `foreign_session` | Structurally valid packets from a non-latched session (post-structural filter). |
| `valid_datagrams` | `datagrams_total - sum(invalid_* 7) - foreign_session`. |
| `unique_arrivals` | First accepted occurrence of a sequence in the active window. |
| `duplicates` | Valid arrivals of a sequence already seen in the active window (not aged out). |
| `out_of_order` | Unique arrivals whose sequence was behind the highest seen so far at arrival time (modular). A packet may fill an earlier gap; it is still counted out-of-order. |
| `stale_outside_window` | Arrival outside the bounded tracking window, including half-range-unordered and aged-out sequences; never guessed into lost/duplicates. |
| `admission_drops` | Accepted unique arrivals dropped because the bounded receiver→jitter queue was full (buffered topology). |
| `clock_violations` | Unique packets with `t_recv < t_tx` compared as unsigned timestamps before subtraction (equivalently `tx_ns > rx_ns`). Counted once per unique packet; excluded from wire latency/jitter and delivery latency; nonzero marks the run incomplete. |

Identities: `valid_datagrams = unique_arrivals + duplicates + stale_outside_window`; `datagrams_total = sum(invalid_* 7) + foreign_session + valid_datagrams`. The benchmark receiver sizes `SequenceTracker`'s window from `N` to cover the offered span (capped at `2²⁴`); `stale_outside_window == 0` is mandatory for a complete benchmark claim (otherwise incomplete / exit 3). In a complete benchmark run with zero stale arrivals: `sent_ok = unique_arrivals + lost` (all successful sends either arrive uniquely or are wire-lost; reordering/duplicates do not change the unique count).

### Delivery and buffer

| Field | Definition |
|---|---|
| `delivered` | Unique packets handed to the consumer: in raw mode all unique arrivals; in buffered mode packets released by the jitter buffer. |
| `lost` | Wire loss: `sent_ok - unique_arrivals` at finalization, valid only for complete runs with `stale_outside_window == 0`. |
| `expired_missing` | Buffer missing-head expiries over `[anchor_seq, N-1]` during benchmark drain; `0` when no anchor was established. It is **not** equated with wire loss and is not added to `lost` as a second loss cause. A late arrival after its head expired can be counted in both `late_dropped` and (for the head) `expired_missing`; the unique-arrival fate identity is authoritative. |
| `late_dropped` | Unique arrivals rejected by the buffer because `seq < next_seq` or arrival was after their playout deadline. |
| `buffer_overflow_dropped` | Unique arrivals rejected because inserting them would exceed buffer capacity. |
| `admission_drops` | As above (still unique arrivals, dropped before the buffer). |
| `buffer.admitted` | Unique arrivals that reached the buffer = `unique_arrivals - admission_drops` (includes arrivals later rejected as late or overflow). |

Buffered topology: `buffer.admitted = unique_arrivals - admission_drops` and `buffer.admitted = delivered + late_dropped + buffer_overflow_dropped + residual`. A complete run requires `residual == 0` and `occupancy_end_packets == 0`. Aliases: `buffer.delivered == delivery.delivered`, `buffer.late_dropped == delivery.late_dropped`, `buffer.overflow_dropped == delivery.buffer_overflow_dropped`, `buffer.expired_missing == delivery.expired_missing`. Raw topology: `delivered = unique_arrivals`; late/overflow/admission fields are 0 and buffer block is disabled/null.

### Ratios

Return `null` (JSON) / empty (CSV) when the denominator is zero, never `0` by convention.

| Field | Formula |
|---|---|
| `wire_loss_ratio` | `lost / sent_ok` |
| `wire_delivery_ratio` | `unique_arrivals / sent_ok` |
| `offered_loss_ratio` | `(offered - unique_arrivals) / offered` — includes simulated drops |
| `delivery_ratio` | `delivered / offered` — end-to-end output ratio |

### Numeric representation and rounding

- **Integer nanoseconds / integer counts:** counts, latency percentiles (`p50/p95/p99`), latency `max`, and `scheduler_lateness_max_ns` are integers (latency values in ns). Throughput window is integer seconds.
- **Fixed 6-decimal numbers:** ratios (`wire_loss_ratio`, `wire_delivery_ratio`, `offered_loss_ratio`, `delivery_ratio`), latency means (`wire_mean`, `delivery_mean`), `scheduler_lateness_mean_ns`, throughput values, and `occupancy_mean_packets`.
- **Rounding rule:** round half away from zero at the 6th decimal place; serialize in canonical fixed 6-decimal form (always 6 trailing zeros, e.g. `0.950000`), never `-0.000000`. No locale-dependent formatting or binary-float formatting leakage.
- Ratios return `null` (JSON) / empty (CSV) when the denominator is zero, never `0` by convention.

## 3. Latency

- **Wire latency:** `t_recv - t_tx` over unique arrivals (`wire_*` fields).
- **Delivery latency:** `t_playout - t_tx` over delivered packets (`delivery_*` fields). In raw mode `t_playout = t_recv`, so delivery latency equals wire latency.
- Both include simulated sender delay/jitter/queueing because `t_tx` is captured before impairment.
- Compare unsigned timestamps before subtracting: packets with `t_recv < t_tx` (or `t_playout < t_tx`) are excluded from latency and jitter, counted once per unique packet in `clock_violations`, and mark the run incomplete.
- Representation: latency **percentiles, max, and sample counts** are integer nanoseconds; latency **means** are fixed 6-decimal numbers (JSON numbers, not integers), per the rounding rule above.

### Percentiles

Exact, nearest-rank over all stored samples for the scope:

```text
sort samples ascending
index = ceil(p / 100 * n) - 1, clamped to [0, n-1]
value = samples[index]
```

- Empty samples: samples = 0, mean/p50/p95/p99/max = `null`.
- No interpolation. Report `percentile_method: "nearest_rank"`.
- Storage: benchmark reserves exactly `N = offered` samples per latency scope (cap enforced by `rate * duration <= 10,000,000`). If a standalone receiver reaches its 1,000,000-sample cap, stop storing, set `percentiles_valid = false`, report percentile and mean fields as `null`, and mark the run incomplete. Never compute percentiles from a truncated tail.
- In a complete benchmark run, `wire_samples = unique_arrivals` and `delivery_samples = delivered`.

## 4. Jitter

Wire jitter is measured on **unique arrivals in arrival order**, before jitter-buffer playout:

```text
transit_i = t_recv_i - t_tx_i            (only for non-clock-violating unique arrivals)
A_i = |transit_i - transit_{i-1}|         (i = 2..n)
samples = n >= 2 ? n - 1 : 0
S = 16 * J, starting at S = 0             (fixed-point, exact integer arithmetic)
per transition:  dec = (S + 8) >> 4
                 S = S + A_i - dec
report:          J = (S + 8) >> 4         (null when n < 2 / samples == 0)
```

- Exact fixed-point recurrence: no signed division, no truncation toward zero, no floating point. `wire_jitter.samples = n - 1` transitions; value is reported `J`; `null` when fewer than 2 unique arrivals.
- Estimator name: `rfc3550_smoothed_transit_v1`. Tests must expand the recurrence by hand; do not reuse production code to compute expectations.
- Buffered playout deliberately alters delivery spacing, so jitter is not computed after the buffer. Configured `--jitter` and measured `wire_jitter` are separate fields (configured ms vs measured ns).

## 5. Throughput and occupancy

- **Throughput window:** the configured offer window `window_s = duration_s`; drain time is excluded.
  - `sent_payload_bytes_per_s = sent_ok * payload_bytes / window_s`
  - `delivered_payload_bytes_per_s = delivered * payload_bytes / window_s`
  - `sent_packets_per_s = sent_ok / window_s`
  - `delivered_packets_per_s = delivered / window_s`
  - Payload bytes exclude the 24-byte JitterLab header and UDP/IP headers. Report labels bytes vs packets clearly. Values rounded to 6 decimal places.
- **Occupancy (buffered only):** `occupancy_peak_packets`, `occupancy_mean_packets` (time-weighted by integer nanoseconds over the buffer-active interval, defined as first admission through completion of drain, rounded to 6 decimals), `occupancy_end_packets` (must be 0 after a complete drain). Raw mode: buffer block `enabled: false` and stat fields `null`.

## 6. Canonical JSON report (schema v1)

- JSON is the canonical interchange format. Fixed key set and stable order; UTF-8; no locale-dependent formatting; no wall-clock generation timestamp or random run ID (same config/seed yields the same configuration block). Random `session_id` is intentionally omitted from canonical JSON/CSV (see `PROTOCOL.md`); it appears only in human standalone diagnostics.
- Representation: counts and latency percentiles/max/sample counts are integers; ratios, latency means, lateness mean, throughput, and mean occupancy are canonical fixed 6-decimal numbers (round half away from zero, never `-0.000000`); unavailable values are `null`. The top-level `environment` block uses fixed deterministic fields (`os`, `kernel`, `arch`, `logical_cpus`, `compiler`, `build_type`, `sanitizers`), contains no timestamps or random IDs, is required by the parser, and is excluded from comparison compatibility.
- Example skeleton (placeholders only — **not** benchmark results):

```json
{
  "schema_version": 1,
  "kind": "jitterlab.benchmark",
  "status": "completed",
  "config": {
    "rate_pps": 1000,
    "duration_s": 10,
    "payload_bytes": 256,
    "seed": 1,
    "loss_bp": 0,
    "burst_loss_bp": 0,
    "burst_length": 4,
    "delay_ns": 0,
    "jitter_ns": 0,
    "reorder_bp": 0,
    "playout_delay_ns": 0,
    "buffer_capacity_packets": 4096
  },
  "method": {
    "network_path": "ipv4_loopback",
    "impairment_placement": "sender_before_sendto",
    "clock": "clock_monotonic_same_host",
    "percentile_method": "nearest_rank",
    "jitter_estimator": "rfc3550_smoothed_transit_v1",
    "protocol_version": 1,
    "model_version": 1
  },
  "environment": {
    "os": "linux",
    "kernel": "linux-x86_64-placeholder",
    "arch": "x86_64",
    "logical_cpus": 8,
    "compiler": "compiler-placeholder",
    "build_type": "release",
    "sanitizers": "none"
  },
  "threading": { "topology": "raw", "thread_count": 3 },
  "traffic": {
    "offered": 0, "planned_loss_drops": 0, "planned_burst_drops": 0,
    "planned_reorder_pairs": 0,
    "send_attempts": 0, "sent_ok": 0, "send_errors": 0,
    "scheduler_late_sends": 0, "scheduler_lateness_mean_ns": null,
    "scheduler_lateness_max_ns": null
  },
  "receiver": {
    "datagrams_total": 0, "invalid_short": 0, "invalid_magic": 0,
    "invalid_version": 0, "invalid_flags": 0, "invalid_oversized": 0,
    "invalid_session": 0, "invalid_payload_size": 0, "foreign_session": 0,
    "valid_datagrams": 0, "unique_arrivals": 0, "duplicates": 0,
    "out_of_order": 0, "stale_outside_window": 0, "admission_drops": 0,
    "clock_violations": 0
  },
  "delivery": {
    "delivered": 0, "lost": 0, "expired_missing": 0, "late_dropped": 0,
    "buffer_overflow_dropped": 0, "admission_drops": 0,
    "wire_loss_ratio": null, "wire_delivery_ratio": null,
    "offered_loss_ratio": null, "delivery_ratio": null
  },
  "latency": {
    "unit": "ns", "percentiles_valid": true,
    "wire_samples": 0, "wire_mean": null, "wire_p50": null, "wire_p95": null,
    "wire_p99": null, "wire_max": null,
    "delivery_samples": 0, "delivery_mean": null, "delivery_p50": null,
    "delivery_p95": null, "delivery_p99": null, "delivery_max": null
  },
  "jitter": { "unit": "ns", "samples": 0, "wire_smoothed": null },
  "throughput": {
    "window_s": 10, "sent_payload_bytes_per_s": 0.000000,
    "delivered_payload_bytes_per_s": 0.000000, "sent_packets_per_s": 0.000000,
    "delivered_packets_per_s": 0.000000
  },
  "buffer": {
    "enabled": false, "capacity_packets": null, "playout_delay_ns": 0,
    "admitted": null, "delivered": null, "late_dropped": null,
    "overflow_dropped": null, "expired_missing": null,
    "occupancy_peak_packets": null, "occupancy_mean_packets": null,
    "occupancy_end_packets": null
  },
  "completeness": {
    "all_offers_resolved": true, "stats_queue_overflow": false,
    "percentiles_valid": true,
    "checks": []
  }
}
```

- When buffered, `buffer.enabled` is `true`, its counts must reconcile with `delivery`, and `threading` is `{"topology":"buffered","thread_count":4}`.
- `status`: `completed`, `incomplete`, or `aborted`, with precedence `aborted > incomplete > completed`. A run is complete only when `status == "completed"`, `stale_outside_window == 0`, `clock_violations == 0`, and `completeness.checks` is empty. Only a completed report with an empty `checks` array is valid for normal rendering success.
- `report` on an incomplete/aborted/failed-check report exits 3 with diagnostics on stderr only and empty stdout.
- `completeness.checks` lists failed accounting/integrity checks (e.g. `"offered != planned_drops + send_attempts"`). An incomplete/aborted report must visibly say so; it must not look like a complete result.
- Report parser rejects unknown `schema_version`, missing required fields (including the `environment` block), wrong types, non-finite numbers, and inconsistent `kind`/topology.

## 7. CSV export

One flat row per report (`report --format csv`), fixed header and column order, headers carry units. `--compare` is not allowed with CSV (usage error). Null values serialize as empty fields, never `0`. Locale-independent `.` decimals, ordinary CSV quoting. Columns:

```text
schema_version,status,topology,thread_count,protocol_version,model_version,
rate_pps,duration_s,payload_bytes,seed,loss_bp,burst_loss_bp,burst_length,
delay_ns,jitter_ns,reorder_bp,playout_delay_ns,buffer_capacity_packets,
offered,planned_loss_drops,planned_burst_drops,planned_reorder_pairs,send_attempts,sent_ok,send_errors,
scheduler_late_sends,scheduler_lateness_mean_ns,scheduler_lateness_max_ns,
datagrams_total,invalid_total,foreign_session,valid_datagrams,unique_arrivals,
duplicates,out_of_order,stale_outside_window,admission_drops,clock_violations,
delivered,lost,expired_missing,late_dropped,overflow_dropped,
wire_loss_ratio,wire_delivery_ratio,offered_loss_ratio,delivery_ratio,
wire_samples,wire_mean_ns,wire_p50_ns,wire_p95_ns,wire_p99_ns,wire_max_ns,
delivery_samples,delivery_mean_ns,delivery_p50_ns,delivery_p95_ns,delivery_p99_ns,delivery_max_ns,
jitter_samples,wire_jitter_ns,throughput_window_s,sent_payload_bytes_per_s,
delivered_payload_bytes_per_s,sent_packets_per_s,delivered_packets_per_s,
buffer_enabled,buffer_admitted,buffer_delivered,buffer_late_dropped,
buffer_overflow_dropped,buffer_expired_missing,buffer_occupancy_peak_packets,
buffer_occupancy_mean_packets,buffer_occupancy_end_packets,percentiles_valid
```

- `invalid_total` is the sum of the seven invalid structural categories (`invalid_short`, `invalid_oversized`, `invalid_magic`, `invalid_version`, `invalid_flags`, `invalid_session`, `invalid_payload_size`).
- The delivery block's reorder/overflow column is `overflow_dropped` (after `late_dropped`); the buffer block keeps `buffer_overflow_dropped`. CSV has no `environment` columns (environment metadata lives only in canonical JSON).
- A CSV row is export-only; `report --input` accepts canonical JSON only.

## 8. Comparison (`report --input candidate.json --compare baseline.json`)

- Both inputs must be canonical JSON with `status: "completed"`, `completeness.checks: []`, `stale_outside_window == 0`, and `clock_violations == 0`, and compatible scenarios.
- **Must match:** `rate_pps`, `duration_s`, `payload_bytes`, `seed`, `loss_bp`, `burst_loss_bp`, `burst_length`, `delay_ns`, `jitter_ns`, `reorder_bp`, `protocol_version`, `model_version`.
- **May differ:** `playout_delay_ns`, `buffer_capacity_packets`, `threading.topology` / `thread_count` (these are the comparison factor).
- **Excluded:** the top-level `environment` block is never part of compatibility checks.
- Report command precedence: read error 2 (either input unreadable wins even if the other is malformed) → schema/status/check failure 3 (stderr diagnostics only, stdout empty) → scenario incompatibility 1 (no comparison table) → output I/O failure 2 → success 0.
- Incompatible scenarios → exit code 1, no comparison table.
- Table output compares baseline vs candidate absolute values and deltas for the key metrics (offered, sent, delivered, lost, late, expired, overflow, delivery ratio, latency percentiles, wire jitter, throughput, occupancy). JSON output uses:

```json
{
  "schema_version": 1,
  "kind": "jitterlab.comparison",
  "compatible": true,
  "baseline": { "...canonical report..." },
  "candidate": { "...canonical report..." },
  "deltas": { "<metric_field>": "<candidate minus baseline or null>" }
}
```

Deltas are `candidate - baseline` with the same units; `null` if either side is `null`. The delta key set is fixed at 27 keys in this order (matching `serialize_comparison_json`):

- Integer deltas: `offered`, `sent_ok`, `delivered`, `lost`, `expired_missing`, `late_dropped`, `buffer_overflow_dropped`, `wire_p50_ns`, `wire_p95_ns`, `wire_p99_ns`, `delivery_p50_ns`, `delivery_p95_ns`, `delivery_p99_ns`, `wire_jitter_ns`, `occupancy_peak_packets`, `occupancy_end_packets`.
- Fixed 6-decimal deltas: `wire_loss_ratio`, `wire_delivery_ratio`, `offered_loss_ratio`, `delivery_ratio`, `wire_mean_ns`, `delivery_mean_ns`, `sent_payload_bytes_per_s`, `delivered_payload_bytes_per_s`, `sent_packets_per_s`, `delivered_packets_per_s`, `occupancy_mean_packets`.

No other delta keys are emitted; unavailable values remain `null`.

V1 comparison purpose: **raw playout baseline vs buffered playout candidate** using the same traffic/impairment/seed. Buffering can improve ordering at the cost of added latency and may drop packets if playout delay is too small; docs/demo must present this trade-off, not claim universal improvement (ADR-010).
