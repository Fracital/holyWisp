/**
 * Binary and ASCII parser + memoized loader for official Roblox `.mesh` assets
 * (version 1.00, 1.01, 2.00, 3.00, 3.01, 4.00, 4.01, 5.00, 5.01, 6.00, 7.00),
 * face texture, starter hair accessories, and Shirt/Pants template PNGs.
 *
 * Output vertex layout is interleaved: pos(3), norm(3), uv(2) => 8 floats/vert,
 * matching the WebGL1 buffer layout in `./avatar_3d.ts`.
 */

export type RobloxBodyMeshKey =
  | 'head'
  | 'torso'
  | 'leftArm'
  | 'rightArm'
  | 'leftLeg'
  | 'rightLeg';

export interface RobloxMeshEnvelopeData {
  /** 4 bone indices per vertex (length = vertexCount * 4). */
  boneIndices: Uint8Array;
  /** 4 bone weights [0..255] per vertex (length = vertexCount * 4). */
  boneWeights: Uint8Array;
}

export interface RobloxMeshBone {
  name: string;
  nameIndex: number;
  parentIndex: number;
  lodParentIndex: number;
  culling: number;
  /** Row-major 3x3 rotation matrix (9 floats). */
  rotation: [number, number, number, number, number, number, number, number, number];
  position: [number, number, number];
}

export interface RobloxMeshSubset {
  facesBegin: number;
  facesLength: number;
  vertsBegin: number;
  vertsLength: number;
  boneIndices: Uint16Array;
}

export interface RobloxMeshFacsMatrix {
  format: number;
  rows: number;
  cols: number;
  values: Float32Array;
}

export interface RobloxFacsBonePose {
  boneName: string;
  position: [number, number, number];
  rotationDeg: [number, number, number];
}

export interface RobloxMeshFacsData {
  format: number;
  byteLength: number;
  faceBoneNames: string[];
  faceControlNames: string[];
  quantizedTransforms: {
    px: RobloxMeshFacsMatrix;
    py: RobloxMeshFacsMatrix;
    pz: RobloxMeshFacsMatrix;
    rx: RobloxMeshFacsMatrix;
    ry: RobloxMeshFacsMatrix;
    rz: RobloxMeshFacsMatrix;
  } | null;
  twoPoseCorrectives: Uint16Array;
  threePoseCorrectives: Uint16Array;
}

export interface RobloxMeshGeometryStats {
  triangleCount: number;
  degenerateTriangleCount: number;
  surfaceArea: number;
  signedVolume: number;
}

export interface RobloxMeshHeaderInfo {
  version: string;
  format: 'ascii' | 'binary' | 'chunked';
  vertexCount: number;
  faceCount: number;
  lodCount: number;
  boneCount: number;
  subsetCount: number;
  hasFacs: boolean;
  chunks?: string[];
}

export interface ParseRobloxMeshOptions {
  /** Normalize positions into [-0.5, 0.5] (default: true). */
  normalize?: boolean;
  /** Which LOD level (0-based) to materialize into `indices` (default: 0). */
  lodIndex?: number;
  /** Override UV V-coordinate flipping (default: true for ASCII v1, false for binary v2–v7). */
  flipV?: boolean;
}

export interface ParsedRobloxMesh {
  version: string;
  vertices: Float32Array;
  indices: Uint16Array;
  vertexCount: number;
  faceCount: number;
  min: [number, number, number];
  max: [number, number, number];
  size: [number, number, number];
  /** Optional per-vertex tangents (tx, ty, tz, sign), 4 floats/vert when authored (v2+). */
  tangents?: Float32Array;
  /** Optional per-vertex RGBA colors, 4 bytes/vert when vertexSize >= 40 (v2+/v4/v5). */
  colors?: Uint8Array;
  /** Optional LOD face offset table (v3/v4/v5). LOD k covers faces [lodOffsets[k], lodOffsets[k+1]). */
  lodOffsets?: Uint32Array;
  /** Active LOD level materialized in `indices` (default: 0). */
  activeLodIndex?: number;
  /** Optional LOD type enum (v4/v5: 0=None, 1=Unknown, 2=Rbf, 3=Zeux). */
  lodType?: number;
  /** Optional high-quality LOD count (v4/v5). */
  numHighQualityLODs?: number;
  /** Total faces across all LODs before LOD slicing. */
  totalFaceCount?: number;
  /** Optional vertex skinning envelopes (v4/v5 when numBones > 0). */
  envelopes?: RobloxMeshEnvelopeData;
  /** Optional skeleton bones (v4/v5). */
  bones?: RobloxMeshBone[];
  /** Optional mesh skinning subsets (v4/v5). */
  subsets?: RobloxMeshSubset[];
  /** Optional facial animation (FACS) payload (v5). */
  facs?: RobloxMeshFacsData;
}

export type RobloxMeshSet = Partial<Record<RobloxBodyMeshKey, ParsedRobloxMesh>>;

export interface StarterAccessorySpec {
  assetId: string;
  meshId: number;
  textureId: number;
  offset: [number, number, number];
  scale: [number, number, number];
}

export interface LoadedAccessory {
  spec: StarterAccessorySpec;
  mesh: ParsedRobloxMesh;
  texture: HTMLImageElement | null;
}

export interface ClothingTemplateImages {
  assetId: string;
  kind: 'shirt' | 'pants';
  upperTorso: HTMLCanvasElement;
  lowerTorso: HTMLCanvasElement;
  upperLimb: HTMLCanvasElement;
  lowerLimb: HTMLCanvasElement;
  foot: HTMLCanvasElement;
}

const MESH_URLS: Record<RobloxBodyMeshKey, string> = {
  head: '/rbx/cdn/content/avatar/heads/head.mesh',
  torso: '/rbx/cdn/content/avatar/meshes/torso.mesh',
  leftArm: '/rbx/cdn/content/avatar/meshes/leftarm.mesh',
  rightArm: '/rbx/cdn/content/avatar/meshes/rightarm.mesh',
  leftLeg: '/rbx/cdn/content/avatar/meshes/leftleg.mesh',
  rightLeg: '/rbx/cdn/content/avatar/meshes/rightleg.mesh',
};

const FACE_TEXTURE_URL = '/rbx/cdn/content/textures/face.png';

export const STARTER_ACCESSORY_SPECS: Record<string, StarterAccessorySpec> = {
  '62724852': {
    assetId: '62724852',
    meshId: 81642452,
    textureId: 6858317942,
    offset: [0, 0.24, 0.04],
    scale: [1.0, 1.0, 1.0],
  },
  '62234425': {
    assetId: '62724852',
    meshId: 81642452,
    textureId: 6858317942,
    offset: [0, 0.24, 0.04],
    scale: [1.0, 1.0, 1.0],
  },
  '63690008': {
    assetId: '63690008',
    meshId: 83293901,
    textureId: 6858317867,
    offset: [0, 0.30, -0.04],
    scale: [1.0, 1.04, 1.0],
  },
};

export const STARTER_CLOTHING_SPECS: Record<string, { kind: 'shirt' | 'pants'; templateId: number }> = {
  '144076436': { kind: 'shirt', templateId: 144076435 },
  '144076358': { kind: 'shirt', templateId: 144076357 },
  '144076512': { kind: 'pants', templateId: 144076511 },
  '144076511': { kind: 'pants', templateId: 144076511 },
  '144076760': { kind: 'pants', templateId: 144076759 },
};

const SUPPORTED_MESH_VERSIONS = new Set([
  '1.00',
  '1.01',
  '2.00',
  '3.00',
  '3.01',
  '4.00',
  '4.01',
  '5.00',
  '5.01',
  '6.00',
  '7.00',
]);

export function isSupportedRobloxMeshVersion(version: string): boolean {
  return SUPPORTED_MESH_VERSIONS.has(version.trim());
}

export function getRobloxMeshVersionFamily(
  version: string,
): 'ascii' | 'binary-v2' | 'binary-v3' | 'binary-v4' | 'binary-v5' | 'chunked' | null {
  const v = version.trim();
  if (v === '1.00' || v === '1.01') return 'ascii';
  if (v === '2.00') return 'binary-v2';
  if (v === '3.00' || v === '3.01') return 'binary-v3';
  if (v === '4.00' || v === '4.01') return 'binary-v4';
  if (v === '5.00' || v === '5.01') return 'binary-v5';
  if (v === '6.00' || v === '7.00') return 'chunked';
  return null;
}

/**
 * Return parsed `{ major, minor, family }` metadata for a supported `.mesh` version string.
 */
export function getRobloxMeshVersionInfo(version: string): {
  major: number;
  minor: number;
  family: 'ascii' | 'binary-v2' | 'binary-v3' | 'binary-v4' | 'binary-v5' | 'chunked';
} | null {
  const family = getRobloxMeshVersionFamily(version);
  if (!family) return null;
  const parts = version.trim().split('.');
  const major = Number(parts[0]);
  const minor = Number(parts[1]);
  if (!Number.isInteger(major) || !Number.isInteger(minor)) return null;
  return { major, minor, family };
}

/**
 * Map a Roblox `.mesh` v4–v7 `lodType` enum value to its canonical label.
 */
export function getRobloxMeshLodTypeLabel(lodType: number | undefined): string {
  if (lodType === 0) return 'None';
  if (lodType === 1) return 'Unknown';
  if (lodType === 2) return 'Rbf';
  if (lodType === 3) return 'Zeux';
  return 'Unknown';
}

/**
 * Return `true` when `version` uses the chunked binary `.mesh` container (`6.00` or `7.00`).
 */
export function isRobloxMeshVersionChunked(version: string): boolean {
  return getRobloxMeshVersionFamily(version) === 'chunked';
}

/**
 * Return `true` when `version` uses the legacy ASCII `.mesh` format (`1.00` or `1.01`).
 */
export function isRobloxMeshVersionAscii(version: string): boolean {
  return getRobloxMeshVersionFamily(version) === 'ascii';
}

/**
 * Return `true` when `version` supports embedded Dynamic Head FACS data (`5.00`, `5.01`, `6.00`, `7.00`).
 */
export function supportsRobloxMeshFacsVersion(version: string): boolean {
  const family = getRobloxMeshVersionFamily(version);
  return family === 'binary-v5' || family === 'chunked';
}

/**
 * Return `true` when `version` supports skeletal bones/envelopes/subsets (`4.00` through `7.00`).
 */
export function supportsRobloxMeshSkinningVersion(version: string): boolean {
  const family = getRobloxMeshVersionFamily(version);
  return family === 'binary-v4' || family === 'binary-v5' || family === 'chunked';
}

/**
 * Return `true` when `version` supports embedded multi-LOD offset tables (`3.00` through `7.00`).
 */
export function supportsRobloxMeshLodsVersion(version: string): boolean {
  const family = getRobloxMeshVersionFamily(version);
  return (
    family === 'binary-v3' ||
    family === 'binary-v4' ||
    family === 'binary-v5' ||
    family === 'chunked'
  );
}

/**
 * Return the active LOD index materialized in `mesh.indices` (defaults to `0`).
 */
export function getRobloxMeshActiveLodIndex(mesh: ParsedRobloxMesh): number {
  return mesh.activeLodIndex !== undefined ? mesh.activeLodIndex : 0;
}

const MAX_WEBGL1_VERTICES = 65535;
const MAX_MESH_FACES = 250_000;
const MAX_LOD_OFFSETS = 64;
const MAX_BONES = 4096;
const MAX_SUBSETS = 4096;
const MAX_BONE_NAMES_BYTES = 4 * 1024 * 1024;
const MAX_FACS_BYTES = 16 * 1024 * 1024;
const MAX_FACS_MATRIX_ELEMS = 1_000_000;
const FLOAT32_MAX = 3.4028234663852886e38;

const UTF8_DECODER = new TextDecoder('utf-8', { fatal: false });
const ASCII_DECODER = new TextDecoder('ascii', { fatal: false });

function isFiniteFloat32(v: number): boolean {
  return Number.isFinite(v) && Math.abs(v) <= FLOAT32_MAX;
}

const ASCII_FLOAT_RE = /^[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?$/;

function parseStrictAsciiFloat(raw: string): number {
  const s = raw.trim();
  if (!ASCII_FLOAT_RE.test(s)) return NaN;
  return Number(s);
}

function tryNormalizeNormal(nx: number, ny: number, nz: number): [number, number, number] | null {
  if (!Number.isFinite(nx) || !Number.isFinite(ny) || !Number.isFinite(nz)) {
    return null;
  }
  const len = Math.hypot(nx, ny, nz);
  if (!Number.isFinite(len) || len <= 1e-12) {
    return null;
  }
  const inv = 1 / len;
  const rx = nx * inv;
  const ry = ny * inv;
  const rz = nz * inv;
  if (!Number.isFinite(rx) || !Number.isFinite(ry) || !Number.isFinite(rz)) {
    return null;
  }
  return [rx, ry, rz];
}

function orthogonalTangent(nx: number, ny: number, nz: number): [number, number, number] {
  const ax = Math.abs(nx) < 0.9 ? 1 : 0;
  const ay = Math.abs(nx) < 0.9 ? 0 : 1;
  const az = 0;
  const tx = ay * nz - az * ny;
  const ty = az * nx - ax * nz;
  const tz = ax * ny - ay * nx;
  const len = Math.hypot(tx, ty, tz);
  if (!Number.isFinite(len) || len <= 1e-12) return [1, 0, 0];
  return [tx / len, ty / len, tz / len];
}

function recomputeDegenerateNormals(
  vertices: Float32Array,
  indices: Uint16Array,
  missingMask: Uint8Array,
): void {
  const numVerts = missingMask.length;
  const accum = new Float32Array(numVerts * 3);
  for (let i = 0; i + 2 < indices.length; i += 3) {
    const ia = indices[i];
    const ib = indices[i + 1];
    const ic = indices[i + 2];
    if (!missingMask[ia] && !missingMask[ib] && !missingMask[ic]) continue;
    const oa = ia * 8;
    const ob = ib * 8;
    const oc = ic * 8;
    const e1x = vertices[ob] - vertices[oa];
    const e1y = vertices[ob + 1] - vertices[oa + 1];
    const e1z = vertices[ob + 2] - vertices[oa + 2];
    const e2x = vertices[oc] - vertices[oa];
    const e2y = vertices[oc + 1] - vertices[oa + 1];
    const e2z = vertices[oc + 2] - vertices[oa + 2];
    const fnx = e1y * e2z - e1z * e2y;
    const fny = e1z * e2x - e1x * e2z;
    const fnz = e1x * e2y - e1y * e2x;
    if (!Number.isFinite(fnx) || !Number.isFinite(fny) || !Number.isFinite(fnz)) continue;
    if (missingMask[ia]) {
      accum[ia * 3] += fnx;
      accum[ia * 3 + 1] += fny;
      accum[ia * 3 + 2] += fnz;
    }
    if (missingMask[ib]) {
      accum[ib * 3] += fnx;
      accum[ib * 3 + 1] += fny;
      accum[ib * 3 + 2] += fnz;
    }
    if (missingMask[ic]) {
      accum[ic * 3] += fnx;
      accum[ic * 3 + 1] += fny;
      accum[ic * 3 + 2] += fnz;
    }
  }
  for (let i = 0; i < numVerts; i++) {
    if (!missingMask[i]) continue;
    const unit = tryNormalizeNormal(accum[i * 3], accum[i * 3 + 1], accum[i * 3 + 2]);
    const dst = i * 8;
    if (unit) {
      vertices[dst + 3] = unit[0];
      vertices[dst + 4] = unit[1];
      vertices[dst + 5] = unit[2];
    } else {
      vertices[dst + 3] = 0;
      vertices[dst + 4] = 1;
      vertices[dst + 5] = 0;
    }
  }
}

export function getRobloxMeshLodCount(mesh: ParsedRobloxMesh): number {
  if (!mesh.lodOffsets || mesh.lodOffsets.length < 2) return 1;
  return mesh.lodOffsets.length - 1;
}

export function getRobloxMeshLodFaceCount(mesh: ParsedRobloxMesh, lodIndex: number): number {
  if (!Number.isInteger(lodIndex) || lodIndex < 0) return 0;
  if (!mesh.lodOffsets || mesh.lodOffsets.length < 2) {
    return lodIndex === 0 ? mesh.faceCount : 0;
  }
  if (lodIndex + 1 >= mesh.lodOffsets.length) return 0;
  const start = mesh.lodOffsets[lodIndex];
  const end = mesh.lodOffsets[lodIndex + 1];
  return end > start ? end - start : 0;
}

/**
 * List the FACS base control names that apply a non-zero translation or rotation to `boneName`.
 */
export function listFacsControlsForBone(
  facs: RobloxMeshFacsData,
  boneName: string,
  epsilon = 1e-6,
): string[] {
  const boneIdx = facs.faceBoneNames.indexOf(boneName);
  const qt = facs.quantizedTransforms;
  if (boneIdx < 0 || !qt) return [];
  const mats = [qt.px, qt.py, qt.pz, qt.rx, qt.ry, qt.rz];
  const ctrlCount = facs.faceControlNames.length;
  const active: string[] = [];
  for (let c = 0; c < ctrlCount; c++) {
    let touches = false;
    for (let m = 0; m < mats.length; m++) {
      const mat = mats[m];
      if (boneIdx >= mat.rows || c >= mat.cols) continue;
      if (Math.abs(mat.values[boneIdx * mat.cols + c]) > epsilon) {
        touches = true;
        break;
      }
    }
    if (touches) active.push(facs.faceControlNames[c]);
  }
  return active;
}

export function resolveBoneEnvelopeWeights(
  envelopes: RobloxMeshEnvelopeData,
  vertexIndex: number,
): [number, number, number, number] {
  const base = vertexIndex * 4;
  if (vertexIndex < 0 || base + 3 >= envelopes.boneWeights.length) {
    return [1, 0, 0, 0];
  }
  const w0 = envelopes.boneWeights[base];
  const w1 = envelopes.boneWeights[base + 1];
  const w2 = envelopes.boneWeights[base + 2];
  const w3 = envelopes.boneWeights[base + 3];
  const sum = w0 + w1 + w2 + w3;
  if (sum <= 0) return [1, 0, 0, 0];
  const inv = 1 / sum;
  return [w0 * inv, w1 * inv, w2 * inv, w3 * inv];
}

export function resolveVertexBoneIndices(
  mesh: ParsedRobloxMesh,
  vertexIndex: number,
): [number, number, number, number] {
  const env = mesh.envelopes;
  const boneCount = mesh.bones ? mesh.bones.length : 0;
  if (!env || boneCount === 0 || vertexIndex < 0 || vertexIndex >= mesh.vertexCount) {
    return [0, 0, 0, 0];
  }
  const base = vertexIndex * 4;
  let subset: RobloxMeshSubset | null = null;
  if (mesh.subsets) {
    for (let i = 0; i < mesh.subsets.length; i++) {
      const s = mesh.subsets[i];
      if (vertexIndex >= s.vertsBegin && vertexIndex < s.vertsBegin + s.vertsLength) {
        subset = s;
        break;
      }
    }
  }
  const mapIndex = (raw: number): number => {
    if (subset && raw < subset.boneIndices.length) {
      const mapped = subset.boneIndices[raw];
      return mapped < boneCount ? mapped : 0;
    }
    return raw < boneCount ? raw : 0;
  };
  return [
    mapIndex(env.boneIndices[base]),
    mapIndex(env.boneIndices[base + 1]),
    mapIndex(env.boneIndices[base + 2]),
    mapIndex(env.boneIndices[base + 3]),
  ];
}

export function computeBindWorldMatrices(bones: RobloxMeshBone[]): Float32Array {
  const out = new Float32Array(bones.length * 16);
  for (let i = 0; i < bones.length; i++) {
    const b = bones[i];
    const [r00, r01, r02, r10, r11, r12, r20, r21, r22] = b.rotation;
    const [px, py, pz] = b.position;
    // Column-major 4x4 WebGL matrix from row-major 3x3 R and mesh-space translation p
    const o = i * 16;
    out[o + 0] = r00;
    out[o + 1] = r10;
    out[o + 2] = r20;
    out[o + 3] = 0;
    out[o + 4] = r01;
    out[o + 5] = r11;
    out[o + 6] = r21;
    out[o + 7] = 0;
    out[o + 8] = r02;
    out[o + 9] = r12;
    out[o + 10] = r22;
    out[o + 11] = 0;
    out[o + 12] = px;
    out[o + 13] = py;
    out[o + 14] = pz;
    out[o + 15] = 1;
  }
  return out;
}

export function computeSkinMatrices(
  bones: RobloxMeshBone[],
  worldMatrices: Float32Array,
  inverseBindMatrices?: Float32Array,
): Float32Array {
  const count = bones.length;
  const invBind =
    inverseBindMatrices && inverseBindMatrices.length >= count * 16
      ? inverseBindMatrices
      : computeInverseBindMatrices(bones);
  const out = new Float32Array(count * 16);
  for (let i = 0; i < count; i++) {
    const o = i * 16;
    if (o + 16 > worldMatrices.length) {
      out[o] = 1;
      out[o + 5] = 1;
      out[o + 10] = 1;
      out[o + 15] = 1;
      continue;
    }
    // Column-major 4x4 multiply: out = world * invBind
    for (let col = 0; col < 4; col++) {
      const b0 = invBind[o + col * 4];
      const b1 = invBind[o + col * 4 + 1];
      const b2 = invBind[o + col * 4 + 2];
      const b3 = invBind[o + col * 4 + 3];
      for (let row = 0; row < 4; row++) {
        out[o + col * 4 + row] =
          worldMatrices[o + row] * b0 +
          worldMatrices[o + 4 + row] * b1 +
          worldMatrices[o + 8 + row] * b2 +
          worldMatrices[o + 12 + row] * b3;
      }
    }
  }
  return out;
}

export function computeInverseBindMatrices(bones: RobloxMeshBone[]): Float32Array {
  const out = new Float32Array(bones.length * 16);
  for (let i = 0; i < bones.length; i++) {
    const b = bones[i];
    const [r00, r01, r02, r10, r11, r12, r20, r21, r22] = b.rotation;
    const [px, py, pz] = b.position;
    // Transpose of row-major R is R^T; in column-major WebGL layout, column j is row j of R^T = col j of R?
    // Wait: (R^T * v)_k = R_{0k}*vx + R_{1k}*vy + R_{2k}*vz.
    // In column-major M: (M * v)_k = M[0*4+k]*vx + M[1*4+k]*vy + M[2*4+k]*vz.
    // Therefore M[col*4 + row] = R^T[row, col] = R[col, row].
    const o = i * 16;
    out[o + 0] = r00;
    out[o + 1] = r01;
    out[o + 2] = r02;
    out[o + 3] = 0;
    out[o + 4] = r10;
    out[o + 5] = r11;
    out[o + 6] = r12;
    out[o + 7] = 0;
    out[o + 8] = r20;
    out[o + 9] = r21;
    out[o + 10] = r22;
    out[o + 11] = 0;
    // Translation = -R^T * p
    out[o + 12] = -(r00 * px + r10 * py + r20 * pz);
    out[o + 13] = -(r01 * px + r11 * py + r21 * pz);
    out[o + 14] = -(r02 * px + r12 * py + r22 * pz);
    out[o + 15] = 1;
  }
  return out;
}

export function skinMeshVertices(
  mesh: ParsedRobloxMesh,
  boneSkinMatrices: Float32Array,
): Float32Array {
  const src = mesh.vertices;
  const out = new Float32Array(src.length);
  const env = mesh.envelopes;
  const boneCount = mesh.bones ? mesh.bones.length : 0;
  if (!env || boneCount === 0 || boneSkinMatrices.length < boneCount * 16) {
    out.set(src);
    return out;
  }

  for (let i = 0; i < mesh.vertexCount; i++) {
    const base = i * 8;
    const vx = src[base];
    const vy = src[base + 1];
    const vz = src[base + 2];
    const nx = src[base + 3];
    const ny = src[base + 4];
    const nz = src[base + 5];

    const [b0, b1, b2, b3] = resolveVertexBoneIndices(mesh, i);
    const [w0, w1, w2, w3] = resolveBoneEnvelopeWeights(env, i);
    const idxs = [b0, b1, b2, b3];
    const ws = [w0, w1, w2, w3];

    let px = 0;
    let py = 0;
    let pz = 0;
    let rnx = 0;
    let rny = 0;
    let rnz = 0;

    for (let k = 0; k < 4; k++) {
      const w = ws[k];
      if (w <= 0) continue;
      const m = idxs[k] * 16;
      const m0 = boneSkinMatrices[m];
      const m1 = boneSkinMatrices[m + 1];
      const m2 = boneSkinMatrices[m + 2];
      const m4 = boneSkinMatrices[m + 4];
      const m5 = boneSkinMatrices[m + 5];
      const m6 = boneSkinMatrices[m + 6];
      const m8 = boneSkinMatrices[m + 8];
      const m9 = boneSkinMatrices[m + 9];
      const m10 = boneSkinMatrices[m + 10];
      const m12 = boneSkinMatrices[m + 12];
      const m13 = boneSkinMatrices[m + 13];
      const m14 = boneSkinMatrices[m + 14];

      px += w * (m0 * vx + m4 * vy + m8 * vz + m12);
      py += w * (m1 * vx + m5 * vy + m9 * vz + m13);
      pz += w * (m2 * vx + m6 * vy + m10 * vz + m14);
      rnx += w * (m0 * nx + m4 * ny + m8 * nz);
      rny += w * (m1 * nx + m5 * ny + m9 * nz);
      rnz += w * (m2 * nx + m6 * ny + m10 * nz);
    }

    const unitN = tryNormalizeNormal(rnx, rny, rnz);
    out[base] = sanitizeFinite(px, vx);
    out[base + 1] = sanitizeFinite(py, vy);
    out[base + 2] = sanitizeFinite(pz, vz);
    out[base + 3] = unitN ? unitN[0] : nx;
    out[base + 4] = unitN ? unitN[1] : ny;
    out[base + 5] = unitN ? unitN[2] : nz;
    out[base + 6] = src[base + 6];
    out[base + 7] = src[base + 7];
  }
  return out;
}

export function computeBoundingSphere(
  mesh: ParsedRobloxMesh,
): { center: [number, number, number]; radius: number } {
  const verts = mesh.vertices;
  const count = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  if (count <= 0) {
    return { center: [0, 0, 0], radius: 0 };
  }
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    const x = verts[o];
    const y = verts[o + 1];
    const z = verts[o + 2];
    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) continue;
    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }
  if (!Number.isFinite(minX)) {
    return { center: [0, 0, 0], radius: 0 };
  }
  const cx = minX + (maxX - minX) * 0.5;
  const cy = minY + (maxY - minY) * 0.5;
  const cz = minZ + (maxZ - minZ) * 0.5;
  let maxDistSq = 0;
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    const dx = verts[o] - cx;
    const dy = verts[o + 1] - cy;
    const dz = verts[o + 2] - cz;
    const d2 = dx * dx + dy * dy + dz * dz;
    if (Number.isFinite(d2) && d2 > maxDistSq) maxDistSq = d2;
  }
  return {
    center: [
      Number.isFinite(cx) ? cx : 0,
      Number.isFinite(cy) ? cy : 0,
      Number.isFinite(cz) ? cz : 0,
    ],
    radius: Math.sqrt(maxDistSq),
  };
}

const UTF8_ENCODER = new TextEncoder();

function encodeTangentByte(val: number): number {
  const clamped = val < -1 ? -1 : val > 1 ? 1 : val;
  const b = Math.round(clamped * 127 + 127);
  return b < 0 ? 0 : b > 254 ? 254 : b;
}

function writeBinaryVertices40(
  out: Uint8Array,
  dv: DataView,
  startOffset: number,
  mesh: ParsedRobloxMesh,
  numVerts: number,
): number {
  const verts = mesh.vertices;
  const tangents = mesh.tangents;
  const colors = mesh.colors;
  let o = startOffset;
  for (let i = 0; i < numVerts; i++) {
    const src = i * 8;
    dv.setFloat32(o, sanitizeFinite(verts[src], 0), true);
    dv.setFloat32(o + 4, sanitizeFinite(verts[src + 1], 0), true);
    dv.setFloat32(o + 8, sanitizeFinite(verts[src + 2], 0), true);
    dv.setFloat32(o + 12, sanitizeFinite(verts[src + 3], 0), true);
    dv.setFloat32(o + 16, sanitizeFinite(verts[src + 4], 1), true);
    dv.setFloat32(o + 20, sanitizeFinite(verts[src + 5], 0), true);
    dv.setFloat32(o + 24, sanitizeFinite(verts[src + 6], 0), true);
    dv.setFloat32(o + 28, sanitizeFinite(verts[src + 7], 0), true);
    if (tangents && i * 4 + 3 < tangents.length) {
      const tSrc = i * 4;
      out[o + 32] = encodeTangentByte(tangents[tSrc]);
      out[o + 33] = encodeTangentByte(tangents[tSrc + 1]);
      out[o + 34] = encodeTangentByte(tangents[tSrc + 2]);
      out[o + 35] = tangents[tSrc + 3] < 0 ? 0 : 254;
    }
    if (colors && i * 4 + 3 < colors.length) {
      const cSrc = i * 4;
      out[o + 36] = colors[cSrc];
      out[o + 37] = colors[cSrc + 1];
      out[o + 38] = colors[cSrc + 2];
      out[o + 39] = colors[cSrc + 3];
    } else {
      out[o + 36] = 255;
      out[o + 37] = 255;
      out[o + 38] = 255;
      out[o + 39] = 255;
    }
    o += 40;
  }
  return o;
}

function sanitizeLodOffsetsForSerialize(
  lodOffsets: Uint32Array | undefined,
  numFaces: number,
): Uint32Array {
  if (!lodOffsets || lodOffsets.length < 2 || lodOffsets.length > MAX_LOD_OFFSETS) {
    return new Uint32Array([0, numFaces]);
  }
  for (let i = 0; i < lodOffsets.length; i++) {
    if (lodOffsets[i] > numFaces || (i > 0 && lodOffsets[i] < lodOffsets[i - 1])) {
      return new Uint32Array([0, numFaces]);
    }
  }
  return lodOffsets;
}

/**
 * Compute Gram-Schmidt orthonormalized per-vertex UV tangents + handedness sign
 * (tx, ty, tz, sign) for meshes lacking authored tangents (v1/v2).
 */
export function computeMeshTangents(mesh: ParsedRobloxMesh): Float32Array {
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const out = new Float32Array(numVerts * 4);
  const tan1 = new Float32Array(numVerts * 3);
  const tan2 = new Float32Array(numVerts * 3);
  const verts = mesh.vertices;
  const idx = mesh.indices;

  for (let i = 0; i + 2 < idx.length; i += 3) {
    const i1 = idx[i];
    const i2 = idx[i + 1];
    const i3 = idx[i + 2];
    if (i1 >= numVerts || i2 >= numVerts || i3 >= numVerts) continue;

    const o1 = i1 * 8;
    const o2 = i2 * 8;
    const o3 = i3 * 8;
    const x1 = verts[o2] - verts[o1];
    const y1 = verts[o2 + 1] - verts[o1 + 1];
    const z1 = verts[o2 + 2] - verts[o1 + 2];
    const x2 = verts[o3] - verts[o1];
    const y2 = verts[o3 + 1] - verts[o1 + 1];
    const z2 = verts[o3 + 2] - verts[o1 + 2];

    const s1 = verts[o2 + 6] - verts[o1 + 6];
    const t1 = verts[o2 + 7] - verts[o1 + 7];
    const s2 = verts[o3 + 6] - verts[o1 + 6];
    const t2 = verts[o3 + 7] - verts[o1 + 7];

    const denom = s1 * t2 - s2 * t1;
    if (!Number.isFinite(denom) || Math.abs(denom) <= 1e-12) continue;
    const r = 1 / denom;

    const sx = (t2 * x1 - t1 * x2) * r;
    const sy = (t2 * y1 - t1 * y2) * r;
    const sz = (t2 * z1 - t1 * z2) * r;
    const tx = (s1 * x2 - s2 * x1) * r;
    const ty = (s1 * y2 - s2 * y1) * r;
    const tz = (s1 * z2 - s2 * z1) * r;
    if (
      !Number.isFinite(sx) ||
      !Number.isFinite(sy) ||
      !Number.isFinite(sz) ||
      !Number.isFinite(tx) ||
      !Number.isFinite(ty) ||
      !Number.isFinite(tz)
    ) {
      continue;
    }

    const tri = [i1, i2, i3];
    for (let k = 0; k < 3; k++) {
      const vi = tri[k] * 3;
      tan1[vi] += sx;
      tan1[vi + 1] += sy;
      tan1[vi + 2] += sz;
      tan2[vi] += tx;
      tan2[vi + 1] += ty;
      tan2[vi + 2] += tz;
    }
  }

  for (let i = 0; i < numVerts; i++) {
    const vo = i * 8;
    const nx = verts[vo + 3];
    const ny = verts[vo + 4];
    const nz = verts[vo + 5];
    const to = i * 3;
    const tx = tan1[to];
    const ty = tan1[to + 1];
    const tz = tan1[to + 2];

    const dotNT = nx * tx + ny * ty + nz * tz;
    const ox = tx - nx * dotNT;
    const oy = ty - ny * dotNT;
    const oz = tz - nz * dotNT;
    const unit = tryNormalizeNormal(ox, oy, oz);
    const dst = i * 4;
    if (unit) {
      out[dst] = unit[0];
      out[dst + 1] = unit[1];
      out[dst + 2] = unit[2];
      const cx = ny * tz - nz * ty;
      const cy = nz * tx - nx * tz;
      const cz = nx * ty - ny * tx;
      const w = cx * tan2[to] + cy * tan2[to + 1] + cz * tan2[to + 2] < 0 ? -1 : 1;
      out[dst + 3] = w;
    } else {
      const fallback = orthogonalTangent(nx, ny, nz);
      out[dst] = fallback[0];
      out[dst + 1] = fallback[1];
      out[dst + 2] = fallback[2];
      out[dst + 3] = 1;
    }
  }

  return out;
}

/**
 * Serialize a `ParsedRobloxMesh` into a canonical Roblox binary `version 2.00` `.mesh` buffer
 * (12-byte header, 40-byte vertices with encoded tangents + RGBA colors, 12-byte faces).
 */
export function serializeRobloxMeshV2(mesh: ParsedRobloxMesh): Uint8Array {
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const numFaces = Math.min(mesh.faceCount, Math.floor(mesh.indices.length / 3));
  const magic = 'version 2.00\n';
  const headerSize = 12;
  const vertexSize = 40;
  const faceSize = 12;
  const totalBytes = magic.length + headerSize + numVerts * vertexSize + numFaces * faceSize;
  const out = new Uint8Array(totalBytes);
  const dv = new DataView(out.buffer);

  for (let i = 0; i < magic.length; i++) out[i] = magic.charCodeAt(i);
  let o = magic.length;
  dv.setUint16(o, headerSize, true);
  dv.setUint8(o + 2, vertexSize);
  dv.setUint8(o + 3, faceSize);
  dv.setUint32(o + 4, numVerts, true);
  dv.setUint32(o + 8, numFaces, true);
  o += headerSize;

  o = writeBinaryVertices40(out, dv, o, mesh, numVerts);

  const idx = mesh.indices;
  for (let i = 0; i < numFaces; i++) {
    const fSrc = i * 3;
    const a = idx[fSrc] < numVerts ? idx[fSrc] : 0;
    const b = idx[fSrc + 1] < numVerts ? idx[fSrc + 1] : 0;
    const c = idx[fSrc + 2] < numVerts ? idx[fSrc + 2] : 0;
    dv.setUint32(o, a, true);
    dv.setUint32(o + 4, b, true);
    dv.setUint32(o + 8, c, true);
    o += faceSize;
  }

  return out;
}

/**
 * Serialize a `ParsedRobloxMesh` into a canonical Roblox binary `version 3.01` `.mesh` buffer
 * (16-byte header, 40-byte vertices, 12-byte faces, and 4-byte LOD offset table).
 */
export function serializeRobloxMeshV3(mesh: ParsedRobloxMesh): Uint8Array {
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const numFaces = Math.min(mesh.faceCount, Math.floor(mesh.indices.length / 3));
  const lodOffsets = sanitizeLodOffsetsForSerialize(mesh.lodOffsets, numFaces);
  const magic = 'version 3.01\n';
  const headerSize = 16;
  const vertexSize = 40;
  const faceSize = 12;
  const lodOffsetSize = 4;
  const totalBytes =
    magic.length +
    headerSize +
    numVerts * vertexSize +
    numFaces * faceSize +
    lodOffsets.length * lodOffsetSize;
  const out = new Uint8Array(totalBytes);
  const dv = new DataView(out.buffer);

  for (let i = 0; i < magic.length; i++) out[i] = magic.charCodeAt(i);
  let o = magic.length;
  dv.setUint16(o, headerSize, true);
  dv.setUint8(o + 2, vertexSize);
  dv.setUint8(o + 3, faceSize);
  dv.setUint16(o + 4, lodOffsetSize, true);
  dv.setUint16(o + 6, lodOffsets.length, true);
  dv.setUint32(o + 8, numVerts, true);
  dv.setUint32(o + 12, numFaces, true);
  o += headerSize;

  o = writeBinaryVertices40(out, dv, o, mesh, numVerts);

  const idx = mesh.indices;
  for (let i = 0; i < numFaces; i++) {
    const fSrc = i * 3;
    const a = idx[fSrc] < numVerts ? idx[fSrc] : 0;
    const b = idx[fSrc + 1] < numVerts ? idx[fSrc + 1] : 0;
    const c = idx[fSrc + 2] < numVerts ? idx[fSrc + 2] : 0;
    dv.setUint32(o, a, true);
    dv.setUint32(o + 4, b, true);
    dv.setUint32(o + 8, c, true);
    o += faceSize;
  }

  for (let i = 0; i < lodOffsets.length; i++) {
    dv.setUint32(o, lodOffsets[i], true);
    o += lodOffsetSize;
  }

  return out;
}

function serializeFacsFormat1(facs: RobloxMeshFacsData): Uint8Array {
  const encodeNullList = (names: string[]): Uint8Array => {
    const chunks = names.map((n) => UTF8_ENCODER.encode((n || '').replace(/\0/g, '')));
    let total = 0;
    for (let i = 0; i < chunks.length; i++) total += chunks[i].byteLength + 1;
    const buf = new Uint8Array(total);
    let pos = 0;
    for (let i = 0; i < chunks.length; i++) {
      buf.set(chunks[i], pos);
      pos += chunks[i].byteLength;
      buf[pos++] = 0;
    }
    return buf;
  };

  const boneNamesBuf = encodeNullList(facs.faceBoneNames);
  const controlNamesBuf = encodeNullList(facs.faceControlNames);

  const qt = facs.quantizedTransforms;
  let quantizedSize = 0;
  const matrices = qt ? [qt.px, qt.py, qt.pz, qt.rx, qt.ry, qt.rz] : [];
  for (let i = 0; i < matrices.length; i++) {
    const m = matrices[i];
    const rows = m.rows > 0 && Number.isSafeInteger(m.rows) ? m.rows : 0;
    const cols = m.cols > 0 && Number.isSafeInteger(m.cols) ? m.cols : 0;
    quantizedSize += 10 + rows * cols * 4;
  }

  const twoCount = facs.twoPoseCorrectives.length - (facs.twoPoseCorrectives.length % 2);
  const threeCount = facs.threePoseCorrectives.length - (facs.threePoseCorrectives.length % 3);
  const twoSize = twoCount * 2;
  const threeSize = threeCount * 2;

  const totalSize =
    24 + boneNamesBuf.byteLength + controlNamesBuf.byteLength + quantizedSize + twoSize + threeSize;
  const out = new Uint8Array(totalSize);
  const dv = new DataView(out.buffer);
  dv.setUint32(0, boneNamesBuf.byteLength, true);
  dv.setUint32(4, controlNamesBuf.byteLength, true);
  dv.setUint32(8, quantizedSize >>> 0, true);
  dv.setUint32(12, Math.floor(quantizedSize / 0x100000000), true);
  dv.setUint32(16, twoSize, true);
  dv.setUint32(20, threeSize, true);

  let o = 24;
  out.set(boneNamesBuf, o);
  o += boneNamesBuf.byteLength;
  out.set(controlNamesBuf, o);
  o += controlNamesBuf.byteLength;

  for (let i = 0; i < matrices.length; i++) {
    const m = matrices[i];
    const rows = m.rows > 0 && Number.isSafeInteger(m.rows) ? m.rows : 0;
    const cols = m.cols > 0 && Number.isSafeInteger(m.cols) ? m.cols : 0;
    const count = rows * cols;
    dv.setUint16(o, 1, true); // float32 lossless format 1
    dv.setUint32(o + 2, rows, true);
    dv.setUint32(o + 6, cols, true);
    o += 10;
    for (let j = 0; j < count; j++) {
      dv.setFloat32(o + j * 4, j < m.values.length ? sanitizeFinite(m.values[j], 0) : 0, true);
    }
    o += count * 4;
  }

  for (let i = 0; i < twoCount; i++) {
    dv.setUint16(o + i * 2, facs.twoPoseCorrectives[i], true);
  }
  o += twoSize;

  for (let i = 0; i < threeCount; i++) {
    dv.setUint16(o + i * 2, facs.threePoseCorrectives[i], true);
  }

  return out;
}

function serializeRobloxMeshV4OrV5(mesh: ParsedRobloxMesh, isV5: boolean): Uint8Array {
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const numFaces = Math.min(mesh.faceCount, Math.floor(mesh.indices.length / 3));
  const bones = mesh.bones ?? [];
  const numBones = bones.length;
  const subsets = mesh.subsets ?? [];
  const numSubsets = subsets.length;
  const hasEnvelopes = numBones > 0;
  const lodOffsets = sanitizeLodOffsetsForSerialize(mesh.lodOffsets, numFaces);
  const numLodOffsets = lodOffsets.length;

  const encodedNames: Uint8Array[] = new Array(numBones);
  const nameOffsets: number[] = new Array(numBones);
  let boneNamesBufferSize = 0;
  for (let i = 0; i < numBones; i++) {
    nameOffsets[i] = boneNamesBufferSize;
    const raw = UTF8_ENCODER.encode((bones[i].name || '').replace(/\0/g, ''));
    encodedNames[i] = raw;
    boneNamesBufferSize += raw.byteLength + 1;
  }

  const facsPayload = isV5 && mesh.facs ? serializeFacsFormat1(mesh.facs) : new Uint8Array(0);
  const magic = isV5 ? 'version 5.01\n' : 'version 4.01\n';
  const headerSize = isV5 ? 32 : 24;
  const vertsBytes = numVerts * 40;
  const envBytes = hasEnvelopes ? numVerts * 8 : 0;
  const facesBytes = numFaces * 12;
  const lodsBytes = numLodOffsets * 4;
  const bonesBytes = numBones * 60;
  const subsetsBytes = numSubsets * 72;

  const totalBytes =
    magic.length +
    headerSize +
    vertsBytes +
    envBytes +
    facesBytes +
    lodsBytes +
    bonesBytes +
    boneNamesBufferSize +
    subsetsBytes +
    facsPayload.byteLength;
  const out = new Uint8Array(totalBytes);
  const dv = new DataView(out.buffer);

  for (let i = 0; i < magic.length; i++) out[i] = magic.charCodeAt(i);
  let o = magic.length;
  dv.setUint16(o, headerSize, true);
  dv.setUint16(o + 2, mesh.lodType ?? 0, true);
  dv.setUint32(o + 4, numVerts, true);
  dv.setUint32(o + 8, numFaces, true);
  dv.setUint16(o + 12, numLodOffsets, true);
  dv.setUint16(o + 14, numBones, true);
  dv.setUint32(o + 16, boneNamesBufferSize, true);
  dv.setUint16(o + 20, numSubsets, true);
  dv.setUint8(o + 22, mesh.numHighQualityLODs ?? 1);
  dv.setUint8(o + 23, 0);
  if (isV5) {
    dv.setUint32(o + 24, facsPayload.byteLength > 0 ? 1 : 0, true);
    dv.setUint32(o + 28, facsPayload.byteLength, true);
  }
  o += headerSize;

  o = writeBinaryVertices40(out, dv, o, mesh, numVerts);

  if (hasEnvelopes) {
    const env = mesh.envelopes;
    for (let i = 0; i < numVerts; i++) {
      if (env && i * 4 + 3 < env.boneIndices.length && i * 4 + 3 < env.boneWeights.length) {
        const s = i * 4;
        out[o] = env.boneIndices[s];
        out[o + 1] = env.boneIndices[s + 1];
        out[o + 2] = env.boneIndices[s + 2];
        out[o + 3] = env.boneIndices[s + 3];
        out[o + 4] = env.boneWeights[s];
        out[o + 5] = env.boneWeights[s + 1];
        out[o + 6] = env.boneWeights[s + 2];
        out[o + 7] = env.boneWeights[s + 3];
      } else {
        out[o + 4] = 255;
      }
      o += 8;
    }
  }

  const idx = mesh.indices;
  for (let i = 0; i < numFaces; i++) {
    const fSrc = i * 3;
    const a = idx[fSrc] < numVerts ? idx[fSrc] : 0;
    const b = idx[fSrc + 1] < numVerts ? idx[fSrc + 1] : 0;
    const c = idx[fSrc + 2] < numVerts ? idx[fSrc + 2] : 0;
    dv.setUint32(o, a, true);
    dv.setUint32(o + 4, b, true);
    dv.setUint32(o + 8, c, true);
    o += 12;
  }

  for (let i = 0; i < numLodOffsets; i++) {
    dv.setUint32(o, lodOffsets[i], true);
    o += 4;
  }

  for (let i = 0; i < numBones; i++) {
    const b = bones[i];
    const parentIdx = b.parentIndex < numBones && b.parentIndex !== i ? b.parentIndex : 0xffff;
    const lodParentIdx =
      b.lodParentIndex < numBones && b.lodParentIndex !== i ? b.lodParentIndex : 0xffff;
    dv.setUint32(o, nameOffsets[i], true);
    dv.setUint16(o + 4, parentIdx, true);
    dv.setUint16(o + 6, lodParentIdx, true);
    dv.setFloat32(o + 8, sanitizeFinite(b.culling, 0), true);
    for (let r = 0; r < 9; r++) {
      dv.setFloat32(o + 12 + r * 4, sanitizeFinite(b.rotation[r], r % 4 === 0 ? 1 : 0), true);
    }
    dv.setFloat32(o + 48, sanitizeFinite(b.position[0], 0), true);
    dv.setFloat32(o + 52, sanitizeFinite(b.position[1], 0), true);
    dv.setFloat32(o + 56, sanitizeFinite(b.position[2], 0), true);
    o += 60;
  }

  for (let i = 0; i < numBones; i++) {
    out.set(encodedNames[i], o);
    o += encodedNames[i].byteLength;
    out[o++] = 0;
  }

  for (let i = 0; i < numSubsets; i++) {
    const s = subsets[i];
    const validBones: number[] = [];
    for (let b = 0; b < s.boneIndices.length && validBones.length < 26; b++) {
      const bi = s.boneIndices[b];
      if (Number.isInteger(bi) && bi >= 0 && bi < numBones) validBones.push(bi);
    }
    const fBegin = s.facesBegin >= 0 && Number.isFinite(s.facesBegin) ? Math.min(numFaces, Math.floor(s.facesBegin)) : 0;
    const fLen = s.facesLength >= 0 && Number.isFinite(s.facesLength) ? Math.min(numFaces - fBegin, Math.floor(s.facesLength)) : 0;
    const vBegin = s.vertsBegin >= 0 && Number.isFinite(s.vertsBegin) ? Math.min(numVerts, Math.floor(s.vertsBegin)) : 0;
    const vLen = s.vertsLength >= 0 && Number.isFinite(s.vertsLength) ? Math.min(numVerts - vBegin, Math.floor(s.vertsLength)) : 0;
    dv.setUint32(o, fBegin, true);
    dv.setUint32(o + 4, fLen, true);
    dv.setUint32(o + 8, vBegin, true);
    dv.setUint32(o + 12, vLen, true);
    dv.setUint32(o + 16, validBones.length, true);
    for (let b = 0; b < 26; b++) {
      dv.setUint16(o + 20 + b * 2, b < validBones.length ? validBones[b] : 0xffff, true);
    }
    o += 72;
  }

  if (facsPayload.byteLength > 0) {
    out.set(facsPayload, o);
  }

  return out;
}

/**
 * Serialize a `ParsedRobloxMesh` into a canonical Roblox binary `version 4.01` `.mesh` buffer
 * (24-byte header, 40-byte vertices, optional envelopes, 12-byte faces, LOD table, 60-byte bones,
 * UTF-8 null-terminated boneNamesBuffer, and 72-byte subsets).
 */
export function serializeRobloxMeshV4(mesh: ParsedRobloxMesh): Uint8Array {
  return serializeRobloxMeshV4OrV5(mesh, false);
}

/**
 * Serialize a `ParsedRobloxMesh` into a canonical Roblox binary `version 5.01` `.mesh` buffer
 * (32-byte header + optional FACS format-1 payload for Dynamic Heads).
 */
export function serializeRobloxMeshV5(mesh: ParsedRobloxMesh): Uint8Array {
  return serializeRobloxMeshV4OrV5(mesh, true);
}

function wrapChunkV7(name: string, version: number, payload: Uint8Array): Uint8Array {
  const out = new Uint8Array(16 + payload.byteLength);
  const dv = new DataView(out.buffer);
  for (let i = 0; i < Math.min(8, name.length); i++) out[i] = name.charCodeAt(i);
  dv.setUint32(8, version, true);
  dv.setUint32(12, payload.byteLength, true);
  out.set(payload, 16);
  return out;
}

/**
 * Serialize a `ParsedRobloxMesh` into a canonical Roblox Studio 0.751 chunked `version 7.00`
 * `.mesh` buffer (`COREMESH` v1 + optional `LODS` v1, `SKINNING` v1, and `FACS` v1 chunks).
 */
export function serializeRobloxMeshV7(mesh: ParsedRobloxMesh): Uint8Array {
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const numFaces = Math.min(mesh.faceCount, Math.floor(mesh.indices.length / 3));
  const chunks: Uint8Array[] = [];

  // 1. COREMESH v1
  const corePayload = new Uint8Array(4 + numVerts * 40 + 4 + numFaces * 12);
  const coreDv = new DataView(corePayload.buffer);
  coreDv.setUint32(0, numVerts, true);
  let co = writeBinaryVertices40(corePayload, coreDv, 4, mesh, numVerts);
  coreDv.setUint32(co, numFaces, true);
  co += 4;
  const idx = mesh.indices;
  for (let i = 0; i < numFaces; i++) {
    const fSrc = i * 3;
    const a = idx[fSrc] < numVerts ? idx[fSrc] : 0;
    const b = idx[fSrc + 1] < numVerts ? idx[fSrc + 1] : 0;
    const c = idx[fSrc + 2] < numVerts ? idx[fSrc + 2] : 0;
    coreDv.setUint32(co, a, true);
    coreDv.setUint32(co + 4, b, true);
    coreDv.setUint32(co + 8, c, true);
    co += 12;
  }
  chunks.push(wrapChunkV7('COREMESH', 1, corePayload));

  // 2. LODS v1 (when LOD table or LOD metadata is present)
  if (mesh.lodOffsets || mesh.lodType !== undefined || mesh.numHighQualityLODs !== undefined) {
    const lodOffsets = sanitizeLodOffsetsForSerialize(mesh.lodOffsets, numFaces);
    const lodPayload = new Uint8Array(7 + lodOffsets.length * 4);
    const lodDv = new DataView(lodPayload.buffer);
    lodDv.setUint16(0, mesh.lodType ?? 0, true);
    lodPayload[2] = mesh.numHighQualityLODs ?? 1;
    lodDv.setUint32(3, lodOffsets.length, true);
    for (let i = 0; i < lodOffsets.length; i++) {
      lodDv.setUint32(7 + i * 4, lodOffsets[i], true);
    }
    chunks.push(wrapChunkV7('LODS', 1, lodPayload));
  }

  // 3. SKINNING v1 (when bones or envelopes or subsets are present)
  const bones = mesh.bones ?? [];
  const subsets = mesh.subsets ?? [];
  if (bones.length > 0 || mesh.envelopes || subsets.length > 0) {
    const numSkinnings = mesh.envelopes || bones.length > 0 ? numVerts : 0;
    const encodedNames: Uint8Array[] = new Array(bones.length);
    const nameOffsets: number[] = new Array(bones.length);
    let nameTableSize = 0;
    for (let i = 0; i < bones.length; i++) {
      nameOffsets[i] = nameTableSize;
      const raw = UTF8_ENCODER.encode((bones[i].name || '').replace(/\0/g, ''));
      encodedNames[i] = raw;
      nameTableSize += raw.byteLength + 1;
    }
    const skinPayload = new Uint8Array(
      4 + numSkinnings * 8 + 4 + bones.length * 60 + 4 + nameTableSize + 4 + subsets.length * 72,
    );
    const sdv = new DataView(skinPayload.buffer);
    let so = 0;
    sdv.setUint32(so, numSkinnings, true);
    so += 4;
    if (numSkinnings > 0) {
      const env = mesh.envelopes;
      for (let i = 0; i < numSkinnings; i++) {
        if (env && i * 4 + 3 < env.boneIndices.length && i * 4 + 3 < env.boneWeights.length) {
          const s = i * 4;
          skinPayload[so] = env.boneIndices[s];
          skinPayload[so + 1] = env.boneIndices[s + 1];
          skinPayload[so + 2] = env.boneIndices[s + 2];
          skinPayload[so + 3] = env.boneIndices[s + 3];
          skinPayload[so + 4] = env.boneWeights[s];
          skinPayload[so + 5] = env.boneWeights[s + 1];
          skinPayload[so + 6] = env.boneWeights[s + 2];
          skinPayload[so + 7] = env.boneWeights[s + 3];
        } else {
          skinPayload[so + 4] = 255;
        }
        so += 8;
      }
    }
    sdv.setUint32(so, bones.length, true);
    so += 4;
    for (let i = 0; i < bones.length; i++) {
      const b = bones[i];
      const parentIdx =
        b.parentIndex < bones.length && b.parentIndex !== i ? b.parentIndex : 0xffff;
      const lodParentIdx =
        b.lodParentIndex < bones.length && b.lodParentIndex !== i ? b.lodParentIndex : 0xffff;
      sdv.setUint32(so, nameOffsets[i], true);
      sdv.setUint16(so + 4, parentIdx, true);
      sdv.setUint16(so + 6, lodParentIdx, true);
      sdv.setFloat32(so + 8, sanitizeFinite(b.culling, 0), true);
      for (let r = 0; r < 9; r++) {
        sdv.setFloat32(so + 12 + r * 4, sanitizeFinite(b.rotation[r], r % 4 === 0 ? 1 : 0), true);
      }
      sdv.setFloat32(so + 48, sanitizeFinite(b.position[0], 0), true);
      sdv.setFloat32(so + 52, sanitizeFinite(b.position[1], 0), true);
      sdv.setFloat32(so + 56, sanitizeFinite(b.position[2], 0), true);
      so += 60;
    }
    sdv.setUint32(so, nameTableSize, true);
    so += 4;
    for (let i = 0; i < bones.length; i++) {
      skinPayload.set(encodedNames[i], so);
      so += encodedNames[i].byteLength;
      skinPayload[so++] = 0;
    }
    sdv.setUint32(so, subsets.length, true);
    so += 4;
    for (let i = 0; i < subsets.length; i++) {
      const s = subsets[i];
      const validBones: number[] = [];
      for (let b = 0; b < s.boneIndices.length && validBones.length < 26; b++) {
        const bi = s.boneIndices[b];
        if (Number.isInteger(bi) && bi >= 0 && bi < bones.length) validBones.push(bi);
      }
      const fBegin = s.facesBegin >= 0 && Number.isFinite(s.facesBegin) ? Math.min(numFaces, Math.floor(s.facesBegin)) : 0;
      const fLen = s.facesLength >= 0 && Number.isFinite(s.facesLength) ? Math.min(numFaces - fBegin, Math.floor(s.facesLength)) : 0;
      const vBegin = s.vertsBegin >= 0 && Number.isFinite(s.vertsBegin) ? Math.min(numVerts, Math.floor(s.vertsBegin)) : 0;
      const vLen = s.vertsLength >= 0 && Number.isFinite(s.vertsLength) ? Math.min(numVerts - vBegin, Math.floor(s.vertsLength)) : 0;
      sdv.setUint32(so, fBegin, true);
      sdv.setUint32(so + 4, fLen, true);
      sdv.setUint32(so + 8, vBegin, true);
      sdv.setUint32(so + 12, vLen, true);
      sdv.setUint32(so + 16, validBones.length, true);
      for (let b = 0; b < 26; b++) {
        sdv.setUint16(so + 20 + b * 2, b < validBones.length ? validBones[b] : 0xffff, true);
      }
      so += 72;
    }
    chunks.push(wrapChunkV7('SKINNING', 1, skinPayload));
  }

  // 4. FACS v1 (when present)
  if (mesh.facs) {
    const facsInner = serializeFacsFormat1(mesh.facs);
    const facsPayload = new Uint8Array(4 + facsInner.byteLength);
    new DataView(facsPayload.buffer).setUint32(0, facsInner.byteLength, true);
    facsPayload.set(facsInner, 4);
    chunks.push(wrapChunkV7('FACS', 1, facsPayload));
  }

  const magic = 'version 7.00\n';
  let total = magic.length;
  for (let i = 0; i < chunks.length; i++) total += chunks[i].byteLength;
  const out = new Uint8Array(total);
  for (let i = 0; i < magic.length; i++) out[i] = magic.charCodeAt(i);
  let pos = magic.length;
  for (let i = 0; i < chunks.length; i++) {
    out.set(chunks[i], pos);
    pos += chunks[i].byteLength;
  }
  return out;
}

/**
 * Losslessly deduplicate bit-identical vertices (matching position, normal, UV, and optional
 * tangent/color/envelope attributes), preserving hard edges and UV seams. Useful for shrinking
 * unindexed ASCII `version 1.00`/`1.01` triangle soups before WebGL upload.
 */
export function deduplicateMeshVertices(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  if (numVerts === 0 || (mesh.subsets && mesh.subsets.length > 0)) {
    return mesh;
  }
  const verts = mesh.vertices;
  const tangents = mesh.tangents;
  const colors = mesh.colors;
  const env = mesh.envelopes;

  const map = new Map<string, number>();
  const remap = new Uint16Array(numVerts);
  const kept: number[] = [];

  for (let i = 0; i < numVerts; i++) {
    const o = i * 8;
    let key =
      `${verts[o]}|${verts[o + 1]}|${verts[o + 2]}|` +
      `${verts[o + 3]}|${verts[o + 4]}|${verts[o + 5]}|` +
      `${verts[o + 6]}|${verts[o + 7]}`;
    if (tangents && i * 4 + 3 < tangents.length) {
      const t = i * 4;
      key += `|t:${tangents[t]},${tangents[t + 1]},${tangents[t + 2]},${tangents[t + 3]}`;
    }
    if (colors && i * 4 + 3 < colors.length) {
      const c = i * 4;
      key += `|c:${colors[c]},${colors[c + 1]},${colors[c + 2]},${colors[c + 3]}`;
    }
    if (env && i * 4 + 3 < env.boneIndices.length) {
      const e = i * 4;
      key +=
        `|e:${env.boneIndices[e]},${env.boneIndices[e + 1]},${env.boneIndices[e + 2]},${env.boneIndices[e + 3]}` +
        `:${env.boneWeights[e]},${env.boneWeights[e + 1]},${env.boneWeights[e + 2]},${env.boneWeights[e + 3]}`;
    }
    const existing = map.get(key);
    if (existing !== undefined) {
      remap[i] = existing;
    } else {
      const nextIdx = kept.length;
      map.set(key, nextIdx);
      remap[i] = nextIdx;
      kept.push(i);
    }
  }

  if (kept.length === numVerts) return mesh;

  const newVertCount = kept.length;
  const newVerts = new Float32Array(newVertCount * 8);
  const newTangents = tangents ? new Float32Array(newVertCount * 4) : undefined;
  const newColors = colors ? new Uint8Array(newVertCount * 4) : undefined;
  const newEnv = env
    ? {
        boneIndices: new Uint8Array(newVertCount * 4),
        boneWeights: new Uint8Array(newVertCount * 4),
      }
    : undefined;

  for (let i = 0; i < newVertCount; i++) {
    const srcIdx = kept[i];
    newVerts.set(verts.subarray(srcIdx * 8, srcIdx * 8 + 8), i * 8);
    if (newTangents && tangents) {
      newTangents.set(tangents.subarray(srcIdx * 4, srcIdx * 4 + 4), i * 4);
    }
    if (newColors && colors) {
      newColors.set(colors.subarray(srcIdx * 4, srcIdx * 4 + 4), i * 4);
    }
    if (newEnv && env) {
      newEnv.boneIndices.set(env.boneIndices.subarray(srcIdx * 4, srcIdx * 4 + 4), i * 4);
      newEnv.boneWeights.set(env.boneWeights.subarray(srcIdx * 4, srcIdx * 4 + 4), i * 4);
    }
  }

  const newIndices = new Uint16Array(mesh.indices.length);
  for (let i = 0; i < mesh.indices.length; i++) {
    const oldIdx = mesh.indices[i];
    newIndices[i] = oldIdx < numVerts ? remap[oldIdx] : 0;
  }

  const out: ParsedRobloxMesh = {
    ...mesh,
    vertices: newVerts,
    indices: newIndices,
    vertexCount: newVertCount,
  };
  if (newTangents) out.tangents = newTangents;
  if (newColors) out.colors = newColors;
  if (newEnv) out.envelopes = newEnv;
  return out;
}

/**
 * Strip vertices unreferenced by `mesh.indices` (e.g. after selecting a coarse LOD),
 * remapping `indices`, optional `tangents`/`colors`/`envelopes`, and recomputing tight AABB bounds.
 */
export function compactMeshVertices(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  if (numVerts === 0 || (mesh.subsets && mesh.subsets.length > 0)) {
    return mesh;
  }
  const remap = new Int32Array(numVerts);
  remap.fill(-1);
  const kept: number[] = [];
  const idx = mesh.indices;

  for (let i = 0; i < idx.length; i++) {
    const v = idx[i];
    if (v < numVerts && remap[v] === -1) {
      remap[v] = kept.length;
      kept.push(v);
    }
  }
  if (kept.length === 0 || kept.length === numVerts) return mesh;

  const newVertCount = kept.length;
  const verts = mesh.vertices;
  const newVerts = new Float32Array(newVertCount * 8);
  const newTangents = mesh.tangents ? new Float32Array(newVertCount * 4) : undefined;
  const newColors = mesh.colors ? new Uint8Array(newVertCount * 4) : undefined;
  const newEnv = mesh.envelopes
    ? {
        boneIndices: new Uint8Array(newVertCount * 4),
        boneWeights: new Uint8Array(newVertCount * 4),
      }
    : undefined;

  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let i = 0; i < newVertCount; i++) {
    const srcIdx = kept[i];
    const so = srcIdx * 8;
    const doff = i * 8;
    const px = verts[so];
    const py = verts[so + 1];
    const pz = verts[so + 2];
    newVerts.set(verts.subarray(so, so + 8), doff);
    if (px < minX) minX = px;
    if (py < minY) minY = py;
    if (pz < minZ) minZ = pz;
    if (px > maxX) maxX = px;
    if (py > maxY) maxY = py;
    if (pz > maxZ) maxZ = pz;
    if (newTangents && mesh.tangents) {
      newTangents.set(mesh.tangents.subarray(srcIdx * 4, srcIdx * 4 + 4), i * 4);
    }
    if (newColors && mesh.colors) {
      newColors.set(mesh.colors.subarray(srcIdx * 4, srcIdx * 4 + 4), i * 4);
    }
    if (newEnv && mesh.envelopes) {
      newEnv.boneIndices.set(mesh.envelopes.boneIndices.subarray(srcIdx * 4, srcIdx * 4 + 4), i * 4);
      newEnv.boneWeights.set(mesh.envelopes.boneWeights.subarray(srcIdx * 4, srcIdx * 4 + 4), i * 4);
    }
  }

  const newIndices = new Uint16Array(idx.length);
  for (let i = 0; i < idx.length; i++) {
    const oldIdx = idx[i];
    const mapped = oldIdx < numVerts ? remap[oldIdx] : 0;
    newIndices[i] = mapped >= 0 ? mapped : 0;
  }

  const sizeX = maxX - minX || 1;
  const sizeY = maxY - minY || 1;
  const sizeZ = maxZ - minZ || 1;

  const out: ParsedRobloxMesh = {
    ...mesh,
    vertices: newVerts,
    indices: newIndices,
    vertexCount: newVertCount,
    totalFaceCount: mesh.faceCount,
    activeLodIndex: 0,
    lodOffsets: undefined,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [sizeX, sizeY, sizeZ],
  };
  if (newTangents) out.tangents = newTangents;
  if (newColors) out.colors = newColors;
  if (newEnv) out.envelopes = newEnv;
  return out;
}

/**
 * Return the skinning subsets belonging to `mesh.activeLodIndex`, with `facesBegin` rebased
 * relative to the active LOD's `mesh.indices` buffer.
 */
export function getActiveLodSubsets(mesh: ParsedRobloxMesh): RobloxMeshSubset[] {
  if (!mesh.subsets || mesh.subsets.length === 0) return [];
  const lodIdx = mesh.activeLodIndex ?? 0;
  let lodStart = 0;
  let lodEnd = mesh.faceCount;
  if (mesh.lodOffsets && lodIdx + 1 < mesh.lodOffsets.length) {
    lodStart = mesh.lodOffsets[lodIdx];
    lodEnd = mesh.lodOffsets[lodIdx + 1];
  }
  const out: RobloxMeshSubset[] = [];
  for (let i = 0; i < mesh.subsets.length; i++) {
    const s = mesh.subsets[i];
    const sEnd = s.facesBegin + s.facesLength;
    if (s.facesBegin >= lodStart && sEnd <= lodEnd) {
      out.push({
        facesBegin: s.facesBegin - lodStart,
        facesLength: s.facesLength,
        vertsBegin: s.vertsBegin,
        vertsLength: s.vertsLength,
        boneIndices: s.boneIndices,
      });
    }
  }
  return out;
}

/**
 * Compute triangle count, degenerate-triangle count, total surface area, and signed volume
 * (via divergence theorem) over the active LOD of `mesh`.
 */
export function computeMeshGeometryStats(mesh: ParsedRobloxMesh): RobloxMeshGeometryStats {
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  let degenerateTriangleCount = 0;
  let surfaceArea = 0;
  let signedVolume6 = 0;

  for (let t = 0; t < triCount; t++) {
    const a = idx[t * 3];
    const b = idx[t * 3 + 1];
    const c = idx[t * 3 + 2];
    if (a >= numVerts || b >= numVerts || c >= numVerts || a === b || b === c || a === c) {
      degenerateTriangleCount++;
      continue;
    }
    const oa = a * 8;
    const ob = b * 8;
    const oc = c * 8;
    const ax = verts[oa];
    const ay = verts[oa + 1];
    const az = verts[oa + 2];
    const bx = verts[ob];
    const by = verts[ob + 1];
    const bz = verts[ob + 2];
    const cx = verts[oc];
    const cy = verts[oc + 1];
    const cz = verts[oc + 2];

    const e1x = bx - ax;
    const e1y = by - ay;
    const e1z = bz - az;
    const e2x = cx - ax;
    const e2y = cy - ay;
    const e2z = cz - az;
    const crx = e1y * e2z - e1z * e2y;
    const cry = e1z * e2x - e1x * e2z;
    const crz = e1x * e2y - e1y * e2x;
    const area2 = Math.hypot(crx, cry, crz);
    if (!Number.isFinite(area2) || area2 <= 1e-12) {
      degenerateTriangleCount++;
      continue;
    }
    surfaceArea += 0.5 * area2;

    // Signed tetrahedron volume * 6 = dot(a, cross(b, c))
    const bcx = by * cz - bz * cy;
    const bcy = bz * cx - bx * cz;
    const bcz = bx * cy - by * cx;
    const v6 = ax * bcx + ay * bcy + az * bcz;
    if (Number.isFinite(v6)) signedVolume6 += v6;
  }

  return {
    triangleCount: triCount,
    degenerateTriangleCount,
    surfaceArea,
    signedVolume: signedVolume6 / 6,
  };
}

/**
 * Return the total number of FACS pose channels (base controls + 2-pose + 3-pose correctives).
 */
export function getRobloxMeshFacsPoseCount(facs: RobloxMeshFacsData): {
  base: number;
  twoPose: number;
  threePose: number;
  total: number;
} {
  const base = facs.faceControlNames.length;
  const twoPose = Math.floor(facs.twoPoseCorrectives.length / 2);
  const threePose = Math.floor(facs.threePoseCorrectives.length / 3);
  return { base, twoPose, threePose, total: base + twoPose + threePose };
}

/**
 * Return `true` when `mesh` carries both skeleton bones and per-vertex skinning envelopes.
 */
export function isMeshSkinned(mesh: ParsedRobloxMesh): boolean {
  return Boolean(mesh.bones && mesh.bones.length > 0 && mesh.envelopes);
}

/**
 * Return `true` when `mesh` carries a parsed Dynamic Head FACS payload.
 */
export function hasRobloxMeshFacs(mesh: ParsedRobloxMesh): boolean {
  return Boolean(mesh.facs && mesh.facs.faceBoneNames.length > 0);
}

/**
 * Return `true` when `mesh` contains 2 or more LOD levels.
 */
export function hasRobloxMeshLods(mesh: ParsedRobloxMesh): boolean {
  return getRobloxMeshLodCount(mesh) > 1;
}

/**
 * Return `true` when `mesh` carries one or more skinning subsets.
 */
export function hasRobloxMeshSubsets(mesh: ParsedRobloxMesh): boolean {
  return Boolean(mesh.subsets && mesh.subsets.length > 0);
}

/**
 * Return the parent bone index for `boneIndex`, or `-1` for root bones or out-of-range indices.
 */
export function getRobloxMeshBoneParent(mesh: ParsedRobloxMesh, boneIndex: number): number {
  if (!mesh.bones || !Number.isInteger(boneIndex) || boneIndex < 0 || boneIndex >= mesh.bones.length) {
    return -1;
  }
  const p = mesh.bones[boneIndex].parentIndex;
  return p !== 0xffff && p < mesh.bones.length && p !== boneIndex ? p : -1;
}

/**
 * Return the indices of all root bones (`parentIndex === 0xffff`) in `mesh.bones`.
 */
export function getRobloxMeshRootBones(mesh: ParsedRobloxMesh): number[] {
  if (!mesh.bones || mesh.bones.length === 0) return [];
  return getRobloxMeshBoneChildren(mesh.bones, 0xffff);
}

/**
 * Return the ancestor chain of bone indices from root down to `boneIndex` (cycle-safe).
 */
export function getRobloxMeshBoneChain(mesh: ParsedRobloxMesh, boneIndex: number): number[] {
  if (!mesh.bones || !Number.isInteger(boneIndex) || boneIndex < 0 || boneIndex >= mesh.bones.length) {
    return [];
  }
  const chain: number[] = [];
  const visited = new Uint8Array(mesh.bones.length);
  let cur = boneIndex;
  while (cur >= 0 && cur < mesh.bones.length && !visited[cur]) {
    visited[cur] = 1;
    chain.push(cur);
    cur = getRobloxMeshBoneParent(mesh, cur);
  }
  chain.reverse();
  return chain;
}

/**
 * Return the hierarchy depth of `boneIndex` (`0` for root bones, `-1` if out of range).
 */
export function getRobloxMeshBoneDepth(mesh: ParsedRobloxMesh, boneIndex: number): number {
  const chain = getRobloxMeshBoneChain(mesh, boneIndex);
  return chain.length === 0 ? -1 : chain.length - 1;
}

/**
 * Return `true` when `ancestorIndex` is a strict ancestor of `descendantIndex` in `mesh.bones`.
 */
export function isRobloxMeshBoneAncestor(
  mesh: ParsedRobloxMesh,
  ancestorIndex: number,
  descendantIndex: number,
): boolean {
  if (ancestorIndex === descendantIndex) return false;
  const chain = getRobloxMeshBoneChain(mesh, descendantIndex);
  return chain.includes(ancestorIndex);
}

/**
 * Return all descendant bone indices of `boneIndex` in breadth-first order (cycle-safe).
 */
export function getRobloxMeshBoneDescendants(mesh: ParsedRobloxMesh, boneIndex: number): number[] {
  if (!mesh.bones || !Number.isInteger(boneIndex) || boneIndex < 0 || boneIndex >= mesh.bones.length) {
    return [];
  }
  const bones = mesh.bones;
  const visited = new Uint8Array(bones.length);
  visited[boneIndex] = 1;
  const queue: number[] = [boneIndex];
  const out: number[] = [];

  for (let head = 0; head < queue.length; head++) {
    const cur = queue[head];
    for (let i = 0; i < bones.length; i++) {
      if (!visited[i] && bones[i].parentIndex === cur) {
        visited[i] = 1;
        out.push(i);
        queue.push(i);
      }
    }
  }
  return out;
}

/**
 * Return the number of skinning subsets present on `mesh`.
 */
export function getRobloxMeshSubsetCount(mesh: ParsedRobloxMesh): number {
  return mesh.subsets ? mesh.subsets.length : 0;
}

/**
 * Return the number of skeleton bones in `mesh.bones` (0 when unrigged).
 */
export function getRobloxMeshBoneCount(mesh: ParsedRobloxMesh): number {
  return mesh.bones ? mesh.bones.length : 0;
}

/**
 * Return `true` when `boneIndex` is valid and has no child bones in `mesh.bones`.
 */
export function isRobloxMeshBoneLeaf(mesh: ParsedRobloxMesh, boneIndex: number): boolean {
  if (!mesh.bones || !Number.isInteger(boneIndex) || boneIndex < 0 || boneIndex >= mesh.bones.length) {
    return false;
  }
  return getRobloxMeshBoneChildren(mesh.bones, boneIndex).length === 0;
}

/**
 * Return the indices of all leaf bones (bones with no children) in `mesh.bones`.
 */
export function getRobloxMeshLeafBones(mesh: ParsedRobloxMesh): number[] {
  if (!mesh.bones || mesh.bones.length === 0) return [];
  const leaves: number[] = [];
  for (let i = 0; i < mesh.bones.length; i++) {
    if (getRobloxMeshBoneChildren(mesh.bones, i).length === 0) leaves.push(i);
  }
  return leaves;
}

/**
 * Return the maximum bone hierarchy depth in `mesh.bones` (`0` for root-only or unrigged).
 */
export function computeMeshBoneMaxDepth(mesh: ParsedRobloxMesh): number {
  if (!mesh.bones || mesh.bones.length === 0) return 0;
  const depths = computeMeshBoneDepths(mesh.bones);
  let maxDepth = 0;
  for (let i = 0; i < depths.length; i++) {
    if (depths[i] > maxDepth) maxDepth = depths[i];
  }
  return maxDepth;
}

/**
 * Return indices of sibling bones sharing the same parent as `boneIndex` (excluding `boneIndex` itself).
 */
export function getRobloxMeshBoneSiblings(mesh: ParsedRobloxMesh, boneIndex: number): number[] {
  if (!mesh.bones || !Number.isInteger(boneIndex) || boneIndex < 0 || boneIndex >= mesh.bones.length) {
    return [];
  }
  const parent = getRobloxMeshBoneParent(mesh, boneIndex);
  const children = getRobloxMeshBoneChildren(mesh.bones, parent);
  return children.filter((idx) => idx !== boneIndex);
}

/**
 * Return the total face count across all LODs of `mesh` (falls back to `mesh.faceCount`).
 */
export function getRobloxMeshTotalFaceCount(mesh: ParsedRobloxMesh): number {
  return mesh.totalFaceCount !== undefined ? mesh.totalFaceCount : mesh.faceCount;
}

/**
 * Compute the face-count ratio `lodFaces / lod0Faces` for `lodIndex` (returns `0` when invalid).
 */
export function computeMeshLodFaceRatio(mesh: ParsedRobloxMesh, lodIndex: number): number {
  const base = getRobloxMeshLodFaceCount(mesh, 0);
  if (base <= 0) return 0;
  return getRobloxMeshLodFaceCount(mesh, lodIndex) / base;
}

/**
 * Return an array of skeleton bone names in bone-table order (empty when unrigged).
 */
export function getRobloxMeshBoneNames(mesh: ParsedRobloxMesh): string[] {
  if (!mesh.bones || mesh.bones.length === 0) return [];
  const names = new Array<string>(mesh.bones.length);
  for (let i = 0; i < mesh.bones.length; i++) names[i] = mesh.bones[i].name;
  return names;
}

/**
 * Count how many vertices have a non-zero skinning weight for each bone in `mesh.bones`
 * (subset-aware via `resolveVertexBoneIndices`).
 */
export function computeMeshBoneInfluenceCounts(mesh: ParsedRobloxMesh): Uint32Array {
  const boneCount = mesh.bones ? mesh.bones.length : 0;
  const counts = new Uint32Array(boneCount);
  if (boneCount === 0 || !mesh.envelopes) return counts;
  const weights = mesh.envelopes.boneWeights;
  const vCount = Math.min(mesh.vertexCount, Math.floor(weights.length / 4));
  for (let i = 0; i < vCount; i++) {
    const idxs = resolveVertexBoneIndices(mesh, i);
    const wo = i * 4;
    for (let k = 0; k < 4; k++) {
      if (weights[wo + k] > 0 && idxs[k] < boneCount) {
        counts[idxs[k]]++;
      }
    }
  }
  return counts;
}

/**
 * Return `true` when `mesh` carries a complete per-vertex RGBA color buffer.
 */
export function hasMeshVertexColors(mesh: ParsedRobloxMesh): boolean {
  return Boolean(mesh.colors && mesh.colors.length >= mesh.vertexCount * 4 && mesh.vertexCount > 0);
}

/**
 * Return `true` when `mesh` carries a complete per-vertex tangent buffer.
 */
export function hasMeshTangents(mesh: ParsedRobloxMesh): boolean {
  return Boolean(
    mesh.tangents && mesh.tangents.length >= mesh.vertexCount * 4 && mesh.vertexCount > 0,
  );
}

/**
 * Pack mesh-space bone positions into a flat `Float32Array` of length `bones.length * 3`.
 */
export function computeMeshBonePositions(bones: RobloxMeshBone[]): Float32Array {
  const out = new Float32Array(bones.length * 3);
  for (let i = 0; i < bones.length; i++) {
    const p = bones[i].position;
    out[i * 3] = sanitizeFinite(p[0], 0);
    out[i * 3 + 1] = sanitizeFinite(p[1], 0);
    out[i * 3 + 2] = sanitizeFinite(p[2], 0);
  }
  return out;
}

/**
 * Find the nearest vertex index and Euclidean distance to `point` in mesh space.
 */
export function findNearestMeshVertex(
  mesh: ParsedRobloxMesh,
  point: [number, number, number],
): { index: number; distance: number; position: [number, number, number] } | null {
  const count = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  if (count <= 0) return null;
  const [px, py, pz] = point;
  if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) return null;

  const v = mesh.vertices;
  let bestIdx = -1;
  let bestDistSq = Infinity;
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    const dx = v[o] - px;
    const dy = v[o + 1] - py;
    const dz = v[o + 2] - pz;
    const d2 = dx * dx + dy * dy + dz * dz;
    if (d2 < bestDistSq) {
      bestDistSq = d2;
      bestIdx = i;
    }
  }
  if (bestIdx < 0) return null;
  const bo = bestIdx * 8;
  return {
    index: bestIdx,
    distance: Math.sqrt(bestDistSq),
    position: [v[bo], v[bo + 1], v[bo + 2]],
  };
}

/**
 * Compute the unsigned area of triangle `faceIndex` over `mesh.indices`.
 */
export function computeMeshTriangleArea(mesh: ParsedRobloxMesh, faceIndex: number): number {
  const triCount = Math.floor(mesh.indices.length / 3);
  if (!Number.isInteger(faceIndex) || faceIndex < 0 || faceIndex >= triCount) return 0;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const i0 = mesh.indices[faceIndex * 3];
  const i1 = mesh.indices[faceIndex * 3 + 1];
  const i2 = mesh.indices[faceIndex * 3 + 2];
  if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) return 0;
  const v = mesh.vertices;
  const o0 = i0 * 8, o1 = i1 * 8, o2 = i2 * 8;
  const e1x = v[o1] - v[o0], e1y = v[o1 + 1] - v[o0 + 1], e1z = v[o1 + 2] - v[o0 + 2];
  const e2x = v[o2] - v[o0], e2y = v[o2 + 1] - v[o0 + 1], e2z = v[o2 + 2] - v[o0 + 2];
  const area2 = Math.hypot(
    e1y * e2z - e1z * e2y,
    e1z * e2x - e1x * e2z,
    e1x * e2y - e1y * e2x,
  );
  return Number.isFinite(area2) ? 0.5 * area2 : 0;
}

/**
 * Compute the unit area-weighted average face normal across the active LOD of `mesh`.
 */
export function computeMeshAverageNormal(mesh: ParsedRobloxMesh): [number, number, number] {
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  let nx = 0, ny = 0, nz = 0;

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    const o0 = i0 * 8, o1 = i1 * 8, o2 = i2 * 8;
    const e1x = verts[o1] - verts[o0], e1y = verts[o1 + 1] - verts[o0 + 1], e1z = verts[o1 + 2] - verts[o0 + 2];
    const e2x = verts[o2] - verts[o0], e2y = verts[o2 + 1] - verts[o0 + 1], e2z = verts[o2 + 2] - verts[o0 + 2];
    const fx = e1y * e2z - e1z * e2y;
    const fy = e1z * e2x - e1x * e2z;
    const fz = e1x * e2y - e1y * e2x;
    if (Number.isFinite(fx) && Number.isFinite(fy) && Number.isFinite(fz)) {
      nx += fx;
      ny += fy;
      nz += fz;
    }
  }
  return tryNormalizeNormal(nx, ny, nz) ?? [0, 1, 0];
}

/**
 * Serialize a `ParsedRobloxMesh` into a canonical Roblox ASCII `version 1.00` or `1.01` `.mesh`
 * string (`version 1.00` scales positions by 2x to match Roblox's legacy authoring convention).
 */
export function serializeRobloxMeshV1(
  mesh: ParsedRobloxMesh,
  version: '1.00' | '1.01' = '1.01',
): string {
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const numFaces = Math.min(mesh.faceCount, Math.floor(mesh.indices.length / 3));
  const posScale = version === '1.00' ? 2.0 : 1.0;
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const parts: string[] = [`version ${version}\n${numFaces}\n`];

  for (let f = 0; f < numFaces; f++) {
    for (let k = 0; k < 3; k++) {
      const vi = idx[f * 3 + k] < numVerts ? idx[f * 3 + k] : 0;
      const o = vi * 8;
      const px = sanitizeFinite(verts[o], 0) * posScale;
      const py = sanitizeFinite(verts[o + 1], 0) * posScale;
      const pz = sanitizeFinite(verts[o + 2], 0) * posScale;
      const nx = sanitizeFinite(verts[o + 3], 0);
      const ny = sanitizeFinite(verts[o + 4], 1);
      const nz = sanitizeFinite(verts[o + 5], 0);
      const u = sanitizeFinite(verts[o + 6], 0);
      const v = 1.0 - sanitizeFinite(verts[o + 7], 0);
      parts.push(`[${px},${py},${pz}][${nx},${ny},${nz}][${u},${v},0]`);
    }
  }
  return parts.join('');
}

/**
 * Export a `ParsedRobloxMesh` as a Wavefront `.obj` string (1-based `v`/`vn`/`vt`/`f i/i/i`).
 */
export function exportMeshToObj(mesh: ParsedRobloxMesh, objectName = 'RobloxMesh'): string {
  const safeName = objectName.replace(/[\x00-\x1f\x7f]+/g, ' ').trim() || 'RobloxMesh';
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const numFaces = Math.min(mesh.faceCount, Math.floor(mesh.indices.length / 3));
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const lines: string[] = [`# Roblox Mesh ${mesh.version}`, `o ${safeName}`];
  if (numVerts === 0 || numFaces === 0) {
    lines.push('');
    return lines.join('\n');
  }

  for (let i = 0; i < numVerts; i++) {
    const o = i * 8;
    lines.push(
      `v ${sanitizeFinite(verts[o], 0)} ${sanitizeFinite(verts[o + 1], 0)} ${sanitizeFinite(verts[o + 2], 0)}`,
    );
  }
  for (let i = 0; i < numVerts; i++) {
    const o = i * 8;
    lines.push(
      `vt ${sanitizeFinite(verts[o + 6], 0)} ${1.0 - sanitizeFinite(verts[o + 7], 0)}`,
    );
  }
  for (let i = 0; i < numVerts; i++) {
    const o = i * 8;
    lines.push(
      `vn ${sanitizeFinite(verts[o + 3], 0)} ${sanitizeFinite(verts[o + 4], 1)} ${sanitizeFinite(verts[o + 5], 0)}`,
    );
  }
  for (let f = 0; f < numFaces; f++) {
    const a = (idx[f * 3] < numVerts ? idx[f * 3] : 0) + 1;
    const b = (idx[f * 3 + 1] < numVerts ? idx[f * 3 + 1] : 0) + 1;
    const c = (idx[f * 3 + 2] < numVerts ? idx[f * 3 + 2] : 0) + 1;
    lines.push(`f ${a}/${a}/${a} ${b}/${b}/${b} ${c}/${c}/${c}`);
  }
  lines.push('');
  return lines.join('\n');
}

export interface RobloxMeshIntegrityReport {
  valid: boolean;
  errors: string[];
}

/**
 * Deep-clone a `ParsedRobloxMesh` so callers can mutate buffers without poisoning caches.
 */
export function cloneParsedRobloxMesh(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const out: ParsedRobloxMesh = {
    version: mesh.version,
    vertices: new Float32Array(mesh.vertices),
    indices: new Uint16Array(mesh.indices),
    vertexCount: mesh.vertexCount,
    faceCount: mesh.faceCount,
    min: [mesh.min[0], mesh.min[1], mesh.min[2]],
    max: [mesh.max[0], mesh.max[1], mesh.max[2]],
    size: [mesh.size[0], mesh.size[1], mesh.size[2]],
  };
  if (mesh.tangents) out.tangents = new Float32Array(mesh.tangents);
  if (mesh.colors) out.colors = new Uint8Array(mesh.colors);
  if (mesh.lodOffsets) out.lodOffsets = new Uint32Array(mesh.lodOffsets);
  if (mesh.activeLodIndex !== undefined) out.activeLodIndex = mesh.activeLodIndex;
  if (mesh.lodType !== undefined) out.lodType = mesh.lodType;
  if (mesh.numHighQualityLODs !== undefined) out.numHighQualityLODs = mesh.numHighQualityLODs;
  if (mesh.totalFaceCount !== undefined) out.totalFaceCount = mesh.totalFaceCount;
  if (mesh.envelopes) {
    out.envelopes = {
      boneIndices: new Uint8Array(mesh.envelopes.boneIndices),
      boneWeights: new Uint8Array(mesh.envelopes.boneWeights),
    };
  }
  if (mesh.bones) {
    out.bones = mesh.bones.map((b) => ({
      ...b,
      rotation: [...b.rotation] as RobloxMeshBone['rotation'],
      position: [...b.position] as RobloxMeshBone['position'],
    }));
  }
  if (mesh.subsets) {
    out.subsets = mesh.subsets.map((s) => ({
      ...s,
      boneIndices: new Uint16Array(s.boneIndices),
    }));
  }
  if (mesh.facs) {
    const qt = mesh.facs.quantizedTransforms;
    out.facs = {
      format: mesh.facs.format,
      byteLength: mesh.facs.byteLength,
      faceBoneNames: [...mesh.facs.faceBoneNames],
      faceControlNames: [...mesh.facs.faceControlNames],
      quantizedTransforms: qt
        ? {
            px: { ...qt.px, values: new Float32Array(qt.px.values) },
            py: { ...qt.py, values: new Float32Array(qt.py.values) },
            pz: { ...qt.pz, values: new Float32Array(qt.pz.values) },
            rx: { ...qt.rx, values: new Float32Array(qt.rx.values) },
            ry: { ...qt.ry, values: new Float32Array(qt.ry.values) },
            rz: { ...qt.rz, values: new Float32Array(qt.rz.values) },
          }
        : null,
      twoPoseCorrectives: new Uint16Array(mesh.facs.twoPoseCorrectives),
      threePoseCorrectives: new Uint16Array(mesh.facs.threePoseCorrectives),
    };
  }
  return out;
}

/**
 * Validate structural, numerical, LOD, skeleton, subset, and envelope integrity of a parsed mesh.
 */
export function validateRobloxMeshIntegrity(mesh: ParsedRobloxMesh): RobloxMeshIntegrityReport {
  const errors: string[] = [];
  if (mesh.vertexCount < 0 || mesh.vertices.length < mesh.vertexCount * 8) {
    errors.push('vertices buffer shorter than vertexCount * 8');
  }
  if (mesh.faceCount < 0 || mesh.indices.length < mesh.faceCount * 3) {
    errors.push('indices buffer shorter than faceCount * 3');
  }

  for (let i = 0; i < mesh.vertexCount; i++) {
    const o = i * 8;
    if (o + 7 >= mesh.vertices.length) break;
    for (let k = 0; k < 8; k++) {
      if (!Number.isFinite(mesh.vertices[o + k])) {
        errors.push(`non-finite vertex float at vertex ${i} component ${k}`);
        break;
      }
    }
    const nLen = Math.hypot(mesh.vertices[o + 3], mesh.vertices[o + 4], mesh.vertices[o + 5]);
    if (Math.abs(nLen - 1) > 1e-2) {
      errors.push(`non-unit normal at vertex ${i} (len=${nLen.toFixed(4)})`);
    }
  }

  const maxIdx = mesh.faceCount * 3;
  for (let i = 0; i < maxIdx && i < mesh.indices.length; i++) {
    if (mesh.indices[i] >= mesh.vertexCount) {
      errors.push(`index ${mesh.indices[i]} out of range at slot ${i} (vertexCount=${mesh.vertexCount})`);
      break;
    }
  }

  if (mesh.tangents) {
    if (mesh.tangents.length < mesh.vertexCount * 4) {
      errors.push('tangents buffer shorter than vertexCount * 4');
    } else {
      for (let i = 0; i < mesh.vertexCount; i++) {
        const o = i * 4;
        const tLen = Math.hypot(mesh.tangents[o], mesh.tangents[o + 1], mesh.tangents[o + 2]);
        const s = mesh.tangents[o + 3];
        if (!Number.isFinite(tLen) || Math.abs(tLen - 1) > 0.05 || (s !== 1 && s !== -1)) {
          errors.push(`invalid tangent at vertex ${i}`);
          break;
        }
      }
    }
  }

  if (mesh.colors && mesh.colors.length < mesh.vertexCount * 4) {
    errors.push('colors buffer shorter than vertexCount * 4');
  }

  if (mesh.lodOffsets) {
    for (let i = 1; i < mesh.lodOffsets.length; i++) {
      if (mesh.lodOffsets[i] < mesh.lodOffsets[i - 1]) {
        errors.push(`non-monotonic lodOffsets at index ${i}`);
        break;
      }
    }
  }

  if (mesh.bones) {
    const n = mesh.bones.length;
    for (let i = 0; i < n; i++) {
      const b = mesh.bones[i];
      if (b.parentIndex !== 0xffff && (b.parentIndex >= n || b.parentIndex === i)) {
        errors.push(`invalid parentIndex ${b.parentIndex} on bone ${i}`);
      }
      if (b.lodParentIndex !== 0xffff && (b.lodParentIndex >= n || b.lodParentIndex === i)) {
        errors.push(`invalid lodParentIndex ${b.lodParentIndex} on bone ${i}`);
      }
    }
    // Check for parent cycles
    for (let i = 0; i < n; i++) {
      let cur = i;
      let steps = 0;
      while (cur < n && mesh.bones[cur].parentIndex !== 0xffff) {
        cur = mesh.bones[cur].parentIndex;
        if (++steps > n) {
          errors.push(`parent cycle detected involving bone ${i}`);
          break;
        }
      }
      if (steps > n) break;
    }
  }

  if (mesh.subsets) {
    const maxFaces = mesh.totalFaceCount ?? mesh.faceCount;
    const boneCount = mesh.bones ? mesh.bones.length : 0;
    for (let i = 0; i < mesh.subsets.length; i++) {
      const s = mesh.subsets[i];
      if (s.facesBegin + s.facesLength > maxFaces) {
        errors.push(`subset ${i} face range exceeds totalFaceCount`);
      }
      if (s.vertsBegin + s.vertsLength > mesh.vertexCount) {
        errors.push(`subset ${i} vertex range exceeds vertexCount`);
      }
      if (boneCount > 0) {
        for (let b = 0; b < s.boneIndices.length; b++) {
          if (s.boneIndices[b] >= boneCount) {
            errors.push(`subset ${i} references out-of-range bone ${s.boneIndices[b]}`);
            break;
          }
        }
      }
    }
  }

  if (mesh.envelopes) {
    if (
      mesh.envelopes.boneIndices.length < mesh.vertexCount * 4 ||
      mesh.envelopes.boneWeights.length < mesh.vertexCount * 4
    ) {
      errors.push('envelopes buffer shorter than vertexCount * 4');
    }
  }

  return { valid: errors.length === 0, errors };
}

/**
 * Return a copy of `mesh` with reversed triangle winding, negated vertex normals,
 * and flipped tangent handedness signs.
 */
export function flipMeshWinding(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const idx = out.indices;
  for (let i = 0; i + 2 < idx.length; i += 3) {
    const tmp = idx[i + 1];
    idx[i + 1] = idx[i + 2];
    idx[i + 2] = tmp;
  }
  const verts = out.vertices;
  for (let i = 0; i < out.vertexCount && i * 8 + 5 < verts.length; i++) {
    const o = i * 8;
    verts[o + 3] = -verts[o + 3];
    verts[o + 4] = -verts[o + 4];
    verts[o + 5] = -verts[o + 5];
  }
  if (out.tangents) {
    for (let i = 0; i < out.vertexCount && i * 4 + 3 < out.tangents.length; i++) {
      out.tangents[i * 4 + 3] = -out.tangents[i * 4 + 3];
    }
  }
  return out;
}

/**
 * Return a copy of `mesh` with area-weighted smooth vertex normals recomputed from `mesh.indices`.
 */
export function recomputeSmoothNormals(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const numVerts = Math.min(out.vertexCount, Math.floor(out.vertices.length / 8));
  const mask = new Uint8Array(numVerts);
  mask.fill(1);
  recomputeDegenerateNormals(out.vertices, out.indices, mask);
  return out;
}

/**
 * Unshare triangle vertices and assign each triangle its exact geometric unit face normal
 * for flat-shaded rendering. Returns `null` if expanding would exceed `MAX_WEBGL1_VERTICES`.
 */
export function recomputeFlatNormals(mesh: ParsedRobloxMesh): ParsedRobloxMesh | null {
  const triCount = Math.min(mesh.faceCount, Math.floor(mesh.indices.length / 3));
  const newVertCount = triCount * 3;
  if (newVertCount === 0 || newVertCount > MAX_WEBGL1_VERTICES) return null;

  const srcV = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(srcV.length / 8));

  const newVerts = new Float32Array(newVertCount * 8);
  const newIndices = new Uint16Array(newVertCount);
  const newTangents = mesh.tangents ? new Float32Array(newVertCount * 4) : undefined;
  const newColors = mesh.colors ? new Uint8Array(newVertCount * 4) : undefined;
  const newEnv = mesh.envelopes
    ? {
        boneIndices: new Uint8Array(newVertCount * 4),
        boneWeights: new Uint8Array(newVertCount * 4),
      }
    : undefined;

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3] < numVerts ? idx[t * 3] : 0;
    const i1 = idx[t * 3 + 1] < numVerts ? idx[t * 3 + 1] : 0;
    const i2 = idx[t * 3 + 2] < numVerts ? idx[t * 3 + 2] : 0;
    const o0 = i0 * 8;
    const o1 = i1 * 8;
    const o2 = i2 * 8;

    const e1x = srcV[o1] - srcV[o0];
    const e1y = srcV[o1 + 1] - srcV[o0 + 1];
    const e1z = srcV[o1 + 2] - srcV[o0 + 2];
    const e2x = srcV[o2] - srcV[o0];
    const e2y = srcV[o2 + 1] - srcV[o0 + 1];
    const e2z = srcV[o2 + 2] - srcV[o0 + 2];
    const fn =
      tryNormalizeNormal(
        e1y * e2z - e1z * e2y,
        e1z * e2x - e1x * e2z,
        e1x * e2y - e1y * e2x,
      ) ?? [0, 1, 0];

    const tri = [i0, i1, i2];
    for (let k = 0; k < 3; k++) {
      const si = tri[k];
      const di = t * 3 + k;
      const so = si * 8;
      const doff = di * 8;
      newVerts[doff] = srcV[so];
      newVerts[doff + 1] = srcV[so + 1];
      newVerts[doff + 2] = srcV[so + 2];
      newVerts[doff + 3] = fn[0];
      newVerts[doff + 4] = fn[1];
      newVerts[doff + 5] = fn[2];
      newVerts[doff + 6] = srcV[so + 6];
      newVerts[doff + 7] = srcV[so + 7];
      newIndices[di] = di;
      if (newTangents && mesh.tangents && si * 4 + 3 < mesh.tangents.length) {
        newTangents.set(mesh.tangents.subarray(si * 4, si * 4 + 4), di * 4);
      }
      if (newColors && mesh.colors && si * 4 + 3 < mesh.colors.length) {
        newColors.set(mesh.colors.subarray(si * 4, si * 4 + 4), di * 4);
      }
      if (newEnv && mesh.envelopes && si * 4 + 3 < mesh.envelopes.boneIndices.length) {
        newEnv.boneIndices.set(mesh.envelopes.boneIndices.subarray(si * 4, si * 4 + 4), di * 4);
        newEnv.boneWeights.set(mesh.envelopes.boneWeights.subarray(si * 4, si * 4 + 4), di * 4);
      }
    }
  }

  const out: ParsedRobloxMesh = {
    version: mesh.version,
    vertices: newVerts,
    indices: newIndices,
    vertexCount: newVertCount,
    faceCount: triCount,
    totalFaceCount: triCount,
    activeLodIndex: 0,
    min: [mesh.min[0], mesh.min[1], mesh.min[2]],
    max: [mesh.max[0], mesh.max[1], mesh.max[2]],
    size: [mesh.size[0], mesh.size[1], mesh.size[2]],
  };
  if (newTangents) out.tangents = newTangents;
  if (newColors) out.colors = newColors;
  if (newEnv) out.envelopes = newEnv;
  if (mesh.bones) out.bones = cloneParsedRobloxMesh(mesh).bones;
  return out;
}

/**
 * Return a copy of `mesh` with UV coordinates optionally mirrored (`u -> 1 - u`, `v -> 1 - v`).
 */
export function flipMeshUvs(
  mesh: ParsedRobloxMesh,
  flipU = false,
  flipV = true,
): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const verts = out.vertices;
  const count = Math.min(out.vertexCount, Math.floor(verts.length / 8));
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    if (flipU) verts[o + 6] = 1.0 - verts[o + 6];
    if (flipV) verts[o + 7] = 1.0 - verts[o + 7];
  }
  return out;
}

/**
 * Return a copy of `mesh` with all UV coordinates clamped into `[0, 1]`.
 */
export function clampMeshUvsToUnitSquare(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const verts = out.vertices;
  const count = Math.min(out.vertexCount, Math.floor(verts.length / 8));
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    const u = verts[o + 6];
    const v = verts[o + 7];
    if (!Number.isFinite(u)) verts[o + 6] = 0;
    else if (u < 0) verts[o + 6] = 0;
    else if (u > 1) verts[o + 6] = 1;
    if (!Number.isFinite(v)) verts[o + 7] = 0;
    else if (v < 0) verts[o + 7] = 0;
    else if (v > 1) verts[o + 7] = 1;
  }
  return out;
}

/**
 * Return a copy of `mesh` with all UV coordinates wrapped into `[0, 1)` via modulo 1.
 */
export function wrapMeshUvs(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const verts = out.vertices;
  const count = Math.min(out.vertexCount, Math.floor(verts.length / 8));
  const wrap01 = (val: number): number => {
    if (!Number.isFinite(val)) return 0;
    const r = val - Math.floor(val);
    if (r >= 1) return 0;
    if (r < 0) return r + 1;
    return r;
  };
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    verts[o + 6] = wrap01(verts[o + 6]);
    verts[o + 7] = wrap01(verts[o + 7]);
  }
  return out;
}

/**
 * Return a copy of `mesh` with UV coordinates scaled and offset (`u' = u * scaleU + offsetU`,
 * `v' = v * scaleV + offsetV`).
 */
export function transformMeshUvs(
  mesh: ParsedRobloxMesh,
  scaleU: number,
  scaleV = scaleU,
  offsetU = 0,
  offsetV = 0,
): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const su = Number.isFinite(scaleU) ? scaleU : 1;
  const sv = Number.isFinite(scaleV) ? scaleV : 1;
  const ou = Number.isFinite(offsetU) ? offsetU : 0;
  const ov = Number.isFinite(offsetV) ? offsetV : 0;
  const verts = out.vertices;
  const count = Math.min(out.vertexCount, Math.floor(verts.length / 8));
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    verts[o + 6] = sanitizeFinite(verts[o + 6] * su + ou, 0);
    verts[o + 7] = sanitizeFinite(verts[o + 7] * sv + ov, 0);
  }
  return out;
}

/**
 * Compute the centroid `[x, y, z]` of triangle `faceIndex` over `mesh.indices`.
 */
export function computeMeshTriangleCentroid(
  mesh: ParsedRobloxMesh,
  faceIndex: number,
): [number, number, number] | null {
  const triCount = Math.floor(mesh.indices.length / 3);
  if (!Number.isInteger(faceIndex) || faceIndex < 0 || faceIndex >= triCount) return null;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const i0 = mesh.indices[faceIndex * 3];
  const i1 = mesh.indices[faceIndex * 3 + 1];
  const i2 = mesh.indices[faceIndex * 3 + 2];
  if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) return null;
  const v = mesh.vertices;
  const o0 = i0 * 8, o1 = i1 * 8, o2 = i2 * 8;
  return [
    (v[o0] + v[o1] + v[o2]) / 3,
    (v[o0 + 1] + v[o1 + 1] + v[o2 + 1]) / 3,
    (v[o0 + 2] + v[o1 + 2] + v[o2 + 2]) / 3,
  ];
}

/**
 * Pack triangle centroids `[cx, cy, cz, ...]` into a flat `Float32Array` of length `triCount * 3`.
 */
export function computeMeshFaceCentroids(mesh: ParsedRobloxMesh): Float32Array {
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  const out = new Float32Array(triCount * 3);
  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    const o0 = i0 * 8, o1 = i1 * 8, o2 = i2 * 8;
    out[t * 3] = (verts[o0] + verts[o1] + verts[o2]) / 3;
    out[t * 3 + 1] = (verts[o0 + 1] + verts[o1 + 1] + verts[o2 + 1]) / 3;
    out[t * 3 + 2] = (verts[o0 + 2] + verts[o1 + 2] + verts[o2 + 2]) / 3;
  }
  return out;
}

/**
 * Return a copy of `mesh.lodOffsets` or a canonical `[0, faceCount]` table when absent.
 */
export function getRobloxMeshLodOffsets(mesh: ParsedRobloxMesh): Uint32Array {
  if (mesh.lodOffsets && mesh.lodOffsets.length >= 2) {
    return new Uint32Array(mesh.lodOffsets);
  }
  return new Uint32Array([0, mesh.faceCount]);
}

/**
 * Compute the maximum triangle edge length across the active LOD of `mesh`.
 */
export function computeMeshMaxEdgeLength(mesh: ParsedRobloxMesh): number {
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  let maxLenSq = 0;

  const checkEdge = (a: number, b: number): void => {
    const oa = a * 8;
    const ob = b * 8;
    const dx = verts[ob] - verts[oa];
    const dy = verts[ob + 1] - verts[oa + 1];
    const dz = verts[ob + 2] - verts[oa + 2];
    const d2 = dx * dx + dy * dy + dz * dz;
    if (Number.isFinite(d2) && d2 > maxLenSq) maxLenSq = d2;
  };

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    checkEdge(i0, i1);
    checkEdge(i1, i2);
    checkEdge(i2, i0);
  }
  return Math.sqrt(maxLenSq);
}

/**
 * Compute the minimum non-zero triangle edge length across the active LOD of `mesh`.
 */
export function computeMeshMinEdgeLength(mesh: ParsedRobloxMesh): number {
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  let minLenSq = Infinity;

  const checkEdge = (a: number, b: number): void => {
    const oa = a * 8;
    const ob = b * 8;
    const dx = verts[ob] - verts[oa];
    const dy = verts[ob + 1] - verts[oa + 1];
    const dz = verts[ob + 2] - verts[oa + 2];
    const d2 = dx * dx + dy * dy + dz * dz;
    if (Number.isFinite(d2) && d2 > 0 && d2 < minLenSq) minLenSq = d2;
  };

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    checkEdge(i0, i1);
    checkEdge(i1, i2);
    checkEdge(i2, i0);
  }
  return Number.isFinite(minLenSq) ? Math.sqrt(minLenSq) : 0;
}

/**
 * Compute the arithmetic mean edge length across the active LOD of `mesh`.
 */
export function computeMeshMeanEdgeLength(mesh: ParsedRobloxMesh): number {
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  let sum = 0;
  let count = 0;

  const addEdge = (a: number, b: number): void => {
    const oa = a * 8;
    const ob = b * 8;
    const len = Math.hypot(
      verts[ob] - verts[oa],
      verts[ob + 1] - verts[oa + 1],
      verts[ob + 2] - verts[oa + 2],
    );
    if (Number.isFinite(len) && len > 0) {
      sum += len;
      count++;
    }
  };

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    addEdge(i0, i1);
    addEdge(i1, i2);
    addEdge(i2, i0);
  }
  return count > 0 ? sum / count : 0;
}

/**
 * Compute undirected vertex valence (number of unique incident edges) for each vertex
 * in the active LOD of `mesh`.
 */
export function computeMeshVertexDegree(mesh: ParsedRobloxMesh): Uint16Array {
  const numVerts = Math.max(0, mesh.vertexCount);
  const degrees = new Uint16Array(numVerts);
  const idx = mesh.indices;
  const triCount = Math.floor(idx.length / 3);
  if (numVerts === 0 || triCount === 0) return degrees;

  const seen = new Set<number>();
  const addEdge = (u: number, v: number): void => {
    const a = u < v ? u : v;
    const b = u < v ? v : u;
    const key = a * 65536 + b;
    if (seen.has(key)) return;
    seen.add(key);
    if (degrees[a] < 65535) degrees[a]++;
    if (degrees[b] < 65535) degrees[b]++;
  };

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    if (i0 !== i1) addEdge(i0, i1);
    if (i1 !== i2) addEdge(i1, i2);
    if (i2 !== i0) addEdge(i2, i0);
  }
  return degrees;
}

/**
 * Count connected vertex components referenced by active-LOD triangles via union-find.
 */
export function computeMeshConnectedComponents(mesh: ParsedRobloxMesh): number {
  const numVerts = Math.max(0, mesh.vertexCount);
  const idx = mesh.indices;
  const triCount = Math.floor(idx.length / 3);
  if (numVerts === 0 || triCount === 0) return 0;

  const parent = new Int32Array(numVerts);
  const used = new Uint8Array(numVerts);
  for (let i = 0; i < numVerts; i++) parent[i] = i;

  const find = (x: number): number => {
    let r = x;
    while (parent[r] !== r) r = parent[r];
    let cur = x;
    while (parent[cur] !== r) {
      const next = parent[cur];
      parent[cur] = r;
      cur = next;
    }
    return r;
  };
  const union = (a: number, b: number): void => {
    const ra = find(a);
    const rb = find(b);
    if (ra !== rb) parent[rb] = ra;
  };

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    used[i0] = 1;
    used[i1] = 1;
    used[i2] = 1;
    union(i0, i1);
    union(i1, i2);
  }

  let components = 0;
  for (let i = 0; i < numVerts; i++) {
    if (used[i] && parent[i] === i) components++;
  }
  return components;
}

/**
 * Compute the Euler characteristic (`V_used - E + F`) over the active LOD of `mesh`.
 * Closed genus-0 shells (sphere, box, tetrahedron) satisfy `V - E + F = 2`.
 */
export function computeMeshEulerCharacteristic(mesh: ParsedRobloxMesh): number {
  const numVerts = Math.max(0, mesh.vertexCount);
  const idx = mesh.indices;
  const triCount = Math.floor(idx.length / 3);
  if (numVerts === 0 || triCount === 0) return 0;

  const used = new Uint8Array(numVerts);
  const seenEdges = new Set<number>();
  let usedVerts = 0;
  let validFaces = 0;

  const addEdge = (u: number, v: number): void => {
    const a = u < v ? u : v;
    const b = u < v ? v : u;
    seenEdges.add(a * 65536 + b);
  };

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    if (i0 === i1 || i1 === i2 || i0 === i2) continue;
    if (!used[i0]) { used[i0] = 1; usedVerts++; }
    if (!used[i1]) { used[i1] = 1; usedVerts++; }
    if (!used[i2]) { used[i2] = 1; usedVerts++; }
    addEdge(i0, i1);
    addEdge(i1, i2);
    addEdge(i2, i0);
    validFaces++;
  }

  return usedVerts - seenEdges.size + validFaces;
}

/**
 * Compute the topological genus `g = (2 * components - chi) / 2` for a watertight orientable
 * mesh, or `null` if the mesh is open or non-manifold.
 */
export function computeMeshGenus(mesh: ParsedRobloxMesh): number | null {
  const topo = computeMeshTopologyStats(mesh);
  if (!topo.isWatertight) return null;
  const components = computeMeshConnectedComponents(mesh);
  const chi = computeMeshEulerCharacteristic(mesh);
  return (2 * components - chi) / 2;
}

/**
 * Return `true` when every undirected edge in the active LOD has exactly 2 incident faces.
 */
export function isMeshWatertight(mesh: ParsedRobloxMesh): boolean {
  return computeMeshTopologyStats(mesh).isWatertight;
}

/**
 * Return `true` when no undirected edge in the active LOD has more than 2 incident faces.
 */
export function isMeshManifold(mesh: ParsedRobloxMesh): boolean {
  const topo = computeMeshTopologyStats(mesh);
  return topo.uniqueEdgeCount > 0 && topo.nonManifoldEdgeCount === 0;
}

/**
 * Count sliver triangles whose normalized quality ratio `4 * sqrt(3) * area / (a^2 + b^2 + c^2)`
 * falls below `minQuality` (1.0 = equilateral, 0.0 = degenerate/collinear).
 */
export function countSliverTriangles(mesh: ParsedRobloxMesh, minQuality = 0.05): number {
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  const k = 2 * Math.sqrt(3); // 4 * sqrt(3) * (0.5 * |cross|) = 2 * sqrt(3) * |cross|
  let slivers = 0;

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) {
      slivers++;
      continue;
    }
    const o0 = i0 * 8, o1 = i1 * 8, o2 = i2 * 8;
    const e1x = verts[o1] - verts[o0], e1y = verts[o1 + 1] - verts[o0 + 1], e1z = verts[o1 + 2] - verts[o0 + 2];
    const e2x = verts[o2] - verts[o0], e2y = verts[o2 + 1] - verts[o0 + 1], e2z = verts[o2 + 2] - verts[o0 + 2];
    const e3x = verts[o2] - verts[o1], e3y = verts[o2 + 1] - verts[o1 + 1], e3z = verts[o2 + 2] - verts[o1 + 2];
    const lenSqSum =
      e1x * e1x + e1y * e1y + e1z * e1z +
      e2x * e2x + e2y * e2y + e2z * e2z +
      e3x * e3x + e3y * e3y + e3z * e3z;
    if (!Number.isFinite(lenSqSum) || lenSqSum <= 1e-12) {
      slivers++;
      continue;
    }
    const crossLen = Math.hypot(
      e1y * e2z - e1z * e2y,
      e1z * e2x - e1x * e2z,
      e1x * e2y - e1y * e2x,
    );
    const quality = (k * crossLen) / lenSqSum;
    if (!Number.isFinite(quality) || quality < minQuality) slivers++;
  }
  return slivers;
}

/**
 * Return a copy of `mesh` translated by `(dx, dy, dz)` with updated AABB bounds.
 */
export function translateMeshPositions(
  mesh: ParsedRobloxMesh,
  dx: number,
  dy: number,
  dz: number,
): ParsedRobloxMesh {
  const tx = Number.isFinite(dx) ? dx : 0;
  const ty = Number.isFinite(dy) ? dy : 0;
  const tz = Number.isFinite(dz) ? dz : 0;
  return transformMeshVertices(mesh, [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, tx, ty, tz, 1]);
}

/**
 * Return a copy of `mesh` scaled by `(sx, sy, sz)` (uniform when `sy`/`sz` are omitted).
 */
export function scaleMeshPositions(
  mesh: ParsedRobloxMesh,
  sx: number,
  sy = sx,
  sz = sx,
): ParsedRobloxMesh {
  const x = Number.isFinite(sx) && sx !== 0 ? sx : 1;
  const y = Number.isFinite(sy) && sy !== 0 ? sy : 1;
  const z = Number.isFinite(sz) && sz !== 0 ? sz : 1;
  return transformMeshVertices(mesh, [x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0, 0, 0, 0, 1]);
}

/**
 * Return a copy of `mesh` translated so either its AABB center (`'aabb'`) or its
 * surface-area-weighted centroid (`'centroid'`) sits at `(0, 0, 0)`.
 */
export function centerMeshPivot(
  mesh: ParsedRobloxMesh,
  mode: 'aabb' | 'centroid' = 'aabb',
): ParsedRobloxMesh {
  let pivot: [number, number, number];
  if (mode === 'centroid') {
    pivot = computeMeshCentroid(mesh);
  } else {
    const b = recomputeMeshAabb(mesh);
    pivot = [
      b.min[0] + (b.max[0] - b.min[0]) * 0.5,
      b.min[1] + (b.max[1] - b.min[1]) * 0.5,
      b.min[2] + (b.max[2] - b.min[2]) * 0.5,
    ];
  }
  return translateMeshPositions(mesh, -pivot[0], -pivot[1], -pivot[2]);
}

/**
 * Extract a standalone compacted `ParsedRobloxMesh` for a single skinning subset
 * (faces rebased relative to `mesh.activeLodIndex`). Returns `null` if out of range.
 */
export function extractSubsetMesh(
  mesh: ParsedRobloxMesh,
  subsetIndex: number,
): ParsedRobloxMesh | null {
  const activeSubsets = getActiveLodSubsets(mesh);
  if (!Number.isInteger(subsetIndex) || subsetIndex < 0 || subsetIndex >= activeSubsets.length) {
    return null;
  }
  const s = activeSubsets[subsetIndex];
  const fStart = Math.max(0, s.facesBegin) * 3;
  const fEnd = Math.min(mesh.indices.length, (s.facesBegin + s.facesLength) * 3);
  if (fEnd <= fStart) return null;

  const sliced = cloneParsedRobloxMesh(mesh);
  sliced.indices = new Uint16Array(mesh.indices.subarray(fStart, fEnd));
  sliced.faceCount = Math.floor(sliced.indices.length / 3);
  sliced.totalFaceCount = sliced.faceCount;
  sliced.activeLodIndex = 0;
  sliced.lodOffsets = undefined;
  sliced.subsets = undefined;
  return compactMeshVertices(sliced);
}

/**
 * Compare two meshes' active geometry (`vertexCount`, `faceCount`, `indices`, and interleaved
 * `vertices` floats within `epsilon`).
 */
export function areMeshesGeometryEqual(
  a: ParsedRobloxMesh,
  b: ParsedRobloxMesh,
  epsilon = 1e-5,
): boolean {
  if (a.vertexCount !== b.vertexCount || a.faceCount !== b.faceCount) return false;
  const idxLen = a.faceCount * 3;
  if (a.indices.length < idxLen || b.indices.length < idxLen) return false;
  for (let i = 0; i < idxLen; i++) {
    if (a.indices[i] !== b.indices[i]) return false;
  }
  const vertLen = a.vertexCount * 8;
  if (a.vertices.length < vertLen || b.vertices.length < vertLen) return false;
  for (let i = 0; i < vertLen; i++) {
    if (Math.abs(a.vertices[i] - b.vertices[i]) > epsilon) return false;
  }
  return true;
}

export interface RobloxMeshTangentStats {
  hasTangents: boolean;
  maxAbsDotNT: number;
  invalidCount: number;
}

/**
 * Measure tangent-to-normal orthogonality (`max |dot(N, T)|`) and unit-length/handedness validity
 * across `mesh.tangents`.
 */
export function computeMeshTangentStats(mesh: ParsedRobloxMesh): RobloxMeshTangentStats {
  if (!mesh.tangents || mesh.tangents.length < mesh.vertexCount * 4) {
    return { hasTangents: false, maxAbsDotNT: 0, invalidCount: 0 };
  }
  let maxAbsDotNT = 0;
  let invalidCount = 0;
  const v = mesh.vertices;
  const t = mesh.tangents;
  for (let i = 0; i < mesh.vertexCount; i++) {
    const vo = i * 8;
    const to = i * 4;
    const tx = t[to], ty = t[to + 1], tz = t[to + 2], tw = t[to + 3];
    const tLen = Math.hypot(tx, ty, tz);
    if (!Number.isFinite(tLen) || Math.abs(tLen - 1) > 0.05 || (tw !== 1 && tw !== -1)) {
      invalidCount++;
      continue;
    }
    const dot = Math.abs(v[vo + 3] * tx + v[vo + 4] * ty + v[vo + 5] * tz);
    if (dot > maxAbsDotNT) maxAbsDotNT = dot;
  }
  return { hasTangents: true, maxAbsDotNT, invalidCount };
}

export interface RobloxMeshNormalStats {
  minLen: number;
  maxLen: number;
  invalidCount: number;
}

/**
 * Measure vertex normal length bounds (`minLen`, `maxLen`) and count non-finite or non-unit normals.
 */
export function computeMeshNormalStats(mesh: ParsedRobloxMesh): RobloxMeshNormalStats {
  const count = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  if (count <= 0) return { minLen: 0, maxLen: 0, invalidCount: 0 };
  let minLen = Infinity;
  let maxLen = -Infinity;
  let invalidCount = 0;
  const v = mesh.vertices;
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    const len = Math.hypot(v[o + 3], v[o + 4], v[o + 5]);
    if (!Number.isFinite(len) || Math.abs(len - 1) > 1e-2) {
      invalidCount++;
      continue;
    }
    if (len < minLen) minLen = len;
    if (len > maxLen) maxLen = len;
  }
  return {
    minLen: Number.isFinite(minLen) ? minLen : 0,
    maxLen: Number.isFinite(maxLen) ? maxLen : 0,
    invalidCount,
  };
}

export interface RobloxMeshColorStats {
  hasColors: boolean;
  isOpaqueWhite: boolean;
  minAlpha: number;
  maxAlpha: number;
  meanRgba: [number, number, number, number];
}

/**
 * Summarize per-vertex RGBA color attributes on `mesh`.
 */
export function computeMeshColorStats(mesh: ParsedRobloxMesh): RobloxMeshColorStats {
  if (!hasMeshVertexColors(mesh)) {
    return {
      hasColors: false,
      isOpaqueWhite: true,
      minAlpha: 255,
      maxAlpha: 255,
      meanRgba: [255, 255, 255, 255],
    };
  }
  const c = mesh.colors!;
  const count = mesh.vertexCount;
  let sr = 0, sg = 0, sb = 0, sa = 0;
  let minAlpha = 255;
  let maxAlpha = 0;
  let isOpaqueWhite = true;

  for (let i = 0; i < count; i++) {
    const o = i * 4;
    const r = c[o], g = c[o + 1], b = c[o + 2], a = c[o + 3];
    sr += r;
    sg += g;
    sb += b;
    sa += a;
    if (a < minAlpha) minAlpha = a;
    if (a > maxAlpha) maxAlpha = a;
    if (r !== 255 || g !== 255 || b !== 255 || a !== 255) isOpaqueWhite = false;
  }

  return {
    hasColors: true,
    isOpaqueWhite,
    minAlpha,
    maxAlpha,
    meanRgba: [sr / count, sg / count, sb / count, sa / count],
  };
}

/**
 * Return vertex colors normalized to `[0, 1]` RGBA floats (`Float32Array` of length `vertexCount * 4`).
 * Returns all opaque white `(1, 1, 1, 1)` when `mesh.colors` is absent.
 */
export function getMeshVertexColorsFloat(mesh: ParsedRobloxMesh): Float32Array {
  const count = Math.max(0, mesh.vertexCount);
  const out = new Float32Array(count * 4);
  if (!hasMeshVertexColors(mesh)) {
    out.fill(1);
    return out;
  }
  const c = mesh.colors!;
  const inv255 = 1 / 255;
  for (let i = 0; i < count * 4; i++) {
    out[i] = c[i] * inv255;
  }
  return out;
}

/**
 * Compute the ratio of the longest to shortest tight AABB extent (`maxAxis / minAxis`).
 * Returns `Infinity` when any extent is zero.
 */
export function computeMeshAspectRatio(mesh: ParsedRobloxMesh): number {
  const b = recomputeMeshAabb(mesh);
  const dx = Math.max(0, b.max[0] - b.min[0]);
  const dy = Math.max(0, b.max[1] - b.min[1]);
  const dz = Math.max(0, b.max[2] - b.min[2]);
  const maxAxis = Math.max(dx, dy, dz);
  const minAxis = Math.min(dx, dy, dz);
  if (minAxis <= 0) return Infinity;
  return maxAxis / minAxis;
}

export interface RobloxMeshEnvelopeStats {
  hasEnvelopes: boolean;
  minWeightSum: number;
  maxWeightSum: number;
  unnormalizedCount: number;
  zeroWeightCount: number;
}

/**
 * Audit per-vertex uint8 bone-weight sums across `mesh.envelopes`.
 */
export function computeMeshEnvelopeStats(mesh: ParsedRobloxMesh): RobloxMeshEnvelopeStats {
  if (!mesh.envelopes || mesh.vertexCount <= 0) {
    return {
      hasEnvelopes: false,
      minWeightSum: 0,
      maxWeightSum: 0,
      unnormalizedCount: 0,
      zeroWeightCount: 0,
    };
  }
  const w = mesh.envelopes.boneWeights;
  const count = Math.min(mesh.vertexCount, Math.floor(w.length / 4));
  let minWeightSum = Infinity;
  let maxWeightSum = -Infinity;
  let unnormalizedCount = 0;
  let zeroWeightCount = 0;

  for (let i = 0; i < count; i++) {
    const o = i * 4;
    const sum = w[o] + w[o + 1] + w[o + 2] + w[o + 3];
    if (sum < minWeightSum) minWeightSum = sum;
    if (sum > maxWeightSum) maxWeightSum = sum;
    if (sum === 0) zeroWeightCount++;
    if (sum !== 255) unnormalizedCount++;
  }

  return {
    hasEnvelopes: true,
    minWeightSum: Number.isFinite(minWeightSum) ? minWeightSum : 0,
    maxWeightSum: Number.isFinite(maxWeightSum) ? maxWeightSum : 0,
    unnormalizedCount,
    zeroWeightCount,
  };
}

/**
 * Return a copy of `mesh` without per-vertex RGBA colors.
 */
export function stripMeshColors(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  delete out.colors;
  return out;
}

/**
 * Return a copy of `mesh` without per-vertex tangent vectors.
 */
export function stripMeshTangents(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  delete out.tangents;
  return out;
}

/**
 * Compute the unit geometric face normal for triangle `faceIndex` over `mesh.indices`.
 */
export function computeMeshFaceNormal(
  mesh: ParsedRobloxMesh,
  faceIndex: number,
): [number, number, number] | null {
  const triCount = Math.floor(mesh.indices.length / 3);
  if (!Number.isInteger(faceIndex) || faceIndex < 0 || faceIndex >= triCount) return null;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const i0 = mesh.indices[faceIndex * 3];
  const i1 = mesh.indices[faceIndex * 3 + 1];
  const i2 = mesh.indices[faceIndex * 3 + 2];
  if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) return null;
  const v = mesh.vertices;
  const o0 = i0 * 8, o1 = i1 * 8, o2 = i2 * 8;
  const e1x = v[o1] - v[o0], e1y = v[o1 + 1] - v[o0 + 1], e1z = v[o1 + 2] - v[o0 + 2];
  const e2x = v[o2] - v[o0], e2y = v[o2 + 1] - v[o0 + 1], e2z = v[o2 + 2] - v[o0 + 2];
  return tryNormalizeNormal(
    e1y * e2z - e1z * e2y,
    e1z * e2x - e1x * e2z,
    e1x * e2y - e1y * e2x,
  );
}

/**
 * Return a copy of `mesh` transformed by a column-major 4x4 matrix (positions by M,
 * normals and tangents by the cofactor/adjugate of the upper-left 3x3 for non-uniform scale).
 */
export function transformMeshVertices(
  mesh: ParsedRobloxMesh,
  mat4: ArrayLike<number>,
): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  if (mat4.length < 16) return out;

  const m0 = mat4[0], m1 = mat4[1], m2 = mat4[2];
  const m4 = mat4[4], m5 = mat4[5], m6 = mat4[6];
  const m8 = mat4[8], m9 = mat4[9], m10 = mat4[10];
  const m12 = mat4[12], m13 = mat4[13], m14 = mat4[14];

  // Cofactor matrix of upper-left 3x3 (equals det * inverse-transpose)
  const c00 = m5 * m10 - m9 * m6;
  const c01 = -(m4 * m10 - m8 * m6);
  const c02 = m4 * m9 - m8 * m5;
  const c10 = -(m1 * m10 - m9 * m2);
  const c11 = m0 * m10 - m8 * m2;
  const c12 = -(m0 * m9 - m8 * m1);
  const c20 = m1 * m6 - m5 * m2;
  const c21 = -(m0 * m6 - m4 * m2);
  const c22 = m0 * m5 - m4 * m1;
  const det = m0 * c00 + m4 * c10 + m8 * c20;
  const nSign = det < 0 ? -1 : 1;

  const verts = out.vertices;
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;

  for (let i = 0; i < out.vertexCount && i * 8 + 7 < verts.length; i++) {
    const o = i * 8;
    const vx = verts[o], vy = verts[o + 1], vz = verts[o + 2];
    const px = sanitizeFinite(m0 * vx + m4 * vy + m8 * vz + m12, vx);
    const py = sanitizeFinite(m1 * vx + m5 * vy + m9 * vz + m13, vy);
    const pz = sanitizeFinite(m2 * vx + m6 * vy + m10 * vz + m14, vz);
    verts[o] = px;
    verts[o + 1] = py;
    verts[o + 2] = pz;
    if (px < minX) minX = px;
    if (py < minY) minY = py;
    if (pz < minZ) minZ = pz;
    if (px > maxX) maxX = px;
    if (py > maxY) maxY = py;
    if (pz > maxZ) maxZ = pz;

    const nx = verts[o + 3], ny = verts[o + 4], nz = verts[o + 5];
    const tnx = (c00 * nx + c01 * ny + c02 * nz) * nSign;
    const tny = (c10 * nx + c11 * ny + c12 * nz) * nSign;
    const tnz = (c20 * nx + c21 * ny + c22 * nz) * nSign;
    const unitN = tryNormalizeNormal(tnx, tny, tnz);
    if (unitN) {
      verts[o + 3] = unitN[0];
      verts[o + 4] = unitN[1];
      verts[o + 5] = unitN[2];
    }
    if (out.tangents && i * 4 + 3 < out.tangents.length) {
      const to = i * 4;
      const tx = out.tangents[to], ty = out.tangents[to + 1], tz = out.tangents[to + 2];
      const rtx = m0 * tx + m4 * ty + m8 * tz;
      const rty = m1 * tx + m5 * ty + m9 * tz;
      const rtz = m2 * tx + m6 * ty + m10 * tz;
      const unitT = tryNormalizeNormal(rtx, rty, rtz);
      if (unitT) {
        out.tangents[to] = unitT[0];
        out.tangents[to + 1] = unitT[1];
        out.tangents[to + 2] = unitT[2];
      }
      if (det < 0) out.tangents[to + 3] = -out.tangents[to + 3];
    }
  }

  if (det < 0) {
    const idx = out.indices;
    for (let i = 0; i + 2 < idx.length; i += 3) {
      const tmp = idx[i + 1];
      idx[i + 1] = idx[i + 2];
      idx[i + 2] = tmp;
    }
  }

  if (Number.isFinite(minX)) {
    out.min = [minX, minY, minZ];
    out.max = [maxX, maxY, maxZ];
    out.size = [maxX - minX || 1, maxY - minY || 1, maxZ - minZ || 1];
  }
  return out;
}

/**
 * Recompute tight `min`, `max`, and `size` AABB bounds from `mesh.vertices`.
 */
export function recomputeMeshAabb(mesh: ParsedRobloxMesh): {
  min: [number, number, number];
  max: [number, number, number];
  size: [number, number, number];
} {
  const verts = mesh.vertices;
  const count = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  if (count <= 0) {
    return { min: [0, 0, 0], max: [0, 0, 0], size: [1, 1, 1] };
  }
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    const x = verts[o], y = verts[o + 1], z = verts[o + 2];
    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) continue;
    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }
  if (!Number.isFinite(minX)) {
    return { min: [0, 0, 0], max: [0, 0, 0], size: [1, 1, 1] };
  }
  return {
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [maxX - minX || 1, maxY - minY || 1, maxZ - minZ || 1],
  };
}

/**
 * Compute the volume of the mesh's tight AABB (`dx * dy * dz`).
 */
export function computeMeshAabbVolume(mesh: ParsedRobloxMesh): number {
  const b = recomputeMeshAabb(mesh);
  const dx = Math.max(0, b.max[0] - b.min[0]);
  const dy = Math.max(0, b.max[1] - b.min[1]);
  const dz = Math.max(0, b.max[2] - b.min[2]);
  return dx * dy * dz;
}

/**
 * Compute the surface area of the mesh's tight AABB (`2 * (dx*dy + dy*dz + dz*dx)`).
 */
export function computeMeshAabbSurfaceArea(mesh: ParsedRobloxMesh): number {
  const b = recomputeMeshAabb(mesh);
  const dx = Math.max(0, b.max[0] - b.min[0]);
  const dy = Math.max(0, b.max[1] - b.min[1]);
  const dz = Math.max(0, b.max[2] - b.min[2]);
  return 2 * (dx * dy + dy * dz + dz * dx);
}

/**
 * Compute the diagonal length of the mesh's tight AABB (`hypot(dx, dy, dz)`),
 * useful for camera framing and LOD distance heuristics.
 */
export function computeMeshAabbDiagonal(mesh: ParsedRobloxMesh): number {
  const b = recomputeMeshAabb(mesh);
  const dx = Math.max(0, b.max[0] - b.min[0]);
  const dy = Math.max(0, b.max[1] - b.min[1]);
  const dz = Math.max(0, b.max[2] - b.min[2]);
  return Math.hypot(dx, dy, dz);
}

/**
 * Return the 8 corners of `mesh`'s tight AABB for frustum culling or bounding-box overlays.
 */
export function computeMeshAabbCorners(
  mesh: ParsedRobloxMesh,
): [number, number, number][] {
  const b = recomputeMeshAabb(mesh);
  const [x0, y0, z0] = b.min;
  const [x1, y1, z1] = b.max;
  return [
    [x0, y0, z0],
    [x1, y0, z0],
    [x0, y1, z0],
    [x1, y1, z0],
    [x0, y0, z1],
    [x1, y0, z1],
    [x0, y1, z1],
    [x1, y1, z1],
  ];
}

/**
 * Return a copy of `mesh.facs.faceControlNames` (empty array when FACS data is absent).
 */
export function getRobloxMeshFacsControlNames(mesh: ParsedRobloxMesh): string[] {
  if (!mesh.facs || mesh.facs.faceControlNames.length === 0) return [];
  return [...mesh.facs.faceControlNames];
}

/**
 * Return a copy of `mesh.facs.faceBoneNames` (empty array when FACS data is absent).
 */
export function getRobloxMeshFacsBoneNames(mesh: ParsedRobloxMesh): string[] {
  if (!mesh.facs || mesh.facs.faceBoneNames.length === 0) return [];
  return [...mesh.facs.faceBoneNames];
}

/**
 * Return the number of FACS-driven face bones on `mesh` (`0` when absent).
 */
export function getRobloxMeshFacsBoneCount(mesh: ParsedRobloxMesh): number {
  return mesh.facs ? mesh.facs.faceBoneNames.length : 0;
}

/**
 * Return the number of FACS base control channels on `mesh` (`0` when absent).
 */
export function getRobloxMeshFacsControlCount(mesh: ParsedRobloxMesh): number {
  return mesh.facs ? mesh.facs.faceControlNames.length : 0;
}

/**
 * Return `true` when all vertices of `mesh` lie within `[-0.5, 0.5]^3` (within `epsilon`).
 */
export function isMeshNormalized(mesh: ParsedRobloxMesh, epsilon = 1e-4): boolean {
  const b = recomputeMeshAabb(mesh);
  return (
    b.min[0] >= -0.5 - epsilon &&
    b.min[1] >= -0.5 - epsilon &&
    b.min[2] >= -0.5 - epsilon &&
    b.max[0] <= 0.5 + epsilon &&
    b.max[1] <= 0.5 + epsilon &&
    b.max[2] <= 0.5 + epsilon
  );
}

/**
 * Summarize index buffer bounds (`minIndex`, `maxIndex`, `outOfRangeCount`) over `mesh.indices`.
 */
export function computeMeshIndexStats(mesh: ParsedRobloxMesh): {
  minIndex: number;
  maxIndex: number;
  outOfRangeCount: number;
} {
  const len = Math.min(mesh.faceCount * 3, mesh.indices.length);
  if (len <= 0) return { minIndex: 0, maxIndex: 0, outOfRangeCount: 0 };
  let minIndex = Infinity;
  let maxIndex = -Infinity;
  let outOfRangeCount = 0;
  for (let i = 0; i < len; i++) {
    const v = mesh.indices[i];
    if (v < minIndex) minIndex = v;
    if (v > maxIndex) maxIndex = v;
    if (v >= mesh.vertexCount) outOfRangeCount++;
  }
  return { minIndex, maxIndex, outOfRangeCount };
}

/**
 * Compute the surface-area-weighted centroid over the active LOD of `mesh`.
 * Falls back to the AABB center when all triangles are degenerate.
 */
export function computeMeshCentroid(mesh: ParsedRobloxMesh): [number, number, number] {
  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  let totalArea = 0;
  let cx = 0;
  let cy = 0;
  let cz = 0;

  for (let t = 0; t < triCount; t++) {
    const a = idx[t * 3];
    const b = idx[t * 3 + 1];
    const c = idx[t * 3 + 2];
    if (a >= numVerts || b >= numVerts || c >= numVerts) continue;
    const oa = a * 8;
    const ob = b * 8;
    const oc = c * 8;
    const ax = verts[oa], ay = verts[oa + 1], az = verts[oa + 2];
    const bx = verts[ob], by = verts[ob + 1], bz = verts[ob + 2];
    const dx = verts[oc], dy = verts[oc + 1], dz = verts[oc + 2];
    const e1x = bx - ax, e1y = by - ay, e1z = bz - az;
    const e2x = dx - ax, e2y = dy - ay, e2z = dz - az;
    const area2 = Math.hypot(
      e1y * e2z - e1z * e2y,
      e1z * e2x - e1x * e2z,
      e1x * e2y - e1y * e2x,
    );
    if (!Number.isFinite(area2) || area2 <= 1e-12) continue;
    totalArea += area2;
    cx += ((ax + bx + dx) / 3) * area2;
    cy += ((ay + by + dy) / 3) * area2;
    cz += ((az + bz + dz) / 3) * area2;
  }

  if (totalArea > 0 && Number.isFinite(totalArea)) {
    return [cx / totalArea, cy / totalArea, cz / totalArea];
  }
  const box = recomputeMeshAabb(mesh);
  return [
    box.min[0] + (box.max[0] - box.min[0]) * 0.5,
    box.min[1] + (box.max[1] - box.min[1]) * 0.5,
    box.min[2] + (box.max[2] - box.min[2]) * 0.5,
  ];
}

/**
 * Parse every LOD level of a Roblox `.mesh` buffer into an array of `ParsedRobloxMesh`
 * entries ordered from LOD 0 (highest detail) to the coarsest LOD.
 */
export function parseRobloxMeshAllLods(
  input: ArrayBuffer | ArrayBufferView,
  options?: Omit<ParseRobloxMeshOptions, 'lodIndex'>,
): ParsedRobloxMesh[] | null {
  const hdr = inspectRobloxMeshHeader(input);
  if (!hdr) return null;
  const first = parseRobloxMesh(input, { ...options, lodIndex: 0 });
  if (!first) return null;
  const lodCount = getRobloxMeshLodCount(first);
  if (lodCount <= 1) return [first];

  const out: ParsedRobloxMesh[] = [first];
  for (let i = 1; i < lodCount; i++) {
    const lod = parseRobloxMesh(input, { ...options, lodIndex: i });
    if (lod && lod.activeLodIndex === i) {
      out.push(lod);
    }
  }
  return out;
}

export interface RobloxMeshTopologyStats {
  uniqueEdgeCount: number;
  boundaryEdgeCount: number;
  nonManifoldEdgeCount: number;
  isWatertight: boolean;
}

/**
 * Analyze undirected triangle-edge manifoldness over the active LOD of `mesh`
 * (unique edges, boundary edges with 1 incident face, non-manifold edges with >2 faces).
 */
export function computeMeshTopologyStats(mesh: ParsedRobloxMesh): RobloxMeshTopologyStats {
  const idx = mesh.indices;
  const numVerts = mesh.vertexCount;
  const triCount = Math.floor(idx.length / 3);
  if (triCount === 0 || numVerts === 0) {
    return { uniqueEdgeCount: 0, boundaryEdgeCount: 0, nonManifoldEdgeCount: 0, isWatertight: false };
  }

  const edgeCounts = new Map<number, number>();
  const addEdge = (u: number, v: number): void => {
    const a = u < v ? u : v;
    const b = u < v ? v : u;
    const key = a * 65536 + b;
    edgeCounts.set(key, (edgeCounts.get(key) ?? 0) + 1);
  };

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    if (i0 === i1 || i1 === i2 || i0 === i2) continue;
    addEdge(i0, i1);
    addEdge(i1, i2);
    addEdge(i2, i0);
  }

  let boundaryEdgeCount = 0;
  let nonManifoldEdgeCount = 0;
  for (const count of edgeCounts.values()) {
    if (count === 1) boundaryEdgeCount++;
    else if (count > 2) nonManifoldEdgeCount++;
  }

  return {
    uniqueEdgeCount: edgeCounts.size,
    boundaryEdgeCount,
    nonManifoldEdgeCount,
    isWatertight: edgeCounts.size > 0 && boundaryEdgeCount === 0 && nonManifoldEdgeCount === 0,
  };
}

export interface RobloxMeshUvBounds {
  minU: number;
  minV: number;
  maxU: number;
  maxV: number;
  inUnitSquare: boolean;
}

/**
 * Compute UV coordinate bounds over `mesh.vertices` and report whether all UVs lie inside `[0, 1]^2`.
 */
export function computeUvBounds(mesh: ParsedRobloxMesh): RobloxMeshUvBounds {
  const verts = mesh.vertices;
  const count = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  if (count <= 0) {
    return { minU: 0, minV: 0, maxU: 0, maxV: 0, inUnitSquare: true };
  }
  let minU = Infinity, minV = Infinity;
  let maxU = -Infinity, maxV = -Infinity;
  for (let i = 0; i < count; i++) {
    const o = i * 8;
    const u = verts[o + 6];
    const v = verts[o + 7];
    if (!Number.isFinite(u) || !Number.isFinite(v)) continue;
    if (u < minU) minU = u;
    if (v < minV) minV = v;
    if (u > maxU) maxU = u;
    if (v > maxV) maxV = v;
  }
  if (!Number.isFinite(minU)) {
    return { minU: 0, minV: 0, maxU: 0, maxV: 0, inUnitSquare: true };
  }
  const eps = 1e-4;
  return {
    minU,
    minV,
    maxU,
    maxV,
    inUnitSquare: minU >= -eps && minV >= -eps && maxU <= 1 + eps && maxV <= 1 + eps,
  };
}

/**
 * Compute hierarchy depth for every bone (0 for roots), safely handling arbitrary ordering
 * and breaking any remaining cycles.
 */
export function computeMeshBoneDepths(bones: RobloxMeshBone[]): Uint16Array {
  const n = bones.length;
  const depths = new Uint16Array(n);
  const state = new Uint8Array(n); // 0 = unvisited, 1 = visiting, 2 = done

  const visit = (idx: number): number => {
    if (idx < 0 || idx >= n) return 0;
    if (state[idx] === 2) return depths[idx];
    if (state[idx] === 1) return 0;
    state[idx] = 1;
    const p = bones[idx].parentIndex;
    const d = p !== 0xffff && p < n && p !== idx ? visit(p) + 1 : 0;
    depths[idx] = d;
    state[idx] = 2;
    return d;
  };

  for (let i = 0; i < n; i++) visit(i);
  return depths;
}

/**
 * Return the indices of direct child bones for `parentIndex` (pass `0xffff` or `-1` for root bones).
 */
export function getRobloxMeshBoneChildren(bones: RobloxMeshBone[], parentIndex: number): number[] {
  const target = parentIndex < 0 ? 0xffff : parentIndex;
  const children: number[] = [];
  for (let i = 0; i < bones.length; i++) {
    if (bones[i].parentIndex === target) children.push(i);
  }
  return children;
}

/**
 * Return a copy of `mesh` with every vertex's RGBA color set to the clamped `[0..255]` byte tuple.
 */
export function fillMeshVertexColor(
  mesh: ParsedRobloxMesh,
  r: number,
  g: number,
  b: number,
  a = 255,
): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const clampByte = (v: number): number => {
    if (!Number.isFinite(v)) return 0;
    const rounded = Math.round(v);
    return rounded < 0 ? 0 : rounded > 255 ? 255 : rounded;
  };
  const cr = clampByte(r);
  const cg = clampByte(g);
  const cb = clampByte(b);
  const ca = clampByte(a);
  const colors = new Uint8Array(out.vertexCount * 4);
  for (let i = 0; i < out.vertexCount; i++) {
    const o = i * 4;
    colors[o] = cr;
    colors[o + 1] = cg;
    colors[o + 2] = cb;
    colors[o + 3] = ca;
  }
  out.colors = colors;
  return out;
}

/**
 * Return a copy of `mesh` with degenerate triangles (duplicate/out-of-bounds indices or area <= epsilon)
 * removed from `indices`. Clears multi-LOD tables when faces are removed.
 */
export function removeDegenerateFaces(mesh: ParsedRobloxMesh, epsilon = 1e-12): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const verts = out.vertices;
  const idx = out.indices;
  const numVerts = Math.min(out.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  const kept: number[] = [];

  for (let t = 0; t < triCount; t++) {
    const a = idx[t * 3];
    const b = idx[t * 3 + 1];
    const c = idx[t * 3 + 2];
    if (a >= numVerts || b >= numVerts || c >= numVerts) continue;
    if (a === b || b === c || a === c) continue;
    const oa = a * 8;
    const ob = b * 8;
    const oc = c * 8;
    const e1x = verts[ob] - verts[oa];
    const e1y = verts[ob + 1] - verts[oa + 1];
    const e1z = verts[ob + 2] - verts[oa + 2];
    const e2x = verts[oc] - verts[oa];
    const e2y = verts[oc + 1] - verts[oa + 1];
    const e2z = verts[oc + 2] - verts[oa + 2];
    const area2 = Math.hypot(
      e1y * e2z - e1z * e2y,
      e1z * e2x - e1x * e2z,
      e1x * e2y - e1y * e2x,
    );
    if (!Number.isFinite(area2) || area2 <= epsilon) continue;
    kept.push(a, b, c);
  }

  if (kept.length === triCount * 3) return out;
  const newFaces = kept.length / 3;
  out.indices = new Uint16Array(kept);
  out.faceCount = newFaces;
  out.totalFaceCount = newFaces;
  out.activeLodIndex = 0;
  out.lodOffsets = undefined;
  return out;
}

/**
 * Format a compact single-line diagnostic summary for Studio Output/Properties panels.
 */
export function formatMeshSummary(mesh: ParsedRobloxMesh): string {
  const parts = [
    `v${mesh.version}`,
    `${mesh.vertexCount} verts`,
    `${mesh.faceCount} tris`,
  ];
  const lodCount = getRobloxMeshLodCount(mesh);
  if (lodCount > 1) parts.push(`${lodCount} LODs (active ${mesh.activeLodIndex ?? 0})`);
  if (mesh.bones && mesh.bones.length > 0) parts.push(`${mesh.bones.length} bones`);
  if (mesh.subsets && mesh.subsets.length > 0) parts.push(`${mesh.subsets.length} subsets`);
  if (mesh.facs) parts.push(`FACS(${mesh.facs.faceControlNames.length} ctrls)`);
  if (mesh.tangents) parts.push('tangents');
  if (mesh.colors) parts.push('colors');
  return parts.join(', ');
}

/**
 * Look up a bone's index in `mesh.bones` by exact name, returning `-1` when absent.
 */
export function findBoneIndexByName(mesh: ParsedRobloxMesh, name: string): number {
  if (!mesh.bones || !name) return -1;
  for (let i = 0; i < mesh.bones.length; i++) {
    if (mesh.bones[i].name === name) return i;
  }
  return -1;
}

/**
 * Estimate the in-memory typed-array byte footprint of a `ParsedRobloxMesh`.
 */
export function computeMeshMemoryBytes(mesh: ParsedRobloxMesh): number {
  let bytes = mesh.vertices.byteLength + mesh.indices.byteLength;
  if (mesh.tangents) bytes += mesh.tangents.byteLength;
  if (mesh.colors) bytes += mesh.colors.byteLength;
  if (mesh.lodOffsets) bytes += mesh.lodOffsets.byteLength;
  if (mesh.envelopes) {
    bytes += mesh.envelopes.boneIndices.byteLength + mesh.envelopes.boneWeights.byteLength;
  }
  if (mesh.bones) bytes += mesh.bones.length * 60;
  if (mesh.subsets) {
    for (let i = 0; i < mesh.subsets.length; i++) {
      bytes += 20 + mesh.subsets[i].boneIndices.byteLength;
    }
  }
  if (mesh.facs) {
    bytes += mesh.facs.twoPoseCorrectives.byteLength + mesh.facs.threePoseCorrectives.byteLength;
    const qt = mesh.facs.quantizedTransforms;
    if (qt) {
      bytes +=
        qt.px.values.byteLength +
        qt.py.values.byteLength +
        qt.pz.values.byteLength +
        qt.rx.values.byteLength +
        qt.ry.values.byteLength +
        qt.rz.values.byteLength;
    }
  }
  return bytes;
}

/**
 * Decode a raw or `data:`-URI base64 string into bytes and parse it as a Roblox `.mesh`.
 */
export function parseRobloxMeshFromBase64(
  base64: string,
  normalizeOrOptions: boolean | ParseRobloxMeshOptions = true,
): ParsedRobloxMesh | null {
  if (typeof base64 !== 'string' || base64.length === 0) return null;
  let cleaned = base64.trim();
  const commaIdx = cleaned.indexOf(',');
  if (cleaned.startsWith('data:') && commaIdx >= 0) {
    cleaned = cleaned.slice(commaIdx + 1);
  }
  cleaned = cleaned.replace(/\s+/g, '');
  if (cleaned.length === 0) return null;
  if (typeof atob !== 'function') return null;
  let bin: string;
  try {
    bin = atob(cleaned);
  } catch {
    return null;
  }
  const bytes = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) {
    bytes[i] = bin.charCodeAt(i) & 0xff;
  }
  return parseRobloxMesh(bytes, normalizeOrOptions);
}

/**
 * Return a copy of `mesh` whose skinning envelope weights sum to exactly 255 per vertex
 * (zero-weight vertices default to bone slot 0 with weight 255).
 */
export function normalizeMeshEnvelopes(mesh: ParsedRobloxMesh): ParsedRobloxMesh {
  if (!mesh.envelopes) return cloneParsedRobloxMesh(mesh);
  const out = cloneParsedRobloxMesh(mesh);
  const weights = out.envelopes!.boneWeights;
  const count = Math.min(out.vertexCount, Math.floor(weights.length / 4));
  for (let i = 0; i < count; i++) {
    const o = i * 4;
    const sum = weights[o] + weights[o + 1] + weights[o + 2] + weights[o + 3];
    if (sum === 255) continue;
    if (sum <= 0) {
      weights[o] = 255;
      weights[o + 1] = 0;
      weights[o + 2] = 0;
      weights[o + 3] = 0;
      continue;
    }
    let maxIdx = 0;
    let total = 0;
    for (let k = 0; k < 4; k++) {
      if (weights[o + k] > weights[o + maxIdx]) maxIdx = k;
      const scaled = Math.floor((weights[o + k] * 255) / sum);
      weights[o + k] = scaled;
      total += scaled;
    }
    weights[o + maxIdx] += 255 - total;
  }
  return out;
}

/**
 * Compute tight AABB bounds for a single skinning subset's vertex range.
 */
export function computeSubsetBounds(
  mesh: ParsedRobloxMesh,
  subset: RobloxMeshSubset,
): { min: [number, number, number]; max: [number, number, number]; size: [number, number, number] } {
  const verts = mesh.vertices;
  const start = Math.max(0, subset.vertsBegin);
  const end = Math.min(mesh.vertexCount, Math.floor(verts.length / 8), start + Math.max(0, subset.vertsLength));
  if (end <= start) {
    return { min: [0, 0, 0], max: [0, 0, 0], size: [1, 1, 1] };
  }
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  for (let i = start; i < end; i++) {
    const o = i * 8;
    const x = verts[o], y = verts[o + 1], z = verts[o + 2];
    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) continue;
    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }
  if (!Number.isFinite(minX)) {
    return { min: [0, 0, 0], max: [0, 0, 0], size: [1, 1, 1] };
  }
  return {
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [maxX - minX || 1, maxY - minY || 1, maxZ - minZ || 1],
  };
}

/**
 * Encode raw binary `.mesh` bytes as a base64 string (chunked to avoid argument-limit overflow).
 */
export function serializeRobloxMeshToBase64(bytes: Uint8Array): string {
  if (typeof btoa !== 'function' || bytes.byteLength === 0) return '';
  const chunkSize = 0x8000;
  const parts: string[] = [];
  for (let i = 0; i < bytes.byteLength; i += chunkSize) {
    const slice = bytes.subarray(i, Math.min(i + chunkSize, bytes.byteLength));
    let chunk = '';
    for (let j = 0; j < slice.length; j++) chunk += String.fromCharCode(slice[j]);
    parts.push(chunk);
  }
  return btoa(parts.join(''));
}

export interface RobloxMeshRaycastHit {
  distance: number;
  faceIndex: number;
  point: [number, number, number];
  barycentric: [number, number, number];
}

/**
 * Möller-Trumbore closest-hit raycast against the active LOD triangles of `mesh` in mesh space.
 */
export function raycastRobloxMesh(
  mesh: ParsedRobloxMesh,
  origin: [number, number, number],
  direction: [number, number, number],
): RobloxMeshRaycastHit | null {
  const dirUnit = tryNormalizeNormal(direction[0], direction[1], direction[2]);
  if (!dirUnit) return null;
  const [dx, dy, dz] = dirUnit;
  const [ox, oy, oz] = origin;
  if (!Number.isFinite(ox) || !Number.isFinite(oy) || !Number.isFinite(oz)) return null;

  const verts = mesh.vertices;
  const idx = mesh.indices;
  const numVerts = Math.min(mesh.vertexCount, Math.floor(verts.length / 8));
  const triCount = Math.floor(idx.length / 3);
  const eps = 1e-7;

  let bestT = Infinity;
  let bestFace = -1;
  let bestU = 0;
  let bestV = 0;

  for (let f = 0; f < triCount; f++) {
    const ia = idx[f * 3];
    const ib = idx[f * 3 + 1];
    const ic = idx[f * 3 + 2];
    if (ia >= numVerts || ib >= numVerts || ic >= numVerts) continue;

    const oa = ia * 8;
    const ob = ib * 8;
    const oc = ic * 8;
    const ax = verts[oa], ay = verts[oa + 1], az = verts[oa + 2];
    const e1x = verts[ob] - ax, e1y = verts[ob + 1] - ay, e1z = verts[ob + 2] - az;
    const e2x = verts[oc] - ax, e2y = verts[oc + 1] - ay, e2z = verts[oc + 2] - az;

    const px = dy * e2z - dz * e2y;
    const py = dz * e2x - dx * e2z;
    const pz = dx * e2y - dy * e2x;
    const det = e1x * px + e1y * py + e1z * pz;
    if (det > -eps && det < eps) continue;

    const invDet = 1 / det;
    const tx = ox - ax, ty = oy - ay, tz = oz - az;
    const u = (tx * px + ty * py + tz * pz) * invDet;
    if (u < -eps || u > 1 + eps) continue;

    const qx = ty * e1z - tz * e1y;
    const qy = tz * e1x - tx * e1z;
    const qz = tx * e1y - ty * e1x;
    const v = (dx * qx + dy * qy + dz * qz) * invDet;
    if (v < -eps || u + v > 1 + eps) continue;

    const t = (e2x * qx + e2y * qy + e2z * qz) * invDet;
    if (t > eps && t < bestT) {
      bestT = t;
      bestFace = f;
      bestU = u;
      bestV = v;
    }
  }

  if (bestFace < 0) return null;
  return {
    distance: bestT,
    faceIndex: bestFace,
    point: [ox + dx * bestT, oy + dy * bestT, oz + dz * bestT],
    barycentric: [1 - bestU - bestV, bestU, bestV],
  };
}

/**
 * Extract deduplicated undirected edge index pairs `[a0, b0, a1, b1, ...]` for `gl.LINES`
 * wireframe rendering over the active LOD of `mesh`.
 */
export function extractWireframeEdges(mesh: ParsedRobloxMesh): Uint16Array {
  const idx = mesh.indices;
  const numVerts = mesh.vertexCount;
  const triCount = Math.floor(idx.length / 3);
  if (triCount === 0 || numVerts === 0) return new Uint16Array(0);

  const seen = new Set<number>();
  const edges: number[] = [];
  const pushEdge = (u: number, v: number): void => {
    const a = u < v ? u : v;
    const b = u < v ? v : u;
    const key = a * 65536 + b;
    if (seen.has(key)) return;
    seen.add(key);
    edges.push(a, b);
  };

  for (let t = 0; t < triCount; t++) {
    const i0 = idx[t * 3];
    const i1 = idx[t * 3 + 1];
    const i2 = idx[t * 3 + 2];
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) continue;
    if (i0 !== i1) pushEdge(i0, i1);
    if (i1 !== i2) pushEdge(i1, i2);
    if (i2 !== i0) pushEdge(i2, i0);
  }
  return new Uint16Array(edges);
}

/**
 * Split interleaved `pos(3), norm(3), uv(2)` vertex data into separate packed `Float32Array` buffers.
 */
export function deinterleaveMeshVertices(mesh: ParsedRobloxMesh): {
  positions: Float32Array;
  normals: Float32Array;
  uvs: Float32Array;
} {
  const count = Math.min(mesh.vertexCount, Math.floor(mesh.vertices.length / 8));
  const positions = new Float32Array(count * 3);
  const normals = new Float32Array(count * 3);
  const uvs = new Float32Array(count * 2);
  const src = mesh.vertices;
  for (let i = 0; i < count; i++) {
    const so = i * 8;
    const p3 = i * 3;
    const p2 = i * 2;
    positions[p3] = src[so];
    positions[p3 + 1] = src[so + 1];
    positions[p3 + 2] = src[so + 2];
    normals[p3] = src[so + 3];
    normals[p3 + 1] = src[so + 4];
    normals[p3 + 2] = src[so + 5];
    uvs[p2] = src[so + 6];
    uvs[p2 + 1] = src[so + 7];
  }
  return { positions, normals, uvs };
}

/**
 * Return a copy of `mesh` centered at the origin and scaled into `[-0.5, 0.5]`.
 * When `preserveAspect` is true, scales uniformly by the largest axis.
 */
export function normalizeMeshToUnitBox(
  mesh: ParsedRobloxMesh,
  preserveAspect = false,
): ParsedRobloxMesh {
  const out = cloneParsedRobloxMesh(mesh);
  const bounds = recomputeMeshAabb(out);
  const cx = bounds.min[0] + (bounds.max[0] - bounds.min[0]) * 0.5;
  const cy = bounds.min[1] + (bounds.max[1] - bounds.min[1]) * 0.5;
  const cz = bounds.min[2] + (bounds.max[2] - bounds.min[2]) * 0.5;
  const maxAxis = Math.max(bounds.size[0], bounds.size[1], bounds.size[2]) || 1;
  const sx = preserveAspect ? maxAxis : bounds.size[0] || 1;
  const sy = preserveAspect ? maxAxis : bounds.size[1] || 1;
  const sz = preserveAspect ? maxAxis : bounds.size[2] || 1;

  const verts = out.vertices;
  for (let i = 0; i < out.vertexCount && i * 8 + 2 < verts.length; i++) {
    const o = i * 8;
    verts[o] = (verts[o] - cx) / sx;
    verts[o + 1] = (verts[o + 1] - cy) / sy;
    verts[o + 2] = (verts[o + 2] - cz) / sz;
  }
  const updated = recomputeMeshAabb(out);
  out.min = updated.min;
  out.max = updated.max;
  out.size = updated.size;
  return out;
}

/**
 * Merge multiple static `ParsedRobloxMesh` instances into one indexed mesh with rebased
 * indices and tight combined AABB bounds. Returns `null` if empty or exceeding `MAX_WEBGL1_VERTICES`.
 */
export function mergeParsedRobloxMeshes(meshes: ParsedRobloxMesh[]): ParsedRobloxMesh | null {
  if (meshes.length === 0) return null;
  let totalVerts = 0;
  let totalFaces = 0;
  let allHaveTangents = true;
  let allHaveColors = true;

  for (let i = 0; i < meshes.length; i++) {
    const m = meshes[i];
    totalVerts += m.vertexCount;
    totalFaces += m.faceCount;
    if (totalVerts > MAX_WEBGL1_VERTICES || totalFaces > MAX_MESH_FACES) return null;
    if (!m.tangents || m.tangents.length < m.vertexCount * 4) allHaveTangents = false;
    if (!m.colors || m.colors.length < m.vertexCount * 4) allHaveColors = false;
  }
  if (totalVerts === 0 || totalFaces === 0) return null;

  const vertices = new Float32Array(totalVerts * 8);
  const indices = new Uint16Array(totalFaces * 3);
  const tangents = allHaveTangents ? new Float32Array(totalVerts * 4) : undefined;
  const colors = allHaveColors ? new Uint8Array(totalVerts * 4) : undefined;

  let vOffset = 0;
  let fOffset = 0;
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;

  for (let i = 0; i < meshes.length; i++) {
    const m = meshes[i];
    const vc = Math.min(m.vertexCount, Math.floor(m.vertices.length / 8));
    const fc = Math.min(m.faceCount, Math.floor(m.indices.length / 3));
    vertices.set(m.vertices.subarray(0, vc * 8), vOffset * 8);
    for (let v = 0; v < vc; v++) {
      const o = v * 8;
      const px = m.vertices[o], py = m.vertices[o + 1], pz = m.vertices[o + 2];
      if (px < minX) minX = px;
      if (py < minY) minY = py;
      if (pz < minZ) minZ = pz;
      if (px > maxX) maxX = px;
      if (py > maxY) maxY = py;
      if (pz > maxZ) maxZ = pz;
    }
    if (tangents && m.tangents) {
      tangents.set(m.tangents.subarray(0, vc * 4), vOffset * 4);
    }
    if (colors && m.colors) {
      colors.set(m.colors.subarray(0, vc * 4), vOffset * 4);
    }
    for (let f = 0; f < fc * 3; f++) {
      const idx = m.indices[f];
      indices[fOffset * 3 + f] = (idx < vc ? idx : 0) + vOffset;
    }
    vOffset += vc;
    fOffset += fc;
  }

  const out: ParsedRobloxMesh = {
    version: meshes[0].version,
    vertices,
    indices,
    vertexCount: totalVerts,
    faceCount: totalFaces,
    totalFaceCount: totalFaces,
    activeLodIndex: 0,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [maxX - minX || 1, maxY - minY || 1, maxZ - minZ || 1],
  };
  if (tangents) out.tangents = tangents;
  if (colors) out.colors = colors;
  return out;
}

function breakBoneParentCycles(bones: RobloxMeshBone[], field: 'parentIndex' | 'lodParentIndex'): void {
  const n = bones.length;
  // 0 = unvisited, 1 = visiting (on stack), 2 = verified acyclic
  const state = new Uint8Array(n);
  for (let i = 0; i < n; i++) {
    if (state[i] !== 0) continue;
    let cur = i;
    const trail: number[] = [];
    while (cur < n && state[cur] === 0) {
      state[cur] = 1;
      trail.push(cur);
      const next = bones[cur][field];
      if (next >= n) {
        bones[cur][field] = 0xffff;
        break;
      }
      if (state[next] === 1) {
        // Cycle detected: break back-edge cleanly
        bones[cur][field] = 0xffff;
        break;
      }
      cur = next;
    }
    for (let j = 0; j < trail.length; j++) {
      state[trail[j]] = 2;
    }
  }
}

function parseEnvelopesSection(
  bytes: Uint8Array,
  envelopesStart: number,
  numVerts: number,
): RobloxMeshEnvelopeData {
  const boneIndices = new Uint8Array(numVerts * 4);
  const boneWeights = new Uint8Array(numVerts * 4);
  for (let i = 0; i < numVerts; i++) {
    const src = envelopesStart + i * 8;
    const dst = i * 4;
    boneIndices[dst] = bytes[src];
    boneIndices[dst + 1] = bytes[src + 1];
    boneIndices[dst + 2] = bytes[src + 2];
    boneIndices[dst + 3] = bytes[src + 3];
    boneWeights[dst] = bytes[src + 4];
    boneWeights[dst + 1] = bytes[src + 5];
    boneWeights[dst + 2] = bytes[src + 6];
    boneWeights[dst + 3] = bytes[src + 7];
  }
  return { boneIndices, boneWeights };
}

function parseBonesSection(
  bytes: Uint8Array,
  dv: DataView,
  bonesStart: number,
  numBones: number,
  boneNamesStart: number,
  boneNamesBufferSize: number,
): RobloxMeshBone[] {
  const boneNamesEnd = boneNamesStart + boneNamesBufferSize;
  const bones = new Array<RobloxMeshBone>(numBones);
  for (let i = 0; i < numBones; i++) {
    const base = bonesStart + i * 60;
    const nameIndex = dv.getUint32(base, true);
    const rawParent = dv.getUint16(base + 4, true);
    const rawLodParent = dv.getUint16(base + 6, true);
    const parentIndex = rawParent < numBones && rawParent !== i ? rawParent : 0xffff;
    const lodParentIndex = rawLodParent < numBones && rawLodParent !== i ? rawLodParent : 0xffff;
    const culling = sanitizeFinite(dv.getFloat32(base + 8, true), 0);
    const r00 = sanitizeFinite(dv.getFloat32(base + 12, true), 1);
    const r01 = sanitizeFinite(dv.getFloat32(base + 16, true), 0);
    const r02 = sanitizeFinite(dv.getFloat32(base + 20, true), 0);
    const r10 = sanitizeFinite(dv.getFloat32(base + 24, true), 0);
    const r11 = sanitizeFinite(dv.getFloat32(base + 28, true), 1);
    const r12 = sanitizeFinite(dv.getFloat32(base + 32, true), 0);
    const r20 = sanitizeFinite(dv.getFloat32(base + 36, true), 0);
    const r21 = sanitizeFinite(dv.getFloat32(base + 40, true), 0);
    const r22 = sanitizeFinite(dv.getFloat32(base + 44, true), 1);
    const bx = sanitizeFinite(dv.getFloat32(base + 48, true), 0);
    const by = sanitizeFinite(dv.getFloat32(base + 52, true), 0);
    const bz = sanitizeFinite(dv.getFloat32(base + 56, true), 0);
    const name =
      nameIndex < boneNamesBufferSize
        ? readNullTerminatedString(bytes, boneNamesStart + nameIndex, boneNamesEnd)
        : '';
    bones[i] = {
      name,
      nameIndex,
      parentIndex,
      lodParentIndex,
      culling,
      rotation: [r00, r01, r02, r10, r11, r12, r20, r21, r22],
      position: [bx, by, bz],
    };
  }
  breakBoneParentCycles(bones, 'parentIndex');
  breakBoneParentCycles(bones, 'lodParentIndex');
  return bones;
}

function parseSubsetsSection(
  dv: DataView,
  subsetsStart: number,
  numSubsets: number,
  numFaces: number,
  numVerts: number,
  numBones: number,
): RobloxMeshSubset[] | null {
  const subsets = new Array<RobloxMeshSubset>(numSubsets);
  for (let i = 0; i < numSubsets; i++) {
    const base = subsetsStart + i * 72;
    const facesBegin = dv.getUint32(base, true);
    const facesLength = dv.getUint32(base + 4, true);
    const vertsBegin = dv.getUint32(base + 8, true);
    const vertsLength = dv.getUint32(base + 12, true);
    const rawBoneCount = dv.getUint32(base + 16, true);
    if (
      facesBegin + facesLength > numFaces ||
      vertsBegin + vertsLength > numVerts ||
      rawBoneCount > 26
    ) {
      return null;
    }
    const boneIndices = new Uint16Array(rawBoneCount);
    for (let b = 0; b < rawBoneCount; b++) {
      const boneIdx = dv.getUint16(base + 20 + b * 2, true);
      if (numBones > 0 && boneIdx >= numBones) return null;
      boneIndices[b] = boneIdx;
    }
    subsets[i] = {
      facesBegin,
      facesLength,
      vertsBegin,
      vertsLength,
      boneIndices,
    };
  }
  return subsets;
}

function sanitizeFinite(v: number, fallback = 0): number {
  return isFiniteFloat32(v) ? v : fallback;
}

function readNullTerminatedString(bytes: Uint8Array, start: number, end: number): string {
  if (start < 0 || start >= end) return '';
  let zero = start;
  while (zero < end && bytes[zero] !== 0) zero++;
  return UTF8_DECODER.decode(bytes.subarray(start, zero));
}

function readNullTerminatedStringList(bytes: Uint8Array, start: number, length: number): string[] {
  const out: string[] = [];
  const end = start + length;
  let pos = start;
  while (pos < end) {
    let zero = pos;
    while (zero < end && bytes[zero] !== 0) zero++;
    if (zero > pos) {
      out.push(UTF8_DECODER.decode(bytes.subarray(pos, zero)));
    }
    pos = zero + 1;
  }
  return out;
}

function parseFacsMatrix(
  dv: DataView,
  offset: number,
  end: number,
): { matrix: RobloxMeshFacsMatrix; nextOffset: number } | null {
  if (offset + 10 > end) return null;
  const format = dv.getUint16(offset, true);
  const rows = dv.getUint32(offset + 2, true);
  const cols = dv.getUint32(offset + 6, true);
  const count = rows * cols;
  if (!Number.isSafeInteger(count) || count < 0 || count > MAX_FACS_MATRIX_ELEMS) {
    return null;
  }

  let cursor = offset + 10;
  if (format === 1) {
    const byteLen = count * 4;
    if (cursor + byteLen > end) return null;
    const values = new Float32Array(count);
    for (let i = 0; i < count; i++) {
      values[i] = sanitizeFinite(dv.getFloat32(cursor + i * 4, true), 0);
    }
    return { matrix: { format, rows, cols, values }, nextOffset: cursor + byteLen };
  }

  if (format === 2) {
    const byteLen = 8 + count * 2;
    if (cursor + byteLen > end) return null;
    const minVal = sanitizeFinite(dv.getFloat32(cursor, true), 0);
    const maxVal = sanitizeFinite(dv.getFloat32(cursor + 4, true), 0);
    cursor += 8;
    const values = new Float32Array(count);
    for (let i = 0; i < count; i++) {
      const q = dv.getUint16(cursor + i * 2, true);
      const t = q / 65535;
      // Convex combination avoids Infinity overflow when maxVal - minVal > FLOAT32_MAX
      const v = minVal * (1 - t) + maxVal * t;
      values[i] = sanitizeFinite(v, minVal);
    }
    return { matrix: { format, rows, cols, values }, nextOffset: cursor + count * 2 };
  }

  return null;
}

function parseFacsData(
  bytes: Uint8Array,
  dv: DataView,
  start: number,
  size: number,
  format: number,
): RobloxMeshFacsData | null {
  if (size === 0) return null;
  if (size > MAX_FACS_BYTES || start + size > bytes.byteLength) return null;

  if (format === 1 && size < 24) return null;
  if (format !== 1) {
    return {
      format,
      byteLength: size,
      faceBoneNames: [],
      faceControlNames: [],
      quantizedTransforms: null,
      twoPoseCorrectives: new Uint16Array(0),
      threePoseCorrectives: new Uint16Array(0),
    };
  }

  const faceBoneNamesSize = dv.getUint32(start, true);
  const faceControlNamesSize = dv.getUint32(start + 4, true);
  const qLo = dv.getUint32(start + 8, true);
  const qHi = dv.getUint32(start + 12, true);
  const quantizedSize = qHi * 0x100000000 + qLo;
  const twoPoseSize = dv.getUint32(start + 16, true);
  const threePoseSize = dv.getUint32(start + 20, true);

  if (
    !Number.isSafeInteger(quantizedSize) ||
    twoPoseSize % 4 !== 0 ||
    threePoseSize % 6 !== 0
  ) {
    return null;
  }

  const totalDeclared =
    24 + faceBoneNamesSize + faceControlNamesSize + quantizedSize + twoPoseSize + threePoseSize;
  if (totalDeclared > size) return null;

  let cursor = start + 24;
  const faceBoneNames = readNullTerminatedStringList(bytes, cursor, faceBoneNamesSize);
  cursor += faceBoneNamesSize;

  const faceControlNames = readNullTerminatedStringList(bytes, cursor, faceControlNamesSize);
  cursor += faceControlNamesSize;

  let quantizedTransforms: RobloxMeshFacsData['quantizedTransforms'] = null;
  if (quantizedSize > 0) {
    const qEnd = cursor + quantizedSize;
    let qCursor = cursor;
    const px = parseFacsMatrix(dv, qCursor, qEnd);
    if (!px) return null;
    qCursor = px.nextOffset;
    const py = parseFacsMatrix(dv, qCursor, qEnd);
    if (!py) return null;
    qCursor = py.nextOffset;
    const pz = parseFacsMatrix(dv, qCursor, qEnd);
    if (!pz) return null;
    qCursor = pz.nextOffset;
    const rx = parseFacsMatrix(dv, qCursor, qEnd);
    if (!rx) return null;
    qCursor = rx.nextOffset;
    const ry = parseFacsMatrix(dv, qCursor, qEnd);
    if (!ry) return null;
    qCursor = ry.nextOffset;
    const rz = parseFacsMatrix(dv, qCursor, qEnd);
    if (!rz) return null;
    quantizedTransforms = {
      px: px.matrix,
      py: py.matrix,
      pz: pz.matrix,
      rx: rx.matrix,
      ry: ry.matrix,
      rz: rz.matrix,
    };
  }
  cursor += quantizedSize;

  const twoPoseCount = twoPoseSize >>> 1;
  const twoPoseCorrectives = new Uint16Array(twoPoseCount);
  for (let i = 0; i < twoPoseCount; i++) {
    twoPoseCorrectives[i] = dv.getUint16(cursor + i * 2, true);
  }
  cursor += twoPoseSize;

  const threePoseCount = threePoseSize >>> 1;
  const threePoseCorrectives = new Uint16Array(threePoseCount);
  for (let i = 0; i < threePoseCount; i++) {
    threePoseCorrectives[i] = dv.getUint16(cursor + i * 2, true);
  }

  return {
    format,
    byteLength: size,
    faceBoneNames,
    faceControlNames,
    quantizedTransforms,
    twoPoseCorrectives,
    threePoseCorrectives,
  };
}

export function evaluateFacsBoneTransforms(
  facs: RobloxMeshFacsData,
  controlWeights: Record<string, number>,
): RobloxFacsBonePose[] {
  const qt = facs.quantizedTransforms;
  const boneCount = facs.faceBoneNames.length;
  if (!qt || boneCount === 0) return [];

  const baseCount = facs.faceControlNames.length;
  const twoCount = facs.twoPoseCorrectives.length >>> 1;
  const threeCount = Math.floor(facs.threePoseCorrectives.length / 3);
  const totalCols = baseCount + twoCount + threeCount;
  const weights = new Float32Array(totalCols);

  for (let i = 0; i < baseCount; i++) {
    const raw = controlWeights[facs.faceControlNames[i]];
    if (typeof raw === 'number' && Number.isFinite(raw)) {
      weights[i] = raw < 0 ? 0 : raw > 1 ? 1 : raw;
    }
  }
  for (let i = 0; i < twoCount; i++) {
    const a = facs.twoPoseCorrectives[i * 2];
    const b = facs.twoPoseCorrectives[i * 2 + 1];
    const wa = a < baseCount ? weights[a] : 0;
    const wb = b < baseCount ? weights[b] : 0;
    weights[baseCount + i] = wa < wb ? wa : wb;
  }
  for (let i = 0; i < threeCount; i++) {
    const a = facs.threePoseCorrectives[i * 3];
    const b = facs.threePoseCorrectives[i * 3 + 1];
    const c = facs.threePoseCorrectives[i * 3 + 2];
    const wa = a < baseCount ? weights[a] : 0;
    const wb = b < baseCount ? weights[b] : 0;
    const wc = c < baseCount ? weights[c] : 0;
    const m = wa < wb ? wa : wb;
    weights[baseCount + twoCount + i] = m < wc ? m : wc;
  }

  const evalRow = (mat: RobloxMeshFacsMatrix, row: number): number => {
    if (row >= mat.rows || mat.cols === 0) return 0;
    const cols = Math.min(mat.cols, totalCols);
    const rowOff = row * mat.cols;
    let sum = 0;
    for (let c = 0; c < cols; c++) {
      const w = weights[c];
      if (w !== 0) sum += mat.values[rowOff + c] * w;
    }
    return Number.isFinite(sum) ? sum : 0;
  };

  const poses: RobloxFacsBonePose[] = new Array(boneCount);
  for (let b = 0; b < boneCount; b++) {
    poses[b] = {
      boneName: facs.faceBoneNames[b],
      position: [evalRow(qt.px, b), evalRow(qt.py, b), evalRow(qt.pz, b)],
      rotationDeg: [evalRow(qt.rx, b), evalRow(qt.ry, b), evalRow(qt.rz, b)],
    };
  }
  return poses;
}

/**
 * Parse a Roblox ASCII `.mesh` buffer (version 1.00 / 1.01).
 * `version 1.00` vertices are authored at 2x scale in Roblox's legacy format.
 */
function parseRobloxMeshV1(
  text: string,
  version: string,
  normalize: boolean,
  flipV = true,
): ParsedRobloxMesh | null {
  const nl = text.indexOf('\n');
  if (nl < 0) return null;
  const nl2 = text.indexOf('\n', nl + 1);
  if (nl2 < 0) return null;

  const faceLine = text.slice(nl + 1, nl2).trim();
  if (!/^\d+$/.test(faceLine)) return null;
  const numFaces = Number(faceLine);
  if (!Number.isSafeInteger(numFaces) || numFaces <= 0) return null;

  const numVerts = numFaces * 3;
  // Cap for WebGL1 UNSIGNED_SHORT index buffer
  if (numVerts > MAX_WEBGL1_VERTICES) return null;

  const scaleFactor = version === '1.00' ? 0.5 : 1.0;
  const vertices = new Float32Array(numVerts * 8);
  const indices = new Uint16Array(numVerts);
  let missingNormalsMask: Uint8Array | null = null;

  const tripletRe = /\[([^\[\]]+)\]/g;
  tripletRe.lastIndex = nl2 + 1;

  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let i = 0; i < numVerts; i++) {
    const mp = tripletRe.exec(text);
    const mn = tripletRe.exec(text);
    const mt = tripletRe.exec(text);
    if (!mp || !mn || !mt) return null;

    const p = mp[1].split(',');
    const n = mn[1].split(',');
    const uv = mt[1].split(',');
    if (p.length !== 3 || n.length !== 3 || uv.length < 2 || uv.length > 3) return null;

    const px = parseStrictAsciiFloat(p[0]) * scaleFactor;
    const py = parseStrictAsciiFloat(p[1]) * scaleFactor;
    const pz = parseStrictAsciiFloat(p[2]) * scaleFactor;
    const nx = parseStrictAsciiFloat(n[0]);
    const ny = parseStrictAsciiFloat(n[1]);
    const nz = parseStrictAsciiFloat(n[2]);
    const u = parseStrictAsciiFloat(uv[0]);
    const vRaw = parseStrictAsciiFloat(uv[1]);
    const v = Number.isFinite(vRaw) ? (flipV ? 1.0 - vRaw : vRaw) : 0;

    if (!isFiniteFloat32(px) || !isFiniteFloat32(py) || !isFiniteFloat32(pz)) return null;

    if (px < minX) minX = px;
    if (py < minY) minY = py;
    if (pz < minZ) minZ = pz;
    if (px > maxX) maxX = px;
    if (py > maxY) maxY = py;
    if (pz > maxZ) maxZ = pz;

    const unitN = tryNormalizeNormal(nx, ny, nz);
    const dst = i * 8;
    vertices[dst] = px;
    vertices[dst + 1] = py;
    vertices[dst + 2] = pz;
    if (unitN) {
      vertices[dst + 3] = unitN[0];
      vertices[dst + 4] = unitN[1];
      vertices[dst + 5] = unitN[2];
    } else {
      if (!missingNormalsMask) missingNormalsMask = new Uint8Array(numVerts);
      missingNormalsMask[i] = 1;
      vertices[dst + 3] = 0;
      vertices[dst + 4] = 1;
      vertices[dst + 5] = 0;
    }
    vertices[dst + 6] = sanitizeFinite(u, 0);
    vertices[dst + 7] = sanitizeFinite(v, 0);
    indices[i] = i;
  }

  if (missingNormalsMask) {
    recomputeDegenerateNormals(vertices, indices, missingNormalsMask);
  }

  const rawSizeX = maxX - minX;
  const rawSizeY = maxY - minY;
  const rawSizeZ = maxZ - minZ;
  if (!Number.isFinite(rawSizeX) || !Number.isFinite(rawSizeY) || !Number.isFinite(rawSizeZ)) {
    return null;
  }

  const sizeX = rawSizeX || 1;
  const sizeY = rawSizeY || 1;
  const sizeZ = rawSizeZ || 1;

  if (normalize) {
    const cx = minX + rawSizeX * 0.5;
    const cy = minY + rawSizeY * 0.5;
    const cz = minZ + rawSizeZ * 0.5;
    for (let i = 0; i < numVerts; i++) {
      const dst = i * 8;
      vertices[dst] = (vertices[dst] - cx) / sizeX;
      vertices[dst + 1] = (vertices[dst + 1] - cy) / sizeY;
      vertices[dst + 2] = (vertices[dst + 2] - cz) / sizeZ;
    }
  }

  return {
    version,
    vertices,
    indices,
    vertexCount: numVerts,
    faceCount: numFaces,
    totalFaceCount: numFaces,
    activeLodIndex: 0,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [sizeX, sizeY, sizeZ],
  };
}

function selectLodRange(
  parsedLods: Uint32Array,
  requestedLodIndex: number,
  numFaces: number,
): { start: number; count: number; lodIndex: number } | null {
  const numLevels = parsedLods.length - 1;
  if (numLevels <= 0) return null;
  const clamped = Math.min(requestedLodIndex, numLevels - 1);
  const s = parsedLods[clamped];
  const e = parsedLods[clamped + 1];
  if (e > s && e <= numFaces) {
    return { start: s, count: e - s, lodIndex: clamped };
  }
  // Requested LOD is empty: fall back to the first non-empty LOD instead of concatenating all LODs
  for (let i = 0; i < numLevels; i++) {
    const ls = parsedLods[i];
    const le = parsedLods[i + 1];
    if (le > ls && le <= numFaces) {
      return { start: ls, count: le - ls, lodIndex: i };
    }
  }
  return null;
}

export function inspectRobloxMeshHeader(
  input: ArrayBuffer | ArrayBufferView,
): RobloxMeshHeaderInfo | null {
  let bytes: Uint8Array;
  let dv: DataView;
  if (input instanceof ArrayBuffer) {
    if (input.byteLength < 12) return null;
    bytes = new Uint8Array(input);
    dv = new DataView(input);
  } else if (ArrayBuffer.isView(input)) {
    if (input.byteLength < 12) return null;
    bytes = new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
    dv = new DataView(input.buffer, input.byteOffset, input.byteLength);
  } else {
    return null;
  }

  const byteLength = bytes.byteLength;
  const headerStart =
    byteLength >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf ? 3 : 0;

  let lineEnd = -1;
  const maxHeaderScan = Math.min(byteLength, headerStart + 32);
  for (let i = headerStart; i < maxHeaderScan; i++) {
    if (bytes[i] === 0x0a) {
      lineEnd = i;
      break;
    }
  }
  if (lineEnd < 0) return null;

  let versionLine = '';
  for (let i = headerStart; i < lineEnd; i++) {
    if (bytes[i] !== 0x0d) versionLine += String.fromCharCode(bytes[i]);
  }
  versionLine = versionLine.trim();

  if (/^version\s+(1\.00|1\.01)$/.test(versionLine)) {
    const version = versionLine.replace(/^version\s+/, '');
    const nl2Start = lineEnd + 1;
    let nl2 = -1;
    const scanEnd = Math.min(byteLength, nl2Start + 32);
    for (let i = nl2Start; i < scanEnd; i++) {
      if (bytes[i] === 0x0a) {
        nl2 = i;
        break;
      }
    }
    if (nl2 < 0) return null;
    let faceStr = '';
    for (let i = nl2Start; i < nl2; i++) {
      if (bytes[i] !== 0x0d) faceStr += String.fromCharCode(bytes[i]);
    }
    faceStr = faceStr.trim();
    if (!/^\d+$/.test(faceStr)) return null;
    const faceCount = Number(faceStr);
    if (!Number.isSafeInteger(faceCount) || faceCount <= 0) return null;
    return {
      version,
      format: 'ascii',
      vertexCount: faceCount * 3,
      faceCount,
      lodCount: 1,
      boneCount: 0,
      subsetCount: 0,
      hasFacs: false,
    };
  }

  if (/^version\s+(6\.00|7\.00)$/.test(versionLine)) {
    const version = versionLine.replace(/^version\s+/, '');
    let cursor = lineEnd + 1;
    let chunkCount = 0;
    const chunks: string[] = [];
    let vertexCount = 0;
    let faceCount = 0;
    let lodCount = 1;
    let boneCount = 0;
    let subsetCount = 0;
    let hasFacs = false;

    let hasCoreMesh = false;
    let hasLods = false;
    let hasSkinning = false;
    let hasFacsChunk = false;
    while (cursor < byteLength) {
      if (++chunkCount > 256 || cursor + 16 > byteLength) return null;
      let typeName = '';
      for (let i = 0; i < 8; i++) {
        const ch = bytes[cursor + i];
        if (ch === 0) break;
        typeName += String.fromCharCode(ch);
      }
      typeName = typeName.trim();
      const chunkVersion = dv.getUint32(cursor + 8, true);
      const chunkSize = dv.getUint32(cursor + 12, true);
      const payloadStart = cursor + 16;
      const payloadEnd = payloadStart + chunkSize;
      if (!Number.isSafeInteger(payloadEnd) || payloadEnd > byteLength) return null;
      chunks.push(typeName);

      if (typeName === 'COREMESH' && chunkVersion === 1 && chunkSize >= 8) {
        if (hasCoreMesh) return null;
        hasCoreMesh = true;
        vertexCount = dv.getUint32(payloadStart, true);
        const fOff = payloadStart + 4 + vertexCount * 40;
        if (Number.isSafeInteger(fOff) && fOff + 4 <= payloadEnd) {
          faceCount = dv.getUint32(fOff, true);
        }
      } else if (typeName === 'LODS' && chunkVersion === 1 && chunkSize >= 7) {
        if (hasLods) return null;
        hasLods = true;
        const numLods = dv.getUint32(payloadStart + 3, true);
        if (numLods >= 2) lodCount = numLods - 1;
      } else if (typeName === 'SKINNING' && chunkVersion === 1 && chunkSize >= 16) {
        if (hasSkinning) return null;
        hasSkinning = true;
        const numSkin = dv.getUint32(payloadStart, true);
        const bOff = payloadStart + 4 + numSkin * 8;
        if (Number.isSafeInteger(bOff) && bOff + 4 <= payloadEnd) {
          boneCount = dv.getUint32(bOff, true);
          const nOff = bOff + 4 + boneCount * 60;
          if (Number.isSafeInteger(nOff) && nOff + 4 <= payloadEnd) {
            const nameLen = dv.getUint32(nOff, true);
            const sOff = nOff + 4 + nameLen;
            if (Number.isSafeInteger(sOff) && sOff + 4 <= payloadEnd) {
              subsetCount = dv.getUint32(sOff, true);
            }
          }
        }
      } else if (typeName === 'FACS' && chunkVersion === 1 && chunkSize >= 4) {
        if (hasFacsChunk) return null;
        hasFacsChunk = true;
        hasFacs = dv.getUint32(payloadStart, true) > 0;
      }

      cursor = payloadEnd;
    }

    if (!hasCoreMesh) return null;

    return {
      version,
      format: 'chunked',
      vertexCount,
      faceCount,
      lodCount,
      boneCount,
      subsetCount,
      hasFacs,
      chunks,
    };
  }

  if (!/^version\s+(2\.00|3\.00|3\.01|4\.00|4\.01|5\.00|5\.01)$/.test(versionLine)) {
    return null;
  }
  const version = versionLine.replace(/^version\s+/, '');
  const major = version.charCodeAt(0) - 48;
  const offset = lineEnd + 1;
  if (offset + 12 > byteLength) return null;
  const headerSize = dv.getUint16(offset, true);
  if (headerSize < 12 || offset + headerSize > byteLength) return null;

  if (major === 2) {
    return {
      version,
      format: 'binary',
      vertexCount: dv.getUint32(offset + 4, true),
      faceCount: dv.getUint32(offset + 8, true),
      lodCount: 1,
      boneCount: 0,
      subsetCount: 0,
      hasFacs: false,
    };
  }
  if (major === 3) {
    if (headerSize < 16) return null;
    const numLods = dv.getUint16(offset + 6, true);
    return {
      version,
      format: 'binary',
      vertexCount: dv.getUint32(offset + 8, true),
      faceCount: dv.getUint32(offset + 12, true),
      lodCount: numLods >= 2 ? numLods - 1 : 1,
      boneCount: 0,
      subsetCount: 0,
      hasFacs: false,
    };
  }
  const minHeader = major === 5 ? 32 : 24;
  if (headerSize < minHeader) return null;
  const numLods = dv.getUint16(offset + 12, true);
  const facsSize = major === 5 ? dv.getUint32(offset + 28, true) : 0;
  return {
    version,
    format: 'binary',
    vertexCount: dv.getUint32(offset + 4, true),
    faceCount: dv.getUint32(offset + 8, true),
    lodCount: numLods >= 2 ? numLods - 1 : 1,
    boneCount: dv.getUint16(offset + 14, true),
    subsetCount: dv.getUint16(offset + 20, true),
    hasFacs: facsSize > 0,
  };
}

function parseBinaryVertices(
  bytes: Uint8Array,
  dv: DataView,
  vertsStart: number,
  numVerts: number,
  vertexSize: number,
  flipV = false,
): {
  vertices: Float32Array;
  tangents?: Float32Array;
  colors?: Uint8Array;
  missingNormalsMask: Uint8Array | null;
  min: [number, number, number];
  max: [number, number, number];
} | null {
  const hasTangentsSlot = vertexSize >= 36;
  const hasColors = vertexSize >= 40;
  const vertices = new Float32Array(numVerts * 8);
  const tangents = hasTangentsSlot ? new Float32Array(numVerts * 4) : undefined;
  const colors = hasColors ? new Uint8Array(numVerts * 4) : undefined;
  let hasAuthoredTangents = false;
  let hasAuthoredColors = false;
  let missingNormalsMask: Uint8Array | null = null;

  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let i = 0; i < numVerts; i++) {
    const base = vertsStart + i * vertexSize;
    const px = dv.getFloat32(base, true);
    const py = dv.getFloat32(base + 4, true);
    const pz = dv.getFloat32(base + 8, true);
    const nx = dv.getFloat32(base + 12, true);
    const ny = dv.getFloat32(base + 16, true);
    const nz = dv.getFloat32(base + 20, true);
    const u = dv.getFloat32(base + 24, true);
    const vRaw = dv.getFloat32(base + 28, true);
    const v = Number.isFinite(vRaw) ? (flipV ? 1.0 - vRaw : vRaw) : 0;

    if (!isFiniteFloat32(px) || !isFiniteFloat32(py) || !isFiniteFloat32(pz)) {
      return null;
    }

    if (px < minX) minX = px;
    if (py < minY) minY = py;
    if (pz < minZ) minZ = pz;
    if (px > maxX) maxX = px;
    if (py > maxY) maxY = py;
    if (pz > maxZ) maxZ = pz;

    const unitN = tryNormalizeNormal(nx, ny, nz);
    const snx = unitN ? unitN[0] : 0;
    const sny = unitN ? unitN[1] : 1;
    const snz = unitN ? unitN[2] : 0;
    if (!unitN) {
      if (!missingNormalsMask) missingNormalsMask = new Uint8Array(numVerts);
      missingNormalsMask[i] = 1;
    }

    const dst = i * 8;
    vertices[dst] = px;
    vertices[dst + 1] = py;
    vertices[dst + 2] = pz;
    vertices[dst + 3] = snx;
    vertices[dst + 4] = sny;
    vertices[dst + 5] = snz;
    vertices[dst + 6] = sanitizeFinite(u, 0);
    vertices[dst + 7] = sanitizeFinite(v, 0);

    if (tangents) {
      const tDst = i * 4;
      const b0 = bytes[base + 32];
      const b1 = bytes[base + 33];
      const b2 = bytes[base + 34];
      const b3 = bytes[base + 35];
      if (b0 === 0 && b1 === 0 && b2 === 0 && b3 === 0) {
        const [ox, oy, oz] = orthogonalTangent(snx, sny, snz);
        tangents[tDst] = ox;
        tangents[tDst + 1] = oy;
        tangents[tDst + 2] = oz;
        tangents[tDst + 3] = 1;
      } else {
        hasAuthoredTangents = true;
        // Roblox binary meshes store tangent XYZ as uint8 [0..254] centered at 127,
        // and handedness sign as 0 (-1) or 254 (+1).
        const tx = (b0 - 127) / 127;
        const ty = (b1 - 127) / 127;
        const tz = (b2 - 127) / 127;
        const ts = b3 < 127 ? -1 : 1;
        const tLen = Math.hypot(tx, ty, tz);
        if (tLen > 1e-6 && Number.isFinite(tLen)) {
          tangents[tDst] = tx / tLen;
          tangents[tDst + 1] = ty / tLen;
          tangents[tDst + 2] = tz / tLen;
        } else {
          const [ox, oy, oz] = orthogonalTangent(snx, sny, snz);
          tangents[tDst] = ox;
          tangents[tDst + 1] = oy;
          tangents[tDst + 2] = oz;
        }
        tangents[tDst + 3] = ts;
      }
    }

    if (colors) {
      const cDst = i * 4;
      const r = bytes[base + 36];
      const g = bytes[base + 37];
      const b = bytes[base + 38];
      const a = bytes[base + 39];
      colors[cDst] = r;
      colors[cDst + 1] = g;
      colors[cDst + 2] = b;
      colors[cDst + 3] = a;
      if (r !== 0 || g !== 0 || b !== 0 || a !== 0) {
        hasAuthoredColors = true;
      }
    }
  }

  return {
    vertices,
    tangents: hasAuthoredTangents ? tangents : undefined,
    colors: hasAuthoredColors ? colors : undefined,
    missingNormalsMask,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
  };
}

function parseRobloxMeshChunked(
  bytes: Uint8Array,
  dv: DataView,
  startOffset: number,
  version: string,
  normalize: boolean,
  requestedLodIndex: number,
  flipV: boolean,
): ParsedRobloxMesh | null {
  const byteLength = bytes.byteLength;
  let cursor = startOffset;
  let chunkCount = 0;

  let coreMeshOffset = -1;
  let coreMeshSize = 0;
  let lodsOffset = -1;
  let lodsSize = 0;
  let skinningOffset = -1;
  let skinningSize = 0;
  let facsOffset = -1;
  let facsSize = 0;

  while (cursor < byteLength) {
    if (++chunkCount > 256) return null;
    if (cursor + 16 > byteLength) return null;
    let typeName = '';
    for (let i = 0; i < 8; i++) {
      const ch = bytes[cursor + i];
      if (ch === 0) break;
      typeName += String.fromCharCode(ch);
    }
    typeName = typeName.trim();
    const chunkVersion = dv.getUint32(cursor + 8, true);
    const chunkSize = dv.getUint32(cursor + 12, true);
    const payloadStart = cursor + 16;
    const payloadEnd = payloadStart + chunkSize;
    if (!Number.isSafeInteger(payloadEnd) || payloadEnd > byteLength) return null;

    if (typeName === 'COREMESH') {
      if (chunkVersion !== 1 || coreMeshOffset >= 0) return null; // version 2 is Draco-compressed; duplicate invalid
      coreMeshOffset = payloadStart;
      coreMeshSize = chunkSize;
    } else if (typeName === 'LODS' && chunkVersion === 1) {
      if (lodsOffset >= 0) return null;
      lodsOffset = payloadStart;
      lodsSize = chunkSize;
    } else if (typeName === 'SKINNING' && chunkVersion === 1) {
      if (skinningOffset >= 0) return null;
      skinningOffset = payloadStart;
      skinningSize = chunkSize;
    } else if (typeName === 'FACS' && chunkVersion === 1) {
      if (facsOffset >= 0) return null;
      facsOffset = payloadStart;
      facsSize = chunkSize;
    }

    cursor = payloadEnd;
  }

  if (coreMeshOffset < 0 || coreMeshSize < 8) return null;

  const coreEnd = coreMeshOffset + coreMeshSize;
  const numVerts = dv.getUint32(coreMeshOffset, true);
  if (numVerts === 0 || numVerts > MAX_WEBGL1_VERTICES) return null;
  const vertsStart = coreMeshOffset + 4;
  const vertsByteLen = numVerts * 40;
  const numFacesOffset = vertsStart + vertsByteLen;
  if (!Number.isSafeInteger(numFacesOffset) || numFacesOffset + 4 > coreEnd) return null;

  const numFaces = dv.getUint32(numFacesOffset, true);
  if (numFaces === 0 || numFaces > MAX_MESH_FACES) return null;
  const facesStart = numFacesOffset + 4;
  const facesByteLen = numFaces * 12;
  if (!Number.isSafeInteger(facesByteLen) || facesStart + facesByteLen > coreEnd) return null;

  const vertData = parseBinaryVertices(bytes, dv, vertsStart, numVerts, 40, flipV);
  if (!vertData) return null;

  let lodOffsets: Uint32Array | undefined;
  let lodType: number | undefined;
  let numHighQualityLODs: number | undefined;
  let faceStart = 0;
  let activeFaceCount = numFaces;
  let activeLodIndex = 0;

  if (lodsOffset >= 0) {
    if (lodsSize < 7) return null;
    lodType = dv.getUint16(lodsOffset, true);
    numHighQualityLODs = dv.getUint8(lodsOffset + 2);
    const numLodOffsets = dv.getUint32(lodsOffset + 3, true);
    if (numLodOffsets > MAX_LOD_OFFSETS || 7 + numLodOffsets * 4 > lodsSize) return null;
    if (numLodOffsets >= 2) {
      const parsedLods = new Uint32Array(numLodOffsets);
      for (let i = 0; i < numLodOffsets; i++) {
        const val = dv.getUint32(lodsOffset + 7 + i * 4, true);
        if (val > numFaces || (i > 0 && val < parsedLods[i - 1])) {
          return null;
        }
        parsedLods[i] = val;
      }
      lodOffsets = parsedLods;
      const sel = selectLodRange(parsedLods, requestedLodIndex, numFaces);
      if (sel) {
        faceStart = sel.start;
        activeFaceCount = sel.count;
        activeLodIndex = sel.lodIndex;
      }
    }
  }

  const indices = new Uint16Array(activeFaceCount * 3);
  for (let i = 0; i < activeFaceCount; i++) {
    const base = facesStart + (faceStart + i) * 12;
    const a = dv.getUint32(base, true);
    const b = dv.getUint32(base + 4, true);
    const c = dv.getUint32(base + 8, true);
    if (a >= numVerts || b >= numVerts || c >= numVerts) return null;
    const dst = i * 3;
    indices[dst] = a;
    indices[dst + 1] = b;
    indices[dst + 2] = c;
  }

  if (vertData.missingNormalsMask) {
    recomputeDegenerateNormals(vertData.vertices, indices, vertData.missingNormalsMask);
  }

  const [minX, minY, minZ] = vertData.min;
  const [maxX, maxY, maxZ] = vertData.max;
  const rawSizeX = maxX - minX;
  const rawSizeY = maxY - minY;
  const rawSizeZ = maxZ - minZ;
  if (!Number.isFinite(rawSizeX) || !Number.isFinite(rawSizeY) || !Number.isFinite(rawSizeZ)) {
    return null;
  }
  const sizeX = rawSizeX || 1;
  const sizeY = rawSizeY || 1;
  const sizeZ = rawSizeZ || 1;

  if (normalize) {
    const cx = minX + rawSizeX * 0.5;
    const cy = minY + rawSizeY * 0.5;
    const cz = minZ + rawSizeZ * 0.5;
    for (let i = 0; i < numVerts; i++) {
      const dst = i * 8;
      vertData.vertices[dst] = (vertData.vertices[dst] - cx) / sizeX;
      vertData.vertices[dst + 1] = (vertData.vertices[dst + 1] - cy) / sizeY;
      vertData.vertices[dst + 2] = (vertData.vertices[dst + 2] - cz) / sizeZ;
    }
  }

  let envelopes: RobloxMeshEnvelopeData | undefined;
  let bones: RobloxMeshBone[] | undefined;
  let subsets: RobloxMeshSubset[] | undefined;

  if (skinningOffset >= 0) {
    const skinEnd = skinningOffset + skinningSize;
    let sCursor = skinningOffset;
    if (sCursor + 4 > skinEnd) return null;
    const numSkinnings = dv.getUint32(sCursor, true);
    sCursor += 4;
    if (numSkinnings !== 0 && numSkinnings !== numVerts) return null;
    const envBytes = numSkinnings * 8;
    if (sCursor + envBytes > skinEnd) return null;
    if (numSkinnings > 0) {
      envelopes = parseEnvelopesSection(bytes, sCursor, numSkinnings);
    }
    sCursor += envBytes;

    if (sCursor + 4 > skinEnd) return null;
    const numBones = dv.getUint32(sCursor, true);
    sCursor += 4;
    if (numBones > MAX_BONES) return null;
    const bonesBytes = numBones * 60;
    const bonesStart = sCursor;
    if (sCursor + bonesBytes + 4 > skinEnd) return null;
    sCursor += bonesBytes;

    const nameTableSize = dv.getUint32(sCursor, true);
    sCursor += 4;
    if (nameTableSize > MAX_BONE_NAMES_BYTES || sCursor + nameTableSize + 4 > skinEnd) return null;
    const boneNamesStart = sCursor;
    sCursor += nameTableSize;

    if (numBones > 0) {
      bones = parseBonesSection(bytes, dv, bonesStart, numBones, boneNamesStart, nameTableSize);
    }

    const numSubsets = dv.getUint32(sCursor, true);
    sCursor += 4;
    if (numSubsets > MAX_SUBSETS || sCursor + numSubsets * 72 > skinEnd) return null;
    if (numSubsets > 0) {
      const parsedSubsets = parseSubsetsSection(dv, sCursor, numSubsets, numFaces, numVerts, numBones);
      if (!parsedSubsets) return null;
      subsets = parsedSubsets;
    }
  }

  let facs: RobloxMeshFacsData | undefined;
  if (facsOffset >= 0) {
    if (facsSize < 4) return null;
    const declaredFacsSize = dv.getUint32(facsOffset, true);
    if (declaredFacsSize > MAX_FACS_BYTES || 4 + declaredFacsSize > facsSize) return null;
    if (declaredFacsSize > 0) {
      const parsedFacs = parseFacsData(bytes, dv, facsOffset + 4, declaredFacsSize, 1);
      if (!parsedFacs) return null;
      facs = parsedFacs;
    }
  }

  const result: ParsedRobloxMesh = {
    version,
    vertices: vertData.vertices,
    indices,
    vertexCount: numVerts,
    faceCount: activeFaceCount,
    totalFaceCount: numFaces,
    activeLodIndex,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [sizeX, sizeY, sizeZ],
  };

  if (vertData.tangents) result.tangents = vertData.tangents;
  if (vertData.colors) result.colors = vertData.colors;
  if (lodOffsets) result.lodOffsets = lodOffsets;
  if (lodType !== undefined) result.lodType = lodType;
  if (numHighQualityLODs !== undefined) result.numHighQualityLODs = numHighQualityLODs;
  if (envelopes) result.envelopes = envelopes;
  if (bones) result.bones = bones;
  if (subsets) result.subsets = subsets;
  if (facs) result.facs = facs;

  return result;
}

/**
 * Parse a Roblox `.mesh` buffer (version 1.00, 1.01, 2.00, 3.00, 3.01, 4.00, 4.01, 5.00, 5.01, 6.00, 7.00).
 * Positions are normalized into [-0.5, 0.5] when `normalize = true` (body parts).
 */
export function parseRobloxMesh(
  input: ArrayBuffer | ArrayBufferView,
  normalizeOrOptions: boolean | ParseRobloxMeshOptions = true,
): ParsedRobloxMesh | null {
  const normalize =
    typeof normalizeOrOptions === 'boolean'
      ? normalizeOrOptions
      : normalizeOrOptions?.normalize !== false;
  const requestedLodIndex =
    typeof normalizeOrOptions === 'object' && normalizeOrOptions !== null
      ? (normalizeOrOptions.lodIndex ?? 0)
      : 0;
  const explicitFlipV =
    typeof normalizeOrOptions === 'object' && normalizeOrOptions !== null
      ? normalizeOrOptions.flipV
      : undefined;
  if (!Number.isInteger(requestedLodIndex) || requestedLodIndex < 0) return null;

  let bytes: Uint8Array;
  let dv: DataView;

  if (input instanceof ArrayBuffer) {
    if (input.byteLength < 25) return null;
    bytes = new Uint8Array(input);
    dv = new DataView(input);
  } else if (ArrayBuffer.isView(input)) {
    if (input.byteLength < 25) return null;
    bytes = new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
    dv = new DataView(input.buffer, input.byteOffset, input.byteLength);
  } else {
    return null;
  }

  const byteLength = bytes.byteLength;
  const headerStart =
    byteLength >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf ? 3 : 0;

  let lineEnd = -1;
  const maxHeaderScan = Math.min(byteLength, headerStart + 32);
  for (let i = headerStart; i < maxHeaderScan; i++) {
    if (bytes[i] === 0x0a) {
      lineEnd = i;
      break;
    }
  }
  if (lineEnd < 0) return null;

  let versionLine = '';
  for (let i = headerStart; i < lineEnd; i++) {
    if (bytes[i] !== 0x0d) versionLine += String.fromCharCode(bytes[i]);
  }
  versionLine = versionLine.trim();

  if (/^version\s+(1\.00|1\.01)$/.test(versionLine)) {
    const version = versionLine.replace(/^version\s+/, '');
    const text = ASCII_DECODER.decode(headerStart > 0 ? bytes.subarray(headerStart) : bytes);
    return parseRobloxMeshV1(text, version, normalize, explicitFlipV ?? true);
  }

  if (/^version\s+(6\.00|7\.00)$/.test(versionLine)) {
    const version = versionLine.replace(/^version\s+/, '');
    return parseRobloxMeshChunked(
      bytes,
      dv,
      lineEnd + 1,
      version,
      normalize,
      requestedLodIndex,
      explicitFlipV ?? false,
    );
  }

  if (!/^version\s+(2\.00|3\.00|3\.01|4\.00|4\.01|5\.00|5\.01)$/.test(versionLine)) {
    return null;
  }
  const version = versionLine.replace(/^version\s+/, '');
  const major = version.charCodeAt(0) - 48; // 2, 3, 4, or 5

  let offset = lineEnd + 1;
  if (offset + 12 > byteLength) return null;

  const headerSize = dv.getUint16(offset, true);
  if (headerSize < 12 || offset + headerSize > byteLength) return null;

  let vertexSize = 40;
  let faceSize = 12;
  let numVerts = 0;
  let numFaces = 0;
  let numLodOffsets = 0;
  let lodOffsetSize = 4;
  let lodType: number | undefined;
  let numHighQualityLODs: number | undefined;
  let numBones = 0;
  let boneNamesBufferSize = 0;
  let numSubsets = 0;
  let facsDataFormat = 0;
  let facsDataSize = 0;

  if (major === 2) {
    vertexSize = dv.getUint8(offset + 2);
    faceSize = dv.getUint8(offset + 3);
    if (vertexSize < 32 || faceSize < 12) return null;
    numVerts = dv.getUint32(offset + 4, true);
    numFaces = dv.getUint32(offset + 8, true);
  } else if (major === 3) {
    if (headerSize < 16) return null;
    vertexSize = dv.getUint8(offset + 2);
    faceSize = dv.getUint8(offset + 3);
    if (vertexSize < 32 || faceSize < 12) return null;
    lodOffsetSize = dv.getUint16(offset + 4, true);
    numLodOffsets = dv.getUint16(offset + 6, true);
    if (numLodOffsets > 0 && lodOffsetSize < 4) return null;
    numVerts = dv.getUint32(offset + 8, true);
    numFaces = dv.getUint32(offset + 12, true);
  } else {
    // v4.00 / v4.01 (24-byte header) and v5.00 / v5.01 (32-byte header)
    const minHeader = major === 5 ? 32 : 24;
    if (headerSize < minHeader) return null;
    vertexSize = 40;
    faceSize = 12;
    lodOffsetSize = 4;
    lodType = dv.getUint16(offset + 2, true);
    numVerts = dv.getUint32(offset + 4, true);
    numFaces = dv.getUint32(offset + 8, true);
    numLodOffsets = dv.getUint16(offset + 12, true);
    numBones = dv.getUint16(offset + 14, true);
    boneNamesBufferSize = dv.getUint32(offset + 16, true);
    numSubsets = dv.getUint16(offset + 20, true);
    numHighQualityLODs = dv.getUint8(offset + 22);
    if (major === 5) {
      facsDataFormat = dv.getUint32(offset + 24, true);
      facsDataSize = dv.getUint32(offset + 28, true);
    }
  }

  offset += headerSize;

  if (numVerts === 0 || numFaces === 0) return null;
  if (numVerts > MAX_WEBGL1_VERTICES || numFaces > MAX_MESH_FACES) return null;
  if (numLodOffsets > MAX_LOD_OFFSETS) return null;
  if (numBones > MAX_BONES || numSubsets > MAX_SUBSETS) return null;
  if (boneNamesBufferSize > MAX_BONE_NAMES_BYTES || facsDataSize > MAX_FACS_BYTES) return null;

  const hasEnvelopes = major >= 4 && numBones > 0;
  const vertsByteLen = numVerts * vertexSize;
  const envelopesByteLen = hasEnvelopes ? numVerts * 8 : 0;
  const facesByteLen = numFaces * faceSize;
  const lodsByteLen =
    major >= 3 && numLodOffsets > 0 ? numLodOffsets * lodOffsetSize : 0;
  const bonesByteLen = major >= 4 ? numBones * 60 : 0;
  const subsetsByteLen = major >= 4 ? numSubsets * 72 : 0;

  const vertsStart = offset;
  const envelopesStart = vertsStart + vertsByteLen;
  const facesStart = envelopesStart + envelopesByteLen;
  const lodTableStart = facesStart + facesByteLen;
  const bonesStart = lodTableStart + lodsByteLen;
  const boneNamesStart = bonesStart + bonesByteLen;
  const subsetsStart = boneNamesStart + boneNamesBufferSize;
  const facsStart = subsetsStart + subsetsByteLen;
  const requiredEnd = facsStart + facsDataSize;

  if (
    !Number.isSafeInteger(requiredEnd) ||
    facesStart + facesByteLen > byteLength ||
    (major >= 3 && lodTableStart + lodsByteLen > byteLength) ||
    (major >= 4 && requiredEnd > byteLength)
  ) {
    return null;
  }

  const vertData = parseBinaryVertices(
    bytes,
    dv,
    vertsStart,
    numVerts,
    vertexSize,
    explicitFlipV ?? false,
  );
  if (!vertData) return null;
  const { vertices, tangents, colors, missingNormalsMask } = vertData;
  const [minX, minY, minZ] = vertData.min;
  const [maxX, maxY, maxZ] = vertData.max;

  const envelopes = hasEnvelopes ? parseEnvelopesSection(bytes, envelopesStart, numVerts) : undefined;

  let lodOffsets: Uint32Array | undefined;
  let activeFaceStart = 0;
  let activeFaceCount = numFaces;
  let activeLodIndex = 0;

  if (major >= 3 && numLodOffsets >= 2 && lodOffsetSize >= 4) {
    const parsedLods = new Uint32Array(numLodOffsets);
    for (let i = 0; i < numLodOffsets; i++) {
      const val = dv.getUint32(lodTableStart + i * lodOffsetSize, true);
      if (val > numFaces || (i > 0 && val < parsedLods[i - 1])) {
        return null;
      }
      parsedLods[i] = val;
    }
    lodOffsets = parsedLods;
    const sel = selectLodRange(parsedLods, requestedLodIndex, numFaces);
    if (sel) {
      activeFaceStart = sel.start;
      activeFaceCount = sel.count;
      activeLodIndex = sel.lodIndex;
    }
  }

  const indices = new Uint16Array(activeFaceCount * 3);
  for (let i = 0; i < activeFaceCount; i++) {
    const base = facesStart + (activeFaceStart + i) * faceSize;
    const a = dv.getUint32(base, true);
    const b = dv.getUint32(base + 4, true);
    const c = dv.getUint32(base + 8, true);
    if (a >= numVerts || b >= numVerts || c >= numVerts) return null;
    const dst = i * 3;
    indices[dst] = a;
    indices[dst + 1] = b;
    indices[dst + 2] = c;
  }

  if (missingNormalsMask) {
    recomputeDegenerateNormals(vertices, indices, missingNormalsMask);
  }

  const rawSizeX = maxX - minX;
  const rawSizeY = maxY - minY;
  const rawSizeZ = maxZ - minZ;
  if (!Number.isFinite(rawSizeX) || !Number.isFinite(rawSizeY) || !Number.isFinite(rawSizeZ)) {
    return null;
  }

  const sizeX = rawSizeX || 1;
  const sizeY = rawSizeY || 1;
  const sizeZ = rawSizeZ || 1;

  if (normalize) {
    const cx = minX + rawSizeX * 0.5;
    const cy = minY + rawSizeY * 0.5;
    const cz = minZ + rawSizeZ * 0.5;
    for (let i = 0; i < numVerts; i++) {
      const dst = i * 8;
      vertices[dst] = (vertices[dst] - cx) / sizeX;
      vertices[dst + 1] = (vertices[dst + 1] - cy) / sizeY;
      vertices[dst + 2] = (vertices[dst + 2] - cz) / sizeZ;
    }
  }

  const bones =
    major >= 4 && numBones > 0
      ? parseBonesSection(bytes, dv, bonesStart, numBones, boneNamesStart, boneNamesBufferSize)
      : undefined;

  let subsets: RobloxMeshSubset[] | undefined;
  if (major >= 4 && numSubsets > 0) {
    const parsedSubsets = parseSubsetsSection(dv, subsetsStart, numSubsets, numFaces, numVerts, numBones);
    if (!parsedSubsets) return null;
    subsets = parsedSubsets;
  }

  let facs: RobloxMeshFacsData | undefined;
  if (major === 5 && facsDataSize > 0) {
    const parsedFacs = parseFacsData(bytes, dv, facsStart, facsDataSize, facsDataFormat);
    if (!parsedFacs) return null;
    facs = parsedFacs;
  }

  const result: ParsedRobloxMesh = {
    version,
    vertices,
    indices,
    vertexCount: numVerts,
    faceCount: activeFaceCount,
    totalFaceCount: numFaces,
    activeLodIndex,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [sizeX, sizeY, sizeZ],
  };

  if (tangents) result.tangents = tangents;
  if (colors) result.colors = colors;
  if (lodOffsets) result.lodOffsets = lodOffsets;
  if (lodType !== undefined) result.lodType = lodType;
  if (numHighQualityLODs !== undefined) result.numHighQualityLODs = numHighQualityLODs;
  if (envelopes) result.envelopes = envelopes;
  if (bones) result.bones = bones;
  if (subsets) result.subsets = subsets;
  if (facs) result.facs = facs;

  return result;
}

/* ---- Memoized In-Memory Asset Cache ---- */

const meshCache: RobloxMeshSet = {};
const meshPromises: Partial<Record<RobloxBodyMeshKey, Promise<ParsedRobloxMesh | null>>> = {};
let allMeshesPromise: Promise<RobloxMeshSet> | null = null;

let cachedFaceImage: HTMLImageElement | null = null;
let faceImagePromise: Promise<HTMLImageElement | null> | null = null;

const accessoryCache = new Map<string, LoadedAccessory>();
const accessoryPromises = new Map<string, Promise<LoadedAccessory | null>>();

const clothingCache = new Map<string, ClothingTemplateImages>();
const clothingPromises = new Map<string, Promise<ClothingTemplateImages | null>>();

export function getCachedRobloxMeshes(): RobloxMeshSet {
  return meshCache;
}

export function getCachedFaceImage(): HTMLImageElement | null {
  return cachedFaceImage;
}

export function getCachedAccessory(assetId: string): LoadedAccessory | null {
  return accessoryCache.get(assetId) ?? null;
}

export function getCachedClothingTemplate(assetId: string): ClothingTemplateImages | null {
  return clothingCache.get(assetId) ?? null;
}

export function clearRobloxMeshCaches(): void {
  for (const k of Object.keys(meshCache) as RobloxBodyMeshKey[]) {
    delete meshCache[k];
  }
  for (const k of Object.keys(meshPromises) as RobloxBodyMeshKey[]) {
    delete meshPromises[k];
  }
  allMeshesPromise = null;
  cachedFaceImage = null;
  faceImagePromise = null;
  accessoryCache.clear();
  accessoryPromises.clear();
  clothingCache.clear();
  clothingPromises.clear();
}

function loadImageUrl(url: string): Promise<HTMLImageElement | null> {
  if (typeof Image === 'undefined') return Promise.resolve(null);
  return new Promise<HTMLImageElement | null>((resolve) => {
    const img = new Image();
    img.crossOrigin = 'anonymous';
    img.decoding = 'async';
    img.onload = () => resolve(img);
    img.onerror = () => resolve(null);
    img.src = url;
  });
}

function cropTemplateRegion(
  img: HTMLImageElement,
  sx: number,
  sy: number,
  sw: number,
  sh: number,
): HTMLCanvasElement {
  const c = document.createElement('canvas');
  c.width = sw;
  c.height = sh;
  const ctx = c.getContext('2d');
  if (ctx) {
    ctx.drawImage(img, sx, sy, sw, sh, 0, 0, sw, sh);
  }
  return c;
}

export function loadRobloxMesh(key: RobloxBodyMeshKey): Promise<ParsedRobloxMesh | null> {
  if (!Object.prototype.hasOwnProperty.call(MESH_URLS, key)) return Promise.resolve(null);
  if (meshCache[key]) return Promise.resolve(meshCache[key]!);
  if (meshPromises[key]) return meshPromises[key]!;
  if (typeof fetch !== 'function') return Promise.resolve(null);

  const p = fetch(MESH_URLS[key], { credentials: 'same-origin' })
    .then((res) => (res.ok ? res.arrayBuffer() : null))
    .then((buf) => {
      if (!buf) {
        delete meshPromises[key];
        return null;
      }
      const parsed = parseRobloxMesh(buf, true);
      if (parsed) {
        meshCache[key] = parsed;
      } else {
        delete meshPromises[key];
      }
      return parsed;
    })
    .catch(() => {
      delete meshPromises[key];
      return null;
    });

  meshPromises[key] = p;
  return p;
}

export function loadAllRobloxBodyMeshes(): Promise<RobloxMeshSet> {
  if (allMeshesPromise) return allMeshesPromise;
  const keys = Object.keys(MESH_URLS) as RobloxBodyMeshKey[];
  allMeshesPromise = Promise.all(keys.map((k) => loadRobloxMesh(k))).then(() => {
    const allLoaded = keys.every((k) => Boolean(meshCache[k]));
    if (!allLoaded) allMeshesPromise = null;
    return { ...meshCache };
  });
  return allMeshesPromise;
}

export function loadRobloxFaceTexture(): Promise<HTMLImageElement | null> {
  if (cachedFaceImage) return Promise.resolve(cachedFaceImage);
  if (faceImagePromise) return faceImagePromise;

  faceImagePromise = loadImageUrl(FACE_TEXTURE_URL).then((img) => {
    if (img) cachedFaceImage = img;
    else faceImagePromise = null;
    return img;
  });
  return faceImagePromise;
}

export function loadStarterAccessory(assetId: string): Promise<LoadedAccessory | null> {
  const cached = accessoryCache.get(assetId);
  if (cached) return Promise.resolve(cached);
  const inflight = accessoryPromises.get(assetId);
  if (inflight) return inflight;

  if (!Object.prototype.hasOwnProperty.call(STARTER_ACCESSORY_SPECS, assetId)) {
    return Promise.resolve(null);
  }
  const spec = STARTER_ACCESSORY_SPECS[assetId];
  if (!spec || typeof fetch !== 'function') return Promise.resolve(null);

  const p = Promise.all([
    fetch(`/asset/?id=${spec.meshId}`, { credentials: 'same-origin' })
      .then((r) => (r.ok ? r.arrayBuffer() : null))
      .then((buf) => (buf ? parseRobloxMesh(buf, false) : null))
      .catch(() => null),
    loadImageUrl(`/asset/?id=${spec.textureId}`),
  ]).then(([mesh, texture]) => {
    if (!mesh) {
      accessoryPromises.delete(assetId);
      return null;
    }
    const loaded: LoadedAccessory = { spec, mesh, texture };
    accessoryCache.set(assetId, loaded);
    return loaded;
  });

  accessoryPromises.set(assetId, p);
  return p;
}

export function loadClothingTemplate(assetId: string): Promise<ClothingTemplateImages | null> {
  const cached = clothingCache.get(assetId);
  if (cached) return Promise.resolve(cached);
  const inflight = clothingPromises.get(assetId);
  if (inflight) return inflight;

  if (!Object.prototype.hasOwnProperty.call(STARTER_CLOTHING_SPECS, assetId)) {
    return Promise.resolve(null);
  }
  const spec = STARTER_CLOTHING_SPECS[assetId];
  if (!spec || typeof document === 'undefined') return Promise.resolve(null);

  const p = loadImageUrl(`/asset/?id=${spec.templateId}`).then((img) => {
    if (!img || img.naturalWidth < 300 || img.naturalHeight < 300) {
      clothingPromises.delete(assetId);
      return null;
    }
    // Standard Roblox 585x559 Shirt/Pants template front UV regions split for R15 parts
    const upperTorso = cropTemplateRegion(img, 231, 74, 128, 102);
    const lowerTorso = cropTemplateRegion(img, 231, 176, 128, 26);
    const upperLimb = cropTemplateRegion(img, 217, 355, 64, 58);
    const lowerLimb = cropTemplateRegion(img, 217, 413, 64, 52);
    const foot = cropTemplateRegion(img, 217, 465, 64, 18);
    const result: ClothingTemplateImages = {
      assetId,
      kind: spec.kind,
      upperTorso,
      lowerTorso,
      upperLimb,
      lowerLimb,
      foot,
    };
    clothingCache.set(assetId, result);
    return result;
  });

  clothingPromises.set(assetId, p);
  return p;
}
