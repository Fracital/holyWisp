// Headless subsystem integrator & data wiring for Roblox Studio 0.751 on
// https://roblox.int.eli.gift/studio.
// Mounts window.__studioApi from /data/api_summary.json + /data/explorer-tree.json
// and wires command/menu dispatch, WASM verbs (44..55, 25,0..4), contextual
// Script/UI/Diff tab switching, popout/dock focus, and Play-Test lifecycle hooks
// without replacing or overlaying any DOM created by studio-wasm-ui.ts.

import {
  createStudioRuntime,
  getWindowManager,
  type StudioCommandResult,
  type StudioRuntime,
} from './studio-runtime';
import { mountStudioApi, summaryToApiOptions } from './studio-api';
import {
  getActiveContextualTabs,
  isGuiObjectClass,
  type StudioContextualTabContext,
  type StudioContextualTabDef,
  type StudioContextualTabId,
} from './studio-contextual-tabs';
import type {
  DockLayoutPreset,
  DockZone,
  FloatRect,
  LayoutMode,
  PanelId,
  StudioWindowManager,
} from './studio-window-mgmt';

export interface WasmVerbBinding {
  kind: number;
  id: number;
  arg?: string;
  /** Optional StudioRuntime.state key toggled or set locally alongside WASM dispatch. */
  stateKey?: string;
  /** When set, assigns this literal value instead of toggling a boolean. */
  stateValue?: unknown;
  /** Canonical Studio 0.751 SystemMenu/Ribbon description. */
  label: string;
}

export type StudioGizmoToolName = 'select' | 'move' | 'scale' | 'rotate' | 'transform';

export type StudioPlayModeKind = 'play' | 'playHere' | 'run' | 'server' | 'teamTest';

export type StudioPlayPhase = 'start' | 'pause' | 'resume' | 'stop' | 'step';

export interface StudioPlayLifecycleEvent {
  phase: StudioPlayPhase;
  mode: StudioPlayModeKind | null;
  prevMode: StudioPlayModeKind | null;
  playState: 'stopped' | 'running' | 'paused';
  prevPlayState: 'stopped' | 'running' | 'paused';
  source: 'integrator' | 'wasm-sync' | 'command';
  timestamp: number;
}

export type StudioPlayLifecycleListener = (ev: StudioPlayLifecycleEvent) => void;

export interface StudioContextualTabSnapshot {
  availableTabs: StudioContextualTabId[];
  activeContextualTab: StudioContextualTabId | null;
  activeBaseTab: string;
  selectedClassName: string | null;
  activeScriptTab: string | null;
  diffMode: boolean;
}

export interface StudioDockFocusSnapshot {
  activeDockId: PanelId | null;
  lastFocusedDockId: PanelId | null;
  layoutMode: LayoutMode;
  viewportMaximized: boolean;
}

export interface StudioCommandDispatchOutcome {
  id: string;
  ok: boolean;
  wasmForwarded: boolean;
  wasmVerb: WasmVerbBinding | null;
  runtimeResult: StudioCommandResult | null;
}

export interface StudioShortcutLike {
  key?: string;
  ctrlKey?: boolean;
  metaKey?: boolean;
  shiftKey?: boolean;
  altKey?: boolean;
  isComposing?: boolean;
}

export interface StudioShortcutResolution {
  combo: string;
  actionId: string;
  kind: 'command' | 'cycle-float-next' | 'cycle-float-prev';
}

export interface StudioMenuContext {
  screen: 'start' | 'place';
  playState: 'stopped' | 'running' | 'paused';
  selectionCount?: number;
  canUndo?: boolean;
  canRedo?: boolean;
  hasActiveScript?: boolean;
}

export interface StudioMenuAvailability {
  screen: 'start' | 'place';
  visibleMenus: string[];
  actions: Record<string, { visible: boolean; enabled: boolean }>;
}

export interface StudioIntegratorStats {
  commandCount: number;
  luauVmNodes: number;
  luauVmOk: boolean;
  luauVmSteps: number;
  sceneInstances: number;
  treeRoots: number;
  recoveredNodeCount: number;
  studioApiClasses: number;
  wiredModules: string[];
  activeContextualTab: StudioContextualTabId | null;
  availableContextualTabs: StudioContextualTabId[];
  activeDockId: PanelId | null;
  playState: 'stopped' | 'running' | 'paused';
  playMode: StudioPlayModeKind | null;
  wasmVerbsForwarded: number;
  playTransitions: number;
  undoCount: number;
  redoCount: number;
}

export interface StudioIntegratorHandle {
  runtime: StudioRuntime;
  ribbon: null;
  viewport: null;
  panels: null;
  menus: null;
  /** Dispatch a Studio 0.751 command/action with WASM verb forwarding + runtime execution. */
  dispatchCommand(actionId: string, args?: unknown): StudioCommandDispatchOutcome;
  /** Forward a canonical WASM verb by action ID or numeric verb ID (e.g. 44..55). */
  forwardWasmVerb(actionOrVerb: string | number, arg?: string): boolean;
  /** Forward a gizmo tool change (`25,0..4`, including Transform `25,4`) to WASM + runtime. */
  forwardGizmoTool(tool: StudioGizmoToolName | number): boolean;
  /** Apply an RGB color (`0..255`) to the active selection via WASM multi-select `(17, 0, "r,g,b")`. */
  applyColorToSelection(r: number, g: number, b: number): boolean;
  /** Apply a Roblox `Enum.Material` name to the active selection via WASM multi-select `(18, 0, mat)`. */
  applyMaterialToSelection(material: string): boolean;
  /** Apply a canonical Roblox `BrickColor` name to the active selection via WASM `(19, 0, "BrickColor=<name>")`. */
  applyBrickColorToSelection(brickColorName: string): boolean;
  /** Set a property on all selected instances in 1 undo snapshot via WASM `(19, 0, "key=val")`. */
  setPropertyOnSelection(property: string, value: string | number | boolean): boolean;
  /** Reparent all selected instances in 1 undo snapshot via WASM `(19, 0, "parent=<id>")`. */
  reparentSelection(newParentId: number): boolean;
  /** Add a CollectionService tag on `instanceId` (or active selection when omitted) via WASM `(19, id, "addTag=<tag>")`. */
  addTag(tag: string, instanceId?: number): boolean;
  /** Remove a CollectionService tag on `instanceId` (or active selection when omitted) via WASM `(19, id, "removeTag=<tag>")`. */
  removeTag(tag: string, instanceId?: number): boolean;
  /** Clear all CollectionService tags on `instanceId` (or active selection when omitted) via WASM `(19, id, "clearTags=1")`. */
  clearTags(instanceId?: number): boolean;
  /** Return whether `instanceId` (or active primary selection) has the given CollectionService tag. */
  hasTag(tag: string, instanceId?: number): boolean;
  /** Return all CollectionService tags on `instanceId` (or active primary selection). */
  getTags(instanceId?: number): string[];
  /** Rename all selected instances in 1 undo snapshot via WASM multi-select `(16, 0, newName)`. */
  renameSelection(newName: string): boolean;
  /** Set single or multi-selection via WASM `(10, primaryId, csvIds)` and sync contextual tabs. */
  selectInstances(ids: readonly number[]): boolean;
  /** Toggle visibility of a dock panel (`explorer`, `properties`, `output`, `commandBar`, etc.). */
  toggleDockVisibility(panelId: PanelId): boolean;
  /** Open a Studio modal dialog via WASM `(14, 0, modalName)`. */
  openModal(modalName: string): boolean;
  /** Close the active Studio modal dialog via WASM `(14, 0, "")`. */
  closeModal(): boolean;
  /** Clear the WASM Output panel log via `(9, 69)`. */
  clearOutput(): boolean;
  /** Focus the camera on the active selection via WASM `(9, 75)` (`F` key). */
  focusSelection(): boolean;
  /** Reset the camera to the default view via WASM `(9, 76)`. */
  resetCamera(): boolean;
  /** Open a WASM context menu (`explorer` | `viewport`) at `(x, y)` via `(15, 0, "target:x,y")`. */
  openContextMenu(target: 'explorer' | 'viewport', x: number, y: number): boolean;
  /** Close any open WASM context menu via `(15, 0, "")`. */
  closeContextMenu(): boolean;
  /** Open a built-in Studio template (`0..15`) via WASM `(5, index)`. */
  openTemplate(index: number): boolean;
  /** Close the active place and return to Start Page via WASM `(7, 0)`. */
  closePlace(): boolean;
  /** Update the WASM Start Page / Explorer search filter via `(13, 0, query)`. */
  setSearchFilter(query: string): boolean;
  /** Dismiss all open WASM popups (file menu, account menu, context menu). */
  closeAllPopups(): boolean;
  /** Insert a Studio 0.751 Instance class via WASM `(24, parentId, className)`. */
  insertClass(className: string, parentId?: number): boolean;
  /** Execute a Command Bar expression via WASM `(11, 0, code)`. */
  runCommandBar(code: string): boolean;
  /** Append a log line to the WASM Output panel via `(27, 0, message)`. */
  appendOutput(message: string): boolean;
  /** Update a Studio Setting via WASM `(22, 0, "key=value")` and sync runtime state. */
  setStudioSetting(key: string, value: string | number | boolean): boolean;
  /** Update a Game Setting via WASM `(23, 0, "key=value")` and sync runtime state. */
  setGameSetting(key: string, value: string | number | boolean): boolean;
  /** Return active custom shortcut overrides from WASM state (`action -> chord`). */
  getCustomShortcuts(): Record<string, string>;
  /** Bind a custom keyboard chord to an action via WASM `(22, 0, "shortcut:<action>=<chord>")`. */
  setCustomShortcut(actionId: string, chord: string): boolean;
  /** Remove a single custom shortcut override via WASM `(22, 0, "shortcut:<action>=")`. */
  removeCustomShortcut(actionId: string): boolean;
  /** Reset all custom shortcut overrides via WASM `(22, 0, "shortcut:reset_all=1")`. */
  resetAllCustomShortcuts(): boolean;
  /** Mark the current place as saved (clears WASM dirty flag via `26, 0, title`). */
  markPlaceSaved(title?: string): boolean;
  /** Execute a callback inside an exception-safe, re-entrant WASM undo batch (`28,1` .. `28,0`). */
  runBatchTransaction<T>(fn: () => T): T;
  /** Resolve and execute a Studio 0.751 keyboard shortcut (respecting menu gating & IME). */
  dispatchShortcut(ev: StudioShortcutLike): StudioShortcutResolution | null;
  /** Query mounted `window.__studioApi` for class reflection metadata (safe if not loaded). */
  getClassInfo(className: string): Record<string, unknown> | null;
  /** Check Roblox class inheritance via `window.__studioApi` (cycle-safe). */
  isSubclassOf(className: string, ancestorName: string): boolean;
  /** Query mounted `window.__studioApi` for Enum items (safe if not loaded). */
  getEnumItems(enumName: string): Array<{ name: string; value: number }>;
  /** Recompute contextual tabs (`UI`, `scriptMenu`, `diffMenu`) from selection/script/diff context. */
  syncContextualTabs(ctx?: Partial<StudioContextualTabContext>): StudioContextualTabSnapshot;
  /** Explicitly activate or clear a contextual ribbon tab. */
  selectContextualTab(tabId: StudioContextualTabId | null): StudioContextualTabSnapshot;
  /** Return the current contextual tab snapshot. */
  getContextualTabState(): StudioContextualTabSnapshot;
  /** Focus a dock panel (expanding if collapsed, raising if floating, revealing if auto-hidden). */
  focusDock(panelId: PanelId): boolean;
  /** Pop out (float) a dock panel via StudioWindowManager and focus it. */
  popoutDock(panelId: PanelId, rect?: Partial<FloatRect>): boolean;
  /** Re-dock a floating panel into a dock zone. */
  dockPanel(panelId: PanelId, zone: Exclude<DockZone, 'float'>, insertIndex?: number): boolean;
  /** Join `panelId` into `targetPanelId`'s tab group via StudioWindowManager. */
  tabPanelInto(panelId: PanelId, targetPanelId: PanelId): boolean;
  /** Toggle auto-hide state for a dock panel via StudioWindowManager. */
  togglePanelAutoHide(panelId: PanelId): boolean;
  /** Minimize or expand the ribbon body (`Ctrl+F1`) via StudioWindowManager. */
  setRibbonMinimized(minimized: boolean): boolean;
  /** Move Quick Access Toolbar below or above the ribbon via StudioWindowManager. */
  setQabBelowRibbon(below: boolean): boolean;
  /** Cycle focus across floating panels (`Alt+F6` / `Alt+Shift+F6`). */
  cycleFloatingPanels(reverse?: boolean): PanelId | null;
  /** Apply a Studio 0.751 dock layout preset (`Default` | `Scripting` | `Building` | `UI`). */
  applyLayoutPreset(preset: DockLayoutPreset): boolean;
  /** Toggle maximized central viewport via StudioWindowManager. */
  toggleMaximizeViewport(): boolean;
  /** Reset dock layout to Studio defaults (`resetViewAction`). */
  resetLayout(): boolean;
  /** Save / load / delete / list named custom dock layouts via StudioWindowManager. */
  saveCustomLayout(name: string): boolean;
  loadCustomLayout(name: string): boolean;
  deleteCustomLayout(name: string): boolean;
  listCustomLayouts(): string[];
  /** Switch Studio theme (`light` | `dark`) via WASM `(12, 0|1)` + runtime state. */
  setTheme(theme: 'light' | 'dark'): boolean;
  /** Switch active base ribbon tab (`Home`, `Model`, `Avatar`, `Test`, `View`, `Plugins`) via WASM `(8, idx)`. */
  setRibbonTab(tab: string): boolean;
  /** Return whether the active place has unsaved changes. */
  isDirty(): boolean;
  /** Return the active place title. */
  getPlaceTitle(): string;
  /** Trigger Undo via WASM `(20, 0)` when undo history is available. */
  undo(): boolean;
  /** Trigger Redo via WASM `(21, 0)` when redo history is available. */
  redo(): boolean;
  /** Return whether Undo / Redo history entries are currently available. */
  canUndo(): boolean;
  canRedo(): boolean;
  /** Return the current Undo / Redo stack depth reported by WASM. */
  getUndoCount(): number;
  getRedoCount(): number;
  /** Return a shallow read-only snapshot of the current WASM state (or `null` if unavailable). */
  getWasmStateSnapshot(): Readonly<Record<string, unknown>> | null;
  /** Return the current dock focus / layout mode snapshot. */
  getDockFocusState(): StudioDockFocusSnapshot;
  /** Start a Play-Test session (`play`, `playHere`, `run`, `server`, `teamTest`). */
  startPlay(mode?: StudioPlayModeKind): boolean;
  /** Pause the active Play-Test session (`9,40`). */
  pausePlay(): boolean;
  /** Resume a paused Play-Test session (`9,41`). */
  resumePlay(): boolean;
  /** Advance one step while paused (`simulationStepForwardAction`). */
  stepForward(): boolean;
  /** Stop/Reset the active Play-Test session (`9,25`). */
  stopPlay(): boolean;
  /** Hot-reload active script into the Luau VM during Play-Test (`RELOADSCRIPT_ScriptingCmd`). */
  reloadActiveScript(sourceOverride?: string): boolean;
  /** Return live 0.751 SystemMenu/StartPageSystemMenu visibility & enabled state. */
  getMenuAvailability(): StudioMenuAvailability;
  /** Subscribe to Play-Test lifecycle transitions (`start`, `pause`, `resume`, `stop`, `step`). */
  onPlayLifecycle(listener: StudioPlayLifecycleListener): () => void;
  /** Force a full state synchronization pass from `__STUDIO_WASM__` and `__STUDIO_WM__`. */
  syncNow(): void;
  getStats(): StudioIntegratorStats;
  destroy(): void;
}

interface WasmBridgeShape {
  dispatchEvent?: (kind: number, id?: number, arg?: string) => void;
  getState?: () => {
    screen?: number;
    placeTitle?: string;
    dirty?: boolean;
    canUndo?: boolean;
    canRedo?: boolean;
    undoCount?: number;
    redoCount?: number;
    running?: boolean;
    runState?: number;
    stats?: {
      runState?: number;
      collision?: boolean;
      joints?: boolean;
      frameCount?: number;
      partCount?: number;
      instanceCount?: number;
      verbDispatches?: number;
      lastVerbId?: number;
    };
    activeTab?: number;
    selectedId?: number;
    selectedIds?: number[];
    gizmoTool?: number;
    customShortcuts?: Record<string, string>;
    parts?: Array<{ id: number; className?: string; name?: string; tags?: string[] }>;
    explorer?: Array<{ id: number; className?: string; name?: string }>;
    studioSettings?: Array<{ key: string; value: string | boolean | number }>;
  } | null;
  launchPlayMode?: (mode: 'play' | 'playHere' | 'run', opts?: Record<string, unknown>) => void;
  closeDocumentTab?: (tabId: string) => void;
}

interface LuauVmBridgeShape {
  ok?: boolean;
  steps?: number;
  nodeCount?: number;
  evalSource?: (source: string) => { ok?: boolean; steps?: number; error?: string } | unknown;
}

declare global {
  interface Window {
    __STUDIO_INTEGRATOR__?: StudioIntegratorHandle;
  }
}

/**
 * Canonical mapping from Roblox Studio 0.751 `SystemMenu.xml`, `StartPageSystemMenu.xml`,
 * Ribbon, and Contextual Tab action IDs to C11/WASM `rbx_studio_wasm_ui_event(kind, id, arg)`.
 * Grounded in `src/studio_decomp/wasm_ui_driver.c` (verbs 44..55 and gizmo 25,0..4).
 */
export const STUDIO_WASM_VERB_MAP: Readonly<Record<string, WasmVerbBinding>> = Object.freeze({
  // Gizmo tools (kind=25, id=0..4) — including 25,4 Transform
  selectToolAction: { kind: 25, id: 0, stateKey: 'gizmoTool', stateValue: 'select', label: 'Select' },
  ToolSelect: { kind: 25, id: 0, stateKey: 'gizmoTool', stateValue: 'select', label: 'Select' },
  moveToolAction: { kind: 25, id: 1, stateKey: 'gizmoTool', stateValue: 'move', label: 'Move' },
  ToolMove: { kind: 25, id: 1, stateKey: 'gizmoTool', stateValue: 'move', label: 'Move' },
  scaleToolAction: { kind: 25, id: 2, stateKey: 'gizmoTool', stateValue: 'scale', label: 'Scale' },
  ToolScale: { kind: 25, id: 2, stateKey: 'gizmoTool', stateValue: 'scale', label: 'Scale' },
  rotateToolAction: { kind: 25, id: 3, stateKey: 'gizmoTool', stateValue: 'rotate', label: 'Rotate' },
  ToolRotate: { kind: 25, id: 3, stateKey: 'gizmoTool', stateValue: 'rotate', label: 'Rotate' },
  transformToolAction: { kind: 25, id: 4, stateKey: 'gizmoTool', stateValue: 'transform', label: 'Transform' },
  ToolTransform: { kind: 25, id: 4, stateKey: 'gizmoTool', stateValue: 'transform', label: 'Transform' },
  editPivotAction: { kind: 25, id: 4, stateKey: 'gizmoTool', stateValue: 'transform', label: 'Edit Pivot' },
  ToolEditPivot: { kind: 25, id: 4, stateKey: 'gizmoTool', stateValue: 'transform', label: 'Edit Pivot' },

  // WASM View & Grid toggle verbs 44..55 (wasm_ui_driver.c:2651-2705)
  showWeldsAction: { kind: 9, id: 44, stateKey: 'showWelds', label: 'Show Welds' },
  showConstraintDetailsAction: { kind: 9, id: 45, stateKey: 'showConstraintDetails', label: 'Show Constraint Details' },
  toggle3DGridAction: { kind: 9, id: 46, stateKey: 'showGrid', label: 'Show Grid' },
  toggleShowGridAction: { kind: 9, id: 46, stateKey: 'showGrid', label: 'Show Grid' },
  uiToggleGridAction: { kind: 9, id: 46, stateKey: 'showGrid', label: 'UI Grid' },
  snapToGridAction: { kind: 9, id: 47, stateKey: 'snapToGrid', label: 'Snap to Grid' },
  toggleDragGridAction: { kind: 9, id: 47, stateKey: 'snapToGrid', label: 'Snap to Grid' },
  SnapToGrid: { kind: 9, id: 47, stateKey: 'snapToGrid', label: 'Snap to Grid' },
  EditSnapToGrid: { kind: 9, id: 47, stateKey: 'snapToGrid', label: 'Snap to Grid' },
  gridSizeToTwoAction: { kind: 9, id: 48, stateKey: 'gridSize', stateValue: 2, label: 'Grid Size 2 Studs' },
  gridSizeToFourAction: { kind: 9, id: 49, stateKey: 'gridSize', stateValue: 4, label: 'Grid Size 4 Studs' },
  gridSizeToSixteenAction: { kind: 9, id: 50, stateKey: 'gridSize', stateValue: 16, label: 'Grid Size 16 Studs' },
  toggleWireframeRenderingAction: { kind: 9, id: 51, stateKey: 'wireframeRendering', label: 'Wireframe Rendering' },
  ViewWireframe: { kind: 9, id: 51, stateKey: 'wireframeRendering', label: 'Wireframe Rendering' },
  toggleUIVisibilityAction: { kind: 9, id: 52, stateKey: 'uiVisibility', label: 'UI Visibility' },
  uiToggleVisibilityAction: { kind: 9, id: 52, stateKey: 'uiVisibility', label: 'UI Visibility' },
  toggleGridMaterialAction: { kind: 9, id: 53, stateKey: 'gridMaterial', label: 'Grid Material' },
  toggleBoundingBoxVisibilityAction: { kind: 9, id: 54, stateKey: 'showBoundingBoxes', label: 'Show Bounding Boxes' },
  DEPRECATED_toggleBoundingBoxVisibilityAction: { kind: 9, id: 54, stateKey: 'showBoundingBoxes', label: 'Show Bounding Boxes' },
  toggleRotateGridAction: { kind: 9, id: 55, stateKey: 'snapRotate', label: 'Snap Rotate' },
  rotateSelectionAction: { kind: 9, id: 56, label: 'Rotate +90° (Y)' },
  rotateSelectionCCWAction: { kind: 9, id: 57, label: 'Rotate -90° (Y)' },
  tiltSelectionAction: { kind: 9, id: 58, label: 'Tilt +90° (Z)' },
  tiltSelectionCCWAction: { kind: 9, id: 59, label: 'Tilt -90° (Z)' },

  // Ribbon insert & modal verbs 60..68 (wasm_ui_driver.c:2858-2892)
  startLocationAction: { kind: 9, id: 60, label: 'Insert SpawnLocation' },
  insertModelAction: { kind: 9, id: 61, label: 'Insert Model' },
  gameSettingsAction: { kind: 9, id: 62, label: 'Game Settings' },
  luaGameSettingsAction: { kind: 9, id: 62, label: 'Game Settings' },
  managePluginsAction: { kind: 9, id: 63, label: 'Manage Plugins' },
  insertServiceAction: { kind: 9, id: 64, label: 'Insert Service' },
  rigBuilderAction: { kind: 9, id: 65, label: 'Rig Builder' },
  collisionGroupsEditorAction: { kind: 9, id: 66, label: 'Collision Groups' },
  alignToolAction: { kind: 9, id: 67, label: 'Align Tool' },
  meshImporterAction: { kind: 9, id: 68, label: 'Import 3D' },

  // Output, Navigation & Material verbs 69..72 (wasm_ui_driver.c:2894-2914)
  testClearStatsAction: { kind: 9, id: 69, label: 'Clear Output' },
  clearOutputAction: { kind: 9, id: 69, label: 'Clear Output' },
  selectParentAction: { kind: 9, id: 70, label: 'Select Parent' },
  materialManagerAction: { kind: 9, id: 71, label: 'Material Manager' },
  materialGeneratorAction: { kind: 9, id: 72, label: 'Material Generator' },
  toggleTerrainToolsDockAction: { kind: 9, id: 73, label: 'Terrain Editor' },
  executeScriptAction: { kind: 9, id: 74, label: 'Run Script' },
  focusSelectionAction: { kind: 9, id: 75, label: 'Focus Camera' },
  zoomExtentsAction: { kind: 9, id: 75, label: 'Focus Camera' },
  resetCameraAction: { kind: 9, id: 76, label: 'Reset Camera' },

  // Pivot, CSG, Snap Cycling, Constraints, Emulators & View verbs 77..103 (wasm_ui_driver.c:3064-3420)
  togglePivotIndicatorAction: { kind: 9, id: 77, stateKey: 'showPivotIndicator', label: 'Show Pivot Indicator' },
  clearPivotAction: { kind: 9, id: 78, label: 'Reset Pivot' },
  getBoundingBoxAction: { kind: 9, id: 79, label: 'Model Bounding Box' },
  constraintDrawOnTopAction: { kind: 9, id: 80, stateKey: 'constraintDrawOnTop', label: 'Constraint Draw On Top' },
  audioToggleAction: { kind: 9, id: 81, stateKey: 'audioMuted', label: 'Mute Audio' },
  viewSelectorAction: { kind: 9, id: 82, stateKey: 'showViewSelector', label: 'View Selector' },
  editPivotModeAction: { kind: 9, id: 83, label: 'Edit Pivot Mode' },
  unionSelectionAction: { kind: 9, id: 84, label: 'Union' },
  intersectSelectionAction: { kind: 9, id: 85, label: 'Intersect' },
  negateSelectionAction: { kind: 9, id: 86, label: 'Negate' },
  separateSelectionAction: { kind: 9, id: 87, label: 'Separate' },
  cycleRotateIncrementAction: { kind: 9, id: 88, label: 'Cycle Rotate Increment' },
  cycleMoveIncrementAction: { kind: 9, id: 89, label: 'Cycle Move Increment' },
  createConstraintAction: { kind: 9, id: 90, label: 'Create WeldConstraint' },
  actionParticleEffects: { kind: 9, id: 91, label: 'Insert ParticleEmitter' },
  constraintGizmoScaleAction: { kind: 9, id: 92, label: 'Cycle Constraint Gizmo Scale' },
  createAccessoryAction: { kind: 9, id: 93, label: 'Insert Accessory' },
  toggleUIMenuAction: { kind: 9, id: 94, label: 'Insert UI' },
  deviceEmulatorToggleAction: { kind: 9, id: 95, stateKey: 'deviceEmulator', label: 'Device Emulator' },
  playerEmulatorToggleAction: { kind: 9, id: 96, stateKey: 'playerEmulator', label: 'Player Emulator' },
  toggleGlobalWindControlDockAction: { kind: 9, id: 97, stateKey: 'showGlobalWind', label: 'Global Wind' },
  luaToolboxAction: { kind: 9, id: 98, label: 'Toolbox' },
  toggleAssetManagerDockAction: { kind: 9, id: 99, label: 'Asset Manager' },
  startServerAction: { kind: 9, id: 100, label: 'Start Local Server' },
  startPlayersTestAction: { kind: 9, id: 101, label: 'Start Players Test' },
  actionFullScreen: { kind: 9, id: 102, label: 'Full Screen' },
  screenShotAction: { kind: 9, id: 103, label: 'Screen Shot' },

  // Edit, Clipboard & Selection verbs (wasm_ui_driver.c:2226-2650)
  copyAction: { kind: 9, id: 1, label: 'Copy' },
  cutAction: { kind: 9, id: 2, label: 'Cut' },
  insertPartAction: { kind: 9, id: 3, label: 'Insert Part' },
  colorAction: { kind: 9, id: 4, label: 'Color' },
  groupSelectionAction: { kind: 9, id: 5, label: 'Group as Model' },
  ungroupSelectionAction: { kind: 9, id: 6, label: 'Ungroup' },
  deleteSelectedAction: { kind: 9, id: 26, label: 'Delete' },
  duplicateSelectionAction: { kind: 9, id: 27, label: 'Duplicate' },
  undoAction: { kind: 9, id: 28, label: 'Undo' },
  redoAction: { kind: 9, id: 29, label: 'Redo' },
  pasteAction: { kind: 9, id: 30, label: 'Paste' },
  pasteIntoAction: { kind: 9, id: 31, label: 'Paste Into' },
  groupSelectionFolderAction: { kind: 9, id: 32, label: 'Group as Folder' },
  selectChildrenAction: { kind: 9, id: 33, label: 'Select Children' },
  lockAction: { kind: 9, id: 34, label: 'Lock' },
  anchorAction: { kind: 9, id: 35, label: 'Anchor' },
  selectAllAction: { kind: 9, id: 36, label: 'Select All' },
  pasteAtOriginalLocationAction: { kind: 9, id: 37, label: 'Paste at Original Location' },
  pasteIntoAtOriginalLocationAction: { kind: 9, id: 38, label: 'Paste Into at Original Location' },
  unlockAllAction: { kind: 9, id: 39, label: 'Unlock All' },
  invertSelectionAction: { kind: 9, id: 42, label: 'Invert Selection' },
  clearSelectionAction: { kind: 9, id: 43, label: 'Deselect' },
  EditInvertSelection: { kind: 9, id: 42, label: 'Invert Selection' },
  EditDeselect: { kind: 9, id: 43, label: 'Deselect' },

  // Play-Test simulation verbs
  simulationPlayAction: { kind: 9, id: 24, label: 'Play' },
  simulationPlayFromCameraAction: { kind: 9, id: 24, label: 'Play Here' },
  simulationRunAction: { kind: 9, id: 24, label: 'Run' },
  simulationResetAction: { kind: 9, id: 25, label: 'Stop' },
  cleanupServersAndPlayersAction: { kind: 9, id: 25, label: 'Cleanup Servers and Players' },
  cleanupTeamTestAction: { kind: 9, id: 25, label: 'Cleanup Team Test' },
  simulationPauseActionV3: { kind: 9, id: 40, label: 'Pause' },
  simulationPauseActionV2: { kind: 9, id: 40, label: 'Pause' },
  simulationPauseAllAction: { kind: 9, id: 40, label: 'Pause All' },
  simulationResumeActionV3: { kind: 9, id: 41, label: 'Resume' },
  simulationResumeActionV2: { kind: 9, id: 41, label: 'Resume' },
  simulationResumeAllAction: { kind: 9, id: 41, label: 'Resume All' },

  // Dock toggle verbs (9,20..23)
  toggleObjectExplorerDockAction: { kind: 9, id: 20, label: 'Explorer' },
  togglePropertiesDockAction: { kind: 9, id: 21, label: 'Properties' },
  toggleOutputWindowDockAction: { kind: 9, id: 22, label: 'Output' },
  viewCommandBarAction: { kind: 9, id: 23, label: 'Command Bar' },
});

/** Numeric lookup table for WASM verbs 44..103 so callers can dispatch by verb number directly. */
export const STUDIO_NUMERIC_WASM_VERBS: Readonly<Record<number, WasmVerbBinding>> = Object.freeze({
  44: STUDIO_WASM_VERB_MAP.showWeldsAction,
  45: STUDIO_WASM_VERB_MAP.showConstraintDetailsAction,
  46: STUDIO_WASM_VERB_MAP.toggle3DGridAction,
  47: STUDIO_WASM_VERB_MAP.snapToGridAction,
  48: STUDIO_WASM_VERB_MAP.gridSizeToTwoAction,
  49: STUDIO_WASM_VERB_MAP.gridSizeToFourAction,
  50: STUDIO_WASM_VERB_MAP.gridSizeToSixteenAction,
  51: STUDIO_WASM_VERB_MAP.toggleWireframeRenderingAction,
  52: STUDIO_WASM_VERB_MAP.toggleUIVisibilityAction,
  53: STUDIO_WASM_VERB_MAP.toggleGridMaterialAction,
  54: STUDIO_WASM_VERB_MAP.toggleBoundingBoxVisibilityAction,
  55: STUDIO_WASM_VERB_MAP.toggleRotateGridAction,
  56: STUDIO_WASM_VERB_MAP.rotateSelectionAction,
  57: STUDIO_WASM_VERB_MAP.rotateSelectionCCWAction,
  58: STUDIO_WASM_VERB_MAP.tiltSelectionAction,
  59: STUDIO_WASM_VERB_MAP.tiltSelectionCCWAction,
  60: STUDIO_WASM_VERB_MAP.startLocationAction,
  61: STUDIO_WASM_VERB_MAP.insertModelAction,
  62: STUDIO_WASM_VERB_MAP.gameSettingsAction,
  63: STUDIO_WASM_VERB_MAP.managePluginsAction,
  64: STUDIO_WASM_VERB_MAP.insertServiceAction,
  65: STUDIO_WASM_VERB_MAP.rigBuilderAction,
  66: STUDIO_WASM_VERB_MAP.collisionGroupsEditorAction,
  67: STUDIO_WASM_VERB_MAP.alignToolAction,
  68: STUDIO_WASM_VERB_MAP.meshImporterAction,
  69: STUDIO_WASM_VERB_MAP.clearOutputAction,
  70: STUDIO_WASM_VERB_MAP.selectParentAction,
  71: STUDIO_WASM_VERB_MAP.materialManagerAction,
  72: STUDIO_WASM_VERB_MAP.materialGeneratorAction,
  73: STUDIO_WASM_VERB_MAP.toggleTerrainToolsDockAction,
  74: STUDIO_WASM_VERB_MAP.executeScriptAction,
  75: STUDIO_WASM_VERB_MAP.focusSelectionAction,
  76: STUDIO_WASM_VERB_MAP.resetCameraAction,
  77: STUDIO_WASM_VERB_MAP.togglePivotIndicatorAction,
  78: STUDIO_WASM_VERB_MAP.clearPivotAction,
  79: STUDIO_WASM_VERB_MAP.getBoundingBoxAction,
  80: STUDIO_WASM_VERB_MAP.constraintDrawOnTopAction,
  81: STUDIO_WASM_VERB_MAP.audioToggleAction,
  82: STUDIO_WASM_VERB_MAP.viewSelectorAction,
  83: STUDIO_WASM_VERB_MAP.editPivotModeAction,
  84: STUDIO_WASM_VERB_MAP.unionSelectionAction,
  85: STUDIO_WASM_VERB_MAP.intersectSelectionAction,
  86: STUDIO_WASM_VERB_MAP.negateSelectionAction,
  87: STUDIO_WASM_VERB_MAP.separateSelectionAction,
  88: STUDIO_WASM_VERB_MAP.cycleRotateIncrementAction,
  89: STUDIO_WASM_VERB_MAP.cycleMoveIncrementAction,
  90: STUDIO_WASM_VERB_MAP.createConstraintAction,
  91: STUDIO_WASM_VERB_MAP.actionParticleEffects,
  92: STUDIO_WASM_VERB_MAP.constraintGizmoScaleAction,
  93: STUDIO_WASM_VERB_MAP.createAccessoryAction,
  94: STUDIO_WASM_VERB_MAP.toggleUIMenuAction,
  95: STUDIO_WASM_VERB_MAP.deviceEmulatorToggleAction,
  96: STUDIO_WASM_VERB_MAP.playerEmulatorToggleAction,
  97: STUDIO_WASM_VERB_MAP.toggleGlobalWindControlDockAction,
  98: STUDIO_WASM_VERB_MAP.luaToolboxAction,
  99: STUDIO_WASM_VERB_MAP.toggleAssetManagerDockAction,
  100: STUDIO_WASM_VERB_MAP.startServerAction,
  101: STUDIO_WASM_VERB_MAP.startPlayersTestAction,
  102: STUDIO_WASM_VERB_MAP.actionFullScreen,
  103: STUDIO_WASM_VERB_MAP.screenShotAction,
});

const GIZMO_TOOL_INDEX_TO_NAME: readonly StudioGizmoToolName[] = [
  'select',
  'move',
  'scale',
  'rotate',
  'transform',
];

const GIZMO_TOOL_NAME_TO_INDEX: Readonly<Record<StudioGizmoToolName, number>> = {
  select: 0,
  move: 1,
  scale: 2,
  rotate: 3,
  transform: 4,
};

/**
 * Top-level Roblox Studio 0.751 `SystemMenu.xml` & `StartPageSystemMenu.xml` menu definitions
 * used to validate command wiring and route menu actions through the integrator.
 */
export const STUDIO_0751_SYSTEM_MENUS: Readonly<Record<string, readonly string[]>> = Object.freeze({
  File: [
    'fileNewAction', 'fileOpenAction', 'fileOpenRecentAction', 'placeCloseAction',
    'meshImporterAction', 'insertIntoFileAction', 'exportPlaceAction', 'exportPlaceAsGltfAction',
    'fileSaveAction', 'fileSaveAsAction', 'savePlaceToRobloxAction', 'savePlaceToRobloxWithNotesAction',
    'savePlaceToRobloxAsAction', 'publishToRobloxAction', 'publishToRobloxWithNotesAction',
    'publishToRobloxAsAction', 'publishAction', 'downloadPlaceCopyAction', 'gameSettingsAction',
    'avatarSettingsAction', 'creatorConfigAction', 'settingsAction', 'betaFeaturesAction',
    'flagEditorAction', 'shortcutHelpAction', 'fileOpenAutoSavesAction', 'aboutRobloxAction',
    'fileExitAction',
  ],
  Edit: [
    'undoAction', 'redoAction', 'cutAction', 'copyAction', 'pasteAction', 'pasteIntoAction',
    'pasteAtOriginalLocationAction', 'pasteIntoAtOriginalLocationAction', 'duplicateSelectionAction',
    'deleteSelectedAction', 'groupSelectionAction', 'groupSelectionFolderAction',
    'ungroupSelectionAction', 'lockAction', 'lockToolAction', 'unlockAllAction', 'anchorAction',
    'anchorToolAction', 'selectAllAction', 'convertToPackageAction', 'updateToLatestPackageAction',
    'saveAsDefaultInstanceAction', 'resetDefaultInstanceAction', 'FORMATALL_ScriptingCmd',
    'FORMATSEL_ScriptingCmd', 'INDENT_ScriptingCmd', 'UNINDENT_ScriptingCmd',
  ],
  View: [
    'zoomInAction', 'zoomOutAction', 'actionFullScreen', 'viewSelectorAction',
    'toggleGlobalWindControlDockAction', 'toggle3DGridAction', 'gridSizeToTwoAction',
    'gridSizeToFourAction', 'gridSizeToSixteenAction', 'toggleGridMaterialAction',
    'toggleWireframeRenderingAction', 'toggleUIVisibilityAction', 'showWeldsAction',
    'showConstraintDetailsAction', 'UNFOLDALL_ScriptingCmd', 'FOLDALL_ScriptingCmd',
    'TOGGLECOMMENT_ScriptingCmd', 'screenShotAction', 'audioToggleAction',
  ],
  Plugins: [
    'managePluginsAction', 'openPluginsFolderAction', 'selectionSaveAsPluginAction',
    'publishAsPluginAction',
  ],
  Test: [
    'simulationPlayAction', 'simulationPlayFromCameraAction', 'simulationRunAction',
    'startTeamTestAction', 'startServerAction', 'deviceEmulatorToggleAction',
    'deviceEmulatorToggleControlsWidgetAction', 'playerEmulatorToggleAction',
    'neverBreakOnScriptErrorsAction', 'breakOnAllScriptErrorsAction',
    'breakOnUnhandledScriptErrorsAction', 'RELOADSCRIPT_ScriptingCmd', 'stepIntoActionV2',
    'stepOutActionV2', 'stepOverActionV2', 'simulationToggleAccuratePlaySoloAction',
    'toggleClientViewportAction', 'toggleServerViewportAction', 'addClientsAction',
    'simulationPauseAllAction', 'simulationPauseActionV3', 'simulationResumeAllAction',
    'simulationResumeActionV2', 'simulationResumeActionV3', 'simulationStepForwardAllAction',
    'simulationStepForwardAction', 'simulationResetAction', 'cleanupServersAndPlayersAction',
    'cleanupTeamTestAction', 'exitClientAction',
  ],
  Window: [
    'luaToolboxAction', 'togglePropertiesDockAction', 'toggleObjectExplorerDockAction',
    'toggleOutputWindowDockAction', 'togglePlaceVersionHistoryAction', 'toggleAssistantDockAction',
    'toggleStudioActivityFeedAction', 'toggleAssetManagerDockAction', 'toggleBasicObjectsDockAction',
    'alignToolAction', 'collisionGroupsEditorAction', 'materialManagerAction',
    'materialGeneratorAction', 'toggleTerrainToolsDockAction', 'terrainPaletteEditorAction',
    'textureGeneratorAction', 'toggleAudioActivityMonitorAction', 'animationEditorAction',
    'layeredClothingEditorAction', 'avatarPreviewerAction', 'toggleStudioAnnotationsAction',
    'toggleLiveCollaboratorsAction', 'openManageCollaborators', 'breakpointsDockWidgetActionV2',
    'callStackDockWidgetActionV2', 'watchDockWidgetActionV2',
    'toggleStudioInternalDebuggerDockAction', 'toggleInputActionManagerDockAction',
    'toggleLocalizationToolsAction', 'toggleDiagnosticsDockAction', 'MicroprofilerToggleAction',
    'testNetworkStatsAction', 'testSummaryStatsAction', 'testPhysicsStatsAction',
    'testRenderStatsAction', 'testStatsAction', 'toggleSceneAnalysisAction',
    'toggleCollectionDebugger', 'viewCommandBarAction', 'toggleDraftsDockAction',
    'toggleFindReplaceAllWidgetAction', 'objectBrowserAction', 'toggleScriptAnalysisDockAction',
    'toggleScriptPerformanceDockAction', 'executeScriptAction', 'toggleTagEditorDockAction',
    'toggleTaskSchedulerDockAction', 'toggleInspectorAction', 'toggleStorybookAction',
    'toggleUserInputPlaybackAction', 'resetViewAction',
  ],
  Help: [
    'openDocumentationUrl', 'openTutorialsUrl', 'openDeveloperForumUrl', 'startStudioTour',
    'reportIllegalContentAction', 'openLogsFolderAction',
  ],
});

/**
 * Roblox Studio 0.751 `StartPageSystemMenu.xml` exact menu bar definitions
 * (shown when `screen === 0`, i.e., Start Page before a Place is opened).
 */
export const STUDIO_0751_START_PAGE_MENUS: Readonly<Record<string, readonly string[]>> = Object.freeze({
  File: [
    'fileNewAction', 'fileOpenAction', 'fileOpenRecentAction', 'settingsAction',
    'betaFeaturesAction', 'flagEditorAction', 'shortcutHelpAction', 'fileOpenAutoSavesAction',
    'aboutRobloxAction', 'fileExitAction',
  ],
  Plugins: [
    'managePluginsAction', 'openPluginsFolderAction',
  ],
  Help: [
    'openDocumentationUrl', 'openTutorialsUrl', 'openDeveloperForumUrl', 'startStudioTour',
    'reportIllegalContentAction', 'openLogsFolderAction',
  ],
});

const START_PAGE_ACTION_SET: ReadonlySet<string> = new Set(
  Object.values(STUDIO_0751_START_PAGE_MENUS).flat(),
);

const EDIT_ONLY_GRID_ACTIONS: ReadonlySet<string> = new Set([
  'toggle3DGridAction',
  'gridSizeToTwoAction',
  'gridSizeToFourAction',
  'gridSizeToSixteenAction',
]);

const SELECTION_REQUIRED_ACTIONS: ReadonlySet<string> = new Set([
  'cutAction',
  'copyAction',
  'duplicateSelectionAction',
  'deleteSelectedAction',
  'groupSelectionAction',
  'groupSelectionFolderAction',
  'ungroupSelectionAction',
  'lockAction',
  'anchorAction',
  'convertToPackageAction',
  'selectionSaveAsPluginAction',
  'selectChildrenAction',
  'selectParentAction',
  'focusSelectionAction',
  'zoomExtentsAction',
  'pasteIntoAction',
  'pasteIntoAtOriginalLocationAction',
  'rotateSelectionAction',
  'rotateSelectionCCWAction',
  'tiltSelectionAction',
  'tiltSelectionCCWAction',
  'clearPivotAction',
  'unionSelectionAction',
  'intersectSelectionAction',
  'negateSelectionAction',
  'separateSelectionAction',
  'getBoundingBoxAction',
]);

const SCRIPT_EDITOR_ACTIONS: ReadonlySet<string> = new Set([
  'FORMATALL_ScriptingCmd',
  'FORMATSEL_ScriptingCmd',
  'INDENT_ScriptingCmd',
  'UNINDENT_ScriptingCmd',
  'UNFOLDALL_ScriptingCmd',
  'FOLDALL_ScriptingCmd',
  'TOGGLECOMMENT_ScriptingCmd',
]);

const PAUSE_ACTIONS: ReadonlySet<string> = new Set([
  'simulationPauseAllAction',
  'simulationPauseActionV3',
  'simulationPauseActionV2',
]);

const RESUME_OR_STEP_ACTIONS: ReadonlySet<string> = new Set([
  'simulationResumeAllAction',
  'simulationResumeActionV2',
  'simulationResumeActionV3',
  'simulationStepForwardAllAction',
  'simulationStepForwardAction',
]);

const STOP_PLAY_ACTIONS: ReadonlySet<string> = new Set([
  'simulationResetAction',
  'cleanupServersAndPlayersAction',
  'cleanupTeamTestAction',
  'exitClientAction',
]);

const ACTION_TO_MENU_CATEGORY: ReadonlyMap<string, string> = (() => {
  const m = new Map<string, string>();
  for (const [menu, actions] of Object.entries(STUDIO_0751_SYSTEM_MENUS)) {
    for (const act of actions) {
      if (!m.has(act)) m.set(act, menu);
    }
  }
  return m;
})();

/**
 * Pure helper returning whether `actionId` is a canonical Studio 0.751
 * `SystemMenu.xml` / `StartPageSystemMenu.xml` action.
 */
export function isKnown0751MenuAction(actionId: string): boolean {
  return ACTION_TO_MENU_CATEGORY.has(String(actionId || '').trim());
}

/**
 * Pure helper returning the top-level Studio 0.751 menu (`File`, `Edit`, `View`,
 * `Plugins`, `Test`, `Window`, `Help`) owning `actionId`, or `null` if unknown.
 */
export function getMenuCategoryForAction(actionId: string): string | null {
  return ACTION_TO_MENU_CATEGORY.get(String(actionId || '').trim()) ?? null;
}

/**
 * Pure helper returning the visible SystemMenu catalog for the current Studio screen
 * (`'start'` -> `StartPageSystemMenu.xml`, `'place'` -> `SystemMenu.xml`).
 */
export function getActiveSystemMenus(
  screen: 'start' | 'place',
): Readonly<Record<string, readonly string[]>> {
  return screen === 'start' ? STUDIO_0751_START_PAGE_MENUS : STUDIO_0751_SYSTEM_MENUS;
}

/**
 * Pure helper implementing Roblox Studio 0.751 `SystemMenu.xml` / `StartPageSystemMenu.xml`
 * `isEnabledIf` / `isVisibleIf` / simulation-state action gating.
 */
export function isSystemMenuActionEnabled(actionId: string, ctx: StudioMenuContext): boolean {
  const id = String(actionId || '').trim();
  if (!id) return false;
  if (ctx.screen === 'start') {
    return START_PAGE_ACTION_SET.has(id);
  }
  if (EDIT_ONLY_GRID_ACTIONS.has(id) && ctx.playState !== 'stopped') {
    return false;
  }
  if (PAUSE_ACTIONS.has(id)) {
    return ctx.playState === 'running';
  }
  if (RESUME_OR_STEP_ACTIONS.has(id)) {
    return ctx.playState === 'paused';
  }
  if (STOP_PLAY_ACTIONS.has(id)) {
    return ctx.playState !== 'stopped';
  }
  if (id === 'RELOADSCRIPT_ScriptingCmd') {
    return ctx.playState !== 'stopped';
  }
  if (id === 'undoAction' && typeof ctx.canUndo === 'boolean') {
    return ctx.canUndo;
  }
  if (id === 'redoAction' && typeof ctx.canRedo === 'boolean') {
    return ctx.canRedo;
  }
  if (SELECTION_REQUIRED_ACTIONS.has(id) && typeof ctx.selectionCount === 'number') {
    return ctx.selectionCount > 0;
  }
  if (SCRIPT_EDITOR_ACTIONS.has(id) && typeof ctx.hasActiveScript === 'boolean') {
    return ctx.hasActiveScript;
  }
  return true;
}

/**
 * Canonical Studio 0.751 keyboard shortcut table (combo -> actionId) grounded in
 * `SystemMenu.xml`, `studio-contextual-tabs.ts`, `studio-window-mgmt.ts`, and `studio-wasm-ui.ts`.
 */
export const STUDIO_0751_SHORTCUTS: Readonly<Record<string, string>> = Object.freeze({
  F5: 'simulationPlayAction',
  'Shift+F5': 'simulationResetAction',
  F8: 'simulationRunAction',
  F7: 'diffMenuNextChangeAction',
  'Shift+F7': 'diffMenuPrevChangeAction',
  F11: 'actionFullScreen',
  F: 'focusSelectionAction',
  'Ctrl+1': 'selectToolAction',
  'Ctrl+2': 'moveToolAction',
  'Ctrl+3': 'scaleToolAction',
  'Ctrl+4': 'rotateToolAction',
  'Ctrl+5': 'transformToolAction',
  'Ctrl+G': 'groupSelectionAction',
  'Ctrl+U': 'ungroupSelectionAction',
  'Ctrl+Alt+G': 'groupSelectionFolderAction',
  'Ctrl+Alt+V': 'pasteAtOriginalLocationAction',
  'Ctrl+Shift+Alt+V': 'pasteIntoAtOriginalLocationAction',
  'Ctrl+Alt+R': 'RELOADSCRIPT_ScriptingCmd',
  'Ctrl+D': 'duplicateSelectionAction',
  'Ctrl+A': 'selectAllAction',
  'Ctrl+Shift+A': 'clearSelectionAction',
  'Ctrl+R': 'rotateSelectionAction',
  'Ctrl+Shift+R': 'rotateSelectionCCWAction',
  'Ctrl+T': 'tiltSelectionAction',
  'Ctrl+Shift+T': 'tiltSelectionCCWAction',
  'Alt+F6': '__cycleFloatingNext',
  'Alt+Shift+F6': '__cycleFloatingPrev',
});

function normalizeShortcutChord(raw: string): string {
  const tokens = String(raw || '')
    .split('+')
    .map((t) => t.trim())
    .filter(Boolean);
  if (tokens.length === 0) return '';
  let hasCtrl = false;
  let hasShift = false;
  let hasAlt = false;
  let key = '';
  for (const t of tokens) {
    const low = t.toLowerCase();
    if (low === 'ctrl' || low === 'control' || low === 'cmd' || low === 'meta') hasCtrl = true;
    else if (low === 'shift') hasShift = true;
    else if (low === 'alt' || low === 'option') hasAlt = true;
    else key = t.length === 1 ? t.toUpperCase() : t.toLowerCase();
  }
  const out: string[] = [];
  if (hasCtrl) out.push('Ctrl');
  if (hasShift) out.push('Shift');
  if (hasAlt) out.push('Alt');
  if (key) out.push(key);
  return out.join('+');
}

/**
 * Pure helper to resolve a keyboard event into a canonical Studio 0.751 shortcut action.
 * Guards against IME composition and undefined `ev.key`.
 */
export function resolveStudio0751Shortcut(
  ev: StudioShortcutLike | null | undefined,
  customOverrides?: Readonly<Record<string, string>>,
): StudioShortcutResolution | null {
  if (!ev || ev.isComposing || typeof ev.key !== 'string' || !ev.key) return null;
  const keyNorm = ev.key.length === 1 ? ev.key.toUpperCase() : ev.key;
  const parts: string[] = [];
  if (ev.ctrlKey || ev.metaKey) parts.push('Ctrl');
  if (ev.shiftKey) parts.push('Shift');
  if (ev.altKey) parts.push('Alt');
  // Normalize Alt+Shift+F6 ordering to match STUDIO_0751_SHORTCUTS
  if (parts.length === 2 && parts[0] === 'Shift' && parts[1] === 'Alt') {
    parts[0] = 'Alt';
    parts[1] = 'Shift';
  }
  parts.push(keyNorm);
  const combo = parts.join('+');
  const comboNorm = normalizeShortcutChord(combo);

  // User-customized shortcuts (from WASM `customShortcuts`) take priority over built-ins.
  if (customOverrides && comboNorm) {
    for (const [actionId, chord] of Object.entries(customOverrides)) {
      if (typeof chord === 'string' && normalizeShortcutChord(chord) === comboNorm) {
        return { combo, actionId, kind: 'command' };
      }
    }
  }

  const mapped = STUDIO_0751_SHORTCUTS[combo];
  if (!mapped) return null;
  if (mapped === '__cycleFloatingNext') {
    return { combo, actionId: mapped, kind: 'cycle-float-next' };
  }
  if (mapped === '__cycleFloatingPrev') {
    return { combo, actionId: mapped, kind: 'cycle-float-prev' };
  }
  return { combo, actionId: mapped, kind: 'command' };
}

/** Window menu action ID -> StudioWindowManager panel ID mapping for dock focus wiring. */
export const DOCK_ACTION_TO_PANEL_ID: Readonly<Record<string, PanelId>> = Object.freeze({
  toggleObjectExplorerDockAction: 'explorer',
  togglePropertiesDockAction: 'properties',
  toggleOutputWindowDockAction: 'output',
  luaToolboxAction: 'toolbox',
  toggleTerrainToolsDockAction: 'terrain',
  breakpointsDockWidgetActionV2: 'debugger',
  callStackDockWidgetActionV2: 'debugger',
  watchDockWidgetActionV2: 'debugger',
  toggleAssetManagerDockAction: 'utility',
  toggleScriptAnalysisDockAction: 'utility',
  toggleDiagnosticsDockAction: 'utility',
  toggleFindReplaceAllWidgetAction: 'utility',
});

function getWasmBridge(): WasmBridgeShape | null {
  if (typeof window === 'undefined') return null;
  return (window as unknown as { __STUDIO_WASM__?: WasmBridgeShape }).__STUDIO_WASM__ ?? null;
}

function getLuauVmBridge(): LuauVmBridgeShape | null {
  if (typeof window === 'undefined') return null;
  return (window as unknown as { __luauVm?: LuauVmBridgeShape }).__luauVm ?? null;
}

function getFullWindowManager(): StudioWindowManager | null {
  return getWindowManager() as StudioWindowManager | null;
}

function emitWindowEvent(name: string, detail?: unknown): void {
  if (typeof window === 'undefined' || typeof CustomEvent === 'undefined') return;
  try {
    window.dispatchEvent(new CustomEvent(name, { detail }));
  } catch {
    // Ignore event dispatch failures in restricted environments.
  }
}

/**
 * Pure helper to resolve a WASM verb binding from an action ID or numeric verb ID (44..103).
 */
export function resolveWasmVerb(actionOrVerb: string | number): WasmVerbBinding | null {
  if (typeof actionOrVerb === 'number') {
    return STUDIO_NUMERIC_WASM_VERBS[actionOrVerb] ?? null;
  }
  const key = String(actionOrVerb || '').trim();
  if (!key) return null;
  if (Object.prototype.hasOwnProperty.call(STUDIO_WASM_VERB_MAP, key)) {
    return STUDIO_WASM_VERB_MAP[key];
  }
  const asNum = Number(key);
  if (Number.isInteger(asNum) && STUDIO_NUMERIC_WASM_VERBS[asNum]) {
    return STUDIO_NUMERIC_WASM_VERBS[asNum];
  }
  return null;
}

/**
 * Pure helper to compute the next contextual ribbon tab state given the previous state
 * and updated selection/script/diff context.
 */
export function computeNextContextualTabState(
  prev: StudioContextualTabSnapshot,
  ctx: StudioContextualTabContext,
  explicitTab?: StudioContextualTabId | null,
): StudioContextualTabSnapshot {
  const defs: StudioContextualTabDef[] = getActiveContextualTabs(ctx);
  const availableTabs = defs.map((d) => d.id);
  const selectedClassName = ctx.selectedClassName ?? null;
  const activeScriptTab =
    typeof ctx.activeScriptTab === 'string'
      ? ctx.activeScriptTab || null
      : ctx.activeScriptTab
        ? prev.activeScriptTab || 'Script'
        : null;
  const diffMode = Boolean(ctx.diffMode);

  let activeContextualTab = prev.activeContextualTab;
  if (explicitTab !== undefined) {
    if (explicitTab === null) {
      activeContextualTab = null;
    } else if (availableTabs.includes(explicitTab)) {
      activeContextualTab = explicitTab;
    } else {
      activeContextualTab = null;
    }
  } else {
    // Auto-switch when entering a new contextual mode or leaving an invalidated one
    if (diffMode && availableTabs.includes('diffMenu')) {
      activeContextualTab = 'diffMenu';
    } else if (activeScriptTab && !prev.activeScriptTab && availableTabs.includes('scriptMenu')) {
      activeContextualTab = 'scriptMenu';
    } else if (
      isGuiObjectClass(selectedClassName) &&
      !isGuiObjectClass(prev.selectedClassName) &&
      availableTabs.includes('UI')
    ) {
      activeContextualTab = 'UI';
    } else if (activeContextualTab && !availableTabs.includes(activeContextualTab)) {
      // Deterministic exit precedence: diffMenu -> scriptMenu -> UI -> base tab
      if (availableTabs.includes('diffMenu')) {
        activeContextualTab = 'diffMenu';
      } else if (availableTabs.includes('scriptMenu')) {
        activeContextualTab = 'scriptMenu';
      } else if (availableTabs.includes('UI')) {
        activeContextualTab = 'UI';
      } else {
        activeContextualTab = null;
      }
    }
  }

  return {
    availableTabs,
    activeContextualTab,
    activeBaseTab: prev.activeBaseTab || 'Home',
    selectedClassName,
    activeScriptTab,
    diffMode,
  };
}

export async function bootStudioIntegrator(): Promise<StudioIntegratorHandle> {
  // Tear down any prior integrator instance cleanly to prevent duplicate listeners/timers.
  if (typeof window !== 'undefined' && window.__STUDIO_INTEGRATOR__) {
    try {
      window.__STUDIO_INTEGRATOR__.destroy();
    } catch {
      // Ignore cleanup errors from stale handles.
    }
  }

  const runtime = createStudioRuntime();
  const wiredModules: string[] = [
    'api-headless',
    'wasm-verb-bridge',
    'contextual-tabs',
    'dock-focus',
    'play-lifecycle',
    'system-menu-0751',
  ];

  let destroyed = false;
  let wasmVerbsForwarded = 0;
  let playTransitions = 0;
  let lastEvalLuauSteps = 0;
  let batchDepth = 0;
  let pollTimer: ReturnType<typeof setTimeout> | null = null;
  let syncTimer: ReturnType<typeof setInterval> | null = null;
  const abortCtrl = typeof AbortController !== 'undefined' ? new AbortController() : null;

  // Contextual tab state
  let ctxTabState: StudioContextualTabSnapshot = {
    availableTabs: [],
    activeContextualTab: null,
    activeBaseTab: String(runtime.state.activeTab || 'Home'),
    selectedClassName: null,
    activeScriptTab: null,
    diffMode: false,
  };

  // Dock focus state
  let activeDockId: PanelId | null = null;
  let lastFocusedDockId: PanelId | null = null;

  // Play-Test lifecycle state
  let playState: 'stopped' | 'running' | 'paused' = 'stopped';
  let playMode: StudioPlayModeKind | null = null;
  let prePlayBaseTab: string | null = null;
  let prePlayContextualTab: StudioContextualTabId | null = null;
  let lastScreen: 'start' | 'place' = getWasmBridge()?.getState?.()?.screen === 0 ? 'start' : 'place';
  const playListeners = new Set<StudioPlayLifecycleListener>();

  // Initialize extended Studio 0.751 view/grid/focus fields on runtime.state
  runtime.state.showGrid ??= true;
  runtime.state.showWelds ??= false;
  runtime.state.showConstraintDetails ??= false;
  runtime.state.wireframeRendering ??= false;
  runtime.state.uiVisibility ??= true;
  runtime.state.gridMaterial ??= false;
  runtime.state.showBoundingBoxes ??= false;
  runtime.state.snapRotate ??= true;
  runtime.state.showPivotIndicator ??= false;
  runtime.state.constraintDrawOnTop ??= false;
  runtime.state.audioMuted ??= false;
  runtime.state.showViewSelector ??= true;
  runtime.state.constraintGizmoScale ??= 1;
  runtime.state.deviceEmulator ??= false;
  runtime.state.playerEmulator ??= false;
  runtime.state.showGlobalWind ??= false;
  runtime.state.activeContextualTab = null;
  runtime.state.activeDock = null;
  runtime.state.playMode = null;

  const applyLocalVerbState = (binding: WasmVerbBinding): void => {
    if (!binding.stateKey) return;
    if (binding.stateValue !== undefined) {
      runtime.state[binding.stateKey] = binding.stateValue;
    } else {
      runtime.state[binding.stateKey] = !Boolean(runtime.state[binding.stateKey]);
    }
  };

  const forwardWasmVerb = (actionOrVerb: string | number, arg?: string): boolean => {
    const binding = resolveWasmVerb(actionOrVerb);
    if (!binding) return false;
    const wasm = getWasmBridge();
    applyLocalVerbState(binding);
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(binding.kind, binding.id, arg ?? binding.arg ?? '');
      wasmVerbsForwarded += 1;
      runtime.syncFromWasm();
      emitWindowEvent('studio:wasm-verb-forwarded', {
        kind: binding.kind,
        id: binding.id,
        arg: arg ?? binding.arg ?? '',
        label: binding.label,
      });
      return true;
    }
    return false;
  };

  const forwardGizmoTool = (tool: StudioGizmoToolName | number): boolean => {
    let idx: number;
    let name: StudioGizmoToolName;
    if (typeof tool === 'number') {
      if (!Number.isInteger(tool) || tool < 0 || tool >= GIZMO_TOOL_INDEX_TO_NAME.length) {
        return false;
      }
      idx = tool;
      name = GIZMO_TOOL_INDEX_TO_NAME[idx];
    } else {
      const normalized = String(tool).toLowerCase() as StudioGizmoToolName;
      if (!Object.prototype.hasOwnProperty.call(GIZMO_TOOL_NAME_TO_INDEX, normalized)) {
        return false;
      }
      name = normalized;
      idx = GIZMO_TOOL_NAME_TO_INDEX[name];
    }

    runtime.state.gizmoTool = name;
    const wasm = getWasmBridge();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(25, idx, '');
      wasmVerbsForwarded += 1;
      runtime.syncFromWasm();
      emitWindowEvent('studio:gizmo-tool-changed', { tool: name, index: idx });
      return true;
    }
    emitWindowEvent('studio:gizmo-tool-changed', { tool: name, index: idx });
    return false;
  };

  const applyColorToSelection = (r: number, g: number, b: number): boolean => {
    const clamp255 = (v: number): number =>
      Math.max(0, Math.min(255, Math.round(Number.isFinite(v) ? v : 0)));
    const cr = clamp255(r);
    const cg = clamp255(g);
    const cb = clamp255(b);
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(17, 0, `${cr},${cg},${cb}`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:selection-color-applied', { r: cr, g: cg, b: cb });
    return true;
  };

  const applyMaterialToSelection = (material: string): boolean => {
    const mat = String(material || '').trim();
    if (!mat) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(18, 0, mat);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:selection-material-applied', { material: mat });
    return true;
  };

  const applyBrickColorToSelection = (brickColorName: string): boolean => {
    const name = String(brickColorName || '').replace(/[\r\n]/g, '').trim();
    if (!name) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(19, 0, `BrickColor=${name}`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:selection-brickcolor-applied', { brickColor: name });
    return true;
  };

  const setPropertyOnSelection = (
    property: string,
    value: string | number | boolean,
  ): boolean => {
    const prop = String(property || '').trim();
    if (!prop || /[=\r\n]/.test(prop)) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const serialized =
      typeof value === 'boolean' ? (value ? '1' : '0') : String(value);
    wasm.dispatchEvent(19, 0, `${prop}=${serialized}`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:selection-property-applied', {
      property: prop,
      value: serialized,
    });
    return true;
  };

  const reparentSelection = (newParentId: number): boolean => {
    if (!Number.isInteger(newParentId) || newParentId < 1) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(19, 0, `parent=${newParentId}`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:selection-reparented', { parentId: newParentId });
    return true;
  };

  const addTag = (tag: string, instanceId?: number): boolean => {
    const clean = String(tag || '').replace(/[,\r\n]/g, '').trim();
    if (!clean) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const targetId =
      typeof instanceId === 'number' && Number.isInteger(instanceId) && instanceId > 0
        ? instanceId
        : 0;
    wasm.dispatchEvent(19, targetId, `addTag=${clean}`);
    wasmVerbsForwarded += 1;
    if (targetId > 0) {
      runtime.tagEditor?.addTag?.(targetId, clean);
    } else {
      const selIds = wasm.getState?.()?.selectedIds;
      if (Array.isArray(selIds)) {
        for (const id of selIds) runtime.tagEditor?.addTag?.(id, clean);
      }
    }
    runtime.syncFromWasm();
    emitWindowEvent('studio:tag-changed', { action: 'add', tag: clean, instanceId: targetId });
    return true;
  };

  const removeTag = (tag: string, instanceId?: number): boolean => {
    const clean = String(tag || '').replace(/[,\r\n]/g, '').trim();
    if (!clean) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const targetId =
      typeof instanceId === 'number' && Number.isInteger(instanceId) && instanceId > 0
        ? instanceId
        : 0;
    wasm.dispatchEvent(19, targetId, `removeTag=${clean}`);
    wasmVerbsForwarded += 1;
    if (targetId > 0) {
      runtime.tagEditor?.removeTag?.(targetId, clean);
    } else {
      const selIds = wasm.getState?.()?.selectedIds;
      if (Array.isArray(selIds)) {
        for (const id of selIds) runtime.tagEditor?.removeTag?.(id, clean);
      }
    }
    runtime.syncFromWasm();
    emitWindowEvent('studio:tag-changed', { action: 'remove', tag: clean, instanceId: targetId });
    return true;
  };

  const clearTags = (instanceId?: number): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const targetId =
      typeof instanceId === 'number' && Number.isInteger(instanceId) && instanceId > 0
        ? instanceId
        : 0;
    wasm.dispatchEvent(19, targetId, 'clearTags=1');
    wasmVerbsForwarded += 1;
    const syncOne = (id: number): void => {
      const existing = runtime.tagEditor?.getTags?.(id) ?? [];
      for (const t of existing) runtime.tagEditor?.removeTag?.(id, t);
    };
    if (targetId > 0) {
      syncOne(targetId);
    } else {
      const selIds = wasm.getState?.()?.selectedIds;
      if (Array.isArray(selIds)) {
        for (const id of selIds) syncOne(id);
      }
    }
    runtime.syncFromWasm();
    emitWindowEvent('studio:tag-changed', { action: 'clear', tag: '', instanceId: targetId });
    return true;
  };

  const getTags = (instanceId?: number): string[] => {
    const st = getWasmBridge()?.getState?.();
    const targetId =
      typeof instanceId === 'number' && Number.isInteger(instanceId) && instanceId > 0
        ? instanceId
        : Number(st?.selectedId ?? 0);
    if (targetId <= 0) return [];
    const part = st?.parts?.find((p) => p.id === targetId);
    if (part && Array.isArray(part.tags)) {
      return part.tags.slice();
    }
    return runtime.tagEditor?.getTags?.(targetId) ?? [];
  };

  const hasTag = (tag: string, instanceId?: number): boolean => {
    const clean = String(tag || '').trim();
    if (!clean) return false;
    return getTags(instanceId).includes(clean);
  };

  const renameSelection = (newName: string): boolean => {
    const clean = String(newName || '').replace(/[\r\n]/g, '').trim();
    if (!clean) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(16, 0, clean);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:selection-renamed', { name: clean });
    return true;
  };

  const selectInstances = (ids: readonly number[]): boolean => {
    const valid = ids.filter((id) => Number.isInteger(id) && id > 0);
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    if (valid.length === 0) {
      wasm.dispatchEvent(10, 0, '');
    } else {
      wasm.dispatchEvent(10, valid[0], valid.length > 1 ? valid.join(',') : '');
    }
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    syncContextualTabs();
    emitWindowEvent('studio:selection-changed', { ids: valid });
    return true;
  };

  const toggleDockVisibility = (panelId: PanelId): boolean => {
    const pid = String(panelId || '').trim();
    if (!pid) return false;
    const verbMap: Record<string, number> = {
      explorer: 20,
      properties: 21,
      output: 22,
      commandBar: 23,
    };
    const wasm = getWasmBridge();
    if (Object.prototype.hasOwnProperty.call(verbMap, pid) && wasm?.dispatchEvent) {
      wasm.dispatchEvent(9, verbMap[pid], '');
      wasmVerbsForwarded += 1;
      runtime.syncFromWasm();
      emitWindowEvent('studio:dock-visibility-toggled', { panelId: pid });
      return true;
    }
    const wm = getFullWindowManager();
    if (wm?.closePanel && typeof document !== 'undefined') {
      const el = document.querySelector<HTMLElement>(`[data-panel-id="${pid}"]`);
      if (el && !el.hasAttribute('hidden')) {
        wm.closePanel(pid);
        emitWindowEvent('studio:dock-visibility-toggled', { panelId: pid, visible: false });
        return true;
      }
    }
    return focusDock(pid);
  };

  const openModal = (modalName: string): boolean => {
    const name = String(modalName || '').trim();
    if (!name) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(14, 0, name);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:modal-opened', { modal: name });
    return true;
  };

  const closeModal = (): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(14, 0, '');
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:modal-closed', {});
    return true;
  };

  const clearOutput = (): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(9, 69, '');
    wasmVerbsForwarded += 1;
    runtime.clearLogs?.();
    runtime.syncFromWasm();
    emitWindowEvent('studio:output-cleared', {});
    return true;
  };

  const focusSelection = (): boolean => {
    const ctx = buildMenuContext();
    if (ctx.screen !== 'place' || (ctx.selectionCount ?? 0) === 0) return false;
    return forwardWasmVerb(75);
  };

  const resetCamera = (): boolean => {
    const ctx = buildMenuContext();
    if (ctx.screen !== 'place') return false;
    return forwardWasmVerb(76);
  };

  const openContextMenu = (target: 'explorer' | 'viewport', x: number, y: number): boolean => {
    if (target !== 'explorer' && target !== 'viewport') return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const cx = Math.max(0, Math.round(Number.isFinite(x) ? x : 0));
    const cy = Math.max(0, Math.round(Number.isFinite(y) ? y : 0));
    wasm.dispatchEvent(15, 0, `${target}:${cx},${cy}`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:context-menu-opened', { target, x: cx, y: cy });
    return true;
  };

  const closeContextMenu = (): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(15, 0, '');
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:context-menu-closed', {});
    return true;
  };

  const openTemplate = (index: number): boolean => {
    if (!Number.isInteger(index) || index < 0 || index > 15) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(5, index, '');
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    syncScreenFromWasm();
    emitWindowEvent('studio:template-opened', { index });
    return true;
  };

  const closePlace = (): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    if (playState !== 'stopped') {
      emitPlayLifecycle('stop', 'stopped', null, 'integrator');
      prePlayBaseTab = null;
      prePlayContextualTab = null;
    }
    wasm.dispatchEvent(7, 0, '');
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    syncScreenFromWasm();
    emitWindowEvent('studio:place-closed', {});
    return true;
  };

  const setSearchFilter = (query: string): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const clean = String(query ?? '').replace(/[\r\n]+/g, ' ');
    wasm.dispatchEvent(13, 0, clean);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:search-filter-changed', { query: clean });
    return true;
  };

  const closeAllPopups = (): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(1, 0, '0');
    wasm.dispatchEvent(2, 0, '0');
    wasm.dispatchEvent(15, 0, '');
    wasmVerbsForwarded += 3;
    runtime.syncFromWasm();
    emitWindowEvent('studio:popups-closed', {});
    return true;
  };

  const insertClass = (className: string, parentId = 0): boolean => {
    const cls = String(className || '').trim();
    if (!cls) return false;
    const pid = Number.isInteger(parentId) && parentId >= 0 ? parentId : 0;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(24, pid, cls);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:class-inserted', { className: cls, parentId: pid });
    return true;
  };

  const runCommandBar = (code: string): boolean => {
    const trimmed = String(code || '').trim();
    if (!trimmed) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(11, 0, trimmed);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:command-bar-executed', { code: trimmed });
    return true;
  };

  const appendOutput = (message: string): boolean => {
    const text = String(message ?? '').replace(/[\r\n]+/g, ' ').trim();
    if (!text) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(27, 0, text);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    return true;
  };

  const setStudioSetting = (key: string, value: string | number | boolean): boolean => {
    const k = String(key || '').trim();
    if (!k || /[=\r\n]/.test(k)) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const serialized = typeof value === 'boolean' ? (value ? 'true' : 'false') : String(value);
    wasm.dispatchEvent(22, 0, `${k}=${serialized}`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    syncSettingsFromWasm();
    emitWindowEvent('studio:studio-setting-changed', { key: k, value: serialized });
    return true;
  };

  const setGameSetting = (key: string, value: string | number | boolean): boolean => {
    const k = String(key || '').trim();
    if (!k || /[=\r\n]/.test(k)) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const serialized = typeof value === 'boolean' ? (value ? 'true' : 'false') : String(value);
    wasm.dispatchEvent(23, 0, `${k}=${serialized}`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:game-setting-changed', { key: k, value: serialized });
    return true;
  };

  const getCustomShortcuts = (): Record<string, string> => {
    const raw = getWasmBridge()?.getState?.()?.customShortcuts;
    return raw && typeof raw === 'object' ? { ...raw } : {};
  };

  const setCustomShortcut = (actionId: string, chord: string): boolean => {
    const act = String(actionId || '').trim();
    const key = String(chord || '').trim();
    if (!act || !key || /[=\r\n]/.test(act) || /[\r\n]/.test(key)) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(22, 0, `shortcut:${act}=${key}`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio-shortcuts-changed', { actionId: act, chord: key });
    return true;
  };

  const removeCustomShortcut = (actionId: string): boolean => {
    const act = String(actionId || '').trim();
    if (!act || /[=\r\n]/.test(act)) return false;
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(22, 0, `shortcut:${act}=`);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio-shortcuts-changed', { actionId: act, chord: '' });
    return true;
  };

  const resetAllCustomShortcuts = (): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    wasm.dispatchEvent(22, 0, 'shortcut:reset_all=1');
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio-shortcuts-changed', { resetAll: true });
    return true;
  };

  const markPlaceSaved = (title?: string): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent) return false;
    const resolvedTitle = String(
      title ?? wasm.getState?.()?.placeTitle ?? 'Baseplate',
    ).trim();
    wasm.dispatchEvent(26, 0, resolvedTitle);
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    emitWindowEvent('studio:place-saved', { title: resolvedTitle });
    return true;
  };

  const runBatchTransaction = <T>(fn: () => T): T => {
    const wasm = getWasmBridge();
    const isOuter = batchDepth === 0;
    batchDepth += 1;
    if (isOuter && wasm?.dispatchEvent) {
      wasm.dispatchEvent(28, 1, '');
      wasmVerbsForwarded += 1;
    }
    try {
      return fn();
    } finally {
      batchDepth = Math.max(0, batchDepth - 1);
      if (isOuter && wasm?.dispatchEvent) {
        wasm.dispatchEvent(28, 0, '');
        wasmVerbsForwarded += 1;
        runtime.syncFromWasm();
      }
    }
  };

  const getClassInfo = (className: string): Record<string, unknown> | null => {
    if (typeof window === 'undefined' || !className) return null;
    const api = (window as unknown as {
      __studioApi?: { getClass?: (name: string) => Record<string, unknown> | null | undefined };
    }).__studioApi;
    return api?.getClass?.(className) ?? null;
  };

  const isSubclassOf = (className: string, ancestorName: string): boolean => {
    const target = String(ancestorName || '').trim();
    let cur = String(className || '').trim();
    if (!cur || !target) return false;
    if (cur === target) return true;
    const seen = new Set<string>();
    for (let depth = 0; depth < 32 && cur && !seen.has(cur); depth++) {
      seen.add(cur);
      const info = getClassInfo(cur);
      const sup = typeof info?.superclass === 'string' ? info.superclass : '';
      if (!sup) return false;
      if (sup === target) return true;
      cur = sup;
    }
    return false;
  };

  const getEnumItems = (enumName: string): Array<{ name: string; value: number }> => {
    if (typeof window === 'undefined' || !enumName) return [];
    const api = (window as unknown as {
      __studioApi?: {
        getEnum?: (name: string) => { items?: Array<{ name: string; value: number }> } | null | undefined;
      };
    }).__studioApi;
    const entry = api?.getEnum?.(enumName);
    return Array.isArray(entry?.items) ? entry.items.slice() : [];
  };

  const syncContextualTabDom = (
    next: StudioContextualTabSnapshot,
    prevTab: StudioContextualTabId | null,
  ): void => {
    if (typeof document === 'undefined') return;
    if (next.activeContextualTab) {
      const btn = document.querySelector<HTMLButtonElement>(
        `[data-contextual-tab-id="${next.activeContextualTab}"]`,
      );
      if (btn && !btn.classList.contains('is-active')) {
        btn.click();
      }
    } else if (prevTab !== null && next.activeBaseTab) {
      const baseBtn = document.querySelector<HTMLButtonElement>(
        `[data-ng-tab="${next.activeBaseTab}"]`,
      );
      if (baseBtn && !baseBtn.classList.contains('is-active')) {
        baseBtn.click();
      }
    }
  };

  const isGuiFamilyClass = (className: string | null | undefined): boolean => {
    if (!className) return false;
    return (
      isGuiObjectClass(className) ||
      isSubclassOf(className, 'GuiBase2d') ||
      isSubclassOf(className, 'UIComponent')
    );
  };

  const inferContextFromState = (
    override?: Partial<StudioContextualTabContext>,
  ): StudioContextualTabContext => {
    let selectedClassName: string | null = override?.selectedClassName ?? null;
    if (selectedClassName === null && override?.selectedClassName === undefined) {
      const wasmState = getWasmBridge()?.getState?.();
      const candidateIds: number[] = [];
      if (Array.isArray(wasmState?.selectedIds) && wasmState.selectedIds.length > 0) {
        for (const id of wasmState.selectedIds) {
          if (typeof id === 'number' && id > 0) candidateIds.push(id);
        }
      } else {
        const selId = Number(wasmState?.selectedId ?? runtime.state.selectedId ?? 0);
        if (selId > 0) candidateIds.push(selId);
      }

      const candidateClasses: string[] = [];
      for (const id of candidateIds) {
        const hitPart = wasmState?.parts?.find((p) => p.id === id);
        const hitNode = hitPart ?? wasmState?.explorer?.find((n) => n.id === id);
        if (hitNode?.className) {
          candidateClasses.push(hitNode.className);
        }
      }
      if (candidateClasses.length === 0) {
        const sel = runtime.getSelection?.();
        if (Array.isArray(sel)) {
          for (const item of sel) {
            if (item?.className) candidateClasses.push(item.className);
          }
        }
      }
      if (candidateClasses.length > 0) {
        // Prefer any GuiBase2d/UIComponent class in a multi-selection so UI contextual tab surfaces
        const guiMatch = candidateClasses.find((cls) => isGuiFamilyClass(cls));
        selectedClassName = guiMatch ? (isGuiObjectClass(guiMatch) ? guiMatch : 'GuiObject') : candidateClasses[0];
      }
    } else if (selectedClassName && !isGuiObjectClass(selectedClassName) && isGuiFamilyClass(selectedClassName)) {
      selectedClassName = 'GuiObject';
    }

    let activeScriptTab: string | boolean | null =
      override?.activeScriptTab !== undefined
        ? override.activeScriptTab
        : String(runtime.state.activeScriptPath || '') || null;

    if (!activeScriptTab && typeof document !== 'undefined') {
      const activeDoc = document.querySelector<HTMLElement>(
        '.st-doc-tab.is-active[data-doc-tab]:not([data-doc-tab="place"])',
      );
      if (activeDoc?.dataset.docTab) {
        activeScriptTab = activeDoc.dataset.docTab;
      }
    }

    const diffMode =
      override?.diffMode !== undefined ? Boolean(override.diffMode) : Boolean(runtime.state.diffMode);

    return { selectedClassName, activeScriptTab, diffMode };
  };

  const syncContextualTabs = (
    override?: Partial<StudioContextualTabContext>,
  ): StudioContextualTabSnapshot => {
    const baseTab = String(runtime.state.activeTab || ctxTabState.activeBaseTab || 'Home');
    if (baseTab !== 'UI' && baseTab !== 'Script' && baseTab !== 'Diff') {
      ctxTabState = { ...ctxTabState, activeBaseTab: baseTab };
    }
    const ctx = inferContextFromState(override);
    const next = computeNextContextualTabState(ctxTabState, ctx);
    const changed =
      next.activeContextualTab !== ctxTabState.activeContextualTab ||
      next.availableTabs.join(',') !== ctxTabState.availableTabs.join(',') ||
      next.selectedClassName !== ctxTabState.selectedClassName ||
      next.activeScriptTab !== ctxTabState.activeScriptTab ||
      next.diffMode !== ctxTabState.diffMode;

    const prevTab = ctxTabState.activeContextualTab;
    ctxTabState = next;
    runtime.state.activeContextualTab = next.activeContextualTab;
    runtime.state.availableContextualTabs = next.availableTabs.slice();
    if (changed) {
      syncContextualTabDom(next, prevTab);
      emitWindowEvent('studio:contextual-tab-changed', { ...next });
    }
    return { ...ctxTabState, availableTabs: ctxTabState.availableTabs.slice() };
  };

  const selectContextualTab = (
    tabId: StudioContextualTabId | null,
  ): StudioContextualTabSnapshot => {
    const ctx = inferContextFromState();
    const prevTab = ctxTabState.activeContextualTab;
    const next = computeNextContextualTabState(ctxTabState, ctx, tabId);
    const changed = next.activeContextualTab !== prevTab;
    ctxTabState = next;
    runtime.state.activeContextualTab = next.activeContextualTab;
    runtime.state.availableContextualTabs = next.availableTabs.slice();
    if (changed) {
      syncContextualTabDom(next, prevTab);
      emitWindowEvent('studio:contextual-tab-changed', { ...next });
    }
    return { ...ctxTabState, availableTabs: ctxTabState.availableTabs.slice() };
  };

  const focusDock = (panelId: PanelId): boolean => {
    if (!panelId) return false;
    const wm = getFullWindowManager();
    let handled = false;
    if (wm) {
      try {
        const layout = wm.getLayout?.();
        const ps = layout?.panels?.[panelId];
        if (ps?.collapsed) {
          wm.setPanelCollapsed?.(panelId, false);
        }
        if (ps?.autoHide) {
          wm.setPanelAutoHide?.(panelId, false);
        }
        if (ps?.zone === 'float') {
          wm.bringToFront?.(panelId);
        }
        handled = true;
      } catch {
        // Ignore partial WM implementations.
      }
    }

    if (typeof document !== 'undefined') {
      const el =
        document.querySelector<HTMLElement>(`[data-panel-id="${panelId}"]`) ??
        document.getElementById(`st-dock-${panelId}`);
      if (el) {
        if (el.hasAttribute('hidden')) {
          el.removeAttribute('hidden');
        }
        if (!el.hasAttribute('tabindex')) {
          el.setAttribute('tabindex', '-1');
        }
        try {
          el.focus({ preventScroll: true });
        } catch {
          // Ignore focus errors in detached nodes.
        }
        handled = true;
      }
    }

    if (handled) {
      const prevDock = activeDockId;
      activeDockId = panelId;
      lastFocusedDockId = panelId;
      runtime.state.activeDock = panelId;
      if (prevDock !== panelId) {
        emitWindowEvent('studio:dock-focus-changed', {
          panelId,
          prevPanelId: prevDock,
        });
      }
    }
    return handled;
  };

  const popoutDock = (panelId: PanelId, rect?: Partial<FloatRect>): boolean => {
    const wm = getFullWindowManager();
    if (!wm?.floatPanel) return false;
    wm.floatPanel(panelId, rect);
    wm.bringToFront?.(panelId);
    focusDock(panelId);
    emitWindowEvent('studio:dock-popout', { panelId, rect: rect ?? null });
    return true;
  };

  const dockPanel = (
    panelId: PanelId,
    zone: Exclude<DockZone, 'float'>,
    insertIndex?: number,
  ): boolean => {
    const wm = getFullWindowManager();
    if (!wm?.dockPanel) return false;
    wm.dockPanel(panelId, zone, insertIndex);
    focusDock(panelId);
    emitWindowEvent('studio:dock-docked', { panelId, zone, insertIndex });
    return true;
  };

  const tabPanelInto = (panelId: PanelId, targetPanelId: PanelId): boolean => {
    if (!panelId || !targetPanelId || panelId === targetPanelId) return false;
    const wm = getFullWindowManager();
    if (!wm?.tabPanelInto) return false;
    wm.tabPanelInto(panelId, targetPanelId);
    focusDock(panelId);
    emitWindowEvent('studio:dock-tabbed', { panelId, targetPanelId });
    return true;
  };

  const togglePanelAutoHide = (panelId: PanelId): boolean => {
    if (!panelId) return false;
    const wm = getFullWindowManager();
    if (!wm?.togglePanelAutoHide) return false;
    wm.togglePanelAutoHide(panelId);
    emitWindowEvent('studio:dock-autohide-toggled', { panelId });
    return true;
  };

  const setRibbonMinimized = (minimized: boolean): boolean => {
    const wm = getFullWindowManager();
    if (!wm?.setRibbonMinimized) return false;
    wm.setRibbonMinimized(Boolean(minimized));
    runtime.state.ribbonMinimized = Boolean(minimized);
    emitWindowEvent('studio:ribbon-minimized-changed', { minimized: Boolean(minimized) });
    return true;
  };

  const setQabBelowRibbon = (below: boolean): boolean => {
    const wm = getFullWindowManager();
    if (!wm?.setQabBelowRibbon) return false;
    wm.setQabBelowRibbon(Boolean(below));
    runtime.state.qabBelowRibbon = Boolean(below);
    emitWindowEvent('studio:qab-position-changed', { below: Boolean(below) });
    return true;
  };

  const cycleFloatingPanels = (reverse = false): PanelId | null => {
    const wm = getFullWindowManager();
    if (!wm?.cycleFloatingPanels) return null;
    const focused = wm.cycleFloatingPanels(reverse);
    if (focused) {
      activeDockId = focused;
      lastFocusedDockId = focused;
      runtime.state.activeDock = focused;
      emitWindowEvent('studio:dock-focus-changed', { panelId: focused, cycled: true });
    }
    return focused;
  };

  const applyLayoutPreset = (preset: DockLayoutPreset): boolean => {
    const wm = getFullWindowManager();
    if (!wm?.applyLayoutPreset) return false;
    wm.applyLayoutPreset(preset);
    emitWindowEvent('studio:layout-preset-applied', { preset });
    return true;
  };

  const toggleMaximizeViewport = (): boolean => {
    const wm = getFullWindowManager();
    if (!wm?.toggleMaximizeViewport) return false;
    const maximized = wm.toggleMaximizeViewport();
    emitWindowEvent('studio:viewport-maximized-changed', { maximized });
    return maximized;
  };

  const resetLayout = (): boolean => {
    const wm = getFullWindowManager();
    if (!wm?.resetLayout) return false;
    wm.resetLayout();
    emitWindowEvent('studio:layout-reset');
    return true;
  };

  const saveCustomLayout = (name: string): boolean => {
    const wm = getFullWindowManager();
    const trimmed = String(name || '').trim();
    if (!trimmed || !wm?.saveCustomLayout) return false;
    wm.saveCustomLayout(trimmed);
    return true;
  };

  const loadCustomLayout = (name: string): boolean => {
    const wm = getFullWindowManager();
    const trimmed = String(name || '').trim();
    if (!trimmed || !wm?.loadCustomLayout) return false;
    return wm.loadCustomLayout(trimmed);
  };

  const deleteCustomLayout = (name: string): boolean => {
    const wm = getFullWindowManager();
    const trimmed = String(name || '').trim();
    if (!trimmed || !wm?.deleteCustomLayout) return false;
    return wm.deleteCustomLayout(trimmed);
  };

  const listCustomLayouts = (): string[] => {
    const wm = getFullWindowManager();
    return wm?.listCustomLayouts ? wm.listCustomLayouts() : [];
  };

  const RIBBON_TAB_TO_WASM_IDX: Readonly<Record<string, number>> = {
    Home: 0,
    Model: 1,
    Avatar: 2,
    Test: 3,
    View: 4,
    UI: 4,
    Script: 4,
    Plugins: 5,
  };

  const setTheme = (theme: 'light' | 'dark'): boolean => {
    if (theme !== 'light' && theme !== 'dark') return false;
    runtime.state.theme = theme;
    if (typeof document !== 'undefined' && document.documentElement) {
      document.documentElement.dataset.studioTheme = theme;
      document.documentElement.style.colorScheme = theme;
    }
    const wasm = getWasmBridge();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(12, theme === 'dark' ? 1 : 0, theme);
      wasmVerbsForwarded += 1;
      runtime.syncFromWasm();
    }
    emitWindowEvent('studio:theme-changed', { theme });
    return true;
  };

  const setRibbonTab = (tab: string): boolean => {
    const name = String(tab || '').trim();
    if (!name || !Object.prototype.hasOwnProperty.call(RIBBON_TAB_TO_WASM_IDX, name)) {
      return false;
    }
    const idx = RIBBON_TAB_TO_WASM_IDX[name];
    runtime.state.activeTab = name;
    if (name !== 'UI' && name !== 'Script') {
      ctxTabState = { ...ctxTabState, activeBaseTab: name, activeContextualTab: null };
      runtime.state.activeContextualTab = null;
    }
    const wasm = getWasmBridge();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(8, idx, name);
      wasmVerbsForwarded += 1;
      runtime.syncFromWasm();
    }
    emitWindowEvent('studio:ribbon-tab-changed', { tab: name, index: idx });
    return true;
  };

  const isDirty = (): boolean => Boolean(getWasmBridge()?.getState?.()?.dirty);

  const getPlaceTitle = (): string =>
    String(getWasmBridge()?.getState?.()?.placeTitle || 'Baseplate');

  const canUndo = (): boolean => Boolean(getWasmBridge()?.getState?.()?.canUndo);

  const canRedo = (): boolean => Boolean(getWasmBridge()?.getState?.()?.canRedo);

  const getUndoCount = (): number => {
    const n = getWasmBridge()?.getState?.()?.undoCount;
    return typeof n === 'number' && Number.isFinite(n) && n >= 0 ? Math.floor(n) : 0;
  };

  const getRedoCount = (): number => {
    const n = getWasmBridge()?.getState?.()?.redoCount;
    return typeof n === 'number' && Number.isFinite(n) && n >= 0 ? Math.floor(n) : 0;
  };

  const undo = (): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent || !canUndo()) return false;
    wasm.dispatchEvent(20, 0, '');
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    syncContextualTabs();
    emitWindowEvent('studio:history-changed', { action: 'undo' });
    return true;
  };

  const redo = (): boolean => {
    const wasm = getWasmBridge();
    if (!wasm?.dispatchEvent || !canRedo()) return false;
    wasm.dispatchEvent(21, 0, '');
    wasmVerbsForwarded += 1;
    runtime.syncFromWasm();
    syncContextualTabs();
    emitWindowEvent('studio:history-changed', { action: 'redo' });
    return true;
  };

  const getWasmStateSnapshot = (): Readonly<Record<string, unknown>> | null => {
    const st = getWasmBridge()?.getState?.();
    if (!st || typeof st !== 'object') return null;
    return Object.freeze({ ...st });
  };

  const emitPlayLifecycle = (
    phase: StudioPlayPhase,
    nextState: 'stopped' | 'running' | 'paused',
    nextMode: StudioPlayModeKind | null,
    source: StudioPlayLifecycleEvent['source'],
  ): void => {
    const prevPlayState = playState;
    const prevMode = playMode;
    playState = nextState;
    playMode = nextMode;
    playTransitions += 1;
    runtime.state.playState = nextState;
    runtime.state.playMode = nextMode;

    const wm = getFullWindowManager();
    if (wm?.setLayoutMode) {
      if (phase === 'start') {
        const targetLayoutMode: LayoutMode =
          nextMode === 'run' || nextMode === 'server' ? 'pserv' : 'play';
        try {
          wm.setLayoutMode(targetLayoutMode);
        } catch {
          // Ignore layout switch errors.
        }
      } else if (phase === 'stop') {
        try {
          wm.setLayoutMode('edit');
        } catch {
          // Ignore layout switch errors.
        }
      }
    }

    const ev: StudioPlayLifecycleEvent = {
      phase,
      mode: nextMode,
      prevMode,
      playState: nextState,
      prevPlayState,
      source,
      timestamp: Date.now(),
    };
    for (const listener of playListeners) {
      try {
        listener(ev);
      } catch (err) {
        runtime.log('warning', `Play lifecycle listener error: ${String(err)}`, 'Integrator');
      }
    }
    emitWindowEvent('studio:play-lifecycle', ev);
  };

  const startPlay = (mode: StudioPlayModeKind = 'play'): boolean => {
    const wasm = getWasmBridge();
    if (wasm?.getState?.()?.screen === 0) return false;
    if (playState === 'running' && playMode === mode) return true;
    if (playState === 'paused') {
      return resumePlay();
    }
    if (playState === 'stopped') {
      prePlayBaseTab = ctxTabState.activeBaseTab;
      prePlayContextualTab = ctxTabState.activeContextualTab;
    }
    if (wasm?.launchPlayMode && (mode === 'play' || mode === 'playHere' || mode === 'run')) {
      wasm.launchPlayMode(mode);
    } else if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(9, 24, mode);
      wasmVerbsForwarded += 1;
    }
    emitPlayLifecycle('start', 'running', mode, 'integrator');
    return true;
  };

  const pausePlay = (): boolean => {
    if (playState !== 'running') return false;
    const wasm = getWasmBridge();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(9, 40, '');
      wasmVerbsForwarded += 1;
    }
    emitPlayLifecycle('pause', 'paused', playMode ?? 'play', 'integrator');
    return true;
  };

  const resumePlay = (): boolean => {
    if (playState !== 'paused') return false;
    const wasm = getWasmBridge();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(9, 41, '');
      wasmVerbsForwarded += 1;
    }
    emitPlayLifecycle('resume', 'running', playMode ?? 'play', 'integrator');
    return true;
  };

  const stepForward = (): boolean => {
    if (playState !== 'paused') return false;
    emitPlayLifecycle('step', 'paused', playMode ?? 'play', 'integrator');
    return true;
  };

  const reloadActiveScript = (sourceOverride?: string): boolean => {
    const vm = getLuauVmBridge();
    const activePath = String(runtime.state.activeScriptPath || ctxTabState.activeScriptTab || '');
    const source =
      typeof sourceOverride === 'string'
        ? sourceOverride
        : (() => {
            const scripts = runtime.getScripts?.() ?? [];
            const hit = scripts.find((s) => s.path === activePath || s.name === activePath);
            return hit?.source ?? '';
          })();
    if (!vm?.evalSource || !source) {
      return false;
    }
    try {
      const res = vm.evalSource(source) as { ok?: boolean; steps?: number; error?: string } | null;
      if (typeof res?.steps === 'number') {
        lastEvalLuauSteps = Math.max(lastEvalLuauSteps, res.steps);
        runtime.state.luauVmSteps = lastEvalLuauSteps;
      }
      if (typeof res?.ok === 'boolean') {
        runtime.state.luauVmOk = res.ok;
      }
      runtime.log(
        res?.ok === false ? 'error' : 'info',
        res?.ok === false
          ? `Reload Script failed: ${String(res.error || 'unknown error')}`
          : `Reloaded script ${activePath || '(active)'}`,
        'Integrator',
      );
      emitWindowEvent('studio:script-reloaded', {
        path: activePath,
        ok: res?.ok !== false,
        steps: res?.steps ?? 0,
      });
      return res?.ok !== false;
    } catch (err) {
      runtime.log('error', `Reload Script error: ${String(err)}`, 'Integrator');
      return false;
    }
  };

  const buildMenuContext = (): StudioMenuContext => {
    const st = getWasmBridge()?.getState?.();
    const screen: 'start' | 'place' = st?.screen === 0 ? 'start' : 'place';
    const selCount =
      Array.isArray(st?.selectedIds) && st.selectedIds.length > 0
        ? st.selectedIds.length
        : st?.selectedId
          ? 1
          : Number(runtime.state.selectionCount ?? 0);
    return {
      screen,
      playState,
      selectionCount: selCount,
      canUndo: typeof st?.canUndo === 'boolean' ? st.canUndo : undefined,
      canRedo: typeof st?.canRedo === 'boolean' ? st.canRedo : undefined,
      hasActiveScript: Boolean(ctxTabState.activeScriptTab || runtime.state.activeScriptPath),
    };
  };

  const getMenuAvailability = (): StudioMenuAvailability => {
    const ctx = buildMenuContext();
    const activeCatalog = getActiveSystemMenus(ctx.screen);
    const visibleSet = new Set(Object.values(activeCatalog).flat());
    const actions: Record<string, { visible: boolean; enabled: boolean }> = {};
    for (const actionList of Object.values(STUDIO_0751_SYSTEM_MENUS)) {
      for (const id of actionList) {
        const visible = visibleSet.has(id);
        actions[id] = {
          visible,
          enabled: visible && isSystemMenuActionEnabled(id, ctx),
        };
      }
    }
    return {
      screen: ctx.screen,
      visibleMenus: Object.keys(activeCatalog),
      actions,
    };
  };

  const stopPlay = (): boolean => {
    if (playState === 'stopped') return false;
    const wasm = getWasmBridge();
    if (wasm?.dispatchEvent) {
      wasm.dispatchEvent(9, 25, '');
      wasmVerbsForwarded += 1;
    }
    emitPlayLifecycle('stop', 'stopped', null, 'integrator');
    if (prePlayBaseTab) {
      ctxTabState = { ...ctxTabState, activeBaseTab: prePlayBaseTab };
    }
    if (prePlayContextualTab) {
      selectContextualTab(prePlayContextualTab);
    }
    prePlayBaseTab = null;
    prePlayContextualTab = null;
    return true;
  };

  const syncPlayStateFromWasm = (): void => {
    const st = getWasmBridge()?.getState?.();
    if (!st) return;
    // studio_decomp.wasm emits runState under st.stats.runState (0=stopped, 1=running, 2=paused);
    // also support top-level st.runState / st.running for compatibility.
    const rawRunState =
      typeof st.stats?.runState === 'number'
        ? st.stats.runState
        : typeof st.runState === 'number'
          ? st.runState
          : st.running
            ? 1
            : 0;
    const wasmNext: 'stopped' | 'running' | 'paused' =
      rawRunState === 2 ? 'paused' : rawRunState === 1 ? 'running' : 'stopped';
    if (wasmNext === playState) return;
    if (wasmNext === 'running' && playState === 'stopped') {
      prePlayBaseTab = ctxTabState.activeBaseTab;
      prePlayContextualTab = ctxTabState.activeContextualTab;
      emitPlayLifecycle('start', 'running', playMode ?? 'play', 'wasm-sync');
    } else if (wasmNext === 'paused' && playState === 'running') {
      emitPlayLifecycle('pause', 'paused', playMode ?? 'play', 'wasm-sync');
    } else if (wasmNext === 'running' && playState === 'paused') {
      emitPlayLifecycle('resume', 'running', playMode ?? 'play', 'wasm-sync');
    } else if (wasmNext === 'stopped' && playState !== 'stopped') {
      emitPlayLifecycle('stop', 'stopped', null, 'wasm-sync');
      prePlayBaseTab = null;
      prePlayContextualTab = null;
    }
  };

  const syncSettingsFromWasm = (): void => {
    const st = getWasmBridge()?.getState?.();
    if (!st) return;
    if (typeof st.gizmoTool === 'number' && st.gizmoTool >= 0 && st.gizmoTool < GIZMO_TOOL_INDEX_TO_NAME.length) {
      runtime.state.gizmoTool = GIZMO_TOOL_INDEX_TO_NAME[st.gizmoTool];
    }
    if (Array.isArray(st.studioSettings)) {
      for (const entry of st.studioSettings) {
        if (!entry || typeof entry.key !== 'string') continue;
        const val = entry.value;
        if (typeof val === 'boolean') {
          runtime.state[entry.key] = val;
        } else if (val === 'true' || val === 'false') {
          runtime.state[entry.key] = val === 'true';
        } else if (
          entry.key === 'gridSize' ||
          entry.key === 'moveIncrement' ||
          entry.key === 'rotateIncrement' ||
          entry.key === 'constraintGizmoScale'
        ) {
          const num = Number(val);
          if (Number.isFinite(num)) {
            runtime.state[entry.key === 'moveIncrement' ? 'gridSize' : entry.key] = num;
          }
        }
      }
    }
  };

  const dispatchCommand = (actionId: string, args?: unknown): StudioCommandDispatchOutcome => {
    const id = String(actionId || '').trim();
    if (!id) {
      return { id: '', ok: false, wasmForwarded: false, wasmVerb: null, runtimeResult: null };
    }

    const verbBinding = resolveWasmVerb(id);

    // Intercept Play-Test actions so lifecycle hooks & layout mode switching run once
    // without double-dispatching WASM verbs (9,24 / 9,40 / 9,41 / 9,25).
    const playActionHandled = ((): boolean | null => {
      if (id === 'simulationPlayAction') return startPlay('play');
      if (id === 'simulationPlayFromCameraAction') return startPlay('playHere');
      if (id === 'simulationRunAction') return startPlay('run');
      if (id === 'startServerAction') return startPlay('server');
      if (id === 'startTeamTestAction') return startPlay('teamTest');
      if (
        id === 'simulationPauseActionV3' ||
        id === 'simulationPauseActionV2' ||
        id === 'simulationPauseAllAction'
      ) {
        return pausePlay();
      }
      if (
        id === 'simulationResumeActionV3' ||
        id === 'simulationResumeActionV2' ||
        id === 'simulationResumeAllAction'
      ) {
        return resumePlay();
      }
      if (
        id === 'simulationStepForwardAction' ||
        id === 'simulationStepForwardAllAction'
      ) {
        return stepForward();
      }
      if (
        id === 'simulationResetAction' ||
        id === 'cleanupServersAndPlayersAction' ||
        id === 'cleanupTeamTestAction'
      ) {
        return stopPlay();
      }
      return null;
    })();

    if (playActionHandled !== null) {
      const outcome: StudioCommandDispatchOutcome = {
        id,
        ok: playActionHandled,
        wasmForwarded: Boolean(getWasmBridge()?.dispatchEvent),
        wasmVerb: verbBinding,
        runtimeResult: { ok: playActionHandled, id, message: `Play lifecycle: ${playState}` },
      };
      emitWindowEvent('studio:command-executed', {
        id,
        ok: outcome.ok,
        wasmForwarded: outcome.wasmForwarded,
        verb: verbBinding,
        result: outcome.runtimeResult,
      });
      return outcome;
    }

    // Handle script hot-reload and dock layout reset actions
    if (id === 'RELOADSCRIPT_ScriptingCmd' || id === 'scriptMenuReloadScriptAction') {
      const reloaded = reloadActiveScript(typeof args === 'string' ? args : undefined);
      const outcome: StudioCommandDispatchOutcome = {
        id,
        ok: reloaded,
        wasmForwarded: false,
        wasmVerb: null,
        runtimeResult: { ok: reloaded, id, message: reloaded ? 'Script reloaded' : 'No active script/VM' },
      };
      emitWindowEvent('studio:command-executed', { id, ok: reloaded, wasmForwarded: false, verb: null, result: outcome.runtimeResult });
      return outcome;
    }
    if (id === 'resetViewAction') {
      const didReset = resetLayout();
      const outcome: StudioCommandDispatchOutcome = {
        id,
        ok: didReset,
        wasmForwarded: false,
        wasmVerb: null,
        runtimeResult: { ok: didReset, id, message: didReset ? 'Layout reset' : 'Window manager unavailable' },
      };
      emitWindowEvent('studio:command-executed', {
        id,
        ok: didReset,
        wasmForwarded: false,
        verb: null,
        result: outcome.runtimeResult,
      });
      return outcome;
    }

    // Focus dock panel if this is a Window menu dock action
    const dockPanelId = DOCK_ACTION_TO_PANEL_ID[id];
    if (dockPanelId) {
      focusDock(dockPanelId);
    }

    // Execute through StudioRuntime command registry first so registered commands
    // that already dispatch WASM toggle verbs (44..55, 25,0..4) are never double-toggled.
    let runtimeResult: StudioCommandResult | null = null;
    try {
      runtimeResult = runtime.runCommand(id, args);
    } catch (err) {
      runtimeResult = { ok: false, id, message: String(err) };
    }

    let wasmForwarded = false;
    if (verbBinding) {
      if (!runtimeResult?.ok) {
        const argStr = typeof args === 'string' ? args : undefined;
        wasmForwarded = forwardWasmVerb(id, argStr);
      } else {
        wasmForwarded = Boolean(getWasmBridge()?.dispatchEvent);
        if (wasmForwarded) wasmVerbsForwarded += 1;
        syncSettingsFromWasm();
      }
    }

    const ok = Boolean(wasmForwarded || runtimeResult?.ok);
    emitWindowEvent('studio:command-executed', {
      id,
      ok,
      wasmForwarded,
      verb: verbBinding,
      result: runtimeResult,
    });
    return {
      id,
      ok,
      wasmForwarded,
      wasmVerb: verbBinding,
      runtimeResult,
    };
  };

  const syncLuauVmTelemetry = (): void => {
    const vm = getLuauVmBridge();
    if (!vm) return;
    if (typeof vm.ok === 'boolean') runtime.state.luauVmOk = vm.ok;
    if (typeof vm.steps === 'number') {
      runtime.state.luauVmSteps = Math.max(lastEvalLuauSteps, Number(runtime.state.luauVmSteps ?? 0), vm.steps);
    }
    if (typeof vm.nodeCount === 'number') runtime.state.luauVmNodes = vm.nodeCount;
  };

  const syncScreenFromWasm = (): void => {
    const st = getWasmBridge()?.getState?.();
    if (!st || typeof st.screen !== 'number') return;
    const nextScreen: 'start' | 'place' = st.screen === 0 ? 'start' : 'place';
    if (nextScreen === lastScreen) return;
    const prevScreen = lastScreen;
    lastScreen = nextScreen;
    runtime.state.screen = nextScreen;
    if (nextScreen === 'start') {
      if (playState !== 'stopped') {
        emitPlayLifecycle('stop', 'stopped', null, 'wasm-sync');
        prePlayBaseTab = null;
        prePlayContextualTab = null;
      }
      if (ctxTabState.activeContextualTab !== null) {
        ctxTabState = { ...ctxTabState, activeContextualTab: null, availableTabs: [] };
        runtime.state.activeContextualTab = null;
        runtime.state.availableContextualTabs = [];
      }
    }
    emitWindowEvent('studio:screen-changed', {
      screen: nextScreen,
      prevScreen,
      visibleMenus: Object.keys(getActiveSystemMenus(nextScreen)),
    });
  };

  const dispatchShortcut = (ev: StudioShortcutLike): StudioShortcutResolution | null => {
    const resolved = resolveStudio0751Shortcut(ev, getCustomShortcuts());
    if (!resolved) return null;
    if (resolved.kind === 'cycle-float-next') {
      cycleFloatingPanels(false);
      return resolved;
    }
    if (resolved.kind === 'cycle-float-prev') {
      cycleFloatingPanels(true);
      return resolved;
    }
    if (!isSystemMenuActionEnabled(resolved.actionId, buildMenuContext())) {
      return null;
    }
    dispatchCommand(resolved.actionId);
    return resolved;
  };

  const syncNow = (): void => {
    if (destroyed) return;
    runtime.syncFromWasm();
    syncScreenFromWasm();
    syncSettingsFromWasm();
    syncPlayStateFromWasm();
    syncLuauVmTelemetry();
    syncContextualTabs();
  };

  // Mount window.__studioApi from recovered /data/api_summary.json + /data/explorer-tree.json
  // in parallel so all 983 classes, 682 enums, and 16,089 RBXM instances live in one model.
  const ensureStudioApi = async (): Promise<void> => {
    if (typeof fetch !== 'function' || typeof window === 'undefined') return;
    try {
      const fetchOpts = abortCtrl ? { signal: abortCtrl.signal } : undefined;
      const [summaryResp, treeResp] = await Promise.all([
        fetch('/data/api_summary.json', fetchOpts),
        fetch('/data/explorer-tree.json', fetchOpts),
      ]);
      if (destroyed) return;
      if (!summaryResp.ok) {
        runtime.log('warning', `api_summary.json HTTP ${summaryResp.status}`, 'Integrator');
        return;
      }
      const summary = await summaryResp.json();
      if (destroyed) return;
      let explorerTree: {
        node_count?: number;
        package_count?: number;
        nodes?: Array<{
          id: number;
          parentId: number | null;
          name: string;
          className: string;
          path: string;
          container?: string;
        }>;
      } | null = null;
      if (treeResp.ok) {
        explorerTree = await treeResp.json();
      } else {
        runtime.log('warning', `explorer-tree.json HTTP ${treeResp.status}`, 'Integrator');
      }
      if (destroyed) return;
      const apiOpts = summaryToApiOptions(summary) as Record<string, unknown>;
      if (explorerTree) {
        apiOpts.explorerTree = explorerTree;
      }
      const api = mountStudioApi(apiOpts as Parameters<typeof mountStudioApi>[0]);
      const stats = api.getStats?.();
      runtime.state.studioApiClasses = stats?.classes ?? 0;
      runtime.log(
        'info',
        `Mounted window.__studioApi: ${stats?.classes ?? 0} classes, ${stats?.services ?? 0} services, ${stats?.instances ?? 0} instances`,
        'StudioApi',
      );
      emitWindowEvent('studio-api-ready');
      if (explorerTree && Array.isArray(explorerTree.nodes) && explorerTree.nodes.length > 0) {
        runtime.setRecoveredTree(explorerTree.nodes);
      }
    } catch (err) {
      if (destroyed) return;
      runtime.log('warning', `studio-api mount failed: ${String(err)}`, 'Integrator');
    }
  };

  void ensureStudioApi();

  // Event listeners for decoupled command, verb, dock-focus, and contextual-tab messaging
  const onDispatchCommandEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ id?: string; args?: unknown }>).detail;
    if (detail?.id) {
      dispatchCommand(detail.id, detail.args);
    }
  };

  const onWasmVerbEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ action?: string; verb?: number; arg?: string }>).detail;
    if (detail?.action) {
      forwardWasmVerb(detail.action, detail.arg);
    } else if (typeof detail?.verb === 'number') {
      forwardWasmVerb(detail.verb, detail.arg);
    }
  };

  const onFocusDockEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ panelId?: PanelId }>).detail;
    if (detail?.panelId) focusDock(detail.panelId);
  };

  const onPopoutDockEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ panelId?: PanelId; rect?: Partial<FloatRect> }>).detail;
    if (detail?.panelId) popoutDock(detail.panelId, detail.rect);
  };

  const onSelectContextualTabEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ tabId?: StudioContextualTabId | null }>).detail;
    if (detail && 'tabId' in detail) {
      selectContextualTab(detail.tabId ?? null);
    }
  };

  const onToggleMaximizeViewportEvent = (): void => {
    toggleMaximizeViewport();
  };

  const onApplyColorEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ r?: number; g?: number; b?: number }>).detail;
    if (detail && typeof detail.r === 'number' && typeof detail.g === 'number' && typeof detail.b === 'number') {
      applyColorToSelection(detail.r, detail.g, detail.b);
    }
  };

  const onApplyMaterialEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ material?: string }>).detail;
    if (detail?.material) applyMaterialToSelection(detail.material);
  };

  const onApplyBrickColorEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ brickColor?: string }>).detail;
    if (detail?.brickColor) applyBrickColorToSelection(detail.brickColor);
  };

  const onSetPropertyEvent = (ev: Event): void => {
    const detail = (
      ev as CustomEvent<{ property?: string; value?: string | number | boolean }>
    ).detail;
    if (detail?.property && detail.value !== undefined) {
      setPropertyOnSelection(detail.property, detail.value);
    }
  };

  const onReparentSelectionEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ parentId?: number }>).detail;
    if (typeof detail?.parentId === 'number') {
      reparentSelection(detail.parentId);
    }
  };

  const onAddTagEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ tag?: string; instanceId?: number }>).detail;
    if (detail?.tag) addTag(detail.tag, detail.instanceId);
  };

  const onRemoveTagEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ tag?: string; instanceId?: number }>).detail;
    if (detail?.tag) removeTag(detail.tag, detail.instanceId);
  };

  const onClearTagsEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ instanceId?: number }>).detail;
    clearTags(detail?.instanceId);
  };

  const onRenameSelectionEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ name?: string }>).detail;
    if (detail?.name) renameSelection(detail.name);
  };

  const onSelectInstancesEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ ids?: number[] }>).detail;
    if (Array.isArray(detail?.ids)) selectInstances(detail.ids);
  };

  const onOpenModalEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ modal?: string }>).detail;
    if (detail?.modal) openModal(detail.modal);
  };

  const onCloseModalEvent = (): void => {
    closeModal();
  };

  const onClearOutputEvent = (): void => {
    clearOutput();
  };

  const onFocusSelectionEvent = (): void => {
    focusSelection();
  };

  const onResetCameraEvent = (): void => {
    resetCamera();
  };

  const onOpenContextMenuEvent = (ev: Event): void => {
    const detail = (
      ev as CustomEvent<{ target?: 'explorer' | 'viewport'; x?: number; y?: number }>
    ).detail;
    if (detail?.target === 'explorer' || detail?.target === 'viewport') {
      openContextMenu(detail.target, detail.x ?? 0, detail.y ?? 0);
    }
  };

  const onCloseContextMenuEvent = (): void => {
    closeContextMenu();
  };

  const onOpenTemplateEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ index?: number }>).detail;
    if (typeof detail?.index === 'number') {
      openTemplate(detail.index);
    }
  };

  const onClosePlaceEvent = (): void => {
    closePlace();
  };

  const onSetSearchFilterEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ query?: string }>).detail;
    if (typeof detail?.query === 'string') {
      setSearchFilter(detail.query);
    }
  };

  const onInsertClassEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ className?: string; parentId?: number }>).detail;
    if (detail?.className) insertClass(detail.className, detail.parentId ?? 0);
  };

  const onSetStudioSettingEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ key?: string; value?: string | number | boolean }>).detail;
    if (detail?.key && detail.value !== undefined) {
      setStudioSetting(detail.key, detail.value);
    }
  };

  const onSetGameSettingEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ key?: string; value?: string | number | boolean }>).detail;
    if (detail?.key && detail.value !== undefined) {
      setGameSetting(detail.key, detail.value);
    }
  };

  const onSetThemeEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ theme?: 'light' | 'dark' }>).detail;
    if (detail?.theme === 'light' || detail?.theme === 'dark') {
      setTheme(detail.theme);
    }
  };

  const onSetRibbonTabEvent = (ev: Event): void => {
    const detail = (ev as CustomEvent<{ tab?: string }>).detail;
    if (detail?.tab) setRibbonTab(detail.tab);
  };

  const onUndoEvent = (): void => {
    undo();
  };

  const onRedoEvent = (): void => {
    redo();
  };

  const onPageHide = (): void => {
    handle.destroy();
  };

  const onRouteChangeEvent = (ev: Event): void => {
    const detail = (
      ev as CustomEvent<{
        route?: { view?: string; params?: Record<string, unknown> };
      }>
    ).detail;
    const view = detail?.route?.view;
    if (!view) return;
    if (
      view === 'explorer' ||
      view === 'properties' ||
      view === 'output' ||
      view === 'toolbox' ||
      view === 'debugger'
    ) {
      focusDock(view);
    } else if (view === 'script') {
      const scriptName = String(detail?.route?.params?.name || 'Script');
      runtime.state.activeScriptPath = scriptName;
      syncContextualTabs({ activeScriptTab: scriptName });
    } else if (view === 'start') {
      if (playState !== 'stopped') {
        emitPlayLifecycle('stop', 'stopped', null, 'wasm-sync');
        prePlayBaseTab = null;
        prePlayContextualTab = null;
      }
      selectContextualTab(null);
    } else if (view === 'play') {
      const rawMode = String(detail?.route?.params?.mode || 'play');
      const mode: StudioPlayModeKind =
        rawMode === 'playHere' || rawMode === 'run' ? rawMode : 'play';
      if (playState === 'stopped') {
        playMode = mode;
        runtime.state.playMode = mode;
      }
    }
  };

  const onDomFocusIn = (ev: Event): void => {
    const target = ev.target as HTMLElement | null;
    const panelEl = target?.closest?.<HTMLElement>('[data-panel-id]');
    const pid = panelEl?.dataset?.panelId;
    if (pid && pid !== activeDockId) {
      const prevDock = activeDockId;
      activeDockId = pid;
      lastFocusedDockId = pid;
      runtime.state.activeDock = pid;
      emitWindowEvent('studio:dock-focus-changed', { panelId: pid, prevPanelId: prevDock });
    }
  };

  if (typeof window !== 'undefined') {
    window.addEventListener('studio:dispatch-command', onDispatchCommandEvent);
    window.addEventListener('studio:wasm-verb', onWasmVerbEvent);
    window.addEventListener('studio:focus-dock', onFocusDockEvent);
    window.addEventListener('studio:popout-dock', onPopoutDockEvent);
    window.addEventListener('studio:select-contextual-tab', onSelectContextualTabEvent);
    window.addEventListener('studio:toggle-maximize-viewport', onToggleMaximizeViewportEvent);
    window.addEventListener('studio:apply-color', onApplyColorEvent);
    window.addEventListener('studio:apply-material', onApplyMaterialEvent);
    window.addEventListener('studio:apply-brickcolor', onApplyBrickColorEvent);
    window.addEventListener('studio:set-property', onSetPropertyEvent);
    window.addEventListener('studio:reparent-selection', onReparentSelectionEvent);
    window.addEventListener('studio:add-tag', onAddTagEvent);
    window.addEventListener('studio:remove-tag', onRemoveTagEvent);
    window.addEventListener('studio:clear-tags', onClearTagsEvent);
    window.addEventListener('studio:rename-selection', onRenameSelectionEvent);
    window.addEventListener('studio:select-instances', onSelectInstancesEvent);
    window.addEventListener('studio:open-modal', onOpenModalEvent);
    window.addEventListener('studio:close-modal', onCloseModalEvent);
    window.addEventListener('studio:clear-output', onClearOutputEvent);
    window.addEventListener('studio:focus-selection', onFocusSelectionEvent);
    window.addEventListener('studio:reset-camera', onResetCameraEvent);
    window.addEventListener('studio:open-context-menu', onOpenContextMenuEvent);
    window.addEventListener('studio:close-context-menu', onCloseContextMenuEvent);
    window.addEventListener('studio:open-template', onOpenTemplateEvent);
    window.addEventListener('studio:close-place', onClosePlaceEvent);
    window.addEventListener('studio:set-search-filter', onSetSearchFilterEvent);
    window.addEventListener('studio:insert-class', onInsertClassEvent);
    window.addEventListener('studio:set-studio-setting', onSetStudioSettingEvent);
    window.addEventListener('studio:set-game-setting', onSetGameSettingEvent);
    window.addEventListener('studio:set-theme', onSetThemeEvent);
    window.addEventListener('studio:set-ribbon-tab', onSetRibbonTabEvent);
    window.addEventListener('studio:undo', onUndoEvent);
    window.addEventListener('studio:redo', onRedoEvent);
    window.addEventListener('studio-route-change', onRouteChangeEvent);
    window.addEventListener('pagehide', onPageHide, { once: true });
  }
  if (typeof document !== 'undefined') {
    document.addEventListener('focusin', onDomFocusIn, true);
    document.addEventListener('pointerdown', onDomFocusIn, true);
  }

  // Wait briefly for Luau VM bridge boot and refresh runtime state
  const pollVm = (attempt: number) => {
    if (destroyed) return;
    const vmNodes =
      typeof document !== 'undefined' ? document.querySelectorAll('[data-luau-vm="1"]').length : 0;
    runtime.state.luauVmNodes = vmNodes;
    if (vmNodes >= 3 || attempt >= 20) {
      syncNow();
      return;
    }
    pollTimer = setTimeout(() => pollVm(attempt + 1), 250);
  };

  if (typeof window !== 'undefined') {
    pollTimer = setTimeout(() => pollVm(0), 250);
    // Lightweight periodic sync to detect direct WASM UI state changes (play/pause/stop, selection, settings)
    syncTimer = setInterval(() => {
      syncNow();
    }, 500);
  }

  const handle: StudioIntegratorHandle = {
    runtime,
    ribbon: null,
    viewport: null,
    panels: null,
    menus: null,
    dispatchCommand,
    forwardWasmVerb,
    forwardGizmoTool,
    applyColorToSelection,
    applyMaterialToSelection,
    applyBrickColorToSelection,
    setPropertyOnSelection,
    reparentSelection,
    addTag,
    removeTag,
    clearTags,
    hasTag,
    getTags,
    renameSelection,
    selectInstances,
    toggleDockVisibility,
    openModal,
    closeModal,
    clearOutput,
    focusSelection,
    resetCamera,
    openContextMenu,
    closeContextMenu,
    openTemplate,
    closePlace,
    setSearchFilter,
    closeAllPopups,
    insertClass,
    runCommandBar,
    appendOutput,
    setStudioSetting,
    setGameSetting,
    getCustomShortcuts,
    setCustomShortcut,
    removeCustomShortcut,
    resetAllCustomShortcuts,
    markPlaceSaved,
    runBatchTransaction,
    dispatchShortcut,
    getClassInfo,
    isSubclassOf,
    getEnumItems,
    syncContextualTabs,
    selectContextualTab,
    getContextualTabState: () => ({
      ...ctxTabState,
      availableTabs: ctxTabState.availableTabs.slice(),
    }),
    focusDock,
    popoutDock,
    dockPanel,
    tabPanelInto,
    togglePanelAutoHide,
    setRibbonMinimized,
    setQabBelowRibbon,
    cycleFloatingPanels,
    applyLayoutPreset,
    toggleMaximizeViewport,
    resetLayout,
    saveCustomLayout,
    loadCustomLayout,
    deleteCustomLayout,
    listCustomLayouts,
    setTheme,
    setRibbonTab,
    isDirty,
    getPlaceTitle,
    undo,
    redo,
    canUndo,
    canRedo,
    getUndoCount,
    getRedoCount,
    getWasmStateSnapshot,
    getDockFocusState: () => {
      const wm = getFullWindowManager();
      return {
        activeDockId,
        lastFocusedDockId,
        layoutMode: wm?.getLayoutMode?.() ?? 'edit',
        viewportMaximized: Boolean(wm?.isViewportMaximized?.()),
      };
    },
    startPlay,
    pausePlay,
    resumePlay,
    stepForward,
    stopPlay,
    reloadActiveScript,
    getMenuAvailability,
    onPlayLifecycle: (listener: StudioPlayLifecycleListener) => {
      playListeners.add(listener);
      return () => {
        playListeners.delete(listener);
      };
    },
    syncNow,
    getStats: () => {
      syncNow();
      const api =
        typeof window !== 'undefined'
          ? (window as unknown as { __studioApi?: { getStats?: () => { classes?: number } } }).__studioApi
          : undefined;
      return {
        commandCount: runtime.getCommandCount(),
        luauVmNodes:
          typeof document !== 'undefined'
            ? document.querySelectorAll('[data-luau-vm="1"]').length
            : Number(runtime.state.luauVmNodes ?? 0),
        luauVmOk: Boolean(runtime.state.luauVmOk),
        luauVmSteps: Number(runtime.state.luauVmSteps ?? 0),
        sceneInstances: runtime.getScene().instances.length,
        treeRoots: runtime.getTree().length,
        recoveredNodeCount: runtime.getRecoveredNodeCount(),
        studioApiClasses: api?.getStats?.()?.classes ?? 0,
        wiredModules: wiredModules.slice(),
        activeContextualTab: ctxTabState.activeContextualTab,
        availableContextualTabs: ctxTabState.availableTabs.slice(),
        activeDockId,
        playState,
        playMode,
        wasmVerbsForwarded,
        playTransitions,
        undoCount: getUndoCount(),
        redoCount: getRedoCount(),
      };
    },
    destroy: () => {
      if (destroyed) return;
      destroyed = true;
      abortCtrl?.abort();
      if (pollTimer !== null) {
        clearTimeout(pollTimer);
        pollTimer = null;
      }
      if (syncTimer !== null) {
        clearInterval(syncTimer);
        syncTimer = null;
      }
      if (typeof window !== 'undefined') {
        window.removeEventListener('studio:dispatch-command', onDispatchCommandEvent);
        window.removeEventListener('studio:wasm-verb', onWasmVerbEvent);
        window.removeEventListener('studio:focus-dock', onFocusDockEvent);
        window.removeEventListener('studio:popout-dock', onPopoutDockEvent);
        window.removeEventListener('studio:select-contextual-tab', onSelectContextualTabEvent);
        window.removeEventListener('studio:toggle-maximize-viewport', onToggleMaximizeViewportEvent);
        window.removeEventListener('studio:apply-color', onApplyColorEvent);
        window.removeEventListener('studio:apply-material', onApplyMaterialEvent);
        window.removeEventListener('studio:apply-brickcolor', onApplyBrickColorEvent);
        window.removeEventListener('studio:set-property', onSetPropertyEvent);
        window.removeEventListener('studio:reparent-selection', onReparentSelectionEvent);
        window.removeEventListener('studio:add-tag', onAddTagEvent);
        window.removeEventListener('studio:remove-tag', onRemoveTagEvent);
        window.removeEventListener('studio:clear-tags', onClearTagsEvent);
        window.removeEventListener('studio:rename-selection', onRenameSelectionEvent);
        window.removeEventListener('studio:select-instances', onSelectInstancesEvent);
        window.removeEventListener('studio:open-modal', onOpenModalEvent);
        window.removeEventListener('studio:close-modal', onCloseModalEvent);
        window.removeEventListener('studio:clear-output', onClearOutputEvent);
        window.removeEventListener('studio:focus-selection', onFocusSelectionEvent);
        window.removeEventListener('studio:reset-camera', onResetCameraEvent);
        window.removeEventListener('studio:open-context-menu', onOpenContextMenuEvent);
        window.removeEventListener('studio:close-context-menu', onCloseContextMenuEvent);
        window.removeEventListener('studio:open-template', onOpenTemplateEvent);
        window.removeEventListener('studio:close-place', onClosePlaceEvent);
        window.removeEventListener('studio:set-search-filter', onSetSearchFilterEvent);
        window.removeEventListener('studio:insert-class', onInsertClassEvent);
        window.removeEventListener('studio:set-studio-setting', onSetStudioSettingEvent);
        window.removeEventListener('studio:set-game-setting', onSetGameSettingEvent);
        window.removeEventListener('studio:set-theme', onSetThemeEvent);
        window.removeEventListener('studio:set-ribbon-tab', onSetRibbonTabEvent);
        window.removeEventListener('studio:undo', onUndoEvent);
        window.removeEventListener('studio:redo', onRedoEvent);
        window.removeEventListener('studio-route-change', onRouteChangeEvent);
        window.removeEventListener('pagehide', onPageHide);
        if (window.__STUDIO_INTEGRATOR__ === handle) {
          delete window.__STUDIO_INTEGRATOR__;
        }
      }
      if (typeof document !== 'undefined') {
        document.removeEventListener('focusin', onDomFocusIn, true);
        document.removeEventListener('pointerdown', onDomFocusIn, true);
      }
      playListeners.clear();
    },
  };

  if (typeof window !== 'undefined') {
    window.__STUDIO_INTEGRATOR__ = handle;
  }
  return handle;
}
