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
  rotation?: StudioVec3;
  pivotOffset?: StudioVec3;
  color?: StudioColor3;
  anchored?: boolean;
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  locked?: boolean;
  massless?: boolean;
  castShadow?: boolean;
  archivable?: boolean;
  reflectance?: number;
  shape?: string;
  collisionGroup?: string;
  topSurface?: string;
  bottomSurface?: string;
  frontSurface?: string;
  backSurface?: string;
  leftSurface?: string;
  rightSurface?: string;
  mass?: number;
  tags?: string;
  material?: string;
  materialVariant?: string;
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
  rx?: number;
  ry?: number;
  rz?: number;
  r: number;
  g: number;
  b: number;
  anchored?: boolean;
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  locked?: boolean;
  massless?: boolean;
  castShadow?: boolean;
  archivable?: boolean;
  reflectance?: number;
  shape?: string;
  collisionGroup?: string;
  topSurface?: string;
  bottomSurface?: string;
  frontSurface?: string;
  backSurface?: string;
  leftSurface?: string;
  rightSurface?: string;
  mass?: number;
  tags?: string;
  material?: string;
  materialVariant?: string;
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

interface WasmSettingLike {
  key: string;
  value: string | boolean | number;
  type?: string;
}

interface WasmStateLike {
  screen?: number;
  theme?: 'light' | 'dark';
  placeTitle?: string;
  dirty?: boolean;
  canUndo?: boolean;
  canRedo?: boolean;
  undoCount?: number;
  redoCount?: number;
  fileMenuOpen?: boolean;
  accountMenuOpen?: boolean;
  search?: string;
  activeModal?: string;
  activeTab?: number;
  selectedId?: number;
  selectedIds?: number[];
  running?: boolean;
  runState?: number;
  collision?: boolean;
  joints?: boolean;
  gizmoTool?: number;
  docks?: {
    explorer?: boolean;
    properties?: boolean;
    output?: boolean;
    commandBar?: boolean;
    toolbox?: boolean;
  };
  studioSettings?: WasmSettingLike[];
  gameSettings?: Record<string, unknown>;
  customShortcuts?: Record<string, string>;
  betaFeatures?: unknown[];
  plugins?: unknown[];
  stats?: {
    frameCount?: number;
    collision?: boolean;
    joints?: boolean;
    runState?: number;
    partCount?: number;
    instanceCount?: number;
    verbDispatches?: number;
    lastVerbId?: number;
  };
  explorer?: WasmExplorerNodeLike[];
  parts?: WasmPartLike[];
  output?: string[];
  camera?: { x: number; y: number; z: number; yaw: number; pitch: number; fovY: number };
}

interface WasmBridgeLike {
  dispatchEvent?: (kind: number, id?: number, arg?: string) => void;
  getState?: () => WasmStateLike | null;
  closeDocumentTab?: (tabId: string) => void;
  getLiveRoomInfo?: () => {
    roomId?: string | null;
    placeId?: string;
    owned?: boolean;
    teamTestRoomId?: string | null;
  } | null;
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
  if (typeof window === 'undefined') return null;
  return (window as unknown as { __STUDIO_WM__?: StudioWindowManagerLike }).__STUDIO_WM__ ?? null;
}

function getWasm(): WasmBridgeLike | null {
  if (typeof window === 'undefined') return null;
  return (window as unknown as { __STUDIO_WASM__?: WasmBridgeLike }).__STUDIO_WASM__ ?? null;
}

function getLuauVm(): LuauVmLike | null {
  if (typeof window === 'undefined') return null;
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
  private localClipboard: StudioSceneInstance[] = [];
  private readonly bookmarks = new Set<number>();
  private readonly lockedIds = new Set<number>();
  private propertyClipboard: { property: string; value: unknown } | null = null;
  private lastWasmActiveTab: number | null = null;
  private runDepth = 0;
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
  private recoveredById = new Map<
    number,
    {
      id: number;
      parentId: number | null;
      name: string;
      className: string;
      path: string;
      container?: string;
    }
  >();

  constructor() {
    const initialTheme =
      typeof document !== 'undefined' && document.documentElement?.dataset?.studioTheme === 'dark'
        ? 'dark'
        : 'light';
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
      showPivotIndicator: false,
      constraintDrawOnTop: false,
      audioMuted: false,
      muted: false,
      showViewSelector: true,
      viewSelector: true,
      constraintGizmoScale: 1,
      deviceEmulator: false,
      uiEmulator: false,
      playerEmulator: false,
      showGlobalWind: false,
      activeTab: 'Home',
      activeScriptPath: '',
      docks: {
        explorer: true,
        properties: true,
        output: true,
        scriptEditor: false,
        scriptAnalysis: false,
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
        lighting: true,
        materials: true,
        terrain: true,
        shadowmap: true,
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
      if (Array.isArray(st.selectedIds)) {
        this.state.selectedIds = st.selectedIds.slice();
      }
      const runState = typeof st.stats?.runState === 'number' ? st.stats.runState : st.runState;
      if (typeof runState === 'number') {
        this.state.playState =
          runState === 2 ? 'paused' : runState === 1 ? 'playing' : 'stopped';
      } else if (typeof st.running === 'boolean') {
        this.state.playState = st.running ? 'playing' : 'stopped';
      }
      const collision = typeof st.stats?.collision === 'boolean' ? st.stats.collision : st.collision;
      if (typeof collision === 'boolean') {
        this.state.collisionCheck = collision;
      }
      const joints = typeof st.stats?.joints === 'boolean' ? st.stats.joints : st.joints;
      if (typeof joints === 'boolean') {
        this.state.joinSurfaces = joints;
      }
      if (typeof st.screen === 'number') {
        this.state.screen = st.screen;
      }
      if (typeof st.accountMenuOpen === 'boolean') {
        this.state.accountMenuOpen = st.accountMenuOpen;
      }
      if (typeof st.search === 'string') {
        this.state.search = st.search;
      }
      if (st.stats && typeof st.stats === 'object') {
        this.state.wasmStats = { ...st.stats };
      }
      if (st.customShortcuts && typeof st.customShortcuts === 'object') {
        this.state.customShortcuts = { ...st.customShortcuts };
      }
      if (Array.isArray(st.betaFeatures)) {
        this.state.betaFeatures = st.betaFeatures.slice();
      }
      if (Array.isArray(st.plugins)) {
        this.state.plugins = st.plugins.slice();
      }
      if (typeof st.gizmoTool === 'number') {
        const map = ['select', 'move', 'scale', 'rotate', 'transform'];
        this.state.gizmoTool = map[st.gizmoTool] || 'select';
      }
      if (st.placeTitle) {
        this.state.placeTitle = st.placeTitle;
      }
      if (typeof st.dirty === 'boolean') {
        this.state.dirty = st.dirty;
      }
      if (typeof st.canUndo === 'boolean') {
        this.state.canUndo = st.canUndo;
      }
      if (typeof st.canRedo === 'boolean') {
        this.state.canRedo = st.canRedo;
      }
      if (typeof st.undoCount === 'number') {
        this.state.undoCount = st.undoCount;
      }
      if (typeof st.redoCount === 'number') {
        this.state.redoCount = st.redoCount;
      }
      if (typeof st.fileMenuOpen === 'boolean') {
        this.state.fileMenuOpen = st.fileMenuOpen;
      }
      if (typeof st.activeModal === 'string') {
        this.state.activeModal = st.activeModal;
      }
      if (typeof st.activeTab === 'number' && st.activeTab !== this.lastWasmActiveTab) {
        const tabNames = ['Home', 'Model', 'Avatar', 'Test', 'View', 'Plugins'];
        if (st.activeTab >= 0 && st.activeTab < tabNames.length) {
          this.state.activeTab = tabNames[st.activeTab];
        }
        this.lastWasmActiveTab = st.activeTab;
      }
      if (Array.isArray(st.studioSettings)) {
        const toBool = (v: unknown): boolean => v === true || v === 'true' || v === 1 || v === '1';
        for (const s of st.studioSettings) {
          if (!s || typeof s.key !== 'string') continue;
          if (s.key === 'snapToGrid') this.state.snapToGrid = toBool(s.value);
          else if (s.key === 'showGrid') this.state.showGrid = toBool(s.value);
          else if (s.key === 'moveIncrement') {
            const n = Number(s.value);
            if (Number.isFinite(n) && n > 0) this.state.gridSize = n;
          } else if (s.key === 'rotateIncrement') {
            const n = Number(s.value);
            if (Number.isFinite(n) && n > 0) this.state.rotateSnap = n;
          } else if (s.key === 'cameraSpeed') {
            const n = Number(s.value);
            if (Number.isFinite(n) && n > 0) this.state.cameraSpeed = n;
          } else if (s.key === 'showOutputTimestamps') {
            const on = toBool(s.value);
            this.state.showOutputTimestamps = on;
            this.state.outputShowTimestamp = on;
          } else if (s.key === 'showWelds') {
            this.state.showWelds = toBool(s.value);
          } else if (s.key === 'showConstraintDetails') {
            this.state.showConstraintDetails = toBool(s.value);
          } else if (s.key === 'wireframeRendering') {
            const on = toBool(s.value);
            this.state.wireframe = on;
            this.state.wireframeRendering = on;
            this.vizModes.setMode('Wireframe', on);
          } else if (s.key === 'uiVisibility') {
            const on = toBool(s.value);
            this.state.uiVisibility = on;
            this.vizModes.setMode('GUI', on);
          } else if (s.key === 'gridMaterial') {
            this.state.gridMaterial = toBool(s.value);
          } else if (s.key === 'showBoundingBoxes') {
            const on = toBool(s.value);
            this.state.showBoundingBox = on;
            this.state.showBoundingBoxes = on;
            this.state.boundingBoxes = on;
          } else if (s.key === 'snapRotate') {
            this.state.snapRotate = toBool(s.value);
          } else if (s.key === 'collisionCheck') {
            this.state.collisionCheck = toBool(s.value);
          } else if (s.key === 'joinSurfaces') {
            this.state.joinSurfaces = toBool(s.value);
          } else if (s.key === 'autoSave') {
            this.state.autoSave = toBool(s.value);
          } else if (s.key === 'autoSaveInterval') {
            const n = Number(s.value);
            if (Number.isFinite(n) && n > 0) this.state.autoSaveInterval = n;
          } else if (s.key === 'showPivotIndicator') {
            this.state.showPivotIndicator = toBool(s.value);
          } else if (s.key === 'constraintDrawOnTop') {
            this.state.constraintDrawOnTop = toBool(s.value);
          } else if (s.key === 'audioMuted') {
            this.state.muted = toBool(s.value);
          } else if (s.key === 'showViewSelector') {
            this.state.viewSelector = toBool(s.value);
          } else if (s.key === 'constraintGizmoScale') {
            const n = Number(s.value);
            if (Number.isFinite(n) && n > 0) this.state.constraintGizmoScale = n;
          } else if (s.key === 'deviceEmulator') {
            this.state.uiEmulator = toBool(s.value);
          } else if (s.key === 'playerEmulator') {
            this.state.playerEmulator = toBool(s.value);
          } else if (s.key === 'showGlobalWind') {
            this.state.showGlobalWind = toBool(s.value);
          }
        }
      }
      if (st.gameSettings && typeof st.gameSettings === 'object') {
        this.state.gameSettings = { ...st.gameSettings };
      }
      if (st.docks) {
        const docks = this.state.docks as Record<string, boolean>;
        if (typeof st.docks.explorer === 'boolean') docks.explorer = st.docks.explorer;
        if (typeof st.docks.properties === 'boolean') docks.properties = st.docks.properties;
        if (typeof st.docks.output === 'boolean') docks.output = st.docks.output;
        if (typeof st.docks.commandBar === 'boolean') docks.commandBar = st.docks.commandBar;
      }
      if (st.camera && Number.isFinite(st.camera.fovY) && st.camera.fovY > 0) {
        this.state.fieldOfView = Math.max(10, Math.min(120, st.camera.fovY));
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

  public dispose(): void {
    this.listeners.clear();
    this.logs.length = 0;
    this.commandHistory.length = 0;
    this.clipboard.length = 0;
    this.localClipboard.length = 0;
    this.localInstances.length = 0;
    this.recoveredNodes.length = 0;
    this.recoveredById.clear();
    if (
      typeof window !== 'undefined' &&
      (window as unknown as { __STUDIO_RUNTIME__?: StudioRuntime }).__STUDIO_RUNTIME__ === this
    ) {
      delete (window as unknown as { __STUDIO_RUNTIME__?: StudioRuntime }).__STUDIO_RUNTIME__;
    }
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
    const set = new Set<string>();
    if (vm?.getServices) {
      try {
        for (const s of vm.getServices()) {
          if (typeof s === 'string' && s) set.add(s);
        }
      } catch {
        // fall through to domOps / WASM scan
      }
    }
    for (const op of vm?.domOps || []) {
      if (op.op === 'getService' && op.name) set.add(op.name);
    }
    const st = getWasm()?.getState?.();
    if (Array.isArray(st?.explorer)) {
      for (const n of st.explorer) {
        if (n.parentId === 0 && n.name) set.add(n.name);
      }
    }
    return Array.from(set).sort();
  }

  public getOutput(): string[] {
    const vm = getLuauVm();
    if (vm?.getOutput) {
      try {
        return vm.getOutput();
      } catch {
        // fall through to WASM / runtime logs
      }
    }
    const out: string[] = [];
    const wasmOut = getWasm()?.getState?.()?.output;
    if (Array.isArray(wasmOut) && wasmOut.length > 0) {
      out.push(...wasmOut);
    }
    const rccCon = this.state.rccConsole as { entries?: Array<{ level?: string; text?: string; message?: string }> } | undefined;
    if (Array.isArray(rccCon?.entries) && rccCon.entries.length > 0) {
      for (const e of rccCon.entries) {
        if (!e || typeof e !== 'object') continue;
        const text = typeof e.text === 'string' ? e.text : typeof e.message === 'string' ? e.message : '';
        if (text) out.push(`[${e.level || 'print'}] ${text}`);
      }
    }
    for (const l of this.logs) {
      out.push(`[${l.level}] ${l.message}`);
    }
    return out;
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
    const isTopLevel = this.runDepth === 0;
    if (isTopLevel) {
      this.commandHistory.push(cleanId);
      if (this.commandHistory.length > 100) {
        this.commandHistory.shift();
      }
    }
    const handler = this.commands.get(cleanId);
    if (!handler) {
      const msg = `Unregistered command: ${cleanId}`;
      this.log('warning', msg, 'CommandRegistry');
      this.state.lastCommand = cleanId;
      this.state.lastCommandResult = msg;
      if (isTopLevel) this.emit();
      return { ok: false, id: cleanId, message: msg };
    }
    this.runDepth++;
    try {
      const res = handler(args, this);
      const out: StudioCommandResult = res ?? { ok: true, id: cleanId };
      this.state.lastCommand = cleanId;
      this.state.lastCommandResult = out.message || (out.ok ? 'ok' : 'failed');
      if (isTopLevel && out.message) {
        this.log(out.ok ? 'info' : 'error', `${cleanId}: ${out.message}`, 'Command');
      }
      return out;
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      this.log('error', `${cleanId}: ${msg}`, 'Command');
      this.state.lastCommand = cleanId;
      this.state.lastCommandResult = msg;
      return { ok: false, id: cleanId, message: msg };
    } finally {
      this.runDepth--;
      if (isTopLevel) this.emit();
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
    this.recoveredById.clear();
    for (const n of this.recoveredNodes) {
      this.recoveredById.set(n.id, n);
    }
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
          rotation: { x: p.rx ?? 0, y: p.ry ?? 0, z: p.rz ?? 0 },
          color: { r: p.r ?? 163, g: p.g ?? 162, b: p.b ?? 165 },
          anchored: Boolean(p.anchored),
          canCollide: p.canCollide !== false,
          canTouch: p.canTouch !== false,
          canQuery: p.canQuery !== false,
          locked: Boolean(p.locked),
          massless: Boolean(p.massless),
          castShadow: p.castShadow !== false,
          archivable: p.archivable !== false,
          reflectance: p.reflectance ?? 0,
          shape: p.shape,
          collisionGroup: p.collisionGroup || 'Default',
          topSurface: p.topSurface || 'Smooth',
          bottomSurface: p.bottomSurface || 'Smooth',
          frontSurface: p.frontSurface || 'Smooth',
          backSurface: p.backSurface || 'Smooth',
          leftSurface: p.leftSurface || 'Smooth',
          rightSurface: p.rightSurface || 'Smooth',
          mass: typeof p.mass === 'number' && Number.isFinite(p.mass) ? p.mass : undefined,
          tags: typeof p.tags === 'string' ? p.tags : '',
          material: p.material || 'Plastic',
          materialVariant: p.materialVariant || '',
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
    if (this.state.playState !== 'stopped' && this.state.rccDataModel && typeof this.state.rccDataModel === 'object') {
      const dm = this.state.rccDataModel as { parts?: unknown[]; instances?: unknown[] };
      const rccList = Array.isArray(dm.parts) ? dm.parts : Array.isArray(dm.instances) ? dm.instances : [];
      for (const raw of rccList) {
        if (!raw || typeof raw !== 'object') continue;
        const p = raw as Record<string, unknown>;
        const id = Number(p.id);
        if (!Number.isFinite(id) || id <= 0 || seen.has(id)) continue;
        seen.add(id);
        instances.push({
          id,
          name: typeof p.name === 'string' ? p.name : `Part_${id}`,
          className: typeof p.className === 'string' ? p.className : 'Part',
          cf: { x: Number(p.x) || 0, y: Number(p.y) || 0, z: Number(p.z) || 0 },
          size: { x: Number(p.sx) || 4, y: Number(p.sy) || 1, z: Number(p.sz) || 2 },
          rotation: { x: Number(p.rx) || 0, y: Number(p.ry) || 0, z: Number(p.rz) || 0 },
          color: {
            r: Number.isFinite(Number(p.r)) ? Number(p.r) : 163,
            g: Number.isFinite(Number(p.g)) ? Number(p.g) : 162,
            b: Number.isFinite(Number(p.b)) ? Number(p.b) : 165,
          },
          anchored: Boolean(p.anchored),
          canCollide: p.canCollide !== false,
          material: typeof p.material === 'string' ? p.material : 'Plastic',
          transparency: Number(p.transparency) || 0,
        });
      }
    }
    return { instances };
  }

  private linkTreeRoots(nodes: StudioTreeNode[], byId: Map<number, StudioTreeNode>): StudioTreeNode[] {
    const roots: StudioTreeNode[] = [];
    const createsCycle = (nodeId: number, parentId: number): boolean => {
      let cur = parentId;
      let depth = 0;
      while (cur > 0 && depth <= nodes.length) {
        if (cur === nodeId) return true;
        const p = byId.get(cur);
        if (!p || !p.parentId) return false;
        cur = p.parentId;
        depth++;
      }
      return depth > nodes.length;
    };
    for (const node of nodes) {
      const parent = node.parentId ? byId.get(node.parentId) : undefined;
      if (parent && parent !== node && !createsCycle(node.id, parent.id)) {
        parent.children = parent.children || [];
        parent.children.push(node);
      } else {
        roots.push(node);
      }
    }
    return roots;
  }

  public getTree(): StudioTreeNode[] {
    if (this.recoveredNodes.length > 0) {
      const byId = new Map<number, StudioTreeNode>();
      const flat: StudioTreeNode[] = [];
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
        flat.push(node);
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
      return this.linkTreeRoots(flat, byId);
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
      const seenVmServices = new Set<string>();
      for (const op of vm.domOps) {
        if (op.op === 'getService' && op.name) {
          if (seenVmServices.has(op.name)) continue;
          seenVmServices.add(op.name);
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

    return this.linkTreeRoots(flat, byId);
  }

  public getSelection(): StudioSelectionItem[] {
    const wasm = getWasm();
    const st = wasm?.getState?.();
    const ids: number[] = [];
    const sourceIds =
      Array.isArray(st?.selectedIds) && st.selectedIds.length > 0
        ? st.selectedIds
        : Array.isArray(this.state.selectedIds) && (this.state.selectedIds as unknown[]).length > 0
          ? (this.state.selectedIds as unknown[])
          : null;
    if (sourceIds) {
      for (const id of sourceIds) {
        if (typeof id === 'number' && id > 0 && !ids.includes(id)) {
          ids.push(id);
        }
      }
    } else {
      const selId = Number(this.state.selectedId || st?.selectedId || 0);
      if (selId > 0) ids.push(selId);
    }
    if (ids.length === 0) return [];

    const out: StudioSelectionItem[] = [];
    const useMaps = ids.length > 4;
    const expById = useMaps && st?.explorer ? new Map(st.explorer.map((n) => [n.id, n])) : null;
    const partById = useMaps && st?.parts ? new Map(st.parts.map((p) => [p.id, p])) : null;
    const locById =
      useMaps && this.localInstances.length > 0
        ? new Map(this.localInstances.map((l) => [l.id, l]))
        : null;

    for (const selId of ids) {
      const expHit = expById ? expById.get(selId) : st?.explorer?.find((n) => n.id === selId);
      if (expHit) {
        out.push({ id: expHit.id, name: expHit.name, className: expHit.className });
        continue;
      }
      const partHit = partById ? partById.get(selId) : st?.parts?.find((p) => p.id === selId);
      if (partHit) {
        out.push({ id: partHit.id, name: partHit.name, className: partHit.className });
        continue;
      }
      const loc = locById ? locById.get(selId) : this.localInstances.find((l) => l.id === selId);
      if (loc) {
        out.push({ id: loc.id, name: loc.name, className: loc.className });
        continue;
      }
      const rec = this.recoveredById.get(selId);
      if (rec) {
        out.push({ id: rec.id, name: rec.name, className: rec.className });
        continue;
      }
      out.push({ id: selId, name: `Instance_${selId}`, className: 'Instance' });
    }
    return out;
  }

  public onSelect(idOrPath: number | string | number[], selectedIds?: number[]): void {
    const wasm = getWasm();
    if (Array.isArray(selectedIds)) {
      const ids = selectedIds.filter((id) => typeof id === 'number' && id > 0);
      if (ids.length > 0) {
        const primary =
          typeof idOrPath === 'number' && idOrPath > 0 && ids.includes(idOrPath)
            ? idOrPath
            : ids[0];
        this.state.selectedId = primary;
        this.state.selectedIds = ids.slice();
        wasm?.dispatchEvent?.(10, primary, ids.length > 1 ? ids.join(',') : undefined);
      } else {
        this.state.selectedId = 0;
        this.state.selectedIds = [];
        wasm?.dispatchEvent?.(10, 0);
      }
      this.emit();
      return;
    }
    if (Array.isArray(idOrPath)) {
      const ids = idOrPath.filter((id) => typeof id === 'number' && id > 0);
      if (ids.length > 0) {
        this.state.selectedId = ids[0];
        this.state.selectedIds = ids.slice();
        wasm?.dispatchEvent?.(10, ids[0], ids.length > 1 ? ids.join(',') : undefined);
      } else {
        this.state.selectedId = 0;
        this.state.selectedIds = [];
        wasm?.dispatchEvent?.(10, 0);
      }
    } else if (typeof idOrPath === 'number') {
      const safeId = idOrPath > 0 ? idOrPath : 0;
      this.state.selectedId = safeId;
      this.state.selectedIds = safeId > 0 ? [safeId] : [];
      wasm?.dispatchEvent?.(10, safeId);
    } else {
      this.state.selectedPath = idOrPath;
      const st = wasm?.getState?.();
      const name = idOrPath.split('/').pop() || idOrPath;
      const hit =
        st?.explorer?.find((n) => n.name === name) ||
        st?.parts?.find((p) => p.name === name) ||
        this.localInstances.find((l) => l.name === name) ||
        this.recoveredNodes.find((n) => n.path === idOrPath || n.name === name);
      if (hit) {
        this.state.selectedId = hit.id;
        this.state.selectedIds = [hit.id];
        wasm?.dispatchEvent?.(10, hit.id);
      }
    }
    this.emit();
  }

  public onTransform(id: number, cf: unknown): void {
    const wasm = getWasm();
    const c = cf as {
      x?: number;
      y?: number;
      z?: number;
      sx?: number;
      sy?: number;
      sz?: number;
      rx?: number;
      ry?: number;
      rz?: number;
      size?: Partial<StudioVec3>;
      rotation?: Partial<StudioVec3>;
      pivotOffset?: Partial<StudioVec3>;
    };
    if (!c || typeof c !== 'object') {
      this.emit();
      return;
    }
    const hasPos = Number.isFinite(c.x) && Number.isFinite(c.y) && Number.isFinite(c.z);
    const sx = typeof c.sx === 'number' ? c.sx : c.size?.x;
    const sy = typeof c.sy === 'number' ? c.sy : c.size?.y;
    const sz = typeof c.sz === 'number' ? c.sz : c.size?.z;
    const hasSize = Number.isFinite(sx) && Number.isFinite(sy) && Number.isFinite(sz);
    const rx = typeof c.rx === 'number' ? c.rx : c.rotation?.x;
    const ry = typeof c.ry === 'number' ? c.ry : c.rotation?.y;
    const rz = typeof c.rz === 'number' ? c.rz : c.rotation?.z;
    const hasRot = Number.isFinite(rx) && Number.isFinite(ry) && Number.isFinite(rz);
    const px = c.pivotOffset?.x;
    const py = c.pivotOffset?.y;
    const pz = c.pivotOffset?.z;
    const hasPivot = Number.isFinite(px) && Number.isFinite(py) && Number.isFinite(pz);

    const propUpdates = Number(hasPos) + Number(hasSize) + Number(hasRot);
    if (propUpdates > 1) wasm?.dispatchEvent?.(28, 1);

    const loc = this.localInstances.find((l) => l.id === id);
    if (hasPos) {
      const posStr = `${c.x!.toFixed(2)},${c.y!.toFixed(2)},${c.z!.toFixed(2)}`;
      wasm?.dispatchEvent?.(19, id, `pos=${posStr}`);
      if (loc) loc.cf = { x: c.x!, y: c.y!, z: c.z! };
    }
    if (hasSize) {
      const szStr = `${sx!.toFixed(2)},${sy!.toFixed(2)},${sz!.toFixed(2)}`;
      wasm?.dispatchEvent?.(19, id, `size=${szStr}`);
      if (loc) loc.size = { x: sx!, y: sy!, z: sz! };
    }
    if (hasRot) {
      const rotStr = `${rx!.toFixed(2)},${ry!.toFixed(2)},${rz!.toFixed(2)}`;
      wasm?.dispatchEvent?.(19, id, `rot=${rotStr}`);
      if (loc) loc.rotation = { x: rx!, y: ry!, z: rz! };
    }
    if (hasPivot && loc) {
      loc.pivotOffset = { x: px!, y: py!, z: pz! };
    }

    if (propUpdates > 1) wasm?.dispatchEvent?.(28, 0);
    if (propUpdates > 0 && this.state.playState !== 'stopped') {
      const rid = this.getActiveRccRoomId();
      if (rid) {
        const payload: Record<string, unknown> = { id };
        if (hasPos) {
          payload.x = c.x!;
          payload.y = c.y!;
          payload.z = c.z!;
        }
        if (hasSize) {
          payload.sx = sx!;
          payload.sy = sy!;
          payload.sz = sz!;
        }
        if (hasRot) {
          payload.rx = rx!;
          payload.ry = ry!;
          payload.rz = rz!;
        }
        void this.upsertRccInstance(payload, rid);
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
    if (this.state.playState !== 'stopped') {
      const rid = this.getActiveRccRoomId();
      if (rid) void this.execRccLuau(clean, rid);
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
    const cleanPath = String(path || '').trim();
    if (!cleanPath) return undefined;
    const cached = this.scripts.get(cleanPath);
    if (cached?.source !== undefined) return cached.source;
    if (typeof fetch !== 'function') return undefined;
    // Try upstream recovered source first, then lifted, then direct URL.
    const candidates = cleanPath.startsWith('/')
      ? [cleanPath]
      : [
          `/data/studio-scripts/upstream/${cleanPath}`,
          `/data/studio-scripts/lifted/${cleanPath}`,
          `/studio-wasm/${cleanPath}`,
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
          this.scripts.set(cleanPath, {
            path: cleanPath,
            name: cleanPath.split('/').pop() || cleanPath,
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
    else if (name === 'commandBar') wasm?.dispatchEvent?.(9, 23);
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

  public getActiveRccRoomId(explicitRoomId?: string): string | null {
    const direct = typeof explicitRoomId === 'string' ? explicitRoomId.trim() : '';
    if (direct) return direct;
    const fromState = typeof this.state.rccRoomId === 'string' ? this.state.rccRoomId.trim() : '';
    if (fromState) return fromState;
    const info = getWasm()?.getLiveRoomInfo?.();
    const fromWasm =
      (typeof info?.roomId === 'string' && info.roomId.trim()) ||
      (typeof info?.teamTestRoomId === 'string' && info.teamTestRoomId.trim()) ||
      '';
    return fromWasm || null;
  }

  public setRccRoomId(roomId: string | null): void {
    this.state.rccRoomId = roomId && roomId.trim() ? roomId.trim() : null;
    this.emit();
  }

  public async fetchRccDataModel(roomId?: string): Promise<Record<string, unknown> | null> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return null;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/datamodel`, {
        method: 'GET',
        credentials: 'same-origin',
      });
      if (!resp.ok) return null;
      const data = (await resp.json()) as Record<string, unknown>;
      this.state.rccRoomId = rid;
      this.state.rccDataModel = data;
      if (typeof data.tick === 'number') this.state.rccTick = data.tick;
      if (typeof data.paused === 'boolean') {
        this.state.rccPaused = data.paused;
        if (this.state.playState !== 'stopped') {
          this.state.playState = data.paused ? 'paused' : 'playing';
        }
      }
      this.emit();
      return data;
    } catch {
      return null;
    }
  }

  public async pauseRccRoom(roomId?: string): Promise<boolean> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return false;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/pause`, {
        method: 'POST',
        credentials: 'same-origin',
      });
      if (resp.ok) {
        this.state.rccPaused = true;
        this.state.playState = 'paused';
        this.emit();
      }
      return resp.ok;
    } catch {
      return false;
    }
  }

  public async resumeRccRoom(roomId?: string): Promise<boolean> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return false;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/resume`, {
        method: 'POST',
        credentials: 'same-origin',
      });
      if (resp.ok) {
        this.state.rccPaused = false;
        this.state.playState = 'playing';
        this.emit();
      }
      return resp.ok;
    } catch {
      return false;
    }
  }

  public async stepRccRoom(steps = 1, roomId?: string): Promise<Record<string, unknown> | null> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return null;
    const count = Number.isFinite(steps) && steps > 0 ? Math.min(60, Math.floor(steps)) : 1;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/step`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        credentials: 'same-origin',
        body: JSON.stringify({ steps: count }),
      });
      if (!resp.ok) return null;
      const data = (await resp.json()) as Record<string, unknown>;
      if (typeof data.tick === 'number') this.state.rccTick = data.tick;
      void this.fetchRccDataModel(rid);
      return data;
    } catch {
      return null;
    }
  }

  public async upsertRccInstance(
    instance: Record<string, unknown>,
    roomId?: string
  ): Promise<Record<string, unknown> | null> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function' || !instance || typeof instance !== 'object') return null;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/instances`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        credentials: 'same-origin',
        body: JSON.stringify(instance),
      });
      if (!resp.ok) return null;
      const data = (await resp.json()) as Record<string, unknown>;
      void this.fetchRccDataModel(rid);
      return data;
    } catch {
      return null;
    }
  }

  public async deleteRccInstance(instanceId: number, roomId?: string): Promise<boolean> {
    const rid = this.getActiveRccRoomId(roomId);
    const id = Math.floor(Number(instanceId));
    if (!rid || !Number.isFinite(id) || id <= 0 || typeof fetch !== 'function') return false;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/instances/${id}`, {
        method: 'DELETE',
        credentials: 'same-origin',
      });
      if (resp.ok) void this.fetchRccDataModel(rid);
      return resp.ok;
    } catch {
      return false;
    }
  }

  public async fetchRccStats(roomId?: string): Promise<Record<string, unknown> | null> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return null;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/stats`, {
        method: 'GET',
        credentials: 'same-origin',
      });
      if (!resp.ok) return null;
      const data = (await resp.json()) as Record<string, unknown>;
      this.state.rccStats = data;
      this.emit();
      return data;
    } catch {
      return null;
    }
  }

  public async respawnRccRoom(roomId?: string): Promise<boolean> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return false;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/respawn`, {
        method: 'POST',
        credentials: 'same-origin',
      });
      if (resp.ok) void this.fetchRccDataModel(rid);
      return resp.ok;
    } catch {
      return false;
    }
  }

  public async execRccLuau(source: string, roomId?: string): Promise<Record<string, unknown> | null> {
    const rid = this.getActiveRccRoomId(roomId);
    const code = String(source || '').trim();
    if (!rid || !code || typeof fetch !== 'function') return null;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/exec`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        credentials: 'same-origin',
        body: JSON.stringify({ code, source: code }),
      });
      if (!resp.ok) return null;
      const data = (await resp.json()) as Record<string, unknown>;
      void this.fetchRccConsole(undefined, rid);
      return data;
    } catch {
      return null;
    }
  }

  public async fetchRccConsole(since?: number, roomId?: string): Promise<Record<string, unknown> | null> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return null;
    const q = typeof since === 'number' && Number.isFinite(since) && since >= 0 ? `?since=${Math.floor(since)}` : '';
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/console${q}`, {
        method: 'GET',
        credentials: 'same-origin',
      });
      if (!resp.ok) return null;
      const data = (await resp.json()) as Record<string, unknown>;
      this.state.rccConsole = data;
      this.emit();
      return data;
    } catch {
      return null;
    }
  }

  public async clearRccConsole(roomId?: string): Promise<boolean> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return false;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/console`, {
        method: 'DELETE',
        credentials: 'same-origin',
      });
      if (resp.ok) {
        this.state.rccConsole = { entries: [] };
        this.emit();
      }
      return resp.ok;
    } catch {
      return false;
    }
  }

  public async cleanupRccRoom(roomId?: string): Promise<boolean> {
    const rid = this.getActiveRccRoomId(roomId);
    if (!rid || typeof fetch !== 'function') return false;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/cleanup`, {
        method: 'POST',
        credentials: 'same-origin',
      });
      if (resp.ok) {
        this.state.rccPaused = false;
        this.state.rccDataModel = null;
        this.emit();
      }
      return resp.ok;
    } catch {
      return false;
    }
  }

  private toCsgPartInput(inst: StudioSceneInstance): CsgPartInput {
    const validShapes = new Set(['Block', 'Ball', 'Cylinder', 'Wedge', 'CornerWedge', 'Capsule']);
    const shape =
      typeof inst.shape === 'string' && validShapes.has(inst.shape)
        ? (inst.shape as CsgPartInput['shape'])
        : undefined;
    return {
      id: inst.id,
      parentId: inst.parentId,
      name: inst.name,
      className: inst.className || 'Part',
      shape,
      x: inst.cf.x,
      y: inst.cf.y,
      z: inst.cf.z,
      sx: inst.size.x,
      sy: inst.size.y,
      sz: inst.size.z,
      rx: inst.rotation?.x ?? 0,
      ry: inst.rotation?.y ?? 0,
      rz: inst.rotation?.z ?? 0,
      r: inst.color?.r ?? 163,
      g: inst.color?.g ?? 162,
      b: inst.color?.b ?? 165,
      material: inst.material || 'Plastic',
      transparency: inst.transparency ?? 0,
      reflectance: inst.reflectance ?? 0,
      anchored: Boolean(inst.anchored),
      canCollide: inst.canCollide !== false,
      canTouch: inst.canTouch !== false,
      canQuery: inst.canQuery !== false,
      castShadow: inst.castShadow !== false,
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
        const sel = this.getSelection();
        const restoredAll: CsgPartInput[] = [];
        for (const s of sel) {
          const restored = this.csgRegistry.separateByResultId(s.id);
          if (restored) restoredAll.push(...restored);
        }
        if (restoredAll.length > 0) {
          return {
            ...base,
            message: `${fallbackMsg} (restored ${restoredAll.length} part(s))`,
            value: { restored: restoredAll },
          };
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

  private applyAlign(
    axis: 'X' | 'Y' | 'Z',
    mode: 'Min' | 'Center' | 'Max',
    id = 'ObjectAlign'
  ): StudioCommandResult {
    const selIds = new Set(this.getSelection().map((s) => s.id));
    const selected = this.getScene().instances.filter((i) => selIds.has(i.id));
    if (selected.length < 2) {
      return { ok: true, id, message: 'Select at least 2 objects to align' };
    }
    const draggerParts = selected.map((i) => ({
      id: i.id,
      x: i.cf.x,
      y: i.cf.y,
      z: i.cf.z,
      sx: i.size.x,
      sy: i.size.y,
      sz: i.size.z,
      rx: i.rotation?.x ?? 0,
      ry: i.rotation?.y ?? 0,
      rz: i.rotation?.z ?? 0,
    }));
    const res = this.alignTool.computeAlignmentDeltas(draggerParts, axis, mode);
    const wasm = getWasm();
    if (res.deltas.length > 1) wasm?.dispatchEvent?.(28, 1);
    for (const d of res.deltas) {
      const posStr = `${d.newPosition.x.toFixed(2)},${d.newPosition.y.toFixed(2)},${d.newPosition.z.toFixed(2)}`;
      wasm?.dispatchEvent?.(19, d.id, `pos=${posStr}`);
      const loc = this.localInstances.find((l) => l.id === d.id);
      if (loc) loc.cf = { ...d.newPosition };
    }
    if (res.deltas.length > 1) wasm?.dispatchEvent?.(28, 0);
    return {
      ok: true,
      id,
      message: `Aligned ${res.deltas.length} object(s) on ${axis} (${mode})`,
      value: res,
    };
  }

  private applyDistribute(axis: 'X' | 'Y' | 'Z', id = 'ObjectDistribute'): StudioCommandResult {
    const selIds = new Set(this.getSelection().map((s) => s.id));
    const selected = this.getScene().instances.filter((i) => selIds.has(i.id));
    if (selected.length < 3) {
      return { ok: true, id, message: 'Select at least 3 objects to distribute' };
    }
    const key = axis === 'X' ? 'x' : axis === 'Y' ? 'y' : 'z';
    const sorted = selected.slice().sort((a, b) => a.cf[key] - b.cf[key]);
    const minVal = sorted[0].cf[key];
    const maxVal = sorted[sorted.length - 1].cf[key];
    const step = (maxVal - minVal) / (sorted.length - 1);
    const wasm = getWasm();
    wasm?.dispatchEvent?.(28, 1);
    for (let idx = 1; idx < sorted.length - 1; idx++) {
      const inst = sorted[idx];
      const nextCf = { ...inst.cf, [key]: minVal + step * idx };
      const posStr = `${nextCf.x.toFixed(2)},${nextCf.y.toFixed(2)},${nextCf.z.toFixed(2)}`;
      wasm?.dispatchEvent?.(19, inst.id, `pos=${posStr}`);
      const loc = this.localInstances.find((l) => l.id === inst.id);
      if (loc) loc.cf = nextCf;
    }
    wasm?.dispatchEvent?.(28, 0);
    return {
      ok: true,
      id,
      message: `Distributed ${sorted.length} object(s) along ${axis}`,
    };
  }

  private parseVec3Arg(args: unknown): StudioVec3 | null {
    if (Array.isArray(args) && args.length >= 3) {
      const x = Number(args[0]);
      const y = Number(args[1]);
      const z = Number(args[2]);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return { x, y, z };
    } else if (args && typeof args === 'object') {
      const v = args as { x?: unknown; y?: unknown; z?: unknown };
      const x = Number(v.x);
      const y = Number(v.y);
      const z = Number(v.z);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return { x, y, z };
    }
    return null;
  }

  private dispatchModal(id: string, modalName: string): StudioCommandResult {
    const wasm = getWasm();
    wasm?.dispatchEvent?.(14, 0, modalName);
    this.state.activeModal = modalName;
    return { ok: true, id, message: `Opened ${modalName}` };
  }

  private insertInstance(className: string, args?: unknown): StudioCommandResult {
    const clean = String(className || 'Part');
    const parentId =
      args && typeof args === 'object' && 'parentId' in args
        ? Math.max(0, Math.floor(Number((args as { parentId: unknown }).parentId) || 0))
        : 0;
    const wasm = getWasm();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(24, parentId, clean);
      if (this.state.playState !== 'stopped') {
        const rid = this.getActiveRccRoomId();
        if (rid) {
          void this.upsertRccInstance({ name: clean, className: clean, x: 0, y: 4, z: 0, sx: 4, sy: 1, sz: 2 }, rid);
        }
      }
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
      parentId: parentId || undefined,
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
    reg(['FileMenuOpen'], () => {
      const next = !this.state.fileMenuOpen;
      this.state.fileMenuOpen = next;
      getWasm()?.dispatchEvent?.(1, next ? 1 : 0);
      return { ok: true, id: 'FileMenuOpen', message: `File menu ${next ? 'opened' : 'closed'}` };
    });
    reg(['FileNew', 'fileNewAction'], () => {
      getWasm()?.dispatchEvent?.(5, 0);
      this.localInstances = [];
      this.state.selectedId = 0;
      this.state.selectedIds = [];
      this.state.selectionCount = 0;
      this.state.dirty = false;
      return { ok: true, id: 'FileNew', message: 'New place' };
    });
    reg(['FileOpen', 'fileOpenAction', 'fileOpenRecentAction', 'fileOpenAutoSavesAction'], () =>
      this.dispatchModal('FileOpen', 'open_from_roblox')
    );
    reg(['FileSave', 'fileSaveAction', 'fileSaveAsAction'], () => {
      getWasm()?.dispatchEvent?.(26, 0);
      this.state.dirty = false;
      return { ok: true, id: 'FileSave', message: 'Saved place' };
    });
    reg(['FileClose', 'fileCloseAction', 'fileClosePlaceAction', 'placeCloseAction', 'fileExitAction'], () => {
      getWasm()?.dispatchEvent?.(7, 0);
      this.localInstances = [];
      this.state.selectedId = 0;
      this.state.selectedIds = [];
      this.state.selectionCount = 0;
      this.state.dirty = false;
      return { ok: true, id: 'FileClose', message: 'Closed place' };
    });
    reg(
      [
        'FilePublish',
        'PublishToRoblox',
        'publishToRobloxAction',
        'publishToRobloxWithNotesAction',
        'publishToRobloxAsAction',
        'filePublishToRobloxAsAction',
        'publishAction',
      ],
      () => this.dispatchModal('PublishToRoblox', 'publish_to_roblox')
    );
    reg(
      [
        'savePlaceToRobloxAction',
        'savePlaceToRobloxWithNotesAction',
        'savePlaceToRobloxAsAction',
        'fileSaveToRobloxAction',
      ],
      () => this.dispatchModal('SaveToRoblox', 'save_to_roblox')
    );
    reg(['meshImporterAction', 'insertIntoFileAction', 'animatedImageImporterAction'], () => {
      this.state.activeModal = 'asset_importer';
      return this.dispatchVerb('AssetImporter', 68, 'Opened asset_importer');
    });
    reg(['exportPlaceAction', 'exportPlaceAsGltfAction', 'downloadPlaceCopyAction', 'fileDownloadCopyAction'], () =>
      this.dispatchModal('ExportPlace', 'export_place')
    );

    // Clipboard & Object edits
    reg(['EditCut', 'cutAction', 'Cut'], () => {
      const sel = this.getSelection();
      if (sel.length) {
        this.clipboard.splice(0, this.clipboard.length, ...sel);
        const cutIds = new Set(sel.map((s) => s.id));
        this.localClipboard = this.localInstances
          .filter((l) => cutIds.has(l.id))
          .map((l) => ({
            ...l,
            cf: { ...l.cf },
            size: { ...l.size },
            rotation: l.rotation ? { ...l.rotation } : undefined,
            color: l.color ? { ...l.color } : undefined,
          }));
        this.localInstances = this.localInstances.filter((l) => !cutIds.has(l.id));
        if (!getWasm()?.dispatchEvent) {
          this.state.selectedId = 0;
          this.state.selectedIds = [];
          this.state.selectionCount = 0;
        }
      }
      return this.dispatchVerb('EditCut', 2, `Cut ${sel.length} object(s)`);
    });
    reg(['EditCopy', 'copyAction', 'Copy'], () => {
      const sel = this.getSelection();
      if (sel.length) {
        this.clipboard.splice(0, this.clipboard.length, ...sel);
        const copyIds = new Set(sel.map((s) => s.id));
        this.localClipboard = this.localInstances
          .filter((l) => copyIds.has(l.id))
          .map((l) => ({
            ...l,
            cf: { ...l.cf },
            size: { ...l.size },
            rotation: l.rotation ? { ...l.rotation } : undefined,
            color: l.color ? { ...l.color } : undefined,
          }));
      }
      return this.dispatchVerb('EditCopy', 1, `Copied ${sel.length} object(s)`);
    });
    const pasteLocal = (intoSelected: boolean, keepOriginalPos: boolean) => {
      if (getWasm()?.dispatchEvent || this.localClipboard.length === 0) return;
      const targetParent = intoSelected ? this.getSelection()[0]?.id : undefined;
      const pasted: StudioSceneInstance[] = [];
      for (const src of this.localClipboard) {
        const id = this.nextLocalId++;
        pasted.push({
          ...src,
          id,
          parentId: targetParent ?? src.parentId,
          cf: keepOriginalPos
            ? { ...src.cf }
            : { x: src.cf.x + 4, y: src.cf.y, z: src.cf.z + 4 },
          size: { ...src.size },
          rotation: src.rotation ? { ...src.rotation } : undefined,
          color: src.color ? { ...src.color } : undefined,
        });
      }
      this.localInstances.push(...pasted);
      this.state.selectedId = pasted[0].id;
      this.state.selectedIds = pasted.map((p) => p.id);
      this.state.selectionCount = pasted.length;
    };
    reg(['EditPaste', 'pasteAction', 'Paste'], () => {
      pasteLocal(false, false);
      return this.dispatchVerb('EditPaste', 30, `Pasted ${this.clipboard.length || 1} object(s)`);
    });
    reg(['pasteAtOriginalLocationAction'], () => {
      pasteLocal(false, true);
      return this.dispatchVerb('pasteAtOriginalLocationAction', 37, 'Pasted at original location');
    });
    reg(['EditPasteInto', 'pasteIntoAction', 'PasteInto'], () => {
      pasteLocal(true, false);
      return this.dispatchVerb('EditPasteInto', 31, 'Pasted into selection');
    });
    reg(['pasteIntoAtOriginalLocationAction'], () => {
      pasteLocal(true, true);
      return this.dispatchVerb('pasteIntoAtOriginalLocationAction', 38, 'Pasted into at original location');
    });
    reg(['EditDelete', 'ObjectDelete', 'deleteSelectedAction', 'Delete'], () => {
      const sel = this.getSelection();
      if (sel.length) {
        const delIds = new Set(sel.map((s) => s.id));
        this.localInstances = this.localInstances.filter((l) => !delIds.has(l.id));
        if (!getWasm()?.dispatchEvent) {
          this.state.selectedId = 0;
          this.state.selectedIds = [];
          this.state.selectionCount = 0;
        }
        if (this.state.playState !== 'stopped') {
          const rid = this.getActiveRccRoomId();
          if (rid) {
            for (const s of sel) void this.deleteRccInstance(s.id, rid);
          }
        }
      }
      return this.dispatchVerb('EditDelete', 26, 'Deleted selection');
    });
    reg(['ObjectDuplicate', 'EditDuplicate', 'duplicateSelectionAction', 'Duplicate'], () => {
      if (!getWasm()?.dispatchEvent) {
        const selIds = new Set(this.getSelection().map((s) => s.id));
        const clones: StudioSceneInstance[] = [];
        for (const loc of this.localInstances) {
          if (!selIds.has(loc.id)) continue;
          const id = this.nextLocalId++;
          clones.push({
            ...loc,
            id,
            name: `${loc.name}_Copy`,
            cf: { x: loc.cf.x + 4, y: loc.cf.y, z: loc.cf.z + 4 },
            size: { ...loc.size },
            rotation: loc.rotation ? { ...loc.rotation } : undefined,
            color: loc.color ? { ...loc.color } : undefined,
          });
        }
        if (clones.length > 0) {
          this.localInstances.push(...clones);
          this.state.selectedId = clones[0].id;
          this.state.selectedIds = clones.map((c) => c.id);
          this.state.selectionCount = clones.length;
        }
      }
      return this.dispatchVerb('ObjectDuplicate', 27, 'Duplicated selection');
    });
    reg(['ObjectRename', 'renameAction', 'Rename'], (args) => {
      const sel = this.getSelection();
      const next =
        typeof args === 'string'
          ? args
          : args && typeof args === 'object' && 'name' in args
            ? String((args as { name: unknown }).name)
            : '';
      const explicitId =
        args && typeof args === 'object' && 'id' in args && Number((args as { id: unknown }).id) > 0
          ? Number((args as { id: unknown }).id)
          : 0;
      if (next && (explicitId || sel.length > 0)) {
        if (explicitId) {
          getWasm()?.dispatchEvent?.(16, explicitId, next);
          const loc = this.localInstances.find((l) => l.id === explicitId);
          if (loc) loc.name = next;
        } else {
          getWasm()?.dispatchEvent?.(16, sel.length > 1 ? 0 : sel[0].id, next);
          for (const s of sel) {
            const loc = this.localInstances.find((l) => l.id === s.id);
            if (loc) loc.name = next;
          }
        }
        return { ok: true, id: 'ObjectRename', message: `Renamed to ${next}` };
      }
      return { ok: true, id: 'ObjectRename', message: 'Rename requested' };
    });
    reg(['EditSelectAll', 'SelectAll', 'selectAllAction'], () => {
      const wasm = getWasm();
      if (wasm?.dispatchEvent) {
        wasm.dispatchEvent(9, 36);
        const sel = this.getSelection();
        this.state.selectionCount = sel.length || this.getScene().instances.length;
        return { ok: true, id: 'SelectAll', message: `Selected ${this.state.selectionCount} instance(s)` };
      }
      const allIds = this.getScene().instances.map((i) => i.id);
      this.state.selectedId = allIds[0] || 0;
      this.state.selectedIds = allIds;
      this.state.selectionCount = allIds.length;
      return { ok: true, id: 'SelectAll', message: `Selected ${allIds.length} instance(s)` };
    });
    reg(['EditDeselect', 'Deselect', 'deselectAction'], () => {
      const wasm = getWasm();
      if (wasm?.dispatchEvent) {
        wasm.dispatchEvent(9, 43);
      }
      this.state.selectedId = 0;
      this.state.selectedIds = [];
      this.state.selectionCount = 0;
      return { ok: true, id: 'Deselect', message: 'Cleared selection' };
    });
    reg(['EditInvertSelection', 'InvertSelection'], () => {
      const wasm = getWasm();
      if (wasm?.dispatchEvent) {
        wasm.dispatchEvent(9, 42);
        const sel = this.getSelection();
        this.state.selectionCount = sel.length;
        return { ok: true, id: 'InvertSelection', message: `Inverted selection (${sel.length} selected)` };
      }
      const currentIds = new Set(this.getSelection().map((s) => s.id));
      const inverted = this.getScene()
        .instances.map((i) => i.id)
        .filter((id) => !currentIds.has(id));
      if (inverted.length > 0) {
        this.state.selectedId = inverted[0];
        this.state.selectedIds = inverted;
        this.state.selectionCount = inverted.length;
      } else {
        this.state.selectedId = 0;
        this.state.selectedIds = [];
        this.state.selectionCount = 0;
      }
      return { ok: true, id: 'InvertSelection', message: `Inverted selection (${inverted.length} selected)` };
    });
    reg(['SelectChildren', 'selectChildrenAction'], () => {
      if (!getWasm()?.dispatchEvent) {
        const parentIds = new Set(this.getSelection().map((s) => s.id));
        const childIds = this.localInstances
          .filter((l) => l.parentId && parentIds.has(l.parentId))
          .map((l) => l.id);
        if (childIds.length > 0) {
          this.state.selectedId = childIds[0];
          this.state.selectedIds = childIds;
          this.state.selectionCount = childIds.length;
        }
      }
      return this.dispatchVerb('SelectChildren', 33, 'Selected children');
    });
    reg(['SelectParent', 'selectParentAction'], () => {
      if (!getWasm()?.dispatchEvent) {
        const sel = this.getSelection();
        if (sel.length > 0) {
          const loc = this.localInstances.find((l) => l.id === sel[0].id);
          if (loc?.parentId) {
            this.state.selectedId = loc.parentId;
            this.state.selectedIds = [loc.parentId];
            this.state.selectionCount = 1;
          }
        }
      }
      return this.dispatchVerb('SelectParent', 70, 'Selected parent');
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
    reg(['SnapToGrid', 'ToggleSnap', 'PositionSnapToGrid', 'toggleDragGridAction'], () => {
      const next = !this.state.snapToGrid;
      this.state.snapToGrid = next;
      const wasm = getWasm();
      if (wasm?.dispatchEvent) wasm.dispatchEvent(9, 47);
      return {
        ok: true,
        id: 'SnapToGrid',
        message: `Snap to grid ${next ? 'enabled' : 'disabled'}`,
      };
    });
    reg(['toggleRotateGridAction', 'snapRotateAction'], () => {
      const next = this.state.snapRotate === false ? true : false;
      this.state.snapRotate = next;
      getWasm()?.dispatchEvent?.(9, 55);
      return {
        ok: true,
        id: 'toggleRotateGridAction',
        message: `Rotate snap ${next ? 'enabled' : 'disabled'}`,
      };
    });
    reg(['PositionAlign', 'ObjectAlign', 'Align'], (args) => {
      const a = args && typeof args === 'object' ? (args as { axis?: string; mode?: string }) : {};
      const axis = a.axis === 'Y' || a.axis === 'Z' ? a.axis : 'X';
      const mode = a.mode === 'Min' || a.mode === 'Max' ? a.mode : 'Center';
      return this.applyAlign(axis, mode, 'ObjectAlign');
    });
    reg(['PositionDistribute', 'ObjectDistribute', 'Distribute'], (args) => {
      const a = args && typeof args === 'object' ? (args as { axis?: string }) : {};
      const axis = a.axis === 'Y' || a.axis === 'Z' ? a.axis : 'X';
      return this.applyDistribute(axis, 'ObjectDistribute');
    });
    reg(['PositionSet', 'TransformPosition'], (args) => {
      const sel = this.getSelection();
      const v = this.parseVec3Arg(args);
      if (sel.length && v) {
        for (const s of sel) this.onTransform(s.id, { x: v.x, y: v.y, z: v.z });
        return { ok: true, id: 'PositionSet', message: `Set position to ${v.x}, ${v.y}, ${v.z}` };
      }
      return { ok: true, id: 'PositionSet', message: args ? JSON.stringify(args) : 'Applied position' };
    });
    reg(['SizeSet', 'TransformSize'], (args) => {
      const sel = this.getSelection();
      const v = this.parseVec3Arg(args);
      if (sel.length && v) {
        for (const s of sel) this.onTransform(s.id, { sx: v.x, sy: v.y, sz: v.z });
        return { ok: true, id: 'SizeSet', message: `Set size to ${v.x}, ${v.y}, ${v.z}` };
      }
      return { ok: true, id: 'SizeSet', message: args ? JSON.stringify(args) : 'Applied size' };
    });
    reg(['PositionOrientation', 'TransformOrientation'], (args) => {
      const sel = this.getSelection();
      const v = this.parseVec3Arg(args);
      if (sel.length && v) {
        for (const s of sel) this.onTransform(s.id, { rx: v.x, ry: v.y, rz: v.z });
        return { ok: true, id: 'PositionOrientation', message: `Set orientation to ${v.x}, ${v.y}, ${v.z}` };
      }
      return { ok: true, id: 'PositionOrientation', message: args ? JSON.stringify(args) : 'Applied orientation' };
    });
    reg(['PivotReset', 'ObjectReset', 'ObjectApply'], (args) => {
      const sel = this.getSelection();
      for (const s of sel) {
        const loc = this.localInstances.find((l) => l.id === s.id);
        if (loc) loc.pivotOffset = { x: 0, y: 0, z: 0 };
      }
      return {
        ok: true,
        id: 'TransformApply',
        message: args ? JSON.stringify(args) : 'Applied transform',
      };
    });

    // Grouping, anchoring, material, color, lock
    const groupLocal = (containerClass: 'Model' | 'Folder') => {
      if (getWasm()?.dispatchEvent) return;
      const selIds = new Set(this.getSelection().map((s) => s.id));
      const members = this.localInstances.filter((l) => selIds.has(l.id));
      if (members.length === 0) return;
      const containerId = this.nextLocalId++;
      const cx = members.reduce((acc, m) => acc + m.cf.x, 0) / members.length;
      const cy = members.reduce((acc, m) => acc + m.cf.y, 0) / members.length;
      const cz = members.reduce((acc, m) => acc + m.cf.z, 0) / members.length;
      this.localInstances.push({
        id: containerId,
        name: containerClass,
        className: containerClass,
        cf: { x: cx, y: cy, z: cz },
        size: { x: 1, y: 1, z: 1 },
        parentId: members[0].parentId,
      });
      for (const m of members) m.parentId = containerId;
      this.state.selectedId = containerId;
      this.state.selectedIds = [containerId];
      this.state.selectionCount = 1;
    };
    reg(['ObjectGroup', 'groupSelectionAction', 'Group'], () => {
      groupLocal('Model');
      return this.dispatchVerb('ObjectGroup', 5, 'Grouped selection');
    });
    reg(['groupSelectionFolderAction'], () => {
      groupLocal('Folder');
      return this.dispatchVerb('groupSelectionFolderAction', 32, 'Grouped selection into Folder');
    });
    reg(['ObjectUngroup', 'ungroupSelectionAction', 'Ungroup'], () => {
      if (!getWasm()?.dispatchEvent) {
        const selIds = new Set(this.getSelection().map((s) => s.id));
        const containers = this.localInstances.filter(
          (l) => selIds.has(l.id) && (l.className === 'Model' || l.className === 'Folder')
        );
        if (containers.length > 0) {
          const containerMap = new Map(containers.map((c) => [c.id, c.parentId]));
          const ungroupedIds: number[] = [];
          for (const loc of this.localInstances) {
            if (loc.parentId && containerMap.has(loc.parentId)) {
              loc.parentId = containerMap.get(loc.parentId);
              ungroupedIds.push(loc.id);
            }
          }
          this.localInstances = this.localInstances.filter((l) => !containerMap.has(l.id));
          this.state.selectedId = ungroupedIds[0] || 0;
          this.state.selectedIds = ungroupedIds;
          this.state.selectionCount = ungroupedIds.length;
        }
      }
      return this.dispatchVerb('ObjectUngroup', 6, 'Ungrouped selection');
    });
    reg(['lockToolAction'], () => this.dispatchVerb('lockToolAction', 34, 'Toggled Lock on selection'));
    reg(['anchorToolAction'], () => this.dispatchVerb('anchorToolAction', 35, 'Toggled Anchor on selection'));
    reg(
      [
        'convertToPackageAction',
        'updateToLatestPackageAction',
        'saveAsDefaultInstanceAction',
        'resetDefaultInstanceAction',
      ],
      (args) => ({
        ok: true,
        id: 'PackageAction',
        message: args ? String(args) : 'Package/default instance action dispatched',
      })
    );
    reg(['ModelFromSelection', 'CreateModel'], () => {
      groupLocal('Model');
      return this.dispatchVerb('ModelFromSelection', 5, 'Created Model from selection');
    });
    reg(['ObjectAnchor', 'anchorAction', 'Anchor'], () => {
      const sel = this.getSelection();
      const wasm = getWasm();
      for (const s of sel) {
        const loc = this.localInstances.find((l) => l.id === s.id);
        if (loc) loc.anchored = true;
      }
      if (sel.length && wasm?.dispatchEvent) {
        if (sel.length > 1) wasm.dispatchEvent(28, 1);
        for (const s of sel) wasm.dispatchEvent(19, s.id, 'anchored=1');
        if (sel.length > 1) wasm.dispatchEvent(28, 0);
      }
      return { ok: true, id: 'ObjectAnchor', message: `Anchored ${sel.length} object(s)` };
    });
    reg(['ObjectUnanchor', 'unanchorAction', 'Unanchor'], () => {
      const sel = this.getSelection();
      const wasm = getWasm();
      for (const s of sel) {
        const loc = this.localInstances.find((l) => l.id === s.id);
        if (loc) loc.anchored = false;
      }
      if (sel.length && wasm?.dispatchEvent) {
        if (sel.length > 1) wasm.dispatchEvent(28, 1);
        for (const s of sel) wasm.dispatchEvent(19, s.id, 'anchored=0');
        if (sel.length > 1) wasm.dispatchEvent(28, 0);
      }
      return { ok: true, id: 'ObjectUnanchor', message: `Unanchored ${sel.length} object(s)` };
    });
    reg(['ObjectLock', 'lockAction', 'Lock'], () => {
      const sel = this.getSelection();
      const wasm = getWasm();
      for (const s of sel) {
        this.lockedIds.add(s.id);
        const loc = this.localInstances.find((l) => l.id === s.id);
        if (loc) loc.locked = true;
      }
      if (sel.length && wasm?.dispatchEvent) {
        if (sel.length > 1) wasm.dispatchEvent(28, 1);
        for (const s of sel) wasm.dispatchEvent(19, s.id, 'locked=1');
        if (sel.length > 1) wasm.dispatchEvent(28, 0);
      }
      return { ok: true, id: 'ObjectLock', message: `Locked ${sel.length} object(s)` };
    });
    reg(['unlockAllAction'], () => {
      this.lockedIds.clear();
      for (const loc of this.localInstances) loc.locked = false;
      return this.dispatchVerb('unlockAllAction', 39, 'Unlocked all objects');
    });
    reg(['ObjectUnlock', 'Unlock'], () => {
      const sel = this.getSelection();
      const wasm = getWasm();
      if (sel.length === 0) {
        this.lockedIds.clear();
        for (const loc of this.localInstances) loc.locked = false;
        return this.dispatchVerb('ObjectUnlock', 39, 'Unlocked all objects');
      }
      for (const s of sel) {
        this.lockedIds.delete(s.id);
        const loc = this.localInstances.find((l) => l.id === s.id);
        if (loc) loc.locked = false;
      }
      if (wasm?.dispatchEvent) {
        if (sel.length > 1) wasm.dispatchEvent(28, 1);
        for (const s of sel) wasm.dispatchEvent(19, s.id, 'locked=0');
        if (sel.length > 1) wasm.dispatchEvent(28, 0);
      }
      return { ok: true, id: 'ObjectUnlock', message: `Unlocked ${sel.length} object(s)` };
    });
    reg(['ObjectColor', 'actionColorSelector', 'colorAction', 'Color'], (args) => {
      const sel = this.getSelection();
      const wasm = getWasm();
      let rgbStr = '';
      let rgbObj: StudioColor3 | null = null;
      if (typeof args === 'string' && /^\s*\d+\s*,\s*\d+\s*,\s*\d+\s*$/.test(args)) {
        rgbStr = args.trim();
        const parts = rgbStr.split(',').map((n) => Math.max(0, Math.min(255, Math.round(Number(n) || 0))));
        rgbObj = { r: parts[0], g: parts[1], b: parts[2] };
      } else if (args && typeof args === 'object' && 'r' in args && 'g' in args && 'b' in args) {
        const c = args as { r: unknown; g: unknown; b: unknown };
        const r = Math.max(0, Math.min(255, Math.round(Number(c.r) || 0)));
        const g = Math.max(0, Math.min(255, Math.round(Number(c.g) || 0)));
        const b = Math.max(0, Math.min(255, Math.round(Number(c.b) || 0)));
        rgbStr = `${r},${g},${b}`;
        rgbObj = { r, g, b };
      }
      if (rgbStr && sel.length) {
        if (rgbObj) {
          for (const s of sel) {
            const loc = this.localInstances.find((l) => l.id === s.id);
            if (loc) loc.color = { ...rgbObj };
          }
        }
        if (wasm?.dispatchEvent) {
          if (sel.length > 1) wasm.dispatchEvent(28, 1);
          for (const s of sel) wasm.dispatchEvent(17, s.id, rgbStr);
          if (sel.length > 1) wasm.dispatchEvent(28, 0);
        }
        if (rgbObj && this.state.playState !== 'stopped') {
          const rid = this.getActiveRccRoomId();
          if (rid) {
            for (const s of sel) {
              void this.upsertRccInstance({ id: s.id, r: rgbObj.r, g: rgbObj.g, b: rgbObj.b }, rid);
            }
          }
        }
        return { ok: true, id: 'ObjectColor', message: `Set Color (${rgbStr}) on ${sel.length} object(s)` };
      }
      wasm?.dispatchEvent?.(14, sel[0]?.id || 0, 'color_picker');
      return { ok: true, id: 'ObjectColor', message: 'Opened Color picker' };
    });
    reg(
      ['ObjectMaterial', 'materialManagerAction', 'materialManagerOpenAction', 'toggleMaterialManagerAction', 'Material', 'Materials'],
      (args) => {
      const sel = this.getSelection();
      const wasm = getWasm();
      const mat =
        typeof args === 'string' && args.trim()
          ? args.trim()
          : args && typeof args === 'object' && 'material' in args && typeof (args as { material: unknown }).material === 'string'
            ? (args as { material: string }).material.trim()
            : '';
      if (mat && sel.length) {
        for (const s of sel) {
          const loc = this.localInstances.find((l) => l.id === s.id);
          if (loc) loc.material = mat;
        }
        if (wasm?.dispatchEvent) {
          if (sel.length > 1) wasm.dispatchEvent(28, 1);
          for (const s of sel) wasm.dispatchEvent(18, s.id, mat);
          if (sel.length > 1) wasm.dispatchEvent(28, 0);
        }
        if (this.state.playState !== 'stopped') {
          const rid = this.getActiveRccRoomId();
          if (rid) {
            for (const s of sel) void this.upsertRccInstance({ id: s.id, material: mat }, rid);
          }
        }
        return { ok: true, id: 'ObjectMaterial', message: `Set Material (${mat}) on ${sel.length} object(s)` };
      }
      wasm?.dispatchEvent?.(14, sel[0]?.id || 0, 'material_picker');
      return { ok: true, id: 'ObjectMaterial', message: 'Opened Material picker' };
    });
    reg(['ObjectTransparency'], (args) => {
      const val =
        typeof args === 'number'
          ? args
          : args && typeof args === 'object' && 'transparency' in args
            ? Number((args as { transparency: unknown }).transparency)
            : Number(args ?? 0);
      return this.runCommand('setPropertyAction', {
        property: 'transparency',
        value: Number.isFinite(val) ? val : 0,
      });
    });
    reg(['ObjectReflection', 'ObjectReflectance'], (args) => {
      const val =
        typeof args === 'number'
          ? args
          : args && typeof args === 'object' && 'reflectance' in args
            ? Number((args as { reflectance: unknown }).reflectance)
            : Number(args ?? 0);
      return this.runCommand('setPropertyAction', {
        property: 'reflectance',
        value: Number.isFinite(val) ? val : 0,
      });
    });
    reg(['ObjectJoints', 'ToggleJoinSurfaces', 'toggleJointCreationAction'], () => {
      const next = this.state.joinSurfaces === false ? true : false;
      this.state.joinSurfaces = next;
      getWasm()?.dispatchEvent?.(22, 0, `joinSurfaces=${next ? 'true' : 'false'}`);
      return { ok: true, id: 'ObjectJoints', message: `Join Surfaces: ${next}` };
    });
    reg(['ToggleCollisions', 'toggleCollisionCheckAction'], () => {
      const next = !this.state.collisionCheck;
      this.state.collisionCheck = next;
      getWasm()?.dispatchEvent?.(22, 0, `collisionCheck=${next ? 'true' : 'false'}`);
      return { ok: true, id: 'ToggleCollisions', message: `Collisions: ${next}` };
    });
    reg(['ObjectWeld'], () => this.insertInstance('WeldConstraint'));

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
    reg(['InsertService', 'insertServiceAction'], (args) => {
      const cls =
        typeof args === 'string'
          ? args
          : args && typeof args === 'object' && 'className' in args
            ? String((args as { className: unknown }).className)
            : '';
      if (cls) return this.insertInstance(cls, args);
      this.state.activeModal = 'insert_service';
      return this.dispatchVerb('InsertService', 64, 'Opened insert_service');
    });
    reg(['InsertPart', 'placePartAction', 'PartLargeAction'], () => this.insertInstance('Part'));
    reg(['SphereLargeAction'], () => this.insertInstance('Sphere'));
    reg(['WedgeLargeAction'], () => this.insertInstance('WedgePart'));
    reg(['CornerWedgeLargeAction'], () => this.insertInstance('CornerWedgePart'));
    reg(['CylinderLargeAction'], () => this.insertInstance('Cylinder'));
    reg(['insertModelAction'], () => {
      if (getWasm()?.dispatchEvent) {
        return this.dispatchVerb('insertModelAction', 61, 'Inserted Model');
      }
      return this.insertInstance('Model');
    });
    reg(['createAccessoryAction'], () => {
      if (getWasm()?.dispatchEvent) {
        return this.dispatchVerb('createAccessoryAction', 93, 'Inserted Accessory');
      }
      return this.insertInstance('Accessory');
    });
    reg(['actionParticleEffects'], () => {
      if (getWasm()?.dispatchEvent) {
        return this.dispatchVerb('actionParticleEffects', 91, 'Inserted ParticleEmitter');
      }
      return this.insertInstance('ParticleEmitter');
    });
    reg(['startLocationAction'], () => {
      if (getWasm()?.dispatchEvent) {
        return this.dispatchVerb('startLocationAction', 60, 'Inserted SpawnLocation');
      }
      return this.insertInstance('SpawnLocation');
    });
    reg(['InsertScript', 'insertScriptAction', 'Script'], () => this.insertInstance('Script'));
    reg(['InsertLocalScript', 'LocalScript'], () => this.insertInstance('LocalScript'));
    reg(['InsertModuleScript', 'ModuleScript'], () => this.insertInstance('ModuleScript'));
    reg(['insertFrameAction'], () => this.insertInstance('Frame'));
    reg(['insertTextLabelAction'], () => this.insertInstance('TextLabel'));
    reg(['insertTextButtonAction'], () => this.insertInstance('TextButton'));
    reg(['insertEffectAction'], () => this.insertInstance('ParticleEmitter'));
    reg(['insertUiAppearanceAction'], () => this.insertInstance('UICorner'));
    reg(['insertUiConstraintAction'], () => this.insertInstance('UIAspectRatioConstraint'));
    reg(['insertUiLayoutAction'], () => this.insertInstance('UIListLayout'));
    reg(['createAttachmentAction'], () => this.insertInstance('Attachment'));
    reg(['createWeldAction'], () => this.insertInstance('WeldConstraint'));
    reg(['createConstraintAction'], (args) => {
      const explicitCls =
        typeof args === 'string' && args.trim()
          ? args.trim()
          : args && typeof args === 'object' && 'className' in args
            ? String((args as { className: unknown }).className || '').trim()
            : '';
      if ((!explicitCls || explicitCls === 'WeldConstraint') && getWasm()?.dispatchEvent) {
        return this.dispatchVerb('createConstraintAction', 90, 'Inserted WeldConstraint');
      }
      return this.insertInstance(explicitCls || 'HingeConstraint', args);
    });
    reg(['ModelUnion', 'unionSelectionAction'], (args) =>
      this.runCsgCommand('ModelUnion', 84, 'union', args, 'Union')
    );
    reg(['ModelNegate', 'negateSelectionAction'], (args) =>
      this.runCsgCommand('ModelNegate', 86, 'negate', args, 'Negate')
    );
    reg(['ModelSeparate', 'separateSelectionAction'], (args) =>
      this.runCsgCommand('ModelSeparate', 87, 'separate', args, 'Separate')
    );
    reg(['ModelIntersect', 'intersectSelectionAction'], (args) =>
      this.runCsgCommand('ModelIntersect', 85, 'intersect', args, 'Intersect')
    );

    // Simulation / Test
    reg(['TestPlay', 'simulationPlayAction', 'Play'], () => {
      const wasPaused = this.state.playState === 'paused';
      this.state.playState = 'playing';
      const rid = this.getActiveRccRoomId();
      if (rid) {
        if (wasPaused) void this.resumeRccRoom(rid);
        else void this.fetchRccDataModel(rid);
      }
      return this.dispatchVerb('TestPlay', wasPaused ? 41 : 24, wasPaused ? 'Play resumed' : 'Play started');
    });
    reg(['TestPause', 'simulationPauseActionV2', 'simulationPauseActionV3', 'simulationPauseAllAction', 'Pause'], () => {
      this.state.playState = 'paused';
      const rid = this.getActiveRccRoomId();
      if (rid) void this.pauseRccRoom(rid);
      return this.dispatchVerb('TestPause', 40, 'Simulation paused');
    });
    reg(
      [
        'TestStop',
        'simulationResetAction',
        'simulationStopAction',
        'exitClientAction',
        'Stop',
      ],
      () => {
        this.state.playState = 'stopped';
        this.state.rccPaused = false;
        this.state.rccDataModel = null;
        return this.dispatchVerb('TestStop', 25, 'Simulation stopped');
      }
    );
    reg(['cleanupServersAndPlayersAction', 'cleanupTeamTestAction'], () => {
      this.state.playState = 'stopped';
      const rid = this.getActiveRccRoomId();
      if (rid) void this.cleanupRccRoom(rid);
      this.state.rccPaused = false;
      this.state.rccDataModel = null;
      return this.dispatchVerb('TestStop', 25, 'Cleaned up servers and players');
    });
    reg(['simulationResumeAllAction', 'simulationResumeActionV2', 'simulationResumeActionV3'], () => {
      this.state.playState = 'playing';
      const rid = this.getActiveRccRoomId();
      if (rid) void this.resumeRccRoom(rid);
      return this.dispatchVerb('TestResume', 41, 'Simulation resumed');
    });
    reg(['simulationStepForwardAllAction', 'simulationStepForwardAction'], (args) => {
      const steps =
        typeof args === 'number'
          ? args
          : args && typeof args === 'object' && 'steps' in args
            ? Number((args as { steps: unknown }).steps)
            : 1;
      const rid = this.getActiveRccRoomId();
      if (rid) void this.stepRccRoom(steps, rid);
      return {
        ok: true,
        id: 'TestStepForward',
        message: rid ? `Stepped RCC room ${rid} forward (${steps})` : 'Stepped simulation forward',
      };
    });
    reg(['TestRestart', 'Restart'], () => {
      this.state.playState = 'playing';
      getWasm()?.dispatchEvent?.(9, 25);
      const rid = this.getActiveRccRoomId();
      if (rid) void this.fetchRccDataModel(rid);
      return this.dispatchVerb('TestRestart', 24, 'Simulation restarted');
    });
    reg(
      ['TestRun', 'TestRunServer', 'TestRunClient', 'simulationRunAction', 'startServerAndPlayersAction', 'Run'],
      () => {
        this.state.playState = 'running';
        const rid = this.getActiveRccRoomId();
        if (rid) void this.fetchRccDataModel(rid);
        return this.dispatchVerb('TestRun', 24, 'Run started');
      }
    );
    reg(['startServerAction', 'serverMode'], () => {
      this.state.playState = 'running';
      const rid = this.getActiveRccRoomId();
      if (rid) void this.fetchRccDataModel(rid);
      return this.dispatchVerb('startServerAction', 100, 'Started local Server test');
    });
    reg(['startPlayersTestAction', 'playersMode'], () => {
      this.state.playState = 'playing';
      const rid = this.getActiveRccRoomId();
      if (rid) void this.fetchRccDataModel(rid);
      return this.dispatchVerb('startPlayersTestAction', 101, 'Started local Players test');
    });
    reg(['RccFetchDataModel'], (args) => {
      const rid = typeof args === 'string' ? args : undefined;
      void this.fetchRccDataModel(rid);
      return { ok: true, id: 'RccFetchDataModel', message: 'Fetching RCC DataModel' };
    });
    reg(['RccStepSimulation'], (args) => {
      const steps = typeof args === 'number' ? args : Number((args as { steps?: unknown })?.steps ?? 1);
      const rid = args && typeof args === 'object' && 'roomId' in args ? String((args as { roomId: unknown }).roomId) : undefined;
      void this.stepRccRoom(steps, rid);
      return { ok: true, id: 'RccStepSimulation', message: `Stepping RCC simulation (${steps})` };
    });
    reg(['RccUpsertInstance'], (args) => {
      if (!args || typeof args !== 'object') {
        return { ok: false, id: 'RccUpsertInstance', message: 'Missing instance payload' };
      }
      const a = args as Record<string, unknown>;
      const rid = typeof a.roomId === 'string' ? a.roomId : undefined;
      const inst = (a.instance && typeof a.instance === 'object' ? a.instance : a) as Record<string, unknown>;
      void this.upsertRccInstance(inst, rid);
      return { ok: true, id: 'RccUpsertInstance', message: 'Upserting RCC instance' };
    });
    reg(['RccDeleteInstance'], (args) => {
      const id =
        typeof args === 'number'
          ? args
          : args && typeof args === 'object' && 'id' in args
            ? Number((args as { id: unknown }).id)
            : NaN;
      const rid = args && typeof args === 'object' && 'roomId' in args ? String((args as { roomId: unknown }).roomId) : undefined;
      if (!Number.isFinite(id) || id <= 0) {
        return { ok: false, id: 'RccDeleteInstance', message: 'Invalid instance id' };
      }
      void this.deleteRccInstance(id, rid);
      return { ok: true, id: 'RccDeleteInstance', message: `Deleting RCC instance #${id}` };
    });
    reg(['RccFetchStats'], (args) => {
      const rid = typeof args === 'string' ? args : undefined;
      void this.fetchRccStats(rid);
      return { ok: true, id: 'RccFetchStats', message: 'Fetching RCC room stats' };
    });
    reg(['TestRespawn', 'respawnAction', 'RccRespawn'], (args) => {
      const rid = typeof args === 'string' ? args : undefined;
      void this.respawnRccRoom(rid);
      return { ok: true, id: 'TestRespawn', message: 'Respawned Play-Test character' };
    });
    reg(['RccExecLuau'], (args) => {
      const code =
        typeof args === 'string'
          ? args
          : args && typeof args === 'object' && 'code' in args
            ? String((args as { code: unknown }).code || '')
            : args && typeof args === 'object' && 'source' in args
              ? String((args as { source: unknown }).source || '')
              : '';
      const rid = args && typeof args === 'object' && 'roomId' in args ? String((args as { roomId: unknown }).roomId) : undefined;
      if (!code.trim()) return { ok: false, id: 'RccExecLuau', message: 'Missing Luau source' };
      void this.execRccLuau(code, rid);
      return { ok: true, id: 'RccExecLuau', message: 'Executing Luau in RCC room' };
    });
    reg(['RccFetchConsole'], (args) => {
      const since =
        typeof args === 'number'
          ? args
          : args && typeof args === 'object' && 'since' in args
            ? Number((args as { since: unknown }).since)
            : undefined;
      const rid = args && typeof args === 'object' && 'roomId' in args ? String((args as { roomId: unknown }).roomId) : undefined;
      void this.fetchRccConsole(since, rid);
      return { ok: true, id: 'RccFetchConsole', message: 'Fetching RCC console' };
    });
    reg(['RccClearConsole'], (args) => {
      const rid = typeof args === 'string' ? args : undefined;
      void this.clearRccConsole(rid);
      return { ok: true, id: 'RccClearConsole', message: 'Cleared RCC console' };
    });
    reg(['RccCleanup'], (args) => {
      const rid = typeof args === 'string' ? args : undefined;
      void this.cleanupRccRoom(rid);
      return { ok: true, id: 'RccCleanup', message: 'Cleaned up RCC room' };
    });
    reg(['setFieldOfViewAction'], (args) => {
      const raw =
        args && typeof args === 'object' && 'fov' in args
          ? Number((args as { fov: unknown }).fov)
          : Number(args);
      const val = Number.isFinite(raw) ? Math.max(10, Math.min(120, raw)) : 70;
      this.state.fieldOfView = val;
      return { ok: true, id: 'setFieldOfViewAction', message: `Camera FOV: ${val} deg` };
    });
    reg(['deviceEmulatorToggleAction', 'deviceEmulatorToggleControlsWidgetAction', 'uiDeviceEmulatorAction'], () =>
      this.runCommand('TestUIEmulator')
    );
    reg(['playerEmulatorToggleAction'], () => {
      const next = !this.state.playerEmulator;
      this.state.playerEmulator = next;
      getWasm()?.dispatchEvent?.(9, 96);
      return { ok: true, id: 'PlayerEmulator', message: `Player Emulator: ${next}` };
    });
    reg(['neverBreakOnScriptErrorsAction'], () => {
      this.state.breakOnScriptErrors = 'never';
      return { ok: true, id: 'BreakOnScriptErrors', message: 'Break on script errors: never' };
    });
    reg(['breakOnAllScriptErrorsAction'], () => {
      this.state.breakOnScriptErrors = 'all';
      return { ok: true, id: 'BreakOnScriptErrors', message: 'Break on script errors: all' };
    });
    reg(['breakOnUnhandledScriptErrorsAction'], () => {
      this.state.breakOnScriptErrors = 'unhandled';
      return { ok: true, id: 'BreakOnScriptErrors', message: 'Break on script errors: unhandled' };
    });
    reg(['RELOADSCRIPT_ScriptingCmd'], () => ({
      ok: true,
      id: 'ReloadScript',
      message: 'Reloaded active script',
    }));
    reg(['stepIntoActionV2', 'stepOutActionV2', 'stepOverActionV2'], (args) => ({
      ok: true,
      id: 'DebuggerStep',
      message: args ? String(args) : 'Debugger step dispatched',
    }));
    reg(['simulationToggleAccuratePlaySoloAction'], () => {
      this.state.accuratePlaySolo = this.state.accuratePlaySolo === false ? true : false;
      return { ok: true, id: 'AccuratePlaySolo', message: `Accurate Play Solo: ${Boolean(this.state.accuratePlaySolo)}` };
    });
    reg(['toggleClientViewportAction', 'toggleServerViewportAction'], () => {
      this.state.simulationView = this.state.simulationView === 'server' ? 'client' : 'server';
      return { ok: true, id: 'SimulationViewport', message: `Simulation view: ${String(this.state.simulationView)}` };
    });
    reg(['addClientsAction'], () => {
      const next = Number(this.state.testClientCount || 1) + 1;
      this.state.testClientCount = next;
      return { ok: true, id: 'AddClients', message: `Test clients: ${next}` };
    });
    reg(['TestServer', 'TestMultiplayer', 'TestTeamTest', 'startTeamTestAction', 'TestUI'], (args) => ({
      ok: true,
      id: 'TestSession',
      message: args ? String(args) : 'Test mode requested',
    }));
    reg(['TestProfile', 'TestPerformance', 'TestClean', 'TestStatistics'], () => {
      const scene = this.getScene();
      const vm = getLuauVm();
      const rid = this.getActiveRccRoomId();
      if (rid) void this.fetchRccStats(rid);
      return {
        ok: true,
        id: 'TestStatistics',
        message: `Instances=${scene.instances.length} LuauSteps=${vm?.steps ?? 0} LuauNodes=${vm?.nodeCount ?? 0}`,
      };
    });

    // Camera & View
    reg(['ViewZoomIn', 'zoomInAction'], () => {
      getWasm()?.exports?.rbx_studio_wasm_camera_zoom?.(2);
      return { ok: true, id: 'ViewZoomIn', message: 'Zoomed in' };
    });
    reg(['ViewZoomOut', 'zoomOutAction'], () => {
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
      return this.dispatchVerb('CameraFocus', 75, 'Focused selection');
    });
    reg(['CameraReset', 'ViewResetCamera'], () => {
      getWasm()?.dispatchEvent?.(9, 76);
      this.state.cameraMode = 'orbit';
      this.state.cameraPreset = 'default';
      return { ok: true, id: 'CameraReset', message: 'Reset camera' };
    });
    reg(['CameraPreset'], (args) => {
      const preset =
        typeof args === 'string' && args.trim()
          ? args.trim().toLowerCase()
          : args && typeof args === 'object' && 'preset' in args
            ? String((args as { preset: unknown }).preset || 'default').trim().toLowerCase()
            : 'default';
      this.state.cameraPreset = preset;
      return { ok: true, id: 'CameraPreset', message: `Camera preset: ${preset}` };
    });
    reg(['ViewFront'], () => this.runCommand('CameraPreset', 'front'));
    reg(['ViewBack'], () => this.runCommand('CameraPreset', 'back'));
    reg(['ViewLeft'], () => this.runCommand('CameraPreset', 'left'));
    reg(['ViewRight'], () => this.runCommand('CameraPreset', 'right'));
    reg(['ViewTop'], () => this.runCommand('CameraPreset', 'top'));
    reg(['ViewBottom'], () => this.runCommand('CameraPreset', 'bottom'));
    reg(['ViewProjectionToggle'], () => {
      this.state.projection =
        this.state.projection === 'perspective' ? 'orthographic' : 'perspective';
      return { ok: true, id: 'ViewProjectionToggle', message: `Projection: ${this.state.projection}` };
    });
    reg(['ViewExplorer', 'toggleObjectExplorerDockAction', 'toggleExplorerAction'], () =>
      this.toggleDock('explorer')
    );
    reg(['ViewProperties', 'togglePropertiesDockAction', 'togglePropertiesAction'], () =>
      this.toggleDock('properties')
    );
    reg(['ViewOutput', 'toggleOutputWindowDockAction', 'toggleOutputAction'], () =>
      this.toggleDock('output')
    );
    reg(['ViewScriptEditor', 'ScriptEditor'], () => this.toggleDock('scriptEditor'));
    reg(['ViewToolbox', 'luaToolboxAction', 'Toolbox'], () => {
      const res = this.toggleDock('toolbox');
      const docks = this.state.docks as Record<string, boolean> | undefined;
      if (docks?.toolbox) getWasm()?.dispatchEvent?.(9, 98);
      return res;
    });
    reg(['ViewAssetEditor', 'ViewAssetManager', 'toggleAssetManagerDockAction', 'toggleAssetManagerAction'], () => {
      const res = this.toggleDock('assetManager');
      const docks = this.state.docks as Record<string, boolean> | undefined;
      if (docks?.assetManager) getWasm()?.dispatchEvent?.(9, 99);
      return res;
    });
    reg(['ViewCommandBar', 'viewCommandBarAction', 'toggleCommandBarAction', 'CommandBar'], () =>
      this.toggleDock('commandBar')
    );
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
    reg(['ViewTerrain', 'toggleTerrainToolsDockAction'], () => {
      const docks = this.state.docks as Record<string, boolean>;
      const next = !docks.terrain;
      docks.terrain = next;
      if (next) {
        this.state.activeModal = 'terrain_editor';
        getWasm()?.dispatchEvent?.(9, 73);
      }
      return { ok: true, id: 'ViewTerrain', message: `terrain ${next ? 'shown' : 'hidden'}` };
    });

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
    reg(['AnimationRig', 'RigBuilder', 'rigBuilderAction'], () => {
      this.state.activeModal = 'rig_builder';
      return this.dispatchVerb('RigBuilder', 65, 'Opened rig_builder');
    });
    reg(['AnimationBake', 'AnimationImport', 'AnimationExport'], () => ({
      ok: true,
      id: 'AnimationAction',
      message: 'Animation action dispatched',
    }));

    // Plugins & Settings
    reg(['PluginManager', 'managePluginsAction', 'pluginsSlotAction', 'Plugins'], () => {
      this.state.activeModal = 'manage_plugins';
      return this.dispatchVerb('PluginManager', 63, 'Opened manage_plugins');
    });
    reg(['PluginStore', 'GetPlugins', 'PluginActivity', 'PluginOpenFolder', 'openPluginsFolderAction'], () =>
      this.dispatchModal('PluginStore', 'manage_plugins')
    );
    reg(
      ['GameSettings', 'luaGameSettingsAction', 'gameSettingsAction', 'gameSecuritySettingsAction', 'avatarSettingsAction', 'creatorConfigAction'],
      () => {
        this.state.activeModal = 'game_settings';
        return this.dispatchVerb('GameSettings', 62, 'Opened game_settings');
      }
    );
    reg(['StudioSettings', 'SettingsStudio', 'settingsAction', 'studioSettingsAction'], () =>
      this.dispatchModal('StudioSettings', 'studio_settings')
    );
    reg(['flagEditorAction'], () =>
      this.dispatchModal('FastFlags', 'fast_flags')
    );
    reg(['SettingsBetaFeatures', 'betaFeaturesAction'], () =>
      this.dispatchModal('SettingsBetaFeatures', 'beta_features')
    );
    reg(['shortcutHelpAction', 'CustomizeShortcuts'], () =>
      this.dispatchModal('CustomizeShortcuts', 'customize_shortcuts')
    );
    reg(['collisionGroupsEditorAction'], () => {
      this.state.activeModal = 'collision_groups';
      return this.dispatchVerb('CollisionGroups', 66, 'Opened collision_groups');
    });
    reg(['openManageCollaborators'], () =>
      this.dispatchModal('ManageCollaborators', 'manage_collaborators')
    );
    reg(['SettingsTheme', 'ToggleTheme'], () => {
      const next = this.state.theme === 'dark' ? 'light' : 'dark';
      this.state.theme = next;
      if (typeof document !== 'undefined' && document.documentElement) {
        document.documentElement.dataset.studioTheme = next;
        document.documentElement.style.colorScheme = next;
      }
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
    reg(
      [
        'HelpDocs',
        'HelpDocumentation',
        'HelpTutorials',
        'HelpReport',
        'HelpReportBug',
        'openDocumentationUrl',
        'openTutorialsUrl',
        'openDeveloperForumUrl',
        'startStudioTour',
        'reportIllegalContentAction',
        'openLogsFolderAction',
      ],
      () => ({
        ok: true,
        id: 'Help',
        message: 'Help resource reference logged',
      })
    );
    reg(['HelpAbout', 'AboutStudio', 'aboutRobloxAction'], () =>
      this.dispatchModal('HelpAbout', 'about_studio')
    );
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
      const wasmTabIdx = ['home', 'model', 'avatar', 'test', 'view', 'plugins'].indexOf(
        tab.trim().toLowerCase()
      );
      if (wasmTabIdx >= 0) {
        this.lastWasmActiveTab = wasmTabIdx;
        getWasm()?.dispatchEvent?.(8, wasmTabIdx);
      }
      return { ok: true, id: 'RibbonSelectTab', message: `Tab: ${tab}` };
    });
    reg(['EditSnapToGrid'], () => this.runCommand('SnapToGrid'));
    reg(['GameSettingsOpen'], () => this.dispatchModal('GameSettingsOpen', 'game_settings'));
    reg(['MaterialManagerOpen', 'ObjectApplyMaterial'], () => {
      this.state.activeModal = 'material_manager';
      return this.dispatchVerb('MaterialManagerOpen', 71, 'Opened Material Manager');
    });
    reg(['MaterialGeneratorOpen', 'materialGeneratorAction'], () => {
      this.state.activeModal = 'material_generator';
      return this.dispatchVerb('MaterialGeneratorOpen', 72, 'Opened Material Generator');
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
    reg(['ObjectModelFromSelection'], () => this.runCommand('ModelFromSelection'));
    reg(['ObjectResetAppearance'], () => {
      const sel = this.getSelection();
      const wasm = getWasm();
      for (const s of sel) {
        const loc = this.localInstances.find((l) => l.id === s.id);
        if (loc) {
          loc.color = { r: 163, g: 162, b: 165 };
          loc.material = 'Plastic';
          loc.transparency = 0;
          loc.reflectance = 0;
        }
      }
      if (sel.length && wasm?.dispatchEvent) {
        wasm.dispatchEvent(28, 1);
        for (const s of sel) {
          wasm.dispatchEvent(19, s.id, 'color=163,162,165');
          wasm.dispatchEvent(19, s.id, 'material=Plastic');
          wasm.dispatchEvent(19, s.id, 'transparency=0');
          wasm.dispatchEvent(19, s.id, 'reflectance=0');
        }
        wasm.dispatchEvent(28, 0);
      }
      return { ok: true, id: 'ObjectResetAppearance', message: `Reset appearance on ${sel.length} object(s)` };
    });
    reg(['ObjectToggleAnchor'], () =>
      this.dispatchVerb('ObjectToggleAnchor', 35, 'Toggled Anchor on selection')
    );
    reg(['AnimationEditorOpen'], () => this.runCommand('AnimationEditor'));
    reg(['RigBuilderOpen'], () => this.runCommand('RigBuilder'));
    reg(['PluginsManage'], () => this.dispatchModal('PluginsManage', 'manage_plugins'));
    reg(['PluginsGetPlugins', 'PluginsStore', 'PluginsOpenFolder', 'PluginsStudioActivity'], () =>
      this.dispatchModal('PluginsStore', 'manage_plugins')
    );
    reg(['PluginsRunScript'], (args) => this.runCommand('ScriptRun', args));
    reg(['SettingsThemeToggle'], () => this.runCommand('SettingsTheme'));
    reg(['SettingsOpenBetaFeatures'], () =>
      this.dispatchModal('SettingsOpenBetaFeatures', 'beta_features')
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
      this.runCsgCommand('SolidModelUnion', 84, 'union', args, 'Union')
    );
    reg(['SolidModelNegate'], (args) =>
      this.runCsgCommand('SolidModelNegate', 86, 'negate', args, 'Negate')
    );
    reg(['SolidModelSeparate'], (args) =>
      this.runCsgCommand('SolidModelSeparate', 87, 'separate', args, 'Separate')
    );
    reg(['TestCleanup', 'testClearStatsAction'], () => {
      const rid = this.getActiveRccRoomId();
      if (rid) void this.cleanupRccRoom(rid);
      this.clearLogs();
      return { ok: true, id: 'TestCleanup', message: 'Cleared test output' };
    });
    reg(
      [
        'TestMicroProfiler',
        'TestPerformanceStats',
        'MicroprofilerToggleAction',
        'toggleMicroProfilerAction',
        'testNetworkStatsAction',
        'testSummaryStatsAction',
        'testPhysicsStatsAction',
        'testRenderStatsAction',
        'testStatsAction',
        'toggleSceneAnalysisAction',
      ],
      () => this.runCommand('TestStatistics')
    );
    reg(['TestStartServer'], () => this.runCommand('TestRunServer'));
    reg(['TestToggleMute', 'audioToggleAction'], () => {
      const next = !this.state.muted;
      this.state.muted = next;
      this.state.audioMuted = next;
      getWasm()?.dispatchEvent?.(9, 81);
      return { ok: true, id: 'TestToggleMute', message: `Audio muted: ${next}` };
    });
    reg(['TestUIEmulator'], () => {
      const next = !this.state.uiEmulator;
      this.state.uiEmulator = next;
      this.state.deviceEmulator = next;
      getWasm()?.dispatchEvent?.(9, 95);
      return { ok: true, id: 'TestUIEmulator', message: `UI Emulator: ${next}` };
    });
    reg(['ToolAlign'], () => this.runCommand('ObjectAlign'));
    reg(['ToolDistribute'], () => this.runCommand('ObjectDistribute'));
    reg(['TransformRotate90'], (args) => {
      const selIds = new Set(this.getSelection().map((s) => s.id));
      const selected = this.getScene().instances.filter((i) => selIds.has(i.id));
      const a = args && typeof args === 'object' ? (args as { axis?: string; degrees?: number }) : {};
      const axis = a.axis === 'X' || a.axis === 'Z' ? a.axis : 'Y';
      const deg = typeof a.degrees === 'number' && Number.isFinite(a.degrees) ? a.degrees : 90;
      const wasm = getWasm();
      if (selected.length && wasm?.dispatchEvent) {
        if (axis === 'Y' && deg === 90) {
          wasm.dispatchEvent(9, 56);
        } else if (axis === 'Y' && deg === -90) {
          wasm.dispatchEvent(9, 57);
        } else if (axis === 'Z' && deg === 90) {
          wasm.dispatchEvent(9, 58);
        } else if (axis === 'Z' && deg === -90) {
          wasm.dispatchEvent(9, 59);
        } else {
          if (selected.length > 1) wasm.dispatchEvent(28, 1);
          for (const inst of selected) {
            const rx = (inst.rotation?.x ?? 0) + (axis === 'X' ? deg : 0);
            const ry = (inst.rotation?.y ?? 0) + (axis === 'Y' ? deg : 0);
            const rz = (inst.rotation?.z ?? 0) + (axis === 'Z' ? deg : 0);
            wasm.dispatchEvent(19, inst.id, `rot=${rx.toFixed(2)},${ry.toFixed(2)},${rz.toFixed(2)}`);
          }
          if (selected.length > 1) wasm.dispatchEvent(28, 0);
        }
      }
      for (const inst of selected) {
        const loc = this.localInstances.find((l) => l.id === inst.id);
        if (loc) {
          const rx = (loc.rotation?.x ?? 0) + (axis === 'X' ? deg : 0);
          const ry = (loc.rotation?.y ?? 0) + (axis === 'Y' ? deg : 0);
          const rz = (loc.rotation?.z ?? 0) + (axis === 'Z' ? deg : 0);
          loc.rotation = { x: rx, y: ry, z: rz };
        }
      }
      return { ok: true, id: 'TransformRotate90', message: `Rotated ${selected.length} object(s) ${deg} deg on ${axis}` };
    });
    reg(['RotateSelectedCCW', 'TransformRotateNeg90'], () =>
      this.runCommand('TransformRotate90', { axis: 'Y', degrees: -90 })
    );
    reg(['TiltSelectedCW', 'TransformTilt90'], () =>
      this.runCommand('TransformRotate90', { axis: 'Z', degrees: 90 })
    );
    reg(['TiltSelectedCCW', 'TransformTiltNeg90'], () =>
      this.runCommand('TransformRotate90', { axis: 'Z', degrees: -90 })
    );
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
        const key =
          typeof args === 'string'
            ? args
            : args && typeof args === 'object' && 'key' in args
              ? String((args as { key: unknown }).key)
              : 'bloom';
        if (typeof l[key] === 'boolean') {
          l[key] = !l[key];
        } else {
          l[key] = true;
        }
        return { ok: true, id: 'ViewAdvancedToggle', message: `Toggled ${key}: ${String(l[key])}` };
      }
    );
    reg(['ViewCameraExplorer'], () => this.runCommand('CameraExplorer'));
    reg(['ViewCameraFocus', 'ViewCameraFrameAll'], () => this.runCommand('CameraFocus'));
    reg(['ViewCameraOrbit'], () => this.runCommand('CameraOrbit'));
    reg(['ViewCameraPan'], () => this.runCommand('CameraPan'));
    reg(['ViewFullScreen', 'actionFullScreen'], () => {
      getWasm()?.dispatchEvent?.(9, 102);
      if (typeof document === 'undefined') {
        this.state.fullScreen = !this.state.fullScreen;
        return { ok: true, id: 'ViewFullScreen', message: `Fullscreen: ${Boolean(this.state.fullScreen)}` };
      }
      const entering = !document.fullscreenElement;
      if (entering) {
        void document.documentElement.requestFullscreen?.();
      } else {
        void document.exitFullscreen?.();
      }
      this.state.fullScreen = entering;
      return { ok: true, id: 'ViewFullScreen', message: entering ? 'Entered fullscreen' : 'Exited fullscreen' };
    });
    reg(['ViewScriptAnalysis', 'toggleScriptAnalysisAction'], () => this.toggleDock('scriptAnalysis'));
    reg(['ViewShowGrid', 'toggle3DGridAction', 'toggleShowGridAction', 'uiToggleGridAction'], () => {
      const next = this.state.showGrid === false ? true : false;
      this.state.showGrid = next;
      getWasm()?.dispatchEvent?.(9, 46);
      return { ok: true, id: 'ViewShowGrid', message: `Grid: ${next}` };
    });
    reg(['gridSizeToTwoAction'], () => {
      this.state.gridSize = 2;
      getWasm()?.dispatchEvent?.(9, 48);
      return { ok: true, id: 'gridSizeToTwoAction', message: 'Move grid: 2' };
    });
    reg(['gridSizeToFourAction'], () => {
      this.state.gridSize = 4;
      getWasm()?.dispatchEvent?.(9, 49);
      return { ok: true, id: 'gridSizeToFourAction', message: 'Move grid: 4' };
    });
    reg(['gridSizeToSixteenAction'], () => {
      this.state.gridSize = 16;
      getWasm()?.dispatchEvent?.(9, 50);
      return { ok: true, id: 'gridSizeToSixteenAction', message: 'Move grid: 16' };
    });
    reg(['viewSelectorAction', 'toggleViewSelectorAction'], () => {
      const next = this.state.viewSelector === false ? true : false;
      this.state.viewSelector = next;
      this.state.showViewSelector = next;
      getWasm()?.dispatchEvent?.(9, 82);
      return { ok: true, id: 'viewSelectorAction', message: `View Selector: ${next}` };
    });
    reg(['toggleGridMaterialAction'], () => {
      const next = !this.state.gridMaterial;
      this.state.gridMaterial = next;
      getWasm()?.dispatchEvent?.(9, 53);
      return { ok: true, id: 'toggleGridMaterialAction', message: `Grid Material: ${next}` };
    });
    reg(['toggleUIVisibilityAction', 'uiToggleVisibilityAction'], () => {
      const next = this.state.uiVisibility === false ? true : false;
      this.state.uiVisibility = next;
      this.vizModes.setMode('GUI', next);
      getWasm()?.dispatchEvent?.(9, 52);
      return { ok: true, id: 'toggleUIVisibilityAction', message: `UI Visibility: ${next}` };
    });
    reg(['toggleUIMenuAction'], () => {
      if (getWasm()?.dispatchEvent) {
        return this.dispatchVerb('toggleUIMenuAction', 94, 'Inserted UI element');
      }
      const sel = this.getSelection()[0];
      const isGuiContainer =
        sel &&
        (sel.className === 'ScreenGui' ||
          sel.className === 'Frame' ||
          sel.className === 'ScrollingFrame' ||
          sel.className === 'CanvasGroup');
      return this.insertInstance(isGuiContainer ? 'Frame' : 'ScreenGui');
    });
    reg(['showWeldsAction'], () => {
      const next = !this.state.showWelds;
      this.state.showWelds = next;
      getWasm()?.dispatchEvent?.(9, 44);
      return { ok: true, id: 'showWeldsAction', message: `Show Welds: ${next}` };
    });
    reg(['showConstraintDetailsAction'], () => {
      const next = !this.state.showConstraintDetails;
      this.state.showConstraintDetails = next;
      getWasm()?.dispatchEvent?.(9, 45);
      return {
        ok: true,
        id: 'showConstraintDetailsAction',
        message: `Show Constraint Details: ${next}`,
      };
    });
    reg(['screenShotAction', 'takeScreenShotAction'], () => {
      getWasm()?.dispatchEvent?.(9, 103);
      return {
        ok: true,
        id: 'screenShotAction',
        message: 'Captured viewport screenshot',
      };
    });
    reg(['DEPRECATED_toggleBoundingBoxVisibilityAction', 'toggleBoundingBoxesAction', 'physicsBoundingBoxesAction'], () => {
      const next = !this.state.showBoundingBox;
      this.state.showBoundingBox = next;
      this.state.showBoundingBoxes = next;
      this.state.boundingBoxes = next;
      getWasm()?.dispatchEvent?.(9, 54);
      return { ok: true, id: 'showBoundingBox', message: `Bounding boxes: ${next}` };
    });
    reg(['constraintDrawOnTopAction'], () => {
      const next = !this.state.constraintDrawOnTop;
      this.state.constraintDrawOnTop = next;
      getWasm()?.dispatchEvent?.(9, 80);
      return { ok: true, id: 'constraintDrawOnTopAction', message: `Constraint draw on top: ${next}` };
    });
    reg(['constraintGizmoScaleAction'], (args) => {
      const n = Number(args);
      if (Number.isFinite(n) && n > 0) {
        this.state.constraintGizmoScale = n;
        getWasm()?.dispatchEvent?.(22, 0, `constraintGizmoScale=${n}`);
        return { ok: true, id: 'constraintGizmoScaleAction', message: `Constraint gizmo scale: ${n}` };
      }
      getWasm()?.dispatchEvent?.(9, 92);
      return { ok: true, id: 'constraintGizmoScaleAction', message: 'Cycled constraint gizmo scale' };
    });
    reg(['ViewWireframe'], () => {
      const next = !this.state.wireframe;
      this.state.wireframe = next;
      this.state.wireframeRendering = next;
      this.vizModes.setMode('Wireframe', next);
      getWasm()?.dispatchEvent?.(9, 51);
      return { ok: true, id: 'ViewWireframe', message: `Wireframe: ${next}` };
    });

    // Exact studio-menus.ts command id coverage
    reg(['alignToolAction'], () => {
      this.state.activeModal = 'align_tool';
      return this.dispatchVerb('alignToolAction', 67, 'Opened align_tool');
    });
    reg(['alignLeftAction', 'uiAlignLeftAction'], () => this.applyAlign('X', 'Min', 'alignLeftAction'));
    reg(['alignRightAction', 'uiAlignRightAction'], () => this.applyAlign('X', 'Max', 'alignRightAction'));
    reg(['alignTopAction', 'uiAlignTopAction'], () => this.applyAlign('Y', 'Max', 'alignTopAction'));
    reg(['alignBottomAction', 'uiAlignBottomAction'], () => this.applyAlign('Y', 'Min', 'alignBottomAction'));
    reg(['alignCenterAction', 'uiAlignCenterAction', 'uiAlignMiddleAction'], () =>
      this.applyAlign('X', 'Center', 'alignCenterAction')
    );
    reg(['distributeHorizontalAction', 'uiDistributeHorizontalAction'], () =>
      this.applyDistribute('X', 'distributeHorizontalAction')
    );
    reg(['distributeVerticalAction', 'uiDistributeVerticalAction'], () =>
      this.applyDistribute('Y', 'distributeVerticalAction')
    );
    reg(['distributeDepthAction'], () => this.applyDistribute('Z', 'distributeDepthAction'));
    reg(['uiSizeToFitAction'], () => ({
      ok: true,
      id: 'uiSizeToFitAction',
      message: 'Sized UI selection to fit',
    }));
    reg(['cameraSpeedAction'], (args) => {
      const raw =
        args && typeof args === 'object' && 'speed' in args
          ? Number((args as { speed: unknown }).speed)
          : Number(args);
      const val = Number.isFinite(raw) && raw > 0 ? raw : 1.5;
      this.state.cameraSpeed = val;
      getWasm()?.dispatchEvent?.(22, 0, `cameraSpeed=${val}`);
      return { ok: true, id: 'cameraSpeedAction', message: `Camera speed: ${val}` };
    });
    reg(['clearSelectionAction'], () => this.runCommand('EditDeselect'));
    reg(['invertSelectionAction'], () => this.runCommand('EditInvertSelection'));
    reg(['commentSelectionAction', 'TOGGLECOMMENT_ScriptingCmd', 'scriptMenuCommentSelectionAction'], () =>
      this.runCommand('ScriptToggleComment')
    );
    reg(['insertCommentAction'], () => this.runCommand('ScriptInsertComment'));
    reg(['findAction', 'scriptMenuFindAction'], () => this.runCommand('ScriptFind'));
    reg(
      ['findReplaceAction', 'toggleFindReplaceAllWidgetAction', 'toggleFindReplaceWidgetAction', 'findInScriptsAction', 'scriptMenuReplaceAction'],
      () => this.runCommand('ScriptFindAll')
    );
    reg(['goToLineAction', 'scriptMenuGoToLineAction', 'scriptNavigateBackAction', 'scriptNavigateForwardAction'], (args) => ({
      ok: true,
      id: 'ScriptNavigation',
      message: args ? `Script navigate (${String(args)})` : 'Script navigation dispatched',
    }));
    reg(['formatDocumentAction', 'FORMATALL_ScriptingCmd', 'FORMATSEL_ScriptingCmd', 'scriptMenuFormatDocumentAction'], () =>
      this.runCommand('ScriptFormatDocument')
    );
    reg(
      [
        'INDENT_ScriptingCmd',
        'UNINDENT_ScriptingCmd',
        'scriptMenuIndentSelectionAction',
        'scriptMenuOutdentSelectionAction',
        'FOLDALL_ScriptingCmd',
        'UNFOLDALL_ScriptingCmd',
      ],
      (args) => ({
        ok: true,
        id: 'ScriptAction',
        message: args ? String(args) : 'Script editor command dispatched',
      })
    );
    reg(
      [
        'diffMenuCloseDiffAction',
        'diffMenuNextChangeAction',
        'diffMenuPrevChangeAction',
        'diffMenuToggleSideBySideAction',
        'diffMenuToggleWhitespaceAction',
        'diffMenuToggleWordWrapAction',
      ],
      (args) => ({
        ok: true,
        id: 'DiffAction',
        message: args ? String(args) : 'Diff viewer action dispatched',
      })
    );
    reg(['executeScriptAction'], (args) => {
      const src = typeof args === 'string' ? args : '';
      if (src.trim()) return this.runCommand('ScriptRun', src);
      return this.dispatchVerb('executeScriptAction', 74, 'Executed script action');
    });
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
    reg(['resetPivotAction', 'clearPivotAction', 'togglePivotSnapAction', 'snapPivotToGeometryAction'], () => {
      getWasm()?.dispatchEvent?.(9, 78);
      const sel = this.getSelection();
      for (const s of sel) {
        const loc = this.localInstances.find((l) => l.id === s.id);
        if (loc) loc.pivotOffset = { x: 0, y: 0, z: 0 };
      }
      return {
        ok: true,
        id: 'PivotReset',
        message: 'Updated pivot',
      };
    });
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
        const wasm = getWasm();
        const obj = args as Record<string, unknown>;
        if (typeof obj.key === 'string' && 'value' in obj) {
          gs[obj.key] = obj.value;
          wasm?.dispatchEvent?.(23, 0, `${obj.key}=${String(obj.value ?? '')}`);
        } else {
          for (const [k, v] of Object.entries(obj)) {
            if (k === 'tab') continue;
            gs[k] = v;
            wasm?.dispatchEvent?.(23, 0, `${k}=${String(v ?? '')}`);
          }
        }
        this.state.gameSettings = gs;
      }
      return { ok: true, id: 'setGameSettingAction', message: 'Updated game setting' };
    });
    reg(['setMoveGridAction', 'setDragGridIncrementAction'], (args) => {
      const raw =
        args && typeof args === 'object' && 'studs' in args
          ? Number((args as { studs: unknown }).studs)
          : Number(args);
      const val = Number.isFinite(raw) && raw > 0 ? raw : 1;
      this.state.gridSize = val;
      getWasm()?.dispatchEvent?.(22, 0, `moveIncrement=${val}`);
      return { ok: true, id: 'setMoveGridAction', message: `Move grid: ${val}` };
    });
    reg(['setRotateGridAction', 'setRotateIncrementAction'], (args) => {
      const raw =
        args && typeof args === 'object' && 'degrees' in args
          ? Number((args as { degrees: unknown }).degrees)
          : Number(args);
      const val = Number.isFinite(raw) && raw > 0 ? raw : 15;
      this.state.rotateSnap = val;
      getWasm()?.dispatchEvent?.(22, 0, `rotateIncrement=${val}`);
      return { ok: true, id: 'setRotateGridAction', message: `Rotate snap: ${val}` };
    });
    reg(['cycleMoveIncrementAction'], () => {
      if (getWasm()?.dispatchEvent) {
        return this.dispatchVerb('cycleMoveIncrementAction', 89, 'Cycled move increment');
      }
      const cur = Number(this.state.gridSize ?? 1);
      const next = cur < 0.35 ? 0.5 : cur < 0.75 ? 1 : cur < 1.5 ? 2 : cur < 3 ? 4 : 0.25;
      this.state.gridSize = next;
      return { ok: true, id: 'cycleMoveIncrementAction', message: `Move grid: ${next}` };
    });
    reg(['cycleRotateIncrementAction'], () => {
      if (getWasm()?.dispatchEvent) {
        return this.dispatchVerb('cycleRotateIncrementAction', 88, 'Cycled rotate increment');
      }
      const cur = Number(this.state.rotateSnap ?? 45);
      const next = cur < 20 ? 30 : cur < 40 ? 45 : cur < 70 ? 90 : 15;
      this.state.rotateSnap = next;
      return { ok: true, id: 'cycleRotateIncrementAction', message: `Rotate snap: ${next}` };
    });
    reg(['ModelGetBoundingBox', 'GetBoundingBox', 'getBoundingBoxAction'], () => {
      if (getWasm()?.dispatchEvent) {
        return this.dispatchVerb('GetBoundingBox', 79, 'Computed selection bounding box');
      }
      const selIds = new Set(this.getSelection().map((s) => s.id));
      const sel = this.getScene().instances.filter((i) => selIds.has(i.id));
      if (sel.length === 0) {
        return { ok: false, id: 'GetBoundingBox', message: 'Nothing selected' };
      }
      let minx = Infinity, miny = Infinity, minz = Infinity;
      let maxx = -Infinity, maxy = -Infinity, maxz = -Infinity;
      for (const p of sel) {
        const hx = p.size.x * 0.5, hy = p.size.y * 0.5, hz = p.size.z * 0.5;
        minx = Math.min(minx, p.cf.x - hx);
        maxx = Math.max(maxx, p.cf.x + hx);
        miny = Math.min(miny, p.cf.y - hy);
        maxy = Math.max(maxy, p.cf.y + hy);
        minz = Math.min(minz, p.cf.z - hz);
        maxz = Math.max(maxz, p.cf.z + hz);
      }
      const cx = ((minx + maxx) * 0.5).toFixed(2);
      const cy = ((miny + maxy) * 0.5).toFixed(2);
      const cz = ((minz + maxz) * 0.5).toFixed(2);
      const sx = (maxx - minx).toFixed(2);
      const sy = (maxy - miny).toFixed(2);
      const sz = (maxz - minz).toFixed(2);
      return { ok: true, id: 'GetBoundingBox', message: `[BoundingBox] center=(${cx}, ${cy}, ${cz}) size=(${sx}, ${sy}, ${sz})` };
    });
    reg(['ToggleGlobalWind'], () => {
      const next = !this.state.showGlobalWind;
      this.state.showGlobalWind = next;
      getWasm()?.dispatchEvent?.(9, 97);
      return { ok: true, id: 'ToggleGlobalWind', message: `Global wind: ${next}` };
    });
    reg(['SetStudioSetting'], (args) => {
      if (!args || typeof args !== 'object') {
        return { ok: false, id: 'SetStudioSetting', message: 'Missing setting payload' };
      }
      const a = args as { key?: unknown; value?: unknown };
      const key = typeof a.key === 'string' ? a.key.trim() : '';
      if (!key) return { ok: false, id: 'SetStudioSetting', message: 'Missing setting key' };
      getWasm()?.dispatchEvent?.(22, 0, `${key}=${String(a.value ?? '')}`);
      return { ok: true, id: 'SetStudioSetting', message: `Set ${key} = ${String(a.value ?? '')}` };
    });
    reg(['ToggleBetaFeature'], (args) => {
      const key =
        typeof args === 'string'
          ? args.trim()
          : args && typeof args === 'object' && 'key' in args
            ? String((args as { key: unknown }).key || '').trim()
            : '';
      if (!key) return { ok: false, id: 'ToggleBetaFeature', message: 'Missing beta feature key' };
      const enabled =
        args && typeof args === 'object' && 'enabled' in args
          ? Boolean((args as { enabled: unknown }).enabled)
          : undefined;
      getWasm()?.dispatchEvent?.(22, 0, enabled === undefined ? key : `${key}=${enabled ? '1' : '0'}`);
      return { ok: true, id: 'ToggleBetaFeature', message: `Beta feature ${key} updated` };
    });
    reg(['TogglePlugin'], (args) => {
      const id =
        typeof args === 'string'
          ? args.trim()
          : args && typeof args === 'object' && 'id' in args
            ? String((args as { id: unknown }).id || '').trim()
            : '';
      if (!id) return { ok: false, id: 'TogglePlugin', message: 'Missing plugin id' };
      const enabled =
        args && typeof args === 'object' && 'enabled' in args
          ? Boolean((args as { enabled: unknown }).enabled)
          : undefined;
      getWasm()?.dispatchEvent?.(22, 0, enabled === undefined ? id : `${id}=${enabled ? '1' : '0'}`);
      return { ok: true, id: 'TogglePlugin', message: `Plugin ${id} updated` };
    });
    reg(['SetCustomShortcut'], (args) => {
      if (!args || typeof args !== 'object') {
        return { ok: false, id: 'SetCustomShortcut', message: 'Missing shortcut payload' };
      }
      const a = args as { action?: unknown; chord?: unknown; resetAll?: unknown };
      if (a.resetAll) {
        getWasm()?.dispatchEvent?.(22, 0, 'shortcut:reset_all=1');
        return { ok: true, id: 'SetCustomShortcut', message: 'Reset all custom shortcuts' };
      }
      const action = typeof a.action === 'string' ? a.action.trim() : '';
      if (!action) return { ok: false, id: 'SetCustomShortcut', message: 'Missing shortcut action' };
      const chord = typeof a.chord === 'string' ? a.chord.trim() : '';
      getWasm()?.dispatchEvent?.(22, 0, `shortcut:${action}=${chord}`);
      return {
        ok: true,
        id: 'SetCustomShortcut',
        message: chord ? `Bound ${action} to ${chord}` : `Cleared shortcut for ${action}`,
      };
    });
    reg(['TogglePivotIndicator', 'togglePivotIndicatorAction'], () => {
      const next = this.state.showPivotIndicator === false ? true : false;
      this.state.showPivotIndicator = next;
      getWasm()?.dispatchEvent?.(9, 77);
      return { ok: true, id: 'TogglePivotIndicator', message: `Pivot indicator: ${next}` };
    });
    reg(['ToolEditPivot'], () => {
      getWasm()?.dispatchEvent?.(9, 83);
      this.state.gizmoTool = 'transform';
      this.state.showPivotIndicator = true;
      return { ok: true, id: 'ToolEditPivot', message: 'Toggled Edit Pivot mode' };
    });
    reg(['ToggleShowHover'], () => {
      const next = this.state.showHover === false ? true : false;
      this.state.showHover = next;
      return { ok: true, id: 'ToggleShowHover', message: `Show hover: ${next}` };
    });
    reg(['ToggleLocalSpace', 'toggleLocalSpaceAction', 'draggerMode'], () => {
      const next = !this.state.localSpace;
      this.state.localSpace = next;
      return { ok: true, id: 'ToggleLocalSpace', message: `Gizmo space: ${next ? 'Local' : 'World'}` };
    });
    reg(['adaptiveAnimationSupportAction'], () => {
      const next = !this.state.adaptiveAnimationSupport;
      this.state.adaptiveAnimationSupport = next;
      return { ok: true, id: 'adaptiveAnimationSupportAction', message: `Adaptive Animation: ${next}` };
    });
    reg(['ObjectTagAdd'], (args) => {
      const tag =
        typeof args === 'string'
          ? args.trim()
          : args && typeof args === 'object' && 'tag' in args
            ? String((args as { tag: unknown }).tag || '').trim()
            : '';
      const sel = this.getSelection();
      if (!tag || sel.length === 0) {
        return { ok: false, id: 'ObjectTagAdd', message: 'Provide a tag and select at least 1 instance' };
      }
      let added = 0;
      for (const s of sel) {
        if (this.tagEditor.addTag(String(s.id), tag)) added++;
      }
      return { ok: true, id: 'ObjectTagAdd', message: `Added tag "${tag}" to ${added} instance(s)` };
    });
    reg(['ObjectTagRemove'], (args) => {
      const tag =
        typeof args === 'string'
          ? args.trim()
          : args && typeof args === 'object' && 'tag' in args
            ? String((args as { tag: unknown }).tag || '').trim()
            : '';
      const sel = this.getSelection();
      if (!tag || sel.length === 0) {
        return { ok: false, id: 'ObjectTagRemove', message: 'Provide a tag and select at least 1 instance' };
      }
      let removed = 0;
      for (const s of sel) {
        if (this.tagEditor.removeTag(String(s.id), tag)) removed++;
      }
      return { ok: true, id: 'ObjectTagRemove', message: `Removed tag "${tag}" from ${removed} instance(s)` };
    });
    reg(['ObjectTagToggle'], (args) => {
      const tag =
        typeof args === 'string'
          ? args.trim()
          : args && typeof args === 'object' && 'tag' in args
            ? String((args as { tag: unknown }).tag || '').trim()
            : '';
      const sel = this.getSelection();
      if (!tag || sel.length === 0) {
        return { ok: false, id: 'ObjectTagToggle', message: 'Provide a tag and select at least 1 instance' };
      }
      const allHave = sel.every((s) => this.tagEditor.getTags(String(s.id)).includes(tag));
      for (const s of sel) {
        if (allHave) this.tagEditor.removeTag(String(s.id), tag);
        else this.tagEditor.addTag(String(s.id), tag);
      }
      return {
        ok: true,
        id: 'ObjectTagToggle',
        message: `${allHave ? 'Removed' : 'Added'} tag "${tag}" on ${sel.length} instance(s)`,
      };
    });
    reg(['VisualizationModeToggle'], (args) => {
      const modeId =
        typeof args === 'string'
          ? args.trim()
          : args && typeof args === 'object' && 'id' in args
            ? String((args as { id: unknown }).id || '').trim()
            : '';
      if (!modeId) return { ok: false, id: 'VisualizationModeToggle', message: 'Missing visualization mode id' };
      const enabled = this.vizModes.toggleMode(modeId);
      return { ok: true, id: 'VisualizationModeToggle', message: `${modeId}: ${enabled}`, value: enabled };
    });
    reg(['AnnotationCreate'], (args) => {
      const a = args && typeof args === 'object' ? (args as Record<string, unknown>) : {};
      const sel = this.getSelection();
      const selInst = sel.length ? this.getScene().instances.find((i) => i.id === sel[0].id) : undefined;
      const pos = this.parseVec3Arg(a.position) ?? (selInst ? { ...selInst.cf } : { x: 0, y: 4, z: 0 });
      const title = typeof a.title === 'string' && a.title.trim() ? a.title.trim() : 'Annotation';
      const body = typeof a.body === 'string' ? a.body : typeof args === 'string' ? args : '';
      const author = typeof a.author === 'string' && a.author.trim() ? a.author.trim() : 'Developer';
      const created = this.annotations.createAnnotation({
        title,
        body,
        author,
        position: [pos.x, pos.y, pos.z],
        instanceId: selInst ? String(selInst.id) : undefined,
      });
      return { ok: true, id: 'AnnotationCreate', message: `Created annotation "${created.title}"`, value: created };
    });
    reg(['setPropertyAction'], (args) => {
      const sel = this.getSelection();
      if (args && typeof args === 'object') {
        const a = args as { id?: unknown; property?: unknown; name?: unknown; value?: unknown };
        const propName =
          typeof a.property === 'string' && a.property
            ? a.property
            : typeof a.name === 'string' && a.name
              ? a.name
              : '';
        const explicitId = typeof a.id === 'number' && a.id > 0 ? a.id : 0;
        const targetIds = explicitId ? [explicitId] : sel.map((s) => s.id);
        if (targetIds.length && propName) {
          const low = propName.toLowerCase();
          for (const tid of targetIds) {
            const loc = this.localInstances.find((l) => l.id === tid);
            if (!loc) continue;
            if (low === 'name') loc.name = String(a.value ?? '');
            else if (low === 'material') loc.material = String(a.value ?? 'Plastic');
            else if (low === 'transparency') loc.transparency = Math.max(0, Math.min(1, Number(a.value) || 0));
            else if (low === 'reflectance') loc.reflectance = Math.max(0, Math.min(1, Number(a.value) || 0));
            else if (low === 'anchored') loc.anchored = Boolean(a.value && a.value !== '0' && a.value !== 'false');
            else if (low === 'cancollide') loc.canCollide = Boolean(a.value && a.value !== '0' && a.value !== 'false');
            else if (low === 'cantouch') loc.canTouch = Boolean(a.value && a.value !== '0' && a.value !== 'false');
            else if (low === 'canquery') loc.canQuery = Boolean(a.value && a.value !== '0' && a.value !== 'false');
            else if (low === 'locked') loc.locked = Boolean(a.value && a.value !== '0' && a.value !== 'false');
            else if (low === 'massless') loc.massless = Boolean(a.value && a.value !== '0' && a.value !== 'false');
            else if (low === 'castshadow') loc.castShadow = Boolean(a.value && a.value !== '0' && a.value !== 'false');
            else if (low === 'archivable') loc.archivable = Boolean(a.value && a.value !== '0' && a.value !== 'false');
            else if (low === 'shape') loc.shape = String(a.value ?? 'Block');
            else if (low === 'collisiongroup') loc.collisionGroup = String(a.value ?? 'Default');
            else if (low === 'topsurface') loc.topSurface = String(a.value ?? 'Smooth');
            else if (low === 'bottomsurface') loc.bottomSurface = String(a.value ?? 'Smooth');
            else if (low === 'frontsurface') loc.frontSurface = String(a.value ?? 'Smooth');
            else if (low === 'backsurface') loc.backSurface = String(a.value ?? 'Smooth');
            else if (low === 'leftsurface') loc.leftSurface = String(a.value ?? 'Smooth');
            else if (low === 'rightsurface') loc.rightSurface = String(a.value ?? 'Smooth');
            else if (low === 'tags') loc.tags = String(a.value ?? '').trim();
            else if (low === 'addtag') {
              const t = String(a.value ?? '').trim();
              if (t) {
                const list = (loc.tags || '').split(',').map((x) => x.trim()).filter(Boolean);
                if (!list.includes(t)) list.push(t);
                loc.tags = list.join(',');
              }
            } else if (low === 'removetag') {
              const t = String(a.value ?? '').trim();
              if (t) {
                loc.tags = (loc.tags || '')
                  .split(',')
                  .map((x) => x.trim())
                  .filter((x) => x && x !== t)
                  .join(',');
              }
            }
            else if (low === 'materialvariant') loc.materialVariant = String(a.value ?? '');
            else if (low === 'parent') {
              const pid = Number(a.value);
              if (Number.isFinite(pid) && pid >= 0 && pid !== loc.id) {
                loc.parentId = pid || undefined;
              }
            }
          }
          const wasm = getWasm();
          if (wasm?.dispatchEvent) {
            if (targetIds.length > 1) wasm.dispatchEvent(28, 1);
            for (const tid of targetIds) {
              wasm.dispatchEvent(19, tid, `${propName}=${String(a.value ?? '')}`);
            }
            if (targetIds.length > 1) wasm.dispatchEvent(28, 0);
          }
          if (this.state.playState !== 'stopped') {
            const rid = this.getActiveRccRoomId();
            if (rid) {
              for (const tid of targetIds) {
                void this.upsertRccInstance({ id: tid, [propName]: a.value }, rid);
              }
            }
          }
        }
        return {
          ok: true,
          id: 'setPropertyAction',
          message: `Set ${propName || 'property'} = ${String(a.value ?? '')}`,
        };
      }
      return { ok: true, id: 'setPropertyAction', message: 'Updated property' };
    });
    reg(['setTransparencyAction'], (args) => {
      const raw =
        args && typeof args === 'object' && 'transparency' in args
          ? Number((args as { transparency: unknown }).transparency)
          : Number(args ?? 0);
      const val = Number.isFinite(raw) ? raw : 0;
      return this.runCommand('setPropertyAction', { property: 'transparency', value: val });
    });
    reg(['simulationPlayFromCameraAction'], () => this.runCommand('TestPlay'));
    reg(['snapToGridAction'], () => this.runCommand('SnapToGrid'));
    reg(['toggleBookmarkAction'], () => this.runCommand('ObjectBookmark'));

    // Window menu SystemMenu.xml dock & tool toggles
    const windowDockActions: Array<[string, string]> = [
      ['toggleGlobalWindControlDockAction', 'globalWind'],
      ['togglePlaceVersionHistoryAction', 'placeVersionHistory'],
      ['toggleAssistantDockAction', 'assistant'],
      ['assistantAction', 'assistant'],
      ['notificationsAction', 'notifications'],
      ['packageManagerAction', 'packageManager'],
      ['toggleTerrainToolsDockAliasAction', 'terrain'],
      ['toggleStudioActivityFeedAction', 'activityFeed'],
      ['terrainPaletteEditorAction', 'terrainPalette'],
      ['textureGeneratorAction', 'textureGenerator'],
      ['toggleAudioActivityMonitorAction', 'audioActivityMonitor'],
      ['layeredClothingEditorAction', 'layeredClothingEditor'],
      ['avatarPreviewerAction', 'avatarPreviewer'],
      ['toggleStudioAnnotationsAction', 'annotations'],
      ['toggleLiveCollaboratorsAction', 'liveCollaborators'],
      ['breakpointsDockWidgetActionV2', 'breakpoints'],
      ['toggleBreakpointsAction', 'breakpoints'],
      ['callStackDockWidgetActionV2', 'callStack'],
      ['toggleCallStackAction', 'callStack'],
      ['watchDockWidgetActionV2', 'watch'],
      ['toggleWatchAction', 'watch'],
      ['toggleStudioInternalDebuggerDockAction', 'internalDebugger'],
      ['remoteDebugDockWidgetAction', 'remoteDebug'],
      ['toggleInputActionManagerDockAction', 'inputActionManager'],
      ['toggleLocalizationToolsAction', 'localizationTools'],
      ['toggleDiagnosticsDockAction', 'diagnostics'],
      ['toggleCollectionDebugger', 'collectionDebugger'],
      ['toggleDraftsDockAction', 'drafts'],
      ['objectBrowserAction', 'objectBrowser'],
      ['toggleScriptPerformanceDockAction', 'scriptPerformance'],
      ['togglePerformanceAction', 'scriptPerformance'],
      ['toggleTagEditorDockAction', 'tagEditor'],
      ['toggleTaskSchedulerDockAction', 'taskScheduler'],
      ['toggleInspectorAction', 'inspector'],
      ['toggleStorybookAction', 'storybook'],
      ['toggleUserInputPlaybackAction', 'userInputPlayback'],
      ['toggleChatDockAction', 'chat'],
      ['toggleCodeSnippetsDockAction', 'codeSnippets'],
      ['toggleScriptRecoveryDockAction', 'scriptRecovery'],
      ['toggleTeamCreateDockAction', 'teamCreate'],
      ['toggleVideoRecordAction', 'videoRecorder'],
      ['styleEditorAction', 'styleEditor'],
      ['avatarSetupAction', 'avatarSetup'],
      ['animationGraphEditorAction', 'animationGraphEditor'],
      ['r15migratorAction', 'r15Migrator'],
      ['robloxClassicAction', 'robloxClassic'],
    ];
    for (const [actionId, dockKey] of windowDockActions) {
      if (actionId === 'toggleStudioAnnotationsAction') {
        this.registerCommand(actionId, () => {
          const res = this.toggleDock(dockKey);
          const docks = this.state.docks as Record<string, boolean>;
          this.vizModes.setMode('PlaceAnnotations', Boolean(docks[dockKey]));
          return res;
        });
      } else if (actionId === 'toggleGlobalWindControlDockAction') {
        this.registerCommand(actionId, () => {
          const res = this.toggleDock(dockKey);
          const docks = this.state.docks as Record<string, boolean>;
          this.state.showGlobalWind = Boolean(docks[dockKey]);
          getWasm()?.dispatchEvent?.(9, 97);
          return res;
        });
      } else {
        this.registerCommand(actionId, () => this.toggleDock(dockKey));
      }
    }

    // Context-menu commands from studio-menus.ts (Output, Command Bar, Script Editor, Doc Tabs, Properties)
    reg(['clearCommandBarAction'], () => {
      this.state.commandBarText = '';
      return { ok: true, id: 'clearCommandBarAction', message: 'Cleared command bar' };
    });
    reg(['clearOutputAction'], () => {
      getWasm()?.dispatchEvent?.(9, 69);
      const rid = this.getActiveRccRoomId();
      if (rid) void this.clearRccConsole(rid);
      this.clearLogs();
      return { ok: true, id: 'clearOutputAction', message: 'Cleared output' };
    });
    reg(['outputCopyAction'], () => {
      const text = this.logs.map((l) => formatOutputLine(l.message, l.ts)).join('\n');
      return { ok: true, id: 'outputCopyAction', message: `Copied ${this.logs.length} output line(s)`, value: text };
    });
    reg(['outputSelectAllAction'], () => ({
      ok: true,
      id: 'outputSelectAllAction',
      message: `Selected ${this.logs.length} output line(s)`,
    }));
    reg(['outputToggleContextAction'], () => {
      const next = !this.state.showOutputContext;
      this.state.showOutputContext = next;
      this.state.outputShowContext = next;
      return {
        ok: true,
        id: 'outputToggleContextAction',
        message: `Output context: ${next}`,
      };
    });
    reg(['outputToggleTimestampAction'], () => {
      const next = !this.state.showOutputTimestamps;
      this.state.showOutputTimestamps = next;
      this.state.outputShowTimestamp = next;
      getWasm()?.dispatchEvent?.(22, 0, `showOutputTimestamps=${next ? 'true' : 'false'}`);
      return { ok: true, id: 'outputToggleTimestampAction', message: `Output timestamps: ${next}` };
    });
    reg(['outputToggleWordWrapAction'], () => {
      const next = !this.state.outputWordWrap;
      this.state.outputWordWrap = next;
      this.state.wordWrap = next;
      return {
        ok: true,
        id: 'outputToggleWordWrapAction',
        message: `Output word wrap: ${next}`,
      };
    });
    reg(['closeTabAction'], (args) => {
      const tabId =
        typeof args === 'string'
          ? args
          : args && typeof args === 'object' && 'tabId' in args
            ? String((args as { tabId: unknown }).tabId)
            : '';
      if (tabId) getWasm()?.closeDocumentTab?.(tabId);
      return { ok: true, id: 'closeTabAction', message: tabId ? `Closed tab ${tabId}` : 'Closed active tab' };
    });
    reg(['closeOtherTabsAction', 'closeTabsToRightAction', 'closeAllTabsAction'], (args) => ({
      ok: true,
      id: 'CloseTabs',
      message: args ? `Closed tabs (${String(args)})` : 'Closed document tabs',
    }));
    reg(['copyTabPathAction'], (args) => {
      const path =
        typeof args === 'string'
          ? args
          : args && typeof args === 'object' && 'path' in args
            ? String((args as { path: unknown }).path)
            : String(this.state.activeScriptPath || '');
      return { ok: true, id: 'copyTabPathAction', message: path ? `Copied path ${path}` : 'Copied tab path', value: path };
    });
    reg(['collapseAllFoldsAction'], () => this.runCommand('FOLDALL_ScriptingCmd'));
    reg(['expandAllFoldsAction'], () => this.runCommand('UNFOLDALL_ScriptingCmd'));
    reg(['formatSelectionAction'], () => this.runCommand('FORMATSEL_ScriptingCmd'));
    reg(['toggleBreakpointAction', 'scriptMenuToggleBreakpointAction'], (args) => ({
      ok: true,
      id: 'toggleBreakpointAction',
      message: args ? `Toggled breakpoint (${JSON.stringify(args)})` : 'Toggled breakpoint',
    }));
    reg(['collapseAllPropertyCategoriesAction'], () => {
      this.state.propertyCategoriesCollapsed = true;
      return { ok: true, id: 'collapseAllPropertyCategoriesAction', message: 'Collapsed all property categories' };
    });
    reg(['expandAllPropertyCategoriesAction'], () => {
      this.state.propertyCategoriesCollapsed = false;
      return { ok: true, id: 'expandAllPropertyCategoriesAction', message: 'Expanded all property categories' };
    });
    reg(['copyPropertyValueAction'], (args) => {
      if (args && typeof args === 'object') {
        const a = args as { property?: unknown; value?: unknown };
        this.propertyClipboard = {
          property: typeof a.property === 'string' ? a.property : '',
          value: a.value,
        };
      }
      return {
        ok: true,
        id: 'copyPropertyValueAction',
        message: 'Copied property value',
        value: this.propertyClipboard?.value,
      };
    });
    reg(['pastePropertyValueAction'], (args) => {
      const a = args && typeof args === 'object' ? (args as { id?: unknown; property?: unknown; value?: unknown }) : {};
      const prop = typeof a.property === 'string' && a.property ? a.property : this.propertyClipboard?.property || '';
      const val = 'value' in a ? a.value : this.propertyClipboard?.value;
      if (prop && val !== undefined) {
        return this.runCommand('setPropertyAction', { id: a.id, property: prop, value: val });
      }
      return { ok: true, id: 'pastePropertyValueAction', message: 'No property value in clipboard' };
    });
    reg(['resetPropertyValueAction'], (args) => {
      if (args && typeof args === 'object') {
        const a = args as { id?: unknown; property?: unknown; defaultValue?: unknown };
        if (typeof a.property === 'string' && 'defaultValue' in a) {
          return this.runCommand('setPropertyAction', {
            id: a.id,
            property: a.property,
            value: a.defaultValue,
          });
        }
      }
      return { ok: true, id: 'resetPropertyValueAction', message: 'Reset property value to default' };
    });
  }
}

export function createStudioRuntime(): StudioRuntime {
  const rt = new StudioRuntime();
  if (typeof window !== 'undefined') {
    (window as unknown as { __STUDIO_RUNTIME__?: StudioRuntime }).__STUDIO_RUNTIME__ = rt;
  }
  return rt;
}
