# KrunkNative Experimental Build & Release Gate

This document defines the experimental designation, opt-in policy, and hard
release-block gate for the ground-up KrunkNative-based Roblox client rewrite.

## 1. Release Policy

1. **Default production stays untouched.** `https://roblox.fracit.al` serves the
   known-good real Roblox WASM player by default. The experimental KrunkNative
   path is strictly opt-in behind the experimental flag.
2. **Experimental version designation.** Every experimental build is stamped
   with:
   ```text
   0.0.0-experimental.<short-sha>
   ```
   produced by `scripts/krunk-experimental-version.sh` (7-character lowercase
   hex commit SHA). The `0.0.0-experimental.*` prerelease prefix guarantees it
   sorts below every real release version.
3. **Isolated CI & artifact channel.** `.github/workflows/krunk-experimental.yml`
   runs **only** on `experimental/krunk*` branches and `v0.0.0-experimental.*`
   tags:
   - Never runs on `master`, `main`, `latest`, or any stable `v*` release tag.
   - Never publishes to npm (`latest` or `nightly`).
   - Never creates or updates a GitHub Release.
   - Uploads only to an isolated workflow artifact named
     `krunk-experimental-0.0.0-experimental.<short-sha>` (14-day retention), and
     only after the release gate passes.

## 2. Opting In and Out

The web client exposes the experimental state via
`tools/roblox-astro/src/lib/experimental.ts`:

- **Runtime flag:** `window.__ROBLOX_EXPERIMENTAL__` (`boolean`, `false` by
  default) and `window.__ROBLOX_EXPERIMENTAL_CONFIG__` (`{ enabled, version,
  channel, source }`).
- **DOM attribute:** `document.documentElement.dataset.experimental` (`"1"` when
  enabled, `"0"` when standard).
- **In-UI banner:** Rendered by `tools/roblox-astro/src/layouts/Shell.astro`
  only when the flag is active. Hidden by default so standard users see zero
  visual change. Displays a plain-language preview notice and a **Switch to
  standard** button.

### How to opt in

| Method | Effect |
| --- | --- |
| Visit `?experimental=1` | Enables the experimental flag and persists opt-in in `localStorage` (`rbx-experimental-player=1`). |
| Visit `?experimental=0` | Disables the experimental flag and clears the saved opt-in. |
| Click **Switch to standard** in the banner | Clears opt-in, removes `?experimental`, and reloads the standard player. |
| Build with `PUBLIC_ROBLOX_EXPERIMENTAL=1` and `PUBLIC_ROBLOX_EXPERIMENTAL_VERSION=$(bash scripts/krunk-experimental-version.sh)` | Produces an isolated experimental web bundle with the banner active by default. |

## 3. Release-Block Gate (`scripts/krunk-release-gate.sh`)

`scripts/krunk-release-gate.sh` is the hard gate that blocks experimental
publishing until the KrunkNative renderer reaches full parity with the real
Roblox WASM bundle.

There is **no bypass flag** (`--force` / `--skip-parity` do not exist).

### What the gate checks

1. **Version & ref isolation:**
   - Computes `0.0.0-experimental.<short-sha>` via
     `scripts/krunk-experimental-version.sh`.
   - Rejects `master`, `main`, `latest`, and any non-experimental tag.
2. **Harness presence:**
   - Requires `tools/krunk-frame-parity/` with `capture_wasm.mjs`,
     `capture_krunk.mjs`, `phase_trace.mjs`, and `diff_frames.mjs`.
3. **Harness execution:**
   - Runs the reference WASM capture, the KrunkNative capture, the boot phase
     trace diff, and the frame pixel diff. Any non-zero exit blocks release.
4. **Boot phase parity (100%):**
   - Requires a non-empty phase report with `pass === true`, at least 1
     verified reference phase, `missing.length === 0`,
     `misordered.length === 0`, and `extra.length === 0`.
5. **Frame pixel parity (100%):**
   - Requires a non-empty frame report with `pass === true`, at least 1
     compared frame, and every frame reporting `exactMatchPct === 100`,
     `meanAbsError === 0`, and `diffPixels === 0`.

### Failure modes

The gate exits non-zero with `RELEASE GATE: BLOCKED — <reason>` on any of:

- Running against a protected or non-experimental git ref.
- Missing `tools/krunk-frame-parity/` or any of its four scripts.
- Missing or empty `phase_report.json` / `frame_report.json`.
- Zero reference boot phases or zero compared frames.
- Any missing, misordered, or extra boot phase.
- Any frame below 100% pixel-exact match or with non-zero pixel error.

## 4. Promotion Criteria

Before the KrunkNative client can ever be promoted from experimental opt-in to
a default or release build, **all** of the following must be true:

1. `scripts/krunk-release-gate.sh` passes end-to-end with **100% boot phase
   parity** (all reference phases present and in exact order) and **100%
   pixel-exact frame parity** across all captured phase boundaries.
2. Web shell typecheck (`tsc --noEmit`) and production build (`astro build`)
   pass with zero errors.
3. No regressions in the standard WASM fallback path on
   `https://roblox.fracit.al`.
4. Explicit human review and sign-off in a dedicated promotion PR (never via
   the experimental workflow).
