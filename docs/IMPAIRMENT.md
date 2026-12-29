# JitterLab Impairment and Reproducibility Model (v1)

Binding specification for the seeded sender-side impairment plan. Implements FR-03 and supports FR-01/FR-06; see ADR-002, ADR-004, ADR-005, ADR-006.

## 1. Placement and definitions

Impairment runs on the **sender path, before `sendto`**. The receiver and kernel are real; no receiver-side impairment layer exists in v1.

For every offered packet `i = 0 .. N-1` at configured `rate` (packets/second), with `N = rate * duration_s`:

| Time | Definition |
|---|---|
| `slot_offset_i` | Relative offer slot = `(i * 1e9ULL) / rate_pps` in integer nanoseconds (u64; no floating point) |
| `slot_i` | `start_ns + slot_offset_i`; `start_ns` (the run epoch) is captured at runtime only after plan pre-pass |
| `t_origin` | Sender monotonic time when the packet is constructed; written to `tx_time_ns`. Must be at/after `slot_i`, before impairment hold. |
| `due_offset_i` | Planned relative due time = `slot_offset_i + delay_ns + jitter_ns` (u64 integer arithmetic) |
| `t_due` | `start_ns + due_offset_i` |
| `t_send` | Monotonic time captured at the actual send point, immediately before `sendto` after datagram construction; `late_ns = max(0, t_send - t_due)` |
| `t_recv` | Receiver monotonic timestamp immediately after `recvfrom` |

- Canonical plan data (`build_plan` / `ImpairmentPlan`) contains **only relative offsets** (`slot_offset_ns`, `due_offset_ns`) and contains no absolute `start_ns`. The runtime captures `start_ns` after the plan pre-pass and adds it when scheduling, so planning time does not shift the plan and the plan is independent of wall-clock time.
- Sequence `i` is consumed when the packet is **offered**, before drop decisions. Simulated drops leave real sequence gaps at the receiver.
- Configured values, planned decisions, and observed measurements are separate report fields (see `METRICS_AND_REPORTS.md`).
- Sender-side drops are never counted as "sent" or "lost on the wire". Wire loss is `sent_ok - unique_arrivals` at finalization (only valid for complete runs with zero stale arrivals).

## 2. Configuration and validation

| Parameter | CLI | Type/range | Default |
|---|---|---|---|
| Seed | `--seed` | uint64 | `1` |
| Independent loss | `--loss` | 0.00–100.00 %, 2 decimal places max, stored as basis points 0–10000 | `0` |
| Burst-loss trigger probability | `--burst-loss` | 0.00–100.00 %, basis points | `0` |
| Burst length | `--burst-length` | integer 1–1000; required/meaningful when burst-loss > 0 | `4` |
| Base delay | `--delay` | integer 0–60000 ms | `0` |
| Added jitter | `--jitter` | integer 0–60000 ms | `0` |
| Reorder probability | `--reorder` | 0.00–100.00 %, basis points | `0` |
| Rate | `--rate` | integer 1–100000 pps | benchmark `1000` |
| Duration | `--duration` | integer 1–600 s (benchmark) | benchmark `10` |

Also reject: negative or non-finite numbers, values outside the stated ranges, `rate * duration > 10,000,000` (bounded latency samples), and invalid `burst-length` when `burst-loss > 0`. `--loss 5 --jitter 20 --duration 60` must remain valid.

Percentage grammar (loss, burst-loss, reorder): the raw argument must match `^[0-9]+(\.[0-9]{1,2})?$` and parse to `0.00`–`100.00` inclusive. Conversion to basis points is exact integer arithmetic: `whole * 100 + fractional_digits` (with fractional digits left-padded to 2 places, so `5` → `500`, `5.5` → `550`, `5.55` → `555`). No floats, signs (`+`/`-`), exponents, `NaN`/`inf`, leading/trailing whitespace, or `%` suffix are accepted.

## 3. Timing model

- **Slots:** `slot_offset_i = (i * 1e9ULL) / rate_pps` using integer arithmetic (`i` and rate as unsigned integers; no doubles); absolute `slot_i = start_ns + slot_offset_i`, where `start_ns` is captured by the runtime after the plan pre-pass. All deadlines are absolute monotonic nanoseconds. Do not use accumulated relative sleeps.
- **Delay + jitter (one-sided):** for a surviving packet,
  `jitter_ns = draw(JITTER, i) % (J_ns + 1)` where `J_ns = jitter_ms * 1,000,000` (so `0 <= jitter_ns <= J_ns`),
  `due_offset_i = slot_offset_i + delay_ns + jitter_ns`, `t_due = start_ns + due_offset_i`.
  `--delay` is the minimum induced delay; `--jitter J` adds an offset in `[0, J]`, expected `J/2`. Jitter alone can naturally change ordering.
- **No negative delay.** `delay + jitter >= 0` always.
- **Scheduler:** a min-heap ordered by `(t_due, offered ordinal)` (ties broken by 64-bit offered ordinal; equivalently sequence while no wrap occurs) releases packets. The scheduler never draws random numbers and never sleeps per delayed packet. If a packet is overdue when the scheduler wakes, send it immediately (no catch-up burst) and record lateness. Pending due entries and late sends are bounded by total offered count/drain horizon.
- **Observed lateness:** at the actual send point (immediately before `sendto`, after datagram construction), capture `t_send`; define `late_ns = max(0, t_send - t_due)` and `scheduler_late_sends = count(t_send > t_due)`. Mean and max lateness cover all send attempts (including failed ones); they are `null` iff `send_attempts == 0`. Do not use signed lateness wording.
- **Reorder pre-pass:** reordering pairs survivors over the whole finite run, so it requires the full plan pre-pass and a finite offered count `N` (benchmark, or standalone sender with finite `--duration`). A streaming standalone sender (no `--duration`) with `--reorder > 0` is rejected as a usage/config error. Plan memory is `O(N)` (roughly 480 MB at the 10M-packet cap); reports summarize it with the compact count `planned_reorder_pairs`.

## 4. Deterministic RNG

Stateful library RNGs and `std::uniform_*_distribution` are forbidden for impairment decisions (their mappings are not portable across standard libraries).

Define SplitMix64 mixing and purpose-separated draws (all arithmetic unsigned 64-bit, modulo 2⁶⁴):

```text
purpose ids: LOSS = 1, BURST = 2, JITTER = 3, REORDER = 4

splitmix64(x):
    x = x + 0x9E3779B97F4A7C15
    z = x
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9
    z = (z ^ (z >> 27)) * 0x94D049BB133111EB
    return z ^ (z >> 31)

draw(seed, purpose, index):
    key = seed ^ (uint64(purpose) * 0xA24BAED4963EE407)
              ^ ((index + 1) * 0x9FB21C651E98DF25)
    return splitmix64(key)
```

- `index` is the packet's 64-bit offered ordinal `i` (not the wrapped 32-bit sequence), except reorder which uses the first packet's 64-bit offered ordinal in the pair. The benchmark cap of 10M offers means the ordinal fits comfortably in 64 bits.
- Probability test with basis points: `draw(...) % 10000 < pct_bp`. Thus `0` never triggers, `10000` always triggers.
- Jitter: `draw(JITTER, i) % (J_ns + 1)` as in §3.
- No shared RNG stream: changing jitter settings does not change loss, burst, or reorder draws for the same sequence. Burst state is the only sequential state. Changing loss changes which packets survive to be paired for reorder; that coupling is inherent and documented.
- The functions are pure and directly testable. A test may pass explicit draws/bytes for boundary cases, but production code must use these functions.

## 5. Loss and fixed bursts

Process offers in sequence order `i = 0..N-1`:

```text
if burst_remaining > 0:
    drop as BURST; burst_remaining -= 1
else if draw(BURST, i) % 10000 < burst_loss_bp:
    drop as BURST; burst_remaining = burst_length - 1
else if draw(LOSS, i) % 10000 < loss_bp:
    drop as LOSS
else:
    survive
```

- A burst is a fixed run of `burst_length` consecutive **offered** packets; the triggering packet is the first dropped. Bursts may start again immediately after a burst ends if the next BURST draw triggers.
- Burst state takes precedence: a packet inside a burst is classified/counted only as `burst`, never also as independent `loss`. There is no double counting.
- `--loss` applies only outside active bursts. Burst-loss probability `q` is per offered packet when no burst is active, not a target loss fraction. With `--burst-loss 0`, the model reduces to independent per-packet loss.
- Dropped packets consume no jitter/reorder draw decisions (except the BURST draw at each non-burst offered packet as shown; LOSS draws may be skipped inside bursts — define implementation to preserve the exact step order above so tests can replay it).

## 6. Reordering

After loss decisions, take the surviving packets in sequence order and pair consecutive survivors `(a, b)` starting from the first survivor. For each pair, draw `REORDER` indexed by `a.sequence`:

- If `draw % 10000 >= reorder_bp`: leave `a.due` and `b.due` unchanged.
- If triggered: force `b` to be released before `a` without sending `b` earlier than its own scheduled minimum:
  - `b.due = b.due` (unchanged; already `slot_b + delay + jitter_b`)
  - `a.due = max(a.due, b.due) + 1 ns`
- An unpaired final survivor is unchanged.
- Ties in the min-heap break by 64-bit offered ordinal (the earlier offer first if due times are exactly equal); the forced +1 ns ensures a triggered pair is strictly inverted.
- With `--jitter 0`, untriggered pairs keep offered order and triggered pairs always overtake because `b.due = slot_b + delay`, `a.due = slot_b + delay + 1 ns`, and the heap would otherwise prefer the earlier sequence at equal due time. With jitter > 0, natural reordering can also occur; tests of controlled reorder set jitter and burst/loss as needed.
- `--reorder r` is a probability per eligible survivor pair, not per packet and not a guaranteed observed fraction. Selected pairs are recorded in the plan; observed out-of-order count comes from receiver arrival order.

## 7. Plan versus observation (must stay separate)

| Stage | Examples |
|---|---|
| **Configured** | loss %, burst-loss %, burst-length, delay ms, jitter ms, reorder %, seed, rate, duration, payload, playout delay, capacity |
| **Planned from seed** | per-sequence loss vs burst drop, chosen jitter offset, due time, selected reorder pairs, burst runs |
| **Observed at sender** | actual `sendto` success/error, scheduler lateness, actual release order/count |
| **Observed at receiver** | valid/unique arrivals, duplicates, out-of-order (arrival order), invalid, foreign session, latency, wire jitter |
| **Observed at jitter buffer** | delivered, late, overflow, expired missing sequences, occupancy |

The receiver never reads the sender plan to classify arrivals. The plan is used afterward only to verify that the intended stimulus was generated.

## 8. Reproducibility contract

Given identical binary/build, config, seed, and model version:

- **Exact (relative, not wall-clock):** the canonical plan's relative offsets (`slot_offset_ns`, `due_offset_ns`), drop/burst flags, jitter offsets, selected reorder pairs, and planned counts (including `planned_reorder_pairs`) are identical. Reproducibility compares those relative offsets, decisions, pairs, and counts, never absolute timestamps. Planned drop counts and reorder selection counts must match run-to-run.
- **Not exact:** `start_ns`, OS scheduling, actual send times, socket delivery, latency, measured jitter, and observed out-of-order counts can vary because the real loopback path and scheduler are genuinely involved.
- A benchmark report must record config, seed, protocol/model versions, topology, deterministic environment metadata, and planned counts sufficient to rerun. Do not claim identical timestamps.
- Multiple seeds are required before making statistical claims about loss/jitter/reorder behavior; one seed demonstrates reproducibility, not distribution quality.

## 9. Drain rule

Duration defines the offer window; it does not cancel in-flight delayed packets. After the last offer is resolved, the sender continues releasing due packets until the pending heap is empty (bounded by maximum due time). The receiver then gets a grace window covering max delay + jitter + reorder horizon + playout delay before finalization. A packet not arrived by finalization is `lost`; a buffer sequence whose deadline passed is `expired`. Never call unresolved in-flight packets loss mid-run.

## 10. Required deterministic tests

- Exact burst run of length `L` for a hand-picked seed/index; no overlap/double count with independent loss.
- `J = 0` → all jitter offsets 0 and untriggered due times equal slots + delay.
- Triggered pair with `J = 0` → `b` released before `a`; untriggered pair remains ordered.
- `reorder 0` with `J = 0` → no plan-selected inversion.
- Changing jitter does not change loss/burst decisions for the same seed/config; changing reorder does not change jitter/loss draws.
- Same seed/config → identical plan and planned drop counts.
- Probability boundary: 0% never, 100% always; values with invalid precision/ranges rejected.
- Golden draw values for the documented `draw(seed, purpose, index)` function (computed by hand from the spec, not from a production helper).
