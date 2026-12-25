/* Roblox Studio 0.578.0.5780566 Web Shell + 3D Viewport Renderer */
import './studio-ui-shell.css';
import iconMapRaw from '../../../../docs/studio-0578-icon-map.json';
import {
  renderStudioModal,
  renderContextMenu,
  type StudioUiEventFn,
  type StudioAnchorRect,
} from './studio-modals';
import {
  mountStudioToolbox,
  rewriteToolboxThumbUrl,
  type StudioToolboxController,
  type ToolboxItem,
} from './studio-toolbox';
import {
  installStudioNativeInput,
  type StudioNativeInputHandle,
} from './studio-native-input';
import {
  createStudioWebGLViewport,
  type StudioWebGLViewportHandle,
} from './studio-webgl-viewport';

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
function bustStudioIconUrl(src: string): string {
  if (
    !src.includes('?') &&
    src.endsWith('.png') &&
    (src.startsWith('/studio-icons/ribbon_') ||
      src.startsWith('/studio-icons/qab_') ||
      src.startsWith('/studio-icons/file_'))
  ) {
    return `${src}?v=4`;
  }
  return src;
}

function imgIcon(src: string | undefined, size: number, cls = ''): string {
  if (!src) {
    return `<span class="st-rib-icon-fallback" aria-hidden="true"></span>`;
  }
  return `<img src="${bustStudioIconUrl(src)}" width="${size}" height="${size}" alt="" draggable="false"${cls ? ` class="${cls}"` : ''} />`;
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
  collisions: 'toggleCollisionCheckAction',
  'join surfaces': 'toggleJointCreationAction',
  'dragger mode': 'draggerMode',
  dragger: 'draggerMode',
};

/* Override broken/placeholder qrc icons with verified PNGs from public/studio-icons/ */
const RIBBON_ICON_OVERRIDES: Record<string, { icon16?: string; icon32?: string }> = {
  layoutMenu: {
    icon16: '/studio-icons/ribbon_switchwindows_16.png',
    icon32: '/studio-icons/ribbon_switchwindows_32.png',
  },
  draggerMode: {
    icon16: '/studio-icons/ribbon_draggermode_16.png',
    icon32: '/studio-icons/ribbon_draggermode_32.png',
  },
  toggleCollisionCheckAction: {
    icon16: '/studio-icons/ribbon_collisions_16.png',
    icon32: '/studio-icons/ribbon_collisions_32.png',
  },
  toggleJointCreationAction: {
    icon16: '/studio-icons/ribbon_joinsurfaces_16.png',
    icon32: '/studio-icons/ribbon_joinsurfaces_32.png',
  },
  toggleRotateGridAction: {
    icon16: '/studio-icons/ribbon_snap_rotate_16.png',
    icon32: '/studio-icons/ribbon_snap_rotate_16.png',
  },
  toggleDragGridAction: {
    icon16: '/studio-icons/ribbon_snap_move_16.png?v=4',
    icon32: '/studio-icons/ribbon_snap_move_16.png?v=4',
  },
  togglePivotSnapAction: {
    icon16: '/studio-icons/ribbon_pivot_snap_16.png?v=4',
    icon32: '/studio-icons/ribbon_pivot_snap_16.png?v=4',
  },
  remoteDebugDockWidgetAction: {
    icon16: '/studio-icons/ribbon_remote_debugger_16.png?v=4',
    icon32: '/studio-icons/ribbon_remote_debugger_16.png?v=4',
  },
  gridSizeToTwoAction: {
    icon16: '/studio-icons/ribbon_grid_2_16.png?v=4',
    icon32: '/studio-icons/ribbon_grid_2_16.png?v=4',
  },
  gridSizeToFourAction: {
    icon16: '/studio-icons/ribbon_grid_4_16.png?v=4',
    icon32: '/studio-icons/ribbon_grid_4_16.png?v=4',
  },
  gridSizeToSixteenAction: {
    icon16: '/studio-icons/ribbon_grid_16_16.png?v=4',
    icon32: '/studio-icons/ribbon_grid_16_16.png?v=4',
  },
  testStatsAction: {
    icon16: '/studio-icons/ribbon_stats_16.png?v=4',
    icon32: '/studio-icons/ribbon_stats_16.png?v=4',
  },
  testRenderStatsAction: {
    icon16: '/studio-icons/ribbon_stats_render_16.png?v=4',
    icon32: '/studio-icons/ribbon_stats_render_16.png?v=4',
  },
  testPhysicsStatsAction: {
    icon16: '/studio-icons/ribbon_stats_physics_16.png?v=4',
    icon32: '/studio-icons/ribbon_stats_physics_16.png?v=4',
  },
  testNetworkStatsAction: {
    icon16: '/studio-icons/ribbon_stats_network_16.png?v=4',
    icon32: '/studio-icons/ribbon_stats_network_16.png?v=4',
  },
  testSummaryStatsAction: {
    icon16: '/studio-icons/ribbon_stats_summary_16.png?v=4',
    icon32: '/studio-icons/ribbon_stats_summary_16.png?v=4',
  },
  serverMode: {
    icon16: '/studio-icons/ribbon_server_16.png?v=4',
    icon32: '/studio-icons/ribbon_server_16.png?v=4',
  },
  playersMode: {
    icon16: '/studio-icons/ribbon_player_16.png?v=4',
    icon32: '/studio-icons/ribbon_player_32.png?v=4',
  },
  playerEmulatorToggleAction: {
    icon16: '/studio-icons/ribbon_player_16.png?v=4',
    icon32: '/studio-icons/ribbon_player_32.png?v=4',
  },
  r15migratorAction: {
    icon16: '/studio-icons/ribbon_character_32.png?v=4',
    icon32: '/studio-icons/ribbon_character_32.png?v=4',
  },
  robloxClassicAction: {
    icon16: '/studio-icons/ribbon_avatarsettings_32.png?v=4',
    icon32: '/studio-icons/ribbon_avatarsettings_32.png?v=4',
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
      const ov = RIBBON_ICON_OVERRIDES[act];
      if (ov) {
        return wantSize === 32 ? ov.icon32 || ov.icon16 : ov.icon16 || ov.icon32;
      }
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

function startPagePlaceholderIcon(theme?: string): string {
  const isDark =
    theme === 'dark' ||
    (theme === undefined &&
      document.documentElement.dataset.studioTheme === 'dark');
  return isDark
    ? '/studio-icons/startpage_placeholder_dark.png'
    : '/studio-icons/startpage_placeholder_light.png';
}

function placeThumbHtml(placeId: number, fallbackIcon: string): string {
  const cached = placeId > 0 ? placeThumbCache.get(placeId) : undefined;
  if (cached) {
    return `<div class="st-card-thumb" data-place-thumb="${placeId}"><img class="st-card-thumb-real" src="${escapeHtml(cached)}" alt="" decoding="async" loading="lazy" /></div>`;
  }
  return `<div class="st-card-thumb" data-place-thumb="${placeId}">${imgIcon(fallbackIcon, 64)}</div>`;
}

function templateThumbHtml(t: StudioTemplate, theme?: string): string {
  return placeThumbHtml(templatePlaceId(t), startPagePlaceholderIcon(theme));
}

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
  let lastAutoExpandedSelId = 0;
  let explorerFilter = '';
  let lastExpClickId = 0;
  let lastExpClickTs = 0;
  let leftDockWidth = 272;
  let rightDockWidth = 223;
  let explorerPct = 50;

  // Toolbox state (open by default on Place Editor like native Roblox Studio)
  let toolboxOpen = true;
  let toolboxCtrl: StudioToolboxController | null = null;
  let modalAnchorRect: { modalName: string; rect: StudioAnchorRect } | null = null;

  function setModalAnchor(modalName: string, el: Element | null | undefined): void {
    if (!el || typeof el.getBoundingClientRect !== 'function') {
      modalAnchorRect = null;
      return;
    }
    const r = el.getBoundingClientRect();
    modalAnchorRect = {
      modalName,
      rect: {
        left: r.left,
        top: r.top,
        right: r.right,
        bottom: r.bottom,
        width: r.width,
        height: r.height,
      },
    };
  }

  function clearModalAnchor(onlyModal?: string): void {
    if (!onlyModal || modalAnchorRect?.modalName === onlyModal) {
      modalAnchorRect = null;
    }
  }

  // MODEL/AVATAR Snap to Grid inline controls state
  let snapRotateEnabled = false;
  let snapRotateStep = 45;
  let snapMoveEnabled = false;
  let snapMoveStep = 1;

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
  type StudioPlayMode = 'play' | 'playHere' | 'run';
  interface StudioCameraCFrame {
    x: number;
    y: number;
    z: number;
    yaw: number;
    pitch: number;
  }
  type StudioBridgeMsgType =
    | 'init_mode'
    | 'spawn_part'
    | 'insert_rbxm'
    | 'set_prop'
    | 'drag'
    | 'camera_cframe'
    | 'snapshot'
    | 'log'
    | 'ack';
  interface StudioBridgeEnvelope {
    bus: 'rbx-studio-live';
    seq: number;
    type: StudioBridgeMsgType;
    placeId: string;
    roomId?: string;
    mode?: StudioPlayMode;
    cameraCFrame?: StudioCameraCFrame;
    parts?: Array<Record<string, unknown>>;
    part?: Record<string, unknown>;
    item?: Record<string, unknown>;
    assetId?: number;
    name?: string;
    u?: number;
    v?: number;
    partId?: number;
    patch?: Record<string, unknown>;
    pos?: [number, number, number];
    players?: unknown[];
    dynParts?: unknown[];
    message?: string;
    level?: OutputLevel;
    ok?: boolean;
    action?: string;
    error?: string;
  }

  let selectedPlayMode: StudioPlayMode = 'play';
  let activePlayMode: StudioPlayMode = 'play';
  let ribbonSplitMenuEl: HTMLElement | null = null;
  let toolboxDragBypassActive = false;
  let bridgeSeq = 0;
  let playIframe: HTMLIFrameElement | null = null;
  let liveRoomId = '';
  let syncedRoomId = '';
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
    // Removed non-Studio telemetry pill from Command Bar for native 0.578 parity.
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

  function serializeEditParts(): Array<Record<string, unknown>> {
    return (state?.parts || []).filter(isUserEditPart).map((p) => ({
      id: p.id,
      name: p.name,
      className: p.className,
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
      canCollide: p.canCollide === undefined ? true : Boolean(p.canCollide),
      shape: partShapeCode(p.className),
    }));
  }

  function sendBridgeMessage(
    type: StudioBridgeMsgType,
    extra?: Omit<StudioBridgeEnvelope, 'bus' | 'seq' | 'type' | 'placeId'>,
  ): StudioBridgeEnvelope {
    ensureLiveChannel();
    const pid = Number(activePlaceId) > 0 ? activePlaceId : '1818';
    const env: StudioBridgeEnvelope = {
      bus: 'rbx-studio-live',
      seq: ++bridgeSeq,
      type,
      placeId: String(pid),
      ...(liveRoomId ? { roomId: liveRoomId } : {}),
      mode: activePlayMode,
      ...(extra || {}),
    };
    if (liveChan) {
      try {
        liveChan.postMessage(env);
      } catch {
        // ignore channel close race
      }
    }
    try {
      playIframe?.contentWindow?.postMessage(env, window.location.origin);
    } catch {
      // ignore cross-origin or detached iframe
    }
    return env;
  }

  function sendInitModeEnvelope(mode: StudioPlayMode = activePlayMode): void {
    const cam = mode === 'playHere' ? glViewport.getCameraState() : undefined;
    sendBridgeMessage('init_mode', {
      mode,
      ...(cam ? { cameraCFrame: cam } : {}),
      parts: serializeEditParts(),
    });
  }

  function applyIncomingSnapshot(rawPlayers: unknown, rawDynParts: unknown): void {
    const nextPlayers = rawPlayers !== undefined ? normalizeLivePlayers(rawPlayers) : livePlayers;
    const nextDynParts = rawDynParts !== undefined ? normalizeLiveDynParts(rawDynParts) : liveDynParts;
    const changed =
      JSON.stringify(nextPlayers) !== JSON.stringify(livePlayers) ||
      JSON.stringify(nextDynParts) !== JSON.stringify(liveDynParts);
    if (!changed) return;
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

  function handleIncomingBridgeMessage(raw: unknown): void {
    if (!raw || typeof raw !== 'object') return;
    const msg = raw as Record<string, unknown>;
    const type = typeof msg.type === 'string' ? msg.type : '';
    if (type === 'play_frame_room' || type === 'play_frame_ready') {
      const rid = String(msg.roomId || '').trim();
      if (rid) {
        const isNew = rid !== liveRoomId;
        liveRoomId = rid;
        if (playMode) {
          sendInitModeEnvelope(activePlayMode);
          if (syncedRoomId !== rid) {
            void syncEditPartsToLiveRoom(rid);
          } else if (isNew) {
            void pollLiveRoom();
          }
        }
      }
    } else if (type === 'play_frame_stage' && playMode) {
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
    } else if (type === 'snapshot' && playMode) {
      applyIncomingSnapshot(msg.players, msg.dynParts);
    } else if (type === 'log' && playMode) {
      const text = typeof msg.message === 'string' ? msg.message.trim() : '';
      if (text) logOutput(text);
    } else if (type === 'ack' && playMode) {
      if (msg.ok === false && typeof msg.error === 'string' && msg.error.trim()) {
        logOutput(`Play bridge ${String(msg.action || 'op')} failed: ${msg.error.trim()}`);
      } else if (msg.dynParts !== undefined || msg.players !== undefined) {
        applyIncomingSnapshot(msg.players, msg.dynParts);
      }
    }
  }

  let liveWindowMsgBound = false;

  function ensureLiveChannel(): void {
    if (!liveChan && typeof BroadcastChannel !== 'undefined') {
      liveChan = new BroadcastChannel('rbx-studio-live');
      liveChan.addEventListener('message', (ev) => {
        handleIncomingBridgeMessage(ev?.data);
      });
    }
    if (!liveWindowMsgBound) {
      liveWindowMsgBound = true;
      window.addEventListener('message', (ev) => {
        if (ev.origin !== window.location.origin) return;
        handleIncomingBridgeMessage(ev.data);
      });
    }
  }

  function clearLiveRoomState(): void {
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
      applyIncomingSnapshot(nextPlayers, nextDynParts);
    } catch {
      // ignore transient network errors during snapshot fetch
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
      sendBridgeMessage('spawn_part', {
        partId: newId > 0 ? newId : undefined,
        part: { ...payload, ...(newId > 0 ? { id: newId } : {}) },
      });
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
      const keys = Object.keys(patch);
      const isDragOnly =
        keys.length > 0 && keys.every((k) => k === 'x' || k === 'y' || k === 'z');
      if (isDragOnly) {
        const cur = idx >= 0 ? liveDynParts[idx] : undefined;
        sendBridgeMessage('drag', {
          partId,
          pos: [
            Number(patch.x ?? cur?.x ?? 0),
            Number(patch.y ?? cur?.y ?? 0),
            Number(patch.z ?? cur?.z ?? 0),
          ],
          patch,
        });
      } else {
        sendBridgeMessage('set_prop', { partId, patch });
      }
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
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
          <span class="st-qab-play-split">
            <button type="button" class="st-qab-btn" data-qab="play" title="Play (F5)">${imgIcon(ICON_MAP.qab.simulationPlayAction?.icon16, 16)}</button>
            <button type="button" class="st-qab-btn st-qab-play-caret" data-qab="play-menu" title="Play Options" aria-haspopup="menu" aria-expanded="false"><img class="st-split-caret-img" src="/studio-icons/dropdown_arrow_light.png" width="8" height="8" alt="" draggable="false" /></button>
          </span>
          <button type="button" class="st-qab-btn" data-qab="stop" title="Stop">${imgIcon(ICON_MAP.qab.simulationStopAction?.icon16, 16)}</button>
        </div>
        <nav class="st-tabs" id="st-tabs" role="tablist" aria-label="Ribbon Tabs"></nav>
        <div class="st-topbar-spacer"></div>
        <button type="button" class="st-collab-btn" id="st-collab-btn" disabled aria-disabled="true" title="Not wired to engine yet">Collaborate</button>
        <button type="button" class="st-account-btn" id="st-account-btn" aria-haspopup="true" aria-expanded="false">
          <span id="st-account-label">Roblox</span><img class="st-caret-img" id="st-account-caret" src="/studio-icons/dropdown_arrow_light.png" alt="" width="10" height="10" />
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
          <div class="st-doctab is-active" data-doctab="place">
            <span class="st-doctab-title" id="st-doctab-title">Baseplate.rbxl</span>
            <button type="button" class="st-doctab-close" id="st-doctab-close" title="Close Place (Ctrl+W)">×</button>
          </div>
          <div class="st-docstrip-spacer" id="st-docstrip-spacer"></div>
        </div>
        <div class="st-workspace" id="st-workspace">
          <aside class="st-left-col" id="st-left-col" hidden>
            <section class="st-dock-panel st-dock-toolbox" id="st-dock-toolbox">
              <div class="st-dock-titlebar">
                <span>Toolbox</span>
                <button type="button" class="st-dock-close" data-close-dock="toolbox" title="Close Toolbox">×</button>
              </div>
              <div class="st-tb-mount" id="st-tb-mount" style="flex:1 1 auto;min-height:0;display:flex;flex-direction:column;"></div>
            </section>
          </aside>
          <div class="st-split-v" id="st-split-left" hidden></div>
          <div class="st-center-col">
            <div class="st-viewport-wrap" id="st-viewport-wrap">
              <canvas id="studio-canvas" tabindex="0"></canvas>
              <div class="st-script-editor" id="st-script-editor" hidden>
                <div class="st-script-gutter" id="st-script-gutter" aria-hidden="true">1</div>
                <textarea class="st-script-textarea" id="st-script-textarea" spellcheck="false" autocomplete="off" autocapitalize="off" aria-label="Script Editor"></textarea>
              </div>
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
              <div class="st-exp-filter-wrap">
                <input type="search" class="st-exp-filter" id="st-explorer-filter" placeholder="Filter workspace" autocomplete="off" aria-label="Filter Explorer" />
              </div>
              <div class="st-dock-body" id="st-explorer-tree" tabindex="0"></div>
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
  const docStripEl = document.getElementById('st-docstrip') as HTMLElement;
  const docStripSpacer = document.getElementById('st-docstrip-spacer') as HTMLElement;
  const docTabTitle = document.getElementById('st-doctab-title') as HTMLElement;
  const docTabClose = document.getElementById('st-doctab-close') as HTMLButtonElement;
  const scriptEditorEl = document.getElementById('st-script-editor') as HTMLElement;
  const scriptGutterEl = document.getElementById('st-script-gutter') as HTMLElement;
  const scriptTextareaEl = document.getElementById('st-script-textarea') as HTMLTextAreaElement;

  interface OpenScriptTab {
    id: number;
    name: string;
    className: string;
    source: string;
  }
  const SCRIPT_CLASSES = new Set(['Script', 'LocalScript', 'ModuleScript']);
  const scriptSourceStore = new Map<number, string>();
  const openScriptTabs: OpenScriptTab[] = [];
  let activeDocTab: 'place' | number = 'place';

  function defaultScriptSource(className: string): string {
    if (className === 'ModuleScript') {
      return 'local module = {}\n\nreturn module\n';
    }
    return 'print("Hello world!")\n';
  }

  function syncScriptGutter(): void {
    const lines = Math.max(1, scriptTextareaEl.value.split('\n').length);
    const nums: string[] = [];
    for (let i = 1; i <= lines; i++) nums.push(String(i));
    scriptGutterEl.textContent = nums.join('\n');
    scriptGutterEl.scrollTop = scriptTextareaEl.scrollTop;
  }

  function renderDocTabs(): void {
    const placeTab = docStripEl.querySelector('[data-doctab="place"]') as HTMLElement | null;
    if (placeTab) {
      placeTab.classList.toggle('is-active', activeDocTab === 'place');
    }
    docStripEl.querySelectorAll('[data-script-tab-id]').forEach((el) => el.remove());
    for (const tab of openScriptTabs) {
      const btn = document.createElement('div');
      btn.className = `st-doctab${activeDocTab === tab.id ? ' is-active' : ''}`;
      btn.dataset.scriptTabId = String(tab.id);
      const iconKey = tab.className === 'LocalScript' ? 'localscript' : tab.className === 'ModuleScript' ? 'modulescript' : 'script';
      btn.innerHTML = `${classSpriteHtml(tab.className, iconKey, 'st-doctab-icon')}<span class="st-doctab-title">${escapeHtml(tab.name)}</span><button type="button" class="st-doctab-close" data-close-script-tab="${tab.id}" title="Close Script">×</button>`;
      docStripEl.insertBefore(btn, docStripSpacer);
    }
    const showingScript = activeDocTab !== 'place';
    const activeTab = showingScript ? openScriptTabs.find((t) => t.id === activeDocTab) : undefined;
    if (showingScript && activeTab) {
      canvas.hidden = true;
      scriptEditorEl.hidden = false;
      if (document.activeElement !== scriptTextareaEl || scriptTextareaEl.dataset.scriptId !== String(activeTab.id)) {
        scriptTextareaEl.dataset.scriptId = String(activeTab.id);
        scriptTextareaEl.value = activeTab.source;
        syncScriptGutter();
      }
    } else {
      activeDocTab = 'place';
      if (placeTab) placeTab.classList.add('is-active');
      scriptEditorEl.hidden = true;
      canvas.hidden = false;
    }
  }

  function openScriptTab(node: { id: number; name: string; className: string }): void {
    let tab = openScriptTabs.find((t) => t.id === node.id);
    if (!tab) {
      const existingSource = scriptSourceStore.get(node.id) ?? defaultScriptSource(node.className);
      scriptSourceStore.set(node.id, existingSource);
      tab = { id: node.id, name: node.name, className: node.className, source: existingSource };
      openScriptTabs.push(tab);
    } else {
      tab.name = node.name;
    }
    activeDocTab = tab.id;
    renderDocTabs();
    scriptTextareaEl.focus();
  }

  function closeScriptTab(id: number): void {
    const idx = openScriptTabs.findIndex((t) => t.id === id);
    if (idx === -1) return;
    openScriptTabs.splice(idx, 1);
    if (activeDocTab === id) {
      const fallback = openScriptTabs[Math.min(idx, openScriptTabs.length - 1)];
      activeDocTab = fallback ? fallback.id : 'place';
    }
    renderDocTabs();
  }

  docStripEl.addEventListener('click', (ev) => {
    const target = ev.target as HTMLElement;
    const closeBtn = target.closest('[data-close-script-tab]') as HTMLElement | null;
    if (closeBtn) {
      ev.stopPropagation();
      closeScriptTab(Number(closeBtn.dataset.closeScriptTab || 0));
      return;
    }
    if (target.closest('[data-doctab="place"]') && !target.closest('#st-doctab-close')) {
      activeDocTab = 'place';
      renderDocTabs();
      return;
    }
    const scriptTabEl = target.closest('[data-script-tab-id]') as HTMLElement | null;
    if (scriptTabEl) {
      activeDocTab = Number(scriptTabEl.dataset.scriptTabId || 0);
      renderDocTabs();
    }
  });

  scriptTextareaEl.addEventListener('input', () => {
    const id = Number(scriptTextareaEl.dataset.scriptId || 0);
    const tab = openScriptTabs.find((t) => t.id === id);
    if (tab) {
      tab.source = scriptTextareaEl.value;
      scriptSourceStore.set(id, scriptTextareaEl.value);
    }
    syncScriptGutter();
  });
  scriptTextareaEl.addEventListener('scroll', () => {
    scriptGutterEl.scrollTop = scriptTextareaEl.scrollTop;
  });
  scriptTextareaEl.addEventListener('keydown', (ev) => {
    if (ev.key === 'Tab') {
      ev.preventDefault();
      const start = scriptTextareaEl.selectionStart;
      const end = scriptTextareaEl.selectionEnd;
      const val = scriptTextareaEl.value;
      scriptTextareaEl.value = val.slice(0, start) + '\t' + val.slice(end);
      scriptTextareaEl.selectionStart = scriptTextareaEl.selectionEnd = start + 1;
      scriptTextareaEl.dispatchEvent(new Event('input'));
    }
  });
  const leftCol = document.getElementById('st-left-col') as HTMLElement;
  const splitLeft = document.getElementById('st-split-left') as HTMLElement;
  const tbMountEl = document.getElementById('st-tb-mount') as HTMLElement;
  const viewportWrap = document.getElementById('st-viewport-wrap') as HTMLElement;
  const canvas = document.getElementById('studio-canvas') as HTMLCanvasElement;
  const explorerFilterInput = document.getElementById('st-explorer-filter') as HTMLInputElement;
  const accountCaretImg = document.getElementById('st-account-caret') as HTMLImageElement;
  const glViewport: StudioWebGLViewportHandle = createStudioWebGLViewport(canvas, {
    onSelect: (id: number) => {
      selectedLivePartId = null;
      dispatchEvent(10, id);
    },
    onMovePart: (id: number, x: number, y: number, z: number) => {
      dispatchEvent(19, id, `pos=${x.toFixed(2)}, ${y.toFixed(2)}, ${z.toFixed(2)}`);
      if (playMode) {
        sendBridgeMessage('drag', { partId: id, pos: [x, y, z], patch: { x, y, z } });
      }
    },
    onScalePart: (id: number, sx: number, sy: number, sz: number, x: number, y: number, z: number) => {
      dispatchEvent(19, id, `size=${sx.toFixed(2)}, ${sy.toFixed(2)}, ${sz.toFixed(2)}`);
      dispatchEvent(19, id, `pos=${x.toFixed(2)}, ${y.toFixed(2)}, ${z.toFixed(2)}`);
      if (playMode) {
        sendBridgeMessage('set_prop', { partId: id, patch: { sx, sy, sz, x, y, z } });
      }
    },
  });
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
    glViewport.resetCamera();
    dispatchEvent(6, gameIdx, arg);
    if (pid && pid !== '0' && /^\d+$/.test(pid)) {
      fetchAndLoadPlaceAsset(pid, title);
    }
  }

  function loadPlaceBytes(bytes: Uint8Array, name: string): void {
    if (!exp || !mem) return;
    glViewport.resetCamera();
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
    const fallbackIcon = startPagePlaceholderIcon(state?.theme);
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

    const fallbackIcon = startPagePlaceholderIcon(state?.theme);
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
                  ${templateThumbHtml(t, st.theme)}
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
      const fallbackIcon = startPagePlaceholderIcon(st.theme);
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

  function setPlayIframeDragBypass(active: boolean): void {
    toolboxDragBypassActive = active;
    if (playIframe) {
      playIframe.style.pointerEvents = active && playMode ? 'none' : '';
    }
  }

  function ensureToolboxMounted(): StudioToolboxController {
    if (!toolboxCtrl) {
      toolboxCtrl = mountStudioToolbox({
        container: tbMountEl,
        onInsert: (item, dropX, dropY, dropZ) =>
          insertToolboxItem(item, dropX ?? 0, dropY ?? 0, dropZ ?? 0),
        onDragStart: () => {
          if (playMode && playIframe) {
            setPlayIframeDragBypass(true);
          }
        },
      });
    }
    return toolboxCtrl;
  }

  function renderToolbox(): void {
    leftCol.hidden = !toolboxOpen;
    splitLeft.hidden = !toolboxOpen;
    if (!toolboxOpen) return;
    leftCol.style.flexBasis = `${leftDockWidth}px`;
    leftCol.style.width = `${leftDockWidth}px`;
    ensureToolboxMounted();
  }

  function logOutput(msg: string): void {
    dispatchEvent(27, 0, msg.slice(0, 155));
  }

  function raycastGroundPlane(clientX: number, clientY: number): Vec3 {
    return glViewport.raycastGround(clientX, clientY);
  }

  function mapAssetRefUrl(raw: string): string {
    const s = String(raw || '').trim();
    if (!s) return '';
    if (s.startsWith('rbxasset://')) {
      return `/studio-content/${s.slice('rbxasset://'.length)}`;
    }
    const rbxId = s.match(/rbxassetid:\/\/(\d+)/i);
    if (rbxId) return `/v1/asset/?id=${rbxId[1]}`;
    const httpId = s.match(/^https?:\/\/(?:www\.)?roblox\.com\/asset\/?\?id=(\d+)/i);
    if (httpId) return `/v1/asset/?id=${httpId[1]}`;
    if (s.startsWith('/v1/asset/') || s.startsWith('/studio-content/')) return s;
    return '';
  }

  function extractBinaryPropAssetUrl(bytes: Uint8Array, propName: string): string {
    const needle = new TextEncoder().encode(propName);
    const maxScan = bytes.length - needle.length - 4;
    for (let i = 0; i <= maxScan; i++) {
      let hit = true;
      for (let j = 0; j < needle.length; j++) {
        if (bytes[i + j] !== needle[j]) {
          hit = false;
          break;
        }
      }
      if (!hit) continue;
      // Search a small window after the property name for an rbxasset/roblox asset URL string
      const winEnd = Math.min(bytes.length, i + needle.length + 512);
      let ascii = '';
      for (let k = i + needle.length; k < winEnd; k++) {
        const b = bytes[k];
        if (b >= 32 && b < 127) ascii += String.fromCharCode(b);
        else ascii += ' ';
      }
      const m = ascii.match(/(?:rbxassetid:\/\/\d+|rbxasset:\/\/[^\s"'<>]+|https?:\/\/(?:www\.)?roblox\.com\/asset\/?\?id=\d+)/i);
      if (m) {
        const mapped = mapAssetRefUrl(m[0]);
        if (mapped) return mapped;
      }
    }
    return '';
  }

  function extractSkyboxAndMeshes(bytes: Uint8Array, prevMaxPartId: number, rootId: number): void {
    const vp = glViewport as unknown as {
      setSkyboxFaces?: (faces: Record<string, string>) => void;
      setPartMesh?: (partId: number, spec: { meshUrl: string; textureUrl?: string; scale?: [number, number, number] }) => void;
    };
    const isXml =
      bytes.length >= 6 &&
      new TextDecoder('utf-8', { fatal: false }).decode(bytes.subarray(0, 64)).trimStart().startsWith('<');

    // 1. Skybox faces (SkyboxBk, SkyboxDn, SkyboxFt, SkyboxLf, SkyboxRt, SkyboxUp)
    const skyMap: Array<[string, string]> = [
      ['SkyboxBk', 'bk'],
      ['SkyboxDn', 'dn'],
      ['SkyboxFt', 'ft'],
      ['SkyboxLf', 'lf'],
      ['SkyboxRt', 'rt'],
      ['SkyboxUp', 'up'],
    ];
    const faces: Record<string, string> = {};
    if (isXml) {
      const xmlText = new TextDecoder('utf-8', { fatal: false }).decode(bytes);
      for (const [prop, key] of skyMap) {
        const re = new RegExp(`<Content[^>]*name="${prop}"[^>]*>[\\s\\S]*?<url>\\s*([^<]+?)\\s*</url>`, 'i');
        const m = xmlText.match(re);
        if (m) {
          const url = mapAssetRefUrl(m[1]);
          if (url) faces[key] = url;
        }
      }
      if (Object.keys(faces).length > 0) {
        vp.setSkyboxFaces?.(faces);
      }

      // 2. SpecialMesh items (MeshId, TextureId, Scale) matched to newly inserted Parts
      if (typeof vp.setPartMesh === 'function' && state?.parts) {
        const parts = state.parts;
        const newParts = parts.filter((p) => p.id > prevMaxPartId);
        // Walk XML <Item ...> stack to pair each SpecialMesh with its enclosing Part's Name
        const tagRe = /<(\/?)Item\b([^>]*)>/gi;
        const stack: Array<{ cls: string; name: string; start: number }> = [];
        let tm: RegExpExecArray | null;
        while ((tm = tagRe.exec(xmlText)) !== null) {
          const isClose = tm[1] === '/';
          if (!isClose) {
            const attrs = tm[2] || '';
            const clsM = attrs.match(/\bclass="([^"]+)"/i);
            const cls = clsM ? clsM[1] : '';
            stack.push({ cls, name: '', start: tm.index + tm[0].length });
          } else {
            const top = stack.pop();
            if (!top) continue;
            const body = xmlText.slice(top.start, tm.index);
            if (top.cls !== 'SpecialMesh') {
              // Capture part name on enclosing items lazily when needed
              const nameM = body.match(/<string[^>]*name="Name"[^>]*>([^<]+)<\/string>/i);
              if (nameM && !top.name) top.name = nameM[1].trim();
              continue;
            }
            const meshM = body.match(/<Content[^>]*name="MeshId"[^>]*>[\s\S]*?<url>\s*([^<]+?)\s*<\/url>/i);
            const texM = body.match(/<Content[^>]*name="TextureId"[^>]*>[\s\S]*?<url>\s*([^<]+?)\s*<\/url>/i);
            const meshUrl = meshM ? mapAssetRefUrl(meshM[1]) : '';
            if (!meshUrl) continue;
            const textureUrl = texM ? mapAssetRefUrl(texM[1]) : undefined;
            const sxM = body.match(/<Vector3[^>]*name="Scale"[^>]*>[\s\S]*?<X>([^<]+)<\/X>[\s\S]*?<Y>([^<]+)<\/Y>[\s\S]*?<Z>([^<]+)<\/Z>/i);
            const scale: [number, number, number] | undefined = sxM
              ? [Number(sxM[1]) || 1, Number(sxM[2]) || 1, Number(sxM[3]) || 1]
              : undefined;

            // Find parent Part name from the opening slice of parent Item
            let parentName = '';
            const parent = stack[stack.length - 1];
            if (parent) {
              const pSlice = xmlText.slice(parent.start, Math.min(xmlText.length, parent.start + 4096));
              const pnM = pSlice.match(/<string[^>]*name="Name"[^>]*>([^<]+)<\/string>/i);
              if (pnM) parentName = pnM[1].trim();
            }
            const target =
              (parentName ? newParts.find((p) => p.name === parentName) : undefined) ||
              newParts.find((p) => p.parentId === rootId) ||
              newParts[0] ||
              (parentName ? parts.find((p) => p.name === parentName) : undefined);
            if (target) {
              vp.setPartMesh(target.id, {
                meshUrl,
                ...(textureUrl ? { textureUrl } : {}),
                ...(scale ? { scale } : {}),
              });
            }
          }
        }
      }
    } else {
      // Binary .rbxm Skybox extraction
      for (const [prop, key] of skyMap) {
        const url = extractBinaryPropAssetUrl(bytes, prop);
        if (url) faces[key] = url;
      }
      if (Object.keys(faces).length > 0) {
        vp.setSkyboxFaces?.(faces);
      }
    }
  }

  async function insertToolboxItem(item: ToolboxItem, dropX: number, dropY: number, dropZ: number): Promise<void> {
    if (!exp || !mem) return;
    const cat = item.category || toolboxCtrl?.getState().category || 'models';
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
      toolboxCtrl?.recordRecent({ ...item, category: cat });
      return;
    }

    if (assetTypeId === 13 || cat === 'decals') {
      dispatchEvent(24, 0, 'Decal');
      const selId = state?.selectedId || 0;
      if (selId >= 100) {
        if (cleanName) dispatchEvent(16, selId, cleanName);
        if (assetId > 0) dispatchEvent(19, selId, `texture=rbxassetid://${assetId}`);
      }
      toolboxCtrl?.recordRecent({ ...item, category: cat });
      return;
    }

    if (playMode && liveRoomId) {
      await spawnLivePart({
        name: cleanName || 'ToolboxPart',
        x: dropX,
        y: dropY + 1,
        z: dropZ,
        sx: 4,
        sy: 2,
        sz: 4,
        anchored: true,
        shape: 1,
        nearPlayer: false,
      });
      toolboxCtrl?.recordRecent({ ...item, category: cat });
      return;
    }

    if (assetId <= 0) {
      logOutput(`Toolbox error: invalid assetId for "${cleanName || 'asset'}"`);
      return;
    }

    let bytes: Uint8Array;
    try {
      const resp = await fetch(`/v1/asset/?id=${encodeURIComponent(String(assetId))}`, {
        credentials: 'same-origin',
      });
      if (!resp.ok) {
        if (resp.status === 401) {
          logOutput(
            `Asset ${assetId} (${cleanName || cat}) requires a Roblox .ROBLOSECURITY cookie on assetdelivery.roblox.com (HTTP 401)`,
          );
        } else {
          logOutput(`Failed to fetch asset ${assetId} (${cleanName || cat}): HTTP ${resp.status}`);
        }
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
    const prevMaxPartId = (state?.parts || []).reduce((m, p) => Math.max(m, p.id), 0);
    new Uint8Array(mem.buffer).set(bytes, ptr);
    const rootId = exp.rbx_studio_wasm_insert_rbxm(ptr, bytes.length, dropX, dropY, dropZ);
    if (!rootId) {
      const err = readCString(exp.rbx_studio_wasm_get_last_error());
      logOutput(`Failed to insert asset ${assetId} (${cleanName || cat}): ${err || 'parse error'}`);
      return;
    }
    toolboxCtrl?.recordRecent({ ...item, category: cat });
    lastRenderKey = '';
    renderUi();
    extractSkyboxAndMeshes(bytes, prevMaxPartId, rootId);
    if (state && state.screen === 1 && !playMode && activeDocTab === 'place') {
      glViewport.render(state);
    }
  }

  function toggleToolbox(force?: boolean): void {
    toolboxOpen = force !== undefined ? force : !toolboxOpen;
    renderToolbox();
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

  function playModeMeta(mode: StudioPlayMode): { label: string; action: string; icon16: string; icon32: string; desc: string } {
    if (mode === 'playHere') {
      return {
        label: 'Play Here',
        action: 'simulationPlayFromCameraAction',
        icon16: ICON_MAP.ribbon.simulationPlayFromCameraAction?.icon16 || '/studio-icons/ribbon_playhere_16.png',
        icon32: ICON_MAP.ribbon.simulationPlayFromCameraAction?.icon32 || '/studio-icons/ribbon_playhere_32.png',
        desc: 'Play from the current camera position',
      };
    }
    if (mode === 'run') {
      return {
        label: 'Run',
        action: 'simulationRunAction',
        icon16: ICON_MAP.ribbon.simulationRunAction?.icon16 || '/studio-icons/ribbon_run_16.png',
        icon32: ICON_MAP.ribbon.simulationRunAction?.icon32 || '/studio-icons/ribbon_run_32.png',
        desc: 'Run simulation without spawning a player character',
      };
    }
    return {
      label: 'Play',
      action: 'simulationPlayAction',
      icon16: ICON_MAP.ribbon.simulationPlayAction?.icon16 || '/studio-icons/ribbon_play_16.png',
      icon32: ICON_MAP.ribbon.simulationPlayAction?.icon32 || '/studio-icons/ribbon_play_32.png',
      desc: 'Play the game inside the window (F5)',
    };
  }

  type RibbonSplitMenuKey =
    | 'placePartAction'
    | 'groupSelectionAction'
    | 'lockToolAction'
    | 'playGameActionGroup';

  interface RibbonSplitMenuItem {
    name: string;
    label: string;
    value?: string;
    tooltip: string;
    icon16: string;
    playMode?: StudioPlayMode;
    insertClass?: string;
    livePart?: { name: string; shape: number; sx: number; sy: number; sz: number };
  }

  /* Declarative split-button menus sourced from RobloxStudioRibbon.xml
   * (placePartAction :87-94/:189-196, groupSelectionAction :110-113/:202-205,
   *  lockToolAction :115-118/:206-209, playGameActionGroup :121-124). */
  const RIBBON_SPLIT_MENUS: Record<RibbonSplitMenuKey, ReadonlyArray<RibbonSplitMenuItem>> = {
    placePartAction: [
      {
        name: 'PartLargeAction',
        label: 'Block',
        value: 'Part',
        tooltip: 'Insert a block part',
        icon16: ICON_MAP.ribbon.PartLargeAction?.icon16 || '/studio-icons/ribbon_part_block_16.png',
        insertClass: 'Part',
        livePart: { name: 'Part', shape: 1, sx: 4, sy: 1, sz: 2 },
      },
      {
        name: 'SphereLargeAction',
        label: 'Sphere',
        value: 'Sphere',
        tooltip: 'Insert a sphere part',
        icon16: ICON_MAP.ribbon.SphereLargeAction?.icon16 || '/studio-icons/ribbon_part_sphere_16.png',
        insertClass: 'Part',
        livePart: { name: 'Sphere', shape: 0, sx: 2, sy: 2, sz: 2 },
      },
      {
        name: 'WedgeLargeAction',
        label: 'Wedge',
        value: 'WedgePart',
        tooltip: 'Insert a wedge part',
        icon16: ICON_MAP.ribbon.WedgeLargeAction?.icon16 || '/studio-icons/ribbon_part_wedge_16.png',
        insertClass: 'WedgePart',
        livePart: { name: 'Wedge', shape: 1, sx: 4, sy: 1, sz: 2 },
      },
      {
        name: 'CornerWedgeLargeAction',
        label: 'CornerWedge',
        value: 'CornerWedgePart',
        tooltip: 'Insert a corner wedge part',
        icon16:
          ICON_MAP.ribbon.CornerWedgeLargeAction?.icon16 || '/studio-icons/ribbon_part_cornerwedge_16.png',
        insertClass: 'CornerWedgePart',
        livePart: { name: 'CornerWedge', shape: 1, sx: 4, sy: 1, sz: 2 },
      },
      {
        name: 'CylinderLargeAction',
        label: 'Cylinder',
        value: 'Cylinder',
        tooltip: 'Insert a cylinder part',
        icon16: ICON_MAP.ribbon.CylinderLargeAction?.icon16 || '/studio-icons/ribbon_part_cylinder_16.png',
        insertClass: 'Part',
        livePart: { name: 'Cylinder', shape: 2, sx: 2, sy: 4, sz: 2 },
      },
    ],
    groupSelectionAction: [
      {
        name: 'groupSelectionAction',
        label: 'Group',
        tooltip: 'Group parts into a model',
        icon16: ICON_MAP.ribbon.groupSelectionAction?.icon16 || '/studio-icons/ribbon_group_16.png',
      },
      {
        name: 'groupSelectionFolderAction',
        label: 'Folder',
        tooltip: 'Group parts into a folder',
        icon16: ICON_MAP.ribbon.groupSelectionFolderAction?.icon16 || '/studio-icons/ribbon_folder_16.png',
        insertClass: 'Folder',
      },
      {
        name: 'ungroupSelectionAction',
        label: 'Ungroup',
        tooltip: 'Ungroup model',
        icon16: ICON_MAP.ribbon.ungroupSelectionAction?.icon16 || '/studio-icons/ribbon_ungroup_16.png',
      },
    ],
    lockToolAction: [
      {
        name: 'lockToolAction',
        label: 'Lock',
        tooltip: 'Lock mode',
        icon16: ICON_MAP.ribbon.lockAction?.icon16 || '/studio-icons/ribbon_lock_16.png',
      },
      {
        name: 'unlockAllAction',
        label: 'Unlock All',
        tooltip: 'Unlock all parts',
        icon16: ICON_MAP.ribbon.unlockAllAction?.icon16 || '/studio-icons/ribbon_unlock_16.png',
      },
    ],
    playGameActionGroup: [
      {
        name: 'simulationPlayAction',
        label: 'Play',
        value: 'simulationPlayAction',
        tooltip: 'Play the game inside the window (F5)',
        icon16: ICON_MAP.ribbon.simulationPlayAction?.icon16 || '/studio-icons/ribbon_play_16.png',
        playMode: 'play',
      },
      {
        name: 'simulationPlayFromCameraAction',
        label: 'Play Here',
        value: 'simulationPlayFromCameraAction',
        tooltip: 'Play from the current camera position',
        icon16: ICON_MAP.ribbon.simulationPlayFromCameraAction?.icon16 || '/studio-icons/ribbon_playhere_16.png',
        playMode: 'playHere',
      },
      {
        name: 'simulationRunAction',
        label: 'Run',
        value: 'simulationRunAction',
        tooltip: 'Run simulation without spawning a player character',
        icon16: ICON_MAP.ribbon.simulationRunAction?.icon16 || '/studio-icons/ribbon_run_16.png',
        playMode: 'run',
      },
    ],
  };

  function resolveRibbonSplitMenuKey(id: string, action?: string): RibbonSplitMenuKey | null {
    const keys: RibbonSplitMenuKey[] = [
      'placePartAction',
      'groupSelectionAction',
      'lockToolAction',
      'playGameActionGroup',
    ];
    for (const k of keys) {
      if (id === k || action === k) return k;
    }
    return null;
  }

  function findRibbonVerb(actionName: string, label: string): number | undefined {
    const groups = state?.ribbonGroups?.[state.activeTab] || [];
    for (const grp of groups) {
      for (const btn of grp.buttons || []) {
        if (btn.action === actionName || btn.id === actionName || btn.label === label) {
          return btn.verb;
        }
      }
    }
    return undefined;
  }

  function closeRibbonSplitMenu(): void {
    if (ribbonSplitMenuEl) {
      ribbonSplitMenuEl.remove();
      ribbonSplitMenuEl = null;
    }
    qabEl.querySelector('[data-qab="play-menu"]')?.setAttribute('aria-expanded', 'false');
    ribbonBody.querySelectorAll('[data-play-menu-toggle], [data-split-menu]').forEach((el) => {
      el.setAttribute('aria-expanded', 'false');
    });
  }

  function syncQabPlayButton(): void {
    const meta = playModeMeta(selectedPlayMode);
    const qabPlayBtn = qabEl.querySelector('[data-qab="play"]') as HTMLButtonElement | null;
    if (qabPlayBtn) {
      qabPlayBtn.title = meta.desc;
      qabPlayBtn.innerHTML = imgIcon(meta.icon16, 16);
    }
  }

  function launchPlayMode(mode: StudioPlayMode): void {
    selectedPlayMode = mode;
    closeRibbonSplitMenu();
    syncQabPlayButton();
    if (isSimulationRunning(state)) return;
    startPlayViewport(mode);
    dispatchEvent(9, 24);
    if (state) renderRibbon(state);
  }

  function openRibbonSplitMenu(menuKey: RibbonSplitMenuKey, anchorEl: HTMLElement): void {
    const anchorKey = `${menuKey}:${anchorEl.dataset.qab || anchorEl.dataset.playMenuToggle || anchorEl.dataset.splitMenu || 'ribbon'}`;
    const wasOpen = Boolean(ribbonSplitMenuEl && ribbonSplitMenuEl.dataset.anchorId === anchorKey);
    closeRibbonSplitMenu();
    if (wasOpen) return;

    const r = anchorEl.getBoundingClientRect();
    const isDark = state?.theme === 'dark';
    const menu = document.createElement('div');
    menu.className = 'st-play-dropdown-menu';
    menu.setAttribute('role', 'menu');
    menu.dataset.anchorId = anchorKey;
    menu.dataset.menuKey = menuKey;
    menu.style.position = 'fixed';
    menu.style.left = `${Math.max(4, Math.min(window.innerWidth - 180, Math.round(r.left)))}px`;
    menu.style.top = `${Math.round(r.bottom + 2)}px`;
    menu.style.minWidth = '156px';
    menu.style.padding = '3px';
    menu.style.zIndex = '1200';
    menu.style.background = isDark ? '#2d2d2d' : '#f7f7f7';
    menu.style.color = isDark ? '#f0f0f0' : '#1e1e1e';
    menu.style.border = `1px solid ${isDark ? '#4a4a4a' : '#b9b9b9'}`;
    menu.style.boxShadow = '0 4px 12px rgba(0,0,0,0.22)';
    menu.style.display = 'flex';
    menu.style.flexDirection = 'column';
    menu.style.gap = '1px';

    const items = RIBBON_SPLIT_MENUS[menuKey];
    const anchorVerb = Number(anchorEl.dataset.splitVerb || 0);
    for (const def of items) {
      const isSelected = Boolean(def.playMode && selectedPlayMode === def.playMode);
      const item = document.createElement('button');
      item.type = 'button';
      item.setAttribute('role', 'menuitem');
      item.dataset.splitItemAction = def.name;
      if (def.playMode) {
        item.dataset.playModeChoice = def.playMode;
        item.dataset.playAction = def.name;
      }
      item.title = def.tooltip;
      item.style.display = 'flex';
      item.style.alignItems = 'center';
      item.style.gap = '8px';
      item.style.padding = '5px 10px';
      item.style.border = 'none';
      item.style.background = isSelected ? (isDark ? '#3f4f66' : '#dcebfa') : 'transparent';
      item.style.color = 'inherit';
      item.style.fontSize = '12px';
      item.style.textAlign = 'left';
      item.style.cursor = 'pointer';
      item.innerHTML = `${imgIcon(def.icon16, 16)}<span>${escapeHtml(def.label)}</span>`;
      item.addEventListener('pointerenter', () => {
        item.style.background = isDark ? '#445772' : '#cbe4fc';
      });
      item.addEventListener('pointerleave', () => {
        item.style.background = isSelected ? (isDark ? '#3f4f66' : '#dcebfa') : 'transparent';
      });
      item.addEventListener('click', (ev) => {
        ev.stopPropagation();
        closeRibbonSplitMenu();
        if (def.playMode) {
          launchPlayMode(def.playMode);
          return;
        }
        if (playMode && def.livePart) {
          void spawnLivePart({
            name: def.livePart.name,
            nearPlayer: true,
            shape: def.livePart.shape,
            sx: def.livePart.sx,
            sy: def.livePart.sy,
            sz: def.livePart.sz,
          });
          return;
        }
        const matchedVerb = findRibbonVerb(def.name, def.label);
        if (matchedVerb !== undefined) {
          dispatchEvent(9, matchedVerb);
          return;
        }
        if (def.insertClass) {
          dispatchEvent(24, 0, def.insertClass);
          return;
        }
        if (anchorVerb > 0) {
          dispatchEvent(9, anchorVerb);
        }
      });
      menu.appendChild(item);
    }

    document.body.appendChild(menu);
    ribbonSplitMenuEl = menu;
    anchorEl.setAttribute('aria-expanded', 'true');
  }

  function startPlayViewport(mode: StudioPlayMode = selectedPlayMode): void {
    activePlayMode = mode;
    selectedPlayMode = mode;
    closeRibbonSplitMenu();
    syncQabPlayButton();
    if (playMode && playIframe) {
      sendInitModeEnvelope(mode);
      playIframe.focus();
      return;
    }
    ensureLiveChannel();
    clearLiveRoomState();
    clearModalAnchor();
    if (outputClearOnPlay) {
      clearOutputEntries();
    }
    playMode = true;
    viewportWrap.classList.toggle('is-playing', true);
    docStripEl.querySelector('[data-doctab="place"]')?.classList.add('is-playing');
    liveTelemetryStage = 'booting';
    updateTelemetryPill();
    const pid = Number(activePlaceId) > 0 ? activePlaceId : '1818';
    const placeName = state?.placeTitle || 'Baseplate';
    const src = `/play-frame?placeId=${encodeURIComponent(pid)}&placeName=${encodeURIComponent(placeName)}&roomId=studio-${encodeURIComponent(pid)}&embed=studio&studioMode=${encodeURIComponent(mode)}`;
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
        sendInitModeEnvelope(activePlayMode);
        iframe.focus();
      }
    });
    canvas.hidden = true;
    if (toolboxDragBypassActive) {
      iframe.style.pointerEvents = 'none';
    }
    viewportWrap.appendChild(iframe);
    playIframe = iframe;
    iframe.focus();
  }

  function stopPlayViewport(): void {
    playMode = false;
    setPlayIframeDragBypass(false);
    closeRibbonSplitMenu();
    clearModalAnchor();
    viewportWrap.classList.toggle('is-playing', false);
    docStripEl.querySelector('[data-doctab="place"]')?.classList.remove('is-playing');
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

  function ribbonBtnRequiresSelection(b: StudioRibbonBtn): boolean {
    const act = (b.action || b.id || '').trim();
    const lbl = (b.label || '').trim().toLowerCase();
    const selActions = new Set([
      'copyAction',
      'cutAction',
      'duplicateSelectionAction',
      'deleteSelectedAction',
      'groupSelectionAction',
      'ungroupSelectionAction',
      'anchorAction',
      'unionSelectionAction',
      'intersectSelectionAction',
      'negateSelectionAction',
      'separateSelectionAction',
      'editPivotAction',
      'clearPivotAction',
    ]);
    if (selActions.has(act)) return true;
    return (
      lbl === 'copy' ||
      lbl === 'cut' ||
      lbl === 'duplicate' ||
      lbl === 'delete' ||
      lbl === 'group' ||
      lbl === 'ungroup' ||
      lbl === 'anchor' ||
      lbl === 'union' ||
      lbl === 'intersect' ||
      lbl === 'negate' ||
      lbl === 'separate' ||
      lbl === 'edit pivot' ||
      lbl === 'reset pivot'
    );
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
    const hasSelection = (playMode && selectedLivePartId !== null) || st.selectedId >= 100;
    const needsSel = ribbonBtnRequiresSelection(b);
    const isDisabled = isUnimpl || (running ? isStart : isPause || isStop) || (needsSel && !hasSelection);
    const titleAttr = isUnimpl
      ? ' title="Not wired to engine yet"'
      : needsSel && !hasSelection
        ? ' title="Select a part or instance first"'
        : '';
    const themeKey = st.theme === 'dark' ? 'dark' : 'light';
    const arrowImg = `<img class="st-split-caret-img" src="/studio-icons/dropdown_arrow_${themeKey}.png" width="8" height="8" alt="" draggable="false" />`;
    const sz = small ? 16 : 32;
    const splitKey = resolveRibbonSplitMenuKey(b.id, b.action);
    if (splitKey === 'playGameActionGroup' && !small) {
      const meta = playModeMeta(selectedPlayMode);
      const disabledAttr = isDisabled ? ' disabled aria-disabled="true"' : '';
      return `<div class="st-rib-play-split" data-play-group="1">
        <button type="button" class="st-rib-btn st-rib-large-btn" data-rib-verb="${b.verb}" data-rib-label="${escapeHtml(meta.label)}" data-rib-action="${escapeHtml(meta.action)}" data-rib-id="playGameActionGroup"${disabledAttr} title="${escapeHtml(meta.desc)}">${imgIcon(meta.icon32, 32)}<span>${escapeHtml(meta.label)}</span></button>
        <button type="button" class="st-rib-play-caret" data-play-menu-toggle="ribbon" data-split-menu="playGameActionGroup" data-split-verb="${b.verb}" aria-haspopup="menu" aria-expanded="false" title="Choose Play / Play Here / Run"${disabledAttr}>${arrowImg}</button>
      </div>`;
    }
    const iconSrc = ribbonIconUrl(b, sz);
    const cls = small ? 'st-rib-btn-small' : 'st-rib-btn st-rib-large-btn';
    const btnHtml = `<button type="button" class="${cls}${b.active || isGizmoActive || isToolboxActive ? ' is-active' : ''}" data-rib-verb="${b.verb}" data-rib-label="${escapeHtml(b.label)}" data-rib-action="${escapeHtml(b.action || '')}" data-rib-id="${escapeHtml(b.id)}"${isDisabled ? ' disabled aria-disabled="true"' : ''}${titleAttr}>${imgIcon(iconSrc, sz)}<span>${escapeHtml(b.label)}</span></button>`;
    if (splitKey) {
      const disabledAttr = isDisabled ? ' disabled aria-disabled="true"' : '';
      const splitCls = small ? 'st-rib-split is-small' : 'st-rib-split';
      return `<div class="${splitCls}" data-split-group="${splitKey}">${btnHtml}<button type="button" class="st-rib-play-caret" data-split-menu="${splitKey}" data-split-verb="${b.verb}" aria-haspopup="menu" aria-expanded="false" title="${escapeHtml(b.label)} options"${disabledAttr}>${arrowImg}</button></div>`;
    }
    return btnHtml;
  }

  function renderRibbon(st: StudioUiState): void {
    const groups = st.ribbonGroups?.[st.activeTab] || [];
    ribbonBody.innerHTML = groups
      .map((grp) => {
        if (grp.name === 'Snap to Grid') {
          const btns = grp.buttons || [];
          const rotToggleVerb = btns.find((b) => b.action === 'toggleRotateGridAction' || b.id === 'toggleRotateGridAction')?.verb ?? 0;
          const moveToggleVerb = btns.find((b) => b.action === 'toggleDragGridAction' || b.id === 'toggleDragGridAction')?.verb ?? 0;
          const rotStepVerb = btns.find((b) => b.action === 'setRotateIncrementAction' || b.id === 'setRotateIncrementAction')?.verb ?? 0;
          const moveStepVerb = btns.find((b) => b.action === 'setDragGridIncrementAction' || b.id === 'setDragGridIncrementAction')?.verb ?? 0;
          return `<div class="st-ribbon-group">
            <div class="st-ribbon-group-btns">
              <div class="st-snap-grid-rows">
                <label class="st-snap-row" title="Toggle rotate snap increment">
                  <input type="checkbox" class="st-snap-cb" data-snap-toggle="rotate" data-snap-verb="${rotToggleVerb}"${snapRotateEnabled ? ' checked' : ''} />
                  <span class="st-snap-label">Rotate</span>
                  <input type="number" class="st-snap-num" data-snap-step="rotate" data-snap-verb="${rotStepVerb}" min="0" max="360" step="1" value="${snapRotateStep}" aria-label="Rotate snap degrees" />
                  <span class="st-snap-unit">°</span>
                </label>
                <label class="st-snap-row" title="Toggle move snap increment">
                  <input type="checkbox" class="st-snap-cb" data-snap-toggle="move" data-snap-verb="${moveToggleVerb}"${snapMoveEnabled ? ' checked' : ''} />
                  <span class="st-snap-label">Move</span>
                  <input type="number" class="st-snap-num" data-snap-step="move" data-snap-verb="${moveStepVerb}" min="0" max="1000" step="0.25" value="${snapMoveStep}" aria-label="Move snap studs" />
                  <span class="st-snap-unit">Studs</span>
                </label>
              </div>
            </div>
            <div class="st-ribbon-group-label">${escapeHtml(grp.name)}</div>
          </div>`;
        }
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

    ribbonBody.querySelectorAll<HTMLInputElement>('.st-snap-cb').forEach((cb) => {
      cb.addEventListener('change', () => {
        const kind = cb.dataset.snapToggle;
        const verb = Number(cb.dataset.snapVerb || 0);
        if (kind === 'rotate') snapRotateEnabled = cb.checked;
        else if (kind === 'move') snapMoveEnabled = cb.checked;
        dispatchEvent(9, verb, cb.checked ? '1' : '0');
      });
    });

    ribbonBody.querySelectorAll<HTMLInputElement>('.st-snap-num').forEach((inp) => {
      inp.addEventListener('change', () => {
        const kind = inp.dataset.snapStep;
        const verb = Number(inp.dataset.snapVerb || 0);
        const parsed = Number(inp.value);
        if (!Number.isFinite(parsed) || parsed < 0) return;
        if (kind === 'rotate') snapRotateStep = Math.min(360, parsed);
        else if (kind === 'move') snapMoveStep = Math.min(1000, parsed);
        dispatchEvent(9, verb, String(kind === 'rotate' ? snapRotateStep : snapMoveStep));
      });
    });

    ribbonBody.querySelectorAll<HTMLButtonElement>('[data-split-menu]').forEach((caret) => {
      caret.addEventListener('click', (ev) => {
        ev.stopPropagation();
        if (caret.disabled || caret.hasAttribute('disabled')) return;
        const menuKey = caret.dataset.splitMenu as RibbonSplitMenuKey | undefined;
        if (menuKey && RIBBON_SPLIT_MENUS[menuKey]) {
          openRibbonSplitMenu(menuKey, caret);
        }
      });
    });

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
        } else if (action === 'simulationPlayFromCameraAction' || lbl === 'Play Here') {
          launchPlayMode('playHere');
        } else if (action === 'simulationRunAction' || lbl === 'Run') {
          launchPlayMode('run');
        } else if (isSimStartBtn(id, lbl)) {
          launchPlayMode(id === 'playGameActionGroup' ? selectedPlayMode : 'play');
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
        else if (action === 'toggleBasicObjectsDockAction' || lbl === 'Insert Object') {
          setModalAnchor('insert_object', htmlEl);
          dispatchEvent(14, 0, 'insert_object');
        }
        else if (action === 'managePluginsAction' || lbl === 'Manage Plugins') {
          clearModalAnchor();
          dispatchEvent(14, 0, 'manage_plugins');
        }
        else if (action === 'luaGameSettingsAction' || lbl === 'Game Settings') {
          clearModalAnchor();
          dispatchEvent(14, 0, 'game_settings');
        }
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
        } else if (action === 'actionColorSelector' || lbl === 'Color') {
          setModalAnchor('color_picker', htmlEl);
          dispatchEvent(14, state && state.selectedId >= 100 ? state.selectedId : 0, 'color_picker');
        } else if (
          action === 'materialManagerAction' ||
          action === 'materialManagerOpenAction' ||
          action === 'toggleMaterialManagerAction' ||
          lbl === 'Material Manager' ||
          lbl === 'Material'
        ) {
          setModalAnchor('material_picker', htmlEl);
          dispatchEvent(14, state && state.selectedId >= 100 ? state.selectedId : 0, 'material_picker');
        }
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

    const themeKey = st.theme === 'dark' ? 'dark' : 'light';
    if (accountCaretImg) {
      accountCaretImg.src = `/studio-icons/dropdown_arrow_${themeKey}.png`;
    }
    const qabCaretImg = qabEl.querySelector('.st-qab-play-caret img.st-split-caret-img') as HTMLImageElement | null;
    if (qabCaretImg) {
      qabCaretImg.src = `/studio-icons/dropdown_arrow_${themeKey}.png`;
    }
    const q = explorerFilter.trim().toLowerCase();
    const byId = new Map<number, StudioExplorerNode>();
    for (const n of st.explorer || []) byId.set(n.id, n);
    let shouldScrollToSel = false;
    if (st.selectedId > 0 && st.selectedId !== lastAutoExpandedSelId) {
      lastAutoExpandedSelId = st.selectedId;
      shouldScrollToSel = true;
      const visited = new Set<number>();
      let cur = byId.get(st.selectedId);
      while (cur && cur.parentId > 0 && !visited.has(cur.parentId)) {
        visited.add(cur.parentId);
        expandedNodes.add(cur.parentId);
        cur = byId.get(cur.parentId);
      }
    }
    const keepIds = new Set<number>();
    if (q) {
      for (const n of st.explorer || []) {
        if (n.name.toLowerCase().includes(q) || n.className.toLowerCase().includes(q)) {
          let cur: StudioExplorerNode | undefined = n;
          while (cur) {
            keepIds.add(cur.id);
            cur = cur.parentId ? byId.get(cur.parentId) : undefined;
          }
        }
      }
    }

    const walk = (parentId: number, depth: number) => {
      const children = byParent.get(parentId) || [];
      for (const n of children) {
        if (q && !keepIds.has(n.id)) continue;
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
        const open = q ? true : expandedNodes.has(n.id);
        const isSel = selectedLivePartId === null && st.selectedId === n.id;
        const twistyHtml = hasKids
          ? `<img class="st-exp-twisty-img" src="/studio-icons/explorer_${open ? 'expanded' : 'collapsed'}_${themeKey}.png" alt="" />`
          : '';
        rows.push(
          `<div class="st-exp-row${isSel ? ' is-selected' : ''}" data-exp-id="${n.id}" data-explorer-id="${n.id}" style="padding-left:${depth * 14 + 4}px">
            <span class="st-exp-twisty" data-twisty-id="${n.id}">${twistyHtml}</span>
            ${classSpriteHtml(n.className, n.icon, 'st-exp-icon')}
            <span class="st-exp-name">${escapeHtml(n.name)}</span>
            <button type="button" class="st-exp-add-btn" data-exp-add="${n.id}" title="Insert Object..." aria-label="Insert Object"><img src="/studio-icons/explorer_plus_${themeKey}.png" alt="" /></button>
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
    if (shouldScrollToSel) {
      explorerTree.querySelector('.st-exp-row.is-selected')?.scrollIntoView({ block: 'nearest' });
    }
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
          <div class="st-prop-row"><div class="st-prop-key">Color</div><div class="st-prop-val"><label class="st-prop-btn"><input type="color" id="st-live-prop-color" value="${hex}" style="width:16px;height:16px;padding:0;border:none;background:none;cursor:pointer" /><span>${live.r}, ${live.g}, ${live.b}</span></label></div></div>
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
      propsBody.innerHTML = '<div class="st-tb-empty">Select an instance in Explorer or the 3D viewport.</div>';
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
    document.getElementById('st-prop-color-btn')?.addEventListener('click', (ev) => {
      setModalAnchor('color_picker', ev.currentTarget as HTMLElement);
      dispatchEvent(14, pid, 'color_picker');
    });
    document.getElementById('st-prop-mat-btn')?.addEventListener('click', (ev) => {
      setModalAnchor('material_picker', ev.currentTarget as HTMLElement);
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
    const qabPlayMenuBtn = qabEl.querySelector('[data-qab="play-menu"]') as HTMLButtonElement | null;
    if (qabPlayBtn) {
      qabPlayBtn.disabled = running;
      qabPlayBtn.setAttribute('aria-disabled', running ? 'true' : 'false');
    }
    if (qabPlayMenuBtn) {
      qabPlayMenuBtn.disabled = running;
      qabPlayMenuBtn.setAttribute('aria-disabled', running ? 'true' : 'false');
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
        if (state?.fileMenuOpen) {
          state.fileMenuOpen = false;
          fileMenuLayer.hidden = true;
          fileMenuLayer.innerHTML = '';
          fileBtn.setAttribute('aria-expanded', 'false');
          dispatchEvent(1, 0, '0');
        }
        if (state?.accountMenuOpen) {
          state.accountMenuOpen = false;
          accountMenuLayer.hidden = true;
          accountMenuLayer.innerHTML = '';
          accountBtn.setAttribute('aria-expanded', 'false');
          dispatchEvent(2, 0, '0');
        }
        dispatchEvent(8, Number((el as HTMLElement).dataset.tabIdx || 0));
      });
    });

    // Screen toggle (hide QAB, tabs, and Collaborate on Start Page)
    const onStart = st.screen === 0;
    startSection.hidden = !onStart;
    editorSection.hidden = onStart;
    qabEl.hidden = onStart;
    if (!onStart && qabEl.dataset.qabShown !== '1') {
      qabEl.dataset.qabShown = '1';
      // Ensure QAB icons are freshly mounted after leaving display:none so WebKitGTK paints them immediately.
      const qabIconUrls: Record<string, string | undefined> = {
        new: ICON_MAP.qab.fileNewAction?.icon16,
        undo: ICON_MAP.qab.undoAction?.icon16,
        redo: ICON_MAP.qab.redoAction?.icon16,
        play: playModeMeta(selectedPlayMode).icon16,
        stop: ICON_MAP.qab.simulationStopAction?.icon16,
      };
      for (const [key, iconUrl] of Object.entries(qabIconUrls)) {
        const btn = qabEl.querySelector(`[data-qab="${key}"]`) as HTMLButtonElement | null;
        if (btn && iconUrl) {
          btn.innerHTML = imgIcon(iconUrl, 16);
          const im = btn.querySelector('img');
          if (im) {
            im.decoding = 'sync';
            im.loading = 'eager';
          }
        }
      }
    }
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
      renderDocTabs();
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

    const activeModalName = st.activeModal || '';
    if (!activeModalName || (modalAnchorRect && modalAnchorRect.modalName !== activeModalName)) {
      modalAnchorRect = null;
    }
    renderStudioModal(modalLayer, st, dispatchEvent, {
      wasmBytes: wasmByteLength,
      onOpenFile: () => void nativeInput?.openFile(),
      onSaveFile: () => void nativeInput?.saveFile(false),
      anchorRect: modalAnchorRect?.modalName === activeModalName ? modalAnchorRect.rect : null,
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
      onOpenScript: (node) => openScriptTab(node),
    });
  }

  function focusSelectedPart(): void {
    if (!state) return;
    const sel = (state.parts || []).find((p) => p.id === state!.selectedId) || null;
    glViewport.focusPart(sel);
  }

  /* ---- 60 FPS Hardware WebGL2 3D Viewport ---- */
  function drawViewport(now: number): void {
    const dt = Math.min(0.1, Math.max(0.001, (now - lastTs) / 1000));
    lastTs = now;
    if (exp) {
      exp.rbx_studio_wasm_step(dt);
    }
    if (state && state.screen === 1 && !playMode && activeDocTab === 'place') {
      const st = syncState() || state;
      glViewport.render(st);
    }
    window.requestAnimationFrame(drawViewport);
  }

  /* ---- Persistent 1:1 Explorer event delegation & keyboard navigation ---- */
  const activateExplorerNode = (id: number) => {
    if (!state) return;
    const node = (state.explorer || []).find((n) => n.id === id);
    if (!node) return;
    if (SCRIPT_CLASSES.has(node.className)) {
      openScriptTab(node);
      return;
    }
    const hasKids = (state.explorer || []).some((c) => c.parentId === id);
    if (hasKids) {
      if (expandedNodes.has(id)) expandedNodes.delete(id);
      else expandedNodes.add(id);
      renderExplorer(state);
      return;
    }
    activeDocTab = 'place';
    renderDocTabs();
    const part = (state.parts || []).find((p) => p.id === id) || null;
    if (part) glViewport.focusPart(part);
  };

  explorerFilterInput?.addEventListener('input', () => {
    explorerFilter = explorerFilterInput.value;
    if (state) renderExplorer(state);
  });

  explorerTree.addEventListener('click', (ev) => {
    const target = ev.target as HTMLElement;
    const addBtn = target.closest('[data-exp-add]') as HTMLElement | null;
    if (addBtn) {
      ev.stopPropagation();
      const id = Number(addBtn.dataset.expAdd || 0);
      selectedLivePartId = null;
      setModalAnchor('insert_object', addBtn);
      dispatchEvent(10, id);
      dispatchEvent(14, 0, 'insert_object');
      return;
    }
    const twisty = target.closest('[data-twisty-id]') as HTMLElement | null;
    if (twisty) {
      ev.stopPropagation();
      const id = Number(twisty.dataset.twistyId || 0);
      if (expandedNodes.has(id)) expandedNodes.delete(id);
      else expandedNodes.add(id);
      if (state) renderExplorer(state);
      return;
    }
    const liveRow = target.closest('[data-live-part-id]') as HTMLElement | null;
    if (liveRow) {
      const lid = Number(liveRow.dataset.livePartId || 0);
      if (lid > 0) {
        selectedLivePartId = lid;
        if (state) {
          renderExplorer(state);
          renderProperties(state);
        }
      }
      return;
    }
    const row = target.closest('[data-exp-id]') as HTMLElement | null;
    if (!row) {
      selectedLivePartId = null;
      dispatchEvent(10, 0);
      return;
    }
    const id = Number(row.dataset.expId || 0);
    const now = performance.now();
    const isDbl = id === lastExpClickId && now - lastExpClickTs < 400;
    lastExpClickId = isDbl ? 0 : id;
    lastExpClickTs = now;
    selectedLivePartId = null;
    dispatchEvent(10, id);
    if (isDbl) {
      activateExplorerNode(id);
    }
  });

  explorerTree.addEventListener('keydown', (ev) => {
    if (!state || state.screen !== 1) return;
    const rows = Array.from(explorerTree.querySelectorAll('[data-exp-id]')) as HTMLElement[];
    if (!rows.length) return;
    const curIdx = rows.findIndex((r) => Number(r.dataset.expId) === state!.selectedId);
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      const next = rows[Math.min(rows.length - 1, curIdx + 1)];
      if (next) dispatchEvent(10, Number(next.dataset.expId));
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      const prev = rows[Math.max(0, curIdx - 1)];
      if (prev) dispatchEvent(10, Number(prev.dataset.expId));
    } else if (ev.key === 'ArrowRight' && state.selectedId > 0) {
      ev.preventDefault();
      expandedNodes.add(state.selectedId);
      renderExplorer(state);
    } else if (ev.key === 'ArrowLeft' && state.selectedId > 0) {
      ev.preventDefault();
      expandedNodes.delete(state.selectedId);
      renderExplorer(state);
    } else if (ev.key === 'F2' && state.selectedId > 0) {
      ev.preventDefault();
      const inp = propsBody.querySelector('[data-prop-name]') as HTMLInputElement | null;
      if (inp) { inp.focus(); inp.select(); }
    } else if (ev.key === 'Delete' && state.selectedId > 0) {
      ev.preventDefault();
      dispatchEvent(9, 26, '');
    } else if (ev.key === 'Enter' && state.selectedId > 0) {
      ev.preventDefault();
      activateExplorerNode(state.selectedId);
    }
  });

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

  window.addEventListener('dragend', () => {
    setPlayIframeDragBypass(false);
  });
  window.addEventListener('drop', () => {
    setPlayIframeDragBypass(false);
  });

  viewportWrap.addEventListener('dragover', (ev) => {
    if (!ev.dataTransfer?.types?.includes('application/x-roblox-toolbox')) return;
    ev.preventDefault();
    ev.dataTransfer.dropEffect = 'copy';
  });
  viewportWrap.addEventListener('drop', (ev) => {
    setPlayIframeDragBypass(false);
    const raw = ev.dataTransfer?.getData('application/x-roblox-toolbox');
    if (!raw) return;
    ev.preventDefault();
    try {
      const item = JSON.parse(raw) as ToolboxItem;
      if (playMode) {
        const rect = viewportWrap.getBoundingClientRect();
        const u = rect.width > 0 ? Math.max(0, Math.min(1, (ev.clientX - rect.left) / rect.width)) : 0.5;
        const v = rect.height > 0 ? Math.max(0, Math.min(1, (ev.clientY - rect.top) / rect.height)) : 0.5;
        const cat = item.category || toolboxCtrl?.getState().category || 'models';
        const assetId = Number(item.assetId || 0);
        const cleanName = String(item.name || '').trim().slice(0, 63);
        sendBridgeMessage('insert_rbxm', {
          u,
          v,
          ...(assetId > 0 ? { assetId } : {}),
          name: cleanName || (assetId > 0 ? `Asset_${assetId}` : 'InsertedModel'),
          item: {
            ...item,
            category: cat,
            assetId,
            name: cleanName || item.name,
          },
        });
        toolboxCtrl?.recordRecent({ ...item, category: cat });
        return;
      }
      const pt = raycastGroundPlane(ev.clientX, ev.clientY);
      void insertToolboxItem(item, pt.x, pt.y, pt.z);
    } catch {
      logOutput('Failed to parse dropped Toolbox item payload');
    }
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
      launchPlayMode(selectedPlayMode);
    } else if (cmd === 'play-menu') {
      ev.stopPropagation();
      openRibbonSplitMenu('playGameActionGroup', btn);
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

  // Picking and deselection are handled natively by WebGL2 raycasting in studio-webgl-viewport.ts

  // Draggable vertical splitter (Left Toolbox dock / Viewport)
  splitLeft.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const startX = ev.clientX;
    const startW = leftDockWidth;
    const onMove = (me: PointerEvent) => {
      leftDockWidth = Math.max(240, Math.min(440, startW + (me.clientX - startX)));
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
    closeRibbonSplitMenu();
  });
  document.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape') {
      closeOutputOptsMenu();
      closeOutputCtxMenu();
      closeRibbonSplitMenu();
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
      cameraOrbit: (dyaw, dpitch) => glViewport.orbit(dyaw, dpitch),
      cameraMove: (fwd, right, up) => glViewport.move(fwd, right, up),
      cameraZoom: (delta) => glViewport.zoom(delta),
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

    // Hide loader instantly with zero fade transition (matches native Roblox Studio)
    if (loaderEl) {
      loaderEl.classList.add('is-hidden');
      loaderEl.setAttribute('hidden', '');
    }

    // Expose handle for debugging / E2E checks
    (window as any).__STUDIO_WASM__ = {
      exports: exp,
      memory: mem,
      bootMs,
      dispatchEvent,
      loadPlaceBytes,
      glViewport,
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
