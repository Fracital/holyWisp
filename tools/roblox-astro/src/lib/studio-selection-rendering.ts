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

/* ============================================================================
 * Roblox Studio 0.751 Selection Rendering, Theme Palette & Adornment Parity
 * ============================================================================ */

export type StudioThemeKind = 'dark' | 'light';

/** Normalized linear/sRGB 0..1 color matching Roblox `Color3`. */
export interface Color3Rgb {
  readonly r: number;
  readonly g: number;
  readonly b: number;
}

/** Normalized RGBA tuple `[r, g, b, a]` in `0..1` ready for WebGL uniforms. */
export type Color4Rgba = readonly [number, number, number, number];

export type Color3Input =
  | Color3Rgb
  | readonly [number, number, number]
  | string
  | null
  | undefined;

export interface Vec3 {
  readonly x: number;
  readonly y: number;
  readonly z: number;
}

/** Oriented bounding box in world space (Euler degrees, Roblox YXZ convention). */
export interface Obb3 {
  readonly center: Vec3;
  readonly size: Vec3;
  readonly rotationDeg?: readonly [number, number, number];
}

/** World-space axis-aligned bounding box. */
export interface Aabb3 {
  readonly min: Vec3;
  readonly max: Vec3;
  readonly center: Vec3;
  readonly size: Vec3;
}

/** Clamp a finite number to `[0, 1]`, falling back to `fallback` on NaN/Infinity. */
export function clamp01(value: unknown, fallback = 0): number {
  const n = typeof value === 'number' ? value : Number(value);
  if (!Number.isFinite(n)) return fallback;
  return n < 0 ? 0 : n > 1 ? 1 : n;
}

/** Clamp a finite number to `[min, max]`. */
export function clampRange(value: unknown, min: number, max: number, fallback: number): number {
  const n = typeof value === 'number' ? value : Number(value);
  if (!Number.isFinite(n)) return fallback;
  return n < min ? min : n > max ? max : n;
}

/**
 * Converts Roblox `Transparency` (`0` = opaque, `1` = invisible) into render alpha (`1` = opaque, `0` = invisible).
 */
export function transparencyToAlpha(transparency: unknown, fallbackTransparency = 0): number {
  return 1 - clamp01(transparency, fallbackTransparency);
}

const COLOR3_HEX68_RE = /^[0-9a-fA-F]{6}(?:[0-9a-fA-F]{2})?$/;
const COLOR3_HEX3_RE = /^[0-9a-fA-F]{3}$/;
const COLOR3_RGB_FUNC_RE =
  /^rgba?\(\s*([+-]?(?:\d+\.?\d*|\.\d+))\s*,\s*([+-]?(?:\d+\.?\d*|\.\d+))\s*,\s*([+-]?(?:\d+\.?\d*|\.\d+))(?:\s*,\s*[+-]?(?:\d+\.?\d*|\.\d+))?\s*\)$/i;
const COLOR3_CSV_RE =
  /^([+-]?(?:\d+\.?\d*|\.\d+))\s*,\s*([+-]?(?:\d+\.?\d*|\.\d+))\s*,\s*([+-]?(?:\d+\.?\d*|\.\d+))$/;

/**
 * Normalizes a `Color3`-like input (0..1 object, 0..255 object, `[r,g,b]` tuple, or `#RGB`/`#RRGGBB`/`rgb()`/`r,g,b`)
 * into a frozen `Color3Rgb` in `0..1`.
 */
export function normalizeColor3(input: Color3Input, fallback: Color3Rgb): Color3Rgb {
  if (input == null) return fallback;
  if (typeof input === 'string') {
    const trimmed = input.trim();
    const hex = trimmed.startsWith('#') ? trimmed.slice(1) : trimmed;
    if (COLOR3_HEX68_RE.test(hex)) {
      const r = parseInt(hex.slice(0, 2), 16) / 255;
      const g = parseInt(hex.slice(2, 4), 16) / 255;
      const b = parseInt(hex.slice(4, 6), 16) / 255;
      return Object.freeze({ r, g, b });
    }
    if (COLOR3_HEX3_RE.test(hex)) {
      const r = parseInt(hex[0] + hex[0], 16) / 255;
      const g = parseInt(hex[1] + hex[1], 16) / 255;
      const b = parseInt(hex[2] + hex[2], 16) / 255;
      return Object.freeze({ r, g, b });
    }
    const rgbMatch = COLOR3_RGB_FUNC_RE.exec(trimmed) ?? COLOR3_CSV_RE.exec(trimmed);
    if (rgbMatch) {
      let r = Number(rgbMatch[1]);
      let g = Number(rgbMatch[2]);
      let b = Number(rgbMatch[3]);
      if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
        if (r > 1 || g > 1 || b > 1) {
          r /= 255;
          g /= 255;
          b /= 255;
        }
        return Object.freeze({
          r: clamp01(r, fallback.r),
          g: clamp01(g, fallback.g),
          b: clamp01(b, fallback.b),
        });
      }
    }
    return fallback;
  }
  let r: number;
  let g: number;
  let b: number;
  if (Array.isArray(input)) {
    if (input.length < 3) return fallback;
    r = Number(input[0]);
    g = Number(input[1]);
    b = Number(input[2]);
  } else {
    r = Number((input as Color3Rgb).r);
    g = Number((input as Color3Rgb).g);
    b = Number((input as Color3Rgb).b);
  }
  if (!Number.isFinite(r) || !Number.isFinite(g) || !Number.isFinite(b)) return fallback;
  // Auto-detect 0..255 integer/byte space when any channel exceeds 1.0
  if (r > 1 || g > 1 || b > 1) {
    r /= 255;
    g /= 255;
    b /= 255;
  }
  return Object.freeze({
    r: clamp01(r, fallback.r),
    g: clamp01(g, fallback.g),
    b: clamp01(b, fallback.b),
  });
}

export function color3ToRgba(color: Color3Rgb, alpha: number): Color4Rgba {
  return Object.freeze([color.r, color.g, color.b, clamp01(alpha, 1)]);
}

export function color4ToCssRgba(rgba: Color4Rgba): string {
  const r = Math.round(clamp01(rgba[0], 0) * 255);
  const g = Math.round(clamp01(rgba[1], 0) * 255);
  const b = Math.round(clamp01(rgba[2], 0) * 255);
  const a = Number(clamp01(rgba[3], 1).toFixed(4));
  return `rgba(${r},${g},${b},${a})`;
}

/**
 * Computes the world-space AABB enclosing an oriented bounding box (Euler degrees, YXZ order).
 */
export function obbToWorldAabb(obb: Obb3): Aabb3 {
  const sx = Math.abs(Number.isFinite(obb.size.x) ? obb.size.x : 0);
  const sy = Math.abs(Number.isFinite(obb.size.y) ? obb.size.y : 0);
  const sz = Math.abs(Number.isFinite(obb.size.z) ? obb.size.z : 0);
  const hx = sx * 0.5;
  const hy = sy * 0.5;
  const hz = sz * 0.5;

  const rot = obb.rotationDeg;
  let ex = hx;
  let ey = hy;
  let ez = hz;

  if (rot && (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0)) {
    const deg2rad = Math.PI / 180;
    const rx = (Number.isFinite(rot[0]) ? rot[0] : 0) * deg2rad;
    const ry = (Number.isFinite(rot[1]) ? rot[1] : 0) * deg2rad;
    const rz = (Number.isFinite(rot[2]) ? rot[2] : 0) * deg2rad;
    const cx = Math.cos(rx);
    const sxr = Math.sin(rx);
    const cy = Math.cos(ry);
    const syr = Math.sin(ry);
    const cz = Math.cos(rz);
    const szr = Math.sin(rz);

    // Roblox CFrame.fromEulerAnglesYXZ = Ry * Rx * Rz
    const m00 = cy * cz + syr * sxr * szr;
    const m01 = -cy * szr + syr * sxr * cz;
    const m02 = syr * cx;
    const m10 = cx * szr;
    const m11 = cx * cz;
    const m12 = -sxr;
    const m20 = -syr * cz + cy * sxr * szr;
    const m21 = syr * szr + cy * sxr * cz;
    const m22 = cy * cx;

    ex = Math.abs(m00) * hx + Math.abs(m01) * hy + Math.abs(m02) * hz;
    ey = Math.abs(m10) * hx + Math.abs(m11) * hy + Math.abs(m12) * hz;
    ez = Math.abs(m20) * hx + Math.abs(m21) * hy + Math.abs(m22) * hz;
  }

  const cx0 = Number.isFinite(obb.center.x) ? obb.center.x : 0;
  const cy0 = Number.isFinite(obb.center.y) ? obb.center.y : 0;
  const cz0 = Number.isFinite(obb.center.z) ? obb.center.z : 0;

  return Object.freeze({
    min: Object.freeze({ x: cx0 - ex, y: cy0 - ey, z: cz0 - ez }),
    max: Object.freeze({ x: cx0 + ex, y: cy0 + ey, z: cz0 + ez }),
    center: Object.freeze({ x: cx0, y: cy0, z: cz0 }),
    size: Object.freeze({ x: ex * 2, y: ey * 2, z: ez * 2 }),
  });
}

/**
 * Computes the combined world-space AABB for a list of OBBs in a single pass with
 * zero per-OBB temporary object allocations. Returns `null` for an empty list.
 */
export function combineOrientedBounds(obbs: readonly Obb3[]): Aabb3 | null {
  if (!obbs || obbs.length === 0) return null;
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;
  const deg2rad = Math.PI / 180;

  for (let i = 0; i < obbs.length; i++) {
    const obb = obbs[i];
    const hx = Math.abs(Number.isFinite(obb.size.x) ? obb.size.x : 0) * 0.5;
    const hy = Math.abs(Number.isFinite(obb.size.y) ? obb.size.y : 0) * 0.5;
    const hz = Math.abs(Number.isFinite(obb.size.z) ? obb.size.z : 0) * 0.5;
    let ex = hx;
    let ey = hy;
    let ez = hz;

    const rot = obb.rotationDeg;
    if (rot && (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0)) {
      const rx = (Number.isFinite(rot[0]) ? rot[0] : 0) * deg2rad;
      const ry = (Number.isFinite(rot[1]) ? rot[1] : 0) * deg2rad;
      const rz = (Number.isFinite(rot[2]) ? rot[2] : 0) * deg2rad;
      const cx = Math.cos(rx);
      const sxr = Math.sin(rx);
      const cy = Math.cos(ry);
      const syr = Math.sin(ry);
      const cz = Math.cos(rz);
      const szr = Math.sin(rz);

      const m00 = cy * cz + syr * sxr * szr;
      const m01 = -cy * szr + syr * sxr * cz;
      const m02 = syr * cx;
      const m10 = cx * szr;
      const m11 = cx * cz;
      const m12 = -sxr;
      const m20 = -syr * cz + cy * sxr * szr;
      const m21 = syr * szr + cy * sxr * cz;
      const m22 = cy * cx;

      ex = Math.abs(m00) * hx + Math.abs(m01) * hy + Math.abs(m02) * hz;
      ey = Math.abs(m10) * hx + Math.abs(m11) * hy + Math.abs(m12) * hz;
      ez = Math.abs(m20) * hx + Math.abs(m21) * hy + Math.abs(m22) * hz;
    }

    const cx0 = Number.isFinite(obb.center.x) ? obb.center.x : 0;
    const cy0 = Number.isFinite(obb.center.y) ? obb.center.y : 0;
    const cz0 = Number.isFinite(obb.center.z) ? obb.center.z : 0;

    if (cx0 - ex < minX) minX = cx0 - ex;
    if (cy0 - ey < minY) minY = cy0 - ey;
    if (cz0 - ez < minZ) minZ = cz0 - ez;
    if (cx0 + ex > maxX) maxX = cx0 + ex;
    if (cy0 + ey > maxY) maxY = cy0 + ey;
    if (cz0 + ez > maxZ) maxZ = cz0 + ez;
  }

  return Object.freeze({
    min: Object.freeze({ x: minX, y: minY, z: minZ }),
    max: Object.freeze({ x: maxX, y: maxY, z: maxZ }),
    center: Object.freeze({
      x: (minX + maxX) * 0.5,
      y: (minY + maxY) * 0.5,
      z: (minZ + maxZ) * 0.5,
    }),
    size: Object.freeze({
      x: maxX - minX,
      y: maxY - minY,
      z: maxZ - minZ,
    }),
  });
}

/* ============================================================================
 * Studio 0.751 Theme Selection Palette & Selection Role Styling
 * ============================================================================ */

export interface StudioSelectionPalette {
  readonly theme: StudioThemeKind;
  /** Primary active selection outline (`Studio.SelectColor`). */
  readonly selectColor: Color3Rgb;
  /** Active/focused selection accent (`Studio.ActiveColor`). */
  readonly activeColor: Color3Rgb;
  /** Hover highlight color (`Studio.HoverOverColor`). */
  readonly hoverColor: Color3Rgb;
  /** Active hover over an already-selected part (`Studio.ActiveHoverOverColor`). */
  readonly activeHoverColor: Color3Rgb;
  /** `Model.PrimaryPart` secondary selection indicator. */
  readonly primaryPartColor: Color3Rgb;
  /** Locked part hover/selection indicator. */
  readonly lockedColor: Color3Rgb;
  /** Default translucent box fill alpha when `selectionStyle` is `'box'` or `'both'`. */
  readonly boxFillAlpha: number;
  /** Elevated box fill alpha for transparent parts (`Transparency >= 0.95`) so extents remain visible. */
  readonly transparentPartFillAlpha: number;
  /** Default hover outline alpha. */
  readonly hoverOutlineAlpha: number;
  /** Default hover fill alpha for transparent parts. */
  readonly transparentPartHoverFillAlpha: number;
  /** Multi-select individual member outline alpha (group box gets 1.0). */
  readonly multiMemberOutlineAlpha: number;
}

export const STUDIO_DARK_SELECTION_PALETTE: StudioSelectionPalette = Object.freeze({
  theme: 'dark',
  selectColor: Object.freeze({ r: 0.0, g: 0.635, b: 1.0 }), // #00A2FF
  activeColor: Object.freeze({ r: 0.157, g: 0.588, b: 1.0 }), // #2896FF
  hoverColor: Object.freeze({ r: 0.451, g: 0.761, b: 0.984 }), // #73C2FB
  activeHoverColor: Object.freeze({ r: 0.553, g: 0.831, b: 1.0 }), // #8DD4FF
  primaryPartColor: Object.freeze({ r: 1.0, g: 0.78, b: 0.18 }), // #FFC72E
  lockedColor: Object.freeze({ r: 0.62, g: 0.65, b: 0.7 }), // #9EA6B3
  boxFillAlpha: 0.22,
  transparentPartFillAlpha: 0.34,
  hoverOutlineAlpha: 0.78,
  transparentPartHoverFillAlpha: 0.18,
  multiMemberOutlineAlpha: 0.72,
});

export const STUDIO_LIGHT_SELECTION_PALETTE: StudioSelectionPalette = Object.freeze({
  theme: 'light',
  selectColor: Object.freeze({ r: 0.0, g: 0.455, b: 0.741 }), // #0074BD
  activeColor: Object.freeze({ r: 0.0, g: 0.545, b: 0.918 }), // #008BEA
  hoverColor: Object.freeze({ r: 0.098, g: 0.6, b: 1.0 }), // #1999FF
  activeHoverColor: Object.freeze({ r: 0.0, g: 0.478, b: 0.8 }), // #007ACC
  primaryPartColor: Object.freeze({ r: 0.902, g: 0.624, b: 0.0 }), // #E69F00
  lockedColor: Object.freeze({ r: 0.48, g: 0.51, b: 0.56 }), // #7A828F
  boxFillAlpha: 0.2,
  transparentPartFillAlpha: 0.32,
  hoverOutlineAlpha: 0.82,
  transparentPartHoverFillAlpha: 0.16,
  multiMemberOutlineAlpha: 0.74,
});

export interface StudioSelectionPaletteOverrides {
  selectColor?: Color3Input;
  activeColor?: Color3Input;
  hoverColor?: Color3Input;
  activeHoverColor?: Color3Input;
  primaryPartColor?: Color3Input;
  lockedColor?: Color3Input;
}

export function getStudioSelectionPalette(
  theme?: string | null,
  overrides?: StudioSelectionPaletteOverrides | null,
): StudioSelectionPalette {
  const base =
    typeof theme === 'string' && theme.toLowerCase() === 'light'
      ? STUDIO_LIGHT_SELECTION_PALETTE
      : STUDIO_DARK_SELECTION_PALETTE;
  if (!overrides) return base;
  return Object.freeze({
    ...base,
    selectColor: normalizeColor3(overrides.selectColor, base.selectColor),
    activeColor: normalizeColor3(overrides.activeColor, base.activeColor),
    hoverColor: normalizeColor3(overrides.hoverColor, base.hoverColor),
    activeHoverColor: normalizeColor3(overrides.activeHoverColor, base.activeHoverColor),
    primaryPartColor: normalizeColor3(overrides.primaryPartColor, base.primaryPartColor),
    lockedColor: normalizeColor3(overrides.lockedColor, base.lockedColor),
  });
}

export type PartSelectionRole =
  | 'none'
  | 'hover'
  | 'selected_single'
  | 'selected_multi_member'
  | 'selected_multi_group'
  | 'selected_primary_part'
  | 'hover_selected';

export interface PartSelectionStyleInput {
  readonly role: PartSelectionRole;
  readonly mode?: SelectionRenderMode;
  readonly theme?: string | null;
  readonly paletteOverrides?: StudioSelectionPaletteOverrides | null;
  /** Part `Transparency` (0..1). Values >= 0.95 trigger transparent-part selection boost. */
  readonly partTransparency?: number;
  readonly locked?: boolean;
  readonly devicePixelRatio?: number;
  /** Studio `LineThickness` multiplier (default 1.0). */
  readonly thicknessScale?: number;
}

export interface ResolvedPartSelectionVisual {
  readonly visible: boolean;
  readonly drawOutline: boolean;
  readonly drawBoxFill: boolean;
  readonly outlineRgba: Color4Rgba;
  readonly fillRgba: Color4Rgba;
  readonly thicknessPx: number;
  /** World-space stud inflation added to OBB size to avoid z-fighting with part faces. */
  readonly boxPaddingStuds: number;
  readonly outlinePaddingStuds: number;
  readonly depthTest: boolean;
  readonly dashed: boolean;
  readonly isTransparentPartBoost: boolean;
}

export const TRANSPARENT_PART_THRESHOLD = 0.95;

/**
 * Resolves exact Roblox Studio 0.751 visual parameters for hovering, single-selecting,
 * multi-selecting (member + group bbox), `Model.PrimaryPart`, locked parts, and transparent parts.
 */
export function resolvePartSelectionVisual(
  input: PartSelectionStyleInput,
): ResolvedPartSelectionVisual {
  const palette = getStudioSelectionPalette(input.theme, input.paletteOverrides);
  const mode = getSelectionRenderMode({ selectionStyle: input.mode });
  const dpr = clampRange(input.devicePixelRatio ?? 1, 1, 3, 1);
  const tScale = clampRange(input.thicknessScale ?? 1, 0.25, 4, 1);
  const partTransparency = clamp01(input.partTransparency ?? 0, 0);
  const isTransparentPart = partTransparency >= TRANSPARENT_PART_THRESHOLD;
  const locked = Boolean(input.locked);

  if (input.role === 'none') {
    const clear: Color4Rgba = Object.freeze([0, 0, 0, 0]);
    return Object.freeze({
      visible: false,
      drawOutline: false,
      drawBoxFill: false,
      outlineRgba: clear,
      fillRgba: clear,
      thicknessPx: 0,
      boxPaddingStuds: 0,
      outlinePaddingStuds: 0,
      depthTest: true,
      dashed: false,
      isTransparentPartBoost: false,
    });
  }

  let baseColor = palette.selectColor;
  let outlineAlpha = 1.0;
  let fillAlpha = isTransparentPart ? palette.transparentPartFillAlpha : palette.boxFillAlpha;
  let baseThickness = 3.0;
  let drawOutline = mode === 'outline' || mode === 'both';
  let drawBoxFill = mode === 'box' || mode === 'both' || isTransparentPart;
  let boxPaddingStuds = 0.08;
  let outlinePaddingStuds = 0.06;
  let depthTest = true;
  let dashed = false;

  switch (input.role) {
    case 'hover':
      baseColor = locked ? palette.lockedColor : palette.hoverColor;
      outlineAlpha = locked ? 0.55 : palette.hoverOutlineAlpha;
      fillAlpha = isTransparentPart ? palette.transparentPartHoverFillAlpha : 0.08;
      baseThickness = 2.0;
      drawOutline = true;
      drawBoxFill = isTransparentPart || mode === 'box';
      outlinePaddingStuds = 0.05;
      dashed = locked;
      break;
    case 'hover_selected':
      baseColor = locked ? palette.lockedColor : palette.activeHoverColor;
      outlineAlpha = 1.0;
      fillAlpha = isTransparentPart ? palette.transparentPartFillAlpha + 0.06 : palette.boxFillAlpha + 0.06;
      baseThickness = 3.2;
      break;
    case 'selected_single':
      baseColor = locked ? palette.lockedColor : palette.selectColor;
      outlineAlpha = 1.0;
      baseThickness = 3.0;
      break;
    case 'selected_multi_member':
      baseColor = locked ? palette.lockedColor : palette.selectColor;
      outlineAlpha = palette.multiMemberOutlineAlpha;
      fillAlpha = isTransparentPart ? palette.transparentPartFillAlpha * 0.85 : palette.boxFillAlpha * 0.8;
      baseThickness = 2.0;
      break;
    case 'selected_multi_group':
      baseColor = palette.activeColor;
      outlineAlpha = 1.0;
      fillAlpha = 0.0;
      baseThickness = 3.0;
      drawOutline = true;
      drawBoxFill = false;
      outlinePaddingStuds = 0.14;
      boxPaddingStuds = 0.14;
      break;
    case 'selected_primary_part':
      baseColor = palette.primaryPartColor;
      outlineAlpha = 0.96;
      fillAlpha = isTransparentPart ? 0.2 : 0.0;
      baseThickness = 2.2;
      drawOutline = true;
      drawBoxFill = isTransparentPart;
      outlinePaddingStuds = 0.09;
      depthTest = false;
      break;
  }

  return Object.freeze({
    visible: drawOutline || drawBoxFill,
    drawOutline,
    drawBoxFill,
    outlineRgba: color3ToRgba(baseColor, outlineAlpha),
    fillRgba: color3ToRgba(baseColor, drawBoxFill ? fillAlpha : 0),
    thicknessPx: Number((baseThickness * dpr * tScale).toFixed(3)),
    boxPaddingStuds,
    outlinePaddingStuds,
    depthTest,
    dashed,
    isTransparentPartBoost: isTransparentPart,
  });
}

/* ============================================================================
 * Roblox Studio 0.751 `SelectionBox` Adornment
 * ============================================================================ */

export const SELECTION_BOX_DEFAULTS = Object.freeze({
  color3: Object.freeze({ r: 13 / 255, g: 105 / 255, b: 172 / 255 }) as Color3Rgb, // Bright blue (#0D69AC)
  surfaceColor3: Object.freeze({ r: 13 / 255, g: 105 / 255, b: 172 / 255 }) as Color3Rgb,
  transparency: 0,
  surfaceTransparency: 1,
  lineThickness: 0.15, // Roblox default in studs
  visible: true,
  studioSelectionBox: false,
});

export interface SelectionBoxProps {
  readonly id?: number | string;
  readonly name?: string;
  readonly adorneeId?: number | string | null;
  readonly visible?: boolean;
  readonly color3?: Color3Input;
  readonly transparency?: number;
  readonly lineThickness?: number;
  readonly surfaceColor3?: Color3Input;
  readonly surfaceTransparency?: number;
  readonly studioSelectionBox?: boolean;
}

export interface ResolvedSelectionBoxCommand {
  readonly kind: 'SelectionBox';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly drawEdges: boolean;
  readonly drawSurfaces: boolean;
  readonly edgeRgba: Color4Rgba;
  readonly surfaceRgba: Color4Rgba;
  /** Edge bar thickness in studs (Roblox `LineThickness`, >= 0). */
  readonly lineThicknessStuds: number;
  /** Projected screen-space pixel width clamped to `[1, 24]` for thin-line / Canvas2D renderers. */
  readonly lineThicknessPx: number;
  readonly studioSelectionBox: boolean;
  /** True when `StudioSelectionBox === true` (renders crisp screen-space outline instead of stud bars). */
  readonly useScreenSpaceThickness: boolean;
  readonly bounds: Obb3 | null;
}

/**
 * Projects a world-space `LineThickness` (studs) into screen pixels given camera distance & focal length.
 * Falls back cleanly to a sensible pixel width when camera projection inputs are omitted.
 */
export function computeLineThicknessPx(
  lineThicknessStuds: number,
  cameraDistance = 12,
  focalLengthPx = 600,
  devicePixelRatio = 1,
): number {
  const studs = clampRange(lineThicknessStuds, 0, 100, SELECTION_BOX_DEFAULTS.lineThickness);
  if (studs <= 0) return 0;
  const dist = Math.max(0.25, Number.isFinite(cameraDistance) ? cameraDistance : 12);
  const focal = Math.max(1, Number.isFinite(focalLengthPx) ? focalLengthPx : 600);
  const dpr = clampRange(devicePixelRatio, 1, 3, 1);
  const rawPx = (studs * focal) / dist;
  return Number(clampRange(rawPx * dpr, 1 * dpr, 24 * dpr, 2 * dpr).toFixed(3));
}

export function resolveSelectionBoxCommand(
  props: SelectionBoxProps,
  adorneeBounds: Obb3 | null,
  cameraDistance = 12,
  focalLengthPx = 600,
  devicePixelRatio = 1,
): ResolvedSelectionBoxCommand {
  const adorneeId = props.adorneeId ?? null;
  const isVisibleProp = props.visible !== false;
  const hasTarget = adorneeId !== null && adorneeBounds !== null;

  const lineThicknessStuds = clampRange(
    props.lineThickness ?? SELECTION_BOX_DEFAULTS.lineThickness,
    0,
    100,
    SELECTION_BOX_DEFAULTS.lineThickness,
  );
  const edgeColor = normalizeColor3(props.color3, SELECTION_BOX_DEFAULTS.color3);
  const surfaceColor = normalizeColor3(props.surfaceColor3, SELECTION_BOX_DEFAULTS.surfaceColor3);
  const edgeAlpha = transparencyToAlpha(props.transparency, SELECTION_BOX_DEFAULTS.transparency);
  const surfaceAlpha = transparencyToAlpha(
    props.surfaceTransparency,
    SELECTION_BOX_DEFAULTS.surfaceTransparency,
  );

  const isStudioBox = Boolean(props.studioSelectionBox);
  const drawEdges = isVisibleProp && hasTarget && edgeAlpha > 0 && (isStudioBox || lineThicknessStuds > 0);
  const drawSurfaces = isVisibleProp && hasTarget && surfaceAlpha > 0;
  const visible = drawEdges || drawSurfaces;
  const dpr = clampRange(devicePixelRatio, 1, 3, 1);

  return Object.freeze({
    kind: 'SelectionBox',
    id: props.id,
    adorneeId,
    visible,
    drawEdges,
    drawSurfaces,
    edgeRgba: color3ToRgba(edgeColor, drawEdges ? edgeAlpha : 0),
    surfaceRgba: color3ToRgba(surfaceColor, drawSurfaces ? surfaceAlpha : 0),
    lineThicknessStuds,
    lineThicknessPx: drawEdges
      ? isStudioBox
        ? Number((2.5 * dpr).toFixed(3))
        : computeLineThicknessPx(lineThicknessStuds, cameraDistance, focalLengthPx, dpr)
      : 0,
    studioSelectionBox: isStudioBox,
    useScreenSpaceThickness: isStudioBox,
    bounds: hasTarget ? adorneeBounds : null,
  });
}

/* ============================================================================
 * Roblox Studio 0.751 `Highlight` (`Enum.HighlightDepthMode`: AlwaysOnTop / Occluded)
 * ============================================================================ */

export type HighlightDepthMode = 'AlwaysOnTop' | 'Occluded';

export const HIGHLIGHT_DEPTH_MODE_ENUM = Object.freeze({
  AlwaysOnTop: 0,
  Occluded: 1,
} as const);

/** Roblox engine cap on simultaneously active `Highlight` instances in a scene. */
export const MAX_ACTIVE_HIGHLIGHTS = 31;

export const HIGHLIGHT_DEFAULTS = Object.freeze({
  enabled: true,
  depthMode: 'AlwaysOnTop' as HighlightDepthMode,
  fillColor: Object.freeze({ r: 1, g: 0, b: 0 }) as Color3Rgb,
  fillTransparency: 0.5,
  outlineColor: Object.freeze({ r: 1, g: 1, b: 1 }) as Color3Rgb,
  outlineTransparency: 0,
});

export function normalizeHighlightDepthMode(value: unknown): HighlightDepthMode {
  if (value === 'Occluded' || value === 1 || value === 'Enum.HighlightDepthMode.Occluded') {
    return 'Occluded';
  }
  if (
    value === 'AlwaysOnTop' ||
    value === 0 ||
    value === 'Enum.HighlightDepthMode.AlwaysOnTop'
  ) {
    return 'AlwaysOnTop';
  }
  return HIGHLIGHT_DEFAULTS.depthMode;
}

export interface HighlightProps {
  readonly id?: number | string;
  readonly name?: string;
  /** Explicit `Adornee` target. When null/undefined, Roblox falls back to `parentId`. */
  readonly adorneeId?: number | string | null;
  readonly parentId?: number | string | null;
  readonly enabled?: boolean;
  readonly depthMode?: HighlightDepthMode | number | string;
  readonly fillColor?: Color3Input;
  readonly fillTransparency?: number;
  readonly outlineColor?: Color3Input;
  readonly outlineTransparency?: number;
}

export interface ResolvedHighlightCommand {
  readonly kind: 'Highlight';
  readonly id?: number | string;
  readonly targetId: number | string | null;
  readonly usedParentFallback: boolean;
  readonly visible: boolean;
  readonly depthMode: HighlightDepthMode;
  readonly depthModeValue: 0 | 1;
  /** WebGL depth test state: `false` for `AlwaysOnTop`, `true` for `Occluded`. */
  readonly depthTest: boolean;
  readonly depthWrite: false;
  /** Render pass ordering bucket: `'overlay'` for `AlwaysOnTop`, `'occluded'` for `Occluded`. */
  readonly renderPass: 'overlay' | 'occluded';
  readonly drawFill: boolean;
  readonly drawOutline: boolean;
  readonly fillRgba: Color4Rgba;
  readonly outlineRgba: Color4Rgba;
  readonly outlineThicknessPx: number;
}

export function resolveHighlightCommand(
  props: HighlightProps,
  devicePixelRatio = 1,
): ResolvedHighlightCommand {
  const hasExplicitAdornee = props.adorneeId !== undefined && props.adorneeId !== null;
  const targetId = hasExplicitAdornee ? props.adorneeId! : (props.parentId ?? null);
  const usedParentFallback = !hasExplicitAdornee && targetId !== null;

  const enabled = props.enabled !== false;
  const depthMode = normalizeHighlightDepthMode(props.depthMode);
  const depthModeValue = HIGHLIGHT_DEPTH_MODE_ENUM[depthMode];

  const fillColor = normalizeColor3(props.fillColor, HIGHLIGHT_DEFAULTS.fillColor);
  const outlineColor = normalizeColor3(props.outlineColor, HIGHLIGHT_DEFAULTS.outlineColor);
  const fillAlpha = transparencyToAlpha(props.fillTransparency, HIGHLIGHT_DEFAULTS.fillTransparency);
  const outlineAlpha = transparencyToAlpha(
    props.outlineTransparency,
    HIGHLIGHT_DEFAULTS.outlineTransparency,
  );

  const drawFill = enabled && targetId !== null && fillAlpha > 0;
  const drawOutline = enabled && targetId !== null && outlineAlpha > 0;
  const visible = drawFill || drawOutline;
  const dpr = clampRange(devicePixelRatio, 1, 3, 1);

  return Object.freeze({
    kind: 'Highlight',
    id: props.id,
    targetId,
    usedParentFallback,
    visible,
    depthMode,
    depthModeValue,
    depthTest: depthMode === 'Occluded',
    depthWrite: false,
    renderPass: depthMode === 'AlwaysOnTop' ? 'overlay' : 'occluded',
    drawFill,
    drawOutline,
    fillRgba: color3ToRgba(fillColor, drawFill ? fillAlpha : 0),
    outlineRgba: color3ToRgba(outlineColor, drawOutline ? outlineAlpha : 0),
    outlineThicknessPx: drawOutline ? Number((2.2 * dpr).toFixed(3)) : 0,
  });
}

export interface HighlightBatchResult {
  /** Active highlights capped at `MAX_ACTIVE_HIGHLIGHTS` (31), sorted occluded-first then overlay. */
  readonly active: readonly ResolvedHighlightCommand[];
  /** Highlights dropped due to exceeding the 31-highlight engine limit. */
  readonly overflowCount: number;
}

/**
 * Resolves a batch of `Highlight` instances, enforcing Roblox's 31-active-highlight budget
 * and sorting `Occluded` before `AlwaysOnTop` for deterministic two-pass rendering.
 */
export function resolveHighlightBatch(
  highlights: readonly HighlightProps[],
  devicePixelRatio = 1,
  maxActive = MAX_ACTIVE_HIGHLIGHTS,
): HighlightBatchResult {
  const cap = Math.max(0, Math.floor(Number.isFinite(maxActive) ? maxActive : MAX_ACTIVE_HIGHLIGHTS));
  const occluded: ResolvedHighlightCommand[] = [];
  const overlay: ResolvedHighlightCommand[] = [];
  let visibleTotal = 0;

  for (let i = 0; i < highlights.length; i++) {
    const cmd = resolveHighlightCommand(highlights[i], devicePixelRatio);
    if (!cmd.visible) continue;
    visibleTotal++;
    if (occluded.length + overlay.length >= cap) continue;
    if (cmd.depthMode === 'Occluded') {
      occluded.push(cmd);
    } else {
      overlay.push(cmd);
    }
  }

  return Object.freeze({
    active: Object.freeze([...occluded, ...overlay]),
    overflowCount: Math.max(0, visibleTotal - cap),
  });
}

/* ============================================================================
 * Rotation Basis & Enum.NormalId / Faces / Axes Helpers (Roblox YXZ Right-Handed)
 * ============================================================================ */

export type NormalId = 'Right' | 'Top' | 'Back' | 'Left' | 'Bottom' | 'Front';
export type AxisId = 'X' | 'Y' | 'Z';

export const NORMAL_ID_ENUM = Object.freeze({
  Right: 0,
  Top: 1,
  Back: 2,
  Left: 3,
  Bottom: 4,
  Front: 5,
} as const);

export const NORMAL_ID_LIST: readonly NormalId[] = Object.freeze([
  'Right',
  'Top',
  'Back',
  'Left',
  'Bottom',
  'Front',
]);

export const FACES_BIT = Object.freeze({
  Right: 1 << 0,
  Top: 1 << 1,
  Back: 1 << 2,
  Left: 1 << 3,
  Bottom: 1 << 4,
  Front: 1 << 5,
  All: 0b111111,
} as const);

export const AXES_BIT = Object.freeze({
  X: 1 << 0,
  Y: 1 << 1,
  Z: 1 << 2,
  All: 0b111,
} as const);

export const STUDIO_AXIS_COLORS = Object.freeze({
  X: Object.freeze({ r: 0.898, g: 0.224, b: 0.208 }) as Color3Rgb, // #E53935
  Y: Object.freeze({ r: 0.263, g: 0.627, b: 0.278 }) as Color3Rgb, // #43A047
  Z: Object.freeze({ r: 0.118, g: 0.533, b: 0.898 }) as Color3Rgb, // #1E88E5
});

export interface ObbBasis {
  readonly right: Vec3;
  readonly up: Vec3;
  readonly back: Vec3;
}

/**
 * Computes the orthonormal world-space `(right, up, back)` basis vectors for an OBB's
 * Roblox YXZ Euler angles (degrees).
 */
export function computeObbBasis(rotationDeg?: readonly [number, number, number]): ObbBasis {
  if (!rotationDeg || (rotationDeg[0] === 0 && rotationDeg[1] === 0 && rotationDeg[2] === 0)) {
    return Object.freeze({
      right: Object.freeze({ x: 1, y: 0, z: 0 }),
      up: Object.freeze({ x: 0, y: 1, z: 0 }),
      back: Object.freeze({ x: 0, y: 0, z: 1 }),
    });
  }
  const deg2rad = Math.PI / 180;
  const rx = (Number.isFinite(rotationDeg[0]) ? rotationDeg[0] : 0) * deg2rad;
  const ry = (Number.isFinite(rotationDeg[1]) ? rotationDeg[1] : 0) * deg2rad;
  const rz = (Number.isFinite(rotationDeg[2]) ? rotationDeg[2] : 0) * deg2rad;
  const cx = Math.cos(rx);
  const sx = Math.sin(rx);
  const cy = Math.cos(ry);
  const sy = Math.sin(ry);
  const cz = Math.cos(rz);
  const sz = Math.sin(rz);

  // Columns of Ry * Rx * Rz
  return Object.freeze({
    right: Object.freeze({
      x: cy * cz + sy * sx * sz,
      y: cx * sz,
      z: -sy * cz + cy * sx * sz,
    }),
    up: Object.freeze({
      x: -cy * sz + sy * sx * cz,
      y: cx * cz,
      z: sy * sz + cy * sx * cz,
    }),
    back: Object.freeze({
      x: sy * cx,
      y: -sx,
      z: cy * cx,
    }),
  });
}

function sanitizeVec3(v: Vec3): Vec3 {
  return {
    x: Number.isFinite(v.x) ? v.x : 0,
    y: Number.isFinite(v.y) ? v.y : 0,
    z: Number.isFinite(v.z) ? v.z : 0,
  };
}

function sanitizeSize3(v: Vec3): Vec3 {
  return {
    x: Math.abs(Number.isFinite(v.x) ? v.x : 0),
    y: Math.abs(Number.isFinite(v.y) ? v.y : 0),
    z: Math.abs(Number.isFinite(v.z) ? v.z : 0),
  };
}

function addScaled3(a: Vec3, b: Vec3, s: number): Vec3 {
  return { x: a.x + b.x * s, y: a.y + b.y * s, z: a.z + b.z * s };
}

function negate3(v: Vec3): Vec3 {
  return Object.freeze({ x: -v.x, y: -v.y, z: -v.z });
}

export function normalizeNormalId(value: unknown, fallback: NormalId = 'Right'): NormalId {
  if (typeof value === 'number') {
    if (value >= 0 && value < NORMAL_ID_LIST.length) return NORMAL_ID_LIST[value];
    return fallback;
  }
  if (typeof value === 'string') {
    const clean = value.startsWith('Enum.NormalId.') ? value.slice('Enum.NormalId.'.length) : value;
    for (const n of NORMAL_ID_LIST) {
      if (n.toLowerCase() === clean.toLowerCase()) return n;
    }
  }
  return fallback;
}

export type FacesInput =
  | number
  | readonly NormalId[]
  | Partial<Record<NormalId, boolean>>
  | null
  | undefined;

export function normalizeFacesMask(input: FacesInput, fallback: number = FACES_BIT.All): number {
  if (input == null) return fallback;
  if (typeof input === 'number') {
    return Number.isFinite(input) ? (Math.trunc(input) & FACES_BIT.All) : fallback;
  }
  if (Array.isArray(input)) {
    let mask = 0;
    for (const f of input) {
      const id = tryParseNormalId(f);
      if (id !== null) mask |= FACES_BIT[id];
    }
    return mask;
  }
  if (typeof input === 'object') {
    let mask = 0;
    for (const id of NORMAL_ID_LIST) {
      if ((input as Partial<Record<NormalId, boolean>>)[id]) mask |= FACES_BIT[id];
    }
    return mask;
  }
  return fallback;
}

function tryParseNormalId(value: unknown): NormalId | null {
  if (typeof value === 'number') {
    return Number.isInteger(value) && value >= 0 && value < NORMAL_ID_LIST.length
      ? NORMAL_ID_LIST[value]
      : null;
  }
  if (typeof value === 'string') {
    const clean = value.startsWith('Enum.NormalId.') ? value.slice('Enum.NormalId.'.length) : value;
    for (const n of NORMAL_ID_LIST) {
      if (n.toLowerCase() === clean.toLowerCase()) return n;
    }
  }
  return null;
}

export type AxesInput =
  | number
  | readonly AxisId[]
  | Partial<Record<AxisId, boolean>>
  | null
  | undefined;

export function normalizeAxesMask(input: AxesInput, fallback: number = AXES_BIT.All): number {
  if (input == null) return fallback;
  if (typeof input === 'number') {
    return Number.isFinite(input) ? (Math.trunc(input) & AXES_BIT.All) : fallback;
  }
  if (Array.isArray(input)) {
    let mask = 0;
    for (const a of input) {
      const upper = String(a).replace(/^Enum\.Axis\./i, '').toUpperCase();
      if (upper === 'X') mask |= AXES_BIT.X;
      else if (upper === 'Y') mask |= AXES_BIT.Y;
      else if (upper === 'Z') mask |= AXES_BIT.Z;
    }
    return mask;
  }
  if (typeof input === 'object') {
    const obj = input as Partial<Record<AxisId, boolean>>;
    let mask = 0;
    if (obj.X) mask |= AXES_BIT.X;
    if (obj.Y) mask |= AXES_BIT.Y;
    if (obj.Z) mask |= AXES_BIT.Z;
    return mask;
  }
  return fallback;
}

/* ============================================================================
 * Roblox Studio 0.751 `SelectionSphere` Adornment
 * ============================================================================ */

export const SELECTION_SPHERE_DEFAULTS = Object.freeze({
  color3: SELECTION_BOX_DEFAULTS.color3,
  surfaceColor3: SELECTION_BOX_DEFAULTS.surfaceColor3,
  transparency: 0,
  surfaceTransparency: 1,
  visible: true,
});

export interface SelectionSphereProps {
  readonly id?: number | string;
  readonly name?: string;
  readonly adorneeId?: number | string | null;
  readonly visible?: boolean;
  readonly color3?: Color3Input;
  readonly transparency?: number;
  readonly surfaceColor3?: Color3Input;
  readonly surfaceTransparency?: number;
}

export interface ResolvedSelectionSphereCommand {
  readonly kind: 'SelectionSphere';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly drawOutline: boolean;
  readonly drawSurface: boolean;
  readonly outlineRgba: Color4Rgba;
  readonly surfaceRgba: Color4Rgba;
  readonly center: Vec3 | null;
  /** Ellipsoid semi-axes matching the adornee's OBB extents + slight z-fight margin. */
  readonly radii: Vec3 | null;
  /** Outer bounding sphere radius for 2D/circle fallback rendering. */
  readonly boundingRadius: number;
  readonly rotationDeg: readonly [number, number, number];
}

export function resolveSelectionSphereCommand(
  props: SelectionSphereProps,
  adorneeBounds: Obb3 | null,
): ResolvedSelectionSphereCommand {
  const adorneeId = props.adorneeId ?? null;
  const isVisibleProp = props.visible !== false;
  const hasTarget = adorneeId !== null && adorneeBounds !== null;

  const outlineColor = normalizeColor3(props.color3, SELECTION_SPHERE_DEFAULTS.color3);
  const surfaceColor = normalizeColor3(
    props.surfaceColor3,
    SELECTION_SPHERE_DEFAULTS.surfaceColor3,
  );
  const outlineAlpha = transparencyToAlpha(
    props.transparency,
    SELECTION_SPHERE_DEFAULTS.transparency,
  );
  const surfaceAlpha = transparencyToAlpha(
    props.surfaceTransparency,
    SELECTION_SPHERE_DEFAULTS.surfaceTransparency,
  );

  const drawOutline = isVisibleProp && hasTarget && outlineAlpha > 0;
  const drawSurface = isVisibleProp && hasTarget && surfaceAlpha > 0;
  const visible = drawOutline || drawSurface;

  if (!hasTarget) {
    return Object.freeze({
      kind: 'SelectionSphere',
      id: props.id,
      adorneeId,
      visible: false,
      drawOutline: false,
      drawSurface: false,
      outlineRgba: color3ToRgba(outlineColor, 0),
      surfaceRgba: color3ToRgba(surfaceColor, 0),
      center: null,
      radii: null,
      boundingRadius: 0,
      rotationDeg: Object.freeze([0, 0, 0] as const),
    });
  }

  const margin = 0.02;
  const rx = Math.abs(Number.isFinite(adorneeBounds.size.x) ? adorneeBounds.size.x : 0) * 0.5 + margin;
  const ry = Math.abs(Number.isFinite(adorneeBounds.size.y) ? adorneeBounds.size.y : 0) * 0.5 + margin;
  const rz = Math.abs(Number.isFinite(adorneeBounds.size.z) ? adorneeBounds.size.z : 0) * 0.5 + margin;
  const rot = adorneeBounds.rotationDeg ?? [0, 0, 0];

  return Object.freeze({
    kind: 'SelectionSphere',
    id: props.id,
    adorneeId,
    visible,
    drawOutline,
    drawSurface,
    outlineRgba: color3ToRgba(outlineColor, drawOutline ? outlineAlpha : 0),
    surfaceRgba: color3ToRgba(surfaceColor, drawSurface ? surfaceAlpha : 0),
    center: Object.freeze(sanitizeVec3(adorneeBounds.center)),
    radii: Object.freeze({ x: rx, y: ry, z: rz }),
    boundingRadius: Math.max(rx, ry, rz),
    rotationDeg: Object.freeze([rot[0], rot[1], rot[2]] as const),
  });
}

/* ============================================================================
 * Roblox Studio 0.751 `SurfaceSelection` Adornment
 * ============================================================================ */

export const SURFACE_SELECTION_DEFAULTS = Object.freeze({
  color3: SELECTION_BOX_DEFAULTS.color3,
  transparency: 0,
  targetSurface: 'Right' as NormalId,
  visible: true,
});

export interface SurfaceSelectionProps {
  readonly id?: number | string;
  readonly name?: string;
  readonly adorneeId?: number | string | null;
  readonly visible?: boolean;
  readonly color3?: Color3Input;
  readonly transparency?: number;
  readonly targetSurface?: NormalId | number | string;
}

export interface SurfaceQuadGeometry {
  readonly face: NormalId;
  readonly center: Vec3;
  readonly normal: Vec3;
  /** Four CCW world-space quad corners on the selected face (offset outward by `normalOffset`). */
  readonly corners: readonly [Vec3, Vec3, Vec3, Vec3];
  readonly width: number;
  readonly height: number;
}

export interface ResolvedSurfaceSelectionCommand {
  readonly kind: 'SurfaceSelection';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly targetSurface: NormalId;
  readonly rgba: Color4Rgba;
  readonly quad: SurfaceQuadGeometry | null;
}

/**
 * Computes exact world-space quad corners and outward normal for a face (`Enum.NormalId`) of an OBB.
 */
export function computeObbFaceQuad(
  obb: Obb3,
  face: NormalId,
  normalOffset = 0.015,
): SurfaceQuadGeometry {
  const basis = computeObbBasis(obb.rotationDeg);
  const sz = sanitizeSize3(obb.size);
  const hx = sz.x * 0.5;
  const hy = sz.y * 0.5;
  const hz = sz.z * 0.5;

  let normal: Vec3;
  let uAxis: Vec3;
  let vAxis: Vec3;
  let halfN: number;
  let halfU: number;
  let halfV: number;

  switch (face) {
    case 'Right':
      normal = basis.right;
      uAxis = negate3(basis.back);
      vAxis = basis.up;
      halfN = hx;
      halfU = hz;
      halfV = hy;
      break;
    case 'Left':
      normal = negate3(basis.right);
      uAxis = basis.back;
      vAxis = basis.up;
      halfN = hx;
      halfU = hz;
      halfV = hy;
      break;
    case 'Top':
      normal = basis.up;
      uAxis = basis.right;
      vAxis = negate3(basis.back);
      halfN = hy;
      halfU = hx;
      halfV = hz;
      break;
    case 'Bottom':
      normal = negate3(basis.up);
      uAxis = basis.right;
      vAxis = basis.back;
      halfN = hy;
      halfU = hx;
      halfV = hz;
      break;
    case 'Back':
      normal = basis.back;
      uAxis = basis.right;
      vAxis = basis.up;
      halfN = hz;
      halfU = hx;
      halfV = hy;
      break;
    case 'Front':
      normal = negate3(basis.back);
      uAxis = negate3(basis.right);
      vAxis = basis.up;
      halfN = hz;
      halfU = hx;
      halfV = hy;
      break;
  }

  const center = addScaled3(sanitizeVec3(obb.center), normal, halfN + normalOffset);
  const c0 = addScaled3(addScaled3(center, uAxis, -halfU), vAxis, -halfV);
  const c1 = addScaled3(addScaled3(center, uAxis, halfU), vAxis, -halfV);
  const c2 = addScaled3(addScaled3(center, uAxis, halfU), vAxis, halfV);
  const c3 = addScaled3(addScaled3(center, uAxis, -halfU), vAxis, halfV);

  return Object.freeze({
    face,
    center: Object.freeze(center),
    normal: Object.freeze(normal),
    corners: Object.freeze([
      Object.freeze(c0),
      Object.freeze(c1),
      Object.freeze(c2),
      Object.freeze(c3),
    ] as const),
    width: halfU * 2,
    height: halfV * 2,
  });
}

export function resolveSurfaceSelectionCommand(
  props: SurfaceSelectionProps,
  adorneeBounds: Obb3 | null,
): ResolvedSurfaceSelectionCommand {
  const adorneeId = props.adorneeId ?? null;
  const targetSurface = normalizeNormalId(
    props.targetSurface,
    SURFACE_SELECTION_DEFAULTS.targetSurface,
  );
  const color = normalizeColor3(props.color3, SURFACE_SELECTION_DEFAULTS.color3);
  const alpha = transparencyToAlpha(props.transparency, SURFACE_SELECTION_DEFAULTS.transparency);
  const isVisibleProp = props.visible !== false;
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = isVisibleProp && hasTarget && alpha > 0;

  return Object.freeze({
    kind: 'SurfaceSelection',
    id: props.id,
    adorneeId,
    visible,
    targetSurface,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    quad: visible && adorneeBounds ? computeObbFaceQuad(adorneeBounds, targetSurface) : null,
  });
}

/* ============================================================================
 * Roblox Studio 0.751 `Handles` (`Resize` / `Movement`, `Faces` bitmask)
 * ============================================================================ */

export type HandlesStyle = 'Resize' | 'Movement';

export const HANDLES_STYLE_ENUM = Object.freeze({
  Resize: 0,
  Movement: 1,
} as const);

export const HANDLES_DEFAULTS = Object.freeze({
  color3: SELECTION_BOX_DEFAULTS.color3,
  transparency: 0,
  style: 'Resize' as HandlesStyle,
  facesMask: FACES_BIT.All,
  visible: true,
});

export function normalizeHandlesStyle(value: unknown): HandlesStyle {
  if (value === 'Movement' || value === 1 || value === 'Enum.HandlesStyle.Movement') {
    return 'Movement';
  }
  return 'Resize';
}

export interface HandlesProps {
  readonly id?: number | string;
  readonly name?: string;
  readonly adorneeId?: number | string | null;
  readonly visible?: boolean;
  readonly color3?: Color3Input;
  readonly transparency?: number;
  readonly style?: HandlesStyle | number | string;
  readonly faces?: FacesInput;
  /** Optional: color each handle by its Roblox X/Y/Z axis instead of uniform `color3`. */
  readonly useAxisColors?: boolean;
  /** Distance in studs from face center to handle head (default 1.0 for Resize, 1.8 for Movement). */
  readonly handleOffsetStuds?: number;
}

export interface ResolvedHandleItem {
  readonly face: NormalId;
  readonly axis: AxisId;
  readonly sign: 1 | -1;
  readonly shape: 'sphere' | 'arrow';
  readonly anchorPoint: Vec3;
  readonly handlePosition: Vec3;
  readonly worldNormal: Vec3;
  readonly rgba: Color4Rgba;
}

export interface ResolvedHandlesCommand {
  readonly kind: 'Handles';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly style: HandlesStyle;
  readonly facesMask: number;
  readonly handles: readonly ResolvedHandleItem[];
}

export function resolveHandlesCommand(
  props: HandlesProps,
  adorneeBounds: Obb3 | null,
): ResolvedHandlesCommand {
  const adorneeId = props.adorneeId ?? null;
  const style = normalizeHandlesStyle(props.style);
  const facesMask = normalizeFacesMask(props.faces, HANDLES_DEFAULTS.facesMask);
  const alpha = transparencyToAlpha(props.transparency, HANDLES_DEFAULTS.transparency);
  const isVisibleProp = props.visible !== false;
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = isVisibleProp && hasTarget && alpha > 0 && facesMask !== 0;

  if (!visible || !adorneeBounds) {
    return Object.freeze({
      kind: 'Handles',
      id: props.id,
      adorneeId,
      visible: false,
      style,
      facesMask,
      handles: Object.freeze([]),
    });
  }

  const uniformColor = normalizeColor3(props.color3, HANDLES_DEFAULTS.color3);
  const useAxisColors = Boolean(props.useAxisColors);
  const defaultOffset = style === 'Movement' ? 1.8 : 1.0;
  const offset = clampRange(props.handleOffsetStuds ?? defaultOffset, 0.1, 64, defaultOffset);
  const basis = computeObbBasis(adorneeBounds.rotationDeg);
  const sz = sanitizeSize3(adorneeBounds.size);
  const hx = sz.x * 0.5;
  const hy = sz.y * 0.5;
  const hz = sz.z * 0.5;
  const shape: 'sphere' | 'arrow' = style === 'Movement' ? 'arrow' : 'sphere';

  const faceSpecs: readonly {
    face: NormalId;
    bit: number;
    axis: AxisId;
    sign: 1 | -1;
    normal: Vec3;
    halfExtent: number;
  }[] = [
    { face: 'Right', bit: FACES_BIT.Right, axis: 'X', sign: 1, normal: basis.right, halfExtent: hx },
    { face: 'Left', bit: FACES_BIT.Left, axis: 'X', sign: -1, normal: negate3(basis.right), halfExtent: hx },
    { face: 'Top', bit: FACES_BIT.Top, axis: 'Y', sign: 1, normal: basis.up, halfExtent: hy },
    { face: 'Bottom', bit: FACES_BIT.Bottom, axis: 'Y', sign: -1, normal: negate3(basis.up), halfExtent: hy },
    { face: 'Back', bit: FACES_BIT.Back, axis: 'Z', sign: 1, normal: basis.back, halfExtent: hz },
    { face: 'Front', bit: FACES_BIT.Front, axis: 'Z', sign: -1, normal: negate3(basis.back), halfExtent: hz },
  ];

  const obbCenter = sanitizeVec3(adorneeBounds.center);
  const items: ResolvedHandleItem[] = [];
  for (const spec of faceSpecs) {
    if ((facesMask & spec.bit) === 0) continue;
    const anchor = addScaled3(obbCenter, spec.normal, spec.halfExtent);
    const pos = addScaled3(anchor, spec.normal, offset);
    const col = useAxisColors ? STUDIO_AXIS_COLORS[spec.axis] : uniformColor;
    items.push(
      Object.freeze({
        face: spec.face,
        axis: spec.axis,
        sign: spec.sign,
        shape,
        anchorPoint: Object.freeze(anchor),
        handlePosition: Object.freeze(pos),
        worldNormal: Object.freeze(spec.normal),
        rgba: color3ToRgba(col, alpha),
      }),
    );
  }

  return Object.freeze({
    kind: 'Handles',
    id: props.id,
    adorneeId,
    visible: items.length > 0,
    style,
    facesMask,
    handles: Object.freeze(items),
  });
}

/* ============================================================================
 * Roblox Studio 0.751 `ArcHandles` (`Axes` bitmask + 3D Rotation Rings)
 * ============================================================================ */

export const ARC_HANDLES_DEFAULTS = Object.freeze({
  color3: SELECTION_BOX_DEFAULTS.color3,
  transparency: 0,
  axesMask: AXES_BIT.All,
  visible: true,
});

export interface ArcHandlesProps {
  readonly id?: number | string;
  readonly name?: string;
  readonly adorneeId?: number | string | null;
  readonly visible?: boolean;
  readonly color3?: Color3Input;
  readonly transparency?: number;
  readonly axes?: AxesInput;
  /** Optional: color X/Y/Z rings by Studio's standard RGB axis colors instead of uniform `color3`. */
  readonly useAxisColors?: boolean;
  /** Optional explicit ring radius in studs; defaults to enclosing radius of adornee OBB. */
  readonly radiusStuds?: number;
}

export interface ResolvedArcRing {
  readonly axis: AxisId;
  readonly center: Vec3;
  readonly normal: Vec3;
  readonly tangent: Vec3;
  readonly bitangent: Vec3;
  readonly radius: number;
  readonly rgba: Color4Rgba;
}

export interface ResolvedArcHandlesCommand {
  readonly kind: 'ArcHandles';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly axesMask: number;
  readonly rings: readonly ResolvedArcRing[];
}

export function resolveArcHandlesCommand(
  props: ArcHandlesProps,
  adorneeBounds: Obb3 | null,
): ResolvedArcHandlesCommand {
  const adorneeId = props.adorneeId ?? null;
  const axesMask = normalizeAxesMask(props.axes, ARC_HANDLES_DEFAULTS.axesMask);
  const alpha = transparencyToAlpha(props.transparency, ARC_HANDLES_DEFAULTS.transparency);
  const isVisibleProp = props.visible !== false;
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = isVisibleProp && hasTarget && alpha > 0 && axesMask !== 0;

  if (!visible || !adorneeBounds) {
    return Object.freeze({
      kind: 'ArcHandles',
      id: props.id,
      adorneeId,
      visible: false,
      axesMask,
      rings: Object.freeze([]),
    });
  }

  const uniformColor = normalizeColor3(props.color3, ARC_HANDLES_DEFAULTS.color3);
  const useAxisColors = Boolean(props.useAxisColors);
  const basis = computeObbBasis(adorneeBounds.rotationDeg);
  const sz = sanitizeSize3(adorneeBounds.size);
  const hx = sz.x * 0.5;
  const hy = sz.y * 0.5;
  const hz = sz.z * 0.5;
  const autoRadius = Math.max(hx, hy, hz) * 1.15 + 0.5;
  const radius = clampRange(props.radiusStuds ?? autoRadius, 0.25, 1024, autoRadius);
  const center = Object.freeze(sanitizeVec3(adorneeBounds.center));

  const axisSpecs: readonly {
    axis: AxisId;
    bit: number;
    normal: Vec3;
    tangent: Vec3;
    bitangent: Vec3;
  }[] = [
    { axis: 'X', bit: AXES_BIT.X, normal: basis.right, tangent: basis.up, bitangent: basis.back },
    { axis: 'Y', bit: AXES_BIT.Y, normal: basis.up, tangent: basis.back, bitangent: basis.right },
    { axis: 'Z', bit: AXES_BIT.Z, normal: basis.back, tangent: basis.right, bitangent: basis.up },
  ];

  const rings: ResolvedArcRing[] = [];
  for (const spec of axisSpecs) {
    if ((axesMask & spec.bit) === 0) continue;
    const col = useAxisColors ? STUDIO_AXIS_COLORS[spec.axis] : uniformColor;
    rings.push(
      Object.freeze({
        axis: spec.axis,
        center,
        normal: spec.normal,
        tangent: spec.tangent,
        bitangent: spec.bitangent,
        radius,
        rgba: color3ToRgba(col, alpha),
      }),
    );
  }

  return Object.freeze({
    kind: 'ArcHandles',
    id: props.id,
    adorneeId,
    visible: rings.length > 0,
    axesMask,
    rings: Object.freeze(rings),
  });
}

/**
 * Generates `segments` world-space points along a `ResolvedArcRing` (closed loop when `closeLoop` is true).
 */
export function sampleArcRingPoints(
  ring: ResolvedArcRing,
  segments = 48,
  closeLoop = true,
): Vec3[] {
  const n = Math.max(8, Math.min(256, Math.floor(Number.isFinite(segments) ? segments : 48)));
  const count = closeLoop ? n + 1 : n;
  const pts: Vec3[] = new Array(count);
  const step = (Math.PI * 2) / n;

  for (let i = 0; i < count; i++) {
    const theta = (i === n ? 0 : i) * step;
    const c = Math.cos(theta) * ring.radius;
    const s = Math.sin(theta) * ring.radius;
    pts[i] = {
      x: ring.center.x + ring.tangent.x * c + ring.bitangent.x * s,
      y: ring.center.y + ring.tangent.y * c + ring.bitangent.y * s,
      z: ring.center.z + ring.tangent.z * c + ring.bitangent.z * s,
    };
  }
  return pts;
}

/* ============================================================================
 * SelectionBox 12-Bar 3D Edge Geometry & Model Adornee Bounds Expansion
 * ============================================================================ */

/**
 * Generates the 12 world-space oriented edge bars for a `SelectionBox` with `lineThicknessStuds`.
 * Corners overlap by `t` so all 8 corners join cleanly without gaps.
 */
export function computeSelectionBoxEdgeBars(
  obb: Obb3,
  lineThicknessStuds: number,
): readonly Obb3[] {
  const t = clampRange(lineThicknessStuds, 0, 100, SELECTION_BOX_DEFAULTS.lineThickness);
  if (t <= 0) return Object.freeze([]);
  const basis = computeObbBasis(obb.rotationDeg);
  const cleanSize = sanitizeSize3(obb.size);
  const hx = cleanSize.x * 0.5;
  const hy = cleanSize.y * 0.5;
  const hz = cleanSize.z * 0.5;
  const rot: readonly [number, number, number] = obb.rotationDeg
    ? Object.freeze([obb.rotationDeg[0], obb.rotationDeg[1], obb.rotationDeg[2]] as const)
    : Object.freeze([0, 0, 0] as const);

  const sx = cleanSize.x + t;
  const sy = cleanSize.y + t;
  const sz = cleanSize.z + t;

  const obbCenter = sanitizeVec3(obb.center);
  const bars: Obb3[] = [];
  const signs: readonly (-1 | 1)[] = [-1, 1];

  // 4 edges parallel to local X
  for (const sySign of signs) {
    for (const szSign of signs) {
      const c = addScaled3(addScaled3(obbCenter, basis.up, sySign * hy), basis.back, szSign * hz);
      bars.push(
        Object.freeze({
          center: Object.freeze(c),
          size: Object.freeze({ x: sx, y: t, z: t }),
          rotationDeg: rot,
        }),
      );
    }
  }
  // 4 edges parallel to local Y
  for (const sxSign of signs) {
    for (const szSign of signs) {
      const c = addScaled3(addScaled3(obbCenter, basis.right, sxSign * hx), basis.back, szSign * hz);
      bars.push(
        Object.freeze({
          center: Object.freeze(c),
          size: Object.freeze({ x: t, y: sy, z: t }),
          rotationDeg: rot,
        }),
      );
    }
  }
  // 4 edges parallel to local Z
  for (const sxSign of signs) {
    for (const sySign of signs) {
      const c = addScaled3(addScaled3(obbCenter, basis.right, sxSign * hx), basis.up, sySign * hy);
      bars.push(
        Object.freeze({
          center: Object.freeze(c),
          size: Object.freeze({ x: t, y: t, z: sz }),
          rotationDeg: rot,
        }),
      );
    }
  }
  return Object.freeze(bars);
}

export interface SelectionSceneNode {
  readonly id: number | string;
  readonly parentId?: number | string | null;
  readonly className?: string;
  readonly bounds?: Obb3 | null;
  readonly transparency?: number;
  readonly locked?: boolean;
  readonly primaryPartId?: number | string | null;
}

/**
 * Resolves the world-space OBB for an adornee id:
 * - If the target node has its own `bounds` (e.g., a `BasePart`), returns it directly.
 * - If it is a container (`Model` / `Folder` / `Accessory`), traverses descendants with
 *   cycle protection and returns the combined world AABB as an axis-aligned `Obb3`.
 */
export function resolveAdorneeBounds(
  adorneeId: number | string | null | undefined,
  nodesById: ReadonlyMap<number | string, SelectionSceneNode>,
  childrenByParent?: ReadonlyMap<number | string, readonly (number | string)[]>,
): Obb3 | null {
  if (adorneeId == null) return null;
  const root = nodesById.get(adorneeId);
  if (!root) return null;
  if (root.bounds) return root.bounds;

  // Build adjacency lazily if not provided
  let childMap = childrenByParent;
  if (!childMap) {
    const built = new Map<number | string, (number | string)[]>();
    for (const node of nodesById.values()) {
      if (node.parentId == null) continue;
      let list = built.get(node.parentId);
      if (!list) {
        list = [];
        built.set(node.parentId, list);
      }
      list.push(node.id);
    }
    childMap = built;
  }

  const obbs: Obb3[] = [];
  const visited = new Set<number | string>([root.id]);
  const stack: (number | string)[] = [root.id];

  while (stack.length > 0) {
    const cur = stack.pop()!;
    const children = childMap.get(cur);
    if (!children) continue;
    for (let i = 0; i < children.length; i++) {
      const cid = children[i];
      if (visited.has(cid)) continue;
      visited.add(cid);
      const child = nodesById.get(cid);
      if (!child) continue;
      if (child.bounds) {
        obbs.push(child.bounds);
      }
      stack.push(cid);
    }
  }

  const combined = combineOrientedBounds(obbs);
  if (!combined) return null;
  return Object.freeze({
    center: combined.center,
    size: combined.size,
    rotationDeg: Object.freeze([0, 0, 0] as const),
  });
}

/* ============================================================================
 * Unified Studio 0.751 Selection Render Frame Planner
 * ============================================================================ */

export interface SelectionRenderFrameInput {
  readonly mode?: SelectionRenderMode;
  readonly theme?: string | null;
  readonly paletteOverrides?: StudioSelectionPaletteOverrides | null;
  /** Optional Studio 0.751 selection settings (`ShowHoverOver`, `AnimateHoverOver`, `lineThicknessScale`, colors). */
  readonly settings?: RawStudioSelectionSettings | NormalizedStudioSelectionSettings | null;
  /** Monotonic time in seconds used for `AnimateHoverOver` hover outline pulsing. */
  readonly elapsedSec?: number;
  readonly devicePixelRatio?: number;
  readonly cameraPosition?: Vec3;
  readonly focalLengthPx?: number;
  /** Optional column-major 4x4 View-Projection matrix to frustum-cull offscreen adornments. */
  readonly viewProjectionMatrix?: readonly number[] | Float32Array | null;
  readonly nodes: readonly SelectionSceneNode[];
  readonly selectedIds: readonly (number | string)[];
  readonly hoveredId?: number | string | null;
  readonly selectionBoxes?: readonly SelectionBoxProps[];
  readonly selectionSpheres?: readonly SelectionSphereProps[];
  readonly surfaceSelections?: readonly SurfaceSelectionProps[];
  readonly highlights?: readonly HighlightProps[];
  readonly handles?: readonly HandlesProps[];
  readonly arcHandles?: readonly ArcHandlesProps[];
  readonly boxHandleAdornments?: readonly BoxHandleAdornmentProps[];
  readonly sphereHandleAdornments?: readonly SphereHandleAdornmentProps[];
  readonly cylinderHandleAdornments?: readonly CylinderHandleAdornmentProps[];
  readonly coneHandleAdornments?: readonly ConeHandleAdornmentProps[];
  readonly lineHandleAdornments?: readonly LineHandleAdornmentProps[];
  readonly pyramidHandleAdornments?: readonly PyramidHandleAdornmentProps[];
  readonly imageHandleAdornments?: readonly ImageHandleAdornmentProps[];
  readonly wireframeHandleAdornments?: readonly WireframeHandleAdornmentProps[];
  readonly partLassos?: readonly SelectionPartLassoProps[];
  readonly pointLassos?: readonly SelectionPointLassoProps[];
  /** When true, renders the active selection pivot indicator in Edit Pivot (`#FF9500`) mode. */
  readonly isEditingPivot?: boolean;
  readonly activePivotOffset?: Vec3 | null;
  /** Matches Studio `DraggerService.DraggerCoordinateSpace` (`'Local'` | `'World'`). */
  readonly coordinateSpace?: 'Local' | 'World';
}

export interface PartSelectionDrawItem {
  readonly id: number | string;
  readonly role: PartSelectionRole;
  readonly bounds: Obb3;
  readonly visual: ResolvedPartSelectionVisual;
}

export type AnyResolvedHandleAdornment =
  | ResolvedBoxHandleAdornmentCommand
  | ResolvedSphereHandleAdornmentCommand
  | ResolvedCylinderHandleAdornmentCommand
  | ResolvedConeHandleAdornmentCommand
  | ResolvedLineHandleAdornmentCommand
  | ResolvedPyramidHandleAdornmentCommand
  | ResolvedImageHandleAdornmentCommand
  | ResolvedWireframeHandleAdornmentCommand;

export interface SelectionRenderFrame {
  readonly mode: SelectionRenderMode;
  readonly coordinateSpace: 'Local' | 'World';
  readonly palette: StudioSelectionPalette;
  /** Pass 1: `Highlight` with `DepthMode = Occluded`. */
  readonly occludedHighlights: readonly ResolvedHighlightCommand[];
  readonly expandedOccludedHighlights: readonly ExpandedHighlightAssignment[];
  /** Pass 2 & 3: Selected / hovered parts + multi-select group bbox + `Model.PrimaryPart`. */
  readonly partSelections: readonly PartSelectionDrawItem[];
  readonly groupBounds: Aabb3 | null;
  readonly groupVisual: ResolvedPartSelectionVisual | null;
  /** Pass 4: `SelectionBox`, `SelectionSphere`, `SurfaceSelection` sorted back-to-front by camera distance. */
  readonly selectionBoxes: readonly ResolvedSelectionBoxCommand[];
  readonly selectionSpheres: readonly ResolvedSelectionSphereCommand[];
  readonly surfaceSelections: readonly ResolvedSurfaceSelectionCommand[];
  /** Pass 4b: Concrete `HandleAdornment` subclasses sorted by `AlwaysOnTop`, `ZIndex`, and distance. */
  readonly handleAdornments: readonly AnyResolvedHandleAdornment[];
  /** Pass 5: `Highlight` with `DepthMode = AlwaysOnTop`. */
  readonly overlayHighlights: readonly ResolvedHighlightCommand[];
  readonly expandedOverlayHighlights: readonly ExpandedHighlightAssignment[];
  readonly highlightOverflowCount: number;
  /** Pass 6: Interactive `Handles` and `ArcHandles` gizmos. */
  readonly handles: readonly ResolvedHandlesCommand[];
  readonly arcHandles: readonly ResolvedArcHandlesCommand[];
  /** Pass 6b: `SelectionPartLasso` / `SelectionPointLasso` beams and active Pivot Indicator. */
  readonly lassos: readonly ResolvedSelectionLassoCommand[];
  readonly activePivot: SelectionPivotIndicator | null;
  /** Number of adornments skipped by frustum culling when `viewProjectionMatrix` is supplied. */
  readonly frustumCulledCount: number;
}

function distSq3(a: Vec3, b: Vec3): number {
  const dx = a.x - b.x;
  const dy = a.y - b.y;
  const dz = a.z - b.z;
  return dx * dx + dy * dy + dz * dz;
}

/**
 * Produces a complete, deterministically ordered Studio 0.751 selection render plan for a frame.
 */
export function buildSelectionRenderFrame(
  input: SelectionRenderFrameInput,
): SelectionRenderFrame {
  const normSettings = input.settings
    ? 'paletteOverrides' in input.settings
      ? (input.settings as NormalizedStudioSelectionSettings)
      : normalizeStudioSelectionSettings(input.settings)
    : null;
  const mergedOverrides: StudioSelectionPaletteOverrides | null =
    normSettings && input.paletteOverrides
      ? { ...normSettings.paletteOverrides, ...input.paletteOverrides }
      : (input.paletteOverrides ?? normSettings?.paletteOverrides ?? null);
  const mode = getSelectionRenderMode({
    selectionStyle: input.mode ?? normSettings?.selectionStyle,
  });
  const showHoverOver = normSettings ? normSettings.showHoverOver : true;
  const animateHoverOver = normSettings ? normSettings.animateHoverOver : false;
  const thicknessScale = normSettings ? normSettings.lineThicknessScale : 1;
  const elapsedSec = typeof input.elapsedSec === 'number' && Number.isFinite(input.elapsedSec) ? input.elapsedSec : 0;
  const palette = getStudioSelectionPalette(input.theme, mergedOverrides);
  const dpr = clampRange(input.devicePixelRatio ?? 1, 1, 3, 1);
  const camPos = input.cameraPosition ?? { x: 0, y: 10, z: 12 };
  const focal = input.focalLengthPx ?? 600;

  const nodesById = new Map<number | string, SelectionSceneNode>();
  const childrenByParent = new Map<number | string, (number | string)[]>();
  for (let i = 0; i < input.nodes.length; i++) {
    const n = input.nodes[i];
    nodesById.set(n.id, n);
    if (n.parentId != null) {
      let list = childrenByParent.get(n.parentId);
      if (!list) {
        list = [];
        childrenByParent.set(n.parentId, list);
      }
      list.push(n.id);
    }
  }

  // Expand selected containers (Models/Folders) to their descendant parts, tracking PrimaryPart ids
  const selectedPartIds = new Set<number | string>();
  const primaryPartIds = new Set<number | string>();
  const visitedSel = new Set<number | string>();
  const stack: (number | string)[] = [];

  for (let i = 0; i < input.selectedIds.length; i++) {
    const sid = input.selectedIds[i];
    if (visitedSel.has(sid)) continue;
    visitedSel.add(sid);
    const node = nodesById.get(sid);
    if (!node) continue;
    if (node.primaryPartId != null) primaryPartIds.add(node.primaryPartId);
    if (node.bounds) {
      selectedPartIds.add(node.id);
    } else {
      stack.push(node.id);
    }
  }
  while (stack.length > 0) {
    const cur = stack.pop()!;
    const kids = childrenByParent.get(cur);
    if (!kids) continue;
    for (let i = 0; i < kids.length; i++) {
      const cid = kids[i];
      if (visitedSel.has(cid)) continue;
      visitedSel.add(cid);
      const child = nodesById.get(cid);
      if (!child) continue;
      if (child.primaryPartId != null) primaryPartIds.add(child.primaryPartId);
      if (child.bounds) selectedPartIds.add(child.id);
      stack.push(cid);
    }
  }

  const isMulti = selectedPartIds.size > 1;
  const partSelections: PartSelectionDrawItem[] = [];
  const selectedObbs: Obb3[] = [];
  const hoveredId = input.hoveredId ?? null;

  for (const pid of selectedPartIds) {
    const node = nodesById.get(pid);
    if (!node || !node.bounds) continue;
    selectedObbs.push(node.bounds);
    const role: PartSelectionRole =
      showHoverOver && hoveredId === pid
        ? 'hover_selected'
        : isMulti
          ? 'selected_multi_member'
          : 'selected_single';
    const visual = resolvePartSelectionVisual({
      role,
      mode,
      theme: input.theme,
      paletteOverrides: mergedOverrides,
      partTransparency: node.transparency,
      locked: node.locked,
      devicePixelRatio: dpr,
      thicknessScale,
    });
    if (visual.visible) {
      partSelections.push(Object.freeze({ id: pid, role, bounds: node.bounds, visual }));
    }
  }

  // Per-frame memoization so multiple adornments targeting the same Model don't re-walk descendants
  const adorneeBoundsCache = new Map<number | string, Obb3 | null>();
  const getCachedAdorneeBounds = (id: number | string | null | undefined): Obb3 | null => {
    if (id == null) return null;
    if (adorneeBoundsCache.has(id)) return adorneeBoundsCache.get(id)!;
    const resolved = resolveAdorneeBounds(id, nodesById, childrenByParent);
    adorneeBoundsCache.set(id, resolved);
    return resolved;
  };

  // Hovered unselected part (respects Studio.ShowHoverOver and AnimateHoverOver pulse)
  if (showHoverOver && hoveredId !== null && !selectedPartIds.has(hoveredId)) {
    const hNode = nodesById.get(hoveredId);
    const hBounds = hNode?.bounds ?? getCachedAdorneeBounds(hoveredId);
    if (hBounds) {
      let visual = resolvePartSelectionVisual({
        role: 'hover',
        mode,
        theme: input.theme,
        paletteOverrides: mergedOverrides,
        partTransparency: hNode?.transparency,
        locked: hNode?.locked,
        devicePixelRatio: dpr,
        thicknessScale,
      });
      if (animateHoverOver && visual.visible) {
        const pulsedAlpha = computeHoverPulseAlpha(visual.outlineRgba[3], elapsedSec, true);
        visual = Object.freeze({
          ...visual,
          outlineRgba: Object.freeze([
            visual.outlineRgba[0],
            visual.outlineRgba[1],
            visual.outlineRgba[2],
            pulsedAlpha,
          ] as const),
        });
      }
      if (visual.visible) {
        partSelections.push(Object.freeze({ id: hoveredId, role: 'hover', bounds: hBounds, visual }));
      }
    }
  }

  // Model.PrimaryPart secondary highlights
  for (const ppId of primaryPartIds) {
    const ppNode = nodesById.get(ppId);
    if (!ppNode || !ppNode.bounds) continue;
    const visual = resolvePartSelectionVisual({
      role: 'selected_primary_part',
      mode,
      theme: input.theme,
      paletteOverrides: mergedOverrides,
      partTransparency: ppNode.transparency,
      locked: ppNode.locked,
      devicePixelRatio: dpr,
      thicknessScale,
    });
    if (visual.visible) {
      partSelections.push(
        Object.freeze({ id: ppId, role: 'selected_primary_part', bounds: ppNode.bounds, visual }),
      );
    }
  }

  const groupBounds = isMulti ? combineOrientedBounds(selectedObbs) : null;
  const groupVisual = groupBounds
    ? resolvePartSelectionVisual({
        role: 'selected_multi_group',
        mode,
        theme: input.theme,
        paletteOverrides: mergedOverrides,
        devicePixelRatio: dpr,
        thicknessScale,
      })
    : null;

  const frustumPlanes = input.viewProjectionMatrix
    ? extractFrustumPlanesFromVP(input.viewProjectionMatrix)
    : null;
  let frustumCulledCount = 0;

  // Resolve adornments
  const resolvedBoxes: ResolvedSelectionBoxCommand[] = [];
  if (input.selectionBoxes) {
    for (const sb of input.selectionBoxes) {
      const b = getCachedAdorneeBounds(sb.adorneeId);
      const dist = b ? Math.sqrt(distSq3(camPos, b.center)) : 12;
      const cmd = resolveSelectionBoxCommand(sb, b, dist, focal, dpr);
      if (!cmd.visible) continue;
      if (frustumPlanes && frustumPlanes.length === 6 && cmd.bounds) {
        const r = Math.hypot(cmd.bounds.size.x * 0.5, cmd.bounds.size.y * 0.5, cmd.bounds.size.z * 0.5) + cmd.lineThicknessStuds;
        if (!isSphereInFrustum(frustumPlanes, cmd.bounds.center, r)) {
          frustumCulledCount++;
          continue;
        }
      }
      resolvedBoxes.push(cmd);
    }
    resolvedBoxes.sort(
      (a, b) =>
        (b.bounds ? distSq3(camPos, b.bounds.center) : 0) -
        (a.bounds ? distSq3(camPos, a.bounds.center) : 0),
    );
  }

  const resolvedSpheres: ResolvedSelectionSphereCommand[] = [];
  if (input.selectionSpheres) {
    for (const ss of input.selectionSpheres) {
      const b = getCachedAdorneeBounds(ss.adorneeId);
      const cmd = resolveSelectionSphereCommand(ss, b);
      if (!cmd.visible) continue;
      if (frustumPlanes && frustumPlanes.length === 6 && cmd.center) {
        if (!isSphereInFrustum(frustumPlanes, cmd.center, cmd.boundingRadius)) {
          frustumCulledCount++;
          continue;
        }
      }
      resolvedSpheres.push(cmd);
    }
    resolvedSpheres.sort(
      (a, b) =>
        (b.center ? distSq3(camPos, b.center) : 0) - (a.center ? distSq3(camPos, a.center) : 0),
    );
  }

  const resolvedSurfaces: ResolvedSurfaceSelectionCommand[] = [];
  if (input.surfaceSelections) {
    for (const sf of input.surfaceSelections) {
      const b = getCachedAdorneeBounds(sf.adorneeId);
      const cmd = resolveSurfaceSelectionCommand(sf, b);
      if (!cmd.visible) continue;
      if (frustumPlanes && frustumPlanes.length === 6 && cmd.quad) {
        const r = Math.hypot(cmd.quad.width * 0.5, cmd.quad.height * 0.5);
        if (!isSphereInFrustum(frustumPlanes, cmd.quad.center, r)) {
          frustumCulledCount++;
          continue;
        }
      }
      resolvedSurfaces.push(cmd);
    }
    resolvedSurfaces.sort(
      (a, b) =>
        (b.quad ? distSq3(camPos, b.quad.center) : 0) - (a.quad ? distSq3(camPos, a.quad.center) : 0),
    );
  }

  // Concrete HandleAdornment subclasses (frustum-culled unless AdornCullingMode === 'Never')
  const rawHandleAdornments: AnyResolvedHandleAdornment[] = [];
  const pushHandleAdornment = (
    cmd: AnyResolvedHandleAdornment,
    radius: number,
    cullCenter: Vec3 = cmd.worldPosition,
  ) => {
    if (!cmd.visible) return;
    if (
      frustumPlanes &&
      frustumPlanes.length === 6 &&
      cmd.adornCullingMode !== 'Never' &&
      !isSphereInFrustum(frustumPlanes, cullCenter, radius)
    ) {
      frustumCulledCount++;
      return;
    }
    rawHandleAdornments.push(cmd);
  };

  if (input.boxHandleAdornments) {
    for (const p of input.boxHandleAdornments) {
      const cmd = resolveBoxHandleAdornment(p, getCachedAdorneeBounds(p.adorneeId));
      pushHandleAdornment(cmd, cmd.boundingRadius);
    }
  }
  if (input.sphereHandleAdornments) {
    for (const p of input.sphereHandleAdornments) {
      const cmd = resolveSphereHandleAdornment(p, getCachedAdorneeBounds(p.adorneeId));
      pushHandleAdornment(cmd, cmd.radius);
    }
  }
  if (input.cylinderHandleAdornments) {
    for (const p of input.cylinderHandleAdornments) {
      const cmd = resolveCylinderHandleAdornment(p, getCachedAdorneeBounds(p.adorneeId));
      pushHandleAdornment(cmd, cmd.boundingRadius);
    }
  }
  if (input.coneHandleAdornments) {
    for (const p of input.coneHandleAdornments) {
      const cmd = resolveConeHandleAdornment(p, getCachedAdorneeBounds(p.adorneeId));
      pushHandleAdornment(cmd, cmd.boundingRadius);
    }
  }
  if (input.lineHandleAdornments) {
    for (const p of input.lineHandleAdornments) {
      const cmd = resolveLineHandleAdornment(p, getCachedAdorneeBounds(p.adorneeId), dpr);
      const mid: Vec3 = {
        x: (cmd.startPoint.x + cmd.endPoint.x) * 0.5,
        y: (cmd.startPoint.y + cmd.endPoint.y) * 0.5,
        z: (cmd.startPoint.z + cmd.endPoint.z) * 0.5,
      };
      pushHandleAdornment(cmd, cmd.length * 0.5, mid);
    }
  }
  if (input.pyramidHandleAdornments) {
    for (const p of input.pyramidHandleAdornments) {
      const cmd = resolvePyramidHandleAdornment(p, getCachedAdorneeBounds(p.adorneeId));
      pushHandleAdornment(cmd, cmd.boundingRadius);
    }
  }
  if (input.imageHandleAdornments) {
    for (const p of input.imageHandleAdornments) {
      const cmd = resolveImageHandleAdornment(p, getCachedAdorneeBounds(p.adorneeId));
      pushHandleAdornment(cmd, cmd.boundingRadius);
    }
  }
  if (input.wireframeHandleAdornments) {
    for (const p of input.wireframeHandleAdornments) {
      const cmd = resolveWireframeHandleAdornment(p, getCachedAdorneeBounds(p.adorneeId), dpr);
      pushHandleAdornment(cmd, cmd.boundingRadius);
    }
  }
  const sortedHandleAdornments = Object.freeze(sortHandleAdornments(rawHandleAdornments, camPos));

  // Highlights split into Occluded vs AlwaysOnTop passes with 31-highlight engine cap & child-over-ancestor precedence
  const hlBatch = resolveHighlightBatch(input.highlights ?? [], dpr);
  const expandedAllHighlights = expandHighlightTargets(hlBatch.active, nodesById, childrenByParent);
  const occludedHighlights: ResolvedHighlightCommand[] = [];
  const overlayHighlights: ResolvedHighlightCommand[] = [];
  const expandedOccludedHighlights: ExpandedHighlightAssignment[] = [];
  const expandedOverlayHighlights: ExpandedHighlightAssignment[] = [];
  for (const hl of hlBatch.active) {
    if (hl.depthMode === 'Occluded') occludedHighlights.push(hl);
    else overlayHighlights.push(hl);
  }
  for (const exp of expandedAllHighlights) {
    if (exp.command.depthMode === 'Occluded') expandedOccludedHighlights.push(exp);
    else expandedOverlayHighlights.push(exp);
  }

  const resolvedHandles: ResolvedHandlesCommand[] = [];
  if (input.handles) {
    for (const h of input.handles) {
      const b = getCachedAdorneeBounds(h.adorneeId);
      const cmd = resolveHandlesCommand(h, b);
      if (cmd.visible) resolvedHandles.push(cmd);
    }
  }

  const resolvedArcHandles: ResolvedArcHandlesCommand[] = [];
  if (input.arcHandles) {
    for (const ah of input.arcHandles) {
      const b = getCachedAdorneeBounds(ah.adorneeId);
      const cmd = resolveArcHandlesCommand(ah, b);
      if (cmd.visible) resolvedArcHandles.push(cmd);
    }
  }

  const resolvedLassos: ResolvedSelectionLassoCommand[] = [];
  if (input.partLassos) {
    for (const pl of input.partLassos) {
      const partBounds = pl.partBounds ?? getCachedAdorneeBounds(pl.partId);
      const cmd = resolveSelectionPartLasso(partBounds ? { ...pl, partBounds } : pl);
      if (cmd.visible) resolvedLassos.push(cmd);
    }
  }
  if (input.pointLassos) {
    for (const pt of input.pointLassos) {
      const cmd = resolveSelectionPointLasso(pt);
      if (cmd.visible) resolvedLassos.push(cmd);
    }
  }

  const showPivotIndicator = normSettings ? normSettings.showPivotIndicator : true;
  const isEditingPivot = Boolean(input.isEditingPivot ?? normSettings?.editPivot);
  const pivotBounds: Obb3 | null = groupBounds
    ? { center: groupBounds.center, size: groupBounds.size, rotationDeg: [0, 0, 0] }
    : selectedObbs.length === 1
      ? selectedObbs[0]
      : null;
  const coordinateSpace: 'Local' | 'World' = input.coordinateSpace === 'World' ? 'World' : 'Local';
  const activePivot =
    pivotBounds && (showPivotIndicator || isEditingPivot)
      ? resolveSelectionPivotIndicator(
          pivotBounds,
          input.activePivotOffset,
          isEditingPivot,
          input.theme,
          dpr,
          coordinateSpace,
        )
      : null;

  return Object.freeze({
    mode,
    coordinateSpace,
    palette,
    occludedHighlights: Object.freeze(occludedHighlights),
    expandedOccludedHighlights: Object.freeze(expandedOccludedHighlights),
    partSelections: Object.freeze(partSelections),
    groupBounds,
    groupVisual,
    selectionBoxes: Object.freeze(resolvedBoxes),
    selectionSpheres: Object.freeze(resolvedSpheres),
    surfaceSelections: Object.freeze(resolvedSurfaces),
    handleAdornments: sortedHandleAdornments,
    overlayHighlights: Object.freeze(overlayHighlights),
    expandedOverlayHighlights: Object.freeze(expandedOverlayHighlights),
    highlightOverflowCount: hlBatch.overflowCount,
    handles: Object.freeze(resolvedHandles),
    arcHandles: Object.freeze(resolvedArcHandles),
    lassos: Object.freeze(resolvedLassos),
    activePivot,
    frustumCulledCount,
  });
}

/* ============================================================================
 * Highlight Descendant Expansion & Child-Over-Ancestor Override Precedence
 * ============================================================================ */

export interface ExpandedHighlightAssignment {
  readonly command: ResolvedHighlightCommand;
  /** Concrete descendant `BasePart` ids owned by this highlight after deeper-override resolution. */
  readonly partIds: readonly (number | string)[];
}

/**
 * Computes ancestor depth (0 for root) for cycle-safe precedence comparisons.
 */
function computeNodeDepth(
  id: number | string,
  nodesById: ReadonlyMap<number | string, SelectionSceneNode>,
): number {
  let depth = 0;
  let cur: number | string | null | undefined = id;
  const visited = new Set<number | string>();
  while (cur != null && !visited.has(cur)) {
    visited.add(cur);
    const node = nodesById.get(cur);
    if (!node || node.parentId == null) break;
    cur = node.parentId;
    depth++;
  }
  return depth;
}

/**
 * Expands a resolved `Highlight` batch over the scene hierarchy so `Model` highlights
 * cover all descendant parts, while a deeper `Highlight` on a child `BasePart` or sub-`Model`
 * takes precedence over an ancestor `Highlight` (matching Roblox Studio 0.751).
 */
export function expandHighlightTargets(
  highlights: readonly ResolvedHighlightCommand[],
  nodesById: ReadonlyMap<number | string, SelectionSceneNode>,
  childrenByParent?: ReadonlyMap<number | string, readonly (number | string)[]>,
  skipInvisibleParts = true,
): readonly ExpandedHighlightAssignment[] {
  if (!highlights || highlights.length === 0) return Object.freeze([]);

  let childMap = childrenByParent;
  if (!childMap) {
    const built = new Map<number | string, (number | string)[]>();
    for (const node of nodesById.values()) {
      if (node.parentId == null) continue;
      let list = built.get(node.parentId);
      if (!list) {
        list = [];
        built.set(node.parentId, list);
      }
      list.push(node.id);
    }
    childMap = built;
  }

  // Track best (deepest target) highlight index per part id
  const partOwner = new Map<number | string, { hlIndex: number; depth: number }>();
  const hlOwnedParts: (number | string)[][] = highlights.map(() => []);

  for (let i = 0; i < highlights.length; i++) {
    const hl = highlights[i];
    if (!hl.visible || hl.targetId == null) continue;
    const root = nodesById.get(hl.targetId);
    if (!root) continue;
    const targetDepth = computeNodeDepth(root.id, nodesById);

    const visited = new Set<number | string>([root.id]);
    const stack: (number | string)[] = [root.id];
    while (stack.length > 0) {
      const cur = stack.pop()!;
      const node = nodesById.get(cur);
      if (!node) continue;
      const isInvisible = skipInvisibleParts && clamp01(node.transparency ?? 0, 0) >= 1;
      if (node.bounds && !isInvisible) {
        const existing = partOwner.get(node.id);
        // Deeper target wins; ties keep later highlight (matches Roblox last-added precedence)
        if (!existing || targetDepth >= existing.depth) {
          partOwner.set(node.id, { hlIndex: i, depth: targetDepth });
        }
      }
      const kids = childMap.get(cur);
      if (!kids) continue;
      for (let k = 0; k < kids.length; k++) {
        const cid = kids[k];
        if (!visited.has(cid)) {
          visited.add(cid);
          stack.push(cid);
        }
      }
    }
  }

  for (const [partId, owner] of partOwner.entries()) {
    hlOwnedParts[owner.hlIndex].push(partId);
  }

  const out: ExpandedHighlightAssignment[] = [];
  for (let i = 0; i < highlights.length; i++) {
    if (hlOwnedParts[i].length > 0) {
      out.push(
        Object.freeze({
          command: highlights[i],
          partIds: Object.freeze(hlOwnedParts[i]),
        }),
      );
    }
  }
  return Object.freeze(out);
}

/* ============================================================================
 * HandleAdornment (`AlwaysOnTop`, `ZIndex` -1..10, `SizeRelativeOffset`)
 * ============================================================================ */

export interface HandleAdornmentBaseProps {
  readonly id?: number | string;
  readonly adorneeId?: number | string | null;
  readonly visible?: boolean;
  readonly alwaysOnTop?: boolean;
  /** Roblox `HandleAdornment.ZIndex`: integer clamped to `[-1, 10]` (`-1` = default). */
  readonly zIndex?: number;
  /** Offset in fractions of adornee half-extents (e.g. `{x:0, y:1, z:0}` = top face center). */
  readonly sizeRelativeOffset?: Vec3;
  /** Additional local-space stud offset relative to adornee basis. */
  readonly localOffset?: Vec3;
}

export function normalizeHandleZIndex(value: unknown): number {
  const n = typeof value === 'number' ? value : Number(value);
  if (!Number.isFinite(n)) return -1;
  const i = Math.trunc(n);
  return i < -1 ? -1 : i > 10 ? 10 : i;
}

/**
 * Computes the world-space position of a `HandleAdornment` from its adornee OBB,
 * `SizeRelativeOffset` (fractions of half-extents), and local stud offset.
 */
export function computeHandleAdornmentWorldPosition(
  adorneeBounds: Obb3,
  sizeRelativeOffset?: Vec3 | null,
  localOffset?: Vec3 | null,
): Vec3 {
  const basis = computeObbBasis(adorneeBounds.rotationDeg);
  const sz = sanitizeSize3(adorneeBounds.size);
  const hx = sz.x * 0.5;
  const hy = sz.y * 0.5;
  const hz = sz.z * 0.5;

  const srx = sizeRelativeOffset && Number.isFinite(sizeRelativeOffset.x) ? sizeRelativeOffset.x : 0;
  const sry = sizeRelativeOffset && Number.isFinite(sizeRelativeOffset.y) ? sizeRelativeOffset.y : 0;
  const srz = sizeRelativeOffset && Number.isFinite(sizeRelativeOffset.z) ? sizeRelativeOffset.z : 0;

  const lox = localOffset && Number.isFinite(localOffset.x) ? localOffset.x : 0;
  const loy = localOffset && Number.isFinite(localOffset.y) ? localOffset.y : 0;
  const loz = localOffset && Number.isFinite(localOffset.z) ? localOffset.z : 0;

  const dx = srx * hx + lox;
  const dy = sry * hy + loy;
  const dz = srz * hz + loz;

  const center = sanitizeVec3(adorneeBounds.center);
  return Object.freeze({
    x: center.x + basis.right.x * dx + basis.up.x * dy + basis.back.x * dz,
    y: center.y + basis.right.y * dx + basis.up.y * dy + basis.back.y * dz,
    z: center.z + basis.right.z * dx + basis.up.z * dy + basis.back.z * dz,
  });
}

export interface SortableHandleAdornment {
  readonly alwaysOnTop: boolean;
  readonly zIndex: number;
  readonly worldPosition: Vec3;
}

/**
 * Sorts `HandleAdornment` draw items in Roblox Studio 0.751 render order:
 * 1. Depth-tested (`alwaysOnTop === false`) first, sorted back-to-front by camera distance.
 * 2. Overlay (`alwaysOnTop === true`) second, sorted by ascending `zIndex` (`-1..10`),
 *    then back-to-front by camera distance for ties.
 */
export function sortHandleAdornments<T extends SortableHandleAdornment>(
  items: readonly T[],
  cameraPosition: Vec3,
): T[] {
  return [...items].sort((a, b) => {
    if (a.alwaysOnTop !== b.alwaysOnTop) {
      return a.alwaysOnTop ? 1 : -1;
    }
    if (a.alwaysOnTop) {
      const za = normalizeHandleZIndex(a.zIndex);
      const zb = normalizeHandleZIndex(b.zIndex);
      if (za !== zb) return za - zb;
    }
    return distSq3(cameraPosition, b.worldPosition) - distSq3(cameraPosition, a.worldPosition);
  });
}

/* ============================================================================
 * 3D Ray Hit-Testing for `Handles` and `ArcHandles`
 * ============================================================================ */

export interface Ray3 {
  readonly origin: Vec3;
  /** Direction vector (will be normalized internally if not unit length). */
  readonly direction: Vec3;
}

export interface HandlesRayHit {
  readonly handle: ResolvedHandleItem;
  readonly distance: number;
  readonly hitPoint: Vec3;
}

export interface ArcHandlesRayHit {
  readonly ring: ResolvedArcRing;
  readonly distance: number;
  readonly hitPoint: Vec3;
  /** Angle in radians `[0, 2*PI)` around the ring plane from `ring.tangent`. */
  readonly angleRad: number;
}

function normalizeVec3(v: Vec3): Vec3 | null {
  const len = Math.hypot(v.x, v.y, v.z);
  if (!Number.isFinite(len) || len <= 1e-12) return null;
  return { x: v.x / len, y: v.y / len, z: v.z / len };
}

function dot3(a: Vec3, b: Vec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

/**
 * Picks the closest `Handles` orb/arrow intersected by a world-space 3D ray.
 */
export function hitTestHandlesRay(
  cmd: ResolvedHandlesCommand,
  ray: Ray3,
  pickRadiusStuds = 0.45,
): HandlesRayHit | null {
  if (!cmd.visible || cmd.handles.length === 0) return null;
  const dir = normalizeVec3(ray.direction);
  if (!dir) return null;
  const r = clampRange(pickRadiusStuds, 0.05, 32, 0.45);
  const rSq = r * r;

  let best: HandlesRayHit | null = null;
  for (let i = 0; i < cmd.handles.length; i++) {
    const h = cmd.handles[i];
    const oc = {
      x: ray.origin.x - h.handlePosition.x,
      y: ray.origin.y - h.handlePosition.y,
      z: ray.origin.z - h.handlePosition.z,
    };
    const b = dot3(oc, dir);
    const c = dot3(oc, oc) - rSq;
    const disc = b * b - c;
    if (disc < 0) continue;
    const sqrtD = Math.sqrt(disc);
    let t = -b - sqrtD;
    if (t < 0) t = -b + sqrtD;
    if (t < 0) continue;
    if (!best || t < best.distance) {
      best = Object.freeze({
        handle: h,
        distance: t,
        hitPoint: Object.freeze(addScaled3(ray.origin, dir, t)),
      });
    }
  }
  return best;
}

/**
 * Picks the closest `ArcHandles` rotation ring intersected by a world-space 3D ray
 * within `ringTubeToleranceStuds` of the ring circumference.
 */
export function hitTestArcHandlesRay(
  cmd: ResolvedArcHandlesCommand,
  ray: Ray3,
  ringTubeToleranceStuds = 0.35,
): ArcHandlesRayHit | null {
  if (!cmd.visible || cmd.rings.length === 0) return null;
  const dir = normalizeVec3(ray.direction);
  if (!dir) return null;
  const tol = clampRange(ringTubeToleranceStuds, 0.02, 16, 0.35);

  let best: ArcHandlesRayHit | null = null;
  for (let i = 0; i < cmd.rings.length; i++) {
    const ring = cmd.rings[i];
    const denom = dot3(dir, ring.normal);
    const diff = {
      x: ring.center.x - ray.origin.x,
      y: ring.center.y - ray.origin.y,
      z: ring.center.z - ray.origin.z,
    };

    let t = -1;
    let hitPt: Vec3 | null = null;

    if (Math.abs(denom) >= 1e-3) {
      const tPlane = dot3(diff, ring.normal) / denom;
      if (tPlane >= 0) {
        const pt = addScaled3(ray.origin, dir, tPlane);
        const rx = pt.x - ring.center.x;
        const ry = pt.y - ring.center.y;
        const rz = pt.z - ring.center.z;
        const radialDist = Math.hypot(rx, ry, rz);
        if (Math.abs(radialDist - ring.radius) <= tol) {
          t = tPlane;
          hitPt = pt;
        }
      }
    } else {
      // Grazing / edge-on ray: check perpendicular distance to ring plane and closest point on ray to ring edge
      const planeDist = Math.abs(dot3(diff, ring.normal));
      if (planeDist <= tol) {
        const projT = dot3(diff, dir);
        const closest = addScaled3(ray.origin, dir, Math.max(0, projT));
        const rx = closest.x - ring.center.x;
        const ry = closest.y - ring.center.y;
        const rz = closest.z - ring.center.z;
        const distToCenter = Math.hypot(rx, ry, rz);
        if (distToCenter <= ring.radius + tol) {
          const halfChord = Math.sqrt(
            Math.max(0, (ring.radius + tol) * (ring.radius + tol) - distToCenter * distToCenter),
          );
          const candidateT = Math.max(0, projT - halfChord);
          const pt = addScaled3(ray.origin, dir, candidateT);
          const prx = pt.x - ring.center.x;
          const pry = pt.y - ring.center.y;
          const prz = pt.z - ring.center.z;
          // Project onto ring plane to verify radial band
          const nComp = prx * ring.normal.x + pry * ring.normal.y + prz * ring.normal.z;
          const inPlaneDist = Math.hypot(
            prx - nComp * ring.normal.x,
            pry - nComp * ring.normal.y,
            prz - nComp * ring.normal.z,
          );
          if (Math.abs(inPlaneDist - ring.radius) <= tol && Math.abs(nComp) <= tol) {
            t = candidateT;
            hitPt = pt;
          }
        }
      }
    }

    if (hitPt === null || t < 0) continue;

    if (!best || t < best.distance) {
      const rel = {
        x: hitPt.x - ring.center.x,
        y: hitPt.y - ring.center.y,
        z: hitPt.z - ring.center.z,
      };
      const u = dot3(rel, ring.tangent);
      const v = dot3(rel, ring.bitangent);
      let angleRad = Math.atan2(v, u);
      if (angleRad < 0) angleRad += Math.PI * 2;
      best = Object.freeze({
        ring,
        distance: t,
        hitPoint: Object.freeze(hitPt),
        angleRad,
      });
    }
  }
  return best;
}

/* ============================================================================
 * Concrete Studio 0.751 HandleAdornment Subclasses
 * (Box, Sphere, Cylinder, Cone, Line)
 * ============================================================================ */

export type AdornShading = 'Default' | 'Shaded' | 'XRay' | 'XRayShaded' | 'AlwaysOnTop';
export type AdornCullingMode = 'Automatic' | 'Never';

export function normalizeAdornShading(value: unknown): AdornShading {
  if (typeof value === 'string') {
    const clean = value.replace(/^Enum\.AdornShading\./, '');
    if (
      clean === 'Default' ||
      clean === 'Shaded' ||
      clean === 'XRay' ||
      clean === 'XRayShaded' ||
      clean === 'AlwaysOnTop'
    ) {
      return clean;
    }
  }
  return 'Default';
}

export function normalizeAdornCullingMode(value: unknown): AdornCullingMode {
  if (value === 'Never' || value === 1 || value === 'Enum.AdornCullingMode.Never') {
    return 'Never';
  }
  return 'Automatic';
}

export interface HandleAdornmentColorProps extends HandleAdornmentBaseProps {
  readonly color3?: Color3Input;
  readonly transparency?: number;
  readonly adornCullingMode?: AdornCullingMode | number | string;
}

export interface BoxHandleAdornmentProps extends HandleAdornmentColorProps {
  readonly size?: Vec3;
  readonly shading?: AdornShading | string;
}

export interface ResolvedBoxHandleAdornmentCommand extends SortableHandleAdornment {
  readonly kind: 'BoxHandleAdornment';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly rgba: Color4Rgba;
  readonly size: Vec3;
  readonly rotationDeg: readonly [number, number, number];
  readonly shading: AdornShading;
  readonly adornCullingMode: AdornCullingMode;
  readonly boundingRadius: number;
}

export function resolveBoxHandleAdornment(
  props: BoxHandleAdornmentProps,
  adorneeBounds: Obb3 | null,
): ResolvedBoxHandleAdornmentCommand {
  const adorneeId = props.adorneeId ?? null;
  const color = normalizeColor3(props.color3, SELECTION_BOX_DEFAULTS.color3);
  const alpha = transparencyToAlpha(props.transparency, 0);
  const shading = normalizeAdornShading(props.shading);
  const alwaysOnTop = Boolean(props.alwaysOnTop) || shading === 'AlwaysOnTop';
  const zIndex = normalizeHandleZIndex(props.zIndex);
  const adornCullingMode = normalizeAdornCullingMode(props.adornCullingMode);
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = props.visible !== false && hasTarget && alpha > 0;

  const sx = clampRange(props.size?.x ?? 1, 0, 2048, 1);
  const sy = clampRange(props.size?.y ?? 1, 0, 2048, 1);
  const sz = clampRange(props.size?.z ?? 1, 0, 2048, 1);
  const worldPosition = hasTarget
    ? computeHandleAdornmentWorldPosition(adorneeBounds, props.sizeRelativeOffset, props.localOffset)
    : Object.freeze({ x: 0, y: 0, z: 0 });
  const rot = adorneeBounds?.rotationDeg ?? [0, 0, 0];

  return Object.freeze({
    kind: 'BoxHandleAdornment',
    id: props.id,
    adorneeId,
    visible,
    alwaysOnTop,
    zIndex,
    worldPosition,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    size: Object.freeze({ x: sx, y: sy, z: sz }),
    rotationDeg: Object.freeze([rot[0], rot[1], rot[2]] as const),
    shading,
    adornCullingMode,
    boundingRadius: Math.hypot(sx * 0.5, sy * 0.5, sz * 0.5),
  });
}

export interface SphereHandleAdornmentProps extends HandleAdornmentColorProps {
  readonly radius?: number;
}

export interface ResolvedSphereHandleAdornmentCommand extends SortableHandleAdornment {
  readonly kind: 'SphereHandleAdornment';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly rgba: Color4Rgba;
  readonly radius: number;
  readonly adornCullingMode: AdornCullingMode;
}

export function resolveSphereHandleAdornment(
  props: SphereHandleAdornmentProps,
  adorneeBounds: Obb3 | null,
): ResolvedSphereHandleAdornmentCommand {
  const adorneeId = props.adorneeId ?? null;
  const color = normalizeColor3(props.color3, SELECTION_BOX_DEFAULTS.color3);
  const alpha = transparencyToAlpha(props.transparency, 0);
  const radius = clampRange(props.radius ?? 1, 0, 2048, 1);
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = props.visible !== false && hasTarget && alpha > 0 && radius > 0;
  const worldPosition = hasTarget
    ? computeHandleAdornmentWorldPosition(adorneeBounds, props.sizeRelativeOffset, props.localOffset)
    : Object.freeze({ x: 0, y: 0, z: 0 });

  return Object.freeze({
    kind: 'SphereHandleAdornment',
    id: props.id,
    adorneeId,
    visible,
    alwaysOnTop: Boolean(props.alwaysOnTop),
    zIndex: normalizeHandleZIndex(props.zIndex),
    worldPosition,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    radius,
    adornCullingMode: normalizeAdornCullingMode(props.adornCullingMode),
  });
}

export interface CylinderHandleAdornmentProps extends HandleAdornmentColorProps {
  readonly height?: number;
  readonly radius?: number;
  /** Hollow inner radius (Studio 0.751); clamped to `[0, radius)`. */
  readonly innerRadius?: number;
  /** Sweep angle in degrees `(0, 360]` (Studio 0.751 partial arc cylinder). */
  readonly angle?: number;
}

export interface ResolvedCylinderHandleAdornmentCommand extends SortableHandleAdornment {
  readonly kind: 'CylinderHandleAdornment';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly rgba: Color4Rgba;
  readonly height: number;
  readonly radius: number;
  readonly innerRadius: number;
  readonly angleDeg: number;
  readonly rotationDeg: readonly [number, number, number];
  readonly adornCullingMode: AdornCullingMode;
  readonly boundingRadius: number;
}

export function resolveCylinderHandleAdornment(
  props: CylinderHandleAdornmentProps,
  adorneeBounds: Obb3 | null,
): ResolvedCylinderHandleAdornmentCommand {
  const adorneeId = props.adorneeId ?? null;
  const color = normalizeColor3(props.color3, SELECTION_BOX_DEFAULTS.color3);
  const alpha = transparencyToAlpha(props.transparency, 0);
  const height = clampRange(props.height ?? 1, 0, 2048, 1);
  const radius = clampRange(props.radius ?? 1, 0, 2048, 1);
  const innerRadius = Math.min(clampRange(props.innerRadius ?? 0, 0, 2048, 0), Math.max(0, radius - 1e-4));
  const angleDeg = clampRange(props.angle ?? 360, 0, 360, 360);
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = props.visible !== false && hasTarget && alpha > 0 && height > 0 && radius > 0 && angleDeg > 0;
  const worldPosition = hasTarget
    ? computeHandleAdornmentWorldPosition(adorneeBounds, props.sizeRelativeOffset, props.localOffset)
    : Object.freeze({ x: 0, y: 0, z: 0 });
  const rot = adorneeBounds?.rotationDeg ?? [0, 0, 0];

  return Object.freeze({
    kind: 'CylinderHandleAdornment',
    id: props.id,
    adorneeId,
    visible,
    alwaysOnTop: Boolean(props.alwaysOnTop),
    zIndex: normalizeHandleZIndex(props.zIndex),
    worldPosition,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    height,
    radius,
    innerRadius,
    angleDeg,
    rotationDeg: Object.freeze([rot[0], rot[1], rot[2]] as const),
    adornCullingMode: normalizeAdornCullingMode(props.adornCullingMode),
    boundingRadius: Math.hypot(radius, height * 0.5),
  });
}

export interface ConeHandleAdornmentProps extends HandleAdornmentColorProps {
  readonly height?: number;
  readonly radius?: number;
}

export interface ResolvedConeHandleAdornmentCommand extends SortableHandleAdornment {
  readonly kind: 'ConeHandleAdornment';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly rgba: Color4Rgba;
  readonly height: number;
  readonly radius: number;
  readonly rotationDeg: readonly [number, number, number];
  readonly adornCullingMode: AdornCullingMode;
  readonly boundingRadius: number;
}

export function resolveConeHandleAdornment(
  props: ConeHandleAdornmentProps,
  adorneeBounds: Obb3 | null,
): ResolvedConeHandleAdornmentCommand {
  const adorneeId = props.adorneeId ?? null;
  const color = normalizeColor3(props.color3, SELECTION_BOX_DEFAULTS.color3);
  const alpha = transparencyToAlpha(props.transparency, 0);
  const height = clampRange(props.height ?? 2, 0, 2048, 2);
  const radius = clampRange(props.radius ?? 0.5, 0, 2048, 0.5);
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = props.visible !== false && hasTarget && alpha > 0 && height > 0 && radius > 0;
  const worldPosition = hasTarget
    ? computeHandleAdornmentWorldPosition(adorneeBounds, props.sizeRelativeOffset, props.localOffset)
    : Object.freeze({ x: 0, y: 0, z: 0 });
  const rot = adorneeBounds?.rotationDeg ?? [0, 0, 0];

  return Object.freeze({
    kind: 'ConeHandleAdornment',
    id: props.id,
    adorneeId,
    visible,
    alwaysOnTop: Boolean(props.alwaysOnTop),
    zIndex: normalizeHandleZIndex(props.zIndex),
    worldPosition,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    height,
    radius,
    rotationDeg: Object.freeze([rot[0], rot[1], rot[2]] as const),
    adornCullingMode: normalizeAdornCullingMode(props.adornCullingMode),
    boundingRadius: Math.hypot(radius, height),
  });
}

export interface LineHandleAdornmentProps extends HandleAdornmentColorProps {
  readonly length?: number;
  /** Screen-space thickness in pixels (Roblox `LineHandleAdornment.Thickness`, default 1). */
  readonly thickness?: number;
}

export interface ResolvedLineHandleAdornmentCommand extends SortableHandleAdornment {
  readonly kind: 'LineHandleAdornment';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly rgba: Color4Rgba;
  readonly startPoint: Vec3;
  readonly endPoint: Vec3;
  readonly length: number;
  readonly thicknessPx: number;
  readonly adornCullingMode: AdornCullingMode;
}

export function resolveLineHandleAdornment(
  props: LineHandleAdornmentProps,
  adorneeBounds: Obb3 | null,
  devicePixelRatio = 1,
): ResolvedLineHandleAdornmentCommand {
  const adorneeId = props.adorneeId ?? null;
  const color = normalizeColor3(props.color3, SELECTION_BOX_DEFAULTS.color3);
  const alpha = transparencyToAlpha(props.transparency, 0);
  const length = clampRange(props.length ?? 5, 0, 4096, 5);
  const dpr = clampRange(devicePixelRatio, 1, 3, 1);
  const thicknessPx = clampRange(props.thickness ?? 1, 0, 64, 1) * dpr;
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = props.visible !== false && hasTarget && alpha > 0 && length > 0 && thicknessPx > 0;

  const startPoint = hasTarget
    ? computeHandleAdornmentWorldPosition(adorneeBounds, props.sizeRelativeOffset, props.localOffset)
    : Object.freeze({ x: 0, y: 0, z: 0 });
  // Roblox LineHandleAdornment extends along local LookVector (-Z / -back)
  const basis = computeObbBasis(adorneeBounds?.rotationDeg);
  const endPoint = hasTarget
    ? Object.freeze(addScaled3(startPoint, negate3(basis.back), length))
    : Object.freeze({ x: 0, y: 0, z: 0 });

  return Object.freeze({
    kind: 'LineHandleAdornment',
    id: props.id,
    adorneeId,
    visible,
    alwaysOnTop: Boolean(props.alwaysOnTop),
    zIndex: normalizeHandleZIndex(props.zIndex),
    worldPosition: startPoint,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    startPoint,
    endPoint,
    length,
    thicknessPx: Number(thicknessPx.toFixed(3)),
    adornCullingMode: normalizeAdornCullingMode(props.adornCullingMode),
  });
}

/* ============================================================================
 * Frustum Culling for Adornments (Column-Major 4x4 View-Projection Matrix)
 * ============================================================================ */

export interface FrustumPlane {
  readonly nx: number;
  readonly ny: number;
  readonly nz: number;
  readonly d: number;
}

/**
 * Extracts 6 normalized inward-facing frustum planes (Left, Right, Bottom, Top, Near, Far)
 * from a WebGL column-major 4x4 View-Projection matrix.
 */
export function extractFrustumPlanesFromVP(
  vp: readonly number[] | Float32Array,
): readonly FrustumPlane[] {
  if (!vp || vp.length < 16) return Object.freeze([]);
  const makePlane = (a: number, b: number, c: number, d: number): FrustumPlane => {
    const len = Math.hypot(a, b, c);
    if (!Number.isFinite(len) || len <= 1e-12) {
      return Object.freeze({ nx: 0, ny: 0, nz: 0, d: 1 });
    }
    const inv = 1 / len;
    return Object.freeze({ nx: a * inv, ny: b * inv, nz: c * inv, d: d * inv });
  };

  // Rows of column-major matrix M: row r is [M[r], M[4+r], M[8+r], M[12+r]]
  const r00 = vp[0], r01 = vp[4], r02 = vp[8], r03 = vp[12];
  const r10 = vp[1], r11 = vp[5], r12 = vp[9], r13 = vp[13];
  const r20 = vp[2], r21 = vp[6], r22 = vp[10], r23 = vp[14];
  const r30 = vp[3], r31 = vp[7], r32 = vp[11], r33 = vp[15];

  return Object.freeze([
    makePlane(r30 + r00, r31 + r01, r32 + r02, r33 + r03), // Left
    makePlane(r30 - r00, r31 - r01, r32 - r02, r33 - r03), // Right
    makePlane(r30 + r10, r31 + r11, r32 + r12, r33 + r13), // Bottom
    makePlane(r30 - r10, r31 - r11, r32 - r12, r33 - r13), // Top
    makePlane(r30 + r20, r31 + r21, r32 + r22, r33 + r23), // Near
    makePlane(r30 - r20, r31 - r21, r32 - r22, r33 - r23), // Far
  ]);
}

/**
 * Returns `true` if a world-space bounding sphere intersects or lies inside the frustum.
 */
export function isSphereInFrustum(
  planes: readonly FrustumPlane[],
  center: Vec3,
  radius: number,
): boolean {
  const r = Math.max(0, Number.isFinite(radius) ? radius : 0);
  for (let i = 0; i < planes.length; i++) {
    const p = planes[i];
    if (p.nx * center.x + p.ny * center.y + p.nz * center.z + p.d < -r) {
      return false;
    }
  }
  return true;
}

/* ============================================================================
 * PyramidHandleAdornment, ImageHandleAdornment, WireframeHandleAdornment
 * ============================================================================ */

export interface PyramidHandleAdornmentProps extends HandleAdornmentColorProps {
  readonly height?: number;
  readonly radius?: number;
  readonly sides?: number;
  readonly shading?: AdornShading | string;
}

export interface ResolvedPyramidHandleAdornmentCommand extends SortableHandleAdornment {
  readonly kind: 'PyramidHandleAdornment';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly rgba: Color4Rgba;
  readonly height: number;
  readonly radius: number;
  readonly sides: number;
  readonly shading: AdornShading;
  readonly rotationDeg: readonly [number, number, number];
  readonly adornCullingMode: AdornCullingMode;
  readonly boundingRadius: number;
}

export function resolvePyramidHandleAdornment(
  props: PyramidHandleAdornmentProps,
  adorneeBounds: Obb3 | null,
): ResolvedPyramidHandleAdornmentCommand {
  const adorneeId = props.adorneeId ?? null;
  const color = normalizeColor3(props.color3, SELECTION_BOX_DEFAULTS.color3);
  const alpha = transparencyToAlpha(props.transparency, 0);
  const height = clampRange(props.height ?? 1, 0, 2048, 1);
  const radius = clampRange(props.radius ?? 0.5, 0, 2048, 0.5);
  const sides = Math.round(clampRange(props.sides ?? 4, 3, 64, 4));
  const shading = normalizeAdornShading(props.shading);
  const alwaysOnTop = Boolean(props.alwaysOnTop) || shading === 'AlwaysOnTop';
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = props.visible !== false && hasTarget && alpha > 0 && height > 0 && radius > 0;
  const worldPosition = hasTarget
    ? computeHandleAdornmentWorldPosition(adorneeBounds, props.sizeRelativeOffset, props.localOffset)
    : Object.freeze({ x: 0, y: 0, z: 0 });
  const rot = adorneeBounds?.rotationDeg ?? [0, 0, 0];

  return Object.freeze({
    kind: 'PyramidHandleAdornment',
    id: props.id,
    adorneeId,
    visible,
    alwaysOnTop,
    zIndex: normalizeHandleZIndex(props.zIndex),
    worldPosition,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    height,
    radius,
    sides,
    shading,
    rotationDeg: Object.freeze([rot[0], rot[1], rot[2]] as const),
    adornCullingMode: normalizeAdornCullingMode(props.adornCullingMode),
    boundingRadius: Math.hypot(radius, height),
  });
}

export interface ImageHandleAdornmentProps extends HandleAdornmentColorProps {
  readonly image?: string;
  readonly size?: { readonly x: number; readonly y: number };
}

export interface ResolvedImageHandleAdornmentCommand extends SortableHandleAdornment {
  readonly kind: 'ImageHandleAdornment';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly image: string;
  readonly rgba: Color4Rgba;
  readonly width: number;
  readonly height: number;
  readonly rotationDeg: readonly [number, number, number];
  readonly adornCullingMode: AdornCullingMode;
  readonly boundingRadius: number;
}

export function resolveImageHandleAdornment(
  props: ImageHandleAdornmentProps,
  adorneeBounds: Obb3 | null,
): ResolvedImageHandleAdornmentCommand {
  const adorneeId = props.adorneeId ?? null;
  const image = typeof props.image === 'string' ? props.image.trim() : '';
  const color = normalizeColor3(props.color3, Object.freeze({ r: 1, g: 1, b: 1 }));
  const alpha = transparencyToAlpha(props.transparency, 0);
  const width = clampRange(props.size?.x ?? 1, 0, 2048, 1);
  const height = clampRange(props.size?.y ?? 1, 0, 2048, 1);
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = props.visible !== false && hasTarget && alpha > 0 && width > 0 && height > 0 && image.length > 0;
  const worldPosition = hasTarget
    ? computeHandleAdornmentWorldPosition(adorneeBounds, props.sizeRelativeOffset, props.localOffset)
    : Object.freeze({ x: 0, y: 0, z: 0 });
  const rot = adorneeBounds?.rotationDeg ?? [0, 0, 0];

  return Object.freeze({
    kind: 'ImageHandleAdornment',
    id: props.id,
    adorneeId,
    visible,
    alwaysOnTop: Boolean(props.alwaysOnTop),
    zIndex: normalizeHandleZIndex(props.zIndex),
    worldPosition,
    image,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    width,
    height,
    rotationDeg: Object.freeze([rot[0], rot[1], rot[2]] as const),
    adornCullingMode: normalizeAdornCullingMode(props.adornCullingMode),
    boundingRadius: Math.hypot(width * 0.5, height * 0.5),
  });
}

export interface WireframeHandleAdornmentProps extends HandleAdornmentColorProps {
  readonly scale?: Vec3;
  readonly thickness?: number;
}

export interface ResolvedWireframeHandleAdornmentCommand extends SortableHandleAdornment {
  readonly kind: 'WireframeHandleAdornment';
  readonly id?: number | string;
  readonly adorneeId: number | string | null;
  readonly visible: boolean;
  readonly rgba: Color4Rgba;
  readonly scale: Vec3;
  readonly thicknessPx: number;
  readonly rotationDeg: readonly [number, number, number];
  readonly adornCullingMode: AdornCullingMode;
  readonly boundingRadius: number;
}

export function resolveWireframeHandleAdornment(
  props: WireframeHandleAdornmentProps,
  adorneeBounds: Obb3 | null,
  devicePixelRatio = 1,
): ResolvedWireframeHandleAdornmentCommand {
  const adorneeId = props.adorneeId ?? null;
  const color = normalizeColor3(props.color3, SELECTION_BOX_DEFAULTS.color3);
  const alpha = transparencyToAlpha(props.transparency, 0);
  const sx = clampRange(props.scale?.x ?? 1, 0, 1024, 1);
  const sy = clampRange(props.scale?.y ?? 1, 0, 1024, 1);
  const sz = clampRange(props.scale?.z ?? 1, 0, 1024, 1);
  const dpr = clampRange(devicePixelRatio, 1, 3, 1);
  const thicknessPx = clampRange(props.thickness ?? 1.5, 0.5, 16, 1.5) * dpr;
  const hasTarget = adorneeId !== null && adorneeBounds !== null;
  const visible = props.visible !== false && hasTarget && alpha > 0 && (sx > 0 || sy > 0 || sz > 0);
  const worldPosition = hasTarget
    ? computeHandleAdornmentWorldPosition(adorneeBounds, props.sizeRelativeOffset, props.localOffset)
    : Object.freeze({ x: 0, y: 0, z: 0 });
  const rot = adorneeBounds?.rotationDeg ?? [0, 0, 0];
  const baseRadius = adorneeBounds
    ? Math.hypot(
        adorneeBounds.size.x * 0.5 * sx,
        adorneeBounds.size.y * 0.5 * sy,
        adorneeBounds.size.z * 0.5 * sz,
      )
    : 0;

  return Object.freeze({
    kind: 'WireframeHandleAdornment',
    id: props.id,
    adorneeId,
    visible,
    alwaysOnTop: Boolean(props.alwaysOnTop),
    zIndex: normalizeHandleZIndex(props.zIndex),
    worldPosition,
    rgba: color3ToRgba(color, visible ? alpha : 0),
    scale: Object.freeze({ x: sx, y: sy, z: sz }),
    thicknessPx: Number(thicknessPx.toFixed(3)),
    rotationDeg: Object.freeze([rot[0], rot[1], rot[2]] as const),
    adornCullingMode: normalizeAdornCullingMode(props.adornCullingMode),
    boundingRadius: baseRadius,
  });
}

/* ============================================================================
 * Studio 0.751 Viewport Marquee / Box-Select Visuals & Rect Normalization
 * ============================================================================ */

export interface MarqueeRect {
  readonly x: number;
  readonly y: number;
  readonly width: number;
  readonly height: number;
  readonly minX: number;
  readonly minY: number;
  readonly maxX: number;
  readonly maxY: number;
  readonly isDragging: boolean;
}

export interface SelectionMarqueeVisual {
  readonly borderRgba: Color4Rgba;
  readonly fillRgba: Color4Rgba;
  readonly borderCss: string;
  readonly fillCss: string;
  readonly borderWidthPx: number;
}

/**
 * Normalizes a drag marquee from arbitrary start/end coordinates (handles right-to-left
 * and bottom-to-top drags cleanly) with Studio's standard 4px drag threshold.
 */
export function normalizeMarqueeRect(
  startX: number,
  startY: number,
  endX: number,
  endY: number,
  dragThresholdPx = 4,
): MarqueeRect {
  const sx = Number.isFinite(startX) ? startX : 0;
  const sy = Number.isFinite(startY) ? startY : 0;
  const ex = Number.isFinite(endX) ? endX : 0;
  const ey = Number.isFinite(endY) ? endY : 0;
  const minX = Math.min(sx, ex);
  const minY = Math.min(sy, ey);
  const maxX = Math.max(sx, ex);
  const maxY = Math.max(sy, ey);
  const width = maxX - minX;
  const height = maxY - minY;
  const thresh = Math.max(0, Number.isFinite(dragThresholdPx) ? dragThresholdPx : 4);
  return Object.freeze({
    x: minX,
    y: minY,
    width,
    height,
    minX,
    minY,
    maxX,
    maxY,
    isDragging: width >= thresh || height >= thresh,
  });
}

export function resolveSelectionMarqueeVisual(
  theme?: string | null,
  overrides?: StudioSelectionPaletteOverrides | null,
  devicePixelRatio = 1,
): SelectionMarqueeVisual {
  const palette = getStudioSelectionPalette(theme, overrides);
  const dpr = clampRange(devicePixelRatio, 1, 3, 1);
  const borderRgba = color3ToRgba(palette.selectColor, 0.92);
  const fillRgba = color3ToRgba(palette.selectColor, palette.theme === 'light' ? 0.14 : 0.18);
  return Object.freeze({
    borderRgba,
    fillRgba,
    borderCss: color4ToCssRgba(borderRgba),
    fillCss: color4ToCssRgba(fillRgba),
    borderWidthPx: Number((1 * dpr).toFixed(3)),
  });
}

/* ============================================================================
 * Screen-Space OBB Projection & Marquee Selection Intersection
 * ============================================================================ */

export interface ProjectedScreenPoint {
  readonly x: number;
  readonly y: number;
  readonly ndcZ: number;
  readonly clipW: number;
}

export interface ScreenBoundingRect {
  readonly minX: number;
  readonly minY: number;
  readonly maxX: number;
  readonly maxY: number;
  readonly width: number;
  readonly height: number;
  readonly visibleCorners: number;
}

/**
 * Projects a world-space 3D point into viewport pixel coordinates using a column-major 4x4 VP matrix.
 * Returns `null` when the point lies on or behind the camera near plane (`clipW <= 1e-6`).
 */
export function projectPointToScreen(
  point: Vec3,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
): ProjectedScreenPoint | null {
  if (!vp || vp.length < 16 || viewportWidth <= 0 || viewportHeight <= 0) return null;
  const x = point.x;
  const y = point.y;
  const z = point.z;
  const clipX = vp[0] * x + vp[4] * y + vp[8] * z + vp[12];
  const clipY = vp[1] * x + vp[5] * y + vp[9] * z + vp[13];
  const clipZ = vp[2] * x + vp[6] * y + vp[10] * z + vp[14];
  const clipW = vp[3] * x + vp[7] * y + vp[11] * z + vp[15];
  if (!Number.isFinite(clipW) || clipW <= 1e-6) return null;
  const invW = 1 / clipW;
  const ndcX = clipX * invW;
  const ndcY = clipY * invW;
  const ndcZ = clipZ * invW;
  return Object.freeze({
    x: (ndcX * 0.5 + 0.5) * viewportWidth,
    y: (0.5 - ndcY * 0.5) * viewportHeight,
    ndcZ,
    clipW,
  });
}

const OBB_EDGE_INDICES: readonly (readonly [number, number])[] = Object.freeze([
  [0, 1], [2, 3], [4, 5], [6, 7], // Z edges
  [0, 2], [1, 3], [4, 6], [5, 7], // Y edges
  [0, 4], [1, 5], [2, 6], [3, 7], // X edges
]);

/**
 * Projects all 8 corners of an oriented bounding box to screen space and returns
 * their 2D enclosing rect, or `null` if all corners are behind the camera.
 * When a large part straddles the near plane (`0 < visibleCorners < 8`), clips its
 * 12 edges against `clipW = 1e-4` in homogeneous clip space so the screen rect stays accurate.
 */
export function projectObbToScreenRect(
  obb: Obb3,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
): ScreenBoundingRect | null {
  if (!vp || vp.length < 16 || viewportWidth <= 0 || viewportHeight <= 0) return null;
  const basis = computeObbBasis(obb.rotationDeg);
  const sz = sanitizeSize3(obb.size);
  const hx = sz.x * 0.5;
  const hy = sz.y * 0.5;
  const hz = sz.z * 0.5;

  const clips: [number, number, number, number][] = [];
  let minX = Infinity;
  let minY = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let visibleCorners = 0;
  const nearEps = 1e-4;

  const includeNdc = (ndcX: number, ndcY: number) => {
    const sx = (ndcX * 0.5 + 0.5) * viewportWidth;
    const sy = (0.5 - ndcY * 0.5) * viewportHeight;
    if (sx < minX) minX = sx;
    if (sy < minY) minY = sy;
    if (sx > maxX) maxX = sx;
    if (sy > maxY) maxY = sy;
  };

  for (let sx = -1; sx <= 1; sx += 2) {
    for (let sy = -1; sy <= 1; sy += 2) {
      for (let sz = -1; sz <= 1; sz += 2) {
        const px = obb.center.x + basis.right.x * (sx * hx) + basis.up.x * (sy * hy) + basis.back.x * (sz * hz);
        const py = obb.center.y + basis.right.y * (sx * hx) + basis.up.y * (sy * hy) + basis.back.y * (sz * hz);
        const pz = obb.center.z + basis.right.z * (sx * hx) + basis.up.z * (sy * hy) + basis.back.z * (sz * hz);
        const cx = vp[0] * px + vp[4] * py + vp[8] * pz + vp[12];
        const cy = vp[1] * px + vp[5] * py + vp[9] * pz + vp[13];
        const cz = vp[2] * px + vp[6] * py + vp[10] * pz + vp[14];
        const cw = vp[3] * px + vp[7] * py + vp[11] * pz + vp[15];
        clips.push([cx, cy, cz, cw]);
        if (Number.isFinite(cw) && cw > nearEps) {
          visibleCorners++;
          includeNdc(cx / cw, cy / cw);
        }
      }
    }
  }

  if (visibleCorners === 0) return null;

  // Clip straddling edges against clipW = nearEps so large parts crossing behind the camera don't shrink
  if (visibleCorners < 8) {
    for (let i = 0; i < OBB_EDGE_INDICES.length; i++) {
      const [ia, ib] = OBB_EDGE_INDICES[i];
      const a = clips[ia];
      const b = clips[ib];
      const aIn = Number.isFinite(a[3]) && a[3] > nearEps;
      const bIn = Number.isFinite(b[3]) && b[3] > nearEps;
      if (aIn === bIn) continue;
      const denom = b[3] - a[3];
      if (Math.abs(denom) <= 1e-12) continue;
      const t = (nearEps - a[3]) / denom;
      const cx = a[0] + (b[0] - a[0]) * t;
      const cy = a[1] + (b[1] - a[1]) * t;
      includeNdc(cx / nearEps, cy / nearEps);
    }
  }

  return Object.freeze({
    minX,
    minY,
    maxX,
    maxY,
    width: maxX - minX,
    height: maxY - minY,
    visibleCorners,
  });
}

/**
 * Tests whether a marquee selection rectangle selects a projected part bounding rect.
 * - `'crossing'` (Roblox Studio default): selects if the rects overlap at all.
 * - `'enclosed'`: selects only if the part rect is completely inside the marquee.
 */
export function marqueeIntersectsScreenRect(
  marquee: MarqueeRect,
  rect: ScreenBoundingRect,
  matchMode: 'crossing' | 'enclosed' = 'crossing',
): boolean {
  if (matchMode === 'enclosed') {
    return (
      rect.minX >= marquee.minX &&
      rect.maxX <= marquee.maxX &&
      rect.minY >= marquee.minY &&
      rect.maxY <= marquee.maxY
    );
  }
  return !(
    rect.maxX < marquee.minX ||
    rect.minX > marquee.maxX ||
    rect.maxY < marquee.minY ||
    rect.minY > marquee.maxY
  );
}

/* ============================================================================
 * Studio 0.751 Settings Normalization (`Studio.Selection*` / `HoverOver*`)
 * ============================================================================ */

export interface RawStudioSelectionSettings {
  readonly selectionStyle?: SelectionRenderMode | string | null;
  readonly showHoverOver?: boolean;
  readonly animateHoverOver?: boolean;
  /** Matches `studio_decomp.wasm` verb 77 (`showPivotIndicator`). */
  readonly showPivotIndicator?: boolean;
  /** Matches `studio_decomp.wasm` verb 83 (`editPivot`). */
  readonly editPivot?: boolean;
  /** Matches `studio_decomp.wasm` verb 89 (`moveIncrement`, studs). */
  readonly moveIncrement?: number;
  /** Matches `studio_decomp.wasm` verb 88 (`rotateIncrement`, degrees). */
  readonly rotateIncrement?: number;
  /** Matches `studio_decomp.wasm` verb 80 (`constraintDrawOnTop`). */
  readonly constraintDrawOnTop?: boolean;
  readonly hoverOverColor?: Color3Input;
  readonly activeHoverOverColor?: Color3Input;
  readonly selectColor?: Color3Input;
  readonly activeColor?: Color3Input;
  readonly primaryPartColor?: Color3Input;
  readonly lineThicknessScale?: number;
}

export interface NormalizedStudioSelectionSettings {
  readonly selectionStyle: SelectionRenderMode;
  readonly showHoverOver: boolean;
  readonly animateHoverOver: boolean;
  readonly showPivotIndicator: boolean;
  readonly editPivot: boolean;
  readonly moveIncrement: number;
  readonly rotateIncrement: number;
  readonly constraintDrawOnTop: boolean;
  readonly paletteOverrides: StudioSelectionPaletteOverrides;
  readonly lineThicknessScale: number;
}

export function normalizeStudioSelectionSettings(
  raw?: RawStudioSelectionSettings | null,
): NormalizedStudioSelectionSettings {
  const selectionStyle = getSelectionRenderMode({ selectionStyle: raw?.selectionStyle });
  const showHoverOver = raw?.showHoverOver !== false;
  const animateHoverOver = raw?.animateHoverOver !== false;
  const showPivotIndicator = raw?.showPivotIndicator !== false;
  const editPivot = Boolean(raw?.editPivot);
  const moveIncrement = clampRange(raw?.moveIncrement ?? 1, 0, 128, 1);
  const rotateIncrement = clampRange(raw?.rotateIncrement ?? 45, 0, 180, 45);
  const constraintDrawOnTop = raw?.constraintDrawOnTop !== false;
  const lineThicknessScale = clampRange(raw?.lineThicknessScale ?? 1, 0.25, 4, 1);
  const paletteOverrides: StudioSelectionPaletteOverrides = Object.freeze({
    ...(raw?.selectColor != null ? { selectColor: raw.selectColor } : {}),
    ...(raw?.activeColor != null ? { activeColor: raw.activeColor } : {}),
    ...(raw?.hoverOverColor != null ? { hoverColor: raw.hoverOverColor } : {}),
    ...(raw?.activeHoverOverColor != null ? { activeHoverColor: raw.activeHoverOverColor } : {}),
    ...(raw?.primaryPartColor != null ? { primaryPartColor: raw.primaryPartColor } : {}),
  });

  return Object.freeze({
    selectionStyle,
    showHoverOver,
    animateHoverOver,
    showPivotIndicator,
    editPivot,
    moveIncrement,
    rotateIncrement,
    constraintDrawOnTop,
    paletteOverrides,
    lineThicknessScale,
  });
}

/**
 * Computes Roblox Studio 0.751's gentle hover-outline pulse alpha when `AnimateHoverOver` is enabled.
 */
export function computeHoverPulseAlpha(
  baseAlpha: number,
  elapsedSec: number,
  animateHoverOver = true,
): number {
  const base = clamp01(baseAlpha, 0.78);
  if (!animateHoverOver || !Number.isFinite(elapsedSec)) return base;
  const wave = Math.sin(elapsedSec * Math.PI * 2 * 1.6); // 1.6 Hz subtle breathing pulse
  return clamp01(base + wave * 0.12, base);
}

export interface MarqueeSelectOptions {
  readonly matchMode?: 'crossing' | 'enclosed';
  /** Skip locked parts (default `true`, matching Studio Select tool). */
  readonly ignoreLocked?: boolean;
  /** Skip fully transparent parts (`Transparency >= 1`, default `false`). */
  readonly ignoreInvisible?: boolean;
}

/**
 * Selects all scene nodes whose projected OBB intersects (or is enclosed by) `marquee`.
 */
export function marqueeSelectNodes(
  nodes: readonly SelectionSceneNode[],
  marquee: MarqueeRect,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
  options?: MarqueeSelectOptions,
): (number | string)[] {
  if (!marquee.isDragging || !nodes || nodes.length === 0) return [];
  const matchMode = options?.matchMode ?? 'crossing';
  const ignoreLocked = options?.ignoreLocked !== false;
  const ignoreInvisible = Boolean(options?.ignoreInvisible);
  const planes = extractFrustumPlanesFromVP(vp);
  const selected: (number | string)[] = [];

  for (let i = 0; i < nodes.length; i++) {
    const node = nodes[i];
    if (!node.bounds) continue;
    if (ignoreLocked && node.locked) continue;
    if (ignoreInvisible && clamp01(node.transparency ?? 0, 0) >= 1) continue;
    if (planes.length === 6) {
      const r = Math.hypot(
        node.bounds.size.x * 0.5,
        node.bounds.size.y * 0.5,
        node.bounds.size.z * 0.5,
      );
      if (!isSphereInFrustum(planes, node.bounds.center, r)) continue;
    }
    const rect = projectObbToScreenRect(node.bounds, vp, viewportWidth, viewportHeight);
    if (rect && marqueeIntersectsScreenRect(marquee, rect, matchMode)) {
      selected.push(node.id);
    }
  }
  return selected;
}

/* ============================================================================
 * Roblox Studio 0.751 `SelectionPartLasso`, `SelectionPointLasso` & Pivot Indicator
 * ============================================================================ */

export interface SelectionPartLassoProps {
  readonly id?: number | string;
  readonly visible?: boolean;
  readonly color3?: Color3Input;
  readonly transparency?: number;
  readonly origin?: Vec3 | null;
  /** Target part instance id (`SelectionPartLasso.Part`); auto-resolved in `buildSelectionRenderFrame`. */
  readonly partId?: number | string | null;
  readonly partBounds?: Obb3 | null;
}

export interface SelectionPointLassoProps {
  readonly id?: number | string;
  readonly visible?: boolean;
  readonly color3?: Color3Input;
  readonly transparency?: number;
  readonly origin?: Vec3 | null;
  readonly point?: Vec3 | null;
}

export interface ResolvedSelectionLassoCommand {
  readonly kind: 'SelectionPartLasso' | 'SelectionPointLasso';
  readonly id?: number | string;
  readonly visible: boolean;
  readonly startPoint: Vec3;
  readonly endPoint: Vec3;
  readonly midpoint: Vec3;
  readonly length: number;
  readonly rgba: Color4Rgba;
}

function buildLassoCommand(
  kind: 'SelectionPartLasso' | 'SelectionPointLasso',
  id: number | string | undefined,
  visibleProp: boolean | undefined,
  color3: Color3Input,
  transparency: number | undefined,
  start: Vec3 | null | undefined,
  end: Vec3 | null | undefined,
): ResolvedSelectionLassoCommand {
  const color = normalizeColor3(color3, SELECTION_BOX_DEFAULTS.color3);
  const alpha = transparencyToAlpha(transparency, 0);
  const hasEndpoints = start != null && end != null;
  const s = hasEndpoints ? Object.freeze(sanitizeVec3(start)) : Object.freeze({ x: 0, y: 0, z: 0 });
  const e = hasEndpoints ? Object.freeze(sanitizeVec3(end)) : Object.freeze({ x: 0, y: 0, z: 0 });
  const length = hasEndpoints ? Math.hypot(e.x - s.x, e.y - s.y, e.z - s.z) : 0;
  const visible = visibleProp !== false && hasEndpoints && alpha > 0 && length > 1e-6;
  return Object.freeze({
    kind,
    id,
    visible,
    startPoint: s,
    endPoint: e,
    midpoint: Object.freeze({
      x: (s.x + e.x) * 0.5,
      y: (s.y + e.y) * 0.5,
      z: (s.z + e.z) * 0.5,
    }),
    length,
    rgba: color3ToRgba(color, visible ? alpha : 0),
  });
}

export function resolveSelectionPartLasso(
  props: SelectionPartLassoProps,
): ResolvedSelectionLassoCommand {
  return buildLassoCommand(
    'SelectionPartLasso',
    props.id,
    props.visible,
    props.color3,
    props.transparency,
    props.origin,
    props.partBounds?.center ?? null,
  );
}

export function resolveSelectionPointLasso(
  props: SelectionPointLassoProps,
): ResolvedSelectionLassoCommand {
  return buildLassoCommand(
    'SelectionPointLasso',
    props.id,
    props.visible,
    props.color3,
    props.transparency,
    props.origin,
    props.point,
  );
}

export interface SelectionPivotIndicator {
  readonly worldCenter: Vec3;
  readonly basis: ObbBasis;
  readonly coordinateSpace: 'Local' | 'World';
  readonly isEditingPivot: boolean;
  readonly ringRgba: Color4Rgba;
  readonly centerDotRgba: Color4Rgba;
  readonly radiusPx: number;
}

/**
 * Resolves the Roblox Studio 0.751 Pivot Indicator (`PivotOffset` relative to OBB center & basis)
 * with distinct inactive vs Edit Pivot (`#FF9500`) accent colors and Local vs World axis basis.
 */
export function resolveSelectionPivotIndicator(
  bounds: Obb3,
  pivotLocalOffset?: Vec3 | null,
  isEditingPivot = false,
  theme?: string | null,
  devicePixelRatio = 1,
  coordinateSpace: 'Local' | 'World' = 'Local',
): SelectionPivotIndicator {
  const localBasis = computeObbBasis(bounds.rotationDeg);
  const bc = sanitizeVec3(bounds.center);
  const ox = pivotLocalOffset && Number.isFinite(pivotLocalOffset.x) ? pivotLocalOffset.x : 0;
  const oy = pivotLocalOffset && Number.isFinite(pivotLocalOffset.y) ? pivotLocalOffset.y : 0;
  const oz = pivotLocalOffset && Number.isFinite(pivotLocalOffset.z) ? pivotLocalOffset.z : 0;
  const worldCenter: Vec3 = Object.freeze({
    x: bc.x + localBasis.right.x * ox + localBasis.up.x * oy + localBasis.back.x * oz,
    y: bc.y + localBasis.right.y * ox + localBasis.up.y * oy + localBasis.back.y * oz,
    z: bc.z + localBasis.right.z * ox + localBasis.up.z * oy + localBasis.back.z * oz,
  });
  const basis = coordinateSpace === 'World' ? computeObbBasis(undefined) : localBasis;

  const palette = getStudioSelectionPalette(theme);
  const dpr = clampRange(devicePixelRatio, 1, 3, 1);
  const activeOrange: Color3Rgb = Object.freeze({ r: 1.0, g: 0.584, b: 0.0 }); // #FF9500
  const ringCol = isEditingPivot ? activeOrange : palette.selectColor;
  const dotCol: Color3Rgb = isEditingPivot
    ? Object.freeze({ r: 1, g: 1, b: 1 })
    : palette.activeColor;

  return Object.freeze({
    worldCenter,
    basis,
    coordinateSpace,
    isEditingPivot,
    ringRgba: color3ToRgba(ringCol, isEditingPivot ? 1.0 : 0.85),
    centerDotRgba: color3ToRgba(dotCol, 0.95),
    radiusPx: Number(((isEditingPivot ? 7.5 : 5.5) * dpr).toFixed(3)),
  });
}

/* ============================================================================
 * Interactive `Handles` & `ArcHandles` Drag-Delta Math (Closest-Line & Snap)
 * ============================================================================ */

/**
 * Computes the signed projection (in studs) of a 3D pointer ray onto a `Handles` axis
 * using the exact closest-point-between-two-lines formula. Returns `null` if the ray is
 * parallel to the handle axis.
 */
export function computeHandleDragDistance(
  handle: ResolvedHandleItem,
  ray: Ray3,
  snapStuds = 0,
): number | null {
  const u = normalizeVec3(ray.direction);
  const v = normalizeVec3(handle.worldNormal);
  if (!u || !v) return null;
  const w0: Vec3 = {
    x: ray.origin.x - handle.anchorPoint.x,
    y: ray.origin.y - handle.anchorPoint.y,
    z: ray.origin.z - handle.anchorPoint.z,
  };
  const b = dot3(u, v);
  const denom = 1 - b * b;
  if (denom <= 1e-6) return null;
  const d = dot3(u, w0);
  const e = dot3(v, w0);
  let dist = (e - b * d) / denom;
  // Reject behind-camera ray intersections (prevents drag-to-infinity past the camera horizon)
  const rayT = dist * b - d;
  if (!Number.isFinite(rayT) || rayT < 0) return null;
  if (snapStuds > 0 && Number.isFinite(snapStuds)) {
    dist = Math.round(dist / snapStuds) * snapStuds;
  }
  return dist;
}

/**
 * Computes the shortest signed angular delta in radians `(-PI, PI]` from `startAngleRad`
 * to `currentAngleRad`, optionally snapped to `snapStepDeg` (e.g. 15° or 45°).
 */
export function computeArcHandleAngleDelta(
  startAngleRad: number,
  currentAngleRad: number,
  snapStepDeg = 0,
): number {
  if (!Number.isFinite(startAngleRad) || !Number.isFinite(currentAngleRad)) return 0;
  let delta = (currentAngleRad - startAngleRad) % (Math.PI * 2);
  if (delta > Math.PI) delta -= Math.PI * 2;
  if (delta <= -Math.PI) delta += Math.PI * 2;
  if (snapStepDeg > 0 && Number.isFinite(snapStepDeg)) {
    const stepRad = (snapStepDeg * Math.PI) / 180;
    delta = Math.round(delta / stepRad) * stepRad;
  }
  return delta;
}

/* ============================================================================
 * Canonical WebGL2 Pass State Table for Studio 0.751 Selection Passes
 * ============================================================================ */

export type SelectionGlPassKind =
  | 'highlight_occluded'
  | 'selection_box_fill'
  | 'selection_outline'
  | 'primary_part_outline'
  | 'adornment_surface'
  | 'highlight_overlay'
  | 'handles_gizmo';

export interface SelectionGlPassState {
  readonly pass: SelectionGlPassKind;
  readonly depthTest: boolean;
  readonly depthWrite: boolean;
  readonly blend: boolean;
  readonly cullFace: boolean;
  readonly polygonOffset: boolean;
}

const SELECTION_GL_PASS_STATES: Readonly<Record<SelectionGlPassKind, SelectionGlPassState>> =
  Object.freeze({
    highlight_occluded: Object.freeze({
      pass: 'highlight_occluded',
      depthTest: true,
      depthWrite: false,
      blend: true,
      cullFace: true,
      polygonOffset: true,
    }),
    selection_box_fill: Object.freeze({
      pass: 'selection_box_fill',
      depthTest: true,
      depthWrite: false,
      blend: true,
      cullFace: true,
      polygonOffset: true,
    }),
    selection_outline: Object.freeze({
      pass: 'selection_outline',
      depthTest: true,
      depthWrite: false,
      blend: true,
      cullFace: false,
      polygonOffset: false,
    }),
    primary_part_outline: Object.freeze({
      pass: 'primary_part_outline',
      depthTest: false,
      depthWrite: false,
      blend: true,
      cullFace: false,
      polygonOffset: false,
    }),
    adornment_surface: Object.freeze({
      pass: 'adornment_surface',
      depthTest: true,
      depthWrite: false,
      blend: true,
      cullFace: false,
      polygonOffset: true,
    }),
    highlight_overlay: Object.freeze({
      pass: 'highlight_overlay',
      depthTest: false,
      depthWrite: false,
      blend: true,
      cullFace: true,
      polygonOffset: false,
    }),
    handles_gizmo: Object.freeze({
      pass: 'handles_gizmo',
      depthTest: false,
      depthWrite: false,
      blend: true,
      cullFace: true,
      polygonOffset: false,
    }),
  });

export function getSelectionPassGlState(pass: SelectionGlPassKind): SelectionGlPassState {
  return SELECTION_GL_PASS_STATES[pass];
}

/* ============================================================================
 * Studio 0.751 Adornment Class Metadata Table
 * ============================================================================ */

export type StudioAdornmentClassName =
  | 'SelectionBox'
  | 'SelectionSphere'
  | 'SurfaceSelection'
  | 'Highlight'
  | 'Handles'
  | 'ArcHandles'
  | 'BoxHandleAdornment'
  | 'SphereHandleAdornment'
  | 'CylinderHandleAdornment'
  | 'ConeHandleAdornment'
  | 'LineHandleAdornment'
  | 'PyramidHandleAdornment'
  | 'ImageHandleAdornment'
  | 'WireframeHandleAdornment'
  | 'SelectionPartLasso'
  | 'SelectionPointLasso';

export interface StudioAdornmentClassSpec {
  readonly className: StudioAdornmentClassName;
  readonly baseClass: 'Instance' | 'GuiBase3d' | 'PVAdornment' | 'PartAdornment' | 'HandleAdornment' | 'SelectionLasso';
  readonly supportsAdornee: boolean;
  /** True only for `Highlight` (adorns `Parent` when `Adornee` is nil). */
  readonly fallsBackToParent: boolean;
  readonly supportsSurfaceTransparency: boolean;
  readonly supportsAlwaysOnTop: boolean;
}

export const ADORNMENT_CLASS_SPECS: Readonly<Record<StudioAdornmentClassName, StudioAdornmentClassSpec>> =
  Object.freeze({
    SelectionBox: Object.freeze({
      className: 'SelectionBox',
      baseClass: 'PVAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: true,
      supportsAlwaysOnTop: false,
    }),
    SelectionSphere: Object.freeze({
      className: 'SelectionSphere',
      baseClass: 'PVAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: true,
      supportsAlwaysOnTop: false,
    }),
    SurfaceSelection: Object.freeze({
      className: 'SurfaceSelection',
      baseClass: 'PartAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: false,
    }),
    Highlight: Object.freeze({
      className: 'Highlight',
      baseClass: 'Instance',
      supportsAdornee: true,
      fallsBackToParent: true,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    Handles: Object.freeze({
      className: 'Handles',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: false,
    }),
    ArcHandles: Object.freeze({
      className: 'ArcHandles',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: false,
    }),
    BoxHandleAdornment: Object.freeze({
      className: 'BoxHandleAdornment',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    SphereHandleAdornment: Object.freeze({
      className: 'SphereHandleAdornment',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    CylinderHandleAdornment: Object.freeze({
      className: 'CylinderHandleAdornment',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    ConeHandleAdornment: Object.freeze({
      className: 'ConeHandleAdornment',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    LineHandleAdornment: Object.freeze({
      className: 'LineHandleAdornment',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    PyramidHandleAdornment: Object.freeze({
      className: 'PyramidHandleAdornment',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    ImageHandleAdornment: Object.freeze({
      className: 'ImageHandleAdornment',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    WireframeHandleAdornment: Object.freeze({
      className: 'WireframeHandleAdornment',
      baseClass: 'HandleAdornment',
      supportsAdornee: true,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: true,
    }),
    SelectionPartLasso: Object.freeze({
      className: 'SelectionPartLasso',
      baseClass: 'SelectionLasso',
      supportsAdornee: false,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: false,
    }),
    SelectionPointLasso: Object.freeze({
      className: 'SelectionPointLasso',
      baseClass: 'SelectionLasso',
      supportsAdornee: false,
      fallsBackToParent: false,
      supportsSurfaceTransparency: false,
      supportsAlwaysOnTop: false,
    }),
  });

export function isStudioAdornmentClass(className: string): className is StudioAdornmentClassName {
  return Object.prototype.hasOwnProperty.call(ADORNMENT_CLASS_SPECS, className);
}

/* ============================================================================
 * Raw PascalCase / camelCase Roblox Instance -> Typed Adornment Props Parser
 * ============================================================================ */

export interface RawRobloxAdornmentInstance {
  readonly id?: number | string;
  readonly name?: string;
  readonly Name?: string;
  readonly className?: string;
  readonly ClassName?: string;
  readonly parentId?: number | string | null;
  readonly ParentId?: number | string | null;
  readonly props?: Record<string, unknown> | null;
  readonly [key: string]: unknown;
}

export type ParsedAdornmentEntry =
  | { readonly className: 'SelectionBox'; readonly props: SelectionBoxProps }
  | { readonly className: 'SelectionSphere'; readonly props: SelectionSphereProps }
  | { readonly className: 'SurfaceSelection'; readonly props: SurfaceSelectionProps }
  | { readonly className: 'Highlight'; readonly props: HighlightProps }
  | { readonly className: 'Handles'; readonly props: HandlesProps }
  | { readonly className: 'ArcHandles'; readonly props: ArcHandlesProps }
  | { readonly className: 'BoxHandleAdornment'; readonly props: BoxHandleAdornmentProps }
  | { readonly className: 'SphereHandleAdornment'; readonly props: SphereHandleAdornmentProps }
  | { readonly className: 'CylinderHandleAdornment'; readonly props: CylinderHandleAdornmentProps }
  | { readonly className: 'ConeHandleAdornment'; readonly props: ConeHandleAdornmentProps }
  | { readonly className: 'LineHandleAdornment'; readonly props: LineHandleAdornmentProps }
  | { readonly className: 'PyramidHandleAdornment'; readonly props: PyramidHandleAdornmentProps }
  | { readonly className: 'ImageHandleAdornment'; readonly props: ImageHandleAdornmentProps }
  | { readonly className: 'WireframeHandleAdornment'; readonly props: WireframeHandleAdornmentProps }
  | { readonly className: 'SelectionPartLasso'; readonly props: SelectionPartLassoProps }
  | { readonly className: 'SelectionPointLasso'; readonly props: SelectionPointLassoProps };

function pickProp(
  raw: RawRobloxAdornmentInstance,
  pascal: string,
  camel: string,
): unknown {
  const bag = raw.props;
  if (bag && typeof bag === 'object') {
    if (pascal in bag && bag[pascal] !== undefined) return bag[pascal];
    if (camel in bag && bag[camel] !== undefined) return bag[camel];
  }
  if (pascal in raw && raw[pascal] !== undefined) return raw[pascal];
  if (camel in raw && raw[camel] !== undefined) return raw[camel];
  return undefined;
}

function asOptionalBool(v: unknown): boolean | undefined {
  if (typeof v === 'boolean') return v;
  if (v === 'true' || v === 'True' || v === 1) return true;
  if (v === 'false' || v === 'False' || v === 0) return false;
  return undefined;
}

function asOptionalNum(v: unknown): number | undefined {
  if (v == null || v === '') return undefined;
  const n = typeof v === 'number' ? v : Number(v);
  return Number.isFinite(n) ? n : undefined;
}

function asOptionalId(v: unknown): number | string | null | undefined {
  if (v === null) return null;
  if (typeof v === 'number' && Number.isFinite(v)) return v;
  if (typeof v === 'string' && v.length > 0) return v;
  return undefined;
}

function asOptionalVec3(v: unknown): Vec3 | undefined {
  if (v == null) return undefined;
  if (Array.isArray(v) && v.length >= 3) {
    const x = Number(v[0]);
    const y = Number(v[1]);
    const z = Number(v[2]);
    if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) {
      return Object.freeze({ x, y, z });
    }
    return undefined;
  }
  if (typeof v === 'object') {
    const o = v as Record<string, unknown>;
    const x = Number(o.x ?? o.X);
    const y = Number(o.y ?? o.Y);
    const z = Number(o.z ?? o.Z);
    if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) {
      return Object.freeze({ x, y, z });
    }
  }
  return undefined;
}

function asOptionalVec2(v: unknown): { readonly x: number; readonly y: number } | undefined {
  if (v == null) return undefined;
  if (Array.isArray(v) && v.length >= 2) {
    const x = Number(v[0]);
    const y = Number(v[1]);
    if (Number.isFinite(x) && Number.isFinite(y)) return Object.freeze({ x, y });
    return undefined;
  }
  if (typeof v === 'object') {
    const o = v as Record<string, unknown>;
    const x = Number(o.x ?? o.X);
    const y = Number(o.y ?? o.Y);
    if (Number.isFinite(x) && Number.isFinite(y)) return Object.freeze({ x, y });
  }
  return undefined;
}

function extractHandleBase(
  raw: RawRobloxAdornmentInstance,
  id: number | string | undefined,
  adorneeId: number | string | null | undefined,
): HandleAdornmentColorProps {
  return {
    id,
    adorneeId,
    visible: asOptionalBool(pickProp(raw, 'Visible', 'visible')),
    alwaysOnTop: asOptionalBool(pickProp(raw, 'AlwaysOnTop', 'alwaysOnTop')),
    zIndex: asOptionalNum(pickProp(raw, 'ZIndex', 'zIndex')),
    sizeRelativeOffset: asOptionalVec3(pickProp(raw, 'SizeRelativeOffset', 'sizeRelativeOffset')),
    localOffset: asOptionalVec3(pickProp(raw, 'CFrame', 'localOffset')),
    color3: pickProp(raw, 'Color3', 'color3') as Color3Input,
    transparency: asOptionalNum(pickProp(raw, 'Transparency', 'transparency')),
    adornCullingMode: pickProp(raw, 'AdornCullingMode', 'adornCullingMode') as
      | AdornCullingMode
      | number
      | string,
  };
}

/**
 * Parses a raw `.rbxlx` / WASM / Explorer instance record (supporting both PascalCase
 * Roblox property names and camelCase JS names, top-level or nested under `.props`)
 * into a strongly-typed selection adornment entry. Returns `null` for non-adornment classes.
 */
export function parseRobloxAdornmentInstance(
  raw: RawRobloxAdornmentInstance,
): ParsedAdornmentEntry | null {
  const cls = String(raw.className ?? raw.ClassName ?? '');
  const id = raw.id;
  const name = typeof raw.name === 'string' ? raw.name : typeof raw.Name === 'string' ? raw.Name : undefined;
  const adorneeId =
    asOptionalId(pickProp(raw, 'Adornee', 'adorneeId')) ??
    asOptionalId(pickProp(raw, 'AdorneeId', 'adornee'));
  const parentId = asOptionalId(raw.parentId ?? raw.ParentId);

  switch (cls) {
    case 'SelectionBox':
      return Object.freeze({
        className: 'SelectionBox',
        props: Object.freeze({
          id,
          name,
          adorneeId,
          visible: asOptionalBool(pickProp(raw, 'Visible', 'visible')),
          color3: pickProp(raw, 'Color3', 'color3') as Color3Input,
          transparency: asOptionalNum(pickProp(raw, 'Transparency', 'transparency')),
          lineThickness: asOptionalNum(pickProp(raw, 'LineThickness', 'lineThickness')),
          surfaceColor3: pickProp(raw, 'SurfaceColor3', 'surfaceColor3') as Color3Input,
          surfaceTransparency: asOptionalNum(
            pickProp(raw, 'SurfaceTransparency', 'surfaceTransparency'),
          ),
          studioSelectionBox: asOptionalBool(
            pickProp(raw, 'StudioSelectionBox', 'studioSelectionBox'),
          ),
        }),
      });
    case 'SelectionSphere':
      return Object.freeze({
        className: 'SelectionSphere',
        props: Object.freeze({
          id,
          name,
          adorneeId,
          visible: asOptionalBool(pickProp(raw, 'Visible', 'visible')),
          color3: pickProp(raw, 'Color3', 'color3') as Color3Input,
          transparency: asOptionalNum(pickProp(raw, 'Transparency', 'transparency')),
          surfaceColor3: pickProp(raw, 'SurfaceColor3', 'surfaceColor3') as Color3Input,
          surfaceTransparency: asOptionalNum(
            pickProp(raw, 'SurfaceTransparency', 'surfaceTransparency'),
          ),
        }),
      });
    case 'SurfaceSelection':
      return Object.freeze({
        className: 'SurfaceSelection',
        props: Object.freeze({
          id,
          name,
          adorneeId,
          visible: asOptionalBool(pickProp(raw, 'Visible', 'visible')),
          color3: pickProp(raw, 'Color3', 'color3') as Color3Input,
          transparency: asOptionalNum(pickProp(raw, 'Transparency', 'transparency')),
          targetSurface: pickProp(raw, 'TargetSurface', 'targetSurface') as NormalId | number | string,
        }),
      });
    case 'Highlight':
      return Object.freeze({
        className: 'Highlight',
        props: Object.freeze({
          id,
          name,
          adorneeId,
          parentId,
          enabled: asOptionalBool(pickProp(raw, 'Enabled', 'enabled')),
          depthMode: pickProp(raw, 'DepthMode', 'depthMode') as HighlightDepthMode | number | string,
          fillColor: pickProp(raw, 'FillColor', 'fillColor') as Color3Input,
          fillTransparency: asOptionalNum(pickProp(raw, 'FillTransparency', 'fillTransparency')),
          outlineColor: pickProp(raw, 'OutlineColor', 'outlineColor') as Color3Input,
          outlineTransparency: asOptionalNum(
            pickProp(raw, 'OutlineTransparency', 'outlineTransparency'),
          ),
        }),
      });
    case 'Handles':
      return Object.freeze({
        className: 'Handles',
        props: Object.freeze({
          id,
          name,
          adorneeId,
          visible: asOptionalBool(pickProp(raw, 'Visible', 'visible')),
          color3: pickProp(raw, 'Color3', 'color3') as Color3Input,
          transparency: asOptionalNum(pickProp(raw, 'Transparency', 'transparency')),
          style: pickProp(raw, 'Style', 'style') as HandlesStyle | number | string,
          faces: pickProp(raw, 'Faces', 'faces') as FacesInput,
        }),
      });
    case 'ArcHandles':
      return Object.freeze({
        className: 'ArcHandles',
        props: Object.freeze({
          id,
          name,
          adorneeId,
          visible: asOptionalBool(pickProp(raw, 'Visible', 'visible')),
          color3: pickProp(raw, 'Color3', 'color3') as Color3Input,
          transparency: asOptionalNum(pickProp(raw, 'Transparency', 'transparency')),
          axes: pickProp(raw, 'Axes', 'axes') as AxesInput,
        }),
      });
    case 'BoxHandleAdornment':
      return Object.freeze({
        className: 'BoxHandleAdornment',
        props: Object.freeze({
          ...extractHandleBase(raw, id, adorneeId),
          size: asOptionalVec3(pickProp(raw, 'Size', 'size')),
          shading: pickProp(raw, 'Shading', 'shading') as AdornShading | string,
        }),
      });
    case 'SphereHandleAdornment':
      return Object.freeze({
        className: 'SphereHandleAdornment',
        props: Object.freeze({
          ...extractHandleBase(raw, id, adorneeId),
          radius: asOptionalNum(pickProp(raw, 'Radius', 'radius')),
        }),
      });
    case 'CylinderHandleAdornment':
      return Object.freeze({
        className: 'CylinderHandleAdornment',
        props: Object.freeze({
          ...extractHandleBase(raw, id, adorneeId),
          height: asOptionalNum(pickProp(raw, 'Height', 'height')),
          radius: asOptionalNum(pickProp(raw, 'Radius', 'radius')),
          innerRadius: asOptionalNum(pickProp(raw, 'InnerRadius', 'innerRadius')),
          angle: asOptionalNum(pickProp(raw, 'Angle', 'angle')),
        }),
      });
    case 'ConeHandleAdornment':
      return Object.freeze({
        className: 'ConeHandleAdornment',
        props: Object.freeze({
          ...extractHandleBase(raw, id, adorneeId),
          height: asOptionalNum(pickProp(raw, 'Height', 'height')),
          radius: asOptionalNum(pickProp(raw, 'Radius', 'radius')),
        }),
      });
    case 'LineHandleAdornment':
      return Object.freeze({
        className: 'LineHandleAdornment',
        props: Object.freeze({
          ...extractHandleBase(raw, id, adorneeId),
          length: asOptionalNum(pickProp(raw, 'Length', 'length')),
          thickness: asOptionalNum(pickProp(raw, 'Thickness', 'thickness')),
        }),
      });
    case 'PyramidHandleAdornment':
      return Object.freeze({
        className: 'PyramidHandleAdornment',
        props: Object.freeze({
          ...extractHandleBase(raw, id, adorneeId),
          height: asOptionalNum(pickProp(raw, 'Height', 'height')),
          radius: asOptionalNum(pickProp(raw, 'Radius', 'radius')),
          sides: asOptionalNum(pickProp(raw, 'Sides', 'sides')),
          shading: pickProp(raw, 'Shading', 'shading') as AdornShading | string,
        }),
      });
    case 'ImageHandleAdornment':
      return Object.freeze({
        className: 'ImageHandleAdornment',
        props: Object.freeze({
          ...extractHandleBase(raw, id, adorneeId),
          image: typeof pickProp(raw, 'Image', 'image') === 'string'
            ? (pickProp(raw, 'Image', 'image') as string)
            : undefined,
          size: asOptionalVec2(pickProp(raw, 'Size', 'size')),
        }),
      });
    case 'WireframeHandleAdornment':
      return Object.freeze({
        className: 'WireframeHandleAdornment',
        props: Object.freeze({
          ...extractHandleBase(raw, id, adorneeId),
          scale: asOptionalVec3(pickProp(raw, 'Scale', 'scale')),
          thickness: asOptionalNum(pickProp(raw, 'Thickness', 'thickness')),
        }),
      });
    case 'SelectionPartLasso':
      return Object.freeze({
        className: 'SelectionPartLasso',
        props: Object.freeze({
          id,
          visible: asOptionalBool(pickProp(raw, 'Visible', 'visible')),
          color3: pickProp(raw, 'Color3', 'color3') as Color3Input,
          transparency: asOptionalNum(pickProp(raw, 'Transparency', 'transparency')),
          origin: asOptionalVec3(pickProp(raw, 'Origin', 'origin')),
          partId: asOptionalId(pickProp(raw, 'Part', 'partId')),
        }),
      });
    case 'SelectionPointLasso':
      return Object.freeze({
        className: 'SelectionPointLasso',
        props: Object.freeze({
          id,
          visible: asOptionalBool(pickProp(raw, 'Visible', 'visible')),
          color3: pickProp(raw, 'Color3', 'color3') as Color3Input,
          transparency: asOptionalNum(pickProp(raw, 'Transparency', 'transparency')),
          origin: asOptionalVec3(pickProp(raw, 'Origin', 'origin')),
          point: asOptionalVec3(pickProp(raw, 'Point', 'point')),
        }),
      });
    default:
      return null;
  }
}

export interface CollectedSceneAdornments {
  readonly selectionBoxes: readonly SelectionBoxProps[];
  readonly selectionSpheres: readonly SelectionSphereProps[];
  readonly surfaceSelections: readonly SurfaceSelectionProps[];
  readonly highlights: readonly HighlightProps[];
  readonly handles: readonly HandlesProps[];
  readonly arcHandles: readonly ArcHandlesProps[];
  readonly boxHandleAdornments: readonly BoxHandleAdornmentProps[];
  readonly sphereHandleAdornments: readonly SphereHandleAdornmentProps[];
  readonly cylinderHandleAdornments: readonly CylinderHandleAdornmentProps[];
  readonly coneHandleAdornments: readonly ConeHandleAdornmentProps[];
  readonly lineHandleAdornments: readonly LineHandleAdornmentProps[];
  readonly pyramidHandleAdornments: readonly PyramidHandleAdornmentProps[];
  readonly imageHandleAdornments: readonly ImageHandleAdornmentProps[];
  readonly wireframeHandleAdornments: readonly WireframeHandleAdornmentProps[];
  readonly partLassos: readonly SelectionPartLassoProps[];
  readonly pointLassos: readonly SelectionPointLassoProps[];
}

/**
 * Single-pass collector turning raw Explorer / scene instances into typed adornment arrays
 * that can be spread directly into `buildSelectionRenderFrame()`.
 */
export function collectAdornmentsFromScene(
  instances: readonly RawRobloxAdornmentInstance[],
): CollectedSceneAdornments {
  const selectionBoxes: SelectionBoxProps[] = [];
  const selectionSpheres: SelectionSphereProps[] = [];
  const surfaceSelections: SurfaceSelectionProps[] = [];
  const highlights: HighlightProps[] = [];
  const handles: HandlesProps[] = [];
  const arcHandles: ArcHandlesProps[] = [];
  const boxHandleAdornments: BoxHandleAdornmentProps[] = [];
  const sphereHandleAdornments: SphereHandleAdornmentProps[] = [];
  const cylinderHandleAdornments: CylinderHandleAdornmentProps[] = [];
  const coneHandleAdornments: ConeHandleAdornmentProps[] = [];
  const lineHandleAdornments: LineHandleAdornmentProps[] = [];
  const pyramidHandleAdornments: PyramidHandleAdornmentProps[] = [];
  const imageHandleAdornments: ImageHandleAdornmentProps[] = [];
  const wireframeHandleAdornments: WireframeHandleAdornmentProps[] = [];
  const partLassos: SelectionPartLassoProps[] = [];
  const pointLassos: SelectionPointLassoProps[] = [];

  for (let i = 0; i < instances.length; i++) {
    const parsed = parseRobloxAdornmentInstance(instances[i]);
    if (!parsed) continue;
    switch (parsed.className) {
      case 'SelectionBox': selectionBoxes.push(parsed.props); break;
      case 'SelectionSphere': selectionSpheres.push(parsed.props); break;
      case 'SurfaceSelection': surfaceSelections.push(parsed.props); break;
      case 'Highlight': highlights.push(parsed.props); break;
      case 'Handles': handles.push(parsed.props); break;
      case 'ArcHandles': arcHandles.push(parsed.props); break;
      case 'BoxHandleAdornment': boxHandleAdornments.push(parsed.props); break;
      case 'SphereHandleAdornment': sphereHandleAdornments.push(parsed.props); break;
      case 'CylinderHandleAdornment': cylinderHandleAdornments.push(parsed.props); break;
      case 'ConeHandleAdornment': coneHandleAdornments.push(parsed.props); break;
      case 'LineHandleAdornment': lineHandleAdornments.push(parsed.props); break;
      case 'PyramidHandleAdornment': pyramidHandleAdornments.push(parsed.props); break;
      case 'ImageHandleAdornment': imageHandleAdornments.push(parsed.props); break;
      case 'WireframeHandleAdornment': wireframeHandleAdornments.push(parsed.props); break;
      case 'SelectionPartLasso': partLassos.push(parsed.props); break;
      case 'SelectionPointLasso': pointLassos.push(parsed.props); break;
    }
  }

  return Object.freeze({
    selectionBoxes: Object.freeze(selectionBoxes),
    selectionSpheres: Object.freeze(selectionSpheres),
    surfaceSelections: Object.freeze(surfaceSelections),
    highlights: Object.freeze(highlights),
    handles: Object.freeze(handles),
    arcHandles: Object.freeze(arcHandles),
    boxHandleAdornments: Object.freeze(boxHandleAdornments),
    sphereHandleAdornments: Object.freeze(sphereHandleAdornments),
    cylinderHandleAdornments: Object.freeze(cylinderHandleAdornments),
    coneHandleAdornments: Object.freeze(coneHandleAdornments),
    lineHandleAdornments: Object.freeze(lineHandleAdornments),
    pyramidHandleAdornments: Object.freeze(pyramidHandleAdornments),
    imageHandleAdornments: Object.freeze(imageHandleAdornments),
    wireframeHandleAdornments: Object.freeze(wireframeHandleAdornments),
    partLassos: Object.freeze(partLassos),
    pointLassos: Object.freeze(pointLassos),
  });
}

/* ============================================================================
 * Rotated OBB Face Ray-Picking (for `SurfaceSelection` & Studio Surface Tool)
 * ============================================================================ */

export interface ObbFaceRayHit {
  readonly face: NormalId;
  readonly distance: number;
  readonly hitPoint: Vec3;
  readonly worldNormal: Vec3;
}

/**
 * Performs an exact Kay-Kajiya slab intersection of a 3D world ray against a rotated OBB
 * and returns the hit `Enum.NormalId` face, hit distance, hit point, and outward world normal.
 */
export function pickObbFaceByRay(obb: Obb3, ray: Ray3): ObbFaceRayHit | null {
  const dir = normalizeVec3(ray.direction);
  if (!dir) return null;
  const center = sanitizeVec3(obb.center);
  const sz = sanitizeSize3(obb.size);
  const hx = sz.x * 0.5;
  const hy = sz.y * 0.5;
  const hz = sz.z * 0.5;
  if (hx <= 0 && hy <= 0 && hz <= 0) return null;

  const basis = computeObbBasis(obb.rotationDeg);
  const rel: Vec3 = {
    x: ray.origin.x - center.x,
    y: ray.origin.y - center.y,
    z: ray.origin.z - center.z,
  };

  // Transform ray into OBB local space
  const ox = dot3(rel, basis.right);
  const oy = dot3(rel, basis.up);
  const oz = dot3(rel, basis.back);
  const dx = dot3(dir, basis.right);
  const dy = dot3(dir, basis.up);
  const dz = dot3(dir, basis.back);

  let tMin = -Infinity;
  let tMax = Infinity;
  let nearHitFace: NormalId = 'Right';
  let farHitFace: NormalId = 'Left';

  const slabs: readonly [number, number, number, NormalId, NormalId][] = [
    [ox, dx, hx, 'Left', 'Right'],
    [oy, dy, hy, 'Bottom', 'Top'],
    [oz, dz, hz, 'Front', 'Back'],
  ];

  for (let i = 0; i < 3; i++) {
    const [o, d, h, negFace, posFace] = slabs[i];
    if (Math.abs(d) < 1e-8) {
      if (o < -h || o > h) return null;
      continue;
    }
    const invD = 1 / d;
    let t1 = (-h - o) * invD;
    let t2 = (h - o) * invD;
    let nearFace = negFace;
    let farFace = posFace;
    if (t1 > t2) {
      const tmp = t1;
      t1 = t2;
      t2 = tmp;
      nearFace = posFace;
      farFace = negFace;
    }
    if (t1 > tMin) {
      tMin = t1;
      nearHitFace = nearFace;
    }
    if (t2 < tMax) {
      tMax = t2;
      farHitFace = farFace;
    }
    if (tMin > tMax) return null;
  }

  if (tMax < 0) return null;
  const hitT = tMin >= 0 ? tMin : tMax;
  const hitFace = tMin >= 0 ? nearHitFace : farHitFace;
  const normalMap: Record<NormalId, Vec3> = {
    Right: basis.right,
    Left: negate3(basis.right),
    Top: basis.up,
    Bottom: negate3(basis.up),
    Back: basis.back,
    Front: negate3(basis.back),
  };

  return Object.freeze({
    face: hitFace,
    distance: hitT,
    hitPoint: Object.freeze(addScaled3(ray.origin, dir, hitT)),
    worldNormal: Object.freeze(normalMap[hitFace]),
  });
}

/* ============================================================================
 * WireframeHandleAdornment 3D Segment Builders & Near-Plane-Clipped 2D OBB Edges
 * ============================================================================ */

export type WireframeSegment3D = readonly [Vec3, Vec3];

export interface ProjectedScreenSegment2D {
  readonly x0: number;
  readonly y0: number;
  readonly x1: number;
  readonly y1: number;
}

/**
 * Generates the 12 world-space wireframe edge segments of an oriented bounding box.
 */
export function buildWireframeBoxSegments(obb: Obb3): readonly WireframeSegment3D[] {
  const basis = computeObbBasis(obb.rotationDeg);
  const center = sanitizeVec3(obb.center);
  const sz = sanitizeSize3(obb.size);
  const hx = sz.x * 0.5;
  const hy = sz.y * 0.5;
  const hz = sz.z * 0.5;

  const corners: Vec3[] = [];
  for (let sx = -1; sx <= 1; sx += 2) {
    for (let sy = -1; sy <= 1; sy += 2) {
      for (let szSign = -1; szSign <= 1; szSign += 2) {
        corners.push(
          Object.freeze({
            x: center.x + basis.right.x * (sx * hx) + basis.up.x * (sy * hy) + basis.back.x * (szSign * hz),
            y: center.y + basis.right.y * (sx * hx) + basis.up.y * (sy * hy) + basis.back.y * (szSign * hz),
            z: center.z + basis.right.z * (sx * hx) + basis.up.z * (sy * hy) + basis.back.z * (szSign * hz),
          }),
        );
      }
    }
  }

  const segs: WireframeSegment3D[] = new Array(OBB_EDGE_INDICES.length);
  for (let i = 0; i < OBB_EDGE_INDICES.length; i++) {
    const [ia, ib] = OBB_EDGE_INDICES[i];
    segs[i] = Object.freeze([corners[ia], corners[ib]] as const);
  }
  return Object.freeze(segs);
}

/**
 * Generates 3 orthogonal great-circle rings (XY, YZ, XZ) for `WireframeHandleAdornment:AddSphere`
 * or `SelectionSphere` wireframe rendering.
 */
export function buildWireframeSphereSegments(
  center: Vec3,
  radius: number,
  segmentsPerRing = 24,
  rotationDeg?: readonly [number, number, number],
): readonly WireframeSegment3D[] {
  const r = clampRange(radius, 0, 2048, 0);
  if (r <= 0) return Object.freeze([]);
  const n = Math.max(8, Math.min(128, Math.floor(Number.isFinite(segmentsPerRing) ? segmentsPerRing : 24)));
  const c = sanitizeVec3(center);
  const basis = computeObbBasis(rotationDeg);
  const planes: readonly [Vec3, Vec3][] = [
    [basis.right, basis.up],
    [basis.up, basis.back],
    [basis.back, basis.right],
  ];

  const out: WireframeSegment3D[] = [];
  const step = (Math.PI * 2) / n;
  for (let p = 0; p < planes.length; p++) {
    const [u, v] = planes[p];
    let prev: Vec3 = Object.freeze({
      x: c.x + u.x * r,
      y: c.y + u.y * r,
      z: c.z + u.z * r,
    });
    for (let i = 1; i <= n; i++) {
      const theta = i === n ? 0 : i * step;
      const cu = Math.cos(theta) * r;
      const sv = Math.sin(theta) * r;
      const next: Vec3 = Object.freeze({
        x: c.x + u.x * cu + v.x * sv,
        y: c.y + u.y * cu + v.y * sv,
        z: c.z + u.z * cu + v.z * sv,
      });
      out.push(Object.freeze([prev, next] as const));
      prev = next;
    }
  }
  return Object.freeze(out);
}

/**
 * Generates top/bottom rings and 4 axial struts for `WireframeHandleAdornment:AddCylinder`
 * (aligned along local Y / `up` axis).
 */
export function buildWireframeCylinderSegments(
  center: Vec3,
  radius: number,
  height: number,
  radialSegments = 20,
  rotationDeg?: readonly [number, number, number],
): readonly WireframeSegment3D[] {
  const r = clampRange(radius, 0, 2048, 0);
  const h = clampRange(height, 0, 2048, 0);
  if (r <= 0 || h <= 0) return Object.freeze([]);
  const n = Math.max(8, Math.min(128, Math.floor(Number.isFinite(radialSegments) ? radialSegments : 20)));
  const c = sanitizeVec3(center);
  const basis = computeObbBasis(rotationDeg);
  const halfH = h * 0.5;
  const topC = addScaled3(c, basis.up, halfH);
  const botC = addScaled3(c, basis.up, -halfH);

  const out: WireframeSegment3D[] = [];
  const step = (Math.PI * 2) / n;
  let prevTop: Vec3 = Object.freeze(addScaled3(topC, basis.right, r));
  let prevBot: Vec3 = Object.freeze(addScaled3(botC, basis.right, r));

  for (let i = 1; i <= n; i++) {
    const theta = i === n ? 0 : i * step;
    const cu = Math.cos(theta) * r;
    const sv = Math.sin(theta) * r;
    const offX = basis.right.x * cu + basis.back.x * sv;
    const offY = basis.right.y * cu + basis.back.y * sv;
    const offZ = basis.right.z * cu + basis.back.z * sv;
    const nextTop: Vec3 = Object.freeze({ x: topC.x + offX, y: topC.y + offY, z: topC.z + offZ });
    const nextBot: Vec3 = Object.freeze({ x: botC.x + offX, y: botC.y + offY, z: botC.z + offZ });
    out.push(Object.freeze([prevTop, nextTop] as const));
    out.push(Object.freeze([prevBot, nextBot] as const));
    prevTop = nextTop;
    prevBot = nextBot;
  }

  // 4 axial struts at 0, 90, 180, 270 deg
  const strutDirs: readonly Vec3[] = [basis.right, negate3(basis.right), basis.back, negate3(basis.back)];
  for (let s = 0; s < strutDirs.length; s++) {
    const d = strutDirs[s];
    out.push(
      Object.freeze([
        Object.freeze(addScaled3(botC, d, r)),
        Object.freeze(addScaled3(topC, d, r)),
      ] as const),
    );
  }
  return Object.freeze(out);
}

/**
 * Generates wireframe segments for a partial-angle and/or hollow `CylinderHandleAdornment`
 * (`innerRadius` and `angleDeg` in `(0, 360]`, aligned along local Y / `up` axis).
 */
export function buildWireframeCylinderArcSegments(
  center: Vec3,
  radius: number,
  height: number,
  innerRadius = 0,
  angleDeg = 360,
  radialSegments = 24,
  rotationDeg?: readonly [number, number, number],
): readonly WireframeSegment3D[] {
  const rOut = clampRange(radius, 0, 2048, 0);
  const h = clampRange(height, 0, 2048, 0);
  const sweepDeg = clampRange(angleDeg, 0, 360, 360);
  const rIn = Math.min(clampRange(innerRadius, 0, 2048, 0), Math.max(0, rOut - 1e-4));
  if (rOut <= 0 || h <= 0 || sweepDeg <= 0) return Object.freeze([]);
  if (rIn <= 0 && sweepDeg >= 359.999) {
    return buildWireframeCylinderSegments(center, rOut, h, radialSegments, rotationDeg);
  }

  const c = sanitizeVec3(center);
  const basis = computeObbBasis(rotationDeg);
  const halfH = h * 0.5;
  const topC = addScaled3(c, basis.up, halfH);
  const botC = addScaled3(c, basis.up, -halfH);
  const isClosed = sweepDeg >= 359.999;
  const sweepRad = (sweepDeg * Math.PI) / 180;
  const n = Math.max(4, Math.min(128, Math.floor(Number.isFinite(radialSegments) ? radialSegments : 24)));
  const step = sweepRad / n;

  const ptAt = (base: Vec3, r: number, theta: number): Vec3 => {
    const cu = Math.cos(theta) * r;
    const sv = Math.sin(theta) * r;
    return Object.freeze({
      x: base.x + basis.right.x * cu + basis.back.x * sv,
      y: base.y + basis.right.y * cu + basis.back.y * sv,
      z: base.z + basis.right.z * cu + basis.back.z * sv,
    });
  };

  const out: WireframeSegment3D[] = [];
  let prevTopOut = ptAt(topC, rOut, 0);
  let prevBotOut = ptAt(botC, rOut, 0);
  let prevTopIn = rIn > 0 ? ptAt(topC, rIn, 0) : null;
  let prevBotIn = rIn > 0 ? ptAt(botC, rIn, 0) : null;

  for (let i = 1; i <= n; i++) {
    const theta = isClosed && i === n ? 0 : i * step;
    const nextTopOut = ptAt(topC, rOut, theta);
    const nextBotOut = ptAt(botC, rOut, theta);
    out.push(Object.freeze([prevTopOut, nextTopOut] as const));
    out.push(Object.freeze([prevBotOut, nextBotOut] as const));
    prevTopOut = nextTopOut;
    prevBotOut = nextBotOut;

    if (rIn > 0 && prevTopIn && prevBotIn) {
      const nextTopIn = ptAt(topC, rIn, theta);
      const nextBotIn = ptAt(botC, rIn, theta);
      out.push(Object.freeze([prevTopIn, nextTopIn] as const));
      out.push(Object.freeze([prevBotIn, nextBotIn] as const));
      prevTopIn = nextTopIn;
      prevBotIn = nextBotIn;
    }
  }

  // Start & end cap edges for partial arcs, plus axial struts
  const capAngles = isClosed ? [0, Math.PI * 0.5, Math.PI, Math.PI * 1.5] : [0, sweepRad];
  for (let a = 0; a < capAngles.length; a++) {
    const ang = capAngles[a];
    const tOut = ptAt(topC, rOut, ang);
    const bOut = ptAt(botC, rOut, ang);
    out.push(Object.freeze([bOut, tOut] as const));
    if (rIn > 0) {
      const tIn = ptAt(topC, rIn, ang);
      const bIn = ptAt(botC, rIn, ang);
      out.push(Object.freeze([bIn, tIn] as const));
      if (!isClosed) {
        out.push(Object.freeze([tIn, tOut] as const));
        out.push(Object.freeze([bIn, bOut] as const));
      }
    } else if (!isClosed) {
      const topCenter = Object.freeze(topC);
      const botCenter = Object.freeze(botC);
      out.push(Object.freeze([topCenter, tOut] as const));
      out.push(Object.freeze([botCenter, bOut] as const));
    }
  }
  return Object.freeze(out);
}

/**
 * Generates base ring and 4 apex struts for `WireframeHandleAdornment:AddCone`
 * (aligned along local Y / `up` axis, base at `-height/2`, apex at `+height/2`).
 */
export function buildWireframeConeSegments(
  center: Vec3,
  radius: number,
  height: number,
  radialSegments = 20,
  rotationDeg?: readonly [number, number, number],
): readonly WireframeSegment3D[] {
  const r = clampRange(radius, 0, 2048, 0);
  const h = clampRange(height, 0, 2048, 0);
  if (r <= 0 || h <= 0) return Object.freeze([]);
  const n = Math.max(8, Math.min(128, Math.floor(Number.isFinite(radialSegments) ? radialSegments : 20)));
  const c = sanitizeVec3(center);
  const basis = computeObbBasis(rotationDeg);
  const halfH = h * 0.5;
  const apex: Vec3 = Object.freeze(addScaled3(c, basis.up, halfH));
  const baseC = addScaled3(c, basis.up, -halfH);

  const out: WireframeSegment3D[] = [];
  const step = (Math.PI * 2) / n;
  let prev: Vec3 = Object.freeze(addScaled3(baseC, basis.right, r));
  for (let i = 1; i <= n; i++) {
    const theta = i === n ? 0 : i * step;
    const cu = Math.cos(theta) * r;
    const sv = Math.sin(theta) * r;
    const next: Vec3 = Object.freeze({
      x: baseC.x + basis.right.x * cu + basis.back.x * sv,
      y: baseC.y + basis.right.y * cu + basis.back.y * sv,
      z: baseC.z + basis.right.z * cu + basis.back.z * sv,
    });
    out.push(Object.freeze([prev, next] as const));
    prev = next;
  }

  const strutDirs: readonly Vec3[] = [basis.right, negate3(basis.right), basis.back, negate3(basis.back)];
  for (let s = 0; s < strutDirs.length; s++) {
    out.push(Object.freeze([Object.freeze(addScaled3(baseC, strutDirs[s], r)), apex] as const));
  }
  return Object.freeze(out);
}

/**
 * Converts a polyline (`WireframeHandleAdornment:AddPath` or `sampleArcRingPoints`) into 3D segments.
 */
export function buildWireframePathSegments(
  points: readonly Vec3[],
  closed = false,
): readonly WireframeSegment3D[] {
  if (!points || points.length < 2) return Object.freeze([]);
  const out: WireframeSegment3D[] = [];
  for (let i = 1; i < points.length; i++) {
    out.push(Object.freeze([Object.freeze(sanitizeVec3(points[i - 1])), Object.freeze(sanitizeVec3(points[i]))] as const));
  }
  if (closed && points.length > 2) {
    out.push(
      Object.freeze([
        Object.freeze(sanitizeVec3(points[points.length - 1])),
        Object.freeze(sanitizeVec3(points[0])),
      ] as const),
    );
  }
  return Object.freeze(out);
}

/**
 * Projects arbitrary 3D wireframe segments to 2D viewport pixel coordinates with homogeneous
 * near-plane clipping (`clipW = 1e-4`).
 */
export function projectSegmentsToScreen(
  segments: readonly WireframeSegment3D[],
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
): readonly ProjectedScreenSegment2D[] {
  if (!segments || segments.length === 0 || !vp || vp.length < 16 || viewportWidth <= 0 || viewportHeight <= 0) {
    return Object.freeze([]);
  }
  const nearEps = 1e-4;
  const out: ProjectedScreenSegment2D[] = [];

  for (let i = 0; i < segments.length; i++) {
    const p0 = segments[i][0];
    const p1 = segments[i][1];
    let ax = vp[0] * p0.x + vp[4] * p0.y + vp[8] * p0.z + vp[12];
    let ay = vp[1] * p0.x + vp[5] * p0.y + vp[9] * p0.z + vp[13];
    let aw = vp[3] * p0.x + vp[7] * p0.y + vp[11] * p0.z + vp[15];
    let bx = vp[0] * p1.x + vp[4] * p1.y + vp[8] * p1.z + vp[12];
    let by = vp[1] * p1.x + vp[5] * p1.y + vp[9] * p1.z + vp[13];
    let bw = vp[3] * p1.x + vp[7] * p1.y + vp[11] * p1.z + vp[15];

    const aIn = Number.isFinite(aw) && aw > nearEps;
    const bIn = Number.isFinite(bw) && bw > nearEps;
    if (!aIn && !bIn) continue;

    if (aIn !== bIn) {
      const denom = bw - aw;
      if (Math.abs(denom) <= 1e-12) continue;
      const t = (nearEps - aw) / denom;
      const cx = ax + (bx - ax) * t;
      const cy = ay + (by - ay) * t;
      if (!aIn) {
        ax = cx;
        ay = cy;
        aw = nearEps;
      } else {
        bx = cx;
        by = cy;
        bw = nearEps;
      }
    }

    const x0 = ((ax / aw) * 0.5 + 0.5) * viewportWidth;
    const y0 = (0.5 - (ay / aw) * 0.5) * viewportHeight;
    const x1 = ((bx / bw) * 0.5 + 0.5) * viewportWidth;
    const y1 = (0.5 - (by / bw) * 0.5) * viewportHeight;
    if (Number.isFinite(x0) && Number.isFinite(y0) && Number.isFinite(x1) && Number.isFinite(y1)) {
      out.push(Object.freeze({ x0, y0, x1, y1 }));
    }
  }
  return Object.freeze(out);
}

/**
 * Clips a 3D `SurfaceQuadGeometry` (e.g. from `SurfaceSelection`) against the camera near plane
 * (`clipW = 1e-4`) via Sutherland-Hodgman and returns the resulting 2D screen polygon (`>= 3` pts, or empty).
 */
export function projectQuadToScreen(
  quad: SurfaceQuadGeometry,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
): readonly { readonly x: number; readonly y: number }[] {
  if (!vp || vp.length < 16 || viewportWidth <= 0 || viewportHeight <= 0) return Object.freeze([]);
  const nearEps = 1e-4;

  const clipVerts: [number, number, number][] = quad.corners.map((c) => [
    vp[0] * c.x + vp[4] * c.y + vp[8] * c.z + vp[12],
    vp[1] * c.x + vp[5] * c.y + vp[9] * c.z + vp[13],
    vp[3] * c.x + vp[7] * c.y + vp[11] * c.z + vp[15],
  ]);

  const clipped: [number, number, number][] = [];
  for (let i = 0; i < clipVerts.length; i++) {
    const cur = clipVerts[i];
    const prev = clipVerts[(i + clipVerts.length - 1) % clipVerts.length];
    const curIn = Number.isFinite(cur[2]) && cur[2] > nearEps;
    const prevIn = Number.isFinite(prev[2]) && prev[2] > nearEps;

    if (curIn !== prevIn) {
      const denom = cur[2] - prev[2];
      if (Math.abs(denom) > 1e-12) {
        const t = (nearEps - prev[2]) / denom;
        clipped.push([
          prev[0] + (cur[0] - prev[0]) * t,
          prev[1] + (cur[1] - prev[1]) * t,
          nearEps,
        ]);
      }
    }
    if (curIn) clipped.push(cur);
  }

  if (clipped.length < 3) return Object.freeze([]);
  return Object.freeze(
    clipped.map(([cx, cy, cw]) =>
      Object.freeze({
        x: ((cx / cw) * 0.5 + 0.5) * viewportWidth,
        y: (0.5 - (cy / cw) * 0.5) * viewportHeight,
      }),
    ),
  );
}

/**
 * Projects all 12 edges of an OBB into 2D viewport pixel segments with homogeneous
 * near-plane clipping (`clipW = 1e-4`), eliminating line inversion for parts straddling the camera.
 */
export function projectObbEdgesToScreen(
  obb: Obb3,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
): readonly ProjectedScreenSegment2D[] {
  if (!vp || vp.length < 16 || viewportWidth <= 0 || viewportHeight <= 0) return Object.freeze([]);
  const basis = computeObbBasis(obb.rotationDeg);
  const center = sanitizeVec3(obb.center);
  const sz = sanitizeSize3(obb.size);
  const hx = sz.x * 0.5;
  const hy = sz.y * 0.5;
  const hz = sz.z * 0.5;
  const nearEps = 1e-4;

  const clips: [number, number, number, number][] = [];
  for (let sx = -1; sx <= 1; sx += 2) {
    for (let sy = -1; sy <= 1; sy += 2) {
      for (let szSign = -1; szSign <= 1; szSign += 2) {
        const px = center.x + basis.right.x * (sx * hx) + basis.up.x * (sy * hy) + basis.back.x * (szSign * hz);
        const py = center.y + basis.right.y * (sx * hx) + basis.up.y * (sy * hy) + basis.back.y * (szSign * hz);
        const pz = center.z + basis.right.z * (sx * hx) + basis.up.z * (sy * hy) + basis.back.z * (szSign * hz);
        clips.push([
          vp[0] * px + vp[4] * py + vp[8] * pz + vp[12],
          vp[1] * px + vp[5] * py + vp[9] * pz + vp[13],
          vp[2] * px + vp[6] * py + vp[10] * pz + vp[14],
          vp[3] * px + vp[7] * py + vp[11] * pz + vp[15],
        ]);
      }
    }
  }

  const segs: ProjectedScreenSegment2D[] = [];
  for (let i = 0; i < OBB_EDGE_INDICES.length; i++) {
    const [ia, ib] = OBB_EDGE_INDICES[i];
    const a = clips[ia];
    const b = clips[ib];
    const aIn = Number.isFinite(a[3]) && a[3] > nearEps;
    const bIn = Number.isFinite(b[3]) && b[3] > nearEps;
    if (!aIn && !bIn) continue;

    let ax = a[0], ay = a[1], aw = a[3];
    let bx = b[0], by = b[1], bw = b[3];

    if (aIn !== bIn) {
      const denom = bw - aw;
      if (Math.abs(denom) <= 1e-12) continue;
      const t = (nearEps - aw) / denom;
      const cx = ax + (bx - ax) * t;
      const cy = ay + (by - ay) * t;
      if (!aIn) {
        ax = cx;
        ay = cy;
        aw = nearEps;
      } else {
        bx = cx;
        by = cy;
        bw = nearEps;
      }
    }

    const x0 = ((ax / aw) * 0.5 + 0.5) * viewportWidth;
    const y0 = (0.5 - (ay / aw) * 0.5) * viewportHeight;
    const x1 = ((bx / bw) * 0.5 + 0.5) * viewportWidth;
    const y1 = (0.5 - (by / bw) * 0.5) * viewportHeight;
    if (Number.isFinite(x0) && Number.isFinite(y0) && Number.isFinite(x1) && Number.isFinite(y1)) {
      segs.push(Object.freeze({ x0, y0, x1, y1 }));
    }
  }
  return Object.freeze(segs);
}

/* ============================================================================
 * Studio Diagnostics / MicroProfiler Selection Frame Metrics
 * ============================================================================ */

export interface SelectionRenderMetrics {
  readonly totalPartSelections: number;
  readonly transparentBoostedParts: number;
  readonly hasGroupBounds: boolean;
  readonly activeHighlights: number;
  readonly highlightBudgetMax: number;
  readonly highlightOverflowCount: number;
  readonly totalAdornments: number;
  readonly frustumCulledCount: number;
}

export function computeSelectionRenderMetrics(
  frame: SelectionRenderFrame,
): SelectionRenderMetrics {
  const boostedIds = new Set<number | string>();
  for (let i = 0; i < frame.partSelections.length; i++) {
    if (frame.partSelections[i].visual.isTransparentPartBoost) {
      boostedIds.add(frame.partSelections[i].id);
    }
  }
  const transparentBoostedParts = boostedIds.size;
  const activeHighlights = frame.occludedHighlights.length + frame.overlayHighlights.length;
  const totalAdornments =
    frame.selectionBoxes.length +
    frame.selectionSpheres.length +
    frame.surfaceSelections.length +
    frame.handleAdornments.length +
    frame.handles.length +
    frame.arcHandles.length +
    frame.lassos.length;

  return Object.freeze({
    totalPartSelections: frame.partSelections.length,
    transparentBoostedParts,
    hasGroupBounds: frame.groupBounds !== null,
    activeHighlights,
    highlightBudgetMax: MAX_ACTIVE_HIGHLIGHTS,
    highlightOverflowCount: frame.highlightOverflowCount,
    totalAdornments,
    frustumCulledCount: frame.frustumCulledCount,
  });
}

/* ============================================================================
 * WireframeHandleAdornment:AddText Anchor & Pure 2D Overlay Draw List
 * ============================================================================ */

export interface WireframeTextAnchorInput {
  readonly position: Vec3;
  readonly text: string;
  readonly size?: number;
  readonly color3?: Color3Input;
  readonly transparency?: number;
}

export interface ResolvedWireframeTextDraw {
  readonly text: string;
  readonly x: number;
  readonly y: number;
  readonly fontSizePx: number;
  readonly rgba: Color4Rgba;
  readonly cssColor: string;
  readonly ndcZ: number;
}

/**
 * Projects a `WireframeHandleAdornment:AddText` anchor into viewport pixel space.
 * Returns `null` when text is empty, fully transparent, or behind the camera near plane.
 */
export function resolveWireframeTextAnchor(
  input: WireframeTextAnchorInput,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
  devicePixelRatio = 1,
): ResolvedWireframeTextDraw | null {
  const text = typeof input.text === 'string' ? input.text.trim() : '';
  if (!text) return null;
  const alpha = transparencyToAlpha(input.transparency, 0);
  if (alpha <= 0) return null;
  const proj = projectPointToScreen(sanitizeVec3(input.position), vp, viewportWidth, viewportHeight);
  if (!proj) return null;
  const color = normalizeColor3(input.color3, Object.freeze({ r: 1, g: 1, b: 1 }));
  const rgba = color3ToRgba(color, alpha);
  const dpr = clampRange(devicePixelRatio, 1, 3, 1);
  const baseSize = clampRange(input.size ?? 1, 0.25, 16, 1);
  return Object.freeze({
    text,
    x: proj.x,
    y: proj.y,
    fontSizePx: Number((12 * baseSize * dpr).toFixed(2)),
    rgba,
    cssColor: color4ToCssRgba(rgba),
    ndcZ: proj.ndcZ,
  });
}

export interface OverlaySegmentDrawItem {
  readonly segments: readonly ProjectedScreenSegment2D[];
  readonly strokeCss: string;
  readonly lineWidthPx: number;
  readonly dashed: boolean;
  readonly layer:
    | 'part'
    | 'group'
    | 'primary_part'
    | 'selection_box'
    | 'selection_sphere'
    | 'handle'
    | 'handle_adornment'
    | 'arc_handle'
    | 'lasso'
    | 'highlight_occluded'
    | 'highlight_overlay';
}

export interface OverlayPolygonDrawItem {
  readonly points: readonly { readonly x: number; readonly y: number }[];
  readonly fillCss: string;
  readonly layer:
    | 'surface_selection'
    | 'selection_box_surface'
    | 'image_handle_adornment'
    | 'highlight_occluded'
    | 'highlight_overlay';
}

export interface OverlayPivotDrawItem {
  readonly x: number;
  readonly y: number;
  readonly radiusPx: number;
  readonly ringCss: string;
  readonly dotCss: string;
  readonly isEditingPivot: boolean;
}

export interface SelectionOverlayDrawList {
  readonly segments: readonly OverlaySegmentDrawItem[];
  readonly polygons: readonly OverlayPolygonDrawItem[];
  readonly pivot: OverlayPivotDrawItem | null;
}

/**
 * Compiles a `SelectionRenderFrame` into a renderer-agnostic 2D overlay draw list
 * (Canvas2D / SVG ready, zero DOM globals). All geometry is near-plane clipped (`clipW = 1e-4`).
 */
export function buildSelectionOverlayDrawList(
  frame: SelectionRenderFrame,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
  nodesById?: ReadonlyMap<number | string, SelectionSceneNode>,
): SelectionOverlayDrawList {
  const segments: OverlaySegmentDrawItem[] = [];
  const polygons: OverlayPolygonDrawItem[] = [];

  const pushHighlightList = (
    list: readonly ExpandedHighlightAssignment[],
    layer: 'highlight_occluded' | 'highlight_overlay',
  ) => {
    if (!nodesById || list.length === 0) return;
    for (let i = 0; i < list.length; i++) {
      const exp = list[i];
      const cmd = exp.command;
      const fillCss = cmd.drawFill ? color4ToCssRgba(cmd.fillRgba) : '';
      const strokeCss = cmd.drawOutline ? color4ToCssRgba(cmd.outlineRgba) : '';
      for (let j = 0; j < exp.partIds.length; j++) {
        const node = nodesById.get(exp.partIds[j]);
        if (!node || !node.bounds) continue;
        if (cmd.drawFill) {
          for (let f = 0; f < NORMAL_ID_LIST.length; f++) {
            const quad = computeObbFaceQuad(node.bounds, NORMAL_ID_LIST[f], 0.012);
            const pts = projectQuadToScreen(quad, vp, viewportWidth, viewportHeight);
            if (pts.length >= 3) {
              polygons.push(Object.freeze({ points: pts, fillCss, layer }));
            }
          }
        }
        if (cmd.drawOutline) {
          const projected = projectObbEdgesToScreen(node.bounds, vp, viewportWidth, viewportHeight);
          if (projected.length > 0) {
            segments.push(
              Object.freeze({
                segments: projected,
                strokeCss,
                lineWidthPx: Math.max(1, cmd.outlineThicknessPx),
                dashed: false,
                layer,
              }),
            );
          }
        }
      }
    }
  };

  // 0. Occluded Highlights
  pushHighlightList(frame.expandedOccludedHighlights, 'highlight_occluded');

  // 1. Part selection outlines (non-primary first, primary-part accents last)
  for (let i = 0; i < frame.partSelections.length; i++) {
    const item = frame.partSelections[i];
    if (!item.visual.drawOutline) continue;
    const pad = item.visual.outlinePaddingStuds;
    const paddedObb: Obb3 = {
      center: item.bounds.center,
      size: {
        x: Math.abs(item.bounds.size.x) + pad,
        y: Math.abs(item.bounds.size.y) + pad,
        z: Math.abs(item.bounds.size.z) + pad,
      },
      rotationDeg: item.bounds.rotationDeg,
    };
    const projected = projectObbEdgesToScreen(paddedObb, vp, viewportWidth, viewportHeight);
    if (projected.length === 0) continue;
    segments.push(
      Object.freeze({
        segments: projected,
        strokeCss: color4ToCssRgba(item.visual.outlineRgba),
        lineWidthPx: item.visual.thicknessPx,
        dashed: item.visual.dashed,
        layer: item.role === 'selected_primary_part' ? 'primary_part' : 'part',
      }),
    );
  }

  // 2. Multi-select group bounding box
  if (frame.groupBounds && frame.groupVisual && frame.groupVisual.drawOutline) {
    const pad = frame.groupVisual.outlinePaddingStuds;
    const gObb: Obb3 = {
      center: frame.groupBounds.center,
      size: {
        x: frame.groupBounds.size.x + pad,
        y: frame.groupBounds.size.y + pad,
        z: frame.groupBounds.size.z + pad,
      },
      rotationDeg: [0, 0, 0],
    };
    const projected = projectObbEdgesToScreen(gObb, vp, viewportWidth, viewportHeight);
    if (projected.length > 0) {
      segments.push(
        Object.freeze({
          segments: projected,
          strokeCss: color4ToCssRgba(frame.groupVisual.outlineRgba),
          lineWidthPx: frame.groupVisual.thicknessPx,
          dashed: false,
          layer: 'group',
        }),
      );
    }
  }

  // 3. SelectionBox surface fills & edges
  for (let i = 0; i < frame.selectionBoxes.length; i++) {
    const sb = frame.selectionBoxes[i];
    if (!sb.bounds) continue;
    if (sb.drawSurfaces) {
      const fillCss = color4ToCssRgba(sb.surfaceRgba);
      for (let f = 0; f < NORMAL_ID_LIST.length; f++) {
        const quad = computeObbFaceQuad(sb.bounds, NORMAL_ID_LIST[f], 0.01);
        const pts = projectQuadToScreen(quad, vp, viewportWidth, viewportHeight);
        if (pts.length >= 3) {
          polygons.push(
            Object.freeze({
              points: pts,
              fillCss,
              layer: 'selection_box_surface',
            }),
          );
        }
      }
    }
    if (!sb.drawEdges) continue;
    const projected = projectObbEdgesToScreen(sb.bounds, vp, viewportWidth, viewportHeight);
    if (projected.length === 0) continue;
    segments.push(
      Object.freeze({
        segments: projected,
        strokeCss: color4ToCssRgba(sb.edgeRgba),
        lineWidthPx: Math.max(1, sb.lineThicknessPx),
        dashed: false,
        layer: 'selection_box',
      }),
    );
  }

  // 4. SelectionSphere great-circle wireframes
  for (let i = 0; i < frame.selectionSpheres.length; i++) {
    const ss = frame.selectionSpheres[i];
    if (!ss.drawOutline || !ss.center) continue;
    const segs3d = buildWireframeSphereSegments(ss.center, ss.boundingRadius, 24, ss.rotationDeg);
    const projected = projectSegmentsToScreen(segs3d, vp, viewportWidth, viewportHeight);
    if (projected.length === 0) continue;
    segments.push(
      Object.freeze({
        segments: projected,
        strokeCss: color4ToCssRgba(ss.outlineRgba),
        lineWidthPx: 1.8,
        dashed: false,
        layer: 'selection_sphere',
      }),
    );
  }

  // 5. SurfaceSelection face polygons (Sutherland-Hodgman near-plane clipped)
  for (let i = 0; i < frame.surfaceSelections.length; i++) {
    const sf = frame.surfaceSelections[i];
    if (!sf.visible || !sf.quad) continue;
    const pts = projectQuadToScreen(sf.quad, vp, viewportWidth, viewportHeight);
    if (pts.length < 3) continue;
    polygons.push(
      Object.freeze({
        points: pts,
        fillCss: color4ToCssRgba(sf.rgba),
        layer: 'surface_selection',
      }),
    );
  }

  // 5b. Concrete HandleAdornment wireframe overlays
  for (let i = 0; i < frame.handleAdornments.length; i++) {
    const ha = frame.handleAdornments[i];
    if (!ha.visible) continue;
    let segs3d: readonly WireframeSegment3D[] = [];
    let lineWidthPx = 1.5;
    switch (ha.kind) {
      case 'BoxHandleAdornment':
        segs3d = buildWireframeBoxSegments({
          center: ha.worldPosition,
          size: ha.size,
          rotationDeg: ha.rotationDeg,
        });
        break;
      case 'SphereHandleAdornment':
        segs3d = buildWireframeSphereSegments(ha.worldPosition, ha.radius, 18);
        break;
      case 'CylinderHandleAdornment':
        segs3d = buildWireframeCylinderArcSegments(
          ha.worldPosition,
          ha.radius,
          ha.height,
          ha.innerRadius,
          ha.angleDeg,
          16,
          ha.rotationDeg,
        );
        break;
      case 'ConeHandleAdornment':
        segs3d = buildWireframeConeSegments(
          ha.worldPosition,
          ha.radius,
          ha.height,
          16,
          ha.rotationDeg,
        );
        break;
      case 'PyramidHandleAdornment':
        segs3d = buildWireframeConeSegments(
          ha.worldPosition,
          ha.radius,
          ha.height,
          ha.sides,
          ha.rotationDeg,
        );
        break;
      case 'LineHandleAdornment':
        segs3d = [[ha.startPoint, ha.endPoint]];
        lineWidthPx = ha.thicknessPx;
        break;
      case 'WireframeHandleAdornment':
        segs3d = buildWireframeBoxSegments({
          center: ha.worldPosition,
          size: { x: ha.scale.x * 2, y: ha.scale.y * 2, z: ha.scale.z * 2 },
          rotationDeg: ha.rotationDeg,
        });
        lineWidthPx = ha.thicknessPx;
        break;
      case 'ImageHandleAdornment': {
        const quad = computeObbFaceQuad(
          {
            center: ha.worldPosition,
            size: { x: ha.width, y: ha.height, z: 0 },
            rotationDeg: ha.rotationDeg,
          },
          'Back',
          0,
        );
        const pts = projectQuadToScreen(quad, vp, viewportWidth, viewportHeight);
        if (pts.length >= 3) {
          polygons.push(
            Object.freeze({
              points: pts,
              fillCss: color4ToCssRgba(ha.rgba),
              layer: 'image_handle_adornment',
            }),
          );
        }
        break;
      }
    }
    if (segs3d.length === 0) continue;
    const projected = projectSegmentsToScreen(segs3d, vp, viewportWidth, viewportHeight);
    if (projected.length === 0) continue;
    segments.push(
      Object.freeze({
        segments: projected,
        strokeCss: color4ToCssRgba(ha.rgba),
        lineWidthPx,
        dashed: false,
        layer: 'handle_adornment',
      }),
    );
  }

  // 5c. Handles stems (Resize / Movement)
  for (let i = 0; i < frame.handles.length; i++) {
    const hCmd = frame.handles[i];
    for (let j = 0; j < hCmd.handles.length; j++) {
      const h = hCmd.handles[j];
      const projected = projectSegmentsToScreen(
        [[h.anchorPoint, h.handlePosition]],
        vp,
        viewportWidth,
        viewportHeight,
      );
      if (projected.length === 0) continue;
      segments.push(
        Object.freeze({
          segments: projected,
          strokeCss: color4ToCssRgba(h.rgba),
          lineWidthPx: h.shape === 'arrow' ? 2.5 : 2.0,
          dashed: false,
          layer: 'handle',
        }),
      );
    }
  }

  // 6. ArcHandles rotation rings
  for (let i = 0; i < frame.arcHandles.length; i++) {
    const ah = frame.arcHandles[i];
    for (let r = 0; r < ah.rings.length; r++) {
      const ring = ah.rings[r];
      const pts = sampleArcRingPoints(ring, 36, true);
      const segs3d = buildWireframePathSegments(pts, false);
      const projected = projectSegmentsToScreen(segs3d, vp, viewportWidth, viewportHeight);
      if (projected.length === 0) continue;
      segments.push(
        Object.freeze({
          segments: projected,
          strokeCss: color4ToCssRgba(ring.rgba),
          lineWidthPx: 2.0,
          dashed: false,
          layer: 'arc_handle',
        }),
      );
    }
  }

  // 7. SelectionPartLasso / SelectionPointLasso beams
  for (let i = 0; i < frame.lassos.length; i++) {
    const l = frame.lassos[i];
    const projected = projectSegmentsToScreen([[l.startPoint, l.endPoint]], vp, viewportWidth, viewportHeight);
    if (projected.length === 0) continue;
    segments.push(
      Object.freeze({
        segments: projected,
        strokeCss: color4ToCssRgba(l.rgba),
        lineWidthPx: 1.5,
        dashed: false,
        layer: 'lasso',
      }),
    );
  }

  // 7b. AlwaysOnTop Highlights
  pushHighlightList(frame.expandedOverlayHighlights, 'highlight_overlay');

  // 8. Active Pivot Indicator
  let pivot: OverlayPivotDrawItem | null = null;
  if (frame.activePivot) {
    const p = projectPointToScreen(frame.activePivot.worldCenter, vp, viewportWidth, viewportHeight);
    if (p) {
      pivot = Object.freeze({
        x: p.x,
        y: p.y,
        radiusPx: frame.activePivot.radiusPx,
        ringCss: color4ToCssRgba(frame.activePivot.ringRgba),
        dotCss: color4ToCssRgba(frame.activePivot.centerDotRgba),
        isEditingPivot: frame.activePivot.isEditingPivot,
      });
    }
  }

  return Object.freeze({
    segments: Object.freeze(segments),
    polygons: Object.freeze(polygons),
    pivot,
  });
}

/* ============================================================================
 * 2D Screen-Space `Handles` Picking & Premultiplied Alpha Helpers
 * ============================================================================ */

export interface HandlesScreen2DHit {
  readonly handle: ResolvedHandleItem;
  readonly screenX: number;
  readonly screenY: number;
  readonly distPx: number;
}

/**
 * Picks the closest `Handles` orb/arrow head to a 2D viewport pointer `(pointerX, pointerY)`
 * within `pickRadiusPx`. Useful for Canvas2D/DOM overlays where a 3D ray is unavailable.
 */
export function hitTestHandlesScreen2D(
  cmd: ResolvedHandlesCommand,
  pointerX: number,
  pointerY: number,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
  pickRadiusPx = 14,
): HandlesScreen2DHit | null {
  if (!cmd.visible || cmd.handles.length === 0) return null;
  if (!Number.isFinite(pointerX) || !Number.isFinite(pointerY)) return null;
  const maxDist = clampRange(pickRadiusPx, 2, 128, 14);
  let best: HandlesScreen2DHit | null = null;
  let bestZ = Infinity;

  for (let i = 0; i < cmd.handles.length; i++) {
    const h = cmd.handles[i];
    const proj = projectPointToScreen(h.handlePosition, vp, viewportWidth, viewportHeight);
    if (!proj) continue;
    const d = Math.hypot(pointerX - proj.x, pointerY - proj.y);
    if (d > maxDist) continue;
    // Prefer closest pixel hit; break near-ties by frontmost NDC depth
    if (!best || d < best.distPx - 1 || (Math.abs(d - best.distPx) <= 1 && proj.ndcZ < bestZ)) {
      best = Object.freeze({
        handle: h,
        screenX: proj.x,
        screenY: proj.y,
        distPx: d,
      });
      bestZ = proj.ndcZ;
    }
  }
  return best;
}

/**
 * Converts straight RGBA `[r,g,b,a]` to premultiplied alpha `[r*a, g*a, b*a, a]`
 * for WebGL2 `ONE, ONE_MINUS_SRC_ALPHA` translucent adornment compositing.
 */
export function computePremultipliedRgba(rgba: Color4Rgba): Color4Rgba {
  const a = clamp01(rgba[3], 1);
  return Object.freeze([
    clamp01(rgba[0], 0) * a,
    clamp01(rgba[1], 0) * a,
    clamp01(rgba[2], 0) * a,
    a,
  ]);
}

export interface SelectionRenderParitySummary {
  readonly studioVersion: '0.751';
  readonly selectionModes: readonly SelectionRenderMode[];
  readonly maxActiveHighlights: number;
  readonly transparentPartThreshold: number;
  readonly supportedAdornmentClasses: readonly StudioAdornmentClassName[];
  readonly supportsDepthModes: readonly HighlightDepthMode[];
  readonly supportsMarqueeModes: readonly ('crossing' | 'enclosed')[];
  readonly domFree: true;
}

/**
 * Snaps a signed displacement or angle to `increment` when `enabled` is true and `increment > 0`.
 * Returns `0` for non-finite inputs to avoid NaN propagation during pointer drags.
 */
export function snapValueToIncrement(
  value: number,
  increment: number,
  enabled = true,
): number {
  if (!Number.isFinite(value)) return 0;
  if (!enabled || !Number.isFinite(increment) || increment <= 0) return value;
  return Math.round(value / increment) * increment;
}

export function getSelectionRenderParitySummary(): SelectionRenderParitySummary {
  return Object.freeze({
    studioVersion: '0.751',
    selectionModes: Object.freeze(['outline', 'box', 'both'] as const),
    maxActiveHighlights: MAX_ACTIVE_HIGHLIGHTS,
    transparentPartThreshold: TRANSPARENT_PART_THRESHOLD,
    supportedAdornmentClasses: Object.freeze(
      Object.keys(ADORNMENT_CLASS_SPECS) as StudioAdornmentClassName[],
    ),
    supportsDepthModes: Object.freeze(['AlwaysOnTop', 'Occluded'] as const),
    supportsMarqueeModes: Object.freeze(['crossing', 'enclosed'] as const),
    domFree: true,
  });
}

export interface BuildSelectionFrameFromSceneInput {
  readonly mode?: SelectionRenderMode;
  readonly theme?: string | null;
  readonly paletteOverrides?: StudioSelectionPaletteOverrides | null;
  readonly settings?: RawStudioSelectionSettings | NormalizedStudioSelectionSettings | null;
  readonly elapsedSec?: number;
  readonly devicePixelRatio?: number;
  readonly cameraPosition?: Vec3;
  readonly focalLengthPx?: number;
  readonly viewProjectionMatrix?: readonly number[] | Float32Array | null;
  readonly nodes: readonly SelectionSceneNode[];
  readonly selectedIds: readonly (number | string)[];
  readonly hoveredId?: number | string | null;
  readonly sceneInstances: readonly RawRobloxAdornmentInstance[];
  readonly isEditingPivot?: boolean;
  readonly activePivotOffset?: Vec3 | null;
}

/**
 * One-call convenience pipeline: extracts all 16 Studio 0.751 adornment classes from raw
 * Explorer/scene instances and builds the complete ordered `SelectionRenderFrame`.
 */
export function buildSelectionRenderFrameFromScene(
  input: BuildSelectionFrameFromSceneInput,
): SelectionRenderFrame {
  const collected = collectAdornmentsFromScene(input.sceneInstances);
  return buildSelectionRenderFrame({
    mode: input.mode,
    theme: input.theme,
    paletteOverrides: input.paletteOverrides,
    settings: input.settings,
    elapsedSec: input.elapsedSec,
    devicePixelRatio: input.devicePixelRatio,
    cameraPosition: input.cameraPosition,
    focalLengthPx: input.focalLengthPx,
    viewProjectionMatrix: input.viewProjectionMatrix,
    nodes: input.nodes,
    selectedIds: input.selectedIds,
    hoveredId: input.hoveredId,
    isEditingPivot: input.isEditingPivot,
    activePivotOffset: input.activePivotOffset,
    ...collected,
  });
}

export interface ArcHandlesScreen2DHit {
  readonly ring: ResolvedArcRing;
  readonly distPx: number;
  readonly closestX: number;
  readonly closestY: number;
  /** Approximate angle in radians `[0, 2*PI)` around the ring from `ring.tangent`. */
  readonly angleRad: number;
}

/**
 * Picks the closest `ArcHandles` rotation ring to a 2D viewport pointer `(pointerX, pointerY)`
 * within `pickRadiusPx` by measuring distance to each projected ring segment.
 */
export function hitTestArcHandlesScreen2D(
  cmd: ResolvedArcHandlesCommand,
  pointerX: number,
  pointerY: number,
  vp: readonly number[] | Float32Array,
  viewportWidth: number,
  viewportHeight: number,
  pickRadiusPx = 10,
  segmentsPerRing = 48,
): ArcHandlesScreen2DHit | null {
  if (!cmd.visible || cmd.rings.length === 0) return null;
  if (!Number.isFinite(pointerX) || !Number.isFinite(pointerY)) return null;
  const maxDist = clampRange(pickRadiusPx, 2, 128, 10);
  const segCount = Math.max(12, Math.min(128, Math.floor(Number.isFinite(segmentsPerRing) ? segmentsPerRing : 48)));
  const step = (Math.PI * 2) / segCount;

  const nearEps = 1e-4;
  let best: ArcHandlesScreen2DHit | null = null;
  for (let r = 0; r < cmd.rings.length; r++) {
    const ring = cmd.rings[r];
    const pts = sampleArcRingPoints(ring, segCount, true);
    for (let i = 0; i < segCount; i++) {
      const p0 = pts[i];
      const p1 = pts[i + 1];
      let ax = vp[0] * p0.x + vp[4] * p0.y + vp[8] * p0.z + vp[12];
      let ay = vp[1] * p0.x + vp[5] * p0.y + vp[9] * p0.z + vp[13];
      let aw = vp[3] * p0.x + vp[7] * p0.y + vp[11] * p0.z + vp[15];
      let bx = vp[0] * p1.x + vp[4] * p1.y + vp[8] * p1.z + vp[12];
      let by = vp[1] * p1.x + vp[5] * p1.y + vp[9] * p1.z + vp[13];
      let bw = vp[3] * p1.x + vp[7] * p1.y + vp[11] * p1.z + vp[15];

      const aIn = Number.isFinite(aw) && aw > nearEps;
      const bIn = Number.isFinite(bw) && bw > nearEps;
      if (!aIn && !bIn) continue;

      let clipT = 0;
      if (aIn !== bIn) {
        const denom = bw - aw;
        if (Math.abs(denom) <= 1e-12) continue;
        clipT = (nearEps - aw) / denom;
        const mx = ax + (bx - ax) * clipT;
        const my = ay + (by - ay) * clipT;
        if (!aIn) {
          ax = mx;
          ay = my;
          aw = nearEps;
        } else {
          bx = mx;
          by = my;
          bw = nearEps;
        }
      }

      const x0 = ((ax / aw) * 0.5 + 0.5) * viewportWidth;
      const y0 = (0.5 - (ay / aw) * 0.5) * viewportHeight;
      const x1 = ((bx / bw) * 0.5 + 0.5) * viewportWidth;
      const y1 = (0.5 - (by / bw) * 0.5) * viewportHeight;
      if (!Number.isFinite(x0) || !Number.isFinite(y0) || !Number.isFinite(x1) || !Number.isFinite(y1)) {
        continue;
      }

      const dx = x1 - x0;
      const dy = y1 - y0;
      const lenSq = dx * dx + dy * dy;
      const t = lenSq > 1e-9 ? Math.max(0, Math.min(1, ((pointerX - x0) * dx + (pointerY - y0) * dy) / lenSq)) : 0;
      const cx = x0 + dx * t;
      const cy = y0 + dy * t;
      const dist = Math.hypot(pointerX - cx, pointerY - cy);
      if (dist > maxDist) continue;
      if (!best || dist < best.distPx) {
        const origT = !aIn ? clipT + t * (1 - clipT) : !bIn ? t * clipT : t;
        let angleRad = (i + origT) * step;
        if (angleRad >= Math.PI * 2) angleRad -= Math.PI * 2;
        best = Object.freeze({
          ring,
          distPx: dist,
          closestX: cx,
          closestY: cy,
          angleRad,
        });
      }
    }
  }
  return best;
}
