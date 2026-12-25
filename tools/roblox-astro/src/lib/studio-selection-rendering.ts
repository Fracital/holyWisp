/* Selection rendering mode helpers for the VIEW tab `selectionRenderModeGroup`.
 *
 * Ground-truth spec (`docs/studio-0578-ida-ui-spec.json`
 * `$.ribbon.tabs.VIEW.groups[3].items[10]`):
 *   {
 *     "kind": "menuPopupButton",
 *     "id": "selectionRenderModeGroup",
 *     "style": "textundericon",
 *     "text": "Studio.App.RobloxRibbonMainWindow.SelectionRendering"
 *   }
 *
 * The spec does not enumerate sub-items under `selectionRenderModeGroup`.
 * The mode values match `ViewportRenderOptions['selectionStyle']` in
 * `studio-webgl-viewport.ts`: `'outline' | 'box' | 'both'` (default `'outline'`).
 * The labels match the existing `RIBBON_SPLIT_MENUS.selectionRenderModeGroup`
 * definitions in `studio-wasm-ui.ts`.
 *
 * Browser-safe and side-effect free at import time.
 */

export type SelectionRenderMode = 'outline' | 'box' | 'both';

export const SELECTION_RENDER_GROUP_ID = 'selectionRenderModeGroup';
export const SELECTION_RENDER_SPEC_TEXT_KEY =
  'Studio.App.RobloxRibbonMainWindow.SelectionRendering';
export const DEFAULT_SELECTION_RENDER_MODE: SelectionRenderMode = 'outline';

export interface SelectionRenderModeOption {
  readonly id: SelectionRenderMode;
  readonly actionName: string;
  readonly label: string;
  readonly tooltip: string;
}

export const SELECTION_RENDER_MODES: readonly SelectionRenderModeOption[] = Object.freeze([
  Object.freeze({
    id: 'outline',
    actionName: 'selectionStyleOutline',
    label: 'Outlines',
    tooltip: 'Show selection outlines only',
  }),
  Object.freeze({
    id: 'box',
    actionName: 'selectionStyleBox',
    label: 'Bounding Boxes',
    tooltip: 'Show selection bounding box only',
  }),
  Object.freeze({
    id: 'both',
    actionName: 'selectionStyleBoth',
    label: 'Both',
    tooltip: 'Show selection outlines and bounding box',
  }),
]);

/** Minimal structural shape matching `ViewportRenderOptions` in studio-webgl-viewport.ts. */
export interface SelectionRenderOptionsCarrier {
  selectionStyle?: SelectionRenderMode;
  [key: string]: unknown;
}

export function isSelectionRenderMode(value: unknown): value is SelectionRenderMode {
  return value === 'outline' || value === 'box' || value === 'both';
}

/**
 * Reads the active selection render mode from a viewport render-options object.
 * Falls back to `'outline'` when unset or invalid (matching studio-webgl-viewport.ts).
 */
export function getSelectionRenderMode(
  opts?: { selectionStyle?: SelectionRenderMode | string | null } | null,
): SelectionRenderMode {
  const raw = opts?.selectionStyle;
  return isSelectionRenderMode(raw) ? raw : DEFAULT_SELECTION_RENDER_MODE;
}

/**
 * Returns a new render-options object with `selectionStyle` set to `mode`.
 * Preserves all other fields on `opts` without mutating the input object.
 */
export function applySelectionRenderMode<T extends SelectionRenderOptionsCarrier>(
  opts: T,
  mode: SelectionRenderMode,
): T & { selectionStyle: SelectionRenderMode } {
  const nextMode = isSelectionRenderMode(mode) ? mode : DEFAULT_SELECTION_RENDER_MODE;
  return {
    ...opts,
    selectionStyle: nextMode,
  };
}

/** Maps a selection render mode id to its human-readable ribbon/menu label. */
export function getSelectionRenderModeLabel(mode: SelectionRenderMode): string {
  for (const entry of SELECTION_RENDER_MODES) {
    if (entry.id === mode) return entry.label;
  }
  return SELECTION_RENDER_MODES[0].label;
}
