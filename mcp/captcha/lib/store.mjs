/**
 * Privacy guard, in-memory audit store, export rate limiter, and non-web-servable
 * PNG sheet writer for the holyWisp captcha conveyor MCP server.
 *
 * PRIVACY INVARIANT:
 * - Never reads captcha corpus files off disk.
 * - Never stores or returns answer sets, solution hashes, tile seeds, or
 *   enumerable corpus paths/URLs in any tool response.
 * - Human review sheets are written ONLY to a private 0700 temp directory
 *   under os.tmpdir() with 0600 file permissions (never web-servable).
 */
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import zlib from "node:zlib";

export const KNOWN_TILE_CLASSES = Object.freeze([
  "circle",
  "ring",
  "square",
  "triangle",
  "cross",
  "arc",
  "bar",
  "dot",
]);

/**
 * Keys that MUST NEVER appear in any captcha MCP tool response.
 * Checked recursively (case-insensitively and normalized) before every return.
 */
export const FORBIDDEN_RESPONSE_KEYS = Object.freeze(
  new Set([
    "answer",
    "answers",
    "answerset",
    "answer_set",
    "solution",
    "solutions",
    "solutionhash",
    "solution_hash",
    "matchingindices",
    "matching_indices",
    "correctindices",
    "correct_indices",
    "groundtruth",
    "ground_truth",
    "seed",
    "tileseed",
    "tile_seed",
    "rngseed",
    "rng_seed",
    "corpusseed",
    "corpus_seed",
    "hw_captcha_seed",
    "corpuspath",
    "corpus_path",
    "tilepath",
    "tile_path",
    "tileurl",
    "tile_url",
    "corpusurl",
    "corpus_url",
    "filepath",
    "file_path",
  ]),
);

/**
 * Additional keys forbidden specifically in challenge responses so tile ground-truth
 * labels cannot leak to a solver.
 */
export const CHALLENGE_FORBIDDEN_KEYS = Object.freeze(
  new Set([
    "tilelabels",
    "tile_labels",
    "labels",
    "tileclasses",
    "tile_classes",
    "classes",
    "matches",
    "targetindex",
    "target_index",
    "targetindices",
    "target_indices",
    "expectedanswer",
    "expected_answer",
    "expectedanswers",
    "expected_answers",
    "sequence",
  ]),
);

const WEB_SERVABLE_PREFIXES = [
  "/var/www",
  "/srv/www",
  "/srv/http",
  "/usr/share/nginx",
  "/etc/holywisp",
  "/opt/cloaks-fracital",
];

function normalizeKey(key) {
  return String(key).toLowerCase().replace(/[^a-z0-9_]/g, "");
}

/**
 * Recursively strip forbidden keys from an untrusted/upstream payload.
 */
export function stripForbiddenKeys(value, { extraForbidden = null } = {}) {
  if (value === null || value === undefined || typeof value !== "object") {
    return value;
  }
  if (Array.isArray(value)) {
    return value.map((item) => stripForbiddenKeys(item, { extraForbidden }));
  }
  const out = {};
  for (const [k, v] of Object.entries(value)) {
    const norm = normalizeKey(k);
    if (FORBIDDEN_RESPONSE_KEYS.has(norm)) continue;
    if (extraForbidden && extraForbidden.has(norm)) continue;
    out[k] = stripForbiddenKeys(v, { extraForbidden });
  }
  return out;
}

/**
 * Recursively scan a response object and throw if any forbidden privacy key or
 * forbidden seed substring leaked into the response.
 */
export function assertPrivacyInvariant(toolName, payload, { extraForbidden = null, forbiddenValues = [] } = {}) {
  const violations = [];

  function walk(node, trail) {
    if (node === null || node === undefined) return;
    if (typeof node === "string") {
      for (const secret of forbiddenValues) {
        if (secret && secret.length >= 6 && node.includes(secret)) {
          violations.push(`${trail}: leaked forbidden value`);
        }
      }
      return;
    }
    if (typeof node !== "object") return;
    if (Array.isArray(node)) {
      for (let i = 0; i < node.length; i += 1) {
        walk(node[i], `${trail}[${i}]`);
      }
      return;
    }
    for (const [k, v] of Object.entries(node)) {
      const norm = normalizeKey(k);
      const nextTrail = trail ? `${trail}.${k}` : k;
      if (FORBIDDEN_RESPONSE_KEYS.has(norm)) {
        violations.push(`${nextTrail}: forbidden key '${k}'`);
      } else if (extraForbidden && extraForbidden.has(norm)) {
        violations.push(`${nextTrail}: forbidden key '${k}' for ${toolName}`);
      } else {
        walk(v, nextTrail);
      }
    }
  }

  walk(payload, "");
  if (violations.length > 0) {
    throw new Error(`Privacy invariant violated in ${toolName}: ${violations.join("; ")}`);
  }
  return payload;
}

/**
 * Sliding-window rate limiter for human-review sheet exports so the eyeball
 * endpoint cannot be abused to scrape tiles.
 */
export class ExportRateLimiter {
  constructor({ maxRequests = 5, windowMs = 60_000, nowFn = () => Date.now() } = {}) {
    this.maxRequests = Math.max(1, Math.trunc(maxRequests));
    this.windowMs = Math.max(1000, Math.trunc(windowMs));
    this.nowFn = nowFn;
    this.timestamps = [];
  }

  checkAndConsume() {
    const now = this.nowFn();
    const cutoff = now - this.windowMs;
    this.timestamps = this.timestamps.filter((ts) => ts > cutoff);
    if (this.timestamps.length >= this.maxRequests) {
      const oldest = this.timestamps[0];
      const retryAfterMs = Math.max(1, oldest + this.windowMs - now);
      return {
        allowed: false,
        remaining: 0,
        limit: this.maxRequests,
        windowMs: this.windowMs,
        retryAfterMs,
      };
    }
    this.timestamps.push(now);
    return {
      allowed: true,
      remaining: Math.max(0, this.maxRequests - this.timestamps.length),
      limit: this.maxRequests,
      windowMs: this.windowMs,
      retryAfterMs: 0,
    };
  }

  reset() {
    this.timestamps = [];
  }
}

/**
 * In-memory, bounded telemetry store for captcha_audit.
 * Records ONLY aggregate metadata (class counts, difficulty buckets, challenge
 * expiry timestamps, pool depth samples) — NEVER answers, seeds, or tile bytes.
 */
export class CaptchaAuditStore {
  constructor({ maxSamples = 64, nowFn = () => Date.now() } = {}) {
    this.maxSamples = maxSamples;
    this.nowFn = nowFn;
    this.tilesPerClass = Object.fromEntries(KNOWN_TILE_CLASSES.map((c) => [c, 0]));
    this.difficultyDistribution = {};
    this.pendingChallenges = new Map(); // challengeId -> { family, difficulty, createdAt, expiresAt }
    this.statusSamples = []; // { ts, poolDepth, lowWatermark, rate, mode }
    this.poolItemTimestamps = []; // bounded timestamps of observed pool additions
  }

  recordGeneratedTiles(tiles = []) {
    const now = this.nowFn();
    for (const tile of tiles) {
      if (!tile || typeof tile !== "object") continue;
      const cls = typeof tile.class === "string" && tile.class ? tile.class : "unknown";
      this.tilesPerClass[cls] = (this.tilesPerClass[cls] || 0) + 1;
      const diffKey = String(tile.difficulty ?? "unknown");
      this.difficultyDistribution[diffKey] = (this.difficultyDistribution[diffKey] || 0) + 1;
      this.poolItemTimestamps.push(now);
    }
    if (this.poolItemTimestamps.length > 4096) {
      this.poolItemTimestamps.splice(0, this.poolItemTimestamps.length - 4096);
    }
  }

  recordChallengeCreated({ challengeId, family, difficulty, expiresAt }) {
    if (!challengeId) return;
    const now = this.nowFn();
    const expMs = typeof expiresAt === "number" ? expiresAt : Date.parse(expiresAt) || now + 120_000;
    this.pendingChallenges.set(String(challengeId), {
      family: family || "unknown",
      difficulty: difficulty ?? null,
      createdAt: now,
      expiresAt: expMs,
    });
    this.pruneExpiredChallenges();
  }

  recordChallengeResolved(challengeId) {
    if (!challengeId) return;
    this.pendingChallenges.delete(String(challengeId));
  }

  recordStatusSample(status) {
    if (!status || typeof status !== "object") return;
    this.statusSamples.push({
      ts: this.nowFn(),
      poolDepth: Number(status.poolDepth ?? 0),
      lowWatermark: Number(status.watermarks?.low ?? 0),
      rate: Number(status.rate ?? 0),
      mode: String(status.mode ?? "unknown"),
    });
    if (this.statusSamples.length > this.maxSamples) {
      this.statusSamples.splice(0, this.statusSamples.length - this.maxSamples);
    }
  }

  pruneExpiredChallenges() {
    const now = this.nowFn();
    for (const [id, rec] of this.pendingChallenges.entries()) {
      if (rec.expiresAt <= now) {
        this.pendingChallenges.delete(id);
      }
    }
  }

  computePoolAgeDistribution() {
    const now = this.nowFn();
    const buckets = { lt10s: 0, s10To60: 0, s60To300: 0, gt300s: 0 };
    for (const ts of this.poolItemTimestamps) {
      const ageSec = Math.max(0, (now - ts) / 1000);
      if (ageSec < 10) buckets.lt10s += 1;
      else if (ageSec < 60) buckets.s10To60 += 1;
      else if (ageSec < 300) buckets.s60To300 += 1;
      else buckets.gt300s += 1;
    }
    return buckets;
  }

  buildReport(serviceAudit = null, serviceStatus = null) {
    this.pruneExpiredChallenges();
    const tilesPerClass = {
      ...this.tilesPerClass,
      ...(serviceAudit?.tilesPerClass || {}),
    };
    const difficultyDistribution = {
      ...this.difficultyDistribution,
      ...(serviceAudit?.difficultyDistribution || {}),
    };
    const pendingChallenges =
      typeof serviceAudit?.pendingChallenges === "number"
        ? serviceAudit.pendingChallenges
        : this.pendingChallenges.size;
    const poolAgeDistribution = serviceAudit?.poolAgeDistribution || this.computePoolAgeDistribution();

    const anomalies = [];
    if (Array.isArray(serviceAudit?.anomalies)) {
      for (const a of serviceAudit.anomalies) anomalies.push(a);
    }

    const totalClassTiles = Object.values(tilesPerClass).reduce((sum, n) => sum + (Number(n) || 0), 0);
    if (totalClassTiles > 0) {
      const missingClasses = KNOWN_TILE_CLASSES.filter((cls) => !(Number(tilesPerClass[cls]) > 0));
      if (missingClasses.length > 0) {
        anomalies.push({
          code: "MISSING_TILE_CLASSES",
          severity: "warning",
          detail: `Classes with zero generated tiles: ${missingClasses.join(", ")}`,
          classes: missingClasses,
        });
      }
    }

    const poolDepth = Number(serviceAudit?.poolDepth ?? serviceStatus?.poolDepth ?? 0);
    const lowWatermark = Number(serviceAudit?.watermarks?.low ?? serviceStatus?.watermarks?.low ?? 0);
    const rate = Number(serviceAudit?.rate ?? serviceStatus?.rate ?? 0);
    const mode = String(serviceAudit?.mode ?? serviceStatus?.mode ?? "unknown");

    if (lowWatermark > 0 && poolDepth < lowWatermark && rate <= 0) {
      anomalies.push({
        code: "POOL_NOT_REFILLING",
        severity: "error",
        detail: `Pool depth (${poolDepth}) is below low watermark (${lowWatermark}) while generation rate is ${rate}/s.`,
      });
    } else if (this.statusSamples.length >= 3) {
      const recent = this.statusSamples.slice(-3);
      const stuckBelow = recent.every((s) => s.lowWatermark > 0 && s.poolDepth < s.lowWatermark);
      const neverRose = recent[2].poolDepth <= recent[0].poolDepth;
      if (stuckBelow && neverRose) {
        anomalies.push({
          code: "POOL_REFILL_STALLED",
          severity: "warning",
          detail: `Pool remained below low watermark (${recent[2].lowWatermark}) across ${recent.length} consecutive samples without increasing.`,
        });
      }
    }

    if (poolAgeDistribution.gt300s > 0 && poolAgeDistribution.lt10s === 0 && poolAgeDistribution.s10To60 === 0) {
      anomalies.push({
        code: "STALE_POOL",
        severity: "warning",
        detail: `All observed pool entries (${poolAgeDistribution.gt300s}) are older than 300s.`,
      });
    }

    return {
      ok: true,
      poolDepth,
      rate,
      mode,
      watermarks: serviceAudit?.watermarks || serviceStatus?.watermarks || null,
      tilesPerClass,
      difficultyDistribution,
      pendingChallenges,
      poolAgeDistribution,
      anomalies,
    };
  }
}

/* ── Minimal dependency-free PNG encoder (RGBA -> valid PNG via node:zlib) ── */

const CRC32_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i += 1) {
    let c = i;
    for (let k = 0; k < 8; k += 1) {
      c = (c & 1) !== 0 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    table[i] = c >>> 0;
  }
  return table;
})();

function crc32(buf) {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i += 1) {
    c = CRC32_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

function pngChunk(type, data) {
  const typeBuf = Buffer.from(type, "ascii");
  const lenBuf = Buffer.alloc(4);
  lenBuf.writeUInt32BE(data.length, 0);
  const crcBuf = Buffer.alloc(4);
  crcBuf.writeUInt32BE(crc32(Buffer.concat([typeBuf, data])), 0);
  return Buffer.concat([lenBuf, typeBuf, data, crcBuf]);
}

export function encodeRgbaToPng(rgba, width, height) {
  if (!Number.isInteger(width) || !Number.isInteger(height) || width <= 0 || height <= 0) {
    throw new Error("Invalid PNG dimensions");
  }
  const expectedLen = width * height * 4;
  if (!rgba || rgba.length < expectedLen) {
    throw new Error(`RGBA buffer too small: expected ${expectedLen}, got ${rgba?.length ?? 0}`);
  }
  const stride = width * 4;
  const raw = Buffer.alloc((stride + 1) * height);
  for (let y = 0; y < height; y += 1) {
    raw[y * (stride + 1)] = 0; // filter type 0 (None)
    Buffer.from(rgba.buffer, rgba.byteOffset + y * stride, stride).copy(raw, y * (stride + 1) + 1);
  }
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0);
  ihdr.writeUInt32BE(height, 4);
  ihdr[8] = 8; // bit depth
  ihdr[9] = 6; // color type RGBA
  ihdr[10] = 0; // compression
  ihdr[11] = 0; // filter
  ihdr[12] = 0; // interlace

  const signature = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
  const compressed = zlib.deflateSync(raw);
  return Buffer.concat([
    signature,
    pngChunk("IHDR", ihdr),
    pngChunk("IDAT", compressed),
    pngChunk("IEND", Buffer.alloc(0)),
  ]);
}

export function isPngBuffer(buf) {
  return (
    Buffer.isBuffer(buf) &&
    buf.length >= 8 &&
    buf[0] === 0x89 &&
    buf[1] === 0x50 &&
    buf[2] === 0x4e &&
    buf[3] === 0x47 &&
    buf[4] === 0x0d &&
    buf[5] === 0x0a &&
    buf[6] === 0x1a &&
    buf[7] === 0x0a
  );
}

/**
 * Write a human-review PNG sheet to a private, non-web-servable temp path.
 */
export function writePrivateReviewSheet(pngBuffer, { baseDir = null } = {}) {
  if (!isPngBuffer(pngBuffer)) {
    throw new Error("Refusing to write non-PNG buffer as review sheet");
  }
  const tmpRoot = path.resolve(baseDir || os.tmpdir());
  for (const forbidden of WEB_SERVABLE_PREFIXES) {
    if (tmpRoot === forbidden || tmpRoot.startsWith(`${forbidden}/`)) {
      throw new Error(`Refusing to write review sheet inside web-servable path: ${tmpRoot}`);
    }
  }
  const privateDir = path.join(tmpRoot, `holywisp-captcha-review-${process.pid}`);
  fs.mkdirSync(privateDir, { recursive: true, mode: 0o700 });
  try {
    fs.chmodSync(privateDir, 0o700);
  } catch {}
  const nonce = crypto.randomBytes(8).toString("hex");
  const filename = `sheet-${Date.now()}-${nonce}.png`;
  const fullPath = path.join(privateDir, filename);
  fs.writeFileSync(fullPath, pngBuffer, { mode: 0o600, flag: "wx" });
  return {
    sheetPath: fullPath,
    bytes: pngBuffer.length,
    notWebServable: true,
  };
}
