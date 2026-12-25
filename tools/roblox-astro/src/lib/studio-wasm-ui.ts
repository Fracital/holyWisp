/* Roblox Studio 0.578.0.5780566 Web Shell + 3D Viewport Renderer */
import './studio-ui-shell.css';
import iconMapRaw from '../../../../docs/studio-0578-icon-map.json';
import {
  renderStudioModal,
  renderContextMenu,
  type StudioUiEventFn,
} from './studio-modals';
import {
  installStudioNativeInput,
  type StudioNativeInputHandle,
} from './studio-native-input';

interface IconMapShape {
  classImages: {
    url: string;
    tileSize: number;
    indices: Record<string, number>;
  };
  logo: Record<string, string>;
  startSidebar: Record<string, string>;
  fileMenu: Record<string, string>;
  qab: Record<string, { icon16?: string; icon32?: string }>;
  ribbon: Record<string, { icon16?: string; icon32?: string }>;
  sharedUI: Record<string, string>;
}

const ICON_MAP = iconMapRaw as IconMapShape;

const WASM_URL = '/studio-wasm/studio_decomp.wasm';
const STR_SCRATCH_CAP = 4096;

interface WasmExports {
  memory: WebAssembly.Memory;
  rbx_studio_wasm_init: () => number;
  rbx_studio_wasm_step: (dt: number) => void;
  rbx_studio_wasm_render_frame: (w: number, h: number) => void;
  rbx_studio_wasm_render_ui_json: () => number;
  rbx_studio_wasm_ui_event: (kind: number, id: number, argPtr: number) => number;
  rbx_studio_wasm_set_user: (ptr: number) => void;
  rbx_studio_wasm_clear_games: () => void;
  rbx_studio_wasm_add_game: (placeId: number, namePtr: number, descPtr: number) => void;
  rbx_studio_wasm_add_game_str?: (placeIdPtr: number, namePtr: number, descPtr: number) => void;
  rbx_studio_wasm_camera_orbit: (dyaw: number, dpitch: number) => void;
  rbx_studio_wasm_camera_move: (fwd: number, right: number, up: number) => void;
  rbx_studio_wasm_camera_zoom: (delta: number) => void;
  rbx_studio_wasm_open_rbxl: (ptr: number, len: number) => number;
  rbx_studio_wasm_insert_rbxm: (ptr: number, len: number, dropX: number, dropY: number, dropZ: number) => number;
  rbx_studio_wasm_get_frame_count: () => number;
  rbx_studio_wasm_get_title: () => number;
  rbx_studio_wasm_get_last_error: () => number;
  rbx_studio_wasm_get_run_state: () => number;
  rbx_studio_wasm_get_instance_count: () => number;
  rbx_studio_wasm_get_part_count: () => number;
  rbx_wasm_alloc: (size: number) => number;
  rbx_wasm_reset_arena: () => void;
  rbx_wasm_arena_used: () => number;
  rbx_wasm_arena_cap: () => number;
}

interface StudioTemplate {
  id: number;
  name: string;
  category: string;
  desc: string;
  accent: string;
}

interface StudioGame {
  placeId: number;
  name: string;
  desc: string;
}

interface StudioRibbonBtn {
  id: string;
  action?: string;
  label: string;
  size?: 'large' | 'small';
  verb: number;
  active: boolean;
}

interface StudioRibbonGroup {
  name: string;
  buttons: StudioRibbonBtn[];
}

interface StudioExplorerNode {
  id: number;
  parentId: number;
  name: string;
  className: string;
  icon: string;
}

interface StudioPropItem {
  name: string;
  value: string;
}

interface StudioPart {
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
  anchored: boolean;
  canCollide: boolean;
  material?: string;
  transparency?: number;
  parentId?: number;
}

interface StudioUiState {
  screen: number;
  theme: 'light' | 'dark';
  user: string;
  fileMenuOpen: boolean;
  accountMenuOpen: boolean;
  startNav: number;
  startSubtab: number;
  search: string;
  placeTitle: string;
  templates: StudioTemplate[];
  games: StudioGame[];
  recent: string[];
  activeTab: number;
  tabs: string[];
  ribbonGroups: StudioRibbonGroup[][];
  sysMenu: { action: string; label: string; kind: number }[];
  docks: {
    explorer: boolean;
    properties: boolean;
    output: boolean;
    commandBar: boolean;
  };
  explorer: StudioExplorerNode[];
  selectedId: number;
  properties: StudioPropItem[];
  output: string[];
  camera: { x: number; y: number; z: number; yaw: number; pitch: number; fovY: number };
  parts: StudioPart[];
  activeModal?: string;
  contextMenu?: { open: boolean; target: string; x: number; y: number; targetId: number };
  canUndo?: boolean;
  canRedo?: boolean;
  dirty?: boolean;
  running?: boolean;
  gizmoTool?: number;
  studioSettings?: any[];
  gameSettings?: any;
  betaFeatures?: any[];
  plugins?: any[];
}

/* ---- Real extracted Roblox Studio 0.578 PNG icons & ClassImages.PNG sprites ---- */
function imgIcon(src: string | undefined, size: number, cls = ''): string {
  if (!src) {
    return `<span class="st-rib-icon-fallback" aria-hidden="true"></span>`;
  }
  return `<img src="${src}" width="${size}" height="${size}" alt="" draggable="false"${cls ? ` class="${cls}"` : ''} />`;
}

function classSpriteIndex(className: string, fallbackIcon = ''): number {
  const idx = ICON_MAP.classImages.indices;
  if (className && Object.prototype.hasOwnProperty.call(idx, className)) {
    return idx[className];
  }
  const key = (fallbackIcon || '').toLowerCase();
  const alias: Record<string, string> = {
    workspace: 'Workspace',
    camera: 'Camera',
    terrain: 'Terrain',
    players: 'Players',
    lighting: 'Lighting',
    script: 'Script',
    localscript: 'LocalScript',
    modulescript: 'ModuleScript',
    sound: 'Sound',
    gui: 'StarterGui',
    spawn: 'SpawnLocation',
    material: 'MaterialService',
    chat: 'Chat',
    part: 'Part',
    folder: 'Folder',
    model: 'Model',
  };
  const mapped = alias[key];
  if (mapped && Object.prototype.hasOwnProperty.call(idx, mapped)) {
    return idx[mapped];
  }
  return idx.Folder ?? 77;
}

function classSpriteHtml(className: string, fallbackIcon = '', extraCls = 'st-exp-icon'): string {
  const tile = ICON_MAP.classImages.tileSize || 16;
  const i = classSpriteIndex(className, fallbackIcon);
  return `<span class="${extraCls}" style="background-position:-${i * tile}px 0" aria-hidden="true"></span>`;
}

const ACTION_LABEL_ALIASES: Record<string, string> = {
  paste: 'pasteAction',
  copy: 'copyAction',
  cut: 'cutAction',
  duplicate: 'duplicateSelectionAction',
  select: 'advArrowToolAction',
  move: 'advTranslateAction',
  scale: 'resizeAction',
  rotate: 'advRotateAction',
  transform: 'Transform',
  part: 'placePartAction',
  block: 'PartLargeAction',
  sphere: 'SphereLargeAction',
  wedge: 'WedgeLargeAction',
  cylinder: 'CylinderLargeAction',
  cornerwedge: 'CornerWedgeLargeAction',
  color: 'actionColorSelector',
  material: 'materialManagerAction',
  group: 'groupSelectionAction',
  ungroup: 'ungroupSelectionAction',
  lock: 'lockAction',
  unlock: 'unlockAllAction',
  anchor: 'anchorAction',
  play: 'simulationPlayAction',
  run: 'simulationRunAction',
  pause: 'simulationPauseActionV2',
  stop: 'simulationResetAction',
  'game settings': 'luaGameSettingsAction',
  'team test': 'startTeamTestAction',
  toolbox: 'luaToolboxAction',
  terrain: 'toggleTerrainToolsDockAction',
  'insert object': 'toggleBasicObjectsDockAction',
  explorer: 'toggleObjectExplorerDockAction',
  properties: 'togglePropertiesDockAction',
  output: 'toggleOutputWindowDockAction',
  'command bar': 'viewCommandBarAction',
  'asset manager': 'toggleAssetManagerDockAction',
  'object browser': 'objectBrowserAction',
  'script analysis': 'toggleScriptAnalysisDockAction',
  'find all': 'toggleFindReplaceWidgetAction',
  'manage plugins': 'managePluginsAction',
  'plugins folder': 'openPluginsFolderAction',
  'build rig': 'rigBuilderAction',
  'rig builder': 'rigBuilderAction',
  'animation editor': 'animationEditorAction',
  device: 'deviceEmulatorToggleAction',
  mute: 'audioToggleAction',
  union: 'unionSelectionAction',
  negate: 'negateSelectionAction',
  separate: 'separateSelectionAction',
  intersect: 'intersectSelectionAction',
  spawn: 'startLocationAction',
  ui: 'toggleUIMenuAction',
  effects: 'actionParticleEffects',
  attachment: 'createAttachmentAction',
  constraint: 'createConstraintAction',
  'view selector': 'viewSelectorAction',
  'full screen': 'actionFullScreen',
  screenshot: 'screenShotAction',
  'wireframe': 'toggleWireframeRenderingAction',
  'grid': 'toggle3DGridAction',
  layouts: 'switchWindowsMenu',
};

/* Override broken/placeholder qrc icons with verified PNGs from public/studio-icons/ */
const RIBBON_ICON_OVERRIDES: Record<string, { icon16?: string; icon32?: string }> = {
  layoutMenu: {
    icon16: '/studio-icons/ribbon_switchwindows_16.png',
    icon32: '/studio-icons/ribbon_switchwindows_32.png',
  },
};

function ribbonIconUrl(btn: StudioRibbonBtn, wantSize: 16 | 32): string | undefined {
  const candidates = [btn.action, btn.id];
  for (const key of candidates) {
    if (!key) continue;
    const ov = RIBBON_ICON_OVERRIDES[key];
    if (ov) {
      return wantSize === 32 ? ov.icon32 || ov.icon16 : ov.icon16 || ov.icon32;
    }
    const entry = ICON_MAP.ribbon[key] || ICON_MAP.qab[key];
    if (entry) {
      return wantSize === 32 ? entry.icon32 || entry.icon16 : entry.icon16 || entry.icon32;
    }
  }
  const lbl = (btn.label || '').toLowerCase();
  for (const [kw, act] of Object.entries(ACTION_LABEL_ALIASES)) {
    if (lbl.includes(kw)) {
      const entry = ICON_MAP.ribbon[act] || ICON_MAP.qab[act];
      if (entry) {
        return wantSize === 32 ? entry.icon32 || entry.icon16 : entry.icon16 || entry.icon32;
      }
    }
  }
  return wantSize === 32
    ? ICON_MAP.ribbon.placePartAction?.icon32
    : ICON_MAP.ribbon.placePartAction?.icon16;
}

function escapeHtml(s: string): string {
  return String(s)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

const TEMPLATE_PLACE_IDS: Record<string, number> = {
  baseplate: 95206881,
  'classic baseplate': 6560363541,
  'flat terrain': 95206192,
  platformer: 18636963376,
  'laser tag': 17823019220,
  '[studio beta] boneheads': 84442400172515,
  'ugc homestore': 110446511895848,
  'fps system': 17823017290,
  racing: 16078915506,
  'classic obby': 203812057,
  village: 520390648,
  castle: 203810088,
  suburban: 366130569,
  'pirate island': 264719325,
  'starting place': 379736082,
  'modern city': 13165709401,
};

const placeThumbCache = new Map<number, string>();
const placeThumbInflight = new Set<number>();
const placeThumbFailed = new Set<number>();

function templatePlaceId(t: StudioTemplate): number {
  const key = (t.name || '').trim().toLowerCase();
  return TEMPLATE_PLACE_IDS[key] || 0;
}

function placeThumbHtml(placeId: number, fallbackIcon: string): string {
  const cached = placeId > 0 ? placeThumbCache.get(placeId) : undefined;
  if (cached) {
    return `<div class="st-card-thumb" data-place-thumb="${placeId}"><img class="st-card-thumb-real" src="${escapeHtml(cached)}" alt="" decoding="async" loading="lazy" /></div>`;
  }
  return `<div class="st-card-thumb" data-place-thumb="${placeId}">${imgIcon(fallbackIcon, 64)}</div>`;
}

function templateThumbHtml(t: StudioTemplate): string {
  const fallbackIcon = ICON_MAP.sharedUI.places || ICON_MAP.logo['32'];
  return placeThumbHtml(templatePlaceId(t), fallbackIcon);
}

type ToolboxTab = 'marketplace' | 'inventory' | 'recent' | 'creations';
type ToolboxCategory = 'models' | 'decals' | 'audio' | 'meshes' | 'plugins';

interface ToolboxItem {
  assetId: number;
  assetTypeId?: number;
  assetType?: string;
  name: string;
  description?: string;
  creatorName?: string;
  creatorVerified?: boolean;
  voteUp?: number;
  voteDown?: number;
  thumbnailUrl?: string;
  category?: ToolboxCategory;
}

const TOOLBOX_RECENT_KEY = 'rbx-studio-toolbox-recent';
const TOOLBOX_CAT_LABELS: Record<ToolboxCategory, string> = {
  models: 'Models',
  decals: 'Decals',
  audio: 'Audio',
  meshes: 'Meshes',
  plugins: 'Plugins',
};
const TOOLBOX_CAT_QUERY: Record<ToolboxCategory, string> = {
  models: 'FreeModels',
  decals: 'FreeDecals',
  audio: 'FreeAudio',
  meshes: 'FreeMeshes',
  plugins: 'FreePlugins',
};
const TOOLBOX_CAT_INSERT_CLASS: Record<ToolboxCategory, string> = {
  models: 'Model',
  decals: 'Decal',
  audio: 'Sound',
  meshes: 'Part',
  plugins: 'Script',
};

/* ---- 3D Math & Viewport Renderer ---- */
interface Vec3 { x: number; y: number; z: number; }
interface ScreenPt { x: number; y: number; depth: number; }

function dot3(a: Vec3, b: Vec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

function cross3(a: Vec3, b: Vec3): Vec3 {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x,
  };
}

function norm3(v: Vec3): Vec3 {
  const len = Math.hypot(v.x, v.y, v.z) || 1;
  return { x: v.x / len, y: v.y / len, z: v.z / len };
}

function makeCameraBasis(cam: StudioUiState['camera']) {
  const cp = Math.cos(cam.pitch);
  const sp = Math.sin(cam.pitch);
  const cy = Math.cos(cam.yaw);
  const sy = Math.sin(cam.yaw);
  // Camera sits along (cp*sy, sp, cp*cy) from target, looking back at target.
  const back: Vec3 = norm3({ x: cp * sy, y: sp, z: cp * cy });
  const worldUp: Vec3 = { x: 0, y: 1, z: 0 };
  const right: Vec3 = norm3(cross3(worldUp, back));
  const up: Vec3 = cross3(back, right);
  const forward: Vec3 = { x: -back.x, y: -back.y, z: -back.z };
  return { pos: { x: cam.x, y: cam.y, z: cam.z }, right, up, forward };
}

function shadeRgb(r: number, g: number, b: number, f: number): string {
  const c = (v: number) => Math.max(0, Math.min(255, Math.round(v * f)));
  return `rgb(${c(r)},${c(g)},${c(b)})`;
}

export function bootStudioWasmUi(): void {
  const loaderEl = document.getElementById('studio-loader');
  const loaderStatus = document.getElementById('stl-status-text');
  const appEl = document.getElementById('studio-app');
  if (!appEl) return;

  let exp: WasmExports | null = null;
  let mem: WebAssembly.Memory | null = null;
  let scratchPtr = 0;
  let wasmByteLength = 0;
  let bootMs = 0;
  let state: StudioUiState | null = null;
  let lastRenderKey = '';
  let lastTs = performance.now();
  let nativeInput: StudioNativeInputHandle | null = null;
  let cmdHistory: string[] = [];
  let cmdHistIdx = -1;
  let expandedNodes = new Set<number>([1]);
  let leftDockWidth = 256;
  let rightDockWidth = 223;
  let explorerPct = 50;
  let lastPickedBounds: { id: number; minX: number; minY: number; maxX: number; maxY: number; depth: number }[] = [];

  // Toolbox state
  let toolboxOpen = false;
  let toolboxTab: ToolboxTab = 'marketplace';
  let toolboxCat: ToolboxCategory = 'models';
  let toolboxQuery = '';
  let toolboxLoading = false;
  let toolboxSource: 'live' | 'local' | '' = '';
  let toolboxItems: ToolboxItem[] = [];
  let toolboxSeq = 0;
  let toolboxDebounce: number | null = null;
  const toolboxCache = new Map<ToolboxCategory, ToolboxItem[]>();
  let toolboxRecent: ToolboxItem[] = (() => {
    try {
      const raw = window.localStorage.getItem(TOOLBOX_RECENT_KEY);
      if (raw) {
        const parsed = JSON.parse(raw);
        if (Array.isArray(parsed)) return parsed.slice(0, 30);
      }
    } catch {
      // ignore storage restrictions
    }
    return [];
  })();

  // Authentic Roblox Studio 0.578 Output dock state
  type OutputLevel = 'print' | 'info' | 'warning' | 'error';
  type OutputContext = 'Edit' | 'Client' | 'Server';
  interface OutputEntry {
    ts: string;
    level: OutputLevel;
    context: OutputContext;
    text: string;
  }
  let outputEntries: OutputEntry[] = [];
  let outputFilterText = '';
  let outputLevelFilter: 'all' | OutputLevel = 'all';
  let outputShowTimestamp = true;
  let outputShowContext = false;
  let outputClearOnPlay = false;
  let lastSeenWasmOutput: string[] = [];

  function formatOutputTimestamp(d = new Date()): string {
    const p2 = (v: number) => String(v).padStart(2, '0');
    const p3 = (v: number) => String(v).padStart(3, '0');
    return `${p2(d.getHours())}:${p2(d.getMinutes())}:${p2(d.getSeconds())}.${p3(d.getMilliseconds())}`;
  }

  function stripOutputPrefixes(raw: string): string {
    return raw.replace(/^\s*\[(?:Asset|Live)\]\s*/gi, '').trim();
  }

  function classifyOutputLevel(text: string): OutputLevel {
    const low = text.toLowerCase();
    if (
      /\b(error|failed|failure|invalid|exception|cannot|returned http [45]\d\d|returned empty)\b/.test(low) ||
      low.startsWith('lua error')
    ) {
      return 'error';
    }
    if (/\b(warn|warning|truncated|deprecated|timeout)\b/.test(low)) {
      return 'warning';
    }
    if (/\b(loaded|synced|inserted|spawned|deleted|rotated|copied|initialized|connected|ready)\b/.test(low)) {
      return 'info';
    }
    return 'print';
  }

  function currentOutputContext(): OutputContext {
    return playMode ? 'Client' : 'Edit';
  }

  function syncWasmOutputLines(lines: string[]): void {
    if (lines.length < lastSeenWasmOutput.length) {
      lastSeenWasmOutput = lines.slice();
      return;
    }
    let startIdx = 0;
    if (lastSeenWasmOutput.length > 0) {
      const samePrefix = lastSeenWasmOutput.every((v, i) => lines[i] === v);
      startIdx = samePrefix ? lastSeenWasmOutput.length : 0;
    }
    for (let i = startIdx; i < lines.length; i++) {
      const cleaned = stripOutputPrefixes(String(lines[i] ?? ''));
      if (!cleaned) continue;
      outputEntries.push({
        ts: formatOutputTimestamp(),
        level: classifyOutputLevel(cleaned),
        context: currentOutputContext(),
        text: cleaned,
      });
    }
    if (outputEntries.length > 1000) {
      outputEntries = outputEntries.slice(outputEntries.length - 1000);
    }
    lastSeenWasmOutput = lines.slice();
  }

  function renderOutputDock(): void {
    const q = outputFilterText.trim().toLowerCase();
    const filtered = outputEntries.filter((entry) => {
      if (outputLevelFilter !== 'all' && entry.level !== outputLevelFilter) return false;
      if (q && !entry.text.toLowerCase().includes(q) && !entry.context.toLowerCase().includes(q)) return false;
      return true;
    });
    outputList.innerHTML = filtered
      .map((entry) => {
        const tsHtml = outputShowTimestamp ? `<span class="st-output-ts">${escapeHtml(entry.ts)}</span>` : '';
        const ctxHtml = outputShowContext ? `<span class="st-output-ctx">${escapeHtml(entry.context)}</span>` : '';
        return `<div class="st-output-line is-${entry.level}" data-out-level="${entry.level}">${tsHtml}${ctxHtml}<span class="st-output-msg">${escapeHtml(entry.text)}</span></div>`;
      })
      .join('');
    outputList.scrollTop = outputList.scrollHeight;
  }

  function clearOutputEntries(): void {
    outputEntries = [];
    lastSeenWasmOutput = (state?.output || []).slice();
    renderOutputDock();
  }

  // Real WebClient.wasm Play / Engine Viewport iframe state
  let playMode = false;
  let activePlaceId = (() => {
    try {
      const p = new URL(window.location.href).searchParams.get('placeId');
      return p && Number(p) > 0 ? p : '1818';
    } catch {
      return '1818';
    }
  })();
  let playIframe: HTMLIFrameElement | null = null;
  let liveRoomId = '';
  let syncedRoomId = '';
  let livePollTimer: number | null = null;
  let livePollSeq = 0;
  interface LiveDynPart {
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
    anchored: boolean;
    canCollide: boolean;
    shape: number;
    yaw?: number;
  }
  let livePlayers: Array<{ label: string; sessionId?: number; accountId?: number; slot?: number }> = [];
  let liveDynParts: LiveDynPart[] = [];
  let selectedLivePartId: number | null = null;
  let copiedLivePart: LiveDynPart | null = null;
  let liveChan: BroadcastChannel | null = null;
  let liveTelemetryDpr: number | null = null;
  let liveTelemetryW = 0;
  let liveTelemetryH = 0;
  let liveTelemetryDrsOff = true;
  let liveTelemetryStage = 'idle';

  function formatTelemetryDpr(dpr: number): string {
    return Number.isInteger(dpr) ? String(dpr) : dpr.toFixed(2).replace(/\.?0+$/, '');
  }

  function updateTelemetryPill(): void {
    const el = document.getElementById('st-telemetry-pill');
    if (!el) return;
    const dprText = liveTelemetryDpr !== null ? `${formatTelemetryDpr(liveTelemetryDpr)}x` : '—';
    const dimText = liveTelemetryW > 0 && liveTelemetryH > 0 ? `${liveTelemetryW}x${liveTelemetryH}` : '—';
    const drsText = liveTelemetryDrsOff ? 'off' : 'on';
    const stageText = liveTelemetryStage || 'idle';
    el.textContent = `DPR ${dprText} | ${dimText} | DRS ${drsText} | ${stageText}`;
    el.style.opacity = playMode ? '0.92' : '0.6';
  }

  function resetTelemetryPill(): void {
    liveTelemetryDpr = null;
    liveTelemetryW = 0;
    liveTelemetryH = 0;
    liveTelemetryDrsOff = true;
    liveTelemetryStage = 'idle';
    updateTelemetryPill();
  }

  const EDIT_SYNC_EXCLUDED_NAMES = new Set([
    'Baseplate',
    'SpawnLocation',
    'Camera',
    'Terrain',
  ]);
  const EDIT_SYNC_PART_CLASSES = new Set([
    'Part',
    'WedgePart',
    'CornerWedgePart',
    'TrussPart',
    'MeshPart',
    'Seat',
    'VehicleSeat',
    'UnionOperation',
    'NegateOperation',
    'Sphere',
    'Ball',
    'Cylinder',
  ]);

  function partShapeCode(className: string): number {
    if (className === 'Sphere' || className === 'Ball') return 0;
    if (className === 'Cylinder') return 2;
    return 1;
  }

  function isUserEditPart(p: StudioPart): boolean {
    if (!EDIT_SYNC_PART_CLASSES.has(p.className)) return false;
    if (EDIT_SYNC_EXCLUDED_NAMES.has(p.name)) return false;
    return true;
  }

  async function syncEditPartsToLiveRoom(roomId: string): Promise<void> {
    if (!playMode || !roomId || syncedRoomId === roomId) return;
    syncedRoomId = roomId;
    const userParts = (state?.parts || []).filter(isUserEditPart);
    if (userParts.length === 0) {
      await pollLiveRoom();
      return;
    }
    let okCount = 0;
    for (const p of userParts) {
      const payload = {
        name: p.name,
        x: p.x,
        y: p.y,
        z: p.z,
        sx: p.sx,
        sy: p.sy,
        sz: p.sz,
        r: p.r,
        g: p.g,
        b: p.b,
        anchored: Boolean(p.anchored),
        shape: partShapeCode(p.className),
      };
      try {
        const resp = await fetch(`/rcc/rooms/${encodeURIComponent(roomId)}/spawn`, {
          method: 'POST',
          credentials: 'include',
          headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
          body: JSON.stringify(payload),
        });
        if (resp.ok) {
          okCount++;
        } else {
          const body = await resp.text().catch(() => '');
          const detail = body.trim().slice(0, 100);
          logOutput(`Edit->Play sync failed for ${p.name}: HTTP ${resp.status}${detail ? ` ${detail}` : ''}`);
        }
      } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        logOutput(`Edit->Play sync error for ${p.name}: ${msg}`);
      }
    }
    logOutput(`Synced ${okCount}/${userParts.length} Edit-mode part(s) into room ${roomId}`);
    await pollLiveRoom();
    if (state) {
      renderExplorer(state);
      renderProperties(state);
    }
  }

  function ensureLiveChannel(): void {
    if (liveChan || typeof BroadcastChannel === 'undefined') return;
    liveChan = new BroadcastChannel('rbx-studio-live');
    liveChan.addEventListener('message', (ev) => {
      const msg = ev && ev.data;
      if (!msg || typeof msg !== 'object') return;
      if (msg.type === 'play_frame_room' || msg.type === 'play_frame_ready') {
        const rid = String(msg.roomId || '').trim();
        if (rid) {
          const isNew = rid !== liveRoomId;
          liveRoomId = rid;
          if (playMode) {
            if (syncedRoomId !== rid) {
              void syncEditPartsToLiveRoom(rid);
            } else if (isNew) {
              void pollLiveRoom();
            }
          }
        }
      } else if (msg.type === 'play_frame_stage' && playMode) {
        const stage = typeof msg.stage === 'string' ? msg.stage.trim() : '';
        if (stage === 'display_metrics') {
          const dpr = Number(msg.dpr);
          const cw = Number(msg.canvasW);
          const ch = Number(msg.canvasH);
          if (Number.isFinite(dpr) && dpr > 0) liveTelemetryDpr = dpr;
          if (Number.isFinite(cw) && cw > 0) liveTelemetryW = Math.round(cw);
          if (Number.isFinite(ch) && ch > 0) liveTelemetryH = Math.round(ch);
          if (typeof msg.drsDisabled === 'boolean') liveTelemetryDrsOff = msg.drsDisabled;
          updateTelemetryPill();
        } else if (stage) {
          liveTelemetryStage = stage;
          updateTelemetryPill();
        }
      }
    });
  }

  function clearLiveRoomState(): void {
    if (livePollTimer !== null) {
      window.clearInterval(livePollTimer);
      livePollTimer = null;
    }
    livePollSeq++;
    liveRoomId = '';
    syncedRoomId = '';
    livePlayers = [];
    liveDynParts = [];
    selectedLivePartId = null;
    copiedLivePart = null;
  }

  function normalizeLivePlayers(raw: unknown): Array<{ label: string; sessionId?: number; accountId?: number; slot?: number }> {
    if (!Array.isArray(raw)) return [];
    const out: Array<{ label: string; sessionId?: number; accountId?: number; slot?: number }> = [];
    for (let i = 0; i < raw.length; i++) {
      const p = raw[i];
      if (typeof p === 'string' && p.trim()) {
        out.push({ label: p.trim() });
      } else if (p && typeof p === 'object') {
        const obj = p as Record<string, unknown>;
        const name = String(obj.username || obj.displayName || obj.name || '').trim();
        const sid = Number(obj.sessionId || obj.id || 0);
        const aid = Number(obj.accountId || obj.userId || 0);
        const slot = obj.slot !== undefined ? Number(obj.slot) : undefined;
        const label =
          name ||
          (aid !== 0 && Number.isFinite(aid)
            ? `Player ${aid}`
            : sid > 0 && Number.isFinite(sid)
              ? `Player #${sid}`
              : `Player ${i + 1}`);
        out.push({
          label,
          sessionId: sid > 0 ? sid : undefined,
          accountId: aid !== 0 ? aid : undefined,
          slot: slot !== undefined && Number.isFinite(slot) ? slot : undefined,
        });
      }
    }
    return out;
  }

  function normalizeLiveDynParts(raw: unknown): LiveDynPart[] {
    if (!Array.isArray(raw)) return [];
    const out: LiveDynPart[] = [];
    for (let i = 0; i < raw.length; i++) {
      const p = raw[i];
      if (p && typeof p === 'object') {
        const obj = p as Record<string, unknown>;
        const id = Number(obj.id || i + 1);
        const name = String(obj.name || '').trim() || `Part${id > 0 ? ` #${id}` : ''}`;
        const className = String(obj.className || 'Part');
        const rgbArr = Array.isArray(obj.rgb) ? obj.rgb : null;
        const r = rgbArr && rgbArr.length >= 3 ? Number(rgbArr[0]) : Number(obj.r ?? 163);
        const g = rgbArr && rgbArr.length >= 3 ? Number(rgbArr[1]) : Number(obj.g ?? 162);
        const b = rgbArr && rgbArr.length >= 3 ? Number(rgbArr[2]) : Number(obj.b ?? 165);
        const prevYaw =
          typeof obj.yaw === 'number' && Number.isFinite(obj.yaw)
            ? obj.yaw
            : (liveDynParts.find((lp) => lp.id === id)?.yaw ?? 0);
        out.push({
          id,
          name,
          className,
          x: Number(obj.x ?? 0),
          y: Number(obj.y ?? 0),
          z: Number(obj.z ?? 0),
          sx: Number(obj.sx ?? 4),
          sy: Number(obj.sy ?? 1),
          sz: Number(obj.sz ?? 2),
          r: Number.isFinite(r) ? Math.max(0, Math.min(255, Math.round(r))) : 163,
          g: Number.isFinite(g) ? Math.max(0, Math.min(255, Math.round(g))) : 162,
          b: Number.isFinite(b) ? Math.max(0, Math.min(255, Math.round(b))) : 165,
          anchored: Boolean(obj.anchored),
          canCollide: obj.canCollide === undefined ? true : Boolean(obj.canCollide),
          shape: Number(obj.shape ?? 1),
          yaw: prevYaw,
        });
      }
    }
    return out;
  }

  function rgbToHex(r: number, g: number, b: number): string {
    const h = (v: number) => Math.max(0, Math.min(255, Math.round(v))).toString(16).padStart(2, '0');
    return `#${h(r)}${h(g)}${h(b)}`;
  }

  function hexToRgb(hex: string): { r: number; g: number; b: number } | null {
    const m = /^#?([0-9a-f]{6})$/i.exec(hex.trim());
    if (!m) return null;
    const n = parseInt(m[1], 16);
    return { r: (n >> 16) & 255, g: (n >> 8) & 255, b: n & 255 };
  }

  function fmtNum(v: number): string {
    if (!Number.isFinite(v)) return '0';
    return Number(v.toFixed(2)).toString();
  }

  function parseVec3(raw: string): [number, number, number] | null {
    const parts = raw
      .split(/[,\s]+/)
      .map((s) => s.trim())
      .filter(Boolean)
      .map(Number);
    if (parts.length !== 3 || parts.some((n) => !Number.isFinite(n))) return null;
    return [parts[0], parts[1], parts[2]];
  }

  async function pollLiveRoom(): Promise<void> {
    if (!playMode || !liveRoomId) return;
    const roomId = liveRoomId;
    const seq = ++livePollSeq;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(roomId)}`, {
        credentials: 'include',
        headers: { Accept: 'application/json' },
      });
      if (!resp.ok || !playMode || seq !== livePollSeq || roomId !== liveRoomId) return;
      const data = await resp.json();
      if (!playMode || seq !== livePollSeq || roomId !== liveRoomId) return;
      const nextPlayers = normalizeLivePlayers(data?.players);
      const nextDynParts = normalizeLiveDynParts(data?.dynParts);
      const changed =
        JSON.stringify(nextPlayers) !== JSON.stringify(livePlayers) ||
        JSON.stringify(nextDynParts) !== JSON.stringify(liveDynParts);
      if (changed) {
        livePlayers = nextPlayers;
        liveDynParts = nextDynParts;
        if (selectedLivePartId !== null && !liveDynParts.some((p) => p.id === selectedLivePartId)) {
          selectedLivePartId = null;
        }
        if (state) {
          renderExplorer(state);
          const active = document.activeElement;
          const editingLiveProp = active instanceof HTMLElement && propsBody.contains(active);
          if (!editingLiveProp) {
            renderProperties(state);
          }
        }
      }
    } catch {
      // ignore transient network errors during poll
    }
  }

  async function spawnLivePart(opts?: {
    name?: string;
    x?: number;
    y?: number;
    z?: number;
    sx?: number;
    sy?: number;
    sz?: number;
    r?: number;
    g?: number;
    b?: number;
    anchored?: boolean;
    shape?: number;
    nearPlayer?: boolean;
  }): Promise<void> {
    if (!liveRoomId) {
      logOutput('Cannot spawn Part: waiting for active room ID.');
      return;
    }
    const roomId = liveRoomId;
    const payload: Record<string, unknown> = {
      name: opts?.name ?? 'Part',
      sx: opts?.sx ?? 4,
      sy: opts?.sy ?? 1,
      sz: opts?.sz ?? 2,
      r: opts?.r ?? 163,
      g: opts?.g ?? 162,
      b: opts?.b ?? 165,
      anchored: opts?.anchored ?? false,
      shape: opts?.shape ?? 1,
      nearPlayer: opts?.nearPlayer ?? true,
    };
    if (opts?.x !== undefined) payload.x = opts.x;
    if (opts?.y !== undefined) payload.y = opts.y;
    if (opts?.z !== undefined) payload.z = opts.z;
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(roomId)}/spawn`, {
        method: 'POST',
        credentials: 'include',
        headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
        body: JSON.stringify(payload),
      });
      if (!resp.ok) {
        const body = await resp.text().catch(() => '');
        const detail = body.trim().slice(0, 100);
        logOutput(`Spawn Part failed: HTTP ${resp.status}${detail ? ` ${detail}` : ''}`);
        return;
      }
      const resJson = await resp.json().catch(() => null);
      const newId = Number(resJson?.id ?? resJson?.partId ?? 0);
      if (newId > 0 && Number.isFinite(newId)) {
        selectedLivePartId = newId;
      }
      logOutput(`Spawned ${String(payload.name)} in room ${roomId}${newId > 0 ? ` (#${newId})` : ''}`);
      await pollLiveRoom();
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Spawn Part error: ${msg}`);
    }
  }

  async function updateLivePart(partId: number, patch: Record<string, unknown>): Promise<void> {
    if (!liveRoomId) return;
    const roomId = liveRoomId;
    try {
      const resp = await fetch(
        `/rcc/rooms/${encodeURIComponent(roomId)}/parts/${encodeURIComponent(String(partId))}`,
        {
          method: 'POST',
          credentials: 'include',
          headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
          body: JSON.stringify(patch),
        },
      );
      if (!resp.ok) {
        const body = await resp.text().catch(() => '');
        const detail = body.trim().slice(0, 100);
        logOutput(`Update Part #${partId} failed: HTTP ${resp.status}${detail ? ` ${detail}` : ''}`);
        return;
      }
      const idx = liveDynParts.findIndex((p) => p.id === partId);
      if (idx >= 0) {
        const cur = liveDynParts[idx];
        liveDynParts[idx] = {
          ...cur,
          name: typeof patch.name === 'string' ? patch.name : cur.name,
          x: typeof patch.x === 'number' ? patch.x : cur.x,
          y: typeof patch.y === 'number' ? patch.y : cur.y,
          z: typeof patch.z === 'number' ? patch.z : cur.z,
          sx: typeof patch.sx === 'number' ? patch.sx : cur.sx,
          sy: typeof patch.sy === 'number' ? patch.sy : cur.sy,
          sz: typeof patch.sz === 'number' ? patch.sz : cur.sz,
          r: typeof patch.r === 'number' ? patch.r : cur.r,
          g: typeof patch.g === 'number' ? patch.g : cur.g,
          b: typeof patch.b === 'number' ? patch.b : cur.b,
          anchored: typeof patch.anchored === 'boolean' ? patch.anchored : cur.anchored,
          canCollide: typeof patch.canCollide === 'boolean' ? patch.canCollide : cur.canCollide,
          yaw: typeof patch.yaw === 'number' ? patch.yaw : cur.yaw,
        };
      }
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
      void pollLiveRoom();
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Update Part #${partId} error: ${msg}`);
    }
  }

  async function deleteLivePart(partId: number): Promise<void> {
    if (!liveRoomId) return;
    const roomId = liveRoomId;
    try {
      const resp = await fetch(
        `/rcc/rooms/${encodeURIComponent(roomId)}/parts/${encodeURIComponent(String(partId))}`,
        {
          method: 'DELETE',
          credentials: 'include',
          headers: { Accept: 'application/json' },
        },
      );
      if (!resp.ok) {
        const body = await resp.text().catch(() => '');
        const detail = body.trim().slice(0, 100);
        logOutput(`Delete Part #${partId} failed: HTTP ${resp.status}${detail ? ` ${detail}` : ''}`);
        return;
      }
      liveDynParts = liveDynParts.filter((p) => p.id !== partId);
      if (selectedLivePartId === partId) selectedLivePartId = null;
      logOutput(`Deleted Part #${partId} from room ${roomId}`);
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
      void pollLiveRoom();
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Delete Part #${partId} error: ${msg}`);
    }
  }

  async function duplicateLivePart(src: LiveDynPart): Promise<void> {
    await spawnLivePart({
      name: src.name,
      x: src.x + Math.max(1, src.sx * 0.5 + 1),
      y: src.y,
      z: src.z,
      sx: src.sx,
      sy: src.sy,
      sz: src.sz,
      r: src.r,
      g: src.g,
      b: src.b,
      anchored: src.anchored,
      shape: src.shape,
      nearPlayer: false,
    });
  }

  const enc = new TextEncoder();
  const dec = new TextDecoder('utf-8');

  function readCString(ptr: number): string {
    if (!ptr || !mem) return '';
    const u8 = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < u8.length && u8[end] !== 0) end++;
    return dec.decode(u8.subarray(ptr, end));
  }

  function writeScratchString(s: string): number {
    if (!exp || !mem) return 0;
    if (!scratchPtr) scratchPtr = exp.rbx_wasm_alloc(STR_SCRATCH_CAP);
    if (!scratchPtr) return 0;
    const bytes = enc.encode(s);
    const n = Math.min(bytes.length, STR_SCRATCH_CAP - 1);
    const u8 = new Uint8Array(mem.buffer);
    u8.set(bytes.subarray(0, n), scratchPtr);
    u8[scratchPtr + n] = 0;
    return scratchPtr;
  }

  function writeTempString(s: string, offsetBytes: number): number {
    if (!exp || !mem) return 0;
    if (!scratchPtr) scratchPtr = exp.rbx_wasm_alloc(STR_SCRATCH_CAP);
    if (!scratchPtr) return 0;
    const maxLen = Math.max(1, STR_SCRATCH_CAP - offsetBytes - 1);
    const bytes = enc.encode(s);
    const n = Math.min(bytes.length, maxLen);
    const u8 = new Uint8Array(mem.buffer);
    u8.set(bytes.subarray(0, n), scratchPtr + offsetBytes);
    u8[scratchPtr + offsetBytes + n] = 0;
    return scratchPtr + offsetBytes;
  }

  function syncState(): StudioUiState | null {
    if (!exp) return null;
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const raw = readCString(ptr);
    if (!raw) return state;
    try {
      state = JSON.parse(raw) as StudioUiState;
    } catch {
      return state;
    }
    const theme = state.theme === 'dark' ? 'dark' : 'light';
    if (document.documentElement.dataset.studioTheme !== theme) {
      document.documentElement.dataset.studioTheme = theme;
      document.documentElement.style.colorScheme = theme;
      try {
        window.localStorage.setItem('rbx-theme', theme);
      } catch {
        // ignore storage restrictions
      }
    }
    return state;
  }

  function buildShellHtml(): string {
    return `
      <header class="st-topbar" id="st-topbar">
        <button type="button" class="st-file-tab" id="st-file-btn" aria-haspopup="true" aria-expanded="false">FILE</button>
        <div class="st-qab" id="st-qab" aria-label="Quick Access Bar" hidden>
          <button type="button" class="st-qab-btn" data-qab="new" title="New (Ctrl+N)">${imgIcon(ICON_MAP.qab.fileNewAction?.icon16, 16)}</button>
          <button type="button" class="st-qab-btn" data-qab="undo" title="Undo (Ctrl+Z)">${imgIcon(ICON_MAP.qab.undoAction?.icon16, 16)}</button>
          <button type="button" class="st-qab-btn" data-qab="redo" title="Redo (Ctrl+Y)">${imgIcon(ICON_MAP.qab.redoAction?.icon16, 16)}</button>
          <button type="button" class="st-qab-btn" data-qab="play" title="Play (F5)">${imgIcon(ICON_MAP.qab.simulationPlayAction?.icon16, 16)}</button>
          <button type="button" class="st-qab-btn" data-qab="stop" title="Stop">${imgIcon(ICON_MAP.qab.simulationStopAction?.icon16, 16)}</button>
        </div>
        <nav class="st-tabs" id="st-tabs" role="tablist" aria-label="Ribbon Tabs"></nav>
        <div class="st-topbar-spacer"></div>
        <button type="button" class="st-collab-btn" id="st-collab-btn" disabled aria-disabled="true" title="Not wired to engine yet">Collaborate</button>
        <button type="button" class="st-account-btn" id="st-account-btn" aria-haspopup="true" aria-expanded="false">
          <span id="st-account-label">Roblox</span><span class="st-caret">▾</span>
        </button>
      </header>

      <div id="st-file-menu-layer" hidden></div>
      <div id="st-account-menu-layer" hidden></div>

      <section id="studio-start" hidden>
        <aside class="st-start-sidebar" id="st-start-sidebar"></aside>
        <main class="st-start-main">
          <div class="st-start-header">
            <h1 class="st-start-title" id="st-start-title">New</h1>
            <input type="search" class="st-start-search" id="st-start-search" placeholder="Search templates &amp; games..." autocomplete="off" />
          </div>
          <div class="st-start-subtabs" id="st-start-subtabs"></div>
          <div class="st-start-grid-wrap">
            <div class="st-card-grid" id="st-start-grid"></div>
          </div>
        </main>
      </section>

      <section id="studio-editor" hidden>
        <div class="st-ribbon-body" id="st-ribbon-body"></div>
        <div class="st-docstrip" id="st-docstrip">
          <div class="st-doctab">
            <span class="st-doctab-title" id="st-doctab-title">Baseplate.rbxl</span>
            <button type="button" class="st-doctab-close" id="st-doctab-close" title="Close Place (Ctrl+W)">×</button>
          </div>
          <div class="st-docstrip-spacer"></div>
        </div>
        <div class="st-workspace" id="st-workspace">
          <aside class="st-left-col" id="st-left-col" hidden>
            <section class="st-dock-panel st-dock-toolbox" id="st-dock-toolbox">
              <div class="st-dock-titlebar">
                <span>Toolbox</span>
                <button type="button" class="st-dock-close" data-close-dock="toolbox" title="Close Toolbox">×</button>
              </div>
              <div class="st-tb-tabs" id="st-tb-tabs" role="tablist" aria-label="Toolbox Tabs">
                <button type="button" class="st-tb-tab is-active" data-tb-tab="marketplace" role="tab">Marketplace</button>
                <button type="button" class="st-tb-tab" data-tb-tab="inventory" role="tab">Inventory</button>
                <button type="button" class="st-tb-tab" data-tb-tab="recent" role="tab">Recent</button>
                <button type="button" class="st-tb-tab" data-tb-tab="creations" role="tab">Creations</button>
              </div>
              <div class="st-tb-controls" id="st-tb-controls">
                <select class="st-tb-select" id="st-tb-category" aria-label="Toolbox Category">
                  <option value="models">Models</option>
                  <option value="decals">Decals</option>
                  <option value="audio">Audio</option>
                  <option value="meshes">Meshes</option>
                  <option value="plugins">Plugins</option>
                </select>
                <input type="search" class="st-tb-search" id="st-tb-search" placeholder="Search Toolbox..." autocomplete="off" />
                <div class="st-tb-meta">
                  <span id="st-tb-status">Ready</span>
                  <span id="st-tb-count"></span>
                </div>
              </div>
              <div class="st-tb-list" id="st-tb-list"></div>
            </section>
          </aside>
          <div class="st-split-v" id="st-split-left" hidden></div>
          <div class="st-center-col">
            <div class="st-viewport-wrap" id="st-viewport-wrap">
              <canvas id="studio-canvas" tabindex="0"></canvas>
            </div>
            <div class="st-split-h" id="st-split-output" hidden></div>
            <section class="st-dock-panel st-dock-output" id="st-dock-output" hidden>
              <div class="st-dock-titlebar">
                <span>Output</span>
                <button type="button" class="st-dock-close" data-close-dock="output" title="Close Output">×</button>
              </div>
              <div class="st-output-toolbar" id="st-output-toolbar">
                <input type="search" class="st-output-filter" id="st-output-filter" placeholder="Filter..." autocomplete="off" aria-label="Filter Output" />
                <div class="st-output-levels" role="group" aria-label="Message levels">
                  <button type="button" class="st-output-lvl is-active" data-out-level="all">All</button>
                  <button type="button" class="st-output-lvl" data-out-level="print">Print</button>
                  <button type="button" class="st-output-lvl" data-out-level="info">Info</button>
                  <button type="button" class="st-output-lvl" data-out-level="warning">Warning</button>
                  <button type="button" class="st-output-lvl" data-out-level="error">Error</button>
                </div>
                <div class="st-output-actions">
                  <button type="button" class="st-output-clear" id="st-output-clear" title="Clear Output">Clear Output</button>
                  <div class="st-output-opts-wrap">
                    <button type="button" class="st-output-opts-btn" id="st-output-opts-btn" title="Output Options" aria-haspopup="menu" aria-expanded="false">...</button>
                    <div class="st-output-opts-menu" id="st-output-opts-menu" role="menu" hidden>
                      <label class="st-output-opt-item"><input type="checkbox" id="st-output-opt-ts" checked />Show Timestamp</label>
                      <label class="st-output-opt-item"><input type="checkbox" id="st-output-opt-ctx" />Show Context</label>
                      <label class="st-output-opt-item"><input type="checkbox" id="st-output-opt-clear-play" />Clear Output on Play</label>
                    </div>
                  </div>
                </div>
              </div>
              <div class="st-dock-body st-output-list" id="st-output-list"></div>
            </section>
          </div>
          <div class="st-split-v" id="st-split-right"></div>
          <aside class="st-right-col" id="st-right-col">
            <section class="st-dock-panel st-dock-explorer" id="st-dock-explorer">
              <div class="st-dock-titlebar">
                <span>Explorer</span>
                <button type="button" class="st-dock-close" data-close-dock="explorer" title="Close Explorer">×</button>
              </div>
              <div class="st-dock-body" id="st-explorer-tree"></div>
            </section>
            <div class="st-split-h" id="st-split-props"></div>
            <section class="st-dock-panel st-dock-properties" id="st-dock-properties">
              <div class="st-dock-titlebar">
                <span>Properties</span>
                <button type="button" class="st-dock-close" data-close-dock="properties" title="Close Properties">×</button>
              </div>
              <div class="st-dock-body" id="st-properties-body"></div>
            </section>
          </aside>
        </div>
        <div class="st-cmdbar" id="st-cmdbar">
          <span class="st-cmdbar-prompt">&gt;</span>
          <input type="text" class="st-cmdbar-input" id="st-cmdbar-input" placeholder="Run a command" autocomplete="off" />
          <span class="st-telemetry-pill" id="st-telemetry-pill" style="flex:0 0 auto;font-family:var(--st-mono);font-size:10px;line-height:16px;padding:0 6px;border-radius:3px;border:1px solid var(--st-dock-title-border);color:var(--st-muted);opacity:0.6;white-space:nowrap;user-select:none;" title="Viewport display telemetry">DPR — | — | DRS off | idle</span>
        </div>
      </section>

      <div id="st-modal-layer" hidden></div>
      <div id="st-ctx-layer" hidden></div>
    `;
  }

  appEl.innerHTML = buildShellHtml();

  const fileBtn = document.getElementById('st-file-btn') as HTMLButtonElement;
  const qabEl = document.getElementById('st-qab') as HTMLElement;
  const tabsEl = document.getElementById('st-tabs') as HTMLElement;
  const collabBtn = document.getElementById('st-collab-btn') as HTMLButtonElement;
  const accountBtn = document.getElementById('st-account-btn') as HTMLButtonElement;
  const accountLabel = document.getElementById('st-account-label') as HTMLElement;
  const fileMenuLayer = document.getElementById('st-file-menu-layer') as HTMLElement;
  const accountMenuLayer = document.getElementById('st-account-menu-layer') as HTMLElement;
  const startSection = document.getElementById('studio-start') as HTMLElement;
  const startSidebar = document.getElementById('st-start-sidebar') as HTMLElement;
  const startTitle = document.getElementById('st-start-title') as HTMLElement;
  const startSearch = document.getElementById('st-start-search') as HTMLInputElement;
  const startSubtabs = document.getElementById('st-start-subtabs') as HTMLElement;
  const startGrid = document.getElementById('st-start-grid') as HTMLElement;
  const editorSection = document.getElementById('studio-editor') as HTMLElement;
  const ribbonBody = document.getElementById('st-ribbon-body') as HTMLElement;
  const docTabTitle = document.getElementById('st-doctab-title') as HTMLElement;
  const docTabClose = document.getElementById('st-doctab-close') as HTMLButtonElement;
  const leftCol = document.getElementById('st-left-col') as HTMLElement;
  const splitLeft = document.getElementById('st-split-left') as HTMLElement;
  const tbTabsEl = document.getElementById('st-tb-tabs') as HTMLElement;
  const tbCatSelect = document.getElementById('st-tb-category') as HTMLSelectElement;
  const tbSearchInput = document.getElementById('st-tb-search') as HTMLInputElement;
  const tbStatusEl = document.getElementById('st-tb-status') as HTMLElement;
  const tbCountEl = document.getElementById('st-tb-count') as HTMLElement;
  const tbListEl = document.getElementById('st-tb-list') as HTMLElement;
  const viewportWrap = document.getElementById('st-viewport-wrap') as HTMLElement;
  const canvas = document.getElementById('studio-canvas') as HTMLCanvasElement;
  const ctx = canvas.getContext('2d');
  const rightCol = document.getElementById('st-right-col') as HTMLElement;
  const splitRight = document.getElementById('st-split-right') as HTMLElement;
  const splitProps = document.getElementById('st-split-props') as HTMLElement;
  const splitOutput = document.getElementById('st-split-output') as HTMLElement;
  const dockExplorer = document.getElementById('st-dock-explorer') as HTMLElement;
  const dockProperties = document.getElementById('st-dock-properties') as HTMLElement;
  const dockOutput = document.getElementById('st-dock-output') as HTMLElement;
  const explorerTree = document.getElementById('st-explorer-tree') as HTMLElement;
  const propsBody = document.getElementById('st-properties-body') as HTMLElement;
  const outputList = document.getElementById('st-output-list') as HTMLElement;
  const outputFilterInput = document.getElementById('st-output-filter') as HTMLInputElement;
  const outputToolbar = document.getElementById('st-output-toolbar') as HTMLElement;
  const outputClearBtn = document.getElementById('st-output-clear') as HTMLButtonElement;
  const outputOptsBtn = document.getElementById('st-output-opts-btn') as HTMLButtonElement;
  const outputOptsMenu = document.getElementById('st-output-opts-menu') as HTMLElement;
  const outputOptTs = document.getElementById('st-output-opt-ts') as HTMLInputElement;
  const outputOptCtx = document.getElementById('st-output-opt-ctx') as HTMLInputElement;
  const outputOptClearPlay = document.getElementById('st-output-opt-clear-play') as HTMLInputElement;
  const cmdBar = document.getElementById('st-cmdbar') as HTMLElement;
  const cmdInput = document.getElementById('st-cmdbar-input') as HTMLInputElement;
  const modalLayer = document.getElementById('st-modal-layer') as HTMLElement;
  const ctxLayer = document.getElementById('st-ctx-layer') as HTMLElement;

  const dispatchEvent: StudioUiEventFn = (kind: number, id = 0, arg?: string) => {
    if (!exp) return;
    const argPtr = arg !== undefined ? writeScratchString(arg) : 0;
    exp.rbx_studio_wasm_ui_event(kind, id, argPtr);
    renderUi();
  };

  function setStatus(_msg: string): void {
    // Authentic Roblox Studio 0.578 has no bottom debug status bar.
  }

  function fetchAndLoadPlaceAsset(placeIdStr: string, title?: string): void {
    const pid = placeIdStr.trim();
    if (!pid || pid === '0') return;
    fetch(`/v1/asset/?id=${encodeURIComponent(pid)}`, { credentials: 'same-origin' })
      .then((r) => {
        if (!r.ok) {
          dispatchEvent(27, 0, `/v1/asset/?id=${pid} returned HTTP ${r.status}`);
          return null;
        }
        return r.arrayBuffer();
      })
      .then((ab) => {
        if (!ab) return;
        if (ab.byteLength === 0) {
          dispatchEvent(27, 0, `/v1/asset/?id=${pid} returned empty body`);
          return;
        }
        loadPlaceBytes(new Uint8Array(ab), title || `place-${pid}.rbxl`);
      })
      .catch((err) => {
        const msg = err && err.message ? err.message : String(err);
        dispatchEvent(27, 0, `/v1/asset/?id=${pid} fetch error: ${msg}`);
      });
  }

  function openPlaceInEditor(placeIdStr: string, title?: string, gameIdx = 0): void {
    const pid = placeIdStr.trim();
    if (pid && pid !== '0' && /^\d+$/.test(pid)) {
      activePlaceId = pid;
    }
    const arg = title ? `${pid}|${title}` : pid;
    dispatchEvent(6, gameIdx, arg);
    if (pid && pid !== '0' && /^\d+$/.test(pid)) {
      fetchAndLoadPlaceAsset(pid, title);
    }
  }

  function loadPlaceBytes(bytes: Uint8Array, name: string): void {
    if (!exp || !mem) return;
    exp.rbx_wasm_reset_arena();
    scratchPtr = 0; // arena was reset; force reallocation on next string write
    const ptr = exp.rbx_wasm_alloc(bytes.length);
    if (!ptr) {
      setStatus(`Arena allocation failed for ${name} (${bytes.length} B)`);
      return;
    }
    new Uint8Array(mem.buffer).set(bytes, ptr);
    const ok = exp.rbx_studio_wasm_open_rbxl(ptr, bytes.length);
    const err = readCString(exp.rbx_studio_wasm_get_last_error());
    const msg = ok
      ? `Loaded ${name} (${bytes.length} B, instances=${exp.rbx_studio_wasm_get_instance_count()})`
      : `Failed to load ${name} (${bytes.length} B): ${err || 'unsupported format'}`;
    setStatus(msg);
    dispatchEvent(27, 0, msg.slice(0, 155));
    // Ensure we are on Place Editor screen if a place loaded.
    if (ok && state && state.screen === 0) {
      dispatchEvent(5, 0);
    } else {
      renderUi();
    }
  }

  function renderFileMenu(st: StudioUiState): void {
    if (!st.fileMenuOpen) {
      fileMenuLayer.hidden = true;
      fileMenuLayer.innerHTML = '';
      return;
    }
    const items: { label: string; icon: string; cmd: string; sep?: boolean }[] = [
      { label: 'New', icon: imgIcon(ICON_MAP.fileMenu.new, 16), cmd: 'new' },
      { label: 'Open from File...', icon: imgIcon(ICON_MAP.fileMenu.openFile, 16), cmd: 'open_file' },
      { label: 'Open from Roblox...', icon: imgIcon(ICON_MAP.fileMenu.openRoblox, 16), cmd: 'open_roblox', sep: true },
      { label: 'Save to File', icon: imgIcon(ICON_MAP.fileMenu.save, 16), cmd: 'save_file' },
      { label: 'Save to File As...', icon: imgIcon(ICON_MAP.fileMenu.saveAs, 16), cmd: 'save_as' },
      { label: 'Publish to Roblox', icon: imgIcon(ICON_MAP.fileMenu.publish, 16), cmd: 'publish', sep: true },
      { label: 'Game Settings', icon: imgIcon(ICON_MAP.fileMenu.gameSettings, 16), cmd: 'game_settings' },
      { label: 'Studio Settings', icon: imgIcon(ICON_MAP.fileMenu.studioSettings, 16), cmd: 'studio_settings' },
      { label: 'Beta Features', icon: imgIcon(ICON_MAP.fileMenu.betaFeatures, 16), cmd: 'beta_features' },
      { label: 'Customize Shortcuts', icon: imgIcon(ICON_MAP.fileMenu.shortcuts, 16), cmd: 'customize_shortcuts' },
      { label: 'Manage Plugins', icon: imgIcon(ICON_MAP.fileMenu.plugins, 16), cmd: 'manage_plugins', sep: true },
      { label: 'About Roblox Studio', icon: imgIcon(ICON_MAP.fileMenu.about, 16), cmd: 'about_studio' },
    ];
    const recentHtml =
      st.recent && st.recent.length > 0
        ? st.recent
            .map(
              (r) =>
                `<button type="button" class="st-fm-recent-item" data-fm-recent="${escapeHtml(r)}">${classSpriteHtml('Part', 'part', 'st-class-sprite')}<span>${escapeHtml(r)}</span></button>`,
            )
            .join('')
        : '<div class="st-fm-recent-empty">No recent places yet.</div>';

    fileMenuLayer.innerHTML = `
      <div class="st-file-menu-backdrop" id="st-fm-backdrop"></div>
      <div class="st-file-menu" role="menu" aria-label="File Menu">
        <div class="st-file-menu-cols">
          <div class="st-file-menu-left">
            ${items
              .map(
                (it) =>
                  `<button type="button" class="st-fm-item" data-fm-cmd="${it.cmd}">${it.icon}<span>${escapeHtml(it.label)}</span></button>${it.sep ? '<div class="st-fm-sep"></div>' : ''}`,
              )
              .join('')}
          </div>
          <div class="st-file-menu-divider"></div>
          <div class="st-file-menu-right">
            <div class="st-fm-heading">Recent Games</div>
            ${recentHtml}
          </div>
        </div>
        <div class="st-file-menu-footer">
          <button type="button" class="st-fm-exit" data-fm-cmd="exit">${imgIcon(ICON_MAP.fileMenu.exit, 16)}<span>Exit</span></button>
        </div>
      </div>
    `;
    fileMenuLayer.hidden = false;

    document.getElementById('st-fm-backdrop')?.addEventListener('click', () => {
      dispatchEvent(1, 0, '0');
    });
    fileMenuLayer.querySelectorAll('[data-fm-cmd]').forEach((el) => {
      el.addEventListener('click', () => {
        const cmd = (el as HTMLElement).dataset.fmCmd || '';
        dispatchEvent(1, 0, '0');
        switch (cmd) {
          case 'new':
            dispatchEvent(7, 0);
            break;
          case 'open_file':
            void nativeInput?.openFile();
            break;
          case 'open_roblox':
            dispatchEvent(14, 0, 'open_from_roblox');
            break;
          case 'save_file':
            void nativeInput?.saveFile(false);
            break;
          case 'save_as':
            void nativeInput?.saveFile(true);
            break;
          case 'publish':
            dispatchEvent(14, 0, 'publish_to_roblox');
            break;
          case 'game_settings':
            dispatchEvent(14, 0, 'game_settings');
            break;
          case 'studio_settings':
            dispatchEvent(14, 0, 'studio_settings');
            break;
          case 'beta_features':
            dispatchEvent(14, 0, 'beta_features');
            break;
          case 'customize_shortcuts':
            dispatchEvent(14, 0, 'customize_shortcuts');
            break;
          case 'manage_plugins':
            dispatchEvent(14, 0, 'manage_plugins');
            break;
          case 'about_studio':
            dispatchEvent(14, 0, 'about_studio');
            break;
          case 'exit':
            dispatchEvent(7, 0);
            break;
        }
      });
    });
    fileMenuLayer.querySelectorAll('[data-fm-recent]').forEach((el) => {
      el.addEventListener('click', () => {
        dispatchEvent(1, 0, '0');
        dispatchEvent(5, 0);
      });
    });
  }

  function renderAccountMenu(st: StudioUiState): void {
    if (!st.accountMenuOpen) {
      accountMenuLayer.hidden = true;
      accountMenuLayer.innerHTML = '';
      return;
    }
    const nextTheme = st.theme === 'dark' ? 'Light' : 'Dark';
    accountMenuLayer.innerHTML = `
      <div class="st-file-menu-backdrop" id="st-acc-backdrop"></div>
      <div class="st-account-menu" role="menu">
        <div class="st-account-header">Signed in as <strong>${escapeHtml(st.user || 'Creator')}</strong></div>
        <button type="button" class="st-account-item" id="st-acc-theme">Switch to ${nextTheme} Theme</button>
        <button type="button" class="st-account-item" id="st-acc-settings">Studio Settings</button>
        <div class="st-account-sep"></div>
        <a class="st-account-item" href="/studioc">C++ Recomp (/studioc)</a>
        <a class="st-account-item" href="/studiowin">Windows HLE (/studiowin)</a>
        <a class="st-account-item" href="/studiomac">macOS Studio (/studiomac)</a>
      </div>
    `;
    accountMenuLayer.hidden = false;
    document.getElementById('st-acc-backdrop')?.addEventListener('click', () => dispatchEvent(2, 0, '0'));
    document.getElementById('st-acc-theme')?.addEventListener('click', () => {
      dispatchEvent(2, 0, '0');
      dispatchEvent(12, st.theme === 'dark' ? 0 : 1, st.theme === 'dark' ? 'light' : 'dark');
    });
    document.getElementById('st-acc-settings')?.addEventListener('click', () => {
      dispatchEvent(2, 0, '0');
      dispatchEvent(14, 0, 'studio_settings');
    });
  }

  function bindPlaceThumbFallbacks(): void {
    const fallbackIcon = ICON_MAP.sharedUI.places || ICON_MAP.logo['32'];
    startGrid.querySelectorAll('img.st-card-thumb-real').forEach((imgEl) => {
      imgEl.addEventListener(
        'error',
        () => {
          const box = imgEl.parentElement;
          const pid = Number(box?.getAttribute('data-place-thumb') || 0);
          if (pid > 0) {
            placeThumbCache.delete(pid);
            placeThumbFailed.add(pid);
          }
          if (box) {
            box.innerHTML = imgIcon(fallbackIcon, 64);
          }
        },
        { once: true },
      );
    });
  }

  function fetchPlaceIcons(placeIds: number[]): void {
    const unique: number[] = [];
    const seen = new Set<number>();
    for (const rawId of placeIds) {
      const pid = Number(rawId || 0);
      if (pid <= 0 || seen.has(pid)) continue;
      if (placeThumbCache.has(pid) || placeThumbInflight.has(pid) || placeThumbFailed.has(pid)) {
        continue;
      }
      seen.add(pid);
      unique.push(pid);
    }
    if (!unique.length) return;

    const fallbackIcon = ICON_MAP.sharedUI.places || ICON_MAP.logo['32'];
    for (let i = 0; i < unique.length; i += 50) {
      const batch = unique.slice(i, i + 50);
      for (const pid of batch) placeThumbInflight.add(pid);
      const url = `/stomp/up/thumbnails/v1/places/gameicons?placeIds=${batch.join(',')}&size=256x256&format=Png&isCircular=false`;
      void fetch(url)
        .then((r) => (r.ok ? r.json() : null))
        .then((json: { data?: Array<{ targetId?: number; state?: string; imageUrl?: string }> } | null) => {
          const rows = Array.isArray(json?.data) ? json.data : [];
          for (const row of rows) {
            const tid = Number(row?.targetId || 0);
            if (tid <= 0) continue;
            if (row?.state === 'Completed' && row?.imageUrl) {
              const thumbUrl = rewriteToolboxThumbUrl(row.imageUrl);
              if (!thumbUrl) continue;
              placeThumbCache.set(tid, thumbUrl);
              startGrid.querySelectorAll(`[data-place-thumb="${tid}"]`).forEach((box) => {
                const img = document.createElement('img');
                img.className = 'st-card-thumb-real';
                img.src = thumbUrl;
                img.alt = '';
                img.decoding = 'async';
                img.loading = 'lazy';
                img.addEventListener(
                  'error',
                  () => {
                    placeThumbCache.delete(tid);
                    placeThumbFailed.add(tid);
                    box.innerHTML = imgIcon(fallbackIcon, 64);
                  },
                  { once: true },
                );
                box.innerHTML = '';
                box.appendChild(img);
              });
            } else {
              placeThumbFailed.add(tid);
            }
          }
        })
        .catch(() => {
          // leave neutral placeholder in place on network error
        })
        .finally(() => {
          for (const pid of batch) placeThumbInflight.delete(pid);
        });
    }
  }

  function renderStartPage(st: StudioUiState): void {
    const navItems = [
      { id: 0, label: 'New', icon: imgIcon(ICON_MAP.startSidebar.new, 32) },
      { id: 1, label: 'My Games', icon: imgIcon(ICON_MAP.startSidebar.myGames, 32) },
      { id: 2, label: 'Recent', icon: imgIcon(ICON_MAP.startSidebar.recent, 32) },
      { id: 3, label: 'Archive', icon: imgIcon(ICON_MAP.startSidebar.archive, 32) },
    ];
    startSidebar.innerHTML = navItems
      .map(
        (n) =>
          `<button type="button" class="st-start-nav-btn${st.startNav === n.id ? ' is-active' : ''}" data-start-nav="${n.id}">${n.icon}<span>${n.label}</span></button>`,
      )
      .join('');
    startSidebar.querySelectorAll('[data-start-nav]').forEach((el) => {
      el.addEventListener('click', () => {
        dispatchEvent(3, Number((el as HTMLElement).dataset.startNav || 0));
      });
    });

    const navLabel = navItems[st.startNav]?.label || 'New';
    startTitle.textContent = navLabel;

    if (st.startNav === 0) {
      startSubtabs.hidden = false;
      const subs = ['All Templates', 'Theme', 'Gameplay'];
      startSubtabs.innerHTML = subs
        .map(
          (lbl, idx) =>
            `<button type="button" class="st-subtab-btn${st.startSubtab === idx ? ' is-active' : ''}" data-subtab="${idx}">${lbl}</button>`,
        )
        .join('');
      startSubtabs.querySelectorAll('[data-subtab]').forEach((el) => {
        el.addEventListener('click', () => {
          dispatchEvent(4, Number((el as HTMLElement).dataset.subtab || 0));
        });
      });

      const q = (st.search || '').trim().toLowerCase();
      const filtered = (st.templates || []).filter((t) => {
        if (st.startSubtab === 1 && t.category !== 'Theme') return false;
        if (st.startSubtab === 2 && t.category !== 'Gameplay') return false;
        if (q && !t.name.toLowerCase().includes(q)) return false;
        return true;
      });
      startGrid.innerHTML = filtered.length
        ? filtered
            .map(
              (t) =>
                `<button type="button" class="st-card" data-open-template="${t.id}">
                  ${templateThumbHtml(t)}
                  <div class="st-card-body">
                    <div class="st-card-name">${escapeHtml(t.name)}</div>
                  </div>
                </button>`,
            )
            .join('')
        : '<div class="st-start-empty">No templates match your search.</div>';

      startGrid.querySelectorAll('[data-open-template]').forEach((el) => {
        el.addEventListener('click', () => {
          const id = Number((el as HTMLElement).dataset.openTemplate || 0);
          const tmpl = (st.templates || []).find((t) => t.id === id);
          const pid = tmpl ? templatePlaceId(tmpl) : 0;
          if (pid > 0) activePlaceId = String(pid);
          dispatchEvent(5, id);
          if (pid > 0) {
            fetchAndLoadPlaceAsset(String(pid), tmpl?.name);
          }
        });
      });
      bindPlaceThumbFallbacks();
      fetchPlaceIcons(filtered.map(templatePlaceId));
    } else if (st.startNav === 1) {
      startSubtabs.hidden = true;
      const q = (st.search || '').trim().toLowerCase();
      const games = (st.games || []).filter(
        (g) => !q || g.name.toLowerCase().includes(q),
      );
      const fallbackIcon = ICON_MAP.sharedUI.places || ICON_MAP.logo['32'];
      startGrid.innerHTML = games.length
        ? games
            .map(
              (g, idx) =>
                `<button type="button" class="st-card" data-open-game="${escapeHtml(String(g.placeId))}" data-open-game-idx="${idx}" data-open-game-title="${escapeHtml(g.name)}">
                  ${placeThumbHtml(g.placeId, fallbackIcon)}
                  <div class="st-card-body">
                    <div class="st-card-name">${escapeHtml(g.name)}</div>
                  </div>
                </button>`,
            )
            .join('')
        : '<div class="st-start-empty">No published games found for this account yet. Open a template under New or drag an .rbxl file in.</div>';

      startGrid.querySelectorAll('[data-open-game]').forEach((el) => {
        el.addEventListener('click', () => {
          const ds = (el as HTMLElement).dataset;
          const pidStr = String(ds.openGame || '0');
          const gameIdx = Number(ds.openGameIdx || 0);
          const title = ds.openGameTitle || undefined;
          openPlaceInEditor(pidStr, title, gameIdx);
        });
      });
      bindPlaceThumbFallbacks();
      fetchPlaceIcons(games.map((g) => g.placeId));
    } else if (st.startNav === 2) {
      startSubtabs.hidden = true;
      const rec = st.recent || [];
      startGrid.innerHTML = rec.length
        ? rec
            .map(
              (name) =>
                `<button type="button" class="st-card" data-open-template="0">
                  <div class="st-card-thumb">${imgIcon(ICON_MAP.startSidebar.recent, 64)}</div>
                  <div class="st-card-body">
                    <div class="st-card-name">${escapeHtml(name)}</div>
                  </div>
                </button>`,
            )
            .join('')
        : '<div class="st-start-empty">No recent places yet.</div>';
      startGrid.querySelectorAll('[data-open-template]').forEach((el) => {
        el.addEventListener('click', () => dispatchEvent(5, 0));
      });
    } else {
      startSubtabs.hidden = true;
      startGrid.innerHTML = '<div class="st-start-empty">Archive is empty.</div>';
    }
  }

  function saveToolboxRecent(): void {
    try {
      window.localStorage.setItem(TOOLBOX_RECENT_KEY, JSON.stringify(toolboxRecent.slice(0, 30)));
    } catch {
      // ignore storage errors
    }
  }

  function recordToolboxRecent(item: ToolboxItem): void {
    const entry: ToolboxItem = { ...item, category: item.category || toolboxCat };
    toolboxRecent = [entry, ...toolboxRecent.filter((r) => r.assetId !== entry.assetId)].slice(0, 30);
    saveToolboxRecent();
  }

  function rewriteToolboxThumbUrl(raw: string | undefined): string {
    const s = String(raw || '').trim();
    if (!s) return '';
    if (s.startsWith('/')) {
      if (!s.startsWith('//')) return s;
    }
    const candidate = s.startsWith('//') ? `https:${s}` : s;
    try {
      const u = new URL(candidate);
      if (u.protocol !== 'https:' && u.protocol !== 'http:') return s;
      const host = u.hostname.toLowerCase();
      if (host === 'tr.rbxcdn.com') {
        return `/stomp/up/tr${u.pathname}${u.search}${u.hash}`;
      }
      if (host === 'thumbnails.rbxcdn.com') {
        return `/stomp/up/thumb${u.pathname}${u.search}${u.hash}`;
      }
    } catch {
      // leave malformed URLs untouched so fallback icon can handle them
    }
    return s;
  }

  function toolboxFallbackIcon(cat: ToolboxCategory): string {
    if (cat === 'audio') return ICON_MAP.sharedUI.audio || '/studio-icons/shared_audio.png';
    if (cat === 'plugins') return '/studio-icons/ribbon_manageplugins_32.png';
    if (cat === 'decals') return '/studio-icons/ribbon_imagelabel_32.png';
    if (cat === 'meshes') return '/studio-icons/ribbon_part_32.png';
    return '/studio-icons/ribbon_toolbox_32.png';
  }

  function renderToolbox(): void {
    leftCol.hidden = !toolboxOpen;
    splitLeft.hidden = !toolboxOpen;
    if (!toolboxOpen) return;
    leftCol.style.flexBasis = `${leftDockWidth}px`;
    leftCol.style.width = `${leftDockWidth}px`;

    tbTabsEl.querySelectorAll('[data-tb-tab]').forEach((el) => {
      const t = (el as HTMLElement).dataset.tbTab as ToolboxTab;
      el.classList.toggle('is-active', t === toolboxTab);
    });
    tbCatSelect.value = toolboxCat;
    if (document.activeElement !== tbSearchInput) {
      tbSearchInput.value = toolboxQuery;
    }

    const items =
      toolboxTab === 'recent'
        ? toolboxRecent.filter((it) => {
            const q = toolboxQuery.trim().toLowerCase();
            if (!q) return true;
            return (
              (it.name || '').toLowerCase().includes(q) ||
              (it.creatorName || '').toLowerCase().includes(q)
            );
          })
        : toolboxItems;

    if (toolboxTab === 'recent') {
      tbStatusEl.textContent = 'Recent insertions';
    } else if (toolboxLoading) {
      tbStatusEl.textContent = 'Searching...';
    } else if (toolboxSource === 'live') {
      tbStatusEl.textContent = `Live · ${TOOLBOX_CAT_LABELS[toolboxCat]}`;
    } else if (toolboxSource === 'local') {
      tbStatusEl.textContent = `Catalog · ${TOOLBOX_CAT_LABELS[toolboxCat]}`;
    } else {
      tbStatusEl.textContent = TOOLBOX_CAT_LABELS[toolboxCat];
    }
    tbCountEl.textContent = items.length ? `${items.length} items` : '';

    if (toolboxTab !== 'recent' && toolboxLoading && items.length === 0) {
      tbListEl.innerHTML = `<div class="st-tb-empty">Loading ${escapeHtml(TOOLBOX_CAT_LABELS[toolboxCat])}...</div>`;
      return;
    }

    if (!items.length) {
      const msg =
        toolboxTab === 'recent'
          ? 'No recently inserted assets yet. Click any item in Marketplace to insert it.'
          : toolboxQuery.trim()
            ? `No ${TOOLBOX_CAT_LABELS[toolboxCat].toLowerCase()} match "${escapeHtml(toolboxQuery.trim())}".`
            : `No ${TOOLBOX_CAT_LABELS[toolboxCat].toLowerCase()} available.`;
      tbListEl.innerHTML = `<div class="st-tb-empty">${msg}</div>`;
      return;
    }

    const fallbackSrc = toolboxFallbackIcon(toolboxCat);
    tbListEl.innerHTML = `<div class="st-tb-grid">${items
      .map((it, idx) => {
        const creator = it.creatorName || 'Roblox';
        const rawThumb = rewriteToolboxThumbUrl(it.thumbnailUrl);
        const thumb = rawThumb
          ? `<img src="${escapeHtml(rawThumb)}" alt="" loading="lazy" draggable="false" data-tb-fallback="${escapeHtml(fallbackSrc)}" />`
          : `<img src="${escapeHtml(fallbackSrc)}" alt="" draggable="false" class="is-fallback" />`;
        return `<button type="button" class="st-tb-card" draggable="true" data-tb-idx="${idx}" title="${escapeHtml(it.name)} — Click or drag into viewport to insert">
            <div class="st-tb-thumb">${thumb}</div>
            <div class="st-tb-name">${escapeHtml(it.name)}</div>
            <div class="st-tb-sub">${escapeHtml(creator)}</div>
          </button>`;
      })
      .join('')}</div>`;

    tbListEl.querySelectorAll('img[data-tb-fallback]').forEach((imgEl) => {
      imgEl.addEventListener('error', () => {
        const im = imgEl as HTMLImageElement;
        const fb = im.dataset.tbFallback || fallbackSrc;
        if (im.src.endsWith(fb)) return;
        im.src = fb;
        im.classList.add('is-fallback');
      });
    });

    tbListEl.querySelectorAll('[data-tb-idx]').forEach((el) => {
      el.addEventListener('dragstart', (ev) => {
        const de = ev as DragEvent;
        const idx = Number((el as HTMLElement).dataset.tbIdx || 0);
        const item = items[idx];
        if (!item || !de.dataTransfer) return;
        const payload = { ...item, category: item.category || toolboxCat };
        de.dataTransfer.setData('application/x-roblox-toolbox', JSON.stringify(payload));
        de.dataTransfer.effectAllowed = 'copy';
      });
      el.addEventListener('click', () => {
        const idx = Number((el as HTMLElement).dataset.tbIdx || 0);
        const item = items[idx];
        if (!item) return;
        void insertToolboxItem(item, 0, 0, 0);
      });
    });
  }

  function logOutput(msg: string): void {
    dispatchEvent(27, 0, msg.slice(0, 155));
  }

  function raycastGroundPlane(clientX: number, clientY: number): Vec3 {
    const cam = state?.camera;
    if (!cam) return { x: 0, y: 0, z: 0 };
    const rect = viewportWrap.getBoundingClientRect();
    const w = Math.max(1, rect.width);
    const h = Math.max(1, rect.height);
    const nx = clientX - rect.left - w * 0.5;
    const ny = h * 0.5 - (clientY - rect.top);
    const basis = makeCameraBasis(cam);
    const focal = (h * 0.5) / Math.max(0.12, Math.tan((cam.fovY || 1.2217) * 0.5));
    const dir = norm3({
      x: basis.forward.x * focal + basis.right.x * nx + basis.up.x * ny,
      y: basis.forward.y * focal + basis.right.y * nx + basis.up.y * ny,
      z: basis.forward.z * focal + basis.right.z * nx + basis.up.z * ny,
    });
    if (Math.abs(dir.y) < 1e-4) return { x: 0, y: 0, z: 0 };
    const t = -basis.pos.y / dir.y;
    if (t <= 0 || t > 1000) return { x: 0, y: 0, z: 0 };
    const hitX = Math.max(-128, Math.min(128, basis.pos.x + dir.x * t));
    const hitZ = Math.max(-128, Math.min(128, basis.pos.z + dir.z * t));
    return { x: hitX, y: 0, z: hitZ };
  }

  async function insertToolboxItem(item: ToolboxItem, dropX: number, dropY: number, dropZ: number): Promise<void> {
    if (!exp || !mem) return;
    const cat = item.category || toolboxCat;
    const assetId = Number(item.assetId || 0);
    const assetTypeId = Number(item.assetTypeId || 0);
    const cleanName = String(item.name || '').trim().slice(0, 44);

    if (assetTypeId === 3 || cat === 'audio') {
      dispatchEvent(24, 0, 'Sound');
      const selId = state?.selectedId || 0;
      if (selId >= 100) {
        if (cleanName) dispatchEvent(16, selId, cleanName);
        if (assetId > 0) dispatchEvent(19, selId, `soundId=rbxassetid://${assetId}`);
      }
      recordToolboxRecent({ ...item, category: cat });
      if (toolboxTab === 'recent') renderToolbox();
      return;
    }

    if (assetTypeId === 13 || cat === 'decals') {
      dispatchEvent(24, 0, 'Decal');
      const selId = state?.selectedId || 0;
      if (selId >= 100) {
        if (cleanName) dispatchEvent(16, selId, cleanName);
        if (assetId > 0) dispatchEvent(19, selId, `texture=rbxassetid://${assetId}`);
      }
      recordToolboxRecent({ ...item, category: cat });
      if (toolboxTab === 'recent') renderToolbox();
      return;
    }

    if (assetId <= 0) {
      logOutput(`Toolbox error: invalid assetId for "${cleanName || 'asset'}"`);
      return;
    }

    let bytes: Uint8Array;
    try {
      const resp = await fetch(`/v1/asset/?id=${encodeURIComponent(String(assetId))}`);
      if (!resp.ok) {
        logOutput(`Failed to fetch asset ${assetId} (${cleanName || cat}): HTTP ${resp.status}`);
        return;
      }
      const ab = await resp.arrayBuffer();
      if (!ab || ab.byteLength === 0) {
        logOutput(`Asset ${assetId} (${cleanName || cat}) returned empty response`);
        return;
      }
      bytes = new Uint8Array(ab);
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Failed to fetch asset ${assetId} (${cleanName || cat}): ${msg}`);
      return;
    }

    exp.rbx_wasm_reset_arena();
    scratchPtr = 0;
    const ptr = exp.rbx_wasm_alloc(bytes.length);
    if (!ptr) {
      logOutput(`Arena allocation failed for asset ${assetId} (${bytes.length} B)`);
      return;
    }
    new Uint8Array(mem.buffer).set(bytes, ptr);
    const rootId = exp.rbx_studio_wasm_insert_rbxm(ptr, bytes.length, dropX, dropY, dropZ);
    if (!rootId) {
      const err = readCString(exp.rbx_studio_wasm_get_last_error());
      logOutput(`Failed to insert asset ${assetId} (${cleanName || cat}): ${err || 'parse error'}`);
      return;
    }
    recordToolboxRecent({ ...item, category: cat });
    renderUi();
    if (toolboxTab === 'recent') renderToolbox();
  }

  async function loadLocalToolboxDataset(cat: ToolboxCategory): Promise<ToolboxItem[]> {
    const cached = toolboxCache.get(cat);
    if (cached) return cached;
    try {
      const resp = await fetch(`/data/toolbox/${cat}.json`);
      if (!resp.ok) return [];
      const json = await resp.json();
      const rows: ToolboxItem[] = Array.isArray(json)
        ? json
        : Array.isArray(json?.data)
          ? json.data
          : [];
      const normalized = rows.map((r) => ({
        ...r,
        thumbnailUrl: rewriteToolboxThumbUrl(r.thumbnailUrl),
        category: cat,
      }));
      toolboxCache.set(cat, normalized);
      return normalized;
    } catch {
      return [];
    }
  }

  async function fetchToolboxItems(): Promise<void> {
    if (toolboxTab === 'recent') {
      toolboxLoading = false;
      renderToolbox();
      return;
    }
    const seq = ++toolboxSeq;
    const cat = toolboxCat;
    const kw = toolboxQuery.trim();
    toolboxLoading = true;
    renderToolbox();

    let loaded: ToolboxItem[] | null = null;
    let src: 'live' | 'local' = 'live';
    try {
      const qs = new URLSearchParams({
        category: TOOLBOX_CAT_QUERY[cat],
        keyword: kw,
      });
      const resp = await fetch(`/toolbox-service/v1/search/items/details?${qs.toString()}`, {
        credentials: 'same-origin',
      });
      if (resp.ok) {
        const json = await resp.json();
        const rows = Array.isArray(json) ? json : Array.isArray(json?.data) ? json.data : null;
        if (rows && rows.length > 0) {
          loaded = rows.map((r: any) => ({
            assetId: Number(r.assetId || r.id || r.asset?.id || 0),
            assetTypeId: Number(r.assetTypeId || r.asset?.typeId || 0),
            name: String(r.name || r.asset?.name || 'Untitled'),
            description: String(r.description || r.asset?.description || ''),
            creatorName: String(r.creatorName || r.creator?.name || 'Roblox'),
            creatorVerified: Boolean(r.creatorVerified || r.creator?.hasVerifiedBadge),
            voteUp: Number(r.voteUp || r.voting?.upVotes || 0),
            voteDown: Number(r.voteDown || r.voting?.downVotes || 0),
            thumbnailUrl: rewriteToolboxThumbUrl(r.thumbnailUrl),
            category: cat,
          }));
        }
      }
    } catch {
      // fall through to local dataset
    }

    if (!loaded) {
      src = 'local';
      const all = await loadLocalToolboxDataset(cat);
      const q = kw.toLowerCase();
      loaded = q
        ? all.filter(
            (it) =>
              (it.name || '').toLowerCase().includes(q) ||
              (it.description || '').toLowerCase().includes(q) ||
              (it.creatorName || '').toLowerCase().includes(q),
          )
        : all;
    }

    if (seq !== toolboxSeq) return;
    toolboxItems = loaded;
    toolboxSource = src;
    toolboxLoading = false;
    renderToolbox();
  }

  function toggleToolbox(force?: boolean): void {
    toolboxOpen = force !== undefined ? force : !toolboxOpen;
    renderToolbox();
    if (toolboxOpen && toolboxTab !== 'recent' && toolboxItems.length === 0) {
      void fetchToolboxItems();
    }
    if (state) renderRibbon(state);
  }

  function isSimStartBtn(id: string, lbl: string): boolean {
    return (
      id === 'playGameActionGroup' ||
      id === 'simulationToggleAccuratePlaySoloAction' ||
      id === 'simulationRunAction' ||
      lbl === 'Play' ||
      lbl === 'Run' ||
      lbl === 'Current'
    );
  }

  function isSimPauseBtn(id: string, lbl: string): boolean {
    return (
      id === 'simulationPauseActionV2' ||
      id === 'simulationResumeActionV2' ||
      lbl === 'Pause' ||
      lbl === 'Resume'
    );
  }

  function isSimStopBtn(id: string, lbl: string): boolean {
    return id === 'simulationResetAction' || lbl === 'Stop';
  }

  function isSimulationRunning(st?: StudioUiState | null): boolean {
    return playMode || Boolean(st?.running);
  }

  function startPlayViewport(): void {
    if (playMode && playIframe) {
      playIframe.focus();
      return;
    }
    ensureLiveChannel();
    clearLiveRoomState();
    if (outputClearOnPlay) {
      clearOutputEntries();
    }
    playMode = true;
    viewportWrap.classList.toggle('is-playing', true);
    liveTelemetryStage = 'booting';
    updateTelemetryPill();
    const pid = Number(activePlaceId) > 0 ? activePlaceId : '1818';
    const placeName = state?.placeTitle || 'Baseplate';
    const src = `/play-frame?placeId=${encodeURIComponent(pid)}&placeName=${encodeURIComponent(placeName)}&roomId=studio-${encodeURIComponent(pid)}&embed=studio`;
    if (playIframe) {
      playIframe.remove();
      playIframe = null;
    }
    const iframe = document.createElement('iframe');
    iframe.id = 'st-play-iframe';
    iframe.className = 'st-play-iframe';
    iframe.src = src;
    iframe.tabIndex = 0;
    iframe.setAttribute(
      'allow',
      'fullscreen; gamepad; autoplay; microphone; screen-wake-lock; keyboard-lock; clipboard-read; clipboard-write',
    );
    iframe.allowFullscreen = true;
    iframe.addEventListener('load', () => {
      if (playMode && playIframe === iframe) {
        iframe.focus();
      }
    });
    canvas.hidden = true;
    viewportWrap.appendChild(iframe);
    playIframe = iframe;
    iframe.focus();
    livePollTimer = window.setInterval(() => {
      void pollLiveRoom();
    }, 1500);
  }

  function stopPlayViewport(): void {
    playMode = false;
    viewportWrap.classList.toggle('is-playing', false);
    clearLiveRoomState();
    resetTelemetryPill();
    if (playIframe) {
      playIframe.remove();
      playIframe = null;
    }
    canvas.hidden = false;
    if (state) {
      renderExplorer(state);
      renderProperties(state);
      renderRibbon(state);
    }
  }

  function isUnimplementedRibbonBtn(b: StudioRibbonBtn): boolean {
    const lbl = (b.label || '').trim().toLowerCase();
    const id = (b.id || '').trim().toLowerCase();
    const act = (b.action || '').trim().toLowerCase();
    if (
      lbl === 'terrain editor' ||
      id.includes('terraineditor') ||
      act.includes('terraineditor') ||
      act === 'toggleterraintoolsdockaction'
    ) {
      return true;
    }
    if (
      lbl === 'material generator' ||
      id.includes('materialgenerator') ||
      act.includes('materialgenerator')
    ) {
      return true;
    }
    if (
      lbl === 'import 3d' ||
      id.includes('import3d') ||
      act.includes('import3d')
    ) {
      return true;
    }
    if (
      lbl === 'team test' ||
      id === 'startteamtestaction' ||
      act === 'startteamtestaction' ||
      id.includes('teamtest') ||
      act.includes('teamtest')
    ) {
      return true;
    }
    if (
      lbl === 'collaborate' ||
      lbl === 'team create' ||
      id.includes('collaborate') ||
      act.includes('collaborate') ||
      id.includes('teamcreate') ||
      act.includes('teamcreate')
    ) {
      return true;
    }
    return false;
  }

  function renderRibbonBtn(b: StudioRibbonBtn, st: StudioUiState, small: boolean): string {
    const gizmoMap: Record<string, number> = {
      advArrowToolAction: 0,
      advTranslateAction: 1,
      resizeAction: 2,
      advRotateAction: 3,
      Select: 0,
      Move: 1,
      Scale: 2,
      Rotate: 3,
    };
    const gIdx = (b.action && gizmoMap[b.action]) ?? gizmoMap[b.label];
    const isGizmoActive = gIdx !== undefined && st.gizmoTool === gIdx;
    const isToolboxActive = (b.action === 'luaToolboxAction' || b.id === 'luaToolboxAction' || b.label === 'Toolbox') && toolboxOpen;
    const running = isSimulationRunning(st);
    const isStart = isSimStartBtn(b.id, b.label);
    const isPause = isSimPauseBtn(b.id, b.label);
    const isStop = isSimStopBtn(b.id, b.label);
    const isUnimpl = isUnimplementedRibbonBtn(b);
    const isDisabled = isUnimpl || (running ? isStart : isPause || isStop);
    const titleAttr = isUnimpl ? ' title="Not wired to engine yet"' : '';
    const sz = small ? 16 : 32;
    const iconSrc = ribbonIconUrl(b, sz);
    const cls = small ? 'st-rib-btn-small' : 'st-rib-btn st-rib-large-btn';
    return `<button type="button" class="${cls}${b.active || isGizmoActive || isToolboxActive ? ' is-active' : ''}" data-rib-verb="${b.verb}" data-rib-label="${escapeHtml(b.label)}" data-rib-action="${escapeHtml(b.action || '')}" data-rib-id="${escapeHtml(b.id)}"${isDisabled ? ' disabled aria-disabled="true"' : ''}${titleAttr}>${imgIcon(iconSrc, sz)}<span>${escapeHtml(b.label)}</span></button>`;
  }

  function renderRibbon(st: StudioUiState): void {
    const groups = st.ribbonGroups?.[st.activeTab] || [];
    ribbonBody.innerHTML = groups
      .map((grp) => {
        const itemsHtml: string[] = [];
        const btns = grp.buttons || [];
        let i = 0;
        while (i < btns.length) {
          const b = btns[i];
          if (b.size === 'small') {
            const col: string[] = [];
            while (i < btns.length && btns[i].size === 'small' && col.length < 3) {
              col.push(renderRibbonBtn(btns[i], st, true));
              i++;
            }
            itemsHtml.push(`<div class="st-rib-small-col">${col.join('')}</div>`);
          } else {
            itemsHtml.push(renderRibbonBtn(b, st, false));
            i++;
          }
        }
        return `<div class="st-ribbon-group">
            <div class="st-ribbon-group-btns">${itemsHtml.join('')}</div>
            <div class="st-ribbon-group-label">${escapeHtml(grp.name)}</div>
          </div>`;
      })
      .join('');

    ribbonBody.querySelectorAll('.st-rib-btn, .st-rib-btn-small').forEach((el) => {
      el.addEventListener('click', () => {
        const htmlEl = el as HTMLButtonElement;
        if (htmlEl.disabled || htmlEl.hasAttribute('disabled')) return;
        const lbl = htmlEl.dataset.ribLabel || '';
        const action = htmlEl.dataset.ribAction || htmlEl.dataset.ribId || '';
        const id = htmlEl.dataset.ribId || '';
        const verb = Number(htmlEl.dataset.ribVerb || 0);
        const running = isSimulationRunning(state);
        if (action === 'luaToolboxAction' || id === 'luaToolboxAction' || lbl === 'Toolbox') {
          toggleToolbox();
        } else if (isSimStartBtn(id, lbl)) {
          if (running) return;
          startPlayViewport();
          dispatchEvent(9, 24);
        } else if (isSimPauseBtn(id, lbl)) {
          if (!running) return;
          dispatchEvent(9, verb || 24);
        } else if (isSimStopBtn(id, lbl)) {
          if (!running) return;
          stopPlayViewport();
          dispatchEvent(9, 25);
        } else if (action === 'advArrowToolAction' || lbl === 'Select') dispatchEvent(25, 0);
        else if (action === 'advTranslateAction' || lbl === 'Move') dispatchEvent(25, 1);
        else if (action === 'resizeAction' || lbl === 'Scale') dispatchEvent(25, 2);
        else if (action === 'advRotateAction' || lbl === 'Rotate') {
          dispatchEvent(25, 3);
          if (playMode && selectedLivePartId !== null) {
            const live = liveDynParts.find((p) => p.id === selectedLivePartId);
            if (live) {
              const nextYaw = (live.yaw ?? 0) + Math.PI / 4;
              void updateLivePart(live.id, { yaw: nextYaw });
              logOutput(`Rotated ${live.name} (#${live.id}) yaw=${fmtNum(nextYaw)} rad`);
            }
          }
        }
        else if (action === 'toggleBasicObjectsDockAction' || lbl === 'Insert Object') dispatchEvent(14, 0, 'insert_object');
        else if (action === 'managePluginsAction' || lbl === 'Manage Plugins') dispatchEvent(14, 0, 'manage_plugins');
        else if (action === 'luaGameSettingsAction' || lbl === 'Game Settings') dispatchEvent(14, 0, 'game_settings');
        else if (
          playMode &&
          (action === 'placePartAction' ||
            action === 'PartLargeAction' ||
            id === 'placePartAction' ||
            id === 'PartLargeAction' ||
            lbl === 'Part')
        ) {
          void spawnLivePart({ nearPlayer: true, shape: 1 });
        } else if (
          playMode &&
          (action === 'SphereLargeAction' || id === 'SphereLargeAction' || lbl === 'Sphere' || lbl === 'Ball')
        ) {
          void spawnLivePart({ name: 'Sphere', nearPlayer: true, shape: 0, sx: 2, sy: 2, sz: 2 });
        } else if (
          playMode &&
          (action === 'CylinderLargeAction' || id === 'CylinderLargeAction' || lbl === 'Cylinder')
        ) {
          void spawnLivePart({ name: 'Cylinder', nearPlayer: true, shape: 2, sx: 2, sy: 4, sz: 2 });
        } else if (
          playMode &&
          (action === 'deleteSelectedAction' ||
            id === 'deleteSelectedAction' ||
            lbl === 'Delete' ||
            action === 'cutAction' ||
            id === 'cutAction' ||
            lbl === 'Cut')
        ) {
          if (selectedLivePartId !== null) {
            const live = liveDynParts.find((p) => p.id === selectedLivePartId);
            if (live && (action === 'cutAction' || id === 'cutAction' || lbl === 'Cut')) {
              copiedLivePart = { ...live };
            }
            void deleteLivePart(selectedLivePartId);
          } else {
            dispatchEvent(9, verb);
          }
        } else if (
          playMode &&
          (action === 'copyAction' || id === 'copyAction' || lbl === 'Copy')
        ) {
          const live = selectedLivePartId !== null ? liveDynParts.find((p) => p.id === selectedLivePartId) : null;
          if (live) {
            copiedLivePart = { ...live };
            logOutput(`Copied ${live.name} (#${live.id})`);
          } else {
            dispatchEvent(9, verb);
          }
        } else if (
          playMode &&
          (action === 'duplicateSelectionAction' ||
            id === 'duplicateSelectionAction' ||
            lbl === 'Duplicate')
        ) {
          const live = selectedLivePartId !== null ? liveDynParts.find((p) => p.id === selectedLivePartId) : null;
          if (live) {
            void duplicateLivePart(live);
          } else {
            dispatchEvent(9, verb);
          }
        } else if (
          playMode &&
          (action === 'pasteAction' || id === 'pasteAction' || lbl === 'Paste')
        ) {
          const src =
            copiedLivePart ||
            (selectedLivePartId !== null ? liveDynParts.find((p) => p.id === selectedLivePartId) : null);
          if (src) {
            void duplicateLivePart(src);
          } else {
            dispatchEvent(9, verb);
          }
        } else if (
          playMode &&
          (action === 'anchorAction' || id === 'anchorAction' || lbl === 'Anchor') &&
          selectedLivePartId !== null
        ) {
          const live = liveDynParts.find((p) => p.id === selectedLivePartId);
          if (live) {
            void updateLivePart(live.id, { anchored: !live.anchored });
          }
        } else if (
          playMode &&
          (action === 'actionColorSelector' || lbl === 'Color') &&
          selectedLivePartId !== null
        ) {
          const live = liveDynParts.find((p) => p.id === selectedLivePartId);
          if (live) {
            const existing = document.getElementById('st-live-prop-color') as HTMLInputElement | null;
            if (existing) {
              existing.click();
            } else {
              const picker = document.createElement('input');
              picker.type = 'color';
              picker.value = rgbToHex(live.r, live.g, live.b);
              picker.style.position = 'fixed';
              picker.style.left = '-9999px';
              document.body.appendChild(picker);
              picker.addEventListener('change', () => {
                const rgb = hexToRgb(picker.value);
                if (rgb) void updateLivePart(live.id, rgb);
                picker.remove();
              });
              picker.addEventListener('blur', () => picker.remove());
              picker.click();
            }
          }
        } else if ((action === 'actionColorSelector' || lbl === 'Color') && state && state.selectedId >= 100) dispatchEvent(14, state.selectedId, 'color_picker');
        else dispatchEvent(9, verb);
      });
    });
  }

  function renderExplorer(st: StudioUiState): void {
    const byParent = new Map<number, StudioExplorerNode[]>();
    for (const n of st.explorer || []) {
      const list = byParent.get(n.parentId) || [];
      list.push(n);
      byParent.set(n.parentId, list);
    }

    const rows: string[] = [];
    const liveExtrasFor = (
      n: StudioExplorerNode,
    ): Array<{ label: string; className: string; icon: string; livePartId?: number }> => {
      if (!playMode) return [];
      if (n.className === 'Players' || n.name === 'Players') {
        return livePlayers.map((p) => ({ label: p.label, className: 'Player', icon: 'players' }));
      }
      if (n.className === 'Workspace' || n.name === 'Workspace') {
        return liveDynParts.map((p) => ({
          label: p.name,
          className: p.className || 'Part',
          icon: 'part',
          livePartId: p.id,
        }));
      }
      return [];
    };

    const hideSyncedEditCopies = playMode && Boolean(syncedRoomId) && syncedRoomId === liveRoomId;

    const walk = (parentId: number, depth: number) => {
      const children = byParent.get(parentId) || [];
      for (const n of children) {
        if (
          hideSyncedEditCopies &&
          EDIT_SYNC_PART_CLASSES.has(n.className) &&
          !EDIT_SYNC_EXCLUDED_NAMES.has(n.name)
        ) {
          continue;
        }
        const kids = byParent.get(n.id) || [];
        const extras = liveExtrasFor(n);
        const hasKids = kids.length > 0 || extras.length > 0;
        const open = expandedNodes.has(n.id);
        const isSel = selectedLivePartId === null && st.selectedId === n.id;
        rows.push(
          `<div class="st-exp-row${isSel ? ' is-selected' : ''}" data-exp-id="${n.id}" style="padding-left:${depth * 14 + 4}px">
            <span class="st-exp-twisty" data-twisty-id="${n.id}">${hasKids ? (open ? '▾' : '▸') : ''}</span>
            ${classSpriteHtml(n.className, n.icon, 'st-exp-icon')}
            <span class="st-exp-name">${escapeHtml(n.name)}</span>
          </div>`,
        );
        if (hasKids && open) {
          walk(n.id, depth + 1);
          for (const ex of extras) {
            const isLiveSel = ex.livePartId !== undefined && selectedLivePartId === ex.livePartId;
            const liveAttr = ex.livePartId !== undefined ? ` data-live-part-id="${ex.livePartId}"` : '';
            rows.push(
              `<div class="st-exp-row st-exp-row-live${isLiveSel ? ' is-selected' : ''}"${liveAttr} style="padding-left:${(depth + 1) * 14 + 4}px">
                <span class="st-exp-twisty"></span>
                ${classSpriteHtml(ex.className, ex.icon, 'st-exp-icon')}
                <span class="st-exp-name">${escapeHtml(ex.label)}</span>
              </div>`,
            );
          }
        }
      }
    };
    walk(0, 0);
    explorerTree.innerHTML = rows.join('');

    explorerTree.querySelectorAll('[data-twisty-id]').forEach((el) => {
      el.addEventListener('click', (ev) => {
        ev.stopPropagation();
        const id = Number((el as HTMLElement).dataset.twistyId || 0);
        if (expandedNodes.has(id)) expandedNodes.delete(id);
        else expandedNodes.add(id);
        if (state) renderExplorer(state);
      });
    });
    explorerTree.querySelectorAll('[data-live-part-id]').forEach((el) => {
      el.addEventListener('click', () => {
        const lid = Number((el as HTMLElement).dataset.livePartId || 0);
        if (lid > 0) {
          selectedLivePartId = lid;
          if (state) {
            renderExplorer(state);
            renderProperties(state);
          }
        }
      });
    });
    explorerTree.querySelectorAll('[data-exp-id]').forEach((el) => {
      el.addEventListener('click', () => {
        const id = Number((el as HTMLElement).dataset.expId || 0);
        selectedLivePartId = null;
        dispatchEvent(10, id);
      });
      el.addEventListener('dblclick', () => {
        const id = Number((el as HTMLElement).dataset.expId || 0);
        selectedLivePartId = null;
        dispatchEvent(10, id);
        focusSelectedPart();
      });
    });
  }

  function renderProperties(st: StudioUiState): void {
    if (playMode && selectedLivePartId !== null) {
      const live = liveDynParts.find((p) => p.id === selectedLivePartId);
      if (live) {
        const hex = rgbToHex(live.r, live.g, live.b);
        const posStr = `${fmtNum(live.x)}, ${fmtNum(live.y)}, ${fmtNum(live.z)}`;
        const sizeStr = `${fmtNum(live.sx)}, ${fmtNum(live.sy)}, ${fmtNum(live.sz)}`;
        propsBody.innerHTML = `
          <div class="st-prop-cat">Data</div>
          <div class="st-prop-row"><div class="st-prop-key">Name</div><div class="st-prop-val"><input class="st-prop-input" data-live-prop-name="1" value="${escapeHtml(live.name)}" /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Position</div><div class="st-prop-val"><input class="st-prop-input" data-live-prop-vec="pos" value="${escapeHtml(posStr)}" /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Size</div><div class="st-prop-val"><input class="st-prop-input" data-live-prop-vec="size" value="${escapeHtml(sizeStr)}" /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Color</div><div class="st-prop-val"><label class="st-prop-btn" style="cursor:pointer;display:inline-flex;align-items:center;gap:6px"><input type="color" id="st-live-prop-color" value="${hex}" style="width:16px;height:16px;padding:0;border:none;background:none;cursor:pointer" /><span>${live.r}, ${live.g}, ${live.b}</span></label></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Anchored</div><div class="st-prop-val"><input type="checkbox" id="st-live-prop-anchored"${live.anchored ? ' checked' : ''} /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">CanCollide</div><div class="st-prop-val"><input type="checkbox" id="st-live-prop-collide"${live.canCollide ? ' checked' : ''} /></div></div>
        `;
        const lid = live.id;
        propsBody.querySelector('[data-live-prop-name]')?.addEventListener('change', (ev) => {
          const val = (ev.target as HTMLInputElement).value.trim();
          if (val) void updateLivePart(lid, { name: val });
        });
        propsBody.querySelector('[data-live-prop-vec="pos"]')?.addEventListener('change', (ev) => {
          const v = parseVec3((ev.target as HTMLInputElement).value);
          if (v) void updateLivePart(lid, { x: v[0], y: v[1], z: v[2] });
        });
        propsBody.querySelector('[data-live-prop-vec="size"]')?.addEventListener('change', (ev) => {
          const v = parseVec3((ev.target as HTMLInputElement).value);
          if (v) {
            void updateLivePart(lid, {
              sx: Math.max(0.05, v[0]),
              sy: Math.max(0.05, v[1]),
              sz: Math.max(0.05, v[2]),
            });
          }
        });
        document.getElementById('st-live-prop-color')?.addEventListener('change', (ev) => {
          const rgb = hexToRgb((ev.target as HTMLInputElement).value);
          if (rgb) void updateLivePart(lid, rgb);
        });
        document.getElementById('st-live-prop-anchored')?.addEventListener('change', (ev) => {
          void updateLivePart(lid, { anchored: (ev.target as HTMLInputElement).checked });
        });
        document.getElementById('st-live-prop-collide')?.addEventListener('change', (ev) => {
          void updateLivePart(lid, { canCollide: (ev.target as HTMLInputElement).checked });
        });
        return;
      }
      selectedLivePartId = null;
    }

    const selPart = (st.parts || []).find((p) => p.id === st.selectedId);
    const props = st.properties || [];
    if (!props.length) {
      propsBody.innerHTML = '<div style="padding:10px;color:var(--st-muted)">Select an instance in Explorer or the 3D viewport.</div>';
      return;
    }

    const rowHtml = (p: StudioPropItem): string => {
      if (selPart) {
        if (p.name === 'Name') {
          return `<div class="st-prop-row"><div class="st-prop-key">Name</div><div class="st-prop-val"><input class="st-prop-input" data-prop-name="1" value="${escapeHtml(selPart.name)}" /></div></div>`;
        }
        if (p.name === 'Color' || p.name === 'BrickColor') {
          const rgb = `rgb(${selPart.r},${selPart.g},${selPart.b})`;
          return `<div class="st-prop-row"><div class="st-prop-key">BrickColor</div><div class="st-prop-val"><button type="button" class="st-prop-btn" id="st-prop-color-btn"><span class="st-prop-swatch" style="background:${rgb}"></span><span>${selPart.r}, ${selPart.g}, ${selPart.b}</span></button></div></div>`;
        }
        if (p.name === 'Material') {
          const mat = selPart.material || 'Plastic';
          return `<div class="st-prop-row"><div class="st-prop-key">Material</div><div class="st-prop-val"><button type="button" class="st-prop-btn" id="st-prop-mat-btn">${escapeHtml(mat)}</button></div></div>`;
        }
        if (p.name === 'Anchored') {
          return `<div class="st-prop-row"><div class="st-prop-key">Anchored</div><div class="st-prop-val"><input type="checkbox" id="st-prop-anchored"${selPart.anchored ? ' checked' : ''} /></div></div>`;
        }
        if (p.name === 'CanCollide') {
          return `<div class="st-prop-row"><div class="st-prop-key">CanCollide</div><div class="st-prop-val"><input type="checkbox" id="st-prop-collide"${selPart.canCollide ? ' checked' : ''} /></div></div>`;
        }
        if (p.name === 'Position') {
          return `<div class="st-prop-row"><div class="st-prop-key">Position</div><div class="st-prop-val"><input class="st-prop-input" data-prop-vec="pos" value="${escapeHtml(p.value)}" /></div></div>`;
        }
        if (p.name === 'Size') {
          return `<div class="st-prop-row"><div class="st-prop-key">Size</div><div class="st-prop-val"><input class="st-prop-input" data-prop-vec="size" value="${escapeHtml(p.value)}" /></div></div>`;
        }
      }
      return `<div class="st-prop-row"><div class="st-prop-key">${escapeHtml(p.name)}</div><div class="st-prop-val"><span>${escapeHtml(p.value)}</span></div></div>`;
    };

    const extraMatRow =
      selPart && !props.some((p) => p.name === 'Material')
        ? `<div class="st-prop-row"><div class="st-prop-key">Material</div><div class="st-prop-val"><button type="button" class="st-prop-btn" id="st-prop-mat-btn">${escapeHtml(selPart.material || 'Plastic')}</button></div></div>`
        : '';

    propsBody.innerHTML = `<div class="st-prop-cat">Data</div>${props.map(rowHtml).join('')}${extraMatRow}`;

    if (!selPart) return;
    const pid = selPart.id;
    propsBody.querySelector('[data-prop-name]')?.addEventListener('change', (ev) => {
      const val = (ev.target as HTMLInputElement).value.trim();
      if (val) dispatchEvent(16, pid, val);
    });
    propsBody.querySelector('[data-prop-vec="pos"]')?.addEventListener('change', (ev) => {
      const val = (ev.target as HTMLInputElement).value.replace(/\s+/g, '');
      if (val) dispatchEvent(19, pid, `pos=${val}`);
    });
    propsBody.querySelector('[data-prop-vec="size"]')?.addEventListener('change', (ev) => {
      const val = (ev.target as HTMLInputElement).value.replace(/\s+/g, '');
      if (val) dispatchEvent(19, pid, `size=${val}`);
    });
    document.getElementById('st-prop-anchored')?.addEventListener('change', (ev) => {
      dispatchEvent(19, pid, `anchored=${(ev.target as HTMLInputElement).checked ? '1' : '0'}`);
    });
    document.getElementById('st-prop-collide')?.addEventListener('change', (ev) => {
      dispatchEvent(19, pid, `canCollide=${(ev.target as HTMLInputElement).checked ? '1' : '0'}`);
    });
    document.getElementById('st-prop-color-btn')?.addEventListener('click', () => {
      dispatchEvent(14, pid, 'color_picker');
    });
    document.getElementById('st-prop-mat-btn')?.addEventListener('click', () => {
      dispatchEvent(14, pid, 'material_picker');
    });
  }

  function renderUi(): void {
    const st = syncState();
    if (!st) return;

    const renderKey = JSON.stringify({
      screen: st.screen,
      theme: st.theme,
      user: st.user,
      fileMenuOpen: st.fileMenuOpen,
      accountMenuOpen: st.accountMenuOpen,
      startNav: st.startNav,
      startSubtab: st.startSubtab,
      search: st.search,
      placeTitle: st.placeTitle,
      activeTab: st.activeTab,
      docks: st.docks,
      selectedId: st.selectedId,
      output: st.output,
      partsLen: st.parts?.length || 0,
      gamesLen: st.games?.length || 0,
      activeModal: st.activeModal || '',
      ctx: st.contextMenu,
      canUndo: st.canUndo,
      canRedo: st.canRedo,
      dirty: st.dirty,
      running: isSimulationRunning(st),
      gizmoTool: st.gizmoTool,
      props: st.properties,
      recent: st.recent,
    });
    if (renderKey === lastRenderKey) return;
    lastRenderKey = renderKey;

    fileBtn.setAttribute('aria-expanded', st.fileMenuOpen ? 'true' : 'false');
    accountBtn.setAttribute('aria-expanded', st.accountMenuOpen ? 'true' : 'false');
    accountLabel.textContent = st.user || 'Roblox';

    // QAB Undo/Redo and Play/Stop mutual exclusivity
    const undoBtn = qabEl.querySelector('[data-qab="undo"]') as HTMLButtonElement | null;
    const redoBtn = qabEl.querySelector('[data-qab="redo"]') as HTMLButtonElement | null;
    const qabPlayBtn = qabEl.querySelector('[data-qab="play"]') as HTMLButtonElement | null;
    const qabStopBtn = qabEl.querySelector('[data-qab="stop"]') as HTMLButtonElement | null;
    const running = isSimulationRunning(st);
    if (undoBtn && st.canUndo !== undefined) undoBtn.disabled = !st.canUndo;
    if (redoBtn && st.canRedo !== undefined) redoBtn.disabled = !st.canRedo;
    if (qabPlayBtn) {
      qabPlayBtn.disabled = running;
      qabPlayBtn.setAttribute('aria-disabled', running ? 'true' : 'false');
    }
    if (qabStopBtn) {
      qabStopBtn.disabled = !running;
      qabStopBtn.setAttribute('aria-disabled', !running ? 'true' : 'false');
    }

    // Tabs
    tabsEl.innerHTML = (st.tabs || [])
      .map(
        (lbl, idx) =>
          `<button type="button" class="st-tab" role="tab" aria-selected="${idx === st.activeTab ? 'true' : 'false'}" data-tab-idx="${idx}">${escapeHtml(lbl)}</button>`,
      )
      .join('');
    tabsEl.querySelectorAll('[data-tab-idx]').forEach((el) => {
      el.addEventListener('click', () => {
        dispatchEvent(8, Number((el as HTMLElement).dataset.tabIdx || 0));
      });
    });

    // Screen toggle (hide QAB, tabs, and Collaborate on Start Page)
    const onStart = st.screen === 0;
    startSection.hidden = !onStart;
    editorSection.hidden = onStart;
    qabEl.hidden = onStart;
    tabsEl.style.visibility = onStart ? 'hidden' : 'visible';
    collabBtn.style.visibility = onStart ? 'hidden' : 'visible';

    if (onStart) {
      if (playMode) stopPlayViewport();
      if (document.activeElement !== startSearch) startSearch.value = st.search || '';
      renderStartPage(st);
      document.title = 'Roblox Studio';
    } else {
      const dirtyMark = st.dirty ? ' *' : '';
      docTabTitle.textContent = `${st.placeTitle || 'Baseplate'}.rbxl${dirtyMark}`;
      document.title = `${st.placeTitle || 'Baseplate'}${dirtyMark} - Roblox Studio`;
      renderRibbon(st);

      // Docks
      renderToolbox();
      dockExplorer.hidden = !st.docks.explorer;
      dockProperties.hidden = !st.docks.properties;
      splitProps.hidden = !(st.docks.explorer && st.docks.properties);
      const anyRight = st.docks.explorer || st.docks.properties;
      rightCol.hidden = !anyRight;
      splitRight.hidden = !anyRight;
      rightCol.style.flexBasis = `${rightDockWidth}px`;
      rightCol.style.width = `${rightDockWidth}px`;
      dockExplorer.style.flex = `1 1 ${explorerPct}%`;
      dockProperties.style.flex = `1 1 ${100 - explorerPct}%`;

      dockOutput.hidden = !st.docks.output;
      splitOutput.hidden = !st.docks.output;
      cmdBar.hidden = !st.docks.commandBar;

      renderExplorer(st);
      renderProperties(st);

      syncWasmOutputLines(st.output || []);
      renderOutputDock();
    }

    renderFileMenu(st);
    renderAccountMenu(st);

    renderStudioModal(modalLayer, st, dispatchEvent, {
      wasmBytes: wasmByteLength,
      onOpenFile: () => void nativeInput?.openFile(),
      onSaveFile: () => void nativeInput?.saveFile(false),
    });
    renderContextMenu(ctxLayer, st, dispatchEvent, {
      onCopy: () => void nativeInput?.copySelection(),
      onCut: () => void nativeInput?.cutSelection(),
      onPaste: () => void nativeInput?.pasteSelection(),
      onRename: (id: number) => {
        dispatchEvent(10, id);
        const inp = propsBody.querySelector('[data-prop-name]') as HTMLInputElement | null;
        if (inp) {
          inp.focus();
          inp.select();
        }
      },
    });
  }

  function focusSelectedPart(): void {
    if (!exp || !state) return;
    const sel = (state.parts || []).find((p) => p.id === state!.selectedId);
    if (!sel) return;
    const dx = sel.x - state.camera.x;
    const dz = sel.z - state.camera.z;
    exp.rbx_studio_wasm_camera_move(0, 0, sel.y + sel.sy * 0.5 - state.camera.y * 0.25);
    if (Math.hypot(dx, dz) > 80) exp.rbx_studio_wasm_camera_zoom(-20);
    renderUi();
  }

  /* ---- 60 FPS Shaded 3D Canvas Viewport ---- */
  function syncCanvasSize(): { w: number; h: number; dpr: number } {
    const rect = viewportWrap.getBoundingClientRect();
    const dpr = window.devicePixelRatio || 1;
    const w = Math.max(1, Math.round(rect.width));
    const h = Math.max(1, Math.round(rect.height));
    const pw = Math.round(w * dpr);
    const ph = Math.round(h * dpr);
    if (canvas.width !== pw || canvas.height !== ph) {
      canvas.width = pw;
      canvas.height = ph;
    }
    return { w, h, dpr };
  }

  function drawViewport(now: number): void {
    const dt = Math.min(0.1, Math.max(0.001, (now - lastTs) / 1000));
    lastTs = now;
    if (exp) {
      exp.rbx_studio_wasm_step(dt);
    }

    if (state && state.screen === 1 && ctx && !playMode) {
      const sz = syncCanvasSize();
      if (exp) exp.rbx_studio_wasm_render_frame(sz.w, sz.h);
      const st = syncState() || state;
      const cam = st.camera;
      const basis = makeCameraBasis(cam);
      const focal = (sz.h * 0.5) / Math.max(0.12, Math.tan((cam.fovY || 1.2217) * 0.5));

      const NEAR_Z = 0.4;
      const toCam = (p: Vec3): Vec3 => {
        const rel = { x: p.x - basis.pos.x, y: p.y - basis.pos.y, z: p.z - basis.pos.z };
        return {
          x: dot3(rel, basis.right),
          y: dot3(rel, basis.up),
          z: dot3(rel, basis.forward),
        };
      };

      const projectCam = (c: Vec3): ScreenPt => {
        const inv = focal / c.z;
        return { x: sz.w * 0.5 + c.x * inv, y: sz.h * 0.5 - c.y * inv, depth: c.z };
      };

      const project = (p: Vec3): ScreenPt | null => {
        const c = toCam(p);
        if (c.z < NEAR_Z) return null;
        return projectCam(c);
      };

      const clipSegNear = (a: Vec3, b: Vec3): [Vec3, Vec3] | null => {
        const da = a.z - NEAR_Z;
        const db = b.z - NEAR_Z;
        if (da < 0 && db < 0) return null;
        if (da >= 0 && db >= 0) return [a, b];
        const t = da / (da - db);
        const mid: Vec3 = {
          x: a.x + (b.x - a.x) * t,
          y: a.y + (b.y - a.y) * t,
          z: NEAR_Z,
        };
        return da < 0 ? [mid, b] : [a, mid];
      };

      const clipPolyNear = (poly: Vec3[]): Vec3[] => {
        const out: Vec3[] = [];
        const len = poly.length;
        for (let i = 0; i < len; i++) {
          const cur = poly[i];
          const prev = poly[(i + len - 1) % len];
          const curIn = cur.z >= NEAR_Z;
          const prevIn = prev.z >= NEAR_Z;
          if (curIn !== prevIn) {
            const t = (NEAR_Z - prev.z) / (cur.z - prev.z);
            out.push({
              x: prev.x + (cur.x - prev.x) * t,
              y: prev.y + (cur.y - prev.y) * t,
              z: NEAR_Z,
            });
          }
          if (curIn) out.push(cur);
        }
        return out;
      };

      ctx.save();
      ctx.scale(sz.dpr, sz.dpr);

      // Camera-pitch-accurate horizon Y (sky ALWAYS above horizonY, ground/lower sky below)
      const hLen = Math.hypot(basis.forward.x, basis.forward.z);
      let horizonY: number;
      if (hLen > 1e-4) {
        const hFwd: Vec3 = { x: basis.forward.x / hLen, y: 0, z: basis.forward.z / hLen };
        const hz = dot3(hFwd, basis.forward);
        const hy = dot3(hFwd, basis.up);
        if (hz > 1e-4) {
          horizonY = sz.h * 0.5 - (hy / hz) * focal;
        } else {
          horizonY = basis.forward.y > 0 ? sz.h * 2 : -sz.h;
        }
      } else {
        horizonY = basis.forward.y > 0 ? sz.h * 2 : -sz.h;
      }
      const hyClamp = Math.max(0, Math.min(sz.h, horizonY));

      if (hyClamp > 0) {
        const skyTop = Math.min(0, horizonY - sz.h * 0.75);
        const skyGrad = ctx.createLinearGradient(0, skyTop, 0, Math.max(skyTop + 1, horizonY));
        if (st.theme === 'dark') {
          skyGrad.addColorStop(0, '#131d30');
          skyGrad.addColorStop(0.65, '#253957');
          skyGrad.addColorStop(1, '#3e597c');
        } else {
          skyGrad.addColorStop(0, '#4a85d4');
          skyGrad.addColorStop(0.62, '#8cbdf2');
          skyGrad.addColorStop(1, '#cfe4fa');
        }
        ctx.fillStyle = skyGrad;
        ctx.fillRect(0, 0, sz.w, hyClamp);
      }

      if (hyClamp < sz.h) {
        const groundBot = Math.max(sz.h, horizonY + sz.h * 0.65);
        const groundGrad = ctx.createLinearGradient(0, Math.min(groundBot - 1, horizonY), 0, groundBot);
        if (st.theme === 'dark') {
          groundGrad.addColorStop(0, '#303f52');
          groundGrad.addColorStop(0.25, '#222c38');
          groundGrad.addColorStop(1, '#19212b');
        } else {
          groundGrad.addColorStop(0, '#d2e2f2');
          groundGrad.addColorStop(0.28, '#bccad8');
          groundGrad.addColorStop(1, '#9fb0c2');
        }
        ctx.fillStyle = groundGrad;
        ctx.fillRect(0, hyClamp, sz.w, sz.h - hyClamp);
      }

      // Soft horizon band line
      if (horizonY > -2 && horizonY < sz.h + 2) {
        ctx.fillStyle = st.theme === 'dark' ? 'rgba(130,170,220,0.14)' : 'rgba(255,255,255,0.35)';
        ctx.fillRect(0, horizonY - 1, sz.w, 2);
      }

      const isBaseplatePart = (p: StudioPart): boolean =>
        p.name === 'Baseplate' || (p.sx >= 128 && p.sz >= 128 && p.y <= 1);

      // Sort parts: Baseplate/huge ground slabs first so smaller parts always draw on top
      const parts = (st.parts || []).slice().sort((a, b) => {
        const ab = isBaseplatePart(a) ? 1 : 0;
        const bb = isBaseplatePart(b) ? 1 : 0;
        if (ab !== bb) return bb - ab;
        const da = Math.hypot(a.x - cam.x, a.y - cam.y, a.z - cam.z);
        const db = Math.hypot(b.x - cam.x, b.y - cam.y, b.z - cam.z);
        return db - da;
      });

      const drawGridOnPlane = (
        gridY: number,
        minX: number,
        maxX: number,
        minZ: number,
        maxZ: number,
        step: number,
      ) => {
        ctx.strokeStyle = st.theme === 'dark' ? 'rgba(200,220,255,0.07)' : 'rgba(0,0,0,0.09)';
        ctx.lineWidth = 0.75;
        ctx.beginPath();
        const startX = Math.floor(Math.max(minX, cam.x - 160) / step) * step;
        const endX = Math.ceil(Math.min(maxX, cam.x + 160) / step) * step;
        const startZ = Math.floor(Math.max(minZ, cam.z - 160) / step) * step;
        const endZ = Math.ceil(Math.min(maxZ, cam.z + 160) / step) * step;
        for (let x = startX; x <= endX; x += step) {
          const seg = clipSegNear(toCam({ x, y: gridY, z: startZ }), toCam({ x, y: gridY, z: endZ }));
          if (seg) {
            const pa = projectCam(seg[0]);
            const pb = projectCam(seg[1]);
            ctx.moveTo(pa.x, pa.y);
            ctx.lineTo(pb.x, pb.y);
          }
        }
        for (let z = startZ; z <= endZ; z += step) {
          const seg = clipSegNear(toCam({ x: startX, y: gridY, z }), toCam({ x: endX, y: gridY, z }));
          if (seg) {
            const pa = projectCam(seg[0]);
            const pb = projectCam(seg[1]);
            ctx.moveTo(pa.x, pa.y);
            ctx.lineTo(pb.x, pb.y);
          }
        }
        ctx.stroke();
      };

      const drawPartStuds = (p: StudioPart, isBase: boolean, light: number) => {
        const hy = p.sy * 0.5;
        const topY = p.y + hy;
        if (cam.y <= topY + 0.05) return;
        const hx = p.sx * 0.5;
        const hz = p.sz * 0.5;
        const segs = 8;
        const rad = 0.27;
        const elev = 0.08;
        const drawSingleStud = (sx: number, szPos: number, fillStyle: string, strokeStyle: string, alpha: number) => {
          const centerCam = toCam({ x: sx, y: topY + elev, z: szPos });
          if (centerCam.z <= 0.35 || centerCam.z > 65) return;
          ctx.globalAlpha = alpha;
          ctx.beginPath();
          let started = false;
          for (let i = 0; i < segs; i++) {
            const ang = (i / segs) * Math.PI * 2;
            const c = toCam({
              x: sx + Math.cos(ang) * rad,
              y: topY + elev,
              z: szPos + Math.sin(ang) * rad,
            });
            if (c.z <= 0.2) return;
            const sp = projectCam(c);
            if (!started) {
              ctx.moveTo(sp.x, sp.y);
              started = true;
            } else {
              ctx.lineTo(sp.x, sp.y);
            }
          }
          ctx.closePath();
          ctx.fillStyle = fillStyle;
          ctx.fill();
          ctx.strokeStyle = strokeStyle;
          ctx.lineWidth = 0.8;
          ctx.stroke();
        };

        const studFill = shadeRgb(p.r, p.g, p.b, Math.min(1.25, light * 1.12));
        const studRim = 'rgba(0,0,0,0.22)';
        const prevAlpha = ctx.globalAlpha;

        if (!isBase) {
          const dist = Math.hypot(p.x - cam.x, topY - cam.y, p.z - cam.z);
          if (dist >= 65) return;
          const nx = Math.max(1, Math.round(p.sx));
          const nz = Math.max(1, Math.round(p.sz));
          if (nx * nz > 256) return;
          const stepX = p.sx / nx;
          const stepZ = p.sz / nz;
          for (let ix = 0; ix < nx; ix++) {
            const wx = p.x - hx + (ix + 0.5) * stepX;
            for (let iz = 0; iz < nz; iz++) {
              const wz = p.z - hz + (iz + 0.5) * stepZ;
              drawSingleStud(wx, wz, studFill, studRim, prevAlpha);
            }
          }
        } else {
          const focusX = Math.max(p.x - hx + 12, Math.min(p.x + hx - 12, cam.x + basis.forward.x * 16));
          const focusZ = Math.max(p.z - hz + 12, Math.min(p.z + hz - 12, cam.z + basis.forward.z * 16));
          const baseX = Math.floor(focusX);
          const baseZ = Math.floor(focusZ);
          for (let dx = -12; dx <= 12; dx++) {
            const wx = baseX + dx + 0.5;
            if (wx < p.x - hx + 0.5 || wx > p.x + hx - 0.5) continue;
            for (let dz = -12; dz <= 12; dz++) {
              const wz = baseZ + dz + 0.5;
              if (wz < p.z - hz + 0.5 || wz > p.z + hz - 0.5) continue;
              const d = Math.hypot(wx - cam.x, topY - cam.y, wz - cam.z);
              if (d > 28) continue;
              const fade = Math.max(0.08, Math.min(1, 1 - (d - 10) / 18));
              drawSingleStud(wx, wz, studFill, studRim, prevAlpha * fade * 0.72);
            }
          }
        }
        ctx.globalAlpha = prevAlpha;
      };

      let drewBaseplateGrid = false;
      const sun = norm3({ x: 0.45, y: 0.8, z: 0.4 });
      const picked: typeof lastPickedBounds = [];
      let selectedPart: StudioPart | null = null;

      const RENDERABLE_CLASSES = new Set([
        'Part', 'WedgePart', 'CornerWedgePart', 'TrussPart', 'MeshPart',
        'SpawnLocation', 'Seat', 'VehicleSeat', 'UnionOperation', 'NegateOperation',
        'Sphere', 'Ball', 'Cylinder',
      ]);
      for (const p of parts) {
        if (!RENDERABLE_CLASSES.has(p.className)) continue;
        const alpha = 1 - Math.max(0, Math.min(1, p.transparency || 0));
        if (alpha <= 0.01) continue;
        const hx = p.sx * 0.5;
        const hy = p.sy * 0.5;
        const hz = p.sz * 0.5;
        const isSel = p.id === st.selectedId;
        const isBase = isBaseplatePart(p);
        ctx.globalAlpha = alpha;

        if (p.className === 'Sphere' || p.className === 'Ball') {
          const c = project({ x: p.x, y: p.y, z: p.z });
          if (!c) continue;
          const rad = Math.max(4, (Math.max(hx, hy, hz) * focal) / c.depth);
          const grad = ctx.createRadialGradient(c.x - rad * 0.3, c.y - rad * 0.3, rad * 0.1, c.x, c.y, rad);
          grad.addColorStop(0, shadeRgb(p.r, p.g, p.b, 1.3));
          grad.addColorStop(0.7, shadeRgb(p.r, p.g, p.b, 0.95));
          grad.addColorStop(1, shadeRgb(p.r, p.g, p.b, 0.52));
          ctx.fillStyle = grad;
          ctx.beginPath();
          ctx.arc(c.x, c.y, rad, 0, Math.PI * 2);
          ctx.fill();
          if (isSel) {
            ctx.strokeStyle = '#008bea';
            ctx.lineWidth = 2;
            ctx.stroke();
            selectedPart = p;
          }
          picked.push({ id: p.id, minX: c.x - rad, minY: c.y - rad, maxX: c.x + rad, maxY: c.y + rad, depth: c.depth });
          continue;
        }

        // Box / Wedge / Cylinder / SpawnLocation vertices in world & camera space
        const verts: Vec3[] = [
          { x: p.x - hx, y: p.y - hy, z: p.z - hz }, // 0
          { x: p.x + hx, y: p.y - hy, z: p.z - hz }, // 1
          { x: p.x + hx, y: p.y + hy, z: p.z - hz }, // 2
          { x: p.x - hx, y: p.y + hy, z: p.z - hz }, // 3
          { x: p.x - hx, y: p.y - hy, z: p.z + hz }, // 4
          { x: p.x + hx, y: p.y - hy, z: p.z + hz }, // 5
          { x: p.x + hx, y: p.y + hy, z: p.z + hz }, // 6
          { x: p.x - hx, y: p.y + hy, z: p.z + hz }, // 7
        ];
        const camVerts = verts.map(toCam);

        const isWedge = p.className === 'WedgePart';
        const faces: { idx: number[]; n: Vec3 }[] = isWedge
          ? [
              { idx: [4, 5, 6, 7], n: { x: 0, y: 0, z: 1 } },
              { idx: [0, 1, 5, 4], n: { x: 0, y: -1, z: 0 } },
              { idx: [0, 4, 7], n: { x: -1, y: 0, z: 0 } },
              { idx: [1, 2, 6, 5], n: { x: 1, y: 0, z: 0 } },
              { idx: [0, 1, 6, 7], n: norm3({ x: 0, y: 1, z: -1 }) },
            ]
          : [
              { idx: [0, 1, 2, 3], n: { x: 0, y: 0, z: -1 } },
              { idx: [4, 5, 6, 7], n: { x: 0, y: 0, z: 1 } },
              { idx: [0, 4, 7, 3], n: { x: -1, y: 0, z: 0 } },
              { idx: [1, 5, 6, 2], n: { x: 1, y: 0, z: 0 } },
              { idx: [3, 2, 6, 7], n: { x: 0, y: 1, z: 0 } },
              { idx: [0, 1, 5, 4], n: { x: 0, y: -1, z: 0 } },
            ];

        // Painter-sort faces by average camera-space depth, clipping each face against near plane
        const sortedFaces = faces
          .map((f) => {
            const clipped = clipPolyNear(f.idx.map((i) => camVerts[i]));
            if (clipped.length < 3) return null;
            const d = clipped.reduce((acc, c) => acc + c.z, 0) / clipped.length;
            return { ...f, clipped, d };
          })
          .filter((f): f is { idx: number[]; n: Vec3; clipped: Vec3[]; d: number } => f !== null)
          .sort((a, b) => b.d - a.d);

        let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
        for (const f of sortedFaces) {
          const light = isBase
            ? 0.62 + Math.max(0, dot3(f.n, sun)) * 0.42
            : 0.52 + Math.max(0, dot3(f.n, sun)) * 0.56;
          ctx.fillStyle = shadeRgb(p.r, p.g, p.b, light);
          ctx.beginPath();
          const pts = f.clipped.map(projectCam);
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y);
          ctx.closePath();
          ctx.fill();
          ctx.strokeStyle = isSel ? '#008bea' : isBase ? 'rgba(0,0,0,0.08)' : 'rgba(0,0,0,0.18)';
          ctx.lineWidth = isSel ? 1.6 : 0.7;
          ctx.stroke();
          for (const s of pts) {
            if (s.x < minX) minX = s.x;
            if (s.y < minY) minY = s.y;
            if (s.x > maxX) maxX = s.x;
            if (s.y > maxY) maxY = s.y;
          }
        }

        // Render subtle stud grid and classic brick studs on top faces
        if (isBase && !drewBaseplateGrid) {
          drewBaseplateGrid = true;
          drawGridOnPlane(p.y + hy + 0.02, p.x - hx, p.x + hx, p.z - hz, p.z + hz, 8);
        }
        const topLight = isBase
          ? 0.62 + Math.max(0, dot3({ x: 0, y: 1, z: 0 }, sun)) * 0.42
          : 0.52 + Math.max(0, dot3({ x: 0, y: 1, z: 0 }, sun)) * 0.56;
        if (p.className === 'Part' || p.className === 'SpawnLocation' || p.className === 'Seat' || p.className === 'VehicleSeat') {
          drawPartStuds(p, isBase, topLight);
        }

        // SpawnLocation subtle top emblem
        if (p.className === 'SpawnLocation') {
          const sc = project({ x: p.x, y: p.y + hy + 0.05, z: p.z });
          if (sc) {
            ctx.strokeStyle = 'rgba(255,255,255,0.85)';
            ctx.lineWidth = 2;
            ctx.beginPath();
            ctx.arc(sc.x, sc.y, Math.max(4, 18 / (sc.depth * 0.08 + 0.6)), 0, Math.PI * 2);
            ctx.stroke();
          }
        }

        // Bounding box for picking (skip giant Baseplate if smaller parts overlap)
        if (!isBase && minX < maxX && minY < maxY) {
          picked.push({ id: p.id, minX, minY, maxX, maxY, depth: (minX + maxX) * 0 });
        }
        if (isSel) {
          selectedPart = p;
        }
      }
      if (!drewBaseplateGrid) {
        drawGridOnPlane(0.02, -128, 128, -128, 128, 8);
      }
      ctx.globalAlpha = 1;

      lastPickedBounds = picked;

      // Real 3D Transform Gizmo + Selection Box
      if (selectedPart) {
        const sp = selectedPart;
        const shx = sp.sx * 0.5;
        const shy = sp.sy * 0.5;
        const shz = sp.sz * 0.5;
        const boxVerts: Vec3[] = [
          { x: sp.x - shx, y: sp.y - shy, z: sp.z - shz },
          { x: sp.x + shx, y: sp.y - shy, z: sp.z - shz },
          { x: sp.x + shx, y: sp.y + shy, z: sp.z - shz },
          { x: sp.x - shx, y: sp.y + shy, z: sp.z - shz },
          { x: sp.x - shx, y: sp.y - shy, z: sp.z + shz },
          { x: sp.x + shx, y: sp.y - shy, z: sp.z + shz },
          { x: sp.x + shx, y: sp.y + shy, z: sp.z + shz },
          { x: sp.x - shx, y: sp.y + shy, z: sp.z + shz },
        ];
        const boxCam = boxVerts.map(toCam);
        const boxEdges: [number, number][] = [
          [0, 1], [1, 2], [2, 3], [3, 0],
          [4, 5], [5, 6], [6, 7], [7, 4],
          [0, 4], [1, 5], [2, 6], [3, 7],
        ];
        ctx.strokeStyle = '#00a2ff';
        ctx.lineWidth = 1.6;
        ctx.beginPath();
        for (const [ia, ib] of boxEdges) {
          const seg = clipSegNear(boxCam[ia], boxCam[ib]);
          if (!seg) continue;
          const pa = projectCam(seg[0]);
          const pb = projectCam(seg[1]);
          ctx.moveTo(pa.x, pa.y);
          ctx.lineTo(pb.x, pb.y);
        }
        ctx.stroke();

        if (st.gizmoTool && st.gizmoTool > 0) {
          const centerWorld: Vec3 = { x: sp.x, y: sp.y, z: sp.z };
          const dist = Math.max(2, Math.hypot(sp.x - cam.x, sp.y - cam.y, sp.z - cam.z));
          const arm = Math.max(2.6, dist * 0.16);
          const hexToRgb = (hex: string): [number, number, number] => [
            parseInt(hex.slice(1, 3), 16),
            parseInt(hex.slice(3, 5), 16),
            parseInt(hex.slice(5, 7), 16),
          ];

          const axes3d: { dir: Vec3; up: Vec3; right: Vec3; ext: number; color: string }[] = [
            { dir: { x: 1, y: 0, z: 0 }, up: { x: 0, y: 1, z: 0 }, right: { x: 0, y: 0, z: 1 }, ext: shx, color: '#e03c31' },
            { dir: { x: -1, y: 0, z: 0 }, up: { x: 0, y: 1, z: 0 }, right: { x: 0, y: 0, z: -1 }, ext: shx, color: '#e03c31' },
            { dir: { x: 0, y: 1, z: 0 }, up: { x: 0, y: 0, z: 1 }, right: { x: 1, y: 0, z: 0 }, ext: shy, color: '#3cb34a' },
            { dir: { x: 0, y: -1, z: 0 }, up: { x: 0, y: 0, z: -1 }, right: { x: 1, y: 0, z: 0 }, ext: shy, color: '#3cb34a' },
            { dir: { x: 0, y: 0, z: 1 }, up: { x: 0, y: 1, z: 0 }, right: { x: -1, y: 0, z: 0 }, ext: shz, color: '#2b7de9' },
            { dir: { x: 0, y: 0, z: -1 }, up: { x: 0, y: 1, z: 0 }, right: { x: 1, y: 0, z: 0 }, ext: shz, color: '#2b7de9' },
          ];

          if (st.gizmoTool === 1) {
            // Move tool: 6 world-space 3D shafts with shaded 8-sided 3D cones
            const sortedAxes = axes3d
              .map((a) => {
                const baseStart: Vec3 = {
                  x: centerWorld.x + a.dir.x * a.ext,
                  y: centerWorld.y + a.dir.y * a.ext,
                  z: centerWorld.z + a.dir.z * a.ext,
                };
                const baseEnd: Vec3 = {
                  x: baseStart.x + a.dir.x * arm,
                  y: baseStart.y + a.dir.y * arm,
                  z: baseStart.z + a.dir.z * arm,
                };
                const tip: Vec3 = {
                  x: baseEnd.x + a.dir.x * (arm * 0.42),
                  y: baseEnd.y + a.dir.y * (arm * 0.42),
                  z: baseEnd.z + a.dir.z * (arm * 0.42),
                };
                return { a, baseStart, baseEnd, tip, depth: toCam(tip).z };
              })
              .sort((x, y) => y.depth - x.depth);

            for (const { a, baseStart, baseEnd, tip } of sortedAxes) {
              const seg = clipSegNear(toCam(baseStart), toCam(baseEnd));
              if (seg) {
                const p0 = projectCam(seg[0]);
                const p1 = projectCam(seg[1]);
                ctx.strokeStyle = a.color;
                ctx.lineWidth = 3;
                ctx.beginPath();
                ctx.moveTo(p0.x, p0.y);
                ctx.lineTo(p1.x, p1.y);
                ctx.stroke();
              }
              const tipCam = toCam(tip);
              if (tipCam.z <= 0.25) continue;
              const tipPt = projectCam(tipCam);
              const coneRad = arm * 0.16;
              const sides = 8;
              const [cr, cg, cb] = hexToRgb(a.color);
              const tris: { p1: ScreenPt; p2: ScreenPt; d: number; shade: number }[] = [];
              for (let i = 0; i < sides; i++) {
                const t0 = (i / sides) * Math.PI * 2;
                const t1 = ((i + 1) / sides) * Math.PI * 2;
                const tm = (t0 + t1) * 0.5;
                const v0: Vec3 = {
                  x: baseEnd.x + (a.right.x * Math.cos(t0) + a.up.x * Math.sin(t0)) * coneRad,
                  y: baseEnd.y + (a.right.y * Math.cos(t0) + a.up.y * Math.sin(t0)) * coneRad,
                  z: baseEnd.z + (a.right.z * Math.cos(t0) + a.up.z * Math.sin(t0)) * coneRad,
                };
                const v1: Vec3 = {
                  x: baseEnd.x + (a.right.x * Math.cos(t1) + a.up.x * Math.sin(t1)) * coneRad,
                  y: baseEnd.y + (a.right.y * Math.cos(t1) + a.up.y * Math.sin(t1)) * coneRad,
                  z: baseEnd.z + (a.right.z * Math.cos(t1) + a.up.z * Math.sin(t1)) * coneRad,
                };
                const c0 = toCam(v0);
                const c1 = toCam(v1);
                if (c0.z <= 0.2 || c1.z <= 0.2) continue;
                const fn = norm3({
                  x: a.dir.x * 0.45 + a.right.x * Math.cos(tm) + a.up.x * Math.sin(tm),
                  y: a.dir.y * 0.45 + a.right.y * Math.cos(tm) + a.up.y * Math.sin(tm),
                  z: a.dir.z * 0.45 + a.right.z * Math.cos(tm) + a.up.z * Math.sin(tm),
                });
                const lit = 0.62 + Math.max(0, dot3(fn, sun)) * 0.5;
                tris.push({
                  p1: projectCam(c0),
                  p2: projectCam(c1),
                  d: (tipCam.z + c0.z + c1.z) / 3,
                  shade: lit,
                });
              }
              tris.sort((x, y) => y.d - x.d);
              for (const tr of tris) {
                ctx.fillStyle = shadeRgb(cr, cg, cb, tr.shade);
                ctx.strokeStyle = 'rgba(0,0,0,0.22)';
                ctx.lineWidth = 0.6;
                ctx.beginPath();
                ctx.moveTo(tipPt.x, tipPt.y);
                ctx.lineTo(tr.p1.x, tr.p1.y);
                ctx.lineTo(tr.p2.x, tr.p2.y);
                ctx.closePath();
                ctx.fill();
                ctx.stroke();
              }
            }
          } else if (st.gizmoTool === 2) {
            // Scale tool: 6 face-centered 3D shaded spheres with stems
            const sortedHandles = axes3d
              .map((a) => {
                const start: Vec3 = {
                  x: centerWorld.x + a.dir.x * a.ext,
                  y: centerWorld.y + a.dir.y * a.ext,
                  z: centerWorld.z + a.dir.z * a.ext,
                };
                const ball: Vec3 = {
                  x: start.x + a.dir.x * 1.4,
                  y: start.y + a.dir.y * 1.4,
                  z: start.z + a.dir.z * 1.4,
                };
                return { a, start, ball, depth: toCam(ball).z };
              })
              .sort((x, y) => y.depth - x.depth);

            for (const { a, start, ball } of sortedHandles) {
              const seg = clipSegNear(toCam(start), toCam(ball));
              if (seg) {
                const p0 = projectCam(seg[0]);
                const p1 = projectCam(seg[1]);
                ctx.strokeStyle = a.color;
                ctx.lineWidth = 2;
                ctx.beginPath();
                ctx.moveTo(p0.x, p0.y);
                ctx.lineTo(p1.x, p1.y);
                ctx.stroke();
              }
              const bc = toCam(ball);
              if (bc.z <= 0.25) continue;
              const bp = projectCam(bc);
              const rad = Math.max(5, Math.min(12, (0.45 * focal) / bc.z));
              const [cr, cg, cb] = hexToRgb(a.color);
              const grad = ctx.createRadialGradient(bp.x - rad * 0.32, bp.y - rad * 0.32, rad * 0.1, bp.x, bp.y, rad);
              grad.addColorStop(0, shadeRgb(cr, cg, cb, 1.35));
              grad.addColorStop(0.65, shadeRgb(cr, cg, cb, 0.98));
              grad.addColorStop(1, shadeRgb(cr, cg, cb, 0.55));
              ctx.fillStyle = grad;
              ctx.beginPath();
              ctx.arc(bp.x, bp.y, rad, 0, Math.PI * 2);
              ctx.fill();
              ctx.strokeStyle = 'rgba(0,0,0,0.32)';
              ctx.lineWidth = 0.9;
              ctx.stroke();
            }
          } else if (st.gizmoTool === 3) {
            // Rotate tool: 3 true 3D circles (YZ red, XZ green, XY blue)
            const ringRad = Math.max(shx, shy, shz) + arm * 0.55;
            const centerDepth = toCam(centerWorld).z;
            const rings: { u: Vec3; v: Vec3; color: string }[] = [
              { u: { x: 0, y: 1, z: 0 }, v: { x: 0, y: 0, z: 1 }, color: '#e03c31' },
              { u: { x: 1, y: 0, z: 0 }, v: { x: 0, y: 0, z: 1 }, color: '#3cb34a' },
              { u: { x: 1, y: 0, z: 0 }, v: { x: 0, y: 1, z: 0 }, color: '#2b7de9' },
            ];
            const segCount = 48;
            for (const r of rings) {
              for (let i = 0; i < segCount; i++) {
                const t0 = (i / segCount) * Math.PI * 2;
                const t1 = ((i + 1) / segCount) * Math.PI * 2;
                const w0: Vec3 = {
                  x: centerWorld.x + (r.u.x * Math.cos(t0) + r.v.x * Math.sin(t0)) * ringRad,
                  y: centerWorld.y + (r.u.y * Math.cos(t0) + r.v.y * Math.sin(t0)) * ringRad,
                  z: centerWorld.z + (r.u.z * Math.cos(t0) + r.v.z * Math.sin(t0)) * ringRad,
                };
                const w1: Vec3 = {
                  x: centerWorld.x + (r.u.x * Math.cos(t1) + r.v.x * Math.sin(t1)) * ringRad,
                  y: centerWorld.y + (r.u.y * Math.cos(t1) + r.v.y * Math.sin(t1)) * ringRad,
                  z: centerWorld.z + (r.u.z * Math.cos(t1) + r.v.z * Math.sin(t1)) * ringRad,
                };
                const c0 = toCam(w0);
                const c1 = toCam(w1);
                const seg = clipSegNear(c0, c1);
                if (!seg) continue;
                const p0 = projectCam(seg[0]);
                const p1 = projectCam(seg[1]);
                const isFront = (seg[0].z + seg[1].z) * 0.5 <= centerDepth + 0.05;
                ctx.globalAlpha = isFront ? 0.95 : 0.35;
                ctx.strokeStyle = r.color;
                ctx.lineWidth = isFront ? 2.6 : 1.6;
                ctx.beginPath();
                ctx.moveTo(p0.x, p0.y);
                ctx.lineTo(p1.x, p1.y);
                ctx.stroke();
              }
            }
            ctx.globalAlpha = 1;
          }
        }
      }

      ctx.restore();
    }

    window.requestAnimationFrame(drawViewport);
  }

  /* ---- Wire static controls ---- */
  fileBtn.addEventListener('click', () => dispatchEvent(1));
  accountBtn.addEventListener('click', () => dispatchEvent(2));
  collabBtn.disabled = true;
  collabBtn.setAttribute('aria-disabled', 'true');
  collabBtn.title = 'Not wired to engine yet';
  collabBtn.addEventListener('click', () => {
    if (collabBtn.disabled) return;
  });
  docTabClose.addEventListener('click', () => {
    stopPlayViewport();
    dispatchEvent(7);
  });

  viewportWrap.addEventListener('dragover', (ev) => {
    if (!ev.dataTransfer?.types?.includes('application/x-roblox-toolbox')) return;
    ev.preventDefault();
    ev.dataTransfer.dropEffect = 'copy';
  });
  viewportWrap.addEventListener('drop', (ev) => {
    const raw = ev.dataTransfer?.getData('application/x-roblox-toolbox');
    if (!raw) return;
    ev.preventDefault();
    try {
      const item = JSON.parse(raw) as ToolboxItem;
      const pt = raycastGroundPlane(ev.clientX, ev.clientY);
      void insertToolboxItem(item, pt.x, pt.y, pt.z);
    } catch {
      logOutput('Failed to parse dropped Toolbox item payload');
    }
  });

  tbTabsEl.addEventListener('click', (ev) => {
    const btn = (ev.target as HTMLElement).closest('[data-tb-tab]') as HTMLElement | null;
    if (!btn) return;
    toolboxTab = (btn.dataset.tbTab as ToolboxTab) || 'marketplace';
    if (toolboxTab === 'recent') renderToolbox();
    else void fetchToolboxItems();
  });

  tbCatSelect.addEventListener('change', () => {
    toolboxCat = (tbCatSelect.value as ToolboxCategory) || 'models';
    toolboxItems = [];
    void fetchToolboxItems();
  });

  tbSearchInput.addEventListener('input', () => {
    toolboxQuery = tbSearchInput.value;
    if (toolboxTab === 'recent') {
      renderToolbox();
      return;
    }
    if (toolboxDebounce !== null) window.clearTimeout(toolboxDebounce);
    toolboxDebounce = window.setTimeout(() => {
      toolboxDebounce = null;
      void fetchToolboxItems();
    }, 180);
  });

  qabEl.addEventListener('click', (ev) => {
    const btn = (ev.target as HTMLElement).closest('[data-qab]') as HTMLButtonElement | null;
    if (!btn || btn.disabled || btn.hasAttribute('disabled')) return;
    const cmd = btn.dataset.qab;
    const running = isSimulationRunning(state);
    if (cmd === 'new') {
      stopPlayViewport();
      dispatchEvent(7);
    } else if (cmd === 'undo') dispatchEvent(20);
    else if (cmd === 'redo') dispatchEvent(21);
    else if (cmd === 'play') {
      if (running) return;
      startPlayViewport();
      dispatchEvent(9, 24);
    } else if (cmd === 'stop') {
      if (!running) return;
      stopPlayViewport();
      dispatchEvent(9, 25);
    }
  });

  startSearch.addEventListener('input', () => {
    dispatchEvent(13, 0, startSearch.value);
  });

  appEl.querySelectorAll('[data-close-dock]').forEach((el) => {
    el.addEventListener('click', () => {
      const dock = (el as HTMLElement).dataset.closeDock;
      if (dock === 'toolbox') toggleToolbox(false);
      else if (dock === 'explorer') dispatchEvent(9, 20);
      else if (dock === 'properties') dispatchEvent(9, 21);
      else if (dock === 'output') dispatchEvent(9, 22);
    });
  });

  cmdInput.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter') {
      const cmd = cmdInput.value.trim();
      if (cmd) {
        cmdHistory.unshift(cmd);
        cmdHistIdx = -1;
        const evalLua = (window as any).__kiemfpEvalLua;
        if (typeof evalLua === 'function') {
          logOutput(`> ${cmd}`);
          const res = evalLua(cmd);
          if (res && typeof res === 'object') {
            logOutput(String(res.text ?? (res.ok ? '(nil)' : 'Lua error')));
          } else {
            logOutput(String(res ?? '(nil)'));
          }
        } else {
          dispatchEvent(11, 0, cmd);
        }
        cmdInput.value = '';
      }
    } else if (ev.key === 'ArrowUp') {
      if (cmdHistory.length > 0) {
        cmdHistIdx = Math.min(cmdHistory.length - 1, cmdHistIdx + 1);
        cmdInput.value = cmdHistory[cmdHistIdx];
        ev.preventDefault();
      }
    } else if (ev.key === 'ArrowDown') {
      if (cmdHistIdx > 0) {
        cmdHistIdx--;
        cmdInput.value = cmdHistory[cmdHistIdx];
      } else {
        cmdHistIdx = -1;
        cmdInput.value = '';
      }
      ev.preventDefault();
    }
  });

  // Left-click picking in viewport
  canvas.addEventListener('click', (ev) => {
    if (!state || state.screen !== 1) return;
    const rect = canvas.getBoundingClientRect();
    const x = ev.clientX - rect.left;
    const y = ev.clientY - rect.top;
    for (let i = lastPickedBounds.length - 1; i >= 0; i--) {
      const b = lastPickedBounds[i];
      if (x >= b.minX && x <= b.maxX && y >= b.minY && y <= b.maxY) {
        dispatchEvent(10, b.id);
        return;
      }
    }
  });

  // Draggable vertical splitter (Left Toolbox dock / Viewport)
  splitLeft.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const startX = ev.clientX;
    const startW = leftDockWidth;
    const onMove = (me: PointerEvent) => {
      leftDockWidth = Math.max(196, Math.min(440, startW + (me.clientX - startX)));
      leftCol.style.flexBasis = `${leftDockWidth}px`;
      leftCol.style.width = `${leftDockWidth}px`;
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  });

  // Draggable vertical splitter (Viewport / Right dock)
  splitRight.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const startX = ev.clientX;
    const startW = rightDockWidth;
    const onMove = (me: PointerEvent) => {
      rightDockWidth = Math.max(150, Math.min(500, startW - (me.clientX - startX)));
      rightCol.style.flexBasis = `${rightDockWidth}px`;
      rightCol.style.width = `${rightDockWidth}px`;
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  });

  // Draggable horizontal splitter (Explorer / Properties)
  splitProps.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const rect = rightCol.getBoundingClientRect();
    const onMove = (me: PointerEvent) => {
      if (rect.height < 80) return;
      explorerPct = Math.max(20, Math.min(80, ((me.clientY - rect.top) / rect.height) * 100));
      dockExplorer.style.flex = `1 1 ${explorerPct}%`;
      dockProperties.style.flex = `1 1 ${100 - explorerPct}%`;
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  });

  // Draggable horizontal splitter (Viewport / Output)
  splitOutput.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const startY = ev.clientY;
    const startH = dockOutput.getBoundingClientRect().height;
    const onMove = (me: PointerEvent) => {
      const h = Math.max(80, Math.min(360, startH - (me.clientY - startY)));
      dockOutput.style.flex = `0 0 ${h}px`;
      dockOutput.style.height = `${h}px`;
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  });

  // Output dock toolbar & right-click context menu
  let outputCtxMenu: HTMLElement | null = null;
  function closeOutputCtxMenu(): void {
    if (outputCtxMenu) {
      outputCtxMenu.remove();
      outputCtxMenu = null;
    }
  }
  function closeOutputOptsMenu(): void {
    outputOptsMenu.hidden = true;
    outputOptsBtn.setAttribute('aria-expanded', 'false');
  }

  outputFilterInput.addEventListener('input', () => {
    outputFilterText = outputFilterInput.value;
    renderOutputDock();
  });

  outputToolbar.querySelectorAll<HTMLButtonElement>('[data-out-level]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const lvl = (btn.dataset.outLevel || 'all') as 'all' | OutputLevel;
      outputLevelFilter = lvl;
      outputToolbar.querySelectorAll('[data-out-level]').forEach((b) => {
        b.classList.toggle('is-active', b === btn);
      });
      renderOutputDock();
    });
  });

  outputClearBtn.addEventListener('click', () => {
    clearOutputEntries();
  });

  outputOptsBtn.addEventListener('click', (ev) => {
    ev.stopPropagation();
    const nextOpen = outputOptsMenu.hidden;
    outputOptsMenu.hidden = !nextOpen;
    outputOptsBtn.setAttribute('aria-expanded', nextOpen ? 'true' : 'false');
  });

  outputOptsMenu.addEventListener('click', (ev) => {
    ev.stopPropagation();
  });

  outputOptTs.addEventListener('change', () => {
    outputShowTimestamp = outputOptTs.checked;
    renderOutputDock();
  });

  outputOptCtx.addEventListener('change', () => {
    outputShowContext = outputOptCtx.checked;
    renderOutputDock();
  });

  outputOptClearPlay.addEventListener('change', () => {
    outputClearOnPlay = outputOptClearPlay.checked;
  });

  outputList.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    closeOutputCtxMenu();
    closeOutputOptsMenu();
    const menu = document.createElement('div');
    menu.className = 'st-output-ctx-menu';
    menu.style.left = `${Math.min(window.innerWidth - 152, ev.clientX)}px`;
    menu.style.top = `${Math.min(window.innerHeight - 96, ev.clientY)}px`;
    const targetLine = (ev.target as HTMLElement | null)?.closest('.st-output-line') as HTMLElement | null;
    const lineText = targetLine ? (targetLine.textContent || '').trim() : '';

    const addItem = (label: string, onClick: () => void) => {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'st-output-ctx-item';
      b.textContent = label;
      b.addEventListener('click', () => {
        closeOutputCtxMenu();
        onClick();
      });
      menu.appendChild(b);
    };

    addItem('Copy', () => {
      const sel = window.getSelection();
      const selected = sel ? sel.toString() : '';
      const text = selected || lineText || outputList.innerText || '';
      if (text && navigator.clipboard && navigator.clipboard.writeText) {
        void navigator.clipboard.writeText(text).catch(() => {});
      }
    });
    addItem('Select All', () => {
      const range = document.createRange();
      range.selectNodeContents(outputList);
      const sel = window.getSelection();
      if (sel) {
        sel.removeAllRanges();
        sel.addRange(range);
      }
    });
    addItem('Clear Output', () => {
      clearOutputEntries();
    });

    document.body.appendChild(menu);
    outputCtxMenu = menu;
  });

  document.addEventListener('click', () => {
    closeOutputOptsMenu();
    closeOutputCtxMenu();
  });
  document.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape') {
      closeOutputOptsMenu();
      closeOutputCtxMenu();
    }
  });

  async function fetchAccountAndGames(): Promise<void> {
    if (!exp) return;
    try {
      const uResp = await fetch('/v1/users/authenticated', { credentials: 'same-origin' });
      if (uResp.ok) {
        const u = await uResp.json();
        const name = u?.name || u?.displayName || '';
        if (name) exp.rbx_studio_wasm_set_user(writeScratchString(String(name)));
      }
    } catch {
      // anonymous / offline
    }
    try {
      const gResp = await fetch('/v1/user/universes', { credentials: 'same-origin' });
      if (gResp.ok) {
        const json = await gResp.json();
        const rows = Array.isArray(json) ? json : Array.isArray(json?.data) ? json.data : [];
        if (rows.length > 0) {
          exp.rbx_studio_wasm_clear_games();
          for (const g of rows.slice(0, 32)) {
            const rawPid = g.rootPlaceId || g.placeId || g.id || 0;
            const pidStr = String(rawPid);
            const name = String(g.name || 'Untitled Place');
            const desc = String(g.description || '');
            const nPtr = writeTempString(name, 0);
            const dPtr = writeTempString(desc, 256);
            if (typeof exp.rbx_studio_wasm_add_game_str === 'function') {
              const idPtr = writeTempString(pidStr, 512);
              exp.rbx_studio_wasm_add_game_str(idPtr, nPtr, dPtr);
            } else {
              exp.rbx_studio_wasm_add_game(Number(rawPid) || 0, nPtr, dPtr);
            }
          }
        }
      }
    } catch {
      // offline
    }
    renderUi();
  }

  async function boot(): Promise<void> {
    const t0 = performance.now();
    if (loaderStatus) loaderStatus.textContent = 'Loading Roblox Studio...';

    let result: WebAssembly.WebAssemblyInstantiatedSource;
    try {
      if (typeof WebAssembly.instantiateStreaming === 'function') {
        const resp = await fetch(WASM_URL);
        wasmByteLength = Number(resp.headers.get('content-length') || 0);
        result = await WebAssembly.instantiateStreaming(resp, {});
      } else {
        const ab = await (await fetch(WASM_URL)).arrayBuffer();
        wasmByteLength = ab.byteLength;
        result = await WebAssembly.instantiate(ab, {});
      }
    } catch {
      const ab = await (await fetch(WASM_URL)).arrayBuffer();
      wasmByteLength = ab.byteLength;
      result = await WebAssembly.instantiate(ab, {});
    }

    exp = result.instance.exports as unknown as WasmExports;
    mem = exp.memory;
    exp.rbx_studio_wasm_init();
    bootMs = Math.round(performance.now() - t0);

    nativeInput = installStudioNativeInput({
      shellEl: appEl,
      viewportEl: viewportWrap,
      canvasEl: canvas,
      explorerEl: explorerTree,
      dispatchEvent,
      cameraOrbit: (dyaw, dpitch) => exp?.rbx_studio_wasm_camera_orbit(dyaw, dpitch),
      cameraMove: (fwd, right, up) => exp?.rbx_studio_wasm_camera_move(fwd, right, up),
      cameraZoom: (delta) => exp?.rbx_studio_wasm_camera_zoom(delta),
      openRbxlBytes: (bytes, name) => loadPlaceBytes(bytes, name),
      getPlaceName: () => state?.placeTitle || 'Baseplate',
      getSelectedId: () => state?.selectedId || 0,
      isDirty: () => Boolean(state?.dirty),
      hasActivePopup: () =>
        Boolean(state?.activeModal || state?.fileMenuOpen || state?.accountMenuOpen || state?.contextMenu?.open),
      isRunning: () => isSimulationRunning(state),
      isPlayIframeActive: () => playMode && Boolean(playIframe),
      onStopPlay: () => {
        stopPlayViewport();
        dispatchEvent(9, 25);
      },
      onFocusCamera: () => focusSelectedPart(),
      onNotify: (msg) => setStatus(msg),
    });

    renderUi();

    // Hide loader cleanly
    if (loaderEl) {
      loaderEl.classList.add('is-hidden');
      window.setTimeout(() => loaderEl.setAttribute('hidden', ''), 220);
    }

    // Expose handle for debugging / E2E checks
    (window as any).__STUDIO_WASM__ = {
      exports: exp,
      memory: mem,
      bootMs,
      dispatchEvent,
      loadPlaceBytes,
      getState: () => state,
    };

    // Handle ?placeId=<id>&title=<name> launch query
    const url = new URL(window.location.href);
    const placeId = url.searchParams.get('placeId');
    const title = url.searchParams.get('title') || undefined;
    if (placeId) {
      openPlaceInEditor(placeId, title);
    }

    void fetchAccountAndGames();
    window.requestAnimationFrame(drawViewport);
  }

  boot().catch((err) => {
    const msg = err && err.message ? err.message : String(err);
    if (loaderStatus) loaderStatus.textContent = `Failed to load Roblox Studio: ${msg}`;
  });
}
