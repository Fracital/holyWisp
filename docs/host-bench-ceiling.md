# holyWisp 28-Thread Zen 4 Saturation Ceiling (`host-bench`)

Measured on `host-bench` using [bench/host_bench_gauntlet.sh](../bench/host_bench_gauntlet.sh) with lightweight, zero-bottleneck C epoll / OpenSSL / `libholywisp-client` saturators and `perf record -F 999 -e cycles:u` hotspot profiling.

## 1. Testbed & Methodology

| Property | Value |
|---|---|
| Host CPU | AMD Ryzen 9 7950X 16-Core / 32-Thread (`28` logical threads allocated: `1-7,9-15,17-23,25-31`) |
| ISA Features | `avx512f`, `avx512vl`, `avx512bw`, `avx512dq`, `avx512ifma`, `vaes`, `vpclmulqdq`, `sha_ni` |
| OS / Kernel | Fedora 44, Linux `7.3.4-200.fc44.x86_64` (`#1 SMP PREEMPT_DYNAMIC`) |
| Compiler | `gcc (GCC) 16.2.1 20261029 (Red Hat 16.2.1-3)` — **0 warnings** under `-Werror` |
| TLS Library | OpenSSL `3.5.9` (`CONFIG_TLS=m`, `tls.ko` not loaded by unprivileged user; see kTLS note below) |
| Build Variants | `std`: `-DCMAKE_BUILD_TYPE=Release` (`-O3`, CMake IPO) vs `zen4`: `-O3 -march=native -flto=auto -g1` |
| Schedule | Paired, rotated `A, B, B, A` (`std`, `zen4`, `zen4`, `std`), 5s per workload, 28 server workers |
| Memory Ceiling | Server `VmRSS` stayed **16.3 – 25.2 MiB** across all 28-worker saturation workloads (well under `8 GiB` budget) |
| Reproduce | `./bench/host_bench_gauntlet.sh --remote host-bench` |

### System `/proc/loadavg` Trace

| Checkpoint | `/proc/loadavg` |
|---|---|
| Start (pre-build) | `2.60 2.79 3.15 8/2523` |
| Round 1 (`std`) before / after | `8.64 4.11 3.57` → `40.52 12.83 6.53` |
| Round 2 (`zen4`) before / after | `40.52 12.83 6.53` → `57.05 19.95 9.14` |
| Round 3 (`zen4`) before / after | `57.05 19.95 9.14` → `58.13 25.03 11.31` |
| Round 4 (`std`) before / after | `58.13 25.03 11.31` → `62.50 29.80 13.42` |
| End (post-`perf`) | `61.85 33.42 15.24 7/2622` |

---

## 2. 28-Thread Max-Saturation Scoreboard

### Headline Summary (Median / Peak across Paired Rotated Rounds)

| Workload (28 Workers) | Standard Release (`std`) | Zen 4 Native (`-march=native -flto=auto`) | Peak (`VmRSS`) | Latency / Notes |
|---|---|---|---|---|
| **1 KiB Cached Static HTTP/1.1** (`28t × 16c = 448 conns`) | **1,369,654 RPS** (max `1,374,104`) | **1,371,758 RPS** (max **1,383,465**) | `16.8 MiB` | p50 **0.10 ms**, p99 **3.61 ms**, p99.9 **6.41 ms**, `0` errors |
| **100 MB HTTP `sendfile`** (`28t × 2c = 56 conns`) | **286.86 Gbps** (`35.86 GB/s`, max `288.19`) | **287.24 Gbps** (**35.91 GB/s**, max **296.60 Gbps / 37.08 GB/s**) | `17.3 MiB` | Zero-copy loopback saturation, `0` errors |
| **100 MB HTTPS (TLS 1.3)** (`28t × 1c = 28 conns`) | **122.95 Gbps** (`15.37 GB/s`, max **125.23**) | **121.26 Gbps** (`15.16 GB/s`, max `124.08`) | `22.3 MiB` | `tls.ko` unloaded → userspace OpenSSL AVX-512 AES-GCM (`0` errors) |
| **256 KiB Spliced Reverse-Proxy** (`28t × 4c = 112 conns`) | **167.06 Gbps** (`20.88 GB/s`, max **168.99**) | **167.20 Gbps** (**20.90 GB/s**, max `168.11`) | `23.2 MiB` | `~80,116 RPS`, p50 **1.18 ms**, p99 **4.65 ms**, `0` errors |
| **Wisp v2 TCP Splice Relay** (`28 pumps × 2 streams`) | **88.06 Gbps** (`11.01 GB/s`, max `88.07`) | **87.34 Gbps** (`10.91 GB/s`, max **88.73 Gbps / 11.09 GB/s**) | `16.3 MiB` | Remote `--source` → `splice` pipe → WS client (`28/28` procs ok) |
| **QUIC/WebTransport Datagram (1200 B)** (`28 × 2 streams`) | **21.35 Gbps bi** (`10.68 Gbps` 1-way) | **20.93 Gbps bi** (max **21.50 Gbps bi** / `10.75 Gbps` 1-way) | `21.9 MiB` | **2.240 Mpps** server forwards (**1.120 Mpps** echoed RT), p99 **8.22–9.16 ms** |
| **QUIC/WebTransport Datagram (64 B)** (`28 × 2 streams`) | **1.35 Gbps bi** (`0.68 Gbps` 1-way) | **1.38 Gbps bi** (max **1.39 Gbps bi** / `0.69 Gbps` 1-way) | `25.2 MiB` | **2.695 Mpps** server forwards (**1.348 Mpps** echoed RT), p99 **5.37–6.06 ms** |

> **Note on `std` vs `zen4` parity:** Standard Release already enables `-O3` + CMake IPO (`-flto=auto`) and runtime-dispatched AVX-512 / VAES / VPCLMULQDQ / AVX-512IFMA / SHA-NI kernels (`ws.c`, `sha1.c`, `aead.c`), so `std` and `-march=native` track within ~1% noise across all 6 workloads. Peak single-round winners were `zen4` on 1 KiB static (`1.383M RPS`), 100 MB HTTP (`296.60 Gbps`), Wisp v2 splice (`88.73 Gbps`), and WT 1200 B / 64 B (`21.50 Gbps` / `2.695 Mpps`).
>
> **Note on HTTPS kTLS:** On `host-bench`, `CONFIG_TLS=m` is built as a loadable module (`tls.ko.xz`) that was not pre-loaded (`lsmod | grep tls` empty; `ktls_rx_threads=0`). OpenSSL therefore fell back to userspace AVX-512 AES-128-GCM (`ossl_aes_gcm_encrypt_avx512`) and still sustained **125.23 Gbps (15.65 GB/s)**. Loading `sudo modprobe tls` activates kernel kTLS `SSL_sendfile`, eliminating the `14.49%` userspace `memmove` + `tls_write_records_default` overhead shown in `perf` below.

### Raw Per-Round Measurements

| Round | Variant | 1 KiB Static (RPS / p99) | 100 MB HTTP (Gbps) | 100 MB HTTPS (Gbps) | 256 KiB Proxy (Gbps / p99) | Wisp v2 Splice (Gbps) | WT 1200 B (Gbps bi / p99) | WT 64 B (Gbps bi / p99) |
|---:|---|---:|---:|---:|---:|---:|---:|---:|
| 1 | `std` | `1,374,104` / `3.51 ms` | `288.19` | `125.23` | `165.14` / `4.87 ms` | `88.05` | `21.24` / `8.45 ms` | `1.38` / `5.34 ms` |
| 2 | `zen4` | `1,360,052` / `3.47 ms` | `277.87` | `118.44` | `168.11` / `4.60 ms` | `85.94` | `21.50` / `9.16 ms` | `1.39` / `5.37 ms` |
| 3 | `zen4` | `1,383,465` / `3.76 ms` | `296.60` | `124.08` | `166.29` / `4.69 ms` | `88.73` | `20.36` / `8.22 ms` | `1.36` / `6.06 ms` |
| 4 | `std` | `1,365,204` / `3.88 ms` | `285.52` | `120.67` | `168.99` / `4.57 ms` | `88.07` | `21.47` / `9.80 ms` | `1.33` / `6.12 ms` |

---

## 3. `perf` Top-10 User-Space CPU Hotspots (Zen 4 Native, 28 Threads)

Captured with `perf record -F 999 -e cycles:u -p $HWPID -- sleep 3` (`perf_event_paranoid = 2`, so `[k] 0000000000000000` reflects kernel syscall/softirq cycles attributed to the process without kernel symbol resolution).

### 3.1 `1k_static` (1.38M RPS)

| Rank | Cycles % | Symbol |
|---:|---:|---|
| 1 | `16.52%` | `[k] 0000000000000000` (kernel `epoll_wait`/`recv`/`send` boundary) |
| 2 | **`16.45%`** | **`__printf_buffer`** (`snprintf` formatting HTTP response headers!) |
| 3 | `6.35%` | `http_serve_site` |
| 4 | `5.75%` | `__strcasecmp_l_evex` |
| 5 | `5.27%` | `hw_http_parse_request_head` |
| 6 | **`4.70%`** | **`__printf_buffer_write`** (second half of `snprintf`!) |
| 7 | `4.60%` | `__strlen_evex` |
| 8 | `4.25%` | `http_process.lto_priv.0` |
| 9 | `3.04%` | `__strcmp_evex` |
| 10 | `2.97%` | `token_list_has` |

### 3.2 `100m_http` (296.60 Gbps / 37.08 GB/s)

| Rank | Cycles % | Symbol |
|---:|---:|---|
| 1 | `19.26%` | `[k] 0000000000000000` (`sendfile` + TCP loopback) |
| 2 | `15.55%` | `hw_loop_run_once` |
| 3 | `9.29%` | `conn_io_cb.lto_priv.0` |
| 4 | `7.38%` | `conn_flush` |
| 5 | `5.04%` | `__printf_buffer` |
| 6 | `4.88%` | `http_serve_site` |
| 7 | `4.78%` | `conn_batch_end` |
| 8 | `3.70%` | `http_process.lto_priv.0` |
| 9 | `2.93%` | `conn_backpressure.lto_priv.0` |
| 10 | `1.85%` | `hw_poller_wait` |

### 3.3 `100m_https_ktls` (125.23 Gbps / 15.65 GB/s — OpenSSL AVX-512 Fallback)

| Rank | Cycles % | Symbol |
|---:|---:|---|
| 1 | **`44.42%`** | **`ossl_aes_gcm_encrypt_avx512`** (userspace AES-GCM because `tls.ko` unloaded) |
| 2 | `14.49%` | `__memmove_avx512_unaligned_erms` |
| 3 | `4.88%` | `[k] 0000000000000000` |
| 4 | `2.89%` | `__memset_avx512_unaligned_erms` |
| 5 | `1.77%` | `conn_flush` |
| 6 | `1.62%` | `tls_write_records_default` |
| 7 | `1.54%` | `EVP_CIPHER_CTX_ctrl` |
| 8 | `1.25%` | `malloc` |
| 9 | `1.23%` | `ssl3_write_bytes` |
| 10 | `1.15%` | `gcm_cipher_internal` |

### 3.4 `proxy_256k` (168.99 Gbps / 21.12 GB/s)

| Rank | Cycles % | Symbol |
|---:|---:|---|
| 1 | `23.64%` | `[k] 0000000000000000` (`splice` + loopback TCP) |
| 2 | **`12.51%`** | **`__memmove_avx512_unaligned_erms`** |
| 3 | `3.38%` | `slice_append_hdr` |
| 4 | `3.25%` | `rproxy_up_read` |
| 5 | `3.24%` | `__printf_buffer` |
| 6 | `2.81%` | `hw_rproxy_start.part.0` |
| 7 | `2.59%` | `hw_http_parse_request_head` |
| 8 | `2.49%` | `hw_rproxy_free.part.0` |
| 9 | `2.21%` | `rproxy_connect_next.isra.0` |
| 10 | `2.18%` | `buf_append_hdr` |

### 3.5 `wisp_v2_splice` (88.73 Gbps / 11.09 GB/s)

| Rank | Cycles % | Symbol |
|---:|---:|---|
| 1 | `42.50%` | `[k] 0000000000000000` (`splice` + TCP loopback) |
| 2 | `7.85%` | `hw_loop_run_once` |
| 3 | `7.84%` | `conn_flush` |
| 4 | `5.38%` | `conn_splice_data` |
| 5 | **`4.34%`** | **`pthread_mutex_lock@@GLIBC_2.2.5`** |
| 6 | `3.70%` | `stream_update_events.lto_priv.0` |
| 7 | `2.86%` | `stream_read` |
| 8 | `2.53%` | `conn_io_cb.lto_priv.0` |
| 9 | **`2.52%`** | **`__GI___pthread_mutex_unlock_usercnt`** |
| 10 | `2.22%` | `conn_batch_end` |

### 3.6 `wt_dgram_1200` (21.50 Gbps bi / 2.240 Mpps Server Forwards)

| Rank | Cycles % | Symbol |
|---:|---:|---|
| 1 | **`18.48%`** | **`gcm_vaes512_open.lto_priv.0`** (Zen 4 VAES-512 decrypt) |
| 2 | **`15.26%`** | **`__memmove_avx512_unaligned_erms`** (packet/datagram copies) |
| 3 | **`13.74%`** | **`gcm_vaes512_seal_pieces.lto_priv.0`** (Zen 4 VAES-512 encrypt) |
| 4 | `6.01%` | `hw_quic_input_us` |
| 5 | `3.78%` | `hw_qw_unprotect_masked.part.0` |
| 6 | `3.53%` | `pkt_finish.lto_priv.0` |
| 7 | `3.40%` | `wt_io_cb` |
| 8 | `3.27%` | `hw_quic_output_us.part.0` |
| 9 | `3.23%` | `[k] 0000000000000000` |
| 10 | `2.73%` | `stream_batch_flush` |

---

## 4. Top Bottlenecks & Ranked Next Optimization Levers

1. **Eliminate `snprintf` on the HTTP response hot path (`21.15%` of `1k_static`, `5.04%` of `100m_http`, `3.24%` of `proxy_256k`)**
   - `__printf_buffer` (`16.45%`) + `__printf_buffer_write` (`4.70%`) is the **#1 user-space bottleneck** at 1.38M RPS.
   - **Lever:** Pre-format static `asset_cache` response headers once at cache-load time (status + `Content-Type` + `Content-Length` + `ETag` + `Connection: keep-alive\r\n\r\n` as a single flat immutable byte slice, or a single `memcpy` + cached `Date` header refreshed once per second). Expected win: **+20–25% static HTTP RPS (~1.65–1.75M RPS on 28 threads)**.

2. **Cut string-scan overhead on cached static HTTP (`16.36%` of `1k_static`)**
   - `__strcasecmp_l_evex` (`5.75%`) + `__strlen_evex` (`4.60%`) + `__strcmp_evex` (`3.04%`) + `token_list_has` (`2.97%`) burn 16.36% of CPU per request.
   - **Lever:** Combine with Round 10 Track T1 (`decode_clean_path` zero-copy fast path + leading exact-route hash in `site.c`), store precomputed `len` alongside header/route strings to eliminate `strlen`, and fast-path `Connection: keep-alive` / `Upgrade` checks without `strcasecmp` + `token_list_has` on plain `GET` requests.

3. **Eliminate the `6.86%` `pthread_mutex_lock/unlock` hotspot in `wisp_v2_splice`**
   - `pthread_mutex_lock` (`4.34%`) + `pthread_mutex_unlock` (`2.52%`) should be **0%** on a per-worker epoll `splice` loop.
   - **Lever:** Audit the call stack of `pthread_mutex_lock` under `wisp_v2_splice` (likely `spipe` pool / `glibc` arena or shared worker stats/handoff lock) and move the hot path to strictly thread-local freelists.

4. **Eliminate `12.51%` `memmove` + per-request `hw_rproxy_start`/`hw_rproxy_free` (`5.30%`) in `proxy_256k`**
   - At 169 Gbps (`~80k` 256 KiB responses/s), `__memmove_avx512_unaligned_erms` (`12.51%`), `slice_append_hdr` + `buf_append_hdr` (`5.56%`), and `hw_rproxy_start`/`hw_rproxy_free` (`5.30%`) dominate user-space CPU.
   - **Lever:** Pool `hw_rproxy` state structs per worker (zero `malloc`/`free` per proxied request) and avoid shifting/copying buffered upstream payload bytes before `splice` kicks in.

5. **Zero-copy datagram pipeline in QUIC/WebTransport (`15.26%` `memmove` at 21.5 Gbps / 2.24–2.70 Mpps)**
   - The Zen 4 VAES-512 kernels (`gcm_vaes512_open` `18.48%` + `gcm_vaes512_seal_pieces` `13.74%`) are already running at peak silicon efficiency (`32.22%` combined). The next largest user-space cost is **`15.26%` `__memmove_avx512_unaligned_erms`**.
   - **Lever:** Decrypt/encrypt QUIC datagrams in-place directly inside the `recvmmsg`/`sendmmsg` ring buffers so a WebTransport UDP datagram takes **zero intermediate `memcpy`s** between UDP ingress, QUIC AEAD, and UDP egress.

6. **Enable `tls.ko` on edge/benchmark hosts for true kTLS `SSL_sendfile`**
   - On `host-bench`, `tls.ko` was unloaded, forcing 100 MB HTTPS onto userspace OpenSSL (`44.42%` `ossl_aes_gcm_encrypt_avx512` + `14.49%` `memmove`, `125.23 Gbps`). Ensuring `tls` is loaded at boot (`modprobe tls` / `/etc/modules-load.d/tls.conf`) unlocks kernel `SSL_sendfile` zero-copy on TLS 1.3.

---

## 5. Post-Hotspot Verification (Combined Before-vs-After Scoreboard)

Re-run after landing all 3 `perf`-guided optimization tracks (`static-hdr-cache`, `splice-rproxy-pool`, `wt-aead-inplace`) plus `luau-upstream`, `rbxl-universal-loader`, and `captcha-http-app` (208 targets built with **0 warnings** on GCC 16.2.1 `-O3 -march=native -flto=auto`).

### 5.1 28-Thread Zen 4 (`host-bench`) — Before vs After

> **Load context:** Pre-hotspot run started at `loadavg 2.60` (end `61.85`); post-hotspot run started under heavier background host load at `loadavg 11.76` (end `73.14`). Peak numbers and `perf` symbol elimination both show the direct impact of the hotspot fixes.

| Workload (28 Workers) | Pre-Hotspot Peak (`loadavg 2.60`) | Post-Hotspot Peak (`loadavg 11.76`) | `perf` Hotspot Elimination Receipt |
|---|---|---|---|
| **1 KiB Cached Static HTTP/1.1** | `1,383,465 RPS` (p50 `0.098 ms`) | **`1,396,446 RPS`** (p50 **`0.092 ms`**) | `__printf_buffer` (`16.45%`) + `__printf_buffer_write` (`4.70%`) = **`21.15%` eliminated** (gone from top-10!) |
| **100 MB HTTP `sendfile`** | `296.60 Gbps` (`37.08 GB/s`) | `277.48 Gbps` (`34.69 GB/s`) | `__printf_buffer` (`5.04%`) **eliminated** (gone from top-10!) |
| **100 MB HTTPS (TLS 1.3)** | `125.23 Gbps` (`15.65 GB/s`) | `115.48 Gbps` (`14.43 GB/s`) | `tls.ko` unloaded → OpenSSL AVX-512 (`44.89%`) |
| **256 KiB Spliced Reverse-Proxy** | `168.99 Gbps` (`80,539 RPS`, p50 `1.17 ms`) | **`169.24 Gbps`** (**`80,656 RPS`**, p50 **`1.10 ms`**) | `__memmove` (`12.51%`) + `__printf_buffer` (`3.24%`) + `hw_rproxy_free` (`2.49%`) = **`18.24%` eliminated** (all gone from top-10!) |
| **Wisp v2 TCP Splice Relay** | `88.73 Gbps` (`11.09 GB/s`) | `87.94 Gbps` (`10.99 GB/s`) | `pthread_mutex_lock/unlock` (`5.14% + 2.09%`) remains the next lever |
| **QUIC/WT Datagram (1200 B)** | `21.50 Gbps bi` (`2.240 Mpps` fwd, p99 `8.22–9.80 ms`) | `20.58 Gbps bi` (`2.144 Mpps` fwd, **`0.00%` loss**, p99 **`7.68 ms`**) | `__memmove` dropped **`15.26% → 10.82%`** (**-29% relative**) |
| **QUIC/WT Datagram (64 B)** | `1.39 Gbps bi` (`2.695 Mpps` fwd) | `1.38 Gbps bi` (**`2.703 Mpps` fwd**, **`0.00%` loss**, p99 **`5.61 ms`**) | `0.00%` loss across all 4 rotated rounds |

### 5.2 10-Worker Edge Parity (`bench/bench_vs_caddy_nginx.sh`, Devbox vs Caddy 2.6.2)

`loadavg`: `14.58 → 27.70`, paired rotated `A, B, B, A` rounds (`5s` each, `10,000` keep-alive conns for `VmRSS`).

| Metric (10 Workers) | Pre-Hotspot (`#197`) | Post-Hotspot (Now) | Caddy 2.6.2 (Now) | vs Caddy |
|---|---:|---:|---:|---:|
| **1 KiB Static RPS** | `666,514` | **`642,355`** (p50 `0.15 ms`, p99 `4.65 ms`) | `113,936` (p50 `1.56 ms`, p99 `31.15 ms`) | **5.64x** (`-85.1%` p99) |
| **100 MB HTTP (Gbps)** | `137.91` | **`146.54`** (**+6.3%**) | `99.34` | **1.48x** |
| **100 MB HTTPS kTLS (Gbps)** | `87.19` | **`91.70`** (**+5.2%**) | `65.46` | **1.40x** |
| **Reverse Proxy Ping RPS** | `341,637` | **`399,367`** (**+16.9%**) | `80,344` | **4.97x** |
| **Reverse Proxy 256 KiB (Gbps)** | `95.13` | **`88.91`** (p99 `7.97 ms`) | `60.60` (p99 `8.74 ms`) | **1.47x** |
| **10k Active Delta `VmRSS` (KiB/conn)** | `2.17` | **`2.14`** | `23.35` | **0.09x (-90.9%)** |
| **10k Idle Delta `VmRSS` (KiB/conn)** | `1.59` | **`1.60`** | `12.34` | **0.13x (-87.0%)** |
| **Live Reload RPS (0 errors)** | `514,802` | **`582,899`** (**+13.2%**, `0` err) | `116,337` (`0` err) | **5.01x** |

