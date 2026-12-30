# JitterLab Packet Format and Sequence Rules (v1)

Binding wire specification for v1. It implements PRD §6 (explicit network byte order, no compiler struct layout) and supports FR-01/FR-02. See ADR-003, ADR-017.

## 1. Datagram layout

One UDP datagram = one JitterLab packet. No fragmentation, reassembly, control messages, retransmission, or extension headers in v1.

Header size is **exactly 24 bytes**; total datagram length is `24 + N`, where `N` is application payload bytes.

| Offset | Size | Field | Encoding and v1 rule |
|---:|---:|---|---|
| 0 | 2 | `magic` | Big-endian `0x4A4C`; wire bytes `4A 4C` ("JL") |
| 2 | 1 | `version` | `0x01` |
| 3 | 1 | `flags` | MUST be `0x00`; any nonzero value is invalid in v1 |
| 4 | 8 | `session_id` | Unsigned 64-bit big-endian, nonzero. Random per sender run; receiver latches/filters one session. Zero session is never valid and is treated as `foreign_session`. |
| 12 | 4 | `sequence` | Unsigned 32-bit big-endian. Starts at 0 for each session, increments by 1 modulo 2³² per offered packet. |
| 16 | 8 | `tx_time_ns` | Unsigned 64-bit big-endian. Sender `CLOCK_MONOTONIC` nanoseconds captured when the packet is constructed, **before** impairment delay/queueing. |
| 24 | N | `payload` | Opaque bytes. `0 <= N <= 1428`. No length field in the header; UDP datagram length supplies it. |

### Encoding rules

- Serialize and deserialize field-by-field at the offsets above using explicit big-endian helpers (`write_u16_be`, `read_u64_be`, etc.).
- Never `memcpy` a C++ struct to/from the wire, never use `#pragma pack`, and never rely on host endianness or unaligned access.
- Header size constant: `kHeaderSize = 24`.
- Payload size limit: `kMaxPayload = 1428` (largest payload avoiding IPv4/IPv6 fragmentation with a 1500-byte MTU without extension headers). Total max datagram: `kMaxDatagram = 24 + 1428 = 1452`.
- `--payload` is application payload bytes `N`, **excluding** the 24-byte header. Reports distinguish payload bytes from UDP payload bytes (`N + 24`).

### Golden vector (for tests)

Header: magic `4A4C`, version `01`, flags `00`, session `0102030405060708`, sequence `0000002A` (42), tx_time_ns `00000000000003E8` (1000), payload `"hi"` (`68 69`):

```text
4a 4c 01 00 01 02 03 04 05 06 07 08 00 00 00 2a 00 00 00 00 00 00 03 e8 68 69
```

A decoder must produce exactly those fields; an encoder must produce exactly those bytes.

## 2. Session rules

- Each sender run uses a nonzero 64-bit `session_id` drawn from the OS CSPRNG (`getrandom`), retrying on `EINTR`, redrawing if zero, and failing startup with exit code 2 rather than falling back to a weak PRNG; the user may explicitly provide `--session-id` (nonzero) instead. Session metadata is not authentication.
- Receiver behavior:
  - With `--session-id <id>` (nonzero), accept only that ID; packets from any other session increment `foreign_session` and are dropped.
  - Without a filter, latch the first structurally valid packet's **nonzero** session; packets from other sessions increment `foreign_session`. Zero-session packets are always `foreign_session`, are never latched, and never disturb the latch. Do not silently switch sessions on idle timeout (stale packets from a previous run must not contaminate statistics). A new receiver process starts a new latch.
- One receiver serves one session. Canonical benchmark JSON/CSV reports do **not** include the random session ID, so same-seed report configuration stays deterministic (ADR-014, ADR-015); it is printed only in human sender/standalone diagnostics. `--session-id` is available only on `sender` and `receiver`; passing `--session-id 0` is a usage error, and `benchmark` does not accept `--session-id`.

## 3. Sequence arithmetic

- Sequence numbers are `uint32_t`, assigned when a packet is **offered** (constructed), before impairment decisions: `sequence = offered ordinal mod 2³²`. Packets dropped or delayed by impairment still consume a sequence number. Each offered packet consumes its sequence exactly once; sequences wrap modulo `2³²` only after `2³²` offered packets. The benchmark cap of 10,000,000 offered packets cannot wrap. A new session starts at sequence 0 with a new `session_id`.
- Ordering comparisons use modular half-range arithmetic, not raw `<`/`>`:
  - `seq_diff(a, b)` converts `uint32_t d = a - b` portably without signed-overflow or implementation-defined casts: `d <= 0x7FFFFFFF ? int32_t(d) : -int32_t(0x100000000ULL - d)`. `diff > 0` means `a` is ahead of `b`; `diff < 0` means behind; `diff == 0` means equal; exact half-range `d == 0x80000000` is unordered (treated as stale in tracking).
  - `before(a, b)` (a is behind b) = `a != b && seq_diff(b, a) > 0`, valid only inside a half-range window.
  - Sequences wrap naturally: `0xFFFFFFFF + 1 == 0`.
- All tracking and buffer logic must work for a stream crossing `0xFFFFFFFF → 0`; unwrapped and wrapped traces with the same relative offsets must produce identical metrics.
- Bounded tracking window: the receiver's duplicate/reorder tracker uses a fixed window `W = 2²⁴` sequences (not `2²⁰`, not sized from `N`). A benchmark receiver additionally knows the expected offered range `[0, N)`; sequences outside `[0, N)` are treated as stale. A sequence outside the active window (half-range-unordered, aged out, or out of expected range) is counted as `stale_outside_window`, never guessed into `lost` or `duplicates`. A complete benchmark run requires `stale_outside_window == 0`.

### Classification at first arrival (receiver, before buffer)

Decision order, given the highest sequence seen so far `h`:

1. **Stale check (takes precedence over duplicate):** if the sequence is outside the fixed tracking window (including exact half-range `0x80000000`, unordered) or outside the benchmark expected range `[0, N)`, or is a formerly tracked sequence that has aged out → **stale_outside_window**, never duplicate/lost.
2. **Already seen** in the active window → **duplicate** (count; do not admit to buffer).
3. **Ahead of `h`** (within half-range) → unique in-order arrival, becomes the new highest (it may fill a previously observed gap; do not declare gaps lost yet).
4. **Behind `h`, inside the window, unseen** → **out_of_order** (count) and still a unique arrival. A gap-filling arrival behind the highest sequence is `out_of_order` even though it fills a gap.
5. Otherwise in-order unique arrival.
- Missing sequences are only confirmed lost/expired at playout/grace deadlines or at finalized stream end. `lost` is computed from sender accounting and final unique arrivals, not by prematurely declaring gaps lost.

## 4. Timestamps and clock domain

- Sender `tx_time_ns` = actual monotonic clock when the packet is constructed for its offer slot, **before** impairment delay, jitter hold, or queueing. Therefore end-to-end latency includes simulated delay and real scheduling/transport time.
- Receiver captures the monotonic clock immediately when the receive call returns, before validation, logging, buffering, or any other work, and stores that value as `rx_time_ns`. v1 does not use kernel receive timestamps (`SO_TIMESTAMPNS` is deferred).
- `rx_ns - tx_ns` is valid only when both endpoints share a clock domain — same host using `CLOCK_MONOTONIC`, as in benchmark and loopback tests. Compare the unsigned timestamps **before** subtracting: `t_recv < t_tx` (equivalently `tx_ns > rx_ns`) is a **clock-domain violation**. Never subtract before comparing, clamp, or allow underflow. A violating unique arrival is counted once in `clock_violations`, excluded from wire latency, delivery latency, and jitter, and marks the run incomplete. A complete report requires `clock_violations == 0`.
- Jitter buffer playout deadlines use the receiver's local monotonic arrival clock, not the embedded sender timestamp. Buffer event times are scheduled deadlines (ADR-019).
- Scheduler lateness (`actual_send - due_time`) is measured and reported locally by the sender; it is not written into the header.

## 5. Validation and rejection categories

Validation is stateless and structural, checked at the receiver in this exact order, stopping at the first failure:

1. `datagram_length < 24` → `invalid_short`
2. `datagram_length > 1452` (or `24 + max payload`) → `invalid_oversized`
3. bad magic → `invalid_magic`
4. `version != 1` → `invalid_version`
5. `flags != 0` → `invalid_flags`
6. configured payload-size mismatch (benchmark receiver) → `invalid_payload_size`
7. post-structural session filter: `session_id == 0` or a session other than the accepted/latched session → `foreign_session`
8. otherwise → `valid`

| Condition | Category/counter |
|---|---|
| `datagram_length < 24` | `invalid_short` |
| `datagram_length > 1452` (or 24 + max payload) | `invalid_oversized` |
| bad magic | `invalid_magic` |
| version != 1 | `invalid_version` |
| flags != 0 | `invalid_flags` |
| configured payload-size mismatch (benchmark receiver) | `invalid_payload_size` |
| zero session or session mismatch (after structural validation) | `foreign_session` |

- There is no `invalid_session` category. A zero-session packet is structurally checked first and, if it passes, counted as `foreign_session` and never latched.
- `invalid_total` (CSV) is the sum of the six structural invalid categories (`invalid_short`, `invalid_oversized`, `invalid_magic`, `invalid_version`, `invalid_flags`, `invalid_payload_size`); `foreign_session` is a separate valid-structure counter.
- A valid datagram has `24 <= length <= 1452` and a nonzero session matching the latch/filter. Payload may vary per packet at protocol level. Enforcement policy: the benchmark receiver enforces the configured payload size after structural checks (before the session filter); the standalone receiver disables payload-size enforcement (`kNoPayloadSizeCheck`), so `invalid_payload_size` is 0 for standalone runs.
- A zero-length UDP datagram is observed and classified as `invalid_short` (no zero-length packet is valid). Receive buffers must be able to observe the true datagram length: receive into a buffer sized for the maximum UDP datagram (65535 bytes) or use `recvmsg` with `MSG_TRUNC` and use the returned real length; otherwise an oversized datagram is truncated and can masquerade as valid.
- Rely on the UDP checksum for accidental corruption; no authentication/MAC in v1. A corrupted datagram that passes checksum is out of scope.

## 6. Versioning

- Any change to field offsets, sizes, semantics, or flag bits requires a new `version` value and documentation update. v1 does not negotiate versions, parse unknown flags, or accept other versions.
- A decoder must reject unsupported versions explicitly (`invalid_version`), not reinterpret fields.
- Protocol version is recorded in reports (`protocol_version: 1`).
