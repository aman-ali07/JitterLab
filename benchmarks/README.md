# JitterLab benchmarks

Artifacts in `results/` are curated, verbatim copies from real executions of the Release
`jitterlab` binary (see `results/MANIFEST.md` for the source paths, commands, and date); the full raw
outputs remain under `/tmp/opencode/jitterlab-results` and `/tmp/opencode/jitterlab-demo`. Nothing
in this directory is hand-entered measurement data.

## Build requirement

Benchmark numbers must come from a **Release** build. The scripts default to
`/tmp/opencode/jitterlab-build-release/jitterlab` and build it (`cmake -DCMAKE_BUILD_TYPE=Release`)
on demand when the binary is missing (or when `JITTERLAB_REBUILD=1`). Set `JITTERLAB_BIN` to
reuse an existing Release binary, or `JITTERLAB_SKIP_BUILD=1` to forbid building. Build output
goes to `/tmp/opencode`; no build artifacts are written under `/home`.

`jitterlab benchmark` records the build type and sanitizer selection in the report's
`environment` block (`JITTERLAB_BUILD_TYPE`, `JITTERLAB_SANITIZERS` compile definitions set by
CMake).

## Run the matrix

```sh
benchmarks/run_matrix.sh
```

Environment overrides: `JITTERLAB_RESULTS_DIR` (default `/tmp/opencode/jitterlab-results`),
`JITTERLAB_MATRIX_DURATION` (default `5` s, 1–600), `JITTERLAB_MATRIX_SEED` (default
`20261229`), `JITTERLAB_BIN`, `JITTERLAB_BUILD_DIR`, `JITTERLAB_REBUILD`,
`JITTERLAB_SKIP_BUILD`.

The script safely cleans and recreates the results directory. It refuses any path outside
`/tmp/opencode/`, so generated artifacts are never written into the repository. After
verification, a curated subset may be copied into `benchmarks/results/` for the evidence pack.

Outputs per run: `*.json` (canonical report), `*.csv` (flat export), `*.txt` (live table plus
stderr). `commands.txt` lists exact benchmark commands in order; `environment.txt` records UTC
time, hostname, `uname`, CPU model/count, C++ compiler (`CXX`), build tool versions,
`cmake_build_type=Release`, `sanitize` (`JITTERLAB_SANITIZE` or `none`), binary path and SHA-256,
git revision/dirty count, duration, and seed.

Every JSON report is re-validated with `jitterlab report --input FILE --format json`, which
enforces the canonical schema, `status: "completed"`, and accounting identities. The matrix is
21 sequential runs: baseline; loss 1/2/5/10%; jitter 20 ms; reorder 10%; burst loss 5% length 4;
rates 100/1000/5000 pps; payloads 64/256/1000/1428 bytes; raw vs buffered playout 20/40/80 ms
on a fixed impairment scenario; buffer capacity 64/4096/65536 packets; and a reproducibility
run (`repro_baseline_raw`) with the same config and seed as `baseline_raw`. At the default
5 s duration the full matrix takes roughly 110–120 seconds.

Reproducibility check: `baseline_raw.json` and `repro_baseline_raw.json` must have identical
`config` blocks and identical `offered`, `planned_loss_drops`, `planned_burst_drops`, and
`planned_reorder_pairs` values. Observed counters and timings are not compared.

## Live demo

```sh
benchmarks/demo.sh
```

Environment overrides: `JITTERLAB_DEMO_DURATION` (default `15` s, clamped to 1–60),
`JITTERLAB_DEMO_SEED` (default `20261229`), `JITTERLAB_DEMO_OUT` (default
`/tmp/opencode/jitterlab-demo`, must stay under `/tmp/opencode/`), `JITTERLAB_BIN`,
`JITTERLAB_BUILD_DIR`, `JITTERLAB_REBUILD`, `JITTERLAB_DEMO_SKIP_BUILD=1`.

The demo runs a raw baseline and a buffered candidate (playout delay 40 ms) with the same
traffic, seed, and impairment (1000 pps, loss 5%, jitter 20 ms, reorder 10%, payload 256 B),
validates both JSON reports, renders the canonical buffered report, compares candidate against
baseline, then repeats the raw run with the same seed and requires identical config and planned
counts (`offered`, `planned_loss_drops`, `planned_burst_drops`, `planned_reorder_pairs`).
With the default 15 s duration the three runs take roughly 45–50 seconds, fitting a 60–90
second demo budget. It writes only under `/tmp/opencode/jitterlab-demo` by default and refuses
any output path outside `/tmp/opencode/`.

## Long-run soak (opt-in)

```sh
benchmarks/soak.sh
```

Runs `Loopback.LongRunOptIn` (raw + buffered bounded benchmark runs, default 1000 pps for
10 seconds each) with `JITTERLAB_LONG_RUN=1`. The test binary defaults to
`/tmp/opencode/jitterlab-build-release/jitterlab_tests` (falling back to
`/tmp/opencode/jitterlab-build/jitterlab_tests`); override with `JITTERLAB_TEST_BIN`. Set
`JITTERLAB_LONG_RUN_DURATION` (1–600 seconds) to change the per-topology duration and
`JITTERLAB_SOAK_LOG` (default `/tmp/opencode/jitterlab-soak.log`, must stay under
`/tmp/opencode/`) to change the saved output path. The soak is never part of a normal `ctest`
run; the test skips immediately unless `JITTERLAB_LONG_RUN=1` is set.
