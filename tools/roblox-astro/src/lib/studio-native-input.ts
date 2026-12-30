// Native browser input integration for Roblox Studio 0.751 (C11/WASM).
// Handles file open/save, drag-and-drop .rbxl/.rbxlx/.rbxm/.rbxmx, clipboard
// verbs, keyboard shortcuts, camera orbit/pan/fly/zoom, and context menu routing.

import {
  EXPLORER_RIGHT_CLICK_MENU,
  type StudioContextMenuItem,
} from './studio-context-menus';

export type ExplorerContextMenuActionRouteKind =
  | 'callback'
  | 'dispatch'
  | 'capability-gated';

export interface ExplorerContextMenuDispatchResult {
  handled: boolean;
  actionId: string;
  route: ExplorerContextMenuActionRouteKind;
  eventKind?: 9 | 14 | 15 | 24;
  eventId?: number;
  eventArg?: string;
  requiredCapability?: string;
  message?: string;
}

export interface ExplorerContextMenuActionContext {
  targetId?: number;
  dispatchEvent: (kind: number, id?: number, arg?: string) => void;
  onNotify?: (msg: string) => void;
  onUndo?: (targetId: number) => void | Promise<void>;
  onRedo?: (targetId: number) => void | Promise<void>;
  onCut?: (targetId: number) => void | Promise<void>;
  onCopy?: (targetId: number) => void | Promise<void>;
  onPaste?: (targetId: number) => void | Promise<void>;
  onPasteInto?: (targetId: number) => void | Promise<void>;
  onPasteAtOriginalLocation?: (targetId: number) => void | Promise<void>;
  onPasteIntoAtOriginalLocation?: (targetId: number) => void | Promise<void>;
  onDuplicate?: (targetId: number) => void | Promise<void>;
  onDelete?: (targetId: number) => void | Promise<void>;
  onRename?: (targetId: number) => void | Promise<void>;
  onGroup?: (targetId: number) => void | Promise<void>;
  onGroupAsFolder?: (targetId: number) => void | Promise<void>;
  onUngroup?: (targetId: number) => void | Promise<void>;
  onToggleLock?: (targetId: number) => void | Promise<void>;
  onUnlockAll?: (targetId: number) => void | Promise<void>;
  onToggleAnchor?: (targetId: number) => void | Promise<void>;
  onSelectChildren?: (targetId: number) => void | Promise<void>;
  onSelectParent?: (targetId: number) => void | Promise<void>;
  onSelectAll?: (targetId: number) => void | Promise<void>;
  onInvertSelection?: (targetId: number) => void | Promise<void>;
  onDeselect?: (targetId: number) => void | Promise<void>;
  onFocusCamera?: (targetId: number) => void | Promise<void>;
  onInsertObject?: (targetId: number) => void | Promise<void>;
  onInsertPart?: (targetId: number) => void | Promise<void>;
  onInsertFromFile?: (targetId: number) => void | Promise<void>;
  onExportSelection?: (targetId: number) => void | Promise<void>;
  onSaveToRoblox?: (targetId: number) => void | Promise<void>;
  onCollapseAll?: (targetId: number) => void | Promise<void>;
  onExpandAll?: (targetId: number) => void | Promise<void>;
  onToggleExplorer?: (targetId: number) => void | Promise<void>;
  onToggleProperties?: (targetId: number) => void | Promise<void>;
  onToggleOutput?: (targetId: number) => void | Promise<void>;
  onToggleCommandBar?: (targetId: number) => void | Promise<void>;
  onToggleShowWelds?: (targetId: number) => void | Promise<void>;
  onToggleConstraintDetails?: (targetId: number) => void | Promise<void>;
  onToggle3DGrid?: (targetId: number) => void | Promise<void>;
  onToggleSnapToGrid?: (targetId: number) => void | Promise<void>;
  onGridSizeToTwo?: (targetId: number) => void | Promise<void>;
  onGridSizeToFour?: (targetId: number) => void | Promise<void>;
  onGridSizeToSixteen?: (targetId: number) => void | Promise<void>;
  onToggleWireframe?: (targetId: number) => void | Promise<void>;
  onToggleUIVisibility?: (targetId: number) => void | Promise<void>;
  onToggleGridMaterial?: (targetId: number) => void | Promise<void>;
  onToggleBoundingBoxes?: (targetId: number) => void | Promise<void>;
  onToggleSnapRotate?: (targetId: number) => void | Promise<void>;
  onTogglePivotIndicator?: (targetId: number) => void | Promise<void>;
  onResetPivot?: (targetId: number) => void | Promise<void>;
  onToggleEditPivot?: (targetId: number) => void | Promise<void>;
  onResetCamera?: (targetId: number) => void | Promise<void>;
  onUnion?: (targetId: number) => void | Promise<void>;
  onIntersect?: (targetId: number) => void | Promise<void>;
  onNegate?: (targetId: number) => void | Promise<void>;
  onSeparate?: (targetId: number) => void | Promise<void>;
  onClearOutput?: (targetId: number) => void | Promise<void>;
  onToggleAudio?: (targetId: number) => void | Promise<void>;
  onToggleViewSelector?: (targetId: number) => void | Promise<void>;
  onToggleConstraintDrawOnTop?: (targetId: number) => void | Promise<void>;
  onToggleGlobalWind?: (targetId: number) => void | Promise<void>;
  onOpenToolbox?: (targetId: number) => void | Promise<void>;
  onOpenAssetManager?: (targetId: number) => void | Promise<void>;
  onOpenMaterialManager?: (targetId: number) => void | Promise<void>;
  onOpenTerrainTools?: (targetId: number) => void | Promise<void>;
  onOpenCollisionGroups?: (targetId: number) => void | Promise<void>;
  onOpenAlignTool?: (targetId: number) => void | Promise<void>;
  onOpenGameSettings?: (targetId: number) => void | Promise<void>;
  onOpenManagePlugins?: (targetId: number) => void | Promise<void>;
  onOpenInsertService?: (targetId: number) => void | Promise<void>;
  onOpenRigBuilder?: (targetId: number) => void | Promise<void>;
  onRotatePart?: (targetId: number) => void | Promise<void>;
  onRotatePartReverse?: (targetId: number) => void | Promise<void>;
  onTiltPart?: (targetId: number) => void | Promise<void>;
  onTiltPartReverse?: (targetId: number) => void | Promise<void>;
  onPauseSimulation?: (targetId: number) => void | Promise<void>;
  onResumeSimulation?: (targetId: number) => void | Promise<void>;
}

export interface ExplorerContextMenuEntry extends StudioContextMenuItem {
  route: ExplorerContextMenuActionRouteKind | 'separator';
  onSelect?: () => ExplorerContextMenuDispatchResult;
}

interface ExplorerActionRouteSpec {
  callbackKey: Exclude<
    keyof ExplorerContextMenuActionContext,
    'targetId' | 'dispatchEvent' | 'onNotify'
  >;
  label: string;
  eventKind?: 9 | 14 | 15 | 24;
  eventId?: number;
  eventArg?: string;
  requiredCapability?: string;
  gatedReason?: string;
}

const EXPLORER_ACTION_ROUTES: Readonly<Record<string, ExplorerActionRouteSpec>> = {
  undoAction: {
    callbackKey: 'onUndo',
    label: 'Undo',
    eventKind: 9,
    eventId: 28,
    eventArg: '',
  },
  redoAction: {
    callbackKey: 'onRedo',
    label: 'Redo',
    eventKind: 9,
    eventId: 29,
    eventArg: '',
  },
  cutAction: {
    callbackKey: 'onCut',
    label: 'Cut',
    eventKind: 9,
    eventId: 2,
    eventArg: '',
  },
  copyAction: {
    callbackKey: 'onCopy',
    label: 'Copy',
    eventKind: 9,
    eventId: 1,
    eventArg: '',
  },
  pasteAction: {
    callbackKey: 'onPaste',
    label: 'Paste',
    eventKind: 9,
    eventId: 30,
    eventArg: '',
  },
  pasteIntoAction: {
    callbackKey: 'onPasteInto',
    label: 'Paste Into',
    eventKind: 9,
    eventId: 31,
    eventArg: '',
  },
  pasteAtOriginalLocationAction: {
    callbackKey: 'onPasteAtOriginalLocation',
    label: 'Paste at Original Location',
    eventKind: 9,
    eventId: 37,
    eventArg: '',
  },
  pasteIntoAtOriginalLocationAction: {
    callbackKey: 'onPasteIntoAtOriginalLocation',
    label: 'Paste Into at Original Location',
    eventKind: 9,
    eventId: 38,
    eventArg: '',
  },
  duplicateSelectionAction: {
    callbackKey: 'onDuplicate',
    label: 'Duplicate',
    eventKind: 9,
    eventId: 27,
    eventArg: '',
  },
  deleteSelectedInstanceAction: {
    callbackKey: 'onDelete',
    label: 'Delete',
    eventKind: 9,
    eventId: 26,
    eventArg: '',
  },
  // Studio 0.751 SystemMenu.xml canonical actionId alias for Delete
  deleteSelectedAction: {
    callbackKey: 'onDelete',
    label: 'Delete',
    eventKind: 9,
    eventId: 26,
    eventArg: '',
  },
  renameObjectAction: {
    callbackKey: 'onRename',
    label: 'Rename',
    eventKind: 15,
    eventArg: 'explorer:renameObjectAction',
  },
  groupSelectionAction: {
    callbackKey: 'onGroup',
    label: 'Group',
    eventKind: 9,
    eventId: 5,
    eventArg: '',
  },
  groupSelectionAsFolderAction: {
    callbackKey: 'onGroupAsFolder',
    label: 'Group as a Folder',
    eventKind: 9,
    eventId: 32,
    eventArg: '',
  },
  // Studio 0.751 SystemMenu.xml canonical actionId alias for Group as a Folder
  groupSelectionFolderAction: {
    callbackKey: 'onGroupAsFolder',
    label: 'Group as a Folder',
    eventKind: 9,
    eventId: 32,
    eventArg: '',
  },
  ungroupSelectionAction: {
    callbackKey: 'onUngroup',
    label: 'Ungroup',
    eventKind: 9,
    eventId: 6,
    eventArg: '',
  },
  lockAction: {
    callbackKey: 'onToggleLock',
    label: 'Lock',
    eventKind: 9,
    eventId: 34,
    eventArg: '',
  },
  unlockAllAction: {
    callbackKey: 'onUnlockAll',
    label: 'Unlock All',
    eventKind: 9,
    eventId: 39,
    eventArg: '',
  },
  anchorAction: {
    callbackKey: 'onToggleAnchor',
    label: 'Anchor',
    eventKind: 9,
    eventId: 35,
    eventArg: '',
  },
  selectChildrenAction: {
    callbackKey: 'onSelectChildren',
    label: 'Select Children',
    eventKind: 9,
    eventId: 33,
    eventArg: '',
  },
  selectParentAction: {
    callbackKey: 'onSelectParent',
    label: 'Select Parent',
    eventKind: 9,
    eventId: 70,
    eventArg: '',
  },
  selectAllAction: {
    callbackKey: 'onSelectAll',
    label: 'Select All',
    eventKind: 9,
    eventId: 36,
    eventArg: '',
  },
  invertSelectionAction: {
    callbackKey: 'onInvertSelection',
    label: 'Invert Selection',
    eventKind: 9,
    eventId: 42,
    eventArg: '',
  },
  deselectAction: {
    callbackKey: 'onDeselect',
    label: 'Deselect',
    eventKind: 9,
    eventId: 43,
    eventArg: '',
  },
  zoomToAction: {
    callbackKey: 'onFocusCamera',
    label: 'Zoom To',
    eventKind: 15,
    eventArg: 'explorer:zoomToAction',
  },
  insertObjectAction: {
    callbackKey: 'onInsertObject',
    label: 'Insert Object...',
    eventKind: 14,
    eventId: 0,
    eventArg: 'insert_object',
  },
  PartLargeAction: {
    callbackKey: 'onInsertPart',
    label: 'Insert Part',
    eventKind: 24,
    eventArg: 'Part',
  },
  insertFromFileAction: {
    callbackKey: 'onInsertFromFile',
    label: 'Insert from File...',
    eventKind: 15,
    eventArg: 'explorer:insertFromFileAction',
  },
  exportSelectionAction: {
    callbackKey: 'onExportSelection',
    label: 'Save to File...',
    eventKind: 14,
    eventId: 0,
    eventArg: 'export_place',
  },
  saveToRobloxAction: {
    callbackKey: 'onSaveToRoblox',
    label: 'Save to Roblox...',
    requiredCapability: 'roblox-cloud-publish',
    gatedReason:
      'Cloud publishing is unavailable in the local browser runtime; use "Save to File..." to export locally.',
  },
  collapseAllAction: {
    callbackKey: 'onCollapseAll',
    label: 'Collapse All',
    eventKind: 15,
    eventArg: 'explorer:collapseAllAction',
  },
  expandAllAction: {
    callbackKey: 'onExpandAll',
    label: 'Expand All',
    eventKind: 15,
    eventArg: 'explorer:expandAllAction',
  },
  toggleObjectExplorerDockAction: {
    callbackKey: 'onToggleExplorer',
    label: 'Explorer',
    eventKind: 9,
    eventId: 20,
    eventArg: '',
  },
  togglePropertiesDockAction: {
    callbackKey: 'onToggleProperties',
    label: 'Properties',
    eventKind: 9,
    eventId: 21,
    eventArg: '',
  },
  toggleOutputWindowDockAction: {
    callbackKey: 'onToggleOutput',
    label: 'Output',
    eventKind: 9,
    eventId: 22,
    eventArg: '',
  },
  viewCommandBarAction: {
    callbackKey: 'onToggleCommandBar',
    label: 'Command Bar',
    eventKind: 9,
    eventId: 23,
    eventArg: '',
  },
  showWeldsAction: {
    callbackKey: 'onToggleShowWelds',
    label: 'Show Welds',
    eventKind: 9,
    eventId: 44,
    eventArg: '',
  },
  showConstraintDetailsAction: {
    callbackKey: 'onToggleConstraintDetails',
    label: 'Constraint Details',
    eventKind: 9,
    eventId: 45,
    eventArg: '',
  },
  toggle3DGridAction: {
    callbackKey: 'onToggle3DGrid',
    label: 'Show Grid',
    eventKind: 9,
    eventId: 46,
    eventArg: '',
  },
  snapToGridAction: {
    callbackKey: 'onToggleSnapToGrid',
    label: 'Snap to Grid',
    eventKind: 9,
    eventId: 47,
    eventArg: '',
  },
  gridSizeToTwoAction: {
    callbackKey: 'onGridSizeToTwo',
    label: '2 Studs',
    eventKind: 9,
    eventId: 48,
    eventArg: '',
  },
  gridSizeToFourAction: {
    callbackKey: 'onGridSizeToFour',
    label: '4 Studs',
    eventKind: 9,
    eventId: 49,
    eventArg: '',
  },
  gridSizeToSixteenAction: {
    callbackKey: 'onGridSizeToSixteen',
    label: '16 Studs',
    eventKind: 9,
    eventId: 50,
    eventArg: '',
  },
  toggleWireframeRenderingAction: {
    callbackKey: 'onToggleWireframe',
    label: 'Wireframe Rendering',
    eventKind: 9,
    eventId: 51,
    eventArg: '',
  },
  toggleUIVisibilityAction: {
    callbackKey: 'onToggleUIVisibility',
    label: 'Show UI',
    eventKind: 9,
    eventId: 52,
    eventArg: '',
  },
  toggleGridMaterialAction: {
    callbackKey: 'onToggleGridMaterial',
    label: 'Grid Material',
    eventKind: 9,
    eventId: 53,
    eventArg: '',
  },
  toggleBoundingBoxesAction: {
    callbackKey: 'onToggleBoundingBoxes',
    label: 'Show Bounding Boxes',
    eventKind: 9,
    eventId: 54,
    eventArg: '',
  },
  snapRotateAction: {
    callbackKey: 'onToggleSnapRotate',
    label: 'Snap Rotate',
    eventKind: 9,
    eventId: 55,
    eventArg: '',
  },
  togglePivotIndicatorAction: {
    callbackKey: 'onTogglePivotIndicator',
    label: 'Show Pivot',
    eventKind: 9,
    eventId: 77,
    eventArg: '',
  },
  resetPivotAction: {
    callbackKey: 'onResetPivot',
    label: 'Reset Pivot',
    eventKind: 9,
    eventId: 78,
    eventArg: '',
  },
  editPivotAction: {
    callbackKey: 'onToggleEditPivot',
    label: 'Edit Pivot',
    eventKind: 9,
    eventId: 83,
    eventArg: '',
  },
  resetCameraAction: {
    callbackKey: 'onResetCamera',
    label: 'Reset Camera',
    eventKind: 9,
    eventId: 76,
    eventArg: '',
  },
  unionSelectionAction: {
    callbackKey: 'onUnion',
    label: 'Union',
    eventKind: 9,
    eventId: 84,
    eventArg: '',
  },
  intersectSelectionAction: {
    callbackKey: 'onIntersect',
    label: 'Intersect',
    eventKind: 9,
    eventId: 85,
    eventArg: '',
  },
  negateSelectionAction: {
    callbackKey: 'onNegate',
    label: 'Negate',
    eventKind: 9,
    eventId: 86,
    eventArg: '',
  },
  separateSelectionAction: {
    callbackKey: 'onSeparate',
    label: 'Separate',
    eventKind: 9,
    eventId: 87,
    eventArg: '',
  },
  clearOutputAction: {
    callbackKey: 'onClearOutput',
    label: 'Clear Output',
    eventKind: 9,
    eventId: 69,
    eventArg: '',
  },
  audioToggleAction: {
    callbackKey: 'onToggleAudio',
    label: 'Mute / Unmute Audio',
    eventKind: 9,
    eventId: 81,
    eventArg: '',
  },
  viewSelectorAction: {
    callbackKey: 'onToggleViewSelector',
    label: 'Show Orientation Indicator',
    eventKind: 9,
    eventId: 82,
    eventArg: '',
  },
  toggleViewSelectorAction: {
    callbackKey: 'onToggleViewSelector',
    label: 'Show Orientation Indicator',
    eventKind: 9,
    eventId: 82,
    eventArg: '',
  },
  constraintDrawOnTopAction: {
    callbackKey: 'onToggleConstraintDrawOnTop',
    label: 'Draw On Top',
    eventKind: 9,
    eventId: 80,
    eventArg: '',
  },
  toggleGlobalWindControlDockAction: {
    callbackKey: 'onToggleGlobalWind',
    label: 'Global Wind',
    eventKind: 9,
    eventId: 97,
    eventArg: '',
  },
  luaToolboxAction: {
    callbackKey: 'onOpenToolbox',
    label: 'Toolbox',
    eventKind: 9,
    eventId: 98,
    eventArg: '',
  },
  toggleAssetManagerDockAction: {
    callbackKey: 'onOpenAssetManager',
    label: 'Asset Manager',
    eventKind: 9,
    eventId: 99,
    eventArg: '',
  },
  materialManagerAction: {
    callbackKey: 'onOpenMaterialManager',
    label: 'Material Manager',
    eventKind: 9,
    eventId: 71,
    eventArg: '',
  },
  toggleTerrainToolsDockAction: {
    callbackKey: 'onOpenTerrainTools',
    label: 'Terrain Editor',
    eventKind: 9,
    eventId: 73,
    eventArg: '',
  },
  collisionGroupsEditorAction: {
    callbackKey: 'onOpenCollisionGroups',
    label: 'Collision Groups',
    eventKind: 9,
    eventId: 66,
    eventArg: '',
  },
  alignToolAction: {
    callbackKey: 'onOpenAlignTool',
    label: 'Align Tool',
    eventKind: 9,
    eventId: 67,
    eventArg: '',
  },
  gameSettingsAction: {
    callbackKey: 'onOpenGameSettings',
    label: 'Game Settings',
    eventKind: 9,
    eventId: 62,
    eventArg: '',
  },
  managePluginsAction: {
    callbackKey: 'onOpenManagePlugins',
    label: 'Manage Plugins',
    eventKind: 9,
    eventId: 63,
    eventArg: '',
  },
  insertServiceAction: {
    callbackKey: 'onOpenInsertService',
    label: 'Insert Service',
    eventKind: 9,
    eventId: 64,
    eventArg: '',
  },
  rigBuilderAction: {
    callbackKey: 'onOpenRigBuilder',
    label: 'Rig Builder',
    eventKind: 9,
    eventId: 65,
    eventArg: '',
  },
  rotateSelectionAction: {
    callbackKey: 'onRotatePart',
    label: 'Rotate 90°',
    eventKind: 9,
    eventId: 56,
    eventArg: '',
  },
  rotateSelectionReverseAction: {
    callbackKey: 'onRotatePartReverse',
    label: 'Rotate -90°',
    eventKind: 9,
    eventId: 57,
    eventArg: '',
  },
  tiltSelectionAction: {
    callbackKey: 'onTiltPart',
    label: 'Tilt 90°',
    eventKind: 9,
    eventId: 58,
    eventArg: '',
  },
  tiltSelectionReverseAction: {
    callbackKey: 'onTiltPartReverse',
    label: 'Tilt -90°',
    eventKind: 9,
    eventId: 59,
    eventArg: '',
  },
  simulationPauseActionV2: {
    callbackKey: 'onPauseSimulation',
    label: 'Pause',
    eventKind: 9,
    eventId: 40,
    eventArg: '',
  },
  simulationPauseAllAction: {
    callbackKey: 'onPauseSimulation',
    label: 'Pause',
    eventKind: 9,
    eventId: 40,
    eventArg: '',
  },
  simulationResumeActionV2: {
    callbackKey: 'onResumeSimulation',
    label: 'Resume',
    eventKind: 9,
    eventId: 41,
    eventArg: '',
  },
  simulationResumeAllAction: {
    callbackKey: 'onResumeSimulation',
    label: 'Resume',
    eventKind: 9,
    eventId: 41,
    eventArg: '',
  },
};

function formatCapabilityGatedMessage(
  label: string,
  requiredCapability: string,
  reason: string,
): string {
  return `[CAPABILITY-GATED] ${label}: requires "${requiredCapability}" - ${reason}`;
}

export function dispatchExplorerContextMenuAction(
  actionId: string,
  ctx: ExplorerContextMenuActionContext,
): ExplorerContextMenuDispatchResult {
  const targetId = ctx.targetId ?? 0;
  const spec = Object.prototype.hasOwnProperty.call(EXPLORER_ACTION_ROUTES, actionId)
    ? EXPLORER_ACTION_ROUTES[actionId]
    : undefined;
  if (!spec) {
    const requiredCapability = 'explorer-action-handler';
    const message = formatCapabilityGatedMessage(
      actionId,
      requiredCapability,
      'No Explorer context menu route is registered for this actionId.',
    );
    ctx.onNotify?.(message);
    return {
      handled: false,
      actionId,
      route: 'capability-gated',
      requiredCapability,
      message,
    };
  }

  const callback = ctx[spec.callbackKey];
  if (typeof callback === 'function') {
    void callback(targetId);
    return {
      handled: true,
      actionId,
      route: 'callback',
    };
  }

  if (spec.eventKind !== undefined) {
    const eventId =
      spec.eventKind === 9 || spec.eventKind === 14 ? (spec.eventId ?? 0) : targetId;
    const eventArg = spec.eventArg ?? '';
    ctx.dispatchEvent(spec.eventKind, eventId, eventArg);
    return {
      handled: true,
      actionId,
      route: 'dispatch',
      eventKind: spec.eventKind,
      eventId,
      eventArg,
    };
  }

  const requiredCapability = spec.requiredCapability ?? 'external-service';
  const gatedReason = spec.gatedReason ?? 'Required runtime capability is not available.';
  const message = formatCapabilityGatedMessage(spec.label, requiredCapability, gatedReason);
  ctx.onNotify?.(message);
  return {
    handled: true,
    actionId,
    route: 'capability-gated',
    requiredCapability,
    message,
  };
}

export function buildExplorerContextMenuEntries(
  opts: ExplorerContextMenuActionContext,
): ExplorerContextMenuEntry[] {
  return EXPLORER_RIGHT_CLICK_MENU.map((item) => {
    if (item.separator || !item.actionId) {
      return {
        ...item,
        route: 'separator',
      };
    }

    const actionId = item.actionId;
    const spec = Object.prototype.hasOwnProperty.call(EXPLORER_ACTION_ROUTES, actionId)
    ? EXPLORER_ACTION_ROUTES[actionId]
    : undefined;
    const hasCallback = Boolean(spec && typeof opts[spec.callbackKey] === 'function');
    const route: ExplorerContextMenuActionRouteKind = hasCallback
      ? 'callback'
      : spec?.eventKind !== undefined
        ? 'dispatch'
        : 'capability-gated';

    return {
      ...item,
      route,
      ...(route === 'capability-gated' && spec?.requiredCapability
        ? { requiredCapability: spec.requiredCapability }
        : {}),
      ...(route === 'capability-gated' && spec?.gatedReason
        ? { gatedReason: spec.gatedReason }
        : {}),
      onSelect: () => dispatchExplorerContextMenuAction(actionId, opts),
    };
  });
}

export interface StudioNativeInputOpts {
  shellEl: HTMLElement;
  viewportEl: HTMLElement;
  canvasEl: HTMLCanvasElement;
  explorerEl?: HTMLElement | null;
  dispatchEvent: (kind: number, id?: number, arg?: string) => void;
  cameraOrbit: (dyaw: number, dpitch: number) => void;
  cameraMove: (fwd: number, right: number, up: number) => void;
  cameraZoom: (delta: number) => void;
  openRbxlBytes: (bytes: Uint8Array, name: string) => void;
  getRbxlBytes?: () => Uint8Array | null;
  getPlaceName?: () => string;
  getSelectedId?: () => number;
  isDirty?: () => boolean;
  hasActivePopup?: () => boolean;
  isRunning?: () => boolean;
  isPlayIframeActive?: () => boolean;
  onStartPlay?: () => void;
  onStopPlay?: () => void;
  onFocusCamera?: () => void;
  onFocusScene?: () => void;
  onDeleteLine?: () => void;
  onRenameSymbol?: () => void;
  onGoToSymbol?: () => void;
  onJoinLines?: () => void;
  onBlockComment?: () => void;
  onFindAllInScripts?: () => void;
  onRotatePart?: (degrees: number) => void;
  onTiltPart?: (degrees: number) => void;
  onToggleRibbon?: () => void;
  onSortLines?: () => void;
  onInsertLineBelow?: () => void;
  onInsertLineAbove?: () => void;
  onFlySpeedChange?: (speed: number) => void;
  onCloseDocTab?: (target: 'place' | number) => void;
  onNotify?: (msg: string) => void;
}

export interface StudioNativeInputHandle {
  openFile: () => Promise<void>;
  saveFile: (saveAs?: boolean) => Promise<void>;
  copySelection: () => Promise<void>;
  cutSelection: () => Promise<void>;
  pasteSelection: () => Promise<void>;
  getFlySpeed: () => number;
  setFlySpeed: (speed: number) => void;
  destroy: () => void;
}

type FilePickerWindow = Window & {
  showOpenFilePicker?: (opts?: Record<string, unknown>) => Promise<FileSystemFileHandle[]>;
  showSaveFilePicker?: (opts?: Record<string, unknown>) => Promise<FileSystemFileHandle>;
};

const PLACE_FILE_RE = /\.(rbxl|rbxlx|rbxm|rbxmx)$/i;

function asElement(target: EventTarget | null): HTMLElement | null {
  if (!target || typeof target !== 'object') return null;
  if ('nodeType' in target && (target as Node).nodeType === 3) {
    return ((target as Node).parentElement as HTMLElement | null) ?? null;
  }
  return typeof (target as Partial<HTMLElement>).closest === 'function'
    ? (target as HTMLElement)
    : null;
}

function isEditableTarget(target: EventTarget | null): boolean {
  const el = asElement(target);
  if (!el) return false;
  const tag = typeof el.tagName === 'string' ? el.tagName.toUpperCase() : '';
  if (tag === 'INPUT') {
    const itype = (el as HTMLInputElement).type?.toLowerCase() || 'text';
    if (
      itype === 'checkbox' ||
      itype === 'radio' ||
      itype === 'button' ||
      itype === 'submit' ||
      itype === 'reset' ||
      itype === 'range' ||
      itype === 'color'
    ) {
      return false;
    }
    return true;
  }
  if (tag === 'TEXTAREA' || tag === 'SELECT') return true;
  if (typeof el.getAttribute === 'function' && el.getAttribute('role') === 'textbox') return true;
  return Boolean(el.isContentEditable);
}

function sanitizeFileName(raw: string): string {
  const cleaned = raw.trim().replace(/[^a-zA-Z0-9._-]+/g, '_').replace(/^[._]+/, '');
  if (!cleaned) return 'place.rbxl';
  if (PLACE_FILE_RE.test(cleaned)) {
    const stem = cleaned.replace(PLACE_FILE_RE, '').replace(/^[._]+/, '');
    return stem ? cleaned : `place${cleaned}`;
  }
  return `${cleaned}.rbxl`;
}

export function installStudioNativeInput(opts: StudioNativeInputOpts): StudioNativeInputHandle {
  const {
    shellEl,
    viewportEl,
    canvasEl,
    explorerEl,
    dispatchEvent,
    cameraOrbit,
    cameraMove,
    cameraZoom,
    openRbxlBytes,
  } = opts;

  const doc = shellEl.ownerDocument || document;
  const win = (doc.defaultView || window) as FilePickerWindow;
  const raf = (cb: FrameRequestCallback): number =>
    typeof win.requestAnimationFrame === 'function'
      ? win.requestAnimationFrame(cb)
      : requestAnimationFrame(cb);
  const caf = (id: number): void => {
    if (typeof win.cancelAnimationFrame === 'function') win.cancelAnimationFrame(id);
    else cancelAnimationFrame(id);
  };

  let saveHandle: FileSystemFileHandle | null = null;
  let rightDown = false;
  let rightDownX = 0;
  let rightDownY = 0;
  let rightDragged = false;
  let lastRightDragEndMs = 0;
  let middleDown = false;
  let orbitPointerId: number | null = null;
  let pointerLockedByDrag = false;
  let shiftHeld = false;
  let isComposing = false;

  const releaseOrbitCapture = (): void => {
    if (orbitPointerId !== null) {
      try { canvasEl.releasePointerCapture(orbitPointerId); } catch {}
      orbitPointerId = null;
    }
    if (doc.pointerLockElement === canvasEl && typeof doc.exitPointerLock === 'function') {
      try { doc.exitPointerLock(); } catch {}
    }
    pointerLockedByDrag = false;
  };
  const clearAllTouches = (): void => {
    for (const pid of activeTouches.keys()) {
      try { canvasEl.releasePointerCapture(pid); } catch {}
    }
    activeTouches.clear();
    lastPinchDist = 0;
    lastTouchMid = null;
  };
  let lastX = 0;
  let lastY = 0;
  let canvasFocused = false;
  let flyRaf = 0;
  let lastFlyTs = 0;
  let flySpeed = 28;
  let gamepadRaf = 0;
  let lastGamepadTs = 0;
  let connectedGamepads = 0;
  const activeTouches = new Map<number, { x: number; y: number }>();
  let lastPinchDist = 0;
  let lastTouchMid: { x: number; y: number } | null = null;
  const heldKeys = new Set<string>();
  const ac = new AbortController();
  const sig = ac.signal;

  const resetPointerAndKeys = (): void => {
    rightDown = false;
    middleDown = false;
    isComposing = false;
    clearAllTouches();
    releaseOrbitCapture();
    shiftHeld = false;
    heldKeys.clear();
  };

  const notify = (msg: string) => opts.onNotify?.(msg);
  const isPlayActive = (): boolean =>
    opts.isPlayIframeActive
      ? Boolean(opts.isPlayIframeActive())
      : Boolean(doc.getElementById('st-play-iframe'));
  const isViewportVisible = (): boolean => {
    if (isPlayActive()) return false;
    const rect = canvasEl.getBoundingClientRect();
    return rect.width > 0 && rect.height > 0;
  };

  async function readAndLoadFile(file: File): Promise<void> {
    try {
      const buf = await file.arrayBuffer();
      openRbxlBytes(new Uint8Array(buf), file.name);
      notify(`Opened ${file.name} (${buf.byteLength} bytes)`);
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      notify(`Failed to read ${file.name}: ${msg}`);
    }
  }

  async function openFile(): Promise<void> {
    if (typeof win.showOpenFilePicker === 'function') {
      try {
        const handles = await win.showOpenFilePicker({
          multiple: false,
          types: [
            {
              description: 'Roblox Place / Model',
              accept: {
                'application/octet-stream': ['.rbxl', '.rbxm'],
                'application/xml': ['.rbxlx', '.rbxmx'],
              },
            },
          ],
        });
        const handle = handles[0];
        if (!handle) return;
        const file = await handle.getFile();
        saveHandle = /\.rbxl$/i.test(file.name) ? handle : null;
        await readAndLoadFile(file);
        return;
      } catch (err) {
        if ((err as { name?: string })?.name === 'AbortError') return;
      }
    }

    const input = doc.createElement('input');
    input.type = 'file';
    input.accept = '.rbxl,.rbxlx,.rbxm,.rbxmx';
    input.style.display = 'none';
    const cleanup = () => input.remove();
    input.addEventListener('change', () => {
      const file = input.files?.[0];
      if (file) {
        void readAndLoadFile(file);
      }
      cleanup();
    });
    input.addEventListener('cancel', cleanup);
    doc.body.append(input);
    input.click();
  }

  async function saveFile(saveAs = false): Promise<void> {
    const bytes = opts.getRbxlBytes?.() || null;
    if (!bytes || bytes.byteLength === 0) {
      dispatchEvent(26, 0, 'save');
      notify('Saved place state.');
      return;
    }

    const suggestedName = sanitizeFileName(opts.getPlaceName?.() || 'place.rbxl');
    const copy = new Uint8Array(bytes.byteLength);
    copy.set(bytes);
    const mimeType = /\.rbxlx$/i.test(suggestedName)
      ? 'application/xml'
      : 'application/octet-stream';
    const blob = new Blob([copy.buffer], { type: mimeType });

    if (saveAs || !saveHandle) {
      if (typeof win.showSaveFilePicker === 'function') {
        try {
          saveHandle = await win.showSaveFilePicker({
            suggestedName,
            types: [
              {
                description: 'Roblox Place',
                accept: {
                  'application/octet-stream': ['.rbxl'],
                  'application/xml': ['.rbxlx'],
                },
              },
            ],
          });
        } catch (err) {
          if ((err as { name?: string })?.name === 'AbortError') return;
          saveHandle = null;
        }
      }
    }

    if (saveHandle) {
      try {
        const writable = await saveHandle.createWritable();
        await writable.write(blob);
        await writable.close();
        const savedName = saveHandle.name || suggestedName;
        dispatchEvent(26, 0, `save:${savedName}`);
        notify(`Saved ${savedName}`);
        return;
      } catch {
        // Fall through to download fallback
      }
    }

    const url = URL.createObjectURL(blob);
    const a = doc.createElement('a');
    a.href = url;
    a.download = suggestedName;
    a.style.display = 'none';
    doc.body.append(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    dispatchEvent(26, 0, `download:${suggestedName}`);
    notify(`Downloaded ${suggestedName}`);
  }

  async function copySelection(): Promise<void> {
    const id = opts.getSelectedId?.() || 0;
    dispatchEvent(9, 1, '');
    if (id <= 0) return;
    try {
      await navigator.clipboard?.writeText(`roblox-studio-instance:${id}`);
    } catch {
      // Clipboard permission may be unavailable; WASM verb already ran.
    }
  }

  async function cutSelection(): Promise<void> {
    const id = opts.getSelectedId?.() || 0;
    dispatchEvent(9, 2, '');
    if (id <= 0) return;
    try {
      await navigator.clipboard?.writeText(`roblox-studio-cut:${id}`);
    } catch {
      // Clipboard permission may be unavailable; WASM verb already ran.
    }
  }

  async function pasteSelection(): Promise<void> {
    dispatchEvent(9, 30, '');
  }

  // ---- Drag & drop external OS .rbxl / .rbxlx / .rbxm files onto viewport ----
  const isExternalFileDrag = (dt: DataTransfer | null): boolean => {
    if (!dt || !dt.types) return false;
    const types = Array.from(dt.types);
    if (types.includes('application/x-roblox-toolbox')) return false;
    return types.includes('Files');
  };
  viewportEl.addEventListener(
    'dragenter',
    (ev) => {
      if (isPlayActive() || !isExternalFileDrag(ev.dataTransfer)) return;
      ev.preventDefault();
    },
    { signal: sig },
  );
  viewportEl.addEventListener(
    'dragover',
    (ev) => {
      if (isPlayActive() || !isExternalFileDrag(ev.dataTransfer)) return;
      ev.preventDefault();
      if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'copy';
    },
    { signal: sig },
  );
  viewportEl.addEventListener(
    'drop',
    (ev) => {
      if (isPlayActive() || !isExternalFileDrag(ev.dataTransfer)) return;
      ev.preventDefault();
      const files = ev.dataTransfer?.files ? Array.from(ev.dataTransfer.files) : [];
      if (files.length === 0) return;
      const supported = files.find((f) => PLACE_FILE_RE.test(f.name));
      if (!supported) {
        notify(`Unsupported file: ${files[0].name}`);
        return;
      }
      void readAndLoadFile(supported);
    },
    { signal: sig },
  );

  // ---- Middle-click on document tabs closes tab (Studio 0.751 parity) ----
  shellEl.addEventListener(
    'mousedown',
    (ev) => {
      if (ev.button !== 1) return;
      const targetEl = asElement(ev.target);
      if (targetEl?.closest('.st-doctab')) {
        ev.preventDefault();
      }
    },
    { signal: sig },
  );

  shellEl.addEventListener(
    'auxclick',
    (ev) => {
      if (ev.button !== 1 || ev.defaultPrevented) return;
      const targetEl = asElement(ev.target);
      const tabEl = targetEl?.closest('.st-doctab') as HTMLElement | null;
      if (!tabEl) return;
      ev.preventDefault();
      ev.stopPropagation();

      const scriptIdRaw = tabEl.dataset.scriptTabId;
      if (scriptIdRaw) {
        const scriptId = Number(scriptIdRaw);
        if (opts.onCloseDocTab && Number.isFinite(scriptId) && scriptId > 0) {
          opts.onCloseDocTab(scriptId);
        } else {
          const closeBtn = tabEl.querySelector('.st-doctab-close') as HTMLButtonElement | null;
          closeBtn?.click();
        }
        return;
      }

      if (tabEl.dataset.doctab === 'place') {
        if (opts.onCloseDocTab) {
          opts.onCloseDocTab('place');
        } else {
          const closeBtn = tabEl.querySelector('#st-doctab-close, .st-doctab-close') as HTMLButtonElement | null;
          if (closeBtn) closeBtn.click();
          else dispatchEvent(7, 0, '');
        }
      }
    },
    { signal: sig },
  );

  // ---- Suppress native browser context menu across entire Studio shell ----
  shellEl.addEventListener(
    'contextmenu',
    (ev) => {
      ev.preventDefault();
      if (Date.now() - lastRightDragEndMs < 250) {
        return;
      }
      const targetEl = asElement(ev.target);
      const inExplorer = Boolean(
        explorerEl && targetEl && (targetEl === explorerEl || explorerEl.contains(targetEl)),
      );
      const inViewport = Boolean(targetEl && (targetEl === viewportEl || viewportEl.contains(targetEl)));

      if (inViewport && isPlayActive()) {
        return;
      }

      if (inExplorer) {
        const row = targetEl?.closest('[data-explorer-id], [data-exp-id], [data-id]') as HTMLElement | null;
        const idRaw =
          row?.getAttribute('data-explorer-id') ||
          row?.getAttribute('data-exp-id') ||
          row?.getAttribute('data-id');
        const targetId = idRaw ? Number(idRaw) || 0 : opts.getSelectedId?.() || 0;
        if (targetId > 0) dispatchEvent(10, targetId, '');
        dispatchEvent(15, targetId, `explorer:${Math.round(ev.clientX)},${Math.round(ev.clientY)}`);
        return;
      }

      if (inViewport) {
        // studio-webgl-viewport.ts is the single owner of viewport right-click menu opening.
        return;
      }
    },
    { signal: sig },
  );

  // ---- Viewport camera controls (right-drag orbit, middle-drag pan, wheel zoom) ----
  canvasEl.tabIndex = canvasEl.tabIndex >= 0 ? canvasEl.tabIndex : 0;
  canvasEl.addEventListener('focus', () => { canvasFocused = true; }, { signal: sig });
  canvasEl.addEventListener('blur', () => {
    canvasFocused = false;
    shiftHeld = false;
    heldKeys.clear();
  }, { signal: sig });

  win.addEventListener('blur', resetPointerAndKeys, { signal: sig });
  win.addEventListener('pagehide', resetPointerAndKeys, { signal: sig });
  doc.addEventListener(
    'visibilitychange',
    () => {
      if (doc.hidden) resetPointerAndKeys();
    },
    { signal: sig },
  );
  doc.addEventListener(
    'compositionstart',
    () => {
      isComposing = true;
      heldKeys.clear();
    },
    { signal: sig },
  );
  doc.addEventListener(
    'compositionend',
    () => {
      isComposing = false;
    },
    { signal: sig },
  );
  doc.addEventListener(
    'pointerlockchange',
    () => {
      if (doc.pointerLockElement === canvasEl) {
        pointerLockedByDrag = rightDown || middleDown;
      } else if (pointerLockedByDrag) {
        if (rightDragged) lastRightDragEndMs = Date.now();
        rightDown = false;
        middleDown = false;
        pointerLockedByDrag = false;
        releaseOrbitCapture();
      }
    },
    { signal: sig },
  );
  doc.addEventListener(
    'pointerlockerror',
    () => {
      if (pointerLockedByDrag) {
        rightDown = false;
        middleDown = false;
        pointerLockedByDrag = false;
        releaseOrbitCapture();
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'pointerdown',
    (ev) => {
      if (isPlayActive()) return;
      if (ev.pointerType === 'touch') {
        activeTouches.set(ev.pointerId, { x: ev.clientX, y: ev.clientY });
        try { canvasEl.setPointerCapture(ev.pointerId); } catch {}
        if (activeTouches.size === 2) {
          const pts = Array.from(activeTouches.values());
          lastPinchDist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y);
          lastTouchMid = { x: (pts[0].x + pts[1].x) * 0.5, y: (pts[0].y + pts[1].y) * 0.5 };
        } else {
          lastPinchDist = 0;
          lastTouchMid = null;
        }
        return;
      }
      if (ev.button === 1 || ev.button === 2) {
        if (orbitPointerId !== null && orbitPointerId !== ev.pointerId) {
          try { canvasEl.releasePointerCapture(orbitPointerId); } catch {}
        }
        orbitPointerId = ev.pointerId;
        try { canvasEl.setPointerCapture(ev.pointerId); } catch {}
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'pointermove',
    (ev) => {
      if (ev.pointerType !== 'touch' || !activeTouches.has(ev.pointerId)) return;
      if (isPlayActive()) {
        activeTouches.clear();
        lastPinchDist = 0;
        lastTouchMid = null;
        return;
      }
      activeTouches.set(ev.pointerId, { x: ev.clientX, y: ev.clientY });
      if (activeTouches.size === 2) {
        ev.preventDefault();
        const pts = Array.from(activeTouches.values());
        const dist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y);
        const mid = { x: (pts[0].x + pts[1].x) * 0.5, y: (pts[0].y + pts[1].y) * 0.5 };
        if (lastPinchDist > 0) {
          const dDist = dist - lastPinchDist;
          if (Math.abs(dDist) > 0.5) {
            cameraZoom(-dDist * 0.08);
          }
        }
        if (lastTouchMid) {
          const mdx = mid.x - lastTouchMid.x;
          const mdy = mid.y - lastTouchMid.y;
          if (mdx !== 0 || mdy !== 0) {
            cameraMove(0, -mdx * 0.12, mdy * 0.12);
          }
        }
        lastPinchDist = dist;
        lastTouchMid = mid;
      }
    },
    { signal: sig },
  );

  const endTouchPointer = (pointerId: number): void => {
    if (!activeTouches.delete(pointerId)) return;
    try { canvasEl.releasePointerCapture(pointerId); } catch {}
    if (activeTouches.size === 2) {
      const pts = Array.from(activeTouches.values());
      lastPinchDist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y);
      lastTouchMid = { x: (pts[0].x + pts[1].x) * 0.5, y: (pts[0].y + pts[1].y) * 0.5 };
    } else {
      lastPinchDist = 0;
      lastTouchMid = null;
    }
  };

  canvasEl.addEventListener(
    'pointerup',
    (ev) => {
      if (ev.pointerType === 'touch') {
        endTouchPointer(ev.pointerId);
        return;
      }
      if (orbitPointerId !== null && ev.pointerId === orbitPointerId) {
        releaseOrbitCapture();
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'pointercancel',
    (ev) => {
      if (ev.pointerType === 'touch') {
        endTouchPointer(ev.pointerId);
        return;
      }
      rightDown = false;
      middleDown = false;
      releaseOrbitCapture();
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'lostpointercapture',
    (ev) => {
      if (activeTouches.has(ev.pointerId)) {
        activeTouches.delete(ev.pointerId);
        if (activeTouches.size === 2) {
          const pts = Array.from(activeTouches.values());
          lastPinchDist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y);
          lastTouchMid = { x: (pts[0].x + pts[1].x) * 0.5, y: (pts[0].y + pts[1].y) * 0.5 };
        } else {
          lastPinchDist = 0;
          lastTouchMid = null;
        }
      }
      if (orbitPointerId !== null && ev.pointerId === orbitPointerId) {
        orbitPointerId = null;
        if (rightDragged) lastRightDragEndMs = Date.now();
        rightDown = false;
        middleDown = false;
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'mousedown',
    (ev) => {
      if (isPlayActive()) return;
      lastX = ev.clientX;
      lastY = ev.clientY;
      if (ev.button === 0) {
        canvasFocused = true;
        if (doc.activeElement !== canvasEl) {
          canvasEl.focus({ preventScroll: true });
        }
      } else if (ev.button === 2) {
        ev.preventDefault();
        rightDown = true;
        rightDownX = ev.clientX;
        rightDownY = ev.clientY;
        rightDragged = false;
        canvasFocused = true;
        if (doc.activeElement !== canvasEl) {
          canvasEl.focus({ preventScroll: true });
        }
      } else if (ev.button === 1) {
        ev.preventDefault();
        middleDown = true;
        canvasFocused = true;
        if (doc.activeElement !== canvasEl) {
          canvasEl.focus({ preventScroll: true });
        }
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'auxclick',
    (ev) => {
      if (isPlayActive()) return;
      if (ev.button === 1) {
        ev.preventDefault();
      }
    },
    { signal: sig },
  );

  win.addEventListener(
    'mousemove',
    (ev) => {
      if (isPlayActive()) {
        rightDown = false;
        middleDown = false;
        releaseOrbitCapture();
        return;
      }
      if (!rightDown && !middleDown) return;
      // Release stale drag state if the button was released outside the window.
      if (rightDown && (ev.buttons & 2) === 0) {
        if (rightDragged) lastRightDragEndMs = Date.now();
        rightDown = false;
        if (!middleDown) releaseOrbitCapture();
      }
      if (middleDown && (ev.buttons & 4) === 0) {
        middleDown = false;
        if (!rightDown) releaseOrbitCapture();
      }
      if (!rightDown && !middleDown) return;
      ev.preventDefault();
      const isPointerLocked = doc.pointerLockElement === canvasEl;
      const dx = isPointerLocked ? (ev.movementX || 0) : (ev.clientX - lastX);
      const dy = isPointerLocked ? (ev.movementY || 0) : (ev.clientY - lastY);
      lastX = ev.clientX;
      lastY = ev.clientY;
      if (rightDown) {
        if (
          !rightDragged &&
          (isPointerLocked
            ? Math.hypot(dx, dy) >= 2
            : Math.hypot(ev.clientX - rightDownX, ev.clientY - rightDownY) >= 6)
        ) {
          rightDragged = true;
        }
        cameraOrbit(-dx * 0.008, dy * 0.008);
      } else if (middleDown) {
        const panScale = ev.shiftKey ? 0.03 : 0.12;
        cameraMove(0, -dx * panScale, dy * panScale);
      }
    },
    { signal: sig },
  );

  win.addEventListener(
    'mouseup',
    (ev) => {
      if (isPlayActive()) {
        rightDown = false;
        middleDown = false;
        releaseOrbitCapture();
        return;
      }
      if (ev.button === 2) {
        if (rightDragged) {
          lastRightDragEndMs = Date.now();
        }
        rightDown = false;
        if (!middleDown) releaseOrbitCapture();
      }
      if (ev.button === 1) {
        middleDown = false;
        if (!rightDown) releaseOrbitCapture();
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'wheel',
    (ev) => {
      if (isPlayActive()) return;
      ev.preventDefault();
      if (ev.deltaY === 0) return;
      if (rightDown) {
        // Roblox Studio parity: scrolling while holding RMB adjusts camera fly speed.
        const factor = ev.deltaY < 0 ? 1.15 : 1 / 1.15;
        const nextSpeed = Math.max(4, Math.min(160, flySpeed * factor));
        if (nextSpeed !== flySpeed) {
          flySpeed = nextSpeed;
          opts.onFlySpeedChange?.(flySpeed);
        }
        return;
      }
      const modeScale = ev.deltaMode === 1 ? 16 : ev.deltaMode === 2 ? 120 : 1;
      const precision = ev.shiftKey ? 0.25 : 1;
      cameraZoom(ev.deltaY * modeScale * 0.05 * precision);
    },
    { passive: false, signal: sig },
  );

  const isViewportCameraTarget = (target: EventTarget | null, isArrowKey: boolean): boolean => {
    if (rightDown) return true;
    const isBlockedNode = (node: EventTarget | null): boolean => {
      const el = asElement(node);
      if (!el) return false;
      if (explorerEl && explorerEl.contains(el)) return true;
      if (el.closest('[role="tree"], [role="menu"], [role="listbox"], [role="dialog"]')) {
        return true;
      }
      if (isArrowKey && el.closest('[role="tablist"], [role="toolbar"]')) {
        return true;
      }
      return false;
    };
    if (isBlockedNode(target) || isBlockedNode(doc.activeElement)) return false;
    if (!isArrowKey) return true;
    const ae = doc.activeElement;
    return (
      canvasFocused ||
      ae === canvasEl ||
      (ae !== null && viewportEl.contains(ae)) ||
      ae === null ||
      ae === doc.body ||
      ae === doc.documentElement
    );
  };

  // ---- Smooth WASD + Q/E + Arrow camera fly loop ----
  function stepFly(ts: number): void {
    if (isPlayActive() || opts.hasActivePopup?.()) {
      heldKeys.clear();
      flyRaf = 0;
      lastFlyTs = 0;
      return;
    }
    if (!lastFlyTs) lastFlyTs = ts;
    const dt = Math.min(0.05, Math.max(0, (ts - lastFlyTs) / 1000));
    lastFlyTs = ts;

    if (isViewportVisible() && heldKeys.size > 0) {
      // Roblox Studio precision fly: Shift slows camera movement to 0.25x.
      const precision = shiftHeld ? 0.25 : 1;
      const speed = flySpeed * precision * dt;
      let fwd = 0;
      let right = 0;
      let up = 0;
      let yaw = 0;
      if (heldKeys.has('w') || heldKeys.has('arrowup')) fwd += speed;
      if (heldKeys.has('s') || heldKeys.has('arrowdown')) fwd -= speed;
      if (heldKeys.has('d')) right += speed;
      if (heldKeys.has('a')) right -= speed;
      if (heldKeys.has('e')) up += speed;
      if (heldKeys.has('q')) up -= speed;
      if (heldKeys.has('arrowleft')) yaw += 2.2 * precision * dt;
      if (heldKeys.has('arrowright')) yaw -= 2.2 * precision * dt;
      if (fwd !== 0 || right !== 0 || up !== 0) {
        cameraMove(fwd, right, up);
      }
      if (yaw !== 0) {
        cameraOrbit(yaw, 0);
      }
      flyRaf = raf(stepFly);
    } else {
      flyRaf = 0;
      lastFlyTs = 0;
    }
  }

  function ensureFlyLoop(): void {
    if (!flyRaf) {
      lastFlyTs = 0;
      flyRaf = raf(stepFly);
    }
  }

  // ---- Optional Gamepad camera navigation (only polls while connected) ----
  const applyStickDeadzone = (x: number, y: number, dz = 0.15): [number, number] => {
    const mag = Math.hypot(x, y);
    if (!Number.isFinite(mag) || mag < dz) return [0, 0];
    const scaled = Math.min(1, (mag - dz) / (1 - dz));
    return [(x / mag) * scaled, (y / mag) * scaled];
  };
  const applyTriggerDeadzone = (v: number, dz = 0.05): number => {
    if (!Number.isFinite(v) || v < dz) return 0;
    return Math.min(1, (v - dz) / (1 - dz));
  };

  function stepGamepad(ts: number): void {
    if (connectedGamepads <= 0) {
      gamepadRaf = 0;
      lastGamepadTs = 0;
      return;
    }
    if (!lastGamepadTs) lastGamepadTs = ts;
    const dt = Math.min(0.05, Math.max(0, (ts - lastGamepadTs) / 1000));
    lastGamepadTs = ts;

    const getGamepads = (win.navigator ?? navigator)?.getGamepads;
    if (
      typeof getGamepads === 'function' &&
      !doc.hidden &&
      !isPlayActive() &&
      isViewportVisible() &&
      !opts.hasActivePopup?.()
    ) {
      const pads = getGamepads.call(win.navigator ?? navigator) || [];
      let liveCount = 0;
      let handledPad = false;
      for (let i = 0; i < pads.length; i++) {
        const gp = pads[i];
        if (!gp || !gp.connected) continue;
        liveCount++;
        if (handledPad) continue;
        handledPad = true;
        const [lx, ly] = applyStickDeadzone(gp.axes[0] || 0, gp.axes[1] || 0);
        const [rx, ry] = applyStickDeadzone(gp.axes[2] || 0, gp.axes[3] || 0);
        const l2 = applyTriggerDeadzone(gp.buttons[6]?.value || 0);
        const r2 = applyTriggerDeadzone(gp.buttons[7]?.value || 0);
        const precision = gp.buttons[4]?.pressed ? 0.25 : 1;
        const moveScale = flySpeed * precision * dt;
        const fwd = -ly * moveScale;
        const right = lx * moveScale;
        const up = (r2 - l2) * moveScale;
        if (fwd !== 0 || right !== 0 || up !== 0) {
          cameraMove(fwd, right, up);
        }
        if (rx !== 0 || ry !== 0) {
          cameraOrbit(-rx * 2.4 * precision * dt, ry * 1.8 * precision * dt);
        }
      }
      connectedGamepads = liveCount;
      if (liveCount === 0) {
        gamepadRaf = 0;
        lastGamepadTs = 0;
        return;
      }
    }
    gamepadRaf = raf(stepGamepad);
  }

  win.addEventListener(
    'gamepadconnected',
    () => {
      connectedGamepads++;
      if (!gamepadRaf) {
        lastGamepadTs = 0;
        gamepadRaf = raf(stepGamepad);
      }
    },
    { signal: sig },
  );
  win.addEventListener(
    'gamepaddisconnected',
    () => {
      connectedGamepads = Math.max(0, connectedGamepads - 1);
      if (connectedGamepads === 0 && gamepadRaf) {
        caf(gamepadRaf);
        gamepadRaf = 0;
        lastGamepadTs = 0;
      }
    },
    { signal: sig },
  );

  // ---- Global keyboard shortcuts ----
  win.addEventListener(
    'keydown',
    (ev) => {
      if (isPlayActive()) return;

      // Isolate IME composition and dead keys so CJK/accented input never
      // triggers Studio shortcuts, deletes instances, or flies the camera.
      if (
        isComposing ||
        ev.isComposing ||
        ev.keyCode === 229 ||
        ev.key === 'Process' ||
        ev.key === 'Dead'
      ) {
        return;
      }

      shiftHeld = ev.shiftKey;
      if (ev.key === 'Shift') {
        return;
      }

      if (ev.key === 'Escape') {
        heldKeys.clear();
        if (ev.defaultPrevented) return;
        dispatchEvent(14, 0, '');
        dispatchEvent(15, 0, '');
        dispatchEvent(1, 0, '0');
        dispatchEvent(2, 0, '0');
        return;
      }

      const inInput = isEditableTarget(ev.target);
      const ctrl = ev.ctrlKey || ev.metaKey;
      const k = typeof ev.key === 'string' ? ev.key.toLowerCase() : '';
      const code = typeof ev.code === 'string' ? ev.code : '';
      // Physical letter fallback for Alt-modified chords (e.g. Shift+Alt+A on macOS
      // produces ev.key === 'Å' while ev.code === 'KeyA').
      const letterKey =
        /^[a-z]$/.test(k)
          ? k
          : code.startsWith('Key') && code.length === 4
            ? code.charAt(3).toLowerCase()
            : k;

      // studio-wasm-ui.ts listens on document (before window). Respect
      // ev.defaultPrevented so shortcuts handled there never double-fire here.
      if (ev.defaultPrevented) {
        if (ctrl || ev.altKey) heldKeys.clear();
        return;
      }

      if (ctrl) {
        heldKeys.clear();
        if (k === 'f1' && !ev.shiftKey && !ev.altKey && opts.onToggleRibbon) {
          ev.preventDefault();
          opts.onToggleRibbon();
          return;
        }
        if (ev.key === 'Enter' && !ev.altKey) {
          if (ev.shiftKey && opts.onInsertLineAbove) {
            ev.preventDefault();
            opts.onInsertLineAbove();
            return;
          }
          if (!ev.shiftKey && opts.onInsertLineBelow) {
            ev.preventDefault();
            opts.onInsertLineBelow();
            return;
          }
        }
        if (letterKey === 's' && !ev.altKey) {
          ev.preventDefault();
          void saveFile(ev.shiftKey);
          return;
        }
        if (letterKey === 'o' && !ev.shiftKey && !ev.altKey) {
          ev.preventDefault();
          void openFile();
          return;
        }
        if (letterKey === 'o' && ev.shiftKey && !ev.altKey && opts.onGoToSymbol) {
          ev.preventDefault();
          opts.onGoToSymbol();
          return;
        }
        if (letterKey === 'j' && !ev.shiftKey && !ev.altKey && opts.onJoinLines) {
          ev.preventDefault();
          opts.onJoinLines();
          return;
        }
        if (letterKey === 'f' && ev.shiftKey && !ev.altKey && opts.onFindAllInScripts) {
          ev.preventDefault();
          opts.onFindAllInScripts();
          return;
        }
        if (letterKey === 'n' && !ev.shiftKey && !ev.altKey) {
          ev.preventDefault();
          dispatchEvent(7, 0, '');
          return;
        }
        if (letterKey === 'w' && !ev.shiftKey && !ev.altKey) {
          ev.preventDefault();
          if (opts.onCloseDocTab) {
            opts.onCloseDocTab('place');
          } else {
            dispatchEvent(7, 0, '');
          }
          return;
        }
        if (letterKey === 'i' && !ev.shiftKey && !ev.altKey && !inInput) {
          ev.preventDefault();
          dispatchEvent(14, 0, 'insert_object');
          return;
        }
        if (letterKey === 'k' && ev.shiftKey && !ev.altKey && opts.onDeleteLine) {
          ev.preventDefault();
          opts.onDeleteLine();
          return;
        }
        if (!inInput && !opts.hasActivePopup?.()) {
          if (letterKey === 'w' && ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 51, '');
            return;
          }
          if (letterKey === 'r' && !ev.altKey) {
            ev.preventDefault();
            if (opts.onRotatePart) {
              opts.onRotatePart(ev.shiftKey ? -90 : 90);
            } else {
              dispatchEvent(9, ev.shiftKey ? 57 : 56, '');
            }
            return;
          }
          if (letterKey === 't' && !ev.altKey) {
            ev.preventDefault();
            if (opts.onTiltPart) {
              opts.onTiltPart(ev.shiftKey ? -90 : 90);
            } else {
              dispatchEvent(9, ev.shiftKey ? 59 : 58, '');
            }
            return;
          }
          if (letterKey === 'v' && ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 31, '');
            return;
          }
          if (letterKey === 'v' && ev.altKey && !ev.shiftKey) {
            ev.preventDefault();
            dispatchEvent(9, 37, '');
            return;
          }
          if (letterKey === 'v' && ev.altKey && ev.shiftKey) {
            ev.preventDefault();
            dispatchEvent(9, 38, '');
            return;
          }
          if (letterKey === 'g' && !ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 5, '');
            return;
          }
          if (letterKey === 'g' && ev.shiftKey && ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 84, '');
            return;
          }
          if (letterKey === 'g' && (ev.shiftKey || ev.altKey)) {
            ev.preventDefault();
            dispatchEvent(9, 32, '');
            return;
          }
          if (letterKey === 'u' && !ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 6, '');
            return;
          }
          if (letterKey === 'u' && ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 87, '');
            return;
          }
          if (letterKey === 'n' && ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 86, '');
            return;
          }
          if (letterKey === 'a' && !ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 36, '');
            return;
          }
          if (letterKey === 'a' && ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 43, '');
            return;
          }
          if (!ev.shiftKey && !ev.altKey) {
            const digitMatch = /^Digit([1-5])$/.exec(code);
            const toolNum = digitMatch
              ? Number(digitMatch[1])
              : /^[1-5]$/.test(k)
                ? Number(k)
                : 0;
            if (toolNum >= 1 && toolNum <= 5) {
              ev.preventDefault();
              dispatchEvent(25, toolNum - 1, '');
              return;
            }
          }
        }
        // Undo/Redo (Ctrl+Z/Y/Shift+Z), Duplicate (Ctrl+D), and Clipboard
        // (Ctrl+C/X/V) are handled once by studio-wasm-ui.ts so local property
        // undo, multi-select, and live-part actions do not double-fire.
        return;
      }

      // F5, Shift+F5, F7, and F8 are handled once by studio-wasm-ui.ts so Play
      // mode is not immediately stopped by a second listener on the same event.

      if (!ev.altKey && !ev.shiftKey && ev.key === 'F2' && opts.onRenameSymbol) {
        ev.preventDefault();
        opts.onRenameSymbol();
        return;
      }

      if (ev.altKey && ev.shiftKey && letterKey === 'a' && opts.onBlockComment) {
        ev.preventDefault();
        opts.onBlockComment();
        return;
      }
      if (ev.altKey && ev.shiftKey && letterKey === 's' && opts.onSortLines) {
        ev.preventDefault();
        opts.onSortLines();
        return;
      }

      if (inInput || opts.hasActivePopup?.()) return;

      if (ev.altKey) {
        if (!ev.shiftKey) {
          if (letterKey === 'l') {
            ev.preventDefault();
            dispatchEvent(9, 34, '');
            return;
          }
          if (letterKey === 'a') {
            ev.preventDefault();
            dispatchEvent(9, 35, '');
            return;
          }
        } else if (letterKey === 'l') {
          ev.preventDefault();
          dispatchEvent(9, 39, '');
          return;
        }
        return;
      }

      if (ev.key === 'Delete' || ev.key === 'Backspace') {
        if (explorerEl && ev.target && typeof ev.target === 'object' && explorerEl.contains(ev.target as Node)) {
          return;
        }
        ev.preventDefault();
        dispatchEvent(9, 26, '');
        return;
      }

      if (k === 'f' && !ev.altKey) {
        if (!ev.shiftKey) {
          ev.preventDefault();
          opts.onFocusCamera?.();
          return;
        }
        if (opts.onFocusScene) {
          ev.preventDefault();
          opts.onFocusScene();
          return;
        }
      }

      if (
        k === 'w' ||
        k === 'a' ||
        k === 's' ||
        k === 'd' ||
        k === 'q' ||
        k === 'e' ||
        k === 'arrowup' ||
        k === 'arrowdown' ||
        k === 'arrowleft' ||
        k === 'arrowright'
      ) {
        const isArrow = k.startsWith('arrow');
        if (!inInput && isViewportVisible() && isViewportCameraTarget(ev.target, isArrow)) {
          if (isArrow) {
            ev.preventDefault();
          }
          heldKeys.add(k);
          ensureFlyLoop();
        }
      }
    },
    { signal: sig },
  );

  win.addEventListener(
    'keyup',
    (ev) => {
      if (isPlayActive()) {
        shiftHeld = false;
        heldKeys.clear();
        return;
      }
      if (isComposing || ev.isComposing || ev.keyCode === 229 || ev.key === 'Dead') {
        return;
      }
      shiftHeld = ev.shiftKey;
      if (typeof ev.key === 'string') {
        heldKeys.delete(ev.key.toLowerCase());
      }
      // Also clear by physical key code so releasing WASD/QE while Alt is held
      // (which changes ev.key on macOS/international layouts) never leaves a key stuck.
      const code = typeof ev.code === 'string' ? ev.code : '';
      if (code.startsWith('Key') && code.length === 4) {
        heldKeys.delete(code.charAt(3).toLowerCase());
      } else if (code.startsWith('Arrow')) {
        heldKeys.delete(code.toLowerCase());
      }
    },
    { signal: sig },
  );

  // Reload/unload must never block or hang the tab with a synchronous dialog.

  return {
    openFile,
    saveFile,
    copySelection,
    cutSelection,
    pasteSelection,
    getFlySpeed() {
      return flySpeed;
    },
    setFlySpeed(speed: number) {
      if (Number.isFinite(speed)) {
        const nextSpeed = Math.max(4, Math.min(160, speed));
        if (nextSpeed !== flySpeed) {
          flySpeed = nextSpeed;
          opts.onFlySpeedChange?.(flySpeed);
        }
      }
    },
    destroy() {
      ac.abort();
      resetPointerAndKeys();
      if (flyRaf) {
        caf(flyRaf);
        flyRaf = 0;
      }
      if (gamepadRaf) {
        caf(gamepadRaf);
        gamepadRaf = 0;
      }
      connectedGamepads = 0;
    },
  };
}
