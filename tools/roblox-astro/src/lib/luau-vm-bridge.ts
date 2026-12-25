// Invisible bridge wiring the Emscripten C11 Luau lifter + VM WASM module
// (/studio-wasm/luau_lift.wasm) into https://roblox.in.net/studio.
// Adds zero visible chrome, panels, tabs, or ribbon items. Every DOM node
// created or updated by executed recovered bytecode carries data-luau-vm="1".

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

interface LuauWasmModule {
  HEAPU8: Uint8Array;
  UTF8ToString(ptr: number): string;
  _luau_lift_alloc(size: number): number;
  _luau_lift_free(ptr: number): void;
  _luau_lift_stats_json(ptr: number, len: number): number;
  _luau_lift_version(): number;
  _luau_vm_new(): number;
  _luau_vm_free(vm: number): void;
  _luau_vm_string(vm: number, ptr: number, len: number): number;
  _luau_vm_free_str(ptr: number): void;
  _luau_vm_version(): number;
}

declare global {
  interface Window {
    __luauVm?: LuauVmBridgeHandle;
  }
}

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

function replayDomOps(ops: LuauVmDomOp[]): number {
  const root = getOrCreateHostRoot();
  const byId = new Map<number, HTMLElement>();
  let count = root.querySelectorAll('[data-luau-vm="1"]').length + 1;

  for (const op of ops) {
    if (op.op === 'getService' && op.name) {
      const el = document.createElement('div');
      el.setAttribute('data-luau-vm', '1');
      el.setAttribute('data-luau-op', 'getService');
      el.setAttribute('data-luau-service', op.name);
      el.style.display = 'none';
      root.appendChild(el);
      count++;
    } else if (op.op === 'createInstance' && op.id !== undefined) {
      const el = document.createElement('div');
      el.setAttribute('data-luau-vm', '1');
      el.setAttribute('data-luau-op', 'createInstance');
      el.setAttribute('data-luau-id', String(op.id));
      el.setAttribute('data-luau-class', op.className || 'Instance');
      el.style.display = 'none';
      byId.set(op.id, el);
      root.appendChild(el);
      count++;
    } else if (op.op === 'setProp' && op.id !== undefined && op.key) {
      const el = byId.get(op.id);
      if (el) {
        el.setAttribute(`data-luau-prop-${op.key.toLowerCase()}`, op.value ?? '');
        if (op.key === 'Name') el.setAttribute('data-luau-name', op.value ?? '');
      }
    } else if (op.op === 'setParent' && op.id !== undefined && op.parentId !== undefined) {
      const el = byId.get(op.id);
      const parent = byId.get(op.parentId);
      if (el && parent) parent.appendChild(el);
    } else if (op.op === 'methodCall' && op.method) {
      const el = document.createElement('div');
      el.setAttribute('data-luau-vm', '1');
      el.setAttribute('data-luau-op', 'methodCall');
      el.setAttribute('data-luau-method', op.method);
      el.style.display = 'none';
      root.appendChild(el);
      count++;
    }
  }
  return count;
}

export async function bootLuauVmBridge(
  moduleUrl = '/studio-wasm/studio_boot_module.luau'
): Promise<LuauVmBridgeHandle> {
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
  window.__luauVm = handle;

  try {
    // Load the Emscripten ES6 glue from /studio-wasm/luau_lift.js at runtime
    // so bundlers do not try to rewrite the public static asset path.
    const wasmGlueUrl = '/studio-wasm/luau_lift.js';
    const modFactory = (await import(/* @vite-ignore */ wasmGlueUrl)).default as (
      opts?: Record<string, unknown>
    ) => Promise<LuauWasmModule>;
    const mod = await modFactory({
      locateFile: (p: string) => `/studio-wasm/${p}`,
    });
    handle.liftVersion = mod.UTF8ToString(mod._luau_lift_version());
    handle.vmVersion = mod.UTF8ToString(mod._luau_vm_version());

    const resp = await fetch(moduleUrl);
    if (!resp.ok) {
      handle.error = `HTTP ${resp.status} fetching ${moduleUrl}`;
      return handle;
    }
    const bytes = new Uint8Array(await resp.arrayBuffer());
    const ptr = mod._luau_lift_alloc(bytes.length);
    mod.HEAPU8.set(bytes, ptr);

    try {
      const statsPtr = mod._luau_lift_stats_json(ptr, bytes.length);
      handle.stats = JSON.parse(mod.UTF8ToString(statsPtr));
      mod._luau_lift_free(statsPtr);

      const vm = mod._luau_vm_new();
      if (!vm) {
        handle.error = 'luau_vm_new returned null';
        return handle;
      }
      try {
        const resPtr = mod._luau_vm_string(vm, ptr, bytes.length);
        const res = JSON.parse(mod.UTF8ToString(resPtr)) as {
          ok: boolean;
          steps: number;
          dom_ops?: LuauVmDomOp[];
          error?: string;
        };
        mod._luau_vm_free_str(resPtr);
        handle.ok = Boolean(res.ok);
        handle.steps = Number(res.steps || 0);
        handle.domOps = Array.isArray(res.dom_ops) ? res.dom_ops : [];
        if (res.error) handle.error = res.error;
        handle.nodeCount = replayDomOps(handle.domOps);
      } finally {
        mod._luau_vm_free(vm);
      }
    } finally {
      mod._luau_lift_free(ptr);
    }
  } catch (err) {
    handle.error = err instanceof Error ? err.message : String(err);
  }
  return handle;
}
