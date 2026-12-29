# Curated benchmark evidence manifest

All files in this directory are verbatim copies (or, for `demo.log`, a verbatim capture with a
two-line provenance header) of artifacts produced by real runs of the Release `jitterlab`
binary in this session on 2026-12-29. Raw full outputs remain under `/tmp/opencode/`
(`/tmp/opencode/jitterlab-results`, `/tmp/opencode/jitterlab-demo`).

Common provenance (recorded in `environment.txt` and in each JSON `environment` block):
Release build in `/tmp/opencode/jitterlab-build-release` (`build_type=Release`,
`sanitizers=none`), seed `20261229`, host `aman-Inspiron-3542`, binary SHA-256
`c14b9ad58356245c61547338497931c509dfe43b4601735943c2d3e5bf86e08c`.

## Matrix artifacts

Exact command (`rc=0`, 21 runs, every JSON re-validated by the script):

```sh
cd /home/aman/projects/jitterlab && benchmarks/run_matrix.sh > /tmp/opencode/m6-matrix.log 2>&1
```

Default matrix duration 5 s; per-run commands are in `commands.txt` (full raw matrix is 268 KB).
Source directory: `/tmp/opencode/jitterlab-results/` (full log: `/tmp/opencode/m6-matrix.log`).

| File | Source path | What it is |
|---|---|---|
| `environment.txt` | `/tmp/opencode/jitterlab-results/environment.txt` | Host/toolchain/binary/git provenance for the matrix run |
| `commands.txt` | `/tmp/opencode/jitterlab-results/commands.txt` | Exact 21 benchmark command lines in order |
| `baseline_raw.json` | `/tmp/opencode/jitterlab-results/baseline_raw.json` | Baseline report (1000 pps, 256 B, 5 s): offered=5000, delivered=5000 |
| `baseline_raw.csv` | `/tmp/opencode/jitterlab-results/baseline_raw.csv` | Flat CSV export of the baseline run |
| `baseline_raw.txt` | `/tmp/opencode/jitterlab-results/baseline_raw.txt` | Live table + stderr of the baseline run |
| `compare_buffered_delay_40.json` | `/tmp/opencode/jitterlab-results/compare_buffered_delay_40.json` | Buffered playout-40 ms report on the fixed impairment scenario (5% loss, 20 ms jitter, 10% reorder): delivered=4744, expired_missing=256 |
| `compare_buffered_delay_40.csv` | `/tmp/opencode/jitterlab-results/compare_buffered_delay_40.csv` | Flat CSV export of the buffered playout-40 ms run |
| `compare_buffered_delay_40.txt` | `/tmp/opencode/jitterlab-results/compare_buffered_delay_40.txt` | Live table + stderr of the buffered playout-40 ms run |
| `repro_baseline_raw.json` | `/tmp/opencode/jitterlab-results/repro_baseline_raw.json` | Reproducibility run with baseline config and seed; config and planned counts identical to `baseline_raw.json` (offered=5000, planned_loss_drops=0, planned_burst_drops=0, planned_reorder_pairs=0) |

## Demo artifacts

Exact command (`rc=0`, default 15 s × 3 runs; reproducibility check passed):

```sh
cd /home/aman/projects/jitterlab && benchmarks/demo.sh > /tmp/opencode/m6-demo.log 2>&1
```

Source directory: `/tmp/opencode/jitterlab-demo/` (full log: `/tmp/opencode/m6-demo.log`).

| File | Source path | What it is |
|---|---|---|
| `demo_buffered.json` | `/tmp/opencode/jitterlab-demo/buffered.json` | Canonical buffered demo report (raw -> buffered playout 40 ms; offered=15000, delivered=14222, expired_missing=778) |
| `demo.log` | `/tmp/opencode/m6-demo.log` | Full demo console log: fixed-impairment raw/buffered tables, report render, `report --compare`, and reproducibility check (`offered=15000 planned_loss_drops=778 planned_burst_drops=0 planned_reorder_pairs=742`) |

Only runs that exited 0 and whose reports were validated by the scripts are included.
