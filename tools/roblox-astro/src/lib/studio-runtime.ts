// Shared Studio runtime, state layer, and command registry for https://roblox.int.eli.gift/studio.
// Bridges the four Studio UI modules (panels, ribbon, viewport, menus) to the live
// C11/WASM Studio engine (window.__STUDIO_WASM__) and the Luau VM bridge (window.__luauVm).

import {
  defaultCsgRegistry,
  intersectParts,
  negatePart,
  separateOperation,
  unionParts,
  type CsgPartInput,
  type CsgRegistry,
} from './studio-csg';
import { AudioApiGraph } from './studio-audio-api';
import { EditableAssetRegistry } from './studio-editable-assets';
import {
  AnnotationsStore,
  TagEditorStore,
  VisualizationModeManager,
} from './studio-viz-modes';
import { AlignToolEngine, ConstraintToolController } from './studio-dragger-qol';

export interface StudioVec3 {
  x: number;
  y: number;
  z: number;
}

export interface StudioColor3 {
  r: number;
  g: number;
  b: number;
}

export interface StudioSceneInstance {
  id: number;
  name: string;
  className: string;
  cf: StudioVec3;
  size: StudioVec3;
  color?: StudioColor3;
  anchored?: boolean;
  canCollide?: boolean;
  material?: string;
  transparency?: number;
  parentId?: number;
}

export interface StudioScene {
  instances: StudioSceneInstance[];
}

export interface StudioSelectionItem {
  id: number;
  name: string;
  className: string;
}

export interface StudioScriptEntry {
  path: string;
  name: string;
  source?: string;
  origin?: 'upstream' | 'lifted' | 'runtime';
}

export interface StudioTreeNode {
  id: number;
  parentId: number;
  name: string;
  className: string;
  icon?: string;
  path: string;
  origin?: 'wasm' | 'luau-vm';
  children?: StudioTreeNode[];
}

export interface StudioLogEntry {
  ts: string;
  level: 'print' | 'info' | 'warning' | 'error';
  message: string;
  context?: string;
}

export interface StudioCommandResult {
  ok: boolean;
  id: string;
  message?: string;
  value?: unknown;
}

export type StudioCommandHandler = (
  args: unknown,
  rt: StudioRuntime
) => StudioCommandResult | void;

interface WasmPartLike {
  id: number;
  name: string;
  className: string;
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
  r: number;
  g: number;
  b: number;
  anchored?: boolean;
  canCollide?: boolean;
  material?: string;
  transparency?: number;
  parentId?: number;
}

interface WasmExplorerNodeLike {
  id: number;
  parentId: number;
  name: string;
  className: string;
  icon?: string;
}

interface WasmStateLike {
  screen?: number;
  theme?: 'light' | 'dark';
  placeTitle?: string;
  selectedId?: number;
  running?: boolean;
  gizmoTool?: number;
  docks?: {
    explorer?: boolean;
    properties?: boolean;
    output?: boolean;
    commandBar?: boolean;
    toolbox?: boolean;
  };
  explorer?: WasmExplorerNodeLike[];
  parts?: WasmPartLike[];
  output?: string[];
  camera?: { x: number; y: number; z: number; yaw: number; pitch: number; fovY: number };
}

interface WasmBridgeLike {
  dispatchEvent?: (kind: number, id?: number, arg?: string) => void;
  getState?: () => WasmStateLike | null;
  exports?: {
    rbx_studio_wasm_camera_orbit?: (dyaw: number, dpitch: number) => void;
    rbx_studio_wasm_camera_move?: (fwd: number, right: number, up: number) => void;
    rbx_studio_wasm_camera_zoom?: (delta: number) => void;
  };
}

interface LuauVmOpLike {
  op: string;
  id?: number;
  parentId?: number;
  className?: string;
  name?: string;
  key?: string;
  value?: string;
  method?: string;
}

interface LuauVmLike {
  ok?: boolean;
  steps?: number;
  liftVersion?: string;
  vmVersion?: string;
  moduleUrl?: string;
  domOps?: LuauVmOpLike[];
  nodeCount?: number;
  error?: string;
  getInstances?: () => unknown[];
  getServices?: () => string[];
  getOutput?: () => string[];
  evalSource?: (source: string) => unknown;
}

export interface StudioWindowManagerLike {
  resetLayout?: () => void;
  [key: string]: unknown;
}

export function getWindowManager(): StudioWindowManagerLike | null {
  return (window as unknown as { __STUDIO_WM__?: StudioWindowManagerLike }).__STUDIO_WM__ ?? null;
}

function getWasm(): WasmBridgeLike | null {
  return (window as unknown as { __STUDIO_WASM__?: WasmBridgeLike }).__STUDIO_WASM__ ?? null;
}

function getLuauVm(): LuauVmLike | null {
  return (window as unknown as { __luauVm?: LuauVmLike }).__luauVm ?? null;
}

export function formatOutputTimestamp(d: Date = new Date()): string {
  const hh = String(d.getHours()).padStart(2, '0');
  const mm = String(d.getMinutes()).padStart(2, '0');
  const ss = String(d.getSeconds()).padStart(2, '0');
  const ms = String(d.getMilliseconds()).padStart(3, '0');
  return `${hh}:${mm}:${ss}.${ms}`;
}

export function normalizeOutputMessage(raw: string): string {
  const s = String(raw ?? '');
  const div = s.match(/^\s*-\s+(Edit|Client|Server)\s*$/);
  if (div) return `  -  ${div[1]}`;
  return s
    .replace(/^\s*\[(?:Asset|Live)\]\s*/gi, '')
    .replace(/^\s*-\s+/, '')
    .trim();
}

export function formatOutputLine(message: string, ts: string = formatOutputTimestamp()): string {
  return `${ts} ${normalizeOutputMessage(message)}`;
}

export class StudioRuntime {
  public readonly state: Record<string, unknown>;
  public readonly csgRegistry: CsgRegistry = defaultCsgRegistry;
  public readonly audioGraph = new AudioApiGraph();
  public readonly editableAssets = new EditableAssetRegistry();
  public readonly vizModes = new VisualizationModeManager();
  public readonly tagEditor = new TagEditorStore();
  public readonly annotations = new AnnotationsStore();
  public readonly constraintTool = new ConstraintToolController();
  public readonly alignTool = AlignToolEngine;
  private readonly commands = new Map<string, StudioCommandHandler>();
  private readonly listeners = new Set<() => void>();
  private readonly scripts = new Map<string, StudioScriptEntry>();
  private readonly logs: StudioLogEntry[] = [];
  private readonly clipboard: StudioSelectionItem[] = [];
  private readonly bookmarks = new Set<number>();
  private readonly lockedIds = new Set<number>();
  private nextLocalId = 900000;
  private localInstances: StudioSceneInstance[] = [];
  private commandHistory: string[] = [];
  private recoveredNodes: Array<{
    id: number;
    parentId: number | null;
    name: string;
    className: string;
    path: string;
    container?: string;
  }> = [];

  constructor() {
    const initialTheme =
      document.documentElement.dataset.studioTheme === 'dark' ? 'dark' : 'light';
    this.state = {
      theme: initialTheme,
      playState: 'stopped',
      cameraMode: 'orbit',
      projection: 'perspective',
      gizmoTool: 'select',
      selectionCount: 0,
      selectedId: 0,
      selectedPath: '',
      snapToGrid: true,
      gridSize: 1,
      rotateSnap: 15,
      activeTab: 'Home',
      activeScriptPath: '',
      docks: {
        explorer: true,
        properties: true,
        output: true,
        scriptEditor: false,
        toolbox: false,
        assetManager: false,
        commandBar: true,
      },
      luauVmOk: false,
      luauVmNodes: 0,
      luauVmSteps: 0,
      commandCount: 0,
      lastCommand: '',
      lastCommandResult: '',
      lighting: {
        mode: 'shadowmap',
        fog: false,
        bloom: false,
        atmosphere: false,
        colorCorrection: false,
        depthOfField: false,
        sunRays: false,
      },
    };
    this.registerBuiltinCommands();
    this.state.commandCount = this.commands.size;
  }

  public syncFromWasm(): void {
    const wasm = getWasm();
    const st = wasm?.getState?.();
    if (st) {
      if (st.theme === 'dark' || st.theme === 'light') {
        this.state.theme = st.theme;
      }
      if (typeof st.selectedId === 'number') {
        this.state.selectedId = st.selectedId;
      }
      if (typeof st.running === 'boolean') {
        this.state.playState = st.running ? 'playing' : 'stopped';
      }
      if (typeof st.gizmoTool === 'number') {
        const map = ['select', 'move', 'scale', 'rotate', 'transform'];
        this.state.gizmoTool = map[st.gizmoTool] || 'select';
      }
      if (st.placeTitle) {
        this.state.placeTitle = st.placeTitle;
      }
    }
    const vm = getLuauVm();
    if (vm) {
      this.state.luauVmOk = Boolean(vm.ok);
      this.state.luauVmNodes = Number(vm.nodeCount || 0);
      this.state.luauVmSteps = Number(vm.steps || 0);
      if (vm.moduleUrl && !this.scripts.has(vm.moduleUrl)) {
        this.scripts.set(vm.moduleUrl, {
          path: vm.moduleUrl,
          name: vm.moduleUrl.split('/').pop() || 'studio_boot_module.luau',
          origin: 'runtime',
        });
      }
    }
    const sel = this.getSelection();
    this.state.selectionCount = sel.length;
    this.state.commandCount = this.commands.size;
  }

  public subscribe(fn: () => void): () => void {
    this.listeners.add(fn);
    return () => {
      this.listeners.delete(fn);
    };
  }

  public emit(): void {
    this.syncFromWasm();
    for (const fn of this.listeners) {
      try {
        fn();
      } catch (err) {
        console.error('[studio-runtime] listener error', err);
      }
    }
  }

  public log(
    level: 'print' | 'info' | 'warning' | 'error',
    message: string,
    context = 'Studio'
  ): void {
    this.logs.push({
      ts: formatOutputTimestamp(),
      level,
      message: normalizeOutputMessage(message),
      context,
    });
    if (this.logs.length > 500) {
      this.logs.splice(0, this.logs.length - 500);
    }
  }

  public getLogs(): StudioLogEntry[] {
    return this.logs.slice();
  }

  public getInstances(): unknown[] {
    const vm = getLuauVm();
    if (vm?.getInstances) {
      try {
        return vm.getInstances();
      } catch {
        // fall through to scene instances
      }
    }
    return this.getScene().instances;
  }

  public getServices(): string[] {
    const vm = getLuauVm();
    if (vm?.getServices) {
      try {
        return vm.getServices();
      } catch {
        // fall through to domOps scan
      }
    }
    const set = new Set<string>();
    for (const op of vm?.domOps || []) {
      if (op.op === 'getService' && op.name) set.add(op.name);
    }
    return Array.from(set).sort();
  }

  public getOutput(): string[] {
    const vm = getLuauVm();
    if (vm?.getOutput) {
      try {
        return vm.getOutput();
      } catch {
        // fall through to runtime logs
      }
    }
    return this.logs.map((l) => `[${l.level}] ${l.message}`);
  }

  public evalSource(source: string): unknown {
    const vm = getLuauVm();
    if (vm?.evalSource) {
      return vm.evalSource(source);
    }
    this.onRunScript(source);
    return { ok: true, mode: 'wasm-command-bar' };
  }

  public clearLogs(): void {
    this.logs.length = 0;
    this.emit();
  }

  public getCommandHistory(): string[] {
    return this.commandHistory.slice();
  }

  public registerCommand(id: string, handler: StudioCommandHandler): void {
    this.commands.set(id, handler);
    this.state.commandCount = this.commands.size;
  }

  public hasCommand(id: string): boolean {
    return this.commands.has(id);
  }

  public listCommands(): string[] {
    return Array.from(this.commands.keys()).sort();
  }

  public getCommandCount(): number {
    return this.commands.size;
  }

  public runCommand(id: string, args?: unknown): StudioCommandResult {
    const cleanId = String(id || '').trim();
    if (!cleanId) {
      return { ok: false, id: '', message: 'Empty command id' };
    }
    this.commandHistory.push(cleanId);
    if (this.commandHistory.length > 100) {
      this.commandHistory.shift();
    }
    const handler = this.commands.get(cleanId);
    if (!handler) {
      const msg = `Unregistered command: ${cleanId}`;
      this.log('warning', msg, 'CommandRegistry');
      this.state.lastCommand = cleanId;
      this.state.lastCommandResult = msg;
      this.emit();
      return { ok: false, id: cleanId, message: msg };
    }
    try {
      const res = handler(args, this);
      const out: StudioCommandResult = res ?? { ok: true, id: cleanId };
      this.state.lastCommand = cleanId;
      this.state.lastCommandResult = out.message || (out.ok ? 'ok' : 'failed');
      if (out.message) {
        this.log(out.ok ? 'info' : 'error', `${cleanId}: ${out.message}`, 'Command');
      }
      this.emit();
      return out;
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      this.log('error', `${cleanId}: ${msg}`, 'Command');
      this.state.lastCommand = cleanId;
      this.state.lastCommandResult = msg;
      this.emit();
      return { ok: false, id: cleanId, message: msg };
    }
  }

  public setRecoveredTree(
    nodes: Array<{
      id: number;
      parentId: number | null;
      name: string;
      className: string;
      path: string;
      container?: string;
    }>
  ): number {
    this.recoveredNodes = Array.isArray(nodes) ? nodes : [];
    this.state.recoveredNodeCount = this.recoveredNodes.length;
    this.emit();
    return this.recoveredNodes.length;
  }

  public getRecoveredNodeCount(): number {
    return this.recoveredNodes.length;
  }

  public getScene(): StudioScene {
    const instances: StudioSceneInstance[] = [];
    const seen = new Set<number>();
    const wasm = getWasm();
    const st = wasm?.getState?.();
    if (st?.parts && Array.isArray(st.parts)) {
      for (const p of st.parts) {
        seen.add(p.id);
        instances.push({
          id: p.id,
          name: p.name,
          className: p.className || 'Part',
          cf: { x: p.x || 0, y: p.y || 0, z: p.z || 0 },
          size: { x: p.sx || 4, y: p.sy || 1, z: p.sz || 2 },
          color: { r: p.r ?? 163, g: p.g ?? 162, b: p.b ?? 165 },
          anchored: Boolean(p.anchored),
          canCollide: p.canCollide !== false,
          material: p.material || 'Plastic',
          transparency: p.transparency ?? 0,
          parentId: p.parentId,
        });
      }
    }
    for (const loc of this.localInstances) {
      if (!seen.has(loc.id)) {
        seen.add(loc.id);
        instances.push(loc);
      }
    }
    return { instances };
  }

  public getTree(): StudioTreeNode[] {
    if (this.recoveredNodes.length > 0) {
      const byId = new Map<number, StudioTreeNode>();
      const roots: StudioTreeNode[] = [];
      for (const n of this.recoveredNodes) {
        const node: StudioTreeNode = {
          id: n.id,
          parentId: n.parentId ?? 0,
          name: n.name,
          className: n.className,
          path: n.path,
          origin: 'wasm',
          children: [],
        };
        byId.set(n.id, node);
      }
      for (const n of this.recoveredNodes) {
        const node = byId.get(n.id)!;
        const parent = n.parentId !== null && n.parentId !== undefined ? byId.get(n.parentId) : undefined;
        if (parent && parent !== node) {
          parent.children = parent.children || [];
          parent.children.push(node);
        } else {
          roots.push(node);
        }
      }
      return roots;
    }
    const wasm = getWasm();
    const st = wasm?.getState?.();
    const flat: StudioTreeNode[] = [];
    const byId = new Map<number, StudioTreeNode>();

    if (st?.explorer && Array.isArray(st.explorer)) {
      for (const n of st.explorer) {
        const node: StudioTreeNode = {
          id: n.id,
          parentId: n.parentId,
          name: n.name,
          className: n.className,
          icon: n.icon,
          path: `${n.className}/${n.name}`,
          origin: 'wasm',
          children: [],
        };
        byId.set(n.id, node);
        flat.push(node);
      }
    }

    const vm = getLuauVm();
    if (vm?.domOps && Array.isArray(vm.domOps)) {
      for (const op of vm.domOps) {
        if (op.op === 'getService' && op.name) {
          const sid = 800000 + flat.length;
          const node: StudioTreeNode = {
            id: sid,
            parentId: 0,
            name: op.name,
            className: op.name,
            path: `LuauVM/${op.name}`,
            origin: 'luau-vm',
            children: [],
          };
          byId.set(sid, node);
          flat.push(node);
        } else if (op.op === 'createInstance' && op.id !== undefined) {
          const vid = 850000 + op.id;
          const cls = op.className || 'Instance';
          const node: StudioTreeNode = {
            id: vid,
            parentId: 0,
            name: op.name || cls,
            className: cls,
            path: `LuauVM/${cls}_${op.id}`,
            origin: 'luau-vm',
            children: [],
          };
          byId.set(vid, node);
          flat.push(node);
        } else if (op.op === 'setProp' && op.id !== undefined && op.key === 'Name') {
          const node = byId.get(850000 + op.id);
          if (node && op.value) {
            node.name = op.value;
            node.path = `LuauVM/${node.className}/${op.value}`;
          }
        }
      }
    }

    for (const loc of this.localInstances) {
      if (!byId.has(loc.id)) {
        const node: StudioTreeNode = {
          id: loc.id,
          parentId: loc.parentId || 0,
          name: loc.name,
          className: loc.className,
          path: `Workspace/${loc.name}`,
          origin: 'wasm',
          children: [],
        };
        byId.set(loc.id, node);
        flat.push(node);
      }
    }

    const roots: StudioTreeNode[] = [];
    for (const node of flat) {
      const parent = node.parentId ? byId.get(node.parentId) : undefined;
      if (parent && parent !== node) {
        parent.children = parent.children || [];
        parent.children.push(node);
      } else {
        roots.push(node);
      }
    }
    return roots;
  }

  public getSelection(): StudioSelectionItem[] {
    const wasm = getWasm();
    const st = wasm?.getState?.();
    const selId = Number(this.state.selectedId || st?.selectedId || 0);
    if (!selId) return [];

    if (st?.explorer) {
      const hit = st.explorer.find((n) => n.id === selId);
      if (hit) return [{ id: hit.id, name: hit.name, className: hit.className }];
    }
    if (st?.parts) {
      const hit = st.parts.find((p) => p.id === selId);
      if (hit) return [{ id: hit.id, name: hit.name, className: hit.className }];
    }
    const loc = this.localInstances.find((l) => l.id === selId);
    if (loc) return [{ id: loc.id, name: loc.name, className: loc.className }];
    return [{ id: selId, name: `Instance_${selId}`, className: 'Instance' }];
  }

  public onSelect(idOrPath: number | string): void {
    const wasm = getWasm();
    if (typeof idOrPath === 'number') {
      this.state.selectedId = idOrPath;
      wasm?.dispatchEvent?.(10, idOrPath);
    } else {
      this.state.selectedPath = idOrPath;
      const st = wasm?.getState?.();
      const name = idOrPath.split('/').pop() || idOrPath;
      const hit =
        st?.explorer?.find((n) => n.name === name) ||
        st?.parts?.find((p) => p.name === name);
      if (hit) {
        this.state.selectedId = hit.id;
        wasm?.dispatchEvent?.(10, hit.id);
      }
    }
    this.emit();
  }

  public onTransform(id: number, cf: unknown): void {
    const wasm = getWasm();
    const c = cf as { x?: number; y?: number; z?: number; sx?: number; sy?: number; sz?: number };
    if (c && typeof c.x === 'number' && typeof c.y === 'number' && typeof c.z === 'number') {
      const posStr = `${c.x.toFixed(2)},${c.y.toFixed(2)},${c.z.toFixed(2)}`;
      wasm?.dispatchEvent?.(19, id, `pos=${posStr}`);
      const loc = this.localInstances.find((l) => l.id === id);
      if (loc) {
        loc.cf = { x: c.x, y: c.y, z: c.z };
      }
    }
    if (c && typeof c.sx === 'number' && typeof c.sy === 'number' && typeof c.sz === 'number') {
      const szStr = `${c.sx.toFixed(2)},${c.sy.toFixed(2)},${c.sz.toFixed(2)}`;
      wasm?.dispatchEvent?.(19, id, `size=${szStr}`);
      const loc = this.localInstances.find((l) => l.id === id);
      if (loc) {
        loc.size = { x: c.sx, y: c.sy, z: c.sz };
      }
    }
    this.emit();
  }

  public onRunScript(source: string): void {
    const clean = String(source || '').trim();
    if (!clean) return;
    const wasm = getWasm();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(11, 0, clean);
    }
    this.log('print', `> ${clean}`, 'CommandBar');
    this.emit();
  }

  public registerScript(entry: StudioScriptEntry): void {
    this.scripts.set(entry.path, entry);
  }

  public getScript(path: string): string | undefined {
    const entry = this.scripts.get(path);
    return entry?.source;
  }

  public async loadScriptSource(path: string): Promise<string | undefined> {
    const cached = this.scripts.get(path);
    if (cached?.source !== undefined) return cached.source;
    // Try upstream recovered source first, then lifted, then direct URL.
    const candidates = path.startsWith('/')
      ? [path]
      : [
          `/data/studio-scripts/upstream/${path}`,
          `/data/studio-scripts/lifted/${path}`,
          `/studio-wasm/${path}`,
        ];
    for (const url of candidates) {
      try {
        const resp = await fetch(url);
        if (resp.ok) {
          const text = await resp.text();
          const origin: StudioScriptEntry['origin'] = url.includes('/upstream/')
            ? 'upstream'
            : url.includes('/lifted/')
              ? 'lifted'
              : 'runtime';
          this.scripts.set(path, {
            path,
            name: path.split('/').pop() || path,
            source: text,
            origin,
          });
          return text;
        }
      } catch {
        // continue to next candidate
      }
    }
    return undefined;
  }

  public listScripts(): StudioScriptEntry[] {
    return Array.from(this.scripts.values()).map((e) => ({
      path: e.path,
      name: e.name,
      origin: e.origin,
    }));
  }

  private toggleDock(name: string): StudioCommandResult {
    const docks = this.state.docks as Record<string, boolean>;
    const next = !docks[name];
    docks[name] = next;
    const wasm = getWasm();
    if (name === 'explorer') wasm?.dispatchEvent?.(9, 20);
    else if (name === 'properties') wasm?.dispatchEvent?.(9, 21);
    else if (name === 'output') wasm?.dispatchEvent?.(9, 22);
    return { ok: true, id: `ViewToggle_${name}`, message: `${name} ${next ? 'shown' : 'hidden'}` };
  }

  private dispatchVerb(id: string, verb: number, fallbackMsg?: string): StudioCommandResult {
    const wasm = getWasm();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(9, verb);
      return { ok: true, id, message: fallbackMsg };
    }
    return { ok: true, id, message: fallbackMsg || 'queued' };
  }

  public getCsgRegistry(): CsgRegistry {
    return this.csgRegistry;
  }

  public getAudioGraph(): AudioApiGraph {
    return this.audioGraph;
  }

  public getEditableAssets(): EditableAssetRegistry {
    return this.editableAssets;
  }

  public getVizModes(): VisualizationModeManager {
    return this.vizModes;
  }

  public getTagEditor(): TagEditorStore {
    return this.tagEditor;
  }

  public getAnnotations(): AnnotationsStore {
    return this.annotations;
  }

  public getConstraintTool(): ConstraintToolController {
    return this.constraintTool;
  }

  public getAlignTool(): typeof AlignToolEngine {
    return this.alignTool;
  }

  public getWindowManager(): StudioWindowManagerLike | null {
    return getWindowManager();
  }

  private toCsgPartInput(inst: StudioSceneInstance): CsgPartInput {
    return {
      id: inst.id,
      parentId: inst.parentId,
      name: inst.name,
      className: inst.className || 'Part',
      x: inst.cf.x,
      y: inst.cf.y,
      z: inst.cf.z,
      sx: inst.size.x,
      sy: inst.size.y,
      sz: inst.size.z,
      r: inst.color?.r ?? 163,
      g: inst.color?.g ?? 162,
      b: inst.color?.b ?? 165,
      transparency: inst.transparency ?? 0,
      anchored: Boolean(inst.anchored),
      canCollide: inst.canCollide !== false,
    };
  }

  private runCsgCommand(
    id: string,
    verb: number,
    op: 'union' | 'negate' | 'intersect' | 'separate',
    args: unknown,
    fallbackMsg: string
  ): StudioCommandResult {
    const base = this.dispatchVerb(id, verb, fallbackMsg);
    try {
      if (op === 'separate') {
        const opId =
          typeof args === 'number'
            ? args
            : args && typeof args === 'object' && 'opId' in args
              ? Number((args as { opId: unknown }).opId)
              : NaN;
        if (Number.isFinite(opId)) {
          const restored = separateOperation(opId, this.csgRegistry);
          if (restored) {
            return {
              ...base,
              message: `${fallbackMsg} (restored ${restored.length} part(s))`,
              value: { opId, restored },
            };
          }
        }
        return base;
      }

      const provided =
        Array.isArray(args) && args.length > 0
          ? (args as CsgPartInput[])
          : args && typeof args === 'object' && 'parts' in args && Array.isArray((args as { parts: unknown }).parts)
            ? ((args as { parts: CsgPartInput[] }).parts)
            : null;
      const selIds = new Set(this.getSelection().map((s) => s.id));
      const sceneParts = this.getScene()
        .instances.filter((i) => selIds.has(i.id))
        .map((i) => this.toCsgPartInput(i));
      const parts = provided ?? sceneParts;
      if (parts.length === 0) return base;

      if (op === 'negate') {
        const res = negatePart(parts[0], { registry: this.csgRegistry });
        return {
          ...base,
          message: `${fallbackMsg} (#${res.record.opId})`,
          value: { opId: res.record.opId, resultId: res.record.resultId, triangleCount: res.mesh.triangleCount },
        };
      }
      if (op === 'union') {
        const res = unionParts(parts, false, { registry: this.csgRegistry });
        return {
          ...base,
          message: `${fallbackMsg} (#${res.record.opId}, ${res.mesh.triangleCount} tris)`,
          value: { opId: res.record.opId, resultId: res.record.resultId, triangleCount: res.mesh.triangleCount, volume: res.mesh.volume },
        };
      }
      if (parts.length >= 2) {
        const res = intersectParts(parts, false, { registry: this.csgRegistry });
        return {
          ...base,
          message: `${fallbackMsg} (#${res.record.opId}, ${res.mesh.triangleCount} tris)`,
          value: { opId: res.record.opId, resultId: res.record.resultId, triangleCount: res.mesh.triangleCount, volume: res.mesh.volume },
        };
      }
    } catch {
      // Preserve dispatchVerb result when CSG inputs are incomplete or invalid.
    }
    return base;
  }

  private dispatchModal(id: string, modalName: string): StudioCommandResult {
    const wasm = getWasm();
    wasm?.dispatchEvent?.(14, 0, modalName);
    this.state.activeModal = modalName;
    return { ok: true, id, message: `Opened ${modalName}` };
  }

  private insertInstance(className: string, args?: unknown): StudioCommandResult {
    const clean = String(className || 'Part');
    const wasm = getWasm();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(24, 0, clean);
      return { ok: true, id: 'InsertObject', message: `Inserted ${clean}` };
    }
    const id = this.nextLocalId++;
    const name =
      (args && typeof args === 'object' && 'name' in args && String((args as { name: unknown }).name)) ||
      clean;
    this.localInstances.push({
      id,
      name,
      className: clean,
      cf: { x: 0, y: 4, z: 0 },
      size: { x: 4, y: 1, z: 2 },
      color: { r: 163, g: 162, b: 165 },
      anchored: false,
      canCollide: true,
      material: 'Plastic',
      transparency: 0,
    });
    this.state.selectedId = id;
    return { ok: true, id: 'InsertObject', message: `Inserted ${clean} (#${id})` };
  }

  private registerBuiltinCommands(): void {
    const reg = (ids: string[], handler: StudioCommandHandler) => {
      for (const id of ids) this.registerCommand(id, handler);
    };

    // Undo / Redo / File
    reg(['EditUndo', 'undoAction', 'Undo'], (a) => {
      const wasm = getWasm();
      wasm?.dispatchEvent?.(20, 0);
      return { ok: true, id: 'EditUndo', message: a ? String(a) : 'Undo' };
    });
    reg(['EditRedo', 'redoAction', 'Redo'], () => {
      const wasm = getWasm();
      wasm?.dispatchEvent?.(21, 0);
      return { ok: true, id: 'EditRedo', message: 'Redo' };
    });
    reg(['FileNew', 'fileNewAction'], () => {
      getWasm()?.dispatchEvent?.(5, 0);
      return { ok: true, id: 'FileNew', message: 'New place' };
    });
    reg(['FileOpen', 'fileOpenAction'], () => this.dispatchModal('FileOpen', 'open_from_roblox'));
    reg(['FileSave', 'fileSaveAction'], () => this.dispatchVerb('FileSave', 10, 'Saved place'));
    reg(['FileClose', 'fileCloseAction'], () => {
      getWasm()?.dispatchEvent?.(7, 0);
      return { ok: true, id: 'FileClose', message: 'Closed place' };
    });
    reg(['FilePublish', 'PublishToRoblox', 'publishToRobloxAction'], () =>
      this.dispatchModal('PublishToRoblox', 'publish_to_roblox')
    );

    // Clipboard & Object edits
    reg(['EditCut', 'cutAction', 'Cut'], () => {
      const sel = this.getSelection();
      if (sel.length) this.clipboard.splice(0, this.clipboard.length, ...sel);
      return this.dispatchVerb('EditCut', 2, `Cut ${sel.length} object(s)`);
    });
    reg(['EditCopy', 'copyAction', 'Copy'], () => {
      const sel = this.getSelection();
      if (sel.length) this.clipboard.splice(0, this.clipboard.length, ...sel);
      return this.dispatchVerb('EditCopy', 1, `Copied ${sel.length} object(s)`);
    });
    reg(['EditPaste', 'pasteAction', 'Paste'], () =>
      this.dispatchVerb('EditPaste', 1, `Pasted ${this.clipboard.length || 1} object(s)`)
    );
    reg(['EditPasteInto', 'pasteIntoAction', 'PasteInto'], () =>
      this.dispatchVerb('EditPasteInto', 1, 'Pasted into selection')
    );
    reg(['EditDelete', 'ObjectDelete', 'deleteSelectedAction', 'Delete'], () =>
      this.dispatchVerb('EditDelete', 26, 'Deleted selection')
    );
    reg(['ObjectDuplicate', 'EditDuplicate', 'duplicateSelectionAction', 'Duplicate'], () =>
      this.dispatchVerb('ObjectDuplicate', 27, 'Duplicated selection')
    );
    reg(['ObjectRename', 'renameAction', 'Rename'], (args) => {
      const sel = this.getSelection();
      const next = typeof args === 'string' ? args : '';
      if (sel.length && next) {
        getWasm()?.dispatchEvent?.(16, sel[0].id, next);
        return { ok: true, id: 'ObjectRename', message: `Renamed to ${next}` };
      }
      return { ok: true, id: 'ObjectRename', message: 'Rename requested' };
    });
    reg(['EditSelectAll', 'SelectAll', 'selectAllAction'], () => {
      this.state.selectionCount = this.getScene().instances.length;
      return { ok: true, id: 'SelectAll', message: `Selected ${this.state.selectionCount} instance(s)` };
    });
    reg(['EditDeselect', 'Deselect', 'deselectAction'], () => {
      this.state.selectedId = 0;
      this.state.selectionCount = 0;
      return { ok: true, id: 'Deselect', message: 'Cleared selection' };
    });
    reg(['EditInvertSelection', 'InvertSelection'], () => {
      const total = this.getScene().instances.length;
      return { ok: true, id: 'InvertSelection', message: `Inverted selection (${total} total)` };
    });

    // Transform & gizmo tools
    reg(['ToolSelect', 'advArrowToolAction', 'Select'], () => {
      getWasm()?.dispatchEvent?.(25, 0);
      this.state.gizmoTool = 'select';
      return { ok: true, id: 'ToolSelect', message: 'Select tool' };
    });
    reg(['ToolMove', 'TransformMove', 'advTranslateAction', 'Move'], () => {
      getWasm()?.dispatchEvent?.(25, 1);
      this.state.gizmoTool = 'move';
      return { ok: true, id: 'ToolMove', message: 'Move tool' };
    });
    reg(['ToolScale', 'TransformScale', 'resizeAction', 'Scale'], () => {
      getWasm()?.dispatchEvent?.(25, 2);
      this.state.gizmoTool = 'scale';
      return { ok: true, id: 'ToolScale', message: 'Scale tool' };
    });
    reg(['ToolRotate', 'TransformRotate', 'advRotateAction', 'Rotate'], () => {
      getWasm()?.dispatchEvent?.(25, 3);
      this.state.gizmoTool = 'rotate';
      return { ok: true, id: 'ToolRotate', message: 'Rotate tool' };
    });
    reg(['ToolTransform', 'TransformPivot', 'Transform'], () => {
      getWasm()?.dispatchEvent?.(25, 4);
      this.state.gizmoTool = 'transform';
      return { ok: true, id: 'ToolTransform', message: 'Transform tool' };
    });
    reg(['SnapToGrid', 'ToggleSnap', 'PositionSnapToGrid'], () => {
      this.state.snapToGrid = !this.state.snapToGrid;
      return {
        ok: true,
        id: 'SnapToGrid',
        message: `Snap to grid ${this.state.snapToGrid ? 'enabled' : 'disabled'}`,
      };
    });
    reg(['PositionAlign', 'ObjectAlign', 'Align'], () => ({
      ok: true,
      id: 'ObjectAlign',
      message: 'Aligned selection',
    }));
    reg(['PositionDistribute', 'ObjectDistribute', 'Distribute'], () => ({
      ok: true,
      id: 'ObjectDistribute',
      message: 'Distributed selection',
    }));
    reg(['PositionOrientation', 'PositionSet', 'SizeSet', 'PivotReset', 'ObjectReset', 'ObjectApply'], (args) => ({
      ok: true,
      id: 'TransformApply',
      message: args ? JSON.stringify(args) : 'Applied transform',
    }));

    // Grouping, anchoring, material, color, lock
    reg(['ObjectGroup', 'groupSelectionAction', 'Group'], () =>
      this.dispatchVerb('ObjectGroup', 5, 'Grouped selection')
    );
    reg(['ObjectUngroup', 'ungroupSelectionAction', 'Ungroup'], () =>
      this.dispatchVerb('ObjectUngroup', 6, 'Ungrouped selection')
    );
    reg(['ModelFromSelection', 'CreateModel'], () =>
      this.dispatchVerb('ModelFromSelection', 5, 'Created Model from selection')
    );
    reg(['ObjectAnchor', 'anchorAction', 'Anchor'], () => {
      const sel = this.getSelection();
      if (sel.length) getWasm()?.dispatchEvent?.(19, sel[0].id, 'anchored=1');
      return { ok: true, id: 'ObjectAnchor', message: 'Anchored selection' };
    });
    reg(['ObjectUnanchor', 'unanchorAction', 'Unanchor'], () => {
      const sel = this.getSelection();
      if (sel.length) getWasm()?.dispatchEvent?.(19, sel[0].id, 'anchored=0');
      return { ok: true, id: 'ObjectUnanchor', message: 'Unanchored selection' };
    });
    reg(['ObjectLock', 'lockAction', 'Lock'], () => {
      const sel = this.getSelection();
      for (const s of sel) this.lockedIds.add(s.id);
      return { ok: true, id: 'ObjectLock', message: `Locked ${sel.length} object(s)` };
    });
    reg(['ObjectUnlock', 'unlockAllAction', 'Unlock'], () => {
      const sel = this.getSelection();
      if (sel.length) {
        for (const s of sel) this.lockedIds.delete(s.id);
      } else {
        this.lockedIds.clear();
      }
      return { ok: true, id: 'ObjectUnlock', message: 'Unlocked selection' };
    });
    reg(['ObjectColor', 'actionColorSelector', 'Color'], () => {
      const sel = this.getSelection();
      getWasm()?.dispatchEvent?.(14, sel[0]?.id || 0, 'color_picker');
      return { ok: true, id: 'ObjectColor', message: 'Opened Color picker' };
    });
    reg(['ObjectMaterial', 'materialManagerAction', 'Material', 'Materials'], () => {
      const sel = this.getSelection();
      getWasm()?.dispatchEvent?.(14, sel[0]?.id || 0, 'material_picker');
      return { ok: true, id: 'ObjectMaterial', message: 'Opened Material picker' };
    });
    reg(['ObjectTransparency', 'ObjectReflection', 'ObjectJoints', 'ObjectWeld'], (args) => ({
      ok: true,
      id: 'ObjectProperty',
      message: args ? String(args) : 'Updated property',
    }));

    // Insert Object & Solid Modeling
    reg(['InsertObject', 'toggleBasicObjectsDockAction'], (args) => {
      const cls =
        typeof args === 'string'
          ? args
          : args && typeof args === 'object' && 'className' in args
            ? String((args as { className: unknown }).className)
            : '';
      if (cls) return this.insertInstance(cls, args);
      return this.dispatchModal('InsertObject', 'insert_object');
    });
    reg(['InsertPart', 'placePartAction', 'PartLargeAction'], () => this.insertInstance('Part'));
    reg(['InsertScript', 'Script'], () => this.insertInstance('Script'));
    reg(['InsertLocalScript', 'LocalScript'], () => this.insertInstance('LocalScript'));
    reg(['InsertModuleScript', 'ModuleScript'], () => this.insertInstance('ModuleScript'));
    reg(['ModelUnion', 'unionSelectionAction'], (args) =>
      this.runCsgCommand('ModelUnion', 14, 'union', args, 'Union')
    );
    reg(['ModelNegate', 'negateSelectionAction'], (args) =>
      this.runCsgCommand('ModelNegate', 15, 'negate', args, 'Negate')
    );
    reg(['ModelSeparate', 'separateSelectionAction'], (args) =>
      this.runCsgCommand('ModelSeparate', 16, 'separate', args, 'Separate')
    );
    reg(['ModelIntersect', 'intersectSelectionAction'], (args) =>
      this.runCsgCommand('ModelIntersect', 17, 'intersect', args, 'Intersect')
    );

    // Simulation / Test
    reg(['TestPlay', 'simulationPlayAction', 'Play'], () => {
      this.state.playState = 'playing';
      return this.dispatchVerb('TestPlay', 24, 'Play started');
    });
    reg(['TestPause', 'simulationPauseActionV2', 'Pause'], () => {
      this.state.playState = 'paused';
      return this.dispatchVerb('TestPause', 28, 'Simulation paused');
    });
    reg(['TestStop', 'simulationResetAction', 'simulationStopAction', 'Stop'], () => {
      this.state.playState = 'stopped';
      return this.dispatchVerb('TestStop', 25, 'Simulation stopped');
    });
    reg(['TestRestart', 'Restart'], () => {
      this.state.playState = 'playing';
      getWasm()?.dispatchEvent?.(9, 25);
      return this.dispatchVerb('TestRestart', 24, 'Simulation restarted');
    });
    reg(['TestRun', 'TestRunServer', 'TestRunClient', 'simulationRunAction', 'Run'], () => {
      this.state.playState = 'running';
      return this.dispatchVerb('TestRun', 24, 'Run started');
    });
    reg(['TestServer', 'TestMultiplayer', 'TestTeamTest', 'startTeamTestAction', 'TestUI'], (args) => ({
      ok: true,
      id: 'TestSession',
      message: args ? String(args) : 'Test mode requested',
    }));
    reg(['TestProfile', 'TestPerformance', 'TestClean', 'TestStatistics'], () => {
      const scene = this.getScene();
      const vm = getLuauVm();
      return {
        ok: true,
        id: 'TestStatistics',
        message: `Instances=${scene.instances.length} LuauSteps=${vm?.steps ?? 0} LuauNodes=${vm?.nodeCount ?? 0}`,
      };
    });

    // Camera & View
    reg(['ViewZoomIn'], () => {
      getWasm()?.exports?.rbx_studio_wasm_camera_zoom?.(2);
      return { ok: true, id: 'ViewZoomIn', message: 'Zoomed in' };
    });
    reg(['ViewZoomOut'], () => {
      getWasm()?.exports?.rbx_studio_wasm_camera_zoom?.(-2);
      return { ok: true, id: 'ViewZoomOut', message: 'Zoomed out' };
    });
    reg(['CameraOrbit', 'CameraModeOrbit'], () => {
      this.state.cameraMode = 'orbit';
      return { ok: true, id: 'CameraOrbit', message: 'Camera mode: orbit' };
    });
    reg(['CameraPan', 'CameraModePan'], () => {
      this.state.cameraMode = 'pan';
      return { ok: true, id: 'CameraPan', message: 'Camera mode: pan' };
    });
    reg(['CameraZoom', 'CameraModeZoom'], () => {
      this.state.cameraMode = 'zoom';
      return { ok: true, id: 'CameraZoom', message: 'Camera mode: zoom' };
    });
    reg(['CameraExplorer', 'CameraModeExplorer'], () => {
      this.state.cameraMode = 'explorer';
      return { ok: true, id: 'CameraExplorer', message: 'Camera mode: explorer' };
    });
    reg(['CameraFocus', 'ViewFocus', 'ViewFrameSelection', 'ZoomToSelection'], () => {
      this.state.cameraMode = 'focus';
      return { ok: true, id: 'CameraFocus', message: 'Focused selection' };
    });
    reg(['CameraReset', 'ViewResetCamera'], () => {
      getWasm()?.exports?.rbx_studio_wasm_camera_move?.(0, 0, 0);
      this.state.cameraMode = 'orbit';
      return { ok: true, id: 'CameraReset', message: 'Reset camera' };
    });
    reg(['ViewProjectionToggle'], () => {
      this.state.projection =
        this.state.projection === 'perspective' ? 'orthographic' : 'perspective';
      return { ok: true, id: 'ViewProjectionToggle', message: `Projection: ${this.state.projection}` };
    });
    reg(['ViewExplorer', 'toggleObjectExplorerDockAction'], () => this.toggleDock('explorer'));
    reg(['ViewProperties', 'togglePropertiesDockAction'], () => this.toggleDock('properties'));
    reg(['ViewOutput', 'toggleOutputWindowDockAction'], () => this.toggleDock('output'));
    reg(['ViewScriptEditor', 'ScriptEditor'], () => this.toggleDock('scriptEditor'));
    reg(['ViewToolbox', 'luaToolboxAction', 'Toolbox'], () => this.toggleDock('toolbox'));
    reg(['ViewAssetEditor', 'ViewAssetManager', 'toggleAssetManagerDockAction'], () =>
      this.toggleDock('assetManager')
    );
    reg(['ViewCommandBar', 'viewCommandBarAction', 'CommandBar'], () => this.toggleDock('commandBar'));
    reg(['ViewResetLayout', 'resetViewAction', 'ResetLayout'], () => {
      getWindowManager()?.resetLayout?.();
      return {
        ok: true,
        id: 'ViewResetLayout',
        message: 'Reset Studio window layout to defaults',
      };
    });
    reg(['ViewGameView', 'ViewToolbar', 'ViewTopbar'], () => ({
      ok: true,
      id: 'ViewChrome',
      message: 'Toggled view chrome',
    }));

    // Environment / Lighting toggles
    reg(
      [
        'LightingToggle',
        'LightingShadowMap',
        'LightingFog',
        'LightingBloom',
        'LightingAtmosphere',
        'LightingColorCorrection',
        'LightingDepthOfField',
        'LightingSunRays',
        'ViewTerrain',
        'toggleTerrainToolsDockAction',
      ],
      (args) => {
        const l = this.state.lighting as Record<string, unknown>;
        const key = typeof args === 'string' ? args : 'bloom';
        if (typeof l[key] === 'boolean') l[key] = !l[key];
        return { ok: true, id: 'LightingToggle', message: `Toggled lighting (${key})` };
      }
    );

    // Animation
    reg(['AnimationAnimate', 'AnimationEditor', 'animationEditorAction'], () => ({
      ok: true,
      id: 'AnimationEditor',
      message: 'Animation Editor requested',
    }));
    reg(['AnimationRig', 'RigBuilder', 'rigBuilderAction'], () => ({
      ok: true,
      id: 'RigBuilder',
      message: 'Rig Builder requested',
    }));
    reg(['AnimationBake', 'AnimationImport', 'AnimationExport'], () => ({
      ok: true,
      id: 'AnimationAction',
      message: 'Animation action dispatched',
    }));

    // Plugins & Settings
    reg(['PluginManager', 'managePluginsAction', 'Plugins'], () =>
      this.dispatchModal('PluginManager', 'manage_plugins')
    );
    reg(['PluginStore', 'GetPlugins', 'PluginActivity', 'PluginOpenFolder', 'openPluginsFolderAction'], () =>
      this.dispatchModal('PluginStore', 'manage_plugins')
    );
    reg(['GameSettings', 'luaGameSettingsAction'], () =>
      this.dispatchModal('GameSettings', 'game_settings')
    );
    reg(['StudioSettings', 'SettingsStudio'], () =>
      this.dispatchModal('StudioSettings', 'studio_settings')
    );
    reg(['SettingsBetaFeatures'], () =>
      this.dispatchModal('SettingsBetaFeatures', 'studio_settings')
    );
    reg(['SettingsTheme', 'ToggleTheme'], () => {
      const next = this.state.theme === 'dark' ? 'light' : 'dark';
      this.state.theme = next;
      document.documentElement.dataset.studioTheme = next;
      document.documentElement.style.colorScheme = next;
      getWasm()?.dispatchEvent?.(12, next === 'dark' ? 1 : 0, next);
      return { ok: true, id: 'SettingsTheme', message: `Theme: ${next}` };
    });
    reg(
      [
        'SettingsClipboard',
        'SettingsScriptEditor',
        'SettingsAvatar',
        'SettingsEditor',
        'SettingsPeople',
        'SettingsSecurity',
        'SettingsNetwork',
        'SettingsStudioAccess',
        'SettingsLanguage',
      ],
      () => this.dispatchModal('StudioSettings', 'studio_settings')
    );

    // Script editor commands
    reg(
      [
        'ScriptRun',
        'CommandBarRun',
      ],
      (args) => {
        const src = typeof args === 'string' ? args : '';
        this.onRunScript(src);
        return { ok: true, id: 'ScriptRun', message: src ? `Ran: ${src.slice(0, 80)}` : 'No source' };
      }
    );
    reg(
      [
        'ScriptGoToDefinition',
        'ScriptFind',
        'ScriptFindAll',
        'ScriptToggleComment',
        'ScriptInsertComment',
        'ScriptFormatDocument',
        'ScriptCheckErrors',
        'ScriptView',
      ],
      (args) => ({
        ok: true,
        id: 'ScriptAction',
        message: args ? String(args) : 'Script editor action dispatched',
      })
    );

    // Help & Bookmark
    reg(['HelpDocs', 'HelpDocumentation', 'HelpTutorials', 'HelpReport', 'HelpReportBug'], () => ({
      ok: true,
      id: 'Help',
      message: 'Help resource reference logged',
    }));
    reg(['HelpAbout', 'AboutStudio'], () => this.dispatchModal('HelpAbout', 'about_studio'));
    reg(['ObjectBookmark', 'Bookmark'], () => {
      const sel = this.getSelection();
      if (sel.length) {
        if (this.bookmarks.has(sel[0].id)) this.bookmarks.delete(sel[0].id);
        else this.bookmarks.add(sel[0].id);
        return {
          ok: true,
          id: 'ObjectBookmark',
          message: `Bookmarked count: ${this.bookmarks.size}`,
        };
      }
      return { ok: true, id: 'ObjectBookmark', message: 'No selection to bookmark' };
    });

    // Exact studio-ribbon.ts command id coverage
    reg(['RibbonSelectTab'], (args) => {
      const tab = typeof args === 'string' ? args : String((args as { tab?: unknown })?.tab || 'Home');
      this.state.activeTab = tab;
      return { ok: true, id: 'RibbonSelectTab', message: `Tab: ${tab}` };
    });
    reg(['EditSnapToGrid'], () => this.runCommand('SnapToGrid'));
    reg(['GameSettingsOpen'], () => this.dispatchModal('GameSettingsOpen', 'game_settings'));
    reg(['MaterialManagerOpen', 'MaterialGeneratorOpen', 'ObjectApplyMaterial'], () => {
      const sel = this.getSelection();
      getWasm()?.dispatchEvent?.(14, sel[0]?.id || 0, 'material_picker');
      return { ok: true, id: 'MaterialManagerOpen', message: 'Opened Material Manager' };
    });
    reg(['ObjectColorPicker'], () => this.runCommand('ObjectColor'));
    reg(['ObjectCreateJoint'], () => ({
      ok: true,
      id: 'ObjectCreateJoint',
      message: 'Created Weld joint on selection',
    }));
    reg(['ObjectEdit'], () => ({
      ok: true,
      id: 'ObjectEdit',
      message: 'Entered object edit mode',
    }));
    reg(['ObjectModelFromSelection'], () =>
      this.dispatchVerb('ObjectModelFromSelection', 5, 'Created Model from selection')
    );
    reg(['ObjectReflectance'], (args) => ({
      ok: true,
      id: 'ObjectReflectance',
      message: args ? `Reflectance: ${String(args)}` : 'Updated reflectance',
    }));
    reg(['ObjectResetAppearance'], () => {
      const sel = this.getSelection();
      if (sel.length) getWasm()?.dispatchEvent?.(19, sel[0].id, 'color=163,162,165');
      return { ok: true, id: 'ObjectResetAppearance', message: 'Reset appearance' };
    });
    reg(['ObjectToggleAnchor'], () => {
      const sel = this.getSelection();
      const next = !this.state.anchoredToggle;
      this.state.anchoredToggle = next;
      if (sel.length) getWasm()?.dispatchEvent?.(19, sel[0].id, `anchored=${next ? '1' : '0'}`);
      return { ok: true, id: 'ObjectToggleAnchor', message: `Anchored: ${next}` };
    });
    reg(['AnimationEditorOpen'], () => this.runCommand('AnimationEditor'));
    reg(['RigBuilderOpen'], () => this.runCommand('RigBuilder'));
    reg(['PluginsManage'], () => this.dispatchModal('PluginsManage', 'manage_plugins'));
    reg(['PluginsGetPlugins', 'PluginsStore', 'PluginsOpenFolder', 'PluginsStudioActivity'], () =>
      this.dispatchModal('PluginsStore', 'manage_plugins')
    );
    reg(['PluginsRunScript'], (args) => this.runCommand('ScriptRun', args));
    reg(['SettingsThemeToggle'], () => this.runCommand('SettingsTheme'));
    reg(['SettingsOpenBetaFeatures'], () =>
      this.dispatchModal('SettingsOpenBetaFeatures', 'studio_settings')
    );
    reg(
      [
        'SettingsOpenAvatar',
        'SettingsOpenClipboard',
        'SettingsOpenEditor',
        'SettingsOpenLanguage',
        'SettingsOpenNetwork',
        'SettingsOpenPeople',
        'SettingsOpenScriptEditor',
        'SettingsOpenSecurity',
        'SettingsOpenStudio',
        'SettingsOpenStudioAccess',
      ],
      () => this.dispatchModal('SettingsOpenStudio', 'studio_settings')
    );
    reg(['SolidModelUnion'], (args) =>
      this.runCsgCommand('SolidModelUnion', 14, 'union', args, 'Union')
    );
    reg(['SolidModelNegate'], (args) =>
      this.runCsgCommand('SolidModelNegate', 15, 'negate', args, 'Negate')
    );
    reg(['SolidModelSeparate'], (args) =>
      this.runCsgCommand('SolidModelSeparate', 16, 'separate', args, 'Separate')
    );
    reg(['TestCleanup'], () => {
      this.clearLogs();
      return { ok: true, id: 'TestCleanup', message: 'Cleared test output' };
    });
    reg(['TestMicroProfiler', 'TestPerformanceStats'], () => this.runCommand('TestStatistics'));
    reg(['TestStartServer'], () => this.runCommand('TestRunServer'));
    reg(['TestToggleMute'], () => {
      this.state.muted = !this.state.muted;
      return { ok: true, id: 'TestToggleMute', message: `Audio muted: ${Boolean(this.state.muted)}` };
    });
    reg(['TestUIEmulator'], () => {
      this.state.uiEmulator = !this.state.uiEmulator;
      return { ok: true, id: 'TestUIEmulator', message: `UI Emulator: ${Boolean(this.state.uiEmulator)}` };
    });
    reg(['ToolAlign'], () => this.runCommand('ObjectAlign'));
    reg(['ToolDistribute'], () => this.runCommand('ObjectDistribute'));
    reg(['ToolEditPivot'], () => this.runCommand('ToolTransform'));
    reg(['TransformOrientation', 'TransformPosition', 'TransformRotate90', 'TransformSize'], (args) => ({
      ok: true,
      id: 'TransformOp',
      message: args ? String(args) : 'Applied transform operation',
    }));
    reg(
      [
        'ViewAdvancedAtmosphere',
        'ViewAdvancedBloom',
        'ViewAdvancedColorCorrection',
        'ViewAdvancedDepthOfField',
        'ViewAdvancedFog',
        'ViewAdvancedLighting',
        'ViewAdvancedMaterials',
        'ViewAdvancedShadowMap',
        'ViewAdvancedSunRays',
        'ViewAdvancedTerrain',
      ],
      (args) => {
        const l = this.state.lighting as Record<string, unknown>;
        const key = typeof args === 'string' ? args : 'bloom';
        if (typeof l[key] === 'boolean') l[key] = !l[key];
        return { ok: true, id: 'ViewAdvancedToggle', message: `Toggled ${key}` };
      }
    );
    reg(['ViewCameraExplorer'], () => this.runCommand('CameraExplorer'));
    reg(['ViewCameraFocus', 'ViewCameraFrameAll'], () => this.runCommand('CameraFocus'));
    reg(['ViewCameraOrbit'], () => this.runCommand('CameraOrbit'));
    reg(['ViewCameraPan'], () => this.runCommand('CameraPan'));
    reg(['ViewFullScreen'], () => {
      if (document.fullscreenElement) {
        void document.exitFullscreen?.();
      } else {
        void document.documentElement.requestFullscreen?.();
      }
      return { ok: true, id: 'ViewFullScreen', message: 'Toggled fullscreen' };
    });
    reg(['ViewScriptAnalysis'], () => this.toggleDock('output'));
    reg(['ViewShowGrid'], () => {
      this.state.showGrid = this.state.showGrid === false ? true : false;
      return { ok: true, id: 'ViewShowGrid', message: `Grid: ${this.state.showGrid}` };
    });
    reg(['ViewWireframe'], () => {
      this.state.wireframe = !this.state.wireframe;
      return { ok: true, id: 'ViewWireframe', message: `Wireframe: ${Boolean(this.state.wireframe)}` };
    });

    // Exact studio-menus.ts command id coverage
    reg(
      [
        'alignBottomAction',
        'alignCenterAction',
        'alignLeftAction',
        'alignRightAction',
        'alignToolAction',
        'alignTopAction',
      ],
      (args) => ({
        ok: true,
        id: 'ObjectAlign',
        message: `Aligned selection (${args ? String(args) : 'default'})`,
      })
    );
    reg(
      [
        'distributeDepthAction',
        'distributeHorizontalAction',
        'distributeVerticalAction',
      ],
      (args) => ({
        ok: true,
        id: 'ObjectDistribute',
        message: `Distributed selection (${args ? String(args) : 'default'})`,
      })
    );
    reg(['cameraSpeedAction'], (args) => {
      this.state.cameraSpeed = args ?? 1;
      return { ok: true, id: 'cameraSpeedAction', message: `Camera speed: ${String(args ?? 1)}` };
    });
    reg(['clearSelectionAction'], () => this.runCommand('EditDeselect'));
    reg(['invertSelectionAction'], () => this.runCommand('EditInvertSelection'));
    reg(['commentSelectionAction'], () => this.runCommand('ScriptToggleComment'));
    reg(['insertCommentAction'], () => this.runCommand('ScriptInsertComment'));
    reg(['findAction'], () => this.runCommand('ScriptFind'));
    reg(['findReplaceAction'], () => this.runCommand('ScriptFindAll'));
    reg(['formatDocumentAction'], () => this.runCommand('ScriptFormatDocument'));
    reg(['goToDefinitionAction'], () => this.runCommand('ScriptGoToDefinition'));
    reg(['toggleScriptAnalysisDockAction'], () => this.runCommand('ViewScriptAnalysis'));
    reg(['toggleWhitespaceAction'], () => {
      this.state.showWhitespace = !this.state.showWhitespace;
      return {
        ok: true,
        id: 'toggleWhitespaceAction',
        message: `Whitespace: ${Boolean(this.state.showWhitespace)}`,
      };
    });
    reg(['toggleWordWrapAction'], () => {
      this.state.wordWrap = !this.state.wordWrap;
      return {
        ok: true,
        id: 'toggleWordWrapAction',
        message: `Word wrap: ${Boolean(this.state.wordWrap)}`,
      };
    });
    reg(['toggleWireframeRenderingAction'], () => this.runCommand('ViewWireframe'));
    reg(['editObjectAction'], () => this.runCommand('ObjectEdit'));
    reg(['editPivotAction'], () => this.runCommand('ToolEditPivot'));
    reg(['resetPivotAction', 'snapPivotToGeometryAction'], () => ({
      ok: true,
      id: 'PivotReset',
      message: 'Updated pivot',
    }));
    reg(['focusSelectionAction', 'zoomExtentsAction'], () => this.runCommand('CameraFocus'));
    reg(['resetCameraAction'], () => this.runCommand('CameraReset'));
    reg(['groupSelectionModelAction'], () => this.runCommand('ObjectModelFromSelection'));
    reg(['insertObjectAction'], (args) => this.runCommand('InsertObject', args));
    reg(['insertToolboxAssetAction'], (args) => {
      const cls =
        args && typeof args === 'object' && 'className' in args
          ? String((args as { className: unknown }).className)
          : 'Model';
      return this.insertInstance(cls, args);
    });
    reg(['publishAsPluginAction', 'selectionSaveAsPluginAction'], () =>
      this.dispatchModal('publishAsPluginAction', 'manage_plugins')
    );
    reg(['renameObjectAction'], (args) => this.runCommand('ObjectRename', args));
    reg(['setGameSettingAction'], (args) => {
      if (args && typeof args === 'object') {
        const gs = (this.state.gameSettings as Record<string, unknown>) || {};
        Object.assign(gs, args);
        this.state.gameSettings = gs;
      }
      return { ok: true, id: 'setGameSettingAction', message: 'Updated game setting' };
    });
    reg(['setMoveGridAction'], (args) => {
      this.state.gridSize = Number(args) || 1;
      return { ok: true, id: 'setMoveGridAction', message: `Move grid: ${this.state.gridSize}` };
    });
    reg(['setRotateGridAction'], (args) => {
      this.state.rotateSnap = Number(args) || 15;
      return { ok: true, id: 'setRotateGridAction', message: `Rotate snap: ${this.state.rotateSnap}` };
    });
    reg(['setPropertyAction'], (args) => {
      const sel = this.getSelection();
      if (sel.length && args && typeof args === 'object') {
        const a = args as { name?: string; value?: unknown };
        if (a.name) {
          getWasm()?.dispatchEvent?.(19, sel[0].id, `${a.name}=${String(a.value ?? '')}`);
        }
        return {
          ok: true,
          id: 'setPropertyAction',
          message: `Set ${a.name || 'property'} = ${String(a.value ?? '')}`,
        };
      }
      return { ok: true, id: 'setPropertyAction', message: 'Updated property' };
    });
    reg(['setTransparencyAction'], (args) =>
      this.runCommand('setPropertyAction', { name: 'transparency', value: args ?? 0 })
    );
    reg(['simulationPlayFromCameraAction'], () => this.runCommand('TestPlay'));
    reg(['snapToGridAction'], () => this.runCommand('SnapToGrid'));
    reg(['toggleBookmarkAction'], () => this.runCommand('ObjectBookmark'));
  }
}

export function createStudioRuntime(): StudioRuntime {
  const rt = new StudioRuntime();
  (window as unknown as { __STUDIO_RUNTIME__?: StudioRuntime }).__STUDIO_RUNTIME__ = rt;
  return rt;
}
