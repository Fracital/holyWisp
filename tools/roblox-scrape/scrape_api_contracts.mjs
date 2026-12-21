#!/usr/bin/env node
/**
 * Read-only headless Chrome CDP scraper for Roblox web routes & API hosts.
 *
 * Captures:
 *  - Every XHR/fetch request + response per route (normalized URL pattern, method,
 *    sanitized request headers, request body key names, HTTP status, safe response
 *    headers, recursive JSON response schema — never raw payloads or secrets).
 *  - KEY NAMES ONLY (never values) of localStorage, sessionStorage, document.cookie.
 *  - Registered service workers, web fonts (family + src), icon/sprite/manifest URLs.
 *  - Direct read-only GET probes against public Roblox API hosts.
 *
 * Zero external dependencies — uses Node 22/24 built-in WebSocket and fetch.
 * Opens a single fresh CDP tab and closes ONLY that tab cleanly on exit.
 * Rate-limited to <= 2 requests/second, strictly sequential, read-only.
 *
 * Usage:
 *   node tools/roblox-scrape/scrape_api_contracts.mjs \
 *     --cdp http://127.0.0.1:9222 \
 *     --out-json docs/roblox-parity/api-contracts.json \
 *     --out-md docs/roblox-parity/ROUTES.md
 */

import fs from "node:fs";
import path from "node:path";
import http from "node:http";

const DEFAULT_ROUTES = [
  "/",
  "/home",
  "/catalog",
  "/games/1818",
  "/discover",
  "/library",
  "/avatar",
  "/avatar/editor",
  "/groups",
  "/marketplace",
  "/search/users",
  "/search",
  "/develop",
  "/create",
  "/plugins",
  "/docs",
  "/friends",
  "/messages",
  "/notifications",
  "/settings",
  "/membership",
  "/giftcards",
  "/codes",
  "/referrals",
];

// Read-only GET probes for the specified API hosts (no auth, no POSTs).
const API_HOST_PROBES = [
  { host: "api.roblox.com", path: "/marketplace/productinfo?assetId=1818" },
  { host: "api.roblox.com", path: "/users/get-by-username?username=Roblox" },
  { host: "apis.roblox.com", path: "/explore-api/v1/get-sorts?sessionId=00000000-0000-0000-0000-000000000000" },
  { host: "apis.roblox.com", path: "/universal-app-configuration/v1/behaviors/account-settings-ui/content" },
  { host: "apis.roblox.com", path: "/search-api/omni-search?searchQuery=classic&sessionId=00000000-0000-0000-0000-000000000000" },
  { host: "economy.roblox.com", path: "/v2/assets/1818/details" },
  { host: "economy.roblox.com", path: "/v1/assets/1818/resellers?limit=10" },
  { host: "auth.roblox.com", path: "/v2/passwords/current-status" },
  { host: "auth.roblox.com", path: "/v1/account/pin" },
  { host: "clientsettingscdn.roblox.com", path: "/v2/client-settings.json" },
  { host: "clientsettingscdn.roblox.com", path: "/v2/client-version.json" },
  { host: "clientsettingscdn.roblox.com", path: "/v2/client-version/WindowsPlayer" },
  { host: "clientsettingscdn.roblox.com", path: "/v2/settings/application/PCDesktopClient" },
];

const SENSITIVE_HEADER_RE = /(cookie|token|auth|secret|key|session|credential|password)/i;
const KEEP_RESPONSE_HEADER_RE = /^(content-type|cache-control|etag|vary|x-roblox-.*|roblox-.*|x-frame-options|content-security-policy|access-control-.*)$/i;

function parseArgs(argv) {
  const opts = {
    cdp: "http://127.0.0.1:9222",
    baseUrl: "https://www.roblox.com",
    outJson: "docs/roblox-parity/api-contracts.json",
    outMd: "docs/roblox-parity/ROUTES.md",
    settleMs: 4000,
    rateLimitMs: 800, // <= 1.25 req/s (strictly below 2 req/s limit)
    navTimeoutMs: 20000,
    routes: null,
    skipApiProbes: false,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--cdp") opts.cdp = argv[++i].replace(/\/+$/, "");
    else if (a === "--base-url") opts.baseUrl = argv[++i].replace(/\/+$/, "");
    else if (a === "--out-json") opts.outJson = argv[++i];
    else if (a === "--out-md") opts.outMd = argv[++i];
    else if (a === "--settle-ms") opts.settleMs = Number(argv[++i]);
    else if (a === "--rate-limit-ms") opts.rateLimitMs = Math.max(550, Number(argv[++i]));
    else if (a === "--routes") opts.routes = argv[++i].split(",").map((s) => s.trim()).filter(Boolean);
    else if (a === "--skip-api-probes") opts.skipApiProbes = true;
  }
  return opts;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function httpReq(urlStr, method = "GET") {
  return new Promise((resolve, reject) => {
    const u = new URL(urlStr);
    const req = http.request(
      {
        hostname: u.hostname,
        port: u.port || 80,
        path: u.pathname + u.search,
        method,
      },
      (res) => {
        const chunks = [];
        res.on("data", (c) => chunks.push(c));
        res.on("end", () =>
          resolve({
            status: res.statusCode,
            body: Buffer.concat(chunks).toString("utf8"),
          })
        );
      }
    );
    req.on("error", reject);
    req.end();
  });
}

async function openFreshTab(cdpBase) {
  const base = cdpBase.replace(/\/+$/, "");
  let res = await httpReq(`${base}/json/new?about:blank`, "PUT");
  if (res.status !== 200) {
    res = await httpReq(`${base}/json/new?about:blank`, "GET");
  }
  if (res.status !== 200) {
    throw new Error(`Failed to open CDP tab at ${base}: HTTP ${res.status} ${res.body}`);
  }
  return JSON.parse(res.body);
}

async function closeTab(cdpBase, targetId) {
  if (!targetId) return;
  const base = cdpBase.replace(/\/+$/, "");
  try {
    await httpReq(`${base}/json/close/${targetId}`, "GET");
  } catch {
    // Ignore cleanup errors if tab already closed.
  }
}

class CDPClient {
  constructor(wsUrl) {
    this.wsUrl = wsUrl;
    this.ws = null;
    this.nextId = 1;
    this.pending = new Map();
    this.listeners = new Map();
  }

  connect() {
    if (typeof globalThis.WebSocket !== "function") {
      throw new Error("Node.js >= 22 with built-in WebSocket is required");
    }
    return new Promise((resolve, reject) => {
      const ws = new globalThis.WebSocket(this.wsUrl);
      this.ws = ws;
      ws.addEventListener("open", () => resolve());
      ws.addEventListener("error", (ev) => {
        reject(new Error(`CDP WebSocket error: ${ev?.message || "connection failed"}`));
      });
      ws.addEventListener("message", (ev) => {
        let msg;
        try {
          msg = JSON.parse(
            typeof ev.data === "string" ? ev.data : Buffer.from(ev.data).toString("utf8")
          );
        } catch {
          return;
        }
        if (msg.id) {
          const p = this.pending.get(msg.id);
          if (p) {
            this.pending.delete(msg.id);
            if (msg.error) {
              p.reject(new Error(`CDP ${p.method}: ${JSON.stringify(msg.error)}`));
            } else {
              p.resolve(msg.result);
            }
          }
        } else if (msg.method) {
          const list = this.listeners.get(msg.method);
          if (list) {
            for (const fn of list) {
              try {
                fn(msg.params);
              } catch {
                // Keep listener dispatch resilient.
              }
            }
          }
        }
      });
    });
  }

  on(method, fn) {
    if (!this.listeners.has(method)) this.listeners.set(method, []);
    this.listeners.get(method).push(fn);
  }

  send(method, params = {}, timeoutMs = 20000) {
    return new Promise((resolve, reject) => {
      const id = this.nextId++;
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`CDP timeout after ${timeoutMs}ms on ${method}`));
      }, timeoutMs);
      this.pending.set(id, {
        method,
        resolve: (v) => {
          clearTimeout(timer);
          resolve(v);
        },
        reject: (e) => {
          clearTimeout(timer);
          reject(e);
        },
      });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  close() {
    for (const [, p] of this.pending) {
      p.reject(new Error("CDP connection closed"));
    }
    this.pending.clear();
    try {
      if (this.ws) this.ws.close();
    } catch {
      // Ignore.
    }
  }
}

// --- Schema inference & sanitization ---

function isPlainObject(v) {
  return v !== null && typeof v === "object" && !Array.isArray(v);
}

function mergeSchemas(a, b) {
  if (a === undefined) return b;
  if (b === undefined) return a;
  if (JSON.stringify(a) === JSON.stringify(b)) return a;

  if (typeof a === "string" && typeof b === "string") {
    const parts = new Set([...a.split("|"), ...b.split("|")]);
    if (parts.has("integer") && parts.has("number")) {
      parts.delete("integer");
    }
    return [...parts].sort().join("|");
  }

  if (Array.isArray(a) && Array.isArray(b)) {
    if (a.length === 0) return b;
    if (b.length === 0) return a;
    return [mergeSchemas(a[0], b[0])];
  }

  if (isPlainObject(a) && isPlainObject(b)) {
    const out = {};
    const keys = new Set([...Object.keys(a), ...Object.keys(b)]);
    for (const k of [...keys].sort()) {
      if (k in a && k in b) {
        out[k] = mergeSchemas(a[k], b[k]);
      } else if (k in a) {
        out[k] = a[k];
      } else {
        out[k] = b[k];
      }
    }
    return out;
  }

  // Fallback for heterogeneous types (e.g. object vs null)
  const describe = (x) => {
    if (typeof x === "string") return x;
    if (Array.isArray(x)) return "array";
    if (isPlainObject(x)) return "object";
    return typeof x;
  };
  if (b === "null" && (isPlainObject(a) || Array.isArray(a))) return a;
  if (a === "null" && (isPlainObject(b) || Array.isArray(b))) return b;
  const parts = new Set([describe(a), describe(b)]);
  return [...parts].sort().join("|");
}

function inferSchema(val, depth = 0) {
  if (val === null) return "null";
  if (val === undefined) return "undefined";
  const t = typeof val;
  if (t === "string") return "string";
  if (t === "boolean") return "boolean";
  if (t === "number") return Number.isInteger(val) ? "integer" : "number";
  if (depth >= 8) return Array.isArray(val) ? ["<max-depth>"] : "<max-depth>";

  if (Array.isArray(val)) {
    if (val.length === 0) return [];
    let merged;
    const limit = Math.min(val.length, 25);
    for (let i = 0; i < limit; i++) {
      merged = mergeSchemas(merged, inferSchema(val[i], depth + 1));
    }
    return [merged];
  }

  if (isPlainObject(val)) {
    const out = {};
    const keys = Object.keys(val).sort();
    // Cap huge dictionary objects (e.g. FFlags maps with 5000+ keys) cleanly
    if (keys.length > 80) {
      let valSchema;
      for (let i = 0; i < Math.min(keys.length, 50); i++) {
        valSchema = mergeSchemas(valSchema, inferSchema(val[keys[i]], depth + 1));
      }
      return {
        "<dynamicMapKeyCount>": "integer",
        "<sampleKeys>": keys.slice(0, 10),
        "<valueSchema>": valSchema,
      };
    }
    for (const k of keys) {
      out[k] = inferSchema(val[k], depth + 1);
    }
    return out;
  }

  return t;
}

function sanitizeRequestHeaders(headersObj) {
  const out = {};
  if (!headersObj || typeof headersObj !== "object") return out;
  for (const [k, v] of Object.entries(headersObj)) {
    const lk = k.toLowerCase();
    if (lk.startsWith(":")) continue;
    if (SENSITIVE_HEADER_RE.test(lk)) {
      out[lk] = "[REDACTED]";
    } else if (lk === "user-agent" || lk === "sec-ch-ua" || lk === "sec-ch-ua-platform" || lk === "sec-ch-ua-mobile") {
      // Omit noisy UA headers to keep contracts compact
      continue;
    } else {
      out[lk] = String(v).slice(0, 200);
    }
  }
  return out;
}

function sanitizeResponseHeaders(headersObj) {
  const out = {};
  if (!headersObj || typeof headersObj !== "object") return out;
  for (const [k, v] of Object.entries(headersObj)) {
    const lk = k.toLowerCase();
    if (SENSITIVE_HEADER_RE.test(lk)) continue;
    if (KEEP_RESPONSE_HEADER_RE.test(lk)) {
      out[lk] = String(v).slice(0, 200);
    }
  }
  return out;
}

function extractRequestBodyKeys(postData, headersObj) {
  if (!postData) return [];
  const ct = Object.entries(headersObj || {}).find(([k]) => k.toLowerCase() === "content-type")?.[1] || "";
  const trimmed = String(postData).trim();
  if (trimmed.startsWith("{") || trimmed.startsWith("[") || ct.includes("json")) {
    try {
      const parsed = JSON.parse(trimmed);
      if (isPlainObject(parsed)) return Object.keys(parsed).sort();
      if (Array.isArray(parsed)) {
        const keys = new Set();
        for (const item of parsed.slice(0, 10)) {
          if (isPlainObject(item)) {
            for (const k of Object.keys(item)) keys.add(k);
          }
        }
        return keys.size > 0 ? [`[].${[...keys].sort().join(",")}`] : ["<json-array>"];
      }
      return [`<json-${typeof parsed}>`];
    } catch {
      return ["<unparseable-json>"];
    }
  }
  if (ct.includes("x-www-form-urlencoded")) {
    try {
      const sp = new URLSearchParams(trimmed);
      return [...new Set([...sp.keys()])].sort();
    } catch {
      return ["<form-urlencoded>"];
    }
  }
  return [`<body:${(ct.split(";")[0] || "unknown").trim()}>`];
}

function sanitizeUrlForLog(urlStr) {
  if (!urlStr) return urlStr;
  return String(urlStr)
    .replace(/([?&](?:rlt|token|access_token|id_token|code|state|nonce|session|ticket|signature)=)[^&#\s]+/gi, "$1[REDACTED]")
    .replace(/(%26(?:rlt|token|access_token|id_token|code|state|nonce|session|ticket|signature)%3d)[^%&#\s]+/gi, "$1[REDACTED]")
    .replace(/(%2526(?:rlt|token|access_token|id_token|code|state|nonce|session|ticket|signature)%253d)[^%&#\s]+/gi, "$1[REDACTED]");
}

function normalizeUrlPattern(urlStr) {
  let u;
  try {
    u = new URL(urlStr);
  } catch {
    return { urlPattern: urlStr, host: "", pathPattern: urlStr, queryParamKeys: [] };
  }
  const segs = u.pathname.split("/").map((seg) => {
    if (!seg) return seg;
    if (/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i.test(seg)) return ":uuid";
    if (/^\d+$/.test(seg)) return ":id";
    if (/^\d+(,\d+)+$/.test(seg)) return ":ids";
    if (/^[0-9a-f]{24,}$/i.test(seg)) return ":hash";
    return seg;
  });
  const pathPattern = segs.join("/") || "/";
  const queryParamKeys = [...new Set([...u.searchParams.keys()])].sort();
  return {
    urlPattern: `${u.origin}${pathPattern}`,
    host: u.host,
    pathPattern,
    queryParamKeys,
  };
}

function isInterestingApiHost(host) {
  if (!host) return false;
  return (
    host === "roblox.com" ||
    host.endsWith(".roblox.com") ||
    host.endsWith(".rbxcdn.com")
  );
}

// --- In-page DOM / storage / font / sprite collector (KEY NAMES ONLY) ---

const PAGE_AUDIT_EXPR = `(async () => {
  const safeKeys = (storage) => {
    try {
      const keys = [];
      for (let i = 0; i < storage.length; i++) {
        const k = storage.key(i);
        if (k !== null) keys.push(k);
      }
      return keys.sort();
    } catch {
      return [];
    }
  };

  // Cookie KEY NAMES ONLY — never values!
  const cookieKeys = (() => {
    try {
      const raw = document.cookie || "";
      if (!raw.trim()) return [];
      const set = new Set();
      for (const part of raw.split(";")) {
        const idx = part.indexOf("=");
        const name = (idx >= 0 ? part.slice(0, idx) : part).trim();
        if (name) set.add(name);
      }
      return [...set].sort();
    } catch {
      return [];
    }
  })();

  // Service workers
  const serviceWorkers = [];
  try {
    if (navigator.serviceWorker && navigator.serviceWorker.getRegistrations) {
      const regs = await navigator.serviceWorker.getRegistrations();
      for (const r of regs) {
        serviceWorkers.push({
          scope: r.scope || null,
          scriptURL: (r.active || r.waiting || r.installing)?.scriptURL || null,
          state: (r.active || r.waiting || r.installing)?.state || null,
        });
      }
    }
  } catch {}

  // Web fonts (family + src from stylesheets & document.fonts)
  const fontsMap = new Map();
  try {
    for (const sheet of Array.from(document.styleSheets || [])) {
      let rules;
      try { rules = sheet.cssRules; } catch { continue; }
      if (!rules) continue;
      for (const rule of Array.from(rules)) {
        if (rule.type === CSSRule.FONT_FACE_RULE) {
          const family = (rule.style.getPropertyValue("font-family") || "").replace(/['"]/g, "").trim();
          const weight = (rule.style.getPropertyValue("font-weight") || "").trim();
          const style = (rule.style.getPropertyValue("font-style") || "").trim();
          const src = (rule.style.getPropertyValue("src") || "").trim();
          const urls = [];
          const re = /url\\((['"]?)([^'")]+)\\1\\)/g;
          let m;
          while ((m = re.exec(src)) !== null) {
            if (!m[2].startsWith("data:")) urls.push(m[2]);
          }
          const key = family + "|" + weight + "|" + style;
          if (!fontsMap.has(key)) {
            fontsMap.set(key, { family, weight, style, srcs: new Set() });
          }
          for (const u of urls) fontsMap.get(key).srcs.add(u);
        }
      }
    }
  } catch {}

  const loadedFontFamilies = new Set();
  try {
    if (document.fonts) {
      for (const f of document.fonts) {
        if (f.family) loadedFontFamilies.add(f.family.replace(/['"]/g, "").trim());
      }
    }
  } catch {}

  const fonts = [...fontsMap.values()].map((f) => ({
    family: f.family,
    weight: f.weight || "normal",
    style: f.style || "normal",
    srcs: [...f.srcs].sort(),
  }));

  // Icon / sprite / manifest URLs
  const iconAndSpriteUrls = new Set();
  try {
    for (const el of document.querySelectorAll('link[rel*="icon"], link[rel="manifest"], link[rel="apple-touch-icon"]')) {
      const href = el.getAttribute("href");
      if (href && !href.startsWith("data:")) {
        try { iconAndSpriteUrls.add(new URL(href, location.href).href); } catch { iconAndSpriteUrls.add(href); }
      }
    }
    for (const use of document.querySelectorAll("svg use")) {
      const href = use.getAttribute("href") || use.getAttribute("xlink:href");
      if (href && !href.startsWith("#") && !href.startsWith("data:")) {
        try { iconAndSpriteUrls.add(new URL(href.split("#")[0], location.href).href); } catch {}
      }
    }
    // Scan CSS rules for sprite / icon sheet URLs
    for (const sheet of Array.from(document.styleSheets || [])) {
      let rules;
      try { rules = sheet.cssRules; } catch { continue; }
      if (!rules) continue;
      for (const rule of Array.from(rules)) {
        const txt = rule.cssText || "";
        if (/(sprite|icon|logo|robux|favicon|manifest)/i.test(txt)) {
          const re = /url\\((['"]?)([^'")]+)\\1\\)/g;
          let m;
          while ((m = re.exec(txt)) !== null) {
            if (!m[2].startsWith("data:")) {
              try { iconAndSpriteUrls.add(new URL(m[2], sheet.href || location.href).href); } catch {}
            }
          }
        }
      }
    }
  } catch {}

  // Detect CAPTCHA / Arkose / FunCaptcha / challenge or login gate
  const bodyText = (document.body?.innerText || "").slice(0, 2000);
  const captchaDetected = Boolean(
    document.querySelector('iframe[src*="arkoselabs"], iframe[src*="funcaptcha"], iframe[src*="captcha"], #arkose-iframe') ||
    /verify you are human|funcaptcha|arkose/i.test(bodyText)
  );

  return {
    finalUrl: location.href,
    title: document.title || "",
    localStorageKeys: safeKeys(window.localStorage),
    sessionStorageKeys: safeKeys(window.sessionStorage),
    cookieKeys,
    serviceWorkers,
    fonts,
    loadedFontFamilies: [...loadedFontFamilies].sort(),
    iconAndSpriteUrls: [...iconAndSpriteUrls].sort(),
    captchaDetected,
  };
})()`;

// --- Main scraper ---

async function scrapeRoute(cdp, route, opts) {
  const targetUrl = `${opts.baseUrl}${route}`;
  const reqMap = new Map();
  const pendingBodyPromises = [];
  const networkFonts = new Set();
  const networkSprites = new Set();
  let docStatus = null;
  let docRedirectChain = [];

  const onReq = (params) => {
    const { requestId, request, type, redirectResponse } = params;
    if (type === "Document" && redirectResponse) {
      docRedirectChain.push({
        from: sanitizeUrlForLog(redirectResponse.url),
        status: redirectResponse.status,
        to: sanitizeUrlForLog(request.url),
      });
    }
    if (type === "Font") {
      networkFonts.add(request.url);
    }
    if (
      type === "Manifest" ||
      /(sprite|icon|logo|robux|favicon|manifest)/i.test(request.url)
    ) {
      if (!request.url.startsWith("data:")) networkSprites.add(request.url);
    }

    const existing = reqMap.get(requestId);
    reqMap.set(requestId, {
      requestId,
      url: request.url,
      method: request.method,
      type: type || existing?.type || "Other",
      requestHeaders: sanitizeRequestHeaders(request.headers),
      requestBodyKeys: extractRequestBodyKeys(request.postData, request.headers),
      status: null,
      mimeType: null,
      responseHeaders: {},
      responseSchema: null,
      errorText: null,
      finished: false,
    });
  };

  const onRes = (params) => {
    const { requestId, response, type } = params;
    if (type === "Document" && docStatus === null) {
      docStatus = response.status;
    }
    const rec = reqMap.get(requestId);
    if (!rec) return;
    rec.status = response.status;
    rec.mimeType = response.mimeType || "";
    rec.responseHeaders = sanitizeResponseHeaders(response.headers);
    if (type) rec.type = type;
  };

  const onFinished = (params) => {
    const { requestId } = params;
    const rec = reqMap.get(requestId);
    if (!rec) return;
    rec.finished = true;

    const isApi =
      rec.type === "XHR" ||
      rec.type === "Fetch" ||
      (rec.mimeType && rec.mimeType.includes("json"));
    if (!isApi) return;
    if (rec.status === 204 || rec.status === 304) return;

    const p = cdp
      .send("Network.getResponseBody", { requestId }, 8000)
      .then((res) => {
        if (!res || typeof res.body !== "string") return;
        const bodyStr = res.base64Encoded
          ? Buffer.from(res.body, "base64").toString("utf8")
          : res.body;
        const trimmed = bodyStr.trim();
        if (trimmed.startsWith("{") || trimmed.startsWith("[")) {
          try {
            const parsed = JSON.parse(trimmed);
            rec.responseSchema = inferSchema(parsed);
          } catch {
            rec.responseSchema = "<invalid-json>";
          }
        } else if (trimmed.length === 0) {
          rec.responseSchema = null;
        } else {
          rec.responseSchema = `<non-json:${(rec.mimeType || "text").split(";")[0]}>`;
        }
      })
      .catch(() => {
        // Response body may be evicted or unavailable for CORS/preflight/redirects.
      });
    pendingBodyPromises.push(p);
  };

  const onFailed = (params) => {
    const { requestId, errorText, blockedReason } = params;
    const rec = reqMap.get(requestId);
    if (!rec) return;
    rec.errorText = blockedReason ? `${errorText} (${blockedReason})` : errorText;
  };

  // Register per-route listeners cleanly
  cdp.listeners.set("Network.requestWillBeSent", [onReq]);
  cdp.listeners.set("Network.responseReceived", [onRes]);
  cdp.listeners.set("Network.loadingFinished", [onFinished]);
  cdp.listeners.set("Network.loadingFailed", [onFailed]);

  let loadResolved = false;
  const loadPromise = new Promise((resolve) => {
    const onLoad = () => {
      if (!loadResolved) {
        loadResolved = true;
        resolve();
      }
    };
    cdp.listeners.set("Page.loadEventFired", [onLoad]);
    setTimeout(() => {
      if (!loadResolved) {
        loadResolved = true;
        resolve();
      }
    }, opts.navTimeoutMs);
  });

  await cdp.send("Page.navigate", { url: targetUrl });
  await loadPromise;
  // Wait for post-load XHR/fetch bursts to settle
  await sleep(opts.settleMs);
  await Promise.allSettled(pendingBodyPromises);

  // Evaluate in-page audit (KEY NAMES ONLY)
  let pageAudit = {
    finalUrl: targetUrl,
    title: "",
    localStorageKeys: [],
    sessionStorageKeys: [],
    cookieKeys: [],
    serviceWorkers: [],
    fonts: [],
    loadedFontFamilies: [],
    iconAndSpriteUrls: [],
    captchaDetected: false,
  };
  try {
    const evalRes = await cdp.send(
      "Runtime.evaluate",
      {
        expression: PAGE_AUDIT_EXPR,
        awaitPromise: true,
        returnByValue: true,
      },
      12000
    );
    if (evalRes?.result?.value) {
      pageAudit = evalRes.result.value;
    }
  } catch (err) {
    pageAudit.auditError = String(err?.message || err);
  }

  // Merge network-observed fonts & sprites
  const allSprites = new Set([...(pageAudit.iconAndSpriteUrls || []), ...networkSprites]);
  pageAudit.iconAndSpriteUrls = [...allSprites].sort();
  pageAudit.networkFontUrls = [...networkFonts].sort();

  // Aggregate XHR / Fetch / JSON endpoints for this route
  const endpointMap = new Map();
  for (const rec of reqMap.values()) {
    const isApi =
      rec.type === "XHR" ||
      rec.type === "Fetch" ||
      (rec.mimeType && rec.mimeType.includes("json"));
    if (!isApi) continue;

    const norm = normalizeUrlPattern(rec.url);
    if (!isInterestingApiHost(norm.host)) continue;

    const key = `${rec.method} ${norm.urlPattern}`;
    const existing = endpointMap.get(key);
    if (!existing) {
      endpointMap.set(key, {
        urlPattern: norm.urlPattern,
        host: norm.host,
        pathPattern: norm.pathPattern,
        method: rec.method,
        statuses: rec.status !== null ? [rec.status] : [],
        queryParamKeys: norm.queryParamKeys,
        requestHeaders: rec.requestHeaders,
        requestBodyKeys: rec.requestBodyKeys,
        responseHeaders: rec.responseHeaders,
        responseSchema: rec.responseSchema,
        observedCount: 1,
        ...(rec.errorText ? { errorText: rec.errorText } : {}),
      });
    } else {
      existing.observedCount += 1;
      if (rec.status !== null && !existing.statuses.includes(rec.status)) {
        existing.statuses.push(rec.status);
        existing.statuses.sort((a, b) => a - b);
      }
      existing.queryParamKeys = [
        ...new Set([...existing.queryParamKeys, ...norm.queryParamKeys]),
      ].sort();
      existing.requestBodyKeys = [
        ...new Set([...existing.requestBodyKeys, ...rec.requestBodyKeys]),
      ].sort();
      if (rec.responseSchema !== null) {
        existing.responseSchema =
          existing.responseSchema === null
            ? rec.responseSchema
            : mergeSchemas(existing.responseSchema, rec.responseSchema);
      }
      Object.assign(existing.responseHeaders, rec.responseHeaders);
    }
  }

  const endpoints = [...endpointMap.values()].sort((a, b) =>
    a.urlPattern.localeCompare(b.urlPattern) || a.method.localeCompare(b.method)
  );

  // Format each endpoint with primary `status` field for contract compatibility
  const formattedEndpoints = endpoints.map((ep) => ({
    urlPattern: ep.urlPattern,
    method: ep.method,
    status: ep.statuses.length === 1 ? ep.statuses[0] : ep.statuses,
    queryParamKeys: ep.queryParamKeys,
    requestHeaders: ep.requestHeaders,
    requestBodyKeys: ep.requestBodyKeys,
    responseHeaders: ep.responseHeaders,
    responseSchema: ep.responseSchema,
    observedCount: ep.observedCount,
    ...(ep.errorText ? { errorText: ep.errorText } : {}),
  }));

  const redirected = pageAudit.finalUrl !== targetUrl && pageAudit.finalUrl !== `${targetUrl}/`;
  const authRequired = /\/login/i.test(pageAudit.finalUrl) && route !== "/login";

  return {
    route,
    endpoints: formattedEndpoints,
    meta: {
      requestedUrl: targetUrl,
      finalUrl: sanitizeUrlForLog(pageAudit.finalUrl),
      httpStatus: docStatus,
      title: pageAudit.title,
      redirected,
      redirectChain: docRedirectChain,
      authRequired,
      captchaDetected: pageAudit.captchaDetected,
      endpointCount: formattedEndpoints.length,
      storage: {
        localStorageKeys: pageAudit.localStorageKeys,
        sessionStorageKeys: pageAudit.sessionStorageKeys,
        cookieKeys: pageAudit.cookieKeys,
      },
      serviceWorkers: pageAudit.serviceWorkers,
      fonts: pageAudit.fonts,
      loadedFontFamilies: pageAudit.loadedFontFamilies,
      networkFontUrls: pageAudit.networkFontUrls,
      iconAndSpriteUrls: pageAudit.iconAndSpriteUrls,
    },
  };
}

async function probeApiHosts(opts) {
  const results = {};
  for (const probe of API_HOST_PROBES) {
    const url = `https://${probe.host}${probe.path}`;
    const norm = normalizeUrlPattern(url);
    const entry = {
      urlPattern: norm.urlPattern,
      method: "GET",
      status: null,
      queryParamKeys: norm.queryParamKeys,
      requestHeaders: { accept: "application/json" },
      requestBodyKeys: [],
      responseHeaders: {},
      responseSchema: null,
      note: null,
    };

    try {
      const controller = new AbortController();
      const timer = setTimeout(() => controller.abort(), 12000);
      const res = await fetch(url, {
        method: "GET",
        redirect: "manual",
        headers: {
          accept: "application/json, text/plain, */*",
          "user-agent":
            "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/134.0.0.0 Safari/537.36",
        },
        signal: controller.signal,
      });
      clearTimeout(timer);

      entry.status = res.status;
      const rawHeaders = {};
      res.headers.forEach((v, k) => {
        rawHeaders[k] = v;
      });
      entry.responseHeaders = sanitizeResponseHeaders(rawHeaders);

      const text = await res.text();
      const trimmed = text.trim();
      if (trimmed.startsWith("{") || trimmed.startsWith("[")) {
        try {
          entry.responseSchema = inferSchema(JSON.parse(trimmed));
        } catch {
          entry.responseSchema = "<invalid-json>";
        }
      } else if (trimmed.length === 0) {
        entry.responseSchema = null;
      } else {
        const ct = (res.headers.get("content-type") || "text").split(";")[0];
        entry.responseSchema = `<non-json:${ct}>`;
      }
      if (res.status >= 300 && res.status < 400) {
        const loc = res.headers.get("location");
        if (loc) entry.note = `redirect -> ${loc}`;
      }
    } catch (err) {
      entry.note = `fetch error: ${String(err?.message || err)}`;
    }

    if (!results[probe.host]) results[probe.host] = [];
    results[probe.host].push(entry);
    console.log(`  [api-probe] GET ${url} -> ${entry.status ?? "ERR"}`);
    await sleep(opts.rateLimitMs);
  }
  return results;
}

function summarizeTopKeys(schema) {
  if (schema === null || schema === undefined) return "—";
  if (typeof schema === "string") return schema;
  if (Array.isArray(schema)) {
    if (schema.length === 0) return "[]";
    const inner = schema[0];
    if (isPlainObject(inner)) {
      const ks = Object.keys(inner).slice(0, 6);
      return `[{${ks.join(", ")}${Object.keys(inner).length > 6 ? ", …" : ""}}]`;
    }
    return `[${summarizeTopKeys(inner)}]`;
  }
  if (isPlainObject(schema)) {
    const ks = Object.keys(schema).slice(0, 8);
    return `{${ks.join(", ")}${Object.keys(schema).length > 8 ? ", …" : ""}}`;
  }
  return String(schema);
}

function buildRoutesMarkdown(output) {
  const lines = [];
  lines.push("# Roblox Live Route & API Contract Map");
  lines.push("");
  lines.push(`Captured: \`${output.meta.capturedAt}\`  `);
  lines.push(
    `Routes scraped: **${output.meta.routeCount}** | Unique endpoints: **${output.meta.uniqueEndpointCount}** | API hosts probed: **${Object.keys(output.apiHosts).length}**  `
  );
  lines.push(
    `Mode: Unauthenticated read-only headless Chrome CDP (rate-limited <= 2 req/s, zero cookies/tokens logged, key names only).`
  );
  lines.push("");

  // 1. Route Overview Table
  lines.push("## 1. Route Map Overview");
  lines.push("");
  lines.push("| Route | HTTP | Final URL | Auth Gate / Notes | XHR/Fetch Endpoints |");
  lines.push("| --- | --- | --- | --- | ---: |");
  for (const [route, meta] of Object.entries(output.routeMetadata)) {
    const notes = [];
    if (meta.authRequired) notes.push("redirects to login");
    else if (meta.redirected) notes.push("redirected");
    if (meta.captchaDetected) notes.push("CAPTCHA/challenge detected");
    if (meta.title) notes.push(`title: \`${meta.title.replace(/\|/g, "\\|").slice(0, 48)}\``);
    lines.push(
      `| \`${route}\` | ${meta.httpStatus ?? "—"} | \`${meta.finalUrl}\` | ${notes.join("; ") || "—"} | ${meta.endpointCount} |`
    );
  }
  lines.push("");

  // 2. Deduplicated Endpoint Table
  lines.push("## 2. Deduplicated Endpoint Table (Browser XHR/Fetch + Direct API Probes)");
  lines.push("");
  lines.push("| Method | URL Pattern | Status | Query Keys | Body Keys | Top-Level Response Schema | Observed On |");
  lines.push("| --- | --- | --- | --- | --- | --- | --- |");

  const globalEps = new Map();
  for (const [route, eps] of Object.entries(output.routes)) {
    for (const ep of eps) {
      const k = `${ep.method} ${ep.urlPattern}`;
      if (!globalEps.has(k)) {
        globalEps.set(k, {
          method: ep.method,
          urlPattern: ep.urlPattern,
          statuses: new Set(Array.isArray(ep.status) ? ep.status : [ep.status]),
          queryParamKeys: new Set(ep.queryParamKeys || []),
          requestBodyKeys: new Set(ep.requestBodyKeys || []),
          responseSchema: ep.responseSchema,
          sources: new Set([route]),
        });
      } else {
        const g = globalEps.get(k);
        for (const s of Array.isArray(ep.status) ? ep.status : [ep.status]) g.statuses.add(s);
        for (const q of ep.queryParamKeys || []) g.queryParamKeys.add(q);
        for (const b of ep.requestBodyKeys || []) g.requestBodyKeys.add(b);
        if (ep.responseSchema !== null) {
          g.responseSchema =
            g.responseSchema === null
              ? ep.responseSchema
              : mergeSchemas(g.responseSchema, ep.responseSchema);
        }
        g.sources.add(route);
      }
    }
  }
  for (const [host, eps] of Object.entries(output.apiHosts)) {
    for (const ep of eps) {
      const k = `${ep.method} ${ep.urlPattern}`;
      if (!globalEps.has(k)) {
        globalEps.set(k, {
          method: ep.method,
          urlPattern: ep.urlPattern,
          statuses: new Set([ep.status]),
          queryParamKeys: new Set(ep.queryParamKeys || []),
          requestBodyKeys: new Set(ep.requestBodyKeys || []),
          responseSchema: ep.responseSchema,
          sources: new Set([`probe:${host}`]),
        });
      } else {
        const g = globalEps.get(k);
        g.statuses.add(ep.status);
        g.sources.add(`probe:${host}`);
      }
    }
  }

  const sortedGlobal = [...globalEps.values()].sort((a, b) =>
    a.urlPattern.localeCompare(b.urlPattern) || a.method.localeCompare(b.method)
  );
  for (const g of sortedGlobal) {
    const st = [...g.statuses].filter((x) => x !== null && x !== undefined).join(", ") || "—";
    const qk = [...g.queryParamKeys].join(", ") || "—";
    const bk = [...g.requestBodyKeys].join(", ") || "—";
    const sc = summarizeTopKeys(g.responseSchema).replace(/\|/g, "\\|");
    const srcArr = [...g.sources];
    const srcStr = srcArr.length > 4 ? `${srcArr.slice(0, 4).join(", ")} (+${srcArr.length - 4})` : srcArr.join(", ");
    lines.push(
      `| \`${g.method}\` | \`${g.urlPattern}\` | ${st} | \`${qk}\` | \`${bk}\` | \`${sc}\` | ${srcStr} |`
    );
  }
  lines.push("");

  // 3. Per-Route Details
  lines.push("## 3. Route-by-Route Observed Endpoints");
  lines.push("");
  for (const [route, eps] of Object.entries(output.routes)) {
    const meta = output.routeMetadata[route];
    lines.push(`### \`${route}\``);
    lines.push(`- **Final URL:** \`${meta.finalUrl}\` (HTTP \`${meta.httpStatus ?? "—"}\`)`);
    if (meta.redirectChain?.length) {
      lines.push(
        `- **Redirects:** ${meta.redirectChain.map((r) => `\`${r.status}\` -> \`${r.to}\``).join(" => ")}`
      );
    }
    if (meta.authRequired) lines.push("- **Note:** Unauthenticated request redirected to login.");
    if (meta.captchaDetected) lines.push("- **Note:** CAPTCHA / challenge element detected (not interacted with).");
    if (eps.length === 0) {
      lines.push("- **Observed XHR/Fetch endpoints:** none");
    } else {
      lines.push(`- **Observed XHR/Fetch endpoints (${eps.length}):**`);
      for (const ep of eps) {
        const st = Array.isArray(ep.status) ? ep.status.join("/") : ep.status ?? "—";
        lines.push(
          `  - \`${ep.method}\` \`${ep.urlPattern}\` -> \`${st}\` \`${summarizeTopKeys(ep.responseSchema)}\``
        );
      }
    }
    lines.push("");
  }

  // 4. Direct API Host Probes
  lines.push("## 4. Direct Read-Only API Host Probes");
  lines.push("");
  for (const [host, eps] of Object.entries(output.apiHosts)) {
    lines.push(`### \`${host}\``);
    for (const ep of eps) {
      const note = ep.note ? ` (${ep.note})` : "";
      lines.push(
        `- \`${ep.method}\` \`${ep.urlPattern}\` -> HTTP \`${ep.status ?? "ERR"}\`${note} — \`${summarizeTopKeys(ep.responseSchema)}\``
      );
    }
    lines.push("");
  }

  // 5. Client-Side Storage, Cookies, Service Workers, Fonts, Icons/Sprites (KEY NAMES ONLY)
  lines.push("## 5. Client-Side Inventory (Key Names Only — Zero Values Logged)");
  lines.push("");
  const inv = output.globalInventory;
  lines.push(`- **\`localStorage\` keys (${inv.localStorageKeys.length}):** ${inv.localStorageKeys.map((k) => `\`${k}\``).join(", ") || "none"}`);
  lines.push(`- **\`sessionStorage\` keys (${inv.sessionStorageKeys.length}):** ${inv.sessionStorageKeys.map((k) => `\`${k}\``).join(", ") || "none"}`);
  lines.push(`- **\`document.cookie\` keys (${inv.cookieKeys.length}):** ${inv.cookieKeys.map((k) => `\`${k}\``).join(", ") || "none"}`);
  lines.push(`- **Service workers (${inv.serviceWorkers.length}):** ${inv.serviceWorkers.length ? inv.serviceWorkers.map((sw) => `\`${sw.scriptURL}\` (scope \`${sw.scope}\`, ${sw.state})`).join(", ") : "none"}`);
  lines.push(`- **Loaded font families (${inv.loadedFontFamilies.length}):** ${inv.loadedFontFamilies.map((f) => `\`${f}\``).join(", ") || "none"}`);
  lines.push("");

  if (inv.fonts.length) {
    lines.push("### Web Fonts (`@font-face`)");
    lines.push("");
    lines.push("| Family | Weight | Style | Sources |");
    lines.push("| --- | --- | --- | --- |");
    for (const f of inv.fonts) {
      lines.push(`| \`${f.family}\` | ${f.weight} | ${f.style} | ${f.srcs.map((s) => `\`${s}\``).join("<br>") || "—"} |`);
    }
    lines.push("");
  }

  if (inv.networkFontUrls.length) {
    lines.push("### Network Font URLs");
    lines.push("");
    for (const u of inv.networkFontUrls) {
      lines.push(`- \`${u}\``);
    }
    lines.push("");
  }

  if (inv.iconAndSpriteUrls.length) {
    lines.push("### Icon, Sprite & Manifest URLs");
    lines.push("");
    for (const u of inv.iconAndSpriteUrls) {
      lines.push(`- \`${u}\``);
    }
    lines.push("");
  }

  return lines.join("\n");
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  const routes = opts.routes || DEFAULT_ROUTES;

  let tab = null;
  let cdp = null;
  let cleanedUp = false;
  const cleanup = async () => {
    if (cleanedUp) return;
    cleanedUp = true;
    try {
      if (cdp) cdp.close();
    } catch {}
    if (tab?.id) {
      await closeTab(opts.cdp, tab.id);
    }
  };

  process.on("SIGINT", async () => {
    await cleanup();
    process.exit(130);
  });
  process.on("SIGTERM", async () => {
    await cleanup();
    process.exit(143);
  });

  const routeContracts = {};
  const routeMetadata = {};

  try {
    console.log(`Opening fresh CDP tab at ${opts.cdp} ...`);
    tab = await openFreshTab(opts.cdp);
    cdp = new CDPClient(tab.webSocketDebuggerUrl);
    await cdp.connect();

    await cdp.send("Page.enable");
    await cdp.send("Network.enable", { maxPostDataSize: 65536 });
    await cdp.send("Runtime.enable");
    await cdp.send("Emulation.setDeviceMetricsOverride", {
      width: 1280,
      height: 800,
      deviceScaleFactor: 1,
      mobile: false,
    });

    for (let i = 0; i < routes.length; i++) {
      const route = routes[i];
      console.log(`[${i + 1}/${routes.length}] Scraping ${opts.baseUrl}${route} ...`);
      const res = await scrapeRoute(cdp, route, opts);
      routeContracts[route] = res.endpoints;
      routeMetadata[route] = res.meta;
      console.log(
        `  -> HTTP ${res.meta.httpStatus ?? "?"} | final=${res.meta.finalUrl} | endpoints=${res.endpoints.length} | ls=${res.meta.storage.localStorageKeys.length} | cookies=${res.meta.storage.cookieKeys.length}`
      );
      if (i + 1 < routes.length) {
        await sleep(opts.rateLimitMs);
      }
    }
  } finally {
    await cleanup();
  }

  const apiHosts = opts.skipApiProbes ? {} : await probeApiHosts(opts);

  // Build global deduplicated inventory (KEY NAMES ONLY)
  const lsSet = new Set();
  const ssSet = new Set();
  const ckSet = new Set();
  const swMap = new Map();
  const fontMap = new Map();
  const loadedFonts = new Set();
  const netFonts = new Set();
  const sprites = new Set();
  const uniqueEpKeys = new Set();
  const discoveredHosts = new Set();

  for (const [route, eps] of Object.entries(routeContracts)) {
    for (const ep of eps) {
      uniqueEpKeys.add(`${ep.method} ${ep.urlPattern}`);
      try {
        discoveredHosts.add(new URL(ep.urlPattern).host);
      } catch {}
    }
    const m = routeMetadata[route];
    for (const k of m.storage.localStorageKeys) lsSet.add(k);
    for (const k of m.storage.sessionStorageKeys) ssSet.add(k);
    for (const k of m.storage.cookieKeys) ckSet.add(k);
    for (const sw of m.serviceWorkers) swMap.set(`${sw.scope}|${sw.scriptURL}`, sw);
    for (const f of m.fonts) {
      const fk = `${f.family}|${f.weight}|${f.style}`;
      if (!fontMap.has(fk)) fontMap.set(fk, { family: f.family, weight: f.weight, style: f.style, srcs: new Set() });
      for (const s of f.srcs) fontMap.get(fk).srcs.add(s);
    }
    for (const lf of m.loadedFontFamilies) loadedFonts.add(lf);
    for (const nf of m.networkFontUrls) netFonts.add(nf);
    for (const sp of m.iconAndSpriteUrls) sprites.add(sp);
  }
  for (const [host, eps] of Object.entries(apiHosts)) {
    discoveredHosts.add(host);
    for (const ep of eps) {
      uniqueEpKeys.add(`${ep.method} ${ep.urlPattern}`);
    }
  }

  const output = {
    meta: {
      capturedAt: new Date().toISOString(),
      baseUrl: opts.baseUrl,
      routeCount: routes.length,
      uniqueEndpointCount: uniqueEpKeys.size,
      apiHostsProbed: Object.keys(apiHosts).length,
      rateLimitMs: opts.rateLimitMs,
      settleMs: opts.settleMs,
      authMode: "unauthenticated-read-only",
    },
    routes: routeContracts,
    apiHosts,
    routeMetadata,
    globalInventory: {
      discoveredApiHosts: [...discoveredHosts].sort(),
      localStorageKeys: [...lsSet].sort(),
      sessionStorageKeys: [...ssSet].sort(),
      cookieKeys: [...ckSet].sort(),
      serviceWorkers: [...swMap.values()],
      loadedFontFamilies: [...loadedFonts].sort(),
      fonts: [...fontMap.values()]
        .map((f) => ({ family: f.family, weight: f.weight, style: f.style, srcs: [...f.srcs].sort() }))
        .sort((a, b) => a.family.localeCompare(b.family) || a.weight.localeCompare(b.weight)),
      networkFontUrls: [...netFonts].sort(),
      iconAndSpriteUrls: [...sprites].sort(),
    },
  };

  fs.mkdirSync(path.dirname(opts.outJson), { recursive: true });
  fs.writeFileSync(opts.outJson, JSON.stringify(output, null, 2) + "\n", "utf8");
  fs.mkdirSync(path.dirname(opts.outMd), { recursive: true });
  fs.writeFileSync(opts.outMd, buildRoutesMarkdown(output) + "\n", "utf8");

  console.log(
    `Done! Routes=${output.meta.routeCount}, UniqueEndpoints=${output.meta.uniqueEndpointCount}`
  );
  console.log(`Wrote ${opts.outJson} and ${opts.outMd}`);
  process.exit(0);
}

main().catch((err) => {
  console.error("FATAL:", err);
  process.exit(1);
});
