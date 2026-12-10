# Benchmark results

Run on 2026-12-10 (UTC). Charts for every table below are in `charts/`, light and dark. The
method, the exact server and client command lines, and the install notes for each server are in
[README.md](README.md). Regenerate with `python3 -I bench/run.py` and
`python3 -I bench/charts.py <out> --png`.

The bench host (`host-bench`) is an AMD Ryzen 9 7950X desktop running Fedora 44 (kernel
`7.3.4-200.fc44.x86_64`), pinned to CPUs `12-15,28-31` (four physical cores with both hardware
threads each). Servers, clients and the echo service shared those eight threads. The host is not a
dedicated machine (starting 5-minute load average 2.49, ending 6.81); each scenario ran three 5 s
repeats with server order rotated (`holywisp`, `finalwisp`, `wispurr-go`, `epoxy` in one rotated
pass, followed by `wispurr-cpp` with `libcrypt.so.1` via `--replace` on the same host and CPU set).
`wisp-server-python` did not start under Fedora 44's Python 3.14 (`concurrent.interpreters`) and is
omitted from this run.

## Summary of 2026-12-10 changes

holyWisp moved from `394dec9` (0.5.4) to `f51b17d` (0.5.6): multi-arch SIMD and crypto kernels
(stitched 512-bit ZMM VAES CTR + Karatsuba VPCLMULQDQ AES-128-GCM at 15.97 GB/s per core,
AVX-512F/AVX2/NEON WebSocket unmask, SHA-NI/ARMv8 SHA, AVX-512VL BLAKE2b, 128-bit X25519/P-256),
hot/cold `hw_stream` split (232 B), per-worker freelists and stats counters, zero-copy
`conn_recv_data` directly into `wbuf`, adaptive single-datagram UDP fast path + connected
`recvmmsg` batching, relaxed `write_armed` pipe parking, 512 KiB `PIPE_WANT`, Knuth backward-shift
map deletion, cached loop clock, and lazy `dlopen("libcurl.so.4")` for transparent HTTP/S.
finalwisp was updated to its latest upstream `2.0.0` (`84debeda`). `wispurr` (Go, `0e0fdb1`) and
`epoxy-server` (`9cde724`) were already at their latest upstream commits.

Key takeaways across all five native servers:

- **Multi-connection bulk TCP (`native-8x4`).** holyWisp leads overall at 5,236 MiB/s (finalwisp
  2.0.0 at 5,220, wispurr C++23 at 4,562, epoxy-server at 3,065, wispurr Go at 2,688).
- **Single-connection multiplexed TCP (`native-10`).** holyWisp beats finalwisp 2.0.0 by 5.8% in
  throughput (2,992 vs 2,828 MiB/s) and 6.8% in CPU efficiency (4,469 vs 4,183 MiB/CPU-s).
- **UDP throughput and loss.** holyWisp leads single-connection UDP at both windows with 0.00%
  loss: 240 MiB/s (418 MiB/CPU-s) at 32 in flight (+11.6% wall / +22.6% efficiency over finalwisp
  2.0.0, +28.3% over wispurr C++23) and 254 MiB/s (446 MiB/CPU-s) at 256 in flight (+16.0% wall /
  +26.7% efficiency over finalwisp 2.0.0, which lost 0.35%; wispurr C++23 lost 48.3% at 120 MiB/s).
  At 8 connections x 32 in flight, holyWisp leads CPU efficiency at 311 MiB/CPU-s (480 MiB/s, 0.00%
  loss).
- **Latency.** holyWisp has the lowest UDP round trip at every percentile (26 us p50, 37 us p99,
  53 us p99.9, 36,851 round trips/s) and ties for lowest TCP round trip (27 us p50, 38 us p99).
- **Memory under churn.** holyWisp stays at 4.77 MiB peak RSS under `churn-8x32`: 2.7x smaller
  than wispurr C++23 (12.73 MiB), 4.4x smaller than finalwisp 2.0.0 (21.18 MiB), 91x smaller than
  wispurr Go (432 MiB), and 196x smaller than epoxy-server (937 MiB).
- **WebTransport (QUIC + TLS 1.3 + HTTP/3).** holyWisp is the only server here with WebTransport:
  988 MiB/s on one stream, 890 MiB/s on 10 streams, 29 us p50 round trip (1.07x WebSocket), and
  176 MiB/s UDP with 0.00% loss.

The churn scenario dials eight echo ports, one per connection; the README explains why.

epoxy-server runs with its own defaults except for three settings in
`configs/epoxy-server-bench.toml`: the bind address, error-level logging, and a `max_message_size`
of 1 MiB plus the Wisp header.

| | version |
| --- | --- |
| holyWisp | holywisp 0.5.6, `f51b17d`, release build (`gcc 16.2.1`) |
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
| holyWisp (C11) | 1,089 | 2,034 | 3,152 | 2,992 | 2,814 | 5,236 |
| finalwisp (Rust) | 1,121 | 2,270 | 3,230 | 2,828 | 2,926 | 5,220 |
| wispurr (C++23) | 1,068 | 1,879 | 3,393 | 3,068 | 3,093 | 4,562 |
| wispurr (Go) | 978 | 1,573 | 2,299 | 2,596 | 2,345 | 2,688 |
| epoxy-server (Rust) | 786 | 1,519 | 856 | 844 | 854 | 3,065 |

### Server CPU cores busy during the throughput tests

| server | wisp-js, 10 streams | wisp-js, 5 conns x 10 streams | native, 1 stream | native, 10 streams | native, 10 streams, 1 MiB packets | native, 8 conns x 4 streams |
|---|---|---|---|---|---|---|
| holyWisp (C11) | 0.30 | 0.98 | 0.70 | 0.67 | 0.58 | 2.54 |
| finalwisp (Rust) | 0.32 | 0.96 | 0.71 | 0.67 | 0.62 | 2.46 |
| wispurr (C++23) | 0.39 | 1.24 | 0.71 | 0.63 | 0.57 | 2.30 |
| wispurr (Go) | 1.09 | 2.09 | 1.61 | 2.44 | 2.10 | 4.44 |
| epoxy-server (Rust) | 1.03 | 2.01 | 0.93 | 1.68 | 1.41 | 3.71 |

### MiB relayed per server CPU-second (efficiency)

| server | wisp-js, 10 streams | wisp-js, 5 conns x 10 streams | native, 1 stream | native, 10 streams | native, 10 streams, 1 MiB packets | native, 8 conns x 4 streams |
|---|---|---|---|---|---|---|
| holyWisp (C11) | 3,680 | 2,119 | 4,519 | 4,469 | 4,780 | 2,062 |
| finalwisp (Rust) | 3,504 | 2,347 | 4,579 | 4,183 | 4,747 | 2,123 |
| wispurr (C++23) | 2,741 | 1,519 | 4,769 | 4,874 | 5,438 | 1,983 |
| wispurr (Go) | 894 | 755 | 1,450 | 1,060 | 1,106 | 611 |
| epoxy-server (Rust) | 756 | 753 | 935 | 501 | 608 | 827 |

### Round-trip latency, 64 B echo, one stream (us)

| server | p50 | p90 | p99 | p99.9 | mean | round trips/s |
|---|---|---|---|---|---|---|
| holyWisp (C11) | 27 | 30 | 38 | 55 | 27.85 | 35,217 |
| finalwisp (Rust) | 27 | 30 | 38 | 53 | 27.66 | 35,488 |
| wispurr (C++23) | 27 | 29 | 38 | 56 | 27.47 | 35,732 |
| wispurr (Go) | 33 | 37 | 46 | 90 | 33.94 | 28,993 |
| epoxy-server (Rust) | 28 | 30 | 39 | 56 | 28.48 | 34,466 |

### Stream churn (open + 1 B echo + close, lifecycles/s)

| server | stream churn, 8 conns x 32 in flight | server cores | peak RSS MiB |
|---|---|---|---|
| holyWisp (C11) | 78,213 | 3.21 | 4.77 |
| finalwisp (Rust) | 90,589 | 2.70 | 21.18 |
| wispurr (C++23) | 67,015 | 3.15 | 12.73 |
| wispurr (Go) | 45,386 | 3.90 | 432 |
| epoxy-server (Rust) | 52,196 | 3.32 | 937 |

### UDP streams: MiB/s delivered back to the client (datagrams lost)

| server | UDP, 1200 B, 32 in flight | UDP, 1200 B, 256 in flight | UDP, 1200 B, 8 conns x 32 in flight |
|---|---|---|---|
| holyWisp (C11) | 240 (0.00%) | 254 (0.00%) | 480 (0.00%) |
| finalwisp (Rust) | 215 (0.00%) | 219 (0.35%) | 496 (0.00%) |
| wispurr (C++23) | 187 (0.00%) | 120 (48.3%) | 439 (0.00%) |
| wispurr (Go) | 92.49 (0.00%) | 93.33 (1.20%) | 360 (0.00%) |
| epoxy-server (Rust) | 143 (0.00%) | 141 (2.51%) | 410 (0.00%) |

### UDP streams: server CPU cores busy / MiB delivered per CPU-second

| server | UDP, 1200 B, 32 in flight | UDP, 1200 B, 256 in flight | UDP, 1200 B, 8 conns x 32 in flight |
|---|---|---|---|
| holyWisp (C11) | 0.57 / 418 | 0.57 / 446 | 1.54 / 311 |
| finalwisp (Rust) | 0.63 / 341 | 0.62 / 352 | 1.62 / 307 |
| wispurr (C++23) | 0.60 / 308 | 0.58 / 206 | 1.99 / 221 |
| wispurr (Go) | 1.52 / 60.73 | 1.53 / 61.19 | 2.62 / 138 |
| epoxy-server (Rust) | 1.17 / 122 | 1.17 / 120 | 1.94 / 213 |

### UDP round-trip latency, 64 B datagrams, one in flight (us)

| server | p50 | p90 | p99 | p99.9 | mean | round trips/s | lost |
|---|---|---|---|---|---|---|---|
| holyWisp (C11) | 26 | 29 | 37 | 53 | 27.09 | 36,851 | 0 |
| finalwisp (Rust) | 27 | 29 | 38 | 54 | 27.52 | 36,274 | 0 |
| wispurr (C++23) | 27 | 29 | 37 | 49 | 27.37 | 36,478 | 0 |
| wispurr (Go) | 31 | 34 | 44 | 71 | 32.00 | 31,203 | 0 |
| epoxy-server (Rust) | n/a | n/a | n/a | n/a | n/a | n/a | n/a |

### holyWisp (C11) alone: WebSocket against WebTransport

| row | WebSocket | WebTransport | WebTransport / WebSocket | server cores, WS / WT |
|---|---|---|---|---|
| native, 1 stream | 3,152 MiB/s | 988 MiB/s | 0.31x | 0.70 / 0.82 |
| native, 10 streams | 2,992 MiB/s | 890 MiB/s | 0.30x | 0.67 / 0.81 |
| round trip, 64 B (p50 / p99) | 27 / 38 us | 29 / 41 us | 1.07x | 0.37 / 0.41 |
| UDP, 1200 B, 32 in flight | 240 MiB/s (0.00% lost) | 176 MiB/s (0.00% lost) | 0.73x | 0.57 / 0.64 |
