# JitterLab Live Demo (v1)

The terminal demo is generated live from real UDP runs by
[`benchmarks/demo.sh`](../benchmarks/demo.sh); no numbers are precomputed. The script builds or
reuses a Release binary under `/tmp/opencode/jitterlab-build-release`, writes only under
`/tmp/opencode/jitterlab-results/demo`, validates the saved JSON, renders reports, compares
baseline to candidate, and repeats the baseline for reproducibility.

## Run

```sh
cd /home/aman/projects/jitterlab
benchmarks/demo.sh
```

Default duration is 15 s per benchmark across three runs (raw baseline, buffered candidate,
raw repeat), about 45–50 s total with build/report overhead. The script accepts
`JITTERLAB_DEMO_DURATION` (clamped 1–60), `JITTERLAB_DEMO_SEED`, `JITTERLAB_DEMO_OUT` (must stay
under `/tmp/opencode/`), and the shared build overrides documented in
[`benchmarks/README.md`](../benchmarks/README.md).

Observed execution on 2026-12-30: exit 0, output log
`/tmp/opencode/m6-demo-final.log`, artifacts under `/tmp/opencode/jitterlab-results/demo/`
(`raw.json`, `raw.csv`, `buffered.json`, `buffered.csv`, `raw_repeat.json`).

## Scenario

Raw baseline and buffered candidate both run:

```text
rate=1000 pps  duration=15 s  payload=256 bytes  seed=20261229
loss=5%  jitter=20 ms  reorder=10%
candidate adds playout delay 40 ms (4 threads, jitter buffer enabled)
```

The repeat re-runs the raw baseline with the same seed.

## Observed demo highlights

From the final demo log:

- Plan counts (both raw and buffered runs and repeat):
  `offered=15000 planned_loss_drops=778 planned_burst_drops=0 planned_reorder_eligible_pairs=7111 planned_reorder_pairs=742`.
- Raw baseline: `sent_ok=14222`, `delivered=14222`, `expired_missing=0`,
  `receiver.out_of_order=10131`, `delivery.delivered_out_of_order=10131`,
  `ordered_delivery_ratio=28.77%`, delivery p50 `10.308 ms`, p99 `20.059 ms`, wire jitter
  `6.542 ms`.
- Buffered candidate (40 ms playout): `sent_ok=14222`, `delivered=14222`,
  `expired_missing=778`, `delivery.delivered_out_of_order=0`,
  `ordered_delivery_ratio=100.00%`, delivery p50 `44.061 ms`, p99 `44.134 ms`, wire jitter
  `6.065 ms`, buffer peak occupancy 40 packets, mean occupancy 31.530 packets, end occupancy 0.
- `report --compare` rendered baseline `--compare` to candidate `--input` with 30 deltas,
  including `delivered_out_of_order 10131 -> 0 (delta -10131)` and
  `ordered_delivery_ratio 0.287653 -> 1.000000 (delta 0.712347)`.
- Reproducibility check printed:
  `config and planned counts identical: offered=15000 planned_loss_drops=778 planned_burst_drops=0 planned_reorder_eligible_pairs=7111 planned_reorder_pairs=742`.

## What the demo shows

1. **Configured vs observed:** loss is simulated at the sender before `sendto`; wire counters
   (`datagrams_total`, `unique_arrivals`, `out_of_order`, `delivered`, `lost`) are measured from
   actual loopback UDP traffic.
2. **Buffer trade-off:** the buffer restores delivery ordering and absorbs jitter, paying added
   latency and reporting the 778 planned losses as `expired_missing` (buffer view, not added to
   wire `lost`).
3. **Reproducibility:** same seed reproduces the deterministic plan and config; timing values
   such as scheduler lateness and latency vary naturally between real runs.
4. **Self-validating artifacts:** saved JSON is re-parsed and validated by the same `jitterlab`
   binary before rendering.

The full terminal transcript is the observed demo log `/tmp/opencode/m6-demo-final.log` from the
run above; the demo is scripted for repeatable execution and can be recorded on any terminal
with the command in this page. No pre-recorded video is committed.
