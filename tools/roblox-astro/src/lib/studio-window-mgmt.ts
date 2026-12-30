/* Roblox Studio 0.578 Window Management, Docking, Resizing & Tabbed Panels
 * Operates directly on the real Studio shell DOM created by studio-wasm-ui.ts
 * (#st-workspace, #st-left-col, .st-center-col, #st-right-col, .st-dock-panel).
 * Zero external dependencies. Persists layout to window.localStorage.
 */

export type PanelId = 'toolbox' | 'terrain' | 'explorer' | 'properties' | 'output' | 'debugger' | 'utility' | string;

export type AutoHideEdge = 'left' | 'right' | 'bottom';

export type DockZone = 'left' | 'right' | 'bottom' | 'center' | 'float';

export type LayoutMode = 'edit' | 'play' | 'pserv';

export const STUDIO_LAYOUT_MODES: readonly LayoutMode[] = ['edit', 'play', 'pserv'] as const;

export type DockLayoutPreset = 'Default' | 'Scripting' | 'Building' | 'UI';

export const STUDIO_LAYOUT_PRESETS: readonly DockLayoutPreset[] = [
  'Default',
  'Scripting',
  'Building',
  'UI',
] as const;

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
  autoHide?: boolean;
  autoHideEdge?: AutoHideEdge;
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
  zones?: Record<PanelId, DockZone>;
  autoHide?: Record<PanelId, AutoHideEdge>;
  floatRects?: Record<PanelId, FloatRect>;
  panelHeights?: Record<PanelId, number>;
  ribbonMinimized?: boolean;
  qabBelowRibbon?: boolean;
  qabHiddenButtons?: string[];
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
  /** Return a clone of a single panel's persisted state, or null if unknown. */
  getPanelState(panelId: PanelId): PersistedPanelState | null;
  /** Return clones of all active tab groups. */
  getTabGroups(): PersistedTabGroup[];
  /** Programmatically move a panel to a dock zone (or float). */
  dockPanel(panelId: PanelId, zone: Exclude<DockZone, 'float'>, insertIndex?: number): void;
  /** Programmatically move an entire tab group to a dock zone. */
  dockTabGroup(groupId: string, zone: Exclude<DockZone, 'float'>, insertIndex?: number): void;
  /** Programmatically float a panel at the given rect. */
  floatPanel(panelId: PanelId, rect?: Partial<FloatRect>): void;
  /** Programmatically float an entire tab group at the given rect. */
  floatTabGroup(groupId: string, rect?: Partial<FloatRect>): void;
  /** Resize a floating panel/tab-group or docked column/bottom zone (ComponentTypes SetSizeAsync parity). */
  setPanelSize(panelId: PanelId, size: { w?: number; h?: number }): void;
  /** Reposition a floating panel or floating tab-group (ComponentTypes SetPositionAsync parity). */
  setPanelPosition(panelId: PanelId, pos: { x: number; y: number }): void;
  /** Join panelId into targetPanelId's tab group (creating one if needed). */
  tabPanelInto(panelId: PanelId, targetPanelId: PanelId): void;
  /** Activate a specific tab inside its tab group. */
  setActiveTab(groupId: string, panelId: PanelId): void;
  /** Collapse or expand a panel's body while keeping its titlebar visible. */
  setPanelCollapsed(panelId: PanelId, collapsed: boolean): void;
  /** Pin or auto-hide a panel into an edge tab strip. */
  setPanelAutoHide(panelId: PanelId, autoHide: boolean, edge?: AutoHideEdge): void;
  /** Toggle auto-hide state for a panel. */
  togglePanelAutoHide(panelId: PanelId): void;
  /** Open/show a panel in its current zone, tab group, float, or auto-hide overlay. */
  openPanel(panelId: PanelId): void;
  /** Whether a panel is currently open (visible or in an active auto-hide strip). */
  isPanelOpen(panelId: PanelId): boolean;
  /** Close a panel (hides it and invokes onPanelClose if provided). */
  closePanel(panelId: PanelId): void;
  /** Minimize or expand the ribbon body (Studio Ctrl+F1). */
  setRibbonMinimized(minimized: boolean): void;
  /** Move Quick Access Toolbar below or above the ribbon. */
  setQabBelowRibbon(below: boolean): void;
  /** Get the active Studio layout mode ('edit' | 'play' | 'pserv'). */
  getLayoutMode(): LayoutMode;
  /** Switch per-mode dock layout slot (Studio LayoutSettings/Docking/0/<mode> parity). */
  setLayoutMode(mode: LayoutMode): void;
  /** Apply a built-in Roblox Studio 0.751 dock layout preset ('Default' | 'Scripting' | 'Building' | 'UI'). */
  applyLayoutPreset(preset: DockLayoutPreset): void;
  /** Raise a floating panel or floating tab group to the top of the z-order and focus it. */
  bringToFront(panelId: PanelId): void;
  /** Cycle focus through visible floating panels/tab groups (Alt+F6 / Alt+Shift+F6). */
  cycleFloatingPanels(reverse?: boolean): PanelId | null;
  /** Toggle maximized central viewport (hides all docks and restores them on second call). */
  toggleMaximizeViewport(): boolean;
  /** Whether the central viewport is currently maximized. */
  isViewportMaximized(): boolean;
  /** Save the current layout under a custom name. */
  saveCustomLayout(name: string): void;
  /** Load a previously saved custom layout by name. Returns false if not found. */
  loadCustomLayout(name: string): boolean;
  /** Delete a saved custom layout by name. */
  deleteCustomLayout(name: string): boolean;
  /** List all saved custom layout names. */
  listCustomLayouts(): string[];
  /** Export the current persisted layout as a JSON string. */
  exportLayoutJson(): string;
  /** Import and validate a persisted layout from a JSON string. Returns false on invalid JSON. */
  importLayoutJson(json: string): boolean;
  /** Tear off a panel into a separate popout browser window (multi-monitor parity). */
  popoutPanel(panelId: PanelId, rect?: Partial<FloatRect>): boolean;
  /** Re-dock a popped-out panel back into the main Studio window. */
  redockPopoutPanel(panelId: PanelId): boolean;
  /** Whether a panel is currently torn off into a popout window. */
  isPanelPoppedOut(panelId: PanelId): boolean;
  /** Cycle document tabs in MRU order (Ctrl+Tab / Ctrl+Shift+Tab). */
  cycleDocumentTabs(reverse?: boolean): HTMLElement | null;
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
  AUTOHIDE_STRIP_THICKNESS: 22,
  FLOAT_BASE_Z: 1200,
  AUTOHIDE_POPUP_Z: 1180,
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
  terrain: {
    id: 'terrain',
    domId: 'st-dock-terrain',
    title: 'Terrain Editor',
    defaultZone: 'left',
    minW: 240,
    minH: 180,
    defaultW: 308,
    defaultH: 420,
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
  findReplace: {
    id: 'findReplace',
    domId: 'st-dock-findReplace',
    title: 'Find All / Replace All',
    defaultZone: 'bottom',
    minW: 240,
    minH: 120,
    defaultW: 520,
    defaultH: 200,
    maxW: 1200,
    maxH: 420,
  },
  scriptAnalysis: {
    id: 'scriptAnalysis',
    domId: 'st-dock-scriptAnalysis',
    title: 'Script Analysis',
    defaultZone: 'bottom',
    minW: 240,
    minH: 100,
    defaultW: 520,
    defaultH: 180,
    maxW: 1200,
    maxH: 420,
  },
  scriptPerformance: {
    id: 'scriptPerformance',
    domId: 'st-dock-scriptPerformance',
    title: 'Script Performance',
    defaultZone: 'left',
    minW: 220,
    minH: 140,
    defaultW: 300,
    defaultH: 280,
    maxW: 480,
    maxH: 900,
  },
  taskScheduler: {
    id: 'taskScheduler',
    domId: 'st-dock-taskScheduler',
    title: 'Task Scheduler',
    defaultZone: 'left',
    minW: 220,
    minH: 140,
    defaultW: 300,
    defaultH: 280,
    maxW: 480,
    maxH: 900,
  },
  diagnostics: {
    id: 'diagnostics',
    domId: 'st-dock-diagnostics',
    title: 'Performance',
    defaultZone: 'left',
    minW: 220,
    minH: 140,
    defaultW: 300,
    defaultH: 280,
    maxW: 480,
    maxH: 900,
  },
  drafts: {
    id: 'drafts',
    domId: 'st-dock-drafts',
    title: 'Drafts',
    defaultZone: 'left',
    minW: 220,
    minH: 140,
    defaultW: 280,
    defaultH: 280,
    maxW: 480,
    maxH: 900,
  },
  tagEditor: {
    id: 'tagEditor',
    domId: 'st-dock-tagEditor',
    title: 'Tag Editor',
    defaultZone: 'right',
    minW: 200,
    minH: 140,
    defaultW: 260,
    defaultH: 300,
    maxW: 520,
    maxH: 900,
  },
  assetManager: {
    id: 'assetManager',
    domId: 'st-dock-assetManager',
    title: 'Asset Manager',
    defaultZone: 'left',
    minW: 240,
    minH: 180,
    defaultW: 320,
    defaultH: 420,
    maxW: 520,
    maxH: 900,
  },
  materialManager: {
    id: 'materialManager',
    domId: 'st-dock-materialManager',
    title: 'Material Manager',
    defaultZone: 'left',
    minW: 240,
    minH: 180,
    defaultW: 320,
    defaultH: 420,
    maxW: 520,
    maxH: 900,
  },
  assistant: {
    id: 'assistant',
    domId: 'st-dock-assistant',
    title: 'Assistant',
    defaultZone: 'right',
    minW: 240,
    minH: 200,
    defaultW: 320,
    defaultH: 480,
    maxW: 520,
    maxH: 900,
  },
};

const KNOWN_PANEL_IDS: PanelId[] = [
  'toolbox',
  'terrain',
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

export function getPanelSpec(panelId: PanelId): PanelMinSpec {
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

function getSpec(panelId: PanelId): PanelMinSpec {
  return getPanelSpec(panelId);
}

export function createDefaultWindowLayout(): PersistedWindowLayout {
  return createDefaultLayout();
}

function createDefaultLayout(): PersistedWindowLayout {
  return {
    version: 1,
    leftWidth: STUDIO_WM_CONSTANTS.DEFAULT_LEFT_W,
    rightWidth: STUDIO_WM_CONSTANTS.DEFAULT_RIGHT_W,
    bottomHeight: STUDIO_WM_CONSTANTS.DEFAULT_BOTTOM_H,
    panels: {
      toolbox: { zone: 'left', order: 0, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'left', autoHide: false },
      terrain: { zone: 'left', order: 1, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'left', autoHide: false },
      explorer: { zone: 'right', order: 0, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'right', autoHide: false },
      properties: { zone: 'right', order: 1, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'right', autoHide: false },
      output: { zone: 'bottom', order: 0, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'bottom', autoHide: false },
      debugger: { zone: 'bottom', order: 1, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'bottom', autoHide: false },
      utility: { zone: 'bottom', order: 2, groupId: null, collapsed: false, weight: 1, lastDockedZone: 'bottom', autoHide: false },
    },
    tabGroups: {},
    zones: {
      toolbox: 'left',
      terrain: 'left',
      explorer: 'right',
      properties: 'right',
      output: 'bottom',
      debugger: 'bottom',
      utility: 'bottom',
    },
    autoHide: {},
    floatRects: {},
    panelHeights: {},
    ribbonMinimized: false,
    qabBelowRibbon: false,
    qabHiddenButtons: [],
  };
}

function cloneLayout(layout: PersistedWindowLayout): PersistedWindowLayout {
  return JSON.parse(JSON.stringify(layout)) as PersistedWindowLayout;
}

function asElement(target: EventTarget | null): HTMLElement | null {
  if (!target || typeof target !== 'object') return null;
  if ('nodeType' in target && (target as Node).nodeType === 3) {
    return (target as Node).parentElement;
  }
  return 'closest' in target ? (target as HTMLElement) : null;
}

function injectWindowMgmtStyles(doc: Document = document): void {
  if (typeof doc === 'undefined' || !doc || !doc.head || doc.getElementById('st-wm-styles')) return;
  const style = doc.createElement('style');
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

.st-wm-collapse-btn,
.st-wm-pin-btn {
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

.st-wm-collapse-btn:hover,
.st-wm-pin-btn:hover {
  opacity: 1;
  background: var(--st-btn-hover, rgba(0, 0, 0, 0.08));
}

.st-wm-collapse-btn:focus-visible,
.st-wm-pin-btn:focus-visible,
.st-wm-tab:focus-visible,
.st-wm-autohide-tab:focus-visible {
  outline: 2px solid var(--st-accent, #0078d4);
  outline-offset: -2px;
}

.st-wm-tabgroup .st-wm-collapse-btn,
.st-wm-autohide-popup .st-wm-collapse-btn {
  display: none !important;
}

.st-wm-pin-btn.is-autohide {
  color: var(--st-accent, #0078d4);
  opacity: 0.95;
}

.st-wm-pin-btn svg {
  width: 12px;
  height: 12px;
  display: block;
}

/* Auto-Hide Edge Tab Strips (QtitanDocking parity) */
.st-wm-autohide-strip {
  display: flex;
  background: var(--st-dock-title-bg, #e8e8e8);
  user-select: none;
  flex-shrink: 0;
  z-index: 8;
}

.st-wm-autohide-strip[hidden] {
  display: none !important;
}

.st-wm-autohide-left,
.st-wm-autohide-right {
  flex: 0 0 22px;
  width: 22px;
  flex-direction: column;
  align-items: stretch;
  gap: 2px;
  padding: 4px 0;
}

.st-wm-autohide-left {
  border-right: 1px solid var(--st-dock-title-border, #b6b6b6);
}

.st-wm-autohide-right {
  border-left: 1px solid var(--st-dock-title-border, #b6b6b6);
}

.st-wm-autohide-bottom {
  flex: 0 0 22px;
  height: 22px;
  flex-direction: row;
  align-items: stretch;
  gap: 2px;
  padding: 0 4px;
  border-top: 1px solid var(--st-dock-title-border, #b6b6b6);
}

.st-wm-autohide-tab {
  appearance: none;
  border: 1px solid transparent;
  background: transparent;
  color: var(--st-dock-title-fg, #1e1e1e);
  font-size: 11px;
  line-height: 1;
  cursor: pointer;
  white-space: nowrap;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 6px 2px;
  position: relative;
}

.st-wm-autohide-left .st-wm-autohide-tab,
.st-wm-autohide-right .st-wm-autohide-tab {
  writing-mode: vertical-rl;
  transform: rotate(180deg);
  min-height: 54px;
  padding: 8px 2px;
  border-left: 2px solid transparent;
}

.st-wm-autohide-right .st-wm-autohide-tab {
  transform: none;
  border-left: 0;
  border-right: 2px solid transparent;
}

.st-wm-autohide-bottom .st-wm-autohide-tab {
  padding: 0 10px;
  height: 21px;
  border-bottom: 2px solid transparent;
}

.st-wm-autohide-tab:hover {
  background: var(--st-tab-hover-bg, rgba(0, 0, 0, 0.08));
}

.st-wm-autohide-tab.is-active {
  background: var(--st-dock-bg, #ffffff);
  color: var(--st-accent, #0078d4);
  border-color: var(--st-dock-title-border, #b6b6b6);
}

.st-wm-autohide-left .st-wm-autohide-tab.is-active {
  border-left-color: var(--st-accent, #0078d4);
}

.st-wm-autohide-right .st-wm-autohide-tab.is-active {
  border-right-color: var(--st-accent, #0078d4);
}

.st-wm-autohide-bottom .st-wm-autohide-tab.is-active {
  border-bottom-color: var(--st-accent, #0078d4);
}

.st-wm-autohide-popup {
  position: fixed !important;
  z-index: 1180 !important;
  display: flex !important;
  flex-direction: column !important;
  border: 1px solid var(--st-dock-title-border, #b6b6b6) !important;
  background: var(--st-dock-bg, #ffffff);
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.28), 0 1px 4px rgba(0, 0, 0, 0.16);
  overflow: hidden;
  transition: opacity 90ms ease, transform 90ms ease;
}

.st-wm-autohide-popup[hidden] {
  display: none !important;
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

.st-wm-floating.is-wm-active-float {
  border-color: var(--st-accent, #0078d4) !important;
  box-shadow: 0 10px 28px rgba(0, 0, 0, 0.34), 0 0 0 1px var(--st-accent, #0078d4);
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

.st-wm-bottom-dock > .st-dock-panel.st-wm-collapsed {
  flex: 0 0 180px !important;
  height: 23px !important;
  min-height: 23px !important;
  max-height: 23px !important;
  align-self: flex-start;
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

/* Docked panels only expose edge handles, not corner handles (floating tab groups keep corners) */
.st-dock-panel:not(.st-wm-floating) > .st-wm-resize-handle[data-edge="nw"],
.st-dock-panel:not(.st-wm-floating) > .st-wm-resize-handle[data-edge="ne"],
.st-dock-panel:not(.st-wm-floating) > .st-wm-resize-handle[data-edge="sw"],
.st-dock-panel:not(.st-wm-floating) > .st-wm-resize-handle[data-edge="se"] {
  display: none;
}

.st-wm-tabgroup.st-wm-floating .st-dock-panel > .st-wm-resize-handle[data-edge="nw"],
.st-wm-tabgroup.st-wm-floating .st-dock-panel > .st-wm-resize-handle[data-edge="ne"],
.st-wm-tabgroup.st-wm-floating .st-dock-panel > .st-wm-resize-handle[data-edge="sw"],
.st-wm-tabgroup.st-wm-floating .st-dock-panel > .st-wm-resize-handle[data-edge="se"] {
  display: block;
}

/* Live Drag Ghost & Drop Preview Highlight (QtitanDocking parity) */
.st-wm-ghost {
  position: fixed;
  z-index: 4000;
  pointer-events: none;
  border: 1px solid var(--st-dock-title-border, #b6b6b6);
  border-radius: 2px;
  background: rgba(255, 255, 255, 0.72);
  -webkit-backdrop-filter: blur(2px);
  backdrop-filter: blur(2px);
  box-shadow: 0 6px 18px rgba(0, 0, 0, 0.22);
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

html[data-studio-theme="dark"] .st-wm-ghost {
  background: rgba(48, 48, 51, 0.78);
  border-color: var(--st-dock-title-border, #3a3a3d);
}

.st-wm-ghost-title {
  flex: 0 0 23px;
  height: 23px;
  padding: 0 6px 0 8px;
  background: var(--st-dock-title-bg, #e3e3e3);
  color: var(--st-dock-title-fg, #1e1e1e);
  border-bottom: 1px solid var(--st-dock-title-border, #cbcbce);
  font-size: 11px;
  font-weight: 400;
  display: flex;
  align-items: center;
  justify-content: space-between;
}

.st-wm-ghost-close {
  font-size: 13px;
  line-height: 1;
  color: var(--st-dock-title-fg, #1e1e1e);
  opacity: 0.55;
  padding: 0 2px;
}

.st-wm-drop-preview {
  position: fixed;
  z-index: 3900;
  pointer-events: none;
  background: rgba(0, 120, 212, 0.20);
  border: 1px solid var(--st-accent, #0078d4);
  border-radius: 1px;
  box-shadow: none;
  transition: left 55ms ease, top 55ms ease, width 55ms ease, height 55ms ease;
}

/* QtitanDocking 5-Way Dock Compass Overlay */
.st-wm-compass {
  position: fixed;
  z-index: 3950;
  pointer-events: none;
  inset: 0;
}

.st-wm-compass-local {
  position: fixed;
  width: 100px;
  height: 100px;
  pointer-events: none;
}

.st-wm-compass-local-bg {
  position: absolute;
  left: 50%;
  top: 50%;
  width: 76px;
  height: 76px;
  transform: translate(-50%, -50%) rotate(45deg);
  border-radius: 6px;
  border: 1px solid rgba(160, 166, 174, 0.85);
  background: rgba(240, 242, 245, 0.88);
  box-shadow: 0 3px 12px rgba(0, 0, 0, 0.18);
}

html[data-studio-theme="dark"] .st-wm-compass-local-bg {
  border-color: rgba(90, 90, 98, 0.85);
  background: rgba(38, 38, 42, 0.90);
}

.st-wm-compass-btn {
  position: fixed;
  width: 28px;
  height: 28px;
  border-radius: 3px;
  border: 1px solid #b8bcc2;
  background: #f5f5f5;
  color: #4a4a4f;
  --st-wm-marker-accent: #0078d4;
  box-shadow: 0 2px 6px rgba(0, 0, 0, 0.16);
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 0;
  transition: background 60ms ease, border-color 60ms ease, color 60ms ease;
}

html[data-studio-theme="dark"] .st-wm-compass-btn {
  border-color: #55555a;
  background: #323236;
  color: #c8c8ce;
  --st-wm-marker-accent: #3b9eff;
}

.st-wm-compass-btn svg {
  width: 16px;
  height: 16px;
  display: block;
}

.st-wm-compass-btn.is-hot {
  background: var(--st-accent, #0078d4);
  color: #ffffff;
  border-color: var(--st-accent-hover, #005a9e);
  --st-wm-marker-accent: #ffffff;
}

.st-wm-doctab-dragging {
  opacity: 0.5;
}

.st-wm-doctab-insert {
  position: fixed;
  width: 2px;
  background: var(--st-accent, #0078d4);
  pointer-events: none;
  z-index: 4100;
  border-radius: 1px;
}

/* Ribbon Minimize & Quick Access Toolbar Below-Ribbon Layout (QtitanRibbon parity) */
#studio-app.st-wm-ribbon-minimized #st-ribbon-body,
body.st-wm-ribbon-minimized #st-ribbon-body {
  display: none !important;
}

.st-wm-qab-below-bar {
  flex: 0 0 26px;
  height: 26px;
  display: flex;
  align-items: center;
  padding: 0 6px;
  gap: 2px;
  background: var(--st-ribbon-bg, #ffffff);
  border-bottom: 1px solid var(--st-ribbon-border, #d4d4d4);
  box-sizing: border-box;
  user-select: none;
}

.st-wm-qab-below-bar[hidden] {
  display: none !important;
}

.st-wm-qab-below-bar > .st-qab {
  display: inline-flex;
  align-items: center;
  gap: 2px;
  margin: 0;
  padding: 0;
  border: 0;
}

.st-wm-qab-hidden-btn {
  display: none !important;
}

.st-ctx-menu .st-ctx-item:disabled {
  opacity: 0.45;
  cursor: default;
}

.st-ctx-menu .st-ctx-item:disabled:hover {
  background: transparent;
}
`;
  doc.head.appendChild(style);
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
  scope: 'outer' | 'local';
  dir: 'left' | 'right' | 'top' | 'bottom' | 'center';
  rect: FloatRect;
}

const PUSHPIN_SVG_PINNED =
  '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.35" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">' +
  '<path d="M5.5 2.5h5v2.2l1.3 2.8v1.2H4.2V7.5l1.3-2.8V2.5z"/>' +
  '<path d="M8 8.7v4.8"/>' +
  '</svg>';

const PUSHPIN_SVG_UNPINNED =
  '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.35" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">' +
  '<path d="M13.5 5.5v5h-2.2l-2.8 1.3H7.3V4.2h1.2l2.8 1.3h2.2z"/>' +
  '<path d="M7.3 8H2.5"/>' +
  '</svg>';

function updatePinButton(btn: HTMLButtonElement | null, isAutoHide: boolean): void {
  if (!btn) return;
  btn.classList.toggle('is-autohide', isAutoHide);
  const label = isAutoHide ? 'Pin Panel (Disable Auto-Hide)' : 'Auto-Hide Panel';
  btn.title = label;
  btn.setAttribute('aria-label', label);
  btn.setAttribute('aria-pressed', isAutoHide ? 'true' : 'false');
  btn.innerHTML = isAutoHide ? PUSHPIN_SVG_UNPINNED : PUSHPIN_SVG_PINNED;
}

function updateCollapseButton(btn: HTMLElement | null, collapsed: boolean): void {
  if (!btn) return;
  btn.textContent = collapsed ? '▸' : '▾';
  const label = collapsed ? 'Expand Panel' : 'Collapse Panel';
  btn.title = label;
  btn.setAttribute('aria-label', label);
  btn.setAttribute('aria-expanded', collapsed ? 'false' : 'true');
}

export function installStudioWindowManager(opts: StudioWindowManagerOptions = {}): StudioWindowManager {
  const doc = opts.workspaceEl?.ownerDocument ?? (typeof document !== 'undefined' ? document : null);
  const win = doc?.defaultView ?? (typeof window !== 'undefined' ? window : null);
  const workspaceEl = opts.workspaceEl ?? (doc?.getElementById('st-workspace') as HTMLElement | null) ?? null;
  if (doc) injectWindowMgmtStyles(doc);

  const baseStorageKey = opts.storageKey || STUDIO_WM_STORAGE_KEY;
  let layoutMode: LayoutMode = 'edit';
  function getModeStorageKey(mode: LayoutMode = layoutMode): string {
    return mode === 'edit' ? baseStorageKey : `${baseStorageKey}:${mode}`;
  }
  const leftCol = (doc?.getElementById('st-left-col') as HTMLElement | null) ?? null;
  const splitLeft = (doc?.getElementById('st-split-left') as HTMLElement | null) ?? null;
  const centerCol = (workspaceEl?.querySelector('.st-center-col') as HTMLElement | null) ?? null;
  const viewportWrap = (doc?.getElementById('st-viewport-wrap') as HTMLElement | null) ?? null;
  const splitOutput = (doc?.getElementById('st-split-output') as HTMLElement | null) ?? null;
  const rightCol = (doc?.getElementById('st-right-col') as HTMLElement | null) ?? null;
  const splitRight = (doc?.getElementById('st-split-right') as HTMLElement | null) ?? null;
  const splitProps = (doc?.getElementById('st-split-props') as HTMLElement | null) ?? null;
  const docStripEl = (doc?.getElementById('st-docstrip') as HTMLElement | null) ?? null;
  const studioAppEl = (doc?.getElementById('studio-app') as HTMLElement | null) ?? null;
  const studioEditorEl = (doc?.getElementById('studio-editor') as HTMLElement | null) ?? null;
  const topbarEl = ((doc?.getElementById('st-topbar') ??
    doc?.getElementById('st-mezzanine') ??
    doc?.querySelector('.st-topbar')) as HTMLElement | null) ?? null;
  const qabEl = (doc?.getElementById('st-qab') as HTMLElement | null) ?? null;
  const qabHomeParent = qabEl?.parentElement ?? null;
  const qabHomeNextSibling = qabEl?.nextSibling ?? null;
  const tabsEl = (doc?.getElementById('st-tabs') as HTMLElement | null) ?? null;
  const ribbonBodyEl = (doc?.getElementById('st-ribbon-body') as HTMLElement | null) ?? null;
  const ribbonMinBtnEl = (doc?.getElementById('st-ribbon-min-btn') as HTMLButtonElement | null) ?? null;

  if (!doc || !win) {
    const fallbackLayout = createDefaultLayout();
    return {
      sync() {},
      getLayout() { return cloneLayout(fallbackLayout); },
      getPanelState(panelId: PanelId) {
        const st = fallbackLayout.panels[panelId];
        return st ? (JSON.parse(JSON.stringify(st)) as PersistedPanelState) : null;
      },
      getTabGroups() { return []; },
      dockPanel() {},
      dockTabGroup() {},
      floatPanel() {},
      floatTabGroup() {},
      setPanelSize() {},
      setPanelPosition() {},
      tabPanelInto() {},
      setActiveTab() {},
      setPanelCollapsed() {},
      setPanelAutoHide() {},
      togglePanelAutoHide() {},
      openPanel() {},
      isPanelOpen() { return false; },
      closePanel() {},
      setRibbonMinimized() {},
      setQabBelowRibbon() {},
      getLayoutMode() { return 'edit'; },
      setLayoutMode() {},
      applyLayoutPreset() {},
      bringToFront() {},
      cycleFloatingPanels() { return null; },
      toggleMaximizeViewport() { return false; },
      isViewportMaximized() { return false; },
      saveCustomLayout() {},
      loadCustomLayout() { return false; },
      deleteCustomLayout() { return false; },
      listCustomLayouts() { return []; },
      exportLayoutJson() { return JSON.stringify(fallbackLayout, null, 2); },
      importLayoutJson() { return false; },
      popoutPanel() { return false; },
      redockPopoutPanel() { return false; },
      isPanelPoppedOut() { return false; },
      cycleDocumentTabs() { return null; },
      resetLayout() {},
      destroy() {},
    };
  }

  // Optional below-ribbon host bar for Quick Access Toolbar (QtitanRibbon parity)
  let qabBelowBarEl = doc.getElementById('st-wm-qab-below-bar') as HTMLElement | null;
  if (studioEditorEl && !qabBelowBarEl) {
    qabBelowBarEl = doc.createElement('div');
    qabBelowBarEl.className = 'st-wm-qab-below-bar';
    qabBelowBarEl.id = 'st-wm-qab-below-bar';
    qabBelowBarEl.hidden = true;
    if (workspaceEl && workspaceEl.parentElement === studioEditorEl) {
      studioEditorEl.insertBefore(qabBelowBarEl, workspaceEl);
    } else if (ribbonBodyEl && ribbonBodyEl.parentElement === studioEditorEl) {
      ribbonBodyEl.insertAdjacentElement('afterend', qabBelowBarEl);
    } else {
      studioEditorEl.appendChild(qabBelowBarEl);
    }
  }

  // Create dedicated bottom dock container inside .st-center-col and center dock inside #st-viewport-wrap
  let bottomDockEl = centerCol?.querySelector('.st-wm-bottom-dock') as HTMLElement | null;
  if (centerCol && !bottomDockEl) {
    bottomDockEl = doc.createElement('div');
    bottomDockEl.className = 'st-wm-bottom-dock';
    bottomDockEl.id = 'st-wm-bottom-dock';
    bottomDockEl.hidden = true;
    centerCol.appendChild(bottomDockEl);
  }

  let centerDockEl = viewportWrap?.querySelector('.st-wm-center-dock') as HTMLElement | null;
  if (viewportWrap && !centerDockEl) {
    centerDockEl = doc.createElement('div');
    centerDockEl.className = 'st-wm-center-dock';
    centerDockEl.id = 'st-wm-center-dock';
    centerDockEl.hidden = true;
    viewportWrap.appendChild(centerDockEl);
  }

  // Auto-hide edge tab strips (QtitanDocking parity)
  let autoHideLeftEl = doc.getElementById('st-wm-autohide-left') as HTMLElement | null;
  if (workspaceEl && !autoHideLeftEl) {
    autoHideLeftEl = doc.createElement('div');
    autoHideLeftEl.className = 'st-wm-autohide-strip st-wm-autohide-left';
    autoHideLeftEl.id = 'st-wm-autohide-left';
    autoHideLeftEl.hidden = true;
    workspaceEl.insertBefore(autoHideLeftEl, workspaceEl.firstChild);
  }

  let autoHideRightEl = doc.getElementById('st-wm-autohide-right') as HTMLElement | null;
  if (workspaceEl && !autoHideRightEl) {
    autoHideRightEl = doc.createElement('div');
    autoHideRightEl.className = 'st-wm-autohide-strip st-wm-autohide-right';
    autoHideRightEl.id = 'st-wm-autohide-right';
    autoHideRightEl.hidden = true;
    workspaceEl.appendChild(autoHideRightEl);
  }

  let autoHideBottomEl = doc.getElementById('st-wm-autohide-bottom') as HTMLElement | null;
  if (centerCol && !autoHideBottomEl) {
    autoHideBottomEl = doc.createElement('div');
    autoHideBottomEl.className = 'st-wm-autohide-strip st-wm-autohide-bottom';
    autoHideBottomEl.id = 'st-wm-autohide-bottom';
    autoHideBottomEl.hidden = true;
    centerCol.appendChild(autoHideBottomEl);
  }

  // Registry of real panel DOM elements
  const panelEls = new Map<PanelId, HTMLElement>();
  const tabGroupEls = new Map<string, HTMLElement>();
  const panelUserHidden = new Map<PanelId, boolean>();
  const observedPanels = new WeakSet<HTMLElement>();
  const panelCleanups: Array<() => void> = [];
  const popoutWindows = new Map<PanelId, { win: Window; origParent: HTMLElement | null; origNext: ChildNode | null; onUnload: () => void }>();
  const docTabMru: HTMLElement[] = [];
  let activeAutoHidePanelId: PanelId | null = null;
  let preMaximizeHidden: Map<PanelId, boolean> | null = null;
  let observer: MutationObserver | null = null;
  let ctxMenuEl: HTMLDivElement | null = null;
  let ctxPrevFocus: HTMLElement | null = null;
  let topFloatZ: number = STUDIO_WM_CONSTANTS.FLOAT_BASE_Z;
  let internalMutation = false;
  let saveTimer: number | null = null;
  let destroyed = false;

  function observePanelElement(el: HTMLElement): void {
    if (!observer || observedPanels.has(el)) return;
    observedPanels.add(el);
    observer.observe(el, { attributes: true, attributeFilter: ['hidden'] });
  }

  function discoverPanels(): void {
    for (const id of KNOWN_PANEL_IDS) {
      const spec = getSpec(id);
      const el = doc.getElementById(spec.domId) as HTMLElement | null;
      if (el) {
        el.dataset.wmPanelId = id;
        panelEls.set(id, el);
        observePanelElement(el);
        if (!panelUserHidden.has(id)) {
          panelUserHidden.set(id, el.hidden);
        }
      }
    }
    // Also discover any extra .st-dock-panel elements present in the DOM
    if (workspaceEl) {
      workspaceEl.querySelectorAll<HTMLElement>('.st-dock-panel').forEach((el) => {
        const existing = el.dataset.wmPanelId;
        if (existing && panelEls.has(existing)) {
          observePanelElement(el);
          return;
        }
        const derived =
          existing ||
          el.id.replace(/^st-dock-/, '') ||
          el.querySelector<HTMLElement>('[data-close-dock]')?.dataset.closeDock ||
          '';
        if (derived && !panelEls.has(derived)) {
          el.dataset.wmPanelId = derived;
          panelEls.set(derived, el);
          observePanelElement(el);
          panelUserHidden.set(derived, el.hidden);
        }
      });
    }
  }

  function sanitizeParsedLayout(
    parsed: Partial<PersistedWindowLayout> | null | undefined,
    fallback?: PersistedWindowLayout,
  ): PersistedWindowLayout {
    const def = fallback ? cloneLayout(fallback) : createDefaultLayout();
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
      const autoHideEdge: AutoHideEdge | undefined =
        p.autoHideEdge === 'left' || p.autoHideEdge === 'right' || p.autoHideEdge === 'bottom'
          ? p.autoHideEdge
          : parsed.autoHide && (parsed.autoHide[id] === 'left' || parsed.autoHide[id] === 'right' || parsed.autoHide[id] === 'bottom')
            ? parsed.autoHide[id]
            : undefined;
      const rawFloatRect = p.floatRect ?? parsed.floatRects?.[id];
      merged.panels[id] = {
        zone,
        order: Number.isFinite(p.order) ? p.order : 0,
        groupId: typeof p.groupId === 'string' && p.groupId ? p.groupId : null,
        collapsed: Boolean(p.collapsed),
        weight: Number.isFinite(p.weight) && p.weight > 0 ? p.weight : 1,
        lastDockedZone,
        autoHide: Boolean(p.autoHide || autoHideEdge && parsed.autoHide?.[id]),
        autoHideEdge: autoHideEdge ?? lastDockedZone,
        floatRect:
          rawFloatRect &&
          Number.isFinite(rawFloatRect.x) &&
          Number.isFinite(rawFloatRect.y) &&
          Number.isFinite(rawFloatRect.w) &&
          Number.isFinite(rawFloatRect.h)
            ? {
                x: rawFloatRect.x,
                y: rawFloatRect.y,
                w: Math.max(spec.minW, rawFloatRect.w),
                h: Math.max(spec.minH, rawFloatRect.h),
              }
            : undefined,
      };
    }

    if (parsed.panelHeights && typeof parsed.panelHeights === 'object') {
      merged.panelHeights = {};
      for (const [id, h] of Object.entries(parsed.panelHeights)) {
        if (typeof h === 'number' && Number.isFinite(h) && h > 0) {
          merged.panelHeights[id] = Math.round(h);
        }
      }
    }

    if (parsed.tabGroups && typeof parsed.tabGroups === 'object') {
      const claimedPanels = new Set<string>();
      for (const [gid, g] of Object.entries(parsed.tabGroups)) {
        if (!g || !Array.isArray(g.panelIds)) continue;
        const validIds = Array.from(
          new Set(
            g.panelIds.filter(
              (pid) => typeof pid === 'string' && Boolean(merged.panels[pid]) && !claimedPanels.has(pid),
            ),
          ),
        );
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
          claimedPanels.add(pid);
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
    merged.ribbonMinimized = Boolean(parsed.ribbonMinimized);
    merged.qabBelowRibbon = Boolean(parsed.qabBelowRibbon);
    merged.qabHiddenButtons = Array.isArray(parsed.qabHiddenButtons)
      ? parsed.qabHiddenButtons.filter((v): v is string => typeof v === 'string')
      : [];
    return merged;
  }

  function loadLayout(key: string = getModeStorageKey(), fallback?: PersistedWindowLayout): PersistedWindowLayout {
    const def = fallback ? cloneLayout(fallback) : createDefaultLayout();
    try {
      const raw = win.localStorage.getItem(key);
      if (!raw) return def;
      const parsed = JSON.parse(raw) as Partial<PersistedWindowLayout>;
      return sanitizeParsedLayout(parsed, fallback);
    } catch {
      return def;
    }
  }

  let layout: PersistedWindowLayout = loadLayout();

  function syncLayoutSummaryFields(): void {
    const zones: Record<PanelId, DockZone> = {};
    const autoHide: Record<PanelId, AutoHideEdge> = {};
    const floatRects: Record<PanelId, FloatRect> = {};
    const panelHeights: Record<PanelId, number> = { ...(layout.panelHeights ?? {}) };

    for (const [id, p] of Object.entries(layout.panels)) {
      zones[id] = p.zone;
      if (p.autoHide) {
        autoHide[id] = p.autoHideEdge ?? p.lastDockedZone ?? getSpec(id).defaultZone;
      }
      if (p.floatRect) {
        floatRects[id] = { ...p.floatRect };
      }
      const el = panelEls.get(id);
      if (el && !p.collapsed && !el.hidden && !el.classList.contains('st-wm-tab-inactive')) {
        const h = Math.round(el.getBoundingClientRect().height);
        if (h >= 20) panelHeights[id] = h;
      }
    }

    layout.zones = zones;
    layout.autoHide = autoHide;
    layout.floatRects = floatRects;
    layout.panelHeights = panelHeights;
  }

  function saveLayoutImmediate(): void {
    if (destroyed) return;
    if (saveTimer !== null) {
      win.clearTimeout(saveTimer);
      saveTimer = null;
    }
    syncLayoutSummaryFields();
    try {
      win.localStorage.setItem(getModeStorageKey(), JSON.stringify(layout));
    } catch {
      // ignore quota / storage restrictions
    }
    opts.onLayoutChange?.(cloneLayout(layout));
  }

  function scheduleSave(): void {
    if (destroyed) return;
    if (saveTimer !== null) win.clearTimeout(saveTimer);
    saveTimer = win.setTimeout(saveLayoutImmediate, 150);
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
    const vw = Math.max(320, win.innerWidth || 1280);
    const vh = Math.max(240, win.innerHeight || 720);
    const maxW = Math.max(Math.min(minW, vw - 16), vw - 24);
    const maxH = Math.max(Math.min(minH, vh - 40), vh - 56);
    const w = clamp(rect.w, Math.min(minW, maxW), maxW);
    const h = clamp(rect.h, Math.min(minH, maxH), maxH);
    const maxX = Math.max(0, vw - Math.min(w, 96));
    const maxY = Math.max(26, vh - STUDIO_WM_CONSTANTS.TITLEBAR_H - 16);
    const x = clamp(rect.x, 0, maxX);
    const y = clamp(rect.y, 26, maxY);
    return { x: Math.round(x), y: Math.round(y), w: Math.round(w), h: Math.round(h) };
  }

  function clampLayoutToViewport(cachedWsSize?: { w: number; h: number }): void {
    const wsRect = cachedWsSize ? null : workspaceEl?.getBoundingClientRect();
    const wsW = cachedWsSize
      ? cachedWsSize.w
      : wsRect && wsRect.width > 100
        ? wsRect.width
        : win.innerWidth || 1280;
    const wsH = cachedWsSize
      ? cachedWsSize.h
      : wsRect && wsRect.height > 100
        ? wsRect.height
        : Math.max(400, (win.innerHeight || 720) - 168);

    const hasLeft = hasVisibleInZone('left');
    const hasRight = hasVisibleInZone('right');
    const hasBottom = hasVisibleInZone('bottom');
    const hasAutoHideLeft = Object.entries(layout.panels).some(
      ([id, p]) => p.autoHide && (p.autoHideEdge ?? p.lastDockedZone ?? getSpec(id).defaultZone) === 'left' && isPanelVisible(id),
    );
    const hasAutoHideRight = Object.entries(layout.panels).some(
      ([id, p]) => p.autoHide && (p.autoHideEdge ?? p.lastDockedZone ?? getSpec(id).defaultZone) === 'right' && isPanelVisible(id),
    );
    const hasAutoHideBottom = Object.entries(layout.panels).some(
      ([id, p]) => p.autoHide && (p.autoHideEdge ?? p.lastDockedZone ?? getSpec(id).defaultZone) === 'bottom' && isPanelVisible(id),
    );

    const maxSideBudget = Math.max(
      STUDIO_WM_CONSTANTS.MIN_LEFT_W,
      wsW -
        STUDIO_WM_CONSTANTS.MIN_VIEWPORT_W -
        (hasLeft ? STUDIO_WM_CONSTANTS.SPLITTER_V : 0) -
        (hasRight ? STUDIO_WM_CONSTANTS.SPLITTER_V : 0) -
        (hasAutoHideLeft ? STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS : 0) -
        (hasAutoHideRight ? STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS : 0),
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
        Math.min(
          STUDIO_WM_CONSTANTS.MAX_BOTTOM_H,
          wsH -
            STUDIO_WM_CONSTANTS.MIN_VIEWPORT_H -
            STUDIO_WM_CONSTANTS.SPLITTER_H -
            (hasAutoHideBottom ? STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS : 0),
        ),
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
      if (p.autoHide && zone !== 'float') continue;
      if (p.zone === zone && isPanelVisible(id)) return true;
    }
    return false;
  }

  function closeCtxMenu(restoreFocus = false): void {
    const prev = ctxPrevFocus;
    ctxPrevFocus = null;
    if (ctxMenuEl) {
      ctxMenuEl.remove();
      ctxMenuEl = null;
    }
    if (restoreFocus && prev && prev.isConnected) {
      prev.focus?.({ preventScroll: true });
    }
  }

  interface StudioCtxItemOpts {
    disabled?: boolean;
    icon?: string;
    checked?: boolean;
    shortcut?: string;
    keepOpen?: boolean;
  }

  function createStudioCtxMenu(kind: string, meta?: string): HTMLDivElement {
    closeCtxMenu();
    const menu = doc.createElement('div');
    menu.className = 'st-ctx-menu';
    menu.setAttribute('role', 'menu');
    menu.dataset.wmCtxKind = kind;
    if (meta) menu.dataset.wmCtxPanel = meta;
    menu.style.zIndex = String(Math.max(4200, topFloatZ + 20));
    menu.addEventListener('contextmenu', (ce) => {
      ce.preventDefault();
      ce.stopPropagation();
    });
    return menu;
  }

  function addStudioCtxItem(
    menu: HTMLDivElement,
    label: string,
    onClick: () => void,
    itemOpts?: StudioCtxItemOpts,
  ): HTMLButtonElement {
    const btn = doc.createElement('button');
    btn.type = 'button';
    btn.className = 'st-ctx-item';
    btn.setAttribute('role', 'menuitem');
    if (itemOpts?.disabled) {
      btn.disabled = true;
    }

    const ico = doc.createElement('span');
    ico.className = 'st-ctx-icon';
    ico.setAttribute('aria-hidden', 'true');
    const iconSrc = itemOpts?.icon
      ? itemOpts.icon
      : itemOpts?.checked
        ? '/studio-icons/ribbon_checkbox_checked_16.png'
        : '';
    if (iconSrc) {
      const im = doc.createElement('img');
      im.src = iconSrc;
      im.width = 16;
      im.height = 16;
      im.alt = '';
      im.draggable = false;
      ico.appendChild(im);
    }
    btn.appendChild(ico);

    const lbl = doc.createElement('span');
    lbl.className = 'st-ctx-label';
    lbl.textContent = label;
    btn.appendChild(lbl);

    if (itemOpts?.shortcut) {
      const sc = doc.createElement('span');
      sc.className = 'st-ctx-shortcut';
      sc.textContent = itemOpts.shortcut;
      btn.appendChild(sc);
    }

    if (!itemOpts?.disabled) {
      btn.addEventListener('click', (ce) => {
        ce.stopPropagation();
        if (!itemOpts?.keepOpen) {
          closeCtxMenu();
        }
        onClick();
      });
    }
    menu.appendChild(btn);
    return btn;
  }

  function addStudioCtxSep(menu: HTMLDivElement): void {
    const sep = doc.createElement('div');
    sep.className = 'st-ctx-sep';
    sep.setAttribute('role', 'separator');
    menu.appendChild(sep);
  }

  function mountStudioCtxMenu(menu: HTMLDivElement, clientX: number, clientY: number): void {
    ctxPrevFocus = (doc.activeElement as HTMLElement | null) ?? null;
    menu.tabIndex = -1;
    const vw = win.innerWidth || 1280;
    const vh = win.innerHeight || 720;
    menu.style.maxHeight = `${Math.max(120, vh - 12)}px`;
    menu.style.overflowY = 'auto';
    doc.body.appendChild(menu);
    const mw = menu.offsetWidth || 216;
    const mh = Math.min(menu.offsetHeight || 240, Math.max(120, vh - 12));
    menu.style.left = `${Math.max(4, Math.min(clientX, vw - mw - 4))}px`;
    menu.style.top = `${Math.max(4, Math.min(clientY, vh - mh - 4))}px`;
    ctxMenuEl = menu;
    menu.focus?.({ preventScroll: true });
  }

  type QuickDockKey =
    | 'explorer'
    | 'properties'
    | 'toolbox'
    | 'output'
    | 'debugger'
    | 'asset_manager'
    | 'terrain'
    | 'material_manager'
    | 'command_bar';

  function isQuickDockVisible(key: QuickDockKey): boolean {
    if (key === 'command_bar') {
      const cb = doc.getElementById('st-cmdbar');
      return Boolean(cb && !cb.hidden);
    }
    if (key === 'asset_manager') {
      const util = panelEls.get('utility');
      if (!util || !isPanelVisible('utility')) return false;
      const title = getPanelTitle('utility').toLowerCase();
      return title.includes('asset manager') || Boolean(util.querySelector('.st-am-root'));
    }
    if (key === 'material_manager') {
      const util = panelEls.get('utility');
      if (!util || !isPanelVisible('utility')) return false;
      const title = getPanelTitle('utility').toLowerCase();
      return title.includes('material manager') || Boolean(util.querySelector('.st-mm-root'));
    }
    return isPanelVisible(key);
  }

  function clickRibbonActionButton(actionIds: string[], labelMatch: string): boolean {
    if (!ribbonBodyEl) return false;
    for (const id of actionIds) {
      const btn = ribbonBodyEl.querySelector<HTMLElement>(`[data-rib-action="${id}"], [data-rib-id="${id}"]`);
      if (btn) {
        btn.click();
        return true;
      }
    }
    const allBtns = Array.from(ribbonBodyEl.querySelectorAll<HTMLElement>('button'));
    const lower = labelMatch.toLowerCase();
    for (const btn of allBtns) {
      if ((btn.textContent || '').trim().toLowerCase() === lower) {
        btn.click();
        return true;
      }
    }
    return false;
  }

  function dispatchRibbonOrRuntimeAction(actionIds: string[], labelMatch: string): boolean {
    if (clickRibbonActionButton(actionIds, labelMatch)) return true;
    const rt = (win as unknown as {
      __STUDIO_RUNTIME__?: { exec?: (cmd: string, args?: unknown) => boolean };
    }).__STUDIO_RUNTIME__;
    if (rt?.exec) {
      for (const id of actionIds) {
        if (rt.exec(id)) return true;
      }
    }
    return false;
  }

  function toggleQuickDock(key: QuickDockKey): void {
    const wasmBridge = (win as unknown as {
      __STUDIO_WASM__?: { dispatchEvent?: (kind: number, id: number, text?: string) => void };
    }).__STUDIO_WASM__;

    if (key === 'explorer') {
      if (wasmBridge?.dispatchEvent) {
        wasmBridge.dispatchEvent(9, 20);
        return;
      }
    } else if (key === 'properties') {
      if (wasmBridge?.dispatchEvent) {
        wasmBridge.dispatchEvent(9, 21);
        return;
      }
    } else if (key === 'output') {
      if (wasmBridge?.dispatchEvent) {
        wasmBridge.dispatchEvent(9, 22);
        return;
      }
    } else if (key === 'command_bar') {
      if (wasmBridge?.dispatchEvent) {
        wasmBridge.dispatchEvent(9, 23);
        return;
      }
      const cb = doc.getElementById('st-cmdbar');
      if (cb) cb.hidden = !cb.hidden;
      return;
    } else if (key === 'toolbox') {
      if (isPanelVisible('toolbox')) {
        closePanel('toolbox');
        return;
      }
      if (dispatchRibbonOrRuntimeAction(['luaToolboxAction'], 'Toolbox')) return;
    } else if (key === 'terrain') {
      if (isPanelVisible('terrain')) {
        closePanel('terrain');
        return;
      }
      if (dispatchRibbonOrRuntimeAction(['toggleTerrainToolsDockAction', 'toggleTerrainToolsDockAliasAction'], 'Terrain Editor')) {
        return;
      }
    } else if (key === 'asset_manager') {
      if (isQuickDockVisible('asset_manager')) {
        closePanel('utility');
        return;
      }
      if (dispatchRibbonOrRuntimeAction(['toggleAssetManagerDockAction', 'packageManagerAction'], 'Asset Manager')) {
        return;
      }
    } else if (key === 'material_manager') {
      if (isQuickDockVisible('material_manager')) {
        closePanel('utility');
        return;
      }
      if (dispatchRibbonOrRuntimeAction(['materialManagerAction', 'materialGeneratorAction'], 'Material Manager')) {
        return;
      }
    } else if (key === 'debugger') {
      if (isPanelVisible('debugger')) {
        closePanel('debugger');
        return;
      }
      if (dispatchRibbonOrRuntimeAction(['breakpointsDockWidgetActionV2', 'callStackDockWidgetActionV2', 'watchDockWidgetActionV2'], 'Debugger')) {
        return;
      }
    }

    // Direct DOM fallback if panel is registered in panelEls
    const panelId: PanelId = key === 'asset_manager' || key === 'material_manager' ? 'utility' : key;
    const el = panelEls.get(panelId);
    if (el) {
      const nextHidden = isPanelVisible(panelId);
      panelUserHidden.set(panelId, nextHidden);
      internalMutation = true;
      try {
        el.hidden = nextHidden;
      } finally {
        internalMutation = false;
      }
      applyLayoutToDom();
      notifyViewportResize();
    }
  }

  function openTitlebarContextMenu(ev: MouseEvent, panelId: PanelId): void {
    ev.preventDefault();
    ev.stopPropagation();

    const st = ensurePanelState(panelId);
    const menu = createStudioCtxMenu('dock-titlebar', panelId);

    const isFloating = st.zone === 'float' && !st.autoHide;
    const isDocked = st.zone !== 'float' && !st.autoHide;

    // Canonical Roblox Studio 0.578 QtitanDocking dock titlebar menu
    addStudioCtxItem(menu, 'Float', () => togglePanelFloat(panelId), { disabled: isFloating });
    addStudioCtxItem(menu, isPanelPoppedOut(panelId) ? 'Re-dock Window' : 'Pop Out Window', () => {
      if (isPanelPoppedOut(panelId)) redockPopoutPanel(panelId);
      else popoutPanel(panelId);
    });
    addStudioCtxItem(
      menu,
      'Dock',
      () => {
        const targetZone = st.lastDockedZone || getSpec(panelId).defaultZone;
        if (st.groupId && layout.tabGroups[st.groupId]) {
          dockTabGroup(st.groupId, targetZone);
        } else {
          dockPanel(panelId, targetZone);
        }
      },
      { disabled: isDocked },
    );
    addStudioCtxItem(menu, 'Auto Hide', () => togglePanelAutoHide(panelId), {
      checked: Boolean(st.autoHide),
    });
    addStudioCtxItem(menu, 'Hide', () => closePanel(panelId), {
      icon: '/studio-icons/ctx_close.png',
    });

    addStudioCtxSep(menu);

    const quickDocks: Array<{ key: QuickDockKey; label: string }> = [
      { key: 'explorer', label: 'Explorer' },
      { key: 'properties', label: 'Properties' },
      { key: 'toolbox', label: 'Toolbox' },
      { key: 'output', label: 'Output' },
      { key: 'debugger', label: 'Debugger' },
      { key: 'asset_manager', label: 'Asset Manager' },
      { key: 'terrain', label: 'Terrain Editor' },
      { key: 'material_manager', label: 'Material Manager' },
      { key: 'command_bar', label: 'Command Bar' },
    ];

    for (const qd of quickDocks) {
      addStudioCtxItem(menu, qd.label, () => toggleQuickDock(qd.key), {
        checked: isQuickDockVisible(qd.key),
      });
    }

    addStudioCtxSep(menu);
    for (const preset of STUDIO_LAYOUT_PRESETS) {
      addStudioCtxItem(menu, `Layout: ${preset}`, () => applyLayoutPreset(preset));
    }
    const customNames = listCustomLayouts();
    for (const cname of customNames) {
      addStudioCtxItem(menu, `Custom: ${cname}`, () => loadCustomLayout(cname));
    }

    addStudioCtxSep(menu);
    addStudioCtxItem(menu, 'Reset Layout', () => resetLayout());

    mountStudioCtxMenu(menu, ev.clientX, ev.clientY);
  }

  const QAB_CUSTOMIZE_ITEMS: Array<{ id: string; label: string; selector: string }> = [
    { id: 'new', label: 'New', selector: '[data-qab="new"]' },
    { id: 'testmode', label: 'Test Mode', selector: '#st-mez-testmode, [data-qab="testmode"]' },
    { id: 'play', label: 'Play', selector: '.st-qab-play-split, [data-qab="play"]' },
    { id: 'pause', label: 'Pause', selector: '[data-qab="pause"]' },
    { id: 'stop', label: 'Stop', selector: '[data-qab="stop"]' },
    { id: 'sim-context', label: 'Client / Server', selector: '[data-qab="sim-context"]' },
    { id: 'undo', label: 'Undo', selector: '[data-qab="undo"]' },
    { id: 'redo', label: 'Redo', selector: '[data-qab="redo"]' },
  ];

  function applyRibbonAndQabState(): void {
    const minimized = Boolean(layout.ribbonMinimized);
    if (studioAppEl) {
      studioAppEl.classList.toggle('st-wm-ribbon-minimized', minimized);
    } else if (doc.body) {
      doc.body.classList.toggle('st-wm-ribbon-minimized', minimized);
    }
    if (ribbonBodyEl) {
      ribbonBodyEl.setAttribute('aria-hidden', minimized ? 'true' : 'false');
      if (ribbonBodyEl.hidden !== minimized) {
        const prevMut = internalMutation;
        internalMutation = true;
        try {
          ribbonBodyEl.hidden = minimized;
        } finally {
          internalMutation = prevMut;
        }
      }
    }
    if (ribbonMinBtnEl) {
      ribbonMinBtnEl.classList.toggle('is-collapsed', minimized);
      ribbonMinBtnEl.title = minimized ? 'Expand Ribbon (Ctrl+F1)' : 'Collapse Ribbon (Ctrl+F1)';
      ribbonMinBtnEl.setAttribute('aria-label', minimized ? 'Expand Ribbon' : 'Collapse Ribbon');
      ribbonMinBtnEl.setAttribute('aria-expanded', minimized ? 'false' : 'true');
    }

    const below = Boolean(layout.qabBelowRibbon);
    if (qabEl && qabBelowBarEl) {
      if (below) {
        if (qabEl.parentElement !== qabBelowBarEl) {
          qabBelowBarEl.appendChild(qabEl);
        }
        qabBelowBarEl.hidden = qabEl.hidden;
      } else {
        const restoreHost = qabHomeParent && qabHomeParent.isConnected ? qabHomeParent : topbarEl;
        if (restoreHost && qabEl.parentElement !== restoreHost) {
          if (qabHomeNextSibling && qabHomeNextSibling.parentNode === restoreHost) {
            restoreHost.insertBefore(qabEl, qabHomeNextSibling);
          } else if (tabsEl && tabsEl.parentElement === restoreHost) {
            restoreHost.insertBefore(qabEl, tabsEl);
          } else {
            restoreHost.appendChild(qabEl);
          }
        }
        qabBelowBarEl.hidden = true;
      }
    }

    if (qabEl) {
      const hiddenSet = new Set(layout.qabHiddenButtons ?? []);
      for (const item of QAB_CUSTOMIZE_ITEMS) {
        const nodes = qabEl.querySelectorAll<HTMLElement>(item.selector);
        nodes.forEach((node) => {
          node.classList.toggle('st-wm-qab-hidden-btn', hiddenSet.has(item.id));
        });
      }
    }
  }

  function setRibbonMinimized(minimized: boolean): void {
    if (destroyed) return;
    layout.ribbonMinimized = Boolean(minimized);
    applyRibbonAndQabState();
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function setQabBelowRibbon(below: boolean): void {
    if (destroyed) return;
    layout.qabBelowRibbon = Boolean(below);
    applyRibbonAndQabState();
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function toggleQabButtonVisibility(btnId: string): void {
    const hidden = new Set(layout.qabHiddenButtons ?? []);
    if (hidden.has(btnId)) hidden.delete(btnId);
    else hidden.add(btnId);
    layout.qabHiddenButtons = Array.from(hidden);
    applyRibbonAndQabState();
    saveLayoutImmediate();
  }

  function openCustomizeQabMenu(clientX: number, clientY: number): void {
    const menu = createStudioCtxMenu('qab-customize');
    const hidden = new Set(layout.qabHiddenButtons ?? []);
    const availableItems = qabEl
      ? QAB_CUSTOMIZE_ITEMS.filter((item) => Boolean(qabEl.querySelector(item.selector)))
      : QAB_CUSTOMIZE_ITEMS;
    const menuItems = availableItems.length > 0 ? availableItems : QAB_CUSTOMIZE_ITEMS;

    for (const item of menuItems) {
      addStudioCtxItem(
        menu,
        item.label,
        () => {
          toggleQabButtonVisibility(item.id);
          openCustomizeQabMenu(clientX, clientY);
        },
        {
          checked: !hidden.has(item.id),
          keepOpen: true,
        },
      );
    }

    addStudioCtxSep(menu);
    addStudioCtxItem(menu, 'Reset Quick Access Toolbar', () => {
      layout.qabHiddenButtons = [];
      layout.qabBelowRibbon = false;
      applyRibbonAndQabState();
      applyLayoutToDom();
      notifyViewportResize();
      saveLayoutImmediate();
    });

    mountStudioCtxMenu(menu, clientX, clientY);
  }

  function openRibbonContextMenu(ev: MouseEvent): void {
    ev.preventDefault();
    ev.stopPropagation();

    const menu = createStudioCtxMenu('ribbon-qab');
    const minimized = Boolean(layout.ribbonMinimized);
    const below = Boolean(layout.qabBelowRibbon);

    // Canonical Roblox Studio 0.578 QtitanRibbon + RobloxQuickAccessConfig menu
    addStudioCtxItem(menu, 'Minimize the Ribbon', () => setRibbonMinimized(!minimized), {
      checked: minimized,
      shortcut: 'Ctrl+F1',
    });
    addStudioCtxItem(
      menu,
      below
        ? 'Show Quick Access Toolbar Above the Ribbon'
        : 'Show Quick Access Toolbar Below the Ribbon',
      () => setQabBelowRibbon(!below),
    );
    addStudioCtxSep(menu);
    addStudioCtxItem(
      menu,
      'Customize Quick Access Toolbar...',
      () => {
        win.dispatchEvent(new CustomEvent('studio:customize-qab'));
        openCustomizeQabMenu(ev.clientX, ev.clientY);
      },
      {
        icon: '/studio-icons/ctx_settings.png',
      },
    );

    mountStudioCtxMenu(menu, ev.clientX, ev.clientY);
  }

  let resizeNotifyRaf = 0;

  function notifyViewportResize(): void {
    win.dispatchEvent(new Event('resize'));
  }

  function scheduleViewportResize(): void {
    if (resizeNotifyRaf !== 0) return;
    resizeNotifyRaf = win.requestAnimationFrame(() => {
      resizeNotifyRaf = 0;
      if (!destroyed) win.dispatchEvent(new Event('resize'));
    });
  }

  function readCachedWsSize(): { w: number; h: number } {
    const wsRect = workspaceEl?.getBoundingClientRect();
    return {
      w: wsRect && wsRect.width > 100 ? wsRect.width : win.innerWidth || 1280,
      h: wsRect && wsRect.height > 100 ? wsRect.height : Math.max(400, (win.innerHeight || 720) - 168),
    };
  }

  // ---- Decorate every real .st-dock-panel with resize handles & collapse button ----
  function decoratePanel(panelId: PanelId, el: HTMLElement): void {
    if (!el.dataset.wmDecorated) {
      el.dataset.wmDecorated = '1';
      const createdHandles: HTMLElement[] = [];
      const edges: ResizeEdge[] = ['n', 's', 'e', 'w', 'nw', 'ne', 'sw', 'se'];
      for (const edge of edges) {
        const h = doc.createElement('div');
        h.className = 'st-wm-resize-handle';
        h.dataset.edge = edge;
        h.dataset.wmPanel = panelId;
        h.addEventListener('pointerdown', (ev) => onPanelEdgeResizeStart(ev, panelId, edge));
        h.addEventListener('contextmenu', (ev) => {
          ev.preventDefault();
          ev.stopPropagation();
        });
        el.appendChild(h);
        createdHandles.push(h);
      }

      const titlebar = el.querySelector('.st-dock-titlebar') as HTMLElement | null;
      let createdCollapseBtn: HTMLButtonElement | null = null;
      let createdPinBtn: HTMLButtonElement | null = null;
      const onTitleDown = (ev: PointerEvent) => onTitlebarPointerDown(ev, panelId);
      const onTitleDblClick = (ev: MouseEvent) => {
        if (asElement(ev.target)?.closest('button, input, select')) return;
        togglePanelFloat(panelId);
      };
      const onTitleCtx = (ev: MouseEvent) => {
        openTitlebarContextMenu(ev, panelId);
      };

      if (titlebar) {
        const closeBtn = titlebar.querySelector('.st-dock-close') as HTMLElement | null;
        let actions = titlebar.querySelector('.st-wm-title-actions') as HTMLElement | null;
        if (!actions) {
          actions = doc.createElement('span');
          actions.className = 'st-wm-title-actions';
          if (closeBtn) {
            titlebar.insertBefore(actions, closeBtn);
          } else {
            titlebar.appendChild(actions);
          }
        }

        if (!actions.querySelector('.st-wm-collapse-btn')) {
          const collapseBtn = doc.createElement('button');
          collapseBtn.type = 'button';
          collapseBtn.className = 'st-wm-collapse-btn';
          updateCollapseButton(collapseBtn, Boolean(ensurePanelState(panelId).collapsed));
          collapseBtn.addEventListener('click', (ev) => {
            ev.stopPropagation();
            const st = ensurePanelState(panelId);
            setPanelCollapsed(panelId, !st.collapsed);
          });
          actions.appendChild(collapseBtn);
          createdCollapseBtn = collapseBtn;
        }

        if (!actions.querySelector('.st-wm-pin-btn')) {
          const pinBtn = doc.createElement('button');
          pinBtn.type = 'button';
          pinBtn.className = 'st-wm-pin-btn';
          updatePinButton(pinBtn, Boolean(ensurePanelState(panelId).autoHide));
          pinBtn.addEventListener('click', (ev) => {
            ev.stopPropagation();
            togglePanelAutoHide(panelId);
          });
          actions.appendChild(pinBtn);
          createdPinBtn = pinBtn;
        }

        if (closeBtn && closeBtn.parentElement !== actions) {
          actions.appendChild(closeBtn);
        }

        titlebar.addEventListener('pointerdown', onTitleDown);
        titlebar.addEventListener('dblclick', onTitleDblClick);
        titlebar.addEventListener('contextmenu', onTitleCtx);
      }

      const onPanelDown = () => {
        const st = ensurePanelState(panelId);
        if (st.zone === 'float' && !st.autoHide) {
          bringToFront(panelId);
        }
      };
      el.addEventListener('pointerdown', onPanelDown);

      panelCleanups.push(() => {
        delete el.dataset.wmDecorated;
        el.removeEventListener('pointerdown', onPanelDown);
        if (titlebar) {
          titlebar.removeEventListener('pointerdown', onTitleDown);
          titlebar.removeEventListener('dblclick', onTitleDblClick);
          titlebar.removeEventListener('contextmenu', onTitleCtx);
        }
        for (const h of createdHandles) h.remove();
        createdCollapseBtn?.remove();
        createdPinBtn?.remove();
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
      if (p.autoHide || popoutWindows.has(id)) continue;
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
      el = doc.createElement('div');
      el.className = 'st-wm-tabgroup';
      el.dataset.wmGroupId = groupId;
      const body = doc.createElement('div');
      body.className = 'st-wm-tabgroup-body';
      const bar = doc.createElement('div');
      bar.className = 'st-wm-tabbar';
      bar.setAttribute('role', 'tablist');
      bar.addEventListener('contextmenu', (ev) => {
        const tabBtn = asElement(ev.target)?.closest<HTMLElement>('.st-wm-tab');
        const pid = tabBtn?.dataset.wmTabPanel;
        if (pid) {
          openTitlebarContextMenu(ev, pid);
        } else {
          ev.preventDefault();
          ev.stopPropagation();
        }
      });
      bar.addEventListener('keydown', (ke) => {
        if (ke.key !== 'ArrowLeft' && ke.key !== 'ArrowRight' && ke.key !== 'Home' && ke.key !== 'End') return;
        const tabs = Array.from(bar.querySelectorAll<HTMLButtonElement>('.st-wm-tab'));
        if (tabs.length < 2) return;
        const curIdx = tabs.indexOf(doc.activeElement as HTMLButtonElement);
        let nextIdx = curIdx >= 0 ? curIdx : 0;
        if (ke.key === 'ArrowRight') nextIdx = (nextIdx + 1) % tabs.length;
        else if (ke.key === 'ArrowLeft') nextIdx = (nextIdx - 1 + tabs.length) % tabs.length;
        else if (ke.key === 'Home') nextIdx = 0;
        else if (ke.key === 'End') nextIdx = tabs.length - 1;
        const nextBtn = tabs[nextIdx];
        const nextPid = nextBtn?.dataset.wmTabPanel;
        if (nextPid) {
          ke.preventDefault();
          setActiveTab(groupId, nextPid);
          const refreshed = bar.querySelector<HTMLButtonElement>(`.st-wm-tab[data-wm-tab-panel="${nextPid}"]`);
          refreshed?.focus();
        }
      });
      bar.addEventListener('auxclick', (ev) => {
        if (ev.button !== 1) return;
        const tabBtn = asElement(ev.target)?.closest<HTMLElement>('.st-wm-tab');
        const pid = tabBtn?.dataset.wmTabPanel;
        if (pid) {
          ev.preventDefault();
          ev.stopPropagation();
          closePanel(pid);
        }
      });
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
      pEl.classList.remove('st-wm-floating', 'st-wm-collapsed', 'st-wm-autohide-popup');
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
      const btn = doc.createElement('button');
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
    const sp = doc.createElement('div');
    sp.className = orientation === 'h' ? 'st-wm-dyn-split-h' : 'st-wm-dyn-split-v';
    sp.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
    });
    sp.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
      if (
        (itemA.kind === 'panel' && layout.panels[itemA.id]?.collapsed) ||
        (itemB.kind === 'panel' && layout.panels[itemB.id]?.collapsed)
      ) {
        return;
      }
      const activePointerId = ev.pointerId;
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

      let rafId = 0;
      let latestPos = startPos;

      const apply = () => {
        const delta = latestPos - startPos;
        const fracA = clamp((wA / sumW) * pairPx + delta, 80, pairPx - 80) / pairPx;
        setItemWeight(itemA, Math.max(0.15, sumW * fracA));
        setItemWeight(itemB, Math.max(0.15, sumW * (1 - fracA)));
        applyZoneFlexWeights(zone, items);
        scheduleViewportResize();
      };
      const onMove = (me: PointerEvent) => {
        if (me.pointerId !== activePointerId) return;
        latestPos = orientation === 'h' ? me.clientY : me.clientX;
        if (rafId === 0) {
          rafId = win.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = (ue?: Event) => {
        if (ue && 'pointerId' in ue && (ue as PointerEvent).pointerId !== activePointerId) return;
        if (rafId !== 0) {
          win.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        win.removeEventListener('pointermove', onMove);
        win.removeEventListener('pointerup', onUp);
        win.removeEventListener('pointercancel', onUp);
        win.removeEventListener('blur', onUp);
        saveLayoutImmediate();
      };
      win.addEventListener('pointermove', onMove);
      win.addEventListener('pointerup', onUp);
      win.addEventListener('pointercancel', onUp);
      win.addEventListener('blur', onUp);
    });
    sp.addEventListener('dblclick', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
      const avg = (getItemWeight(itemA) + getItemWeight(itemB)) / 2;
      setItemWeight(itemA, Math.max(0.15, avg));
      setItemWeight(itemB, Math.max(0.15, avg));
      applyZoneFlexWeights(zone, getZoneItems(zone));
      notifyViewportResize();
      saveLayoutImmediate();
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
    const activeItems = items.filter((it) => !(it.kind === 'panel' && layout.panels[it.id]?.collapsed));
    const total = activeItems.reduce((acc, it) => acc + getItemWeight(it), 0) || 1;
    for (const item of activeItems) {
      const el = getItemElement(item);
      if (!el) continue;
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
          updateCollapseButton(el.querySelector('.st-wm-collapse-btn'), st.collapsed);
          updatePinButton(el.querySelector('.st-wm-pin-btn'), Boolean(st.autoHide));
          el.classList.remove('st-wm-autohide-popup');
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
    } else {
      for (const item of items) {
        const el = getItemElement(item);
        if (el) {
          el.style.flex = '1 1 auto';
          el.style.height = '';
        }
      }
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
        if (gEl.parentElement !== doc.body) {
          doc.body.appendChild(gEl);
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
        updateCollapseButton(pEl.querySelector('.st-wm-collapse-btn'), pState.collapsed);
        pEl.style.left = `${rect.x}px`;
        pEl.style.top = `${rect.y}px`;
        pEl.style.width = `${rect.w}px`;
        pEl.style.height = pState.collapsed ? `${STUDIO_WM_CONSTANTS.TITLEBAR_H}px` : `${rect.h}px`;
        pEl.style.flex = '';
        if (!pEl.style.zIndex) {
          topFloatZ += 1;
          pEl.style.zIndex = String(topFloatZ);
        }
        if (pEl.parentElement !== doc.body) {
          doc.body.appendChild(pEl);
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

  function renderAutoHideStrips(): void {
    const buckets: Record<AutoHideEdge, PanelId[]> = { left: [], right: [], bottom: [] };

    for (const [id, p] of Object.entries(layout.panels)) {
      const el = panelEls.get(id);
      if (!el) continue;
      updatePinButton(el.querySelector('.st-wm-pin-btn'), Boolean(p.autoHide));
      if (!p.autoHide) {
        el.classList.remove('st-wm-autohide-popup');
        continue;
      }
      if (!isPanelVisible(id)) {
        el.classList.remove('st-wm-autohide-popup');
        el.hidden = true;
        if (activeAutoHidePanelId === id) activeAutoHidePanelId = null;
        continue;
      }
      const edge: AutoHideEdge = p.autoHideEdge ?? p.lastDockedZone ?? getSpec(id).defaultZone;
      buckets[edge].push(id);
    }

    const renderStrip = (edge: AutoHideEdge, stripEl: HTMLElement | null) => {
      if (!stripEl) return;
      if (!stripEl.dataset.wmCtxBound) {
        stripEl.dataset.wmCtxBound = '1';
        stripEl.addEventListener('contextmenu', (ev) => {
          const tabBtn = asElement(ev.target)?.closest<HTMLElement>('.st-wm-autohide-tab');
          const pid = tabBtn?.dataset.wmAutohidePanel;
          if (pid) {
            openTitlebarContextMenu(ev, pid);
          } else {
            ev.preventDefault();
            ev.stopPropagation();
          }
        });
      }
      const ids = buckets[edge];
      stripEl.innerHTML = '';
      stripEl.hidden = ids.length === 0;
      for (const pid of ids) {
        const tab = doc.createElement('button');
        tab.type = 'button';
        tab.className = `st-wm-autohide-tab${activeAutoHidePanelId === pid ? ' is-active' : ''}`;
        tab.dataset.wmAutohidePanel = pid;
        tab.dataset.wmAutohideEdge = edge;
        tab.title = getPanelTitle(pid);
        tab.textContent = getPanelTitle(pid);
        tab.setAttribute('aria-expanded', activeAutoHidePanelId === pid ? 'true' : 'false');
        tab.addEventListener('click', (ev) => {
          ev.stopPropagation();
          activeAutoHidePanelId = activeAutoHidePanelId === pid ? null : pid;
          applyLayoutToDom();
        });
        stripEl.appendChild(tab);
      }
    };

    renderStrip('left', autoHideLeftEl);
    renderStrip('right', autoHideRightEl);
    renderStrip('bottom', autoHideBottomEl);

    // Position the active auto-hide panel as a floating overlay anchored to its edge
    const wsRect = workspaceEl?.getBoundingClientRect() ?? {
      left: 0,
      top: 146,
      width: win.innerWidth || 1280,
      height: Math.max(400, (win.innerHeight || 720) - 170),
      right: win.innerWidth || 1280,
      bottom: (win.innerHeight || 720) - 24,
    };

    for (const edge of ['left', 'right', 'bottom'] as AutoHideEdge[]) {
      for (const pid of buckets[edge]) {
        const el = panelEls.get(pid);
        if (!el) continue;
        const spec = getSpec(pid);
        if (pid === activeAutoHidePanelId) {
          el.classList.remove('st-wm-floating', 'st-wm-tab-inactive', 'st-wm-collapsed');
          el.classList.add('st-wm-autohide-popup');
          el.hidden = false;
          el.style.flex = '';
          el.style.zIndex = String(STUDIO_WM_CONSTANTS.AUTOHIDE_POPUP_Z);

          if (edge === 'left') {
            const stripR = autoHideLeftEl?.getBoundingClientRect();
            const vwAvail = Math.max(160, (win.innerWidth || 1280) - STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS - 8);
            const w = Math.min(vwAvail, clamp(layout.leftWidth, spec.minW, Math.max(spec.minW, wsRect.width - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_W)));
            el.style.left = `${Math.round(stripR ? stripR.right : wsRect.left + STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS)}px`;
            el.style.top = `${Math.round(wsRect.top)}px`;
            el.style.width = `${Math.round(w)}px`;
            el.style.height = `${Math.round(wsRect.height)}px`;
          } else if (edge === 'right') {
            const stripR = autoHideRightEl?.getBoundingClientRect();
            const vwAvail = Math.max(160, (win.innerWidth || 1280) - STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS - 8);
            const w = Math.min(vwAvail, clamp(layout.rightWidth, spec.minW, Math.max(spec.minW, wsRect.width - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_W)));
            const rightEdge = stripR ? stripR.left : wsRect.right - STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS;
            el.style.left = `${Math.round(Math.max(0, rightEdge - w))}px`;
            el.style.top = `${Math.round(wsRect.top)}px`;
            el.style.width = `${Math.round(w)}px`;
            el.style.height = `${Math.round(wsRect.height)}px`;
          } else {
            const cRect = centerCol?.getBoundingClientRect() ?? wsRect;
            const stripR = autoHideBottomEl?.getBoundingClientRect();
            const vhAvail = Math.max(80, (win.innerHeight || 720) - 48);
            const h = Math.min(vhAvail, clamp(layout.bottomHeight, spec.minH, Math.max(spec.minH, wsRect.height - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_H)));
            const bottomEdge = stripR ? stripR.top : cRect.bottom - STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS;
            el.style.left = `${Math.round(cRect.left)}px`;
            el.style.top = `${Math.round(Math.max(wsRect.top, bottomEdge - h))}px`;
            el.style.width = `${Math.round(cRect.width)}px`;
            el.style.height = `${Math.round(h)}px`;
          }
          if (el.parentElement !== doc.body) {
            doc.body.appendChild(el);
          }
        } else {
          el.classList.remove('st-wm-autohide-popup');
          el.hidden = true;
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
      // Hide any tab group containers whose member panels are all currently hidden so
      // floating or docked tab groups never remain as empty ghost shells.
      for (const [gid, gEl] of tabGroupEls) {
        const g = layout.tabGroups[gid];
        const anyVis = Boolean(g && g.panelIds.some((pid) => panelEls.has(pid) && isPanelVisible(pid)));
        if (!anyVis) {
          gEl.hidden = true;
        }
      }
      clampLayoutToViewport();
      applyRibbonAndQabState();

      const hasLeft = mountDockedZone('left', leftCol, 'h');
      const hasRight = mountDockedZone('right', rightCol, 'h');
      const hasBottom = mountDockedZone('bottom', bottomDockEl, 'v');
      const hasCenter = mountDockedZone('center', centerDockEl, 'h');
      mountFloatingItems();
      renderAutoHideStrips();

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

      doc.documentElement.style.setProperty('--st-left-dock-width', `${layout.leftWidth}px`);
      doc.documentElement.style.setProperty('--st-right-dock-width', `${layout.rightWidth}px`);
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
      const activePointerId = ev.pointerId;
      const startX = ev.clientX;
      const startY = ev.clientY;
      const startVal =
        axis === 'left' ? layout.leftWidth : axis === 'right' ? layout.rightWidth : layout.bottomHeight;
      const cachedWs = readCachedWsSize();
      let rafId = 0;
      let latestX = startX;
      let latestY = startY;

      const apply = () => {
        if (axis === 'left') {
          layout.leftWidth = startVal + (latestX - startX);
        } else if (axis === 'right') {
          layout.rightWidth = startVal - (latestX - startX);
        } else {
          layout.bottomHeight = startVal - (latestY - startY);
        }
        clampLayoutToViewport(cachedWs);
        if (axis === 'left' && leftCol) {
          leftCol.style.flexBasis = `${layout.leftWidth}px`;
          leftCol.style.width = `${layout.leftWidth}px`;
          doc.documentElement.style.setProperty('--st-left-dock-width', `${layout.leftWidth}px`);
        } else if (axis === 'right' && rightCol) {
          rightCol.style.flexBasis = `${layout.rightWidth}px`;
          rightCol.style.width = `${layout.rightWidth}px`;
          doc.documentElement.style.setProperty('--st-right-dock-width', `${layout.rightWidth}px`);
        } else if (axis === 'bottom' && bottomDockEl) {
          bottomDockEl.style.flexBasis = `${layout.bottomHeight}px`;
          bottomDockEl.style.height = `${layout.bottomHeight}px`;
        }
        scheduleViewportResize();
      };
      const onMove = (me: PointerEvent) => {
        if (me.pointerId !== activePointerId) return;
        latestX = me.clientX;
        latestY = me.clientY;
        if (rafId === 0) {
          rafId = win.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = (ue?: Event) => {
        if (ue && 'pointerId' in ue && (ue as PointerEvent).pointerId !== activePointerId) return;
        if (rafId !== 0) {
          win.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        win.removeEventListener('pointermove', onMove);
        win.removeEventListener('pointerup', onUp);
        win.removeEventListener('pointercancel', onUp);
        win.removeEventListener('blur', onUp);
        saveLayoutImmediate();
      };
      win.addEventListener('pointermove', onMove);
      win.addEventListener('pointerup', onUp);
      win.addEventListener('pointercancel', onUp);
      win.addEventListener('blur', onUp);
    };
    const onCtx = (ev: MouseEvent) => {
      ev.preventDefault();
      ev.stopPropagation();
    };
    const onDblClick = (ev: MouseEvent) => {
      ev.preventDefault();
      ev.stopPropagation();
      if (axis === 'left') layout.leftWidth = STUDIO_WM_CONSTANTS.DEFAULT_LEFT_W;
      else if (axis === 'right') layout.rightWidth = STUDIO_WM_CONSTANTS.DEFAULT_RIGHT_W;
      else layout.bottomHeight = STUDIO_WM_CONSTANTS.DEFAULT_BOTTOM_H;
      applyLayoutToDom();
      notifyViewportResize();
      saveLayoutImmediate();
    };
    el.addEventListener('pointerdown', handler, true);
    el.addEventListener('contextmenu', onCtx);
    el.addEventListener('dblclick', onDblClick);
    splitterCleanups.push(() => {
      el.removeEventListener('pointerdown', handler, true);
      el.removeEventListener('contextmenu', onCtx);
      el.removeEventListener('dblclick', onDblClick);
    });
  }

  bindColumnSplitter(splitLeft, 'left');
  bindColumnSplitter(splitRight, 'right');
  bindColumnSplitter(splitOutput, 'bottom');

  // Guard static splitters and bind Ribbon / Quick Access Bar context menu
  const chromeCtxCleanups: Array<() => void> = [];
  const bindNoLeakCtx = (el: HTMLElement | null, handler?: (ev: MouseEvent) => void) => {
    if (!el) return;
    const listener = handler ?? ((ev: MouseEvent) => {
      ev.preventDefault();
      ev.stopPropagation();
    });
    el.addEventListener('contextmenu', listener);
    chromeCtxCleanups.push(() => el.removeEventListener('contextmenu', listener));
  };

  bindNoLeakCtx(splitProps);
  bindNoLeakCtx(topbarEl, openRibbonContextMenu);
  bindNoLeakCtx(ribbonBodyEl, openRibbonContextMenu);
  bindNoLeakCtx(qabBelowBarEl, openRibbonContextMenu);

  // ---- Per-Panel Edge Resize (Docked & Floating) ----
  function onPanelEdgeResizeStart(ev: PointerEvent, panelId: PanelId, edge: ResizeEdge): void {
    if (ev.button !== 0) return;
    ev.preventDefault();
    ev.stopPropagation();

    const st = ensurePanelState(panelId);
    const spec = getSpec(panelId);
    const activePointerId = ev.pointerId;
    const startX = ev.clientX;
    const startY = ev.clientY;

    // Auto-hide popup edge resizing: resize the corresponding dock dimension and live-update popup rect
    if (st.autoHide) {
      const popupEl = panelEls.get(panelId);
      const autoEdge: AutoHideEdge = st.autoHideEdge ?? st.lastDockedZone ?? spec.defaultZone;
      if (!popupEl || activeAutoHidePanelId !== panelId) return;
      const wsRect = workspaceEl?.getBoundingClientRect() ?? {
        left: 0,
        top: 146,
        width: win.innerWidth || 1280,
        height: Math.max(400, (win.innerHeight || 720) - 170),
        right: win.innerWidth || 1280,
        bottom: (win.innerHeight || 720) - 24,
      };
      if (autoEdge === 'left' && edge === 'e') {
        const startW = layout.leftWidth;
        let rafId = 0;
        let latestX = startX;
        const apply = () => {
          const maxW = Math.min(STUDIO_WM_CONSTANTS.MAX_LEFT_W, Math.max(spec.minW, wsRect.width - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_W));
          layout.leftWidth = Math.round(clamp(startW + (latestX - startX), spec.minW, maxW));
          popupEl.style.width = `${layout.leftWidth}px`;
          doc.documentElement.style.setProperty('--st-left-dock-width', `${layout.leftWidth}px`);
        };
        const onMove = (me: PointerEvent) => {
          latestX = me.clientX;
          if (rafId === 0) {
            rafId = win.requestAnimationFrame(() => {
              rafId = 0;
              apply();
            });
          }
        };
        const onUp = () => {
          if (rafId !== 0) {
            win.cancelAnimationFrame(rafId);
            rafId = 0;
            apply();
          }
          win.removeEventListener('pointermove', onMove);
          win.removeEventListener('pointerup', onUp);
          saveLayoutImmediate();
        };
        win.addEventListener('pointermove', onMove);
        win.addEventListener('pointerup', onUp);
      } else if (autoEdge === 'right' && edge === 'w') {
        const startW = layout.rightWidth;
        const stripR = autoHideRightEl?.getBoundingClientRect();
        const rightAnchor = stripR ? stripR.left : wsRect.right - STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS;
        let rafId = 0;
        let latestX = startX;
        const apply = () => {
          const maxW = Math.min(STUDIO_WM_CONSTANTS.MAX_RIGHT_W, Math.max(spec.minW, wsRect.width - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_W));
          layout.rightWidth = Math.round(clamp(startW - (latestX - startX), spec.minW, maxW));
          popupEl.style.left = `${Math.round(Math.max(0, rightAnchor - layout.rightWidth))}px`;
          popupEl.style.width = `${layout.rightWidth}px`;
          doc.documentElement.style.setProperty('--st-right-dock-width', `${layout.rightWidth}px`);
        };
        const onMove = (me: PointerEvent) => {
          latestX = me.clientX;
          if (rafId === 0) {
            rafId = win.requestAnimationFrame(() => {
              rafId = 0;
              apply();
            });
          }
        };
        const onUp = () => {
          if (rafId !== 0) {
            win.cancelAnimationFrame(rafId);
            rafId = 0;
            apply();
          }
          win.removeEventListener('pointermove', onMove);
          win.removeEventListener('pointerup', onUp);
          saveLayoutImmediate();
        };
        win.addEventListener('pointermove', onMove);
        win.addEventListener('pointerup', onUp);
      } else if (autoEdge === 'bottom' && edge === 'n') {
        const startH = layout.bottomHeight;
        const cRect = centerCol?.getBoundingClientRect() ?? wsRect;
        const stripR = autoHideBottomEl?.getBoundingClientRect();
        const bottomAnchor = stripR ? stripR.top : cRect.bottom - STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS;
        let rafId = 0;
        let latestY = startY;
        const apply = () => {
          const maxH = Math.min(STUDIO_WM_CONSTANTS.MAX_BOTTOM_H, Math.max(spec.minH, wsRect.height - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_H));
          layout.bottomHeight = Math.round(clamp(startH - (latestY - startY), spec.minH, maxH));
          popupEl.style.top = `${Math.round(Math.max(wsRect.top, bottomAnchor - layout.bottomHeight))}px`;
          popupEl.style.height = `${layout.bottomHeight}px`;
        };
        const onMove = (me: PointerEvent) => {
          latestY = me.clientY;
          if (rafId === 0) {
            rafId = win.requestAnimationFrame(() => {
              rafId = 0;
              apply();
            });
          }
        };
        const onUp = () => {
          if (rafId !== 0) {
            win.cancelAnimationFrame(rafId);
            rafId = 0;
            apply();
          }
          win.removeEventListener('pointermove', onMove);
          win.removeEventListener('pointerup', onUp);
          saveLayoutImmediate();
        };
        win.addEventListener('pointermove', onMove);
        win.addEventListener('pointerup', onUp);
      }
      return;
    }

    if (st.zone === 'float') {
      const host = st.groupId ? tabGroupEls.get(st.groupId) : panelEls.get(panelId);
      if (!host) return;
      const g = st.groupId ? layout.tabGroups[st.groupId] : null;
      if (!g && st.collapsed && (edge.includes('n') || edge.includes('s'))) return;
      const minW = g ? Math.max(...g.panelIds.map((pid) => getSpec(pid).minW)) : spec.minW;
      const minH = g
        ? Math.max(...g.panelIds.map((pid) => getSpec(pid).minH)) + STUDIO_WM_CONSTANTS.TABBAR_H
        : spec.minH;

      const r0 = host.getBoundingClientRect();
      const base: FloatRect = { x: r0.left, y: r0.top, w: r0.width, h: r0.height };
      let rafId = 0;
      let latestX = startX;
      let latestY = startY;

      const apply = () => {
        const dx = latestX - startX;
        const dy = latestY - startY;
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
      const onMove = (me: PointerEvent) => {
        if (me.pointerId !== activePointerId) return;
        latestX = me.clientX;
        latestY = me.clientY;
        if (rafId === 0) {
          rafId = win.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = (ue?: Event) => {
        if (ue && 'pointerId' in ue && (ue as PointerEvent).pointerId !== activePointerId) return;
        if (rafId !== 0) {
          win.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        win.removeEventListener('pointermove', onMove);
        win.removeEventListener('pointerup', onUp);
        win.removeEventListener('pointercancel', onUp);
        win.removeEventListener('blur', onUp);
        saveLayoutImmediate();
      };
      win.addEventListener('pointermove', onMove);
      win.addEventListener('pointerup', onUp);
      win.addEventListener('pointercancel', onUp);
      win.addEventListener('blur', onUp);
      return;
    }

    // Docked edge resizing: map outer edges to column width/height, inner edges to sibling split weights
    if (st.zone === 'left' && edge === 'e') {
      const startW = layout.leftWidth;
      const cachedWs = readCachedWsSize();
      let rafId = 0;
      let latestX = startX;
      const apply = () => {
        layout.leftWidth = startW + (latestX - startX);
        clampLayoutToViewport(cachedWs);
        if (leftCol) {
          leftCol.style.flexBasis = `${layout.leftWidth}px`;
          leftCol.style.width = `${layout.leftWidth}px`;
        }
        doc.documentElement.style.setProperty('--st-left-dock-width', `${layout.leftWidth}px`);
        scheduleViewportResize();
      };
      const onMove = (me: PointerEvent) => {
        if (me.pointerId !== activePointerId) return;
        latestX = me.clientX;
        if (rafId === 0) {
          rafId = win.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = (ue?: Event) => {
        if (ue && 'pointerId' in ue && (ue as PointerEvent).pointerId !== activePointerId) return;
        if (rafId !== 0) {
          win.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        win.removeEventListener('pointermove', onMove);
        win.removeEventListener('pointerup', onUp);
        win.removeEventListener('pointercancel', onUp);
        win.removeEventListener('blur', onUp);
        saveLayoutImmediate();
      };
      win.addEventListener('pointermove', onMove);
      win.addEventListener('pointerup', onUp);
      win.addEventListener('pointercancel', onUp);
      win.addEventListener('blur', onUp);
    } else if (st.zone === 'right' && edge === 'w') {
      const startW = layout.rightWidth;
      const cachedWs = readCachedWsSize();
      let rafId = 0;
      let latestX = startX;
      const apply = () => {
        layout.rightWidth = startW - (latestX - startX);
        clampLayoutToViewport(cachedWs);
        if (rightCol) {
          rightCol.style.flexBasis = `${layout.rightWidth}px`;
          rightCol.style.width = `${layout.rightWidth}px`;
        }
        doc.documentElement.style.setProperty('--st-right-dock-width', `${layout.rightWidth}px`);
        scheduleViewportResize();
      };
      const onMove = (me: PointerEvent) => {
        if (me.pointerId !== activePointerId) return;
        latestX = me.clientX;
        if (rafId === 0) {
          rafId = win.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = (ue?: Event) => {
        if (ue && 'pointerId' in ue && (ue as PointerEvent).pointerId !== activePointerId) return;
        if (rafId !== 0) {
          win.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        win.removeEventListener('pointermove', onMove);
        win.removeEventListener('pointerup', onUp);
        win.removeEventListener('pointercancel', onUp);
        win.removeEventListener('blur', onUp);
        saveLayoutImmediate();
      };
      win.addEventListener('pointermove', onMove);
      win.addEventListener('pointerup', onUp);
      win.addEventListener('pointercancel', onUp);
      win.addEventListener('blur', onUp);
    } else if (st.zone === 'bottom' && edge === 'n') {
      const startH = layout.bottomHeight;
      const cachedWs = readCachedWsSize();
      let rafId = 0;
      let latestY = startY;
      const apply = () => {
        layout.bottomHeight = startH - (latestY - startY);
        clampLayoutToViewport(cachedWs);
        if (bottomDockEl) {
          bottomDockEl.style.flexBasis = `${layout.bottomHeight}px`;
          bottomDockEl.style.height = `${layout.bottomHeight}px`;
        }
        scheduleViewportResize();
      };
      const onMove = (me: PointerEvent) => {
        if (me.pointerId !== activePointerId) return;
        latestY = me.clientY;
        if (rafId === 0) {
          rafId = win.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = (ue?: Event) => {
        if (ue && 'pointerId' in ue && (ue as PointerEvent).pointerId !== activePointerId) return;
        if (rafId !== 0) {
          win.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        win.removeEventListener('pointermove', onMove);
        win.removeEventListener('pointerup', onUp);
        win.removeEventListener('pointercancel', onUp);
        win.removeEventListener('blur', onUp);
        saveLayoutImmediate();
      };
      win.addEventListener('pointermove', onMove);
      win.addEventListener('pointerup', onUp);
      win.addEventListener('pointercancel', onUp);
      win.addEventListener('blur', onUp);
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
    if (
      (first.kind === 'panel' && layout.panels[first.id]?.collapsed) ||
      (second.kind === 'panel' && layout.panels[second.id]?.collapsed)
    ) {
      return;
    }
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

    let rafId = 0;
    let latestCoord = startCoord;

    const apply = () => {
      const delta = latestCoord - startCoord;
      const fracA = clamp((wA / sumW) * pairPx + delta, 80, pairPx - 80) / pairPx;
      setItemWeight(first, Math.max(0.15, sumW * fracA));
      setItemWeight(second, Math.max(0.15, sumW * (1 - fracA)));
      applyZoneFlexWeights(zone, items);
      scheduleViewportResize();
    };
    const onMove = (me: PointerEvent) => {
      latestCoord = orientation === 'h' ? me.clientY : me.clientX;
      if (rafId === 0) {
        rafId = win.requestAnimationFrame(() => {
          rafId = 0;
          apply();
        });
      }
    };
    const onUp = () => {
      if (rafId !== 0) {
        win.cancelAnimationFrame(rafId);
        rafId = 0;
        apply();
      }
      win.removeEventListener('pointermove', onMove);
      win.removeEventListener('pointerup', onUp);
      win.removeEventListener('pointercancel', onUp);
      saveLayoutImmediate();
    };
    win.addEventListener('pointermove', onMove);
    win.addEventListener('pointerup', onUp);
    win.addEventListener('pointercancel', onUp);
  }

  // ---- Drag to Move (Ghost, QtitanDocking 5-Way Compass, Drop Preview, Snap, Escape Cancel) ----
  interface CompassState {
    root: HTMLDivElement;
    outerButtons: CompassButton[];
    localWrap: HTMLDivElement;
    localButtons: CompassButton[];
    anchorPanelId: PanelId | null;
    anchorRect: DOMRect | { left: number; top: number; width: number; height: number; right: number; bottom: number };
  }

  function makeDockMarkerSvg(dir: 'left' | 'right' | 'top' | 'bottom' | 'center'): string {
    if (dir === 'center') {
      return (
        '<svg viewBox="0 0 16 16" fill="none" aria-hidden="true">' +
        '<rect x="2" y="2.5" width="12" height="9" rx="1" stroke="currentColor" stroke-width="1"/>' +
        '<rect x="2" y="11.5" width="5.5" height="2.5" rx="0.5" fill="var(--st-wm-marker-accent)"/>' +
        '<rect x="8.5" y="11.5" width="5.5" height="2.5" rx="0.5" stroke="currentColor" stroke-width="0.9"/>' +
        '</svg>'
      );
    }
    let strip = '';
    let arrow = '';
    if (dir === 'left') {
      strip = '<rect x="2.5" y="3" width="4" height="10" fill="var(--st-wm-marker-accent)"/>';
      arrow = '<path d="M11 6L8.5 8L11 10Z" fill="var(--st-wm-marker-accent)"/>';
    } else if (dir === 'right') {
      strip = '<rect x="9.5" y="3" width="4" height="10" fill="var(--st-wm-marker-accent)"/>';
      arrow = '<path d="M5 6L7.5 8L5 10Z" fill="var(--st-wm-marker-accent)"/>';
    } else if (dir === 'top') {
      strip = '<rect x="2.5" y="3" width="11" height="3.5" fill="var(--st-wm-marker-accent)"/>';
      arrow = '<path d="M6 10.5L8 8L10 10.5Z" fill="var(--st-wm-marker-accent)"/>';
    } else {
      strip = '<rect x="2.5" y="9.5" width="11" height="3.5" fill="var(--st-wm-marker-accent)"/>';
      arrow = '<path d="M6 5.5L8 8L10 5.5Z" fill="var(--st-wm-marker-accent)"/>';
    }
    return (
      '<svg viewBox="0 0 16 16" fill="none" aria-hidden="true">' +
      '<rect x="2" y="2.5" width="12" height="11" rx="1" stroke="currentColor" stroke-width="1"/>' +
      strip +
      arrow +
      '</svg>'
    );
  }

  function createCompass(): CompassState {
    const root = doc.createElement('div');
    root.className = 'st-wm-compass';
    const wsRect = workspaceEl?.getBoundingClientRect() ?? {
      left: 0,
      top: 146,
      width: win.innerWidth,
      height: win.innerHeight - 170,
      right: win.innerWidth,
      bottom: win.innerHeight - 24,
    };
    const cx = wsRect.left + wsRect.width / 2;
    const cy = wsRect.top + wsRect.height / 2;
    const size = 28;

    // Outer workspace edge markers (left, right, bottom)
    const outerDefs: Array<{ dir: 'left' | 'right' | 'bottom'; x: number; y: number }> = [
      { dir: 'left', x: wsRect.left + 10, y: cy - size / 2 },
      { dir: 'right', x: wsRect.right - 10 - size, y: cy - size / 2 },
      { dir: 'bottom', x: cx - size / 2, y: wsRect.bottom - 10 - size },
    ];

    const outerButtons: CompassButton[] = outerDefs.map((d) => {
      const btn = doc.createElement('div');
      btn.className = 'st-wm-compass-btn';
      btn.style.left = `${Math.round(d.x)}px`;
      btn.style.top = `${Math.round(d.y)}px`;
      btn.innerHTML = makeDockMarkerSvg(d.dir);
      root.appendChild(btn);
      return {
        el: btn,
        scope: 'outer',
        dir: d.dir,
        rect: { x: d.x, y: d.y, w: size, h: size },
      };
    });

    // Local 5-way compass diamond (top, bottom, left, right, center/tabify)
    const localWrap = doc.createElement('div');
    localWrap.className = 'st-wm-compass-local';
    const bg = doc.createElement('div');
    bg.className = 'st-wm-compass-local-bg';
    localWrap.appendChild(bg);

    const localDirs: Array<'top' | 'bottom' | 'left' | 'right' | 'center'> = [
      'top',
      'bottom',
      'left',
      'right',
      'center',
    ];

    const localButtons: CompassButton[] = localDirs.map((dir) => {
      const btn = doc.createElement('div');
      btn.className = 'st-wm-compass-btn';
      btn.innerHTML = makeDockMarkerSvg(dir);
      localWrap.appendChild(btn);
      return {
        el: btn,
        scope: 'local',
        dir,
        rect: { x: 0, y: 0, w: size, h: size },
      };
    });

    root.appendChild(localWrap);
    doc.body.appendChild(root);

    const state: CompassState = {
      root,
      outerButtons,
      localWrap,
      localButtons,
      anchorPanelId: null,
      anchorRect: viewportWrap?.getBoundingClientRect() ?? wsRect,
    };
    positionLocalCompass(state, state.anchorRect, null);
    return state;
  }

  function positionLocalCompass(
    compass: CompassState,
    rect: { left: number; top: number; width: number; height: number; right: number; bottom: number },
    anchorPanelId: PanelId | null,
  ): void {
    compass.anchorRect = rect;
    compass.anchorPanelId = anchorPanelId;
    const size = 28;
    const offset = 32;
    const cx = rect.left + rect.width / 2;
    const cy = rect.top + rect.height / 2;
    compass.localWrap.style.left = `${Math.round(cx - 50)}px`;
    compass.localWrap.style.top = `${Math.round(cy - 50)}px`;

    for (const cb of compass.localButtons) {
      let x = cx - size / 2;
      let y = cy - size / 2;
      if (cb.dir === 'top') y = cy - offset - size / 2;
      else if (cb.dir === 'bottom') y = cy + offset - size / 2;
      else if (cb.dir === 'left') x = cx - offset - size / 2;
      else if (cb.dir === 'right') x = cx + offset - size / 2;
      cb.rect = { x, y, w: size, h: size };
      cb.el.style.left = `${Math.round(x)}px`;
      cb.el.style.top = `${Math.round(y)}px`;
    }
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
    compass: CompassState,
    dragWholeGroupId?: string | null,
  ): DropDecision {
    const wsRect = workspaceEl?.getBoundingClientRect() ?? {
      left: 0,
      top: 146,
      width: win.innerWidth,
      height: win.innerHeight - 170,
      right: win.innerWidth,
      bottom: win.innerHeight - 24,
    };

    // Detect which panel (if any) is currently hovered so the local 5-way compass follows it.
    // Prefer higher visual z-order (floating panels above docked panels) and skip auto-hidden overlays
    // and members of the tab group currently being dragged.
    let hoveredPanelId: PanelId | null = null;
    let hoveredRect: { left: number; top: number; width: number; height: number; right: number; bottom: number } | null = null;
    let hoveredZ = -1;
    for (const [otherId, otherEl] of panelEls) {
      if (otherId === dragPanelId || !isPanelVisible(otherId)) continue;
      const otherState = ensurePanelState(otherId);
      if (dragWholeGroupId && otherState.groupId === dragWholeGroupId) continue;
      if (otherState.autoHide) continue;
      if (otherEl.classList.contains('st-wm-tab-inactive')) continue;
      const r = otherEl.getBoundingClientRect();
      if (r.width < 20 || r.height < 20) continue;
      if (pointInRect(clientX, clientY, r)) {
        const hostEl = otherState.groupId ? tabGroupEls.get(otherState.groupId) ?? otherEl : otherEl;
        const z = otherState.zone === 'float' ? (parseInt(hostEl.style.zIndex || '0', 10) || STUDIO_WM_CONSTANTS.FLOAT_BASE_Z) : 0;
        if (hoveredPanelId === null || z > hoveredZ) {
          hoveredPanelId = otherId;
          hoveredRect = r;
          hoveredZ = z;
        }
      }
    }

    if (hoveredPanelId && hoveredRect) {
      positionLocalCompass(compass, hoveredRect, hoveredPanelId);
    } else if (viewportWrap) {
      const vRect = viewportWrap.getBoundingClientRect();
      if (vRect.width > 40 && vRect.height > 40) {
        positionLocalCompass(compass, vRect, null);
      }
    }

    const allBtns = [...compass.localButtons, ...compass.outerButtons];
    for (const cb of allBtns) cb.el.classList.remove('is-hot');

    // 1. Direct hit on 5-way local compass diamond
    for (const cb of compass.localButtons) {
      const hit =
        clientX >= cb.rect.x - 5 &&
        clientX <= cb.rect.x + cb.rect.w + 5 &&
        clientY >= cb.rect.y - 5 &&
        clientY <= cb.rect.y + cb.rect.h + 5;
      if (!hit) continue;
      cb.el.classList.add('is-hot');
      const r = compass.anchorRect;
      const aid = compass.anchorPanelId;

      if (aid) {
        const aState = ensurePanelState(aid);
        if (cb.dir === 'center') {
          return {
            kind: 'tab',
            zone: aState.zone,
            targetPanelId: aid,
            previewRect: { x: r.left + 3, y: r.top + 3, w: r.width - 6, h: r.height - 6 },
          };
        }
        if ((cb.dir === 'top' || cb.dir === 'bottom') && (aState.zone === 'left' || aState.zone === 'right')) {
          const before = cb.dir === 'top';
          return {
            kind: 'dock',
            zone: aState.zone,
            insertIndex: before ? aState.order : aState.order + 1,
            previewRect: {
              x: r.left,
              y: before ? r.top : r.top + r.height / 2,
              w: r.width,
              h: r.height / 2,
            },
          };
        }
        if ((cb.dir === 'left' || cb.dir === 'right') && aState.zone === 'bottom') {
          const before = cb.dir === 'left';
          const anchorOrder = aState.groupId && layout.tabGroups[aState.groupId] ? layout.tabGroups[aState.groupId].order : aState.order;
          return {
            kind: 'dock',
            zone: 'bottom',
            insertIndex: before ? anchorOrder : anchorOrder + 1,
            previewRect: {
              x: before ? r.left : r.left + r.width / 2,
              y: r.top,
              w: r.width / 2,
              h: r.height,
            },
          };
        }
        if (cb.dir === 'left') {
          return {
            kind: 'dock',
            zone: 'left',
            previewRect: { x: r.left, y: r.top, w: Math.max(180, r.width / 2), h: r.height },
          };
        }
        if (cb.dir === 'right') {
          const halfW = Math.max(180, r.width / 2);
          return {
            kind: 'dock',
            zone: 'right',
            previewRect: { x: r.right - halfW, y: r.top, w: halfW, h: r.height },
          };
        }
        if (cb.dir === 'bottom') {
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
        return {
          kind: 'tab',
          zone: aState.zone,
          targetPanelId: aid,
          previewRect: { x: r.left + 3, y: r.top + 3, w: r.width - 6, h: r.height - 6 },
        };
      }

      // Local compass anchored over #st-viewport-wrap
      if (cb.dir === 'left') {
        return {
          kind: 'dock',
          zone: 'left',
          previewRect: { x: wsRect.left, y: wsRect.top, w: layout.leftWidth, h: wsRect.height },
        };
      }
      if (cb.dir === 'right') {
        return {
          kind: 'dock',
          zone: 'right',
          previewRect: { x: wsRect.right - layout.rightWidth, y: wsRect.top, w: layout.rightWidth, h: wsRect.height },
        };
      }
      if (cb.dir === 'bottom') {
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
      return {
        kind: 'dock',
        zone: 'center',
        previewRect: { x: r.left, y: r.top, w: r.width, h: r.height },
      };
    }

    // 2. Direct hit on outer workspace compass arrows
    for (const cb of compass.outerButtons) {
      const hit =
        clientX >= cb.rect.x - 6 &&
        clientX <= cb.rect.x + cb.rect.w + 6 &&
        clientY >= cb.rect.y - 6 &&
        clientY <= cb.rect.y + cb.rect.h + 6;
      if (!hit) continue;
      cb.el.classList.add('is-hot');
      if (cb.dir === 'left') {
        return {
          kind: 'dock',
          zone: 'left',
          previewRect: { x: wsRect.left, y: wsRect.top, w: layout.leftWidth, h: wsRect.height },
        };
      }
      if (cb.dir === 'right') {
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
      if (cb.dir === 'bottom') {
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
    }

    // 3. Direct drop onto existing visible panel for tab-grouping or stacked dock insertion
    if (hoveredPanelId && hoveredRect) {
      const otherState = ensurePanelState(hoveredPanelId);
      const r = hoveredRect;
      const relY = clientY - r.top;
      const edgeBand = Math.min(STUDIO_WM_CONSTANTS.PANEL_TAB_EDGE_PX, r.height * 0.25);

      if (otherState.zone === 'float' || (relY >= 0 && relY <= edgeBand) || (relY > r.height * 0.25 && relY < r.height * 0.75)) {
        return {
          kind: 'tab',
          zone: otherState.zone,
          targetPanelId: hoveredPanelId,
          previewRect: { x: r.left + 3, y: r.top + 3, w: r.width - 6, h: r.height - 6 },
        };
      }

      if (otherState.zone === 'left' || otherState.zone === 'right') {
        const before = relY < r.height / 2;
        const anchorOrder =
          otherState.groupId && layout.tabGroups[otherState.groupId]
            ? layout.tabGroups[otherState.groupId].order
            : otherState.order;
        return {
          kind: 'dock',
          zone: otherState.zone,
          insertIndex: before ? anchorOrder : anchorOrder + 1,
          previewRect: {
            x: r.left,
            y: before ? r.top : r.top + r.height / 2,
            w: r.width,
            h: r.height / 2,
          },
        };
      }

      if (otherState.zone === 'bottom') {
        const relX = clientX - r.left;
        const before = relX < r.width / 2;
        const anchorOrder =
          otherState.groupId && layout.tabGroups[otherState.groupId]
            ? layout.tabGroups[otherState.groupId].order
            : otherState.order;
        return {
          kind: 'dock',
          zone: 'bottom',
          insertIndex: before ? anchorOrder : anchorOrder + 1,
          previewRect: {
            x: before ? r.left : r.left + r.width / 2,
            y: r.top,
            w: r.width / 2,
            h: r.height,
          },
        };
      }
    }

    // 4. Workspace outer edge snap zones (Left, Right, Bottom)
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

    // 5. Default: Float at pointer position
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
    onAbort?: () => void,
    activePointerId?: number,
    dragWholeGroupId?: string | null,
  ): void {
    const groupObj = dragWholeGroupId ? layout.tabGroups[dragWholeGroupId] : null;
    const panelEl = groupObj ? tabGroupEls.get(groupObj.id) ?? panelEls.get(panelId) : panelEls.get(panelId);
    if (!panelEl) return;

    const spec = getSpec(panelId);
    const minW = groupObj ? Math.max(...groupObj.panelIds.map((pid) => getSpec(pid).minW)) : spec.minW;
    const minH = groupObj
      ? Math.max(...groupObj.panelIds.map((pid) => getSpec(pid).minH)) + STUDIO_WM_CONSTANTS.TABBAR_H
      : spec.minH;
    const rect0 = panelEl.getBoundingClientRect();
    const hasLiveRect = rect0.width >= 20 && rect0.height >= 20;
    const ghostW = Math.max(minW, Math.min((hasLiveRect ? rect0.width : spec.defaultW) || spec.defaultW, 420));
    const ghostH = Math.max(minH, Math.min((hasLiveRect ? rect0.height : spec.defaultH) || spec.defaultH, 420));
    const offsetX = hasLiveRect ? clamp(startX - rect0.left, 16, ghostW - 24) : Math.round(ghostW / 2);
    const offsetY = hasLiveRect ? clamp(startY - rect0.top, 6, STUDIO_WM_CONSTANTS.TITLEBAR_H - 2) : 12;

    let active = immediate;
    let ghostEl: HTMLDivElement | null = null;
    let previewEl: HTMLDivElement | null = null;
    let compass: CompassState | null = null;
    let lastDecision: DropDecision | null = null;
    let dragRafId = 0;
    let pendingCx = startX;
    let pendingCy = startY;

    function activateDrag(cx: number, cy: number): void {
      active = true;
      panelEl!.classList.add('st-wm-dragging');

      ghostEl = doc.createElement('div');
      ghostEl.className = 'st-wm-ghost';
      ghostEl.style.left = '0px';
      ghostEl.style.top = '0px';
      ghostEl.style.willChange = 'transform';
      ghostEl.style.width = `${Math.round(ghostW)}px`;
      ghostEl.style.height = `${Math.round(ghostH)}px`;
      const gt = doc.createElement('div');
      gt.className = 'st-wm-ghost-title';
      const gtText = doc.createElement('span');
      gtText.textContent = groupObj
        ? groupObj.panelIds.map((pid) => getPanelTitle(pid)).join(' / ')
        : getPanelTitle(panelId);
      const gtClose = doc.createElement('span');
      gtClose.className = 'st-wm-ghost-close';
      gtClose.textContent = '\u00d7';
      gt.appendChild(gtText);
      gt.appendChild(gtClose);
      ghostEl.appendChild(gt);
      doc.body.appendChild(ghostEl);

      previewEl = doc.createElement('div');
      previewEl.className = 'st-wm-drop-preview';
      doc.body.appendChild(previewEl);

      compass = createCompass();
      updateDrag(cx, cy);
    }

    function updateDrag(cx: number, cy: number): void {
      if (!ghostEl || !previewEl || !compass) return;
      ghostEl.style.transform = `translate3d(${Math.round(cx - offsetX)}px, ${Math.round(cy - offsetY)}px, 0)`;

      const decision = computeDropDecision(
        panelId,
        cx,
        cy,
        offsetX,
        offsetY,
        ghostW,
        ghostH,
        compass,
        groupObj?.id ?? null,
      );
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
      if (dragRafId !== 0) {
        win.cancelAnimationFrame(dragRafId);
        dragRafId = 0;
      }
      panelEl?.classList.remove('st-wm-dragging');
      ghostEl?.remove();
      previewEl?.remove();
      compass?.root.remove();
      win.removeEventListener('pointermove', onMove);
      win.removeEventListener('pointerup', onUp);
      win.removeEventListener('pointercancel', onCancel);
      win.removeEventListener('blur', onCancel);
      win.removeEventListener('keydown', onKeyDown, true);
    }

    const onKeyDown = (ke: KeyboardEvent) => {
      if (ke.key === 'Escape') {
        ke.preventDefault();
        ke.stopPropagation();
        cleanup();
        onAbort?.();
      }
    };

    const onCancel = (ce?: Event) => {
      if (ce && 'pointerId' in ce && activePointerId !== undefined && (ce as PointerEvent).pointerId !== activePointerId) {
        return;
      }
      cleanup();
      onAbort?.();
    };

    const onMove = (me: PointerEvent) => {
      if (activePointerId !== undefined && me.pointerId !== activePointerId) return;
      pendingCx = me.clientX;
      pendingCy = me.clientY;
      if (!active) {
        if (Math.hypot(pendingCx - startX, pendingCy - startY) < STUDIO_WM_CONSTANTS.DRAG_THRESHOLD_PX) {
          return;
        }
        activateDrag(pendingCx, pendingCy);
      } else if (dragRafId === 0) {
        dragRafId = win.requestAnimationFrame(() => {
          dragRafId = 0;
          updateDrag(pendingCx, pendingCy);
        });
      }
    };

    const onUp = (ue: PointerEvent) => {
      if (activePointerId !== undefined && ue.pointerId !== activePointerId) return;
      if (active && dragRafId !== 0) {
        win.cancelAnimationFrame(dragRafId);
        dragRafId = 0;
        updateDrag(pendingCx, pendingCy);
      }
      const committed = active ? lastDecision : null;
      cleanup();
      if (!committed) return;

      if (groupObj && layout.tabGroups[groupObj.id]) {
        const g = layout.tabGroups[groupObj.id];
        if (committed.kind === 'tab' && committed.targetPanelId && !g.panelIds.includes(committed.targetPanelId)) {
          const members = [...g.panelIds];
          for (const pid of members) {
            tabPanelInto(pid, committed.targetPanelId);
          }
        } else if (committed.kind === 'dock' && committed.zone !== 'float') {
          dockTabGroup(g.id, committed.zone, committed.insertIndex);
        } else {
          floatTabGroup(g.id, committed.previewRect);
        }
        return;
      }

      if (committed.kind === 'tab' && committed.targetPanelId) {
        tabPanelInto(panelId, committed.targetPanelId);
      } else if (committed.kind === 'dock' && committed.zone !== 'float') {
        dockPanel(panelId, committed.zone, committed.insertIndex);
      } else {
        floatPanel(panelId, committed.previewRect);
      }
    };

    win.addEventListener('pointermove', onMove);
    win.addEventListener('pointerup', onUp);
    win.addEventListener('pointercancel', onCancel);
    win.addEventListener('blur', onCancel);
    win.addEventListener('keydown', onKeyDown, true);

    if (immediate) {
      activateDrag(startX, startY);
    }
  }

  function onTitlebarPointerDown(ev: PointerEvent, panelId: PanelId): void {
    if (ev.button !== 0) return;
    if (asElement(ev.target)?.closest('button, input, select, a')) return;
    ev.preventDefault();
    const st = ensurePanelState(panelId);
    const wholeGroupId = st.groupId && layout.tabGroups[st.groupId] ? st.groupId : null;
    startPanelDrag(panelId, ev.clientX, ev.clientY, false, undefined, ev.pointerId, wholeGroupId);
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

    const activePointerId = ev.pointerId;
    const startX = ev.clientX;
    const startY = ev.clientY;
    let reordering = false;
    let insertMarker: HTMLDivElement | null = null;
    let targetIdx = -1;
    let rafId = 0;
    let latestClientX = startX;
    let cachedBarRect: DOMRect | null = null;
    let cachedTabMetrics: Array<{ panelId: PanelId; mid: number; leftRel: number }> = [];

    const updateTabMarker = () => {
      if (!reordering || !insertMarker || !cachedBarRect) return;
      targetIdx = cachedTabMetrics.length;
      let markerX = cachedBarRect.width - 2;
      for (let i = 0; i < cachedTabMetrics.length; i++) {
        if (latestClientX < cachedTabMetrics[i].mid) {
          targetIdx = i;
          markerX = cachedTabMetrics[i].leftRel;
          break;
        }
      }
      insertMarker.style.left = `${Math.max(0, Math.round(markerX))}px`;
    };

    const cleanup = () => {
      if (rafId !== 0) {
        win.cancelAnimationFrame(rafId);
        rafId = 0;
      }
      tabBtn.classList.remove('is-reordering');
      insertMarker?.remove();
      win.removeEventListener('pointermove', onMove);
      win.removeEventListener('pointerup', onUp);
      win.removeEventListener('pointercancel', onCancel);
      win.removeEventListener('blur', onCancel);
      win.removeEventListener('keydown', onKeyDown, true);
    };

    const onKeyDown = (ke: KeyboardEvent) => {
      if (ke.key === 'Escape') {
        ke.preventDefault();
        ke.stopPropagation();
        cleanup();
      }
    };

    const onMove = (me: PointerEvent) => {
      if (me.pointerId !== activePointerId) return;
      latestClientX = me.clientX;
      const dx = me.clientX - startX;
      const dy = me.clientY - startY;

      // Vertical drag out of tab bar detaches panel into full window drag
      if (Math.abs(dy) >= STUDIO_WM_CONSTANTS.TAB_DETACH_THRESHOLD_PX) {
        cleanup();
        const preDetachLayout = cloneLayout(layout);
        detachPanelFromGroup(panelId);
        startPanelDrag(
          panelId,
          me.clientX,
          me.clientY,
          true,
          () => {
            layout = preDetachLayout;
            applyLayoutToDom();
          },
          activePointerId,
        );
        return;
      }

      if (!reordering && Math.abs(dx) >= STUDIO_WM_CONSTANTS.DRAG_THRESHOLD_PX) {
        reordering = true;
        tabBtn.classList.add('is-reordering');
        insertMarker = doc.createElement('div');
        insertMarker.className = 'st-wm-tab-insert';
        barEl.appendChild(insertMarker);
        const barRect = barEl.getBoundingClientRect();
        cachedBarRect = barRect;
        const tabs = Array.from(barEl.querySelectorAll<HTMLButtonElement>('.st-wm-tab'));
        cachedTabMetrics = tabs.map((t) => {
          const r = t.getBoundingClientRect();
          return {
            panelId: t.dataset.wmTabPanel || '',
            mid: r.left + r.width / 2,
            leftRel: r.left - barRect.left,
          };
        });
      }

      if (reordering && insertMarker && rafId === 0) {
        rafId = win.requestAnimationFrame(() => {
          rafId = 0;
          updateTabMarker();
        });
      }
    };

    const onCancel = (ce?: Event) => {
      if (ce && 'pointerId' in ce && (ce as PointerEvent).pointerId !== activePointerId) return;
      cleanup();
    };

    const onUp = (ue: PointerEvent) => {
      if (ue.pointerId !== activePointerId) return;
      if (reordering && rafId !== 0) {
        win.cancelAnimationFrame(rafId);
        rafId = 0;
        updateTabMarker();
      }
      const wasReordering = reordering;
      const dropIdx = targetIdx;
      cleanup();

      const g = layout.tabGroups[groupId];
      if (!g) return;

      if (wasReordering && dropIdx >= 0) {
        const oldIdx = g.panelIds.indexOf(panelId);
        if (oldIdx >= 0) {
          const beforePanelId = dropIdx < cachedTabMetrics.length ? cachedTabMetrics[dropIdx]?.panelId : null;
          if (beforePanelId !== panelId) {
            g.panelIds.splice(oldIdx, 1);
            if (beforePanelId) {
              const insertAt = g.panelIds.indexOf(beforePanelId);
              if (insertAt >= 0) g.panelIds.splice(insertAt, 0, panelId);
              else g.panelIds.push(panelId);
            } else {
              g.panelIds.push(panelId);
            }
          }
        }
      }
      g.activePanelId = panelId;
      applyLayoutToDom();
      saveLayoutImmediate();
    };

    win.addEventListener('pointermove', onMove);
    win.addEventListener('pointerup', onUp);
    win.addEventListener('pointercancel', onCancel);
    win.addEventListener('blur', onCancel);
    win.addEventListener('keydown', onKeyDown, true);
  }

  // ---- Document Tab Strip (#st-docstrip .st-doctab and #st-doc-tabs .st-doc-tab) Drag-to-Reorder ----
  const docStripCleanups: Array<() => void> = [];

  function bindDocTabStrip(stripEl: HTMLElement | null, tabSelector: string): void {
    if (!stripEl) return;
    const onDocStripDown = (ev: PointerEvent) => {
      if (ev.button !== 0) return;
      const target = asElement(ev.target);
      if (target?.closest('button')) return;
      const tab = target?.closest(tabSelector) as HTMLElement | null;
      if (!tab || tab.parentElement !== stripEl) return;

      const activePointerId = ev.pointerId;
      const startX = ev.clientX;
      let dragging = false;
      let insertLine: HTMLDivElement | null = null;
      let insertBeforeEl: HTMLElement | null = null;
      let rafId = 0;
      let latestClientX = startX;
      let cachedStripRect: DOMRect | null = null;
      let cachedTabs: Array<{ el: HTMLElement; mid: number; left: number; right: number }> = [];

      const updateInsertLine = () => {
        if (!dragging || !insertLine || !cachedStripRect) return;
        insertBeforeEl = null;
        let lineX = cachedStripRect.right - 2;
        for (const item of cachedTabs) {
          if (latestClientX < item.mid) {
            insertBeforeEl = item.el;
            lineX = item.left - 1;
            break;
          }
          lineX = item.right - 1;
        }
        insertLine.style.left = `${Math.round(lineX)}px`;
        insertLine.style.top = `${Math.round(cachedStripRect.top + 2)}px`;
        insertLine.style.height = `${Math.max(16, Math.round(cachedStripRect.height - 4))}px`;
      };

      const cleanup = () => {
        if (rafId !== 0) {
          win.cancelAnimationFrame(rafId);
          rafId = 0;
        }
        tab.classList.remove('st-wm-doctab-dragging');
        insertLine?.remove();
        insertLine = null;
        win.removeEventListener('pointermove', onMove);
        win.removeEventListener('pointerup', onUp);
        win.removeEventListener('pointercancel', onCancel);
        win.removeEventListener('blur', onCancel);
        win.removeEventListener('keydown', onKeyDown, true);
      };

      const onCancel = (ce?: Event) => {
        if (ce && 'pointerId' in ce && (ce as PointerEvent).pointerId !== activePointerId) return;
        cleanup();
      };
      const onKeyDown = (ke: KeyboardEvent) => {
        if (ke.key === 'Escape') {
          ke.preventDefault();
          ke.stopPropagation();
          cleanup();
        }
      };

      const onMove = (me: PointerEvent) => {
        if (me.pointerId !== activePointerId) return;
        latestClientX = me.clientX;
        if (!dragging && Math.abs(me.clientX - startX) >= STUDIO_WM_CONSTANTS.DRAG_THRESHOLD_PX) {
          dragging = true;
          tab.classList.add('st-wm-doctab-dragging');
          insertLine = doc.createElement('div');
          insertLine.className = 'st-wm-doctab-insert';
          doc.body.appendChild(insertLine);
          cachedStripRect = stripEl.getBoundingClientRect();
          const tabs = Array.from(stripEl.querySelectorAll<HTMLElement>(`:scope > ${tabSelector}`));
          cachedTabs = tabs.map((other) => {
            const r = other.getBoundingClientRect();
            return { el: other, mid: r.left + r.width / 2, left: r.left, right: r.right };
          });
        }
        if (!dragging || !insertLine) return;
        if (rafId === 0) {
          rafId = win.requestAnimationFrame(() => {
            rafId = 0;
            updateInsertLine();
          });
        }
      };

      const onUp = (ue: PointerEvent) => {
        if (ue.pointerId !== activePointerId) return;
        if (dragging && rafId !== 0) {
          win.cancelAnimationFrame(rafId);
          rafId = 0;
          updateInsertLine();
        }
        const shouldMove = dragging;
        const targetRef = insertBeforeEl;
        cleanup();
        if (shouldMove && targetRef !== tab) {
          if (targetRef) {
            stripEl.insertBefore(tab, targetRef);
          } else {
            const lastTab = cachedTabs.length > 0 ? cachedTabs[cachedTabs.length - 1].el : null;
            if (lastTab && lastTab !== tab && lastTab.parentElement === stripEl) {
              stripEl.insertBefore(tab, lastTab.nextSibling);
            } else if (!lastTab) {
              stripEl.appendChild(tab);
            }
          }
        }
      };

      win.addEventListener('pointermove', onMove);
      win.addEventListener('pointerup', onUp);
      win.addEventListener('pointercancel', onCancel);
      win.addEventListener('blur', onCancel);
      win.addEventListener('keydown', onKeyDown, true);
    };
    const onDocStripDblClick = (ev: MouseEvent) => {
      const target = asElement(ev.target);
      if (target?.closest('button')) return;
      toggleMaximizeViewport();
    };
    const onDocStripClick = (ev: MouseEvent) => {
      const tab = asElement(ev.target)?.closest(tabSelector) as HTMLElement | null;
      if (tab && tab.parentElement === stripEl) {
        recordDocTabActive(tab);
      }
    };
    stripEl.addEventListener('pointerdown', onDocStripDown);
    stripEl.addEventListener('dblclick', onDocStripDblClick);
    stripEl.addEventListener('click', onDocStripClick, true);
    docStripCleanups.push(() => {
      stripEl.removeEventListener('pointerdown', onDocStripDown);
      stripEl.removeEventListener('dblclick', onDocStripDblClick);
      stripEl.removeEventListener('click', onDocStripClick, true);
    });
  }

  bindDocTabStrip(docStripEl, '.st-doctab');
  const altDocTabsEl = doc.getElementById('st-doc-tabs') as HTMLElement | null;
  if (altDocTabsEl && altDocTabsEl !== docStripEl) {
    bindDocTabStrip(altDocTabsEl, '.st-doc-tab');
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

  function dockTabGroup(groupId: string, zone: Exclude<DockZone, 'float'>, insertIndex?: number): void {
    if (destroyed) return;
    const g = layout.tabGroups[groupId];
    if (!g) return;
    g.zone = zone;
    for (const pid of g.panelIds) {
      const p = ensurePanelState(pid);
      p.autoHide = false;
      p.zone = zone;
      if (activeAutoHidePanelId === pid) activeAutoHidePanelId = null;
      if (zone === 'left' || zone === 'right' || zone === 'bottom') {
        p.lastDockedZone = zone;
        p.autoHideEdge = zone;
      }
    }
    const siblings = getZoneItems(zone).filter((it) => !(it.kind === 'group' && it.id === groupId));
    siblings.forEach((it, i) => {
      if (it.kind === 'group' && layout.tabGroups[it.id]) layout.tabGroups[it.id].order = i;
      else if (it.kind === 'panel' && layout.panels[it.id]) layout.panels[it.id].order = i;
    });
    const idx = insertIndex !== undefined ? clamp(insertIndex, 0, siblings.length) : siblings.length;
    g.order = idx - 0.5;
    const nextItems = getZoneItems(zone);
    nextItems.forEach((it, i) => {
      if (it.kind === 'group' && layout.tabGroups[it.id]) layout.tabGroups[it.id].order = i;
      else if (it.kind === 'panel' && layout.panels[it.id]) layout.panels[it.id].order = i;
    });
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function floatTabGroup(groupId: string, rect?: Partial<FloatRect>): void {
    if (destroyed) return;
    const g = layout.tabGroups[groupId];
    if (!g) return;
    const minW = Math.max(...g.panelIds.map((pid) => getSpec(pid).minW));
    const minH = Math.max(...g.panelIds.map((pid) => getSpec(pid).minH)) + STUDIO_WM_CONSTANTS.TABBAR_H;
    const cascadeStep = (getZoneItems('float').length % 6) * 28;
    g.zone = 'float';
    g.floatRect = clampFloatRect(
      {
        x: rect?.x ?? g.floatRect?.x ?? 180 + cascadeStep,
        y: rect?.y ?? g.floatRect?.y ?? 160 + cascadeStep,
        w: rect?.w ?? g.floatRect?.w ?? Math.max(minW, 300),
        h: rect?.h ?? g.floatRect?.h ?? Math.max(minH, 320),
      },
      minW,
      minH,
    );
    for (const pid of g.panelIds) {
      const p = ensurePanelState(pid);
      p.autoHide = false;
      p.zone = 'float';
      if (activeAutoHidePanelId === pid) activeAutoHidePanelId = null;
    }
    applyLayoutToDom();
    bringToFront(g.activePanelId);
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function dockPanel(panelId: PanelId, zone: Exclude<DockZone, 'float'>, insertIndex?: number): void {
    if (destroyed) return;
    detachPanelFromGroup(panelId);
    const st = ensurePanelState(panelId);
    st.autoHide = false;
    if (activeAutoHidePanelId === panelId) activeAutoHidePanelId = null;
    st.zone = zone;
    if (zone === 'left' || zone === 'right' || zone === 'bottom') {
      st.lastDockedZone = zone;
      st.autoHideEdge = zone;
    }
    const siblings = getZoneItems(zone).filter((it) => !(it.kind === 'panel' && it.id === panelId));
    siblings.forEach((it, i) => {
      if (it.kind === 'group' && layout.tabGroups[it.id]) layout.tabGroups[it.id].order = i;
      else if (it.kind === 'panel' && layout.panels[it.id]) layout.panels[it.id].order = i;
    });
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
    if (destroyed) return;
    detachPanelFromGroup(panelId);
    const st = ensurePanelState(panelId);
    st.autoHide = false;
    if (activeAutoHidePanelId === panelId) activeAutoHidePanelId = null;
    const spec = getSpec(panelId);
    const cascadeStep = (getZoneItems('float').length % 6) * 28;
    st.zone = 'float';
    st.floatRect = clampFloatRect(
      {
        x: rect?.x ?? st.floatRect?.x ?? 180 + cascadeStep,
        y: rect?.y ?? st.floatRect?.y ?? 160 + cascadeStep,
        w: rect?.w ?? st.floatRect?.w ?? spec.defaultW,
        h: rect?.h ?? st.floatRect?.h ?? spec.defaultH,
      },
      spec.minW,
      spec.minH,
    );
    applyLayoutToDom();
    bringToFront(panelId);
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function clearActiveFloatHighlight(): void {
    for (const el of panelEls.values()) el.classList.remove('is-wm-active-float');
    for (const gEl of tabGroupEls.values()) gEl.classList.remove('is-wm-active-float');
  }

  function bringToFront(panelId: PanelId): void {
    if (destroyed) return;
    const st = layout.panels[panelId];
    if (!st || st.zone !== 'float' || st.autoHide) return;
    const host = st.groupId ? tabGroupEls.get(st.groupId) : panelEls.get(panelId);
    if (!host || host.hidden) return;
    if (st.groupId && layout.tabGroups[st.groupId] && layout.tabGroups[st.groupId].activePanelId !== panelId) {
      layout.tabGroups[st.groupId].activePanelId = panelId;
      applyLayoutToDom();
    }
    clearActiveFloatHighlight();
    topFloatZ += 1;
    host.style.zIndex = String(topFloatZ);
    host.classList.add('is-wm-active-float');
    if (host.tabIndex < 0) host.tabIndex = -1;
    host.focus?.({ preventScroll: true });
  }

  function cycleFloatingPanels(reverse = false): PanelId | null {
    if (destroyed) return null;
    const items = getZoneItems('float');
    if (items.length === 0) return null;
    const entries: Array<{ panelId: PanelId; z: number; active: boolean }> = [];
    for (const it of items) {
      const host = getItemElement(it);
      if (!host || host.hidden) continue;
      const pid = it.kind === 'group' ? layout.tabGroups[it.id]?.activePanelId ?? '' : it.id;
      if (!pid) continue;
      const z = parseInt(host.style.zIndex || '0', 10) || 0;
      entries.push({ panelId: pid, z, active: host.classList.contains('is-wm-active-float') });
    }
    if (entries.length === 0) return null;
    entries.sort((a, b) => a.z - b.z);
    if (entries.length === 1) {
      bringToFront(entries[0].panelId);
      return entries[0].panelId;
    }
    const target = reverse ? entries[entries.length - 2] : entries[0];
    bringToFront(target.panelId);
    return target.panelId;
  }

  function applyLayoutPreset(preset: DockLayoutPreset): void {
    if (destroyed) return;
    activeAutoHidePanelId = null;
    closeCtxMenu();
    const next = createDefaultLayout();
    const setVis = (id: PanelId, vis: boolean) => {
      if (panelEls.has(id)) panelUserHidden.set(id, !vis);
    };

    if (preset === 'Default') {
      setVis('toolbox', true);
      setVis('terrain', false);
      setVis('explorer', true);
      setVis('properties', true);
      setVis('output', false);
      setVis('debugger', false);
      setVis('utility', false);
    } else if (preset === 'Scripting') {
      next.leftWidth = STUDIO_WM_CONSTANTS.DEFAULT_LEFT_W;
      next.rightWidth = 240;
      next.bottomHeight = 240;
      next.panels.properties.autoHide = true;
      next.panels.properties.autoHideEdge = 'right';
      next.panels.output.zone = 'bottom';
      next.panels.output.order = 0;
      next.panels.output.weight = 1.4;
      next.panels.debugger.zone = 'bottom';
      next.panels.debugger.order = 1;
      next.panels.debugger.weight = 1;
      setVis('toolbox', false);
      setVis('terrain', false);
      setVis('explorer', true);
      setVis('properties', true);
      setVis('output', true);
      setVis('debugger', true);
      setVis('utility', false);
    } else if (preset === 'Building') {
      next.leftWidth = 316;
      next.rightWidth = 268;
      next.bottomHeight = 200;
      const gid = 'grp-building-left';
      next.tabGroups[gid] = {
        id: gid,
        zone: 'left',
        order: 0,
        panelIds: ['toolbox', 'terrain'],
        activePanelId: 'toolbox',
        weight: 1,
      };
      next.panels.toolbox.groupId = gid;
      next.panels.toolbox.zone = 'left';
      next.panels.terrain.groupId = gid;
      next.panels.terrain.zone = 'left';
      setVis('toolbox', true);
      setVis('terrain', true);
      setVis('explorer', true);
      setVis('properties', true);
      setVis('output', false);
      setVis('debugger', false);
      setVis('utility', false);
    } else if (preset === 'UI') {
      next.rightWidth = 300;
      next.bottomHeight = 160;
      setVis('toolbox', false);
      setVis('terrain', false);
      setVis('explorer', true);
      setVis('properties', true);
      setVis('output', true);
      setVis('debugger', false);
      setVis('utility', false);
    }

    layout = next;
    preMaximizeHidden = null;
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function isViewportMaximized(): boolean {
    return preMaximizeHidden !== null;
  }

  function toggleMaximizeViewport(): boolean {
    if (destroyed) return false;
    if (preMaximizeHidden) {
      for (const [id, wasHidden] of preMaximizeHidden) {
        if (panelEls.has(id)) panelUserHidden.set(id, wasHidden);
      }
      preMaximizeHidden = null;
      applyLayoutToDom();
      notifyViewportResize();
      return false;
    }
    const snap = new Map<PanelId, boolean>();
    for (const id of panelEls.keys()) {
      snap.set(id, !isPanelVisible(id));
      panelUserHidden.set(id, true);
    }
    preMaximizeHidden = snap;
    activeAutoHidePanelId = null;
    applyLayoutToDom();
    notifyViewportResize();
    return true;
  }

  const customLayoutsStorageKey = `${baseStorageKey}:custom`;

  function readCustomLayoutsMap(): Record<string, PersistedWindowLayout> {
    try {
      const raw = win.localStorage.getItem(customLayoutsStorageKey);
      if (!raw) return {};
      const parsed = JSON.parse(raw) as Record<string, PersistedWindowLayout>;
      if (!parsed || typeof parsed !== 'object') return {};
      return parsed;
    } catch {
      return {};
    }
  }

  function writeCustomLayoutsMap(map: Record<string, PersistedWindowLayout>): void {
    try {
      win.localStorage.setItem(customLayoutsStorageKey, JSON.stringify(map));
    } catch {
      // ignore storage quota
    }
  }

  function saveCustomLayout(name: string): void {
    const clean = name.trim();
    if (!clean) return;
    syncLayoutSummaryFields();
    const map = readCustomLayoutsMap();
    map[clean] = cloneLayout(layout);
    writeCustomLayoutsMap(map);
  }

  function loadCustomLayout(name: string): boolean {
    if (destroyed) return false;
    const clean = name.trim();
    if (!clean) return false;
    const map = readCustomLayoutsMap();
    const saved = map[clean];
    if (!saved || saved.version !== 1 || typeof saved.panels !== 'object') return false;
    preMaximizeHidden = null;
    activeAutoHidePanelId = null;
    closeCtxMenu();
    layout = sanitizeParsedLayout(saved);
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
    return true;
  }

  function deleteCustomLayout(name: string): boolean {
    const clean = name.trim();
    if (!clean) return false;
    const map = readCustomLayoutsMap();
    if (!(clean in map)) return false;
    delete map[clean];
    writeCustomLayoutsMap(map);
    return true;
  }

  function listCustomLayouts(): string[] {
    return Object.keys(readCustomLayoutsMap()).sort();
  }

  function exportLayoutJson(): string {
    syncLayoutSummaryFields();
    return JSON.stringify(layout, null, 2);
  }

  function importLayoutJson(json: string): boolean {
    if (destroyed || typeof json !== 'string' || !json.trim()) return false;
    try {
      const parsed = JSON.parse(json) as Partial<PersistedWindowLayout>;
      if (!parsed || parsed.version !== 1 || typeof parsed.panels !== 'object') return false;
      preMaximizeHidden = null;
      activeAutoHidePanelId = null;
      closeCtxMenu();
      layout = sanitizeParsedLayout(parsed);
      applyLayoutToDom();
      notifyViewportResize();
      saveLayoutImmediate();
      return true;
    } catch {
      return false;
    }
  }

  function setPanelSize(panelId: PanelId, size: { w?: number; h?: number }): void {
    if (destroyed) return;
    const st = ensurePanelState(panelId);
    const spec = getSpec(panelId);
    if (st.zone === 'float' && !st.autoHide) {
      const g = st.groupId ? layout.tabGroups[st.groupId] : null;
      const minW = g ? Math.max(...g.panelIds.map((pid) => getSpec(pid).minW)) : spec.minW;
      const minH = g
        ? Math.max(...g.panelIds.map((pid) => getSpec(pid).minH)) + STUDIO_WM_CONSTANTS.TABBAR_H
        : spec.minH;
      const cur = (g ? g.floatRect : st.floatRect) ?? { x: 180, y: 160, w: spec.defaultW, h: spec.defaultH };
      const next = clampFloatRect(
        {
          x: cur.x,
          y: cur.y,
          w: Number.isFinite(size.w) ? (size.w as number) : cur.w,
          h: Number.isFinite(size.h) ? (size.h as number) : cur.h,
        },
        minW,
        minH,
      );
      if (g) g.floatRect = next;
      else st.floatRect = next;
    } else {
      const effZone = st.autoHide ? st.autoHideEdge ?? st.lastDockedZone ?? spec.defaultZone : st.zone;
      if (effZone === 'left' && Number.isFinite(size.w)) {
        layout.leftWidth = size.w as number;
      } else if (effZone === 'right' && Number.isFinite(size.w)) {
        layout.rightWidth = size.w as number;
      } else if (effZone === 'bottom' && Number.isFinite(size.h)) {
        layout.bottomHeight = size.h as number;
      }
      clampLayoutToViewport();
    }
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function setPanelPosition(panelId: PanelId, pos: { x: number; y: number }): void {
    if (destroyed) return;
    const st = ensurePanelState(panelId);
    if (st.zone !== 'float' || st.autoHide) return;
    if (!Number.isFinite(pos.x) || !Number.isFinite(pos.y)) return;
    const spec = getSpec(panelId);
    const g = st.groupId ? layout.tabGroups[st.groupId] : null;
    const minW = g ? Math.max(...g.panelIds.map((pid) => getSpec(pid).minW)) : spec.minW;
    const minH = g
      ? Math.max(...g.panelIds.map((pid) => getSpec(pid).minH)) + STUDIO_WM_CONSTANTS.TABBAR_H
      : spec.minH;
    const cur = (g ? g.floatRect : st.floatRect) ?? { x: 180, y: 160, w: spec.defaultW, h: spec.defaultH };
    const next = clampFloatRect({ x: pos.x, y: pos.y, w: cur.w, h: cur.h }, minW, minH);
    if (g) g.floatRect = next;
    else st.floatRect = next;
    applyLayoutToDom();
    saveLayoutImmediate();
  }

  function togglePanelFloat(panelId: PanelId): void {
    const st = ensurePanelState(panelId);
    if (st.groupId && layout.tabGroups[st.groupId]) {
      const g = layout.tabGroups[st.groupId];
      if (g.zone === 'float' && !st.autoHide) {
        dockTabGroup(g.id, st.lastDockedZone || getSpec(panelId).defaultZone);
      } else {
        const gEl = tabGroupEls.get(g.id);
        const r = gEl?.getBoundingClientRect();
        floatTabGroup(
          g.id,
          r && r.width > 40 ? { x: r.left + 20, y: r.top + 20, w: r.width, h: r.height } : undefined,
        );
      }
      return;
    }
    if (st.zone === 'float' && !st.autoHide) {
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
    if (destroyed || panelId === targetPanelId) return;
    detachPanelFromGroup(panelId);

    const src = ensurePanelState(panelId);
    const dst = ensurePanelState(targetPanelId);
    src.autoHide = false;
    src.collapsed = false;
    dst.autoHide = false;
    dst.collapsed = false;
    if (activeAutoHidePanelId === panelId || activeAutoHidePanelId === targetPanelId) {
      activeAutoHidePanelId = null;
    }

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
    if (destroyed) return;
    const g = layout.tabGroups[groupId];
    if (!g || !g.panelIds.includes(panelId)) return;
    g.activePanelId = panelId;
    applyLayoutToDom();
    scheduleSave();
  }

  function setPanelCollapsed(panelId: PanelId, collapsed: boolean): void {
    if (destroyed) return;
    const st = ensurePanelState(panelId);
    if (st.autoHide || st.groupId) return;
    st.collapsed = Boolean(collapsed);
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function setPanelAutoHide(panelId: PanelId, autoHide: boolean, edge?: AutoHideEdge): void {
    if (destroyed) return;
    const st = ensurePanelState(panelId);
    const spec = getSpec(panelId);
    if (autoHide) {
      detachPanelFromGroup(panelId);
      const targetEdge: AutoHideEdge =
        edge ??
        (st.zone === 'left' || st.zone === 'right' || st.zone === 'bottom'
          ? st.zone
          : st.lastDockedZone || spec.defaultZone);
      st.autoHide = true;
      st.collapsed = false;
      st.autoHideEdge = targetEdge;
      st.lastDockedZone = targetEdge;
      panelEls.get(panelId)?.classList.remove('is-wm-active-float');
      if (activeAutoHidePanelId === panelId) activeAutoHidePanelId = null;
    } else {
      st.autoHide = false;
      const targetZone: AutoHideEdge = edge ?? st.autoHideEdge ?? st.lastDockedZone ?? spec.defaultZone;
      st.zone = targetZone;
      st.lastDockedZone = targetZone;
      if (activeAutoHidePanelId === panelId) activeAutoHidePanelId = null;
    }
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function togglePanelAutoHide(panelId: PanelId): void {
    if (destroyed) return;
    const st = ensurePanelState(panelId);
    setPanelAutoHide(panelId, !st.autoHide);
  }

  function openPanel(panelId: PanelId): void {
    if (destroyed) return;
    const st = ensurePanelState(panelId);
    const el = panelEls.get(panelId);
    if (preMaximizeHidden) preMaximizeHidden = null;
    panelUserHidden.set(panelId, false);
    if (el) {
      internalMutation = true;
      try {
        el.hidden = false;
      } finally {
        internalMutation = false;
      }
    }
    if (st.groupId && layout.tabGroups[st.groupId]) {
      layout.tabGroups[st.groupId].activePanelId = panelId;
    }
    if (st.autoHide) {
      activeAutoHidePanelId = panelId;
    }
    applyLayoutToDom();
    if (st.zone === 'float' && !st.autoHide) {
      bringToFront(panelId);
    }
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function isPanelOpen(panelId: PanelId): boolean {
    return isPanelVisible(panelId);
  }

  function closePanel(panelId: PanelId): void {
    if (destroyed) return;
    const el = panelEls.get(panelId);
    const wasActiveFloat = Boolean(el?.classList.contains('is-wm-active-float'));
    if (activeAutoHidePanelId === panelId) activeAutoHidePanelId = null;
    panelUserHidden.set(panelId, true);
    if (el) {
      el.classList.remove('is-wm-active-float');
      internalMutation = true;
      try {
        el.hidden = true;
      } finally {
        internalMutation = false;
      }
    }
    applyLayoutToDom();
    if (wasActiveFloat) {
      const remaining = getZoneItems('float');
      let bestId: PanelId | null = null;
      let bestZ = -1;
      for (const it of remaining) {
        const host = getItemElement(it);
        if (!host || host.hidden) continue;
        const z = parseInt(host.style.zIndex || '0', 10) || 0;
        const pid = it.kind === 'group' ? layout.tabGroups[it.id]?.activePanelId ?? '' : it.id;
        if (pid && z >= bestZ) {
          bestZ = z;
          bestId = pid;
        }
      }
      if (bestId) bringToFront(bestId);
    }
    notifyViewportResize();
    saveLayoutImmediate();
    opts.onPanelClose?.(panelId);
  }

  function getLayoutMode(): LayoutMode {
    return layoutMode;
  }

  function setLayoutMode(nextMode: LayoutMode): void {
    if (destroyed) return;
    if (!(STUDIO_LAYOUT_MODES as readonly string[]).includes(nextMode)) return;
    if (nextMode === layoutMode) return;
    if (saveTimer !== null) saveLayoutImmediate();
    else {
      syncLayoutSummaryFields();
      try {
        win.localStorage.setItem(getModeStorageKey(layoutMode), JSON.stringify(layout));
      } catch {
        // ignore
      }
    }
    const prevLayout = cloneLayout(layout);
    layoutMode = nextMode;
    preMaximizeHidden = null;
    activeAutoHidePanelId = null;
    closeCtxMenu();
    layout = loadLayout(getModeStorageKey(nextMode), prevLayout);
    applyLayoutToDom();
    notifyViewportResize();
    syncLayoutSummaryFields();
    opts.onLayoutChange?.(cloneLayout(layout));
  }

  function isPanelPoppedOut(panelId: PanelId): boolean {
    const entry = popoutWindows.get(panelId);
    if (!entry) return false;
    try {
      if (entry.win.closed) {
        redockPopoutPanel(panelId);
        return false;
      }
      return true;
    } catch {
      return false;
    }
  }

  function redockPopoutPanel(panelId: PanelId): boolean {
    const entry = popoutWindows.get(panelId);
    if (!entry) return false;
    popoutWindows.delete(panelId);
    try {
      entry.win.removeEventListener('beforeunload', entry.onUnload);
      entry.win.removeEventListener('pagehide', entry.onUnload);
    } catch {
      // ignore cross-origin/closed window errors
    }
    const el = panelEls.get(panelId);
    if (el) {
      el.classList.remove('st-wm-floating', 'st-wm-tab-inactive', 'st-wm-autohide-popup');
      el.style.position = '';
      el.style.left = '';
      el.style.top = '';
      el.style.width = '';
      el.style.height = '';
      if (entry.origParent && entry.origParent.isConnected) {
        if (entry.origNext && entry.origNext.parentNode === entry.origParent) {
          entry.origParent.insertBefore(el, entry.origNext);
        } else {
          entry.origParent.appendChild(el);
        }
      } else {
        doc.body.appendChild(el);
      }
    }
    try {
      if (!entry.win.closed) entry.win.close();
    } catch {
      // ignore
    }
    if (!destroyed) {
      applyLayoutToDom();
      notifyViewportResize();
    }
    return true;
  }

  function popoutPanel(panelId: PanelId, rect?: Partial<FloatRect>): boolean {
    if (destroyed) return false;
    if (isPanelPoppedOut(panelId)) return true;
    const el = panelEls.get(panelId);
    if (!el || typeof win.open !== 'function') return false;
    detachPanelFromGroup(panelId);
    const st = ensurePanelState(panelId);
    st.autoHide = false;
    if (activeAutoHidePanelId === panelId) activeAutoHidePanelId = null;
    const spec = getSpec(panelId);
    const r = el.getBoundingClientRect();
    const w = Math.round(clamp(rect?.w ?? (r.width >= spec.minW ? r.width : spec.defaultW), spec.minW, 1920));
    const h = Math.round(clamp(rect?.h ?? (r.height >= spec.minH ? r.height : spec.defaultH), spec.minH, 1200));
    const x = Math.round(rect?.x ?? (win.screenX || 0) + 80);
    const y = Math.round(rect?.y ?? (win.screenY || 0) + 80);
    const features = `popup=yes,width=${w},height=${h},left=${x},top=${y},resizable=yes`;
    const pop = win.open('', `holywisp-dock-${panelId}`, features);
    if (!pop || !pop.document || !pop.document.body) return false;

    const origParent = el.parentElement;
    const origNext = el.nextSibling;
    try {
      pop.document.title = `${getPanelTitle(panelId)} - Roblox Studio`;
      pop.document.body.style.margin = '0';
      pop.document.body.style.padding = '0';
      pop.document.body.style.overflow = 'hidden';
      pop.document.body.style.height = '100vh';
      pop.document.body.style.display = 'flex';
      pop.document.body.style.flexDirection = 'column';
      if (doc.documentElement.dataset?.studioTheme) {
        pop.document.documentElement.dataset.studioTheme = doc.documentElement.dataset.studioTheme;
      }
      injectWindowMgmtStyles(pop.document);
      el.hidden = false;
      el.classList.remove('st-wm-floating', 'st-wm-tab-inactive', 'st-wm-autohide-popup', 'st-wm-collapsed');
      el.style.flex = '1 1 auto';
      el.style.width = '100%';
      el.style.height = '100%';
      pop.document.body.appendChild(el);
    } catch {
      try { pop.close(); } catch { /* ignore */ }
      return false;
    }

    const onUnload = () => {
      redockPopoutPanel(panelId);
    };
    pop.addEventListener('beforeunload', onUnload);
    pop.addEventListener('pagehide', onUnload);
    popoutWindows.set(panelId, { win: pop, origParent, origNext, onUnload });
    applyLayoutToDom();
    notifyViewportResize();
    return true;
  }

  function getLiveDocTabs(): HTMLElement[] {
    const strip = docStripEl ?? (doc.getElementById('st-doc-tabs') as HTMLElement | null);
    if (!strip) return [];
    const selector = strip === docStripEl ? ':scope > .st-doctab' : ':scope > .st-doc-tab';
    return Array.from(strip.querySelectorAll<HTMLElement>(selector)).filter((el) => !el.hidden);
  }

  function recordDocTabActive(tab: HTMLElement | null): void {
    if (!tab) return;
    const idx = docTabMru.indexOf(tab);
    if (idx >= 0) docTabMru.splice(idx, 1);
    docTabMru.unshift(tab);
    if (docTabMru.length > 64) docTabMru.length = 64;
  }

  function cycleDocumentTabs(reverse = false): HTMLElement | null {
    if (destroyed) return null;
    const live = getLiveDocTabs();
    if (live.length === 0) return null;
    const liveSet = new Set(live);
    for (let i = docTabMru.length - 1; i >= 0; i--) {
      if (!liveSet.has(docTabMru[i])) docTabMru.splice(i, 1);
    }
    const active =
      live.find((t) => t.classList.contains('is-active') || t.getAttribute('aria-selected') === 'true') ??
      live[0];
    recordDocTabActive(active);
    const ordered = [...docTabMru, ...live.filter((t) => !docTabMru.includes(t))];
    if (ordered.length < 2) return ordered[0];
    const target = reverse ? ordered[ordered.length - 1] : ordered[1];
    recordDocTabActive(target);
    target.click?.();
    target.focus?.({ preventScroll: true });
    return target;
  }

  function resetLayout(): void {
    if (destroyed) return;
    preMaximizeHidden = null;
    activeAutoHidePanelId = null;
    closeCtxMenu();
    layout = createDefaultLayout();
    for (const defVisId of ['toolbox', 'explorer', 'properties'] as PanelId[]) {
      if (panelEls.has(defVisId)) {
        panelUserHidden.set(defVisId, false);
      }
    }
    try {
      win.localStorage.removeItem(getModeStorageKey());
      if (layoutMode === 'edit') {
        win.localStorage.removeItem(getModeStorageKey('play'));
        win.localStorage.removeItem(getModeStorageKey('pserv'));
      }
    } catch {
      // ignore
    }
    applyLayoutToDom();
    notifyViewportResize();
    syncLayoutSummaryFields();
    opts.onLayoutChange?.(cloneLayout(layout));
  }

  // ---- MutationObserver: stay in sync when studio-wasm-ui toggles panel .hidden ----
  observer = new MutationObserver((records) => {
    if (internalMutation || destroyed) return;
    let changed = false;
    let qabChanged = false;
    let ribbonChanged = false;
    for (const rec of records) {
      if (rec.type === 'attributes' && (rec.attributeName === 'hidden' || rec.attributeName === 'data-studio-theme')) {
        const el = rec.target as HTMLElement;
        if (el === qabEl) {
          qabChanged = true;
          continue;
        }
        if (el === ribbonBodyEl) {
          const nextMin = Boolean(el.hidden);
          if (Boolean(layout.ribbonMinimized) !== nextMin) {
            layout.ribbonMinimized = nextMin;
            ribbonChanged = true;
          }
          continue;
        }
        if (rec.attributeName === 'data-studio-theme' && el === doc.documentElement) {
          const themeVal = doc.documentElement.dataset?.studioTheme || '';
          for (const entry of popoutWindows.values()) {
            try {
              if (!entry.win.closed && entry.win.document?.documentElement) {
                if (themeVal) entry.win.document.documentElement.dataset.studioTheme = themeVal;
                else delete entry.win.document.documentElement.dataset.studioTheme;
              }
            } catch {
              // ignore closed popout
            }
          }
          continue;
        }
        const pid = el.dataset.wmPanelId;
        if (pid) {
          const prev = panelUserHidden.get(pid);
          if (prev !== el.hidden) {
            panelUserHidden.set(pid, el.hidden);
            if (!el.hidden) {
              if (preMaximizeHidden) preMaximizeHidden = null;
              const st = layout.panels[pid];
              if (st && st.zone === 'float' && !st.autoHide) {
                bringToFront(pid);
              }
            }
            changed = true;
          }
        }
      }
    }
    if (qabChanged || ribbonChanged) {
      applyRibbonAndQabState();
      if (ribbonChanged) {
        applyLayoutToDom();
        notifyViewportResize();
        scheduleSave();
      }
    }
    if (changed) {
      applyLayoutToDom();
      notifyViewportResize();
    }
  });

  discoverPanels();
  for (const el of panelEls.values()) {
    observePanelElement(el);
  }
  if (qabEl) {
    observer.observe(qabEl, { attributes: true, attributeFilter: ['hidden'] });
  }
  if (ribbonBodyEl) {
    observer.observe(ribbonBodyEl, { attributes: true, attributeFilter: ['hidden'] });
  }
  if (doc.documentElement) {
    observer.observe(doc.documentElement, { attributes: true, attributeFilter: ['data-studio-theme'] });
  }

  // ---- Window Resize, Dismiss & Unload Handlers ----
  const onWindowResize = () => {
    closeCtxMenu();
    applyLayoutToDom();
  };
  const onWindowBlur = () => {
    closeCtxMenu();
  };
  const onGlobalWheel = (ev: WheelEvent) => {
    if (ctxMenuEl && !ctxMenuEl.contains(ev.target as Node | null)) {
      closeCtxMenu();
    }
  };
  const onGlobalPointerDown = (ev: PointerEvent) => {
    const target = asElement(ev.target);
    if (ctxMenuEl && !ctxMenuEl.contains(ev.target as Node | null)) {
      closeCtxMenu();
    }
    if (!target?.closest('.st-wm-floating')) {
      clearActiveFloatHighlight();
    }
    if (activeAutoHidePanelId) {
      const popupEl = panelEls.get(activeAutoHidePanelId);
      const insidePopup = popupEl?.contains(ev.target as Node | null) ?? false;
      const insideStrip = Boolean(target?.closest('.st-wm-autohide-strip'));
      const insideCtx = Boolean(target?.closest('.st-ctx-menu'));
      if (!insidePopup && !insideStrip && !insideCtx) {
        activeAutoHidePanelId = null;
        applyLayoutToDom();
      }
    }
  };
  const onGlobalKeyDown = (ke: KeyboardEvent) => {
    if (ke.defaultPrevented || ke.isComposing || ke.keyCode === 229 || !ke.key) return;
    if (ctxMenuEl && (ke.key === 'ArrowDown' || ke.key === 'ArrowUp' || ke.key === 'Home' || ke.key === 'End')) {
      const items = Array.from(ctxMenuEl.querySelectorAll<HTMLButtonElement>('.st-ctx-item:not(:disabled)'));
      if (items.length > 0) {
        ke.preventDefault();
        const curIdx = items.indexOf(doc.activeElement as HTMLButtonElement);
        let nextIdx = 0;
        if (ke.key === 'ArrowDown') nextIdx = curIdx >= 0 ? (curIdx + 1) % items.length : 0;
        else if (ke.key === 'ArrowUp') nextIdx = curIdx >= 0 ? (curIdx - 1 + items.length) % items.length : items.length - 1;
        else if (ke.key === 'Home') nextIdx = 0;
        else if (ke.key === 'End') nextIdx = items.length - 1;
        items[nextIdx]?.focus();
        return;
      }
    }
    if (ke.ctrlKey && !ke.altKey && !ke.metaKey && ke.key === 'Tab') {
      const nextTab = cycleDocumentTabs(ke.shiftKey);
      if (nextTab) {
        ke.preventDefault();
        return;
      }
    }
    if (ke.altKey && !ke.ctrlKey && !ke.metaKey && ke.key === 'F6') {
      const cycled = cycleFloatingPanels(ke.shiftKey);
      if (cycled) {
        ke.preventDefault();
        return;
      }
    }
    if (ke.ctrlKey && !ke.altKey && !ke.metaKey && !ke.shiftKey && ke.key === 'F1') {
      ke.preventDefault();
      setRibbonMinimized(!layout.ribbonMinimized);
      return;
    }
    if (ke.key === 'Escape') {
      if (ctxMenuEl) {
        ke.preventDefault();
        closeCtxMenu(true);
        return;
      }
      if (activeAutoHidePanelId) {
        ke.preventDefault();
        activeAutoHidePanelId = null;
        applyLayoutToDom();
      }
    }
  };
  const onBeforeUnload = () => {
    if (saveTimer !== null) saveLayoutImmediate();
  };
  const onStorageEvent = (se: StorageEvent) => {
    if (destroyed) return;
    if (se.key !== null && se.key !== getModeStorageKey()) return;
    layout = loadLayout(getModeStorageKey());
    applyLayoutToDom();
    notifyViewportResize();
  };
  const onPresetEvent = (ev: Event) => {
    const preset = (ev as CustomEvent<{ preset?: DockLayoutPreset }>).detail?.preset;
    if (preset && (STUDIO_LAYOUT_PRESETS as readonly string[]).includes(preset)) {
      applyLayoutPreset(preset);
    }
  };
  const onMaximizeEvent = () => {
    toggleMaximizeViewport();
  };
  win.addEventListener('resize', onWindowResize);
  win.addEventListener('blur', onWindowBlur);
  win.addEventListener('wheel', onGlobalWheel, true);
  win.addEventListener('pointerdown', onGlobalPointerDown);
  win.addEventListener('keydown', onGlobalKeyDown);
  win.addEventListener('beforeunload', onBeforeUnload);
  win.addEventListener('pagehide', onBeforeUnload);
  win.addEventListener('storage', onStorageEvent);
  const onLayoutModeEvent = (ev: Event) => {
    const mode = (ev as CustomEvent<{ mode?: LayoutMode }>).detail?.mode;
    if (mode && (STUDIO_LAYOUT_MODES as readonly string[]).includes(mode)) {
      setLayoutMode(mode);
    }
  };
  const onOpenPanelEvent = (ev: Event) => {
    const pid = (ev as CustomEvent<{ panelId?: PanelId }>).detail?.panelId;
    if (pid) openPanel(pid);
  };
  const onClosePanelEvent = (ev: Event) => {
    const pid = (ev as CustomEvent<{ panelId?: PanelId }>).detail?.panelId;
    if (pid) closePanel(pid);
  };
  win.addEventListener('studio:apply-layout-preset', onPresetEvent);
  win.addEventListener('studio:toggle-maximize-viewport', onMaximizeEvent);
  win.addEventListener('studio:set-layout-mode', onLayoutModeEvent);
  win.addEventListener('studio:open-panel', onOpenPanelEvent);
  win.addEventListener('studio:close-panel', onClosePanelEvent);

  // Initial mount
  applyLayoutToDom();

  const handle: StudioWindowManager = {
    sync() {
      if (destroyed) return;
      // Refresh user-hidden flags from whatever studio-wasm-ui renderUi() just set,
      // without treating auto-hidden collapsed panels (whose el.hidden is managed by
      // renderAutoHideStrips) as user-closed.
      for (const [id, el] of panelEls) {
        const st = layout.panels[id];
        if (st?.autoHide && id !== activeAutoHidePanelId && el.hidden) {
          continue;
        }
        panelUserHidden.set(id, el.hidden);
      }
      applyLayoutToDom();
    },
    getLayout() {
      syncLayoutSummaryFields();
      return cloneLayout(layout);
    },
    getPanelState(panelId: PanelId) {
      const st = layout.panels[panelId];
      if (!st) return null;
      return JSON.parse(JSON.stringify(st)) as PersistedPanelState;
    },
    getTabGroups() {
      return Object.values(layout.tabGroups).map((g) => JSON.parse(JSON.stringify(g)) as PersistedTabGroup);
    },
    dockPanel,
    dockTabGroup,
    floatPanel,
    floatTabGroup,
    setPanelSize,
    setPanelPosition,
    tabPanelInto,
    setActiveTab,
    setPanelCollapsed,
    setPanelAutoHide,
    togglePanelAutoHide,
    openPanel,
    isPanelOpen,
    closePanel,
    setRibbonMinimized,
    setQabBelowRibbon,
    getLayoutMode,
    setLayoutMode,
    applyLayoutPreset,
    bringToFront,
    cycleFloatingPanels,
    toggleMaximizeViewport,
    isViewportMaximized,
    saveCustomLayout,
    loadCustomLayout,
    deleteCustomLayout,
    listCustomLayouts,
    exportLayoutJson,
    importLayoutJson,
    popoutPanel,
    redockPopoutPanel,
    isPanelPoppedOut,
    cycleDocumentTabs,
    resetLayout,
    destroy() {
      if (destroyed) return;
      destroyed = true;
      preMaximizeHidden = null;
      clearActiveFloatHighlight();
      closeCtxMenu();
      if (activeAutoHidePanelId) {
        panelEls.get(activeAutoHidePanelId)?.classList.remove('st-wm-autohide-popup');
        activeAutoHidePanelId = null;
      }
      if (autoHideLeftEl) autoHideLeftEl.hidden = true;
      if (autoHideRightEl) autoHideRightEl.hidden = true;
      if (autoHideBottomEl) autoHideBottomEl.hidden = true;
      if (qabEl && qabBelowBarEl && qabEl.parentElement === qabBelowBarEl) {
        const restoreHost = qabHomeParent && qabHomeParent.isConnected ? qabHomeParent : topbarEl;
        if (restoreHost) {
          if (qabHomeNextSibling && qabHomeNextSibling.parentNode === restoreHost) {
            restoreHost.insertBefore(qabEl, qabHomeNextSibling);
          } else {
            restoreHost.appendChild(qabEl);
          }
        }
        qabBelowBarEl.hidden = true;
      }
      if (saveTimer !== null) {
        win.clearTimeout(saveTimer);
        saveTimer = null;
      }
      if (resizeNotifyRaf !== 0) {
        win.cancelAnimationFrame(resizeNotifyRaf);
        resizeNotifyRaf = 0;
      }
      observer?.disconnect();
      win.removeEventListener('resize', onWindowResize);
      win.removeEventListener('blur', onWindowBlur);
      win.removeEventListener('wheel', onGlobalWheel, true);
      win.removeEventListener('pointerdown', onGlobalPointerDown);
      win.removeEventListener('keydown', onGlobalKeyDown);
      win.removeEventListener('beforeunload', onBeforeUnload);
      win.removeEventListener('pagehide', onBeforeUnload);
      win.removeEventListener('storage', onStorageEvent);
      win.removeEventListener('studio:apply-layout-preset', onPresetEvent);
      win.removeEventListener('studio:toggle-maximize-viewport', onMaximizeEvent);
      win.removeEventListener('studio:set-layout-mode', onLayoutModeEvent);
      win.removeEventListener('studio:open-panel', onOpenPanelEvent);
      win.removeEventListener('studio:close-panel', onClosePanelEvent);
      for (const fn of splitterCleanups) fn();
      for (const fn of chromeCtxCleanups) fn();
      for (const fn of docStripCleanups) fn();
      for (const fn of panelCleanups) fn();
      for (const pid of Array.from(popoutWindows.keys())) {
        redockPopoutPanel(pid);
      }
      const wmHost = win as unknown as { __STUDIO_WM__?: StudioWindowManager };
      if (wmHost.__STUDIO_WM__ === handle) {
        delete wmHost.__STUDIO_WM__;
      }
    },
  };

  const handleWin = win as unknown as { __STUDIO_WM__?: StudioWindowManager };
  handleWin.__STUDIO_WM__ = handle;
  return handle;
}
