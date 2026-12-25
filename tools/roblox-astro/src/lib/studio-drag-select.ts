// Pure, browser-safe drag-select (rubber band / marquee) logic for Roblox Studio 0.578.
// Derived from real Studio DraggerFramework source:
// - DragFramework/Utility/DragSelector.luau (threshold, frustum planes, center test, insertion order)
// - DragFramework/Utility/Colors.luau (classic #B3B3B3 / next-gen #808080 border gray)
// - DragFramework/Components/DragSelectionView.luau (1px solid border, transparent fill)
// - DragFramework/Utility/SelectionHelper.luau (XOR symmetric difference when extending)
// - DraggerContext_PluginImpl.luau (shouldExtendSelection = ctrl/cmd/shift)
// Side-effect free at import time; no DOM, WebGL, or Node dependencies.

export interface DragSelectPoint {
  x: number;
  y: number;
}

export interface DragSelectModifiers {
  ctrlKey: boolean;
  metaKey: boolean;
  shiftKey: boolean;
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

export type DragSelectMode = 'replace' | 'toggle';

export interface DragSelectAction {
  mode: DragSelectMode;
  extend: boolean;
  hitIds: number[];
  resultIds: number[];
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

function dot3(a: DragSelectVec3, b: DragSelectVec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

function approxEq3(a: DragSelectVec3, b: DragSelectVec3, eps = 1e-4): boolean {
  return (
    Math.abs(a.x - b.x) <= eps &&
    Math.abs(a.y - b.y) <= eps &&
    Math.abs(a.z - b.z) <= eps
  );
}

export function normalizeModifiers(mods?: Partial<DragSelectModifiers>): DragSelectModifiers {
  return {
    ctrlKey: Boolean(mods?.ctrlKey),
    metaKey: Boolean(mods?.metaKey),
    shiftKey: Boolean(mods?.shiftKey),
  };
}

/**
 * Matches DraggerContext_PluginImpl.luau:655-667:
 * shouldExtendSelection = isCtrlKeyDown() or isShiftKeyDown() (Cmd maps to Ctrl on macOS).
 */
export function shouldExtendSelection(modifiers: DragSelectModifiers): boolean {
  return Boolean(modifiers.ctrlKey || modifiers.metaKey || modifiers.shiftKey);
}

export function getDragSelectMode(modifiers: DragSelectModifiers): DragSelectMode {
  return shouldExtendSelection(modifiers) ? 'toggle' : 'replace';
}

export function createDragSelectState(): DragSelectState {
  return {
    active: false,
    dragging: false,
    start: { x: 0, y: 0 },
    current: { x: 0, y: 0 },
    modifiers: { ctrlKey: false, metaKey: false, shiftKey: false },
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
  return {
    active: true,
    dragging: false,
    start: { x, y },
    current: { x, y },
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
  const dist = Math.hypot(x - state.start.x, y - state.start.y);
  // DragSelector.luau:227-232: begins once displacement magnitude >= 3.
  const dragging = state.dragging || dist >= thresholdPx;
  const nextMods = modifiers ? normalizeModifiers(modifiers) : state.modifiers;
  return {
    ...state,
    active: true,
    dragging,
    current: { x, y },
    modifiers: nextMods,
  };
}

export function endDragSelect(state: DragSelectState): DragSelectState {
  if (!state.active) return state;
  return createDragSelectState();
}

export function normalizeDragRect(start: DragSelectPoint, current: DragSelectPoint): DragSelectRect {
  const left = Math.min(start.x, current.x);
  const right = Math.max(start.x, current.x);
  const top = Math.min(start.y, current.y);
  const bottom = Math.max(start.y, current.y);
  const width = right - left;
  const height = bottom - top;
  return { x: left, y: top, width, height, left, top, right, bottom };
}

/**
 * Builds the 4 inward-facing frustum planes from the marquee rect corner rays.
 * Source: DraggerFramework/Utility/DragSelector.luau:60-169.
 * TL = (minX, minY), TR = (maxX, minY), BR = (maxX, maxY), BL = (minX, maxY).
 */
export function buildMarqueeFrustumPlanes(
  rect: DragSelectRect,
  viewportPointToRay: (x: number, y: number) => DragSelectRay,
): [FrustumPlane, FrustumPlane, FrustumPlane, FrustumPlane] {
  const tl = viewportPointToRay(rect.left, rect.top);
  const tr = viewportPointToRay(rect.right, rect.top);
  const br = viewportPointToRay(rect.right, rect.bottom);
  const bl = viewportPointToRay(rect.left, rect.bottom);

  if (approxEq3(tr.dir, tl.dir)) {
    // Orthographic camera (inward normals matching DragSelector.luau:91-135 convention,
    // verified right-handed so (center - origin) . normal >= 0 inside the box).
    return [
      { origin: tl.origin, normal: cross3(tr.dir, sub3(tr.origin, tl.origin)) },
      { origin: tr.origin, normal: cross3(br.dir, sub3(br.origin, tr.origin)) },
      { origin: br.origin, normal: cross3(bl.dir, sub3(bl.origin, br.origin)) },
      { origin: bl.origin, normal: cross3(tl.dir, sub3(tl.origin, bl.origin)) },
    ];
  }

  // Perspective camera (DragSelector.luau:136-168)
  return [
    { origin: tl.origin, normal: cross3(tl.dir, tr.dir) },
    { origin: tr.origin, normal: cross3(tr.dir, br.dir) },
    { origin: br.origin, normal: cross3(br.dir, bl.dir) },
    { origin: bl.origin, normal: cross3(bl.dir, tl.dir) },
  ];
}

/**
 * Returns true iff the candidate center point lies on or inside all 4 inward-facing
 * frustum planes: (center - plane.origin) . plane.normal >= 0.
 * Source: DraggerFramework/Utility/DragSelector.luau:242-265.
 */
export function isPointInFrustumPlanes(
  point: DragSelectVec3,
  planes: readonly FrustumPlane[],
): boolean {
  for (let i = 0; i < planes.length; i++) {
    const plane = planes[i];
    if (dot3(sub3(point, plane.origin), plane.normal) < 0) {
      return false;
    }
  }
  return true;
}

/**
 * Center-point frustum hit test matching DraggerFramework/Utility/DragSelector.luau:242-265.
 */
export function hitTestDragSelectFrustum(
  candidates: readonly DragSelectCandidate[],
  planes: readonly FrustumPlane[],
): number[] {
  const hits: number[] = [];
  for (let i = 0; i < candidates.length; i++) {
    const c = candidates[i];
    if (isPointInFrustumPlanes(c.center, planes)) {
      hits.push(c.id);
    }
  }
  return hits;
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
  const prevSet = new Set<number>(state.inBoxIds);
  const nextSet = new Set<number>();
  const nextOrder: Record<number, number> = { ...state.insertionOrder };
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

  const orderedIds = Array.from(nextSet).sort((a, b) => (nextOrder[a] ?? 0) - (nextOrder[b] ?? 0));
  return {
    state: {
      ...state,
      insertionOrder: nextOrder,
      insertionOrderNext: nextSeq,
      inBoxIds: orderedIds,
    },
    changed,
    orderedIds,
  };
}

/**
 * Computes the resulting selection for a drag-select update/commit.
 * Source: DragSelector.luau:211-221 & SelectionHelper.luau:150-200.
 * - Plain drag: replace selection with the in-box set (in insertion order).
 * - Extending (Ctrl/Cmd/Shift): XOR symmetric difference against selectionBeforeDrag.
 */
export function resolveDragSelectAction(
  selectionBeforeDrag: Iterable<number>,
  hitIds: readonly number[],
  modifiers: DragSelectModifiers,
): DragSelectAction {
  const extend = shouldExtendSelection(modifiers);
  const uniqueHits: number[] = [];
  const hitSet = new Set<number>();
  for (let i = 0; i < hitIds.length; i++) {
    const id = hitIds[i];
    if (!hitSet.has(id)) {
      hitSet.add(id);
      uniqueHits.push(id);
    }
  }

  if (!extend) {
    return {
      mode: 'replace',
      extend: false,
      hitIds: uniqueHits,
      resultIds: uniqueHits,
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

function rotateLocalByEuler(v: DragSelectVec3, rx: number, ry: number, rz: number): DragSelectVec3 {
  const cx = Math.cos(rx);
  const sinx = Math.sin(rx);
  const cy = Math.cos(ry);
  const siny = Math.sin(ry);
  const cz = Math.cos(rz);
  const sinz = Math.sin(rz);
  const r00 = cy * cz;
  const r01 = cz * siny * sinx - sinz * cx;
  const r02 = cz * siny * cx + sinz * sinx;
  const r10 = cy * sinz;
  const r11 = sinz * siny * sinx + cz * cx;
  const r12 = sinz * siny * cx - cz * sinx;
  const r20 = -siny;
  const r21 = cy * sinx;
  const r22 = cy * cx;
  return {
    x: r00 * v.x + r01 * v.y + r02 * v.z,
    y: r10 * v.x + r11 * v.y + r12 * v.z,
    z: r20 * v.x + r21 * v.y + r22 * v.z,
  };
}

/** Computes the combined world-space AABB enclosing one or more oriented boxes. */
export function computeCombinedWorldBounds(boxes: readonly WorldBoxInput[]): CombinedWorldBounds | null {
  if (boxes.length === 0) return null;
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (const b of boxes) {
    const hx = b.sx * 0.5;
    const hy = b.sy * 0.5;
    const hz = b.sz * 0.5;
    const rot = b.rotation;
    const hasRot = Boolean(rot && (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0));
    if (!hasRot) {
      if (b.x - hx < minX) minX = b.x - hx;
      if (b.y - hy < minY) minY = b.y - hy;
      if (b.z - hz < minZ) minZ = b.z - hz;
      if (b.x + hx > maxX) maxX = b.x + hx;
      if (b.y + hy > maxY) maxY = b.y + hy;
      if (b.z + hz > maxZ) maxZ = b.z + hz;
      continue;
    }
    for (let ix = -1; ix <= 1; ix += 2) {
      for (let iy = -1; iy <= 1; iy += 2) {
        for (let iz = -1; iz <= 1; iz += 2) {
          const off = rotateLocalByEuler({ x: ix * hx, y: iy * hy, z: iz * hz }, rot![0], rot![1], rot![2]);
          const wx = b.x + off.x;
          const wy = b.y + off.y;
          const wz = b.z + off.z;
          if (wx < minX) minX = wx;
          if (wy < minY) minY = wy;
          if (wz < minZ) minZ = wz;
          if (wx > maxX) maxX = wx;
          if (wy > maxY) maxY = wy;
          if (wz > maxZ) maxZ = wz;
        }
      }
    }
  }

  return {
    center: { x: (minX + maxX) * 0.5, y: (minY + maxY) * 0.5, z: (minZ + maxZ) * 0.5 },
    size: { x: maxX - minX, y: maxY - minY, z: maxZ - minZ },
    min: { x: minX, y: minY, z: minZ },
    max: { x: maxX, y: maxY, z: maxZ },
  };
}
