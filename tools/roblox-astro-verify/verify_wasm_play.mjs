#!/usr/bin/env node
/**
 * Live headless-Chrome CDP E2E proof for guest Play on /games/1818
 * booting WebClient.wasm over holyWisp (WebTransport / WebSocket wt-relay).
 *
 * Connects to Chrome CDP (default http://127.0.0.1:9222), opens a fresh tab,
 * clicks Play (handling any Guest / Play Now modal), waits for ClientSettings,
 * WasmLoader, WasmPlayer, WebClient.wasm, /rcc/rooms/:id/join, and wt-relay,
 * monitors CSP violations, console/page errors, failed requests (>= 400),
 * outbound *.roblox.com / *.rbxcdn.com leaks, and <canvas> frame/draw progress.
 * Closes ONLY its own tab on exit.
 *
 * Usage:
 *   node tools/roblox-astro-verify/verify_wasm_play.mjs \
 *     --base-url https://roblox.int.eli.gift \
 *     --path /games/1818 \
 *     --cdp http://127.0.0.1:9222 \
 *     --out-dir /tmp/roblox-wasm-e2e-proof \
 *     --wait-ms 90000
 */

import fs from "node:fs";
import path from "node:path";
import http from "node:http";
import { createRequire } from "node:module";

const require = createRequire("/home/dev/src/roblox/node_modules/");
const WebSocket = require("ws");

function parseArgs(argv) {
  const opts = {
    baseUrl: "https://roblox.int.eli.gift",
    path: "/games/1818",
    cdp: "http://127.0.0.1:9222",
    outDir: "/tmp/roblox-wasm-e2e-proof",
    waitMs: 90000,
    settleMs: 3000,
    noScreenshot: false,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--base-url") opts.baseUrl = argv[++i].replace(/\/+$/, "");
    else if (a === "--path") opts.path = argv[++i];
    else if (a === "--cdp") opts.cdp = argv[++i].replace(/\/+$/, "");
    else if (a === "--out-dir") opts.outDir = argv[++i];
    else if (a === "--wait-ms") opts.waitMs = Number(argv[++i]);
    else if (a === "--settle-ms") opts.settleMs = Number(argv[++i]);
    else if (a === "--no-screenshot") opts.noScreenshot = true;
  }
  return opts;
}

function httpReq(urlStr, method = "GET") {
  return new Promise((resolve, reject) => {
    const u = new URL(urlStr);
    const req = http.request(
      { hostname: u.hostname, port: u.port || 80, path: u.pathname + u.search, method },
      (res) => {
        const chunks = [];
        res.on("data", (c) => chunks.push(c));
        res.on("end", () =>
          resolve({ status: res.statusCode, body: Buffer.concat(chunks).toString("utf8") })
        );
      }
    );
    req.on("error", reject);
    req.end();
  });
}

async function openFreshTab(cdpBase) {
  let res = await httpReq(`${cdpBase}/json/new?about:blank`, "PUT");
  if (res.status !== 200) {
    res = await httpReq(`${cdpBase}/json/new?about:blank`, "GET");
  }
  if (res.status !== 200) {
    throw new Error(`Failed to open CDP tab: HTTP ${res.status} ${res.body}`);
  }
  return JSON.parse(res.body);
}

async function closeTab(cdpBase, targetId) {
  try {
    await httpReq(`${cdpBase}/json/close/${targetId}`, "GET");
  } catch {
    // ignore cleanup error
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
    return new Promise((resolve, reject) => {
      this.ws = new WebSocket(this.wsUrl, { maxPayload: 128 * 1024 * 1024 });
      this.ws.on("open", resolve);
      this.ws.on("error", reject);
      this.ws.on("message", (raw) => {
        const msg = JSON.parse(raw.toString("utf8"));
        if (msg.id) {
          const p = this.pending.get(msg.id);
          if (p) {
            this.pending.delete(msg.id);
            if (msg.error) p.reject(new Error(`CDP ${p.method}: ${JSON.stringify(msg.error)}`));
            else p.resolve(msg.result);
          }
        } else if (msg.method) {
          const list = this.listeners.get(msg.method);
          if (list) {
            for (const fn of list) fn(msg.params);
          }
        }
      });
    });
  }

  on(method, fn) {
    if (!this.listeners.has(method)) this.listeners.set(method, []);
    this.listeners.get(method).push(fn);
  }

  send(method, params = {}, timeoutMs = 30000) {
    return new Promise((resolve, reject) => {
      const id = this.nextId++;
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`CDP timeout on ${method}`));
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
    try {
      this.ws?.close();
    } catch {
      // ignore
    }
  }
}

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

function headerGet(headers, name) {
  if (!headers) return null;
  const lower = name.toLowerCase();
  for (const [k, v] of Object.entries(headers)) {
    if (k.toLowerCase() === lower) return v;
  }
  return null;
}

function isRobloxOutbound(urlStr) {
  try {
    const u = new URL(urlStr);
    if (u.protocol !== "http:" && u.protocol !== "https:" && u.protocol !== "ws:" && u.protocol !== "wss:") {
      return false;
    }
    const h = u.hostname.toLowerCase();
    return (
      h === "roblox.com" ||
      h.endsWith(".roblox.com") ||
      h === "rbxcdn.com" ||
      h.endsWith(".rbxcdn.com")
    );
  } catch {
    return false;
  }
}

function redactTicket(str) {
  if (typeof str !== "string") return str;
  return str.replace(/("ticket"\s*:\s*")([^"]{8})[^"]+(")/gi, "$1$2...[redacted]$3");
}

const INIT_SPY_SCRIPT = `(() => {
  if (window.__wasmE2ESpy) return;
  const spy = {
    cspViolations: [],
    webTransports: [],
    webSockets: [],
    rafCount: 0,
    drawCalls: {
      webglDrawArrays: 0,
      webglDrawElements: 0,
      webglClear: 0,
      ctx2dFillRect: 0,
      ctx2dDrawImage: 0,
      ctx2dClearRect: 0,
      contextsCreated: [],
    },
    wasmCompileCalls: [],
  };
  window.__wasmE2ESpy = spy;

  document.addEventListener("securitypolicyviolation", (e) => {
    spy.cspViolations.push({
      effectiveDirective: e.effectiveDirective,
      violatedDirective: e.violatedDirective,
      blockedURI: e.blockedURI,
      sourceFile: e.sourceFile,
      lineNumber: e.lineNumber,
      columnNumber: e.columnNumber,
      disposition: e.disposition,
      sample: (e.sample || "").slice(0, 200),
      t: Math.round(performance.now()),
    });
  });

  // Track WebAssembly instantiation/compilation
  for (const fnName of ["instantiateStreaming", "instantiate", "compileStreaming", "compile"]) {
    const orig = WebAssembly[fnName];
    if (typeof orig === "function") {
      WebAssembly[fnName] = function (...args) {
        const entry = { fn: fnName, startedAt: Math.round(performance.now()), status: "pending", err: null };
        spy.wasmCompileCalls.push(entry);
        try {
          const p = orig.apply(this, args);
          if (p && typeof p.then === "function") {
            return p.then(
              (res) => {
                entry.status = "ok";
                entry.finishedAt = Math.round(performance.now());
                entry.durationMs = entry.finishedAt - entry.startedAt;
                return res;
              },
              (err) => {
                entry.status = "error";
                entry.finishedAt = Math.round(performance.now());
                entry.durationMs = entry.finishedAt - entry.startedAt;
                entry.err = String(err && err.message ? err.message : err);
                throw err;
              }
            );
          }
          entry.status = "sync-ok";
          return p;
        } catch (err) {
          entry.status = "sync-error";
          entry.err = String(err && err.message ? err.message : err);
          throw err;
        }
      };
    }
  }

  // Track WebTransport
  if (typeof window.WebTransport === "function") {
    const OrigWT = window.WebTransport;
    window.WebTransport = function (url, options) {
      const rec = {
        url: String(url),
        hasCertHashes: Boolean(options && options.serverCertificateHashes && options.serverCertificateHashes.length),
        certHashCount: options && options.serverCertificateHashes ? options.serverCertificateHashes.length : 0,
        createdAt: Math.round(performance.now()),
        state: "connecting",
        readyAt: null,
        closedAt: null,
        error: null,
      };
      spy.webTransports.push(rec);
      const wt = new OrigWT(url, options);
      wt.ready.then(
        () => {
          rec.state = "ready";
          rec.readyAt = Math.round(performance.now());
        },
        (err) => {
          rec.state = "failed";
          rec.error = String(err && err.message ? err.message : err);
        }
      );
      wt.closed.then(
        (info) => {
          rec.closedAt = Math.round(performance.now());
          rec.closeInfo = info ? { closeCode: info.closeCode, reason: info.reason } : null;
        },
        (err) => {
          rec.closedAt = Math.round(performance.now());
          rec.error = rec.error || String(err && err.message ? err.message : err);
        }
      );
      return wt;
    };
    window.WebTransport.prototype = OrigWT.prototype;
  }

  // Track WebSocket messages at JS level (catches wt-relay JSON easily)
  const OrigWS = window.WebSocket;
  window.WebSocket = function (url, protocols) {
    const rec = {
      url: String(url),
      protocols: protocols || null,
      createdAt: Math.round(performance.now()),
      openedAt: null,
      closedAt: null,
      closeCode: null,
      closeReason: null,
      error: false,
      sentText: [],
      recvText: [],
    };
    spy.webSockets.push(rec);
    const ws = protocols !== undefined ? new OrigWS(url, protocols) : new OrigWS(url);
    ws.addEventListener("open", () => { rec.openedAt = Math.round(performance.now()); });
    ws.addEventListener("error", () => { rec.error = true; });
    ws.addEventListener("close", (e) => {
      rec.closedAt = Math.round(performance.now());
      rec.closeCode = e.code;
      rec.closeReason = e.reason;
    });
    ws.addEventListener("message", (e) => {
      if (typeof e.data === "string" && rec.recvText.length < 20) {
        rec.recvText.push({ t: Math.round(performance.now()), data: e.data.slice(0, 500) });
      }
    });
    const origSend = ws.send.bind(ws);
    ws.send = function (data) {
      if (typeof data === "string" && rec.sentText.length < 20) {
        rec.sentText.push({ t: Math.round(performance.now()), data: data.slice(0, 500) });
      }
      return origSend(data);
    };
    return ws;
  };
  window.WebSocket.prototype = OrigWS.prototype;
  window.WebSocket.CONNECTING = OrigWS.CONNECTING;
  window.WebSocket.OPEN = OrigWS.OPEN;
  window.WebSocket.CLOSING = OrigWS.CLOSING;
  window.WebSocket.CLOSED = OrigWS.CLOSED;

  // Track canvas contexts & draw calls
  const origGetContext = HTMLCanvasElement.prototype.getContext;
  HTMLCanvasElement.prototype.getContext = function (type, attrs) {
    const ctx = origGetContext.call(this, type, attrs);
    if (ctx && !ctx.__wasmE2EHooked) {
      ctx.__wasmE2EHooked = true;
      spy.drawCalls.contextsCreated.push({
        type: String(type),
        canvasId: this.id || null,
        w: this.width,
        h: this.height,
        t: Math.round(performance.now()),
      });
      if (type === "2d") {
        for (const [m, k] of [["fillRect", "ctx2dFillRect"], ["drawImage", "ctx2dDrawImage"], ["clearRect", "ctx2dClearRect"]]) {
          const orig = ctx[m];
          if (typeof orig === "function") {
            ctx[m] = function (...args) {
              spy.drawCalls[k]++;
              return orig.apply(this, args);
            };
          }
        }
      } else if (String(type).includes("webgl")) {
        for (const [m, k] of [["drawArrays", "webglDrawArrays"], ["drawElements", "webglDrawElements"], ["clear", "webglClear"]]) {
          const orig = ctx[m];
          if (typeof orig === "function") {
            ctx[m] = function (...args) {
              spy.drawCalls[k]++;
              return orig.apply(this, args);
            };
          }
        }
      }
    }
    return ctx;
  };

  // Continuous lightweight rAF counter
  const origRAF = window.requestAnimationFrame.bind(window);
  window.requestAnimationFrame = function (cb) {
    return origRAF(function (ts) {
      spy.rafCount++;
      return cb(ts);
    });
  };
})();`;

function matchKeyAsset(urlStr) {
  if (urlStr.includes("ClientSettings.json")) return "ClientSettings.json";
  if (urlStr.includes("WasmLoader.js")) return "WasmLoader.js";
  if (urlStr.includes("WasmPlayer.js")) return "WasmPlayer.js";
  if (urlStr.includes("WebClient.wasm")) return "WebClient.wasm";
  if (/\/rcc\/rooms\/[^/]+\/join/.test(urlStr)) return "POST /rcc/rooms/:id/join";
  if (urlStr.includes("wt-relay")) return "wt-relay";
  return null;
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  fs.mkdirSync(opts.outDir, { recursive: true });

  const targetUrl = `${opts.baseUrl}${opts.path.startsWith("/") ? opts.path : "/" + opts.path}`;
  const tStart = Date.now();
  const report = {
    startedAt: new Date(tStart).toISOString(),
    targetUrl,
    cdp: opts.cdp,
    waitMs: opts.waitMs,
    browserVersion: null,
    keyRequests: [],
    allRequestsSummary: { total: 0, failedCount: 0, statusGte400: 0 },
    failedRequests: [],
    outboundRobloxRequests: [],
    consoleErrors: [],
    consoleWarnings: [],
    logErrors: [],
    pageErrors: [],
    cspViolations: [],
    webSockets: [],
    cdpWebSockets: [],
    webTransports: [],
    wasmCompileCalls: [],
    roomJoinResponse: null,
    playFlow: {},
    canvasSnapshots: [],
    checks: [],
    elapsedMs: 0,
  };

  try {
    const ver = await httpReq(`${opts.cdp}/json/version`);
    if (ver.status === 200) report.browserVersion = JSON.parse(ver.body);
  } catch {
    // ignore
  }

  const tab = await openFreshTab(opts.cdp);
  const cdp = new CDPClient(tab.webSocketDebuggerUrl);

  const reqMap = new Map();
  const cdpWsMap = new Map();
  const bodyFetchPromises = [];

  try {
    await cdp.connect();
    await cdp.send("Page.enable");
    await cdp.send("Runtime.enable");
    await cdp.send("Network.enable", { maxPostDataSize: 65536 });
    await cdp.send("Log.enable");
    await cdp.send("Emulation.setDeviceMetricsOverride", {
      width: 1440,
      height: 900,
      deviceScaleFactor: 1,
      mobile: false,
    });
    await cdp.send("Page.addScriptToEvaluateOnNewDocument", { source: INIT_SPY_SCRIPT });

    const evalJS = async (expression, timeoutMs = 20000) => {
      const r = await cdp.send(
        "Runtime.evaluate",
        { expression, returnByValue: true, awaitPromise: true },
        timeoutMs
      );
      if (r.exceptionDetails) {
        throw new Error(`evalJS error: ${r.exceptionDetails.text || JSON.stringify(r.exceptionDetails)}`);
      }
      return r.result ? r.result.value : undefined;
    };

    const screenshot = async (filename) => {
      if (opts.noScreenshot) return;
      try {
        const res = await cdp.send("Page.captureScreenshot", { format: "png" }, 15000);
        fs.writeFileSync(path.join(opts.outDir, filename), Buffer.from(res.data, "base64"));
      } catch (e) {
        console.error(`screenshot ${filename} failed:`, e.message);
      }
    };

    cdp.on("Network.requestWillBeSent", (p) => {
      const url = p.request?.url || "";
      const rec = {
        requestId: p.requestId,
        url,
        method: p.request?.method || "GET",
        resourceType: p.type || null,
        startedAtMs: Date.now() - tStart,
        status: null,
        mimeType: null,
        contentEncoding: null,
        contentLength: null,
        cacheControl: null,
        corsAllowOrigin: null,
        encodedDataLength: 0,
        finishedAtMs: null,
        durationMs: null,
        failed: false,
        errorText: null,
        keyAsset: matchKeyAsset(url),
        postData: p.request?.postData ? p.request.postData.slice(0, 500) : null,
      };
      reqMap.set(p.requestId, rec);
      report.allRequestsSummary.total++;
      if (isRobloxOutbound(url)) {
        report.outboundRobloxRequests.push({ url, method: rec.method, type: rec.resourceType, startedAtMs: rec.startedAtMs });
      }
    });

    cdp.on("Network.responseReceived", (p) => {
      const rec = reqMap.get(p.requestId);
      if (!rec) return;
      const resp = p.response || {};
      rec.status = resp.status;
      rec.mimeType = resp.mimeType || null;
      rec.headers = resp.headers || {};
      rec.contentEncoding = headerGet(resp.headers, "content-encoding");
      rec.contentLength = headerGet(resp.headers, "content-length");
      rec.cacheControl = headerGet(resp.headers, "cache-control");
      rec.corsAllowOrigin = headerGet(resp.headers, "access-control-allow-origin");
      rec.coop = headerGet(resp.headers, "cross-origin-opener-policy");
      rec.coep = headerGet(resp.headers, "cross-origin-embedder-policy");
      rec.corp = headerGet(resp.headers, "cross-origin-resource-policy");
      rec.csp = headerGet(resp.headers, "content-security-policy");
      rec.responseAtMs = Date.now() - tStart;
      if (rec.status >= 400) {
        report.allRequestsSummary.statusGte400++;
        report.failedRequests.push({
          url: rec.url,
          method: rec.method,
          status: rec.status,
          mimeType: rec.mimeType,
          errorText: null,
          tMs: rec.responseAtMs,
        });
      }
    });

    cdp.on("Network.loadingFinished", (p) => {
      const rec = reqMap.get(p.requestId);
      if (!rec) return;
      rec.encodedDataLength = p.encodedDataLength || 0;
      rec.finishedAtMs = Date.now() - tStart;
      rec.durationMs = rec.finishedAtMs - rec.startedAtMs;

      if (rec.keyAsset === "POST /rcc/rooms/:id/join" || rec.keyAsset === "ClientSettings.json") {
        const prom = cdp
          .send("Network.getResponseBody", { requestId: p.requestId }, 10000)
          .then((b) => {
            const text = b.base64Encoded ? Buffer.from(b.body, "base64").toString("utf8") : b.body;
            rec.responseBodyPreview = redactTicket(text.slice(0, 1000));
            if (rec.keyAsset === "POST /rcc/rooms/:id/join") {
              try {
                const parsed = JSON.parse(text);
                report.roomJoinResponse = {
                  status: rec.status,
                  rawRedacted: redactTicket(text.slice(0, 1000)),
                  hasTicket: Boolean(parsed.ticket || parsed.joinTicket || parsed.joinScript?.ClientTicket),
                  guestIdentity:
                    parsed.guest ||
                    parsed.identity ||
                    parsed.username ||
                    parsed.displayName ||
                    parsed.player ||
                    parsed.user ||
                    null,
                  roomId: parsed.roomId || parsed.id || parsed.jobId || null,
                };
              } catch {
                report.roomJoinResponse = { status: rec.status, rawRedacted: redactTicket(text.slice(0, 1000)) };
              }
            }
          })
          .catch(() => {});
        bodyFetchPromises.push(prom);
      }
    });

    cdp.on("Network.loadingFailed", (p) => {
      const rec = reqMap.get(p.requestId);
      if (!rec) return;
      rec.failed = true;
      rec.errorText = p.errorText || (p.blockedReason ? `blocked:${p.blockedReason}` : "failed");
      rec.finishedAtMs = Date.now() - tStart;
      rec.durationMs = rec.finishedAtMs - rec.startedAtMs;
      // Ignore intentional aborts on non-key assets? Still record all honestly.
      report.allRequestsSummary.failedCount++;
      report.failedRequests.push({
        url: rec.url,
        method: rec.method,
        status: rec.status,
        errorText: rec.errorText,
        blockedReason: p.blockedReason || null,
        canceled: Boolean(p.canceled),
        tMs: rec.finishedAtMs,
      });
    });

    cdp.on("Network.webSocketCreated", (p) => {
      const rec = {
        requestId: p.requestId,
        url: p.url,
        createdAtMs: Date.now() - tStart,
        handshakeStatus: null,
        sentFrames: [],
        recvFrames: [],
        error: null,
        closedAtMs: null,
      };
      cdpWsMap.set(p.requestId, rec);
      report.cdpWebSockets.push(rec);
    });
    cdp.on("Network.webSocketHandshakeResponseReceived", (p) => {
      const rec = cdpWsMap.get(p.requestId);
      if (rec) rec.handshakeStatus = p.response?.status ?? null;
    });
    cdp.on("Network.webSocketFrameSent", (p) => {
      const rec = cdpWsMap.get(p.requestId);
      if (rec && rec.sentFrames.length < 20) {
        rec.sentFrames.push({
          tMs: Date.now() - tStart,
          opcode: p.response?.opcode,
          payloadPreview: (p.response?.payloadData || "").slice(0, 300),
        });
      }
    });
    cdp.on("Network.webSocketFrameReceived", (p) => {
      const rec = cdpWsMap.get(p.requestId);
      if (rec && rec.recvFrames.length < 20) {
        rec.recvFrames.push({
          tMs: Date.now() - tStart,
          opcode: p.response?.opcode,
          payloadPreview: (p.response?.payloadData || "").slice(0, 300),
        });
      }
    });
    cdp.on("Network.webSocketFrameError", (p) => {
      const rec = cdpWsMap.get(p.requestId);
      if (rec) rec.error = p.errorMessage || "frame_error";
    });
    cdp.on("Network.webSocketClosed", (p) => {
      const rec = cdpWsMap.get(p.requestId);
      if (rec) rec.closedAtMs = Date.now() - tStart;
    });

    cdp.on("Runtime.consoleAPICalled", (p) => {
      const text = (p.args || [])
        .map((a) => (a.value !== undefined ? String(a.value) : a.description || a.type))
        .join(" ")
        .slice(0, 500);
      const entry = { type: p.type, text, tMs: Date.now() - tStart };
      if (p.type === "error") report.consoleErrors.push(entry);
      else if (p.type === "warning") report.consoleWarnings.push(entry);
    });

    cdp.on("Runtime.exceptionThrown", (p) => {
      const ex = p.exceptionDetails || {};
      report.pageErrors.push({
        text: ex.exception?.description || ex.text || "exception",
        url: ex.url || null,
        line: ex.lineNumber ?? null,
        col: ex.columnNumber ?? null,
        tMs: Date.now() - tStart,
      });
    });

    cdp.on("Log.entryAdded", (p) => {
      const e = p.entry || {};
      if (e.level === "error") {
        report.logErrors.push({
          source: e.source,
          text: (e.text || "").slice(0, 500),
          url: e.url || null,
          tMs: Date.now() - tStart,
        });
      }
    });

    console.log(`[1/5] Navigating to ${targetUrl} ...`);
    await cdp.send("Page.navigate", { url: targetUrl });
    await sleep(opts.settleMs);

    const pageInfo = await evalJS(`(() => ({
      title: document.title,
      url: location.href,
      readyState: document.readyState,
      crossOriginIsolated: Boolean(window.crossOriginIsolated),
      hasSharedArrayBuffer: typeof SharedArrayBuffer === "function",
      hasWebTransport: typeof WebTransport === "function",
      playBtn: (() => {
        const byId = document.getElementById("game-play-btn");
        if (byId) return { found: true, selector: "#game-play-btn", text: byId.textContent.trim(), disabled: Boolean(byId.disabled) };
        const btns = Array.from(document.querySelectorAll("button, a"));
        const m = btns.find((b) => /^\\s*play\\s*$/i.test(b.textContent || ""));
        if (m) return { found: true, selector: m.id ? "#" + m.id : m.tagName, text: m.textContent.trim(), disabled: Boolean(m.disabled) };
        return { found: false };
      })(),
    }))()`);
    report.playFlow.beforePlay = pageInfo;
    await screenshot("01-before-play.png");
    console.log(`[2/5] Loaded: "${pageInfo.title}" | crossOriginIsolated=${pageInfo.crossOriginIsolated} | SAB=${pageInfo.hasSharedArrayBuffer} | playBtn=${JSON.stringify(pageInfo.playBtn)}`);

    if (pageInfo.playBtn?.found) {
      const clickRes = await evalJS(`(() => {
        const btn = document.getElementById("game-play-btn") || Array.from(document.querySelectorAll("button, a")).find((b) => /^\\s*play\\s*$/i.test(b.textContent || ""));
        if (!btn) return { clicked: false };
        btn.click();
        return { clicked: true, text: btn.textContent.trim() };
      })()`);
      report.playFlow.playClick = clickRes;
      console.log(`[3/5] Clicked Play: ${JSON.stringify(clickRes)}`);
    } else {
      report.playFlow.playClick = { clicked: false, reason: "Play button not found" };
      console.log(`[3/5] WARNING: Play button not found`);
    }

    // Handle Guest modal / Play Now cleanly if it appears
    let guestHandled = false;
    const pollStart = Date.now();
    const takeCanvasSnap = async (label) => {
      const snap = await evalJS(`(() => {
        const canvases = Array.from(document.querySelectorAll("canvas")).map((c) => {
          const r = c.getBoundingClientRect();
          return {
            id: c.id || null,
            className: c.className || null,
            width: c.width,
            height: c.height,
            rect: { x: Math.round(r.x), y: Math.round(r.y), w: Math.round(r.width), h: Math.round(r.height) },
            visible: r.width > 0 && r.height > 0 && getComputedStyle(c).display !== "none" && getComputedStyle(c).visibility !== "hidden",
          };
        });
        const statusEls = Array.from(document.querySelectorAll('[id*="status"], .rbx-play-status, [class*="status"], [data-play-status]'))
          .slice(0, 6)
          .map((el) => ({ id: el.id || null, cls: String(el.className || "").slice(0, 60), text: (el.textContent || "").trim().slice(0, 140) }))
          .filter((x) => x.text.length > 0);
        const modal = document.querySelector('#rbx-play-overlay, #rbx-play-modal, .rbx-play-overlay, [data-play-overlay]');
        const modalOpen = Boolean(modal && !modal.hidden && getComputedStyle(modal).display !== "none");
        const spy = window.__wasmE2ESpy || {};
        return {
          tMs: Math.round(performance.now()),
          modalOpen,
          canvases,
          statusEls,
          rafCount: spy.rafCount || 0,
          drawCalls: spy.drawCalls || null,
          wasmCompileCalls: spy.wasmCompileCalls || [],
        };
      })()`);
      snap.label = label;
      snap.wallMs = Date.now() - tStart;
      return snap;
    };

    let sawAfterPlayShot = false;
    while (Date.now() - pollStart < opts.waitMs) {
      await sleep(2000);
      if (!guestHandled) {
        const guestAction = await evalJS(`(() => {
          const btns = Array.from(document.querySelectorAll("button, a"));
          const g = btns.find((b) => {
            const t = (b.textContent || "").trim();
            const r = b.getBoundingClientRect();
            return r.width > 0 && r.height > 0 && /^(play as guest|play now|continue as guest|join as guest)$/i.test(t);
          });
          if (g) {
            g.click();
            return { clicked: true, text: g.textContent.trim() };
          }
          return { clicked: false };
        })()`);
        if (guestAction?.clicked) {
          guestHandled = true;
          report.playFlow.guestModalClick = guestAction;
          console.log(`      Handled Guest modal: ${JSON.stringify(guestAction)}`);
        }
      }

      if (!sawAfterPlayShot && Date.now() - pollStart >= 3500) {
        sawAfterPlayShot = true;
        await screenshot("02-after-play.png");
      }

      const wasmReq = [...reqMap.values()].find((r) => r.keyAsset === "WebClient.wasm");
      const snap = await takeCanvasSnap(`poll_${Math.round((Date.now() - pollStart) / 1000)}s`);
      const wasmState = wasmReq
        ? wasmReq.finishedAtMs
          ? `done(${wasmReq.status},${wasmReq.encodedDataLength}B,${wasmReq.durationMs}ms)`
          : wasmReq.failed
            ? `failed(${wasmReq.errorText})`
            : wasmReq.status
              ? `downloading(status=${wasmReq.status})`
              : "pending"
        : "not-requested";
      console.log(
        `      +${Math.round((Date.now() - pollStart) / 1000)}s wasm=${wasmState} modal=${snap.modalOpen} canvases=${snap.canvases.length} raf=${snap.rafCount} status="${snap.statusEls[0]?.text || ""}"`
      );

      // Once WebClient.wasm finished downloading AND we waited at least 6s after it for compile/boot, break early
      if (wasmReq?.finishedAtMs && Date.now() - tStart - wasmReq.finishedAtMs > 8000) {
        break;
      }
      // If wasm failed outright (404 / network error), wait a couple seconds more to collect errors then break
      if ((wasmReq?.failed || (wasmReq?.status && wasmReq.status >= 400)) && Date.now() - pollStart > 10000) {
        break;
      }
    }

    // Take two canvas snapshots ~2.5s apart to verify frame / draw advancement
    const snapA = await takeCanvasSnap("frame_sample_A");
    await sleep(2500);
    const snapB = await takeCanvasSnap("frame_sample_B");
    report.canvasSnapshots.push(snapA, snapB);
    await screenshot("03-settled.png");

    await Promise.allSettled(bodyFetchPromises);

    const spyDump = await evalJS(`window.__wasmE2ESpy || {}`);
    report.cspViolations = spyDump.cspViolations || [];
    report.webSockets = spyDump.webSockets || [];
    report.webTransports = spyDump.webTransports || [];
    report.wasmCompileCalls = spyDump.wasmCompileCalls || [];

    // Summarize key requests
    for (const r of reqMap.values()) {
      if (r.keyAsset) {
        report.keyRequests.push({
          keyAsset: r.keyAsset,
          url: r.url,
          method: r.method,
          status: r.status,
          mimeType: r.mimeType,
          contentLength: r.contentLength,
          encodedDataLength: r.encodedDataLength,
          contentEncoding: r.contentEncoding,
          cacheControl: r.cacheControl,
          corsAllowOrigin: r.corsAllowOrigin,
          startedAtMs: r.startedAtMs,
          durationMs: r.durationMs,
          failed: r.failed,
          errorText: r.errorText,
          responseBodyPreview: r.responseBodyPreview || null,
        });
      }
    }

    // Record top-level /games/1818 document headers
    const docReq = [...reqMap.values()].find((r) => r.url === targetUrl || r.url === targetUrl + "/");
    if (docReq) {
      report.documentHeaders = {
        status: docReq.status,
        contentType: docReq.mimeType,
        contentEncoding: docReq.contentEncoding,
        cacheControl: docReq.cacheControl,
        coop: docReq.coop,
        coep: docReq.coep,
        corp: docReq.corp,
        csp: docReq.csp,
      };
    }

    // Build pass/fail checklist
    const byKey = (k) => report.keyRequests.find((r) => r.keyAsset === k);
    const cs = byKey("ClientSettings.json");
    const loader = byKey("WasmLoader.js");
    const player = byKey("WasmPlayer.js");
    const wasm = byKey("WebClient.wasm");
    const join = byKey("POST /rcc/rooms/:id/join");
    const wtWs =
      report.webSockets.find((w) => w.url.includes("wt-relay")) ||
      report.cdpWebSockets.find((w) => w.url.includes("wt-relay"));
    const wtReady = Boolean(
      (wtWs?.recvText || []).some((m) => m.data.includes('"ready"')) ||
        (wtWs?.recvFrames || []).some((f) => f.payloadPreview.includes('"ready"')) ||
        report.webTransports.some((w) => w.state === "ready")
    );
    const canvasObj = snapB.canvases.find((c) => c.rect.w > 0 && c.rect.h > 0) || snapB.canvases[0] || null;
    const rafDelta = snapB.rafCount - snapA.rafCount;
    const drawDelta = (() => {
      const a = snapA.drawCalls || {};
      const b = snapB.drawCalls || {};
      const sum = (o) =>
        (o.webglDrawArrays || 0) +
        (o.webglDrawElements || 0) +
        (o.webglClear || 0) +
        (o.ctx2dFillRect || 0) +
        (o.ctx2dDrawImage || 0) +
        (o.ctx2dClearRect || 0);
      return sum(b) - sum(a);
    })();

    const nonZeroCanvas = Boolean(canvasObj && canvasObj.rect.w > 0 && canvasObj.rect.h > 0);
    const check = (name, pass, detail) => report.checks.push({ name, pass: Boolean(pass), detail });

    check("play_button_clicked", report.playFlow.playClick?.clicked, JSON.stringify(report.playFlow.playClick));
    check("ClientSettings.json_200", cs?.status === 200, cs ? `status=${cs.status} bytes=${cs.encodedDataLength}` : "not requested");
    check("WasmLoader.js_200", loader?.status === 200, loader ? `status=${loader.status} bytes=${loader.encodedDataLength}` : "not requested");
    check("WasmPlayer.js_200", player?.status === 200, player ? `status=${player.status} bytes=${player.encodedDataLength}` : "not requested");
    check(
      "WebClient.wasm_200",
      wasm?.status === 200 && !wasm?.failed,
      wasm ? `status=${wasm.status} cl=${wasm.contentLength} encoded=${wasm.encodedDataLength} enc=${wasm.contentEncoding} failed=${wasm.failed} err=${wasm.errorText}` : "not requested"
    );
    check(
      "rcc_room_join_200",
      join && join.status >= 200 && join.status < 300,
      join ? `status=${join.status} hasTicket=${report.roomJoinResponse?.hasTicket}` : "not requested"
    );
    check("wt_relay_ready", wtReady, wtWs ? `url=${wtWs.url}` : `webTransports=${report.webTransports.length}`);
    check("zero_console_errors", report.consoleErrors.length === 0 && report.logErrors.length === 0, `console=${report.consoleErrors.length} log=${report.logErrors.length}`);
    check("zero_page_errors", report.pageErrors.length === 0, `count=${report.pageErrors.length}`);
    check("zero_csp_violations", report.cspViolations.length === 0, `count=${report.cspViolations.length}`);
    check("zero_failed_requests", report.failedRequests.length === 0, `count=${report.failedRequests.length}`);
    check("zero_outbound_roblox_rbxcdn", report.outboundRobloxRequests.length === 0, `count=${report.outboundRobloxRequests.length}`);
    check("canvas_nonzero_bbox", nonZeroCanvas, canvasObj ? `${canvasObj.rect.w}x${canvasObj.rect.h} (attr ${canvasObj.width}x${canvasObj.height})` : "no canvas");
    check("frames_or_draws_advancing", rafDelta > 0 || drawDelta > 0, `rafDelta=${rafDelta} drawDelta=${drawDelta} (in 2.5s)`);

    report.elapsedMs = Date.now() - tStart;
    fs.writeFileSync(path.join(opts.outDir, "report.json"), JSON.stringify(report, null, 2));

    console.log("\n=== PASS/FAIL SUMMARY ===");
    for (const c of report.checks) {
      console.log(`  [${c.pass ? "PASS" : "FAIL"}] ${c.name}: ${c.detail}`);
    }
    console.log(`\nReport saved to ${path.join(opts.outDir, "report.json")} (${report.elapsedMs}ms)`);
  } finally {
    cdp.close();
    await closeTab(opts.cdp, tab.id);
  }
}

main().catch((err) => {
  console.error("FATAL:", err);
  process.exit(1);
});
