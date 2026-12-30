/**
 * Modern Studio EditableMesh and EditableImage runtime API.
 * Mirrors the Roblox Full-API-Dump surface for AssetService:CreateEditableMesh()
 * and AssetService:CreateEditableImage() with packed WebGL2 buffer generation
 * and dirty-tracked incremental upload support.
 */

export type Vec2 = [number, number];
export type Vec3 = [number, number, number];
export type RgbaTuple = [number, number, number, number];

export type Vec2Input = Vec2 | { x: number; y: number };
export type Vec3Input = Vec3 | { x: number; y: number; z: number };
export type RgbaInput =
  | RgbaTuple
  | [number, number, number]
  | { r: number; g: number; b: number; a?: number };

/** Matches Enum.ImageCombineType from Full-API-Dump.json. */
export const ImageCombineType = {
  BlendSourceOver: 1,
  Overwrite: 2,
  Add: 3,
  Multiply: 4,
  AlphaBlend: 5,
  NormalMapBlend: 6,
  Subtract: 7,
  Darken: 8,
  Lighten: 9,
  Screen: 10,
  Overlay: 11,
  SoftLight: 12,
  HardLight: 13,
  Difference: 14,
} as const;

export type ImageCombineTypeValue =
  | (typeof ImageCombineType)[keyof typeof ImageCombineType]
  | keyof typeof ImageCombineType;

/** Matches Enum.ImageAlphaType from Full-API-Dump.json. */
export const ImageAlphaType = {
  Default: 1,
  LockCanvasAlpha: 2,
  LockCanvasColor: 3,
} as const;

export type ImageAlphaTypeValue =
  | (typeof ImageAlphaType)[keyof typeof ImageAlphaType]
  | keyof typeof ImageAlphaType;

/** Matches Enum.ResamplerMode from Full-API-Dump.json. */
export const ResamplerMode = {
  Default: 0,
  Pixelated: 1,
} as const;

export type ResamplerModeValue =
  | (typeof ResamplerMode)[keyof typeof ResamplerMode]
  | keyof typeof ResamplerMode;

/** Matches Enum.MeshAttribute from Full-API-Dump.json. */
export const MeshAttribute = {
  Vertex: 0,
  Normal: 1,
  Color: 2,
  UV: 3,
  Face: 4,
} as const;

export type MeshAttributeValue =
  | (typeof MeshAttribute)[keyof typeof MeshAttribute]
  | keyof typeof MeshAttribute;

/** 12-component CFrame: [px, py, pz, r00, r01, r02, r10, r11, r12, r20, r21, r22]. */
export type CFrameTuple = [
  number,
  number,
  number,
  number,
  number,
  number,
  number,
  number,
  number,
  number,
  number,
  number,
];

export interface EditableMeshBone {
  id: number;
  name: string;
  parent: number;
  cframe: CFrameTuple;
  isVirtual: boolean;
}

export interface EditableImageDirtyRect {
  x: number;
  y: number;
  width: number;
  height: number;
}

export interface EditableMeshFacsPose {
  boneIds: number[];
  cframes: CFrameTuple[];
}

export interface EditableImageProjection {
  /** Orthographic projection center in mesh-local space. */
  origin?: Vec3Input;
  /** Projection plane right axis (default [1, 0, 0]). */
  right?: Vec3Input;
  /** Projection plane up axis (default [0, 1, 0]). */
  up?: Vec3Input;
  /** Projection plane width/height in mesh units (default [1, 1]). */
  size?: Vec2Input;
  /** Optional source EditableImage to project onto this UV texture. */
  sourceImage?: EditableImage;
  /** Optional solid color when no sourceImage is provided. */
  color?: RgbaInput;
}

/** Default soft memory budget (128 MiB) matching Roblox Studio editable-asset limits. */
export const DEFAULT_EDITABLE_ASSET_MEMORY_BUDGET_BYTES = 128 * 1024 * 1024;

/** Studio 0.751 EditableImage maximum width/height in pixels. */
export const MAX_EDITABLE_IMAGE_SIZE = 1024;

/** Studio 0.751 EditableMesh topology limits. */
export const MAX_EDITABLE_MESH_VERTICES = 60_000;
export const MAX_EDITABLE_MESH_FACES = 60_000;

export interface EditableMeshBounds {
  min: Vec3;
  max: Vec3;
  center: Vec3;
  size: Vec3;
}

export interface EditableMeshGlBuffers {
  positions: Float32Array;
  normals: Float32Array;
  uvs: Float32Array;
  colors: Float32Array;
  indices: Uint32Array;
  vertexCount: number;
  triangleCount: number;
  /** Optional packed 4-bone joint indices per packed vertex (present when mesh has bones). */
  boneIndices?: Uint16Array;
  /** Optional packed 4-bone normalized weights per packed vertex (present when mesh has bones). */
  boneWeights?: Float32Array;
  /** Optional packed Lengyel UV tangents [tx, ty, tz, handedness] when requested. */
  tangents?: Float32Array;
}

export interface EditableMeshOptions {
  fixedSize?: boolean;
  FixedSize?: boolean;
  label?: string;
}

export interface EditableImageOptions {
  size?: Vec2Input;
  Size?: Vec2Input;
  width?: number;
  height?: number;
  fillRgba?: RgbaInput;
  label?: string;
}

export interface EditableMeshFace {
  id: number;
  vertices: number[];
  normals: number[];
  uvs: number[];
  colors: number[];
}

export type EditableMeshTriangle = EditableMeshFace;

export interface EditableMeshSurfaceHit {
  faceId: number;
  point: Vec3;
  barycentric: Vec3;
}

export interface EditableMeshRaycastHit extends EditableMeshSurfaceHit {
  distance: number;
}

export interface EditableAssetRegistryStats {
  meshCount: number;
  imageCount: number;
  dirtyMeshCount: number;
  dirtyImageCount: number;
  totalMemoryBytes: number;
}

function toVec2(v: Vec2Input): Vec2 {
  if (Array.isArray(v)) {
    return [v[0], v[1]];
  }
  return [v.x, v.y];
}

function toVec3(v: Vec3Input): Vec3 {
  if (Array.isArray(v)) {
    return [v[0], v[1], v[2]];
  }
  return [v.x, v.y, v.z];
}

function normalizeVec3(v: Vec3): Vec3 {
  const len = Math.hypot(v[0], v[1], v[2]);
  if (len <= 1e-8) {
    return [0, 1, 0];
  }
  const inv = 1 / len;
  return [v[0] * inv, v[1] * inv, v[2] * inv];
}

function clampByte(v: number): number {
  if (!Number.isFinite(v)) return 0;
  if (v <= 0) return 0;
  if (v >= 255) return 255;
  return Math.round(v);
}

function clampUnit(v: number): number {
  if (!Number.isFinite(v)) return 0;
  if (v <= 0) return 0;
  if (v >= 1) return 1;
  return v;
}

/**
 * Convert an RGBA input into 0..255 integer channels.
 * If all provided channels are in [0, 1] and the input is an object (Color3 style)
 * without explicit 0..255 values, callers passing floats <= 1 still work when
 * they explicitly pass normalized values to EditableMesh.addColor.
 * For EditableImage, channels are treated as 0..255 bytes directly.
 */
function toRgbaBytes(input: RgbaInput | undefined, defaultAlpha = 255): RgbaTuple {
  if (!input) {
    return [0, 0, 0, 0];
  }
  if (Array.isArray(input)) {
    return [
      clampByte(input[0]),
      clampByte(input[1]),
      clampByte(input[2]),
      input.length >= 4 && input[3] !== undefined ? clampByte(input[3]) : defaultAlpha,
    ];
  }
  return [
    clampByte(input.r),
    clampByte(input.g),
    clampByte(input.b),
    input.a !== undefined ? clampByte(input.a) : defaultAlpha,
  ];
}

const SRGB_TO_LINEAR_LUT = (() => {
  const lut = new Float32Array(256);
  for (let i = 0; i < 256; i += 1) {
    const c = i / 255;
    lut[i] = c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4);
  }
  return lut;
})();

/** Convert an 8-bit sRGB channel (0..255) to linear light [0..1] via precomputed LUT. */
export function srgbByteToLinear(byte: number): number {
  return SRGB_TO_LINEAR_LUT[clampByte(byte)];
}

/** Convert a linear light value [0..1] to an 8-bit sRGB channel (0..255). */
export function linearToSrgbByte(linear: number): number {
  const c = clampUnit(linear);
  const s = c <= 0.0031308 ? c * 12.92 : 1.055 * Math.pow(c, 1 / 2.4) - 0.055;
  return clampByte(s * 255);
}

function resolveCombineType(mode: ImageCombineTypeValue | undefined): number {
  if (mode === undefined) return ImageCombineType.BlendSourceOver;
  if (typeof mode === "number") return mode;
  return ImageCombineType[mode] ?? ImageCombineType.BlendSourceOver;
}

function resolveAlphaType(alphaType: ImageAlphaTypeValue | undefined): number {
  if (alphaType === undefined) return ImageAlphaType.Default;
  if (typeof alphaType === "number") return alphaType;
  return ImageAlphaType[alphaType] ?? ImageAlphaType.Default;
}

function resolveResamplerMode(mode: ResamplerModeValue | undefined): number {
  if (mode === undefined) return ResamplerMode.Default;
  if (typeof mode === "number") return mode;
  return ResamplerMode[mode] ?? ResamplerMode.Default;
}

function resolveMeshAttribute(attr: MeshAttributeValue): number {
  if (typeof attr === "number") return attr;
  const v = MeshAttribute[attr];
  if (v === undefined) {
    throw new Error(`Unknown MeshAttribute: ${String(attr)}`);
  }
  return v;
}

function identityCFrame(): CFrameTuple {
  return [0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1];
}

function normalizeCFrame(input: readonly number[]): CFrameTuple {
  if (input.length !== 12) {
    throw new RangeError(`CFrame must have 12 numeric components, got ${input.length}`);
  }
  const out = new Array<number>(12);
  for (let i = 0; i < 12; i += 1) {
    if (!Number.isFinite(input[i])) {
      throw new RangeError(`CFrame component ${i} must be finite, got ${input[i]}`);
    }
    out[i] = input[i];
  }
  return out as CFrameTuple;
}

function toRobloxColorAlphaBytes(color: RgbaInput, transparency = 0): RgbaTuple {
  const alpha = clampByte((1 - clampUnit(transparency)) * 255);
  if (Array.isArray(color)) {
    const isUnit =
      color[0] >= 0 &&
      color[0] <= 1 &&
      color[1] >= 0 &&
      color[1] <= 1 &&
      color[2] >= 0 &&
      color[2] <= 1;
    const scale = isUnit ? 255 : 1;
    return [
      clampByte(color[0] * scale),
      clampByte(color[1] * scale),
      clampByte(color[2] * scale),
      alpha,
    ];
  }
  const isUnit =
    color.r >= 0 &&
    color.r <= 1 &&
    color.g >= 0 &&
    color.g <= 1 &&
    color.b >= 0 &&
    color.b <= 1;
  const scale = isUnit ? 255 : 1;
  return [
    clampByte(color.r * scale),
    clampByte(color.g * scale),
    clampByte(color.b * scale),
    alpha,
  ];
}

function encodeUndirectedEdge(a: number, b: number): number {
  const lo = a < b ? a : b;
  const hi = a < b ? b : a;
  return lo * 4294967296 + hi;
}

function isVec2Input(v: unknown): v is Vec2Input {
  if (Array.isArray(v)) return v.length >= 2 && typeof v[0] === "number" && typeof v[1] === "number";
  return (
    typeof v === "object" &&
    v !== null &&
    typeof (v as { x?: unknown }).x === "number" &&
    typeof (v as { y?: unknown }).y === "number"
  );
}

function validateImageDimension(value: number, name: string): number {
  if (!Number.isFinite(value)) {
    throw new RangeError(`EditableImage ${name} must be a finite number, got ${value}`);
  }
  const n = Math.floor(value);
  if (n < 1 || n > MAX_EDITABLE_IMAGE_SIZE) {
    throw new RangeError(
      `EditableImage ${name} must be in [1, ${MAX_EDITABLE_IMAGE_SIZE}], got ${value}`,
    );
  }
  return n;
}

function blendNormalMapRNM(
  dr: number,
  dg: number,
  db: number,
  sr: number,
  sg: number,
  sb: number,
): Vec3 {
  const tx = dr * 2 - 1;
  const ty = dg * 2 - 1;
  const tz = db * 2; // d.z + 1, where d.z = db * 2 - 1
  const ux = -(sr * 2 - 1);
  const uy = -(sg * 2 - 1);
  const uz = sb * 2 - 1;

  if (tz <= 1e-6) {
    return [sr, sg, sb];
  }
  const dot = tx * ux + ty * uy + tz * uz;
  const invTz = 1 / tz;
  const rx = tx * dot * invTz - ux;
  const ry = ty * dot * invTz - uy;
  const rz = tz * dot * invTz - uz;
  const len = Math.hypot(rx, ry, rz);
  if (len <= 1e-8) {
    return [sr, sg, sb];
  }
  const invLen = 1 / len;
  return [
    clampUnit(rx * invLen * 0.5 + 0.5),
    clampUnit(ry * invLen * 0.5 + 0.5),
    clampUnit(rz * invLen * 0.5 + 0.5),
  ];
}

function clipLineSegment(
  x0: number,
  y0: number,
  x1: number,
  y1: number,
  minX: number,
  minY: number,
  maxX: number,
  maxY: number,
): [number, number, number, number] | null {
  // Liang-Barsky parametric clipping.
  const dx = x1 - x0;
  const dy = y1 - y0;
  let t0 = 0;
  let t1 = 1;
  const p = [-dx, dx, -dy, dy];
  const q = [x0 - minX, maxX - x0, y0 - minY, maxY - y0];
  for (let i = 0; i < 4; i += 1) {
    if (p[i] === 0) {
      if (q[i] < 0) return null;
    } else {
      const r = q[i] / p[i];
      if (p[i] < 0) {
        if (r > t1) return null;
        if (r > t0) t0 = r;
      } else {
        if (r < t0) return null;
        if (r < t1) t1 = r;
      }
    }
  }
  return [x0 + t0 * dx, y0 + t0 * dy, x0 + t1 * dx, y0 + t1 * dy];
}

function blendChannel(mode: number, dst: number, src: number): number {
  switch (mode) {
    case ImageCombineType.Add:
      return Math.min(1, dst + src);
    case ImageCombineType.Subtract:
      return Math.max(0, dst - src);
    case ImageCombineType.Multiply:
      return dst * src;
    case ImageCombineType.Darken:
      return Math.min(dst, src);
    case ImageCombineType.Lighten:
      return Math.max(dst, src);
    case ImageCombineType.Screen:
      return 1 - (1 - dst) * (1 - src);
    case ImageCombineType.Overlay:
      return dst < 0.5 ? 2 * dst * src : 1 - 2 * (1 - dst) * (1 - src);
    case ImageCombineType.HardLight:
      return src < 0.5 ? 2 * dst * src : 1 - 2 * (1 - dst) * (1 - src);
    case ImageCombineType.SoftLight:
      return (1 - 2 * src) * dst * dst + 2 * src * dst;
    case ImageCombineType.Difference:
      return Math.abs(dst - src);
    default:
      return src;
  }
}

function compositePixel(
  buf: Uint8ClampedArray,
  idx: number,
  sr: number,
  sg: number,
  sb: number,
  sa: number,
  mode: number,
  alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
): void {
  const resolvedAlpha = resolveAlphaType(alphaType);
  if (mode === ImageCombineType.Overwrite) {
    if (resolvedAlpha === ImageAlphaType.LockCanvasAlpha) {
      buf[idx] = sr;
      buf[idx + 1] = sg;
      buf[idx + 2] = sb;
    } else if (resolvedAlpha === ImageAlphaType.LockCanvasColor) {
      buf[idx + 3] = sa;
    } else {
      buf[idx] = sr;
      buf[idx + 1] = sg;
      buf[idx + 2] = sb;
      buf[idx + 3] = sa;
    }
    return;
  }

  const sAlpha = sa / 255;
  if (sAlpha <= 0) {
    return;
  }

  const dr = buf[idx] / 255;
  const dg = buf[idx + 1] / 255;
  const db = buf[idx + 2] / 255;
  const dAlpha = buf[idx + 3] / 255;

  const srN = sr / 255;
  const sgN = sg / 255;
  const sbN = sb / 255;

  const outA = sAlpha + dAlpha * (1 - sAlpha);
  let outR = dr;
  let outG = dg;
  let outB = db;

  if (mode === ImageCombineType.AlphaBlend) {
    // Straight-alpha linear interpolation of RGB by source alpha.
    outR = srN * sAlpha + dr * (1 - sAlpha);
    outG = sgN * sAlpha + dg * (1 - sAlpha);
    outB = sbN * sAlpha + db * (1 - sAlpha);
  } else if (outA > 1e-6) {
    let csR = srN;
    let csG = sgN;
    let csB = sbN;

    if (mode === ImageCombineType.NormalMapBlend) {
      if (dAlpha > 1e-6) {
        const [nr, ng, nb] = blendNormalMapRNM(dr, dg, db, srN, sgN, sbN);
        csR = (1 - dAlpha) * srN + dAlpha * nr;
        csG = (1 - dAlpha) * sgN + dAlpha * ng;
        csB = (1 - dAlpha) * sbN + dAlpha * nb;
      }
    } else if (mode !== ImageCombineType.BlendSourceOver) {
      // W3C separable blend compositing: Cs_blended = (1 - dA) * Cs + dA * B(Cd, Cs).
      const br = blendChannel(mode, dr, srN);
      const bg = blendChannel(mode, dg, sgN);
      const bb = blendChannel(mode, db, sbN);
      csR = (1 - dAlpha) * srN + dAlpha * br;
      csG = (1 - dAlpha) * sgN + dAlpha * bg;
      csB = (1 - dAlpha) * sbN + dAlpha * bb;
    }

    const invOutA = 1 / outA;
    const dstWeight = dAlpha * (1 - sAlpha);
    outR = (csR * sAlpha + dr * dstWeight) * invOutA;
    outG = (csG * sAlpha + dg * dstWeight) * invOutA;
    outB = (csB * sAlpha + db * dstWeight) * invOutA;
  }

  if (resolvedAlpha !== ImageAlphaType.LockCanvasColor) {
    buf[idx] = clampByte(outR * 255);
    buf[idx + 1] = clampByte(outG * 255);
    buf[idx + 2] = clampByte(outB * 255);
  }
  if (resolvedAlpha !== ImageAlphaType.LockCanvasAlpha) {
    buf[idx + 3] = clampByte(outA * 255);
  }
}

function assertFiniteVec3(v: Vec3, label: string): Vec3 {
  if (!Number.isFinite(v[0]) || !Number.isFinite(v[1]) || !Number.isFinite(v[2])) {
    throw new RangeError(`${label} must have finite coordinates, got (${v[0]}, ${v[1]}, ${v[2]})`);
  }
  return v;
}

function assertFiniteVec2(v: Vec2, label: string): Vec2 {
  if (!Number.isFinite(v[0]) || !Number.isFinite(v[1])) {
    throw new RangeError(`${label} must have finite coordinates, got (${v[0]}, ${v[1]})`);
  }
  return v;
}

/**
 * Real-Time Collision Detection (Christer Ericson) closest point on triangle ABC to point P.
 * Returns { point, barycentric, distSq }.
 */
function closestPointOnTriangle(
  p: Vec3,
  a: Vec3,
  b: Vec3,
  c: Vec3,
): { point: Vec3; barycentric: Vec3; distSq: number } {
  const abx = b[0] - a[0];
  const aby = b[1] - a[1];
  const abz = b[2] - a[2];
  const acx = c[0] - a[0];
  const acy = c[1] - a[1];
  const acz = c[2] - a[2];
  const apx = p[0] - a[0];
  const apy = p[1] - a[1];
  const apz = p[2] - a[2];

  const d1 = abx * apx + aby * apy + abz * apz;
  const d2 = acx * apx + acy * apy + acz * apz;
  if (d1 <= 0 && d2 <= 0) {
    const dx = p[0] - a[0];
    const dy = p[1] - a[1];
    const dz = p[2] - a[2];
    return { point: [a[0], a[1], a[2]], barycentric: [1, 0, 0], distSq: dx * dx + dy * dy + dz * dz };
  }

  const bpx = p[0] - b[0];
  const bpy = p[1] - b[1];
  const bpz = p[2] - b[2];
  const d3 = abx * bpx + aby * bpy + abz * bpz;
  const d4 = acx * bpx + acy * bpy + acz * bpz;
  if (d3 >= 0 && d4 <= d3) {
    const dx = p[0] - b[0];
    const dy = p[1] - b[1];
    const dz = p[2] - b[2];
    return { point: [b[0], b[1], b[2]], barycentric: [0, 1, 0], distSq: dx * dx + dy * dy + dz * dz };
  }

  const vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) {
    const v = d1 / (d1 - d3);
    const qx = a[0] + v * abx;
    const qy = a[1] + v * aby;
    const qz = a[2] + v * abz;
    const dx = p[0] - qx;
    const dy = p[1] - qy;
    const dz = p[2] - qz;
    return { point: [qx, qy, qz], barycentric: [1 - v, v, 0], distSq: dx * dx + dy * dy + dz * dz };
  }

  const cpx = p[0] - c[0];
  const cpy = p[1] - c[1];
  const cpz = p[2] - c[2];
  const d5 = abx * cpx + aby * cpy + abz * cpz;
  const d6 = acx * cpx + acy * cpy + acz * cpz;
  if (d6 >= 0 && d5 <= d6) {
    const dx = p[0] - c[0];
    const dy = p[1] - c[1];
    const dz = p[2] - c[2];
    return { point: [c[0], c[1], c[2]], barycentric: [0, 0, 1], distSq: dx * dx + dy * dy + dz * dz };
  }

  const vb = d5 * d2 - d1 * d6;
  if (vb <= 0 && d2 >= 0 && d6 <= 0) {
    const w = d2 / (d2 - d6);
    const qx = a[0] + w * acx;
    const qy = a[1] + w * acy;
    const qz = a[2] + w * acz;
    const dx = p[0] - qx;
    const dy = p[1] - qy;
    const dz = p[2] - qz;
    return { point: [qx, qy, qz], barycentric: [1 - w, 0, w], distSq: dx * dx + dy * dy + dz * dz };
  }

  const va = d3 * d6 - d5 * d4;
  if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
    const w = (d4 - d3) / (d4 - d3 + (d5 - d6));
    const qx = b[0] + w * (c[0] - b[0]);
    const qy = b[1] + w * (c[1] - b[1]);
    const qz = b[2] + w * (c[2] - b[2]);
    const dx = p[0] - qx;
    const dy = p[1] - qy;
    const dz = p[2] - qz;
    return { point: [qx, qy, qz], barycentric: [0, 1 - w, w], distSq: dx * dx + dy * dy + dz * dz };
  }

  const denom = 1 / (va + vb + vc);
  const v = vb * denom;
  const w = vc * denom;
  const u = 1 - v - w;
  const qx = a[0] + abx * v + acx * w;
  const qy = a[1] + aby * v + acy * w;
  const qz = a[2] + abz * v + acz * w;
  const dx = p[0] - qx;
  const dy = p[1] - qy;
  const dz = p[2] - qz;
  return { point: [qx, qy, qz], barycentric: [u, v, w], distSq: dx * dx + dy * dy + dz * dz };
}

function sampleBilinearPremultiplied(
  buf: Uint8ClampedArray,
  sw: number,
  sh: number,
  u: number,
  v: number,
): RgbaTuple {
  const cx = Math.max(0, Math.min(sw - 1, u));
  const cy = Math.max(0, Math.min(sh - 1, v));
  const x0 = Math.floor(cx);
  const y0 = Math.floor(cy);
  const x1 = Math.min(sw - 1, x0 + 1);
  const y1 = Math.min(sh - 1, y0 + 1);
  const fx = cx - x0;
  const fy = cy - y0;
  const w00 = (1 - fx) * (1 - fy);
  const w10 = fx * (1 - fy);
  const w01 = (1 - fx) * fy;
  const w11 = fx * fy;

  const i00 = (y0 * sw + x0) * 4;
  const i10 = (y0 * sw + x1) * 4;
  const i01 = (y1 * sw + x0) * 4;
  const i11 = (y1 * sw + x1) * 4;

  const a00 = buf[i00 + 3] * w00;
  const a10 = buf[i10 + 3] * w10;
  const a01 = buf[i01 + 3] * w01;
  const a11 = buf[i11 + 3] * w11;
  const outA = a00 + a10 + a01 + a11;
  if (outA <= 1e-6) {
    return [0, 0, 0, 0];
  }
  const invA = 1 / outA;
  return [
    clampByte((buf[i00] * a00 + buf[i10] * a10 + buf[i01] * a01 + buf[i11] * a11) * invA),
    clampByte(
      (buf[i00 + 1] * a00 + buf[i10 + 1] * a10 + buf[i01 + 1] * a01 + buf[i11 + 1] * a11) * invA,
    ),
    clampByte(
      (buf[i00 + 2] * a00 + buf[i10 + 2] * a10 + buf[i01 + 2] * a01 + buf[i11 + 2] * a11) * invA,
    ),
    clampByte(outA),
  ];
}

function intersectRayAabb(
  origin: Vec3,
  invDir: Vec3,
  min: Vec3,
  max: Vec3,
  maxDist: number,
): boolean {
  let tMin = 0;
  let tMax = maxDist;
  for (let axis = 0; axis < 3; axis += 1) {
    const o = origin[axis];
    const inv = invDir[axis];
    if (!Number.isFinite(inv)) {
      if (o < min[axis] || o > max[axis]) return false;
      continue;
    }
    let t0 = (min[axis] - o) * inv;
    let t1 = (max[axis] - o) * inv;
    if (t0 > t1) {
      const tmp = t0;
      t0 = t1;
      t1 = tmp;
    }
    if (t0 > tMin) tMin = t0;
    if (t1 < tMax) tMax = t1;
    if (tMin > tMax) return false;
  }
  return true;
}

/**
 * Möller-Trumbore ray-triangle intersection.
 * Returns { t, u, v } where hit = origin + t * dir and barycentric = [1 - u - v, u, v], or null.
 */
function intersectRayTriangle(
  origin: Vec3,
  dir: Vec3,
  v0: Vec3,
  v1: Vec3,
  v2: Vec3,
): { t: number; u: number; v: number } | null {
  const e1x = v1[0] - v0[0];
  const e1y = v1[1] - v0[1];
  const e1z = v1[2] - v0[2];
  const e2x = v2[0] - v0[0];
  const e2y = v2[1] - v0[1];
  const e2z = v2[2] - v0[2];

  const px = dir[1] * e2z - dir[2] * e2y;
  const py = dir[2] * e2x - dir[0] * e2z;
  const pz = dir[0] * e2y - dir[1] * e2x;

  const det = e1x * px + e1y * py + e1z * pz;
  if (Math.abs(det) < 1e-8) return null;

  const invDet = 1 / det;
  const tx = origin[0] - v0[0];
  const ty = origin[1] - v0[1];
  const tz = origin[2] - v0[2];

  const u = (tx * px + ty * py + tz * pz) * invDet;
  if (u < -1e-7 || u > 1 + 1e-7) return null;

  const qx = ty * e1z - tz * e1y;
  const qy = tz * e1x - tx * e1z;
  const qz = tx * e1y - ty * e1x;

  const v = (dir[0] * qx + dir[1] * qy + dir[2] * qz) * invDet;
  if (v < -1e-7 || u + v > 1 + 1e-7) return null;

  const t = (e2x * qx + e2y * qy + e2z * qz) * invDet;
  if (t < 0) return null;
  return { t, u: clampUnit(u), v: clampUnit(v) };
}

/**
 * EditableMesh runtime representation compatible with Roblox EditableMesh.
 */
export class EditableMesh {
  readonly id: number;
  private fixedSizeFlag: boolean;
  readonly label: string;
  private nextId = 1;
  private vertices = new Map<number, Vec3>();
  private normals = new Map<number, Vec3>();
  private uvs = new Map<number, Vec2>();
  private colors = new Map<number, RgbaTuple>();
  private faces = new Map<number, EditableMeshFace>();
  private bones = new Map<number, EditableMeshBone>();
  private vertexBones = new Map<number, number[]>();
  private vertexBoneWeights = new Map<number, number[]>();
  private facsPoses = new Map<string, Map<number, CFrameTuple>>();
  private facsCorrectivePoses = new Map<string, Map<number, CFrameTuple>>();
  private dirtyFlag = true;
  private destroyed = false;
  private revision = 1;
  private cachedBounds: EditableMeshBounds | null = null;

  constructor(options: EditableMeshOptions = {}, id = 0) {
    this.id = id;
    this.fixedSizeFlag = Boolean(options.fixedSize ?? options.FixedSize);
    this.label = options.label ?? "EditableMesh";
  }

  get fixedSize(): boolean {
    return this.fixedSizeFlag;
  }

  get FixedSize(): boolean {
    return this.fixedSizeFlag;
  }

  /** Lock mesh topology (used by CreateEditableMeshAsync when fixedSize is requested). */
  freezeTopology(): void {
    this.fixedSizeFlag = true;
  }

  private assertAlive(): void {
    if (this.destroyed) {
      throw new Error(`EditableMesh ${this.id} has been destroyed`);
    }
  }

  private assertMutableTopology(op: string): void {
    if (this.fixedSizeFlag) {
      throw new Error(`Cannot call ${op} on a FixedSize EditableMesh`);
    }
  }

  private markDirty(): void {
    this.dirtyFlag = true;
    this.cachedBounds = null;
    this.revision += 1;
  }

  isDirty(): boolean {
    return this.dirtyFlag;
  }

  getVersion(): number {
    return this.revision;
  }

  markClean(): void {
    this.dirtyFlag = false;
  }

  isDestroyed(): boolean {
    return this.destroyed;
  }

  addVertex(pos: Vec3Input): number {
    this.assertAlive();
    this.assertMutableTopology("addVertex");
    if (this.vertices.size >= MAX_EDITABLE_MESH_VERTICES) {
      throw new RangeError(`EditableMesh vertex limit (${MAX_EDITABLE_MESH_VERTICES}) exceeded`);
    }
    const v = assertFiniteVec3(toVec3(pos), "vertex position");
    const id = this.nextId++;
    this.vertices.set(id, v);
    this.markDirty();
    return id;
  }

  addNormal(n: Vec3Input = [0, 1, 0]): number {
    this.assertAlive();
    this.assertMutableTopology("addNormal");
    const v = assertFiniteVec3(toVec3(n), "normal");
    const id = this.nextId++;
    this.normals.set(id, normalizeVec3(v));
    this.markDirty();
    return id;
  }

  addUV(uv: Vec2Input): number;
  addUV(u: number, v: number): number;
  addUV(uOrVec: number | Vec2Input, vArg?: number): number {
    this.assertAlive();
    this.assertMutableTopology("addUV");
    const uv: Vec2 = isVec2Input(uOrVec)
      ? toVec2(uOrVec)
      : [uOrVec as number, vArg ?? 0];
    assertFiniteVec2(uv, "UV");
    const id = this.nextId++;
    this.uvs.set(id, uv);
    this.markDirty();
    return id;
  }

  addColor(color: RgbaInput, alpha?: number): number;
  addColor(r: number, g: number, b: number, a?: number): number;
  addColor(
    rOrColor: number | RgbaInput,
    gOrAlpha?: number,
    bArg?: number,
    aArg = 1,
  ): number {
    this.assertAlive();
    this.assertMutableTopology("addColor");
    let tuple: RgbaTuple;
    if (typeof rOrColor === "number") {
      tuple = [
        clampUnit(rOrColor),
        clampUnit(gOrAlpha ?? 0),
        clampUnit(bArg ?? 0),
        clampUnit(aArg),
      ];
    } else if (Array.isArray(rOrColor)) {
      const a = gOrAlpha !== undefined ? gOrAlpha : rOrColor.length >= 4 ? (rOrColor[3] ?? 1) : 1;
      tuple = [clampUnit(rOrColor[0]), clampUnit(rOrColor[1]), clampUnit(rOrColor[2]), clampUnit(a)];
    } else {
      const a = gOrAlpha !== undefined ? gOrAlpha : (rOrColor.a ?? 1);
      tuple = [clampUnit(rOrColor.r), clampUnit(rOrColor.g), clampUnit(rOrColor.b), clampUnit(a)];
    }
    const id = this.nextId++;
    this.colors.set(id, tuple);
    this.markDirty();
    return id;
  }

  addTriangle(v0: number, v1: number, v2: number): number {
    return this.addFace([v0, v1, v2]);
  }

  addFace(vertexIds: readonly number[]): number {
    this.assertAlive();
    this.assertMutableTopology("addFace");
    if (this.faces.size >= MAX_EDITABLE_MESH_FACES) {
      throw new RangeError(`EditableMesh face limit (${MAX_EDITABLE_MESH_FACES}) exceeded`);
    }
    if (!Array.isArray(vertexIds) || vertexIds.length < 3) {
      throw new Error(`addFace requires at least 3 vertex IDs`);
    }
    const seen = new Set<number>();
    for (const vid of vertexIds) {
      if (!this.vertices.has(vid)) {
        throw new Error(`addFace requires existing vertex IDs (missing ${vid})`);
      }
      if (seen.has(vid)) {
        throw new Error(`addFace requires distinct vertex IDs (duplicate ${vid})`);
      }
      seen.add(vid);
    }
    const n = vertexIds.length;
    const id = this.nextId++;
    this.faces.set(id, {
      id,
      vertices: Array.from(vertexIds),
      normals: new Array<number>(n).fill(0),
      uvs: new Array<number>(n).fill(0),
      colors: new Array<number>(n).fill(0),
    });
    this.markDirty();
    return id;
  }

  setPosition(id: number, pos: Vec3Input): void {
    this.assertAlive();
    if (!this.vertices.has(id)) {
      throw new Error(`Unknown vertex ID: ${id}`);
    }
    this.vertices.set(id, assertFiniteVec3(toVec3(pos), "vertex position"));
    this.markDirty();
  }

  getPosition(id: number): Vec3 {
    this.assertAlive();
    const pos = this.vertices.get(id);
    if (!pos) {
      throw new Error(`Unknown vertex ID: ${id}`);
    }
    return [pos[0], pos[1], pos[2]];
  }

  setNormal(id: number, n: Vec3Input): void {
    this.assertAlive();
    if (!this.normals.has(id)) {
      throw new Error(`Unknown normal ID: ${id}`);
    }
    this.normals.set(id, normalizeVec3(assertFiniteVec3(toVec3(n), "normal")));
    this.markDirty();
  }

  getNormal(id: number): Vec3 | null {
    this.assertAlive();
    const n = this.normals.get(id);
    return n ? [n[0], n[1], n[2]] : null;
  }

  resetNormal(id: number): void {
    this.assertAlive();
    if (!this.normals.has(id)) {
      throw new Error(`Unknown normal ID: ${id}`);
    }
    let sx = 0;
    let sy = 0;
    let sz = 0;
    for (const face of this.faces.values()) {
      if (!face.normals.includes(id)) continue;
      const fn = this.computeFaceAreaNormal(face);
      sx += fn[0];
      sy += fn[1];
      sz += fn[2];
    }
    this.normals.set(id, normalizeVec3([sx, sy, sz]));
    this.markDirty();
  }

  setUV(id: number, uv: Vec2Input): void;
  setUV(id: number, u: number, v: number): void;
  setUV(id: number, uOrVec: number | Vec2Input, vArg?: number): void {
    this.assertAlive();
    if (!this.uvs.has(id)) {
      throw new Error(`Unknown UV ID: ${id}`);
    }
    const uv: Vec2 = isVec2Input(uOrVec) ? toVec2(uOrVec) : [uOrVec as number, vArg ?? 0];
    this.uvs.set(id, assertFiniteVec2(uv, "UV"));
    this.markDirty();
  }

  getUV(id: number): Vec2 | null {
    this.assertAlive();
    const uv = this.uvs.get(id);
    return uv ? [uv[0], uv[1]] : null;
  }

  setColor(id: number, color: RgbaInput, alpha?: number): void;
  setColor(id: number, r: number, g: number, b: number, a?: number): void;
  setColor(
    id: number,
    rOrColor: number | RgbaInput,
    gOrAlpha?: number,
    bArg?: number,
    aArg?: number,
  ): void {
    this.assertAlive();
    const existing = this.colors.get(id);
    if (!existing) {
      throw new Error(`Unknown color ID: ${id}`);
    }
    if (typeof rOrColor === "number") {
      const a = aArg !== undefined ? clampUnit(aArg) : existing[3];
      this.colors.set(id, [clampUnit(rOrColor), clampUnit(gOrAlpha ?? 0), clampUnit(bArg ?? 0), a]);
    } else if (Array.isArray(rOrColor)) {
      const a =
        gOrAlpha !== undefined
          ? clampUnit(gOrAlpha)
          : rOrColor.length >= 4 && rOrColor[3] !== undefined
            ? clampUnit(rOrColor[3])
            : existing[3];
      this.colors.set(id, [clampUnit(rOrColor[0]), clampUnit(rOrColor[1]), clampUnit(rOrColor[2]), a]);
    } else {
      const a =
        gOrAlpha !== undefined
          ? clampUnit(gOrAlpha)
          : rOrColor.a !== undefined
            ? clampUnit(rOrColor.a)
            : existing[3];
      this.colors.set(id, [clampUnit(rOrColor.r), clampUnit(rOrColor.g), clampUnit(rOrColor.b), a]);
    }
    this.markDirty();
  }

  getColor(id: number): RgbaTuple | null {
    this.assertAlive();
    const c = this.colors.get(id);
    return c ? [c[0], c[1], c[2], c[3]] : null;
  }

  getColorAlpha(id: number): number | null {
    this.assertAlive();
    const c = this.colors.get(id);
    return c ? c[3] : null;
  }

  setColorAlpha(id: number, alpha: number): void {
    this.assertAlive();
    const c = this.colors.get(id);
    if (!c) {
      throw new Error(`Unknown color ID: ${id}`);
    }
    c[3] = clampUnit(alpha);
    this.markDirty();
  }

  getFaceVertices(faceId: number): number[] {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    return [...face.vertices];
  }

  setFaceVertices(faceId: number, vertexIds: readonly number[]): void {
    this.assertAlive();
    this.assertMutableTopology("setFaceVertices");
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    if (vertexIds.length !== face.vertices.length) {
      throw new Error(
        `setFaceVertices expected ${face.vertices.length} vertex IDs, got ${vertexIds.length}`,
      );
    }
    const seen = new Set<number>();
    for (const vid of vertexIds) {
      if (!this.vertices.has(vid)) {
        throw new Error(`Unknown vertex ID: ${vid}`);
      }
      if (seen.has(vid)) {
        throw new Error(`Duplicate vertex ID ${vid} in setFaceVertices`);
      }
      seen.add(vid);
    }
    face.vertices = Array.from(vertexIds);
    this.markDirty();
  }

  getFaceNormals(faceId: number): number[] {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    return [...face.normals];
  }

  setFaceNormals(faceId: number, normalIds: readonly number[]): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    if (normalIds.length !== face.vertices.length) {
      throw new Error(
        `setFaceNormals expected ${face.vertices.length} normal IDs, got ${normalIds.length}`,
      );
    }
    for (const nid of normalIds) {
      if (nid !== 0 && !this.normals.has(nid)) {
        throw new Error(`Unknown normal ID: ${nid}`);
      }
    }
    face.normals = Array.from(normalIds);
    this.markDirty();
  }

  getFaceUVs(faceId: number): number[] {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    return [...face.uvs];
  }

  setFaceUVs(faceId: number, uvIds: readonly number[]): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    if (uvIds.length !== face.vertices.length) {
      throw new Error(`setFaceUVs expected ${face.vertices.length} UV IDs, got ${uvIds.length}`);
    }
    for (const uid of uvIds) {
      if (uid !== 0 && !this.uvs.has(uid)) {
        throw new Error(`Unknown UV ID: ${uid}`);
      }
    }
    face.uvs = Array.from(uvIds);
    this.markDirty();
  }

  getFaceColors(faceId: number): number[] {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    return [...face.colors];
  }

  setFaceColors(faceId: number, colorIds: readonly number[]): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    if (colorIds.length !== face.vertices.length) {
      throw new Error(
        `setFaceColors expected ${face.vertices.length} color IDs, got ${colorIds.length}`,
      );
    }
    for (const cid of colorIds) {
      if (cid !== 0 && !this.colors.has(cid)) {
        throw new Error(`Unknown color ID: ${cid}`);
      }
    }
    face.colors = Array.from(colorIds);
    this.markDirty();
  }

  getVertexFaceNormal(vertexId: number, faceId: number): number {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) throw new Error(`Unknown face ID: ${faceId}`);
    const idx = face.vertices.indexOf(vertexId);
    if (idx < 0) throw new Error(`Vertex ${vertexId} is not part of face ${faceId}`);
    return face.normals[idx];
  }

  setVertexFaceNormal(vertexId: number, faceId: number, normalId: number): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) throw new Error(`Unknown face ID: ${faceId}`);
    const idx = face.vertices.indexOf(vertexId);
    if (idx < 0) throw new Error(`Vertex ${vertexId} is not part of face ${faceId}`);
    if (normalId !== 0 && !this.normals.has(normalId)) {
      throw new Error(`Unknown normal ID: ${normalId}`);
    }
    face.normals[idx] = normalId;
    this.markDirty();
  }

  getVertexFaceUV(vertexId: number, faceId: number): number {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) throw new Error(`Unknown face ID: ${faceId}`);
    const idx = face.vertices.indexOf(vertexId);
    if (idx < 0) throw new Error(`Vertex ${vertexId} is not part of face ${faceId}`);
    return face.uvs[idx];
  }

  setVertexFaceUV(vertexId: number, faceId: number, uvId: number): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) throw new Error(`Unknown face ID: ${faceId}`);
    const idx = face.vertices.indexOf(vertexId);
    if (idx < 0) throw new Error(`Vertex ${vertexId} is not part of face ${faceId}`);
    if (uvId !== 0 && !this.uvs.has(uvId)) {
      throw new Error(`Unknown UV ID: ${uvId}`);
    }
    face.uvs[idx] = uvId;
    this.markDirty();
  }

  getVertexFaceColor(vertexId: number, faceId: number): number {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) throw new Error(`Unknown face ID: ${faceId}`);
    const idx = face.vertices.indexOf(vertexId);
    if (idx < 0) throw new Error(`Vertex ${vertexId} is not part of face ${faceId}`);
    return face.colors[idx];
  }

  setVertexFaceColor(vertexId: number, faceId: number, colorId: number): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) throw new Error(`Unknown face ID: ${faceId}`);
    const idx = face.vertices.indexOf(vertexId);
    if (idx < 0) throw new Error(`Vertex ${vertexId} is not part of face ${faceId}`);
    if (colorId !== 0 && !this.colors.has(colorId)) {
      throw new Error(`Unknown color ID: ${colorId}`);
    }
    face.colors[idx] = colorId;
    this.markDirty();
  }

  getVertexFaces(vertexId: number): number[] {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    const out: number[] = [];
    for (const face of this.faces.values()) {
      if (face.vertices.includes(vertexId)) out.push(face.id);
    }
    return out;
  }

  getAdjacentFaces(faceId: number): number[] {
    this.assertAlive();
    const target = this.faces.get(faceId);
    if (!target) throw new Error(`Unknown face ID: ${faceId}`);
    const edges = new Set<number>();
    const n = target.vertices.length;
    for (let i = 0; i < n; i += 1) {
      edges.add(encodeUndirectedEdge(target.vertices[i], target.vertices[(i + 1) % n]));
    }
    const out: number[] = [];
    for (const face of this.faces.values()) {
      if (face.id === faceId) continue;
      const fn = face.vertices.length;
      for (let i = 0; i < fn; i += 1) {
        if (edges.has(encodeUndirectedEdge(face.vertices[i], face.vertices[(i + 1) % fn]))) {
          out.push(face.id);
          break;
        }
      }
    }
    return out;
  }

  getAdjacentVertices(vertexId: number): number[] {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    const adj = new Set<number>();
    for (const face of this.faces.values()) {
      const idx = face.vertices.indexOf(vertexId);
      if (idx < 0) continue;
      const n = face.vertices.length;
      adj.add(face.vertices[(idx + n - 1) % n]);
      adj.add(face.vertices[(idx + 1) % n]);
    }
    return Array.from(adj);
  }

  getVertexNormals(vertexId: number): number[] {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    const out = new Set<number>();
    for (const face of this.faces.values()) {
      const idx = face.vertices.indexOf(vertexId);
      if (idx >= 0 && face.normals[idx] !== 0) out.add(face.normals[idx]);
    }
    return Array.from(out);
  }

  getVertexUVs(vertexId: number): number[] {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    const out = new Set<number>();
    for (const face of this.faces.values()) {
      const idx = face.vertices.indexOf(vertexId);
      if (idx >= 0 && face.uvs[idx] !== 0) out.add(face.uvs[idx]);
    }
    return Array.from(out);
  }

  getVertexColors(vertexId: number): number[] {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    const out = new Set<number>();
    for (const face of this.faces.values()) {
      const idx = face.vertices.indexOf(vertexId);
      if (idx >= 0 && face.colors[idx] !== 0) out.add(face.colors[idx]);
    }
    return Array.from(out);
  }

  getFacesWithNormal(normalId: number): number[] {
    this.assertAlive();
    const out: number[] = [];
    for (const face of this.faces.values()) {
      if (face.normals.includes(normalId)) out.push(face.id);
    }
    return out;
  }

  getFacesWithUV(uvId: number): number[] {
    this.assertAlive();
    const out: number[] = [];
    for (const face of this.faces.values()) {
      if (face.uvs.includes(uvId)) out.push(face.id);
    }
    return out;
  }

  getFacesWithColor(colorId: number): number[] {
    this.assertAlive();
    const out: number[] = [];
    for (const face of this.faces.values()) {
      if (face.colors.includes(colorId)) out.push(face.id);
    }
    return out;
  }

  getVerticesWithNormal(normalId: number): number[] {
    this.assertAlive();
    const out = new Set<number>();
    for (const face of this.faces.values()) {
      for (let i = 0; i < face.vertices.length; i += 1) {
        if (face.normals[i] === normalId) out.add(face.vertices[i]);
      }
    }
    return Array.from(out);
  }

  getVerticesWithUV(uvId: number): number[] {
    this.assertAlive();
    const out = new Set<number>();
    for (const face of this.faces.values()) {
      for (let i = 0; i < face.vertices.length; i += 1) {
        if (face.uvs[i] === uvId) out.add(face.vertices[i]);
      }
    }
    return Array.from(out);
  }

  getVerticesWithColor(colorId: number): number[] {
    this.assertAlive();
    const out = new Set<number>();
    for (const face of this.faces.values()) {
      for (let i = 0; i < face.vertices.length; i += 1) {
        if (face.colors[i] === colorId) out.add(face.vertices[i]);
      }
    }
    return Array.from(out);
  }

  /** Deprecated Studio 0.751 alias dispatching by attribute ID type. */
  getFacesWithAttribute(attributeId: number): number[] {
    this.assertAlive();
    if (this.normals.has(attributeId)) return this.getFacesWithNormal(attributeId);
    if (this.uvs.has(attributeId)) return this.getFacesWithUV(attributeId);
    if (this.colors.has(attributeId)) return this.getFacesWithColor(attributeId);
    return [];
  }

  /** Deprecated Studio 0.751 alias dispatching by attribute ID type. */
  getVerticesWithAttribute(attributeId: number): number[] {
    this.assertAlive();
    if (this.normals.has(attributeId)) return this.getVerticesWithNormal(attributeId);
    if (this.uvs.has(attributeId)) return this.getVerticesWithUV(attributeId);
    if (this.colors.has(attributeId)) return this.getVerticesWithColor(attributeId);
    return [];
  }

  removeFace(id: number): boolean {
    this.assertAlive();
    this.assertMutableTopology("removeFace");
    const removed = this.faces.delete(id);
    if (removed) {
      this.markDirty();
    }
    return removed;
  }

  removeUnused(): number[] {
    this.assertAlive();
    this.assertMutableTopology("removeUnused");
    const usedVerts = new Set<number>();
    const usedNormals = new Set<number>();
    const usedUVs = new Set<number>();
    const usedColors = new Set<number>();

    for (const face of this.faces.values()) {
      for (let i = 0; i < face.vertices.length; i += 1) {
        usedVerts.add(face.vertices[i]);
        if (face.normals[i] !== 0) usedNormals.add(face.normals[i]);
        if (face.uvs[i] !== 0) usedUVs.add(face.uvs[i]);
        if (face.colors[i] !== 0) usedColors.add(face.colors[i]);
      }
    }

    const removed: number[] = [];
    for (const id of this.vertices.keys()) {
      if (!usedVerts.has(id)) {
        this.vertices.delete(id);
        this.vertexBones.delete(id);
        this.vertexBoneWeights.delete(id);
        removed.push(id);
      }
    }
    for (const id of this.normals.keys()) {
      if (!usedNormals.has(id)) {
        this.normals.delete(id);
        removed.push(id);
      }
    }
    for (const id of this.uvs.keys()) {
      if (!usedUVs.has(id)) {
        this.uvs.delete(id);
        removed.push(id);
      }
    }
    for (const id of this.colors.keys()) {
      if (!usedColors.has(id)) {
        this.colors.delete(id);
        removed.push(id);
      }
    }
    if (removed.length > 0) {
      this.markDirty();
    }
    return removed;
  }

  triangulate(): void {
    this.assertAlive();
    this.assertMutableTopology("triangulate");
    let changed = false;
    const facesSnapshot = Array.from(this.faces.values());
    for (const face of facesSnapshot) {
      const n = face.vertices.length;
      if (n <= 3) continue;
      changed = true;
      // Keep the first triangle under the original face ID and add fan triangles for the rest.
      const v0 = face.vertices[0];
      const n0 = face.normals[0];
      const u0 = face.uvs[0];
      const c0 = face.colors[0];
      const origVerts = face.vertices;
      const origNormals = face.normals;
      const origUvs = face.uvs;
      const origColors = face.colors;

      face.vertices = [v0, origVerts[1], origVerts[2]];
      face.normals = [n0, origNormals[1], origNormals[2]];
      face.uvs = [u0, origUvs[1], origUvs[2]];
      face.colors = [c0, origColors[1], origColors[2]];

      for (let i = 2; i < n - 1; i += 1) {
        if (this.faces.size >= MAX_EDITABLE_MESH_FACES) {
          throw new RangeError(`EditableMesh face limit (${MAX_EDITABLE_MESH_FACES}) exceeded`);
        }
        const id = this.nextId++;
        this.faces.set(id, {
          id,
          vertices: [v0, origVerts[i], origVerts[i + 1]],
          normals: [n0, origNormals[i], origNormals[i + 1]],
          uvs: [u0, origUvs[i], origUvs[i + 1]],
          colors: [c0, origColors[i], origColors[i + 1]],
        });
      }
    }
    if (changed) {
      this.markDirty();
    }
  }

  mergeVertices(distance = 1e-4): Map<number, number> {
    this.assertAlive();
    this.assertMutableTopology("mergeVertices");
    if (!Number.isFinite(distance) || distance < 0) {
      throw new RangeError(`mergeVertices distance must be a non-negative finite number`);
    }
    const distSq = distance * distance;
    const cellSize = distance > 1e-6 ? distance : 1e-6;
    const invCell = 1 / cellSize;
    // Zero-string-allocation 3-level numeric spatial hash grid: x -> y -> z -> bucket.
    const grid = new Map<number, Map<number, Map<number, Array<{ id: number; pos: Vec3 }>>>>();
    const remap = new Map<number, number>();

    for (const [vid, pos] of this.vertices.entries()) {
      const cx = Math.floor(pos[0] * invCell);
      const cy = Math.floor(pos[1] * invCell);
      const cz = Math.floor(pos[2] * invCell);
      let targetId: number | undefined;

      outer: for (let dx = -1; dx <= 1; dx += 1) {
        const yMap = grid.get(cx + dx);
        if (!yMap) continue;
        for (let dy = -1; dy <= 1; dy += 1) {
          const zMap = yMap.get(cy + dy);
          if (!zMap) continue;
          for (let dz = -1; dz <= 1; dz += 1) {
            const bucket = zMap.get(cz + dz);
            if (!bucket) continue;
            for (const k of bucket) {
              const ex = pos[0] - k.pos[0];
              const ey = pos[1] - k.pos[1];
              const ez = pos[2] - k.pos[2];
              if (ex * ex + ey * ey + ez * ez <= distSq) {
                targetId = k.id;
                break outer;
              }
            }
          }
        }
      }

      if (targetId !== undefined) {
        remap.set(vid, targetId);
      } else {
        let yMap = grid.get(cx);
        if (!yMap) {
          yMap = new Map();
          grid.set(cx, yMap);
        }
        let zMap = yMap.get(cy);
        if (!zMap) {
          zMap = new Map();
          yMap.set(cy, zMap);
        }
        let bucket = zMap.get(cz);
        if (!bucket) {
          bucket = [];
          zMap.set(cz, bucket);
        }
        bucket.push({ id: vid, pos });
      }
    }

    if (remap.size === 0) {
      return remap;
    }

    for (const oldId of remap.keys()) {
      this.vertices.delete(oldId);
      this.vertexBones.delete(oldId);
      this.vertexBoneWeights.delete(oldId);
    }

    for (const [fid, face] of Array.from(this.faces.entries())) {
      const nextVerts: number[] = [];
      const nextNormals: number[] = [];
      const nextUvs: number[] = [];
      const nextColors: number[] = [];
      const seen = new Set<number>();

      for (let i = 0; i < face.vertices.length; i += 1) {
        const mapped = remap.get(face.vertices[i]) ?? face.vertices[i];
        if (!seen.has(mapped)) {
          seen.add(mapped);
          nextVerts.push(mapped);
          nextNormals.push(face.normals[i]);
          nextUvs.push(face.uvs[i]);
          nextColors.push(face.colors[i]);
        }
      }

      if (nextVerts.length < 3) {
        this.faces.delete(fid);
      } else {
        face.vertices = nextVerts;
        face.normals = nextNormals;
        face.uvs = nextUvs;
        face.colors = nextColors;
      }
    }

    this.markDirty();
    return remap;
  }

  private computeFaceAreaNormal(face: EditableMeshFace): Vec3 {
    const n = face.vertices.length;
    if (n < 3) return [0, 0, 0];
    const p0 = this.vertices.get(face.vertices[0]);
    if (!p0) return [0, 0, 0];
    let sx = 0;
    let sy = 0;
    let sz = 0;
    for (let i = 1; i < n - 1; i += 1) {
      const p1 = this.vertices.get(face.vertices[i]);
      const p2 = this.vertices.get(face.vertices[i + 1]);
      if (!p1 || !p2) continue;
      const e1x = p1[0] - p0[0];
      const e1y = p1[1] - p0[1];
      const e1z = p1[2] - p0[2];
      const e2x = p2[0] - p0[0];
      const e2y = p2[1] - p0[1];
      const e2z = p2[2] - p0[2];
      sx += e1y * e2z - e1z * e2y;
      sy += e1z * e2x - e1x * e2z;
      sz += e1x * e2y - e1y * e2x;
    }
    return [sx, sy, sz];
  }

  /**
   * Assign an independent flat geometric normal to every face for crisp hard-edge shading.
   * Previously face-referenced normals are cleaned up to avoid leaking stale IDs.
   */
  splitFaceNormals(): void {
    this.assertAlive();
    this.assertMutableTopology("splitFaceNormals");
    const prevNormals = new Set<number>();
    for (const face of this.faces.values()) {
      for (const nid of face.normals) {
        if (nid !== 0) prevNormals.add(nid);
      }
      const fn = normalizeVec3(this.computeFaceAreaNormal(face));
      const nid = this.nextId++;
      this.normals.set(nid, fn);
      face.normals = face.vertices.map(() => nid);
    }
    for (const oldNid of prevNormals) {
      this.normals.delete(oldNid);
    }
    this.markDirty();
  }

  recomputeNormals(): void {
    this.assertAlive();
    // Track previously face-referenced normals so repeated calls do not leak stale IDs.
    const prevFaceNormals = new Set<number>();
    for (const face of this.faces.values()) {
      for (const nid of face.normals) {
        if (nid !== 0) prevFaceNormals.add(nid);
      }
    }

    const accum = new Map<number, Vec3>();
    for (const vid of this.vertices.keys()) {
      accum.set(vid, [0, 0, 0]);
    }

    for (const face of this.faces.values()) {
      const fn = this.computeFaceAreaNormal(face);
      for (let i = 0; i < face.vertices.length; i += 1) {
        const a = accum.get(face.vertices[i]);
        if (a) {
          a[0] += fn[0];
          a[1] += fn[1];
          a[2] += fn[2];
        }
      }
    }

    const vertexNormalIds = new Map<number, number>();
    if (this.fixedSizeFlag) {
      // On FixedSize meshes, update existing face-referenced normals in place
      // without allocating or deleting normal IDs.
      for (const face of this.faces.values()) {
        for (let i = 0; i < face.vertices.length; i += 1) {
          const vid = face.vertices[i];
          const existingNid = face.normals[i];
          if (existingNid !== 0 && this.normals.has(existingNid)) {
            const sum = accum.get(vid);
            if (sum) {
              this.normals.set(existingNid, normalizeVec3(sum));
            }
          }
        }
      }
      this.markDirty();
      return;
    }

    for (const [vid, sum] of accum.entries()) {
      const nid = this.nextId++;
      this.normals.set(nid, normalizeVec3(sum));
      vertexNormalIds.set(vid, nid);
    }

    for (const face of this.faces.values()) {
      face.normals = face.vertices.map((vid) => vertexNormalIds.get(vid) ?? 0);
    }

    for (const oldNid of prevFaceNormals) {
      this.normals.delete(oldNid);
    }

    this.markDirty();
  }

  findClosestVertex(pointInput: Vec3Input): number {
    this.assertAlive();
    const p = assertFiniteVec3(toVec3(pointInput), "point");
    let bestId = 0;
    let bestDistSq = Infinity;
    for (const [vid, pos] of this.vertices.entries()) {
      const dx = pos[0] - p[0];
      const dy = pos[1] - p[1];
      const dz = pos[2] - p[2];
      const d2 = dx * dx + dy * dy + dz * dz;
      if (d2 < bestDistSq) {
        bestDistSq = d2;
        bestId = vid;
      }
    }
    return bestId;
  }

  findVerticesWithinSphere(centerInput: Vec3Input, radius: number): number[] {
    this.assertAlive();
    const c = assertFiniteVec3(toVec3(centerInput), "center");
    if (!Number.isFinite(radius) || radius < 0) return [];
    const r2 = radius * radius;
    const out: number[] = [];
    for (const [vid, pos] of this.vertices.entries()) {
      const dx = pos[0] - c[0];
      const dy = pos[1] - c[1];
      const dz = pos[2] - c[2];
      if (dx * dx + dy * dy + dz * dz <= r2) {
        out.push(vid);
      }
    }
    return out;
  }

  findClosestPointOnSurface(pointInput: Vec3Input): EditableMeshSurfaceHit | null {
    this.assertAlive();
    const p = assertFiniteVec3(toVec3(pointInput), "point");
    let bestHit: EditableMeshSurfaceHit | null = null;
    let bestDistSq = Infinity;

    for (const face of this.faces.values()) {
      const n = face.vertices.length;
      if (n < 3) continue;
      const a = this.vertices.get(face.vertices[0]);
      if (!a) continue;
      for (let i = 1; i < n - 1; i += 1) {
        const b = this.vertices.get(face.vertices[i]);
        const c = this.vertices.get(face.vertices[i + 1]);
        if (!b || !c) continue;
        // Fast triangle AABB distance lower-bound early reject.
        if (bestDistSq < Infinity) {
          const tMinX = Math.min(a[0], b[0], c[0]);
          const tMaxX = Math.max(a[0], b[0], c[0]);
          const tMinY = Math.min(a[1], b[1], c[1]);
          const tMaxY = Math.max(a[1], b[1], c[1]);
          const tMinZ = Math.min(a[2], b[2], c[2]);
          const tMaxZ = Math.max(a[2], b[2], c[2]);
          const dx = p[0] < tMinX ? tMinX - p[0] : p[0] > tMaxX ? p[0] - tMaxX : 0;
          const dy = p[1] < tMinY ? tMinY - p[1] : p[1] > tMaxY ? p[1] - tMaxY : 0;
          const dz = p[2] < tMinZ ? tMinZ - p[2] : p[2] > tMaxZ ? p[2] - tMaxZ : 0;
          if (dx * dx + dy * dy + dz * dz >= bestDistSq) continue;
        }
        const res = closestPointOnTriangle(p, a, b, c);
        if (res.distSq < bestDistSq) {
          bestDistSq = res.distSq;
          bestHit = {
            faceId: face.id,
            point: res.point,
            barycentric: res.barycentric,
          };
        }
      }
    }
    return bestHit;
  }

  raycastLocal(
    originInput: Vec3Input,
    directionInput: Vec3Input,
    maxDistance = Infinity,
  ): EditableMeshRaycastHit | null {
    this.assertAlive();
    const origin = assertFiniteVec3(toVec3(originInput), "origin");
    const rawDir = assertFiniteVec3(toVec3(directionInput), "direction");
    const dirLen = Math.hypot(rawDir[0], rawDir[1], rawDir[2]);
    if (dirLen <= 1e-8) return null;
    if (maxDistance < 0 || Number.isNaN(maxDistance)) return null;
    const invLen = 1 / dirLen;
    const dir: Vec3 = [rawDir[0] * invLen, rawDir[1] * invLen, rawDir[2] * invLen];
    const invDir: Vec3 = [
      Math.abs(dir[0]) > 1e-12 ? 1 / dir[0] : Infinity,
      Math.abs(dir[1]) > 1e-12 ? 1 / dir[1] : Infinity,
      Math.abs(dir[2]) > 1e-12 ? 1 / dir[2] : Infinity,
    ];

    // Fast whole-mesh AABB slab early-reject before scanning faces.
    if (this.faces.size === 0) return null;
    const bounds = this.getBounds();
    if (!intersectRayAabb(origin, invDir, bounds.min, bounds.max, maxDistance)) {
      return null;
    }

    let bestHit: EditableMeshRaycastHit | null = null;
    let bestT = maxDistance;

    for (const face of this.faces.values()) {
      const n = face.vertices.length;
      if (n < 3) continue;
      const a = this.vertices.get(face.vertices[0]);
      if (!a) continue;
      for (let i = 1; i < n - 1; i += 1) {
        const b = this.vertices.get(face.vertices[i]);
        const c = this.vertices.get(face.vertices[i + 1]);
        if (!b || !c) continue;
        const hit = intersectRayTriangle(origin, dir, a, b, c);
        if (hit && hit.t < bestT) {
          bestT = hit.t;
          bestHit = {
            faceId: face.id,
            point: [
              origin[0] + dir[0] * hit.t,
              origin[1] + dir[1] * hit.t,
              origin[2] + dir[2] * hit.t,
            ],
            barycentric: [clampUnit(1 - hit.u - hit.v), hit.u, hit.v],
            distance: hit.t,
          };
        }
      }
    }
    return bestHit;
  }

  // --- Bones & Skinning (Studio 0.751) ---

  addBone(parentBoneId = 0): number {
    this.assertAlive();
    this.assertMutableTopology("addBone");
    if (parentBoneId !== 0 && !this.bones.has(parentBoneId)) {
      throw new Error(`Unknown parent bone ID: ${parentBoneId}`);
    }
    const id = this.nextId++;
    this.bones.set(id, {
      id,
      name: `Bone_${id}`,
      parent: parentBoneId,
      cframe: identityCFrame(),
      isVirtual: false,
    });
    this.markDirty();
    return id;
  }

  removeBone(boneId: number): boolean {
    this.assertAlive();
    this.assertMutableTopology("removeBone");
    if (!this.bones.delete(boneId)) return false;
    for (const bone of this.bones.values()) {
      if (bone.parent === boneId) bone.parent = 0;
    }
    for (const [vid, bIds] of this.vertexBones.entries()) {
      const weights = this.vertexBoneWeights.get(vid);
      const nextIds: number[] = [];
      const nextWeights: number[] = [];
      for (let i = 0; i < bIds.length; i += 1) {
        if (bIds[i] !== boneId) {
          nextIds.push(bIds[i]);
          if (weights && i < weights.length) nextWeights.push(weights[i]);
        }
      }
      this.vertexBones.set(vid, nextIds);
      if (weights) this.vertexBoneWeights.set(vid, nextWeights);
    }
    for (const pose of this.facsPoses.values()) {
      pose.delete(boneId);
    }
    for (const pose of this.facsCorrectivePoses.values()) {
      pose.delete(boneId);
    }
    this.markDirty();
    return true;
  }

  getBones(): number[] {
    this.assertAlive();
    return Array.from(this.bones.keys());
  }

  getBoneByName(name: string): number {
    this.assertAlive();
    for (const bone of this.bones.values()) {
      if (bone.name === name) return bone.id;
    }
    return 0;
  }

  getBoneName(boneId: number): string {
    this.assertAlive();
    const bone = this.bones.get(boneId);
    if (!bone) throw new Error(`Unknown bone ID: ${boneId}`);
    return bone.name;
  }

  setBoneName(boneId: number, name: string): void {
    this.assertAlive();
    const bone = this.bones.get(boneId);
    if (!bone) throw new Error(`Unknown bone ID: ${boneId}`);
    bone.name = String(name);
    this.markDirty();
  }

  getBoneParent(boneId: number): number {
    this.assertAlive();
    const bone = this.bones.get(boneId);
    if (!bone) throw new Error(`Unknown bone ID: ${boneId}`);
    return bone.parent;
  }

  setBoneParent(boneId: number, parentId: number): void {
    this.assertAlive();
    const bone = this.bones.get(boneId);
    if (!bone) throw new Error(`Unknown bone ID: ${boneId}`);
    if (parentId !== 0) {
      if (!this.bones.has(parentId)) {
        throw new Error(`Unknown parent bone ID: ${parentId}`);
      }
      // Cycle check: walk ancestors of parentId.
      let cur = parentId;
      while (cur !== 0) {
        if (cur === boneId) {
          throw new Error(`setBoneParent would create a cycle (${boneId} -> ${parentId})`);
        }
        cur = this.bones.get(cur)?.parent ?? 0;
      }
    }
    bone.parent = parentId;
    this.markDirty();
  }

  getBoneCFrame(boneId: number): CFrameTuple {
    this.assertAlive();
    const bone = this.bones.get(boneId);
    if (!bone) throw new Error(`Unknown bone ID: ${boneId}`);
    return [...bone.cframe] as CFrameTuple;
  }

  setBoneCFrame(boneId: number, cframe: readonly number[]): void {
    this.assertAlive();
    const bone = this.bones.get(boneId);
    if (!bone) throw new Error(`Unknown bone ID: ${boneId}`);
    bone.cframe = normalizeCFrame(cframe);
    this.markDirty();
  }

  getBoneIsVirtual(boneId: number): boolean {
    this.assertAlive();
    const bone = this.bones.get(boneId);
    if (!bone) throw new Error(`Unknown bone ID: ${boneId}`);
    return bone.isVirtual;
  }

  setBoneIsVirtual(boneId: number, isVirtual: boolean): void {
    this.assertAlive();
    const bone = this.bones.get(boneId);
    if (!bone) throw new Error(`Unknown bone ID: ${boneId}`);
    bone.isVirtual = Boolean(isVirtual);
    this.markDirty();
  }

  getVertexBones(vertexId: number): number[] {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    return [...(this.vertexBones.get(vertexId) ?? [])];
  }

  setVertexBones(vertexId: number, boneIds: readonly number[]): void {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    if (boneIds.length > 4) {
      throw new RangeError(`A vertex can be bound to at most 4 bones, got ${boneIds.length}`);
    }
    for (const bid of boneIds) {
      if (!this.bones.has(bid)) {
        throw new Error(`Unknown bone ID: ${bid}`);
      }
    }
    this.vertexBones.set(vertexId, Array.from(boneIds));
    this.markDirty();
  }

  getVertexBoneWeights(vertexId: number): number[] {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    return [...(this.vertexBoneWeights.get(vertexId) ?? [])];
  }

  setVertexBoneWeights(vertexId: number, weights: readonly number[]): void {
    this.assertAlive();
    if (!this.vertices.has(vertexId)) throw new Error(`Unknown vertex ID: ${vertexId}`);
    if (weights.length > 4) {
      throw new RangeError(`A vertex can have at most 4 bone weights, got ${weights.length}`);
    }
    const clamped = weights.map((w) => {
      if (!Number.isFinite(w)) throw new RangeError(`Bone weight must be finite, got ${w}`);
      return clampUnit(w);
    });
    this.vertexBoneWeights.set(vertexId, clamped);
    this.markDirty();
  }

  /** Normalize every vertex's skinning weights to sum to 1.0 (returns count of vertices normalized). */
  normalizeBoneWeights(): number {
    this.assertAlive();
    let count = 0;
    for (const [vid, weights] of this.vertexBoneWeights.entries()) {
      if (weights.length === 0) continue;
      let sum = 0;
      for (let i = 0; i < weights.length; i += 1) sum += weights[i];
      if (sum <= 1e-8) {
        const uniform = 1 / weights.length;
        for (let i = 0; i < weights.length; i += 1) weights[i] = uniform;
      } else {
        const inv = 1 / sum;
        for (let i = 0; i < weights.length; i += 1) weights[i] *= inv;
      }
      this.vertexBoneWeights.set(vid, weights);
      count += 1;
    }
    if (count > 0) this.markDirty();
    return count;
  }

  // --- Batch APIs (Studio 0.751) ---

  batchAdd(attribute: MeshAttributeValue, values: readonly unknown[]): number[] {
    this.assertAlive();
    const attr = resolveMeshAttribute(attribute);
    const ids: number[] = [];
    for (const val of values) {
      switch (attr) {
        case MeshAttribute.Vertex:
          ids.push(this.addVertex(val as Vec3Input));
          break;
        case MeshAttribute.Normal:
          ids.push(this.addNormal(val as Vec3Input));
          break;
        case MeshAttribute.UV:
          ids.push(this.addUV(val as Vec2Input));
          break;
        case MeshAttribute.Color:
          ids.push(this.addColor(val as RgbaInput));
          break;
        case MeshAttribute.Face:
          ids.push(this.addFace(val as readonly number[]));
          break;
        default:
          throw new Error(`Unsupported MeshAttribute for batchAdd: ${attr}`);
      }
    }
    return ids;
  }

  batchRemove(ids: readonly number[]): void {
    this.assertAlive();
    this.assertMutableTopology("batchRemove");
    for (const id of ids) {
      if (this.faces.has(id)) {
        this.removeFace(id);
      } else if (this.bones.has(id)) {
        this.removeBone(id);
      }
    }
  }

  batchGetValues(ids: readonly number[]): Array<Vec3 | Vec2 | RgbaTuple | number[] | null> {
    this.assertAlive();
    return ids.map((id) => {
      if (this.vertices.has(id)) return this.getPosition(id);
      if (this.normals.has(id)) return this.getNormal(id);
      if (this.uvs.has(id)) return this.getUV(id);
      if (this.colors.has(id)) return this.getColor(id);
      if (this.faces.has(id)) return this.getFaceVertices(id);
      return null;
    });
  }

  batchSetValues(ids: readonly number[], values: readonly unknown[]): void {
    this.assertAlive();
    if (ids.length !== values.length) {
      throw new RangeError(
        `batchSetValues length mismatch: ${ids.length} ids vs ${values.length} values`,
      );
    }
    for (let i = 0; i < ids.length; i += 1) {
      const id = ids[i];
      const val = values[i];
      if (this.vertices.has(id)) {
        this.setPosition(id, val as Vec3Input);
      } else if (this.normals.has(id)) {
        this.setNormal(id, val as Vec3Input);
      } else if (this.uvs.has(id)) {
        this.setUV(id, val as Vec2Input);
      } else if (this.colors.has(id)) {
        this.setColor(id, val as RgbaInput);
      } else if (this.faces.has(id)) {
        this.setFaceVertices(id, val as readonly number[]);
      } else {
        throw new Error(`Unknown ID in batchSetValues: ${id}`);
      }
    }
  }

  batchGetFaceAttributes(faceIds: readonly number[], attribute: MeshAttributeValue): number[][] {
    this.assertAlive();
    const attr = resolveMeshAttribute(attribute);
    return faceIds.map((fid) => {
      switch (attr) {
        case MeshAttribute.Vertex:
          return this.getFaceVertices(fid);
        case MeshAttribute.Normal:
          return this.getFaceNormals(fid);
        case MeshAttribute.UV:
          return this.getFaceUVs(fid);
        case MeshAttribute.Color:
          return this.getFaceColors(fid);
        default:
          throw new Error(`Unsupported face attribute: ${attr}`);
      }
    });
  }

  batchSetFaceAttributes(
    faceIds: readonly number[],
    attribute: MeshAttributeValue,
    attrIdsList: readonly (readonly number[])[],
  ): void {
    this.assertAlive();
    if (faceIds.length !== attrIdsList.length) {
      throw new RangeError(
        `batchSetFaceAttributes length mismatch: ${faceIds.length} vs ${attrIdsList.length}`,
      );
    }
    const attr = resolveMeshAttribute(attribute);
    for (let i = 0; i < faceIds.length; i += 1) {
      const fid = faceIds[i];
      const list = attrIdsList[i];
      switch (attr) {
        case MeshAttribute.Vertex:
          this.setFaceVertices(fid, list);
          break;
        case MeshAttribute.Normal:
          this.setFaceNormals(fid, list);
          break;
        case MeshAttribute.UV:
          this.setFaceUVs(fid, list);
          break;
        case MeshAttribute.Color:
          this.setFaceColors(fid, list);
          break;
        default:
          throw new Error(`Unsupported face attribute: ${attr}`);
      }
    }
  }

  batchGetVertexAttributes(vertexIds: readonly number[], attribute: MeshAttributeValue): number[][] {
    this.assertAlive();
    const attr = resolveMeshAttribute(attribute);
    return vertexIds.map((vid) => {
      switch (attr) {
        case MeshAttribute.Normal:
          return this.getVertexNormals(vid);
        case MeshAttribute.UV:
          return this.getVertexUVs(vid);
        case MeshAttribute.Color:
          return this.getVertexColors(vid);
        case MeshAttribute.Face:
          return this.getVertexFaces(vid);
        default:
          throw new Error(`Unsupported vertex attribute: ${attr}`);
      }
    });
  }

  batchGetVertexFaceAttributes(
    vertexIds: readonly number[],
    faceIds: readonly number[],
    attribute: MeshAttributeValue,
  ): number[] {
    this.assertAlive();
    if (vertexIds.length !== faceIds.length) {
      throw new RangeError(
        `batchGetVertexFaceAttributes length mismatch: ${vertexIds.length} vs ${faceIds.length}`,
      );
    }
    const attr = resolveMeshAttribute(attribute);
    const out: number[] = [];
    for (let i = 0; i < vertexIds.length; i += 1) {
      switch (attr) {
        case MeshAttribute.Normal:
          out.push(this.getVertexFaceNormal(vertexIds[i], faceIds[i]));
          break;
        case MeshAttribute.UV:
          out.push(this.getVertexFaceUV(vertexIds[i], faceIds[i]));
          break;
        case MeshAttribute.Color:
          out.push(this.getVertexFaceColor(vertexIds[i], faceIds[i]));
          break;
        default:
          throw new Error(`Unsupported vertex-face attribute: ${attr}`);
      }
    }
    return out;
  }

  batchSetVertexFaceAttributes(
    vertexIds: readonly number[],
    faceIds: readonly number[],
    attribute: MeshAttributeValue,
    attrIds: readonly number[],
  ): void {
    this.assertAlive();
    if (vertexIds.length !== faceIds.length || vertexIds.length !== attrIds.length) {
      throw new RangeError(`batchSetVertexFaceAttributes length mismatch`);
    }
    const attr = resolveMeshAttribute(attribute);
    for (let i = 0; i < vertexIds.length; i += 1) {
      switch (attr) {
        case MeshAttribute.Normal:
          this.setVertexFaceNormal(vertexIds[i], faceIds[i], attrIds[i]);
          break;
        case MeshAttribute.UV:
          this.setVertexFaceUV(vertexIds[i], faceIds[i], attrIds[i]);
          break;
        case MeshAttribute.Color:
          this.setVertexFaceColor(vertexIds[i], faceIds[i], attrIds[i]);
          break;
        default:
          throw new Error(`Unsupported vertex-face attribute: ${attr}`);
      }
    }
  }

  idDebugString(id: number): string {
    if (this.vertices.has(id)) return `Vertex#${id}`;
    if (this.faces.has(id)) return `Face#${id}`;
    if (this.normals.has(id)) return `Normal#${id}`;
    if (this.uvs.has(id)) return `UV#${id}`;
    if (this.colors.has(id)) return `Color#${id}`;
    if (this.bones.has(id)) return `Bone#${id}`;
    return `Unknown#${id}`;
  }

  getVertexCount(): number {
    this.assertAlive();
    return this.vertices.size;
  }

  getFaceCount(): number {
    this.assertAlive();
    return this.faces.size;
  }

  getTriangleCount(): number {
    this.assertAlive();
    let count = 0;
    for (const face of this.faces.values()) {
      if (face.vertices.length >= 3) count += face.vertices.length - 2;
    }
    return count;
  }

  clone(options: EditableMeshOptions = {}, newId = 0): EditableMesh {
    this.assertAlive();
    const copy = new EditableMesh(
      { fixedSize: false, label: options.label ?? this.label },
      newId,
    );
    const vMap = new Map<number, number>();
    const nMap = new Map<number, number>();
    const uMap = new Map<number, number>();
    const cMap = new Map<number, number>();

    for (const [vid, pos] of this.vertices.entries()) {
      vMap.set(vid, copy.addVertex(pos));
    }
    for (const [nid, n] of this.normals.entries()) {
      nMap.set(nid, copy.addNormal(n));
    }
    for (const [uid, uv] of this.uvs.entries()) {
      uMap.set(uid, copy.addUV(uv));
    }
    for (const [cid, c] of this.colors.entries()) {
      cMap.set(cid, copy.addColor(c));
    }
    for (const f of this.faces.values()) {
      const fid = copy.addFace(f.vertices.map((v) => vMap.get(v) ?? v));
      if (f.normals.some((id) => id !== 0)) {
        copy.setFaceNormals(
          fid,
          f.normals.map((id) => (id !== 0 ? (nMap.get(id) ?? 0) : 0)),
        );
      }
      if (f.uvs.some((id) => id !== 0)) {
        copy.setFaceUVs(
          fid,
          f.uvs.map((id) => (id !== 0 ? (uMap.get(id) ?? 0) : 0)),
        );
      }
      if (f.colors.some((id) => id !== 0)) {
        copy.setFaceColors(
          fid,
          f.colors.map((id) => (id !== 0 ? (cMap.get(id) ?? 0) : 0)),
        );
      }
    }

    const bMap = new Map<number, number>();
    for (const [bid, bone] of this.bones.entries()) {
      const newBid = copy.addBone(0);
      bMap.set(bid, newBid);
      copy.setBoneName(newBid, bone.name);
      copy.setBoneCFrame(newBid, bone.cframe);
      copy.setBoneIsVirtual(newBid, bone.isVirtual);
    }
    for (const [bid, bone] of this.bones.entries()) {
      if (bone.parent !== 0) {
        const newBid = bMap.get(bid);
        const newParent = bMap.get(bone.parent);
        if (newBid !== undefined && newParent !== undefined) {
          copy.setBoneParent(newBid, newParent);
        }
      }
    }
    for (const [vid, vBones] of this.vertexBones.entries()) {
      const newVid = vMap.get(vid);
      if (newVid !== undefined && vBones.length > 0) {
        copy.setVertexBones(
          newVid,
          vBones.map((b) => bMap.get(b) ?? b),
        );
      }
    }
    for (const [vid, vWeights] of this.vertexBoneWeights.entries()) {
      const newVid = vMap.get(vid);
      if (newVid !== undefined && vWeights.length > 0) {
        copy.setVertexBoneWeights(newVid, vWeights);
      }
    }
    for (const [poseName, poseMap] of this.facsPoses.entries()) {
      const bIds: number[] = [];
      const cfs: CFrameTuple[] = [];
      for (const [bid, cf] of poseMap.entries()) {
        bIds.push(bMap.get(bid) ?? bid);
        cfs.push(cf);
      }
      copy.setFacsPose(poseName, bIds, cfs);
    }
    for (const [corrName, poseMap] of this.facsCorrectivePoses.entries()) {
      const bIds: number[] = [];
      const cfs: CFrameTuple[] = [];
      for (const [bid, cf] of poseMap.entries()) {
        bIds.push(bMap.get(bid) ?? bid);
        cfs.push(cf);
      }
      copy.setFacsCorrectivePose(corrName, bIds, cfs);
    }

    if (options.fixedSize ?? options.FixedSize ?? this.fixedSizeFlag) {
      copy.freezeTopology();
    }
    return copy;
  }

  getVertices(): number[] {
    this.assertAlive();
    return Array.from(this.vertices.keys());
  }

  getFaceIds(): number[] {
    this.assertAlive();
    return Array.from(this.faces.keys());
  }

  getTriangles(): number[] {
    this.assertAlive();
    return Array.from(this.faces.keys());
  }

  getFaces(): EditableMeshFace[] {
    this.assertAlive();
    return Array.from(this.faces.values()).map((f) => ({
      id: f.id,
      vertices: [...f.vertices],
      normals: [...f.normals],
      uvs: [...f.uvs],
      colors: [...f.colors],
    }));
  }

  getNormals(): number[] {
    this.assertAlive();
    return Array.from(this.normals.keys());
  }

  getUVs(): number[] {
    this.assertAlive();
    return Array.from(this.uvs.keys());
  }

  getColors(): number[] {
    this.assertAlive();
    return Array.from(this.colors.keys());
  }

  getBounds(): EditableMeshBounds {
    this.assertAlive();
    if (this.cachedBounds) {
      const b = this.cachedBounds;
      return {
        min: [b.min[0], b.min[1], b.min[2]],
        max: [b.max[0], b.max[1], b.max[2]],
        center: [b.center[0], b.center[1], b.center[2]],
        size: [b.size[0], b.size[1], b.size[2]],
      };
    }
    if (this.vertices.size === 0) {
      return {
        min: [0, 0, 0],
        max: [0, 0, 0],
        center: [0, 0, 0],
        size: [0, 0, 0],
      };
    }

    let minX = Infinity;
    let minY = Infinity;
    let minZ = Infinity;
    let maxX = -Infinity;
    let maxY = -Infinity;
    let maxZ = -Infinity;

    for (const p of this.vertices.values()) {
      if (p[0] < minX) minX = p[0];
      if (p[1] < minY) minY = p[1];
      if (p[2] < minZ) minZ = p[2];
      if (p[0] > maxX) maxX = p[0];
      if (p[1] > maxY) maxY = p[1];
      if (p[2] > maxZ) maxZ = p[2];
    }

    const bounds: EditableMeshBounds = {
      min: [minX, minY, minZ],
      max: [maxX, maxY, maxZ],
      center: [(minX + maxX) * 0.5, (minY + maxY) * 0.5, (minZ + maxZ) * 0.5],
      size: [maxX - minX, maxY - minY, maxZ - minZ],
    };
    this.cachedBounds = bounds;
    return {
      min: [...bounds.min] as Vec3,
      max: [...bounds.max] as Vec3,
      center: [...bounds.center] as Vec3,
      size: [...bounds.size] as Vec3,
    };
  }

  getCenter(): Vec3 {
    return this.getBounds().center;
  }

  getSize(): Vec3 {
    return this.getBounds().size;
  }

  /**
   * Build packed WebGL2 VBO/IBO typed arrays.
   * Deduplicates identical (vertexId, normalId, uvId, colorId) corners so
   * smooth shading shares vertices while hard edges or UV seams split cleanly.
   * Automatically fans n-gon faces into triangles.
   */
  buildGlBuffers(options: { includeTangents?: boolean } = {}): EditableMeshGlBuffers {
    this.assertAlive();
    let totalTriangles = 0;
    for (const face of this.faces.values()) {
      if (face.vertices.length >= 3) {
        totalTriangles += face.vertices.length - 2;
      }
    }
    if (totalTriangles === 0) {
      return {
        positions: new Float32Array(0),
        normals: new Float32Array(0),
        uvs: new Float32Array(0),
        colors: new Float32Array(0),
        indices: new Uint32Array(0),
        vertexCount: 0,
        triangleCount: 0,
      };
    }

    const hasBones = this.bones.size > 0 && this.vertexBones.size > 0;
    const boneIndexLookup = new Map<number, number>();
    if (hasBones) {
      let bIdx = 0;
      for (const bid of this.bones.keys()) {
        boneIndexLookup.set(bid, bIdx++);
      }
    }

    let capacity = Math.max(16, this.vertices.size);
    let vertexCount = 0;
    let positions = new Float32Array(capacity * 3);
    let normals = new Float32Array(capacity * 3);
    let uvs = new Float32Array(capacity * 2);
    let colors = new Float32Array(capacity * 4);
    let boneIndices = hasBones ? new Uint16Array(capacity * 4) : null;
    let boneWeights = hasBones ? new Float32Array(capacity * 4) : null;
    const indices = new Uint32Array(totalTriangles * 3);
    // Numeric per-vertex corner buckets: avoids allocating a template string per corner.
    // Each bucket stores quadruples [nid, uid, cid, packedIdx].
    const cornerBuckets = new Map<number, number[]>();

    const growBuffers = (): void => {
      const nextCap = capacity * 2;
      const nextPos = new Float32Array(nextCap * 3);
      nextPos.set(positions);
      positions = nextPos;
      const nextNorm = new Float32Array(nextCap * 3);
      nextNorm.set(normals);
      normals = nextNorm;
      const nextUv = new Float32Array(nextCap * 2);
      nextUv.set(uvs);
      uvs = nextUv;
      const nextCol = new Float32Array(nextCap * 4);
      nextCol.set(colors);
      colors = nextCol;
      if (boneIndices && boneWeights) {
        const nextBi = new Uint16Array(nextCap * 4);
        nextBi.set(boneIndices);
        boneIndices = nextBi;
        const nextBw = new Float32Array(nextCap * 4);
        nextBw.set(boneWeights);
        boneWeights = nextBw;
      }
      capacity = nextCap;
    };

    const emitCorner = (face: EditableMeshFace, cornerIdx: number, flatNormal: Vec3 | null): number => {
      const vid = face.vertices[cornerIdx];
      const rawNid = face.normals[cornerIdx] ?? 0;
      // When no explicit normal is assigned, use -face.id so flat-shaded faces
      // get their true geometric normal without bleeding across hard edges.
      const nidKey = rawNid !== 0 ? rawNid : -face.id;
      const uid = face.uvs[cornerIdx] ?? 0;
      const cid = face.colors[cornerIdx] ?? 0;

      let bucket = cornerBuckets.get(vid);
      if (bucket) {
        for (let k = 0; k < bucket.length; k += 4) {
          if (bucket[k] === nidKey && bucket[k + 1] === uid && bucket[k + 2] === cid) {
            return bucket[k + 3];
          }
        }
      } else {
        bucket = [];
        cornerBuckets.set(vid, bucket);
      }

      if (vertexCount >= capacity) {
        growBuffers();
      }
      const packedIdx = vertexCount++;
      bucket.push(nidKey, uid, cid, packedIdx);

      const p = this.vertices.get(vid) ?? [0, 0, 0];
      const n = rawNid !== 0 ? this.normals.get(rawNid) : flatNormal ?? undefined;
      const u = uid !== 0 ? this.uvs.get(uid) : undefined;
      const c = cid !== 0 ? this.colors.get(cid) : undefined;

      const p3 = packedIdx * 3;
      positions[p3] = p[0];
      positions[p3 + 1] = p[1];
      positions[p3 + 2] = p[2];
      if (n) {
        normals[p3] = n[0];
        normals[p3 + 1] = n[1];
        normals[p3 + 2] = n[2];
      } else {
        normals[p3] = 0;
        normals[p3 + 1] = 1;
        normals[p3 + 2] = 0;
      }

      const p2 = packedIdx * 2;
      if (u) {
        uvs[p2] = u[0];
        uvs[p2 + 1] = u[1];
      } else {
        uvs[p2] = 0;
        uvs[p2 + 1] = 0;
      }

      const p4 = packedIdx * 4;
      if (c) {
        colors[p4] = c[0];
        colors[p4 + 1] = c[1];
        colors[p4 + 2] = c[2];
        colors[p4 + 3] = c[3];
      } else {
        colors[p4] = 1;
        colors[p4 + 1] = 1;
        colors[p4 + 2] = 1;
        colors[p4 + 3] = 1;
      }
      if (boneIndices && boneWeights) {
        const vb = this.vertexBones.get(vid);
        const vw = this.vertexBoneWeights.get(vid);
        if (vb && vb.length > 0) {
          let wSum = 0;
          const count = Math.min(4, vb.length);
          for (let j = 0; j < count; j += 1) {
            boneIndices[p4 + j] = boneIndexLookup.get(vb[j]) ?? 0;
            const w = vw && j < vw.length ? vw[j] : 1 / count;
            boneWeights[p4 + j] = w;
            wSum += w;
          }
          if (wSum > 1e-6) {
            const invW = 1 / wSum;
            for (let j = 0; j < count; j += 1) {
              boneWeights[p4 + j] *= invW;
            }
          }
        }
      }
      return packedIdx;
    };

    let writeIdx = 0;
    for (const face of this.faces.values()) {
      const n = face.vertices.length;
      if (n < 3) continue;
      let flatNormal: Vec3 | null = null;
      if (face.normals.some((nid) => nid === 0)) {
        flatNormal = normalizeVec3(this.computeFaceAreaNormal(face));
      }
      const i0 = emitCorner(face, 0, flatNormal);
      for (let i = 1; i < n - 1; i += 1) {
        indices[writeIdx++] = i0;
        indices[writeIdx++] = emitCorner(face, i, flatNormal);
        indices[writeIdx++] = emitCorner(face, i + 1, flatNormal);
      }
    }

    const result: EditableMeshGlBuffers = {
      positions: vertexCount === capacity ? positions : positions.slice(0, vertexCount * 3),
      normals: vertexCount === capacity ? normals : normals.slice(0, vertexCount * 3),
      uvs: vertexCount === capacity ? uvs : uvs.slice(0, vertexCount * 2),
      colors: vertexCount === capacity ? colors : colors.slice(0, vertexCount * 4),
      indices,
      vertexCount,
      triangleCount: totalTriangles,
    };
    if (boneIndices && boneWeights) {
      result.boneIndices =
        vertexCount === capacity ? boneIndices : boneIndices.slice(0, vertexCount * 4);
      result.boneWeights =
        vertexCount === capacity ? boneWeights : boneWeights.slice(0, vertexCount * 4);
    }
    if (options.includeTangents) {
      result.tangents = this.computeTangents(result);
    }
    return result;
  }

  // --- FACS Facial Poses (Studio 0.751) ---

  getFacsPoses(): string[] {
    this.assertAlive();
    return Array.from(this.facsPoses.keys());
  }

  getFacsPose(poseName: string): EditableMeshFacsPose | null {
    this.assertAlive();
    const pose = this.facsPoses.get(poseName);
    if (!pose) return null;
    const boneIds: number[] = [];
    const cframes: CFrameTuple[] = [];
    for (const [bid, cf] of pose.entries()) {
      boneIds.push(bid);
      cframes.push([...cf] as CFrameTuple);
    }
    return { boneIds, cframes };
  }

  setFacsPose(
    poseName: string,
    boneIds: readonly number[],
    cframes: readonly (readonly number[])[],
  ): void {
    this.assertAlive();
    if (boneIds.length !== cframes.length) {
      throw new RangeError(
        `setFacsPose length mismatch: ${boneIds.length} boneIds vs ${cframes.length} cframes`,
      );
    }
    const map = new Map<number, CFrameTuple>();
    for (let i = 0; i < boneIds.length; i += 1) {
      const bid = boneIds[i];
      if (!this.bones.has(bid)) {
        throw new Error(`Unknown bone ID in setFacsPose: ${bid}`);
      }
      map.set(bid, normalizeCFrame(cframes[i]));
    }
    this.facsPoses.set(String(poseName), map);
    this.markDirty();
  }

  setFacsBonePose(poseName: string, boneId: number, cframe: readonly number[]): void {
    this.assertAlive();
    if (!this.bones.has(boneId)) {
      throw new Error(`Unknown bone ID in setFacsBonePose: ${boneId}`);
    }
    const key = String(poseName);
    let map = this.facsPoses.get(key);
    if (!map) {
      map = new Map<number, CFrameTuple>();
      this.facsPoses.set(key, map);
    }
    map.set(boneId, normalizeCFrame(cframe));
    this.markDirty();
  }

  getFacsCorrectivePoses(): string[] {
    this.assertAlive();
    return Array.from(this.facsCorrectivePoses.keys());
  }

  getFacsCorrectivePose(poseNames: string | readonly string[]): EditableMeshFacsPose | null {
    this.assertAlive();
    const key = Array.isArray(poseNames) ? poseNames.join("+") : String(poseNames);
    const pose = this.facsCorrectivePoses.get(key);
    if (!pose) return null;
    const boneIds: number[] = [];
    const cframes: CFrameTuple[] = [];
    for (const [bid, cf] of pose.entries()) {
      boneIds.push(bid);
      cframes.push([...cf] as CFrameTuple);
    }
    return { boneIds, cframes };
  }

  setFacsCorrectivePose(
    poseNames: string | readonly string[],
    boneIds: readonly number[],
    cframes: readonly (readonly number[])[],
  ): void {
    this.assertAlive();
    if (boneIds.length !== cframes.length) {
      throw new RangeError(
        `setFacsCorrectivePose length mismatch: ${boneIds.length} boneIds vs ${cframes.length} cframes`,
      );
    }
    const key = Array.isArray(poseNames) ? poseNames.join("+") : String(poseNames);
    const map = new Map<number, CFrameTuple>();
    for (let i = 0; i < boneIds.length; i += 1) {
      const bid = boneIds[i];
      if (!this.bones.has(bid)) {
        throw new Error(`Unknown bone ID in setFacsCorrectivePose: ${bid}`);
      }
      map.set(bid, normalizeCFrame(cframes[i]));
    }
    this.facsCorrectivePoses.set(key, map);
    this.markDirty();
  }

  /** Approximate memory footprint of this EditableMesh in bytes. */
  getMemoryUsageBytes(): number {
    let skinBytes = 0;
    for (const vb of this.vertexBones.values()) skinBytes += vb.length * 8 + 16;
    for (const vw of this.vertexBoneWeights.values()) skinBytes += vw.length * 8 + 16;
    let facsBytes = 0;
    for (const pose of this.facsPoses.values()) facsBytes += pose.size * 104 + 32;
    for (const pose of this.facsCorrectivePoses.values()) facsBytes += pose.size * 104 + 32;
    return (
      this.vertices.size * 24 +
      this.normals.size * 24 +
      this.uvs.size * 16 +
      this.colors.size * 32 +
      this.faces.size * 96 +
      this.bones.size * 128 +
      skinBytes +
      facsBytes
    );
  }

  /** Scale all vertex positions around an optional pivot (default origin). Safe on FixedSize meshes. */
  scaleVertices(scaleInput: Vec3Input | number, pivotInput?: Vec3Input): void {
    this.assertAlive();
    const s: Vec3 =
      typeof scaleInput === "number"
        ? [scaleInput, scaleInput, scaleInput]
        : toVec3(scaleInput);
    assertFiniteVec3(s, "scale");
    const p: Vec3 = pivotInput
      ? assertFiniteVec3(toVec3(pivotInput), "pivot")
      : [0, 0, 0];
    for (const [vid, pos] of this.vertices.entries()) {
      this.vertices.set(vid, [
        p[0] + (pos[0] - p[0]) * s[0],
        p[1] + (pos[1] - p[1]) * s[1],
        p[2] + (pos[2] - p[2]) * s[2],
      ]);
    }
    if (s[0] !== s[1] || s[1] !== s[2]) {
      // Non-uniform scale requires inverse-transpose normal transform.
      const invX = Math.abs(s[0]) > 1e-8 ? 1 / s[0] : 0;
      const invY = Math.abs(s[1]) > 1e-8 ? 1 / s[1] : 0;
      const invZ = Math.abs(s[2]) > 1e-8 ? 1 / s[2] : 0;
      for (const [nid, n] of this.normals.entries()) {
        this.normals.set(nid, normalizeVec3([n[0] * invX, n[1] * invY, n[2] * invZ]));
      }
    }
    if (s[0] * s[1] * s[2] < 0) {
      // Negative determinant flips handedness/winding.
      for (const face of this.faces.values()) {
        face.vertices.reverse();
        face.normals.reverse();
        face.uvs.reverse();
        face.colors.reverse();
      }
    }
    this.markDirty();
  }

  /** Translate all vertices so the mesh bounding-box center lies at origin. */
  centerOrigin(): Vec3 {
    this.assertAlive();
    const center = this.getCenter();
    if (center[0] !== 0 || center[1] !== 0 || center[2] !== 0) {
      this.transformVertices([-center[0], -center[1], -center[2], 1, 0, 0, 0, 1, 0, 0, 0, 1]);
    }
    return center;
  }

  /**
   * Apply a 12-component CFrame [px, py, pz, r00..r22] to all vertex positions
   * and rotate all stored normals (safe even on FixedSize meshes).
   */
  transformVertices(cframe: readonly number[]): void {
    this.assertAlive();
    const cf = normalizeCFrame(cframe);
    const [px, py, pz, r00, r01, r02, r10, r11, r12, r20, r21, r22] = cf;
    for (const [vid, pos] of this.vertices.entries()) {
      const x = pos[0];
      const y = pos[1];
      const z = pos[2];
      this.vertices.set(vid, [
        px + r00 * x + r01 * y + r02 * z,
        py + r10 * x + r11 * y + r12 * z,
        pz + r20 * x + r21 * y + r22 * z,
      ]);
    }
    for (const [nid, n] of this.normals.entries()) {
      const x = n[0];
      const y = n[1];
      const z = n[2];
      this.normals.set(
        nid,
        normalizeVec3([
          r00 * x + r01 * y + r02 * z,
          r10 * x + r11 * y + r12 * z,
          r20 * x + r21 * y + r22 * z,
        ]),
      );
    }
    this.markDirty();
  }

  /** Flip vertex/attribute winding order on every face (safe on FixedSize meshes). */
  reverseWinding(): void {
    this.assertAlive();
    for (const face of this.faces.values()) {
      face.vertices.reverse();
      face.normals.reverse();
      face.uvs.reverse();
      face.colors.reverse();
    }
    for (const [nid, n] of this.normals.entries()) {
      this.normals.set(nid, [-n[0], -n[1], -n[2]]);
    }
    this.markDirty();
  }

  /** Total surface area across all triangulated faces in stud^2. */
  computeSurfaceArea(): number {
    this.assertAlive();
    let total = 0;
    for (const face of this.faces.values()) {
      const n = face.vertices.length;
      if (n < 3) continue;
      const p0 = this.vertices.get(face.vertices[0]);
      if (!p0) continue;
      for (let i = 1; i < n - 1; i += 1) {
        const p1 = this.vertices.get(face.vertices[i]);
        const p2 = this.vertices.get(face.vertices[i + 1]);
        if (!p1 || !p2) continue;
        const e1x = p1[0] - p0[0];
        const e1y = p1[1] - p0[1];
        const e1z = p1[2] - p0[2];
        const e2x = p2[0] - p0[0];
        const e2y = p2[1] - p0[1];
        const e2z = p2[2] - p0[2];
        const cx = e1y * e2z - e1z * e2y;
        const cy = e1z * e2x - e1x * e2z;
        const cz = e1x * e2y - e1y * e2x;
        total += 0.5 * Math.hypot(cx, cy, cz);
      }
    }
    return total;
  }

  /** Signed volume of a closed mesh in stud^3 (negative indicates inverted winding). */
  computeSignedVolume(): number {
    this.assertAlive();
    let vol6 = 0;
    for (const face of this.faces.values()) {
      const n = face.vertices.length;
      if (n < 3) continue;
      const p0 = this.vertices.get(face.vertices[0]);
      if (!p0) continue;
      for (let i = 1; i < n - 1; i += 1) {
        const p1 = this.vertices.get(face.vertices[i]);
        const p2 = this.vertices.get(face.vertices[i + 1]);
        if (!p1 || !p2) continue;
        const cx = p1[1] * p2[2] - p1[2] * p2[1];
        const cy = p1[2] * p2[0] - p1[0] * p2[2];
        const cz = p1[0] * p2[1] - p1[1] * p2[0];
        vol6 += p0[0] * cx + p0[1] * cy + p0[2] * cz;
      }
    }
    return vol6 / 6;
  }

  /**
   * Compute per-packed-vertex Lengyel UV tangents (Float32Array of length vertexCount * 4:
   * [tx, ty, tz, handedness]) for the provided (or freshly built) GL buffers.
   */
  computeTangents(gl: EditableMeshGlBuffers = this.buildGlBuffers()): Float32Array {
    this.assertAlive();
    const vc = gl.vertexCount;
    const out = new Float32Array(vc * 4);
    if (vc === 0 || gl.triangleCount === 0) return out;

    const tan1 = new Float32Array(vc * 3);
    const tan2 = new Float32Array(vc * 3);
    const pos = gl.positions;
    const norm = gl.normals;
    const uvs = gl.uvs;
    const idx = gl.indices;

    for (let t = 0; t < gl.triangleCount; t += 1) {
      const i0 = idx[t * 3];
      const i1 = idx[t * 3 + 1];
      const i2 = idx[t * 3 + 2];

      const x1 = pos[i1 * 3] - pos[i0 * 3];
      const y1 = pos[i1 * 3 + 1] - pos[i0 * 3 + 1];
      const z1 = pos[i1 * 3 + 2] - pos[i0 * 3 + 2];
      const x2 = pos[i2 * 3] - pos[i0 * 3];
      const y2 = pos[i2 * 3 + 1] - pos[i0 * 3 + 1];
      const z2 = pos[i2 * 3 + 2] - pos[i0 * 3 + 2];

      const s1 = uvs[i1 * 2] - uvs[i0 * 2];
      const t1 = uvs[i1 * 2 + 1] - uvs[i0 * 2 + 1];
      const s2 = uvs[i2 * 2] - uvs[i0 * 2];
      const t2 = uvs[i2 * 2 + 1] - uvs[i0 * 2 + 1];

      const denom = s1 * t2 - s2 * t1;
      if (Math.abs(denom) <= 1e-8) continue;
      const r = 1 / denom;

      const sdirX = (t2 * x1 - t1 * x2) * r;
      const sdirY = (t2 * y1 - t1 * y2) * r;
      const sdirZ = (t2 * z1 - t1 * z2) * r;
      const tdirX = (s1 * x2 - s2 * x1) * r;
      const tdirY = (s1 * y2 - s2 * y1) * r;
      const tdirZ = (s1 * z2 - s2 * z1) * r;

      const tri = [i0, i1, i2];
      for (let k = 0; k < 3; k += 1) {
        const vi = tri[k] * 3;
        tan1[vi] += sdirX;
        tan1[vi + 1] += sdirY;
        tan1[vi + 2] += sdirZ;
        tan2[vi] += tdirX;
        tan2[vi + 1] += tdirY;
        tan2[vi + 2] += tdirZ;
      }
    }

    for (let i = 0; i < vc; i += 1) {
      const i3 = i * 3;
      const i4 = i * 4;
      const nx = norm[i3];
      const ny = norm[i3 + 1];
      const nz = norm[i3 + 2];
      const tx = tan1[i3];
      const ty = tan1[i3 + 1];
      const tz = tan1[i3 + 2];

      // Gram-Schmidt orthogonalize tangent against normal.
      const ndt = nx * tx + ny * ty + nz * tz;
      let ox = tx - nx * ndt;
      let oy = ty - ny * ndt;
      let oz = tz - nz * ndt;
      const len = Math.hypot(ox, oy, oz);
      if (len > 1e-8) {
        const inv = 1 / len;
        ox *= inv;
        oy *= inv;
        oz *= inv;
      } else {
        // Fallback orthogonal axis when UVs are degenerate.
        const ax = Math.abs(nx) < 0.9 ? 1 : 0;
        const ay = Math.abs(nx) < 0.9 ? 0 : 1;
        const cx = ny * 0 - nz * ay;
        const cy = nz * ax - nx * 0;
        const cz = nx * ay - ny * ax;
        const clen = Math.hypot(cx, cy, cz) || 1;
        ox = cx / clen;
        oy = cy / clen;
        oz = cz / clen;
      }

      // Handedness: sign(dot(cross(n, t), tan2))
      const bx = ny * oz - nz * oy;
      const by = nz * ox - nx * oz;
      const bz = nx * oy - ny * ox;
      const handedness = bx * tan2[i3] + by * tan2[i3 + 1] + bz * tan2[i3 + 2] < 0 ? -1 : 1;

      out[i4] = ox;
      out[i4 + 1] = oy;
      out[i4 + 2] = oz;
      out[i4 + 3] = handedness;
    }

    return out;
  }

  /**
   * Return open boundary edges ([vA, vB] pairs referenced by exactly 1 face).
   * An empty array indicates a watertight / closed edge manifold.
   */
  getBoundaryEdges(): Array<[number, number]> {
    this.assertAlive();
    const counts = new Map<number, { a: number; b: number; count: number }>();
    for (const face of this.faces.values()) {
      const n = face.vertices.length;
      for (let i = 0; i < n; i += 1) {
        const a = face.vertices[i];
        const b = face.vertices[(i + 1) % n];
        const key = encodeUndirectedEdge(a, b);
        const existing = counts.get(key);
        if (existing) {
          existing.count += 1;
        } else {
          counts.set(key, { a, b, count: 1 });
        }
      }
    }
    const out: Array<[number, number]> = [];
    for (const entry of counts.values()) {
      if (entry.count === 1) {
        out.push([entry.a, entry.b]);
      }
    }
    return out;
  }

  /** Return true if the mesh has zero open boundary edges and zero non-manifold edges. */
  isWatertight(): boolean {
    this.assertAlive();
    if (this.faces.size === 0) return false;
    return this.getBoundaryEdges().length === 0 && this.getNonManifoldEdges().length === 0;
  }

  /** Return edges shared by 3 or more faces (non-manifold edges). */
  getNonManifoldEdges(): Array<[number, number]> {
    this.assertAlive();
    const counts = new Map<number, { a: number; b: number; count: number }>();
    for (const face of this.faces.values()) {
      const n = face.vertices.length;
      for (let i = 0; i < n; i += 1) {
        const a = face.vertices[i];
        const b = face.vertices[(i + 1) % n];
        const key = encodeUndirectedEdge(a, b);
        const existing = counts.get(key);
        if (existing) {
          existing.count += 1;
        } else {
          counts.set(key, { a, b, count: 1 });
        }
      }
    }
    const out: Array<[number, number]> = [];
    for (const entry of counts.values()) {
      if (entry.count > 2) {
        out.push([entry.a, entry.b]);
      }
    }
    return out;
  }

  /** Return IDs of faces whose area is below epsilon (degenerate / zero-area faces). */
  getDegenerateFaces(epsilon = 1e-8): number[] {
    this.assertAlive();
    const epsSq = Math.max(0, epsilon) * Math.max(0, epsilon);
    const out: number[] = [];
    for (const face of this.faces.values()) {
      const fn = this.computeFaceAreaNormal(face);
      const areaSq = 0.25 * (fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2]);
      if (areaSq <= epsSq) {
        out.push(face.id);
      }
    }
    return out;
  }

  /** Remove all zero-area/degenerate faces and return the removed face IDs. */
  removeDegenerateFaces(epsilon = 1e-8): number[] {
    this.assertAlive();
    this.assertMutableTopology("removeDegenerateFaces");
    const ids = this.getDegenerateFaces(epsilon);
    for (const id of ids) {
      this.faces.delete(id);
    }
    if (ids.length > 0) {
      this.markDirty();
    }
    return ids;
  }

  /**
   * Append another EditableMesh's geometry, attributes (normals, UVs, colors),
   * bones, vertex skinning, and FACS poses into this mesh, optionally transformed by a CFrame.
   */
  merge(
    other: EditableMesh,
    cframe?: readonly number[],
  ): { verticesAdded: number; facesAdded: number } {
    this.assertAlive();
    this.assertMutableTopology("merge");
    if (other.isDestroyed()) {
      throw new Error(`Source EditableMesh ${other.id} has been destroyed`);
    }
    const cf = cframe ? normalizeCFrame(cframe) : null;
    const vMap = new Map<number, number>();
    const nMap = new Map<number, number>();
    const uMap = new Map<number, number>();
    const cMap = new Map<number, number>();

    for (const [vid, pos] of other.vertices.entries()) {
      const p: Vec3 = cf
        ? [
            cf[0] + cf[3] * pos[0] + cf[4] * pos[1] + cf[5] * pos[2],
            cf[1] + cf[6] * pos[0] + cf[7] * pos[1] + cf[8] * pos[2],
            cf[2] + cf[9] * pos[0] + cf[10] * pos[1] + cf[11] * pos[2],
          ]
        : pos;
      vMap.set(vid, this.addVertex(p));
    }
    for (const [nid, n] of other.normals.entries()) {
      const rn: Vec3 = cf
        ? [
            cf[3] * n[0] + cf[4] * n[1] + cf[5] * n[2],
            cf[6] * n[0] + cf[7] * n[1] + cf[8] * n[2],
            cf[9] * n[0] + cf[10] * n[1] + cf[11] * n[2],
          ]
        : n;
      nMap.set(nid, this.addNormal(rn));
    }
    for (const [uid, uv] of other.uvs.entries()) {
      uMap.set(uid, this.addUV(uv));
    }
    for (const [cid, col] of other.colors.entries()) {
      cMap.set(cid, this.addColor(col));
    }
    let facesAdded = 0;
    for (const f of other.faces.values()) {
      const fid = this.addFace(f.vertices.map((v) => vMap.get(v) ?? v));
      facesAdded += 1;
      if (f.normals.some((id) => id !== 0)) {
        this.setFaceNormals(
          fid,
          f.normals.map((id) => (id !== 0 ? (nMap.get(id) ?? 0) : 0)),
        );
      }
      if (f.uvs.some((id) => id !== 0)) {
        this.setFaceUVs(
          fid,
          f.uvs.map((id) => (id !== 0 ? (uMap.get(id) ?? 0) : 0)),
        );
      }
      if (f.colors.some((id) => id !== 0)) {
        this.setFaceColors(
          fid,
          f.colors.map((id) => (id !== 0 ? (cMap.get(id) ?? 0) : 0)),
        );
      }
    }

    if (other.bones.size > 0) {
      const bMap = new Map<number, number>();
      for (const [bid, bone] of other.bones.entries()) {
        const newBid = this.addBone(0);
        bMap.set(bid, newBid);
        this.setBoneName(newBid, bone.name);
        this.setBoneCFrame(newBid, bone.cframe);
        this.setBoneIsVirtual(newBid, bone.isVirtual);
      }
      for (const [bid, bone] of other.bones.entries()) {
        if (bone.parent !== 0) {
          const newBid = bMap.get(bid);
          const newParent = bMap.get(bone.parent);
          if (newBid !== undefined && newParent !== undefined) {
            this.setBoneParent(newBid, newParent);
          }
        }
      }
      for (const [vid, vBones] of other.vertexBones.entries()) {
        const newVid = vMap.get(vid);
        if (newVid !== undefined && vBones.length > 0) {
          this.setVertexBones(
            newVid,
            vBones.map((b) => bMap.get(b) ?? b),
          );
        }
      }
      for (const [vid, vWeights] of other.vertexBoneWeights.entries()) {
        const newVid = vMap.get(vid);
        if (newVid !== undefined && vWeights.length > 0) {
          this.setVertexBoneWeights(newVid, vWeights);
        }
      }
    }

    return { verticesAdded: vMap.size, facesAdded };
  }

  /**
   * Apply uniform Laplacian smoothing to vertex positions (safe on FixedSize meshes).
   * Preserves vertex count and topology; optional `pinBoundary` keeps open boundary edges fixed.
   */
  smoothVertices(iterations = 1, factor = 0.5, pinBoundary = true): void {
    this.assertAlive();
    const iters = Math.max(0, Math.min(32, Math.floor(iterations)));
    const lambda = Number.isFinite(factor) ? clampUnit(factor) : 0.5;
    if (iters === 0 || lambda <= 0 || this.faces.size === 0) return;

    // Build adjacency and undirected edge counts once for all iterations.
    const neighbors = new Map<number, Set<number>>();
    const edgeCounts = new Map<number, number>();
    for (const face of this.faces.values()) {
      const n = face.vertices.length;
      for (let i = 0; i < n; i += 1) {
        const a = face.vertices[i];
        const b = face.vertices[(i + 1) % n];
        let setA = neighbors.get(a);
        if (!setA) {
          setA = new Set();
          neighbors.set(a, setA);
        }
        setA.add(b);
        let setB = neighbors.get(b);
        if (!setB) {
          setB = new Set();
          neighbors.set(b, setB);
        }
        setB.add(a);
        const edgeKey = encodeUndirectedEdge(a, b);
        edgeCounts.set(edgeKey, (edgeCounts.get(edgeKey) ?? 0) + 1);
      }
    }

    const boundary = new Set<number>();
    if (pinBoundary) {
      for (const face of this.faces.values()) {
        const n = face.vertices.length;
        for (let i = 0; i < n; i += 1) {
          const a = face.vertices[i];
          const b = face.vertices[(i + 1) % n];
          if ((edgeCounts.get(encodeUndirectedEdge(a, b)) ?? 0) === 1) {
            boundary.add(a);
            boundary.add(b);
          }
        }
      }
    }

    for (let it = 0; it < iters; it += 1) {
      const nextPos = new Map<number, Vec3>();
      for (const [vid, pos] of this.vertices.entries()) {
        if (boundary.has(vid)) continue;
        const adj = neighbors.get(vid);
        if (!adj || adj.size === 0) continue;
        let ax = 0;
        let ay = 0;
        let az = 0;
        for (const nid of adj) {
          const np = this.vertices.get(nid);
          if (!np) continue;
          ax += np[0];
          ay += np[1];
          az += np[2];
        }
        const inv = 1 / adj.size;
        nextPos.set(vid, [
          pos[0] + (ax * inv - pos[0]) * lambda,
          pos[1] + (ay * inv - pos[1]) * lambda,
          pos[2] + (az * inv - pos[2]) * lambda,
        ]);
      }
      for (const [vid, np] of nextPos.entries()) {
        this.vertices.set(vid, np);
      }
    }

    this.markDirty();
  }

  /**
   * Combined cleanup pass: remove degenerate faces, merge coincident vertices,
   * and prune unused vertices/attributes. Returns counts of changes.
   */
  weldAndClean(
    mergeDistance = 1e-4,
    degenerateEpsilon = 1e-8,
  ): { degenerateRemoved: number; verticesMerged: number; unusedRemoved: number } {
    this.assertAlive();
    this.assertMutableTopology("weldAndClean");
    const deg = this.removeDegenerateFaces(degenerateEpsilon);
    const merged = this.mergeVertices(mergeDistance);
    const unused = this.removeUnused();
    return {
      degenerateRemoved: deg.length,
      verticesMerged: merged.size,
      unusedRemoved: unused.length,
    };
  }

  /** Serialize mesh geometry (positions, UVs, normals, faces) to Wavefront OBJ text. */
  toObj(): string {
    this.assertAlive();
    const lines: string[] = [`# EditableMesh ${this.label}`];
    const vIdx = new Map<number, number>();
    const vtIdx = new Map<number, number>();
    const vnIdx = new Map<number, number>();

    let vi = 1;
    for (const [id, p] of this.vertices.entries()) {
      vIdx.set(id, vi++);
      lines.push(`v ${p[0]} ${p[1]} ${p[2]}`);
    }
    let vti = 1;
    for (const [id, uv] of this.uvs.entries()) {
      vtIdx.set(id, vti++);
      lines.push(`vt ${uv[0]} ${uv[1]}`);
    }
    let vni = 1;
    for (const [id, n] of this.normals.entries()) {
      vnIdx.set(id, vni++);
      lines.push(`vn ${n[0]} ${n[1]} ${n[2]}`);
    }
    for (const f of this.faces.values()) {
      const parts: string[] = [];
      for (let i = 0; i < f.vertices.length; i += 1) {
        const v = vIdx.get(f.vertices[i]);
        if (v === undefined) continue;
        const vt = f.uvs[i] !== 0 ? vtIdx.get(f.uvs[i]) : undefined;
        const vn = f.normals[i] !== 0 ? vnIdx.get(f.normals[i]) : undefined;
        if (vt !== undefined && vn !== undefined) {
          parts.push(`${v}/${vt}/${vn}`);
        } else if (vt !== undefined) {
          parts.push(`${v}/${vt}`);
        } else if (vn !== undefined) {
          parts.push(`${v}//${vn}`);
        } else {
          parts.push(`${v}`);
        }
      }
      if (parts.length >= 3) {
        lines.push(`f ${parts.join(" ")}`);
      }
    }
    return lines.join("\n");
  }

  /** Construct an EditableMesh from packed WebGL2 buffers (positions + indices, optional normals/uvs/colors). */
  static fromGlBuffers(
    buffers: Pick<EditableMeshGlBuffers, "positions" | "indices"> &
      Partial<Pick<EditableMeshGlBuffers, "normals" | "uvs" | "colors">>,
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);
    const vertCount = Math.floor(buffers.positions.length / 3);
    const vIds = new Array<number>(vertCount);
    const nIds = buffers.normals && buffers.normals.length >= vertCount * 3 ? new Array<number>(vertCount) : null;
    const uIds = buffers.uvs && buffers.uvs.length >= vertCount * 2 ? new Array<number>(vertCount) : null;
    const cIds = buffers.colors && buffers.colors.length >= vertCount * 4 ? new Array<number>(vertCount) : null;

    for (let i = 0; i < vertCount; i += 1) {
      vIds[i] = mesh.addVertex([
        buffers.positions[i * 3],
        buffers.positions[i * 3 + 1],
        buffers.positions[i * 3 + 2],
      ]);
      if (nIds && buffers.normals) {
        nIds[i] = mesh.addNormal([
          buffers.normals[i * 3],
          buffers.normals[i * 3 + 1],
          buffers.normals[i * 3 + 2],
        ]);
      }
      if (uIds && buffers.uvs) {
        uIds[i] = mesh.addUV(buffers.uvs[i * 2], buffers.uvs[i * 2 + 1]);
      }
      if (cIds && buffers.colors) {
        cIds[i] = mesh.addColor(
          buffers.colors[i * 4],
          buffers.colors[i * 4 + 1],
          buffers.colors[i * 4 + 2],
          buffers.colors[i * 4 + 3],
        );
      }
    }

    const triCount = Math.floor(buffers.indices.length / 3);
    for (let t = 0; t < triCount; t += 1) {
      const i0 = buffers.indices[t * 3];
      const i1 = buffers.indices[t * 3 + 1];
      const i2 = buffers.indices[t * 3 + 2];
      if (
        i0 >= vertCount ||
        i1 >= vertCount ||
        i2 >= vertCount ||
        i0 === i1 ||
        i1 === i2 ||
        i0 === i2
      ) {
        continue;
      }
      const fid = mesh.addTriangle(vIds[i0], vIds[i1], vIds[i2]);
      if (nIds) mesh.setFaceNormals(fid, [nIds[i0], nIds[i1], nIds[i2]]);
      if (uIds) mesh.setFaceUVs(fid, [uIds[i0], uIds[i1], uIds[i2]]);
      if (cIds) mesh.setFaceColors(fid, [cIds[i0], cIds[i1], cIds[i2]]);
    }

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  /** Build a UV-mapped, outward-wound CornerWedgePart EditableMesh centered at origin. */
  static createCornerWedge(
    sizeInput: Vec3Input = [1, 1, 1],
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    const [sx, sy, sz] = assertFiniteVec3(toVec3(sizeInput), "corner wedge size");
    const hx = Math.max(1e-6, Math.abs(sx)) * 0.5;
    const hy = Math.max(1e-6, Math.abs(sy)) * 0.5;
    const hz = Math.max(1e-6, Math.abs(sz)) * 0.5;
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);

    // Apex rises above the (+X, +Z) corner.
    const pBLF: Vec3 = [-hx, -hy, -hz];
    const pBRF: Vec3 = [hx, -hy, -hz];
    const pBLB: Vec3 = [-hx, -hy, hz];
    const pBRB: Vec3 = [hx, -hy, hz];
    const pApex: Vec3 = [hx, hy, hz];

    const uv00 = mesh.addUV(0, 0);
    const uv10 = mesh.addUV(1, 0);
    const uv11 = mesh.addUV(1, 1);
    const uv01 = mesh.addUV(0, 1);

    const addTri = (a: Vec3, b: Vec3, c: Vec3): void => {
      const e1x = b[0] - a[0];
      const e1y = b[1] - a[1];
      const e1z = b[2] - a[2];
      const e2x = c[0] - a[0];
      const e2y = c[1] - a[1];
      const e2z = c[2] - a[2];
      const n = normalizeVec3([
        e1y * e2z - e1z * e2y,
        e1z * e2x - e1x * e2z,
        e1x * e2y - e1y * e2x,
      ]);
      const nid = mesh.addNormal(n);
      const fid = mesh.addTriangle(mesh.addVertex(a), mesh.addVertex(b), mesh.addVertex(c));
      mesh.setFaceNormals(fid, [nid, nid, nid]);
      mesh.setFaceUVs(fid, [uv00, uv10, uv01]);
    };

    // Bottom quad (-Y)
    const nBot = mesh.addNormal([0, -1, 0]);
    const fBot = mesh.addFace([
      mesh.addVertex(pBLF),
      mesh.addVertex(pBRF),
      mesh.addVertex(pBRB),
      mesh.addVertex(pBLB),
    ]);
    mesh.setFaceNormals(fBot, [nBot, nBot, nBot, nBot]);
    mesh.setFaceUVs(fBot, [uv00, uv10, uv11, uv01]);

    // 4 triangular sides meeting at pApex
    addTri(pBRB, pBRF, pApex); // +X
    addTri(pBLB, pBRB, pApex); // +Z
    addTri(pBRF, pBLF, pApex); // -Z slope
    addTri(pBLF, pBLB, pApex); // -X slope

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  /** Build a UV-mapped, outward-wound WedgePart EditableMesh centered at origin. */
  static createWedge(
    sizeInput: Vec3Input = [1, 1, 1],
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    const [sx, sy, sz] = assertFiniteVec3(toVec3(sizeInput), "wedge size");
    const hx = Math.max(1e-6, Math.abs(sx)) * 0.5;
    const hy = Math.max(1e-6, Math.abs(sy)) * 0.5;
    const hz = Math.max(1e-6, Math.abs(sz)) * 0.5;
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);

    // Slope runs from bottom-front (-Z, -hy) up to top-back (+Z, +hy).
    const pBLF: Vec3 = [-hx, -hy, -hz];
    const pBRF: Vec3 = [hx, -hy, -hz];
    const pBLB: Vec3 = [-hx, -hy, hz];
    const pBRB: Vec3 = [hx, -hy, hz];
    const pTLB: Vec3 = [-hx, hy, hz];
    const pTRB: Vec3 = [hx, hy, hz];

    const uv00 = mesh.addUV(0, 0);
    const uv10 = mesh.addUV(1, 0);
    const uv11 = mesh.addUV(1, 1);
    const uv01 = mesh.addUV(0, 1);

    const addQuad = (a: Vec3, b: Vec3, c: Vec3, d: Vec3, n: Vec3): void => {
      const nid = mesh.addNormal(n);
      const fid = mesh.addFace([
        mesh.addVertex(a),
        mesh.addVertex(b),
        mesh.addVertex(c),
        mesh.addVertex(d),
      ]);
      mesh.setFaceNormals(fid, [nid, nid, nid, nid]);
      mesh.setFaceUVs(fid, [uv00, uv10, uv11, uv01]);
    };

    const addTri = (a: Vec3, b: Vec3, c: Vec3, n: Vec3): void => {
      const nid = mesh.addNormal(n);
      const fid = mesh.addTriangle(mesh.addVertex(a), mesh.addVertex(b), mesh.addVertex(c));
      mesh.setFaceNormals(fid, [nid, nid, nid]);
      mesh.setFaceUVs(fid, [uv00, uv10, uv01]);
    };

    // Bottom (-Y)
    addQuad(pBLF, pBRF, pBRB, pBLB, [0, -1, 0]);
    // Back (+Z)
    addQuad(pBLB, pBRB, pTRB, pTLB, [0, 0, 1]);
    // Slope (outward normal points up & -Z)
    const slopeNorm = normalizeVec3([0, sz, -sy]);
    addQuad(pBRF, pBLF, pTLB, pTRB, slopeNorm);
    // Left (-X) & Right (+X) triangles
    addTri(pBLF, pBLB, pTLB, [-1, 0, 0]);
    addTri(pBRB, pBRF, pTRB, [1, 0, 0]);

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  /** Build a UV-mapped, outward-wound capsule EditableMesh aligned along +Y (matches BasicMeshPartShape.Capsule). */
  static createCapsule(
    radius = 0.5,
    cylinderHeight = 1,
    segments = 16,
    hemisphereRings = 6,
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    if (!Number.isFinite(radius) || !Number.isFinite(cylinderHeight)) {
      throw new RangeError(`createCapsule dimensions must be finite`);
    }
    const r = Math.max(1e-6, Math.abs(radius));
    const cylH = Math.max(0, Math.abs(cylinderHeight));
    const halfH = cylH * 0.5;
    const totalH = cylH + r * 2;
    const seg = Math.max(3, Math.min(128, Math.floor(segments)));
    const hemi = Math.max(1, Math.min(32, Math.floor(hemisphereRings)));
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);

    // Latitude rings from top pole (+Y) down through cylinder waist to bottom pole (-Y).
    const ringsSpec: Array<{ y: number; ringR: number; ny: number; nRad: number }> = [];
    for (let i = 0; i <= hemi; i += 1) {
      const a = (i / hemi) * (Math.PI * 0.5);
      ringsSpec.push({
        y: halfH + Math.cos(a) * r,
        ringR: Math.sin(a) * r,
        ny: Math.cos(a),
        nRad: Math.sin(a),
      });
    }
    for (let i = 0; i <= hemi; i += 1) {
      const a = (i / hemi) * (Math.PI * 0.5);
      ringsSpec.push({
        y: -halfH - Math.sin(a) * r,
        ringR: Math.cos(a) * r,
        ny: -Math.sin(a),
        nRad: Math.cos(a),
      });
    }

    const vGrid: number[] = [];
    const nGrid: number[] = [];
    const uvGrid: number[] = [];
    for (let ri = 0; ri < ringsSpec.length; ri += 1) {
      const spec = ringsSpec[ri];
      const v = clampUnit((halfH + r - spec.y) / totalH);
      for (let s = 0; s <= seg; s += 1) {
        const u = s / seg;
        const theta = u * Math.PI * 2;
        const cosT = Math.cos(theta);
        const sinT = Math.sin(theta);
        vGrid.push(mesh.addVertex([cosT * spec.ringR, spec.y, sinT * spec.ringR]));
        nGrid.push(mesh.addNormal([cosT * spec.nRad, spec.ny, sinT * spec.nRad]));
        uvGrid.push(mesh.addUV(u, v));
      }
    }

    const stride = seg + 1;
    const lastRing = ringsSpec.length - 1;
    for (let ri = 0; ri < lastRing; ri += 1) {
      for (let s = 0; s < seg; s += 1) {
        const i00 = ri * stride + s;
        const i10 = i00 + 1;
        const i01 = i00 + stride;
        const i11 = i01 + 1;
        if (ri > 0) {
          const f1 = mesh.addTriangle(vGrid[i00], vGrid[i10], vGrid[i01]);
          mesh.setFaceNormals(f1, [nGrid[i00], nGrid[i10], nGrid[i01]]);
          mesh.setFaceUVs(f1, [uvGrid[i00], uvGrid[i10], uvGrid[i01]]);
        }
        if (ri < lastRing - 1) {
          const f2 = mesh.addTriangle(vGrid[i10], vGrid[i11], vGrid[i01]);
          mesh.setFaceNormals(f2, [nGrid[i10], nGrid[i11], nGrid[i01]]);
          mesh.setFaceUVs(f2, [uvGrid[i10], uvGrid[i11], uvGrid[i01]]);
        }
      }
    }

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  /** Build a UV-mapped, outward-wound torus EditableMesh lying in the XZ plane centered at origin. */
  static createTorus(
    majorRadius = 1,
    minorRadius = 0.25,
    majorSegments = 24,
    minorSegments = 12,
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    if (!Number.isFinite(majorRadius) || !Number.isFinite(minorRadius)) {
      throw new RangeError(`createTorus radii must be finite`);
    }
    const R = Math.max(1e-6, Math.abs(majorRadius));
    const r = Math.max(1e-6, Math.abs(minorRadius));
    const majSeg = Math.max(3, Math.min(128, Math.floor(majorSegments)));
    const minSeg = Math.max(3, Math.min(64, Math.floor(minorSegments)));
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);

    const vGrid: number[] = [];
    const nGrid: number[] = [];
    const uvGrid: number[] = [];

    for (let i = 0; i <= majSeg; i += 1) {
      const u = i / majSeg;
      const theta = u * Math.PI * 2;
      const cosT = Math.cos(theta);
      const sinT = Math.sin(theta);
      for (let j = 0; j <= minSeg; j += 1) {
        const v = j / minSeg;
        const phi = v * Math.PI * 2;
        const cosP = Math.cos(phi);
        const sinP = Math.sin(phi);

        const radial = R + r * cosP;
        const px = radial * cosT;
        const py = r * sinP;
        const pz = radial * sinT;

        const nx = cosP * cosT;
        const ny = sinP;
        const nz = cosP * sinT;

        vGrid.push(mesh.addVertex([px, py, pz]));
        nGrid.push(mesh.addNormal([nx, ny, nz]));
        uvGrid.push(mesh.addUV(u, v));
      }
    }

    const stride = minSeg + 1;
    for (let i = 0; i < majSeg; i += 1) {
      for (let j = 0; j < minSeg; j += 1) {
        const i00 = i * stride + j;
        const i10 = (i + 1) * stride + j;
        const i01 = i00 + 1;
        const i11 = i10 + 1;
        const f = mesh.addFace([vGrid[i00], vGrid[i01], vGrid[i11], vGrid[i10]]);
        mesh.setFaceNormals(f, [nGrid[i00], nGrid[i01], nGrid[i11], nGrid[i10]]);
        mesh.setFaceUVs(f, [uvGrid[i00], uvGrid[i01], uvGrid[i11], uvGrid[i10]]);
      }
    }

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  /** Build a UV-mapped, outward-wound capped cone EditableMesh with base at -height/2 and apex at +height/2. */
  static createCone(
    radius = 0.5,
    height = 1,
    segments = 16,
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    if (!Number.isFinite(radius) || !Number.isFinite(height)) {
      throw new RangeError(`createCone dimensions must be finite`);
    }
    const r = Math.max(1e-6, Math.abs(radius));
    const h = Math.max(1e-6, Math.abs(height));
    const hh = h * 0.5;
    const seg = Math.max(3, Math.min(128, Math.floor(segments)));
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);

    // Side cone slope normal ratio: (height / slope, radius / slope).
    const slope = Math.hypot(r, h);
    const nRad = h / slope;
    const nY = r / slope;

    const baseRing: number[] = [];
    const baseUVs: number[] = [];
    const sideNorms: number[] = [];
    for (let i = 0; i <= seg; i += 1) {
      const u = i / seg;
      const theta = u * Math.PI * 2;
      const cx = Math.cos(theta);
      const cz = Math.sin(theta);
      baseRing.push(mesh.addVertex([cx * r, -hh, cz * r]));
      baseUVs.push(mesh.addUV(u, 0));
      sideNorms.push(mesh.addNormal([cx * nRad, nY, cz * nRad]));
    }
    for (let i = 0; i < seg; i += 1) {
      const apex = mesh.addVertex([0, hh, 0]);
      const midTheta = ((i + 0.5) / seg) * Math.PI * 2;
      const nApex = mesh.addNormal([Math.cos(midTheta) * nRad, nY, Math.sin(midTheta) * nRad]);
      const uvApex = mesh.addUV((i + 0.5) / seg, 1);
      const f = mesh.addTriangle(baseRing[i], apex, baseRing[i + 1]);
      mesh.setFaceNormals(f, [sideNorms[i], nApex, sideNorms[i + 1]]);
      mesh.setFaceUVs(f, [baseUVs[i], uvApex, baseUVs[i + 1]]);
    }

    // Bottom cap (-Y).
    const botCenter = mesh.addVertex([0, -hh, 0]);
    const nBot = mesh.addNormal([0, -1, 0]);
    const uvCenter = mesh.addUV(0.5, 0.5);
    const capVerts: number[] = [];
    const capUVs: number[] = [];
    for (let i = 0; i < seg; i += 1) {
      const theta = (i / seg) * Math.PI * 2;
      const cx = Math.cos(theta);
      const cz = Math.sin(theta);
      capVerts.push(mesh.addVertex([cx * r, -hh, cz * r]));
      capUVs.push(mesh.addUV(0.5 + cx * 0.5, 0.5 + cz * 0.5));
    }
    for (let i = 0; i < seg; i += 1) {
      const next = (i + 1) % seg;
      const fb = mesh.addTriangle(botCenter, capVerts[i], capVerts[next]);
      mesh.setFaceNormals(fb, [nBot, nBot, nBot]);
      mesh.setFaceUVs(fb, [uvCenter, capUVs[i], capUVs[next]]);
    }

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  /** Build a UV-mapped, outward-wound capped cylinder EditableMesh aligned along +Y. */
  static createCylinder(
    radius = 0.5,
    height = 1,
    segments = 16,
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    if (!Number.isFinite(radius) || !Number.isFinite(height)) {
      throw new RangeError(`createCylinder dimensions must be finite`);
    }
    const r = Math.max(1e-6, Math.abs(radius));
    const h = Math.max(1e-6, Math.abs(height));
    const hh = h * 0.5;
    const seg = Math.max(3, Math.min(128, Math.floor(segments)));
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);

    // Side ring vertices + outward radial normals + wrapped UVs.
    const botSide: number[] = [];
    const topSide: number[] = [];
    const sideNorm: number[] = [];
    const uvBot: number[] = [];
    const uvTop: number[] = [];
    for (let i = 0; i <= seg; i += 1) {
      const u = i / seg;
      const theta = u * Math.PI * 2;
      const nx = Math.cos(theta);
      const nz = Math.sin(theta);
      botSide.push(mesh.addVertex([nx * r, -hh, nz * r]));
      topSide.push(mesh.addVertex([nx * r, hh, nz * r]));
      sideNorm.push(mesh.addNormal([nx, 0, nz]));
      uvBot.push(mesh.addUV(u, 0));
      uvTop.push(mesh.addUV(u, 1));
    }
    for (let i = 0; i < seg; i += 1) {
      const fid = mesh.addFace([botSide[i], topSide[i], topSide[i + 1], botSide[i + 1]]);
      mesh.setFaceNormals(fid, [sideNorm[i], sideNorm[i], sideNorm[i + 1], sideNorm[i + 1]]);
      mesh.setFaceUVs(fid, [uvBot[i], uvTop[i], uvTop[i + 1], uvBot[i + 1]]);
    }

    // Top (+Y) & bottom (-Y) caps with separate flat normals.
    const topCenter = mesh.addVertex([0, hh, 0]);
    const botCenter = mesh.addVertex([0, -hh, 0]);
    const nTop = mesh.addNormal([0, 1, 0]);
    const nBot = mesh.addNormal([0, -1, 0]);
    const uvCenter = mesh.addUV(0.5, 0.5);
    const topCapVerts: number[] = [];
    const botCapVerts: number[] = [];
    const capUVs: number[] = [];
    for (let i = 0; i < seg; i += 1) {
      const theta = (i / seg) * Math.PI * 2;
      const cx = Math.cos(theta);
      const cz = Math.sin(theta);
      topCapVerts.push(mesh.addVertex([cx * r, hh, cz * r]));
      botCapVerts.push(mesh.addVertex([cx * r, -hh, cz * r]));
      capUVs.push(mesh.addUV(0.5 + cx * 0.5, 0.5 + cz * 0.5));
    }
    for (let i = 0; i < seg; i += 1) {
      const next = (i + 1) % seg;
      const ft = mesh.addTriangle(topCenter, topCapVerts[next], topCapVerts[i]);
      mesh.setFaceNormals(ft, [nTop, nTop, nTop]);
      mesh.setFaceUVs(ft, [uvCenter, capUVs[next], capUVs[i]]);

      const fb = mesh.addTriangle(botCenter, botCapVerts[i], botCapVerts[next]);
      mesh.setFaceNormals(fb, [nBot, nBot, nBot]);
      mesh.setFaceUVs(fb, [uvCenter, capUVs[i], capUVs[next]]);
    }

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  /** Build a UV-mapped, outward-wound UV-sphere EditableMesh centered at origin. */
  static createSphere(
    radius = 0.5,
    segments = 16,
    rings = 12,
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    if (!Number.isFinite(radius)) {
      throw new RangeError(`createSphere radius must be finite`);
    }
    const r = Math.max(1e-6, Math.abs(radius));
    const seg = Math.max(3, Math.min(128, Math.floor(segments)));
    const rng = Math.max(2, Math.min(64, Math.floor(rings)));
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);

    const vGrid: number[] = [];
    const nGrid: number[] = [];
    const uvGrid: number[] = [];

    for (let y = 0; y <= rng; y += 1) {
      const v = y / rng;
      const phi = v * Math.PI;
      const sinPhi = Math.sin(phi);
      const cosPhi = Math.cos(phi);
      for (let x = 0; x <= seg; x += 1) {
        const u = x / seg;
        const theta = u * Math.PI * 2;
        const nx = sinPhi * Math.cos(theta);
        const ny = cosPhi;
        const nz = sinPhi * Math.sin(theta);
        vGrid.push(mesh.addVertex([nx * r, ny * r, nz * r]));
        nGrid.push(mesh.addNormal([nx, ny, nz]));
        uvGrid.push(mesh.addUV(u, v));
      }
    }

    const stride = seg + 1;
    for (let y = 0; y < rng; y += 1) {
      for (let x = 0; x < seg; x += 1) {
        const i00 = y * stride + x;
        const i10 = i00 + 1;
        const i01 = i00 + stride;
        const i11 = i01 + 1;
        if (y > 0) {
          const f1 = mesh.addTriangle(vGrid[i00], vGrid[i10], vGrid[i01]);
          mesh.setFaceNormals(f1, [nGrid[i00], nGrid[i10], nGrid[i01]]);
          mesh.setFaceUVs(f1, [uvGrid[i00], uvGrid[i10], uvGrid[i01]]);
        }
        if (y < rng - 1) {
          const f2 = mesh.addTriangle(vGrid[i10], vGrid[i11], vGrid[i01]);
          mesh.setFaceNormals(f2, [nGrid[i10], nGrid[i11], nGrid[i01]]);
          mesh.setFaceUVs(f2, [uvGrid[i10], uvGrid[i11], uvGrid[i01]]);
        }
      }
    }

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }
  static createBox(
    sizeInput: Vec3Input = [1, 1, 1],
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    const [sx, sy, sz] = assertFiniteVec3(toVec3(sizeInput), "box size");
    const hx = Math.max(1e-6, Math.abs(sx)) * 0.5;
    const hy = Math.max(1e-6, Math.abs(sy)) * 0.5;
    const hz = Math.max(1e-6, Math.abs(sz)) * 0.5;
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);

    const uv0 = mesh.addUV(0, 0);
    const uv1 = mesh.addUV(1, 0);
    const uv2 = mesh.addUV(1, 1);
    const uv3 = mesh.addUV(0, 1);

    const facesSpec: Array<{ n: Vec3; verts: [Vec3, Vec3, Vec3, Vec3] }> = [
      { n: [0, 0, 1], verts: [[-hx, -hy, hz], [hx, -hy, hz], [hx, hy, hz], [-hx, hy, hz]] },
      { n: [0, 0, -1], verts: [[hx, -hy, -hz], [-hx, -hy, -hz], [-hx, hy, -hz], [hx, hy, -hz]] },
      { n: [1, 0, 0], verts: [[hx, -hy, hz], [hx, -hy, -hz], [hx, hy, -hz], [hx, hy, hz]] },
      { n: [-1, 0, 0], verts: [[-hx, -hy, -hz], [-hx, -hy, hz], [-hx, hy, hz], [-hx, hy, -hz]] },
      { n: [0, 1, 0], verts: [[-hx, hy, hz], [hx, hy, hz], [hx, hy, -hz], [-hx, hy, -hz]] },
      { n: [0, -1, 0], verts: [[-hx, -hy, -hz], [hx, -hy, -hz], [hx, -hy, hz], [-hx, -hy, hz]] },
    ];

    for (const spec of facesSpec) {
      const nid = mesh.addNormal(spec.n);
      const vids = spec.verts.map((p) => mesh.addVertex(p));
      const fid = mesh.addFace(vids);
      mesh.setFaceNormals(fid, [nid, nid, nid, nid]);
      mesh.setFaceUVs(fid, [uv0, uv1, uv2, uv3]);
    }

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  /** Build a subdivided XZ plane EditableMesh centered at origin facing +Y. */
  static createPlane(
    width = 1,
    depth = 1,
    segX = 1,
    segZ = 1,
    options: EditableMeshOptions = {},
    id = 0,
  ): EditableMesh {
    if (!Number.isFinite(width) || !Number.isFinite(depth)) {
      throw new RangeError(`createPlane dimensions must be finite`);
    }
    const sx = Math.max(1, Math.min(200, Math.floor(segX)));
    const sz = Math.max(1, Math.min(200, Math.floor(segZ)));
    const w = Math.max(1e-6, Math.abs(width));
    const d = Math.max(1e-6, Math.abs(depth));
    const mesh = new EditableMesh({ ...options, fixedSize: false }, id);
    const nid = mesh.addNormal([0, 1, 0]);

    const vGrid: number[] = [];
    const uvGrid: number[] = [];
    for (let z = 0; z <= sz; z += 1) {
      const v = z / sz;
      const pz = (v - 0.5) * d;
      for (let x = 0; x <= sx; x += 1) {
        const u = x / sx;
        const px = (u - 0.5) * w;
        vGrid.push(mesh.addVertex([px, 0, pz]));
        uvGrid.push(mesh.addUV(u, v));
      }
    }

    const stride = sx + 1;
    for (let z = 0; z < sz; z += 1) {
      for (let x = 0; x < sx; x += 1) {
        const i00 = z * stride + x;
        const i10 = i00 + 1;
        const i01 = i00 + stride;
        const i11 = i01 + 1;
        const fid = mesh.addFace([vGrid[i00], vGrid[i01], vGrid[i11], vGrid[i10]]);
        mesh.setFaceNormals(fid, [nid, nid, nid, nid]);
        mesh.setFaceUVs(fid, [uvGrid[i00], uvGrid[i01], uvGrid[i11], uvGrid[i10]]);
      }
    }

    if (options.fixedSize ?? options.FixedSize) {
      mesh.freezeTopology();
    }
    return mesh;
  }

  // --- Studio 0.751 PascalCase API Aliases ---
  AddVertex = this.addVertex.bind(this);
  AddNormal = this.addNormal.bind(this);
  AddUV = this.addUV.bind(this);
  AddColor = this.addColor.bind(this);
  AddTriangle = this.addTriangle.bind(this);
  AddFace = this.addFace.bind(this);
  AddBone = this.addBone.bind(this);
  RemoveFace = this.removeFace.bind(this);
  RemoveBone = this.removeBone.bind(this);
  RemoveUnused = this.removeUnused.bind(this);
  GetPosition = this.getPosition.bind(this);
  SetPosition = this.setPosition.bind(this);
  GetNormal = this.getNormal.bind(this);
  SetNormal = this.setNormal.bind(this);
  ResetNormal = this.resetNormal.bind(this);
  GetUV = this.getUV.bind(this);
  SetUV = this.setUV.bind(this);
  GetColor = this.getColor.bind(this);
  SetColor = this.setColor.bind(this);
  GetColorAlpha = this.getColorAlpha.bind(this);
  SetColorAlpha = this.setColorAlpha.bind(this);
  GetVertices = this.getVertices.bind(this);
  GetFaces = this.getFaceIds.bind(this);
  GetNormals = this.getNormals.bind(this);
  GetUVs = this.getUVs.bind(this);
  GetColors = this.getColors.bind(this);
  GetBones = this.getBones.bind(this);
  GetBoneByName = this.getBoneByName.bind(this);
  GetBoneName = this.getBoneName.bind(this);
  SetBoneName = this.setBoneName.bind(this);
  GetBoneParent = this.getBoneParent.bind(this);
  SetBoneParent = this.setBoneParent.bind(this);
  GetBoneCFrame = this.getBoneCFrame.bind(this);
  SetBoneCFrame = this.setBoneCFrame.bind(this);
  GetBoneIsVirtual = this.getBoneIsVirtual.bind(this);
  SetBoneIsVirtual = this.setBoneIsVirtual.bind(this);
  GetVertexBones = this.getVertexBones.bind(this);
  SetVertexBones = this.setVertexBones.bind(this);
  GetVertexBoneWeights = this.getVertexBoneWeights.bind(this);
  SetVertexBoneWeights = this.setVertexBoneWeights.bind(this);
  GetFaceVertices = this.getFaceVertices.bind(this);
  SetFaceVertices = this.setFaceVertices.bind(this);
  GetFaceNormals = this.getFaceNormals.bind(this);
  SetFaceNormals = this.setFaceNormals.bind(this);
  GetFaceUVs = this.getFaceUVs.bind(this);
  SetFaceUVs = this.setFaceUVs.bind(this);
  GetFaceColors = this.getFaceColors.bind(this);
  SetFaceColors = this.setFaceColors.bind(this);
  GetVertexFaces = this.getVertexFaces.bind(this);
  GetAdjacentFaces = this.getAdjacentFaces.bind(this);
  GetAdjacentVertices = this.getAdjacentVertices.bind(this);
  GetVertexNormals = this.getVertexNormals.bind(this);
  GetVertexUVs = this.getVertexUVs.bind(this);
  GetVertexColors = this.getVertexColors.bind(this);
  GetVertexFaceNormal = this.getVertexFaceNormal.bind(this);
  SetVertexFaceNormal = this.setVertexFaceNormal.bind(this);
  GetVertexFaceUV = this.getVertexFaceUV.bind(this);
  SetVertexFaceUV = this.setVertexFaceUV.bind(this);
  GetVertexFaceColor = this.getVertexFaceColor.bind(this);
  SetVertexFaceColor = this.setVertexFaceColor.bind(this);
  GetFacesWithNormal = this.getFacesWithNormal.bind(this);
  GetFacesWithUV = this.getFacesWithUV.bind(this);
  GetFacesWithColor = this.getFacesWithColor.bind(this);
  GetFacesWithAttribute = this.getFacesWithAttribute.bind(this);
  GetVerticesWithNormal = this.getVerticesWithNormal.bind(this);
  GetVerticesWithUV = this.getVerticesWithUV.bind(this);
  GetVerticesWithColor = this.getVerticesWithColor.bind(this);
  GetVerticesWithAttribute = this.getVerticesWithAttribute.bind(this);
  GetFacsPoses = this.getFacsPoses.bind(this);
  GetFacsPose = this.getFacsPose.bind(this);
  SetFacsPose = this.setFacsPose.bind(this);
  SetFacsBonePose = this.setFacsBonePose.bind(this);
  GetFacsCorrectivePoses = this.getFacsCorrectivePoses.bind(this);
  GetFacsCorrectivePose = this.getFacsCorrectivePose.bind(this);
  SetFacsCorrectivePose = this.setFacsCorrectivePose.bind(this);
  BatchAdd = this.batchAdd.bind(this);
  BatchRemove = this.batchRemove.bind(this);
  BatchGetValues = this.batchGetValues.bind(this);
  BatchSetValues = this.batchSetValues.bind(this);
  BatchGetFaceAttributes = this.batchGetFaceAttributes.bind(this);
  BatchSetFaceAttributes = this.batchSetFaceAttributes.bind(this);
  BatchGetVertexAttributes = this.batchGetVertexAttributes.bind(this);
  BatchGetVertexFaceAttributes = this.batchGetVertexFaceAttributes.bind(this);
  BatchSetVertexFaceAttributes = this.batchSetVertexFaceAttributes.bind(this);
  FindClosestVertex = this.findClosestVertex.bind(this);
  FindVerticesWithinSphere = this.findVerticesWithinSphere.bind(this);
  FindClosestPointOnSurface = this.findClosestPointOnSurface.bind(this);
  RaycastLocal = this.raycastLocal.bind(this);
  MergeVertices = this.mergeVertices.bind(this);
  Triangulate = this.triangulate.bind(this);
  GetCenter = this.getCenter.bind(this);
  GetSize = this.getSize.bind(this);
  IdDebugString = this.idDebugString.bind(this);
  Clear = this.clear.bind(this);
  Destroy = this.destroy.bind(this);

  clear(): void {
    this.assertAlive();
    this.assertMutableTopology("clear");
    this.vertices.clear();
    this.normals.clear();
    this.uvs.clear();
    this.colors.clear();
    this.faces.clear();
    this.bones.clear();
    this.vertexBones.clear();
    this.vertexBoneWeights.clear();
    this.facsPoses.clear();
    this.facsCorrectivePoses.clear();
    this.markDirty();
  }

  destroy(): void {
    if (this.destroyed) return;
    this.vertices.clear();
    this.normals.clear();
    this.uvs.clear();
    this.colors.clear();
    this.faces.clear();
    this.bones.clear();
    this.vertexBones.clear();
    this.vertexBoneWeights.clear();
    this.facsPoses.clear();
    this.facsCorrectivePoses.clear();
    this.dirtyFlag = false;
    this.destroyed = true;
  }
}

const CRC32_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i += 1) {
    let c = i;
    for (let k = 0; k < 8; k += 1) {
      c = (c & 1) !== 0 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    table[i] = c >>> 0;
  }
  return table;
})();

function crc32(bytes: Uint8Array): number {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i += 1) {
    c = CRC32_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

function adler32(bytes: Uint8Array): number {
  // RFC 1950 Adler-32 with NMAX=5552 deferred modulo for ~10x speedup on large PNGs.
  let s1 = 1;
  let s2 = 0;
  let i = 0;
  const len = bytes.length;
  while (i < len) {
    const end = Math.min(len, i + 5552);
    for (; i < end; i += 1) {
      s1 += bytes[i];
      s2 += s1;
    }
    s1 %= 65521;
    s2 %= 65521;
  }
  return ((s2 << 16) | s1) >>> 0;
}

function writeU32BE(buf: Uint8Array, offset: number, val: number): void {
  buf[offset] = (val >>> 24) & 0xff;
  buf[offset + 1] = (val >>> 16) & 0xff;
  buf[offset + 2] = (val >>> 8) & 0xff;
  buf[offset + 3] = val & 0xff;
}

function pngChunk(type: string, data: Uint8Array): Uint8Array {
  const out = new Uint8Array(12 + data.length);
  writeU32BE(out, 0, data.length);
  for (let i = 0; i < 4; i += 1) {
    out[4 + i] = type.charCodeAt(i);
  }
  out.set(data, 8);
  const crc = crc32(out.subarray(4, 8 + data.length));
  writeU32BE(out, 8 + data.length, crc);
  return out;
}

function encodeUncompressedPng(width: number, height: number, pixels: Uint8ClampedArray): Uint8Array {
  const stride = width * 4;
  const raw = new Uint8Array((stride + 1) * height);
  for (let y = 0; y < height; y += 1) {
    const rowStart = y * (stride + 1);
    raw[rowStart] = 0; // filter type 0 (None)
    raw.set(pixels.subarray(y * stride, (y + 1) * stride), rowStart + 1);
  }

  // Wrap raw scanlines in a zlib stream using uncompressed DEFLATE stored blocks.
  const maxBlock = 65535;
  const blockCount = Math.max(1, Math.ceil(raw.length / maxBlock));
  const zlib = new Uint8Array(2 + raw.length + blockCount * 5 + 4);
  zlib[0] = 0x78;
  zlib[1] = 0x01;
  let pos = 2;
  let offset = 0;
  for (let b = 0; b < blockCount; b += 1) {
    const len = Math.min(maxBlock, raw.length - offset);
    const isFinal = b === blockCount - 1 ? 1 : 0;
    zlib[pos++] = isFinal;
    zlib[pos++] = len & 0xff;
    zlib[pos++] = (len >>> 8) & 0xff;
    const nlen = ~len & 0xffff;
    zlib[pos++] = nlen & 0xff;
    zlib[pos++] = (nlen >>> 8) & 0xff;
    zlib.set(raw.subarray(offset, offset + len), pos);
    pos += len;
    offset += len;
  }
  writeU32BE(zlib, pos, adler32(raw));

  const sig = new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10]);
  const ihdrData = new Uint8Array(13);
  writeU32BE(ihdrData, 0, width);
  writeU32BE(ihdrData, 4, height);
  ihdrData[8] = 8; // bit depth
  ihdrData[9] = 6; // RGBA
  ihdrData[10] = 0; // compression
  ihdrData[11] = 0; // filter
  ihdrData[12] = 0; // interlace

  const ihdr = pngChunk("IHDR", ihdrData);
  const idat = pngChunk("IDAT", zlib);
  const iend = pngChunk("IEND", new Uint8Array(0));

  const total = sig.length + ihdr.length + idat.length + iend.length;
  const out = new Uint8Array(total);
  let p = 0;
  out.set(sig, p);
  p += sig.length;
  out.set(ihdr, p);
  p += ihdr.length;
  out.set(idat, p);
  p += idat.length;
  out.set(iend, p);
  return out;
}

function bytesToBase64(bytes: Uint8Array): string {
  const g = globalThis as { Buffer?: { from(b: Uint8Array): { toString(enc: string): string } } };
  if (g.Buffer) {
    return g.Buffer.from(bytes).toString("base64");
  }
  let binary = "";
  for (let i = 0; i < bytes.length; i += 1) {
    binary += String.fromCharCode(bytes[i]);
  }
  return btoa(binary);
}

/**
 * EditableImage runtime representation backed by an RGBA Uint8ClampedArray.
 */
export class EditableImage {
  readonly id: number;
  readonly label: string;
  private widthValue: number;
  private heightValue: number;
  private pixels: Uint8ClampedArray;
  private dirtyFlag = true;
  private dirtyMinX = 0;
  private dirtyMinY = 0;
  private dirtyMaxX = -1;
  private dirtyMaxY = -1;
  private destroyed = false;
  private revision = 1;

  constructor(width: number, height: number, fillRgba?: RgbaInput, id = 0, label = "EditableImage") {
    const w = validateImageDimension(width, "width");
    const h = validateImageDimension(height, "height");
    this.id = id;
    this.label = label;
    this.widthValue = w;
    this.heightValue = h;
    this.pixels = new Uint8ClampedArray(w * h * 4);
    this.dirtyMinX = 0;
    this.dirtyMinY = 0;
    this.dirtyMaxX = w - 1;
    this.dirtyMaxY = h - 1;

    if (fillRgba) {
      const [r, g, b, a] = toRgbaBytes(fillRgba, 255);
      for (let i = 0; i < this.pixels.length; i += 4) {
        this.pixels[i] = r;
        this.pixels[i + 1] = g;
        this.pixels[i + 2] = b;
        this.pixels[i + 3] = a;
      }
    }
  }

  get width(): number {
    return this.widthValue;
  }

  get height(): number {
    return this.heightValue;
  }

  get Size(): Vec2 {
    return [this.widthValue, this.heightValue];
  }

  private assertAlive(): void {
    if (this.destroyed) {
      throw new Error(`EditableImage ${this.id} has been destroyed`);
    }
  }

  private markDirty(): void {
    this.dirtyFlag = true;
    this.dirtyMinX = 0;
    this.dirtyMinY = 0;
    this.dirtyMaxX = this.widthValue - 1;
    this.dirtyMaxY = this.heightValue - 1;
    this.revision += 1;
  }

  private markDirtyRect(x0: number, y0: number, x1: number, y1: number): void {
    const cx0 = Math.max(0, Math.floor(x0));
    const cy0 = Math.max(0, Math.floor(y0));
    const cx1 = Math.min(this.widthValue - 1, Math.floor(x1));
    const cy1 = Math.min(this.heightValue - 1, Math.floor(y1));
    if (cx0 > cx1 || cy0 > cy1) return;
    if (!this.dirtyFlag || this.dirtyMaxX < this.dirtyMinX) {
      this.dirtyMinX = cx0;
      this.dirtyMinY = cy0;
      this.dirtyMaxX = cx1;
      this.dirtyMaxY = cy1;
    } else {
      if (cx0 < this.dirtyMinX) this.dirtyMinX = cx0;
      if (cy0 < this.dirtyMinY) this.dirtyMinY = cy0;
      if (cx1 > this.dirtyMaxX) this.dirtyMaxX = cx1;
      if (cy1 > this.dirtyMaxY) this.dirtyMaxY = cy1;
    }
    this.dirtyFlag = true;
    this.revision += 1;
  }

  isDirty(): boolean {
    return this.dirtyFlag;
  }

  getDirtyRect(): EditableImageDirtyRect | null {
    if (!this.dirtyFlag || this.dirtyMaxX < this.dirtyMinX || this.dirtyMaxY < this.dirtyMinY) {
      return null;
    }
    return {
      x: this.dirtyMinX,
      y: this.dirtyMinY,
      width: this.dirtyMaxX - this.dirtyMinX + 1,
      height: this.dirtyMaxY - this.dirtyMinY + 1,
    };
  }

  /**
   * Extract tightly packed RGBA bytes for the current dirty rect, ready for
   * incremental WebGL2 `gl.texSubImage2D(target, 0, rect.x, rect.y, rect.width, rect.height, ...)`.
   */
  extractDirtyRectPixels(): { rect: EditableImageDirtyRect; pixels: Uint8ClampedArray } | null {
    this.assertAlive();
    const rect = this.getDirtyRect();
    if (!rect) return null;
    return {
      rect,
      pixels: this.readPixelsBuffer(rect.x, rect.y, rect.width, rect.height),
    };
  }

  getVersion(): number {
    return this.revision;
  }

  markClean(): void {
    this.dirtyFlag = false;
    this.dirtyMinX = 0;
    this.dirtyMinY = 0;
    this.dirtyMaxX = -1;
    this.dirtyMaxY = -1;
  }

  isDestroyed(): boolean {
    return this.destroyed;
  }

  getPixel(x: number, y: number): RgbaTuple {
    this.assertAlive();
    const px = Math.floor(x);
    const py = Math.floor(y);
    if (
      !Number.isFinite(px) ||
      !Number.isFinite(py) ||
      px < 0 ||
      px >= this.widthValue ||
      py < 0 ||
      py >= this.heightValue
    ) {
      return [0, 0, 0, 0];
    }
    const idx = (py * this.widthValue + px) * 4;
    return [
      this.pixels[idx],
      this.pixels[idx + 1],
      this.pixels[idx + 2],
      this.pixels[idx + 3],
    ];
  }

  setPixel(
    x: number,
    y: number,
    rgba: RgbaInput,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    const px = Math.floor(x);
    const py = Math.floor(y);
    if (
      !Number.isFinite(px) ||
      !Number.isFinite(py) ||
      px < 0 ||
      px >= this.widthValue ||
      py < 0 ||
      py >= this.heightValue
    ) {
      return;
    }
    const col = toRgbaBytes(rgba, 255);
    const idx = (py * this.widthValue + px) * 4;
    compositePixel(
      this.pixels,
      idx,
      col[0],
      col[1],
      col[2],
      col[3],
      resolveCombineType(mode),
      alphaType,
    );
    this.markDirtyRect(px, py, px, py);
  }

  /** Sample RGBA bytes at normalized UV coordinates (u, v in [0, 1]) using premultiplied bilinear filtering. */
  sampleBilinear(u: number, v: number): RgbaTuple {
    this.assertAlive();
    if (!Number.isFinite(u) || !Number.isFinite(v)) {
      return [0, 0, 0, 0];
    }
    return sampleBilinearPremultiplied(
      this.pixels,
      this.widthValue,
      this.heightValue,
      clampUnit(u) * (this.widthValue - 1),
      clampUnit(v) * (this.heightValue - 1),
    );
  }

  /** Extract a rectangular region into a new standalone EditableImage. */
  copyRegion(x: number, y: number, w: number, h: number, label?: string, newId = 0): EditableImage {
    this.assertAlive();
    const cw = validateImageDimension(w, "width");
    const ch = validateImageDimension(h, "height");
    const out = new EditableImage(cw, ch, undefined, newId, label ?? `${this.label}_Region`);
    const bytes = this.readPixelsBuffer(x, y, cw, ch);
    out.pixels.set(bytes);
    return out;
  }

  clone(label?: string, newId = 0): EditableImage {
    this.assertAlive();
    const copy = new EditableImage(this.widthValue, this.heightValue, undefined, newId, label ?? this.label);
    copy.pixels.set(this.pixels);
    return copy;
  }

  getBuffer(): Uint8ClampedArray {
    return this.pixels;
  }

  readPixelsBuffer(pos: Vec2Input, size: Vec2Input): Uint8ClampedArray;
  readPixelsBuffer(x: number, y: number, w: number, h: number): Uint8ClampedArray;
  readPixelsBuffer(
    xOrPos: number | Vec2Input,
    yOrSize: number | Vec2Input,
    wArg?: number,
    hArg?: number,
  ): Uint8ClampedArray {
    this.assertAlive();
    let x: number;
    let y: number;
    let w: number;
    let h: number;
    if (isVec2Input(xOrPos) && isVec2Input(yOrSize)) {
      const p = toVec2(xOrPos);
      const s = toVec2(yOrSize);
      x = p[0];
      y = p[1];
      w = s[0];
      h = s[1];
    } else {
      x = xOrPos as number;
      y = yOrSize as number;
      w = wArg ?? 0;
      h = hArg ?? 0;
    }

    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(w) || !Number.isFinite(h)) {
      throw new RangeError(`readPixelsBuffer arguments must be finite numbers`);
    }
    const rx = Math.floor(x);
    const ry = Math.floor(y);
    const rw = Math.floor(w);
    const rh = Math.floor(h);
    if (rw < 0 || rh < 0) {
      throw new RangeError(`readPixelsBuffer size must be non-negative, got (${rw}, ${rh})`);
    }
    if (rw > MAX_EDITABLE_IMAGE_SIZE || rh > MAX_EDITABLE_IMAGE_SIZE) {
      throw new RangeError(
        `readPixelsBuffer size (${rw}, ${rh}) exceeds max dimension ${MAX_EDITABLE_IMAGE_SIZE}`,
      );
    }

    const out = new Uint8ClampedArray(rw * rh * 4);
    if (rw === 0 || rh === 0) return out;

    const srcStartX = Math.max(0, rx);
    const srcStartY = Math.max(0, ry);
    const srcEndX = Math.min(this.widthValue, rx + rw);
    const srcEndY = Math.min(this.heightValue, ry + rh);
    if (srcStartX >= srcEndX || srcStartY >= srcEndY) {
      return out;
    }

    const copyCols = srcEndX - srcStartX;
    const copyBytes = copyCols * 4;
    const dstOffsetX = (srcStartX - rx) * 4;

    for (let sy = srcStartY; sy < srcEndY; sy += 1) {
      const srcOff = (sy * this.widthValue + srcStartX) * 4;
      const dstOff = (sy - ry) * rw * 4 + dstOffsetX;
      out.set(this.pixels.subarray(srcOff, srcOff + copyBytes), dstOff);
    }
    return out;
  }

  writePixelsBuffer(
    pos: Vec2Input,
    size: Vec2Input,
    data: Uint8ClampedArray | Uint8Array | ArrayBuffer | ArrayBufferView | ArrayLike<number>,
  ): void;
  writePixelsBuffer(
    x: number,
    y: number,
    w: number,
    h: number,
    data: Uint8ClampedArray | Uint8Array | ArrayBuffer | ArrayBufferView | ArrayLike<number>,
  ): void;
  writePixelsBuffer(
    xOrPos: number | Vec2Input,
    yOrSize: number | Vec2Input,
    wOrData: number | Uint8ClampedArray | Uint8Array | ArrayBuffer | ArrayBufferView | ArrayLike<number>,
    hArg?: number,
    dataArg?: Uint8ClampedArray | Uint8Array | ArrayBuffer | ArrayBufferView | ArrayLike<number>,
  ): void {
    this.assertAlive();
    let x: number;
    let y: number;
    let w: number;
    let h: number;
    let rawData: Uint8ClampedArray | Uint8Array | ArrayBuffer | ArrayBufferView | ArrayLike<number>;

    if (isVec2Input(xOrPos) && isVec2Input(yOrSize)) {
      const p = toVec2(xOrPos);
      const s = toVec2(yOrSize);
      x = p[0];
      y = p[1];
      w = s[0];
      h = s[1];
      rawData = wOrData as Uint8ClampedArray | Uint8Array | ArrayBuffer | ArrayBufferView | ArrayLike<number>;
    } else {
      x = xOrPos as number;
      y = yOrSize as number;
      w = wOrData as number;
      h = hArg ?? 0;
      rawData = dataArg as Uint8ClampedArray | Uint8Array | ArrayBuffer | ArrayBufferView | ArrayLike<number>;
    }

    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(w) || !Number.isFinite(h)) {
      throw new RangeError(`writePixelsBuffer arguments must be finite numbers`);
    }
    const wx = Math.floor(x);
    const wy = Math.floor(y);
    const ww = Math.floor(w);
    const wh = Math.floor(h);
    if (ww < 0 || wh < 0) {
      throw new RangeError(`writePixelsBuffer size must be non-negative, got (${ww}, ${wh})`);
    }
    if (ww > MAX_EDITABLE_IMAGE_SIZE || wh > MAX_EDITABLE_IMAGE_SIZE) {
      throw new RangeError(
        `writePixelsBuffer size (${ww}, ${wh}) exceeds max dimension ${MAX_EDITABLE_IMAGE_SIZE}`,
      );
    }

    const data: Uint8ClampedArray | Uint8Array | ArrayLike<number> =
      rawData instanceof ArrayBuffer
        ? new Uint8Array(rawData)
        : rawData instanceof Uint8ClampedArray || rawData instanceof Uint8Array
          ? rawData
          : ArrayBuffer.isView(rawData)
            ? new Uint8Array(rawData.buffer, rawData.byteOffset, rawData.byteLength)
            : rawData;
    const expected = ww * wh * 4;
    if (!data || data.length < expected) {
      throw new Error(
        `writePixelsBuffer expected at least ${expected} bytes, got ${data ? data.length : 0}`,
      );
    }
    if (ww === 0 || wh === 0) return;

    const dstStartX = Math.max(0, wx);
    const dstStartY = Math.max(0, wy);
    const dstEndX = Math.min(this.widthValue, wx + ww);
    const dstEndY = Math.min(this.heightValue, wy + wh);
    if (dstStartX >= dstEndX || dstStartY >= dstEndY) {
      return;
    }

    const copyCols = dstEndX - dstStartX;
    const copyBytes = copyCols * 4;
    const srcOffsetX = (dstStartX - wx) * 4;

    if (data instanceof Uint8ClampedArray || data instanceof Uint8Array) {
      for (let dy = dstStartY; dy < dstEndY; dy += 1) {
        const srcOff = (dy - wy) * ww * 4 + srcOffsetX;
        const dstOff = (dy * this.widthValue + dstStartX) * 4;
        this.pixels.set(data.subarray(srcOff, srcOff + copyBytes), dstOff);
      }
    } else {
      for (let dy = dstStartY; dy < dstEndY; dy += 1) {
        const srcRowOff = (dy - wy) * ww * 4 + srcOffsetX;
        const dstRowOff = (dy * this.widthValue + dstStartX) * 4;
        for (let b = 0; b < copyBytes; b += 1) {
          this.pixels[dstRowOff + b] = data[srcRowOff + b];
        }
      }
    }
    this.markDirtyRect(dstStartX, dstStartY, dstEndX - 1, dstEndY - 1);
  }

  private plotPixel(
    x: number,
    y: number,
    rgba: RgbaTuple,
    mode = ImageCombineType.BlendSourceOver,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    const px = Math.floor(x);
    const py = Math.floor(y);
    if (px < 0 || px >= this.widthValue || py < 0 || py >= this.heightValue) return;
    const idx = (py * this.widthValue + px) * 4;
    compositePixel(this.pixels, idx, rgba[0], rgba[1], rgba[2], rgba[3], mode, alphaType);
  }

  drawCircle(
    cx: number,
    cy: number,
    r: number,
    rgba: RgbaInput,
    filled = true,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    if (!Number.isFinite(cx) || !Number.isFinite(cy) || !Number.isFinite(r)) {
      return;
    }
    const col = toRgbaBytes(rgba, 255);
    const combineMode = resolveCombineType(mode);
    const radius = Math.max(0, Math.floor(r));
    const icx = Math.floor(cx);
    const icy = Math.floor(cy);
    const r2 = radius * radius;

    if (filled) {
      const minY = Math.max(0, icy - radius);
      const maxY = Math.min(this.heightValue - 1, icy + radius);
      const minX = Math.max(0, icx - radius);
      const maxX = Math.min(this.widthValue - 1, icx + radius);
      const fastOverwrite =
        combineMode === ImageCombineType.Overwrite &&
        resolveAlphaType(alphaType) === ImageAlphaType.Default;
      if (fastOverwrite) {
        const spanBuf = new Uint8ClampedArray((maxX - minX + 1) * 4);
        for (let i = 0; i < spanBuf.length; i += 4) {
          spanBuf[i] = col[0];
          spanBuf[i + 1] = col[1];
          spanBuf[i + 2] = col[2];
          spanBuf[i + 3] = col[3];
        }
        for (let y = minY; y <= maxY; y += 1) {
          const dy = y - icy;
          const rem = r2 - dy * dy;
          if (rem < 0) continue;
          const halfSpan = Math.floor(Math.sqrt(rem));
          const sx0 = Math.max(minX, icx - halfSpan);
          const sx1 = Math.min(maxX, icx + halfSpan);
          if (sx0 <= sx1) {
            const bytes = (sx1 - sx0 + 1) * 4;
            this.pixels.set(spanBuf.subarray(0, bytes), (y * this.widthValue + sx0) * 4);
          }
        }
      } else {
        for (let y = minY; y <= maxY; y += 1) {
          const dy = y - icy;
          const dy2 = dy * dy;
          for (let x = minX; x <= maxX; x += 1) {
            const dx = x - icx;
            if (dx * dx + dy2 <= r2) {
              this.plotPixel(x, y, col, combineMode, alphaType);
            }
          }
        }
      }
    } else if (radius === 0) {
      this.plotPixel(icx, icy, col, combineMode, alphaType);
    } else {
      let x = radius;
      let y = 0;
      let err = 1 - x;
      while (x >= y) {
        // Deduplicate cardinal (y === 0) and diagonal (x === y) pixels so
        // translucent strokes are composited exactly once per pixel.
        if (y === 0) {
          this.plotPixel(icx + x, icy, col, combineMode, alphaType);
          this.plotPixel(icx - x, icy, col, combineMode, alphaType);
          this.plotPixel(icx, icy + x, col, combineMode, alphaType);
          this.plotPixel(icx, icy - x, col, combineMode, alphaType);
        } else if (x === y) {
          this.plotPixel(icx + x, icy + y, col, combineMode, alphaType);
          this.plotPixel(icx - x, icy + y, col, combineMode, alphaType);
          this.plotPixel(icx - x, icy - y, col, combineMode, alphaType);
          this.plotPixel(icx + x, icy - y, col, combineMode, alphaType);
        } else {
          this.plotPixel(icx + x, icy + y, col, combineMode, alphaType);
          this.plotPixel(icx + y, icy + x, col, combineMode, alphaType);
          this.plotPixel(icx - y, icy + x, col, combineMode, alphaType);
          this.plotPixel(icx - x, icy + y, col, combineMode, alphaType);
          this.plotPixel(icx - x, icy - y, col, combineMode, alphaType);
          this.plotPixel(icx - y, icy - x, col, combineMode, alphaType);
          this.plotPixel(icx + y, icy - x, col, combineMode, alphaType);
          this.plotPixel(icx + x, icy - y, col, combineMode, alphaType);
        }
        y += 1;
        if (err < 0) {
          err += 2 * y + 1;
        } else {
          x -= 1;
          err += 2 * (y - x) + 1;
        }
      }
    }
    this.markDirtyRect(icx - radius, icy - radius, icx + radius, icy + radius);
  }

  /**
   * Draw an axis-aligned ellipse centered at (cx, cy) with radii (rx, ry).
   * Supports filled scanline rasterization and 1px outline with tight dirty-rect tracking.
   */
  drawEllipse(
    cx: number,
    cy: number,
    rx: number,
    ry: number,
    rgba: RgbaInput,
    filled = true,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    if (
      !Number.isFinite(cx) ||
      !Number.isFinite(cy) ||
      !Number.isFinite(rx) ||
      !Number.isFinite(ry)
    ) {
      return;
    }
    const arx = Math.max(0, Math.floor(rx));
    const ary = Math.max(0, Math.floor(ry));
    const icx = Math.floor(cx);
    const icy = Math.floor(cy);
    const col = toRgbaBytes(rgba, 255);
    const combineMode = resolveCombineType(mode);

    if (arx === 0 || ary === 0) {
      this.drawLine(icx - arx, icy - ary, icx + arx, icy + ary, col, 1, combineMode, alphaType);
      return;
    }

    const minX = Math.max(0, icx - arx);
    const maxX = Math.min(this.widthValue - 1, icx + arx);
    const minY = Math.max(0, icy - ary);
    const maxY = Math.min(this.heightValue - 1, icy + ary);
    if (minX > maxX || minY > maxY) return;

    if (filled) {
      const invRx2 = 1 / (arx * arx);
      const invRy2 = 1 / (ary * ary);
      for (let y = minY; y <= maxY; y += 1) {
        const dy = y - icy;
        const rem = 1 - dy * dy * invRy2;
        if (rem < 0) continue;
        const halfW = Math.floor(Math.sqrt(rem / invRx2));
        const sx0 = Math.max(minX, icx - halfW);
        const sx1 = Math.min(maxX, icx + halfW);
        for (let x = sx0; x <= sx1; x += 1) {
          this.plotPixel(x, y, col, combineMode, alphaType);
        }
      }
    } else {
      const steps = Math.max(16, Math.ceil(2 * Math.PI * Math.max(arx, ary)));
      let prevX = icx + arx;
      let prevY = icy;
      for (let i = 1; i <= steps; i += 1) {
        const theta = (i / steps) * Math.PI * 2;
        const nx = Math.round(icx + Math.cos(theta) * arx);
        const ny = Math.round(icy + Math.sin(theta) * ary);
        this.drawLine(prevX, prevY, nx, ny, col, 1, combineMode, alphaType);
        prevX = nx;
        prevY = ny;
      }
    }
    this.markDirtyRect(minX, minY, maxX, maxY);
  }

  drawLine(
    x0: number,
    y0: number,
    x1: number,
    y1: number,
    rgba: RgbaInput,
    thickness = 1,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    if (
      !Number.isFinite(x0) ||
      !Number.isFinite(y0) ||
      !Number.isFinite(x1) ||
      !Number.isFinite(y1) ||
      !Number.isFinite(thickness)
    ) {
      return;
    }
    const col = toRgbaBytes(rgba, 255);
    const combineMode = resolveCombineType(mode);
    const t = Math.max(1, Math.floor(thickness));

    if (t <= 1) {
      const clipped = clipLineSegment(
        Math.floor(x0),
        Math.floor(y0),
        Math.floor(x1),
        Math.floor(y1),
        0,
        0,
        this.widthValue - 1,
        this.heightValue - 1,
      );
      if (!clipped) return;

      let ix0 = Math.round(clipped[0]);
      let iy0 = Math.round(clipped[1]);
      const ix1 = Math.round(clipped[2]);
      const iy1 = Math.round(clipped[3]);
      const dMinX = Math.min(ix0, ix1);
      const dMaxX = Math.max(ix0, ix1);
      const dMinY = Math.min(iy0, iy1);
      const dMaxY = Math.max(iy0, iy1);
      const dx = Math.abs(ix1 - ix0);
      const dy = -Math.abs(iy1 - iy0);
      const sx = ix0 < ix1 ? 1 : -1;
      const sy = iy0 < iy1 ? 1 : -1;
      let err = dx + dy;

      while (true) {
        this.plotPixel(ix0, iy0, col, combineMode, alphaType);
        if (ix0 === ix1 && iy0 === iy1) break;
        const e2 = 2 * err;
        if (e2 >= dy) {
          err += dy;
          ix0 += sx;
        }
        if (e2 <= dx) {
          err += dx;
          iy0 += sy;
        }
      }
      this.markDirtyRect(dMinX, dMinY, dMaxX, dMaxY);
      return;
    }

    // Thick line: rasterize capsule over clipped bounding box so each pixel is
    // composited at most once (prevents alpha compounding on semi-transparent lines).
    const brushR = (t - 1) * 0.5;
    const br2 = brushR * brushR + 0.25;
    const pad = Math.ceil(brushR) + 1;
    const clipped = clipLineSegment(
      x0,
      y0,
      x1,
      y1,
      -pad,
      -pad,
      this.widthValue - 1 + pad,
      this.heightValue - 1 + pad,
    );
    if (!clipped) return;

    const ax = Math.floor(x0);
    const ay = Math.floor(y0);
    const bx = Math.floor(x1);
    const by = Math.floor(y1);
    const abx = bx - ax;
    const aby = by - ay;
    const abLenSq = abx * abx + aby * aby;

    const minX = Math.max(0, Math.floor(Math.min(clipped[0], clipped[2]) - pad));
    const maxX = Math.min(this.widthValue - 1, Math.ceil(Math.max(clipped[0], clipped[2]) + pad));
    const minY = Math.max(0, Math.floor(Math.min(clipped[1], clipped[3]) - pad));
    const maxY = Math.min(this.heightValue - 1, Math.ceil(Math.max(clipped[1], clipped[3]) + pad));

    for (let py = minY; py <= maxY; py += 1) {
      for (let px = minX; px <= maxX; px += 1) {
        let distSq: number;
        if (abLenSq <= 1e-8) {
          const dx = px - ax;
          const dy = py - ay;
          distSq = dx * dx + dy * dy;
        } else {
          let proj = ((px - ax) * abx + (py - ay) * aby) / abLenSq;
          if (proj < 0) proj = 0;
          else if (proj > 1) proj = 1;
          const cx = ax + proj * abx;
          const cy = ay + proj * aby;
          const dx = px - cx;
          const dy = py - cy;
          distSq = dx * dx + dy * dy;
        }
        if (distSq <= br2) {
          this.plotPixel(px, py, col, combineMode, alphaType);
        }
      }
    }
    this.markDirtyRect(minX, minY, maxX, maxY);
  }

  drawRectangle(
    x: number,
    y: number,
    w: number,
    h: number,
    rgba: RgbaInput,
    filled = true,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(w) || !Number.isFinite(h)) {
      return;
    }
    const col = toRgbaBytes(rgba, 255);
    const combineMode = resolveCombineType(mode);
    const rx = Math.floor(x);
    const ry = Math.floor(y);
    const rw = Math.floor(w);
    const rh = Math.floor(h);
    if (rw <= 0 || rh <= 0) return;

    const minX = Math.max(0, rx);
    const minY = Math.max(0, ry);
    const maxX = Math.min(this.widthValue - 1, rx + rw - 1);
    const maxY = Math.min(this.heightValue - 1, ry + rh - 1);
    if (minX > maxX || minY > maxY) return;

    if (filled) {
      if (
        combineMode === ImageCombineType.Overwrite &&
        resolveAlphaType(alphaType) === ImageAlphaType.Default
      ) {
        const spanW = maxX - minX + 1;
        const rowBuf = new Uint8ClampedArray(spanW * 4);
        for (let i = 0; i < rowBuf.length; i += 4) {
          rowBuf[i] = col[0];
          rowBuf[i + 1] = col[1];
          rowBuf[i + 2] = col[2];
          rowBuf[i + 3] = col[3];
        }
        for (let py = minY; py <= maxY; py += 1) {
          this.pixels.set(rowBuf, (py * this.widthValue + minX) * 4);
        }
      } else {
        for (let py = minY; py <= maxY; py += 1) {
          for (let px = minX; px <= maxX; px += 1) {
            this.plotPixel(px, py, col, combineMode, alphaType);
          }
        }
      }
    } else {
      const top = ry;
      const bottom = ry + rh - 1;
      const left = rx;
      const right = rx + rw - 1;
      if (top >= 0 && top < this.heightValue) {
        for (let px = minX; px <= maxX; px += 1) {
          this.plotPixel(px, top, col, combineMode, alphaType);
        }
      }
      if (bottom !== top && bottom >= 0 && bottom < this.heightValue) {
        for (let px = minX; px <= maxX; px += 1) {
          this.plotPixel(px, bottom, col, combineMode, alphaType);
        }
      }
      const vertStart = Math.max(0, top + 1);
      const vertEnd = Math.min(this.heightValue - 1, bottom - 1);
      if (left >= 0 && left < this.widthValue) {
        for (let py = vertStart; py <= vertEnd; py += 1) {
          this.plotPixel(left, py, col, combineMode, alphaType);
        }
      }
      if (right !== left && right >= 0 && right < this.widthValue) {
        for (let py = vertStart; py <= vertEnd; py += 1) {
          this.plotPixel(right, py, col, combineMode, alphaType);
        }
      }
    }
    this.markDirtyRect(minX, minY, maxX, maxY);
  }

  drawTriangle(
    p0Input: Vec2Input,
    p1Input: Vec2Input,
    p2Input: Vec2Input,
    rgba: RgbaInput,
    filled = true,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    const p0 = toVec2(p0Input);
    const p1 = toVec2(p1Input);
    const p2 = toVec2(p2Input);
    if (
      !Number.isFinite(p0[0]) ||
      !Number.isFinite(p0[1]) ||
      !Number.isFinite(p1[0]) ||
      !Number.isFinite(p1[1]) ||
      !Number.isFinite(p2[0]) ||
      !Number.isFinite(p2[1])
    ) {
      return;
    }

    if (!filled) {
      this.drawLine(p0[0], p0[1], p1[0], p1[1], rgba, 1, mode, alphaType);
      this.drawLine(p1[0], p1[1], p2[0], p2[1], rgba, 1, mode, alphaType);
      this.drawLine(p2[0], p2[1], p0[0], p0[1], rgba, 1, mode, alphaType);
      return;
    }

    const col = toRgbaBytes(rgba, 255);
    const combineMode = resolveCombineType(mode);
    const minX = Math.max(0, Math.floor(Math.min(p0[0], p1[0], p2[0])));
    const maxX = Math.min(this.widthValue - 1, Math.ceil(Math.max(p0[0], p1[0], p2[0])));
    const minY = Math.max(0, Math.floor(Math.min(p0[1], p1[1], p2[1])));
    const maxY = Math.min(this.heightValue - 1, Math.ceil(Math.max(p0[1], p1[1], p2[1])));
    if (minX > maxX || minY > maxY) return;

    const area =
      (p1[0] - p0[0]) * (p2[1] - p0[1]) - (p1[1] - p0[1]) * (p2[0] - p0[0]);
    if (Math.abs(area) <= 1e-8) return;
    const sign = area > 0 ? 1 : -1;

    // Precompute edge-function increments (d/dx, d/dy) for fast scanline evaluation.
    const a0 = -(p1[1] - p0[1]) * sign;
    const b0 = (p1[0] - p0[0]) * sign;
    const a1 = -(p2[1] - p1[1]) * sign;
    const b1 = (p2[0] - p1[0]) * sign;
    const a2 = -(p0[1] - p2[1]) * sign;
    const b2 = (p0[0] - p2[0]) * sign;

    const startX = minX + 0.5;
    const startY = minY + 0.5;
    let rowW0 = ((p1[0] - p0[0]) * (startY - p0[1]) - (p1[1] - p0[1]) * (startX - p0[0])) * sign;
    let rowW1 = ((p2[0] - p1[0]) * (startY - p1[1]) - (p2[1] - p1[1]) * (startX - p1[0])) * sign;
    let rowW2 = ((p0[0] - p2[0]) * (startY - p2[1]) - (p0[1] - p2[1]) * (startX - p2[0])) * sign;

    const fastOverwrite =
      combineMode === ImageCombineType.Overwrite &&
      resolveAlphaType(alphaType) === ImageAlphaType.Default;

    for (let py = minY; py <= maxY; py += 1) {
      let w0 = rowW0;
      let w1 = rowW1;
      let w2 = rowW2;
      const rowOff = py * this.widthValue;
      for (let px = minX; px <= maxX; px += 1) {
        if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
          if (fastOverwrite) {
            const idx = (rowOff + px) * 4;
            this.pixels[idx] = col[0];
            this.pixels[idx + 1] = col[1];
            this.pixels[idx + 2] = col[2];
            this.pixels[idx + 3] = col[3];
          } else {
            this.plotPixel(px, py, col, combineMode, alphaType);
          }
        }
        w0 += a0;
        w1 += a1;
        w2 += a2;
      }
      rowW0 += b0;
      rowW1 += b1;
      rowW2 += b2;
    }
    this.markDirtyRect(minX, minY, maxX, maxY);
  }

  /**
   * Draw an axis-aligned rounded rectangle using signed-distance edge evaluation.
   * Supports filled and 1px outline modes with tight dirty-rect tracking.
   */
  drawRoundedRect(
    x: number,
    y: number,
    w: number,
    h: number,
    cornerRadius: number,
    rgba: RgbaInput,
    filled = true,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    if (
      !Number.isFinite(x) ||
      !Number.isFinite(y) ||
      !Number.isFinite(w) ||
      !Number.isFinite(h) ||
      !Number.isFinite(cornerRadius)
    ) {
      return;
    }
    const rx = Math.floor(x);
    const ry = Math.floor(y);
    const rw = Math.floor(w);
    const rh = Math.floor(h);
    if (rw <= 0 || rh <= 0) return;

    const r = Math.max(0, Math.min(cornerRadius, rw * 0.5, rh * 0.5));
    if (r <= 0) {
      this.drawRectangle(rx, ry, rw, rh, rgba, filled, mode, alphaType);
      return;
    }

    const minX = Math.max(0, rx);
    const minY = Math.max(0, ry);
    const maxX = Math.min(this.widthValue - 1, rx + rw - 1);
    const maxY = Math.min(this.heightValue - 1, ry + rh - 1);
    if (minX > maxX || minY > maxY) return;

    const col = toRgbaBytes(rgba, 255);
    const combineMode = resolveCombineType(mode);
    const cx = rx + rw * 0.5;
    const cy = ry + rh * 0.5;
    const bx = rw * 0.5 - r;
    const by = rh * 0.5 - r;

    for (let py = minY; py <= maxY; py += 1) {
      const qy = Math.abs(py + 0.5 - cy) - by;
      const maxQy = qy > 0 ? qy : 0;
      const minQy = qy < 0 ? qy : 0;
      for (let px = minX; px <= maxX; px += 1) {
        const qx = Math.abs(px + 0.5 - cx) - bx;
        const maxQx = qx > 0 ? qx : 0;
        const minQx = qx < 0 ? qx : 0;
        const sdf = Math.hypot(maxQx, maxQy) + Math.min(Math.max(qx, qy), 0) - r;
        if (filled ? sdf <= 0 : sdf <= 0 && sdf >= -1) {
          this.plotPixel(px, py, col, combineMode, alphaType);
        } else if (!filled && minQx < 0 && minQy < 0) {
          // Skip unused warning conceptually via interior check already done by sdf.
          continue;
        }
      }
    }
    this.markDirtyRect(minX, minY, maxX, maxY);
  }

  /**
   * Rasterize a closed 2D polygon (filled via even-odd scanline rule, or 1px outline).
   * Handles both convex and concave polygons safely with tight dirty-rect tracking.
   */
  drawPolygon(
    pointsInput: readonly Vec2Input[],
    rgba: RgbaInput,
    filled = true,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    if (!Array.isArray(pointsInput) || pointsInput.length < 2) return;
    const pts: Vec2[] = [];
    for (const p of pointsInput) {
      const v = toVec2(p);
      if (!Number.isFinite(v[0]) || !Number.isFinite(v[1])) return;
      pts.push(v);
    }

    if (!filled || pts.length === 2) {
      for (let i = 0; i < pts.length; i += 1) {
        const a = pts[i];
        const b = pts[(i + 1) % pts.length];
        this.drawLine(a[0], a[1], b[0], b[1], rgba, 1, mode, alphaType);
      }
      return;
    }

    let minX = Infinity;
    let maxX = -Infinity;
    let minY = Infinity;
    let maxY = -Infinity;
    for (const [px, py] of pts) {
      if (px < minX) minX = px;
      if (px > maxX) maxX = px;
      if (py < minY) minY = py;
      if (py > maxY) maxY = py;
    }
    const y0 = Math.max(0, Math.floor(minY));
    const y1 = Math.min(this.heightValue - 1, Math.ceil(maxY));
    const x0 = Math.max(0, Math.floor(minX));
    const x1 = Math.min(this.widthValue - 1, Math.ceil(maxX));
    if (x0 > x1 || y0 > y1) return;

    const col = toRgbaBytes(rgba, 255);
    const combineMode = resolveCombineType(mode);
    const n = pts.length;
    const nodes: number[] = [];

    for (let py = y0; py <= y1; py += 1) {
      const scanY = py + 0.5;
      nodes.length = 0;
      for (let i = 0, j = n - 1; i < n; j = i++) {
        const yi = pts[i][1];
        const yj = pts[j][1];
        if ((yi < scanY && yj >= scanY) || (yj < scanY && yi >= scanY)) {
          const xi = pts[i][0];
          const xj = pts[j][0];
          nodes.push(xi + ((scanY - yi) / (yj - yi)) * (xj - xi));
        }
      }
      nodes.sort((a, b) => a - b);
      for (let k = 0; k + 1 < nodes.length; k += 2) {
        const sx0 = Math.max(x0, Math.ceil(nodes[k] - 0.5));
        const sx1 = Math.min(x1, Math.floor(nodes[k + 1] - 0.5));
        for (let px = sx0; px <= sx1; px += 1) {
          this.plotPixel(px, py, col, combineMode, alphaType);
        }
      }
    }
    this.markDirtyRect(x0, y0, x1, y1);
  }

  drawImage(
    src: EditableImage,
    dx: number,
    dy: number,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    if (src.isDestroyed()) {
      throw new Error(`Source EditableImage ${src.id} has been destroyed`);
    }
    if (!Number.isFinite(dx) || !Number.isFinite(dy)) {
      return;
    }
    const combineMode = resolveCombineType(mode);
    const ix = Math.floor(dx);
    const iy = Math.floor(dy);
    const sw = src.width;
    const sh = src.height;
    // Snapshot when blitting onto self so overlapping offsets do not smear.
    const srcBuf = src === this ? new Uint8ClampedArray(this.pixels) : src.getBuffer();

    const startRow = Math.max(0, -iy);
    const endRow = Math.min(sh, this.heightValue - iy);
    const startCol = Math.max(0, -ix);
    const endCol = Math.min(sw, this.widthValue - ix);
    if (startRow >= endRow || startCol >= endCol) return;

    // Fast scanline memcpy path for Overwrite + Default alphaType.
    if (
      combineMode === ImageCombineType.Overwrite &&
      resolveAlphaType(alphaType) === ImageAlphaType.Default
    ) {
      const copyBytes = (endCol - startCol) * 4;
      for (let row = startRow; row < endRow; row += 1) {
        const srcOff = (row * sw + startCol) * 4;
        const dstOff = ((iy + row) * this.widthValue + (ix + startCol)) * 4;
        this.pixels.set(srcBuf.subarray(srcOff, srcOff + copyBytes), dstOff);
      }
      this.markDirtyRect(ix + startCol, iy + startRow, ix + endCol - 1, iy + endRow - 1);
      return;
    }

    for (let row = startRow; row < endRow; row += 1) {
      const ty = iy + row;
      const srcRowOff = row * sw;
      const dstRowOff = ty * this.widthValue;
      for (let col = startCol; col < endCol; col += 1) {
        const tx = ix + col;
        const sIdx = (srcRowOff + col) * 4;
        const dIdx = (dstRowOff + tx) * 4;
        compositePixel(
          this.pixels,
          dIdx,
          srcBuf[sIdx],
          srcBuf[sIdx + 1],
          srcBuf[sIdx + 2],
          srcBuf[sIdx + 3],
          combineMode,
          alphaType,
        );
      }
    }
    this.markDirtyRect(ix + startCol, iy + startRow, ix + endCol - 1, iy + endRow - 1);
  }

  drawImageTransformed(
    src: EditableImage,
    position: Vec2Input,
    scale: Vec2Input = [1, 1],
    rotationDeg = 0,
    options: {
      pivot?: Vec2Input;
      PivotPoint?: Vec2Input;
      combineType?: ImageCombineTypeValue;
      CombineType?: ImageCombineTypeValue;
      alphaType?: ImageAlphaTypeValue;
      AlphaType?: ImageAlphaTypeValue;
      samplingMode?: ResamplerModeValue;
      SamplingMode?: ResamplerModeValue;
    } = {},
  ): void {
    this.assertAlive();
    if (src.isDestroyed()) {
      throw new Error(`Source EditableImage ${src.id} has been destroyed`);
    }
    const pos = toVec2(position);
    const scl = toVec2(scale);
    const pivotInput = options.pivot ?? options.PivotPoint;
    const pivot = pivotInput ? toVec2(pivotInput) : [src.width * 0.5, src.height * 0.5];
    if (
      !Number.isFinite(pos[0]) ||
      !Number.isFinite(pos[1]) ||
      !Number.isFinite(scl[0]) ||
      !Number.isFinite(scl[1]) ||
      !Number.isFinite(rotationDeg) ||
      !Number.isFinite(pivot[0]) ||
      !Number.isFinite(pivot[1])
    ) {
      return;
    }
    if (Math.abs(scl[0]) <= 1e-8 || Math.abs(scl[1]) <= 1e-8) {
      return;
    }

    const combineMode = resolveCombineType(options.combineType ?? options.CombineType);
    const alphaType = options.alphaType ?? options.AlphaType ?? ImageAlphaType.Default;
    const sampling = resolveResamplerMode(options.samplingMode ?? options.SamplingMode);
    const sw = src.width;
    const sh = src.height;
    const srcBuf = src === this ? new Uint8ClampedArray(this.pixels) : src.getBuffer();

    const rad = (rotationDeg * Math.PI) / 180;
    const cos = Math.cos(rad);
    const sin = Math.sin(rad);

    // Forward-transform the 4 source corners to compute tight destination AABB.
    const corners: Vec2[] = [
      [0, 0],
      [sw, 0],
      [sw, sh],
      [0, sh],
    ];
    let minX = Infinity;
    let minY = Infinity;
    let maxX = -Infinity;
    let maxY = -Infinity;
    for (const [cx, cy] of corners) {
      const lx = (cx - pivot[0]) * scl[0];
      const ly = (cy - pivot[1]) * scl[1];
      const wx = pos[0] + lx * cos - ly * sin;
      const wy = pos[1] + lx * sin + ly * cos;
      if (wx < minX) minX = wx;
      if (wy < minY) minY = wy;
      if (wx > maxX) maxX = wx;
      if (wy > maxY) maxY = wy;
    }

    const x0 = Math.max(0, Math.floor(minX));
    const y0 = Math.max(0, Math.floor(minY));
    const x1 = Math.min(this.widthValue - 1, Math.ceil(maxX));
    const y1 = Math.min(this.heightValue - 1, Math.ceil(maxY));
    if (x0 > x1 || y0 > y1) return;

    const invSx = 1 / scl[0];
    const invSy = 1 / scl[1];

    for (let dy = y0; dy <= y1; dy += 1) {
      const ry = dy + 0.5 - pos[1];
      for (let dx = x0; dx <= x1; dx += 1) {
        const rx = dx + 0.5 - pos[0];
        const sx = (rx * cos + ry * sin) * invSx + pivot[0];
        const sy = (-rx * sin + ry * cos) * invSy + pivot[1];
        if (sx < 0 || sx >= sw || sy < 0 || sy >= sh) continue;

        let sr: number;
        let sg: number;
        let sb: number;
        let sa: number;

        if (sampling === ResamplerMode.Pixelated) {
          const ix = Math.min(sw - 1, Math.floor(sx));
          const iy = Math.min(sh - 1, Math.floor(sy));
          const sIdx = (iy * sw + ix) * 4;
          sr = srcBuf[sIdx];
          sg = srcBuf[sIdx + 1];
          sb = srcBuf[sIdx + 2];
          sa = srcBuf[sIdx + 3];
        } else {
          // Premultiplied-alpha bilinear sampling prevents dark fringes on transparent edges.
          const sampled = sampleBilinearPremultiplied(srcBuf, sw, sh, sx - 0.5, sy - 0.5);
          sr = sampled[0];
          sg = sampled[1];
          sb = sampled[2];
          sa = sampled[3];
        }

        const dIdx = (dy * this.widthValue + dx) * 4;
        compositePixel(this.pixels, dIdx, sr, sg, sb, sa, combineMode, alphaType);
      }
    }
    this.markDirtyRect(x0, y0, x1, y1);
  }

  /**
   * Studio 0.751 DrawImageProjected: projects a source image (or solid color)
   * orthographically onto a mesh's UV space and composites into this EditableImage.
   */
  drawImageProjected(
    mesh: EditableMesh,
    projection: EditableImageProjection,
    options: {
      combineType?: ImageCombineTypeValue;
      alphaType?: ImageAlphaTypeValue;
      samplingMode?: ResamplerModeValue;
    } = {},
  ): void {
    this.assertAlive();
    if (mesh.isDestroyed()) {
      throw new Error(`Target EditableMesh ${mesh.id} has been destroyed`);
    }
    const origin = assertFiniteVec3(toVec3(projection.origin ?? [0, 0, 0]), "projection origin");
    const right = normalizeVec3(
      assertFiniteVec3(toVec3(projection.right ?? [1, 0, 0]), "projection right"),
    );
    const up = normalizeVec3(assertFiniteVec3(toVec3(projection.up ?? [0, 1, 0]), "projection up"));
    const projSize = assertFiniteVec2(toVec2(projection.size ?? [1, 1]), "projection size");
    if (projSize[0] <= 1e-8 || projSize[1] <= 1e-8) return;

    const src = projection.sourceImage;
    if (src && src.isDestroyed()) {
      throw new Error(`Source EditableImage ${src.id} has been destroyed`);
    }
    const srcBuf = src ? (src === this ? new Uint8ClampedArray(this.pixels) : src.getBuffer()) : null;
    const sw = src ? src.width : 0;
    const sh = src ? src.height : 0;
    const fallbackCol = toRgbaBytes(projection.color ?? [255, 255, 255, 255], 255);
    const combineMode = resolveCombineType(options.combineType);
    const alphaType = options.alphaType ?? ImageAlphaType.Default;
    const sampling = resolveResamplerMode(options.samplingMode);

    let dirtyX0 = this.widthValue;
    let dirtyY0 = this.heightValue;
    let dirtyX1 = -1;
    let dirtyY1 = -1;

    for (const face of mesh.getFaces()) {
      const n = face.vertices.length;
      if (n < 3) continue;
      for (let i = 1; i < n - 1; i += 1) {
        const triVerts = [face.vertices[0], face.vertices[i], face.vertices[i + 1]];
        const triUVIds = [face.uvs[0], face.uvs[i], face.uvs[i + 1]];
        const p0 = mesh.getPosition(triVerts[0]);
        const p1 = mesh.getPosition(triVerts[1]);
        const p2 = mesh.getPosition(triVerts[2]);
        const uv0 = triUVIds[0] !== 0 ? mesh.getUV(triUVIds[0]) : null;
        const uv1 = triUVIds[1] !== 0 ? mesh.getUV(triUVIds[1]) : null;
        const uv2 = triUVIds[2] !== 0 ? mesh.getUV(triUVIds[2]) : null;
        if (!uv0 || !uv1 || !uv2) continue;

        const tx0 = uv0[0] * this.widthValue;
        const ty0 = uv0[1] * this.heightValue;
        const tx1 = uv1[0] * this.widthValue;
        const ty1 = uv1[1] * this.heightValue;
        const tx2 = uv2[0] * this.widthValue;
        const ty2 = uv2[1] * this.heightValue;

        const area = (tx1 - tx0) * (ty2 - ty0) - (ty1 - ty0) * (tx2 - tx0);
        if (Math.abs(area) <= 1e-8) continue;
        const invArea = 1 / area;
        const sign = area > 0 ? 1 : -1;

        const minX = Math.max(0, Math.floor(Math.min(tx0, tx1, tx2)));
        const maxX = Math.min(this.widthValue - 1, Math.ceil(Math.max(tx0, tx1, tx2)));
        const minY = Math.max(0, Math.floor(Math.min(ty0, ty1, ty2)));
        const maxY = Math.min(this.heightValue - 1, Math.ceil(Math.max(ty0, ty1, ty2)));

        for (let py = minY; py <= maxY; py += 1) {
          const cy = py + 0.5;
          for (let px = minX; px <= maxX; px += 1) {
            const cx = px + 0.5;
            const e0 = (tx1 - tx0) * (cy - ty0) - (ty1 - ty0) * (cx - tx0);
            const e1 = (tx2 - tx1) * (cy - ty1) - (ty2 - ty1) * (cx - tx1);
            const e2 = (tx0 - tx2) * (cy - ty2) - (ty0 - ty2) * (cx - tx2);
            if (e0 * sign < 0 || e1 * sign < 0 || e2 * sign < 0) continue;

            const b0 = e1 * invArea;
            const b1 = e2 * invArea;
            const b2 = e0 * invArea;

            const wx = b0 * p0[0] + b1 * p1[0] + b2 * p2[0] - origin[0];
            const wy = b0 * p0[1] + b1 * p1[1] + b2 * p2[1] - origin[1];
            const wz = b0 * p0[2] + b1 * p1[2] + b2 * p2[2] - origin[2];

            const pu = (wx * right[0] + wy * right[1] + wz * right[2]) / projSize[0] + 0.5;
            const pv = 0.5 - (wx * up[0] + wy * up[1] + wz * up[2]) / projSize[1];
            if (pu < 0 || pu > 1 || pv < 0 || pv > 1) continue;

            let sr = fallbackCol[0];
            let sg = fallbackCol[1];
            let sb = fallbackCol[2];
            let sa = fallbackCol[3];
            if (srcBuf && sw > 0 && sh > 0) {
              const sx = pu * (sw - 1);
              const sy = pv * (sh - 1);
              if (sampling === ResamplerMode.Pixelated) {
                const sIdx = (Math.round(sy) * sw + Math.round(sx)) * 4;
                sr = srcBuf[sIdx];
                sg = srcBuf[sIdx + 1];
                sb = srcBuf[sIdx + 2];
                sa = srcBuf[sIdx + 3];
              } else {
                const sampled = sampleBilinearPremultiplied(srcBuf, sw, sh, sx, sy);
                sr = sampled[0];
                sg = sampled[1];
                sb = sampled[2];
                sa = sampled[3];
              }
            }

            const dIdx = (py * this.widthValue + px) * 4;
            compositePixel(this.pixels, dIdx, sr, sg, sb, sa, combineMode, alphaType);
            if (px < dirtyX0) dirtyX0 = px;
            if (py < dirtyY0) dirtyY0 = py;
            if (px > dirtyX1) dirtyX1 = px;
            if (py > dirtyY1) dirtyY1 = py;
          }
        }
      }
    }

    if (dirtyX1 >= dirtyX0 && dirtyY1 >= dirtyY0) {
      this.markDirtyRect(dirtyX0, dirtyY0, dirtyX1, dirtyY1);
    }
  }

  /**
   * Studio 0.751 SampleImageProjected: samples a source EditableImage through a mesh
   * orthographic projection into this EditableImage's UV space (Overwrite mode).
   */
  sampleImageProjected(
    src: EditableImage,
    mesh: EditableMesh,
    projection: Omit<EditableImageProjection, "sourceImage">,
    options: { samplingMode?: ResamplerModeValue } = {},
  ): void {
    this.drawImageProjected(
      mesh,
      { ...projection, sourceImage: src },
      {
        combineType: ImageCombineType.Overwrite,
        alphaType: ImageAlphaType.Default,
        samplingMode: options.samplingMode,
      },
    );
  }

  getMemoryUsageBytes(): number {
    return this.pixels.byteLength;
  }

  // --- Studio 0.751 PascalCase API Aliases (with Roblox Vector2+Color3+Transparency overloads) ---
  ReadPixelsBuffer = this.readPixelsBuffer.bind(this);
  WritePixelsBuffer = this.writePixelsBuffer.bind(this);

  DrawCircle(
    cxOrCenter: number | Vec2Input,
    cyOrRadius: number,
    rOrColor: number | RgbaInput,
    rgbaOrTransparency?: RgbaInput | number,
    filledOrCombine?: boolean | ImageCombineTypeValue,
    modeOrFilled?: ImageCombineTypeValue | boolean,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    if (isVec2Input(cxOrCenter)) {
      const c = toVec2(cxOrCenter);
      const radius = cyOrRadius;
      const col = toRobloxColorAlphaBytes(
        rOrColor as RgbaInput,
        typeof rgbaOrTransparency === "number" ? rgbaOrTransparency : 0,
      );
      const combineMode =
        typeof filledOrCombine === "boolean" ? undefined : filledOrCombine;
      const filled = typeof modeOrFilled === "boolean" ? modeOrFilled : true;
      this.drawCircle(c[0], c[1], radius, col, filled, combineMode, alphaType);
      return;
    }
    this.drawCircle(
      cxOrCenter,
      cyOrRadius,
      rOrColor as number,
      rgbaOrTransparency as RgbaInput,
      typeof filledOrCombine === "boolean" ? filledOrCombine : true,
      typeof modeOrFilled === "boolean" ? undefined : modeOrFilled,
      alphaType,
    );
  }

  DrawLine(
    x0OrP1: number | Vec2Input,
    y0OrP2: number | Vec2Input,
    x1OrColor: number | RgbaInput,
    y1OrTransparency?: number,
    rgbaOrCombine?: RgbaInput | ImageCombineTypeValue,
    thickness = 1,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    if (isVec2Input(x0OrP1) && isVec2Input(y0OrP2)) {
      const p1 = toVec2(x0OrP1);
      const p2 = toVec2(y0OrP2);
      const col = toRobloxColorAlphaBytes(
        x1OrColor as RgbaInput,
        typeof y1OrTransparency === "number" ? y1OrTransparency : 0,
      );
      this.drawLine(
        p1[0],
        p1[1],
        p2[0],
        p2[1],
        col,
        thickness,
        rgbaOrCombine as ImageCombineTypeValue | undefined,
        alphaType,
      );
      return;
    }
    this.drawLine(
      x0OrP1 as number,
      y0OrP2 as number,
      x1OrColor as number,
      y1OrTransparency ?? 0,
      rgbaOrCombine as RgbaInput,
      thickness,
      mode,
      alphaType,
    );
  }

  DrawRectangle(
    xOrPos: number | Vec2Input,
    yOrSize: number | Vec2Input,
    wOrColor: number | RgbaInput,
    hOrTransparency?: number,
    rgbaOrCombine?: RgbaInput | ImageCombineTypeValue,
    filled = true,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    if (isVec2Input(xOrPos) && isVec2Input(yOrSize)) {
      const p = toVec2(xOrPos);
      const s = toVec2(yOrSize);
      const col = toRobloxColorAlphaBytes(
        wOrColor as RgbaInput,
        typeof hOrTransparency === "number" ? hOrTransparency : 0,
      );
      this.drawRectangle(
        p[0],
        p[1],
        s[0],
        s[1],
        col,
        filled,
        rgbaOrCombine as ImageCombineTypeValue | undefined,
        alphaType,
      );
      return;
    }
    this.drawRectangle(
      xOrPos as number,
      yOrSize as number,
      wOrColor as number,
      hOrTransparency ?? 0,
      rgbaOrCombine as RgbaInput,
      filled,
      mode,
      alphaType,
    );
  }

  DrawTriangle(
    p0: Vec2Input,
    p1: Vec2Input,
    p2: Vec2Input,
    color: RgbaInput,
    transparencyOrFilled: number | boolean = true,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    if (typeof transparencyOrFilled === "number") {
      const col = toRobloxColorAlphaBytes(color, transparencyOrFilled);
      this.drawTriangle(p0, p1, p2, col, true, mode, alphaType);
      return;
    }
    this.drawTriangle(p0, p1, p2, color, transparencyOrFilled, mode, alphaType);
  }

  DrawImage(
    srcOrPos: EditableImage | Vec2Input,
    dxOrSrc: number | EditableImage,
    dyOrCombine?: number | ImageCombineTypeValue,
    modeOrAlpha?: ImageCombineTypeValue | ImageAlphaTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    if (isVec2Input(srcOrPos) && dxOrSrc instanceof EditableImage) {
      const p = toVec2(srcOrPos);
      this.drawImage(
        dxOrSrc,
        p[0],
        p[1],
        dyOrCombine as ImageCombineTypeValue | undefined,
        (modeOrAlpha as ImageAlphaTypeValue | undefined) ?? ImageAlphaType.Default,
      );
      return;
    }
    this.drawImage(
      srcOrPos as EditableImage,
      dxOrSrc as number,
      (dyOrCombine as number | undefined) ?? 0,
      modeOrAlpha as ImageCombineTypeValue | undefined,
      alphaType,
    );
  }

  DrawImageTransformed(
    srcOrPos: EditableImage | Vec2Input,
    posOrScale: Vec2Input = [0, 0],
    scaleOrRot: Vec2Input | number = [1, 1],
    rotOrSrc: number | EditableImage = 0,
    options: {
      pivot?: Vec2Input;
      PivotPoint?: Vec2Input;
      combineType?: ImageCombineTypeValue;
      CombineType?: ImageCombineTypeValue;
      alphaType?: ImageAlphaTypeValue;
      AlphaType?: ImageAlphaTypeValue;
      samplingMode?: ResamplerModeValue;
      SamplingMode?: ResamplerModeValue;
    } = {},
  ): void {
    if (isVec2Input(srcOrPos) && rotOrSrc instanceof EditableImage) {
      this.drawImageTransformed(
        rotOrSrc,
        srcOrPos,
        posOrScale,
        typeof scaleOrRot === "number" ? scaleOrRot : 0,
        options,
      );
      return;
    }
    this.drawImageTransformed(
      srcOrPos as EditableImage,
      posOrScale,
      isVec2Input(scaleOrRot) ? scaleOrRot : [1, 1],
      typeof rotOrSrc === "number" ? rotOrSrc : 0,
      options,
    );
  }
  DrawImageProjected = this.drawImageProjected.bind(this);
  SampleImageProjected = this.sampleImageProjected.bind(this);
  Destroy = this.destroy.bind(this);

  resize(newW: number, newH: number, samplingMode: ResamplerModeValue = ResamplerMode.Default): void {
    this.assertAlive();
    const w = validateImageDimension(newW, "width");
    const h = validateImageDimension(newH, "height");
    const next = new Uint8ClampedArray(w * h * 4);
    const sampling = resolveResamplerMode(samplingMode);

    if (sampling === ResamplerMode.Pixelated) {
      for (let y = 0; y < h; y += 1) {
        const sy = Math.min(this.heightValue - 1, Math.floor((y * this.heightValue) / h));
        const srcRow = sy * this.widthValue;
        const dstRow = y * w;
        for (let x = 0; x < w; x += 1) {
          const sx = Math.min(this.widthValue - 1, Math.floor((x * this.widthValue) / w));
          const si = (srcRow + sx) * 4;
          const di = (dstRow + x) * 4;
          next[di] = this.pixels[si];
          next[di + 1] = this.pixels[si + 1];
          next[di + 2] = this.pixels[si + 2];
          next[di + 3] = this.pixels[si + 3];
        }
      }
    } else {
      for (let y = 0; y < h; y += 1) {
        // Pixel-center symmetric premultiplied-alpha bilinear mapping.
        const sy = ((y + 0.5) * this.heightValue) / h - 0.5;
        for (let x = 0; x < w; x += 1) {
          const sx = ((x + 0.5) * this.widthValue) / w - 0.5;
          const sampled = sampleBilinearPremultiplied(
            this.pixels,
            this.widthValue,
            this.heightValue,
            sx,
            sy,
          );
          const di = (y * w + x) * 4;
          next[di] = sampled[0];
          next[di + 1] = sampled[1];
          next[di + 2] = sampled[2];
          next[di + 3] = sampled[3];
        }
      }
    }

    this.widthValue = w;
    this.heightValue = h;
    this.pixels = next;
    this.markDirty();
  }

  /** Fill this EditableImage with a linear RGBA gradient from p0 to p1. */
  applyLinearGradient(
    p0Input: Vec2Input,
    p1Input: Vec2Input,
    color0: RgbaInput,
    color1: RgbaInput,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    const p0 = toVec2(p0Input);
    const p1 = toVec2(p1Input);
    if (
      !Number.isFinite(p0[0]) ||
      !Number.isFinite(p0[1]) ||
      !Number.isFinite(p1[0]) ||
      !Number.isFinite(p1[1])
    ) {
      return;
    }
    const c0 = toRgbaBytes(color0, 255);
    const c1 = toRgbaBytes(color1, 255);
    const dx = p1[0] - p0[0];
    const dy = p1[1] - p0[1];
    const lenSq = dx * dx + dy * dy;
    const invLenSq = lenSq > 1e-8 ? 1 / lenSq : 0;
    const combineMode = resolveCombineType(mode);

    for (let y = 0; y < this.heightValue; y += 1) {
      const py = y + 0.5 - p0[1];
      const rowOff = y * this.widthValue;
      for (let x = 0; x < this.widthValue; x += 1) {
        const px = x + 0.5 - p0[0];
        const t = invLenSq > 0 ? clampUnit((px * dx + py * dy) * invLenSq) : 0;
        const r = clampByte(c0[0] + (c1[0] - c0[0]) * t);
        const g = clampByte(c0[1] + (c1[1] - c0[1]) * t);
        const b = clampByte(c0[2] + (c1[2] - c0[2]) * t);
        const a = clampByte(c0[3] + (c1[3] - c0[3]) * t);
        compositePixel(
          this.pixels,
          (rowOff + x) * 4,
          r,
          g,
          b,
          a,
          combineMode,
          alphaType,
        );
      }
    }
    this.markDirty();
  }

  /** Fill this EditableImage with a radial RGBA gradient centered at `center` with `radius`. */
  applyRadialGradient(
    centerInput: Vec2Input,
    radius: number,
    innerColor: RgbaInput,
    outerColor: RgbaInput,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    const center = toVec2(centerInput);
    if (!Number.isFinite(center[0]) || !Number.isFinite(center[1]) || !Number.isFinite(radius)) {
      return;
    }
    const rMax = Math.max(1e-6, Math.abs(radius));
    const invR = 1 / rMax;
    const c0 = toRgbaBytes(innerColor, 255);
    const c1 = toRgbaBytes(outerColor, 255);
    const combineMode = resolveCombineType(mode);

    for (let y = 0; y < this.heightValue; y += 1) {
      const dy = y + 0.5 - center[1];
      const rowOff = y * this.widthValue;
      for (let x = 0; x < this.widthValue; x += 1) {
        const dx = x + 0.5 - center[0];
        const t = clampUnit(Math.hypot(dx, dy) * invR);
        const r = clampByte(c0[0] + (c1[0] - c0[0]) * t);
        const g = clampByte(c0[1] + (c1[1] - c0[1]) * t);
        const b = clampByte(c0[2] + (c1[2] - c0[2]) * t);
        const a = clampByte(c0[3] + (c1[3] - c0[3]) * t);
        compositePixel(
          this.pixels,
          (rowOff + x) * 4,
          r,
          g,
          b,
          a,
          combineMode,
          alphaType,
        );
      }
    }
    this.markDirty();
  }

  /** Fill this EditableImage with a checkerboard pattern (useful for UV inspection). */
  drawCheckerboard(
    cellSize = 8,
    colorA: RgbaInput = [220, 220, 220, 255],
    colorB: RgbaInput = [120, 120, 120, 255],
  ): void {
    this.assertAlive();
    const cell = Math.max(1, Math.floor(Number.isFinite(cellSize) ? cellSize : 8));
    const a = toRgbaBytes(colorA, 255);
    const b = toRgbaBytes(colorB, 255);
    for (let y = 0; y < this.heightValue; y += 1) {
      const cy = Math.floor(y / cell);
      const rowOff = y * this.widthValue;
      for (let x = 0; x < this.widthValue; x += 1) {
        const col = ((Math.floor(x / cell) + cy) & 1) === 0 ? a : b;
        const idx = (rowOff + x) * 4;
        this.pixels[idx] = col[0];
        this.pixels[idx + 1] = col[1];
        this.pixels[idx + 2] = col[2];
        this.pixels[idx + 3] = col[3];
      }
    }
    this.markDirty();
  }

  fill(rgba: RgbaInput): void {
    this.assertAlive();
    const [r, g, b, a] = toRgbaBytes(rgba, 255);
    if (r === g && g === b && b === a) {
      this.pixels.fill(r);
    } else {
      const row = new Uint8ClampedArray(this.widthValue * 4);
      for (let i = 0; i < row.length; i += 4) {
        row[i] = r;
        row[i + 1] = g;
        row[i + 2] = b;
        row[i + 3] = a;
      }
      for (let y = 0; y < this.heightValue; y += 1) {
        this.pixels.set(row, y * this.widthValue * 4);
      }
    }
    this.markDirty();
  }

  /**
   * Iterative non-recursive flood fill starting at (startX, startY) with per-channel tolerance [0..255].
   * Returns the number of pixels filled.
   */
  floodFill(
    startX: number,
    startY: number,
    rgba: RgbaInput,
    tolerance = 0,
  ): number {
    this.assertAlive();
    const sx = Math.floor(startX);
    const sy = Math.floor(startY);
    if (
      !Number.isFinite(sx) ||
      !Number.isFinite(sy) ||
      sx < 0 ||
      sx >= this.widthValue ||
      sy < 0 ||
      sy >= this.heightValue
    ) {
      return 0;
    }

    const col = toRgbaBytes(rgba, 255);
    const tol = clampByte(tolerance);
    const w = this.widthValue;
    const h = this.heightValue;
    const startIdx = (sy * w + sx) * 4;
    const tr = this.pixels[startIdx];
    const tg = this.pixels[startIdx + 1];
    const tb = this.pixels[startIdx + 2];
    const ta = this.pixels[startIdx + 3];

    if (
      tol === 0 &&
      tr === col[0] &&
      tg === col[1] &&
      tb === col[2] &&
      ta === col[3]
    ) {
      return 0;
    }

    const visited = new Uint8Array(w * h);
    const stack: number[] = [sx, sy];
    visited[sy * w + sx] = 1;
    let filled = 0;
    let minX = sx;
    let maxX = sx;
    let minY = sy;
    let maxY = sy;

    while (stack.length > 0) {
      const y = stack.pop() as number;
      const x = stack.pop() as number;
      const idx = (y * w + x) * 4;
      if (
        Math.abs(this.pixels[idx] - tr) > tol ||
        Math.abs(this.pixels[idx + 1] - tg) > tol ||
        Math.abs(this.pixels[idx + 2] - tb) > tol ||
        Math.abs(this.pixels[idx + 3] - ta) > tol
      ) {
        continue;
      }
      this.pixels[idx] = col[0];
      this.pixels[idx + 1] = col[1];
      this.pixels[idx + 2] = col[2];
      this.pixels[idx + 3] = col[3];
      filled += 1;
      if (x < minX) minX = x;
      if (x > maxX) maxX = x;
      if (y < minY) minY = y;
      if (y > maxY) maxY = y;

      if (x > 0 && !visited[y * w + (x - 1)]) {
        visited[y * w + (x - 1)] = 1;
        stack.push(x - 1, y);
      }
      if (x + 1 < w && !visited[y * w + (x + 1)]) {
        visited[y * w + (x + 1)] = 1;
        stack.push(x + 1, y);
      }
      if (y > 0 && !visited[(y - 1) * w + x]) {
        visited[(y - 1) * w + x] = 1;
        stack.push(x, y - 1);
      }
      if (y + 1 < h && !visited[(y + 1) * w + x]) {
        visited[(y + 1) * w + x] = 1;
        stack.push(x, y + 1);
      }
    }

    if (filled > 0) {
      this.markDirtyRect(minX, minY, maxX, maxY);
    }
    return filled;
  }

  /** Invert RGB channels in-place while preserving alpha. */
  invertColors(): void {
    this.assertAlive();
    for (let i = 0; i < this.pixels.length; i += 4) {
      this.pixels[i] = 255 - this.pixels[i];
      this.pixels[i + 1] = 255 - this.pixels[i + 1];
      this.pixels[i + 2] = 255 - this.pixels[i + 2];
    }
    this.markDirty();
  }

  /** Apply gamma correction (gamma > 0) to RGB channels via a 256-entry LUT, preserving alpha. */
  applyGamma(gamma = 1): void {
    this.assertAlive();
    if (!Number.isFinite(gamma) || gamma <= 0) {
      throw new RangeError(`gamma must be a finite positive number, got ${gamma}`);
    }
    if (gamma === 1) return;
    const invGamma = 1 / gamma;
    const lut = new Uint8ClampedArray(256);
    for (let i = 0; i < 256; i += 1) {
      lut[i] = clampByte(Math.pow(i / 255, invGamma) * 255);
    }
    for (let i = 0; i < this.pixels.length; i += 4) {
      this.pixels[i] = lut[this.pixels[i]];
      this.pixels[i + 1] = lut[this.pixels[i + 1]];
      this.pixels[i + 2] = lut[this.pixels[i + 2]];
    }
    this.markDirty();
  }

  /** Linearly tint RGB channels toward `color` by `amount` in [0..1], preserving alpha. */
  applyTint(color: RgbaInput, amount = 0.5): void {
    this.assertAlive();
    const t = clampUnit(amount);
    if (t <= 0) return;
    const col = toRgbaBytes(color, 255);
    const inv = 1 - t;
    for (let i = 0; i < this.pixels.length; i += 4) {
      this.pixels[i] = clampByte(this.pixels[i] * inv + col[0] * t);
      this.pixels[i + 1] = clampByte(this.pixels[i + 1] * inv + col[1] * t);
      this.pixels[i + 2] = clampByte(this.pixels[i + 2] * inv + col[2] * t);
    }
    this.markDirty();
  }

  /** Adjust RGB saturation (0 = grayscale, 1 = unchanged, >1 = more vivid), preserving alpha. */
  applySaturation(amount = 1): void {
    this.assertAlive();
    if (!Number.isFinite(amount)) {
      throw new RangeError(`saturation amount must be finite, got ${amount}`);
    }
    for (let i = 0; i < this.pixels.length; i += 4) {
      const r = this.pixels[i];
      const g = this.pixels[i + 1];
      const b = this.pixels[i + 2];
      const luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
      this.pixels[i] = clampByte(luma + (r - luma) * amount);
      this.pixels[i + 1] = clampByte(luma + (g - luma) * amount);
      this.pixels[i + 2] = clampByte(luma + (b - luma) * amount);
    }
    this.markDirty();
  }

  /** Apply a warm sepia tone matrix to RGB channels, preserving alpha. */
  applySepia(): void {
    this.assertAlive();
    for (let i = 0; i < this.pixels.length; i += 4) {
      const r = this.pixels[i];
      const g = this.pixels[i + 1];
      const b = this.pixels[i + 2];
      this.pixels[i] = clampByte(0.393 * r + 0.769 * g + 0.189 * b);
      this.pixels[i + 1] = clampByte(0.349 * r + 0.686 * g + 0.168 * b);
      this.pixels[i + 2] = clampByte(0.272 * r + 0.534 * g + 0.131 * b);
    }
    this.markDirty();
  }

  /** Convert RGB luminance to binary black/white at `threshold` [0..255], preserving alpha. */
  applyThreshold(threshold = 128): void {
    this.assertAlive();
    const thresh = clampByte(threshold);
    for (let i = 0; i < this.pixels.length; i += 4) {
      const lum =
        0.2126 * this.pixels[i] + 0.7152 * this.pixels[i + 1] + 0.0722 * this.pixels[i + 2];
      const v = lum >= thresh ? 255 : 0;
      this.pixels[i] = v;
      this.pixels[i + 1] = v;
      this.pixels[i + 2] = v;
    }
    this.markDirty();
  }

  /** Quantize each RGB channel to `levels` discrete steps [2..256], preserving alpha. */
  applyPosterize(levels = 4): void {
    this.assertAlive();
    const lv = Math.max(2, Math.min(256, Math.floor(Number.isFinite(levels) ? levels : 4)));
    const scale = 255 / (lv - 1);
    const inv = (lv - 1) / 255;
    for (let i = 0; i < this.pixels.length; i += 4) {
      this.pixels[i] = clampByte(Math.round(this.pixels[i] * inv) * scale);
      this.pixels[i + 1] = clampByte(Math.round(this.pixels[i + 1] * inv) * scale);
      this.pixels[i + 2] = clampByte(Math.round(this.pixels[i + 2] * inv) * scale);
    }
    this.markDirty();
  }

  /** Convert RGB channels to Rec. 709 luminance grayscale in-place while preserving alpha. */
  toGrayscale(): void {
    this.assertAlive();
    for (let i = 0; i < this.pixels.length; i += 4) {
      const lum = clampByte(
        0.2126 * this.pixels[i] + 0.7152 * this.pixels[i + 1] + 0.0722 * this.pixels[i + 2],
      );
      this.pixels[i] = lum;
      this.pixels[i + 1] = lum;
      this.pixels[i + 2] = lum;
    }
    this.markDirty();
  }

  /** Adjust linear-offset brightness [-1..1] and contrast [0..inf] on RGB channels while preserving alpha. */
  applyBrightnessContrast(brightness = 0, contrast = 1): void {
    this.assertAlive();
    if (!Number.isFinite(brightness) || !Number.isFinite(contrast)) {
      throw new RangeError(`brightness and contrast must be finite numbers`);
    }
    const bOff = brightness * 255;
    for (let i = 0; i < this.pixels.length; i += 4) {
      this.pixels[i] = clampByte((this.pixels[i] - 127.5) * contrast + 127.5 + bOff);
      this.pixels[i + 1] = clampByte((this.pixels[i + 1] - 127.5) * contrast + 127.5 + bOff);
      this.pixels[i + 2] = clampByte((this.pixels[i + 2] - 127.5) * contrast + 127.5 + bOff);
    }
    this.markDirty();
  }

  /**
   * Separable O(W * H) premultiplied-alpha box blur in-place.
   * Clamps radius to [0, 32] to keep memory and runtime bounded.
   */
  applyBoxBlur(radius = 1): void {
    this.assertAlive();
    if (!Number.isFinite(radius)) return;
    const r = Math.max(0, Math.min(32, Math.floor(radius)));
    if (r === 0) return;

    const w = this.widthValue;
    const h = this.heightValue;
    const tmp = new Float32Array(w * h * 4);
    const inv = 1 / (r * 2 + 1);

    // Horizontal pass (convert to premultiplied float).
    for (let y = 0; y < h; y += 1) {
      const rowOff = y * w;
      let sumR = 0;
      let sumG = 0;
      let sumB = 0;
      let sumA = 0;
      for (let k = -r; k <= r; k += 1) {
        const x = Math.max(0, Math.min(w - 1, k));
        const si = (rowOff + x) * 4;
        const a = this.pixels[si + 3] / 255;
        sumR += this.pixels[si] * a;
        sumG += this.pixels[si + 1] * a;
        sumB += this.pixels[si + 2] * a;
        sumA += this.pixels[si + 3];
      }
      for (let x = 0; x < w; x += 1) {
        const ti = (rowOff + x) * 4;
        tmp[ti] = sumR * inv;
        tmp[ti + 1] = sumG * inv;
        tmp[ti + 2] = sumB * inv;
        tmp[ti + 3] = sumA * inv;

        const outX = Math.max(0, Math.min(w - 1, x - r));
        const inX = Math.max(0, Math.min(w - 1, x + r + 1));
        const oi = (rowOff + outX) * 4;
        const ii = (rowOff + inX) * 4;
        const oa = this.pixels[oi + 3] / 255;
        const ia = this.pixels[ii + 3] / 255;
        sumR += this.pixels[ii] * ia - this.pixels[oi] * oa;
        sumG += this.pixels[ii + 1] * ia - this.pixels[oi + 1] * oa;
        sumB += this.pixels[ii + 2] * ia - this.pixels[oi + 2] * oa;
        sumA += this.pixels[ii + 3] - this.pixels[oi + 3];
      }
    }

    // Vertical pass (un-premultiply back to RGBA bytes).
    for (let x = 0; x < w; x += 1) {
      let sumR = 0;
      let sumG = 0;
      let sumB = 0;
      let sumA = 0;
      for (let k = -r; k <= r; k += 1) {
        const y = Math.max(0, Math.min(h - 1, k));
        const ti = (y * w + x) * 4;
        sumR += tmp[ti];
        sumG += tmp[ti + 1];
        sumB += tmp[ti + 2];
        sumA += tmp[ti + 3];
      }
      for (let y = 0; y < h; y += 1) {
        const di = (y * w + x) * 4;
        const avgA = sumA * inv;
        if (avgA <= 1e-4) {
          this.pixels[di] = 0;
          this.pixels[di + 1] = 0;
          this.pixels[di + 2] = 0;
          this.pixels[di + 3] = 0;
        } else {
          const invA = 255 / avgA;
          this.pixels[di] = clampByte(sumR * inv * invA);
          this.pixels[di + 1] = clampByte(sumG * inv * invA);
          this.pixels[di + 2] = clampByte(sumB * inv * invA);
          this.pixels[di + 3] = clampByte(avgA);
        }

        const outY = Math.max(0, Math.min(h - 1, y - r));
        const inY = Math.max(0, Math.min(h - 1, y + r + 1));
        const oi = (outY * w + x) * 4;
        const ii = (inY * w + x) * 4;
        sumR += tmp[ii] - tmp[oi];
        sumG += tmp[ii + 1] - tmp[oi + 1];
        sumB += tmp[ii + 2] - tmp[oi + 2];
        sumA += tmp[ii + 3] - tmp[oi + 3];
      }
    }

    this.markDirty();
  }

  /**
   * Apply a 3x3 convolution kernel to RGB channels in-place while preserving alpha.
   * Clamps coordinates to image edges.
   */
  convolve3x3(kernel: readonly number[], divisor = 1, bias = 0): void {
    this.assertAlive();
    if (kernel.length !== 9) {
      throw new RangeError(`convolve3x3 requires a 9-element kernel, got ${kernel.length}`);
    }
    const invDiv = Math.abs(divisor) > 1e-8 ? 1 / divisor : 1;
    const w = this.widthValue;
    const h = this.heightValue;
    const src = new Uint8ClampedArray(this.pixels);

    for (let y = 0; y < h; y += 1) {
      const yPrev = y > 0 ? y - 1 : 0;
      const yNext = y + 1 < h ? y + 1 : h - 1;
      for (let x = 0; x < w; x += 1) {
        const xPrev = x > 0 ? x - 1 : 0;
        const xNext = x + 1 < w ? x + 1 : w - 1;
        const coords = [
          (yPrev * w + xPrev) * 4,
          (yPrev * w + x) * 4,
          (yPrev * w + xNext) * 4,
          (y * w + xPrev) * 4,
          (y * w + x) * 4,
          (y * w + xNext) * 4,
          (yNext * w + xPrev) * 4,
          (yNext * w + x) * 4,
          (yNext * w + xNext) * 4,
        ];
        let sr = bias;
        let sg = bias;
        let sb = bias;
        for (let k = 0; k < 9; k += 1) {
          const kv = kernel[k];
          if (kv === 0) continue;
          const idx = coords[k];
          sr += src[idx] * kv;
          sg += src[idx + 1] * kv;
          sb += src[idx + 2] * kv;
        }
        const di = (y * w + x) * 4;
        this.pixels[di] = clampByte(sr * invDiv);
        this.pixels[di + 1] = clampByte(sg * invDiv);
        this.pixels[di + 2] = clampByte(sb * invDiv);
      }
    }
    this.markDirty();
  }

  /** Apply a standard 3x3 sharpening kernel in-place. */
  applySharpen(strength = 1): void {
    const s = Number.isFinite(strength) ? strength : 1;
    this.convolve3x3([0, -s, 0, -s, 1 + 4 * s, -s, 0, -s, 0], 1, 0);
  }

  /** Apply a Laplacian 3x3 edge-detection kernel in-place. */
  detectEdges(): void {
    this.convolve3x3([-1, -1, -1, -1, 8, -1, -1, -1, -1], 1, 0);
  }

  /**
   * Generate a tangent-space normal map EditableImage from this image's Rec. 709
   * luminance height field using a 3x3 Sobel operator.
   */
  generateNormalMap(strength = 1, label?: string): EditableImage {
    this.assertAlive();
    const s = Number.isFinite(strength) ? strength : 1;
    const w = this.widthValue;
    const h = this.heightValue;
    const out = new EditableImage(w, h, undefined, 0, label ?? `${this.label}_Normal`);
    const dst = out.getBuffer();

    const sampleLuma = (x: number, y: number): number => {
      const cx = x < 0 ? 0 : x >= w ? w - 1 : x;
      const cy = y < 0 ? 0 : y >= h ? h - 1 : y;
      const idx = (cy * w + cx) * 4;
      return (
        (0.2126 * this.pixels[idx] +
          0.7152 * this.pixels[idx + 1] +
          0.0722 * this.pixels[idx + 2]) /
        255
      );
    };

    for (let y = 0; y < h; y += 1) {
      for (let x = 0; x < w; x += 1) {
        const tl = sampleLuma(x - 1, y - 1);
        const tc = sampleLuma(x, y - 1);
        const tr = sampleLuma(x + 1, y - 1);
        const ml = sampleLuma(x - 1, y);
        const mr = sampleLuma(x + 1, y);
        const bl = sampleLuma(x - 1, y + 1);
        const bc = sampleLuma(x, y + 1);
        const br = sampleLuma(x + 1, y + 1);

        const dx = (tr + 2 * mr + br - (tl + 2 * ml + bl)) * s;
        const dy = (bl + 2 * bc + br - (tl + 2 * tc + tr)) * s;
        const nx = -dx;
        const ny = -dy;
        const nz = 1;
        const inv = 1 / Math.hypot(nx, ny, nz);

        const di = (y * w + x) * 4;
        dst[di] = clampByte((nx * inv * 0.5 + 0.5) * 255);
        dst[di + 1] = clampByte((ny * inv * 0.5 + 0.5) * 255);
        dst[di + 2] = clampByte((nz * inv * 0.5 + 0.5) * 255);
        dst[di + 3] = 255;
      }
    }
    out.markDirty();
    return out;
  }

  clear(): void {
    this.assertAlive();
    this.pixels.fill(0);
    this.markDirty();
  }

  /**
   * Composite `src` onto this EditableImage modulated by a single-channel mask
   * (alpha channel of `mask` EditableImage or byte buffer of size src.width * src.height).
   */
  drawImageMasked(
    src: EditableImage,
    mask: EditableImage | Uint8ClampedArray | Uint8Array,
    dx = 0,
    dy = 0,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    if (src.isDestroyed()) {
      throw new Error(`Source EditableImage ${src.id} has been destroyed`);
    }
    if (!Number.isFinite(dx) || !Number.isFinite(dy)) return;
    const sw = src.width;
    const sh = src.height;
    const maskIsImage = mask instanceof EditableImage;
    if (maskIsImage && mask.isDestroyed()) {
      throw new Error(`Mask EditableImage ${mask.id} has been destroyed`);
    }
    const maskBuf = maskIsImage ? mask.getBuffer() : mask;
    const expectedMaskLen = maskIsImage ? sw * sh * 4 : sw * sh;
    if (maskBuf.length < expectedMaskLen) {
      throw new Error(`drawImageMasked mask too small: expected >= ${expectedMaskLen}, got ${maskBuf.length}`);
    }

    const ix = Math.floor(dx);
    const iy = Math.floor(dy);
    const startRow = Math.max(0, -iy);
    const endRow = Math.min(sh, this.heightValue - iy);
    const startCol = Math.max(0, -ix);
    const endCol = Math.min(sw, this.widthValue - ix);
    if (startRow >= endRow || startCol >= endCol) return;

    const combineMode = resolveCombineType(mode);
    const srcBuf = src === this ? new Uint8ClampedArray(this.pixels) : src.getBuffer();

    for (let row = startRow; row < endRow; row += 1) {
      const ty = iy + row;
      const srcRowOff = row * sw;
      const dstRowOff = ty * this.widthValue;
      for (let col = startCol; col < endCol; col += 1) {
        const tx = ix + col;
        const pIdx = srcRowOff + col;
        const mByte = maskIsImage ? maskBuf[pIdx * 4 + 3] : maskBuf[pIdx];
        if (mByte === 0) continue;
        const sIdx = pIdx * 4;
        const dIdx = (dstRowOff + tx) * 4;
        const sa = Math.round((srcBuf[sIdx + 3] * mByte) / 255);
        compositePixel(
          this.pixels,
          dIdx,
          srcBuf[sIdx],
          srcBuf[sIdx + 1],
          srcBuf[sIdx + 2],
          sa,
          combineMode,
          alphaType,
        );
      }
    }
    this.markDirtyRect(ix + startCol, iy + startRow, ix + endCol - 1, iy + endRow - 1);
  }

  /**
   * Copy a single RGBA channel (0=R, 1=G, 2=B, 3=A) into a newly allocated Uint8ClampedArray.
   */
  extractChannel(channel: 0 | 1 | 2 | 3): Uint8ClampedArray {
    this.assertAlive();
    const count = this.widthValue * this.heightValue;
    const out = new Uint8ClampedArray(count);
    for (let i = 0; i < count; i += 1) {
      out[i] = this.pixels[i * 4 + channel];
    }
    return out;
  }

  /**
   * Write a single-channel byte buffer (length >= width * height) into channel (0=R, 1=G, 2=B, 3=A).
   */
  replaceChannel(
    channel: 0 | 1 | 2 | 3,
    data: Uint8ClampedArray | Uint8Array | ArrayLike<number>,
  ): void {
    this.assertAlive();
    const count = this.widthValue * this.heightValue;
    if (!data || data.length < count) {
      throw new Error(`replaceChannel expected at least ${count} bytes, got ${data ? data.length : 0}`);
    }
    for (let i = 0; i < count; i += 1) {
      this.pixels[i * 4 + channel] = data[i];
    }
    this.markDirty();
  }

  /** Compute 256-bin channel histograms (r, g, b, a, and Rec. 709 luma). */
  computeHistogram(): {
    r: Uint32Array;
    g: Uint32Array;
    b: Uint32Array;
    a: Uint32Array;
    luma: Uint32Array;
  } {
    this.assertAlive();
    const r = new Uint32Array(256);
    const g = new Uint32Array(256);
    const b = new Uint32Array(256);
    const a = new Uint32Array(256);
    const luma = new Uint32Array(256);
    for (let i = 0; i < this.pixels.length; i += 4) {
      const rv = this.pixels[i];
      const gv = this.pixels[i + 1];
      const bv = this.pixels[i + 2];
      const av = this.pixels[i + 3];
      r[rv] += 1;
      g[gv] += 1;
      b[bv] += 1;
      a[av] += 1;
      luma[clampByte(0.2126 * rv + 0.7152 * gv + 0.0722 * bv)] += 1;
    }
    return { r, g, b, a, luma };
  }

  /** Compute tight bounding box of all pixels with alpha > alphaThreshold, or null if fully transparent. */
  getOpaqueBounds(alphaThreshold = 0): EditableImageDirtyRect | null {
    this.assertAlive();
    const thresh = clampByte(alphaThreshold);
    let minX = this.widthValue;
    let minY = this.heightValue;
    let maxX = -1;
    let maxY = -1;
    for (let y = 0; y < this.heightValue; y += 1) {
      const rowOff = y * this.widthValue * 4;
      for (let x = 0; x < this.widthValue; x += 1) {
        if (this.pixels[rowOff + x * 4 + 3] > thresh) {
          if (x < minX) minX = x;
          if (y < minY) minY = y;
          if (x > maxX) maxX = x;
          if (y > maxY) maxY = y;
        }
      }
    }
    if (maxX < minX || maxY < minY) return null;
    return { x: minX, y: minY, width: maxX - minX + 1, height: maxY - minY + 1 };
  }

  /** Auto-crop this EditableImage to its opaque bounds; returns the cropped rect or null if empty. */
  trimTransparent(alphaThreshold = 0): EditableImageDirtyRect | null {
    this.assertAlive();
    const bounds = this.getOpaqueBounds(alphaThreshold);
    if (!bounds) return null;
    if (
      bounds.x === 0 &&
      bounds.y === 0 &&
      bounds.width === this.widthValue &&
      bounds.height === this.heightValue
    ) {
      return bounds;
    }
    this.crop(bounds.x, bounds.y, bounds.width, bounds.height);
    return bounds;
  }

  flipHorizontal(): void {
    this.assertAlive();
    const w = this.widthValue;
    const h = this.heightValue;
    const half = Math.floor(w / 2);
    for (let y = 0; y < h; y += 1) {
      const rowOff = y * w * 4;
      for (let x = 0; x < half; x += 1) {
        const l = rowOff + x * 4;
        const r = rowOff + (w - 1 - x) * 4;
        for (let c = 0; c < 4; c += 1) {
          const tmp = this.pixels[l + c];
          this.pixels[l + c] = this.pixels[r + c];
          this.pixels[r + c] = tmp;
        }
      }
    }
    this.markDirty();
  }

  flipVertical(): void {
    this.assertAlive();
    const stride = this.widthValue * 4;
    const h = this.heightValue;
    const half = Math.floor(h / 2);
    const tmpRow = new Uint8ClampedArray(stride);
    for (let y = 0; y < half; y += 1) {
      const topOff = y * stride;
      const botOff = (h - 1 - y) * stride;
      tmpRow.set(this.pixels.subarray(topOff, topOff + stride));
      this.pixels.copyWithin(topOff, botOff, botOff + stride);
      this.pixels.set(tmpRow, botOff);
    }
    this.markDirty();
  }

  crop(x: number, y: number, w: number, h: number): void {
    this.assertAlive();
    const cw = validateImageDimension(w, "width");
    const ch = validateImageDimension(h, "height");
    const next = this.readPixelsBuffer(x, y, cw, ch);
    this.widthValue = cw;
    this.heightValue = ch;
    this.pixels = next;
    this.markDirty();
  }

  rotate(deg: number, samplingMode: ResamplerModeValue = ResamplerMode.Default): void {
    this.assertAlive();
    if (!Number.isFinite(deg)) {
      throw new RangeError(`rotate angle must be finite, got ${deg}`);
    }
    const normalized = ((deg % 360) + 360) % 360;
    if (normalized === 0) return;

    const sw = this.widthValue;
    const sh = this.heightValue;

    // Exact zero-trig integer permutations for cardinal right-angle rotations.
    if (normalized === 90 || normalized === 180 || normalized === 270) {
      const newW = normalized === 180 ? sw : sh;
      const newH = normalized === 180 ? sh : sw;
      const next = new Uint8ClampedArray(newW * newH * 4);
      for (let sy = 0; sy < sh; sy += 1) {
        for (let sx = 0; sx < sw; sx += 1) {
          let dx: number;
          let dy: number;
          if (normalized === 90) {
            dx = sh - 1 - sy;
            dy = sx;
          } else if (normalized === 180) {
            dx = sw - 1 - sx;
            dy = sh - 1 - sy;
          } else {
            dx = sy;
            dy = sw - 1 - sx;
          }
          const srcIdx = (sy * sw + sx) * 4;
          const dstIdx = (dy * newW + dx) * 4;
          next[dstIdx] = this.pixels[srcIdx];
          next[dstIdx + 1] = this.pixels[srcIdx + 1];
          next[dstIdx + 2] = this.pixels[srcIdx + 2];
          next[dstIdx + 3] = this.pixels[srcIdx + 3];
        }
      }
      this.widthValue = newW;
      this.heightValue = newH;
      this.pixels = next;
      this.markDirty();
      return;
    }

    const rad = (normalized * Math.PI) / 180;
    const cos = Math.cos(rad);
    const sin = Math.sin(rad);
    const rawW = Math.max(1, Math.round(Math.abs(sw * cos) + Math.abs(sh * sin)));
    const rawH = Math.max(1, Math.round(Math.abs(sw * sin) + Math.abs(sh * cos)));
    const newW = Math.min(MAX_EDITABLE_IMAGE_SIZE, rawW);
    const newH = Math.min(MAX_EDITABLE_IMAGE_SIZE, rawH);

    const next = new Uint8ClampedArray(newW * newH * 4);
    const scx = (sw - 1) * 0.5;
    const scy = (sh - 1) * 0.5;
    const dcx = (newW - 1) * 0.5;
    const dcy = (newH - 1) * 0.5;
    const sampling = resolveResamplerMode(samplingMode);

    for (let dy = 0; dy < newH; dy += 1) {
      const ry = dy - dcy;
      for (let dx = 0; dx < newW; dx += 1) {
        const rx = dx - dcx;
        const sxF = rx * cos + ry * sin + scx;
        const syF = -rx * sin + ry * cos + scy;
        const dstIdx = (dy * newW + dx) * 4;

        if (sampling === ResamplerMode.Pixelated) {
          const sx = Math.round(sxF);
          const sy = Math.round(syF);
          if (sx < 0 || sx >= sw || sy < 0 || sy >= sh) continue;
          const srcIdx = (sy * sw + sx) * 4;
          next[dstIdx] = this.pixels[srcIdx];
          next[dstIdx + 1] = this.pixels[srcIdx + 1];
          next[dstIdx + 2] = this.pixels[srcIdx + 2];
          next[dstIdx + 3] = this.pixels[srcIdx + 3];
        } else {
          if (sxF < -0.5 || sxF > sw - 0.5 || syF < -0.5 || syF > sh - 0.5) continue;
          const sampled = sampleBilinearPremultiplied(this.pixels, sw, sh, sxF, syF);
          next[dstIdx] = sampled[0];
          next[dstIdx + 1] = sampled[1];
          next[dstIdx + 2] = sampled[2];
          next[dstIdx + 3] = sampled[3];
        }
      }
    }

    this.widthValue = newW;
    this.heightValue = newH;
    this.pixels = next;
    this.markDirty();
  }

  toDataUrl(): string {
    this.assertAlive();
    const g = globalThis as {
      document?: {
        createElement(tag: string): {
          width: number;
          height: number;
          getContext(type: "2d"): {
            createImageData(w: number, h: number): { data: Uint8ClampedArray };
            putImageData(img: unknown, x: number, y: number): void;
          } | null;
          toDataURL(type?: string): string;
        };
      };
    };

    if (g.document && typeof g.document.createElement === "function") {
      const canvas = g.document.createElement("canvas");
      canvas.width = this.widthValue;
      canvas.height = this.heightValue;
      const ctx = canvas.getContext("2d");
      if (ctx) {
        const imgData = ctx.createImageData(this.widthValue, this.heightValue);
        imgData.data.set(this.pixels);
        ctx.putImageData(imgData, 0, 0);
        return canvas.toDataURL("image/png");
      }
    }

    const png = encodeUncompressedPng(this.widthValue, this.heightValue, this.pixels);
    return `data:image/png;base64,${bytesToBase64(png)}`;
  }

  destroy(): void {
    if (this.destroyed) return;
    this.pixels = new Uint8ClampedArray(0);
    this.widthValue = 0;
    this.heightValue = 0;
    this.dirtyFlag = false;
    this.destroyed = true;
  }
}

/**
 * Registry backing AssetService:CreateEditableMesh() and CreateEditableImage()
 * with dirty tracking for incremental WebGL2 buffer and texture uploads.
 */
export class EditableAssetRegistry {
  private nextId = 1;
  private meshes = new Map<number, EditableMesh>();
  private images = new Map<number, EditableImage>();
  readonly maxMemoryBytes: number;

  constructor(maxMemoryBytes = DEFAULT_EDITABLE_ASSET_MEMORY_BUDGET_BYTES) {
    this.maxMemoryBytes =
      Number.isFinite(maxMemoryBytes) && maxMemoryBytes > 0
        ? Math.floor(maxMemoryBytes)
        : DEFAULT_EDITABLE_ASSET_MEMORY_BUDGET_BYTES;
  }

  getMemoryUsageBytes(): number {
    let total = 0;
    for (const mesh of this.meshes.values()) {
      if (!mesh.isDestroyed()) total += mesh.getMemoryUsageBytes();
    }
    for (const img of this.images.values()) {
      if (!img.isDestroyed()) total += img.getMemoryUsageBytes();
    }
    return total;
  }

  createEditableMesh(options: EditableMeshOptions = {}): EditableMesh {
    const id = this.nextId++;
    const mesh = new EditableMesh(options, id);
    this.meshes.set(id, mesh);
    return mesh;
  }

  createEditableMeshFromGlBuffers(
    buffers: Pick<EditableMeshGlBuffers, "positions" | "indices"> &
      Partial<Pick<EditableMeshGlBuffers, "normals" | "uvs" | "colors">>,
    options: EditableMeshOptions = {},
  ): EditableMesh {
    const id = this.nextId++;
    const mesh = EditableMesh.fromGlBuffers(buffers, options, id);
    this.meshes.set(id, mesh);
    return mesh;
  }

  async createEditableMeshAsync(
    source?: EditableMesh | null,
    options: EditableMeshOptions = {},
  ): Promise<EditableMesh> {
    if (source && !source.isDestroyed()) {
      const needed = source.getMemoryUsageBytes();
      if (this.getMemoryUsageBytes() + needed > this.maxMemoryBytes) {
        throw new RangeError(
          `EditableAssetRegistry memory budget (${this.maxMemoryBytes} bytes) exceeded`,
        );
      }
      const id = this.nextId++;
      const fixedRequested = options.fixedSize ?? options.FixedSize ?? false;
      const mesh = source.clone({ ...options, fixedSize: fixedRequested }, id);
      this.meshes.set(id, mesh);
      return mesh;
    }
    return this.createEditableMesh(options);
  }

  createEditableImage(options: EditableImageOptions = {}): EditableImage {
    let w = options.width ?? 256;
    let h = options.height ?? 256;
    const sizeOpt = options.size ?? options.Size;
    if (sizeOpt) {
      const sz = toVec2(sizeOpt);
      w = sz[0];
      h = sz[1];
    }
    const validW = validateImageDimension(w, "width");
    const validH = validateImageDimension(h, "height");
    const needed = validW * validH * 4;
    if (this.getMemoryUsageBytes() + needed > this.maxMemoryBytes) {
      throw new RangeError(
        `EditableAssetRegistry memory budget (${this.maxMemoryBytes} bytes) exceeded`,
      );
    }
    const id = this.nextId++;
    const image = new EditableImage(validW, validH, options.fillRgba, id, options.label ?? "EditableImage");
    this.images.set(id, image);
    return image;
  }

  async createEditableImageAsync(
    source?: EditableImage | null,
    options: EditableImageOptions = {},
  ): Promise<EditableImage> {
    if (source && !source.isDestroyed()) {
      const clone = this.createEditableImage({
        width: source.width,
        height: source.height,
        label: options.label ?? source.label,
      });
      clone.writePixelsBuffer([0, 0], [source.width, source.height], source.getBuffer());
      return clone;
    }
    return this.createEditableImage(options);
  }

  // Studio 0.751 AssetService PascalCase aliases
  CreateEditableMesh = this.createEditableMesh.bind(this);
  CreateEditableMeshAsync = this.createEditableMeshAsync.bind(this);
  CreateEditableImage = this.createEditableImage.bind(this);
  CreateEditableImageAsync = this.createEditableImageAsync.bind(this);

  getMesh(id: number): EditableMesh | undefined {
    return this.meshes.get(id);
  }

  getImage(id: number): EditableImage | undefined {
    return this.images.get(id);
  }

  get(id: number): EditableMesh | EditableImage | undefined {
    return this.meshes.get(id) ?? this.images.get(id);
  }

  listMeshes(): EditableMesh[] {
    return Array.from(this.meshes.values());
  }

  listImages(): EditableImage[] {
    return Array.from(this.images.values());
  }

  getDirtyMeshes(): EditableMesh[] {
    const out: EditableMesh[] = [];
    for (const mesh of this.meshes.values()) {
      if (!mesh.isDestroyed() && mesh.isDirty()) {
        out.push(mesh);
      }
    }
    return out;
  }

  getDirtyImages(): EditableImage[] {
    const out: EditableImage[] = [];
    for (const img of this.images.values()) {
      if (!img.isDestroyed() && img.isDirty()) {
        out.push(img);
      }
    }
    return out;
  }

  markMeshClean(id: number): boolean {
    const mesh = this.meshes.get(id);
    if (!mesh) return false;
    mesh.markClean();
    return true;
  }

  markImageClean(id: number): boolean {
    const img = this.images.get(id);
    if (!img) return false;
    img.markClean();
    return true;
  }

  flushDirty(handlers: {
    onMesh?: (mesh: EditableMesh, buffers: EditableMeshGlBuffers) => void;
    onImage?: (
      image: EditableImage,
      pixels: Uint8ClampedArray,
      dirtyRect: EditableImageDirtyRect | null,
    ) => void;
  }): { meshesUploaded: number; imagesUploaded: number } {
    let meshesUploaded = 0;
    let imagesUploaded = 0;

    if (handlers.onMesh) {
      for (const mesh of this.getDirtyMeshes()) {
        handlers.onMesh(mesh, mesh.buildGlBuffers());
        mesh.markClean();
        meshesUploaded += 1;
      }
    }

    if (handlers.onImage) {
      for (const img of this.getDirtyImages()) {
        handlers.onImage(img, img.getBuffer(), img.getDirtyRect());
        img.markClean();
        imagesUploaded += 1;
      }
    }

    return { meshesUploaded, imagesUploaded };
  }

  destroy(id: number): boolean {
    const mesh = this.meshes.get(id);
    if (mesh) {
      mesh.destroy();
      this.meshes.delete(id);
      return true;
    }
    const img = this.images.get(id);
    if (img) {
      img.destroy();
      this.images.delete(id);
      return true;
    }
    return false;
  }

  clear(): void {
    for (const mesh of this.meshes.values()) {
      mesh.destroy();
    }
    for (const img of this.images.values()) {
      img.destroy();
    }
    this.meshes.clear();
    this.images.clear();
  }

  pruneDestroyed(): number {
    let pruned = 0;
    for (const [id, mesh] of this.meshes.entries()) {
      if (mesh.isDestroyed()) {
        this.meshes.delete(id);
        pruned += 1;
      }
    }
    for (const [id, img] of this.images.entries()) {
      if (img.isDestroyed()) {
        this.images.delete(id);
        pruned += 1;
      }
    }
    return pruned;
  }

  getStats(): EditableAssetRegistryStats {
    let meshCount = 0;
    let dirtyMeshCount = 0;
    for (const mesh of this.meshes.values()) {
      if (mesh.isDestroyed()) continue;
      meshCount += 1;
      if (mesh.isDirty()) dirtyMeshCount += 1;
    }
    let imageCount = 0;
    let dirtyImageCount = 0;
    for (const img of this.images.values()) {
      if (img.isDestroyed()) continue;
      imageCount += 1;
      if (img.isDirty()) dirtyImageCount += 1;
    }
    return {
      meshCount,
      imageCount,
      dirtyMeshCount,
      dirtyImageCount,
      totalMemoryBytes: this.getMemoryUsageBytes(),
    };
  }

  /** Snapshot metadata for all live editable assets (useful for Studio diagnostics/inspector). */
  getManifest(): {
    meshes: Array<{
      id: number;
      label: string;
      fixedSize: boolean;
      vertices: number;
      faces: number;
      triangles: number;
      bones: number;
      dirty: boolean;
      memoryBytes: number;
    }>;
    images: Array<{
      id: number;
      label: string;
      width: number;
      height: number;
      dirty: boolean;
      dirtyRect: EditableImageDirtyRect | null;
      memoryBytes: number;
    }>;
    totalMemoryBytes: number;
    maxMemoryBytes: number;
  } {
    const meshes = [];
    for (const mesh of this.meshes.values()) {
      if (mesh.isDestroyed()) continue;
      meshes.push({
        id: mesh.id,
        label: mesh.label,
        fixedSize: mesh.FixedSize,
        vertices: mesh.getVertexCount(),
        faces: mesh.getFaceCount(),
        triangles: mesh.getTriangleCount(),
        bones: mesh.getBones().length,
        dirty: mesh.isDirty(),
        memoryBytes: mesh.getMemoryUsageBytes(),
      });
    }
    const images = [];
    for (const img of this.images.values()) {
      if (img.isDestroyed()) continue;
      images.push({
        id: img.id,
        label: img.label,
        width: img.width,
        height: img.height,
        dirty: img.isDirty(),
        dirtyRect: img.getDirtyRect(),
        memoryBytes: img.getMemoryUsageBytes(),
      });
    }
    return {
      meshes,
      images,
      totalMemoryBytes: this.getMemoryUsageBytes(),
      maxMemoryBytes: this.maxMemoryBytes,
    };
  }
}
