# Manual Packet Capture (Optional)

This is an optional, root-only inspection aid for v1. No automated test or `ctest` target
depends on packet capture. The walkthrough below was **not executed in this environment**
(tcpdump capture requires root privileges); the header layout it references is implemented and
verified by the golden-vector tests in `tests/test_protocol.cpp` and documented in
[`PROTOCOL.md`](PROTOCOL.md).

## Capture loopback UDP

Start a receiver in one terminal (example port `19000`):

```sh
/tmp/opencode/jitterlab-build/jitterlab receiver --port 19000 --duration 5
```

In a root terminal, capture loopback UDP traffic for that port:

```sh
sudo tcpdump -i lo -n -s 0 -w /tmp/opencode/jitterlab.pcap 'udp port 19000'
```

Send a finite run from a third terminal:

```sh
/tmp/opencode/jitterlab-build/jitterlab sender --port 19000 --rate 10 --duration 1 --payload 2
```

Stop `tcpdump` with Ctrl-C after the sender exits, then open the capture in Wireshark or inspect
it with `tcpdump -r`:

```sh
tcpdump -r /tmp/opencode/jitterlab.pcap -xx -c 3
```

## Inspecting the 24-byte header

Each UDP payload starts with the big-endian header described in
[`PROTOCOL.md`](PROTOCOL.md) §1. In Wireshark, select a packet, expand **User Datagram Protocol**
→ **Data**, and map the first 24 bytes as:

| Offset | Size | Field | Example bytes |
|---:|---:|---|---|
| 0 | 2 | `magic` (`0x4A4C`, "JL") | `4a 4c` |
| 2 | 1 | `version` (`0x01`) | `01` |
| 3 | 1 | `flags` (`0x00`) | `00` |
| 4 | 8 | `session_id` (nonzero, big-endian) | random per run or `--session-id` |
| 12 | 4 | `sequence` (big-endian, starts at 0) | `00 00 00 00` for the first offered packet |
| 16 | 8 | `tx_time_ns` (big-endian `CLOCK_MONOTONIC` ns) | varies per packet |
| 24 | N | `payload` | `--payload` bytes |

The first captured datagram of a no-loss run with `--payload 2` is 26 UDP payload bytes: 24
header bytes plus the 2 payload bytes. The documented golden vector
`4a 4c 01 00 01 02 03 04 05 06 07 08 00 00 00 2a 00 00 00 00 00 00 03 e8 68 69` is a synthetic
codec test vector (session `0x0102030405060708`, sequence 42, `tx_time_ns` 1000, payload `"hi"`),
not a capture from a benchmark run. A custom Lua dissector is deferred (see
`docs/DECISIONS.md` / `docs/ORCHESTRATION.md`).
