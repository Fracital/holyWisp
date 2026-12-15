# holyWisp native integration for Stomp final stage

Date: 2026-12-14
Repository: `holyWisp` (`~/src/holyWisp`)
Upstream spec: `~/src/powermouse/docs/stomp-final-stage.md`

## Role of holyWisp in Stomp final stage

1. **Direct zero-hop transport for `StompRealm`:**
   - Every `StompRealm` network stack (`fetch`, `WebSocket`, `WebTransport`, `EventSource`) terminates on `holyWisp` using WebTransport / WebSocket v2 streams (or direct loopback/shared-memory transport in native offline mode).
   - Dedicated protocol sockets (raw TCP/UDP fast paths) bypass generic HTTP framing overhead when the target protocol is already known.
2. **Pre-baked rewriting and minification:**
   - `holyWisp` (`bake.c` and `bundler.c`) minifies HTML/JS/CSS and precompresses `.zst`/`.br`/`.gz` at build/deploy time.
   - For browser-mode Stomp, `holyWisp` can serve pre-rewritten JS/CSS modules cached by content hash so the browser executes directly in V8 Maglev/TurboFan without client-side parse stalls.
3. **COOP/COEP headers for `SharedArrayBuffer`:**
   - `holyWisp` edge site configs send `Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: credentialless` (or `require-corp`) on Stomp/powerMouse/vibeOS origins so `StompViewport` automatically activates its zero-copy `SharedArrayBuffer` DOM mutation ring buffer.
4. **CDP WebSocket relay:**
   - `holyWisp` can proxy Chrome DevTools Protocol (`stomp-cdp`) WebSocket sessions between a Stomp realm/worker and an attached DevTools frontend, and in native offline mode host the CDP endpoint directly in C11 alongside the Stomp runtime.
