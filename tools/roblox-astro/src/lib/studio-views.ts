/* Roblox Studio 0.578 View Registry & Self-Contained View Plumbing
 * Provides open / close / refresh lifecycle for all top-level Studio 0.578 views
 * and implements the missing/dead self-contained views against real DOM containers
 * using the existing rbx_studio_wasm_ui_event dispatchEvent(kind, id, arg) pipeline.
 */

import {
  ROBLOX_MATERIALS,
  generateProceduralMaterialTexture,
} from './studio-material-manager';
import { StudioVideoRecorder } from './studio-video-recorder';
import { openMeshFilePicker } from './studio-mesh-importer';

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
  startTeamTest?: () => void;
  cleanupTeamTest?: () => void;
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
    log(ctx, `Script Recovery: snapshotted ${next.length} open script(s)`);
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

function renderDrafts(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const openTabs = ctx.getOpenScriptTabs?.() || [];
  const dirtyTabs = openTabs.filter((t) => t.dirty);
  container.innerHTML = `
    <div style="display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:6px">
      <span>Modified script drafts (${dirtyTabs.length})</span>
      <button type="button" class="st-modal-btn" data-drafts-commit-all="1"${dirtyTabs.length ? '' : ' disabled'}>Commit All</button>
    </div>
    ${
      dirtyTabs.length
        ? dirtyTabs
            .map(
              (t) =>
                `<div class="st-util-row">
                  <span><strong>${escapeHtml(t.name)}</strong> (${escapeHtml(t.className)}) - modified</span>
                  <span style="display:flex;gap:4px">
                    <button type="button" class="st-modal-btn" data-draft-open="${t.id}">Open</button>
                    <button type="button" class="st-modal-btn" data-draft-commit="${t.id}">Commit</button>
                  </span>
                </div>`,
            )
            .join('')
        : '<div style="color:var(--st-muted)">All scripts are committed. Edit a script to see drafts here.</div>'
    }
  `;
  container.querySelector('[data-drafts-commit-all]')?.addEventListener('click', () => {
    for (const t of dirtyTabs) ctx.saveScriptTab?.(t.id);
    log(ctx, `Drafts: committed ${dirtyTabs.length} script(s)`);
    renderDrafts(container, ctx);
  });
  container.querySelectorAll<HTMLButtonElement>('[data-draft-open]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const t = dirtyTabs.find((x) => x.id === Number(btn.dataset.draftOpen || 0));
      if (t) ctx.openScriptTab?.({ id: t.id, name: t.name, className: t.className });
    });
  });
  container.querySelectorAll<HTMLButtonElement>('[data-draft-commit]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = Number(btn.dataset.draftCommit || 0);
      if (id > 0) {
        ctx.saveScriptTab?.(id);
        renderDrafts(container, ctx);
      }
    });
  });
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
      log(ctx, `Security.${key} = ${cb.checked}`);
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
      log(ctx, `AvatarType set to ${next}`);
      renderAvatarSetupView(container, ctx);
    });
  });
  container.querySelector('[data-av-rig]')?.addEventListener('click', () => {
    ctx.dispatchEvent(EV.SET_MODAL, 0, 'rig_builder');
  });
}

let animKeyframes: number[] = [0, 15, 30];

function renderAnimationEditorView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const selId = ctx.getState()?.selectedId ?? 0;
  container.innerHTML = `
    <div class="st-util-row">
      <span><strong>Animation Editor</strong> - Target #${selId || 'None'}</span>
      <span style="display:flex;gap:6px">
        <button type="button" class="st-modal-btn" data-anim-add="1">Add Keyframe</button>
        <button type="button" class="st-modal-btn" data-anim-clear="1">Clear</button>
      </span>
    </div>
    <div class="st-util-row">
      <span>Timeline (30 FPS)</span>
      <code>${animKeyframes.length ? animKeyframes.map((f) => `◆${f}f`).join('  ') : '(no keyframes)'}</code>
    </div>
  `;
  container.querySelector('[data-anim-add]')?.addEventListener('click', () => {
    const nextFrame = animKeyframes.length ? animKeyframes[animKeyframes.length - 1] + 15 : 0;
    animKeyframes.push(nextFrame);
    log(ctx, `Animation Editor: added keyframe at frame ${nextFrame}`);
    renderAnimationEditorView(container, ctx);
  });
  container.querySelector('[data-anim-clear]')?.addEventListener('click', () => {
    animKeyframes = [];
    renderAnimationEditorView(container, ctx);
  });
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

const TERRAIN_SWATCHES: Array<{ name: string; hex: string }> = [
  { name: 'Grass', hex: '#5b8c3b' },
  { name: 'LeafyGrass', hex: '#487633' },
  { name: 'Ground', hex: '#6c5338' },
  { name: 'Sand', hex: '#d4c38e' },
  { name: 'Rock', hex: '#7f7f7f' },
  { name: 'Slate', hex: '#5a6168' },
  { name: 'Cobblestone', hex: '#88847c' },
  { name: 'Basalt', hex: '#383a40' },
  { name: 'Limestone', hex: '#b8b09c' },
  { name: 'Sandstone', hex: '#b88d67' },
  { name: 'Mud', hex: '#4b3b2d' },
  { name: 'Snow', hex: '#edf2f7' },
  { name: 'Ice', hex: '#9ed2e6' },
  { name: 'Glacier', hex: '#69a8c9' },
  { name: 'Water', hex: '#2e7fb8' },
  { name: 'CrackedLava', hex: '#e0531f' },
];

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
  biomes: new Set<string>(['Water', 'Plains', 'Hills', 'Mountains']),
  tool: 'Add' as string,
  shape: 'sphere' as 'sphere' | 'box' | 'cylinder',
  radius: 8,
  strength: 0.6,
  material: 'Grass',
  brushActive: false,
  regionFillMaterial: 'Grass',
};

function renderTerrainEditorView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const tabBtn = (id: 'create' | 'region' | 'edit', label: string) =>
    `<button type="button" class="st-te-tab${terrainState.tab === id ? ' is-active' : ''}" data-tr-tab="${id}" role="tab" aria-selected="${terrainState.tab === id ? 'true' : 'false'}">${label}</button>`;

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
        <label class="st-te-field">
          <span>Seed</span>
          <input type="number" class="st-exp-filter" id="st-tr-seed" value="${terrainState.seed}" />
        </label>
        <div class="st-te-field">
          <span>Size</span>
          <div class="st-te-vec3">
            <input type="number" class="st-exp-filter" id="st-tr-sx" value="${terrainState.sizeX}" min="16" max="512" aria-label="Size X" />
            <input type="number" class="st-exp-filter" id="st-tr-sy" value="${terrainState.sizeY}" min="16" max="256" aria-label="Size Y" />
            <input type="number" class="st-exp-filter" id="st-tr-sz" value="${terrainState.sizeZ}" min="16" max="512" aria-label="Size Z" />
          </div>
        </div>
      </div>
    </details>
    <details class="st-te-section" open>
      <summary class="st-te-section-hd">Biomes</summary>
      <div class="st-te-section-body">
        <div class="st-te-biomes">
          ${TERRAIN_BIOMES.map(
            (b) =>
              `<label class="st-te-biome-item">
                <input type="checkbox" data-tr-biome="${b}"${terrainState.biomes.has(b) ? ' checked' : ''} />
                ${b === 'Water' ? '<img class="st-te-biome-icon" src="/studio-icons/terrain/Water.png" alt="" width="16" height="16" draggable="false" />' : ''}
                <span>${b}</span>
              </label>`,
          ).join('')}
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
        <div class="st-te-field">
          <span>Position</span>
          <div class="st-te-vec3">
            <input type="number" class="st-exp-filter" id="st-tr-px" value="${terrainState.posX}" aria-label="Position X" />
            <input type="number" class="st-exp-filter" id="st-tr-py" value="${terrainState.posY}" aria-label="Position Y" />
            <input type="number" class="st-exp-filter" id="st-tr-pz" value="${terrainState.posZ}" aria-label="Position Z" />
          </div>
        </div>
        <div class="st-te-field">
          <span>Size</span>
          <div class="st-te-vec3">
            <input type="number" class="st-exp-filter" id="st-tr-rsx" value="${terrainState.sizeX}" min="16" max="512" aria-label="Region Size X" />
            <input type="number" class="st-exp-filter" id="st-tr-rsy" value="${terrainState.sizeY}" min="16" max="256" aria-label="Region Size Y" />
            <input type="number" class="st-exp-filter" id="st-tr-rsz" value="${terrainState.sizeZ}" min="16" max="512" aria-label="Region Size Z" />
          </div>
        </div>
      </div>
    </details>
    <details class="st-te-section" open>
      <summary class="st-te-section-hd">Fill</summary>
      <div class="st-te-section-body">
        <label class="st-te-field">
          <span>Material</span>
          <select class="st-exp-filter" id="st-tr-region-mat">
            ${TERRAIN_SWATCHES.map(
              (sw) =>
                `<option value="${sw.name}"${terrainState.regionFillMaterial === sw.name ? ' selected' : ''}>${sw.name}</option>`,
            ).join('')}
          </select>
        </label>
        <div class="st-te-actions" style="padding:4px 0 0">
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
      <div class="st-te-section-body">
        <div class="st-te-swatches">
          ${TERRAIN_SWATCHES.map(
            (sw) =>
              `<button type="button" class="st-te-swatch${terrainState.material === sw.name ? ' is-active' : ''}" data-tr-mat="${sw.name}" title="${sw.name}" aria-label="${sw.name}" style="background:${sw.hex}"></button>`,
          ).join('')}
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
      tool: terrainState.tool,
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
        sizeX: terrainState.sizeX,
        sizeY: terrainState.sizeY,
        sizeZ: terrainState.sizeZ,
        biomes,
      });
    }
    log(
      ctx,
      `Terrain: generated seed=${terrainState.seed} (${terrainState.sizeX}x${terrainState.sizeY}x${terrainState.sizeZ}) biomes=[${biomes.join(', ')}]`,
    );
  };

  const runClear = () => {
    const eng = ctx.terrainEngine;
    if (eng && typeof eng.clear === 'function') eng.clear();
    log(ctx, 'Terrain: cleared voxel region');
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

  if (terrainState.tab === 'create') {
    container.querySelectorAll<HTMLButtonElement>('[data-tr-create-tool]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const id = btn.dataset.trCreateTool || 'Generate';
        terrainState.createTool = id;
        if (id === 'Clear') {
          runClear();
        } else if (id === 'Import') {
          const eng = ctx.terrainEngine;
          if (eng && typeof eng.importHeightmap === 'function') eng.importHeightmap();
          log(ctx, 'Terrain: import heightmap requested');
        }
        renderTerrainEditorView(container, ctx);
      });
    });
    const seedEl = container.querySelector<HTMLInputElement>('#st-tr-seed');
    const sxEl = container.querySelector<HTMLInputElement>('#st-tr-sx');
    const syEl = container.querySelector<HTMLInputElement>('#st-tr-sy');
    const szEl = container.querySelector<HTMLInputElement>('#st-tr-sz');
    seedEl?.addEventListener('change', () => {
      terrainState.seed = Number(seedEl.value) || 0;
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
        const eng = ctx.terrainEngine;
        if (terrainState.regionTool === 'Fill') {
          if (eng && typeof eng.fillRegion === 'function') {
            eng.fillRegion(terrainState.regionFillMaterial);
          } else if (eng && typeof eng.fill === 'function') {
            eng.fill(terrainState.regionFillMaterial);
          }
          log(ctx, `Terrain Region: filled with ${terrainState.regionFillMaterial}`);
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
    });
    container.querySelector('#st-tr-region-fill')?.addEventListener('click', () => {
      const eng = ctx.terrainEngine;
      if (eng && typeof eng.fillRegion === 'function') {
        eng.fillRegion(terrainState.regionFillMaterial);
      } else if (eng && typeof eng.fill === 'function') {
        eng.fill(terrainState.regionFillMaterial);
      }
      log(ctx, `Terrain Region: filled with ${terrainState.regionFillMaterial}`);
    });
    container.querySelector('#st-tr-region-clear')?.addEventListener('click', () => {
      const eng = ctx.terrainEngine;
      if (eng && typeof eng.clearRegion === 'function') eng.clearRegion();
      else if (eng && typeof eng.clear === 'function') eng.clear();
      log(ctx, 'Terrain Region: cleared');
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
      log(
        ctx,
        terrainState.brushActive
          ? `Terrain Brush activated (${terrainState.tool}, ${terrainState.shape}, r=${terrainState.radius}, ${terrainState.material})`
          : 'Terrain Brush deactivated',
      );
      renderTerrainEditorView(container, ctx);
    });
  }
}

const MM_CATEGORIES = ['All', 'Plastic', 'Metal', 'Wood', 'Stone', 'Organic', 'Special'] as const;

type MmCategory = (typeof MM_CATEGORIES)[number];

interface MaterialSwatchEntry {
  name: string;
  filterCategory: MmCategory;
  color: [number, number, number];
  hex: string;
  roughness: number;
  metalness: number;
}

function rgbToHex(rgb: [number, number, number]): string {
  const clamp = (n: number) => Math.max(0, Math.min(255, Math.round(n > 1 ? n : n * 255)));
  const h = (n: number) => clamp(n).toString(16).padStart(2, '0');
  return `#${h(rgb[0])}${h(rgb[1])}${h(rgb[2])}`;
}

function mapMaterialCategory(rawCategory: string): MmCategory {
  if (rawCategory === 'Plastics' || rawCategory === 'Plastic') return 'Plastic';
  if (rawCategory === 'Metal') return 'Metal';
  if (rawCategory === 'Wood') return 'Wood';
  if (rawCategory === 'Stone') return 'Stone';
  if (rawCategory === 'Organic') return 'Organic';
  return 'Special';
}

function normalizeMaterialCatalog(): MaterialSwatchEntry[] {
  return ROBLOX_MATERIALS.slice(0, 36).map((item) => ({
    name: item.name,
    filterCategory: mapMaterialCategory(item.category),
    color: item.color,
    hex: rgbToHex(item.color),
    roughness: item.roughness,
    metalness: item.metalness,
  }));
}

function buildSphereGradient(entry: MaterialSwatchEntry): string {
  const c = (n: number) => Math.max(0, Math.min(255, Math.round(n > 1 ? n : n * 255)));
  const r = c(entry.color[0]);
  const g = c(entry.color[1]);
  const b = c(entry.color[2]);
  const hiBoost = entry.metalness > 0.5 ? 115 : entry.roughness < 0.3 ? 95 : 55;
  const hiR = Math.min(255, r + hiBoost);
  const hiG = Math.min(255, g + hiBoost);
  const hiB = Math.min(255, b + hiBoost);
  const midR = Math.max(0, Math.round(r * 0.78));
  const midG = Math.max(0, Math.round(g * 0.78));
  const midB = Math.max(0, Math.round(b * 0.78));
  const shR = Math.max(0, Math.round(r * 0.32));
  const shG = Math.max(0, Math.round(g * 0.32));
  const shB = Math.max(0, Math.round(b * 0.32));
  return `radial-gradient(circle at 32% 28%, rgb(${hiR},${hiG},${hiB}) 0%, rgb(${r},${g},${b}) 42%, rgb(${midR},${midG},${midB}) 72%, rgb(${shR},${shG},${shB}) 100%)`;
}

const materialState = {
  search: '',
  category: 'All' as MmCategory,
  selected: 'Plastic',
  showGenerator: false,
  prompt: 'mossy cobblestone',
  seed: 42,
  previewDataUrl: '',
  previewAvgColor: [0.5, 0.5, 0.5] as [number, number, number],
  variantCount: 0,
};

function renderMaterialManagerView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const catalog = normalizeMaterialCatalog();
  const q = materialState.search.trim().toLowerCase();
  const filtered = catalog.filter((m) => {
    if (materialState.category !== 'All' && m.filterCategory !== materialState.category) {
      return false;
    }
    return q ? m.name.toLowerCase().includes(q) : true;
  });
  const activeEntry = catalog.find((m) => m.name === materialState.selected) || catalog[0];

  container.innerHTML = `
    <div class="st-mm-root">
      <div class="st-mm-toolbar">
        <input type="text" class="st-exp-filter" id="st-mm-search" placeholder="Search materials..." value="${escapeHtml(materialState.search)}" style="flex:1" />
        <button type="button" class="st-modal-btn" id="st-mm-apply">Apply to Selection</button>
        <button type="button" class="st-modal-btn${materialState.showGenerator ? ' is-active' : ''}" id="st-mm-gen-toggle" aria-pressed="${materialState.showGenerator ? 'true' : 'false'}">Material Generator</button>
      </div>
      <div class="st-mm-body">
        <div class="st-mm-sidebar" role="tablist" aria-label="Material categories">
          ${MM_CATEGORIES.map(
            (cat) =>
              `<button type="button" class="st-mm-cat${materialState.category === cat ? ' is-active' : ''}" data-mm-cat="${cat}" role="tab" aria-selected="${materialState.category === cat ? 'true' : 'false'}">${cat}</button>`,
          ).join('')}
        </div>
        <div class="st-mm-main">
          <div class="st-mm-grid">
            ${filtered
              .map(
                (m) =>
                  `<button type="button" class="st-mm-tile${m.name === materialState.selected ? ' is-active' : ''}" data-mm-pick="${escapeHtml(m.name)}" title="${escapeHtml(m.name)}" aria-pressed="${m.name === materialState.selected ? 'true' : 'false'}">
                    <span class="st-mm-sphere" style="background:${buildSphereGradient(m)}"></span>
                    <span class="st-mm-label">${escapeHtml(m.name)}</span>
                  </button>`,
              )
              .join('')}
          </div>
          ${
            materialState.showGenerator
              ? `<div class="st-mm-generator">
                  <div class="st-mm-gen-title">Material Generator</div>
                  <div style="display:flex;gap:4px;margin-bottom:4px">
                    <input type="text" class="st-exp-filter" id="st-mm-prompt" placeholder="Material prompt..." value="${escapeHtml(materialState.prompt)}" style="flex:1" />
                    <input type="number" class="st-exp-filter" id="st-mm-seed" value="${materialState.seed}" style="width:68px" />
                  </div>
                  <div style="display:flex;gap:4px;margin-bottom:6px;flex-wrap:wrap">
                    <button type="button" class="st-modal-btn" id="st-mm-gen">Generate Texture</button>
                    <button type="button" class="st-modal-btn" id="st-mm-gen-apply">Generate &amp; Apply</button>
                    <button type="button" class="st-modal-btn" id="st-mm-variant">Create MaterialVariant</button>
                  </div>
                  ${
                    materialState.previewDataUrl
                      ? `<div style="display:flex;align-items:center;gap:8px">
                          <img src="${materialState.previewDataUrl}" alt="Generated material preview" style="width:48px;height:48px;border-radius:50%;border:1px solid rgba(255,255,255,0.2);object-fit:cover" />
                          <div style="font-size:11px;color:var(--st-muted)">Base: ${escapeHtml(materialState.selected)}<br/>Prompt: ${escapeHtml(materialState.prompt)} (seed ${materialState.seed})</div>
                        </div>`
                      : '<div style="font-size:11px;color:var(--st-muted)">Enter a prompt and seed, then generate a procedural texture.</div>'
                  }
                </div>`
              : ''
          }
        </div>
      </div>
    </div>
  `;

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

  container.querySelectorAll<HTMLButtonElement>('[data-mm-cat]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const next = btn.dataset.mmCat as MmCategory;
      if (next) {
        materialState.category = next;
        renderMaterialManagerView(container, ctx);
      }
    });
  });

  container.querySelector('#st-mm-gen-toggle')?.addEventListener('click', () => {
    materialState.showGenerator = !materialState.showGenerator;
    renderMaterialManagerView(container, ctx);
  });

  container.querySelectorAll<HTMLButtonElement>('[data-mm-pick]').forEach((btn) => {
    btn.addEventListener('click', () => {
      materialState.selected = btn.dataset.mmPick || 'Plastic';
      renderMaterialManagerView(container, ctx);
    });
  });

  container.querySelector('#st-mm-apply')?.addEventListener('click', () => {
    const selId = ctx.getState()?.selectedId ?? 0;
    const matName = activeEntry?.name || materialState.selected;
    const color = activeEntry?.color;
    if (ctx.applyMaterial) {
      ctx.applyMaterial(matName, color);
    } else if (selId > 0) {
      ctx.dispatchEvent(EV.SET_PART_MATERIAL, selId, matName);
      if (color) ctx.dispatchEvent(EV.SET_PART_COLOR, selId, rgbToHex(color));
    }
    log(ctx, `Material Manager: applied ${matName} to selection #${selId}`);
  });

  const promptEl = container.querySelector<HTMLInputElement>('#st-mm-prompt');
  const seedEl = container.querySelector<HTMLInputElement>('#st-mm-seed');
  const runGenerate = (): { dataUrl: string; avgColor: [number, number, number]; baseMaterial: string } => {
    materialState.prompt = (promptEl?.value || materialState.prompt || 'stone').trim();
    materialState.seed = Number(seedEl?.value ?? materialState.seed) || 0;
    const res = generateProceduralMaterialTexture(materialState.prompt, materialState.seed);
    materialState.previewDataUrl = res.dataUrl;
    materialState.previewAvgColor = res.avgColor;
    if (res.baseMaterial) materialState.selected = res.baseMaterial;
    return res;
  };

  container.querySelector('#st-mm-gen')?.addEventListener('click', () => {
    runGenerate();
    log(ctx, `Material Generator: generated texture for "${materialState.prompt}" (seed ${materialState.seed})`);
    renderMaterialManagerView(container, ctx);
  });

  container.querySelector('#st-mm-gen-apply')?.addEventListener('click', () => {
    const { dataUrl, avgColor } = runGenerate();
    const variantName = `${materialState.prompt.replace(/\s+/g, '_')}_${materialState.seed}`;
    if (ctx.applyCustomMaterialTexture) {
      ctx.applyCustomMaterialTexture(variantName, dataUrl, avgColor, materialState.selected);
    } else if (ctx.applyMaterial) {
      ctx.applyMaterial(materialState.selected, avgColor);
    }
    log(ctx, `Material Generator: applied "${variantName}" (${materialState.selected})`);
    renderMaterialManagerView(container, ctx);
  });

  container.querySelector('#st-mm-variant')?.addEventListener('click', () => {
    materialState.variantCount += 1;
    const variantName = `${materialState.prompt.replace(/\s+/g, '_')}_v${materialState.variantCount}`;
    ctx.dispatchEvent(EV.INSERT_OBJECT, 0, 'MaterialVariant');
    if (materialState.previewDataUrl && ctx.applyCustomMaterialTexture) {
      ctx.applyCustomMaterialTexture(
        variantName,
        materialState.previewDataUrl,
        materialState.previewAvgColor,
        materialState.selected,
      );
    }
    log(ctx, `MaterialService: created MaterialVariant "${variantName}" (base ${materialState.selected})`);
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
    if (!activeRecorder) return;
    const cur = activeRecorder.getStatus();
    const timerEl = container.querySelector<HTMLElement>('#st-vr-timer');
    const bytesEl = container.querySelector<HTMLElement>('#st-vr-bytes');
    if (timerEl) timerEl.textContent = formatDuration(cur.elapsedMs);
    if (bytesEl) bytesEl.textContent = `${(cur.bytes / 1024).toFixed(1)} KB`;
  };

  container.querySelector('#st-vr-start')?.addEventListener('click', () => {
    activeRecorder = new StudioVideoRecorder(() => resolveViewportCanvas(ctx));
    const ok = activeRecorder.start();
    if (!ok) {
      log(ctx, 'Video Recorder: failed to start (no canvas or unsupported codec)');
      renderVideoRecorderView(container, ctx);
      return;
    }
    recorderHasBlob = false;
    stopRecorderTimer();
    recorderTimerId = window.setInterval(refreshLiveMetrics, 250);
    const cur = activeRecorder.getStatus();
    log(ctx, `Video Recorder: started (${cur.mimeType || 'video/webm'})`);
    renderVideoRecorderView(container, ctx);
  });

  container.querySelector('#st-vr-pause')?.addEventListener('click', () => {
    if (!activeRecorder) return;
    const cur = activeRecorder.getStatus();
    if (cur.state === 'recording') {
      activeRecorder.pause();
      stopRecorderTimer();
      log(ctx, 'Video Recorder: paused');
    } else if (cur.state === 'paused') {
      activeRecorder.resume();
      stopRecorderTimer();
      recorderTimerId = window.setInterval(refreshLiveMetrics, 250);
      log(ctx, 'Video Recorder: resumed');
    }
    renderVideoRecorderView(container, ctx);
  });

  container.querySelector('#st-vr-stop')?.addEventListener('click', async () => {
    if (!activeRecorder) return;
    stopRecorderTimer();
    const blob = await activeRecorder.stop();
    recorderHasBlob = Boolean(blob && blob.size > 0);
    const cur = activeRecorder.getStatus();
    log(
      ctx,
      `Video Recorder: stopped (${formatDuration(cur.elapsedMs)}, ${(cur.bytes / 1024).toFixed(1)} KB)`,
    );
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

let lastImportedMesh: ImportedMeshPayload | null = null;

function renderMeshImporterView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const m = lastImportedMesh;
  container.innerHTML = `
    <div style="margin-bottom:8px">
      <button type="button" class="st-modal-btn" id="st-mi-choose" style="width:100%">Choose .obj / .glb File...</button>
    </div>
    ${
      m
        ? `
          <div class="st-util-row"><strong>Name</strong><span>${escapeHtml(m.name)}</span></div>
          <div class="st-util-row"><strong>Vertices</strong><code>${m.vertexCount}</code></div>
          <div class="st-util-row"><strong>Triangles</strong><code>${m.triangleCount}</code></div>
          <div class="st-util-row"><strong>Bounds</strong><code>${m.bounds.sx.toFixed(2)} x ${m.bounds.sy.toFixed(2)} x ${m.bounds.sz.toFixed(2)}</code></div>
          <button type="button" class="st-modal-btn" id="st-mi-insert" style="width:100%;margin-top:8px">Insert into Workspace</button>
        `
        : '<div style="color:var(--st-muted);font-size:11px">Select a local .obj or .glb mesh to inspect geometry and insert it into Workspace.</div>'
    }
  `;

  container.querySelector('#st-mi-choose')?.addEventListener('click', async () => {
    try {
      const picked = await openMeshFilePicker();
      if (!picked) return;
      lastImportedMesh = picked;
      log(
        ctx,
        `Mesh Importer: loaded ${lastImportedMesh.name} (${lastImportedMesh.vertexCount} verts, ${lastImportedMesh.triangleCount} tris)`,
      );
      renderMeshImporterView(container, ctx);
    } catch (err) {
      log(ctx, `Mesh Importer: failed to load mesh (${String(err)})`);
    }
  });

  container.querySelector('#st-mi-insert')?.addEventListener('click', () => {
    if (!lastImportedMesh) return;
    if (ctx.importCustomMesh) {
      ctx.importCustomMesh(lastImportedMesh);
    } else {
      ctx.dispatchEvent(EV.INSERT_OBJECT, 0, 'MeshPart');
    }
    log(ctx, `Mesh Importer: inserted ${lastImportedMesh.name} into Workspace`);
  });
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
    const converted = ctx.convertR6ToR15 ? ctx.convertR6ToR15() : r6Parts.length;
    log(ctx, `R15 Migrator: converted ${converted} R6 rig part(s) to R15`);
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
    log(
      ctx,
      `Accessory Fitting: applied offset=(${clothingFitState.ox.toFixed(2)}, ${clothingFitState.oy.toFixed(2)}, ${clothingFitState.oz.toFixed(2)}) scale=${clothingFitState.scale.toFixed(2)} rot=${clothingFitState.rot.toFixed(0)}`,
    );
  });
}

const teamCreateLog: Array<{ time: string; message: string }> = [
  { time: '00:00', message: 'Collaboration & Team Test panel ready.' },
];

function renderTeamCreateView(container: HTMLElement | null, ctx: StudioViewContext): void {
  if (!container) return;
  const st = ctx.getState();
  const user = st?.user || 'Creator';
  const rawPlace = String(st?.placeTitle || 'baseplate');
  const placeSlug = encodeURIComponent(rawPlace.toLowerCase().replace(/\s+/g, '-'));
  const roomUrl = `https://roblox.in.net/play-frame?placeId=${placeSlug}`;

  container.innerHTML = `
    <div class="st-util-row"><strong>User</strong><span>${escapeHtml(user)}</span></div>
    <div class="st-util-row" style="gap:6px">
      <strong>Room URL</strong>
      <code style="font-size:10px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;max-width:190px" title="${escapeHtml(roomUrl)}">${escapeHtml(roomUrl)}</code>
    </div>
    <div style="display:flex;gap:6px;margin:8px 0">
      <button type="button" class="st-modal-btn" id="st-tc-start" style="flex:1">Start Team Test</button>
      <button type="button" class="st-modal-btn" id="st-tc-cleanup" style="flex:1">Cleanup Team Test</button>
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
    log(ctx, `Team Create: ${message}`);
    renderTeamCreateView(container, ctx);
  };

  container.querySelector('#st-tc-start')?.addEventListener('click', () => {
    if (ctx.startTeamTest) ctx.startTeamTest();
    pushLog(`Started Team Test session for ${user} at ${roomUrl}`);
  });

  container.querySelector('#st-tc-cleanup')?.addEventListener('click', () => {
    if (ctx.cleanupTeamTest) ctx.cleanupTeamTest();
    pushLog('Cleaned up Team Test session.');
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
    open: (_c, ctx) => ctx.toggleUtilityDock?.('asset_manager'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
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
    open: (_c, ctx) => ctx.toggleUtilityDock?.('script_analysis'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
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
    open: (_c, ctx) => ctx.toggleUtilityDock?.('find_replace'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
  },
  {
    id: 'diagnostics',
    label: 'Diagnostics',
    realStudioLabel: 'Diagnostics',
    host: 'utility-dock',
    containerId: 'st-util-body',
    ribbonAction: 'toggleDiagnosticsDockAction',
    status: 'PRESENT',
    open: (_c, ctx) => ctx.toggleUtilityDock?.('diagnostics'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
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
    open: (_c, ctx) => ctx.toggleUtilityDock?.('tag_editor'),
    close: (_c, ctx) => ctx.toggleUtilityDock?.(null),
    refresh: () => {},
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
    open: (_c, ctx) => ctx.toggleDebuggerDock?.('callstack'),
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
    open: (_c, ctx) => ctx.toggleDebuggerDock?.('watch'),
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
    open: (_c, ctx) => ctx.toggleDebuggerDock?.('breakpoints'),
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
    open: (_c, ctx) => ctx.toggleDebuggerDock?.('remote'),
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
