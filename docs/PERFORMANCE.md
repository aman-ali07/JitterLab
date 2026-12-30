# JitterLab Performance Evidence (v1)

This page summarizes measured results from real executions of the Release `jitterlab` binary.
Every number below comes from the verified evidence bundle in
[`benchmarks/results/v1/`](../benchmarks/results/v1/manifest.json), produced on 2026-12-30 with
the commands recorded in [`commands.txt`](../benchmarks/results/v1/commands.txt) and the
environment recorded in [`environment.json`](../benchmarks/results/v1/environment.json). See
[`benchmarks/results/MANIFEST.md`](../benchmarks/results/MANIFEST.md) for provenance and
validation.

These are single-host loopback measurements, not a network benchmark or a throughput gate. No
numeric latency or throughput threshold is claimed by the PRD; the matrix gates on completion,
accounting invariants, and reproducibility of the configured plan.

## Method and environment

- Matrix command: `benchmarks/run_matrix.sh` (21 sequential runs, 20 distinct configurations,
  same seed `20261229`, default duration 5 s, Release build).
- Host/toolchain: Linux 6.8.0-163-generic x86_64, Intel Core i3-4005U (4 logical CPUs),
  GCC 13.3.0, CMake 3.28.3, Ninja 1.11.1.
- Binary: `/tmp/opencode/jitterlab-build-release/jitterlab`, SHA-256
  `365eaffeb61d55a4fd85cd2db6a0c2a855584abceff8d25d2a70b8b20a4a0a1e`.
- Each report was re-validated with `jitterlab report --input FILE --format json`; all 21 runs
  exited 0 with `status: completed`.
- Reports contain no environment block; provenance is external to the canonical report per
  ADR-015/ADR-016.

## Scenario results

All rows are raw topology (3 threads) unless marked `buffered` (4 threads). `planned_loss`
excludes burst drops; `reorder pairs` shows `planned_reorder_pairs` over
`planned_reorder_eligible_pairs`. `delivered` counts packets handed to delivery (raw delivery is
at receive time; buffered delivery is at playout).

| Run | Offered | Planned loss / burst | Reorder pairs | Sent | Delivered | Delivery p50 / p99 (ms) | Wire jitter (ms) | Ordered ratio |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `baseline_raw` | 5000 | 0 / 0 | 0 / 2500 | 5000 | 5000 | 0.074 / 0.460 | 0.037 | 1.000000 |
| `loss_1_raw` | 5000 | 56 / 0 | 0 / 2472 | 4944 | 4944 | 0.074 / 0.863 | 0.214 | 1.000000 |
| `loss_2_raw` | 5000 | 106 / 0 | 0 / 2447 | 4894 | 4894 | 0.094 / 1.162 | 0.044 | 1.000000 |
| `loss_5_raw` | 5000 | 256 / 0 | 0 / 2372 | 4744 | 4744 | 0.078 / 0.738 | 0.051 | 1.000000 |
| `loss_10_raw` | 5000 | 521 / 0 | 0 / 2239 | 4479 | 4479 | 0.092 / 1.626 | 0.040 | 1.000000 |
| `jitter_20_raw` | 5000 | 0 / 0 | 0 / 2500 | 5000 | 5000 | 10.025 / 20.096 | 6.269 | 0.292800 |
| `reorder_10_raw` | 5000 | 0 / 0 | 261 / 2500 | 5000 | 5000 | 0.079 / 1.296 | 0.085 | 0.947800 |
| `burst_loss_5_len_4_raw` | 5000 | 0 / 836 | 0 / 2082 | 4164 | 4164 | 0.084 / 0.998 | 0.046 | 1.000000 |
| `rate_100_raw` | 500 | 0 / 0 | 0 / 250 | 500 | 500 | 0.107 / 1.533 | 0.232 | 1.000000 |
| `rate_5000_raw` | 25000 | 0 / 0 | 0 / 12500 | 25000 | 25000 | 0.045 / 0.890 | 0.195 | 1.000000 |
| `payload_64_raw` | 5000 | 0 / 0 | 0 / 2500 | 5000 | 5000 | 0.096 / 3.136 | 0.035 | 1.000000 |
| `payload_1000_raw` | 5000 | 0 / 0 | 0 / 2500 | 5000 | 5000 | 0.083 / 0.987 | 0.060 | 1.000000 |
| `payload_1428_raw` | 5000 | 0 / 0 | 0 / 2500 | 5000 | 5000 | 0.088 / 0.824 | 0.113 | 1.000000 |
| `compare_raw` | 5000 | 256 / 0 | 224 / 2372 | 4744 | 4744 | 10.296 / 20.033 | 6.212 | 0.292580 |
| `compare_buffered_delay_20` | 5000 | 256 / 0 | 224 / 2372 | 4744 | 4744 | 24.018 / 24.088 | 6.118 | 1.000000 |
| `compare_buffered_delay_40` | 5000 | 256 / 0 | 224 / 2372 | 4744 | 4744 | 44.096 / 44.165 | 6.245 | 1.000000 |
| `compare_buffered_delay_80` | 5000 | 256 / 0 | 224 / 2372 | 4744 | 4744 | 84.015 / 84.086 | 6.077 | 1.000000 |
| `capacity_64_buffered` | 5000 | 256 / 0 | 224 / 2372 | 4744 | 4744 | 47.046 / 47.116 | 6.204 | 1.000000 |
| `capacity_4096_buffered` | 5000 | 256 / 0 | 224 / 2372 | 4744 | 4744 | 44.064 / 44.121 | 6.241 | 1.000000 |
| `capacity_65536_buffered` | 5000 | 256 / 0 | 224 / 2372 | 4744 | 4744 | 44.021 / 44.090 | 6.206 | 1.000000 |

`reorder pairs` reflects triggered pairs; observed ordered ratio is measured separately (for
example `reorder_10_raw` triggered 261 pairs and observed 261 out-of-order arrivals in that run).

## Raw vs buffered trade-off

The fixed impairment scenario (`rate=1000`, `payload=256`, `loss=5%`, `jitter=20 ms`,
`reorder=10%`, seed `20261229`) makes the trade-off visible:

| Delay | Delivered | Expired / missing | Delivered out of order | Ordered ratio | Delivery p50 (ms) | Buffer peak / mean packs |
|---:|---:|---:|---:|---:|---:|---:|
| raw | 4744 | 0 | 3356 | 0.292580 | 10.296 | n/a |
| 20 ms | 4744 | 256 | 0 | 1.000000 | 24.018 | 21 / 12.992911 |
| 40 ms | 4744 | 256 | 0 | 1.000000 | 44.096 | 40 / 31.729759 |
| 80 ms | 4744 | 256 | 0 | 1.000000 | 84.015 | 80 / 68.878818 |

The buffer restores ordering (`ordered_delivery_ratio = 1.000000`, zero delivered out of order)
at the cost of roughly the configured playout delay plus queueing, and it reports the planned
losses as `expired_missing` in the buffer view rather than adding them to wire `lost`. Capacity
64/4096/65536 runs all completed with zero `buffer_overflow_dropped`; observed peak occupancy was
43/40/40 packets, so the smallest capacity was tight but sufficient for this scenario.

## Reproducibility

`baseline_raw` and `repro_baseline_raw` used the same config and seed. The script verified
identical config and planned counts:

```text
config and planned counts identical: offered=5000 planned_loss_drops=0 planned_burst_drops=0 planned_reorder_eligible_pairs=2500 planned_reorder_pairs=0
```

Observed timing varied as expected on a real host (for example delivery p50 0.074 ms vs
0.079 ms, wire jitter 0.037 ms vs 0.068 ms); observed timings are never part of the plan
reproducibility gate.

## Long-run check (M6-T7)

`JITTERLAB_LONG_RUN_DURATION=60 JITTERLAB_TEST_BIN=/tmp/opencode/jitterlab-build-release/jitterlab_tests benchmarks/soak.sh`
ran `Loopback.LongRunOptIn` for 60 s raw + 60 s buffered; it completed in 121.059 s with the
test passing and clean finalize/drain and accounting checks.

## Limitations

- Loopback only (`127.0.0.0/8`); results say nothing about physical-network loss, congestion,
  or jitter.
- Simulated impairment is applied at the sender before `sendto` and is labeled separately from
  observed wire counters.
- Timing values are single-run observations on one shared host and are not stable performance
  guarantees.
- No claim of production RTP, guaranteed real-time delivery, recovery, congestion control, or
  hardware acceleration is made; see [`NON_GOALS.md`](NON_GOALS.md).
