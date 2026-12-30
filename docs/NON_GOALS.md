# PRD §10 Non-Goal Evidence

The PRD §10 non-goals are scope limits, not unimplemented features. Each non-goal is enforced
by the implementation and/or the documented boundaries below.

| PRD §10 non-goal | Evidence that it is not claimed or implemented | Where |
|---|---|---|
| Production-grade RTP implementation | JitterLab uses its own 24-byte `0x4A4C` wire header, not RTP; the method block labels `jitter_estimator: rfc3550_smoothed_transit_v1` as a fixed-point style estimator, and no RTP session/RTCP stack exists. `README.md` and `PROTOCOL.md` state it is not an RTP stack; protocol tests cover only the JitterLab header. | `README.md` "Limits & non-goals", `docs/PROTOCOL.md`, `docs/METRICS_AND_REPORTS.md` |
| Guaranteed real-time delivery | Benchmark/report method exposes `network_path: ipv4_loopback` and `clock: clock_monotonic_same_host`; reports report `expired_missing`, `late_dropped`, `lost`, and `status` (`completed`/`incomplete`/`aborted`) instead of any real-time guarantee. Derived deadlines are bounded cleanup windows, not scheduling guarantees; loopback timing is measured, not promised. | `docs/METRICS_AND_REPORTS.md`, `docs/ARCHITECTURE.md`, `src/runtime.cpp`, `docs/PERFORMANCE.md` |
| Guaranteed packet recovery | The sender never retries a dropped/delayed packet; planned loss and burst decisions are one-way. The receiver counts missing packets as `lost` (wire) or `expired_missing` (buffer view) and has no retransmission/ARQ/FEC path. Protocol tests cover duplicate/late/stale classification, not recovery. | `docs/IMPAIRMENT.md`, `docs/PROTOCOL.md`, `src/sender.cpp`, `src/receiver.cpp` |
| Production-grade congestion control | There is no congestion controller, rate adaptation, or ACK feedback loop. The sender pacing rate is fixed from `--rate`; impairment is configured at the sender before `sendto`; throughput is a passive measurement. | `docs/IMPAIRMENT.md`, `docs/ARCHITECTURE.md`, `docs/CLI.md` |
| Hardware acceleration | The implementation is plain C++17/POSIX socket code with no SIMD, GPU, NIC offload, DPDK, or kernel-bypass path; build flags and presets are ordinary GCC/Ninja configurations. | `CMakeLists.txt`, `CMakePresets.json`, `cmake/Sanitizers.cmake` |

These limits are also stated in the README's "Limits & non-goals" section and in
[`docs/PERFORMANCE.md`](PERFORMANCE.md). They can be future extensions, but v1 makes no claim
that they exist.
