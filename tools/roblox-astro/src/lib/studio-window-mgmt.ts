/* Roblox Studio 0.578 Window Management, Docking, Resizing & Tabbed Panels
 * Operates directly on the real Studio shell DOM created by studio-wasm-ui.ts
 * (#st-workspace, #st-left-col, .st-center-col, #st-right-col, .st-dock-panel).
 * Zero external dependencies. Persists layout to window.localStorage.
 */

export type PanelId = 'toolbox' | 'terrain' | 'explorer' | 'properties' | 'output' | 'debugger' | 'utility' | string;

export type AutoHideEdge = 'left' | 'right' | 'bottom';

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
  /** Pin or auto-hide a panel into an edge tab strip. */
  setPanelAutoHide(panelId: PanelId, autoHide: boolean, edge?: AutoHideEdge): void;
  /** Toggle auto-hide state for a panel. */
  togglePanelAutoHide(panelId: PanelId): void;
  /** Close a panel (hides it and invokes onPanelClose if provided). */
  closePanel(panelId: PanelId): void;
  /** Minimize or expand the ribbon body (Studio Ctrl+F1). */
  setRibbonMinimized(minimized: boolean): void;
  /** Move Quick Access Toolbar below or above the ribbon. */
  setQabBelowRibbon(below: boolean): void;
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

.st-wm-pin-btn.is-autohide {
  color: #0078d4;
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
  color: #0078d4;
  border-color: var(--st-dock-title-border, #b6b6b6);
}

.st-wm-autohide-left .st-wm-autohide-tab.is-active {
  border-left-color: #0078d4;
}

.st-wm-autohide-right .st-wm-autohide-tab.is-active {
  border-right-color: #0078d4;
}

.st-wm-autohide-bottom .st-wm-autohide-tab.is-active {
  border-bottom-color: #0078d4;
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
  border: 1px solid #0078d4;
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
  background: #0078d4;
  color: #ffffff;
  border-color: #005a9e;
  --st-wm-marker-accent: #ffffff;
}

.st-wm-doctab-dragging {
  opacity: 0.5;
}

.st-wm-doctab-insert {
  position: fixed;
  width: 2px;
  background: #0078d4;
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
  btn.title = isAutoHide ? 'Pin Panel (Disable Auto-Hide)' : 'Auto-Hide Panel';
  btn.setAttribute('aria-pressed', isAutoHide ? 'true' : 'false');
  btn.innerHTML = isAutoHide ? PUSHPIN_SVG_UNPINNED : PUSHPIN_SVG_PINNED;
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
  const studioAppEl = document.getElementById('studio-app') as HTMLElement | null;
  const studioEditorEl = document.getElementById('studio-editor') as HTMLElement | null;
  const topbarEl = document.getElementById('st-topbar') as HTMLElement | null;
  const qabEl = document.getElementById('st-qab') as HTMLElement | null;
  const tabsEl = document.getElementById('st-tabs') as HTMLElement | null;
  const ribbonBodyEl = document.getElementById('st-ribbon-body') as HTMLElement | null;

  // Optional below-ribbon host bar for Quick Access Toolbar (QtitanRibbon parity)
  let qabBelowBarEl = document.getElementById('st-wm-qab-below-bar') as HTMLElement | null;
  if (studioEditorEl && !qabBelowBarEl) {
    qabBelowBarEl = document.createElement('div');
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

  // Auto-hide edge tab strips (QtitanDocking parity)
  let autoHideLeftEl = document.getElementById('st-wm-autohide-left') as HTMLElement | null;
  if (workspaceEl && !autoHideLeftEl) {
    autoHideLeftEl = document.createElement('div');
    autoHideLeftEl.className = 'st-wm-autohide-strip st-wm-autohide-left';
    autoHideLeftEl.id = 'st-wm-autohide-left';
    autoHideLeftEl.hidden = true;
    workspaceEl.insertBefore(autoHideLeftEl, workspaceEl.firstChild);
  }

  let autoHideRightEl = document.getElementById('st-wm-autohide-right') as HTMLElement | null;
  if (workspaceEl && !autoHideRightEl) {
    autoHideRightEl = document.createElement('div');
    autoHideRightEl.className = 'st-wm-autohide-strip st-wm-autohide-right';
    autoHideRightEl.id = 'st-wm-autohide-right';
    autoHideRightEl.hidden = true;
    workspaceEl.appendChild(autoHideRightEl);
  }

  let autoHideBottomEl = document.getElementById('st-wm-autohide-bottom') as HTMLElement | null;
  if (centerCol && !autoHideBottomEl) {
    autoHideBottomEl = document.createElement('div');
    autoHideBottomEl.className = 'st-wm-autohide-strip st-wm-autohide-bottom';
    autoHideBottomEl.id = 'st-wm-autohide-bottom';
    autoHideBottomEl.hidden = true;
    centerCol.appendChild(autoHideBottomEl);
  }

  // Registry of real panel DOM elements
  const panelEls = new Map<PanelId, HTMLElement>();
  const tabGroupEls = new Map<string, HTMLElement>();
  const panelUserHidden = new Map<PanelId, boolean>();
  let activeAutoHidePanelId: PanelId | null = null;
  let ctxMenuEl: HTMLDivElement | null = null;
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
      merged.ribbonMinimized = Boolean(parsed.ribbonMinimized);
      merged.qabBelowRibbon = Boolean(parsed.qabBelowRibbon);
      merged.qabHiddenButtons = Array.isArray(parsed.qabHiddenButtons)
        ? parsed.qabHiddenButtons.filter((v): v is string => typeof v === 'string')
        : [];
      return merged;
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
      if (el && !el.hidden && !el.classList.contains('st-wm-tab-inactive')) {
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
    if (saveTimer !== null) {
      window.clearTimeout(saveTimer);
      saveTimer = null;
    }
    syncLayoutSummaryFields();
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

  function clampLayoutToViewport(cachedWsSize?: { w: number; h: number }): void {
    const wsRect = cachedWsSize ? null : workspaceEl?.getBoundingClientRect();
    const wsW = cachedWsSize
      ? cachedWsSize.w
      : wsRect && wsRect.width > 100
        ? wsRect.width
        : window.innerWidth || 1280;
    const wsH = cachedWsSize
      ? cachedWsSize.h
      : wsRect && wsRect.height > 100
        ? wsRect.height
        : Math.max(400, (window.innerHeight || 720) - 168);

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
      if (p.autoHide && zone !== 'float') continue;
      if (p.zone === zone && isPanelVisible(id)) return true;
    }
    return false;
  }

  function closeCtxMenu(): void {
    if (ctxMenuEl) {
      ctxMenuEl.remove();
      ctxMenuEl = null;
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
    const menu = document.createElement('div');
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
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'st-ctx-item';
    btn.setAttribute('role', 'menuitem');
    if (itemOpts?.disabled) {
      btn.disabled = true;
    }

    const ico = document.createElement('span');
    ico.className = 'st-ctx-icon';
    ico.setAttribute('aria-hidden', 'true');
    const iconSrc = itemOpts?.icon
      ? itemOpts.icon
      : itemOpts?.checked
        ? '/studio-icons/ribbon_checkbox_checked_16.png'
        : '';
    if (iconSrc) {
      const im = document.createElement('img');
      im.src = iconSrc;
      im.width = 16;
      im.height = 16;
      im.alt = '';
      im.draggable = false;
      ico.appendChild(im);
    }
    btn.appendChild(ico);

    const lbl = document.createElement('span');
    lbl.className = 'st-ctx-label';
    lbl.textContent = label;
    btn.appendChild(lbl);

    if (itemOpts?.shortcut) {
      const sc = document.createElement('span');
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
    const sep = document.createElement('div');
    sep.className = 'st-ctx-sep';
    sep.setAttribute('role', 'separator');
    menu.appendChild(sep);
  }

  function mountStudioCtxMenu(menu: HTMLDivElement, clientX: number, clientY: number): void {
    document.body.appendChild(menu);
    const mw = menu.offsetWidth || 216;
    const mh = menu.offsetHeight || 240;
    const vw = window.innerWidth || 1280;
    const vh = window.innerHeight || 720;
    menu.style.left = `${Math.max(4, Math.min(clientX, vw - mw - 4))}px`;
    menu.style.top = `${Math.max(4, Math.min(clientY, vh - mh - 4))}px`;
    ctxMenuEl = menu;
  }

  type QuickDockKey =
    | 'explorer'
    | 'properties'
    | 'toolbox'
    | 'output'
    | 'asset_manager'
    | 'terrain'
    | 'material_manager'
    | 'command_bar';

  function isQuickDockVisible(key: QuickDockKey): boolean {
    if (key === 'command_bar') {
      const cb = document.getElementById('st-cmdbar');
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

  function toggleQuickDock(key: QuickDockKey): void {
    const wasmBridge = (window as unknown as {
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
      const cb = document.getElementById('st-cmdbar');
      if (cb) cb.hidden = !cb.hidden;
      return;
    } else if (key === 'toolbox') {
      if (isPanelVisible('toolbox')) {
        closePanel('toolbox');
        return;
      }
      if (clickRibbonActionButton(['luaToolboxAction'], 'Toolbox')) return;
    } else if (key === 'terrain') {
      if (isPanelVisible('terrain')) {
        closePanel('terrain');
        return;
      }
      if (clickRibbonActionButton(['toggleTerrainToolsDockAction', 'toggleTerrainToolsDockAliasAction'], 'Terrain Editor')) {
        return;
      }
    } else if (key === 'asset_manager') {
      if (isQuickDockVisible('asset_manager')) {
        closePanel('utility');
        return;
      }
      if (clickRibbonActionButton(['toggleAssetManagerDockAction', 'packageManagerAction'], 'Asset Manager')) {
        return;
      }
    } else if (key === 'material_manager') {
      if (isQuickDockVisible('material_manager')) {
        closePanel('utility');
        return;
      }
      if (clickRibbonActionButton(['materialManagerAction', 'materialGeneratorAction'], 'Material Manager')) {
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
    addStudioCtxItem(
      menu,
      'Dock',
      () => dockPanel(panelId, st.lastDockedZone || getSpec(panelId).defaultZone),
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

    mountStudioCtxMenu(menu, ev.clientX, ev.clientY);
  }

  const QAB_CUSTOMIZE_ITEMS: Array<{ id: string; label: string; selector: string }> = [
    { id: 'new', label: 'New', selector: '[data-qab="new"]' },
    { id: 'undo', label: 'Undo', selector: '[data-qab="undo"]' },
    { id: 'redo', label: 'Redo', selector: '[data-qab="redo"]' },
    { id: 'play', label: 'Play', selector: '.st-qab-play-split' },
    { id: 'stop', label: 'Stop', selector: '[data-qab="stop"]' },
  ];

  function applyRibbonAndQabState(): void {
    const minimized = Boolean(layout.ribbonMinimized);
    if (studioAppEl) {
      studioAppEl.classList.toggle('st-wm-ribbon-minimized', minimized);
    } else if (document.body) {
      document.body.classList.toggle('st-wm-ribbon-minimized', minimized);
    }
    if (ribbonBodyEl) {
      ribbonBodyEl.setAttribute('aria-hidden', minimized ? 'true' : 'false');
    }

    const below = Boolean(layout.qabBelowRibbon);
    if (qabEl && topbarEl && qabBelowBarEl) {
      if (below) {
        if (qabEl.parentElement !== qabBelowBarEl) {
          qabBelowBarEl.appendChild(qabEl);
        }
        qabBelowBarEl.hidden = qabEl.hidden;
      } else {
        if (qabEl.parentElement !== topbarEl) {
          if (tabsEl && tabsEl.parentElement === topbarEl) {
            topbarEl.insertBefore(qabEl, tabsEl);
          } else {
            topbarEl.appendChild(qabEl);
          }
        }
        qabBelowBarEl.hidden = true;
      }
    }

    if (qabEl) {
      const hiddenSet = new Set(layout.qabHiddenButtons ?? []);
      for (const item of QAB_CUSTOMIZE_ITEMS) {
        const node = qabEl.querySelector<HTMLElement>(item.selector);
        if (node) {
          node.classList.toggle('st-wm-qab-hidden-btn', hiddenSet.has(item.id));
        }
      }
    }
  }

  function setRibbonMinimized(minimized: boolean): void {
    layout.ribbonMinimized = Boolean(minimized);
    applyRibbonAndQabState();
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
  }

  function setQabBelowRibbon(below: boolean): void {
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

    for (const item of QAB_CUSTOMIZE_ITEMS) {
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
        window.dispatchEvent(new CustomEvent('studio:customize-qab'));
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
    window.dispatchEvent(new Event('resize'));
  }

  function scheduleViewportResize(): void {
    if (resizeNotifyRaf !== 0) return;
    resizeNotifyRaf = window.requestAnimationFrame(() => {
      resizeNotifyRaf = 0;
      if (!destroyed) window.dispatchEvent(new Event('resize'));
    });
  }

  function readCachedWsSize(): { w: number; h: number } {
    const wsRect = workspaceEl?.getBoundingClientRect();
    return {
      w: wsRect && wsRect.width > 100 ? wsRect.width : window.innerWidth || 1280,
      h: wsRect && wsRect.height > 100 ? wsRect.height : Math.max(400, (window.innerHeight || 720) - 168),
    };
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
        h.addEventListener('contextmenu', (ev) => {
          ev.preventDefault();
          ev.stopPropagation();
        });
        el.appendChild(h);
      }

      const titlebar = el.querySelector('.st-dock-titlebar') as HTMLElement | null;
      if (titlebar) {
        const closeBtn = titlebar.querySelector('.st-dock-close') as HTMLElement | null;
        let actions = titlebar.querySelector('.st-wm-title-actions') as HTMLElement | null;
        if (!actions) {
          actions = document.createElement('span');
          actions.className = 'st-wm-title-actions';
          if (closeBtn) {
            titlebar.insertBefore(actions, closeBtn);
          } else {
            titlebar.appendChild(actions);
          }
        }

        if (!actions.querySelector('.st-wm-collapse-btn')) {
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
          actions.appendChild(collapseBtn);
        }

        if (!actions.querySelector('.st-wm-pin-btn')) {
          const pinBtn = document.createElement('button');
          pinBtn.type = 'button';
          pinBtn.className = 'st-wm-pin-btn';
          updatePinButton(pinBtn, Boolean(ensurePanelState(panelId).autoHide));
          pinBtn.addEventListener('click', (ev) => {
            ev.stopPropagation();
            togglePanelAutoHide(panelId);
          });
          actions.appendChild(pinBtn);
        }

        if (closeBtn && closeBtn.parentElement !== actions) {
          actions.appendChild(closeBtn);
        }

        titlebar.addEventListener('pointerdown', (ev) => onTitlebarPointerDown(ev, panelId));
        titlebar.addEventListener('dblclick', (ev) => {
          if ((ev.target as HTMLElement | null)?.closest('button, input, select')) return;
          togglePanelFloat(panelId);
        });
        titlebar.addEventListener('contextmenu', (ev) => {
          openTitlebarContextMenu(ev, panelId);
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
      if (p.autoHide) continue;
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
      bar.addEventListener('contextmenu', (ev) => {
        const tabBtn = (ev.target as HTMLElement | null)?.closest<HTMLElement>('.st-wm-tab');
        const pid = tabBtn?.dataset.wmTabPanel;
        if (pid) {
          openTitlebarContextMenu(ev, pid);
        } else {
          ev.preventDefault();
          ev.stopPropagation();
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
    sp.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
    });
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
        latestPos = orientation === 'h' ? me.clientY : me.clientX;
        if (rafId === 0) {
          rafId = window.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = () => {
        if (rafId !== 0) {
          window.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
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
          const tabBtn = (ev.target as HTMLElement | null)?.closest<HTMLElement>('.st-wm-autohide-tab');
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
        const tab = document.createElement('button');
        tab.type = 'button';
        tab.className = `st-wm-autohide-tab${activeAutoHidePanelId === pid ? ' is-active' : ''}`;
        tab.dataset.wmAutohidePanel = pid;
        tab.dataset.wmAutohideEdge = edge;
        tab.title = getPanelTitle(pid);
        tab.textContent = getPanelTitle(pid);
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
      width: window.innerWidth || 1280,
      height: Math.max(400, (window.innerHeight || 720) - 170),
      right: window.innerWidth || 1280,
      bottom: (window.innerHeight || 720) - 24,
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
            const w = clamp(layout.leftWidth, spec.minW, Math.max(spec.minW, wsRect.width - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_W));
            el.style.left = `${Math.round(stripR ? stripR.right : wsRect.left + STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS)}px`;
            el.style.top = `${Math.round(wsRect.top)}px`;
            el.style.width = `${Math.round(w)}px`;
            el.style.height = `${Math.round(wsRect.height)}px`;
          } else if (edge === 'right') {
            const stripR = autoHideRightEl?.getBoundingClientRect();
            const w = clamp(layout.rightWidth, spec.minW, Math.max(spec.minW, wsRect.width - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_W));
            const rightEdge = stripR ? stripR.left : wsRect.right - STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS;
            el.style.left = `${Math.round(Math.max(0, rightEdge - w))}px`;
            el.style.top = `${Math.round(wsRect.top)}px`;
            el.style.width = `${Math.round(w)}px`;
            el.style.height = `${Math.round(wsRect.height)}px`;
          } else {
            const cRect = centerCol?.getBoundingClientRect() ?? wsRect;
            const stripR = autoHideBottomEl?.getBoundingClientRect();
            const h = clamp(layout.bottomHeight, spec.minH, Math.max(spec.minH, wsRect.height - STUDIO_WM_CONSTANTS.MIN_VIEWPORT_H));
            const bottomEdge = stripR ? stripR.top : cRect.bottom - STUDIO_WM_CONSTANTS.AUTOHIDE_STRIP_THICKNESS;
            el.style.left = `${Math.round(cRect.left)}px`;
            el.style.top = `${Math.round(Math.max(wsRect.top, bottomEdge - h))}px`;
            el.style.width = `${Math.round(cRect.width)}px`;
            el.style.height = `${Math.round(h)}px`;
          }
          if (el.parentElement !== document.body) {
            document.body.appendChild(el);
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
          document.documentElement.style.setProperty('--st-left-dock-width', `${layout.leftWidth}px`);
        } else if (axis === 'right' && rightCol) {
          rightCol.style.flexBasis = `${layout.rightWidth}px`;
          rightCol.style.width = `${layout.rightWidth}px`;
          document.documentElement.style.setProperty('--st-right-dock-width', `${layout.rightWidth}px`);
        } else if (axis === 'bottom' && bottomDockEl) {
          bottomDockEl.style.flexBasis = `${layout.bottomHeight}px`;
          bottomDockEl.style.height = `${layout.bottomHeight}px`;
        }
        scheduleViewportResize();
      };
      const onMove = (me: PointerEvent) => {
        latestX = me.clientX;
        latestY = me.clientY;
        if (rafId === 0) {
          rafId = window.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = () => {
        if (rafId !== 0) {
          window.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
    };
    const onCtx = (ev: MouseEvent) => {
      ev.preventDefault();
      ev.stopPropagation();
    };
    el.addEventListener('pointerdown', handler, true);
    el.addEventListener('contextmenu', onCtx);
    splitterCleanups.push(() => {
      el.removeEventListener('pointerdown', handler, true);
      el.removeEventListener('contextmenu', onCtx);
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
        latestX = me.clientX;
        latestY = me.clientY;
        if (rafId === 0) {
          rafId = window.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = () => {
        if (rafId !== 0) {
          window.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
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
        scheduleViewportResize();
      };
      const onMove = (me: PointerEvent) => {
        latestX = me.clientX;
        if (rafId === 0) {
          rafId = window.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = () => {
        if (rafId !== 0) {
          window.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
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
        scheduleViewportResize();
      };
      const onMove = (me: PointerEvent) => {
        latestX = me.clientX;
        if (rafId === 0) {
          rafId = window.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = () => {
        if (rafId !== 0) {
          window.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        saveLayoutImmediate();
      };
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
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
        latestY = me.clientY;
        if (rafId === 0) {
          rafId = window.requestAnimationFrame(() => {
            rafId = 0;
            apply();
          });
        }
      };
      const onUp = () => {
        if (rafId !== 0) {
          window.cancelAnimationFrame(rafId);
          rafId = 0;
          apply();
        }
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
        rafId = window.requestAnimationFrame(() => {
          rafId = 0;
          apply();
        });
      }
    };
    const onUp = () => {
      if (rafId !== 0) {
        window.cancelAnimationFrame(rafId);
        rafId = 0;
        apply();
      }
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
      saveLayoutImmediate();
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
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
    const size = 28;

    // Outer workspace edge markers (left, right, bottom)
    const outerDefs: Array<{ dir: 'left' | 'right' | 'bottom'; x: number; y: number }> = [
      { dir: 'left', x: wsRect.left + 10, y: cy - size / 2 },
      { dir: 'right', x: wsRect.right - 10 - size, y: cy - size / 2 },
      { dir: 'bottom', x: cx - size / 2, y: wsRect.bottom - 10 - size },
    ];

    const outerButtons: CompassButton[] = outerDefs.map((d) => {
      const btn = document.createElement('div');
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
    const localWrap = document.createElement('div');
    localWrap.className = 'st-wm-compass-local';
    const bg = document.createElement('div');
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
      const btn = document.createElement('div');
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
    document.body.appendChild(root);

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
  ): DropDecision {
    const wsRect = workspaceEl?.getBoundingClientRect() ?? {
      left: 0,
      top: 146,
      width: window.innerWidth,
      height: window.innerHeight - 170,
      right: window.innerWidth,
      bottom: window.innerHeight - 24,
    };

    // Detect which panel (if any) is currently hovered so the local 5-way compass follows it
    let hoveredPanelId: PanelId | null = null;
    let hoveredRect: { left: number; top: number; width: number; height: number; right: number; bottom: number } | null = null;
    for (const [otherId, otherEl] of panelEls) {
      if (otherId === dragPanelId || !isPanelVisible(otherId)) continue;
      if (otherEl.classList.contains('st-wm-tab-inactive')) continue;
      const r = otherEl.getBoundingClientRect();
      if (r.width < 20 || r.height < 20) continue;
      if (pointInRect(clientX, clientY, r)) {
        hoveredPanelId = otherId;
        hoveredRect = r;
        break;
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
    let compass: CompassState | null = null;
    let lastDecision: DropDecision | null = null;
    let dragRafId = 0;
    let pendingCx = startX;
    let pendingCy = startY;

    function activateDrag(cx: number, cy: number): void {
      active = true;
      panelEl!.classList.add('st-wm-dragging');

      ghostEl = document.createElement('div');
      ghostEl.className = 'st-wm-ghost';
      ghostEl.style.left = '0px';
      ghostEl.style.top = '0px';
      ghostEl.style.willChange = 'transform';
      ghostEl.style.width = `${Math.round(ghostW)}px`;
      ghostEl.style.height = `${Math.round(ghostH)}px`;
      const gt = document.createElement('div');
      gt.className = 'st-wm-ghost-title';
      const gtText = document.createElement('span');
      gtText.textContent = getPanelTitle(panelId);
      const gtClose = document.createElement('span');
      gtClose.className = 'st-wm-ghost-close';
      gtClose.textContent = '\u00d7';
      gt.appendChild(gtText);
      gt.appendChild(gtClose);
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
      ghostEl.style.transform = `translate3d(${Math.round(cx - offsetX)}px, ${Math.round(cy - offsetY)}px, 0)`;

      const decision = computeDropDecision(panelId, cx, cy, offsetX, offsetY, ghostW, ghostH, compass);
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
        window.cancelAnimationFrame(dragRafId);
        dragRafId = 0;
      }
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
      pendingCx = me.clientX;
      pendingCy = me.clientY;
      if (!active) {
        if (Math.hypot(pendingCx - startX, pendingCy - startY) < STUDIO_WM_CONSTANTS.DRAG_THRESHOLD_PX) {
          return;
        }
        activateDrag(pendingCx, pendingCy);
      } else if (dragRafId === 0) {
        dragRafId = window.requestAnimationFrame(() => {
          dragRafId = 0;
          updateDrag(pendingCx, pendingCy);
        });
      }
    };

    const onUp = () => {
      if (active && dragRafId !== 0) {
        window.cancelAnimationFrame(dragRafId);
        dragRafId = 0;
        updateDrag(pendingCx, pendingCy);
      }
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
    let rafId = 0;
    let latestClientX = startX;
    let cachedBarRect: DOMRect | null = null;
    let cachedTabMetrics: Array<{ mid: number; leftRel: number }> = [];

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
        window.cancelAnimationFrame(rafId);
        rafId = 0;
      }
      tabBtn.classList.remove('is-reordering');
      insertMarker?.remove();
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
      window.removeEventListener('pointercancel', onCancel);
    };

    const onMove = (me: PointerEvent) => {
      latestClientX = me.clientX;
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
        const barRect = barEl.getBoundingClientRect();
        cachedBarRect = barRect;
        const tabs = Array.from(barEl.querySelectorAll<HTMLButtonElement>('.st-wm-tab'));
        cachedTabMetrics = tabs.map((t) => {
          const r = t.getBoundingClientRect();
          return { mid: r.left + r.width / 2, leftRel: r.left - barRect.left };
        });
      }

      if (reordering && insertMarker && rafId === 0) {
        rafId = window.requestAnimationFrame(() => {
          rafId = 0;
          updateTabMarker();
        });
      }
    };

    const onCancel = () => cleanup();

    const onUp = () => {
      if (reordering && rafId !== 0) {
        window.cancelAnimationFrame(rafId);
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

  // ---- Document Tab Strip (#st-docstrip .st-doctab and #st-doc-tabs .st-doc-tab) Drag-to-Reorder ----
  const docStripCleanups: Array<() => void> = [];

  function bindDocTabStrip(stripEl: HTMLElement | null, tabSelector: string): void {
    if (!stripEl) return;
    const onDocStripDown = (ev: PointerEvent) => {
      if (ev.button !== 0) return;
      const target = ev.target as HTMLElement | null;
      if (target?.closest('button')) return;
      const tab = target?.closest(tabSelector) as HTMLElement | null;
      if (!tab || tab.parentElement !== stripEl) return;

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
          window.cancelAnimationFrame(rafId);
          rafId = 0;
        }
        tab.classList.remove('st-wm-doctab-dragging');
        insertLine?.remove();
        insertLine = null;
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        window.removeEventListener('pointercancel', onUp);
      };

      const onMove = (me: PointerEvent) => {
        latestClientX = me.clientX;
        if (!dragging && Math.abs(me.clientX - startX) >= STUDIO_WM_CONSTANTS.DRAG_THRESHOLD_PX) {
          dragging = true;
          tab.classList.add('st-wm-doctab-dragging');
          insertLine = document.createElement('div');
          insertLine.className = 'st-wm-doctab-insert';
          document.body.appendChild(insertLine);
          cachedStripRect = stripEl.getBoundingClientRect();
          const tabs = Array.from(stripEl.querySelectorAll<HTMLElement>(`:scope > ${tabSelector}`));
          cachedTabs = tabs.map((other) => {
            const r = other.getBoundingClientRect();
            return { el: other, mid: r.left + r.width / 2, left: r.left, right: r.right };
          });
        }
        if (!dragging || !insertLine) return;
        if (rafId === 0) {
          rafId = window.requestAnimationFrame(() => {
            rafId = 0;
            updateInsertLine();
          });
        }
      };

      const onUp = () => {
        if (dragging && rafId !== 0) {
          window.cancelAnimationFrame(rafId);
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
            stripEl.appendChild(tab);
          }
        }
      };

      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
      window.addEventListener('pointercancel', onUp);
    };
    stripEl.addEventListener('pointerdown', onDocStripDown);
    docStripCleanups.push(() => stripEl.removeEventListener('pointerdown', onDocStripDown));
  }

  bindDocTabStrip(docStripEl, '.st-doctab');
  const altDocTabsEl = document.getElementById('st-doc-tabs') as HTMLElement | null;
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

  function dockPanel(panelId: PanelId, zone: Exclude<DockZone, 'float'>, insertIndex?: number): void {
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
    st.autoHide = false;
    if (activeAutoHidePanelId === panelId) activeAutoHidePanelId = null;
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

  function setPanelAutoHide(panelId: PanelId, autoHide: boolean, edge?: AutoHideEdge): void {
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
      st.autoHideEdge = targetEdge;
      st.lastDockedZone = targetEdge;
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
    const st = ensurePanelState(panelId);
    setPanelAutoHide(panelId, !st.autoHide);
  }

  function closePanel(panelId: PanelId): void {
    const el = panelEls.get(panelId);
    if (activeAutoHidePanelId === panelId) activeAutoHidePanelId = null;
    panelUserHidden.set(panelId, true);
    if (el) {
      internalMutation = true;
      try {
        el.hidden = true;
      } finally {
        internalMutation = false;
      }
    }
    applyLayoutToDom();
    notifyViewportResize();
    saveLayoutImmediate();
    opts.onPanelClose?.(panelId);
  }

  function resetLayout(): void {
    activeAutoHidePanelId = null;
    closeCtxMenu();
    layout = createDefaultLayout();
    try {
      window.localStorage.removeItem(storageKey);
    } catch {
      // ignore
    }
    applyLayoutToDom();
    notifyViewportResize();
    syncLayoutSummaryFields();
    opts.onLayoutChange?.(cloneLayout(layout));
  }

  // ---- MutationObserver: stay in sync when studio-wasm-ui toggles panel .hidden ----
  const observer = new MutationObserver((records) => {
    if (internalMutation || destroyed) return;
    let changed = false;
    let qabChanged = false;
    for (const rec of records) {
      if (rec.type === 'attributes' && rec.attributeName === 'hidden') {
        const el = rec.target as HTMLElement;
        if (el === qabEl) {
          qabChanged = true;
          continue;
        }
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
    if (qabChanged) {
      applyRibbonAndQabState();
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
  if (qabEl) {
    observer.observe(qabEl, { attributes: true, attributeFilter: ['hidden'] });
  }

  // ---- Window Resize, Dismiss & Unload Handlers ----
  const onWindowResize = () => {
    closeCtxMenu();
    applyLayoutToDom();
  };
  const onGlobalPointerDown = (ev: PointerEvent) => {
    const target = ev.target as HTMLElement | null;
    if (ctxMenuEl && !ctxMenuEl.contains(target)) {
      closeCtxMenu();
    }
    if (activeAutoHidePanelId) {
      const popupEl = panelEls.get(activeAutoHidePanelId);
      const insidePopup = popupEl?.contains(target) ?? false;
      const insideStrip = Boolean(target?.closest('.st-wm-autohide-strip'));
      const insideCtx = Boolean(target?.closest('.st-ctx-menu'));
      if (!insidePopup && !insideStrip && !insideCtx) {
        activeAutoHidePanelId = null;
        applyLayoutToDom();
      }
    }
  };
  const onGlobalKeyDown = (ke: KeyboardEvent) => {
    if (ke.ctrlKey && !ke.altKey && !ke.metaKey && ke.key === 'F1') {
      ke.preventDefault();
      setRibbonMinimized(!layout.ribbonMinimized);
      return;
    }
    if (ke.key === 'Escape') {
      if (ctxMenuEl) {
        closeCtxMenu();
        return;
      }
      if (activeAutoHidePanelId) {
        activeAutoHidePanelId = null;
        applyLayoutToDom();
      }
    }
  };
  const onBeforeUnload = () => {
    if (saveTimer !== null) saveLayoutImmediate();
  };
  window.addEventListener('resize', onWindowResize);
  window.addEventListener('pointerdown', onGlobalPointerDown);
  window.addEventListener('keydown', onGlobalKeyDown);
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
      syncLayoutSummaryFields();
      return cloneLayout(layout);
    },
    dockPanel,
    floatPanel,
    tabPanelInto,
    setActiveTab,
    setPanelCollapsed,
    setPanelAutoHide,
    togglePanelAutoHide,
    closePanel,
    setRibbonMinimized,
    setQabBelowRibbon,
    resetLayout,
    destroy() {
      if (destroyed) return;
      destroyed = true;
      closeCtxMenu();
      activeAutoHidePanelId = null;
      if (saveTimer !== null) {
        window.clearTimeout(saveTimer);
        saveTimer = null;
      }
      if (resizeNotifyRaf !== 0) {
        window.cancelAnimationFrame(resizeNotifyRaf);
        resizeNotifyRaf = 0;
      }
      observer.disconnect();
      window.removeEventListener('resize', onWindowResize);
      window.removeEventListener('pointerdown', onGlobalPointerDown);
      window.removeEventListener('keydown', onGlobalKeyDown);
      window.removeEventListener('beforeunload', onBeforeUnload);
      for (const fn of splitterCleanups) fn();
      for (const fn of chromeCtxCleanups) fn();
      for (const fn of docStripCleanups) fn();
    },
  };

  (window as unknown as { __STUDIO_WM__?: StudioWindowManager }).__STUDIO_WM__ = handle;
  return handle;
}
