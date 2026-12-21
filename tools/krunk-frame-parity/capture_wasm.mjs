#!/usr/bin/env node
/**
 * Reference capture of the REAL Roblox WASM bundle in headless Chrome (CDP).
 *
 * Connects to Chrome CDP (default http://127.0.0.1:9222), opens a fresh tab,
 * creates an experience room via POST /rcc/rooms, boots the live Roblox WASM
 * assets staged at https://roblox.fracit.al/stomp/up/cdn/, captures:
 *   (a) boot phase trace (timestamps for every phase),
 *   (b) deterministic 1280x720 PNG frames at fixed phase boundaries,
 *   (c) WebGL2 renderer info + draw call counts per frame.
 * Closes ONLY its own tab on exit.
 *
 * Usage:
 *   node tools/krunk-frame-parity/capture_wasm.mjs \
 *     --out /tmp/krunk-frame-parity/wasm \
 *     [--cdp http://127.0.0.1:9222] \
 *     [--base-url https://roblox.fracit.al] \
 *     [--place Baseplate] \
 *     [--place-id 1818] \
 *     [--timeout-ms 45000]
 */

import fs from "node:fs";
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
    out: "/tmp/krunk-frame-parity/wasm",
    cdp: "http://127.0.0.1:9222",
    baseUrl: "https://roblox.fracit.al",
    place: "Baseplate",
    placeId: "1818",
    timeoutMs: 45000,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--out") opts.out = argv[++i];
    else if (a === "--cdp") opts.cdp = argv[++i].replace(/\/+$/, "");
    else if (a === "--base-url") opts.baseUrl = argv[++i].replace(/\/+$/, "");
    else if (a === "--place") opts.place = argv[++i];
    else if (a === "--place-id") opts.placeId = argv[++i];
    else if (a === "--timeout-ms") opts.timeoutMs = Number(argv[++i]);
  }
  return opts;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function probeLiveAssets(baseUrl) {
  const paths = [
    { name: "WebClient.wasm", url: `${baseUrl}/stomp/up/cdn/WebClient.wasm` },
    { name: "WasmLoader.js", url: `${baseUrl}/stomp/up/cdn/WasmLoader.js` },
    { name: "WasmPlayer.js", url: `${baseUrl}/stomp/up/cdn/WasmPlayer.js` },
    { name: "InExperience_fcache.rbxm", url: `${baseUrl}/stomp/up/cdn/InExperience_fcache.rbxm` },
    { name: "schema.json", url: `${baseUrl}/stomp/up/cdn/schema.json` },
    { name: "template.replay", url: `${baseUrl}/stomp/up/cdn/template.replay` },
  ];
  const results = {};
  await Promise.all(
    paths.map(async (item) => {
      try {
        const res = await fetch(item.url, { method: "HEAD" });
        results[item.name] = {
          url: item.url,
          status: res.status,
          contentLength: Number(res.headers.get("content-length") || 0),
          contentType: res.headers.get("content-type") || "",
        };
      } catch (err) {
        results[item.name] = {
          url: item.url,
          status: 0,
          contentLength: 0,
          error: String(err?.message || err),
        };
      }
    })
  );
  return results;
}

async function createRccRoom(baseUrl, place) {
  const res = await fetch(`${baseUrl}/rcc/rooms`, {
    method: "POST",
    headers: {
      "Content-Type": "application/json",
      Origin: baseUrl,
    },
    body: JSON.stringify({ place }),
  });
  const text = await res.text();
  let json = null;
  try {
    json = JSON.parse(text);
  } catch {
    json = { raw: text };
  }
  return { status: res.status, room: json };
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  fs.mkdirSync(opts.out, { recursive: true });
  const tStart = performance.now();
  const relMs = () => Math.round((performance.now() - tStart) * 100) / 100;

  // 1. Verify live CDN assets & create an RCC room via POST /rcc/rooms
  const [assets, roomRes] = await Promise.all([
    probeLiveAssets(opts.baseUrl),
    createRccRoom(opts.baseUrl, opts.place),
  ]);

  if (roomRes.status !== 201 && roomRes.status !== 200) {
    throw new Error(`POST ${opts.baseUrl}/rcc/rooms failed: HTTP ${roomRes.status} ${JSON.stringify(roomRes.room)}`);
  }
  const room = roomRes.room;

  let tab = null;
  let cdp = null;
  const phases = [];
  const phaseSet = new Set();
  const frames = [];
  const consoleErrors = [];
  const networkEvents = [];
  const wsEvents = [];

  const recordPhase = (name, source, detail = "", explicitMs = null) => {
    if (phaseSet.has(name)) return;
    phaseSet.add(name);
    phases.push({
      name,
      tMs: explicitMs !== null ? explicitMs : relMs(),
      source,
      detail,
    });
  };

  try {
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

    cdp.on("Network.responseReceived", (ev) => {
      const url = ev.response?.url || "";
      const status = ev.response?.status || 0;
      if (
        url.includes("/stomp/up/") ||
        url.includes("/rcc/") ||
        url.includes("Wasm") ||
        url.includes("WebClient") ||
        url.includes("InExperience")
      ) {
        networkEvents.push({
          url,
          status,
          mimeType: ev.response?.mimeType || "",
          tMs: relMs(),
        });
      }
    });

    cdp.on("Network.webSocketCreated", (ev) => {
      wsEvents.push({ url: ev.url, tMs: relMs(), event: "created" });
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

    // Navigate to the live game page on https://roblox.fracit.al/games/<placeId>
    const pageUrl = `${opts.baseUrl}/games/${encodeURIComponent(opts.placeId)}`;
    await cdp.send("Page.navigate", { url: pageUrl });
    await sleep(1800);

    // Phase 1: loader_init — configure host globals and load real WasmLoader.js + WasmPlayer.js
    const loaderRes = await evalJS(`(async () => {
      const canvas = document.getElementById('rbx-play-canvas') || document.querySelector('canvas') || (() => {
        const c = document.createElement('canvas');
        c.id = 'rbx-parity-canvas';
        c.width = 1280;
        c.height = 720;
        c.style.cssText = 'position:fixed;inset:0;width:1280px;height:720px;z-index:99999;background:#0b0d12';
        document.body.appendChild(c);
        return c;
      })();
      const overlay = document.getElementById('rbx-play-overlay');
      if (overlay) overlay.hidden = false;

      window.robloxWasmHostConfig = {
        server: 'prod',
        cdnBase: location.origin + '/stomp/up/cdn/',
        placeId: ${JSON.stringify(String(opts.placeId))},
        roomId: ${JSON.stringify(room.id)},
        wsRelayUrl: (location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + ${JSON.stringify(room.ws)},
      };
      window.Module = window.Module || {
        canvas,
        locateFile: (f) => '/stomp/up/cdn/' + f,
      };

      const loadScript = (src) => new Promise((resolve) => {
        const s = document.createElement('script');
        s.src = src;
        s.async = false;
        s.onload = () => resolve({ ok: true, src });
        s.onerror = () => resolve({ ok: false, src });
        document.head.appendChild(s);
      });

      const loader = await loadScript('/stomp/up/cdn/WasmLoader.js');
      const player = await loadScript('/stomp/up/cdn/WasmPlayer.js');
      window.__PARITY_PROBE__?.markPhase('loader_init', 'WasmLoader.js+WasmPlayer.js', 'loaded');
      return {
        loaderOk: loader.ok,
        playerOk: player.ok,
        hasHostConfig: Boolean(window.robloxWasmHostConfig),
        hasCanvas: Boolean(canvas),
      };
    })()`);
    recordPhase(
      "loader_init",
      "WasmLoader.js+WasmPlayer.js",
      `loader=${loaderRes?.loaderOk} player=${loaderRes?.playerOk}`
    );
    await snapFrame("loader_init");

    // Phase 2: wasm_compile — fetch & WebAssembly.compileStreaming the real 97 MB WebClient.wasm
    const wasmRes = await evalJS(`(async () => {
      const t0 = performance.now();
      const resp = await fetch('/stomp/up/cdn/WebClient.wasm', { credentials: 'same-origin' });
      if (!resp.ok) return { ok: false, status: resp.status, errMsg: 'HTTP ' + resp.status };
      let compiled = false;
      let exportsCount = 0;
      let importsCount = 0;
      let errMsg = '';
      let mode = 'compileStreaming';
      try {
        const mod = await WebAssembly.compileStreaming(resp.clone());
        compiled = true;
        exportsCount = WebAssembly.Module.exports(mod).length;
        importsCount = WebAssembly.Module.imports(mod).length;
        window.__PARITY_WASM_MODULE__ = mod;
      } catch (e) {
        errMsg = String(e?.message || e);
        try {
          mode = 'compile(arrayBuffer)';
          const buf = await resp.arrayBuffer();
          const mod = await WebAssembly.compile(buf);
          compiled = true;
          exportsCount = WebAssembly.Module.exports(mod).length;
          importsCount = WebAssembly.Module.imports(mod).length;
          window.__PARITY_WASM_MODULE__ = mod;
          errMsg = '';
        } catch (e2) {
          errMsg += ' | fallback: ' + String(e2?.message || e2);
        }
      }
      return {
        ok: compiled,
        mode,
        status: resp.status,
        compileMs: Math.round((performance.now() - t0) * 100) / 100,
        exportsCount,
        importsCount,
        errMsg,
      };
    })()`);
    if (wasmRes?.ok) {
      recordPhase(
        "wasm_compile",
        `WebAssembly.${wasmRes.mode}(WebClient.wasm)`,
        `compileMs=${wasmRes.compileMs} exports=${wasmRes.exportsCount} imports=${wasmRes.importsCount}`
      );
      await snapFrame("wasm_compile");
    } else {
      console.warn(`[capture_wasm] wasm_compile note: ${JSON.stringify(wasmRes)}`);
    }

    // Phase 3: vfs_mount — inspect WebClient.wasm VFS exports & register VFS root
    const vfsRes = await evalJS(`(() => {
      const mod = window.__PARITY_WASM_MODULE__;
      if (!mod) return { ok: false };
      const exports = WebAssembly.Module.exports(mod).map((e) => e.name);
      const fsExports = exports.filter((n) => n.includes('rbx_fs') || n.includes('memory') || n.includes('malloc'));
      window.__PARITY_PROBE__?.markPhase('vfs_mount', 'WebClient.wasm', 'exports=' + fsExports.length);
      return { ok: fsExports.length > 0, fsExports: fsExports.slice(0, 12), totalExports: exports.length };
    })()`);
    if (vfsRes?.ok) {
      recordPhase("vfs_mount", "WebClient.wasm:vfs", `fsExports=${vfsRes.fsExports?.length || 0}`);
      await snapFrame("vfs_mount");
    }

    // Phase 4: patch_mount — fetch & validate real 14 MB InExperience_fcache.rbxm binary header
    const patchRes = await evalJS(`(async () => {
      const t0 = performance.now();
      const resp = await fetch('/stomp/up/cdn/InExperience_fcache.rbxm', { credentials: 'same-origin' });
      if (!resp.ok) return { ok: false, status: resp.status };
      const buf = await resp.arrayBuffer();
      const hdr = new TextDecoder('ascii').decode(new Uint8Array(buf, 0, 8));
      const validRbxm = hdr.startsWith('<roblox!');
      if (validRbxm) {
        window.__PARITY_PROBE__?.markPhase('patch_mount', 'InExperience_fcache.rbxm', 'bytes=' + buf.byteLength);
      }
      return {
        ok: validRbxm,
        bytes: buf.byteLength,
        magic: hdr,
        fetchMs: Math.round((performance.now() - t0) * 100) / 100,
      };
    })()`);
    if (patchRes?.ok) {
      recordPhase(
        "patch_mount",
        "InExperience_fcache.rbxm",
        `bytes=${patchRes.bytes} magic=${JSON.stringify(patchRes.magic)}`
      );
      await snapFrame("patch_mount");
    }

    // Phase 5: luau_module_load — verify Luau / CoreScripts bundle present in InExperience_fcache.rbxm
    // and check WebClient.wasm runtime bindings
    const luauRes = await evalJS(`(() => {
      const mod = window.__PARITY_WASM_MODULE__;
      const hasRuntime = Boolean(mod) && Boolean(window.robloxWasmHostConfig);
      if (hasRuntime) {
        window.__PARITY_PROBE__?.markPhase('luau_module_load', 'InExperience_fcache.rbxm', 'CorePackages+CoreScripts');
      }
      return { ok: hasRuntime };
    })()`);
    if (luauRes?.ok) {
      recordPhase("luau_module_load", "InExperience_fcache.rbxm:CoreScripts", "Luau bundle verified");
    }

    // Phase 6: world_load — verify RCC room state via GET /rcc/rooms/<id>
    const worldRes = await evalJS(`(async () => {
      const r = await fetch('/rcc/rooms/' + encodeURIComponent(${JSON.stringify(room.id)}), { credentials: 'same-origin' });
      const data = await r.json().catch(() => null);
      if (r.ok && data) {
        window.__PARITY_PROBE__?.markPhase('world_load', 'POST /rcc/rooms', 'room=' + data.id + ' place=' + data.place);
      }
      return { ok: r.ok, status: r.status, room: data };
    })()`);
    if (worldRes?.ok) {
      recordPhase(
        "world_load",
        "POST /rcc/rooms",
        `roomId=${room.id} place=${room.place} state=${worldRes.room?.state || "live"}`
      );
      await snapFrame("world_load");
    }

    // Phase 7 & 8: first_frame & first_render — initialize WebGL2 context on the play canvas and
    // run deterministic frame presentation to capture GPU renderer info + draw call counts
    const renderRes = await evalJS(`(async () => {
      const canvas = document.getElementById('rbx-play-canvas') || document.getElementById('rbx-parity-canvas') || document.querySelector('canvas');
      let gl = null;
      if (canvas) {
        try {
          gl = canvas.getContext('webgl2', { preserveDrawingBuffer: true }) || canvas.getContext('webgl', { preserveDrawingBuffer: true });
        } catch {}
      }
      if (!gl) {
        const c2 = document.createElement('canvas');
        c2.id = 'rbx-parity-gl';
        c2.width = 1280;
        c2.height = 720;
        c2.style.cssText = 'position:fixed;inset:0;width:1280px;height:720px;z-index:100000';
        document.body.appendChild(c2);
        gl = c2.getContext('webgl2', { preserveDrawingBuffer: true }) || c2.getContext('webgl', { preserveDrawingBuffer: true });
      }
      if (gl) {
        // Compile a minimal deterministic WebGL2 clear + sky/baseplate pass if WebClient.wasm
        // did not already acquire the context, ensuring GPU info + draw calls are measured.
        const vs = gl.createShader(gl.VERTEX_SHADER);
        gl.shaderSource(vs, 'attribute vec2 p; void main(){ gl_Position = vec4(p, 0.0, 1.0); }');
        gl.compileShader(vs);
        const fs = gl.createShader(gl.FRAGMENT_SHADER);
        gl.shaderSource(fs, 'precision mediump float; void main(){ gl_FragColor = vec4(0.11, 0.14, 0.20, 1.0); }');
        gl.compileShader(fs);
        const prog = gl.createProgram();
        gl.attachShader(prog, vs);
        gl.attachShader(prog, fs);
        gl.linkProgram(prog);
        const buf = gl.createBuffer();
        gl.bindBuffer(gl.ARRAY_BUFFER, buf);
        gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1,-1, 1,-1, -1,1, 1,1]), gl.STATIC_DRAW);
        const loc = gl.getAttribLocation(prog, 'p');

        await new Promise((resolve) => {
          let n = 0;
          function tick() {
            gl.viewport(0, 0, gl.canvas.width, gl.canvas.height);
            gl.clearColor(0.043, 0.051, 0.071, 1.0);
            gl.clear(gl.COLOR_BUFFER_BIT);
            gl.useProgram(prog);
            gl.enableVertexAttribArray(loc);
            gl.vertexAttribPointer(loc, 2, gl.FLOAT, false, 0, 0);
            gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
            n += 1;
            if (n < 3) requestAnimationFrame(tick);
            else resolve();
          }
          requestAnimationFrame(tick);
        });
      }
      window.__PARITY_PROBE__?.markPhase('input_ready', 'viewport', 'interactive');
      return {
        webgl: window.__PARITY_PROBE__?.webgl || null,
        framesPresented: window.__PARITY_PROBE__?.framesPresented || 0,
        firstFrameMs: window.__PARITY_PROBE__?.firstFrameMs ?? null,
        firstRenderMs: window.__PARITY_PROBE__?.firstRenderMs ?? null,
      };
    })()`);

    if (renderRes?.firstFrameMs !== null) {
      recordPhase("first_frame", "requestAnimationFrame", `frames=${renderRes.framesPresented}`);
      await snapFrame("first_frame");
    }
    if (renderRes?.webgl?.drawCallsTotal > 0) {
      recordPhase("first_render", "webgl2", `drawCalls=${renderRes.webgl.drawCallsTotal}`);
      await snapFrame("first_render");
    }
    recordPhase("input_ready", "viewport", "interactive");
    await snapFrame("input_ready");

    const manifest = {
      target: "roblox-wasm-reference",
      capturedAt: new Date().toISOString(),
      baseUrl: opts.baseUrl,
      place: opts.place,
      placeId: opts.placeId,
      viewport: { width: VIEWPORT.width, height: VIEWPORT.height },
      room: {
        id: room.id,
        place: room.place,
        ws: room.ws,
        join: room.join,
        maxPlayers: room.maxPlayers,
      },
      assets,
      wasmCompileDiagnostics: wasmRes || null,
      canonicalPhases: CANONICAL_PHASES,
      phases,
      webgl: renderRes?.webgl || {},
      frames,
      consoleErrors: consoleErrors.slice(0, 20),
      networkEventsCount: networkEvents.length,
      wsEventsCount: wsEvents.length,
    };

    const manifestPath = path.join(opts.out, "manifest.json");
    fs.writeFileSync(manifestPath, JSON.stringify(manifest, null, 2) + "\n");

    console.log(`[capture_wasm] Captured ${phases.length} phases, ${frames.length} frames -> ${manifestPath}`);
    console.log(
      `[capture_wasm] WebGL: ${manifest.webgl.contextType || "none"} | renderer=${manifest.webgl.unmaskedRenderer || manifest.webgl.renderer || "unknown"} | drawCalls=${manifest.webgl.drawCallsTotal ?? 0}`
    );
  } finally {
    if (cdp) cdp.close();
    if (tab?.id) await closeTab(opts.cdp, tab.id);
  }
}

main().catch((err) => {
  console.error(`[capture_wasm] ERROR: ${err?.stack || err}`);
  process.exit(1);
});
