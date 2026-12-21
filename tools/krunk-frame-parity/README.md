# KrunkNative Frame-Parity Harness

Hard release-gate verification harness comparing the experimental KrunkNative Roblox client against the real Roblox WASM bundle (`WebClient.wasm` + `WasmLoader.js` + `WasmPlayer.js` + `InExperience_fcache.rbxm` + `POST /rcc/rooms`).

Zero external npm dependencies (requires Node.js >= 22 with built-in `fetch` and `WebSocket`, plus headless Chrome CDP on `127.0.0.1:9222`).

## Files

- `capture_wasm.mjs`: Reference capture of the real Roblox WASM bundle in headless Chrome via CDP (`127.0.0.1:9222`, fresh tab closed on exit). Verifies live assets under `https://roblox.fracit.al/stomp/up/cdn/`, creates an experience room via `POST /rcc/rooms`, records boot phase timestamps, WebGL2 renderer info + draw call counts, and deterministic `1280x720` PNG frames at fixed phase boundaries.
- `capture_krunk.mjs`: Candidate capture of the KrunkNative renderer (`/home/dev/src/KrunkNative/`, serving `dist/web/` -> `cmake-build-web/` -> `build-sdk-wasm/` over an ephemeral loopback HTTP server with COOP/COEP headers). Records real boot phases, WebGL2 stats, `1280x720` PNG frames, and an honest list of missing Roblox subsystems.
- `phase_trace.mjs`: Diffs candidate vs reference boot phase traces against the canonical 9-phase contract (`loader_init`, `wasm_compile`, `vfs_mount`, `patch_mount`, `luau_module_load`, `world_load`, `first_frame`, `first_render`, `input_ready`). Exits `0` only on 100% ordered match with zero missing, misordered, or extra phases.
- `diff_frames.mjs`: Decodes captured PNGs (pure Node.js via `node:zlib`) and computes per-frame exact pixel match %, differing pixel count, mean absolute RGB error (MAE), and 8x8 windowed luminance SSIM. Exits `0` only on 100% pixel-exact match (`exactMatchPct === 100`, `diffPixels === 0`, `meanAbsError === 0`) across all frames.
- `_cdp.mjs` / `_png.mjs`: Shared CDP client, WebGL2/WASM/rAF instrumentation, canonical phase contract, and pure-Node PNG decoder.

## Usage

```bash
OUT=/tmp/krunk-frame-parity-run
mkdir -p "$OUT/wasm" "$OUT/krunk"

# 1. Capture real Roblox WASM reference
node tools/krunk-frame-parity/capture_wasm.mjs --out "$OUT/wasm"

# 2. Capture KrunkNative candidate
node tools/krunk-frame-parity/capture_krunk.mjs --out "$OUT/krunk"

# 3. Diff boot phase traces (exits non-zero on any mismatch)
node tools/krunk-frame-parity/phase_trace.mjs "$OUT/wasm" "$OUT/krunk" --out "$OUT/phase_report.json"

# 4. Diff captured frames (exits non-zero on any pixel diff)
node tools/krunk-frame-parity/diff_frames.mjs "$OUT/wasm" "$OUT/krunk" --out "$OUT/frame_report.json"
```

Or run through the hard release gate:

```bash
scripts/krunk-release-gate.sh --report-dir /tmp/krunk-parity-gate --ref refs/heads/experimental/krunk
```

## See Also

- `docs/krunk-frame-parity.md`: Full boot phase contract, current RED baseline numbers, gap list, and release pass criteria.
- `docs/krunk-experimental-build.md`: Experimental build designation and release-gate policy.
- `docs/krunk-pexora-architecture.md`: Architectural mapping of Roblox/Pekora subsystems onto KrunkNative.
