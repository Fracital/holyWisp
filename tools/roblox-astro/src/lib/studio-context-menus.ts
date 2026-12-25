/* Roblox Studio 0.578 Declarative Context Menu Registry & Parity Helper
 * Grounded in docs/studio-0578-ida-ui-spec.json (`contextMenus`).
 *
 * Browser-safe, zero-dependency, side-effect-free at import time.
 * Exposes exact parity definitions for Explorer and Viewport right-click menus
 * plus a spec-delta helper that compares against an injected spec payload.
 */

export type StudioContextMenuKey = 'explorerRightClick' | 'viewportRightClick';

export type StudioSelectionCondition =
  | 'always'
  | 'hasSelection'
  | 'singleSelection'
  | 'hasPartSelection'
  | 'multiPartSelection'
  | 'hasGroupSelection'
  | 'hasUnionSelection';

export interface StudioContextMenuItem {
  /** Human-readable menu label (empty string for separators). */
  label: string;
  /** Canonical Studio 0.578 actionId matching the spec (`null` for separators). */
  actionId: string | null;
  /** Alias matching generic menu consumers (`id` === `actionId`). */
  id: string | null;
  /** Keyboard shortcut from the spec, or `null` when unbound. */
  shortcut: string | null;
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
    enabled?: boolean;
    enabledWhen?: StudioSelectionCondition;
    requiresSelection?: boolean;
    requiredCapability?: string;
    gatedReason?: string;
  }
): StudioContextMenuItem {
  const requiresSelection =
    opts?.requiresSelection ??
    (opts?.enabledWhen !== undefined && opts.enabledWhen !== 'always');
  return {
    label,
    actionId,
    id: actionId,
    shortcut,
    separator: false,
    group,
    enabled: opts?.enabled ?? true,
    ...(opts?.enabledWhen !== undefined ? { enabledWhen: opts.enabledWhen } : {}),
    ...(requiresSelection ? { requiresSelection: true } : {}),
    ...(opts?.requiredCapability !== undefined
      ? { requiredCapability: opts.requiredCapability }
      : {}),
    ...(opts?.gatedReason !== undefined ? { gatedReason: opts.gatedReason } : {}),
  };
}

function menuSeparator(): StudioContextMenuItem {
  return {
    label: '',
    actionId: null,
    id: null,
    shortcut: null,
    separator: true,
    group: 'separator',
    enabled: false,
  };
}

/**
 * Explorer panel right-click context menu (24 entries matching
 * docs/studio-0578-ida-ui-spec.json `contextMenus.explorerRightClick`).
 */
export const EXPLORER_RIGHT_CLICK_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Cut', 'cutAction', 'Ctrl+X', 'edit', { enabledWhen: 'hasSelection' }),
  menuItem('Copy', 'copyAction', 'Ctrl+C', 'edit', { enabledWhen: 'hasSelection' }),
  menuItem('Paste Into', 'pasteIntoAction', 'Ctrl+Shift+V', 'edit'),
  menuItem('Duplicate', 'duplicateSelectionAction', 'Ctrl+D', 'edit', { enabledWhen: 'hasSelection' }),
  menuItem('Delete', 'deleteSelectedInstanceAction', 'Delete', 'edit', { enabledWhen: 'hasSelection' }),
  menuItem('Rename', 'renameObjectAction', 'F2', 'edit', { enabledWhen: 'singleSelection' }),
  menuSeparator(),
  menuItem('Group', 'groupSelectionAction', 'Ctrl+G', 'hierarchy', { enabledWhen: 'hasSelection' }),
  menuItem('Group as a Folder', 'groupSelectionAsFolderAction', 'Ctrl+Alt+G', 'hierarchy', { enabledWhen: 'hasSelection' }),
  menuItem('Ungroup', 'ungroupSelectionAction', 'Ctrl+U', 'hierarchy', { enabledWhen: 'hasGroupSelection' }),
  menuItem('Select Children', 'selectChildrenAction', null, 'hierarchy', { enabledWhen: 'hasSelection' }),
  menuItem('Select All', 'selectAllAction', 'Ctrl+A', 'hierarchy'),
  menuSeparator(),
  menuItem('Zoom To', 'zoomToAction', 'F', 'insert', { enabledWhen: 'hasSelection' }),
  menuItem('Insert Object...', 'insertObjectAction', null, 'insert'),
  menuItem('Insert Part', 'PartLargeAction', null, 'insert'),
  menuItem('Insert from File...', 'insertFromFileAction', null, 'insert'),
  menuItem('Save to File...', 'exportSelectionAction', null, 'insert', { enabledWhen: 'hasSelection' }),
  menuItem('Save to Roblox...', 'saveToRobloxAction', null, 'insert'),
  menuSeparator(),
  menuItem('Collapse All', 'collapseAllAction', null, 'tree'),
  menuItem('Expand All', 'expandAllAction', null, 'tree'),
  menuSeparator(),
  menuItem('Properties', 'togglePropertiesDockAction', null, 'inspect'),
];

/**
 * 3D Viewport right-click context menu (20 entries matching
 * docs/studio-0578-ida-ui-spec.json `contextMenus.viewportRightClick`).
 */
export const VIEWPORT_RIGHT_CLICK_MENU: readonly StudioContextMenuItem[] = [
  menuItem('Cut', 'cutAction', 'Ctrl+X', 'edit', { enabledWhen: 'hasSelection' }),
  menuItem('Copy', 'copyAction', 'Ctrl+C', 'edit', { enabledWhen: 'hasSelection' }),
  menuItem('Paste Here', 'pasteAction', 'Ctrl+V', 'edit'),
  menuItem('Duplicate', 'duplicateSelectionAction', 'Ctrl+D', 'edit', { enabledWhen: 'hasSelection' }),
  menuItem('Delete', 'deleteSelectedInstanceAction', 'Delete', 'edit', { enabledWhen: 'hasSelection' }),
  menuSeparator(),
  menuItem('Group', 'groupSelectionAction', 'Ctrl+G', 'hierarchy', { enabledWhen: 'hasSelection' }),
  menuItem('Ungroup', 'ungroupSelectionAction', 'Ctrl+U', 'hierarchy', { enabledWhen: 'hasGroupSelection' }),
  menuItem('Lock / Unlock', 'lockAction', null, 'hierarchy', { enabledWhen: 'hasPartSelection' }),
  menuItem('Anchor / Unanchor', 'anchorAction', null, 'hierarchy', { enabledWhen: 'hasPartSelection' }),
  menuSeparator(),
  menuItem('Select Children', 'selectChildrenAction', null, 'selection', { enabledWhen: 'hasSelection' }),
  menuItem('Zoom To', 'zoomToAction', 'F', 'selection', { enabledWhen: 'hasSelection' }),
  menuSeparator(),
  menuItem('Insert Part', 'PartLargeAction', null, 'insert'),
  menuItem('Insert Object...', 'insertObjectAction', null, 'insert'),
  menuItem('Play Here', 'playHereAction', null, 'insert'),
  menuItem('Save to File...', 'exportSelectionAction', null, 'insert', { enabledWhen: 'hasSelection' }),
  menuSeparator(),
  menuItem('Show Orientation Indicator', 'toggleViewSelectorAction', null, 'view'),
];

export const STUDIO_CONTEXT_MENUS = {
  explorerRightClick: EXPLORER_RIGHT_CLICK_MENU,
  viewportRightClick: VIEWPORT_RIGHT_CLICK_MENU,
} as const;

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
