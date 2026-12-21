#!/usr/bin/env node
"use strict";

/**
 * Side-by-side visual + geometry comparison harness for the Astro 1:1 rebuild.
 *
 * Uses the live CDP browser on http://127.0.0.1:9222 and `ws` from
 * /home/dev/src/roblox/node_modules/ws (no local npm install).
 */

const fs = require("fs");
const path = require("path");
const http = require("http");
const { execFileSync } = require("child_process");
const { createRequire } = require("module");

const req = createRequire("/home/dev/src/roblox/node_modules/");
const WebSocket = req("ws");

const DEFAULT_ROUTES = [
  "/home",
  "/charts",
  "/catalog",
  "/my/avatar",
  "/users/friends",
  "/communities",
  "/transactions",
  "/inventory",
  "/trades",
  "/users/1/profile",
];

const VIEWPORT = { width: 1920, height: 1080, deviceScaleFactor: 1, mobile: false };
const SCRIPT_DIR = __dirname;
const DIFF_PY = path.join(SCRIPT_DIR, "diff.py");

const MIME_TYPES = {
  ".html": "text/html; charset=utf-8",
  ".htm": "text/html; charset=utf-8",
  ".css": "text/css; charset=utf-8",
  ".js": "text/javascript; charset=utf-8",
  ".mjs": "text/javascript; charset=utf-8",
  ".json": "application/json; charset=utf-8",
  ".svg": "image/svg+xml",
  ".png": "image/png",
  ".jpg": "image/jpeg",
  ".jpeg": "image/jpeg",
  ".webp": "image/webp",
  ".gif": "image/gif",
  ".ico": "image/x-icon",
  ".woff": "font/woff",
  ".woff2": "font/woff2",
  ".ttf": "font/ttf",
  ".otf": "font/otf",
  ".wasm": "application/wasm",
  ".txt": "text/plain; charset=utf-8",
};

function parseArgs(argv) {
  const opts = {
    dist: path.resolve(SCRIPT_DIR, "../roblox-astro/dist"),
    out: path.resolve(SCRIPT_DIR, "out"),
    cdp: "http://127.0.0.1:9222",
    routes: DEFAULT_ROUTES.slice(),
    settleMs: 3500,
    oursSettleMs: 900,
    threshold: 12,
    timeoutMs: 45000,
    skipLive: false,
    maxHeight: null,
  };

  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    const next = () => {
      if (i + 1 >= argv.length) throw new Error(`Missing value for ${a}`);
      return argv[++i];
    };
    if (a === "--dist") opts.dist = path.resolve(next());
    else if (a === "--out") opts.out = path.resolve(next());
    else if (a === "--cdp") opts.cdp = next().replace(/\/+$/, "");
    else if (a === "--routes")
      opts.routes = next()
        .split(",")
        .map((r) => r.trim())
        .filter(Boolean)
        .map((r) => (r.startsWith("/") ? r : "/" + r));
    else if (a === "--settle-ms") opts.settleMs = Number(next());
    else if (a === "--ours-settle-ms") opts.oursSettleMs = Number(next());
    else if (a === "--threshold") opts.threshold = Number(next());
    else if (a === "--timeout-ms") opts.timeoutMs = Number(next());
    else if (a === "--max-height") opts.maxHeight = Number(next());
    else if (a === "--skip-live") opts.skipLive = true;
    else if (a === "--help" || a === "-h") {
      console.log(
        "Usage: node compare.cjs [--dist DIR] [--out DIR] [--cdp URL] [--routes /home,...] " +
          "[--settle-ms 3500] [--ours-settle-ms 900] [--threshold 12] [--max-height PX] [--skip-live]"
      );
      process.exit(0);
    } else {
      throw new Error(`Unknown argument: ${a}`);
    }
  }
  return opts;
}

function httpRequest(urlStr, method = "GET") {
  return new Promise((resolve, reject) => {
    const u = new URL(urlStr);
    const reqHttp = http.request(
      {
        hostname: u.hostname,
        port: u.port || 80,
        path: u.pathname + u.search,
        method,
      },
      (res) => {
        const chunks = [];
        res.on("data", (c) => chunks.push(c));
        res.on("end", () => {
          resolve({
            status: res.statusCode || 0,
            body: Buffer.concat(chunks).toString("utf8"),
          });
        });
      }
    );
    reqHttp.on("error", reject);
    reqHttp.end();
  });
}

async function openTarget(cdpBase) {
  let res = await httpRequest(`${cdpBase}/json/new?about:blank`, "PUT");
  if (res.status < 200 || res.status >= 300) {
    res = await httpRequest(`${cdpBase}/json/new?about:blank`, "GET");
  }
  if (res.status < 200 || res.status >= 300) {
    throw new Error(`Failed to open CDP target: HTTP ${res.status} ${res.body}`);
  }
  return JSON.parse(res.body);
}

async function closeTarget(cdpBase, targetId) {
  if (!targetId) return;
  try {
    await httpRequest(`${cdpBase}/json/close/${encodeURIComponent(targetId)}`, "GET");
  } catch {
    // Ignore close errors during teardown.
  }
}

class CdpSession {
  constructor(wsUrl) {
    this.wsUrl = wsUrl;
    this.ws = null;
    this.nextId = 1;
    this.pending = new Map();
  }

  connect() {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(this.wsUrl, { maxPayload: 128 * 1024 * 1024 });
      this.ws = ws;
      ws.once("open", () => resolve());
      ws.once("error", (err) => reject(err));
      ws.on("message", (data) => {
        let msg;
        try {
          msg = JSON.parse(data.toString("utf8"));
        } catch {
          return;
        }
        if (msg.id && this.pending.has(msg.id)) {
          const { resolve: res, reject: rej, timer } = this.pending.get(msg.id);
          clearTimeout(timer);
          this.pending.delete(msg.id);
          if (msg.error) rej(new Error(msg.error.message || JSON.stringify(msg.error)));
          else res(msg.result);
        }
      });
      ws.on("close", () => {
        for (const [, entry] of this.pending) {
          clearTimeout(entry.timer);
          entry.reject(new Error("CDP WebSocket closed"));
        }
        this.pending.clear();
      });
    });
  }

  send(method, params = {}, timeoutMs = 30000) {
    return new Promise((resolve, reject) => {
      const id = this.nextId++;
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`CDP timeout on ${method}`));
      }, timeoutMs);
      this.pending.set(id, { resolve, reject, timer });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  close() {
    if (this.ws) {
      try {
        this.ws.close();
      } catch {
        // Ignore close error.
      }
      this.ws = null;
    }
  }
}

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

function startStaticServer(distDir) {
  const root = path.resolve(distDir);
  const server = http.createServer((reqHttp, res) => {
    try {
      const reqUrl = new URL(reqHttp.url || "/", "http://127.0.0.1");
      let urlPath = decodeURIComponent(reqUrl.pathname);
      if (urlPath.includes("\0")) {
        res.writeHead(400);
        res.end("bad request");
        return;
      }

      const rel = urlPath.replace(/^\/+/, "");
      let candidate = path.resolve(root, rel);
      if (candidate !== root && !candidate.startsWith(root + path.sep)) {
        res.writeHead(403);
        res.end("forbidden");
        return;
      }

      let filePath = null;
      if (urlPath.startsWith("/roblox/") || urlPath.startsWith("/rcc/")) {
        res.writeHead(404, { "Content-Type": "application/json; charset=utf-8" });
        res.end('{"error":"not_found"}');
        return;
      }
      if (fs.existsSync(candidate) && fs.statSync(candidate).isFile()) {
        filePath = candidate;
      } else if (fs.existsSync(path.join(candidate, "index.html"))) {
        filePath = path.join(candidate, "index.html");
      } else if (fs.existsSync(candidate + ".html")) {
        filePath = candidate + ".html";
      } else {
        // Dynamic SPA fallback for routes like /users/1/profile or /games/12345.
        const fallback = path.join(root, "index.html");
        const homeFallback = path.join(root, "home", "index.html");
        if (fs.existsSync(fallback)) filePath = fallback;
        else if (fs.existsSync(homeFallback)) filePath = homeFallback;
      }

      if (!filePath) {
        res.writeHead(404, { "Content-Type": "text/plain; charset=utf-8" });
        res.end("not found");
        return;
      }

      const ext = path.extname(filePath).toLowerCase();
      const contentType = MIME_TYPES[ext] || "application/octet-stream";
      const data = fs.readFileSync(filePath);
      res.writeHead(200, {
        "Content-Type": contentType,
        "Content-Length": data.length,
        "Cache-Control": "no-cache",
      });
      res.end(data);
    } catch (err) {
      res.writeHead(500, { "Content-Type": "text/plain; charset=utf-8" });
      res.end(String(err));
    }
  });

  return new Promise((resolve, reject) => {
    server.on("error", reject);
    server.listen(0, "127.0.0.1", () => {
      const addr = server.address();
      resolve({ server, port: addr.port, baseUrl: `http://127.0.0.1:${addr.port}` });
    });
  });
}

// Executed inside the browser page via Runtime.evaluate.
const EXTRACT_GEOMETRY_EXPR = `(() => {
  const round = (n) => Math.round(n * 10) / 10;
  function rectOf(el) {
    if (!el) return null;
    const r = el.getBoundingClientRect();
    if (r.width === 0 && r.height === 0) return null;
    return {
      x: round(r.left + window.scrollX),
      y: round(r.top + window.scrollY),
      width: round(r.width),
      height: round(r.height),
      tag: el.tagName.toLowerCase(),
      id: el.id || "",
      className: typeof el.className === "string" ? el.className.slice(0, 120) : "",
    };
  }
  function firstVisible(selectors, minW = 1, minH = 1) {
    for (const sel of selectors) {
      const els = document.querySelectorAll(sel);
      for (const el of els) {
        const r = el.getBoundingClientRect();
        const st = window.getComputedStyle(el);
        if (st.display === "none" || st.visibility === "hidden" || Number(st.opacity) === 0) continue;
        if (r.width >= minW && r.height >= minH) return el;
      }
    }
    return null;
  }

  const navEl = firstVisible([
    "#header",
    ".rbx-header",
    "header[role='banner']",
    "[role='banner']",
    "header",
    ".top-nav",
    "nav.top-nav",
  ], 100, 20);

  const sidebarEl = firstVisible([
    ".left-nav",
    "#navigation",
    ".rbx-left-col",
    ".left-col-list",
    "[data-testid*='sidebar']",
    "aside",
    ".sidebar",
    "nav.sidebar",
  ], 40, 100);

  const mainEl = firstVisible([
    "#container-main",
    ".container-main",
    "main",
    "[role='main']",
    ".content",
    "#content",
  ], 100, 100);

  const cardEl = firstVisible([
    ".game-card-container",
    ".game-card",
    ".list-item.game-card",
    ".item-card-container",
    ".item-card",
    ".catalog-card",
    ".avatar-card-container",
    ".friend-card",
    ".group-card",
    "[data-testid*='game-card']",
    "[data-testid*='card']",
    ".game-tile",
    "main article",
    "[class*='card-container']",
    "[class*='game-card']",
    "[class*='item-card']",
    ".card",
  ], 60, 60);

  let thumbEl = null;
  if (cardEl) {
    thumbEl = cardEl.querySelector(
      ".thumbnail-2d-container, .game-card-thumb-container, .item-card-thumb-container, [class*='thumbnail'], [class*='thumb'], img"
    );
  }
  if (!thumbEl) {
    thumbEl = firstVisible([
      ".game-card-thumb-container",
      ".item-card-thumb-container",
      ".thumbnail-2d-container",
      "[class*='game-card'] img",
      "main img",
    ], 40, 40);
  }

  const drawerEl = firstVisible([
    ".react-chat-root",
    "#chat-container",
    ".chat-container",
    ".chat-main",
    "[data-testid*='chat-drawer']",
    "[class*='chat-drawer']",
    "[class*='chat-container']",
    ".chat-windows-header",
  ], 40, 20);

  // Heuristic regions with user-specific / dynamic content on live Roblox
  // (logged-in avatar headshot, profile name/bio banner, ad iframes).
  const ignoreBoxes = [];
  const ignoreSelectors = [
    ".nav-setting-highlight",
    "#nav-profile",
    ".age-bracket-label",
    "[data-testid='navigation-profile-link']",
    ".user-headshot",
    ".avatar-headshot",
    ".roblox-user-card",
    ".header-user-section",
    ".ad-container",
    "iframe[src*='ads']",
    ".abp",
    ".profile-header-content",
    ".rbx-text-overflow.font-header-1",
    ".nav-robux-icon",
    "#nav-robux-amount",
    "#nav-robux-balance",
    ".notification-stream-icon",
  ];
  for (const sel of ignoreSelectors) {
    for (const el of document.querySelectorAll(sel)) {
      const box = rectOf(el);
      if (box && box.width > 0 && box.height > 0) {
        ignoreBoxes.push({ x: box.x, y: box.y, width: box.width, height: box.height, reason: sel });
      }
    }
  }

  // Ignore user-specific / dynamic avatar headshot images (not the entire catalog/game grid).
  for (const img of document.querySelectorAll("img")) {
    const src = img.getAttribute("src") || "";
    const alt = (img.getAttribute("alt") || "").toLowerCase();
    const cls = (typeof img.className === "string" ? img.className : "").toLowerCase();
    const isUserSpecific =
      /avatar-headshot|headshot|user-avatar/i.test(src) ||
      /avatar|headshot/.test(alt) ||
      /avatar|headshot/.test(cls);
    if (isUserSpecific) {
      const r = img.getBoundingClientRect();
      if (r.width >= 16 && r.height >= 16) {
        ignoreBoxes.push({
          x: round(r.left + window.scrollX),
          y: round(r.top + window.scrollY),
          width: round(r.width),
          height: round(r.height),
          reason: "user-avatar-img",
        });
      }
    }
  }

  return {
    url: location.href,
    title: document.title,
    scrollWidth: document.documentElement.scrollWidth,
    scrollHeight: document.documentElement.scrollHeight,
    landmarks: {
      nav: rectOf(navEl),
      sidebar: rectOf(sidebarEl),
      main: rectOf(mainEl),
      firstCard: rectOf(cardEl),
      firstThumbnail: rectOf(thumbEl),
      chatDrawer: rectOf(drawerEl),
    },
    ignoreBoxes,
  };
})()`;

async function capturePage(cdpBase, url, pngPath, settleMs, timeoutMs) {
  const target = await openTarget(cdpBase);
  const session = new CdpSession(target.webSocketDebuggerUrl);
  try {
    await session.connect();
    await session.send("Page.enable");
    await session.send("Runtime.enable");
    await session.send("Emulation.setDeviceMetricsOverride", VIEWPORT);
    try {
      await session.send("Page.navigate", { url }, Math.max(45000, timeoutMs));
    } catch (navErr) {
      if (!/CDP timeout/.test(String(navErr.message || navErr))) throw navErr;
      // Heavy pages occasionally stall Page.navigate ack; continue polling readyState.
    }

    const deadline = Date.now() + timeoutMs;
    while (Date.now() < deadline) {
      await sleep(500);
      try {
        const res = await session.send("Runtime.evaluate", {
          expression: "document.readyState",
          returnByValue: true,
        });
        if (res && res.result && res.result.value === "complete") break;
      } catch {
        // Page may be mid-navigation; retry.
      }
    }

    await sleep(settleMs);

    const geomRes = await session.send("Runtime.evaluate", {
      expression: EXTRACT_GEOMETRY_EXPR,
      returnByValue: true,
    });
    const geometry = (geomRes && geomRes.result && geomRes.result.value) || {
      url,
      title: "",
      scrollWidth: 0,
      scrollHeight: 0,
      landmarks: {},
      ignoreBoxes: [],
    };

    const shot = await session.send(
      "Page.captureScreenshot",
      { format: "png", captureBeyondViewport: true },
      60000
    );
    fs.mkdirSync(path.dirname(pngPath), { recursive: true });
    fs.writeFileSync(pngPath, Buffer.from(shot.data, "base64"));

    return geometry;
  } finally {
    session.close();
    await closeTarget(cdpBase, target.id);
  }
}

function delta(a, b) {
  if (a == null || b == null) return null;
  return Math.round((b - a) * 10) / 10;
}

function computeDeltas(liveLm, oursLm) {
  const L = liveLm || {};
  const O = oursLm || {};
  return {
    navHeight: delta(L.nav?.height, O.nav?.height),
    sidebarWidth: delta(L.sidebar?.width, O.sidebar?.width),
    mainOffsetX: delta(L.main?.x, O.main?.x),
    mainOffsetY: delta(L.main?.y, O.main?.y),
    mainWidth: delta(L.main?.width, O.main?.width),
    cardWidth: delta(L.firstCard?.width, O.firstCard?.width),
    cardHeight: delta(L.firstCard?.height, O.firstCard?.height),
    thumbnailWidth: delta(L.firstThumbnail?.width, O.firstThumbnail?.width),
    thumbnailHeight: delta(L.firstThumbnail?.height, O.firstThumbnail?.height),
    drawerWidth: delta(L.chatDrawer?.width, O.chatDrawer?.width),
    drawerHeight: delta(L.chatDrawer?.height, O.chatDrawer?.height),
  };
}

function fmtDelta(v) {
  if (v == null) return "n/a";
  return `${v >= 0 ? "+" : ""}${v}px`;
}

function biggestDeltas(deltas, limit = 3) {
  const entries = Object.entries(deltas)
    .filter(([, v]) => v != null && v !== 0)
    .sort((a, b) => Math.abs(b[1]) - Math.abs(a[1]))
    .slice(0, limit);
  if (entries.length === 0) return "none / missing landmarks";
  return entries.map(([k, v]) => `${k}: ${fmtDelta(v)}`).join(", ");
}

function buildFixRecommendations(routeRecords) {
  const stats = new Map();
  for (const [route, rec] of Object.entries(routeRecords)) {
    const d = rec.deltas || {};
    for (const [metric, val] of Object.entries(d)) {
      if (val == null || val === 0) continue;
      if (!stats.has(metric)) stats.set(metric, []);
      stats.get(metric).push({ route, val, abs: Math.abs(val) });
    }
  }

  const labelMap = {
    navHeight: (avg) =>
      `Fix top nav height to match live (delta avg ${fmtDelta(avg)}; check \`header\` / \`.top-nav\` height, padding, border-box).`,
    sidebarWidth: (avg) =>
      `Fix left sidebar width to match live (delta avg ${fmtDelta(avg)}; check \`aside\` / \`.sidebar\` flex-basis/width).`,
    mainOffsetX: (avg) =>
      `Align main container left offset (\`margin-left\` / grid column) with sidebar + gutter (delta avg ${fmtDelta(avg)}).`,
    mainOffsetY: (avg) =>
      `Align main container top offset (\`padding-top\` / \`margin-top\`) below fixed top nav (delta avg ${fmtDelta(avg)}).`,
    mainWidth: (avg) =>
      `Match main content container max-width / horizontal padding (delta avg ${fmtDelta(avg)}).`,
    cardWidth: (avg) =>
      `Adjust card width / grid column count and gap (delta avg ${fmtDelta(avg)}).`,
    cardHeight: (avg) =>
      `Adjust card height / meta row spacing and thumbnail aspect ratio (delta avg ${fmtDelta(avg)}).`,
    thumbnailWidth: (avg) =>
      `Fix card thumbnail width / aspect-ratio box (delta avg ${fmtDelta(avg)}).`,
    thumbnailHeight: (avg) =>
      `Fix card thumbnail height / aspect-ratio box (delta avg ${fmtDelta(avg)}).`,
    drawerWidth: (avg) =>
      `Fix floating chat drawer width (delta avg ${fmtDelta(avg)}).`,
    drawerHeight: (avg) =>
      `Fix floating chat drawer height / collapsed header height (delta avg ${fmtDelta(avg)}).`,
  };

  const fixes = [];
  for (const [metric, items] of stats.entries()) {
    const avg = Math.round((items.reduce((s, x) => s + x.val, 0) / items.length) * 10) / 10;
    const maxAbs = Math.max(...items.map((x) => x.abs));
    const affected = items.map((x) => x.route).join(", ");
    const desc = labelMap[metric] ? labelMap[metric](avg) : `Adjust ${metric} (avg ${fmtDelta(avg)}).`;
    fixes.push({ score: maxAbs, text: `${desc} (routes: ${affected})` });
  }

  // Also add per-route high-mismatch visual fixes.
  const sortedByMismatch = Object.entries(routeRecords)
    .filter(([, r]) => r.diff && typeof r.diff.viewportMismatchPct === "number")
    .sort((a, b) => b[1].diff.viewportMismatchPct - a[1].diff.viewportMismatchPct);
  for (const [route, rec] of sortedByMismatch.slice(0, 5)) {
    const vp = rec.diff.viewportMismatchPct;
    if (vp > 5) {
      const missing = [];
      for (const lm of ["nav", "sidebar", "main", "firstCard", "firstThumbnail", "chatDrawer"]) {
        if (rec.live?.landmarks?.[lm] && !rec.ours?.landmarks?.[lm]) missing.push(lm);
      }
      if (missing.length > 0) {
        fixes.push({
          score: vp * 2 + 50,
          text: `Route \`${route}\` (${vp}% viewport mismatch): add missing landmarks (${missing.join(", ")}) matching live selectors/layout.`,
        });
      } else {
        fixes.push({
          score: vp,
          text: `Route \`${route}\` (${vp}% viewport mismatch, ${rec.diff.mismatchPct}% full): inspect \`out${route}/diff.png\` for typography, spacing, surface colors, and grid alignment deltas.`,
        });
      }
    }
  }

  fixes.sort((a, b) => b.score - a.score);
  return fixes.slice(0, 10).map((f) => f.text);
}

function writeSummaryMd(outDir, geometry) {
  const lines = [];
  lines.push("# roblox-astro-verify summary");
  lines.push("");
  lines.push(`- Generated: \`${geometry.generatedAt}\``);
  lines.push(`- Viewport: \`${geometry.viewport.width}x${geometry.viewport.height}\``);
  lines.push(`- Dist dir: \`${geometry.distDir}\``);
  lines.push(`- Placeholder dist: \`${geometry.isPlaceholderDist ? "YES (temporary stub — re-run when tools/roblox-astro/dist lands)" : "no"}\``);
  lines.push(`- Per-channel diff threshold: \`${geometry.threshold}\``);
  lines.push("");
  lines.push("| Route | Full Mismatch % | Viewport Mismatch % | Ignored px | Biggest Geometry Deltas | Live URL | Status |");
  lines.push("|---|---:|---:|---:|---|---|---|");

  for (const [route, rec] of Object.entries(geometry.routes)) {
    const fullPct = rec.diff ? `${rec.diff.mismatchPct.toFixed(2)}%` : "n/a";
    const vpPct = rec.diff ? `${rec.diff.viewportMismatchPct.toFixed(2)}%` : "n/a";
    const ign = rec.diff ? String(rec.diff.ignoredPixels) : "n/a";
    const big = biggestDeltas(rec.deltas || {});
    const liveFinal = rec.live?.url ? `\`${rec.live.url.replace("https://www.roblox.com", "")}\`` : "n/a";
    const status = rec.liveError || rec.oursError ? `ERR: ${rec.liveError || rec.oursError}` : "ok";
    lines.push(`| \`${route}\` | ${fullPct} | ${vpPct} | ${ign} | ${big} | ${liveFinal} | ${status} |`);
  }

  lines.push("");
  lines.push("## Top 10 specific CSS/layout fixes to apply next");
  lines.push("");
  const fixes = buildFixRecommendations(geometry.routes);
  if (fixes.length === 0) {
    lines.push("1. No differences detected.");
  } else {
    fixes.forEach((f, i) => lines.push(`${i + 1}. ${f}`));
  }
  lines.push("");

  fs.writeFileSync(path.join(outDir, "summary.md"), lines.join("\n"), "utf8");
}

function runDiff(livePng, oursPng, diffPng, threshold, ignoreBoxes, maxHeight) {
  const args = [
    DIFF_PY,
    "--live",
    livePng,
    "--ours",
    oursPng,
    "--diff-out",
    diffPng,
    "--threshold",
    String(threshold),
    "--viewport-height",
    String(VIEWPORT.height),
    "--ignore-json",
    JSON.stringify(ignoreBoxes || []),
  ];
  if (maxHeight != null) {
    args.push("--max-height", String(maxHeight));
  }
  const stdout = execFileSync("python3", args, { encoding: "utf8", maxBuffer: 8 * 1024 * 1024 });
  return JSON.parse(stdout.trim());
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  if (!fs.existsSync(opts.dist)) {
    throw new Error(`Dist directory does not exist: ${opts.dist}`);
  }
  fs.mkdirSync(opts.out, { recursive: true });

  const defaultDist = path.resolve(SCRIPT_DIR, "../roblox-astro/dist");
  const isPlaceholderDist = path.resolve(opts.dist) !== defaultDist;

  // Load previous geometry if --skip-live is set.
  const geomPath = path.join(opts.out, "geometry.json");
  let prevGeom = null;
  if (opts.skipLive && fs.existsSync(geomPath)) {
    prevGeom = JSON.parse(fs.readFileSync(geomPath, "utf8"));
  }

  const staticSrv = await startStaticServer(opts.dist);
  console.log(`Serving ${opts.dist} at ${staticSrv.baseUrl}${isPlaceholderDist ? " (PLACEHOLDER)" : ""}`);

  const routeRecords = {};
  try {
    for (const route of opts.routes) {
      const routeDir = path.join(opts.out, route.replace(/^\/+/, ""));
      fs.mkdirSync(routeDir, { recursive: true });
      const livePng = path.join(routeDir, "live.png");
      const oursPng = path.join(routeDir, "ours.png");
      const diffPng = path.join(routeDir, "diff.png");

      const rec = {
        route,
        liveUrl: `https://www.roblox.com${route}`,
        oursUrl: `${staticSrv.baseUrl}${route}`,
        live: null,
        ours: null,
        deltas: {},
        ignoreBoxes: [],
        diff: null,
        liveError: null,
        oursError: null,
      };

      // Live capture (or reuse if --skip-live and present).
      if (opts.skipLive && fs.existsSync(livePng) && prevGeom?.routes?.[route]?.live) {
        rec.live = prevGeom.routes[route].live;
        rec.ignoreBoxes = prevGeom.routes[route].ignoreBoxes || rec.live.ignoreBoxes || [];
        console.log(`[${route}] reusing live capture`);
      } else {
        console.log(`[${route}] capturing live ${rec.liveUrl} ...`);
        try {
          rec.live = await capturePage(opts.cdp, rec.liveUrl, livePng, opts.settleMs, opts.timeoutMs);
          rec.ignoreBoxes = rec.live.ignoreBoxes || [];
        } catch (err) {
          rec.liveError = String(err.message || err);
          console.error(`[${route}] live error: ${rec.liveError}`);
        }
      }

      // Ours capture.
      console.log(`[${route}] capturing ours ${rec.oursUrl} ...`);
      try {
        rec.ours = await capturePage(opts.cdp, rec.oursUrl, oursPng, opts.oursSettleMs, opts.timeoutMs);
      } catch (err) {
        rec.oursError = String(err.message || err);
        console.error(`[${route}] ours error: ${rec.oursError}`);
      }

      if (rec.live && rec.ours) {
        rec.deltas = computeDeltas(rec.live.landmarks, rec.ours.landmarks);
      }

      if (fs.existsSync(livePng) && fs.existsSync(oursPng)) {
        rec.diff = runDiff(livePng, oursPng, diffPng, opts.threshold, rec.ignoreBoxes, opts.maxHeight);
        console.log(
          `[${route}] mismatch full=${rec.diff.mismatchPct}% vp=${rec.diff.viewportMismatchPct}% ` +
            `(live ${rec.diff.liveSize.join("x")}, ours ${rec.diff.oursSize.join("x")}, ignored=${rec.diff.ignoredPixels}px)`
        );
      }

      routeRecords[route] = rec;
    }
  } finally {
    staticSrv.server.close();
  }

  const geometry = {
    generatedAt: new Date().toISOString(),
    distDir: opts.dist,
    isPlaceholderDist,
    viewport: VIEWPORT,
    threshold: opts.threshold,
    routes: routeRecords,
  };

  fs.writeFileSync(geomPath, JSON.stringify(geometry, null, 2), "utf8");
  writeSummaryMd(opts.out, geometry);
  console.log(`Wrote ${geomPath}`);
  console.log(`Wrote ${path.join(opts.out, "summary.md")}`);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
