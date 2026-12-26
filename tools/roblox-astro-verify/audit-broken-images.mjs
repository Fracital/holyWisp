#!/usr/bin/env node
/**
 * Live broken-image audit for https://roblox.int.eli.gift using Chrome CDP.
 *
 * For each path: open a fresh tab, wait for network idle, then report every
 * <img> (src, naturalWidth, complete), every element carrying the
 * .rbx-game-thumb-fallback class, every failed request (>=400), and every
 * outbound request to *.roblox.com / *.rbxcdn.com.
 *
 * Closes ONLY its own tabs on exit.
 *
 * Usage:
 *   node tools/roblox-astro-verify/audit-broken-images.mjs \
 *     --base-url https://roblox.int.eli.gift --cdp http://127.0.0.1:9222 \
 *     --paths /,/home,/catalog,/charts,/games/1818
 */
import fs from "node:fs";
import http from "node:http";
import { createRequire } from "node:module";

const require = createRequire("/home/dev/src/roblox/node_modules/");
const WebSocket = require("ws");

function parseArgs(argv) {
  const o = {
    baseUrl: "https://roblox.int.eli.gift",
    cdp: "http://127.0.0.1:9222",
    paths: ["/", "/home", "/catalog", "/charts", "/games/1818"],
    waitMs: 9000,
    out: "/tmp/roblox-broken-images.json",
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--base-url") o.baseUrl = argv[++i].replace(/\/+$/, "");
    else if (a === "--cdp") o.cdp = argv[++i].replace(/\/+$/, "");
    else if (a === "--paths") o.paths = argv[++i].split(",");
    else if (a === "--wait-ms") o.waitMs = Number(argv[++i]);
    else if (a === "--out") o.out = argv[++i];
  }
  return o;
}

function httpJson(url, method = "GET") {
  return new Promise((resolve, reject) => {
    const u = new URL(url);
    const req = http.request(
      { hostname: u.hostname, port: u.port || 80, path: u.pathname + u.search, method },
      (res) => {
        let b = "";
        res.on("data", (c) => (b += c));
        res.on("end", () => {
          try {
            resolve(JSON.parse(b));
          } catch (e) {
            reject(new Error(`${method} ${url} -> ${b.slice(0, 120)}`));
          }
        });
      }
    );
    req.on("error", reject);
    req.end();
  });
}

class Cdp {
  constructor(ws) {
    this.ws = ws;
    this.id = 0;
    this.pending = new Map();
    this.events = [];
    ws.on("message", (raw) => {
      let m;
      try {
        m = JSON.parse(raw.toString());
      } catch {
        return;
      }
      if (m.id && this.pending.has(m.id)) {
        const f = this.pending.get(m.id);
        this.pending.delete(m.id);
        f(m);
      } else if (m.method) {
        this.events.push(m);
      }
    });
  }
  send(method, params = {}) {
    const id = ++this.id;
    return new Promise((resolve, reject) => {
      this.pending.set(id, (m) => (m.error ? reject(new Error(JSON.stringify(m.error))) : resolve(m.result)));
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }
  drain(method) {
    if (!method) {
      const e = this.events;
      this.events = [];
      return e;
    }
    const out = this.events.filter((e) => e.method === method);
    this.events = this.events.filter((e) => e.method !== method);
    return out;
  }
}

async function connect(cdpBase) {
  const list = await httpJson(`${cdpBase}/json/version`);
  const ws = new WebSocket(list.webSocketDebuggerUrl, { perMessageDeflate: false, maxPayload: 256 * 1024 * 1024 });
  await new Promise((res, rej) => {
    ws.once("open", res);
    ws.once("error", rej);
  });
  const c = new Cdp(ws);
  c.base = cdpBase;
  c.wsUrl = list.webSocketDebuggerUrl;
  return c;
}

async function auditPage(cdp, targetId, url, waitMs) {
  // Chrome's /json/new takes the raw URL after "?" (not url=<encoded>).
  const created = await httpJson(`${cdp.base}/json/new?${url}`, "PUT");
  const tabId = created.id;
  const tabWsUrl = created.webSocketDebuggerUrl;
  const raw = new WebSocket(tabWsUrl, { perMessageDeflate: false, maxPayload: 256 * 1024 * 1024 });
  await new Promise((r, j) => {
    raw.once("open", r);
    raw.once("error", j);
  });
  const sc = new Cdp(raw);
  const send = (m, p) => sc.send(m, p);
  await send("Page.enable");
  await send("Runtime.enable");
  await send("Network.enable");
  await send("Page.navigate", { url });
  await new Promise((r) => setTimeout(r, waitMs));

  const evalRes = await send("Runtime.evaluate", {
    expression: `(() => {
      const imgs = Array.from(document.querySelectorAll('img')).map(i => ({
        src: i.currentSrc || i.src,
        naturalWidth: i.naturalWidth,
        naturalHeight: i.naturalHeight,
        complete: i.complete,
        width: i.clientWidth,
        height: i.clientHeight,
      }));
      const fallbacks = Array.from(document.querySelectorAll('.rbx-game-thumb-fallback')).map(e => ({
        cls: e.className, w: e.clientWidth, h: e.clientHeight,
      }));
      const bg = Array.from(document.querySelectorAll('*')).filter(e => {
        const b = getComputedStyle(e).backgroundImage || '';
        return b.includes('rbxcdn.com') || b.includes('roblox.com');
      }).slice(0, 20).map(e => ({ tag: e.tagName, bg: getComputedStyle(e).backgroundImage.slice(0, 160) }));
      return JSON.stringify({
        url: location.href,
        title: document.title,
        imgCount: imgs.length,
        broken: imgs.filter(i => i.complete && i.naturalWidth === 0).map(i => i.src),
        pending: imgs.filter(i => !i.complete).map(i => i.src),
        imgs: imgs.slice(0, 60),
        fallbackCount: fallbacks.length,
        fallbacks: fallbacks.slice(0, 10),
        outboundBg: bg,
        textLen: (document.body ? document.body.innerText.length : 0),
      });
    })()`,
    returnByValue: true,
  });

  const netEvents = sc.drain("Network.responseReceived").concat(sc.drain("Network.loadingFailed"));
  const failed = [];
  const outbound = [];
  for (const e of netEvents) {
    if (e.method === "Network.responseReceived") {
      const r = e.params.response;
      if (r.status >= 400) failed.push({ url: r.url, status: r.status });
      if (/https?:\/\/[^/]*\.(roblox\.com|rbxcdn\.com)/.test(r.url)) outbound.push(r.url);
    } else {
      failed.push({ url: e.params.requestId, error: e.params.errorText, canceled: e.params.canceled });
    }
  }
  const consoleErrors = sc
    .drain("Runtime.consoleAPICalled")
    .filter((e) => e.params.type === "error")
    .map((e) => e.params.args.map((a) => a.value || a.description || "").join(" ").slice(0, 200));

  sc.ws.close();
  await httpJson(`${cdp.base}/json/close/${tabId}`).catch(() => {});
  const data = JSON.parse(evalRes.result.value);
  return { ...data, failedRequests: failed, outboundRequests: [...new Set(outbound)], consoleErrors: consoleErrors.slice(0, 20) };
}

async function main() {
  const o = parseArgs(process.argv.slice(2));
  const cdp = await connect(o.cdp);
  const out = { baseUrl: o.baseUrl, at: new Date().toISOString(), pages: [] };
  for (const p of o.paths) {
    const url = o.baseUrl + p;
    try {
      const r = await auditPage(cdp, null, url, o.waitMs);
      out.pages.push({ path: p, ...r });
      console.log(
        `${p} imgs=${r.imgCount} broken=${r.broken.length} pending=${r.pending.length} fallback=${r.fallbackCount} failed=${r.failedRequests.length} outbound=${r.outboundRequests.length} consoleErr=${r.consoleErrors.length}`
      );
      if (r.broken.length) console.log("   broken:", r.broken.slice(0, 5));
      if (r.failedRequests.length) console.log("   failed:", r.failedRequests.slice(0, 5));
      if (r.outboundRequests.length) console.log("   outbound:", r.outboundRequests.slice(0, 5));
    } catch (e) {
      console.log(`${p} ERROR ${e.message}`);
      out.pages.push({ path: p, error: e.message });
    }
  }
  fs.writeFileSync(o.out, JSON.stringify(out, null, 2));
  console.log("wrote", o.out);
  process.exit(0);
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
