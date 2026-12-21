#!/usr/bin/env bash
# Hard release-block gate for the experimental KrunkNative-based Roblox rewrite.
#
# Policy:
#   - Refuses to publish unless the frame-parity harness in tools/krunk-frame-parity/
#     runs cleanly and proves 100% parity:
#       1. All boot phases present, in exact order, with no missing/misordered/extra phases.
#       2. All captured frames pixel-exact (100% exact pixel match, 0 mean abs error).
#   - Refuses to run on protected/stable refs (master, main, latest, or non-experimental
#     release tags).
#   - Has NO bypass or --force switch. Any missing script, missing report, empty capture,
#     or parity mismatch exits non-zero with a clear reason.
#
# Usage:
#   scripts/krunk-release-gate.sh [--report-dir <dir>] [--ref <git-ref>]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
HARNESS_DIR="$REPO_ROOT/tools/krunk-frame-parity"
VERSION_SCRIPT="$SCRIPT_DIR/krunk-experimental-version.sh"

REPORT_DIR="${KRUNK_PARITY_REPORT_DIR:-}"
TARGET_REF="${GITHUB_REF:-}"
CLEANUP_REPORT_DIR=0

block() {
  echo "RELEASE GATE: BLOCKED — $*" >&2
  exit 1
}

while [ $# -gt 0 ]; do
  case "$1" in
    --report-dir)
      if [ $# -lt 2 ] || [ -z "${2:-}" ]; then
        echo "error: --report-dir requires a directory path" >&2
        exit 2
      fi
      REPORT_DIR="$2"
      shift 2
      ;;
    --ref)
      if [ $# -lt 2 ] || [ -z "${2:-}" ]; then
        echo "error: --ref requires a git ref" >&2
        exit 2
      fi
      TARGET_REF="$2"
      shift 2
      ;;
    -h|--help)
      cat <<'EOF'
Usage: scripts/krunk-release-gate.sh [--report-dir <dir>] [--ref <git-ref>]

Runs the frame-parity harness (tools/krunk-frame-parity/) and refuses to publish
unless 100% boot-phase and pixel-exact frame parity is achieved.
EOF
      exit 0
      ;;
    *)
      echo "error: unknown argument: $1" >&2
      exit 2
      ;;
  esac
done

# 1. Verify experimental version designation.
if [ ! -x "$VERSION_SCRIPT" ] && [ ! -f "$VERSION_SCRIPT" ]; then
  block "missing version script at $VERSION_SCRIPT"
fi
EXP_VERSION="$(bash "$VERSION_SCRIPT")" || block "failed to compute experimental version"
if ! printf '%s' "$EXP_VERSION" | grep -Eq '^0\.0\.0-experimental\.[0-9a-f]{7}$'; then
  block "invalid experimental version '$EXP_VERSION' (expected 0.0.0-experimental.<7-char-sha>)"
fi

# 2. Enforce experimental channel isolation when a ref is known.
if [ -n "$TARGET_REF" ]; then
  case "$TARGET_REF" in
    refs/heads/master|refs/heads/main|master|main|latest|refs/tags/latest)
      block "ref '$TARGET_REF' is a protected release channel; experimental builds may never publish there"
      ;;
    refs/heads/experimental/*|refs/tags/v0.0.0-experimental.*)
      ;;
    refs/tags/*)
      block "tag '$TARGET_REF' is not an experimental tag (must match refs/tags/v0.0.0-experimental.*)"
      ;;
    *)
      block "ref '$TARGET_REF' is not an allowed experimental branch/tag (expected refs/heads/experimental/* or refs/tags/v0.0.0-experimental.*)"
      ;;
  esac
fi

# 3. Verify Node.js and harness files are present.
if ! command -v node >/dev/null 2>&1; then
  block "node is not installed; cannot run frame-parity harness"
fi

if [ ! -d "$HARNESS_DIR" ]; then
  block "frame-parity harness directory missing: $HARNESS_DIR"
fi

required_scripts=(
  "capture_wasm.mjs"
  "capture_krunk.mjs"
  "phase_trace.mjs"
  "diff_frames.mjs"
)
for f in "${required_scripts[@]}"; do
  if [ ! -f "$HARNESS_DIR/$f" ]; then
    block "frame-parity harness script missing: $HARNESS_DIR/$f"
  fi
done

# 4. Prepare report directory.
if [ -z "$REPORT_DIR" ]; then
  REPORT_DIR="$(mktemp -d "${TMPDIR:-/tmp}/krunk-parity-gate.XXXXXX")"
  CLEANUP_REPORT_DIR=1
else
  mkdir -p "$REPORT_DIR"
fi

cleanup() {
  if [ "$CLEANUP_REPORT_DIR" -eq 1 ] && [ -n "$REPORT_DIR" ] && [ -d "$REPORT_DIR" ]; then
    rm -rf "$REPORT_DIR"
  fi
}
trap cleanup EXIT

WASM_DIR="$REPORT_DIR/wasm"
KRUNK_DIR="$REPORT_DIR/krunk"
PHASE_REPORT="$REPORT_DIR/phase_report.json"
FRAME_REPORT="$REPORT_DIR/frame_report.json"
mkdir -p "$WASM_DIR" "$KRUNK_DIR"

echo "RELEASE GATE: evaluating $EXP_VERSION"
echo "RELEASE GATE: harness=$HARNESS_DIR report_dir=$REPORT_DIR"

# 5. Execute the parity harness (either unified runner if present, or the 4 scripts).
if [ -f "$HARNESS_DIR/run_parity.mjs" ]; then
  if ! node "$HARNESS_DIR/run_parity.mjs" --out "$REPORT_DIR"; then
    block "frame-parity runner ($HARNESS_DIR/run_parity.mjs) exited non-zero"
  fi
elif [ -f "$HARNESS_DIR/run.mjs" ]; then
  if ! node "$HARNESS_DIR/run.mjs" --out "$REPORT_DIR"; then
    block "frame-parity runner ($HARNESS_DIR/run.mjs) exited non-zero"
  fi
else
  echo "RELEASE GATE: [1/4] capturing reference Roblox WASM..."
  if ! node "$HARNESS_DIR/capture_wasm.mjs" --out "$WASM_DIR"; then
    block "reference WASM capture (capture_wasm.mjs) failed"
  fi

  echo "RELEASE GATE: [2/4] capturing experimental KrunkNative renderer..."
  if ! node "$HARNESS_DIR/capture_krunk.mjs" --out "$KRUNK_DIR"; then
    block "KrunkNative capture (capture_krunk.mjs) failed"
  fi

  echo "RELEASE GATE: [3/4] diffing boot phase traces..."
  if ! node "$HARNESS_DIR/phase_trace.mjs" "$WASM_DIR" "$KRUNK_DIR" --out "$PHASE_REPORT"; then
    block "boot phase parity check (phase_trace.mjs) failed"
  fi

  echo "RELEASE GATE: [4/4] diffing captured frames..."
  if ! node "$HARNESS_DIR/diff_frames.mjs" "$WASM_DIR" "$KRUNK_DIR" --out "$FRAME_REPORT"; then
    block "frame pixel parity check (diff_frames.mjs) failed"
  fi
fi

# 6. Locate machine-readable reports (support canonical names emitted by the harness).
find_report() {
  local primary="$1"
  shift
  if [ -s "$primary" ]; then
    printf '%s\n' "$primary"
    return 0
  fi
  local candidate
  for candidate in "$@"; do
    if [ -s "$REPORT_DIR/$candidate" ]; then
      printf '%s\n' "$REPORT_DIR/$candidate"
      return 0
    fi
  done
  return 1
}

PHASE_JSON="$(find_report "$PHASE_REPORT" "phase-trace.json" "phase_trace.json" "phases.json" "summary.json" || true)"
FRAME_JSON="$(find_report "$FRAME_REPORT" "frame-diff.json" "diff_frames.json" "frames.json" "summary.json" || true)"

if [ -z "$PHASE_JSON" ]; then
  block "missing boot-phase parity report in $REPORT_DIR (expected phase_report.json)"
fi
if [ -z "$FRAME_JSON" ]; then
  block "missing frame-diff parity report in $REPORT_DIR (expected frame_report.json)"
fi

# 7. Strictly verify 100% boot phase parity and 100% pixel-exact frame parity.
if ! node - "$PHASE_JSON" "$FRAME_JSON" <<'NODE'
const fs = require('node:fs');

const [phasePath, framePath] = process.argv.slice(2);

function fail(msg) {
  console.error(`RELEASE GATE: BLOCKED — ${msg}`);
  process.exit(1);
}

function readJson(filePath, label) {
  try {
    return JSON.parse(fs.readFileSync(filePath, 'utf8'));
  } catch (err) {
    fail(`invalid ${label} JSON at ${filePath}: ${err.message}`);
  }
}

const phaseData = readJson(phasePath, 'phase report');
const frameData = readJson(framePath, 'frame report');

const phase = phaseData.phaseTrace || phaseData.phases || phaseData;
const frame = frameData.frameDiff || frameData.frameParity || frameData;

// Boot phase invariants:
// - explicit pass === true (if present, must be strictly true; never allow false)
// - non-zero reference phases verified
// - zero missing, zero misordered, zero extra phases
if (phase.pass === false || phase.passed === false || phase.ok === false) {
  fail(`boot phase report indicates failure (${phasePath})`);
}
const missing = Array.isArray(phase.missing) ? phase.missing : [];
const misordered = Array.isArray(phase.misordered) ? phase.misordered : [];
const extra = Array.isArray(phase.extra) ? phase.extra : [];
const refPhaseCount =
  typeof phase.referenceCount === 'number'
    ? phase.referenceCount
    : Array.isArray(phase.reference)
      ? phase.reference.length
      : typeof phase.matchedCount === 'number'
        ? phase.matchedCount
        : typeof phase.matched === 'number'
          ? phase.matched
          : 0;

if (refPhaseCount <= 0) {
  fail(`boot phase report verified 0 reference phases (${phasePath})`);
}
if (missing.length > 0) {
  fail(`boot phase parity failed: ${missing.length} missing phase(s): ${missing.join(', ')}`);
}
if (misordered.length > 0) {
  fail(`boot phase parity failed: ${misordered.length} misordered phase(s)`);
}
if (extra.length > 0) {
  fail(`boot phase parity failed: ${extra.length} unexpected extra phase(s)`);
}
if (phase.pass !== true && phase.passed !== true && phase.ok !== true) {
  fail(`boot phase report missing explicit pass=true verdict (${phasePath})`);
}

// Frame pixel invariants:
// - explicit pass === true
// - non-zero frames compared
// - every frame 100% exact pixel match (0 diff pixels, 0 mean abs error)
if (frame.pass === false || frame.passed === false || frame.ok === false) {
  fail(`frame parity report indicates failure (${framePath})`);
}
const frames = Array.isArray(frame.frames) ? frame.frames : [];
const comparedCount =
  typeof frame.framesCompared === 'number' ? frame.framesCompared : frames.length;

if (comparedCount <= 0) {
  fail(`frame parity report compared 0 frames (${framePath})`);
}

for (let i = 0; i < frames.length; i += 1) {
  const entry = frames[i];
  const name = entry.name || entry.phase || `frame[${i}]`;
  const exactPct =
    typeof entry.exactMatchPct === 'number'
      ? entry.exactMatchPct
      : typeof entry.exact_match_pct === 'number'
        ? entry.exact_match_pct
        : null;
  const mae =
    typeof entry.meanAbsError === 'number'
      ? entry.meanAbsError
      : typeof entry.mean_abs_error === 'number'
        ? entry.mean_abs_error
        : null;
  const diffPixels =
    typeof entry.diffPixels === 'number'
      ? entry.diffPixels
      : typeof entry.diff_pixels === 'number'
        ? entry.diff_pixels
        : null;

  if (exactPct === null || exactPct < 100) {
    fail(`frame '${name}' is not pixel-exact (exactMatchPct=${exactPct})`);
  }
  if (mae !== null && mae !== 0) {
    fail(`frame '${name}' has non-zero meanAbsError=${mae}`);
  }
  if (diffPixels !== null && diffPixels !== 0) {
    fail(`frame '${name}' has ${diffPixels} differing pixel(s)`);
  }
}

if (
  typeof frame.exactMatchPct === 'number' &&
  frame.exactMatchPct < 100
) {
  fail(`aggregate frame parity is ${frame.exactMatchPct}% (100% required)`);
}
if (frame.pass !== true && frame.passed !== true && frame.ok !== true) {
  fail(`frame parity report missing explicit pass=true verdict (${framePath})`);
}

console.log(
  `RELEASE GATE: verified ${refPhaseCount} ordered boot phases and ${comparedCount} pixel-exact frames`,
);
NODE
then
  exit 1
fi

echo "RELEASE GATE: PASS ($EXP_VERSION)"
