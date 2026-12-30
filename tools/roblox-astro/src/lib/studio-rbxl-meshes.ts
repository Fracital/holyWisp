// Binary RBXL (<roblox!>) mesh and texture extractor for Roblox Studio web shell.
// Reuses the LZ4/Zstd chunk pattern from studio-terrain-rbxl.ts to read SSTR, INST,
// PROP, and PRNT chunks for MeshPart, SpecialMesh, FileMesh, SurfaceAppearance,
// CSG PartOperation/UnionOperation, and BasePart classes, then matches extracted
// mesh specs to live scene parts by (Name, closest 3D position + size tie-break).

import { lz4BlockDecompress } from './studio-terrain-rbxl';

export interface RbxlPartRef {
  id: number;
  name: string;
  className: string;
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
}

export interface RbxlSurfaceAppearancePbr {
  colorMap?: string;
  metalnessMap?: string;
  normalMap?: string;
  roughnessMap?: string;
  texturePack?: string;
  emissiveMask?: string;
  emissiveStrength?: number;
  emissiveTint?: [number, number, number];
  alphaMode?: number;
  color?: [number, number, number];
}

export interface ExtractedPartMesh {
  partId: number;
  meshUrl: string;
  textureUrl?: string;
  scale?: [number, number, number];
  offset?: [number, number, number];
  vertexColor?: [number, number, number];
  meshType?: number;
  fitToPartSize?: boolean;
  doubleSided?: boolean;
  hasSkinnedMesh?: boolean;
  renderFidelity?: number;
  collisionFidelity?: number;
  fluidFidelity?: number;
  initialSize?: [number, number, number];
  usePartColor?: boolean;
  smoothingAngle?: number;
  solidModelUrl?: string;
  pbr?: RbxlSurfaceAppearancePbr;
  csgMeshData?: Uint8Array;
  csgMesh?: ParsedCsgMesh;
  pivotOffsetPosition?: [number, number, number];
  pivotOffsetRotation?: [number, number, number, number, number, number, number, number, number];
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  anchored?: boolean;
  castShadow?: boolean;
  transparency?: number;
  reflectance?: number;
  locked?: boolean;
  material?: number;
  materialVariant?: string;
  color?: [number, number, number];
  collisionGroup?: string;
}

export interface RbxlMeshInventoryEntry {
  referent: number;
  className: string;
  name: string;
  position: [number, number, number];
  /** Row-major 3x3 rotation matrix from BasePart.CFrame (when present). */
  rotation?: [number, number, number, number, number, number, number, number, number];
  size?: [number, number, number];
  meshUrl: string;
  textureUrl?: string;
  scale?: [number, number, number];
  offset?: [number, number, number];
  vertexColor?: [number, number, number];
  meshType?: number;
  fitToPartSize: boolean;
  doubleSided?: boolean;
  hasSkinnedMesh?: boolean;
  renderFidelity?: number;
  collisionFidelity?: number;
  fluidFidelity?: number;
  initialSize?: [number, number, number];
  usePartColor?: boolean;
  smoothingAngle?: number;
  solidModelUrl?: string;
  pbr?: RbxlSurfaceAppearancePbr;
  csgMeshData?: Uint8Array;
  csgMesh?: ParsedCsgMesh;
  pivotOffsetPosition?: [number, number, number];
  pivotOffsetRotation?: [number, number, number, number, number, number, number, number, number];
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  anchored?: boolean;
  castShadow?: boolean;
  transparency?: number;
  reflectance?: number;
  locked?: boolean;
  material?: number;
  materialVariant?: string;
  color?: [number, number, number];
  collisionGroup?: string;
}

export interface ExtractRbxlPartMeshesOptions {
  zstdDecompress?: (src: Uint8Array, uncompressedLength: number) => Uint8Array | null;
  maxUncompressedChunkBytes?: number;
  maxMatchDistance?: number;
  /** Automatically decode extracted UnionOperation/PartOperation CSGMDL payloads. Default: true. */
  decodeCsgMeshes?: boolean;
  /** Also extract BlockMesh, CylinderMesh, and non-FileMesh SpecialMesh modifiers (meshUrl: ''). Default: false. */
  includePrimitiveMeshes?: boolean;
}

const RBXL_MAGIC = [
  0x3c, 0x72, 0x6f, 0x62, 0x6c, 0x6f, 0x78, 0x21,
  0x89, 0xff, 0x0d, 0x0a, 0x1a, 0x0a,
];
const ZSTD_MAGIC = 0xfd2fb528;
const DEFAULT_MAX_UNCOMPRESSED_CHUNK_BYTES = 64 * 1024 * 1024;
const MAX_SAFE_ARRAY_COUNT = 0x07ffffff;

const PROP_STRING = 0x01;
const PROP_BOOL = 0x02;
const PROP_FLOAT32 = 0x04;
const PROP_COLOR3 = 0x0c;
const PROP_VECTOR3 = 0x0e;
const PROP_CFRAME = 0x10;
const PROP_QUATERNION = 0x11;
const PROP_ENUM = 0x12;
const PROP_COLOR3_UINT8 = 0x1a;
const PROP_SHARED_STRING = 0x1c;
const PROP_OPTIONAL_CFRAME = 0x1e;
const PROP_CONTENT = 0x22;

const SPECIAL_MESH_TYPE_FILE_MESH = 5;
const SPECIAL_MESH_TYPE_BRICK = 6;
const SPECIAL_MESH_TYPE_CYLINDER = 4;

const BASE_PART_CLASSES = new Set([
  'Part',
  'WedgePart',
  'SpawnLocation',
  'CornerWedgePart',
  'TrussPart',
  'Seat',
  'VehicleSeat',
  'SkateboardPlatform',
  'FlagStand',
]);

const CSG_PART_CLASSES = new Set([
  'UnionOperation',
  'NegateOperation',
  'IntersectOperation',
  'PartOperation',
]);

const MESH_CHILD_CLASSES = new Set([
  'SpecialMesh',
  'FileMesh',
  'BlockMesh',
  'CylinderMesh',
]);

const TARGET_CLASSES = new Set([
  'MeshPart',
  'SpecialMesh',
  'FileMesh',
  'BlockMesh',
  'CylinderMesh',
  'SurfaceAppearance',
  ...BASE_PART_CLASSES,
  ...CSG_PART_CLASSES,
]);

const TEXT_DECODER = new TextDecoder('utf-8');
const F32_U32 = new Uint32Array(1);
const F32_VIEW = new Float32Array(F32_U32.buffer);

function readU16LE(buf: Uint8Array, off: number): number {
  return (buf[off] | (buf[off + 1] << 8)) >>> 0;
}

function readU32LE(buf: Uint8Array, off: number): number {
  return (
    (buf[off] |
      (buf[off + 1] << 8) |
      (buf[off + 2] << 16) |
      (buf[off + 3] << 24)) >>>
    0
  );
}

function readF32LE(buf: Uint8Array, off: number): number {
  F32_U32[0] = readU32LE(buf, off);
  return F32_VIEW[0];
}

function decodeRobloxFloat(u: number): number {
  // RBXL rotates IEEE 754 float32 left by 1 so the sign bit sits in bit 0.
  F32_U32[0] = ((u >>> 1) | ((u & 1) << 31)) >>> 0;
  return F32_VIEW[0];
}

function matchesMagic(bytes: Uint8Array): boolean {
  if (bytes.length < 32) return false;
  for (let i = 0; i < RBXL_MAGIC.length; i++) {
    if (bytes[i] !== RBXL_MAGIC[i]) return false;
  }
  // Header bytes 14..15 are u16 LE format version (always 0 in RBXL binary v0).
  if (readU16LE(bytes, 14) !== 0) return false;
  return true;
}

function readAscii(buf: Uint8Array, off: number, len: number): string {
  if (off < 0 || len <= 0 || off + len > buf.length) return '';
  let out = '';
  for (let i = 0; i < len; i++) {
    out += String.fromCharCode(buf[off + i]);
  }
  return out;
}

function decompressChunk(
  bytes: Uint8Array,
  payloadStart: number,
  compLen: number,
  uncompLen: number,
  maxUncompressedBytes: number,
  zstdDecompress?: (src: Uint8Array, uncompressedLength: number) => Uint8Array | null,
): Uint8Array | null {
  if (payloadStart < 0 || payloadStart > bytes.length || uncompLen > maxUncompressedBytes) {
    return null;
  }
  if (compLen === 0) {
    if (uncompLen > bytes.length - payloadStart) return null;
    return bytes.subarray(payloadStart, payloadStart + uncompLen);
  }
  if (compLen > bytes.length - payloadStart) return null;
  const src = bytes.subarray(payloadStart, payloadStart + compLen);
  if (src.length >= 4 && readU32LE(src, 0) === ZSTD_MAGIC) {
    if (!zstdDecompress) return null;
    const out = zstdDecompress(src, uncompLen);
    return out && out.length >= uncompLen ? out.subarray(0, uncompLen) : null;
  }
  const out = lz4BlockDecompress(src, uncompLen);
  return out && out.length >= uncompLen ? out.subarray(0, uncompLen) : null;
}

function readInterleavedU32BE(raw: Uint8Array, off: number, count: number): Uint32Array | null {
  if (
    off < 0 ||
    off > raw.length ||
    count < 0 ||
    count > MAX_SAFE_ARRAY_COUNT ||
    count * 4 > raw.length - off
  ) {
    return null;
  }
  const out = new Uint32Array(count);
  for (let i = 0; i < count; i++) {
    const b0 = raw[off + i];
    const b1 = raw[off + count + i];
    const b2 = raw[off + count * 2 + i];
    const b3 = raw[off + count * 3 + i];
    out[i] = ((b0 << 24) | (b1 << 16) | (b2 << 8) | b3) >>> 0;
  }
  return out;
}

function readInterleavedI32(raw: Uint8Array, off: number, count: number): Int32Array | null {
  const u = readInterleavedU32BE(raw, off, count);
  if (!u) return null;
  const out = new Int32Array(count);
  for (let i = 0; i < count; i++) {
    const v = u[i];
    out[i] = (v >>> 1) ^ -(v & 1);
  }
  return out;
}

function readReferents(raw: Uint8Array, off: number, count: number): Int32Array | null {
  const refs = readInterleavedI32(raw, off, count);
  if (!refs) return null;
  let acc = 0;
  for (let i = 0; i < count; i++) {
    acc = (acc + refs[i]) | 0;
    refs[i] = acc;
  }
  return refs;
}

function readInterleavedFloats(raw: Uint8Array, off: number, count: number): Float32Array | null {
  const u = readInterleavedU32BE(raw, off, count);
  if (!u) return null;
  const out = new Float32Array(count);
  for (let i = 0; i < count; i++) {
    out[i] = decodeRobloxFloat(u[i]);
  }
  return out;
}

function readBoolArray(raw: Uint8Array, off: number, count: number): Uint8Array | null {
  if (
    off < 0 ||
    off > raw.length ||
    count < 0 ||
    count > MAX_SAFE_ARRAY_COUNT ||
    count > raw.length - off
  ) {
    return null;
  }
  const out = new Uint8Array(count);
  for (let i = 0; i < count; i++) {
    out[i] = raw[off + i] !== 0 ? 1 : 0;
  }
  return out;
}

function readStringArray(raw: Uint8Array, off: number, count: number): string[] | null {
  if (off < 0 || count < 0 || count > MAX_SAFE_ARRAY_COUNT || off > raw.length) return null;
  // Each string carries at least a 4-byte u32 LE length prefix.
  if (count * 4 > raw.length - off) return null;
  const out: string[] = new Array(count);
  let pos = off;
  for (let i = 0; i < count; i++) {
    if (raw.length - pos < 4) return null;
    const len = readU32LE(raw, pos);
    pos += 4;
    if (len > raw.length - pos) return null;
    out[i] = len > 0 ? TEXT_DECODER.decode(raw.subarray(pos, pos + len)) : '';
    pos += len;
  }
  return out;
}

function readBinaryStringArray(raw: Uint8Array, off: number, count: number): Uint8Array[] | null {
  if (off < 0 || count < 0 || count > MAX_SAFE_ARRAY_COUNT || off > raw.length) return null;
  if (count * 4 > raw.length - off) return null;
  const out: Uint8Array[] = new Array(count);
  let pos = off;
  for (let i = 0; i < count; i++) {
    if (pos + 4 > raw.length) return null;
    const len = readU32LE(raw, pos);
    pos += 4;
    if (pos + len > raw.length) return null;
    out[i] = len > 0 ? raw.slice(pos, pos + len) : new Uint8Array(0);
    pos += len;
  }
  return out;
}

function readSharedStringChunk(raw: Uint8Array): Uint8Array[] | null {
  if (raw.length < 8) return null;
  const version = readU32LE(raw, 0);
  if (version !== 0) return null;
  const count = readU32LE(raw, 4);
  if (count > MAX_SAFE_ARRAY_COUNT || count * 20 > raw.length - 8) return null;
  const out: Uint8Array[] = new Array(count);
  let pos = 8;
  for (let i = 0; i < count; i++) {
    // 16-byte MD5 hash + 4-byte u32 LE length
    if (pos + 20 > raw.length) return null;
    pos += 16;
    const len = readU32LE(raw, pos);
    pos += 4;
    if (pos + len > raw.length) return null;
    out[i] = len > 0 ? raw.slice(pos, pos + len) : new Uint8Array(0);
    pos += len;
  }
  return out;
}

function readSharedStringIndices(raw: Uint8Array, off: number, count: number): Uint32Array | null {
  return readInterleavedU32BE(raw, off, count);
}

function readContentArray(raw: Uint8Array, off: number, count: number): string[] | null {
  const rawU = readInterleavedU32BE(raw, off, count);
  if (!rawU) return null;
  let pos = off + count * 4;
  if (pos + 4 > raw.length) return null;
  const uriCount = readU32LE(raw, pos);
  pos += 4;
  if (uriCount > count || uriCount * 4 > raw.length - pos) return null;
  const uris = readStringArray(raw, pos, uriCount);
  if (!uris) return null;

  let zzUriTotal = 0;
  let plainUriTotal = 0;
  let zzAllValid = true;
  for (let i = 0; i < count; i++) {
    const v = rawU[i];
    const zz = (v >>> 1) ^ -(v & 1);
    if (zz < 0 || zz > 2) zzAllValid = false;
    if (zz === 1) zzUriTotal++;
    if (v === 1) plainUriTotal++;
  }
  const useZigzag = zzAllValid
    ? (zzUriTotal === uriCount || plainUriTotal !== uriCount)
    : false;

  const out: string[] = new Array(count);
  let uriIdx = 0;
  for (let i = 0; i < count; i++) {
    const v = rawU[i];
    const sourceType = useZigzag ? ((v >>> 1) ^ -(v & 1)) : v;
    if (sourceType === 1 && uriIdx < uris.length) {
      out[i] = uris[uriIdx++];
    } else {
      out[i] = '';
    }
  }
  return out;
}

type Mat3 = [number, number, number, number, number, number, number, number, number];

const CFRAME_AXES: ReadonlyArray<readonly [number, number, number]> = [
  [1, 0, 0],
  [0, 1, 0],
  [0, 0, 1],
  [-1, 0, 0],
  [0, -1, 0],
  [0, 0, -1],
];

function decodeCFrameOrientId(orientId: number): Mat3 {
  if (orientId < 1 || orientId > 36) {
    return [1, 0, 0, 0, 1, 0, 0, 0, 1];
  }
  const idx = orientId - 1;
  const rAxis = Math.floor(idx / 6);
  const uAxis = idx % 6;
  const r = CFRAME_AXES[rAxis];
  const u = CFRAME_AXES[uAxis];
  // Back axis = right x up (right-handed Roblox CFrame basis).
  const bx = r[1] * u[2] - r[2] * u[1];
  const by = r[2] * u[0] - r[0] * u[2];
  const bz = r[0] * u[1] - r[1] * u[0];
  if (bx === 0 && by === 0 && bz === 0) {
    return [1, 0, 0, 0, 1, 0, 0, 0, 1];
  }
  // Row-major 3x3 with columns (right, up, back).
  return [
    r[0], u[0], bx,
    r[1], u[1], by,
    r[2], u[2], bz,
  ];
}

function quatToMat3(qx: number, qy: number, qz: number, qw: number): Mat3 {
  if (
    !Number.isFinite(qx) ||
    !Number.isFinite(qy) ||
    !Number.isFinite(qz) ||
    !Number.isFinite(qw)
  ) {
    return [1, 0, 0, 0, 1, 0, 0, 0, 1];
  }
  const lenSq = qx * qx + qy * qy + qz * qz + qw * qw;
  if (!Number.isFinite(lenSq) || lenSq <= 1e-12) {
    return [1, 0, 0, 0, 1, 0, 0, 0, 1];
  }
  const invLen = 1 / Math.sqrt(lenSq);
  const x = qx * invLen;
  const y = qy * invLen;
  const z = qz * invLen;
  const w = qw * invLen;
  const xx = x * x;
  const yy = y * y;
  const zz = z * z;
  const xy = x * y;
  const xz = x * z;
  const yz = y * z;
  const wx = w * x;
  const wy = w * y;
  const wz = w * z;
  return [
    1 - 2 * (yy + zz), 2 * (xy - wz), 2 * (xz + wy),
    2 * (xy + wz), 1 - 2 * (xx + zz), 2 * (yz - wx),
    2 * (xz - wy), 2 * (yz + wx), 1 - 2 * (xx + yy),
  ];
}

function readCFrameTransforms(
  raw: Uint8Array,
  off: number,
  count: number,
  isQuaternion = false,
): { x: Float32Array; y: Float32Array; z: Float32Array; rotations: Mat3[] } | null {
  if (off < 0 || count < 0 || count > MAX_SAFE_ARRAY_COUNT || off > raw.length) return null;
  // Minimum 13 bytes per CFrame (1B orientId + 3x4B position floats).
  if (count * 13 > raw.length - off) return null;
  const rotations: Mat3[] = new Array(count);
  let pos = off;
  for (let i = 0; i < count; i++) {
    if (pos >= raw.length) return null;
    const orientId = raw[pos++];
    if (orientId === 0) {
      if (isQuaternion) {
        if (pos + 16 > raw.length) return null;
        rotations[i] = quatToMat3(
          readF32LE(raw, pos),
          readF32LE(raw, pos + 4),
          readF32LE(raw, pos + 8),
          readF32LE(raw, pos + 12),
        );
        pos += 16;
      } else {
        if (pos + 36 > raw.length) return null;
        const r00 = readF32LE(raw, pos);
        const r01 = readF32LE(raw, pos + 4);
        const r02 = readF32LE(raw, pos + 8);
        const r10 = readF32LE(raw, pos + 12);
        const r11 = readF32LE(raw, pos + 16);
        const r12 = readF32LE(raw, pos + 20);
        const r20 = readF32LE(raw, pos + 24);
        const r21 = readF32LE(raw, pos + 28);
        const r22 = readF32LE(raw, pos + 32);
        const allFinite =
          Number.isFinite(r00) && Number.isFinite(r01) && Number.isFinite(r02) &&
          Number.isFinite(r10) && Number.isFinite(r11) && Number.isFinite(r12) &&
          Number.isFinite(r20) && Number.isFinite(r21) && Number.isFinite(r22);
        rotations[i] = allFinite
          ? [r00, r01, r02, r10, r11, r12, r20, r21, r22]
          : [1, 0, 0, 0, 1, 0, 0, 0, 1];
        pos += 36;
      }
    } else {
      rotations[i] = decodeCFrameOrientId(orientId);
    }
  }
  const x = readInterleavedFloats(raw, pos, count);
  if (!x) return null;
  pos += count * 4;
  const y = readInterleavedFloats(raw, pos, count);
  if (!y) return null;
  pos += count * 4;
  const z = readInterleavedFloats(raw, pos, count);
  if (!z) return null;
  return { x, y, z, rotations };
}

function readOptionalCFrameTransforms(
  raw: Uint8Array,
  off: number,
  count: number,
): { x: Float32Array; y: Float32Array; z: Float32Array; rotations: Mat3[]; present: Uint8Array } | null {
  if (off < 0 || count < 0 || count > MAX_SAFE_ARRAY_COUNT || off + 1 > raw.length) {
    return null;
  }
  const innerType = raw[off];
  if (innerType !== PROP_CFRAME && innerType !== PROP_QUATERNION) return null;
  const isQuat = innerType === PROP_QUATERNION;

  // Compute end offset of the inner CFrame payload so we can read the trailing bool presence array.
  let pos = off + 1;
  const rotStride = isQuat ? 16 : 36;
  for (let i = 0; i < count; i++) {
    if (pos >= raw.length) return null;
    const orientId = raw[pos++];
    if (orientId === 0) {
      if (pos + rotStride > raw.length) return null;
      pos += rotStride;
    }
  }
  const posBytes = count * 12;
  if (pos + posBytes + 1 + count > raw.length) return null;
  const boolTagOff = pos + posBytes;
  if (raw[boolTagOff] !== PROP_BOOL) return null;

  const cf = readCFrameTransforms(raw, off + 1, count, isQuat);
  if (!cf) return null;
  const present = readBoolArray(raw, boolTagOff + 1, count);
  if (!present) return null;
  return { ...cf, present };
}

/**
 * Compute the non-uniform scale factor [sx/mx, sy/my, sz/mz] to fit a mesh's
 * native AABB size into a Roblox MeshPart's target Size safely (NaN/zero-proof).
 */
export function computeMeshFitScale(
  meshSize: readonly [number, number, number],
  partSize: readonly [number, number, number],
): [number, number, number] {
  const safeAxis = (m: number, p: number): number => {
    if (!Number.isFinite(m) || !Number.isFinite(p) || Math.abs(m) <= 1e-6) {
      return 1;
    }
    const ratio = p / m;
    return Number.isFinite(ratio) && ratio > 0 ? ratio : 1;
  };
  return [
    safeAxis(meshSize[0], partSize[0]),
    safeAxis(meshSize[1], partSize[1]),
    safeAxis(meshSize[2], partSize[2]),
  ];
}

function readVector3Array(
  raw: Uint8Array,
  off: number,
  count: number,
): { x: Float32Array; y: Float32Array; z: Float32Array } | null {
  const x = readInterleavedFloats(raw, off, count);
  if (!x) return null;
  const y = readInterleavedFloats(raw, off + count * 4, count);
  if (!y) return null;
  const z = readInterleavedFloats(raw, off + count * 8, count);
  if (!z) return null;
  return { x, y, z };
}

function readColor3Array(
  raw: Uint8Array,
  off: number,
  count: number,
): { r: Float32Array; g: Float32Array; b: Float32Array } | null {
  const r = readInterleavedFloats(raw, off, count);
  if (!r) return null;
  const g = readInterleavedFloats(raw, off + count * 4, count);
  if (!g) return null;
  const b = readInterleavedFloats(raw, off + count * 8, count);
  if (!b) return null;
  return { r, g, b };
}

function readColor3Uint8Array(
  raw: Uint8Array,
  off: number,
  count: number,
): { r: Float32Array; g: Float32Array; b: Float32Array } | null {
  if (
    off < 0 ||
    off > raw.length ||
    count < 0 ||
    count > MAX_SAFE_ARRAY_COUNT ||
    count * 3 > raw.length - off
  ) {
    return null;
  }
  const r = new Float32Array(count);
  const g = new Float32Array(count);
  const b = new Float32Array(count);
  for (let i = 0; i < count; i++) {
    r[i] = raw[off + i] / 255;
    g[i] = raw[off + count + i] / 255;
    b[i] = raw[off + count * 2 + i] / 255;
  }
  return { r, g, b };
}

/**
 * Compute the world-space AABB [min, max, size] of a local-space mesh AABB
 * transformed by position, optional row-major 3x3 rotation matrix, and optional scale.
 * Always returns finite coordinates (falls back to identity/zero on non-finite inputs).
 */
export function computeWorldMeshBounds(
  localMin: readonly [number, number, number],
  localMax: readonly [number, number, number],
  position: readonly [number, number, number],
  rotation?: readonly [number, number, number, number, number, number, number, number, number],
  scale?: readonly [number, number, number],
): { min: [number, number, number]; max: [number, number, number]; size: [number, number, number] } {
  const sx = scale && Number.isFinite(scale[0]) ? scale[0] : 1;
  const sy = scale && Number.isFinite(scale[1]) ? scale[1] : 1;
  const sz = scale && Number.isFinite(scale[2]) ? scale[2] : 1;
  const px = Number.isFinite(position[0]) ? position[0] : 0;
  const py = Number.isFinite(position[1]) ? position[1] : 0;
  const pz = Number.isFinite(position[2]) ? position[2] : 0;

  const lx0 = Number.isFinite(localMin[0]) ? localMin[0] * sx : 0;
  const ly0 = Number.isFinite(localMin[1]) ? localMin[1] * sy : 0;
  const lz0 = Number.isFinite(localMin[2]) ? localMin[2] * sz : 0;
  const lx1 = Number.isFinite(localMax[0]) ? localMax[0] * sx : 0;
  const ly1 = Number.isFinite(localMax[1]) ? localMax[1] * sy : 0;
  const lz1 = Number.isFinite(localMax[2]) ? localMax[2] * sz : 0;

  const cx = (lx0 + lx1) * 0.5;
  const cy = (ly0 + ly1) * 0.5;
  const cz = (lz0 + lz1) * 0.5;
  const ex = Math.abs(lx1 - lx0) * 0.5;
  const ey = Math.abs(ly1 - ly0) * 0.5;
  const ez = Math.abs(lz1 - lz0) * 0.5;

  const r =
    rotation && rotation.length === 9 && rotation.every(Number.isFinite)
      ? rotation
      : ([1, 0, 0, 0, 1, 0, 0, 0, 1] as const);

  const wcx = px + r[0] * cx + r[1] * cy + r[2] * cz;
  const wcy = py + r[3] * cx + r[4] * cy + r[5] * cz;
  const wcz = pz + r[6] * cx + r[7] * cy + r[8] * cz;

  const wex = Math.abs(r[0]) * ex + Math.abs(r[1]) * ey + Math.abs(r[2]) * ez;
  const wey = Math.abs(r[3]) * ex + Math.abs(r[4]) * ey + Math.abs(r[5]) * ez;
  const wez = Math.abs(r[6]) * ex + Math.abs(r[7]) * ey + Math.abs(r[8]) * ez;

  const min: [number, number, number] = [wcx - wex, wcy - wey, wcz - wez];
  const max: [number, number, number] = [wcx + wex, wcy + wey, wcz + wez];
  const size: [number, number, number] = [wex * 2, wey * 2, wez * 2];
  return { min, max, size };
}

export function normalizeRobloxAssetUrl(raw: string | undefined): string | null {
  if (!raw) return null;
  const s = raw.trim();
  if (!s) return null;

  const rbxAssetIdMatch = s.match(/^rbxassetid:\/\/(\d+)/i);
  if (rbxAssetIdMatch) {
    return `/v1/asset/?id=${rbxAssetIdMatch[1]}`;
  }

  const httpMatch = s.match(
    /^https?:\/\/(?:[a-z0-9-]+\.)*roblox\.com\/(?:v1\/)?asset\/?\?(?:[^#]*&)?id=(\d+)(?:&|#|$)/i,
  );
  if (httpMatch) {
    return `/v1/asset/?id=${httpMatch[1]}`;
  }

  if (/^rbxasset:\/\//i.test(s)) {
    const rel = s.replace(/^rbxasset:\/\/+/i, '').replace(/\\/g, '/');
    if (!rel) return null;
    // Reject path traversal or control characters in rbxasset paths.
    if (/[\x00-\x1f]/.test(rel)) return null;
    const segments = rel.split('/').filter((seg) => seg.length > 0 && seg !== '.');
    if (segments.length === 0 || segments.some((seg) => seg === '..')) return null;
    return `/studio-content/${segments.join('/')}`;
  }

  if (s.startsWith('/v1/asset/') || s.startsWith('/studio-content/')) {
    if (/[\x00-\x1f]/.test(s) || s.includes('..')) return null;
    return s;
  }

  if (/^\d+$/.test(s)) {
    return `/v1/asset/?id=${s}`;
  }

  return null;
}

function isPartLikeClass(className: string): boolean {
  return (
    className === 'MeshPart' ||
    BASE_PART_CLASSES.has(className) ||
    CSG_PART_CLASSES.has(className)
  );
}

interface RbxlClassEntry {
  className: string;
  referents: Int32Array;
  names?: string[];
  posX?: Float32Array;
  posY?: Float32Array;
  posZ?: Float32Array;
  rotations?: Mat3[];
  pivotPosX?: Float32Array;
  pivotPosY?: Float32Array;
  pivotPosZ?: Float32Array;
  pivotRotations?: Mat3[];
  canCollide?: Uint8Array;
  canTouch?: Uint8Array;
  canQuery?: Uint8Array;
  anchored?: Uint8Array;
  castShadow?: Uint8Array;
  transparency?: Float32Array;
  reflectance?: Float32Array;
  locked?: Uint8Array;
  material?: Uint32Array;
  materialVariants?: string[];
  partColorR?: Float32Array;
  partColorG?: Float32Array;
  partColorB?: Float32Array;
  collisionGroups?: string[];
  sizeX?: Float32Array;
  sizeY?: Float32Array;
  sizeZ?: Float32Array;
  initSizeX?: Float32Array;
  initSizeY?: Float32Array;
  initSizeZ?: Float32Array;
  meshSizeX?: Float32Array;
  meshSizeY?: Float32Array;
  meshSizeZ?: Float32Array;
  meshIds?: string[];
  meshContents?: string[];
  textureIds?: string[];
  textureContents?: string[];
  colorMaps?: string[];
  colorMapContents?: string[];
  metalnessMaps?: string[];
  metalnessMapContents?: string[];
  normalMaps?: string[];
  normalMapContents?: string[];
  roughnessMaps?: string[];
  roughnessMapContents?: string[];
  texturePacks?: string[];
  texturePackContents?: string[];
  emissiveMasks?: string[];
  emissiveMaskContents?: string[];
  emissiveStrengths?: Float32Array;
  emissiveTintR?: Float32Array;
  emissiveTintG?: Float32Array;
  emissiveTintB?: Float32Array;
  hasSkinnedMesh?: Uint8Array;
  alphaModes?: Uint32Array;
  colorR?: Float32Array;
  colorG?: Float32Array;
  colorB?: Float32Array;
  scaleX?: Float32Array;
  scaleY?: Float32Array;
  scaleZ?: Float32Array;
  offsetX?: Float32Array;
  offsetY?: Float32Array;
  offsetZ?: Float32Array;
  vertexColorX?: Float32Array;
  vertexColorY?: Float32Array;
  vertexColorZ?: Float32Array;
  meshTypes?: Uint32Array;
  doubleSided?: Uint8Array;
  renderFidelity?: Uint32Array;
  collisionFidelity?: Uint32Array;
  fluidFidelity?: Uint32Array;
  usePartColor?: Uint8Array;
  smoothingAngle?: Float32Array;
  assetIds?: string[];
  solidModelContents?: string[];
  meshDataRaw?: Uint8Array[];
  meshData2Indices?: Uint32Array;
}

interface ExtractedCandidate {
  referent: number;
  className: string;
  name: string;
  x: number;
  y: number;
  z: number;
  rotation?: Mat3;
  pivotOffsetPosition?: [number, number, number];
  pivotOffsetRotation?: Mat3;
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  anchored?: boolean;
  castShadow?: boolean;
  transparency?: number;
  collisionGroup?: string;
  sx?: number;
  sy?: number;
  sz?: number;
  meshUrl: string;
  textureUrl?: string;
  scale?: [number, number, number];
  offset?: [number, number, number];
  vertexColor?: [number, number, number];
  meshType?: number;
  fitToPartSize: boolean;
  doubleSided?: boolean;
  hasSkinnedMesh?: boolean;
  renderFidelity?: number;
  collisionFidelity?: number;
  fluidFidelity?: number;
  initialSize?: [number, number, number];
  usePartColor?: boolean;
  smoothingAngle?: number;
  solidModelUrl?: string;
  pbr?: RbxlSurfaceAppearancePbr;
  csgMeshData?: Uint8Array;
}

function extractRbxlMeshCandidates(
  bytes: Uint8Array,
  options?: ExtractRbxlPartMeshesOptions,
): ExtractedCandidate[] {
  if (!bytes || bytes.length < 32 || !matchesMagic(bytes)) {
    return [];
  }

  const zstdDecompress = options?.zstdDecompress;
  const maxUncomp =
    options?.maxUncompressedChunkBytes && options.maxUncompressedChunkBytes > 0
      ? options.maxUncompressedChunkBytes
      : DEFAULT_MAX_UNCOMPRESSED_CHUNK_BYTES;

  const classesById = new Map<number, RbxlClassEntry>();
  const parentByChild = new Map<number, number>();
  let sharedStrings: Uint8Array[] = [];

  let off = 32;
  while (off + 16 <= bytes.length) {
    const c0 = bytes[off];
    const c1 = bytes[off + 1];
    const c2 = bytes[off + 2];
    const c3 = bytes[off + 3];
    const compLen = readU32LE(bytes, off + 4);
    const uncompLen = readU32LE(bytes, off + 8);
    off += 16;
    const payloadStart = off;
    const step = compLen > 0 ? compLen : uncompLen;
    if (payloadStart + step > bytes.length) break;
    off += step;

    // END\0
    if (c0 === 0x45 && c1 === 0x4e && c2 === 0x44 && c3 === 0x00) {
      break;
    }

    // SSTR (SharedStrings table for MeshData2 / PhysicsData)
    if (c0 === 0x53 && c1 === 0x53 && c2 === 0x54 && c3 === 0x52) {
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, maxUncomp, zstdDecompress);
      if (!raw) continue;
      const parsed = readSharedStringChunk(raw);
      if (parsed) {
        for (let i = 0; i < parsed.length; i++) {
          sharedStrings.push(parsed[i]);
        }
      }
      continue;
    }

    // INST
    if (c0 === 0x49 && c1 === 0x4e && c2 === 0x53 && c3 === 0x54) {
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, maxUncomp, zstdDecompress);
      if (!raw || raw.length < 13) continue;
      const cid = readU32LE(raw, 0);
      const nameLen = readU32LE(raw, 4);
      if (8 + nameLen + 5 > raw.length) continue;
      const className = readAscii(raw, 8, nameLen);
      if (!TARGET_CLASSES.has(className)) continue;
      const formatOff = 8 + nameLen;
      if (raw[formatOff] > 1) continue;
      const count = readU32LE(raw, formatOff + 1);
      const referents = readReferents(raw, formatOff + 5, count);
      if (!referents) continue;
      classesById.set(cid, { className, referents });
      continue;
    }

    // PROP
    if (c0 === 0x50 && c1 === 0x52 && c2 === 0x4f && c3 === 0x50) {
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, maxUncomp, zstdDecompress);
      if (!raw || raw.length < 9) continue;
      const cid = readU32LE(raw, 0);
      const cls = classesById.get(cid);
      if (!cls) continue;
      const propNameLen = readU32LE(raw, 4);
      if (8 + propNameLen + 1 > raw.length) continue;
      const propName = readAscii(raw, 8, propNameLen);
      const typeId = raw[8 + propNameLen];
      const dataOff = 9 + propNameLen;
      const count = cls.referents.length;
      if (count <= 0) continue;

      if (propName === 'Name' && typeId === PROP_STRING) {
        if (isPartLikeClass(cls.className)) {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.names = arr;
        }
      } else if (propName === 'CFrame' && (typeId === PROP_CFRAME || typeId === PROP_QUATERNION)) {
        if (isPartLikeClass(cls.className)) {
          const cf = readCFrameTransforms(raw, dataOff, count, typeId === PROP_QUATERNION);
          if (cf) {
            cls.posX = cf.x;
            cls.posY = cf.y;
            cls.posZ = cf.z;
            cls.rotations = cf.rotations;
          }
        }
      } else if (propName === 'PivotOffset' && (typeId === PROP_CFRAME || typeId === PROP_QUATERNION)) {
        if (isPartLikeClass(cls.className)) {
          const cf = readCFrameTransforms(raw, dataOff, count, typeId === PROP_QUATERNION);
          if (cf) {
            cls.pivotPosX = cf.x;
            cls.pivotPosY = cf.y;
            cls.pivotPosZ = cf.z;
            cls.pivotRotations = cf.rotations;
          }
        }
      } else if (propName === 'CanCollide' && typeId === PROP_BOOL) {
        if (isPartLikeClass(cls.className)) {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.canCollide = arr;
        }
      } else if (propName === 'CanTouch' && typeId === PROP_BOOL) {
        if (isPartLikeClass(cls.className)) {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.canTouch = arr;
        }
      } else if (propName === 'CanQuery' && typeId === PROP_BOOL) {
        if (isPartLikeClass(cls.className)) {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.canQuery = arr;
        }
      } else if (propName === 'Anchored' && typeId === PROP_BOOL) {
        if (isPartLikeClass(cls.className)) {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.anchored = arr;
        }
      } else if (propName === 'CastShadow' && typeId === PROP_BOOL) {
        if (isPartLikeClass(cls.className)) {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.castShadow = arr;
        }
      } else if (propName === 'Transparency' && typeId === PROP_FLOAT32) {
        if (isPartLikeClass(cls.className)) {
          const arr = readInterleavedFloats(raw, dataOff, count);
          if (arr) cls.transparency = arr;
        }
      } else if (propName === 'Reflectance' && typeId === PROP_FLOAT32) {
        if (isPartLikeClass(cls.className)) {
          const arr = readInterleavedFloats(raw, dataOff, count);
          if (arr) cls.reflectance = arr;
        }
      } else if (propName === 'Locked' && typeId === PROP_BOOL) {
        if (isPartLikeClass(cls.className)) {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.locked = arr;
        }
      } else if (propName === 'Material' && typeId === PROP_ENUM) {
        if (isPartLikeClass(cls.className)) {
          const arr = readInterleavedU32BE(raw, dataOff, count);
          if (arr) cls.material = arr;
        }
      } else if (propName === 'MaterialVariant' && typeId === PROP_STRING) {
        if (isPartLikeClass(cls.className)) {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.materialVariants = arr;
        }
      } else if (propName === 'Color3uint8' && typeId === PROP_COLOR3_UINT8) {
        if (isPartLikeClass(cls.className)) {
          const col = readColor3Uint8Array(raw, dataOff, count);
          if (col) {
            cls.partColorR = col.r;
            cls.partColorG = col.g;
            cls.partColorB = col.b;
          }
        }
      } else if (propName === 'CollisionGroup' && typeId === PROP_STRING) {
        if (isPartLikeClass(cls.className)) {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.collisionGroups = arr;
        }
      } else if (propName === 'WorldPivotData' && typeId === PROP_OPTIONAL_CFRAME) {
        if (isPartLikeClass(cls.className) && !cls.posX) {
          const optCf = readOptionalCFrameTransforms(raw, dataOff, count);
          if (optCf) {
            const px = new Float32Array(count);
            const py = new Float32Array(count);
            const pz = new Float32Array(count);
            const rots: Mat3[] = new Array(count);
            for (let i = 0; i < count; i++) {
              if (optCf.present[i]) {
                px[i] = optCf.x[i];
                py[i] = optCf.y[i];
                pz[i] = optCf.z[i];
                rots[i] = optCf.rotations[i];
              } else {
                rots[i] = [1, 0, 0, 0, 1, 0, 0, 0, 1];
              }
            }
            cls.posX = px;
            cls.posY = py;
            cls.posZ = pz;
            cls.rotations = rots;
          }
        }
      } else if ((propName === 'size' || propName === 'Size') && typeId === PROP_VECTOR3) {
        if (isPartLikeClass(cls.className)) {
          const vec = readVector3Array(raw, dataOff, count);
          if (vec) {
            cls.sizeX = vec.x;
            cls.sizeY = vec.y;
            cls.sizeZ = vec.z;
          }
        }
      } else if (propName === 'InitialSize' && typeId === PROP_VECTOR3) {
        if (cls.className === 'MeshPart' || CSG_PART_CLASSES.has(cls.className)) {
          const vec = readVector3Array(raw, dataOff, count);
          if (vec) {
            cls.initSizeX = vec.x;
            cls.initSizeY = vec.y;
            cls.initSizeZ = vec.z;
          }
        }
      } else if (propName === 'MeshSize' && typeId === PROP_VECTOR3) {
        if (cls.className === 'MeshPart' || CSG_PART_CLASSES.has(cls.className)) {
          const vec = readVector3Array(raw, dataOff, count);
          if (vec) {
            cls.meshSizeX = vec.x;
            cls.meshSizeY = vec.y;
            cls.meshSizeZ = vec.z;
          }
        }
      } else if (propName === 'MeshId' && typeId === PROP_STRING) {
        if (cls.className === 'MeshPart' || MESH_CHILD_CLASSES.has(cls.className)) {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.meshIds = arr;
        }
      } else if (propName === 'MeshContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'MeshPart' || MESH_CHILD_CLASSES.has(cls.className)) {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.meshContents = arr;
        }
      } else if ((propName === 'TextureID' || propName === 'TextureId') && typeId === PROP_STRING) {
        if (cls.className === 'MeshPart' || MESH_CHILD_CLASSES.has(cls.className)) {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.textureIds = arr;
        }
      } else if (propName === 'TextureContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'MeshPart' || MESH_CHILD_CLASSES.has(cls.className)) {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.textureContents = arr;
        }
      } else if (propName === 'DoubleSided' && typeId === PROP_BOOL) {
        if (cls.className === 'MeshPart') {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.doubleSided = arr;
        }
      } else if (propName === 'HasSkinnedMesh' && typeId === PROP_BOOL) {
        if (cls.className === 'MeshPart') {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.hasSkinnedMesh = arr;
        }
      } else if (propName === 'RenderFidelity' && typeId === PROP_ENUM) {
        if (cls.className === 'MeshPart' || CSG_PART_CLASSES.has(cls.className)) {
          const arr = readInterleavedU32BE(raw, dataOff, count);
          if (arr) cls.renderFidelity = arr;
        }
      } else if (propName === 'CollisionFidelity' && typeId === PROP_ENUM) {
        if (cls.className === 'MeshPart' || CSG_PART_CLASSES.has(cls.className)) {
          const arr = readInterleavedU32BE(raw, dataOff, count);
          if (arr) cls.collisionFidelity = arr;
        }
      } else if (propName === 'FluidFidelity' && typeId === PROP_ENUM) {
        if (cls.className === 'MeshPart' || CSG_PART_CLASSES.has(cls.className)) {
          const arr = readInterleavedU32BE(raw, dataOff, count);
          if (arr) cls.fluidFidelity = arr;
        }
      } else if (propName === 'MeshData' && typeId === PROP_STRING) {
        if (CSG_PART_CLASSES.has(cls.className)) {
          const arr = readBinaryStringArray(raw, dataOff, count);
          if (arr) cls.meshDataRaw = arr;
        }
      } else if (propName === 'MeshData2' && typeId === PROP_SHARED_STRING) {
        if (CSG_PART_CLASSES.has(cls.className)) {
          const arr = readSharedStringIndices(raw, dataOff, count);
          if (arr) cls.meshData2Indices = arr;
        }
      } else if (propName === 'UsePartColor' && typeId === PROP_BOOL) {
        if (CSG_PART_CLASSES.has(cls.className)) {
          const arr = readBoolArray(raw, dataOff, count);
          if (arr) cls.usePartColor = arr;
        }
      } else if (propName === 'SmoothingAngle' && typeId === PROP_FLOAT32) {
        if (CSG_PART_CLASSES.has(cls.className)) {
          const arr = readInterleavedFloats(raw, dataOff, count);
          if (arr) cls.smoothingAngle = arr;
        }
      } else if (propName === 'AssetId' && typeId === PROP_STRING) {
        if (CSG_PART_CLASSES.has(cls.className)) {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.assetIds = arr;
        }
      } else if (propName === 'SolidModelContent' && typeId === PROP_CONTENT) {
        if (CSG_PART_CLASSES.has(cls.className)) {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.solidModelContents = arr;
        }
      } else if (propName === 'ColorMap' && typeId === PROP_STRING) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.colorMaps = arr;
        }
      } else if (propName === 'ColorMapContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.colorMapContents = arr;
        }
      } else if (propName === 'MetalnessMap' && typeId === PROP_STRING) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.metalnessMaps = arr;
        }
      } else if (propName === 'MetalnessMapContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.metalnessMapContents = arr;
        }
      } else if (propName === 'NormalMap' && typeId === PROP_STRING) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.normalMaps = arr;
        }
      } else if (propName === 'NormalMapContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.normalMapContents = arr;
        }
      } else if (propName === 'RoughnessMap' && typeId === PROP_STRING) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.roughnessMaps = arr;
        }
      } else if (propName === 'RoughnessMapContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.roughnessMapContents = arr;
        }
      } else if (propName === 'TexturePack' && typeId === PROP_STRING) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.texturePacks = arr;
        }
      } else if (propName === 'TexturePackContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.texturePackContents = arr;
        }
      } else if (propName === 'EmissiveMask' && typeId === PROP_STRING) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.emissiveMasks = arr;
        }
      } else if (propName === 'EmissiveMaskContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.emissiveMaskContents = arr;
        }
      } else if (propName === 'EmissiveStrength' && typeId === PROP_FLOAT32) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readInterleavedFloats(raw, dataOff, count);
          if (arr) cls.emissiveStrengths = arr;
        }
      } else if (propName === 'EmissiveTint' && (typeId === PROP_COLOR3 || typeId === PROP_COLOR3_UINT8)) {
        if (cls.className === 'SurfaceAppearance') {
          const col =
            typeId === PROP_COLOR3_UINT8
              ? readColor3Uint8Array(raw, dataOff, count)
              : readColor3Array(raw, dataOff, count);
          if (col) {
            cls.emissiveTintR = col.r;
            cls.emissiveTintG = col.g;
            cls.emissiveTintB = col.b;
          }
        }
      } else if (propName === 'AlphaMode' && typeId === PROP_ENUM) {
        if (cls.className === 'SurfaceAppearance') {
          const arr = readInterleavedU32BE(raw, dataOff, count);
          if (arr) cls.alphaModes = arr;
        }
      } else if (propName === 'Color' && (typeId === PROP_COLOR3 || typeId === PROP_COLOR3_UINT8)) {
        if (cls.className === 'SurfaceAppearance') {
          const col =
            typeId === PROP_COLOR3_UINT8
              ? readColor3Uint8Array(raw, dataOff, count)
              : readColor3Array(raw, dataOff, count);
          if (col) {
            cls.colorR = col.r;
            cls.colorG = col.g;
            cls.colorB = col.b;
          }
        } else if (isPartLikeClass(cls.className) && !cls.partColorR) {
          const col =
            typeId === PROP_COLOR3_UINT8
              ? readColor3Uint8Array(raw, dataOff, count)
              : readColor3Array(raw, dataOff, count);
          if (col) {
            cls.partColorR = col.r;
            cls.partColorG = col.g;
            cls.partColorB = col.b;
          }
        }
      } else if (propName === 'Scale' && typeId === PROP_VECTOR3) {
        if (MESH_CHILD_CLASSES.has(cls.className)) {
          const vec = readVector3Array(raw, dataOff, count);
          if (vec) {
            cls.scaleX = vec.x;
            cls.scaleY = vec.y;
            cls.scaleZ = vec.z;
          }
        }
      } else if (propName === 'Offset' && typeId === PROP_VECTOR3) {
        if (MESH_CHILD_CLASSES.has(cls.className)) {
          const vec = readVector3Array(raw, dataOff, count);
          if (vec) {
            cls.offsetX = vec.x;
            cls.offsetY = vec.y;
            cls.offsetZ = vec.z;
          }
        }
      } else if (propName === 'VertexColor' && typeId === PROP_VECTOR3) {
        if (MESH_CHILD_CLASSES.has(cls.className)) {
          const vec = readVector3Array(raw, dataOff, count);
          if (vec) {
            cls.vertexColorX = vec.x;
            cls.vertexColorY = vec.y;
            cls.vertexColorZ = vec.z;
          }
        }
      } else if (propName === 'MeshType' && typeId === PROP_ENUM) {
        if (cls.className === 'SpecialMesh') {
          const arr = readInterleavedU32BE(raw, dataOff, count);
          if (arr) cls.meshTypes = arr;
        }
      }
      continue;
    }

    // PRNT
    if (c0 === 0x50 && c1 === 0x52 && c2 === 0x4e && c3 === 0x54) {
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, maxUncomp, zstdDecompress);
      if (!raw || raw.length < 5 || raw[0] !== 0) continue;
      const count = readU32LE(raw, 1);
      const children = readReferents(raw, 5, count);
      const parents = readReferents(raw, 5 + count * 4, count);
      if (!children || !parents) continue;
      for (let i = 0; i < count; i++) {
        parentByChild.set(children[i], parents[i]);
      }
      continue;
    }
  }

  // Index SpecialMesh / FileMesh and SurfaceAppearance children by their parent referent.
  const specialMeshByParent = new Map<number, {
    meshUrl: string;
    textureUrl?: string;
    scale: [number, number, number];
    offset?: [number, number, number];
    vertexColor?: [number, number, number];
    meshType?: number;
  }>();
  const surfacePbrByParent = new Map<number, RbxlSurfaceAppearancePbr>();

  const includePrimitiveMeshes = options?.includePrimitiveMeshes === true;
  for (const cls of classesById.values()) {
    const count = cls.referents.length;
    if (MESH_CHILD_CLASSES.has(cls.className)) {
      for (let i = 0; i < count; i++) {
        const ref = cls.referents[i];
        const parentRef = parentByChild.get(ref);
        if (parentRef === undefined) continue;
        let meshType: number | undefined;
        let meshUrl: string | null = null;
        if (cls.className === 'BlockMesh') {
          if (!includePrimitiveMeshes) continue;
          meshType = SPECIAL_MESH_TYPE_BRICK;
          meshUrl = '';
        } else if (cls.className === 'CylinderMesh') {
          if (!includePrimitiveMeshes) continue;
          meshType = SPECIAL_MESH_TYPE_CYLINDER;
          meshUrl = '';
        } else if (cls.className === 'SpecialMesh') {
          meshType = cls.meshTypes?.[i];
          const isFileMesh = meshType === undefined || meshType === SPECIAL_MESH_TYPE_FILE_MESH;
          if (isFileMesh) {
            meshUrl =
              normalizeRobloxAssetUrl(cls.meshIds?.[i]) ||
              normalizeRobloxAssetUrl(cls.meshContents?.[i]);
            if (!meshUrl) continue;
          } else if (includePrimitiveMeshes) {
            meshUrl = '';
          } else {
            continue;
          }
        } else {
          // FileMesh
          meshType = SPECIAL_MESH_TYPE_FILE_MESH;
          meshUrl =
            normalizeRobloxAssetUrl(cls.meshIds?.[i]) ||
            normalizeRobloxAssetUrl(cls.meshContents?.[i]);
          if (!meshUrl) continue;
        }
        const textureUrl =
          normalizeRobloxAssetUrl(cls.textureIds?.[i]) ||
          normalizeRobloxAssetUrl(cls.textureContents?.[i]) ||
          undefined;
        const sx = cls.scaleX ? cls.scaleX[i] : 1;
        const sy = cls.scaleY ? cls.scaleY[i] : 1;
        const sz = cls.scaleZ ? cls.scaleZ[i] : 1;
        const scale: [number, number, number] = [
          Number.isFinite(sx) && sx !== 0 ? sx : 1,
          Number.isFinite(sy) && sy !== 0 ? sy : 1,
          Number.isFinite(sz) && sz !== 0 ? sz : 1,
        ];
        let offset: [number, number, number] | undefined;
        if (cls.offsetX && cls.offsetY && cls.offsetZ) {
          const ox = cls.offsetX[i];
          const oy = cls.offsetY[i];
          const oz = cls.offsetZ[i];
          if (
            Number.isFinite(ox) &&
            Number.isFinite(oy) &&
            Number.isFinite(oz) &&
            (ox !== 0 || oy !== 0 || oz !== 0)
          ) {
            offset = [ox, oy, oz];
          }
        }
        let vertexColor: [number, number, number] | undefined;
        if (cls.vertexColorX && cls.vertexColorY && cls.vertexColorZ) {
          const vx = cls.vertexColorX[i];
          const vy = cls.vertexColorY[i];
          const vz = cls.vertexColorZ[i];
          if (
            Number.isFinite(vx) &&
            Number.isFinite(vy) &&
            Number.isFinite(vz) &&
            (vx !== 1 || vy !== 1 || vz !== 1)
          ) {
            vertexColor = [vx, vy, vz];
          }
        }
        if (!specialMeshByParent.has(parentRef)) {
          specialMeshByParent.set(parentRef, {
            meshUrl,
            textureUrl,
            scale,
            offset,
            vertexColor,
            meshType,
          });
        }
      }
    } else if (cls.className === 'SurfaceAppearance') {
      for (let i = 0; i < count; i++) {
        const ref = cls.referents[i];
        const parentRef = parentByChild.get(ref);
        if (parentRef === undefined || surfacePbrByParent.has(parentRef)) continue;
        const colorMap = normalizeRobloxAssetUrl(cls.colorMaps?.[i] || cls.colorMapContents?.[i]) ?? undefined;
        const metalnessMap =
          normalizeRobloxAssetUrl(cls.metalnessMaps?.[i] || cls.metalnessMapContents?.[i]) ?? undefined;
        const normalMap =
          normalizeRobloxAssetUrl(cls.normalMaps?.[i] || cls.normalMapContents?.[i]) ?? undefined;
        const roughnessMap =
          normalizeRobloxAssetUrl(cls.roughnessMaps?.[i] || cls.roughnessMapContents?.[i]) ?? undefined;
        const texturePack =
          normalizeRobloxAssetUrl(cls.texturePacks?.[i] || cls.texturePackContents?.[i]) ?? undefined;
        const emissiveMask =
          normalizeRobloxAssetUrl(cls.emissiveMasks?.[i] || cls.emissiveMaskContents?.[i]) ?? undefined;
        const rawEmStr = cls.emissiveStrengths ? cls.emissiveStrengths[i] : undefined;
        const emissiveStrength =
          rawEmStr !== undefined && Number.isFinite(rawEmStr) && rawEmStr >= 0
            ? rawEmStr
            : undefined;
        let emissiveTint: [number, number, number] | undefined;
        if (cls.emissiveTintR && cls.emissiveTintG && cls.emissiveTintB) {
          const r = cls.emissiveTintR[i];
          const g = cls.emissiveTintG[i];
          const b = cls.emissiveTintB[i];
          if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
            emissiveTint = [r, g, b];
          }
        }
        const alphaMode = cls.alphaModes ? cls.alphaModes[i] : undefined;
        let color: [number, number, number] | undefined;
        if (cls.colorR && cls.colorG && cls.colorB) {
          const r = cls.colorR[i];
          const g = cls.colorG[i];
          const b = cls.colorB[i];
          if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
            color = [r, g, b];
          }
        }
        if (
          colorMap ||
          metalnessMap ||
          normalMap ||
          roughnessMap ||
          texturePack ||
          emissiveMask ||
          emissiveStrength !== undefined ||
          emissiveTint ||
          alphaMode !== undefined ||
          color
        ) {
          const pbr: RbxlSurfaceAppearancePbr = {};
          if (colorMap) pbr.colorMap = colorMap;
          if (metalnessMap) pbr.metalnessMap = metalnessMap;
          if (normalMap) pbr.normalMap = normalMap;
          if (roughnessMap) pbr.roughnessMap = roughnessMap;
          if (texturePack) pbr.texturePack = texturePack;
          if (emissiveMask) pbr.emissiveMask = emissiveMask;
          if (emissiveStrength !== undefined) pbr.emissiveStrength = emissiveStrength;
          if (emissiveTint) pbr.emissiveTint = emissiveTint;
          if (alphaMode !== undefined) pbr.alphaMode = alphaMode;
          if (color) pbr.color = color;
          surfacePbrByParent.set(parentRef, pbr);
        }
      }
    }
  }

  // Gather mesh-bearing candidates.
  const candidates: ExtractedCandidate[] = [];
  for (const cls of classesById.values()) {
    const count = cls.referents.length;
    if (cls.className === 'MeshPart') {
      for (let i = 0; i < count; i++) {
        const ref = cls.referents[i];
        const name = cls.names?.[i] ?? '';
        const x = cls.posX ? cls.posX[i] : 0;
        const y = cls.posY ? cls.posY[i] : 0;
        const z = cls.posZ ? cls.posZ[i] : 0;
        if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) continue;

        const meshUrl =
          normalizeRobloxAssetUrl(cls.meshIds?.[i]) ||
          normalizeRobloxAssetUrl(cls.meshContents?.[i]);
        if (!meshUrl) continue;

        const pbr = surfacePbrByParent.get(ref);
        // SurfaceAppearance.ColorMap overrides MeshPart.TextureID in Roblox Studio.
        const textureUrl =
          pbr?.colorMap ||
          normalizeRobloxAssetUrl(cls.textureIds?.[i]) ||
          normalizeRobloxAssetUrl(cls.textureContents?.[i]) ||
          undefined;

        let initialSize: [number, number, number] | undefined;
        if (cls.meshSizeX && cls.meshSizeY && cls.meshSizeZ) {
          const mx = cls.meshSizeX[i];
          const my = cls.meshSizeY[i];
          const mz = cls.meshSizeZ[i];
          if (Number.isFinite(mx) && Number.isFinite(my) && Number.isFinite(mz) && mx > 0 && my > 0 && mz > 0) {
            initialSize = [mx, my, mz];
          }
        }
        if (!initialSize && cls.initSizeX && cls.initSizeY && cls.initSizeZ) {
          const ix = cls.initSizeX[i];
          const iy = cls.initSizeY[i];
          const iz = cls.initSizeZ[i];
          if (Number.isFinite(ix) && Number.isFinite(iy) && Number.isFinite(iz) && ix > 0 && iy > 0 && iz > 0) {
            initialSize = [ix, iy, iz];
          }
        }

        candidates.push({
          referent: ref,
          className: cls.className,
          name,
          x,
          y,
          z,
          rotation: cls.rotations?.[i],
          pivotOffsetPosition:
            cls.pivotPosX && cls.pivotPosY && cls.pivotPosZ &&
            Number.isFinite(cls.pivotPosX[i]) && Number.isFinite(cls.pivotPosY[i]) && Number.isFinite(cls.pivotPosZ[i])
              ? [cls.pivotPosX[i], cls.pivotPosY[i], cls.pivotPosZ[i]]
              : undefined,
          pivotOffsetRotation: cls.pivotRotations?.[i],
          canCollide: cls.canCollide ? cls.canCollide[i] !== 0 : undefined,
          canTouch: cls.canTouch ? cls.canTouch[i] !== 0 : undefined,
          canQuery: cls.canQuery ? cls.canQuery[i] !== 0 : undefined,
          anchored: cls.anchored ? cls.anchored[i] !== 0 : undefined,
          castShadow: cls.castShadow ? cls.castShadow[i] !== 0 : undefined,
          transparency:
            cls.transparency && Number.isFinite(cls.transparency[i])
              ? Math.max(0, Math.min(1, cls.transparency[i]))
              : undefined,
          reflectance:
            cls.reflectance && Number.isFinite(cls.reflectance[i])
              ? Math.max(0, Math.min(1, cls.reflectance[i]))
              : undefined,
          locked: cls.locked ? cls.locked[i] !== 0 : undefined,
          material: cls.material ? cls.material[i] : undefined,
          materialVariant: cls.materialVariants?.[i] || undefined,
          color:
            cls.partColorR && cls.partColorG && cls.partColorB &&
            Number.isFinite(cls.partColorR[i]) &&
            Number.isFinite(cls.partColorG[i]) &&
            Number.isFinite(cls.partColorB[i])
              ? [cls.partColorR[i], cls.partColorG[i], cls.partColorB[i]]
              : undefined,
          collisionGroup: cls.collisionGroups?.[i] || undefined,
          sx: cls.sizeX ? cls.sizeX[i] : undefined,
          sy: cls.sizeY ? cls.sizeY[i] : undefined,
          sz: cls.sizeZ ? cls.sizeZ[i] : undefined,
          meshUrl,
          textureUrl,
          fitToPartSize: true,
          doubleSided: cls.doubleSided ? cls.doubleSided[i] !== 0 : undefined,
          hasSkinnedMesh: cls.hasSkinnedMesh ? cls.hasSkinnedMesh[i] !== 0 : undefined,
          renderFidelity: cls.renderFidelity ? cls.renderFidelity[i] : undefined,
          collisionFidelity: cls.collisionFidelity ? cls.collisionFidelity[i] : undefined,
          fluidFidelity: cls.fluidFidelity ? cls.fluidFidelity[i] : undefined,
          initialSize,
          pbr,
        });
      }
    } else if (CSG_PART_CLASSES.has(cls.className)) {
      for (let i = 0; i < count; i++) {
        const ref = cls.referents[i];
        const name = cls.names?.[i] ?? '';
        const x = cls.posX ? cls.posX[i] : 0;
        const y = cls.posY ? cls.posY[i] : 0;
        const z = cls.posZ ? cls.posZ[i] : 0;
        if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) continue;

        let csgBytes: Uint8Array | undefined;
        if (cls.meshData2Indices) {
          const idx = cls.meshData2Indices[i];
          if (idx < sharedStrings.length && sharedStrings[idx].length > 0) {
            csgBytes = sharedStrings[idx];
          }
        }
        if (!csgBytes && cls.meshDataRaw && cls.meshDataRaw[i] && cls.meshDataRaw[i].length > 0) {
          csgBytes = cls.meshDataRaw[i];
        }
        const sm = specialMeshByParent.get(ref);
        const solidModelUrl =
          normalizeRobloxAssetUrl(cls.assetIds?.[i]) ||
          normalizeRobloxAssetUrl(cls.solidModelContents?.[i]) ||
          undefined;
        if (!csgBytes && !sm && !solidModelUrl) continue;

        const pbr = surfacePbrByParent.get(ref);
        const textureUrl = pbr?.colorMap || sm?.textureUrl || undefined;

        let initialSize: [number, number, number] | undefined;
        if (cls.meshSizeX && cls.meshSizeY && cls.meshSizeZ) {
          const mx = cls.meshSizeX[i];
          const my = cls.meshSizeY[i];
          const mz = cls.meshSizeZ[i];
          if (Number.isFinite(mx) && Number.isFinite(my) && Number.isFinite(mz) && mx > 0 && my > 0 && mz > 0) {
            initialSize = [mx, my, mz];
          }
        }
        if (!initialSize && cls.initSizeX && cls.initSizeY && cls.initSizeZ) {
          const ix = cls.initSizeX[i];
          const iy = cls.initSizeY[i];
          const iz = cls.initSizeZ[i];
          if (Number.isFinite(ix) && Number.isFinite(iy) && Number.isFinite(iz) && ix > 0 && iy > 0 && iz > 0) {
            initialSize = [ix, iy, iz];
          }
        }

        const rawSmooth = cls.smoothingAngle ? cls.smoothingAngle[i] : undefined;
        const smoothingAngle =
          rawSmooth !== undefined && Number.isFinite(rawSmooth)
            ? Math.max(0, Math.min(180, rawSmooth))
            : undefined;

        candidates.push({
          referent: ref,
          className: cls.className,
          name,
          x,
          y,
          z,
          rotation: cls.rotations?.[i],
          pivotOffsetPosition:
            cls.pivotPosX && cls.pivotPosY && cls.pivotPosZ &&
            Number.isFinite(cls.pivotPosX[i]) && Number.isFinite(cls.pivotPosY[i]) && Number.isFinite(cls.pivotPosZ[i])
              ? [cls.pivotPosX[i], cls.pivotPosY[i], cls.pivotPosZ[i]]
              : undefined,
          pivotOffsetRotation: cls.pivotRotations?.[i],
          canCollide: cls.canCollide ? cls.canCollide[i] !== 0 : undefined,
          canTouch: cls.canTouch ? cls.canTouch[i] !== 0 : undefined,
          canQuery: cls.canQuery ? cls.canQuery[i] !== 0 : undefined,
          anchored: cls.anchored ? cls.anchored[i] !== 0 : undefined,
          castShadow: cls.castShadow ? cls.castShadow[i] !== 0 : undefined,
          transparency:
            cls.transparency && Number.isFinite(cls.transparency[i])
              ? Math.max(0, Math.min(1, cls.transparency[i]))
              : undefined,
          reflectance:
            cls.reflectance && Number.isFinite(cls.reflectance[i])
              ? Math.max(0, Math.min(1, cls.reflectance[i]))
              : undefined,
          locked: cls.locked ? cls.locked[i] !== 0 : undefined,
          material: cls.material ? cls.material[i] : undefined,
          materialVariant: cls.materialVariants?.[i] || undefined,
          color:
            cls.partColorR && cls.partColorG && cls.partColorB &&
            Number.isFinite(cls.partColorR[i]) &&
            Number.isFinite(cls.partColorG[i]) &&
            Number.isFinite(cls.partColorB[i])
              ? [cls.partColorR[i], cls.partColorG[i], cls.partColorB[i]]
              : undefined,
          collisionGroup: cls.collisionGroups?.[i] || undefined,
          sx: cls.sizeX ? cls.sizeX[i] : undefined,
          sy: cls.sizeY ? cls.sizeY[i] : undefined,
          sz: cls.sizeZ ? cls.sizeZ[i] : undefined,
          // Keep meshUrl empty when there is no external mesh URL so callers like
          // setPartMesh() never attempt an invalid fetch('csg://...') request.
          meshUrl: sm ? sm.meshUrl : '',
          textureUrl,
          scale: sm?.scale,
          offset: sm?.offset,
          vertexColor: sm?.vertexColor,
          meshType: sm?.meshType,
          fitToPartSize: !sm,
          renderFidelity: cls.renderFidelity ? cls.renderFidelity[i] : undefined,
          collisionFidelity: cls.collisionFidelity ? cls.collisionFidelity[i] : undefined,
          fluidFidelity: cls.fluidFidelity ? cls.fluidFidelity[i] : undefined,
          initialSize,
          usePartColor: cls.usePartColor ? cls.usePartColor[i] !== 0 : undefined,
          smoothingAngle,
          solidModelUrl,
          pbr,
          csgMeshData: csgBytes,
        });
      }
    } else if (BASE_PART_CLASSES.has(cls.className)) {
      for (let i = 0; i < count; i++) {
        const ref = cls.referents[i];
        const sm = specialMeshByParent.get(ref);
        if (!sm) continue;
        const name = cls.names?.[i] ?? '';
        const x = cls.posX ? cls.posX[i] : 0;
        const y = cls.posY ? cls.posY[i] : 0;
        const z = cls.posZ ? cls.posZ[i] : 0;
        if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) continue;

        const pbr = surfacePbrByParent.get(ref);
        const textureUrl = pbr?.colorMap || sm.textureUrl || undefined;
        candidates.push({
          referent: ref,
          className: cls.className,
          name,
          x,
          y,
          z,
          rotation: cls.rotations?.[i],
          pivotOffsetPosition:
            cls.pivotPosX && cls.pivotPosY && cls.pivotPosZ &&
            Number.isFinite(cls.pivotPosX[i]) && Number.isFinite(cls.pivotPosY[i]) && Number.isFinite(cls.pivotPosZ[i])
              ? [cls.pivotPosX[i], cls.pivotPosY[i], cls.pivotPosZ[i]]
              : undefined,
          pivotOffsetRotation: cls.pivotRotations?.[i],
          canCollide: cls.canCollide ? cls.canCollide[i] !== 0 : undefined,
          canTouch: cls.canTouch ? cls.canTouch[i] !== 0 : undefined,
          canQuery: cls.canQuery ? cls.canQuery[i] !== 0 : undefined,
          anchored: cls.anchored ? cls.anchored[i] !== 0 : undefined,
          castShadow: cls.castShadow ? cls.castShadow[i] !== 0 : undefined,
          transparency:
            cls.transparency && Number.isFinite(cls.transparency[i])
              ? Math.max(0, Math.min(1, cls.transparency[i]))
              : undefined,
          reflectance:
            cls.reflectance && Number.isFinite(cls.reflectance[i])
              ? Math.max(0, Math.min(1, cls.reflectance[i]))
              : undefined,
          locked: cls.locked ? cls.locked[i] !== 0 : undefined,
          material: cls.material ? cls.material[i] : undefined,
          materialVariant: cls.materialVariants?.[i] || undefined,
          color:
            cls.partColorR && cls.partColorG && cls.partColorB &&
            Number.isFinite(cls.partColorR[i]) &&
            Number.isFinite(cls.partColorG[i]) &&
            Number.isFinite(cls.partColorB[i])
              ? [cls.partColorR[i], cls.partColorG[i], cls.partColorB[i]]
              : undefined,
          collisionGroup: cls.collisionGroups?.[i] || undefined,
          sx: cls.sizeX ? cls.sizeX[i] : undefined,
          sy: cls.sizeY ? cls.sizeY[i] : undefined,
          sz: cls.sizeZ ? cls.sizeZ[i] : undefined,
          meshUrl: sm.meshUrl,
          textureUrl,
          scale: sm.scale,
          offset: sm.offset,
          vertexColor: sm.vertexColor,
          meshType: sm.meshType,
          fitToPartSize: false,
          pbr,
        });
      }
    }
  }

  return candidates;
}

/**
 * Extract all mesh-bearing instances (MeshPart, SpecialMesh/FileMesh, CSG PartOperation/UnionOperation)
 * directly from a binary `.rbxl`/`.rbxm` buffer without requiring a pre-populated scene part list.
 */
export function extractRbxlMeshInventory(
  bytes: Uint8Array,
  options?: ExtractRbxlPartMeshesOptions,
): RbxlMeshInventoryEntry[] {
  const candidates = extractRbxlMeshCandidates(bytes, options);
  if (candidates.length === 0) return [];
  const decodeCsg = options?.decodeCsgMeshes !== false;

  const out: RbxlMeshInventoryEntry[] = new Array(candidates.length);
  for (let i = 0; i < candidates.length; i++) {
    const cand = candidates[i];
    const entry: RbxlMeshInventoryEntry = {
      referent: cand.referent,
      className: cand.className,
      name: cand.name,
      position: [cand.x, cand.y, cand.z],
      meshUrl: cand.meshUrl,
      fitToPartSize: cand.fitToPartSize,
    };
    if (cand.rotation) entry.rotation = cand.rotation;
    if (cand.pivotOffsetPosition) entry.pivotOffsetPosition = cand.pivotOffsetPosition;
    if (cand.pivotOffsetRotation) entry.pivotOffsetRotation = cand.pivotOffsetRotation;
    if (cand.canCollide !== undefined) entry.canCollide = cand.canCollide;
    if (cand.canTouch !== undefined) entry.canTouch = cand.canTouch;
    if (cand.canQuery !== undefined) entry.canQuery = cand.canQuery;
    if (cand.anchored !== undefined) entry.anchored = cand.anchored;
    if (cand.castShadow !== undefined) entry.castShadow = cand.castShadow;
    if (cand.transparency !== undefined) entry.transparency = cand.transparency;
    if (cand.reflectance !== undefined) entry.reflectance = cand.reflectance;
    if (cand.locked !== undefined) entry.locked = cand.locked;
    if (cand.material !== undefined) entry.material = cand.material;
    if (cand.materialVariant) entry.materialVariant = cand.materialVariant;
    if (cand.color) entry.color = cand.color;
    if (cand.collisionGroup) entry.collisionGroup = cand.collisionGroup;
    if (
      cand.sx !== undefined &&
      cand.sy !== undefined &&
      cand.sz !== undefined &&
      Number.isFinite(cand.sx) &&
      Number.isFinite(cand.sy) &&
      Number.isFinite(cand.sz)
    ) {
      entry.size = [cand.sx, cand.sy, cand.sz];
    }
    if (cand.textureUrl) entry.textureUrl = cand.textureUrl;
    if (cand.scale) entry.scale = cand.scale;
    if (cand.offset) entry.offset = cand.offset;
    if (cand.vertexColor) entry.vertexColor = cand.vertexColor;
    if (cand.meshType !== undefined) entry.meshType = cand.meshType;
    if (cand.doubleSided !== undefined) entry.doubleSided = cand.doubleSided;
    if (cand.hasSkinnedMesh !== undefined) entry.hasSkinnedMesh = cand.hasSkinnedMesh;
    if (cand.renderFidelity !== undefined) entry.renderFidelity = cand.renderFidelity;
    if (cand.collisionFidelity !== undefined) entry.collisionFidelity = cand.collisionFidelity;
    if (cand.fluidFidelity !== undefined) entry.fluidFidelity = cand.fluidFidelity;
    if (cand.initialSize) entry.initialSize = cand.initialSize;
    if (cand.usePartColor !== undefined) entry.usePartColor = cand.usePartColor;
    if (cand.smoothingAngle !== undefined) entry.smoothingAngle = cand.smoothingAngle;
    if (cand.solidModelUrl) entry.solidModelUrl = cand.solidModelUrl;
    if (cand.pbr) entry.pbr = cand.pbr;
    if (cand.csgMeshData) {
      entry.csgMeshData = cand.csgMeshData;
      if (decodeCsg) {
        const decoded = parseCsgMeshData(cand.csgMeshData);
        if (decoded) entry.csgMesh = decoded;
      }
    }
    out[i] = entry;
  }
  return out;
}

export function extractRbxlPartMeshes(
  bytes: Uint8Array,
  parts: readonly RbxlPartRef[],
  options?: ExtractRbxlPartMeshesOptions,
): ExtractedPartMesh[] {
  if (!bytes || bytes.length < 32 || parts.length === 0) {
    return [];
  }
  const candidates = extractRbxlMeshCandidates(bytes, options);
  if (candidates.length === 0) return [];

  const maxMatchDistSq =
    options?.maxMatchDistance !== undefined &&
    Number.isFinite(options.maxMatchDistance) &&
    options.maxMatchDistance >= 0
      ? options.maxMatchDistance * options.maxMatchDistance
      : Infinity;

  // Index scene parts by name for fast 1-to-1 matching by (Name, closest 3D position + size tie-break).
  const partsByName = new Map<string, RbxlPartRef[]>();
  for (const p of parts) {
    if (!Number.isFinite(p.x) || !Number.isFinite(p.y) || !Number.isFinite(p.z)) continue;
    let list = partsByName.get(p.name);
    if (!list) {
      list = [];
      partsByName.set(p.name, list);
    }
    list.push(p);
  }

  const usedPartIds = new Set<number>();
  const results: ExtractedPartMesh[] = [];

  for (const cand of candidates) {
    const bucket = partsByName.get(cand.name);
    if (!bucket || bucket.length === 0) continue;

    const hasCandSize =
      cand.sx !== undefined &&
      cand.sy !== undefined &&
      cand.sz !== undefined &&
      Number.isFinite(cand.sx) &&
      Number.isFinite(cand.sy) &&
      Number.isFinite(cand.sz);

    let bestPart: RbxlPartRef | null = null;
    let bestDistSq = Infinity;
    let bestClassMatch = false;
    let bestSizeDeltaSq = Infinity;
    for (const p of bucket) {
      if (usedPartIds.has(p.id)) continue;
      const dx = p.x - cand.x;
      const dy = p.y - cand.y;
      const dz = p.z - cand.z;
      const distSq = dx * dx + dy * dy + dz * dz;
      if (!Number.isFinite(distSq) || distSq > maxMatchDistSq) continue;

      const classMatch = p.className === cand.className;
      let sizeDeltaSq = 0;
      if (hasCandSize && Number.isFinite(p.sx) && Number.isFinite(p.sy) && Number.isFinite(p.sz)) {
        const dsx = p.sx - cand.sx!;
        const dsy = p.sy - cand.sy!;
        const dsz = p.sz - cand.sz!;
        sizeDeltaSq = dsx * dsx + dsy * dsy + dsz * dsz;
      }

      const eps = 1e-4;
      const distBetter = distSq + eps < bestDistSq;
      const distTied = Math.abs(distSq - bestDistSq) <= eps;
      const classBetter = classMatch && !bestClassMatch;
      const classTied = classMatch === bestClassMatch;
      if (
        distBetter ||
        (distTied && (classBetter || (classTied && sizeDeltaSq < bestSizeDeltaSq)))
      ) {
        bestDistSq = distSq;
        bestClassMatch = classMatch;
        bestSizeDeltaSq = sizeDeltaSq;
        bestPart = p;
      }
    }

    if (!bestPart) continue;
    usedPartIds.add(bestPart.id);

    const out: ExtractedPartMesh = {
      partId: bestPart.id,
      meshUrl: cand.meshUrl,
    };
    if (cand.textureUrl) out.textureUrl = cand.textureUrl;
    if (cand.fitToPartSize) {
      out.fitToPartSize = true;
    } else if (cand.scale) {
      out.scale = cand.scale;
    }
    if (cand.offset) out.offset = cand.offset;
    if (cand.vertexColor) out.vertexColor = cand.vertexColor;
    if (cand.meshType !== undefined) out.meshType = cand.meshType;
    if (cand.doubleSided !== undefined) out.doubleSided = cand.doubleSided;
    if (cand.hasSkinnedMesh !== undefined) out.hasSkinnedMesh = cand.hasSkinnedMesh;
    if (cand.renderFidelity !== undefined) out.renderFidelity = cand.renderFidelity;
    if (cand.collisionFidelity !== undefined) out.collisionFidelity = cand.collisionFidelity;
    if (cand.fluidFidelity !== undefined) out.fluidFidelity = cand.fluidFidelity;
    if (cand.initialSize) out.initialSize = cand.initialSize;
    if (cand.usePartColor !== undefined) out.usePartColor = cand.usePartColor;
    if (cand.smoothingAngle !== undefined) out.smoothingAngle = cand.smoothingAngle;
    if (cand.solidModelUrl) out.solidModelUrl = cand.solidModelUrl;
    if (cand.pbr) out.pbr = cand.pbr;
    if (cand.csgMeshData) {
      out.csgMeshData = cand.csgMeshData;
      if (options?.decodeCsgMeshes !== false) {
        const decoded = parseCsgMeshData(cand.csgMeshData);
        if (decoded) out.csgMesh = decoded;
      }
    }
    results.push(out);
  }

  return results;
}

// ============================================================================
// Roblox `.mesh` v1.00 - v5.01 Binary & ASCII Parser
// ============================================================================

export interface RobloxMeshBone {
  name: string;
  parentIndex: number; // -1 if root (0xffff on wire)
  lodParentIndex: number; // -1 if none (0xffff on wire)
  culling: number;
  rotation: [number, number, number, number, number, number, number, number, number];
  position: [number, number, number];
}

export interface RobloxMeshSubset {
  facesBegin: number;
  facesLength: number;
  vertsBegin: number;
  vertsLength: number;
  boneIndices: number[];
}

export interface RobloxMeshFacsHeader {
  faceBoneNamesSize: number;
  faceControlNamesSize: number;
  quantizedTransformsSize: number;
  twoPoseCorrectivesSize: number;
  threePoseCorrectivesSize: number;
  faceBoneNames: string[];
  faceControlNames: string[];
}

export interface ParsedRobloxMeshAsset {
  version: string;
  /** Interleaved pos(3), norm(3), uv(2) => 8 floats/vertex. */
  vertices: Float32Array;
  /** LOD0 triangle indices (3 * faceCount). */
  indices: Uint32Array;
  /** Optional per-vertex RGBA colors (4 bytes/vertex) when present (v2 40B, v3 40B, v4, v5). */
  colors?: Uint8Array;
  /** Optional per-vertex tangents (4 floats/vertex: tx, ty, tz, sign) for binary v2-v5. */
  tangents?: Float32Array;
  vertexCount: number;
  faceCount: number;
  totalFaceCount: number;
  lodType?: number;
  lods?: Uint32Array;
  numHighQualityLODs?: number;
  /** Skinning bone indices (4 per vertex) when numBones > 0 (v4/v5). */
  boneIndices?: Uint8Array;
  /** Normalized skinning bone weights (4 floats per vertex) when numBones > 0 (v4/v5). */
  boneWeights?: Float32Array;
  bones?: RobloxMeshBone[];
  subsets?: RobloxMeshSubset[];
  facsDataFormat?: number;
  facsDataSize?: number;
  facsData?: Uint8Array;
  facsHeader?: RobloxMeshFacsHeader;
  min: [number, number, number];
  max: [number, number, number];
  size: [number, number, number];
}

export interface ParseRobloxMeshOptions {
  /** Flip V texture coordinate (1 - v) for OpenGL/WebGL convention. Default: true. */
  flipV?: boolean;
  /** If true, extract all faces instead of slicing to a single LOD. Default: false. */
  allLods?: boolean;
  /** Which LOD index to extract when `allLods` is false (0 = highest detail). Default: 0. */
  lodIndex?: number;
  /** If true, compact vertex/attribute buffers to only vertices referenced by active LOD indices. Default: false. */
  compactVertices?: boolean;
  /** If true, drop zero-index-area degenerate triangles where two indices match. Default: false. */
  dropDegenerateTriangles?: boolean;
  /** Hard cap on vertex count to protect against corrupt headers. Default: 2_000_000. */
  maxVertices?: number;
  /** Hard cap on face count to protect against corrupt headers. Default: 4_000_000. */
  maxFaces?: number;
}

const DEFAULT_MAX_MESH_VERTICES = 2_000_000;
const DEFAULT_MAX_MESH_FACES = 4_000_000;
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

/** Return true if a Roblox `.mesh` version string (e.g. `"2.00"`, `"7.00"`) is supported. */
export function isSupportedRobloxMeshVersion(version: string): boolean {
  return SUPPORTED_MESH_VERSIONS.has(version.trim());
}

function decodeRobloxTangentComponent(byte: number): number {
  // Roblox .mesh v2-v5 stores tangent components as biased u8: 0 -> -1, 127 -> 0, 254 -> +1.
  const v = (byte - 127) / 127;
  return v < -1 ? -1 : v > 1 ? 1 : v;
}

function breakBoneHierarchyCycles(bones: RobloxMeshBone[], field: 'parentIndex' | 'lodParentIndex'): void {
  const numBones = bones.length;
  const state = new Uint8Array(numBones); // 0=unvisited, 1=visiting, 2=done
  for (let b = 0; b < numBones; b++) {
    if (state[b] !== 0) continue;
    const path: number[] = [];
    let cur = b;
    while (cur >= 0 && cur < numBones && state[cur] === 0) {
      state[cur] = 1;
      path.push(cur);
      cur = bones[cur][field];
    }
    if (cur >= 0 && cur < numBones && state[cur] === 1 && path.length > 0) {
      bones[path[path.length - 1]][field] = -1;
    }
    for (let k = 0; k < path.length; k++) {
      state[path[k]] = 2;
    }
  }
}

function readNulTerminatedUtf8(buf: Uint8Array, start: number): string {
  if (start < 0 || start >= buf.length) return '';
  let end = start;
  while (end < buf.length && buf[end] !== 0) end++;
  return end > start ? TEXT_DECODER.decode(buf.subarray(start, end)) : '';
}

function readNulDelimitedStringList(buf: Uint8Array, off: number, len: number): string[] {
  const out: string[] = [];
  if (off < 0 || len <= 0 || off + len > buf.length) return out;
  let start = off;
  const end = off + len;
  while (start < end) {
    let nul = start;
    while (nul < end && buf[nul] !== 0) nul++;
    if (nul > start) {
      out.push(TEXT_DECODER.decode(buf.subarray(start, nul)));
    }
    start = nul + 1;
  }
  return out;
}

function isValidNormal(nx: number, ny: number, nz: number): boolean {
  if (!Number.isFinite(nx) || !Number.isFinite(ny) || !Number.isFinite(nz)) return false;
  const lenSq = nx * nx + ny * ny + nz * nz;
  return Number.isFinite(lenSq) && lenSq > 1e-12;
}

function sanitizeNormal(nx: number, ny: number, nz: number): [number, number, number] {
  if (!isValidNormal(nx, ny, nz)) {
    return [0, 1, 0];
  }
  const invLen = 1 / Math.sqrt(nx * nx + ny * ny + nz * nz);
  return [nx * invLen, ny * invLen, nz * invLen];
}

/**
 * Recompute area-weighted smooth normals for any vertex marked in `missingNormalMask`
 * from its incident triangles, falling back to [0, 1, 0] only for degenerate faces.
 */
function recomputeMissingNormals(
  vertices: Float32Array,
  indices: Uint32Array,
  vertexCount: number,
  missingNormalMask: Uint8Array,
): void {
  const accum = new Float32Array(vertexCount * 3);
  for (let i = 0; i + 2 < indices.length; i += 3) {
    const ia = indices[i];
    const ib = indices[i + 1];
    const ic = indices[i + 2];
    if (!missingNormalMask[ia] && !missingNormalMask[ib] && !missingNormalMask[ic]) continue;
    const ba = ia * 8;
    const bb = ib * 8;
    const bc = ic * 8;
    const e1x = vertices[bb] - vertices[ba];
    const e1y = vertices[bb + 1] - vertices[ba + 1];
    const e1z = vertices[bb + 2] - vertices[ba + 2];
    const e2x = vertices[bc] - vertices[ba];
    const e2y = vertices[bc + 1] - vertices[ba + 1];
    const e2z = vertices[bc + 2] - vertices[ba + 2];
    const cx = e1y * e2z - e1z * e2y;
    const cy = e1z * e2x - e1x * e2z;
    const cz = e1x * e2y - e1y * e2x;
    if (!Number.isFinite(cx) || !Number.isFinite(cy) || !Number.isFinite(cz)) continue;
    if (missingNormalMask[ia]) {
      accum[ia * 3] += cx;
      accum[ia * 3 + 1] += cy;
      accum[ia * 3 + 2] += cz;
    }
    if (missingNormalMask[ib]) {
      accum[ib * 3] += cx;
      accum[ib * 3 + 1] += cy;
      accum[ib * 3 + 2] += cz;
    }
    if (missingNormalMask[ic]) {
      accum[ic * 3] += cx;
      accum[ic * 3 + 1] += cy;
      accum[ic * 3 + 2] += cz;
    }
  }
  for (let v = 0; v < vertexCount; v++) {
    if (!missingNormalMask[v]) continue;
    const [nx, ny, nz] = sanitizeNormal(accum[v * 3], accum[v * 3 + 1], accum[v * 3 + 2]);
    const base = v * 8;
    vertices[base + 3] = nx;
    vertices[base + 4] = ny;
    vertices[base + 5] = nz;
  }
}

/**
 * Compact a parsed Roblox mesh so its vertex/attribute buffers contain only
 * the vertices referenced by `mesh.indices` (useful after LOD0 slicing).
 */
export function compactRobloxMesh(mesh: ParsedRobloxMeshAsset): ParsedRobloxMeshAsset {
  const { vertexCount, indices } = mesh;
  if (vertexCount === 0 || indices.length === 0) return mesh;

  const remap = new Int32Array(vertexCount).fill(-1);
  let nextIdx = 0;
  for (let i = 0; i < indices.length; i++) {
    const oldIdx = indices[i];
    if (oldIdx < vertexCount && remap[oldIdx] === -1) {
      remap[oldIdx] = nextIdx++;
    }
  }
  if (nextIdx === vertexCount) return mesh;

  const newVerts = new Float32Array(nextIdx * 8);
  const newColors = mesh.colors ? new Uint8Array(nextIdx * 4) : undefined;
  const newTangents = mesh.tangents ? new Float32Array(nextIdx * 4) : undefined;
  const newBoneIndices = mesh.boneIndices ? new Uint8Array(nextIdx * 4) : undefined;
  const newBoneWeights = mesh.boneWeights ? new Float32Array(nextIdx * 4) : undefined;

  for (let oldIdx = 0; oldIdx < vertexCount; oldIdx++) {
    const newIdx = remap[oldIdx];
    if (newIdx < 0) continue;
    newVerts.set(mesh.vertices.subarray(oldIdx * 8, oldIdx * 8 + 8), newIdx * 8);
    if (newColors && mesh.colors) {
      newColors.set(mesh.colors.subarray(oldIdx * 4, oldIdx * 4 + 4), newIdx * 4);
    }
    if (newTangents && mesh.tangents) {
      newTangents.set(mesh.tangents.subarray(oldIdx * 4, oldIdx * 4 + 4), newIdx * 4);
    }
    if (newBoneIndices && mesh.boneIndices) {
      newBoneIndices.set(mesh.boneIndices.subarray(oldIdx * 4, oldIdx * 4 + 4), newIdx * 4);
    }
    if (newBoneWeights && mesh.boneWeights) {
      newBoneWeights.set(mesh.boneWeights.subarray(oldIdx * 4, oldIdx * 4 + 4), newIdx * 4);
    }
  }

  const newIndices = new Uint32Array(indices.length);
  for (let i = 0; i < indices.length; i++) {
    newIndices[i] = remap[indices[i]] >>> 0;
  }

  const out: ParsedRobloxMeshAsset = {
    ...mesh,
    vertices: newVerts,
    indices: newIndices,
    vertexCount: nextIdx,
  };
  if (mesh.subsets && mesh.subsets.length > 0) {
    out.subsets = mesh.subsets.map((sub) => {
      let minV = nextIdx;
      let maxV = -1;
      const start = Math.min(sub.vertsBegin, vertexCount);
      const end = Math.min(start + sub.vertsLength, vertexCount);
      for (let v = start; v < end; v++) {
        const mapped = remap[v];
        if (mapped >= 0) {
          if (mapped < minV) minV = mapped;
          if (mapped > maxV) maxV = mapped;
        }
      }
      const facesBegin = Math.min(sub.facesBegin, mesh.faceCount);
      const facesLength = Math.min(sub.facesLength, mesh.faceCount - facesBegin);
      return {
        facesBegin,
        facesLength,
        vertsBegin: maxV >= minV ? minV : 0,
        vertsLength: maxV >= minV ? maxV - minV + 1 : 0,
        boneIndices: sub.boneIndices,
      };
    });
  }
  if (newColors) out.colors = newColors;
  if (newTangents) out.tangents = newTangents;
  if (newBoneIndices) out.boneIndices = newBoneIndices;
  if (newBoneWeights) out.boneWeights = newBoneWeights;
  return out;
}

/**
 * Return the number of non-empty LOD face ranges encoded in a parsed Roblox mesh.
 * Always returns at least 1 when `mesh.faceCount > 0`.
 */
export function getRobloxMeshLodCount(mesh: ParsedRobloxMeshAsset): number {
  if (!mesh.lods || mesh.lods.length < 2) {
    return mesh.faceCount > 0 ? 1 : 0;
  }
  let count = 0;
  for (let i = 0; i + 1 < mesh.lods.length; i++) {
    if (mesh.lods[i] < mesh.lods[i + 1] && mesh.lods[i + 1] <= mesh.totalFaceCount) {
      count++;
    }
  }
  return count > 0 ? count : (mesh.faceCount > 0 ? 1 : 0);
}

function computeMeshBounds(
  vertices: Float32Array,
  indices: Uint32Array,
  vertexCount: number,
): { min: [number, number, number]; max: [number, number, number]; size: [number, number, number] } | null {
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  if (indices.length > 0) {
    for (let i = 0; i < indices.length; i++) {
      const vi = indices[i];
      const base = vi * 8;
      const px = vertices[base];
      const py = vertices[base + 1];
      const pz = vertices[base + 2];
      if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) {
        return null;
      }
      if (px < minX) minX = px;
      if (py < minY) minY = py;
      if (pz < minZ) minZ = pz;
      if (px > maxX) maxX = px;
      if (py > maxY) maxY = py;
      if (pz > maxZ) maxZ = pz;
    }
  } else {
    for (let i = 0; i < vertexCount; i++) {
      const base = i * 8;
      const px = vertices[base];
      const py = vertices[base + 1];
      const pz = vertices[base + 2];
      if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) {
        return null;
      }
      if (px < minX) minX = px;
      if (py < minY) minY = py;
      if (pz < minZ) minZ = pz;
      if (px > maxX) maxX = px;
      if (py > maxY) maxY = py;
      if (pz > maxZ) maxZ = pz;
    }
  }

  if (!Number.isFinite(minX) || !Number.isFinite(maxX)) {
    return { min: [0, 0, 0], max: [0, 0, 0], size: [0, 0, 0] };
  }
  return {
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [maxX - minX, maxY - minY, maxZ - minZ],
  };
}

function parseRobloxMeshV1Ascii(
  text: string,
  version: string,
  flipV: boolean,
  maxVertices: number,
  maxFaces: number,
): ParsedRobloxMeshAsset | null {
  const nl1 = text.indexOf('\n');
  if (nl1 < 0) return null;
  const nl2 = text.indexOf('\n', nl1 + 1);
  if (nl2 < 0) return null;

  const faceLine = text.slice(nl1 + 1, nl2).trim();
  if (!/^\d+$/.test(faceLine)) return null;
  const numFaces = parseInt(faceLine, 10);
  if (!Number.isFinite(numFaces) || numFaces <= 0 || numFaces > maxFaces) return null;

  const numVerts = numFaces * 3;
  if (numVerts > maxVertices) return null;

  // Legacy version 1.00 vertices were authored at 2x scale.
  const scaleFactor = version === '1.00' ? 0.5 : 1.0;
  const vertices = new Float32Array(numVerts * 8);
  const indices = new Uint32Array(numVerts);
  let missingNormalMask: Uint8Array | null = null;

  const tripletRe = /\[([^\]]+)\]/g;
  tripletRe.lastIndex = nl2 + 1;

  for (let i = 0; i < numVerts; i++) {
    const mp = tripletRe.exec(text);
    const mn = tripletRe.exec(text);
    const mt = tripletRe.exec(text);
    if (!mp || !mn || !mt) return null;

    const p = mp[1].split(',');
    const n = mn[1].split(',');
    const uv = mt[1].split(',');
    if (p.length < 3 || n.length < 3 || uv.length < 2) return null;

    const px = parseFloat(p[0]) * scaleFactor;
    const py = parseFloat(p[1]) * scaleFactor;
    const pz = parseFloat(p[2]) * scaleFactor;
    if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) return null;

    const rnx = parseFloat(n[0]);
    const rny = parseFloat(n[1]);
    const rnz = parseFloat(n[2]);
    if (!isValidNormal(rnx, rny, rnz)) {
      if (!missingNormalMask) missingNormalMask = new Uint8Array(numVerts);
      missingNormalMask[i] = 1;
    }
    const [nx, ny, nz] = sanitizeNormal(rnx, rny, rnz);
    const rawU = parseFloat(uv[0]);
    const rawV = parseFloat(uv[1]);
    const u = Number.isFinite(rawU) ? rawU : 0;
    const v = Number.isFinite(rawV) ? (flipV ? 1.0 - rawV : rawV) : 0;

    const base = i * 8;
    vertices[base] = px;
    vertices[base + 1] = py;
    vertices[base + 2] = pz;
    vertices[base + 3] = nx;
    vertices[base + 4] = ny;
    vertices[base + 5] = nz;
    vertices[base + 6] = u;
    vertices[base + 7] = v;
    indices[i] = i;
  }

  if (missingNormalMask) {
    recomputeMissingNormals(vertices, indices, numVerts, missingNormalMask);
  }

  const bounds = computeMeshBounds(vertices, indices, numVerts);
  if (!bounds) return null;

  return {
    version,
    vertices,
    indices,
    vertexCount: numVerts,
    faceCount: numFaces,
    totalFaceCount: numFaces,
    min: bounds.min,
    max: bounds.max,
    size: bounds.size,
  };
}

function parseFacsFormat1Header(facsData: Uint8Array): RobloxMeshFacsHeader | undefined {
  if (facsData.length < 20) return undefined;
  const faceBoneNamesSize = readU32LE(facsData, 0);
  const faceControlNamesSize = readU32LE(facsData, 4);
  const quantizedTransformsSize = readU32LE(facsData, 8);
  const twoPoseCorrectivesSize = readU32LE(facsData, 12);
  const threePoseCorrectivesSize = readU32LE(facsData, 16);
  const totalPayload =
    20 +
    faceBoneNamesSize +
    faceControlNamesSize +
    quantizedTransformsSize +
    twoPoseCorrectivesSize +
    threePoseCorrectivesSize;
  if (totalPayload > facsData.length) return undefined;
  return {
    faceBoneNamesSize,
    faceControlNamesSize,
    quantizedTransformsSize,
    twoPoseCorrectivesSize,
    threePoseCorrectivesSize,
    faceBoneNames: readNulDelimitedStringList(facsData, 20, faceBoneNamesSize),
    faceControlNames: readNulDelimitedStringList(facsData, 20 + faceBoneNamesSize, faceControlNamesSize),
  };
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
  dracoCompressed: boolean;
}

/**
 * Lightweight O(1) header inspector for Roblox `.mesh` assets (v1.00 - v7.00).
 * Reports version, encoding format, and section counts without decoding vertex buffers.
 */
export function inspectRobloxMeshHeader(bytes: Uint8Array): RobloxMeshHeaderInfo | null {
  if (!bytes || bytes.length < 13) return null;
  const bomOffset =
    bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf ? 3 : 0;
  const headerScanLimit = Math.min(bytes.length, bomOffset + 32);
  let nlPos = -1;
  for (let i = bomOffset; i < headerScanLimit; i++) {
    if (bytes[i] === 0x0a) {
      nlPos = i;
      break;
    }
  }
  if (nlPos < bomOffset + 11) return null;
  const headerLine = readAscii(bytes, bomOffset, nlPos - bomOffset).replace(/\r$/, '').trim();
  if (!headerLine.startsWith('version ')) return null;
  const version = headerLine.slice(8).trim();
  if (!SUPPORTED_MESH_VERSIONS.has(version)) return null;

  if (version === '1.00' || version === '1.01') {
    let nl2 = -1;
    const scan2 = Math.min(bytes.length, nlPos + 32);
    for (let i = nlPos + 1; i < scan2; i++) {
      if (bytes[i] === 0x0a) {
        nl2 = i;
        break;
      }
    }
    if (nl2 < 0) return null;
    const faceLine = readAscii(bytes, nlPos + 1, nl2 - nlPos - 1).replace(/\r$/, '').trim();
    if (!/^\d+$/.test(faceLine)) return null;
    const faceCount = parseInt(faceLine, 10);
    if (!Number.isFinite(faceCount) || faceCount <= 0) return null;
    return {
      version,
      format: 'ascii',
      vertexCount: faceCount * 3,
      faceCount,
      lodCount: 0,
      boneCount: 0,
      subsetCount: 0,
      hasFacs: false,
      dracoCompressed: false,
    };
  }

  const headerStart = nlPos + 1;
  const major = version.charCodeAt(0) - 0x30;
  if (major === 6 || major === 7) {
    let vertexCount = 0;
    let faceCount = 0;
    let lodCount = 0;
    let boneCount = 0;
    let subsetCount = 0;
    let hasFacs = false;
    let dracoCompressed = false;
    let pos = headerStart;
    while (pos + 16 <= bytes.length) {
      const rawTag = readAscii(bytes, pos, 8).replace(/\0+$/, '');
      const chunkVersion = readU32LE(bytes, pos + 8);
      const chunkSize = readU32LE(bytes, pos + 12);
      pos += 16;
      if (pos + chunkSize > bytes.length) return null;
      const p = pos;
      pos += chunkSize;
      if (rawTag === 'COREMESH') {
        if (chunkVersion === 2) {
          dracoCompressed = true;
        } else if (chunkVersion === 1 && chunkSize >= 8) {
          vertexCount = readU32LE(bytes, p);
          const vBytes = vertexCount * 40;
          if (4 + vBytes + 4 <= chunkSize) {
            faceCount = readU32LE(bytes, p + 4 + vBytes);
          }
        }
      } else if (rawTag === 'LODS' && chunkVersion === 1 && chunkSize >= 7) {
        lodCount = readU32LE(bytes, p + 3);
      } else if (rawTag === 'SKINNING' && chunkVersion === 1 && chunkSize >= 16) {
        const envCount = readU32LE(bytes, p);
        const bOff = p + 4 + envCount * 8;
        if (bOff + 4 <= p + chunkSize) {
          boneCount = readU32LE(bytes, bOff);
          const nOff = bOff + 4 + boneCount * 60;
          if (nOff + 4 <= p + chunkSize) {
            const nameLen = readU32LE(bytes, nOff);
            const sOff = nOff + 4 + nameLen;
            if (sOff + 4 <= p + chunkSize) {
              subsetCount = readU32LE(bytes, sOff);
            }
          }
        }
      } else if (rawTag === 'FACS' && chunkVersion === 1 && chunkSize >= 4) {
        hasFacs = readU32LE(bytes, p) > 0;
      }
    }
    return {
      version,
      format: 'chunked',
      vertexCount,
      faceCount,
      lodCount,
      boneCount,
      subsetCount,
      hasFacs,
      dracoCompressed,
    };
  }

  if (headerStart + 12 > bytes.length) return null;
  const sizeofHeader = readU16LE(bytes, headerStart);
  if (major === 2 && sizeofHeader >= 12 && headerStart + sizeofHeader <= bytes.length) {
    return {
      version,
      format: 'binary',
      vertexCount: readU32LE(bytes, headerStart + 4),
      faceCount: readU32LE(bytes, headerStart + 8),
      lodCount: 0,
      boneCount: 0,
      subsetCount: 0,
      hasFacs: false,
      dracoCompressed: false,
    };
  }
  if (major === 3 && sizeofHeader >= 16 && headerStart + sizeofHeader <= bytes.length) {
    return {
      version,
      format: 'binary',
      vertexCount: readU32LE(bytes, headerStart + 8),
      faceCount: readU32LE(bytes, headerStart + 12),
      lodCount: readU16LE(bytes, headerStart + 6),
      boneCount: 0,
      subsetCount: 0,
      hasFacs: false,
      dracoCompressed: false,
    };
  }
  if ((major === 4 || major === 5) && sizeofHeader >= (major === 5 ? 32 : 24) && headerStart + sizeofHeader <= bytes.length) {
    return {
      version,
      format: 'binary',
      vertexCount: readU32LE(bytes, headerStart + 4),
      faceCount: readU32LE(bytes, headerStart + 8),
      lodCount: readU16LE(bytes, headerStart + 12),
      boneCount: readU16LE(bytes, headerStart + 14),
      subsetCount: readU16LE(bytes, headerStart + 20),
      hasFacs: major === 5 && readU32LE(bytes, headerStart + 28) > 0,
      dracoCompressed: false,
    };
  }
  return null;
}

function decodeMeshVertices(
  bytes: Uint8Array,
  vertsOff: number,
  numVerts: number,
  sizeofVertex: number,
  flipV: boolean,
): {
  vertices: Float32Array;
  tangents: Float32Array;
  colors: Uint8Array | undefined;
  nonFinitePosMask: Uint8Array | null;
  missingNormalMask: Uint8Array | null;
} {
  const hasColor = sizeofVertex >= 40;
  const vertices = new Float32Array(numVerts * 8);
  const tangents = new Float32Array(numVerts * 4);
  const colors = hasColor ? new Uint8Array(numVerts * 4) : undefined;
  let nonFinitePosMask: Uint8Array | null = null;
  let missingNormalMask: Uint8Array | null = null;

  for (let i = 0; i < numVerts; i++) {
    const vOff = vertsOff + i * sizeofVertex;
    let px = readF32LE(bytes, vOff);
    let py = readF32LE(bytes, vOff + 4);
    let pz = readF32LE(bytes, vOff + 8);
    if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) {
      if (!nonFinitePosMask) nonFinitePosMask = new Uint8Array(numVerts);
      nonFinitePosMask[i] = 1;
      px = 0;
      py = 0;
      pz = 0;
    }

    const rnx = readF32LE(bytes, vOff + 12);
    const rny = readF32LE(bytes, vOff + 16);
    const rnz = readF32LE(bytes, vOff + 20);
    if (!isValidNormal(rnx, rny, rnz)) {
      if (!missingNormalMask) missingNormalMask = new Uint8Array(numVerts);
      missingNormalMask[i] = 1;
    }
    const [nx, ny, nz] = sanitizeNormal(rnx, rny, rnz);
    const rawU = readF32LE(bytes, vOff + 24);
    const rawV = readF32LE(bytes, vOff + 28);
    const u = Number.isFinite(rawU) ? rawU : 0;
    const v = Number.isFinite(rawV) ? (flipV ? 1.0 - rawV : rawV) : 0;

    const base = i * 8;
    vertices[base] = px;
    vertices[base + 1] = py;
    vertices[base + 2] = pz;
    vertices[base + 3] = nx;
    vertices[base + 4] = ny;
    vertices[base + 5] = nz;
    vertices[base + 6] = u;
    vertices[base + 7] = v;

    const tBase = i * 4;
    tangents[tBase] = decodeRobloxTangentComponent(bytes[vOff + 32]);
    tangents[tBase + 1] = decodeRobloxTangentComponent(bytes[vOff + 33]);
    tangents[tBase + 2] = decodeRobloxTangentComponent(bytes[vOff + 34]);
    tangents[tBase + 3] = bytes[vOff + 35] < 127 ? -1 : 1;

    if (colors) {
      colors[tBase] = bytes[vOff + 36];
      colors[tBase + 1] = bytes[vOff + 37];
      colors[tBase + 2] = bytes[vOff + 38];
      colors[tBase + 3] = bytes[vOff + 39];
    }
  }

  return { vertices, tangents, colors, nonFinitePosMask, missingNormalMask };
}

function selectMeshLodIndices(
  bytes: Uint8Array,
  facesOff: number,
  numFaces: number,
  numVerts: number,
  lodsOff: number,
  numLods: number,
  allLods: boolean,
  requestedLodIndex: number,
  nonFinitePosMask: Uint8Array | null,
  dropDegenerateTriangles = false,
): { lods: Uint32Array | undefined; indices: Uint32Array; validFaces: number } | null {
  let lods: Uint32Array | undefined;
  let faceStart = 0;
  let faceEnd = numFaces;
  if (numLods > 0 && lodsOff >= 0) {
    lods = new Uint32Array(numLods);
    for (let i = 0; i < numLods; i++) {
      lods[i] = readU32LE(bytes, lodsOff + i * 4);
    }
    if (!allLods) {
      const validRanges: Array<[number, number]> = [];
      for (let i = 0; i + 1 < numLods; i++) {
        if (lods[i] < lods[i + 1] && lods[i + 1] <= numFaces) {
          validRanges.push([lods[i], lods[i + 1]]);
        }
      }
      if (validRanges.length > 0) {
        const clamped = Math.min(requestedLodIndex, validRanges.length - 1);
        faceStart = validRanges[clamped][0];
        faceEnd = validRanges[clamped][1];
      } else if (numLods === 1 && lods[0] < numFaces) {
        faceStart = lods[0];
        faceEnd = numFaces;
      }
    }
  }

  const sliceFaceCount = faceEnd - faceStart;
  const rawIndices = new Uint32Array(sliceFaceCount * 3);
  let validFaces = 0;
  for (let f = faceStart; f < faceEnd; f++) {
    const fOff = facesOff + f * 12;
    const a = readU32LE(bytes, fOff);
    const b = readU32LE(bytes, fOff + 4);
    const c = readU32LE(bytes, fOff + 8);
    if (a >= numVerts || b >= numVerts || c >= numVerts) continue;
    if (dropDegenerateTriangles && (a === b || b === c || a === c)) continue;
    if (nonFinitePosMask && (nonFinitePosMask[a] || nonFinitePosMask[b] || nonFinitePosMask[c])) {
      return null;
    }
    const o = validFaces * 3;
    rawIndices[o] = a;
    rawIndices[o + 1] = b;
    rawIndices[o + 2] = c;
    validFaces++;
  }
  if (validFaces === 0) return null;
  const indices = validFaces === sliceFaceCount ? rawIndices : rawIndices.subarray(0, validFaces * 3);
  return { lods, indices, validFaces };
}

function decodeMeshSkinning(
  bytes: Uint8Array,
  envelopesOff: number,
  envCount: number,
  numVerts: number,
  bonesOff: number,
  numBones: number,
  boneNamesOff: number,
  sizeofBoneNamesBuffer: number,
): { boneIndices: Uint8Array; boneWeights: Float32Array; bones: RobloxMeshBone[] } {
  const safeEnvCount = Math.min(envCount, numVerts);
  const boneIndices = new Uint8Array(numVerts * 4);
  const boneWeights = new Float32Array(numVerts * 4);
  for (let i = 0; i < safeEnvCount; i++) {
    const eOff = envelopesOff + i * 8;
    const base = i * 4;
    let weightSum = 0;
    for (let k = 0; k < 4; k++) {
      const bi = bytes[eOff + k];
      const bw = bytes[eOff + 4 + k];
      if (bi < numBones && bw > 0) {
        boneIndices[base + k] = bi;
        boneWeights[base + k] = bw;
        weightSum += bw;
      }
    }
    if (weightSum > 0) {
      const inv = 1 / weightSum;
      boneWeights[base] *= inv;
      boneWeights[base + 1] *= inv;
      boneWeights[base + 2] *= inv;
      boneWeights[base + 3] *= inv;
    }
  }

  const boneNamesSlice = bytes.subarray(boneNamesOff, boneNamesOff + sizeofBoneNamesBuffer);
  const bones: RobloxMeshBone[] = new Array(numBones);
  for (let b = 0; b < numBones; b++) {
    const bOff = bonesOff + b * 60;
    const nameIdx = readU32LE(bytes, bOff);
    const rawParent = readU16LE(bytes, bOff + 4);
    const rawLodParent = readU16LE(bytes, bOff + 6);
    const rawCulling = readF32LE(bytes, bOff + 8);
    const r00 = readF32LE(bytes, bOff + 12);
    const r01 = readF32LE(bytes, bOff + 16);
    const r02 = readF32LE(bytes, bOff + 20);
    const r10 = readF32LE(bytes, bOff + 24);
    const r11 = readF32LE(bytes, bOff + 28);
    const r12 = readF32LE(bytes, bOff + 32);
    const r20 = readF32LE(bytes, bOff + 36);
    const r21 = readF32LE(bytes, bOff + 40);
    const r22 = readF32LE(bytes, bOff + 44);
    const px = readF32LE(bytes, bOff + 48);
    const py = readF32LE(bytes, bOff + 52);
    const pz = readF32LE(bytes, bOff + 56);
    bones[b] = {
      name: readNulTerminatedUtf8(boneNamesSlice, nameIdx),
      parentIndex: rawParent === 0xffff || rawParent >= numBones || rawParent === b ? -1 : rawParent,
      lodParentIndex:
        rawLodParent === 0xffff || rawLodParent >= numBones || rawLodParent === b ? -1 : rawLodParent,
      culling: Number.isFinite(rawCulling) ? rawCulling : 0,
      rotation: [
        Number.isFinite(r00) ? r00 : 1,
        Number.isFinite(r01) ? r01 : 0,
        Number.isFinite(r02) ? r02 : 0,
        Number.isFinite(r10) ? r10 : 0,
        Number.isFinite(r11) ? r11 : 1,
        Number.isFinite(r12) ? r12 : 0,
        Number.isFinite(r20) ? r20 : 0,
        Number.isFinite(r21) ? r21 : 0,
        Number.isFinite(r22) ? r22 : 1,
      ],
      position: [
        Number.isFinite(px) ? px : 0,
        Number.isFinite(py) ? py : 0,
        Number.isFinite(pz) ? pz : 0,
      ],
    };
  }
  breakBoneHierarchyCycles(bones, 'parentIndex');
  breakBoneHierarchyCycles(bones, 'lodParentIndex');
  return { boneIndices, boneWeights, bones };
}

function decodeMeshSubsets(
  bytes: Uint8Array,
  subsetsOff: number,
  numSubsets: number,
  numFaces: number,
  numVerts: number,
  numBones: number,
): RobloxMeshSubset[] {
  const subsets: RobloxMeshSubset[] = new Array(numSubsets);
  for (let s = 0; s < numSubsets; s++) {
    const sOff = subsetsOff + s * 72;
    const facesBegin = Math.min(readU32LE(bytes, sOff), numFaces);
    const facesLength = Math.min(readU32LE(bytes, sOff + 4), numFaces - facesBegin);
    const vertsBegin = Math.min(readU32LE(bytes, sOff + 8), numVerts);
    const vertsLength = Math.min(readU32LE(bytes, sOff + 12), numVerts - vertsBegin);
    const rawBoneCount = readU32LE(bytes, sOff + 16);
    const boneCount = Math.min(rawBoneCount, 26);
    const bIds: number[] = [];
    for (let k = 0; k < boneCount; k++) {
      const bid = readU16LE(bytes, sOff + 20 + k * 2);
      if (numBones === 0 || bid < numBones) bIds.push(bid);
    }
    subsets[s] = { facesBegin, facesLength, vertsBegin, vertsLength, boneIndices: bIds };
  }
  return subsets;
}

function parseRobloxMeshChunkedV6(
  bytes: Uint8Array,
  startOff: number,
  version: string,
  flipV: boolean,
  allLods: boolean,
  requestedLodIndex: number,
  compactVertices: boolean,
  dropDegenerateTriangles: boolean,
  maxVertices: number,
  maxFaces: number,
): ParsedRobloxMeshAsset | null {
  let numVerts = 0;
  let vertsOff = -1;
  let numFaces = 0;
  let facesOff = -1;

  let lodType: number | undefined;
  let numHighQualityLODs: number | undefined;
  let numLods = 0;
  let lodsOff = -1;

  let numSkinnings = 0;
  let envelopesOff = -1;
  let numBones = 0;
  let bonesOff = -1;
  let boneNamesOff = -1;
  let sizeofBoneNamesBuffer = 0;
  let numSubsets = 0;
  let subsetsOff = -1;

  let facsData: Uint8Array | undefined;
  let facsHeader: RobloxMeshFacsHeader | undefined;

  let pos = startOff;
  while (pos + 16 <= bytes.length) {
    const rawTag = readAscii(bytes, pos, 8).replace(/\0+$/, '');
    const chunkVersion = readU32LE(bytes, pos + 8);
    const chunkSize = readU32LE(bytes, pos + 12);
    pos += 16;
    if (pos + chunkSize > bytes.length) return null;
    const payloadStart = pos;
    pos += chunkSize;

    if (rawTag === 'COREMESH') {
      // Uncompressed COREMESH v1 (Draco-compressed v2 requires external Draco decoder).
      if (chunkVersion !== 1 || chunkSize < 8) return null;
      let cPos = payloadStart;
      const vCount = readU32LE(bytes, cPos);
      cPos += 4;
      if (vCount === 0 || vCount > maxVertices) return null;
      const vBytes = vCount * 40;
      if (cPos + vBytes + 4 > payloadStart + chunkSize) return null;
      vertsOff = cPos;
      numVerts = vCount;
      cPos += vBytes;

      const fCount = readU32LE(bytes, cPos);
      cPos += 4;
      if (fCount === 0 || fCount > maxFaces) return null;
      const fBytes = fCount * 12;
      if (cPos + fBytes > payloadStart + chunkSize) return null;
      facesOff = cPos;
      numFaces = fCount;
    } else if (rawTag === 'LODS' && chunkVersion === 1 && chunkSize >= 7) {
      lodType = readU16LE(bytes, payloadStart);
      numHighQualityLODs = bytes[payloadStart + 2];
      const lCount = readU32LE(bytes, payloadStart + 3);
      if (lCount <= maxFaces && 7 + lCount * 4 <= chunkSize) {
        numLods = lCount;
        lodsOff = payloadStart + 7;
      }
    } else if (rawTag === 'SKINNING' && chunkVersion === 1 && chunkSize >= 16) {
      let sPos = payloadStart;
      const sEnd = payloadStart + chunkSize;
      const envCount = readU32LE(bytes, sPos);
      sPos += 4;
      if (envCount > maxVertices || sPos + envCount * 8 + 4 > sEnd) continue;
      const envStart = sPos;
      sPos += envCount * 8;

      const bCount = readU32LE(bytes, sPos);
      sPos += 4;
      if (bCount > 65535 || sPos + bCount * 60 + 4 > sEnd) continue;
      const bStart = sPos;
      sPos += bCount * 60;

      const nameBytes = readU32LE(bytes, sPos);
      sPos += 4;
      if (sPos + nameBytes + 4 > sEnd) continue;
      const nameStart = sPos;
      sPos += nameBytes;

      const subCount = readU32LE(bytes, sPos);
      sPos += 4;
      if (subCount > 65535 || sPos + subCount * 72 > sEnd) continue;
      numSkinnings = envCount;
      envelopesOff = envStart;
      numBones = bCount;
      bonesOff = bStart;
      sizeofBoneNamesBuffer = nameBytes;
      boneNamesOff = nameStart;
      numSubsets = subCount;
      subsetsOff = sPos;
    } else if (rawTag === 'FACS' && chunkVersion === 1 && chunkSize >= 4) {
      const fSize = readU32LE(bytes, payloadStart);
      if (4 + fSize <= chunkSize) {
        facsData = bytes.slice(payloadStart + 4, payloadStart + 4 + fSize);
        facsHeader = parseFacsFormat1Header(facsData);
      }
    }
  }

  if (vertsOff < 0 || facesOff < 0 || numVerts === 0 || numFaces === 0) return null;

  const { vertices, tangents, colors, nonFinitePosMask, missingNormalMask } = decodeMeshVertices(
    bytes,
    vertsOff,
    numVerts,
    40,
    flipV,
  );
  const lodRes = selectMeshLodIndices(
    bytes,
    facesOff,
    numFaces,
    numVerts,
    lodsOff,
    numLods,
    allLods,
    requestedLodIndex,
    nonFinitePosMask,
    dropDegenerateTriangles,
  );
  if (!lodRes) return null;
  const { lods, indices, validFaces } = lodRes;
  if (missingNormalMask) {
    recomputeMissingNormals(vertices, indices, numVerts, missingNormalMask);
  }

  let boneIndices: Uint8Array | undefined;
  let boneWeights: Float32Array | undefined;
  let bones: RobloxMeshBone[] | undefined;
  if (numBones > 0 && bonesOff >= 0 && envelopesOff >= 0) {
    const skin = decodeMeshSkinning(
      bytes,
      envelopesOff,
      numSkinnings,
      numVerts,
      bonesOff,
      numBones,
      boneNamesOff,
      sizeofBoneNamesBuffer,
    );
    boneIndices = skin.boneIndices;
    boneWeights = skin.boneWeights;
    bones = skin.bones;
  }

  const subsets =
    numSubsets > 0 && subsetsOff >= 0
      ? decodeMeshSubsets(bytes, subsetsOff, numSubsets, numFaces, numVerts, numBones)
      : undefined;

  const bounds = computeMeshBounds(vertices, indices, numVerts);
  if (!bounds) return null;

  const result: ParsedRobloxMeshAsset = {
    version,
    vertices,
    indices,
    colors,
    tangents,
    vertexCount: numVerts,
    faceCount: validFaces,
    totalFaceCount: numFaces,
    min: bounds.min,
    max: bounds.max,
    size: bounds.size,
  };
  if (lodType !== undefined) result.lodType = lodType;
  if (lods) result.lods = lods;
  if (numHighQualityLODs !== undefined) result.numHighQualityLODs = numHighQualityLODs;
  if (boneIndices) result.boneIndices = boneIndices;
  if (boneWeights) result.boneWeights = boneWeights;
  if (bones) result.bones = bones;
  if (subsets) result.subsets = subsets;
  if (facsData) {
    result.facsDataFormat = 1;
    result.facsDataSize = facsData.length;
    result.facsData = facsData;
  }
  if (facsHeader) result.facsHeader = facsHeader;
  return compactVertices ? compactRobloxMesh(result) : result;
}

/**
 * Parse a Roblox `.mesh` asset (versions 1.00-7.00: ASCII 1.00/1.01, binary 2.00-5.01,
 * and chunked 6.00/7.00 COREMESH v1). Extracts LOD0 geometry (or chosen LOD / all LODs),
 * vertex colors, tangents, skinning envelopes/bones/subsets, FACS metadata, and finite AABB bounds.
 */
export function parseRobloxMesh(
  bytes: Uint8Array,
  options?: ParseRobloxMeshOptions,
): ParsedRobloxMeshAsset | null {
  if (!bytes || bytes.length < 13) return null;

  const flipV = options?.flipV ?? true;
  const allLods = options?.allLods ?? false;
  const requestedLodIndex =
    options?.lodIndex !== undefined && Number.isInteger(options.lodIndex) && options.lodIndex >= 0
      ? options.lodIndex
      : 0;
  const compactVertices = options?.compactVertices ?? false;
  const dropDegenerateTriangles = options?.dropDegenerateTriangles ?? false;
  const maxVertices = options?.maxVertices ?? DEFAULT_MAX_MESH_VERTICES;
  const maxFaces = options?.maxFaces ?? DEFAULT_MAX_MESH_FACES;

  // Skip optional UTF-8 BOM (EF BB BF) for ASCII v1.00/v1.01 files.
  const bomOffset =
    bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf ? 3 : 0;

  // Locate end of version header line ("version X.YY\n" or "\r\n").
  const headerScanLimit = Math.min(bytes.length, bomOffset + 32);
  let nlPos = -1;
  for (let i = bomOffset; i < headerScanLimit; i++) {
    if (bytes[i] === 0x0a) {
      nlPos = i;
      break;
    }
  }
  if (nlPos < bomOffset + 11) return null;

  const headerLine = readAscii(bytes, bomOffset, nlPos - bomOffset).replace(/\r$/, '').trim();
  if (!headerLine.startsWith('version ')) return null;
  const version = headerLine.slice(8).trim();
  if (!SUPPORTED_MESH_VERSIONS.has(version)) return null;

  if (version === '1.00' || version === '1.01') {
    const text = TEXT_DECODER.decode(bomOffset > 0 ? bytes.subarray(bomOffset) : bytes);
    return parseRobloxMeshV1Ascii(text, version, flipV, maxVertices, maxFaces);
  }

  const headerStart = nlPos + 1;
  const major = version.charCodeAt(0) - 0x30; // 2..7
  if (major === 6 || major === 7) {
    return parseRobloxMeshChunkedV6(
      bytes,
      headerStart,
      version,
      flipV,
      allLods,
      requestedLodIndex,
      compactVertices,
      dropDegenerateTriangles,
      maxVertices,
      maxFaces,
    );
  }
  if (headerStart + 12 > bytes.length) return null;

  const sizeofHeader = readU16LE(bytes, headerStart);

  let sizeofVertex = 40;
  let sizeofFace = 12;
  let sizeofLod = 4;
  let numVerts = 0;
  let numFaces = 0;
  let numLods = 0;
  let numBones = 0;
  let sizeofBoneNamesBuffer = 0;
  let numSubsets = 0;
  let lodType: number | undefined;
  let numHighQualityLODs: number | undefined;
  let facsDataFormat: number | undefined;
  let facsDataSize = 0;

  if (major === 2) {
    if (sizeofHeader < 12 || headerStart + sizeofHeader > bytes.length) return null;
    sizeofVertex = bytes[headerStart + 2];
    sizeofFace = bytes[headerStart + 3];
    numVerts = readU32LE(bytes, headerStart + 4);
    numFaces = readU32LE(bytes, headerStart + 8);
  } else if (major === 3) {
    if (sizeofHeader < 16 || headerStart + sizeofHeader > bytes.length) return null;
    sizeofVertex = bytes[headerStart + 2];
    sizeofFace = bytes[headerStart + 3];
    sizeofLod = readU16LE(bytes, headerStart + 4);
    numLods = readU16LE(bytes, headerStart + 6);
    numVerts = readU32LE(bytes, headerStart + 8);
    numFaces = readU32LE(bytes, headerStart + 12);
  } else if (major === 4 || major === 5) {
    const minHeader = major === 5 ? 32 : 24;
    if (sizeofHeader < minHeader || headerStart + sizeofHeader > bytes.length) return null;
    lodType = readU16LE(bytes, headerStart + 2);
    numVerts = readU32LE(bytes, headerStart + 4);
    numFaces = readU32LE(bytes, headerStart + 8);
    numLods = readU16LE(bytes, headerStart + 12);
    numBones = readU16LE(bytes, headerStart + 14);
    sizeofBoneNamesBuffer = readU32LE(bytes, headerStart + 16);
    numSubsets = readU16LE(bytes, headerStart + 20);
    numHighQualityLODs = bytes[headerStart + 22];
    if (major === 5) {
      facsDataFormat = readU32LE(bytes, headerStart + 24);
      facsDataSize = readU32LE(bytes, headerStart + 28);
    }
  } else {
    return null;
  }

  if (sizeofVertex !== 36 && sizeofVertex !== 40) return null;
  if (sizeofFace !== 12) return null;
  if (numLods > 0 && sizeofLod !== 4) return null;
  if (numVerts === 0 || numVerts > maxVertices) return null;
  if (numFaces === 0 || numFaces > maxFaces) return null;

  // Validate total required byte ranges before allocating typed arrays.
  let pos = headerStart + sizeofHeader;
  const vertsByteLen = numVerts * sizeofVertex;
  if (pos + vertsByteLen > bytes.length) return null;
  const vertsOff = pos;
  pos += vertsByteLen;

  const hasEnvelopes = (major === 4 || major === 5) && numBones > 0;
  const envelopesByteLen = hasEnvelopes ? numVerts * 8 : 0;
  if (pos + envelopesByteLen > bytes.length) return null;
  const envelopesOff = pos;
  pos += envelopesByteLen;

  const facesByteLen = numFaces * sizeofFace;
  if (pos + facesByteLen > bytes.length) return null;
  const facesOff = pos;
  pos += facesByteLen;

  const lodsByteLen = numLods * sizeofLod;
  if (pos + lodsByteLen > bytes.length) return null;
  const lodsOff = pos;
  pos += lodsByteLen;

  const bonesByteLen = numBones * 60;
  if (pos + bonesByteLen > bytes.length) return null;
  const bonesOff = pos;
  pos += bonesByteLen;

  if (pos + sizeofBoneNamesBuffer > bytes.length) return null;
  const boneNamesOff = pos;
  pos += sizeofBoneNamesBuffer;

  const subsetsByteLen = numSubsets * 72;
  if (pos + subsetsByteLen > bytes.length) return null;
  const subsetsOff = pos;
  pos += subsetsByteLen;

  let facsData: Uint8Array | undefined;
  let facsHeader: RobloxMeshFacsHeader | undefined;
  if (major === 5 && facsDataSize > 0) {
    if (pos + facsDataSize > bytes.length) return null;
    facsData = bytes.slice(pos, pos + facsDataSize);
    if (facsDataFormat === 1 && facsData.length >= 20) {
      facsHeader = parseFacsFormat1Header(facsData);
    }
    pos += facsDataSize;
  }

  // Decode vertices. Track any non-finite positions so unreferenced LOD/orphan
  // vertices never poison GPU buffers or falsely reject valid LOD0 geometry.
  const { vertices, tangents, colors, nonFinitePosMask, missingNormalMask } = decodeMeshVertices(
    bytes,
    vertsOff,
    numVerts,
    sizeofVertex,
    flipV,
  );

  // Decode LOD offsets and select requested non-empty LOD face slice (unless allLods is requested).
  const lodRes = selectMeshLodIndices(
    bytes,
    facesOff,
    numFaces,
    numVerts,
    lodsOff,
    numLods,
    allLods,
    requestedLodIndex,
    nonFinitePosMask,
    dropDegenerateTriangles,
  );
  if (!lodRes) return null;
  const { lods, indices, validFaces } = lodRes;
  if (missingNormalMask) {
    recomputeMissingNormals(vertices, indices, numVerts, missingNormalMask);
  }

  // Decode skinning envelopes, bones, and subsets (v4/v5).
  let boneIndices: Uint8Array | undefined;
  let boneWeights: Float32Array | undefined;
  let bones: RobloxMeshBone[] | undefined;
  if (hasEnvelopes) {
    const skin = decodeMeshSkinning(
      bytes,
      envelopesOff,
      numVerts,
      numVerts,
      bonesOff,
      numBones,
      boneNamesOff,
      sizeofBoneNamesBuffer,
    );
    boneIndices = skin.boneIndices;
    boneWeights = skin.boneWeights;
    bones = skin.bones;
  }

  const subsets =
    numSubsets > 0
      ? decodeMeshSubsets(bytes, subsetsOff, numSubsets, numFaces, numVerts, numBones)
      : undefined;

  const bounds = computeMeshBounds(vertices, indices, numVerts);
  if (!bounds) return null;

  const result: ParsedRobloxMeshAsset = {
    version,
    vertices,
    indices,
    tangents,
    vertexCount: numVerts,
    faceCount: validFaces,
    totalFaceCount: numFaces,
    min: bounds.min,
    max: bounds.max,
    size: bounds.size,
  };
  if (colors) result.colors = colors;
  if (lodType !== undefined) result.lodType = lodType;
  if (lods) result.lods = lods;
  if (numHighQualityLODs !== undefined) result.numHighQualityLODs = numHighQualityLODs;
  if (boneIndices) result.boneIndices = boneIndices;
  if (boneWeights) result.boneWeights = boneWeights;
  if (bones) result.bones = bones;
  if (subsets) result.subsets = subsets;
  if (facsDataFormat !== undefined) result.facsDataFormat = facsDataFormat;
  if (major === 5) result.facsDataSize = facsDataSize;
  if (facsData) result.facsData = facsData;
  if (facsHeader) result.facsHeader = facsHeader;
  return compactVertices ? compactRobloxMesh(result) : result;
}

// ============================================================================
// Roblox CSGMesh / UnionOperation `MeshData` & `MeshData2` (`CSGMDL`) Parser
// ============================================================================

export interface ParsedCsgMesh {
  format: 'CSGMDL' | 'RobloxMesh';
  version: number | string;
  /** Interleaved pos(3), norm(3), uv(2) => 8 floats/vertex. */
  vertices: Float32Array;
  /** Triangle indices (3 * faceCount). */
  indices: Uint32Array;
  /** Per-vertex RGBA colors (4 bytes/vertex) when present. */
  colors?: Uint8Array;
  vertexCount: number;
  faceCount: number;
  min: [number, number, number];
  max: [number, number, number];
  size: [number, number, number];
}

export interface ParseCsgMeshOptions {
  flipV?: boolean;
  dropDegenerateTriangles?: boolean;
  compactVertices?: boolean;
  maxVertices?: number;
  maxFaces?: number;
}

/**
 * Compact a parsed CSG mesh so its vertex and color buffers contain only vertices
 * referenced by `mesh.indices`.
 */
export function compactCsgMesh(mesh: ParsedCsgMesh): ParsedCsgMesh {
  const { vertexCount, indices } = mesh;
  if (vertexCount === 0 || indices.length === 0) return mesh;

  const remap = new Int32Array(vertexCount).fill(-1);
  let nextIdx = 0;
  for (let i = 0; i < indices.length; i++) {
    const oldIdx = indices[i];
    if (oldIdx < vertexCount && remap[oldIdx] === -1) {
      remap[oldIdx] = nextIdx++;
    }
  }
  if (nextIdx === vertexCount) return mesh;

  const newVerts = new Float32Array(nextIdx * 8);
  const newColors = mesh.colors ? new Uint8Array(nextIdx * 4) : undefined;
  for (let oldIdx = 0; oldIdx < vertexCount; oldIdx++) {
    const newIdx = remap[oldIdx];
    if (newIdx < 0) continue;
    newVerts.set(mesh.vertices.subarray(oldIdx * 8, oldIdx * 8 + 8), newIdx * 8);
    if (newColors && mesh.colors) {
      newColors.set(mesh.colors.subarray(oldIdx * 4, oldIdx * 4 + 4), newIdx * 4);
    }
  }
  const newIndices = new Uint32Array(indices.length);
  for (let i = 0; i < indices.length; i++) {
    newIndices[i] = remap[indices[i]] >>> 0;
  }
  const out: ParsedCsgMesh = {
    ...mesh,
    vertices: newVerts,
    indices: newIndices,
    vertexCount: nextIdx,
  };
  if (newColors) out.colors = newColors;
  return out;
}

// Roblox Studio cyclic 31-byte XOR key used on obfuscated CSGMDL v2/v4 payloads.
const CSG_XOR_KEY = new Uint8Array([
  0x56, 0x2e, 0x6e, 0x58, 0x31, 0x20, 0x30, 0x04,
  0x34, 0x69, 0x0c, 0x77, 0x0c, 0x01, 0x5e, 0x00,
  0x1a, 0x60, 0x37, 0x69, 0x1d, 0x52, 0x2b, 0x07,
  0x4f, 0x24, 0x59, 0x65, 0x53, 0x04, 0x7a,
]);
const CSGMDL_MAGIC = [0x43, 0x53, 0x47, 0x4d, 0x44, 0x4c]; // "CSGMDL"

function matchesCsgMagic(buf: Uint8Array, xor: boolean): boolean {
  if (buf.length < 10) return false;
  for (let i = 0; i < CSGMDL_MAGIC.length; i++) {
    const b = xor ? (buf[i] ^ CSG_XOR_KEY[i]) : buf[i];
    if (b !== CSGMDL_MAGIC[i]) return false;
  }
  return true;
}

/** Return true if `bytes` begins with a raw or XOR-obfuscated `CSGMDL` header. */
export function isCsgMeshPayload(bytes: Uint8Array): boolean {
  return Boolean(bytes && bytes.length >= 10 && (matchesCsgMagic(bytes, false) || matchesCsgMagic(bytes, true)));
}

function decodeCsgDeltaIndices(
  buf: Uint8Array,
  off: number,
  byteLen: number,
  indexCount: number,
): Uint32Array | null {
  if (off < 0 || byteLen < 0 || off + byteLen > buf.length) return null;
  const out = new Uint32Array(indexCount);
  let pos = off;
  const end = off + byteLen;
  let last = 0;
  for (let i = 0; i < indexCount; i++) {
    if (pos >= end) return null;
    const b0 = buf[pos++];
    let delta: number;
    if ((b0 & 0x80) !== 0) {
      if (pos + 2 > end) return null;
      const b1 = buf[pos++];
      const b2 = buf[pos++];
      let v = ((b0 & 0x7f) << 16) | (b1 << 8) | b2;
      // Sign-extend 23-bit signed delta.
      if ((v & 0x400000) !== 0) v -= 0x800000;
      delta = v;
    } else {
      // Sign-extend 7-bit signed delta.
      delta = (b0 & 0x40) !== 0 ? (b0 - 0x80) : b0;
    }
    last = (last + delta) | 0;
    if (last < 0) return null;
    out[i] = last >>> 0;
  }
  return out;
}

/**
 * Decode Roblox Studio `UnionOperation` / `PartOperation` / `CSGMesh` binary
 * `MeshData` or `MeshData2` (`CSGMDL` v2/v4/v5, raw or XOR-obfuscated, or
 * embedded Roblox `.mesh` v1-v5) into validated triangle geometry and bounds.
 */
export function parseCsgMeshData(
  bytes: Uint8Array,
  options?: ParseCsgMeshOptions,
): ParsedCsgMesh | null {
  if (!bytes || bytes.length < 16) return null;

  const flipV = options?.flipV ?? true;
  const dropDegenerateTriangles = options?.dropDegenerateTriangles ?? false;
  const compactVertices = options?.compactVertices ?? false;
  const maxVertices = options?.maxVertices ?? DEFAULT_MAX_MESH_VERTICES;
  const maxFaces = options?.maxFaces ?? DEFAULT_MAX_MESH_FACES;

  // Embedded standard Roblox `.mesh` fallback ("version X.YY\n...", with optional UTF-8 BOM).
  const bomOff =
    bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf ? 3 : 0;
  if (readAscii(bytes, bomOff, 8) === 'version ') {
    const parsed = parseRobloxMesh(bytes, {
      flipV,
      dropDegenerateTriangles,
      compactVertices,
      maxVertices,
      maxFaces,
    });
    if (!parsed) return null;
    const out: ParsedCsgMesh = {
      format: 'RobloxMesh',
      version: parsed.version,
      vertices: parsed.vertices,
      indices: parsed.indices,
      vertexCount: parsed.vertexCount,
      faceCount: parsed.faceCount,
      min: parsed.min,
      max: parsed.max,
      size: parsed.size,
    };
    if (parsed.colors) out.colors = parsed.colors;
    return out;
  }

  let data = bytes;
  if (!matchesCsgMagic(bytes, false)) {
    if (!matchesCsgMagic(bytes, true)) return null;
    data = new Uint8Array(bytes.length);
    for (let i = 0; i < bytes.length; i++) {
      data[i] = bytes[i] ^ CSG_XOR_KEY[i % CSG_XOR_KEY.length];
    }
  }

  const version = readU32LE(data, 6);
  if (version !== 2 && version !== 4 && version !== 5) return null;

  let pos = 10;
  // CSGMDL v2/v4/v5 may carry a 16-byte hash or extended metadata followed by "MESH" tag,
  // or "MESH" directly, or directly (vertexCount, vertexStride) after version.
  const meshScanEnd = Math.min(data.length - 4, pos + 48);
  for (let scan = pos; scan <= meshScanEnd; scan++) {
    if (
      data[scan] === 0x4d &&
      data[scan + 1] === 0x45 &&
      data[scan + 2] === 0x53 &&
      data[scan + 3] === 0x48
    ) {
      pos = scan + 4;
      break;
    }
  }

  if (pos + 8 > data.length) return null;
  const vertexCount = readU32LE(data, pos);
  const vertexStride = readU32LE(data, pos + 4);
  pos += 8;

  if (vertexCount === 0 || vertexCount > maxVertices) return null;
  if (vertexStride < 36 || vertexStride > 256) return null;

  const vertsByteLen = vertexCount * vertexStride;
  if (!Number.isSafeInteger(vertsByteLen) || vertsByteLen > data.length - pos) return null;
  const vertsOff = pos;
  pos += vertsByteLen;

  if (pos + 4 > data.length) return null;
  const rawIndexCount = readU32LE(data, pos);
  pos += 4;
  if (rawIndexCount < 3 || rawIndexCount > maxFaces * 3) return null;

  // Read index stream: either (u32 byteLen + delta/plain stream) or raw u32[rawIndexCount].
  let rawIndices: Uint32Array | null = null;
  if (pos + 4 <= data.length) {
    const maybeByteLen = readU32LE(data, pos);
    if (maybeByteLen > 0 && maybeByteLen <= data.length - pos - 4) {
      if (maybeByteLen === rawIndexCount * 4) {
        pos += 4;
        rawIndices = new Uint32Array(rawIndexCount);
        for (let i = 0; i < rawIndexCount; i++) {
          rawIndices[i] = readU32LE(data, pos + i * 4);
        }
        pos += maybeByteLen;
      } else if (maybeByteLen < rawIndexCount * 4) {
        const decoded = decodeCsgDeltaIndices(data, pos + 4, maybeByteLen, rawIndexCount);
        if (decoded) {
          rawIndices = decoded;
          pos += 4 + maybeByteLen;
        }
      }
    }
  }
  if (!rawIndices) {
    if (pos + rawIndexCount * 4 > data.length) return null;
    rawIndices = new Uint32Array(rawIndexCount);
    for (let i = 0; i < rawIndexCount; i++) {
      rawIndices[i] = readU32LE(data, pos + i * 4);
    }
    pos += rawIndexCount * 4;
  }

  // Decode vertices: pos(3f32 @ 0), normal(3f32 @ 12), rgba(4u8 @ 24), uv(2f32 @ 28).
  const vertices = new Float32Array(vertexCount * 8);
  const colors = new Uint8Array(vertexCount * 4);
  let nonFinitePosMask: Uint8Array | null = null;
  let missingNormalMask: Uint8Array | null = null;

  for (let i = 0; i < vertexCount; i++) {
    const vOff = vertsOff + i * vertexStride;
    let px = readF32LE(data, vOff);
    let py = readF32LE(data, vOff + 4);
    let pz = readF32LE(data, vOff + 8);
    if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) {
      if (!nonFinitePosMask) nonFinitePosMask = new Uint8Array(vertexCount);
      nonFinitePosMask[i] = 1;
      px = 0;
      py = 0;
      pz = 0;
    }
    const rnx = readF32LE(data, vOff + 12);
    const rny = readF32LE(data, vOff + 16);
    const rnz = readF32LE(data, vOff + 20);
    if (!isValidNormal(rnx, rny, rnz)) {
      if (!missingNormalMask) missingNormalMask = new Uint8Array(vertexCount);
      missingNormalMask[i] = 1;
    }
    const [nx, ny, nz] = sanitizeNormal(rnx, rny, rnz);
    const cBase = i * 4;
    colors[cBase] = data[vOff + 24];
    colors[cBase + 1] = data[vOff + 25];
    colors[cBase + 2] = data[vOff + 26];
    colors[cBase + 3] = data[vOff + 27];

    const rawU = readF32LE(data, vOff + 28);
    const rawV = readF32LE(data, vOff + 32);
    const u = Number.isFinite(rawU) ? rawU : 0;
    const v = Number.isFinite(rawV) ? (flipV ? 1.0 - rawV : rawV) : 0;

    const base = i * 8;
    vertices[base] = px;
    vertices[base + 1] = py;
    vertices[base + 2] = pz;
    vertices[base + 3] = nx;
    vertices[base + 4] = ny;
    vertices[base + 5] = nz;
    vertices[base + 6] = u;
    vertices[base + 7] = v;
  }

  // Filter triangles to valid in-bounds vertex indices and reject non-finite referenced vertices.
  const triCount = Math.floor(rawIndexCount / 3);
  const filtered = new Uint32Array(triCount * 3);
  let validFaces = 0;
  for (let t = 0; t < triCount; t++) {
    const a = rawIndices[t * 3];
    const b = rawIndices[t * 3 + 1];
    const c = rawIndices[t * 3 + 2];
    if (a >= vertexCount || b >= vertexCount || c >= vertexCount) continue;
    if (dropDegenerateTriangles && (a === b || b === c || a === c)) continue;
    if (nonFinitePosMask && (nonFinitePosMask[a] || nonFinitePosMask[b] || nonFinitePosMask[c])) {
      return null;
    }
    const o = validFaces * 3;
    filtered[o] = a;
    filtered[o + 1] = b;
    filtered[o + 2] = c;
    validFaces++;
  }
  if (validFaces === 0) return null;
  const indices = validFaces === triCount ? filtered : filtered.subarray(0, validFaces * 3);
  if (missingNormalMask) {
    recomputeMissingNormals(vertices, indices, vertexCount, missingNormalMask);
  }

  const bounds = computeMeshBounds(vertices, indices, vertexCount);
  if (!bounds) return null;

  const result: ParsedCsgMesh = {
    format: 'CSGMDL',
    version,
    vertices,
    indices,
    colors,
    vertexCount,
    faceCount: validFaces,
    min: bounds.min,
    max: bounds.max,
    size: bounds.size,
  };
  return compactVertices ? compactCsgMesh(result) : result;
}
