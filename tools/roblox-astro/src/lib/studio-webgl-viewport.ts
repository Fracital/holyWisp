// Hardware-accelerated WebGL2 3D viewport engine for Roblox Studio 0.578 (/studio).
// Uses authentic Roblox textures decoded from RobloxStudio.app:
// - /studio-textures/studs.png (from studs.dds, 2x2 stud tile -> worldPos.xz * 0.5 = 1-stud spacing)
// - /studio-textures/sky512_{rt,lf,up,dn,ft,bk}.jpg (from PlatformContent/pc/textures/sky/sky512_*.tex)
// - Exact DraggerFramework constants from SelectDragger.rbxm (Colors/Move/Scale/RotateHandleView.luau)

import { VIEWPORT_RIGHT_CLICK_MENU } from './studio-context-menus';
import {
  type StudioTerrainEngine,
  type TerrainBrushShape,
  type TerrainBrushTool,
} from './studio-terrain-engine';
import {
  STUDIO_MARQUEE_BORDER_RGB,
  beginDragSelect,
  buildMarqueeFrustumPlanes,
  computeCombinedWorldBounds,
  createDragSelectState,
  endDragSelect,
  hitTestDragSelectFrustum,
  normalizeDragRect,
  resolveDragSelectAction,
  updateDragSelect,
  updateInsertionOrder,
  type DragSelectCandidate,
  type DragSelectModifiers,
  type DragSelectState,
} from './studio-drag-select';
import {
  buildAtmosphereUniformSnippet,
  buildCloudsUniformSnippet,
  resolveStudioLightingFx,
  type ResolvedLightingFxState,
  type StudioLightingOverrides,
} from './studio-lighting-fx';

export interface GlStudioPart {
  id: number;
  parentId?: number;
  name: string;
  className: string;
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
  rx?: number;
  ry?: number;
  rz?: number;
  r: number;
  g: number;
  b: number;
  material?: string;
  materialVariant?: string;
  topSurface?: string;
  bottomSurface?: string;
  transparency?: number;
  reflectance?: number;
  castShadow?: boolean;
  shape?: string;
  locked?: boolean;
  anchored?: boolean;
  canCollide?: boolean;
  primaryPartId?: number;
}

export interface GlStudioExplorerItem {
  id: number;
  parentId?: number;
  name?: string;
  className?: string;
  primaryPartId?: number;
  part0Id?: number;
  part1Id?: number;
  Part0?: number;
  Part1?: number;
  c0?: [number, number, number];
  c1?: [number, number, number];
  enabled?: boolean;
}

export interface StudioSceneLight {
  kind: 'PointLight' | 'SpotLight' | 'SurfaceLight';
  x: number;
  y: number;
  z: number;
  dx?: number;
  dy?: number;
  dz?: number;
  r: number;
  g: number;
  b: number;
  brightness: number;
  range: number;
  angleDeg?: number;
  enabled?: boolean;
}

export type StudioConstraintKind =
  | 'Weld'
  | 'WeldConstraint'
  | 'Motor6D'
  | 'Snap'
  | 'Attachment'
  | 'HingeConstraint'
  | 'BallSocketConstraint'
  | 'SpringConstraint'
  | 'RopeConstraint'
  | 'RodConstraint'
  | 'PrismaticConstraint'
  | 'AlignPosition'
  | 'AlignOrientation'
  | 'Constraint';

export interface StudioConstraintLink {
  id?: number;
  kind: StudioConstraintKind | string;
  part0Id: number;
  part1Id?: number;
  c0?: [number, number, number];
  c1?: [number, number, number];
  enabled?: boolean;
}

export interface GlStudioState {
  screen: number;
  theme?: string;
  selectedId: number;
  gizmoTool?: number;
  camera?: { x?: number; y?: number; z?: number; yaw?: number; pitch?: number; fovY?: number };
  parts?: GlStudioPart[];
  explorer?: GlStudioExplorerItem[];
  lightingOverrides?: StudioLightingOverrides;
  lights?: StudioSceneLight[];
  constraints?: StudioConstraintLink[];
}

export interface GlViewportCallbacks {
  onSelect: (id: number, mods?: { ctrlKey?: boolean; shiftKey?: boolean }) => void;
  onMovePart: (id: number, x: number, y: number, z: number) => void;
  onScalePart: (id: number, sx: number, sy: number, sz: number, x: number, y: number, z: number) => void;
  onRotatePart?: (id: number, rx: number, ry: number, rz: number) => void;
  onBatchTransform?: (
    ops: Array<{
      id: number;
      x?: number;
      y?: number;
      z?: number;
      sx?: number;
      sy?: number;
      sz?: number;
      rx?: number;
      ry?: number;
      rz?: number;
    }>,
  ) => void;
  onToggleLock?: (id: number) => void;
  onPivotChange?: (id: number, px: number, py: number, pz: number) => void;
  onMarqueeSelect?: (partIds: number[], additive: boolean) => void;
  onLocalSpaceChange?: (localSpace: boolean) => void;
  onContextMenu?: (evt: {
    x: number;
    y: number;
    hitId: number | null;
    items: typeof VIEWPORT_RIGHT_CLICK_MENU;
  }) => void;
}

export interface GlCameraState {
  x: number;
  y: number;
  z: number;
  yaw: number;
  pitch: number;
}

export interface StudioPartMeshSpec {
  meshUrl: string;
  textureUrl?: string;
  scale?: [number, number, number];
  fitToPartSize?: boolean;
  blendOverBaseColor?: boolean;
  hideUntilLoaded?: boolean;
}

export interface StudioSkyboxFacesSpec {
  bk?: string;
  dn?: string;
  ft?: string;
  lf?: string;
  rt?: string;
  up?: string;
}

export type StudioDecalFace = 'Front' | 'Back' | 'Left' | 'Right' | 'Top' | 'Bottom';

export interface StudioPartDecalSpec {
  face: StudioDecalFace;
  textureUrl: string;
  transparency?: number;
  studsPerTileU?: number;
  studsPerTileV?: number;
  offsetStudsU?: number;
  offsetStudsV?: number;
  isTexture?: boolean;
  // Normalized [u0, v0, uW, vH] sub-rect in 0..1 texture coordinates (top-left origin for PNG).
  uvRect?: [number, number, number, number];
}

export interface StudioHoveredFaceTarget {
  partId: number;
  nx: number;
  ny: number;
  nz: number;
}

export interface StudioLuauAdornment {
  kind: 'box' | 'cylinder' | 'cone' | 'sphere' | 'selection_box' | 'pivot_ring';
  x: number; y: number; z: number;
  sx?: number; sy?: number; sz?: number;
  rx?: number; ry?: number; rz?: number;
  r?: number; g?: number; b?: number;
  alpha?: number;
  alwaysOnTop?: boolean;
}

export type ViewSelectorFace = 'front' | 'back' | 'left' | 'right' | 'top' | 'bottom';

export interface ViewportRenderOptions {
  wireframe?: boolean;
  showGrid?: boolean;
  gridSize?: number;
  boundingBoxes?: boolean;
  selectionStyle?: 'outline' | 'box' | 'both';
  showWelds?: boolean;
  showViewSelector?: boolean;
  snapMoveEnabled?: boolean;
  snapMoveStep?: number;
  snapRotateEnabled?: boolean;
  snapRotateStep?: number;
  collisionsEnabled?: boolean;
  localSpace?: boolean;
  pivotEditMode?: boolean;
  projection?: 'perspective' | 'orthographic';
  fovDeg?: number;
  lockedPartIds?: Set<number>;
  lockModeActive?: boolean;
}

export interface SurfaceHit {
  x: number;
  y: number;
  z: number;
  nx: number;
  ny: number;
  nz: number;
  hitId: number;
}

export interface TerrainBrushState {
  active: boolean;
  tool: TerrainBrushTool;
  radius: number;
  strength: number;
  shape: TerrainBrushShape;
  material: string;
}

export interface StudioWebGLViewportHandle {
  render: (st: GlStudioState, selectedIds?: Set<number>) => void;
  pickPartsInScreenRect: (x1: number, y1: number, x2: number, y2: number) => number[];
  orbit: (dyaw: number, dpitch: number) => void;
  move: (fwd: number, right: number, up: number) => void;
  zoom: (delta: number) => void;
  focusPart: (p: GlStudioPart | null) => void;
  focusSelection: () => boolean;
  focusScene?: () => boolean;
  resetCamera: () => void;
  isAnimating: () => boolean;
  markDirty: () => void;
  raycastGround: (clientX: number, clientY: number) => { x: number; y: number; z: number };
  raycastSurface: (clientX: number, clientY: number, excludeIds?: Set<number>) => SurfaceHit;
  getCameraState: () => GlCameraState;
  setCameraState?: (partial: Partial<GlCameraState>) => void;
  getStats: () => { backend: 'webgl2' | 'unavailable'; drawCalls: number; partCount: number };
  setPartMesh: (partId: number, spec: StudioPartMeshSpec | null) => void;
  clearPartMeshes?: () => void;
  setCustomPartGeometry: (partId: number, vertices: Float32Array, normals: Float32Array) => void;
  setTerrainEngine: (engine: StudioTerrainEngine | null) => void;
  setTerrainBrush: (brush: TerrainBrushState | null) => void;
  setSkyboxFaces: (faces: StudioSkyboxFacesSpec | null) => void;
  setPartDecal: (partId: number, spec: StudioPartDecalSpec | null) => void;
  setPartDecals?: (partId: number, specs: StudioPartDecalSpec[]) => void;
  removePartDecal?: (partId: number, face: StudioDecalFace) => void;
  setHoveredFace: (target: StudioHoveredFaceTarget | null) => void;
  setLuauAdornments: (list: StudioLuauAdornment[]) => void;
  setSceneLights?: (lights: StudioSceneLight[]) => void;
  setConstraintLinks?: (links: StudioConstraintLink[]) => void;
  setPartPivotOffset?: (partId: number, offset: { x: number; y: number; z: number } | null) => void;
  getPartPivotOffset?: (partId: number) => { x: number; y: number; z: number } | null;
  setLightingOverrides?: (overrides: StudioLightingOverrides | null) => void;
  getLightingState?: () => ResolvedLightingFxState;
  hitTestViewSelector?: (clientX: number, clientY: number) => ViewSelectorFace | null;
  snapCameraToFace?: (face: ViewSelectorFace) => void;
  toggleLocalSpace?: () => boolean;
  setRenderOptions: (partial: Partial<ViewportRenderOptions>) => void;
  getRenderOptions: () => ViewportRenderOptions;
  captureScreenshot: () => string | null;
  destroy: () => void;
}

interface Vec3 {
  x: number;
  y: number;
  z: number;
}

interface MeshBuf {
  vao: WebGLVertexArrayObject;
  vbo?: WebGLBuffer;
  count: number;
  mode: number;
}

const DEFAULT_CAM: GlCameraState = { x: 0, y: 14, z: 24, yaw: 0, pitch: -0.46 };

// Fallback RGB for --st-viewport-outline: matches spec.themes.light.dialog.primaryButtonBackground (#00A2FF = [0.0, 0.635, 1.0]).
// Note: docs/studio-0578-ida-ui-spec.json carries no dedicated viewport selection token (themes.light.viewport only has background #AAAAAA).
const DEFAULT_VIEWPORT_OUTLINE_RGB: [number, number, number] = [0.0, 0.635, 1.0];

// Studio 0.578 camera feel & RotateHandleView scale constants
const ORBIT_YAW_SCALE = 0.5;       // 0.008 * 0.5 = 0.004 rad/px (0.229 deg/px)
const ORBIT_PITCH_SCALE = 0.4;     // 0.008 * 0.4 = 0.0032 rad/px (0.8x yaw ratio)
const ORBIT_PITCH_LIMIT = 1.48;    // +/-84.8 deg pole clamp
const PAN_DIST_DIVISOR = 64;       // 0.12 * (24/64) = 0.045 studs/px at dist=24 (~1:1 cursor pan)
const PAN_SCALE_MIN = 0.15;
const PAN_SCALE_MAX = 3.0;
const ZOOM_DIST_FACTOR = 0.022;    // ~11% of focus distance per standard wheel detent (delta=5)
const ZOOM_STEP_MIN = 0.15;
const ZOOM_STEP_MAX = 4.0;
const ROTATE_RING_PAD_SCALE = 0.75;
const ROTATE_RING_MIN_SCALE = 1.4;
const ROTATE_RING_HIT_TOL_SCALE = 0.42;

function parseCssRgb(raw: string): [number, number, number] | null {
  const s = raw.trim();
  if (!s) return null;
  if (s.startsWith('#')) {
    const hex = s.slice(1);
    if (hex.length === 3) {
      const r = parseInt(hex[0] + hex[0], 16);
      const g = parseInt(hex[1] + hex[1], 16);
      const b = parseInt(hex[2] + hex[2], 16);
      if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
        return [r / 255, g / 255, b / 255];
      }
      return null;
    }
    if (hex.length === 6 || hex.length === 8) {
      const r = parseInt(hex.slice(0, 2), 16);
      const g = parseInt(hex.slice(2, 4), 16);
      const b = parseInt(hex.slice(4, 6), 16);
      if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
        return [r / 255, g / 255, b / 255];
      }
      return null;
    }
    return null;
  }
  const m = s.match(/^rgba?\(\s*([\d.]+)\s*[,\s]\s*([\d.]+)\s*[,\s]\s*([\d.]+)/i);
  if (m) {
    const r = Number(m[1]);
    const g = Number(m[2]);
    const b = Number(m[3]);
    if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
      return [clamp(r / 255, 0, 1), clamp(g / 255, 0, 1), clamp(b / 255, 0, 1)];
    }
  }
  return null;
}

const RENDERABLE_CLASSES = new Set([
  'Part', 'WedgePart', 'CornerWedgePart', 'TrussPart', 'MeshPart',
  'SpawnLocation', 'Seat', 'VehicleSeat', 'UnionOperation', 'NegateOperation',
  'PartOperation', 'IntersectOperation',
  'Sphere', 'Ball', 'Cylinder', 'CylinderPart',
]);

// 0 = Block, 1 = Wedge, 2 = Ball/Sphere, 3 = Cylinder, 4 = CornerWedge, 5 = Capsule
function resolvePartShapeCode(p: GlStudioPart): 0 | 1 | 2 | 3 | 4 | 5 {
  if (p.className === 'WedgePart') return 1;
  if (p.className === 'CornerWedgePart') return 4;
  if (p.className === 'Sphere' || p.className === 'Ball') return 2;
  if (p.className === 'Cylinder' || p.className === 'CylinderPart') return 3;
  const rawShape = (p.shape || '').trim().toLowerCase();
  if (rawShape === 'wedge') return 1;
  if (rawShape === 'ball' || rawShape === 'sphere') return 2;
  if (rawShape === 'cylinder') return 3;
  if (rawShape === 'cornerwedge') return 4;
  if (rawShape === 'capsule') return 5;
  return 0;
}

const AXIS_DEFS: Array<{ dir: Vec3; color: [number, number, number]; dim: [number, number, number]; axis: 0 | 1 | 2 }> = [
  { dir: { x: 1, y: 0, z: 0 }, color: [1, 0, 0], dim: [0.85, 0.1, 0.1], axis: 0 },
  { dir: { x: -1, y: 0, z: 0 }, color: [1, 0, 0], dim: [0.85, 0.1, 0.1], axis: 0 },
  { dir: { x: 0, y: 1, z: 0 }, color: [0, 1, 0], dim: [0.1, 0.85, 0.1], axis: 1 },
  { dir: { x: 0, y: -1, z: 0 }, color: [0, 1, 0], dim: [0.1, 0.85, 0.1], axis: 1 },
  { dir: { x: 0, y: 0, z: 1 }, color: [0.15, 0.15, 1], dim: [0.15, 0.15, 0.8], axis: 2 },
  { dir: { x: 0, y: 0, z: -1 }, color: [0.15, 0.15, 1], dim: [0.15, 0.15, 0.8], axis: 2 },
];

function isBaseplatePart(p: GlStudioPart): boolean {
  return p.name === 'Baseplate' || (p.sx >= 128 && p.sz >= 128 && p.y <= 1);
}

const MATERIAL_IDS: Record<string, number> = {
  plastic: 0,
  smoothplastic: 1,
  rubber: 1,
  concrete: 2,
  asphalt: 2,
  pavement: 2,
  plaster: 2,
  wood: 3,
  woodplanks: 4,
  brick: 5,
  clayrooftiles: 5,
  cobblestone: 6,
  metal: 7,
  foil: 8,
  slate: 9,
  roofshingles: 9,
  marble: 10,
  ceramictiles: 10,
  grass: 11,
  leafygrass: 11,
  sand: 12,
  salt: 12,
  snow: 12,
  mud: 12,
  ground: 12,
  neon: 13,
  glass: 14,
  forcefield: 14,
  ice: 15,
  glacier: 15,
  water: 15,
  fabric: 16,
  carpet: 16,
  cardboard: 16,
  leather: 16,
  corrodedmetal: 17,
  diamondplate: 18,
  granite: 19,
  rock: 19,
  limestone: 19,
  basalt: 19,
  sandstone: 19,
  crackedlava: 19,
  pebble: 20,
};

function resolveMaterialId(p: GlStudioPart): number {
  const raw = (p.material || '').trim().toLowerCase().replace(/\s+/g, '');
  if (raw && raw in MATERIAL_IDS) return MATERIAL_IDS[raw];
  if (p.className === 'MeshPart') return 1;
  if (isBaseplatePart(p) || p.className === 'SpawnLocation') return 0;
  if ((p.transparency || 0) >= 0.45) return 14;
  return 0;
}

function clamp(v: number, lo: number, hi: number): number {
  return Math.max(lo, Math.min(hi, v));
}

function snap(v: number, step = 0.25): number {
  return Math.round(v / step) * step;
}

function sub3(a: Vec3, b: Vec3): Vec3 {
  return { x: a.x - b.x, y: a.y - b.y, z: a.z - b.z };
}

function add3(a: Vec3, b: Vec3): Vec3 {
  return { x: a.x + b.x, y: a.y + b.y, z: a.z + b.z };
}

function scale3(a: Vec3, s: number): Vec3 {
  return { x: a.x * s, y: a.y * s, z: a.z * s };
}

function dot3(a: Vec3, b: Vec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

function cross3(a: Vec3, b: Vec3): Vec3 {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x,
  };
}

function norm3(a: Vec3): Vec3 {
  const len = Math.hypot(a.x, a.y, a.z);
  return len > 1e-6 ? { x: a.x / len, y: a.y / len, z: a.z / len } : { x: 0, y: 1, z: 0 };
}

function mat4Identity(): Float32Array {
  const m = new Float32Array(16);
  m[0] = 1; m[5] = 1; m[10] = 1; m[15] = 1;
  return m;
}

function mat4Multiply(a: Float32Array, b: Float32Array): Float32Array {
  const o = new Float32Array(16);
  for (let c = 0; c < 4; c++) {
    for (let r = 0; r < 4; r++) {
      o[c * 4 + r] =
        a[0 * 4 + r] * b[c * 4 + 0] +
        a[1 * 4 + r] * b[c * 4 + 1] +
        a[2 * 4 + r] * b[c * 4 + 2] +
        a[3 * 4 + r] * b[c * 4 + 3];
    }
  }
  return o;
}

function mat4Perspective(fovY: number, aspect: number, near: number, far: number): Float32Array {
  const f = 1 / Math.tan(fovY * 0.5);
  const nf = 1 / (near - far);
  const m = new Float32Array(16);
  m[0] = f / Math.max(0.01, aspect);
  m[5] = f;
  m[10] = (far + near) * nf;
  m[11] = -1;
  m[14] = 2 * far * near * nf;
  return m;
}

function mat4Ortho(
  left: number,
  right: number,
  bottom: number,
  top: number,
  near: number,
  far: number,
): Float32Array {
  const m = new Float32Array(16);
  const rl = 1 / (right - left);
  const tb = 1 / (top - bottom);
  const fn = 1 / (far - near);
  m[0] = 2 * rl;
  m[5] = 2 * tb;
  m[10] = -2 * fn;
  m[12] = -(right + left) * rl;
  m[13] = -(top + bottom) * tb;
  m[14] = -(far + near) * fn;
  m[15] = 1;
  return m;
}

function mat4LookAt(eye: Vec3, target: Vec3, upHint: Vec3): Float32Array {
  const z = norm3(sub3(eye, target));
  const x = norm3(cross3(upHint, z));
  const y = cross3(z, x);
  const m = new Float32Array(16);
  m[0] = x.x; m[4] = x.y; m[8] = x.z; m[12] = -dot3(x, eye);
  m[1] = y.x; m[5] = y.y; m[9] = y.z; m[13] = -dot3(y, eye);
  m[2] = z.x; m[6] = z.y; m[10] = z.z; m[14] = -dot3(z, eye);
  m[3] = 0;   m[7] = 0;   m[11] = 0;   m[15] = 1;
  return m;
}

function mat4FromTRS(tx: number, ty: number, tz: number, sx: number, sy: number, sz: number): Float32Array {
  const m = mat4Identity();
  m[0] = sx; m[5] = sy; m[10] = sz;
  m[12] = tx; m[13] = ty; m[14] = tz;
  return m;
}

function eulerBasis(rx: number, ry: number, rz: number) {
  const cx = Math.cos(rx), sinx = Math.sin(rx);
  const cy = Math.cos(ry), siny = Math.sin(ry);
  const cz = Math.cos(rz), sinz = Math.sin(rz);
  // Roblox CFrame:ToEulerAnglesYXZ() convention: R = Ry(ry) * Rx(rx) * Rz(rz)
  return {
    r00: cy * cz + siny * sinx * sinz,
    r01: -cy * sinz + siny * sinx * cz,
    r02: siny * cx,
    r10: cx * sinz,
    r11: cx * cz,
    r12: -sinx,
    r20: -siny * cz + cy * sinx * sinz,
    r21: siny * sinz + cy * sinx * cz,
    r22: cy * cx,
  };
}

function rotateVecByEuler(v: Vec3, rx: number, ry: number, rz: number): Vec3 {
  const r = eulerBasis(rx, ry, rz);
  return {
    x: r.r00 * v.x + r.r01 * v.y + r.r02 * v.z,
    y: r.r10 * v.x + r.r11 * v.y + r.r12 * v.z,
    z: r.r20 * v.x + r.r21 * v.y + r.r22 * v.z,
  };
}

function hasNonZeroEuler(r: [number, number, number]): boolean {
  return Math.abs(r[0]) > 1e-6 || Math.abs(r[1]) > 1e-6 || Math.abs(r[2]) > 1e-6;
}

function composeWorldAxisAngleRotation(
  baseEuler: [number, number, number],
  axis: Vec3,
  deltaAngle: number,
): [number, number, number] {
  const b = eulerBasis(baseEuler[0], baseEuler[1], baseEuler[2]);
  const k = norm3(axis);
  const c = Math.cos(deltaAngle);
  const s = Math.sin(deltaAngle);
  const t = 1 - c;
  const a00 = t * k.x * k.x + c;
  const a01 = t * k.x * k.y - s * k.z;
  const a02 = t * k.x * k.z + s * k.y;
  const a10 = t * k.x * k.y + s * k.z;
  const a11 = t * k.y * k.y + c;
  const a12 = t * k.y * k.z - s * k.x;
  const a20 = t * k.x * k.z - s * k.y;
  const a21 = t * k.y * k.z + s * k.x;
  const a22 = t * k.z * k.z + c;
  // Pre-multiply R_world(axis, deltaAngle) * R_base and decompose using Roblox YXZ convention.
  const r00 = a00 * b.r00 + a01 * b.r10 + a02 * b.r20;
  const r02 = a00 * b.r02 + a01 * b.r12 + a02 * b.r22;
  const r10 = a10 * b.r00 + a11 * b.r10 + a12 * b.r20;
  const r11 = a10 * b.r01 + a11 * b.r11 + a12 * b.r21;
  const r12 = a10 * b.r02 + a11 * b.r12 + a12 * b.r22;
  const r20 = a20 * b.r00 + a21 * b.r10 + a22 * b.r20;
  const r22 = a20 * b.r02 + a21 * b.r12 + a22 * b.r22;
  const sinx = clamp(-r12, -1, 1);
  const rx = Math.asin(sinx);
  let ry = 0;
  let rz = 0;
  if (Math.abs(sinx) < 0.99999) {
    ry = Math.atan2(r02, r22);
    rz = Math.atan2(r10, r11);
  } else {
    ry = Math.atan2(-r20, r00);
    rz = 0;
  }
  return [rx, ry, rz];
}

function invRotateVecByEuler(v: Vec3, rx: number, ry: number, rz: number): Vec3 {
  const r = eulerBasis(rx, ry, rz);
  return {
    x: r.r00 * v.x + r.r10 * v.y + r.r20 * v.z,
    y: r.r01 * v.x + r.r11 * v.y + r.r21 * v.z,
    z: r.r02 * v.x + r.r12 * v.y + r.r22 * v.z,
  };
}

function mat4FromTRSEuler(
  tx: number, ty: number, tz: number,
  rx: number, ry: number, rz: number,
  sx: number, sy: number, sz: number,
): Float32Array {
  const r = eulerBasis(rx, ry, rz);
  const m = new Float32Array(16);
  m[0] = r.r00 * sx; m[1] = r.r10 * sx; m[2] = r.r20 * sx; m[3] = 0;
  m[4] = r.r01 * sy; m[5] = r.r11 * sy; m[6] = r.r21 * sy; m[7] = 0;
  m[8] = r.r02 * sz; m[9] = r.r12 * sz; m[10] = r.r22 * sz; m[11] = 0;
  m[12] = tx;        m[13] = ty;        m[14] = tz;        m[15] = 1;
  return m;
}

function mat4FromBasis(origin: Vec3, right: Vec3, up: Vec3, dir: Vec3, sRad: number, sLen: number): Float32Array {
  const m = mat4Identity();
  m[0] = right.x * sRad; m[1] = right.y * sRad; m[2] = right.z * sRad;
  m[4] = dir.x * sLen;   m[5] = dir.y * sLen;   m[6] = dir.z * sLen;
  m[8] = up.x * sRad;    m[9] = up.y * sRad;    m[10] = up.z * sRad;
  m[12] = origin.x;      m[13] = origin.y;      m[14] = origin.z;
  return m;
}

function mat4Invert(m: Float32Array): Float32Array | null {
  const inv = new Float32Array(16);
  inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
  inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
  inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
  inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
  inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
  inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
  inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
  inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
  inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
  inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
  inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
  inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
  inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
  inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
  inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
  inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
  const det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
  if (Math.abs(det) < 1e-8) return null;
  const s = 1 / det;
  for (let i = 0; i < 16; i++) inv[i] *= s;
  return inv;
}

function unproject(invVP: Float32Array, nx: number, ny: number, nz: number): Vec3 {
  const x = invVP[0]*nx + invVP[4]*ny + invVP[8]*nz + invVP[12];
  const y = invVP[1]*nx + invVP[5]*ny + invVP[9]*nz + invVP[13];
  const z = invVP[2]*nx + invVP[6]*ny + invVP[10]*nz + invVP[14];
  const w = invVP[3]*nx + invVP[7]*ny + invVP[11]*nz + invVP[15];
  const iw = Math.abs(w) > 1e-8 ? 1 / w : 1;
  return { x: x * iw, y: y * iw, z: z * iw };
}

function compileShader(gl: WebGL2RenderingContext, type: number, src: string): WebGLShader {
  const sh = gl.createShader(type);
  if (!sh) throw new Error('createShader failed');
  gl.shaderSource(sh, src);
  gl.compileShader(sh);
  if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
    const info = gl.getShaderInfoLog(sh) || 'unknown';
    gl.deleteShader(sh);
    throw new Error(`shader compile error: ${info}`);
  }
  return sh;
}

function createProgram(gl: WebGL2RenderingContext, vsSrc: string, fsSrc: string): WebGLProgram {
  const vs = compileShader(gl, gl.VERTEX_SHADER, vsSrc);
  const fs = compileShader(gl, gl.FRAGMENT_SHADER, fsSrc);
  const prog = gl.createProgram();
  if (!prog) throw new Error('createProgram failed');
  gl.attachShader(prog, vs);
  gl.attachShader(prog, fs);
  gl.linkProgram(prog);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
    const info = gl.getProgramInfoLog(prog) || 'unknown';
    gl.deleteProgram(prog);
    throw new Error(`program link error: ${info}`);
  }
  return prog;
}

function parseRobloxMesh(buffer: ArrayBuffer): Float32Array | null {
  const bytes = new Uint8Array(buffer);
  if (bytes.length < 12) return null;

  // Find end of header line ("version X.XX\n" or "\r\n")
  let nl = -1;
  const maxHdr = Math.min(bytes.length, 32);
  for (let i = 0; i < maxHdr; i++) {
    if (bytes[i] === 0x0a) {
      nl = i;
      break;
    }
  }
  if (nl < 0) return null;

  let version = '';
  for (let i = 0; i < nl; i++) {
    if (bytes[i] !== 0x0d) version += String.fromCharCode(bytes[i]);
  }
  version = version.trim();

  // ASCII formats: version 1.00 (positions scaled by 0.5, V flipped) & version 1.01 (unscaled, V flipped)
  if (version === 'version 1.00' || version === 'version 1.01') {
    const text = new TextDecoder('ascii').decode(bytes.subarray(nl + 1));
    const lines = text.split(/\r?\n/);
    const numFaces = parseInt((lines[0] || '').trim(), 10);
    if (!Number.isFinite(numFaces) || numFaces <= 0) return null;
    const posScale = version === 'version 1.00' ? 0.5 : 1.0;
    const body = lines.slice(1).join(' ');
    const re = /\[\s*([^\]]+?)\s*\]/g;
    const tuples: number[][] = [];
    let m: RegExpExecArray | null;
    while ((m = re.exec(body)) !== null) {
      const parts = m[1].split(',').map((s) => parseFloat(s.trim()));
      tuples.push([parts[0] || 0, parts[1] || 0, parts[2] || 0]);
    }
    const maxVerts = numFaces * 3;
    const vertCount = Math.min(maxVerts, Math.floor(tuples.length / 3));
    if (vertCount <= 0) return null;
    const out = new Float32Array(vertCount * 8);
    for (let i = 0; i < vertCount; i++) {
      const pos = tuples[i * 3];
      const norm = tuples[i * 3 + 1];
      const uv = tuples[i * 3 + 2];
      const base = i * 8;
      out[base] = pos[0] * posScale;
      out[base + 1] = pos[1] * posScale;
      out[base + 2] = pos[2] * posScale;
      out[base + 3] = norm[0];
      out[base + 4] = norm[1];
      out[base + 5] = norm[2];
      out[base + 6] = uv[0];
      out[base + 7] = 1.0 - uv[1];
    }
    return out;
  }

  // Binary formats: version 2.00/2.01 (12-byte header), version 3.00/3.01 (16-byte header), version 4.00/4.01 (24-byte header)
  const bodyStart = nl + 1;
  const dv = new DataView(buffer, bodyStart);

  if (version === 'version 2.00' || version === 'version 2.01') {
    if (dv.byteLength < 12) return null;
    const headerSize = dv.getUint16(0, true);
    const vertexSize = dv.getUint8(2);
    const faceSize = dv.getUint8(3);
    const numVerts = dv.getUint32(4, true);
    const numFaces = dv.getUint32(8, true);
    if (headerSize < 12 || vertexSize < 32 || faceSize < 12) return null;
    const vertsStart = headerSize;
    const facesStart = vertsStart + numVerts * vertexSize;
    if (facesStart + numFaces * faceSize > dv.byteLength) return null;
    const out = new Float32Array(numFaces * 3 * 8);
    let oi = 0;
    for (let f = 0; f < numFaces; f++) {
      const fo = facesStart + f * faceSize;
      for (let k = 0; k < 3; k++) {
        const idx = dv.getUint32(fo + k * 4, true);
        if (idx >= numVerts) return null;
        const vo = vertsStart + idx * vertexSize;
        out[oi++] = dv.getFloat32(vo, true);
        out[oi++] = dv.getFloat32(vo + 4, true);
        out[oi++] = dv.getFloat32(vo + 8, true);
        out[oi++] = dv.getFloat32(vo + 12, true);
        out[oi++] = dv.getFloat32(vo + 16, true);
        out[oi++] = dv.getFloat32(vo + 20, true);
        out[oi++] = dv.getFloat32(vo + 24, true);
        out[oi++] = dv.getFloat32(vo + 28, true);
      }
    }
    return out;
  }

  if (version === 'version 3.00' || version === 'version 3.01') {
    if (dv.byteLength < 16) return null;
    const headerSize = dv.getUint16(0, true);
    const vertexSize = dv.getUint8(2);
    const faceSize = dv.getUint8(3);
    const lodSize = dv.getUint16(4, true);
    const numLods = dv.getUint16(6, true);
    const numVerts = dv.getUint32(8, true);
    const numFaces = dv.getUint32(12, true);
    if (headerSize < 16 || vertexSize < 32 || faceSize < 12) return null;
    const vertsStart = headerSize;
    const facesStart = vertsStart + numVerts * vertexSize;
    const lodsStart = facesStart + numFaces * faceSize;
    if (facesStart + numFaces * faceSize > dv.byteLength) return null;

    let firstFace = 0;
    let faceCount = numFaces;
    if (numLods >= 2 && lodSize >= 4 && lodsStart + 8 <= dv.byteLength) {
      const lod0 = dv.getUint32(lodsStart, true);
      const lod1 = dv.getUint32(lodsStart + lodSize, true);
      if (lod1 > lod0 && lod1 <= numFaces) {
        firstFace = lod0;
        faceCount = lod1 - lod0;
      }
    }

    const out = new Float32Array(faceCount * 3 * 8);
    let oi = 0;
    for (let f = 0; f < faceCount; f++) {
      const fo = facesStart + (firstFace + f) * faceSize;
      for (let k = 0; k < 3; k++) {
        const idx = dv.getUint32(fo + k * 4, true);
        if (idx >= numVerts) return null;
        const vo = vertsStart + idx * vertexSize;
        out[oi++] = dv.getFloat32(vo, true);
        out[oi++] = dv.getFloat32(vo + 4, true);
        out[oi++] = dv.getFloat32(vo + 8, true);
        out[oi++] = dv.getFloat32(vo + 12, true);
        out[oi++] = dv.getFloat32(vo + 16, true);
        out[oi++] = dv.getFloat32(vo + 20, true);
        out[oi++] = dv.getFloat32(vo + 24, true);
        out[oi++] = dv.getFloat32(vo + 28, true);
      }
    }
    return out;
  }

  if (
    version === 'version 4.00' ||
    version === 'version 4.01' ||
    version === 'version 5.00' ||
    version === 'version 5.01'
  ) {
    const isV5 = version === 'version 5.00' || version === 'version 5.01';
    const minHeader = isV5 ? 32 : 24;
    if (dv.byteLength < minHeader) return null;
    const headerSize = dv.getUint16(0, true);
    const lodType = dv.getUint16(2, true);
    const numVerts = dv.getUint32(4, true);
    const numFaces = dv.getUint32(8, true);
    const numLods = dv.getUint16(12, true);
    const numBones = dv.getUint16(14, true);
    const boneNamesSize = dv.getUint32(16, true);
    const numSubsets = dv.getUint16(20, true);
    const numHighQualityLods = dv.getUint8(22);
    const unused = dv.getUint8(23);
    void (lodType | numLods | boneNamesSize | numSubsets | numHighQualityLods | unused);
    const vertexSize = 40;
    const faceSize = 12;
    if (headerSize < minHeader || numVerts === 0 || numFaces === 0) return null;
    const vertsStart = headerSize;
    const envelopesBytes = numBones > 0 ? numVerts * 8 : 0;
    const facesStart = vertsStart + numVerts * vertexSize + envelopesBytes;
    const lodsStart = facesStart + numFaces * faceSize;
    if (lodsStart > dv.byteLength) return null;

    let firstFace = 0;
    let faceCount = numFaces;
    if (numLods >= 2 && lodsStart + 8 <= dv.byteLength) {
      const lod0 = dv.getUint32(lodsStart, true);
      const lod1 = dv.getUint32(lodsStart + 4, true);
      if (lod1 > lod0 && lod1 <= numFaces) {
        firstFace = lod0;
        faceCount = lod1 - lod0;
      }
    }

    const out = new Float32Array(faceCount * 3 * 8);
    let oi = 0;
    for (let f = 0; f < faceCount; f++) {
      const fo = facesStart + (firstFace + f) * faceSize;
      for (let k = 0; k < 3; k++) {
        const idx = dv.getUint32(fo + k * 4, true);
        if (idx >= numVerts) return null;
        const vo = vertsStart + idx * vertexSize;
        out[oi++] = dv.getFloat32(vo, true);
        out[oi++] = dv.getFloat32(vo + 4, true);
        out[oi++] = dv.getFloat32(vo + 8, true);
        out[oi++] = dv.getFloat32(vo + 12, true);
        out[oi++] = dv.getFloat32(vo + 16, true);
        out[oi++] = dv.getFloat32(vo + 20, true);
        out[oi++] = dv.getFloat32(vo + 24, true);
        out[oi++] = dv.getFloat32(vo + 28, true);
      }
    }
    return out;
  }

  return null;
}

function uploadMesh(
  gl: WebGL2RenderingContext,
  data: Float32Array,
  strideFloats: number,
  mode = gl.TRIANGLES,
): MeshBuf {
  const vao = gl.createVertexArray()!;
  gl.bindVertexArray(vao);
  const vbo = gl.createBuffer()!;
  gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
  gl.bufferData(gl.ARRAY_BUFFER, data, gl.STATIC_DRAW);
  const stride = strideFloats * 4;
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, stride, 0);
  if (strideFloats >= 6) {
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, stride, 12);
  }
  if (strideFloats >= 8) {
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 2, gl.FLOAT, false, stride, 24);
  }
  gl.bindVertexArray(null);
  return { vao, vbo, count: data.length / strideFloats, mode };
}

function buildBoxData(): Float32Array {
  const out: number[] = [];
  const push = (p: [number, number, number], n: [number, number, number], u: number, v: number) => {
    out.push(p[0], p[1], p[2], n[0], n[1], n[2], u, v);
  };
  const quad = (
    a: [number, number, number], b: [number, number, number],
    c: [number, number, number], d: [number, number, number],
    n: [number, number, number],
  ) => {
    push(a, n, 0, 0); push(b, n, 1, 0); push(c, n, 1, 1);
    push(a, n, 0, 0); push(c, n, 1, 1); push(d, n, 0, 1);
  };
  // +Y (top)
  quad([-0.5, 0.5, -0.5], [-0.5, 0.5, 0.5], [0.5, 0.5, 0.5], [0.5, 0.5, -0.5], [0, 1, 0]);
  // -Y (bottom)
  quad([-0.5, -0.5, 0.5], [-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [0.5, -0.5, 0.5], [0, -1, 0]);
  // +Z (front)
  quad([-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [0.5, 0.5, 0.5], [-0.5, 0.5, 0.5], [0, 0, 1]);
  // -Z (back)
  quad([0.5, -0.5, -0.5], [-0.5, -0.5, -0.5], [-0.5, 0.5, -0.5], [0.5, 0.5, -0.5], [0, 0, -1]);
  // +X (right)
  quad([0.5, -0.5, 0.5], [0.5, -0.5, -0.5], [0.5, 0.5, -0.5], [0.5, 0.5, 0.5], [1, 0, 0]);
  // -X (left)
  quad([-0.5, -0.5, -0.5], [-0.5, -0.5, 0.5], [-0.5, 0.5, 0.5], [-0.5, 0.5, -0.5], [-1, 0, 0]);
  return new Float32Array(out);
}

function buildWedgeData(): Float32Array {
  const out: number[] = [];
  const push = (p: [number, number, number], n: [number, number, number], u: number, v: number) => {
    out.push(p[0], p[1], p[2], n[0], n[1], n[2], u, v);
  };
  const sn = Math.SQRT1_2;
  // Back (+Z)
  push([-0.5, -0.5, 0.5], [0, 0, 1], 0, 0); push([0.5, -0.5, 0.5], [0, 0, 1], 1, 0); push([0.5, 0.5, 0.5], [0, 0, 1], 1, 1);
  push([-0.5, -0.5, 0.5], [0, 0, 1], 0, 0); push([0.5, 0.5, 0.5], [0, 0, 1], 1, 1); push([-0.5, 0.5, 0.5], [0, 0, 1], 0, 1);
  // Bottom (-Y)
  push([-0.5, -0.5, -0.5], [0, -1, 0], 0, 0); push([0.5, -0.5, -0.5], [0, -1, 0], 1, 0); push([0.5, -0.5, 0.5], [0, -1, 0], 1, 1);
  push([-0.5, -0.5, -0.5], [0, -1, 0], 0, 0); push([0.5, -0.5, 0.5], [0, -1, 0], 1, 1); push([-0.5, -0.5, 0.5], [0, -1, 0], 0, 1);
  // Slope
  push([-0.5, -0.5, -0.5], [0, sn, -sn], 0, 0); push([-0.5, 0.5, 0.5], [0, sn, -sn], 0, 1); push([0.5, 0.5, 0.5], [0, sn, -sn], 1, 1);
  push([-0.5, -0.5, -0.5], [0, sn, -sn], 0, 0); push([0.5, 0.5, 0.5], [0, sn, -sn], 1, 1); push([0.5, -0.5, -0.5], [0, sn, -sn], 1, 0);
  // Left (-X)
  push([-0.5, -0.5, -0.5], [-1, 0, 0], 0, 0); push([-0.5, -0.5, 0.5], [-1, 0, 0], 1, 0); push([-0.5, 0.5, 0.5], [-1, 0, 0], 1, 1);
  // Right (+X)
  push([0.5, -0.5, 0.5], [1, 0, 0], 0, 0); push([0.5, -0.5, -0.5], [1, 0, 0], 1, 0); push([0.5, 0.5, 0.5], [1, 0, 0], 0, 1);
  return new Float32Array(out);
}

function buildSphereData(stacks = 14, slices = 22): Float32Array {
  const out: number[] = [];
  const push = (lat: number, lon: number) => {
    const theta = (lat / stacks) * Math.PI;
    const phi = (lon / slices) * Math.PI * 2;
    const x = Math.sin(theta) * Math.cos(phi);
    const y = Math.cos(theta);
    const z = Math.sin(theta) * Math.sin(phi);
    out.push(x * 0.5, y * 0.5, z * 0.5, x, y, z, lon / slices, lat / stacks);
  };
  for (let i = 0; i < stacks; i++) {
    for (let j = 0; j < slices; j++) {
      push(i, j); push(i, j + 1); push(i + 1, j + 1);
      push(i, j); push(i + 1, j + 1); push(i + 1, j);
    }
  }
  return new Float32Array(out);
}

function buildCornerWedgeData(): Float32Array {
  const out: number[] = [];
  const push = (p: [number, number, number], n: [number, number, number], u: number, v: number) => {
    out.push(p[0], p[1], p[2], n[0], n[1], n[2], u, v);
  };
  const sn = Math.SQRT1_2;
  // Bottom (-Y)
  push([-0.5, -0.5, -0.5], [0, -1, 0], 0, 0); push([0.5, -0.5, -0.5], [0, -1, 0], 1, 0); push([0.5, -0.5, 0.5], [0, -1, 0], 1, 1);
  push([-0.5, -0.5, -0.5], [0, -1, 0], 0, 0); push([0.5, -0.5, 0.5], [0, -1, 0], 1, 1); push([-0.5, -0.5, 0.5], [0, -1, 0], 0, 1);
  // Back (+Z)
  push([-0.5, -0.5, 0.5], [0, 0, 1], 0, 0); push([0.5, -0.5, 0.5], [0, 0, 1], 1, 0); push([0.5, 0.5, 0.5], [0, 0, 1], 1, 1);
  // Right (+X)
  push([0.5, -0.5, 0.5], [1, 0, 0], 0, 0); push([0.5, -0.5, -0.5], [1, 0, 0], 1, 0); push([0.5, 0.5, 0.5], [1, 0, 0], 0, 1);
  // Front slope (-Z/+Y)
  push([-0.5, -0.5, -0.5], [0, sn, -sn], 0, 0); push([0.5, 0.5, 0.5], [0, sn, -sn], 1, 1); push([0.5, -0.5, -0.5], [0, sn, -sn], 1, 0);
  // Left slope (-X/+Y)
  push([-0.5, -0.5, 0.5], [-sn, sn, 0], 1, 0); push([0.5, 0.5, 0.5], [-sn, sn, 0], 1, 1); push([-0.5, -0.5, -0.5], [-sn, sn, 0], 0, 0);
  return new Float32Array(out);
}

function buildCapsuleData(hemiStacks = 6, slices = 20): Float32Array {
  const out: number[] = [];
  const pushHemi = (theta: number, phi: number, yCenter: number, vCoord: number) => {
    const nx = Math.sin(theta) * Math.cos(phi);
    const ny = Math.cos(theta);
    const nz = Math.sin(theta) * Math.sin(phi);
    out.push(nx * 0.5, yCenter + ny * 0.25, nz * 0.5, nx, ny, nz, phi / (Math.PI * 2), vCoord);
  };
  // Top hemisphere (theta: 0 -> PI/2, y: +0.5 -> +0.25)
  for (let i = 0; i < hemiStacks; i++) {
    const t0 = (i / hemiStacks) * (Math.PI * 0.5);
    const t1 = ((i + 1) / hemiStacks) * (Math.PI * 0.5);
    const v0 = (i / hemiStacks) * 0.25;
    const v1 = ((i + 1) / hemiStacks) * 0.25;
    for (let j = 0; j < slices; j++) {
      const p0 = (j / slices) * Math.PI * 2;
      const p1 = ((j + 1) / slices) * Math.PI * 2;
      pushHemi(t0, p0, 0.25, v0); pushHemi(t0, p1, 0.25, v0); pushHemi(t1, p1, 0.25, v1);
      pushHemi(t0, p0, 0.25, v0); pushHemi(t1, p1, 0.25, v1); pushHemi(t1, p0, 0.25, v1);
    }
  }
  // Barrel (y: -0.25 -> +0.25, CCW outward)
  for (let j = 0; j < slices; j++) {
    const a0 = (j / slices) * Math.PI * 2;
    const a1 = ((j + 1) / slices) * Math.PI * 2;
    const c0 = Math.cos(a0), s0 = Math.sin(a0);
    const c1 = Math.cos(a1), s1 = Math.sin(a1);
    const u0 = j / slices, u1 = (j + 1) / slices;
    out.push(c0 * 0.5, -0.25, s0 * 0.5, c0, 0, s0, u0, 0.75);
    out.push(c0 * 0.5,  0.25, s0 * 0.5, c0, 0, s0, u0, 0.25);
    out.push(c1 * 0.5,  0.25, s1 * 0.5, c1, 0, s1, u1, 0.25);
    out.push(c0 * 0.5, -0.25, s0 * 0.5, c0, 0, s0, u0, 0.75);
    out.push(c1 * 0.5,  0.25, s1 * 0.5, c1, 0, s1, u1, 0.25);
    out.push(c1 * 0.5, -0.25, s1 * 0.5, c1, 0, s1, u1, 0.75);
  }
  // Bottom hemisphere (theta: PI/2 -> PI, y: -0.25 -> -0.5)
  for (let i = 0; i < hemiStacks; i++) {
    const t0 = Math.PI * 0.5 + (i / hemiStacks) * (Math.PI * 0.5);
    const t1 = Math.PI * 0.5 + ((i + 1) / hemiStacks) * (Math.PI * 0.5);
    const v0 = 0.75 + (i / hemiStacks) * 0.25;
    const v1 = 0.75 + ((i + 1) / hemiStacks) * 0.25;
    for (let j = 0; j < slices; j++) {
      const p0 = (j / slices) * Math.PI * 2;
      const p1 = ((j + 1) / slices) * Math.PI * 2;
      pushHemi(t0, p0, -0.25, v0); pushHemi(t0, p1, -0.25, v0); pushHemi(t1, p1, -0.25, v1);
      pushHemi(t0, p0, -0.25, v0); pushHemi(t1, p1, -0.25, v1); pushHemi(t1, p0, -0.25, v1);
    }
  }
  return new Float32Array(out);
}

function buildPartCylinderData(slices = 24): Float32Array {
  const out: number[] = [];
  const p = (x: number, y: number, z: number, nx: number, ny: number, nz: number, u: number, v: number) => {
    out.push(x, y, z, nx, ny, nz, u, v);
  };
  for (let i = 0; i < slices; i++) {
    const a0 = (i / slices) * Math.PI * 2;
    const a1 = ((i + 1) / slices) * Math.PI * 2;
    const c0 = Math.cos(a0), s0 = Math.sin(a0);
    const c1 = Math.cos(a1), s1 = Math.sin(a1);
    const x0 = c0 * 0.5, z0 = s0 * 0.5;
    const x1 = c1 * 0.5, z1 = s1 * 0.5;
    const u0 = i / slices;
    const u1 = (i + 1) / slices;
    // Side quad (CCW outward)
    p(x0, -0.5, z0, c0, 0, s0, u0, 0);
    p(x0,  0.5, z0, c0, 0, s0, u0, 1);
    p(x1,  0.5, z1, c1, 0, s1, u1, 1);
    p(x0, -0.5, z0, c0, 0, s0, u0, 0);
    p(x1,  0.5, z1, c1, 0, s1, u1, 1);
    p(x1, -0.5, z1, c1, 0, s1, u1, 0);
    // Top cap (+Y, CCW outward)
    p(0, 0.5, 0, 0, 1, 0, 0.5, 0.5);
    p(x1, 0.5, z1, 0, 1, 0, 0.5 + x1, 0.5 + z1);
    p(x0, 0.5, z0, 0, 1, 0, 0.5 + x0, 0.5 + z0);
    // Bottom cap (-Y, CCW outward)
    p(0, -0.5, 0, 0, -1, 0, 0.5, 0.5);
    p(x0, -0.5, z0, 0, -1, 0, 0.5 + x0, 0.5 + z0);
    p(x1, -0.5, z1, 0, -1, 0, 0.5 + x1, 0.5 + z1);
  }
  return new Float32Array(out);
}

function buildCylinderData(slices = 20): Float32Array {
  const out: number[] = [];
  const p = (x: number, y: number, z: number, nx: number, ny: number, nz: number, u: number, v: number) => {
    out.push(x, y, z, nx, ny, nz, u, v);
  };
  for (let i = 0; i < slices; i++) {
    const a0 = (i / slices) * Math.PI * 2;
    const a1 = ((i + 1) / slices) * Math.PI * 2;
    const x0 = Math.cos(a0), z0 = Math.sin(a0);
    const x1 = Math.cos(a1), z1 = Math.sin(a1);
    // Side quad (CCW outward)
    p(x0, 0, z0, x0, 0, z0, 0, 0);
    p(x0, 1, z0, x0, 0, z0, 0, 1);
    p(x1, 1, z1, x1, 0, z1, 1, 1);
    p(x0, 0, z0, x0, 0, z0, 0, 0);
    p(x1, 1, z1, x1, 0, z1, 1, 1);
    p(x1, 0, z1, x1, 0, z1, 1, 0);
    // Caps (CCW outward)
    p(0, 1, 0, 0, 1, 0, 0.5, 0.5); p(x1, 1, z1, 0, 1, 0, 1, 0); p(x0, 1, z0, 0, 1, 0, 0, 0);
    p(0, 0, 0, 0, -1, 0, 0.5, 0.5); p(x0, 0, z0, 0, -1, 0, 0, 0); p(x1, 0, z1, 0, -1, 0, 1, 0);
  }
  return new Float32Array(out);
}

function buildConeData(slices = 20): Float32Array {
  const out: number[] = [];
  const p = (x: number, y: number, z: number, nx: number, ny: number, nz: number) => {
    out.push(x, y, z, nx, ny, nz, 0, 0);
  };
  const ny = 0.45;
  for (let i = 0; i < slices; i++) {
    const a0 = (i / slices) * Math.PI * 2;
    const a1 = ((i + 1) / slices) * Math.PI * 2;
    const x0 = Math.cos(a0), z0 = Math.sin(a0);
    const x1 = Math.cos(a1), z1 = Math.sin(a1);
    const xm = (x0 + x1) * 0.5, zm = (z0 + z1) * 0.5;
    const nLen = Math.hypot(xm, ny, zm) || 1;
    p(0, 1, 0, xm / nLen, ny / nLen, zm / nLen);
    p(x1, 0, z1, x1 / nLen, ny / nLen, z1 / nLen);
    p(x0, 0, z0, x0 / nLen, ny / nLen, z0 / nLen);
    p(0, 0, 0, 0, -1, 0);
    p(x0, 0, z0, 0, -1, 0);
    p(x1, 0, z1, 0, -1, 0);
  }
  return new Float32Array(out);
}

function buildTorusData(majorSegs = 64, minorSegs = 10, minorRatio = 0.02): Float32Array {
  const out: number[] = [];
  const p = (u: number, v: number) => {
    const cu = Math.cos(u), su = Math.sin(u);
    const cv = Math.cos(v), sv = Math.sin(v);
    const rad = 1 + minorRatio * cv;
    out.push(rad * cu, minorRatio * sv, rad * su, cv * cu, sv, cv * su, 0, 0);
  };
  for (let i = 0; i < majorSegs; i++) {
    const u0 = (i / majorSegs) * Math.PI * 2;
    const u1 = ((i + 1) / majorSegs) * Math.PI * 2;
    for (let j = 0; j < minorSegs; j++) {
      const v0 = (j / minorSegs) * Math.PI * 2;
      const v1 = ((j + 1) / minorSegs) * Math.PI * 2;
      p(u0, v0); p(u1, v0); p(u1, v1);
      p(u0, v0); p(u1, v1); p(u0, v1);
    }
  }
  return new Float32Array(out);
}

function buildWireBoxData(): Float32Array {
  const v: [number, number, number][] = [
    [-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [0.5, 0.5, -0.5], [-0.5, 0.5, -0.5],
    [-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [0.5, 0.5, 0.5], [-0.5, 0.5, 0.5],
  ];
  const edges = [
    [0, 1], [1, 2], [2, 3], [3, 0],
    [4, 5], [5, 6], [6, 7], [7, 4],
    [0, 4], [1, 5], [2, 6], [3, 7],
  ];
  const out: number[] = [];
  for (const [a, b] of edges) {
    out.push(v[a][0], v[a][1], v[a][2], v[b][0], v[b][1], v[b][2]);
  }
  return new Float32Array(out);
}

// 12 outer edges plus 6 face diagonals so wireframe mode stays visible on flat parts.
function buildWireBoxTriData(): Float32Array {
  const v: [number, number, number][] = [
    [-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [0.5, 0.5, -0.5], [-0.5, 0.5, -0.5],
    [-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [0.5, 0.5, 0.5], [-0.5, 0.5, 0.5],
  ];
  const edges = [
    [0, 1], [1, 2], [2, 3], [3, 0],
    [4, 5], [5, 6], [6, 7], [7, 4],
    [0, 4], [1, 5], [2, 6], [3, 7],
    [0, 2], [4, 6], [0, 5], [3, 6], [1, 6], [0, 7],
  ];
  const out: number[] = [];
  for (const [a, b] of edges) {
    out.push(v[a][0], v[a][1], v[a][2], v[b][0], v[b][1], v[b][2]);
  }
  return new Float32Array(out);
}

// 12 edges x 2 triangles (6 verts/edge). Stride 8 floats: p0(3), p1(3), end(1), side(1).
function buildThickWireBoxData(): Float32Array {
  const v: [number, number, number][] = [
    [-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [0.5, 0.5, -0.5], [-0.5, 0.5, -0.5],
    [-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [0.5, 0.5, 0.5], [-0.5, 0.5, 0.5],
  ];
  const edges = [
    [0, 1], [1, 2], [2, 3], [3, 0],
    [4, 5], [5, 6], [6, 7], [7, 4],
    [0, 4], [1, 5], [2, 6], [3, 7],
  ];
  const out: number[] = [];
  const push = (p0: [number, number, number], p1: [number, number, number], end: number, side: number) => {
    out.push(p0[0], p0[1], p0[2], p1[0], p1[1], p1[2], end, side);
  };
  for (const [a, b] of edges) {
    const p0 = v[a];
    const p1 = v[b];
    push(p0, p1, 0, -1);
    push(p0, p1, 1, -1);
    push(p0, p1, 1, 1);
    push(p0, p1, 0, -1);
    push(p0, p1, 1, 1);
    push(p0, p1, 0, 1);
  }
  return new Float32Array(out);
}

function createSpawnDecalCanvas(): HTMLCanvasElement {
  const c = document.createElement('canvas');
  c.width = 512;
  c.height = 512;
  const ctx = c.getContext('2d')!;
  ctx.clearRect(0, 0, 512, 512);
  ctx.translate(256, 256);
  // Subtle rounded border matching Roblox SpawnLocation decal
  ctx.strokeStyle = 'rgba(0,0,0,0.22)';
  ctx.lineWidth = 10;
  ctx.strokeRect(-228, -228, 456, 456);
  // Iconic 8-point sunburst star
  ctx.beginPath();
  for (let i = 0; i < 16; i++) {
    const a = (i / 16) * Math.PI * 2 - Math.PI * 0.5;
    const r = i % 2 === 0 ? 196 : 112;
    const x = Math.cos(a) * r;
    const y = Math.sin(a) * r;
    if (i === 0) ctx.moveTo(x, y);
    else ctx.lineTo(x, y);
  }
  ctx.closePath();
  ctx.fillStyle = '#202226';
  ctx.fill();
  ctx.lineWidth = 8;
  ctx.strokeStyle = '#e6e8eb';
  ctx.stroke();
  // Inner ring + core
  ctx.beginPath();
  ctx.arc(0, 0, 74, 0, Math.PI * 2);
  ctx.fillStyle = '#f2f3f5';
  ctx.fill();
  ctx.beginPath();
  ctx.arc(0, 0, 48, 0, Math.PI * 2);
  ctx.fillStyle = '#202226';
  ctx.fill();
  ctx.beginPath();
  ctx.arc(0, 0, 22, 0, Math.PI * 2);
  ctx.fillStyle = '#f2f3f5';
  ctx.fill();
  return c;
}

const SKY_VS = `#version 300 es
precision highp float;
out vec2 vUv;
void main() {
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  vUv = p * 2.0 - 1.0;
  gl_Position = vec4(vUv, 0.9999, 1.0);
}`;

const SKY_FS = `#version 300 es
precision highp float;
in vec2 vUv;
out vec4 fragColor;
uniform mat4 uInvVP;
uniform vec3 uCamPos;
uniform samplerCube uSky;
uniform int uHasSky;
uniform float uDayFactor;
uniform float uExposure;
uniform float uSunRaysIntensity;
uniform float uSunRaysSpread;
${buildAtmosphereUniformSnippet()}
${buildCloudsUniformSnippet()}
void main() {
  vec4 farW = uInvVP * vec4(vUv, 1.0, 1.0);
  vec3 dir = normalize(farW.xyz / farW.w - uCamPos);
  vec3 col;
  if (uHasSky == 1) {
    col = texture(uSky, dir).rgb;
  } else {
    float h = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 top = mix(vec3(0.09, 0.14, 0.26), vec3(0.36, 0.62, 0.92), uDayFactor);
    vec3 bot = mix(vec3(0.24, 0.28, 0.38), vec3(0.84, 0.91, 0.97), uDayFactor);
    col = mix(bot, top, smoothstep(0.42, 0.95, h));
  }
  vec3 sDir = normalize(uSunDir);
  float mu = max(dot(dir, sDir), 0.0);
  if (uAtmoEnabled == 1 && uAtmoDensity > 0.0005) {
    float horizonMask = pow(1.0 - clamp(abs(dir.y), 0.0, 1.0), 3.0 + clamp(uAtmoHaze, 0.0, 4.0) * 0.35);
    float mie = pow(mu, 6.0) * (0.12 + uAtmoGlare * 0.28);
    vec3 atmoTint = mix(uAtmoDecay, uAtmoColor, clamp(0.5 + dir.y * 0.5 + uAtmoOffset * 0.3, 0.0, 1.0));
    float blendAmt = clamp(uAtmoDensity * (uHasSky == 1 ? 0.38 : 0.72), 0.0, 0.78) * horizonMask;
    col = mix(col, atmoTint, blendAmt);
    col += uSunColor * mie * (uHasSky == 1 ? 0.45 : 0.85) * uDayFactor;
  }
  // Procedural drifting cloud layer blended softly over sky.
  vec4 clouds = hwEvalClouds(dir, sDir, uSunColor, uDayFactor);
  if (clouds.a > 0.001) {
    float cloudWeight = uHasSky == 1 ? 0.42 : 0.88;
    col = mix(col, clouds.rgb, clamp(clouds.a * cloudWeight, 0.0, 0.92));
  }
  // Sun disc and optional SunRaysEffect halo.
  if (uDayFactor > 0.05) {
    float raySpread = mix(32.0, 8.0, clamp(uSunRaysSpread, 0.0, 1.0));
    float halo = pow(mu, raySpread) * uSunRaysIntensity * 0.65;
    float disc = smoothstep(0.9985, 0.9996, mu) * 0.9;
    col += uSunColor * (halo + disc) * uDayFactor;
  }
  fragColor = vec4(clamp(col * mix(0.85, 1.15, clamp(uExposure * 0.5 + 0.5, 0.0, 1.0)), 0.0, 1.0), 1.0);
}`;

const SHADOW_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
uniform mat4 uLightVP;
uniform mat4 uModel;
void main() {
  gl_Position = uLightVP * uModel * vec4(aPos, 1.0);
}`;

const SHADOW_FS = `#version 300 es
precision mediump float;
void main() {
  // Depth-only pass writes gl_FragDepth automatically.
}`;

const PART_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec2 aUv;
uniform mat4 uVP;
uniform mat4 uModel;
uniform mat4 uLightVP;
out vec3 vWorldPos;
out vec3 vNorm;
out vec3 vLocalNorm;
out vec2 vUv;
out vec2 vStudUv;
out vec4 vLightPos;
void main() {
  vec4 wp = uModel * vec4(aPos, 1.0);
  vWorldPos = wp.xyz;
  vNorm = normalize(transpose(inverse(mat3(uModel))) * aNorm);
  vLocalNorm = normalize(aNorm);
  vUv = aUv;
  vStudUv = aPos.xz * vec2(length(uModel[0].xyz), length(uModel[2].xyz)) * 0.5;
  vLightPos = uLightVP * wp;
  gl_Position = uVP * wp;
}`;

const PART_FS = `#version 300 es
precision highp float;
in vec3 vWorldPos;
in vec3 vNorm;
in vec3 vLocalNorm;
in vec2 vUv;
in vec2 vStudUv;
in vec4 vLightPos;
out vec4 fragColor;
uniform vec3 uColor;
uniform float uAlpha;
uniform float uReflectance;
uniform vec3 uCamPos;
uniform int uTopStuds;
uniform int uTopDecal;
uniform int uUseTex;
uniform int uUnlit;
uniform int uMaterialId;
uniform int uHasShadows;
uniform int uHasSky;
uniform sampler2D uStudTex;
uniform sampler2D uDecalTex;
uniform sampler2D uMeshTex;
uniform sampler2D uShadowMap;
uniform highp sampler2DArray uMaterialArray;
uniform samplerCube uSky;
uniform vec3 uAmbientSky;
uniform vec3 uAmbientGround;
uniform float uBrightness;
uniform float uSpecularScale;
uniform int uLightingSoft;
uniform float uShadowSoftness;
uniform vec3 uShadowColor;
uniform float uFogStart;
uniform float uFogEnd;
uniform vec3 uFogColor;
uniform int uLightCount;
uniform vec4 uLightPosRange[8];
uniform vec4 uLightColorBright[8];
uniform vec4 uLightDirCone[8];
${buildAtmosphereUniformSnippet()}

vec3 hwApplyLinearFog(vec3 baseCol, float dist) {
  if (uFogEnd <= uFogStart || uFogEnd >= 99990.0) return baseCol;
  float f = clamp((dist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);
  return mix(baseCol, uFogColor, f);
}

// Exact layer mapping into uMaterialArray (17 real Roblox PlatformContent textures).
int hwMaterialTexLayer(int matId) {
  if (matId == 2) return 2;   // concrete
  if (matId == 3) return 15;  // wood
  if (matId == 4) return 16;  // woodplanks
  if (matId == 5) return 0;   // brick
  if (matId == 6) return 1;   // cobblestone
  if (matId == 7) return 11;  // metal
  if (matId == 8) return 6;   // foil
  if (matId == 9) return 14;  // slate
  if (matId == 10) return 10; // marble
  if (matId == 11) return 8;  // grass
  if (matId == 12) return 13; // sand
  if (matId == 15) return 9;  // ice
  if (matId == 16) return 5;  // fabric
  if (matId == 17) return 3;  // corrodedmetal
  if (matId == 18) return 4;  // diamondplate
  if (matId == 19) return 7;  // granite
  if (matId == 20) return 12; // pebble
  return -1;
}

vec3 hwSampleTriplanarMat(vec3 wp, vec3 blend, int layer, float scale) {
  float fl = float(layer);
  vec3 tx = texture(uMaterialArray, vec3(wp.zy * scale, fl)).rgb;
  vec3 ty = texture(uMaterialArray, vec3(wp.xz * scale, fl)).rgb;
  vec3 tz = texture(uMaterialArray, vec3(wp.xy * scale, fl)).rgb;
  return tx * blend.x + ty * blend.y + tz * blend.z;
}

float hwSamplePartShadow(vec4 lightPos, vec3 n, vec3 sunDir) {
  if (uHasShadows == 0) return 1.0;
  vec3 proj = (lightPos.xyz / max(lightPos.w, 1e-5)) * 0.5 + 0.5;
  vec2 uv = proj.xy;
  if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0 || proj.z <= 0.0 || proj.z >= 1.0) {
    return 1.0;
  }
  float curDepth = proj.z;
  float ndl = max(dot(n, sunDir), 0.0);
  float bias = max(0.0022 * (1.0 - ndl), 0.00075);
  vec2 texel = (vec2(1.0) / vec2(textureSize(uShadowMap, 0))) * mix(0.35, 3.0, clamp(uShadowSoftness, 0.0, 1.0));
  float shadow = 0.0;
  for (int x = -1; x <= 1; x++) {
    for (int y = -1; y <= 1; y++) {
      float pcfDepth = texture(uShadowMap, uv + vec2(float(x), float(y)) * texel).r;
      shadow += (curDepth - bias > pcfDepth) ? 0.0 : 1.0;
    }
  }
  float edge = smoothstep(0.0, 0.06, min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y)));
  return mix(1.0, shadow / 9.0, edge);
}

vec3 hwAcesToneMap(vec3 x) {
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;
  return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
  vec3 col = uColor;
  if (uUseTex == 1) {
    vec4 t = texture(uMeshTex, vUv);
    if (t.a < 0.05) discard;
    col = t.rgb;
  } else if (uUseTex == 2) {
    vec4 t = texture(uMeshTex, vUv);
    col = mix(col, t.rgb, t.a);
  }
  vec3 n = normalize(vNorm);
  vec3 toCam = uCamPos - vWorldPos;
  float dist = length(toCam);
  vec3 viewDir = toCam / max(dist, 1e-4);

  // Studs on top face when enabled by host (honors BasePart.TopSurface and part-local orientation).
  if (vLocalNorm.y > 0.7 && uTopStuds == 1) {
    // studs.png is a 2x2 stud tile (128x128 from studs.dds) -> 0.5 UV per stud in part-local XZ
    float s = texture(uStudTex, vStudUv).r;
    float modFactor = mix(0.68, 1.32, s);
    float fade = 1.0 - smoothstep(140.0, 260.0, dist);
    col *= mix(1.0, modFactor, fade);
  }
  if (vLocalNorm.y > 0.7 && uTopDecal == 1) {
    vec4 d = texture(uDecalTex, vUv);
    col = mix(col, d.rgb, d.a);
  }
  if (uUnlit == 1) {
    fragColor = vec4(col, uAlpha);
    return;
  }

  // Per-material PBR parameters driven by real Roblox diffuse textures.
  float roughness = 0.55;
  float metallic = 0.0;
  float specBoost = 1.0;
  float fresnelStrength = 0.0;
  float detailFade = 1.0 - smoothstep(95.0, 240.0, dist);

  vec3 blend = pow(abs(n), vec3(4.0));
  blend /= max(blend.x + blend.y + blend.z, 1e-4);

  int texLayer = hwMaterialTexLayer(uMaterialId);
  if (texLayer >= 0) {
    // Authentic Roblox stud tiling scale: 0.125 = 8 studs per texture tile.
    vec3 texRgb = hwSampleTriplanarMat(vWorldPos, blend, texLayer, 0.125);
    float luma = dot(texRgb, vec3(0.299, 0.587, 0.114));
    vec3 neutralTex = mix(vec3(luma), texRgb, 0.45);
    vec3 texMod = clamp(vec3(1.0) + (neutralTex - vec3(0.5)) * 1.4, 0.25, 1.75);
    col *= mix(vec3(1.0), texMod, detailFade);
  }

  if (uMaterialId == 1) {
    // SmoothPlastic
    roughness = 0.28;
    specBoost = 1.2;
  } else if (uMaterialId == 2) {
    // Concrete / Asphalt / Pavement
    roughness = 0.88;
    specBoost = 0.35;
  } else if (uMaterialId == 3 || uMaterialId == 4) {
    // Wood / WoodPlanks
    roughness = 0.72;
    specBoost = 0.55;
  } else if (uMaterialId == 5) {
    // Brick
    roughness = 0.84;
    specBoost = 0.4;
  } else if (uMaterialId == 6) {
    // Cobblestone
    roughness = 0.86;
    specBoost = 0.42;
  } else if (uMaterialId == 7) {
    // Metal
    roughness = 0.32;
    metallic = 0.72;
    specBoost = 1.65;
    fresnelStrength = 0.38;
  } else if (uMaterialId == 8) {
    // Foil
    roughness = 0.22;
    metallic = 0.85;
    specBoost = 2.0;
    fresnelStrength = 0.5;
  } else if (uMaterialId == 9) {
    // Slate
    roughness = 0.82;
    specBoost = 0.5;
  } else if (uMaterialId == 10) {
    // Marble
    roughness = 0.24;
    specBoost = 1.35;
    fresnelStrength = 0.22;
  } else if (uMaterialId == 11) {
    // Grass / LeafyGrass
    roughness = 0.9;
    specBoost = 0.22;
  } else if (uMaterialId == 12) {
    // Sand / Salt / Snow / Mud / Ground
    roughness = 0.92;
    specBoost = 0.25;
  } else if (uMaterialId == 13) {
    // Neon (bright self-lit emissive boost)
    vec3 neonLin = pow(max(col, vec3(0.0)), vec3(2.2)) * 1.48;
    vec3 glow = pow(clamp(hwAcesToneMap(neonLin), 0.0, 1.0), vec3(1.0 / 2.2));
    glow = hwApplyAtmosphereFog(glow, dist, -viewDir);
    glow = hwApplyLinearFog(glow, dist);
    fragColor = vec4(glow, uAlpha);
    return;
  } else if (uMaterialId == 14) {
    // Glass / ForceField
    roughness = 0.12;
    specBoost = 1.9;
    fresnelStrength = 0.62;
  } else if (uMaterialId == 15) {
    // Ice / Glacier
    roughness = 0.16;
    specBoost = 1.75;
    fresnelStrength = 0.48;
  } else if (uMaterialId == 16) {
    // Fabric / Carpet / Cardboard
    roughness = 0.94;
    specBoost = 0.15;
  } else if (uMaterialId == 17) {
    // CorrodedMetal
    roughness = 0.68;
    metallic = 0.48;
    specBoost = 0.85;
    fresnelStrength = 0.22;
  } else if (uMaterialId == 18) {
    // DiamondPlate
    roughness = 0.36;
    metallic = 0.75;
    specBoost = 1.6;
    fresnelStrength = 0.36;
  } else if (uMaterialId == 19) {
    // Granite / Rock / Limestone / Basalt / Sandstone / CrackedLava
    roughness = 0.80;
    specBoost = 0.52;
  } else if (uMaterialId == 20) {
    // Pebble
    roughness = 0.88;
    specBoost = 0.35;
  }

  // Convert albedo from sRGB to linear before lighting.
  col = pow(max(col, vec3(0.0)), vec3(2.2));

  vec3 sun = normalize(uSunDir);
  float ndl = dot(n, sun);
  float diff = uLightingSoft == 1 ? max(ndl * 0.5 + 0.5, 0.0) * 0.85 : max(ndl, 0.0);
  float shadow = hwSamplePartShadow(vLightPos, n, sun);

  float hemi = n.y * 0.5 + 0.5;
  vec3 ambG = pow(max(uAmbientGround, vec3(0.0)), vec3(2.2));
  vec3 ambS = pow(max(uAmbientSky, vec3(0.0)), vec3(2.2));
  vec3 ambTint = pow(max(uShadowColor, vec3(0.0)), vec3(2.2));
  vec3 ambient = mix(ambG, ambS, hemi);

  vec3 halfDir = normalize(sun + viewDir);
  float specPower = mix(64.0, 10.0, roughness);
  if (uLightingSoft == 1) specPower *= 0.72;
  float specGain = (0.06 + uSpecularScale * 0.24) * specBoost;
  float spec = pow(max(dot(n, halfDir), 0.0), specPower) * specGain;

  float lightScale = clamp(uBrightness, 0.0, 10.0) * 0.45;
  vec3 diffuseColor = col * (1.0 - metallic * 0.45);
  vec3 specTint = mix(uSunColor, col * uSunColor, metallic * 0.65);
  vec3 shadowAmbient = mix(ambient * ambTint, ambient, shadow);
  vec3 lit = diffuseColor * (shadowAmbient + uSunColor * diff * shadow * lightScale) + specTint * spec * shadow;

  for (int i = 0; i < 8; i++) {
    if (i >= uLightCount) break;
    vec3 lPos = uLightPosRange[i].xyz;
    float lRange = max(uLightPosRange[i].w, 0.01);
    vec3 toLight = lPos - vWorldPos;
    float lDist = length(toLight);
    if (lDist >= lRange) continue;
    vec3 lDir = toLight / max(lDist, 1e-4);
    float normDist = lDist / lRange;
    float atten = (1.0 - normDist);
    atten = atten * atten;
    float coneCos = uLightDirCone[i].w;
    if (coneCos > -1.5) {
      vec3 spotFwd = normalize(uLightDirCone[i].xyz);
      float cd = dot(-lDir, spotFwd);
      float outerCos = coneCos;
      float innerCos = mix(outerCos, 1.0, 0.25);
      atten *= smoothstep(outerCos, innerCos, cd);
    }
    if (atten <= 0.001) continue;
    vec3 lCol = uLightColorBright[i].rgb * uLightColorBright[i].a;
    float lNdl = max(dot(n, lDir), 0.0);
    vec3 lHalf = normalize(lDir + viewDir);
    float lSpec = pow(max(dot(n, lHalf), 0.0), specPower) * specGain;
    lit += (diffuseColor * lNdl + mix(lCol, col * lCol, metallic * 0.5) * lSpec) * lCol * atten;
  }

  float reflAmt = clamp(uReflectance, 0.0, 1.0);
  if (fresnelStrength > 0.001 || reflAmt > 0.001) {
    vec3 R = reflect(-viewDir, n);
    vec3 skyCol;
    if (uHasSky == 1) {
      skyCol = pow(max(texture(uSky, R).rgb, vec3(0.0)), vec3(2.2));
    } else {
      float skyH = clamp(R.y * 0.5 + 0.5, 0.0, 1.0);
      skyCol = mix(uAmbientGround * 1.15 + vec3(0.18), uAmbientSky * 1.25 + vec3(0.12, 0.24, 0.42), smoothstep(0.38, 0.95, skyH));
    }
    float fresnel = pow(1.0 - max(dot(n, viewDir), 0.0), 4.0) * fresnelStrength;
    float reflBlend = clamp(max(fresnel, reflAmt * 0.85), 0.0, 0.9);
    lit = mix(lit, skyCol, reflBlend);
  }

  lit = hwAcesToneMap(lit);
  lit = pow(clamp(lit, 0.0, 1.0), vec3(1.0 / 2.2));
  lit = hwApplyAtmosphereFog(lit, dist, -viewDir);
  lit = hwApplyLinearFog(lit, dist);
  fragColor = vec4(lit, uAlpha);
}`;

const LINE_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
uniform mat4 uVP;
uniform mat4 uModel;
void main() {
  gl_Position = uVP * uModel * vec4(aPos, 1.0);
}`;

const LINE_FS = `#version 300 es
precision highp float;
out vec4 fragColor;
uniform vec4 uColor;
void main() {
  fragColor = uColor;
}`;

const DECAL_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;
uniform mat4 uVP;
uniform mat4 uModel;
uniform vec2 uUvScale;
uniform vec2 uUvOffset;
out vec2 vUv;
out vec3 vNorm;
out vec3 vWorldPos;
void main() {
  vUv = aUv * uUvScale + uUvOffset;
  vec4 wp = uModel * vec4(aPos, 1.0);
  vWorldPos = wp.xyz;
  vNorm = normalize(mat3(uModel) * vec3(0.0, 0.0, 1.0));
  gl_Position = uVP * wp;
}`;

const DECAL_FS = `#version 300 es
precision highp float;
in vec2 vUv;
in vec3 vNorm;
in vec3 vWorldPos;
out vec4 fragColor;
uniform sampler2D uTex;
uniform float uAlpha;
uniform int uUseTex;
uniform vec4 uSolidColor;
uniform vec3 uCamPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uAmbientSky;
uniform vec3 uAmbientGround;
uniform float uBrightness;
uniform float uFogStart;
uniform float uFogEnd;
uniform vec3 uFogColor;

vec3 hwDecalAces(vec3 x) {
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;
  return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
  if (uUseTex == 1) {
    vec4 t = texture(uTex, vUv);
    float a = t.a * uAlpha;
    if (a < 0.01) discard;
    vec3 lin = pow(max(t.rgb, vec3(0.0)), vec3(2.2));
    vec3 n = normalize(vNorm);
    vec3 sun = normalize(uSunDir);
    float diff = max(dot(n, sun), 0.0);
    float hemi = n.y * 0.5 + 0.5;
    vec3 ambG = pow(max(uAmbientGround, vec3(0.0)), vec3(2.2));
    vec3 ambS = pow(max(uAmbientSky, vec3(0.0)), vec3(2.2));
    vec3 ambient = mix(ambG, ambS, hemi);
    float lightScale = clamp(uBrightness, 0.0, 10.0) * 0.45;
    vec3 lit = lin * (ambient + uSunColor * diff * lightScale);
    lit = pow(clamp(hwDecalAces(lit), 0.0, 1.0), vec3(1.0 / 2.2));
    if (uFogEnd > uFogStart && uFogEnd < 99990.0) {
      float dist = length(uCamPos - vWorldPos);
      float f = clamp((dist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);
      lit = mix(lit, uFogColor, f);
    }
    fragColor = vec4(lit, a);
  } else {
    fragColor = vec4(uSolidColor.rgb, uSolidColor.a * uAlpha);
  }
}`;

const OVERLAY_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec2 aPos;
void main() {
  gl_Position = vec4(aPos, 0.0, 1.0);
}`;

const OVERLAY_FS = `#version 300 es
precision highp float;
out vec4 fragColor;
uniform vec4 uColor;
void main() {
  fragColor = uColor;
}`;

const PIVOT_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;
out vec2 vUv;
void main() {
  vUv = aUv;
  gl_Position = vec4(aPos, 0.0, 1.0);
}`;

const PIVOT_FS = `#version 300 es
precision highp float;
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uTex;
uniform vec3 uTint;
void main() {
  vec4 t = texture(uTex, vUv);
  if (t.a < 0.01) discard;
  fragColor = vec4(t.rgb * uTint, t.a);
}`;

// Screen-space expanded quad edges so selection outlines are crisp & thick (>1px) in WebGL2.
const THICK_LINE_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aP0;
layout(location = 1) in vec3 aP1;
layout(location = 2) in float aEnd;
layout(location = 3) in float aSide;
uniform mat4 uVP;
uniform mat4 uModel;
uniform vec2 uViewport;
uniform float uThicknessPx;
void main() {
  vec4 c0 = uVP * uModel * vec4(aP0, 1.0);
  vec4 c1 = uVP * uModel * vec4(aP1, 1.0);
  const float nearW = 0.05;
  if (c0.w < nearW && c1.w < nearW) {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    return;
  }
  if (c0.w < nearW) {
    float t = (nearW - c0.w) / max(1e-5, c1.w - c0.w);
    c0 = mix(c0, c1, t);
  } else if (c1.w < nearW) {
    float t = (nearW - c1.w) / max(1e-5, c0.w - c1.w);
    c1 = mix(c1, c0, t);
  }
  vec2 s0 = (c0.xy / c0.w) * 0.5 * uViewport;
  vec2 s1 = (c1.xy / c1.w) * 0.5 * uViewport;
  vec2 delta = s1 - s0;
  float len = length(delta);
  vec2 dir = len > 1e-4 ? delta / len : vec2(1.0, 0.0);
  vec2 norm = vec2(-dir.y, dir.x);
  vec4 c = mix(c0, c1, aEnd);
  vec2 offsetPx = norm * aSide * (uThicknessPx * 0.5);
  c.xy += (offsetPx * 2.0 / max(uViewport, vec2(1.0))) * c.w;
  gl_Position = c;
}`;

const THICK_LINE_FS = `#version 300 es
precision highp float;
out vec4 fragColor;
uniform vec4 uColor;
void main() {
  fragColor = uColor;
}`;

const TERRAIN_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec3 aColor;
uniform mat4 uVP;
uniform mat4 uLightVP;
out vec3 vNorm;
out vec3 vColor;
out vec3 vWorldPos;
out vec4 vLightPos;
void main() {
  vWorldPos = aPos;
  vNorm = aNorm;
  vColor = aColor;
  vLightPos = uLightVP * vec4(aPos, 1.0);
  gl_Position = uVP * vec4(aPos, 1.0);
}`;

const TERRAIN_FS = `#version 300 es
precision highp float;
in vec3 vNorm;
in vec3 vColor;
in vec3 vWorldPos;
in vec4 vLightPos;
out vec4 fragColor;
uniform vec3 uCamPos;
uniform float uSeaLevel;
uniform int uHasSea;
uniform float uTime;
uniform vec3 uAmbientSky;
uniform vec3 uAmbientGround;
uniform float uBrightness;
uniform int uHasShadows;
uniform float uShadowSoftness;
uniform vec3 uShadowColor;
uniform float uFogStart;
uniform float uFogEnd;
uniform vec3 uFogColor;
uniform sampler2D uShadowMap;
uniform highp sampler2DArray uMaterialArray;
${buildAtmosphereUniformSnippet()}

vec3 hwApplyTerrainLinearFog(vec3 baseCol, float dist) {
  if (uFogEnd <= uFogStart || uFogEnd >= 99990.0) return baseCol;
  float f = clamp((dist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);
  return mix(baseCol, uFogColor, f);
}

vec3 hwSampleTerrainTriplanar(vec3 wp, vec3 blend, int layer, float scale) {
  float fl = float(layer);
  vec3 tx = texture(uMaterialArray, vec3(wp.zy * scale, fl)).rgb;
  vec3 ty = texture(uMaterialArray, vec3(wp.xz * scale, fl)).rgb;
  vec3 tz = texture(uMaterialArray, vec3(wp.xy * scale, fl)).rgb;
  return tx * blend.x + ty * blend.y + tz * blend.z;
}

float hwSampleTerrainShadow(vec4 lightPos, vec3 n, vec3 sunDir) {
  if (uHasShadows == 0) return 1.0;
  vec3 proj = (lightPos.xyz / max(lightPos.w, 1e-5)) * 0.5 + 0.5;
  vec2 uv = proj.xy;
  if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0 || proj.z <= 0.0 || proj.z >= 1.0) {
    return 1.0;
  }
  float curDepth = proj.z;
  float ndl = max(dot(n, sunDir), 0.0);
  float bias = max(0.0025 * (1.0 - ndl), 0.0009);
  vec2 texel = (vec2(1.0) / vec2(textureSize(uShadowMap, 0))) * mix(0.35, 3.0, clamp(uShadowSoftness, 0.0, 1.0));
  float shadow = 0.0;
  for (int x = -1; x <= 1; x++) {
    for (int y = -1; y <= 1; y++) {
      float pcfDepth = texture(uShadowMap, uv + vec2(float(x), float(y)) * texel).r;
      shadow += (curDepth - bias > pcfDepth) ? 0.0 : 1.0;
    }
  }
  float edge = smoothstep(0.0, 0.06, min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y)));
  return mix(1.0, shadow / 9.0, edge);
}

vec3 hwTerrainAces(vec3 x) {
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;
  return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

float hwCaustic(vec2 p, float t) {
  vec2 p1 = p * 0.22 + vec2(t * 0.28, -t * 0.19);
  vec2 p2 = p * 0.31 + vec2(-t * 0.21, t * 0.26);
  float n1 = sin(p1.x * 3.1 + sin(p1.y * 2.7 + t * 0.9));
  float n2 = cos(p2.y * 3.4 - sin(p2.x * 2.9 - t * 0.7));
  float c = abs(n1 + n2) * 0.5;
  return pow(1.0 - clamp(c, 0.0, 1.0), 4.0);
}

void main() {
  vec3 n = normalize(vNorm);
  vec3 sun = normalize(uSunDir);
  vec3 viewDir = normalize(uCamPos - vWorldPos);
  float dist = length(uCamPos - vWorldPos);

  // Triplanar sampling from real Roblox material texture array (zero procedural noise).
  vec3 blend = pow(abs(n), vec3(4.0));
  blend /= max(blend.x + blend.y + blend.z, 1e-4);
  float tScale = 0.08;

  // Pick dominant real material layer from vertex color tint:
  // grass=8, sand=13, slate=14, granite=7, cobblestone=1, ice=9, brick=0, woodplanks=16, pebble=12, concrete=2
  float slope = smoothstep(0.18, 0.55, 1.0 - n.y);
  int flatLayer = 8; // grass
  float maxC = max(vColor.r, max(vColor.g, vColor.b));
  float minC = min(vColor.r, min(vColor.g, vColor.b));
  float sat = maxC - minC;
  if (vColor.b > vColor.r + 0.08 && vColor.b > vColor.g + 0.04) {
    flatLayer = 9; // ice
  } else if (vColor.r > vColor.g * 1.05 && vColor.g > vColor.b * 1.12 && vColor.r > 0.55) {
    flatLayer = 13; // sand
  } else if (vColor.g > vColor.r + 0.04 && vColor.g > vColor.b + 0.04) {
    flatLayer = 8; // grass
  } else if (sat < 0.09 && maxC > 0.55) {
    flatLayer = 2; // concrete
  } else if (sat < 0.09) {
    flatLayer = 12; // pebble
  } else if (vColor.r > vColor.g + 0.14 && vColor.r > vColor.b + 0.14) {
    flatLayer = 0; // brick
  } else if (vColor.r > vColor.g && vColor.g > vColor.b && sat >= 0.09) {
    flatLayer = 16; // woodplanks
  } else {
    flatLayer = 1; // cobblestone
  }

  vec3 flatTex = hwSampleTerrainTriplanar(vWorldPos, blend, flatLayer, tScale);
  vec3 slateTex = hwSampleTerrainTriplanar(vWorldPos, blend, 14, tScale);
  vec3 graniteTex = hwSampleTerrainTriplanar(vWorldPos, blend, 7, tScale * 0.75);
  vec3 cliffTex = mix(slateTex, graniteTex, 0.45);
  vec3 matTex = mix(flatTex, cliffTex, slope);

  float texLuma = dot(matTex, vec3(0.299, 0.587, 0.114));
  vec3 neutralTex = mix(vec3(texLuma), matTex, 0.55);
  vec3 flatAlbedo = vColor * clamp(vec3(1.0) + (neutralTex - vec3(0.5)) * 1.35, 0.30, 1.65);
  vec3 albedo = mix(flatAlbedo, mix(vColor * 0.80, cliffTex, 0.55), slope * 0.85);
  float specStr = 0.04;

  // Wet shoreline darkening within 1.8 studs of sea level.
  if (uHasSea == 1) {
    float seaDist = abs(vWorldPos.y - uSeaLevel);
    float wet = 1.0 - smoothstep(0.0, 1.8, seaDist);
    albedo *= mix(1.0, 0.62, wet);
    specStr = mix(specStr, 0.28, wet);
  }

  // Convert albedo from sRGB to linear before lighting.
  albedo = pow(max(albedo, vec3(0.0)), vec3(2.2));

  float diff = max(dot(n, sun), 0.0);
  float shadow = hwSampleTerrainShadow(vLightPos, n, sun);
  float hemi = n.y * 0.5 + 0.5;
  vec3 ambG = pow(max(uAmbientGround, vec3(0.0)), vec3(2.2));
  vec3 ambS = pow(max(uAmbientSky, vec3(0.0)), vec3(2.2));
  vec3 ambTint = pow(max(uShadowColor, vec3(0.0)), vec3(2.2));
  vec3 ambient = mix(ambG, ambS, hemi);
  vec3 hVec = normalize(sun + viewDir);
  float spec = pow(max(dot(n, hVec), 0.0), 42.0) * specStr;
  vec3 shadowAmbient = mix(ambient * ambTint, ambient, shadow);
  vec3 lit = albedo * (shadowAmbient + uSunColor * diff * shadow * clamp(uBrightness, 0.0, 10.0) * 0.45) + uSunColor * spec * shadow;

  // Underwater turquoise absorption and animated caustics below sea level.
  if (uHasSea == 1 && vWorldPos.y < uSeaLevel) {
    float depth = uSeaLevel - vWorldPos.y;
    float absorb = 1.0 - exp(-depth * 0.11);
    vec3 deepTint = vec3(0.05, 0.34, 0.46);
    float cMask = exp(-depth * 0.09) * smoothstep(-0.1, 0.7, n.y);
    float caustic = hwCaustic(vWorldPos.xz, uTime) * cMask;
    lit += vec3(0.24, 0.56, 0.62) * caustic * 0.42;
    lit = mix(lit, deepTint, clamp(absorb, 0.0, 0.78));
  }

  lit = hwTerrainAces(lit);
  lit = pow(clamp(lit, 0.0, 1.0), vec3(1.0 / 2.2));
  // Atmospheric horizon fog blending distant terrain gently into the sky horizon.
  lit = hwApplyAtmosphereFog(lit, dist, -viewDir);
  lit = hwApplyTerrainLinearFog(lit, dist);

  fragColor = vec4(lit, 1.0);
}`;

const WATER_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec2 aXZ;
uniform mat4 uVP;
uniform float uWorldSize;
uniform float uSeaLevel;
uniform float uTime;
out vec3 vWorldPos;
out vec2 vUv;
void main() {
  vec2 xz = aXZ * uWorldSize;
  float w1 = sin(xz.x * 0.17 + xz.y * 0.11 + uTime * 1.35) * 0.14;
  float w2 = sin(xz.x * -0.13 + xz.y * 0.21 + uTime * 1.05) * 0.10;
  float w3 = sin(xz.x * 0.29 - xz.y * 0.19 + uTime * 1.95) * 0.05;
  vec3 wp = vec3(xz.x, uSeaLevel + w1 + w2 + w3, xz.y);
  vWorldPos = wp;
  vUv = aXZ + 0.5;
  gl_Position = uVP * vec4(wp, 1.0);
}`;

const WATER_FS = `#version 300 es
precision highp float;
in vec3 vWorldPos;
in vec2 vUv;
out vec4 fragColor;
uniform vec3 uCamPos;
uniform float uSeaLevel;
uniform float uTime;
uniform int uHasSky;
uniform samplerCube uSky;
uniform int uHasTerrainHeight;
uniform sampler2D uTerrainHeightTex;
uniform float uFogStart;
uniform float uFogEnd;
uniform vec3 uFogColor;
${buildAtmosphereUniformSnippet()}

vec3 hwApplyWaterLinearFog(vec3 baseCol, float dist) {
  if (uFogEnd <= uFogStart || uFogEnd >= 99990.0) return baseCol;
  float f = clamp((dist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);
  return mix(baseCol, uFogColor, f);
}

float hwWaveSample(vec2 p, vec2 dir, float freq, float speed, float t) {
  return sin(dot(p, dir) * freq + t * speed);
}

void main() {
  vec2 p = vWorldPos.xz;
  // 4-directional animated wave gradient in world space.
  vec2 d1 = normalize(vec2(0.84, 0.54));
  vec2 d2 = normalize(vec2(-0.56, 0.83));
  vec2 d3 = normalize(vec2(0.28, -0.96));
  vec2 d4 = normalize(vec2(-0.91, -0.41));

  float c1 = cos(dot(p, d1) * 0.24 + uTime * 1.55);
  float c2 = cos(dot(p, d2) * 0.37 + uTime * 1.92);
  float c3 = cos(dot(p, d3) * 0.61 + uTime * 2.45);
  float c4 = cos(dot(p, d4) * 1.13 + uTime * 3.15);

  vec2 grad =
    d1 * c1 * 0.075 +
    d2 * c2 * 0.060 +
    d3 * c3 * 0.042 +
    d4 * c4 * 0.024;
  vec3 N = normalize(vec3(-grad.x, 1.0, -grad.y));

  vec3 V = normalize(uCamPos - vWorldPos);
  vec3 sun = normalize(uSunDir);
  float dist = length(uCamPos - vWorldPos);

  // Sample terrain height encoded in RGBA8: (h + 64) / 192.
  float depth = 8.0;
  float shoreAlpha = 1.0;
  float foam = 0.0;
  if (uHasTerrainHeight == 1) {
    float rawH = texture(uTerrainHeightTex, clamp(vUv, 0.0, 1.0)).r;
    float terrainH = rawH * 192.0 - 64.0;
    float signedDepth = uSeaLevel - terrainH;
    if (signedDepth < -0.20) {
      discard;
    }
    depth = max(0.0, signedDepth);
    shoreAlpha = smoothstep(-0.20, 0.35, signedDepth);
    float crest =
      hwWaveSample(p, d1, 0.55, 2.2, uTime) * 0.5 +
      hwWaveSample(p, d2, 0.85, -1.9, uTime) * 0.5;
    float foamBand = 1.0 - smoothstep(0.05, 1.95 + crest * 0.45, depth);
    float foamLine = 1.0 - smoothstep(0.0, 0.55, abs(depth - (0.55 + crest * 0.35)));
    foam = clamp(foamBand * 0.72 + foamLine * 0.48, 0.0, 1.0);
  }

  // Shallow turquoise to deep ocean blue blend.
  vec3 shallowCol = vec3(0.12, 0.56, 0.72);
  vec3 deepCol = vec3(0.03, 0.20, 0.36);
  float depthMix = clamp(1.0 - exp(-depth * 0.14), 0.0, 1.0);
  vec3 waterCol = mix(shallowCol, deepCol, depthMix);

  // Real sky512 cubemap reflection weighted by Schlick Fresnel (F0 = 0.03).
  vec3 R = reflect(-V, N);
  vec3 skyRefl;
  if (uHasSky == 1) {
    skyRefl = texture(uSky, R).rgb;
  } else {
    float h = clamp(R.y * 0.5 + 0.5, 0.0, 1.0);
    skyRefl = mix(vec3(0.86, 0.92, 0.97), vec3(0.42, 0.65, 0.91), smoothstep(0.42, 0.95, h));
  }
  float F0 = 0.03;
  float fresnel = F0 + (1.0 - F0) * pow(1.0 - max(dot(N, V), 0.0), 4.0);
  vec3 col = mix(waterCol, skyRefl, clamp(fresnel, 0.0, 0.88));

  // Crisp directional sun specular sparkle matching TERRAIN_FS sun vector.
  vec3 H = normalize(sun + V);
  float ndh = max(dot(N, H), 0.0);
  float specBroad = pow(ndh, 48.0) * 0.38;
  float specSharp = pow(ndh, 240.0) * 1.15;
  col += uSunColor * (specBroad + specSharp);

  // White shoreline foam crests.
  vec3 foamCol = vec3(0.92, 0.96, 0.99);
  col = mix(col, foamCol, foam * 0.82);

  // Atmospheric horizon fog matching TERRAIN_FS.
  col = hwApplyAtmosphereFog(col, dist, -V);
  col = hwApplyWaterLinearFog(col, dist);

  float alpha = clamp(mix(0.42, 0.88, fresnel) + foam * 0.14, 0.42, 0.88) * shoreAlpha;
  fragColor = vec4(col, alpha);
}`;

function buildWaterPlaneData(segments: number): Float32Array {
  const n = Math.max(1, segments);
  const out = new Float32Array(n * n * 6 * 2);
  let k = 0;
  for (let iz = 0; iz < n; iz++) {
    const z0 = iz / n - 0.5;
    const z1 = (iz + 1) / n - 0.5;
    for (let ix = 0; ix < n; ix++) {
      const x0 = ix / n - 0.5;
      const x1 = (ix + 1) / n - 0.5;
      out[k++] = x0; out[k++] = z0;
      out[k++] = x0; out[k++] = z1;
      out[k++] = x1; out[k++] = z1;
      out[k++] = x0; out[k++] = z0;
      out[k++] = x1; out[k++] = z1;
      out[k++] = x1; out[k++] = z0;
    }
  }
  return out;
}

export function createStudioWebGLViewport(
  canvas: HTMLCanvasElement,
  callbacks: GlViewportCallbacks,
): StudioWebGLViewportHandle {
  const gl =
    canvas.getContext('webgl2', {
      antialias: true,
      alpha: false,
      depth: true,
      preserveDrawingBuffer: false,
      desynchronized: true,
      powerPreference: 'high-performance',
    }) ||
    canvas.getContext('webgl2', {
      antialias: true,
      alpha: false,
      depth: true,
      preserveDrawingBuffer: false,
      powerPreference: 'high-performance',
    }) ||
    canvas.getContext('webgl2', {
      antialias: false,
      alpha: false,
      depth: true,
      preserveDrawingBuffer: false,
    }) ||
    canvas.getContext('webgl2');

  const cam: GlCameraState = { ...DEFAULT_CAM };
  const renderOpts: Required<ViewportRenderOptions> = {
    wireframe: false,
    showGrid: false,
    gridSize: 4,
    boundingBoxes: false,
    selectionStyle: 'outline',
    showWelds: false,
    showViewSelector: true,
    snapMoveEnabled: true,
    snapMoveStep: 1,
    snapRotateEnabled: true,
    snapRotateStep: 45,
    collisionsEnabled: false,
    localSpace: false,
    pivotEditMode: false,
    projection: 'perspective',
    fovDeg: 70,
    lockedPartIds: new Set<number>(),
    lockModeActive: false,
  };

  const getBasis = () => {
    const cp = Math.cos(cam.pitch);
    const sp = Math.sin(cam.pitch);
    const sy = Math.sin(cam.yaw);
    const cy = Math.cos(cam.yaw);
    // Natural FPS/Studio free-look: yaw=0 looks along -Z, +yaw turns right
    const forward: Vec3 = norm3({ x: sy * cp, y: sp, z: -cy * cp });
    const right: Vec3 = norm3(cross3(forward, { x: 0, y: 1, z: 0 }));
    const up: Vec3 = cross3(right, forward);
    return { forward, right, up };
  };

  if (!gl) {
    return {
      render: () => {},
      pickPartsInScreenRect: () => [],
      orbit: () => {},
      move: () => {},
      zoom: () => {},
      focusPart: () => {},
      focusSelection: () => false,
      focusScene: () => false,
      resetCamera: () => {},
      isAnimating: () => false,
      markDirty: () => {},
      raycastGround: () => ({ x: 0, y: 0.5, z: 0 }),
      raycastSurface: () => ({ x: 0, y: 0, z: 0, nx: 0, ny: 1, nz: 0, hitId: 0 }),
      getCameraState: () => ({ ...cam }),
      setCameraState: (partial: Partial<GlCameraState>) => {
        if (partial.x !== undefined && Number.isFinite(partial.x)) cam.x = partial.x;
        if (partial.y !== undefined && Number.isFinite(partial.y)) cam.y = partial.y;
        if (partial.z !== undefined && Number.isFinite(partial.z)) cam.z = partial.z;
        if (partial.yaw !== undefined && Number.isFinite(partial.yaw)) cam.yaw = partial.yaw;
        if (partial.pitch !== undefined && Number.isFinite(partial.pitch)) {
          cam.pitch = clamp(partial.pitch, -ORBIT_PITCH_LIMIT, ORBIT_PITCH_LIMIT);
        }
      },
      getStats: () => ({ backend: 'unavailable', drawCalls: 0, partCount: 0 }),
      setPartMesh: () => {},
      clearPartMeshes: () => {},
      setCustomPartGeometry: () => {},
      setTerrainEngine: () => {},
      setTerrainBrush: () => {},
      setSkyboxFaces: () => {},
      setPartDecal: () => {},
      setPartDecals: () => {},
      removePartDecal: () => {},
      setHoveredFace: () => {},
      setLuauAdornments: () => {},
      setSceneLights: () => {},
      setConstraintLinks: () => {},
      setPartPivotOffset: () => {},
      getPartPivotOffset: () => null,
      setLightingOverrides: () => {},
      getLightingState: () => resolveStudioLightingFx(),
      hitTestViewSelector: () => null,
      snapCameraToFace: () => {},
      toggleLocalSpace: () => {
        const next = !renderOpts.localSpace;
        renderOpts.localSpace = next;
        callbacks.onLocalSpaceChange?.(next);
        return next;
      },
      setRenderOptions: (partial: Partial<ViewportRenderOptions>) => {
        Object.assign(renderOpts, partial);
        if (partial.lockedPartIds !== undefined) {
          renderOpts.lockedPartIds = new Set(partial.lockedPartIds);
        }
      },
      getRenderOptions: () => ({
        ...renderOpts,
        lockedPartIds: new Set(renderOpts.lockedPartIds),
      }),
      captureScreenshot: () => null,
      destroy: () => {},
    };
  }

  const skyProg = createProgram(gl, SKY_VS, SKY_FS);
  const shadowProg = createProgram(gl, SHADOW_VS, SHADOW_FS);
  const partProg = createProgram(gl, PART_VS, PART_FS);
  const lineProg = createProgram(gl, LINE_VS, LINE_FS);
  const overlayProg = createProgram(gl, OVERLAY_VS, OVERLAY_FS);
  const pivotProg = createProgram(gl, PIVOT_VS, PIVOT_FS);
  const thickLineProg = createProgram(gl, THICK_LINE_VS, THICK_LINE_FS);
  const terrainProg = createProgram(gl, TERRAIN_VS, TERRAIN_FS);
  const waterProg = createProgram(gl, WATER_VS, WATER_FS);
  const decalProg = createProgram(gl, DECAL_VS, DECAL_FS);

  // Unit face quad ([-0.5, 0.5] x [-0.5, 0.5] at z=0) for per-part decals and hovered-face highlight.
  // UNPACK_FLIP_Y_WEBGL is false, so v=0 is the top row of PNG textures and maps to y=+0.5.
  const decalQuadData = new Float32Array([
    -0.5, -0.5, 0,  0, 1,
     0.5, -0.5, 0,  1, 1,
     0.5,  0.5, 0,  1, 0,
    -0.5, -0.5, 0,  0, 1,
     0.5,  0.5, 0,  1, 0,
    -0.5,  0.5, 0,  0, 0,
  ]);
  const decalQuadVao = gl.createVertexArray()!;
  const decalQuadVbo = gl.createBuffer()!;
  gl.bindVertexArray(decalQuadVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, decalQuadVbo);
  gl.bufferData(gl.ARRAY_BUFFER, decalQuadData, gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 20, 0);
  gl.enableVertexAttribArray(1);
  gl.vertexAttribPointer(1, 2, gl.FLOAT, false, 20, 12);
  gl.bindVertexArray(null);

  const decalBorderData = new Float32Array([
    -0.5, -0.5, 0,  0.5, -0.5, 0,
     0.5, -0.5, 0,  0.5,  0.5, 0,
     0.5,  0.5, 0, -0.5,  0.5, 0,
    -0.5,  0.5, 0, -0.5, -0.5, 0,
  ]);
  const decalBorderVao = gl.createVertexArray()!;
  const decalBorderVbo = gl.createBuffer()!;
  gl.bindVertexArray(decalBorderVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, decalBorderVbo);
  gl.bufferData(gl.ARRAY_BUFFER, decalBorderData, gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);

  const skyVao = gl.createVertexArray()!;
  const boxMesh = uploadMesh(gl, buildBoxData(), 8);
  const wedgeMesh = uploadMesh(gl, buildWedgeData(), 8);
  const cornerWedgeMesh = uploadMesh(gl, buildCornerWedgeData(), 8);
  const sphereMesh = uploadMesh(gl, buildSphereData(), 8);
  const capsuleMesh = uploadMesh(gl, buildCapsuleData(), 8);
  const partCylMesh = uploadMesh(gl, buildPartCylinderData(), 8);
  const cylMesh = uploadMesh(gl, buildCylinderData(), 8);
  const coneMesh = uploadMesh(gl, buildConeData(), 8);
  const torusMesh = uploadMesh(gl, buildTorusData(), 8);
  const wireBoxMesh = uploadMesh(gl, buildWireBoxData(), 3, gl.LINES);
  const wireBoxTriMesh = uploadMesh(gl, buildWireBoxTriData(), 3, gl.LINES);

  const thickWireData = buildThickWireBoxData();
  const thickWireVao = gl.createVertexArray()!;
  const thickWireVbo = gl.createBuffer()!;
  gl.bindVertexArray(thickWireVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, thickWireVbo);
  gl.bufferData(gl.ARRAY_BUFFER, thickWireData, gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 32, 0);
  gl.enableVertexAttribArray(1);
  gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 32, 12);
  gl.enableVertexAttribArray(2);
  gl.vertexAttribPointer(2, 1, gl.FLOAT, false, 32, 24);
  gl.enableVertexAttribArray(3);
  gl.vertexAttribPointer(3, 1, gl.FLOAT, false, 32, 28);
  gl.bindVertexArray(null);
  const thickWireCount = thickWireData.length / 8;

  // Dynamic ground grid buffer (rebuilt when gridSize changes)
  const gridVao = gl.createVertexArray()!;
  const gridVbo = gl.createBuffer()!;
  gl.bindVertexArray(gridVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, gridVbo);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);
  let gridCachedStep = -1;
  let gridVertexCount = 0;

  const ensureGrid = (rawStep: number) => {
    const step = Number.isFinite(rawStep) && rawStep >= 0.25 ? rawStep : 4;
    if (step === gridCachedStep) return;
    gridCachedStep = step;
    const extent = step < 1 ? 32 : 128;
    const y = 0.05;
    const verts: number[] = [];
    for (let i = -extent; i <= extent + 1e-4; i += step) {
      verts.push(i, y, -extent, i, y, extent);
      verts.push(-extent, y, i, extent, y, i);
    }
    const data = new Float32Array(verts);
    gl.bindBuffer(gl.ARRAY_BUFFER, gridVbo);
    gl.bufferData(gl.ARRAY_BUFFER, data, gl.STATIC_DRAW);
    gridVertexCount = data.length / 3;
  };

  // Dynamic weld link buffer (rebuilt when showWelds is enabled)
  const weldVao = gl.createVertexArray()!;
  const weldVbo = gl.createBuffer()!;
  gl.bindVertexArray(weldVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, weldVbo);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);
  let weldVertsBuf = new Float32Array(0);

  // Dynamic screen-space overlay quad/border buffer for drag-select rectangle
  const overlayVao = gl.createVertexArray()!;
  const overlayVbo = gl.createBuffer()!;
  const rectVertsBuf = new Float32Array(8);
  gl.bindVertexArray(overlayVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, overlayVbo);
  gl.bufferData(gl.ARRAY_BUFFER, rectVertsBuf.byteLength, gl.DYNAMIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 8, 0);
  gl.bindVertexArray(null);

  // Reusable screen-space billboard quad for Studio 0.578 PivotRing (32x32 CSS px)
  const pivotVao = gl.createVertexArray()!;
  const pivotVbo = gl.createBuffer()!;
  const pivotVertsBuf = new Float32Array(24);
  gl.bindVertexArray(pivotVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, pivotVbo);
  gl.bufferData(gl.ARRAY_BUFFER, pivotVertsBuf.byteLength, gl.DYNAMIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 16, 0);
  gl.enableVertexAttribArray(1);
  gl.vertexAttribPointer(1, 2, gl.FLOAT, false, 16, 8);
  gl.bindVertexArray(null);

  // Preallocated radial tick marks buffer for active Rotate ring (24 ticks * 2 verts * 3 floats)
  const rotateTicksVao = gl.createVertexArray()!;
  const rotateTicksVbo = gl.createBuffer()!;
  const rotateTicksBuf = new Float32Array(24 * 2 * 3);
  gl.bindVertexArray(rotateTicksVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, rotateTicksVbo);
  gl.bufferData(gl.ARRAY_BUFFER, rotateTicksBuf.byteLength, gl.DYNAMIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);

  // Subtle 3D local-space indicator tripod buffer (3 axes * 2 verts * 3 floats)
  const localCrossVao = gl.createVertexArray()!;
  const localCrossVbo = gl.createBuffer()!;
  const localCrossBuf = new Float32Array(6);
  gl.bindVertexArray(localCrossVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, localCrossVbo);
  gl.bufferData(gl.ARRAY_BUFFER, localCrossBuf.byteLength, gl.DYNAMIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);

  // ViewSelector orientation cube constants and face meshes (6 separate quads)
  const VIEW_SEL_SIZE_CSS = 64;
  const VIEW_SEL_PAD_CSS = 12;
  const VIEW_SEL_FACES: Array<{
    face: ViewSelectorFace;
    label: string;
    normal: Vec3;
    verts: Float32Array;
  }> = [
    // +Z (FRONT)
    {
      face: 'front', label: 'FRONT', normal: { x: 0, y: 0, z: 1 },
      verts: new Float32Array([
        -0.5, -0.5,  0.5, 0, 0, 1, 0, 1,
         0.5, -0.5,  0.5, 0, 0, 1, 1, 1,
         0.5,  0.5,  0.5, 0, 0, 1, 1, 0,
        -0.5, -0.5,  0.5, 0, 0, 1, 0, 1,
         0.5,  0.5,  0.5, 0, 0, 1, 1, 0,
        -0.5,  0.5,  0.5, 0, 0, 1, 0, 0,
      ]),
    },
    // -Z (BACK)
    {
      face: 'back', label: 'BACK', normal: { x: 0, y: 0, z: -1 },
      verts: new Float32Array([
         0.5, -0.5, -0.5, 0, 0, -1, 0, 1,
        -0.5, -0.5, -0.5, 0, 0, -1, 1, 1,
        -0.5,  0.5, -0.5, 0, 0, -1, 1, 0,
         0.5, -0.5, -0.5, 0, 0, -1, 0, 1,
        -0.5,  0.5, -0.5, 0, 0, -1, 1, 0,
         0.5,  0.5, -0.5, 0, 0, -1, 0, 0,
      ]),
    },
    // +X (RIGHT)
    {
      face: 'right', label: 'RIGHT', normal: { x: 1, y: 0, z: 0 },
      verts: new Float32Array([
         0.5, -0.5,  0.5, 1, 0, 0, 0, 1,
         0.5, -0.5, -0.5, 1, 0, 0, 1, 1,
         0.5,  0.5, -0.5, 1, 0, 0, 1, 0,
         0.5, -0.5,  0.5, 1, 0, 0, 0, 1,
         0.5,  0.5, -0.5, 1, 0, 0, 1, 0,
         0.5,  0.5,  0.5, 1, 0, 0, 0, 0,
      ]),
    },
    // -X (LEFT)
    {
      face: 'left', label: 'LEFT', normal: { x: -1, y: 0, z: 0 },
      verts: new Float32Array([
        -0.5, -0.5, -0.5, -1, 0, 0, 0, 1,
        -0.5, -0.5,  0.5, -1, 0, 0, 1, 1,
        -0.5,  0.5,  0.5, -1, 0, 0, 1, 0,
        -0.5, -0.5, -0.5, -1, 0, 0, 0, 1,
        -0.5,  0.5,  0.5, -1, 0, 0, 1, 0,
        -0.5,  0.5, -0.5, -1, 0, 0, 0, 0,
      ]),
    },
    // +Y (TOP)
    {
      face: 'top', label: 'TOP', normal: { x: 0, y: 1, z: 0 },
      verts: new Float32Array([
        -0.5,  0.5,  0.5, 0, 1, 0, 0, 1,
         0.5,  0.5,  0.5, 0, 1, 0, 1, 1,
         0.5,  0.5, -0.5, 0, 1, 0, 1, 0,
        -0.5,  0.5,  0.5, 0, 1, 0, 0, 1,
         0.5,  0.5, -0.5, 0, 1, 0, 1, 0,
        -0.5,  0.5, -0.5, 0, 1, 0, 0, 0,
      ]),
    },
    // -Y (BOTTOM)
    {
      face: 'bottom', label: 'BOTTOM', normal: { x: 0, y: -1, z: 0 },
      verts: new Float32Array([
        -0.5, -0.5, -0.5, 0, -1, 0, 0, 1,
         0.5, -0.5, -0.5, 0, -1, 0, 1, 1,
         0.5, -0.5,  0.5, 0, -1, 0, 1, 0,
        -0.5, -0.5, -0.5, 0, -1, 0, 0, 1,
         0.5, -0.5,  0.5, 0, -1, 0, 1, 0,
        -0.5, -0.5,  0.5, 0, -1, 0, 0, 0,
      ]),
    },
  ];
  const viewSelMeshes: MeshBuf[] = VIEW_SEL_FACES.map((f) => uploadMesh(gl, f.verts, 8));
  const createViewSelFaceTex = (label: string, dark: boolean, hovered: boolean): WebGLTexture => {
    const c = document.createElement('canvas');
    c.width = 128;
    c.height = 128;
    const ctx = c.getContext('2d')!;
    if (hovered) {
      ctx.fillStyle = dark ? '#2a5d8a' : '#bfe4ff';
    } else {
      ctx.fillStyle = dark ? '#3e4249' : '#efefef';
    }
    ctx.fillRect(0, 0, 128, 128);
    ctx.strokeStyle = hovered ? '#00a2ff' : (dark ? '#5a5f68' : '#a8a8a8');
    ctx.lineWidth = hovered ? 6 : 4;
    ctx.strokeRect(2, 2, 124, 124);
    ctx.fillStyle = hovered ? (dark ? '#ffffff' : '#005a99') : (dark ? '#d8dce2' : '#3a3a3a');
    ctx.font = 'bold 26px system-ui, -apple-system, sans-serif';
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';
    ctx.fillText(label, 64, 66);
    const tex = gl.createTexture()!;
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, c);
    gl.generateMipmap(gl.TEXTURE_2D);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    return tex;
  };
  const viewSelFaceTexLight = VIEW_SEL_FACES.map((f) => createViewSelFaceTex(f.label, false, false));
  const viewSelFaceTexLightHover = VIEW_SEL_FACES.map((f) => createViewSelFaceTex(f.label, false, true));
  const viewSelFaceTexDark = VIEW_SEL_FACES.map((f) => createViewSelFaceTex(f.label, true, false));
  const viewSelFaceTexDarkHover = VIEW_SEL_FACES.map((f) => createViewSelFaceTex(f.label, true, true));

  const uSky = {
    invVP: gl.getUniformLocation(skyProg, 'uInvVP'),
    camPos: gl.getUniformLocation(skyProg, 'uCamPos'),
    sky: gl.getUniformLocation(skyProg, 'uSky'),
    hasSky: gl.getUniformLocation(skyProg, 'uHasSky'),
    dayFactor: gl.getUniformLocation(skyProg, 'uDayFactor'),
    exposure: gl.getUniformLocation(skyProg, 'uExposure'),
    sunRaysIntensity: gl.getUniformLocation(skyProg, 'uSunRaysIntensity'),
    sunRaysSpread: gl.getUniformLocation(skyProg, 'uSunRaysSpread'),
    sunDir: gl.getUniformLocation(skyProg, 'uSunDir'),
    sunColor: gl.getUniformLocation(skyProg, 'uSunColor'),
    atmoEnabled: gl.getUniformLocation(skyProg, 'uAtmoEnabled'),
    atmoDensity: gl.getUniformLocation(skyProg, 'uAtmoDensity'),
    atmoOffset: gl.getUniformLocation(skyProg, 'uAtmoOffset'),
    atmoColor: gl.getUniformLocation(skyProg, 'uAtmoColor'),
    atmoDecay: gl.getUniformLocation(skyProg, 'uAtmoDecay'),
    atmoGlare: gl.getUniformLocation(skyProg, 'uAtmoGlare'),
    atmoHaze: gl.getUniformLocation(skyProg, 'uAtmoHaze'),
    atmoStartDist: gl.getUniformLocation(skyProg, 'uAtmoStartDist'),
    cloudsEnabled: gl.getUniformLocation(skyProg, 'uCloudsEnabled'),
    cloudsCover: gl.getUniformLocation(skyProg, 'uCloudsCover'),
    cloudsDensity: gl.getUniformLocation(skyProg, 'uCloudsDensity'),
    cloudsColor: gl.getUniformLocation(skyProg, 'uCloudsColor'),
    time: gl.getUniformLocation(skyProg, 'uTime'),
  };
  const uShadow = {
    lightVP: gl.getUniformLocation(shadowProg, 'uLightVP'),
    model: gl.getUniformLocation(shadowProg, 'uModel'),
  };
  const SHADOW_MAP_SIZE = 2048;
  let shadowTex: WebGLTexture | null = gl.createTexture();
  let shadowFbo: WebGLFramebuffer | null = gl.createFramebuffer();
  let shadowReady = false;
  let shadowDirty = true;
  let shadowValid = false;
  let lastShadowLightVP = mat4Identity();
  let lastShadowSunX = NaN;
  let lastShadowSunY = NaN;
  let lastShadowSunZ = NaN;
  let lastShadowH1 = 0;
  let lastShadowH2 = 0;
  let lastShadowCasterCount = -1;
  let lastShadowTerrainEngine: StudioTerrainEngine | null = null;
  let lastShadowTerrainVersion = -1;
  let lastShadowFocus: Vec3 | null = null;
  if (shadowTex && shadowFbo) {
    gl.bindTexture(gl.TEXTURE_2D, shadowTex);
    gl.texImage2D(
      gl.TEXTURE_2D,
      0,
      gl.DEPTH_COMPONENT24,
      SHADOW_MAP_SIZE,
      SHADOW_MAP_SIZE,
      0,
      gl.DEPTH_COMPONENT,
      gl.UNSIGNED_INT,
      null,
    );
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_COMPARE_MODE, gl.NONE);
    gl.bindFramebuffer(gl.FRAMEBUFFER, shadowFbo);
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.TEXTURE_2D, shadowTex, 0);
    gl.drawBuffers([gl.NONE]);
    gl.readBuffer(gl.NONE);
    const fboStatus = gl.checkFramebufferStatus(gl.FRAMEBUFFER);
    shadowReady = fboStatus === gl.FRAMEBUFFER_COMPLETE;
    if (!shadowReady) {
      console.warn('[studio-webgl-viewport] shadow FBO incomplete, disabling shadows:', fboStatus);
    }
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.bindTexture(gl.TEXTURE_2D, null);
  }
  const uPart = {
    vp: gl.getUniformLocation(partProg, 'uVP'),
    model: gl.getUniformLocation(partProg, 'uModel'),
    lightVP: gl.getUniformLocation(partProg, 'uLightVP'),
    color: gl.getUniformLocation(partProg, 'uColor'),
    alpha: gl.getUniformLocation(partProg, 'uAlpha'),
    reflectance: gl.getUniformLocation(partProg, 'uReflectance'),
    camPos: gl.getUniformLocation(partProg, 'uCamPos'),
    topStuds: gl.getUniformLocation(partProg, 'uTopStuds'),
    topDecal: gl.getUniformLocation(partProg, 'uTopDecal'),
    useTex: gl.getUniformLocation(partProg, 'uUseTex'),
    unlit: gl.getUniformLocation(partProg, 'uUnlit'),
    materialId: gl.getUniformLocation(partProg, 'uMaterialId'),
    hasShadows: gl.getUniformLocation(partProg, 'uHasShadows'),
    hasSky: gl.getUniformLocation(partProg, 'uHasSky'),
    studTex: gl.getUniformLocation(partProg, 'uStudTex'),
    decalTex: gl.getUniformLocation(partProg, 'uDecalTex'),
    meshTex: gl.getUniformLocation(partProg, 'uMeshTex'),
    shadowMap: gl.getUniformLocation(partProg, 'uShadowMap'),
    materialArray: gl.getUniformLocation(partProg, 'uMaterialArray'),
    sky: gl.getUniformLocation(partProg, 'uSky'),
    sunDir: gl.getUniformLocation(partProg, 'uSunDir'),
    sunColor: gl.getUniformLocation(partProg, 'uSunColor'),
    ambientSky: gl.getUniformLocation(partProg, 'uAmbientSky'),
    ambientGround: gl.getUniformLocation(partProg, 'uAmbientGround'),
    brightness: gl.getUniformLocation(partProg, 'uBrightness'),
    specularScale: gl.getUniformLocation(partProg, 'uSpecularScale'),
    lightingSoft: gl.getUniformLocation(partProg, 'uLightingSoft'),
    shadowSoftness: gl.getUniformLocation(partProg, 'uShadowSoftness'),
    shadowColor: gl.getUniformLocation(partProg, 'uShadowColor'),
    fogStart: gl.getUniformLocation(partProg, 'uFogStart'),
    fogEnd: gl.getUniformLocation(partProg, 'uFogEnd'),
    fogColor: gl.getUniformLocation(partProg, 'uFogColor'),
    lightCount: gl.getUniformLocation(partProg, 'uLightCount'),
    lightPosRange: gl.getUniformLocation(partProg, 'uLightPosRange'),
    lightColorBright: gl.getUniformLocation(partProg, 'uLightColorBright'),
    lightDirCone: gl.getUniformLocation(partProg, 'uLightDirCone'),
    atmoEnabled: gl.getUniformLocation(partProg, 'uAtmoEnabled'),
    atmoDensity: gl.getUniformLocation(partProg, 'uAtmoDensity'),
    atmoOffset: gl.getUniformLocation(partProg, 'uAtmoOffset'),
    atmoColor: gl.getUniformLocation(partProg, 'uAtmoColor'),
    atmoDecay: gl.getUniformLocation(partProg, 'uAtmoDecay'),
    atmoGlare: gl.getUniformLocation(partProg, 'uAtmoGlare'),
    atmoHaze: gl.getUniformLocation(partProg, 'uAtmoHaze'),
    atmoStartDist: gl.getUniformLocation(partProg, 'uAtmoStartDist'),
  };
  const uLine = {
    vp: gl.getUniformLocation(lineProg, 'uVP'),
    model: gl.getUniformLocation(lineProg, 'uModel'),
    color: gl.getUniformLocation(lineProg, 'uColor'),
  };
  const uDecal = {
    vp: gl.getUniformLocation(decalProg, 'uVP'),
    model: gl.getUniformLocation(decalProg, 'uModel'),
    uvScale: gl.getUniformLocation(decalProg, 'uUvScale'),
    uvOffset: gl.getUniformLocation(decalProg, 'uUvOffset'),
    tex: gl.getUniformLocation(decalProg, 'uTex'),
    alpha: gl.getUniformLocation(decalProg, 'uAlpha'),
    useTex: gl.getUniformLocation(decalProg, 'uUseTex'),
    solidColor: gl.getUniformLocation(decalProg, 'uSolidColor'),
    camPos: gl.getUniformLocation(decalProg, 'uCamPos'),
    sunDir: gl.getUniformLocation(decalProg, 'uSunDir'),
    sunColor: gl.getUniformLocation(decalProg, 'uSunColor'),
    ambientSky: gl.getUniformLocation(decalProg, 'uAmbientSky'),
    ambientGround: gl.getUniformLocation(decalProg, 'uAmbientGround'),
    brightness: gl.getUniformLocation(decalProg, 'uBrightness'),
    fogStart: gl.getUniformLocation(decalProg, 'uFogStart'),
    fogEnd: gl.getUniformLocation(decalProg, 'uFogEnd'),
    fogColor: gl.getUniformLocation(decalProg, 'uFogColor'),
  };
  const uOverlay = {
    color: gl.getUniformLocation(overlayProg, 'uColor'),
  };
  const uPivot = {
    tex: gl.getUniformLocation(pivotProg, 'uTex'),
    tint: gl.getUniformLocation(pivotProg, 'uTint'),
  };
  const uThick = {
    vp: gl.getUniformLocation(thickLineProg, 'uVP'),
    model: gl.getUniformLocation(thickLineProg, 'uModel'),
    viewport: gl.getUniformLocation(thickLineProg, 'uViewport'),
    thicknessPx: gl.getUniformLocation(thickLineProg, 'uThicknessPx'),
    color: gl.getUniformLocation(thickLineProg, 'uColor'),
  };
  const uTerrain = {
    vp: gl.getUniformLocation(terrainProg, 'uVP'),
    lightVP: gl.getUniformLocation(terrainProg, 'uLightVP'),
    camPos: gl.getUniformLocation(terrainProg, 'uCamPos'),
    seaLevel: gl.getUniformLocation(terrainProg, 'uSeaLevel'),
    hasSea: gl.getUniformLocation(terrainProg, 'uHasSea'),
    time: gl.getUniformLocation(terrainProg, 'uTime'),
    hasShadows: gl.getUniformLocation(terrainProg, 'uHasShadows'),
    shadowSoftness: gl.getUniformLocation(terrainProg, 'uShadowSoftness'),
    shadowColor: gl.getUniformLocation(terrainProg, 'uShadowColor'),
    fogStart: gl.getUniformLocation(terrainProg, 'uFogStart'),
    fogEnd: gl.getUniformLocation(terrainProg, 'uFogEnd'),
    fogColor: gl.getUniformLocation(terrainProg, 'uFogColor'),
    shadowMap: gl.getUniformLocation(terrainProg, 'uShadowMap'),
    materialArray: gl.getUniformLocation(terrainProg, 'uMaterialArray'),
    sunDir: gl.getUniformLocation(terrainProg, 'uSunDir'),
    sunColor: gl.getUniformLocation(terrainProg, 'uSunColor'),
    ambientSky: gl.getUniformLocation(terrainProg, 'uAmbientSky'),
    ambientGround: gl.getUniformLocation(terrainProg, 'uAmbientGround'),
    brightness: gl.getUniformLocation(terrainProg, 'uBrightness'),
    atmoEnabled: gl.getUniformLocation(terrainProg, 'uAtmoEnabled'),
    atmoDensity: gl.getUniformLocation(terrainProg, 'uAtmoDensity'),
    atmoOffset: gl.getUniformLocation(terrainProg, 'uAtmoOffset'),
    atmoColor: gl.getUniformLocation(terrainProg, 'uAtmoColor'),
    atmoDecay: gl.getUniformLocation(terrainProg, 'uAtmoDecay'),
    atmoGlare: gl.getUniformLocation(terrainProg, 'uAtmoGlare'),
    atmoHaze: gl.getUniformLocation(terrainProg, 'uAtmoHaze'),
    atmoStartDist: gl.getUniformLocation(terrainProg, 'uAtmoStartDist'),
  };
  const uWater = {
    vp: gl.getUniformLocation(waterProg, 'uVP'),
    worldSize: gl.getUniformLocation(waterProg, 'uWorldSize'),
    seaLevel: gl.getUniformLocation(waterProg, 'uSeaLevel'),
    time: gl.getUniformLocation(waterProg, 'uTime'),
    camPos: gl.getUniformLocation(waterProg, 'uCamPos'),
    hasSky: gl.getUniformLocation(waterProg, 'uHasSky'),
    sky: gl.getUniformLocation(waterProg, 'uSky'),
    hasTerrainHeight: gl.getUniformLocation(waterProg, 'uHasTerrainHeight'),
    terrainHeightTex: gl.getUniformLocation(waterProg, 'uTerrainHeightTex'),
    fogStart: gl.getUniformLocation(waterProg, 'uFogStart'),
    fogEnd: gl.getUniformLocation(waterProg, 'uFogEnd'),
    fogColor: gl.getUniformLocation(waterProg, 'uFogColor'),
    sunDir: gl.getUniformLocation(waterProg, 'uSunDir'),
    sunColor: gl.getUniformLocation(waterProg, 'uSunColor'),
    atmoEnabled: gl.getUniformLocation(waterProg, 'uAtmoEnabled'),
    atmoDensity: gl.getUniformLocation(waterProg, 'uAtmoDensity'),
    atmoOffset: gl.getUniformLocation(waterProg, 'uAtmoOffset'),
    atmoColor: gl.getUniformLocation(waterProg, 'uAtmoColor'),
    atmoDecay: gl.getUniformLocation(waterProg, 'uAtmoDecay'),
    atmoGlare: gl.getUniformLocation(waterProg, 'uAtmoGlare'),
    atmoHaze: gl.getUniformLocation(waterProg, 'uAtmoHaze'),
    atmoStartDist: gl.getUniformLocation(waterProg, 'uAtmoStartDist'),
  };

  // Subdivided water plane VAO/VBO (48x48 cells spanning [-0.5, 0.5] in X and Z).
  const waterPlaneData = buildWaterPlaneData(48);
  const waterVao = gl.createVertexArray()!;
  const waterVbo = gl.createBuffer()!;
  gl.bindVertexArray(waterVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, waterVbo);
  gl.bufferData(gl.ARRAY_BUFFER, waterPlaneData, gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 8, 0);
  gl.bindVertexArray(null);
  const waterVertexCount = waterPlaneData.length / 2;

  // RGBA8 heightfield texture encoding (h + 64) / 192 for shoreline foam and depth tinting.
  const terrainHeightTex = gl.createTexture()!;
  gl.bindTexture(gl.TEXTURE_2D, terrainHeightTex);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([85, 85, 85, 255]));
  let terrainHeightCachedEngine: StudioTerrainEngine | null = null;
  let terrainHeightCachedVersion = -1;
  let hasTerrainHeightTex = false;

  // Terrain VAO/VBOs (rebuilt only when terrainEngine.version changes).
  const terrainVao = gl.createVertexArray()!;
  const terrainPosVbo = gl.createBuffer()!;
  const terrainNormVbo = gl.createBuffer()!;
  const terrainColorVbo = gl.createBuffer()!;
  gl.bindVertexArray(terrainVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, terrainPosVbo);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindBuffer(gl.ARRAY_BUFFER, terrainNormVbo);
  gl.enableVertexAttribArray(1);
  gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 12, 0);
  gl.bindBuffer(gl.ARRAY_BUFFER, terrainColorVbo);
  gl.enableVertexAttribArray(2);
  gl.vertexAttribPointer(2, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);

  // Dynamic terrain brush preview wireframe VAO/VBO.
  const terrainBrushVao = gl.createVertexArray()!;
  const terrainBrushVbo = gl.createBuffer()!;
  gl.bindVertexArray(terrainBrushVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, terrainBrushVbo);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);

  let terrainEngine: StudioTerrainEngine | null = null;
  let terrainBrush: TerrainBrushState | null = null;
  let terrainCachedEngine: StudioTerrainEngine | null = null;
  let terrainCachedVersion = -1;
  let terrainVertexCount = 0;
  let terrainBrushHit: { x: number; y: number; z: number } | null = null;
  let terrainBrushPainting = false;
  let terrainFlattenTargetY: number | undefined = undefined;

  let lastState: GlStudioState | null = null;
  let manualLightingOverrides: StudioLightingOverrides | null = null;
  let lastLightingFx: ResolvedLightingFxState = resolveStudioLightingFx();
  const MAX_SCENE_LIGHTS = 8;
  let sceneLights: StudioSceneLight[] = [];
  let constraintLinks: StudioConstraintLink[] = [];
  const partPivotOffsets = new Map<number, Vec3>();
  const lightPosRangeBuf = new Float32Array(MAX_SCENE_LIGHTS * 4);
  const lightColorBrightBuf = new Float32Array(MAX_SCENE_LIGHTS * 4);
  const lightDirConeBuf = new Float32Array(MAX_SCENE_LIGHTS * 4);
  let lastCanvasFilter = 'none';
  let dirty = true;
  let orbitDragging = false;
  let orbitPointerId: number | null = null;
  let rightMouseDown = false;
  let rightMouseDownAt = 0;
  let rightMouseStartX = 0;
  let rightMouseStartY = 0;
  let rightMouseDragged = false;
  const RIGHT_CLICK_DRAG_THRESHOLD_PX = 6;
  let skyInflight = 0;
  let pivotInflight = 0;
  let hoveredPivot = false;
  const PIVOT_HIT_RADIUS_PX = 15;
  const PIVOT_QUAD_SIZE_PX = 32;
  const heldNavKeys = new Set<string>();
  const NAV_KEYS = new Set(['w', 'a', 's', 'd', 'q', 'e', 'arrowup', 'arrowdown', 'arrowleft', 'arrowright']);
  const markDirty = () => {
    dirty = true;
  };
  let cachedOutlineColor: [number, number, number] | null = null;
  let cachedOutlineTheme: string | null = null;

  const invalidateOutlineColor = () => {
    cachedOutlineColor = null;
    markDirty();
  };

  let themeObserver: MutationObserver | null = null;
  if (typeof MutationObserver !== 'undefined' && typeof document !== 'undefined' && document.documentElement) {
    themeObserver = new MutationObserver(() => {
      invalidateOutlineColor();
    });
    themeObserver.observe(document.documentElement, {
      attributes: true,
      attributeFilter: ['data-studio-theme', 'class', 'style'],
    });
  }

  const getViewportOutlineColor = (theme?: string): [number, number, number] => {
    const domTheme =
      typeof document !== 'undefined' && document.documentElement
        ? document.documentElement.getAttribute('data-studio-theme')
        : null;
    const themeKey = `${theme ?? ''}|${domTheme ?? ''}`;
    if (cachedOutlineColor !== null && cachedOutlineTheme === themeKey) {
      return cachedOutlineColor;
    }
    let parsed: [number, number, number] | null = null;
    if (typeof window !== 'undefined' && typeof document !== 'undefined' && document.documentElement) {
      try {
        const raw = window.getComputedStyle(document.documentElement).getPropertyValue('--st-viewport-outline');
        parsed = parseCssRgb(raw);
      } catch {
        parsed = null;
      }
    }
    cachedOutlineColor = parsed ?? DEFAULT_VIEWPORT_OUTLINE_RGB;
    cachedOutlineTheme = themeKey;
    return cachedOutlineColor;
  };
  let repaint: (() => void) | null = null;
  let destroyed = false;

  interface MeshBounds {
    minX: number;
    maxX: number;
    minY: number;
    maxY: number;
    minZ: number;
    maxZ: number;
  }
  interface CachedMesh {
    buf: MeshBuf;
    bounds: MeshBounds;
  }
  interface PartMeshEntry {
    meshUrl: string;
    textureUrl?: string;
    scale: [number, number, number];
    fitToPartSize: boolean;
    blendOverBaseColor?: boolean;
    hideUntilLoaded?: boolean;
    mesh: MeshBuf | null;
    bounds: MeshBounds | null;
    tex: WebGLTexture | null;
  }
  const partMeshes = new Map<number, PartMeshEntry>();
  const customPartBuffers = new Map<number, { vao: WebGLVertexArrayObject; vbo: WebGLBuffer }>();
  const meshCache = new Map<string, CachedMesh>();
  const meshInflight = new Set<string>();
  const texCache = new Map<string, WebGLTexture>();
  const texInflight = new Set<string>();
  const assetFailUntil = new Map<string, number>();
  const ASSET_FAIL_COOLDOWN_MS = 30000;

  const MAX_ASSET_FETCH_CONCURRENCY = 8;
  let activeAssetFetches = 0;
  const assetFetchQueue: Array<() => void> = [];
  const runLimitedAssetFetch = (task: () => Promise<void>) => {
    const start = () => {
      if (destroyed) return;
      activeAssetFetches++;
      task().finally(() => {
        activeAssetFetches--;
        while (activeAssetFetches < MAX_ASSET_FETCH_CONCURRENCY && assetFetchQueue.length > 0) {
          const next = assetFetchQueue.shift()!;
          if (!destroyed) next();
        }
      });
    };
    if (activeAssetFetches < MAX_ASSET_FETCH_CONCURRENCY) {
      start();
    } else {
      assetFetchQueue.push(start);
    }
  };

  const computeMeshBounds = (verts: Float32Array, strideFloats = 8): MeshBounds => {
    let minX = Infinity;
    let maxX = -Infinity;
    let minY = Infinity;
    let maxY = -Infinity;
    let minZ = Infinity;
    let maxZ = -Infinity;
    for (let i = 0; i < verts.length; i += strideFloats) {
      const x = verts[i];
      const y = verts[i + 1];
      const z = verts[i + 2];
      if (x < minX) minX = x;
      if (x > maxX) maxX = x;
      if (y < minY) minY = y;
      if (y > maxY) maxY = y;
      if (z < minZ) minZ = z;
      if (z > maxZ) maxZ = z;
    }
    if (!Number.isFinite(minX)) {
      return { minX: -0.5, maxX: 0.5, minY: -0.5, maxY: 0.5, minZ: -0.5, maxZ: 0.5 };
    }
    return { minX, maxX, minY, maxY, minZ, maxZ };
  };

  // Load real Roblox studs.png with hardware mipmaps + anisotropic filtering
  const studTex = gl.createTexture()!;
  gl.bindTexture(gl.TEXTURE_2D, studTex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([128, 128, 128, 255]));
  const anisoExt = gl.getExtension('EXT_texture_filter_anisotropic');
  const maxAniso = anisoExt ? (gl.getParameter(anisoExt.MAX_TEXTURE_MAX_ANISOTROPY_EXT) as number) : 0;

  const studImg = new Image();
  studImg.src = '/studio-textures/studs.png';
  studImg.onload = () => {
    if (destroyed) return;
    gl.bindTexture(gl.TEXTURE_2D, studTex);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, studImg);
    gl.generateMipmap(gl.TEXTURE_2D);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    if (anisoExt && maxAniso > 0) {
      gl.texParameterf(gl.TEXTURE_2D, anisoExt.TEXTURE_MAX_ANISOTROPY_EXT, Math.min(8, maxAniso));
    }
    markDirty();
    repaint?.();
  };

  // Load 17 real Roblox PlatformContent diffuse textures into a single WebGL2 TEXTURE_2D_ARRAY.
  const MATERIAL_ARRAY_NAMES = [
    'brick',         // 0
    'cobblestone',   // 1
    'concrete',      // 2
    'corrodedmetal', // 3
    'diamondplate',  // 4
    'fabric',        // 5
    'foil',          // 6
    'granite',       // 7
    'grass',         // 8
    'ice',           // 9
    'marble',        // 10
    'metal',         // 11
    'pebble',        // 12
    'sand',          // 13
    'slate',         // 14
    'wood',          // 15
    'woodplanks',    // 16
  ] as const;
  const MAT_TEX_SIZE = 256;
  const MAT_TEX_LAYERS = MATERIAL_ARRAY_NAMES.length;
  const matArrayTex = gl.createTexture()!;
  gl.bindTexture(gl.TEXTURE_2D_ARRAY, matArrayTex);
  gl.texStorage3D(gl.TEXTURE_2D_ARRAY, 9, gl.RGBA8, MAT_TEX_SIZE, MAT_TEX_SIZE, MAT_TEX_LAYERS);
  const neutralMatSlice = new Uint8Array(MAT_TEX_SIZE * MAT_TEX_SIZE * 4);
  for (let i = 0; i < neutralMatSlice.length; i += 4) {
    neutralMatSlice[i] = 128;
    neutralMatSlice[i + 1] = 128;
    neutralMatSlice[i + 2] = 128;
    neutralMatSlice[i + 3] = 255;
  }
  for (let layer = 0; layer < MAT_TEX_LAYERS; layer++) {
    gl.texSubImage3D(
      gl.TEXTURE_2D_ARRAY,
      0,
      0,
      0,
      layer,
      MAT_TEX_SIZE,
      MAT_TEX_SIZE,
      1,
      gl.RGBA,
      gl.UNSIGNED_BYTE,
      neutralMatSlice,
    );
  }
  gl.generateMipmap(gl.TEXTURE_2D_ARRAY);
  gl.texParameteri(gl.TEXTURE_2D_ARRAY, gl.TEXTURE_WRAP_S, gl.REPEAT);
  gl.texParameteri(gl.TEXTURE_2D_ARRAY, gl.TEXTURE_WRAP_T, gl.REPEAT);
  gl.texParameteri(gl.TEXTURE_2D_ARRAY, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
  gl.texParameteri(gl.TEXTURE_2D_ARRAY, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  if (anisoExt && maxAniso > 0) {
    gl.texParameterf(gl.TEXTURE_2D_ARRAY, anisoExt.TEXTURE_MAX_ANISOTROPY_EXT, Math.min(8, maxAniso));
  }

  let matArrayInflight = MAT_TEX_LAYERS;
  const uploadMaterialLayer = async (layer: number, matName: string) => {
    try {
      const res = await fetch(`/studio-textures/materials/${matName}.png`);
      if (!res.ok) return;
      const blob = await res.blob();
      if (destroyed) return;
      let bitmap: ImageBitmap | HTMLCanvasElement;
      if (typeof createImageBitmap === 'function') {
        bitmap = await createImageBitmap(blob, {
          resizeWidth: MAT_TEX_SIZE,
          resizeHeight: MAT_TEX_SIZE,
        });
      } else {
        const objUrl = URL.createObjectURL(blob);
        try {
          const img = await new Promise<HTMLImageElement>((resolve, reject) => {
            const el = new Image();
            el.onload = () => resolve(el);
            el.onerror = () => reject(new Error(`failed to decode ${matName}.png`));
            el.src = objUrl;
          });
          const off = document.createElement('canvas');
          off.width = MAT_TEX_SIZE;
          off.height = MAT_TEX_SIZE;
          const ctx = off.getContext('2d')!;
          ctx.drawImage(img, 0, 0, MAT_TEX_SIZE, MAT_TEX_SIZE);
          bitmap = off;
        } finally {
          URL.revokeObjectURL(objUrl);
        }
      }
      if (destroyed) {
        if ('close' in bitmap && typeof bitmap.close === 'function') bitmap.close();
        return;
      }
      gl.bindTexture(gl.TEXTURE_2D_ARRAY, matArrayTex);
      gl.texSubImage3D(
        gl.TEXTURE_2D_ARRAY,
        0,
        0,
        0,
        layer,
        MAT_TEX_SIZE,
        MAT_TEX_SIZE,
        1,
        gl.RGBA,
        gl.UNSIGNED_BYTE,
        bitmap,
      );
      gl.generateMipmap(gl.TEXTURE_2D_ARRAY);
      if ('close' in bitmap && typeof bitmap.close === 'function') bitmap.close();
      markDirty();
      repaint?.();
    } catch {
      // Leave neutral grey slice in place if a texture fails to fetch.
    } finally {
      matArrayInflight = Math.max(0, matArrayInflight - 1);
    }
  };
  for (let layer = 0; layer < MAT_TEX_LAYERS; layer++) {
    void uploadMaterialLayer(layer, MATERIAL_ARRAY_NAMES[layer]);
  }

  // Authentic Roblox SpawnLocation decal extracted from RobloxStudio.app (zero studs)
  const decalTex = gl.createTexture()!;
  gl.bindTexture(gl.TEXTURE_2D, decalTex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([0, 0, 0, 0]));
  const decalImg = new Image();
  decalImg.src = '/studio-textures/spawn_decal.png?v=3';
  const uploadSpawnDecalSource = (src: TexImageSource) => {
    if (destroyed) return;
    gl.bindTexture(gl.TEXTURE_2D, decalTex);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, src);
    gl.generateMipmap(gl.TEXTURE_2D);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    markDirty();
    repaint?.();
  };
  decalImg.onload = () => uploadSpawnDecalSource(decalImg);
  decalImg.onerror = () => {
    if (destroyed) return;
    uploadSpawnDecalSource(createSpawnDecalCanvas());
  };

  // Authentic Studio 0.578 PivotEditor PivotRing textures (SelectedPivot.png / HoveredPivot.png)
  const loadPivotTexture = (url: string): WebGLTexture => {
    const tex = gl.createTexture()!;
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([0, 0, 0, 0]));
    pivotInflight++;
    const img = new Image();
    img.src = url;
    img.onload = () => {
      pivotInflight = Math.max(0, pivotInflight - 1);
      if (destroyed) return;
      gl.bindTexture(gl.TEXTURE_2D, tex);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, img);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
      markDirty();
      repaint?.();
    };
    img.onerror = () => {
      pivotInflight = Math.max(0, pivotInflight - 1);
    };
    return tex;
  };
  const pivotSelectedTex = loadPivotTexture('/studio-textures/SelectedPivot.png');
  const pivotHoveredTex = loadPivotTexture('/studio-textures/HoveredPivot.png');

  // Load real Roblox sky512 cubemap (?v=2 busts edge/browser cache for rotated up/dn faces)
  const skyTex = gl.createTexture()!;
  let hasSky = false;
  let skyGen = 0;
  gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_R, gl.CLAMP_TO_EDGE);
  const SKY_FACE_TARGETS: Record<keyof StudioSkyboxFacesSpec, number> = {
    rt: gl.TEXTURE_CUBE_MAP_POSITIVE_X,
    lf: gl.TEXTURE_CUBE_MAP_NEGATIVE_X,
    up: gl.TEXTURE_CUBE_MAP_POSITIVE_Y,
    dn: gl.TEXTURE_CUBE_MAP_NEGATIVE_Y,
    bk: gl.TEXTURE_CUBE_MAP_POSITIVE_Z,
    ft: gl.TEXTURE_CUBE_MAP_NEGATIVE_Z,
  };
  const skyFaces: Array<{ key: keyof StudioSkyboxFacesSpec; target: number; file: string }> = [
    { key: 'rt', target: SKY_FACE_TARGETS.rt, file: '/studio-textures/sky512_rt.jpg?v=2' },
    { key: 'lf', target: SKY_FACE_TARGETS.lf, file: '/studio-textures/sky512_lf.jpg?v=2' },
    { key: 'up', target: SKY_FACE_TARGETS.up, file: '/studio-textures/sky512_up.jpg?v=2' },
    { key: 'dn', target: SKY_FACE_TARGETS.dn, file: '/studio-textures/sky512_dn.jpg?v=2' },
    { key: 'bk', target: SKY_FACE_TARGETS.bk, file: '/studio-textures/sky512_bk.jpg?v=2' },
    { key: 'ft', target: SKY_FACE_TARGETS.ft, file: '/studio-textures/sky512_ft.jpg?v=2' },
  ];
  const initSkyGen = skyGen;
  const initSkyImages = new Map<keyof StudioSkyboxFacesSpec, HTMLImageElement>();
  const uploadCubemapIfComplete = (
    images: Map<keyof StudioSkyboxFacesSpec, TexImageSource>,
  ): boolean => {
    if (images.size !== 6) return false;
    let refW = 0;
    let refH = 0;
    for (const f of skyFaces) {
      const src = images.get(f.key);
      if (!src) return false;
      const w = (src as { width?: number }).width || 0;
      const h = (src as { height?: number }).height || 0;
      if (w <= 0 || h <= 0 || w !== h) return false;
      if (refW === 0) {
        refW = w;
        refH = h;
      } else if (w !== refW || h !== refH) {
        return false;
      }
    }
    gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
    for (const f of skyFaces) {
      const src = images.get(f.key)!;
      gl.texImage2D(f.target, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, src);
    }
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_R, gl.CLAMP_TO_EDGE);
    return true;
  };
  skyInflight += skyFaces.length;
  for (const f of skyFaces) {
    gl.texImage2D(f.target, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([140, 185, 230, 255]));
    const img = new Image();
    img.crossOrigin = 'anonymous';
    img.src = f.file;
    img.onload = () => {
      skyInflight = Math.max(0, skyInflight - 1);
      if (destroyed || initSkyGen !== skyGen) return;
      initSkyImages.set(f.key, img);
      if (initSkyImages.size === 6 && uploadCubemapIfComplete(initSkyImages)) {
        hasSky = true;
        markDirty();
        repaint?.();
      }
    };
    img.onerror = () => {
      skyInflight = Math.max(0, skyInflight - 1);
    };
  }

  // Fetch-based image decoder so binary/octet-stream + nosniff responses still decode
  // and XML <roblox> Decal/Image wrappers transparently resolve to their inner texture URL.
  const normalizeAssetImageUrl = (raw: string): string => {
    const trimmed = raw.trim();
    const rbxMatch = trimmed.match(/^rbxassetid:\/\/(\d+)$/i);
    if (rbxMatch) return `/v1/asset/?id=${rbxMatch[1]}`;
    const thumbMatch = trimmed.match(/^rbxthumb:\/\/[^?]*\bid=(\d+)\b/i);
    if (thumbMatch) return `/v1/asset/?id=${thumbMatch[1]}`;
    const httpRbxMatch = trimmed.match(/^https?:\/\/(?:www\.)?roblox\.com\/asset\/?\?(?:.*&)?id=(\d+)(?:&|$)/i);
    if (httpRbxMatch) return `/v1/asset/?id=${httpRbxMatch[1]}`;
    const deliveryMatch = trimmed.match(/^https?:\/\/assetdelivery\.roblox\.com\/v[12]\/assetId\/(\d+)(?:\/version\/\d+)?(?:[/?#]|$)/i);
    if (deliveryMatch) return `/v1/asset/?id=${deliveryMatch[1]}`;
    return trimmed;
  };

  const extractXmlAssetUrl = (bytes: Uint8Array): string | null => {
    let idx = 0;
    if (bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) idx = 3;
    while (idx < bytes.length && (bytes[idx] === 0x20 || bytes[idx] === 0x09 || bytes[idx] === 0x0d || bytes[idx] === 0x0a)) {
      idx++;
    }
    if (idx >= bytes.length || bytes[idx] !== 0x3c /* '<' */) return null;
    const text = new TextDecoder('utf-8').decode(bytes);
    const m = text.match(/<(?:url|uri)>\s*(?:<!\[CDATA\[([\s\S]*?)\]\]>|([\s\S]*?))\s*<\/(?:url|uri)>/i);
    if (!m) return null;
    const inner = (m[1] ?? m[2] ?? '').trim();
    if (!inner) return null;
    return normalizeAssetImageUrl(inner);
  };

  interface DecodedImageSource {
    source: ImageBitmap | HTMLImageElement;
    cleanup: () => void;
  }

  const decodeImageFromBuffer = async (buf: ArrayBuffer): Promise<DecodedImageSource> => {
    const blob = new Blob([buf]);
    if (typeof createImageBitmap === 'function') {
      try {
        const bitmap = await createImageBitmap(blob);
        return {
          source: bitmap,
          cleanup: () => {
            try { bitmap.close?.(); } catch { /* ignore */ }
          },
        };
      } catch {
        // Fall through to object URL + Image decoding.
      }
    }
    const objUrl = URL.createObjectURL(blob);
    try {
      const img = await new Promise<HTMLImageElement>((resolve, reject) => {
        const el = new Image();
        el.onload = () => resolve(el);
        el.onerror = () => reject(new Error('Image decode failed'));
        el.src = objUrl;
      });
      return {
        source: img,
        cleanup: () => {
          URL.revokeObjectURL(objUrl);
        },
      };
    } catch (err) {
      URL.revokeObjectURL(objUrl);
      throw err;
    }
  };

  const imageBufCache = new Map<string, ArrayBuffer>();
  const fetchImageBuffer = async (url: string, maxDepth = 3): Promise<ArrayBuffer> => {
    const normalized = normalizeAssetImageUrl(url);
    const cached = imageBufCache.get(normalized);
    if (cached) return cached;
    const res = await fetch(normalized);
    if (!res.ok) throw new Error(`HTTP ${res.status} for ${normalized}`);
    const buf = await res.arrayBuffer();
    const xmlInner = extractXmlAssetUrl(new Uint8Array(buf));
    if (xmlInner && maxDepth > 0 && xmlInner !== normalized) {
      const resolved = await fetchImageBuffer(xmlInner, maxDepth - 1);
      if (imageBufCache.size >= 32) {
        const oldest = imageBufCache.keys().next().value;
        if (oldest !== undefined) imageBufCache.delete(oldest);
      }
      imageBufCache.set(normalized, resolved);
      return resolved;
    }
    if (imageBufCache.size >= 32) {
      const oldest = imageBufCache.keys().next().value;
      if (oldest !== undefined) imageBufCache.delete(oldest);
    }
    imageBufCache.set(normalized, buf);
    return buf;
  };

  let lastSkyboxKey = '';
  const setSkyboxFaces = (faces: StudioSkyboxFacesSpec | null) => {
    const keys: Array<keyof StudioSkyboxFacesSpec> = ['rt', 'lf', 'up', 'dn', 'bk', 'ft'];
    const entries: Array<{ key: keyof StudioSkyboxFacesSpec; url: string }> = [];
    if (faces) {
      for (const key of keys) {
        const raw = faces[key];
        if (typeof raw === 'string' && raw.trim().length > 0) {
          entries.push({ key, url: raw.trim() });
        }
      }
    }
    const nextKey = entries.length === 6 ? entries.map((e) => `${e.key}:${e.url}`).join('|') : '';
    if (nextKey === lastSkyboxKey) {
      if (nextKey === '' && !hasSky && initSkyImages.size === 6 && uploadCubemapIfComplete(initSkyImages)) {
        hasSky = true;
        markDirty();
        repaint?.();
      }
      return;
    }
    lastSkyboxKey = nextKey;
    const gen = ++skyGen;
    if (entries.length < 6) {
      hasSky = initSkyImages.size === 6 && uploadCubemapIfComplete(initSkyImages);
      markDirty();
      repaint?.();
      return;
    }
    // Keep procedural daylight sky active until all 6 custom faces decode and upload atomically.
    hasSky = false;
    markDirty();
    repaint?.();
    const decoded = new Map<keyof StudioSkyboxFacesSpec, { source: TexImageSource; cleanup: () => void }>();
    let failed = false;
    let remaining = entries.length;
    const cleanupAll = () => {
      for (const entry of decoded.values()) entry.cleanup();
      decoded.clear();
    };
    for (const { key, url } of entries) {
      skyInflight++;
      fetchImageBuffer(url)
        .then((buf) => decodeImageFromBuffer(buf))
        .then((res) => {
          skyInflight = Math.max(0, skyInflight - 1);
          if (destroyed || gen !== skyGen || failed) {
            res.cleanup();
            return;
          }
          decoded.set(key, res);
          remaining--;
          if (remaining === 0) {
            try {
              const sources = new Map<keyof StudioSkyboxFacesSpec, TexImageSource>();
              for (const [k, v] of decoded.entries()) sources.set(k, v.source);
              if (uploadCubemapIfComplete(sources)) {
                hasSky = true;
                markDirty();
                repaint?.();
              }
            } finally {
              cleanupAll();
            }
          }
        })
        .catch((err) => {
          skyInflight = Math.max(0, skyInflight - 1);
          failed = true;
          cleanupAll();
          console.warn(`[StudioWebGLViewport] skybox face '${key}' failed to load: ${url}`, err);
        });
    }
  };

  interface PartDecalEntry {
    face: StudioDecalFace;
    textureUrl: string;
    transparency: number;
    studsPerTileU: number;
    studsPerTileV: number;
    offsetStudsU: number;
    offsetStudsV: number;
    isTexture: boolean;
    uvRect?: [number, number, number, number];
    tex: WebGLTexture | null;
  }
  const partDecals = new Map<number, PartDecalEntry[]>();
  const decalTexCache = new Map<string, WebGLTexture>();
  const decalTexInflight = new Set<string>();
  let hoveredFace: StudioHoveredFaceTarget | null = null;

  const ensureDecalTexture = (normUrl: string) => {
    if (decalTexCache.has(normUrl) || decalTexInflight.has(normUrl)) return;
    if ((assetFailUntil.get(normUrl) || 0) > Date.now()) return;
    decalTexInflight.add(normUrl);
    fetchImageBuffer(normUrl)
      .then((buf) => decodeImageFromBuffer(buf))
      .then(({ source, cleanup }) => {
        try {
          if (destroyed) return;
          const tex = gl.createTexture()!;
          gl.bindTexture(gl.TEXTURE_2D, tex);
          gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, source);
          gl.generateMipmap(gl.TEXTURE_2D);
          gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
          gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
          gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
          gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
          if (anisoExt && maxAniso > 0) {
            gl.texParameterf(gl.TEXTURE_2D, anisoExt.TEXTURE_MAX_ANISOTROPY_EXT, Math.min(8, maxAniso));
          }
          decalTexCache.set(normUrl, tex);
          for (const list of partDecals.values()) {
            for (const d of list) {
              if (d.textureUrl === normUrl) d.tex = tex;
            }
          }
          markDirty();
          repaint?.();
        } finally {
          cleanup();
        }
      })
      .catch((err) => {
        assetFailUntil.set(normUrl, Date.now() + ASSET_FAIL_COOLDOWN_MS);
        console.warn(`[StudioWebGLViewport] decal texture failed to load: ${normUrl}`, err);
      })
      .finally(() => {
        decalTexInflight.delete(normUrl);
      });
  };

  const makeDecalEntry = (spec: StudioPartDecalSpec): PartDecalEntry => {
    const normUrl = normalizeAssetImageUrl(spec.textureUrl);
    const studsU = spec.studsPerTileU ?? 0;
    const studsV = spec.studsPerTileV ?? 0;
    const isTex = Boolean(spec.isTexture || studsU > 0 || studsV > 0);
    return {
      face: spec.face,
      textureUrl: normUrl,
      transparency: clamp(spec.transparency ?? 0, 0, 1),
      studsPerTileU: studsU > 0 ? studsU : 0,
      studsPerTileV: studsV > 0 ? studsV : 0,
      offsetStudsU: spec.offsetStudsU ?? 0,
      offsetStudsV: spec.offsetStudsV ?? 0,
      isTexture: isTex,
      uvRect: spec.uvRect
        ? [spec.uvRect[0], spec.uvRect[1], spec.uvRect[2], spec.uvRect[3]]
        : undefined,
      tex: decalTexCache.get(normUrl) || null,
    };
  };

  const setPartDecal = (partId: number, spec: StudioPartDecalSpec | null) => {
    markDirty();
    if (!spec || !spec.textureUrl) {
      partDecals.delete(partId);
      repaint?.();
      return;
    }
    const entry = makeDecalEntry(spec);
    const existing = partDecals.get(partId);
    if (existing) {
      const idx = existing.findIndex((e) => e.face === entry.face && e.isTexture === entry.isTexture);
      if (idx >= 0) existing[idx] = entry;
      else existing.push(entry);
    } else {
      partDecals.set(partId, [entry]);
    }
    if (entry.tex) {
      repaint?.();
      return;
    }
    ensureDecalTexture(entry.textureUrl);
  };

  const setPartDecals = (partId: number, specs: StudioPartDecalSpec[]) => {
    const existing = partDecals.get(partId);
    const list: PartDecalEntry[] = [];
    for (const spec of specs) {
      if (!spec || !spec.textureUrl) continue;
      list.push(makeDecalEntry(spec));
    }
    if (existing && existing.length === list.length) {
      let same = true;
      const nowMs = Date.now();
      for (let i = 0; i < list.length; i++) {
        const a = existing[i];
        const b = list[i];
        const uvSame =
          (!a.uvRect && !b.uvRect) ||
          (Boolean(a.uvRect && b.uvRect) &&
            a.uvRect![0] === b.uvRect![0] &&
            a.uvRect![1] === b.uvRect![1] &&
            a.uvRect![2] === b.uvRect![2] &&
            a.uvRect![3] === b.uvRect![3]);
        const texReadyOrPending =
          !b.textureUrl ||
          Boolean(a.tex) ||
          decalTexInflight.has(b.textureUrl) ||
          (assetFailUntil.get(b.textureUrl) || 0) > nowMs;
        if (
          !texReadyOrPending ||
          a.face !== b.face ||
          a.textureUrl !== b.textureUrl ||
          a.transparency !== b.transparency ||
          a.isTexture !== b.isTexture ||
          a.studsPerTileU !== b.studsPerTileU ||
          a.studsPerTileV !== b.studsPerTileV ||
          a.offsetStudsU !== b.offsetStudsU ||
          a.offsetStudsV !== b.offsetStudsV ||
          !uvSame
        ) {
          same = false;
          break;
        }
      }
      if (same) return;
    } else if (!existing && list.length === 0) {
      return;
    }
    for (const entry of list) {
      if (!entry.tex) ensureDecalTexture(entry.textureUrl);
    }
    if (list.length === 0) partDecals.delete(partId);
    else partDecals.set(partId, list);
    markDirty();
  };

  const removePartDecal = (partId: number, face: StudioDecalFace) => {
    const existing = partDecals.get(partId);
    if (!existing) return;
    const next = existing.filter((e) => e.face !== face);
    if (next.length === 0) partDecals.delete(partId);
    else partDecals.set(partId, next);
    markDirty();
    repaint?.();
  };

  const setHoveredFace = (target: StudioHoveredFaceTarget | null) => {
    const prev = hoveredFace;
    const same =
      (prev === null && target === null) ||
      (prev !== null &&
        target !== null &&
        prev.partId === target.partId &&
        Math.abs(prev.nx - target.nx) < 1e-3 &&
        Math.abs(prev.ny - target.ny) < 1e-3 &&
        Math.abs(prev.nz - target.nz) < 1e-3);
    if (same) return;
    hoveredFace = target ? { ...target } : null;
    markDirty();
    repaint?.();
  };

  // Build world-space transform for a quad flush against the requested local face of part `p`,
  // offset by `offset` studs outward along the face normal (Roblox convention: Front=-Z, Back=+Z,
  // Left=-X, Right=+X, Top=+Y, Bottom=-Y).
  const buildFaceQuadModel = (p: GlStudioPart, face: StudioDecalFace, offset: number): Float32Array => {
    const rot = partRotations.get(p.id) || [0, 0, 0];
    let localPos: Vec3;
    let localU: Vec3;
    let localV: Vec3;
    let localN: Vec3;
    let w: number;
    let h: number;
    switch (face) {
      case 'Top':
        localPos = { x: 0, y: p.sy * 0.5 + offset, z: 0 };
        localU = { x: 1, y: 0, z: 0 };
        localV = { x: 0, y: 0, z: -1 };
        localN = { x: 0, y: 1, z: 0 };
        w = p.sx; h = p.sz;
        break;
      case 'Bottom':
        localPos = { x: 0, y: -(p.sy * 0.5 + offset), z: 0 };
        localU = { x: 1, y: 0, z: 0 };
        localV = { x: 0, y: 0, z: 1 };
        localN = { x: 0, y: -1, z: 0 };
        w = p.sx; h = p.sz;
        break;
      case 'Front':
        localPos = { x: 0, y: 0, z: -(p.sz * 0.5 + offset) };
        localU = { x: -1, y: 0, z: 0 };
        localV = { x: 0, y: 1, z: 0 };
        localN = { x: 0, y: 0, z: -1 };
        w = p.sx; h = p.sy;
        break;
      case 'Back':
        localPos = { x: 0, y: 0, z: p.sz * 0.5 + offset };
        localU = { x: 1, y: 0, z: 0 };
        localV = { x: 0, y: 1, z: 0 };
        localN = { x: 0, y: 0, z: 1 };
        w = p.sx; h = p.sy;
        break;
      case 'Right':
        localPos = { x: p.sx * 0.5 + offset, y: 0, z: 0 };
        localU = { x: 0, y: 0, z: -1 };
        localV = { x: 0, y: 1, z: 0 };
        localN = { x: 1, y: 0, z: 0 };
        w = p.sz; h = p.sy;
        break;
      case 'Left':
        localPos = { x: -(p.sx * 0.5 + offset), y: 0, z: 0 };
        localU = { x: 0, y: 0, z: 1 };
        localV = { x: 0, y: 1, z: 0 };
        localN = { x: -1, y: 0, z: 0 };
        w = p.sz; h = p.sy;
        break;
    }
    const hasRot = hasNonZeroEuler(rot);
    const wp = hasRot ? rotateVecByEuler(localPos, rot[0], rot[1], rot[2]) : localPos;
    const wu = hasRot ? rotateVecByEuler(localU, rot[0], rot[1], rot[2]) : localU;
    const wv = hasRot ? rotateVecByEuler(localV, rot[0], rot[1], rot[2]) : localV;
    const wn = hasRot ? rotateVecByEuler(localN, rot[0], rot[1], rot[2]) : localN;
    const m = new Float32Array(16);
    m[0] = wu.x * w; m[1] = wu.y * w; m[2] = wu.z * w; m[3] = 0;
    m[4] = wv.x * h; m[5] = wv.y * h; m[6] = wv.z * h; m[7] = 0;
    m[8] = wn.x;     m[9] = wn.y;     m[10] = wn.z;    m[11] = 0;
    m[12] = p.x + wp.x;
    m[13] = p.y + wp.y;
    m[14] = p.z + wp.z;
    m[15] = 1;
    return m;
  };

  const normalToDecalFace = (p: GlStudioPart, worldNx: number, worldNy: number, worldNz: number): StudioDecalFace => {
    const rot = partRotations.get(p.id);
    const localN = rot && hasNonZeroEuler(rot)
      ? invRotateVecByEuler({ x: worldNx, y: worldNy, z: worldNz }, rot[0], rot[1], rot[2])
      : { x: worldNx, y: worldNy, z: worldNz };
    const ax = Math.abs(localN.x);
    const ay = Math.abs(localN.y);
    const az = Math.abs(localN.z);
    if (ay >= ax && ay >= az) return localN.y >= 0 ? 'Top' : 'Bottom';
    if (ax >= ay && ax >= az) return localN.x >= 0 ? 'Right' : 'Left';
    return localN.z >= 0 ? 'Back' : 'Front';
  };

  const clearPartMeshes = () => {
    for (const buf of customPartBuffers.values()) {
      gl.deleteBuffer(buf.vbo);
      gl.deleteVertexArray(buf.vao);
    }
    customPartBuffers.clear();
    partMeshes.clear();
    partRotations.clear();
    shadowDirty = true;
    markDirty();
    repaint?.();
  };

  const setPartMesh = (partId: number, spec: StudioPartMeshSpec | null) => {
    if (!spec) {
      const prevCustom = customPartBuffers.get(partId);
      if (prevCustom) {
        gl.deleteBuffer(prevCustom.vbo);
        gl.deleteVertexArray(prevCustom.vao);
        customPartBuffers.delete(partId);
      }
      if (!partMeshes.has(partId) && !prevCustom) return;
      partMeshes.delete(partId);
      shadowDirty = true;
      markDirty();
      return;
    }
    const existing = partMeshes.get(partId);
    const hasMeshUrl = Boolean(spec.meshUrl && spec.meshUrl.trim().length > 0);
    if (!hasMeshUrl && existing) {
      const nextScale: [number, number, number] = spec.scale ? [...spec.scale] : existing.scale;
      const nextFit = spec.fitToPartSize !== undefined ? Boolean(spec.fitToPartSize) : existing.fitToPartSize;
      const nextBlend = spec.blendOverBaseColor !== undefined ? Boolean(spec.blendOverBaseColor) : Boolean(existing.blendOverBaseColor);
      const nextHide = spec.hideUntilLoaded !== undefined ? Boolean(spec.hideUntilLoaded) : Boolean(existing.hideUntilLoaded);
      const nextTexUrl = spec.textureUrl || undefined;
      const texReadyOrPending =
        !nextTexUrl ||
        Boolean(existing.tex) ||
        texInflight.has(nextTexUrl) ||
        (assetFailUntil.get(nextTexUrl) || 0) > Date.now();
      if (
        texReadyOrPending &&
        existing.textureUrl === nextTexUrl &&
        existing.scale[0] === nextScale[0] &&
        existing.scale[1] === nextScale[1] &&
        existing.scale[2] === nextScale[2] &&
        existing.fitToPartSize === nextFit &&
        Boolean(existing.blendOverBaseColor) === nextBlend &&
        Boolean(existing.hideUntilLoaded) === nextHide
      ) {
        return;
      }
      // Updating only textureUrl (or scale) without wiping the existing mesh geometry.
      if (
        existing.scale[0] !== nextScale[0] ||
        existing.scale[1] !== nextScale[1] ||
        existing.scale[2] !== nextScale[2] ||
        existing.fitToPartSize !== nextFit ||
        Boolean(existing.hideUntilLoaded) !== nextHide
      ) {
        shadowDirty = true;
      }
      existing.scale = nextScale;
      existing.fitToPartSize = nextFit;
      existing.blendOverBaseColor = nextBlend;
      existing.hideUntilLoaded = nextHide;
      existing.textureUrl = nextTexUrl;
      existing.tex = nextTexUrl ? texCache.get(nextTexUrl) || null : null;
      if (
        nextTexUrl &&
        !existing.tex &&
        !texInflight.has(nextTexUrl) &&
        (assetFailUntil.get(nextTexUrl) || 0) <= Date.now()
      ) {
        const texUrl = nextTexUrl;
        texInflight.add(texUrl);
        runLimitedAssetFetch(async () => {
          try {
            const buf = await fetchImageBuffer(texUrl);
            if (destroyed) return;
            const decoded = await decodeImageFromBuffer(buf);
            try {
              if (destroyed) return;
              const tex = gl.createTexture()!;
              gl.bindTexture(gl.TEXTURE_2D, tex);
              gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, decoded.source);
              gl.generateMipmap(gl.TEXTURE_2D);
              gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
              gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
              gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
              gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
              if (anisoExt && maxAniso > 0) {
                gl.texParameterf(gl.TEXTURE_2D, anisoExt.TEXTURE_MAX_ANISOTROPY_EXT, Math.min(8, maxAniso));
              }
              texCache.set(texUrl, tex);
              for (const pm of partMeshes.values()) {
                if (pm.textureUrl === texUrl) pm.tex = tex;
              }
              markDirty();
              repaint?.();
            } finally {
              decoded.cleanup();
            }
          } catch (err) {
            assetFailUntil.set(texUrl, Date.now() + ASSET_FAIL_COOLDOWN_MS);
            console.warn(`[StudioWebGLViewport] failed to load mesh texture ${texUrl}:`, err);
          } finally {
            texInflight.delete(texUrl);
          }
        });
      }
      markDirty();
      return;
    }
    const meshUrlVal = hasMeshUrl ? spec.meshUrl : '';
    const scale: [number, number, number] = spec.scale ? [...spec.scale] : [1, 1, 1];
    const fitToPartSize = Boolean(spec.fitToPartSize);
    const blendOverBaseColor = Boolean(spec.blendOverBaseColor);
    const hideUntilLoaded = Boolean(spec.hideUntilLoaded);
    const meshReadyOrPending =
      !hasMeshUrl ||
      Boolean(existing?.mesh) ||
      meshInflight.has(meshUrlVal) ||
      (assetFailUntil.get(meshUrlVal) || 0) > Date.now();
    const texReadyOrPending =
      !spec.textureUrl ||
      Boolean(existing?.tex) ||
      texInflight.has(spec.textureUrl) ||
      (assetFailUntil.get(spec.textureUrl) || 0) > Date.now();
    if (
      existing &&
      meshReadyOrPending &&
      texReadyOrPending &&
      existing.meshUrl === meshUrlVal &&
      existing.textureUrl === spec.textureUrl &&
      existing.scale[0] === scale[0] &&
      existing.scale[1] === scale[1] &&
      existing.scale[2] === scale[2] &&
      existing.fitToPartSize === fitToPartSize &&
      Boolean(existing.blendOverBaseColor) === blendOverBaseColor &&
      Boolean(existing.hideUntilLoaded) === hideUntilLoaded
    ) {
      return;
    }
    const cachedMesh = hasMeshUrl ? meshCache.get(spec.meshUrl) || null : null;
    const entry: PartMeshEntry = {
      meshUrl: meshUrlVal,
      textureUrl: spec.textureUrl,
      scale,
      fitToPartSize,
      blendOverBaseColor,
      hideUntilLoaded,
      mesh: cachedMesh ? cachedMesh.buf : null,
      bounds: cachedMesh ? cachedMesh.bounds : null,
      tex: spec.textureUrl ? texCache.get(spec.textureUrl) || null : null,
    };
    const prevCustom = customPartBuffers.get(partId);
    if (prevCustom) {
      gl.deleteBuffer(prevCustom.vbo);
      gl.deleteVertexArray(prevCustom.vao);
      customPartBuffers.delete(partId);
    }
    partMeshes.set(partId, entry);
    shadowDirty = true;
    markDirty();

    if (
      hasMeshUrl &&
      !entry.mesh &&
      !meshInflight.has(spec.meshUrl) &&
      (assetFailUntil.get(spec.meshUrl) || 0) <= Date.now()
    ) {
      const meshUrl = spec.meshUrl;
      meshInflight.add(meshUrl);
      runLimitedAssetFetch(async () => {
        try {
          const res = await fetch(meshUrl);
          if (!res.ok) throw new Error(`HTTP ${res.status}`);
          const buf = await res.arrayBuffer();
          if (destroyed) return;
          const verts = parseRobloxMesh(buf);
          if (!verts || verts.length === 0) {
            assetFailUntil.set(meshUrl, Date.now() + ASSET_FAIL_COOLDOWN_MS);
            console.warn(`[StudioWebGLViewport] unsupported or invalid .mesh: ${meshUrl}`);
            return;
          }
          const uploaded = uploadMesh(gl, verts, 8);
          const bounds = computeMeshBounds(verts, 8);
          meshCache.set(meshUrl, { buf: uploaded, bounds });
          for (const pm of partMeshes.values()) {
            if (pm.meshUrl === meshUrl) {
              pm.mesh = uploaded;
              pm.bounds = bounds;
            }
          }
          shadowDirty = true;
          markDirty();
          repaint?.();
        } catch (err) {
          assetFailUntil.set(meshUrl, Date.now() + ASSET_FAIL_COOLDOWN_MS);
          console.warn(`[StudioWebGLViewport] failed to load mesh ${meshUrl}:`, err);
        } finally {
          meshInflight.delete(meshUrl);
        }
      });
    }

    if (
      spec.textureUrl &&
      !entry.tex &&
      !texInflight.has(spec.textureUrl) &&
      (assetFailUntil.get(spec.textureUrl) || 0) <= Date.now()
    ) {
      const texUrl = spec.textureUrl;
      texInflight.add(texUrl);
      runLimitedAssetFetch(async () => {
        try {
          const buf = await fetchImageBuffer(texUrl);
          if (destroyed) return;
          const decoded = await decodeImageFromBuffer(buf);
          try {
            if (destroyed) return;
            const tex = gl.createTexture()!;
            gl.bindTexture(gl.TEXTURE_2D, tex);
            gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, decoded.source);
            gl.generateMipmap(gl.TEXTURE_2D);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
            if (anisoExt && maxAniso > 0) {
              gl.texParameterf(gl.TEXTURE_2D, anisoExt.TEXTURE_MAX_ANISOTROPY_EXT, Math.min(8, maxAniso));
            }
            texCache.set(texUrl, tex);
            for (const pm of partMeshes.values()) {
              if (pm.textureUrl === texUrl) pm.tex = tex;
            }
            markDirty();
            repaint?.();
          } finally {
            decoded.cleanup();
          }
        } catch (err) {
          assetFailUntil.set(texUrl, Date.now() + ASSET_FAIL_COOLDOWN_MS);
          console.warn(`[StudioWebGLViewport] failed to load mesh texture ${texUrl}:`, err);
        } finally {
          texInflight.delete(texUrl);
        }
      });
    }
  };

  const setCustomPartGeometry = (partId: number, vertices: Float32Array, normals: Float32Array) => {
    const vertCount = Math.floor(vertices.length / 3);
    if (vertCount <= 0) {
      const prev = customPartBuffers.get(partId);
      if (prev) {
        gl.deleteBuffer(prev.vbo);
        gl.deleteVertexArray(prev.vao);
        customPartBuffers.delete(partId);
      }
      partMeshes.delete(partId);
      shadowDirty = true;
      markDirty();
      repaint?.();
      return;
    }
    const interleaved = new Float32Array(vertCount * 8);
    const hasNormals = normals && normals.length >= vertCount * 3;
    for (let i = 0; i < vertCount; i++) {
      const s = i * 3;
      const d = i * 8;
      interleaved[d] = vertices[s];
      interleaved[d + 1] = vertices[s + 1];
      interleaved[d + 2] = vertices[s + 2];
      interleaved[d + 3] = hasNormals ? normals[s] : 0;
      interleaved[d + 4] = hasNormals ? normals[s + 1] : 1;
      interleaved[d + 5] = hasNormals ? normals[s + 2] : 0;
      interleaved[d + 6] = 0;
      interleaved[d + 7] = 0;
    }
    let buf = customPartBuffers.get(partId);
    if (!buf) {
      const vao = gl.createVertexArray()!;
      const vbo = gl.createBuffer()!;
      buf = { vao, vbo };
      customPartBuffers.set(partId, buf);
    }
    gl.bindVertexArray(buf.vao);
    gl.bindBuffer(gl.ARRAY_BUFFER, buf.vbo);
    gl.bufferData(gl.ARRAY_BUFFER, interleaved, gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 32, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 32, 12);
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 2, gl.FLOAT, false, 32, 24);
    gl.bindVertexArray(null);

    partMeshes.set(partId, {
      meshUrl: `__custom_${partId}`,
      scale: [1, 1, 1],
      fitToPartSize: false,
      mesh: { vao: buf.vao, count: vertCount, mode: gl.TRIANGLES },
      bounds: null,
      tex: null,
    });
    shadowDirty = true;
    markDirty();
    repaint?.();
  };

  const setTerrainEngine = (engine: StudioTerrainEngine | null) => {
    if (terrainEngine !== engine) {
      terrainEngine = engine;
      terrainCachedEngine = null;
      terrainCachedVersion = -1;
      terrainHeightCachedEngine = null;
      terrainHeightCachedVersion = -1;
      hasTerrainHeightTex = false;
      terrainVertexCount = 0;
      terrainBrushHit = null;
      shadowDirty = true;
    }
    markDirty();
    repaint?.();
  };

  const setTerrainBrush = (brush: TerrainBrushState | null) => {
    terrainBrush = brush ? { ...brush } : null;
    if (!terrainBrush?.active) {
      terrainBrushPainting = false;
      terrainFlattenTargetY = undefined;
      terrainBrushHit = null;
    }
    markDirty();
    repaint?.();
  };
  let lastVP = mat4Identity();
  let lastInvVP = mat4Identity();
  let lastViewSelInvVP: Float32Array | null = null;
  let lastDrawCalls = 0;
  let hoveredGizmoIdx = -1;
  let hoveredGizmoTool = -1;
  let hoveredViewFace: ViewSelectorFace | null = null;
  let hoveredViewTarget: {
    face: ViewSelectorFace;
    dir: Vec3;
    label: string;
    dirParts: [number, number, number];
  } | null = null;
  let viewSelectorDrag: {
    pointerId: number;
    downTarget: { face: ViewSelectorFace; dir: Vec3; label: string; dirParts: [number, number, number] };
    startX: number;
    startY: number;
    lastX: number;
    lastY: number;
    dragged: boolean;
    focusCenter: Vec3;
    focusDist: number;
  } | null = null;
  let suppressNextClick = false;
  let luauAdornments: StudioLuauAdornment[] = [];

  interface CamSnapAnim {
    startMs: number;
    durationMs: number;
    fromYaw: number;
    fromPitch: number;
    toYaw: number;
    toPitch: number;
    focusCenter: Vec3;
    focusDist: number;
  }
  let camAnim: CamSnapAnim | null = null;

  const setLuauAdornments = (list: StudioLuauAdornment[]) => {
    luauAdornments = Array.isArray(list) ? list.slice() : [];
    markDirty();
    repaint?.();
  };

  const partRotations = new Map<number, [number, number, number]>();

  interface ParentMapEntry {
    parentId?: number;
    className?: string;
    inExplorer?: boolean;
  }
  let cachedParentExplorerRef: GlStudioExplorerItem[] | undefined = undefined;
  let cachedParentPartsRef: GlStudioPart[] | undefined = undefined;
  let cachedParentMap = new Map<number, ParentMapEntry>();

  const getParentMap = (st: GlStudioState): Map<number, ParentMapEntry> => {
    if (st.explorer === cachedParentExplorerRef && st.parts === cachedParentPartsRef) {
      return cachedParentMap;
    }
    const map = new Map<number, ParentMapEntry>();
    if (st.explorer) {
      for (const item of st.explorer) {
        map.set(item.id, { parentId: item.parentId, className: item.className, inExplorer: true });
      }
    }
    if (st.parts) {
      for (const p of st.parts) {
        const existing = map.get(p.id);
        if (!existing) {
          map.set(p.id, { parentId: p.parentId, className: p.className, inExplorer: false });
        } else if (existing.parentId === undefined && p.parentId !== undefined) {
          existing.parentId = p.parentId;
        }
      }
    }
    cachedParentExplorerRef = st.explorer;
    cachedParentPartsRef = st.parts;
    cachedParentMap = map;
    return map;
  };

  const isDescendantOfWorkspace = (st: GlStudioState, partId: number): boolean => {
    if (!st.explorer || st.explorer.length === 0) return true;
    const parentMap = getParentMap(st);
    const self = parentMap.get(partId);
    if (!self) return true;
    if (partId === 1 || self.className === 'Workspace') return true;
    let curId = self.parentId;
    if (curId === undefined || curId === 0) {
      return !self.inExplorer;
    }
    for (let depth = 0; depth < 64 && curId !== undefined && curId > 0; depth++) {
      if (curId === 1) return true;
      const entry = parentMap.get(curId);
      if (!entry) return false;
      if (entry.className === 'Workspace') return true;
      if (entry.parentId === undefined || entry.parentId === 0 || entry.parentId === curId) {
        return false;
      }
      curId = entry.parentId;
    }
    return false;
  };

  const expandSelectedPartIds = (st: GlStudioState | null, rawSelectedIds: Set<number>): Set<number> => {
    const out = new Set<number>();
    if (!st || !st.parts || rawSelectedIds.size === 0) return out;
    const parentMap = getParentMap(st);
    for (const p of st.parts) {
      if (!RENDERABLE_CLASSES.has(p.className)) continue;
      if (rawSelectedIds.has(p.id)) {
        out.add(p.id);
        continue;
      }
      let curId = parentMap.get(p.id)?.parentId ?? p.parentId;
      for (let depth = 0; depth < 64 && curId !== undefined && curId > 0; depth++) {
        if (rawSelectedIds.has(curId)) {
          out.add(p.id);
          break;
        }
        const entry = parentMap.get(curId);
        if (!entry || entry.parentId === undefined || entry.parentId === curId) break;
        curId = entry.parentId;
      }
    }
    return out;
  };

  const findTopModelOrToolAncestor = (st: GlStudioState, partId: number): number | null => {
    const parentMap = getParentMap(st);
    let topId: number | null = null;
    let curId = parentMap.get(partId)?.parentId;
    for (let depth = 0; depth < 64 && curId !== undefined && curId > 0; depth++) {
      const entry = parentMap.get(curId);
      if (!entry) break;
      if (entry.className === 'Workspace' || entry.className === 'DataModel') break;
      if (entry.className === 'Model' || entry.className === 'Tool') {
        topId = curId;
      }
      if (entry.parentId === undefined || entry.parentId === curId) break;
      curId = entry.parentId;
    }
    return topId;
  };

  const rotateVecAroundUnitAxis = (v: Vec3, axis: Vec3, angle: number): Vec3 => {
    const k = norm3(axis);
    const c = Math.cos(angle);
    const s = Math.sin(angle);
    const kv = dot3(k, v);
    const kxv = cross3(k, v);
    return {
      x: v.x * c + kxv.x * s + k.x * kv * (1 - c),
      y: v.y * c + kxv.y * s + k.y * kv * (1 - c),
      z: v.z * c + kxv.z * s + k.z * kv * (1 - c),
    };
  };

  interface ActiveDragGroupItem {
    id: number;
    startPos: Vec3;
    startSize: Vec3;
    startRot: [number, number, number];
    relPos: Vec3;
  }

  interface ActiveDrag {
    pointerId: number;
    mode: 'move' | 'scale' | 'freeform' | 'rotate' | 'pivot';
    tool: number;
    partId: number;
    axisIdx: number;
    axis: 0 | 1 | 2;
    axisSign: 1 | -1;
    dir: Vec3;
    localRot: [number, number, number];
    origin: Vec3;
    anchorSize: Vec3;
    startT: number;
    startPos: Vec3;
    startSize: Vec3;
    startRot: [number, number, number];
    startAngle: number;
    startClientX: number;
    startClientY: number;
    planeY: number;
    hitOffsetX: number;
    hitOffsetZ: number;
    dragged: boolean;
    selectId?: number;
    groupParts: ActiveDragGroupItem[];
    groupIdSet: Set<number>;
  }
  let activeDrag: ActiveDrag | null = null;

  const screenToRay = (clientX: number, clientY: number): { origin: Vec3; dir: Vec3 } => {
    const rect = canvas.getBoundingClientRect();
    const nx = ((clientX - rect.left) / Math.max(1, rect.width)) * 2 - 1;
    const ny = 1 - ((clientY - rect.top) / Math.max(1, rect.height)) * 2;
    const pNear = unproject(lastInvVP, nx, ny, -1);
    const pFar = unproject(lastInvVP, nx, ny, 1);
    return { origin: pNear, dir: norm3(sub3(pFar, pNear)) };
  };

  const rayAABB = (ro: Vec3, rd: Vec3, p: GlStudioPart, pad = 0): number | null => {
    const hx = p.sx * 0.5 + pad, hy = p.sy * 0.5 + pad, hz = p.sz * 0.5 + pad;
    const rot = partRotations.get(p.id);
    let min: number[];
    let max: number[];
    let ori: number[];
    let dir: number[];
    if (rot && (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0)) {
      const localO = invRotateVecByEuler({ x: ro.x - p.x, y: ro.y - p.y, z: ro.z - p.z }, rot[0], rot[1], rot[2]);
      const localD = invRotateVecByEuler(rd, rot[0], rot[1], rot[2]);
      min = [-hx, -hy, -hz];
      max = [hx, hy, hz];
      ori = [localO.x, localO.y, localO.z];
      dir = [localD.x, localD.y, localD.z];
    } else {
      min = [p.x - hx, p.y - hy, p.z - hz];
      max = [p.x + hx, p.y + hy, p.z + hz];
      ori = [ro.x, ro.y, ro.z];
      dir = [rd.x, rd.y, rd.z];
    }
    let tmin = -Infinity, tmax = Infinity;
    for (let i = 0; i < 3; i++) {
      if (Math.abs(dir[i]) < 1e-6) {
        if (ori[i] < min[i] || ori[i] > max[i]) return null;
      } else {
        let t1 = (min[i] - ori[i]) / dir[i];
        let t2 = (max[i] - ori[i]) / dir[i];
        if (t1 > t2) { const tmp = t1; t1 = t2; t2 = tmp; }
        tmin = Math.max(tmin, t1);
        tmax = Math.min(tmax, t2);
        if (tmin > tmax) return null;
      }
    }
    return tmax >= 0 ? (tmin >= 0 ? tmin : tmax) : null;
  };

  const rayAABBNormal = (ro: Vec3, rd: Vec3, p: GlStudioPart): { t: number; nx: number; ny: number; nz: number } | null => {
    const hx = p.sx * 0.5, hy = p.sy * 0.5, hz = p.sz * 0.5;
    const rot = partRotations.get(p.id);
    const hasRot = Boolean(rot && (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0));
    let min: number[];
    let max: number[];
    let ori: number[];
    let dir: number[];
    if (hasRot && rot) {
      const localO = invRotateVecByEuler({ x: ro.x - p.x, y: ro.y - p.y, z: ro.z - p.z }, rot[0], rot[1], rot[2]);
      const localD = invRotateVecByEuler(rd, rot[0], rot[1], rot[2]);
      min = [-hx, -hy, -hz];
      max = [hx, hy, hz];
      ori = [localO.x, localO.y, localO.z];
      dir = [localD.x, localD.y, localD.z];
    } else {
      min = [p.x - hx, p.y - hy, p.z - hz];
      max = [p.x + hx, p.y + hy, p.z + hz];
      ori = [ro.x, ro.y, ro.z];
      dir = [rd.x, rd.y, rd.z];
    }
    let tmin = -Infinity;
    let tmax = Infinity;
    let enterAxis = 1;
    let enterSign = 1;
    let exitAxis = 1;
    let exitSign = 1;
    for (let i = 0; i < 3; i++) {
      if (Math.abs(dir[i]) < 1e-6) {
        if (ori[i] < min[i] || ori[i] > max[i]) return null;
      } else {
        let t1 = (min[i] - ori[i]) / dir[i];
        let t2 = (max[i] - ori[i]) / dir[i];
        let sign1 = -1;
        let sign2 = 1;
        if (t1 > t2) {
          const tmp = t1;
          t1 = t2;
          t2 = tmp;
          sign1 = 1;
          sign2 = -1;
        }
        if (t1 > tmin) {
          tmin = t1;
          enterAxis = i;
          enterSign = sign1;
        }
        if (t2 < tmax) {
          tmax = t2;
          exitAxis = i;
          exitSign = sign2;
        }
        if (tmin > tmax) return null;
      }
    }
    const useEntry = tmin >= 0;
    const t = tmax >= 0 ? (useEntry ? tmin : tmax) : -1;
    if (t < 0) return null;
    const hitAxis = useEntry ? enterAxis : exitAxis;
    const hitSign = useEntry ? enterSign : exitSign;
    const localN: Vec3 = {
      x: hitAxis === 0 ? hitSign : 0,
      y: hitAxis === 1 ? hitSign : 0,
      z: hitAxis === 2 ? hitSign : 0,
    };
    const worldN = norm3(hasRot && rot ? rotateVecByEuler(localN, rot[0], rot[1], rot[2]) : localN);
    return { t, nx: worldN.x, ny: worldN.y, nz: worldN.z };
  };

  const raycastSurfaceImpl = (clientX: number, clientY: number, excludeIds?: Set<number>): SurfaceHit => {
    const { origin, dir } = screenToRay(clientX, clientY);
    let bestT = Infinity;
    let best: SurfaceHit | null = null;
    for (const p of lastState?.parts || []) {
      if (!RENDERABLE_CLASSES.has(p.className)) continue;
      if ((p.transparency || 0) >= 0.99) continue;
      if (excludeIds && excludeIds.has(p.id)) continue;
      if (lastState && !isDescendantOfWorkspace(lastState, p.id)) continue;
      const res = rayAABBNormal(origin, dir, p);
      if (res && res.t < bestT && res.t < 500) {
        bestT = res.t;
        best = {
          x: origin.x + dir.x * res.t,
          y: origin.y + dir.y * res.t,
          z: origin.z + dir.z * res.t,
          nx: res.nx,
          ny: res.ny,
          nz: res.nz,
          hitId: p.id,
        };
      }
    }
    if (terrainEngine?.hasTerrain) {
      const th = terrainEngine.raycast(origin, dir);
      if (th) {
        const tTerr = Math.hypot(th.x - origin.x, th.y - origin.y, th.z - origin.z);
        if (tTerr < bestT && tTerr < 500) {
          bestT = tTerr;
          best = {
            x: th.x,
            y: th.y,
            z: th.z,
            nx: 0,
            ny: 1,
            nz: 0,
            hitId: 0,
          };
        }
      }
    }
    if (best) return best;
    if (Math.abs(dir.y) > 1e-4) {
      const t = -origin.y / dir.y;
      if (t > 0 && t < 500) {
        return { x: origin.x + dir.x * t, y: 0, z: origin.z + dir.z * t, nx: 0, ny: 1, nz: 0, hitId: 0 };
      }
    }
    return { x: 0, y: 0, z: 0, nx: 0, ny: 1, nz: 0, hitId: 0 };
  };

  const raySphere = (ro: Vec3, rd: Vec3, center: Vec3, rad: number): number | null => {
    const oc = sub3(ro, center);
    const b = dot3(oc, rd);
    const c = dot3(oc, oc) - rad * rad;
    const disc = b * b - c;
    if (disc < 0) return null;
    const t = -b - Math.sqrt(disc);
    return t >= 0 ? t : null;
  };

  const closestAxisT = (ro: Vec3, rd: Vec3, axisOrigin: Vec3, axisDir: Vec3): { tAxis: number; dist: number; grazing: boolean } => {
    const w0 = sub3(axisOrigin, ro);
    const a = dot3(axisDir, axisDir);
    const b = dot3(axisDir, rd);
    const c = dot3(rd, rd);
    const d = dot3(axisDir, w0);
    const e = dot3(rd, w0);
    const denom = a * c - b * b;
    const cosAngle = a > 0 && c > 0 ? Math.abs(b) / Math.sqrt(a * c) : 1;
    const grazing = cosAngle > 0.94 || Math.abs(denom) <= 1e-6;
    let tAxis = 0, tRay = 0;
    if (!grazing) {
      tAxis = (b * e - c * d) / denom;
      tRay = (a * e - b * d) / denom;
    }
    if (tRay < 0) tRay = 0;
    const pA = add3(axisOrigin, scale3(axisDir, tAxis));
    const pR = add3(ro, scale3(rd, tRay));
    return { tAxis, dist: Math.hypot(pA.x - pR.x, pA.y - pR.y, pA.z - pR.z), grazing };
  };

  const getGizmoScale = (sp: GlStudioPart): number => {
    const dist = Math.max(2, Math.hypot(sp.x - cam.x, sp.y - cam.y, sp.z - cam.z));
    return Math.max(0.55, dist * 0.042);
  };

  const getRotateRingRadius = (half: number[], hScale: number): number =>
    Math.max(Math.max(half[0], half[1], half[2]) + ROTATE_RING_PAD_SCALE * hScale, ROTATE_RING_MIN_SCALE * hScale);

  const RING_DEFS: Array<{ r: Vec3; u: Vec3; n: Vec3; axis: 0 | 1 | 2; color: [number, number, number] }> = [
    { r: { x: 0, y: 1, z: 0 }, u: { x: 0, y: 0, z: 1 }, n: { x: 1, y: 0, z: 0 }, axis: 0, color: [1, 0, 0] },
    { r: { x: 0, y: 0, z: 1 }, u: { x: 1, y: 0, z: 0 }, n: { x: 0, y: 1, z: 0 }, axis: 1, color: [0, 1, 0] },
    { r: { x: 1, y: 0, z: 0 }, u: { x: 0, y: 1, z: 0 }, n: { x: 0, y: 0, z: 1 }, axis: 2, color: [0.15, 0.15, 1] },
  ];

  const rayRingAngle = (origin: Vec3, dir: Vec3, center: Vec3, rd: typeof RING_DEFS[number]): { dist: number; angle: number } | null => {
    const denom = dot3(dir, rd.n);
    if (Math.abs(denom) < 1e-4) return null;
    const t = dot3(sub3(center, origin), rd.n) / denom;
    if (t < 0) return null;
    const hit = add3(origin, scale3(dir, t));
    const v = sub3(hit, center);
    return { dist: Math.hypot(v.x, v.y, v.z), angle: Math.atan2(dot3(v, rd.u), dot3(v, rd.r)) };
  };

  const isPartLocked = (p: GlStudioPart): boolean =>
    Boolean(p.locked) || renderOpts.lockedPartIds.has(p.id);

  const getExpandedSelectedParts = (st: GlStudioState | null, rawSelectedIds: Set<number>, includeLocked = true): GlStudioPart[] => {
    if (!st || !st.parts) return [];
    const expanded = expandSelectedPartIds(st, rawSelectedIds);
    if (expanded.size === 0) return [];
    const out: GlStudioPart[] = [];
    for (const p of st.parts) {
      if (isBaseplatePart(p)) continue;
      if (!expanded.has(p.id)) continue;
      if (!isDescendantOfWorkspace(st, p.id)) continue;
      if (!includeLocked && isPartLocked(p)) continue;
      out.push(p);
    }
    return out;
  };

  const getGizmoAnchor = (sp: GlStudioPart): GlStudioPart => {
    if (!lastState?.parts) return sp;
    const sel = getExpandedSelectedParts(lastState, getCurrentSelectedSnapshot(), false);
    if (sel.length <= 1) {
      const target = sel.length === 1 ? sel[0] : sp;
      const piv = partPivotOffsets.get(target.id);
      if (piv && (Math.abs(piv.x) > 1e-6 || Math.abs(piv.y) > 1e-6 || Math.abs(piv.z) > 1e-6)) {
        const rot = partRotations.get(target.id);
        const wp = rot && hasNonZeroEuler(rot) ? rotateVecByEuler(piv, rot[0], rot[1], rot[2]) : piv;
        return { ...target, x: target.x + wp.x, y: target.y + wp.y, z: target.z + wp.z };
      }
      return target;
    }
    const gb = computeCombinedWorldBounds(
      sel.map((p) => ({
        x: p.x,
        y: p.y,
        z: p.z,
        sx: p.sx,
        sy: p.sy,
        sz: p.sz,
        rotation: partRotations.get(p.id),
      })),
    );
    if (!gb) return sp;
    const piv = partPivotOffsets.get(sp.id);
    const px = piv ? piv.x : 0;
    const py = piv ? piv.y : 0;
    const pz = piv ? piv.z : 0;
    return {
      ...sp,
      x: gb.center.x + px,
      y: gb.center.y + py,
      z: gb.center.z + pz,
      sx: gb.size.x,
      sy: gb.size.y,
      sz: gb.size.z,
    };
  };

  const getGizmoRotation = (sp: GlStudioPart, groupCount: number): [number, number, number] => {
    if (!renderOpts.localSpace) return [0, 0, 0];
    let targetId = sp.id;
    if (groupCount !== 1) {
      if (!lastState) return [0, 0, 0];
      const expanded = getExpandedSelectedParts(lastState, getCurrentSelectedSnapshot(), false);
      if (expanded.length === 0) return [0, 0, 0];
      const commonModelId = findTopModelOrToolAncestor(lastState, expanded[0].id);
      if (commonModelId === null) return [0, 0, 0];
      for (let i = 1; i < expanded.length; i++) {
        if (findTopModelOrToolAncestor(lastState, expanded[i].id) !== commonModelId) {
          return [0, 0, 0];
        }
      }
      const modelItem =
        lastState.explorer?.find((e) => e.id === commonModelId) ||
        lastState.parts?.find((p) => p.id === commonModelId);
      const primaryId = modelItem?.primaryPartId;
      if (primaryId && primaryId > 0) targetId = primaryId;
      else return [0, 0, 0];
    }
    const r = partRotations.get(targetId);
    if (!r || !hasNonZeroEuler(r)) return [0, 0, 0];
    return [r[0], r[1], r[2]];
  };

  const getOrientedRingDef = (rd: typeof RING_DEFS[number], rot: [number, number, number]): typeof RING_DEFS[number] => {
    if (!hasNonZeroEuler(rot)) return rd;
    return {
      ...rd,
      r: norm3(rotateVecByEuler(rd.r, rot[0], rot[1], rot[2])),
      u: norm3(rotateVecByEuler(rd.u, rot[0], rot[1], rot[2])),
      n: norm3(rotateVecByEuler(rd.n, rot[0], rot[1], rot[2])),
    };
  };

  const getOrientedAxisDir = (dir: Vec3, rot: [number, number, number]): Vec3 => {
    if (!hasNonZeroEuler(rot)) return dir;
    return norm3(rotateVecByEuler(dir, rot[0], rot[1], rot[2]));
  };

  const hitTestGizmo = (clientX: number, clientY: number): {
    idx: number;
    tAxis: number;
    angle: number;
    part: GlStudioPart;
    anchor: GlStudioPart;
    groupParts: GlStudioPart[];
    tool: number;
    dir: Vec3;
    localRot: [number, number, number];
  } | null => {
    if (!lastState || lastState.screen !== 1) return null;
    if (renderOpts.lockModeActive) return null;
    const tool = lastState.gizmoTool || 0;
    if (tool < 1 || tool > 4) return null;
    const groupParts = getExpandedSelectedParts(lastState, getCurrentSelectedSnapshot(), false);
    if (groupParts.length === 0) return null;
    const sp = groupParts.find((p) => p.id === lastState!.selectedId) || groupParts[0];
    if (!sp) return null;
    const anchor = getGizmoAnchor(sp);
    const localRot = getGizmoRotation(sp, groupParts.length);
    const { origin, dir } = screenToRay(clientX, clientY);
    const hScale = getGizmoScale(anchor);
    const center: Vec3 = { x: anchor.x, y: anchor.y, z: anchor.z };
    const half = [anchor.sx * 0.5, anchor.sy * 0.5, anchor.sz * 0.5];

    if (tool === 3 || tool === 4) {
      const ringRad = getRotateRingRadius(half, hScale);
      const tol = ROTATE_RING_HIT_TOL_SCALE * hScale;
      let bestRot: { idx: number; angle: number; score: number; n: Vec3 } | null = null;
      for (let i = 0; i < RING_DEFS.length; i++) {
        const rd = getOrientedRingDef(RING_DEFS[i], localRot);
        const res = rayRingAngle(origin, dir, center, rd);
        if (!res) continue;
        const err = Math.abs(res.dist - ringRad);
        if (err <= tol && (!bestRot || err < bestRot.score)) {
          bestRot = { idx: i, angle: res.angle, score: err, n: rd.n };
        }
      }
      if (tool === 3) {
        return bestRot ? { idx: bestRot.idx, tAxis: 0, angle: bestRot.angle, part: sp, anchor, groupParts, tool: 3, dir: bestRot.n, localRot } : null;
      }
      // For Transform (tool === 4), prefer scale/move arrows if directly under cursor, else rotate ring
      const scaleOff = 6.3 * hScale;
      let bestHandle: { idx: number; tAxis: number; score: number; aDir: Vec3; handleTool: number } | null = null;
      for (let i = 0; i < AXIS_DEFS.length; i++) {
        const a = AXIS_DEFS[i];
        const aDir = getOrientedAxisDir(a.dir, localRot);
        const ext = half[a.axis];
        const ballCenter = add3(center, scale3(aDir, ext + scaleOff));
        const hitT = raySphere(origin, dir, ballCenter, 0.72 * hScale);
        if (hitT !== null) {
          const hit = closestAxisT(origin, dir, center, aDir);
          if (!bestHandle || hitT < bestHandle.score) {
            bestHandle = { idx: i, tAxis: hit.tAxis, score: hitT, aDir, handleTool: 2 };
          }
        }
      }
      if (bestHandle) {
        return { idx: bestHandle.idx, tAxis: bestHandle.tAxis, angle: 0, part: sp, anchor, groupParts, tool: bestHandle.handleTool, dir: bestHandle.aDir, localRot };
      }
      for (let i = 0; i < AXIS_DEFS.length; i++) {
        const a = AXIS_DEFS[i];
        const aDir = getOrientedAxisDir(a.dir, localRot);
        const ext = half[a.axis];
        const startOff = ext + 0.6 * hScale;
        const endOff = startOff + 5.0 * hScale;
        const hit = closestAxisT(origin, dir, center, aDir);
        const tolMove = 0.52 * hScale;
        if (hit.tAxis >= startOff - 0.25 * hScale && hit.tAxis <= endOff + 0.35 * hScale && hit.dist <= tolMove) {
          if (!bestHandle || hit.dist < bestHandle.score) {
            bestHandle = { idx: i, tAxis: hit.tAxis, score: hit.dist, aDir, handleTool: 1 };
          }
        }
      }
      if (bestHandle) {
        return { idx: bestHandle.idx, tAxis: bestHandle.tAxis, angle: 0, part: sp, anchor, groupParts, tool: bestHandle.handleTool, dir: bestHandle.aDir, localRot };
      }
      return bestRot ? { idx: bestRot.idx, tAxis: 0, angle: bestRot.angle, part: sp, anchor, groupParts, tool: 3, dir: bestRot.n, localRot } : null;
    }

    let best: { idx: number; tAxis: number; score: number; aDir: Vec3 } | null = null;
    for (let i = 0; i < AXIS_DEFS.length; i++) {
      const a = AXIS_DEFS[i];
      const aDir = getOrientedAxisDir(a.dir, localRot);
      const ext = half[a.axis];
      if (tool === 1) {
        const startOff = ext + 0.6 * hScale;
        const endOff = startOff + 5.0 * hScale;
        const hit = closestAxisT(origin, dir, center, aDir);
        const tol = 0.52 * hScale;
        if (hit.tAxis >= startOff - 0.25 * hScale && hit.tAxis <= endOff + 0.35 * hScale && hit.dist <= tol) {
          if (!best || hit.dist < best.score) best = { idx: i, tAxis: hit.tAxis, score: hit.dist, aDir };
        }
      } else {
        const ballOff = ext + 1.5 * hScale;
        const ballCenter = add3(center, scale3(aDir, ballOff));
        const hitT = raySphere(origin, dir, ballCenter, 0.72 * hScale);
        if (hitT !== null) {
          const hit = closestAxisT(origin, dir, center, aDir);
          if (!best || hitT < best.score) best = { idx: i, tAxis: hit.tAxis, score: hitT, aDir };
        }
      }
    }
    return best ? { idx: best.idx, tAxis: best.tAxis, angle: 0, part: sp, anchor, groupParts, tool, dir: best.aDir, localRot } : null;
  };

  let lastSelectedIds = new Set<number>();
  let dragSelect: DragSelectState = createDragSelectState();
  let dragSelectPointerId: number | null = null;
  let terrainBrushPointerId: number | null = null;

  const readDragModifiers = (ev: MouseEvent | PointerEvent): DragSelectModifiers => ({
    ctrlKey: Boolean(ev.ctrlKey),
    metaKey: Boolean(ev.metaKey),
    shiftKey: Boolean(ev.shiftKey),
  });

  const getCurrentSelectedSnapshot = (): Set<number> => {
    const out = new Set<number>(lastSelectedIds);
    if (out.size === 0 && lastState && lastState.selectedId > 0) {
      out.add(lastState.selectedId);
    }
    return out;
  };

  const getPartHalfExtentsWorld = (p: GlStudioPart, sx: number, sy: number, sz: number): [number, number, number] => {
    const rot = partRotations.get(p.id);
    if (rot && (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0)) {
      const rm = mat4FromTRSEuler(0, 0, 0, rot[0], rot[1], rot[2], sx, sy, sz);
      return [
        (Math.abs(rm[0]) + Math.abs(rm[4]) + Math.abs(rm[8])) * 0.5,
        (Math.abs(rm[1]) + Math.abs(rm[5]) + Math.abs(rm[9])) * 0.5,
        (Math.abs(rm[2]) + Math.abs(rm[6]) + Math.abs(rm[10])) * 0.5,
      ];
    }
    return [sx * 0.5, sy * 0.5, sz * 0.5];
  };

  const wouldCollide = (
    partId: number,
    nx: number, ny: number, nz: number,
    nsx: number, nsy: number, nsz: number,
    excludeIds?: Set<number>,
  ): boolean => {
    if (!renderOpts.collisionsEnabled || !lastState?.parts) return false;
    const moving = lastState.parts.find((p) => p.id === partId);
    if (!moving || moving.canCollide === false || !isDescendantOfWorkspace(lastState, moving.id)) return false;
    const [mhx, mhy, mhz] = getPartHalfExtentsWorld(moving, nsx, nsy, nsz);
    const eps = 1e-3;
    const mMinX = nx - mhx, mMaxX = nx + mhx;
    const mMinY = ny - mhy, mMaxY = ny + mhy;
    const mMinZ = nz - mhz, mMaxZ = nz + mhz;
    for (const other of lastState.parts) {
      if (other.id === partId || lastSelectedIds.has(other.id) || (excludeIds && excludeIds.has(other.id))) continue;
      if (!RENDERABLE_CLASSES.has(other.className)) continue;
      if (!isDescendantOfWorkspace(lastState, other.id)) continue;
      if (other.canCollide === false) continue;
      if ((other.transparency || 0) >= 0.99) continue;
      const [ohx, ohy, ohz] = getPartHalfExtentsWorld(other, other.sx, other.sy, other.sz);
      const oMinX = other.x - ohx, oMaxX = other.x + ohx;
      const oMinY = other.y - ohy, oMaxY = other.y + ohy;
      const oMinZ = other.z - ohz, oMaxZ = other.z + ohz;
      // Resting flush on top of the Baseplate (or another surface) is allowed.
      if (isBaseplatePart(other) && mMinY >= oMaxY - eps) continue;
      if (
        mMaxX - eps > oMinX && mMinX + eps < oMaxX &&
        mMaxY - eps > oMinY && mMinY + eps < oMaxY &&
        mMaxZ - eps > oMinZ && mMinZ + eps < oMaxZ
      ) {
        return true;
      }
    }
    return false;
  };

  const binarySearchMaxT = (test: (t: number) => boolean): number => {
    if (test(1)) return 1;
    let lo = 0;
    let hi = 1;
    for (let i = 0; i < 8; i++) {
      const mid = (lo + hi) * 0.5;
      if (test(mid)) lo = mid;
      else hi = mid;
    }
    return lo;
  };

  const anyGroupPartCollidesAt = (
    groupParts: ActiveDragGroupItem[],
    dx: number,
    dy: number,
    dz: number,
    excludeIds: Set<number>,
  ): boolean => {
    for (const gp of groupParts) {
      if (
        wouldCollide(
          gp.id,
          gp.startPos.x + dx,
          gp.startPos.y + dy,
          gp.startPos.z + dz,
          gp.startSize.x,
          gp.startSize.y,
          gp.startSize.z,
          excludeIds,
        )
      ) {
        return true;
      }
    }
    return false;
  };

  const resolveMoveDeltaWithCollisions = (
    groupParts: ActiveDragGroupItem[],
    dx: number,
    dy: number,
    dz: number,
    excludeIds: Set<number>,
  ): { dx: number; dy: number; dz: number } => {
    if (!renderOpts.collisionsEnabled) return { dx, dy, dz };
    if (!anyGroupPartCollidesAt(groupParts, dx, dy, dz, excludeIds)) return { dx, dy, dz };
    // Binary-search along the drag vector so parts stop flush instead of halting with a gap.
    const t = binarySearchMaxT((f) => !anyGroupPartCollidesAt(groupParts, dx * f, dy * f, dz * f, excludeIds));
    let cdx = dx * t;
    let cdy = dy * t;
    let cdz = dz * t;
    const remX = dx - cdx;
    const remZ = dz - cdz;
    const remY = dy - cdy;
    if (Math.abs(remX) > 1e-4) {
      const tx = binarySearchMaxT((f) => !anyGroupPartCollidesAt(groupParts, cdx + remX * f, cdy, cdz, excludeIds));
      cdx += remX * tx;
    }
    if (Math.abs(remZ) > 1e-4) {
      const tz = binarySearchMaxT((f) => !anyGroupPartCollidesAt(groupParts, cdx, cdy, cdz + remZ * f, excludeIds));
      cdz += remZ * tz;
    }
    if (Math.abs(remY) > 1e-4) {
      const ty = binarySearchMaxT((f) => !anyGroupPartCollidesAt(groupParts, cdx, cdy + remY * f, cdz, excludeIds));
      cdy += remY * ty;
    }
    return { dx: cdx, dy: cdy, dz: cdz };
  };

  const getFocusDistance = (): number => {
    if (lastState?.parts) {
      const sel = getExpandedSelectedParts(lastState, getCurrentSelectedSnapshot(), true);
      if (sel.length === 1) {
        const sp = sel[0];
        return clamp(Math.hypot(sp.x - cam.x, sp.y - cam.y, sp.z - cam.z), 4, 200);
      }
      if (sel.length > 1) {
        const gb = computeCombinedWorldBounds(
          sel.map((p) => ({
            x: p.x,
            y: p.y,
            z: p.z,
            sx: p.sx,
            sy: p.sy,
            sz: p.sz,
            rotation: partRotations.get(p.id),
          })),
        );
        if (gb) {
          return clamp(Math.hypot(gb.center.x - cam.x, gb.center.y - cam.y, gb.center.z - cam.z), 4, 200);
        }
      }
    }
    const b = getBasis();
    if (Math.abs(b.forward.y) > 1e-4) {
      const t = -cam.y / b.forward.y;
      if (t > 0) return clamp(t, 4, 200);
    }
    return 24;
  };

  const pickPartAtScreen = (
    clientX: number,
    clientY: number,
    includeLocked = false,
    includeBaseplate = false,
  ): GlStudioPart | null => {
    if (!lastState || lastState.screen !== 1) return null;
    const { origin, dir } = screenToRay(clientX, clientY);
    let bestPart: GlStudioPart | null = null;
    let bestT = Infinity;
    for (const p of lastState.parts || []) {
      if (!RENDERABLE_CLASSES.has(p.className)) continue;
      if (!includeBaseplate && isBaseplatePart(p)) continue;
      if (!isDescendantOfWorkspace(lastState, p.id)) continue;
      if ((p.transparency || 0) >= 0.99) continue;
      if (!includeLocked && isPartLocked(p)) continue;
      const t = rayAABB(origin, dir, p);
      if (t !== null && t < bestT) {
        bestT = t;
        bestPart = p;
      }
    }
    return bestPart;
  };

  const hitTestPivot = (clientX: number, clientY: number): boolean => {
    if (!renderOpts.pivotEditMode) return false;
    if (!lastState || lastState.screen !== 1) return false;
    const tool = lastState.gizmoTool || 0;
    if (tool < 1 || tool > 4) return false;
    const groupParts = getExpandedSelectedParts(lastState, getCurrentSelectedSnapshot(), false);
    if (groupParts.length === 0) return false;
    const sp = groupParts.find((p) => p.id === lastState!.selectedId) || groupParts[0];
    if (!sp) return false;
    const anchor = getGizmoAnchor(sp);
    const clipX = lastVP[0] * anchor.x + lastVP[4] * anchor.y + lastVP[8] * anchor.z + lastVP[12];
    const clipY = lastVP[1] * anchor.x + lastVP[5] * anchor.y + lastVP[9] * anchor.z + lastVP[13];
    const clipW = lastVP[3] * anchor.x + lastVP[7] * anchor.y + lastVP[11] * anchor.z + lastVP[15];
    if (clipW <= 0.05) return false;
    const ndcX = clipX / clipW;
    const ndcY = clipY / clipW;
    const rect = canvas.getBoundingClientRect();
    if (rect.width <= 0 || rect.height <= 0) return false;
    const sx = rect.left + (ndcX * 0.5 + 0.5) * rect.width;
    const sy = rect.top + (0.5 - ndcY * 0.5) * rect.height;
    return Math.hypot(clientX - sx, clientY - sy) <= PIVOT_HIT_RADIUS_PX;
  };

  const getViewSelectorCssRect = () => {
    const rect = canvas.getBoundingClientRect();
    const size = VIEW_SEL_SIZE_CSS;
    const left = rect.right - VIEW_SEL_PAD_CSS - size;
    const top = rect.top + VIEW_SEL_PAD_CSS;
    return { left, top, right: left + size, bottom: top + size, size };
  };

  const hitTestViewSelectorTarget = (
    clientX: number,
    clientY: number,
  ): { face: ViewSelectorFace; dir: Vec3; label: string; dirParts: [number, number, number] } | null => {
    if (renderOpts.showViewSelector === false) return null;
    if (!lastState || lastState.screen !== 1 || !lastViewSelInvVP) return null;
    const vr = getViewSelectorCssRect();
    if (clientX < vr.left || clientX > vr.right || clientY < vr.top || clientY > vr.bottom) {
      return null;
    }
    const nx = ((clientX - vr.left) / vr.size) * 2 - 1;
    const ny = 1 - ((clientY - vr.top) / vr.size) * 2;
    const pNear = unproject(lastViewSelInvVP, nx, ny, -1);
    const pFar = unproject(lastViewSelInvVP, nx, ny, 1);
    const rd = norm3(sub3(pFar, pNear));
    const ori = [pNear.x, pNear.y, pNear.z];
    const dir = [rd.x, rd.y, rd.z];
    let tmin = -Infinity;
    let tmax = Infinity;
    let hitAxis = -1;
    let hitSign = 1;
    for (let i = 0; i < 3; i++) {
      if (Math.abs(dir[i]) < 1e-6) {
        if (ori[i] < -0.5 || ori[i] > 0.5) return null;
      } else {
        let t1 = (-0.5 - ori[i]) / dir[i];
        let t2 = (0.5 - ori[i]) / dir[i];
        let sign = -1;
        if (t1 > t2) {
          const tmp = t1; t1 = t2; t2 = tmp;
          sign = 1;
        }
        if (t1 > tmin) {
          tmin = t1;
          hitAxis = i;
          hitSign = sign;
        }
        tmax = Math.min(tmax, t2);
        if (tmin > tmax) return null;
      }
    }
    if (tmax < 0 || hitAxis < 0) return null;
    const tHit = tmin >= 0 ? tmin : tmax;
    const hitPt = [
      ori[0] + dir[0] * tHit,
      ori[1] + dir[1] * tHit,
      ori[2] + dir[2] * tHit,
    ];
    const EDGE_THRESH = 0.28;
    const dirParts = [0, 0, 0];
    dirParts[hitAxis] = hitSign;
    for (let i = 0; i < 3; i++) {
      if (i === hitAxis) continue;
      if (Math.abs(hitPt[i]) > EDGE_THRESH) {
        dirParts[i] = hitPt[i] > 0 ? 1 : -1;
      }
    }
    const face: ViewSelectorFace =
      hitAxis === 0
        ? hitSign > 0 ? 'right' : 'left'
        : hitAxis === 1
          ? hitSign > 0 ? 'top' : 'bottom'
          : hitSign > 0 ? 'front' : 'back';
    const labelParts: string[] = [];
    if (dirParts[1] > 0) labelParts.push('top');
    else if (dirParts[1] < 0) labelParts.push('bottom');
    if (dirParts[2] > 0) labelParts.push('front');
    else if (dirParts[2] < 0) labelParts.push('back');
    if (dirParts[0] > 0) labelParts.push('right');
    else if (dirParts[0] < 0) labelParts.push('left');
    return {
      face,
      dir: norm3({ x: dirParts[0], y: dirParts[1], z: dirParts[2] }),
      label: labelParts.join('-') || face,
      dirParts: [dirParts[0], dirParts[1], dirParts[2]],
    };
  };

  const hitTestViewSelector = (clientX: number, clientY: number): ViewSelectorFace | null => {
    const t = hitTestViewSelectorTarget(clientX, clientY);
    return t ? t.face : null;
  };

  const getFocusCenter = (): Vec3 => {
    if (lastState?.parts) {
      const sel = getExpandedSelectedParts(lastState, getCurrentSelectedSnapshot(), true);
      if (sel.length === 1) return { x: sel[0].x, y: sel[0].y, z: sel[0].z };
      if (sel.length > 1) {
        const gb = computeCombinedWorldBounds(
          sel.map((p) => ({
            x: p.x,
            y: p.y,
            z: p.z,
            sx: p.sx,
            sy: p.sy,
            sz: p.sz,
            rotation: partRotations.get(p.id),
          })),
        );
        if (gb) return { x: gb.center.x, y: gb.center.y, z: gb.center.z };
      }
    }
    const b = getBasis();
    const dist = getFocusDistance();
    return add3({ x: cam.x, y: cam.y, z: cam.z }, scale3(b.forward, dist));
  };

  const snapCameraToDir = (rawDir: Vec3) => {
    const n = norm3(rawDir);
    const fwd = { x: -n.x, y: -n.y, z: -n.z };
    const toPitch = clamp(Math.asin(clamp(fwd.y, -1, 1)), -ORBIT_PITCH_LIMIT, ORBIT_PITCH_LIMIT);
    const horiz = Math.hypot(fwd.x, fwd.z);
    const targetYaw = horiz > 1e-4 ? Math.atan2(fwd.x, -fwd.z) : cam.yaw;
    const focusCenter = getFocusCenter();
    const focusDist = getFocusDistance();
    // Shortest angular delta for yaw interpolation
    let dy = (targetYaw - cam.yaw) % (Math.PI * 2);
    if (dy > Math.PI) dy -= Math.PI * 2;
    if (dy < -Math.PI) dy += Math.PI * 2;
    camAnim = {
      startMs: typeof performance !== 'undefined' ? performance.now() : Date.now(),
      durationMs: 220,
      fromYaw: cam.yaw,
      fromPitch: cam.pitch,
      toYaw: cam.yaw + dy,
      toPitch,
      focusCenter,
      focusDist,
    };
    markDirty();
    repaint?.();
  };

  const snapCameraToFace = (face: ViewSelectorFace) => {
    const dirs: Record<ViewSelectorFace, Vec3> = {
      front: { x: 0, y: 0, z: 1 },
      back: { x: 0, y: 0, z: -1 },
      right: { x: 1, y: 0, z: 0 },
      left: { x: -1, y: 0, z: 0 },
      top: { x: 0, y: 1, z: 0 },
      bottom: { x: 0, y: -1, z: 0 },
    };
    const d = dirs[face];
    if (!d) return;
    snapCameraToDir(d);
  };

  const resolveHoverCursor = (clientX?: number, clientY?: number): string => {
    if (activeDrag) return 'grabbing';
    if (hoveredViewFace) return 'pointer';
    if (hoveredGizmoIdx >= 0) {
      return (hoveredGizmoTool === 1 || lastState?.gizmoTool === 1) ? 'move' : 'pointer';
    }
    if (hoveredPivot) return 'pointer';
    // DragSelecting.luau:88-92: Studio uses the standard arrow cursor during drag-select, not crosshair.
    if (dragSelect.dragging) return 'default';
    if (clientX !== undefined && clientY !== undefined) {
      const hoveredAny = pickPartAtScreen(clientX, clientY, true);
      if (hoveredAny) {
        if (renderOpts.lockModeActive) return 'pointer';
        if (isPartLocked(hoveredAny)) return 'not-allowed';
        return 'grab';
      }
    }
    return 'default';
  };

  // Studio 0.578 center-point frustum hit test (DraggerFramework/Utility/DragSelector.luau:60-169,242-265).
  const pickPartsInScreenRect = (x1: number, y1: number, x2: number, y2: number): number[] => {
    if (!lastState || !lastState.parts) return [];
    const rect = canvas.getBoundingClientRect();
    if (rect.width <= 0 || rect.height <= 0) return [];
    const dragRect = normalizeDragRect({ x: x1, y: y1 }, { x: x2, y: y2 });
    if (dragRect.width <= 0 || dragRect.height <= 0) return [];
    const planes = buildMarqueeFrustumPlanes(dragRect, screenToRay);
    const candidates: DragSelectCandidate[] = [];
    for (const p of lastState.parts) {
      if (!RENDERABLE_CLASSES.has(p.className) || isBaseplatePart(p)) continue;
      if (p.className === 'Terrain' || p.name === 'Terrain') continue;
      if (!isDescendantOfWorkspace(lastState, p.id)) continue;
      if ((p.transparency || 0) >= 0.99) continue;
      if (isPartLocked(p)) continue;
      candidates.push({ id: p.id, center: { x: p.x, y: p.y, z: p.z } });
    }
    return hitTestDragSelectFrustum(candidates, planes);
  };

  const buildDragGroup = (parts: GlStudioPart[], origin: Vec3): { items: ActiveDragGroupItem[]; idSet: Set<number> } => {
    const items: ActiveDragGroupItem[] = [];
    const idSet = new Set<number>();
    for (const p of parts) {
      const r = partRotations.get(p.id) || [0, 0, 0];
      items.push({
        id: p.id,
        startPos: { x: p.x, y: p.y, z: p.z },
        startSize: { x: p.sx, y: p.sy, z: p.sz },
        startRot: [r[0], r[1], r[2]],
        relPos: { x: p.x - origin.x, y: p.y - origin.y, z: p.z - origin.z },
      });
      idSet.add(p.id);
    }
    return { items, idSet };
  };

  const onPointerDown = (ev: PointerEvent) => {
    if (destroyed) return;
    if (ev.button === 1 || ev.button === 2) {
      if (viewSelectorDrag) return;
      orbitDragging = true;
      orbitPointerId = ev.pointerId;
      try { canvas.setPointerCapture(ev.pointerId); } catch {}
      if (ev.button === 2) {
        rightMouseDown = true;
        rightMouseDownAt = Date.now();
        rightMouseStartX = ev.clientX;
        rightMouseStartY = ev.clientY;
        rightMouseDragged = false;
      }
      markDirty();
      return;
    }
    if (ev.button !== 0) return;
    const vsTarget = orbitDragging ? null : hitTestViewSelectorTarget(ev.clientX, ev.clientY);
    if (vsTarget) {
      ev.preventDefault();
      ev.stopPropagation();
      camAnim = null;
      viewSelectorDrag = {
        pointerId: ev.pointerId,
        downTarget: vsTarget,
        startX: ev.clientX,
        startY: ev.clientY,
        lastX: ev.clientX,
        lastY: ev.clientY,
        dragged: false,
        focusCenter: getFocusCenter(),
        focusDist: getFocusDistance(),
      };
      hoveredViewTarget = vsTarget;
      hoveredViewFace = vsTarget.face;
      canvas.style.cursor = 'pointer';
      try { canvas.setPointerCapture(ev.pointerId); } catch {}
      markDirty();
      repaint?.();
      return;
    }
    viewSelectorDrag = null;
    if (terrainBrush?.active && terrainEngine && lastState?.screen === 1) {
      const { origin, dir } = screenToRay(ev.clientX, ev.clientY);
      const hit = terrainEngine.raycast(origin, dir);
      if (hit) {
        ev.preventDefault();
        ev.stopPropagation();
        terrainBrushPainting = true;
        terrainBrushPointerId = ev.pointerId;
        terrainBrushHit = hit;
        terrainFlattenTargetY = hit.y;
        terrainEngine.applyBrush({
          tool: terrainBrush.tool,
          wx: hit.x,
          wz: hit.z,
          radius: terrainBrush.radius,
          strength: terrainBrush.strength,
          shape: terrainBrush.shape,
          material: terrainBrush.material,
          targetY:
            terrainBrush.tool === 'flatten' || terrainBrush.tool === 'seaLevel'
              ? terrainFlattenTargetY
              : undefined,
        });
        canvas.style.cursor = 'crosshair';
        try { canvas.setPointerCapture(ev.pointerId); } catch {}
        markDirty();
        repaint?.();
        return;
      }
    }
    if (renderOpts.lockModeActive) return;
    if (activeDrag || dragSelect.active) return;
    markDirty();
    const hit = hitTestGizmo(ev.clientX, ev.clientY);
    if (hit) {
      ev.preventDefault();
      ev.stopPropagation();
      const curRot = partRotations.get(hit.part.id) || [0, 0, 0];
      const isRot = hit.tool === 3;
      const isPivotMove = Boolean(renderOpts.pivotEditMode && hit.tool === 1);
      const a = isRot ? RING_DEFS[hit.idx] : AXIS_DEFS[hit.idx];
      const anchorOrigin: Vec3 = { x: hit.anchor.x, y: hit.anchor.y, z: hit.anchor.z };
      const grp = buildDragGroup(hit.groupParts, anchorOrigin);
      const axisSign: 1 | -1 = isRot ? 1 : (hit.idx % 2 === 0 ? 1 : -1);
      const curPiv = partPivotOffsets.get(hit.part.id) || { x: 0, y: 0, z: 0 };
      activeDrag = {
        pointerId: ev.pointerId,
        mode: isPivotMove ? 'pivot' : isRot ? 'rotate' : hit.tool === 2 ? 'scale' : 'move',
        tool: hit.tool,
        partId: hit.part.id,
        axisIdx: hit.idx,
        axis: a.axis,
        axisSign,
        dir: hit.dir,
        localRot: hit.localRot,
        origin: anchorOrigin,
        anchorSize: { x: hit.anchor.sx, y: hit.anchor.sy, z: hit.anchor.sz },
        startT: hit.tAxis,
        startPos: isPivotMove ? { x: curPiv.x, y: curPiv.y, z: curPiv.z } : { x: hit.part.x, y: hit.part.y, z: hit.part.z },
        startSize: { x: hit.part.sx, y: hit.part.sy, z: hit.part.sz },
        startRot: [curRot[0], curRot[1], curRot[2]],
        startAngle: hit.angle,
        startClientX: ev.clientX,
        startClientY: ev.clientY,
        planeY: hit.part.y,
        hitOffsetX: 0,
        hitOffsetZ: 0,
        dragged: true,
        groupParts: grp.items,
        groupIdSet: grp.idSet,
      };
      hoveredGizmoIdx = hit.idx;
      hoveredGizmoTool = hit.tool;
      canvas.style.cursor = 'grabbing';
      try { canvas.setPointerCapture(ev.pointerId); } catch {}
      return;
    }

    // Direct PivotRing drag updates part pivot offset only in Pivot Editor mode.
    if (renderOpts.pivotEditMode && hitTestPivot(ev.clientX, ev.clientY) && lastState && lastState.screen === 1) {
      const groupParts = getExpandedSelectedParts(lastState, getCurrentSelectedSnapshot(), false);
      const sp = groupParts.find((p) => p.id === lastState!.selectedId) || groupParts[0];
      if (sp) {
        ev.preventDefault();
        ev.stopPropagation();
        const anchor = getGizmoAnchor(sp);
        const curRot = partRotations.get(sp.id) || [0, 0, 0];
        const curPiv = partPivotOffsets.get(sp.id) || { x: 0, y: 0, z: 0 };
        const anchorOrigin: Vec3 = { x: anchor.x, y: anchor.y, z: anchor.z };
        const grp = buildDragGroup(groupParts, anchorOrigin);
        activeDrag = {
          pointerId: ev.pointerId,
          mode: 'pivot',
          tool: lastState.gizmoTool || 1,
          partId: sp.id,
          axisIdx: -1,
          axis: 0,
          axisSign: 1,
          dir: getBasis().forward,
          localRot: [curRot[0], curRot[1], curRot[2]],
          origin: anchorOrigin,
          anchorSize: { x: anchor.sx, y: anchor.sy, z: anchor.sz },
          startT: 0,
          startPos: { x: curPiv.x, y: curPiv.y, z: curPiv.z },
          startSize: { x: sp.sx, y: sp.sy, z: sp.sz },
          startRot: [curRot[0], curRot[1], curRot[2]],
          startAngle: 0,
          startClientX: ev.clientX,
          startClientY: ev.clientY,
          planeY: anchor.y,
          hitOffsetX: 0,
          hitOffsetZ: 0,
          dragged: true,
          groupParts: grp.items,
          groupIdSet: grp.idSet,
        };
        hoveredPivot = true;
        canvas.style.cursor = 'grabbing';
        try { canvas.setPointerCapture(ev.pointerId); } catch {}
        return;
      }
    }

    // Freeform drag: grab any non-Baseplate part directly and drag across its horizontal plane
    if (!lastState || lastState.screen !== 1) return;
    const { origin, dir } = screenToRay(ev.clientX, ev.clientY);
    let bestPart: GlStudioPart | null = null;
    let bestT = Infinity;
    for (const p of lastState.parts || []) {
      if (!RENDERABLE_CLASSES.has(p.className) || isBaseplatePart(p)) continue;
      if (!isDescendantOfWorkspace(lastState, p.id)) continue;
      if ((p.transparency || 0) >= 0.99) continue;
      if (isPartLocked(p)) continue;
      const t = rayAABB(origin, dir, p);
      if (t !== null && t < bestT) {
        bestT = t;
        bestPart = p;
      }
    }
    if (bestPart && !ev.ctrlKey && !ev.metaKey && !ev.shiftKey) {
      const planeT = Math.abs(dir.y) > 1e-4 ? (bestPart.y - origin.y) / dir.y : bestT;
      const hitX = origin.x + dir.x * planeT;
      const hitZ = origin.z + dir.z * planeT;
      const expandedParts = getExpandedSelectedParts(lastState, getCurrentSelectedSnapshot(), false);
      const isInExpanded = expandedParts.some((p) => p.id === bestPart!.id);
      let dragParts: GlStudioPart[] = isInExpanded ? expandedParts : [bestPart];
      let selectId: number | undefined;
      if (!isInExpanded) {
        const topModelId = !ev.altKey ? findTopModelOrToolAncestor(lastState, bestPart.id) : null;
        if (topModelId !== null) {
          const modelParts = getExpandedSelectedParts(lastState, new Set([topModelId]), false);
          if (modelParts.length > 0) {
            dragParts = modelParts;
          }
          selectId = topModelId;
        } else {
          selectId = bestPart.id;
        }
      }
      const dragOrigin: Vec3 = { x: bestPart.x, y: bestPart.y, z: bestPart.z };
      const grp = buildDragGroup(dragParts, dragOrigin);
      activeDrag = {
        pointerId: ev.pointerId,
        mode: 'freeform',
        tool: 0,
        partId: bestPart.id,
        axisIdx: -1,
        axis: 0,
        axisSign: 1,
        dir: { x: 1, y: 0, z: 0 },
        localRot: [0, 0, 0],
        origin: dragOrigin,
        anchorSize: { x: bestPart.sx, y: bestPart.sy, z: bestPart.sz },
        startT: 0,
        startPos: { x: bestPart.x, y: bestPart.y, z: bestPart.z },
        startSize: { x: bestPart.sx, y: bestPart.sy, z: bestPart.sz },
        startRot: [0, 0, 0],
        startAngle: 0,
        startClientX: ev.clientX,
        startClientY: ev.clientY,
        planeY: bestPart.y,
        hitOffsetX: bestPart.x - hitX,
        hitOffsetZ: bestPart.z - hitZ,
        dragged: false,
        selectId,
        groupParts: grp.items,
        groupIdSet: grp.idSet,
      };
      try { canvas.setPointerCapture(ev.pointerId); } catch {}
    } else {
      // DraggerToolModel.luau:108 & MoveDragger/Bin/main.luau:91: AllowDragSelect = true in all dragger tools (0..3).
      dragSelect = beginDragSelect(ev.clientX, ev.clientY, readDragModifiers(ev), getCurrentSelectedSnapshot());
      dragSelectPointerId = ev.pointerId;
      try { canvas.setPointerCapture(ev.pointerId); } catch {}
    }
  };

  const onPointerMove = (ev: PointerEvent) => {
    if (destroyed) return;
    if (orbitDragging && (ev.buttons & 6) === 0) {
      orbitDragging = false;
      if (orbitPointerId !== null) {
        try { canvas.releasePointerCapture(orbitPointerId); } catch {}
        orbitPointerId = null;
      }
      rightMouseDown = false;
      rightMouseDownAt = 0;
      rightMouseDragged = false;
      markDirty();
    }
    if ((activeDrag || dragSelect.active || viewSelectorDrag || terrainBrushPainting) && (ev.buttons & 1) === 0) {
      if (viewSelectorDrag) {
        try { canvas.releasePointerCapture(viewSelectorDrag.pointerId); } catch {}
        viewSelectorDrag = null;
      }
      if (terrainBrushPainting) {
        if (terrainBrushPointerId !== null) {
          try { canvas.releasePointerCapture(terrainBrushPointerId); } catch {}
          terrainBrushPointerId = null;
        }
        terrainBrushPainting = false;
        terrainFlattenTargetY = undefined;
      }
      if (dragSelect.active) {
        if (dragSelectPointerId !== null) {
          try { canvas.releasePointerCapture(dragSelectPointerId); } catch {}
          dragSelectPointerId = null;
        }
        lastSelectedIds = new Set(dragSelect.selectionBeforeDrag);
        dragSelect = endDragSelect(dragSelect);
      }
      if (activeDrag) {
        try { canvas.releasePointerCapture(activeDrag.pointerId); } catch {}
        activeDrag = null;
      }
      canvas.style.cursor = resolveHoverCursor(ev.clientX, ev.clientY);
      markDirty();
      repaint?.();
    }
    if (viewSelectorDrag && ev.pointerId === viewSelectorDrag.pointerId) {
      const totalDist = Math.hypot(ev.clientX - viewSelectorDrag.startX, ev.clientY - viewSelectorDrag.startY);
      if (!viewSelectorDrag.dragged && totalDist >= 4) {
        viewSelectorDrag.dragged = true;
        hoveredViewFace = null;
        hoveredViewTarget = null;
      }
      if (viewSelectorDrag.dragged) {
        ev.preventDefault();
        ev.stopPropagation();
        const dx = ev.clientX - viewSelectorDrag.lastX;
        const dy = ev.clientY - viewSelectorDrag.lastY;
        viewSelectorDrag.lastX = ev.clientX;
        viewSelectorDrag.lastY = ev.clientY;
        cam.yaw += dx * 0.008;
        cam.pitch = clamp(cam.pitch - dy * 0.006, -ORBIT_PITCH_LIMIT, ORBIT_PITCH_LIMIT);
        const b = getBasis();
        cam.x = viewSelectorDrag.focusCenter.x - b.forward.x * viewSelectorDrag.focusDist;
        cam.y = viewSelectorDrag.focusCenter.y - b.forward.y * viewSelectorDrag.focusDist;
        cam.z = viewSelectorDrag.focusCenter.z - b.forward.z * viewSelectorDrag.focusDist;
        canvas.style.cursor = 'grabbing';
        markDirty();
        repaint?.();
      }
      return;
    }
    if (orbitDragging) {
      if (
        rightMouseDown &&
        !rightMouseDragged &&
        Math.hypot(ev.clientX - rightMouseStartX, ev.clientY - rightMouseStartY) >= RIGHT_CLICK_DRAG_THRESHOLD_PX
      ) {
        rightMouseDragged = true;
      }
      markDirty();
    }
    if (terrainBrush?.active && terrainEngine && !orbitDragging && lastState?.screen === 1) {
      const { origin, dir } = screenToRay(ev.clientX, ev.clientY);
      const hit = terrainEngine.raycast(origin, dir);
      terrainBrushHit = hit;
      canvas.style.cursor = 'crosshair';
      if (terrainBrushPainting && hit) {
        ev.preventDefault();
        terrainEngine.applyBrush({
          tool: terrainBrush.tool,
          wx: hit.x,
          wz: hit.z,
          radius: terrainBrush.radius,
          strength: terrainBrush.strength,
          shape: terrainBrush.shape,
          material: terrainBrush.material,
          targetY:
            terrainBrush.tool === 'flatten' || terrainBrush.tool === 'seaLevel'
              ? terrainFlattenTargetY
              : undefined,
        });
      }
      markDirty();
      repaint?.();
      return;
    }
    if (dragSelect.active) {
      dragSelect = updateDragSelect(dragSelect, ev.clientX, ev.clientY, readDragModifiers(ev));
      if (dragSelect.dragging) {
        ev.preventDefault();
        markDirty();
        // DragSelecting.luau:88-92: StandardCursor.getArrow()
        canvas.style.cursor = 'default';
        const hitIds = pickPartsInScreenRect(
          dragSelect.start.x,
          dragSelect.start.y,
          dragSelect.current.x,
          dragSelect.current.y,
        );
        const upd = updateInsertionOrder(dragSelect, hitIds);
        dragSelect = upd.state;
        // Update visual selection locally during drag; commit WASM selection event once on pointerup.
        if (upd.changed) {
          const action = resolveDragSelectAction(
            dragSelect.selectionBeforeDrag,
            upd.orderedIds,
            dragSelect.modifiers,
          );
          lastSelectedIds = new Set(action.resultIds);
          markDirty();
        }
        repaint?.();
      }
      return;
    }
    if (activeDrag) {
      if (activeDrag.mode === 'freeform') {
        const moveDist = Math.hypot(ev.clientX - activeDrag.startClientX, ev.clientY - activeDrag.startClientY);
        const dragThreshold = ev.ctrlKey || ev.metaKey || ev.shiftKey ? 8 : 4;
        if (!activeDrag.dragged && moveDist <= dragThreshold) return;
        if (!activeDrag.dragged) {
          activeDrag.dragged = true;
          canvas.style.cursor = 'grabbing';
          const targetSelId = activeDrag.selectId ?? activeDrag.partId;
          if (
            activeDrag.selectId !== undefined ||
            !activeDrag.groupIdSet.has(activeDrag.partId) ||
            !lastSelectedIds.size
          ) {
            callbacks.onSelect(targetSelId, {
              ctrlKey: Boolean(ev.ctrlKey || ev.metaKey),
              shiftKey: Boolean(ev.shiftKey),
            });
          }
        }
        ev.preventDefault();
        markDirty();
        const snapMoveActive = renderOpts.snapMoveEnabled && renderOpts.snapMoveStep > 0 && !ev.altKey;
        const moveSnap = (v: number) =>
          snapMoveActive ? snap(v, renderOpts.snapMoveStep) : v;
        const edgeSnap = (v: number, halfDim: number) =>
          snapMoveActive
            ? snap(v - halfDim, renderOpts.snapMoveStep) + halfDim
            : v;
        const hit = raycastSurfaceImpl(ev.clientX, ev.clientY, activeDrag.groupIdSet);
        const dragPart = (lastState?.parts || []).find((p) => p.id === activeDrag!.partId);
        const [hsx, hsy, hsz] = dragPart
          ? getPartHalfExtentsWorld(dragPart, dragPart.sx, dragPart.sy, dragPart.sz)
          : [activeDrag.startSize.x * 0.5, activeDrag.startSize.y * 0.5, activeDrag.startSize.z * 0.5];
        const nx = edgeSnap(hit.x + hit.nx * hsx, hsx);
        const ny = hit.ny !== 0 ? hit.y + hit.ny * hsy : moveSnap(hit.y);
        const nz = edgeSnap(hit.z + hit.nz * hsz, hsz);
        const dx = nx - activeDrag.startPos.x;
        let dy = ny - activeDrag.startPos.y;
        // Anchor the lowest part in the group flush on upward surfaces so taller/shorter siblings keep offsets.
        if (hit.ny > 0 && activeDrag.groupParts.length > 0) {
          let groupMinY = Infinity;
          for (const gp of activeDrag.groupParts) {
            const gPart = (lastState?.parts || []).find((p) => p.id === gp.id);
            const gHy = gPart
              ? getPartHalfExtentsWorld(gPart, gp.startSize.x, gp.startSize.y, gp.startSize.z)[1]
              : gp.startSize.y * 0.5;
            const bottomY = gp.startPos.y - gHy;
            if (bottomY < groupMinY) groupMinY = bottomY;
          }
          if (Number.isFinite(groupMinY)) {
            dy = hit.y - groupMinY;
          }
        }
        const dz = nz - activeDrag.startPos.z;
        const resolved = resolveMoveDeltaWithCollisions(
          activeDrag.groupParts,
          dx,
          dy,
          dz,
          activeDrag.groupIdSet,
        );
        if (callbacks.onBatchTransform) {
          callbacks.onBatchTransform(
            activeDrag.groupParts.map((gp) => ({
              id: gp.id,
              x: gp.startPos.x + resolved.dx,
              y: gp.startPos.y + resolved.dy,
              z: gp.startPos.z + resolved.dz,
            })),
          );
        } else {
          for (const gp of activeDrag.groupParts) {
            callbacks.onMovePart(gp.id, gp.startPos.x + resolved.dx, gp.startPos.y + resolved.dy, gp.startPos.z + resolved.dz);
          }
        }
        return;
      }
      ev.preventDefault();
      markDirty();
      const { origin, dir } = screenToRay(ev.clientX, ev.clientY);
      if (activeDrag.mode === 'rotate') {
        const rd = getOrientedRingDef(RING_DEFS[activeDrag.axisIdx], activeDrag.localRot);
        const res = rayRingAngle(origin, dir, activeDrag.origin, rd);
        if (res) {
          const degStep =
            renderOpts.snapRotateEnabled && renderOpts.snapRotateStep > 0 && !ev.altKey ? renderOpts.snapRotateStep : 0;
          const rawDiff = res.angle - activeDrag.startAngle;
          const dRaw = Math.atan2(Math.sin(rawDiff), Math.cos(rawDiff));
          const dAng = degStep > 0 ? Math.round(dRaw / ((degStep * Math.PI) / 180)) * ((degStep * Math.PI) / 180) : dRaw;
          const isGroup = activeDrag.groupParts.length > 1;
          const rotOps: Array<{ id: number; x?: number; y?: number; z?: number; rx?: number; ry?: number; rz?: number }> = [];
          for (const gp of activeDrag.groupParts) {
            const next = composeWorldAxisAngleRotation(gp.startRot, rd.n, dAng);
            partRotations.set(gp.id, next);
            if (callbacks.onBatchTransform) {
              const op: { id: number; x?: number; y?: number; z?: number; rx?: number; ry?: number; rz?: number } = {
                id: gp.id,
                rx: next[0],
                ry: next[1],
                rz: next[2],
              };
              if (isGroup) {
                const rotatedRel = rotateVecAroundUnitAxis(gp.relPos, rd.n, dAng);
                op.x = activeDrag.origin.x + rotatedRel.x;
                op.y = activeDrag.origin.y + rotatedRel.y;
                op.z = activeDrag.origin.z + rotatedRel.z;
              }
              rotOps.push(op);
            } else {
              if (isGroup) {
                const rotatedRel = rotateVecAroundUnitAxis(gp.relPos, rd.n, dAng);
                callbacks.onMovePart(
                  gp.id,
                  activeDrag.origin.x + rotatedRel.x,
                  activeDrag.origin.y + rotatedRel.y,
                  activeDrag.origin.z + rotatedRel.z,
                );
              }
              callbacks.onRotatePart?.(gp.id, next[0], next[1], next[2]);
            }
          }
          if (callbacks.onBatchTransform && rotOps.length > 0) {
            callbacks.onBatchTransform(rotOps);
          }
        }
        return;
      }
      if (activeDrag.mode === 'pivot' && activeDrag.axisIdx === -1) {
        // Camera-facing plane drag from PivotRing updates part pivot offset only.
        const planeN = activeDrag.dir;
        const denom = dot3(dir, planeN);
        if (Math.abs(denom) > 1e-4) {
          const t = dot3(sub3(activeDrag.origin, origin), planeN) / denom;
          if (Number.isFinite(t) && t > 0 && t < 500) {
            const worldHit = add3(origin, scale3(dir, t));
            const worldDelta = sub3(worldHit, activeDrag.origin);
            const rot = partRotations.get(activeDrag.partId);
            const localDelta = rot && hasNonZeroEuler(rot)
              ? invRotateVecByEuler(worldDelta, rot[0], rot[1], rot[2])
              : worldDelta;
            const snapFn = (v: number) =>
              renderOpts.snapMoveEnabled && renderOpts.snapMoveStep > 0 && !ev.altKey ? snap(v, renderOpts.snapMoveStep) : v;
            const nextOff: Vec3 = {
              x: snapFn(activeDrag.startPos.x + localDelta.x),
              y: snapFn(activeDrag.startPos.y + localDelta.y),
              z: snapFn(activeDrag.startPos.z + localDelta.z),
            };
            partPivotOffsets.set(activeDrag.partId, nextOff);
            callbacks.onPivotChange?.(activeDrag.partId, nextOff.x, nextOff.y, nextOff.z);
            repaint?.();
          }
        }
        return;
      }
      const hit = closestAxisT(origin, dir, activeDrag.origin, activeDrag.dir);
      // Skip grazing-angle rays nearly parallel to the drag axis so coordinates cannot explode.
      if (hit.grazing || !Number.isFinite(hit.tAxis)) return;
      const rawDelta = hit.tAxis - activeDrag.startT;
      if (!Number.isFinite(rawDelta) || Math.abs(rawDelta) > 250) return;
      const delta =
        renderOpts.snapMoveEnabled && renderOpts.snapMoveStep > 0 && !ev.altKey ? snap(rawDelta, renderOpts.snapMoveStep) : rawDelta;
      if (activeDrag.mode === 'pivot') {
        const worldDelta = scale3(activeDrag.dir, delta);
        const rot = partRotations.get(activeDrag.partId);
        const localDelta = rot && hasNonZeroEuler(rot)
          ? invRotateVecByEuler(worldDelta, rot[0], rot[1], rot[2])
          : worldDelta;
        const nextOff: Vec3 = {
          x: activeDrag.startPos.x + localDelta.x,
          y: activeDrag.startPos.y + localDelta.y,
          z: activeDrag.startPos.z + localDelta.z,
        };
        partPivotOffsets.set(activeDrag.partId, nextOff);
        callbacks.onPivotChange?.(activeDrag.partId, nextOff.x, nextOff.y, nextOff.z);
        repaint?.();
        return;
      }
      if (activeDrag.mode === 'move') {
        const dx = activeDrag.dir.x * delta;
        const dy = activeDrag.dir.y * delta;
        const dz = activeDrag.dir.z * delta;
        const resolved = resolveMoveDeltaWithCollisions(
          activeDrag.groupParts,
          dx,
          dy,
          dz,
          activeDrag.groupIdSet,
        );
        if (callbacks.onBatchTransform) {
          callbacks.onBatchTransform(
            activeDrag.groupParts.map((gp) => ({
              id: gp.id,
              x: gp.startPos.x + resolved.dx,
              y: gp.startPos.y + resolved.dy,
              z: gp.startPos.z + resolved.dz,
            })),
          );
        } else {
          for (const gp of activeDrag.groupParts) {
            callbacks.onMovePart(gp.id, gp.startPos.x + resolved.dx, gp.startPos.y + resolved.dy, gp.startPos.z + resolved.dz);
          }
        }
      } else if (activeDrag.mode === 'scale') {
        // ScaleHandles.luau parity:
        // Shift = uniform scale across all 3 axes preserving aspect ratio.
        // Ctrl/Meta = symmetric scale from center (keeps center fixed).
        const ax = activeDrag.axis;
        const uniform = Boolean(ev.shiftKey);
        const symmetric = Boolean(ev.ctrlKey || ev.metaKey);
        const effDelta = symmetric ? delta * 2 : delta;
        if (activeDrag.groupParts.length <= 1) {
          const gp = activeDrag.groupParts[0];
          const sArr = [gp ? gp.startSize.x : activeDrag.startSize.x, gp ? gp.startSize.y : activeDrag.startSize.y, gp ? gp.startSize.z : activeDrag.startSize.z];
          const pArr = [gp ? gp.startPos.x : activeDrag.startPos.x, gp ? gp.startPos.y : activeDrag.startPos.y, gp ? gp.startPos.z : activeDrag.startPos.z];
          const targetId = gp ? gp.id : activeDrag.partId;
          const computeSingleScale = (d: number) => {
            const ns = [sArr[0], sArr[1], sArr[2]];
            const np = [pArr[0], pArr[1], pArr[2]];
            if (uniform) {
              const baseDim = Math.max(0.25, sArr[ax]);
              const rawRatio = Math.max(0.25, baseDim + d) / baseDim;
              const minRatio = Math.max(0.25 / Math.max(0.25, sArr[0]), 0.25 / Math.max(0.25, sArr[1]), 0.25 / Math.max(0.25, sArr[2]));
              const ratio = Math.max(rawRatio, minRatio);
              ns[0] = Math.max(0.25, sArr[0] * ratio);
              ns[1] = Math.max(0.25, sArr[1] * ratio);
              ns[2] = Math.max(0.25, sArr[2] * ratio);
            } else {
              ns[ax] = Math.max(0.25, sArr[ax] + d);
            }
            if (!symmetric) {
              const actual = ns[ax] - sArr[ax];
              np[0] += activeDrag.dir.x * actual * 0.5;
              np[1] += activeDrag.dir.y * actual * 0.5;
              np[2] += activeDrag.dir.z * actual * 0.5;
            }
            return { ns, np };
          };
          const t = renderOpts.collisionsEnabled
            ? binarySearchMaxT((f) => {
                const { ns, np } = computeSingleScale(effDelta * f);
                return !wouldCollide(targetId, np[0], np[1], np[2], ns[0], ns[1], ns[2], activeDrag.groupIdSet);
              })
            : 1;
          const { ns: nextSize, np: nextPos } = computeSingleScale(effDelta * t);
          if (callbacks.onBatchTransform) {
            callbacks.onBatchTransform([
              { id: targetId, sx: nextSize[0], sy: nextSize[1], sz: nextSize[2], x: nextPos[0], y: nextPos[1], z: nextPos[2] },
            ]);
          } else {
            callbacks.onScalePart(targetId, nextSize[0], nextSize[1], nextSize[2], nextPos[0], nextPos[1], nextPos[2]);
          }
        } else {
          const anchorDim = Math.max(0.25, ax === 0 ? activeDrag.anchorSize.x : ax === 1 ? activeDrag.anchorSize.y : activeDrag.anchorSize.z);
          let targetRatio = Math.max(0.25, anchorDim + effDelta) / anchorDim;
          if (uniform) {
            const minRatio = Math.max(
              0.25 / Math.max(0.25, activeDrag.anchorSize.x),
              0.25 / Math.max(0.25, activeDrag.anchorSize.y),
              0.25 / Math.max(0.25, activeDrag.anchorSize.z),
            );
            targetRatio = Math.max(targetRatio, minRatio);
          }
          const dirVal = activeDrag.axisSign;
          const anchorCoord = ax === 0 ? activeDrag.origin.x : ax === 1 ? activeDrag.origin.y : activeDrag.origin.z;
          const fixedEdge = symmetric ? anchorCoord : anchorCoord - dirVal * anchorDim * 0.5;
          const computeGroupScale = (ratio: number) => {
            const list: Array<{ id: number; sx: number; sy: number; sz: number; px: number; py: number; pz: number }> = [];
            for (const gp of activeDrag.groupParts) {
              const sArr = [gp.startSize.x, gp.startSize.y, gp.startSize.z];
              const pArr = [gp.startPos.x, gp.startPos.y, gp.startPos.z];
              if (uniform) {
                sArr[0] = Math.max(0.25, sArr[0] * ratio);
                sArr[1] = Math.max(0.25, sArr[1] * ratio);
                sArr[2] = Math.max(0.25, sArr[2] * ratio);
                if (symmetric) {
                  pArr[0] = activeDrag.origin.x + (pArr[0] - activeDrag.origin.x) * ratio;
                  pArr[1] = activeDrag.origin.y + (pArr[1] - activeDrag.origin.y) * ratio;
                  pArr[2] = activeDrag.origin.z + (pArr[2] - activeDrag.origin.z) * ratio;
                } else {
                  const fx = activeDrag.origin.x - activeDrag.dir.x * activeDrag.anchorSize.x * 0.5;
                  const fy = activeDrag.origin.y - activeDrag.dir.y * activeDrag.anchorSize.y * 0.5;
                  const fz = activeDrag.origin.z - activeDrag.dir.z * activeDrag.anchorSize.z * 0.5;
                  pArr[0] = fx + (pArr[0] - fx) * ratio;
                  pArr[1] = fy + (pArr[1] - fy) * ratio;
                  pArr[2] = fz + (pArr[2] - fz) * ratio;
                }
              } else {
                sArr[ax] = Math.max(0.25, sArr[ax] * ratio);
                pArr[ax] = fixedEdge + (pArr[ax] - fixedEdge) * ratio;
              }
              list.push({ id: gp.id, sx: sArr[0], sy: sArr[1], sz: sArr[2], px: pArr[0], py: pArr[1], pz: pArr[2] });
            }
            return list;
          };
          const t = renderOpts.collisionsEnabled
            ? binarySearchMaxT((f) => {
                const r = 1 + (targetRatio - 1) * f;
                const candidate = computeGroupScale(r);
                for (const u of candidate) {
                  if (wouldCollide(u.id, u.px, u.py, u.pz, u.sx, u.sy, u.sz, activeDrag.groupIdSet)) {
                    return false;
                  }
                }
                return true;
              })
            : 1;
          const updates = computeGroupScale(1 + (targetRatio - 1) * t);
          if (callbacks.onBatchTransform) {
            callbacks.onBatchTransform(
              updates.map((u) => ({
                id: u.id,
                sx: u.sx,
                sy: u.sy,
                sz: u.sz,
                x: u.px,
                y: u.py,
                z: u.pz,
              })),
            );
          } else {
            for (const u of updates) {
              callbacks.onScalePart(u.id, u.sx, u.sy, u.sz, u.px, u.py, u.pz);
            }
          }
        }
      }
      return;
    }
    const prevHover = hoveredGizmoIdx;
    const prevHoverTool = hoveredGizmoTool;
    const prevPivot = hoveredPivot;
    const prevViewLabel = hoveredViewTarget?.label ?? null;
    hoveredViewTarget = hitTestViewSelectorTarget(ev.clientX, ev.clientY);
    hoveredViewFace = hoveredViewTarget ? hoveredViewTarget.face : null;
    if (hoveredViewFace) {
      hoveredGizmoIdx = -1;
      hoveredGizmoTool = -1;
      hoveredPivot = false;
    } else {
      const hit = hitTestGizmo(ev.clientX, ev.clientY);
      hoveredGizmoIdx = hit ? hit.idx : -1;
      hoveredGizmoTool = hit ? hit.tool : -1;
      hoveredPivot = !hit && hitTestPivot(ev.clientX, ev.clientY);
    }
    if (hoveredGizmoIdx !== prevHover || hoveredGizmoTool !== prevHoverTool || hoveredPivot !== prevPivot || (hoveredViewTarget?.label ?? null) !== prevViewLabel) {
      markDirty();
      repaint?.();
    }
    canvas.style.cursor = resolveHoverCursor(ev.clientX, ev.clientY);
  };

  const onPointerUp = (ev: PointerEvent) => {
    if (destroyed) return;
    if (viewSelectorDrag && ev.pointerId === viewSelectorDrag.pointerId) {
      const drag = viewSelectorDrag;
      viewSelectorDrag = null;
      suppressNextClick = true;
      ev.stopPropagation();
      try { canvas.releasePointerCapture(ev.pointerId); } catch {}
      if (!drag.dragged) {
        snapCameraToDir(drag.downTarget.dir);
      }
      hoveredViewTarget = hitTestViewSelectorTarget(ev.clientX, ev.clientY);
      hoveredViewFace = hoveredViewTarget ? hoveredViewTarget.face : null;
      canvas.style.cursor = resolveHoverCursor(ev.clientX, ev.clientY);
      markDirty();
      repaint?.();
      return;
    }
    if (orbitDragging && (ev.button === 1 || ev.button === 2)) {
      orbitDragging = false;
      const capId = orbitPointerId ?? ev.pointerId;
      orbitPointerId = null;
      try { canvas.releasePointerCapture(capId); } catch {}
      if (ev.button === 2) {
        const shouldOpenContextMenu =
          rightMouseDown &&
          !rightMouseDragged &&
          heldNavKeys.size === 0 &&
          Boolean(callbacks.onContextMenu) &&
          lastState?.screen === 1;
        rightMouseDown = false;
        rightMouseDownAt = 0;
        rightMouseDragged = false;
        if (shouldOpenContextMenu) {
          const hitPart = pickPartAtScreen(ev.clientX, ev.clientY, true, true);
          callbacks.onContextMenu?.({
            x: ev.clientX,
            y: ev.clientY,
            hitId: hitPart ? hitPart.id : null,
            items: VIEWPORT_RIGHT_CLICK_MENU,
          });
        }
      }
      markDirty();
    }
    if (terrainBrushPainting && ev.button === 0) {
      terrainBrushPainting = false;
      terrainBrushPointerId = null;
      terrainFlattenTargetY = undefined;
      suppressNextClick = true;
      try { canvas.releasePointerCapture(ev.pointerId); } catch {}
      markDirty();
      repaint?.();
      return;
    }
    if (dragSelect.active) {
      const ds0 = updateDragSelect(dragSelect, ev.clientX, ev.clientY, readDragModifiers(ev));
      let ds = ds0;
      if (ds.dragging) {
        const hitIds = pickPartsInScreenRect(ds.start.x, ds.start.y, ds.current.x, ds.current.y);
        const upd = updateInsertionOrder(ds, hitIds);
        ds = upd.state;
        const action = resolveDragSelectAction(ds.selectionBeforeDrag, upd.orderedIds, ds.modifiers);
        callbacks.onMarqueeSelect?.(action.resultIds, false);
        suppressNextClick = true;
      }
      dragSelect = endDragSelect(dragSelect);
      dragSelectPointerId = null;
      markDirty();
      canvas.style.cursor = resolveHoverCursor(ev.clientX, ev.clientY);
      try { canvas.releasePointerCapture(ev.pointerId); } catch {}
      repaint?.();
      return;
    }
    if (!activeDrag) return;
    const wasDragged = activeDrag.dragged;
    activeDrag = null;
    markDirty();
    if (wasDragged) suppressNextClick = true;
    canvas.style.cursor = resolveHoverCursor(ev.clientX, ev.clientY);
    try { canvas.releasePointerCapture(ev.pointerId); } catch {}
  };

  const onClick = (ev: MouseEvent) => {
    if (destroyed) return;
    if (suppressNextClick) {
      suppressNextClick = false;
      return;
    }
    if (!lastState || lastState.screen !== 1) return;
    const vsTarget = hitTestViewSelectorTarget(ev.clientX, ev.clientY);
    if (vsTarget) {
      ev.preventDefault();
      ev.stopPropagation();
      snapCameraToDir(vsTarget.dir);
      return;
    }
    if (renderOpts.lockModeActive) {
      const hitPart = pickPartAtScreen(ev.clientX, ev.clientY, true);
      if (hitPart) {
        const topModelId = !ev.altKey ? findTopModelOrToolAncestor(lastState, hitPart.id) : null;
        callbacks.onToggleLock?.(topModelId ?? hitPart.id);
      }
      return;
    }
    if (terrainBrush?.active) return;
    const hitAny = pickPartAtScreen(ev.clientX, ev.clientY, true);
    if (hitAny && isPartLocked(hitAny)) {
      // Do not clear the existing selection when clicking a locked part in viewport.
      return;
    }
    const hitPart = hitAny;
    // Real Studio SelectDragger: clicking a part inside a Model/Tool selects the top Model/Tool unless Alt is held.
    let selectId = hitPart ? hitPart.id : 0;
    if (hitPart && !ev.altKey) {
      const topModelId = findTopModelOrToolAncestor(lastState, hitPart.id);
      if (topModelId !== null) selectId = topModelId;
    }
    markDirty();
    // Clicking empty sky or Baseplate deselects cleanly (id = 0)
    callbacks.onSelect(selectId, {
      ctrlKey: Boolean(ev.ctrlKey || ev.metaKey),
      shiftKey: Boolean(ev.shiftKey),
    });
  };

  const onContextMenu = (ev: MouseEvent) => {
    ev.preventDefault();
    return;
  };

  const revertActiveDrag = (drag: ActiveDrag) => {
    if (drag.mode === 'pivot') {
      const nextOff: Vec3 = { x: drag.startPos.x, y: drag.startPos.y, z: drag.startPos.z };
      partPivotOffsets.set(drag.partId, nextOff);
      callbacks.onPivotChange?.(drag.partId, nextOff.x, nextOff.y, nextOff.z);
      return;
    }
    if (!drag.dragged || drag.groupParts.length === 0) return;
    for (const gp of drag.groupParts) {
      if (hasNonZeroEuler(gp.startRot)) {
        partRotations.set(gp.id, [gp.startRot[0], gp.startRot[1], gp.startRot[2]]);
      } else {
        partRotations.delete(gp.id);
      }
    }
    if (callbacks.onBatchTransform) {
      callbacks.onBatchTransform(
        drag.groupParts.map((gp) => ({
          id: gp.id,
          x: gp.startPos.x,
          y: gp.startPos.y,
          z: gp.startPos.z,
          sx: gp.startSize.x,
          sy: gp.startSize.y,
          sz: gp.startSize.z,
          rx: gp.startRot[0],
          ry: gp.startRot[1],
          rz: gp.startRot[2],
        })),
      );
    } else {
      for (const gp of drag.groupParts) {
        if (drag.mode === 'scale') {
          callbacks.onScalePart(
            gp.id,
            gp.startSize.x,
            gp.startSize.y,
            gp.startSize.z,
            gp.startPos.x,
            gp.startPos.y,
            gp.startPos.z,
          );
        } else if (drag.mode === 'rotate') {
          callbacks.onMovePart(gp.id, gp.startPos.x, gp.startPos.y, gp.startPos.z);
          callbacks.onRotatePart?.(gp.id, gp.startRot[0], gp.startRot[1], gp.startRot[2]);
        } else {
          callbacks.onMovePart(gp.id, gp.startPos.x, gp.startPos.y, gp.startPos.z);
        }
      }
    }
  };

  const abortActiveDrags = () => {
    orbitDragging = false;
    if (orbitPointerId !== null) {
      try { canvas.releasePointerCapture(orbitPointerId); } catch {}
      orbitPointerId = null;
    }
    rightMouseDown = false;
    rightMouseDownAt = 0;
    rightMouseDragged = false;
    if (viewSelectorDrag) {
      try { canvas.releasePointerCapture(viewSelectorDrag.pointerId); } catch {}
      viewSelectorDrag = null;
    }
    if (terrainBrushPointerId !== null) {
      try { canvas.releasePointerCapture(terrainBrushPointerId); } catch {}
      terrainBrushPointerId = null;
    }
    terrainBrushPainting = false;
    terrainFlattenTargetY = undefined;
    heldNavKeys.clear();
    if (dragSelect.active) {
      if (dragSelectPointerId !== null) {
        try { canvas.releasePointerCapture(dragSelectPointerId); } catch {}
        dragSelectPointerId = null;
      }
      lastSelectedIds = new Set(dragSelect.selectionBeforeDrag);
      dragSelect = endDragSelect(dragSelect);
      markDirty();
      repaint?.();
    }
    if (activeDrag) {
      try { canvas.releasePointerCapture(activeDrag.pointerId); } catch {}
      activeDrag = null;
      canvas.style.cursor = 'default';
      markDirty();
      repaint?.();
    }
  };

  const onLostPointerCapture = (ev: PointerEvent) => {
    if (destroyed) return;
    if (orbitPointerId === ev.pointerId) {
      orbitDragging = false;
      orbitPointerId = null;
      rightMouseDown = false;
      rightMouseDownAt = 0;
      rightMouseDragged = false;
      markDirty();
    }
    if (viewSelectorDrag && viewSelectorDrag.pointerId === ev.pointerId) {
      viewSelectorDrag = null;
      canvas.style.cursor = 'default';
      markDirty();
      repaint?.();
    }
    if (terrainBrushPointerId === ev.pointerId) {
      terrainBrushPointerId = null;
      terrainBrushPainting = false;
      terrainFlattenTargetY = undefined;
      markDirty();
      repaint?.();
    }
    if (dragSelectPointerId === ev.pointerId) {
      dragSelectPointerId = null;
      if (dragSelect.active) {
        lastSelectedIds = new Set(dragSelect.selectionBeforeDrag);
        dragSelect = endDragSelect(dragSelect);
        canvas.style.cursor = 'default';
        markDirty();
        repaint?.();
      }
    }
    if (activeDrag && activeDrag.pointerId === ev.pointerId) {
      activeDrag = null;
      canvas.style.cursor = 'default';
      markDirty();
      repaint?.();
    }
  };

  const onVisibilityChange = () => {
    if (document.hidden) abortActiveDrags();
  };

  const onKeyDown = (ev: KeyboardEvent) => {
    if (destroyed) return;
    if (ev.isComposing || ev.keyCode === 229 || ev.key === 'Process' || ev.key === 'Dead') {
      return;
    }
    if (canvas.hidden || canvas.style.display === 'none') {
      if (heldNavKeys.size > 0) heldNavKeys.clear();
      return;
    }
    if (ev.key === 'Escape' && (activeDrag || dragSelect.active)) {
      ev.preventDefault();
      if (dragSelect.active) {
        lastSelectedIds = new Set(dragSelect.selectionBeforeDrag);
        dragSelect = endDragSelect(dragSelect);
        suppressNextClick = true;
      }
      if (activeDrag) {
        const drag = activeDrag;
        activeDrag = null;
        revertActiveDrag(drag);
        suppressNextClick = true;
      }
      canvas.style.cursor = 'default';
      markDirty();
      repaint?.();
      return;
    }
    if (ev.defaultPrevented) {
      return;
    }
    const active = document.activeElement as HTMLElement | null;
    if (active) {
      const tag = active.tagName;
      if (
        tag === 'INPUT' ||
        tag === 'TEXTAREA' ||
        tag === 'SELECT' ||
        tag === 'IFRAME' ||
        active.isContentEditable ||
        active.getAttribute?.('role') === 'textbox' ||
        Boolean(active.closest?.('[contenteditable="true"], [contenteditable=""], [role="tree"], [role="tablist"], [role="listbox"], [role="grid"], [role="menu"], [role="dialog"]'))
      ) {
        return;
      }
    }
    if (
      document.querySelector(
        '.st-ctx-menu:not([hidden]), .st-ctxmenu:not([hidden]), .st-dropdown:not([hidden]), .st-modal:not([hidden]), [role="menu"]:not([hidden]), [role="dialog"]:not([hidden])',
      )
    ) {
      return;
    }
    if (ev.ctrlKey || ev.metaKey || ev.altKey) {
      return;
    }
    const k = ev.key.toLowerCase();
    if (NAV_KEYS.has(k)) {
      heldNavKeys.add(k);
      if (rightMouseDown) rightMouseDragged = true;
      markDirty();
    }
  };

  const NAV_CODE_MAP: Record<string, string> = {
    KeyW: 'w',
    KeyA: 'a',
    KeyS: 's',
    KeyD: 'd',
    KeyQ: 'q',
    KeyE: 'e',
    ArrowUp: 'arrowup',
    ArrowDown: 'arrowdown',
    ArrowLeft: 'arrowleft',
    ArrowRight: 'arrowright',
  };

  const onKeyUp = (ev: KeyboardEvent) => {
    const k = ev.key.toLowerCase();
    const byCode = ev.code ? NAV_CODE_MAP[ev.code] : undefined;
    const removedKey = heldNavKeys.delete(k);
    const removedCode = byCode ? heldNavKeys.delete(byCode) : false;
    if (removedKey || removedCode) {
      markDirty();
    }
  };

  canvas.addEventListener('pointerdown', onPointerDown);
  canvas.addEventListener('lostpointercapture', onLostPointerCapture);
  window.addEventListener('pointermove', onPointerMove);
  window.addEventListener('pointerup', onPointerUp);
  window.addEventListener('pointercancel', abortActiveDrags);
  window.addEventListener('blur', abortActiveDrags);
  window.addEventListener('pagehide', abortActiveDrags);
  document.addEventListener('visibilitychange', onVisibilityChange);
  window.addEventListener('keydown', onKeyDown);
  window.addEventListener('keyup', onKeyUp);
  let contextLost = false;
  const onContextLost = (ev: Event) => {
    ev.preventDefault();
    contextLost = true;
    abortActiveDrags();
  };
  const onContextRestored = () => {
    contextLost = false;
    shadowDirty = true;
    sizeDirty = true;
    markDirty();
  };
  canvas.addEventListener('click', onClick);
  canvas.addEventListener('contextmenu', onContextMenu);
  canvas.addEventListener('webglcontextlost', onContextLost);
  canvas.addEventListener('webglcontextrestored', onContextRestored);

  let sizeDirty = true;
  let cachedCssWidth = 0;
  let cachedCssHeight = 0;
  let cachedCanvasLeft = 0;
  let cachedCanvasTop = 0;
  let cachedCanvasWidth = 0;
  let cachedCanvasHeight = 0;
  let cachedDpr = Math.min(2, window.devicePixelRatio || 1);

  const refreshCachedLayout = () => {
    const parentRect = canvas.parentElement?.getBoundingClientRect();
    const canvasRect = canvas.getBoundingClientRect();
    const containerRect = parentRect || canvasRect;
    cachedCssWidth = containerRect.width;
    cachedCssHeight = containerRect.height;
    cachedCanvasLeft = canvasRect.left;
    cachedCanvasTop = canvasRect.top;
    cachedCanvasWidth = canvasRect.width;
    cachedCanvasHeight = canvasRect.height;
    cachedDpr = Math.min(2, window.devicePixelRatio || 1);
    sizeDirty = false;
  };

  const onWindowResize = () => {
    if (destroyed) return;
    sizeDirty = true;
    markDirty();
  };
  window.addEventListener('resize', onWindowResize);
  let resizeObserver: ResizeObserver | null = null;
  if (typeof ResizeObserver !== 'undefined') {
    resizeObserver = new ResizeObserver(() => {
      if (destroyed) return;
      sizeDirty = true;
      markDirty();
    });
    resizeObserver.observe(canvas);
    if (canvas.parentElement) {
      resizeObserver.observe(canvas.parentElement);
    }
  }

  const syncSize = () => {
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    if (sizeDirty || dpr !== cachedDpr || cachedCssWidth <= 0 || cachedCssHeight <= 0) {
      refreshCachedLayout();
    }
    const w = Math.max(1, Math.round(cachedCssWidth * cachedDpr));
    const h = Math.max(1, Math.round(cachedCssHeight * cachedDpr));
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
      markDirty();
    }
    return { w, h };
  };

  const render = (st: GlStudioState, selectedIds?: Set<number>) => {
    if (destroyed) return;
    const prevSelectedId = lastState?.selectedId ?? 0;
    lastState = st;
    const nextSelectedIds = selectedIds
      ? new Set(selectedIds)
      : st.selectedId > 0
        ? new Set([st.selectedId])
        : new Set<number>();
    let selChanged = st.selectedId !== prevSelectedId || nextSelectedIds.size !== lastSelectedIds.size;
    if (!selChanged) {
      for (const id of nextSelectedIds) {
        if (!lastSelectedIds.has(id)) {
          selChanged = true;
          break;
        }
      }
    }
    if (selChanged) markDirty();
    lastSelectedIds = nextSelectedIds;
    if (st.screen !== 1 || contextLost || gl.isContextLost()) return;

    // Advance smooth ViewSelector camera snap animation if active
    if (camAnim) {
      const nowMs = typeof performance !== 'undefined' ? performance.now() : Date.now();
      const rawT = clamp((nowMs - camAnim.startMs) / Math.max(1, camAnim.durationMs), 0, 1);
      const ease = 1 - Math.pow(1 - rawT, 3);
      cam.yaw = camAnim.fromYaw + (camAnim.toYaw - camAnim.fromYaw) * ease;
      cam.pitch = clamp(
        camAnim.fromPitch + (camAnim.toPitch - camAnim.fromPitch) * ease,
        -ORBIT_PITCH_LIMIT,
        ORBIT_PITCH_LIMIT,
      );
      const animBasis = getBasis();
      cam.x = camAnim.focusCenter.x - animBasis.forward.x * camAnim.focusDist;
      cam.y = camAnim.focusCenter.y - animBasis.forward.y * camAnim.focusDist;
      cam.z = camAnim.focusCenter.z - animBasis.forward.z * camAnim.focusDist;
      if (rawT >= 1) {
        camAnim = null;
      } else {
        dirty = true;
      }
    }

    const { w, h } = syncSize();
    if (cachedCssWidth < 2 || cachedCssHeight < 2 || w < 2 || h < 2) {
      dirty = true;
      return;
    }
    gl.viewport(0, 0, w, h);

    const basis = getBasis();
    const eye: Vec3 = { x: cam.x, y: cam.y, z: cam.z };
    const target = add3(eye, basis.forward);
    const view = mat4LookAt(eye, target, basis.up);
    const aspect = w / Math.max(1, h);
    const stateFovDeg =
      st.camera?.fovY !== undefined && Number.isFinite(st.camera.fovY) && st.camera.fovY > 0
        ? st.camera.fovY <= 3.15
          ? (st.camera.fovY * 180) / Math.PI
          : st.camera.fovY
        : renderOpts.fovDeg;
    const fovRad = (clamp(stateFovDeg || 70, 1, 120) * Math.PI) / 180;
    let proj: Float32Array;
    if (renderOpts.projection === 'orthographic') {
      const halfH = Math.max(2, getFocusDistance() * Math.tan(fovRad * 0.5));
      const halfW = halfH * aspect;
      proj = mat4Ortho(-halfW, halfW, -halfH, halfH, -500, 1000);
    } else {
      proj = mat4Perspective(fovRad, aspect, 0.25, 1000);
    }
    lastVP = mat4Multiply(proj, view);
    lastInvVP = mat4Invert(lastVP) || mat4Identity();

    let draws = 0;
    const frameTimeSec = (typeof performance !== 'undefined' ? performance.now() : Date.now()) * 0.001;
    const lightingFx = resolveStudioLightingFx(
      st.explorer as readonly Record<string, unknown>[] | undefined,
      {
        ...(manualLightingOverrides || {}),
        ...(st.lightingOverrides || {}),
        darkTheme: st.theme === 'dark',
      },
    );
    lastLightingFx = lightingFx;
    const lu = lightingFx.uniforms;
    const nextFilter = lightingFx.postFxFilter;
    if (lastCanvasFilter !== nextFilter) {
      lastCanvasFilter = nextFilter;
      canvas.style.filter = nextFilter === 'none' ? '' : nextFilter;
    }

    const parts = st.parts || [];
    // Sync authoritative part rotations (degrees) into partRotations (radians) before shadow and main passes.
    if (partRotations.size > 0) {
      const liveIds = new Set<number>();
      for (let i = 0; i < parts.length; i++) liveIds.add(parts[i].id);
      for (const pid of partRotations.keys()) {
        if (!liveIds.has(pid)) partRotations.delete(pid);
      }
    }
    for (const p of parts) {
      if (activeDrag?.mode === 'rotate' && activeDrag.groupIdSet.has(p.id)) continue;
      const rx = ((p.rx ?? 0) * Math.PI) / 180;
      const ry = ((p.ry ?? 0) * Math.PI) / 180;
      const rz = ((p.rz ?? 0) * Math.PI) / 180;
      if (Math.abs(rx) > 1e-6 || Math.abs(ry) > 1e-6 || Math.abs(rz) > 1e-6) {
        partRotations.set(p.id, [rx, ry, rz]);
      } else {
        partRotations.delete(p.id);
      }
    }
    let selectedPart: GlStudioPart | null = null;
    const renderList = parts.filter(
      (p) => RENDERABLE_CLASSES.has(p.className) && (p.transparency || 0) < 0.99 && isDescendantOfWorkspace(st, p.id),
    );
    // Opaque first, then transparent back-to-front
    renderList.sort((a, b) => {
      const ta = (a.transparency || 0) > 0.01 ? 1 : 0;
      const tb = (b.transparency || 0) > 0.01 ? 1 : 0;
      if (ta !== tb) return ta - tb;
      if (ta === 1) {
        return (
          Math.hypot(b.x - eye.x, b.y - eye.y, b.z - eye.z) -
          Math.hypot(a.x - eye.x, a.y - eye.y, a.z - eye.z)
        );
      }
      return 0;
    });

    // Ensure terrain VBO is up to date before shadow pass.
    if (terrainEngine) {
      if (terrainEngine.hasTerrain) {
        if (terrainCachedEngine !== terrainEngine || terrainCachedVersion !== terrainEngine.version) {
          const meshData = terrainEngine.buildMeshData();
          gl.bindBuffer(gl.ARRAY_BUFFER, terrainPosVbo);
          gl.bufferData(gl.ARRAY_BUFFER, meshData.positions, gl.DYNAMIC_DRAW);
          gl.bindBuffer(gl.ARRAY_BUFFER, terrainNormVbo);
          gl.bufferData(gl.ARRAY_BUFFER, meshData.normals, gl.DYNAMIC_DRAW);
          gl.bindBuffer(gl.ARRAY_BUFFER, terrainColorVbo);
          gl.bufferData(gl.ARRAY_BUFFER, meshData.colors, gl.DYNAMIC_DRAW);
          terrainVertexCount = meshData.vertexCount;
          terrainCachedEngine = terrainEngine;
          terrainCachedVersion = terrainEngine.version;
        }
      } else {
        terrainVertexCount = 0;
      }
    }

    // 0. Directional Sun Shadow Pass (2048x2048, depth-only, 3x3 PCF sampled in main pass)
    // Cached separately from camera dirty state: skipped when only the camera orbited/panned/zoomed.
    const sunDirRaw = norm3({ x: lu.uSunDir[0], y: lu.uSunDir[1], z: lu.uSunDir[2] });
    const shadowsEnabled =
      lightingFx.lighting.globalShadows &&
      shadowReady &&
      Boolean(shadowFbo && shadowTex) &&
      lu.uDayFactor > 0.02 &&
      sunDirRaw.y > 0.02;
    let lightVP = lastShadowLightVP;
    if (shadowsEnabled && shadowFbo) {
      let sh1 = 2166136261 | 0;
      let sh2 = 0x811c9dc5 | 0;
      let casterCount = 0;
      for (let i = 0; i < renderList.length; i++) {
        const p = renderList[i];
        if ((p.transparency || 0) > 0.5 || p.castShadow === false) continue;
        const custom = partMeshes.get(p.id);
        if (custom && !custom.mesh && custom.hideUntilLoaded) continue;
        const rot = partRotations.get(p.id);
        const shapeCode = resolvePartShapeCode(p);
        const meshTag = custom?.mesh ? custom.mesh.count : 0;
        sh1 = Math.imul(sh1 ^ p.id, 16777619);
        sh1 = Math.imul(sh1 ^ Math.round(p.x * 1000), 16777619);
        sh1 = Math.imul(sh1 ^ Math.round(p.y * 1000), 16777619);
        sh1 = Math.imul(sh1 ^ Math.round(p.z * 1000), 16777619);
        sh1 = Math.imul(sh1 ^ Math.round(p.sx * 1000), 16777619);
        sh1 = Math.imul(sh1 ^ Math.round(p.sy * 1000), 16777619);
        sh1 = Math.imul(sh1 ^ Math.round(p.sz * 1000), 16777619);
        sh2 = Math.imul(sh2 ^ shapeCode, 16777619);
        sh2 = Math.imul(sh2 ^ meshTag, 16777619);
        if (rot) {
          sh2 = Math.imul(sh2 ^ Math.round(rot[0] * 1000), 16777619);
          sh2 = Math.imul(sh2 ^ Math.round(rot[1] * 1000), 16777619);
          sh2 = Math.imul(sh2 ^ Math.round(rot[2] * 1000), 16777619);
        }
        casterCount++;
      }

      const sunChanged =
        !Number.isFinite(lastShadowSunX) ||
        Math.abs(sunDirRaw.x - lastShadowSunX) > 1e-4 ||
        Math.abs(sunDirRaw.y - lastShadowSunY) > 1e-4 ||
        Math.abs(sunDirRaw.z - lastShadowSunZ) > 1e-4;
      const curTerrainVer = terrainEngine?.hasTerrain ? terrainEngine.version : -1;
      const terrainChanged =
        lastShadowTerrainEngine !== (terrainEngine?.hasTerrain ? terrainEngine : null) ||
        lastShadowTerrainVersion !== curTerrainVer;
      const sceneChanged =
        sh1 !== lastShadowH1 ||
        sh2 !== lastShadowH2 ||
        casterCount !== lastShadowCasterCount;

      const desiredShadowFocus = add3(eye, scale3(basis.forward, 32));
      const focusMovedFar =
        !lastShadowFocus ||
        Math.hypot(
          desiredShadowFocus.x - lastShadowFocus.x,
          desiredShadowFocus.y - lastShadowFocus.y,
          desiredShadowFocus.z - lastShadowFocus.z,
        ) > 24;

      if (!shadowValid || shadowDirty || sunChanged || terrainChanged || sceneChanged || focusMovedFar) {
        const shadowExtent = 96;
        const snapStep = (shadowExtent * 2) / SHADOW_MAP_SIZE;
        const focusAnchor = focusMovedFar ? desiredShadowFocus : lastShadowFocus!;
        const snappedFocus: Vec3 = {
          x: Math.round(focusAnchor.x / snapStep) * snapStep,
          y: Math.round(focusAnchor.y / snapStep) * snapStep,
          z: Math.round(focusAnchor.z / snapStep) * snapStep,
        };
        const lightEye = add3(snappedFocus, scale3(sunDirRaw, 140));
        const lightUp = Math.abs(sunDirRaw.y) > 0.96 ? { x: 0, y: 0, z: 1 } : { x: 0, y: 1, z: 0 };
        const lightView = mat4LookAt(lightEye, snappedFocus, lightUp);
        const lightProj = mat4Ortho(-shadowExtent, shadowExtent, -shadowExtent, shadowExtent, 1, 360);
        lightVP = mat4Multiply(lightProj, lightView);

        gl.bindFramebuffer(gl.FRAMEBUFFER, shadowFbo);
        gl.viewport(0, 0, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
        gl.colorMask(false, false, false, false);
        gl.depthMask(true);
        gl.enable(gl.DEPTH_TEST);
        gl.enable(gl.POLYGON_OFFSET_FILL);
        gl.polygonOffset(1.8, 2.5);
        gl.clear(gl.DEPTH_BUFFER_BIT);

        gl.useProgram(shadowProg);
        gl.uniformMatrix4fv(uShadow.lightVP, false, lightVP);

        for (const p of renderList) {
          if ((p.transparency || 0) > 0.5 || p.castShadow === false) continue;
          const custom = partMeshes.get(p.id);
          if (custom && !custom.mesh && custom.hideUntilLoaded) continue;
          const rot = partRotations.get(p.id) || [0, 0, 0];
          if (custom?.mesh) {
            let sx = custom.scale[0];
            let sy = custom.scale[1];
            let sz = custom.scale[2];
            let tx = p.x;
            let ty = p.y;
            let tz = p.z;
            if (custom.fitToPartSize && custom.bounds) {
              const b = custom.bounds;
              sx = p.sx / Math.max(1e-4, b.maxX - b.minX);
              sy = p.sy / Math.max(1e-4, b.maxY - b.minY);
              sz = p.sz / Math.max(1e-4, b.maxZ - b.minZ);
              const cx = (b.minX + b.maxX) * 0.5;
              const cy = (b.minY + b.maxY) * 0.5;
              const cz = (b.minZ + b.maxZ) * 0.5;
              const centerOff = rotateVecByEuler({ x: cx * sx, y: cy * sy, z: cz * sz }, rot[0], rot[1], rot[2]);
              tx -= centerOff.x;
              ty -= centerOff.y;
              tz -= centerOff.z;
            }
            const model = mat4FromTRSEuler(tx, ty, tz, rot[0], rot[1], rot[2], sx, sy, sz);
            gl.uniformMatrix4fv(uShadow.model, false, model);
            gl.disable(gl.CULL_FACE);
            gl.bindVertexArray(custom.mesh.vao);
            gl.drawArrays(custom.mesh.mode, 0, custom.mesh.count);
            gl.enable(gl.CULL_FACE);
            draws++;
            continue;
          }
          const psx = Math.max(1e-3, Math.abs(p.sx));
          const psy = Math.max(1e-3, Math.abs(p.sy));
          const psz = Math.max(1e-3, Math.abs(p.sz));
          const model = mat4FromTRSEuler(p.x, p.y, p.z, rot[0], rot[1], rot[2], psx, psy, psz);
          gl.uniformMatrix4fv(uShadow.model, false, model);
          let mesh = boxMesh;
          const shapeCode = resolvePartShapeCode(p);
          if (shapeCode === 1) mesh = wedgeMesh;
          else if (shapeCode === 2) mesh = sphereMesh;
          else if (shapeCode === 3) mesh = partCylMesh;
          else if (shapeCode === 4) mesh = cornerWedgeMesh;
          else if (shapeCode === 5) mesh = capsuleMesh;
          gl.bindVertexArray(mesh.vao);
          gl.drawArrays(mesh.mode, 0, mesh.count);
          draws++;
        }

        if (terrainEngine?.hasTerrain && terrainVertexCount > 0) {
          gl.uniformMatrix4fv(uShadow.model, false, mat4Identity());
          gl.disable(gl.CULL_FACE);
          gl.bindVertexArray(terrainVao);
          gl.drawArrays(gl.TRIANGLES, 0, terrainVertexCount);
          gl.enable(gl.CULL_FACE);
          draws++;
        }

        gl.disable(gl.POLYGON_OFFSET_FILL);
        gl.colorMask(true, true, true, true);
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        gl.viewport(0, 0, w, h);

        lastShadowLightVP = lightVP;
        lastShadowSunX = sunDirRaw.x;
        lastShadowSunY = sunDirRaw.y;
        lastShadowSunZ = sunDirRaw.z;
        lastShadowH1 = sh1;
        lastShadowH2 = sh2;
        lastShadowCasterCount = casterCount;
        lastShadowTerrainEngine = terrainEngine?.hasTerrain ? terrainEngine : null;
        lastShadowTerrainVersion = curTerrainVer;
        lastShadowFocus = snappedFocus;
        shadowValid = true;
        shadowDirty = false;
      }
    } else {
      shadowValid = false;
      lightVP = mat4Identity();
    }

    const isDarkTheme = st.theme === 'dark';
    // Dark UI theme only styles Studio UI chrome; never darken 3D sky/atmosphere/fog/clouds.
    const atmoColor: [number, number, number] = lightingFx.atmosphere.color;
    const atmoDecay: [number, number, number] = lightingFx.atmosphere.decay;
    const fogColor: [number, number, number] = lightingFx.lighting.fogColor;
    const cloudsColor: [number, number, number] = lu.uCloudsColor;

    gl.clearColor(
      atmoColor[0] * 0.65,
      atmoColor[1] * 0.82,
      atmoColor[2] * 0.98,
      1,
    );
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);

    // 1. Skybox pass (real Roblox sky512 cubemap + atmosphere + procedural clouds)
    gl.disable(gl.DEPTH_TEST);
    gl.depthMask(false);
    gl.useProgram(skyProg);
    gl.uniformMatrix4fv(uSky.invVP, false, lastInvVP);
    gl.uniform3f(uSky.camPos, eye.x, eye.y, eye.z);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
    gl.uniform1i(uSky.sky, 0);
    gl.uniform1i(uSky.hasSky, hasSky ? 1 : 0);
    gl.uniform1f(uSky.dayFactor, lu.uDayFactor);
    gl.uniform1f(uSky.exposure, lu.uExposure);
    gl.uniform1f(uSky.sunRaysIntensity, lu.uSunRaysIntensity);
    gl.uniform1f(uSky.sunRaysSpread, lu.uSunRaysSpread);
    gl.uniform3f(uSky.sunDir, lu.uSunDir[0], lu.uSunDir[1], lu.uSunDir[2]);
    gl.uniform3f(uSky.sunColor, lu.uSunColor[0], lu.uSunColor[1], lu.uSunColor[2]);
    gl.uniform1i(uSky.atmoEnabled, lu.uAtmoEnabled);
    gl.uniform1f(uSky.atmoDensity, lu.uAtmoDensity);
    gl.uniform1f(uSky.atmoOffset, lu.uAtmoOffset);
    gl.uniform3f(uSky.atmoColor, atmoColor[0], atmoColor[1], atmoColor[2]);
    gl.uniform3f(uSky.atmoDecay, atmoDecay[0], atmoDecay[1], atmoDecay[2]);
    gl.uniform1f(uSky.atmoGlare, lu.uAtmoGlare);
    gl.uniform1f(uSky.atmoHaze, lu.uAtmoHaze);
    gl.uniform1f(uSky.atmoStartDist, lu.uAtmoStartDist);
    gl.uniform1i(uSky.cloudsEnabled, lu.uCloudsEnabled);
    gl.uniform1f(uSky.cloudsCover, lu.uCloudsCover);
    gl.uniform1f(uSky.cloudsDensity, lu.uCloudsDensity);
    gl.uniform3f(uSky.cloudsColor, cloudsColor[0], cloudsColor[1], cloudsColor[2]);
    gl.uniform1f(uSky.time, frameTimeSec);
    gl.bindVertexArray(skyVao);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    draws++;

    // 2. Parts pass
    gl.depthMask(true);
    gl.enable(gl.DEPTH_TEST);
    gl.enable(gl.CULL_FACE);
    gl.cullFace(gl.BACK);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);

    gl.useProgram(partProg);
    gl.uniformMatrix4fv(uPart.vp, false, lastVP);
    gl.uniformMatrix4fv(uPart.lightVP, false, lightVP);
    gl.uniform3f(uPart.camPos, eye.x, eye.y, eye.z);
    gl.uniform1i(uPart.unlit, 0);
    gl.uniform1i(uPart.hasShadows, shadowsEnabled ? 1 : 0);
    gl.uniform3f(uPart.sunDir, lu.uSunDir[0], lu.uSunDir[1], lu.uSunDir[2]);
    gl.uniform3f(uPart.sunColor, lu.uSunColor[0], lu.uSunColor[1], lu.uSunColor[2]);
    gl.uniform3f(uPart.ambientSky, lu.uAmbientSky[0], lu.uAmbientSky[1], lu.uAmbientSky[2]);
    gl.uniform3f(uPart.ambientGround, lu.uAmbientGround[0], lu.uAmbientGround[1], lu.uAmbientGround[2]);
    gl.uniform1f(uPart.brightness, lu.uBrightness);
    gl.uniform1f(uPart.specularScale, lu.uSpecularScale);
    gl.uniform1i(uPart.lightingSoft, lu.uLightingSoft);
    gl.uniform1f(uPart.shadowSoftness, lightingFx.lighting.shadowSoftness);
    gl.uniform3f(
      uPart.shadowColor,
      lightingFx.lighting.shadowColor[0],
      lightingFx.lighting.shadowColor[1],
      lightingFx.lighting.shadowColor[2],
    );
    gl.uniform1f(uPart.fogStart, lightingFx.lighting.fogStart);
    gl.uniform1f(uPart.fogEnd, lightingFx.lighting.fogEnd);
    gl.uniform3f(
      uPart.fogColor,
      fogColor[0],
      fogColor[1],
      fogColor[2],
    );
    // Sort enabled lights closest-to-camera first so the 8-light uniform budget favors visible nearby lights.
    const rawActiveLights = st.lights ?? sceneLights;
    const activeLights =
      rawActiveLights.length > MAX_SCENE_LIGHTS
        ? [...rawActiveLights]
            .filter((l) => l && l.enabled !== false && l.range > 0 && l.brightness > 0)
            .sort(
              (a, b) =>
                (a.x - eye.x) * (a.x - eye.x) +
                (a.y - eye.y) * (a.y - eye.y) +
                (a.z - eye.z) * (a.z - eye.z) -
                ((b.x - eye.x) * (b.x - eye.x) +
                  (b.y - eye.y) * (b.y - eye.y) +
                  (b.z - eye.z) * (b.z - eye.z)),
            )
        : rawActiveLights;
    let uploadedLights = 0;
    for (let i = 0; i < activeLights.length && uploadedLights < MAX_SCENE_LIGHTS; i++) {
      const l = activeLights[i];
      if (!l || l.enabled === false || l.range <= 0 || l.brightness <= 0) continue;
      if (!Number.isFinite(l.x) || !Number.isFinite(l.y) || !Number.isFinite(l.z)) continue;
      const base = uploadedLights * 4;
      lightPosRangeBuf[base] = l.x;
      lightPosRangeBuf[base + 1] = l.y;
      lightPosRangeBuf[base + 2] = l.z;
      lightPosRangeBuf[base + 3] = l.range;
      lightColorBrightBuf[base] = clamp(l.r, 0, 1);
      lightColorBrightBuf[base + 1] = clamp(l.g, 0, 1);
      lightColorBrightBuf[base + 2] = clamp(l.b, 0, 1);
      lightColorBrightBuf[base + 3] = Math.max(0, l.brightness);
      if (l.kind === 'SpotLight' || l.kind === 'SurfaceLight') {
        const fwd = norm3({ x: l.dx ?? 0, y: l.dy ?? -1, z: l.dz ?? 0 });
        const defaultAngle = l.kind === 'SurfaceLight' ? 140 : 90;
        const halfRad = clamp(((l.angleDeg ?? defaultAngle) * 0.5 * Math.PI) / 180, 0.05, Math.PI * 0.49);
        lightDirConeBuf[base] = fwd.x;
        lightDirConeBuf[base + 1] = fwd.y;
        lightDirConeBuf[base + 2] = fwd.z;
        lightDirConeBuf[base + 3] = Math.cos(halfRad);
      } else {
        lightDirConeBuf[base] = 0;
        lightDirConeBuf[base + 1] = -1;
        lightDirConeBuf[base + 2] = 0;
        lightDirConeBuf[base + 3] = -2.0;
      }
      uploadedLights++;
    }
    gl.uniform1i(uPart.lightCount, uploadedLights);
    if (uploadedLights > 0) {
      gl.uniform4fv(uPart.lightPosRange, lightPosRangeBuf);
      gl.uniform4fv(uPart.lightColorBright, lightColorBrightBuf);
      gl.uniform4fv(uPart.lightDirCone, lightDirConeBuf);
    }
    gl.uniform1i(uPart.atmoEnabled, lu.uAtmoEnabled);
    gl.uniform1f(uPart.atmoDensity, lu.uAtmoDensity);
    gl.uniform1f(uPart.atmoOffset, lu.uAtmoOffset);
    gl.uniform3f(uPart.atmoColor, atmoColor[0], atmoColor[1], atmoColor[2]);
    gl.uniform3f(uPart.atmoDecay, atmoDecay[0], atmoDecay[1], atmoDecay[2]);
    gl.uniform1f(uPart.atmoGlare, lu.uAtmoGlare);
    gl.uniform1f(uPart.atmoHaze, lu.uAtmoHaze);
    gl.uniform1f(uPart.atmoStartDist, lu.uAtmoStartDist);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, studTex);
    gl.uniform1i(uPart.studTex, 0);
    gl.activeTexture(gl.TEXTURE1);
    gl.bindTexture(gl.TEXTURE_2D, decalTex);
    gl.uniform1i(uPart.decalTex, 1);
    gl.uniform1i(uPart.meshTex, 2);
    if (shadowTex) {
      gl.activeTexture(gl.TEXTURE3);
      gl.bindTexture(gl.TEXTURE_2D, shadowTex);
      gl.uniform1i(uPart.shadowMap, 3);
    }
    gl.activeTexture(gl.TEXTURE4);
    gl.bindTexture(gl.TEXTURE_2D_ARRAY, matArrayTex);
    gl.uniform1i(uPart.materialArray, 4);
    gl.activeTexture(gl.TEXTURE5);
    gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
    gl.uniform1i(uPart.sky, 5);
    gl.uniform1i(uPart.hasSky, hasSky ? 1 : 0);
    gl.uniform1i(uPart.useTex, 0);

    for (const p of renderList) {
      if (p.id === st.selectedId && !isBaseplatePart(p)) selectedPart = p;
      const custom = partMeshes.get(p.id);
      if (custom && !custom.mesh && custom.hideUntilLoaded) continue;
      const isSpawn = p.className === 'SpawnLocation';
      const isBaseplate = isBaseplatePart(p);
      const matId = resolveMaterialId(p);
      const shapeCode = resolvePartShapeCode(p);
      const rawTopSurface = (p.topSurface || '').trim().toLowerCase();
      const topSurfaceAllowsStuds =
        rawTopSurface === '' ? (matId === 0 || isBaseplate) : rawTopSurface === 'studs';
      const wantStuds =
        !custom?.mesh &&
        !isSpawn &&
        shapeCode === 0 &&
        p.className !== 'MeshPart' &&
        topSurfaceAllowsStuds &&
        (p.className === 'Part' || p.className === 'Seat' || p.className === 'VehicleSeat' || isBaseplate);
      const alpha = clamp(1 - (p.transparency || 0), 0, 1);
      const reflectance = clamp(p.reflectance || 0, 0, 1);
      gl.depthMask(alpha > 0.98);
      const rot = partRotations.get(p.id) || [0, 0, 0];
      if (custom?.mesh) {
        let sx = custom.scale[0];
        let sy = custom.scale[1];
        let sz = custom.scale[2];
        let tx = p.x;
        let ty = p.y;
        let tz = p.z;
        if (custom.fitToPartSize && custom.bounds) {
          const b = custom.bounds;
          const dx = Math.max(1e-4, b.maxX - b.minX);
          const dy = Math.max(1e-4, b.maxY - b.minY);
          const dz = Math.max(1e-4, b.maxZ - b.minZ);
          sx = p.sx / dx;
          sy = p.sy / dy;
          sz = p.sz / dz;
          const cx = (b.minX + b.maxX) * 0.5;
          const cy = (b.minY + b.maxY) * 0.5;
          const cz = (b.minZ + b.maxZ) * 0.5;
          const centerOff = rotateVecByEuler({ x: cx * sx, y: cy * sy, z: cz * sz }, rot[0], rot[1], rot[2]);
          tx -= centerOff.x;
          ty -= centerOff.y;
          tz -= centerOff.z;
        }
        const model = mat4FromTRSEuler(tx, ty, tz, rot[0], rot[1], rot[2], sx, sy, sz);
        gl.uniformMatrix4fv(uPart.model, false, model);
        gl.uniform3f(uPart.color, p.r / 255, p.g / 255, p.b / 255);
        gl.uniform1f(uPart.alpha, alpha);
        gl.uniform1f(uPart.reflectance, reflectance);
        gl.uniform1i(uPart.materialId, matId);
        gl.uniform1i(uPart.topStuds, 0);
        gl.uniform1i(uPart.topDecal, 0);
        if (custom.tex) {
          gl.activeTexture(gl.TEXTURE2);
          gl.bindTexture(gl.TEXTURE_2D, custom.tex);
          gl.uniform1i(uPart.useTex, custom.blendOverBaseColor ? 2 : 1);
        } else {
          gl.uniform1i(uPart.useTex, 0);
        }
        gl.disable(gl.CULL_FACE);
        gl.bindVertexArray(custom.mesh.vao);
        gl.drawArrays(custom.mesh.mode, 0, custom.mesh.count);
        gl.enable(gl.CULL_FACE);
        draws++;
        continue;
      }
      const psx = Math.max(1e-3, Math.abs(p.sx));
      const psy = Math.max(1e-3, Math.abs(p.sy));
      const psz = Math.max(1e-3, Math.abs(p.sz));
      const model = mat4FromTRSEuler(p.x, p.y, p.z, rot[0], rot[1], rot[2], psx, psy, psz);
      gl.uniformMatrix4fv(uPart.model, false, model);
      gl.uniform3f(uPart.color, p.r / 255, p.g / 255, p.b / 255);
      gl.uniform1f(uPart.alpha, alpha);
      gl.uniform1f(uPart.reflectance, reflectance);
      gl.uniform1i(uPart.materialId, matId);
      gl.uniform1i(uPart.topStuds, wantStuds ? 1 : 0);
      gl.uniform1i(uPart.topDecal, isSpawn ? 1 : 0);
      gl.uniform1i(uPart.useTex, 0);
      let mesh = boxMesh;
      if (shapeCode === 1) mesh = wedgeMesh;
      else if (shapeCode === 2) mesh = sphereMesh;
      else if (shapeCode === 3) mesh = partCylMesh;
      else if (shapeCode === 4) mesh = cornerWedgeMesh;
      else if (shapeCode === 5) mesh = capsuleMesh;
      gl.bindVertexArray(mesh.vao);
      gl.drawArrays(mesh.mode, 0, mesh.count);
      draws++;
    }
    gl.depthMask(true);

    // 2a-decals. Per-part multi-face Decal and tiled Texture quads (alpha blended, depth-tested, depth-write off)
    if (partDecals.size > 0) {
      gl.useProgram(decalProg);
      gl.uniformMatrix4fv(uDecal.vp, false, lastVP);
      gl.uniform1i(uDecal.tex, 0);
      gl.uniform1i(uDecal.useTex, 1);
      gl.uniform3f(uDecal.camPos, eye.x, eye.y, eye.z);
      gl.uniform3f(uDecal.sunDir, lu.uSunDir[0], lu.uSunDir[1], lu.uSunDir[2]);
      gl.uniform3f(uDecal.sunColor, lu.uSunColor[0], lu.uSunColor[1], lu.uSunColor[2]);
      gl.uniform3f(uDecal.ambientSky, lu.uAmbientSky[0], lu.uAmbientSky[1], lu.uAmbientSky[2]);
      gl.uniform3f(uDecal.ambientGround, lu.uAmbientGround[0], lu.uAmbientGround[1], lu.uAmbientGround[2]);
      gl.uniform1f(uDecal.brightness, lu.uBrightness);
      gl.uniform1f(uDecal.fogStart, lightingFx.lighting.fogStart);
      gl.uniform1f(uDecal.fogEnd, lightingFx.lighting.fogEnd);
      gl.uniform3f(uDecal.fogColor, fogColor[0], fogColor[1], fogColor[2]);
      gl.activeTexture(gl.TEXTURE0);
      gl.enable(gl.DEPTH_TEST);
      gl.depthMask(false);
      gl.disable(gl.CULL_FACE);
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
      gl.bindVertexArray(decalQuadVao);
      for (const p of renderList) {
        const list = partDecals.get(p.id);
        if (!list || list.length === 0) continue;
        for (let di = 0; di < list.length; di++) {
          const decal = list[di];
          if (!decal || !decal.tex) continue;
          const alpha = clamp(1 - decal.transparency, 0, 1);
          if (alpha <= 0.005) continue;
          const faceOffset = 0.01 + di * 0.001;
          const dm = buildFaceQuadModel(p, decal.face, faceOffset);
          gl.uniformMatrix4fv(uDecal.model, false, dm);
          gl.uniform1f(uDecal.alpha, alpha);
          gl.bindTexture(gl.TEXTURE_2D, decal.tex);
          if (decal.uvRect) {
            const [u0, v0, uW, vH] = decal.uvRect;
            gl.uniform2f(uDecal.uvScale, uW, vH);
            gl.uniform2f(uDecal.uvOffset, u0, v0);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
          } else if (decal.isTexture) {
            const tileU = decal.studsPerTileU > 0 ? decal.studsPerTileU : 2;
            const tileV = decal.studsPerTileV > 0 ? decal.studsPerTileV : 2;
            let fw = p.sx;
            let fh = p.sy;
            if (decal.face === 'Top' || decal.face === 'Bottom') {
              fw = p.sx;
              fh = p.sz;
            } else if (decal.face === 'Left' || decal.face === 'Right') {
              fw = p.sz;
              fh = p.sy;
            }
            gl.uniform2f(uDecal.uvScale, fw / tileU, fh / tileV);
            gl.uniform2f(uDecal.uvOffset, decal.offsetStudsU / tileU, decal.offsetStudsV / tileV);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
          } else {
            gl.uniform2f(uDecal.uvScale, 1, 1);
            gl.uniform2f(uDecal.uvOffset, 0, 0);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
          }
          gl.drawArrays(gl.TRIANGLES, 0, 6);
          draws++;
        }
      }
      gl.enable(gl.CULL_FACE);
      gl.depthMask(true);
    }

    // 2a-hover. Hovered face highlight quad (rgba(0, 120, 212, 0.30) fill + #0078d4 border)
    if (hoveredFace) {
      const hp = renderList.find((p) => p.id === hoveredFace!.partId);
      if (hp) {
        const face = normalToDecalFace(hp, hoveredFace.nx, hoveredFace.ny, hoveredFace.nz);
        const hm = buildFaceQuadModel(hp, face, 0.012);
        gl.enable(gl.DEPTH_TEST);
        gl.depthMask(false);
        gl.disable(gl.CULL_FACE);
        gl.enable(gl.BLEND);
        gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
        gl.useProgram(decalProg);
        gl.uniformMatrix4fv(uDecal.vp, false, lastVP);
        gl.uniformMatrix4fv(uDecal.model, false, hm);
        gl.uniform2f(uDecal.uvScale, 1, 1);
        gl.uniform2f(uDecal.uvOffset, 0, 0);
        gl.uniform1i(uDecal.useTex, 0);
        gl.uniform1f(uDecal.alpha, 1.0);
        gl.uniform4f(uDecal.solidColor, 0.0, 120 / 255, 212 / 255, 0.30);
        gl.bindVertexArray(decalQuadVao);
        gl.drawArrays(gl.TRIANGLES, 0, 6);
        draws++;

        gl.useProgram(lineProg);
        gl.uniformMatrix4fv(uLine.vp, false, lastVP);
        gl.uniformMatrix4fv(uLine.model, false, hm);
        gl.uniform4f(uLine.color, 0.0, 120 / 255, 212 / 255, 1.0);
        gl.bindVertexArray(decalBorderVao);
        gl.drawArrays(gl.LINES, 0, 8);
        draws++;
        gl.enable(gl.CULL_FACE);
        gl.depthMask(true);
      }
    }

    // 2a. Heightfield terrain, animated water plane, and brush preview
    if (terrainEngine) {
      const nowSec = performance.now() * 0.001;
      if (terrainEngine.hasTerrain) {
        if (terrainCachedEngine !== terrainEngine || terrainCachedVersion !== terrainEngine.version) {
          const meshData = terrainEngine.buildMeshData();
          gl.bindBuffer(gl.ARRAY_BUFFER, terrainPosVbo);
          gl.bufferData(gl.ARRAY_BUFFER, meshData.positions, gl.DYNAMIC_DRAW);
          gl.bindBuffer(gl.ARRAY_BUFFER, terrainNormVbo);
          gl.bufferData(gl.ARRAY_BUFFER, meshData.normals, gl.DYNAMIC_DRAW);
          gl.bindBuffer(gl.ARRAY_BUFFER, terrainColorVbo);
          gl.bufferData(gl.ARRAY_BUFFER, meshData.colors, gl.DYNAMIC_DRAW);
          terrainVertexCount = meshData.vertexCount;
          terrainCachedEngine = terrainEngine;
          terrainCachedVersion = terrainEngine.version;
        }
        if (terrainHeightCachedEngine !== terrainEngine || terrainHeightCachedVersion !== terrainEngine.version) {
          const n = Math.max(2, terrainEngine.samplesPerSide);
          const pixels = new Uint8Array(n * n * 4);
          const ws = terrainEngine.worldSize;
          for (let iz = 0; iz < n; iz++) {
            const wz = (iz / (n - 1) - 0.5) * ws;
            for (let ix = 0; ix < n; ix++) {
              const wx = (ix / (n - 1) - 0.5) * ws;
              const h = terrainEngine.getHeightAtWorld(wx, wz);
              const enc = Math.round(clamp((h + 64) / 192, 0, 1) * 255);
              const o = (iz * n + ix) * 4;
              pixels[o] = enc;
              pixels[o + 1] = enc;
              pixels[o + 2] = enc;
              pixels[o + 3] = 255;
            }
          }
          gl.bindTexture(gl.TEXTURE_2D, terrainHeightTex);
          gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, n, n, 0, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
          terrainHeightCachedEngine = terrainEngine;
          terrainHeightCachedVersion = terrainEngine.version;
          hasTerrainHeightTex = true;
        }
        if (terrainVertexCount > 0) {
          gl.useProgram(terrainProg);
          gl.uniformMatrix4fv(uTerrain.vp, false, lastVP);
          gl.uniformMatrix4fv(uTerrain.lightVP, false, lightVP);
          gl.uniform3f(uTerrain.camPos, eye.x, eye.y, eye.z);
          gl.uniform1f(uTerrain.seaLevel, terrainEngine.seaLevel ?? 0);
          gl.uniform1i(uTerrain.hasSea, terrainEngine.seaLevel !== null ? 1 : 0);
          gl.uniform1f(uTerrain.time, nowSec);
          gl.uniform1i(uTerrain.hasShadows, shadowsEnabled ? 1 : 0);
          gl.uniform1f(uTerrain.shadowSoftness, lightingFx.lighting.shadowSoftness);
          gl.uniform3f(
            uTerrain.shadowColor,
            lightingFx.lighting.shadowColor[0],
            lightingFx.lighting.shadowColor[1],
            lightingFx.lighting.shadowColor[2],
          );
          gl.uniform1f(uTerrain.fogStart, lightingFx.lighting.fogStart);
          gl.uniform1f(uTerrain.fogEnd, lightingFx.lighting.fogEnd);
          gl.uniform3f(
            uTerrain.fogColor,
            fogColor[0],
            fogColor[1],
            fogColor[2],
          );
          if (shadowTex) {
            gl.activeTexture(gl.TEXTURE3);
            gl.bindTexture(gl.TEXTURE_2D, shadowTex);
            gl.uniform1i(uTerrain.shadowMap, 3);
          }
          gl.activeTexture(gl.TEXTURE4);
          gl.bindTexture(gl.TEXTURE_2D_ARRAY, matArrayTex);
          gl.uniform1i(uTerrain.materialArray, 4);
          gl.uniform3f(uTerrain.sunDir, lu.uSunDir[0], lu.uSunDir[1], lu.uSunDir[2]);
          gl.uniform3f(uTerrain.sunColor, lu.uSunColor[0], lu.uSunColor[1], lu.uSunColor[2]);
          gl.uniform3f(uTerrain.ambientSky, lu.uAmbientSky[0], lu.uAmbientSky[1], lu.uAmbientSky[2]);
          gl.uniform3f(uTerrain.ambientGround, lu.uAmbientGround[0], lu.uAmbientGround[1], lu.uAmbientGround[2]);
          gl.uniform1f(uTerrain.brightness, lu.uBrightness);
          gl.uniform1i(uTerrain.atmoEnabled, lu.uAtmoEnabled);
          gl.uniform1f(uTerrain.atmoDensity, lu.uAtmoDensity);
          gl.uniform1f(uTerrain.atmoOffset, lu.uAtmoOffset);
          gl.uniform3f(uTerrain.atmoColor, atmoColor[0], atmoColor[1], atmoColor[2]);
          gl.uniform3f(uTerrain.atmoDecay, atmoDecay[0], atmoDecay[1], atmoDecay[2]);
          gl.uniform1f(uTerrain.atmoGlare, lu.uAtmoGlare);
          gl.uniform1f(uTerrain.atmoHaze, lu.uAtmoHaze);
          gl.uniform1f(uTerrain.atmoStartDist, lu.uAtmoStartDist);
          gl.disable(gl.CULL_FACE);
          gl.bindVertexArray(terrainVao);
          gl.drawArrays(gl.TRIANGLES, 0, terrainVertexCount);
          gl.enable(gl.CULL_FACE);
          draws++;
        }
      } else {
        terrainVertexCount = 0;
        terrainCachedVersion = terrainEngine.version;
        terrainCachedEngine = terrainEngine;
        terrainHeightCachedVersion = terrainEngine.version;
        terrainHeightCachedEngine = terrainEngine;
        hasTerrainHeightTex = false;
      }

      if (terrainEngine.seaLevel !== null) {
        gl.useProgram(waterProg);
        gl.uniformMatrix4fv(uWater.vp, false, lastVP);
        gl.uniform1f(uWater.worldSize, terrainEngine.worldSize);
        gl.uniform1f(uWater.seaLevel, terrainEngine.seaLevel);
        gl.uniform1f(uWater.time, nowSec);
        gl.uniform3f(uWater.camPos, eye.x, eye.y, eye.z);
        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
        gl.uniform1i(uWater.sky, 0);
        gl.uniform1i(uWater.hasSky, hasSky ? 1 : 0);
        gl.activeTexture(gl.TEXTURE1);
        gl.bindTexture(gl.TEXTURE_2D, terrainHeightTex);
        gl.uniform1i(uWater.terrainHeightTex, 1);
        gl.uniform1i(uWater.hasTerrainHeight, hasTerrainHeightTex ? 1 : 0);
        gl.uniform3f(uWater.sunDir, lu.uSunDir[0], lu.uSunDir[1], lu.uSunDir[2]);
        gl.uniform3f(uWater.sunColor, lu.uSunColor[0], lu.uSunColor[1], lu.uSunColor[2]);
        gl.uniform1f(uWater.fogStart, lightingFx.lighting.fogStart);
        gl.uniform1f(uWater.fogEnd, lightingFx.lighting.fogEnd);
        gl.uniform3f(
          uWater.fogColor,
          fogColor[0],
          fogColor[1],
          fogColor[2],
        );
        gl.uniform1i(uWater.atmoEnabled, lu.uAtmoEnabled);
        gl.uniform1f(uWater.atmoDensity, lu.uAtmoDensity);
        gl.uniform1f(uWater.atmoOffset, lu.uAtmoOffset);
        gl.uniform3f(uWater.atmoColor, atmoColor[0], atmoColor[1], atmoColor[2]);
        gl.uniform3f(uWater.atmoDecay, atmoDecay[0], atmoDecay[1], atmoDecay[2]);
        gl.uniform1f(uWater.atmoGlare, lu.uAtmoGlare);
        gl.uniform1f(uWater.atmoHaze, lu.uAtmoHaze);
        gl.uniform1f(uWater.atmoStartDist, lu.uAtmoStartDist);
        gl.depthMask(false);
        gl.disable(gl.CULL_FACE);
        gl.bindVertexArray(waterVao);
        gl.drawArrays(gl.TRIANGLES, 0, waterVertexCount);
        gl.enable(gl.CULL_FACE);
        gl.depthMask(true);

        draws++;
      }

      if (terrainBrush?.active && terrainBrushHit) {
        const r = Math.max(1, terrainBrush.radius);
        const cx = terrainBrushHit.x;
        const cy = terrainBrushHit.y;
        const cz = terrainBrushHit.z;
        const verts: number[] = [];
        const pushSeg = (x0: number, y0: number, z0: number, x1: number, y1: number, z1: number) => {
          verts.push(x0, y0, z0, x1, y1, z1);
        };
        if (terrainBrush.shape === 'box') {
          const corners: Array<[number, number]> = [
            [cx - r, cz - r],
            [cx + r, cz - r],
            [cx + r, cz + r],
            [cx - r, cz + r],
          ];
          const steps = 8;
          for (let e = 0; e < 4; e++) {
            const [ax, az] = corners[e];
            const [bx, bz] = corners[(e + 1) % 4];
            for (let s = 0; s < steps; s++) {
              const t0 = s / steps;
              const t1 = (s + 1) / steps;
              const x0 = ax + (bx - ax) * t0;
              const z0 = az + (bz - az) * t0;
              const x1 = ax + (bx - ax) * t1;
              const z1 = az + (bz - az) * t1;
              pushSeg(x0, terrainEngine.getHeightAtWorld(x0, z0) + 0.35, z0, x1, terrainEngine.getHeightAtWorld(x1, z1) + 0.35, z1);
            }
            const hy = terrainEngine.getHeightAtWorld(ax, az) + 0.35;
            pushSeg(ax, hy, az, ax, hy + r * 0.5, az);
          }
        } else {
          const segs = 36;
          for (let i = 0; i < segs; i++) {
            const a0 = (i / segs) * Math.PI * 2;
            const a1 = ((i + 1) / segs) * Math.PI * 2;
            const x0 = cx + Math.cos(a0) * r;
            const z0 = cz + Math.sin(a0) * r;
            const x1 = cx + Math.cos(a1) * r;
            const z1 = cz + Math.sin(a1) * r;
            pushSeg(x0, terrainEngine.getHeightAtWorld(x0, z0) + 0.35, z0, x1, terrainEngine.getHeightAtWorld(x1, z1) + 0.35, z1);
            if (terrainBrush.shape === 'sphere') {
              pushSeg(
                cx + Math.cos(a0) * r,
                cy + Math.sin(a0) * r,
                cz,
                cx + Math.cos(a1) * r,
                cy + Math.sin(a1) * r,
                cz,
              );
              pushSeg(
                cx,
                cy + Math.sin(a0) * r,
                cz + Math.cos(a0) * r,
                cx,
                cy + Math.sin(a1) * r,
                cz + Math.cos(a1) * r,
              );
            }
          }
        }
        const brushData = new Float32Array(verts);
        gl.bindBuffer(gl.ARRAY_BUFFER, terrainBrushVbo);
        gl.bufferData(gl.ARRAY_BUFFER, brushData, gl.DYNAMIC_DRAW);
        gl.useProgram(lineProg);
        gl.uniformMatrix4fv(uLine.vp, false, lastVP);
        gl.uniformMatrix4fv(uLine.model, false, mat4Identity());
        gl.uniform4f(uLine.color, 0.0, 0.9, 1.0, 0.82);
        gl.disable(gl.DEPTH_TEST);
        gl.depthMask(false);
        gl.bindVertexArray(terrainBrushVao);
        gl.drawArrays(gl.LINES, 0, brushData.length / 3);
        gl.enable(gl.DEPTH_TEST);
        gl.depthMask(true);

        draws++;
      }
    }

    // 2b. Ground grid overlay (showGrid)
    if (renderOpts.showGrid) {
      ensureGrid(renderOpts.gridSize);
      if (gridVertexCount > 0) {
        gl.useProgram(lineProg);
        gl.uniformMatrix4fv(uLine.vp, false, lastVP);
        gl.uniformMatrix4fv(uLine.model, false, mat4Identity());
        gl.uniform4f(uLine.color, isDarkTheme ? 0.82 : 0.22, isDarkTheme ? 0.87 : 0.25, isDarkTheme ? 0.94 : 0.30, isDarkTheme ? 0.26 : 0.26);
        gl.depthMask(false);
        gl.bindVertexArray(gridVao);
        gl.drawArrays(gl.LINES, 0, gridVertexCount);
        gl.depthMask(true);

        draws++;
      }
    }

    // 2c. Wireframe edge overlay (wireframe)
    if (renderOpts.wireframe) {
      gl.useProgram(lineProg);
      gl.uniformMatrix4fv(uLine.vp, false, lastVP);
      gl.uniform4f(uLine.color, 0.15, 0.95, 0.45, 0.95);
      gl.bindVertexArray(wireBoxTriMesh.vao);
      for (const p of renderList) {
        const rot = partRotations.get(p.id) || [0, 0, 0];
        const wm = mat4FromTRSEuler(p.x, p.y, p.z, rot[0], rot[1], rot[2], p.sx + 0.03, p.sy + 0.03, p.sz + 0.03);
        gl.uniformMatrix4fv(uLine.model, false, wm);
        gl.drawArrays(wireBoxTriMesh.mode, 0, wireBoxTriMesh.count);
        draws++;
      }
    }

    // 2d. Bounding box AABB overlay (boundingBoxes)
    if (renderOpts.boundingBoxes) {
      gl.useProgram(lineProg);
      gl.uniformMatrix4fv(uLine.vp, false, lastVP);
      gl.uniform4f(uLine.color, 0.0, 0.898, 1.0, 0.95);
      gl.bindVertexArray(wireBoxMesh.vao);
      for (const p of renderList) {
        if (isBaseplatePart(p)) continue;
        const rot = partRotations.get(p.id) || [0, 0, 0];
        let ax = p.sx;
        let ay = p.sy;
        let az = p.sz;
        if (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0) {
          const rm = mat4FromTRSEuler(0, 0, 0, rot[0], rot[1], rot[2], p.sx, p.sy, p.sz);
          ax = Math.abs(rm[0]) + Math.abs(rm[4]) + Math.abs(rm[8]);
          ay = Math.abs(rm[1]) + Math.abs(rm[5]) + Math.abs(rm[9]);
          az = Math.abs(rm[2]) + Math.abs(rm[6]) + Math.abs(rm[10]);
        }
        const bm = mat4FromTRS(p.x, p.y, p.z, ax + 0.04, ay + 0.04, az + 0.04);
        gl.uniformMatrix4fv(uLine.model, false, bm);
        gl.drawArrays(wireBoxMesh.mode, 0, wireBoxMesh.count);
        draws++;
      }
    }

    // 2e. Real Weld / WeldConstraint / Attachment / Constraint 3D adornments (showWelds)
    if (renderOpts.showWelds) {
      const partById = new Map<number, GlStudioPart>();
      for (const p of parts) {
        partById.set(p.id, p);
      }
      const resolvedLinks: StudioConstraintLink[] = [];
      const explicitLinks = st.constraints ?? constraintLinks;
      for (let i = 0; i < explicitLinks.length; i++) {
        resolvedLinks.push(explicitLinks[i]);
      }
      if (st.explorer && st.explorer.length > 0) {
        for (const item of st.explorer) {
          const cn = item.className || '';
          const isWeldOrConstraint =
            cn === 'Weld' ||
            cn === 'WeldConstraint' ||
            cn === 'Motor6D' ||
            cn === 'Motor' ||
            cn === 'Snap' ||
            cn === 'Glue' ||
            cn === 'ManualWeld' ||
            cn === 'ManualGlue' ||
            cn === 'Attachment' ||
            cn.endsWith('Constraint');
          if (!isWeldOrConstraint) continue;
          const p0 = item.part0Id ?? item.Part0 ?? item.parentId ?? 0;
          const p1 = item.part1Id ?? item.Part1;
          if (p0 <= 0 && (!p1 || p1 <= 0)) continue;
          if (cn !== 'Attachment' && (!p1 || p1 <= 0)) continue;
          resolvedLinks.push({
            id: item.id,
            kind: cn,
            part0Id: p0,
            part1Id: p1,
            c0: item.c0,
            c1: item.c1,
            enabled: item.enabled,
          });
        }
      }

      const toWorldPoint = (p: GlStudioPart, off?: [number, number, number]): Vec3 => {
        if (!off) return { x: p.x, y: p.y, z: p.z };
        const rot = partRotations.get(p.id);
        const local: Vec3 = { x: off[0], y: off[1], z: off[2] };
        const wOff = rot && hasNonZeroEuler(rot) ? rotateVecByEuler(local, rot[0], rot[1], rot[2]) : local;
        return { x: p.x + wOff.x, y: p.y + wOff.y, z: p.z + wOff.z };
      };

      const weldLineFloats: number[] = [];
      const springLineFloats: number[] = [];
      const mechLineFloats: number[] = [];
      const markers: Array<{ pos: Vec3; color: [number, number, number]; alpha: number; radius: number }> = [];

      for (const link of resolvedLinks) {
        const p0 = partById.get(link.part0Id);
        if (!p0) continue;
        const a0 = toWorldPoint(p0, link.c0);
        const alpha = link.enabled === false ? 0.35 : 0.95;
        const kind = link.kind || 'Weld';

        if (kind === 'Attachment') {
          markers.push({ pos: a0, color: [1.0, 0.84, 0.15], alpha, radius: 0.22 });
          continue;
        }
        const p1 = link.part1Id ? partById.get(link.part1Id) : undefined;
        if (!p1) continue;
        const a1 = toWorldPoint(p1, link.c1);

        if (
          kind === 'Weld' ||
          kind === 'WeldConstraint' ||
          kind === 'Motor6D' ||
          kind === 'Motor' ||
          kind === 'Snap' ||
          kind === 'Glue' ||
          kind === 'ManualWeld' ||
          kind === 'ManualGlue'
        ) {
          weldLineFloats.push(a0.x, a0.y, a0.z, a1.x, a1.y, a1.z);
          markers.push({ pos: a0, color: [0.133, 0.773, 0.369], alpha, radius: 0.16 });
          markers.push({ pos: a1, color: [0.133, 0.773, 0.369], alpha, radius: 0.16 });
        } else if (kind === 'RopeConstraint' || kind === 'SpringConstraint' || kind === 'RodConstraint') {
          springLineFloats.push(a0.x, a0.y, a0.z, a1.x, a1.y, a1.z);
          markers.push({ pos: a0, color: [1.0, 0.58, 0.12], alpha, radius: 0.18 });
          markers.push({ pos: a1, color: [1.0, 0.58, 0.12], alpha, radius: 0.18 });
        } else {
          mechLineFloats.push(a0.x, a0.y, a0.z, a1.x, a1.y, a1.z);
          markers.push({ pos: a0, color: [0.22, 0.74, 0.97], alpha, radius: 0.18 });
          markers.push({ pos: a1, color: [0.22, 0.74, 0.97], alpha, radius: 0.18 });
        }
      }

      const drawConstraintBatch = (floats: number[], r: number, g: number, b: number, a: number) => {
        if (floats.length === 0) return;
        if (weldVertsBuf.length < floats.length) {
          let cap = Math.max(64, weldVertsBuf.length || 64);
          while (cap < floats.length) cap *= 2;
          weldVertsBuf = new Float32Array(cap);
        }
        weldVertsBuf.set(floats, 0);
        gl.bindBuffer(gl.ARRAY_BUFFER, weldVbo);
        gl.bufferData(gl.ARRAY_BUFFER, weldVertsBuf.subarray(0, floats.length), gl.DYNAMIC_DRAW);
        gl.useProgram(lineProg);
        gl.uniformMatrix4fv(uLine.vp, false, lastVP);
        gl.uniformMatrix4fv(uLine.model, false, mat4Identity());
        gl.uniform4f(uLine.color, r, g, b, a);
        gl.bindVertexArray(weldVao);
        gl.drawArrays(gl.LINES, 0, floats.length / 3);
        draws++;
      };

      if (weldLineFloats.length > 0 || springLineFloats.length > 0 || mechLineFloats.length > 0 || markers.length > 0) {
        gl.disable(gl.DEPTH_TEST);
        gl.depthMask(false);
        drawConstraintBatch(weldLineFloats, 0.133, 0.773, 0.369, 0.95);
        drawConstraintBatch(springLineFloats, 1.0, 0.58, 0.12, 0.95);
        drawConstraintBatch(mechLineFloats, 0.22, 0.74, 0.97, 0.95);
        if (markers.length > 0) {
          gl.useProgram(partProg);
          gl.uniformMatrix4fv(uPart.vp, false, lastVP);
          gl.uniform1i(uPart.topStuds, 0);
          gl.uniform1i(uPart.topDecal, 0);
          gl.uniform1i(uPart.useTex, 0);
          gl.uniform1i(uPart.unlit, 1);
          gl.bindVertexArray(sphereMesh.vao);
          for (const mk of markers) {
            const d = mk.radius * 2;
            gl.uniformMatrix4fv(uPart.model, false, mat4FromTRS(mk.pos.x, mk.pos.y, mk.pos.z, d, d, d));
            gl.uniform3f(uPart.color, mk.color[0], mk.color[1], mk.color[2]);
            gl.uniform1f(uPart.alpha, mk.alpha);
            gl.drawArrays(sphereMesh.mode, 0, sphereMesh.count);
            draws++;
          }
        }
        gl.enable(gl.DEPTH_TEST);
        gl.depthMask(true);
      }
    }

    // 3. SelectionBox (thick outline + multi-select/container group bbox) + 3D DraggerFramework gizmo pass
    const expandedSelIds = expandSelectedPartIds(st, getCurrentSelectedSnapshot());
    const selPartsForOutline: GlStudioPart[] = [];
    for (const p of renderList) {
      if (isBaseplatePart(p)) continue;
      if (!isDescendantOfWorkspace(st, p.id)) continue;
      if (expandedSelIds.has(p.id)) {
        selPartsForOutline.push(p);
      }
    }
    if (!selectedPart && selPartsForOutline.length > 0) {
      selectedPart = selPartsForOutline.find((p) => p.id === st.selectedId) || selPartsForOutline[0];
    }
    const outlineRgb = getViewportOutlineColor(st.theme);
    const dprScale = Math.min(2, window.devicePixelRatio || 1);
    const selStyle = renderOpts.selectionStyle || 'outline';

    const groupBounds =
      selPartsForOutline.length > 1
        ? computeCombinedWorldBounds(
            selPartsForOutline.map((p) => ({
              x: p.x,
              y: p.y,
              z: p.z,
              sx: p.sx,
              sy: p.sy,
              sz: p.sz,
              rotation: partRotations.get(p.id),
            })),
          )
        : null;

    if (selPartsForOutline.length > 0) {
      if (selStyle === 'box' || selStyle === 'both') {
        gl.useProgram(partProg);
        gl.uniformMatrix4fv(uPart.vp, false, lastVP);
        gl.uniform1i(uPart.topStuds, 0);
        gl.uniform1i(uPart.topDecal, 0);
        gl.uniform1i(uPart.useTex, 0);
        gl.uniform1i(uPart.unlit, 1);
        gl.uniform3f(uPart.color, outlineRgb[0], outlineRgb[1], outlineRgb[2]);
        gl.uniform1f(uPart.alpha, 0.22);
        gl.depthMask(false);
        gl.bindVertexArray(boxMesh.vao);
        for (const sp of selPartsForOutline) {
          const spRot = partRotations.get(sp.id) || [0, 0, 0];
          const boxM = mat4FromTRSEuler(sp.x, sp.y, sp.z, spRot[0], spRot[1], spRot[2], sp.sx + 0.08, sp.sy + 0.08, sp.sz + 0.08);
          gl.uniformMatrix4fv(uPart.model, false, boxM);
          gl.drawArrays(boxMesh.mode, 0, boxMesh.count);
          draws++;
        }
        gl.depthMask(true);

      }
      if (selStyle === 'outline' || selStyle === 'both') {
        gl.useProgram(thickLineProg);
        gl.uniformMatrix4fv(uThick.vp, false, lastVP);
        gl.uniform2f(uThick.viewport, w, h);
        gl.uniform1f(uThick.thicknessPx, (groupBounds ? 2.0 : 3.0) * dprScale);
        gl.uniform4f(uThick.color, outlineRgb[0], outlineRgb[1], outlineRgb[2], groupBounds ? 0.72 : 1.0);
        gl.disable(gl.CULL_FACE);
        gl.bindVertexArray(thickWireVao);
        for (const sp of selPartsForOutline) {
          const spRot = partRotations.get(sp.id) || [0, 0, 0];
          const selM = mat4FromTRSEuler(sp.x, sp.y, sp.z, spRot[0], spRot[1], spRot[2], sp.sx + 0.06, sp.sy + 0.06, sp.sz + 0.06);
          gl.uniformMatrix4fv(uThick.model, false, selM);
          gl.drawArrays(gl.TRIANGLES, 0, thickWireCount);
          draws++;
        }
        if (groupBounds) {
          gl.uniform1f(uThick.thicknessPx, 3.0 * dprScale);
          gl.uniform4f(uThick.color, outlineRgb[0], outlineRgb[1], outlineRgb[2], 1.0);
          const groupM = mat4FromTRS(
            groupBounds.center.x,
            groupBounds.center.y,
            groupBounds.center.z,
            groupBounds.size.x + 0.14,
            groupBounds.size.y + 0.14,
            groupBounds.size.z + 0.14,
          );
          gl.uniformMatrix4fv(uThick.model, false, groupM);
          gl.drawArrays(gl.TRIANGLES, 0, thickWireCount);
          draws++;
        }
        gl.enable(gl.CULL_FACE);
      }

      // Secondary selection highlight for Model.PrimaryPart when a Model is selected
      const primaryPartIds = new Set<number>();
      const selSnap = getCurrentSelectedSnapshot();
      const checkPrimary = (id: number) => {
        const expItem = st.explorer?.find((e) => e.id === id);
        if (expItem?.className === 'Model' && expItem.primaryPartId && expItem.primaryPartId > 0) {
          primaryPartIds.add(expItem.primaryPartId);
        }
        const pItem = parts.find((p) => p.id === id);
        if (pItem?.className === 'Model' && pItem.primaryPartId && pItem.primaryPartId > 0) {
          primaryPartIds.add(pItem.primaryPartId);
        }
      };
      if (st.selectedId > 0) checkPrimary(st.selectedId);
      for (const sid of selSnap) checkPrimary(sid);
      if (primaryPartIds.size > 0) {
        gl.useProgram(thickLineProg);
        gl.uniformMatrix4fv(uThick.vp, false, lastVP);
        gl.uniform2f(uThick.viewport, w, h);
        gl.uniform1f(uThick.thicknessPx, 2.2 * dprScale);
        gl.uniform4f(uThick.color, 1.0, 0.78, 0.18, 0.96);
        gl.disable(gl.CULL_FACE);
        gl.bindVertexArray(thickWireVao);
        for (const ppId of primaryPartIds) {
          const pp = renderList.find((p) => p.id === ppId);
          if (!pp) continue;
          const ppRot = partRotations.get(pp.id) || [0, 0, 0];
          const ppM = mat4FromTRSEuler(pp.x, pp.y, pp.z, ppRot[0], ppRot[1], ppRot[2], pp.sx + 0.11, pp.sy + 0.11, pp.sz + 0.11);
          gl.uniformMatrix4fv(uThick.model, false, ppM);
          gl.drawArrays(gl.TRIANGLES, 0, thickWireCount);
          draws++;
        }
        gl.enable(gl.CULL_FACE);
      }
    }
    // 3b. Drag-select (rubber band) overlay: above 3D scene & selection outlines, below gizmo handles.
    // Matches DragSelectionView.luau:24-29 & Colors.luau:58-75: 1px solid #B3B3B3 border, transparent fill.
    if (dragSelect.active && dragSelect.dragging) {
      if (cachedCanvasWidth > 0 && cachedCanvasHeight > 0) {
        const dr = normalizeDragRect(dragSelect.start, dragSelect.current);
        const dprX = w / cachedCanvasWidth;
        const dprY = h / cachedCanvasHeight;
        const pxL = Math.round((dr.left - cachedCanvasLeft) * dprX) + 0.5;
        const pxR = Math.round((dr.right - cachedCanvasLeft) * dprX) + 0.5;
        const pxT = Math.round((dr.top - cachedCanvasTop) * dprY) + 0.5;
        const pxB = Math.round((dr.bottom - cachedCanvasTop) * dprY) + 0.5;
        const x0 = clamp((pxL / w) * 2 - 1, -1, 1);
        const x1 = clamp((pxR / w) * 2 - 1, -1, 1);
        const y0 = clamp(1 - (pxT / h) * 2, -1, 1);
        const y1 = clamp(1 - (pxB / h) * 2, -1, 1);
        rectVertsBuf[0] = x0; rectVertsBuf[1] = y0;
        rectVertsBuf[2] = x1; rectVertsBuf[3] = y0;
        rectVertsBuf[4] = x1; rectVertsBuf[5] = y1;
        rectVertsBuf[6] = x0; rectVertsBuf[7] = y1;
        gl.disable(gl.DEPTH_TEST);
        gl.disable(gl.CULL_FACE);
        gl.depthMask(false);
        gl.useProgram(overlayProg);
        gl.bindVertexArray(overlayVao);
        gl.bindBuffer(gl.ARRAY_BUFFER, overlayVbo);
        gl.bufferSubData(gl.ARRAY_BUFFER, 0, rectVertsBuf);
        gl.uniform4f(
          uOverlay.color,
          STUDIO_MARQUEE_BORDER_RGB[0],
          STUDIO_MARQUEE_BORDER_RGB[1],
          STUDIO_MARQUEE_BORDER_RGB[2],
          1.0,
        );
        gl.drawArrays(gl.LINE_LOOP, 0, 4);
        gl.enable(gl.CULL_FACE);
        gl.enable(gl.DEPTH_TEST);
        gl.depthMask(true);

        draws += 1;
      }
    }

    const gizmoAnchor: GlStudioPart | null =
      selectedPart && !renderOpts.lockModeActive && !isPartLocked(selectedPart)
        ? getGizmoAnchor(selectedPart)
        : null;
    if (gizmoAnchor) {
      const sp = gizmoAnchor;

      const tool = st.gizmoTool || 0;
      if (tool >= 1 && tool <= 4) {
        const hScale = getGizmoScale(sp);
        const half = [sp.sx * 0.5, sp.sy * 0.5, sp.sz * 0.5];
        const center: Vec3 = { x: sp.x, y: sp.y, z: sp.z };
        const ringRad = getRotateRingRadius(half, hScale);
        const gizmoRot = getGizmoRotation(sp, selPartsForOutline.length);
        const isLocalGizmo = hasNonZeroEuler(gizmoRot);

        const drawGizmoPass = (xrayAlpha: number | null) => {
          if (xrayAlpha === null) {
            gl.enable(gl.DEPTH_TEST);
            gl.depthMask(false);
          } else {
            gl.disable(gl.DEPTH_TEST);
            gl.depthMask(false);
          }
          gl.useProgram(partProg);
          gl.uniformMatrix4fv(uPart.vp, false, lastVP);
          gl.uniform1i(uPart.topStuds, 0);
          gl.uniform1i(uPart.topDecal, 0);
          gl.uniform1i(uPart.useTex, 0);
          gl.uniform1i(uPart.unlit, 1);

          if (tool === 1 || tool === 4) {
            // MoveHandleView.luau exact proportions
            const offset = 0.6 * hScale;
            const shaftLen = 4.0 * hScale;
            const shaftRad = 0.1 * hScale;
            const coneH = 1.0 * hScale;
            const coneRad = 0.3 * hScale;
            const alpha = xrayAlpha === null ? 1.0 : xrayAlpha;
            for (let i = 0; i < AXIS_DEFS.length; i++) {
              const a = AXIS_DEFS[i];
              const aDir = getOrientedAxisDir(a.dir, gizmoRot);
              const active = (i === hoveredGizmoIdx && (tool !== 4 || hoveredGizmoTool === 1)) || (activeDrag?.tool === 1 && activeDrag.axisIdx === i);
              const boost = active ? 1.28 : 1.0;
              const col = active ? a.color : a.dim;
              const upHint = a.axis === 1 ? { x: 0, y: 0, z: 1 } : { x: 0, y: 1, z: 0 };
              const up = isLocalGizmo ? getOrientedAxisDir(upHint, gizmoRot) : upHint;
              const right = norm3(cross3(aDir, up));
              const fixedUp = cross3(right, aDir);

              const shaftStart = add3(center, scale3(aDir, half[a.axis] + offset));
              gl.uniformMatrix4fv(uPart.model, false, mat4FromBasis(shaftStart, right, fixedUp, aDir, shaftRad * boost, shaftLen));
              gl.uniform3f(uPart.color, col[0], col[1], col[2]);
              gl.uniform1f(uPart.alpha, alpha);
              gl.bindVertexArray(cylMesh.vao);
              gl.drawArrays(cylMesh.mode, 0, cylMesh.count);
              draws++;

              const coneStart = add3(shaftStart, scale3(aDir, shaftLen));
              gl.uniformMatrix4fv(uPart.model, false, mat4FromBasis(coneStart, right, fixedUp, aDir, coneRad * boost, coneH));
              gl.bindVertexArray(coneMesh.vao);
              gl.drawArrays(coneMesh.mode, 0, coneMesh.count);
              draws++;
            }
          }
          if (tool === 2 || tool === 4) {
            // ScaleHandleView.luau floating spheres (offset past move cone tips in Transform mode)
            const alpha = xrayAlpha === null ? 1.0 : xrayAlpha;
            const scaleDist = (tool === 4 ? 6.3 : 1.5) * hScale;
            for (let i = 0; i < AXIS_DEFS.length; i++) {
              const a = AXIS_DEFS[i];
              const aDir = getOrientedAxisDir(a.dir, gizmoRot);
              const active = (i === hoveredGizmoIdx && (tool !== 4 || hoveredGizmoTool === 2)) || (activeDrag?.tool === 2 && activeDrag.axisIdx === i);
              const boost = active ? 1.22 : 1.0;
              const col = active ? a.color : a.dim;
              const ballPos = add3(center, scale3(aDir, half[a.axis] + scaleDist));
              const dia = (tool === 4 ? 0.85 : 1.0) * hScale * boost;
              gl.uniformMatrix4fv(uPart.model, false, mat4FromTRS(ballPos.x, ballPos.y, ballPos.z, dia, dia, dia));
              gl.uniform3f(uPart.color, col[0], col[1], col[2]);
              gl.uniform1f(uPart.alpha, alpha);
              gl.bindVertexArray(sphereMesh.vao);
              gl.drawArrays(sphereMesh.mode, 0, sphereMesh.count);
              draws++;
            }
          }
          if (tool === 3 || tool === 4) {
            // RotateHandleView.luau 3 true 3D interactive torus rings
            const alpha = xrayAlpha === null ? 1.0 : xrayAlpha;
            gl.bindVertexArray(torusMesh.vao);
            for (let i = 0; i < RING_DEFS.length; i++) {
              const rd = getOrientedRingDef(RING_DEFS[i], gizmoRot);
              const active = (i === hoveredGizmoIdx && (tool !== 4 || hoveredGizmoTool === 3)) || (activeDrag?.mode === 'rotate' && activeDrag.axisIdx === i);
              gl.uniformMatrix4fv(uPart.model, false, mat4FromBasis(center, rd.r, rd.u, rd.n, ringRad, ringRad));
              gl.uniform3f(uPart.color, rd.color[0], rd.color[1], rd.color[2]);
              gl.uniform1f(uPart.alpha, active && xrayAlpha === null ? 1.0 : alpha);
              gl.drawArrays(torusMesh.mode, 0, torusMesh.count);
              draws++;
            }
          }
        };

        // Real DraggerFramework two-pass depth occlusion:
        // Pass 1: DEPTH_TEST on, solid bright; Pass 2: DEPTH_TEST off, translucent X-ray.
        drawGizmoPass(null);
        drawGizmoPass(tool === 2 ? 0.25 : 0.45);

        // Subtle local-space indicator tripod at part corner when localSpace is enabled
        if (renderOpts.localSpace && isLocalGizmo) {
          const tripLen = 0.9 * hScale;
          const cornerLocal: Vec3 = { x: -half[0] - 0.15 * hScale, y: -half[1] - 0.15 * hScale, z: -half[2] - 0.15 * hScale };
          const corner = add3(center, isLocalGizmo ? rotateVecByEuler(cornerLocal, gizmoRot[0], gizmoRot[1], gizmoRot[2]) : cornerLocal);
          const axes: Array<{ d: Vec3; c: [number, number, number] }> = [
            { d: getOrientedAxisDir({ x: 1, y: 0, z: 0 }, gizmoRot), c: [1, 0.25, 0.25] },
            { d: getOrientedAxisDir({ x: 0, y: 1, z: 0 }, gizmoRot), c: [0.25, 0.95, 0.25] },
            { d: getOrientedAxisDir({ x: 0, y: 0, z: 1 }, gizmoRot), c: [0.3, 0.55, 1] },
          ];
          gl.disable(gl.DEPTH_TEST);
          gl.depthMask(false);
          gl.useProgram(lineProg);
          gl.uniformMatrix4fv(uLine.vp, false, lastVP);
          gl.uniformMatrix4fv(uLine.model, false, mat4Identity());
          gl.bindVertexArray(localCrossVao);
          gl.bindBuffer(gl.ARRAY_BUFFER, localCrossVbo);
          for (const ax of axes) {
            localCrossBuf[0] = corner.x;
            localCrossBuf[1] = corner.y;
            localCrossBuf[2] = corner.z;
            localCrossBuf[3] = corner.x + ax.d.x * tripLen;
            localCrossBuf[4] = corner.y + ax.d.y * tripLen;
            localCrossBuf[5] = corner.z + ax.d.z * tripLen;
            gl.uniform4f(uLine.color, ax.c[0], ax.c[1], ax.c[2], 0.85);
            gl.bufferSubData(gl.ARRAY_BUFFER, 0, localCrossBuf);
            gl.drawArrays(gl.LINES, 0, 2);
            draws++;
          }
        }

        // Radial tick marks around the active Rotate ring while dragging (24 ticks at 15 deg, longer at 90 deg)
        if ((tool === 3 || tool === 4) && activeDrag?.mode === 'rotate') {
          const baseRd = RING_DEFS[activeDrag.axisIdx];
          if (baseRd) {
            const rd = getOrientedRingDef(baseRd, gizmoRot);
            let ti = 0;
            const innerR = ringRad * 0.92;
            const stepRad = (Math.PI * 2) / 24;
            for (let i = 0; i < 24; i++) {
              const ang = i * stepRad;
              const ca = Math.cos(ang);
              const sa = Math.sin(ang);
              const outerR = i % 6 === 0 ? ringRad * 1.18 : ringRad * 1.07;
              const rx = rd.r.x * ca + rd.u.x * sa;
              const ry = rd.r.y * ca + rd.u.y * sa;
              const rz = rd.r.z * ca + rd.u.z * sa;
              rotateTicksBuf[ti++] = center.x + rx * innerR;
              rotateTicksBuf[ti++] = center.y + ry * innerR;
              rotateTicksBuf[ti++] = center.z + rz * innerR;
              rotateTicksBuf[ti++] = center.x + rx * outerR;
              rotateTicksBuf[ti++] = center.y + ry * outerR;
              rotateTicksBuf[ti++] = center.z + rz * outerR;
            }
            gl.disable(gl.DEPTH_TEST);
            gl.depthMask(false);
            gl.useProgram(lineProg);
            gl.uniformMatrix4fv(uLine.vp, false, lastVP);
            gl.uniformMatrix4fv(uLine.model, false, mat4Identity());
            gl.uniform4f(uLine.color, rd.color[0], rd.color[1], rd.color[2], 0.95);
            gl.bindVertexArray(rotateTicksVao);
            gl.bindBuffer(gl.ARRAY_BUFFER, rotateTicksVbo);
            gl.bufferSubData(gl.ARRAY_BUFFER, 0, rotateTicksBuf);
            gl.drawArrays(gl.LINES, 0, 48);
            draws++;
          }
        }

        // Real Studio 0.578 PivotRing (32x32 CSS px billboard at gizmo anchor, always on top)
        const pClipX = lastVP[0] * center.x + lastVP[4] * center.y + lastVP[8] * center.z + lastVP[12];
        const pClipY = lastVP[1] * center.x + lastVP[5] * center.y + lastVP[9] * center.z + lastVP[13];
        const pClipW = lastVP[3] * center.x + lastVP[7] * center.y + lastVP[11] * center.z + lastVP[15];
        if (pClipW > 0.05) {
          const pNdcX = pClipX / pClipW;
          const pNdcY = pClipY / pClipW;
          const halfNdcX = (PIVOT_QUAD_SIZE_PX * 0.5 * dprScale / Math.max(1, w)) * 2;
          const halfNdcY = (PIVOT_QUAD_SIZE_PX * 0.5 * dprScale / Math.max(1, h)) * 2;
          const x0 = pNdcX - halfNdcX;
          const x1 = pNdcX + halfNdcX;
          const y0 = pNdcY - halfNdcY;
          const y1 = pNdcY + halfNdcY;
          pivotVertsBuf[0] = x0; pivotVertsBuf[1] = y0; pivotVertsBuf[2] = 0; pivotVertsBuf[3] = 1;
          pivotVertsBuf[4] = x1; pivotVertsBuf[5] = y0; pivotVertsBuf[6] = 1; pivotVertsBuf[7] = 1;
          pivotVertsBuf[8] = x1; pivotVertsBuf[9] = y1; pivotVertsBuf[10] = 1; pivotVertsBuf[11] = 0;
          pivotVertsBuf[12] = x0; pivotVertsBuf[13] = y0; pivotVertsBuf[14] = 0; pivotVertsBuf[15] = 1;
          pivotVertsBuf[16] = x1; pivotVertsBuf[17] = y1; pivotVertsBuf[18] = 1; pivotVertsBuf[19] = 0;
          pivotVertsBuf[20] = x0; pivotVertsBuf[21] = y1; pivotVertsBuf[22] = 0; pivotVertsBuf[23] = 0;
          gl.disable(gl.DEPTH_TEST);
          gl.disable(gl.CULL_FACE);
          gl.depthMask(false);
          gl.useProgram(pivotProg);
          gl.activeTexture(gl.TEXTURE0);
          gl.bindTexture(gl.TEXTURE_2D, hoveredPivot ? pivotHoveredTex : pivotSelectedTex);
          gl.uniform1i(uPivot.tex, 0);
          if (hoveredPivot) {
            gl.uniform3f(uPivot.tint, 0.0, 0.635, 1.0);
          } else {
            gl.uniform3f(uPivot.tint, 1.0, 1.0, 1.0);
          }
          gl.bindVertexArray(pivotVao);
          gl.bindBuffer(gl.ARRAY_BUFFER, pivotVbo);
          gl.bufferSubData(gl.ARRAY_BUFFER, 0, pivotVertsBuf);
          gl.drawArrays(gl.TRIANGLES, 0, 6);
          gl.enable(gl.CULL_FACE);
          draws++;
        }

        gl.enable(gl.DEPTH_TEST);
        gl.depthMask(true);

      }
    }

    // 4. Luau-emitted HandleAdornment WebGL2 pass
    if (luauAdornments.length > 0) {
      const drawSingleAdornment = (ad: StudioLuauAdornment, alphaMul: number, forceNoDepth: boolean) => {
        const sx = ad.sx ?? 1;
        const sy = ad.sy ?? 1;
        const sz = ad.sz ?? 1;
        const rx = ad.rx ?? 0;
        const ry = ad.ry ?? 0;
        const rz = ad.rz ?? 0;
        const cr = ad.r ?? 0.0;
        const cg = ad.g ?? 0.635;
        const cb = ad.b ?? 1.0;
        const alpha = clamp((ad.alpha ?? 0.85) * alphaMul, 0, 1);
        if (alpha <= 0.005) return;

        if (forceNoDepth) {
          gl.disable(gl.DEPTH_TEST);
        } else {
          gl.enable(gl.DEPTH_TEST);
        }
        gl.depthMask(false);

        if (ad.kind === 'selection_box') {
          gl.useProgram(thickLineProg);
          gl.uniformMatrix4fv(uThick.vp, false, lastVP);
          gl.uniform2f(uThick.viewport, w, h);
          gl.uniform1f(uThick.thicknessPx, 2.2 * dprScale);
          gl.uniform4f(uThick.color, cr, cg, cb, alpha);
          const m = mat4FromTRSEuler(ad.x, ad.y, ad.z, rx, ry, rz, sx, sy, sz);
          gl.uniformMatrix4fv(uThick.model, false, m);
          gl.disable(gl.CULL_FACE);
          gl.bindVertexArray(thickWireVao);
          gl.drawArrays(gl.TRIANGLES, 0, thickWireCount);
          gl.enable(gl.CULL_FACE);
          draws++;
          return;
        }

        if (ad.kind === 'pivot_ring') {
          const clipX = lastVP[0] * ad.x + lastVP[4] * ad.y + lastVP[8] * ad.z + lastVP[12];
          const clipY = lastVP[1] * ad.x + lastVP[5] * ad.y + lastVP[9] * ad.z + lastVP[13];
          const clipW = lastVP[3] * ad.x + lastVP[7] * ad.y + lastVP[11] * ad.z + lastVP[15];
          if (clipW <= 0.05) return;
          const ndcX = clipX / clipW;
          const ndcY = clipY / clipW;
          const quadPx = ad.sx ? ad.sx : PIVOT_QUAD_SIZE_PX;
          const halfNdcX = (quadPx * 0.5 * dprScale / Math.max(1, w)) * 2;
          const halfNdcY = (quadPx * 0.5 * dprScale / Math.max(1, h)) * 2;
          const x0 = ndcX - halfNdcX;
          const x1 = ndcX + halfNdcX;
          const y0 = ndcY - halfNdcY;
          const y1 = ndcY + halfNdcY;
          pivotVertsBuf[0] = x0; pivotVertsBuf[1] = y0; pivotVertsBuf[2] = 0; pivotVertsBuf[3] = 1;
          pivotVertsBuf[4] = x1; pivotVertsBuf[5] = y0; pivotVertsBuf[6] = 1; pivotVertsBuf[7] = 1;
          pivotVertsBuf[8] = x1; pivotVertsBuf[9] = y1; pivotVertsBuf[10] = 1; pivotVertsBuf[11] = 0;
          pivotVertsBuf[12] = x0; pivotVertsBuf[13] = y0; pivotVertsBuf[14] = 0; pivotVertsBuf[15] = 1;
          pivotVertsBuf[16] = x1; pivotVertsBuf[17] = y1; pivotVertsBuf[18] = 1; pivotVertsBuf[19] = 0;
          pivotVertsBuf[20] = x0; pivotVertsBuf[21] = y1; pivotVertsBuf[22] = 0; pivotVertsBuf[23] = 0;
          gl.disable(gl.DEPTH_TEST);
          gl.disable(gl.CULL_FACE);
          gl.useProgram(pivotProg);
          gl.activeTexture(gl.TEXTURE0);
          gl.bindTexture(gl.TEXTURE_2D, pivotSelectedTex);
          gl.uniform1i(uPivot.tex, 0);
          gl.uniform3f(uPivot.tint, cr, cg, cb);
          gl.bindVertexArray(pivotVao);
          gl.bindBuffer(gl.ARRAY_BUFFER, pivotVbo);
          gl.bufferSubData(gl.ARRAY_BUFFER, 0, pivotVertsBuf);
          gl.drawArrays(gl.TRIANGLES, 0, 6);
          gl.enable(gl.CULL_FACE);
          draws++;
          return;
        }

        gl.useProgram(partProg);
        gl.uniformMatrix4fv(uPart.vp, false, lastVP);
        gl.uniform1i(uPart.topStuds, 0);
        gl.uniform1i(uPart.topDecal, 0);
        gl.uniform1i(uPart.useTex, 0);
        gl.uniform1i(uPart.unlit, 1);
        gl.uniform3f(uPart.color, cr, cg, cb);
        gl.uniform1f(uPart.alpha, alpha);

        let mesh = boxMesh;
        let model: Float32Array;
        if (ad.kind === 'cylinder' || ad.kind === 'cone') {
          mesh = ad.kind === 'cylinder' ? cylMesh : coneMesh;
          // cylMesh and coneMesh span y in [0, 1] with radius 1; center around (x, y, z).
          const off = rotateVecByEuler({ x: 0, y: -sy * 0.5, z: 0 }, rx, ry, rz);
          model = mat4FromTRSEuler(ad.x + off.x, ad.y + off.y, ad.z + off.z, rx, ry, rz, sx * 0.5, sy, sz * 0.5);
        } else if (ad.kind === 'sphere') {
          mesh = sphereMesh;
          model = mat4FromTRSEuler(ad.x, ad.y, ad.z, rx, ry, rz, sx, sy, sz);
        } else {
          mesh = boxMesh;
          model = mat4FromTRSEuler(ad.x, ad.y, ad.z, rx, ry, rz, sx, sy, sz);
        }
        gl.uniformMatrix4fv(uPart.model, false, model);
        gl.bindVertexArray(mesh.vao);
        gl.drawArrays(mesh.mode, 0, mesh.count);
        draws++;
      };

      for (const ad of luauAdornments) {
        if (ad.alwaysOnTop) {
          drawSingleAdornment(ad, 1.0, true);
        } else {
          // Dual-pass depth occlusion: solid-ish pass depth-tested, muted X-ray pass behind geometry.
          drawSingleAdornment(ad, 1.0, false);
          if (ad.kind !== 'pivot_ring') {
            drawSingleAdornment(ad, 0.28, true);
          }
        }
      }
      gl.enable(gl.DEPTH_TEST);
      gl.enable(gl.CULL_FACE);
      gl.depthMask(true);

    }

    // 5. Authentic 3D WebGL2 ViewSelector orientation cube (top-right corner)
    if (renderOpts.showViewSelector === false) {
      lastViewSelInvVP = null;
    } else {
      const scaleX = cachedCanvasWidth > 0 ? w / cachedCanvasWidth : dprScale;
      const scaleY = cachedCanvasHeight > 0 ? h / cachedCanvasHeight : dprScale;
      const vsSizePx = Math.max(24, Math.round(VIEW_SEL_SIZE_CSS * Math.min(scaleX, scaleY)));
      const vsPadXPx = Math.round(VIEW_SEL_PAD_CSS * scaleX);
      const vsPadYPx = Math.round(VIEW_SEL_PAD_CSS * scaleY);
      const vx = Math.max(0, w - vsPadXPx - vsSizePx);
      const vy = Math.max(0, h - vsPadYPx - vsSizePx);

      const vsEye = scale3(basis.forward, -3.35);
      const vsView = mat4LookAt(vsEye, { x: 0, y: 0, z: 0 }, basis.up);
      const vsProj = mat4Perspective(0.68, 1.0, 0.5, 10.0);
      const vsVP = mat4Multiply(vsProj, vsView);
      lastViewSelInvVP = mat4Invert(vsVP);

      gl.enable(gl.SCISSOR_TEST);
      gl.viewport(vx, vy, vsSizePx, vsSizePx);
      gl.scissor(vx, vy, vsSizePx, vsSizePx);
      gl.clear(gl.DEPTH_BUFFER_BIT);
      gl.enable(gl.DEPTH_TEST);
      gl.depthMask(true);

      gl.enable(gl.CULL_FACE);
      gl.cullFace(gl.BACK);

      const isDark = st.theme === 'dark';
      const faceTexSet = isDark ? viewSelFaceTexDark : viewSelFaceTexLight;
      const faceHoverTexSet = isDark ? viewSelFaceTexDarkHover : viewSelFaceTexLightHover;
      const hdp = hoveredViewTarget?.dirParts;
      gl.useProgram(partProg);
      gl.uniformMatrix4fv(uPart.vp, false, vsVP);
      gl.uniformMatrix4fv(uPart.model, false, mat4Identity());
      gl.uniform3f(uPart.camPos, vsEye.x, vsEye.y, vsEye.z);
      gl.uniform1f(uPart.alpha, 1.0);
      gl.uniform1i(uPart.topStuds, 0);
      gl.uniform1i(uPart.topDecal, 0);
      gl.uniform1i(uPart.useTex, 1);
      gl.uniform1i(uPart.unlit, 1);
      gl.activeTexture(gl.TEXTURE2);
      gl.uniform1i(uPart.meshTex, 2);
      for (let i = 0; i < VIEW_SEL_FACES.length; i++) {
        const f = VIEW_SEL_FACES[i];
        const hovered = Boolean(
          hdp &&
            ((f.face === 'right' && hdp[0] > 0) ||
              (f.face === 'left' && hdp[0] < 0) ||
              (f.face === 'top' && hdp[1] > 0) ||
              (f.face === 'bottom' && hdp[1] < 0) ||
              (f.face === 'front' && hdp[2] > 0) ||
              (f.face === 'back' && hdp[2] < 0)),
        );
        gl.bindTexture(gl.TEXTURE_2D, hovered ? faceHoverTexSet[i] : faceTexSet[i]);
        const m = viewSelMeshes[i];
        gl.bindVertexArray(m.vao);
        gl.drawArrays(m.mode, 0, m.count);
        draws++;
      }

      // Crisp border edges around cube
      gl.useProgram(lineProg);
      gl.uniformMatrix4fv(uLine.vp, false, vsVP);
      gl.uniformMatrix4fv(uLine.model, false, mat4Identity());
      if (isDark) {
        gl.uniform4f(uLine.color, 0.34, 0.36, 0.4, 1.0);
      } else {
        gl.uniform4f(uLine.color, 0.6, 0.6, 0.6, 1.0);
      }
      gl.bindVertexArray(wireBoxMesh.vao);
      gl.drawArrays(wireBoxMesh.mode, 0, wireBoxMesh.count);
      draws++;

      // X/Y/Z axis triad lines and arrowhead cones anchored at the (-0.52, -0.52, -0.52) corner
      const triadOrigin: Vec3 = { x: -0.52, y: -0.52, z: -0.52 };
      const triadLen = 0.58;
      const triadAxes: Array<{ dir: Vec3; up: Vec3; col: [number, number, number] }> = [
        { dir: { x: 1, y: 0, z: 0 }, up: { x: 0, y: 1, z: 0 }, col: [0.95, 0.22, 0.22] },
        { dir: { x: 0, y: 1, z: 0 }, up: { x: 0, y: 0, z: 1 }, col: [0.22, 0.85, 0.28] },
        { dir: { x: 0, y: 0, z: 1 }, up: { x: 0, y: 1, z: 0 }, col: [0.24, 0.5, 0.98] },
      ];
      gl.bindVertexArray(localCrossVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, localCrossVbo);
      for (const ax of triadAxes) {
        localCrossBuf[0] = triadOrigin.x;
        localCrossBuf[1] = triadOrigin.y;
        localCrossBuf[2] = triadOrigin.z;
        localCrossBuf[3] = triadOrigin.x + ax.dir.x * triadLen;
        localCrossBuf[4] = triadOrigin.y + ax.dir.y * triadLen;
        localCrossBuf[5] = triadOrigin.z + ax.dir.z * triadLen;
        gl.uniform4f(uLine.color, ax.col[0], ax.col[1], ax.col[2], 1.0);
        gl.bufferSubData(gl.ARRAY_BUFFER, 0, localCrossBuf);
        gl.drawArrays(gl.LINES, 0, 2);
        draws++;
      }
      gl.useProgram(partProg);
      gl.uniformMatrix4fv(uPart.vp, false, vsVP);
      gl.uniform1i(uPart.useTex, 0);
      gl.uniform1i(uPart.unlit, 1);
      gl.uniform1f(uPart.alpha, 1.0);
      gl.bindVertexArray(coneMesh.vao);
      for (const ax of triadAxes) {
        const right = norm3(cross3(ax.dir, ax.up));
        const fixedUp = cross3(right, ax.dir);
        const coneStart = add3(triadOrigin, scale3(ax.dir, triadLen));
        gl.uniformMatrix4fv(uPart.model, false, mat4FromBasis(coneStart, right, fixedUp, ax.dir, 0.06, 0.16));
        gl.uniform3f(uPart.color, ax.col[0], ax.col[1], ax.col[2]);
        gl.drawArrays(coneMesh.mode, 0, coneMesh.count);
        draws++;
      }

      gl.disable(gl.SCISSOR_TEST);
      gl.viewport(0, 0, w, h);
    }

    lastDrawCalls = draws;
    dirty = false;
  };
  repaint = () => {
    if (lastState) render(lastState, lastSelectedIds);
  };

  const focusSelection = (): boolean => {
    camAnim = null;
    if (!lastState || !lastState.parts) return false;
    const rawSel = getCurrentSelectedSnapshot();
    if (rawSel.size === 0) return false;
    const sel = getExpandedSelectedParts(lastState, rawSel, true);
    if (sel.length === 0) return false;
    const gb = computeCombinedWorldBounds(
      sel.map((p) => ({
        x: p.x,
        y: p.y,
        z: p.z,
        sx: p.sx,
        sy: p.sy,
        sz: p.sz,
        rotation: partRotations.get(p.id),
      })),
    );
    if (!gb) return false;
    const radius = Math.max(2, Math.hypot(gb.size.x, gb.size.y, gb.size.z) * 0.5);
    const dist = Math.max(6, radius * 2.4);
    const b = getBasis();
    cam.x = gb.center.x - b.forward.x * dist;
    cam.y = gb.center.y - b.forward.y * dist;
    cam.z = gb.center.z - b.forward.z * dist;
    markDirty();
    return true;
  };

  const focusScene = (): boolean => {
    camAnim = null;
    if (!lastState || !lastState.parts) return false;
    const targets: GlStudioPart[] = [];
    for (const p of lastState.parts) {
      if (!RENDERABLE_CLASSES.has(p.className) || isBaseplatePart(p)) continue;
      if ((p.transparency || 0) >= 0.99) continue;
      if (!isDescendantOfWorkspace(lastState, p.id)) continue;
      targets.push(p);
    }
    if (targets.length === 0) {
      Object.assign(cam, DEFAULT_CAM);
      markDirty();
      return false;
    }
    const gb = computeCombinedWorldBounds(
      targets.map((p) => ({
        x: p.x,
        y: p.y,
        z: p.z,
        sx: p.sx,
        sy: p.sy,
        sz: p.sz,
        rotation: partRotations.get(p.id),
      })),
    );
    if (!gb) return false;
    const radius = Math.max(2, Math.hypot(gb.size.x, gb.size.y, gb.size.z) * 0.5);
    const dist = Math.max(8, radius * 2.4);
    const b = getBasis();
    cam.x = gb.center.x - b.forward.x * dist;
    cam.y = gb.center.y - b.forward.y * dist;
    cam.z = gb.center.z - b.forward.z * dist;
    markDirty();
    return true;
  };

  const isAnimating = (): boolean =>
    dirty ||
    camAnim !== null ||
    viewSelectorDrag !== null ||
    heldNavKeys.size > 0 ||
    orbitDragging ||
    activeDrag !== null ||
    (dragSelect.active && dragSelect.dragging) ||
    meshInflight.size > 0 ||
    texInflight.size > 0 ||
    decalTexInflight.size > 0 ||
    skyInflight > 0 ||
    pivotInflight > 0 ||
    matArrayInflight > 0 ||
    Boolean(terrainEngine && terrainEngine.seaLevel !== null);

  return {
    render,
    pickPartsInScreenRect,
    orbit: (dyaw: number, dpitch: number) => {
      camAnim = null;
      // studio-native-input passes dyaw = -dx * 0.008; scaling by ORBIT_YAW_SCALE / ORBIT_PITCH_SCALE
      // matches Studio 0.578 default orbit speed (0.004 rad/px yaw, 0.0032 rad/px pitch).
      cam.yaw -= dyaw * ORBIT_YAW_SCALE;
      cam.pitch = clamp(cam.pitch - dpitch * ORBIT_PITCH_SCALE, -ORBIT_PITCH_LIMIT, ORBIT_PITCH_LIMIT);
      markDirty();
    },
    move: (fwd: number, right: number, up: number) => {
      camAnim = null;
      const b = getBasis();
      const panScale = clamp(getFocusDistance() / PAN_DIST_DIVISOR, PAN_SCALE_MIN, PAN_SCALE_MAX);
      cam.x += b.forward.x * fwd + (b.right.x * right + b.up.x * up) * panScale;
      cam.y += b.forward.y * fwd + (b.right.y * right + b.up.y * up) * panScale;
      cam.z += b.forward.z * fwd + (b.right.z * right + b.up.z * up) * panScale;
      markDirty();
    },
    zoom: (delta: number) => {
      camAnim = null;
      const b = getBasis();
      const step = -delta * clamp(getFocusDistance() * ZOOM_DIST_FACTOR, ZOOM_STEP_MIN, ZOOM_STEP_MAX);
      cam.x += b.forward.x * step;
      cam.y += b.forward.y * step;
      cam.z += b.forward.z * step;
      markDirty();
    },
    focusPart: (p: GlStudioPart | null) => {
      camAnim = null;
      if (!p) {
        Object.assign(cam, DEFAULT_CAM);
        markDirty();
        return;
      }
      const dist = Math.max(10, Math.hypot(p.sx, p.sy, p.sz) * 1.45);
      const b = getBasis();
      cam.x = p.x - b.forward.x * dist;
      cam.y = p.y - b.forward.y * dist;
      cam.z = p.z - b.forward.z * dist;
      markDirty();
    },
    focusSelection: () => {
      camAnim = null;
      return focusSelection();
    },
    focusScene,
    resetCamera: () => {
      camAnim = null;
      Object.assign(cam, DEFAULT_CAM);
      markDirty();
    },
    isAnimating,
    markDirty,
    raycastGround: (clientX: number, clientY: number) => {
      const h = raycastSurfaceImpl(clientX, clientY);
      return { x: h.x, y: h.y, z: h.z };
    },
    raycastSurface: raycastSurfaceImpl,
    getCameraState: () => ({ ...cam }),
    setCameraState: (partial: Partial<GlCameraState>) => {
      camAnim = null;
      if (partial.x !== undefined && Number.isFinite(partial.x)) cam.x = partial.x;
      if (partial.y !== undefined && Number.isFinite(partial.y)) cam.y = partial.y;
      if (partial.z !== undefined && Number.isFinite(partial.z)) cam.z = partial.z;
      if (partial.yaw !== undefined && Number.isFinite(partial.yaw)) cam.yaw = partial.yaw;
      if (partial.pitch !== undefined && Number.isFinite(partial.pitch)) {
        cam.pitch = clamp(partial.pitch, -ORBIT_PITCH_LIMIT, ORBIT_PITCH_LIMIT);
      }
      markDirty();
      repaint?.();
    },
    getStats: () => ({ backend: 'webgl2', drawCalls: lastDrawCalls, partCount: lastState?.parts?.length ?? 0 }),
    setPartMesh,
    clearPartMeshes,
    setCustomPartGeometry,
    setTerrainEngine,
    setTerrainBrush,
    setSkyboxFaces,
    setPartDecal,
    setPartDecals,
    removePartDecal,
    setHoveredFace,
    setLuauAdornments,
    setSceneLights: (lights: StudioSceneLight[]) => {
      sceneLights = Array.isArray(lights) ? [...lights] : [];
      markDirty();
      repaint?.();
    },
    setConstraintLinks: (links: StudioConstraintLink[]) => {
      constraintLinks = Array.isArray(links) ? [...links] : [];
      markDirty();
      repaint?.();
    },
    setPartPivotOffset: (partId: number, offset: { x: number; y: number; z: number } | null) => {
      if (!offset) {
        partPivotOffsets.delete(partId);
      } else {
        partPivotOffsets.set(partId, { x: offset.x, y: offset.y, z: offset.z });
      }
      markDirty();
      repaint?.();
    },
    getPartPivotOffset: (partId: number) => {
      const o = partPivotOffsets.get(partId);
      return o ? { x: o.x, y: o.y, z: o.z } : null;
    },
    setLightingOverrides: (overrides: StudioLightingOverrides | null) => {
      manualLightingOverrides = overrides;
      shadowDirty = true;
      markDirty();
      repaint?.();
    },
    getLightingState: () => lastLightingFx,
    hitTestViewSelector,
    snapCameraToFace,
    toggleLocalSpace: () => {
      const next = !renderOpts.localSpace;
      renderOpts.localSpace = next;
      callbacks.onLocalSpaceChange?.(next);
      markDirty();
      repaint?.();
      return next;
    },
    setRenderOptions: (partial: Partial<ViewportRenderOptions>) => {
      const prevLocalSpace = renderOpts.localSpace;
      Object.assign(renderOpts, partial);
      if (partial.lockedPartIds !== undefined) {
        renderOpts.lockedPartIds = new Set(partial.lockedPartIds);
      }
      if (partial.pivotEditMode === false) {
        hoveredPivot = false;
      }
      if (partial.lockModeActive === true) {
        hoveredGizmoIdx = -1;
        hoveredGizmoTool = -1;
        hoveredPivot = false;
      }
      if (partial.localSpace !== undefined && renderOpts.localSpace !== prevLocalSpace) {
        callbacks.onLocalSpaceChange?.(renderOpts.localSpace);
      }
      markDirty();
      repaint?.();
    },
    getRenderOptions: () => ({
      ...renderOpts,
      lockedPartIds: new Set(renderOpts.lockedPartIds),
    }),
    captureScreenshot: () => {
      if (lastState) render(lastState, lastSelectedIds);
      try {
        return canvas.toDataURL('image/png');
      } catch {
        return null;
      }
    },
    destroy: () => {
      if (destroyed) return;
      destroyed = true;
      assetFetchQueue.length = 0;
      if (lastCanvasFilter !== 'none') {
        lastCanvasFilter = 'none';
        canvas.style.filter = '';
      }
      themeObserver?.disconnect();
      themeObserver = null;
      resizeObserver?.disconnect();
      resizeObserver = null;
      window.removeEventListener('resize', onWindowResize);
      dragSelect = endDragSelect(dragSelect);
      heldNavKeys.clear();
      canvas.removeEventListener('pointerdown', onPointerDown);
      canvas.removeEventListener('lostpointercapture', onLostPointerCapture);
      window.removeEventListener('pointermove', onPointerMove);
      window.removeEventListener('pointerup', onPointerUp);
      window.removeEventListener('pointercancel', abortActiveDrags);
      window.removeEventListener('blur', abortActiveDrags);
      window.removeEventListener('pagehide', abortActiveDrags);
      document.removeEventListener('visibilitychange', onVisibilityChange);
      window.removeEventListener('keydown', onKeyDown);
      window.removeEventListener('keyup', onKeyUp);
      canvas.removeEventListener('click', onClick);
      canvas.removeEventListener('contextmenu', onContextMenu);
      canvas.removeEventListener('webglcontextlost', onContextLost);
      canvas.removeEventListener('webglcontextrestored', onContextRestored);
      gl.deleteBuffer(thickWireVbo);
      gl.deleteVertexArray(thickWireVao);
      gl.deleteProgram(thickLineProg);
      gl.deleteBuffer(overlayVbo);
      gl.deleteVertexArray(overlayVao);
      gl.deleteProgram(overlayProg);
      gl.deleteBuffer(pivotVbo);
      gl.deleteVertexArray(pivotVao);
      gl.deleteTexture(pivotSelectedTex);
      gl.deleteTexture(pivotHoveredTex);
      gl.deleteProgram(pivotProg);
      gl.deleteBuffer(rotateTicksVbo);
      gl.deleteVertexArray(rotateTicksVao);
      gl.deleteBuffer(localCrossVbo);
      gl.deleteVertexArray(localCrossVao);
      for (const m of viewSelMeshes) {
        if (m.vbo) gl.deleteBuffer(m.vbo);
        gl.deleteVertexArray(m.vao);
      }
      const staticMeshes = [
        boxMesh, wedgeMesh, cornerWedgeMesh, sphereMesh, capsuleMesh, partCylMesh,
        cylMesh, coneMesh, torusMesh, wireBoxMesh, wireBoxTriMesh,
      ];
      for (const m of staticMeshes) {
        if (m.vbo) gl.deleteBuffer(m.vbo);
        gl.deleteVertexArray(m.vao);
      }
      gl.deleteVertexArray(skyVao);
      gl.deleteTexture(skyTex);
      gl.deleteTexture(studTex);
      gl.deleteTexture(decalTex);
      gl.deleteProgram(skyProg);
      gl.deleteProgram(partProg);
      gl.deleteProgram(lineProg);
      for (const t of viewSelFaceTexLight) gl.deleteTexture(t);
      for (const t of viewSelFaceTexLightHover) gl.deleteTexture(t);
      for (const t of viewSelFaceTexDark) gl.deleteTexture(t);
      for (const t of viewSelFaceTexDarkHover) gl.deleteTexture(t);
      gl.deleteBuffer(gridVbo);
      gl.deleteVertexArray(gridVao);
      gl.deleteBuffer(weldVbo);
      gl.deleteVertexArray(weldVao);
      gl.deleteBuffer(terrainPosVbo);
      gl.deleteBuffer(terrainNormVbo);
      gl.deleteBuffer(terrainColorVbo);
      gl.deleteVertexArray(terrainVao);
      gl.deleteBuffer(terrainBrushVbo);
      gl.deleteVertexArray(terrainBrushVao);
      gl.deleteProgram(terrainProg);
      if (shadowFbo) gl.deleteFramebuffer(shadowFbo);
      if (shadowTex) gl.deleteTexture(shadowTex);
      gl.deleteTexture(matArrayTex);
      gl.deleteProgram(shadowProg);
      gl.deleteBuffer(waterVbo);
      gl.deleteVertexArray(waterVao);
      gl.deleteTexture(terrainHeightTex);
      gl.deleteProgram(waterProg);
      gl.deleteBuffer(decalQuadVbo);
      gl.deleteVertexArray(decalQuadVao);
      gl.deleteBuffer(decalBorderVbo);
      gl.deleteVertexArray(decalBorderVao);
      gl.deleteProgram(decalProg);
      for (const tex of decalTexCache.values()) gl.deleteTexture(tex);
      decalTexCache.clear();
      for (const tex of texCache.values()) gl.deleteTexture(tex);
      texCache.clear();
      for (const m of meshCache.values()) {
        if (m.buf.vbo) gl.deleteBuffer(m.buf.vbo);
        gl.deleteVertexArray(m.buf.vao);
      }
      meshCache.clear();
      assetFailUntil.clear();
      partDecals.clear();
      partPivotOffsets.clear();
      sceneLights = [];
      constraintLinks = [];
      imageBufCache.clear();
      for (const buf of customPartBuffers.values()) {
        gl.deleteBuffer(buf.vbo);
        gl.deleteVertexArray(buf.vao);
      }
      customPartBuffers.clear();
    },
  };
}
