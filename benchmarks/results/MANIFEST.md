# Curated benchmark evidence manifest

`v1/` is the verified evidence bundle published on 2026-12-30 from real executions of the
Release `jitterlab` binary. All canonical reports were produced by `benchmarks/run_matrix.sh`
and validated with `jitterlab report --input FILE --format json`; the publisher
(`benchmarks/publish_results.sh`) re-validated every report, checked `environment.json`, built
`manifest.json` with SHA-256 bindings, and verified the destination after copying. No numbers
in this directory are hand-entered.

## Bundle layout

Everything under `v1/` is allowlisted by the publisher; `manifest.json` binds
`environment.json`, `commands.txt`, and each report/CSV pair through one-way `report_file` /
`report_sha256` and `csv_file` / `csv_sha256` entries. Canonical reports contain no
`environment` block (schema v1); provenance is external in `environment.json`.

| File | What it is |
|---|---|
| `manifest.json` | Bundle index: file SHA-256 list and one-way report/CSV hash bindings |
| `environment.json` | Host, toolchain, Release build, binary SHA-256, git revision/dirty count, duration, seed |
| `commands.txt` | Exact 21 benchmark command lines in order |
| `<name>.json` | Canonical schema v1 report (`status: completed`) for each of the 21 runs |
| `<name>.csv` | Flat CSV export matching its JSON report |

The 21 runs are: `baseline_raw`; `loss_1_raw`, `loss_2_raw`, `loss_5_raw`, `loss_10_raw`;
`jitter_20_raw`; `reorder_10_raw`; `burst_loss_5_len_4_raw`; `rate_100_raw`, `rate_5000_raw`;
`payload_64_raw`, `payload_1000_raw`, `payload_1428_raw`; `compare_raw`;
`compare_buffered_delay_20`, `compare_buffered_delay_40`, `compare_buffered_delay_80`;
`capacity_64_buffered`, `capacity_4096_buffered`, `capacity_65536_buffered`; and
`repro_baseline_raw`.

## Matrix provenance

Exact commands:

```sh
cd /home/aman/projects/jitterlab
JITTERLAB_REBUILD=1 benchmarks/run_matrix.sh > /tmp/opencode/m6-matrix-final.log 2>&1
benchmarks/publish_results.sh > /tmp/opencode/m6-publish-final.log 2>&1
```

Observed result: matrix exit 0, `matrix complete: 21 runs`, every JSON re-validated;
publisher exit 0, `published verified bundle: .../benchmarks/results/v1 (21 reports + CSVs)`.

- Matrix: 20 distinct configurations / 21 sequential runs, 5 s default duration, seed
  `20261229`, Release build at `/tmp/opencode/jitterlab-build-release/jitterlab`.
- Binary SHA-256:
  `365eaffeb61d55a4fd85cd2db6a0c2a855584abceff8d25d2a70b8b20a4a0a1e`.
- Host/toolchain: Linux 6.8.0-163-generic x86_64, Intel Core i3-4005U (4 CPUs), GCC 13.3.0,
  CMake 3.28.3, Ninja 1.11.1.
- Reproducibility check passed:
  `config and planned counts identical: offered=5000 planned_loss_drops=0 planned_burst_drops=0 planned_reorder_eligible_pairs=2500 planned_reorder_pairs=0`.
- Source staging directory: `/tmp/opencode/jitterlab-results/` (raw `.txt` prefixes and logs
  remain under `/tmp/opencode`; only the allowlisted JSON/CSV files are published here).

## Demo transcript provenance (not part of the v1 bundle)

Exact command:

```sh
cd /home/aman/projects/jitterlab
benchmarks/demo.sh > /tmp/opencode/m6-demo-final.log 2>&1
```

Observed result: exit 0, 15 s × 3 runs (raw, buffered playout 40 ms, raw repeat), both JSON
reports validated, report rendered, `report --compare` rendered, and reproducibility check
passed (`offered=15000 planned_loss_drops=778 planned_burst_drops=0 planned_reorder_eligible_pairs=7111 planned_reorder_pairs=742`).
The full terminal log is `/tmp/opencode/m6-demo-final.log`, demo reports/CSVs are under
`/tmp/opencode/jitterlab-results/demo/`, and the observed highlights are recorded in
[`../../docs/DEMO.md`](../../docs/DEMO.md). Demo artifacts are deliberately not added to
`v1/` because the publisher accepts exactly the allowlisted 21-run matrix bundle.

## Additional evidence

- Performance summary and trade-off: [`../../docs/PERFORMANCE.md`](../../docs/PERFORMANCE.md).
- Live demo command and transcript highlights: [`../../docs/DEMO.md`](../../docs/DEMO.md).
- Post-synthesis build/test/soak commands and results: [`../../docs/PROGRESS.md`](../../docs/PROGRESS.md).
