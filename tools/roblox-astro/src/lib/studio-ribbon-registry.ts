/* Roblox Studio 0.751 Declarative Ribbon Registry & Parity Audit Helper
 * Grounded in staged SystemMenu.xml, StartPageSystemMenu.xml,
 * docs/studio-0578-ida-ui-spec.json, and src/studio_decomp/wasm_ui_driver.c.
 *
 * Every action delegates strictly to the existing rbx_studio_wasm_ui_event
 * dispatchEvent(kind, id, arg) pipeline - no parallel event bus is created.
 */

import {
  SELECTION_RENDER_GROUP_ID,
  applySelectionRenderMode,
  getSelectionRenderMode,
  getSelectionRenderModeLabel,
  isSelectionRenderMode,
  type SelectionRenderMode,
  type SelectionRenderOptionsCarrier,
} from './studio-selection-rendering';

export const STUDIO_EVENT_IDS = {
  FILE_MENU_TOGGLE: 1,
  ACCOUNT_MENU_TOGGLE: 2,
  START_NAV: 3,
  START_SUBTAB: 4,
  OPEN_TEMPLATE: 5,
  OPEN_GAME: 6,
  CLOSE_PLACE: 7,
  SELECT_RIBBON_TAB: 8,
  INVOKE_VERB: 9,
  SELECT_INSTANCE: 10,
  RUN_COMMAND_BAR: 11,
  SET_THEME: 12,
  SET_SEARCH: 13,
  SET_MODAL: 14,
  SET_CONTEXT_MENU: 15,
  RENAME_PART: 16,
  SET_PART_COLOR: 17,
  SET_PART_MATERIAL: 18,
  SET_PART_PROP: 19,
  UNDO: 20,
  REDO: 21,
  TOGGLE_SETTING_OR_PLUGIN: 22,
  SET_GAME_SETTING: 23,
  INSERT_OBJECT: 24,
  SET_GIZMO_TOOL: 25,
  MARK_SAVED: 26,
  LOG_OUTPUT: 27,
  UNDO_BATCH: 28,
} as const;

export const STUDIO_EVENT_NAMES: Readonly<Record<number, string>> = Object.freeze(
  Object.fromEntries(Object.entries(STUDIO_EVENT_IDS).map(([name, id]) => [id, name]))
);

export const STUDIO_VERB_IDS = {
  COPY: 1,
  COPY_OR_PASTE: 1,
  CUT: 2,
  INSERT_PART: 3,
  CYCLE_COLOR: 4,
  GROUP: 5,
  UNGROUP: 6,
  COLLISIONS: 7,
  JOIN_SURFACES: 8,
  TOOL_GENERIC: 9,
  TEAM_TEST: 10,
  TOGGLE_EXPLORER: 20,
  TOGGLE_PROPERTIES: 21,
  TOGGLE_OUTPUT: 22,
  TOGGLE_COMMAND_BAR: 23,
  PLAY_TOGGLE: 24,
  STOP_SIMULATION: 25,
  DELETE_SELECTED: 26,
  DUPLICATE_SELECTED: 27,
  UNDO: 28,
  REDO: 29,
  PASTE: 30,
  PASTE_INTO: 31,
  GROUP_AS_FOLDER: 32,
  SELECT_CHILDREN: 33,
  TOGGLE_LOCK: 34,
  TOGGLE_ANCHOR: 35,
  SELECT_ALL: 36,
  PASTE_AT_ORIGINAL_LOCATION: 37,
  PASTE_INTO_AT_ORIGINAL_LOCATION: 38,
  UNLOCK_ALL: 39,
  PAUSE_SIMULATION: 40,
  RESUME_SIMULATION: 41,
  INVERT_SELECTION: 42,
  DESELECT_ALL: 43,
  TOGGLE_SHOW_WELDS: 44,
  TOGGLE_SHOW_CONSTRAINT_DETAILS: 45,
  TOGGLE_SHOW_GRID: 46,
  TOGGLE_SNAP_TO_GRID: 47,
  GRID_SIZE_2: 48,
  GRID_SIZE_4: 49,
  GRID_SIZE_16: 50,
  TOGGLE_WIREFRAME_RENDERING: 51,
  TOGGLE_UI_VISIBILITY: 52,
  TOGGLE_GRID_MATERIAL: 53,
  TOGGLE_BOUNDING_BOXES: 54,
  TOGGLE_SNAP_ROTATE: 55,
  ROTATE_PART_CW_90: 56,
  ROTATE_PART_CCW_90: 57,
  TILT_PART_CW_90: 58,
  TILT_PART_CCW_90: 59,
  INSERT_SPAWN_LOCATION: 60,
  INSERT_MODEL: 61,
  OPEN_GAME_SETTINGS: 62,
  OPEN_MANAGE_PLUGINS: 63,
  OPEN_INSERT_SERVICE: 64,
  OPEN_RIG_BUILDER: 65,
  OPEN_COLLISION_GROUPS: 66,
  OPEN_ALIGN_TOOL: 67,
  OPEN_ASSET_IMPORTER: 68,
  CLEAR_OUTPUT: 69,
  SELECT_PARENT: 70,
  OPEN_MATERIAL_MANAGER: 71,
  OPEN_MATERIAL_GENERATOR: 72,
  OPEN_TERRAIN_EDITOR: 73,
  EXECUTE_SCRIPT: 74,
  FOCUS_CAMERA: 75,
  RESET_CAMERA: 76,
  TOGGLE_SHOW_PIVOT_INDICATOR: 77,
  CLEAR_PIVOT_OFFSET: 78,
  GET_BOUNDING_BOX: 79,
  TOGGLE_CONSTRAINT_DRAW_ON_TOP: 80,
  TOGGLE_AUDIO_MUTE: 81,
  TOGGLE_VIEW_SELECTOR: 82,
  TOGGLE_EDIT_PIVOT: 83,
  UNION_SELECTED: 84,
  INTERSECT_SELECTED: 85,
  NEGATE_SELECTED: 86,
  SEPARATE_SELECTED: 87,
  CYCLE_ROTATE_INCREMENT: 88,
  CYCLE_MOVE_INCREMENT: 89,
  CREATE_WELD_CONSTRAINT: 90,
  INSERT_PARTICLE_EMITTER: 91,
  CYCLE_CONSTRAINT_GIZMO_SCALE: 92,
  INSERT_ACCESSORY: 93,
  INSERT_SCREEN_GUI: 94,
  TOGGLE_DEVICE_EMULATOR: 95,
  TOGGLE_PLAYER_EMULATOR: 96,
  TOGGLE_SHOW_GLOBAL_WIND: 97,
  OPEN_TOOLBOX: 98,
  OPEN_ASSET_MANAGER: 99,
  START_LOCAL_SERVER: 100,
  START_PLAYERS_TEST: 101,
  TOGGLE_FULL_SCREEN: 102,
  TAKE_SCREENSHOT: 103,
} as const;

export const STUDIO_VERB_NAMES: Readonly<Record<number, string>> = Object.freeze(
  Object.fromEntries(
    Object.entries(STUDIO_VERB_IDS)
      .filter(([name]) => name !== 'COPY_OR_PASTE')
      .map(([name, id]) => [id, name])
  )
);

export type StudioRibbonStatus = 'WORKING' | 'DEAD' | 'MISSING' | 'CAPABILITY-GATED';

export type StudioRibbonEnabledWhen =
  | 'always'
  | 'hasSelection'
  | 'hasPartSelection'
  | 'multiPartSelection'
  | 'hasGroupSelection'
  | 'hasUnionSelection';

export interface StudioRibbonDispatchContext {
  dispatchEvent: (kind: number, id?: number, arg?: string) => void;
  selectedId?: number;
  activeTab?: number;
  running?: boolean;
  openView?: (viewId: string) => void;
  openModal?: (modalId: string) => void;
  toggleToolbox?: () => void;
  launchPlayMode?: (mode: 'play' | 'playHere' | 'run') => void;
  stopPlayViewport?: () => void;
  invokeUiAction?: (actionId: string) => void;
  logOutput?: (msg: string) => void;
  togglePlaySimContext?: () => void;
  scriptGoToLine?: () => void;
  scriptCommentSelection?: () => void;
  scriptFormatDocument?: () => void;
  downloadPlaceCopy?: () => void;
  renderOptions?: SelectionRenderOptionsCarrier;
  setRenderOptions?: (opts: SelectionRenderOptionsCarrier) => void;
  selectionRenderMode?: SelectionRenderMode;
}

export interface StudioRibbonItem {
  id: string;
  label: string;
  realStudioLabel: string;
  tab: string;
  group: string;
  extraTabs?: Array<{ tab: string; group: string }>;
  size?: 'large' | 'small';
  icon?: string;
  shortcut?: string;
  enabled?: boolean;
  enabledWhen?: StudioRibbonEnabledWhen;
  requiresSelection?: boolean;
  status: StudioRibbonStatus;
  /** Primary numeric event kind in rbx_studio_wasm_ui_event (1..27), if applicable. */
  eventKind?: number;
  /** Primary numeric event id (verb id, tool id, tab id, etc.), if applicable. */
  eventId?: number;
  /** Optional string arg passed to dispatchEvent. */
  eventArg?: string;
  /** View ID in studio-views.ts when the button opens a view/dock. */
  viewId?: string;
  /** Required engine/backend capability when status is 'CAPABILITY-GATED'. */
  requiredCapability?: string;
  /** Human-readable explanation when status is 'CAPABILITY-GATED'. */
  gatedReason?: string;
  /** Canonical ribbon item id when this entry is a duplicate alias in the spec. */
  aliasOf?: string;
  action: (ctx: unknown) => void;
}

function asCtx(raw: unknown): StudioRibbonDispatchContext | null {
  if (!raw || typeof raw !== 'object') return null;
  const candidate = raw as Partial<StudioRibbonDispatchContext>;
  if (typeof candidate.dispatchEvent !== 'function') return null;
  return candidate as StudioRibbonDispatchContext;
}

function verbAction(verb: number, arg?: string): (ctx: unknown) => void {
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, verb, arg);
  };
}

function gizmoAction(toolIdx: number): (ctx: unknown) => void {
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    ctx.dispatchEvent(STUDIO_EVENT_IDS.SET_GIZMO_TOOL, toolIdx);
  };
}

function modalAction(modalId: string, passSelected = false): (ctx: unknown) => void {
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    if (ctx.openModal) {
      ctx.openModal(modalId);
      return;
    }
    const id = passSelected && ctx.selectedId && ctx.selectedId >= 100 ? ctx.selectedId : 0;
    ctx.dispatchEvent(STUDIO_EVENT_IDS.SET_MODAL, id, modalId);
  };
}

function insertAction(className: string): (ctx: unknown) => void {
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    ctx.dispatchEvent(STUDIO_EVENT_IDS.INSERT_OBJECT, 0, className);
  };
}

function viewAction(viewId: string, fallbackLog: string): (ctx: unknown) => void {
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    if (ctx.openView) {
      ctx.openView(viewId);
      return;
    }
    ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, fallbackLog);
  };
}

function emitLog(ctx: StudioRibbonDispatchContext, message: string): void {
  if (ctx.logOutput) {
    ctx.logOutput(message);
  } else {
    ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, message);
  }
}

function clientUiAction(actionId: string, fallbackMessage: string): (ctx: unknown) => void {
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    if (ctx.invokeUiAction) {
      ctx.invokeUiAction(actionId);
      return;
    }
    emitLog(ctx, fallbackMessage);
  };
}

function clientUiOrVerbAction(actionId: string, verb: number, arg?: string): (ctx: unknown) => void {
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    if (ctx.invokeUiAction) {
      ctx.invokeUiAction(actionId);
      return;
    }
    ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, verb, arg);
  };
}

function selectionRenderModeAction(): (ctx: unknown) => void {
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    const requested = ctx.selectionRenderMode;
    if (isSelectionRenderMode(requested) && ctx.setRenderOptions) {
      const nextOpts = applySelectionRenderMode(ctx.renderOptions ?? {}, requested);
      ctx.setRenderOptions(nextOpts);
      const nextMode = getSelectionRenderMode(nextOpts);
      emitLog(ctx, `Selection Style = ${getSelectionRenderModeLabel(nextMode)}`);
      return;
    }
    if (ctx.invokeUiAction) {
      ctx.invokeUiAction(SELECTION_RENDER_GROUP_ID);
      return;
    }
    const current = getSelectionRenderMode(ctx.renderOptions);
    emitLog(ctx, `Selection Style = ${getSelectionRenderModeLabel(current)}`);
  };
}

export const STUDIO_RIBBON_ITEMS: StudioRibbonItem[] = [
  /* ======================= HOME TAB ======================= */
  {
    id: 'pasteAction',
    label: 'Paste',
    realStudioLabel: 'Paste',
    tab: 'HOME',
    group: 'Clipboard',
    icon: 'pasteAction',
    shortcut: 'Ctrl+V',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PASTE,
    action: verbAction(STUDIO_VERB_IDS.PASTE),
  },
  {
    id: 'copyAction',
    label: 'Copy',
    realStudioLabel: 'Copy',
    tab: 'HOME',
    group: 'Clipboard',
    icon: 'copyAction',
    shortcut: 'Ctrl+C',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.COPY,
    action: verbAction(STUDIO_VERB_IDS.COPY),
  },
  {
    id: 'cutAction',
    label: 'Cut',
    realStudioLabel: 'Cut',
    tab: 'HOME',
    group: 'Clipboard',
    icon: 'cutAction',
    shortcut: 'Ctrl+X',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.CUT,
    action: verbAction(STUDIO_VERB_IDS.CUT),
  },
  {
    id: 'duplicateSelectionAction',
    label: 'Duplicate',
    realStudioLabel: 'Duplicate',
    tab: 'HOME',
    group: 'Clipboard',
    icon: 'duplicateSelectionAction',
    shortcut: 'Ctrl+D',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.DUPLICATE_SELECTED,
    action: verbAction(STUDIO_VERB_IDS.DUPLICATE_SELECTED),
  },
  {
    id: 'advArrowToolAction',
    label: 'Select',
    realStudioLabel: 'Select',
    tab: 'HOME',
    group: 'Tools',
    extraTabs: [
      { tab: 'MODEL', group: 'Tools' },
      { tab: 'AVATAR', group: 'Tools' },
    ],
    icon: 'advArrowToolAction',
    shortcut: 'Ctrl+1',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_GIZMO_TOOL,
    eventId: 0,
    action: gizmoAction(0),
  },
  {
    id: 'advTranslateAction',
    label: 'Move',
    realStudioLabel: 'Move',
    tab: 'HOME',
    group: 'Tools',
    extraTabs: [
      { tab: 'MODEL', group: 'Tools' },
      { tab: 'AVATAR', group: 'Tools' },
    ],
    icon: 'advTranslateAction',
    shortcut: 'Ctrl+2',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_GIZMO_TOOL,
    eventId: 1,
    action: gizmoAction(1),
  },
  {
    id: 'resizeAction',
    label: 'Scale',
    realStudioLabel: 'Scale',
    tab: 'HOME',
    group: 'Tools',
    extraTabs: [
      { tab: 'MODEL', group: 'Tools' },
      { tab: 'AVATAR', group: 'Tools' },
    ],
    icon: 'resizeAction',
    shortcut: 'Ctrl+3',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_GIZMO_TOOL,
    eventId: 2,
    action: gizmoAction(2),
  },
  {
    id: 'advRotateAction',
    label: 'Rotate',
    realStudioLabel: 'Rotate',
    tab: 'HOME',
    group: 'Tools',
    extraTabs: [
      { tab: 'MODEL', group: 'Tools' },
      { tab: 'AVATAR', group: 'Tools' },
    ],
    icon: 'advRotateAction',
    shortcut: 'Ctrl+4',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_GIZMO_TOOL,
    eventId: 3,
    action: gizmoAction(3),
  },
  {
    id: 'draggerMode',
    label: 'Dragger Mode',
    realStudioLabel: 'Geometric / Physical',
    tab: 'HOME',
    group: 'Tools',
    extraTabs: [
      { tab: 'MODEL', group: 'Tools' },
      { tab: 'AVATAR', group: 'Tools' },
    ],
    icon: 'draggerMode',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOOL_GENERIC,
    action: verbAction(STUDIO_VERB_IDS.TOOL_GENERIC),
  },
  {
    id: 'toggleCollisionCheckAction',
    label: 'Collisions',
    realStudioLabel: 'Collisions',
    tab: 'HOME',
    group: 'Tools',
    extraTabs: [
      { tab: 'MODEL', group: 'Tools' },
      { tab: 'AVATAR', group: 'Tools' },
    ],
    icon: 'toggleCollisionCheckAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.COLLISIONS,
    action: verbAction(STUDIO_VERB_IDS.COLLISIONS),
  },
  {
    id: 'toggleJointCreationAction',
    label: 'Join Surfaces',
    realStudioLabel: 'Join Surfaces',
    tab: 'HOME',
    group: 'Tools',
    extraTabs: [
      { tab: 'MODEL', group: 'Tools' },
      { tab: 'AVATAR', group: 'Tools' },
    ],
    icon: 'toggleJointCreationAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.JOIN_SURFACES,
    action: verbAction(STUDIO_VERB_IDS.JOIN_SURFACES),
  },
  {
    id: 'toggleTerrainToolsDockAction',
    label: 'Editor',
    realStudioLabel: 'Editor (Terrain Editor)',
    tab: 'HOME',
    group: 'Terrain',
    icon: 'toggleTerrainToolsDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'terrain_editor',
    action: viewAction('terrain_editor', 'Opened Terrain Editor view'),
  },
  {
    id: 'luaToolboxAction',
    label: 'Toolbox',
    realStudioLabel: 'Toolbox',
    tab: 'HOME',
    group: 'Insert',
    extraTabs: [{ tab: 'VIEW', group: 'Show' }],
    icon: 'luaToolboxAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'toolbox',
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.toggleToolbox) ctx.toggleToolbox();
      else if (ctx.openView) ctx.openView('toolbox');
      else ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, 'Toggled Toolbox');
    },
  },
  {
    id: 'placePartAction',
    label: 'Part',
    realStudioLabel: 'Part',
    tab: 'HOME',
    group: 'Insert',
    extraTabs: [{ tab: 'MODEL', group: 'Parts' }],
    icon: 'placePartAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.INSERT_PART,
    action: verbAction(STUDIO_VERB_IDS.INSERT_PART),
  },
  {
    id: 'toggleUIMenuAction',
    label: 'UI',
    realStudioLabel: 'UI',
    tab: 'HOME',
    group: 'Insert',
    icon: 'toggleUIMenuAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'ScreenGui',
    action: insertAction('ScreenGui'),
  },
  {
    id: 'meshImporterAction',
    label: 'Import 3D',
    realStudioLabel: 'Import 3D',
    tab: 'HOME',
    group: 'File',
    extraTabs: [{ tab: 'AVATAR', group: 'File' }],
    icon: 'meshImporterAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'mesh_importer',
    action: viewAction('mesh_importer', 'Opened Import 3D view'),
  },
  {
    id: 'materialManagerAction',
    label: 'Material Manager',
    realStudioLabel: 'Material Manager',
    tab: 'HOME',
    group: 'Edit',
    extraTabs: [{ tab: 'MODEL', group: 'Parts' }],
    icon: 'materialManagerAction',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'material_picker',
    action: modalAction('material_picker', true),
  },
  {
    id: 'materialGeneratorAction',
    label: 'Material Generator',
    realStudioLabel: 'Material Generator',
    tab: 'HOME',
    group: 'Edit',
    icon: 'materialGeneratorAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'material_manager',
    action: viewAction('material_manager', 'Opened Material Manager & Generator view'),
  },
  {
    id: 'actionColorSelector',
    label: 'Color',
    realStudioLabel: 'Color',
    tab: 'HOME',
    group: 'Edit',
    extraTabs: [{ tab: 'MODEL', group: 'Parts' }],
    icon: 'actionColorSelector',
    enabled: true,
    enabledWhen: 'hasPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'color_picker',
    action: modalAction('color_picker', true),
  },
  {
    id: 'groupSelectionAction',
    label: 'Group',
    realStudioLabel: 'Group',
    tab: 'HOME',
    group: 'Edit',
    extraTabs: [{ tab: 'MODEL', group: 'Parts' }],
    icon: 'groupSelectionAction',
    shortcut: 'Ctrl+G',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.GROUP,
    action: verbAction(STUDIO_VERB_IDS.GROUP),
  },
  {
    id: 'lockAction',
    label: 'Lock',
    realStudioLabel: 'Lock',
    tab: 'HOME',
    group: 'Edit',
    extraTabs: [{ tab: 'MODEL', group: 'Parts' }],
    icon: 'lockAction',
    shortcut: 'Alt+L',
    enabled: true,
    enabledWhen: 'hasPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_LOCK,
    action: clientUiOrVerbAction('lockAction', STUDIO_VERB_IDS.TOGGLE_LOCK),
  },
  {
    id: 'anchorAction',
    label: 'Anchor',
    realStudioLabel: 'Anchor',
    tab: 'HOME',
    group: 'Edit',
    extraTabs: [{ tab: 'MODEL', group: 'Parts' }],
    icon: 'anchorAction',
    shortcut: 'Alt+A',
    enabled: true,
    enabledWhen: 'hasPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_ANCHOR,
    action: clientUiOrVerbAction('anchorAction', STUDIO_VERB_IDS.TOGGLE_ANCHOR),
  },
  {
    id: 'playGameActionGroup',
    label: 'Play',
    realStudioLabel: 'Play',
    tab: 'HOME',
    group: 'Test',
    extraTabs: [{ tab: 'TEST', group: 'Simulation' }],
    icon: 'simulationPlayAction',
    shortcut: 'F5',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PLAY_TOGGLE,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.launchPlayMode) ctx.launchPlayMode('play');
      else ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.PLAY_TOGGLE);
    },
  },
  {
    id: 'simulationToggleAccuratePlaySoloAction',
    label: 'Current',
    realStudioLabel: 'Current: Client / Server',
    tab: 'HOME',
    group: 'Test',
    extraTabs: [{ tab: 'TEST', group: 'Simulation' }],
    icon: 'simulationToggleAccuratePlaySoloAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.togglePlaySimContext) {
        ctx.togglePlaySimContext();
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, 'Switched Client/Server simulation context');
    },
  },
  {
    id: 'simulationResumeActionV2',
    label: 'Resume',
    realStudioLabel: 'Resume',
    tab: 'HOME',
    group: 'Test',
    extraTabs: [{ tab: 'TEST', group: 'Simulation' }],
    icon: '/studio-icons/ribbon_resume_32.png',
    shortcut: 'F5',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.RESUME_SIMULATION,
    action: verbAction(STUDIO_VERB_IDS.RESUME_SIMULATION),
  },
  {
    id: 'simulationResetAction',
    label: 'Stop',
    realStudioLabel: 'Stop',
    tab: 'HOME',
    group: 'Test',
    extraTabs: [{ tab: 'TEST', group: 'Simulation' }],
    icon: 'simulationResetAction',
    shortcut: 'Shift+F5',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.STOP_SIMULATION,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.stopPlayViewport) ctx.stopPlayViewport();
      ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.STOP_SIMULATION);
    },
  },
  {
    id: 'luaGameSettingsAction',
    label: 'Game Settings',
    realStudioLabel: 'Game Settings',
    tab: 'HOME',
    group: 'Settings',
    icon: 'luaGameSettingsAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'game_settings',
    viewId: 'game_settings',
    action: modalAction('game_settings'),
  },
  {
    id: 'startTeamTestAction',
    label: 'Team Test',
    realStudioLabel: 'Team Test',
    tab: 'HOME',
    group: 'Team Test',
    icon: 'startTeamTestAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TEAM_TEST,
    viewId: 'team_create',
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.TEAM_TEST);
      if (ctx.openView) ctx.openView('team_create');
    },
  },
  {
    id: 'cleanupTeamTestAction',
    label: 'Exit Game',
    realStudioLabel: 'Exit Game',
    tab: 'HOME',
    group: 'Team Test',
    icon: 'cleanupTeamTestAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.STOP_SIMULATION,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.stopPlayViewport) ctx.stopPlayViewport();
      ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.STOP_SIMULATION);
    },
  },

  /* ======================= MODEL TAB ======================= */
  {
    id: 'Transform',
    label: 'Transform',
    realStudioLabel: 'Transform',
    tab: 'MODEL',
    group: 'Tools',
    icon: 'Transform',
    shortcut: 'Ctrl+5',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_GIZMO_TOOL,
    eventId: 4,
    action: gizmoAction(4),
  },
  {
    id: 'toggleRotateGridAction',
    label: 'Rotate',
    realStudioLabel: 'Rotate (Snap to Grid)',
    tab: 'MODEL',
    group: 'Snap to Grid',
    extraTabs: [{ tab: 'AVATAR', group: 'Snap to Grid' }],
    icon: 'toggleRotateGridAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_SNAP_ROTATE,
    action: clientUiOrVerbAction('toggleRotateGridAction', STUDIO_VERB_IDS.TOGGLE_SNAP_ROTATE),
  },
  {
    id: 'toggleDragGridAction',
    label: 'Move',
    realStudioLabel: 'Move (Snap to Grid)',
    tab: 'MODEL',
    group: 'Snap to Grid',
    extraTabs: [{ tab: 'AVATAR', group: 'Snap to Grid' }],
    icon: 'toggleDragGridAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_SNAP_TO_GRID,
    action: clientUiOrVerbAction('toggleDragGridAction', STUDIO_VERB_IDS.TOGGLE_SNAP_TO_GRID),
  },
  {
    id: 'setRotateIncrementAction',
    label: 'Rotate Increment',
    realStudioLabel: 'Rotate Increment (Snap to Grid)',
    tab: 'MODEL',
    group: 'Snap to Grid',
    extraTabs: [{ tab: 'AVATAR', group: 'Snap to Grid' }],
    icon: '/studio-icons/ribbon_snap_rotate_16.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.CYCLE_ROTATE_INCREMENT,
    action: clientUiOrVerbAction('setRotateIncrementAction', STUDIO_VERB_IDS.CYCLE_ROTATE_INCREMENT),
  },
  {
    id: 'setDragGridIncrementAction',
    label: 'Move Increment',
    realStudioLabel: 'Move Increment (Snap to Grid)',
    tab: 'MODEL',
    group: 'Snap to Grid',
    extraTabs: [{ tab: 'AVATAR', group: 'Snap to Grid' }],
    icon: '/studio-icons/ribbon_snap_move_16.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.CYCLE_MOVE_INCREMENT,
    action: clientUiOrVerbAction('setDragGridIncrementAction', STUDIO_VERB_IDS.CYCLE_MOVE_INCREMENT),
  },
  {
    id: 'editPivotAction',
    label: 'Edit Pivot',
    realStudioLabel: 'Edit Pivot',
    tab: 'MODEL',
    group: 'Pivot',
    icon: 'editPivotAction',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_EDIT_PIVOT,
    action: clientUiOrVerbAction('editPivotAction', STUDIO_VERB_IDS.TOGGLE_EDIT_PIVOT),
  },
  {
    id: 'togglePivotSnapAction',
    label: 'Snap',
    realStudioLabel: 'Snap',
    tab: 'MODEL',
    group: 'Pivot',
    size: 'small',
    icon: 'togglePivotSnapAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('togglePivotSnapAction', 'Toggled Pivot Snap'),
  },
  {
    id: 'clearPivotAction',
    label: 'Reset',
    realStudioLabel: 'Reset',
    tab: 'MODEL',
    group: 'Pivot',
    size: 'small',
    icon: 'clearPivotAction',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.CLEAR_PIVOT_OFFSET,
    action: clientUiOrVerbAction('clearPivotAction', STUDIO_VERB_IDS.CLEAR_PIVOT_OFFSET),
  },
  {
    id: 'alignToolAction',
    label: 'Align Tool',
    realStudioLabel: 'Align Tool',
    tab: 'MODEL',
    group: 'Alignment',
    icon: 'alignToolAction',
    enabled: true,
    enabledWhen: 'hasPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'align_tool',
    action: modalAction('align_tool'),
  },
  {
    id: 'RobloxUIEditor',
    label: 'UI Editor',
    realStudioLabel: 'UI Editor',
    tab: 'MODEL',
    group: 'UI',
    icon: '/studio-icons/ribbon_ui_32.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'ScreenGui',
    action: insertAction('ScreenGui'),
  },
  {
    id: 'unionSelectionAction',
    label: 'Union',
    realStudioLabel: 'Union',
    tab: 'MODEL',
    group: 'Solid Modeling',
    icon: 'unionSelectionAction',
    shortcut: 'Ctrl+Shift+G',
    enabled: true,
    enabledWhen: 'multiPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.UNION_SELECTED,
    action: clientUiOrVerbAction('unionSelectionAction', STUDIO_VERB_IDS.UNION_SELECTED),
  },
  {
    id: 'intersectSelectionAction',
    label: 'Intersect',
    realStudioLabel: 'Intersect',
    tab: 'MODEL',
    group: 'Solid Modeling',
    icon: 'intersectSelectionAction',
    enabled: true,
    enabledWhen: 'multiPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.INTERSECT_SELECTED,
    action: clientUiOrVerbAction('intersectSelectionAction', STUDIO_VERB_IDS.INTERSECT_SELECTED),
  },
  {
    id: 'negateSelectionAction',
    label: 'Negate',
    realStudioLabel: 'Negate',
    tab: 'MODEL',
    group: 'Solid Modeling',
    icon: 'negateSelectionAction',
    shortcut: 'Ctrl+Shift+N',
    enabled: true,
    enabledWhen: 'hasPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.NEGATE_SELECTED,
    action: clientUiOrVerbAction('negateSelectionAction', STUDIO_VERB_IDS.NEGATE_SELECTED),
  },
  {
    id: 'separateSelectionAction',
    label: 'Separate',
    realStudioLabel: 'Separate',
    tab: 'MODEL',
    group: 'Solid Modeling',
    icon: 'separateSelectionAction',
    shortcut: 'Ctrl+Shift+U',
    enabled: true,
    enabledWhen: 'hasUnionSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.SEPARATE_SELECTED,
    action: clientUiOrVerbAction('separateSelectionAction', STUDIO_VERB_IDS.SEPARATE_SELECTED),
  },
  {
    id: 'createConstraintAction',
    label: 'Create',
    realStudioLabel: 'Create (Constraint)',
    tab: 'MODEL',
    group: 'Constraints',
    icon: 'createConstraintAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'WeldConstraint',
    action: insertAction('WeldConstraint'),
  },
  {
    id: 'showWeldsAction',
    label: 'Show Welds',
    realStudioLabel: 'Show Welds',
    tab: 'MODEL',
    group: 'Constraints',
    size: 'small',
    icon: 'showWeldsAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_SHOW_WELDS,
    action: clientUiOrVerbAction('showWeldsAction', STUDIO_VERB_IDS.TOGGLE_SHOW_WELDS),
  },
  {
    id: 'showConstraintDetailsAction',
    label: 'Constraint Details',
    realStudioLabel: 'Constraint Details',
    tab: 'MODEL',
    group: 'Constraints',
    size: 'small',
    icon: 'showConstraintDetailsAction',
    shortcut: 'Alt+D',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_SHOW_CONSTRAINT_DETAILS,
    action: clientUiOrVerbAction('showConstraintDetailsAction', STUDIO_VERB_IDS.TOGGLE_SHOW_CONSTRAINT_DETAILS),
  },
  {
    id: 'constraintDrawOnTopAction',
    label: 'Draw On Top',
    realStudioLabel: 'Draw On Top',
    tab: 'MODEL',
    group: 'Constraints',
    size: 'small',
    icon: '/studio-icons/ribbon_drawontop_32.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_CONSTRAINT_DRAW_ON_TOP,
    action: clientUiOrVerbAction('constraintDrawOnTopAction', STUDIO_VERB_IDS.TOGGLE_CONSTRAINT_DRAW_ON_TOP),
  },
  {
    id: 'constraintGizmoScaleAction',
    label: 'Scale',
    realStudioLabel: 'Scale (Constraint Gizmo)',
    tab: 'MODEL',
    group: 'Constraints',
    size: 'small',
    icon: '/studio-icons/ribbon_constraintdetails_32.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.CYCLE_CONSTRAINT_GIZMO_SCALE,
    action: clientUiOrVerbAction('constraintGizmoScaleAction', STUDIO_VERB_IDS.CYCLE_CONSTRAINT_GIZMO_SCALE),
  },
  {
    id: 'actionParticleEffects',
    label: 'Effects',
    realStudioLabel: 'Effects',
    tab: 'MODEL',
    group: 'Gameplay',
    icon: 'actionParticleEffects',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'ParticleEmitter',
    action: insertAction('ParticleEmitter'),
  },
  {
    id: 'insertBasicObject',
    label: 'Spawn',
    realStudioLabel: 'Spawn',
    tab: 'MODEL',
    group: 'Gameplay',
    icon: '/studio-icons/ribbon_spawn_32.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'SpawnLocation',
    action: insertAction('SpawnLocation'),
  },
  {
    id: 'toggleBasicObjectsDockAction',
    label: 'Insert Object',
    realStudioLabel: 'Insert Object',
    tab: 'MODEL',
    group: 'Advanced',
    icon: 'toggleBasicObjectsDockAction',
    shortcut: 'Ctrl+I',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'insert_object',
    action: modalAction('insert_object'),
  },
  {
    id: 'insertModelAction',
    label: 'Model',
    realStudioLabel: 'Model',
    tab: 'MODEL',
    group: 'Advanced',
    icon: 'insertModelAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'Model',
    action: insertAction('Model'),
  },
  {
    id: 'insertServiceAction',
    label: 'Service',
    realStudioLabel: 'Service',
    tab: 'MODEL',
    group: 'Advanced',
    icon: 'insertServiceAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'insert_service',
    action: modalAction('insert_service'),
  },
  {
    id: 'collisionGroupsEditorAction',
    label: 'Collision Groups',
    realStudioLabel: 'Collision Groups',
    tab: 'MODEL',
    group: 'Advanced',
    icon: 'collisionGroupsEditorAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'collision_groups',
    action: modalAction('collision_groups'),
  },
  {
    id: 'executeScriptAction',
    label: 'Run Script',
    realStudioLabel: 'Run Script',
    tab: 'MODEL',
    group: 'Advanced',
    icon: 'executeScriptAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.EXECUTE_SCRIPT,
    action: clientUiOrVerbAction('executeScriptAction', STUDIO_VERB_IDS.EXECUTE_SCRIPT),
  },

  /* ======================= AVATAR TAB ======================= */
  {
    id: 'layeredClothingEditorAction',
    label: 'Accessory Fitting Tool',
    realStudioLabel: 'Accessory Fitting Tool',
    tab: 'AVATAR',
    group: 'Accessory',
    icon: 'layeredClothingEditorAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'layered_clothing_editor',
    action: viewAction('layered_clothing_editor', 'Opened Accessory Fitting Tool view'),
  },
  {
    id: 'createAccessoryAction',
    label: 'Accessory',
    realStudioLabel: 'Accessory',
    tab: 'AVATAR',
    group: 'Accessory',
    icon: 'createAccessoryAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'Accessory',
    action: insertAction('Accessory'),
  },
  {
    id: 'rigBuilderAction',
    label: 'Rig Builder',
    realStudioLabel: 'Rig Builder',
    tab: 'AVATAR',
    group: 'Rig',
    icon: 'rigBuilderAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'rig_builder',
    action: modalAction('rig_builder'),
  },
  {
    id: 'animationEditorAction',
    label: 'Animation Editor',
    realStudioLabel: 'Animation Editor',
    tab: 'AVATAR',
    group: 'Animation',
    icon: 'animationEditorAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'animation_editor',
    action: viewAction('animation_editor', 'Opened Animation Editor view'),
  },
  {
    id: 'r15migratorAction',
    label: 'R15 Migrator',
    realStudioLabel: 'R15 Migrator',
    tab: 'AVATAR',
    group: 'Avatar Unification',
    icon: 'r15migratorAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'r15_migrator',
    action: viewAction('r15_migrator', 'Opened R15 Migrator view'),
  },
  {
    id: 'robloxClassicAction',
    label: 'Avatar Setup',
    realStudioLabel: 'Avatar Setup',
    tab: 'AVATAR',
    group: 'Avatar Unification',
    icon: 'robloxClassicAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'avatar_setup',
    action: viewAction('avatar_setup', 'Opened Avatar Setup view'),
  },

  /* ======================= TEST TAB ======================= */
  {
    id: 'simulationPauseActionV2',
    label: 'Pause',
    realStudioLabel: 'Pause',
    tab: 'TEST',
    group: 'Simulation',
    icon: 'simulationPauseActionV2',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PAUSE_SIMULATION,
    action: verbAction(STUDIO_VERB_IDS.PAUSE_SIMULATION),
  },
  {
    id: 'startServerAndPlayersAction',
    label: 'Start',
    realStudioLabel: 'Start',
    tab: 'TEST',
    group: 'Clients and Servers',
    icon: 'startServerAndPlayersAction',
    shortcut: 'F7',
    enabled: true,
    status: 'WORKING',
    viewId: 'test_servers',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PLAY_TOGGLE,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.openView) ctx.openView('test_servers');
      if (ctx.launchPlayMode) ctx.launchPlayMode('play');
      else ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.PLAY_TOGGLE);
    },
  },
  {
    id: 'serverMode',
    label: 'Server',
    realStudioLabel: 'Local Server',
    tab: 'TEST',
    group: 'Clients and Servers',
    icon: 'serverMode',
    enabled: true,
    status: 'WORKING',
    viewId: 'test_servers',
    action: viewAction('test_servers', 'Toggled Local Server mode'),
  },
  {
    id: 'playersMode',
    label: 'Players',
    realStudioLabel: '1 Player / 2 Players ...',
    tab: 'TEST',
    group: 'Clients and Servers',
    icon: 'playersMode',
    enabled: true,
    status: 'WORKING',
    viewId: 'test_servers',
    action: viewAction('test_servers', 'Cycled test player count'),
  },
  {
    id: 'cleanupServersAndPlayersAction',
    label: 'Cleanup',
    realStudioLabel: 'Cleanup',
    tab: 'TEST',
    group: 'Clients and Servers',
    icon: 'cleanupServersAndPlayersAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.STOP_SIMULATION,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.stopPlayViewport) ctx.stopPlayViewport();
      ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.STOP_SIMULATION);
    },
  },
  {
    id: 'deviceEmulatorToggleAction',
    label: 'Device',
    realStudioLabel: 'Device',
    tab: 'TEST',
    group: 'Emulation',
    icon: 'deviceEmulatorToggleAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_DEVICE_EMULATOR,
    action: clientUiOrVerbAction('deviceEmulatorToggleAction', STUDIO_VERB_IDS.TOGGLE_DEVICE_EMULATOR),
  },
  {
    id: 'playerEmulatorToggleAction',
    label: 'Player',
    realStudioLabel: 'Player',
    tab: 'TEST',
    group: 'Emulation',
    icon: 'playerEmulatorToggleAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_PLAYER_EMULATOR,
    action: clientUiOrVerbAction('playerEmulatorToggleAction', STUDIO_VERB_IDS.TOGGLE_PLAYER_EMULATOR),
  },
  {
    id: 'audioToggleAction',
    label: 'Mute',
    realStudioLabel: 'Mute',
    tab: 'TEST',
    group: 'Audio',
    icon: '/studio-icons/ribbon_mute_32.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_AUDIO_MUTE,
    action: clientUiOrVerbAction('audioToggleAction', STUDIO_VERB_IDS.TOGGLE_AUDIO_MUTE),
  },

  /* ======================= VIEW TAB ======================= */
  {
    id: 'toggleObjectExplorerDockAction',
    label: 'Explorer',
    realStudioLabel: 'Explorer',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleObjectExplorerDockAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_EXPLORER,
    viewId: 'explorer',
    action: verbAction(STUDIO_VERB_IDS.TOGGLE_EXPLORER),
  },
  {
    id: 'togglePropertiesDockAction',
    label: 'Properties',
    realStudioLabel: 'Properties',
    tab: 'VIEW',
    group: 'Show',
    icon: 'togglePropertiesDockAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_PROPERTIES,
    viewId: 'properties',
    action: verbAction(STUDIO_VERB_IDS.TOGGLE_PROPERTIES),
  },
  {
    id: 'toggleAssetManagerDockAction',
    label: 'Asset Manager',
    realStudioLabel: 'Asset Manager',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleAssetManagerDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'asset_manager',
    action: viewAction('asset_manager', 'Toggled Asset Manager'),
  },
  {
    id: 'objectBrowserAction',
    label: 'Object Browser',
    realStudioLabel: 'Object Browser',
    tab: 'VIEW',
    group: 'Show',
    icon: 'objectBrowserAction',
    shortcut: 'Ctrl+Shift+B',
    enabled: true,
    status: 'WORKING',
    viewId: 'object_browser',
    action: viewAction('object_browser', 'Toggled Object Browser'),
  },
  {
    id: 'toggleOutputWindowDockAction',
    label: 'Output',
    realStudioLabel: 'Output',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleOutputWindowDockAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_OUTPUT,
    viewId: 'output',
    action: verbAction(STUDIO_VERB_IDS.TOGGLE_OUTPUT),
  },
  {
    id: 'toggleScriptAnalysisDockAction',
    label: 'Script Analysis',
    realStudioLabel: 'Script Analysis',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleScriptAnalysisDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'script_analysis',
    action: viewAction('script_analysis', 'Toggled Script Analysis'),
  },
  {
    id: 'toggleCodeSnippetsDockAction',
    label: 'Code Snippets',
    realStudioLabel: 'Code Snippets',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleCodeSnippetsDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'code_snippets',
    action: viewAction('code_snippets', 'Toggled Code Snippets'),
  },
  {
    id: 'viewCommandBarAction',
    label: 'Command Bar',
    realStudioLabel: 'Command Bar',
    tab: 'VIEW',
    group: 'Show',
    icon: 'viewCommandBarAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_COMMAND_BAR,
    viewId: 'command_bar',
    action: verbAction(STUDIO_VERB_IDS.TOGGLE_COMMAND_BAR),
  },
  {
    id: 'toggleDiagnosticsDockAction',
    label: 'Diagnostics',
    realStudioLabel: 'Diagnostics',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleDiagnosticsDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'diagnostics',
    action: viewAction('diagnostics', 'Toggled Diagnostics'),
  },
  {
    id: 'toggleTaskSchedulerDockAction',
    label: 'Task Scheduler',
    realStudioLabel: 'Task Scheduler',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleTaskSchedulerDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'task_scheduler',
    action: viewAction('task_scheduler', 'Toggled Task Scheduler'),
  },
  {
    id: 'toggleScriptPerformanceDockAction',
    label: 'Script Performance',
    realStudioLabel: 'Script Performance',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleScriptPerformanceDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'script_performance',
    action: viewAction('script_performance', 'Toggled Script Performance'),
  },
  {
    id: 'toggleFindReplaceWidgetAction',
    label: 'Find All / Replace All',
    realStudioLabel: 'Find All / Replace All',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleFindReplaceWidgetAction',
    shortcut: 'Ctrl+Shift+F',
    enabled: true,
    status: 'WORKING',
    viewId: 'find_replace',
    action: viewAction('find_replace', 'Toggled Find All / Replace'),
  },
  {
    id: 'toggleTeamCreateDockAction',
    label: 'Team Create',
    realStudioLabel: 'Team Create',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleTeamCreateDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'team_create',
    action: viewAction('team_create', 'Opened Team Create view'),
  },
  {
    id: 'toggleScriptRecoveryDockAction',
    label: 'Script Recovery',
    realStudioLabel: 'Script Recovery',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleScriptRecoveryDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'script_recovery',
    action: viewAction('script_recovery', 'Opened Script Recovery view'),
  },
  {
    id: 'toggleTerrainToolsDockAliasAction',
    label: 'Terrain Editor',
    realStudioLabel: 'Terrain Editor',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleTerrainToolsDockAction',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggleTerrainToolsDockAction',
    viewId: 'terrain_editor',
    action: viewAction('terrain_editor', 'Opened Terrain Editor view'),
  },
  {
    id: 'toggleDraftsDockAction',
    label: 'Drafts',
    realStudioLabel: 'Drafts',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleDraftsDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'drafts',
    action: viewAction('drafts', 'Opened Drafts view'),
  },
  {
    id: 'toggleChatDockAction',
    label: 'Chat',
    realStudioLabel: 'Chat',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleChatDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'team_chat',
    action: viewAction('team_chat', 'Opened Team Chat view'),
  },
  {
    id: 'toggleStudioInternalDebuggerDockAction',
    label: 'Internal Debugger',
    realStudioLabel: 'Internal Debugger',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleStudioInternalDebuggerDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'internal_debugger',
    action: viewAction('internal_debugger', 'Opened Internal Debugger view'),
  },
  {
    id: 'toggleTagEditorDockAction',
    label: 'Tag Editor',
    realStudioLabel: 'Tag Editor',
    tab: 'VIEW',
    group: 'Show',
    icon: 'toggleTagEditorDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'tag_editor',
    action: viewAction('tag_editor', 'Toggled Tag Editor'),
  },
  {
    id: 'callStackDockWidgetActionV2',
    label: 'Call Stack',
    realStudioLabel: 'Call Stack',
    tab: 'VIEW',
    group: 'Show',
    icon: '/studio-icons/ribbon_callstack_32.png',
    enabled: true,
    status: 'WORKING',
    viewId: 'call_stack',
    action: viewAction('call_stack', 'Toggled Call Stack'),
  },
  {
    id: 'breakpointsDockWidgetActionV2',
    label: 'Breakpoints',
    realStudioLabel: 'Breakpoints',
    tab: 'VIEW',
    group: 'Show',
    icon: '/studio-icons/ribbon_breakpoints_32.png',
    enabled: true,
    status: 'WORKING',
    viewId: 'breakpoints',
    action: viewAction('breakpoints', 'Toggled Breakpoints'),
  },
  {
    id: 'watchDockWidgetActionV2',
    label: 'Watch',
    realStudioLabel: 'Watch',
    tab: 'VIEW',
    group: 'Show',
    icon: '/studio-icons/ribbon_watch_32.png',
    enabled: true,
    status: 'WORKING',
    viewId: 'watch',
    action: viewAction('watch', 'Toggled Watch'),
  },
  {
    id: 'remoteDebugDockWidgetAction',
    label: 'Remote Debugger',
    realStudioLabel: 'Remote Debugger',
    tab: 'VIEW',
    group: 'Show',
    icon: 'remoteDebugDockWidgetAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'remote_debugger',
    action: viewAction('remote_debugger', 'Toggled Remote Debugger'),
  },
  {
    id: 'layoutMenu',
    label: 'Layouts',
    realStudioLabel: 'Layouts',
    tab: 'VIEW',
    group: 'Layouts',
    icon: 'layoutMenu',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('layoutMenu', 'Reset Studio layout to default'),
  },
  {
    id: 'viewSelectorAction',
    label: 'View Selector',
    realStudioLabel: 'View Selector',
    tab: 'VIEW',
    group: 'Actions',
    icon: 'viewSelectorAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_VIEW_SELECTOR,
    action: clientUiOrVerbAction('viewSelectorAction', STUDIO_VERB_IDS.TOGGLE_VIEW_SELECTOR),
  },
  {
    id: 'toggleGlobalWindControlDockAction',
    label: 'Global Wind',
    realStudioLabel: 'Global Wind',
    tab: 'VIEW',
    group: 'Actions',
    icon: 'toggleGlobalWindControlDockAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'global_wind',
    action: viewAction('global_wind', 'Toggled Global Wind'),
  },
  {
    id: 'actionFullScreen',
    label: 'Full Screen',
    realStudioLabel: 'Full Screen',
    tab: 'VIEW',
    group: 'Actions',
    icon: '/studio-icons/ribbon_fullscreen_32.png',
    shortcut: 'F11',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_FULL_SCREEN,
    action: clientUiOrVerbAction('actionFullScreen', STUDIO_VERB_IDS.TOGGLE_FULL_SCREEN),
  },
  {
    id: 'screenShotAction',
    label: 'Screen Shot',
    realStudioLabel: 'Screen Shot',
    tab: 'VIEW',
    group: 'Actions',
    icon: '/studio-icons/ribbon_screenshot_32.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TAKE_SCREENSHOT,
    action: clientUiOrVerbAction('screenShotAction', STUDIO_VERB_IDS.TAKE_SCREENSHOT),
  },
  {
    id: 'toggleVideoRecordAction',
    label: 'Record Video',
    realStudioLabel: 'Record Video',
    tab: 'VIEW',
    group: 'Actions',
    icon: '/studio-icons/ribbon_videorecord_32.png',
    shortcut: 'F12',
    enabled: true,
    status: 'WORKING',
    viewId: 'video_recorder',
    action: viewAction('video_recorder', 'Opened Video Recorder view'),
  },
  {
    id: 'gridSizeToTwoAction',
    label: '2 Studs',
    realStudioLabel: '2 Studs',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'gridSizeToTwoAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.GRID_SIZE_2,
    action: clientUiOrVerbAction('gridSizeToTwoAction', STUDIO_VERB_IDS.GRID_SIZE_2),
  },
  {
    id: 'gridSizeToFourAction',
    label: '4 Studs',
    realStudioLabel: '4 Studs',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'gridSizeToFourAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.GRID_SIZE_4,
    action: clientUiOrVerbAction('gridSizeToFourAction', STUDIO_VERB_IDS.GRID_SIZE_4),
  },
  {
    id: 'gridSizeToSixteenAction',
    label: '16 Studs',
    realStudioLabel: '16 Studs',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'gridSizeToSixteenAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.GRID_SIZE_16,
    action: clientUiOrVerbAction('gridSizeToSixteenAction', STUDIO_VERB_IDS.GRID_SIZE_16),
  },
  {
    id: 'toggle3DGridAction',
    label: 'Show Grid',
    realStudioLabel: 'Show Grid',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'toggle3DGridAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_SHOW_GRID,
    action: clientUiOrVerbAction('toggle3DGridAction', STUDIO_VERB_IDS.TOGGLE_SHOW_GRID),
  },
  {
    id: 'toggleGridMaterialAction',
    label: 'Grid Material',
    realStudioLabel: 'Grid Material',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'toggleGridMaterialAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_GRID_MATERIAL,
    action: clientUiOrVerbAction('toggleGridMaterialAction', STUDIO_VERB_IDS.TOGGLE_GRID_MATERIAL),
  },
  {
    id: 'toggleWireframeRenderingAction',
    label: 'Wireframe Rendering',
    realStudioLabel: 'Wireframe Rendering',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'toggleWireframeRenderingAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_WIREFRAME_RENDERING,
    action: clientUiOrVerbAction('toggleWireframeRenderingAction', STUDIO_VERB_IDS.TOGGLE_WIREFRAME_RENDERING),
  },
  {
    id: 'toggleUIVisibilityAction',
    label: 'UI Visibility',
    realStudioLabel: 'UI Visibility',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'toggleUIVisibilityAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_UI_VISIBILITY,
    action: clientUiOrVerbAction('toggleUIVisibilityAction', STUDIO_VERB_IDS.TOGGLE_UI_VISIBILITY),
  },
  {
    id: 'switchWindowsMenu',
    label: 'Switch Windows',
    realStudioLabel: 'Switch Windows',
    tab: 'VIEW',
    group: 'Settings',
    icon: '/studio-icons/ribbon_switchwindows_32.png',
    shortcut: 'Ctrl+Tab',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('switchWindowsMenu', 'Switched active document window'),
  },
  {
    id: 'DEPRECATED_toggleBoundingBoxVisibilityAction',
    label: 'Bounding Boxes',
    realStudioLabel: 'Bounding Boxes',
    tab: 'VIEW',
    group: 'Settings',
    icon: '/studio-icons/ribbon_showboundingboxes_32.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_BOUNDING_BOXES,
    action: clientUiOrVerbAction('DEPRECATED_toggleBoundingBoxVisibilityAction', STUDIO_VERB_IDS.TOGGLE_BOUNDING_BOXES),
  },
  {
    id: 'selectionRenderModeGroup',
    label: 'Selection Style',
    realStudioLabel: 'Studio.App.RobloxRibbonMainWindow.SelectionRendering',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'selectionRenderModeGroup',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: selectionRenderModeAction(),
  },
  {
    id: 'testStatsAction',
    label: 'Stats',
    realStudioLabel: 'Stats',
    tab: 'VIEW',
    group: 'Stats',
    icon: 'testStatsAction',
    shortcut: 'Shift+F1',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('testStatsAction', 'Logged Stats snapshot'),
  },
  {
    id: 'testRenderStatsAction',
    label: 'Render',
    realStudioLabel: 'Render',
    tab: 'VIEW',
    group: 'Stats',
    icon: 'testRenderStatsAction',
    shortcut: 'Shift+F2',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('testRenderStatsAction', 'Logged Render stats'),
  },
  {
    id: 'testPhysicsStatsAction',
    label: 'Physics',
    realStudioLabel: 'Physics',
    tab: 'VIEW',
    group: 'Stats',
    icon: 'testPhysicsStatsAction',
    shortcut: 'Shift+F4',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('testPhysicsStatsAction', 'Logged Physics stats'),
  },
  {
    id: 'testNetworkStatsAction',
    label: 'Network',
    realStudioLabel: 'Network',
    tab: 'VIEW',
    group: 'Stats',
    icon: 'testNetworkStatsAction',
    shortcut: 'Shift+F3',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('testNetworkStatsAction', 'Logged Network stats'),
  },
  {
    id: 'testSummaryStatsAction',
    label: 'Summary',
    realStudioLabel: 'Summary',
    tab: 'VIEW',
    group: 'Stats',
    icon: 'testSummaryStatsAction',
    shortcut: 'Ctrl+Shift+F5',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('testSummaryStatsAction', 'Logged Summary stats'),
  },
  {
    id: 'testClearStatsAction',
    label: 'Clear',
    realStudioLabel: 'Clear',
    tab: 'VIEW',
    group: 'Stats',
    icon: 'testClearStatsAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('testClearStatsAction', 'Cleared stats overlay'),
  },

  /* ======================= PLUGINS TAB ======================= */
  {
    id: 'managePluginsAction',
    label: 'Manage Plugins',
    realStudioLabel: 'Manage Plugins',
    tab: 'PLUGINS',
    group: 'Tools',
    icon: 'managePluginsAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'manage_plugins',
    viewId: 'plugins',
    action: modalAction('manage_plugins'),
  },
  {
    id: 'openPluginsFolderAction',
    label: 'Plugins Folder',
    realStudioLabel: 'Plugins Folder',
    tab: 'PLUGINS',
    group: 'Tools',
    icon: 'openPluginsFolderAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'manage_plugins',
    viewId: 'plugins',
    action: modalAction('manage_plugins'),
  },

  /* ======================= ADDITIONAL REAL STUDIO 0.578 ITEMS ======================= */
  {
    id: 'packageManagerAction',
    label: 'Package Manager',
    realStudioLabel: 'Package Link / Packages (Toolbox & Explorer)',
    tab: 'VIEW',
    group: 'Show',
    icon: '/studio-icons/shared_packages.png',
    enabled: true,
    status: 'WORKING',
    viewId: 'package_manager',
    action: viewAction('package_manager', 'Opened Package Manager view'),
  },
  {
    id: 'gameSecuritySettingsAction',
    label: 'Security',
    realStudioLabel: 'Game Settings > Security',
    tab: 'HOME',
    group: 'Settings',
    icon: 'luaGameSettingsAction',
    enabled: true,
    status: 'WORKING',
    viewId: 'game_settings',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'game_settings',
    action: modalAction('game_settings'),
  },
  {
    id: 'scriptMenuFindAction',
    label: 'Find',
    realStudioLabel: 'Find (SCRIPT contextual tab)',
    tab: 'SCRIPT',
    group: 'Find',
    icon: '/studio-icons/ribbon_find_32.png',
    shortcut: 'Ctrl+F',
    enabled: true,
    status: 'WORKING',
    viewId: 'find_replace',
    action: viewAction('find_replace', 'Opened Find / Replace'),
  },
  {
    id: 'scriptMenuGoToLineAction',
    label: 'Go to Line',
    realStudioLabel: 'Go to Line (SCRIPT contextual tab)',
    tab: 'SCRIPT',
    group: 'Find',
    icon: '/studio-icons/ribbon_gotoline_32.png',
    shortcut: 'Ctrl+G',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.scriptGoToLine) {
        ctx.scriptGoToLine();
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, 'Go to Line requested');
    },
  },
  {
    id: 'scriptMenuCommentSelectionAction',
    label: 'Comment Selection',
    realStudioLabel: 'Comment Selection (SCRIPT contextual tab)',
    tab: 'SCRIPT',
    group: 'Edit',
    icon: '/studio-icons/ribbon_formatselection_32.png',
    shortcut: 'Ctrl+/',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.scriptCommentSelection) {
        ctx.scriptCommentSelection();
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, 'Comment Selection requested');
    },
  },
  {
    id: 'scriptMenuFormatDocumentAction',
    label: 'Format Document',
    realStudioLabel: 'Format Document (SCRIPT contextual tab)',
    tab: 'SCRIPT',
    group: 'Edit',
    icon: '/studio-icons/ribbon_formatdocument_32.png',
    shortcut: 'Alt+Shift+F',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.scriptFormatDocument) {
        ctx.scriptFormatDocument();
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, 'Format Document requested');
    },
  },
  {
    id: 'fileSaveToRobloxAction',
    label: 'Save to Roblox',
    realStudioLabel: 'Save to Roblox... (File Backstage)',
    tab: 'FILE',
    group: 'Save',
    icon: '/studio-icons/file_save.png',
    shortcut: 'Alt+Shift+S',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'save_to_roblox',
    action: modalAction('save_to_roblox'),
  },
  {
    id: 'filePublishToRobloxAsAction',
    label: 'Publish to Roblox As...',
    realStudioLabel: 'Publish to Roblox As... (File Backstage)',
    tab: 'FILE',
    group: 'Publish',
    icon: '/studio-icons/file_publishas.png',
    shortcut: 'Alt+Shift+P',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'publish_to_roblox',
    action: modalAction('publish_to_roblox'),
  },
  {
    id: 'fileDownloadCopyAction',
    label: 'Download a Copy',
    realStudioLabel: 'Download a Copy... (File Backstage)',
    tab: 'FILE',
    group: 'Save',
    icon: '/studio-icons/file_downloadcopy.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.MARK_SAVED,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.downloadPlaceCopy) {
        ctx.downloadPlaceCopy();
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.MARK_SAVED, 0, 'Downloaded local .rbxl copy');
    },
  },
  {
    id: 'fileClosePlaceAction',
    label: 'Close Place',
    realStudioLabel: 'Close Place (File Backstage)',
    tab: 'FILE',
    group: 'File',
    icon: '/studio-icons/file_close.png',
    shortcut: 'Ctrl+W',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.CLOSE_PLACE,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      ctx.dispatchEvent(STUDIO_EVENT_IDS.CLOSE_PLACE, 0);
    },
  },

  /* ======================= STUDIO 0.751 SYSTEM MENU (SystemMenu.xml / StartPageSystemMenu.xml) ======================= */
  {
    id: 'fileNewAction',
    label: 'New',
    realStudioLabel: 'New (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'File',
    icon: '/studio-icons/file_new.png',
    shortcut: 'Ctrl+N',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('fileNewAction', 'Created new place'),
  },
  {
    id: 'fileOpenAction',
    label: 'Open from File...',
    realStudioLabel: 'Open from File... (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'File',
    icon: '/studio-icons/file_openfile.png',
    shortcut: 'Ctrl+O',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('fileOpenAction', 'Open place from file'),
  },
  {
    id: 'fileOpenRecentAction',
    label: 'Open Recent',
    realStudioLabel: 'Open Recent (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'File',
    icon: '/studio-icons/file_openrecent.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('fileOpenRecentAction', 'Opened recent places list'),
  },
  {
    id: 'placeCloseAction',
    label: 'Close Place',
    realStudioLabel: 'Close Place (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'File',
    icon: '/studio-icons/file_close.png',
    shortcut: 'Ctrl+W',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'fileClosePlaceAction',
    eventKind: STUDIO_EVENT_IDS.CLOSE_PLACE,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      ctx.dispatchEvent(STUDIO_EVENT_IDS.CLOSE_PLACE, 0);
    },
  },
  {
    id: 'exportPlaceAction',
    label: 'Export as .obj...',
    realStudioLabel: 'Export Place... (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Import / Export',
    icon: '/studio-icons/file_downloadcopy.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'export_place',
    action: modalAction('export_place'),
  },
  {
    id: 'fileSaveAction',
    label: 'Save to File',
    realStudioLabel: 'Save to File (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Save',
    icon: '/studio-icons/file_save.png',
    shortcut: 'Ctrl+S',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.MARK_SAVED,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.invokeUiAction) {
        ctx.invokeUiAction('fileSaveAction');
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.MARK_SAVED, 0, 'Saved place to file');
    },
  },
  {
    id: 'fileSaveAsAction',
    label: 'Save to File As...',
    realStudioLabel: 'Save to File As... (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Save',
    icon: '/studio-icons/file_saveas.png',
    shortcut: 'Ctrl+Shift+S',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.MARK_SAVED,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.invokeUiAction) {
        ctx.invokeUiAction('fileSaveAsAction');
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.MARK_SAVED, 0, 'Saved place copy to file');
    },
  },
  {
    id: 'savePlaceToRobloxAction',
    label: 'Save to Roblox',
    realStudioLabel: 'Save to Roblox (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Save',
    icon: '/studio-icons/file_save.png',
    shortcut: 'Alt+Shift+S',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'fileSaveToRobloxAction',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'save_to_roblox',
    action: modalAction('save_to_roblox'),
  },
  {
    id: 'savePlaceToRobloxAsAction',
    label: 'Save to Roblox As...',
    realStudioLabel: 'Save to Roblox As... (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Save',
    icon: '/studio-icons/file_saveas.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'save_to_roblox',
    action: modalAction('save_to_roblox'),
  },
  {
    id: 'publishToRobloxAction',
    label: 'Publish to Roblox',
    realStudioLabel: 'Publish to Roblox (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Publish',
    icon: '/studio-icons/file_publish.png',
    shortcut: 'Alt+P',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'publish_to_roblox',
    action: modalAction('publish_to_roblox'),
  },
  {
    id: 'publishToRobloxAsAction',
    label: 'Publish to Roblox As...',
    realStudioLabel: 'Publish to Roblox As... (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Publish',
    icon: '/studio-icons/file_publishas.png',
    shortcut: 'Alt+Shift+P',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'filePublishToRobloxAsAction',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'publish_to_roblox',
    action: modalAction('publish_to_roblox'),
  },
  {
    id: 'downloadPlaceCopyAction',
    label: 'Download a Copy',
    realStudioLabel: 'Download a Copy (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Save',
    icon: '/studio-icons/file_downloadcopy.png',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'fileDownloadCopyAction',
    eventKind: STUDIO_EVENT_IDS.MARK_SAVED,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.downloadPlaceCopy) {
        ctx.downloadPlaceCopy();
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.MARK_SAVED, 0, 'Downloaded local .rbxl copy');
    },
  },
  {
    id: 'gameSettingsAction',
    label: 'Game Settings',
    realStudioLabel: 'Game Settings (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Settings',
    icon: '/studio-icons/file_gamesettings.png',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'luaGameSettingsAction',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'game_settings',
    viewId: 'game_settings',
    action: modalAction('game_settings'),
  },
  {
    id: 'settingsAction',
    label: 'Studio Settings',
    realStudioLabel: 'Studio Settings (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Settings',
    icon: '/studio-icons/file_studiosettings.png',
    shortcut: 'Alt+S',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'studio_settings',
    action: modalAction('studio_settings'),
  },
  {
    id: 'flagEditorAction',
    label: 'Fast Flag Editor',
    realStudioLabel: 'Fast Flag Editor (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Settings',
    icon: '/studio-icons/ctx_settings.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'fast_flags',
    action: modalAction('fast_flags'),
  },
  {
    id: 'shortcutHelpAction',
    label: 'Customize Shortcuts...',
    realStudioLabel: 'Customize Shortcuts... (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'Settings',
    icon: '/studio-icons/file_shortcuts.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'customize_shortcuts',
    action: modalAction('customize_shortcuts'),
  },
  {
    id: 'fileOpenAutoSavesAction',
    label: 'Open Auto-Saves',
    realStudioLabel: 'Open Auto-Saves (File SystemMenu.xml)',
    tab: 'FILE',
    group: 'File',
    icon: '/studio-icons/file_openrecent.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('fileOpenAutoSavesAction', 'Opened Auto-Saves folder'),
  },
  {
    id: 'undoAction',
    label: 'Undo',
    realStudioLabel: 'Undo (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'History',
    icon: '/studio-icons/qab_undo.png',
    shortcut: 'Ctrl+Z',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.UNDO,
    action: verbAction(STUDIO_VERB_IDS.UNDO),
  },
  {
    id: 'redoAction',
    label: 'Redo',
    realStudioLabel: 'Redo (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'History',
    icon: '/studio-icons/qab_redo.png',
    shortcut: 'Ctrl+Y',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.REDO,
    action: verbAction(STUDIO_VERB_IDS.REDO),
  },
  {
    id: 'pasteAtOriginalLocationAction',
    label: 'Paste at Original Location',
    realStudioLabel: 'Paste at Original Location (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'Clipboard',
    icon: 'pasteAction',
    shortcut: 'Ctrl+Alt+V',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PASTE_AT_ORIGINAL_LOCATION,
    action: verbAction(STUDIO_VERB_IDS.PASTE_AT_ORIGINAL_LOCATION),
  },
  {
    id: 'pasteIntoAtOriginalLocationAction',
    label: 'Paste Into at Original Location',
    realStudioLabel: 'Paste Into at Original Location (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'Clipboard',
    icon: 'pasteAction',
    shortcut: 'Ctrl+Shift+Alt+V',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PASTE_INTO_AT_ORIGINAL_LOCATION,
    action: verbAction(STUDIO_VERB_IDS.PASTE_INTO_AT_ORIGINAL_LOCATION),
  },
  {
    id: 'deleteSelectedAction',
    label: 'Delete',
    realStudioLabel: 'Delete (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'Clipboard',
    icon: '/studio-icons/ctx_delete.png',
    shortcut: 'Del',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.DELETE_SELECTED,
    action: verbAction(STUDIO_VERB_IDS.DELETE_SELECTED),
  },
  {
    id: 'groupSelectionFolderAction',
    label: 'Group as a Folder',
    realStudioLabel: 'Group as a Folder (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'Group',
    icon: 'groupSelectionAction',
    shortcut: 'Ctrl+Alt+G',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.GROUP_AS_FOLDER,
    action: verbAction(STUDIO_VERB_IDS.GROUP_AS_FOLDER),
  },
  {
    id: 'ungroupSelectionAction',
    label: 'Ungroup',
    realStudioLabel: 'Ungroup (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'Group',
    icon: 'groupSelectionAction',
    shortcut: 'Ctrl+U',
    enabled: true,
    enabledWhen: 'hasGroupSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.UNGROUP,
    action: verbAction(STUDIO_VERB_IDS.UNGROUP),
  },
  {
    id: 'lockToolAction',
    label: 'Lock Tool',
    realStudioLabel: 'Lock Tool (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'Lock',
    icon: 'lockAction',
    enabled: true,
    enabledWhen: 'hasPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    aliasOf: 'lockAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_LOCK,
    action: clientUiOrVerbAction('lockToolAction', STUDIO_VERB_IDS.TOGGLE_LOCK),
  },
  {
    id: 'unlockAllAction',
    label: 'Unlock All',
    realStudioLabel: 'Unlock All (Edit SystemMenu.xml)',
    tab: 'EDIT',
    group: 'Lock',
    icon: '/studio-icons/ctx_unlock.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.UNLOCK_ALL,
    action: verbAction(STUDIO_VERB_IDS.UNLOCK_ALL),
  },
  {
    id: 'simulationPlayAction',
    label: 'Play',
    realStudioLabel: 'Play (Test SystemMenu.xml)',
    tab: 'TEST_MENU',
    group: 'StartTestSession',
    icon: 'simulationPlayAction',
    shortcut: 'F5',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'playGameActionGroup',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PLAY_TOGGLE,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.launchPlayMode) ctx.launchPlayMode('play');
      else ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.PLAY_TOGGLE);
    },
  },
  {
    id: 'simulationPlayFromCameraAction',
    label: 'Play Here',
    realStudioLabel: 'Play Here (Test SystemMenu.xml)',
    tab: 'TEST_MENU',
    group: 'StartTestSession',
    icon: 'simulationPlayAction',
    shortcut: 'Ctrl+F5',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PLAY_TOGGLE,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.launchPlayMode) ctx.launchPlayMode('playHere');
      else ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.PLAY_TOGGLE);
    },
  },
  {
    id: 'simulationRunAction',
    label: 'Run',
    realStudioLabel: 'Run (Test SystemMenu.xml)',
    tab: 'TEST_MENU',
    group: 'StartTestSession',
    icon: 'simulationPlayAction',
    shortcut: 'F8',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PLAY_TOGGLE,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.launchPlayMode) ctx.launchPlayMode('run');
      else ctx.dispatchEvent(STUDIO_EVENT_IDS.INVOKE_VERB, STUDIO_VERB_IDS.PLAY_TOGGLE);
    },
  },
  {
    id: 'simulationResumeAllAction',
    label: 'Resume All',
    realStudioLabel: 'Resume All (Test SystemMenu.xml)',
    tab: 'TEST_MENU',
    group: 'Simulation',
    icon: '/studio-icons/ribbon_resume_32.png',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'simulationResumeActionV2',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.RESUME_SIMULATION,
    action: verbAction(STUDIO_VERB_IDS.RESUME_SIMULATION),
  },
  {
    id: 'resetViewAction',
    label: 'Reset View',
    realStudioLabel: 'Reset View (Window SystemMenu.xml)',
    tab: 'WINDOW',
    group: 'Layouts',
    icon: 'layoutMenu',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('resetViewAction', 'Reset Studio view layout'),
  },

  /* ======================= STUDIO 0.751 NEXT GEN RIBBON ACTIONS ======================= */
  {
    id: 'insertScriptAction',
    label: 'Script',
    realStudioLabel: 'Script (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Insert',
    icon: 'Script',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'Script',
    action: insertAction('Script'),
  },
  {
    id: 'toggleExplorerAction',
    label: 'Explorer',
    realStudioLabel: 'Explorer (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Show',
    icon: 'Explorer',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggleObjectExplorerDockAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_EXPLORER,
    viewId: 'explorer',
    action: verbAction(STUDIO_VERB_IDS.TOGGLE_EXPLORER),
  },
  {
    id: 'togglePropertiesAction',
    label: 'Properties',
    realStudioLabel: 'Properties (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Show',
    icon: 'Properties',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'togglePropertiesDockAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_PROPERTIES,
    viewId: 'properties',
    action: verbAction(STUDIO_VERB_IDS.TOGGLE_PROPERTIES),
  },
  {
    id: 'toggleAssetManagerAction',
    label: 'Asset Manager',
    realStudioLabel: 'Asset Manager (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Show',
    icon: 'AssetManager',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggleAssetManagerDockAction',
    viewId: 'asset_manager',
    action: viewAction('asset_manager', 'Toggled Asset Manager'),
  },
  {
    id: 'resetPivotAction',
    label: 'Reset Pivot',
    realStudioLabel: 'Reset Pivot (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Pivot',
    icon: 'ResetPivot',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    aliasOf: 'clearPivotAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.CLEAR_PIVOT_OFFSET,
    action: clientUiOrVerbAction('resetPivotAction', STUDIO_VERB_IDS.CLEAR_PIVOT_OFFSET),
  },
  {
    id: 'insertEffectAction',
    label: 'Effect',
    realStudioLabel: 'Effect (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Insert',
    icon: 'Effect',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'actionParticleEffects',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'ParticleEmitter',
    action: insertAction('ParticleEmitter'),
  },
  {
    id: 'createAttachmentAction',
    label: 'Attachment',
    realStudioLabel: 'Attachment (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Constraints',
    icon: 'Attachment',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'Attachment',
    action: insertAction('Attachment'),
  },
  {
    id: 'createWeldAction',
    label: 'Weld',
    realStudioLabel: 'Weld (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Constraints',
    icon: 'Weld',
    enabled: true,
    enabledWhen: 'multiPartSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'WeldConstraint',
    action: insertAction('WeldConstraint'),
  },
  {
    id: 'avatarSetupAction',
    label: 'Setup',
    realStudioLabel: 'Avatar Setup (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Avatar',
    icon: 'Setup',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'robloxClassicAction',
    viewId: 'avatar_setup',
    action: viewAction('avatar_setup', 'Opened Avatar Setup view'),
  },
  {
    id: 'adaptiveAnimationSupportAction',
    label: 'Adaptive Animation',
    realStudioLabel: 'Adaptive Animation (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Avatar',
    icon: 'AdaptiveAnimationSupport',
    enabled: true,
    status: 'WORKING',
    viewId: 'animation_editor',
    action: viewAction('animation_editor', 'Opened Adaptive Animation editor'),
  },
  {
    id: 'animationGraphEditorAction',
    label: 'Animation Graph',
    realStudioLabel: 'Animation Graph Editor (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Avatar',
    icon: 'AnimationGraphEditor',
    enabled: true,
    status: 'WORKING',
    viewId: 'animation_editor',
    action: viewAction('animation_editor', 'Opened Animation Graph Editor'),
  },
  {
    id: 'insertFrameAction',
    label: 'Frame',
    realStudioLabel: 'Frame (UI Tab)',
    tab: 'UI',
    group: 'Insert',
    icon: 'Frame',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'Frame',
    action: insertAction('Frame'),
  },
  {
    id: 'insertTextLabelAction',
    label: 'Label',
    realStudioLabel: 'TextLabel (UI Tab)',
    tab: 'UI',
    group: 'Insert',
    icon: 'Label',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'TextLabel',
    action: insertAction('TextLabel'),
  },
  {
    id: 'insertTextButtonAction',
    label: 'Input',
    realStudioLabel: 'TextButton (UI Tab)',
    tab: 'UI',
    group: 'Insert',
    icon: 'Input',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'TextButton',
    action: insertAction('TextButton'),
  },
  {
    id: 'insertUiAppearanceAction',
    label: 'Appearance',
    realStudioLabel: 'UI Appearance (UI Tab)',
    tab: 'UI',
    group: 'Insert',
    icon: 'Appearance',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'UICorner',
    action: insertAction('UICorner'),
  },
  {
    id: 'insertUiLayoutAction',
    label: 'Layout',
    realStudioLabel: 'UI Layout (UI Tab)',
    tab: 'UI',
    group: 'Insert',
    icon: 'Layout',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'UIListLayout',
    action: insertAction('UIListLayout'),
  },
  {
    id: 'insertUiConstraintAction',
    label: 'Constraint',
    realStudioLabel: 'UI Constraint (UI Tab)',
    tab: 'UI',
    group: 'Insert',
    icon: 'Constraint',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INSERT_OBJECT,
    eventArg: 'UIAspectRatioConstraint',
    action: insertAction('UIAspectRatioConstraint'),
  },
  {
    id: 'styleEditorAction',
    label: 'Style Editor',
    realStudioLabel: 'Style Editor (UI Tab)',
    tab: 'UI',
    group: 'Tools',
    icon: 'StyleEditor',
    enabled: true,
    status: 'WORKING',
    viewId: 'style_editor',
    action: viewAction('style_editor', 'Opened Style Editor'),
  },
  {
    id: 'animatedImageImporterAction',
    label: 'Animated Image',
    realStudioLabel: 'Animated Image Importer (UI Tab)',
    tab: 'UI',
    group: 'Tools',
    icon: 'AnimatedImageImporter',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'asset_importer',
    action: modalAction('asset_importer'),
  },
  {
    id: 'scriptNavigateBackAction',
    label: 'Back',
    realStudioLabel: 'Navigate Back (Script Tab)',
    tab: 'SCRIPT',
    group: 'Navigate',
    icon: 'Back',
    shortcut: 'Alt+Left',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('scriptNavigateBackAction', 'Navigated back in script history'),
  },
  {
    id: 'scriptNavigateForwardAction',
    label: 'Forward',
    realStudioLabel: 'Navigate Forward (Script Tab)',
    tab: 'SCRIPT',
    group: 'Navigate',
    icon: 'Forward',
    shortcut: 'Alt+Right',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('scriptNavigateForwardAction', 'Navigated forward in script history'),
  },
  {
    id: 'formatDocumentAction',
    label: 'Format',
    realStudioLabel: 'Format Document (Script Tab)',
    tab: 'SCRIPT',
    group: 'Edit',
    icon: 'Format',
    shortcut: 'Alt+Shift+F',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'scriptMenuFormatDocumentAction',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.scriptFormatDocument) {
        ctx.scriptFormatDocument();
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, 'Format Document requested');
    },
  },
  {
    id: 'findInScriptsAction',
    label: 'Find',
    realStudioLabel: 'Find All / Replace All (Script Tab)',
    tab: 'SCRIPT',
    group: 'Find',
    icon: 'Find',
    shortcut: 'Ctrl+Shift+F',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggleFindReplaceWidgetAction',
    viewId: 'find_replace',
    action: viewAction('find_replace', 'Opened Find All / Replace All'),
  },
  {
    id: 'goToLineAction',
    label: 'Go to Line',
    realStudioLabel: 'Go to Line (Script Tab)',
    tab: 'SCRIPT',
    group: 'Find',
    icon: 'Line',
    shortcut: 'Ctrl+G',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'scriptMenuGoToLineAction',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx) return;
      if (ctx.scriptGoToLine) {
        ctx.scriptGoToLine();
        return;
      }
      ctx.dispatchEvent(STUDIO_EVENT_IDS.LOG_OUTPUT, 0, 'Go to Line requested');
    },
  },
  {
    id: 'toggleCommandBarAction',
    label: 'Command',
    realStudioLabel: 'Command Bar (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Show',
    icon: 'CommandBar',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'viewCommandBarAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_COMMAND_BAR,
    viewId: 'command_bar',
    action: verbAction(STUDIO_VERB_IDS.TOGGLE_COMMAND_BAR),
  },
  {
    id: 'toggleOutputAction',
    label: 'Output',
    realStudioLabel: 'Output (Next Gen Ribbon)',
    tab: 'NEXTGEN',
    group: 'Show',
    icon: 'Output',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggleOutputWindowDockAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_OUTPUT,
    viewId: 'output',
    action: verbAction(STUDIO_VERB_IDS.TOGGLE_OUTPUT),
  },
  {
    id: 'toggleScriptAnalysisAction',
    label: 'Analysis',
    realStudioLabel: 'Script Analysis (Script Tab)',
    tab: 'SCRIPT',
    group: 'Debug',
    icon: 'Analysis',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggleScriptAnalysisDockAction',
    viewId: 'script_analysis',
    action: viewAction('script_analysis', 'Toggled Script Analysis'),
  },
  {
    id: 'togglePerformanceAction',
    label: 'Performance',
    realStudioLabel: 'Script Performance (Script Tab)',
    tab: 'SCRIPT',
    group: 'Debug',
    icon: 'Performance',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggleScriptPerformanceDockAction',
    viewId: 'script_performance',
    action: viewAction('script_performance', 'Toggled Script Performance'),
  },
  {
    id: 'pluginsSlotAction',
    label: 'Installed Plugins',
    realStudioLabel: 'Installed Plugins (Plugins Tab)',
    tab: 'NEXTGEN',
    group: 'Plugins',
    icon: 'Plugins',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'manage_plugins',
    viewId: 'plugins',
    action: modalAction('manage_plugins'),
  },

  /* ======================= CONTEXTUAL TABS (UI / SCRIPT / DIFF) ======================= */
  {
    id: 'uiAlignLeftAction',
    label: 'Align Left',
    realStudioLabel: 'Align Left (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Align',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiAlignLeftAction', 'Aligned selected UI elements left'),
  },
  {
    id: 'uiAlignCenterAction',
    label: 'Align Center',
    realStudioLabel: 'Align Center (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Align',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiAlignCenterAction', 'Centered selected UI elements horizontally'),
  },
  {
    id: 'uiAlignRightAction',
    label: 'Align Right',
    realStudioLabel: 'Align Right (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Align',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiAlignRightAction', 'Aligned selected UI elements right'),
  },
  {
    id: 'uiAlignTopAction',
    label: 'Align Top',
    realStudioLabel: 'Align Top (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Align',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiAlignTopAction', 'Aligned selected UI elements top'),
  },
  {
    id: 'uiAlignMiddleAction',
    label: 'Align Middle',
    realStudioLabel: 'Align Middle (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Align',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiAlignMiddleAction', 'Centered selected UI elements vertically'),
  },
  {
    id: 'uiAlignBottomAction',
    label: 'Align Bottom',
    realStudioLabel: 'Align Bottom (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Align',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiAlignBottomAction', 'Aligned selected UI elements bottom'),
  },
  {
    id: 'uiDistributeHorizontalAction',
    label: 'Distribute H',
    realStudioLabel: 'Distribute Horizontally (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Layout',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiDistributeHorizontalAction', 'Distributed selected UI elements horizontally'),
  },
  {
    id: 'uiDistributeVerticalAction',
    label: 'Distribute V',
    realStudioLabel: 'Distribute Vertically (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Layout',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiDistributeVerticalAction', 'Distributed selected UI elements vertically'),
  },
  {
    id: 'uiSizeToFitAction',
    label: 'Size to Fit',
    realStudioLabel: 'Size to Fit (UI Contextual Tab)',
    tab: 'UI',
    group: 'Layout',
    icon: 'Scale',
    enabled: true,
    enabledWhen: 'hasSelection',
    requiresSelection: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('uiSizeToFitAction', 'Sized UI element to fit content'),
  },
  {
    id: 'uiToggleVisibilityAction',
    label: 'Visible',
    realStudioLabel: 'Toggle UI Visibility (UI Contextual Tab)',
    tab: 'UI',
    group: 'Display',
    icon: 'toggleUIVisibilityAction',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggleUIVisibilityAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_UI_VISIBILITY,
    action: clientUiOrVerbAction('uiToggleVisibilityAction', STUDIO_VERB_IDS.TOGGLE_UI_VISIBILITY),
  },
  {
    id: 'uiToggleGridAction',
    label: 'UI Grid',
    realStudioLabel: 'Toggle UI Grid (UI Contextual Tab)',
    tab: 'UI',
    group: 'Display',
    icon: 'toggle3DGridAction',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'toggle3DGridAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_SHOW_GRID,
    action: clientUiOrVerbAction('uiToggleGridAction', STUDIO_VERB_IDS.TOGGLE_SHOW_GRID),
  },
  {
    id: 'uiDeviceEmulatorAction',
    label: 'Device Emulator',
    realStudioLabel: 'Device Emulator (UI Contextual Tab)',
    tab: 'UI',
    group: 'Display',
    icon: 'deviceEmulatorToggleAction',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'deviceEmulatorToggleAction',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.TOGGLE_DEVICE_EMULATOR,
    action: clientUiOrVerbAction('uiDeviceEmulatorAction', STUDIO_VERB_IDS.TOGGLE_DEVICE_EMULATOR),
  },
  {
    id: 'scriptMenuReplaceAction',
    label: 'Replace',
    realStudioLabel: 'Replace (SCRIPT Contextual Tab)',
    tab: 'SCRIPT',
    group: 'Find',
    icon: '/studio-icons/ctx_replace.png',
    shortcut: 'Ctrl+H',
    enabled: true,
    status: 'WORKING',
    viewId: 'find_replace',
    action: viewAction('find_replace', 'Opened Find and Replace'),
  },
  {
    id: 'scriptMenuIndentSelectionAction',
    label: 'Indent',
    realStudioLabel: 'Indent Selection (SCRIPT Contextual Tab)',
    tab: 'SCRIPT',
    group: 'Edit',
    icon: '/studio-icons/ctx_formatselection.png',
    shortcut: 'Tab',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('scriptMenuIndentSelectionAction', 'Indented script selection'),
  },
  {
    id: 'scriptMenuOutdentSelectionAction',
    label: 'Outdent',
    realStudioLabel: 'Outdent Selection (SCRIPT Contextual Tab)',
    tab: 'SCRIPT',
    group: 'Edit',
    icon: '/studio-icons/ctx_formatselection.png',
    shortcut: 'Shift+Tab',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('scriptMenuOutdentSelectionAction', 'Outdented script selection'),
  },
  {
    id: 'scriptMenuToggleBreakpointAction',
    label: 'Toggle Breakpoint',
    realStudioLabel: 'Toggle Breakpoint (SCRIPT Contextual Tab)',
    tab: 'SCRIPT',
    group: 'Debug',
    icon: '/studio-icons/ctx_breakpoint.png',
    shortcut: 'F9',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('scriptMenuToggleBreakpointAction', 'Toggled script breakpoint'),
  },
  {
    id: 'diffMenuPrevChangeAction',
    label: 'Previous Change',
    realStudioLabel: 'Previous Change (DIFF Contextual Tab)',
    tab: 'DIFF',
    group: 'Navigate',
    icon: 'Back',
    shortcut: 'Shift+F7',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('diffMenuPrevChangeAction', 'Jumped to previous diff hunk'),
  },
  {
    id: 'diffMenuNextChangeAction',
    label: 'Next Change',
    realStudioLabel: 'Next Change (DIFF Contextual Tab)',
    tab: 'DIFF',
    group: 'Navigate',
    icon: 'Forward',
    shortcut: 'F7',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('diffMenuNextChangeAction', 'Jumped to next diff hunk'),
  },
  {
    id: 'diffMenuToggleSideBySideAction',
    label: 'Side-by-Side',
    realStudioLabel: 'Side-by-Side Diff (DIFF Contextual Tab)',
    tab: 'DIFF',
    group: 'View',
    icon: 'layoutMenu',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('diffMenuToggleSideBySideAction', 'Toggled side-by-side diff layout'),
  },
  {
    id: 'diffMenuToggleWhitespaceAction',
    label: 'Ignore Whitespace',
    realStudioLabel: 'Ignore Whitespace (DIFF Contextual Tab)',
    tab: 'DIFF',
    group: 'View',
    icon: '/studio-icons/ctx_filter.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('diffMenuToggleWhitespaceAction', 'Toggled diff ignore whitespace'),
  },
  {
    id: 'diffMenuToggleWordWrapAction',
    label: 'Word Wrap',
    realStudioLabel: 'Word Wrap (DIFF Contextual Tab)',
    tab: 'DIFF',
    group: 'View',
    icon: 'Format',
    shortcut: 'Alt+Z',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('diffMenuToggleWordWrapAction', 'Toggled diff word wrap'),
  },
  {
    id: 'diffMenuCloseDiffAction',
    label: 'Close Diff',
    realStudioLabel: 'Close Diff (DIFF Contextual Tab)',
    tab: 'DIFF',
    group: 'Actions',
    icon: '/studio-icons/ctx_close.png',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('diffMenuCloseDiffAction', 'Closed diff comparison view'),
  },
  {
    id: 'ViewResetLayout',
    label: 'Reset Layout',
    realStudioLabel: 'Reset Layout (View Ribbon Alias)',
    tab: 'WINDOW',
    group: 'Layouts',
    icon: 'layoutMenu',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'resetViewAction',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('ViewResetLayout', 'Reset Studio view layout'),
  },
  {
    id: 'SettingsOpenSecurity',
    label: 'Security',
    realStudioLabel: 'Game Settings > Security (Ribbon Alias)',
    tab: 'HOME_ALIASES',
    group: 'Settings',
    icon: 'luaGameSettingsAction',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'gameSecuritySettingsAction',
    viewId: 'game_settings',
    eventKind: STUDIO_EVENT_IDS.SET_MODAL,
    eventArg: 'game_settings',
    action: modalAction('game_settings'),
  },
  {
    id: 'toggleBreakpointAction',
    label: 'Toggle Breakpoint',
    realStudioLabel: 'Toggle Breakpoint (Script Ribbon Alias)',
    tab: 'SCRIPT',
    group: 'Debug',
    icon: '/studio-icons/ctx_breakpoint.png',
    shortcut: 'F9',
    enabled: true,
    status: 'WORKING',
    aliasOf: 'scriptMenuToggleBreakpointAction',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('toggleBreakpointAction', 'Toggled script breakpoint'),
  },
];

export interface StudioRibbonParityReport {
  total: number;
  working: StudioRibbonItem[];
  dead: StudioRibbonItem[];
  missing: StudioRibbonItem[];
  capabilityGated: StudioRibbonItem[];
  byTab: Record<string, { working: number; dead: number; missing: number; capabilityGated: number }>;
}

/**
 * Returns a structured report of all WORKING, DEAD, MISSING, and CAPABILITY-GATED
 * ribbon items so studio-wasm-ui.ts can wire every remaining action in a single pass.
 */
export function getRibbonParityReport(): StudioRibbonParityReport {
  const working: StudioRibbonItem[] = [];
  const dead: StudioRibbonItem[] = [];
  const missing: StudioRibbonItem[] = [];
  const capabilityGated: StudioRibbonItem[] = [];
  const byTab: Record<string, { working: number; dead: number; missing: number; capabilityGated: number }> = {};

  for (const item of STUDIO_RIBBON_ITEMS) {
    if (!byTab[item.tab]) {
      byTab[item.tab] = { working: 0, dead: 0, missing: 0, capabilityGated: 0 };
    }
    if (item.status === 'WORKING') {
      working.push(item);
      byTab[item.tab].working++;
    } else if (item.status === 'DEAD') {
      dead.push(item);
      byTab[item.tab].dead++;
    } else if (item.status === 'CAPABILITY-GATED') {
      capabilityGated.push(item);
      byTab[item.tab].capabilityGated++;
    } else {
      missing.push(item);
      byTab[item.tab].missing++;
    }
  }

  return {
    total: STUDIO_RIBBON_ITEMS.length,
    working,
    dead,
    missing,
    capabilityGated,
    byTab,
  };
}

/** Returns only the non-WORKING items (DEAD, MISSING, CAPABILITY-GATED). */
export function getUnwiredRibbonItems(): StudioRibbonItem[] {
  return STUDIO_RIBBON_ITEMS.filter((item) => item.status !== 'WORKING');
}

export interface StudioRibbonSpecItem {
  kind?: string;
  id?: string | null;
  action?: string | null;
  label?: string | null;
  text?: string | null;
}

export interface StudioRibbonSpecInput {
  ribbon?: {
    tabs?: Record<
      string,
      {
        groups?: Array<{
          name?: string;
          items?: StudioRibbonSpecItem[];
        }>;
      }
    >;
  };
}

export interface StudioRibbonSpecDelta {
  specUniqueCount: number;
  registryCount: number;
  missing: Array<{ id: string; label: string }>;
  extra: Array<{ id: string; label: string }>;
}

/**
 * Compares STUDIO_RIBBON_ITEMS against an injected docs/studio-0578-ida-ui-spec.json
 * payload. The spec JSON must be passed by the caller so this module stays browser-safe
 * and side-effect free at import time (no file system or network I/O).
 * Separators and items without an id/action are ignored.
 */
export function getRibbonSpecDelta(spec: StudioRibbonSpecInput): StudioRibbonSpecDelta {
  const specMap = new Map<string, string>();
  const tabs = spec?.ribbon?.tabs ?? {};
  for (const tab of Object.values(tabs)) {
    for (const grp of tab?.groups ?? []) {
      for (const item of grp?.items ?? []) {
        if (!item || item.kind === 'separator') continue;
        const id = (item.id || item.action || '').trim();
        if (!id) continue;
        if (!specMap.has(id)) {
          const label = (item.label || item.text || id).trim();
          specMap.set(id, label);
        }
      }
    }
  }

  const regMap = new Map<string, string>();
  for (const item of STUDIO_RIBBON_ITEMS) {
    regMap.set(item.id, item.label);
  }

  const missing: Array<{ id: string; label: string }> = [];
  for (const [id, label] of specMap) {
    if (!regMap.has(id)) {
      missing.push({ id, label });
    }
  }

  const extra: Array<{ id: string; label: string }> = [];
  for (const [id, label] of regMap) {
    if (!specMap.has(id)) {
      extra.push({ id, label });
    }
  }

  return {
    specUniqueCount: specMap.size,
    registryCount: regMap.size,
    missing,
    extra,
  };
}

let ribbonItemByIdCache: Map<string, StudioRibbonItem> | null = null;
let ribbonItemByLabelCache: Map<string, StudioRibbonItem> | null = null;
let ribbonItemByLowerIdCache: Map<string, StudioRibbonItem> | null = null;

function ensureRibbonItemCaches(): void {
  if (ribbonItemByIdCache) return;
  ribbonItemByIdCache = new Map<string, StudioRibbonItem>();
  ribbonItemByLabelCache = new Map<string, StudioRibbonItem>();
  ribbonItemByLowerIdCache = new Map<string, StudioRibbonItem>();
  for (const item of STUDIO_RIBBON_ITEMS) {
    if (!ribbonItemByIdCache.has(item.id)) ribbonItemByIdCache.set(item.id, item);
    if (!ribbonItemByLabelCache.has(item.label)) ribbonItemByLabelCache.set(item.label, item);
    const low = item.id.toLowerCase();
    if (!ribbonItemByLowerIdCache.has(low)) ribbonItemByLowerIdCache.set(low, item);
  }
}

export function findRibbonItem(idOrAction: string): StudioRibbonItem | undefined {
  const key = idOrAction.trim();
  if (!key) return undefined;
  ensureRibbonItemCaches();
  return (
    ribbonItemByIdCache!.get(key) ??
    ribbonItemByLabelCache!.get(key) ??
    ribbonItemByLowerIdCache!.get(key.toLowerCase())
  );
}

/** Resolves an alias chain (via `aliasOf`) to the canonical StudioRibbonItem, with cycle protection. */
export function resolveRibbonAlias(idOrAction: string): StudioRibbonItem | undefined {
  let cur = findRibbonItem(idOrAction);
  const visited = new Set<string>();
  while (cur?.aliasOf && !visited.has(cur.id)) {
    visited.add(cur.id);
    const next = findRibbonItem(cur.aliasOf);
    if (!next) break;
    cur = next;
  }
  return cur;
}

/** Returns all registry items whose primary dispatch is INVOKE_VERB with the given verb id. */
export function getRibbonItemsByVerb(verbId: number): StudioRibbonItem[] {
  return STUDIO_RIBBON_ITEMS.filter(
    (item) => item.eventKind === STUDIO_EVENT_IDS.INVOKE_VERB && item.eventId === verbId
  );
}

/** Returns all registry items mapped to the given studio-views.ts viewId. */
export function getRibbonItemsByViewId(viewId: string): StudioRibbonItem[] {
  const key = viewId.trim();
  if (!key) return [];
  return STUDIO_RIBBON_ITEMS.filter((item) => item.viewId === key);
}

function normalizeShortcutCombo(shortcut: string): string {
  const parts = shortcut
    .split('+')
    .map((p) => p.trim().toLowerCase())
    .filter(Boolean);
  if (parts.length <= 1) return parts[0] ?? '';
  const mods: string[] = [];
  const rest: string[] = [];
  for (const p of parts) {
    if (p === 'ctrl' || p === 'control' || p === 'cmd' || p === 'meta' || p === 'alt' || p === 'option' || p === 'shift') {
      const norm = p === 'control' ? 'ctrl' : p === 'option' ? 'alt' : p;
      if (!mods.includes(norm)) mods.push(norm);
    } else {
      rest.push(p);
    }
  }
  const modOrder: Record<string, number> = { ctrl: 0, meta: 1, cmd: 1, alt: 2, shift: 3 };
  mods.sort((a, b) => (modOrder[a] ?? 9) - (modOrder[b] ?? 9));
  return [...mods, ...rest].join('+');
}

/** Returns all registry items bound to the given normalized shortcut string (case- and modifier-order-insensitive). */
export function getRibbonItemsByShortcut(shortcut: string): StudioRibbonItem[] {
  const needle = normalizeShortcutCombo(shortcut);
  if (!needle) return [];
  return STUDIO_RIBBON_ITEMS.filter(
    (item) => item.shortcut !== undefined && normalizeShortcutCombo(item.shortcut) === needle
  );
}

/**
 * Returns the canonical (non-alias) registry items bound to the given shortcut.
 * Useful when looking up a unique command for a keybinding without duplicate alias hits.
 */
export function getCanonicalRibbonItemsByShortcut(shortcut: string): StudioRibbonItem[] {
  const matches = getRibbonItemsByShortcut(shortcut);
  const seen = new Set<string>();
  const out: StudioRibbonItem[] = [];
  for (const item of matches) {
    const canonical = resolveRibbonAlias(item.id) ?? item;
    if (!seen.has(canonical.id)) {
      seen.add(canonical.id);
      out.push(canonical);
    }
  }
  return out;
}

/**
 * Evaluates whether a ribbon item should be enabled for the given selection snapshot.
 * Matches Roblox Studio 0.751 enablement rules (`always`, `hasSelection`, `hasPartSelection`,
 * `multiPartSelection`, `hasGroupSelection`, `hasUnionSelection`).
 */
export interface StudioRibbonSelectionState {
  selectionCount: number;
  partCount: number;
  hasGroup?: boolean;
  hasUnion?: boolean;
}

export function isRibbonItemEnabled(
  item: Pick<StudioRibbonItem, 'enabled' | 'enabledWhen'>,
  selection: StudioRibbonSelectionState
): boolean {
  if (item.enabled === false) return false;
  switch (item.enabledWhen) {
    case undefined:
    case 'always':
      return true;
    case 'hasSelection':
      return selection.selectionCount > 0;
    case 'hasPartSelection':
      return selection.partCount > 0;
    case 'multiPartSelection':
      return selection.partCount >= 2;
    case 'hasGroupSelection':
      return Boolean(selection.hasGroup);
    case 'hasUnionSelection':
      return Boolean(selection.hasUnion);
  }
}

export interface StudioRibbonGroupBtn {
  id: string;
  action: string;
  label: string;
  size?: 'large' | 'small';
  verb: number;
  active: boolean;
  enabled: boolean;
  enabledWhen?: StudioRibbonEnabledWhen;
  requiresSelection?: boolean;
  shortcut?: string;
  icon?: string;
  status: StudioRibbonStatus;
  viewId?: string;
  capabilityGated: boolean;
  requiredCapability?: string;
  gatedReason?: string;
  aliasOf?: string;
}

export interface StudioRibbonGroupEntry {
  name: string;
  label: string;
  buttons: StudioRibbonGroupBtn[];
}

/**
 * Builds the ribbon group table keyed by tab name directly from STUDIO_RIBBON_ITEMS.
 * Each group entry carries both `name` and `label` (matching StudioRibbonGroup in
 * studio-wasm-ui.ts) and each button carries the StudioRibbonBtn fields plus
 * `capabilityGated` metadata so the UI can treat this registry as its single source
 * of truth without duplicating tables. Pure, browser-safe, and side-effect free.
 */
export function buildRibbonGroupsByTab(): Record<string, StudioRibbonGroupEntry[]> {
  const byTab: Record<string, StudioRibbonGroupEntry[]> = {};
  const groupMaps: Record<string, Map<string, StudioRibbonGroupEntry>> = {};

  const placeItem = (item: StudioRibbonItem, tab: string, group: string): void => {
    let groups = byTab[tab];
    let gMap = groupMaps[tab];
    if (!groups) {
      groups = [];
      gMap = new Map<string, StudioRibbonGroupEntry>();
      byTab[tab] = groups;
      groupMaps[tab] = gMap;
    }

    let grp = gMap.get(group);
    if (!grp) {
      grp = { name: group, label: group, buttons: [] };
      gMap.set(group, grp);
      groups.push(grp);
    }

    if (grp.buttons.some((existing) => existing.id === item.id)) {
      return;
    }

    const capabilityGated = item.status === 'CAPABILITY-GATED';
    const verb = item.eventKind === STUDIO_EVENT_IDS.INVOKE_VERB ? (item.eventId ?? 0) : 0;
    const btn: StudioRibbonGroupBtn = {
      id: item.id,
      action: item.id,
      label: item.label,
      verb,
      active: false,
      enabled: item.enabled !== false,
      status: item.status,
      capabilityGated,
    };
    if (item.size !== undefined) btn.size = item.size;
    if (item.enabledWhen !== undefined) btn.enabledWhen = item.enabledWhen;
    if (item.requiresSelection !== undefined) btn.requiresSelection = item.requiresSelection;
    if (item.shortcut !== undefined) btn.shortcut = item.shortcut;
    if (item.icon !== undefined) btn.icon = item.icon;
    if (item.viewId !== undefined) btn.viewId = item.viewId;
    if (item.requiredCapability !== undefined) btn.requiredCapability = item.requiredCapability;
    if (item.gatedReason !== undefined) btn.gatedReason = item.gatedReason;
    if (item.aliasOf !== undefined) btn.aliasOf = item.aliasOf;

    grp.buttons.push(btn);
  };

  for (const item of STUDIO_RIBBON_ITEMS) {
    placeItem(item, item.tab, item.group);
    if (item.extraTabs) {
      for (const extra of item.extraTabs) {
        placeItem(item, extra.tab, extra.group);
      }
    }
  }

  return byTab;
}

/**
 * One-pass fallback dispatcher for studio-wasm-ui.ts ribbon click handler:
 * returns true if the item was found in the registry and invoked.
 */
export function dispatchRibbonItem(idOrAction: string, ctx: StudioRibbonDispatchContext): boolean {
  const item = findRibbonItem(idOrAction);
  if (!item) return false;
  item.action(ctx);
  return true;
}

/* ======================= 0.751 NEXT GEN RIBBON ======================= */

export const NEXTGEN_TAB_ORDER = ['Home', 'Model', 'Avatar', 'UI', 'Script', 'Plugins'] as const;

export type NextGenTabName = (typeof NEXTGEN_TAB_ORDER)[number];

export interface NextGenRibbonControl {
  id: string;
  label: string;
  iconKey: string;
  kind: 'button' | 'split' | 'toggle' | 'separator' | 'grid-controls';
  action?: string;
  shortcut?: string;
  enabledWhen?: StudioRibbonEnabledWhen;
  menuKey?: string;
}

export const NEXTGEN_RIBBON_TABS: Record<NextGenTabName, ReadonlyArray<NextGenRibbonControl>> = {
  Home: [
    { id: 'ng-home-select', label: 'Select', iconKey: 'Select', kind: 'button', action: 'advArrowToolAction', shortcut: 'Ctrl+1' },
    { id: 'ng-home-move', label: 'Move', iconKey: 'Move', kind: 'button', action: 'advTranslateAction', shortcut: 'Ctrl+2' },
    { id: 'ng-home-scale', label: 'Scale', iconKey: 'Scale', kind: 'button', action: 'resizeAction', shortcut: 'Ctrl+3' },
    { id: 'ng-home-rotate', label: 'Rotate', iconKey: 'Rotate', kind: 'button', action: 'advRotateAction', shortcut: 'Ctrl+4' },
    { id: 'ng-home-transform', label: 'Transform', iconKey: 'Transform', kind: 'button', action: 'Transform', shortcut: 'Ctrl+5' },
    { id: 'ng-home-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-home-dragger-mode', label: 'Dragger Mode', iconKey: 'DraggerMode', kind: 'split', action: 'draggerMode', menuKey: 'draggerMode' },
    { id: 'ng-home-grid', label: 'Snap to Grid', iconKey: 'SnapToGrid', kind: 'grid-controls' },
    { id: 'ng-home-sep-2', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-home-part', label: 'Part', iconKey: 'Part', kind: 'split', action: 'placePartAction', menuKey: 'part' },
    { id: 'ng-home-terrain', label: 'Terrain', iconKey: 'Terrain', kind: 'button', action: 'toggleTerrainToolsDockAction' },
    { id: 'ng-home-character', label: 'Character', iconKey: 'Character', kind: 'button', action: 'rigBuilderAction' },
    { id: 'ng-home-gui', label: 'GUI', iconKey: 'GUI', kind: 'split', action: 'toggleUIMenuAction', menuKey: 'gui' },
    { id: 'ng-home-script', label: 'Script', iconKey: 'Script', kind: 'split', action: 'insertScriptAction', menuKey: 'script' },
    { id: 'ng-home-mesh-importer', label: 'Import 3D', iconKey: 'MeshImporter', kind: 'button', action: 'meshImporterAction' },
    { id: 'ng-home-sep-3', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-home-material', label: 'Material', iconKey: 'Material', kind: 'split', action: 'materialManagerAction', enabledWhen: 'hasSelection', menuKey: 'material' },
    { id: 'ng-home-color', label: 'Color', iconKey: 'Color', kind: 'split', action: 'actionColorSelector', enabledWhen: 'hasPartSelection', menuKey: 'color' },
    { id: 'ng-home-group', label: 'Group', iconKey: 'Group', kind: 'split', action: 'groupSelectionAction', shortcut: 'Ctrl+G', enabledWhen: 'hasSelection', menuKey: 'group' },
    { id: 'ng-home-lock', label: 'Lock', iconKey: 'Lock', kind: 'split', action: 'lockAction', shortcut: 'Alt+L', enabledWhen: 'hasPartSelection', menuKey: 'lock' },
    { id: 'ng-home-anchor', label: 'Anchor', iconKey: 'Anchor', kind: 'split', action: 'anchorAction', shortcut: 'Alt+A', enabledWhen: 'hasPartSelection', menuKey: 'anchor' },
    { id: 'ng-home-sep-4', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-home-explorer', label: 'Explorer', iconKey: 'Explorer', kind: 'toggle', action: 'toggleExplorerAction' },
    { id: 'ng-home-properties', label: 'Properties', iconKey: 'Properties', kind: 'toggle', action: 'togglePropertiesAction' },
    { id: 'ng-home-toolbox', label: 'Toolbox', iconKey: 'Toolbox', kind: 'toggle', action: 'luaToolboxAction' },
    { id: 'ng-home-asset-manager', label: 'Asset Manager', iconKey: 'AssetManager', kind: 'toggle', action: 'toggleAssetManagerAction' },
  ],
  Model: [
    { id: 'ng-model-select', label: 'Select', iconKey: 'Select', kind: 'button', action: 'advArrowToolAction', shortcut: 'Ctrl+1' },
    { id: 'ng-model-move', label: 'Move', iconKey: 'Move', kind: 'button', action: 'advTranslateAction', shortcut: 'Ctrl+2' },
    { id: 'ng-model-scale', label: 'Scale', iconKey: 'Scale', kind: 'button', action: 'resizeAction', shortcut: 'Ctrl+3' },
    { id: 'ng-model-rotate', label: 'Rotate', iconKey: 'Rotate', kind: 'button', action: 'advRotateAction', shortcut: 'Ctrl+4' },
    { id: 'ng-model-transform', label: 'Transform', iconKey: 'Transform', kind: 'button', action: 'Transform', shortcut: 'Ctrl+5' },
    { id: 'ng-model-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-dragger-mode', label: 'Dragger Mode', iconKey: 'DraggerMode', kind: 'split', action: 'draggerMode', menuKey: 'draggerMode' },
    { id: 'ng-model-grid', label: 'Snap to Grid', iconKey: 'SnapToGrid', kind: 'grid-controls' },
    { id: 'ng-model-sep-2', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-pivot', label: 'Pivot', iconKey: 'Pivot', kind: 'split', action: 'editPivotAction', enabledWhen: 'hasSelection', menuKey: 'pivot' },
    { id: 'ng-model-reset-pivot', label: 'Reset Pivot', iconKey: 'ResetPivot', kind: 'button', action: 'resetPivotAction', enabledWhen: 'hasSelection' },
    { id: 'ng-model-sep-3', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-part', label: 'Part', iconKey: 'Part', kind: 'split', action: 'placePartAction', menuKey: 'part' },
    { id: 'ng-model-effect', label: 'Effect', iconKey: 'Effect', kind: 'split', action: 'insertEffectAction', menuKey: 'effect' },
    { id: 'ng-model-sep-4', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-attachment', label: 'Attachment', iconKey: 'Attachment', kind: 'split', action: 'createAttachmentAction', menuKey: 'attachment' },
    { id: 'ng-model-constraint', label: 'Constraint', iconKey: 'Constraint', kind: 'split', action: 'createConstraintAction', menuKey: 'constraint' },
    { id: 'ng-model-weld', label: 'Weld', iconKey: 'Weld', kind: 'split', action: 'createWeldAction', enabledWhen: 'multiPartSelection', menuKey: 'weld' },
    { id: 'ng-model-sep-5', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-material', label: 'Material', iconKey: 'Material', kind: 'split', action: 'materialManagerAction', enabledWhen: 'hasSelection', menuKey: 'material' },
    { id: 'ng-model-color', label: 'Color', iconKey: 'Color', kind: 'split', action: 'actionColorSelector', enabledWhen: 'hasPartSelection', menuKey: 'color' },
    { id: 'ng-model-group', label: 'Group', iconKey: 'Group', kind: 'split', action: 'groupSelectionAction', shortcut: 'Ctrl+G', enabledWhen: 'hasSelection', menuKey: 'group' },
    { id: 'ng-model-lock', label: 'Lock', iconKey: 'Lock', kind: 'split', action: 'lockAction', shortcut: 'Alt+L', enabledWhen: 'hasPartSelection', menuKey: 'lock' },
    { id: 'ng-model-anchor', label: 'Anchor', iconKey: 'Anchor', kind: 'split', action: 'anchorAction', shortcut: 'Alt+A', enabledWhen: 'hasPartSelection', menuKey: 'anchor' },
    { id: 'ng-model-sep-6', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-align', label: 'Align', iconKey: 'Align', kind: 'button', action: 'alignToolAction', enabledWhen: 'hasPartSelection' },
    { id: 'ng-model-sep-7', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-union', label: 'Union', iconKey: 'Union', kind: 'button', action: 'unionSelectionAction', shortcut: 'Ctrl+Shift+G', enabledWhen: 'multiPartSelection' },
    { id: 'ng-model-intersect', label: 'Intersect', iconKey: 'Intersect', kind: 'button', action: 'intersectSelectionAction', enabledWhen: 'multiPartSelection' },
    { id: 'ng-model-negate', label: 'Negate', iconKey: 'Negate', kind: 'button', action: 'negateSelectionAction', shortcut: 'Ctrl+Shift+N', enabledWhen: 'hasPartSelection' },
    { id: 'ng-model-separate', label: 'Separate', iconKey: 'Separate', kind: 'button', action: 'separateSelectionAction', shortcut: 'Ctrl+Shift+U', enabledWhen: 'hasUnionSelection' },
  ],
  Avatar: [
    { id: 'ng-avatar-select', label: 'Select', iconKey: 'Select', kind: 'button', action: 'advArrowToolAction', shortcut: 'Ctrl+1' },
    { id: 'ng-avatar-move', label: 'Move', iconKey: 'Move', kind: 'button', action: 'advTranslateAction', shortcut: 'Ctrl+2' },
    { id: 'ng-avatar-scale', label: 'Scale', iconKey: 'Scale', kind: 'button', action: 'resizeAction', shortcut: 'Ctrl+3' },
    { id: 'ng-avatar-rotate', label: 'Rotate', iconKey: 'Rotate', kind: 'button', action: 'advRotateAction', shortcut: 'Ctrl+4' },
    { id: 'ng-avatar-transform', label: 'Transform', iconKey: 'Transform', kind: 'button', action: 'Transform', shortcut: 'Ctrl+5' },
    { id: 'ng-avatar-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-avatar-dragger-mode', label: 'Dragger Mode', iconKey: 'DraggerMode', kind: 'split', action: 'draggerMode', menuKey: 'draggerMode' },
    { id: 'ng-avatar-grid', label: 'Snap to Grid', iconKey: 'SnapToGrid', kind: 'grid-controls' },
    { id: 'ng-avatar-sep-2', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-avatar-settings', label: 'Avatar Settings', iconKey: 'AvatarSettings', kind: 'button', action: 'luaGameSettingsAction' },
    { id: 'ng-avatar-sep-3', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-avatar-character', label: 'Character', iconKey: 'Character', kind: 'button', action: 'rigBuilderAction' },
    { id: 'ng-avatar-setup', label: 'Setup', iconKey: 'Setup', kind: 'button', action: 'avatarSetupAction' },
    { id: 'ng-avatar-clothing', label: 'Clothing', iconKey: 'Clothing', kind: 'button', action: 'layeredClothingEditorAction' },
    { id: 'ng-avatar-adaptive-anim', label: 'Adaptive Animation', iconKey: 'AdaptiveAnimationSupport', kind: 'button', action: 'adaptiveAnimationSupportAction' },
    { id: 'ng-avatar-sep-4', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-avatar-animation', label: 'Animation', iconKey: 'Animation', kind: 'button', action: 'animationEditorAction' },
    { id: 'ng-avatar-anim-graph', label: 'Animation Graph', iconKey: 'AnimationGraphEditor', kind: 'button', action: 'animationGraphEditorAction' },
  ],
  UI: [
    { id: 'ng-ui-gui', label: 'GUI', iconKey: 'GUI', kind: 'split', action: 'toggleUIMenuAction', menuKey: 'gui' },
    { id: 'ng-ui-frame', label: 'Frame', iconKey: 'Frame', kind: 'split', action: 'insertFrameAction', menuKey: 'uiFrame' },
    { id: 'ng-ui-label', label: 'Label', iconKey: 'Label', kind: 'split', action: 'insertTextLabelAction', menuKey: 'uiLabel' },
    { id: 'ng-ui-input', label: 'Input', iconKey: 'Input', kind: 'split', action: 'insertTextButtonAction', menuKey: 'uiInput' },
    { id: 'ng-ui-appearance', label: 'Appearance', iconKey: 'Appearance', kind: 'split', action: 'insertUiAppearanceAction', menuKey: 'uiAppearance' },
    { id: 'ng-ui-layout', label: 'Layout', iconKey: 'Layout', kind: 'split', action: 'insertUiLayoutAction', menuKey: 'uiLayout' },
    { id: 'ng-ui-constraint', label: 'Constraint', iconKey: 'Constraint', kind: 'split', action: 'insertUiConstraintAction', menuKey: 'uiConstraint' },
    { id: 'ng-ui-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-ui-style-editor', label: 'Style Editor', iconKey: 'StyleEditor', kind: 'toggle', action: 'styleEditorAction' },
    { id: 'ng-ui-animated-image', label: 'Animated Image', iconKey: 'AnimatedImageImporter', kind: 'button', action: 'animatedImageImporterAction' },
  ],
  Script: [
    { id: 'ng-script-back', label: 'Back', iconKey: 'Back', kind: 'button', action: 'scriptNavigateBackAction', shortcut: 'Alt+Left' },
    { id: 'ng-script-forward', label: 'Forward', iconKey: 'Forward', kind: 'button', action: 'scriptNavigateForwardAction', shortcut: 'Alt+Right' },
    { id: 'ng-script-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-script', label: 'Script', iconKey: 'Script', kind: 'split', action: 'insertScriptAction', menuKey: 'script' },
    { id: 'ng-script-sep-2', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-format', label: 'Format', iconKey: 'Format', kind: 'button', action: 'formatDocumentAction', shortcut: 'Alt+Shift+F' },
    { id: 'ng-script-find', label: 'Find', iconKey: 'Find', kind: 'button', action: 'findInScriptsAction', shortcut: 'Ctrl+Shift+F' },
    { id: 'ng-script-line', label: 'Go to Line', iconKey: 'Line', kind: 'button', action: 'goToLineAction', shortcut: 'Ctrl+G' },
    { id: 'ng-script-sep-3', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-command-bar', label: 'Command', iconKey: 'CommandBar', kind: 'toggle', action: 'toggleCommandBarAction' },
    { id: 'ng-script-output', label: 'Output', iconKey: 'Output', kind: 'toggle', action: 'toggleOutputAction' },
    { id: 'ng-script-sep-4', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-breakpoints', label: 'Breakpoints', iconKey: 'Breakpoints', kind: 'toggle', action: 'breakpointsDockWidgetActionV2' },
    { id: 'ng-script-call-stack', label: 'Call Stack', iconKey: 'CallStack', kind: 'toggle', action: 'callStackDockWidgetActionV2' },
    { id: 'ng-script-watch', label: 'Watch', iconKey: 'Watch', kind: 'toggle', action: 'watchDockWidgetActionV2' },
    { id: 'ng-script-sep-5', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-analysis', label: 'Analysis', iconKey: 'Analysis', kind: 'toggle', action: 'toggleScriptAnalysisAction' },
    { id: 'ng-script-performance', label: 'Performance', iconKey: 'Performance', kind: 'toggle', action: 'togglePerformanceAction' },
  ],
  Plugins: [
    { id: 'ng-plugins-manage', label: 'Manage Plugins', iconKey: 'ManagePlugins', kind: 'button', action: 'managePluginsAction' },
    { id: 'ng-plugins-folder', label: 'Plugins Folder', iconKey: 'PluginsFolder', kind: 'button', action: 'openPluginsFolderAction' },
    { id: 'ng-plugins-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-plugins-slot', label: 'Installed Plugins', iconKey: 'Plugins', kind: 'button', action: 'pluginsSlotAction', menuKey: 'plugins' },
    { id: 'ng-plugins-sep-2', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-plugins-avatar-importer', label: 'Avatar Importer', iconKey: 'MeshImporter', kind: 'button', action: 'meshImporterAction' },
    { id: 'ng-plugins-animation', label: 'Animation Editor', iconKey: 'Animation', kind: 'button', action: 'animationEditorAction' },
    { id: 'ng-plugins-rig-builder', label: 'Generate Rig', iconKey: 'Character', kind: 'button', action: 'rigBuilderAction' },
  ],
};

/* ======================= 0.751 SYSTEM MENU SPECS (SystemMenu.xml / StartPageSystemMenu.xml) ======================= */

export const STUDIO_SYSTEM_MENU_SPEC: Readonly<Record<string, ReadonlyArray<string>>> = {
  File: [
    'fileNewAction',
    'fileOpenAction',
    'fileOpenRecentAction',
    'placeCloseAction',
    'meshImporterAction',
    'insertIntoFileAction',
    'exportPlaceAction',
    'exportPlaceAsGltfAction',
    'fileSaveAction',
    'fileSaveAsAction',
    'savePlaceToRobloxAction',
    'savePlaceToRobloxWithNotesAction',
    'savePlaceToRobloxAsAction',
    'publishToRobloxAction',
    'publishToRobloxWithNotesAction',
    'publishToRobloxAsAction',
    'publishAction',
    'downloadPlaceCopyAction',
    'gameSettingsAction',
    'avatarSettingsAction',
    'creatorConfigAction',
    'settingsAction',
    'betaFeaturesAction',
    'flagEditorAction',
    'shortcutHelpAction',
    'fileOpenAutoSavesAction',
    'aboutRobloxAction',
    'fileExitAction',
  ],
  Edit: [
    'undoAction',
    'redoAction',
    'cutAction',
    'copyAction',
    'pasteAction',
    'pasteIntoAction',
    'pasteAtOriginalLocationAction',
    'pasteIntoAtOriginalLocationAction',
    'duplicateSelectionAction',
    'deleteSelectedAction',
    'groupSelectionAction',
    'groupSelectionFolderAction',
    'ungroupSelectionAction',
    'lockAction',
    'lockToolAction',
    'unlockAllAction',
    'anchorAction',
    'anchorToolAction',
    'selectAllAction',
    'convertToPackageAction',
    'updateToLatestPackageAction',
    'saveAsDefaultInstanceAction',
    'resetDefaultInstanceAction',
    'FORMATALL_ScriptingCmd',
    'FORMATSEL_ScriptingCmd',
    'INDENT_ScriptingCmd',
    'UNINDENT_ScriptingCmd',
  ],
  View: [
    'zoomInAction',
    'zoomOutAction',
    'actionFullScreen',
    'viewSelectorAction',
    'toggleGlobalWindControlDockAction',
    'toggle3DGridAction',
    'gridSizeToTwoAction',
    'gridSizeToFourAction',
    'gridSizeToSixteenAction',
    'toggleGridMaterialAction',
    'toggleWireframeRenderingAction',
    'toggleUIVisibilityAction',
    'showWeldsAction',
    'showConstraintDetailsAction',
    'UNFOLDALL_ScriptingCmd',
    'FOLDALL_ScriptingCmd',
    'TOGGLECOMMENT_ScriptingCmd',
    'screenShotAction',
    'audioToggleAction',
  ],
  Plugins: [
    'managePluginsAction',
    'openPluginsFolderAction',
    'selectionSaveAsPluginAction',
    'publishAsPluginAction',
  ],
  Test: [
    'simulationPlayAction',
    'simulationPlayFromCameraAction',
    'simulationRunAction',
    'startTeamTestAction',
    'startServerAction',
    'deviceEmulatorToggleAction',
    'deviceEmulatorToggleControlsWidgetAction',
    'playerEmulatorToggleAction',
    'neverBreakOnScriptErrorsAction',
    'breakOnAllScriptErrorsAction',
    'breakOnUnhandledScriptErrorsAction',
    'RELOADSCRIPT_ScriptingCmd',
    'stepIntoActionV2',
    'stepOutActionV2',
    'stepOverActionV2',
    'simulationToggleAccuratePlaySoloAction',
    'toggleClientViewportAction',
    'toggleServerViewportAction',
    'addClientsAction',
    'simulationPauseAllAction',
    'simulationPauseActionV3',
    'simulationResumeAllAction',
    'simulationResumeActionV2',
    'simulationResumeActionV3',
    'simulationStepForwardAllAction',
    'simulationStepForwardAction',
    'simulationResetAction',
    'cleanupServersAndPlayersAction',
    'cleanupTeamTestAction',
    'exitClientAction',
  ],
  Window: [
    'luaToolboxAction',
    'togglePropertiesDockAction',
    'toggleObjectExplorerDockAction',
    'toggleOutputWindowDockAction',
    'togglePlaceVersionHistoryAction',
    'toggleAssistantDockAction',
    'toggleStudioActivityFeedAction',
    'toggleAssetManagerDockAction',
    'toggleBasicObjectsDockAction',
    'alignToolAction',
    'collisionGroupsEditorAction',
    'materialManagerAction',
    'materialGeneratorAction',
    'toggleTerrainToolsDockAction',
    'terrainPaletteEditorAction',
    'textureGeneratorAction',
    'toggleAudioActivityMonitorAction',
    'animationEditorAction',
    'layeredClothingEditorAction',
    'avatarPreviewerAction',
    'toggleStudioAnnotationsAction',
    'toggleLiveCollaboratorsAction',
    'openManageCollaborators',
    'breakpointsDockWidgetActionV2',
    'callStackDockWidgetActionV2',
    'watchDockWidgetActionV2',
    'toggleStudioInternalDebuggerDockAction',
    'toggleInputActionManagerDockAction',
    'toggleLocalizationToolsAction',
    'toggleDiagnosticsDockAction',
    'MicroprofilerToggleAction',
    'testNetworkStatsAction',
    'testSummaryStatsAction',
    'testPhysicsStatsAction',
    'testRenderStatsAction',
    'testStatsAction',
    'toggleSceneAnalysisAction',
    'toggleCollectionDebugger',
    'viewCommandBarAction',
    'toggleDraftsDockAction',
    'toggleFindReplaceAllWidgetAction',
    'objectBrowserAction',
    'toggleScriptAnalysisDockAction',
    'toggleScriptPerformanceDockAction',
    'executeScriptAction',
    'toggleTagEditorDockAction',
    'toggleTaskSchedulerDockAction',
    'toggleInspectorAction',
    'toggleStorybookAction',
    'toggleUserInputPlaybackAction',
    'resetViewAction',
  ],
  Help: [
    'openDocumentationUrl',
    'openTutorialsUrl',
    'openDeveloperForumUrl',
    'startStudioTour',
    'reportIllegalContentAction',
    'openLogsFolderAction',
  ],
};

export const STUDIO_START_PAGE_SYSTEM_MENU_SPEC: Readonly<Record<string, ReadonlyArray<string>>> = {
  File: [
    'fileNewAction',
    'fileOpenAction',
    'fileOpenRecentAction',
    'settingsAction',
    'betaFeaturesAction',
    'flagEditorAction',
    'shortcutHelpAction',
    'fileOpenAutoSavesAction',
    'aboutRobloxAction',
    'fileExitAction',
  ],
  Plugins: ['managePluginsAction', 'openPluginsFolderAction'],
  Help: [
    'openDocumentationUrl',
    'openTutorialsUrl',
    'openDeveloperForumUrl',
    'startStudioTour',
    'reportIllegalContentAction',
    'openLogsFolderAction',
  ],
};

export interface StudioSystemMenuParityReport {
  scope: 'place' | 'startPage';
  totalUnique: number;
  registeredCount: number;
  missingCount: number;
  coveragePct: number;
  registered: string[];
  missing: string[];
  byMenu: Record<string, { total: number; registered: number; missing: number }>;
}

/**
 * Audits STUDIO_RIBBON_ITEMS coverage against the staged Roblox Studio 0.751
 * SystemMenu.xml ('place') or StartPageSystemMenu.xml ('startPage') action catalog.
 */
export function getSystemMenuParityReport(
  scope: 'place' | 'startPage' = 'place'
): StudioSystemMenuParityReport {
  const spec = scope === 'startPage' ? STUDIO_START_PAGE_SYSTEM_MENU_SPEC : STUDIO_SYSTEM_MENU_SPEC;
  const seen = new Set<string>();
  const registered: string[] = [];
  const missing: string[] = [];
  const byMenu: Record<string, { total: number; registered: number; missing: number }> = {};

  for (const [menuName, actions] of Object.entries(spec)) {
    let menuReg = 0;
    let menuMiss = 0;
    for (const act of actions) {
      const present = Boolean(findRibbonItem(act));
      if (present) menuReg++;
      else menuMiss++;
      if (!seen.has(act)) {
        seen.add(act);
        if (present) registered.push(act);
        else missing.push(act);
      }
    }
    byMenu[menuName] = { total: actions.length, registered: menuReg, missing: menuMiss };
  }

  const totalUnique = seen.size;
  const coveragePct = totalUnique > 0 ? Math.round((registered.length / totalUnique) * 1000) / 10 : 100;
  return {
    scope,
    totalUnique,
    registeredCount: registered.length,
    missingCount: missing.length,
    coveragePct,
    registered,
    missing,
    byMenu,
  };
}
