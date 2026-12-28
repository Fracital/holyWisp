/* Roblox Studio 0.578 View Registry & Self-Contained View Plumbing
 * Provides open / close / refresh lifecycle for all top-level Studio 0.578 views
 * and implements the missing/dead self-contained views against real DOM containers
 * using the existing rbx_studio_wasm_ui_event dispatchEvent(kind, id, arg) pipeline.
 */

import {
  MM_TREE_CATEGORIES,
  ROBLOX_MATERIALS,
  generateProceduralMaterialTexture,
  openMaterialContextMenu,
  renderMaterialPreviewDataUrl,
  renderMaterialPreviewToCanvas,
  type MaterialPreviewShape,
  type MaterialVariantRecord,
  type RobloxMaterialEntry,
} from './studio-material-manager';
import { StudioVideoRecorder } from './studio-video-recorder';
import {
  renderAssetManagerView,
  renderDraftsWidgetView,
  type StudioPluginContext,
} from './studio-plugin-asset-manager';
import {
  renderAlignmentToolView,
  renderPlayerEmulatorView,
} from './studio-plugin-tools';
import {
  renderAnimationEditorView as renderAnimationEditorPluginView,
  renderAudioDiscoveryView,
  renderStyleEditorPluginView,
  renderTagEditorPluginView,
  type PluginEditorContext,
} from './studio-plugin-editors';
import {
  renderAssetImporterDialog,
  type AssetImporterHandle,
} from './studio-plugin-asset-importer';
import {
  analyzeScene,
  AnnotationsStore,
  TagEditorStore,
  VisualizationModeManager,
} from './studio-viz-modes';
import {
  AudioApiGraph,
  sampleCompressorCurve,
  sampleDistanceAttenuationCurve,
  sampleEqResponse,
  type AudioApiNodeClass,
  type DistanceAttenuationMode,
} from './studio-audio-api';
import {
  createStyleRule,
  createStyleSheet,
  parseSelector,
  resolveGuiComputedStyle,
  toCssDeclarations,
  type StylePropertyValue,
} from './studio-styling';
import { findAndReplaceAll } from './studio-lsp';

const fallbackVizModes = new VisualizationModeManager();
const fallbackTagEditor = new TagEditorStore();
const fallbackAnnotations = new AnnotationsStore();
const fallbackAudioGraph = new AudioApiGraph();

function getRuntimeStores(): {
  vizModes: VisualizationModeManager;
  tagEditor: TagEditorStore;
  annotations: AnnotationsStore;
  audioGraph: AudioApiGraph;
} {
  const rt = (window as unknown as {
    __STUDIO_RUNTIME__?: {
      vizModes?: VisualizationModeManager;
      tagEditor?: TagEditorStore;
      annotations?: AnnotationsStore;
      audioGraph?: AudioApiGraph;
    };
  }).__STUDIO_RUNTIME__;
  return {
    vizModes: rt?.vizModes ?? fallbackVizModes,
    tagEditor: rt?.tagEditor ?? fallbackTagEditor,
    annotations: rt?.annotations ?? fallbackAnnotations,
    audioGraph: rt?.audioGraph ?? fallbackAudioGraph,
  };
}

const EV = {
  OPEN_TEMPLATE: 5,
  CLOSE_PLACE: 7,
  INVOKE_VERB: 9,
  SELECT_INSTANCE: 10,
  SET_MODAL: 14,
  SET_PART_COLOR: 17,
  SET_PART_MATERIAL: 18,
  TOGGLE_SETTING_OR_PLUGIN: 22,
  SET_GAME_SETTING: 23,
  INSERT_OBJECT: 24,
  LOG_OUTPUT: 27,
} as const;

const VERB = {
  TOGGLE_EXPLORER: 20,
  TOGGLE_PROPERTIES: 21,
  TOGGLE_OUTPUT: 22,
  TOGGLE_COMMAND_BAR: 23,
  PLAY_TOGGLE: 24,
  STOP_SIMULATION: 25,
} as const;

export type StudioViewStatus = 'PRESENT' | 'WORKING' | 'BROKEN' | 'MISSING' | 'CAPABILITY-GATED';

export interface StudioViewPanelAction {
  id: string;
  label: string;
  description: string;
  requiresCapability?: string;
}

export interface StudioViewPanelMeta {
  emptyState: string;
  populatedState: string;
  actions: StudioViewPanelAction[];
}

export type StudioViewHost =
  | 'start-screen'
  | 'dock'
  | 'utility-dock'
  | 'debugger-dock'
  | 'modal'
  | 'document-tab';

export interface StudioViewStateSnapshot {
  screen?: number;
  placeTitle?: string;
  user?: string;
  selectedId?: number;
  running?: boolean;
  dirty?: boolean;
  docks?: {
    explorer?: boolean;
    properties?: boolean;
    output?: boolean;
    commandBar?: boolean;
  };
  explorer?: Array<{ id: number; parentId: number; name: string; className: string }>;
  parts?: Array<{ id: number; name: string; className: string; anchored?: boolean }>;
  gameSettings?: Record<string, unknown>;
  plugins?: Array<{ id?: string | number; name: string; enabled?: boolean }>;
}

export interface StudioViewContext {
  dispatchEvent: (kind: number, id?: number, arg?: string) => void;
  getState: () => StudioViewStateSnapshot | null;
  getOpenScriptTabs?: () => Array<{
    id: number;
    name: string;
    className: string;
    source: string;
    savedSource?: string;
    dirty?: boolean;
  }>;
  openScriptTab?: (node: { id: number; name: string; className: string }) => void;
  saveScriptTab?: (id: number) => boolean;
  toggleToolbox?: (force?: boolean) => void;
  toggleDebuggerDock?: (tab?: 'callstack' | 'watch' | 'breakpoints' | 'remote') => void;
  toggleUtilityDock?: (kind: string | null) => void;
  logOutput?: (msg: string) => void;
  terrainEngine?: any;
  setTerrainBrush?: (brush: any | null) => void;
  onTerrainChanged?: (immediate?: boolean) => void;
  isPlayMode?: () => boolean;
  applyMaterial?: (materialName: string, color?: [number, number, number]) => void;
  applyCustomMaterialTexture?: (
    name: string,
    dataUrl: string,
    avgColor: [number, number, number],
    baseMaterial: string,
  ) => void;
  importCustomMesh?: (mesh: {
    name: string;
    vertices: Float32Array;
    normals: Float32Array;
    vertexCount: number;
    triangleCount: number;
    bounds: { sx: number; sy: number; sz: number };
  }) => void;
  getCanvas?: () => HTMLCanvasElement | null;
  startTeamTest?: () => void | Promise<void>;
  cleanupTeamTest?: () => void;
  getLiveRoomInfo?: () => {
    roomId: string;
    placeId: string;
    owned: boolean;
    teamTestRoomId: string;
    players: Array<{ label: string; accountId?: number; sessionId?: number }>;
  };
  convertR6ToR15?: () => number;
  applyClothingFit?: (patch: {
    ox: number;
    oy: number;
    oz: number;
    scale: number;
    rot: number;
  }) => void;
}

export interface StudioViewDescriptor {
  id: string;
  label: string;
  realStudioLabel: string;
  host: StudioViewHost;
  /** DOM container id that this view mounts into (or toggles). */
  containerId: string;
  ribbonAction?: string;
  status: StudioViewStatus;
  /** Required engine or server capability when full functionality is gated. */
  requiredCapability?: string;
  /** Honest explanation of what backend/engine capability is required. */
  gatedReason?: string;
  /** Concrete client-side panel state and action metadata. */
  panel?: StudioViewPanelMeta;
  notes?: string;
  open: (container: HTMLElement | null, ctx: StudioViewContext) => void;
  close: (container: HTMLElement | null, ctx: StudioViewContext) => void;
  refresh: (container: HTMLElement | null, ctx: StudioViewContext) => void;
}

function escapeHtml(s: string): string {
  return s
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function log(ctx: StudioViewContext, msg: string): void {
  if (ctx.logOutput) ctx.logOutput(msg);
  else ctx.dispatchEvent(EV.LOG_OUTPUT, 0, msg);
}

interface ViewContextMenuItem {
  id: string;
  label: string;
  icon: string | null;
  shortcut?: string;
  separator?: boolean;
  disabled?: boolean;
  action?: () => void;
}

function copyTextToClipboard(text: string): void {
  if (typeof navigator !== 'undefined' && navigator.clipboard?.writeText) {
    void navigator.clipboard.writeText(text).catch(() => {});
  }
}

function openViewContextMenu(
  ev: MouseEvent,
  ariaLabel: string,
  items: ViewContextMenuItem[],
): () => void {
  ev.preventDefault();
  ev.stopPropagation();
  if (typeof document === 'undefined') return () => {};

  const existing = document.querySelectorAll<HTMLElement>('.st-ctx-menu[data-view-ctx="1"]');
  existing.forEach((el) => el.remove());

  const menu = document.createElement('div');
  menu.className = 'st-ctx-menu';
  menu.setAttribute('role', 'menu');
  menu.setAttribute('aria-label', ariaLabel);
  menu.dataset.viewCtx = '1';
  menu.addEventListener('contextmenu', (e) => e.preventDefault());

  const close = () => {
    window.removeEventListener('pointerdown', onOutside, true);
    window.removeEventListener('keydown', onKeyDown, true);
    window.removeEventListener('resize', close);
    menu.remove();
  };
  const onOutside = (pe: PointerEvent) => {
    if (!menu.contains(pe.target as Node)) close();
  };
  const onKeyDown = (ke: KeyboardEvent) => {
    if (ke.key === 'Escape') {
      ke.preventDefault();
      close();
    }
  };

  for (const item of items) {
    if (item.separator) {
      const sep = document.createElement('div');
      sep.className = 'st-ctx-sep';
      sep.setAttribute('role', 'separator');
      menu.appendChild(sep);
      continue;
    }
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'st-ctx-item';
    btn.setAttribute('role', 'menuitem');
    btn.disabled = Boolean(item.disabled);

    const iconSpan = document.createElement('span');
    iconSpan.className = 'st-ctx-icon';
    if (item.icon) {
      const img = document.createElement('img');
      img.src = item.icon;
      img.alt = '';
      img.width = 16;
      img.height = 16;
      img.draggable = false;
      iconSpan.appendChild(img);
    }
    btn.appendChild(iconSpan);

    const labelSpan = document.createElement('span');
    labelSpan.className = 'st-ctx-label';
    labelSpan.textContent = item.label;
    btn.appendChild(labelSpan);

    if (item.shortcut) {
      const scSpan = document.createElement('span');
      scSpan.className = 'st-ctx-shortcut';
      scSpan.textContent = item.shortcut;
      btn.appendChild(scSpan);
    }

    btn.addEventListener('click', () => {
      if (btn.disabled) return;
      close();
      item.action?.();
    });
    menu.appendChild(btn);
  }

  document.body.appendChild(menu);
  const rect = menu.getBoundingClientRect();
  const maxX = Math.max(8, window.innerWidth - rect.width - 8);
  const maxY = Math.max(8, window.innerHeight - rect.height - 8);
  menu.style.left = `${Math.max(8, Math.min(ev.clientX, maxX))}px`;
  menu.style.top = `${Math.max(8, Math.min(ev.clientY, maxY))}px`;

  window.addEventListener('pointerdown', onOutside, true);
  window.addEventListener('keydown', onKeyDown, true);
  window.addEventListener('resize', close);
  return close;
}

const boundCtxCleanups = new WeakMap<HTMLElement, () => void>();

function bindViewContextMenu(
  el: HTMLElement | null,
  handler: (ev: MouseEvent) => void,
): void {
  if (!el) return;
  const prev = boundCtxCleanups.get(el);
  if (prev) prev();
  el.addEventListener('contextmenu', handler);
  boundCtxCleanups.set(el, () => {
    el.removeEventListener('contextmenu', handler);
  });
}

/* ---- Self-contained renderers for missing Studio 0.578 views ---- */

const RECOVERY_STORAGE_KEY = 'rbx-studio-script-recovery-v1';

interface RecoveryEntry {
  id: number;
  name: string;
  className: string;
  savedAt: string;
  lines: number;
  source: string;
}

function readRecoveryEntries(): RecoveryEntry[] {
  try {
    const raw = window.localStorage.getItem(RECOVERY_STORAGE_KEY);
    if (!raw) return [];
    const parsed = JSON.parse(raw);
    return Array.isArray(parsed) ? (parsed as RecoveryEntry[]) : [];
  } catch {
    return [];
  }
}

function writeRecoveryEntries(entries: RecoveryEntry[]): void {
  try {
    window.localStorage.setItem(RECOVERY_STORAGE_KEY, JSON.stringify(entries));
  } catch {
    // ignore storage quota errors
  }
}

function renderScriptRecovery(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const entries = readRecoveryEntries();
  const openTabs = ctx.getOpenScriptTabs?.() || [];
  container.innerHTML = `
    <div style="display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:6px">
      <span>Recovered auto-save snapshots (${entries.length})</span>
      <button type="button" class="st-modal-btn" data-sr-snapshot="1">Snapshot Open Scripts (${openTabs.length})</button>
    </div>
    ${
      entries.length
        ? entries
            .map(
              (e, idx) =>
                `<div class="st-util-row">
                  <span><strong>${escapeHtml(e.name)}</strong> (${escapeHtml(e.className)}, ${e.lines} lines, ${escapeHtml(e.savedAt)})</span>
                  <span style="display:flex;gap:4px">
                    <button type="button" class="st-modal-btn" data-sr-open="${idx}">Open</button>
                    <button type="button" class="st-modal-btn" data-sr-del="${idx}">Discard</button>
                  </span>
                </div>`,
            )
            .join('')
        : '<div style="color:var(--st-muted)">No uncommitted script recovery files found.</div>'
    }
  `;
  container.querySelector('[data-sr-snapshot]')?.addEventListener('click', () => {
    const now = new Date().toLocaleTimeString();
    const next: RecoveryEntry[] = openTabs.map((t) => ({
      id: t.id,
      name: t.name,
      className: t.className,
      savedAt: now,
      lines: Math.max(1, t.source.split('\n').length),
      source: t.source,
    }));
    writeRecoveryEntries(next);
    renderScriptRecovery(container, ctx);
  });
  container.querySelectorAll<HTMLButtonElement>('[data-sr-open]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const e = entries[Number(btn.dataset.srOpen || -1)];
      if (e && ctx.openScriptTab) {
        ctx.openScriptTab({ id: e.id, name: e.name, className: e.className });
      }
    });
  });
  container.querySelectorAll<HTMLButtonElement>('[data-sr-del]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const idx = Number(btn.dataset.srDel || -1);
      if (idx >= 0) {
        entries.splice(idx, 1);
        writeRecoveryEntries(entries);
        renderScriptRecovery(container, ctx);
      }
    });
  });
}

const pluginCleanupMap = new WeakMap<HTMLElement, () => void>();
const importerHandleMap = new WeakMap<HTMLElement, AssetImporterHandle>();

function runPluginCleanup(container: HTMLElement | null): void {
  if (!container) return;
  const cleanup = pluginCleanupMap.get(container);
  if (cleanup) {
    pluginCleanupMap.delete(container);
    cleanup();
  }
  const importer = importerHandleMap.get(container);
  if (importer) {
    importerHandleMap.delete(container);
    importer.destroy();
  }
}

function toStudioPluginContext(ctx: StudioViewContext): StudioPluginContext {
  return {
    dispatchEvent: (kind, id, arg) => ctx.dispatchEvent(kind, id, arg),
    getState: () => {
      const s = ctx.getState();
      if (!s) return null;
      return {
        placeTitle: s.placeTitle,
        user: s.user,
        explorer: s.explorer,
        parts: s.parts,
        gameSettings: s.gameSettings,
      };
    },
    getOpenScriptTabs: ctx.getOpenScriptTabs,
    openScriptTab: ctx.openScriptTab,
    saveScriptTab: ctx.saveScriptTab,
    logOutput: ctx.logOutput,
    importCustomMesh: ctx.importCustomMesh,
  };
}

function toPluginEditorContext(ctx: StudioViewContext): PluginEditorContext {
  const { tagEditor, audioGraph } = getRuntimeStores();
  return {
    getSelectedIds: () => {
      const id = ctx.getState()?.selectedId;
      return id ? [String(id)] : [];
    },
    getInstances: () => {
      const explorer = ctx.getState()?.explorer ?? [];
      return explorer.map((n) => ({
        id: String(n.id),
        name: n.name,
        className: n.className,
      }));
    },
    tagStore: tagEditor,
    styleSheets: [styleEditorSheet],
    audioGraph,
    onSelectInstances: (ids) => {
      const first = Number(ids[0] || 0);
      if (first > 0) ctx.dispatchEvent(EV.SELECT_INSTANCE, first);
    },
    onStatus: (msg) => log(ctx, msg),
  };
}

function renderDrafts(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  runPluginCleanup(container);
  renderDraftsWidgetView(container, toStudioPluginContext(ctx));
}

const teamChatMessages: Array<{ author: string; text: string; time: string }> = [
  { author: 'System', text: 'Local Studio session chat ready.', time: '00:00' },
];

function renderTeamChat(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const user = ctx.getState()?.user || 'Creator';
  container.innerHTML = `
    <div style="margin-bottom:6px;color:var(--st-muted);font-size:11px">Local session log (multi-user sync requires capability <code>team_create</code>)</div>
    <div style="display:flex;flex-direction:column;gap:4px;max-height:110px;overflow:auto;margin-bottom:6px">
      ${teamChatMessages
        .map(
          (m) =>
            `<div class="st-util-row"><span><strong>${escapeHtml(m.author)}</strong>: ${escapeHtml(m.text)}</span><span style="color:var(--st-muted)">${escapeHtml(m.time)}</span></div>`,
        )
        .join('')}
    </div>
    <div style="display:flex;gap:6px">
      <input type="text" class="st-exp-filter" id="st-team-chat-input" placeholder="Send a local session note..." style="flex:1" />
      <button type="button" class="st-modal-btn" id="st-team-chat-send">Send</button>
    </div>
  `;
  const inp = container.querySelector<HTMLInputElement>('#st-team-chat-input');
  const send = () => {
    const text = (inp?.value || '').trim();
    if (!text) return;
    teamChatMessages.push({
      author: user,
      text,
      time: new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }),
    });
    renderTeamChat(container, ctx);
  };
  container.querySelector('#st-team-chat-send')?.addEventListener('click', send);
  inp?.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter') send();
  });
}

function renderInternalDebugger(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const st = ctx.getState();
  const rows: Array<[string, string]> = [
    ['Place', String(st?.placeTitle || 'Baseplate')],
    ['Screen', st?.screen === 1 ? 'Editor (1)' : 'Start Page (0)'],
    ['Selected Instance ID', String(st?.selectedId ?? 0)],
    ['Explorer Nodes', String(st?.explorer?.length ?? 0)],
    ['3D Parts', String(st?.parts?.length ?? 0)],
    ['Simulation Running', st?.running ? 'true' : 'false'],
    ['Dirty', st?.dirty ? 'true' : 'false'],
    ['Open Script Tabs', String(ctx.getOpenScriptTabs?.().length ?? 0)],
  ];
  container.innerHTML = rows
    .map(([k, v]) => `<div class="st-util-row"><strong>${escapeHtml(k)}</strong><span>${escapeHtml(v)}</span></div>`)
    .join('');
}

function renderPackageManager(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const st = ctx.getState();
  const models = (st?.explorer || []).filter((n) => n.className === 'Model' || n.className === 'Folder');
  container.innerHTML = `
    <div style="margin-bottom:6px;color:var(--st-muted)">Packages &amp; linked Models in DataModel (${models.length})</div>
    ${
      models.length
        ? models
            .map(
              (m) =>
                `<div class="st-util-row">
                  <span><strong>${escapeHtml(m.name)}</strong> (${escapeHtml(m.className)} #${m.id})</span>
                  <button type="button" class="st-modal-btn" data-pkg-sel="${m.id}">Select</button>
                </div>`,
            )
            .join('')
        : '<div style="color:var(--st-muted)">No Models or PackageLinks in Workspace.</div>'
    }
  `;
  container.querySelectorAll<HTMLButtonElement>('[data-pkg-sel]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = Number(btn.dataset.pkgSel || 0);
      if (id > 0) ctx.dispatchEvent(EV.SELECT_INSTANCE, id);
    });
  });
}

const securityFlags: Record<string, boolean> = {
  httpEnabled: false,
  studioApiAccess: true,
  thirdPartySales: false,
  thirdPartyTeleports: false,
};

function renderSecurityView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const items: Array<{ key: string; label: string }> = [
    { key: 'httpEnabled', label: 'Allow HTTP Requests' },
    { key: 'studioApiAccess', label: 'Enable Studio Access to API Services' },
    { key: 'thirdPartySales', label: 'Allow Third Party Sales' },
    { key: 'thirdPartyTeleports', label: 'Allow Third Party Teleports' },
  ];
  container.innerHTML = `
    <div style="margin-bottom:6px;font-weight:600">Game Settings - Security</div>
    ${items
      .map(
        (it) =>
          `<label class="st-util-row" style="cursor:pointer">
            <span>${escapeHtml(it.label)}</span>
            <input type="checkbox" data-sec-key="${it.key}"${securityFlags[it.key] ? ' checked' : ''} />
          </label>`,
      )
      .join('')}
  `;
  container.querySelectorAll<HTMLInputElement>('[data-sec-key]').forEach((cb) => {
    cb.addEventListener('change', () => {
      const key = cb.dataset.secKey || '';
      securityFlags[key] = cb.checked;
      ctx.dispatchEvent(EV.TOGGLE_SETTING_OR_PLUGIN, 0, `${key}=${cb.checked ? 'true' : 'false'}`);
    });
  });
}

function renderTestServersView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const running = Boolean(ctx.getState()?.running);
  container.innerHTML = `
    <div style="margin-bottom:6px;color:var(--st-muted);font-size:11px">Controls local single-client simulation (multi-client instances require capability <code>multi_client_test</code>)</div>
    <div class="st-util-row">
      <span><strong>Local Server</strong></span>
      <span>${running ? 'Running' : 'Stopped'}</span>
    </div>
    <div class="st-util-row">
      <span>Controls</span>
      <span style="display:flex;gap:6px">
        <button type="button" class="st-modal-btn" data-ts-start="1"${running ? ' disabled' : ''}>Start Local Play</button>
        <button type="button" class="st-modal-btn" data-ts-stop="1"${running ? '' : ' disabled'}>Cleanup</button>
      </span>
    </div>
  `;
  container.querySelector('[data-ts-start]')?.addEventListener('click', () => {
    ctx.dispatchEvent(EV.INVOKE_VERB, VERB.PLAY_TOGGLE);
    renderTestServersView(container, ctx);
  });
  container.querySelector('[data-ts-stop]')?.addEventListener('click', () => {
    ctx.dispatchEvent(EV.INVOKE_VERB, VERB.STOP_SIMULATION);
    renderTestServersView(container, ctx);
  });
}

function renderAvatarSetupView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const gs = ctx.getState()?.gameSettings || {};
  const avatarType = String(gs.avatarType || 'R15');
  container.innerHTML = `
    <div class="st-util-row">
      <strong>Avatar Rig Type</strong>
      <span style="display:flex;gap:6px">
        <button type="button" class="st-modal-btn" data-av-type="R6"${avatarType === 'R6' ? ' disabled' : ''}>R6</button>
        <button type="button" class="st-modal-btn" data-av-type="R15"${avatarType === 'R15' ? ' disabled' : ''}>R15</button>
        <button type="button" class="st-modal-btn" data-av-type="PlayerChoice"${avatarType === 'PlayerChoice' ? ' disabled' : ''}>Player Choice</button>
      </span>
    </div>
    <div class="st-util-row">
      <strong>Rig Builder</strong>
      <button type="button" class="st-modal-btn" data-av-rig="1">Open Rig Builder...</button>
    </div>
  `;
  container.querySelectorAll<HTMLButtonElement>('[data-av-type]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const next = btn.dataset.avType || 'R15';
      ctx.dispatchEvent(EV.SET_GAME_SETTING, 0, `avatarType=${next}`);
      renderAvatarSetupView(container, ctx);
    });
  });
  container.querySelector('[data-av-rig]')?.addEventListener('click', () => {
    ctx.dispatchEvent(EV.SET_MODAL, 0, 'rig_builder');
  });
}

function renderAnimationEditorView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  runPluginCleanup(container);
  const cleanup = renderAnimationEditorPluginView(container, toPluginEditorContext(ctx));
  pluginCleanupMap.set(container, cleanup);
}

/* ---- Real interactive dock panels (terrain, materials, video, mesh, avatar, team create) ---- */

const TERRAIN_BIOMES = [
  'Water',
  'Plains',
  'Dunes',
  'Mountains',
  'Hills',
  'Canyons',
  'Lavascape',
  'Arctic',
] as const;

const TERRAIN_BIOME_META: Record<
  (typeof TERRAIN_BIOMES)[number],
  { icon: string; isSprite?: boolean; filter?: string }
> = {
  Water: { icon: '/studio-icons/terrain/Water.png', isSprite: true },
  Plains: { icon: '/studio-textures/materials/grass.png' },
  Dunes: { icon: '/studio-textures/materials/sand.png' },
  Mountains: { icon: '/studio-textures/materials/slate.png' },
  Hills: { icon: '/studio-textures/materials/pebble.png' },
  Canyons: { icon: '/studio-textures/materials/granite.png' },
  Lavascape: {
    icon: '/studio-textures/materials/cobblestone.png',
    filter: 'sepia(0.95) saturate(3.2) hue-rotate(-32deg) brightness(0.82)',
  },
  Arctic: { icon: '/studio-textures/materials/ice.png' },
};

const WAVE3_STYLE_ID = 'st-wave3-styles';

function ensureWave3Styles(): void {
  if (typeof document === 'undefined') return;
  if (document.getElementById(WAVE3_STYLE_ID)) return;
  const style = document.createElement('style');
  style.id = WAVE3_STYLE_ID;
  style.textContent = `
/* Wave 3: Terrain Editor polish (Light + Dark) */
.st-te-root {
  color: var(--st-fg);
}
.st-te-section-hd {
  user-select: none;
  position: relative;
}
.st-te-section-hd::after {
  content: '';
  display: inline-block;
  width: 0;
  height: 0;
  margin-left: auto;
  border-left: 4px solid transparent;
  border-right: 4px solid transparent;
  border-top: 5px solid var(--st-muted);
  transition: transform 120ms ease;
}
.st-te-section:not([open]) > .st-te-section-hd::after {
  transform: rotate(-90deg);
}
.st-te-vec3 {
  display: grid;
  grid-template-columns: repeat(3, minmax(56px, 1fr));
  gap: 4px;
}
.st-te-axis-box {
  display: flex;
  align-items: center;
  min-width: 56px;
  border: 1px solid var(--st-input-border);
  border-radius: 3px;
  background: var(--st-dock-bg);
  overflow: hidden;
}
.st-te-axis-box:focus-within {
  border-color: var(--st-accent);
}
.st-te-axis-tag {
  flex: 0 0 14px;
  height: 24px;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  font-size: 10px;
  font-weight: 700;
  color: #fff;
  user-select: none;
}
.st-te-axis-tag.is-x { background: #df281f; }
.st-te-axis-tag.is-y { background: #1b7f4d; }
.st-te-axis-tag.is-z { background: #2464a6; }
.st-te-axis-box .st-exp-filter {
  flex: 1 1 auto;
  width: 100%;
  min-width: 42px;
  height: 24px;
  padding: 0 3px;
  border: 0;
  border-radius: 0;
  background: transparent;
  color: var(--st-fg);
  font-size: 12px;
  font-variant-numeric: tabular-nums;
  outline: none;
}
.st-te-seed-wrap {
  display: flex;
  align-items: center;
  gap: 4px;
  min-width: 0;
}
.st-te-seed-wrap .st-exp-filter {
  flex: 1 1 auto;
  min-width: 0;
  background: var(--st-dock-bg);
  color: var(--st-fg);
  border: 1px solid var(--st-input-border);
  border-radius: 3px;
}
.st-te-seed-wrap .st-exp-filter:focus {
  border-color: var(--st-accent);
  outline: none;
}
.st-te-icon-btn {
  flex: 0 0 26px;
  width: 26px;
  height: 26px;
  padding: 0;
  border: 1px solid var(--st-input-border);
  border-radius: 3px;
  background: var(--st-dock-bg);
  color: var(--st-fg);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  cursor: pointer;
}
.st-te-icon-btn:hover {
  background: var(--st-btn-hover);
  border-color: var(--st-accent);
}
html[data-studio-theme="dark"] .st-te-icon-btn img {
  filter: brightness(0) invert(0.86);
}
.st-te-biome-item {
  padding: 3px 4px;
  border-radius: 3px;
  border: 1px solid transparent;
  transition: background 100ms ease, border-color 100ms ease;
}
.st-te-biome-item:hover {
  background: var(--st-btn-hover);
  border-color: var(--st-ribbon-border);
}
.st-te-biome-icon {
  width: 16px;
  height: 16px;
  flex: 0 0 16px;
  border-radius: 3px;
  object-fit: cover;
  border: 1px solid var(--st-ribbon-border);
  background: var(--st-tabstrip-bg);
}
.st-te-biome-icon.is-sprite {
  object-fit: contain;
  border-color: transparent;
  background: transparent;
}
.st-te-biome-opts {
  display: flex;
  flex-direction: column;
  gap: 8px;
  margin-top: 4px;
  padding-top: 8px;
  border-top: 1px solid var(--st-ribbon-border);
}
.st-te-check-row {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 13px;
  color: var(--st-fg);
  cursor: pointer;
}
.st-te-check-row input[type="checkbox"] {
  width: 14px;
  height: 14px;
  margin: 0;
  accent-color: #00a2ff;
}
.st-te-mat-select-wrap {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
}
.st-te-mat-select-wrap .st-exp-filter {
  flex: 1 1 auto;
  min-width: 0;
  background: var(--st-dock-bg);
  color: var(--st-fg);
  border: 1px solid var(--st-input-border);
  border-radius: 3px;
}
.st-te-mat-dot {
  flex: 0 0 18px;
  width: 18px;
  height: 18px;
  border-radius: 3px;
  border: 1px solid var(--st-input-border);
  object-fit: cover;
  display: block;
}
.st-te-actions {
  border-top: 1px solid var(--st-ribbon-border);
  background: var(--st-tabstrip-bg);
}
.st-te-section-body .st-te-actions {
  border-top: 0;
  background: transparent;
}
.st-te-field .st-exp-filter {
  background: var(--st-dock-bg);
  color: var(--st-fg);
  border: 1px solid var(--st-input-border);
  border-radius: 3px;
}
.st-te-field .st-exp-filter:focus {
  border-color: var(--st-accent);
  outline: none;
}

/* Wave 3: Material Manager responsive layout (bottom-docked & narrow) */
.st-mm-root {
  container-type: inline-size;
  container-name: st-mm;
  min-width: 0;
  max-width: 100%;
}
.st-mm-toolbar {
  flex-wrap: nowrap;
  gap: 4px;
  padding: 4px 6px;
  overflow-x: auto;
  scrollbar-width: thin;
}
.st-mm-toolbar-group {
  display: inline-flex;
  align-items: center;
  gap: 2px;
  flex: 0 0 auto;
}
.st-mm-toolbar-sep {
  flex: 0 0 1px;
  width: 1px;
  height: 18px;
  margin: 0 2px;
  background: var(--st-ribbon-border);
}
.st-mm-search-wrap {
  flex: 1 1 140px;
  min-width: 96px;
  max-width: 300px;
}
.st-mm-body {
  position: relative;
  min-width: 0;
}
.st-mm-main {
  min-width: 0;
}
.st-mm-inspector {
  flex: 0 0 248px;
  width: 248px;
  min-width: 200px;
  max-width: 100%;
}
.st-mm-insp-header-right {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  flex: 0 0 auto;
}
.st-mm-insp-close {
  width: 18px;
  height: 18px;
  padding: 0;
  border: 0;
  border-radius: 3px;
  background: transparent;
  color: var(--st-muted);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  cursor: pointer;
}
.st-mm-insp-close:hover {
  background: var(--st-dock-row-hover);
  color: var(--st-fg);
}
.st-mm-root.is-details-closed .st-mm-inspector {
  display: none;
}

/* Short bottom-docked panel polish */
.st-mm-root.is-short .st-mm-toolbar {
  padding: 3px 6px;
}
.st-mm-root.is-short .st-mm-insp-body {
  padding: 6px 8px;
  gap: 6px;
}
.st-mm-root.is-short .st-mm-preview-stage {
  padding: 5px;
  gap: 4px;
}
.st-mm-root.is-short .st-mm-preview-stage canvas {
  width: 96px;
  height: 96px;
}
.st-mm-root.is-short .st-mm-main {
  padding: 6px;
}

@container st-mm (max-width: 880px) {
  .st-mm-btn-label {
    display: none;
  }
  .st-mm-tool-btn.st-mm-compact-label {
    width: 24px;
    padding: 0;
    justify-content: center;
  }
}
@container st-mm (max-width: 720px) {
  .st-mm-sidebar {
    flex: 0 0 132px;
    width: 132px;
  }
  .st-mm-inspector {
    flex: 0 0 216px;
    width: 216px;
    min-width: 180px;
  }
  .st-mm-prop-row label,
  .st-mm-field label {
    flex: 0 0 78px;
  }
}
@container st-mm (max-width: 600px) {
  .st-mm-size-val {
    display: none;
  }
  .st-mm-size-control input[type="range"] {
    width: 52px;
  }
  .st-mm-inspector {
    position: absolute;
    top: 0;
    right: 0;
    bottom: 0;
    width: min(260px, 88%);
    min-width: 0;
    z-index: 6;
    box-shadow: -6px 0 18px rgba(0, 0, 0, 0.28);
  }
}
`;
  document.head.appendChild(style);
}

const WAVE4_STYLE_ID = 'st-wave4-styles';

function ensureWave4Styles(): void {
  if (typeof document === 'undefined') return;
  if (document.getElementById(WAVE4_STYLE_ID)) return;
  const style = document.createElement('style');
  style.id = WAVE4_STYLE_ID;
  style.textContent = `
/* Wave 4: Align Tool, Asset Manager, Debugger, Script Analysis polish (Light + Dark) */
.st-pt-root .st-pt-section {
  border-color: var(--st-ribbon-border);
}
.st-pt-root .st-pt-section-title {
  letter-spacing: 0.02em;
  text-transform: uppercase;
  font-size: 10px;
  font-weight: 700;
  color: var(--st-muted);
}
.st-pt-root .st-pt-axis-chip {
  border-radius: 3px;
  border: 1px solid var(--st-ribbon-border);
  padding: 2px 6px;
  transition: background 100ms ease, border-color 100ms ease;
}
.st-pt-root .st-pt-axis-chip:hover {
  background: var(--st-dock-row-hover);
}
.st-pt-root .st-pt-btn:focus-visible {
  outline: 2px solid var(--st-accent, #0078d4);
  outline-offset: 1px;
}

/* Asset Manager Light/Dark harmony */
.st-am-root {
  color: var(--st-fg);
  background: var(--st-dock-bg);
}
.st-am-topbar,
.st-am-breadcrumbs,
.st-am-searchbar {
  border-color: var(--st-ribbon-border);
}
.st-am-tile {
  border-radius: 4px;
  transition: background 100ms ease, border-color 100ms ease, box-shadow 100ms ease;
}
.st-am-tile:hover {
  background: var(--st-dock-row-hover);
}
.st-am-tile.is-selected,
.st-am-row.is-selected {
  border-color: var(--st-accent, #0078d4);
}
.st-am-tile-meta {
  font-variant-numeric: tabular-nums;
}
.st-am-row {
  transition: background 80ms ease;
}
.st-am-row:hover {
  background: var(--st-dock-row-hover);
}
.st-am-icon-btn:focus-visible,
.st-am-btn:focus-visible,
.st-am-tile:focus-visible {
  outline: 2px solid var(--st-accent, #0078d4);
  outline-offset: 1px;
}

/* Debugger dock Light/Dark polish */
.st-dock-debugger .st-dbg-tabs {
  display: flex;
  align-items: stretch;
  border-bottom: 1px solid var(--st-ribbon-border);
  background: var(--st-dock-header-bg, var(--st-dock-bg));
  gap: 1px;
  padding: 0 4px;
}
.st-dock-debugger .st-dbg-tab {
  position: relative;
  padding: 5px 10px;
  font-size: 11px;
  font-weight: 500;
  color: var(--st-muted);
  background: transparent;
  border: 0;
  border-bottom: 2px solid transparent;
  cursor: pointer;
  white-space: nowrap;
  transition: color 100ms ease, background 100ms ease, border-color 100ms ease;
}
.st-dock-debugger .st-dbg-tab:hover {
  color: var(--st-fg);
  background: var(--st-dock-row-hover);
}
.st-dock-debugger .st-dbg-tab.is-active {
  color: var(--st-fg);
  font-weight: 600;
  border-bottom-color: var(--st-accent, #0078d4);
}
.st-dock-debugger .st-dbg-tab:focus-visible {
  outline: 2px solid var(--st-accent, #0078d4);
  outline-offset: -2px;
}
.st-dock-debugger .st-dbg-toolbar {
  border-bottom: 1px solid var(--st-ribbon-border);
  background: var(--st-dock-bg);
}
.st-dock-debugger .st-dbg-body {
  font-variant-numeric: tabular-nums;
  background: var(--st-dock-bg);
  color: var(--st-fg);
}
.st-dock-debugger .st-dbg-body .st-util-row {
  padding: 4px 8px;
  border-bottom: 1px solid var(--st-ribbon-border);
}
.st-dock-debugger .st-dbg-body .st-util-row:hover {
  background: var(--st-dock-row-hover);
}

/* Script Analysis & utility dock rows polish */
.st-util-body .st-util-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 5px 8px;
  font-size: 11px;
  color: var(--st-fg);
  border-bottom: 1px solid var(--st-ribbon-border);
  font-variant-numeric: tabular-nums;
  transition: background 80ms ease;
}
.st-util-body .st-util-row:hover {
  background: var(--st-dock-row-hover);
}
.st-util-body .st-util-row [data-sa-open] {
  flex: 0 0 auto;
  padding: 2px 8px;
  font-size: 11px;
}
.st-util-body .st-util-row > span > strong {
  color: var(--st-fg);
}
html[data-studio-theme="dark"] .st-util-body .st-util-row:nth-child(even),
html[data-studio-theme="dark"] .st-dock-debugger .st-dbg-body .st-util-row:nth-child(even) {
  background: rgba(255, 255, 255, 0.02);
}
html[data-studio-theme="dark"] .st-util-body .st-util-row:hover,
html[data-studio-theme="dark"] .st-dock-debugger .st-dbg-body .st-util-row:hover {
  background: var(--st-dock-row-hover);
}
`;
  document.head.appendChild(style);
}

const mmResizeObservers = new WeakMap<HTMLElement, ResizeObserver>();

function attachMaterialResizeObserver(root: HTMLElement): void {
  const applySizeClasses = (width: number, height: number) => {
    root.classList.toggle('is-short', height > 0 && height < 350);
    if (width > 0 && width <= 600 && !mmNarrowAutoCollapsed && !materialState.detailsUserOpened) {
      mmNarrowAutoCollapsed = true;
      materialState.detailsCollapsed = true;
      root.classList.add('is-details-closed');
      const toggleBtn = root.querySelector<HTMLButtonElement>('#st-mm-details-toggle');
      if (toggleBtn) {
        toggleBtn.classList.remove('is-active');
        toggleBtn.setAttribute('aria-pressed', 'false');
        toggleBtn.setAttribute('title', 'Show Material Details');
      }
    } else if (width > 600) {
      mmNarrowAutoCollapsed = false;
    }
  };
  applySizeClasses(root.clientWidth, root.clientHeight);
  const prev = mmResizeObservers.get(root);
  if (prev) prev.disconnect();
  if (typeof ResizeObserver === 'undefined') return;
  const ro = new ResizeObserver((entries) => {
    const entry = entries[0];
    if (entry) applySizeClasses(entry.contentRect.width, entry.contentRect.height);
  });
  ro.observe(root);
  mmResizeObservers.set(root, ro);
}

let mmNarrowAutoCollapsed = false;

const TERRAIN_CREATE_TOOLS: Array<{ id: string; label: string; icon: string }> = [
  { id: 'Generate', label: 'Generate', icon: '/studio-icons/terrain/Terrain_Generate.png' },
  { id: 'Import', label: 'Import', icon: '/studio-icons/terrain/Terrain_Import.png' },
  { id: 'Clear', label: 'Clear', icon: '/studio-icons/terrain/Terrain_Clear.png' },
];

const TERRAIN_REGION_TOOLS: Array<{ id: string; label: string; icon: string }> = [
  { id: 'Select', label: 'Select', icon: '/studio-icons/terrain/Select.png' },
  { id: 'Move', label: 'Move', icon: '/studio-icons/terrain/Transform.png' },
  { id: 'Resize', label: 'Resize', icon: '/studio-icons/terrain/Terrain_Resize.png' },
  { id: 'Rotate', label: 'Rotate', icon: '/studio-icons/ribbon_rotate_32.png' },
  { id: 'Fill', label: 'Fill', icon: '/studio-icons/terrain/Terrain_Fill.png' },
];

const TERRAIN_EDIT_TOOLS: Array<{ id: string; label: string; icon: string }> = [
  { id: 'Add', label: 'Add', icon: '/studio-icons/terrain/Terrain_Add.png' },
  { id: 'Subtract', label: 'Subtract', icon: '/studio-icons/terrain/Terrain_Subtract.png' },
  { id: 'Grow', label: 'Grow', icon: '/studio-icons/terrain/Terrain_Grow.png' },
  { id: 'Erode', label: 'Erode', icon: '/studio-icons/terrain/Terrain_Erode.png' },
  { id: 'Smooth', label: 'Smooth', icon: '/studio-icons/terrain/Terrain_Smooth.png' },
  { id: 'Flatten', label: 'Flatten', icon: '/studio-icons/terrain/Terrain_Flatten.png' },
  { id: 'Paint', label: 'Paint', icon: '/studio-icons/terrain/Terrain_Paint.png' },
  { id: 'Sea Level', label: 'Sea Level', icon: '/studio-icons/terrain/Terrain_SeaLevel.png' },
];

const TERRAIN_BRUSH_SHAPES: Array<{ id: 'sphere' | 'box' | 'cylinder'; label: string; icon: string }> = [
  { id: 'sphere', label: 'Sphere', icon: '/studio-icons/terrain/TerrainBrushTypeSphere.png' },
  { id: 'box', label: 'Cube', icon: '/studio-icons/terrain/TerrainBrushTypeCube.png' },
  { id: 'cylinder', label: 'Cylinder', icon: '/studio-icons/terrain/TerrainBrushTypeCylinder.png' },
];

const TERRAIN_SWATCHES: Array<{ name: string; hex: string; textureUrl?: string }> = [
  { name: 'Grass', hex: '#6a7f3f', textureUrl: '/studio-textures/materials/grass.png' },
  { name: 'LeafyGrass', hex: '#73844a' },
  { name: 'Ground', hex: '#665c3b' },
  { name: 'Mud', hex: '#3a2e24' },
  { name: 'Sand', hex: '#8f7e5f', textureUrl: '/studio-textures/materials/sand.png' },
  { name: 'Sandstone', hex: '#895a47' },
  { name: 'Rock', hex: '#666c6f' },
  { name: 'Slate', hex: '#454c52', textureUrl: '/studio-textures/materials/slate.png' },
  { name: 'Basalt', hex: '#2e2e36' },
  { name: 'Limestone', hex: '#cead94' },
  { name: 'Air', hex: '#000000' },
  { name: 'Asphalt', hex: '#505454' },
  { name: 'Snow', hex: '#c3c7da' },
  { name: 'Glacier', hex: '#65b0ea' },
  { name: 'Ice', hex: '#81c2e0', textureUrl: '/studio-textures/materials/ice.png' },
  { name: 'CrackedLava', hex: '#e89c4a' },
  { name: 'Water', hex: '#0c545c', textureUrl: '/studio-icons/terrain/Water.png' },
  { name: 'Cobblestone', hex: '#88847c', textureUrl: '/studio-textures/materials/cobblestone.png' },
  { name: 'Salt', hex: '#e8e6e0' },
  { name: 'Pavement', hex: '#878782' },
  { name: 'Brick', hex: '#9c4c3d', textureUrl: '/studio-textures/materials/brick.png' },
  { name: 'Concrete', hex: '#949694', textureUrl: '/studio-textures/materials/concrete.png' },
  { name: 'WoodPlanks', hex: '#8f663d', textureUrl: '/studio-textures/materials/woodplanks.png' },
];

const terrainThumbCache = new Map<string, string>();

function getTerrainMaterialThumb(name: string, fallbackHex: string, textureUrl?: string): string {
  if (textureUrl) return textureUrl;
  const cached = terrainThumbCache.get(name);
  if (cached) return cached;
  const entry = ROBLOX_MATERIALS.find((m) => m.name === name);
  if (entry && typeof document !== 'undefined') {
    const dataUrl = renderMaterialPreviewDataUrl(entry, { size: 32, shape: 'cube' });
    if (dataUrl) {
      terrainThumbCache.set(name, dataUrl);
      return dataUrl;
    }
  }
  return fallbackHex;
}

const terrainState = {
  tab: 'create' as 'create' | 'region' | 'edit',
  createTool: 'Generate' as string,
  regionTool: 'Select' as string,
  seed: 1337,
  sizeX: 128,
  sizeY: 64,
  sizeZ: 128,
  posX: 0,
  posY: 0,
  posZ: 0,
  biomeSize: 100,
  caves: false,
  biomes: new Set<string>(['Water', 'Plains', 'Hills', 'Mountains']),
  tool: 'Add' as string,
  shape: 'sphere' as 'sphere' | 'box' | 'cylinder',
  radius: 8,
  strength: 0.6,
  material: 'Grass',
  brushActive: false,
  regionFillMaterial: 'Grass',
};

export function resetTerrainBrushUiState(): void {
  terrainState.brushActive = false;
}

const TERRAIN_TOOL_MAP: Record<
  string,
  'add' | 'subtract' | 'grow' | 'erode' | 'smooth' | 'flatten' | 'paint' | 'seaLevel'
> = {
  Add: 'add',
  Subtract: 'subtract',
  Grow: 'grow',
  Erode: 'erode',
  Smooth: 'smooth',
  Flatten: 'flatten',
  Paint: 'paint',
  'Sea Level': 'seaLevel',
};

function renderTerrainEditorView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  ensureWave3Styles();
  const tabBtn = (id: 'create' | 'region' | 'edit', label: string) =>
    `<button type="button" class="st-te-tab${terrainState.tab === id ? ' is-active' : ''}" data-tr-tab="${id}" role="tab" aria-selected="${terrainState.tab === id ? 'true' : 'false'}">${label}</button>`;

  const vec3Field = (
    label: string,
    ids: [string, string, string],
    vals: [number, number, number],
    ariaPrefix: string,
    mins?: [number, number, number],
    maxs?: [number, number, number],
  ) => `
    <div class="st-te-field">
      <span>${label}</span>
      <div class="st-te-vec3">
        ${(['X', 'Y', 'Z'] as const)
          .map((axis, i) => {
            const minAttr = mins ? ` min="${mins[i]}"` : '';
            const maxAttr = maxs ? ` max="${maxs[i]}"` : '';
            return `<label class="st-te-axis-box">
              <span class="st-te-axis-tag is-${axis.toLowerCase()}" aria-hidden="true">${axis}</span>
              <input type="number" class="st-exp-filter" id="${ids[i]}" value="${vals[i]}"${minAttr}${maxAttr} aria-label="${ariaPrefix} ${axis}" />
            </label>`;
          })
          .join('')}
      </div>
    </div>
  `;

  const activeRegionSw = TERRAIN_SWATCHES.find((s) => s.name === terrainState.regionFillMaterial) || TERRAIN_SWATCHES[0];
  const activeRegionThumb = getTerrainMaterialThumb(activeRegionSw.name, activeRegionSw.hex, activeRegionSw.textureUrl);
  const activeRegionIsUrl = activeRegionThumb.startsWith('/') || activeRegionThumb.startsWith('data:');

  const createHtml = `
    <div class="st-te-tool-grid" data-tr-section="create">
      ${TERRAIN_CREATE_TOOLS.map(
        (t) =>
          `<button type="button" class="st-te-tool-btn${terrainState.createTool === t.id ? ' is-active' : ''}" data-tr-create-tool="${t.id}" title="${t.label}" aria-pressed="${terrainState.createTool === t.id ? 'true' : 'false'}">
            <img src="${t.icon}" alt="" width="32" height="32" draggable="false" />
            <span>${t.label}</span>
          </button>`,
      ).join('')}
    </div>
    <details class="st-te-section" open>
      <summary class="st-te-section-hd">Map Settings</summary>
      <div class="st-te-section-body">
        ${vec3Field('Position', ['st-tr-cpx', 'st-tr-cpy', 'st-tr-cpz'], [terrainState.posX, terrainState.posY, terrainState.posZ], 'Position')}
        ${vec3Field('Size', ['st-tr-sx', 'st-tr-sy', 'st-tr-sz'], [terrainState.sizeX, terrainState.sizeY, terrainState.sizeZ], 'Size', [16, 16, 16], [512, 256, 512])}
        <div class="st-te-field">
          <span>Seed</span>
          <div class="st-te-seed-wrap">
            <input type="number" class="st-exp-filter" id="st-tr-seed" value="${terrainState.seed}" aria-label="Seed" />
            <button type="button" class="st-te-icon-btn" id="st-tr-seed-rand" title="Randomize Seed" aria-label="Randomize Seed">
              <img src="/studio-icons/terrain/Randomize.png" alt="" width="14" height="14" draggable="false" />
            </button>
          </div>
        </div>
      </div>
    </details>
    <details class="st-te-section" open>
      <summary class="st-te-section-hd">Biomes</summary>
      <div class="st-te-section-body">
        <div class="st-te-biomes">
          ${TERRAIN_BIOMES.map((b) => {
            const meta = TERRAIN_BIOME_META[b];
            const filterStyle = meta.filter ? ` style="filter:${meta.filter}"` : '';
            return `<label class="st-te-biome-item">
                <input type="checkbox" data-tr-biome="${b}"${terrainState.biomes.has(b) ? ' checked' : ''} />
                <img class="st-te-biome-icon${meta.isSprite ? ' is-sprite' : ''}" src="${meta.icon}" alt="" width="16" height="16" draggable="false"${filterStyle} />
                <span>${b}</span>
              </label>`;
          }).join('')}
        </div>
        <div class="st-te-biome-opts">
          <label class="st-te-field">
            <span>Biome Size</span>
            <div class="st-te-slider-wrap">
              <input type="range" id="st-tr-biome-size-range" min="16" max="512" step="4" value="${terrainState.biomeSize}" aria-label="Biome Size" />
              <input type="number" class="st-exp-filter" id="st-tr-biome-size" min="16" max="512" value="${terrainState.biomeSize}" aria-label="Biome Size Value" style="flex:0 0 54px;height:24px;text-align:right;font-variant-numeric:tabular-nums;padding:0 4px" />
            </div>
          </label>
          <div class="st-te-field">
            <span>Caves</span>
            <label class="st-te-check-row">
              <input type="checkbox" id="st-tr-caves"${terrainState.caves ? ' checked' : ''} />
              <span>Enable Caves</span>
            </label>
          </div>
        </div>
      </div>
    </details>
    <div class="st-te-actions">
      <button type="button" class="st-te-btn-primary" id="st-tr-generate" style="flex:1">Generate</button>
      <button type="button" class="st-te-btn-secondary" id="st-tr-clear">Clear</button>
    </div>
  `;

  const regionHtml = `
    <div class="st-te-tool-grid" data-tr-section="region">
      ${TERRAIN_REGION_TOOLS.map(
        (t) =>
          `<button type="button" class="st-te-tool-btn${terrainState.regionTool === t.id ? ' is-active' : ''}" data-tr-region-tool="${t.id}" title="${t.label}" aria-pressed="${terrainState.regionTool === t.id ? 'true' : 'false'}">
            <img src="${t.icon}" alt="" width="32" height="32" draggable="false" />
            <span>${t.label}</span>
          </button>`,
      ).join('')}
    </div>
    <details class="st-te-section" open>
      <summary class="st-te-section-hd">Selection Settings</summary>
      <div class="st-te-section-body">
        ${vec3Field('Position', ['st-tr-px', 'st-tr-py', 'st-tr-pz'], [terrainState.posX, terrainState.posY, terrainState.posZ], 'Position')}
        ${vec3Field('Size', ['st-tr-rsx', 'st-tr-rsy', 'st-tr-rsz'], [terrainState.sizeX, terrainState.sizeY, terrainState.sizeZ], 'Region Size', [16, 16, 16], [512, 256, 512])}
      </div>
    </details>
    <details class="st-te-section" open>
      <summary class="st-te-section-hd">Fill</summary>
      <div class="st-te-section-body">
        <label class="st-te-field">
          <span>Material</span>
          <div class="st-te-mat-select-wrap">
            ${
              activeRegionIsUrl
                ? `<img class="st-te-mat-dot" id="st-tr-region-mat-dot" src="${activeRegionThumb}" alt="" width="18" height="18" draggable="false" />`
                : `<span class="st-te-mat-dot" id="st-tr-region-mat-dot" style="background:${activeRegionSw.hex}"></span>`
            }
            <select class="st-exp-filter" id="st-tr-region-mat">
              ${TERRAIN_SWATCHES.map(
                (sw) =>
                  `<option value="${sw.name}"${terrainState.regionFillMaterial === sw.name ? ' selected' : ''}>${sw.name}</option>`,
              ).join('')}
            </select>
          </div>
        </label>
        <div class="st-te-actions" style="padding:6px 0 0;gap:8px">
          <button type="button" class="st-te-btn-primary" id="st-tr-region-fill" style="flex:1">Fill</button>
          <button type="button" class="st-te-btn-secondary" id="st-tr-region-clear" style="flex:1">Clear</button>
        </div>
      </div>
    </details>
  `;

  const editHtml = `
    <div class="st-te-tool-grid" data-tr-section="edit">
      ${TERRAIN_EDIT_TOOLS.map(
        (t) =>
          `<button type="button" class="st-te-tool-btn${terrainState.tool === t.id ? ' is-active' : ''}" data-tr-tool="${t.id}" title="${t.label}" aria-pressed="${terrainState.tool === t.id ? 'true' : 'false'}">
            <img src="${t.icon}" alt="" width="32" height="32" draggable="false" />
            <span>${t.label}</span>
          </button>`,
      ).join('')}
    </div>
    <details class="st-te-section" open>
      <summary class="st-te-section-hd">Brush Settings</summary>
      <div class="st-te-section-body">
        <div class="st-te-field">
          <span>Shape</span>
          <div class="st-te-brush-shapes">
            ${TERRAIN_BRUSH_SHAPES.map(
              (sh) =>
                `<button type="button" class="st-te-shape-btn${terrainState.shape === sh.id ? ' is-active' : ''}" data-tr-shape="${sh.id}" title="${sh.label}" aria-label="${sh.label}" aria-pressed="${terrainState.shape === sh.id ? 'true' : 'false'}">
                  <img src="${sh.icon}" alt="" width="20" height="20" draggable="false" />
                </button>`,
            ).join('')}
          </div>
        </div>
        <label class="st-te-field">
          <span>Base Size</span>
          <div class="st-te-slider-wrap">
            <input type="range" id="st-tr-radius" min="2" max="32" step="1" value="${terrainState.radius}" />
            <span id="st-tr-radius-val">${terrainState.radius}</span>
          </div>
        </label>
        <label class="st-te-field">
          <span>Strength</span>
          <div class="st-te-slider-wrap">
            <input type="range" id="st-tr-strength" min="0.1" max="1.0" step="0.05" value="${terrainState.strength}" />
            <span id="st-tr-strength-val">${terrainState.strength.toFixed(2)}</span>
          </div>
        </label>
      </div>
    </details>
    <details class="st-te-section" open>
      <summary class="st-te-section-hd">Material Settings (${escapeHtml(terrainState.material)})</summary>
      <div class="st-te-section-body" style="gap:8px">
        <div class="st-te-mat-grid">
          ${TERRAIN_SWATCHES.map((sw) => {
            const thumb = getTerrainMaterialThumb(sw.name, sw.hex, sw.textureUrl);
            const isUrl = thumb.startsWith('/') || thumb.startsWith('data:');
            const active = terrainState.material === sw.name;
            return `<button type="button" class="st-te-mat-swatch${active ? ' is-active' : ''}" data-tr-mat="${sw.name}" title="${sw.name}" aria-label="${sw.name}" aria-pressed="${active ? 'true' : 'false'}">
              ${
                isUrl
                  ? `<img src="${thumb}" alt="" width="28" height="28" draggable="false" style="width:28px;height:28px;border-radius:3px;object-fit:cover;display:block;flex:0 0 28px" />`
                  : `<span style="width:28px;height:28px;border-radius:3px;background:${sw.hex};display:block;flex:0 0 28px"></span>`
              }
              <span style="max-width:100%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">${sw.name}</span>
            </button>`;
          }).join('')}
        </div>
      </div>
    </details>
    <div class="st-te-actions">
      <button type="button" class="st-te-btn-primary" id="st-tr-brush-toggle" style="width:100%">
        ${terrainState.brushActive ? 'Deactivate Brush' : 'Activate Brush'}
      </button>
    </div>
  `;

  container.innerHTML = `
    <div class="st-te-root">
      <div class="st-te-tabs" role="tablist">
        ${tabBtn('create', 'Create')}
        ${tabBtn('region', 'Region')}
        ${tabBtn('edit', 'Edit')}
      </div>
      <div class="st-te-panel">
        ${terrainState.tab === 'create' ? createHtml : terrainState.tab === 'region' ? regionHtml : editHtml}
      </div>
    </div>
  `;

  const pushBrush = () => {
    if (!ctx.setTerrainBrush) return;
    if (!terrainState.brushActive) {
      ctx.setTerrainBrush(null);
      return;
    }
    ctx.setTerrainBrush({
      active: terrainState.brushActive,
      tool: TERRAIN_TOOL_MAP[terrainState.tool] || 'add',
      shape: terrainState.shape,
      radius: terrainState.radius,
      strength: terrainState.strength,
      material: terrainState.material,
    });
  };

  const runGenerate = () => {
    const biomes = Array.from(terrainState.biomes);
    const eng = ctx.terrainEngine;
    if (eng && typeof eng.generate === 'function') {
      eng.generate({
        seed: terrainState.seed,
        posX: terrainState.posX,
        posY: terrainState.posY,
        posZ: terrainState.posZ,
        sizeX: terrainState.sizeX,
        sizeY: terrainState.sizeY,
        sizeZ: terrainState.sizeZ,
        biomeSize: terrainState.biomeSize,
        caves: terrainState.caves,
        biomes,
      });
      ctx.onTerrainChanged?.(true);
    } else {
      log(ctx, 'Terrain Editor: generate requires terrainEngine.generate.');
    }
  };

  const runClear = () => {
    const eng = ctx.terrainEngine;
    if (eng && typeof eng.clear === 'function') {
      eng.clear();
      ctx.onTerrainChanged?.(true);
    } else {
      log(ctx, 'Terrain Editor: clear requires terrainEngine.clear.');
    }
  };

  const runRegionFill = () => {
    const eng = ctx.terrainEngine;
    if (eng && typeof eng.fillRegion === 'function') {
      const halfX = terrainState.sizeX * 0.5;
      const halfZ = terrainState.sizeZ * 0.5;
      eng.fillRegion(
        terrainState.posX - halfX,
        terrainState.posZ - halfZ,
        terrainState.posX + halfX,
        terrainState.posZ + halfZ,
        terrainState.posY + terrainState.sizeY * 0.5,
        terrainState.regionFillMaterial,
      );
      ctx.onTerrainChanged?.(true);
    } else if (eng && typeof eng.fill === 'function') {
      eng.fill(terrainState.regionFillMaterial);
      ctx.onTerrainChanged?.(true);
    } else {
      log(ctx, 'Terrain Editor: fill requires terrainEngine.fillRegion.');
    }
  };

  container.querySelectorAll<HTMLButtonElement>('[data-tr-tab]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const next = btn.dataset.trTab as 'create' | 'region' | 'edit';
      if (next) {
        terrainState.tab = next;
        renderTerrainEditorView(container, ctx);
      }
    });
  });

  bindViewContextMenu(container.querySelector<HTMLElement>('.st-te-root'), (ev) => {
    const target = ev.target as HTMLElement | null;
    const swatch = target?.closest<HTMLElement>('[data-tr-mat]');
    if (swatch) {
      const matName = swatch.dataset.trMat || 'Grass';
      openViewContextMenu(ev, `${matName} actions`, [
        {
          id: 'tr-select-mat',
          label: `Select ${matName}`,
          icon: '/studio-icons/material/Apply_to_Selection.png',
          action: () => {
            terrainState.material = matName;
            pushBrush();
            renderTerrainEditorView(container, ctx);
          },
        },
        { id: 'sep-1', label: '', icon: null, separator: true },
        {
          id: 'tr-copy-mat',
          label: 'Copy Material Name',
          icon: '/studio-icons/ribbon_copy_16.png',
          action: () => {
            copyTextToClipboard(matName);
            log(ctx, `Copied terrain material name: ${matName}`);
          },
        },
      ]);
      return;
    }
    ev.preventDefault();
  });

  if (terrainState.tab === 'create') {
    container.querySelectorAll<HTMLButtonElement>('[data-tr-create-tool]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const id = btn.dataset.trCreateTool || 'Generate';
        terrainState.createTool = id;
        if (id === 'Clear') {
          runClear();
        } else if (id === 'Import') {
          const eng = ctx.terrainEngine;
          if (eng && typeof eng.importHeightmap === 'function') {
            Promise.resolve(
              eng.importHeightmap(undefined, {
                posX: terrainState.posX,
                posY: terrainState.posY,
                posZ: terrainState.posZ,
                sizeX: terrainState.sizeX,
                sizeY: terrainState.sizeY,
                sizeZ: terrainState.sizeZ,
                material: terrainState.material,
              }),
            )
              .then((imported: unknown) => {
                if (imported === false) {
                  log(ctx, 'Terrain Editor: heightmap import cancelled.');
                  return;
                }
                ctx.onTerrainChanged?.(true);
                log(ctx, 'Terrain Editor: heightmap imported.');
              })
              .catch((err: unknown) => {
                const msg = err instanceof Error ? err.message : String(err);
                log(ctx, `Terrain Editor: heightmap import failed (${msg}).`);
              });
          } else {
            log(ctx, 'Terrain Editor: heightmap import requires terrainEngine.importHeightmap.');
          }
        }
        renderTerrainEditorView(container, ctx);
      });
    });
    const cpxEl = container.querySelector<HTMLInputElement>('#st-tr-cpx');
    const cpyEl = container.querySelector<HTMLInputElement>('#st-tr-cpy');
    const cpzEl = container.querySelector<HTMLInputElement>('#st-tr-cpz');
    const seedEl = container.querySelector<HTMLInputElement>('#st-tr-seed');
    const sxEl = container.querySelector<HTMLInputElement>('#st-tr-sx');
    const syEl = container.querySelector<HTMLInputElement>('#st-tr-sy');
    const szEl = container.querySelector<HTMLInputElement>('#st-tr-sz');
    const biomeSizeRange = container.querySelector<HTMLInputElement>('#st-tr-biome-size-range');
    const biomeSizeInput = container.querySelector<HTMLInputElement>('#st-tr-biome-size');
    const cavesEl = container.querySelector<HTMLInputElement>('#st-tr-caves');
    cpxEl?.addEventListener('change', () => {
      terrainState.posX = Number(cpxEl.value) || 0;
    });
    cpyEl?.addEventListener('change', () => {
      terrainState.posY = Number(cpyEl.value) || 0;
    });
    cpzEl?.addEventListener('change', () => {
      terrainState.posZ = Number(cpzEl.value) || 0;
    });
    seedEl?.addEventListener('change', () => {
      terrainState.seed = Number(seedEl.value) || 0;
    });
    container.querySelector('#st-tr-seed-rand')?.addEventListener('click', () => {
      terrainState.seed = Math.floor(Math.random() * 999999);
      if (seedEl) seedEl.value = String(terrainState.seed);
    });
    sxEl?.addEventListener('change', () => {
      terrainState.sizeX = Math.max(16, Math.min(512, Number(sxEl.value) || 128));
    });
    syEl?.addEventListener('change', () => {
      terrainState.sizeY = Math.max(16, Math.min(256, Number(syEl.value) || 64));
    });
    szEl?.addEventListener('change', () => {
      terrainState.sizeZ = Math.max(16, Math.min(512, Number(szEl.value) || 128));
    });
    biomeSizeRange?.addEventListener('input', () => {
      const next = Math.max(16, Math.min(512, Number(biomeSizeRange.value) || 100));
      terrainState.biomeSize = next;
      if (biomeSizeInput) biomeSizeInput.value = String(next);
    });
    biomeSizeInput?.addEventListener('change', () => {
      const next = Math.max(16, Math.min(512, Number(biomeSizeInput.value) || 100));
      terrainState.biomeSize = next;
      biomeSizeInput.value = String(next);
      if (biomeSizeRange) biomeSizeRange.value = String(next);
    });
    cavesEl?.addEventListener('change', () => {
      terrainState.caves = Boolean(cavesEl.checked);
    });
    container.querySelectorAll<HTMLInputElement>('[data-tr-biome]').forEach((cb) => {
      cb.addEventListener('change', () => {
        const b = cb.dataset.trBiome || '';
        if (cb.checked) terrainState.biomes.add(b);
        else terrainState.biomes.delete(b);
      });
    });
    container.querySelector('#st-tr-generate')?.addEventListener('click', runGenerate);
    container.querySelector('#st-tr-clear')?.addEventListener('click', runClear);
  } else if (terrainState.tab === 'region') {
    container.querySelectorAll<HTMLButtonElement>('[data-tr-region-tool]').forEach((btn) => {
      btn.addEventListener('click', () => {
        terrainState.regionTool = btn.dataset.trRegionTool || 'Select';
        if (terrainState.regionTool === 'Fill') {
          runRegionFill();
        }
        renderTerrainEditorView(container, ctx);
      });
    });
    const bindNum = (selector: string, apply: (v: number) => void) => {
      const el = container.querySelector<HTMLInputElement>(selector);
      el?.addEventListener('change', () => apply(Number(el.value) || 0));
    };
    bindNum('#st-tr-px', (v) => { terrainState.posX = v; });
    bindNum('#st-tr-py', (v) => { terrainState.posY = v; });
    bindNum('#st-tr-pz', (v) => { terrainState.posZ = v; });
    bindNum('#st-tr-rsx', (v) => { terrainState.sizeX = Math.max(16, Math.min(512, v || 128)); });
    bindNum('#st-tr-rsy', (v) => { terrainState.sizeY = Math.max(16, Math.min(256, v || 64)); });
    bindNum('#st-tr-rsz', (v) => { terrainState.sizeZ = Math.max(16, Math.min(512, v || 128)); });
    const sel = container.querySelector<HTMLSelectElement>('#st-tr-region-mat');
    sel?.addEventListener('change', () => {
      terrainState.regionFillMaterial = sel.value || 'Grass';
      renderTerrainEditorView(container, ctx);
    });
    container.querySelector('#st-tr-region-fill')?.addEventListener('click', runRegionFill);
    container.querySelector('#st-tr-region-clear')?.addEventListener('click', () => {
      const eng = ctx.terrainEngine;
      if (eng && typeof eng.clearRegion === 'function') {
        const halfX = terrainState.sizeX * 0.5;
        const halfZ = terrainState.sizeZ * 0.5;
        eng.clearRegion(
          terrainState.posX - halfX,
          terrainState.posZ - halfZ,
          terrainState.posX + halfX,
          terrainState.posZ + halfZ,
        );
        ctx.onTerrainChanged?.(true);
      } else if (eng && typeof eng.clear === 'function') {
        eng.clear();
        ctx.onTerrainChanged?.(true);
      } else {
        log(ctx, 'Terrain Editor: clear requires terrainEngine.clearRegion.');
      }
    });
  } else {
    container.querySelectorAll<HTMLButtonElement>('[data-tr-tool]').forEach((btn) => {
      btn.addEventListener('click', () => {
        terrainState.tool = btn.dataset.trTool || 'Add';
        pushBrush();
        renderTerrainEditorView(container, ctx);
      });
    });
    container.querySelectorAll<HTMLButtonElement>('[data-tr-shape]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const next = btn.dataset.trShape as 'sphere' | 'box' | 'cylinder';
        if (next) {
          terrainState.shape = next;
          pushBrush();
          renderTerrainEditorView(container, ctx);
        }
      });
    });
    const radiusEl = container.querySelector<HTMLInputElement>('#st-tr-radius');
    const radiusVal = container.querySelector<HTMLElement>('#st-tr-radius-val');
    radiusEl?.addEventListener('input', () => {
      terrainState.radius = Number(radiusEl.value) || 8;
      if (radiusVal) radiusVal.textContent = String(terrainState.radius);
      pushBrush();
    });
    const strengthEl = container.querySelector<HTMLInputElement>('#st-tr-strength');
    const strengthVal = container.querySelector<HTMLElement>('#st-tr-strength-val');
    strengthEl?.addEventListener('input', () => {
      terrainState.strength = Number(strengthEl.value) || 0.6;
      if (strengthVal) strengthVal.textContent = terrainState.strength.toFixed(2);
      pushBrush();
    });
    container.querySelectorAll<HTMLButtonElement>('[data-tr-mat]').forEach((btn) => {
      btn.addEventListener('click', () => {
        terrainState.material = btn.dataset.trMat || 'Grass';
        pushBrush();
        renderTerrainEditorView(container, ctx);
      });
    });
    container.querySelector('#st-tr-brush-toggle')?.addEventListener('click', () => {
      terrainState.brushActive = !terrainState.brushActive;
      pushBrush();
      renderTerrainEditorView(container, ctx);
    });
  }
}

type MmFilterNode = 'All' | 'Materials' | 'Overrides' | 'Custom Variants' | (typeof MM_TREE_CATEGORIES)[number];

interface MaterialDisplayItem {
  id: string;
  name: string;
  baseMaterial: string;
  category: string;
  entry: RobloxMaterialEntry;
  isVariant: boolean;
  variant?: MaterialVariantRecord;
  isOverridden: boolean;
}

function rgbToHex(rgb: [number, number, number]): string {
  const clamp = (n: number) => Math.max(0, Math.min(255, Math.round(n > 1 ? n : n * 255)));
  const h = (n: number) => clamp(n).toString(16).padStart(2, '0');
  return `#${h(rgb[0])}${h(rgb[1])}${h(rgb[2])}`;
}

function findBaseMaterial(name: string): RobloxMaterialEntry {
  return ROBLOX_MATERIALS.find((m) => m.name === name) || ROBLOX_MATERIALS[0];
}

function isDarkStudioTheme(): boolean {
  if (typeof document === 'undefined') return false;
  return document.documentElement.getAttribute('data-studio-theme') === 'dark';
}

const materialState = {
  search: '',
  category: 'All' as MmFilterNode,
  sidebarCollapsed: false,
  detailsCollapsed: false,
  detailsUserOpened: false,
  materialsExpanded: true,
  viewMode: 'grid' as 'grid' | 'list',
  tileSize: 72,
  selectedId: 'Plastic',
  previewShape: 'sphere' as MaterialPreviewShape,
  previewYaw: 0.35,
  previewPitch: 0.22,
  showGenerator: false,
  prompt: 'mossy cobblestone',
  seed: 42,
  previewDataUrl: '',
  previewAvgColor: [0.5, 0.5, 0.5] as [number, number, number],
  variantCount: 0,
  variants: [] as MaterialVariantRecord[],
  overrides: new Map<string, string>(),
  draftPattern: 'Regular' as 'Regular' | 'Organic',
  draftStudsPerTile: 10,
  draftColorMap: '',
  draftMetalnessMap: '',
  draftNormalMap: '',
  draftRoughnessMap: '',
  draftDensity: 0.7,
  draftFriction: 0.3,
  draftElasticity: 0.5,
  draftName: 'Plastic',
};

function syncDraftFromItem(item: MaterialDisplayItem): void {
  if (item.variant) {
    materialState.draftName = item.variant.name;
    materialState.draftPattern = item.variant.materialPattern;
    materialState.draftStudsPerTile = item.variant.studsPerTile;
    materialState.draftColorMap = item.variant.colorMap;
    materialState.draftMetalnessMap = item.variant.metalnessMap;
    materialState.draftNormalMap = item.variant.normalMap;
    materialState.draftRoughnessMap = item.variant.roughnessMap;
    materialState.draftDensity = item.variant.density;
    materialState.draftFriction = item.variant.friction;
    materialState.draftElasticity = item.variant.elasticity;
  } else {
    materialState.draftName = item.name;
    materialState.draftPattern = 'Regular';
    materialState.draftStudsPerTile = 10;
    materialState.draftColorMap = '';
    materialState.draftMetalnessMap = '';
    materialState.draftNormalMap = '';
    materialState.draftRoughnessMap = '';
    materialState.draftDensity = item.entry.density ?? 0.7;
    materialState.draftFriction = item.entry.friction ?? 0.3;
    materialState.draftElasticity = item.entry.elasticity ?? 0.5;
  }
}

function syncMaterialOverridesWithList(): void {
  const validBases = new Set(ROBLOX_MATERIALS.map((m) => m.name));
  const validVariantIds = new Set(materialState.variants.map((v) => v.id));
  for (const [base, targetId] of Array.from(materialState.overrides.entries())) {
    if (!validBases.has(base) || (targetId !== base && !validVariantIds.has(targetId))) {
      materialState.overrides.delete(base);
    }
  }
  for (const v of materialState.variants) {
    v.isOverride = materialState.overrides.get(v.baseMaterial) === v.id;
  }
}

function buildMaterialDisplayList(): MaterialDisplayItem[] {
  syncMaterialOverridesWithList();
  const builtins: MaterialDisplayItem[] = ROBLOX_MATERIALS.map((entry) => ({
    id: entry.name,
    name: entry.name,
    baseMaterial: entry.name,
    category: entry.category,
    entry,
    isVariant: false,
    isOverridden: materialState.overrides.has(entry.name),
  }));
  const variants: MaterialDisplayItem[] = materialState.variants.map((v) => {
    const base = findBaseMaterial(v.baseMaterial);
    return {
      id: v.id,
      name: v.name,
      baseMaterial: v.baseMaterial,
      category: base.category,
      entry: v.customColor ? { ...base, color: v.customColor } : base,
      isVariant: true,
      variant: v,
      isOverridden: materialState.overrides.get(v.baseMaterial) === v.id,
    };
  });
  return [...variants, ...builtins];
}

function renderMaterialManagerView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  ensureWave3Styles();
  const dark = isDarkStudioTheme();
  const themeKey = dark ? 'dark' : 'light';
  const twistyExpanded = `/studio-icons/nextgen/explorer/${themeKey}/expanded.png`;
  const twistyCollapsed = `/studio-icons/nextgen/explorer/${themeKey}/collapsed.png`;
  const gridIcon = dark ? '/studio-icons/material/Grid_DT.png' : '/studio-icons/material/Grid_LT.png';
  const listIcon = dark ? '/studio-icons/material/List_DT.png' : '/studio-icons/material/List_LT.png';
  const fillIcon = dark ? '/studio-icons/material/Fill.png' : '/studio-icons/material/Fill-lighttheme.png';
  const texNoneIcon = dark ? '/studio-icons/material/Texture_None.png' : '/studio-icons/material/Texture_None_Light.png';

  const allItems = buildMaterialDisplayList();
  const q = materialState.search.trim().toLowerCase();
  const filtered = allItems.filter((item) => {
    const cat = materialState.category;
    if (cat === 'Overrides' && !item.isOverridden) return false;
    if (cat === 'Custom Variants' && !item.isVariant) return false;
    if (cat === 'Materials' && item.isVariant) return false;
    if (
      cat !== 'All' &&
      cat !== 'Materials' &&
      cat !== 'Overrides' &&
      cat !== 'Custom Variants' &&
      item.category !== cat
    ) {
      return false;
    }
    if (!q) return true;
    return item.name.toLowerCase().includes(q) || item.baseMaterial.toLowerCase().includes(q);
  });

  const activeItem = allItems.find((i) => i.id === materialState.selectedId) || allItems[0];
  const activeIsOverride = activeItem
    ? activeItem.isVariant
      ? materialState.overrides.get(activeItem.baseMaterial) === activeItem.id || Boolean(activeItem.variant?.isOverride)
      : materialState.overrides.has(activeItem.baseMaterial)
    : false;

  const spherePx = Math.max(40, Math.min(120, materialState.tileSize - 16));
  const mapSlots: Array<{ key: 'colorMap' | 'metalnessMap' | 'normalMap' | 'roughnessMap'; label: string; value: string }> = [
    { key: 'colorMap', label: 'ColorMap', value: activeItem?.variant ? activeItem.variant.colorMap : materialState.draftColorMap },
    { key: 'metalnessMap', label: 'MetalnessMap', value: activeItem?.variant ? activeItem.variant.metalnessMap : materialState.draftMetalnessMap },
    { key: 'normalMap', label: 'NormalMap', value: activeItem?.variant ? activeItem.variant.normalMap : materialState.draftNormalMap },
    { key: 'roughnessMap', label: 'RoughnessMap', value: activeItem?.variant ? activeItem.variant.roughnessMap : materialState.draftRoughnessMap },
  ];

  const categoryCounts = new Map<string, number>();
  for (const item of allItems) {
    categoryCounts.set(item.category, (categoryCounts.get(item.category) ?? 0) + 1);
  }
  const overrideCount = allItems.filter((i) => i.isOverridden).length;
  const variantCount = materialState.variants.length;

  const activeName = activeItem?.variant ? activeItem.variant.name : materialState.draftName || activeItem?.name || '';
  const activeBase = activeItem?.baseMaterial || 'Plastic';
  const activePattern = activeItem?.variant ? activeItem.variant.materialPattern : materialState.draftPattern;
  const activeStuds = activeItem?.variant ? activeItem.variant.studsPerTile : materialState.draftStudsPerTile;
  const activeDensity = activeItem?.variant ? activeItem.variant.density : (activeItem?.entry.density ?? materialState.draftDensity);
  const activeFriction = activeItem?.variant ? activeItem.variant.friction : (activeItem?.entry.friction ?? materialState.draftFriction);
  const activeElasticity = activeItem?.variant ? activeItem.variant.elasticity : (activeItem?.entry.elasticity ?? materialState.draftElasticity);

  container.innerHTML = `
    <div class="st-mm-root${dark ? ' is-dark' : ''}${materialState.detailsCollapsed ? ' is-details-closed' : ''}">
      <div class="st-mm-toolbar">
        <div class="st-mm-toolbar-group">
          <button type="button" class="st-mm-tool-btn st-mm-icon-btn" id="st-mm-sidebar-toggle" title="${materialState.sidebarCollapsed ? 'Expand Categories' : 'Collapse Categories'}" aria-label="Toggle Categories">
            <img src="/studio-icons/material/${materialState.sidebarCollapsed ? 'chevrons-right.png' : 'chevrons-left.png'}" alt="" width="14" height="14" />
          </button>
          <button type="button" class="st-mm-tool-btn st-mm-icon-btn" id="st-mm-create-top" title="Create Material Variant" aria-label="Create Material Variant">
            <img src="/studio-icons/material/Create_New_Variant.png" alt="" width="16" height="16" />
          </button>
          <button type="button" class="st-mm-tool-btn st-mm-compact-label" id="st-mm-apply" title="Apply to Selected Parts" aria-label="Apply to Selected Parts">
            <img src="/studio-icons/material/Apply_to_Selection.png" alt="" width="14" height="14" />
            <span class="st-mm-btn-label">Apply to Selected Parts</span>
          </button>
          <button type="button" class="st-mm-tool-btn st-mm-compact-label${activeIsOverride ? ' is-active' : ''}" id="st-mm-override-toggle" title="Set as Material Override" aria-label="Set as Material Override" aria-pressed="${activeIsOverride ? 'true' : 'false'}">
            <img src="${fillIcon}" alt="" width="14" height="14" />
            <span class="st-mm-btn-label">Set as Override</span>
          </button>
          <button type="button" class="st-mm-tool-btn st-mm-compact-label${materialState.showGenerator ? ' is-active' : ''}" id="st-mm-gen-toggle" title="Material Generator" aria-label="Material Generator" aria-pressed="${materialState.showGenerator ? 'true' : 'false'}">
            <img src="/studio-icons/material/Material_Variant.png" alt="" width="14" height="14" />
            <span class="st-mm-btn-label">Generator</span>
          </button>
        </div>
        <span class="st-mm-toolbar-sep" aria-hidden="true"></span>
        <div class="st-mm-search-wrap">
          <img class="st-mm-search-ico" src="/studio-icons/shared_search.png" alt="" width="12" height="12" draggable="false" />
          <input type="text" class="st-mm-search-input" id="st-mm-search" placeholder="Search Materials" value="${escapeHtml(materialState.search)}" aria-label="Search Materials" />
          ${materialState.search ? '<button type="button" class="st-mm-search-clear" id="st-mm-search-clear" title="Clear search" aria-label="Clear search"><img src="/studio-icons/shared_close.png" alt="" width="10" height="10" draggable="false" /></button>' : ''}
        </div>
        <span class="st-mm-toolbar-sep" aria-hidden="true"></span>
        <div class="st-mm-toolbar-group">
          <div class="st-mm-view-toggle" role="group" aria-label="View mode">
            <button type="button" class="st-mm-tool-btn st-mm-icon-btn${materialState.viewMode === 'grid' ? ' is-active' : ''}" id="st-mm-view-grid" title="Grid View" aria-label="Grid View" aria-pressed="${materialState.viewMode === 'grid' ? 'true' : 'false'}">
              <img src="${gridIcon}" alt="" width="14" height="14" />
            </button>
            <button type="button" class="st-mm-tool-btn st-mm-icon-btn${materialState.viewMode === 'list' ? ' is-active' : ''}" id="st-mm-view-list" title="List View" aria-label="List View" aria-pressed="${materialState.viewMode === 'list' ? 'true' : 'false'}">
              <img src="${listIcon}" alt="" width="14" height="14" />
            </button>
          </div>
          <label class="st-mm-size-control" title="Tile Size (${materialState.tileSize}px)">
            <input type="range" id="st-mm-tile-size" min="48" max="144" step="4" value="${materialState.tileSize}" aria-label="Tile Size" />
            <span class="st-mm-size-val">${materialState.tileSize}px</span>
          </label>
          <button type="button" class="st-mm-tool-btn st-mm-compact-label${!materialState.detailsCollapsed ? ' is-active' : ''}" id="st-mm-details-toggle" title="${materialState.detailsCollapsed ? 'Show Material Details' : 'Hide Material Details'}" aria-label="Toggle Material Details" aria-pressed="${!materialState.detailsCollapsed ? 'true' : 'false'}">
            <img src="/studio-icons/material/Edit.png" alt="" width="14" height="14" />
            <span class="st-mm-btn-label">Details</span>
          </button>
        </div>
      </div>
      <div class="st-mm-body">
        ${
          materialState.sidebarCollapsed
            ? ''
            : `<nav class="st-mm-sidebar" aria-label="Material categories">
                <button type="button" class="st-mm-tree-row${materialState.category === 'All' ? ' is-active' : ''}" data-mm-cat="All">
                  <span class="st-mm-twisty-spacer"></span>
                  <img src="/studio-icons/material/All.png" alt="" width="14" height="14" class="st-mm-tree-ico" />
                  <span class="st-mm-tree-label">All</span>
                  <span class="st-mm-tree-count">${allItems.length}</span>
                </button>
                <div class="st-mm-tree-group">
                  <div class="st-mm-tree-row${materialState.category === 'Materials' ? ' is-active' : ''}">
                    <button type="button" class="st-mm-twisty-btn" id="st-mm-mat-expand" aria-label="Toggle Materials categories">
                      <img src="${materialState.materialsExpanded ? twistyExpanded : twistyCollapsed}" alt="" width="10" height="10" />
                    </button>
                    <button type="button" class="st-mm-tree-row-inner" data-mm-cat="Materials">
                      <img src="/studio-icons/material/Material_Manager.png" alt="" width="14" height="14" class="st-mm-tree-ico" />
                      <span class="st-mm-tree-label">Materials</span>
                      <span class="st-mm-tree-count">${ROBLOX_MATERIALS.length}</span>
                    </button>
                  </div>
                  ${
                    materialState.materialsExpanded
                      ? `<div class="st-mm-tree-children">
                          ${MM_TREE_CATEGORIES.map(
                            (cat) => `
                              <button type="button" class="st-mm-tree-row is-child${materialState.category === cat ? ' is-active' : ''}" data-mm-cat="${cat}">
                                <span class="st-mm-tree-label">${cat}</span>
                                <span class="st-mm-tree-count">${categoryCounts.get(cat) ?? 0}</span>
                              </button>
                            `,
                          ).join('')}
                        </div>`
                      : ''
                  }
                </div>
                <button type="button" class="st-mm-tree-row${materialState.category === 'Overrides' ? ' is-active' : ''}" data-mm-cat="Overrides">
                  <span class="st-mm-twisty-spacer"></span>
                  <img src="${fillIcon}" alt="" width="14" height="14" class="st-mm-tree-ico" />
                  <span class="st-mm-tree-label">Overrides</span>
                  <span class="st-mm-tree-count">${overrideCount}</span>
                </button>
                <button type="button" class="st-mm-tree-row${materialState.category === 'Custom Variants' ? ' is-active' : ''}" data-mm-cat="Custom Variants">
                  <span class="st-mm-twisty-spacer"></span>
                  <img src="/studio-icons/material/Material_Variant.png" alt="" width="14" height="14" class="st-mm-tree-ico" />
                  <span class="st-mm-tree-label">Custom Variants</span>
                  <span class="st-mm-tree-count">${variantCount}</span>
                </button>
              </nav>`
        }
        <div class="st-mm-main">
          ${
            filtered.length === 0
              ? '<div class="st-mm-empty">No matching materials.</div>'
              : materialState.viewMode === 'grid'
                ? `<div class="st-mm-grid" style="grid-template-columns:repeat(auto-fill,minmax(${materialState.tileSize}px,1fr))">
                    ${filtered
                      .map((item) => {
                        const imgUrl = renderMaterialPreviewDataUrl(item.entry, { size: Math.max(48, Math.min(128, spherePx)) });
                        const isSel = item.id === activeItem?.id;
                        return `<button type="button" class="st-mm-tile${isSel ? ' is-active' : ''}" data-mm-pick="${escapeHtml(item.id)}" title="${escapeHtml(item.name)} (${escapeHtml(item.baseMaterial)})" aria-pressed="${isSel ? 'true' : 'false'}">
                          <span class="st-mm-sphere-wrap" style="width:${spherePx}px;height:${spherePx}px">
                            <img class="st-mm-sphere-img" src="${imgUrl}" alt="${escapeHtml(item.name)}" width="${spherePx}" height="${spherePx}" draggable="false" />
                            ${item.isOverridden ? '<img class="st-mm-badge" src="/studio-icons/material/Material_Variant.png" alt="Override" title="Active Override" width="14" height="14" />' : ''}
                          </span>
                          <span class="st-mm-label">${escapeHtml(item.name)}</span>
                        </button>`;
                      })
                      .join('')}
                  </div>`
                : `<table class="st-mm-list">
                    <thead>
                      <tr>
                        <th>Name</th>
                        <th>BaseMaterial</th>
                        <th>Status</th>
                      </tr>
                    </thead>
                    <tbody>
                      ${filtered
                        .map((item) => {
                          const isSel = item.id === activeItem?.id;
                          const thumb = renderMaterialPreviewDataUrl(item.entry, { size: 40 });
                          const status = item.isOverridden ? 'Override' : item.isVariant ? 'Variant' : 'Built-in';
                          return `<tr class="st-mm-list-row${isSel ? ' is-active' : ''}" data-mm-pick="${escapeHtml(item.id)}">
                            <td class="st-mm-list-name">
                              <img src="${thumb}" alt="" width="20" height="20" class="st-mm-list-thumb" />
                              <span>${escapeHtml(item.name)}</span>
                            </td>
                            <td>${escapeHtml(item.baseMaterial)}</td>
                            <td><span class="st-mm-status-pill${item.isOverridden ? ' is-override' : item.isVariant ? ' is-variant' : ''}">${status}</span></td>
                          </tr>`;
                        })
                        .join('')}
                    </tbody>
                  </table>`
          }
        </div>
        <aside class="st-mm-inspector" aria-label="Material Details">
          <div class="st-mm-insp-header">
            <span class="st-mm-insp-title">${materialState.showGenerator ? 'Material Generator' : 'Material Details'}</span>
            <div class="st-mm-insp-header-right">
              ${
                materialState.showGenerator
                  ? '<button type="button" class="st-mm-link-btn" id="st-mm-insp-back">Details</button>'
                  : `<span class="st-mm-insp-kind">${activeItem?.isVariant ? 'MaterialVariant' : 'Material'}</span>`
              }
              <button type="button" class="st-mm-insp-close" id="st-mm-insp-close" title="Collapse Material Details" aria-label="Collapse Material Details">
                <img src="/studio-icons/shared_close.png" alt="" width="10" height="10" draggable="false" />
              </button>
            </div>
          </div>
          ${
            materialState.showGenerator
              ? `<div class="st-mm-insp-body">
                  <div class="st-mm-field">
                    <label for="st-mm-prompt">Prompt</label>
                    <input type="text" class="st-mm-input" id="st-mm-prompt" placeholder="Describe material..." value="${escapeHtml(materialState.prompt)}" />
                  </div>
                  <div class="st-mm-field">
                    <label for="st-mm-seed">Seed</label>
                    <input type="number" class="st-mm-input" id="st-mm-seed" value="${materialState.seed}" />
                  </div>
                  <div class="st-mm-gen-actions">
                    <button type="button" class="st-mm-btn is-primary" id="st-mm-gen">Generate</button>
                    <button type="button" class="st-mm-btn" id="st-mm-gen-apply">Generate &amp; Apply</button>
                  </div>
                  ${
                    materialState.previewDataUrl
                      ? `<div class="st-mm-gen-preview">
                          <img src="${materialState.previewDataUrl}" alt="Generated material texture" width="128" height="128" />
                          <div class="st-mm-gen-meta">Base: ${escapeHtml(activeBase)} | Seed: ${materialState.seed}</div>
                        </div>`
                      : '<div class="st-mm-gen-empty">Enter a prompt and seed, then generate a seamless procedural texture.</div>'
                  }
                  <button type="button" class="st-mm-btn" id="st-mm-variant">Create MaterialVariant</button>
                </div>`
              : `<div class="st-mm-insp-body">
                  <div class="st-mm-preview-stage" title="Drag to rotate preview">
                    <canvas id="st-mm-preview-canvas" width="160" height="160"></canvas>
                    <div class="st-mm-shape-bar" role="group" aria-label="Preview shape">
                      <button type="button" class="st-mm-shape-btn${materialState.previewShape === 'sphere' ? ' is-active' : ''}" data-mm-shape="sphere">Sphere</button>
                      <button type="button" class="st-mm-shape-btn${materialState.previewShape === 'cube' ? ' is-active' : ''}" data-mm-shape="cube">Cube</button>
                      <button type="button" class="st-mm-shape-btn${materialState.previewShape === 'cylinder' ? ' is-active' : ''}" data-mm-shape="cylinder">Cylinder</button>
                    </div>
                  </div>
                  <div class="st-mm-section">
                    <div class="st-mm-section-title">General</div>
                    <div class="st-mm-prop-row">
                      <label for="st-mm-prop-name">Name</label>
                      <input type="text" class="st-mm-input" id="st-mm-prop-name" value="${escapeHtml(activeName)}" />
                    </div>
                    <div class="st-mm-prop-row">
                      <label for="st-mm-prop-base">BaseMaterial</label>
                      <select class="st-mm-select" id="st-mm-prop-base">
                        ${ROBLOX_MATERIALS.map(
                          (m) => `<option value="${escapeHtml(m.name)}"${m.name === activeBase ? ' selected' : ''}>${escapeHtml(m.name)}</option>`,
                        ).join('')}
                      </select>
                    </div>
                    <div class="st-mm-prop-row">
                      <label for="st-mm-prop-pattern">MaterialPattern</label>
                      <select class="st-mm-select" id="st-mm-prop-pattern">
                        <option value="Regular"${activePattern === 'Regular' ? ' selected' : ''}>Regular</option>
                        <option value="Organic"${activePattern === 'Organic' ? ' selected' : ''}>Organic</option>
                      </select>
                    </div>
                    <div class="st-mm-prop-row">
                      <label for="st-mm-prop-studs">StudsPerTile</label>
                      <input type="number" class="st-mm-input" id="st-mm-prop-studs" min="0.5" max="100" step="0.5" value="${activeStuds}" />
                    </div>
                  </div>
                  <div class="st-mm-section">
                    <div class="st-mm-section-title">Texture Maps</div>
                    ${mapSlots
                      .map(
                        (slot) => `<div class="st-mm-map-row">
                          <img class="st-mm-map-thumb" src="${slot.value ? escapeHtml(slot.value) : texNoneIcon}" alt="${slot.label}" width="26" height="26" />
                          <div class="st-mm-map-info">
                            <span class="st-mm-map-label">${slot.label}</span>
                            <div class="st-mm-map-controls">
                              <input type="text" class="st-mm-input st-mm-map-input" data-mm-map="${slot.key}" value="${escapeHtml(slot.value)}" placeholder="rbxassetid://..." />
                              <label class="st-mm-mini-btn" title="Browse ${slot.label}">...<input type="file" accept="image/*" data-mm-map-file="${slot.key}" hidden /></label>
                              ${slot.value ? `<button type="button" class="st-mm-mini-btn" data-mm-map-clear="${slot.key}" title="Clear ${slot.label}">x</button>` : ''}
                            </div>
                          </div>
                        </div>`,
                      )
                      .join('')}
                  </div>
                  <div class="st-mm-section">
                    <div class="st-mm-section-title">PhysicalProperties</div>
                    <div class="st-mm-prop-row">
                      <label for="st-mm-phys-density">Density</label>
                      <input type="number" class="st-mm-input" id="st-mm-phys-density" min="0.01" max="100" step="0.05" value="${activeDensity}" />
                    </div>
                    <div class="st-mm-prop-row">
                      <label for="st-mm-phys-friction">Friction</label>
                      <input type="number" class="st-mm-input" id="st-mm-phys-friction" min="0" max="2" step="0.05" value="${activeFriction}" />
                    </div>
                    <div class="st-mm-prop-row">
                      <label for="st-mm-phys-elasticity">Elasticity</label>
                      <input type="number" class="st-mm-input" id="st-mm-phys-elasticity" min="0" max="1" step="0.05" value="${activeElasticity}" />
                    </div>
                  </div>
                  <div class="st-mm-section">
                    <label class="st-mm-check-row">
                      <input type="checkbox" id="st-mm-prop-override"${activeIsOverride ? ' checked' : ''} />
                      <span>Set as Override</span>
                    </label>
                  </div>
                  <div class="st-mm-insp-actions">
                    <button type="button" class="st-mm-btn is-primary" id="st-mm-insp-apply">Apply to Selected Parts</button>
                    <button type="button" class="st-mm-btn" id="st-mm-insp-create">${activeItem?.isVariant ? 'Duplicate Variant' : 'Create MaterialVariant'}</button>
                    ${
                      activeItem?.isVariant
                        ? `<button type="button" class="st-mm-btn is-danger" id="st-mm-insp-delete">
                            <img src="/studio-icons/material/Delete.png" alt="" width="12" height="12" />
                            <span>Delete</span>
                          </button>`
                        : ''
                    }
                  </div>
                </div>`
          }
        </aside>
      </div>
    </div>
  `;

  // Attach resize observer for short bottom-docked layout adjustments
  const mmRootEl = container.querySelector<HTMLElement>('.st-mm-root');
  if (mmRootEl) attachMaterialResizeObserver(mmRootEl);

  // Render live interactive 3D preview canvas
  const previewCanvas = container.querySelector<HTMLCanvasElement>('#st-mm-preview-canvas');
  const redrawPreview = () => {
    if (!previewCanvas || !activeItem) return;
    renderMaterialPreviewToCanvas(previewCanvas, activeItem.entry, {
      size: 160,
      shape: materialState.previewShape,
      yaw: materialState.previewYaw,
      pitch: materialState.previewPitch,
      tileScale: Math.max(0.6, Math.min(4, 16 / Math.max(2, activeStuds))),
    });
  };
  redrawPreview();

  if (previewCanvas) {
    let dragging = false;
    let lastX = 0;
    let lastY = 0;
    previewCanvas.addEventListener('pointerdown', (ev) => {
      dragging = true;
      lastX = ev.clientX;
      lastY = ev.clientY;
      previewCanvas.setPointerCapture(ev.pointerId);
    });
    previewCanvas.addEventListener('pointermove', (ev) => {
      if (!dragging) return;
      const dx = ev.clientX - lastX;
      const dy = ev.clientY - lastY;
      lastX = ev.clientX;
      lastY = ev.clientY;
      materialState.previewYaw += dx * 0.02;
      materialState.previewPitch = Math.max(-1.2, Math.min(1.2, materialState.previewPitch + dy * 0.02));
      redrawPreview();
    });
    const endDrag = () => { dragging = false; };
    previewCanvas.addEventListener('pointerup', endDrag);
    previewCanvas.addEventListener('pointercancel', endDrag);
  }

  const createVariant = (customName?: string, customDataUrl?: string, customColor?: [number, number, number]) => {
    if (ctx.isPlayMode?.()) {
      log(ctx, 'Material Manager: cannot create MaterialVariant during Play mode.');
      return;
    }
    materialState.variantCount += 1;
    const baseMat = activeItem?.baseMaterial || 'Plastic';
    const vName = (customName || `${baseMat}_Variant_${materialState.variantCount}`).trim();
    const variant: MaterialVariantRecord = {
      id: `variant_${materialState.variantCount}_${Date.now()}`,
      name: vName,
      baseMaterial: baseMat,
      materialPattern: materialState.draftPattern,
      studsPerTile: materialState.draftStudsPerTile,
      colorMap: customDataUrl || materialState.draftColorMap,
      metalnessMap: materialState.draftMetalnessMap,
      normalMap: materialState.draftNormalMap,
      roughnessMap: materialState.draftRoughnessMap,
      density: materialState.draftDensity,
      friction: materialState.draftFriction,
      elasticity: materialState.draftElasticity,
      isOverride: false,
      customColor,
    };
    materialState.variants.unshift(variant);
    materialState.selectedId = variant.id;
    syncDraftFromItem({
      id: variant.id,
      name: variant.name,
      baseMaterial: variant.baseMaterial,
      category: findBaseMaterial(variant.baseMaterial).category,
      entry: findBaseMaterial(variant.baseMaterial),
      isVariant: true,
      variant,
      isOverridden: false,
    });
    ctx.dispatchEvent(EV.INSERT_OBJECT, 0, 'MaterialVariant');
    if (variant.colorMap && ctx.applyCustomMaterialTexture) {
      ctx.applyCustomMaterialTexture(
        variant.name,
        variant.colorMap,
        variant.customColor || findBaseMaterial(variant.baseMaterial).color,
        variant.baseMaterial,
      );
    }
    renderMaterialManagerView(container, ctx);
  };

  const applyActiveMaterial = () => {
    const selId = ctx.getState()?.selectedId ?? 0;
    const matName = activeItem?.baseMaterial || 'Plastic';
    const color = activeItem?.entry.color;
    if (activeItem?.isVariant && activeItem.variant?.colorMap && ctx.applyCustomMaterialTexture) {
      ctx.applyCustomMaterialTexture(activeItem.variant.name, activeItem.variant.colorMap, activeItem.entry.color, matName);
    } else if (ctx.applyMaterial) {
      ctx.applyMaterial(matName, color);
    } else if (selId > 0) {
      ctx.dispatchEvent(EV.SET_PART_MATERIAL, selId, matName);
      if (color) ctx.dispatchEvent(EV.SET_PART_COLOR, selId, rgbToHex(color));
    }
  };

  const toggleOverride = () => {
    if (!activeItem) return;
    if (activeItem.isVariant && activeItem.variant) {
      const currently = materialState.overrides.get(activeItem.baseMaterial) === activeItem.id;
      if (currently) {
        materialState.overrides.delete(activeItem.baseMaterial);
        activeItem.variant.isOverride = false;
      } else {
        for (const v of materialState.variants) {
          if (v.baseMaterial === activeItem.baseMaterial) v.isOverride = false;
        }
        activeItem.variant.isOverride = true;
        materialState.overrides.set(activeItem.baseMaterial, activeItem.id);
      }
    } else {
      if (materialState.overrides.has(activeItem.baseMaterial)) {
        materialState.overrides.delete(activeItem.baseMaterial);
      } else {
        materialState.overrides.set(activeItem.baseMaterial, activeItem.id);
      }
    }
    renderMaterialManagerView(container, ctx);
  };

  // Toolbar bindings
  container.querySelector('#st-mm-sidebar-toggle')?.addEventListener('click', () => {
    materialState.sidebarCollapsed = !materialState.sidebarCollapsed;
    renderMaterialManagerView(container, ctx);
  });
  container.querySelector('#st-mm-create-top')?.addEventListener('click', () => createVariant());
  container.querySelector('#st-mm-apply')?.addEventListener('click', applyActiveMaterial);
  container.querySelector('#st-mm-override-toggle')?.addEventListener('click', toggleOverride);
  container.querySelector('#st-mm-gen-toggle')?.addEventListener('click', () => {
    materialState.showGenerator = !materialState.showGenerator;
    if (materialState.showGenerator) {
      materialState.detailsCollapsed = false;
      materialState.detailsUserOpened = true;
    }
    renderMaterialManagerView(container, ctx);
  });
  container.querySelector('#st-mm-details-toggle')?.addEventListener('click', () => {
    materialState.detailsCollapsed = !materialState.detailsCollapsed;
    materialState.detailsUserOpened = !materialState.detailsCollapsed;
    renderMaterialManagerView(container, ctx);
  });
  container.querySelector('#st-mm-insp-close')?.addEventListener('click', () => {
    materialState.detailsCollapsed = true;
    materialState.detailsUserOpened = false;
    renderMaterialManagerView(container, ctx);
  });
  container.querySelector('#st-mm-insp-back')?.addEventListener('click', () => {
    materialState.showGenerator = false;
    renderMaterialManagerView(container, ctx);
  });

  const searchEl = container.querySelector<HTMLInputElement>('#st-mm-search');
  searchEl?.addEventListener('input', () => {
    materialState.search = searchEl.value;
    renderMaterialManagerView(container, ctx);
    const next = container.querySelector<HTMLInputElement>('#st-mm-search');
    if (next) {
      next.focus();
      next.setSelectionRange(next.value.length, next.value.length);
    }
  });
  container.querySelector('#st-mm-search-clear')?.addEventListener('click', () => {
    materialState.search = '';
    renderMaterialManagerView(container, ctx);
  });

  container.querySelector('#st-mm-view-grid')?.addEventListener('click', () => {
    materialState.viewMode = 'grid';
    renderMaterialManagerView(container, ctx);
  });
  container.querySelector('#st-mm-view-list')?.addEventListener('click', () => {
    materialState.viewMode = 'list';
    renderMaterialManagerView(container, ctx);
  });

  const tileSlider = container.querySelector<HTMLInputElement>('#st-mm-tile-size');
  tileSlider?.addEventListener('input', () => {
    materialState.tileSize = Number(tileSlider.value) || 72;
    const valEl = container.querySelector('.st-mm-size-val');
    if (valEl) valEl.textContent = `${materialState.tileSize}px`;
    const grid = container.querySelector<HTMLElement>('.st-mm-grid');
    if (grid) {
      grid.style.gridTemplateColumns = `repeat(auto-fill,minmax(${materialState.tileSize}px,1fr))`;
    }
    const px = Math.max(40, Math.min(120, materialState.tileSize - 16));
    container.querySelectorAll<HTMLElement>('.st-mm-sphere-wrap').forEach((wrap) => {
      wrap.style.width = `${px}px`;
      wrap.style.height = `${px}px`;
    });
    container.querySelectorAll<HTMLImageElement>('.st-mm-sphere-img').forEach((img) => {
      img.width = px;
      img.height = px;
    });
  });

  // Category tree bindings
  container.querySelector('#st-mm-mat-expand')?.addEventListener('click', (ev) => {
    ev.stopPropagation();
    materialState.materialsExpanded = !materialState.materialsExpanded;
    renderMaterialManagerView(container, ctx);
  });
  container.querySelectorAll<HTMLElement>('[data-mm-cat]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const next = btn.dataset.mmCat as MmFilterNode;
      if (next) {
        materialState.category = next;
        renderMaterialManagerView(container, ctx);
      }
    });
  });

  // Item pick bindings (grid tiles and list rows)
  container.querySelectorAll<HTMLElement>('[data-mm-pick]').forEach((el) => {
    el.addEventListener('click', () => {
      const id = el.dataset.mmPick || 'Plastic';
      materialState.selectedId = id;
      const found = allItems.find((i) => i.id === id);
      if (found) syncDraftFromItem(found);
      if (mmRootEl && mmRootEl.clientWidth > 0 && mmRootEl.clientWidth <= 600) {
        materialState.detailsCollapsed = false;
        materialState.detailsUserOpened = true;
      }
      renderMaterialManagerView(container, ctx);
    });
    el.addEventListener('contextmenu', (ev) => {
      const id = el.dataset.mmPick || 'Plastic';
      const found = allItems.find((i) => i.id === id);
      if (!found) return;
      materialState.selectedId = id;
      syncDraftFromItem(found);
      openMaterialContextMenu(ev, {
        name: found.name,
        isVariant: found.isVariant,
        isOverridden: found.isOverridden,
        dark,
        callbacks: {
          onApply: () => {
            applyActiveMaterial();
            renderMaterialManagerView(container, ctx);
          },
          onToggleOverride: () => toggleOverride(),
          onCreateVariant: () => createVariant(),
          onCopyName: () => {
            copyTextToClipboard(found.name);
            log(ctx, `Copied material name: ${found.name}`);
          },
          onRename: found.isVariant
            ? () => {
                renderMaterialManagerView(container, ctx);
                const nameInp = container.querySelector<HTMLInputElement>('#st-mm-prop-name');
                if (nameInp) {
                  nameInp.focus();
                  nameInp.select();
                }
              }
            : undefined,
          onDelete: found.isVariant
            ? () => {
                const idx = materialState.variants.findIndex((v) => v.id === found.id);
                if (idx >= 0) {
                  materialState.variants.splice(idx, 1);
                  if (materialState.overrides.get(found.baseMaterial) === found.id) {
                    materialState.overrides.delete(found.baseMaterial);
                  }
                  materialState.selectedId = found.baseMaterial;
                  renderMaterialManagerView(container, ctx);
                }
              }
            : undefined,
        },
      });
    });
  });

  bindViewContextMenu(container.querySelector<HTMLElement>('.st-mm-root'), (ev) => {
    const target = ev.target as HTMLElement | null;
    if (target?.closest('[data-mm-pick]')) return;
    ev.preventDefault();
  });

  // Inspector bindings
  container.querySelectorAll<HTMLButtonElement>('[data-mm-shape]').forEach((btn) => {
    btn.addEventListener('click', () => {
      materialState.previewShape = (btn.dataset.mmShape as MaterialPreviewShape) || 'sphere';
      renderMaterialManagerView(container, ctx);
    });
  });
  container.querySelector<HTMLInputElement>('#st-mm-prop-name')?.addEventListener('change', (ev) => {
    const val = (ev.target as HTMLInputElement).value.trim();
    materialState.draftName = val;
    if (activeItem?.variant && val) {
      activeItem.variant.name = val;
      renderMaterialManagerView(container, ctx);
    }
  });
  container.querySelector<HTMLSelectElement>('#st-mm-prop-base')?.addEventListener('change', (ev) => {
    const val = (ev.target as HTMLSelectElement).value;
    if (activeItem?.variant) {
      activeItem.variant.baseMaterial = val;
    } else {
      materialState.selectedId = val;
    }
    renderMaterialManagerView(container, ctx);
  });
  container.querySelector<HTMLSelectElement>('#st-mm-prop-pattern')?.addEventListener('change', (ev) => {
    const val = ((ev.target as HTMLSelectElement).value as 'Regular' | 'Organic') || 'Regular';
    materialState.draftPattern = val;
    if (activeItem?.variant) activeItem.variant.materialPattern = val;
  });
  container.querySelector<HTMLInputElement>('#st-mm-prop-studs')?.addEventListener('change', (ev) => {
    const val = Math.max(0.5, Number((ev.target as HTMLInputElement).value) || 10);
    materialState.draftStudsPerTile = val;
    if (activeItem?.variant) activeItem.variant.studsPerTile = val;
    redrawPreview();
  });
  container.querySelector<HTMLInputElement>('#st-mm-phys-density')?.addEventListener('change', (ev) => {
    const val = Math.max(0.01, Number((ev.target as HTMLInputElement).value) || 0.7);
    materialState.draftDensity = val;
    if (activeItem?.variant) activeItem.variant.density = val;
  });
  container.querySelector<HTMLInputElement>('#st-mm-phys-friction')?.addEventListener('change', (ev) => {
    const val = Math.max(0, Math.min(2, Number((ev.target as HTMLInputElement).value) || 0.3));
    materialState.draftFriction = val;
    if (activeItem?.variant) activeItem.variant.friction = val;
  });
  container.querySelector<HTMLInputElement>('#st-mm-phys-elasticity')?.addEventListener('change', (ev) => {
    const val = Math.max(0, Math.min(1, Number((ev.target as HTMLInputElement).value) || 0.5));
    materialState.draftElasticity = val;
    if (activeItem?.variant) activeItem.variant.elasticity = val;
  });

  const setMapSlot = (key: 'colorMap' | 'metalnessMap' | 'normalMap' | 'roughnessMap', value: string) => {
    if (key === 'colorMap') materialState.draftColorMap = value;
    if (key === 'metalnessMap') materialState.draftMetalnessMap = value;
    if (key === 'normalMap') materialState.draftNormalMap = value;
    if (key === 'roughnessMap') materialState.draftRoughnessMap = value;
    if (activeItem?.variant) activeItem.variant[key] = value;
  };
  container.querySelectorAll<HTMLInputElement>('[data-mm-map]').forEach((inp) => {
    inp.addEventListener('change', () => {
      const key = inp.dataset.mmMap as 'colorMap' | 'metalnessMap' | 'normalMap' | 'roughnessMap';
      setMapSlot(key, inp.value.trim());
      renderMaterialManagerView(container, ctx);
    });
  });
  container.querySelectorAll<HTMLInputElement>('[data-mm-map-file]').forEach((inp) => {
    inp.addEventListener('change', () => {
      const key = inp.dataset.mmMapFile as 'colorMap' | 'metalnessMap' | 'normalMap' | 'roughnessMap';
      const file = inp.files?.[0];
      if (!file) return;
      const reader = new FileReader();
      reader.onload = () => {
        if (typeof reader.result === 'string') {
          setMapSlot(key, reader.result);
          renderMaterialManagerView(container, ctx);
        }
      };
      reader.readAsDataURL(file);
    });
  });
  container.querySelectorAll<HTMLButtonElement>('[data-mm-map-clear]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const key = btn.dataset.mmMapClear as 'colorMap' | 'metalnessMap' | 'normalMap' | 'roughnessMap';
      setMapSlot(key, '');
      renderMaterialManagerView(container, ctx);
    });
  });

  container.querySelector('#st-mm-prop-override')?.addEventListener('change', toggleOverride);
  container.querySelector('#st-mm-insp-apply')?.addEventListener('click', applyActiveMaterial);
  container.querySelector('#st-mm-insp-create')?.addEventListener('click', () => createVariant());
  container.querySelector('#st-mm-insp-delete')?.addEventListener('click', () => {
    if (!activeItem?.isVariant) return;
    materialState.variants = materialState.variants.filter((v) => v.id !== activeItem.id);
    if (materialState.overrides.get(activeItem.baseMaterial) === activeItem.id) {
      materialState.overrides.delete(activeItem.baseMaterial);
    }
    materialState.selectedId = activeItem.baseMaterial;
    renderMaterialManagerView(container, ctx);
  });

  // Generator bindings
  const promptEl = container.querySelector<HTMLInputElement>('#st-mm-prompt');
  const seedEl = container.querySelector<HTMLInputElement>('#st-mm-seed');
  const runGenerate = () => {
    materialState.prompt = (promptEl?.value || materialState.prompt || 'stone').trim();
    materialState.seed = Number(seedEl?.value ?? materialState.seed) || 0;
    const res = generateProceduralMaterialTexture(materialState.prompt, materialState.seed);
    materialState.previewDataUrl = res.dataUrl;
    materialState.previewAvgColor = res.avgColor;
    if (res.baseMaterial) materialState.selectedId = res.baseMaterial;
    return res;
  };
  container.querySelector('#st-mm-gen')?.addEventListener('click', () => {
    runGenerate();
    renderMaterialManagerView(container, ctx);
  });
  container.querySelector('#st-mm-gen-apply')?.addEventListener('click', () => {
    const { dataUrl, avgColor, baseMaterial } = runGenerate();
    const variantName = `${materialState.prompt.replace(/\s+/g, '_')}_${materialState.seed}`;
    if (ctx.applyCustomMaterialTexture) {
      ctx.applyCustomMaterialTexture(variantName, dataUrl, avgColor, baseMaterial);
    } else if (ctx.applyMaterial) {
      ctx.applyMaterial(baseMaterial, avgColor);
    }
    renderMaterialManagerView(container, ctx);
  });
  container.querySelector('#st-mm-variant')?.addEventListener('click', () => {
    const variantName = `${materialState.prompt.replace(/\s+/g, '_')}_v${materialState.variantCount + 1}`;
    createVariant(variantName, materialState.previewDataUrl || undefined, materialState.previewAvgColor);
  });
}

let activeRecorder: StudioVideoRecorder | null = null;
let recorderTimerId: number | null = null;
let recorderHasBlob = false;

function formatDuration(ms: number): string {
  const totalSec = Math.max(0, Math.floor(ms / 1000));
  const min = Math.floor(totalSec / 60);
  const sec = totalSec % 60;
  return `${String(min).padStart(2, '0')}:${String(sec).padStart(2, '0')}`;
}

function stopRecorderTimer(): void {
  if (recorderTimerId !== null) {
    window.clearInterval(recorderTimerId);
    recorderTimerId = null;
  }
}

function resolveViewportCanvas(ctx: StudioViewContext): HTMLCanvasElement | null {
  return (
    ctx.getCanvas?.() ||
    (document.querySelector('#studio-viewport canvas') as HTMLCanvasElement | null) ||
    (document.querySelector('canvas') as HTMLCanvasElement | null)
  );
}

function renderVideoRecorderView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  runPluginCleanup(container);
  stopRecorderTimer();
  if (!activeRecorder) {
    activeRecorder = new StudioVideoRecorder(() => resolveViewportCanvas(ctx));
  }
  const st = activeRecorder.getStatus();
  const codecLabel = st.supported ? st.mimeType || 'video/webm' : 'unsupported';

  container.innerHTML = `
    <div class="st-util-row">
      <strong>Status</strong>
      <span id="st-vr-status">${escapeHtml(st.state)}</span>
    </div>
    <div class="st-util-row">
      <strong>Elapsed</strong>
      <code id="st-vr-timer">${formatDuration(st.elapsedMs)}</code>
    </div>
    <div class="st-util-row">
      <strong>Size</strong>
      <code id="st-vr-bytes">${(st.bytes / 1024).toFixed(1)} KB</code>
    </div>
    <div class="st-util-row">
      <strong>Codec</strong>
      <code id="st-vr-codec">${escapeHtml(codecLabel)}</code>
    </div>
    <div style="display:flex;gap:6px;flex-wrap:wrap;margin-top:8px">
      <button type="button" class="st-modal-btn" id="st-vr-start"${st.state === 'recording' || st.state === 'paused' || !st.supported ? ' disabled' : ''}>Start Recording</button>
      <button type="button" class="st-modal-btn" id="st-vr-pause"${st.state === 'recording' || st.state === 'paused' ? '' : ' disabled'}>${st.state === 'paused' ? 'Resume' : 'Pause'}</button>
      <button type="button" class="st-modal-btn" id="st-vr-stop"${st.state === 'recording' || st.state === 'paused' ? '' : ' disabled'}>Stop</button>
      <button type="button" class="st-modal-btn" id="st-vr-download"${recorderHasBlob ? '' : ' disabled'}>Download WebM</button>
    </div>
  `;

  const refreshLiveMetrics = () => {
    if (!activeRecorder || !container.isConnected) {
      stopRecorderTimer();
      return;
    }
    const cur = activeRecorder.getStatus();
    const timerEl = container.querySelector<HTMLElement>('#st-vr-timer');
    const bytesEl = container.querySelector<HTMLElement>('#st-vr-bytes');
    if (timerEl) timerEl.textContent = formatDuration(cur.elapsedMs);
    if (bytesEl) bytesEl.textContent = `${(cur.bytes / 1024).toFixed(1)} KB`;
  };

  if (st.state === 'recording') {
    recorderTimerId = window.setInterval(refreshLiveMetrics, 250);
  }
  pluginCleanupMap.set(container, () => {
    stopRecorderTimer();
  });

  container.querySelector('#st-vr-start')?.addEventListener('click', () => {
    activeRecorder = new StudioVideoRecorder(() => resolveViewportCanvas(ctx));
    const ok = activeRecorder.start();
    if (!ok) {
      log(ctx, 'Video Recorder: failed to start (no canvas or unsupported codec)');
      renderVideoRecorderView(container, ctx);
      return;
    }
    recorderHasBlob = false;
    renderVideoRecorderView(container, ctx);
  });

  container.querySelector('#st-vr-pause')?.addEventListener('click', () => {
    if (!activeRecorder) return;
    const cur = activeRecorder.getStatus();
    if (cur.state === 'recording') {
      activeRecorder.pause();
    } else if (cur.state === 'paused') {
      activeRecorder.resume();
    }
    renderVideoRecorderView(container, ctx);
  });

  container.querySelector('#st-vr-stop')?.addEventListener('click', async () => {
    if (!activeRecorder) return;
    stopRecorderTimer();
    const blob = await activeRecorder.stop();
    recorderHasBlob = Boolean(blob && blob.size > 0);
    renderVideoRecorderView(container, ctx);
  });

  container.querySelector('#st-vr-download')?.addEventListener('click', () => {
    if (!activeRecorder || !recorderHasBlob) return;
    activeRecorder.download(`roblox-studio-capture-${Date.now()}.webm`);
  });
}

interface ImportedMeshPayload {
  name: string;
  vertices: Float32Array;
  normals: Float32Array;
  vertexCount: number;
  triangleCount: number;
  bounds: { sx: number; sy: number; sz: number };
}

function renderMeshImporterView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  runPluginCleanup(container);
  const handle = renderAssetImporterDialog(container, {
    onImport: (result) => {
      for (const mesh of result.meshes) {
        if (ctx.importCustomMesh) {
          ctx.importCustomMesh(mesh);
        } else {
          ctx.dispatchEvent(EV.INSERT_OBJECT, 0, 'MeshPart');
        }
      }
      log(ctx, `Import 3D: imported ${result.meshes.length} mesh(es) from ${result.fileName}`);
    },
    onCancel: () => {
      runPluginCleanup(container);
      container.innerHTML = '';
    },
    onFileLoaded: (fileName, meshes) => {
      log(ctx, `Import 3D: loaded ${fileName} (${meshes.length} mesh(es))`);
    },
  });
  importerHandleMap.set(container, handle);
}

const R6_PART_NAMES = new Set(['Torso', 'Left Arm', 'Right Arm', 'Left Leg', 'Right Leg']);

function renderR15MigratorView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const explorer = ctx.getState()?.explorer || [];
  const r6Parts = explorer.filter((n) => R6_PART_NAMES.has(n.name));
  container.innerHTML = `
    <div class="st-util-row">
      <strong>Detected R6 Rig Parts</strong>
      <code>${r6Parts.length}</code>
    </div>
    ${
      r6Parts.length
        ? `<div style="font-size:11px;color:var(--st-muted);margin-bottom:8px">${r6Parts
            .map((p) => escapeHtml(p.name))
            .join(', ')}</div>`
        : '<div style="font-size:11px;color:var(--st-muted);margin-bottom:8px">No R6 rig parts (Torso, Left Arm, Right Arm, Left Leg, Right Leg) found in Explorer.</div>'
    }
    <button type="button" class="st-modal-btn" id="st-r15-convert" style="width:100%">Convert R6 to R15</button>
  `;

  container.querySelector('#st-r15-convert')?.addEventListener('click', () => {
    ctx.convertR6ToR15?.();
    renderR15MigratorView(container, ctx);
  });
}

const clothingFitState = {
  ox: 0,
  oy: 0,
  oz: 0,
  scale: 1.0,
  rot: 0,
};

function renderLayeredClothingEditorView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const sliderRow = (
    key: 'ox' | 'oy' | 'oz' | 'scale' | 'rot',
    label: string,
    min: number,
    max: number,
    step: number,
  ) => `
    <label style="display:flex;align-items:center;gap:6px;margin-bottom:5px;font-size:11px">
      <span style="min-width:60px">${label}</span>
      <input type="range" data-lc-key="${key}" min="${min}" max="${max}" step="${step}" value="${clothingFitState[key]}" style="flex:1" />
      <code data-lc-val="${key}" style="min-width:36px;text-align:right">${clothingFitState[key].toFixed(key === 'rot' ? 0 : 2)}</code>
    </label>
  `;
  container.innerHTML = `
    <div style="font-size:11px;color:var(--st-muted);margin-bottom:6px">Accessory Fitting Tool</div>
    ${sliderRow('ox', 'Offset X', -4, 4, 0.1)}
    ${sliderRow('oy', 'Offset Y', -4, 4, 0.1)}
    ${sliderRow('oz', 'Offset Z', -4, 4, 0.1)}
    ${sliderRow('scale', 'Scale', 0.5, 2.0, 0.05)}
    ${sliderRow('rot', 'Rotation', -180, 180, 1)}
    <button type="button" class="st-modal-btn" id="st-lc-apply" style="width:100%;margin-top:6px">Apply Fit</button>
  `;

  const applyFit = () => {
    if (ctx.applyClothingFit) {
      ctx.applyClothingFit({ ...clothingFitState });
    }
  };

  container.querySelectorAll<HTMLInputElement>('[data-lc-key]').forEach((input) => {
    input.addEventListener('input', () => {
      const key = input.dataset.lcKey as keyof typeof clothingFitState;
      if (!key) return;
      clothingFitState[key] = Number(input.value) || 0;
      const valEl = container.querySelector<HTMLElement>(`[data-lc-val="${key}"]`);
      if (valEl) valEl.textContent = clothingFitState[key].toFixed(key === 'rot' ? 0 : 2);
      applyFit();
    });
  });

  container.querySelector('#st-lc-apply')?.addEventListener('click', () => {
    applyFit();
  });
}

const teamCreateLog: Array<{ time: string; message: string }> = [
  { time: '00:00', message: 'Collaboration & Team Test panel ready.' },
];

function renderTeamCreateView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const st = ctx.getState();
  const user = st?.user || 'Creator';
  const info = ctx.getLiveRoomInfo?.();
  const roomId = String(info?.roomId || info?.teamTestRoomId || '').trim();
  const placeId = String(info?.placeId || '1818').trim();
  const origin = typeof window !== 'undefined' ? window.location.origin : '';
  const roomUrl = roomId
    ? `${origin}/studio/play?roomId=${encodeURIComponent(roomId)}&placeId=${encodeURIComponent(placeId)}`
    : `${origin}/studio/${encodeURIComponent(placeId)}`;
  const livePlayers = Array.isArray(info?.players) ? info!.players : [];

  container.innerHTML = `
    <div class="st-util-row"><strong>User</strong><span>${escapeHtml(user)}</span></div>
    <div class="st-util-row"><strong>Room ID</strong><span>${escapeHtml(roomId || 'None')}</span></div>
    <div class="st-util-row" style="gap:6px;align-items:center">
      <strong>Room URL</strong>
      <code style="font-size:10px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;max-width:150px" title="${escapeHtml(roomUrl)}">${escapeHtml(roomUrl)}</code>
      <button type="button" class="st-modal-btn" id="st-tc-copy" style="padding:2px 6px;font-size:10px">Copy</button>
    </div>
    <div style="display:flex;gap:6px;margin:8px 0">
      <button type="button" class="st-modal-btn" id="st-tc-start" style="flex:1">Start Team Test</button>
      <button type="button" class="st-modal-btn" id="st-tc-cleanup" style="flex:1">Cleanup Team Test</button>
    </div>
    <div style="font-size:11px;color:var(--st-muted);margin-bottom:4px">Connected Players (${livePlayers.length})</div>
    <div style="display:flex;flex-direction:column;gap:2px;max-height:70px;overflow:auto;font-size:11px;margin-bottom:6px">
      ${
        livePlayers.length > 0
          ? livePlayers
              .map(
                (p) =>
                  `<div class="st-util-row"><span>${escapeHtml(p.label)}</span><span style="color:var(--st-muted)">${p.accountId ? `ID ${p.accountId}` : 'Live'}</span></div>`,
              )
              .join('')
          : `<div class="st-util-row" style="color:var(--st-muted)"><span>No connected players</span></div>`
      }
    </div>
    <div style="font-size:11px;color:var(--st-muted);margin-bottom:4px">Session Log</div>
    <div style="display:flex;flex-direction:column;gap:3px;max-height:110px;overflow:auto;font-size:11px">
      ${teamCreateLog
        .map(
          (entry) =>
            `<div class="st-util-row"><span>${escapeHtml(entry.message)}</span><span style="color:var(--st-muted)">${escapeHtml(entry.time)}</span></div>`,
        )
        .join('')}
    </div>
  `;

  const pushLog = (message: string) => {
    const time = new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', second: '2-digit' });
    teamCreateLog.push({ time, message });
    renderTeamCreateView(container, ctx);
  };

  container.querySelector('#st-tc-copy')?.addEventListener('click', (ev) => {
    const btn = ev.currentTarget as HTMLButtonElement;
    copyTextToClipboard(roomUrl);
    const prev = btn.textContent;
    btn.textContent = 'Copied';
    window.setTimeout(() => {
      btn.textContent = prev;
    }, 1200);
  });

  container.querySelector('#st-tc-start')?.addEventListener('click', () => {
    if (ctx.startTeamTest) void ctx.startTeamTest();
    pushLog(`Started Team Test session for ${user}`);
  });

  container.querySelector('#st-tc-cleanup')?.addEventListener('click', () => {
    if (ctx.cleanupTeamTest) ctx.cleanupTeamTest();
    pushLog('Cleaned up Team Test session.');
  });
}

function renderDiagnosticsView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) {
    ctx.toggleUtilityDock?.('diagnostics');
    return;
  }
  const snap = ctx.getState();
  const parts = Array.isArray(snap?.parts) ? snap.parts : [];
  const explorer = Array.isArray(snap?.explorer) ? snap.explorer : [];
  const report = analyzeScene(parts, explorer);
  const { vizModes, annotations, audioGraph } = getRuntimeStores();
  const activeModes = vizModes.getActiveModes();
  const eqSamples = sampleEqResponse({ LowGain: 0, MidGain: 0, HighGain: 0 }, [100, 1000, 10000]);
  const distSamples = sampleDistanceAttenuationCurve(
    [
      { distance: 0, gain: 1 },
      { distance: 100, gain: 0 },
    ],
    [0, 25, 50, 75, 100],
    { mode: 'InverseTapered', minDistance: 10, maxDistance: 100 },
  );
  const compSamples = sampleCompressorCurve({ Threshold: -12, Ratio: 4 }, [-24, -12, 0]);
  const demoSheet = createStyleSheet({ id: 'studio-diag', name: 'StudioDiagnostics', rules: [] });
  const cssSample = toCssDeclarations(
    resolveGuiComputedStyle({ name: 'Diagnostics', className: 'Frame', properties: { BackgroundColor3: { r: 0.12, g: 0.14, b: 0.18 } } }, [demoSheet]).properties,
  );
  const memMb = (report.memoryEstimateBytes / (1024 * 1024)).toFixed(2);
  container.innerHTML = `<div class="st-util-pad">
    <div style="font-weight:600;margin-bottom:6px">Scene Analysis &amp; Diagnostics</div>
    <div class="st-util-row"><span>Parts / Anchored / Unanchored</span><code>${report.totalParts} / ${report.anchoredCount} / ${report.unanchoredCount}</code></div>
    <div class="st-util-row"><span>Estimated Triangles</span><code>${report.estimatedTriangles}</code></div>
    <div class="st-util-row"><span>Draw-Call Buckets</span><code>${report.drawCallBuckets.length}</code></div>
    <div class="st-util-row"><span>Estimated Memory</span><code>${memMb} MB</code></div>
    <div class="st-util-row"><span>Active Viz Modes</span><code>${activeModes.length}</code></div>
    <div class="st-util-row"><span>Annotations</span><code>${annotations.list({ includeResolved: true }).length}</code></div>
    <div class="st-util-row"><span>Audio Nodes / Curves</span><code>${audioGraph.getNodes().length} | EQ ${eqSamples.length} | Dist ${distSamples.length} | Comp ${compSamples.length}</code></div>
    <div class="st-util-row"><span>Styling Engine</span><code>${escapeHtml(cssSample || 'ready')}</code></div>
    ${
      report.warnings.length
        ? `<div style="margin-top:6px;display:flex;flex-direction:column;gap:4px">${report.warnings
            .map((w) => `<div class="st-util-row" style="font-size:11px"><span>${escapeHtml(w.message)}</span></div>`)
            .join('')}</div>`
        : '<div style="margin-top:6px;color:var(--st-muted);font-size:11px">No scene warnings detected.</div>'
    }
    <div style="margin-top:8px;display:flex;gap:4px;flex-wrap:wrap">
      ${['Wireframe', 'CollisionGeometry', 'PartHeatmap', 'AnchoredParts', 'ShadowCasters']
        .map((modeId) => {
          const on = activeModes.some((m) => m.id === modeId);
          return `<button type="button" class="st-modal-btn" data-viz-toggle="${modeId}" style="font-size:11px;${on ? 'border-color:var(--st-accent);' : ''}">${modeId}${on ? ' (On)' : ''}</button>`;
        })
        .join('')}
    </div>
  </div>`;
  container.querySelectorAll<HTMLButtonElement>('[data-viz-toggle]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const modeId = btn.dataset.vizToggle as Parameters<VisualizationModeManager['toggleMode']>[0];
      if (!modeId) return;
      const next = vizModes.toggleMode(modeId);
      log(ctx, `VisualizationMode ${modeId}: ${next ? 'enabled' : 'disabled'}`);
      renderDiagnosticsView(container, ctx);
    });
  });
}

function renderTagEditorView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) {
    ctx.toggleUtilityDock?.('tag_editor');
    return;
  }
  runPluginCleanup(container);
  const cleanup = renderTagEditorPluginView(container, toPluginEditorContext(ctx));
  pluginCleanupMap.set(container, cleanup);
}

/* ---- Style Editor, Audio Mixer, Viz Modes & Annotations, Find & Replace All ---- */

const styleEditorSheet = createStyleSheet({
  id: 'studio-style-editor-sheet',
  name: 'StudioStyleSheet',
  rules: [
    createStyleRule({
      id: 'rule-1',
      name: 'DefaultFrame',
      selector: 'Frame',
      priority: 0,
      properties: {
        BackgroundColor3: { r: 0.14, g: 0.16, b: 0.2 },
        BorderSizePixel: 0,
      },
    }),
    createStyleRule({
      id: 'rule-2',
      name: 'PrimaryButton',
      selector: 'TextButton.primary',
      priority: 1,
      properties: {
        BackgroundColor3: { r: 0.0, g: 0.48, b: 0.8 },
        TextColor3: { r: 1, g: 1, b: 1 },
      },
    }),
  ],
});

let styleEditorNextRuleId = 3;
const styleEditorPreviewState = {
  className: 'Frame',
  tags: '',
  selectorDraft: 'Frame.card',
  propKeyDraft: 'BackgroundColor3',
  propValDraft: '#2b303a',
};

function parseStylePropValue(raw: string): StylePropertyValue {
  const trimmed = raw.trim();
  if (/^#[0-9a-fA-F]{6}$/.test(trimmed)) {
    return {
      r: parseInt(trimmed.slice(1, 3), 16) / 255,
      g: parseInt(trimmed.slice(3, 5), 16) / 255,
      b: parseInt(trimmed.slice(5, 7), 16) / 255,
    };
  }
  if (trimmed === 'true') return true;
  if (trimmed === 'false') return false;
  if (trimmed !== '' && Number.isFinite(Number(trimmed))) return Number(trimmed);
  return trimmed;
}

function renderStyleEditorView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) {
    ctx.toggleUtilityDock?.('style_editor');
    return;
  }
  runPluginCleanup(container);
  const cleanup = renderStyleEditorPluginView(container, toPluginEditorContext(ctx));
  pluginCleanupMap.set(container, cleanup);
}

const audioMixerState = {
  lowGain: 2,
  midGain: -1,
  highGain: 3,
  threshold: -18,
  ratio: 4,
  makeupGain: 2,
  distMode: 'InverseTapered' as DistanceAttenuationMode,
  nextNodeIdx: 1,
};

function buildSvgPolyline(
  values: number[],
  width: number,
  height: number,
  minY: number,
  maxY: number,
): string {
  if (!values.length) return '';
  const spanY = Math.max(0.0001, maxY - minY);
  const padX = 6;
  const padY = 6;
  const plotW = Math.max(1, width - padX * 2);
  const plotH = Math.max(1, height - padY * 2);
  return values
    .map((v, i) => {
      const x = values.length === 1 ? padX : padX + (i / (values.length - 1)) * plotW;
      const t = Math.max(0, Math.min(1, (v - minY) / spanY));
      const y = padY + (1 - t) * plotH;
      return `${x.toFixed(1)},${y.toFixed(1)}`;
    })
    .join(' ');
}

function renderAudioMixerView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) {
    ctx.toggleUtilityDock?.('audio_mixer');
    return;
  }
  const { audioGraph } = getRuntimeStores();
  const nodes = audioGraph.getNodes();

  const eqFreqs: number[] = [];
  for (let i = 0; i < 24; i += 1) {
    eqFreqs.push(20 * Math.pow(1000, i / 23));
  }
  const eqValues = sampleEqResponse(
    {
      LowGain: audioMixerState.lowGain,
      MidGain: audioMixerState.midGain,
      HighGain: audioMixerState.highGain,
    },
    eqFreqs,
  );

  const compInputs: number[] = [];
  for (let db = -60; db <= 0; db += 3) compInputs.push(db);
  const compValues = sampleCompressorCurve(
    {
      Threshold: audioMixerState.threshold,
      Ratio: audioMixerState.ratio,
      MakeupGain: audioMixerState.makeupGain,
    },
    compInputs,
  );

  const distInputs: number[] = [];
  for (let d = 0; d <= 100; d += 5) distInputs.push(d);
  const distValues = sampleDistanceAttenuationCurve(
    [
      { distance: 0, gain: 1 },
      { distance: 20, gain: 0.7 },
      { distance: 60, gain: 0.2 },
      { distance: 100, gain: 0 },
    ],
    distInputs,
    { mode: audioMixerState.distMode, minDistance: 10, maxDistance: 100 },
  );

  const svgW = 240;
  const svgH = 64;
  const eqPts = buildSvgPolyline(eqValues, svgW, svgH, -24, 24);
  const compPts = buildSvgPolyline(compValues, svgW, svgH, -60, 12);
  const distPts = buildSvgPolyline(distValues, svgW, svgH, 0, 1);

  container.innerHTML = `<div class="st-util-pad">
    <div style="display:flex;align-items:center;justify-content:space-between;gap:6px;margin-bottom:6px">
      <strong>Audio Mixer (${nodes.length} nodes)</strong>
      <span style="display:flex;gap:4px">
        <select class="st-exp-filter" id="st-am-node-class" style="width:120px">
          <option value="AudioEqualizer">AudioEqualizer</option>
          <option value="AudioCompressor">AudioCompressor</option>
          <option value="AudioEmitter">AudioEmitter</option>
          <option value="AudioFader">AudioFader</option>
          <option value="AudioFilter">AudioFilter</option>
          <option value="AudioPlayer">AudioPlayer</option>
        </select>
        <button type="button" class="st-modal-btn" id="st-am-add-node">Add</button>
      </span>
    </div>
    <div style="display:flex;flex-direction:column;gap:3px;max-height:80px;overflow:auto;margin-bottom:8px">
      ${
        nodes.length
          ? nodes
              .map(
                (n) =>
                  `<div class="st-util-row" style="font-size:11px">
                    <span><strong>${escapeHtml(n.className)}</strong> <code>${escapeHtml(n.id)}</code></span>
                    <button type="button" class="st-modal-btn" data-am-del="${escapeHtml(n.id)}" style="font-size:10px">Remove</button>
                  </div>`,
              )
              .join('')
          : '<div style="font-size:11px;color:var(--st-muted)">No live audio nodes in graph. Add a node above to inspect it.</div>'
      }
    </div>
    <div style="font-size:11px;font-weight:600;margin-bottom:2px">EQ Frequency Response (20 Hz - 20 kHz, dB)</div>
    <svg width="100%" viewBox="0 0 ${svgW} ${svgH}" style="background:rgba(0,0,0,0.2);border:1px solid var(--st-border);margin-bottom:4px">
      <line x1="6" y1="${svgH / 2}" x2="${svgW - 6}" y2="${svgH / 2}" stroke="rgba(255,255,255,0.2)" stroke-dasharray="3,3" />
      <polyline fill="none" stroke="#4fc3f7" stroke-width="2" points="${eqPts}" />
    </svg>
    <div style="display:grid;grid-template-columns:repeat(3,1fr);gap:4px;font-size:10px;margin-bottom:8px">
      <label>Low ${audioMixerState.lowGain}dB<input type="range" id="st-am-low" min="-20" max="12" step="1" value="${audioMixerState.lowGain}" style="width:100%" /></label>
      <label>Mid ${audioMixerState.midGain}dB<input type="range" id="st-am-mid" min="-20" max="12" step="1" value="${audioMixerState.midGain}" style="width:100%" /></label>
      <label>High ${audioMixerState.highGain}dB<input type="range" id="st-am-high" min="-20" max="12" step="1" value="${audioMixerState.highGain}" style="width:100%" /></label>
    </div>
    <div style="font-size:11px;font-weight:600;margin-bottom:2px">Compressor Transfer (-60 dB to 0 dB)</div>
    <svg width="100%" viewBox="0 0 ${svgW} ${svgH}" style="background:rgba(0,0,0,0.2);border:1px solid var(--st-border);margin-bottom:4px">
      <polyline fill="none" stroke="#ffb74d" stroke-width="2" points="${compPts}" />
    </svg>
    <div style="display:grid;grid-template-columns:repeat(3,1fr);gap:4px;font-size:10px;margin-bottom:8px">
      <label>Thr ${audioMixerState.threshold}dB<input type="range" id="st-am-thr" min="-60" max="0" step="1" value="${audioMixerState.threshold}" style="width:100%" /></label>
      <label>Ratio ${audioMixerState.ratio}:1<input type="range" id="st-am-ratio" min="1" max="20" step="1" value="${audioMixerState.ratio}" style="width:100%" /></label>
      <label>Gain ${audioMixerState.makeupGain}dB<input type="range" id="st-am-makeup" min="-12" max="12" step="1" value="${audioMixerState.makeupGain}" style="width:100%" /></label>
    </div>
    <div style="display:flex;align-items:center;justify-content:space-between;font-size:11px;font-weight:600;margin-bottom:2px">
      <span>Distance Attenuation (0 - 100 studs)</span>
      <select class="st-exp-filter" id="st-am-dist-mode" style="font-size:10px;padding:1px 4px">
        ${(['InverseTapered', 'Linear', 'LinearSquared', 'Inverse', 'Custom'] as DistanceAttenuationMode[])
          .map(
            (m) =>
              `<option value="${m}"${audioMixerState.distMode === m ? ' selected' : ''}>${m}</option>`,
          )
          .join('')}
      </select>
    </div>
    <svg width="100%" viewBox="0 0 ${svgW} ${svgH}" style="background:rgba(0,0,0,0.2);border:1px solid var(--st-border)">
      <polyline fill="none" stroke="#81c784" stroke-width="2" points="${distPts}" />
    </svg>
  </div>`;

  container.querySelector('#st-am-add-node')?.addEventListener('click', () => {
    const cls = (container.querySelector<HTMLSelectElement>('#st-am-node-class')?.value ||
      'AudioEqualizer') as AudioApiNodeClass;
    const id = `${cls.toLowerCase()}-${audioMixerState.nextNodeIdx++}`;
    audioGraph.addNode(id, cls);
    log(ctx, `Added audio node ${cls} (${id})`);
    renderAudioMixerView(container, ctx);
  });
  container.querySelectorAll<HTMLButtonElement>('[data-am-del]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = btn.dataset.amDel || '';
      if (id && audioGraph.removeNode(id)) {
        log(ctx, `Removed audio node ${id}`);
        renderAudioMixerView(container, ctx);
      }
    });
  });

  const bindRange = (sel: string, apply: (v: number) => void) => {
    container.querySelector<HTMLInputElement>(sel)?.addEventListener('change', (ev) => {
      apply(Number((ev.target as HTMLInputElement).value));
      renderAudioMixerView(container, ctx);
    });
  };
  bindRange('#st-am-low', (v) => {
    audioMixerState.lowGain = v;
  });
  bindRange('#st-am-mid', (v) => {
    audioMixerState.midGain = v;
  });
  bindRange('#st-am-high', (v) => {
    audioMixerState.highGain = v;
  });
  bindRange('#st-am-thr', (v) => {
    audioMixerState.threshold = v;
  });
  bindRange('#st-am-ratio', (v) => {
    audioMixerState.ratio = v;
  });
  bindRange('#st-am-makeup', (v) => {
    audioMixerState.makeupGain = v;
  });
  container.querySelector<HTMLSelectElement>('#st-am-dist-mode')?.addEventListener('change', (ev) => {
    audioMixerState.distMode = (ev.target as HTMLSelectElement).value as DistanceAttenuationMode;
    renderAudioMixerView(container, ctx);
  });
}

const VIZ_MODE_BUTTONS: ReadonlyArray<
  | 'Wireframe'
  | 'CollisionGeometry'
  | 'PartHeatmap'
  | 'AnchoredParts'
  | 'NetworkOwnership'
  | 'LightInfluence'
  | 'ShadowCasters'
  | 'GUI'
  | 'PlaceAnnotations'
> = [
  'Wireframe',
  'CollisionGeometry',
  'PartHeatmap',
  'AnchoredParts',
  'NetworkOwnership',
  'LightInfluence',
  'ShadowCasters',
  'GUI',
  'PlaceAnnotations',
];

function renderVizModesView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) {
    ctx.toggleUtilityDock?.('viz_modes');
    return;
  }
  const { vizModes, annotations } = getRuntimeStores();
  const activeCount = vizModes.getActiveModes().length;
  const annList = annotations.list({ includeResolved: true });
  const author = ctx.getState()?.user || 'Creator';

  container.innerHTML = `<div class="st-util-pad">
    <div style="font-weight:600;margin-bottom:6px">Visualization Modes (${activeCount} active)</div>
    <div style="display:flex;flex-wrap:wrap;gap:4px;margin-bottom:10px">
      ${VIZ_MODE_BUTTONS.map((id) => {
        const active = vizModes.isModeActive(id);
        return `<button type="button" class="st-modal-btn" data-vm-toggle="${id}" style="font-size:11px;${active ? 'border-color:var(--st-accent);font-weight:600;' : ''}">${id}${active ? ' [On]' : ''}</button>`;
      }).join('')}
    </div>
    <div style="font-weight:600;margin-bottom:6px">Place Annotations (${annList.length})</div>
    <div style="display:grid;grid-template-columns:1fr 1fr;gap:4px;margin-bottom:4px">
      <input type="text" class="st-exp-filter" id="st-ann-title" placeholder="Annotation title" />
      <input type="text" class="st-exp-filter" id="st-ann-body" placeholder="Note body" />
    </div>
    <div style="display:flex;gap:4px;margin-bottom:8px">
      <input type="number" class="st-exp-filter" id="st-ann-x" value="0" style="width:52px" aria-label="X" />
      <input type="number" class="st-exp-filter" id="st-ann-y" value="4" style="width:52px" aria-label="Y" />
      <input type="number" class="st-exp-filter" id="st-ann-z" value="0" style="width:52px" aria-label="Z" />
      <button type="button" class="st-modal-btn" id="st-ann-create" style="flex:1">Create 3D Annotation</button>
    </div>
    <div style="display:flex;flex-direction:column;gap:4px;max-height:140px;overflow:auto">
      ${
        annList.length
          ? annList
              .map(
                (a) => `<div class="st-util-row" style="align-items:flex-start;gap:6px;${a.resolved ? 'opacity:0.6;' : ''}">
                  <div style="min-width:0;flex:1">
                    <div><strong>${escapeHtml(a.title || 'Untitled')}</strong> <code style="font-size:10px">(${a.position.map((v) => v.toFixed(1)).join(', ')})</code></div>
                    <div style="font-size:10px;color:var(--st-muted)">${escapeHtml(a.body)} - ${escapeHtml(a.author)}</div>
                  </div>
                  <span style="display:flex;gap:3px">
                    <button type="button" class="st-modal-btn" data-ann-resolve="${escapeHtml(a.id)}" data-ann-next="${a.resolved ? '0' : '1'}" style="font-size:10px">${a.resolved ? 'Reopen' : 'Resolve'}</button>
                    <button type="button" class="st-modal-btn" data-ann-delete="${escapeHtml(a.id)}" style="font-size:10px">Delete</button>
                  </span>
                </div>`,
              )
              .join('')
          : '<div style="font-size:11px;color:var(--st-muted)">No 3D annotations yet.</div>'
      }
    </div>
  </div>`;

  container.querySelectorAll<HTMLButtonElement>('[data-vm-toggle]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const modeId = btn.dataset.vmToggle as Parameters<VisualizationModeManager['toggleMode']>[0];
      if (!modeId) return;
      const next = vizModes.toggleMode(modeId);
      log(ctx, `VisualizationMode ${modeId}: ${next ? 'enabled' : 'disabled'}`);
      renderVizModesView(container, ctx);
    });
  });

  container.querySelector('#st-ann-create')?.addEventListener('click', () => {
    const title = (container.querySelector<HTMLInputElement>('#st-ann-title')?.value || '').trim();
    const body = (container.querySelector<HTMLInputElement>('#st-ann-body')?.value || '').trim();
    const x = Number(container.querySelector<HTMLInputElement>('#st-ann-x')?.value || 0);
    const y = Number(container.querySelector<HTMLInputElement>('#st-ann-y')?.value || 0);
    const z = Number(container.querySelector<HTMLInputElement>('#st-ann-z')?.value || 0);
    if (!title && !body) return;
    const created = annotations.createAnnotation({
      title: title || 'Annotation',
      body,
      author,
      position: [x, y, z],
      instanceId: ctx.getState()?.selectedId || undefined,
    });
    log(ctx, `Created annotation ${created.id} at (${x}, ${y}, ${z})`);
    renderVizModesView(container, ctx);
  });

  container.querySelectorAll<HTMLButtonElement>('[data-ann-resolve]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = btn.dataset.annResolve || '';
      const next = btn.dataset.annNext === '1';
      if (id && annotations.resolve(id, next)) {
        log(ctx, `Annotation ${id}: ${next ? 'resolved' : 'reopened'}`);
        renderVizModesView(container, ctx);
      }
    });
  });

  container.querySelectorAll<HTMLButtonElement>('[data-ann-delete]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = btn.dataset.annDelete || '';
      if (id && annotations.delete(id)) {
        log(ctx, `Deleted annotation ${id}`);
        renderVizModesView(container, ctx);
      }
    });
  });
}

const findReplaceState = {
  query: '',
  replacement: '',
  caseSensitive: false,
  wholeWord: false,
  regex: false,
  lastSummary: '',
  matchesByFile: {} as Record<string, number>,
};

function renderFindReplaceView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) {
    ctx.toggleUtilityDock?.('find_replace');
    return;
  }
  const tabs = ctx.getOpenScriptTabs?.() || [];
  const sourceMap: Record<string, string> = {};
  for (const t of tabs) {
    sourceMap[`${t.name}#${t.id}`] = t.source;
  }
  const preview = findReplaceState.query
    ? findAndReplaceAll(sourceMap, findReplaceState.query, findReplaceState.replacement, {
        caseSensitive: findReplaceState.caseSensitive,
        wholeWord: findReplaceState.wholeWord,
        regex: findReplaceState.regex,
      })
    : null;
  const rows = preview
    ? Object.entries(preview.matchesByFile).filter(([, count]) => count > 0)
    : [];

  container.innerHTML = `<div class="st-util-pad">
    <div style="font-weight:600;margin-bottom:6px">Find All / Replace All (${tabs.length} open scripts)</div>
    <div style="display:grid;grid-template-columns:1fr 1fr;gap:4px;margin-bottom:6px">
      <input type="text" class="st-exp-filter" id="st-fr-query" value="${escapeHtml(findReplaceState.query)}" placeholder="Find..." />
      <input type="text" class="st-exp-filter" id="st-fr-replace" value="${escapeHtml(findReplaceState.replacement)}" placeholder="Replace with..." />
    </div>
    <div style="display:flex;gap:8px;align-items:center;font-size:11px;margin-bottom:6px;flex-wrap:wrap">
      <label style="cursor:pointer"><input type="checkbox" id="st-fr-case"${findReplaceState.caseSensitive ? ' checked' : ''} /> Case</label>
      <label style="cursor:pointer"><input type="checkbox" id="st-fr-word"${findReplaceState.wholeWord ? ' checked' : ''} /> Whole word</label>
      <label style="cursor:pointer"><input type="checkbox" id="st-fr-regex"${findReplaceState.regex ? ' checked' : ''} /> Regex</label>
      <button type="button" class="st-modal-btn" id="st-fr-find">Find All</button>
      <button type="button" class="st-modal-btn" id="st-fr-apply"${preview && preview.totalMatches > 0 ? '' : ' disabled'}>Replace All</button>
    </div>
    ${
      findReplaceState.lastSummary
        ? `<div style="font-size:11px;color:var(--st-accent);margin-bottom:4px">${escapeHtml(findReplaceState.lastSummary)}</div>`
        : ''
    }
    <div style="font-size:11px;color:var(--st-muted);margin-bottom:4px">
      ${preview ? `Matches: ${preview.totalMatches} across ${preview.filesChanged} file(s)` : 'Enter a query to search open script tabs.'}
    </div>
    <div style="display:flex;flex-direction:column;gap:3px;max-height:110px;overflow:auto">
      ${rows
        .map(
          ([key, count]) =>
            `<div class="st-util-row" style="font-size:11px"><span>${escapeHtml(key)}</span><code>${count}</code></div>`,
        )
        .join('')}
    </div>
  </div>`;

  const syncInputs = () => {
    findReplaceState.query = container.querySelector<HTMLInputElement>('#st-fr-query')?.value || '';
    findReplaceState.replacement = container.querySelector<HTMLInputElement>('#st-fr-replace')?.value || '';
    findReplaceState.caseSensitive = Boolean(container.querySelector<HTMLInputElement>('#st-fr-case')?.checked);
    findReplaceState.wholeWord = Boolean(container.querySelector<HTMLInputElement>('#st-fr-word')?.checked);
    findReplaceState.regex = Boolean(container.querySelector<HTMLInputElement>('#st-fr-regex')?.checked);
  };

  container.querySelector('#st-fr-find')?.addEventListener('click', () => {
    syncInputs();
    findReplaceState.lastSummary = '';
    renderFindReplaceView(container, ctx);
  });

  container.querySelector('#st-fr-apply')?.addEventListener('click', () => {
    syncInputs();
    const res = findAndReplaceAll(sourceMap, findReplaceState.query, findReplaceState.replacement, {
      caseSensitive: findReplaceState.caseSensitive,
      wholeWord: findReplaceState.wholeWord,
      regex: findReplaceState.regex,
    });
    for (const t of tabs) {
      const key = `${t.name}#${t.id}`;
      if ((res.matchesByFile[key] || 0) > 0 && res.sources[key] !== undefined) {
        t.source = res.sources[key];
        t.dirty = true;
      }
    }
    findReplaceState.matchesByFile = res.matchesByFile;
    findReplaceState.lastSummary = `Replaced ${res.totalMatches} match(es) in ${res.filesChanged} file(s).`;
    log(ctx, findReplaceState.lastSummary);
    renderFindReplaceView(container, ctx);
  });
}

/* ---- Complete Roblox Studio 0.578 View Registry ---- */

export const STUDIO_VIEWS: StudioViewDescriptor[] = [
  {
    id: 'home',
    label: 'Home (Start Page)',
    realStudioLabel: 'Start Page (New / My Games / Recent / Archive)',
    host: 'start-screen',
    containerId: 'studio-start',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.dispatchEvent(EV.CLOSE_PLACE, 0),
    close: (_c, ctx) => ctx.dispatchEvent(EV.OPEN_TEMPLATE, 0),
    refresh: () => {},
  },
  {
    id: 'explorer',
    label: 'Explorer',
    realStudioLabel: 'Explorer',
    host: 'dock',
    containerId: 'st-dock-explorer',
    ribbonAction: 'toggleObjectExplorerDockAction',
    status: 'PRESENT',
    open: (_c, ctx) => {
      if (!ctx.getState()?.docks?.explorer) {
        ctx.dispatchEvent(EV.INVOKE_VERB, VERB.TOGGLE_EXPLORER);
      }
    },
    close: (_c, ctx) => {
      if (ctx.getState()?.docks?.explorer) {
        ctx.dispatchEvent(EV.INVOKE_VERB, VERB.TOGGLE_EXPLORER);
      }
    },
    refresh: () => {},
  },
  {
    id: 'properties',
    label: 'Properties',
    realStudioLabel: 'Properties',
    host: 'dock',
    containerId: 'st-dock-properties',
    ribbonAction: 'togglePropertiesDockAction',
    status: 'PRESENT',
    open: (_c, ctx) => {
      if (!ctx.getState()?.docks?.properties) {
        ctx.dispatchEvent(EV.INVOKE_VERB, VERB.TOGGLE_PROPERTIES);
      }
    },
    close: (_c, ctx) => {
      if (ctx.getState()?.docks?.properties) {
        ctx.dispatchEvent(EV.INVOKE_VERB, VERB.TOGGLE_PROPERTIES);
      }
    },
    refresh: () => {},
  },
  {
    id: 'toolbox',
    label: 'Toolbox',
    realStudioLabel: 'Toolbox',
    host: 'dock',
    containerId: 'st-dock-toolbox',
    ribbonAction: 'luaToolboxAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.toggleToolbox?.(true),
    close: (_c, ctx) => ctx.toggleToolbox?.(false),
    refresh: () => {},
  },
  {
    id: 'script_editor',
    label: 'Script Editor',
    realStudioLabel: 'Script Editor',
    host: 'document-tab',
    containerId: 'st-script-editor',
    status: 'PRESENT',
    notes: 'Present; broken when switching away from dirty tab or opening during Play (see tab audit).',
    open: (_c, ctx) => {
      const scripts = (ctx.getState()?.explorer || []).filter(
        (n) => n.className === 'Script' || n.className === 'LocalScript' || n.className === 'ModuleScript',
      );
      if (scripts[0]) ctx.openScriptTab?.(scripts[0]);
    },
    close: (container) => {
      if (container) container.hidden = true;
    },
    refresh: () => {},
  },
  {
    id: 'output',
    label: 'Output',
    realStudioLabel: 'Output',
    host: 'dock',
    containerId: 'st-dock-output',
    ribbonAction: 'toggleOutputWindowDockAction',
    status: 'PRESENT',
    open: (_c, ctx) => {
      if (!ctx.getState()?.docks?.output) {
        ctx.dispatchEvent(EV.INVOKE_VERB, VERB.TOGGLE_OUTPUT);
      }
    },
    close: (_c, ctx) => {
      if (ctx.getState()?.docks?.output) {
        ctx.dispatchEvent(EV.INVOKE_VERB, VERB.TOGGLE_OUTPUT);
      }
    },
    refresh: () => {},
  },
  {
    id: 'command_bar',
    label: 'Command Bar',
    realStudioLabel: 'Command Bar',
    host: 'dock',
    containerId: 'st-cmdbar',
    ribbonAction: 'viewCommandBarAction',
    status: 'PRESENT',
    open: (_c, ctx) => {
      if (!ctx.getState()?.docks?.commandBar) {
        ctx.dispatchEvent(EV.INVOKE_VERB, VERB.TOGGLE_COMMAND_BAR);
      }
    },
    close: (_c, ctx) => {
      if (ctx.getState()?.docks?.commandBar) {
        ctx.dispatchEvent(EV.INVOKE_VERB, VERB.TOGGLE_COMMAND_BAR);
      }
    },
    refresh: () => {},
  },
  {
    id: 'plugins',
    label: 'Manage Plugins',
    realStudioLabel: 'Manage Plugins',
    host: 'modal',
    containerId: 'st-modal-layer',
    ribbonAction: 'managePluginsAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.dispatchEvent(EV.SET_MODAL, 0, 'manage_plugins'),
    close: (_c, ctx) => ctx.dispatchEvent(EV.SET_MODAL, 0, ''),
    refresh: () => {},
  },
  {
    id: 'asset_manager',
    label: 'Asset Manager',
    realStudioLabel: 'Asset Manager',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleAssetManagerDockAction',
    status: 'PRESENT',
    open: (c, ctx) => {
      ensureWave4Styles();
      ctx.toggleUtilityDock?.('asset_manager');
      if (c) {
        renderAssetManagerView(c, toStudioPluginContext(ctx));
        bindViewContextMenu(c, (ev) => {
          const target = ev.target as HTMLElement | null;
          const itemEl = target?.closest<HTMLElement>('.st-am-tile, .st-am-row');
          if (itemEl) {
            const label =
              itemEl.querySelector('.st-am-tile-name, .st-am-row-name')?.textContent?.trim() ||
              itemEl.getAttribute('title') ||
              'Asset';
            const assetId = itemEl.dataset.assetId || itemEl.dataset.id || '';
            openViewContextMenu(ev, `${label} actions`, [
              {
                id: 'am-insert',
                label: 'Insert',
                icon: '/studio-icons/ribbon_insertobject_16.png',
                action: () => {
                  itemEl.dispatchEvent(new MouseEvent('dblclick', { bubbles: true }));
                  log(ctx, `Inserted asset: ${label}`);
                },
              },
              {
                id: 'am-insert-loc',
                label: 'Insert With Location',
                icon: '/studio-icons/ribbon_insertobject_16.png',
                action: () => {
                  itemEl.dispatchEvent(new MouseEvent('dblclick', { bubbles: true }));
                  log(ctx, `Inserted asset with location: ${label}`);
                },
              },
              { id: 'sep-1', label: '', icon: null, separator: true },
              {
                id: 'am-copy-id',
                label: 'Copy ID to Clipboard',
                icon: '/studio-icons/ribbon_copy_16.png',
                action: () => {
                  const value = assetId || label;
                  copyTextToClipboard(value);
                  log(ctx, `Copied asset ID: ${value}`);
                },
              },
              {
                id: 'am-rename',
                label: 'Rename',
                icon: '/studio-icons/material/Edit.png',
                shortcut: 'F2',
                action: () => log(ctx, `Rename requested for asset: ${label}`),
              },
              { id: 'sep-2', label: '', icon: null, separator: true },
              {
                id: 'am-remove',
                label: 'Remove From Game',
                icon: '/studio-icons/ctx_delete.png',
                shortcut: 'Del',
                action: () => log(ctx, `Remove requested for asset: ${label}`),
              },
            ]);
            return;
          }
          openViewContextMenu(ev, 'Asset Manager actions', [
            {
              id: 'am-import',
              label: 'Import',
              icon: '/studio-icons/ribbon_import_16.png',
              action: () => {
                const importBtn = c.querySelector<HTMLButtonElement>('[data-am-import], button[title*="Import"]');
                if (importBtn) importBtn.click();
                else log(ctx, 'Opened Asset Manager import');
              },
            },
            {
              id: 'am-refresh',
              label: 'Refresh',
              icon: '/studio-icons/ctx_refresh.png',
              shortcut: 'F5',
              action: () => renderAssetManagerView(c, toStudioPluginContext(ctx)),
            },
          ]);
        });
      }
    },
    close: (c, ctx) => {
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
      ctx.toggleUtilityDock?.(null);
    },
    refresh: (c, ctx) => {
      if (c) renderAssetManagerView(c, toStudioPluginContext(ctx));
    },
  },
  {
    id: 'game_settings',
    label: 'Game Settings',
    realStudioLabel: 'Game Settings',
    host: 'modal',
    containerId: 'st-modal-layer',
    ribbonAction: 'luaGameSettingsAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.dispatchEvent(EV.SET_MODAL, 0, 'game_settings'),
    close: (_c, ctx) => ctx.dispatchEvent(EV.SET_MODAL, 0, ''),
    refresh: () => {},
  },
  {
    id: 'publishing',
    label: 'Publish to Roblox',
    realStudioLabel: 'Publish to Roblox',
    host: 'modal',
    containerId: 'st-modal-layer',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.dispatchEvent(EV.SET_MODAL, 0, 'publish_to_roblox'),
    close: (_c, ctx) => ctx.dispatchEvent(EV.SET_MODAL, 0, ''),
    refresh: () => {},
  },
  {
    id: 'script_analysis',
    label: 'Script Analysis',
    realStudioLabel: 'Script Analysis',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleScriptAnalysisDockAction',
    status: 'PRESENT',
    open: (c, ctx) => {
      ensureWave4Styles();
      ctx.toggleUtilityDock?.('script_analysis');
      bindViewContextMenu(c, (ev) => {
        const target = ev.target as HTMLElement | null;
        const row = target?.closest<HTMLElement>('.st-util-row, tr, [data-sa-row]');
        const rowText = row?.textContent?.trim() || '';
        openViewContextMenu(ev, 'Script Analysis actions', [
          {
            id: 'sa-goto',
            label: 'Go To Line',
            icon: '/studio-icons/ctx_gotoline.png',
            disabled: !row,
            action: () => {
              row?.click();
              log(ctx, 'Navigated to script analysis diagnostic line');
            },
          },
          {
            id: 'sa-copy',
            label: 'Copy Error',
            icon: '/studio-icons/ribbon_copy_16.png',
            disabled: !rowText,
            action: () => {
              copyTextToClipboard(rowText);
              log(ctx, 'Copied Script Analysis error to clipboard');
            },
          },
        ]);
      });
    },
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {
      ensureWave4Styles();
    },
  },
  {
    id: 'object_browser',
    label: 'Object Browser',
    realStudioLabel: 'Object Browser',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'objectBrowserAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.toggleUtilityDock?.('object_browser'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
  },
  {
    id: 'find_replace',
    label: 'Find All / Replace',
    realStudioLabel: 'Find All / Replace All',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleFindReplaceWidgetAction',
    status: 'PRESENT',
    open: (c, ctx) => {
      ctx.toggleUtilityDock?.('find_replace');
      if (c) renderFindReplaceView(c, ctx);
    },
    close: (c, ctx) => {
      if (c) c.innerHTML = '';
      ctx.toggleUtilityDock?.(null);
    },
    refresh: (c, ctx) => renderFindReplaceView(c, ctx),
  },
  {
    id: 'diagnostics',
    label: 'Diagnostics',
    realStudioLabel: 'Diagnostics',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleDiagnosticsDockAction',
    status: 'PRESENT',
    open: (c, ctx) => {
      ctx.toggleUtilityDock?.('diagnostics');
      renderDiagnosticsView(c, ctx);
    },
    close: (c, ctx) => {
      if (c) c.innerHTML = '';
      ctx.toggleUtilityDock?.(null);
    },
    refresh: (c, ctx) => renderDiagnosticsView(c, ctx),
  },
  {
    id: 'task_scheduler',
    label: 'Task Scheduler',
    realStudioLabel: 'Task Scheduler',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleTaskSchedulerDockAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.toggleUtilityDock?.('task_scheduler'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
  },
  {
    id: 'script_performance',
    label: 'Script Performance',
    realStudioLabel: 'Script Performance',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleScriptPerformanceDockAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.toggleUtilityDock?.('script_performance'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
  },
  {
    id: 'tag_editor',
    label: 'Tag Editor',
    realStudioLabel: 'Tag Editor',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleTagEditorDockAction',
    status: 'PRESENT',
    open: (c, ctx) => {
      ctx.toggleUtilityDock?.('tag_editor');
      renderTagEditorView(c, ctx);
    },
    close: (c, ctx) => {
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
      ctx.toggleUtilityDock?.(null);
    },
    refresh: (c, ctx) => renderTagEditorView(c, ctx),
  },
  {
    id: 'code_snippets',
    label: 'Code Snippets',
    realStudioLabel: 'Code Snippets',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleCodeSnippetsDockAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.toggleUtilityDock?.('code_snippets'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
  },
  {
    id: 'global_wind',
    label: 'Global Wind',
    realStudioLabel: 'Global Wind',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleGlobalWindControlDockAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.toggleUtilityDock?.('global_wind'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
  },
  {
    id: 'call_stack',
    label: 'Call Stack',
    realStudioLabel: 'Call Stack',
    host: 'debugger-dock',
    containerId: 'st-dock-debugger',
    ribbonAction: 'callStackDockWidgetActionV2',
    status: 'PRESENT',
    open: (_c, ctx) => {
      ensureWave4Styles();
      ctx.toggleDebuggerDock?.('callstack');
    },
    close: (_c, ctx) => ctx.toggleDebuggerDock?.(),
    refresh: () => {},
  },
  {
    id: 'watch',
    label: 'Watch',
    realStudioLabel: 'Watch',
    host: 'debugger-dock',
    containerId: 'st-dock-debugger',
    ribbonAction: 'watchDockWidgetActionV2',
    status: 'PRESENT',
    open: (c, ctx) => {
      ensureWave4Styles();
      ctx.toggleDebuggerDock?.('watch');
      bindViewContextMenu(c, (ev) => {
        const target = ev.target as HTMLElement | null;
        const row = target?.closest<HTMLElement>('.st-util-row, tr, [data-watch-row]');
        const rowText = row?.textContent?.trim() || '';
        openViewContextMenu(ev, 'Watch actions', [
          {
            id: 'dbg-watch-copy',
            label: 'Copy',
            icon: '/studio-icons/ribbon_copy_16.png',
            shortcut: 'Ctrl+C',
            disabled: !rowText,
            action: () => {
              copyTextToClipboard(rowText);
              log(ctx, 'Copied watch expression');
            },
          },
          { id: 'sep-1', label: '', icon: null, separator: true },
          {
            id: 'dbg-watch-add',
            label: 'Add Watch',
            icon: '/studio-icons/ribbon_insertobject_16.png',
            action: () => log(ctx, 'Add watch expression requested'),
          },
          {
            id: 'dbg-watch-delete',
            label: 'Delete Watch',
            icon: '/studio-icons/ctx_delete.png',
            disabled: !row,
            action: () => log(ctx, 'Deleted watch expression'),
          },
          { id: 'sep-2', label: '', icon: null, separator: true },
          {
            id: 'dbg-watch-clear',
            label: 'Delete All',
            icon: '/studio-icons/ctx_clear.png',
            action: () => log(ctx, 'Cleared all watch expressions'),
          },
        ]);
      });
    },
    close: (_c, ctx) => ctx.toggleDebuggerDock?.(),
    refresh: () => {},
  },
  {
    id: 'breakpoints',
    label: 'Breakpoints',
    realStudioLabel: 'Breakpoints',
    host: 'debugger-dock',
    containerId: 'st-dock-debugger',
    ribbonAction: 'breakpointsDockWidgetActionV2',
    status: 'PRESENT',
    open: (c, ctx) => {
      ensureWave4Styles();
      ctx.toggleDebuggerDock?.('breakpoints');
      bindViewContextMenu(c, (ev) => {
        const target = ev.target as HTMLElement | null;
        const row = target?.closest<HTMLElement>('.st-util-row, tr, [data-bp-row]');
        openViewContextMenu(ev, 'Breakpoints actions', [
          {
            id: 'dbg-bp-goto',
            label: 'Go To Script',
            icon: '/studio-icons/ctx_gotoline.png',
            disabled: !row,
            action: () => {
              row?.click();
              log(ctx, 'Navigated to breakpoint script location');
            },
          },
          {
            id: 'dbg-bp-edit',
            label: 'Edit Breakpoint',
            icon: '/studio-icons/material/Edit.png',
            disabled: !row,
            action: () => log(ctx, 'Edit breakpoint requested'),
          },
          {
            id: 'dbg-bp-toggle',
            label: 'Enable / Disable Breakpoint',
            icon: '/studio-icons/ctx_breakpoint.png',
            disabled: !row,
            action: () => log(ctx, 'Toggled breakpoint enabled state'),
          },
          {
            id: 'dbg-bp-delete',
            label: 'Delete Breakpoint',
            icon: '/studio-icons/ctx_delete.png',
            disabled: !row,
            action: () => log(ctx, 'Deleted breakpoint'),
          },
          { id: 'sep-1', label: '', icon: null, separator: true },
          {
            id: 'dbg-clear-bps',
            label: 'Delete All Breakpoints',
            icon: '/studio-icons/ctx_clear.png',
            action: () => {
              ctx.dispatchEvent(EV.LOG_OUTPUT, 0, 'Cleared all breakpoints');
              log(ctx, 'Cleared all breakpoints');
            },
          },
        ]);
      });
    },
    close: (_c, ctx) => ctx.toggleDebuggerDock?.(),
    refresh: () => {},
  },
  {
    id: 'remote_debugger',
    label: 'Remote Debugger',
    realStudioLabel: 'Remote Debugger',
    host: 'debugger-dock',
    containerId: 'st-dock-debugger',
    ribbonAction: 'remoteDebugDockWidgetAction',
    status: 'PRESENT',
    open: (_c, ctx) => {
      ensureWave4Styles();
      ctx.toggleDebuggerDock?.('remote');
    },
    close: (_c, ctx) => ctx.toggleDebuggerDock?.(),
    refresh: () => {},
  },

  /* ---- Client-side utility views & capability-gated surfaces ---- */
  {
    id: 'script_recovery',
    label: 'Script Recovery',
    realStudioLabel: 'Script Recovery',
    host: 'utility-dock',
    containerId: 'st-view-script-recovery',
    ribbonAction: 'toggleScriptRecoveryDockAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'No uncommitted script recovery files found in localStorage.',
      populatedState: 'Lists auto-saved script snapshots with line counts, timestamps, and open/discard controls.',
      actions: [
        { id: 'snapshot', label: 'Snapshot Open Scripts', description: 'Persists all currently open script tabs to localStorage.' },
        { id: 'open', label: 'Open', description: 'Reopens the recovered script entry in the Script Editor.' },
        { id: 'discard', label: 'Discard', description: 'Removes the snapshot entry from localStorage.' },
      ],
    },
    notes: 'Local client-side implementation backed by localStorage (rbx-studio-script-recovery-v1).',
    open: (c, ctx) => renderScriptRecovery(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderScriptRecovery(c, ctx),
  },
  {
    id: 'drafts',
    label: 'Drafts',
    realStudioLabel: 'Drafts',
    host: 'utility-dock',
    containerId: 'st-view-drafts',
    ribbonAction: 'toggleDraftsDockAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'All scripts are committed. Edit a script to see drafts here.',
      populatedState: 'Lists dirty open script tabs with individual Open/Commit and Commit All actions.',
      actions: [
        { id: 'commit_all', label: 'Commit All', description: 'Saves every modified script tab via saveScriptTab.' },
        { id: 'open', label: 'Open', description: 'Focuses the modified script tab in the editor.' },
        { id: 'commit', label: 'Commit', description: 'Saves the selected script tab via saveScriptTab.' },
      ],
    },
    notes: 'Local client-side implementation driven by open script tab dirty state.',
    open: (c, ctx) => renderDrafts(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderDrafts(c, ctx),
  },
  {
    id: 'team_chat',
    label: 'Chat',
    realStudioLabel: 'Chat (Team Create Chat)',
    host: 'utility-dock',
    containerId: 'st-view-team-chat',
    ribbonAction: 'toggleChatDockAction',
    status: 'PRESENT',
    requiredCapability: 'team_create',
    gatedReason: 'Local session log works offline; multi-user message relay requires a Team Create server backend.',
    panel: {
      emptyState: 'Shows the initial local session ready message.',
      populatedState: 'Displays timestamped session notes with author labels and message composer.',
      actions: [
        {
          id: 'send',
          label: 'Send',
          description: 'Appends a timestamped message to the local session log.',
          requiresCapability: 'team_create',
        },
      ],
    },
    notes: 'Local session chat log; multi-user relay requires team_create backend.',
    open: (c, ctx) => renderTeamChat(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderTeamChat(c, ctx),
  },
  {
    id: 'internal_debugger',
    label: 'Internal Debugger',
    realStudioLabel: 'Internal Debugger',
    host: 'utility-dock',
    containerId: 'st-view-internal-debugger',
    ribbonAction: 'toggleStudioInternalDebuggerDockAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Displays default snapshot fields when no place state is loaded.',
      populatedState: 'Shows live place title, screen mode, selected instance ID, Explorer/part counts, simulation state, dirty flag, and open script tab count.',
      actions: [
        { id: 'refresh', label: 'Refresh Snapshot', description: 'Re-reads StudioViewStateSnapshot and updates key/value rows.' },
      ],
    },
    notes: 'Local client-side inspector backed by StudioViewStateSnapshot.',
    open: (c, ctx) => renderInternalDebugger(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderInternalDebugger(c, ctx),
  },
  {
    id: 'package_manager',
    label: 'Package Manager',
    realStudioLabel: 'Packages / Package Manager',
    host: 'utility-dock',
    containerId: 'st-view-package-manager',
    status: 'PRESENT',
    requiredCapability: 'cloud_packages',
    gatedReason: 'Inspecting and selecting local Models/Folders works client-side; remote package publishing and version sync require cloud_packages.',
    panel: {
      emptyState: 'No Models or Folders found in the DataModel.',
      populatedState: 'Lists Model and Folder instances with IDs and one-click selection in Explorer/Viewport.',
      actions: [
        { id: 'select', label: 'Select', description: 'Dispatches SELECT_INSTANCE for the chosen Model or Folder.' },
      ],
    },
    notes: 'Local DataModel Model/Folder browser; remote package versioning requires cloud_packages.',
    open: (c, ctx) => renderPackageManager(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderPackageManager(c, ctx),
  },
  {
    id: 'security',
    label: 'Security',
    realStudioLabel: 'Game Settings > Security',
    host: 'utility-dock',
    containerId: 'st-view-security',
    status: 'PRESENT',
    panel: {
      emptyState: 'Always displays the four security toggles with their current local boolean state.',
      populatedState: 'Toggles HTTP requests, Studio API access, third-party sales, and third-party teleports.',
      actions: [
        { id: 'toggle_flag', label: 'Toggle Security Flag', description: 'Dispatches TOGGLE_SETTING_OR_PLUGIN with key=value and logs the change.' },
      ],
    },
    notes: 'Local client-side security flags view dispatching EV.TOGGLE_SETTING_OR_PLUGIN.',
    open: (c, ctx) => renderSecurityView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderSecurityView(c, ctx),
  },
  {
    id: 'test_servers',
    label: 'Test Explorer / Servers',
    realStudioLabel: 'Clients and Servers',
    host: 'utility-dock',
    containerId: 'st-view-test-servers',
    ribbonAction: 'startServerAndPlayersAction',
    status: 'PRESENT',
    requiredCapability: 'multi_client_test',
    gatedReason: 'Local single-client Play/Cleanup works; spawning separate multi-client server and player processes requires multi_client_test.',
    panel: {
      emptyState: 'Shows Local Server status as Stopped with Start Local Play enabled.',
      populatedState: 'Shows Local Server status as Running with Cleanup enabled.',
      actions: [
        { id: 'start_local', label: 'Start Local Play', description: 'Dispatches INVOKE_VERB with VERB.PLAY_TOGGLE.' },
        { id: 'cleanup', label: 'Cleanup', description: 'Dispatches INVOKE_VERB with VERB.STOP_SIMULATION.' },
      ],
    },
    notes: 'Local single-client simulation control; multi-client spawning requires multi_client_test.',
    open: (c, ctx) => renderTestServersView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderTestServersView(c, ctx),
  },
  {
    id: 'avatar_setup',
    label: 'Avatar Setup',
    realStudioLabel: 'Avatar Setup / R15 Migrator',
    host: 'utility-dock',
    containerId: 'st-view-avatar-setup',
    ribbonAction: 'robloxClassicAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Defaults Avatar Rig Type selection to R15 when gameSettings.avatarType is unset.',
      populatedState: 'Highlights active rig type (R6, R15, or Player Choice) and provides Rig Builder modal access.',
      actions: [
        { id: 'set_avatar_type', label: 'Set Rig Type', description: 'Dispatches SET_GAME_SETTING with avatarType=R6|R15|PlayerChoice.' },
        { id: 'open_rig_builder', label: 'Open Rig Builder', description: 'Dispatches SET_MODAL for rig_builder.' },
      ],
    },
    notes: 'Local client-side avatar rig type selector and Rig Builder modal launcher.',
    open: (c, ctx) => renderAvatarSetupView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderAvatarSetupView(c, ctx),
  },
  {
    id: 'animation_editor',
    label: 'Animation Editor',
    realStudioLabel: 'Animation Editor',
    host: 'utility-dock',
    containerId: 'st-view-animation-editor',
    ribbonAction: 'animationEditorAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Shows Target #None and (no keyframes) when cleared.',
      populatedState: 'Shows selected instance ID and 30 FPS keyframe markers with Add Keyframe and Clear controls.',
      actions: [
        { id: 'add_keyframe', label: 'Add Keyframe', description: 'Appends a keyframe 15 frames after the previous marker and logs it.' },
        { id: 'clear_keyframes', label: 'Clear', description: 'Removes all keyframes from the local timeline.' },
      ],
    },
    notes: 'Local client-side 30 FPS keyframe timeline editor.',
    open: (c, ctx) => renderAnimationEditorView(c, ctx),
    close: (c) => {
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderAnimationEditorView(c, ctx),
  },
  {
    id: 'terrain_editor',
    label: 'Terrain Editor',
    realStudioLabel: 'Terrain Editor',
    host: 'left-dock' as any,
    containerId: 'st-view-terrain-editor',
    ribbonAction: 'toggleTerrainToolsDockAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Create, Region, and Edit tabs ready for voxel terrain generation and sculpting.',
      populatedState: 'Interactive terrain generator, biome toggles, region fill/clear, and brush controls.',
      actions: [
        { id: 'generate', label: 'Generate', description: 'Generates terrain with the selected seed, size, and biomes.' },
        { id: 'clear', label: 'Clear', description: 'Clears the active voxel terrain region.' },
        { id: 'brush', label: 'Activate Brush', description: 'Enables terrain sculpting brush via setTerrainBrush.' },
      ],
    },
    notes: 'Interactive Terrain Editor dock wired to ctx.terrainEngine and ctx.setTerrainBrush.',
    open: (c, ctx) => renderTerrainEditorView(c, ctx),
    close: (c, ctx) => {
      terrainState.brushActive = false;
      ctx.setTerrainBrush?.(null);
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderTerrainEditorView(c, ctx),
  },
  {
    id: 'material_manager',
    label: 'Material Manager',
    realStudioLabel: 'Material Manager',
    host: 'utility-dock',
    containerId: 'st-view-material-manager',
    ribbonAction: 'materialGeneratorAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Displays 36 Roblox material swatches with search and procedural texture generator.',
      populatedState: 'Filters materials, applies swatches to selection, and generates MaterialVariants.',
      actions: [
        { id: 'apply', label: 'Apply to Selection', description: 'Applies selected material to the active instance.' },
        { id: 'generate', label: 'Generate Texture', description: 'Generates a procedural texture preview from prompt and seed.' },
        { id: 'variant', label: 'Create MaterialVariant', description: 'Creates a MaterialVariant inside MaterialService.' },
      ],
    },
    notes: 'Interactive Material Manager & Generator backed by studio-material-manager.',
    open: (c, ctx) => renderMaterialManagerView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderMaterialManagerView(c, ctx),
  },
  {
    id: 'team_create',
    label: 'Team Create',
    realStudioLabel: 'Team Create',
    host: 'utility-dock',
    containerId: 'st-view-team-create',
    ribbonAction: 'toggleTeamCreateDockAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Shows current user, live room URL, Team Test controls, and session log.',
      populatedState: 'Logs Team Test start/cleanup events with timestamps and live room link.',
      actions: [
        { id: 'start_team_test', label: 'Start Team Test', description: 'Invokes ctx.startTeamTest().' },
        { id: 'cleanup_team_test', label: 'Cleanup Team Test', description: 'Invokes ctx.cleanupTeamTest().' },
      ],
    },
    notes: 'Interactive Collaboration and Team Test panel.',
    open: (c, ctx) => renderTeamCreateView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderTeamCreateView(c, ctx),
  },
  {
    id: 'video_recorder',
    label: 'Video Recorder',
    realStudioLabel: 'Video Recorder',
    host: 'utility-dock',
    containerId: 'st-view-video-recorder',
    ribbonAction: 'toggleVideoRecordAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Shows idle status, timer, byte counter, codec, and recording controls.',
      populatedState: 'Streams live elapsed time and captured WebM byte count with pause/stop/download.',
      actions: [
        { id: 'start', label: 'Start Recording', description: 'Starts capturing the viewport canvas with StudioVideoRecorder.' },
        { id: 'pause', label: 'Pause / Resume', description: 'Pauses or resumes active capture.' },
        { id: 'stop', label: 'Stop', description: 'Stops capture and prepares WebM download.' },
        { id: 'download', label: 'Download WebM', description: 'Downloads the recorded WebM file.' },
      ],
    },
    notes: 'Interactive Video Recorder backed by StudioVideoRecorder.',
    open: (c, ctx) => renderVideoRecorderView(c, ctx),
    close: (c) => {
      stopRecorderTimer();
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderVideoRecorderView(c, ctx),
  },
  {
    id: 'mesh_importer',
    label: 'Import 3D',
    realStudioLabel: 'Import 3D',
    host: 'utility-dock',
    containerId: 'st-view-mesh-importer',
    ribbonAction: 'meshImporterAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Prompts for a local .obj or .glb mesh file.',
      populatedState: 'Shows mesh name, vertex/triangle counts, bounding dimensions, and Workspace insert button.',
      actions: [
        { id: 'choose_file', label: 'Choose .obj / .glb File...', description: 'Opens the mesh file picker via openMeshFilePicker.' },
        { id: 'insert', label: 'Insert into Workspace', description: 'Inserts the loaded mesh via ctx.importCustomMesh.' },
      ],
    },
    notes: 'Interactive 3D Mesh Importer backed by studio-mesh-importer.',
    open: (c, ctx) => renderMeshImporterView(c, ctx),
    close: (c) => {
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderMeshImporterView(c, ctx),
  },
  {
    id: 'r15_migrator',
    label: 'R15 Migrator',
    realStudioLabel: 'R15 Migrator',
    host: 'utility-dock',
    containerId: 'st-view-r15-migrator',
    ribbonAction: 'r15migratorAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Scans Explorer for R6 rig parts (Torso, Left Arm, Right Arm, Left Leg, Right Leg).',
      populatedState: 'Displays detected R6 rig part count and runs conversion via ctx.convertR6ToR15.',
      actions: [
        { id: 'convert', label: 'Convert R6 to R15', description: 'Converts detected R6 rig parts into R15 layout.' },
      ],
    },
    notes: 'Interactive R6 to R15 migrator panel.',
    open: (c, ctx) => renderR15MigratorView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderR15MigratorView(c, ctx),
  },
  {
    id: 'layered_clothing_editor',
    label: 'Accessory Fitting Tool',
    realStudioLabel: 'Accessory Fitting Tool',
    host: 'utility-dock',
    containerId: 'st-view-layered-clothing-editor',
    ribbonAction: 'layeredClothingEditorAction',
    status: 'PRESENT',
    panel: {
      emptyState: 'Displays Offset X/Y/Z, Scale, and Rotation sliders.',
      populatedState: 'Applies live clothing fit transforms via ctx.applyClothingFit.',
      actions: [
        { id: 'apply_fit', label: 'Apply Fit', description: 'Dispatches current fit transform to ctx.applyClothingFit.' },
      ],
    },
    notes: 'Interactive Accessory Fitting Tool panel.',
    open: (c, ctx) => renderLayeredClothingEditorView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderLayeredClothingEditorView(c, ctx),
  },
  {
    id: 'style_editor',
    label: 'Style Editor',
    realStudioLabel: 'Style Editor',
    host: 'utility-dock',
    containerId: 'st-view-style-editor',
    status: 'PRESENT',
    panel: {
      emptyState: 'Shows default StyleSheet rules and computed CSS preview.',
      populatedState: 'Inspects, adds, and removes StyleRule selectors and previews resolved CSS declarations.',
      actions: [
        { id: 'add_rule', label: 'Add Rule', description: 'Appends a validated StyleRule to the active StyleSheet.' },
        { id: 'remove_rule', label: 'Remove', description: 'Removes the selected StyleRule from the StyleSheet.' },
        { id: 'preview_css', label: 'Preview', description: 'Resolves computed CSS declarations for the target ClassName and tags.' },
      ],
    },
    notes: 'Interactive StyleSheet and StyleRule editor backed by studio-styling.',
    open: (c, ctx) => renderStyleEditorView(c, ctx),
    close: (c) => {
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderStyleEditorView(c, ctx),
  },
  {
    id: 'audio_mixer',
    label: 'Audio Mixer',
    realStudioLabel: 'Audio Mixer & Curve Inspector',
    host: 'utility-dock',
    containerId: 'st-view-audio-mixer',
    status: 'PRESENT',
    panel: {
      emptyState: 'Shows live node controls and inline SVG EQ, Compressor, and Distance curves.',
      populatedState: 'Lists AudioApiGraph nodes and renders interactive frequency, transfer, and attenuation SVG curves.',
      actions: [
        { id: 'add_node', label: 'Add Audio Node', description: 'Adds an AudioApiGraph node of the chosen class.' },
        { id: 'remove_node', label: 'Remove', description: 'Removes a node from the AudioApiGraph.' },
      ],
    },
    notes: 'Interactive AudioApiGraph mixer and inline SVG curve inspector backed by studio-audio-api.',
    open: (c, ctx) => renderAudioMixerView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderAudioMixerView(c, ctx),
  },
  {
    id: 'viz_modes',
    label: 'Visualization Modes',
    realStudioLabel: 'Visualization Modes & Place Annotations',
    host: 'utility-dock',
    containerId: 'st-view-viz-modes',
    status: 'PRESENT',
    panel: {
      emptyState: 'Lists all 9 VisualizationMode toggles and empty annotation list.',
      populatedState: 'Toggles active VisualizationMode overlays and manages 3D PlaceAnnotations.',
      actions: [
        { id: 'toggle_mode', label: 'Toggle Mode', description: 'Toggles a VisualizationMode overlay on VisualizationModeManager.' },
        { id: 'create_annotation', label: 'Create 3D Annotation', description: 'Adds a PlaceAnnotation with title, body, and XYZ coordinates.' },
        { id: 'resolve_annotation', label: 'Resolve / Reopen', description: 'Toggles resolved state on a PlaceAnnotation.' },
        { id: 'delete_annotation', label: 'Delete', description: 'Deletes a PlaceAnnotation from AnnotationsStore.' },
      ],
    },
    notes: 'Interactive VisualizationMode toggles and 3D PlaceAnnotations backed by studio-viz-modes.',
    open: (c, ctx) => renderVizModesView(c, ctx),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => renderVizModesView(c, ctx),
  },
  {
    id: 'align_tool',
    label: 'Align Tool',
    realStudioLabel: 'Align Tool',
    host: 'utility-dock',
    containerId: 'st-view-align-tool',
    status: 'PRESENT',
    notes: '1:1 AlignmentTool.rbxm plugin renderer.',
    open: (c, ctx) => {
      if (!c) return;
      ensureWave4Styles();
      runPluginCleanup(c);
      const cleanup = renderAlignmentToolView(c, {
        onStatus: (msg) => log(ctx, msg),
      });
      bindViewContextMenu(c, (ev) => {
        ev.preventDefault();
      });
      pluginCleanupMap.set(c, cleanup);
    },
    close: (c) => {
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => {
      if (!c) return;
      runPluginCleanup(c);
      const cleanup = renderAlignmentToolView(c, {
        onStatus: (msg) => log(ctx, msg),
      });
      pluginCleanupMap.set(c, cleanup);
    },
  },
  {
    id: 'player_emulator',
    label: 'Player Emulator',
    realStudioLabel: 'Player Emulator',
    host: 'utility-dock',
    containerId: 'st-view-player-emulator',
    status: 'PRESENT',
    notes: '1:1 PlayerEmulator.rbxm plugin renderer.',
    open: (c, ctx) => {
      if (!c) return;
      ensureWave4Styles();
      runPluginCleanup(c);
      const cleanup = renderPlayerEmulatorView(c, {
        onChange: (state) => {
          ctx.dispatchEvent(EV.SET_GAME_SETTING, 0, `playerEmulatorLocale=${state.locale}`);
        },
      });
      pluginCleanupMap.set(c, cleanup);
    },
    close: (c) => {
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => {
      if (!c) return;
      runPluginCleanup(c);
      const cleanup = renderPlayerEmulatorView(c, {
        onChange: (state) => {
          ctx.dispatchEvent(EV.SET_GAME_SETTING, 0, `playerEmulatorLocale=${state.locale}`);
        },
      });
      pluginCleanupMap.set(c, cleanup);
    },
  },
  {
    id: 'audio_discovery',
    label: 'Audio Discovery',
    realStudioLabel: 'Audio Discovery',
    host: 'utility-dock',
    containerId: 'st-view-audio-discovery',
    status: 'PRESENT',
    notes: '1:1 AudioDiscovery.rbxm plugin renderer backed by AudioApiGraph.',
    open: (c, ctx) => {
      if (!c) return;
      ensureWave4Styles();
      runPluginCleanup(c);
      const cleanup = renderAudioDiscoveryView(c, toPluginEditorContext(ctx));
      pluginCleanupMap.set(c, cleanup);
    },
    close: (c) => {
      runPluginCleanup(c);
      if (c) c.innerHTML = '';
    },
    refresh: (c, ctx) => {
      if (!c) return;
      runPluginCleanup(c);
      const cleanup = renderAudioDiscoveryView(c, toPluginEditorContext(ctx));
      pluginCleanupMap.set(c, cleanup);
    },
  },
];

export class StudioViewRegistry {
  private readonly views = new Map<string, StudioViewDescriptor>();
  private readonly openIds = new Set<string>();
  private readonly ctx: StudioViewContext;
  private activeUtilityViewId: string | null = null;

  constructor(ctx: StudioViewContext, descriptors: StudioViewDescriptor[] = STUDIO_VIEWS) {
    this.ctx = ctx;
    for (const d of descriptors) {
      this.views.set(d.id, d);
    }
  }

  get(id: string): StudioViewDescriptor | undefined {
    return this.views.get(id);
  }

  list(): StudioViewDescriptor[] {
    return Array.from(this.views.values());
  }

  isOpen(id: string): boolean {
    return this.openIds.has(id);
  }

  private resolveContainer(desc: StudioViewDescriptor): HTMLElement | null {
    const direct = document.getElementById(desc.containerId);
    if (direct) return direct;
    // Fallback for utility-dock views when studio-wasm-ui.ts hasn't added dedicated child containers yet:
    if (desc.host === 'utility-dock') {
      const dock = document.getElementById('st-dock-utility');
      const title = document.getElementById('st-util-title');
      const body = document.getElementById('st-util-body');
      if (dock) dock.hidden = false;
      if (title) title.textContent = desc.label;
      return body;
    }
    return null;
  }

  open(id: string): boolean {
    const desc = this.views.get(id);
    if (!desc) return false;
    if (desc.host === 'utility-dock' && this.activeUtilityViewId && this.activeUtilityViewId !== id) {
      this.close(this.activeUtilityViewId);
    }
    const container = this.resolveContainer(desc);
    if (container && container.id === desc.containerId) {
      container.hidden = false;
    }
    desc.open(container, this.ctx);
    this.openIds.add(id);
    if (desc.host === 'utility-dock') {
      this.activeUtilityViewId = id;
    }
    return true;
  }

  close(id: string): boolean {
    const desc = this.views.get(id);
    if (!desc) return false;
    const container = document.getElementById(desc.containerId) ||
      (desc.host === 'utility-dock' ? document.getElementById('st-util-body') : null);
    desc.close(container, this.ctx);
    if (container && container.id === desc.containerId) {
      container.hidden = true;
    }
    if (desc.host === 'utility-dock' && this.activeUtilityViewId === id) {
      this.activeUtilityViewId = null;
      const dock = document.getElementById('st-dock-utility');
      if (dock) dock.hidden = true;
    }
    this.openIds.delete(id);
    return true;
  }

  toggle(id: string): boolean {
    if (this.isOpen(id)) {
      this.close(id);
      return false;
    }
    return this.open(id);
  }

  refresh(id: string): boolean {
    if (!this.openIds.has(id)) return false;
    const desc = this.views.get(id);
    if (!desc) return false;
    const container = this.resolveContainer(desc);
    desc.refresh(container, this.ctx);
    return true;
  }

  refreshAllOpen(): void {
    for (const id of this.openIds) {
      this.refresh(id);
    }
  }
}

export function createStudioViewRegistry(ctx: StudioViewContext): StudioViewRegistry {
  return new StudioViewRegistry(ctx, STUDIO_VIEWS);
}
