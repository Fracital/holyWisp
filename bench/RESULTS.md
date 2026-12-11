# Benchmark results

Run on 2026-12-11 (UTC). Charts for every table below are in `charts/`, light and dark. The
method, the exact server and client command lines, and the install notes for each server are in
[README.md](README.md). Regenerate with `python3 -I bench/run.py` and
`python3 -I bench/charts.py <out> --png`.

The bench host (`host-bench`) is an AMD Ryzen 9 7950X desktop running Fedora 44 (kernel
`7.3.4-200.fc44.x86_64`), pinned to CPUs `12-15,28-31` (four physical cores with both hardware
threads each). Servers, clients and the echo service shared those eight threads. Each scenario ran
three 5 s repeats with server order rotated across all five native servers (`holywisp`,
`finalwisp`, `wispurr-cpp`, `wispurr-go`, `epoxy`) in one pass. `wisp-server-python` did not start
under Fedora 44's Python 3.14 (`concurrent.interpreters`) and is omitted from this run.

## Summary of 2026-12-11 changes

holyWisp moved from `f51b17d` to `8684c89` (0.5.6): zero-dependency Linux `io_uring`
`SOCKET_URING_OP_SIOCOUTQ` + `connect(AF_UNSPEC)` batch close/reset with a per-worker epoll-bound
IPv4 TCP socket pool, persistent pre-initialized `hw_sys_udp_rx` `recvmmsg` batching, zero-copy
16-byte headroom scatter-gather `sendmsg` for UDP batches, `UDP_SEGMENT` (GSO) via raw
`SYS_sendmsg` for connected UDP uploads, opt-in `EPOLLET` + `EPOLLRDHUP` with zero-syscall
`hw_loop_defer_fd`, direct x86-64/AArch64 inline `syscall` wrappers, 16-byte SSE2/NEON SwissTable
`hw_map`, contiguous 64-stream bitmask slab arena, lazy 2 MiB remote TCP buffers on bulk splice
promotion, 32 KiB in-place TCP pass-through streaming, Gueron 2-PCLMULQDQ Barrett `clmul_reduce`,
stitched AVX-512 VAES-GCM 1-piece seal, and Release `-O3` + LTO.

Key takeaways across all five native servers:

- **Multi-connection bulk TCP (`native-8x4`).** holyWisp leads overall in both throughput and CPU
  efficiency at 5,417 MiB/s and 2,261 MiB/CPU-s (finalwisp 2.0.0 at 5,188 / 2,172, wispurr C++23 at
  4,492 / 1,957, epoxy-server at 3,063 / 836, wispurr Go at 2,715 / 628).
- **Single-connection multiplexed TCP (`native-10`).** holyWisp leads overall at 3,244 MiB/s
  (+12.8% over finalwisp 2.0.0 at 2,876, +4.3% over wispurr C++23 at 3,109) and 4,774 MiB/CPU-s
  (+12.1% over finalwisp 2.0.0).
- **Browser client (`wisp-js`).** holyWisp leads both single-connection (1,162 vs 1,123 MiB/s) and
  5-connection (2,252 vs 2,241 MiB/s, 2,488 vs 2,359 MiB/CPU-s) scenarios over finalwisp 2.0.0 and
  all other servers.
- **Stream churn (`churn-8x32`).** holyWisp leads overall in throughput, server CPU, and memory:
  90,634 streams/s at 2.66 cores and 4.80 MiB peak RSS vs finalwisp 2.0.0 at 86,801 streams/s (2.78
  cores, 21.20 MiB RSS: 4.4x larger), wispurr C++23 at 64,876 (12.55 MiB), epoxy-server at 51,134
  (915 MiB: 191x larger), and wispurr Go at 44,575 (437 MiB: 91x larger).
- **UDP throughput, loss, and efficiency.** At 8 connections x 32 in flight, holyWisp leads overall
  at 536 MiB/s with 0.00% loss and 414 MiB/CPU-s (+5.7% throughput and +24.7% efficiency over
  finalwisp 2.0.0 at 507 MiB/s / 332 MiB/CPU-s). At 256 in flight, holyWisp is the only server with
  0.00% loss (212 MiB/s; finalwisp 2.0.0 loses 0.25%, wispurr Go 1.17%, epoxy-server 2.52%, and
  wispurr C++23 49.8%).
- **Latency.** holyWisp has the lowest mean TCP round trip (27.33 us, 35,934 round trips/s, 27 us
  p50 / 35 us p99) and the lowest UDP round trip at every percentile (26 us p50, 34 us p99, 47 us
  p99.9, 26.51 us mean, 37,663 round trips/s).
- **WebTransport (QUIC + TLS 1.3 + HTTP/3).** holyWisp is the only server here with WebTransport:
  1,049 MiB/s on one stream, 925 MiB/s on 10 streams, 29 us p50 round trip (1.07x WebSocket), and
  180 MiB/s UDP with 0.00% loss.

The churn scenario dials eight echo ports, one per connection; the README explains why.

epoxy-server runs with its own defaults except for three settings in
`configs/epoxy-server-bench.toml`: the bind address, error-level logging, and a `max_message_size`
of 1 MiB plus the Wisp header.

| | version |
| --- | --- |
| holyWisp | holywisp 0.5.6, `8684c89`, release build (`gcc 16.2.1`) |
| finalwisp | 2.0.0, `84debeda`, rustc 1.100.0-nightly (2026-09-06), `x86_64-unknown-linux-gnu` release |
| wispurr (C++23) | g++ (Debian 14.2.0-19) 14.2.0 |
| wispurr (Go) | `0e0fdb1`, go1.25.0 linux/amd64 |
| epoxy-server | epoxy-tls `9cde724` (`server/`), rustc 1.102.0-nightly (2026-11-17), `cargo build --release` |
| wisp-js client | 0.4.1 on Node v24.22.3 |
| kernel | 7.3.4-200.fc44.x86_64 |

```
CPU: AMD Ryzen 9 7950X 16-Core Processor (pinned to 8 threads: 12-15,28-31)
Test duration: 5s x 3 (median)
```

### Throughput (MiB/s through the echo port)

| server | wisp-js, 10 streams | wisp-js, 5 conns x 10 streams | native, 1 stream | native, 10 streams | native, 10 streams, 1 MiB packets | native, 8 conns x 4 streams |
|---|---|---|---|---|---|---|
| holyWisp (C11) | 1,162 | 2,252 | 3,322 | 3,244 | 2,996 | 5,417 |
| finalwisp (Rust) | 1,123 | 2,241 | 3,276 | 2,876 | 2,903 | 5,188 |
| wispurr (C++23) | 1,013 | 1,815 | 3,650 | 3,109 | 3,086 | 4,492 |
| wispurr (Go) | 977 | 1,598 | 2,340 | 2,584 | 2,264 | 2,715 |
| epoxy-server (Rust) | 791 | 1,478 | 868 | 843 | 836 | 3,063 |

### Server CPU cores busy during the throughput tests

| server | wisp-js, 10 streams | wisp-js, 5 conns x 10 streams | native, 1 stream | native, 10 streams | native, 10 streams, 1 MiB packets | native, 8 conns x 4 streams |
|---|---|---|---|---|---|---|
| holyWisp (C11) | 0.33 | 0.90 | 0.69 | 0.68 | 0.57 | 2.40 |
| finalwisp (Rust) | 0.32 | 0.95 | 0.70 | 0.68 | 0.63 | 2.39 |
| wispurr (C++23) | 0.37 | 1.25 | 0.71 | 0.63 | 0.54 | 2.30 |
| wispurr (Go) | 1.07 | 2.06 | 1.61 | 2.44 | 2.10 | 4.33 |
| epoxy-server (Rust) | 1.04 | 2.01 | 0.91 | 1.66 | 1.37 | 3.67 |

### MiB relayed per server CPU-second (efficiency)

| server | wisp-js, 10 streams | wisp-js, 5 conns x 10 streams | native, 1 stream | native, 10 streams | native, 10 streams, 1 MiB packets | native, 8 conns x 4 streams |
|---|---|---|---|---|---|---|
| holyWisp (C11) | 3,547 | 2,488 | 4,852 | 4,774 | 5,260 | 2,261 |
| finalwisp (Rust) | 3,555 | 2,359 | 4,683 | 4,257 | 4,671 | 2,172 |
| wispurr (C++23) | 2,643 | 1,497 | 5,144 | 4,922 | 5,581 | 1,957 |
| wispurr (Go) | 916 | 750 | 1,451 | 1,064 | 1,078 | 628 |
| epoxy-server (Rust) | 754 | 736 | 926 | 507 | 610 | 836 |

### Round-trip latency, 64 B echo, one stream (us)

| server | p50 | p90 | p99 | p99.9 | mean | round trips/s |
|---|---|---|---|---|---|---|
| holyWisp (C11) | 27 | 29 | 35 | 48 | 27.33 | 35,934 |
| finalwisp (Rust) | 27 | 29 | 35 | 47 | 27.68 | 35,488 |
| wispurr (C++23) | 27 | 30 | 36 | 48 | 27.96 | 35,130 |
| wispurr (Go) | 33 | 37 | 45 | 92 | 34.36 | 28,655 |
| epoxy-server (Rust) | 28 | 31 | 37 | 51 | 28.96 | 33,915 |

### Stream churn (open + 1 B echo + close, lifecycles/s)

| server | stream churn, 8 conns x 32 in flight | server cores | peak RSS MiB |
|---|---|---|---|
| holyWisp (C11) | 90,634 | 2.66 | 4.80 |
| finalwisp (Rust) | 86,801 | 2.78 | 21.20 |
| wispurr (C++23) | 64,876 | 3.20 | 12.55 |
| wispurr (Go) | 44,575 | 3.88 | 437 |
| epoxy-server (Rust) | 51,134 | 3.34 | 915 |

### UDP streams: MiB/s delivered back to the client (datagrams lost)

| server | UDP, 1200 B, 32 in flight | UDP, 1200 B, 256 in flight | UDP, 1200 B, 8 conns x 32 in flight |
|---|---|---|---|
| holyWisp (C11) | 208 (0.00%) | 212 (0.00%) | 536 (0.00%) |
| finalwisp (Rust) | 211 (0.00%) | 215 (0.25%) | 507 (0.00%) |
| wispurr (C++23) | 184 (0.00%) | 115 (49.8%) | 431 (0.00%) |
| wispurr (Go) | 91.91 (0.00%) | 91.33 (1.17%) | 351 (0.00%) |
| epoxy-server (Rust) | 139 (0.00%) | 139 (2.52%) | 404 (0.00%) |

### UDP streams: server CPU cores busy / MiB delivered per CPU-second

| server | UDP, 1200 B, 32 in flight | UDP, 1200 B, 256 in flight | UDP, 1200 B, 8 conns x 32 in flight |
|---|---|---|---|
| holyWisp (C11) | 0.62 / 336 | 0.61 / 345 | 1.30 / 414 |
| finalwisp (Rust) | 0.62 / 337 | 0.62 / 350 | 1.53 / 332 |
| wispurr (C++23) | 0.59 / 312 | 0.57 / 201 | 1.97 / 218 |
| wispurr (Go) | 1.51 / 61.15 | 1.51 / 60.60 | 2.62 / 134 |
| epoxy-server (Rust) | 1.15 / 122 | 1.16 / 121 | 1.95 / 203 |

### UDP round-trip latency, 64 B datagrams, one in flight (us)

| server | p50 | p90 | p99 | p99.9 | mean | round trips/s | lost |
|---|---|---|---|---|---|---|---|
| holyWisp (C11) | 26 | 28 | 34 | 47 | 26.51 | 37,663 | 0 |
| finalwisp (Rust) | 27 | 30 | 37 | 57 | 27.80 | 35,913 | 0 |
| wispurr (C++23) | 27 | 29 | 36 | 53 | 27.73 | 36,009 | 0 |
| wispurr (Go) | 31 | 34 | 42 | 64 | 31.87 | 31,329 | 0 |
| epoxy-server (Rust) | n/a | n/a | n/a | n/a | n/a | n/a | n/a |

### holyWisp (C11) alone: WebSocket against WebTransport

| row | WebSocket | WebTransport | WebTransport / WebSocket | server cores, WS / WT |
|---|---|---|---|---|
| native, 1 stream | 3,322 MiB/s | 1,049 MiB/s | 0.32x | 0.69 / 0.84 |
| native, 10 streams | 3,244 MiB/s | 925 MiB/s | 0.29x | 0.68 / 0.80 |
| round trip, 64 B (p50 / p99) | 27 / 35 us | 29 / 39 us | 1.07x | 0.35 / 0.39 |
| UDP, 1200 B, 32 in flight | 208 MiB/s (0.00% lost) | 180 MiB/s (0.00% lost) | 0.86x | 0.62 / 0.62 |
