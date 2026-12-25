/* Roblox Studio 0.578 View Registry & Self-Contained View Plumbing
 * Provides open / close / refresh lifecycle for all top-level Studio 0.578 views
 * and implements the missing/dead self-contained views against real DOM containers
 * using the existing rbx_studio_wasm_ui_event dispatchEvent(kind, id, arg) pipeline.
 */

const EV = {
  OPEN_TEMPLATE: 5,
  CLOSE_PLACE: 7,
  INVOKE_VERB: 9,
  SELECT_INSTANCE: 10,
  SET_MODAL: 14,
  TOGGLE_SETTING_OR_PLUGIN: 22,
  SET_GAME_SETTING: 23,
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

export type StudioViewStatus = 'PRESENT' | 'BROKEN' | 'MISSING' | 'CAPABILITY-GATED';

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
                  <span><strong>${escapeHtml(t.name)}</strong> (${escapeHtml(t.className)}) — modified</span>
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
    <div style="margin-bottom:6px;font-weight:600">Game Settings — Security</div>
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
      <span><strong>Animation Editor</strong> — Target #${selId || 'None'}</span>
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

function renderCapabilityGatedView(
  container: HTMLElement | null,
  label: string,
  requiredCapability: string,
  reason: string,
): void {
  if (!container) return;
  container.innerHTML = `
    <div class="st-util-row">
      <strong>${escapeHtml(label)}</strong>
      <code style="color:var(--st-muted)">${escapeHtml(requiredCapability)}</code>
    </div>
    <div style="color:var(--st-muted);line-height:1.45">${escapeHtml(reason)}</div>
  `;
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
    host: 'utility-dock',
    containerId: 'st-view-terrain-editor',
    ribbonAction: 'toggleTerrainToolsDockAction',
    status: 'CAPABILITY-GATED',
    requiredCapability: 'terrain_editor',
    gatedReason: 'Voxel terrain sculpting, smoothing, painting, and region generation require the terrain_editor backend.',
    panel: {
      emptyState: 'Displays required capability metadata (terrain_editor) and reason.',
      populatedState: 'Displays required capability metadata (terrain_editor) until a voxel backend is available.',
      actions: [],
    },
    notes: 'Registered for full spec visibility; gated on engine capability terrain_editor.',
    open: (c) =>
      renderCapabilityGatedView(
        c,
        'Terrain Editor',
        'terrain_editor',
        'Voxel terrain sculpting, smoothing, painting, and region generation require the terrain_editor backend.',
      ),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c) =>
      renderCapabilityGatedView(
        c,
        'Terrain Editor',
        'terrain_editor',
        'Voxel terrain sculpting, smoothing, painting, and region generation require the terrain_editor backend.',
      ),
  },
  {
    id: 'material_manager',
    label: 'Material Manager',
    realStudioLabel: 'Material Manager',
    host: 'utility-dock',
    containerId: 'st-view-material-manager',
    ribbonAction: 'materialManagerAction',
    status: 'CAPABILITY-GATED',
    requiredCapability: 'material_generator',
    gatedReason: 'Custom PBR MaterialVariant authoring and procedural material synthesis require the material_generator backend.',
    panel: {
      emptyState: 'Displays required capability metadata (material_generator) and reason.',
      populatedState: 'Displays required capability metadata (material_generator) until a material backend is available.',
      actions: [],
    },
    notes: 'Registered for full spec visibility; gated on engine capability material_generator.',
    open: (c) =>
      renderCapabilityGatedView(
        c,
        'Material Manager',
        'material_generator',
        'Custom PBR MaterialVariant authoring and procedural material synthesis require the material_generator backend.',
      ),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c) =>
      renderCapabilityGatedView(
        c,
        'Material Manager',
        'material_generator',
        'Custom PBR MaterialVariant authoring and procedural material synthesis require the material_generator backend.',
      ),
  },
  {
    id: 'team_create',
    label: 'Team Create',
    realStudioLabel: 'Team Create',
    host: 'utility-dock',
    containerId: 'st-view-team-create',
    ribbonAction: 'toggleTeamCreateDockAction',
    status: 'CAPABILITY-GATED',
    requiredCapability: 'team_create',
    gatedReason: 'Real-time collaborative editing, live cursors, and shared session presence require the team_create backend.',
    panel: {
      emptyState: 'Displays required capability metadata (team_create) and reason.',
      populatedState: 'Displays required capability metadata (team_create) until a collaboration backend is available.',
      actions: [],
    },
    notes: 'Registered for full spec visibility; gated on engine capability team_create.',
    open: (c) =>
      renderCapabilityGatedView(
        c,
        'Team Create',
        'team_create',
        'Real-time collaborative editing, live cursors, and shared session presence require the team_create backend.',
      ),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c) =>
      renderCapabilityGatedView(
        c,
        'Team Create',
        'team_create',
        'Real-time collaborative editing, live cursors, and shared session presence require the team_create backend.',
      ),
  },
  {
    id: 'video_recorder',
    label: 'Video Recorder',
    realStudioLabel: 'Video Recorder',
    host: 'utility-dock',
    containerId: 'st-view-video-recorder',
    ribbonAction: 'toggleVideoRecordAction',
    status: 'CAPABILITY-GATED',
    requiredCapability: 'video_capture',
    gatedReason: 'Viewport video encoding and capture recording require the video_capture backend.',
    panel: {
      emptyState: 'Displays required capability metadata (video_capture) and reason.',
      populatedState: 'Displays required capability metadata (video_capture) until a video capture backend is available.',
      actions: [],
    },
    notes: 'Registered for full spec visibility; gated on engine capability video_capture.',
    open: (c) =>
      renderCapabilityGatedView(
        c,
        'Video Recorder',
        'video_capture',
        'Viewport video encoding and capture recording require the video_capture backend.',
      ),
    close: (c) => {
      if (c) c.innerHTML = '';
    },
    refresh: (c) =>
      renderCapabilityGatedView(
        c,
        'Video Recorder',
        'video_capture',
        'Viewport video encoding and capture recording require the video_capture backend.',
      ),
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
