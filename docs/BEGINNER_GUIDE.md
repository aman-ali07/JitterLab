# JitterLab — Beginner's Guide (Plain English)

This guide assumes **no networking background**. If you can open a terminal and
copy-paste, you can run JitterLab and understand its output.

## What is JitterLab?

Imagine a test lab for network packets. JitterLab creates a stream of UDP packets
on your own computer (the "loopback" address `127.0.0.1`), deliberately makes
some of them late, out of order, or missing, and then measures what actually
arrived.

It answers questions like:

- If 5% of packets are lost and 20 ms of jitter is added, what happens to delivery?
- Does a **jitter buffer** (a short waiting room that reorders packets before
  delivering them) fix the ordering? What does it cost in delay?
- Can the same experiment be repeated with the same results?

It is a **command-line tool (CLI)**. There is no window, buttons, or dashboard.
You type commands in a terminal, and it prints a report and saves JSON/CSV files.

> Everything happens on your own machine and only over loopback. It is not an
> internet speed test and it does not send traffic to other computers.

## Before you start

You need Linux and the `jitterlab` command installed (see the
[Install section](../README.md#install) in the README).

Check that it works:

```sh
jitterlab --version
```

Expected output:

```text
jitterlab 1.0.0
```

If you see `Command not found`, the package is not installed or `/usr/bin` is not
in your `PATH`.

## Your first experiment (about 15 seconds)

Create a folder for the results and move into it:

```sh
mkdir -p ~/jitterlab-demo
cd ~/jitterlab-demo
```

### Step 1 — Run a raw benchmark

This simulates 1,000 packets per second for 5 seconds, with 5% loss, 20 ms of
jitter, and 10% reordering. **Raw** means there is no jitter buffer: packets are
delivered in whatever order they arrive.

```sh
jitterlab benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --json-out raw.json --csv-out raw.csv
```

### Step 2 — Run the same benchmark with a 40 ms jitter buffer

Same traffic and impairment, but now add `--playout-delay 40`. Packets wait up
to 40 ms so they can be delivered in the correct order.

```sh
jitterlab benchmark --rate 1000 --duration 5 --loss 5 --jitter 20 --reorder 10 \
  --playout-delay 40 --json-out buffered.json
```

### Step 3 — Compare the two runs

```sh
jitterlab report --input buffered.json --compare raw.json
```

Look for these lines in the comparison table:

- `delivered_out_of_order` — should drop to `0` with the buffer.
- `ordered_delivery_ratio` — should rise toward `1.000000` (100%).
- `delivery_p50_ns` — should increase, because buffering adds delay.

That is the whole trade-off: **ordering improves, latency increases**.

> Numbers such as timing and latency will change slightly from run to run because
> this is real software running on a real machine. The **planned** loss/reorder
> counts are deterministic for a given `--seed`. The math is never invented.

### Step 4 — Optional: look at the saved files

```sh
ls
```

You will see `raw.json`, `raw.csv`, `buffered.json`, and (if you re-run a
benchmark without `--json-out`) a default `results.json`.

- `*.json` is the complete machine-readable report.
- `*.csv` is a one-row spreadsheet-friendly summary.

You can open the folder with `xdg-open .` (or your file manager).

## What the numbers mean

The report looks long at first, but most lines are counters. Here are the ones
that matter to a beginner.

### The top block

| Line | Plain meaning |
|---|---|
| `Status: completed` | The run finished normally. |
| `Result: COMPLETE` | All packets were accounted for; nothing went missing from the counters. |
| `Provenance` | How the test was set up: loopback network, sender-side simulated impairment, same-host clock. |
| `Topology: raw` | No jitter buffer (packets delivered on arrival). |
| `Topology: buffered` | Jitter buffer enabled (packets delivered in order after playout delay). |

### Traffic (sender)

| Line | Plain meaning |
|---|---|
| `offered=5000` | Total packets we tried to send (`rate × duration`). |
| `planned_loss_drops=251` | Packets deliberately dropped by the simulator (not a network measurement). |
| `planned_reorder_pairs=236` | Pairs of packets deliberately swapped by the simulator. |
| `sent_ok=4749` | Packets actually handed to the operating system for sending. |

### Receiver (wire)

| Line | Plain meaning |
|---|---|
| `datagrams_total=4749` | UDP packets that arrived at the receiver. |
| `invalid_* / foreign_session` | Malformed or wrong-session packets. Should be 0 in a normal run. |
| `unique_arrivals=4749` | Distinct packets that arrived. |
| `duplicates=0` | Packets that arrived more than once. |
| `out_of_order=3418` | Arrivals that were not in sequence order (expected when reordering is simulated). |

### Delivery

| Line | Plain meaning |
|---|---|
| `delivered=4749` | Packets handed to the user side. |
| `lost=0` | Missing on the wire (no recovery exists). |
| `expired_missing=251` | In the buffered view: packets that never arrived in time for playout. |
| `late_dropped=0` | Packets that arrived after their playout deadline. |
| `buffer_overflow_dropped=0` | Packets dropped because the buffer was full. |
| `delivered_out_of_order` | In the buffered view this should be `0`; in the raw view it matches reordered arrivals. |
| `ordered_delivery_ratio` | Fraction of delivered packets that were in order (`1.000000` = 100%). |
| `delivery_ratio` | Fraction of offered packets that were delivered. |

### Latency and jitter

- **Latency** is how long a packet took to be delivered, in milliseconds.
  - `p50` = median; `p95`/`p99` = 95th/99th percentile (slow tail);
    `max` = slowest packet.
  - `wire` = arrival time after the simulated delay/jitter.
  - `delivery` = time handed to the application (includes playout delay in
    buffered mode).
- **Jitter** is how much the delay varies. Lower is smoother.

### Buffer (buffered runs only)

| Line | Plain meaning |
|---|---|
| `enabled=true/false` | Whether the jitter buffer was used. |
| `capacity_packets=4096` | Maximum packets the buffer can hold. |
| `occupancy_peak_packets=38` | Most packets waiting at once. |
| `occupancy_end_packets=0` | Packets still waiting at the end (should drain to 0). |

### Completeness

| Line | Plain meaning |
|---|---|
| `all_offers_resolved=true` | Every offered packet was accounted for. |
| `stats_queue_overflow=false` | Statistics were not lost due to overload. |

Values that do not apply appear as `n/a`.

## Running the two programs separately (optional)

`benchmark` runs sender and receiver for you. You can also run them as separate
commands to see the raw sender output.

Terminal 1 (receiver — leave it running):

```sh
jitterlab receiver --port 19000 --duration 5 --playout-delay 40 --rate 200
```

Terminal 2 (sender — within 5 seconds):

```sh
jitterlab sender --port 19000 --rate 200 --duration 2 --loss 2 --seed 7
```

The sender prints a short summary of what it tried to send. It does **not**
claim anything about delivery or wire loss — that is the receiver's job. Stop
either command with `Ctrl+C` if needed.

## Changing the experiment

All options are optional except where noted; `benchmark` defaults are shown in
parentheses.

| Flag | What it controls | Range / notes |
|---|---|---|
| `--rate N` | Packets per second (default 1000) | 1–100000 |
| `--duration S` | Seconds to send (default 10) | 1–600; `rate × duration ≤ 10,000,000` |
| `--payload B` | Bytes of application data per packet (default 256) | 0–1428 |
| `--seed N` | Seed for the deterministic simulator (default 1) | Same seed = same planned drops/reorders |
| `--loss PCT` | Simulated packet loss (default 0) | 0–100, up to 2 decimals |
| `--burst-loss PCT` | Simulated loss in bursts (default 0) | 0–100 |
| `--burst-length L` | Burst size (default 4) | Used only when `--burst-loss > 0` |
| `--delay MS` | Fixed one-way delay (default 0) | 0–60000 ms |
| `--jitter MS` | Extra random delay variation (default 0) | 0–60000 ms |
| `--reorder PCT` | Chance of swapping packet pairs (default 0) | 0–100 |
| `--playout-delay MS` | Enable jitter buffer with this delay (default 0 = raw) | 0–60000 ms |
| `--buffer-capacity C` | Jitter-buffer size (default 4096) | 1–1,048,576 |
| `--json-out FILE` | Where to save the report (default `results.json`) | Must not collide with CSV path |
| `--csv-out FILE` | Optional CSV export | — |

Example — gentler loss, longer run:

```sh
jitterlab benchmark --rate 500 --duration 10 --loss 1 --jitter 10 \
  --json-out gentle.json
jitterlab report --input gentle.json
```

## Common questions and problems

| Symptom | What it means / what to do |
|---|---|
| `command not found` | Install the `.deb` or put the binary on your `PATH`; check with `which jitterlab`. |
| Download seems stuck or takes minutes | A GitHub CDN connection timed out. Use the `curl --connect-timeout 15 --retry 3 -O ...` command from the README. |
| `[sudo] password for ...` and nothing appears | Terminal passwords are hidden while typing. Type your login password and press Enter; `Sorry, try again` means it was empty or wrong. |
| `exit 1` / usage error | A flag is misspelled, missing a value, or out of range. Options use long names only (`--rate`, not `-r`), with `--name value` separated by a space. Run `jitterlab <command> --help`. |
| `Address already in use` | Pick a different `--port` for `sender`/`receiver`. |
| `only loopback` / rejected host | JitterLab intentionally accepts only `127.0.0.0/8` addresses. That is a design boundary, not a bug. |
| Exit code `3` | The measurement was incomplete or failed an accounting check. Read the message on stderr; rerun with the same command. |
| `n/a` in a table | That value does not apply (for example buffer stats in raw mode). |
| Compare refuses to run | Baseline and candidate must share the same scenario settings (except playout delay and buffer capacity). |

## What JitterLab is not

- Not a GUI app or live dashboard.
- Not an internet/router speed test — it only uses loopback on one machine.
- Not a production RTP stack, guaranteed-delivery transport, recovery mechanism,
  or congestion controller.
- It does not claim to fix a bad network; it measures the effect of impairment
  and the latency-vs-ordering trade-off.

See [`NON_GOALS.md`](NON_GOALS.md) for the exact boundaries.

## Where to go next

- [`README.md`](../README.md) — project overview, install, and full feature summary.
- [`CLI.md`](CLI.md) — every flag, default, range, and exit code.
- [`PERFORMANCE.md`](PERFORMANCE.md) — full 21-run benchmark matrix and results.
- [`DEMO.md`](DEMO.md) — the live demo script (`benchmarks/demo.sh`) and observed output.
- [`ARCHITECTURE.md`](ARCHITECTURE.md) — how the engine works internally.
- [`DECISIONS.md`](DECISIONS.md) — design decisions and trade-offs.
