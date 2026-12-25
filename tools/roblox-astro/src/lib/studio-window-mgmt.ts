/* Roblox Studio 0.578 Window Management, Docking, Resizing & Tabbed Panels
 * Operates directly on the real Studio shell DOM created by studio-wasm-ui.ts
 * (#st-workspace, #st-left-col, .st-center-col, #st-right-col, .st-dock-panel).
 * Zero external dependencies. Persists layout to window.localStorage.
 */

export type PanelId = 'toolbox' | 'explorer' | 'properties' | 'output' | 'debugger' | 'utility' | string;

export type DockZone = 'left' | 'right' | 'bottom' | 'center' | 'float';

export type ResizeEdge = 'n' | 's' | 'e' | 'w' | 'nw' | 'ne' | 'sw' | 'se';

export interface FloatRect {
  x: number;
  y: number;
  w: number;
  h: number;
}

export interface PanelMinSpec {
  id: PanelId;
  domId: string;
  title: string;
  defaultZone: 'left' | 'right' | 'bottom';
  minW: number;
  minH: number;
  defaultW: number;
  defaultH: number;
  maxW: number;
  maxH: number;
}

export interface PersistedPanelState {
  zone: DockZone;
  order: number;
  groupId: string | null;
  collapsed: boolean;
  weight: number;
  floatRect?: FloatRect;
  lastDockedZone: 'left' | 'right' | 'bottom';
}

export interface PersistedTabGroup {
  id: string;
  zone: DockZone;
  order: number;
  panelIds: PanelId[];
  activePanelId: PanelId;
  weight: number;
  floatRect?: FloatRect;
}

export interface PersistedWindowLayout {
  version: 1;
  leftWidth: number;
  rightWidth: number;
  bottomHeight: number;
  panels: Record<PanelId, PersistedPanelState>;
  tabGroups: Record<string, PersistedTabGroup>;
}

export interface StudioWindowManagerOptions {
  /** Root workspace container (defaults to #st-workspace). */
  workspaceEl?: HTMLElement | null;
  /** Override localStorage key (defaults to 'rbx-studio-window-layout-v1'). */
  storageKey?: string;
  /** Called whenever a dock resize, move, float, tab, or collapse changes layout. */
  onLayoutChange?: (layout: PersistedWindowLayout) => void;
  /** Called when a floating/docked panel close button is clicked (optional hook). */
  onPanelClose?: (panelId: PanelId) => void;
}

export interface StudioWindowManager {
  /** Re-apply dock zones, tab groups, sizes and column visibility after studio-wasm-ui renderUi(). */
  sync(): void;
  /** Return a deep clone of the current persisted layout. */
  getLayout(): PersistedWindowLayout;
  /** Programmatically move a panel to a dock zone (or float). */
  dockPanel(panelId: PanelId, zone: Exclude<DockZone, 'float'>, insertIndex?: number): void;
  /** Programmatically float a panel at the given rect. */
  floatPanel(panelId: PanelId, rect?: Partial<FloatRect>): void;
  /** Join panelId into targetPanelId's tab group (creating one if needed). */
  tabPanelInto(panelId: PanelId, targetPanelId: PanelId): void;
  /** Activate a specific tab inside its tab group. */
  setActiveTab(groupId: string, panelId: PanelId): void;
  /** Collapse or expand a panel's body while keeping its titlebar visible. */
  setPanelCollapsed(panelId: PanelId, collapsed: boolean): void;
  /** Reset all panels, sizes, and tab groups to Studio 0.578 defaults and clear storage. */
  resetLayout(): void;
  /** Detach all listeners, observers, and overlays. */
  destroy(): void;
}

export const STUDIO_WM_STORAGE_KEY = 'rbx-studio-window-layout-v1';

/** Studio 0.578 viewport & dock geometry constants (from studio-0578-ida-ui-spec.json). */
export const STUDIO_WM_CONSTANTS = {
  MIN_VIEWPORT_W: 320,
  MIN_VIEWPORT_H: 180,
  TITLEBAR_H: 23,
  TABBAR_H: 24,
  SPLITTER_V: 3,
  SPLITTER_H: 4,
  DRAG_THRESHOLD_PX: 5,
  TAB_DETACH_THRESHOLD_PX: 18,
  DOCK_EDGE_SNAP_PX: 64,
  BOTTOM_EDGE_SNAP_PX: 56,
  PANEL_TAB_EDGE_PX: 28,
  DEFAULT_LEFT_W: 308,
  DEFAULT_RIGHT_W: 256,
  DEFAULT_BOTTOM_H: 224,
  MIN_LEFT_W: 240,
  MAX_LEFT_W: 480,
  MIN_RIGHT_W: 180,
  MAX_RIGHT_W: 520,
  MIN_BOTTOM_H: 80,
  MAX_BOTTOM_H: 420,
  FLOAT_BASE_Z: 1200,
} as const;

export const STUDIO_PANEL_SPECS: Record<string, PanelMinSpec> = {
  toolbox: {
    id: 'toolbox',
    domId: 'st-dock-toolbox',
    title: 'Toolbox',
    defaultZone: 'left',
    minW: 240,
    minH: 160,
    defaultW: 308,
    defaultH: 460,
    maxW: 480,
    maxH: 900,
  },
  explorer: {
    id: 'explorer',
    domId: 'st-dock-explorer',
    title: 'Explorer',
    defaultZone: 'right',
    minW: 180,
    minH: 100,
    defaultW: 256,
    defaultH: 280,
    maxW: 520,
    maxH: 900,
  },
  properties: {
    id: 'properties',
    domId: 'st-dock-properties',
    title: 'Properties',
    defaultZone: 'right',
    minW: 180,
    minH: 100,
    defaultW: 256,
    defaultH: 280,
    maxW: 520,
    maxH: 900,
  },
  output: {
    id: 'output',
    domId: 'st-dock-output',
    title: 'Output',
    defaultZone: 'bottom',
    minW: 240,
    minH: 80,
    defaultW: 640,
    defaultH: 224,
    maxW: 1200,
    maxH: 420,
  },
  debugger: {
    id: 'debugger',
    domId: 'st-dock-debugger',
    title: 'Debugger',
    defaultZone: 'bottom',
    minW: 240,
    minH: 120,
    defaultW: 600,
    defaultH: 180,
    maxW: 1200,
    maxH: 420,
  },
  utility: {
    id: 'utility',
    domId: 'st-dock-utility',
    title: 'Utility',
    defaultZone: 'bottom',
    minW: 200,
    minH: 120,
    defaultW: 420,
    defaultH: 180,
    maxW: 1200,
    maxH: 420,
  },
};

const KNOWN_PANEL_IDS: PanelId[] = [
  'toolbox',
  'explorer',
  'properties',
  'output',
  'debugger',
  'utility',
];

function clamp(v: number, lo: number, hi: number): number {
  if (!Number.isFinite(v)) return lo;
  if (hi < lo) return lo;
  return Math.max(lo, Math.min(hi, v));
}

function getSpec(panelId: PanelId): PanelMinSpec {
  return (
    STUDIO_PANEL_SPECS[panelId] ?? {
      id: panelId,
      domId: `st-dock-${panelId}`,
      title: panelId.charAt(0).toUpperCase() + panelId.slice(1),
      defaultZone: 'right',
      minW: 180,
      minH: 100,
      defaultW: 256,
      defaultH: 260,
      maxW: 520,
      maxH: 800,
    }
  );
}

function createDefaultLayout(): PersistedWindowLayout {
  return {
    version: 1,
    leftWidth: STUDIO_WM_CONSTANTS.DEFAULT_LEFT_W,
    rightWidth: STUDIO_WM_CONSTANTS.DEFAULT_RIGHT_W,
    bottomHeight: STUDIO_WM_CONSTANTS.DEFAULT_BOTTOM_H,
    panels: {
      toolbox: { zone: 'left', order: 0, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'left' },
      explorer: { zone: 'right', order: 0, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'right' },
      properties: { zone: 'right', order: 1, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'right' },
      output: { zone: 'bottom', order: 0, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'bottom' },
      debugger: { zone: 'bottom', order: 1, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'bottom' },
      utility: { zone: 'bottom', order: 2, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'bottom' },
    },
    tabGroups: {},
  };
}

function cloneLayout(layout: PersistedWindowLayout): PersistedWindowLayout {
  return JSON.parse(JSON.stringify(layout)) as PersistedWindowLayout;
}

function injectWindowMgmtStyles(): void {
  if (typeof document === 'undefined' || document.getElementById('st-wm-styles')) return;
  const style = document.createElement('style');
  style.id = 'st-wm-styles';
  style.textContent = `
/* Studio 0.578 Window Management (injected by studio-window-mgmt.ts) */
.st-dock-panel {
  position: relative;
}

.st-dock-panel > .st-dock-titlebar {
  cursor: grab;
  user-select: none;
  touch-action: none;
}

.st-dock-panel > .st-dock-titlebar:active {
  cursor: grabbing;
}

.st-dock-panel.st-wm-dragging {
  opacity: 0.35;
}

.st-dock-panel.st-wm-collapsed > :not(.st-dock-titlebar):not(.st-wm-resize-handle) {
  display: none !important;
}

.st-dock-panel.st-wm-collapsed {
  flex: 0 0 23px !important;
  height: 23px !important;
  min-height: 23px !important;
  max-height: 23px !important;
}

.st-wm-title-actions {
  display: inline-flex;
  align-items: center;
  gap: 2px;
  margin-left: auto;
}

.st-wm-collapse-btn {
  flex: 0 0 16px;
  width: 16px;
  height: 16px;
  border: 0;
  border-radius: 2px;
  background: transparent;
  color: var(--st-dock-title-fg, #1e1e1e);
  cursor: pointer;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  font-size: 9px;
  line-height: 1;
  padding: 0;
  opacity: 0.72;
}

.st-wm-collapse-btn:hover {
  opacity: 1;
  background: var(--st-btn-hover, rgba(0, 0, 0, 0.08));
}

/* Floating Panel & Floating Tab Group */
.st-wm-floating {
  position: fixed !important;
  display: flex !important;
  flex-direction: column !important;
  border: 1px solid var(--st-dock-title-border, #b6b6b6) !important;
  border-radius: 3px;
  background: var(--st-dock-bg, #ffffff);
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.28), 0 1px 4px rgba(0, 0, 0, 0.16);
  overflow: hidden;
  min-width: 180px;
  min-height: 80px;
}

.st-wm-floating[hidden] {
  display: none !important;
}

.st-wm-floating > .st-dock-titlebar {
  border-top: 0 !important;
}

/* Bottom dock container inside .st-center-col */
.st-wm-bottom-dock {
  flex: 0 0 224px;
  height: 224px;
  min-height: 80px;
  max-height: 420px;
  display: flex;
  flex-direction: row;
  min-width: 0;
  overflow: hidden;
  background: var(--st-dock-bg, #ffffff);
}

.st-wm-bottom-dock[hidden] {
  display: none !important;
}

.st-wm-bottom-dock > .st-dock-panel,
.st-wm-bottom-dock > .st-wm-tabgroup {
  flex: 1 1 0;
  height: 100% !important;
  min-height: 0 !important;
  max-height: none !important;
  min-width: 140px;
}

/* Center docked overlay container inside #st-viewport-wrap */
.st-wm-center-dock {
  position: absolute;
  inset: 0;
  z-index: 6;
  display: flex;
  flex-direction: column;
  background: var(--st-dock-bg, #ffffff);
  pointer-events: auto;
}

.st-wm-center-dock[hidden] {
  display: none !important;
}

/* Dynamic splitters inside docks */
.st-wm-dyn-split-h {
  flex: 0 0 4px;
  height: 4px;
  background: linear-gradient(
    to bottom,
    var(--st-splitter-line, #b6b6b6) 0 1px,
    var(--st-splitter-mid, #eeeeee) 1px 3px,
    var(--st-splitter-hi, #ffffff) 3px 4px
  );
  cursor: row-resize;
  touch-action: none;
}

.st-wm-dyn-split-v {
  flex: 0 0 3px;
  width: 3px;
  background: linear-gradient(
    to right,
    var(--st-splitter-line, #b6b6b6) 0 1px,
    var(--st-splitter-mid, #eeeeee) 1px 2px,
    var(--st-splitter-hi, #ffffff) 2px 3px
  );
  cursor: col-resize;
  touch-action: none;
}

/* Tab Group Container (Studio 0.578 Qt QTabBar at bottom of group) */
.st-wm-tabgroup {
  position: relative;
  display: flex;
  flex-direction: column;
  flex: 1 1 0;
  min-width: 140px;
  min-height: 80px;
  overflow: hidden;
  background: var(--st-dock-bg, #ffffff);
}

.st-wm-tabgroup[hidden] {
  display: none !important;
}

.st-wm-tabgroup-body {
  flex: 1 1 auto;
  min-height: 0;
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.st-wm-tabgroup-body > .st-dock-panel {
  flex: 1 1 auto !important;
  height: 100% !important;
  min-height: 0 !important;
  max-height: none !important;
  width: 100% !important;
}

.st-wm-tabgroup-body > .st-dock-panel.st-wm-tab-inactive {
  display: none !important;
}

.st-wm-tabbar {
  flex: 0 0 24px;
  height: 24px;
  display: flex;
  align-items: stretch;
  gap: 1px;
  padding: 0 2px;
  background: var(--st-dock-title-bg, #e3e3e3);
  border-top: 1px solid var(--st-dock-title-border, #b6b6b6);
  overflow-x: auto;
  overflow-y: hidden;
  scrollbar-width: none;
  user-select: none;
  position: relative;
}

.st-wm-tabbar::-webkit-scrollbar {
  display: none;
}

.st-wm-tab {
  appearance: none;
  flex: 0 0 auto;
  min-width: 68px;
  max-width: 160px;
  height: 22px;
  padding: 0 10px;
  border: 1px solid transparent;
  border-top: 0;
  border-radius: 0 0 2px 2px;
  background: transparent;
  color: var(--st-dock-title-fg, #1e1e1e);
  font-size: 11px;
  font-weight: 400;
  line-height: 21px;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  cursor: pointer;
  touch-action: none;
}

.st-wm-tab:hover {
  background: var(--st-tab-hover-bg, rgba(0, 0, 0, 0.06));
}

.st-wm-tab.is-active {
  background: var(--st-dock-bg, #ffffff);
  color: var(--st-fg, #1f1f1f);
  border-color: var(--st-dock-title-border, #b6b6b6);
  border-bottom: 2px solid var(--st-accent, #2f6fbf);
  font-weight: 600;
  margin-top: -1px;
  height: 23px;
}

.st-wm-tab.is-reordering {
  opacity: 0.45;
}

.st-wm-tab-insert {
  position: absolute;
  top: 2px;
  bottom: 2px;
  width: 2px;
  background: var(--st-accent, #2f6fbf);
  pointer-events: none;
  z-index: 4;
}

/* Panel Edge & Corner Resize Handles */
.st-wm-resize-handle {
  position: absolute;
  z-index: 12;
  touch-action: none;
}

.st-wm-resize-handle[data-edge="n"]  { top: -3px; left: 6px; right: 6px; height: 6px; cursor: ns-resize; }
.st-wm-resize-handle[data-edge="s"]  { bottom: -3px; left: 6px; right: 6px; height: 6px; cursor: ns-resize; }
.st-wm-resize-handle[data-edge="e"]  { top: 6px; bottom: 6px; right: -3px; width: 6px; cursor: ew-resize; }
.st-wm-resize-handle[data-edge="w"]  { top: 6px; bottom: 6px; left: -3px; width: 6px; cursor: ew-resize; }
.st-wm-resize-handle[data-edge="nw"] { top: -3px; left: -3px; width: 10px; height: 10px; cursor: nwse-resize; }
.st-wm-resize-handle[data-edge="ne"] { top: -3px; right: -3px; width: 10px; height: 10px; cursor: nesw-resize; }
.st-wm-resize-handle[data-edge="sw"] { bottom: -3px; left: -3px; width: 10px; height: 10px; cursor: nesw-resize; }
.st-wm-resize-handle[data-edge="se"] { bottom: -3px; right: -3px; width: 10px; height: 10px; cursor: nwse-resize; }

/* Docked panels only expose edge handles, not corner handles */
.st-dock-panel:not(.st-wm-floating) > .st-wm-resize-handle[data-edge="nw"],
.st-dock-panel:not(.st-wm-floating) > .st-wm-resize-handle[data-edge="ne"],
.st-dock-panel:not(.st-wm-floating) > .st-wm-resize-handle[data-edge="sw"],
.st-dock-panel:not(.st-wm-floating) > .st-wm-resize-handle[data-edge="se"] {
  display: none;
}

/* Live Drag Ghost & Drop Preview Highlight */
.st-wm-ghost {
  position: fixed;
  z-index: 4000;
  pointer-events: none;
  border: 1px solid var(--st-accent, #2f6fbf);
  border-radius: 3px;
  background: var(--st-dock-bg, #ffffff);
  opacity: 0.78;
  box-shadow: 0 10px 28px rgba(0, 0, 0, 0.32);
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.st-wm-ghost-title {
  flex: 0 0 23px;
  height: 23px;
  padding: 0 8px;
  background: var(--st-accent, #2f6fbf);
  color: #ffffff;
  font-size: 12px;
  font-weight: 500;
  display: flex;
  align-items: center;
}

.st-wm-drop-preview {
  position: fixed;
  z-index: 3900;
  pointer-events: none;
  background: rgba(47, 111, 191, 0.22);
  border: 2px solid var(--st-accent, #2f6fbf);
  border-radius: 2px;
  box-shadow: inset 0 0 0 1px rgba(255, 255, 255, 0.25);
  transition: left 65ms ease, top 65ms ease, width 65ms ease, height 65ms ease;
}

/* Studio 0.578 Dock Compass Overlay */
.st-wm-compass {
  position: fixed;
  z-index: 3950;
  pointer-events: none;
  inset: 0;
}

.st-wm-compass-btn {
  position: fixed;
  width: 32px;
  height: 32px;
  border-radius: 4px;
  border: 1px solid var(--st-dock-title-border, #888);
  background: var(--st-dock-title-bg, #e3e3e3);
  color: var(--st-fg, #1f1f1f);
  box-shadow: 0 3px 10px rgba(0, 0, 0, 0.24);
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 13px;
  font-weight: 700;
  opacity: 0.92;
  transition: background 80ms ease, color 80ms ease, transform 80ms ease;
}

.st-wm-compass-btn.is-hot {
  background: var(--st-accent, #2f6fbf);
  color: #ffffff;
  border-color: var(--st-accent-hover, #245ca3);
  transform: scale(1.08);
  opacity: 1;
}

.st-wm-doctab-dragging {
  opacity: 0.5;
}
`;
  document.head.appendChild(style);
}

interface DropDecision {
  kind: 'dock' | 'tab' | 'float';
  zone: DockZone;
  targetPanelId?: PanelId;
  insertIndex?: number;
  previewRect: FloatRect;
}

interface CompassButton {
  el: HTMLDivElement;
  zone: 'left' | 'right' | 'bottom' | 'center';
  rect: FloatRect;
}

export function installStudioWindowManager(opts: StudioWindowManagerOptions = {}): StudioWindowManager {
  injectWindowMgmtStyles();

  const storageKey = opts.storageKey || STUDIO_WM_STORAGE_KEY;
  const workspaceEl = opts.workspaceEl ?? (document.getElementById('st-workspace') as HTMLElement | null);
  const leftCol = document.getElementById('st-left-col') as HTMLElement | null;
  const splitLeft = document.getElementById('st-split-left') as HTMLElement | null;
  const centerCol = workspaceEl?.querySelector('.st-center-col') as HTMLElement | null;
  const viewportWrap = document.getElementById('st-viewport-wrap') as HTMLElement | null;
  const splitOutput = document.getElementById('st-split-output') as HTMLElement | null;
  const rightCol = document.getElementById('st-right-col') as HTMLElement | null;
  const splitRight = document.getElementById('st-split-right') as HTMLElement | null;
  const splitProps = document.getElementById('st-split-props') as HTMLElement | null;
  const docStripEl = document.getElementById('st-docstrip') as HTMLElement | null;

  // Create dedicated bottom dock container inside .st-center-col and center dock inside #st-viewport-wrap
  let bottomDockEl = centerCol?.querySelector('.st-wm-bottom-dock') as HTMLElement | null;
  if (centerCol && !bottomDockEl) {
    bottomDockEl = document.createElement('div');
    bottomDockEl.className = 'st-wm-bottom-dock';
    bottomDockEl.id = 'st-wm-bottom-dock';
    bottomDockEl.hidden = true;
    centerCol.appendChild(bottomDockEl);
  }

  let centerDockEl = viewportWrap?.querySelector('.st-wm-center-dock') as HTMLElement | null;
  if (viewportWrap && !centerDockEl) {
    centerDockEl = document.createElement('div');
    centerDockEl.className = 'st-wm-center-dock';
    centerDockEl.id = 'st-wm-center-dock';
    centerDockEl.hidden = true;
    viewportWrap.appendChild(centerDockEl);
  }

  // Registry of real panel DOM elements
  const panelEls = new Map<PanelId, HTMLElement>();
  const tabGroupEls = new Map<string, HTMLElement>();
  const panelUserHidden = new Map<PanelId, boolean>();
  let topFloatZ: number = STUDIO_WM_CONSTANTS.FLOAT_BASE_Z;
  let internalMutation = false;
  let saveTimer: number | null = null;
  let destroyed = false;

  function discoverPanels(): void {
    for (const id of KNOWN_PANEL_IDS) {
      const spec = getSpec(id);
      const el = document.getElementById(spec.domId) as HTMLElement | null;
      if (el) {
        el.dataset.wmPanelId = id;
        panelEls.set(id, el);
        if (!panelUserHidden.has(id)) {
          panelUserHidden.set(id, el.hidden);
        }
      }
    }
    // Also discover any extra .st-dock-panel elements present in the DOM
    if (workspaceEl) {
      workspaceEl.querySelectorAll<HTMLElement>('.st-dock-panel').forEach((el) => {
        const existing = el.dataset.wmPanelId;
        if (existing && panelEls.has(existing)) return;
        const derived =
          existing ||
          el.id.replace(/^st-dock-/, '') ||
          el.querySelector<HTMLElement>('[data-close-dock]')?.dataset.closeDock ||
          '';
        if (derived && !panelEls.has(derived)) {
          el.dataset.wmPanelId = derived;
          panelEls.set(derived, el);
          panelUserHidden.set(derived, el.hidden);
        }
      });
    }
  }

  function loadLayout(): PersistedWindowLayout {
    const def = createDefaultLayout();
    try {
      const raw = window.localStorage.getItem(storageKey);
      if (!raw) return def;
      const parsed = JSON.parse(raw) as Partial<PersistedWindowLayout>;
      if (!parsed || parsed.version !== 1 || typeof parsed.panels !== 'object') return def;

      const merged: PersistedWindowLayout = {
        version: 1,
        leftWidth: clamp(
          Number(parsed.leftWidth ?? def.leftWidth),
          STUDIO_WM_CONSTANTS.MIN_LEFT_W,
          STUDIO_WM_CONSTANTS.MAX_LEFT_W,
        ),
        rightWidth: clamp(
          Number(parsed.rightWidth ?? def.rightWidth),
          STUDIO_WM_CONSTANTS.MIN_RIGHT_W,
          STUDIO_WM_CONSTANTS.MAX_RIGHT_W,
        ),
        bottomHeight: clamp(
          Number(parsed.bottomHeight ?? def.bottomHeight),
          STUDIO_WM_CONSTANTS.MIN_BOTTOM_H,
          STUDIO_WM_CONSTANTS.MAX_BOTTOM_H,
        ),
        panels: { ...def.panels },
        tabGroups: {},
      };

      for (const [id, p] of Object.entries(parsed.panels)) {
        if (!p || typeof p !== 'object') continue;
        const spec = getSpec(id);
        const zone: DockZone =
          p.zone === 'left' || p.zone === 'right' || p.zone === 'bottom' || p.zone === 'center' || p.zone === 'float'
            ? p.zone
            : spec.defaultZone;
        const lastDockedZone: 'left' | 'right' | 'bottom' =
          p.lastDockedZone === 'left' || p.lastDockedZone === 'right' || p.lastDockedZone === 'bottom'
            ? p.lastDockedZone
            : zone === 'left' || zone === 'right' || zone === 'bottom'
              ? zone
              : spec.defaultZone;
        merged.panels[id] = {
          zone,
          order: Number.isFinite(p.order) ? p.order : 0,
          groupId: typeof p.groupId === 'string' && p.groupId ? p.groupId : null,
          collapsed: Boolean(p.collapsed),
          weight: Number.isFinite(p.weight) && p.weight > 0 ? p.weight : 1,
          lastDockedZone,
          floatRect:
            p.floatRect &&
            Number.isFinite(p.floatRect.x) &&
            Number.isFinite(p.floatRect.y) &&
            Number.isFinite(p.floatRect.w) &&
            Number.isFinite(p.floatRect.h)
              ? {
                  x: p.floatRect.x,
                  y: p.floatRect.y,
                  w: Math.max(spec.minW, p.floatRect.w),
                  h: Math.max(spec.minH, p.floatRect.h),
                }
              : undefined,
        };
      }

      if (parsed.tabGroups && typeof parsed.tabGroups === 'object') {
        for (const [gid, g] of Object.entries(parsed.tabGroups)) {
          if (!g || !Array.isArray(g.panelIds)) continue;
          const validIds = g.panelIds.filter((pid) => typeof pid === 'string' && Boolean(merged.panels[pid]));
          if (validIds.length < 2) continue;
          const active = validIds.includes(g.activePanelId) ? g.activePanelId : validIds[0];
          const gZone: DockZone =
            g.zone === 'left' || g.zone === 'right' || g.zone === 'bottom' || g.zone === 'center' || g.zone === 'float'
              ? g.zone
              : 'right';
          merged.tabGroups[gid] = {
            id: gid,
            zone: gZone,
            order: Number.isFinite(g.order) ? g.order : 0,
            panelIds: validIds,
            activePanelId: active,
            weight: Number.isFinite(g.weight) && g.weight > 0 ? g.weight : 1,
            floatRect: g.floatRect ? { ...g.floatRect } : undefined,
          };
          for (const pid of validIds) {
            merged.panels[pid].groupId = gid;
            merged.panels[pid].zone = gZone;
          }
        }
      }

      // Clean any dangling groupId references
      for (const p of Object.values(merged.panels)) {
        if (p.groupId && !merged.tabGroups[p.groupId]) {
          p.groupId = null;
        }
      }
      return merged;
    } catch {
      return def;
    }
  }

  let layout: PersistedWindowLayout = loadLayout();

  function saveLayoutImmediate(): void {
    if (saveTimer !== null) {
      window.clearTimeout(saveTimer);
      saveTimer = null;
    }
    try {
      window.localStorage.setItem(storageKey, JSON.stringify(layout));
    } catch {
      // ignore quota / storage restrictions
    }
    opts.onLayoutChange?.(cloneLayout(layout));
  }

  function scheduleSave(): void {
    if (saveTimer !== null) window.clearTimeout(saveTimer);
    saveTimer = window.setTimeout(saveLayoutImmediate, 150);
  }

  function ensurePanelState(panelId: PanelId): PersistedPanelState {
    if (!layout.panels[panelId]) {
      const spec = getSpec(panelId);
      layout.panels[panelId] = {
        zone: spec.defaultZone,
        order: Object.keys(layout.panels).length,
        groupId: null,
        collapsed: false,
        weight: 1,
        lastDockedZone: spec.defaultZone,
      };
    }
    return layout.panels[panelId];
  }

  function getPanelTitle(panelId: PanelId): string {
    const el = panelEls.get(panelId);
    const titleSpan = el?.querySelector('.st-dock-titlebar > span');
    const txt = titleSpan?.textContent?.trim();
    return txt || getSpec(panelId).title;
  }

  function isPanelVisible(panelId: PanelId): boolean {
    const el = panelEls.get(panelId);
    if (!el) return false;
    return !(panelUserHidden.get(panelId) ?? el.hidden);
  }

  function clampFloatRect(rect: FloatRect, minW: number, minH: number): FloatRect {
    const vw = Math.max(640, window.innerWidth || 1280);
    const vh = Math.max(480, window.innerHeight || 720);
    const w = clamp(rect.w, minW, Math.max(minW, vw - 24));
    const h = clamp(rect.h, minH, Math.max(minH, vh - 56));
    const x = clamp(rect.x, 0, Math.max(0, vw - Math.min(w, 120)));
    const y = clamp(rect.y, 26, Math.max(26, vh - 40));
    return { x: Math.round(x), y: Math.round(y), w: Math.round(w), h: Math.round(h) };
  }

  function clampLayoutToViewport(): void {
    const wsRect = workspaceEl?.getBoundingClientRect();
    const wsW = wsRect && wsRect.width > 100 ? wsRect.width : window.innerWidth || 1280;
    const wsH = wsRect && wsRect.height > 100 ? wsRect.height : Math.max(400, (window.innerHeight || 720) - 168);

    const hasLeft = hasVisibleInZone('left');
    const hasRight = hasVisibleInZone('right');
    const hasBottom = hasVisibleInZone('bottom');

    const maxSideBudget = Math.max(
      STUDIO_WM_CONSTANTS.MIN_LEFT_W,
      wsW - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_W - (hasLeft ? STUDIO_WM_CONSTANTS.SPLITTER_V : 0) - (hasRight ? STUDIO_WM_CONSTANTS.SPLITTER_V : 0),
    );

    if (hasLeft && hasRight) {
      let lw = clamp(layout.leftWidth, STUDIO_WM_CONSTANTS.MIN_LEFT_W, STUDIO_WM_CONSTANTS.MAX_LEFT_W);
      let rw = clamp(layout.rightWidth, STUDIO_WM_CONSTANTS.MIN_RIGHT_W, STUDIO_WM_CONSTANTS.MAX_RIGHT_W);
      if (lw + rw > maxSideBudget) {
        const overflow = lw + rw - maxSideBudget;
        const rwShrink = Math.min(overflow * 0.5, rw - STUDIO_WM_CONSTANTS.MIN_RIGHT_W);
        rw -= rwShrink;
        const lwShrink = Math.min(overflow - rwShrink, lw - STUDIO_WM_CONSTANTS.MIN_LEFT_W);
        lw -= lwShrink;
        if (lw + rw > maxSideBudget) {
          rw = Math.max(140, maxSideBudget - lw);
        }
      }
      layout.leftWidth = Math.round(lw);
      layout.rightWidth = Math.round(rw);
    } else if (hasLeft) {
      layout.leftWidth = Math.round(
        clamp(layout.leftWidth, STUDIO_WM_CONSTANTS.MIN_LEFT_W, Math.min(STUDIO_WM_CONSTANTS.MAX_LEFT_W, maxSideBudget)),
      );
    } else if (hasRight) {
      layout.rightWidth = Math.round(
        clamp(layout.rightWidth, STUDIO_WM_CONSTANTS.MIN_RIGHT_W, Math.min(STUDIO_WM_CONSTANTS.MAX_RIGHT_W, maxSideBudget)),
      );
    }

    if (hasBottom) {
      const maxBottom = Math.max(
        STUDIO_WM_CONSTANTS.MIN_BOTTOM_H,
        Math.min(STUDIO_WM_CONSTANTS.MAX_BOTTOM_H, wsH - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_H - STUDIO_WM_CONSTANTS.SPLITTER_H),
      );
      layout.bottomHeight = Math.round(clamp(layout.bottomHeight, STUDIO_WM_CONSTANTS.MIN_BOTTOM_H, maxBottom));
    }

    for (const [id, p] of Object.entries(layout.panels)) {
      if (p.zone === 'float' && p.floatRect) {
        const spec = getSpec(id);
        p.floatRect = clampFloatRect(p.floatRect, spec.minW, spec.minH);
      }
    }
    for (const g of Object.values(layout.tabGroups)) {
      if (g.zone === 'float' && g.floatRect) {
        const minW = Math.max(...g.panelIds.map((pid) => getSpec(pid).minW));
        const minH = Math.max(...g.panelIds.map((pid) => getSpec(pid).minH)) + STUDIO_WM_CONSTANTS.TABBAR_H;
        g.floatRect = clampFloatRect(g.floatRect, minW, minH);
      }
    }
  }

  function hasVisibleInZone(zone: DockZone): boolean {
    for (const [id, p] of Object.entries(layout.panels)) {
      if (p.zone === zone && isPanelVisible(id)) return true;
    }
    return false;
  }

  function notifyViewportResize(): void {
    window.dispatchEvent(new Event('resize'));
  }

  // ---- Decorate every real .st-dock-panel with resize handles & collapse button ----
  function decoratePanel(panelId: PanelId, el: HTMLElement): void {
    if (!el.dataset.wmDecorated) {
      el.dataset.wmDecorated = '1';
      const edges: ResizeEdge[] = ['n', 's', 'e', 'w', 'nw', 'ne', 'sw', 'se'];
      for (const edge of edges) {
        const h = document.createElement('div');
        h.className = 'st-wm-resize-handle';
        h.dataset.edge = edge;
        h.dataset.wmPanel = panelId;
        h.addEventListener('pointerdown', (ev) => onPanelEdgeResizeStart(ev, panelId, edge));
        el.appendChild(h);
      }

      const titlebar = el.querySelector('.st-dock-titlebar') as HTMLElement | null;
      if (titlebar) {
        const closeBtn = titlebar.querySelector('.st-dock-close') as HTMLElement | null;
        if (!titlebar.querySelector('.st-wm-collapse-btn')) {
          const collapseBtn = document.createElement('button');
          collapseBtn.type = 'button';
          collapseBtn.className = 'st-wm-collapse-btn';
          collapseBtn.title = 'Collapse / Expand Panel';
          collapseBtn.textContent = '▾';
          collapseBtn.addEventListener('click', (ev) => {
            ev.stopPropagation();
            const st = ensurePanelState(panelId);
            setPanelCollapsed(panelId, !st.collapsed);
          });
          if (closeBtn) {
            const actions = document.createElement('span');
            actions.className = 'st-wm-title-actions';
            titlebar.insertBefore(actions, closeBtn);
            actions.appendChild(collapseBtn);
            actions.appendChild(closeBtn);
          } else {
            titlebar.appendChild(collapseBtn);
          }
        }

        titlebar.addEventListener('pointerdown', (ev) => onTitlebarPointerDown(ev, panelId));
        titlebar.addEventListener('dblclick', (ev) => {
          if ((ev.target as HTMLElement | null)?.closest('button, input, select')) return;
          togglePanelFloat(panelId);
        });
      }

      el.addEventListener('pointerdown', () => {
        const st = ensurePanelState(panelId);
        if (st.zone === 'float') {
          topFloatZ += 1;
          const host = st.groupId ? tabGroupEls.get(st.groupId) : el;
          if (host) host.style.zIndex = String(topFloatZ);
        }
      });
    }
  }

  // ---- Zone Rendering & Reconciliation ----
  type ZoneItem =
    | { kind: 'panel'; id: PanelId; order: number; weight: number }
    | { kind: 'group'; id: string; order: number; weight: number };

  function getZoneItems(zone: DockZone): ZoneItem[] {
    const items: ZoneItem[] = [];
    const seenGroups = new Set<string>();

    for (const [id, p] of Object.entries(layout.panels)) {
      if (p.zone !== zone) continue;
      if (!panelEls.has(id)) continue;
      if (p.groupId && layout.tabGroups[p.groupId]) {
        if (seenGroups.has(p.groupId)) continue;
        const g = layout.tabGroups[p.groupId];
        const anyVis = g.panelIds.some((pid) => isPanelVisible(pid));
        if (!anyVis) continue;
        seenGroups.add(p.groupId);
        items.push({ kind: 'group', id: g.id, order: g.order, weight: g.weight });
      } else {
        if (!isPanelVisible(id)) continue;
        items.push({ kind: 'panel', id, order: p.order, weight: p.weight });
      }
    }

    items.sort((a, b) => a.order - b.order);
    return items;
  }

  function ensureTabGroupEl(groupId: string): HTMLElement {
    let el = tabGroupEls.get(groupId);
    if (!el) {
      el = document.createElement('div');
      el.className = 'st-wm-tabgroup';
      el.dataset.wmGroupId = groupId;
      const body = document.createElement('div');
      body.className = 'st-wm-tabgroup-body';
      const bar = document.createElement('div');
      bar.className = 'st-wm-tabbar';
      bar.setAttribute('role', 'tablist');
      el.appendChild(body);
      el.appendChild(bar);
      tabGroupEls.set(groupId, el);
    }
    return el;
  }

  function renderTabGroup(group: PersistedTabGroup): HTMLElement {
    const groupEl = ensureTabGroupEl(group.id);
    const bodyEl = groupEl.querySelector('.st-wm-tabgroup-body') as HTMLElement;
    const barEl = groupEl.querySelector('.st-wm-tabbar') as HTMLElement;

    const visibleIds = group.panelIds.filter((pid) => panelEls.has(pid) && isPanelVisible(pid));
    if (!visibleIds.includes(group.activePanelId) && visibleIds.length > 0) {
      group.activePanelId = visibleIds[0];
    }

    for (const pid of group.panelIds) {
      const pEl = panelEls.get(pid);
      if (!pEl) continue;
      pEl.classList.remove('st-wm-floating');
      pEl.style.position = '';
      pEl.style.left = '';
      pEl.style.top = '';
      pEl.style.width = '';
      pEl.style.height = '';
      pEl.style.zIndex = '';
      pEl.classList.toggle('st-wm-tab-inactive', pid !== group.activePanelId);
      if (pEl.parentElement !== bodyEl) {
        bodyEl.appendChild(pEl);
      }
    }

    // Rebuild tab bar buttons
    barEl.innerHTML = '';
    for (const pid of visibleIds) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = `st-wm-tab${pid === group.activePanelId ? ' is-active' : ''}`;
      btn.setAttribute('role', 'tab');
      btn.setAttribute('aria-selected', pid === group.activePanelId ? 'true' : 'false');
      btn.dataset.wmTabPanel = pid;
      btn.dataset.wmTabGroup = group.id;
      btn.textContent = getPanelTitle(pid);
      btn.addEventListener('pointerdown', (ev) => onTabPointerDown(ev, group.id, pid, barEl, btn));
      barEl.appendChild(btn);
    }

    groupEl.hidden = visibleIds.length === 0;
    return groupEl;
  }

  function clearDynamicSplitters(container: HTMLElement): void {
    container.querySelectorAll(':scope > .st-wm-dyn-split-h, :scope > .st-wm-dyn-split-v').forEach((n) => n.remove());
  }

  function createDynamicSplitter(
    orientation: 'h' | 'v',
    container: HTMLElement,
    zone: 'left' | 'right' | 'bottom',
    itemA: ZoneItem,
    itemB: ZoneItem,
  ): HTMLElement {
    const sp = document.createElement('div');
    sp.className = orientation === 'h' ? 'st-wm-dyn-split-h' : 'st-wm-dyn-split-v';
    sp.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
      const rect = container.getBoundingClientRect();
      const totalSpan = orientation === 'h' ? rect.height : rect.width;
      if (totalSpan < 80) return;

      const startPos = orientation === 'h' ? ev.clientY : ev.clientX;
      const wA = getItemWeight(itemA);
      const wB = getItemWeight(itemB);
      const sumW = wA + wB;
      const items = getZoneItems(zone);
      const totalWeight = items.reduce((acc, it) => acc + getItemWeight(it), 0) || 1;
      const pairPx = (sumW / totalWeight) * totalSpan;
      if (pairPx < 40) return;

      const onMove = (me: PointerEvent) => {
        const delta = (orientation === 'h' ? me.clientY : me.clientX) - startPos;
        const fracA = clamp((wA / sumW) * pairPx + delta, 80, pairPx - 80) / pairPx;
        setItemWeight(itemA, Math.max(0.15, sumW * fracA));
        setItemWeight(itemB, Math.max(0.15, sumW * (1 - fracA)));
        applyZoneFlexWeights(zone, items);
        notifyViewportResize();
      };
      const onUp = () => {
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
    });
    return sp;
  }

  function getItemWeight(item: ZoneItem): number {
    if (item.kind === 'group') return layout.tabGroups[item.id]?.weight ?? 1;
    return layout.panels[item.id]?.weight ?? 1;
  }

  function setItemWeight(item: ZoneItem, w: number): void {
    if (item.kind === 'group') {
      if (layout.tabGroups[item.id]) layout.tabGroups[item.id].weight = w;
    } else if (layout.panels[item.id]) {
      layout.panels[item.id].weight = w;
    }
  }

  function getItemElement(item: ZoneItem): HTMLElement | null {
    return item.kind === 'group' ? tabGroupEls.get(item.id) ?? null : panelEls.get(item.id) ?? null;
  }

  function applyZoneFlexWeights(zone: 'left' | 'right' | 'bottom', items: ZoneItem[]): void {
    const total = items.reduce((acc, it) => acc + getItemWeight(it), 0) || 1;
    for (const item of items) {
      const el = getItemElement(item);
      if (!el) continue;
      if (item.kind === 'panel' && layout.panels[item.id]?.collapsed) {
        continue;
      }
      const pct = (getItemWeight(item) / total) * 100;
      el.style.flex = `1 1 ${pct.toFixed(2)}%`;
      if (zone === 'bottom') {
        el.style.height = '100%';
      } else {
        el.style.height = '';
      }
    }
  }

  function mountDockedZone(
    zone: 'left' | 'right' | 'bottom' | 'center',
    container: HTMLElement | null,
    orientation: 'h' | 'v',
  ): boolean {
    if (!container) return false;
    clearDynamicSplitters(container);

    const items = getZoneItems(zone);
    // Keep original #st-split-props hidden when window manager owns splitters
    if (zone === 'right' && splitProps) {
      splitProps.hidden = true;
    }

    for (let i = 0; i < items.length; i++) {
      const item = items[i];
      let el: HTMLElement | null = null;
      if (item.kind === 'group') {
        const g = layout.tabGroups[item.id];
        el = renderTabGroup(g);
        el.classList.remove('st-wm-floating');
        el.style.position = '';
        el.style.left = '';
        el.style.top = '';
        el.style.width = '';
        el.style.height = '';
        el.style.zIndex = '';
      } else {
        el = panelEls.get(item.id) ?? null;
        if (el) {
          el.classList.remove('st-wm-floating', 'st-wm-tab-inactive');
          el.style.position = '';
          el.style.left = '';
          el.style.top = '';
          el.style.width = '';
          el.style.zIndex = '';
          const st = ensurePanelState(item.id);
          el.classList.toggle('st-wm-collapsed', st.collapsed);
          const cBtn = el.querySelector('.st-wm-collapse-btn');
          if (cBtn) cBtn.textContent = st.collapsed ? '▸' : '▾';
        }
      }
      if (!el) continue;

      if (i > 0 && zone !== 'center') {
        container.appendChild(createDynamicSplitter(orientation, container, zone, items[i - 1], item));
      }
      container.appendChild(el);
    }

    if (zone !== 'center') {
      applyZoneFlexWeights(zone, items);
    }
    return items.length > 0;
  }

  function mountFloatingItems(): void {
    const items = getZoneItems('float');
    for (const item of items) {
      if (item.kind === 'group') {
        const g = layout.tabGroups[item.id];
        const gEl = renderTabGroup(g);
        const minW = Math.max(...g.panelIds.map((pid) => getSpec(pid).minW));
        const minH = Math.max(...g.panelIds.map((pid) => getSpec(pid).minH)) + STUDIO_WM_CONSTANTS.TABBAR_H;
        const rect = clampFloatRect(
          g.floatRect ?? { x: 180, y: 160, w: Math.max(minW, 300), h: Math.max(minH, 320) },
          minW,
          minH,
        );
        g.floatRect = rect;
        gEl.classList.add('st-wm-floating');
        gEl.style.left = `${rect.x}px`;
        gEl.style.top = `${rect.y}px`;
        gEl.style.width = `${rect.w}px`;
        gEl.style.height = `${rect.h}px`;
        gEl.style.flex = '';
        if (!gEl.style.zIndex) {
          topFloatZ += 1;
          gEl.style.zIndex = String(topFloatZ);
        }
        if (gEl.parentElement !== document.body) {
          document.body.appendChild(gEl);
        }
      } else {
        const pEl = panelEls.get(item.id);
        const pState = layout.panels[item.id];
        if (!pEl || !pState) continue;
        const spec = getSpec(item.id);
        const rect = clampFloatRect(
          pState.floatRect ?? { x: 160, y: 150, w: spec.defaultW, h: spec.defaultH },
          spec.minW,
          spec.minH,
        );
        pState.floatRect = rect;
        pEl.classList.remove('st-wm-tab-inactive');
        pEl.classList.add('st-wm-floating');
        pEl.classList.toggle('st-wm-collapsed', pState.collapsed);
        const cBtn = pEl.querySelector('.st-wm-collapse-btn');
        if (cBtn) cBtn.textContent = pState.collapsed ? '▸' : '▾';
        pEl.style.left = `${rect.x}px`;
        pEl.style.top = `${rect.y}px`;
        pEl.style.width = `${rect.w}px`;
        pEl.style.height = pState.collapsed ? `${STUDIO_WM_CONSTANTS.TITLEBAR_H}px` : `${rect.h}px`;
        pEl.style.flex = '';
        if (!pEl.style.zIndex) {
          topFloatZ += 1;
          pEl.style.zIndex = String(topFloatZ);
        }
        if (pEl.parentElement !== document.body) {
          document.body.appendChild(pEl);
        }
      }
    }
  }

  function cleanupOrphanedTabGroups(): void {
    for (const [gid, g] of Object.entries(layout.tabGroups)) {
      g.panelIds = g.panelIds.filter((pid) => Boolean(layout.panels[pid]));
      if (g.panelIds.length < 2) {
        // Dissolve single-panel tab group back to standalone panel
        if (g.panelIds.length === 1) {
          const solo = layout.panels[g.panelIds[0]];
          if (solo) {
            solo.groupId = null;
            solo.zone = g.zone;
            solo.order = g.order;
            if (g.zone === 'float' && g.floatRect) solo.floatRect = { ...g.floatRect };
          }
        }
        delete layout.tabGroups[gid];
        const gEl = tabGroupEls.get(gid);
        if (gEl) {
          gEl.remove();
          tabGroupEls.delete(gid);
        }
      }
    }
  }

  function applyLayoutToDom(): void {
    if (destroyed) return;
    internalMutation = true;
    try {
      discoverPanels();
      for (const [id, el] of panelEls) {
        ensurePanelState(id);
        decoratePanel(id, el);
        // Keep hidden panels out of floating body visibility
        el.hidden = !isPanelVisible(id);
      }

      cleanupOrphanedTabGroups();
      clampLayoutToViewport();

      const hasLeft = mountDockedZone('left', leftCol, 'h');
      const hasRight = mountDockedZone('right', rightCol, 'h');
      const hasBottom = mountDockedZone('bottom', bottomDockEl, 'v');
      const hasCenter = mountDockedZone('center', centerDockEl, 'h');
      mountFloatingItems();

      if (leftCol) {
        leftCol.hidden = !hasLeft;
        leftCol.style.flexBasis = `${layout.leftWidth}px`;
        leftCol.style.width = `${layout.leftWidth}px`;
      }
      if (splitLeft) splitLeft.hidden = !hasLeft;

      if (rightCol) {
        rightCol.hidden = !hasRight;
        rightCol.style.flexBasis = `${layout.rightWidth}px`;
        rightCol.style.width = `${layout.rightWidth}px`;
      }
      if (splitRight) splitRight.hidden = !hasRight;

      if (bottomDockEl) {
        bottomDockEl.hidden = !hasBottom;
        bottomDockEl.style.flexBasis = `${layout.bottomHeight}px`;
        bottomDockEl.style.height = `${layout.bottomHeight}px`;
      }
      if (splitOutput) splitOutput.hidden = !hasBottom;

      if (centerDockEl) {
        centerDockEl.hidden = !hasCenter;
      }

      document.documentElement.style.setProperty('--st-left-dock-width', `${layout.leftWidth}px`);
      document.documentElement.style.setProperty('--st-right-dock-width', `${layout.rightWidth}px`);
    } finally {
      internalMutation = false;
    }
  }

  // ---- Column Splitters (take over resizing so sizes persist & respect 1280x720 clamping) ----
  const splitterCleanups: Array<() => void> = [];

  function bindColumnSplitter(
    el: HTMLElement | null,
    axis: 'left' | 'right' | 'bottom',
  ): void {
    if (!el) return;
    const handler = (ev: PointerEvent) => {
      ev.preventDefault();
      ev.stopImmediatePropagation();
      const startX = ev.clientX;
      const startY = ev.clientY;
      const startVal =
        axis === 'left' ? layout.leftWidth : axis === 'right' ? layout.rightWidth : layout.bottomHeight;

      const onMove = (me: PointerEvent) => {
        if (axis === 'left') {
          layout.leftWidth = startVal + (me.clientX - startX);
        } else if (axis === 'right') {
          layout.rightWidth = startVal - (me.clientX - startX);
        } else {
          layout.bottomHeight = startVal - (me.clientY - startY);
        }
        clampLayoutToViewport();
        if (axis === 'left' && leftCol) {
          leftCol.style.flexBasis = `${layout.leftWidth}px`;
          leftCol.style.width = `${layout.leftWidth}px`;
          document.documentElement.style.setProperty('--st-left-dock-width', `${layout.leftWidth}px`);
        } else if (axis === 'right' && rightCol) {
          rightCol.style.flexBasis = `${layout.rightWidth}px`;
          rightCol.style.width = `${layout.rightWidth}px`;
          document.documentElement.style.setProperty('--st-right-dock-width', `${layout.rightWidth}px`);
        } else if (axis === 'bottom' && bottomDockEl) {
          bottomDockEl.style.flexBasis = `${layout.bottomHeight}px`;
          bottomDockEl.style.height = `${layout.bottomHeight}px`;
        }
        notifyViewportResize();
      };
      const onUp = () => {
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
    };
    el.addEventListener('pointerdown', handler, true);
    splitterCleanups.push(() => el.removeEventListener('pointerdown', handler, true));
  }

  bindColumnSplitter(splitLeft, 'left');
  bindColumnSplitter(splitRight, 'right');
  bindColumnSplitter(splitOutput, 'bottom');

  // ---- Per-Panel Edge Resize (Docked & Floating) ----
  function onPanelEdgeResizeStart(ev: PointerEvent, panelId: PanelId, edge: ResizeEdge): void {
    if (ev.button !== 0) return;
    ev.preventDefault();
    ev.stopPropagation();

    const st = ensurePanelState(panelId);
    const spec = getSpec(panelId);
    const startX = ev.clientX;
    const startY = ev.clientY;

    if (st.zone === 'float') {
      const host = st.groupId ? tabGroupEls.get(st.groupId) : panelEls.get(panelId);
      if (!host) return;
      const g = st.groupId ? layout.tabGroups[st.groupId] : null;
      const minW = g ? Math.max(...g.panelIds.map((pid) => getSpec(pid).minW)) : spec.minW;
      const minH = g
        ? Math.max(...g.panelIds.map((pid) => getSpec(pid).minH)) + STUDIO_WM_CONSTANTS.TABBAR_H
        : spec.minH;

      const r0 = host.getBoundingClientRect();
      const base: FloatRect = { x: r0.left, y: r0.top, w: r0.width, h: r0.height };

      const onMove = (me: PointerEvent) => {
        const dx = me.clientX - startX;
        const dy = me.clientY - startY;
        let { x, y, w, h } = base;
        if (edge.includes('e')) w = base.w + dx;
        if (edge.includes('s')) h = base.h + dy;
        if (edge.includes('w')) {
          const nextW = Math.max(minW, base.w - dx);
          x = base.x + (base.w - nextW);
          w = nextW;
        }
        if (edge.includes('n')) {
          const nextH = Math.max(minH, base.h - dy);
          y = base.y + (base.h - nextH);
          h = nextH;
        }
        const next = clampFloatRect({ x, y, w, h }, minW, minH);
        if (g) g.floatRect = next;
        else st.floatRect = next;
        host.style.left = `${next.x}px`;
        host.style.top = `${next.y}px`;
        host.style.width = `${next.w}px`;
        host.style.height = `${next.h}px`;
      };
      const onUp = () => {
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
      return;
    }

    // Docked edge resizing: map outer edges to column width/height, inner edges to sibling split weights
    if (st.zone === 'left' && edge === 'e') {
      const startW = layout.leftWidth;
      const onMove = (me: PointerEvent) => {
        layout.leftWidth = startW + (me.clientX - startX);
        clampLayoutToViewport();
        if (leftCol) {
          leftCol.style.flexBasis = `${layout.leftWidth}px`;
          leftCol.style.width = `${layout.leftWidth}px`;
        }
        notifyViewportResize();
      };
      const onUp = () => {
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
    } else if (st.zone === 'right' && edge === 'w') {
      const startW = layout.rightWidth;
      const onMove = (me: PointerEvent) => {
        layout.rightWidth = startW - (me.clientX - startX);
        clampLayoutToViewport();
        if (rightCol) {
          rightCol.style.flexBasis = `${layout.rightWidth}px`;
          rightCol.style.width = `${layout.rightWidth}px`;
        }
        notifyViewportResize();
      };
      const onUp = () => {
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
    } else if (st.zone === 'bottom' && edge === 'n') {
      const startH = layout.bottomHeight;
      const onMove = (me: PointerEvent) => {
        layout.bottomHeight = startH - (me.clientY - startY);
        clampLayoutToViewport();
        if (bottomDockEl) {
          bottomDockEl.style.flexBasis = `${layout.bottomHeight}px`;
          bottomDockEl.style.height = `${layout.bottomHeight}px`;
        }
        notifyViewportResize();
      };
      const onUp = () => {
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
    } else if ((st.zone === 'left' || st.zone === 'right') && (edge === 'n' || edge === 's')) {
      resizeSiblingInZone(st.zone, panelId, edge === 'n' ? -1 : 1, startY, 'h');
    } else if (st.zone === 'bottom' && (edge === 'w' || edge === 'e')) {
      resizeSiblingInZone('bottom', panelId, edge === 'w' ? -1 : 1, startX, 'v');
    }
  }

  function resizeSiblingInZone(
    zone: 'left' | 'right' | 'bottom',
    panelId: PanelId,
    dir: -1 | 1,
    startCoord: number,
    orientation: 'h' | 'v',
  ): void {
    const items = getZoneItems(zone);
    const st = ensurePanelState(panelId);
    const idx = items.findIndex((it) => (st.groupId ? it.kind === 'group' && it.id === st.groupId : it.kind === 'panel' && it.id === panelId));
    const neighborIdx = idx + dir;
    if (idx < 0 || neighborIdx < 0 || neighborIdx >= items.length) return;

    const first = dir < 0 ? items[neighborIdx] : items[idx];
    const second = dir < 0 ? items[idx] : items[neighborIdx];
    const container = zone === 'left' ? leftCol : zone === 'right' ? rightCol : bottomDockEl;
    if (!container) return;

    const rect = container.getBoundingClientRect();
    const totalSpan = orientation === 'h' ? rect.height : rect.width;
    const wA = getItemWeight(first);
    const wB = getItemWeight(second);
    const sumW = wA + wB;
    const totalWeight = items.reduce((acc, it) => acc + getItemWeight(it), 0) || 1;
    const pairPx = (sumW / totalWeight) * totalSpan;
    if (pairPx < 40) return;

    const onMove = (me: PointerEvent) => {
      const delta = (orientation === 'h' ? me.clientY : me.clientX) - startCoord;
      const fracA = clamp((wA / sumW) * pairPx + delta, 80, pairPx - 80) / pairPx;
      setItemWeight(first, Math.max(0.15, sumW * fracA));
      setItemWeight(second, Math.max(0.15, sumW * (1 - fracA)));
      applyZoneFlexWeights(zone, items);
      notifyViewportResize();
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
      saveLayoutImmediate();
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  }

  // ---- Drag to Move (Ghost, Dock Compass, Drop Preview, Snap, Escape Cancel) ----
  function createCompass(): { root: HTMLDivElement; buttons: CompassButton[] } {
    const root = document.createElement('div');
    root.className = 'st-wm-compass';
    const wsRect = workspaceEl?.getBoundingClientRect() ?? {
      left: 0,
      top: 146,
      width: window.innerWidth,
      height: window.innerHeight - 170,
      right: window.innerWidth,
      bottom: window.innerHeight - 24,
    };
    const cx = wsRect.left + wsRect.width / 2;
    const cy = wsRect.top + wsRect.height / 2;
    const size = 32;

    const defs: Array<{ zone: 'left' | 'right' | 'bottom' | 'center'; x: number; y: number; glyph: string }> = [
      { zone: 'left', x: wsRect.left + 18, y: cy - size / 2, glyph: '◧' },
      { zone: 'right', x: wsRect.right - 18 - size, y: cy - size / 2, glyph: '◨' },
      { zone: 'bottom', x: cx - size / 2, y: wsRect.bottom - 18 - size, glyph: '⬓' },
      { zone: 'center', x: cx - size / 2, y: cy - size / 2, glyph: '▣' },
    ];

    const buttons: CompassButton[] = defs.map((d) => {
      const btn = document.createElement('div');
      btn.className = 'st-wm-compass-btn';
      btn.style.left = `${Math.round(d.x)}px`;
      btn.style.top = `${Math.round(d.y)}px`;
      btn.textContent = d.glyph;
      root.appendChild(btn);
      return {
        el: btn,
        zone: d.zone,
        rect: { x: d.x, y: d.y, w: size, h: size },
      };
    });

    document.body.appendChild(root);
    return { root, buttons };
  }

  function pointInRect(px: number, py: number, r: { left: number; top: number; right: number; bottom: number }): boolean {
    return px >= r.left && px <= r.right && py >= r.top && py <= r.bottom;
  }

  function computeDropDecision(
    dragPanelId: PanelId,
    clientX: number,
    clientY: number,
    offsetX: number,
    offsetY: number,
    ghostW: number,
    ghostH: number,
    compassBtns: CompassButton[],
  ): DropDecision {
    const wsRect = workspaceEl?.getBoundingClientRect() ?? {
      left: 0,
      top: 146,
      width: window.innerWidth,
      height: window.innerHeight - 170,
      right: window.innerWidth,
      bottom: window.innerHeight - 24,
    };

    // 1. Direct hit on dock compass buttons
    for (const cb of compassBtns) {
      const hit =
        clientX >= cb.rect.x - 6 &&
        clientX <= cb.rect.x + cb.rect.w + 6 &&
        clientY >= cb.rect.y - 6 &&
        clientY <= cb.rect.y + cb.rect.h + 6;
      cb.el.classList.toggle('is-hot', hit);
      if (hit) {
        if (cb.zone === 'left') {
          return {
            kind: 'dock',
            zone: 'left',
            previewRect: { x: wsRect.left, y: wsRect.top, w: layout.leftWidth, h: wsRect.height },
          };
        }
        if (cb.zone === 'right') {
          return {
            kind: 'dock',
            zone: 'right',
            previewRect: {
              x: wsRect.right - layout.rightWidth,
              y: wsRect.top,
              w: layout.rightWidth,
              h: wsRect.height,
            },
          };
        }
        if (cb.zone === 'bottom') {
          const cRect = centerCol?.getBoundingClientRect() ?? wsRect;
          return {
            kind: 'dock',
            zone: 'bottom',
            previewRect: {
              x: cRect.left,
              y: cRect.bottom - layout.bottomHeight,
              w: cRect.width,
              h: layout.bottomHeight,
            },
          };
        }
        if (cb.zone === 'center') {
          const vRect = viewportWrap?.getBoundingClientRect() ?? wsRect;
          return {
            kind: 'dock',
            zone: 'center',
            previewRect: { x: vRect.left, y: vRect.top, w: vRect.width, h: vRect.height },
          };
        }
      }
    }

    // 2. Hit existing visible panel for TAB-GROUPING or stacked dock insertion
    for (const [otherId, otherEl] of panelEls) {
      if (otherId === dragPanelId || !isPanelVisible(otherId)) continue;
      if (otherEl.classList.contains('st-wm-tab-inactive')) continue;
      const r = otherEl.getBoundingClientRect();
      if (r.width < 20 || r.height < 20) continue;
      if (!pointInRect(clientX, clientY, r)) continue;

      const otherState = ensurePanelState(otherId);
      const relY = clientY - r.top;
      const edgeBand = Math.min(STUDIO_WM_CONSTANTS.PANEL_TAB_EDGE_PX, r.height * 0.25);

      // Dropping onto titlebar, panel edge tab zone, or inner center joins that panel's tab group
      if (otherState.zone === 'float' || (relY >= 0 && relY <= edgeBand) || (relY > r.height * 0.25 && relY < r.height * 0.75)) {
        return {
          kind: 'tab',
          zone: otherState.zone,
          targetPanelId: otherId,
          previewRect: { x: r.left + 3, y: r.top + 3, w: r.width - 6, h: r.height - 6 },
        };
      }

      // Top / bottom quarter of a docked panel splits vertically in that dock
      if (otherState.zone === 'left' || otherState.zone === 'right') {
        const before = relY < r.height / 2;
        return {
          kind: 'dock',
          zone: otherState.zone,
          insertIndex: before ? otherState.order : otherState.order + 1,
          previewRect: {
            x: r.left,
            y: before ? r.top : r.top + r.height / 2,
            w: r.width,
            h: r.height / 2,
          },
        };
      }
    }

    // 3. Workspace outer edge snap zones (Left, Right, Bottom)
    if (clientY >= wsRect.top && clientY <= wsRect.bottom) {
      if (clientX >= wsRect.left && clientX <= wsRect.left + STUDIO_WM_CONSTANTS.DOCK_EDGE_SNAP_PX) {
        return {
          kind: 'dock',
          zone: 'left',
          previewRect: { x: wsRect.left, y: wsRect.top, w: layout.leftWidth, h: wsRect.height },
        };
      }
      if (clientX <= wsRect.right && clientX >= wsRect.right - STUDIO_WM_CONSTANTS.DOCK_EDGE_SNAP_PX) {
        return {
          kind: 'dock',
          zone: 'right',
          previewRect: {
            x: wsRect.right - layout.rightWidth,
            y: wsRect.top,
            w: layout.rightWidth,
            h: wsRect.height,
          },
        };
      }
      const cRect = centerCol?.getBoundingClientRect() ?? wsRect;
      if (
        clientX >= cRect.left &&
        clientX <= cRect.right &&
        clientY >= cRect.bottom - STUDIO_WM_CONSTANTS.BOTTOM_EDGE_SNAP_PX
      ) {
        return {
          kind: 'dock',
          zone: 'bottom',
          previewRect: {
            x: cRect.left,
            y: cRect.bottom - layout.bottomHeight,
            w: cRect.width,
            h: layout.bottomHeight,
          },
        };
      }
    }

    // 4. Default: Float at pointer position
    const spec = getSpec(dragPanelId);
    const rect = clampFloatRect(
      { x: clientX - offsetX, y: clientY - offsetY, w: ghostW, h: ghostH },
      spec.minW,
      spec.minH,
    );
    return {
      kind: 'float',
      zone: 'float',
      previewRect: rect,
    };
  }

  function startPanelDrag(
    panelId: PanelId,
    startX: number,
    startY: number,
    immediate = false,
  ): void {
    const panelEl = panelEls.get(panelId);
    if (!panelEl) return;

    const st = ensurePanelState(panelId);
    const spec = getSpec(panelId);
    const rect0 = panelEl.getBoundingClientRect();
    const ghostW = Math.max(spec.minW, Math.min(rect0.width || spec.defaultW, 420));
    const ghostH = Math.max(spec.minH, Math.min(rect0.height || spec.defaultH, 420));
    const offsetX = clamp(startX - rect0.left, 16, ghostW - 24);
    const offsetY = clamp(startY - rect0.top, 6, STUDIO_WM_CONSTANTS.TITLEBAR_H - 2);

    let active = immediate;
    let ghostEl: HTMLDivElement | null = null;
    let previewEl: HTMLDivElement | null = null;
    let compass: { root: HTMLDivElement; buttons: CompassButton[] } | null = null;
    let lastDecision: DropDecision | null = null;

    function activateDrag(cx: number, cy: number): void {
      active = true;
      panelEl!.classList.add('st-wm-dragging');

      ghostEl = document.createElement('div');
      ghostEl.className = 'st-wm-ghost';
      ghostEl.style.width = `${Math.round(ghostW)}px`;
      ghostEl.style.height = `${Math.round(ghostH)}px`;
      const gt = document.createElement('div');
      gt.className = 'st-wm-ghost-title';
      gt.textContent = getPanelTitle(panelId);
      ghostEl.appendChild(gt);
      document.body.appendChild(ghostEl);

      previewEl = document.createElement('div');
      previewEl.className = 'st-wm-drop-preview';
      document.body.appendChild(previewEl);

      compass = createCompass();
      updateDrag(cx, cy);
    }

    function updateDrag(cx: number, cy: number): void {
      if (!ghostEl || !previewEl || !compass) return;
      ghostEl.style.left = `${Math.round(cx - offsetX)}px`;
      ghostEl.style.top = `${Math.round(cy - offsetY)}px`;

      const decision = computeDropDecision(panelId, cx, cy, offsetX, offsetY, ghostW, ghostH, compass.buttons);
      lastDecision = decision;

      if (decision.kind === 'float') {
        previewEl.style.display = 'none';
      } else {
        previewEl.style.display = 'block';
        previewEl.style.left = `${Math.round(decision.previewRect.x)}px`;
        previewEl.style.top = `${Math.round(decision.previewRect.y)}px`;
        previewEl.style.width = `${Math.round(decision.previewRect.w)}px`;
        previewEl.style.height = `${Math.round(decision.previewRect.h)}px`;
      }
    }

    function cleanup(): void {
      panelEl?.classList.remove('st-wm-dragging');
      ghostEl?.remove();
      previewEl?.remove();
      compass?.root.remove();
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
      window.removeEventListener('pointercancel', onCancel);
      window.removeEventListener('keydown', onKeyDown, true);
    }

    const onKeyDown = (ke: KeyboardEvent) => {
      if (ke.key === 'Escape') {
        ke.preventDefault();
        ke.stopPropagation();
        cleanup();
      }
    };

    const onCancel = () => {
      cleanup();
    };

    const onMove = (me: PointerEvent) => {
      if (!active) {
        if (Math.hypot(me.clientX - startX, me.clientY - startY) < STUDIO_WM_CONSTANTS.DRAG_THRESHOLD_PX) {
          return;
        }
        activateDrag(me.clientX, me.clientY);
      } else {
        updateDrag(me.clientX, me.clientY);
      }
    };

    const onUp = () => {
      const committed = active ? lastDecision : null;
      cleanup();
      if (!committed) return;

      if (committed.kind === 'tab' && committed.targetPanelId) {
        tabPanelInto(panelId, committed.targetPanelId);
      } else if (committed.kind === 'dock' && committed.zone !== 'float') {
        dockPanel(panelId, committed.zone, committed.insertIndex);
      } else {
        floatPanel(panelId, committed.previewRect);
      }
    };

    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
    window.addEventListener('pointercancel', onCancel);
    window.addEventListener('keydown', onKeyDown, true);

    if (immediate) {
      activateDrag(startX, startY);
    }
  }

  function onTitlebarPointerDown(ev: PointerEvent, panelId: PanelId): void {
    if (ev.button !== 0) return;
    if ((ev.target as HTMLElement | null)?.closest('button, input, select, a')) return;
    ev.preventDefault();
    startPanelDrag(panelId, ev.clientX, ev.clientY, false);
  }

  // ---- Tab Bar Interaction: Click to Activate, Horizontal Drag to Reorder, Vertical Drag to Detach ----
  function onTabPointerDown(
    ev: PointerEvent,
    groupId: string,
    panelId: PanelId,
    barEl: HTMLElement,
    tabBtn: HTMLButtonElement,
  ): void {
    if (ev.button !== 0) return;
    ev.preventDefault();
    ev.stopPropagation();

    const startX = ev.clientX;
    const startY = ev.clientY;
    let reordering = false;
    let insertMarker: HTMLDivElement | null = null;
    let targetIdx = -1;

    const cleanup = () => {
      tabBtn.classList.remove('is-reordering');
      insertMarker?.remove();
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
      window.removeEventListener('pointercancel', onCancel);
    };

    const onMove = (me: PointerEvent) => {
      const dx = me.clientX - startX;
      const dy = me.clientY - startY;

      // Vertical drag out of tab bar detaches panel into full window drag
      if (Math.abs(dy) >= STUDIO_WM_CONSTANTS.TAB_DETACH_THRESHOLD_PX) {
        cleanup();
        detachPanelFromGroup(panelId);
        startPanelDrag(panelId, me.clientX, me.clientY, true);
        return;
      }

      if (!reordering && Math.abs(dx) >= STUDIO_WM_CONSTANTS.DRAG_THRESHOLD_PX) {
        reordering = true;
        tabBtn.classList.add('is-reordering');
        insertMarker = document.createElement('div');
        insertMarker.className = 'st-wm-tab-insert';
        barEl.appendChild(insertMarker);
      }

      if (reordering && insertMarker) {
        const tabs = Array.from(barEl.querySelectorAll<HTMLButtonElement>('.st-wm-tab'));
        const barRect = barEl.getBoundingClientRect();
        targetIdx = tabs.length;
        let markerX = barRect.width - 2;
        for (let i = 0; i < tabs.length; i++) {
          const r = tabs[i].getBoundingClientRect();
          if (me.clientX < r.left + r.width / 2) {
            targetIdx = i;
            markerX = r.left - barRect.left;
            break;
          }
        }
        insertMarker.style.left = `${Math.max(0, Math.round(markerX))}px`;
      }
    };

    const onCancel = () => cleanup();

    const onUp = () => {
      const wasReordering = reordering;
      const dropIdx = targetIdx;
      cleanup();

      const g = layout.tabGroups[groupId];
      if (!g) return;

      if (wasReordering && dropIdx >= 0) {
        const oldIdx = g.panelIds.indexOf(panelId);
        if (oldIdx >= 0 && oldIdx !== dropIdx) {
          g.panelIds.splice(oldIdx, 1);
          const adjusted = dropIdx > oldIdx ? dropIdx - 1 : dropIdx;
          g.panelIds.splice(adjusted, 0, panelId);
        }
      }
      g.activePanelId = panelId;
      applyLayoutToDom();
      saveLayoutImmediate();
    };

    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
    window.addEventListener('pointercancel', onCancel);
  }

  // ---- Document Tab Strip (#st-docstrip .st-doctab) Drag-to-Reorder ----
  let docStripCleanup: (() => void) | null = null;
  if (docStripEl) {
    const onDocStripDown = (ev: PointerEvent) => {
      if (ev.button !== 0) return;
      const target = ev.target as HTMLElement | null;
      if (target?.closest('button')) return;
      const tab = target?.closest('.st-doctab') as HTMLElement | null;
      if (!tab || tab.parentElement !== docStripEl) return;

      const startX = ev.clientX;
      let dragging = false;
      const onMove = (me: PointerEvent) => {
        if (!dragging && Math.abs(me.clientX - startX) >= STUDIO_WM_CONSTANTS.DRAG_THRESHOLD_PX) {
          dragging = true;
          tab.classList.add('st-wm-doctab-dragging');
        }
        if (!dragging) return;
        const tabs = Array.from(docStripEl.querySelectorAll<HTMLElement>(':scope > .st-doctab'));
        for (const other of tabs) {
          if (other === tab) continue;
          const r = other.getBoundingClientRect();
          if (me.clientX >= r.left && me.clientX <= r.right) {
            if (me.clientX < r.left + r.width / 2) {
              docStripEl.insertBefore(tab, other);
            } else {
              docStripEl.insertBefore(tab, other.nextSibling);
            }
            break;
          }
        }
      };
      const onUp = () => {
        tab.classList.remove('st-wm-doctab-dragging');
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
    };
    docStripEl.addEventListener('pointerdown', onDocStripDown);
    docStripCleanup = () => docStripEl.removeEventListener('pointerdown', onDocStripDown);
  }

  // ---- Public Mutations ----
  function detachPanelFromGroup(panelId: PanelId): void {
    const st = ensurePanelState(panelId);
    if (!st.groupId) return;
    const g = layout.tabGroups[st.groupId];
    if (g) {
      g.panelIds = g.panelIds.filter((pid) => pid !== panelId);
      if (g.activePanelId === panelId && g.panelIds.length > 0) {
        g.activePanelId = g.panelIds[0];
      }
    }
    st.groupId = null;
    cleanupOrphanedTabGroups();
  }

  function dockPanel(panelId: PanelId, zone: Exclude<DockZone, 'float'>, insertIndex?: number): void {
    detachPanelFromGroup(panelId);
    const st = ensurePanelState(panelId);
    st.zone = zone;
    if (zone === 'left' || zone === 'right' || zone === 'bottom') {
      st.lastDockedZone = zone;
    }
    const siblings = getZoneItems(zone).filter((it) => !(it.kind === 'panel' && it.id === panelId));
    const idx = insertIndex !== undefined ? clamp(insertIndex, 0, siblings.length) : siblings.length;
    st.order = idx - 0.5;

    // Normalize orders in destination zone
    const nextItems = getZoneItems(zone);
    nextItems.forEach((it, i) => {
      if (it.kind === 'group' && layout.tabGroups[it.id]) layout.tabGroups[it.id].order = i;
      else if (it.kind === 'panel' && layout.panels[it.id]) layout.panels[it.id].order = i;
    });

    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function floatPanel(panelId: PanelId, rect?: Partial<FloatRect>): void {
    detachPanelFromGroup(panelId);
    const st = ensurePanelState(panelId);
    const spec = getSpec(panelId);
    st.zone = 'float';
    st.floatRect = clampFloatRect(
      {
        x: rect?.x ?? st.floatRect?.x ?? 180,
        y: rect?.y ?? st.floatRect?.y ?? 160,
        w: rect?.w ?? st.floatRect?.w ?? spec.defaultW,
        h: rect?.h ?? st.floatRect?.h ?? spec.defaultH,
      },
      spec.minW,
      spec.minH,
    );
    applyLayoutToDom();
    const el = panelEls.get(panelId);
    if (el) {
      topFloatZ += 1;
      el.style.zIndex = String(topFloatZ);
    }
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function togglePanelFloat(panelId: PanelId): void {
    const st = ensurePanelState(panelId);
    if (st.zone === 'float') {
      dockPanel(panelId, st.lastDockedZone || getSpec(panelId).defaultZone);
    } else {
      const el = panelEls.get(panelId);
      const r = el?.getBoundingClientRect();
      floatPanel(
        panelId,
        r && r.width > 40
          ? { x: r.left + 20, y: r.top + 20, w: r.width, h: r.height }
          : undefined,
      );
    }
  }

  function tabPanelInto(panelId: PanelId, targetPanelId: PanelId): void {
    if (panelId === targetPanelId) return;
    detachPanelFromGroup(panelId);

    const src = ensurePanelState(panelId);
    const dst = ensurePanelState(targetPanelId);

    if (dst.groupId && layout.tabGroups[dst.groupId]) {
      const g = layout.tabGroups[dst.groupId];
      if (!g.panelIds.includes(panelId)) g.panelIds.push(panelId);
      g.activePanelId = panelId;
      src.groupId = g.id;
      src.zone = g.zone;
    } else {
      const gid = `grp-${targetPanelId}-${Date.now().toString(36)}`;
      layout.tabGroups[gid] = {
        id: gid,
        zone: dst.zone,
        order: dst.order,
        panelIds: [targetPanelId, panelId],
        activePanelId: panelId,
        weight: dst.weight,
        floatRect: dst.zone === 'float' && dst.floatRect ? { ...dst.floatRect } : undefined,
      };
      dst.groupId = gid;
      src.groupId = gid;
      src.zone = dst.zone;
    }

    if (dst.zone === 'left' || dst.zone === 'right' || dst.zone === 'bottom') {
      src.lastDockedZone = dst.zone;
    }

    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function setActiveTab(groupId: string, panelId: PanelId): void {
    const g = layout.tabGroups[groupId];
    if (!g || !g.panelIds.includes(panelId)) return;
    g.activePanelId = panelId;
    applyLayoutToDom();
    scheduleSave();
  }

  function setPanelCollapsed(panelId: PanelId, collapsed: boolean): void {
    const st = ensurePanelState(panelId);
    st.collapsed = Boolean(collapsed);
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function resetLayout(): void {
    layout = createDefaultLayout();
    try {
      window.localStorage.removeItem(storageKey);
    } catch {
      // ignore
    }
    applyLayoutToDom();
    notifyViewportResize();
    opts.onLayoutChange?.(cloneLayout(layout));
  }

  // ---- MutationObserver: stay in sync when studio-wasm-ui toggles panel .hidden ----
  const observer = new MutationObserver((records) => {
    if (internalMutation || destroyed) return;
    let changed = false;
    for (const rec of records) {
      if (rec.type === 'attributes' && rec.attributeName === 'hidden') {
        const el = rec.target as HTMLElement;
        const pid = el.dataset.wmPanelId;
        if (pid) {
          const prev = panelUserHidden.get(pid);
          if (prev !== el.hidden) {
            panelUserHidden.set(pid, el.hidden);
            changed = true;
          }
        }
      }
    }
    if (changed) {
      applyLayoutToDom();
      notifyViewportResize();
    }
  });

  discoverPanels();
  for (const el of panelEls.values()) {
    observer.observe(el, { attributes: true, attributeFilter: ['hidden'] });
  }

  // ---- Window Resize & Unload Handlers ----
  const onWindowResize = () => {
    applyLayoutToDom();
  };
  const onBeforeUnload = () => {
    if (saveTimer !== null) saveLayoutImmediate();
  };
  window.addEventListener('resize', onWindowResize);
  window.addEventListener('beforeunload', onBeforeUnload);

  // Initial mount
  applyLayoutToDom();

  const handle: StudioWindowManager = {
    sync() {
      // Refresh user-hidden flags from whatever studio-wasm-ui renderUi() just set
      for (const [id, el] of panelEls) {
        panelUserHidden.set(id, el.hidden);
      }
      applyLayoutToDom();
    },
    getLayout() {
      return cloneLayout(layout);
    },
    dockPanel,
    floatPanel,
    tabPanelInto,
    setActiveTab,
    setPanelCollapsed,
    resetLayout,
    destroy() {
      if (destroyed) return;
      destroyed = true;
      if (saveTimer !== null) {
        window.clearTimeout(saveTimer);
        saveTimer = null;
      }
      observer.disconnect();
      window.removeEventListener('resize', onWindowResize);
      window.removeEventListener('beforeunload', onBeforeUnload);
      for (const fn of splitterCleanups) fn();
      docStripCleanup?.();
    },
  };

  (window as unknown as { __STUDIO_WM__?: StudioWindowManager }).__STUDIO_WM__ = handle;
  return handle;
}
