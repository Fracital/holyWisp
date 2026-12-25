/* Roblox Studio 0.578 Declarative Contextual Ribbon Tabs Registry & Parity Helper
 * Grounded in docs/studio-0578-ida-ui-spec.json (`ribbon.contextualTabs`).
 *
 * Browser-safe, zero-dependency, side-effect-free at import time.
 * Defines the three contextual tabs (`UI`, `scriptMenu`, `diffMenu`), their
 * typed action descriptors, a pure activation selector, and a spec-delta helper.
 */

export type StudioContextualTabId = 'UI' | 'scriptMenu' | 'diffMenu';

export type StudioContextualTabActionStatus = 'WORKING' | 'CAPABILITY-GATED';

export interface StudioContextualTabAction {
  /** Canonical action identifier for the contextual tab item. */
  id: string;
  /** Human-readable label shown on the ribbon button. */
  label: string;
  /** Keyboard shortcut when bound, or `null` when unbound. */
  shortcut: string | null;
  /** Short description of the action's effect. */
  description: string;
  /** Implementation status: either ready (`WORKING`) or gated on a backend (`CAPABILITY-GATED`). */
  status: StudioContextualTabActionStatus;
  /** Optional view ID in `studio-views.ts` when this action opens a dock or view. */
  viewId?: string;
  /** Optional Studio UI action ID when routed through the existing UI dispatcher. */
  uiActionId?: string;
  /** Required engine or backend capability when `status` is `'CAPABILITY-GATED'`. */
  requiredCapability?: string;
  /** Human-readable reason when `status` is `'CAPABILITY-GATED'`. */
  gatedReason?: string;
}

export interface StudioContextualTabGroup {
  /** Stable group key within the contextual tab. */
  id: string;
  /** Human-readable group caption displayed below the controls. */
  label: string;
  /** Ordered list of typed action descriptors belonging to this group. */
  actions: readonly StudioContextualTabAction[];
}

export interface StudioContextualTabDef {
  /** Contextual tab id matching `docs/studio-0578-ida-ui-spec.json` (`ribbon.contextualTabs`). */
  id: StudioContextualTabId;
  /** Display label shown on the contextual ribbon tab header. */
  label: string;
  /** Human-readable condition that surfaces this contextual tab. */
  activationTrigger: string;
  /** Ordered ribbon groups shown when the contextual tab is active. */
  groups: readonly StudioContextualTabGroup[];
  /** Concise summary of the contextual tab's purpose. */
  description: string;
}

export interface StudioContextualTabContext {
  /** Class name of the currently selected Instance (e.g. `Frame`, `TextButton`). */
  selectedClassName?: string | null;
  /** Truthy when a ScriptEditor document tab is currently active. */
  activeScriptTab?: boolean | string | null;
  /** True when the editor is showing a Script diff comparison view. */
  diffMode?: boolean;
}

export interface StudioContextualTabSpecInput {
  ribbon?: {
    contextualTabs?: readonly string[];
  };
}

export interface StudioContextualTabSpecDelta {
  specCount: number;
  registryCount: number;
  missingCount: number;
  extraCount: number;
  missing: string[];
  extra: string[];
  orderMatches: boolean;
}

/**
 * Roblox Studio 0.578 GuiObject and LayerCollector class names that activate the
 * `UI` contextual ribbon tab when selected.
 */
export const GUI_OBJECT_CLASS_NAMES: ReadonlySet<string> = new Set([
  'GuiObject',
  'GuiBase2d',
  'Frame',
  'ScrollingFrame',
  'CanvasGroup',
  'TextLabel',
  'TextButton',
  'TextBox',
  'ImageLabel',
  'ImageButton',
  'VideoFrame',
  'ViewportFrame',
  'ScreenGui',
  'BillboardGui',
  'SurfaceGui',
]);

/**
 * Pure helper returning whether `className` is a GuiObject-family class that
 * should activate the `UI` contextual tab.
 */
export function isGuiObjectClass(className?: string | null): boolean {
  if (!className) return false;
  return GUI_OBJECT_CLASS_NAMES.has(className);
}

/**
 * Declarative definitions for all three Studio 0.578 contextual ribbon tabs
 * (`UI`, `scriptMenu`, `diffMenu`).
 */
export const STUDIO_CONTEXTUAL_TABS: readonly StudioContextualTabDef[] = [
  {
    id: 'UI',
    label: 'UI',
    activationTrigger: 'GuiObject selection',
    description:
      'Layout, insertion, alignment, and visibility tools shown when a GuiObject or LayerCollector is selected.',
    groups: [
      {
        id: 'insert',
        label: 'Insert',
        actions: [
          {
            id: 'uiInsertFrameAction',
            label: 'Frame',
            shortcut: null,
            description: 'Insert a Frame into the selected GUI container.',
            status: 'WORKING',
            uiActionId: 'insertFrameAction',
          },
          {
            id: 'uiInsertTextLabelAction',
            label: 'TextLabel',
            shortcut: null,
            description: 'Insert a TextLabel into the selected GUI container.',
            status: 'WORKING',
            uiActionId: 'insertTextLabelAction',
          },
          {
            id: 'uiInsertTextButtonAction',
            label: 'TextButton',
            shortcut: null,
            description: 'Insert a TextButton into the selected GUI container.',
            status: 'WORKING',
            uiActionId: 'insertTextButtonAction',
          },
          {
            id: 'uiInsertImageLabelAction',
            label: 'ImageLabel',
            shortcut: null,
            description: 'Insert an ImageLabel into the selected GUI container.',
            status: 'WORKING',
            uiActionId: 'insertImageLabelAction',
          },
          {
            id: 'uiInsertScrollingFrameAction',
            label: 'ScrollingFrame',
            shortcut: null,
            description: 'Insert a ScrollingFrame into the selected GUI container.',
            status: 'WORKING',
            uiActionId: 'insertScrollingFrameAction',
          },
        ],
      },
      {
        id: 'layout',
        label: 'Layout',
        actions: [
          {
            id: 'uiAlignLeftAction',
            label: 'Align Left',
            shortcut: null,
            description: 'Align selected GuiObjects along their left edge.',
            status: 'WORKING',
            uiActionId: 'uiAlignLeftAction',
          },
          {
            id: 'uiAlignCenterAction',
            label: 'Align Center',
            shortcut: null,
            description: 'Center selected GuiObjects horizontally.',
            status: 'WORKING',
            uiActionId: 'uiAlignCenterAction',
          },
          {
            id: 'uiAlignRightAction',
            label: 'Align Right',
            shortcut: null,
            description: 'Align selected GuiObjects along their right edge.',
            status: 'WORKING',
            uiActionId: 'uiAlignRightAction',
          },
          {
            id: 'uiAlignTopAction',
            label: 'Align Top',
            shortcut: null,
            description: 'Align selected GuiObjects along their top edge.',
            status: 'WORKING',
            uiActionId: 'uiAlignTopAction',
          },
          {
            id: 'uiAlignMiddleAction',
            label: 'Align Middle',
            shortcut: null,
            description: 'Center selected GuiObjects vertically.',
            status: 'WORKING',
            uiActionId: 'uiAlignMiddleAction',
          },
          {
            id: 'uiAlignBottomAction',
            label: 'Align Bottom',
            shortcut: null,
            description: 'Align selected GuiObjects along their bottom edge.',
            status: 'WORKING',
            uiActionId: 'uiAlignBottomAction',
          },
        ],
      },
      {
        id: 'constraints',
        label: 'Constraints',
        actions: [
          {
            id: 'uiAddUIListLayoutAction',
            label: 'List Layout',
            shortcut: null,
            description: 'Add a UIListLayout child to arrange siblings automatically.',
            status: 'WORKING',
            uiActionId: 'uiAddUIListLayoutAction',
          },
          {
            id: 'uiAddAspectRatioConstraintAction',
            label: 'Aspect Ratio',
            shortcut: null,
            description: 'Add a UIAspectRatioConstraint child to preserve proportions.',
            status: 'WORKING',
            uiActionId: 'uiAddAspectRatioConstraintAction',
          },
        ],
      },
      {
        id: 'display',
        label: 'Display',
        actions: [
          {
            id: 'uiToggleVisibilityAction',
            label: 'Visible',
            shortcut: null,
            description: 'Toggle the Visible property of the selected GuiObject.',
            status: 'WORKING',
            uiActionId: 'uiToggleVisibilityAction',
          },
          {
            id: 'uiToggleGridAction',
            label: 'UI Grid',
            shortcut: null,
            description: 'Toggle the 2D layout grid overlay in the viewport.',
            status: 'WORKING',
            uiActionId: 'uiToggleGridAction',
          },
          {
            id: 'uiDeviceEmulatorAction',
            label: 'Device Emulator',
            shortcut: null,
            description: 'Preview UI layout across mobile, tablet, and console safe areas.',
            status: 'CAPABILITY-GATED',
            requiredCapability: 'device-emulator-backend',
            gatedReason:
              'Requires the viewport device emulation host to override screen resolution and safe insets.',
          },
        ],
      },
    ],
  },
  {
    id: 'scriptMenu',
    label: 'Script',
    activationTrigger: 'Active ScriptEditor tab',
    description:
      'Editing, search, navigation, and debugging tools shown when a ScriptEditor tab is active.',
    groups: [
      {
        id: 'find',
        label: 'Find',
        actions: [
          {
            id: 'scriptMenuFindAction',
            label: 'Find',
            shortcut: 'Ctrl+F',
            description: 'Open Find in the active ScriptEditor document.',
            status: 'WORKING',
            viewId: 'find_replace',
            uiActionId: 'scriptMenuFindAction',
          },
          {
            id: 'scriptMenuReplaceAction',
            label: 'Replace',
            shortcut: 'Ctrl+H',
            description: 'Open Find and Replace in the active ScriptEditor document.',
            status: 'WORKING',
            viewId: 'find_replace',
            uiActionId: 'scriptMenuReplaceAction',
          },
          {
            id: 'scriptMenuGoToLineAction',
            label: 'Go to Line',
            shortcut: 'Ctrl+G',
            description: 'Jump the ScriptEditor caret to a specific line number.',
            status: 'WORKING',
            uiActionId: 'scriptMenuGoToLineAction',
          },
        ],
      },
      {
        id: 'edit',
        label: 'Edit',
        actions: [
          {
            id: 'scriptMenuCommentSelectionAction',
            label: 'Comment Selection',
            shortcut: 'Ctrl+/',
            description: 'Toggle Luau line comments for the selected lines.',
            status: 'WORKING',
            uiActionId: 'scriptMenuCommentSelectionAction',
          },
          {
            id: 'scriptMenuIndentSelectionAction',
            label: 'Indent',
            shortcut: 'Tab',
            description: 'Increase indentation for the selected lines.',
            status: 'WORKING',
            uiActionId: 'scriptMenuIndentSelectionAction',
          },
          {
            id: 'scriptMenuOutdentSelectionAction',
            label: 'Outdent',
            shortcut: 'Shift+Tab',
            description: 'Decrease indentation for the selected lines.',
            status: 'WORKING',
            uiActionId: 'scriptMenuOutdentSelectionAction',
          },
          {
            id: 'scriptMenuFormatDocumentAction',
            label: 'Format Document',
            shortcut: 'Alt+Shift+F',
            description: 'Format the entire active Luau script.',
            status: 'WORKING',
            uiActionId: 'scriptMenuFormatDocumentAction',
          },
        ],
      },
      {
        id: 'navigation',
        label: 'Navigation',
        actions: [
          {
            id: 'scriptMenuGoToDefinitionAction',
            label: 'Go to Definition',
            shortcut: 'F12',
            description: 'Jump to the declaration of the symbol under the caret.',
            status: 'CAPABILITY-GATED',
            requiredCapability: 'luau-language-server',
            gatedReason:
              'Requires the Luau analysis/language server backend for cross-script symbol resolution.',
          },
          {
            id: 'scriptMenuFindAllReferencesAction',
            label: 'Find References',
            shortcut: 'Shift+F12',
            description: 'List all references to the symbol under the caret.',
            status: 'CAPABILITY-GATED',
            requiredCapability: 'luau-language-server',
            gatedReason:
              'Requires the Luau analysis/language server backend for workspace-wide symbol indexing.',
          },
        ],
      },
      {
        id: 'debug',
        label: 'Debug',
        actions: [
          {
            id: 'scriptMenuToggleBreakpointAction',
            label: 'Toggle Breakpoint',
            shortcut: 'F9',
            description: 'Add or remove a breakpoint on the current line.',
            status: 'WORKING',
            viewId: 'breakpoints',
            uiActionId: 'scriptMenuToggleBreakpointAction',
          },
          {
            id: 'scriptMenuReloadScriptAction',
            label: 'Reload Script',
            shortcut: 'Ctrl+Alt+R',
            description: 'Hot-reload the edited script inside the running DataModel.',
            status: 'CAPABILITY-GATED',
            requiredCapability: 'live-script-reload',
            gatedReason:
              'Requires an active playtest VM session that supports live script patching.',
          },
        ],
      },
    ],
  },
  {
    id: 'diffMenu',
    label: 'Diff',
    activationTrigger: 'Script diff view',
    description:
      'Hunk navigation, view options, and resolution tools shown when comparing two versions of a Script.',
    groups: [
      {
        id: 'navigate',
        label: 'Navigate',
        actions: [
          {
            id: 'diffMenuPrevChangeAction',
            label: 'Previous Change',
            shortcut: 'Shift+F7',
            description: 'Jump to the previous diff hunk.',
            status: 'WORKING',
            uiActionId: 'diffMenuPrevChangeAction',
          },
          {
            id: 'diffMenuNextChangeAction',
            label: 'Next Change',
            shortcut: 'F7',
            description: 'Jump to the next diff hunk.',
            status: 'WORKING',
            uiActionId: 'diffMenuNextChangeAction',
          },
        ],
      },
      {
        id: 'view',
        label: 'View',
        actions: [
          {
            id: 'diffMenuToggleSideBySideAction',
            label: 'Side-by-Side',
            shortcut: null,
            description: 'Switch between unified inline and side-by-side diff layouts.',
            status: 'WORKING',
            uiActionId: 'diffMenuToggleSideBySideAction',
          },
          {
            id: 'diffMenuToggleWhitespaceAction',
            label: 'Ignore Whitespace',
            shortcut: null,
            description: 'Toggle whether whitespace-only changes are highlighted.',
            status: 'WORKING',
            uiActionId: 'diffMenuToggleWhitespaceAction',
          },
          {
            id: 'diffMenuToggleWordWrapAction',
            label: 'Word Wrap',
            shortcut: 'Alt+Z',
            description: 'Toggle soft line wrapping inside the diff panes.',
            status: 'WORKING',
            uiActionId: 'diffMenuToggleWordWrapAction',
          },
        ],
      },
      {
        id: 'resolve',
        label: 'Resolve',
        actions: [
          {
            id: 'diffMenuRevertChangeAction',
            label: 'Revert Change',
            shortcut: null,
            description: 'Revert the selected diff hunk to the baseline revision.',
            status: 'CAPABILITY-GATED',
            requiredCapability: 'script-version-history',
            gatedReason:
              'Requires a connected revision-history backend to apply baseline hunk rollbacks.',
          },
          {
            id: 'diffMenuAcceptAllAction',
            label: 'Accept All',
            shortcut: null,
            description: 'Apply all incoming changes from the compared revision.',
            status: 'CAPABILITY-GATED',
            requiredCapability: 'script-version-history',
            gatedReason:
              'Requires a connected revision-history backend to commit merged script revisions.',
          },
          {
            id: 'diffMenuCloseDiffAction',
            label: 'Close Diff',
            shortcut: 'Escape',
            description: 'Exit the script diff view and return to the active editor.',
            status: 'WORKING',
            uiActionId: 'diffMenuCloseDiffAction',
          },
        ],
      },
    ],
  },
];

/**
 * Pure helper returning the contextual ribbon tabs that should be visible
 * for the given editor/selection context, preserving spec order.
 */
export function getActiveContextualTabs(
  ctx: StudioContextualTabContext = {}
): StudioContextualTabDef[] {
  const active: StudioContextualTabDef[] = [];
  for (const tab of STUDIO_CONTEXTUAL_TABS) {
    if (tab.id === 'UI' && isGuiObjectClass(ctx.selectedClassName)) {
      active.push(tab);
    } else if (tab.id === 'scriptMenu' && Boolean(ctx.activeScriptTab)) {
      active.push(tab);
    } else if (tab.id === 'diffMenu' && Boolean(ctx.diffMode)) {
      active.push(tab);
    }
  }
  return active;
}

/**
 * Compares `STUDIO_CONTEXTUAL_TABS` against an injected
 * `docs/studio-0578-ida-ui-spec.json` payload (`ribbon.contextualTabs`).
 * Pure and browser-safe: no filesystem or network I/O.
 */
export function getContextualTabSpecDelta(
  spec: StudioContextualTabSpecInput
): StudioContextualTabSpecDelta {
  const specTabs = spec?.ribbon?.contextualTabs ?? [];
  const registryTabs = STUDIO_CONTEXTUAL_TABS.map((tab) => tab.id);

  const specSet = new Set<string>(specTabs);
  const registrySet = new Set<string>(registryTabs);

  const missing = specTabs.filter((id) => !registrySet.has(id));
  const extra = registryTabs.filter((id) => !specSet.has(id));
  const orderMatches =
    specTabs.length === registryTabs.length &&
    specTabs.every((id, index) => id === registryTabs[index]);

  return {
    specCount: specTabs.length,
    registryCount: registryTabs.length,
    missingCount: missing.length,
    extraCount: extra.length,
    missing,
    extra,
    orderMatches,
  };
}
