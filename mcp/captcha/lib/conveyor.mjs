/**
 * Loopback HTTP / Unix-socket client and tool handlers for the holyWisp captcha
 * conveyor belt MCP server.
 *
 * All tile generation, challenge creation, verification, and sheet rendering
 * are delegated to the local holyWisp C captcha service over loopback HTTP
 * (127.0.0.1 / localhost / [::1]) or a local Unix domain socket.
 * This module NEVER reads corpus files directly off disk.
 */
import http from "node:http";
import {
  assertPrivacyInvariant,
  CaptchaAuditStore,
  CHALLENGE_FORBIDDEN_KEYS,
  encodeRgbaToPng,
  ExportRateLimiter,
  isPngBuffer,
  stripForbiddenKeys,
  writePrivateReviewSheet,
} from "./store.mjs";

export const DEFAULT_CAPTCHA_URL = "http://127.0.0.1:6080";
export const CHALLENGE_FAMILIES = Object.freeze([
  "grid-select",
  "dot-target",
  "count",
  "odd-one-out",
  "sequence",
]);
export const MAX_GENERATE_TILES = 1000;
export const MIN_DIFFICULTY = 1;
export const MAX_DIFFICULTY = 10;
export const DEFAULT_TIMEOUT_MS = 10_000;

const LOOPBACK_HOSTS = new Set(["127.0.0.1", "localhost", "::1", "[::1]"]);

export function validateLoopbackEndpoint({ baseUrl = null, socketPath = null } = {}) {
  if (socketPath) {
    if (typeof socketPath !== "string" || !socketPath.trim()) {
      throw new Error("Invalid unix socket path");
    }
    return { kind: "unix", socketPath: socketPath.trim(), display: `unix://${socketPath.trim()}` };
  }
  const raw = (baseUrl || process.env.HW_CAPTCHA_URL || DEFAULT_CAPTCHA_URL).trim();
  let parsed;
  try {
    parsed = new URL(raw);
  } catch {
    throw new Error(`Invalid captcha service URL '${raw}': expected loopback http://127.0.0.1:<port>`);
  }
  if (parsed.protocol !== "http:") {
    throw new Error(`Refusing non-HTTP captcha service URL '${raw}': only loopback http:// or unix socket is allowed`);
  }
  if (!LOOPBACK_HOSTS.has(parsed.hostname.toLowerCase())) {
    throw new Error(
      `Refusing non-loopback captcha service host '${parsed.hostname}': corpus control must stay on 127.0.0.1/localhost`,
    );
  }
  const normalized = raw.replace(/\/+$/, "");
  return { kind: "http", url: parsed, baseUrl: normalized, display: normalized };
}

function isConnectionError(err) {
  const code = err?.code || err?.cause?.code || "";
  if (
    code === "ECONNREFUSED" ||
    code === "ENOENT" ||
    code === "ECONNRESET" ||
    code === "ETIMEDOUT" ||
    code === "EHOSTUNREACH" ||
    code === "ENETUNREACH" ||
    code === "EPIPE"
  ) {
    return true;
  }
  const msg = String(err?.message || "").toLowerCase();
  return msg.includes("econnrefused") || msg.includes("fetch failed") || msg.includes("socket hang up") || msg.includes("timed out");
}

function serviceUnavailableError(endpointDisplay, detail = null) {
  return {
    ok: false,
    code: "SERVICE_UNAVAILABLE",
    endpoint: endpointDisplay,
    error: `Captcha service not running at ${endpointDisplay}. Start it with: build/release/holywisp --host 127.0.0.1 --port 6080 (or set HW_CAPTCHA_URL / HW_CAPTCHA_SOCKET).`,
    detail: detail ? String(detail) : undefined,
  };
}

/**
 * Low-level loopback HTTP / Unix socket request helper using Node's built-in node:http.
 */
export function defaultHttpRequest({ endpoint, method = "GET", path: reqPath, body = null, timeoutMs = DEFAULT_TIMEOUT_MS }) {
  return new Promise((resolve, reject) => {
    const payload = body !== null && body !== undefined ? Buffer.from(JSON.stringify(body), "utf8") : null;
    const headers = {
      Accept: "application/json, image/png;q=0.9",
      "User-Agent": "holywisp-captcha-mcp/1.0",
    };
    if (payload) {
      headers["Content-Type"] = "application/json";
      headers["Content-Length"] = String(payload.length);
    }

    const reqOpts =
      endpoint.kind === "unix"
        ? { socketPath: endpoint.socketPath, path: reqPath, method, headers, timeout: timeoutMs }
        : {
            hostname: endpoint.url.hostname,
            port: endpoint.url.port ? Number(endpoint.url.port) : 80,
            path: `${endpoint.url.pathname.replace(/\/+$/, "")}${reqPath}`,
            method,
            headers,
            timeout: timeoutMs,
          };

    const req = http.request(reqOpts, (res) => {
      const chunks = [];
      res.on("data", (chunk) => chunks.push(chunk));
      res.on("end", () => {
        const buf = Buffer.concat(chunks);
        const contentType = String(res.headers["content-type"] || "");
        let json = null;
        if (contentType.includes("application/json") || (!contentType.includes("image/png") && buf.length > 0 && buf[0] === 0x7b)) {
          try {
            json = JSON.parse(buf.toString("utf8"));
          } catch {}
        }
        resolve({
          status: res.statusCode || 0,
          contentType,
          buffer: buf,
          json,
          text: contentType.includes("image/png") ? "" : buf.toString("utf8"),
        });
      });
    });

    req.on("timeout", () => {
      const err = new Error(`Request timed out after ${timeoutMs}ms`);
      err.code = "ETIMEDOUT";
      req.destroy(err);
    });
    req.on("error", reject);

    if (payload) req.write(payload);
    req.end();
  });
}

export class CaptchaConveyorClient {
  constructor({
    baseUrl = null,
    socketPath = null,
    timeoutMs = DEFAULT_TIMEOUT_MS,
    requestImpl = null,
    auditStore = null,
    rateLimiter = null,
    sheetBaseDir = null,
  } = {}) {
    this.endpoint = validateLoopbackEndpoint({
      baseUrl: baseUrl ?? (socketPath ? null : process.env.HW_CAPTCHA_URL || DEFAULT_CAPTCHA_URL),
      socketPath: socketPath ?? process.env.HW_CAPTCHA_SOCKET ?? null,
    });
    this.timeoutMs = timeoutMs;
    this.requestImpl = requestImpl || defaultHttpRequest;
    this.auditStore = auditStore || new CaptchaAuditStore();
    this.rateLimiter = rateLimiter || new ExportRateLimiter();
    this.sheetBaseDir = sheetBaseDir;
  }

  async _call(method, reqPath, body = null) {
    try {
      const res = await this.requestImpl({
        endpoint: this.endpoint,
        method,
        path: reqPath,
        body,
        timeoutMs: this.timeoutMs,
      });
      return { ok: true, res };
    } catch (err) {
      if (isConnectionError(err)) {
        return { ok: false, errorObj: serviceUnavailableError(this.endpoint.display, err?.code || err?.message) };
      }
      return {
        ok: false,
        errorObj: {
          ok: false,
          code: "TRANSPORT_ERROR",
          endpoint: this.endpoint.display,
          error: `Captcha service request failed at ${this.endpoint.display}: ${err?.message || String(err)}`,
        },
      };
    }
  }

  /* 1. captcha_status (read-only) */
  async getStatus() {
    const call = await this._call("GET", "/_captcha/status");
    if (!call.ok) return call.errorObj;
    const { res } = call;
    if (res.status < 200 || res.status >= 300 || !res.json) {
      return {
        ok: false,
        code: "UPSTREAM_ERROR",
        status: res.status,
        error: res.json?.error || `Captcha service returned HTTP ${res.status} on /_captcha/status`,
      };
    }
    const raw = stripForbiddenKeys(res.json);
    const watermarks = {
      low: Number(raw.watermarks?.low ?? raw.lowWatermark ?? raw.low_watermark ?? 0),
      high: Number(raw.watermarks?.high ?? raw.highWatermark ?? raw.high_watermark ?? 0),
      target: Number(raw.watermarks?.target ?? raw.targetSize ?? raw.target_size ?? 0),
    };
    const result = {
      ok: true,
      poolDepth: Number(raw.poolDepth ?? raw.pool_depth ?? 0),
      generatedTotal: Number(raw.generatedTotal ?? raw.generated_total ?? 0),
      servedTotal: Number(raw.servedTotal ?? raw.served_total ?? 0),
      droppedTotal: Number(raw.droppedTotal ?? raw.dropped_total ?? 0),
      rate: Number(raw.rate ?? raw.currentRate ?? raw.current_rate ?? 0),
      mode: String(raw.mode ?? "idle"),
      watermarks,
    };
    this.auditStore.recordStatusSample(result);
    return assertPrivacyInvariant("captcha_status", result);
  }

  /* 2. captcha_generate_tiles */
  async generateTiles(args = {}) {
    const count = args.count === undefined ? 10 : args.count;
    if (!Number.isInteger(count) || count < 1 || count > MAX_GENERATE_TILES) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: `count must be an integer between 1 and ${MAX_GENERATE_TILES} (got ${JSON.stringify(count)})`,
      };
    }
    const seed = args.seed;
    const validSeed =
      (typeof seed === "string" && seed.trim().length > 0) ||
      (typeof seed === "number" && Number.isSafeInteger(seed) && seed >= 0);
    if (!validSeed) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: "seed is required (non-empty string or non-negative safe integer) for reproducible generation",
      };
    }
    const difficulty = args.difficulty === undefined ? 5 : args.difficulty;
    if (!Number.isInteger(difficulty) || difficulty < MIN_DIFFICULTY || difficulty > MAX_DIFFICULTY) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: `difficulty must be an integer between ${MIN_DIFFICULTY} and ${MAX_DIFFICULTY}`,
      };
    }

    const call = await this._call("POST", "/_captcha/tiles/generate", {
      count,
      seed: String(seed),
      difficulty,
    });
    if (!call.ok) return call.errorObj;
    const { res } = call;
    if (res.status < 200 || res.status >= 300 || !res.json) {
      return {
        ok: false,
        code: "UPSTREAM_ERROR",
        status: res.status,
        error: res.json?.error || `Captcha service returned HTTP ${res.status} on /_captcha/tiles/generate`,
      };
    }

    const rawTiles = Array.isArray(res.json.tiles) ? res.json.tiles : [];
    const safeTiles = rawTiles.map((t) => ({
      class: String(t?.class ?? t?.label ?? "unknown"),
      difficulty: Number(t?.difficulty ?? difficulty),
      bytes: Number(t?.bytes ?? t?.size ?? 0),
    }));
    const byClass = {};
    let totalBytes = 0;
    let diffSum = 0;
    for (const t of safeTiles) {
      byClass[t.class] = (byClass[t.class] || 0) + 1;
      totalBytes += t.bytes;
      diffSum += t.difficulty;
    }

    this.auditStore.recordGeneratedTiles(safeTiles);

    const result = {
      ok: true,
      count: safeTiles.length,
      totalBytes,
      tiles: safeTiles,
      summary: {
        byClass,
        avgDifficulty: safeTiles.length > 0 ? Number((diffSum / safeTiles.length).toFixed(2)) : 0,
      },
    };
    return assertPrivacyInvariant("captcha_generate_tiles", result, {
      forbiddenValues: [String(seed)],
    });
  }

  /* 3. captcha_make_challenge */
  async makeChallenge(args = {}) {
    const family = args.family;
    if (typeof family !== "string" || !CHALLENGE_FAMILIES.includes(family)) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: `family must be one of: ${CHALLENGE_FAMILIES.join(", ")} (got ${JSON.stringify(family)})`,
      };
    }
    const difficulty = args.difficulty === undefined ? 5 : args.difficulty;
    if (!Number.isInteger(difficulty) || difficulty < MIN_DIFFICULTY || difficulty > MAX_DIFFICULTY) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: `difficulty must be an integer between ${MIN_DIFFICULTY} and ${MAX_DIFFICULTY}`,
      };
    }

    const call = await this._call("POST", "/_captcha/challenge", { family, difficulty });
    if (!call.ok) return call.errorObj;
    const { res } = call;
    if (res.status < 200 || res.status >= 300 || !res.json) {
      return {
        ok: false,
        code: "UPSTREAM_ERROR",
        status: res.status,
        error: res.json?.error || `Captcha service returned HTTP ${res.status} on /_captcha/challenge`,
      };
    }

    // Explicitly project ONLY client-safe fields; never forward answer sets, seeds, or tile labels.
    const raw = stripForbiddenKeys(res.json, { extraForbidden: CHALLENGE_FORBIDDEN_KEYS });
    const challengeId = String(raw.challengeId ?? raw.challenge_id ?? raw.id ?? "");
    const imageRef = String(raw.imageRef ?? raw.image_ref ?? raw.payload?.imageRef ?? raw.payload?.image_ref ?? "");
    const query = String(raw.query ?? raw.prompt ?? raw.payload?.query ?? "");
    const expectedCount = Number(
      raw.expectedCount ?? raw.expected_count ?? raw.payload?.expectedCount ?? raw.payload?.expected_count ?? 0,
    );
    const expiresAt = raw.expiresAt ?? raw.expires_at ?? null;
    const gridSize = raw.gridSize ?? raw.grid_size ?? raw.payload?.gridSize ?? raw.payload?.grid_size;

    const result = {
      ok: true,
      challengeId,
      family: String(raw.family ?? family),
      difficulty: Number(raw.difficulty ?? difficulty),
      imageRef,
      query,
      expectedCount,
      ...(gridSize !== undefined ? { gridSize: Number(gridSize) } : {}),
      expiresAt,
    };

    this.auditStore.recordChallengeCreated(result);
    return assertPrivacyInvariant("captcha_make_challenge", result, {
      extraForbidden: CHALLENGE_FORBIDDEN_KEYS,
    });
  }

  /* 4. captcha_verify */
  async verifyChallenge(args = {}) {
    const challengeId = args.challengeId ?? args.challenge_id;
    if (typeof challengeId !== "string" || !challengeId.trim()) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: "challengeId is required and must be a non-empty string",
      };
    }
    const answer = args.answer;
    if (answer === undefined || answer === null) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: "answer is required (array of tile indices, integer index, or sequence payload)",
      };
    }

    const call = await this._call("POST", "/_captcha/verify", {
      challengeId: challengeId.trim(),
      answer,
    });
    if (!call.ok) return call.errorObj;
    const { res } = call;
    if (res.status < 200 || res.status >= 300 || !res.json) {
      return {
        ok: false,
        code: "UPSTREAM_ERROR",
        status: res.status,
        error: res.json?.error || `Captcha service returned HTTP ${res.status} on /_captcha/verify`,
      };
    }

    const raw = stripForbiddenKeys(res.json, { extraForbidden: CHALLENGE_FORBIDDEN_KEYS });
    const accepted = Boolean(raw.accepted ?? raw.verdict === "accept" ?? raw.valid ?? false);
    const reasonCode = String(raw.reasonCode ?? raw.reason_code ?? raw.reason ?? (accepted ? "OK" : "WRONG_ANSWER"));
    if (accepted || reasonCode === "EXPIRED" || reasonCode === "REPLAY" || reasonCode === "ATTEMPTS_EXHAUSTED") {
      this.auditStore.recordChallengeResolved(challengeId.trim());
    }

    const result = {
      ok: true,
      challengeId: challengeId.trim(),
      accepted,
      verdict: accepted ? "accept" : "reject",
      reasonCode,
    };
    return assertPrivacyInvariant("captcha_verify", result, {
      extraForbidden: CHALLENGE_FORBIDDEN_KEYS,
    });
  }

  /* 5. captcha_audit */
  async auditHealth() {
    const auditCall = await this._call("GET", "/_captcha/audit");
    if (!auditCall.ok) return auditCall.errorObj;

    let serviceAudit = null;
    let serviceStatus = null;
    if (auditCall.res.status >= 200 && auditCall.res.status < 300 && auditCall.res.json) {
      serviceAudit = stripForbiddenKeys(auditCall.res.json);
      this.auditStore.recordStatusSample(serviceAudit);
    } else if (auditCall.res.status === 404) {
      const statusRes = await this.getStatus();
      if (!statusRes.ok) return statusRes;
      serviceStatus = statusRes;
    } else {
      return {
        ok: false,
        code: "UPSTREAM_ERROR",
        status: auditCall.res.status,
        error: auditCall.res.json?.error || `Captcha service returned HTTP ${auditCall.res.status} on /_captcha/audit`,
      };
    }

    const report = this.auditStore.buildReport(serviceAudit, serviceStatus);
    return assertPrivacyInvariant("captcha_audit", report);
  }

  /* 6. captcha_export_sheet (human-eyeball debugging tool, strictly gated & rate-limited) */
  async exportSheet(args = {}) {
    if (args.human_review !== true) {
      return {
        ok: false,
        code: "HUMAN_REVIEW_REQUIRED",
        error:
          "captcha_export_sheet requires explicit human_review: true. This tool is for human visual debugging only and must not be used for automated scraping.",
      };
    }

    const count = args.count === undefined ? 9 : args.count;
    if (!Number.isInteger(count) || count < 1 || count > 100) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: `count must be an integer between 1 and 100 for review sheets (got ${JSON.stringify(count)})`,
      };
    }
    const columns = args.columns === undefined ? Math.ceil(Math.sqrt(count)) : args.columns;
    if (!Number.isInteger(columns) || columns < 1 || columns > 16) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: `columns must be an integer between 1 and 16 (got ${JSON.stringify(columns)})`,
      };
    }
    const difficulty = args.difficulty === undefined ? 5 : args.difficulty;
    if (!Number.isInteger(difficulty) || difficulty < MIN_DIFFICULTY || difficulty > MAX_DIFFICULTY) {
      return {
        ok: false,
        code: "INVALID_ARGUMENT",
        error: `difficulty must be an integer between ${MIN_DIFFICULTY} and ${MAX_DIFFICULTY}`,
      };
    }

    const rate = this.rateLimiter.checkAndConsume();
    if (!rate.allowed) {
      return {
        ok: false,
        code: "RATE_LIMITED",
        retryAfterMs: rate.retryAfterMs,
        limit: rate.limit,
        windowMs: rate.windowMs,
        error: `captcha_export_sheet rate limit exceeded (${rate.limit} per ${Math.round(rate.windowMs / 1000)}s); retry after ${rate.retryAfterMs}ms.`,
      };
    }

    const body = { count, columns, difficulty, human_review: true };
    if (args.seed !== undefined && args.seed !== null && String(args.seed).trim() !== "") {
      body.seed = String(args.seed);
    }

    const call = await this._call("POST", "/_captcha/sheet", body);
    if (!call.ok) return call.errorObj;
    const { res } = call;
    if (res.status < 200 || res.status >= 300) {
      return {
        ok: false,
        code: "UPSTREAM_ERROR",
        status: res.status,
        error: res.json?.error || `Captcha service returned HTTP ${res.status} on /_captcha/sheet`,
      };
    }

    let pngBuffer = null;
    let width = null;
    let height = null;
    let tileCount = count;

    if (isPngBuffer(res.buffer)) {
      pngBuffer = res.buffer;
    } else if (res.json) {
      width = res.json.width ?? null;
      height = res.json.height ?? null;
      tileCount = Number(res.json.tileCount ?? res.json.tile_count ?? count);
      if (typeof res.json.pngBase64 === "string") {
        pngBuffer = Buffer.from(res.json.pngBase64, "base64");
      } else if (typeof res.json.rgbaBase64 === "string" && Number.isInteger(width) && Number.isInteger(height)) {
        const rgba = Buffer.from(res.json.rgbaBase64, "base64");
        pngBuffer = encodeRgbaToPng(rgba, width, height);
      }
    }

    if (!pngBuffer || !isPngBuffer(pngBuffer)) {
      return {
        ok: false,
        code: "INVALID_SHEET_PAYLOAD",
        error: "Captcha service did not return valid PNG or RGBA sheet data",
      };
    }

    const written = writePrivateReviewSheet(pngBuffer, { baseDir: this.sheetBaseDir });
    const result = {
      ok: true,
      sheetPath: written.sheetPath,
      bytes: written.bytes,
      tileCount,
      ...(width ? { width } : {}),
      ...(height ? { height } : {}),
      notWebServable: true,
      rateLimitRemaining: rate.remaining,
      warning: "Local temporary PNG for human visual inspection only; not web-servable and rate-limited.",
    };
    return assertPrivacyInvariant("captcha_export_sheet", result, {
      forbiddenValues: body.seed ? [body.seed] : [],
    });
  }
}
