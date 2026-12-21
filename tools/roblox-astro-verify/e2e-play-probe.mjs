#!/usr/bin/env node
/**
 * Live headless-Chrome CDP end-to-end Roblox play & interactive flow audit.
 *
 * Connects to Chrome CDP (default http://127.0.0.1:9222), opens a fresh tab,
 * runs the full interactive + play loop against a loopback holywisp instance,
 * captures screenshots, and closes ONLY its own tab on exit.
 *
 * Usage:
 *   node tools/roblox-astro-verify/e2e-play-probe.mjs \
 *     --base-url http://localhost:18923 \
 *     --cdp http://127.0.0.1:9222 \
 *     --out-dir /tmp/roblox-e2e-play
 */

import fs from "node:fs";
import path from "node:path";
import http from "node:http";
import { createRequire } from "node:module";

const require = createRequire("/home/dev/src/roblox/node_modules/");
const WebSocket = require("ws");

function parseArgs(argv) {
  const opts = {
    baseUrl: "http://localhost:18923",
    cdp: "http://127.0.0.1:9222",
    outDir: "/tmp/roblox-e2e-play",
    timeoutMs: 30000,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--base-url") opts.baseUrl = argv[++i].replace(/\/+$/, "");
    else if (a === "--cdp") opts.cdp = argv[++i].replace(/\/+$/, "");
    else if (a === "--out-dir") opts.outDir = argv[++i];
    else if (a === "--timeout-ms") opts.timeoutMs = Number(argv[++i]);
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

  send(method, params = {}, timeoutMs = 20000) {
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

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function isOutboundLeak(urlStr, baseOrigin) {
  if (!urlStr || urlStr.startsWith("data:") || urlStr.startsWith("blob:") || urlStr.startsWith("about:")) {
    return false;
  }
  try {
    const u = new URL(urlStr);
    if (u.pathname.includes("play.roblox.com.zip")) return true;
    const host = u.hostname.toLowerCase();
    if (host === "roblox.com" || host.endsWith(".roblox.com")) return true;
    if (host === "rbxcdn.com" || host.endsWith(".rbxcdn.com")) return true;
    if (host !== "127.0.0.1" && host !== "localhost" && u.origin !== baseOrigin) {
      return true;
    }
    return false;
  } catch {
    return false;
  }
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  fs.mkdirSync(opts.outDir, { recursive: true });
  const baseOrigin = new URL(opts.baseUrl).origin;

  const target = await openFreshTab(opts.cdp);
  const cdp = new CDPClient(target.webSocketDebuggerUrl);

  const report = {
    startedAt: new Date().toISOString(),
    baseUrl: opts.baseUrl,
    phases: [],
    allOutboundLeaks: [],
    totals: {
      consoleErrors: 0,
      exceptions: 0,
      failedRequests: 0,
      outboundLeaks: 0,
    },
  };

  let activePhase = null;
  const reqMap = new Map();
  const wsMap = new Map();

  function startPhase(name) {
    activePhase = {
      name,
      startedAt: new Date().toISOString(),
      status: "running",
      details: {},
      consoleErrors: [],
      consoleWarnings: [],
      exceptions: [],
      logErrors: [],
      failedRequests: [],
      outboundLeaks: [],
      requests: [],
      webSockets: [],
      screenshots: [],
    };
    report.phases.push(activePhase);
    return activePhase;
  }

  async function runPhase(name, fn) {
    const ph = startPhase(name);
    try {
      await fn(ph);
    } catch (err) {
      ph.status = "ERROR";
      ph.details.phaseError = String(err?.stack || err);
    }
    return ph;
  }

  try {
    await cdp.connect();
    await cdp.send("Page.enable");
    await cdp.send("Runtime.enable");
    await cdp.send("Network.enable");
    await cdp.send("Log.enable");
    await cdp.send("Emulation.setDeviceMetricsOverride", {
      width: 1440,
      height: 900,
      deviceScaleFactor: 1,
      mobile: false,
    });

    cdp.on("Runtime.consoleAPICalled", (ev) => {
      if (!activePhase) return;
      const text = (ev.args || [])
        .map((a) => (a.value !== undefined ? String(a.value) : a.description || a.type))
        .join(" ");
      if (ev.type === "error") {
        activePhase.consoleErrors.push(text.slice(0, 600));
        report.totals.consoleErrors++;
      } else if (ev.type === "warning") {
        activePhase.consoleWarnings.push(text.slice(0, 400));
      }
    });

    cdp.on("Runtime.exceptionThrown", (ev) => {
      if (!activePhase) return;
      const d = ev.exceptionDetails || {};
      const msg = d.exception?.description || d.text || "uncaught exception";
      activePhase.exceptions.push({
        text: String(msg).slice(0, 600),
        url: d.url || "",
        line: d.lineNumber,
        col: d.columnNumber,
      });
      report.totals.exceptions++;
    });

    cdp.on("Log.entryAdded", (ev) => {
      if (!activePhase) return;
      const e = ev.entry || {};
      if (e.level === "error") {
        activePhase.logErrors.push({
          source: e.source,
          text: String(e.text || "").slice(0, 600),
          url: e.url || "",
        });
      }
    });

    cdp.on("Network.requestWillBeSent", (ev) => {
      const url = ev.request?.url || "";
      const method = ev.request?.method || "GET";
      reqMap.set(ev.requestId, { url, method, phase: activePhase });
      if (isOutboundLeak(url, baseOrigin)) {
        const leak = { phase: activePhase?.name || "init", method, url };
        report.allOutboundLeaks.push(leak);
        report.totals.outboundLeaks++;
        if (activePhase) activePhase.outboundLeaks.push(leak);
      }
    });

    cdp.on("Network.responseReceived", (ev) => {
      const rec = reqMap.get(ev.requestId);
      const phase = rec?.phase || activePhase;
      if (!phase) return;
      const url = ev.response?.url || rec?.url || "";
      const status = ev.response?.status;
      const mime = ev.response?.mimeType || "";
      const entry = { method: rec?.method || "GET", url, status, mime };
      phase.requests.push(entry);
      if (status >= 400) {
        phase.failedRequests.push(entry);
        report.totals.failedRequests++;
      }
    });

    cdp.on("Network.loadingFailed", (ev) => {
      const rec = reqMap.get(ev.requestId);
      const phase = rec?.phase || activePhase;
      if (!phase) return;
      const entry = {
        method: rec?.method || "GET",
        url: rec?.url || "",
        errorText: ev.errorText,
        canceled: !!ev.canceled,
      };
      phase.failedRequests.push(entry);
      report.totals.failedRequests++;
    });

    cdp.on("Network.webSocketCreated", (ev) => {
      const wsEntry = {
        requestId: ev.requestId,
        url: ev.url,
        status: null,
        sentFrames: 0,
        recvFrames: 0,
        errors: [],
        closed: false,
      };
      wsMap.set(ev.requestId, wsEntry);
      if (activePhase) activePhase.webSockets.push(wsEntry);
      if (isOutboundLeak(ev.url, baseOrigin)) {
        const leak = { phase: activePhase?.name || "init", method: "WS", url: ev.url };
        report.allOutboundLeaks.push(leak);
        report.totals.outboundLeaks++;
        if (activePhase) activePhase.outboundLeaks.push(leak);
      }
    });

    cdp.on("Network.webSocketHandshakeResponseReceived", (ev) => {
      const wsEntry = wsMap.get(ev.requestId);
      if (wsEntry) wsEntry.status = ev.response?.status;
    });

    cdp.on("Network.webSocketFrameSent", (ev) => {
      const wsEntry = wsMap.get(ev.requestId);
      if (wsEntry) wsEntry.sentFrames++;
    });

    cdp.on("Network.webSocketFrameReceived", (ev) => {
      const wsEntry = wsMap.get(ev.requestId);
      if (wsEntry) wsEntry.recvFrames++;
    });

    cdp.on("Network.webSocketFrameError", (ev) => {
      const wsEntry = wsMap.get(ev.requestId);
      if (wsEntry) wsEntry.errors.push(ev.errorMessage);
    });

    cdp.on("Network.webSocketClosed", (ev) => {
      const wsEntry = wsMap.get(ev.requestId);
      if (wsEntry) wsEntry.closed = true;
    });

    async function evalJS(expression) {
      const res = await cdp.send("Runtime.evaluate", {
        expression,
        awaitPromise: true,
        returnByValue: true,
      });
      if (res.exceptionDetails) {
        throw new Error(
          res.exceptionDetails.exception?.description || res.exceptionDetails.text || "eval error"
        );
      }
      return res.result?.value;
    }

    async function navigate(urlPath, waitMs = 1500) {
      const full = urlPath.startsWith("http") ? urlPath : `${opts.baseUrl}${urlPath}`;
      await cdp.send("Page.navigate", { url: full });
      await sleep(waitMs);
    }

    async function screenshot(filename) {
      const outPath = path.join(opts.outDir, filename);
      const res = await cdp.send("Page.captureScreenshot", { format: "png" });
      fs.writeFileSync(outPath, Buffer.from(res.data, "base64"));
      if (activePhase) activePhase.screenshots.push(outPath);
      return outPath;
    }

    const suffix = Date.now().toString().slice(-6);
    const testUser = `e2eprobe_${suffix}`;
    const testPass = "ProbePass123!";
    let discoveredPlaceId = "1";

    // =========================================================================
    // PHASE 1: Sign up + Session cookie persistence across reload
    // =========================================================================
    await runPhase("01_auth_signup_and_persist", async (ph) => {
      await navigate("/signup", 1200);
      const signupInfo = await evalJS(`(async () => {
        const form = document.querySelector('form');
        const acct = document.querySelector('input[name="account"]');
        const disp = document.querySelector('input[name="displayName"]');
        const cred = document.querySelector('input[name="credential"]');
        if (!form || !acct || !cred) return { ok: false, reason: 'missing signup form inputs' };
        acct.value = ${JSON.stringify(testUser)};
        if (disp) disp.value = 'E2E Probe User';
        cred.value = ${JSON.stringify(testPass)};
        form.requestSubmit();
        return { ok: true };
      })()`);
      await sleep(1600);
      const postSignupUrl = await evalJS("location.href");
      const sessBeforeReload = await evalJS(`(async () => {
        const r = await fetch('/roblox/account/session', { credentials: 'include' });
        return { status: r.status, body: await r.text() };
      })()`);

      await cdp.send("Page.reload", { ignoreCache: false });
      await sleep(1500);
      const sessAfterReload = await evalJS(`(async () => {
        const r = await fetch('/roblox/account/session', { credentials: 'include' });
        return { status: r.status, body: await r.text() };
      })()`);
      const cookies = await cdp.send("Network.getCookies", { urls: [opts.baseUrl] });

      ph.details = {
        testUser,
        signupInfo,
        postSignupUrl,
        sessBeforeReload,
        sessAfterReload,
        cookies: (cookies.cookies || []).map((c) => ({
          name: c.name,
          httpOnly: c.httpOnly,
          secure: c.secure,
          sameSite: c.sameSite,
        })),
      };
      ph.status =
        sessBeforeReload.status === 200 && sessAfterReload.status === 200 ? "PASS" : "FAIL";
    });

    // =========================================================================
    // PHASE 2: /create UI (upload check + publish experience & catalog asset)
    // =========================================================================
    await runPhase("02_create_ui_and_publish", async (ph) => {
      await navigate("/create", 1600);
      const createInfo = await evalJS(`(() => {
        const fileInputs = document.querySelectorAll('input[type="file"]').length;
        const placesText = document.getElementById('create-places-list')?.innerText?.trim().slice(0, 300) || '';
        const forms = Array.from(document.querySelectorAll('form')).map(f => f.id);
        return { fileInputs, placesText, forms };
      })()`);

      // Publish an experience via #create-entry-form (auto-navigates to /games/<id>, so publish asset first!)
      await evalJS(`(() => {
        const set = (id, v) => { const el = document.getElementById(id); if (el) el.value = v; };
        set('ca-title', 'E2E Neon Valkyrie');
        set('ca-key', 'e2e_neon_valk_${suffix}');
        set('ca-place-id', '1001');
        set('ca-price', '25');
        document.getElementById('create-asset-form')?.requestSubmit();
      })()`);
      await sleep(1000);

      await evalJS(`(() => {
        const set = (id, v) => { const el = document.getElementById(id); if (el) el.value = v; };
        set('cr-place-id', '1001');
        set('cr-title', 'E2E Crossroads Baseplate');
        set('cr-slug', 'e2e-crossroads-${suffix}');
        set('cr-desc', 'Live E2E probe test experience');
        document.getElementById('create-entry-form')?.requestSubmit();
      })()`);
      await sleep(1400);
      await screenshot("07-create-ui.png");

      const postPublish = await evalJS(`(() => ({
        url: location.href,
        toast: document.querySelector('.rbx-toast, #rbx-toast-root')?.textContent?.trim() || '',
        placesText: document.getElementById('create-places-list')?.innerText?.trim().slice(0, 300) || '',
      }))()`);

      const entryPost = ph.requests.filter((r) => r.method === "POST" && r.url.includes("/roblox/catalog/entries"));
      const marketPost = ph.requests.filter(
        (r) => r.method === "POST" && (r.url.includes("/roblox/market/assets") || r.url.includes("/roblox/market/listings"))
      );
      const rccPlaces = ph.requests.filter((r) => r.url.includes("/rcc/places"));

      ph.details = { createInfo, postPublish, entryPost, marketPost, rccPlaces };
      ph.status =
        createInfo.fileInputs > 0 &&
        !createInfo.placesText.includes("[object Object]") &&
        entryPost.some((r) => r.status === 200 || r.status === 201) &&
        marketPost.some((r) => r.status === 200 || r.status === 201)
          ? "PASS"
          : "FAIL";
    });

    // =========================================================================
    // PHASE 3: /home -> /charts -> /games/<placeId> -> Like / Favorite / Play
    // =========================================================================
    await runPhase("03_home_charts_game_play_astro", async (ph) => {
      await navigate("/home", 1600);
      const homeStats = await evalJS(`(() => {
        const links = Array.from(document.querySelectorAll('a[href*="/games/"]')).map(a => ({ href: a.getAttribute('href'), text: a.textContent?.trim().slice(0, 60) }));
        const krunkLinks = Array.from(document.querySelectorAll('a[href*="/krunk"]')).map(a => a.getAttribute('href'));
        return { title: document.title, gameLinksCount: links.length, sampleGameLinks: links.slice(0, 5), krunkLinks };
      })()`);

      await navigate("/charts", 1600);
      const chartsStats = await evalJS(`(() => {
        const links = Array.from(document.querySelectorAll('a[href*="/games/"]')).map(a => ({ href: a.getAttribute('href'), text: a.textContent?.trim().slice(0, 60) }));
        return { title: document.title, gameLinksCount: links.length, sampleGameLinks: links.slice(0, 5) };
      })()`);

      const firstHref = "/games/1001";
      discoveredPlaceId = "1001";

      await navigate(`/games/${discoveredPlaceId}`, 1800);
      await screenshot("01-game-detail.png");

      const beforeInteract = await evalJS(`(() => ({
        title: document.querySelector('h1')?.textContent?.trim() || '',
        upvotes: document.getElementById('game-upvotes')?.textContent?.trim(),
        favs: document.getElementById('game-favs')?.textContent?.trim(),
        playBtnPresent: !!document.getElementById('game-play-btn'),
      }))()`);

      await evalJS(`document.getElementById('game-like-btn')?.click()`);
      await sleep(700);
      await evalJS(`document.getElementById('game-fav-btn')?.click()`);
      await sleep(700);

      const afterVoteFav = await evalJS(`(() => ({
        upvotes: document.getElementById('game-upvotes')?.textContent?.trim(),
        favs: document.getElementById('game-favs')?.textContent?.trim(),
        toastText: document.querySelector('.rbx-toast, #rbx-toast-root')?.textContent?.trim() || '',
      }))()`);

      await evalJS(`document.getElementById('game-play-btn')?.click()`);
      await sleep(3000);
      await screenshot("02-play-overlay-astro.png");

      const afterPlay = await evalJS(`(() => {
        const modal = document.querySelector('#rbx-play-overlay, #rbx-play-modal, .rbx-play-overlay, [data-play-overlay]');
        const canvas = modal ? modal.querySelector('canvas') : document.querySelector('canvas#canvas');
        const toast = document.querySelector('.rbx-toast, #rbx-toast-root')?.textContent?.trim() || '';
        const statusText = modal?.querySelector('[id*="status"], .rbx-play-status, .rbx-pill')?.textContent?.trim() || '';
        return {
          playModalOpened: !!(modal && !modal.hidden && getComputedStyle(modal).display !== 'none'),
          canvasPresent: !!canvas,
          canvasSize: canvas ? { w: canvas.width, h: canvas.height } : null,
          statusText,
          toast,
        };
      })()`);

      const rccPost = ph.requests.filter((r) => r.method === "POST" && r.url.includes("/rcc/rooms"));
      const wasmReqs = ph.requests.filter(
        (r) => r.url.includes("WebClient.wasm") || r.url.includes("WasmLoader.js")
      );
      const rccWs = ph.webSockets.filter((w) => w.url.includes("/rcc/rooms"));
      const trendingReqs = ph.requests.filter((r) => r.url.includes("/roblox/trending"));
      ph.details = {
        homeStats,
        chartsStats,
        trendingReqs,
        discoveredPlaceId,
        beforeInteract,
        afterVoteFav,
        afterPlay,
        rccPostRooms: rccPost,
        wasmReqs,
        rccWs,
      };
      ph.status =
        afterPlay.playModalOpened &&
        afterPlay.canvasPresent &&
        rccPost.some((r) => r.status === 200 || r.status === 201) &&
        rccWs.some((w) => w.status === 101)
          ? "PASS"
          : "FAIL";
    });

    // =========================================================================
    // PHASE 4: Chat drawer WebSocket real-time push
    // =========================================================================
    await runPhase("04_chat_drawer_ws", async (ph) => {
      await navigate("/home", 1500);
      await evalJS(`document.getElementById('rbx-chat-header')?.click()`);
      await sleep(2000);
      await screenshot("04-chat-drawer.png");

      const chatInfo = await evalJS(`(() => {
        const drawer = document.getElementById('rbx-chat-drawer');
        const online = document.getElementById('rbx-chat-online-count')?.textContent?.trim();
        const friends = document.getElementById('rbx-chat-friends')?.innerText?.trim().slice(0, 300);
        const thread = document.getElementById('rbx-chat-thread')?.innerText?.trim().slice(0, 300);
        return {
          drawerPresent: !!drawer,
          dataOpen: drawer?.getAttribute('data-open'),
          online,
          friends,
          thread,
        };
      })()`);

      ph.details = { chatInfo, chatWebSockets: ph.webSockets };
      ph.status =
        chatInfo.dataOpen === "true" && ph.webSockets.some((w) => w.url.includes("/roblox/chat/ws") && w.status === 101)
          ? "PASS"
          : "FAIL";
    });

    // =========================================================================
    // PHASE 5: /my/avatar 2D <canvas> render + color/scale change
    // =========================================================================
    await runPhase("05_avatar_editor", async (ph) => {
      await navigate("/my/avatar", 1800);

      const beforeCanvas = await evalJS(`(() => {
        const vp = document.getElementById('avatar-viewport');
        const c = vp?.querySelector('canvas') || document.getElementById('avatar-canvas');
        if (!c) return { ok: false };
        const ctx = c.getContext('2d');
        let nonZero = 0, checksum = 0;
        if (ctx) {
          const data = ctx.getImageData(0, 0, c.width, c.height).data;
          for (let i = 0; i < data.length; i += 4) {
            if (data[i+3] > 0) nonZero++;
            checksum = (checksum + data[i] * 3 + data[i+1] * 5 + data[i+2] * 7) % 1000000007;
          }
        }
        return { ok: true, mode: ctx ? '2d' : 'webgl', w: c.width, h: c.height, nonZeroPixels: nonZero, checksum };
      })()`);

      await evalJS(`(() => {
        const setVal = (id, val) => {
          const el = document.getElementById(id);
          if (!el) return;
          el.value = val;
          el.dispatchEvent(new Event('input', { bubbles: true }));
          el.dispatchEvent(new Event('change', { bubbles: true }));
        };
        setVal('avatar-head-color', '#ff3366');
        setVal('avatar-torso-color', '#22cc88');
        setVal('avatar-height', '1.05');
        setVal('avatar-width', '0.92');
        document.getElementById('avatar-save-btn')?.click();
      })()`);
      await sleep(1500);
      await screenshot("05-avatar-editor.png");

      const afterCanvas = await evalJS(`(() => {
        const vp = document.getElementById('avatar-viewport');
        const c = vp?.querySelector('canvas') || document.getElementById('avatar-canvas');
        if (!c) return { ok: false };
        const ctx = c.getContext('2d');
        let nonZero = 0, checksum = 0;
        if (ctx) {
          const data = ctx.getImageData(0, 0, c.width, c.height).data;
          for (let i = 0; i < data.length; i += 4) {
            if (data[i+3] > 0) nonZero++;
            checksum = (checksum + data[i] * 3 + data[i+1] * 5 + data[i+2] * 7) % 1000000007;
          }
        }
        return {
          ok: true,
          mode: ctx ? '2d' : 'webgl',
          w: c.width,
          h: c.height,
          nonZeroPixels: nonZero,
          checksum,
          heightLabel: document.getElementById('avatar-height-val')?.textContent,
          widthLabel: document.getElementById('avatar-width-val')?.textContent,
          toast: document.querySelector('.rbx-toast, #rbx-toast-root')?.textContent?.trim() || '',
        };
      })()`);

      const avatarSaveReqs = ph.requests.filter(
        (r) => (r.method === "PUT" || r.method === "PATCH") && r.url.includes("/roblox/avatar")
      );
      ph.details = {
        beforeCanvas,
        afterCanvas,
        canvasChanged: beforeCanvas.mode === "webgl" ? beforeCanvas.w > 0 : beforeCanvas.checksum !== afterCanvas.checksum,
        avatarSaveReqs,
      };
      ph.status =
        beforeCanvas.ok &&
        (beforeCanvas.mode === "webgl" || (beforeCanvas.nonZeroPixels > 100 && beforeCanvas.checksum !== afterCanvas.checksum)) &&
        avatarSaveReqs.some((r) => r.status === 200)
          ? "PASS"
          : "FAIL";
    });

    // =========================================================================
    // PHASE 6: /catalog Try-On modal
    // =========================================================================
    await runPhase("06_catalog_tryon", async (ph) => {
      await navigate("/catalog", 1800);

      const gridInfo = await evalJS(`(() => {
        const cards = document.querySelectorAll('#cat-grid > *');
        return { count: cards.length, firstText: cards[0]?.textContent?.trim().slice(0, 80) || '' };
      })()`);

      await evalJS(`(() => {
        const btn = Array.from(document.querySelectorAll('#cat-grid button')).find(b => /RAP/i.test(b.textContent || ''));
        if (btn) btn.click();
        else document.querySelector('#cat-grid > *')?.click();
      })()`);
      await sleep(1000);

      const modalBeforeTryOn = await evalJS(`(() => {
        const modal = document.getElementById('rbx-item-modal');
        const wrap = document.getElementById('modal-tryon-wrap');
        const btn = document.getElementById('modal-tryon-btn');
        return {
          modalOpen: !!(modal && !modal.hidden && getComputedStyle(modal).display !== 'none'),
          tryonWrapHiddenAttr: wrap?.hasAttribute('hidden'),
          tryonWrapComputedDisplay: wrap ? getComputedStyle(wrap).display : null,
          tryonBtnPresent: !!btn,
        };
      })()`);

      await evalJS(`document.getElementById('modal-tryon-btn')?.click()`);
      await sleep(1000);
      await screenshot("06-catalog-tryon.png");

      const modalAfterTryOn = await evalJS(`(() => {
        const wrap = document.getElementById('modal-tryon-wrap');
        const c = wrap?.querySelector('canvas') || document.getElementById('modal-tryon-canvas');
        if (!c) return { canvasPresent: false };
        const ctx = c.getContext('2d');
        let nonZero = 0;
        if (ctx) {
          const data = ctx.getImageData(0, 0, c.width, c.height).data;
          for (let i = 0; i < data.length; i += 4) if (data[i+3] > 0) nonZero++;
        }
        return {
          canvasPresent: true,
          mode: ctx ? '2d' : 'webgl',
          w: c.width,
          h: c.height,
          nonZeroPixels: nonZero,
          wrapDisplayAfter: wrap ? getComputedStyle(wrap).display : null,
        };
      })()`);

      ph.details = { gridInfo, modalBeforeTryOn, modalAfterTryOn };
      ph.status =
        modalBeforeTryOn.modalOpen &&
        modalBeforeTryOn.tryonWrapComputedDisplay === "none" &&
        modalAfterTryOn.canvasPresent &&
        (modalAfterTryOn.mode === "webgl" ? modalAfterTryOn.w > 0 : modalAfterTryOn.nonZeroPixels > 100)
          ? "PASS"
          : "FAIL";
    });

    // =========================================================================
    // PHASE 7: Social Follow (/users/1/profile)
    // =========================================================================
    await runPhase("07_social_follow", async (ph) => {
      await navigate("/users/1/profile", 1500);
      const followInfo = await evalJS(`(() => {
        const followBtn = Array.from(document.querySelectorAll('button')).find(b => /follow/i.test(b.textContent || ''));
        if (!followBtn) return { found: false };
        const beforeText = followBtn.textContent.trim();
        followBtn.click();
        return { found: true, id: followBtn.id, beforeText };
      })()`);
      await sleep(1000);
      const followAfter = await evalJS(`(() => ({
        afterText: document.getElementById('prof-follow-btn')?.textContent?.trim() || '',
        toast: document.querySelector('.rbx-toast, #rbx-toast-root')?.textContent?.trim() || '',
      }))()`);
      const followReqs = ph.requests.filter((r) => r.url.includes("/roblox/social/follow"));
      ph.details = { followInfo, followAfter, followReqs };
      ph.status =
        followReqs.some((r) => r.status === 200 || r.status === 201) &&
        /following/i.test(followAfter.afterText)
          ? "PASS"
          : "FAIL";
    });

    // =========================================================================
    // PHASE 8: Legacy roblox_web Play Overlay + WASM + wt-shim + rcc_rooms WS
    // =========================================================================
    await runPhase("08_legacy_roblox_web_play_wasm_ws", async (ph) => {
      await navigate("/roblox-web", 2000);
      const legacyState = await evalJS(`(() => ({
        title: document.title,
        hasOpenPlayModal: typeof window.__rbxOpenPlayModal === 'function',
        hasUrlRewrite: typeof window.__rbxUrlRewrite === 'function',
      }))()`);

      const triggerRes = await evalJS(`(() => {
        if (typeof window.__rbxOpenPlayModal === 'function') {
          window.__rbxOpenPlayModal({ placeId: ${JSON.stringify(discoveredPlaceId)}, place: 'baseplate', title: 'Baseplate E2E' });
          return 'called __rbxOpenPlayModal';
        }
        return 'no __rbxOpenPlayModal';
      })()`);
      await sleep(800);

      // Click Play Now inside the modal if present
      const clickPlay = await evalJS(`(() => {
        const btn = document.getElementById('rbx-modal-play-btn');
        if (btn && !btn.disabled) { btn.click(); return 'clicked rbx-modal-play-btn'; }
        return 'modal play btn missing or disabled';
      })()`);
      await sleep(4500);
      await screenshot("02b-play-overlay-legacy.png");

      const legacyAfter = await evalJS(`(() => {
        const modal = document.getElementById('rbx-play-modal');
        const status = document.getElementById('rbx-canvas-status')?.textContent?.trim() || '';
        const log = document.getElementById('rbx-play-log')?.textContent?.trim().slice(0, 500) || '';
        const canvas = document.querySelector('#rbx-play-modal canvas, #rbx-game-canvas, canvas');
        return {
          modalVisible: !!(modal && !modal.hidden),
          status,
          log,
          canvasPresent: !!canvas,
          canvasSize: canvas ? { w: canvas.width, h: canvas.height } : null,
          wtShimInstalled: typeof window.WebTransport === 'function',
        };
      })()`);

      const wasmProbe = await evalJS(`(async () => {
        const out = {};
        try {
          const r1 = await fetch('/stomp/up/cdn/WebClient.wasm', { method: 'HEAD' });
          out.wasmHeadStatus = r1.status;
        } catch (e) {
          out.wasmHeadError = String(e);
        }
        try {
          const r1g = await fetch('/stomp/up/cdn/WebClient.wasm', { headers: { Range: 'bytes=0-15' } });
          out.wasmGetStatus = r1g.status;
          out.wasmGetType = r1g.headers.get('content-type');
          out.wasmGetLen = r1g.headers.get('content-length');
          const buf = await r1g.arrayBuffer();
          out.wasmMagic = Array.from(new Uint8Array(buf.slice(0, 4))).map(b => b.toString(16).padStart(2, '0')).join('');
        } catch (e) {
          out.wasmGetError = String(e);
        }
        try {
          const r2 = await fetch('/stomp/up/cdn/WasmLoader.js');
          const t2 = await r2.text();
          out.wasmLoaderStatus = r2.status;
          out.wasmLoaderBytes = t2.length;
        } catch (e) {
          out.wasmLoaderError = String(e);
        }
        return out;
      })()`);

      ph.details = {
        legacyState,
        triggerRes,
        clickPlay,
        legacyAfter,
        wasmProbe,
        rccWs: ph.webSockets.filter((w) => w.url.includes("/rcc/rooms")),
      };
      ph.status =
        wasmProbe.wasmHeadStatus === 200 &&
        wasmProbe.wasmGetStatus === 200 &&
        wasmProbe.wasmLoaderStatus === 200 &&
        wasmProbe.wasmLoaderBytes > 100 &&
        ph.webSockets.some((w) => w.url.includes("/rcc/rooms") && w.status === 101)
          ? "PASS"
          : "FAIL";
    });

    // =========================================================================
    // PHASE 9: /krunk/ load (last so Krunk SW doesn't affect Astro routes)
    // =========================================================================
    await runPhase("09_krunk_load", async (ph) => {
      await navigate("/krunk/", 4000);
      await screenshot("03-krunk.png");

      const krunkInfo = await evalJS(`(() => {
        const canvas = document.querySelector('canvas');
        return {
          title: document.title,
          url: location.href,
          canvasPresent: !!canvas,
          canvasSize: canvas ? { w: canvas.width, h: canvas.height } : null,
          bodyText: document.body.innerText.trim().slice(0, 250),
        };
      })()`);

      const krunkAssets = ph.requests.filter(
        (r) => r.url.includes("client.js") || r.url.includes("client.wasm") || r.url.includes("client.data")
      );
      ph.details = { krunkInfo, krunkAssets };
      ph.status = krunkInfo.canvasPresent && ph.failedRequests.length === 0 ? "PASS" : "FAIL";
    });

    report.finishedAt = new Date().toISOString();
    const reportPath = path.join(opts.outDir, "report.json");
    fs.writeFileSync(reportPath, JSON.stringify(report, null, 2));

    console.log(`\n=== E2E Play Probe Summary (${reportPath}) ===`);
    for (const p of report.phases) {
      console.log(
        `  [${p.status.padEnd(5)}] ${p.name} | consoleErr=${p.consoleErrors.length} exc=${p.exceptions.length} failReq=${p.failedRequests.length} leaks=${p.outboundLeaks.length} ws=${p.webSockets.length}`
      );
    }
    console.log(
      `Totals: consoleErrors=${report.totals.consoleErrors} exceptions=${report.totals.exceptions} failedRequests=${report.totals.failedRequests} outboundLeaks=${report.totals.outboundLeaks}`
    );
  } finally {
    if (!report.finishedAt) {
      report.finishedAt = new Date().toISOString();
      try {
        fs.writeFileSync(path.join(opts.outDir, "report.json"), JSON.stringify(report, null, 2));
      } catch {
        // ignore
      }
    }
    cdp.close();
    await closeTab(opts.cdp, target.id);
  }
}

main().catch((err) => {
  console.error("e2e-play-probe failed:", err);
  process.exit(1);
});
