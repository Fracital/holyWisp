// Binary RBXL (<roblox!>) mesh and texture extractor for Roblox Studio web shell.
// Reuses the LZ4/Zstd chunk pattern from studio-terrain-rbxl.ts to read INST, PROP,
// and PRNT chunks for MeshPart, SpecialMesh, SurfaceAppearance, and base Part classes,
// then matches extracted mesh specs to live scene parts by (Name, closest 3D position).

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

export interface ExtractedPartMesh {
  partId: number;
  meshUrl: string;
  textureUrl?: string;
  scale?: [number, number, number];
  fitToPartSize?: boolean;
}

export interface ExtractRbxlPartMeshesOptions {
  zstdDecompress?: (src: Uint8Array, uncompressedLength: number) => Uint8Array | null;
}

const RBXL_MAGIC = [
  0x3c, 0x72, 0x6f, 0x62, 0x6c, 0x6f, 0x78, 0x21,
  0x89, 0xff, 0x0d, 0x0a, 0x1a, 0x0a,
];
const ZSTD_MAGIC = 0xfd2fb528;

const PROP_STRING = 0x01;
const PROP_VECTOR3 = 0x0e;
const PROP_CFRAME = 0x10;
const PROP_CONTENT = 0x22;

const TARGET_CLASSES = new Set([
  'MeshPart',
  'SpecialMesh',
  'SurfaceAppearance',
  'Part',
  'WedgePart',
  'SpawnLocation',
  'CornerWedgePart',
]);

const BASE_PART_CLASSES = new Set([
  'Part',
  'WedgePart',
  'SpawnLocation',
  'CornerWedgePart',
]);

const TEXT_DECODER = new TextDecoder('utf-8');
const F32_U32 = new Uint32Array(1);
const F32_VIEW = new Float32Array(F32_U32.buffer);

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
  return true;
}

function readAscii(buf: Uint8Array, off: number, len: number): string {
  if (len <= 0 || off + len > buf.length) return '';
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
  zstdDecompress?: (src: Uint8Array, uncompressedLength: number) => Uint8Array | null,
): Uint8Array | null {
  if (compLen === 0) {
    if (payloadStart + uncompLen > bytes.length) return null;
    return bytes.subarray(payloadStart, payloadStart + uncompLen);
  }
  if (payloadStart + compLen > bytes.length) return null;
  const src = bytes.subarray(payloadStart, payloadStart + compLen);
  if (src.length >= 4 && readU32LE(src, 0) === ZSTD_MAGIC) {
    return zstdDecompress ? zstdDecompress(src, uncompLen) : null;
  }
  return lz4BlockDecompress(src, uncompLen);
}

function readInterleavedU32BE(raw: Uint8Array, off: number, count: number): Uint32Array | null {
  if (count < 0 || off + count * 4 > raw.length) return null;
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

function readStringArray(raw: Uint8Array, off: number, count: number): string[] | null {
  const out: string[] = new Array(count);
  let pos = off;
  for (let i = 0; i < count; i++) {
    if (pos + 4 > raw.length) return null;
    const len = readU32LE(raw, pos);
    pos += 4;
    if (pos + len > raw.length) return null;
    out[i] = len > 0 ? TEXT_DECODER.decode(raw.subarray(pos, pos + len)) : '';
    pos += len;
  }
  return out;
}

function readContentArray(raw: Uint8Array, off: number, count: number): string[] | null {
  const rawU = readInterleavedU32BE(raw, off, count);
  if (!rawU) return null;
  let pos = off + count * 4;
  if (pos + 4 > raw.length) return null;
  const uriCount = readU32LE(raw, pos);
  pos += 4;
  if (uriCount > raw.length) return null;
  const uris = readStringArray(raw, pos, uriCount);
  if (!uris) return null;

  let zzUriTotal = 0;
  let plainUriTotal = 0;
  for (let i = 0; i < count; i++) {
    const v = rawU[i];
    const zz = (v >>> 1) ^ -(v & 1);
    if (zz === 1) zzUriTotal++;
    if (v === 1) plainUriTotal++;
  }
  const useZigzag = zzUriTotal === uriCount || plainUriTotal !== uriCount;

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

function readCFramePositions(
  raw: Uint8Array,
  off: number,
  count: number,
): { x: Float32Array; y: Float32Array; z: Float32Array } | null {
  let pos = off;
  for (let i = 0; i < count; i++) {
    if (pos >= raw.length) return null;
    const orientId = raw[pos++];
    if (orientId === 0) {
      if (pos + 36 > raw.length) return null;
      // Validate offset advances cleanly over 3x3 little-endian rotation matrix.
      const _unused = readF32LE(raw, pos);
      void _unused;
      pos += 36;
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
  return { x, y, z };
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

function normalizeAssetUrl(raw: string | undefined): string | null {
  if (!raw) return null;
  const s = raw.trim();
  if (!s) return null;

  const rbxAssetIdMatch = s.match(/^rbxassetid:\/\/(\d+)/i);
  if (rbxAssetIdMatch) {
    return `/v1/asset/?id=${rbxAssetIdMatch[1]}`;
  }

  const httpMatch = s.match(/^https?:\/\/(?:[a-z0-9-]+\.)*roblox\.com\/asset\/?\?[^#]*\bid=(\d+)/i);
  if (httpMatch) {
    return `/v1/asset/?id=${httpMatch[1]}`;
  }

  if (/^rbxasset:\/\//i.test(s)) {
    const rel = s.replace(/^rbxasset:\/\/+/i, '');
    if (!rel) return null;
    return `/studio-content/${rel}`;
  }

  if (s.startsWith('/v1/asset/') || s.startsWith('/studio-content/')) {
    return s;
  }

  if (/^\d+$/.test(s)) {
    return `/v1/asset/?id=${s}`;
  }

  return null;
}

interface RbxlClassEntry {
  className: string;
  referents: Int32Array;
  names?: string[];
  posX?: Float32Array;
  posY?: Float32Array;
  posZ?: Float32Array;
  meshIds?: string[];
  meshContents?: string[];
  textureIds?: string[];
  textureContents?: string[];
  colorMaps?: string[];
  colorMapContents?: string[];
  scaleX?: Float32Array;
  scaleY?: Float32Array;
  scaleZ?: Float32Array;
}

interface ExtractedCandidate {
  name: string;
  x: number;
  y: number;
  z: number;
  meshUrl: string;
  textureUrl?: string;
  scale?: [number, number, number];
  fitToPartSize: boolean;
}

export function extractRbxlPartMeshes(
  bytes: Uint8Array,
  parts: readonly RbxlPartRef[],
  options?: ExtractRbxlPartMeshesOptions,
): ExtractedPartMesh[] {
  if (!bytes || bytes.length < 32 || parts.length === 0 || !matchesMagic(bytes)) {
    return [];
  }

  const zstdDecompress = options?.zstdDecompress;
  const classesById = new Map<number, RbxlClassEntry>();
  const parentByChild = new Map<number, number>();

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

    // INST
    if (c0 === 0x49 && c1 === 0x4e && c2 === 0x53 && c3 === 0x54) {
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, zstdDecompress);
      if (!raw || raw.length < 13) continue;
      const cid = readU32LE(raw, 0);
      const nameLen = readU32LE(raw, 4);
      const className = readAscii(raw, 8, nameLen);
      if (!TARGET_CLASSES.has(className)) continue;
      const formatOff = 8 + nameLen;
      if (formatOff + 5 > raw.length) continue;
      const count = readU32LE(raw, formatOff + 1);
      const referents = readReferents(raw, formatOff + 5, count);
      if (!referents) continue;
      classesById.set(cid, { className, referents });
      continue;
    }

    // PROP
    if (c0 === 0x50 && c1 === 0x52 && c2 === 0x4f && c3 === 0x50) {
      // Skip chunks for classes we did not record without decompressing when possible?
      // The classId is inside the compressed payload, so decompress first.
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, zstdDecompress);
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
        if (cls.className === 'MeshPart' || BASE_PART_CLASSES.has(cls.className)) {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.names = arr;
        }
      } else if (propName === 'CFrame' && typeId === PROP_CFRAME) {
        if (cls.className === 'MeshPart' || BASE_PART_CLASSES.has(cls.className)) {
          const cf = readCFramePositions(raw, dataOff, count);
          if (cf) {
            cls.posX = cf.x;
            cls.posY = cf.y;
            cls.posZ = cf.z;
          }
        }
      } else if (propName === 'MeshId' && typeId === PROP_STRING) {
        if (cls.className === 'MeshPart' || cls.className === 'SpecialMesh') {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.meshIds = arr;
        }
      } else if (propName === 'MeshContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'MeshPart') {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.meshContents = arr;
        }
      } else if ((propName === 'TextureID' || propName === 'TextureId') && typeId === PROP_STRING) {
        if (cls.className === 'MeshPart' || cls.className === 'SpecialMesh') {
          const arr = readStringArray(raw, dataOff, count);
          if (arr) cls.textureIds = arr;
        }
      } else if (propName === 'TextureContent' && typeId === PROP_CONTENT) {
        if (cls.className === 'MeshPart') {
          const arr = readContentArray(raw, dataOff, count);
          if (arr) cls.textureContents = arr;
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
      } else if (propName === 'Scale' && typeId === PROP_VECTOR3) {
        if (cls.className === 'SpecialMesh') {
          const vec = readVector3Array(raw, dataOff, count);
          if (vec) {
            cls.scaleX = vec.x;
            cls.scaleY = vec.y;
            cls.scaleZ = vec.z;
          }
        }
      }
      continue;
    }

    // PRNT
    if (c0 === 0x50 && c1 === 0x52 && c2 === 0x4e && c3 === 0x54) {
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, zstdDecompress);
      if (!raw || raw.length < 5) continue;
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

  // Index SpecialMesh and SurfaceAppearance children by their parent referent.
  const specialMeshByParent = new Map<number, {
    meshUrl: string;
    textureUrl?: string;
    scale: [number, number, number];
  }>();
  const surfaceColorByParent = new Map<number, string>();

  for (const cls of classesById.values()) {
    const count = cls.referents.length;
    if (cls.className === 'SpecialMesh') {
      for (let i = 0; i < count; i++) {
        const ref = cls.referents[i];
        const parentRef = parentByChild.get(ref);
        if (parentRef === undefined) continue;
        const meshUrl = normalizeAssetUrl(cls.meshIds?.[i]);
        if (!meshUrl) continue;
        const textureUrl = normalizeAssetUrl(cls.textureIds?.[i]) ?? undefined;
        const sx = cls.scaleX ? cls.scaleX[i] : 1;
        const sy = cls.scaleY ? cls.scaleY[i] : 1;
        const sz = cls.scaleZ ? cls.scaleZ[i] : 1;
        const scale: [number, number, number] = [
          Number.isFinite(sx) && sx !== 0 ? sx : 1,
          Number.isFinite(sy) && sy !== 0 ? sy : 1,
          Number.isFinite(sz) && sz !== 0 ? sz : 1,
        ];
        if (!specialMeshByParent.has(parentRef)) {
          specialMeshByParent.set(parentRef, { meshUrl, textureUrl, scale });
        }
      }
    } else if (cls.className === 'SurfaceAppearance') {
      for (let i = 0; i < count; i++) {
        const ref = cls.referents[i];
        const parentRef = parentByChild.get(ref);
        if (parentRef === undefined) continue;
        const rawTex = cls.colorMaps?.[i] || cls.colorMapContents?.[i];
        const colorUrl = normalizeAssetUrl(rawTex);
        if (colorUrl && !surfaceColorByParent.has(parentRef)) {
          surfaceColorByParent.set(parentRef, colorUrl);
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
          normalizeAssetUrl(cls.meshIds?.[i]) ||
          normalizeAssetUrl(cls.meshContents?.[i]);
        if (!meshUrl) continue;

        const textureUrl =
          normalizeAssetUrl(cls.textureIds?.[i]) ||
          normalizeAssetUrl(cls.textureContents?.[i]) ||
          surfaceColorByParent.get(ref) ||
          undefined;

        candidates.push({
          name,
          x,
          y,
          z,
          meshUrl,
          textureUrl,
          fitToPartSize: true,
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

        const textureUrl = sm.textureUrl || surfaceColorByParent.get(ref) || undefined;
        candidates.push({
          name,
          x,
          y,
          z,
          meshUrl: sm.meshUrl,
          textureUrl,
          scale: sm.scale,
          fitToPartSize: false,
        });
      }
    }
  }

  if (candidates.length === 0) return [];

  // Index scene parts by name for fast 1-to-1 matching by (Name, closest 3D position).
  const partsByName = new Map<string, RbxlPartRef[]>();
  for (const p of parts) {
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

    let bestPart: RbxlPartRef | null = null;
    let bestDistSq = Infinity;
    for (const p of bucket) {
      if (usedPartIds.has(p.id)) continue;
      const dx = p.x - cand.x;
      const dy = p.y - cand.y;
      const dz = p.z - cand.z;
      const distSq = dx * dx + dy * dy + dz * dz;
      if (distSq < bestDistSq) {
        bestDistSq = distSq;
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
    results.push(out);
  }

  return results;
}
