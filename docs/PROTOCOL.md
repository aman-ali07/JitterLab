# JitterLab Packet Format and Sequence Rules (v1)

Binding wire specification for v1. It implements PRD §6 (explicit network byte order, no compiler struct layout) and supports FR-01/FR-02. See ADR-003.

## 1. Datagram layout

One UDP datagram = one JitterLab packet. No fragmentation, reassembly, control messages, retransmission, or extension headers in v1.

Header size is **exactly 24 bytes**; total datagram length is `24 + N`, where `N` is application payload bytes.

| Offset | Size | Field | Encoding and v1 rule |
|---:|---:|---|---|
| 0 | 2 | `magic` | Big-endian `0x4A4C`; wire bytes `4A 4C` ("JL") |
| 2 | 1 | `version` | `0x01` |
| 3 | 1 | `flags` | MUST be `0x00`; any nonzero value is invalid in v1 |
| 4 | 8 | `session_id` | Unsigned 64-bit big-endian, nonzero. Random per sender run; receiver latches/filters one session. |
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

- Each sender run uses a nonzero 64-bit `session_id` from the OS CSPRNG (`getrandom`), unless the user explicitly provides `--session-id`. Session metadata is not authentication.
- Receiver behavior:
  - With `--session-id <id>`, accept only that ID; packets from any other session increment `foreign_session` and are dropped.
  - Without a filter, latch the first valid packet's session; packets from other sessions increment `foreign_session`. Do not silently switch sessions on idle timeout (stale packets from a previous run must not contaminate statistics). A new receiver process starts a new latch.
- One receiver serves one session. Reports always record the session ID.

## 3. Sequence arithmetic

- Sequence numbers are `uint32_t`, assigned when a packet is **offered** (constructed), before impairment decisions. Packets dropped or delayed by impairment still consume a sequence number; sequence numbers are never reused within a session.
- Ordering comparisons use modular half-range arithmetic, not raw `<`/`>`:
  - `diff(a, b) = static_cast<int32_t>(a - b)` (wrapping 32-bit arithmetic). Positive means `a` is ahead of `b` within a half-range window.
  - `before(a, b)` (a is behind b) = `a != b && diff(b, a) > 0`, valid for a window smaller than 2³¹.
  - Sequences wrap naturally: `0xFFFFFFFF + 1 == 0`.
- All tracking and buffer logic must work for a stream crossing `0xFFFFFFFF → 0`; unwrapped and wrapped traces with the same relative offsets must produce identical metrics.
- Bounded tracking window: receiver duplicate/reorder tracking is bounded (e.g. half-range / configured window). A sequence outside the active window is counted as `stale_outside_window`, never guessed into `lost` or `duplicates`.

### Classification at first arrival (receiver, before buffer)

- If sequence already seen in the active window → **duplicate** (count; do not admit to buffer).
- Else if sequence is behind the highest sequence seen so far (modularly) → **out_of_order** (count) and still a unique arrival.
- Else → in-order unique arrival (it may fill a previously observed gap; do not declare the gap lost yet).
- Missing sequences are only confirmed lost/expired at playout/grace deadlines or at finalized stream end. `lost` is computed from sender accounting and final unique arrivals, not by prematurely declaring gaps lost.

## 4. Timestamps and clock domain

- Sender `tx_time_ns` = actual monotonic clock when the packet is constructed for its offer slot, **before** impairment delay, jitter hold, or queueing. Therefore end-to-end latency includes simulated delay and real scheduling/transport time.
- Receiver captures the monotonic clock immediately when the receive call returns, before validation, logging, buffering, or any other work, and stores that value as `rx_time_ns`. v1 does not use kernel receive timestamps (`SO_TIMESTAMPNS` is deferred).
- `rx_ns - tx_ns` is valid only when both endpoints share a clock domain — same host using `CLOCK_MONOTONIC`, as in benchmark and loopback tests. `tx_ns - rx_ns` negative values are **clock-domain violations**: exclude from latency, increment `clock_violations`, and mark the run incomplete. Never clamp or underflow.
- Jitter buffer playout deadlines use the receiver's local monotonic arrival clock, not the embedded sender timestamp.
- Scheduler lateness (`actual_send - due_time`) is measured and reported locally by the sender; it is not written into the header.

## 5. Validation and rejection categories

Validation is stateless and structural, checked before payload handling:

| Condition | Category/counter |
|---|---|
| `datagram_length < 24` | `invalid_short` |
| bad magic | `invalid_magic` |
| version != 1 | `invalid_version` |
| flags != 0 | `invalid_flags` |
| `datagram_length > 1452` (or 24 + max payload) | `invalid_oversized` |
| session mismatch | `foreign_session` |
| optional configured payload-size mismatch (if a fixed payload size is enforced) | `invalid_payload_size` |

- A valid datagram has `24 <= length <= 1452`; payload may vary per packet at protocol level, though a benchmark/sender run uses a constant configured payload size.
- Receive buffers must be able to observe truncation: receive into a buffer sized for the maximum UDP datagram (65535 bytes) or use `recvmsg` with `MSG_TRUNC`; otherwise an oversized datagram is truncated and can masquerade as valid.
- Rely on the UDP checksum for accidental corruption; no authentication/MAC in v1. A corrupted datagram that passes checksum is out of scope.

## 6. Versioning

- Any change to field offsets, sizes, semantics, or flag bits requires a new `version` value and documentation update. v1 does not negotiate versions, parse unknown flags, or accept other versions.
- A decoder must reject unsupported versions explicitly (`invalid_version`), not reinterpret fields.
- Protocol version is recorded in reports (`protocol_version: 1`).
