# TLS & HTTP Client Fingerprinting and Outbound Browser Mimic

Implementation: `src/server/fingerprint.h`, `src/server/fingerprint.c`
Tests: `tests/test_fingerprint.c`

## 1. Inbound Fingerprint Definitions

### TLS ClientHello (JA3-style + JA4-style)

`hw_fp_tls_parse()` accepts either a full TLS record (`0x16 0x03 <minor> <len:2> 0x01 ...`) or a
raw TLS 1.3 handshake message (`0x01 <len:3> ...`, as delivered inside QUIC CRYPTO frames) and
extracts:

- `legacy_version` (`ClientHello.client_version`) and `max_version` (highest non-GREASE value in
  `supported_versions`, extension `0x002b`).
- `ciphers[]`, `extensions[]`, `groups[]` (`0x000a`), `ec_point_formats[]` (`0x000b`),
  `sig_algs[]` (`0x000d`), `alpn[]` (`0x0010`), and normalized lowercase `sni` (`0x0000`).
- RFC 8701 GREASE values (`0x?a?a` with identical nibbles) are excluded from canonical lists and
  counted in `grease_count`.

Computed digests:

- **JA3 canonical string** (`ja3_raw`):
  `TLSVersion,Ciphers,Extensions,EllipticCurves,ECPointFormats` (decimal, `-`-joined in wire order)
  and its 64-hex SHA-256 (`ja3_sha256`).
- **JA4-style TLS string** (`ja4_tls`):
  `<proto:t|q><ver:13|12|...><sni:d|i><cipher_cnt:02d><ext_cnt:02d><alpn2>_<sha256_12(sorted_ciphers)>_<sha256_12(sorted_exts_no_sni_alpn + "_" + sig_algs)>`
- **Metadata fallback** (`hw_fp_tls_from_meta()`): when raw ClientHello bytes are unavailable
  (post-handshake OpenSSL connections), populates `sni`, `alpn`, and negotiated TLS version so the
  scorer still evaluates `tls-old-version` and `tls-ua-mismatch`.

### HTTP Header-Order & JA4H-style Fingerprint

`hw_fp_http_parse()` runs directly on the raw HTTP/1.x request head bytes before any parser
destroys header order or casing:

- Preserves exact wire header names (`headers[i].name`) and lowercased names (`name_lower`), plus
  `Cookie` names in exact wire order (cookie *values* are stripped so session tokens never
  destabilize the fingerprint).
- `header_order_hash`: 64-hex SHA-256 over the ordered, comma-joined wire-cased header names.
- **JA4H-style string** (`ja4h`):
  `<method2><ver2><cookie:c|n><referer:r|n><hdr_cnt:02d><lang4>_<sha256_12(ordered_lower_hdrs_excl_cookie_referer)>_<sha256_12(ordered_cookie_names)>_<transport:h1|t1|t2|q3>`
- **Combined client fingerprint** (`hw_fp_client_finalize()` -> `combined_hash`): 64-hex SHA-256
  over `tls:<ja4_tls>|<ja3_sha256>\n` + `http:<ja4h>|<header_order_hash>\n`. Suitable for binding
  captcha clearance cookies to the client's TLS+HTTP fingerprint instead of a bare User-Agent hash.

## 2. Exact Inbound Hook Points in holyWisp

| Layer | File & Line | Reachability & Exact Integration Point |
|---|---|---|
| TCP SNI passthrough | `src/server/stream_sni.c:426` (`conn_on_peek`) | Raw TLS ClientHello record is already buffered in `c->c2u[0..c->c2u_len)`. Call `hw_fp_tls_parse(c->c2u, c->c2u_len, &fp.tls)` alongside `hw_stream_sni_parse_client_hello()`. |
| TCP OpenSSL TLS listener | `src/server/tls_tcp.c:795` (`hw_tls_tcp_ctx_new`) & `src/server/tls_tcp.c:707` (`sni_servername_cb`) | Register `SSL_CTX_set_client_hello_cb()` on `ctx->default_ctx` (OpenSSL 3.x exposes `SSL_client_hello_get0_ciphers`, `SSL_client_hello_get1_extensions_present`, `SSL_client_hello_get0_ext`), or use `hw_fp_tls_from_meta(hw_tls_tcp_sni(c->tls), alpn, ver, &fp.tls)` at `src/server/tls_tcp.c:966` once handshake completes. |
| QUIC / WebTransport TLS 1.3 | `src/quic/tls13.c:728` (`server_on_client_hello`) | Full raw ClientHello handshake message is in `msg[0..len)`. Call `hw_fp_tls_parse(msg, len, &fp.tls)` before `ch_parse()`. |
| HTTP/1.1 request head | `src/server/conn.c:3370-3376` (`http_process`) | Raw unparsed HTTP head is in `hw_buf_head(&c->rbuf)[0..end)` immediately before `hw_http_parse_request_head()`. Call `hw_fp_http_parse(hw_buf_head(&c->rbuf), end, transport, &fp.http)`. |

## 3. Server-Side Bot Scoring (`hw_fingerprint_score`)

Aligned with `@sysce/estrogen` (`npm/estrogen/src/firewall/detect.ts`):

- **Policy defaults** (`hw_fp_profile_defaults`): `suspect_threshold = 35`, `bot_threshold = 80`,
  `max_score = 45`.
- **Verdict**: `BOT` if `hard_fail || score >= bot_threshold`; `SUSPECT` if `score >=
  suspect_threshold`; else `HUMAN`.
- **Captcha escalation**: `challenge_required = 1` whenever `hard_fail || score > max_score`.
  Client-reported scores are never trusted; all signals are derived server-side and hashed into
  `signals_hash` (16-hex SHA-256 of `id:weight` pairs).

| Signal ID | Weight | Hard | Condition |
|---|---:|:---:|---|
| `headless-ua` | 60 | Yes | UA matches CLI/automation tokens (`curl/`, `Wget/`, `HeadlessChrome`, `Playwright`, `Puppeteer`, `Selenium`, `python-requests`, `Go-http-client`, `Scrapy`, `axios/`, `undici`, etc.) |
| `missing-ua` | 45 | No | Request has no `User-Agent` header |
| `chrome-ua-missing-ch` | 35 | No | Desktop `Chrome/90+` UA over TLS without `sec-ch-ua` or `Sec-Fetch-Mode` |
| `tls-ua-mismatch` | 35 | No | Modern browser UA over TLS whose ALPN offers neither `h2` nor `h3` |
| `tls-old-version` | 30 | No | ClientHello `max_version < 0x0303` (below TLS 1.2) |
| `missing-accept-language` | 25 | No | No `Accept-Language` header |
| `sparse-headers` | 25 | No | Fewer than 4 HTTP headers |
| `tls-no-grease` | 25 | No | Desktop Chrome UA with raw ClientHello carrying 0 GREASE values |
| `missing-accept-encoding` | 20 | No | No `Accept-Encoding` header |
| `chrome-ua-wrong-hdr-order` | 20 | No | Desktop Chrome UA where `User-Agent` precedes `Host` or `Accept` precedes `User-Agent` |
| `tls-low-cipher-count` | 20 | No | Raw ClientHello offers fewer than 5 non-GREASE cipher suites |
| `missing-tls` | 20 | No | Plaintext request when `profile.require_tls == 1` |
| `tls-no-alpn` | 15 | No | Raw ClientHello omits ALPN (`0x0010`) |

## 4. Outbound Browser Mimic Profile (Chrome on Windows / Linux)

### HTTP/1.1 Header Order, Casing, Client Hints & UA Rotation (Implemented)

Implemented in `hw_fp_mimic_format_http1()` behind `hw_fp_mimic_config.mode`
(`HW_FP_MIMIC_OFF`, `HW_FP_MIMIC_CHROME_WIN`, `HW_FP_MIMIC_CHROME_LINUX`).

Exact Chrome 131+ HTTP/1.1 wire header order and casing (note lowercase `sec-ch-ua*`):

1. `Host`
2. `Connection: keep-alive`
3. `sec-ch-ua` (version-locked to `User-Agent` major version)
4. `sec-ch-ua-mobile: ?0`
5. `sec-ch-ua-platform: "Windows"` or `"Linux"`
6. `Upgrade-Insecure-Requests: 1`
7. `User-Agent`
8. `Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,image/apng,*/*;q=0.8,application/signed-exchange;v=b3;q=0.7`
9. `Sec-Fetch-Site: none`
10. `Sec-Fetch-Mode: navigate`
11. `Sec-Fetch-User: ?1`
12. `Sec-Fetch-Dest: document`
13. `Accept-Encoding: gzip, deflate, br, zstd`
14. `Accept-Language: en-US,en;q=0.9`
15. Caller-supplied extra headers (`Cookie`, `Referer`, `Content-Type`, etc.); overrides replace
    matching Chrome slots in-place without duplication.

**User-Agent rotation policy** (`hw_fp_mimic_select_ua`): rotates across a pinned 4-version pool
(Chrome 131–134) keyed by `ua_rotation_seed` (session or connection index), keeping `User-Agent`
major version and `sec-ch-ua` brand/version GREASE string strictly synchronized.

**Wiring hook**: `src/server/rproxy.c:2033-2046` (currently calls `hw_upstream_format_request`);
gate `hw_fp_mimic_format_http1()` behind a per-upstream config flag when outbound mimic is enabled.

### TLS Client Profile & Exact Change Proposals (Owned by Others)

Target Chrome 131+ TLS profile (exposed programmatically by `hw_fp_mimic_get_profile()`):

- **TLS version floor**: `TLS1_2_VERSION` (`0x0303`), maximum `TLS1_3_VERSION` (`0x0304`).
- **ALPN**: `h2,http/1.1` (TCP TLS) or `h3` (QUIC).
- **TLS 1.3 cipher suites**: `TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256`
  (`0x1301, 0x1302, 0x1303`).
- **TLS 1.2 cipher list**:
  `ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-RSA-AES256-GCM-SHA384:ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305:ECDHE-RSA-AES128-SHA:ECDHE-RSA-AES256-SHA:AES128-GCM-SHA256:AES256-GCM-SHA384:AES128-SHA:AES256-SHA`.
- **Supported groups**: `X25519MLKEM768:X25519:P-256:P-384` (falling back to `X25519:P-256:P-384`
  on OpenSSL builds without ML-KEM).
- **Signature algorithms**:
  `ecdsa_secp256r1_sha256:rsa_pss_rsae_sha256:rsa_pkcs1_sha256:ecdsa_secp384r1_sha384:rsa_pss_rsae_sha384:rsa_pkcs1_sha384:rsa_pss_rsae_sha512:rsa_pkcs1_sha512`.
- **Extension set**: `server_name (0)`, `extended_master_secret (23)`, `renegotiation_info (65281)`,
  `supported_groups (10)`, `ec_point_formats (11)`, `session_ticket (35)`, `alpn (16)`,
  `status_request (5)`, `signature_algorithms (13)`, `signed_certificate_timestamp (18)`,
  `key_share (51)`, `psk_key_exchange_modes (45)`, `supported_versions (43)`,
  `compress_certificate (27)`, `alps (17513)`, `ech (65037)`.

**Exact change proposals**:

1. `src/server/tls_tcp.c:798-810` (`hw_tls_tcp_ctx_new` client `SSL_CTX`) and
   `src/server/tls_tcp.c:900-909` (`hw_tls_tcp_client_connect` fallback `SSL_CTX`):
   - Call `SSL_CTX_set_ciphersuites(cctx, ...)` with the TLS 1.3 suite list above.
   - Call `SSL_CTX_set_cipher_list(cctx, ...)` with the TLS 1.2 cipher list above.
   - Call `SSL_CTX_set1_groups_list(cctx, "X25519:P-256:P-384")` (or with `X25519MLKEM768` when
     supported) and `SSL_CTX_set1_sigalgs_list(cctx, ...)`.
   - Set client ALPN via `SSL_CTX_set_alpn_protos(cctx, ...)` to `h2,http/1.1` only when the
     caller speaks HTTP/2 (or `http/1.1` for HTTP/1.1-only callers so ALPN/H2 framing is never
     mismatched).
2. `src/quic/tls13.c:845-920` (`client_send_hello`):
   - Offer `TLS_AES_128_GCM_SHA256`, `TLS_AES_256_GCM_SHA384` (once AEAD supports AES-256-GCM),
     and `TLS_CHACHA20_POLY1305_SHA256` in Chrome order when `hw_aes128gcm_hw()` is true.
   - Optionally emit a GREASE cipher suite, GREASE extension, and `psk_key_exchange_modes` (`0x002d`)
     behind a client config flag, keeping `EXT_SUPPORTED_VERSIONS` strictly `{0x0304}`.

## 5. Security Invariants (Non-Negotiable)

- **Certificate verification**: `SSL_VERIFY_PEER` (`src/server/tls_tcp.c:807, 906`) and hostname/IP
  verification via `X509_VERIFY_PARAM_set1_host` / `X509_VERIFY_PARAM_set1_ip_asc`
  (`src/server/tls_tcp.c:936-945`) MUST NEVER be disabled by any mimic profile.
- **Version floor**: `SSL_CTX_set_min_proto_version(..., TLS1_2_VERSION)` (`src/server/tls_tcp.c:803, 903`)
  and `profile.min_tls_version >= 0x0303` MUST remain enforced; no mimic profile may allow TLS 1.0/1.1.
- **ALPN/H2 correctness**: never advertise `h2` on a client transport that only speaks HTTP/1.1;
  always match ALPN advertisement to the actual framing engine.
