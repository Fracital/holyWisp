# KrunkNative Frame-Parity Harness & Release Gate Specification

This document defines the **boot phase contract**, **frame-parity harness** (`tools/krunk-frame-parity/`), **current RED baseline**, **subsystem gap list**, and **hard release pass criteria** for the experimental KrunkNative-based Roblox client.

No experimental KrunkNative build may be promoted or released until `scripts/krunk-release-gate.sh` exits `0` with 100% ordered boot-phase parity and 100% pixel-exact frame parity against the real Roblox WASM reference.

---

## 1. Canonical Boot Phase Contract

Every candidate build MUST emit the following **9 canonical boot phases** in **exact order**, with zero missing, zero misordered, and zero extra phases:

| # | Phase ID | Boundary Definition | Pekora/Architecture Alignment (`docs/krunk-pexora-architecture.md`) |
| --- | --- | --- | --- |
| 1 | `loader_init` | Host config (`window.robloxWasmHostConfig`), tab lock, and loader scripts (`WasmLoader.js` + `WasmPlayer.js`) initialized. | `boot:host_config`, `boot:session_lock`, `boot:settings_fflags`, `boot:auth_session` |
| 2 | `wasm_compile` | Engine WASM module fetched and compiled (`WebAssembly.compileStreaming` / `WebAssembly.compile` -> valid module). | Engine WASM compilation |
| 3 | `vfs_mount` | Virtual filesystem mounted (`rbx_fs_set_base_url`, `WebClient.metadata.json` asset registry, `appStorage.json`). | `boot:vfs_mount` |
| 4 | `patch_mount` | OTA patch bundle (`InExperience_fcache.rbxm` / `UniversalApp.rbxm`, `<roblox!` binary header) mounted under `PatchRoot/`. | `boot:ui_shell_ready` (patch layer) |
| 5 | `luau_module_load` | Luau VM initialized and `CorePackages` / `CoreScripts` (`StarterScript`, `LoadingScript`) loaded. | `boot:ui_shell_ready` (Luau layer) |
| 6 | `world_load` | Experience room created & joined (`POST /rcc/rooms` + room WS / `wt-relay` + `.rbxl` / `schema.json` / `template.replay` replication). | `boot:join_negotiate`, `boot:transport_connected`, `boot:datamodel_replicated` |
| 7 | `first_frame` | First `requestAnimationFrame` swap-chain presentation on the `1280x720` (`deviceScaleFactor=1`) viewport. | `boot:gfx_context` / frame #1 |
| 8 | `first_render` | First non-trivial WebGL2 render pass (`drawArrays`/`drawElements` draw call count > 0). | 3D scene first draw |
| 9 | `input_ready` | Loading overlay dismissed; audio/keyboard/pointer input loop active and interactive. | `boot:audio_input_ready`, `boot:first_frame_interactive` |

---

## 2. Harness Architecture & Usage

All scripts live in `tools/krunk-frame-parity/` and use **zero external npm dependencies** (Node.js >= 22 built-in `fetch`, `WebSocket`, `node:zlib`, plus headless Chrome CDP on `127.0.0.1:9222`).

| Script | Role | Exit Code |
| --- | --- | --- |
| `capture_wasm.mjs` | Opens a fresh CDP tab (`1280x720`, closed on exit), creates a live room via `POST https://roblox.fracit.al/rcc/rooms`, probes staged CDN assets under `/stomp/up/cdn/`, records boot phases, WebGL2 renderer info, draw call counts, and PNG frames into `<out>/manifest.json`. | `0` on capture complete; non-zero on CDP/network failure |
| `capture_krunk.mjs` | Inspects `/home/dev/src/KrunkNative/` (`dist/web/`, `cmake-build-web/`, `build-sdk-wasm/`), serves the runnable bundle over an ephemeral `127.0.0.1:0` HTTP server with COOP/COEP headers, captures real boot phases, WebGL2 stats, PNG frames, and honest gap inventory in a fresh CDP tab (closed on exit). | `0` on capture complete |
| `phase_trace.mjs` | Diffs candidate vs reference boot phase lists and reports `missing`, `misordered`, `extra`, and per-phase timing deltas to `--out <phase_report.json>`. | `0` ONLY on 100% exact ordered match; `1` otherwise |
| `diff_frames.mjs` | Pure-Node PNG decoder + pixel comparator computing `exactMatchPct`, `diffPixels`, `meanAbsError` (0..255), and 8x8 windowed luminance `ssim` per frame and in aggregate to `--out <frame_report.json>`. | `0` ONLY on 100% pixel-exact match across all frames; `1` otherwise |

### Running Locally

```bash
OUT=/tmp/krunk-frame-parity-run
mkdir -p "$OUT/wasm" "$OUT/krunk"

node tools/krunk-frame-parity/capture_wasm.mjs --out "$OUT/wasm"
node tools/krunk-frame-parity/capture_krunk.mjs --out "$OUT/krunk"
node tools/krunk-frame-parity/phase_trace.mjs "$OUT/wasm" "$OUT/krunk" --out "$OUT/phase_report.json"
node tools/krunk-frame-parity/diff_frames.mjs "$OUT/wasm" "$OUT/krunk" --out "$OUT/frame_report.json"
```

### Running via the Hard Release Gate

```bash
scripts/krunk-release-gate.sh --report-dir /tmp/krunk-parity-gate --ref refs/heads/experimental/krunk
```

---

## 3. Current RED Baseline (Measured Output)

Captured on `2026-12-20` against live `https://roblox.fracit.al` (`place=Baseplate`, `placeId=1818`, Chrome `158.0.8127.42` headless CDP on `127.0.0.1:9222`, viewport `1280x720`) and `/home/dev/src/KrunkNative/dist/web/` (`client.wasm` `4,969,541` B, `client.js` `273,192` B):

### Live Asset Verification (`https://roblox.fracit.al/stomp/up/cdn/`)
- `WebClient.wasm`: `200 OK` (`101,275,588` B, `application/wasm`) — **note:** V8 `WebAssembly.compileStreaming` rejected function `#153355` at offset `+87895895` (`invalid local index: 15`) on the staged patched binary, so `wasm_compile`, `vfs_mount`, and `luau_module_load` did not complete on the reference capture (recorded honestly in `wasmCompileDiagnostics`).
- `WasmLoader.js`: `200 OK` (`9,823` B)
- `WasmPlayer.js`: `200 OK` (`76,099` B)
- `InExperience_fcache.rbxm`: `200 OK` (`14,329,926` B, valid `<roblox!` binary header)
- `schema.json` & `template.replay`: `403 Forbidden` on public CDN (loaded server-side by `rcc_rooms` from `data_dir`)
- `POST /rcc/rooms` (`{"place":"Baseplate"}`): `201 Created`

### Boot Phase Trace Diff (`phase_trace.mjs` -> exit `1`, **RED**)
- **Reference (`roblox-wasm-reference`)**: `6` phases captured: `[loader_init, patch_mount, world_load, first_frame, first_render, input_ready]`
- **Candidate (`krunknative-experimental`)**: `4` phases captured: `[loader_init, wasm_compile, first_frame, input_ready]`
- **Matched**: `3/6` (`loader_init`, `first_frame`, `input_ready`)
- **Missing**: `3` (`patch_mount`, `world_load`, `first_render`) — plus `vfs_mount` and `luau_module_load` are absent from the canonical 9-phase contract
- **Misordered**: `0`
- **Extra**: `1` (`wasm_compile` succeeded on KrunkNative's 4.9 MB `client.wasm` while failing on staged `WebClient.wasm`)

### WebGL2 & Draw Call Telemetry
- **Reference**: `webgl2` | `ANGLE (Google, Vulkan 1.3.0 (SwiftShader Device (Subzero) (0x0000C0DE)), SwiftShader driver)` | `drawCallsTotal = 3` (`1` draw call/frame)
- **Candidate (KrunkNative `dist/web`)**: `webgl2` | same SwiftShader renderer | `drawCallsTotal = 0` (menu DOM active, no 3D Roblox world rendered)

### Frame Pixel Diff (`diff_frames.mjs` -> exit `1`, **RED**)

| Phase Frame | Status | Exact Match % | Mean Abs Error (0..255) | SSIM (8x8) | Differing Pixels |
| --- | --- | ---: | ---: | ---: | ---: |
| `loader_init` | `pixel_mismatch` | `0.0584%` | `26.5950` | `0.70631` | `921,062 / 921,600` |
| `patch_mount` | `missing_candidate_frame` | `0.0000%` | `255.0000` | `0.00000` | `921,600 / 921,600` |
| `world_load` | `missing_candidate_frame` | `0.0000%` | `255.0000` | `0.00000` | `921,600 / 921,600` |
| `first_frame` | `pixel_mismatch` | `0.0583%` | `62.5552` | `0.56366` | `921,063 / 921,600` |
| `first_render` | `missing_candidate_frame` | `0.0000%` | `255.0000` | `0.00000` | `921,600 / 921,600` |
| `input_ready` | `pixel_mismatch` | `0.0583%` | `38.6244` | `0.62307` | `921,063 / 921,600` |
| **Aggregate (6 frames)** | **FAIL (RED)** | **`0.0292%`** | **`148.7958`** | **`0.31551`** | **`3` missing frames** |

---

## 4. Current Parity Gap List

1. **Roblox VFS & Asset Protocol**: KrunkNative has no `rbx_fs_register_asset` / `WebClient.metadata.json` / `rbxasset://` / `rbxassetid://` VFS mounter or `appStorage.json` bootstrap.
2. **RBXM / RBXL Binary Loader**: No Zstd-compressed binary RBXM/RBXL parser for `InExperience_fcache.rbxm`, `UniversalApp.rbxm`, or `.rbxl` places.
3. **Luau VM & CoreScripts**: KrunkNative runs KrunkScript, not Luau; `CorePackages` and `CoreScripts` (`StarterScript`, `LoadingScript`, `RobloxGui`) cannot execute.
4. **RCC / `wt-relay` World Replication**: KrunkNative speaks `knet` (Krunker FPS protocol), not `POST /rcc/rooms` + `wt-relay` + `schema.json` + `template.replay` + `ba 16 04` DataModel replication.
5. **Roblox Scene / PBR / Lighting / UI Renderer**: KrunkNative renders its own FPS menu/DOM and shaders rather than Roblox `DataModel`/`BasePart`/`Sky`/`ScreenGui`/`UDim2` frames.
6. **Staged Reference `WebClient.wasm` Binary Integrity**: The staged `edge:/var/www/roblox/` `WebClient.wasm` fails V8 bytecode validation at function `#153355` (`invalid local index: 15 @+87895895`); restoring an uncorrupted `WebClient.wasm` (e.g. `WebClient.wasm.orig`) is required so the reference itself reaches all 9/9 canonical phases natively.

---

## 5. Pass Criteria Required Before Any Release

`scripts/krunk-release-gate.sh` will exit `0` (GREEN) ONLY when ALL of the following hold simultaneously:

1. **Reference completeness**: `capture_wasm.mjs` captures all **9/9** canonical phases and their deterministic `1280x720` PNG frames with WebGL2 draw calls > 0.
2. **Boot phase parity (`phase_report.json`)**:
   - `pass === true`
   - `referenceCount === 9` and `matchedCount === 9`
   - `missing.length === 0`, `misordered.length === 0`, `extra.length === 0`, `canonicalMissingInCand.length === 0`
3. **Frame pixel parity (`frame_report.json`)**:
   - `pass === true`
   - `framesCompared > 0`, `missingCandidateFrames === 0`, `extraCandidateFrames.length === 0`
   - Every frame has `exactMatchPct === 100`, `diffPixels === 0`, `meanAbsError === 0`, `ssim === 1`
4. **Channel isolation**: Run only on `refs/heads/experimental/*` or `refs/tags/v0.0.0-experimental.*` (never `master`, `main`, or `latest`).
