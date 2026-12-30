/* Roblox Studio 0.751 Declarative Context Menu Registry, Parity Helper & Popup Controller
 * Grounded in staged Studio 0.751 `SystemMenu.xml`, `studio-runtime.ts`, and
 * `docs/studio-0578-ida-ui-spec.json` (`contextMenus`).
 *
 * Browser-safe, zero-dependency, side-effect-free at import time.
 * Exposes exact 0.578 spec parity definitions (`EXPLORER_RIGHT_CLICK_MENU`,
 * `VIEWPORT_RIGHT_CLICK_MENU`), full Studio 0.751 context menus across all 7
 * panels (Explorer, Viewport, Script Editor, Output, Properties, Toolbox,
 * Asset Manager), root-service protection, canonical action ID resolution,
 * and a spec-delta helper.
 */

export type StudioContextMenuKey = 'explorerRightClick' | 'viewportRightClick';

export type StudioContextMenuPanelKey =
  | 'explorer'
  | 'viewport'
  | 'scriptEditor'
  | 'output'
  | 'properties'
  | 'toolbox'
  | 'assetManager';

export type StudioSelectionCondition =
  | 'always'
  | 'hasSelection'
  | 'singleSelection'
  | 'hasPartSelection'
  | 'multiPartSelection'
  | 'hasGroupSelection'
  | 'hasUnionSelection'
  | 'hasPackageSelection'
  | 'hasClipboard'
  | 'hasClipboardOrigin'
  | 'hasTextSelection'
  | 'hasOutputText'
  | 'hasPropertyTarget'
  | 'hasAssetTarget'
  | 'canUndo'
  | 'canRedo'
  | 'isEditMode'
  | 'isPlayMode'
  | 'isPlayPaused'
  | 'isPlayRunning';

export interface StudioContextMenuItem {
  /** Human-readable menu label (empty string for separators). */
  label: string;
  /** Canonical Studio actionId (`null` for separators or pure submenu triggers). */
  actionId: string | null;
  /** Alias matching generic menu consumers (`id` === `actionId`). */
  id: string | null;
  /** Keyboard shortcut from the spec, or `null` when unbound. */
  shortcut: string | null;
  /** Real 16x16 icon URL under `/studio-icons/` (`null` for separators or uniconed items). */
  icon: string | null;
  /** True when this entry represents a visual divider (`kind: "separator"`). */
  separator: boolean;
  /** Logical section grouping within the context menu. */
  group: string;
  /** Whether the entry is enabled by default (always `false` for separators). */
  enabled: boolean;
  /** Selection condition governing whether this item is clickable. */
  enabledWhen?: StudioSelectionCondition;
  /** True when the entry requires at least one selected instance. */
  requiresSelection?: boolean;
  /** True when this action is forbidden on protected root services (e.g. Workspace, Lighting). */
  protectedServiceBlocked?: boolean;
  /** Optional nested submenu items (Studio 0.751 cascading context menus). */
  submenu?: readonly StudioContextMenuItem[];
  /** Optional toggleable checkbox state for `menuitemcheckbox` entries. */
  checkable?: boolean;
  /** Optional radio group id for mutually exclusive `menuitemradio` entries (matches `<ActionGroup>`). */
  radioGroup?: string;
  /** Current checked value when `checkable` or `radioGroup` is set. */
  checked?: boolean;
  /** Optional capability requirement when an item is gated on an external backend. */
  requiredCapability?: string;
  /** Optional human-readable reason when an item is disabled or capability-gated. */
  gatedReason?: string;
}

export interface StudioContextMenuSpecEntry {
  kind?: string;
  label?: string | null;
  actionId?: string | null;
  shortcut?: string | null;
}

export interface StudioContextMenuSpecInput {
  contextMenus?: {
    explorerRightClick?: StudioContextMenuSpecEntry[];
    viewportRightClick?: StudioContextMenuSpecEntry[];
  };
}

export interface StudioContextMenuEntryRef {
  menu: StudioContextMenuKey;
  index: number;
  kind: 'item' | 'separator';
  actionId: string | null;
  label: string;
  shortcut: string | null;
}

export interface StudioContextMenuBucketDelta {
  specCount: number;
  registryCount: number;
  missingCount: number;
  extraCount: number;
  missing: StudioContextMenuEntryRef[];
  extra: StudioContextMenuEntryRef[];
}

export interface StudioContextMenuSpecDelta {
  specTotal: number;
  registryTotal: number;
  missing: number;
  extra: number;
  explorerRightClick: StudioContextMenuBucketDelta;
  viewportRightClick: StudioContextMenuBucketDelta;
}

function menuItem(
  label: string,
  actionId: string,
  shortcut: string | null,
  group: string,
  opts?: {
    icon?: string | null;
    enabled?: boolean;
    enabledWhen?: StudioSelectionCondition;
    requiresSelection?: boolean;
    protectedServiceBlocked?: boolean;
    checkable?: boolean;
    radioGroup?: string;
    checked?: boolean;
    requiredCapability?: string;
    gatedReason?: string;
  }
): StudioContextMenuItem {
  const selectionConditions: ReadonlySet<StudioSelectionCondition> = new Set([
    'hasSelection',
    'singleSelection',
    'hasPartSelection',
    'multiPartSelection',
    'hasGroupSelection',
    'hasUnionSelection',
  ]);
  const requiresSelection =
    opts?.requiresSelection ??
    (opts?.enabledWhen !== undefined && selectionConditions.has(opts.enabledWhen));
  return {
    label,
    actionId,
    id: actionId,
    shortcut,
    icon: opts?.icon ?? null,
    separator: false,
    group,
    enabled: opts?.enabled ?? true,
    ...(opts?.enabledWhen !== undefined ? { enabledWhen: opts.enabledWhen } : {}),
    ...(requiresSelection ? { requiresSelection: true } : {}),
    ...(opts?.protectedServiceBlocked ? { protectedServiceBlocked: true } : {}),
    ...(opts?.checkable ? { checkable: true } : {}),
    ...(opts?.radioGroup ? { radioGroup: opts.radioGroup } : {}),
    ...(opts?.checked !== undefined ? { checked: opts.checked } : {}),
    ...(opts?.requiredCapability !== undefined
      ? { requiredCapability: opts.requiredCapability }
      : {}),
    ...(opts?.gatedReason !== undefined ? { gatedReason: opts.gatedReason } : {}),
  };
}

function menuSubmenu(
  label: string,
  submenuId: string,
  group: string,
  submenu: readonly StudioContextMenuItem[],
  opts?: {
    icon?: string | null;
    enabled?: boolean;
    enabledWhen?: StudioSelectionCondition;
    protectedServiceBlocked?: boolean;
  }
): StudioContextMenuItem {
  return {
    label,
    actionId: null,
    id: submenuId,
    shortcut: null,
    icon: opts?.icon ?? null,
    separator: false,
    group,
    enabled: opts?.enabled ?? true,
    submenu,
    ...(opts?.enabledWhen !== undefined ? { enabledWhen: opts.enabledWhen } : {}),
    ...(opts?.protectedServiceBlocked ? { protectedServiceBlocked: true } : {}),
  };
}

function menuSeparator(): StudioContextMenuItem {
  return {
    label: '',
    actionId: null,
    id: null,
    shortcut: null,
    icon: null,
    separator: true,
    group: 'separator',
    enabled: false,
  };
}

/**
 * Canonical Roblox Studio 0.751 root services and built-in singleton containers
 * that cannot be cut, deleted, renamed, duplicated, grouped, or ungrouped.
 */
export const STUDIO_PROTECTED_ROOT_SERVICES: ReadonlySet<string> = new Set([
  'DataModel',
  'Workspace',
  'Terrain',
  'Players',
  'Lighting',
  'MaterialService',
  'ReplicatedFirst',
  'ReplicatedStorage',
  'ServerScriptService',
  'ServerStorage',
  'StarterGui',
  'StarterPack',
  'StarterPlayer',
  'StarterCharacterScripts',
  'StarterPlayerScripts',
  'Teams',
  'SoundService',
  'TextChatService',
  'Chat',
  'LocalizationService',
  'TestService',
  'CoreGui',
  'CorePackages',
  'JointsService',
  'Selection',
  'VoiceChatService',
  'InsertService',
  'RunService',
  'CollectionService',
  'PhysicsService',
  'ProximityPromptService',
  'PathfindingService',
  'HttpService',
  'TweenService',
  'UserInputService',
  'ContextActionService',
  'GuiService',
  'LogService',
  'MarketplaceService',
  'TeleportService',
  'MemoryStoreService',
  'MessagingService',
  'DataStoreService',
  'AssetService',
  'ChangeHistoryService',
  'Debris',
  'PolicyService',
  'VRService',
  'StylingService',
]);

/**
 * Action IDs that Roblox Studio 0.751 forbids when any protected root service
 * is included in the current selection.
 */
export const ROOT_SERVICE_BLOCKED_ACTIONS: ReadonlySet<string> = new Set([
  'cutAction',
  'duplicateSelectionAction',
  'deleteSelectedInstanceAction',
  'deleteSelectedAction',
  'renameObjectAction',
  'renameAction',
  'groupSelectionAction',
  'groupSelectionAsFolderAction',
  'groupSelectionFolderAction',
  'groupSelectionModelAction',
  'ungroupSelectionAction',
  'convertToPackageAction',
  'unionSelectionAction',
  'negateSelectionAction',
  'intersectSelectionAction',
  'separateSelectionAction',
  'lockAction',
  'anchorAction',
  'editPivotAction',
  'resetPivotAction',
  'snapPivotToGeometryAction',
]);

/**
 * Maps legacy Studio 0.578 IDA spec actionIds to their live Studio 0.751
 * `SystemMenu.xml` / `studio-runtime.ts` canonical command IDs.
 */
export const STUDIO_0751_ACTION_ALIASES: Readonly<Record<string, string>> = {
  deleteSelectedInstanceAction: 'deleteSelectedAction',
  groupSelectionAsFolderAction: 'groupSelectionFolderAction',
  zoomToAction: 'focusSelectionAction',
  insertFromFileAction: 'insertIntoFileAction',
  exportSelectionAction: 'exportPlaceAction',
  saveToRobloxAction: 'savePlaceToRobloxAction',
  playHereAction: 'simulationPlayFromCameraAction',
  toggleViewSelectorAction: 'viewSelectorAction',
  clearSelectionAction: 'deselectAction',
};

/**
 * Resolves a legacy 0.578 or alias actionId to its canonical Studio 0.751
 * `SystemMenu.xml` / `studio-runtime.ts` command ID.
 */
export function resolveCanonicalActionId(actionId: string): string {
  if (!actionId) return '';
  return Object.prototype.hasOwnProperty.call(STUDIO_0751_ACTION_ALIASES, actionId)
    ? STUDIO_0751_ACTION_ALIASES[actionId]
    : actionId;
}

/**
 * Returns true if `className` is a protected Roblox Studio 0.751 root service
 * or built-in DataModel singleton that cannot be deleted/cut/renamed/grouped.
 */
export function isProtectedRootService(className: string | null | undefined): boolean {
  if (!className) return false;
  return STUDIO_PROTECTED_ROOT_SERVICES.has(className.trim());
}

/**
 * Explorer panel right-click context menu (24 entries matching
 * docs/studio-0578-ida-ui-spec.json `contextMenus.explorerRightClick`).
 */
export const EXPLORER_RIGHT_CLICK_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Cut', 'cutAction', 'Ctrl+X', 'edit', { icon: '/studio-icons/ribbon_cut_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Copy', 'copyAction', 'Ctrl+C', 'edit', { icon: '/studio-icons/ribbon_copy_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Paste Into', 'pasteIntoAction', 'Ctrl+Shift+V', 'edit', { icon: '/studio-icons/ribbon_paste_16.png' }),
  menuItem('Duplicate', 'duplicateSelectionAction', 'Ctrl+D', 'edit', { icon: '/studio-icons/ribbon_duplicate_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Delete', 'deleteSelectedInstanceAction', 'Delete', 'edit', { icon: '/studio-icons/ctx_delete.png', enabledWhen: 'hasSelection' }),
  menuItem('Rename', 'renameObjectAction', 'F2', 'edit', { icon: '/studio-icons/material/Edit.png', enabledWhen: 'singleSelection' }),
  menuSeparator(),
  menuItem('Group', 'groupSelectionAction', 'Ctrl+G', 'hierarchy', { icon: '/studio-icons/ribbon_group_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Group as a Folder', 'groupSelectionAsFolderAction', 'Ctrl+Alt+G', 'hierarchy', { icon: '/studio-icons/ribbon_folder_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Ungroup', 'ungroupSelectionAction', 'Ctrl+U', 'hierarchy', { icon: '/studio-icons/ribbon_ungroup_16.png', enabledWhen: 'hasGroupSelection' }),
  menuItem('Select Children', 'selectChildrenAction', null, 'hierarchy', { icon: '/studio-icons/ribbon_selectchildren_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Select All', 'selectAllAction', 'Ctrl+A', 'hierarchy', { icon: '/studio-icons/ribbon_selectall_16.png' }),
  menuSeparator(),
  menuItem('Zoom To', 'zoomToAction', 'F', 'insert', { icon: '/studio-icons/ctx_zoomto.png', enabledWhen: 'hasSelection' }),
  menuItem('Insert Object...', 'insertObjectAction', null, 'insert', { icon: '/studio-icons/ribbon_insertobject_16.png' }),
  menuItem('Insert Part', 'PartLargeAction', null, 'insert', { icon: '/studio-icons/ribbon_part_block_16.png' }),
  menuItem('Insert from File...', 'insertFromFileAction', null, 'insert', { icon: '/studio-icons/ribbon_import_model_16.png' }),
  menuItem('Save to File...', 'exportSelectionAction', null, 'insert', { icon: '/studio-icons/ctx_savelocal.png', enabledWhen: 'hasSelection' }),
  menuItem('Save to Roblox...', 'saveToRobloxAction', null, 'insert', { icon: '/studio-icons/ctx_savecloud.png' }),
  menuSeparator(),
  menuItem('Collapse All', 'collapseAllAction', null, 'tree', { icon: '/studio-icons/ctx_collapseall.png' }),
  menuItem('Expand All', 'expandAllAction', null, 'tree', { icon: '/studio-icons/ctx_expandall.png' }),
  menuSeparator(),
  menuItem('Properties', 'togglePropertiesDockAction', null, 'inspect', { icon: '/studio-icons/ribbon_properties_16.png' }),
];

/**
 * 3D Viewport right-click context menu (20 entries matching
 * docs/studio-0578-ida-ui-spec.json `contextMenus.viewportRightClick`).
 */
export const VIEWPORT_RIGHT_CLICK_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Cut', 'cutAction', 'Ctrl+X', 'edit', { icon: '/studio-icons/ribbon_cut_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Copy', 'copyAction', 'Ctrl+C', 'edit', { icon: '/studio-icons/ribbon_copy_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Paste Here', 'pasteAction', 'Ctrl+V', 'edit', { icon: '/studio-icons/ribbon_paste_16.png' }),
  menuItem('Duplicate', 'duplicateSelectionAction', 'Ctrl+D', 'edit', { icon: '/studio-icons/ribbon_duplicate_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Delete', 'deleteSelectedInstanceAction', 'Delete', 'edit', { icon: '/studio-icons/ctx_delete.png', enabledWhen: 'hasSelection' }),
  menuSeparator(),
  menuItem('Group', 'groupSelectionAction', 'Ctrl+G', 'hierarchy', { icon: '/studio-icons/ribbon_group_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Ungroup', 'ungroupSelectionAction', 'Ctrl+U', 'hierarchy', { icon: '/studio-icons/ribbon_ungroup_16.png', enabledWhen: 'hasGroupSelection' }),
  menuItem('Lock / Unlock', 'lockAction', null, 'hierarchy', { icon: '/studio-icons/ribbon_lock_16.png', enabledWhen: 'hasPartSelection' }),
  menuItem('Anchor / Unanchor', 'anchorAction', null, 'hierarchy', { icon: '/studio-icons/ribbon_anchor_16.png', enabledWhen: 'hasPartSelection' }),
  menuSeparator(),
  menuItem('Select Children', 'selectChildrenAction', null, 'selection', { icon: '/studio-icons/ribbon_selectchildren_16.png', enabledWhen: 'hasSelection' }),
  menuItem('Zoom To', 'zoomToAction', 'F', 'selection', { icon: '/studio-icons/ctx_zoomto.png', enabledWhen: 'hasSelection' }),
  menuSeparator(),
  menuItem('Insert Part', 'PartLargeAction', null, 'insert', { icon: '/studio-icons/ribbon_part_block_16.png' }),
  menuItem('Insert Object...', 'insertObjectAction', null, 'insert', { icon: '/studio-icons/ribbon_insertobject_16.png' }),
  menuItem('Play Here', 'playHereAction', null, 'insert', { icon: '/studio-icons/ribbon_playhere_16.png' }),
  menuItem('Save to File...', 'exportSelectionAction', null, 'insert', { icon: '/studio-icons/ctx_savelocal.png', enabledWhen: 'hasSelection' }),
  menuSeparator(),
  menuItem('Show Orientation Indicator', 'toggleViewSelectorAction', null, 'view', { icon: '/studio-icons/ribbon_viewselector_16.png' }),
];

export const STUDIO_CONTEXT_MENUS = {
  explorerRightClick: EXPLORER_RIGHT_CLICK_MENU,
  viewportRightClick: VIEWPORT_RIGHT_CLICK_MENU,
} as const;

/**
 * Studio 0.751 Explorer right-click context menu.
 * Extends the 0.578 spec baseline with `SystemMenu.xml` 0.751 actions:
 * `Paste at Original Location`, `Paste Into at Original Location`,
 * `Invert Selection`, `Deselect`, `Solid Modeling` submenu, `Convert to Package`,
 * and `Save as Default Instance` / `Reset Default Instance`, with root-service protection.
 */
export const EXPLORER_0751_CONTEXT_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Cut', 'cutAction', 'Ctrl+X', 'edit', {
    icon: '/studio-icons/ribbon_cut_16.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Copy', 'copyAction', 'Ctrl+C', 'edit', {
    icon: '/studio-icons/ribbon_copy_16.png',
    enabledWhen: 'hasSelection',
  }),
  menuItem('Paste Into', 'pasteIntoAction', 'Ctrl+Shift+V', 'edit', {
    icon: '/studio-icons/ribbon_paste_16.png',
    enabledWhen: 'hasClipboard',
  }),
  menuItem('Paste at Original Location', 'pasteAtOriginalLocationAction', null, 'edit', {
    icon: '/studio-icons/ribbon_paste_16.png',
    enabledWhen: 'hasClipboardOrigin',
  }),
  menuItem('Paste Into at Original Location', 'pasteIntoAtOriginalLocationAction', null, 'edit', {
    icon: '/studio-icons/ribbon_paste_16.png',
    enabledWhen: 'hasClipboardOrigin',
  }),
  menuItem('Duplicate', 'duplicateSelectionAction', 'Ctrl+D', 'edit', {
    icon: '/studio-icons/ribbon_duplicate_16.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Delete', 'deleteSelectedAction', 'Delete', 'edit', {
    icon: '/studio-icons/ctx_delete.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Rename', 'renameObjectAction', 'F2', 'edit', {
    icon: '/studio-icons/material/Edit.png',
    enabledWhen: 'singleSelection',
    protectedServiceBlocked: true,
  }),
  menuSeparator(),
  menuItem('Group as a Model', 'groupSelectionAction', 'Ctrl+G', 'hierarchy', {
    icon: '/studio-icons/ribbon_group_16.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Group as a Folder', 'groupSelectionFolderAction', 'Ctrl+Alt+G', 'hierarchy', {
    icon: '/studio-icons/ribbon_folder_16.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Ungroup', 'ungroupSelectionAction', 'Ctrl+U', 'hierarchy', {
    icon: '/studio-icons/ribbon_ungroup_16.png',
    enabledWhen: 'hasGroupSelection',
    protectedServiceBlocked: true,
  }),
  menuSubmenu(
    'Solid Modeling',
    'solidModelingSubmenu',
    'hierarchy',
    [
      menuItem('Union', 'unionSelectionAction', 'Ctrl+Shift+G', 'csg', {
        icon: '/studio-icons/ribbon_unionoperation_16.png',
        enabledWhen: 'multiPartSelection',
        protectedServiceBlocked: true,
      }),
      menuItem('Negate', 'negateSelectionAction', 'Ctrl+Shift+N', 'csg', {
        icon: '/studio-icons/ribbon_negateoperation_16.png',
        enabledWhen: 'hasPartSelection',
        protectedServiceBlocked: true,
      }),
      menuItem('Intersect', 'intersectSelectionAction', null, 'csg', {
        icon: '/studio-icons/ribbon_intersectoperation_16.png',
        enabledWhen: 'multiPartSelection',
        protectedServiceBlocked: true,
      }),
      menuItem('Separate', 'separateSelectionAction', 'Ctrl+Shift+U', 'csg', {
        icon: '/studio-icons/ribbon_separate_16.png',
        enabledWhen: 'hasUnionSelection',
        protectedServiceBlocked: true,
      }),
    ],
    { icon: '/studio-icons/ribbon_unionoperation_16.png', enabledWhen: 'hasPartSelection' }
  ),
  menuItem('Select Parent', 'selectParentAction', null, 'selection', {
    enabledWhen: 'hasSelection',
  }),
  menuItem('Select Children', 'selectChildrenAction', null, 'selection', {
    icon: '/studio-icons/ribbon_selectchildren_16.png',
    enabledWhen: 'hasSelection',
  }),
  menuItem('Select All', 'selectAllAction', 'Ctrl+A', 'selection', {
    icon: '/studio-icons/ribbon_selectall_16.png',
  }),
  menuItem('Invert Selection', 'invertSelectionAction', 'Ctrl+Shift+I', 'selection', {
    icon: '/studio-icons/ribbon_select_16.png',
  }),
  menuItem('Deselect', 'deselectAction', 'Escape', 'selection', {
    enabledWhen: 'hasSelection',
  }),
  menuSeparator(),
  menuItem('Zoom To', 'focusSelectionAction', 'F', 'insert', {
    icon: '/studio-icons/ctx_zoomto.png',
    enabledWhen: 'hasSelection',
  }),
  menuItem('Insert Object...', 'insertObjectAction', 'Ctrl+I', 'insert', {
    icon: '/studio-icons/ribbon_insertobject_16.png',
  }),
  menuSubmenu(
    'Insert Basic Object',
    'insertBasicObjectSubmenu',
    'insert',
    [
      menuItem('Part', 'PartLargeAction', null, 'insert', {
        icon: '/studio-icons/ribbon_part_block_16.png',
      }),
      menuItem('Model', 'insertModelAction', null, 'insert', {
        icon: '/studio-icons/ribbon_group_16.png',
      }),
      menuSeparator(),
      menuItem('Script', 'InsertScript', null, 'insert', {
        icon: '/studio-icons/ribbon_script_16.png',
      }),
      menuItem('LocalScript', 'InsertLocalScript', null, 'insert', {
        icon: '/studio-icons/ribbon_localscript_16.png',
      }),
      menuItem('ModuleScript', 'InsertModuleScript', null, 'insert', {
        icon: '/studio-icons/ribbon_modulescript_16.png',
      }),
      menuSeparator(),
      menuItem('Frame', 'insertFrameAction', null, 'insert', {
        icon: '/studio-icons/ribbon_frame_16.png',
      }),
    ],
    { icon: '/studio-icons/ribbon_insertobject_16.png' }
  ),
  menuItem('Insert Service...', 'insertServiceAction', null, 'insert', {
    icon: '/studio-icons/ribbon_service_16.png',
  }),
  menuItem('Insert Part', 'PartLargeAction', null, 'insert', {
    icon: '/studio-icons/ribbon_part_block_16.png',
  }),
  menuItem('Insert from File...', 'insertIntoFileAction', null, 'insert', {
    icon: '/studio-icons/ribbon_import_model_16.png',
  }),
  menuItem('Save to File...', 'exportPlaceAction', null, 'insert', {
    icon: '/studio-icons/ctx_savelocal.png',
    enabledWhen: 'hasSelection',
  }),
  menuItem('Save to Roblox...', 'savePlaceToRobloxAction', null, 'insert', {
    icon: '/studio-icons/ctx_savecloud.png',
  }),
  menuItem('Convert to Package', 'convertToPackageAction', null, 'package', {
    enabledWhen: 'singleSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Update to Latest Package', 'updateToLatestPackageAction', null, 'package', {
    enabledWhen: 'hasPackageSelection',
  }),
  menuItem('Save as Default Instance', 'saveAsDefaultInstanceAction', null, 'package', {
    enabledWhen: 'singleSelection',
  }),
  menuItem('Reset Default Instance', 'resetDefaultInstanceAction', null, 'package', {
    enabledWhen: 'singleSelection',
  }),
  menuSeparator(),
  menuItem('Collapse All', 'collapseAllAction', null, 'tree', {
    icon: '/studio-icons/ctx_collapseall.png',
  }),
  menuItem('Expand All', 'expandAllAction', null, 'tree', {
    icon: '/studio-icons/ctx_expandall.png',
  }),
  menuSeparator(),
  menuItem('Properties', 'togglePropertiesDockAction', null, 'inspect', {
    icon: '/studio-icons/ribbon_properties_16.png',
  }),
];

/**
 * Studio 0.751 3D Viewport right-click context menu.
 */
export const VIEWPORT_0751_CONTEXT_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Cut', 'cutAction', 'Ctrl+X', 'edit', {
    icon: '/studio-icons/ribbon_cut_16.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Copy', 'copyAction', 'Ctrl+C', 'edit', {
    icon: '/studio-icons/ribbon_copy_16.png',
    enabledWhen: 'hasSelection',
  }),
  menuItem('Paste Here', 'pasteAction', 'Ctrl+V', 'edit', {
    icon: '/studio-icons/ribbon_paste_16.png',
    enabledWhen: 'hasClipboard',
  }),
  menuItem('Paste at Original Location', 'pasteAtOriginalLocationAction', null, 'edit', {
    icon: '/studio-icons/ribbon_paste_16.png',
    enabledWhen: 'hasClipboardOrigin',
  }),
  menuItem('Paste Into at Original Location', 'pasteIntoAtOriginalLocationAction', null, 'edit', {
    icon: '/studio-icons/ribbon_paste_16.png',
    enabledWhen: 'hasClipboardOrigin',
  }),
  menuItem('Duplicate', 'duplicateSelectionAction', 'Ctrl+D', 'edit', {
    icon: '/studio-icons/ribbon_duplicate_16.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Delete', 'deleteSelectedAction', 'Delete', 'edit', {
    icon: '/studio-icons/ctx_delete.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuSeparator(),
  menuItem('Group', 'groupSelectionAction', 'Ctrl+G', 'hierarchy', {
    icon: '/studio-icons/ribbon_group_16.png',
    enabledWhen: 'hasSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Ungroup', 'ungroupSelectionAction', 'Ctrl+U', 'hierarchy', {
    icon: '/studio-icons/ribbon_ungroup_16.png',
    enabledWhen: 'hasGroupSelection',
    protectedServiceBlocked: true,
  }),
  menuSubmenu(
    'Solid Modeling',
    'viewportSolidModelingSubmenu',
    'hierarchy',
    [
      menuItem('Union', 'unionSelectionAction', 'Ctrl+Shift+G', 'csg', {
        icon: '/studio-icons/ribbon_unionoperation_16.png',
        enabledWhen: 'multiPartSelection',
        protectedServiceBlocked: true,
      }),
      menuItem('Negate', 'negateSelectionAction', 'Ctrl+Shift+N', 'csg', {
        icon: '/studio-icons/ribbon_negateoperation_16.png',
        enabledWhen: 'hasPartSelection',
        protectedServiceBlocked: true,
      }),
      menuItem('Intersect', 'intersectSelectionAction', null, 'csg', {
        icon: '/studio-icons/ribbon_intersectoperation_16.png',
        enabledWhen: 'multiPartSelection',
        protectedServiceBlocked: true,
      }),
      menuItem('Separate', 'separateSelectionAction', 'Ctrl+Shift+U', 'csg', {
        icon: '/studio-icons/ribbon_separate_16.png',
        enabledWhen: 'hasUnionSelection',
        protectedServiceBlocked: true,
      }),
    ],
    { icon: '/studio-icons/ribbon_unionoperation_16.png', enabledWhen: 'hasPartSelection' }
  ),
  menuItem('Lock / Unlock', 'lockAction', 'Alt+L', 'hierarchy', {
    icon: '/studio-icons/ribbon_lock_16.png',
    enabledWhen: 'hasPartSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Unlock All', 'unlockAllAction', null, 'hierarchy', {
    icon: '/studio-icons/ribbon_unlock_16.png',
  }),
  menuItem('Anchor / Unanchor', 'anchorAction', 'Alt+A', 'hierarchy', {
    icon: '/studio-icons/ribbon_anchor_16.png',
    enabledWhen: 'hasPartSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Edit Pivot', 'editPivotAction', null, 'hierarchy', {
    icon: '/studio-icons/ribbon_editpivot_16.png',
    enabledWhen: 'hasPartSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Reset Pivot', 'resetPivotAction', null, 'hierarchy', {
    icon: '/studio-icons/ribbon_resetpivot_16.png',
    enabledWhen: 'hasPartSelection',
    protectedServiceBlocked: true,
  }),
  menuItem('Snap Pivot to Geometry', 'snapPivotToGeometryAction', null, 'hierarchy', {
    icon: '/studio-icons/ribbon_pivot_snap_16.png',
    enabledWhen: 'hasPartSelection',
    protectedServiceBlocked: true,
  }),
  menuSeparator(),
  menuItem('Select Parent', 'selectParentAction', null, 'selection', {
    enabledWhen: 'hasSelection',
  }),
  menuItem('Select Children', 'selectChildrenAction', null, 'selection', {
    icon: '/studio-icons/ribbon_selectchildren_16.png',
    enabledWhen: 'hasSelection',
  }),
  menuItem('Select All', 'selectAllAction', 'Ctrl+A', 'selection', {
    icon: '/studio-icons/ribbon_selectall_16.png',
  }),
  menuItem('Invert Selection', 'invertSelectionAction', 'Ctrl+Shift+I', 'selection', {
    icon: '/studio-icons/ribbon_select_16.png',
  }),
  menuItem('Deselect', 'deselectAction', 'Escape', 'selection', {
    enabledWhen: 'hasSelection',
  }),
  menuItem('Zoom To', 'focusSelectionAction', 'F', 'selection', {
    icon: '/studio-icons/ctx_zoomto.png',
    enabledWhen: 'hasSelection',
  }),
  menuItem('Reset Camera', 'resetCameraAction', null, 'selection'),
  menuSeparator(),
  menuItem('Insert Part', 'PartLargeAction', null, 'insert', {
    icon: '/studio-icons/ribbon_part_block_16.png',
  }),
  menuItem('Insert Object...', 'insertObjectAction', 'Ctrl+I', 'insert', {
    icon: '/studio-icons/ribbon_insertobject_16.png',
  }),
  menuSubmenu(
    'Insert Basic Object',
    'viewportInsertBasicObjectSubmenu',
    'insert',
    [
      menuItem('Part', 'PartLargeAction', null, 'insert', {
        icon: '/studio-icons/ribbon_part_block_16.png',
      }),
      menuItem('Model', 'insertModelAction', null, 'insert', {
        icon: '/studio-icons/ribbon_group_16.png',
      }),
      menuSeparator(),
      menuItem('Script', 'InsertScript', null, 'insert', {
        icon: '/studio-icons/ribbon_script_16.png',
      }),
      menuItem('LocalScript', 'InsertLocalScript', null, 'insert', {
        icon: '/studio-icons/ribbon_localscript_16.png',
      }),
      menuItem('ModuleScript', 'InsertModuleScript', null, 'insert', {
        icon: '/studio-icons/ribbon_modulescript_16.png',
      }),
      menuSeparator(),
      menuItem('Frame', 'insertFrameAction', null, 'insert', {
        icon: '/studio-icons/ribbon_frame_16.png',
      }),
    ],
    { icon: '/studio-icons/ribbon_insertobject_16.png' }
  ),
  menuItem('Insert Service...', 'insertServiceAction', null, 'insert', {
    icon: '/studio-icons/ribbon_service_16.png',
  }),
  menuItem('Play Here', 'simulationPlayFromCameraAction', null, 'insert', {
    icon: '/studio-icons/ribbon_playhere_16.png',
    enabledWhen: 'isEditMode',
  }),
  menuSubmenu(
    'Play / Test',
    'viewportSimulationSubmenu',
    'simulation',
    [
      menuItem('Play', 'simulationPlayAction', 'F5', 'simulation', {
        icon: '/studio-icons/ribbon_play_16.png',
        enabledWhen: 'isEditMode',
      }),
      menuItem('Play Here', 'simulationPlayFromCameraAction', null, 'simulation', {
        icon: '/studio-icons/ribbon_playhere_16.png',
        enabledWhen: 'isEditMode',
      }),
      menuItem('Run', 'simulationRunAction', 'F8', 'simulation', {
        icon: '/studio-icons/ribbon_run_16.png',
        enabledWhen: 'isEditMode',
      }),
      menuSeparator(),
      menuItem('Pause', 'simulationPauseAllAction', null, 'simulation', {
        icon: '/studio-icons/ribbon_pause_16.png',
        enabledWhen: 'isPlayRunning',
      }),
      menuItem('Resume', 'simulationResumeAllAction', null, 'simulation', {
        icon: '/studio-icons/ribbon_resume_16.png',
        enabledWhen: 'isPlayPaused',
      }),
      menuItem('Step Forward', 'simulationStepForwardAction', null, 'simulation', {
        icon: '/studio-icons/ribbon_stepover_16.png',
        enabledWhen: 'isPlayPaused',
      }),
      menuSeparator(),
      menuItem('Reset', 'simulationResetAction', null, 'simulation', {
        icon: '/studio-icons/qab_simulationreset.png',
        enabledWhen: 'isPlayMode',
      }),
      menuItem('Stop', 'TestStop', 'Shift+F5', 'simulation', {
        icon: '/studio-icons/ribbon_stop_16.png',
        enabledWhen: 'isPlayMode',
      }),
    ],
    { icon: '/studio-icons/ribbon_play_16.png' }
  ),
  menuItem('Save to File...', 'exportPlaceAction', null, 'insert', {
    icon: '/studio-icons/ctx_savelocal.png',
    enabledWhen: 'hasSelection',
  }),
  menuSeparator(),
  menuSubmenu(
    'View',
    'viewportViewSubmenu',
    'view',
    [
      menuItem('Show Orientation Indicator', 'viewSelectorAction', null, 'view', {
        icon: '/studio-icons/ribbon_viewselector_16.png',
        checkable: true,
      }),
      menuItem('Toggle UI Visibility', 'toggleUIVisibilityAction', null, 'view', {
        icon: '/studio-icons/ribbon_ui_16.png',
        checkable: true,
      }),
      menuItem('Wireframe Rendering', 'toggleWireframeRenderingAction', null, 'view', {
        icon: '/studio-icons/ribbon_wireframerendering_16.png',
        checkable: true,
      }),
      menuSeparator(),
      menuItem('Show 3D Grid', 'toggle3DGridAction', null, 'view', {
        icon: '/studio-icons/ribbon_showgrid_16.png',
        checkable: true,
      }),
      menuItem('Grid Material', 'toggleGridMaterialAction', null, 'view', {
        icon: '/studio-icons/ribbon_gridmaterial_16.png',
        checkable: true,
      }),
      menuItem('Show Welds', 'showWeldsAction', null, 'view', {
        icon: '/studio-icons/ribbon_showwelds_16.png',
        checkable: true,
      }),
      menuItem('Show Constraint Details', 'showConstraintDetailsAction', null, 'view', {
        icon: '/studio-icons/ribbon_constraintdetails_16.png',
        checkable: true,
      }),
      menuItem('Show Bounding Boxes', 'toggleBoundingBoxesAction', null, 'view', {
        icon: '/studio-icons/ribbon_showboundingboxes_16.png',
        checkable: true,
      }),
      menuSubmenu(
        'Grid Size',
        'viewportGridSizeSubmenu',
        'view',
        [
          menuItem('2 Studs', 'gridSizeToTwoAction', null, 'grid', {
            icon: '/studio-icons/ribbon_grid_2_16.png',
            checkable: true,
            radioGroup: 'gridSize',
          }),
          menuItem('4 Studs', 'gridSizeToFourAction', null, 'grid', {
            icon: '/studio-icons/ribbon_grid_4_16.png',
            checkable: true,
            radioGroup: 'gridSize',
          }),
          menuItem('16 Studs', 'gridSizeToSixteenAction', null, 'grid', {
            icon: '/studio-icons/ribbon_grid_16_16.png',
            checkable: true,
            radioGroup: 'gridSize',
          }),
        ],
        { icon: '/studio-icons/ribbon_showgrid_16.png' }
      ),
      menuSeparator(),
      menuItem('Zoom In', 'zoomInAction', 'Ctrl+=', 'view'),
      menuItem('Zoom Out', 'zoomOutAction', 'Ctrl+-', 'view'),
      menuSeparator(),
      menuItem('Take Screenshot', 'screenShotAction', null, 'view', {
        icon: '/studio-icons/ribbon_screenshot_16.png',
      }),
      menuItem('Mute Audio', 'audioToggleAction', null, 'view', {
        icon: '/studio-icons/ribbon_mute_16.png',
        checkable: true,
      }),
      menuSeparator(),
      menuItem('Material Manager...', 'materialManagerAction', null, 'tools', {
        icon: '/studio-icons/material/Material_Manager.png',
      }),
      menuItem('Terrain Editor', 'toggleTerrainToolsDockAction', null, 'tools', {
        icon: '/studio-icons/ribbon_terraineditor_16.png',
      }),
      menuItem('Align Tool', 'alignToolAction', null, 'tools', {
        icon: '/studio-icons/ribbon_aligntool_16.png',
      }),
      menuItem('Collision Groups...', 'collisionGroupsEditorAction', null, 'tools', {
        icon: '/studio-icons/ribbon_collisiongroups_16.png',
      }),
      menuItem('Animation Editor', 'animationEditorAction', null, 'tools', {
        icon: '/studio-icons/ribbon_animationeditor_16.png',
      }),
    ],
    { icon: '/studio-icons/ribbon_viewselector_16.png' }
  ),
];

/**
 * Studio 0.751 Script Editor right-click context menu.
 * Aligned with `SystemMenu.xml` `*_ScriptingCmd` and `studio-runtime.ts`.
 */
export const SCRIPT_EDITOR_CONTEXT_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Undo', 'undoAction', 'Ctrl+Z', 'history', {
    icon: '/studio-icons/qab_undo.png',
    enabledWhen: 'canUndo',
  }),
  menuItem('Redo', 'redoAction', 'Ctrl+Y', 'history', {
    icon: '/studio-icons/qab_redo.png',
    enabledWhen: 'canRedo',
  }),
  menuSeparator(),
  menuItem('Cut', 'cutAction', 'Ctrl+X', 'edit', {
    icon: '/studio-icons/ribbon_cut_16.png',
    enabledWhen: 'hasTextSelection',
  }),
  menuItem('Copy', 'copyAction', 'Ctrl+C', 'edit', {
    icon: '/studio-icons/ribbon_copy_16.png',
    enabledWhen: 'hasTextSelection',
  }),
  menuItem('Paste', 'pasteAction', 'Ctrl+V', 'edit', {
    icon: '/studio-icons/ribbon_paste_16.png',
    enabledWhen: 'hasClipboard',
  }),
  menuItem('Select All', 'selectAllAction', 'Ctrl+A', 'edit', {
    icon: '/studio-icons/ribbon_selectall_16.png',
  }),
  menuSeparator(),
  menuItem('Go to Definition', 'goToDefinitionAction', 'F12', 'navigate'),
  menuItem('Navigate Back', 'scriptNavigateBackAction', 'Alt+Left', 'navigate', {
    icon: '/studio-icons/ribbon_back_16.png',
  }),
  menuItem('Navigate Forward', 'scriptNavigateForwardAction', 'Alt+Right', 'navigate', {
    icon: '/studio-icons/ribbon_fwd_16.png',
  }),
  menuItem('Find...', 'scriptMenuFindAction', 'Ctrl+F', 'navigate', {
    icon: '/studio-icons/ctx_find.png',
  }),
  menuItem('Replace...', 'scriptMenuReplaceAction', 'Ctrl+H', 'navigate', {
    icon: '/studio-icons/ctx_replace.png',
  }),
  menuItem('Find in All Scripts...', 'findInScriptsAction', 'Ctrl+Shift+F', 'navigate', {
    icon: '/studio-icons/ribbon_findall_16.png',
  }),
  menuItem('Go to Line...', 'scriptMenuGoToLineAction', 'Ctrl+G', 'navigate', {
    icon: '/studio-icons/ctx_gotoline.png',
  }),
  menuSeparator(),
  menuItem('Toggle Comment', 'TOGGLECOMMENT_ScriptingCmd', 'Ctrl+/', 'format'),
  menuItem('Format Selection', 'FORMATSEL_ScriptingCmd', 'Alt+Shift+F', 'format', {
    icon: '/studio-icons/ctx_formatselection.png',
    enabledWhen: 'hasTextSelection',
  }),
  menuItem('Format Document', 'FORMATALL_ScriptingCmd', null, 'format', {
    icon: '/studio-icons/ctx_formatdocument.png',
  }),
  menuItem('Indent', 'INDENT_ScriptingCmd', 'Tab', 'format'),
  menuItem('Unindent', 'UNINDENT_ScriptingCmd', 'Shift+Tab', 'format'),
  menuSeparator(),
  menuItem('Fold All', 'FOLDALL_ScriptingCmd', null, 'folding', {
    icon: '/studio-icons/ctx_collapseall.png',
  }),
  menuItem('Unfold All', 'UNFOLDALL_ScriptingCmd', null, 'folding', {
    icon: '/studio-icons/ctx_expandall.png',
  }),
  menuSeparator(),
  menuItem('Toggle Breakpoint', 'toggleBreakpointAction', 'F9', 'debug', {
    icon: '/studio-icons/ctx_breakpoint.png',
  }),
  menuItem('Run Script', 'executeScriptAction', null, 'debug', {
    icon: '/studio-icons/ribbon_runscript_16.png',
  }),
  menuItem('Script Analysis', 'toggleScriptAnalysisDockAction', null, 'debug', {
    icon: '/studio-icons/ribbon_scriptanalysis_16.png',
  }),
  menuItem('Word Wrap', 'toggleWordWrapAction', 'Alt+Z', 'view', {
    checkable: true,
  }),
];

/**
 * Studio 0.751 Output panel right-click context menu.
 */
export const OUTPUT_CONTEXT_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Copy', 'outputCopyAction', 'Ctrl+C', 'edit', {
    icon: '/studio-icons/ribbon_copy_16.png',
    enabledWhen: 'hasOutputText',
  }),
  menuItem('Select All', 'outputSelectAllAction', 'Ctrl+A', 'edit', {
    icon: '/studio-icons/ribbon_selectall_16.png',
    enabledWhen: 'hasOutputText',
  }),
  menuSeparator(),
  menuItem('Clear Output', 'clearOutputAction', 'Ctrl+K', 'edit', {
    icon: '/studio-icons/ctx_clear.png',
    enabledWhen: 'hasOutputText',
  }),
  menuSeparator(),
  menuItem('Show Context', 'outputToggleContextAction', null, 'view', {
    icon: '/studio-icons/ribbon_output_16.png',
    checkable: true,
  }),
  menuItem('Show Timestamp', 'outputToggleTimestampAction', null, 'view', {
    checkable: true,
  }),
  menuItem('Word Wrap', 'outputToggleWordWrapAction', null, 'view', {
    checkable: true,
  }),
];

/**
 * Studio 0.751 Properties panel right-click context menu.
 */
export const PROPERTIES_CONTEXT_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Copy Value', 'copyPropertyValueAction', 'Ctrl+C', 'edit', {
    icon: '/studio-icons/ribbon_copy_16.png',
    enabledWhen: 'hasPropertyTarget',
  }),
  menuItem('Paste Value', 'pastePropertyValueAction', 'Ctrl+V', 'edit', {
    icon: '/studio-icons/ribbon_paste_16.png',
    enabledWhen: 'hasPropertyTarget',
  }),
  menuItem('Reset Property', 'resetPropertyValueAction', null, 'edit', {
    enabledWhen: 'hasPropertyTarget',
  }),
  menuSeparator(),
  menuItem('Add Tag...', 'ObjectTagAdd', null, 'metadata', {
    icon: '/studio-icons/ribbon_tageditor_16.png',
    enabledWhen: 'hasSelection',
  }),
  menuItem('Remove Tag...', 'ObjectTagRemove', null, 'metadata', {
    enabledWhen: 'hasSelection',
  }),
  menuItem('Show in Explorer', 'toggleObjectExplorerDockAction', null, 'inspect', {
    icon: '/studio-icons/ribbon_explorer_16.png',
    enabledWhen: 'hasSelection',
  }),
  menuSeparator(),
  menuItem('Collapse All Categories', 'collapseAllPropertyCategoriesAction', null, 'tree', {
    icon: '/studio-icons/ctx_collapseall.png',
  }),
  menuItem('Expand All Categories', 'expandAllPropertyCategoriesAction', null, 'tree', {
    icon: '/studio-icons/ctx_expandall.png',
  }),
];

/**
 * Studio 0.751 Toolbox panel right-click context menu.
 */
export const TOOLBOX_CONTEXT_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Insert Asset', 'insertToolboxAssetAction', null, 'insert', {
    icon: '/studio-icons/ribbon_insertobject_16.png',
    enabledWhen: 'hasAssetTarget',
  }),
  menuItem('Insert Model', 'insertModelAction', null, 'insert', {
    icon: '/studio-icons/ribbon_import_model_16.png',
    enabledWhen: 'hasAssetTarget',
  }),
  menuItem('Insert Part', 'PartLargeAction', null, 'insert', {
    icon: '/studio-icons/ribbon_part_block_16.png',
  }),
  menuItem('Insert Script', 'insertScriptAction', null, 'insert', {
    icon: '/studio-icons/ribbon_script_16.png',
  }),
  menuSeparator(),
  menuItem('Copy Asset ID', 'copyAction', 'Ctrl+C', 'edit', {
    icon: '/studio-icons/ribbon_copy_16.png',
    enabledWhen: 'hasAssetTarget',
  }),
  menuSeparator(),
  menuItem('Open Asset Manager', 'toggleAssetManagerDockAction', null, 'window', {
    icon: '/studio-icons/ribbon_assetmanager_16.png',
  }),
  menuItem('Refresh Toolbox', 'luaToolboxAction', null, 'view', {
    icon: '/studio-icons/ctx_refresh.png',
  }),
];

/**
 * Studio 0.751 Asset Manager panel right-click context menu.
 */
export const ASSET_MANAGER_CONTEXT_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Insert into Workspace', 'insertToolboxAssetAction', null, 'insert', {
    icon: '/studio-icons/ribbon_insertobject_16.png',
    enabledWhen: 'hasAssetTarget',
  }),
  menuItem('Import 3D / Mesh...', 'meshImporterAction', null, 'import', {
    icon: '/studio-icons/ribbon_import_16.png',
  }),
  menuItem('Import Animated Image...', 'animatedImageImporterAction', null, 'import', {
    icon: '/studio-icons/ribbon_import_16.png',
  }),
  menuItem('Insert from File...', 'insertIntoFileAction', null, 'import', {
    icon: '/studio-icons/ribbon_import_model_16.png',
  }),
  menuSeparator(),
  menuItem('Copy Asset ID', 'copyAction', 'Ctrl+C', 'edit', {
    icon: '/studio-icons/ribbon_copy_16.png',
    enabledWhen: 'hasAssetTarget',
  }),
  menuItem('Rename', 'renameObjectAction', 'F2', 'edit', {
    icon: '/studio-icons/material/Edit.png',
    enabledWhen: 'hasAssetTarget',
    protectedServiceBlocked: true,
  }),
  menuItem('Delete', 'deleteSelectedAction', 'Delete', 'edit', {
    icon: '/studio-icons/ctx_delete.png',
    enabledWhen: 'hasAssetTarget',
    protectedServiceBlocked: true,
  }),
  menuSeparator(),
  menuItem('Download Copy...', 'downloadPlaceCopyAction', null, 'export', {
    icon: '/studio-icons/ctx_download.png',
  }),
  menuItem('Open Toolbox', 'luaToolboxAction', null, 'window', {
    icon: '/studio-icons/ribbon_toolbox_16.png',
  }),
];

/**
 * Full Studio 0.751 context menu registry across all 7 panels.
 */
export const STUDIO_0751_CONTEXT_MENUS: Readonly<
  Record<StudioContextMenuPanelKey, readonly StudioContextMenuItem[]>
> = {
  explorer: EXPLORER_0751_CONTEXT_MENU,
  viewport: VIEWPORT_0751_CONTEXT_MENU,
  scriptEditor: SCRIPT_EDITOR_CONTEXT_MENU,
  output: OUTPUT_CONTEXT_MENU,
  properties: PROPERTIES_CONTEXT_MENU,
  toolbox: TOOLBOX_CONTEXT_MENU,
  assetManager: ASSET_MANAGER_CONTEXT_MENU,
};

/**
 * Returns the Studio 0.751 declarative context menu definition for a given panel.
 */
export function getStudio0751ContextMenu(
  panel: StudioContextMenuPanelKey
): readonly StudioContextMenuItem[] {
  return STUDIO_0751_CONTEXT_MENUS[panel];
}

export interface StudioContextMenuSelectionState {
  selectedCount: number;
  selectedPartCount?: number;
  hasGroupSelection?: boolean;
  hasUnionSelection?: boolean;
  /** True when the selection includes a PackageLink instance. */
  hasPackageSelection?: boolean;
  hasClipboard?: boolean;
  /** True when clipboard entries carry original parent/CFrame metadata for Paste at Original Location. */
  hasClipboardOrigin?: boolean;
  /** Class names of currently selected instances, used for root-service protection. */
  selectedClasses?: readonly string[];
  /** Explicit override when the caller already computed whether a root service is selected. */
  includesProtectedService?: boolean;
  /** True when Script Editor has a non-empty text selection. */
  hasTextSelection?: boolean;
  /** True when Output panel has at least one log entry / selectable text. */
  hasOutputText?: boolean;
  /** True when Properties panel right-click targeted a property row. */
  hasPropertyTarget?: boolean;
  /** True when Toolbox or Asset Manager right-click targeted an asset item. */
  hasAssetTarget?: boolean;
  /** True when the active document/editor is read-only (disables mutating edit verbs). */
  isReadOnly?: boolean;
  /** True when Undo stack has at least one entry (defaults to true if omitted). */
  canUndo?: boolean;
  /** True when Redo stack has at least one entry (defaults to true if omitted). */
  canRedo?: boolean;
  /** True when Play-Test or Run simulation is currently active. */
  isPlayMode?: boolean;
  /** True when an active Play-Test/Run simulation is currently paused. */
  isSimulationPaused?: boolean;
  /** Optional checked states keyed by actionId (for toggleable `checkable` items). */
  checkedActions?: Readonly<Record<string, boolean>>;
}

/**
 * Returns true if the selection state includes any protected root service.
 */
export function selectionHasProtectedRootService(
  selection: StudioContextMenuSelectionState
): boolean {
  if (selection.includesProtectedService) return true;
  if (!selection.selectedClasses || selection.selectedClasses.length === 0) return false;
  for (let i = 0; i < selection.selectedClasses.length; i++) {
    if (isProtectedRootService(selection.selectedClasses[i])) return true;
  }
  return false;
}

const PASTE_ACTIONS: ReadonlySet<string> = new Set([
  'pasteAction',
  'pasteIntoAction',
  'pasteAtOriginalLocationAction',
  'pasteIntoAtOriginalLocationAction',
  'pastePropertyValueAction',
]);

const PASTE_ORIGIN_ACTIONS: ReadonlySet<string> = new Set([
  'pasteAtOriginalLocationAction',
  'pasteIntoAtOriginalLocationAction',
]);

const READONLY_BLOCKED_ACTIONS: ReadonlySet<string> = new Set([
  'undoAction',
  'redoAction',
  'cutAction',
  'pasteAction',
  'pasteIntoAction',
  'pasteAtOriginalLocationAction',
  'pasteIntoAtOriginalLocationAction',
  'pastePropertyValueAction',
  'resetPropertyValueAction',
  'duplicateSelectionAction',
  'deleteSelectedInstanceAction',
  'deleteSelectedAction',
  'renameObjectAction',
  'TOGGLECOMMENT_ScriptingCmd',
  'FORMATSEL_ScriptingCmd',
  'FORMATALL_ScriptingCmd',
  'INDENT_ScriptingCmd',
  'UNINDENT_ScriptingCmd',
  'scriptMenuReplaceAction',
]);

/**
 * Evaluates whether a Studio 0.751 / 0.578 context menu item should be enabled
 * for the given selection/clipboard/root-service state. Separators are always disabled.
 */
export function isContextMenuItemEnabled(
  item: StudioContextMenuItem,
  selection: StudioContextMenuSelectionState
): boolean {
  if (item.separator) return false;
  if (!item.enabled) return false;

  const hasSubmenu = Boolean(item.submenu && item.submenu.length > 0);
  if (!item.actionId && !hasSubmenu) return false;

  const actionId = item.actionId;
  if (selection.isReadOnly && actionId && READONLY_BLOCKED_ACTIONS.has(actionId)) {
    return false;
  }

  // Root-service protection: block destructive/reparenting actions when any
  // protected DataModel service (e.g. Workspace, Lighting, ServerScriptService) is selected.
  if (selectionHasProtectedRootService(selection)) {
    if (
      item.protectedServiceBlocked ||
      (actionId !== null && ROOT_SERVICE_BLOCKED_ACTIONS.has(actionId))
    ) {
      return false;
    }
  }

  if (actionId && PASTE_ACTIONS.has(actionId) && selection.hasClipboard === false) {
    return false;
  }
  if (
    actionId &&
    PASTE_ORIGIN_ACTIONS.has(actionId) &&
    (selection.hasClipboard === false || selection.hasClipboardOrigin === false)
  ) {
    return false;
  }

  const count = Math.max(0, finiteOr(selection.selectedCount, 0));
  const partCount = Math.max(
    0,
    selection.selectedPartCount !== undefined
      ? finiteOr(selection.selectedPartCount, count)
      : count
  );
  switch (item.enabledWhen) {
    case 'hasSelection':
      return count > 0;
    case 'singleSelection':
      return count === 1;
    case 'hasPartSelection':
      return partCount > 0;
    case 'multiPartSelection':
      return partCount >= 2;
    case 'hasGroupSelection':
      return Boolean(selection.hasGroupSelection);
    case 'hasUnionSelection':
      return Boolean(selection.hasUnionSelection);
    case 'hasPackageSelection':
      return Boolean(selection.hasPackageSelection);
    case 'hasClipboard':
      return selection.hasClipboard !== false;
    case 'hasClipboardOrigin':
      return selection.hasClipboard !== false && selection.hasClipboardOrigin !== false;
    case 'hasTextSelection':
      return selection.hasTextSelection !== undefined
        ? Boolean(selection.hasTextSelection)
        : count > 0;
    case 'hasOutputText':
      return selection.hasOutputText !== false;
    case 'hasPropertyTarget':
      return selection.hasPropertyTarget !== undefined
        ? Boolean(selection.hasPropertyTarget)
        : count > 0;
    case 'hasAssetTarget':
      return selection.hasAssetTarget !== false;
    case 'canUndo':
      return selection.canUndo !== false;
    case 'canRedo':
      return selection.canRedo !== false;
    case 'isEditMode':
      return !selection.isPlayMode;
    case 'isPlayMode':
      return Boolean(selection.isPlayMode);
    case 'isPlayPaused':
      return Boolean(selection.isPlayMode && selection.isSimulationPaused);
    case 'isPlayRunning':
      return Boolean(selection.isPlayMode && !selection.isSimulationPaused);
    case 'always':
    case undefined:
      return true;
  }
}

/**
 * Returns a copy of a menu definition with `enabled` (and `checked` for
 * checkable items, recursively through submenus) resolved against the current
 * selection/clipboard state without mutating the registry constants.
 */
export function resolveContextMenuItems(
  menu: readonly StudioContextMenuItem[],
  selection: StudioContextMenuSelectionState
): StudioContextMenuItem[] {
  return menu.map((item) => {
    const resolvedSubmenu = item.submenu
      ? resolveContextMenuItems(item.submenu, selection)
      : undefined;
    let enabled = isContextMenuItemEnabled(item, selection);
    if (enabled && resolvedSubmenu && !item.actionId) {
      const hasEnabledChild = resolvedSubmenu.some((child) => !child.separator && child.enabled);
      if (!hasEnabledChild) {
        enabled = false;
      }
    }
    const checked =
      item.checkable && item.actionId && selection.checkedActions
        ? Boolean(selection.checkedActions[item.actionId])
        : item.checked;
    const blockedByRootService =
      !enabled &&
      selectionHasProtectedRootService(selection) &&
      (Boolean(item.protectedServiceBlocked) ||
        (item.actionId !== null && ROOT_SERVICE_BLOCKED_ACTIONS.has(item.actionId)));
    const gatedReason =
      item.gatedReason ??
      (blockedByRootService ? 'Protected root service cannot be modified.' : undefined);
    return {
      ...item,
      enabled,
      ...(resolvedSubmenu !== undefined ? { submenu: resolvedSubmenu } : {}),
      ...(checked !== undefined ? { checked } : {}),
      ...(gatedReason !== undefined ? { gatedReason } : {}),
    };
  });
}

function normalizeSpecEntry(
  menu: StudioContextMenuKey,
  entry: StudioContextMenuSpecEntry,
  index: number
): StudioContextMenuEntryRef {
  if (entry?.kind === 'separator') {
    return {
      menu,
      index,
      kind: 'separator',
      actionId: null,
      label: '',
      shortcut: null,
    };
  }
  return {
    menu,
    index,
    kind: 'item',
    actionId: entry?.actionId ?? null,
    label: entry?.label ?? '',
    shortcut: entry?.shortcut ?? null,
  };
}

function normalizeRegistryEntry(
  menu: StudioContextMenuKey,
  entry: StudioContextMenuItem,
  index: number
): StudioContextMenuEntryRef {
  return {
    menu,
    index,
    kind: entry.separator ? 'separator' : 'item',
    actionId: entry.separator ? null : entry.actionId,
    label: entry.separator ? '' : entry.label,
    shortcut: entry.separator ? null : entry.shortcut,
  };
}

function entrySignature(ref: StudioContextMenuEntryRef): string {
  return `${ref.index}|${ref.kind}|${ref.actionId ?? ''}|${ref.label}|${ref.shortcut ?? ''}`;
}

function diffMenuBucket(
  menu: StudioContextMenuKey,
  specEntries: readonly StudioContextMenuSpecEntry[],
  regEntries: readonly StudioContextMenuItem[]
): StudioContextMenuBucketDelta {
  const specRefs = specEntries.map((entry, idx) => normalizeSpecEntry(menu, entry, idx));
  const regRefs = regEntries.map((entry, idx) => normalizeRegistryEntry(menu, entry, idx));

  const regSigs = new Set(regRefs.map(entrySignature));
  const specSigs = new Set(specRefs.map(entrySignature));

  const missing = specRefs.filter((ref) => !regSigs.has(entrySignature(ref)));
  const extra = regRefs.filter((ref) => !specSigs.has(entrySignature(ref)));

  return {
    specCount: specRefs.length,
    registryCount: regRefs.length,
    missingCount: missing.length,
    extraCount: extra.length,
    missing,
    extra,
  };
}

/**
 * Compares STUDIO_CONTEXT_MENUS against an injected docs/studio-0578-ida-ui-spec.json
 * payload. The spec JSON must be passed by the caller so this module remains
 * browser-safe and side-effect free at import time (no filesystem or network I/O).
 * Checks exact order, kind (item vs separator), actionId, label, and shortcut.
 */
export function getContextMenuSpecDelta(
  spec: StudioContextMenuSpecInput
): StudioContextMenuSpecDelta {
  const explorerRightClick = diffMenuBucket(
    'explorerRightClick',
    spec?.contextMenus?.explorerRightClick ?? [],
    EXPLORER_RIGHT_CLICK_MENU
  );
  const viewportRightClick = diffMenuBucket(
    'viewportRightClick',
    spec?.contextMenus?.viewportRightClick ?? [],
    VIEWPORT_RIGHT_CLICK_MENU
  );

  return {
    specTotal: explorerRightClick.specCount + viewportRightClick.specCount,
    registryTotal: explorerRightClick.registryCount + viewportRightClick.registryCount,
    missing: explorerRightClick.missingCount + viewportRightClick.missingCount,
    extra: explorerRightClick.extraCount + viewportRightClick.extraCount,
    explorerRightClick,
    viewportRightClick,
  };
}

// ---------------------------------------------------------------------------
// Studio 0.751 Menu Normalization, Positioning, Keyboard/IME & WAI-ARIA Popup
// ---------------------------------------------------------------------------

/**
 * Recursively searches a context menu (including cascading submenus) for an
 * item matching `actionId` or its canonical Studio 0.751 alias.
 */
export function findContextMenuItemByActionId(
  items: readonly StudioContextMenuItem[],
  actionId: string
): StudioContextMenuItem | null {
  if (!actionId) return null;
  const canonical = resolveCanonicalActionId(actionId);
  for (let i = 0; i < items.length; i++) {
    const it = items[i];
    if (it.separator) continue;
    if (
      it.actionId === actionId ||
      it.actionId === canonical ||
      (it.actionId !== null && resolveCanonicalActionId(it.actionId) === canonical)
    ) {
      return it;
    }
    if (it.submenu && it.submenu.length > 0) {
      const found = findContextMenuItemByActionId(it.submenu, actionId);
      if (found) return found;
    }
  }
  return null;
}

/**
 * Strips leading/trailing separators and collapses consecutive separators
 * recursively so filtered or empty sections never render double dividers.
 */
export function normalizeContextMenuItems(
  items: readonly StudioContextMenuItem[]
): StudioContextMenuItem[] {
  const out: StudioContextMenuItem[] = [];
  for (let i = 0; i < items.length; i++) {
    const raw = items[i];
    if (raw.separator) {
      if (out.length === 0 || out[out.length - 1].separator) continue;
      out.push(raw);
      continue;
    }
    if (raw.submenu) {
      const normalizedSub = normalizeContextMenuItems(raw.submenu);
      if (!raw.actionId && normalizedSub.length === 0) continue;
      out.push({ ...raw, submenu: normalizedSub });
    } else {
      out.push(raw);
    }
  }
  while (out.length > 0 && out[out.length - 1].separator) {
    out.pop();
  }
  return out;
}

export interface ContextMenuPositionResult {
  left: number;
  top: number;
  maxHeight: number | null;
  overflowY: boolean;
  flippedX: boolean;
  flippedY: boolean;
}

export interface ContextMenuRectLike {
  left: number;
  top: number;
  right: number;
  bottom: number;
  width?: number;
  height?: number;
}

function finiteOr(value: number, fallback: number): number {
  return typeof value === 'number' && Number.isFinite(value) ? value : fallback;
}

/**
 * Computes viewport-clamped coordinates for a root context menu popup.
 * Flips left/up when overflowing the right/bottom edge and clamps cleanly when
 * the viewport is narrower/shorter than the menu, reporting `maxHeight` + `overflowY`
 * so tall menus scroll instead of clipping off-screen.
 */
export function computeContextMenuPosition(
  anchorX: number,
  anchorY: number,
  menuWidth: number,
  menuHeight: number,
  viewportWidth: number,
  viewportHeight: number,
  margin = 6
): ContextMenuPositionResult {
  const m = Math.max(0, finiteOr(margin, 6));
  const vw = Math.max(0, finiteOr(viewportWidth, 0));
  const vh = Math.max(0, finiteOr(viewportHeight, 0));
  const mw = Math.max(0, finiteOr(menuWidth, 0));
  const mh = Math.max(0, finiteOr(menuHeight, 0));
  const x = finiteOr(anchorX, m);
  const y = finiteOr(anchorY, m);

  const availW = Math.max(0, vw - m * 2);
  const availH = Math.max(0, vh - m * 2);

  let left = x;
  let flippedX = false;
  if (vw > 0 && left + mw > vw - m) {
    if (x - mw >= m) {
      left = x - mw;
      flippedX = true;
    } else {
      left = Math.max(m, vw - m - mw);
    }
  }
  if (left < m) left = m;
  if (vw > 0 && mw <= availW && left + mw > vw - m) {
    left = vw - m - mw;
  }

  let top = y;
  let flippedY = false;
  const overflowY = vh > 0 && availH > 0 && mh > availH;
  const effectiveH = overflowY ? availH : mh;

  if (vh > 0 && top + effectiveH > vh - m) {
    if (!overflowY && y - effectiveH >= m) {
      top = y - effectiveH;
      flippedY = true;
    } else {
      top = Math.max(m, vh - m - effectiveH);
    }
  }
  if (top < m) top = m;
  if (vh > 0 && effectiveH <= availH && top + effectiveH > vh - m) {
    top = vh - m - effectiveH;
  }

  return {
    left: Math.round(left),
    top: Math.round(top),
    maxHeight: overflowY ? Math.max(48, Math.floor(availH)) : null,
    overflowY,
    flippedX,
    flippedY,
  };
}

/**
 * Computes viewport-clamped coordinates for a cascading submenu anchored to a
 * parent menuitem's bounding rect. Opens to the right by default and flips left
 * when overflowing the right viewport edge.
 */
export function computeSubmenuPosition(
  parentRect: ContextMenuRectLike,
  submenuWidth: number,
  submenuHeight: number,
  viewportWidth: number,
  viewportHeight: number,
  opts?: { margin?: number; overlap?: number; paddingTop?: number; preferLeft?: boolean }
): ContextMenuPositionResult {
  const m = Math.max(0, finiteOr(opts?.margin ?? 6, 6));
  const overlap = finiteOr(opts?.overlap ?? 4, 4);
  const paddingTop = finiteOr(opts?.paddingTop ?? 4, 4);
  const preferLeft = Boolean(opts?.preferLeft);
  const vw = Math.max(0, finiteOr(viewportWidth, 0));
  const vh = Math.max(0, finiteOr(viewportHeight, 0));
  const sw = Math.max(0, finiteOr(submenuWidth, 0));
  const sh = Math.max(0, finiteOr(submenuHeight, 0));
  const pLeft = finiteOr(parentRect?.left, m);
  const pRight = finiteOr(parentRect?.right, pLeft);
  const pTop = finiteOr(parentRect?.top, m);

  const availW = Math.max(0, vw - m * 2);
  const availH = Math.max(0, vh - m * 2);
  let left = preferLeft ? pLeft - sw + overlap : pRight - overlap;
  let flippedX = false;
  if (preferLeft) {
    if (left < m) {
      const rightCandidate = pRight - overlap;
      if (vw === 0 || rightCandidate + sw <= vw - m) {
        left = rightCandidate;
        flippedX = true;
      } else {
        left = m;
      }
    }
  } else if (vw > 0 && left + sw > vw - m) {
    const leftCandidate = pLeft - sw + overlap;
    if (leftCandidate >= m && leftCandidate + sw <= vw - m) {
      left = leftCandidate;
      flippedX = true;
    } else if (pLeft > vw - pRight) {
      left = Math.max(m, Math.min(leftCandidate, vw - m - sw));
      flippedX = true;
    } else {
      left = Math.max(m, vw - m - sw);
    }
  }
  if (left < m) left = m;
  if (vw > 0 && sw <= availW && left + sw > vw - m) {
    left = vw - m - sw;
  }

  const overflowY = vh > 0 && availH > 0 && sh > availH;
  const effectiveH = overflowY ? availH : sh;
  let top = pTop - paddingTop;
  let flippedY = false;
  if (vh > 0 && top + effectiveH > vh - m) {
    top = Math.max(m, vh - m - effectiveH);
    flippedY = true;
  }
  if (top < m) top = m;
  if (vh > 0 && effectiveH <= availH && top + effectiveH > vh - m) {
    top = vh - m - effectiveH;
  }

  return {
    left: Math.round(left),
    top: Math.round(top),
    maxHeight: overflowY ? Math.max(48, Math.floor(availH)) : null,
    overflowY,
    flippedX,
    flippedY,
  };
}

export interface KeyEventLike {
  key?: string;
  keyCode?: number;
  isComposing?: boolean;
  ctrlKey?: boolean;
  metaKey?: boolean;
  altKey?: boolean;
  shiftKey?: boolean;
}

/**
 * Returns true if a keyboard event is part of an active IME composition
 * (CJK/dead-key input) and must not trigger context menu navigation/type-ahead.
 */
export function isImeComposingKeyEvent(ev: KeyEventLike | null | undefined): boolean {
  if (!ev) return false;
  return ev.isComposing === true || ev.keyCode === 229 || ev.key === 'Process';
}

/**
 * Returns true if a keyboard event is the standard OS/WAI-ARIA context menu
 * trigger (`ContextMenu` key or `Shift+F10`), ignoring IME compositions.
 */
export function isContextMenuTriggerKeyEvent(ev: KeyEventLike | null | undefined): boolean {
  if (!ev || isImeComposingKeyEvent(ev)) return false;
  if (ev.key === 'ContextMenu') return true;
  return (
    ev.key === 'F10' &&
    ev.shiftKey === true &&
    !ev.ctrlKey &&
    !ev.metaKey &&
    !ev.altKey
  );
}

/**
 * Returns true if a context menu entry can receive roving focus / activation.
 */
export function isMenuItemFocusable(item: StudioContextMenuItem | null | undefined): boolean {
  if (!item || item.separator || !item.enabled) return false;
  return Boolean(item.actionId || (item.submenu && item.submenu.length > 0));
}

/**
 * Finds the first enabled, non-separator index in `items`, or `-1` if none.
 */
export function findFirstEnabledMenuIndex(items: readonly StudioContextMenuItem[]): number {
  for (let i = 0; i < items.length; i++) {
    if (isMenuItemFocusable(items[i])) return i;
  }
  return -1;
}

/**
 * Finds the last enabled, non-separator index in `items`, or `-1` if none.
 */
export function findLastEnabledMenuIndex(items: readonly StudioContextMenuItem[]): number {
  for (let i = items.length - 1; i >= 0; i--) {
    if (isMenuItemFocusable(items[i])) return i;
  }
  return -1;
}

/**
 * Advances focus by `delta` (`+1` or `-1`) with wrap-around, skipping separators
 * and disabled items. Returns `-1` if no item is focusable.
 */
export function findNextEnabledMenuIndex(
  items: readonly StudioContextMenuItem[],
  currentIndex: number,
  delta: 1 | -1
): number {
  const n = items.length;
  if (n === 0) return -1;
  const start =
    currentIndex < 0 || currentIndex >= n
      ? delta > 0
        ? 0
        : n - 1
      : (currentIndex + delta + n) % n;
  for (let step = 0; step < n; step++) {
    const idx = (start + step * delta + n * n) % n;
    if (isMenuItemFocusable(items[idx])) return idx;
  }
  return -1;
}

/**
 * Advances focus by up to `pageSize` enabled items in `direction` (`1` for
 * `PageDown`, `-1` for `PageUp`) without wrapping, clamping to the last/first
 * enabled item. Returns `-1` if no item is focusable.
 */
export function findPagedEnabledMenuIndex(
  items: readonly StudioContextMenuItem[],
  currentIndex: number,
  direction: 1 | -1,
  pageSize = 5
): number {
  const enabledIndices: number[] = [];
  for (let i = 0; i < items.length; i++) {
    if (isMenuItemFocusable(items[i])) enabledIndices.push(i);
  }
  if (enabledIndices.length === 0) return -1;
  const step = Math.max(1, Math.floor(finiteOr(pageSize, 5)));
  const pos = enabledIndices.indexOf(currentIndex);
  if (pos < 0) {
    return direction > 0 ? enabledIndices[0] : enabledIndices[enabledIndices.length - 1];
  }
  const nextPos = Math.max(0, Math.min(enabledIndices.length - 1, pos + direction * step));
  return enabledIndices[nextPos];
}

/**
 * Finds the next enabled item whose label starts with `query` (case-insensitive).
 * For single-character queries (or when `includeCurrent` is false), searches
 * forward from `currentIndex + 1` with wrap-around so repeated presses cycle.
 * For multi-character prefix refinement (`includeCurrent = true`), includes
 * `currentIndex` first so the active item stays selected while it still matches.
 */
export function findTypeAheadMenuIndex(
  items: readonly StudioContextMenuItem[],
  currentIndex: number,
  query: string,
  includeCurrent = false
): number {
  const needle = query.trim().toLowerCase();
  if (!needle || items.length === 0) return -1;
  const n = items.length;
  const start =
    currentIndex >= 0 && currentIndex < n
      ? includeCurrent
        ? currentIndex
        : (currentIndex + 1) % n
      : 0;
  for (let step = 0; step < n; step++) {
    const idx = (start + step) % n;
    const it = items[idx];
    if (!isMenuItemFocusable(it)) continue;
    if (it.label.trim().toLowerCase().startsWith(needle)) return idx;
  }
  return -1;
}

/**
 * Formats a human-readable Studio shortcut (e.g. `Ctrl+Shift+V`) into the
 * WAI-ARIA `aria-keyshortcuts` attribute format (`Control+Shift+V`).
 */
export function formatAriaKeyShortcuts(shortcut: string | null | undefined): string | null {
  if (!shortcut) return null;
  const trimmed = shortcut.trim();
  if (!trimmed) return null;
  return trimmed
    .split('+')
    .map((part) => {
      const p = part.trim();
      if (p === 'Ctrl') return 'Control';
      if (p === 'Cmd') return 'Meta';
      if (p === 'Option') return 'Alt';
      if (p === 'Del') return 'Delete';
      if (p === 'Esc') return 'Escape';
      if (p === 'Left') return 'ArrowLeft';
      if (p === 'Right') return 'ArrowRight';
      if (p === 'Up') return 'ArrowUp';
      if (p === 'Down') return 'ArrowDown';
      return p;
    })
    .join('+');
}

/**
 * Formats a canonical shortcut label (e.g. `Ctrl+Shift+V`) for display on
 * macOS (`Cmd+Shift+V`, `Option+Left`) vs Windows/Linux.
 */
export function formatShortcutForPlatform(
  shortcut: string | null | undefined,
  isMac = false
): string | null {
  if (!shortcut) return null;
  const trimmed = shortcut.trim();
  if (!trimmed) return null;
  if (!isMac) return trimmed;
  return trimmed
    .split('+')
    .map((part) => {
      const p = part.trim();
      if (p === 'Ctrl') return 'Cmd';
      if (p === 'Alt') return 'Option';
      return p;
    })
    .join('+');
}

export interface StudioContextMenuOpenOptions {
  /** Client X coordinate (optional when `anchorEl` is provided). */
  x?: number;
  /** Client Y coordinate (optional when `anchorEl` is provided). */
  y?: number;
  /** Optional anchor element for keyboard-triggered menus (`Shift+F10`/`ContextMenu`). */
  anchorEl?: HTMLElement | null;
  /** When true, immediately focuses the first enabled item on open (WAI-ARIA APG keyboard open). */
  initialFocusFirst?: boolean;
  /** Menu entries to display (will be normalized and optionally resolved). */
  items: readonly StudioContextMenuItem[];
  /** Optional selection state to resolve `enabled`/`checked` automatically. */
  selection?: StudioContextMenuSelectionState;
  /** Optional ARIA label for the root menu (`role="menu"`). */
  ariaLabel?: string;
  /** Optional panel/menu identifier stamped on `data-menu-id`. */
  menuId?: string;
  /** Optional host container (used to infer `ownerDocument` for popout windows). */
  container?: HTMLElement | null;
  /** Optional element that triggered the menu (restored on Escape/dismissal, also infers `ownerDocument`). */
  returnFocusTo?: HTMLElement | null;
  /** Viewport edge clamping margin in px (default 6). */
  margin?: number;
  /** When true, displays macOS shortcut labels (`Cmd`/`Option`). */
  isMac?: boolean;
  /** Invoked when an enabled leaf item is selected via click or keyboard. */
  onSelect: (actionId: string, item: StudioContextMenuItem) => void;
  /** Invoked whenever the menu closes. */
  onClose?: () => void;
}

/**
 * Canonical WAI-ARIA labels for each Studio 0.751 panel context menu.
 */
export const STUDIO_0751_PANEL_ARIA_LABELS: Readonly<Record<StudioContextMenuPanelKey, string>> = {
  explorer: 'Explorer Context Menu',
  viewport: 'Viewport Context Menu',
  scriptEditor: 'Script Editor Context Menu',
  output: 'Output Context Menu',
  properties: 'Properties Context Menu',
  toolbox: 'Toolbox Context Menu',
  assetManager: 'Asset Manager Context Menu',
};

/**
 * Computes a clean viewport anchor `(x, y)` for keyboard-triggered context menus
 * (`Shift+F10` or `ContextMenu` key) from a focused element's bounding rect.
 */
export function computeKeyboardContextMenuAnchor(
  targetEl: { getBoundingClientRect?: () => ContextMenuRectLike } | null | undefined,
  fallbackX = 24,
  fallbackY = 24
): { x: number; y: number } {
  if (!targetEl || typeof targetEl.getBoundingClientRect !== 'function') {
    return { x: Math.round(finiteOr(fallbackX, 24)), y: Math.round(finiteOr(fallbackY, 24)) };
  }
  const rect = targetEl.getBoundingClientRect();
  const left = finiteOr(rect.left, fallbackX);
  const right = finiteOr(rect.right, left);
  const top = finiteOr(rect.top, fallbackY);
  const bottom = finiteOr(rect.bottom, top);
  const width = Math.max(0, right - left);
  const height = Math.max(0, bottom - top);
  if (width === 0 && height === 0 && left === 0 && top === 0) {
    return { x: Math.round(finiteOr(fallbackX, 24)), y: Math.round(finiteOr(fallbackY, 24)) };
  }
  return {
    x: Math.round(left + Math.min(24, width / 2)),
    y: Math.round(top + Math.min(24, height)),
  };
}

export interface StudioContextMenuPanelOpenOptions
  extends Omit<StudioContextMenuOpenOptions, 'items' | 'ariaLabel' | 'menuId'> {
  ariaLabel?: string;
}

export interface StudioContextMenuController {
  open: (opts: StudioContextMenuOpenOptions) => void;
  openPanel: (panel: StudioContextMenuPanelKey, opts: StudioContextMenuPanelOpenOptions) => void;
  close: (restoreFocus?: boolean) => void;
  isOpen: () => boolean;
  getOpenDepth: () => number;
  getActiveMenuElement: () => HTMLElement | null;
  destroy: () => void;
}

function isElementNode(node: unknown): node is HTMLElement {
  return Boolean(node && typeof node === 'object' && (node as { nodeType?: number }).nodeType === 1);
}

function isRtlDocument(doc: Document | null, host?: HTMLElement | null): boolean {
  if (host) {
    const dirEl =
      typeof host.closest === 'function' ? host.closest('[dir]') : null;
    const rawHostDir =
      dirEl && typeof dirEl.getAttribute === 'function'
        ? dirEl.getAttribute('dir')
        : typeof host.getAttribute === 'function'
          ? host.getAttribute('dir')
          : null;
    const normalized = rawHostDir ? rawHostDir.trim().toLowerCase() : '';
    if (normalized === 'rtl') return true;
    if (normalized === 'ltr') return false;
  }
  if (!doc) return false;
  const docDir = typeof doc.dir === 'string' ? doc.dir.trim().toLowerCase() : '';
  if (docDir === 'rtl') return true;
  if (docDir === 'ltr') return false;
  const rootDir =
    typeof doc.documentElement?.getAttribute === 'function'
      ? doc.documentElement.getAttribute('dir')
      : null;
  return rootDir ? rootDir.trim().toLowerCase() === 'rtl' : false;
}

let contextMenuUidCounter = 0;

/**
 * Creates an `ownerDocument`-safe, popout-window-safe, WAI-ARIA compliant
 * Roblox Studio 0.751 context menu popup controller with cascading submenus,
 * IME-safe keyboard navigation + type-ahead, viewport clamping, and deterministic
 * zero-leak listener cleanup.
 */
export function createStudioContextMenuController(): StudioContextMenuController {
  interface OpenMenuLevel {
    el: HTMLElement;
    items: StudioContextMenuItem[];
    rowEls: Array<HTMLElement | null>;
    activeIndex: number;
    parentRowEl: HTMLElement | null;
  }

  let destroyed = false;
  let levels: OpenMenuLevel[] = [];
  let activeDoc: Document | null = null;
  let activeWin: Window | null = null;
  let activeReturnFocusTo: HTMLElement | null = null;
  let activeOnSelect: ((actionId: string, item: StudioContextMenuItem) => void) | null = null;
  let activeOnClose: (() => void) | null = null;
  let activeMargin = 6;
  let activeIsMac = false;
  let activeIsRtl = false;
  let cleanups: Array<() => void> = [];
  let hoverTimer: ReturnType<typeof setTimeout> | null = null;
  let typeAheadBuffer = '';
  let typeAheadTimer: ReturnType<typeof setTimeout> | null = null;

  function scheduleTimer(fn: () => void, ms: number): ReturnType<typeof setTimeout> {
    if (activeWin && typeof activeWin.setTimeout === 'function') {
      return activeWin.setTimeout(fn, ms);
    }
    return setTimeout(fn, ms);
  }

  function cancelTimer(id: ReturnType<typeof setTimeout>): void {
    if (activeWin && typeof activeWin.clearTimeout === 'function') {
      activeWin.clearTimeout(id);
      return;
    }
    clearTimeout(id);
  }

  function clearHoverTimer(): void {
    if (hoverTimer !== null) {
      cancelTimer(hoverTimer);
      hoverTimer = null;
    }
  }

  function clearTypeAhead(): void {
    typeAheadBuffer = '';
    if (typeAheadTimer !== null) {
      cancelTimer(typeAheadTimer);
      typeAheadTimer = null;
    }
  }

  function closeLevelsFrom(fromLevel: number): void {
    clearHoverTimer();
    while (levels.length > fromLevel) {
      const popped = levels.pop()!;
      if (popped.parentRowEl) {
        popped.parentRowEl.setAttribute('aria-expanded', 'false');
        popped.parentRowEl.removeAttribute('aria-controls');
      }
      if (popped.el.parentNode) {
        popped.el.parentNode.removeChild(popped.el);
      }
    }
  }

  function cleanupListeners(): void {
    clearHoverTimer();
    clearTypeAhead();
    const toRun = cleanups;
    cleanups = [];
    for (let i = 0; i < toRun.length; i++) {
      try {
        toRun[i]();
      } catch {
        // Ignore teardown errors on already-closed popout windows.
      }
    }
  }

  function close(restoreFocus = false): void {
    const wasOpen = levels.length > 0;
    const onClose = activeOnClose;
    const focusTarget = restoreFocus ? activeReturnFocusTo : null;

    closeLevelsFrom(0);
    cleanupListeners();

    activeDoc = null;
    activeWin = null;
    activeReturnFocusTo = null;
    activeOnSelect = null;
    activeOnClose = null;
    activeIsMac = false;
    activeIsRtl = false;

    if (focusTarget && focusTarget.isConnected && typeof focusTarget.focus === 'function') {
      try {
        focusTarget.focus();
      } catch {
        // Ignore focus errors if element is not focusable.
      }
    }
    if (wasOpen && onClose) {
      onClose();
    }
  }

  function setLevelActiveIndex(levelIdx: number, itemIdx: number, focusRow = true): void {
    const level = levels[levelIdx];
    if (!level) return;
    if (level.activeIndex >= 0 && level.rowEls[level.activeIndex]) {
      level.rowEls[level.activeIndex]!.classList.remove('is-active');
    }
    level.activeIndex = itemIdx;
    const row = itemIdx >= 0 ? level.rowEls[itemIdx] : null;
    if (row) {
      row.classList.add('is-active');
      if (row.id) {
        level.el.setAttribute('aria-activedescendant', row.id);
      }
      if (focusRow && typeof row.focus === 'function') {
        try {
          row.focus();
        } catch {
          // Ignore focus errors in minimal DOM environments.
        }
      }
      if (focusRow && typeof row.scrollIntoView === 'function') {
        try {
          row.scrollIntoView({ block: 'nearest' });
        } catch {
          // Ignore scrollIntoView errors in minimal DOM environments.
        }
      }
    } else {
      level.el.removeAttribute('aria-activedescendant');
    }
  }

  function invokeItem(item: StudioContextMenuItem): void {
    if (!isMenuItemFocusable(item) || !item.actionId) return;
    const cb = activeOnSelect;
    const actionId = item.actionId;
    close(false);
    cb?.(actionId, item);
  }

  function getViewportSize(doc: Document, win: Window | null): { w: number; h: number } {
    const w =
      (win && Number.isFinite(win.innerWidth) && win.innerWidth > 0 ? win.innerWidth : 0) ||
      doc.documentElement?.clientWidth ||
      1280;
    const h =
      (win && Number.isFinite(win.innerHeight) && win.innerHeight > 0 ? win.innerHeight : 0) ||
      doc.documentElement?.clientHeight ||
      720;
    return { w, h };
  }

  function openSubmenuForRow(levelIdx: number, itemIdx: number, focusFirst: boolean): void {
    const level = levels[levelIdx];
    if (!level) return;
    const item = level.items[itemIdx];
    const rowEl = level.rowEls[itemIdx];
    if (!item || !item.submenu || item.submenu.length === 0 || !item.enabled || !rowEl) return;
    if (!activeDoc) return;

    // Avoid tearing down and flickering if this exact submenu is already open.
    if (levels[levelIdx + 1]?.parentRowEl === rowEl) {
      if (focusFirst) {
        const existingSub = levels[levelIdx + 1];
        const idx =
          existingSub.activeIndex >= 0
            ? existingSub.activeIndex
            : findFirstEnabledMenuIndex(existingSub.items);
        if (idx >= 0) setLevelActiveIndex(levelIdx + 1, idx, true);
      }
      return;
    }

    closeLevelsFrom(levelIdx + 1);
    clearTypeAhead();
    const normalizedSub = normalizeContextMenuItems(item.submenu);
    if (normalizedSub.length === 0) return;

    const host = level.el.parentElement ?? activeDoc.body ?? activeDoc.documentElement;
    if (!host || !host.isConnected) return;

    const subEl = buildMenuElement(
      activeDoc,
      normalizedSub,
      levelIdx + 1,
      item.label,
      item.id ?? undefined,
      rowEl
    );
    host.appendChild(subEl);
    rowEl.setAttribute('aria-expanded', 'true');
    if (subEl.id) {
      rowEl.setAttribute('aria-controls', subEl.id);
    }

    const vp = getViewportSize(activeDoc, activeWin);
    const parentRect = rowEl.getBoundingClientRect();
    const subRect = subEl.getBoundingClientRect();
    const pos = computeSubmenuPosition(
      parentRect,
      subRect.width || subEl.offsetWidth || 180,
      subRect.height || subEl.offsetHeight || normalizedSub.length * 24,
      vp.w,
      vp.h,
      { margin: activeMargin, preferLeft: activeIsRtl }
    );
    subEl.style.left = `${pos.left}px`;
    subEl.style.top = `${pos.top}px`;
    if (pos.overflowY && pos.maxHeight !== null) {
      subEl.style.maxHeight = `${pos.maxHeight}px`;
      subEl.style.overflowY = 'auto';
    }

    if (focusFirst) {
      const firstIdx = findFirstEnabledMenuIndex(normalizedSub);
      if (firstIdx >= 0) {
        setLevelActiveIndex(levelIdx + 1, firstIdx, true);
      }
    }
  }

  function buildMenuElement(
    doc: Document,
    items: readonly StudioContextMenuItem[],
    levelIdx: number,
    ariaLabel: string,
    menuId?: string,
    parentRowEl: HTMLElement | null = null
  ): HTMLElement {
    const normalized = normalizeContextMenuItems(items);
    const uidPrefix = `st-ctx-item-${++contextMenuUidCounter}`;
    const menuEl = doc.createElement('div');
    menuEl.id = `st-ctx-menu-${contextMenuUidCounter}`;
    menuEl.className = 'st-ctx-menu';
    menuEl.setAttribute('role', 'menu');
    menuEl.setAttribute('aria-label', ariaLabel.trim() || 'Context Menu');
    menuEl.setAttribute('aria-orientation', 'vertical');
    menuEl.setAttribute('tabindex', '-1');
    if (activeIsRtl) {
      menuEl.setAttribute('dir', 'rtl');
    }
    if (menuId) {
      if (levelIdx === 0) {
        menuEl.dataset.menuId = menuId;
      } else {
        menuEl.dataset.submenuId = menuId;
      }
    }
    menuEl.dataset.menuLevel = String(levelIdx);
    menuEl.style.position = 'fixed';
    menuEl.style.zIndex = String(10000 + levelIdx);
    // Preserve underlying Script Editor / Output text selection on primary click.
    menuEl.addEventListener('mousedown', (ev) => {
      ev.preventDefault();
    });
    // Cancel pending submenu hover timers when pointer exits the menu.
    menuEl.addEventListener('pointerleave', () => {
      clearHoverTimer();
    });

    const rowEls: Array<HTMLElement | null> = [];
    let setSize = 0;
    for (let i = 0; i < normalized.length; i++) {
      if (!normalized[i].separator) setSize++;
    }
    let posInSet = 0;

    for (let i = 0; i < normalized.length; i++) {
      const item = normalized[i];
      if (item.separator) {
        const sep = doc.createElement('div');
        sep.className = 'st-ctx-sep';
        sep.setAttribute('role', 'separator');
        menuEl.appendChild(sep);
        rowEls.push(null);
        continue;
      }

      posInSet++;
      const row = doc.createElement('div');
      row.id = `${uidPrefix}-${i}`;
      row.className = 'st-ctx-item';
      const isRadio = Boolean(item.radioGroup);
      const isCheckable = Boolean(item.checkable || isRadio);
      row.setAttribute(
        'role',
        isRadio ? 'menuitemradio' : item.checkable ? 'menuitemcheckbox' : 'menuitem'
      );
      row.setAttribute('aria-posinset', String(posInSet));
      row.setAttribute('aria-setsize', String(setSize));
      row.setAttribute('tabindex', '-1');
      if (item.actionId) row.dataset.actionId = item.actionId;
      if (item.radioGroup) row.dataset.radioGroup = item.radioGroup;
      if (isCheckable) {
        row.setAttribute('aria-checked', item.checked ? 'true' : 'false');
      }
      if (!item.enabled) {
        row.setAttribute('aria-disabled', 'true');
        row.classList.add('is-disabled');
        if (item.gatedReason) {
          row.setAttribute('title', item.gatedReason);
        }
      }
      const displayShortcut = formatShortcutForPlatform(item.shortcut, activeIsMac);
      const ariaShortcut = formatAriaKeyShortcuts(displayShortcut);
      if (ariaShortcut) {
        row.setAttribute('aria-keyshortcuts', ariaShortcut);
      }
      const hasSubmenu = Boolean(item.submenu && item.submenu.length > 0);
      if (hasSubmenu) {
        row.setAttribute('aria-haspopup', 'menu');
        row.setAttribute('aria-expanded', 'false');
      }

      const iconWrap = doc.createElement('span');
      iconWrap.className = 'st-ctx-icon';
      iconWrap.setAttribute('aria-hidden', 'true');
      if (isCheckable && item.checked) {
        iconWrap.textContent = isRadio ? '\u25CF' : '\u2713';
      } else if (item.icon) {
        const img = doc.createElement('img');
        img.src = item.icon;
        img.alt = '';
        img.width = 16;
        img.height = 16;
        img.draggable = false;
        iconWrap.appendChild(img);
      }
      row.appendChild(iconWrap);

      const labelEl = doc.createElement('span');
      labelEl.className = 'st-ctx-label';
      labelEl.textContent = item.label;
      row.appendChild(labelEl);

      if (displayShortcut) {
        const scEl = doc.createElement('span');
        scEl.className = 'st-ctx-shortcut';
        scEl.setAttribute('aria-hidden', 'true');
        scEl.textContent = displayShortcut;
        row.appendChild(scEl);
      } else if (hasSubmenu) {
        const arrowEl = doc.createElement('span');
        arrowEl.className = 'st-ctx-arrow';
        arrowEl.setAttribute('aria-hidden', 'true');
        arrowEl.textContent = activeIsRtl ? '\u25C2' : '\u25B8';
        row.appendChild(arrowEl);
      }

      const itemIndex = i;
      row.addEventListener('pointerenter', () => {
        clearHoverTimer();
        if (!isMenuItemFocusable(item)) {
          setLevelActiveIndex(levelIdx, -1, false);
          if (levels.length > levelIdx + 1) {
            hoverTimer = scheduleTimer(() => {
              closeLevelsFrom(levelIdx + 1);
            }, 120);
          }
          return;
        }
        setLevelActiveIndex(levelIdx, itemIndex, false);
        if (hasSubmenu) {
          hoverTimer = scheduleTimer(() => {
            openSubmenuForRow(levelIdx, itemIndex, false);
          }, 120);
        } else if (levels.length > levelIdx + 1) {
          hoverTimer = scheduleTimer(() => {
            closeLevelsFrom(levelIdx + 1);
          }, 120);
        }
      });

      row.addEventListener('click', (ev) => {
        ev.preventDefault();
        ev.stopPropagation();
        if (!isMenuItemFocusable(item)) return;
        if (hasSubmenu) {
          openSubmenuForRow(levelIdx, itemIndex, true);
        } else {
          invokeItem(item);
        }
      });

      menuEl.appendChild(row);
      rowEls.push(row);
    }

    levels.push({
      el: menuEl,
      items: normalized,
      rowEls,
      activeIndex: -1,
      parentRowEl,
    });

    return menuEl;
  }

  function handleKeyDown(ev: KeyboardEvent): void {
    if (levels.length === 0) return;
    if (!levels[0].el.isConnected) {
      close(false);
      return;
    }
    if (isImeComposingKeyEvent(ev)) return;
    clearHoverTimer();

    const topIdx = levels.length - 1;
    const level = levels[topIdx];

    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTypeAhead();
      if (topIdx > 0) {
        const parentIdx = topIdx - 1;
        closeLevelsFrom(topIdx);
        const parentLevel = levels[parentIdx];
        if (parentLevel && parentLevel.activeIndex >= 0) {
          setLevelActiveIndex(parentIdx, parentLevel.activeIndex, true);
        }
      } else {
        close(true);
      }
      return;
    }

    if (ev.ctrlKey || ev.metaKey || ev.altKey) return;

    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTypeAhead();
      const next = findNextEnabledMenuIndex(level.items, level.activeIndex, 1);
      if (next >= 0) setLevelActiveIndex(topIdx, next, true);
      return;
    }

    if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTypeAhead();
      const prev = findNextEnabledMenuIndex(level.items, level.activeIndex, -1);
      if (prev >= 0) setLevelActiveIndex(topIdx, prev, true);
      return;
    }

    if (ev.key === 'Home') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTypeAhead();
      const first = findFirstEnabledMenuIndex(level.items);
      if (first >= 0) setLevelActiveIndex(topIdx, first, true);
      return;
    }

    if (ev.key === 'End') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTypeAhead();
      const last = findLastEnabledMenuIndex(level.items);
      if (last >= 0) setLevelActiveIndex(topIdx, last, true);
      return;
    }

    if (ev.key === 'PageDown') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTypeAhead();
      const next = findPagedEnabledMenuIndex(level.items, level.activeIndex, 1, 5);
      if (next >= 0) setLevelActiveIndex(topIdx, next, true);
      return;
    }

    if (ev.key === 'PageUp') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTypeAhead();
      const prev = findPagedEnabledMenuIndex(level.items, level.activeIndex, -1, 5);
      if (prev >= 0) setLevelActiveIndex(topIdx, prev, true);
      return;
    }

    const openSubmenuKey = activeIsRtl ? 'ArrowLeft' : 'ArrowRight';
    const closeSubmenuKey = activeIsRtl ? 'ArrowRight' : 'ArrowLeft';

    if (ev.key === openSubmenuKey) {
      if (level.activeIndex >= 0) {
        const activeItem = level.items[level.activeIndex];
        if (activeItem?.submenu && activeItem.submenu.length > 0 && activeItem.enabled) {
          ev.preventDefault();
          ev.stopPropagation();
          clearTypeAhead();
          openSubmenuForRow(topIdx, level.activeIndex, true);
        }
      }
      return;
    }

    if (ev.key === closeSubmenuKey) {
      if (topIdx > 0) {
        ev.preventDefault();
        ev.stopPropagation();
        clearTypeAhead();
        const parentIdx = topIdx - 1;
        closeLevelsFrom(topIdx);
        const parentLevel = levels[parentIdx];
        if (parentLevel && parentLevel.activeIndex >= 0) {
          setLevelActiveIndex(parentIdx, parentLevel.activeIndex, true);
        }
      }
      return;
    }

    if (ev.key === 'Enter' || (ev.key === ' ' && typeAheadBuffer.length === 0)) {
      ev.preventDefault();
      ev.stopPropagation();
      if (level.activeIndex >= 0) {
        const activeItem = level.items[level.activeIndex];
        if (activeItem && isMenuItemFocusable(activeItem)) {
          if (activeItem.submenu && activeItem.submenu.length > 0) {
            openSubmenuForRow(topIdx, level.activeIndex, true);
          } else {
            invokeItem(activeItem);
          }
        }
      }
      return;
    }

    if (ev.key === 'Tab') {
      close(false);
      return;
    }

    // Type-ahead: single printable character with no modifier keys
    if (ev.key.length === 1 && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
      ev.preventDefault();
      ev.stopPropagation();
      typeAheadBuffer += ev.key;
      if (typeAheadTimer !== null) cancelTimer(typeAheadTimer);
      typeAheadTimer = scheduleTimer(() => {
        typeAheadBuffer = '';
        typeAheadTimer = null;
      }, 500);

      const isRefining = typeAheadBuffer.length > 1;
      let match = findTypeAheadMenuIndex(
        level.items,
        level.activeIndex,
        typeAheadBuffer,
        isRefining
      );
      if (match < 0 && isRefining) {
        typeAheadBuffer = ev.key;
        match = findTypeAheadMenuIndex(level.items, level.activeIndex, typeAheadBuffer, false);
      }
      if (match >= 0) {
        setLevelActiveIndex(topIdx, match, true);
      }
    }
  }

  function open(opts: StudioContextMenuOpenOptions): void {
    if (destroyed) return;
    close(false);
    if (destroyed) return;

    const doc =
      opts.container?.ownerDocument ??
      opts.anchorEl?.ownerDocument ??
      opts.returnFocusTo?.ownerDocument ??
      (typeof globalThis !== 'undefined' ? (globalThis as { document?: Document }).document : undefined) ??
      null;
    if (!doc) return;

    const host = opts.container ?? doc.body ?? doc.documentElement;
    if (!host || !host.isConnected) return;

    const win = doc.defaultView ?? null;
    const resolvedItems = opts.selection
      ? resolveContextMenuItems(opts.items, opts.selection)
      : opts.items;
    const normalized = normalizeContextMenuItems(resolvedItems);
    if (normalized.length === 0) return;

    const fallbackAnchor = opts.anchorEl ? computeKeyboardContextMenuAnchor(opts.anchorEl) : null;
    const anchorX =
      typeof opts.x === 'number' && Number.isFinite(opts.x)
        ? opts.x
        : (fallbackAnchor?.x ?? 24);
    const anchorY =
      typeof opts.y === 'number' && Number.isFinite(opts.y)
        ? opts.y
        : (fallbackAnchor?.y ?? 24);

    const activeElFallback =
      isElementNode(doc.activeElement) &&
      doc.activeElement.isConnected &&
      doc.activeElement !== doc.body
        ? doc.activeElement
        : null;
    activeDoc = doc;
    activeWin = win;
    activeReturnFocusTo = opts.returnFocusTo ?? opts.anchorEl ?? activeElFallback;
    activeOnSelect = opts.onSelect;
    activeOnClose = opts.onClose ?? null;
    activeMargin = opts.margin ?? 6;
    activeIsMac = Boolean(opts.isMac);
    activeIsRtl = isRtlDocument(doc, host);

    const rootEl = buildMenuElement(
      doc,
      normalized,
      0,
      opts.ariaLabel ?? 'Context Menu',
      opts.menuId,
      null
    );
    host.appendChild(rootEl);

    const vp = getViewportSize(doc, win);
    const rect = rootEl.getBoundingClientRect();
    const pos = computeContextMenuPosition(
      anchorX,
      anchorY,
      rect.width || rootEl.offsetWidth || 200,
      rect.height || rootEl.offsetHeight || normalized.length * 24,
      vp.w,
      vp.h,
      activeMargin
    );
    rootEl.style.left = `${pos.left}px`;
    rootEl.style.top = `${pos.top}px`;
    if (pos.overflowY && pos.maxHeight !== null) {
      rootEl.style.maxHeight = `${pos.maxHeight}px`;
      rootEl.style.overflowY = 'auto';
    }

    if (opts.initialFocusFirst) {
      const firstIdx = findFirstEnabledMenuIndex(normalized);
      if (firstIdx >= 0) {
        setLevelActiveIndex(0, firstIdx, true);
      } else if (typeof rootEl.focus === 'function') {
        try {
          rootEl.focus();
        } catch {
          // Ignore focus errors in headless DOMs.
        }
      }
    } else if (typeof rootEl.focus === 'function') {
      try {
        rootEl.focus();
      } catch {
        // Ignore focus errors in headless DOMs.
      }
    }

    const isInsideAnyMenu = (target: EventTarget | null, ev?: Event): boolean => {
      if (ev && typeof ev.composedPath === 'function') {
        const path = ev.composedPath();
        for (let i = 0; i < path.length; i++) {
          const node = path[i];
          for (let j = 0; j < levels.length; j++) {
            if (node === levels[j].el) return true;
          }
        }
      }
      const el = isElementNode(target)
        ? target
        : target && typeof target === 'object' && 'parentElement' in target
          ? (target as { parentElement?: unknown }).parentElement
          : null;
      if (!isElementNode(el)) return false;
      for (let i = 0; i < levels.length; i++) {
        if (levels[i].el.contains(el)) return true;
      }
      return false;
    };

    const onPointerDown = (ev: Event): void => {
      if (!isInsideAnyMenu(ev.target, ev)) {
        close(false);
      }
    };
    const onContextMenu = (ev: Event): void => {
      if (isInsideAnyMenu(ev.target, ev)) {
        ev.preventDefault();
      } else {
        close(false);
      }
    };
    const onScroll = (ev: Event): void => {
      if (!isInsideAnyMenu(ev.target, ev)) {
        close(false);
      }
    };
    const onVisibilityChange = (): void => {
      if (doc.hidden) {
        close(false);
      }
    };
    const onWindowBlurOrResize = (): void => {
      close(false);
    };

    doc.addEventListener('keydown', handleKeyDown, true);
    doc.addEventListener('pointerdown', onPointerDown, true);
    doc.addEventListener('mousedown', onPointerDown, true);
    doc.addEventListener('contextmenu', onContextMenu, true);
    doc.addEventListener('scroll', onScroll, true);
    doc.addEventListener('visibilitychange', onVisibilityChange);
    cleanups.push(() => {
      doc.removeEventListener('keydown', handleKeyDown, true);
      doc.removeEventListener('pointerdown', onPointerDown, true);
      doc.removeEventListener('mousedown', onPointerDown, true);
      doc.removeEventListener('contextmenu', onContextMenu, true);
      doc.removeEventListener('scroll', onScroll, true);
      doc.removeEventListener('visibilitychange', onVisibilityChange);
    });

    if (win) {
      win.addEventListener('blur', onWindowBlurOrResize);
      win.addEventListener('resize', onWindowBlurOrResize);
      win.addEventListener('pagehide', onWindowBlurOrResize);
      cleanups.push(() => {
        win.removeEventListener('blur', onWindowBlurOrResize);
        win.removeEventListener('resize', onWindowBlurOrResize);
        win.removeEventListener('pagehide', onWindowBlurOrResize);
      });
    }
  }

  function openPanel(
    panel: StudioContextMenuPanelKey,
    opts: StudioContextMenuPanelOpenOptions
  ): void {
    open({
      ...opts,
      items: getStudio0751ContextMenu(panel),
      ariaLabel: opts.ariaLabel ?? STUDIO_0751_PANEL_ARIA_LABELS[panel],
      menuId: panel,
    });
  }

  function destroy(): void {
    if (destroyed) return;
    destroyed = true;
    close(false);
  }

  return {
    open,
    openPanel,
    close,
    isOpen: () => levels.length > 0,
    getOpenDepth: () => levels.length,
    getActiveMenuElement: () => (levels.length > 0 ? levels[levels.length - 1].el : null),
    destroy,
  };
}

export interface StudioContextMenuPanelStats {
  entries: number;
  actions: number;
  submenus: number;
}

export interface StudioContextMenuParitySummary {
  panelCount: number;
  totalEntries: number;
  uniqueActionIds: number;
  protectedRootServiceCount: number;
  aliasCount: number;
  panels: Record<StudioContextMenuPanelKey, StudioContextMenuPanelStats>;
}

/**
 * Returns a side-effect-free parity summary across all 7 Studio 0.751 context
 * menu panels, protected root services, and canonical action ID aliases.
 */
export function getContextMenuParitySummary(): StudioContextMenuParitySummary {
  const uniqueActions = new Set<string>();
  const panels = {} as Record<StudioContextMenuPanelKey, StudioContextMenuPanelStats>;
  let totalEntries = 0;

  const countItems = (
    items: readonly StudioContextMenuItem[],
    stats: StudioContextMenuPanelStats
  ): void => {
    for (let i = 0; i < items.length; i++) {
      const it = items[i];
      stats.entries++;
      if (it.separator) continue;
      if (it.actionId) {
        stats.actions++;
        uniqueActions.add(it.actionId);
      }
      if (it.submenu && it.submenu.length > 0) {
        stats.submenus++;
        countItems(it.submenu, stats);
      }
    }
  };

  const keys = Object.keys(STUDIO_0751_CONTEXT_MENUS) as StudioContextMenuPanelKey[];
  for (let i = 0; i < keys.length; i++) {
    const key = keys[i];
    const stats: StudioContextMenuPanelStats = { entries: 0, actions: 0, submenus: 0 };
    countItems(STUDIO_0751_CONTEXT_MENUS[key], stats);
    panels[key] = stats;
    totalEntries += stats.entries;
  }

  return {
    panelCount: keys.length,
    totalEntries,
    uniqueActionIds: uniqueActions.size,
    protectedRootServiceCount: STUDIO_PROTECTED_ROOT_SERVICES.size,
    aliasCount: Object.keys(STUDIO_0751_ACTION_ALIASES).length,
    panels,
  };
}
