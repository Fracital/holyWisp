#!/usr/bin/env node
/**
 * Pixel-level frame comparator for KrunkNative vs real Roblox WASM.
 *
 * Computes per-frame:
 *   - exactMatchPct (% of RGBA pixels strictly identical)
 *   - diffPixels (count of differing pixels)
 *   - meanAbsError (mean RGB absolute channel error in [0, 255])
 *   - ssim (8x8 windowed luminance SSIM in [-1, 1])
 *
 * Usage:
 *   node tools/krunk-frame-parity/diff_frames.mjs <ref-dir> <cand-dir> [--out <frame_report.json>]
 *
 * Exits 0 ONLY when every reference frame is present in candidate, dimensions match,
 * and every frame has 100% exact pixel match (diffPixels === 0, meanAbsError === 0).
 */

import fs from "node:fs";
import path from "node:path";
import { decodePngFile } from "./_png.mjs";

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
    console.error("Usage: node diff_frames.mjs <ref-dir> <cand-dir> [--out <report.json>]");
    process.exit(2);
  }
  return { refDir: pos[0], candDir: pos[1], out };
}

function loadManifest(dir) {
  const manifestPath = path.join(dir, "manifest.json");
  return JSON.parse(fs.readFileSync(manifestPath, "utf8"));
}

function computeSsim8x8(aData, bData, width, height) {
  const C1 = (0.01 * 255) ** 2;
  const C2 = (0.03 * 255) ** 2;
  const block = 8;
  let ssimSum = 0;
  let blocks = 0;

  for (let by = 0; by + block <= height; by += block) {
    for (let bx = 0; bx + block <= width; bx += block) {
      let sumA = 0;
      let sumB = 0;
      let sumA2 = 0;
      let sumB2 = 0;
      let sumAB = 0;
      const n = block * block;

      for (let dy = 0; dy < block; dy++) {
        let idx = ((by + dy) * width + bx) * 4;
        for (let dx = 0; dx < block; dx++) {
          const la = 0.299 * aData[idx] + 0.587 * aData[idx + 1] + 0.114 * aData[idx + 2];
          const lb = 0.299 * bData[idx] + 0.587 * bData[idx + 1] + 0.114 * bData[idx + 2];
          sumA += la;
          sumB += lb;
          sumA2 += la * la;
          sumB2 += lb * lb;
          sumAB += la * lb;
          idx += 4;
        }
      }

      const muA = sumA / n;
      const muB = sumB / n;
      const varA = Math.max(0, sumA2 / n - muA * muA);
      const varB = Math.max(0, sumB2 / n - muB * muB);
      const covAB = sumAB / n - muA * muB;

      const num = (2 * muA * muB + C1) * (2 * covAB + C2);
      const den = (muA * muA + muB * muB + C1) * (varA + varB + C2);
      ssimSum += den === 0 ? 1 : num / den;
      blocks += 1;
    }
  }
  return blocks > 0 ? ssimSum / blocks : 0;
}

function compareImages(refPath, candPath) {
  const ref = decodePngFile(refPath);
  const cand = decodePngFile(candPath);
  const totalPixels = ref.width * ref.height;

  if (ref.width !== cand.width || ref.height !== cand.height) {
    return {
      status: "dimension_mismatch",
      width: ref.width,
      height: ref.height,
      candWidth: cand.width,
      candHeight: cand.height,
      totalPixels,
      diffPixels: totalPixels,
      exactMatchPct: 0,
      meanAbsError: 255,
      ssim: 0,
    };
  }

  let exactPixels = 0;
  let absErrSum = 0;
  const a = ref.data;
  const b = cand.data;

  for (let i = 0; i < a.length; i += 4) {
    const dr = Math.abs(a[i] - b[i]);
    const dg = Math.abs(a[i + 1] - b[i + 1]);
    const db = Math.abs(a[i + 2] - b[i + 2]);
    const da = Math.abs(a[i + 3] - b[i + 3]);
    if (dr === 0 && dg === 0 && db === 0 && da === 0) {
      exactPixels += 1;
    }
    absErrSum += (dr + dg + db) / 3;
  }

  const diffPixels = totalPixels - exactPixels;
  const exactMatchPct = totalPixels > 0 ? (exactPixels / totalPixels) * 100 : 0;
  const meanAbsError = totalPixels > 0 ? absErrSum / totalPixels : 255;
  const ssim = computeSsim8x8(a, b, ref.width, ref.height);

  return {
    status: diffPixels === 0 ? "exact_match" : "pixel_mismatch",
    width: ref.width,
    height: ref.height,
    totalPixels,
    diffPixels,
    exactMatchPct: Math.round(exactMatchPct * 10000) / 10000,
    meanAbsError: Math.round(meanAbsError * 10000) / 10000,
    ssim: Math.round(ssim * 100000) / 100000,
  };
}

function main() {
  const { refDir, candDir, out } = parseArgs(process.argv.slice(2));
  const refManifest = loadManifest(refDir);
  const candManifest = loadManifest(candDir);

  const refFrames = Array.isArray(refManifest.frames) ? refManifest.frames : [];
  const candFrames = Array.isArray(candManifest.frames) ? candManifest.frames : [];
  const candByPhase = new Map(candFrames.map((f) => [f.phase || f.name, f]));
  const refPhaseSet = new Set(refFrames.map((f) => f.phase || f.name));

  const results = [];
  let sumExact = 0;
  let sumMae = 0;
  let sumSsim = 0;
  let missingCount = 0;
  let allExact = true;

  for (const rf of refFrames) {
    const key = rf.phase || rf.name;
    const refPath = path.join(refDir, rf.file);
    const cf = candByPhase.get(key);

    if (!cf || !cf.file || !fs.existsSync(path.join(candDir, cf.file))) {
      missingCount += 1;
      allExact = false;
      const totalPixels = (rf.width || 1280) * (rf.height || 720);
      results.push({
        name: rf.name || key,
        phase: key,
        status: "missing_candidate_frame",
        refFile: rf.file,
        candFile: null,
        width: rf.width || 1280,
        height: rf.height || 720,
        totalPixels,
        diffPixels: totalPixels,
        exactMatchPct: 0,
        meanAbsError: 255,
        ssim: 0,
      });
      sumMae += 255;
      continue;
    }

    const candPath = path.join(candDir, cf.file);
    const metrics = compareImages(refPath, candPath);
    if (metrics.diffPixels !== 0 || metrics.exactMatchPct < 100 || metrics.meanAbsError !== 0) {
      allExact = false;
    }
    sumExact += metrics.exactMatchPct;
    sumMae += metrics.meanAbsError;
    sumSsim += metrics.ssim;
    results.push({
      name: rf.name || key,
      phase: key,
      refFile: rf.file,
      candFile: cf.file,
      ...metrics,
    });
  }

  const extraCandFrames = candFrames
    .filter((cf) => !refPhaseSet.has(cf.phase || cf.name))
    .map((cf) => cf.phase || cf.name);

  const framesCompared = results.length;
  const exactMatchPct =
    framesCompared > 0 ? Math.round((sumExact / framesCompared) * 10000) / 10000 : 0;
  const meanAbsError =
    framesCompared > 0 ? Math.round((sumMae / framesCompared) * 10000) / 10000 : 255;
  const ssim =
    framesCompared > 0 ? Math.round((sumSsim / framesCompared) * 100000) / 100000 : 0;

  const pass =
    framesCompared > 0 &&
    missingCount === 0 &&
    extraCandFrames.length === 0 &&
    allExact &&
    exactMatchPct === 100 &&
    meanAbsError === 0;

  const report = {
    pass,
    framesCompared,
    missingCandidateFrames: missingCount,
    extraCandidateFrames: extraCandFrames,
    exactMatchPct,
    meanAbsError,
    ssim,
    frames: results,
  };

  if (out) {
    fs.mkdirSync(path.dirname(path.resolve(out)), { recursive: true });
    fs.writeFileSync(out, JSON.stringify(report, null, 2) + "\n");
  }

  console.log("=== FRAME PIXEL DIFF ===");
  for (const r of results) {
    console.log(
      `  [${r.phase.padEnd(16)}] ${r.status.padEnd(24)} exact=${String(r.exactMatchPct).padStart(7)}%  MAE=${String(r.meanAbsError).padStart(7)}  SSIM=${String(r.ssim).padStart(7)}  diffPx=${r.diffPixels}/${r.totalPixels}`
    );
  }
  console.log(
    `Aggregate (${framesCompared} frames): exactMatchPct=${exactMatchPct}%  meanAbsError=${meanAbsError}  SSIM=${ssim}  missing=${missingCount}`
  );
  console.log(`Verdict: ${pass ? "PASS" : "FAIL (RED)"}`);

  process.exit(pass ? 0 : 1);
}

main();
