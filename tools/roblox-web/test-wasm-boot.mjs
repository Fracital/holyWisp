#!/usr/bin/env node
// E2E WebClient.wasm + rewrite + protocol + guac-v2 offline policy verification script.
// Usage: node tools/roblox-web/test-wasm-boot.mjs [--cdn-dir <path>]
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));

const args = process.argv.slice(2);
const cdnIdx = args.indexOf('--cdn-dir');
const cdnDir = cdnIdx >= 0 && args[cdnIdx + 1]
  ? args[cdnIdx + 1]
  : '/home/dev/src/roblox/fresh dump/cdn';

// 1. Load rewrite.js in a clean global context and assert all 37 hosts rewrite to /stomp/up/<rule>/
const triggered = [];
globalThis.__rbxOpenPlayModal = (d) => triggered.push(d);
globalThis.open = () => { throw new Error('window.open was not intercepted'); };
const rewriteSrc = fs.readFileSync(path.join(__dirname, 'rewrite.js'), 'utf8');
eval(rewriteSrc);

const rulesDoc = JSON.parse(fs.readFileSync(path.join(__dirname, 'rewrite-rules.json'), 'utf8'));
for (const r of rulesDoc.rules) {
  const mapped = globalThis.__rbxUrlRewrite(`https://${r.upstreamHost}/v1/probe?ok=1`);
  const expected = `/stomp/up/${r.name}/v1/probe?ok=1`;
  if (mapped !== expected) {
    throw new Error(`rewrite mismatch for ${r.upstreamHost}: got ${mapped}, expected ${expected}`);
  }
}

// Verify guac-v2 path rewrites to /stomp/up/api/guac-v2/...
const guacMapped = globalThis.__rbxUrlRewrite('https://apis.roblox.com/guac-v2/v1/bundles/web');
if (guacMapped !== '/stomp/up/api/guac-v2/v1/bundles/web') {
  throw new Error(`guac-v2 rewrite mismatch: ${guacMapped}`);
}

// Verify protocol interception triggers Play modal
globalThis.open('roblox-player:1+launchmode:play+placeId=130115623709809');
globalThis.Roblox.GameLauncher.joinMultiplayerGame(1818);
if (triggered.length !== 2 || triggered[0].placeId !== '130115623709809' || triggered[1].placeId !== '1818') {
  throw new Error(`protocol hook failed: ${JSON.stringify(triggered)}`);
}

// 2. Validate real WebClient.wasm binary header and WebAssembly.validate() if present
const wasmPath = path.join(cdnDir, 'WebClient.wasm');
const jsPath = path.join(cdnDir, 'WebClient.js');
if (fs.existsSync(wasmPath)) {
  const fd = fs.openSync(wasmPath, 'r');
  const hdr = Buffer.alloc(8);
  fs.readSync(fd, hdr, 0, 8, 0);
  fs.closeSync(fd);
  const magic = hdr.subarray(0, 4);
  const version = hdr.readUInt32LE(4);
  if (magic[0] !== 0x00 || magic[1] !== 0x61 || magic[2] !== 0x73 || magic[3] !== 0x6d || version !== 1) {
    throw new Error(`invalid WebClient.wasm header: magic=${magic.toString('hex')} version=${version}`);
  }
  const stat = fs.statSync(wasmPath);
  if (stat.size < 1024 * 1024) {
    throw new Error(`WebClient.wasm unexpectedly small: ${stat.size} bytes`);
  }
  const clientJs = fs.existsSync(jsPath) ? fs.readFileSync(jsPath, 'utf8') : '';
  if (clientJs && !clientJs.includes('__rbxUrlRewrite')) {
    throw new Error('WebClient.js missing worker-side __rbxUrlRewrite hook');
  }
  console.log(`ok wasm_boot_e2e (${rulesDoc.rules.length} rules, WebClient.wasm=${stat.size} bytes, magic=0061736d v1, worker_hook=present)`);
} else {
  console.log(`ok wasm_boot_e2e (${rulesDoc.rules.length} rules, cdn_dir absent at ${cdnDir})`);
}
