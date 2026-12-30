# JitterLab CLI Specification (v1)

Binding command-line interface for the `jitterlab` binary. Implements FR-07 within the corrected JitterLab name. See ADRs 009–011, 015, 016, 018, 019.

## 1. General rules

- Diagnostics and errors go to **stderr**; `benchmark`, `report`, and health summaries go to **stdout** unless a file flag is used. Progress diagnostics use stderr.
- Help/version forms: `--version` prints the version to stdout and exits 0; `--help` prints global help to stdout and exits 0; `jitterlab <command> --help` prints per-command help to stdout and exits 0. `-h`, `-V`, and the `help` alias/command are removed and rejected as usage errors. Extra arguments after `--help`/`--version` are usage errors (exit 1).
- **Strict long-option grammar:** options are `--name value` pairs using only documented long names. Short options, abbreviations, `--name=value`, positional operands, and a `--` terminator are rejected. A value beginning with `--` is treated as a missing value. Duplicate options are rejected. Unknown flags, missing values, and extra arguments are usage errors (exit 1).
- Units: probabilities in percent matching `^[0-9]+(\.[0-9]{1,2})?$` within `0.00`–`100.00` (no signs, exponents, NaN/inf, whitespace, or `%` suffix; stored as exact integer basis points per `IMPAIRMENT.md` §2), times in integer milliseconds (`--delay`, `--jitter`, `--playout-delay`), rate in packets/second, payload in bytes, duration in seconds, seed/session IDs unsigned 64-bit integers. Integer flags accept unsigned decimal digits only. JSON uses integer nanoseconds (latency percentiles/max/counts) or canonical fixed 6-decimal numbers (means/ratios/throughput/occupancy) and basis points; see `METRICS_AND_REPORTS.md`.
- Numeric validation happens once at the CLI boundary. Reject negative values, non-finite values, out-of-range values, extra decimal places in percentages, conflicting flags, empty/colliding output paths, duplicate options, and unknown flags. Exit code 1 on usage errors.
- Default host/bind is loopback (`127.0.0.1`) and must be stated in help/report. `--host` and `--bind` accept **strict IPv4 literals in `127.0.0.0/8` only**; hostnames, IPv6, empty strings, whitespace/port forms, and non-loopback addresses are rejected at the CLI boundary with usage exit 1. IPv6-specific behavior is deferred.
- `--session-id` is accepted only by `sender` and `receiver`, must be nonzero; `--session-id 0` is a usage error. `benchmark` does not accept `--session-id`.
- **Signals and RunControl:** a single orchestrator-owned `RunControl` owns stop/cancel state and the first terminal cause. Signal handlers only set a lock-free signal flag and ignore `SIGPIPE`; the orchestrator polls it, requests orderly cancellation, wakes workers (`wake_all`), joins threads producer-first, and writes an aborted JSON report where applicable. A second signal calls `_exit(128 + sig)`. All waits are bounded (≤5 ms polls) and recheck their predicates. Exit on first SIGINT/SIGTERM is 130/143; the first terminal cause wins.
- Signal/exit precedence for commands that launch work: usage/config error 1 (no report) → signal interruption 130/143 (benchmark still attempts to write the aborted JSON report) → runtime/I/O/write failure 2 → integrity/incomplete 3 → success 0.
- Default `--json-out` path is CWD-relative `results.json`; examples use `/tmp/opencode/...`.
- Output path rules: empty `--json-out` or `--csv-out`, or paths that collide (identical or lexically normalized-equal absolute paths) → usage exit 1. `report --input FILE --compare FILE` (the same path) is allowed as a self-comparison.
- Human-readable output is ASCII-only, at most 79 columns, with no ANSI/color. Missing (`null`) values render as `n/a`; percentages use 2 decimal places; milliseconds, throughput, and mean occupancy use 3 decimal places. JSON/CSV retain canonical integer/fixed-6 forms.
- Build location is outside the repo due `/home` disk limits: `/tmp/opencode/jitterlab-build*`.

## 2. Commands

### 2.1 `sender`

```text
jitterlab sender [--host 127.0.0.1] --port P --rate N [--duration S]
                 [--payload B] [--loss PCT] [--delay MS] [--jitter MS]
                 [--reorder PCT] [--burst-loss PCT] [--burst-length L]
                 [--seed U64] [--session-id U64]
```

- `--port` and `--rate` are required. `--host` defaults to `127.0.0.1` (loopback IPv4 literal only).
- Without `--duration`, runs until SIGINT/SIGTERM. With `--duration`, sends `rate * duration` offered packets, drains delayed sends, then exits. A streaming standalone sender (no `--duration`) with `--reorder > 0` is rejected as a usage/config error (exit 1) because reorder needs a full finite pre-pass.
- Prints the chosen session ID and a short final sender summary (offered, planned drops, planned eligible/selected reorder pairs, sent, send errors, late sends) as human-readable status. It does not claim delivery or loss on the wire.
- Uses the same impairment planner as `benchmark`; `--seed` defaults to `1`. If `--session-id` is omitted, draw a nonzero ID from the OS CSPRNG (`getrandom`, retry `EINTR`, redraw zero; fail startup with exit 2 rather than use a weak PRNG) and print it. `--session-id 0` is a usage error.
- `--rate`: 1–100000; `--duration`: 1–600 s; `--payload`: 0–1428 bytes (default **256**, same as benchmark); impairment ranges and percentage grammar per `IMPAIRMENT.md`. `rate * duration > 10,000,000` rejected. `--burst-length` is accepted and recorded but inert when `--burst-loss 0`.
- Send errno policy: `EINTR`/`EAGAIN`/`EWOULDBLOCK` waits for `POLLOUT` in ≤5 ms slices (cancel-aware) and retries without counting a `sendto` attempt. `ENOBUFS` is transient: `send_errors` increments and the run continues, but `send_errors > 0` prevents a completed verdict (the sender exits 3 after printing its summary). Other permanent errors (e.g. `EBADF`, `EMSGSIZE`, `EPIPE`) or a short `sendto` increment `send_errors` and abort the run with runtime error (exit 2). `send_attempts = sent_ok + send_errors` counts only actual `sendto` outcomes, not retries.

### 2.2 `receiver`

```text
jitterlab receiver --port P [--bind 127.0.0.1] [--duration S]
                   [--playout-delay MS] [--rate N] [--buffer-capacity C]
                   [--session-id U64]
```

- `--port` required. `--bind` defaults `127.0.0.1` (loopback IPv4 literal only).
- Without `--duration`, runs until SIGINT/SIGTERM. With `--duration`, the measurement timer starts when the first accepted valid packet of the accepted/latched session arrives (startup idle time does not consume the window); if no packet ever arrives it keeps waiting until signalled (documented v1 limitation).
- `--playout-delay` defaults `0` (raw mode, no jitter stage). When `> 0`, `--rate` is **required** and sets the nominal packet interval for the anchor playout schedule; `--buffer-capacity` defaults 4096. On stop, a standalone buffer leaves any residual occupancy unflushed and invents no trailing missing sequences (ADR-019).
- Inert flags are accepted: in raw mode (`--playout-delay 0`), `--rate` and `--buffer-capacity` are accepted but inert (and their raw inert values are not printed). This follows the accepted/recorded policy: inert flags are accepted rather than rejected.
- `--session-id`, if given, must be nonzero and filters to that session; otherwise latches the first structurally valid packet's nonzero session. Zero-session packets are `foreign_session` and never latched. The session ID is printed in standalone receiver diagnostics (canonical JSON/CSV reports omit it).
- Prints an observational summary (valid/unique/duplicates/out-of-order/stale/invalid structural categories/foreign/admission and buffer stats). Standalone receivers process accepted packets directly without a receiver→jitter queue, so `admission_drops` is 0; the bounded ingress queue applies only to benchmark buffered runs (see below). It does not print a delivery ratio or claim packet loss from sequence gaps alone, because it does not know trailing offered packets.
- `--duration`: 1–600 s; `--playout-delay`: 0–60000 ms; `--rate`: 1–100000; `--buffer-capacity`: 1–1,048,576.
- Transport handling: `MSG_TRUNC` returns the true datagram length; oversized datagrams are rejected with `invalid_oversized` and zero-length datagrams with `invalid_short`. Validation uses stop-at-first order per `PROTOCOL.md` §5; zero-session or mismatched sessions count `foreign_session`. `EINTR` is retried and `EAGAIN`/`EWOULDBLOCK` waits for readiness; setup/permanent socket errors exit 2.

### 2.3 `benchmark`

```text
jitterlab benchmark [--loss PCT] [--delay MS] [--jitter MS] [--reorder PCT]
                    [--burst-loss PCT] [--burst-length L] [--rate N]
                    [--duration S] [--payload B] [--seed U64]
                    [--playout-delay MS] [--buffer-capacity C]
                    [--json-out FILE] [--csv-out FILE]
```

`benchmark` does not accept `--session-id`.

FR-07 example that must remain valid:

```text
jitterlab benchmark --loss 5 --jitter 20 --duration 60
```

Defaults:

| Flag | Default | Range / notes |
|---|---|---|
| `--rate` | `1000` pps | 1–100000 |
| `--duration` | `10` s | 1–600; `rate * duration <= 10,000,000` |
| `--payload` | `256` bytes | 0–1428; application payload excluding 24-byte header |
| `--seed` | `1` | uint64 |
| `--loss` | `0` | 0–100 %, 2 decimals max |
| `--burst-loss` | `0` | 0–100 %, 2 decimals max |
| `--burst-length` | `4` | 1–1000 when burst-loss > 0; accepted but inert when burst-loss is 0 |
| `--delay` | `0` ms | 0–60000 |
| `--jitter` | `0` ms | 0–60000 |
| `--reorder` | `0` | 0–100 %, 2 decimals max |
| `--playout-delay` | `0` ms | 0 = raw topology; 1–60000 = buffered |
| `--buffer-capacity` | `4096` packets | 1–1,048,576; used only when buffered |
| `--json-out` | `results.json` (CWD-relative) | canonical JSON report path; must be non-empty and not collide with `--csv-out`; write atomically (temp + rename) |
| `--csv-out` | none | optional flat CSV export; must be non-empty and distinct from `--json-out` |

Behavior:

- Validates config and rejects `rate * duration > 10,000,000` before starting.
- The benchmark orchestrator binds and owns the loopback sockets; receiver is bound to `127.0.0.1:0`, ephemeral port read via `getsockname`. It starts consumers (collector, jitter if any, receiver) before the producer, reaches a readiness barrier before starting the sender, sends over real IPv4 loopback UDP, and joins producer-first (sender → receiver → jitter → collector). The sender draws an internal nonzero session ID.
- Offered count `N = rate * duration`; duration defines the offer window; delayed packets are drained before finalization. Derived deadlines bound teardown: sender `max_due + 5 s`, receiver 500 ms post-sender grace, jitter `last_deadline + 5 s`. The first terminal cause wins.
- Buffered benchmark runs pass accepted unique arrivals through a bounded ingress queue (`recv_q`, capacity 4096, nonblocking producer push) to the jitter stage. If the queue is full, the receiver drops admission and increments `admission_drops` (local overload, not configured loss); `buffer.admitted = unique_arrivals - admission_drops`. Raw benchmark runs do not use `recv_q` and have `admission_drops == 0`.
- Prints one human-readable summary table to **stdout** (status, traffic, delivery, latency, jitter, throughput, buffer, completeness failures). It must clearly state simulated sender-side impairment, raw vs buffered topology, and that latency is same-host and includes simulated delay. Incomplete/aborted runs are visibly marked and do not print a normal complete-looking summary. Summary tables are ASCII-only, ≤79 columns, no ANSI/color.
- A finalized run **always** attempts to write canonical JSON to `--json-out` with `status` marked (`completed`, `incomplete`, or `aborted`), including on aborted/signal runs. `--csv-out` is written only for a completed report with clean checks; on any non-zero exit no CSV row is produced.
- Exit codes: 0 completed with clean checks; 1 usage/config; 2 socket/I/O/internal/write; 3 incomplete/failed metrics integrity; 130/143 on signal interruption. Precedence after argument validation: signal 130/143 (still attempts the aborted JSON report) → runtime/I/O/write 2 → integrity 3 → success 0.
- Send errno policy matches standalone sender: `EINTR`/`EAGAIN`/`EWOULDBLOCK` waits/retries without counting an attempt; `ENOBUFS` increments `send_errors` and continues, but `send_errors > 0` fails the completed-run check (incomplete, exit 3); other permanent `sendto` errors or a short send increment `send_errors` and abort with runtime error (exit 2). Completed runs require `send_errors == 0`.

### 2.4 `report`

```text
jitterlab report --input FILE [--compare FILE] [--format table|json|csv]
```

- `--input` is a canonical JitterLab JSON report; CSV is not accepted as input. `--format` defaults to `table`.
- `report` never reruns a benchmark and never invents data. Parsing enforces the schema/limits in `METRICS_AND_REPORTS.md` §9 and accepts structurally valid incomplete/aborted/failed-check reports; `validate_report` then recomputes accounting/status checks without trusting stored `status` or `completeness.checks`. Incomplete/inconsistent reports → exit 3 (diagnostics on stderr only, stdout empty).
- `--format json` pretty-prints canonical JSON; `--format csv` emits the single flat CSV row with the fixed header (unique header, lowercase booleans, null empty).
- `--compare FILE` compares `FILE` (raw-playout baseline) with `--input` (buffered-playout candidate) per `METRICS_AND_REPORTS.md` §8. Both inputs must be canonical JSON; supported with table or JSON output only; **`--format csv --compare` is a usage error (exit 1), checked before any reads**. `--input` and `--compare` may be the same path (self-comparison). Must-match scenario fields, all `method` fields, and planned loss/burst/reorder counts; `playout_delay_ns`, `buffer_capacity_packets`, and threading topology/thread count may differ. Evidence-grade comparisons additionally require matching bundle manifest/binary/environment stable fields. Incompatible scenarios → exit 1, empty stdout, no table and no comparison JSON (there is no `compatible:false` JSON). Compatible JSON output uses `kind: "jitterlab.comparison"` with 30 shared delta keys.
- **Report exit precedence:** usage 1 (including `--format csv --compare`, before reads) → read I/O 2 → schema/limits 3 → incomplete/inconsistent 3 → incompatible compare 1 (only after both inputs are valid) → success 0. Stdout is empty on every nonzero exit. A table failure block is emitted only for `--format table`; JSON/CSV emit nothing on exit 3.
- Failed accounting checks in the input report → exit 3 and render the failed checks on stderr, not normal results.

## 3. Exit codes

| Code | Meaning |
|---:|---|
| `0` | Command completed successfully: benchmark completed with clean checks, report rendered, standalone run stopped normally, or repair not applicable. Configured 100% loss can still exit 0 if all accounting resolves and checks pass. |
| `1` | Usage/config error: unknown/duplicate flag, bad value/range/precision/grammar, conflicting modes, incompatible comparison, `--format csv` with `--compare`. |
| `2` | Runtime I/O or system failure: socket bind/open/send setup error, thread/system failure, fatal send error, input file unreadable, output write failure. |
| `3` | Incomplete measurement or report integrity failure: stats queue overflow, `send_errors > 0`, `stale_outside_window`/clock violations, failed accounting checks, invalid report schema/status or incomplete/inconsistent report. |
| `130` / `143` | Process interrupted by SIGINT / SIGTERM after orderly cancellation; partial report marked `aborted` if applicable. A second signal calls `_exit(128 + sig)` immediately. |

Metrics that cannot be computed are `null` (JSON) / empty (CSV), never zero by convention. Exit status describes process/measurement health, never whether the experiment produced an attractive result.

## 4. Output and deferred CLI surface

- Table, CSV, and JSON must derive from the same report model. No separate metric calculations in renderers.
- CSV schema and compare compatibility rules live in `METRICS_AND_REPORTS.md`.
- Provenance (`environment.json`, `commands.txt`, `manifest.json`) lives in the external evidence bundle, not the canonical report or CLI output (ADR-016).
- Deferred v1 flags: `--rx-workers`, `--reorder-delay`, `--count`, adaptive-playout flags, multiple compare files, Python plotting flags, IPv6-specific flags, capture/PCAP flags, CSV-as-input. Do not add these without an accepted ADR.

## 5. Examples after M5

```sh
jitterlab benchmark --rate 1000 --duration 60 --payload 256 --seed 1 \
  --loss 5 --burst-loss 0 --burst-length 4 --delay 0 --jitter 20 --reorder 0 \
  --json-out /tmp/opencode/run.json
jitterlab report --input /tmp/opencode/run.json
jitterlab benchmark --rate 1000 --duration 60 --payload 256 --seed 1 \
  --loss 5 --burst-loss 0 --burst-length 4 --delay 0 --jitter 20 --reorder 0 \
  --playout-delay 40 --buffer-capacity 4096 \
  --json-out /tmp/opencode/buffered.json
jitterlab report --input /tmp/opencode/buffered.json --compare /tmp/opencode/run.json
```

(Baseline and candidate share rate, duration, payload, seed, loss, burst, delay, jitter, and reorder settings and differ only in `playout-delay` / `buffer-capacity`. These show command shape; they are not test evidence. Use `--duration`; there is no `--dur` alias and no short-option aliases.)
