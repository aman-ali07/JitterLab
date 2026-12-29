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
| `send_attempts` | Surviving packets passed to `sendto`. |
| `sent_ok` | `sendto` calls that returned success. |
| `send_errors` | `sendto` calls that failed for a real local/socket error. `send_attempts = sent_ok + send_errors`. |
| `scheduler_late_sends` | Releases where `t_send > t_due`. |
| `scheduler_lateness_mean_ns`, `scheduler_lateness_max_ns` | Aggregate positive lateness of actual sends relative to `t_due`; `null` if no sends. |

Identities: `offered = planned_loss_drops + planned_burst_drops + send_attempts`; `send_attempts = sent_ok + send_errors`. Planned drops are never counted as sent or lost on the wire.

### Receiver / wire

| Field | Definition |
|---|---|
| `datagrams_total` | Datagrams returned by the receive path. |
| `invalid_short`, `invalid_magic`, `invalid_version`, `invalid_flags`, `invalid_oversized`, `invalid_payload_size` | Structural validation rejections (disjoint). |
| `foreign_session` | Structurally valid packets from a non-latched session. |
| `valid_datagrams` | `datagrams_total - invalid_* - foreign_session`. |
| `unique_arrivals` | First accepted occurrence of a sequence in the active window. |
| `duplicates` | Valid arrivals of a sequence already seen in the active window. |
| `out_of_order` | Unique arrivals whose sequence was behind the highest seen so far at arrival time (modular). A packet may fill an earlier gap; it is still counted out-of-order. |
| `stale_outside_window` | Arrival outside the bounded tracking window; never guessed into lost/duplicates. |
| `admission_drops` | Accepted unique arrivals dropped because the bounded receiver→jitter queue was full (buffered topology). |
| `clock_violations` | Wire latency samples with `t_recv < t_tx`. Any nonzero value marks the run incomplete. |

Identities: `valid_datagrams = unique_arrivals + duplicates + stale_outside_window`; `datagrams_total = sum(invalid_*) + foreign_session + valid_datagrams`. In a complete benchmark run: `sent_ok = unique_arrivals + lost` (all successful sends either arrive uniquely or are wire-lost; reordering/duplicates do not change unique count).

### Delivery and buffer

| Field | Definition |
|---|---|
| `delivered` | Unique packets handed to the consumer: in raw mode all unique arrivals; in buffered mode packets released by the jitter buffer. |
| `lost` | Wire loss: `sent_ok - unique_arrivals` at finalization (never arrived by the drain deadline). |
| `expired_missing` | Expected buffered sequences whose playout deadline passed without arrival (buffered topology only). In a complete benchmark with buffer, these correspond to wire-lost sequences; `expired_missing` is the buffer's view and is **not added** to `lost` as a second loss cause. |
| `late_dropped` | Unique arrivals rejected by the buffer because `seq < next_seq` or arrival was after their playout deadline. |
| `buffer_overflow_dropped` | Unique arrivals rejected because inserting them would exceed buffer capacity. |
| `admission_drops` | As above (still unique arrivals, dropped before the buffer). |

Buffered topology, after drain: `unique_arrivals = admission_drops + delivered + late_dropped + buffer_overflow_dropped` (no residual buffered packets in a complete run). Raw topology: `delivered = unique_arrivals`; late/overflow/admission fields are 0 and buffer block is disabled/null.

### Ratios

Return `null` (JSON) / empty (CSV) when the denominator is zero, never `0` by convention.

| Field | Formula |
|---|---|
| `wire_loss_ratio` | `lost / sent_ok` |
| `wire_delivery_ratio` | `unique_arrivals / sent_ok` |
| `offered_loss_ratio` | `(offered - unique_arrivals) / offered` — includes simulated drops |
| `delivery_ratio` | `delivered / offered` — end-to-end output ratio |

Ratios are serialized as fixed decimal numbers rounded to 6 places (e.g. `0.950000`); counts remain exact integers.

## 3. Latency

- **Wire latency:** `t_recv - t_tx` over unique arrivals (`wire_*` fields).
- **Delivery latency:** `t_playout - t_tx` over delivered packets (`delivery_*` fields). In raw mode `t_playout = t_recv`, so delivery latency equals wire latency.
- Both include simulated sender delay/jitter/queueing because `t_tx` is captured before impairment.
- Negative samples (`t_recv < t_tx` or `t_playout < t_tx`) are excluded, counted as `clock_violations`, and mark the run incomplete.
- Latency values are integer nanoseconds in JSON.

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
transit_i = t_recv_i - t_tx_i
D_i = transit_i - transit_{i-1}            (i = 2..n)
J_1 = 0
J_i = J_{i-1} + (|D_i| - J_{i-1}) / 16     (integer nanoseconds, C++ truncation toward zero)
```

- `wire_jitter.samples = n - 1` (transitions); value is `J_n`; `null` when fewer than 2 unique arrivals.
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

- JSON is the canonical interchange format. Fixed key set and stable order; UTF-8; no locale-dependent formatting; no wall-clock generation timestamp or random run ID (same config/seed yields the same configuration block).
- Times are integer nanoseconds; counts integer; ratios/throughput/mean occupancy fixed 6-decimal numbers; unavailable values are `null`.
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
  "threading": { "topology": "raw", "thread_count": 3 },
  "traffic": {
    "offered": 0, "planned_loss_drops": 0, "planned_burst_drops": 0,
    "send_attempts": 0, "sent_ok": 0, "send_errors": 0,
    "scheduler_late_sends": 0, "scheduler_lateness_mean_ns": null,
    "scheduler_lateness_max_ns": null
  },
  "receiver": {
    "datagrams_total": 0, "invalid_short": 0, "invalid_magic": 0,
    "invalid_version": 0, "invalid_flags": 0, "invalid_oversized": 0,
    "invalid_payload_size": 0, "foreign_session": 0, "valid_datagrams": 0,
    "unique_arrivals": 0, "duplicates": 0, "out_of_order": 0,
    "stale_outside_window": 0, "admission_drops": 0, "clock_violations": 0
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
    "window_s": 10, "sent_payload_bytes_per_s": 0.0,
    "delivered_payload_bytes_per_s": 0.0, "sent_packets_per_s": 0.0,
    "delivered_packets_per_s": 0.0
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
- `status`: `completed`, `incomplete`, or `aborted`. Only a completed report with an empty `checks` array is valid for normal rendering success.
- `completeness.checks` lists failed accounting/integrity checks (e.g. `"offered != planned_drops + send_attempts"`). An incomplete/aborted report must visibly say so; it must not look like a complete result.
- Report parser rejects unknown `schema_version`, missing required fields, wrong types, non-finite numbers, and inconsistent `kind`/topology.

## 7. CSV export

One flat row per report (`report --format csv`), fixed header and column order, headers carry units. `--compare` is not allowed with CSV (usage error). Null values serialize as empty fields, never `0`. Locale-independent `.` decimals, ordinary CSV quoting. Columns:

```text
schema_version,status,topology,thread_count,protocol_version,model_version,
rate_pps,duration_s,payload_bytes,seed,loss_bp,burst_loss_bp,burst_length,
delay_ns,jitter_ns,reorder_bp,playout_delay_ns,buffer_capacity_packets,
offered,planned_loss_drops,planned_burst_drops,send_attempts,sent_ok,send_errors,
scheduler_late_sends,scheduler_lateness_mean_ns,scheduler_lateness_max_ns,
datagrams_total,invalid_total,foreign_session,valid_datagrams,unique_arrivals,
duplicates,out_of_order,stale_outside_window,admission_drops,clock_violations,
delivered,lost,expired_missing,late_dropped,buffer_overflow_dropped,
wire_loss_ratio,wire_delivery_ratio,offered_loss_ratio,delivery_ratio,
wire_samples,wire_mean_ns,wire_p50_ns,wire_p95_ns,wire_p99_ns,wire_max_ns,
delivery_samples,delivery_mean_ns,delivery_p50_ns,delivery_p95_ns,delivery_p99_ns,delivery_max_ns,
jitter_samples,wire_jitter_ns,throughput_window_s,sent_payload_bytes_per_s,
delivered_payload_bytes_per_s,sent_packets_per_s,delivered_packets_per_s,
buffer_enabled,buffer_admitted,buffer_delivered,buffer_late_dropped,
buffer_overflow_dropped,buffer_expired_missing,buffer_occupancy_peak_packets,
buffer_occupancy_mean_packets,buffer_occupancy_end_packets,percentiles_valid
```

`invalid_total` is the sum of the six invalid structural categories. A CSV row is export-only; `report --input` accepts canonical JSON only.

## 8. Comparison (`report --input candidate.json --compare baseline.json`)

- Both inputs must be canonical JSON with `status: "completed"`, `completeness.checks: []`, and compatible scenarios.
- **Must match:** `rate_pps`, `duration_s`, `payload_bytes`, `seed`, `loss_bp`, `burst_loss_bp`, `burst_length`, `delay_ns`, `jitter_ns`, `reorder_bp`, `protocol_version`, `model_version`.
- **May differ:** `playout_delay_ns`, `buffer_capacity_packets`, `threading.topology` / `thread_count` (these are the comparison factor).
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

Deltas are `candidate - baseline` with the same units; `null` if either side is `null`.

V1 comparison purpose: **raw playout baseline vs buffered playout candidate** using the same traffic/impairment/seed. Buffering can improve ordering at the cost of added latency and may drop packets if playout delay is too small; docs/demo must present this trade-off, not claim universal improvement (ADR-010).
