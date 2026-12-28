/* Roblox Studio 0.578 Declarative Ribbon Registry & Parity Audit Helper
 * Grounded in docs/studio-0578-ida-ui-spec.json and src/studio_decomp/wasm_ui_driver.c.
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
} as const;

export const STUDIO_VERB_IDS = {
  COPY_OR_PASTE: 1,
  CUT: 2,
  INSERT_PART: 3,
  CYCLE_COLOR: 4,
  GROUP: 5,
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
} as const;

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

function capabilityGatedAction(
  label: string,
  requiredCapability: string,
  reason: string
): (ctx: unknown) => void {
  const message = `[CAPABILITY-GATED] ${label}: requires "${requiredCapability}" - ${reason}`;
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    emitLog(ctx, message);
  };
}

function statusNoticeAction(
  status: 'DEAD' | 'MISSING',
  message: string
): (ctx: unknown) => void {
  const formatted = `[${status}] ${message}`;
  return (raw) => {
    const ctx = asCtx(raw);
    if (!ctx) return;
    emitLog(ctx, formatted);
  };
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
    eventId: STUDIO_VERB_IDS.COPY_OR_PASTE,
    action: verbAction(STUDIO_VERB_IDS.COPY_OR_PASTE),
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
    eventId: STUDIO_VERB_IDS.COPY_OR_PASTE,
    action: verbAction(STUDIO_VERB_IDS.COPY_OR_PASTE),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('lockAction', 'Toggled Lock mode'),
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
    eventKind: STUDIO_EVENT_IDS.SET_PART_PROP,
    eventArg: 'anchored=1',
    action: (raw) => {
      const ctx = asCtx(raw);
      if (!ctx || !ctx.selectedId || ctx.selectedId < 100) return;
      ctx.dispatchEvent(STUDIO_EVENT_IDS.SET_PART_PROP, ctx.selectedId, 'anchored=1');
    },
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
    icon: 'simulationResumeActionV2',
    shortcut: 'F5',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.INVOKE_VERB,
    eventId: STUDIO_VERB_IDS.PLAY_TOGGLE,
    action: verbAction(STUDIO_VERB_IDS.PLAY_TOGGLE),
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
    eventId: 1,
    action: gizmoAction(1),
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
    eventId: 0,
    action: verbAction(0, '1'),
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
    eventId: 0,
    action: verbAction(0, '1'),
  },
  {
    id: 'setRotateIncrementAction',
    label: 'Rotate Increment',
    realStudioLabel: 'Rotate Increment (Snap to Grid)',
    tab: 'MODEL',
    group: 'Snap to Grid',
    extraTabs: [{ tab: 'AVATAR', group: 'Snap to Grid' }],
    icon: 'setRotateIncrementAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('setRotateIncrementAction', 'Updated Rotate snap increment'),
  },
  {
    id: 'setDragGridIncrementAction',
    label: 'Move Increment',
    realStudioLabel: 'Move Increment (Snap to Grid)',
    tab: 'MODEL',
    group: 'Snap to Grid',
    extraTabs: [{ tab: 'AVATAR', group: 'Snap to Grid' }],
    icon: 'setDragGridIncrementAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('setDragGridIncrementAction', 'Updated Move snap increment'),
  },
  {
    id: 'editPivotAction',
    label: 'Edit Pivot',
    realStudioLabel: 'Edit Pivot',
    tab: 'MODEL',
    group: 'Pivot',
    icon: 'editPivotAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('editPivotAction', 'Toggled Edit Pivot'),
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
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('clearPivotAction', 'Reset pivot offset'),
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
    icon: 'RobloxUIEditor',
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('unionSelectionAction', 'Union selected parts'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('intersectSelectionAction', 'Intersect selected parts'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('negateSelectionAction', 'Negate selected part'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('separateSelectionAction', 'Separate UnionOperation'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('showWeldsAction', 'Toggled Show Welds'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('showConstraintDetailsAction', 'Toggled Constraint Details'),
  },
  {
    id: 'constraintDrawOnTopAction',
    label: 'Draw On Top',
    realStudioLabel: 'Draw On Top',
    tab: 'MODEL',
    group: 'Constraints',
    size: 'small',
    icon: 'constraintDrawOnTopAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('constraintDrawOnTopAction', 'Toggled Constraint Draw On Top'),
  },
  {
    id: 'constraintGizmoScaleAction',
    label: 'Scale',
    realStudioLabel: 'Scale (Constraint Gizmo)',
    tab: 'MODEL',
    group: 'Constraints',
    size: 'small',
    icon: 'constraintGizmoScaleAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('constraintGizmoScaleAction', 'Cycled Constraint Gizmo Scale'),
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
    icon: 'startLocationAction',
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('executeScriptAction', 'Run Script triggered'),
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
    eventId: STUDIO_VERB_IDS.PLAY_TOGGLE,
    action: verbAction(STUDIO_VERB_IDS.PLAY_TOGGLE),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('deviceEmulatorToggleAction', 'Cycled Device Emulator preset'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('playerEmulatorToggleAction', 'Toggled Player Emulator'),
  },
  {
    id: 'audioToggleAction',
    label: 'Mute',
    realStudioLabel: 'Mute',
    tab: 'TEST',
    group: 'Audio',
    icon: 'audioToggleAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('audioToggleAction', 'Toggled Audio Mute'),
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
    icon: 'callStackDockWidgetActionV2',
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
    icon: 'breakpointsDockWidgetActionV2',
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
    icon: 'watchDockWidgetActionV2',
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('viewSelectorAction', 'Toggled View Selector'),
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
    icon: 'actionFullScreen',
    shortcut: 'F11',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('actionFullScreen', 'Toggled Full Screen'),
  },
  {
    id: 'screenShotAction',
    label: 'Screen Shot',
    realStudioLabel: 'Screen Shot',
    tab: 'VIEW',
    group: 'Actions',
    icon: 'screenShotAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('screenShotAction', 'Captured viewport screenshot'),
  },
  {
    id: 'toggleVideoRecordAction',
    label: 'Record Video',
    realStudioLabel: 'Record Video',
    tab: 'VIEW',
    group: 'Actions',
    icon: 'toggleVideoRecordAction',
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('gridSizeToTwoAction', 'Grid size set to 2 studs'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('gridSizeToFourAction', 'Grid size set to 4 studs'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('gridSizeToSixteenAction', 'Grid size set to 16 studs'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('toggle3DGridAction', 'Toggled Show Grid'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('toggleGridMaterialAction', 'Toggled Grid Material'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('toggleWireframeRenderingAction', 'Toggled Wireframe Rendering'),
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
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('toggleUIVisibilityAction', 'Toggled UI Visibility'),
  },
  {
    id: 'switchWindowsMenu',
    label: 'Switch Windows',
    realStudioLabel: 'Switch Windows',
    tab: 'VIEW',
    group: 'Settings',
    icon: 'switchWindowsMenu',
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
    icon: 'DEPRECATED_toggleBoundingBoxVisibilityAction',
    enabled: true,
    status: 'WORKING',
    eventKind: STUDIO_EVENT_IDS.LOG_OUTPUT,
    action: clientUiAction('DEPRECATED_toggleBoundingBoxVisibilityAction', 'Toggled Bounding Boxes'),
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
    shortcut: 'Shift+F5',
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
    eventArg: 'game_settings:security',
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
    eventArg: 'publish_to_roblox',
    action: modalAction('publish_to_roblox'),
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

export function findRibbonItem(idOrAction: string): StudioRibbonItem | undefined {
  const key = idOrAction.trim();
  if (!key) return undefined;
  return STUDIO_RIBBON_ITEMS.find((item) => item.id === key || item.label === key);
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
  enabledWhen?: StudioRibbonEnabledWhen;
  menuKey?: string;
}

export const NEXTGEN_RIBBON_TABS: Record<NextGenTabName, ReadonlyArray<NextGenRibbonControl>> = {
  Home: [
    { id: 'ng-home-select', label: 'Select', iconKey: 'Select', kind: 'button', action: 'advArrowToolAction' },
    { id: 'ng-home-move', label: 'Move', iconKey: 'Move', kind: 'button', action: 'advTranslateAction' },
    { id: 'ng-home-scale', label: 'Scale', iconKey: 'Scale', kind: 'button', action: 'resizeAction' },
    { id: 'ng-home-rotate', label: 'Rotate', iconKey: 'Rotate', kind: 'button', action: 'advRotateAction' },
    { id: 'ng-home-transform', label: 'Transform', iconKey: 'Transform', kind: 'button', action: 'Transform' },
    { id: 'ng-home-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-home-dragger-mode', label: 'Dragger Mode', iconKey: 'DraggerMode', kind: 'split', action: 'draggerMode', menuKey: 'draggerMode' },
    { id: 'ng-home-grid', label: 'Snap to Grid', iconKey: 'SnapToGrid', kind: 'grid-controls' },
    { id: 'ng-home-sep-2', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-home-part', label: 'Part', iconKey: 'Part', kind: 'split', action: 'placePartAction', menuKey: 'part' },
    { id: 'ng-home-terrain', label: 'Terrain', iconKey: 'Terrain', kind: 'button', action: 'toggleTerrainToolsDockAction' },
    { id: 'ng-home-character', label: 'Character', iconKey: 'Character', kind: 'button', action: 'rigBuilderAction' },
    { id: 'ng-home-gui', label: 'GUI', iconKey: 'GUI', kind: 'split', action: 'toggleUIMenuAction', menuKey: 'gui' },
    { id: 'ng-home-script', label: 'Script', iconKey: 'Script', kind: 'button', action: 'insertScriptAction' },
    { id: 'ng-home-mesh-importer', label: 'Import 3D', iconKey: 'MeshImporter', kind: 'button', action: 'meshImporterAction' },
    { id: 'ng-home-sep-3', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-home-material', label: 'Material', iconKey: 'Material', kind: 'split', action: 'materialManagerAction', enabledWhen: 'hasSelection', menuKey: 'material' },
    { id: 'ng-home-color', label: 'Color', iconKey: 'Color', kind: 'button', action: 'actionColorSelector', enabledWhen: 'hasPartSelection' },
    { id: 'ng-home-group', label: 'Group', iconKey: 'Group', kind: 'split', action: 'groupSelectionAction', enabledWhen: 'hasSelection', menuKey: 'group' },
    { id: 'ng-home-lock', label: 'Lock', iconKey: 'Lock', kind: 'split', action: 'lockAction', enabledWhen: 'hasPartSelection', menuKey: 'lock' },
    { id: 'ng-home-anchor', label: 'Anchor', iconKey: 'Anchor', kind: 'button', action: 'anchorAction', enabledWhen: 'hasPartSelection' },
    { id: 'ng-home-sep-4', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-home-explorer', label: 'Explorer', iconKey: 'Explorer', kind: 'toggle', action: 'toggleExplorerAction' },
    { id: 'ng-home-properties', label: 'Properties', iconKey: 'Properties', kind: 'toggle', action: 'togglePropertiesAction' },
    { id: 'ng-home-toolbox', label: 'Toolbox', iconKey: 'Toolbox', kind: 'toggle', action: 'luaToolboxAction' },
    { id: 'ng-home-asset-manager', label: 'Asset Manager', iconKey: 'AssetManager', kind: 'toggle', action: 'toggleAssetManagerAction' },
  ],
  Model: [
    { id: 'ng-model-select', label: 'Select', iconKey: 'Select', kind: 'button', action: 'advArrowToolAction' },
    { id: 'ng-model-move', label: 'Move', iconKey: 'Move', kind: 'button', action: 'advTranslateAction' },
    { id: 'ng-model-scale', label: 'Scale', iconKey: 'Scale', kind: 'button', action: 'resizeAction' },
    { id: 'ng-model-rotate', label: 'Rotate', iconKey: 'Rotate', kind: 'button', action: 'advRotateAction' },
    { id: 'ng-model-transform', label: 'Transform', iconKey: 'Transform', kind: 'button', action: 'Transform' },
    { id: 'ng-model-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-dragger-mode', label: 'Dragger Mode', iconKey: 'DraggerMode', kind: 'split', action: 'draggerMode', menuKey: 'draggerMode' },
    { id: 'ng-model-grid', label: 'Snap to Grid', iconKey: 'SnapToGrid', kind: 'grid-controls' },
    { id: 'ng-model-sep-2', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-pivot', label: 'Pivot', iconKey: 'Pivot', kind: 'button', action: 'editPivotAction', enabledWhen: 'hasSelection' },
    { id: 'ng-model-reset-pivot', label: 'Reset Pivot', iconKey: 'ResetPivot', kind: 'button', action: 'resetPivotAction', enabledWhen: 'hasSelection' },
    { id: 'ng-model-sep-3', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-part', label: 'Part', iconKey: 'Part', kind: 'split', action: 'placePartAction', menuKey: 'part' },
    { id: 'ng-model-effect', label: 'Effect', iconKey: 'Effect', kind: 'split', action: 'insertEffectAction', menuKey: 'effect' },
    { id: 'ng-model-sep-4', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-attachment', label: 'Attachment', iconKey: 'Attachment', kind: 'button', action: 'createAttachmentAction' },
    { id: 'ng-model-constraint', label: 'Constraint', iconKey: 'Constraint', kind: 'split', action: 'createConstraintAction', menuKey: 'constraint' },
    { id: 'ng-model-weld', label: 'Weld', iconKey: 'Weld', kind: 'button', action: 'createWeldAction', enabledWhen: 'multiPartSelection' },
    { id: 'ng-model-sep-5', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-material', label: 'Material', iconKey: 'Material', kind: 'split', action: 'materialManagerAction', enabledWhen: 'hasSelection', menuKey: 'material' },
    { id: 'ng-model-color', label: 'Color', iconKey: 'Color', kind: 'button', action: 'actionColorSelector', enabledWhen: 'hasPartSelection' },
    { id: 'ng-model-group', label: 'Group', iconKey: 'Group', kind: 'split', action: 'groupSelectionAction', enabledWhen: 'hasSelection', menuKey: 'group' },
    { id: 'ng-model-lock', label: 'Lock', iconKey: 'Lock', kind: 'split', action: 'lockAction', enabledWhen: 'hasPartSelection', menuKey: 'lock' },
    { id: 'ng-model-anchor', label: 'Anchor', iconKey: 'Anchor', kind: 'button', action: 'anchorAction', enabledWhen: 'hasPartSelection' },
    { id: 'ng-model-sep-6', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-align', label: 'Align', iconKey: 'Align', kind: 'button', action: 'alignToolAction', enabledWhen: 'multiPartSelection' },
    { id: 'ng-model-sep-7', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-model-union', label: 'Union', iconKey: 'Union', kind: 'button', action: 'unionSelectionAction', enabledWhen: 'multiPartSelection' },
    { id: 'ng-model-intersect', label: 'Intersect', iconKey: 'Intersect', kind: 'button', action: 'intersectSelectionAction', enabledWhen: 'multiPartSelection' },
    { id: 'ng-model-negate', label: 'Negate', iconKey: 'Negate', kind: 'button', action: 'negateSelectionAction', enabledWhen: 'hasPartSelection' },
    { id: 'ng-model-separate', label: 'Separate', iconKey: 'Separate', kind: 'button', action: 'separateSelectionAction', enabledWhen: 'hasUnionSelection' },
  ],
  Avatar: [
    { id: 'ng-avatar-select', label: 'Select', iconKey: 'Select', kind: 'button', action: 'advArrowToolAction' },
    { id: 'ng-avatar-move', label: 'Move', iconKey: 'Move', kind: 'button', action: 'advTranslateAction' },
    { id: 'ng-avatar-scale', label: 'Scale', iconKey: 'Scale', kind: 'button', action: 'resizeAction' },
    { id: 'ng-avatar-rotate', label: 'Rotate', iconKey: 'Rotate', kind: 'button', action: 'advRotateAction' },
    { id: 'ng-avatar-transform', label: 'Transform', iconKey: 'Transform', kind: 'button', action: 'Transform' },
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
    { id: 'ng-ui-frame', label: 'Frame', iconKey: 'Frame', kind: 'button', action: 'insertFrameAction' },
    { id: 'ng-ui-label', label: 'Label', iconKey: 'Label', kind: 'button', action: 'insertTextLabelAction' },
    { id: 'ng-ui-input', label: 'Input', iconKey: 'Input', kind: 'button', action: 'insertTextButtonAction' },
    { id: 'ng-ui-appearance', label: 'Appearance', iconKey: 'Appearance', kind: 'button', action: 'insertUiAppearanceAction' },
    { id: 'ng-ui-layout', label: 'Layout', iconKey: 'Layout', kind: 'button', action: 'insertUiLayoutAction' },
    { id: 'ng-ui-constraint', label: 'Constraint', iconKey: 'Constraint', kind: 'button', action: 'insertUiConstraintAction' },
    { id: 'ng-ui-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-ui-style-editor', label: 'Style Editor', iconKey: 'StyleEditor', kind: 'toggle', action: 'styleEditorAction' },
    { id: 'ng-ui-animated-image', label: 'Animated Image', iconKey: 'AnimatedImageImporter', kind: 'button', action: 'animatedImageImporterAction' },
  ],
  Script: [
    { id: 'ng-script-back', label: 'Back', iconKey: 'Back', kind: 'button', action: 'scriptNavigateBackAction' },
    { id: 'ng-script-forward', label: 'Forward', iconKey: 'Forward', kind: 'button', action: 'scriptNavigateForwardAction' },
    { id: 'ng-script-sep-1', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-script', label: 'Script', iconKey: 'Script', kind: 'button', action: 'insertScriptAction' },
    { id: 'ng-script-sep-2', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-format', label: 'Format', iconKey: 'Format', kind: 'button', action: 'formatDocumentAction' },
    { id: 'ng-script-find', label: 'Find', iconKey: 'Find', kind: 'button', action: 'findInScriptsAction' },
    { id: 'ng-script-line', label: 'Go to Line', iconKey: 'Line', kind: 'button', action: 'goToLineAction' },
    { id: 'ng-script-sep-3', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-command-bar', label: 'Command', iconKey: 'CommandBar', kind: 'toggle', action: 'toggleCommandBarAction' },
    { id: 'ng-script-output', label: 'Output', iconKey: 'Output', kind: 'toggle', action: 'toggleOutputAction' },
    { id: 'ng-script-sep-4', label: '', iconKey: '', kind: 'separator' },
    { id: 'ng-script-breakpoints', label: 'Breakpoints', iconKey: 'Breakpoints', kind: 'toggle', action: 'toggleBreakpointsAction' },
    { id: 'ng-script-call-stack', label: 'Call Stack', iconKey: 'CallStack', kind: 'toggle', action: 'toggleCallStackAction' },
    { id: 'ng-script-watch', label: 'Watch', iconKey: 'Watch', kind: 'toggle', action: 'toggleWatchAction' },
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
