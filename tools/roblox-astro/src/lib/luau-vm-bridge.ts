// Invisible bridge wiring the Emscripten C11 upstream Luau VM WASM module
// (/studio-wasm/studio_luau.js + /studio-wasm/studio_luau.wasm) into
// https://roblox.int.eli.gift/studio.
// Exposes window.__studioLuau for live Luau execution and scene sync while
// keeping window.__luauVm populated for backwards compatibility.

export interface LuauVmDomOp {
  op: 'createInstance' | 'setProp' | 'setParent' | 'getService' | 'methodCall';
  id?: number;
  parentId?: number;
  className?: string;
  name?: string;
  key?: string;
  value?: string;
  method?: string;
}

export interface LuauVmBridgeHandle {
  liftVersion: string;
  vmVersion: string;
  moduleUrl: string;
  stats: Record<string, unknown> | null;
  ok: boolean;
  steps: number;
  domOps: LuauVmDomOp[];
  nodeCount: number;
  error?: string;
}

export interface StudioLuauExecResult {
  ok: boolean;
  error?: string;
  steps: number;
  output: Array<{ level: 'print' | 'warn' | 'error'; text: string }>;
  mutations: Array<Record<string, unknown>>;
  adornments: Array<Record<string, unknown>>;
}

export interface StudioLuauScenePayload {
  parts: unknown[];
  explorer?: unknown[];
  selectedIds?: number[];
  snapMove?: number;
  snapRotate?: number;
}

export interface StudioLuauHandle {
  ready: boolean;
  version: string;
  exec: (code: string) => StudioLuauExecResult;
  syncScene: (scene: StudioLuauScenePayload) => void;
  getAdornments: () => Array<Record<string, unknown>>;
  error?: string;
}

interface StudioLuauWasmModule {
  HEAPU8: Uint8Array;
  UTF8ToString(ptr: number): string;
  _hw_studio_luau_init(): number;
  _hw_studio_luau_exec(ptr: number, len: number): number;
  _hw_studio_luau_sync_scene(ptr: number, len: number): number;
  _hw_studio_luau_version(): number;
  _hw_studio_luau_alloc(size: number): number;
  _hw_studio_luau_free(ptr: number): void;
  _hw_studio_luau_free_str(ptr: number): void;
}

declare global {
  interface Window {
    __luauVm?: LuauVmBridgeHandle;
    __studioLuau?: StudioLuauHandle;
  }
}

const STUDIO_LUAU_JS_URL = '/studio-wasm/studio_luau.js';
const STUDIO_LUAU_WASM_URL = '/studio-wasm/studio_luau.wasm';

const encoder = new TextEncoder();

function getOrCreateHostRoot(): HTMLElement {
  let root = document.getElementById('luau-vm-host-root');
  if (!root) {
    root = document.createElement('div');
    root.id = 'luau-vm-host-root';
    root.setAttribute('data-luau-vm', '1');
    root.setAttribute('aria-hidden', 'true');
    root.style.display = 'contents';
    document.body.appendChild(root);
  }
  return root;
}

function emptyExecResult(error: string): StudioLuauExecResult {
  return {
    ok: false,
    error,
    steps: 0,
    output: [{ level: 'error', text: error }],
    mutations: [],
    adornments: [],
  };
}

function withUtf8Buffer<T>(
  mod: StudioLuauWasmModule,
  text: string,
  fn: (ptr: number, len: number) => T
): T {
  const bytes = encoder.encode(text);
  const allocSize = bytes.length > 0 ? bytes.length : 1;
  const ptr = mod._hw_studio_luau_alloc(allocSize);
  if (!ptr) {
    throw new Error('hw_studio_luau_alloc returned null');
  }
  try {
    if (bytes.length > 0) {
      mod.HEAPU8.set(bytes, ptr);
    } else {
      mod.HEAPU8[ptr] = 0;
    }
    return fn(ptr, bytes.length);
  } finally {
    mod._hw_studio_luau_free(ptr);
  }
}

function parseExecResult(raw: string): StudioLuauExecResult {
  const parsed = JSON.parse(raw) as Partial<StudioLuauExecResult>;
  const ok = Boolean(parsed.ok);
  const steps = Number(parsed.steps || 0);
  const output = Array.isArray(parsed.output) ? parsed.output : [];
  const mutations = Array.isArray(parsed.mutations) ? parsed.mutations : [];
  const adornments = Array.isArray(parsed.adornments) ? parsed.adornments : [];
  const result: StudioLuauExecResult = {
    ok,
    steps,
    output,
    mutations,
    adornments,
  };
  if (parsed.error) {
    result.error = String(parsed.error);
  }
  return result;
}

export async function bootLuauVmBridge(
  moduleUrl = STUDIO_LUAU_WASM_URL
): Promise<LuauVmBridgeHandle> {
  let lastAdornments: Array<Record<string, unknown>> = [];
  let loadedMod: StudioLuauWasmModule | null = null;

  const studioHandle: StudioLuauHandle = {
    ready: false,
    version: '',
    exec: (code: string): StudioLuauExecResult => {
      if (!loadedMod || !studioHandle.ready) {
        return emptyExecResult(studioHandle.error || 'Studio Luau VM is not ready');
      }
      try {
        const raw = withUtf8Buffer(loadedMod, code, (inPtr, inLen) => {
          const outPtr = loadedMod!._hw_studio_luau_exec(inPtr, inLen);
          if (!outPtr) {
            throw new Error('hw_studio_luau_exec returned null');
          }
          try {
            return loadedMod!.UTF8ToString(outPtr);
          } finally {
            loadedMod!._hw_studio_luau_free_str(outPtr);
          }
        });
        const res = parseExecResult(raw);
        lastAdornments = res.adornments;
        handle.steps += res.steps;
        return res;
      } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        return emptyExecResult(msg);
      }
    },
    syncScene: (scene: StudioLuauScenePayload): void => {
      if (!loadedMod || !studioHandle.ready) return;
      try {
        const json = JSON.stringify(scene);
        withUtf8Buffer(loadedMod, json, (inPtr, inLen) => {
          loadedMod!._hw_studio_luau_sync_scene(inPtr, inLen);
        });
      } catch {
        // Ignore transient serialization or sync errors so UI callers stay responsive.
      }
    },
    getAdornments: (): Array<Record<string, unknown>> => lastAdornments.slice(),
  };

  const handle: LuauVmBridgeHandle = {
    liftVersion: '',
    vmVersion: '',
    moduleUrl,
    stats: null,
    ok: false,
    steps: 0,
    domOps: [],
    nodeCount: 0,
  };

  window.__studioLuau = studioHandle;
  window.__luauVm = handle;

  try {
    // Load the Emscripten ES6 glue from /studio-wasm/studio_luau.js at runtime
    // so Astro/Vite does not try to bundle the static public ES module path.
    const modFactory = (await import(/* @vite-ignore */ STUDIO_LUAU_JS_URL)).default as (
      opts?: Record<string, unknown>
    ) => Promise<StudioLuauWasmModule>;
    const mod = await modFactory({
      locateFile: (p: string) => '/studio-wasm/' + p,
    });

    const initRc = mod._hw_studio_luau_init();
    const versionPtr = mod._hw_studio_luau_version();
    const version = versionPtr ? mod.UTF8ToString(versionPtr) : '';

    studioHandle.version = version;
    handle.vmVersion = version;
    handle.liftVersion = version;

    if (initRc !== 0) {
      const errMsg = `hw_studio_luau_init failed with code ${initRc}`;
      studioHandle.error = errMsg;
      handle.error = errMsg;
      return handle;
    }

    loadedMod = mod;
    studioHandle.ready = true;
    handle.ok = true;

    const root = getOrCreateHostRoot();
    root.setAttribute('data-luau-version', version);
    handle.nodeCount = root.querySelectorAll('[data-luau-vm="1"]').length + 1;
  } catch (err) {
    const msg = err instanceof Error ? err.message : String(err);
    studioHandle.error = msg;
    handle.error = msg;
  }

  return handle;
}
