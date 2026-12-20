/**
 * Cloudflare Worker for https://pm.eli.gift/
 *
 * Serves the entirety of https://pm.eli.gift/:
 *   - /sha512/<aa>/<bb>/<128-hex>.tgz: directly from R2 (206/416 Range, immutable).
 *     On R2 miss, fetches from env.ORIGIN_URL (https://pm.int.eli.gift), streams
 *     to the client, and populates R2 via ctx.waitUntil(env.PM_TARBALLS.put(...)).
 *   - /, /-/v1/catalog, /-/v1/search, and public packuments (/<pkg>, /@scope%2Fname):
 *     proxied to env.ORIGIN_URL with short stale-while-revalidate caching and
 *     tarball URL rewriting from origin to public host.
 *
 * Hard-denies /_private/..., /-/v1/audit, path traversal, encoded slashes, and
 * unauthenticated mutations with Cache-Control: no-store.
 */

export interface R2RangeOption {
  offset: number;
  length: number;
}

export interface R2ObjectLike {
  size: number;
  etag?: string;
  httpEtag?: string;
  body?: ReadableStream<Uint8Array> | null;
  text?(): Promise<string>;
}

export interface R2PutOptionsLike {
  httpMetadata?: {
    contentType?: string;
    cacheControl?: string;
  };
}

export interface R2BucketLike {
  head(key: string): Promise<R2ObjectLike | null>;
  get(key: string, options?: { range?: R2RangeOption }): Promise<R2ObjectLike | null>;
  put?(
    key: string,
    value: ReadableStream<Uint8Array> | ArrayBuffer | Uint8Array | string,
    options?: R2PutOptionsLike,
  ): Promise<unknown>;
}

export interface ExecutionContextLike {
  waitUntil?(promise: Promise<unknown>): void;
}

export interface Env {
  PM_TARBALLS: R2BucketLike;
  ORIGIN_URL?: string;
}

export interface PathValidationResult {
  ok: boolean;
  status?: number;
  key?: string;
  reason?: string;
}

export interface ParsedByteRange {
  start: number;
  end: number;
  offset: number;
  length: number;
}

const SHA512_PATH_RE = /^\/sha512\/([0-9a-f]{2})\/([0-9a-f]{2})\/([0-9a-f]{128})\.tgz$/;
const FORBIDDEN_RAW_RE = /(%2e|%2f|%5c|\\|\0|\.\.)/i;
const PRIVATE_PREFIX_RE = /^\/_private(\/|$)/i;
const AUDIT_PATH_RE = /^\/-\/v1\/audit(\/|$)/i;
const PUBLIC_PKG_RE = /^\/[a-z0-9][a-z0-9._-]*$/i;
const PUBLIC_SCOPED_ENC_RE = /^\/@[a-z0-9][a-z0-9._-]*%2f[a-z0-9][a-z0-9._-]*$/i;
const PUBLIC_SCOPED_RAW_RE = /^\/@[a-z0-9][a-z0-9._-]*\/[a-z0-9][a-z0-9._-]*$/i;

const IMMUTABLE_CACHE_CONTROL = "public, max-age=31536000, immutable";
const PROXY_CACHE_CONTROL = "public, max-age=30, stale-while-revalidate=300";
const NO_STORE_CACHE_CONTROL = "no-store";

export function buildImmutableHeaders(extra: Record<string, string> = {}): Headers {
  const headers = new Headers(extra);
  headers.set("Cache-Control", IMMUTABLE_CACHE_CONTROL);
  headers.set("X-Content-Type-Options", "nosniff");
  headers.set("Referrer-Policy", "no-referrer");
  headers.set("Accept-Ranges", "bytes");
  headers.set("Content-Type", "application/gzip");
  return headers;
}

function buildDenyResponse(status: number, message: string): Response {
  return new Response(`${message}\n`, {
    status,
    headers: {
      "Cache-Control": NO_STORE_CACHE_CONTROL,
      "Content-Type": "text/plain; charset=utf-8",
      "X-Content-Type-Options": "nosniff",
      "Referrer-Policy": "no-referrer",
    },
  });
}

function extractRawPathAndSearch(rawUrlOrPath: string): { rawPath: string; search: string; origin: string } {
  let rest = rawUrlOrPath;
  let origin = "https://pm.eli.gift";
  if (rest.includes("://")) {
    const schemeEnd = rest.indexOf("://");
    const pathStart = rest.indexOf("/", schemeEnd + 3);
    if (pathStart === -1) {
      origin = rest;
      rest = "/";
    } else {
      origin = rest.slice(0, pathStart);
      rest = rest.slice(pathStart);
    }
  }
  const hashIdx = rest.indexOf("#");
  if (hashIdx !== -1) rest = rest.slice(0, hashIdx);
  const queryIdx = rest.indexOf("?");
  if (queryIdx !== -1) {
    return { rawPath: rest.slice(0, queryIdx), search: rest.slice(queryIdx), origin };
  }
  return { rawPath: rest, search: "", origin };
}

function isPublicProxyPath(rawPath: string): boolean {
  if (rawPath === "/" || rawPath === "/-/v1/catalog" || rawPath === "/-/v1/search") {
    return true;
  }
  if (PUBLIC_SCOPED_ENC_RE.test(rawPath) || PUBLIC_SCOPED_RAW_RE.test(rawPath)) {
    return true;
  }
  if (PUBLIC_PKG_RE.test(rawPath)) {
    return true;
  }
  return false;
}

export function validateTarballPath(rawUrlOrPath: string): PathValidationResult {
  const { rawPath } = extractRawPathAndSearch(rawUrlOrPath);

  if (FORBIDDEN_RAW_RE.test(rawPath)) {
    return { ok: false, status: 403, reason: "forbidden path sequence" };
  }

  if (PRIVATE_PREFIX_RE.test(rawPath) || AUDIT_PATH_RE.test(rawPath)) {
    return { ok: false, status: 403, reason: "private namespace denied" };
  }

  if (!rawPath.startsWith("/sha512/")) {
    return { ok: false, status: 404, reason: "not found" };
  }

  const m = SHA512_PATH_RE.exec(rawPath);
  if (!m) {
    return { ok: false, status: 404, reason: "invalid sha512 tarball path" };
  }

  return { ok: true, key: rawPath.slice(1) };
}

export function parseRangeHeader(
  rangeHeader: string | null | undefined,
  totalSize: number,
): ParsedByteRange | "unsatisfiable" | null {
  if (!rangeHeader || !Number.isFinite(totalSize) || totalSize < 0) return null;
  const trimmed = rangeHeader.trim();
  if (!trimmed.toLowerCase().startsWith("bytes=")) return null;

  const spec = trimmed.slice(6).trim();
  // Multiple ranges are not supported; fall back to full representation.
  if (spec.includes(",")) return null;

  const dash = spec.indexOf("-");
  if (dash === -1) return null;

  const startStr = spec.slice(0, dash).trim();
  const endStr = spec.slice(dash + 1).trim();

  if (startStr === "" && endStr === "") return null;

  if (totalSize === 0) return "unsatisfiable";

  let start: number;
  let end: number;

  if (startStr === "") {
    const suffix = Number.parseInt(endStr, 10);
    if (!Number.isFinite(suffix) || !/^\d+$/.test(endStr) || suffix <= 0) {
      return "unsatisfiable";
    }
    start = Math.max(0, totalSize - suffix);
    end = totalSize - 1;
  } else if (endStr === "") {
    if (!/^\d+$/.test(startStr)) return null;
    start = Number.parseInt(startStr, 10);
    if (!Number.isFinite(start) || start >= totalSize) return "unsatisfiable";
    end = totalSize - 1;
  } else {
    if (!/^\d+$/.test(startStr) || !/^\d+$/.test(endStr)) return null;
    start = Number.parseInt(startStr, 10);
    end = Number.parseInt(endStr, 10);
    if (!Number.isFinite(start) || !Number.isFinite(end) || start > end || start >= totalSize) {
      return "unsatisfiable";
    }
    end = Math.min(end, totalSize - 1);
  }

  return {
    start,
    end,
    offset: start,
    length: end - start + 1,
  };
}

function normalizeOrigin(rawOrigin: string | undefined): string | null {
  if (!rawOrigin || typeof rawOrigin !== "string") return null;
  const trimmed = rawOrigin.trim().replace(/\/+$/, "");
  return trimmed || null;
}

async function fetchTarballFromOrigin(
  request: Request,
  env: Env,
  ctx: ExecutionContextLike | undefined,
  key: string,
  originBase: string,
): Promise<Response> {
  const upstreamHeaders = new Headers();
  const rangeHeader = request.headers.get("Range");
  if (rangeHeader) upstreamHeaders.set("Range", rangeHeader);

  const upstreamResp = await fetch(`${originBase}/${key}`, {
    method: request.method,
    headers: upstreamHeaders,
  });

  if (upstreamResp.status === 404) {
    return buildDenyResponse(404, "not found");
  }
  if (!upstreamResp.ok && upstreamResp.status !== 206 && upstreamResp.status !== 416) {
    return buildDenyResponse(upstreamResp.status, "upstream error");
  }

  const headers = buildImmutableHeaders();
  const etag = upstreamResp.headers.get("ETag");
  if (etag) headers.set("ETag", etag);
  const contentLength = upstreamResp.headers.get("Content-Length");
  if (contentLength) headers.set("Content-Length", contentLength);
  const contentRange = upstreamResp.headers.get("Content-Range");
  if (contentRange) headers.set("Content-Range", contentRange);

  if (request.method === "HEAD" || upstreamResp.status === 416 || !upstreamResp.body) {
    return new Response(null, { status: upstreamResp.status, headers });
  }

  if (
    upstreamResp.status === 200 &&
    !rangeHeader &&
    typeof env.PM_TARBALLS.put === "function"
  ) {
    const putOpts: R2PutOptionsLike = {
      httpMetadata: {
        contentType: "application/gzip",
        cacheControl: IMMUTABLE_CACHE_CONTROL,
      },
    };
    if (ctx && typeof ctx.waitUntil === "function") {
      const [clientBody, r2Body] = upstreamResp.body.tee();
      const putPromise = env.PM_TARBALLS.put(key, r2Body, putOpts).catch(() => {
        // Cache-fill errors must never fail the client download.
      });
      ctx.waitUntil(putPromise);
      return new Response(clientBody, { status: 200, headers });
    }
    const buf = await upstreamResp.arrayBuffer();
    await env.PM_TARBALLS.put(key, buf, putOpts).catch(() => {});
    headers.set("Content-Length", String(buf.byteLength));
    return new Response(buf, { status: 200, headers });
  }

  return new Response(upstreamResp.body, { status: upstreamResp.status, headers });
}

function escapeHtml(s: string): string {
  return String(s)
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;");
}

function normalizePkgKey(rawPath: string): string {
  let decoded = rawPath.slice(1);
  try {
    decoded = decodeURIComponent(decoded);
  } catch {
    decoded = rawPath.slice(1);
  }
  return `meta/${decoded.replace("/", "%2f")}.json`;
}

async function readR2Text(bucket: R2BucketLike, key: string): Promise<string | null> {
  const obj = await bucket.get(key);
  if (!obj) return null;
  if (typeof obj.text === "function") return await obj.text();
  if (obj.body) return await new Response(obj.body).text();
  return null;
}

function buildPublicHeaders(contentType: string, cacheControl = PROXY_CACHE_CONTROL): Headers {
  return new Headers({
    "Content-Type": contentType,
    "Cache-Control": cacheControl,
    "X-Content-Type-Options": "nosniff",
    "Referrer-Policy": "no-referrer",
  });
}

async function serveFromR2Metadata(
  request: Request,
  bucket: R2BucketLike,
  rawPath: string,
  search: string,
): Promise<Response | null> {
  if (rawPath === "/-/v1/catalog") {
    const raw = await readR2Text(bucket, "meta/_catalog.json");
    if (!raw) return null;
    const headers = buildPublicHeaders("application/json; charset=utf-8");
    return request.method === "HEAD" ? new Response(null, { status: 200, headers }) : new Response(raw, { status: 200, headers });
  }

  if (rawPath === "/") {
    const raw = await readR2Text(bucket, "meta/_catalog.json");
    if (!raw) return null;
    let pkgs: Array<{ name?: string; latest?: string; visibility?: string }> = [];
    try {
      const parsed = JSON.parse(raw);
      if (Array.isArray(parsed?.packages)) pkgs = parsed.packages;
    } catch {
      return null;
    }
    const rows = pkgs
      .map(
        (p) =>
          `<tr><td><a href="/${encodeURIComponent(String(p.name || "")).replace(/%40/g, "@")}">${escapeHtml(String(p.name || ""))}</a></td><td>${escapeHtml(String(p.latest || ""))}</td><td>${escapeHtml(String(p.visibility || "public"))}</td></tr>`,
      )
      .join("");
    const html = `<!doctype html><html><head><meta charset="utf-8"><title>pm.eli.gift</title><style>body{font-family:monospace;max-width:720px;margin:2em auto;padding:0 1em}table{width:100%;border-collapse:collapse}td,th{text-align:left;padding:4px 8px;border-bottom:1px solid #ddd}</style></head><body><h1>pm.eli.gift</h1><p>Served directly from Cloudflare R2 (standalone).</p><table><tr><th>Package</th><th>Latest</th><th>Visibility</th></tr>${rows}</table></body></html>`;
    const headers = buildPublicHeaders("text/html; charset=utf-8");
    return request.method === "HEAD" ? new Response(null, { status: 200, headers }) : new Response(html, { status: 200, headers });
  }

  if (rawPath === "/-/v1/search") {
    const raw = await readR2Text(bucket, "meta/_catalog.json");
    if (!raw) return null;
    let pkgs: Array<{ name?: string; latest?: string; visibility?: string }> = [];
    try {
      const parsed = JSON.parse(raw);
      if (Array.isArray(parsed?.packages)) pkgs = parsed.packages;
    } catch {
      return null;
    }
    const params = new URLSearchParams(search.startsWith("?") ? search.slice(1) : search);
    const q = (params.get("text") || "").trim().toLowerCase();
    const objects = pkgs
      .filter((p) => !q || String(p.name || "").toLowerCase().includes(q))
      .map((p) => ({ package: { name: p.name, version: p.latest, visibility: p.visibility || "public" } }));
    const headers = buildPublicHeaders("application/json; charset=utf-8");
    const body = JSON.stringify({ objects, total: objects.length });
    return request.method === "HEAD" ? new Response(null, { status: 200, headers }) : new Response(body, { status: 200, headers });
  }

  const key = normalizePkgKey(rawPath);
  const raw = await readR2Text(bucket, key);
  if (!raw) return null;
  const headers = buildPublicHeaders("application/json; charset=utf-8");
  return request.method === "HEAD" ? new Response(null, { status: 200, headers }) : new Response(raw, { status: 200, headers });
}

async function proxyPublicRequest(
  request: Request,
  originBase: string,
  publicOrigin: string,
  rawPath: string,
  search: string,
): Promise<Response> {
  const upstreamHeaders = new Headers();
  const accept = request.headers.get("Accept");
  if (accept) upstreamHeaders.set("Accept", accept);

  const upstreamResp = await fetch(`${originBase}${rawPath}${search}`, {
    method: request.method,
    headers: upstreamHeaders,
  });

  const headers = new Headers();
  const contentType = upstreamResp.headers.get("Content-Type");
  if (contentType) headers.set("Content-Type", contentType);
  const etag = upstreamResp.headers.get("ETag");
  if (etag) headers.set("ETag", etag);
  headers.set("X-Content-Type-Options", "nosniff");
  headers.set("Referrer-Policy", "no-referrer");
  headers.set(
    "Cache-Control",
    upstreamResp.status === 200 ? PROXY_CACHE_CONTROL : NO_STORE_CACHE_CONTROL,
  );

  if (request.method === "HEAD") {
    return new Response(null, { status: upstreamResp.status, headers });
  }

  const ctLower = (contentType || "").toLowerCase();
  if (ctLower.includes("json") || ctLower.includes("html")) {
    const text = await upstreamResp.text();
    const rewritten = text.replaceAll(`${originBase}/sha512/`, `${publicOrigin}/sha512/`);
    return new Response(rewritten, { status: upstreamResp.status, headers });
  }

  return new Response(upstreamResp.body, { status: upstreamResp.status, headers });
}

export async function handleRequest(
  request: Request,
  env: Env,
  ctx?: ExecutionContextLike,
): Promise<Response> {
  if (request.method !== "GET" && request.method !== "HEAD") {
    const resp = buildDenyResponse(405, "method not allowed");
    resp.headers.set("Allow", "GET, HEAD");
    return resp;
  }

  const { rawPath, search, origin: publicOrigin } = extractRawPathAndSearch(request.url);
  const originBase = normalizeOrigin(env.ORIGIN_URL);

  // Hard-block private namespace and audit endpoint before any routing.
  if (PRIVATE_PREFIX_RE.test(rawPath) || AUDIT_PATH_RE.test(rawPath)) {
    return buildDenyResponse(403, "private namespace denied");
  }

  // Allow %2f only inside strictly validated scoped packument paths (/@scope%2Fname).
  const isScopedEncoded = PUBLIC_SCOPED_ENC_RE.test(rawPath);
  if (!isScopedEncoded && FORBIDDEN_RAW_RE.test(rawPath)) {
    return buildDenyResponse(403, "forbidden path sequence");
  }

  if (rawPath.startsWith("/sha512/")) {
    const check = validateTarballPath(request.url);
    if (!check.ok || !check.key) {
      return buildDenyResponse(check.status ?? 404, check.reason ?? "not found");
    }

    const bucket = env.PM_TARBALLS;
    const key = check.key;
    const rangeHeader = request.headers.get("Range");

    const meta = await bucket.head(key);
    if (!meta) {
      if (originBase) {
        return fetchTarballFromOrigin(request, env, ctx, key, originBase);
      }
      return buildDenyResponse(404, "not found");
    }

    const totalSize = meta.size;
    const headers = buildImmutableHeaders();
    if (meta.httpEtag) headers.set("ETag", meta.httpEtag);
    else if (meta.etag) headers.set("ETag", meta.etag);

    const parsedRange = parseRangeHeader(rangeHeader, totalSize);
    if (parsedRange === "unsatisfiable") {
      headers.set("Content-Range", `bytes */${totalSize}`);
      headers.set("Content-Length", "0");
      return new Response(null, { status: 416, headers });
    }

    if (parsedRange) {
      headers.set("Content-Range", `bytes ${parsedRange.start}-${parsedRange.end}/${totalSize}`);
      headers.set("Content-Length", String(parsedRange.length));
      if (request.method === "HEAD") {
        return new Response(null, { status: 206, headers });
      }
      const obj = await bucket.get(key, {
        range: { offset: parsedRange.offset, length: parsedRange.length },
      });
      if (!obj) {
        return buildDenyResponse(404, "not found");
      }
      return new Response(obj.body ?? null, { status: 206, headers });
    }

    headers.set("Content-Length", String(totalSize));
    if (request.method === "HEAD") {
      return new Response(null, { status: 200, headers });
    }

    const obj = await bucket.get(key);
    if (!obj) {
      return buildDenyResponse(404, "not found");
    }
    return new Response(obj.body ?? null, { status: 200, headers });
  }

  if (isPublicProxyPath(rawPath)) {
    const r2Resp = await serveFromR2Metadata(request, env.PM_TARBALLS, rawPath, search);
    if (r2Resp) return r2Resp;
    if (originBase) {
      return proxyPublicRequest(request, originBase, publicOrigin, rawPath, search);
    }
  }

  return buildDenyResponse(404, "not found");
}

export default {
  fetch(request: Request, env: Env, ctx?: ExecutionContextLike): Promise<Response> {
    return handleRequest(request, env, ctx);
  },
};
