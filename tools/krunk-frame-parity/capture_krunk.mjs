#!/usr/bin/env node
/**
 * Candidate capture of the KrunkNative renderer in headless Chrome (CDP).
 *
 * Drives the nearest available runnable web build under /home/dev/src/KrunkNative/
 * (dist/web/ -> cmake-build-web/ -> build-sdk-wasm/) over a local ephemeral HTTP
 * server with COOP/COEP headers, captures its REAL boot phases, WebGL2 renderer
 * info, draw call counts, and deterministic 1280x720 PNG frames, and records
 * every Roblox-parity gap honestly (never faking parity).
 *
 * Usage:
 *   node tools/krunk-frame-parity/capture_krunk.mjs \
 *     --out /tmp/krunk-frame-parity/krunk \
 *     [--cdp http://127.0.0.1:9222] \
 *     [--krunk-dir /home/dev/src/KrunkNative] \
 *     [--timeout-ms 25000]
 */

import fs from "node:fs";
import http from "node:http";
import path from "node:path";
import {
  BOOT_INSTRUMENTATION_JS,
  CANONICAL_PHASES,
  CDPClient,
  VIEWPORT,
  captureScreenshotPng,
  closeTab,
  openFreshTab,
} from "./_cdp.mjs";

function parseArgs(argv) {
  const opts = {
    out: "/tmp/krunk-frame-parity/krunk",
    cdp: "http://127.0.0.1:9222",
    krunkDir: "/home/dev/src/KrunkNative",
    timeoutMs: 25000,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--out") opts.out = argv[++i];
    else if (a === "--cdp") opts.cdp = argv[++i].replace(/\/+$/, "");
    else if (a === "--krunk-dir") opts.krunkDir = argv[++i];
    else if (a === "--timeout-ms") opts.timeoutMs = Number(argv[++i]);
  }
  return opts;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const MIME_TYPES = {
  ".html": "text/html; charset=utf-8",
  ".js": "application/javascript; charset=utf-8",
  ".mjs": "application/javascript; charset=utf-8",
  ".wasm": "application/wasm",
  ".css": "text/css; charset=utf-8",
  ".json": "application/json; charset=utf-8",
  ".png": "image/png",
  ".webp": "image/webp",
  ".svg": "image/svg+xml",
  ".data": "application/octet-stream",
  ".woff2": "font/woff2",
  ".ttf": "font/ttf",
};

function inspectKrunkArtifacts(krunkDir) {
  const candidates = ["dist/web", "cmake-build-web", "build-sdk-wasm"];
  const inventory = {};
  let chosenRoot = null;

  for (const rel of candidates) {
    const abs = path.join(krunkDir, rel);
    if (!fs.existsSync(abs)) {
      inventory[rel] = { exists: false };
      continue;
    }
    const files = {};
    for (const f of ["index.html", "client.js", "client.wasm", "client.data", "js/loader.js"]) {
      const fp = path.join(abs, f);
      if (fs.existsSync(fp)) {
        files[f] = fs.statSync(fp).size;
      }
    }
    inventory[rel] = { exists: true, files };
    if (!chosenRoot && files["index.html"] && files["client.wasm"]) {
      chosenRoot = abs;
    }
  }
  return { inventory, chosenRoot };
}

function startStaticServer(rootDir) {
  return new Promise((resolve, reject) => {
    const server = http.createServer((req, res) => {
      const urlPath = (req.url || "/").split("?")[0];
      const safeRel = path.normalize(urlPath).replace(/^(\.\.[/\\])+/, "");
      let filePath = path.join(rootDir, safeRel === "/" ? "index.html" : safeRel);
      if (!filePath.startsWith(rootDir)) {
        res.writeHead(403);
        res.end("forbidden");
        return;
      }
      if (!fs.existsSync(filePath) || fs.statSync(filePath).isDirectory()) {
        res.writeHead(404);
        res.end("not found");
        return;
      }
      const ext = path.extname(filePath).toLowerCase();
      res.writeHead(200, {
        "Content-Type": MIME_TYPES[ext] || "application/octet-stream",
        "Cross-Origin-Opener-Policy": "same-origin",
        "Cross-Origin-Embedder-Policy": "require-corp",
        "Cache-Control": "no-store",
      });
      fs.createReadStream(filePath).pipe(res);
    });
    server.on("error", reject);
    server.listen(0, "127.0.0.1", () => {
      const addr = server.address();
      resolve({ server, port: addr.port });
    });
  });
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  fs.mkdirSync(opts.out, { recursive: true });
  const tStart = performance.now();
  const relMs = () => Math.round((performance.now() - tStart) * 100) / 100;

  const { inventory, chosenRoot } = inspectKrunkArtifacts(opts.krunkDir);
  const gaps = [
    "No Roblox WebClient.wasm VFS mounter (rbx_fs_register_asset / WebClient.metadata.json / appStorage.json)",
    "No RBXM OTA patch mounter (InExperience_fcache.rbxm / UniversalAppPatchConfig_fcache.json)",
    "No Luau VM / CoreScripts / ModuleScript runtime loader",
    "No Roblox RCC room join / wt-relay / .rbxl binary world replicator (POST /rcc/rooms + schema.json + template.replay)",
    "Renders KrunkNative FPS UI/scene instead of Roblox experience viewport",
  ];

  const phases = [];
  const phaseSet = new Set();
  const frames = [];
  const consoleErrors = [];

  const recordPhase = (name, source, detail = "") => {
    if (phaseSet.has(name)) return;
    phaseSet.add(name);
    phases.push({ name, tMs: relMs(), source, detail });
  };

  if (!chosenRoot) {
    gaps.unshift(`No runnable KrunkNative web bundle (index.html + client.wasm) found under ${opts.krunkDir}`);
    const manifest = {
      target: "krunknative-experimental",
      capturedAt: new Date().toISOString(),
      krunkDir: opts.krunkDir,
      servedRoot: null,
      artifacts: inventory,
      canonicalPhases: CANONICAL_PHASES,
      phases: [],
      webgl: {},
      frames: [],
      gaps,
    };
    const manifestPath = path.join(opts.out, "manifest.json");
    fs.writeFileSync(manifestPath, JSON.stringify(manifest, null, 2) + "\n");
    console.log(`[capture_krunk] No runnable bundle found; recorded honest gap manifest -> ${manifestPath}`);
    return;
  }

  let srv = null;
  let tab = null;
  let cdp = null;

  try {
    srv = await startStaticServer(chosenRoot);
    const url = `http://127.0.0.1:${srv.port}/index.html`;

    tab = await openFreshTab(opts.cdp);
    cdp = new CDPClient(tab.webSocketDebuggerUrl);
    await cdp.connect();

    await cdp.send("Page.enable");
    await cdp.send("Runtime.enable");
    await cdp.send("Network.enable");
    await cdp.send("Emulation.setDeviceMetricsOverride", VIEWPORT);
    await cdp.send("Page.addScriptToEvaluateOnNewDocument", {
      source: BOOT_INSTRUMENTATION_JS,
    });

    cdp.on("Runtime.consoleAPICalled", (ev) => {
      const txt = (ev.args || []).map((a) => a.value ?? a.description ?? "").join(" ");
      if (ev.type === "error") consoleErrors.push(txt.slice(0, 300));
    });

    const evalJS = async (expression) => {
      const res = await cdp.send(
        "Runtime.evaluate",
        { expression, awaitPromise: true, returnByValue: true },
        opts.timeoutMs
      );
      if (res.exceptionDetails) {
        return { __evalError: res.exceptionDetails.text || "eval error" };
      }
      return res.result?.value;
    };

    const snapFrame = async (phaseName) => {
      const idx = String(frames.length + 1).padStart(2, "0");
      const file = `${idx}_${phaseName}.png`;
      const outPath = path.join(opts.out, file);
      const bytes = await captureScreenshotPng(cdp, outPath, fs);
      const probe = await evalJS(`(() => ({
        drawCallsTotal: window.__PARITY_PROBE__?.webgl?.drawCallsTotal ?? 0,
        framesPresented: window.__PARITY_PROBE__?.framesPresented ?? 0
      }))()`);
      frames.push({
        phase: phaseName,
        name: phaseName,
        file,
        width: VIEWPORT.width,
        height: VIEWPORT.height,
        bytes,
        tMs: relMs(),
        drawCalls: probe?.drawCallsTotal ?? 0,
        framesPresented: probe?.framesPresented ?? 0,
      });
    };

    await cdp.send("Page.navigate", { url });
    await sleep(800);

    // Check loader_init (js/loader.js + client.js)
    const initState = await evalJS(`(() => ({
      hasModule: Boolean(window.Module),
      hasCanvas: Boolean(document.getElementById('canvas')),
      wasmReady: Boolean(window.__krunknative_wasm_ready),
    }))()`);
    if (initState?.hasModule || initState?.hasCanvas) {
      recordPhase("loader_init", "dist/web/js/loader.js", `hasModule=${initState.hasModule}`);
      await snapFrame("loader_init");
    }

    // Poll up to 10s for KrunkNative client.wasm compile + first_frame + first_render
    const deadline = Date.now() + Math.min(opts.timeoutMs, 10000);
    let state = null;
    while (Date.now() < deadline) {
      state = await evalJS(`(() => ({
        wasmReady: Boolean(window.__krunknative_wasm_ready),
        wasmEvents: window.__PARITY_PROBE__?.wasmEvents || [],
        framesPresented: window.__PARITY_PROBE__?.framesPresented || 0,
        firstFrameMs: window.__PARITY_PROBE__?.firstFrameMs ?? null,
        firstRenderMs: window.__PARITY_PROBE__?.firstRenderMs ?? null,
        webgl: window.__PARITY_PROBE__?.webgl || {},
      }))()`);

      if (
        (state?.wasmReady || state?.wasmEvents?.some((e) => e.ok)) &&
        !phaseSet.has("wasm_compile")
      ) {
        recordPhase("wasm_compile", "dist/web/client.wasm", `wasmReady=${state.wasmReady}`);
        await snapFrame("wasm_compile");
      }
      if (state?.framesPresented > 0 && !phaseSet.has("first_frame")) {
        recordPhase("first_frame", "requestAnimationFrame", `frames=${state.framesPresented}`);
        await snapFrame("first_frame");
      }
      if (state?.webgl?.drawCallsTotal > 0 && !phaseSet.has("first_render")) {
        recordPhase("first_render", "webgl2", `drawCalls=${state.webgl.drawCallsTotal}`);
        await snapFrame("first_render");
      }
      if (
        phaseSet.has("wasm_compile") &&
        phaseSet.has("first_frame") &&
        (phaseSet.has("first_render") || Date.now() > deadline - 3000)
      ) {
        break;
      }
      await sleep(300);
    }

    // Note: vfs_mount, patch_mount, luau_module_load, world_load are intentionally NOT recorded
    // because KrunkNative does not implement Roblox VFS, RBXM patch mounting, Luau VM, or RCC world load.
    if (state?.wasmReady) {
      recordPhase("input_ready", "krunknative-canvas", "krunknative runtime ready (non-Roblox)");
      await snapFrame("input_ready");
    }

    const manifest = {
      target: "krunknative-experimental",
      capturedAt: new Date().toISOString(),
      krunkDir: opts.krunkDir,
      servedRoot: chosenRoot,
      artifacts: inventory,
      viewport: { width: VIEWPORT.width, height: VIEWPORT.height },
      canonicalPhases: CANONICAL_PHASES,
      phases,
      webgl: state?.webgl || {},
      frames,
      gaps,
      consoleErrors: consoleErrors.slice(0, 20),
    };

    const manifestPath = path.join(opts.out, "manifest.json");
    fs.writeFileSync(manifestPath, JSON.stringify(manifest, null, 2) + "\n");

    console.log(`[capture_krunk] Captured ${phases.length} phases, ${frames.length} frames -> ${manifestPath}`);
    console.log(
      `[capture_krunk] WebGL: ${manifest.webgl.contextType || "none"} | renderer=${manifest.webgl.unmaskedRenderer || manifest.webgl.renderer || "unknown"} | drawCalls=${manifest.webgl.drawCallsTotal ?? 0}`
    );
  } finally {
    if (cdp) cdp.close();
    if (tab?.id) await closeTab(opts.cdp, tab.id);
    if (srv?.server) {
      await new Promise((r) => srv.server.close(r));
    }
  }
}

main().catch((err) => {
  console.error(`[capture_krunk] ERROR: ${err?.stack || err}`);
  process.exit(1);
});
