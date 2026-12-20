# Benchmarks

Canonical benchmark file for `holyWisp`. Keep this file mirrored with the `## Benchmarks` section of `README.md`.
`holywisp pm-build` reads `BENCHMARKS.md` (with fallback to `bench/RESULTS.md`, `bench/README.md`, or `README.md`'s `## Benchmarks` section) and renders it directly into the `#benchmarks` tab on `https://pm.eli.gift/pkg/holywisp/`.

## Wisp relay (vs finalwisp, wispurr, epoxy-server)

Medians of three 5 s runs on 2026-12-11 pinned to 8 CPUs (four cores of an AMD Ryzen 9 7950X with both hardware threads each, Fedora 44, kernel `7.3.4`), in MiB/s through the echo port, with the best server in each row in bold. Full tables and candidate versions are in [bench/RESULTS.md](bench/RESULTS.md).

| scenario | holyWisp | finalwisp 2.0 | wispurr C++23 | wispurr Go | epoxy-server |
| --- | --- | --- | --- | --- | --- |
| wisp-js, 10 streams (MiB/s / MiB per CPU-s) | **1,162** (3,547) | 1,123 (**3,555**) | 1,013 (2,643) | 977 (916) | 791 (754) |
| wisp-js, 5 connections x 10 streams (MiB/CPU-s) | **2,252** (**2,488**) | 2,241 (2,359) | 1,815 (1,497) | 1,598 (750) | 1,478 (736) |
| native client, 1 stream | 3,322 | 3,276 | **3,650** | 2,340 | 868 |
| native client, 10 streams | **3,244** | 2,876 | 3,109 | 2,584 | 843 |
| native client, 10 streams, 1 MiB packets | 2,996 | 2,903 | **3,086** | 2,264 | 836 |
| native client, 8 connections x 4 streams (MiB/CPU-s) | **5,417** (**2,261**) | 5,188 (2,172) | 4,492 (1,957) | 2,715 (628) | 3,063 (836) |
| 64 B TCP round trip, p50 / p99 (mean) | **27 / 35 us (27.33)** | 27 / 35 us (27.68) | 27 / 36 us (27.96) | 33 / 45 us (34.36) | 28 / 37 us (28.96) |
| stream churn, lifecycles/s (server cores) | **90,634 (2.66)** | 86,801 (2.78) | 64,876 (3.20) | 44,575 (3.88) | 51,134 (3.34) |
| peak RSS under stream churn | **4.80 MiB** | 21.20 MiB | 12.55 MiB | 437 MiB | 915 MiB |
| UDP, 1200 B, 32 in flight (loss) | 208 (0.00%) | **211 (0.00%)** | 184 (0.00%) | 91.9 (0.00%) | 139 (0.00%) |
| UDP, 1200 B, 256 in flight (loss) | 212 (**0.00%**) | **215** (0.25%) | 115 (49.8%) | 91.3 (1.17%) | 139 (2.52%) |
| UDP, 1200 B, 8 conns x 32 in flight (MiB/CPU-s) | **536** (**414**) | 507 (332) | 431 (218) | 351 (134) | 404 (203) |
| 64 B UDP round trip, p50 / p99 | **26 / 34 us** | 27 / 37 us | 27 / 36 us | 31 / 42 us | n/a |

Over WebTransport (QUIC + TLS 1.3 + HTTP/3, holyWisp alone), one stream relays 1,049 MiB/s, ten streams relay 925 MiB/s, 64 B round trips take 29 us p50 (1.07x WebSocket), and 1200 B UDP relays 180 MiB/s with 0.00% loss. In-tree stitched 512-bit ZMM VAES + Karatsuba VPCLMULQDQ AES-128-GCM seals at 15.97 GB/s per core on the same Ryzen 9 7950X.

## Web server (vs nginx 1.26.3 and Caddy 2.6.2)

Medians of three rotated 5 s rounds on 2026-12-17, loopback, 8 workers per server, on devbox (Ryzen 9 7950X, 28 threads, load average 12 at start and 18 at end). Requests per second; best in bold.

| Workload | holyWisp | nginx | Caddy |
| --- | --- | --- | --- |
| HTTP/1.1 static 4 KiB | **727,896** | 604,781 | 129,908 |
| HTTP/1.1 precompressed `.gz` 64 KiB | **768,902** | 623,998 | 144,004 |
| HTTP/1.1 reverse proxy, keep-alive | **493,411** | 427,376 | 95,680 |
| HTTPS (TLS 1.3) static 4 KiB | **554,153** | 490,624 | 130,874 |
| p99 latency, static 4 KiB (ms) | **1.56** | 1.75 | 7.16 |
| p99 latency, reverse proxy (ms) | **0.89** | 0.98 | 4.70 |
| Steady-state RSS (MiB) | **22.3** | 89.2 | 56.9 |

## Native C11 package manager and Cloudflare CLI

Measured on devbox (3 paired rotated rounds on 2026-12-19, load average `8.85` at start and `9.41` at end) comparing the pure C11 `holywisp` binary against Node.js (`mcp/cli.mjs`).

| Benchmark | C11 | Node.js | Speedup |
| --- | --- | --- | --- |
| `cf status` (median of 3) | **327.6 ms** | 8,360.8 ms | **25.52x** |
| `cf pages --dry-run` (725 files, BLAKE3 + base64) | **257.4 ms** | 2,357.7 ms | **9.16x** |
| `pm-build` (725 files) | **724.1 ms** | n/a | pure C11 |
| `pm-verify` (725 files) | **12.3 ms** | n/a | pure C11 |
| Full `pm-deploy` (build -> verify -> Pages upload -> cleanup) | **4.62 s** | n/a | pure C11 |
| `powermouse` install (272 pkgs) | **2.07 ms cold / 0.09 ms warm** | n/a | pure C11 |
| `Fracital` install (575 pkgs) | **4.34 ms cold / 0.20 ms warm** | n/a | pure C11 |
| `SystemYA` install (932 pkgs) | **7.48 ms cold / 0.32 ms warm** | n/a | pure C11 |
| 12 MiB HTTPS PUT (edge TLS) | **0.10 s** | n/a | pure C11 |
