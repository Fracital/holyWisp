// Pure, browser-safe drag-select (rubber band / marquee) logic for Roblox Studio 0.751.
// Derived from real Studio DraggerFramework source:
// - DragFramework/Utility/DragSelector.luau (threshold, frustum planes, center test, insertion order)
// - DragFramework/Utility/Colors.luau (classic #B3B3B3 / next-gen #808080 border gray)
// - DragFramework/Components/DragSelectionView.luau (1px solid border, transparent fill)
// - DragFramework/Utility/SelectionHelper.luau (XOR symmetric difference when extending)
// - DraggerContext_PluginImpl.luau (shouldExtendSelection = ctrl/cmd/shift, alt = deep select)
// Side-effect free at import time; no global window/document, WebGL, or Node dependencies.

export interface DragSelectPoint {
  x: number;
  y: number;
}

export interface DragSelectModifiers {
  ctrlKey: boolean;
  metaKey: boolean;
  shiftKey: boolean;
  /** Alt/Option key: deep-select individual BaseParts inside Models instead of lifting to the Model. */
  altKey?: boolean;
}

export interface DragSelectRect {
  x: number;
  y: number;
  width: number;
  height: number;
  left: number;
  top: number;
  right: number;
  bottom: number;
}

export interface DragSelectVec3 {
  x: number;
  y: number;
  z: number;
}

export interface DragSelectRay {
  origin: DragSelectVec3;
  dir: DragSelectVec3;
}

export interface FrustumPlane {
  origin: DragSelectVec3;
  normal: DragSelectVec3;
}

export interface DragSelectCandidate {
  id: number;
  center: DragSelectVec3;
  /** Optional world-space size for AABB/OBB frustum or screen-space intersection tests. */
  size?: DragSelectVec3;
  /** Optional Euler XYZ rotation in radians. */
  rotation?: readonly [number, number, number];
  /** Locked parts are excluded from marquee drag-select in Studio 0.751. */
  locked?: boolean;
  /** Optional parent instance id for Model lifting when Alt is not held. */
  parentId?: number;
  /** Optional Roblox ClassName (e.g. 'Part', 'MeshPart', 'Model', 'Terrain'). */
  className?: string;
}

export interface DragSelectHierarchyNode {
  id: number;
  parentId?: number;
  className?: string;
  locked?: boolean;
  name?: string;
  /** Optional transparency (parts >= 0.99 can be skipped when excludeInvisible is enabled). */
  transparency?: number;
  /** Optional CollectionService tags (e.g. for locking or filtering tagged instances). */
  tags?: readonly string[];
}

export interface DragSelectViewportRect {
  left: number;
  top: number;
  width: number;
  height: number;
}

export interface DragSelectScreenBounds {
  minX: number;
  minY: number;
  maxX: number;
  maxY: number;
}

export interface DragSelectProjectedPoint {
  x: number;
  y: number;
  /** Optional clip-space / view-space depth flag: true if point is behind the camera near plane. */
  behindCamera?: boolean;
}

export interface DragSelectState {
  /** True between pointerdown and pointerup/cancel while a drag-select gesture is tracked. */
  active: boolean;
  /** True once pointer displacement magnitude >= DRAG_SELECT_THRESHOLD_PX (3px). */
  dragging: boolean;
  start: DragSelectPoint;
  current: DragSelectPoint;
  modifiers: DragSelectModifiers;
  /** Snapshot of selected ids taken at drag start (DragSelector._selectionBeforeDrag). */
  selectionBeforeDrag: number[];
  /** Tracks order candidates first entered the drag box (DragSelector._insertionOrder). */
  insertionOrder: Record<number, number>;
  insertionOrderNext: number;
  /** Last ordered set of in-box candidate ids (used to detect live-update changes). */
  inBoxIds: number[];
}

export type DragSelectMode = 'replace' | 'toggle' | 'add' | 'subtract';

/**
 * Controls how Ctrl/Cmd/Shift extend an existing selection:
 * - 'toggle' (default, Studio DraggerFramework parity): Ctrl/Cmd/Shift all perform XOR symmetric difference.
 * - 'split': Shift alone performs union ('add'), Ctrl/Cmd performs XOR ('toggle').
 */
export type DragSelectExtendBehavior = 'toggle' | 'split';

export interface DragSelectAction {
  mode: DragSelectMode;
  extend: boolean;
  deepSelect: boolean;
  hitIds: number[];
  resultIds: number[];
}

export interface DragSelectCancelResult {
  state: DragSelectState;
  restoreSelection: number[];
  wasDragging: boolean;
}

/**
 * Movement threshold in CSS pixels separating a click from a drag-select.
 * Matches DraggerFramework/Utility/DragSelector.luau:227-232 (magnitude < 3 returns).
 */
export const DRAG_SELECT_THRESHOLD_PX = 3;

/**
 * Classic Studio marquee border RGB (Color3.new(0.7, 0.7, 0.7) = #B3B3B3).
 * Source: DraggerFramework/Utility/Colors.luau:58-75.
 */
export const STUDIO_MARQUEE_BORDER_RGB: readonly [number, number, number] = [0.7, 0.7, 0.7];
export const STUDIO_MARQUEE_BORDER_HEX = '#b3b3b3';

/**
 * Next Gen Studio 0.751 marquee border RGB (Color3.new(0.5, 0.5, 0.5) = #808080).
 * Source: DraggerFramework/Utility/Colors.luau:58-75.
 */
export const STUDIO_MARQUEE_BORDER_NEXTGEN_RGB: readonly [number, number, number] = [0.5, 0.5, 0.5];
export const STUDIO_MARQUEE_BORDER_NEXTGEN_HEX = '#808080';

const ZERO_VEC3: DragSelectVec3 = { x: 0, y: 0, z: 0 };
const DEGENERATE_NORMAL_EPS_SQ = 1e-18;

function cross3(a: DragSelectVec3, b: DragSelectVec3): DragSelectVec3 {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x,
  };
}

function sub3(a: DragSelectVec3, b: DragSelectVec3): DragSelectVec3 {
  return { x: a.x - b.x, y: a.y - b.y, z: a.z - b.z };
}

function isFiniteVec3(v: DragSelectVec3): boolean {
  return Number.isFinite(v.x) && Number.isFinite(v.y) && Number.isFinite(v.z);
}

function isFiniteRay(r: DragSelectRay): boolean {
  return isFiniteVec3(r.origin) && isFiniteVec3(r.dir);
}

function approxEq3(a: DragSelectVec3, b: DragSelectVec3, eps = 1e-4): boolean {
  return (
    Math.abs(a.x - b.x) <= eps &&
    Math.abs(a.y - b.y) <= eps &&
    Math.abs(a.z - b.z) <= eps
  );
}

function finiteOr(v: number, fallback: number): number {
  return Number.isFinite(v) ? v : fallback;
}

function hasFiniteNonZeroRotation(
  rot: readonly [number, number, number] | undefined,
): rot is readonly [number, number, number] {
  return Boolean(
    rot &&
      Number.isFinite(rot[0]) &&
      Number.isFinite(rot[1]) &&
      Number.isFinite(rot[2]) &&
      (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0),
  );
}

export function normalizeModifiers(mods?: Partial<DragSelectModifiers>): DragSelectModifiers {
  return {
    ctrlKey: Boolean(mods?.ctrlKey),
    metaKey: Boolean(mods?.metaKey),
    shiftKey: Boolean(mods?.shiftKey),
    altKey: Boolean(mods?.altKey),
  };
}

export function areDragModifiersEqual(a: DragSelectModifiers, b: DragSelectModifiers): boolean {
  return (
    Boolean(a.ctrlKey) === Boolean(b.ctrlKey) &&
    Boolean(a.metaKey) === Boolean(b.metaKey) &&
    Boolean(a.shiftKey) === Boolean(b.shiftKey) &&
    Boolean(a.altKey) === Boolean(b.altKey)
  );
}

/**
 * Matches DraggerContext_PluginImpl.luau:655-667:
 * shouldExtendSelection = isCtrlKeyDown() or isShiftKeyDown() (Cmd maps to Ctrl on macOS).
 */
export function shouldExtendSelection(modifiers: DragSelectModifiers): boolean {
  return Boolean(modifiers.ctrlKey || modifiers.metaKey || modifiers.shiftKey);
}

/**
 * Matches Studio 0.751 Alt-select behavior: holding Alt/Option selects individual BaseParts
 * inside Models rather than lifting to the enclosing Model ancestor.
 */
export function isDeepSelectActive(modifiers: DragSelectModifiers): boolean {
  return Boolean(modifiers.altKey);
}

export function getDragSelectMode(
  modifiers: DragSelectModifiers,
  extendBehavior: DragSelectExtendBehavior = 'toggle',
): DragSelectMode {
  if (!shouldExtendSelection(modifiers)) return 'replace';
  if (extendBehavior === 'split') {
    if (modifiers.ctrlKey || modifiers.metaKey) return 'toggle';
    return 'add';
  }
  return 'toggle';
}

export function createDragSelectState(): DragSelectState {
  return {
    active: false,
    dragging: false,
    start: { x: 0, y: 0 },
    current: { x: 0, y: 0 },
    modifiers: { ctrlKey: false, metaKey: false, shiftKey: false, altKey: false },
    selectionBeforeDrag: [],
    insertionOrder: {},
    insertionOrderNext: 0,
    inBoxIds: [],
  };
}

export function beginDragSelect(
  x: number,
  y: number,
  modifiers?: Partial<DragSelectModifiers>,
  selectionBeforeDrag: Iterable<number> = [],
): DragSelectState {
  const sx = finiteOr(x, 0);
  const sy = finiteOr(y, 0);
  return {
    active: true,
    dragging: false,
    start: { x: sx, y: sy },
    current: { x: sx, y: sy },
    modifiers: normalizeModifiers(modifiers),
    selectionBeforeDrag: Array.from(new Set(selectionBeforeDrag)),
    insertionOrder: {},
    insertionOrderNext: 0,
    inBoxIds: [],
  };
}

export function updateDragSelect(
  state: DragSelectState,
  x: number,
  y: number,
  modifiers?: Partial<DragSelectModifiers>,
  thresholdPx = DRAG_SELECT_THRESHOLD_PX,
): DragSelectState {
  if (!state.active) return state;
  const cx = finiteOr(x, state.current.x);
  const cy = finiteOr(y, state.current.y);
  const thresh = Math.max(0, finiteOr(thresholdPx, DRAG_SELECT_THRESHOLD_PX));
  const dist = Math.hypot(cx - state.start.x, cy - state.start.y);
  // DragSelector.luau:227-232: begins once displacement magnitude >= 3.
  const dragging = state.dragging || dist >= thresh;
  const nextMods = modifiers ? normalizeModifiers(modifiers) : state.modifiers;
  return {
    ...state,
    active: true,
    dragging,
    current: { x: cx, y: cy },
    modifiers: nextMods,
  };
}

export function endDragSelect(state: DragSelectState): DragSelectState {
  if (!state.active) return state;
  return createDragSelectState();
}

/**
 * Cancels an active drag-select (e.g. on Escape, pointercancel, window blur, or lostpointercapture)
 * and returns the prior selection snapshot so the caller can restore pre-drag selection.
 */
export function cancelDragSelect(state: DragSelectState): DragSelectCancelResult {
  if (!state.active) {
    return { state, restoreSelection: [], wasDragging: false };
  }
  return {
    state: createDragSelectState(),
    restoreSelection: state.selectionBeforeDrag.slice(),
    wasDragging: state.dragging,
  };
}

export function normalizeDragRect(start: DragSelectPoint, current: DragSelectPoint): DragSelectRect {
  const sx = finiteOr(start.x, 0);
  const sy = finiteOr(start.y, 0);
  const cx = finiteOr(current.x, sx);
  const cy = finiteOr(current.y, sy);
  const left = Math.min(sx, cx);
  const right = Math.max(sx, cx);
  const top = Math.min(sy, cy);
  const bottom = Math.max(sy, cy);
  const width = right - left;
  const height = bottom - top;
  return { x: left, y: top, width, height, left, top, right, bottom };
}

export function clampDragPointToViewport(
  point: DragSelectPoint,
  viewport: DragSelectViewportRect,
): DragSelectPoint {
  const vx0 = finiteOr(viewport.left, 0);
  const vy0 = finiteOr(viewport.top, 0);
  const vw = Math.max(0, finiteOr(viewport.width, 0));
  const vh = Math.max(0, finiteOr(viewport.height, 0));
  const x = Math.min(vx0 + vw, Math.max(vx0, finiteOr(point.x, vx0)));
  const y = Math.min(vy0 + vh, Math.max(vy0, finiteOr(point.y, vy0)));
  return { x, y };
}

export function clampDragRectToViewport(
  rect: DragSelectRect,
  viewport: DragSelectViewportRect,
): DragSelectRect {
  const vx0 = finiteOr(viewport.left, 0);
  const vy0 = finiteOr(viewport.top, 0);
  const vx1 = vx0 + Math.max(0, finiteOr(viewport.width, 0));
  const vy1 = vy0 + Math.max(0, finiteOr(viewport.height, 0));
  const left = Math.min(vx1, Math.max(vx0, finiteOr(rect.left, vx0)));
  const right = Math.min(vx1, Math.max(left, finiteOr(rect.right, left)));
  const top = Math.min(vy1, Math.max(vy0, finiteOr(rect.top, vy0)));
  const bottom = Math.min(vy1, Math.max(top, finiteOr(rect.bottom, top)));
  return {
    x: left,
    y: top,
    width: right - left,
    height: bottom - top,
    left,
    top,
    right,
    bottom,
  };
}

export interface DragSelectOverlayStyle {
  visible: boolean;
  left: number;
  top: number;
  width: number;
  height: number;
  borderColor: string;
  borderWidthPx: number;
}

/**
 * Computes crisp pixel-aligned Studio 0.751 marquee overlay box geometry & border color
 * (classic #B3B3B3 or Next Gen #808080, 1px solid border, transparent fill).
 */
export function computeMarqueeOverlayStyle(
  state: DragSelectState,
  options?: {
    viewport?: DragSelectViewportRect;
    theme?: 'classic' | 'nextgen';
  },
): DragSelectOverlayStyle {
  const borderColor =
    options?.theme === 'nextgen' ? STUDIO_MARQUEE_BORDER_NEXTGEN_HEX : STUDIO_MARQUEE_BORDER_HEX;
  if (!state.active || !state.dragging) {
    return { visible: false, left: 0, top: 0, width: 0, height: 0, borderColor, borderWidthPx: 1 };
  }
  const raw = normalizeDragRect(state.start, state.current);
  const clamped = options?.viewport ? clampDragRectToViewport(raw, options.viewport) : raw;
  const left = Math.round(clamped.left);
  const top = Math.round(clamped.top);
  const right = Math.round(clamped.right);
  const bottom = Math.round(clamped.bottom);
  const width = Math.max(0, right - left);
  const height = Math.max(0, bottom - top);
  return {
    visible: width >= 1 && height >= 1,
    left,
    top,
    width,
    height,
    borderColor,
    borderWidthPx: 1,
  };
}

function makeDegenerateQuadPlanes(): [FrustumPlane, FrustumPlane, FrustumPlane, FrustumPlane] {
  const empty: FrustumPlane = { origin: ZERO_VEC3, normal: ZERO_VEC3 };
  return [empty, empty, empty, empty];
}

/**
 * Builds the 4 inward-facing frustum planes from the marquee rect corner rays.
 * Source: DraggerFramework/Utility/DragSelector.luau:60-169.
 * TL = (minX, minY), TR = (maxX, minY), BR = (maxX, maxY), BL = (minX, maxY).
 * Returns degenerate zero-normal planes if rect has zero area or rays are non-finite
 * (which isPointInFrustumPlanes rejects so zero-area drags never select the whole scene).
 */
export function buildMarqueeFrustumPlanes(
  rect: DragSelectRect,
  viewportPointToRay: (x: number, y: number) => DragSelectRay,
): [FrustumPlane, FrustumPlane, FrustumPlane, FrustumPlane] {
  if (
    !Number.isFinite(rect.width) ||
    !Number.isFinite(rect.height) ||
    rect.width <= 0 ||
    rect.height <= 0
  ) {
    return makeDegenerateQuadPlanes();
  }
  const tl = viewportPointToRay(rect.left, rect.top);
  const tr = viewportPointToRay(rect.right, rect.top);
  const br = viewportPointToRay(rect.right, rect.bottom);
  const bl = viewportPointToRay(rect.left, rect.bottom);
  if (!isFiniteRay(tl) || !isFiniteRay(tr) || !isFiniteRay(br) || !isFiniteRay(bl)) {
    return makeDegenerateQuadPlanes();
  }

  let planes: [FrustumPlane, FrustumPlane, FrustumPlane, FrustumPlane];
  if (approxEq3(tr.dir, tl.dir, 1e-6) && !approxEq3(tr.origin, tl.origin, 1e-6)) {
    // Orthographic camera (inward normals matching DragSelector.luau:91-135 convention,
    // verified right-handed so (center - origin) . normal >= 0 inside the box).
    planes = [
      { origin: tl.origin, normal: cross3(tr.dir, sub3(tr.origin, tl.origin)) },
      { origin: tr.origin, normal: cross3(br.dir, sub3(br.origin, tr.origin)) },
      { origin: br.origin, normal: cross3(bl.dir, sub3(bl.origin, br.origin)) },
      { origin: bl.origin, normal: cross3(tl.dir, sub3(tl.origin, bl.origin)) },
    ];
  } else {
    // Perspective camera (DragSelector.luau:136-168)
    planes = [
      { origin: tl.origin, normal: cross3(tl.dir, tr.dir) },
      { origin: tr.origin, normal: cross3(tr.dir, br.dir) },
      { origin: br.origin, normal: cross3(br.dir, bl.dir) },
      { origin: bl.origin, normal: cross3(bl.dir, tl.dir) },
    ];
  }

  // Ensure inward-facing normals even for Y-up or mirrored projections by testing
  // the interior midpoint P_mid = avg(corner.origin + corner.dir).
  const midX = 0.25 * (tl.origin.x + tl.dir.x + tr.origin.x + tr.dir.x + br.origin.x + br.dir.x + bl.origin.x + bl.dir.x);
  const midY = 0.25 * (tl.origin.y + tl.dir.y + tr.origin.y + tr.dir.y + br.origin.y + br.dir.y + bl.origin.y + bl.dir.y);
  const midZ = 0.25 * (tl.origin.z + tl.dir.z + tr.origin.z + tr.dir.z + br.origin.z + br.dir.z + bl.origin.z + bl.dir.z);
  for (let i = 0; i < 4; i++) {
    const p = planes[i];
    const n = p.normal;
    const lenSq = n.x * n.x + n.y * n.y + n.z * n.z;
    if (!(lenSq > DEGENERATE_NORMAL_EPS_SQ) || !isFiniteVec3(n)) {
      return makeDegenerateQuadPlanes();
    }
    const d = (midX - p.origin.x) * n.x + (midY - p.origin.y) * n.y + (midZ - p.origin.z) * n.z;
    if (d < 0) {
      p.normal = { x: -n.x, y: -n.y, z: -n.z };
    }
  }
  return planes;
}

/**
 * Returns true iff the drag-select rectangle has zero or non-finite area.
 */
export function isDragSelectRectEmpty(rect: DragSelectRect): boolean {
  return (
    !Number.isFinite(rect.width) ||
    !Number.isFinite(rect.height) ||
    rect.width <= 0 ||
    rect.height <= 0
  );
}

/**
 * Builds the 4 inward-facing side frustum planes PLUS a 5th inward-facing near plane
 * so parts behind the camera near plane are rejected in both perspective and orthographic views.
 */
export function buildMarqueeFrustumPlanesWithNear(
  rect: DragSelectRect,
  viewportPointToRay: (x: number, y: number) => DragSelectRay,
): [FrustumPlane, FrustumPlane, FrustumPlane, FrustumPlane, FrustumPlane] {
  const sides = buildMarqueeFrustumPlanes(rect, viewportPointToRay);
  const n0 = sides[0].normal;
  if (n0.x * n0.x + n0.y * n0.y + n0.z * n0.z <= DEGENERATE_NORMAL_EPS_SQ) {
    const empty: FrustumPlane = { origin: ZERO_VEC3, normal: ZERO_VEC3 };
    return [sides[0], sides[1], sides[2], sides[3], empty];
  }
  const centerRay = viewportPointToRay(rect.left + rect.width * 0.5, rect.top + rect.height * 0.5);
  const cd = centerRay.dir;
  if (!isFiniteRay(centerRay) || !(cd.x * cd.x + cd.y * cd.y + cd.z * cd.z > DEGENERATE_NORMAL_EPS_SQ)) {
    const empty: FrustumPlane = { origin: ZERO_VEC3, normal: ZERO_VEC3 };
    return [sides[0], sides[1], sides[2], sides[3], empty];
  }
  const nearPlane: FrustumPlane = {
    origin: centerRay.origin,
    normal: centerRay.dir,
  };
  return [sides[0], sides[1], sides[2], sides[3], nearPlane];
}

/**
 * Returns true iff the candidate center point lies on or inside all inward-facing
 * frustum planes: (point - plane.origin) . plane.normal >= 0.
 * Rejects empty plane lists, NaN coordinates, and degenerate zero-length plane normals.
 * Source: DraggerFramework/Utility/DragSelector.luau:242-265.
 */
export function isPointInFrustumPlanes(
  point: DragSelectVec3,
  planes: readonly FrustumPlane[],
): boolean {
  if (planes.length === 0) return false;
  const px = point.x;
  const py = point.y;
  const pz = point.z;
  for (let i = 0; i < planes.length; i++) {
    const plane = planes[i];
    const n = plane.normal;
    const o = plane.origin;
    const lenSq = n.x * n.x + n.y * n.y + n.z * n.z;
    if (!(lenSq > DEGENERATE_NORMAL_EPS_SQ) || !isFiniteVec3(o) || !isFiniteVec3(n)) return false;
    const d = (px - o.x) * n.x + (py - o.y) * n.y + (pz - o.z) * n.z;
    if (!(d >= 0)) {
      return false;
    }
  }
  return true;
}

/**
 * Returns true iff an axis-aligned world-space box (center + halfExtents) intersects
 * all inward-facing frustum planes (using positive-vertex / p-vertex projection).
 */
export function isAabbIntersectingFrustumPlanes(
  center: DragSelectVec3,
  halfExtents: DragSelectVec3,
  planes: readonly FrustumPlane[],
): boolean {
  if (planes.length === 0) return false;
  const cx = center.x;
  const cy = center.y;
  const cz = center.z;
  const hx = Math.abs(halfExtents.x);
  const hy = Math.abs(halfExtents.y);
  const hz = Math.abs(halfExtents.z);
  for (let i = 0; i < planes.length; i++) {
    const plane = planes[i];
    const n = plane.normal;
    const o = plane.origin;
    const lenSq = n.x * n.x + n.y * n.y + n.z * n.z;
    if (!(lenSq > DEGENERATE_NORMAL_EPS_SQ) || !isFiniteVec3(o) || !isFiniteVec3(n)) return false;
    const centerDist = (cx - o.x) * n.x + (cy - o.y) * n.y + (cz - o.z) * n.z;
    const radius = Math.abs(n.x) * hx + Math.abs(n.y) * hy + Math.abs(n.z) * hz;
    if (!(centerDist + radius >= 0)) {
      return false;
    }
  }
  return true;
}

function clipPolygonAgainstLocalPlane(
  poly: DragSelectVec3[],
  nx: number,
  ny: number,
  nz: number,
  d: number,
): DragSelectVec3[] {
  const count = poly.length;
  if (count === 0) return poly;
  let allIn = true;
  let allOut = true;
  for (let i = 0; i < count; i++) {
    const v = poly[i];
    if (v.x * nx + v.y * ny + v.z * nz - d >= -1e-9) {
      allOut = false;
    } else {
      allIn = false;
    }
  }
  if (allIn) return poly;
  if (allOut) return [];
  const out: DragSelectVec3[] = [];
  let prev = poly[count - 1];
  let prevDist = prev.x * nx + prev.y * ny + prev.z * nz - d;
  for (let i = 0; i < count; i++) {
    const curr = poly[i];
    const currDist = curr.x * nx + curr.y * ny + curr.z * nz - d;
    const prevIn = prevDist >= -1e-9;
    const currIn = currDist >= -1e-9;
    if (currIn) {
      if (!prevIn) {
        const denom = prevDist - currDist;
        const t = Math.abs(denom) > 1e-12 ? prevDist / denom : 0;
        out.push({
          x: prev.x + t * (curr.x - prev.x),
          y: prev.y + t * (curr.y - prev.y),
          z: prev.z + t * (curr.z - prev.z),
        });
      }
      out.push(curr);
    } else if (prevIn) {
      const denom = prevDist - currDist;
      const t = Math.abs(denom) > 1e-12 ? prevDist / denom : 0;
      out.push({
        x: prev.x + t * (curr.x - prev.x),
        y: prev.y + t * (curr.y - prev.y),
        z: prev.z + t * (curr.z - prev.z),
      });
    }
    prev = curr;
    prevDist = currDist;
  }
  return out;
}

const OBB_SCRATCH_LNX = new Float64Array(8);
const OBB_SCRATCH_LNY = new Float64Array(8);
const OBB_SCRATCH_LNZ = new Float64Array(8);
const OBB_SCRATCH_LD = new Float64Array(8);

const PLANE_SCRATCH_NX = new Float64Array(8);
const PLANE_SCRATCH_NY = new Float64Array(8);
const PLANE_SCRATCH_NZ = new Float64Array(8);
const PLANE_SCRATCH_PD = new Float64Array(8);

function testObbAgainstFrustumPlanes(
  box: WorldBoxInput,
  planes: readonly FrustumPlane[],
  requireFullContainment: boolean,
): boolean {
  const planeCount = planes.length;
  if (planeCount === 0) return false;
  if (!Number.isFinite(box.x) || !Number.isFinite(box.y) || !Number.isFinite(box.z)) return false;
  const hx = Math.abs(finiteOr(box.sx, 0)) * 0.5;
  const hy = Math.abs(finiteOr(box.sy, 0)) * 0.5;
  const hz = Math.abs(finiteOr(box.sz, 0)) * 0.5;
  const rot = box.rotation;
  const hasRot = hasFiniteNonZeroRotation(rot);

  let r00 = 1, r01 = 0, r02 = 0;
  let r10 = 0, r11 = 1, r12 = 0;
  let r20 = 0, r21 = 0, r22 = 1;
  if (hasRot) {
    const cx = Math.cos(rot![0]);
    const sinx = Math.sin(rot![0]);
    const cy = Math.cos(rot![1]);
    const siny = Math.sin(rot![1]);
    const cz = Math.cos(rot![2]);
    const sinz = Math.sin(rot![2]);
    r00 = cy * cz;
    r01 = cz * siny * sinx - sinz * cx;
    r02 = cz * siny * cx + sinz * sinx;
    r10 = cy * sinz;
    r11 = sinz * siny * sinx + cz * cx;
    r12 = sinz * siny * cx - cz * sinx;
    r20 = -siny;
    r21 = cy * sinx;
    r22 = cy * cx;
  }

  // Pass 1: fast separating-axis test on frustum plane normals.
  // Also checks full containment (exact for requireFullContainment, since all 8 corners must lie inside).
  let centerInsideAll = true;
  for (let i = 0; i < planeCount; i++) {
    const plane = planes[i];
    const n = plane.normal;
    const lenSq = n.x * n.x + n.y * n.y + n.z * n.z;
    if (!(lenSq > DEGENERATE_NORMAL_EPS_SQ)) return false;
    const o = plane.origin;
    const centerDist = (box.x - o.x) * n.x + (box.y - o.y) * n.y + (box.z - o.z) * n.z;
    if (centerDist < 0) centerInsideAll = false;
    let radius: number;
    if (hasRot) {
      const d0 = Math.abs(n.x * r00 + n.y * r10 + n.z * r20);
      const d1 = Math.abs(n.x * r01 + n.y * r11 + n.z * r21);
      const d2 = Math.abs(n.x * r02 + n.y * r12 + n.z * r22);
      radius = d0 * hx + d1 * hy + d2 * hz;
    } else {
      radius = Math.abs(n.x) * hx + Math.abs(n.y) * hy + Math.abs(n.z) * hz;
    }
    const margin = requireFullContainment ? centerDist - radius : centerDist + radius;
    if (!(margin >= 0)) return false;
  }
  if (requireFullContainment || centerInsideAll) return true;

  // Pass 2 (exact intersection): transform frustum planes into OBB local space
  // and clip the 6 OBB faces via Sutherland-Hodgman to eliminate frustum-corner false positives.
  const lnx = planeCount <= 8 ? OBB_SCRATCH_LNX : new Float64Array(planeCount);
  const lny = planeCount <= 8 ? OBB_SCRATCH_LNY : new Float64Array(planeCount);
  const lnz = planeCount <= 8 ? OBB_SCRATCH_LNZ : new Float64Array(planeCount);
  const ld = planeCount <= 8 ? OBB_SCRATCH_LD : new Float64Array(planeCount);
  for (let i = 0; i < planeCount; i++) {
    const n = planes[i].normal;
    const o = planes[i].origin;
    const dx = o.x - box.x;
    const dy = o.y - box.y;
    const dz = o.z - box.z;
    if (hasRot) {
      // R^T * n and R^T * (o - box.center)
      lnx[i] = r00 * n.x + r10 * n.y + r20 * n.z;
      lny[i] = r01 * n.x + r11 * n.y + r21 * n.z;
      lnz[i] = r02 * n.x + r12 * n.y + r22 * n.z;
      const lox = r00 * dx + r10 * dy + r20 * dz;
      const loy = r01 * dx + r11 * dy + r21 * dz;
      const loz = r02 * dx + r12 * dy + r22 * dz;
      ld[i] = lox * lnx[i] + loy * lny[i] + loz * lnz[i];
    } else {
      lnx[i] = n.x;
      lny[i] = n.y;
      lnz[i] = n.z;
      ld[i] = dx * n.x + dy * n.y + dz * n.z;
    }
  }

  const faces: DragSelectVec3[][] = [
    [
      { x: -hx, y: -hy, z: -hz },
      { x: -hx, y: hy, z: -hz },
      { x: -hx, y: hy, z: hz },
      { x: -hx, y: -hy, z: hz },
    ],
    [
      { x: hx, y: -hy, z: -hz },
      { x: hx, y: -hy, z: hz },
      { x: hx, y: hy, z: hz },
      { x: hx, y: hy, z: -hz },
    ],
    [
      { x: -hx, y: -hy, z: -hz },
      { x: hx, y: -hy, z: -hz },
      { x: hx, y: -hy, z: hz },
      { x: -hx, y: -hy, z: hz },
    ],
    [
      { x: -hx, y: hy, z: -hz },
      { x: -hx, y: hy, z: hz },
      { x: hx, y: hy, z: hz },
      { x: hx, y: hy, z: -hz },
    ],
    [
      { x: -hx, y: -hy, z: -hz },
      { x: -hx, y: hy, z: -hz },
      { x: hx, y: hy, z: -hz },
      { x: hx, y: -hy, z: -hz },
    ],
    [
      { x: -hx, y: -hy, z: hz },
      { x: hx, y: -hy, z: hz },
      { x: hx, y: hy, z: hz },
      { x: -hx, y: hy, z: hz },
    ],
  ];

  for (let f = 0; f < 6; f++) {
    let poly: DragSelectVec3[] = faces[f];
    for (let i = 0; i < planeCount && poly.length > 0; i++) {
      poly = clipPolygonAgainstLocalPlane(poly, lnx[i], lny[i], lnz[i], ld[i]);
    }
    if (poly.length > 0) return true;
  }

  // Fallback: frustum could lie strictly inside the OBB without intersecting any face.
  const o0 = planes[0].origin;
  if (isPointInFrustumPlanes(o0, planes)) {
    const dx = o0.x - box.x;
    const dy = o0.y - box.y;
    const dz = o0.z - box.z;
    const lx = hasRot ? r00 * dx + r10 * dy + r20 * dz : dx;
    const ly = hasRot ? r01 * dx + r11 * dy + r21 * dz : dy;
    const lz = hasRot ? r02 * dx + r12 * dy + r22 * dz : dz;
    if (Math.abs(lx) <= hx && Math.abs(ly) <= hy && Math.abs(lz) <= hz) {
      return true;
    }
  }
  return false;
}

/**
 * Exact OBB-vs-frustum intersection test (projects plane normals onto local OBB axes).
 * Avoids AABB corner false positives on long rotated beams/parts.
 */
export function isObbIntersectingFrustumPlanes(
  box: WorldBoxInput,
  planes: readonly FrustumPlane[],
): boolean {
  return testObbAgainstFrustumPlanes(box, planes, false);
}

/**
 * Exact OBB full-containment test inside all inward-facing frustum planes.
 */
export function isObbContainedInFrustumPlanes(
  box: WorldBoxInput,
  planes: readonly FrustumPlane[],
): boolean {
  return testObbAgainstFrustumPlanes(box, planes, true);
}

/**
 * Frustum hit test supporting 'center' (Studio default), 'intersects' (exact OBB crossing),
 * and 'contains' (exact OBB full containment). Skips candidates with `locked: true`.
 */
export function hitTestDragSelectFrustumBoxes(
  candidates: readonly DragSelectCandidate[],
  planes: readonly FrustumPlane[],
  mode: ScreenBoundsHitMode = 'center',
): number[] {
  if (mode === 'center') {
    return hitTestDragSelectFrustum(candidates, planes);
  }
  const planeCount = planes.length;
  if (planeCount === 0 || candidates.length === 0) return [];

  // Pre-validate planes once and extract flat arrays for fast Pass-1 early-out.
  const nx = planeCount <= 8 ? PLANE_SCRATCH_NX : new Float64Array(planeCount);
  const ny = planeCount <= 8 ? PLANE_SCRATCH_NY : new Float64Array(planeCount);
  const nz = planeCount <= 8 ? PLANE_SCRATCH_NZ : new Float64Array(planeCount);
  const pd = planeCount <= 8 ? PLANE_SCRATCH_PD : new Float64Array(planeCount);
  for (let i = 0; i < planeCount; i++) {
    const n = planes[i].normal;
    const o = planes[i].origin;
    const lenSq = n.x * n.x + n.y * n.y + n.z * n.z;
    if (!(lenSq > DEGENERATE_NORMAL_EPS_SQ) || !isFiniteVec3(o) || !isFiniteVec3(n)) {
      return [];
    }
    nx[i] = n.x;
    ny[i] = n.y;
    nz[i] = n.z;
    pd[i] = o.x * n.x + o.y * n.y + o.z * n.z;
  }

  const requireFull = mode === 'contains';
  const hits: number[] = [];
  const boxScratch: WorldBoxInput = { x: 0, y: 0, z: 0, sx: 0, sy: 0, sz: 0 };

  for (let i = 0; i < candidates.length; i++) {
    const c = candidates[i];
    if (c.locked) continue;
    const p = c.center;
    if (!Number.isFinite(p.x) || !Number.isFinite(p.y) || !Number.isFinite(p.z)) continue;
    if (!c.size) {
      let inside = true;
      for (let j = 0; j < planeCount; j++) {
        if (!(p.x * nx[j] + p.y * ny[j] + p.z * nz[j] >= pd[j])) {
          inside = false;
          break;
        }
      }
      if (inside) hits.push(c.id);
      continue;
    }

    // Fast AABB/bounding-sphere pre-reject before constructing rotation or clipping faces.
    const hx = Math.abs(finiteOr(c.size.x, 0)) * 0.5;
    const hy = Math.abs(finiteOr(c.size.y, 0)) * 0.5;
    const hz = Math.abs(finiteOr(c.size.z, 0)) * 0.5;
    const rot = c.rotation;
    const hasRot = hasFiniteNonZeroRotation(rot);
    if (!hasRot) {
      let rejected = false;
      let centerInsideAll = true;
      for (let j = 0; j < planeCount; j++) {
        const centerDist = p.x * nx[j] + p.y * ny[j] + p.z * nz[j] - pd[j];
        if (centerDist < 0) centerInsideAll = false;
        const r = Math.abs(nx[j]) * hx + Math.abs(ny[j]) * hy + Math.abs(nz[j]) * hz;
        const margin = requireFull ? centerDist - r : centerDist + r;
        if (!(margin >= 0)) {
          rejected = true;
          break;
        }
      }
      if (rejected) continue;
      if (requireFull || centerInsideAll) {
        hits.push(c.id);
        continue;
      }
    }

    boxScratch.x = p.x;
    boxScratch.y = p.y;
    boxScratch.z = p.z;
    boxScratch.sx = c.size.x;
    boxScratch.sy = c.size.y;
    boxScratch.sz = c.size.z;
    boxScratch.rotation = rot;
    if (testObbAgainstFrustumPlanes(boxScratch, planes, requireFull)) {
      hits.push(c.id);
    }
  }
  return hits;
}

/**
 * Center-point frustum hit test matching DraggerFramework/Utility/DragSelector.luau:242-265.
 * Pre-extracts plane equations to avoid per-candidate allocations on large scenes,
 * and skips candidates explicitly marked `locked: true`.
 */
export function hitTestDragSelectFrustum(
  candidates: readonly DragSelectCandidate[],
  planes: readonly FrustumPlane[],
): number[] {
  const planeCount = planes.length;
  if (planeCount === 0 || candidates.length === 0) return [];

  // Precompute flat plane arrays [nx, ny, nz, d] where d = dot(origin, normal).
  const nx = planeCount <= 8 ? PLANE_SCRATCH_NX : new Float64Array(planeCount);
  const ny = planeCount <= 8 ? PLANE_SCRATCH_NY : new Float64Array(planeCount);
  const nz = planeCount <= 8 ? PLANE_SCRATCH_NZ : new Float64Array(planeCount);
  const pd = planeCount <= 8 ? PLANE_SCRATCH_PD : new Float64Array(planeCount);
  for (let i = 0; i < planeCount; i++) {
    const n = planes[i].normal;
    const o = planes[i].origin;
    const lenSq = n.x * n.x + n.y * n.y + n.z * n.z;
    if (!(lenSq > DEGENERATE_NORMAL_EPS_SQ) || !isFiniteVec3(o) || !isFiniteVec3(n)) {
      return [];
    }
    nx[i] = n.x;
    ny[i] = n.y;
    nz[i] = n.z;
    pd[i] = o.x * n.x + o.y * n.y + o.z * n.z;
  }

  const hits: number[] = [];
  for (let i = 0; i < candidates.length; i++) {
    const c = candidates[i];
    if (c.locked) continue;
    const p = c.center;
    const px = p.x;
    const py = p.y;
    const pz = p.z;
    let inside = true;
    for (let j = 0; j < planeCount; j++) {
      if (!(px * nx[j] + py * ny[j] + pz * nz[j] >= pd[j])) {
        inside = false;
        break;
      }
    }
    if (inside) {
      hits.push(c.id);
    }
  }
  return hits;
}

/**
 * Projects a world-space box (axis-aligned or Euler-rotated) into a 2D screen-space AABB.
 * Returns null if all 8 corners are behind the camera or fail to project (or if `requireAllCorners`
 * is true and any corner is behind the camera).
 * If `viewport` is supplied, rejects boxes completely outside the viewport and clamps to viewport
 * unless `clampToViewport === false`.
 */
export function projectWorldBoxToScreenBounds(
  box: WorldBoxInput,
  projectPoint: (p: DragSelectVec3) => DragSelectProjectedPoint | null,
  viewport?: DragSelectViewportRect,
  options?: {
    clampToViewport?: boolean;
    requireAllCorners?: boolean;
  },
): DragSelectScreenBounds | null {
  if (!Number.isFinite(box.x) || !Number.isFinite(box.y) || !Number.isFinite(box.z)) {
    return null;
  }
  const clampToViewport = options?.clampToViewport !== false;
  const requireAllCorners = options?.requireAllCorners === true;
  const hx = Math.abs(finiteOr(box.sx, 0)) * 0.5;
  const hy = Math.abs(finiteOr(box.sy, 0)) * 0.5;
  const hz = Math.abs(finiteOr(box.sz, 0)) * 0.5;
  const rot = box.rotation;
  const hasRot = hasFiniteNonZeroRotation(rot);

  let r00 = 1, r01 = 0, r02 = 0;
  let r10 = 0, r11 = 1, r12 = 0;
  let r20 = 0, r21 = 0, r22 = 1;
  if (hasRot) {
    const cx = Math.cos(rot![0]);
    const sinx = Math.sin(rot![0]);
    const cy = Math.cos(rot![1]);
    const siny = Math.sin(rot![1]);
    const cz = Math.cos(rot![2]);
    const sinz = Math.sin(rot![2]);
    r00 = cy * cz;
    r01 = cz * siny * sinx - sinz * cx;
    r02 = cz * siny * cx + sinz * sinx;
    r10 = cy * sinz;
    r11 = sinz * siny * sinx + cz * cx;
    r12 = sinz * siny * cx - cz * sinx;
    r20 = -siny;
    r21 = cy * sinx;
    r22 = cy * cx;
  }

  let minX = Infinity;
  let minY = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let projectedCount = 0;
  const scratch: DragSelectVec3 = { x: 0, y: 0, z: 0 };

  for (let ix = -1; ix <= 1; ix += 2) {
    const lx = ix * hx;
    for (let iy = -1; iy <= 1; iy += 2) {
      const ly = iy * hy;
      for (let iz = -1; iz <= 1; iz += 2) {
        const lz = iz * hz;
        if (hasRot) {
          scratch.x = box.x + r00 * lx + r01 * ly + r02 * lz;
          scratch.y = box.y + r10 * lx + r11 * ly + r12 * lz;
          scratch.z = box.z + r20 * lx + r21 * ly + r22 * lz;
        } else {
          scratch.x = box.x + lx;
          scratch.y = box.y + ly;
          scratch.z = box.z + lz;
        }
        const pt = projectPoint(scratch);
        if (!pt || pt.behindCamera || !Number.isFinite(pt.x) || !Number.isFinite(pt.y)) {
          if (requireAllCorners) return null;
          continue;
        }
        projectedCount++;
        if (pt.x < minX) minX = pt.x;
        if (pt.y < minY) minY = pt.y;
        if (pt.x > maxX) maxX = pt.x;
        if (pt.y > maxY) maxY = pt.y;
      }
    }
  }

  if (projectedCount === 0) return null;

  if (viewport) {
    const vRight = viewport.left + viewport.width;
    const vBottom = viewport.top + viewport.height;
    if (maxX < viewport.left || minX > vRight || maxY < viewport.top || minY > vBottom) {
      return null;
    }
    if (clampToViewport) {
      minX = Math.max(minX, viewport.left);
      minY = Math.max(minY, viewport.top);
      maxX = Math.min(maxX, vRight);
      maxY = Math.min(maxY, vBottom);
    }
  }

  return { minX, minY, maxX, maxY };
}

// 12 edges connecting the 8 corners of a box indexed by bitmask (ix << 2 | iy << 1 | iz).
const BOX_EDGE_INDICES: readonly (readonly [number, number])[] = [
  [0, 1], [2, 3], [4, 5], [6, 7],
  [0, 2], [1, 3], [4, 6], [5, 7],
  [0, 4], [1, 5], [2, 6], [3, 7],
];

// Reusable module-level scratch buffers for synchronous clip-space box projection (zero per-box GC).
const CLIP_SCRATCH_CX = new Float64Array(8);
const CLIP_SCRATCH_CY = new Float64Array(8);
const CLIP_SCRATCH_CZ = new Float64Array(8);
const CLIP_SCRATCH_CW = new Float64Array(8);
const CLIP_SCRATCH_NEAR_D = new Float64Array(8);

function projectWorldBoxWithClipMatrixCore(
  box: WorldBoxInput,
  viewProj: ArrayLike<number>,
  viewport: DragSelectViewportRect,
  clampToViewport: boolean,
  requireAllCorners: boolean,
): DragSelectScreenBounds | null {
  if (
    viewProj.length < 16 ||
    !Number.isFinite(box.x) ||
    !Number.isFinite(box.y) ||
    !Number.isFinite(box.z) ||
    viewport.width <= 0 ||
    viewport.height <= 0
  ) {
    return null;
  }
  const hx = Math.abs(finiteOr(box.sx, 0)) * 0.5;
  const hy = Math.abs(finiteOr(box.sy, 0)) * 0.5;
  const hz = Math.abs(finiteOr(box.sz, 0)) * 0.5;
  const rot = box.rotation;
  const hasRot = hasFiniteNonZeroRotation(rot);

  let r00 = 1, r01 = 0, r02 = 0;
  let r10 = 0, r11 = 1, r12 = 0;
  let r20 = 0, r21 = 0, r22 = 1;
  if (hasRot) {
    const cx = Math.cos(rot![0]);
    const sinx = Math.sin(rot![0]);
    const cy = Math.cos(rot![1]);
    const siny = Math.sin(rot![1]);
    const cz = Math.cos(rot![2]);
    const sinz = Math.sin(rot![2]);
    r00 = cy * cz;
    r01 = cz * siny * sinx - sinz * cx;
    r02 = cz * siny * cx + sinz * sinx;
    r10 = cy * sinz;
    r11 = sinz * siny * sinx + cz * cx;
    r12 = sinz * siny * cx - cz * sinx;
    r20 = -siny;
    r21 = cy * sinx;
    r22 = cy * cx;
  }

  const m0 = viewProj[0], m1 = viewProj[1], m2 = viewProj[2], m3 = viewProj[3];
  const m4 = viewProj[4], m5 = viewProj[5], m6 = viewProj[6], m7 = viewProj[7];
  const m8 = viewProj[8], m9 = viewProj[9], m10 = viewProj[10], m11 = viewProj[11];
  const m12 = viewProj[12], m13 = viewProj[13], m14 = viewProj[14], m15 = viewProj[15];

  const cxArr = CLIP_SCRATCH_CX;
  const cyArr = CLIP_SCRATCH_CY;
  const czArr = CLIP_SCRATCH_CZ;
  const cwArr = CLIP_SCRATCH_CW;
  const nearD = CLIP_SCRATCH_NEAR_D;

  let minNdcX = Infinity;
  let minNdcY = Infinity;
  let maxNdcX = -Infinity;
  let maxNdcY = -Infinity;
  let anyInside = false;
  let allBeyondFar = true;

  for (let idx = 0; idx < 8; idx++) {
    const lx = (idx & 4 ? 1 : -1) * hx;
    const ly = (idx & 2 ? 1 : -1) * hy;
    const lz = (idx & 1 ? 1 : -1) * hz;
    const wx = hasRot ? box.x + r00 * lx + r01 * ly + r02 * lz : box.x + lx;
    const wy = hasRot ? box.y + r10 * lx + r11 * ly + r12 * lz : box.y + ly;
    const wz = hasRot ? box.z + r20 * lx + r21 * ly + r22 * lz : box.z + lz;
    const cx = m0 * wx + m4 * wy + m8 * wz + m12;
    const cy = m1 * wx + m5 * wy + m9 * wz + m13;
    const cz = m2 * wx + m6 * wy + m10 * wz + m14;
    const cw = m3 * wx + m7 * wy + m11 * wz + m15;
    cxArr[idx] = cx;
    cyArr[idx] = cy;
    czArr[idx] = cz;
    cwArr[idx] = cw;
    if (cz <= cw) allBeyondFar = false;
    // OpenGL/WebGL near plane: z_clip >= -w_clip <=> cz + cw >= 0
    const d = cz + cw;
    nearD[idx] = d;
    if (requireAllCorners && (d < 0 || cz > cw || !(cw > 1e-6))) {
      return null;
    }
    if (d >= 0 && cw > 1e-6) {
      const nx = cx / cw;
      const ny = cy / cw;
      if (Number.isFinite(nx) && Number.isFinite(ny)) {
        anyInside = true;
        if (nx < minNdcX) minNdcX = nx;
        if (ny < minNdcY) minNdcY = ny;
        if (nx > maxNdcX) maxNdcX = nx;
        if (ny > maxNdcY) maxNdcY = ny;
      }
    }
  }

  if (allBeyondFar) return null;

  // Clip straddling edges against near plane (cz + cw = 0) unless all corners are required inside.
  if (!requireAllCorners) {
    for (let e = 0; e < 12; e++) {
      const a = BOX_EDGE_INDICES[e][0];
      const b = BOX_EDGE_INDICES[e][1];
      const da = nearD[a];
      const db = nearD[b];
      if ((da >= 0 && db < 0) || (da < 0 && db >= 0)) {
        const denom = da - db;
        if (Math.abs(denom) <= 1e-12) continue;
        const t = da / denom;
        const cw = cwArr[a] + t * (cwArr[b] - cwArr[a]);
        if (cw <= 1e-6) continue;
        const cx = cxArr[a] + t * (cxArr[b] - cxArr[a]);
        const cy = cyArr[a] + t * (cyArr[b] - cyArr[a]);
        const nx = cx / cw;
        const ny = cy / cw;
        if (Number.isFinite(nx) && Number.isFinite(ny)) {
          anyInside = true;
          if (nx < minNdcX) minNdcX = nx;
          if (ny < minNdcY) minNdcY = ny;
          if (nx > maxNdcX) maxNdcX = nx;
          if (ny > maxNdcY) maxNdcY = ny;
        }
      }
    }
  }

  if (!anyInside) return null;
  if (maxNdcX < -1 || minNdcX > 1 || maxNdcY < -1 || minNdcY > 1) return null;

  const rawMinX = viewport.left + (minNdcX * 0.5 + 0.5) * viewport.width;
  const rawMaxX = viewport.left + (maxNdcX * 0.5 + 0.5) * viewport.width;
  const rawMinY = viewport.top + (0.5 - maxNdcY * 0.5) * viewport.height;
  const rawMaxY = viewport.top + (0.5 - minNdcY * 0.5) * viewport.height;

  if (!clampToViewport) {
    return { minX: rawMinX, minY: rawMinY, maxX: rawMaxX, maxY: rawMaxY };
  }

  const vRight = viewport.left + viewport.width;
  const vBottom = viewport.top + viewport.height;
  const minX = Math.max(viewport.left, Math.min(vRight, rawMinX));
  const maxX = Math.max(viewport.left, Math.min(vRight, rawMaxX));
  const minY = Math.max(viewport.top, Math.min(vBottom, rawMinY));
  const maxY = Math.max(viewport.top, Math.min(vBottom, rawMaxY));
  return { minX, minY, maxX, maxY };
}

/**
 * Projects a world-space OBB to a 2D screen-space AABB using a WebGL column-major 4x4
 * view-projection matrix with exact homogeneous clip-space near-plane edge clipping
 * (z_clip + w_clip >= 0). Prevents shrunken/inverted screen bounds when a large part
 * straddles the camera near plane.
 */
export function projectWorldBoxWithClipMatrix(
  box: WorldBoxInput,
  viewProj: ArrayLike<number>,
  viewport: DragSelectViewportRect,
  options?: { clampToViewport?: boolean; requireAllCorners?: boolean },
): DragSelectScreenBounds | null {
  return projectWorldBoxWithClipMatrixCore(
    box,
    viewProj,
    viewport,
    options?.clampToViewport !== false,
    options?.requireAllCorners === true,
  );
}

/**
 * Projects a single 3D world point through a WebGL column-major 4x4 view-projection matrix
 * into viewport CSS pixel coordinates. Returns `behindCamera: true` if behind near plane,
 * or `null` if non-finite / beyond far plane.
 */
export function projectPointWithClipMatrix(
  point: DragSelectVec3,
  viewProj: ArrayLike<number>,
  viewport: DragSelectViewportRect,
): DragSelectProjectedPoint | null {
  if (
    viewProj.length < 16 ||
    !isFiniteVec3(point) ||
    viewport.width <= 0 ||
    viewport.height <= 0
  ) {
    return null;
  }
  const cx = viewProj[0] * point.x + viewProj[4] * point.y + viewProj[8] * point.z + viewProj[12];
  const cy = viewProj[1] * point.x + viewProj[5] * point.y + viewProj[9] * point.z + viewProj[13];
  const cz = viewProj[2] * point.x + viewProj[6] * point.y + viewProj[10] * point.z + viewProj[14];
  const cw = viewProj[3] * point.x + viewProj[7] * point.y + viewProj[11] * point.z + viewProj[15];
  if (!(cw > 1e-6) || cz < -cw) {
    return { x: 0, y: 0, behindCamera: true };
  }
  if (cz > cw) return null;
  const x = viewport.left + ((cx / cw) * 0.5 + 0.5) * viewport.width;
  const y = viewport.top + (0.5 - (cy / cw) * 0.5) * viewport.height;
  if (!Number.isFinite(x) || !Number.isFinite(y)) return null;
  return { x, y, behindCamera: false };
}

export function screenBoundsIntersectsRect(
  bounds: DragSelectScreenBounds,
  rect: DragSelectRect,
): boolean {
  return (
    bounds.maxX >= rect.left &&
    bounds.minX <= rect.right &&
    bounds.maxY >= rect.top &&
    bounds.minY <= rect.bottom
  );
}

export function screenBoundsContainedInRect(
  bounds: DragSelectScreenBounds,
  rect: DragSelectRect,
): boolean {
  return (
    bounds.minX >= rect.left &&
    bounds.maxX <= rect.right &&
    bounds.minY >= rect.top &&
    bounds.maxY <= rect.bottom
  );
}

export type ScreenBoundsHitMode = 'center' | 'intersects' | 'contains';

/**
 * Screen-space marquee hit test supporting center-point, AABB-intersection, and full-containment
 * modes. Skips candidates marked `locked: true`.
 */
export function hitTestDragSelectScreenBounds(
  candidates: readonly DragSelectCandidate[],
  rect: DragSelectRect,
  projectPoint: (p: DragSelectVec3) => DragSelectProjectedPoint | null,
  options?: {
    mode?: ScreenBoundsHitMode;
    viewport?: DragSelectViewportRect;
  },
): number[] {
  if (candidates.length === 0 || rect.width <= 0 || rect.height <= 0) return [];
  const mode = options?.mode ?? 'center';
  const viewport = options?.viewport;
  const hits: number[] = [];
  const boxScratch: WorldBoxInput = { x: 0, y: 0, z: 0, sx: 0, sy: 0, sz: 0 };
  const containsOpts = mode === 'contains' ? { clampToViewport: false, requireAllCorners: true } : undefined;

  for (let i = 0; i < candidates.length; i++) {
    const c = candidates[i];
    if (c.locked) continue;
    if (mode === 'center' || !c.size) {
      const pt = projectPoint(c.center);
      if (!pt || pt.behindCamera || !Number.isFinite(pt.x) || !Number.isFinite(pt.y)) continue;
      if (pt.x >= rect.left && pt.x <= rect.right && pt.y >= rect.top && pt.y <= rect.bottom) {
        hits.push(c.id);
      }
      continue;
    }
    boxScratch.x = c.center.x;
    boxScratch.y = c.center.y;
    boxScratch.z = c.center.z;
    boxScratch.sx = c.size.x;
    boxScratch.sy = c.size.y;
    boxScratch.sz = c.size.z;
    boxScratch.rotation = c.rotation;
    const bounds = projectWorldBoxToScreenBounds(boxScratch, projectPoint, viewport, containsOpts);
    if (!bounds) continue;
    const hit =
      mode === 'contains'
        ? screenBoundsContainedInRect(bounds, rect)
        : screenBoundsIntersectsRect(bounds, rect);
    if (hit) hits.push(c.id);
  }
  return hits;
}

export interface ClipFrustumPlane {
  a: number;
  b: number;
  c: number;
  d: number;
}

/**
 * Extracts the 6 normalized inward-facing view-frustum planes (Left, Right, Bottom, Top,
 * Near, Far) from a WebGL column-major 4x4 view-projection matrix using the Gribb-Hartmann method.
 * A point (x, y, z) is inside plane p iff p.a * x + p.b * y + p.c * z + p.d >= 0.
 */
export function extractViewFrustumPlanesFromMatrix(
  viewProj: ArrayLike<number>,
): ClipFrustumPlane[] {
  if (viewProj.length < 16) return [];
  const m0 = viewProj[0], m1 = viewProj[1], m2 = viewProj[2], m3 = viewProj[3];
  const m4 = viewProj[4], m5 = viewProj[5], m6 = viewProj[6], m7 = viewProj[7];
  const m8 = viewProj[8], m9 = viewProj[9], m10 = viewProj[10], m11 = viewProj[11];
  const m12 = viewProj[12], m13 = viewProj[13], m14 = viewProj[14], m15 = viewProj[15];

  const raw: [number, number, number, number][] = [
    [m3 + m0, m7 + m4, m11 + m8, m15 + m12], // Left
    [m3 - m0, m7 - m4, m11 - m8, m15 - m12], // Right
    [m3 + m1, m7 + m5, m11 + m9, m15 + m13], // Bottom
    [m3 - m1, m7 - m5, m11 - m9, m15 - m13], // Top
    [m3 + m2, m7 + m6, m11 + m10, m15 + m14], // Near
    [m3 - m2, m7 - m6, m11 - m10, m15 - m14], // Far
  ];

  const out: ClipFrustumPlane[] = [];
  for (let i = 0; i < 6; i++) {
    const a = raw[i][0];
    const b = raw[i][1];
    const c = raw[i][2];
    const d = raw[i][3];
    const len = Math.hypot(a, b, c);
    if (!(len > 1e-9) || !Number.isFinite(d)) return [];
    const inv = 1 / len;
    out.push({ a: a * inv, b: b * inv, c: c * inv, d: d * inv });
  }
  return out;
}

function isSphereOutsideViewFrustum(
  x: number,
  y: number,
  z: number,
  radius: number,
  planes: readonly ClipFrustumPlane[],
): boolean {
  if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) return true;
  const r = Number.isFinite(radius) ? Math.abs(radius) : 0;
  for (let i = 0; i < planes.length; i++) {
    const p = planes[i];
    if (p.a * x + p.b * y + p.c * z + p.d < -r) {
      return true;
    }
  }
  return false;
}

/**
 * High-performance screen-space marquee hit test using a WebGL column-major 4x4
 * view-projection matrix directly (zero per-candidate callback allocations in 'center' mode,
 * and Gribb-Hartmann bounding-sphere frustum pre-cull + exact near-plane edge clipping
 * in 'intersects'/'contains' modes). Skips candidates marked `locked: true`.
 */
export function hitTestDragSelectClipMatrix(
  candidates: readonly DragSelectCandidate[],
  rect: DragSelectRect,
  viewProj: ArrayLike<number>,
  viewport: DragSelectViewportRect,
  options?: { mode?: ScreenBoundsHitMode },
): number[] {
  if (
    candidates.length === 0 ||
    viewProj.length < 16 ||
    rect.width <= 0 ||
    rect.height <= 0 ||
    viewport.width <= 0 ||
    viewport.height <= 0
  ) {
    return [];
  }
  const mode = options?.mode ?? 'center';
  const m0 = viewProj[0], m1 = viewProj[1], m2 = viewProj[2], m3 = viewProj[3];
  const m4 = viewProj[4], m5 = viewProj[5], m6 = viewProj[6], m7 = viewProj[7];
  const m8 = viewProj[8], m9 = viewProj[9], m10 = viewProj[10], m11 = viewProj[11];
  const m12 = viewProj[12], m13 = viewProj[13], m14 = viewProj[14], m15 = viewProj[15];
  const vLeft = viewport.left;
  const vTop = viewport.top;
  const vWidth = viewport.width;
  const vHeight = viewport.height;
  const rLeft = rect.left;
  const rRight = rect.right;
  const rTop = rect.top;
  const rBottom = rect.bottom;
  const viewPlanes = mode !== 'center' ? extractViewFrustumPlanesFromMatrix(viewProj) : [];

  const hits: number[] = [];
  const boxScratch: WorldBoxInput = { x: 0, y: 0, z: 0, sx: 0, sy: 0, sz: 0 };

  for (let i = 0; i < candidates.length; i++) {
    const c = candidates[i];
    if (c.locked) continue;
    const p = c.center;
    if (mode === 'center' || !c.size) {
      const cx = m0 * p.x + m4 * p.y + m8 * p.z + m12;
      const cy = m1 * p.x + m5 * p.y + m9 * p.z + m13;
      const cz = m2 * p.x + m6 * p.y + m10 * p.z + m14;
      const cw = m3 * p.x + m7 * p.y + m11 * p.z + m15;
      if (!(cw > 1e-6) || cz < -cw || cz > cw) continue;
      const sx = vLeft + ((cx / cw) * 0.5 + 0.5) * vWidth;
      const sy = vTop + (0.5 - (cy / cw) * 0.5) * vHeight;
      if (sx >= rLeft && sx <= rRight && sy >= rTop && sy <= rBottom) {
        hits.push(c.id);
      }
      continue;
    }
    if (viewPlanes.length === 6) {
      const r = 0.5 * Math.hypot(finiteOr(c.size.x, 0), finiteOr(c.size.y, 0), finiteOr(c.size.z, 0));
      if (isSphereOutsideViewFrustum(p.x, p.y, p.z, r, viewPlanes)) continue;
    }
    boxScratch.x = p.x;
    boxScratch.y = p.y;
    boxScratch.z = p.z;
    boxScratch.sx = c.size.x;
    boxScratch.sy = c.size.y;
    boxScratch.sz = c.size.z;
    boxScratch.rotation = c.rotation;
    // Do NOT clamp bounds to viewport in 'contains' mode so partially off-screen objects aren't falsely contained.
    const bounds = projectWorldBoxWithClipMatrixCore(
      boxScratch,
      viewProj,
      viewport,
      mode !== 'contains',
      mode === 'contains',
    );
    if (!bounds) continue;
    const hit =
      mode === 'contains'
        ? screenBoundsContainedInRect(bounds, rect)
        : screenBoundsIntersectsRect(bounds, rect);
    if (hit) hits.push(c.id);
  }
  return hits;
}

const NON_LIFT_CONTAINER_CLASSES = new Set([
  'Workspace',
  'WorldModel',
  'DataModel',
]);

const LIFT_MODEL_CLASSES = new Set([
  'Model',
  'Actor',
  'Tool',
  'Accessory',
  'Hat',
]);

/**
 * Cycle-safe check returning true iff `id` is a descendant of a `Workspace` node.
 * Accepts an optional memoization map so large scenes resolve in O(N) total time.
 */
export function isDescendantOfWorkspace(
  id: number,
  nodesById: ReadonlyMap<number, DragSelectHierarchyNode>,
  cache?: Map<number, boolean>,
): boolean {
  const cached = cache?.get(id);
  if (cached !== undefined) return cached;

  const trail: number[] = [];
  const visited = new Set<number>();
  let curr = nodesById.get(id);
  let result = false;

  while (curr) {
    if (visited.has(curr.id)) break;
    visited.add(curr.id);
    const hit = cache?.get(curr.id);
    if (hit !== undefined) {
      result = hit;
      break;
    }
    trail.push(curr.id);
    const pid = curr.parentId;
    if (pid === undefined || pid === null || pid <= 0) break;
    const parent = nodesById.get(pid);
    if (!parent) break;
    if (parent.className === 'Workspace') {
      result = true;
      break;
    }
    curr = parent;
  }

  if (cache) {
    for (let i = 0; i < trail.length; i++) {
      cache.set(trail[i], result);
    }
  }
  return result;
}

/**
 * Resolves the selectable instance id for a hit BasePart matching Studio 0.751
 * `getSelectableWithCache.luau`:
 * - When `Alt` is held (`modifiers.altKey === true`), deep-selects the part itself.
 * - Otherwise walks up `parentId` to the outermost `Model`/`Actor`/`Tool`/`Accessory`/`Hat`
 *   ancestor under `Workspace` (stopping before `Workspace`/`WorldModel`/`DataModel`).
 * - Cycle-safe against malformed parent chains; supports optional memoization cache.
 */
export function resolveDragSelectTargetId(
  partId: number,
  nodesById: ReadonlyMap<number, DragSelectHierarchyNode>,
  modifiers: DragSelectModifiers,
  cache?: Map<number, number>,
): number {
  if (isDeepSelectActive(modifiers)) return partId;
  const cached = cache?.get(partId);
  if (cached !== undefined) return cached;

  let selectableId = partId;
  let curr = nodesById.get(partId);
  const visited = new Set<number>([partId]);
  const trail: number[] = [];
  while (curr && curr.parentId !== undefined && curr.parentId !== null && curr.parentId > 0) {
    const pid = curr.parentId;
    if (visited.has(pid)) break;
    visited.add(pid);
    const parent = nodesById.get(pid);
    if (!parent) break;
    if (parent.className && NON_LIFT_CONTAINER_CLASSES.has(parent.className)) {
      break;
    }
    if (parent.className && LIFT_MODEL_CLASSES.has(parent.className)) {
      selectableId = parent.id;
    }
    trail.push(parent.id);
    curr = parent;
  }
  if (cache) {
    cache.set(partId, selectableId);
    // Only cache ancestors that are strictly above or equal to selectableId when no Model sits above them.
    if (selectableId !== partId) {
      for (let i = 0; i < trail.length; i++) {
        if (trail[i] === selectableId) {
          cache.set(trail[i], selectableId);
          break;
        }
      }
    }
  }
  return selectableId;
}

/**
 * Returns true iff the instance or any ancestor (stopping before Workspace/DataModel) is locked.
 * Cycle-safe with optional memoization cache.
 */
export function isNodeLockedInHierarchy(
  id: number,
  nodesById: ReadonlyMap<number, DragSelectHierarchyNode>,
  cache?: Map<number, boolean>,
): boolean {
  const cached = cache?.get(id);
  if (cached !== undefined) return cached;

  const visited = new Set<number>();
  const trail: number[] = [];
  let curr = nodesById.get(id);
  let locked = false;

  while (curr) {
    if (visited.has(curr.id)) break;
    visited.add(curr.id);
    const hit = cache?.get(curr.id);
    if (hit !== undefined) {
      locked = hit;
      break;
    }
    if (curr.locked) {
      locked = true;
      trail.push(curr.id);
      break;
    }
    trail.push(curr.id);
    if (curr.className && NON_LIFT_CONTAINER_CLASSES.has(curr.className)) break;
    const pid = curr.parentId;
    if (pid === undefined || pid === null || pid <= 0) break;
    curr = nodesById.get(pid);
  }

  if (cache) {
    for (let i = 0; i < trail.length; i++) {
      cache.set(trail[i], locked);
    }
  }
  return locked;
}

/**
 * Filters raw hit part ids for Studio 0.751 marquee rules (excluding Locked parts,
 * Terrain, non-Workspace descendants when enabled, and optionally invisible parts),
 * then resolves Model lifting vs Alt deep-select while preserving first-hit insertion
 * order and deduplicating lifted Model ids.
 */
export function filterAndResolveDragSelectHits(
  hitIds: readonly number[],
  nodesById: ReadonlyMap<number, DragSelectHierarchyNode>,
  modifiers: DragSelectModifiers,
  options?: {
    excludeLocked?: boolean;
    respectAncestorLock?: boolean;
    excludeTerrain?: boolean;
    excludeInvisible?: boolean;
    requireWorkspaceDescendant?: boolean;
    excludeTags?: readonly string[];
  },
): number[] {
  const excludeLocked = options?.excludeLocked !== false;
  const respectAncestorLock = options?.respectAncestorLock === true;
  const excludeTerrain = options?.excludeTerrain !== false;
  const excludeInvisible = options?.excludeInvisible === true;
  const requireWorkspace = options?.requireWorkspaceDescendant === true;
  const excludeTagSet = options?.excludeTags && options.excludeTags.length > 0 ? new Set(options.excludeTags) : null;
  const wsCache = requireWorkspace ? new Map<number, boolean>() : undefined;
  const lockCache = excludeLocked && respectAncestorLock ? new Map<number, boolean>() : undefined;
  const liftCache = isDeepSelectActive(modifiers) ? undefined : new Map<number, number>();
  const out: number[] = [];
  const seen = new Set<number>();

  for (let i = 0; i < hitIds.length; i++) {
    const id = hitIds[i];
    const node = nodesById.get(id);
    if (node) {
      if (excludeLocked && (node.locked || (respectAncestorLock && isNodeLockedInHierarchy(id, nodesById, lockCache)))) {
        continue;
      }
      if (excludeTagSet && node.tags && node.tags.some((t) => excludeTagSet.has(t))) {
        continue;
      }
      if (excludeTerrain && (node.className === 'Terrain' || node.name === 'Terrain')) continue;
      if (excludeInvisible && typeof node.transparency === 'number' && node.transparency >= 0.99) {
        continue;
      }
      if (requireWorkspace && !isDescendantOfWorkspace(id, nodesById, wsCache)) continue;
    }
    const targetId = resolveDragSelectTargetId(id, nodesById, modifiers, liftCache);
    if (!seen.has(targetId)) {
      seen.add(targetId);
      out.push(targetId);
    }
  }
  return out;
}

export interface DragSelectScenePart extends WorldBoxInput {
  id: number;
  parentId?: number;
  className?: string;
  name?: string;
  locked?: boolean;
  transparency?: number;
  tags?: readonly string[];
}

/**
 * Builds Studio 0.751 `DragSelector.luau` selectable candidates from scene parts:
 * - Excludes `locked` parts, `Terrain`, non-Workspace descendants (when enabled),
 *   and (optionally) invisible parts (`transparency >= 0.99`).
 * - When `Alt` is held (`isDeepSelectActive(modifiers)`): returns one candidate per unlocked part.
 * - Otherwise groups unlocked descendant parts by their outermost `Model`/`Actor`/`Tool`/`Accessory`
 *   ancestor and computes each Model's combined world-space bounding box center & size
 *   (so dragging across a Model's center selects the Model even if its center falls in empty space
 *   between child parts, matching Roblox Studio `DragSelector.luau`).
 */
export function buildDragSelectCandidates(
  parts: readonly DragSelectScenePart[],
  nodesById: ReadonlyMap<number, DragSelectHierarchyNode>,
  modifiers: DragSelectModifiers,
  options?: {
    excludeLocked?: boolean;
    respectAncestorLock?: boolean;
    excludeTerrain?: boolean;
    excludeInvisible?: boolean;
    requireWorkspaceDescendant?: boolean;
    excludeTags?: readonly string[];
    predicate?: (part: DragSelectScenePart) => boolean;
  },
): DragSelectCandidate[] {
  const excludeLocked = options?.excludeLocked !== false;
  const respectAncestorLock = options?.respectAncestorLock === true;
  const excludeTerrain = options?.excludeTerrain !== false;
  const excludeInvisible = options?.excludeInvisible === true;
  const requireWorkspace = options?.requireWorkspaceDescendant === true;
  const excludeTagSet = options?.excludeTags && options.excludeTags.length > 0 ? new Set(options.excludeTags) : null;
  const predicate = options?.predicate;
  const deepSelect = isDeepSelectActive(modifiers);

  const wsCache = requireWorkspace ? new Map<number, boolean>() : undefined;
  const lockCache = excludeLocked && respectAncestorLock ? new Map<number, boolean>() : undefined;
  const liftCache = deepSelect ? undefined : new Map<number, number>();
  const groupedBoxes = new Map<number, WorldBoxInput[]>();
  const directCandidates: DragSelectCandidate[] = [];
  const targetOrder: number[] = [];

  for (let i = 0; i < parts.length; i++) {
    const p = parts[i];
    if (excludeLocked && (p.locked || (respectAncestorLock && isNodeLockedInHierarchy(p.id, nodesById, lockCache)))) {
      continue;
    }
    if (excludeTagSet) {
      const partTags = p.tags ?? nodesById.get(p.id)?.tags;
      if (partTags && partTags.some((t) => excludeTagSet.has(t))) {
        continue;
      }
    }
    if (excludeTerrain && (p.className === 'Terrain' || p.name === 'Terrain')) continue;
    if (excludeInvisible && typeof p.transparency === 'number' && p.transparency >= 0.99) continue;
    if (requireWorkspace && !isDescendantOfWorkspace(p.id, nodesById, wsCache)) continue;
    if (predicate && !predicate(p)) continue;
    if (!Number.isFinite(p.x) || !Number.isFinite(p.y) || !Number.isFinite(p.z)) continue;

    if (deepSelect) {
      directCandidates.push({
        id: p.id,
        center: { x: p.x, y: p.y, z: p.z },
        size: { x: Math.abs(finiteOr(p.sx, 0)), y: Math.abs(finiteOr(p.sy, 0)), z: Math.abs(finiteOr(p.sz, 0)) },
        rotation: p.rotation,
        locked: false,
        parentId: p.parentId,
        className: p.className,
      });
      continue;
    }

    const targetId = resolveDragSelectTargetId(p.id, nodesById, modifiers, liftCache);
    if (targetId === p.id) {
      directCandidates.push({
        id: p.id,
        center: { x: p.x, y: p.y, z: p.z },
        size: { x: Math.abs(finiteOr(p.sx, 0)), y: Math.abs(finiteOr(p.sy, 0)), z: Math.abs(finiteOr(p.sz, 0)) },
        rotation: p.rotation,
        locked: false,
        parentId: p.parentId,
        className: p.className,
      });
    } else {
      let bucket = groupedBoxes.get(targetId);
      if (!bucket) {
        bucket = [];
        groupedBoxes.set(targetId, bucket);
        targetOrder.push(targetId);
      }
      bucket.push(p);
    }
  }

  if (targetOrder.length === 0) return directCandidates;

  const out: DragSelectCandidate[] = directCandidates.slice();
  for (let i = 0; i < targetOrder.length; i++) {
    const modelId = targetOrder[i];
    const boxes = groupedBoxes.get(modelId)!;
    const bounds = computeCombinedWorldBounds(boxes);
    if (!bounds) continue;
    const node = nodesById.get(modelId);
    out.push({
      id: modelId,
      center: bounds.center,
      size: bounds.size,
      locked: false,
      parentId: node?.parentId,
      className: node?.className,
    });
  }
  return out;
}

/**
 * Updates insertion order for candidates currently in the drag box and returns
 * the updated state plus whether membership changed (for live selection updates).
 * Source: DraggerFramework/Utility/DragSelector.luau:266-310.
 */
export function updateInsertionOrder(
  state: DragSelectState,
  hitIds: readonly number[],
): { state: DragSelectState; changed: boolean; orderedIds: number[] } {
  // Fast path: if every hitId is already in state.inBoxIds and counts match, avoid cloning/sorting.
  const prevIds = state.inBoxIds;
  const prevOrder = state.insertionOrder;
  if (hitIds.length === 0 && prevIds.length === 0) {
    return { state, changed: false, orderedIds: prevIds };
  }

  let fastSame = hitIds.length === prevIds.length;
  if (fastSame) {
    // Zero-allocation fast path: exact same sequence as previous frame (common with static caches).
    let exactOrder = true;
    for (let i = 0; i < prevIds.length; i++) {
      if (hitIds[i] !== prevIds[i]) {
        exactOrder = false;
        break;
      }
    }
    if (exactOrder) {
      return { state, changed: false, orderedIds: prevIds };
    }
    // Verify all hitIds are present in prevOrder (prototype-safe) and unique.
    let allPresent = true;
    for (let i = 0; i < hitIds.length; i++) {
      if (!Object.prototype.hasOwnProperty.call(prevOrder, hitIds[i])) {
        allPresent = false;
        break;
      }
    }
    if (allPresent) {
      // Confirm no duplicates in hitIds shrunk the unique count below prevIds.length.
      const uniq = new Set<number>(hitIds);
      if (uniq.size === prevIds.length) {
        return { state, changed: false, orderedIds: prevIds };
      }
    }
  }

  const prevSet = new Set<number>(prevIds);
  const nextSet = new Set<number>();
  const nextOrder: Record<number, number> = { ...prevOrder };
  let nextSeq = state.insertionOrderNext;
  let changed = false;

  for (let i = 0; i < hitIds.length; i++) {
    const id = hitIds[i];
    if (nextSet.has(id)) continue;
    nextSet.add(id);
    if (!prevSet.has(id)) {
      changed = true;
      nextOrder[id] = nextSeq++;
    }
  }
  if (!changed && nextSet.size !== prevSet.size) {
    changed = true;
  }
  for (const oldId of prevSet) {
    if (!nextSet.has(oldId)) {
      changed = true;
      delete nextOrder[oldId];
    }
  }

  if (!changed) {
    return { state, changed: false, orderedIds: prevIds };
  }

  const orderedIds = Array.from(nextSet).sort((a, b) => (nextOrder[a] ?? 0) - (nextOrder[b] ?? 0));
  return {
    state: {
      ...state,
      insertionOrder: nextOrder,
      insertionOrderNext: nextSeq,
      inBoxIds: orderedIds,
    },
    changed: true,
    orderedIds,
  };
}

/**
 * Computes the resulting selection for a drag-select update/commit.
 * Source: DragSelector.luau:211-221 & SelectionHelper.luau:150-200.
 * - Plain drag: replace selection with the in-box set (in insertion order).
 * - Extending (Ctrl/Cmd/Shift): XOR symmetric difference against selectionBeforeDrag
 *   (or union for Shift-only when extendBehavior === 'split').
 */
export function resolveDragSelectAction(
  selectionBeforeDrag: Iterable<number>,
  hitIds: readonly number[],
  modifiers: DragSelectModifiers,
  extendBehavior: DragSelectExtendBehavior = 'toggle',
): DragSelectAction {
  const mode = getDragSelectMode(modifiers, extendBehavior);
  const extend = mode !== 'replace';
  const deepSelect = isDeepSelectActive(modifiers);
  const uniqueHits: number[] = [];
  const hitSet = new Set<number>();
  for (let i = 0; i < hitIds.length; i++) {
    const id = hitIds[i];
    if (!hitSet.has(id)) {
      hitSet.add(id);
      uniqueHits.push(id);
    }
  }

  if (mode === 'replace') {
    return {
      mode: 'replace',
      extend: false,
      deepSelect,
      hitIds: uniqueHits,
      resultIds: uniqueHits,
    };
  }

  if (mode === 'add') {
    // Union: keep all prior items in order, append new in-box items.
    const resultIds: number[] = [];
    const seen = new Set<number>();
    for (const id of selectionBeforeDrag) {
      if (seen.has(id)) continue;
      seen.add(id);
      resultIds.push(id);
    }
    for (let i = 0; i < uniqueHits.length; i++) {
      const id = uniqueHits[i];
      if (!seen.has(id)) {
        seen.add(id);
        resultIds.push(id);
      }
    }
    return {
      mode: 'add',
      extend: true,
      deepSelect,
      hitIds: uniqueHits,
      resultIds,
    };
  }

  if (mode === 'subtract') {
    const resultIds: number[] = [];
    const seen = new Set<number>();
    for (const id of selectionBeforeDrag) {
      if (seen.has(id)) continue;
      seen.add(id);
      if (!hitSet.has(id)) resultIds.push(id);
    }
    return {
      mode: 'subtract',
      extend: true,
      deepSelect,
      hitIds: uniqueHits,
      resultIds,
    };
  }

  // Symmetric difference (XOR): keep prior items not in box, add box items not in prior.
  const resultIds: number[] = [];
  const priorSet = new Set<number>();
  for (const id of selectionBeforeDrag) {
    if (priorSet.has(id)) continue;
    priorSet.add(id);
    if (!hitSet.has(id)) {
      resultIds.push(id);
    }
  }
  for (let i = 0; i < uniqueHits.length; i++) {
    const id = uniqueHits[i];
    if (!priorSet.has(id)) {
      resultIds.push(id);
    }
  }
  return {
    mode: 'toggle',
    extend: true,
    deepSelect,
    hitIds: uniqueHits,
    resultIds,
  };
}

export interface WorldBoxInput {
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
  rotation?: readonly [number, number, number];
}

export interface CombinedWorldBounds {
  center: DragSelectVec3;
  size: DragSelectVec3;
  min: DragSelectVec3;
  max: DragSelectVec3;
}

/**
 * Computes the combined world-space AABB enclosing one or more oriented boxes.
 * Uses direct abs-rotation-matrix half-extent projection (exact match to 8-corner min/max
 * with zero per-corner allocations and 1x trig per box).
 */
export function computeCombinedWorldBounds(boxes: readonly WorldBoxInput[]): CombinedWorldBounds | null {
  if (boxes.length === 0) return null;
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;
  let validCount = 0;

  for (let i = 0; i < boxes.length; i++) {
    const b = boxes[i];
    if (!Number.isFinite(b.x) || !Number.isFinite(b.y) || !Number.isFinite(b.z)) {
      continue;
    }
    const hx = Math.abs(finiteOr(b.sx, 0)) * 0.5;
    const hy = Math.abs(finiteOr(b.sy, 0)) * 0.5;
    const hz = Math.abs(finiteOr(b.sz, 0)) * 0.5;
    const rot = b.rotation;
    let ex = hx;
    let ey = hy;
    let ez = hz;
    if (hasFiniteNonZeroRotation(rot)) {
      const cx = Math.cos(rot[0]);
      const sinx = Math.sin(rot[0]);
      const cy = Math.cos(rot[1]);
      const siny = Math.sin(rot[1]);
      const cz = Math.cos(rot[2]);
      const sinz = Math.sin(rot[2]);
      const r00 = cy * cz;
      const r01 = cz * siny * sinx - sinz * cx;
      const r02 = cz * siny * cx + sinz * sinx;
      const r10 = cy * sinz;
      const r11 = sinz * siny * sinx + cz * cx;
      const r12 = sinz * siny * cx - cz * sinx;
      const r20 = -siny;
      const r21 = cy * sinx;
      const r22 = cy * cx;
      ex = Math.abs(r00) * hx + Math.abs(r01) * hy + Math.abs(r02) * hz;
      ey = Math.abs(r10) * hx + Math.abs(r11) * hy + Math.abs(r12) * hz;
      ez = Math.abs(r20) * hx + Math.abs(r21) * hy + Math.abs(r22) * hz;
    }
    validCount++;
    if (b.x - ex < minX) minX = b.x - ex;
    if (b.y - ey < minY) minY = b.y - ey;
    if (b.z - ez < minZ) minZ = b.z - ez;
    if (b.x + ex > maxX) maxX = b.x + ex;
    if (b.y + ey > maxY) maxY = b.y + ey;
    if (b.z + ez > maxZ) maxZ = b.z + ez;
  }

  if (validCount === 0) return null;

  return {
    center: { x: (minX + maxX) * 0.5, y: (minY + maxY) * 0.5, z: (minZ + maxZ) * 0.5 },
    size: { x: maxX - minX, y: maxY - minY, z: maxZ - minZ },
    min: { x: minX, y: minY, z: minZ },
    max: { x: maxX, y: maxY, z: maxZ },
  };
}

/** Structural event shape accepted by attachDragSelectLifecycle (compatible with DOM PointerEvent/KeyboardEvent and synthetic test events). */
export interface DragSelectDomEventLike {
  readonly type?: string;
  readonly button?: number;
  readonly buttons?: number;
  readonly pointerId?: number;
  readonly isPrimary?: boolean;
  readonly clientX?: number;
  readonly clientY?: number;
  readonly ctrlKey?: boolean;
  readonly metaKey?: boolean;
  readonly shiftKey?: boolean;
  readonly altKey?: boolean;
  readonly key?: string;
  readonly keyCode?: number;
  readonly isComposing?: boolean;
  preventDefault?(): void;
}

export type DragSelectEventListenerLike = (ev: DragSelectDomEventLike) => void;

/** Minimal structural DOM types so attachDragSelectLifecycle stays ownerDocument-safe and SSR/Node-safe. */
export interface DragSelectEventTargetLike {
  addEventListener(type: string, listener: DragSelectEventListenerLike, options?: boolean | AddEventListenerOptions): void;
  removeEventListener(type: string, listener: DragSelectEventListenerLike, options?: boolean | EventListenerOptions): void;
  setPointerCapture?(pointerId: number): void;
  releasePointerCapture?(pointerId: number): void;
  ownerDocument?: {
    hidden?: boolean;
    addEventListener(type: string, listener: DragSelectEventListenerLike, options?: boolean | AddEventListenerOptions): void;
    removeEventListener(type: string, listener: DragSelectEventListenerLike, options?: boolean | EventListenerOptions): void;
    defaultView?: {
      addEventListener(type: string, listener: DragSelectEventListenerLike, options?: boolean | AddEventListenerOptions): void;
      removeEventListener(type: string, listener: DragSelectEventListenerLike, options?: boolean | EventListenerOptions): void;
    } | null;
  } | null;
}

export interface DragSelectLifecycleCallbacks {
  /** Return false to decline starting a drag-select on this pointerdown (e.g. clicked a gizmo or part). */
  canBegin?: (ev: DragSelectDomEventLike) => boolean;
  /** Snapshot current selection ids at drag start. */
  getSelectionSnapshot: () => Iterable<number>;
  /** Compute ordered candidate hit ids for the current marquee rect & modifiers. */
  hitTest: (rect: DragSelectRect, modifiers: DragSelectModifiers) => readonly number[];
  /** Called during drag when the preview selection or marquee rect updates. */
  onUpdate?: (state: DragSelectState, rect: DragSelectRect, action: DragSelectAction | null) => void;
  /** Called on pointerup when dragging exceeded threshold. */
  onCommit?: (action: DragSelectAction, rect: DragSelectRect) => void;
  /** Called when drag-select is aborted via Escape, pointercancel, lostpointercapture, blur, or visibilitychange. */
  onCancel?: (restoreSelection: number[], wasDragging: boolean) => void;
  /** Optional viewport rect provider to clamp marquee coordinates to canvas bounds. */
  getViewportRect?: () => DragSelectViewportRect | null;
  /** Cancel an active marquee if a secondary/middle mouse button is pressed (default true). */
  cancelOnSecondaryButton?: boolean;
  thresholdPx?: number;
  extendBehavior?: DragSelectExtendBehavior;
}

export interface DragSelectLifecycleHandle {
  getState(): DragSelectState;
  cancel(): void;
  dispose(): void;
}

/**
 * Attaches an ownerDocument-safe marquee drag-select lifecycle controller to a viewport element.
 * Guarantees stuck-marquee cleanup on pointercancel, lostpointercapture, window blur,
 * document visibilitychange, Escape key, contextmenu, secondary-button interrupt, and
 * released primary button. Never accesses global `window` or `document`.
 */
export function attachDragSelectLifecycle(
  target: DragSelectEventTargetLike,
  callbacks: DragSelectLifecycleCallbacks,
): DragSelectLifecycleHandle {
  const doc = target.ownerDocument ?? null;
  const win = doc?.defaultView ?? null;
  const thresholdPx = callbacks.thresholdPx ?? DRAG_SELECT_THRESHOLD_PX;
  const extendBehavior = callbacks.extendBehavior ?? 'toggle';
  const cancelOnSecondaryButton = callbacks.cancelOnSecondaryButton !== false;

  let state: DragSelectState = createDragSelectState();
  let activePointerId: number | null = null;
  let disposed = false;

  const releaseCapture = () => {
    if (activePointerId !== null) {
      const pid = activePointerId;
      activePointerId = null;
      try {
        target.releasePointerCapture?.(pid);
      } catch {
        // Ignore NotFoundError if capture was already implicitly released.
      }
    }
  };

  const readMods = (ev: DragSelectDomEventLike): DragSelectModifiers => ({
    ctrlKey: Boolean(ev?.ctrlKey),
    metaKey: Boolean(ev?.metaKey),
    shiftKey: Boolean(ev?.shiftKey),
    altKey: Boolean(ev?.altKey),
  });

  const getClampedRect = (s: DragSelectState): DragSelectRect => {
    const raw = normalizeDragRect(s.start, s.current);
    const vp = callbacks.getViewportRect?.();
    return vp ? clampDragRectToViewport(raw, vp) : raw;
  };

  const cancelActive = () => {
    if (!state.active) {
      releaseCapture();
      return;
    }
    const res = cancelDragSelect(state);
    state = res.state;
    releaseCapture();
    callbacks.onCancel?.(res.restoreSelection, res.wasDragging);
  };

  const evaluateDrag = (nextState: DragSelectState, forceAction: boolean): DragSelectAction | null => {
    const rect = getClampedRect(nextState);
    const hits = callbacks.hitTest(rect, nextState.modifiers);
    const upd = updateInsertionOrder(nextState, hits);
    state = upd.state;
    if (upd.changed || forceAction) {
      return resolveDragSelectAction(
        state.selectionBeforeDrag,
        upd.orderedIds,
        state.modifiers,
        extendBehavior,
      );
    }
    return null;
  };

  const onPointerDown: DragSelectEventListenerLike = (ev) => {
    if (disposed) return;
    if (state.active) {
      const isSecondaryButton = typeof ev?.button === 'number' && ev.button !== 0;
      const isSecondPointer =
        activePointerId !== null && typeof ev?.pointerId === 'number' && ev.pointerId !== activePointerId;
      if (cancelOnSecondaryButton && (isSecondaryButton || isSecondPointer)) {
        cancelActive();
      }
      return;
    }
    if (typeof ev?.button === 'number' && ev.button !== 0) return;
    if (ev?.isPrimary === false) return;
    if (callbacks.canBegin && !callbacks.canBegin(ev)) return;
    const mods = readMods(ev);
    state = beginDragSelect(ev?.clientX ?? 0, ev?.clientY ?? 0, mods, callbacks.getSelectionSnapshot());
    if (typeof ev?.pointerId === 'number') {
      activePointerId = ev.pointerId;
      try {
        target.setPointerCapture?.(ev.pointerId);
      } catch {
        // Synthetic or detached elements may reject pointer capture.
      }
    }
  };

  const onPointerMove: DragSelectEventListenerLike = (ev) => {
    if (disposed || !state.active) return;
    if (activePointerId !== null && typeof ev?.pointerId === 'number' && ev.pointerId !== activePointerId) {
      return;
    }
    // Primary button released outside viewport without firing pointerup on target.
    if (typeof ev?.buttons === 'number' && (ev.buttons & 1) === 0) {
      cancelActive();
      return;
    }
    const prevMods = state.modifiers;
    const wasDragging = state.dragging;
    const nextState = updateDragSelect(state, ev?.clientX ?? state.current.x, ev?.clientY ?? state.current.y, readMods(ev), thresholdPx);
    state = nextState;
    if (!state.dragging) return;
    const modsChanged = !areDragModifiersEqual(prevMods, state.modifiers);
    const action = evaluateDrag(state, !wasDragging || modsChanged);
    callbacks.onUpdate?.(state, getClampedRect(state), action);
  };

  const onPointerUp: DragSelectEventListenerLike = (ev) => {
    if (disposed || !state.active) return;
    if (typeof ev?.button === 'number' && ev.button !== 0) return;
    if (activePointerId !== null && typeof ev?.pointerId === 'number' && ev.pointerId !== activePointerId) {
      return;
    }
    const finalState = updateDragSelect(state, ev?.clientX ?? state.current.x, ev?.clientY ?? state.current.y, readMods(ev), thresholdPx);
    state = finalState;
    if (state.dragging) {
      const rect = getClampedRect(state);
      let action: DragSelectAction | null = null;
      try {
        action = evaluateDrag(state, true);
      } finally {
        state = endDragSelect(state);
        releaseCapture();
      }
      if (action) callbacks.onCommit?.(action, rect);
      return;
    }
    state = endDragSelect(state);
    releaseCapture();
  };

  const onPointerCancel: DragSelectEventListenerLike = (ev) => {
    if (disposed || !state.active) return;
    if (activePointerId !== null && typeof ev?.pointerId === 'number' && ev.pointerId !== activePointerId) {
      return;
    }
    cancelActive();
  };

  const onLostPointerCapture: DragSelectEventListenerLike = (ev) => {
    if (disposed || !state.active) return;
    if (activePointerId !== null && typeof ev?.pointerId === 'number' && ev.pointerId !== activePointerId) {
      return;
    }
    cancelActive();
  };

  const onBlur: DragSelectEventListenerLike = () => {
    if (!disposed && state.active) cancelActive();
  };

  const onVisibilityChange: DragSelectEventListenerLike = () => {
    if (!disposed && state.active && doc?.hidden) cancelActive();
  };

  const onContextMenu: DragSelectEventListenerLike = () => {
    if (!disposed && state.active) cancelActive();
  };

  const onKeyChange: DragSelectEventListenerLike = (ev) => {
    if (disposed || !state.active) return;
    if (ev?.isComposing || ev?.keyCode === 229) return;
    if (ev?.type === 'keydown' && ev?.key === 'Escape') {
      ev?.preventDefault?.();
      cancelActive();
      return;
    }
    const nextMods = readMods(ev);
    if (!areDragModifiersEqual(state.modifiers, nextMods)) {
      state = { ...state, modifiers: nextMods };
      if (state.dragging) {
        const action = evaluateDrag(state, true);
        callbacks.onUpdate?.(state, getClampedRect(state), action);
      }
    }
  };

  target.addEventListener('pointerdown', onPointerDown);
  target.addEventListener('pointermove', onPointerMove);
  target.addEventListener('pointerup', onPointerUp);
  target.addEventListener('pointercancel', onPointerCancel);
  target.addEventListener('lostpointercapture', onLostPointerCapture);
  target.addEventListener('contextmenu', onContextMenu);
  win?.addEventListener('blur', onBlur);
  win?.addEventListener('pagehide', onBlur);
  win?.addEventListener('resize', onBlur);
  win?.addEventListener('keydown', onKeyChange);
  win?.addEventListener('keyup', onKeyChange);
  doc?.addEventListener('visibilitychange', onVisibilityChange);

  return {
    getState: () => state,
    cancel: cancelActive,
    dispose: () => {
      if (disposed) return;
      if (state.active) cancelActive();
      disposed = true;
      target.removeEventListener('pointerdown', onPointerDown);
      target.removeEventListener('pointermove', onPointerMove);
      target.removeEventListener('pointerup', onPointerUp);
      target.removeEventListener('pointercancel', onPointerCancel);
      target.removeEventListener('lostpointercapture', onLostPointerCapture);
      target.removeEventListener('contextmenu', onContextMenu);
      win?.removeEventListener('blur', onBlur);
      win?.removeEventListener('pagehide', onBlur);
      win?.removeEventListener('resize', onBlur);
      win?.removeEventListener('keydown', onKeyChange);
      win?.removeEventListener('keyup', onKeyChange);
      doc?.removeEventListener('visibilitychange', onVisibilityChange);
    },
  };
}

export interface DragSelectOverlayElementLike {
  style?: {
    position: string;
    left: string;
    top: string;
    width: string;
    height: string;
    boxSizing: string;
    border: string;
    borderColor: string;
    backgroundColor: string;
    pointerEvents: string;
    zIndex: string;
    display: string;
  };
  setAttribute?(name: string, value: string): void;
  remove?(): void;
}

export interface DragSelectOverlayContainerLike {
  ownerDocument?: {
    createElement(tag: string): DragSelectOverlayElementLike;
  } | null;
  appendChild(child: DragSelectOverlayElementLike): unknown;
}

export interface DragSelectOverlayHandle {
  element: DragSelectOverlayElementLike;
  update(state: DragSelectState, viewport?: DragSelectViewportRect): void;
  hide(): void;
  dispose(): void;
}

/**
 * Mounts an ownerDocument-safe Studio 0.751 marquee overlay `<div>` inside `container`
 * (1px solid #B3B3B3 classic or #808080 next-gen border, transparent fill, pointer-events: none).
 * Safe for popout windows / iframes; never accesses global `document`.
 */
export function mountMarqueeOverlayElement(
  container: DragSelectOverlayContainerLike,
  options?: {
    theme?: 'classic' | 'nextgen';
    zIndex?: number;
    position?: 'fixed' | 'absolute';
  },
): DragSelectOverlayHandle | null {
  const doc = container.ownerDocument;
  if (!doc) return null;
  const el = doc.createElement('div');
  const theme = options?.theme ?? 'nextgen';
  const pos = options?.position ?? 'fixed';
  const zIndex = options?.zIndex ?? 9999;
  const borderColor = theme === 'nextgen' ? STUDIO_MARQUEE_BORDER_NEXTGEN_HEX : STUDIO_MARQUEE_BORDER_HEX;

  el.setAttribute?.('data-studio-marquee', '1');
  el.setAttribute?.('aria-hidden', 'true');
  const s = el.style;
  if (s) {
    s.position = pos;
    s.left = '0px';
    s.top = '0px';
    s.width = '0px';
    s.height = '0px';
    s.boxSizing = 'border-box';
    s.border = `1px solid ${borderColor}`;
    s.backgroundColor = 'transparent';
    s.pointerEvents = 'none';
    s.zIndex = String(zIndex);
    s.display = 'none';
  }
  container.appendChild(el);

  let disposed = false;
  const hide = () => {
    if (el.style) el.style.display = 'none';
  };
  return {
    element: el,
    update(state: DragSelectState, viewport?: DragSelectViewportRect) {
      if (disposed || !el.style) return;
      const ov = computeMarqueeOverlayStyle(state, { viewport, theme });
      if (!ov.visible) {
        el.style.display = 'none';
        return;
      }
      el.style.display = 'block';
      const offsetX = pos === 'absolute' && viewport ? Math.round(viewport.left) : 0;
      const offsetY = pos === 'absolute' && viewport ? Math.round(viewport.top) : 0;
      el.style.left = `${ov.left - offsetX}px`;
      el.style.top = `${ov.top - offsetY}px`;
      el.style.width = `${ov.width}px`;
      el.style.height = `${ov.height}px`;
      el.style.borderColor = ov.borderColor;
    },
    hide,
    dispose() {
      if (disposed) return;
      disposed = true;
      hide();
      el.remove?.();
    },
  };
}

export interface DragSelectionDiff {
  changed: boolean;
  added: number[];
  removed: number[];
}

/**
 * Computes incremental selection changes between two drag-select preview states
 * so SelectionBox/Highlight adornments only update newly entered or exited ids.
 */
export function diffDragSelection(
  prevIds: Iterable<number>,
  nextIds: Iterable<number>,
): DragSelectionDiff {
  const prevSet = new Set<number>(prevIds);
  const nextSet = new Set<number>(nextIds);
  const added: number[] = [];
  const removed: number[] = [];
  for (const id of nextSet) {
    if (!prevSet.has(id)) added.push(id);
  }
  for (const id of prevSet) {
    if (!nextSet.has(id)) removed.push(id);
  }
  return {
    changed: added.length > 0 || removed.length > 0,
    added,
    removed,
  };
}

/**
 * Prunes deleted instance ids from an active drag-select state (e.g. when TeamCreate
 * or a plugin script destroys a part mid-drag) without disturbing insertion order.
 */
export function pruneDragSelectState(
  state: DragSelectState,
  validIds: ReadonlySet<number>,
): DragSelectState {
  if (!state.active) return state;
  let changed = false;
  const nextBefore: number[] = [];
  for (let i = 0; i < state.selectionBeforeDrag.length; i++) {
    const id = state.selectionBeforeDrag[i];
    if (validIds.has(id)) nextBefore.push(id);
    else changed = true;
  }
  const nextInBox: number[] = [];
  for (let i = 0; i < state.inBoxIds.length; i++) {
    const id = state.inBoxIds[i];
    if (validIds.has(id)) nextInBox.push(id);
    else changed = true;
  }
  if (!changed) return state;
  const nextOrder: Record<number, number> = {};
  for (let i = 0; i < nextInBox.length; i++) {
    const id = nextInBox[i];
    if (Object.prototype.hasOwnProperty.call(state.insertionOrder, id)) {
      nextOrder[id] = state.insertionOrder[id];
    }
  }
  return {
    ...state,
    selectionBeforeDrag: nextBefore,
    inBoxIds: nextInBox,
    insertionOrder: nextOrder,
  };
}

/**
 * Returns directional marquee hit mode: left-to-right drag -> 'contains' (window select),
 * right-to-left drag -> 'intersects' (crossing select).
 */
export function getDirectionalHitMode(
  start: DragSelectPoint,
  current: DragSelectPoint,
): 'contains' | 'intersects' {
  return finiteOr(current.x, 0) < finiteOr(start.x, 0) ? 'intersects' : 'contains';
}

export interface DragSelectScreenCache {
  /** Number of unlocked, on-screen candidates retained in the cache. */
  readonly visibleCount: number;
  readonly mode: ScreenBoundsHitMode;
  /** Sub-millisecond 2D query against cached screen-space projections. */
  query(rect: DragSelectRect): number[];
}

/**
 * Pre-projects all unlocked, visible scene candidates once at marquee drag start
 * (while the camera is stationary) into compact flat typed arrays so every subsequent
 * `pointermove` query runs in sub-millisecond time even on 50,000+ part scenes.
 */
export function createDragSelectScreenCache(
  candidates: readonly DragSelectCandidate[],
  viewProj: ArrayLike<number>,
  viewport: DragSelectViewportRect,
  options?: { mode?: ScreenBoundsHitMode },
): DragSelectScreenCache {
  const mode: ScreenBoundsHitMode = options?.mode ?? 'center';
  if (
    candidates.length === 0 ||
    viewProj.length < 16 ||
    viewport.width <= 0 ||
    viewport.height <= 0
  ) {
    return { visibleCount: 0, mode, query: () => [] };
  }

  const m0 = viewProj[0], m1 = viewProj[1], m2 = viewProj[2], m3 = viewProj[3];
  const m4 = viewProj[4], m5 = viewProj[5], m6 = viewProj[6], m7 = viewProj[7];
  const m8 = viewProj[8], m9 = viewProj[9], m10 = viewProj[10], m11 = viewProj[11];
  const m12 = viewProj[12], m13 = viewProj[13], m14 = viewProj[14], m15 = viewProj[15];
  const vLeft = viewport.left;
  const vTop = viewport.top;
  const vRight = vLeft + viewport.width;
  const vBottom = vTop + viewport.height;
  const vWidth = viewport.width;
  const vHeight = viewport.height;
  const viewPlanes = mode !== 'center' ? extractViewFrustumPlanesFromMatrix(viewProj) : [];

  const ids: number[] = [];
  const minXs: number[] = [];
  const minYs: number[] = [];
  const maxXs: number[] = [];
  const maxYs: number[] = [];
  const boxScratch: WorldBoxInput = { x: 0, y: 0, z: 0, sx: 0, sy: 0, sz: 0 };

  for (let i = 0; i < candidates.length; i++) {
    const c = candidates[i];
    if (c.locked) continue;
    const p = c.center;
    if (mode === 'center' || !c.size) {
      const cx = m0 * p.x + m4 * p.y + m8 * p.z + m12;
      const cy = m1 * p.x + m5 * p.y + m9 * p.z + m13;
      const cz = m2 * p.x + m6 * p.y + m10 * p.z + m14;
      const cw = m3 * p.x + m7 * p.y + m11 * p.z + m15;
      if (!(cw > 1e-6) || cz < -cw || cz > cw) continue;
      const sx = vLeft + ((cx / cw) * 0.5 + 0.5) * vWidth;
      const sy = vTop + (0.5 - (cy / cw) * 0.5) * vHeight;
      if (sx < vLeft || sx > vRight || sy < vTop || sy > vBottom) continue;
      ids.push(c.id);
      minXs.push(sx);
      minYs.push(sy);
      if (mode !== 'center') {
        maxXs.push(sx);
        maxYs.push(sy);
      }
      continue;
    }

    if (viewPlanes.length === 6) {
      const r = 0.5 * Math.hypot(finiteOr(c.size.x, 0), finiteOr(c.size.y, 0), finiteOr(c.size.z, 0));
      if (isSphereOutsideViewFrustum(p.x, p.y, p.z, r, viewPlanes)) continue;
    }

    boxScratch.x = p.x;
    boxScratch.y = p.y;
    boxScratch.z = p.z;
    boxScratch.sx = c.size.x;
    boxScratch.sy = c.size.y;
    boxScratch.sz = c.size.z;
    boxScratch.rotation = c.rotation;
    const bounds = projectWorldBoxWithClipMatrixCore(
      boxScratch,
      viewProj,
      viewport,
      mode !== 'contains',
      mode === 'contains',
    );
    if (!bounds) continue;
    ids.push(c.id);
    minXs.push(bounds.minX);
    minYs.push(bounds.minY);
    maxXs.push(bounds.maxX);
    maxYs.push(bounds.maxY);
  }

  const count = ids.length;
  const idArr = Float64Array.from(ids);
  const minXArr = Float64Array.from(minXs);
  const minYArr = Float64Array.from(minYs);
  const maxXArr = mode === 'center' ? minXArr : Float64Array.from(maxXs);
  const maxYArr = mode === 'center' ? minYArr : Float64Array.from(maxYs);

  return {
    visibleCount: count,
    mode,
    query(rect: DragSelectRect): number[] {
      if (count === 0 || rect.width <= 0 || rect.height <= 0) return [];
      const rLeft = rect.left;
      const rRight = rect.right;
      const rTop = rect.top;
      const rBottom = rect.bottom;
      const hits: number[] = [];
      if (mode === 'center') {
        for (let i = 0; i < count; i++) {
          const x = minXArr[i];
          const y = minYArr[i];
          if (x >= rLeft && x <= rRight && y >= rTop && y <= rBottom) {
            hits.push(idArr[i]);
          }
        }
      } else if (mode === 'contains') {
        for (let i = 0; i < count; i++) {
          if (
            minXArr[i] >= rLeft &&
            maxXArr[i] <= rRight &&
            minYArr[i] >= rTop &&
            maxYArr[i] <= rBottom
          ) {
            hits.push(idArr[i]);
          }
        }
      } else {
        for (let i = 0; i < count; i++) {
          if (
            maxXArr[i] >= rLeft &&
            minXArr[i] <= rRight &&
            maxYArr[i] >= rTop &&
            minYArr[i] <= rBottom
          ) {
            hits.push(idArr[i]);
          }
        }
      }
      return hits;
    },
  };
}
