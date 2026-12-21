#!/usr/bin/env node
/**
 * Boot phase trace comparator for KrunkNative vs real Roblox WASM.
 *
 * Usage:
 *   node tools/krunk-frame-parity/phase_trace.mjs <ref-dir> <cand-dir> [--out <phase_report.json>]
 *
 * Exits 0 ONLY when 100% of reference boot phases are present in exact order
 * with zero missing, zero misordered, and zero extra phases.
 */

import fs from "node:fs";
import path from "node:path";
import { CANONICAL_PHASES } from "./_cdp.mjs";

function parseArgs(argv) {
  const pos = [];
  let out = null;
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === "--out") {
      out = argv[++i];
    } else if (!argv[i].startsWith("-")) {
      pos.push(argv[i]);
    }
  }
  if (pos.length < 2) {
    console.error("Usage: node phase_trace.mjs <ref-dir> <cand-dir> [--out <report.json>]");
    process.exit(2);
  }
  return { refDir: pos[0], candDir: pos[1], out };
}

function loadManifest(dir) {
  const p = fs.statSync(dir).isDirectory() ? path.join(dir, "manifest.json") : dir;
  return JSON.parse(fs.readFileSync(p, "utf8"));
}

function main() {
  const { refDir, candDir, out } = parseArgs(process.argv.slice(2));
  const refManifest = loadManifest(refDir);
  const candManifest = loadManifest(candDir);

  const refPhases = Array.isArray(refManifest.phases) ? refManifest.phases : [];
  const candPhases = Array.isArray(candManifest.phases) ? candManifest.phases : [];

  const refNames = refPhases.map((p) => p.name);
  const candNames = candPhases.map((p) => p.name);
  const refSet = new Set(refNames);
  const candSet = new Set(candNames);

  // Compare candidate against the full canonical contract merged with reference
  const requiredOrder = refNames.length > 0 ? refNames : CANONICAL_PHASES;
  const missing = requiredOrder.filter((name) => !candSet.has(name));
  const extra = candNames.filter((name) => !refSet.has(name));

  // Check relative ordering of shared phases
  const sharedInRef = requiredOrder.filter((name) => candSet.has(name));
  const sharedInCand = candNames.filter((name) => refSet.has(name));
  const misordered = [];
  for (let i = 0; i < Math.min(sharedInRef.length, sharedInCand.length); i++) {
    if (sharedInRef[i] !== sharedInCand[i]) {
      misordered.push({
        index: i,
        expected: sharedInRef[i],
        actual: sharedInCand[i],
      });
    }
  }

  // Canonical coverage check on reference itself (for transparency)
  const canonicalMissingInRef = CANONICAL_PHASES.filter((name) => !refSet.has(name));
  const canonicalMissingInCand = CANONICAL_PHASES.filter((name) => !candSet.has(name));

  const refMap = new Map(refPhases.map((p) => [p.name, p]));
  const candMap = new Map(candPhases.map((p) => [p.name, p]));
  const timingDeltas = sharedInRef.map((name) => {
    const r = refMap.get(name);
    const c = candMap.get(name);
    return {
      name,
      refMs: r?.tMs ?? null,
      candMs: c?.tMs ?? null,
      deltaMs:
        typeof r?.tMs === "number" && typeof c?.tMs === "number"
          ? Math.round((c.tMs - r.tMs) * 100) / 100
          : null,
    };
  });

  const matchedCount = sharedInRef.length;
  const referenceCount = requiredOrder.length;
  const pass =
    referenceCount > 0 &&
    missing.length === 0 &&
    misordered.length === 0 &&
    extra.length === 0 &&
    canonicalMissingInCand.length === 0;

  const report = {
    pass,
    canonicalPhases: CANONICAL_PHASES,
    referenceTarget: refManifest.target || "reference",
    candidateTarget: candManifest.target || "candidate",
    referenceCount,
    candidateCount: candNames.length,
    matchedCount,
    reference: refPhases,
    candidate: candPhases,
    missing,
    misordered,
    extra,
    canonicalMissingInRef,
    canonicalMissingInCand,
    timingDeltas,
    candidateGaps: Array.isArray(candManifest.gaps) ? candManifest.gaps : [],
  };

  if (out) {
    fs.mkdirSync(path.dirname(path.resolve(out)), { recursive: true });
    fs.writeFileSync(out, JSON.stringify(report, null, 2) + "\n");
  }

  console.log("=== BOOT PHASE TRACE DIFF ===");
  console.log(`Reference (${report.referenceTarget}): ${referenceCount} phases -> [${refNames.join(", ")}]`);
  console.log(`Candidate (${report.candidateTarget}): ${candNames.length} phases -> [${candNames.join(", ")}]`);
  console.log(`Matched:    ${matchedCount}/${referenceCount}`);
  console.log(`Missing:    ${missing.length} ${missing.length ? `[${missing.join(", ")}]` : ""}`);
  console.log(`Misordered: ${misordered.length}`);
  console.log(`Extra:      ${extra.length} ${extra.length ? `[${extra.join(", ")}]` : ""}`);
  console.log(`Verdict:    ${pass ? "PASS" : "FAIL (RED)"}`);

  process.exit(pass ? 0 : 1);
}

main();
