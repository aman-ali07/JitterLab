"use client";

import { useEffect, useState } from "react";
import { ShaderBackground } from "@/components/ShaderBackground";

const REPO = "https://github.com/aman-ali07/JitterLab";
const RELEASE = `${REPO}/releases/tag/v1.0.0`;
const BLOB = `${REPO}/blob/main`;

const NAV_LINKS = [
  { href: "#pipeline", label: "Pipeline" },
  { href: "#components", label: "Components" },
  { href: "#report", label: "Report" },
  { href: "#verification", label: "Verification" },
  { href: "#limits", label: "Limits" },
  { href: "#install", label: "Install" },
];

type Stage = {
  id: string;
  step: string;
  short: string;
  module: string;
  title: string;
  body: string;
  invariants: string[];
};

const STAGES: Stage[] = [
  {
    id: "cli",
    step: "01",
    short: "CLI & config",
    module: "include/jitterlab/cli.hpp · src/cli.cpp · src/main.cpp",
    title: "Validate once, then derive a finite plan.",
    body:
      "main.cpp sends argv through a strict long-option grammar. benchmark derives N = rate × duration, chooses the raw or buffered topology, and rejects malformed, duplicate, short, or out-of-range options before any socket opens.",
    invariants: [
      "Long options only — --name value, separated by a space",
      "benchmark rejects --session-id; duplicate flags are errors",
      "Usage errors exit 1; --help and --version exit 0",
    ],
  },
  {
    id: "plan",
    step: "02",
    short: "Impairment plan",
    module: "include/jitterlab/impairment.hpp · src/impairment.cpp",
    title: "Deterministic impairment before the kernel.",
    body:
      "A keyed integer RNG turns loss, burst loss, delay, jitter, and reorder percentages into a finite per-packet plan for N offers. It emits relative send offsets and planned counters — no sockets, no wall-clock reads, no shared RNG state.",
    invariants: [
      "Same seed → same config and planned counts",
      "Reorder pairs tracked over eligible pairs",
      "Sender-side simulation — never labelled as wire loss",
    ],
  },
  {
    id: "sender",
    step: "03",
    short: "Sender",
    module: "src/sender.cpp · sender loop in src/runtime.cpp",
    title: "Pace N offers; timestamp before impairment.",
    body:
      "The sender thread keeps offers in a due min-heap, applies the plan immediately before sendto, and records t_tx at packet construction. After offer N it flushes surviving delayed packets up to max_due + 5 s instead of abandoning them.",
    invariants: [
      "Impairment runs before sendto, never after",
      "t_send captured immediately before sendto",
      "ENOBUFS increments send_errors and blocks a clean verdict",
    ],
  },
  {
    id: "wire",
    step: "04",
    short: "Protocol & wire",
    module: "include/jitterlab/protocol.hpp · src/protocol.cpp",
    title: "One 24-byte header, one validation order.",
    body:
      "Every datagram carries magic 0x4A4C, version, flags, payload length, session ID, sequence, and t_tx_ns in big-endian form. The receiver stops at the first failed check: short, magic, version, flags, oversized, payload size, session, clock.",
    invariants: [
      "Zero session is always foreign_session",
      "Modular seq_diff with a fixed 2^24 window",
      "Malformed datagrams are counted, not fatal",
    ],
  },
  {
    id: "udp",
    step: "05",
    short: "UDP loopback",
    module: "include/jitterlab/transport.hpp · src/transport_udp.cpp · src/clock.cpp",
    title: "Real sockets. Loopback only. One monotonic clock.",
    body:
      "UdpSocket binds IPv4 loopback (127.0.0.0/8), sends and receives real datagrams, and drives nonblocking poll loops. benchmark selects an ephemeral receiver port and reads it back with getsockname; CLOCK_MONOTONIC supplies every interval.",
    invariants: [
      "Non-loopback hosts are rejected at the boundary",
      "t_recv < t_tx is a clock violation, excluded from latency and jitter",
      "Same-host timing only — no cross-host clock claims",
    ],
  },
  {
    id: "receiver",
    step: "06",
    short: "Receiver",
    module: "src/receiver.cpp · receiver loop in src/runtime.cpp",
    title: "Latch a session; separate unique from malformed.",
    body:
      "The receiver timestamps immediately after recvfrom, validates and latches the first valid session, then classifies each sequence with a duplicate bit and window tracker. Raw runs forward unique arrivals straight to the collector; buffered runs also try_push into recv_q.",
    invariants: [
      "Stale takes precedence over duplicate",
      "recv_q full → admission_drops, never blocks socket intake",
      "Benchmark expected sequence range is [0, N)",
    ],
  },
  {
    id: "buffer",
    step: "07",
    short: "Jitter buffer",
    module: "include/jitterlab/jitter_buffer.hpp · src/jitter_buffer.cpp",
    title: "Optional playout stage with rational deadlines.",
    body:
      "Enabled only when playout delay > 0. The buffer anchors on the first arrival and schedules each release deadline as anchor + playout + floor(k × 1e9 / rate). It delivers in sequence order, expires missing sequences, rejects late arrivals, and drains through the known end N.",
    invariants: [
      "Deadlines are processed before equal-time arrivals",
      "Capacity is bounded; overflow drops are explicit",
      "expired_missing is a buffer view, never added to wire lost",
    ],
  },
  {
    id: "collector",
    step: "08",
    short: "Collector & metrics",
    module: "src/collector.cpp · include/jitterlab/metrics.hpp · src/metrics.cpp",
    title: "One writer turns events into exact numbers.",
    body:
      "The collector is the sole writer of report accumulators. It consumes wire arrival and delivery events from stats_q, tracks delivery order, computes nearest-rank percentiles, smoothed jitter, throughput, and occupancy, then recomputes accounting identities before finalizing.",
    invariants: [
      "stats_q are bounded; a full queue marks the run incomplete",
      "Exact rational math with 6-decimal half-away rounding",
      "Completed runs must pass every accounting check",
    ],
  },
  {
    id: "report",
    step: "09",
    short: "Report & validate",
    module: "src/report.cpp · src/report_json.cpp",
    title: "Canonical schema v1, parsed back before it is trusted.",
    body:
      "Reports are written as canonical JSON, optional one-row CSV, an ASCII table, and a 30-delta comparison. A strict parser is kept separate from the accounting validator; saved reports can be re-read by the same binary, and a failed accounting check exits 3.",
    invariants: [
      "No environment, session, or timestamps embedded in reports",
      "Compare requires matching scenario settings",
      "Fail closed: exit 3 on incomplete or inconsistent accounting",
    ],
  },
];

type Group = "core" | "pipeline" | "measurement" | "tooling";

type Component = {
  group: Group;
  module: string;
  title: string;
  description: string;
  points: string[];
};

const GROUP_LABELS: Record<Group, string> = {
  core: "CORE",
  pipeline: "PIPELINE",
  measurement: "MEASUREMENT",
  tooling: "TOOLING",
};

const FILTERS: { value: "all" | Group; label: string }[] = [
  { value: "all", label: "All 16" },
  { value: "core", label: "Core" },
  { value: "pipeline", label: "Pipeline" },
  { value: "measurement", label: "Measurement" },
  { value: "tooling", label: "Tooling" },
];

const COMPONENTS: Component[] = [
  {
    group: "core",
    module: "include/jitterlab/protocol.hpp · src/protocol.cpp",
    title: "Protocol",
    description:
      "Owns the 24-byte big-endian wire header (magic 0x4A4C, version, flags, payload size, session, sequence, t_tx_ns), ordered validation, and modular sequence arithmetic.",
    points: ["24-byte header", "8 ordered checks", "2^24 sequence window", "modular seq_diff"],
  },
  {
    group: "core",
    module: "include/jitterlab/impairment.hpp · src/impairment.cpp",
    title: "Impairment planner",
    description:
      "A keyed integer RNG builds the deterministic plan: basis-point loss, burst loss, fixed delay, random jitter, and reorder pair selection. Emits relative offsets and planned counts only.",
    points: ["keyed integer RNG", "same seed → same plan", "no clock reads", "no sockets"],
  },
  {
    group: "core",
    module: "include/jitterlab/jitter_buffer.hpp · src/jitter_buffer.cpp",
    title: "Jitter buffer",
    description:
      "A pure anchor/deadline state machine: first arrival sets the anchor, cumulative rational deadlines set playout, missing sequences expire, and late or duplicate arrivals at a deadline are rejected.",
    points: ["pure state machine", "half-open initial window", "capacity bound", "occupancy intervals"],
  },
  {
    group: "core",
    module: "include/jitterlab/metrics.hpp · src/metrics.cpp",
    title: "Metrics math",
    description:
      "Pure calculations for nearest-rank percentiles, RFC 3550-style smoothed jitter, throughput, delivery ratios, and buffer occupancy — formatted with exact rational half-away rounding to six decimals.",
    points: ["nearest-rank p50/p95/p99", "exact rational math", "6-decimal half-away", "no I/O"],
  },
  {
    group: "core",
    module: "include/jitterlab/clock.hpp · src/clock.cpp",
    title: "Clock seam",
    description:
      "One monotonic time domain for scheduling, deadlines, and latency. SystemClock uses CLOCK_MONOTONIC in production; FakeClock makes bounded waits and deadline behavior deterministic in tests.",
    points: ["CLOCK_MONOTONIC", "fake-clock testable", "same-host only", "no wall-clock intervals"],
  },
  {
    group: "pipeline",
    module: "include/jitterlab/transport.hpp · src/transport_udp.cpp",
    title: "UDP transport",
    description:
      "UdpSocket is the single production implementation of the small Transport seam: bind, sendto, recvfrom, poll. Loopback-only enforcement lives at this boundary; benchmark uses an ephemeral port.",
    points: ["127.0.0.0/8 only", "nonblocking poll loop", "one production impl", "test seam only"],
  },
  {
    group: "pipeline",
    module: "src/sender.cpp · sender loop in src/runtime.cpp",
    title: "Sender",
    description:
      "Paces N offers with a due min-heap, applies impairment before sendto, captures t_send at the actual send point, and flushes surviving delayed packets through a bounded max_due + 5 s deadline.",
    points: ["due min-heap", "impairment pre-sendto", "t_send at send point", "bounded flush"],
  },
  {
    group: "pipeline",
    module: "src/receiver.cpp · receiver loop in src/runtime.cpp",
    title: "Receiver",
    description:
      "Timestamps after recvfrom, validates headers in fixed order, latches the session, tracks duplicate and stale sequences in a 2^24 window, and counts wire telemetry separately from buffer admission.",
    points: ["stale > duplicate", "session latch", "[0, N) benchmark range", "admission_drops on recv_q full"],
  },
  {
    group: "pipeline",
    module: "include/jitterlab/runtime.hpp · src/runtime.cpp · src/benchmark.cpp",
    title: "Runtime & RunControl",
    description:
      "The orchestrator owns sockets, RunControl, lifecycle, and final output. Workers share only an immutable stop flag; waits are bounded at ≤ 5 ms and woken with wake_all; joins run producer-first.",
    points: ["3 / 4 worker threads", "≤ 5 ms bounded waits", "first terminal cause wins", "second signal _exit(128+sig)"],
  },
  {
    group: "pipeline",
    module: "src/collector.cpp",
    title: "Stats collector",
    description:
      "The sole writer of report accumulators. Consumes events and snapshots from the bounded MPSC stats_q (capacity 65536), tracks delivery order, and recomputes completeness and accounting checks.",
    points: ["single writer", "stats_q cap 65536", "30-key compare source", "fail-closed checks"],
  },
  {
    group: "measurement",
    module: "src/report.cpp · src/report_json.cpp · include/jitterlab/report.hpp",
    title: "Report engine",
    description:
      "Canonical schema v1 writer, strict parser/validator split, one-row CSV, ASCII table renderer, and 30-delta comparison. Reports carry no environment, session, or timestamp metadata.",
    points: ["schema v1", "parser ≠ validator", "CSV + 79-col table", "30-delta compare"],
  },
  {
    group: "measurement",
    module: "src/cli.cpp · src/main.cpp · include/jitterlab/cli.hpp",
    title: "CLI surface",
    description:
      "Four commands — benchmark, report, sender, receiver — behind a strict long-option grammar. Help and version are the only special forms; diagnostics go to stderr and exit codes are 0/1/2/3.",
    points: ["4 commands", "long options only", "exit 0 / 1 / 2 / 3", "stdout vs stderr split"],
  },
  {
    group: "measurement",
    module: "benchmarks/",
    title: "Benchmark tooling",
    description:
      "Shell pipeline for evidence: demo.sh (live 3-run demo), run_matrix.sh (21 sequential Release runs over 20 configs), soak.sh (60 s per topology), and publish_results.sh with SHA-256 manifests.",
    points: ["21-run matrix", "60 s opt-in soak", "live demo script", "hash-bound bundle"],
  },
  {
    group: "measurement",
    module: "README.md · docs/",
    title: "Documentation pack",
    description:
      "Binding specs and evidence: PRD, protocol, impairment, metrics & reports, architecture, CLI, testing, decisions, progress log, performance, demo, non-goals, and a plain-English beginner guide.",
    points: ["binding specs", "evidence log", "beginner guide", "explicit non-goals"],
  },
  {
    group: "tooling",
    module: "tests/",
    title: "Test suite",
    description:
      "115 GoogleTest cases across protocol, impairment, jitter buffer, metrics, report, CLI, runtime, and real loopback sockets. Includes InducedReorderObserved, ThreadCountOracle, and opt-in LongRunOptIn.",
    points: ["115 test cases", "loopback socket tests", "red→green classification", "opt-in soak"],
  },
  {
    group: "tooling",
    module: "CMakeLists.txt · CMakePresets.json · cmake/ · .github/",
    title: "Build, CI & packaging",
    description:
      "Debug, ASan/UBSan, and TSan presets with -Werror project targets; CPack builds a Debian .deb and Linux x86_64 tarball; GitHub Actions runs CI on push and attaches packages to version tags.",
    points: ["3 CMake presets", ".deb + .tar.gz", "CPack + shlibdeps", "CI + release workflows"],
  },
];

type ReportView = {
  label: string;
  stats: { label: string; value: string; tone: string }[];
  note: string;
  lines: { text: string; cls?: string }[];
};

const compareRow = (metric: string, baseline: string, candidate: string, delta: string) =>
  `${metric.padEnd(30)}${baseline.padStart(12)}${candidate.padStart(15)}${delta.padStart(14)}`;

const REPORT_VIEWS: Record<"raw" | "buffered" | "compare", ReportView> = {
  raw: {
    label: "Raw · 3 threads",
    stats: [
      { label: "Offered packets", value: "5,000", tone: "" },
      { label: "Planned loss drops", value: "256", tone: "" },
      { label: "Delivered", value: "4,744", tone: "" },
      { label: "Ordered ratio", value: "0.292580", tone: "cost" },
      { label: "Delivery p50", value: "10.30 ms", tone: "" },
      { label: "Delivered out of order", value: "3,356", tone: "cost" },
    ],
    note:
      "No buffer. Packets are delivered at arrival time, so the 20 ms jitter reorders 3,356 of 4,744 arrivals even though only 224 reorder pairs were explicitly planned.",
    lines: [
      { text: "$ jitterlab report --input raw.json", cls: "cmd" },
      { text: "Status: completed          Result: COMPLETE", cls: "hl" },
      { text: "Topology: raw (3 threads) playout_delay_ns=0", cls: "dim" },
      { text: "" },
      { text: "Traffic:  offered=5000 planned_loss_drops=256 sent_ok=4744" },
      { text: "          planned_reorder_pairs=224 / 2372 eligible" },
      { text: "Wire:     unique_arrivals=4744 out_of_order=3356" },
      { text: "Delivery: delivered=4744 lost=0 delivered_out_of_order=3356" },
      { text: "          ordered_delivery_ratio=0.292580" },
      { text: "Latency:  delivery p50=10.296 ms p99=20.033 ms" },
      { text: "Buffer:   enabled=false", cls: "dim" },
    ],
  },
  buffered: {
    label: "Buffered · 40 ms",
    stats: [
      { label: "Offered packets", value: "5,000", tone: "" },
      { label: "Expired / missing", value: "256", tone: "" },
      { label: "Delivered", value: "4,744", tone: "" },
      { label: "Ordered ratio", value: "1.000000", tone: "good" },
      { label: "Delivery p50", value: "44.10 ms", tone: "cost" },
      { label: "Buffer peak / end", value: "40 / 0", tone: "" },
    ],
    note:
      "The same seed and impairment plus a 40 ms playout delay. Ordering is restored completely; delivery latency rises to about the playout budget, and the 256 simulated drops appear as expired_missing in the buffer view.",
    lines: [
      { text: "$ jitterlab report --input buffered.json", cls: "cmd" },
      { text: "Status: completed          Result: COMPLETE", cls: "hl" },
      { text: "Topology: buffered (4 threads) playout_delay_ns=40000000", cls: "dim" },
      { text: "" },
      { text: "Traffic:  offered=5000 planned_loss_drops=256 sent_ok=4744" },
      { text: "Wire:     unique_arrivals=4744 out_of_order=3356" },
      { text: "Delivery: delivered=4744 expired_missing=256", cls: "good" },
      { text: "          delivered_out_of_order=0 ordered_delivery_ratio=1.000000", cls: "good" },
      { text: "Latency:  delivery p50=44.096 ms p99=44.165 ms" },
      { text: "Buffer:   peak=40 mean=31.729759 end=0 overflow=0" },
      { text: "          late_dropped=0 admission_drops=0", cls: "dim" },
    ],
  },
  compare: {
    label: "Compare",
    stats: [
      { label: "Δ delivered out of order", value: "−3,356", tone: "good" },
      { label: "Δ ordered ratio", value: "+0.707420", tone: "good" },
      { label: "Δ delivery p50", value: "+33.80 ms", tone: "cost" },
      { label: "Δ expired / missing", value: "+256", tone: "cost" },
    ],
    note:
      "delta = candidate (buffered) − baseline (raw). Buffering trades ordering for added latency; it does not eliminate configured loss and is not a universal improvement. Timing differences in wire metrics are run-to-run noise.",
    lines: [
      { text: "$ jitterlab report --input buffered.json --compare raw.json", cls: "cmd" },
      { text: "JitterLab comparison (delta = candidate - baseline)", cls: "dim" },
      { text: "" },
      { text: compareRow("Metric", "Baseline", "Candidate", "Delta") },
      { text: compareRow("delivered_out_of_order", "3356", "0", "-3356"), cls: "delta-neg" },
      { text: compareRow("expired_missing", "0", "256", "256"), cls: "delta-pos" },
      { text: compareRow("ordered_delivery_ratio", "0.292580", "1.000000", "0.707420"), cls: "delta-neg" },
      { text: compareRow("delivery_p50 (ms)", "10.296", "44.096", "+33.800"), cls: "delta-pos" },
      { text: compareRow("delivery_p99 (ms)", "20.033", "44.165", "+24.132"), cls: "delta-pos" },
      { text: compareRow("occupancy_peak_packets", "null", "40", "null") },
      { text: compareRow("occupancy_mean_packets", "null", "31.729759", "null") },
      { text: compareRow("buffer_overflow_dropped", "0", "0", "0") },
    ],
  },
};

type ReportViewKey = keyof typeof REPORT_VIEWS;

const VERIFY_ITEMS = [
  {
    status: "DEBUG · ASAN · TSAN",
    value: "115",
    title: "GoogleTest cases",
    body: "114 pass and 1 opt-in 60 s soak is skipped in each preset. Loopback tests exercise real sockets, including induced reorder and an OS thread-count oracle.",
    code: "ctest --preset debug",
  },
  {
    status: "CLEAN GATES",
    value: "0",
    title: "Sanitizer reports",
    body: "ASan/LSan, UBSan, and TSan runs complete with -fno-sanitize-recover=all and zero reports. Project targets build under -Werror with zero warnings.",
    code: "cmake --preset asan-ubsan",
  },
  {
    status: "RELEASE MATRIX",
    value: "21 / 21",
    title: "Validated runs",
    body: "20 distinct configurations across loss, jitter, reorder, burst loss, rate, payload, playout delay, and capacity. Every JSON is re-parsed and re-validated.",
    code: "JITTERLAB_REBUILD=1 benchmarks/run_matrix.sh",
  },
  {
    status: "OPT-IN SOAK",
    value: "60 s × 2",
    title: "Long-run drain",
    body: "Loopback.LongRunOptIn runs 60 s raw plus 60 s buffered in 121.059 s, finishing with clean finalize, drain, bounded memory, and accounting checks.",
    code: "benchmarks/soak.sh",
  },
  {
    status: "LIVE DEMO",
    value: "3 × 15 s",
    title: "Scripted runs",
    body: "Raw baseline, 40 ms buffered candidate, and raw repeat all exit 0. The script validates saved JSON, renders the 30-delta compare, and checks plan reproducibility.",
    code: "benchmarks/demo.sh",
  },
  {
    status: "SHA-256 MANIFEST",
    value: "21",
    title: "Hash-bound reports",
    body: "The verified v1 bundle stores 21 reports plus CSVs and binds file and report hashes in manifest.json. Evidence provenance lives outside the canonical report.",
    code: "benchmarks/publish_results.sh",
  },
];

const LIMITS = [
  { name: "Production RTP stack", note: "NOT CLAIMED · custom 0x4A4C header" },
  { name: "Guaranteed real-time delivery", note: "NOT CLAIMED · loopback measured, not promised" },
  { name: "Packet recovery / retransmission", note: "NOT CLAIMED · no ARQ or FEC" },
  { name: "Congestion control", note: "NOT CLAIMED · fixed pacing rate" },
  { name: "Hardware acceleration", note: "NOT CLAIMED · plain C++17 / POSIX" },
  { name: "Cross-host or public internet", note: "OUT OF SCOPE · 127.0.0.0/8 only" },
  { name: "RTP / RTCP interoperability", note: "OUT OF SCOPE · JitterLab wire format" },
  { name: "GUI or live dashboard", note: "OUT OF SCOPE · single CLI binary" },
];

type InstallKey = "deb" | "tarball" | "source";

const INSTALL_TABS: {
  key: InstallKey;
  label: string;
  filename: string;
  code: string;
  title: string;
  body: string;
  points: string[];
}[] = [
  {
    key: "deb",
    label: "Debian / Ubuntu",
    filename: "install-deb.sh",
    title: "Install the .deb package",
    body:
      "Best for Debian, Ubuntu, and derivatives on amd64. Installs /usr/bin/jitterlab plus the README and MIT license under /usr/share/doc/jitterlab/.",
    code: `curl -fL --connect-timeout 15 --retry 3 -O \\
  https://github.com/aman-ali07/JitterLab/releases/download/v1.0.0/jitterlab_1.0.0_amd64.deb
sudo apt install ./jitterlab_1.0.0_amd64.deb
jitterlab --version`,
    points: [
      "Depends on libc6, libgcc-s1, and libstdc++6",
      "Password input is hidden while sudo waits",
      "Remove with: sudo apt remove jitterlab",
    ],
  },
  {
    key: "tarball",
    label: "Prebuilt tarball",
    filename: "install-tarball.sh",
    title: "Unpack the Linux x86_64 tarball",
    body:
      "No package manager required. The archive contains the Release binary under jitterlab-1.0.0-Linux-x86_64/bin/ and can be installed to /usr/local/bin.",
    code: `curl -fL --connect-timeout 15 --retry 3 -O \\
  https://github.com/aman-ali07/JitterLab/releases/download/v1.0.0/jitterlab-1.0.0-Linux-x86_64.tar.gz
tar -xzf jitterlab-1.0.0-Linux-x86_64.tar.gz
sudo install -m 0755 jitterlab-1.0.0-Linux-x86_64/bin/jitterlab /usr/local/bin/jitterlab
jitterlab --version`,
    points: [
      "Linux x86_64 Release build",
      "No root needed if installed to a user PATH directory",
      "Evidence bundle is separate — it is not an installer",
    ],
  },
  {
    key: "source",
    label: "Build from source",
    filename: "build-from-source.sh",
    title: "Configure, build, and test",
    body:
      "Requires Linux, CMake ≥ 3.20, Ninja, a C++17 compiler, and Python 3 for benchmark scripts. GoogleTest is resolved via find_package or pinned FetchContent v1.14.0.",
    code: `git clone https://github.com/aman-ali07/JitterLab.git
cd JitterLab
cmake --preset debug
cmake --build --preset debug
ctest --preset debug`,
    points: [
      "Presets build out of tree under /tmp/opencode",
      "Sanitizer presets: asan-ubsan and tsan",
      "Run a first benchmark from /tmp/opencode/jitterlab-build/jitterlab",
    ],
  },
];

function CheckIcon() {
  return (
    <svg viewBox="0 0 16 16" fill="none" aria-hidden="true">
      <path d="M3 8.5 6.2 11.5 13 4.5" stroke="currentColor" strokeWidth="1.7" strokeLinecap="round" strokeLinejoin="round" />
    </svg>
  );
}

function BrandMark() {
  return (
    <span className="brand-mark" aria-hidden="true">
      <svg viewBox="0 0 16 16" fill="none">
        <path d="M1 9h2.2l1.3-4 1.7 7 1.7-9 1.6 8 1.4-5 1.3 3H15" stroke="currentColor" strokeWidth="1.4" strokeLinecap="round" strokeLinejoin="round" />
      </svg>
    </span>
  );
}

function GitHubIcon() {
  return (
    <svg viewBox="0 0 16 16" fill="currentColor" aria-hidden="true">
      <path d="M8 .2a8 8 0 0 0-2.53 15.59c.4.07.55-.17.55-.38v-1.34c-2.23.48-2.7-1.07-2.7-1.07-.36-.93-.89-1.18-.89-1.18-.73-.5.06-.49.06-.49.8.06 1.23.83 1.23.83.72 1.22 1.88.87 2.34.66.07-.52.28-.87.51-1.07-1.78-.2-3.64-.89-3.64-3.95 0-.87.31-1.59.82-2.15-.08-.2-.36-1.02.08-2.12 0 0 .67-.21 2.2.82a7.57 7.57 0 0 1 4 0c1.53-1.03 2.2-.82 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.28.82 2.15 0 3.07-1.87 3.75-3.65 3.95.29.25.54.73.54 1.48v2.2c0 .21.15.46.55.38A8 8 0 0 0 8 .2Z" />
    </svg>
  );
}

export default function Page() {
  const [menuOpen, setMenuOpen] = useState(false);
  const [activeStage, setActiveStage] = useState(STAGES[0].id);
  const [filter, setFilter] = useState<"all" | Group>("all");
  const [reportView, setReportView] = useState<ReportViewKey>("compare");
  const [installTab, setInstallTab] = useState<InstallKey>("deb");
  const [copied, setCopied] = useState<"idle" | "ok" | "failed">("idle");

  const stage = STAGES.find((item) => item.id === activeStage) ?? STAGES[0];
  const report = REPORT_VIEWS[reportView];
  const visibleComponents =
    filter === "all" ? COMPONENTS : COMPONENTS.filter((item) => item.group === filter);
  const install = INSTALL_TABS.find((item) => item.key === installTab) ?? INSTALL_TABS[0];

  useEffect(() => {
    setCopied("idle");
  }, [installTab]);

  const copyInstall = async () => {
    try {
      await navigator.clipboard.writeText(install.code);
      setCopied("ok");
      window.setTimeout(() => setCopied("idle"), 1800);
    } catch {
      setCopied("failed");
    }
  };

  return (
    <>
      <header className="nav">
        <div className="wrap nav-inner">
          <a className="brand" href="#top" aria-label="JitterLab home">
            <BrandMark />
            JitterLab
          </a>
          <nav className="nav-links" aria-label="Primary">
            {NAV_LINKS.map((link) => (
              <a key={link.href} href={link.href}>
                {link.label}
              </a>
            ))}
          </nav>
          <div className="nav-right">
            <a className="nav-gh" href={REPO} target="_blank" rel="noreferrer">
              <GitHubIcon />
              <span>Source</span>
            </a>
            <button
              className="menu-btn"
              type="button"
              aria-expanded={menuOpen}
              aria-controls="mobile-links"
              onClick={() => setMenuOpen((open) => !open)}
            >
              {menuOpen ? "Close" : "Menu"}
            </button>
          </div>
        </div>
        {menuOpen && (
          <nav id="mobile-links" className="mobile-links" aria-label="Mobile">
            {NAV_LINKS.map((link) => (
              <a key={link.href} href={link.href} onClick={() => setMenuOpen(false)}>
                {link.label}
              </a>
            ))}
          </nav>
        )}
      </header>

      <main id="top">
        <section className="hero" aria-labelledby="hero-title">
          <div className="hero-shader" aria-hidden="true">
            <ShaderBackground />
          </div>
          <div className="hero-overlay" aria-hidden="true" />
          <div className="wrap hero-inner">
            <p className="hero-kicker">
              <span className="dot" />
              v1.0.0 · C++17 · Linux loopback UDP
            </p>
            <h1 id="hero-title">
              Every packet
              <span>accounted for.</span>
            </h1>
            <p className="hero-sub">
              JitterLab reproduces loss, jitter, and reordering with a seeded planner,
              measures what actually arrives over real loopback sockets, and proves every
              report with self-checking accounting.
            </p>
            <div className="hero-actions">
              <a className="btn btn-primary" href="#report">
                Read a real report
              </a>
              <a className="btn btn-ghost" href="#install">
                Install the .deb
              </a>
              <a className="btn btn-ghost" href={`${BLOB}/docs/BEGINNER_GUIDE.md`} target="_blank" rel="noreferrer">
                Beginner&apos;s guide
              </a>
            </div>
            <p className="hero-sub-note">
              Configured values · seeded decisions · receiver observations — kept in separate fields.
            </p>
          </div>
          <div className="wrap">
            <div className="hero-stats" aria-label="Project facts">
              <div className="hero-stat">
                <strong>115</strong>
                <span>GoogleTest cases across 10 suites</span>
              </div>
              <div className="hero-stat">
                <strong>21 / 21</strong>
                <span>Release matrix runs validated</span>
              </div>
              <div className="hero-stat">
                <strong>3 / 4</strong>
                <span>Worker threads · raw / buffered</span>
              </div>
              <div className="hero-stat">
                <strong>24 B</strong>
                <span>Big-endian 0x4A4C wire header</span>
              </div>
            </div>
          </div>
        </section>

        <section id="why" aria-labelledby="why-title">
          <div className="wrap">
            <div className="section-head">
              <div>
                <p className="section-label">01 — WHAT IT IS</p>
                <h2 id="why-title">A networking lab that refuses to guess.</h2>
              </div>
              <p>
                Most packet tools blur what you configured, what the simulator decided, and what
                the receiver actually observed. JitterLab keeps those three worlds apart — and
                fails the run if the accounting doesn&apos;t close.
              </p>
            </div>
            <p className="intro-statement">
              Send real UDP datagrams over <em>127.0.0.0/8</em>, inject deterministic impairment{" "}
              <em>before sendto</em>, then measure what the receiver actually saw — and prove it.
            </p>
            <div className="pillars">
              <article className="pillar">
                <span className="pillar-tag">01 · REAL WIRE</span>
                <h3>Kernel sockets, not a simulation wrapper</h3>
                <p>
                  Sender and receiver exchange genuine datagrams through POSIX sendto/recvfrom on
                  IPv4 loopback. Every packet carries a versioned 24-byte header and is validated
                  again at the receiver.
                </p>
              </article>
              <article className="pillar">
                <span className="pillar-tag">02 · HONEST ACCOUNTING</span>
                <h3>Simulated never masquerades as measured</h3>
                <p>
                  Planned sender drops, malformed wire traffic, buffer drops, and missing packets
                  live in separate counters. Incomplete or inconsistent runs fail closed with exit 3
                  instead of printing a clean-looking report.
                </p>
              </article>
              <article className="pillar">
                <span className="pillar-tag">03 · EVIDENCE OVER CLAIMS</span>
                <h3>Every number traces to an execution</h3>
                <p>
                  115 tests, three sanitizer gates, a 21-run Release matrix, a scripted live demo,
                  and a 60 s opt-in soak. Published reports are SHA-256 bound and recorded in the
                  progress log.
                </p>
              </article>
            </div>
          </div>
        </section>

        <section id="pipeline" aria-labelledby="pipeline-title">
          <div className="wrap">
            <div className="section-head">
              <div>
                <p className="section-label">02 — END-TO-END PIPELINE</p>
                <h2 id="pipeline-title">One packet, nine stages.</h2>
              </div>
              <p>
                Follow an offer from argument parsing to a validated report. Click any stage to see
                the module that owns it and the invariants that keep the accounting honest.
              </p>
            </div>
            <div className="pipeline-shell">
              <div className="pipeline-flow" role="tablist" aria-label="Pipeline stages">
                {STAGES.map((item) => (
                  <button
                    key={item.id}
                    type="button"
                    role="tab"
                    aria-selected={activeStage === item.id}
                    className={`pipe-step${activeStage === item.id ? " active" : ""}`}
                    onClick={() => setActiveStage(item.id)}
                  >
                    <small>{item.step}</small>
                    <strong>{item.short}</strong>
                  </button>
                ))}
              </div>
              <div className="pipeline-detail" role="tabpanel">
                <div className="pipe-detail-main">
                  <span className="pipe-module">{stage.module}</span>
                  <h3>{stage.title}</h3>
                  <p>{stage.body}</p>
                </div>
                <div className="pipe-invariants">
                  <h4>Invariants at this stage</h4>
                  <ul>
                    {stage.invariants.map((invariant) => (
                      <li key={invariant}>{invariant}</li>
                    ))}
                  </ul>
                </div>
              </div>
            </div>
            <div className="topology">
              <article className="topology-card">
                <h4>
                  Raw topology <span>3 worker threads</span>
                </h4>
                <p>
                  --playout-delay 0. Receiver emits each unique arrival directly to stats_q, so
                  delivery latency equals arrival latency. Reordered arrivals are measured, not
                  repaired. No jitter thread exists.
                </p>
              </article>
              <article className="topology-card">
                <h4>
                  Buffered topology <span>4 worker threads</span>
                </h4>
                <p>
                  --playout-delay &gt; 0. Receiver sends wire telemetry to stats_q and also pushes
                  packets into recv_q (capacity 4096) for the jitter stage. Delivery follows
                  sequence playout deadlines and accounts for missing sequences as expired_missing.
                </p>
              </article>
            </div>
          </div>
        </section>

        <section id="components" aria-labelledby="components-title">
          <div className="wrap">
            <div className="section-head">
              <div>
                <p className="section-label">03 — COMPONENT ATLAS</p>
                <h2 id="components-title">Every module, its job, and where it lives.</h2>
              </div>
              <p>
                The codebase is grouped by responsibility, not one file per formula. Filter by
                layer to see what each component owns — and what it is forbidden to do.
              </p>
            </div>
            <div className="filter-row" role="group" aria-label="Filter components">
              {FILTERS.map((item) => (
                <button
                  key={item.value}
                  type="button"
                  className={`filter-btn${filter === item.value ? " active" : ""}`}
                  aria-pressed={filter === item.value}
                  onClick={() => setFilter(item.value)}
                >
                  {item.label}
                </button>
              ))}
            </div>
            <div className="component-grid">
              {visibleComponents.map((item) => (
                <article className="component-card" key={item.title}>
                  <div className="component-top">
                    <span className="component-module">{item.module}</span>
                    <span className="component-group">{GROUP_LABELS[item.group]}</span>
                  </div>
                  <h3>{item.title}</h3>
                  <p>{item.description}</p>
                  <ul className="component-points">
                    {item.points.map((point) => (
                      <li key={point}>{point}</li>
                    ))}
                  </ul>
                </article>
              ))}
            </div>
          </div>
        </section>

        <section id="report" aria-labelledby="report-title">
          <div className="wrap">
            <div className="section-head">
              <div>
                <p className="section-label">04 — READING THE REPORT</p>
                <h2 id="report-title">Configured, planned, observed — never mixed.</h2>
              </div>
              <p>
                Real numbers from the verified v1 evidence bundle: seed 20261229, 1000 pps × 5 s,
                256 B payload, 5% loss, 20 ms jitter, 10% reorder. Toggle the topology or compare
                both to see the latency-versus-ordering trade-off.
              </p>
            </div>
            <div className="report-grid">
              <div className="report-controls">
                <div className="segmented" role="group" aria-label="Report view">
                  {(Object.keys(REPORT_VIEWS) as ReportViewKey[]).map((key) => (
                    <button
                      key={key}
                      type="button"
                      className={reportView === key ? "active" : ""}
                      aria-pressed={reportView === key}
                      onClick={() => setReportView(key)}
                    >
                      {REPORT_VIEWS[key].label}
                    </button>
                  ))}
                </div>
                <div className="report-stats">
                  {report.stats.map((stat) => (
                    <div className="report-stat" key={stat.label}>
                      <span>{stat.label}</span>
                      <strong className={stat.tone}>{stat.value}</strong>
                    </div>
                  ))}
                </div>
                <p className="report-note">{report.note}</p>
              </div>
              <div>
                <div className="terminal">
                  <div className="terminal-head">
                    <span>terminal · verified v1 evidence</span>
                    <span className="tag">{report.label}</span>
                  </div>
                  <div className="terminal-body">
                    <pre aria-label={`${report.label} report excerpt`}>
                      {report.lines.map((line, index) => (
                        <span key={`${line.text}-${index}`} className={line.cls ?? ""}>
                          {line.text}
                          {"\n"}
                        </span>
                      ))}
                    </pre>
                  </div>
                </div>
                <div className="report-foot">
                  <span>1,000,000 ns = 1 ms</span>
                  <span>delta = candidate − baseline</span>
                  <span>timing varies run to run; plan counts are deterministic</span>
                </div>
              </div>
            </div>
          </div>
        </section>

        <section id="verification" aria-labelledby="verification-title">
          <div className="wrap">
            <div className="section-head">
              <div>
                <p className="section-label">05 — VERIFICATION</p>
                <h2 id="verification-title">Claims checked by execution.</h2>
              </div>
              <p>
                Nothing on this page is hand-entered. Every gate below ran in this workspace and
                is logged in docs/PROGRESS.md; the raw reports live in benchmarks/results/v1/.
              </p>
            </div>
            <div className="verify-grid">
              {VERIFY_ITEMS.map((item) => (
                <article className="verify-item" key={item.title}>
                  <span className="status">{item.status}</span>
                  <strong>{item.value}</strong>
                  <h3>{item.title}</h3>
                  <p>{item.body}</p>
                  <code>{item.code}</code>
                </article>
              ))}
            </div>
            <div className="verify-foot">
              <span>
                Read the evidence:{" "}
                <a href={`${BLOB}/docs/PROGRESS.md`} target="_blank" rel="noreferrer">
                  PROGRESS.md
                </a>{" "}
                ·{" "}
                <a href={`${BLOB}/docs/PERFORMANCE.md`} target="_blank" rel="noreferrer">
                  PERFORMANCE.md
                </a>{" "}
                ·{" "}
                <a href={`${BLOB}/benchmarks/results/v1/manifest.json`} target="_blank" rel="noreferrer">
                  manifest.json
                </a>
              </span>
              <span>red→green and never-seen-red test cases are classified explicitly.</span>
            </div>
          </div>
        </section>

        <section id="limits" aria-labelledby="limits-title">
          <div className="wrap">
            <div className="section-head">
              <div>
                <p className="section-label">06 — SCOPE BOUNDARIES</p>
                <h2 id="limits-title">What it is — and what it is not.</h2>
              </div>
              <p>
                JitterLab is a loopback measurement engine, not a production transport. These are
                documented non-goals enforced by the implementation — not a backlog.
              </p>
            </div>
            <div className="limits">
              <div>
                <p className="intro-statement" style={{ fontSize: "clamp(1.35rem, 2.3vw, 2rem)", marginBottom: 24 }}>
                  It measures the effect of impairment and the <em>latency cost of ordering</em>.
                </p>
                <p className="muted" style={{ margin: "0 0 16px", lineHeight: 1.7 }}>
                  Every report labels its network path as ipv4_loopback and its clock as
                  clock_monotonic_same_host. Timing is single-host observation, never a performance
                  guarantee.
                </p>
                <a
                  href={`${BLOB}/docs/NON_GOALS.md`}
                  target="_blank"
                  rel="noreferrer"
                  style={{ color: "var(--lime)", borderBottom: "1px solid rgba(217, 255, 154, 0.35)", fontSize: 14 }}
                >
                  Read NON_GOALS.md →
                </a>
              </div>
              <ul className="limits-list">
                {LIMITS.map((item) => (
                  <li key={item.name}>
                    <strong>{item.name}</strong>
                    <span>{item.note}</span>
                  </li>
                ))}
              </ul>
            </div>
          </div>
        </section>

        <section id="install" aria-labelledby="install-title">
          <div className="wrap">
            <div className="section-head">
              <div>
                <p className="section-label">07 — RUN IT</p>
                <h2 id="install-title">From zero to first report.</h2>
              </div>
              <p>
                One static Linux binary, one CLI, four commands. Install the .deb on Debian or
                Ubuntu, unpack the tarball anywhere, or build from source with CMake presets.
              </p>
            </div>
            <div className="install-grid">
              <div>
                <div className="tabs" role="tablist" aria-label="Install method">
                  {INSTALL_TABS.map((tab) => (
                    <button
                      key={tab.key}
                      type="button"
                      role="tab"
                      aria-selected={installTab === tab.key}
                      className={`tab${installTab === tab.key ? " active" : ""}`}
                      onClick={() => setInstallTab(tab.key)}
                    >
                      {tab.label}
                    </button>
                  ))}
                </div>
                <div className="codeblock">
                  <div className="codeblock-head">
                    <span>{install.filename}</span>
                    <button className="copy-btn" type="button" onClick={copyInstall}>
                      {copied === "ok" ? "Copied" : copied === "failed" ? "Copy failed" : "Copy"}
                    </button>
                  </div>
                  <pre aria-label={`${install.label} commands`}>
                    <code>{install.code}</code>
                  </pre>
                </div>
              </div>
              <div className="install-side">
                <h3>{install.title}</h3>
                <p>{install.body}</p>
                <ul>
                  {install.points.map((point) => (
                    <li key={point}>{point}</li>
                  ))}
                </ul>
                <div className="install-links">
                  <a className="btn btn-primary" href={RELEASE} target="_blank" rel="noreferrer">
                    Release assets
                  </a>
                  <a className="btn btn-ghost" href={`${BLOB}/README.md`} target="_blank" rel="noreferrer">
                    README
                  </a>
                  <a className="btn btn-ghost" href={`${BLOB}/docs/BEGINNER_GUIDE.md`} target="_blank" rel="noreferrer">
                    Beginner&apos;s guide
                  </a>
                </div>
              </div>
            </div>
          </div>
        </section>
      </main>

      <footer className="footer">
        <div className="wrap">
          <div className="footer-top">
            <div className="footer-brand">
              <a className="brand" href="#top">
                <BrandMark />
                JitterLab
              </a>
              <p>
                A C++17 / Linux UDP diagnostics engine that reproduces network impairment, measures
                it honestly, and proves correctness with tests and reproducible runs.
              </p>
            </div>
            <div className="footer-links">
              <a href={REPO} target="_blank" rel="noreferrer">
                GitHub
              </a>
              <a href={RELEASE} target="_blank" rel="noreferrer">
                Release v1.0.0
              </a>
              <a href={`${BLOB}/README.md`} target="_blank" rel="noreferrer">
                README
              </a>
              <a href={`${BLOB}/docs/BEGINNER_GUIDE.md`} target="_blank" rel="noreferrer">
                Beginner&apos;s guide
              </a>
              <a href={`${REPO}/issues`} target="_blank" rel="noreferrer">
                Issues
              </a>
              <a href={`${BLOB}/LICENSE`} target="_blank" rel="noreferrer">
                MIT License
              </a>
            </div>
          </div>
          <div className="footer-bottom">
            <span>© 2026 Aman Ali · MIT licensed · every number from a real run</span>
            <span>v1.0.0 · evidence recorded 2026-12-30</span>
          </div>
        </div>
      </footer>
    </>
  );
}
