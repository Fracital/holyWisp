/**
 * Shared CDP client, WebGL2/WASM instrumentation, and canonical Roblox boot phase contract.
 * Zero external dependencies — uses Node 24 built-in fetch and WebSocket.
 */

import http from "node:http";

export const CANONICAL_PHASES = [
  "loader_init",
  "wasm_compile",
  "vfs_mount",
  "patch_mount",
  "luau_module_load",
  "world_load",
  "first_frame",
  "first_render",
  "input_ready",
];

export const VIEWPORT = {
  width: 1280,
  height: 720,
  deviceScaleFactor: 1,
  mobile: false,
};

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

export async function openFreshTab(cdpBase) {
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

export async function closeTab(cdpBase, targetId) {
  if (!targetId) return;
  const base = cdpBase.replace(/\/+$/, "");
  try {
    await httpReq(`${base}/json/close/${targetId}`, "GET");
  } catch {
    // Ignore cleanup errors if tab already closed.
  }
}

export class CDPClient {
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
          msg = JSON.parse(typeof ev.data === "string" ? ev.data : Buffer.from(ev.data).toString("utf8"));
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

  send(method, params = {}, timeoutMs = 25000) {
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
      this.ws?.close();
    } catch {
      // ignore
    }
  }
}

export async function captureScreenshotPng(cdp, outPath, fsMod) {
  const { data } = await cdp.send("Page.captureScreenshot", {
    format: "png",
    fromSurface: true,
  });
  const buf = Buffer.from(data, "base64");
  fsMod.writeFileSync(outPath, buf);
  return buf.length;
}

export const BOOT_INSTRUMENTATION_JS = `(() => {
  if (window.__PARITY_PROBE__) return;
  const t0 = performance.now();
  const probe = {
    t0EpochMs: Date.now(),
    phases: [],
    phaseMap: {},
    wasmEvents: [],
    framesPresented: 0,
    firstFrameMs: null,
    firstRenderMs: null,
    webgl: {
      contextType: null,
      vendor: null,
      renderer: null,
      unmaskedVendor: null,
      unmaskedRenderer: null,
      version: null,
      shadingLanguageVersion: null,
      drawCallsTotal: 0,
      clearCallsTotal: 0,
      drawCallsThisFrame: 0,
      drawCallsPerFrame: [],
    },
    markPhase(name, source, detail) {
      const tMs = Math.round((performance.now() - t0) * 100) / 100;
      if (!this.phaseMap[name]) {
        const entry = { name, tMs, source: source || "probe", detail: detail || "" };
        this.phaseMap[name] = entry;
        this.phases.push(entry);
      }
      return this.phaseMap[name];
    },
  };
  window.__PARITY_PROBE__ = probe;

  // Instrument WebGL / WebGL2 context creation and draw calls
  const origGetContext = HTMLCanvasElement.prototype.getContext;
  HTMLCanvasElement.prototype.getContext = function (type, attrs) {
    const ctx = origGetContext.call(this, type, attrs);
    if (ctx && (type === "webgl2" || type === "webgl" || type === "experimental-webgl")) {
      if (!probe.webgl.contextType) {
        probe.webgl.contextType = type;
        try {
          probe.webgl.vendor = ctx.getParameter(ctx.VENDOR);
          probe.webgl.renderer = ctx.getParameter(ctx.RENDERER);
          probe.webgl.version = ctx.getParameter(ctx.VERSION);
          probe.webgl.shadingLanguageVersion = ctx.getParameter(ctx.SHADING_LANGUAGE_VERSION);
          const dbg = ctx.getExtension("WEBGL_debug_renderer_info");
          if (dbg) {
            probe.webgl.unmaskedVendor = ctx.getParameter(dbg.UNMASKED_VENDOR_WEBGL);
            probe.webgl.unmaskedRenderer = ctx.getParameter(dbg.UNMASKED_RENDERER_WEBGL);
          }
        } catch {}
      }
      if (!ctx.__parityWrapped) {
        ctx.__parityWrapped = true;
        const drawMethods = [
          "drawArrays",
          "drawElements",
          "drawArraysInstanced",
          "drawElementsInstanced",
          "drawRangeElements",
        ];
        for (const m of drawMethods) {
          if (typeof ctx[m] === "function") {
            const orig = ctx[m].bind(ctx);
            ctx[m] = function (...args) {
              probe.webgl.drawCallsTotal += 1;
              probe.webgl.drawCallsThisFrame += 1;
              if (probe.firstRenderMs === null) {
                probe.firstRenderMs = Math.round((performance.now() - t0) * 100) / 100;
                probe.markPhase("first_render", "webgl", m);
              }
              return orig(...args);
            };
          }
        }
        if (typeof ctx.clear === "function") {
          const origClear = ctx.clear.bind(ctx);
          ctx.clear = function (...args) {
            probe.webgl.clearCallsTotal += 1;
            return origClear(...args);
          };
        }
      }
    }
    return ctx;
  };

  // Instrument requestAnimationFrame to track frame boundaries & per-frame draw calls
  const origRaf = window.requestAnimationFrame.bind(window);
  window.requestAnimationFrame = function (cb) {
    return origRaf((ts) => {
      const beforeDraws = probe.webgl.drawCallsThisFrame;
      probe.webgl.drawCallsThisFrame = 0;
      if (probe.framesPresented > 0 && probe.webgl.drawCallsPerFrame.length < 120) {
        probe.webgl.drawCallsPerFrame.push(beforeDraws);
      }
      probe.framesPresented += 1;
      if (probe.firstFrameMs === null) {
        probe.firstFrameMs = Math.round((performance.now() - t0) * 100) / 100;
        probe.markPhase("first_frame", "raf", "frame#1");
      }
      return cb(ts);
    });
  };

  // Instrument WebAssembly compile/instantiate
  const wrapWasm = (fnName) => {
    const orig = WebAssembly[fnName];
    if (typeof orig !== "function") return;
    WebAssembly[fnName] = function (...args) {
      const startMs = Math.round((performance.now() - t0) * 100) / 100;
      const ev = { fn: fnName, startMs, endMs: null, ok: null };
      probe.wasmEvents.push(ev);
      const p = orig.apply(WebAssembly, args);
      if (p && typeof p.then === "function") {
        p.then(
          () => {
            ev.endMs = Math.round((performance.now() - t0) * 100) / 100;
            ev.ok = true;
            probe.markPhase("wasm_compile", "WebAssembly." + fnName, "compiled");
          },
          (err) => {
            ev.endMs = Math.round((performance.now() - t0) * 100) / 100;
            ev.ok = false;
            ev.error = String(err);
          }
        );
      }
      return p;
    };
  };
  wrapWasm("compileStreaming");
  wrapWasm("compile");
  wrapWasm("instantiateStreaming");
  wrapWasm("instantiate");
})();`;
