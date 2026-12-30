// Binary RBXL / XML RBXLX Terrain SmoothGrid (v5) & MaterialColors codec for Roblox Studio web shell.
// Decodes/encodes <roblox!> INST/PROP chunks (raw, LZ4, or optional Zstd callback),
// Base64 <BinaryString> payloads, 4x4x4 voxel cells, MaterialColors, and Enum.Material mappings.

import { TERRAIN_MATERIALS, type StudioTerrainEngine } from './studio-terrain-engine';

export interface TerrainRbxlBounds {
  minX: number;
  maxX: number;
  minY: number;
  maxY: number;
  minZ: number;
  maxZ: number;
}

export interface TerrainRbxlResult {
  regions: number;
  voxels: number;
  bounds?: TerrainRbxlBounds;
  seaLevel: number | null;
  materialColors?: Record<number, [number, number, number]>;
}

export interface ExtractedTerrainRbxlData {
  smoothGrid: Uint8Array | null;
  materialColors: Uint8Array | null;
  waterColor?: [number, number, number];
  waterTransparency?: number;
  waterReflectance?: number;
  waterWaveSize?: number;
  waterWaveSpeed?: number;
  decoration?: boolean;
  grassLength?: number;
  shorelinesUpgraded?: boolean;
}

export interface LoadTerrainFromRbxlOptions {
  zstdDecompress?: (src: Uint8Array, uncompressedLength: number) => Uint8Array | null;
  maxChunks?: number;
}

const RBXL_MAGIC = [
  0x3c, 0x72, 0x6f, 0x62, 0x6c, 0x6f, 0x78, 0x21,
  0x89, 0xff, 0x0d, 0x0a, 0x1a, 0x0a,
];
const ZSTD_MAGIC = 0xfd2fb528;
const MAX_UNCOMPRESSED_LENGTH = 256 * 1024 * 1024;
const MAX_BASE64_DECODED_BYTES = 128 * 1024 * 1024;
const MATERIAL_COLORS_COUNT = 23;
const MATERIAL_COLORS_BYTE_LEN = MATERIAL_COLORS_COUNT * 3; // 69 bytes

// Roblox SmoothGrid v5 material index (0..22) -> material name matching Enum.Material / TERRAIN_MATERIALS.
export const RBXL_TERRAIN_MATERIAL_NAMES: readonly string[] = [
  'Air',
  'Water',
  'Grass',
  'Slate',
  'Concrete',
  'Brick',
  'Sand',
  'WoodPlanks',
  'Rock',
  'Glacier',
  'Snow',
  'Sandstone',
  'Mud',
  'Basalt',
  'Ground',
  'CrackedLava',
  'Asphalt',
  'Cobblestone',
  'Ice',
  'LeafyGrass',
  'Salt',
  'Limestone',
  'Pavement',
];

// Complete Roblox Studio 0.751 Enum.Material numeric ID table.
export const ROBLOX_ENUM_MATERIAL_BY_NAME: Readonly<Record<string, number>> = {
  Plastic: 256,
  SmoothPlastic: 272,
  Neon: 288,
  Wood: 512,
  WoodPlanks: 528,
  Marble: 784,
  Basalt: 788,
  Slate: 800,
  CrackedLava: 804,
  Concrete: 816,
  Limestone: 820,
  Granite: 832,
  Pavement: 836,
  Brick: 848,
  Pebble: 864,
  Cobblestone: 880,
  Rock: 896,
  Sandstone: 912,
  CorrodedMetal: 1040,
  DiamondPlate: 1056,
  Foil: 1072,
  Metal: 1088,
  Grass: 1280,
  LeafyGrass: 1284,
  Sand: 1296,
  Fabric: 1312,
  Snow: 1328,
  Mud: 1344,
  Ground: 1360,
  Asphalt: 1376,
  Salt: 1392,
  Ice: 1536,
  Glacier: 1552,
  Glass: 1568,
  ForceField: 1584,
  Air: 1792,
  Water: 2048,
  Cardboard: 2304,
  Carpet: 2305,
  CeramicTiles: 2306,
  ClayRoofTiles: 2307,
  RoofShingles: 2308,
  Leather: 2309,
  Plaster: 2310,
  Rubber: 2311,
};

export const ROBLOX_ENUM_MATERIAL_BY_ID: ReadonlyMap<number, string> = new Map<number, string>(
  Object.entries(ROBLOX_ENUM_MATERIAL_BY_NAME).map(([name, id]) => [id, name]),
);

const ENGINE_MAT_ID_BY_NAME = new Map<string, number>();
const ENGINE_MAT_NAME_BY_ID = new Map<number, string>();
for (const mat of TERRAIN_MATERIALS) {
  ENGINE_MAT_ID_BY_NAME.set(mat.name.toLowerCase(), mat.id);
  ENGINE_MAT_NAME_BY_ID.set(mat.id, mat.name);
}

// Map SmoothGrid v5 material ID (0..22) <-> StudioTerrainEngine material ID (0..22) & Enum.Material ID.
const SMOOTH_MAT_TO_ENGINE = new Uint8Array(64);
const ENGINE_MAT_TO_SMOOTH = new Uint8Array(64);
export const SMOOTH_GRID_TO_ENUM_MATERIAL = new Uint16Array(MATERIAL_COLORS_COUNT);
export const ENUM_MATERIAL_TO_SMOOTH_GRID = new Map<number, number>();

const DEFAULT_GRASS_ENGINE_ID = ENGINE_MAT_ID_BY_NAME.get('grass') ?? 0;
SMOOTH_MAT_TO_ENGINE.fill(DEFAULT_GRASS_ENGINE_ID);
ENGINE_MAT_TO_SMOOTH.fill(2); // Grass

for (let smoothId = 0; smoothId < RBXL_TERRAIN_MATERIAL_NAMES.length; smoothId++) {
  const name = RBXL_TERRAIN_MATERIAL_NAMES[smoothId];
  const engineId = ENGINE_MAT_ID_BY_NAME.get(name.toLowerCase());
  if (engineId !== undefined) {
    SMOOTH_MAT_TO_ENGINE[smoothId] = engineId;
    if (engineId >= 0 && engineId < ENGINE_MAT_TO_SMOOTH.length) {
      ENGINE_MAT_TO_SMOOTH[engineId] = smoothId;
    }
  }
  const enumId = ROBLOX_ENUM_MATERIAL_BY_NAME[name] ?? 1792;
  SMOOTH_GRID_TO_ENUM_MATERIAL[smoothId] = enumId;
  ENUM_MATERIAL_TO_SMOOTH_GRID.set(enumId, smoothId);
}

export function smoothGridMaterialToEngineId(smoothId: number): number {
  if (!Number.isInteger(smoothId) || smoothId < 0 || smoothId >= SMOOTH_MAT_TO_ENGINE.length) {
    return DEFAULT_GRASS_ENGINE_ID;
  }
  return SMOOTH_MAT_TO_ENGINE[smoothId];
}

export function engineIdToSmoothGridMaterial(engineId: number): number {
  if (!Number.isInteger(engineId) || engineId < 0 || engineId >= ENGINE_MAT_TO_SMOOTH.length) {
    return 2; // Grass
  }
  return ENGINE_MAT_TO_SMOOTH[engineId];
}

export function smoothGridMaterialToEnumId(smoothId: number): number {
  if (!Number.isInteger(smoothId) || smoothId < 0 || smoothId >= SMOOTH_GRID_TO_ENUM_MATERIAL.length) {
    return ROBLOX_ENUM_MATERIAL_BY_NAME.Air;
  }
  return SMOOTH_GRID_TO_ENUM_MATERIAL[smoothId];
}

export function enumIdToSmoothGridMaterial(enumId: number): number {
  return ENUM_MATERIAL_TO_SMOOTH_GRID.get(enumId) ?? 0;
}

// Authentic Roblox Studio default Terrain.MaterialColors (69 bytes = 23 x RGB uint8).
export const DEFAULT_MATERIAL_COLORS_BASE64 =
  'AAAAAAAAan8/P39rf2Y/ilY+j35fi21PZmxvZbDqw8faiVpHOi4kHh4lZlw76JxKc3trhHtagcLgc4RKxr21zq2UlJSM';

const BASE64_CHARS = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
const BASE64_DECODE_LUT = new Int8Array(128).fill(-1);
for (let i = 0; i < BASE64_CHARS.length; i++) {
  BASE64_DECODE_LUT[BASE64_CHARS.charCodeAt(i)] = i;
}

/**
 * Pure, environment-independent Base64 decoder (ignores ASCII whitespace, rejects malformed input).
 */
export function decodeBase64(input: string, maxDecodedBytes = MAX_BASE64_DECODED_BYTES): Uint8Array | null {
  if (typeof input !== 'string') return null;
  const maxBytes = Number.isInteger(maxDecodedBytes) && maxDecodedBytes >= 0
    ? Math.min(maxDecodedBytes, MAX_BASE64_DECODED_BYTES)
    : MAX_BASE64_DECODED_BYTES;

  // Strip optional XML CDATA wrapper if passed directly from .rbxlx text.
  let text = input.trim();
  if (text.startsWith('<![CDATA[') && text.endsWith(']]>')) {
    text = text.slice(9, -3);
  }

  // First pass: validate characters and count non-whitespace symbols + trailing padding.
  const maxValidChars = Math.ceil(maxBytes / 3) * 4 + 4;
  let validCount = 0;
  let padCount = 0;
  let seenPad = false;
  for (let i = 0; i < text.length; i++) {
    const code = text.charCodeAt(i);
    if (code === 0x20 || code === 0x09 || code === 0x0a || code === 0x0d) continue;
    if (code === 0x3d) { // '='
      seenPad = true;
      padCount++;
      validCount++;
      if (padCount > 2 || validCount > maxValidChars) return null;
      continue;
    }
    if (seenPad) return null;
    if (code >= 128 || BASE64_DECODE_LUT[code] < 0) return null;
    validCount++;
    if (validCount > maxValidChars) return null;
  }

  if (validCount === 0) return new Uint8Array(0);
  if ((validCount & 3) === 1) return null;
  if (padCount > 0 && (validCount & 3) !== 0) return null;

  const fullGroups = validCount >>> 2;
  const rem = validCount & 3;
  const outLen = padCount > 0
    ? fullGroups * 3 - padCount
    : fullGroups * 3 + (rem === 2 ? 1 : rem === 3 ? 2 : 0);

  if (outLen < 0 || outLen > maxBytes) return null;

  const out = new Uint8Array(outLen);
  let di = 0;
  let acc = 0;
  let bits = 0;
  for (let i = 0; i < text.length; i++) {
    const code = text.charCodeAt(i);
    if (code === 0x20 || code === 0x09 || code === 0x0a || code === 0x0d || code === 0x3d) continue;
    acc = (acc << 6) | BASE64_DECODE_LUT[code];
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (di < outLen) {
        out[di++] = (acc >>> bits) & 0xff;
      }
    }
  }
  return di === outLen ? out : null;
}

/**
 * Pure, environment-independent Base64 encoder.
 */
export function encodeBase64(bytes: Uint8Array): string {
  if (!(bytes instanceof Uint8Array) || bytes.length === 0) return '';
  const chunks: string[] = [];
  const len = bytes.length;
  const CHUNK_STRIDE = 16383; // multiple of 3 to avoid huge string concat overhead
  for (let start = 0; start < len; start += CHUNK_STRIDE) {
    const end = Math.min(len, start + CHUNK_STRIDE);
    let s = '';
    let i = start;
    for (; i + 2 < end; i += 3) {
      const n = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
      s +=
        BASE64_CHARS[(n >>> 18) & 63] +
        BASE64_CHARS[(n >>> 12) & 63] +
        BASE64_CHARS[(n >>> 6) & 63] +
        BASE64_CHARS[n & 63];
    }
    const rem = end - i;
    if (rem === 1) {
      const n = bytes[i] << 16;
      s += BASE64_CHARS[(n >>> 18) & 63] + BASE64_CHARS[(n >>> 12) & 63] + '==';
    } else if (rem === 2) {
      const n = (bytes[i] << 16) | (bytes[i + 1] << 8);
      s +=
        BASE64_CHARS[(n >>> 18) & 63] +
        BASE64_CHARS[(n >>> 12) & 63] +
        BASE64_CHARS[(n >>> 6) & 63] +
        '=';
    }
    chunks.push(s);
  }
  return chunks.join('');
}

export const DEFAULT_MATERIAL_COLORS_BYTES: Uint8Array =
  decodeBase64(DEFAULT_MATERIAL_COLORS_BASE64) ?? new Uint8Array(MATERIAL_COLORS_BYTE_LEN);

function clampUnit(v: number): number {
  if (!Number.isFinite(v)) return 0;
  return v < 0 ? 0 : v > 1 ? 1 : v;
}

/**
 * Decodes Terrain.MaterialColors (raw 69-byte BinaryString or Base64 string) into a map
 * keyed by StudioTerrainEngine material ID with normalized [r, g, b] in [0..1].
 * Air (0) and Water (1) are skipped as in Roblox Studio.
 */
export function decodeMaterialColors(
  input: Uint8Array | string | null | undefined,
): Record<number, [number, number, number]> {
  const bytes = typeof input === 'string' ? decodeBase64(input, 4096) : input;
  const out: Record<number, [number, number, number]> = {};
  if (!(bytes instanceof Uint8Array) || bytes.length < 3) return out;
  const count = Math.min(MATERIAL_COLORS_COUNT, Math.floor(bytes.length / 3));
  for (let smoothId = 2; smoothId < count; smoothId++) {
    const off = smoothId * 3;
    const engineId = SMOOTH_MAT_TO_ENGINE[smoothId];
    out[engineId] = [bytes[off] / 255, bytes[off + 1] / 255, bytes[off + 2] / 255];
  }
  return out;
}

/**
 * Decodes Terrain.MaterialColors (raw bytes or Base64) into a map keyed by Enum.Material name.
 */
export function decodeMaterialColorsByName(
  input: Uint8Array | string | null | undefined,
): Record<string, [number, number, number]> {
  const bytes = typeof input === 'string' ? decodeBase64(input, 4096) : input;
  const out: Record<string, [number, number, number]> = {};
  if (!(bytes instanceof Uint8Array) || bytes.length < 3) return out;
  const count = Math.min(MATERIAL_COLORS_COUNT, Math.floor(bytes.length / 3));
  for (let smoothId = 2; smoothId < count; smoothId++) {
    const off = smoothId * 3;
    out[RBXL_TERRAIN_MATERIAL_NAMES[smoothId]] = [
      bytes[off] / 255,
      bytes[off + 1] / 255,
      bytes[off + 2] / 255,
    ];
  }
  return out;
}

/**
 * Encodes Terrain material color overrides (keyed by engine material ID or Enum.Material name)
 * into a 69-byte Roblox Terrain.MaterialColors BinaryString payload.
 */
export function encodeMaterialColors(
  colors?: Record<number | string, [number, number, number]> | null,
): Uint8Array {
  const out = new Uint8Array(MATERIAL_COLORS_BYTE_LEN);
  out.set(DEFAULT_MATERIAL_COLORS_BYTES.subarray(0, MATERIAL_COLORS_BYTE_LEN));
  // Air (0) and Water (1) slots are always [0, 0, 0] in Studio.
  out[0] = 0; out[1] = 0; out[2] = 0;
  out[3] = 0; out[4] = 0; out[5] = 0;
  if (!colors) return out;

  for (const [rawKey, rgb] of Object.entries(colors)) {
    if (!Array.isArray(rgb) || rgb.length < 3) continue;
    let smoothId = -1;
    const numKey = Number(rawKey);
    if (rawKey !== '' && Number.isInteger(numKey)) {
      if (numKey >= 0 && numKey < ENGINE_MAT_TO_SMOOTH.length && ENGINE_MAT_NAME_BY_ID.has(numKey)) {
        smoothId = ENGINE_MAT_TO_SMOOTH[numKey];
      } else if (ENUM_MATERIAL_TO_SMOOTH_GRID.has(numKey)) {
        smoothId = ENUM_MATERIAL_TO_SMOOTH_GRID.get(numKey) ?? -1;
      }
    } else {
      const lower = rawKey.trim().toLowerCase();
      for (let i = 2; i < RBXL_TERRAIN_MATERIAL_NAMES.length; i++) {
        if (RBXL_TERRAIN_MATERIAL_NAMES[i].toLowerCase() === lower) {
          smoothId = i;
          break;
        }
      }
    }
    if (smoothId < 2 || smoothId >= MATERIAL_COLORS_COUNT) continue;
    const off = smoothId * 3;
    out[off] = Math.round(clampUnit(rgb[0]) * 255);
    out[off + 1] = Math.round(clampUnit(rgb[1]) * 255);
    out[off + 2] = Math.round(clampUnit(rgb[2]) * 255);
  }
  return out;
}

/**
 * Normalizes a raw Terrain.MaterialColors byte array (including shorter legacy 48/57-byte buffers)
 * into a standard 69-byte Studio 0.751 MaterialColors payload with Air/Water zeroed.
 */
export function normalizeMaterialColorsBytes(input: Uint8Array | null | undefined): Uint8Array {
  const out = new Uint8Array(MATERIAL_COLORS_BYTE_LEN);
  out.set(DEFAULT_MATERIAL_COLORS_BYTES.subarray(0, MATERIAL_COLORS_BYTE_LEN));
  if (input instanceof Uint8Array && input.length > 0) {
    const copyLen = Math.min(MATERIAL_COLORS_BYTE_LEN, Math.floor(input.length / 3) * 3);
    out.set(input.subarray(0, copyLen), 0);
  }
  out[0] = 0; out[1] = 0; out[2] = 0;
  out[3] = 0; out[4] = 0; out[5] = 0;
  return out;
}

/**
 * Reads a single terrain material's normalized [r, g, b] color directly from a MaterialColors
 * byte buffer (matching Terrain:GetMaterialColor). Accepts Enum.Material ID, SmoothGrid ID, or name.
 */
export function getMaterialColorFromBytes(
  bytes: Uint8Array | null | undefined,
  material: number | string,
): [number, number, number] {
  const smoothId = resolveSmoothMaterialArg(material);
  if (smoothId < 2 || smoothId >= MATERIAL_COLORS_COUNT) {
    return [0, 0, 0];
  }
  const off = smoothId * 3;
  const src = bytes instanceof Uint8Array && off + 3 <= bytes.length
    ? bytes
    : DEFAULT_MATERIAL_COLORS_BYTES;
  return [src[off] / 255, src[off + 1] / 255, src[off + 2] / 255];
}

/**
 * Writes a single terrain material's normalized [r, g, b] color into a MaterialColors byte buffer
 * (matching Terrain:SetMaterialColor). Returns true if the material slot was updated.
 */
export function setMaterialColorInBytes(
  bytes: Uint8Array,
  material: number | string,
  rgb: readonly [number, number, number],
): boolean {
  if (!(bytes instanceof Uint8Array) || !Array.isArray(rgb) || rgb.length < 3) return false;
  const smoothId = resolveSmoothMaterialArg(material);
  if (smoothId < 2 || smoothId >= MATERIAL_COLORS_COUNT) return false;
  const off = smoothId * 3;
  if (off + 3 > bytes.length) return false;
  bytes[off] = Math.round(clampUnit(rgb[0]) * 255);
  bytes[off + 1] = Math.round(clampUnit(rgb[1]) * 255);
  bytes[off + 2] = Math.round(clampUnit(rgb[2]) * 255);
  return true;
}

export function encodeMaterialColorsBase64(
  colors?: Record<number | string, [number, number, number]> | null,
): string {
  return encodeBase64(encodeMaterialColors(colors));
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

function readI32BE4(a: number, b: number, c: number, d: number): number {
  return (a << 24) | (b << 16) | (c << 8) | d;
}

// Roblox binary float32 format: IEEE-754 bits rotated left by 1 (sign bit moved to LSB).
const F32_SCRATCH_U32 = new Uint32Array(1);
const F32_SCRATCH_F32 = new Float32Array(F32_SCRATCH_U32.buffer);

function readRbxlFloat32BE4(a: number, b: number, c: number, d: number): number {
  const rot = (((a << 24) | (b << 16) | (c << 8) | d) >>> 0);
  // Rotate right by 1 to restore standard IEEE-754 float32 bit layout.
  F32_SCRATCH_U32[0] = ((rot >>> 1) | ((rot & 1) << 31)) >>> 0;
  return F32_SCRATCH_F32[0];
}

function writeRbxlFloat32BE(out: Uint8Array, off: number, value: number): void {
  F32_SCRATCH_F32[0] = Number.isFinite(value) ? value : 0;
  const bits = F32_SCRATCH_U32[0];
  // Rotate left by 1 bit (Roblox binary float32 format: sign bit in LSB).
  const rot = ((bits << 1) | (bits >>> 31)) >>> 0;
  out[off] = (rot >>> 24) & 0xff;
  out[off + 1] = (rot >>> 16) & 0xff;
  out[off + 2] = (rot >>> 8) & 0xff;
  out[off + 3] = rot & 0xff;
}

function writeU32LE(out: Uint8Array, off: number, val: number): void {
  const u = val >>> 0;
  out[off] = u & 0xff;
  out[off + 1] = (u >>> 8) & 0xff;
  out[off + 2] = (u >>> 16) & 0xff;
  out[off + 3] = (u >>> 24) & 0xff;
}

function writeRbxlInt32BE(out: Uint8Array, off: number, val: number): void {
  // ZigZag transform used by Roblox binary RBXL integer arrays (referents, etc.).
  const s = val | 0;
  const zz = ((s << 1) ^ (s >> 31)) >>> 0;
  out[off] = (zz >>> 24) & 0xff;
  out[off + 1] = (zz >>> 16) & 0xff;
  out[off + 2] = (zz >>> 8) & 0xff;
  out[off + 3] = zz & 0xff;
}

function matchesMagic(bytes: Uint8Array): boolean {
  if (!(bytes instanceof Uint8Array) || bytes.length < 32) return false;
  for (let i = 0; i < RBXL_MAGIC.length; i++) {
    if (bytes[i] !== RBXL_MAGIC[i]) return false;
  }
  return true;
}

/**
 * Returns true if `bytes` begins with the 14-byte Roblox binary <roblox!> header and is >= 32 bytes.
 */
export function isBinaryRbxl(bytes: Uint8Array): boolean {
  return matchesMagic(bytes);
}

function asciiEquals(buf: Uint8Array, off: number, len: number, target: string): boolean {
  if (len !== target.length || off < 0 || off + len > buf.length) return false;
  for (let i = 0; i < len; i++) {
    if (buf[off + i] !== target.charCodeAt(i)) return false;
  }
  return true;
}

export function lz4BlockDecompress(src: Uint8Array, uncompressedLength: number): Uint8Array | null {
  if (
    !(src instanceof Uint8Array) ||
    !Number.isInteger(uncompressedLength) ||
    uncompressedLength < 0 ||
    uncompressedLength > MAX_UNCOMPRESSED_LENGTH
  ) {
    return null;
  }
  if (uncompressedLength === 0) {
    return src.length === 0 ? new Uint8Array(0) : null;
  }
  const out = new Uint8Array(uncompressedLength);
  let si = 0;
  let di = 0;
  const sLen = src.length;
  while (si < sLen && di < uncompressedLength) {
    const token = src[si++];
    let litLen = token >>> 4;
    if (litLen === 15) {
      let b = 255;
      while (b === 255) {
        if (si >= sLen) return null;
        b = src[si++];
        litLen += b;
        if (litLen > uncompressedLength - di) return null;
      }
    }
    if (si + litLen > sLen || di + litLen > uncompressedLength) {
      return null;
    }
    out.set(src.subarray(si, si + litLen), di);
    si += litLen;
    di += litLen;
    if (di >= uncompressedLength) {
      return si === sLen ? out : null;
    }
    if (si >= sLen) return null;

    if (si + 2 > sLen) return null;
    const dist = src[si] | (src[si + 1] << 8);
    si += 2;
    if (dist === 0 || dist > di) return null;

    let matchLen = (token & 0x0f) + 4;
    if ((token & 0x0f) === 15) {
      let b = 255;
      while (b === 255) {
        if (si >= sLen) return null;
        b = src[si++];
        matchLen += b;
        if (di + matchLen > uncompressedLength) return null;
      }
    }
    if (di + matchLen > uncompressedLength) {
      return null;
    }
    let copyPos = di - dist;
    for (let k = 0; k < matchLen; k++) {
      out[di++] = out[copyPos++];
    }
  }
  return di === uncompressedLength && si === sLen ? out : null;
}

const LZ4_HASH_LOG = 12;
const LZ4_HASH_SIZE = 1 << LZ4_HASH_LOG;
const LZ4_MIN_MATCH = 4;
const LZ4_MAX_DIST = 65535;
const LZ4_MFLIMIT = 12;
const LZ4_LAST_LITERALS = 5;

function writeLz4ExtLenBuf(out: Uint8Array, op: number, extra: number): number {
  let rem = extra;
  let p = op;
  while (rem >= 255) {
    out[p++] = 255;
    rem -= 255;
  }
  out[p++] = rem;
  return p;
}

/**
 * Pure LZ4 block compressor compatible with Roblox binary RBXL chunk compression
 * and lz4BlockDecompress(). Writes directly into a pre-allocated Uint8Array.
 */
export function lz4BlockCompress(src: Uint8Array): Uint8Array {
  if (!(src instanceof Uint8Array) || src.length === 0) return new Uint8Array(0);
  const sLen = src.length;
  // Worst-case LZ4 block size: all literals (1 token + extLen bytes + sLen bytes).
  const maxOut = sLen + Math.floor(sLen / 255) + 16;
  const out = new Uint8Array(maxOut);
  let op = 0;

  if (sLen < LZ4_MFLIMIT) {
    const litLen = sLen;
    out[op++] = (litLen < 15 ? litLen : 15) << 4;
    if (litLen >= 15) op = writeLz4ExtLenBuf(out, op, litLen - 15);
    out.set(src, op);
    op += sLen;
    return out.slice(0, op);
  }

  const hashTable = new Int32Array(LZ4_HASH_SIZE).fill(-1);
  const mfLimit = sLen - LZ4_MFLIMIT;
  const matchLimit = sLen - LZ4_LAST_LITERALS;
  let ip = 0;
  let anchor = 0;

  while (ip <= mfLimit) {
    const seq =
      (src[ip] |
        (src[ip + 1] << 8) |
        (src[ip + 2] << 16) |
        (src[ip + 3] << 24)) >>>
      0;
    const h = (Math.imul(seq, 2654435761) >>> (32 - LZ4_HASH_LOG)) & (LZ4_HASH_SIZE - 1);
    const ref = hashTable[h];
    hashTable[h] = ip;

    if (
      ref >= 0 &&
      ip - ref <= LZ4_MAX_DIST &&
      src[ref] === src[ip] &&
      src[ref + 1] === src[ip + 1] &&
      src[ref + 2] === src[ip + 2] &&
      src[ref + 3] === src[ip + 3]
    ) {
      let matchLen = LZ4_MIN_MATCH;
      while (ip + matchLen < matchLimit && src[ref + matchLen] === src[ip + matchLen]) {
        matchLen++;
      }

      const litLen = ip - anchor;
      const mToken = matchLen - LZ4_MIN_MATCH;
      out[op++] = ((litLen < 15 ? litLen : 15) << 4) | (mToken < 15 ? mToken : 15);
      if (litLen >= 15) op = writeLz4ExtLenBuf(out, op, litLen - 15);
      if (litLen > 0) {
        out.set(src.subarray(anchor, ip), op);
        op += litLen;
      }

      const dist = ip - ref;
      out[op++] = dist & 0xff;
      out[op++] = (dist >>> 8) & 0xff;
      if (mToken >= 15) op = writeLz4ExtLenBuf(out, op, mToken - 15);

      ip += matchLen;
      anchor = ip;
      if (ip <= mfLimit && ip >= 2) {
        const p2 = ip - 2;
        const seq2 =
          (src[p2] |
            (src[p2 + 1] << 8) |
            (src[p2 + 2] << 16) |
            (src[p2 + 3] << 24)) >>>
          0;
        const h2 = (Math.imul(seq2, 2654435761) >>> (32 - LZ4_HASH_LOG)) & (LZ4_HASH_SIZE - 1);
        hashTable[h2] = p2;
      }
    } else {
      ip++;
    }
  }

  // Emit trailing literals.
  const lastLit = sLen - anchor;
  out[op++] = (lastLit < 15 ? lastLit : 15) << 4;
  if (lastLit >= 15) op = writeLz4ExtLenBuf(out, op, lastLit - 15);
  if (lastLit > 0) {
    out.set(src.subarray(anchor, sLen), op);
    op += lastLit;
  }

  return out.slice(0, op);
}

function decompressChunk(
  bytes: Uint8Array,
  payloadStart: number,
  compLen: number,
  uncompLen: number,
  zstdDecompress?: (src: Uint8Array, uncompressedLength: number) => Uint8Array | null,
): Uint8Array | null {
  if (uncompLen > MAX_UNCOMPRESSED_LENGTH) return null;
  if (compLen === 0) {
    if (payloadStart + uncompLen > bytes.length) return null;
    return bytes.subarray(payloadStart, payloadStart + uncompLen);
  }
  if (payloadStart + compLen > bytes.length) return null;
  const src = bytes.subarray(payloadStart, payloadStart + compLen);
  if (src.length >= 4 && readU32LE(src, 0) === ZSTD_MAGIC) {
    if (!zstdDecompress) return null;
    const out = zstdDecompress(src, uncompLen);
    return out instanceof Uint8Array && out.length === uncompLen ? out : null;
  }
  return lz4BlockDecompress(src, uncompLen);
}

/**
 * Extracts Terrain.SmoothGrid, MaterialColors, and water/decoration properties
 * from a binary <roblox!> RBXL file in a single chunk pass.
 */
export function extractTerrainDataFromRbxl(
  bytes: Uint8Array,
  options?: LoadTerrainFromRbxlOptions,
): ExtractedTerrainRbxlData {
  const result: ExtractedTerrainRbxlData = {
    smoothGrid: null,
    materialColors: null,
  };
  if (!matchesMagic(bytes)) return result;
  const zstdDecompress = options?.zstdDecompress;
  let off = 32;
  let terrainClassId = -1;
  let terrainRegionClassId = -1;
  let terrainInstanceCount = 1;
  let terrainRegionInstanceCount = 1;
  let fallbackSmoothGrid: Uint8Array | null = null;
  const sharedStrings: Uint8Array[] = [];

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

    // SSTR (SharedStrings table: u32 version, u32 count, [16-byte md5 + u32 len + bytes]*)
    if (c0 === 0x53 && c1 === 0x53 && c2 === 0x54 && c3 === 0x52) {
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, zstdDecompress);
      if (!raw || raw.length < 8) continue;
      const sCount = readU32LE(raw, 4);
      let sOff = 8;
      const maxEntries = Math.min(sCount, 65536);
      for (let i = 0; i < maxEntries && sOff + 20 <= raw.length; i++) {
        sOff += 16; // skip 16-byte MD5 digest
        const sLen = readU32LE(raw, sOff);
        sOff += 4;
        if (sOff + sLen > raw.length) break;
        sharedStrings.push(raw.subarray(sOff, sOff + sLen));
        sOff += sLen;
      }
      continue;
    }

    // INST
    if (c0 === 0x49 && c1 === 0x4e && c2 === 0x53 && c3 === 0x54) {
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, zstdDecompress);
      if (!raw || raw.length < 8) continue;
      const cid = readU32LE(raw, 0);
      const nameLen = readU32LE(raw, 4);
      if (asciiEquals(raw, 8, nameLen, 'Terrain')) {
        terrainClassId = cid;
        const countOff = 8 + nameLen + 1; // +1 for isService byte
        if (countOff + 4 <= raw.length) {
          const cnt = readU32LE(raw, countOff);
          if (cnt > 0 && cnt < 1024) terrainInstanceCount = cnt;
        }
      } else if (asciiEquals(raw, 8, nameLen, 'TerrainRegion')) {
        terrainRegionClassId = cid;
        const countOff = 8 + nameLen + 1;
        if (countOff + 4 <= raw.length) {
          const cnt = readU32LE(raw, countOff);
          if (cnt > 0 && cnt < 1024) terrainRegionInstanceCount = cnt;
        }
      }
      continue;
    }

    // PROP
    if (c0 === 0x50 && c1 === 0x52 && c2 === 0x4f && c3 === 0x50) {
      if (uncompLen < 13) continue;
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, zstdDecompress);
      if (!raw || raw.length < 13) continue;
      const cid = readU32LE(raw, 0);
      const isTerrain = terrainClassId >= 0 && cid === terrainClassId;
      const isTerrainRegion = !isTerrain && terrainRegionClassId >= 0 && cid === terrainRegionClassId;
      if (!isTerrain && !isTerrainRegion) continue;
      const nameLen = readU32LE(raw, 4);
      if (8 + nameLen >= raw.length) continue;
      const typeByte = raw[8 + nameLen];
      const valOff = 9 + nameLen;
      const n = isTerrain ? terrainInstanceCount : terrainRegionInstanceCount;

      if (asciiEquals(raw, 8, nameLen, 'SmoothGrid')) {
        let sgFound: Uint8Array | null = null;
        if (typeByte === 0x01) {
          let curOff = valOff;
          for (let inst = 0; inst < n && curOff + 4 <= raw.length; inst++) {
            const strLen = readU32LE(raw, curOff);
            const dataOff = curOff + 4;
            if (dataOff + strLen > raw.length) break;
            if (strLen > 2 || sgFound === null) {
              sgFound = raw.subarray(dataOff, dataOff + strLen);
              if (strLen > 2) break;
            }
            curOff = dataOff + strLen;
          }
        } else if (typeByte === 0x1c && valOff + n * 4 <= raw.length) {
          for (let inst = 0; inst < n; inst++) {
            const sIdx =
              readI32BE4(
                raw[valOff + inst],
                raw[valOff + n + inst],
                raw[valOff + n * 2 + inst],
                raw[valOff + n * 3 + inst],
              ) >>> 0;
            if (sIdx < sharedStrings.length) {
              const cand = sharedStrings[sIdx];
              if (cand.length > 2 || sgFound === null) {
                sgFound = cand;
                if (cand.length > 2) break;
              }
            }
          }
        }
        if (sgFound) {
          if (isTerrain) result.smoothGrid = sgFound;
          else if (!fallbackSmoothGrid) fallbackSmoothGrid = sgFound;
        }
        continue;
      }

      if (!isTerrain) continue;

      if (asciiEquals(raw, 8, nameLen, 'MaterialColors')) {
        if (typeByte === 0x01) {
          let curOff = valOff;
          for (let inst = 0; inst < n && curOff + 4 <= raw.length; inst++) {
            const strLen = readU32LE(raw, curOff);
            const dataOff = curOff + 4;
            if (dataOff + strLen > raw.length) break;
            if (strLen >= 3) {
              result.materialColors = raw.subarray(dataOff, dataOff + strLen);
              break;
            }
            curOff = dataOff + strLen;
          }
        } else if (typeByte === 0x1c && valOff + n * 4 <= raw.length) {
          for (let inst = 0; inst < n; inst++) {
            const sIdx =
              readI32BE4(
                raw[valOff + inst],
                raw[valOff + n + inst],
                raw[valOff + n * 2 + inst],
                raw[valOff + n * 3 + inst],
              ) >>> 0;
            if (sIdx < sharedStrings.length && sharedStrings[sIdx].length >= 3) {
              result.materialColors = sharedStrings[sIdx];
              break;
            }
          }
        }
        continue;
      }

      if (typeByte === 0x02 && valOff < raw.length) {
        // Bool
        if (asciiEquals(raw, 8, nameLen, 'Decoration')) {
          result.decoration = raw[valOff] !== 0;
        } else if (asciiEquals(raw, 8, nameLen, 'ShorelinesUpgraded')) {
          result.shorelinesUpgraded = raw[valOff] !== 0;
        }
      } else if (typeByte === 0x04 && valOff + n * 4 <= raw.length) {
        // Float32 (byte-interleaved across instances)
        const fVal = readRbxlFloat32BE4(
          raw[valOff],
          raw[valOff + n],
          raw[valOff + n * 2],
          raw[valOff + n * 3],
        );
        if (Number.isFinite(fVal)) {
          if (asciiEquals(raw, 8, nameLen, 'WaterTransparency')) result.waterTransparency = fVal;
          else if (asciiEquals(raw, 8, nameLen, 'WaterReflectance')) result.waterReflectance = fVal;
          else if (asciiEquals(raw, 8, nameLen, 'WaterWaveSize')) result.waterWaveSize = fVal;
          else if (asciiEquals(raw, 8, nameLen, 'WaterWaveSpeed')) result.waterWaveSpeed = fVal;
          else if (asciiEquals(raw, 8, nameLen, 'GrassLength')) result.grassLength = fVal;
        }
      } else if (typeByte === 0x0c && valOff + n * 12 <= raw.length) {
        // Color3 (3 x float32 byte-interleaved across instances)
        if (asciiEquals(raw, 8, nameLen, 'WaterColor')) {
          const r = readRbxlFloat32BE4(raw[valOff], raw[valOff + n], raw[valOff + n * 2], raw[valOff + n * 3]);
          const gOff = valOff + n * 4;
          const g = readRbxlFloat32BE4(raw[gOff], raw[gOff + n], raw[gOff + n * 2], raw[gOff + n * 3]);
          const bOff = valOff + n * 8;
          const b = readRbxlFloat32BE4(raw[bOff], raw[bOff + n], raw[bOff + n * 2], raw[bOff + n * 3]);
          if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
            result.waterColor = [clampUnit(r), clampUnit(g), clampUnit(b)];
          }
        }
      } else if (typeByte === 0x1a && valOff + n * 3 <= raw.length) {
        // Color3uint8 (R[n], G[n], B[n])
        if (asciiEquals(raw, 8, nameLen, 'WaterColor')) {
          result.waterColor = [
            raw[valOff] / 255,
            raw[valOff + n] / 255,
            raw[valOff + n * 2] / 255,
          ];
        }
      }
    }
  }
  if (!result.smoothGrid && fallbackSmoothGrid) {
    result.smoothGrid = fallbackSmoothGrid;
  }
  return result;
}

/**
 * Extracts the raw Terrain.SmoothGrid byte blob from a binary <roblox!> RBXL file.
 */
export function extractSmoothGridFromRbxl(
  bytes: Uint8Array,
  options?: LoadTerrainFromRbxlOptions,
): Uint8Array | null {
  return extractTerrainDataFromRbxl(bytes, options).smoothGrid;
}

export const VOXEL_RESOLUTION = 4;
export const SMOOTH_GRID_CHUNK_DIM = 32;
export const SMOOTH_GRID_CHUNK_VOLUME =
  SMOOTH_GRID_CHUNK_DIM * SMOOTH_GRID_CHUNK_DIM * SMOOTH_GRID_CHUNK_DIM; // 32768

const VOXEL_SIZE = VOXEL_RESOLUTION;
const CHUNK_DIM = SMOOTH_GRID_CHUNK_DIM;
const CHUNK_VOLUME = SMOOTH_GRID_CHUNK_VOLUME;
const CHUNK_LAYER = CHUNK_DIM * CHUNK_DIM; // 1024
const MAX_DECODED_CHUNKS_FULL = 4096;

export interface SmoothGridChunk {
  cx: number;
  cy: number;
  cz: number;
  /** 32768 SmoothGrid material IDs (0..22), indexed by (ly << 10) | (lz << 5) | lx */
  materials: Uint8Array;
  /** 32768 occupancy bytes (0..255; 255 = full voxel, 0 = empty), same indexing */
  occupancies: Uint8Array;
}

export interface DecodedSmoothGrid {
  version: number;
  chunks: SmoothGridChunk[];
  voxelCount: number;
  bounds?: TerrainRbxlBounds;
  truncated: boolean;
}

export interface TerrainVoxelCell {
  vx: number;
  vy: number;
  vz: number;
  smoothMaterial: number;
  enumMaterial: number;
  materialName: string;
  occupancy: number;
}

export interface LoadSmoothGridOptions {
  maxChunks?: number;
  materialColors?: Uint8Array | string | Record<number, [number, number, number]> | null;
  waterColor?: [number, number, number];
  waterTransparency?: number;
  waterReflectance?: number;
  waterWaveSize?: number;
  waterWaveSpeed?: number;
  decoration?: boolean;
  grassLength?: number;
}

export interface EncodeTerrainSmoothGridOptions {
  minY?: number;
  maxChunks?: number;
  version?: 3 | 4 | 5 | 6;
}

function writeI32BE4(
  out: Uint8Array,
  off: number,
  dx: number,
  dy: number,
  dz: number,
): void {
  const x = dx | 0;
  const y = dy | 0;
  const z = dz | 0;
  out[off] = (x >>> 24) & 0xff;
  out[off + 1] = (y >>> 24) & 0xff;
  out[off + 2] = (z >>> 24) & 0xff;
  out[off + 3] = (x >>> 16) & 0xff;
  out[off + 4] = (y >>> 16) & 0xff;
  out[off + 5] = (z >>> 16) & 0xff;
  out[off + 6] = (x >>> 8) & 0xff;
  out[off + 7] = (y >>> 8) & 0xff;
  out[off + 8] = (z >>> 8) & 0xff;
  out[off + 9] = x & 0xff;
  out[off + 10] = y & 0xff;
  out[off + 11] = z & 0xff;
}

/**
 * Decodes a Roblox Terrain.SmoothGrid v4/v5 payload (raw bytes or .rbxlx Base64 string)
 * into explicit 32x32x32 voxel chunks with per-voxel material (0..22) and occupancy (0..255).
 */
export function decodeSmoothGrid(
  input: Uint8Array | string | null | undefined,
  options?: { maxChunks?: number },
): DecodedSmoothGrid | null {
  const sg = typeof input === 'string' ? decodeBase64(input) : input;
  if (!(sg instanceof Uint8Array) || sg.length < 2 || sg[0] !== 0x01 || sg[1] < 0x03 || sg[1] > 0x06) {
    return null;
  }

  const version = sg[1];
  const rawMax = options?.maxChunks ?? 2048;
  const maxChunks = Number.isInteger(rawMax) && rawMax > 0
    ? Math.min(rawMax, MAX_DECODED_CHUNKS_FULL)
    : 2048;

  const chunks: SmoothGridChunk[] = [];
  let off = 2;
  let cx = 0;
  let cy = 0;
  let cz = 0;
  let voxelCount = 0;
  let truncated = false;

  let minVx = Infinity;
  let maxVx = -Infinity;
  let minVy = Infinity;
  let maxVy = -Infinity;
  let minVz = Infinity;
  let maxVz = -Infinity;

  while (off + 12 <= sg.length) {
    if (chunks.length >= maxChunks) {
      truncated = true;
      break;
    }
    const dx = readI32BE4(sg[off], sg[off + 3], sg[off + 6], sg[off + 9]);
    const dy = readI32BE4(sg[off + 1], sg[off + 4], sg[off + 7], sg[off + 10]);
    const dz = readI32BE4(sg[off + 2], sg[off + 5], sg[off + 8], sg[off + 11]);
    off += 12;
    cx = (cx + dx) | 0;
    cy = (cy + dy) | 0;
    cz = (cz + dz) | 0;

    const materials = new Uint8Array(CHUNK_VOLUME);
    const occupancies = new Uint8Array(CHUNK_VOLUME);
    const baseVx = cx * CHUNK_DIM;
    const baseVy = cy * CHUNK_DIM;
    const baseVz = cz * CHUNK_DIM;

    let idx = 0;
    let chunkVoxels = 0;
    let chunkTruncated = false;
    let cMinVx = Infinity;
    let cMaxVx = -Infinity;
    let cMinVy = Infinity;
    let cMaxVy = -Infinity;
    let cMinVz = Infinity;
    let cMaxVz = -Infinity;
    while (idx < CHUNK_VOLUME && off < sg.length) {
      const b = sg[off++];
      const mat = b & 0x3f;
      let occ = mat === 0 ? 0 : 255;
      if (b & 0x40) {
        if (off >= sg.length) {
          chunkTruncated = true;
          break;
        }
        const rawOcc = sg[off++];
        occ = mat === 0 ? 0 : rawOcc;
      }
      let run = 1;
      if (b & 0x80) {
        if (off >= sg.length) {
          chunkTruncated = true;
          break;
        }
        const r = sg[off++];
        if (version >= 5 && (b & 0x40) !== 0 && r === 0) {
          if (off >= sg.length) {
            chunkTruncated = true;
            break;
          }
          off++;
          run = 1;
        } else {
          run = r + 1;
        }
      }

      const endIdx = Math.min(CHUNK_VOLUME, idx + run);
      if (mat !== 0 && occ > 0) {
        const clampedMat = mat < MATERIAL_COLORS_COUNT ? mat : 2;
        materials.fill(clampedMat, idx, endIdx);
        occupancies.fill(occ, idx, endIdx);
        chunkVoxels += endIdx - idx;

        let cur = idx;
        while (cur < endIdx) {
          const ly = cur >>> 10;
          const rem = cur & (CHUNK_LAYER - 1);
          const lz = rem >>> 5;
          const lx = rem & (CHUNK_DIM - 1);
          const step = Math.min(CHUNK_DIM - lx, endIdx - cur);
          const vx0 = baseVx + lx;
          const vx1 = vx0 + step - 1;
          const vy = baseVy + ly;
          const vz = baseVz + lz;
          if (vx0 < cMinVx) cMinVx = vx0;
          if (vx1 > cMaxVx) cMaxVx = vx1;
          if (vy < cMinVy) cMinVy = vy;
          if (vy > cMaxVy) cMaxVy = vy;
          if (vz < cMinVz) cMinVz = vz;
          if (vz > cMaxVz) cMaxVz = vz;
          cur += step;
        }
      }
      idx += run;
    }

    if (chunkTruncated || idx !== CHUNK_VOLUME) {
      truncated = true;
      break;
    }
    if (chunkVoxels > 0) {
      if (cMinVx < minVx) minVx = cMinVx;
      if (cMaxVx > maxVx) maxVx = cMaxVx;
      if (cMinVy < minVy) minVy = cMinVy;
      if (cMaxVy > maxVy) maxVy = cMaxVy;
      if (cMinVz < minVz) minVz = cMinVz;
      if (cMaxVz > maxVz) maxVz = cMaxVz;
    }
    voxelCount += chunkVoxels;
    chunks.push({ cx, cy, cz, materials, occupancies });
  }

  if (off < sg.length && !truncated) {
    // Trailing partial header bytes.
    truncated = true;
  }

  const bounds: TerrainRbxlBounds | undefined = Number.isFinite(minVx)
    ? {
        minX: minVx * VOXEL_SIZE,
        maxX: (maxVx + 1) * VOXEL_SIZE,
        minY: minVy * VOXEL_SIZE,
        maxY: (maxVy + 1) * VOXEL_SIZE,
        minZ: minVz * VOXEL_SIZE,
        maxZ: (maxVz + 1) * VOXEL_SIZE,
      }
    : undefined;

  return { version, chunks, voxelCount, bounds, truncated };
}

/**
 * Encodes 32x32x32 SmoothGridChunk objects into a Roblox Terrain.SmoothGrid v4/v5 binary payload.
 */
export function encodeSmoothGrid(
  chunks: readonly SmoothGridChunk[],
  version: 3 | 4 | 5 | 6 = 5,
): Uint8Array {
  const verByte = version === 3 ? 0x03 : version === 4 ? 0x04 : version === 6 ? 0x06 : 0x05;
  if (!Array.isArray(chunks) || chunks.length === 0) {
    return new Uint8Array([0x01, verByte]);
  }

  // Deduplicate by (cx, cy, cz) (last-wins) and sort deterministically for compact delta headers.
  const deduped = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < chunks.length; i++) {
    const c = chunks[i];
    if (
      c &&
      c.materials instanceof Uint8Array &&
      c.occupancies instanceof Uint8Array &&
      c.materials.length === CHUNK_VOLUME &&
      c.occupancies.length === CHUNK_VOLUME
    ) {
      deduped.set(`${c.cx | 0},${c.cy | 0},${c.cz | 0}`, c);
    }
  }
  const validChunks = Array.from(deduped.values()).sort(
    (a, b) => (a.cx - b.cx) || (a.cy - b.cy) || (a.cz - b.cz),
  );

  const parts: Uint8Array[] = [new Uint8Array([0x01, verByte])];
  let totalLen = 2;
  let prevCx = 0;
  let prevCy = 0;
  let prevCz = 0;

  // Scratch buffer large enough for worst-case single chunk (12 + 32768 * 2 bytes).
  const scratch = new Uint8Array(12 + CHUNK_VOLUME * 2);

  for (let ci = 0; ci < validChunks.length; ci++) {
    const ch = validChunks[ci];
    const cx = ch.cx | 0;
    const cy = ch.cy | 0;
    const cz = ch.cz | 0;
    writeI32BE4(scratch, 0, (cx - prevCx) | 0, (cy - prevCy) | 0, (cz - prevCz) | 0);
    prevCx = cx;
    prevCy = cy;
    prevCz = cz;

    let pos = 12;
    let idx = 0;
    const mats = ch.materials;
    const occs = ch.occupancies;

    while (idx < CHUNK_VOLUME) {
      let mat = mats[idx] & 0x3f;
      let occ = occs[idx];
      if (mat === 0 || occ === 0) {
        mat = 0;
        occ = 0;
      } else if (mat >= MATERIAL_COLORS_COUNT) {
        mat = 2; // fallback Grass
      }

      let run = 1;
      const maxEnd = Math.min(CHUNK_VOLUME, idx + 256);
      while (idx + run < maxEnd) {
        let nMat = mats[idx + run] & 0x3f;
        let nOcc = occs[idx + run];
        if (nMat === 0 || nOcc === 0) {
          nMat = 0;
          nOcc = 0;
        } else if (nMat >= MATERIAL_COLORS_COUNT) {
          nMat = 2;
        }
        if (nMat !== mat || nOcc !== occ) break;
        run++;
      }

      let header = mat;
      const hasOcc = mat !== 0 && occ < 255;
      if (hasOcc) header |= 0x40;
      const hasRun = run > 1;
      if (hasRun) header |= 0x80;

      scratch[pos++] = header;
      if (hasOcc) scratch[pos++] = occ;
      if (hasRun) scratch[pos++] = run - 1; // always in 1..255, never collides with v5 r===0 escape
      idx += run;
    }

    const chunkBytes = scratch.slice(0, pos);
    parts.push(chunkBytes);
    totalLen += chunkBytes.length;
  }

  const out = new Uint8Array(totalLen);
  let writeOff = 0;
  for (let i = 0; i < parts.length; i++) {
    out.set(parts[i], writeOff);
    writeOff += parts[i].length;
  }
  return out;
}

export function encodeSmoothGridBase64(
  chunks: readonly SmoothGridChunk[],
  version: 3 | 4 | 5 | 6 = 5,
): string {
  return encodeBase64(encodeSmoothGrid(chunks, version));
}

export interface SmoothGridInspection {
  valid: boolean;
  version: number;
  byteLength: number;
  chunkCount: number;
  voxelCount: number;
  waterVoxelCount: number;
  bounds?: TerrainRbxlBounds;
  truncated: boolean;
}

/**
 * Zero-allocation structural inspector for Roblox SmoothGrid v3-v6 payloads (raw bytes or Base64).
 * Scans chunk headers and RLE runs without allocating 32768-byte chunk buffers.
 */
export function inspectSmoothGrid(
  input: Uint8Array | string | null | undefined,
  options?: { maxChunks?: number },
): SmoothGridInspection {
  const sg = typeof input === 'string' ? decodeBase64(input) : input;
  if (!(sg instanceof Uint8Array) || sg.length < 2 || sg[0] !== 0x01 || sg[1] < 0x03 || sg[1] > 0x06) {
    return {
      valid: false,
      version: sg instanceof Uint8Array && sg.length >= 2 ? sg[1] : 0,
      byteLength: sg instanceof Uint8Array ? sg.length : 0,
      chunkCount: 0,
      voxelCount: 0,
      waterVoxelCount: 0,
      truncated: false,
    };
  }

  const version = sg[1];
  const rawMax = options?.maxChunks ?? 65536;
  const maxChunks = Number.isInteger(rawMax) && rawMax > 0 ? Math.min(rawMax, 65536) : 65536;

  let off = 2;
  let cx = 0;
  let cy = 0;
  let cz = 0;
  let chunkCount = 0;
  let voxelCount = 0;
  let waterVoxelCount = 0;
  let truncated = false;

  let minVx = Infinity;
  let maxVx = -Infinity;
  let minVy = Infinity;
  let maxVy = -Infinity;
  let minVz = Infinity;
  let maxVz = -Infinity;

  while (off + 12 <= sg.length) {
    if (chunkCount >= maxChunks) {
      truncated = true;
      break;
    }
    const dx = readI32BE4(sg[off], sg[off + 3], sg[off + 6], sg[off + 9]);
    const dy = readI32BE4(sg[off + 1], sg[off + 4], sg[off + 7], sg[off + 10]);
    const dz = readI32BE4(sg[off + 2], sg[off + 5], sg[off + 8], sg[off + 11]);
    off += 12;
    cx = (cx + dx) | 0;
    cy = (cy + dy) | 0;
    cz = (cz + dz) | 0;

    const baseVx = cx * CHUNK_DIM;
    const baseVy = cy * CHUNK_DIM;
    const baseVz = cz * CHUNK_DIM;

    let idx = 0;
    let chunkVoxels = 0;
    let chunkWater = 0;
    let chunkTrunc = false;
    let cMinVx = Infinity;
    let cMaxVx = -Infinity;
    let cMinVy = Infinity;
    let cMaxVy = -Infinity;
    let cMinVz = Infinity;
    let cMaxVz = -Infinity;

    while (idx < CHUNK_VOLUME && off < sg.length) {
      const b = sg[off++];
      const mat = b & 0x3f;
      let occ = mat === 0 ? 0 : 255;
      if (b & 0x40) {
        if (off >= sg.length) { chunkTrunc = true; break; }
        const rawOcc = sg[off++];
        occ = mat === 0 ? 0 : rawOcc;
      }
      let run = 1;
      if (b & 0x80) {
        if (off >= sg.length) { chunkTrunc = true; break; }
        const r = sg[off++];
        if (version >= 5 && (b & 0x40) !== 0 && r === 0) {
          if (off >= sg.length) { chunkTrunc = true; break; }
          off++;
          run = 1;
        } else {
          run = r + 1;
        }
      }
      const endIdx = Math.min(CHUNK_VOLUME, idx + run);
      if (mat !== 0 && occ > 0) {
        const count = endIdx - idx;
        chunkVoxels += count;
        if (mat === 1) chunkWater += count;
        let cur = idx;
        while (cur < endIdx) {
          const ly = cur >>> 10;
          const rem = cur & (CHUNK_LAYER - 1);
          const lz = rem >>> 5;
          const lx = rem & (CHUNK_DIM - 1);
          const step = Math.min(CHUNK_DIM - lx, endIdx - cur);
          const vx0 = baseVx + lx;
          const vx1 = vx0 + step - 1;
          const vy = baseVy + ly;
          const vz = baseVz + lz;
          if (vx0 < cMinVx) cMinVx = vx0;
          if (vx1 > cMaxVx) cMaxVx = vx1;
          if (vy < cMinVy) cMinVy = vy;
          if (vy > cMaxVy) cMaxVy = vy;
          if (vz < cMinVz) cMinVz = vz;
          if (vz > cMaxVz) cMaxVz = vz;
          cur += step;
        }
      }
      idx += run;
    }

    if (chunkTrunc || idx !== CHUNK_VOLUME) {
      truncated = true;
      break;
    }
    if (chunkVoxels > 0) {
      if (cMinVx < minVx) minVx = cMinVx;
      if (cMaxVx > maxVx) maxVx = cMaxVx;
      if (cMinVy < minVy) minVy = cMinVy;
      if (cMaxVy > maxVy) maxVy = cMaxVy;
      if (cMinVz < minVz) minVz = cMinVz;
      if (cMaxVz > maxVz) maxVz = cMaxVz;
    }
    voxelCount += chunkVoxels;
    waterVoxelCount += chunkWater;
    chunkCount++;
  }

  if (off < sg.length && !truncated) {
    truncated = true;
  }

  const bounds: TerrainRbxlBounds | undefined = Number.isFinite(minVx)
    ? {
        minX: minVx * VOXEL_SIZE,
        maxX: (maxVx + 1) * VOXEL_SIZE,
        minY: minVy * VOXEL_SIZE,
        maxY: (maxVy + 1) * VOXEL_SIZE,
        minZ: minVz * VOXEL_SIZE,
        maxZ: (maxVz + 1) * VOXEL_SIZE,
      }
    : undefined;

  return {
    valid: true,
    version,
    byteLength: sg.length,
    chunkCount,
    voxelCount,
    waterVoxelCount,
    bounds,
    truncated,
  };
}

/**
 * Looks up a 4x4x4 voxel cell at integer voxel indices (vx, vy, vz) in a DecodedSmoothGrid.
 */
export function getCellVoxel(
  grid: DecodedSmoothGrid,
  vx: number,
  vy: number,
  vz: number,
): TerrainVoxelCell {
  const ivx = Math.trunc(Number.isFinite(vx) ? vx : 0);
  const ivy = Math.trunc(Number.isFinite(vy) ? vy : 0);
  const ivz = Math.trunc(Number.isFinite(vz) ? vz : 0);
  const cx = Math.floor(ivx / CHUNK_DIM);
  const cy = Math.floor(ivy / CHUNK_DIM);
  const cz = Math.floor(ivz / CHUNK_DIM);
  const lx = ivx - cx * CHUNK_DIM;
  const ly = ivy - cy * CHUNK_DIM;
  const lz = ivz - cz * CHUNK_DIM;
  const idx = (ly << 10) | (lz << 5) | lx;

  if (grid && Array.isArray(grid.chunks)) {
    for (let i = 0; i < grid.chunks.length; i++) {
      const ch = grid.chunks[i];
      if (ch.cx === cx && ch.cy === cy && ch.cz === cz) {
        const mat = ch.materials[idx];
        const occ = ch.occupancies[idx];
        const smoothMat = occ > 0 && mat < MATERIAL_COLORS_COUNT ? mat : 0;
        return {
          vx: ivx,
          vy: ivy,
          vz: ivz,
          smoothMaterial: smoothMat,
          enumMaterial: smoothGridMaterialToEnumId(smoothMat),
          materialName: RBXL_TERRAIN_MATERIAL_NAMES[smoothMat] ?? 'Air',
          occupancy: smoothMat === 0 ? 0 : occ / 255,
        };
      }
    }
  }

  return {
    vx: ivx,
    vy: ivy,
    vz: ivz,
    smoothMaterial: 0,
    enumMaterial: ROBLOX_ENUM_MATERIAL_BY_NAME.Air,
    materialName: 'Air',
    occupancy: 0,
  };
}

/**
 * Sets a single 4x4x4 voxel cell at integer voxel indices (vx, vy, vz) in a DecodedSmoothGrid.
 * Accepts Enum.Material ID, SmoothGrid ID, or material name, and occupancy in [0..1].
 */
export function setCellVoxel(
  grid: DecodedSmoothGrid,
  vx: number,
  vy: number,
  vz: number,
  material: number | string,
  occupancy = 1,
  maxChunks = MAX_DECODED_CHUNKS_FULL,
): boolean {
  if (!grid || !Array.isArray(grid.chunks) || !Number.isInteger(vx) || !Number.isInteger(vy) || !Number.isInteger(vz)) {
    return false;
  }
  const smoothMat = resolveSmoothMaterialArg(material);
  const occByte = smoothMat === 0 ? 0 : Math.round(clampUnit(occupancy) * 255);
  const chunkCap = Number.isInteger(maxChunks) && maxChunks > 0
    ? Math.min(maxChunks, MAX_DECODED_CHUNKS_FULL)
    : MAX_DECODED_CHUNKS_FULL;
  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }
  const ok = setGridVoxelWithIndex(grid, chunkIndex, vx, vy, vz, smoothMat, occByte, chunkCap);
  if (ok) {
    if (smoothMat !== 0 && occByte > 0) {
      const x0 = vx * VOXEL_SIZE;
      const y0 = vy * VOXEL_SIZE;
      const z0 = vz * VOXEL_SIZE;
      if (!grid.bounds) {
        grid.bounds = {
          minX: x0, maxX: x0 + VOXEL_SIZE,
          minY: y0, maxY: y0 + VOXEL_SIZE,
          minZ: z0, maxZ: z0 + VOXEL_SIZE,
        };
      } else {
        if (x0 < grid.bounds.minX) grid.bounds.minX = x0;
        if (x0 + VOXEL_SIZE > grid.bounds.maxX) grid.bounds.maxX = x0 + VOXEL_SIZE;
        if (y0 < grid.bounds.minY) grid.bounds.minY = y0;
        if (y0 + VOXEL_SIZE > grid.bounds.maxY) grid.bounds.maxY = y0 + VOXEL_SIZE;
        if (z0 < grid.bounds.minZ) grid.bounds.minZ = z0;
        if (z0 + VOXEL_SIZE > grid.bounds.maxZ) grid.bounds.maxZ = z0 + VOXEL_SIZE;
      }
    } else {
      grid.bounds = computeSmoothGridBounds(grid.chunks);
    }
  }
  return ok;
}

/**
 * Looks up a 4x4x4 voxel cell at world stud coordinates (wx, wy, wz) in a DecodedSmoothGrid.
 */
export function getVoxelAtWorld(
  grid: DecodedSmoothGrid,
  wx: number,
  wy: number,
  wz: number,
): TerrainVoxelCell {
  const vx = Math.floor(wx / VOXEL_SIZE);
  const vy = Math.floor(wy / VOXEL_SIZE);
  const vz = Math.floor(wz / VOXEL_SIZE);
  return getCellVoxel(grid, vx, vy, vz);
}

/**
 * Rasterizes a StudioTerrainEngine heightfield + materials + seaLevel into
 * Roblox Terrain.SmoothGrid v5 binary bytes (4x4x4 voxel cells).
 */
export function encodeTerrainToSmoothGrid(
  terrainEngine: StudioTerrainEngine,
  options?: EncodeTerrainSmoothGridOptions,
): Uint8Array {
  const version: 3 | 4 | 5 | 6 =
    options?.version === 3 ? 3 : options?.version === 4 ? 4 : options?.version === 6 ? 6 : 5;
  const snap = terrainEngine.snapshot();
  if (!snap.hasTerrain) {
    return new Uint8Array([0x01, version]);
  }

  const samples = terrainEngine.samplesPerSide;
  const rawCellSize = snap.cellSize ?? terrainEngine.cellSize;
  const cellSize = Number.isFinite(rawCellSize) && rawCellSize > 0 ? rawCellSize : VOXEL_SIZE;
  const originX = Number.isFinite(snap.originX) ? (snap.originX as number) : terrainEngine.originX;
  const originZ = Number.isFinite(snap.originZ) ? (snap.originZ as number) : terrainEngine.originZ;
  const heights = snap.heights;
  const materials = snap.materials;
  const mask = snap.mask;
  const seaLevel = snap.seaLevel;

  const rawMaxChunks = options?.maxChunks ?? 1024;
  const maxChunks = Number.isInteger(rawMaxChunks) && rawMaxChunks > 0
    ? Math.min(rawMaxChunks, MAX_DECODED_CHUNKS_FULL)
    : 1024;

  // Determine vertical floor so terrain has solid thickness without wasting chunks.
  let minH = Infinity;
  let hasAnySolid = false;
  for (let i = 0; i < heights.length; i++) {
    if (mask && !mask[i]) continue;
    const h = heights[i];
    if (Number.isFinite(h)) {
      hasAnySolid = true;
      if (h < minH) minH = h;
    }
  }
  const baseFloorY = Number.isFinite(options?.minY)
    ? (options!.minY as number)
    : hasAnySolid
      ? Math.floor((minH - 8) / VOXEL_SIZE) * VOXEL_SIZE
      : seaLevel !== null
        ? Math.floor((seaLevel - 8) / VOXEL_SIZE) * VOXEL_SIZE
        : -8;
  const minVy = Math.floor(baseFloorY / VOXEL_SIZE);

  const chunkMap = new Map<string, SmoothGridChunk>();
  const getOrCreateChunk = (cx: number, cy: number, cz: number): SmoothGridChunk | null => {
    const key = `${cx},${cy},${cz}`;
    let ch = chunkMap.get(key);
    if (!ch) {
      if (chunkMap.size >= maxChunks) return null;
      ch = {
        cx,
        cy,
        cz,
        materials: new Uint8Array(CHUNK_VOLUME),
        occupancies: new Uint8Array(CHUNK_VOLUME),
      };
      chunkMap.set(key, ch);
    }
    return ch;
  };

  const setVoxel = (vx: number, vy: number, vz: number, smoothMat: number, occ: number): void => {
    if (smoothMat === 0 || occ <= 0) return;
    const cx = Math.floor(vx / CHUNK_DIM);
    const cy = Math.floor(vy / CHUNK_DIM);
    const cz = Math.floor(vz / CHUNK_DIM);
    const ch = getOrCreateChunk(cx, cy, cz);
    if (!ch) return;
    const lx = vx - cx * CHUNK_DIM;
    const ly = vy - cy * CHUNK_DIM;
    const lz = vz - cz * CHUNK_DIM;
    const idx = (ly << 10) | (lz << 5) | lx;
    ch.materials[idx] = smoothMat;
    ch.occupancies[idx] = occ;
  };

  // Number of 4-stud voxels spanned by one heightfield sample.
  const voxelsPerSample = Math.max(1, Math.round(cellSize / VOXEL_SIZE));
  const seaV = seaLevel !== null && Number.isFinite(seaLevel) ? seaLevel / VOXEL_SIZE + 0.5 : null;
  const seaTopVy = seaV !== null ? Math.ceil(seaV) - 1 : -Infinity;
  const seaTopOcc = seaV !== null
    ? Math.max(1, Math.min(255, Math.round((seaV - seaTopVy) * 255)))
    : 0;

  for (let gz = 0; gz < samples; gz++) {
    const baseVz = Math.round((originZ + gz * cellSize) / VOXEL_SIZE);
    const rowBase = gz * samples;
    for (let gx = 0; gx < samples; gx++) {
      const sIdx = rowBase + gx;
      const isFilled = !mask || mask[sIdx] !== 0;
      const baseVx = Math.round((originX + gx * cellSize) / VOXEL_SIZE);

      let solidTopVy = minVy - 1;
      let solidTopOcc = 0;
      let smoothMat = 2;

      if (isFilled && Number.isFinite(heights[sIdx])) {
        const v = heights[sIdx] / VOXEL_SIZE + 0.5;
        solidTopVy = Math.ceil(v) - 1;
        solidTopOcc = Math.max(1, Math.min(255, Math.round((v - solidTopVy) * 255)));
        const engMat = materials[sIdx];
        smoothMat = engineIdToSmoothGridMaterial(engMat);
        if (smoothMat <= 1) smoothMat = 2;
      }

      for (let dz = 0; dz < voxelsPerSample; dz++) {
        const vz = baseVz + dz;
        for (let dx = 0; dx < voxelsPerSample; dx++) {
          const vx = baseVx + dx;
          if (solidTopOcc > 0 && solidTopVy >= minVy) {
            for (let vy = minVy; vy < solidTopVy; vy++) {
              setVoxel(vx, vy, vz, smoothMat, 255);
            }
            setVoxel(vx, solidTopVy, vz, smoothMat, solidTopOcc);
          }
          if (seaV !== null && seaTopVy >= minVy) {
            if (seaTopVy > solidTopVy) {
              const waterStartVy = Math.max(minVy, solidTopVy + 1);
              for (let vy = waterStartVy; vy < seaTopVy; vy++) {
                setVoxel(vx, vy, vz, 1, 255);
              }
              setVoxel(vx, seaTopVy, vz, 1, seaTopOcc);
            } else if (seaTopVy === solidTopVy && solidTopOcc < 128 && seaTopOcc > solidTopOcc) {
              // Shallow submerged voxel (>50% below sea level within the same 4-stud layer).
              setVoxel(vx, seaTopVy, vz, 1, seaTopOcc);
            }
          }
        }
      }
    }
  }

  return encodeSmoothGrid(Array.from(chunkMap.values()), version);
}

export function encodeTerrainToSmoothGridBase64(
  terrainEngine: StudioTerrainEngine,
  options?: EncodeTerrainSmoothGridOptions,
): string {
  return encodeBase64(encodeTerrainToSmoothGrid(terrainEngine, options));
}

interface SmoothGridChunkDesc {
  dataOff: number;
  baseVx: number;
  baseVy: number;
  baseVz: number;
}

/**
 * Decodes Roblox Terrain.SmoothGrid v4/v5 (raw bytes or .rbxlx Base64 string) and populates
 * a StudioTerrainEngine using an adaptive 97x97 masked grid centered on solid voxels.
 */
export function loadTerrainFromSmoothGrid(
  input: Uint8Array | string | null | undefined,
  terrainEngine: StudioTerrainEngine,
  options?: LoadSmoothGridOptions,
): TerrainRbxlResult {
  const sg = typeof input === 'string' ? decodeBase64(input) : input;
  const materialColors =
    options?.materialColors instanceof Uint8Array || typeof options?.materialColors === 'string'
      ? decodeMaterialColors(options.materialColors)
      : options?.materialColors ?? undefined;

  if (!sg || sg.length < 14 || sg[0] !== 0x01 || sg[1] < 0x03 || sg[1] > 0x06) {
    if (materialColors && Object.keys(materialColors).length > 0) {
      for (const [matIdStr, rgb] of Object.entries(materialColors)) {
        terrainEngine.setMaterialColor(Number(matIdStr), rgb);
      }
    }
    if (
      options?.waterColor !== undefined ||
      options?.waterTransparency !== undefined ||
      options?.waterReflectance !== undefined ||
      options?.waterWaveSize !== undefined ||
      options?.waterWaveSpeed !== undefined ||
      options?.decoration !== undefined ||
      options?.grassLength !== undefined
    ) {
      terrainEngine.setWaterProperties({
        waterColor: options.waterColor,
        waterTransparency: options.waterTransparency,
        waterReflectance: options.waterReflectance,
        waterWaveSize: options.waterWaveSize,
        waterWaveSpeed: options.waterWaveSpeed,
        decoration: options.decoration,
        grassLength: options.grassLength,
      });
    }
    return { regions: 0, voxels: 0, seaLevel: null, materialColors };
  }

  const sgSubVersion = sg[1];
  const samples = terrainEngine.samplesPerSide; // 97
  const gridCells = terrainEngine.gridSize; // 96
  const rawMaxChunks = options?.maxChunks ?? 2048;
  const maxChunks = Number.isInteger(rawMaxChunks) && rawMaxChunks > 0
    ? Math.min(rawMaxChunks, 65536)
    : 2048;

  // Pass 1: scan chunks to find exact voxel bounds and record solid chunk descriptors.
  const solidChunks: SmoothGridChunkDesc[] = [];
  let off = 2;
  let cx = 0;
  let cy = 0;
  let cz = 0;
  let regions = 0;
  let voxels = 0;

  let minSolidVx = Infinity;
  let maxSolidVx = -Infinity;
  let minSolidVz = Infinity;
  let maxSolidVz = -Infinity;

  let minAllVx = Infinity;
  let maxAllVx = -Infinity;
  let minAllVy = Infinity;
  let maxAllVy = -Infinity;
  let minAllVz = Infinity;
  let maxAllVz = -Infinity;

  let waterCount = 0;
  const waterHistogram = new Map<number, number>();

  while (off + 12 <= sg.length && regions < maxChunks) {
    // 12-byte SOA byte-interleaved signed int32 BE chunk coordinate deltas.
    const dx = readI32BE4(sg[off], sg[off + 3], sg[off + 6], sg[off + 9]);
    const dy = readI32BE4(sg[off + 1], sg[off + 4], sg[off + 7], sg[off + 10]);
    const dz = readI32BE4(sg[off + 2], sg[off + 5], sg[off + 8], sg[off + 11]);
    off += 12;
    cx = (cx + dx) | 0;
    cy = (cy + dy) | 0;
    cz = (cz + dz) | 0;

    const baseVx = cx * CHUNK_DIM;
    const baseVy = cy * CHUNK_DIM;
    const baseVz = cz * CHUNK_DIM;
    const dataOff = off;

    let idx = 0;
    let chunkHasSolid = false;
    let chunkVoxels = 0;
    let truncated = false;
    let cMinAllVx = Infinity;
    let cMaxAllVx = -Infinity;
    let cMinAllVy = Infinity;
    let cMaxAllVy = -Infinity;
    let cMinAllVz = Infinity;
    let cMaxAllVz = -Infinity;
    let cMinSolidVx = Infinity;
    let cMaxSolidVx = -Infinity;
    let cMinSolidVz = Infinity;
    let cMaxSolidVz = -Infinity;
    let chunkWaterCount = 0;
    let chunkWaterHist: Map<number, number> | null = null;
    while (idx < CHUNK_VOLUME && off < sg.length) {
      const b = sg[off++];
      const mat = b & 0x3f;
      let occ = 255;
      if (b & 0x40) {
        if (off >= sg.length) {
          truncated = true;
          break;
        }
        occ = sg[off++];
      }
      let run = 1;
      if (b & 0x80) {
        if (off >= sg.length) {
          truncated = true;
          break;
        }
        const r = sg[off++];
        // SmoothGrid v5: when both hasOcc (0x40) and hasRun (0x80) are set and r == 0,
        // one trailing solid/extra byte follows and the run length is 1 voxel.
        if (sgSubVersion >= 5 && (b & 0x40) !== 0 && r === 0) {
          if (off >= sg.length) {
            truncated = true;
            break;
          }
          off++;
          run = 1;
        } else {
          run = r + 1;
        }
      }

      const endIdx = Math.min(CHUNK_VOLUME, idx + run);
      if (mat !== 0 && occ > 0) {
        chunkHasSolid = true;
        chunkVoxels += endIdx - idx;
        const occFrac = occ / 255;
        let cur = idx;
        while (cur < endIdx) {
          const ly = cur >>> 10;
          const rem = cur & (CHUNK_LAYER - 1);
          const lz = rem >>> 5;
          const lx = rem & (CHUNK_DIM - 1);
          const step = Math.min(CHUNK_DIM - lx, endIdx - cur);
          const vx0 = baseVx + lx;
          const vx1 = vx0 + step - 1;
          const vy = baseVy + ly;
          const vz = baseVz + lz;

          if (vx0 < cMinAllVx) cMinAllVx = vx0;
          if (vx1 > cMaxAllVx) cMaxAllVx = vx1;
          if (vy < cMinAllVy) cMinAllVy = vy;
          if (vy > cMaxAllVy) cMaxAllVy = vy;
          if (vz < cMinAllVz) cMinAllVz = vz;
          if (vz > cMaxAllVz) cMaxAllVz = vz;

          if (mat === 1) {
            const topY = (vy + occFrac - 0.5) * VOXEL_SIZE;
            const bucket = Math.round(topY);
            if (!chunkWaterHist) chunkWaterHist = new Map<number, number>();
            chunkWaterHist.set(bucket, (chunkWaterHist.get(bucket) ?? 0) + step);
            chunkWaterCount += step;
          } else {
            if (vx0 < cMinSolidVx) cMinSolidVx = vx0;
            if (vx1 > cMaxSolidVx) cMaxSolidVx = vx1;
            if (vz < cMinSolidVz) cMinSolidVz = vz;
            if (vz > cMaxSolidVz) cMaxSolidVz = vz;
          }
          cur += step;
        }
      }
      idx += run;
    }

    if (truncated || idx !== CHUNK_VOLUME) break;
    voxels += chunkVoxels;
    if (chunkHasSolid) {
      if (cMinAllVx < minAllVx) minAllVx = cMinAllVx;
      if (cMaxAllVx > maxAllVx) maxAllVx = cMaxAllVx;
      if (cMinAllVy < minAllVy) minAllVy = cMinAllVy;
      if (cMaxAllVy > maxAllVy) maxAllVy = cMaxAllVy;
      if (cMinAllVz < minAllVz) minAllVz = cMinAllVz;
      if (cMaxAllVz > maxAllVz) maxAllVz = cMaxAllVz;
      if (cMinSolidVx < minSolidVx) minSolidVx = cMinSolidVx;
      if (cMaxSolidVx > maxSolidVx) maxSolidVx = cMaxSolidVx;
      if (cMinSolidVz < minSolidVz) minSolidVz = cMinSolidVz;
      if (cMaxSolidVz > maxSolidVz) maxSolidVz = cMaxSolidVz;
      if (chunkWaterHist) {
        waterCount += chunkWaterCount;
        for (const [bkt, cnt] of chunkWaterHist) {
          waterHistogram.set(bkt, (waterHistogram.get(bkt) ?? 0) + cnt);
        }
      }
      solidChunks.push({ dataOff, baseVx, baseVy, baseVz });
    }
    regions++;
  }

  if (regions === 0 || voxels === 0) {
    return { regions, voxels, seaLevel: null, materialColors };
  }

  const useSolidBounds = Number.isFinite(minSolidVx);
  const fitMinVx = useSolidBounds ? minSolidVx : minAllVx;
  const fitMaxVx = useSolidBounds ? maxSolidVx : maxAllVx;
  const fitMinVz = useSolidBounds ? minSolidVz : minAllVz;
  const fitMaxVz = useSolidBounds ? maxSolidVz : maxAllVz;

  const spanX = (fitMaxVx - fitMinVx) * VOXEL_SIZE;
  const spanZ = (fitMaxVz - fitMinVz) * VOXEL_SIZE;
  const maxSpan = Math.max(spanX, spanZ);
  const cellSize = Math.min(32, Math.max(4, Math.ceil(maxSpan / gridCells / 4) * 4));
  const worldSpan = gridCells * cellSize;
  const centerX = ((fitMinVx + fitMaxVx) * 0.5) * VOXEL_SIZE;
  const centerZ = ((fitMinVz + fitMaxVz) * 0.5) * VOXEL_SIZE;
  const originX = Math.round((centerX - worldSpan * 0.5) / cellSize) * cellSize;
  const originZ = Math.round((centerZ - worldSpan * 0.5) / cellSize) * cellSize;

  const totalSamples = samples * samples;
  const heights = new Float32Array(totalSamples);
  const materials = new Uint8Array(totalSamples);
  const filled = new Uint8Array(totalSamples);

  // Pass 2: project all solid non-water voxels into the adaptive masked 97x97 grid.
  if (useSolidBounds) {
    for (let c = 0; c < solidChunks.length; c++) {
      const ch = solidChunks[c];
      let pOff = ch.dataOff;
      let idx = 0;
      while (idx < CHUNK_VOLUME && pOff < sg.length) {
        const b = sg[pOff++];
        const mat = b & 0x3f;
        let occ = 255;
        if (b & 0x40) {
          if (pOff >= sg.length) break;
          occ = sg[pOff++];
        }
        let run = 1;
        if (b & 0x80) {
          if (pOff >= sg.length) break;
          const r = sg[pOff++];
          if (sgSubVersion >= 5 && (b & 0x40) !== 0 && r === 0) {
            if (pOff >= sg.length) break;
            pOff++;
            run = 1;
          } else {
            run = r + 1;
          }
        }

        if (mat > 1 && occ > 0) {
          const endIdx = Math.min(CHUNK_VOLUME, idx + run);
          const occFrac = occ / 255;
          const engMat = SMOOTH_MAT_TO_ENGINE[mat];
          let cur = idx;
          while (cur < endIdx) {
            const ly = cur >>> 10;
            const rem = cur & (CHUNK_LAYER - 1);
            const lz = rem >>> 5;
            const lx = rem & (CHUNK_DIM - 1);
            const step = Math.min(CHUNK_DIM - lx, endIdx - cur);
            const wz = (ch.baseVz + lz) * VOXEL_SIZE;
            const gz = Math.round((wz - originZ) / cellSize);
            if (gz >= 0 && gz < samples) {
              const vy = ch.baseVy + ly;
              const topY = (vy + occFrac - 0.5) * VOXEL_SIZE;
              const rowBase = gz * samples;
              const startVx = ch.baseVx + lx;
              for (let k = 0; k < step; k++) {
                const wx = (startVx + k) * VOXEL_SIZE;
                const gx = Math.round((wx - originX) / cellSize);
                if (gx >= 0 && gx < samples) {
                  const sIdx = rowBase + gx;
                  if (!filled[sIdx] || topY > heights[sIdx]) {
                    heights[sIdx] = topY;
                    materials[sIdx] = engMat;
                    filled[sIdx] = 1;
                  }
                }
              }
            }
            cur += step;
          }
        }
        idx += run;
      }
    }
  }

  let seaLevel: number | null = null;
  if (waterCount > 0 && waterHistogram.size > 0) {
    let bestY = -Infinity;
    let bestCount = -1;
    for (const [yBucket, cnt] of waterHistogram) {
      if (cnt > bestCount || (cnt === bestCount && yBucket > bestY)) {
        bestCount = cnt;
        bestY = yBucket;
      }
    }
    seaLevel = bestY;
  }
  terrainEngine.restore({
    heights,
    materials,
    seaLevel,
    hasTerrain: true,
    mask: filled,
    originX,
    originZ,
    cellSize,
    materialColors,
    waterColor: options?.waterColor,
    waterTransparency: options?.waterTransparency,
    waterReflectance: options?.waterReflectance,
    waterWaveSize: options?.waterWaveSize,
    waterWaveSpeed: options?.waterWaveSpeed,
    decoration: options?.decoration,
    grassLength: options?.grassLength,
  });

  const bounds: TerrainRbxlBounds | undefined = Number.isFinite(minAllVx)
    ? {
        minX: minAllVx * VOXEL_SIZE,
        maxX: (maxAllVx + 1) * VOXEL_SIZE,
        minY: minAllVy * VOXEL_SIZE,
        maxY: (maxAllVy + 1) * VOXEL_SIZE,
        minZ: minAllVz * VOXEL_SIZE,
        maxZ: (maxAllVz + 1) * VOXEL_SIZE,
      }
    : undefined;
  return { regions, voxels, bounds, seaLevel, materialColors };
}

/**
 * Decodes Roblox Terrain.SmoothGrid v4/v5 bytes from a binary <roblox!> RBXL file
 * and populates StudioTerrainEngine with heights, materials, MaterialColors, and water properties.
 */
export function loadTerrainFromRbxl(
  bytes: Uint8Array,
  terrainEngine: StudioTerrainEngine,
  options?: LoadTerrainFromRbxlOptions,
): TerrainRbxlResult {
  const extracted = extractTerrainDataFromRbxl(bytes, options);
  return loadTerrainFromSmoothGrid(extracted.smoothGrid, terrainEngine, {
    maxChunks: options?.maxChunks,
    materialColors: extracted.materialColors,
    waterColor: extracted.waterColor,
    waterTransparency: extracted.waterTransparency,
    waterReflectance: extracted.waterReflectance,
    waterWaveSize: extracted.waterWaveSize,
    waterWaveSpeed: extracted.waterWaveSpeed,
    decoration: extracted.decoration,
    grassLength: extracted.grassLength,
  });
}

export interface EncodeTerrainRbxlOptions extends EncodeTerrainSmoothGridOptions {
  /** Whether to LZ4-compress RBXL chunks when compression shrinks the payload (default: true). */
  compress?: boolean;
}

function encodeAsciiBytes(s: string): Uint8Array {
  const out = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) {
    out[i] = s.charCodeAt(i) & 0x7f;
  }
  return out;
}

function buildRbxlChunk(tag: string, rawPayload: Uint8Array, compress: boolean): Uint8Array {
  let payload = rawPayload;
  let compLen = 0;
  if (compress && rawPayload.length >= 16) {
    const compressed = lz4BlockCompress(rawPayload);
    if (compressed.length > 0 && compressed.length < rawPayload.length) {
      payload = compressed;
      compLen = compressed.length;
    }
  }
  const chunk = new Uint8Array(16 + payload.length);
  for (let i = 0; i < 4; i++) {
    chunk[i] = i < tag.length ? tag.charCodeAt(i) & 0xff : 0;
  }
  writeU32LE(chunk, 4, compLen);
  writeU32LE(chunk, 8, rawPayload.length);
  writeU32LE(chunk, 12, 0); // reserved
  chunk.set(payload, 16);
  return chunk;
}

function buildInstChunkPayload(
  classId: number,
  className: string,
  referent: number,
  isService: boolean,
): Uint8Array {
  const nameBytes = encodeAsciiBytes(className);
  const len = 4 + 4 + nameBytes.length + 1 + 4 + 4 + (isService ? 1 : 0);
  const buf = new Uint8Array(len);
  let off = 0;
  writeU32LE(buf, off, classId); off += 4;
  writeU32LE(buf, off, nameBytes.length); off += 4;
  buf.set(nameBytes, off); off += nameBytes.length;
  buf[off++] = isService ? 1 : 0;
  writeU32LE(buf, off, 1); off += 4; // instance count = 1
  writeRbxlInt32BE(buf, off, referent); off += 4;
  if (isService) buf[off++] = 1;
  return buf;
}

function buildPropHeader(classId: number, propName: string, typeByte: number, valLen: number): {
  buf: Uint8Array;
  valOff: number;
} {
  const nameBytes = encodeAsciiBytes(propName);
  const valOff = 4 + 4 + nameBytes.length + 1;
  const buf = new Uint8Array(valOff + valLen);
  writeU32LE(buf, 0, classId);
  writeU32LE(buf, 4, nameBytes.length);
  buf.set(nameBytes, 8);
  buf[8 + nameBytes.length] = typeByte;
  return { buf, valOff };
}

function buildBinaryStringProp(classId: number, propName: string, data: Uint8Array): Uint8Array {
  const { buf, valOff } = buildPropHeader(classId, propName, 0x01, 4 + data.length);
  writeU32LE(buf, valOff, data.length);
  buf.set(data, valOff + 4);
  return buf;
}

function buildBoolProp(classId: number, propName: string, value: boolean): Uint8Array {
  const { buf, valOff } = buildPropHeader(classId, propName, 0x02, 1);
  buf[valOff] = value ? 1 : 0;
  return buf;
}

function buildFloat32Prop(classId: number, propName: string, value: number): Uint8Array {
  const { buf, valOff } = buildPropHeader(classId, propName, 0x04, 4);
  writeRbxlFloat32BE(buf, valOff, value);
  return buf;
}

function buildColor3Prop(
  classId: number,
  propName: string,
  rgb: readonly [number, number, number],
): Uint8Array {
  const { buf, valOff } = buildPropHeader(classId, propName, 0x0c, 12);
  writeRbxlFloat32BE(buf, valOff, clampUnit(rgb[0]));
  writeRbxlFloat32BE(buf, valOff + 4, clampUnit(rgb[1]));
  writeRbxlFloat32BE(buf, valOff + 8, clampUnit(rgb[2]));
  return buf;
}

export interface EncodeSmoothGridPlaceOptions {
  /** Whether to LZ4-compress RBXL chunks when compression shrinks the payload (default: true). */
  compress?: boolean;
  /** SmoothGrid format version when encoding from chunks (default: 5). */
  version?: 3 | 4 | 5 | 6;
  /** Optional MaterialColors override map or raw 69-byte buffer. */
  materialColors?: Uint8Array | Record<number | string, [number, number, number]> | null;
  waterColor?: [number, number, number];
  waterTransparency?: number;
  waterReflectance?: number;
  waterWaveSize?: number;
  waterWaveSpeed?: number;
  decoration?: boolean;
  grassLength?: number;
  shorelinesUpgraded?: boolean;
}

/**
 * Serializes a volumetric SmoothGrid (raw bytes, DecodedSmoothGrid, or SmoothGridChunk[])
 * directly into a standalone Roblox Studio binary <roblox!> RBXL buffer without heightfield flattening.
 */
export function encodeSmoothGridToRbxl(
  source: Uint8Array | DecodedSmoothGrid | readonly SmoothGridChunk[],
  options?: EncodeSmoothGridPlaceOptions,
): Uint8Array {
  const compress = options?.compress !== false;
  const smoothGrid = source instanceof Uint8Array
    ? source
    : Array.isArray(source)
      ? encodeSmoothGrid(source, options?.version ?? 5)
      : encodeSmoothGrid((source as DecodedSmoothGrid).chunks, options?.version ?? 5);
  const materialColors = options?.materialColors instanceof Uint8Array
    ? normalizeMaterialColorsBytes(options.materialColors)
    : encodeMaterialColors(options?.materialColors);
  const waterColor: [number, number, number] = options?.waterColor ?? [12 / 255, 84 / 255, 92 / 255];
  const waterTransparency = options?.waterTransparency ?? 0.3;
  const waterReflectance = options?.waterReflectance ?? 1.0;
  const waterWaveSize = options?.waterWaveSize ?? 0.15;
  const waterWaveSpeed = options?.waterWaveSpeed ?? 10;
  const decoration = options?.decoration ?? false;
  const grassLength = options?.grassLength ?? 0.7;
  const shorelinesUpgraded = options?.shorelinesUpgraded !== false;

  const header = new Uint8Array(32);
  for (let i = 0; i < RBXL_MAGIC.length; i++) header[i] = RBXL_MAGIC[i];
  writeU32LE(header, 16, 2); // 2 classes: Workspace (0), Terrain (1)
  writeU32LE(header, 20, 2); // 2 instances: Workspace (ref 0), Terrain (ref 1)

  const chunks: Uint8Array[] = [
    header,
    buildRbxlChunk('INST', buildInstChunkPayload(0, 'Workspace', 0, true), compress),
    buildRbxlChunk('INST', buildInstChunkPayload(1, 'Terrain', 1, true), compress),
    buildRbxlChunk('PROP', buildBinaryStringProp(1, 'Name', encodeAsciiBytes('Terrain')), compress),
    buildRbxlChunk('PROP', buildBinaryStringProp(1, 'SmoothGrid', smoothGrid), compress),
    buildRbxlChunk('PROP', buildBinaryStringProp(1, 'MaterialColors', materialColors), compress),
    buildRbxlChunk('PROP', buildColor3Prop(1, 'WaterColor', waterColor), compress),
    buildRbxlChunk('PROP', buildFloat32Prop(1, 'WaterTransparency', waterTransparency), compress),
    buildRbxlChunk('PROP', buildFloat32Prop(1, 'WaterReflectance', waterReflectance), compress),
    buildRbxlChunk('PROP', buildFloat32Prop(1, 'WaterWaveSize', waterWaveSize), compress),
    buildRbxlChunk('PROP', buildFloat32Prop(1, 'WaterWaveSpeed', waterWaveSpeed), compress),
    buildRbxlChunk('PROP', buildBoolProp(1, 'Decoration', decoration), compress),
    buildRbxlChunk('PROP', buildFloat32Prop(1, 'GrassLength', grassLength), compress),
    buildRbxlChunk('PROP', buildBoolProp(1, 'ShorelinesUpgraded', shorelinesUpgraded), compress),
  ];

  // PRNT chunk: version=0, count=2, children=[0, 1] (deltas 0, +1), parents=[-1, 0] (deltas -1, +1).
  const prnt = new Uint8Array(1 + 4 + 8 + 8);
  prnt[0] = 0;
  writeU32LE(prnt, 1, 2);
  const c0 = new Uint8Array(4); writeRbxlInt32BE(c0, 0, 0);
  const c1 = new Uint8Array(4); writeRbxlInt32BE(c1, 0, 1);
  for (let b = 0; b < 4; b++) {
    prnt[5 + b * 2] = c0[b];
    prnt[5 + b * 2 + 1] = c1[b];
  }
  const p0 = new Uint8Array(4); writeRbxlInt32BE(p0, 0, -1);
  const p1 = new Uint8Array(4); writeRbxlInt32BE(p1, 0, 1);
  for (let b = 0; b < 4; b++) {
    prnt[13 + b * 2] = p0[b];
    prnt[13 + b * 2 + 1] = p1[b];
  }
  chunks.push(buildRbxlChunk('PRNT', prnt, compress));
  chunks.push(buildRbxlChunk('END\0', encodeAsciiBytes('</roblox>'), false));

  let total = 0;
  for (let i = 0; i < chunks.length; i++) total += chunks[i].length;
  const out = new Uint8Array(total);
  let off = 0;
  for (let i = 0; i < chunks.length; i++) {
    out.set(chunks[i], off);
    off += chunks[i].length;
  }
  return out;
}

/**
 * Serializes a StudioTerrainEngine (SmoothGrid, MaterialColors, water & grass properties)
 * into a standalone Roblox Studio binary <roblox!> RBXL byte buffer.
 */
export function encodeTerrainToRbxl(
  terrainEngine: StudioTerrainEngine,
  options?: EncodeTerrainRbxlOptions,
): Uint8Array {
  const snap = terrainEngine.snapshot();
  const smoothGrid = encodeTerrainToSmoothGrid(terrainEngine, options);
  const water = terrainEngine.getWaterProperties();
  return encodeSmoothGridToRbxl(smoothGrid, {
    compress: options?.compress,
    materialColors: snap.materialColors,
    waterColor: water.waterColor,
    waterTransparency: water.waterTransparency,
    waterReflectance: water.waterReflectance,
    waterWaveSize: water.waterWaveSize,
    waterWaveSpeed: water.waterWaveSpeed,
    decoration: water.decoration,
    grassLength: water.grassLength,
    shorelinesUpgraded: true,
  });
}

function stripXmlComments(xml: string): string {
  if (!xml.includes('<!--')) return xml;
  return xml.replace(/<!--[\s\S]*?-->/g, '');
}

function extractXmlTagText(xml: string, tagName: string, propName: string): string | null {
  const openPrefix = `<${tagName}`;
  const closeTag = `</${tagName}>`;
  const nameRe = new RegExp(`\\bname\\s*=\\s*(?:"${propName}"|'${propName}')`);
  let searchFrom = 0;
  while (searchFrom < xml.length) {
    const start = xml.indexOf(openPrefix, searchFrom);
    if (start < 0) return null;
    const nextChar = xml[start + openPrefix.length];
    if (nextChar !== ' ' && nextChar !== '\t' && nextChar !== '\n' && nextChar !== '\r') {
      searchFrom = start + openPrefix.length;
      continue;
    }
    const openEnd = xml.indexOf('>', start + openPrefix.length);
    if (openEnd < 0) return null;
    const header = xml.slice(start, openEnd + 1);
    if (!nameRe.test(header)) {
      searchFrom = openEnd + 1;
      continue;
    }
    if (xml[openEnd - 1] === '/') return '';
    const closeIdx = xml.indexOf(closeTag, openEnd + 1);
    if (closeIdx < 0) return null;
    return xml.slice(openEnd + 1, closeIdx);
  }
  return null;
}

function extractXmlSimpleFloat(xml: string, propName: string): number | undefined {
  const text = extractXmlTagText(xml, 'float', propName) ?? extractXmlTagText(xml, 'double', propName);
  if (text === null) return undefined;
  const v = Number(text.trim());
  return Number.isFinite(v) ? v : undefined;
}

function findTerrainItemOpenTag(xml: string): number {
  let searchFrom = 0;
  let fallbackRegionIdx = -1;
  while (searchFrom < xml.length) {
    const idx = xml.indexOf('<', searchFrom);
    if (idx < 0) break;
    // Skip XML comments <!-- ... --> without copying the full document.
    if (xml.startsWith('<!--', idx)) {
      const commentEnd = xml.indexOf('-->', idx + 4);
      if (commentEnd < 0) break;
      searchFrom = commentEnd + 3;
      continue;
    }
    if (xml.startsWith('<Item', idx)) {
      const nextChar = xml[idx + 5];
      if (nextChar === ' ' || nextChar === '\t' || nextChar === '\n' || nextChar === '\r') {
        const tagEnd = xml.indexOf('>', idx + 5);
        if (tagEnd < 0) break;
        const tagHeader = xml.slice(idx, tagEnd + 1);
        if (/\bclass\s*=\s*(?:"Terrain"|'Terrain')/.test(tagHeader)) {
          return idx;
        }
        if (fallbackRegionIdx < 0 && /\bclass\s*=\s*(?:"TerrainRegion"|'TerrainRegion')/.test(tagHeader)) {
          fallbackRegionIdx = idx;
        }
        searchFrom = tagEnd + 1;
        continue;
      }
    }
    searchFrom = idx + 1;
  }
  return fallbackRegionIdx;
}

function extractRbxlxSharedString(xml: string, md5Key: string): Uint8Array | null {
  const key = md5Key.trim();
  if (!key) return null;
  const blockStart = xml.indexOf('<SharedStrings>');
  if (blockStart < 0) return null;
  const blockEnd = xml.indexOf('</SharedStrings>', blockStart);
  if (blockEnd < 0) return null;
  const block = stripXmlComments(xml.slice(blockStart, blockEnd));
  const escaped = key.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  const re = new RegExp(`<SharedString\\b[^>]*\\bmd5\\s*=\\s*(?:"${escaped}"|'${escaped}')[^>]*>([\\s\\S]*?)<\\/SharedString>`);
  const m = re.exec(block);
  return m ? decodeBase64(m[1]) : null;
}

/**
 * Extracts only the decoded Terrain.SmoothGrid byte blob from an XML .rbxlx string.
 */
export function extractSmoothGridFromRbxlx(xml: string): Uint8Array | null {
  return extractTerrainFromRbxlx(xml).smoothGrid;
}

/**
 * Extracts Terrain SmoothGrid, MaterialColors, and water/grass properties from an XML .rbxlx string.
 */
export function extractTerrainFromRbxlx(xml: string): ExtractedTerrainRbxlData {
  const result: ExtractedTerrainRbxlData = {
    smoothGrid: null,
    materialColors: null,
  };
  if (typeof xml !== 'string' || xml.length === 0) return result;

  // Locate <Item ... class="Terrain" ...><Properties>...</Properties>
  const itemIdx = findTerrainItemOpenTag(xml);
  if (itemIdx < 0) return result;
  const itemTagEnd = xml.indexOf('>', itemIdx);
  if (itemTagEnd < 0) return result;

  // Ensure <Properties> belongs directly to this <Item> (before any nested <Item or </Item>).
  const propsStart = xml.indexOf('<Properties', itemTagEnd + 1);
  if (propsStart < 0) return result;
  const nextItem = xml.indexOf('<Item', itemTagEnd + 1);
  const closeItem = xml.indexOf('</Item>', itemTagEnd + 1);
  if ((nextItem >= 0 && nextItem < propsStart) || (closeItem >= 0 && closeItem < propsStart)) {
    return result;
  }
  const propsOpenEnd = xml.indexOf('>', propsStart);
  if (propsOpenEnd < 0 || xml[propsOpenEnd - 1] === '/') return result;
  const propsEnd = xml.indexOf('</Properties>', propsOpenEnd + 1);
  if (propsEnd < 0) return result;
  const propsXml = stripXmlComments(xml.slice(propsStart, propsEnd + 13));

  const sgText = extractXmlTagText(propsXml, 'BinaryString', 'SmoothGrid');
  if (sgText !== null) {
    result.smoothGrid = decodeBase64(sgText);
  } else {
    const sgShared = extractXmlTagText(propsXml, 'SharedString', 'SmoothGrid');
    if (sgShared !== null) {
      result.smoothGrid = extractRbxlxSharedString(xml, sgShared);
    }
  }
  const mcText = extractXmlTagText(propsXml, 'BinaryString', 'MaterialColors');
  if (mcText !== null) {
    result.materialColors = decodeBase64(mcText, 4096);
  } else {
    const mcShared = extractXmlTagText(propsXml, 'SharedString', 'MaterialColors');
    if (mcShared !== null) {
      result.materialColors = extractRbxlxSharedString(xml, mcShared);
    }
  }

  const decText = extractXmlTagText(propsXml, 'bool', 'Decoration');
  if (decText !== null) {
    const trimmed = decText.trim().toLowerCase();
    if (trimmed === 'true' || trimmed === '1') result.decoration = true;
    else if (trimmed === 'false' || trimmed === '0') result.decoration = false;
  }

  const shoreText = extractXmlTagText(propsXml, 'bool', 'ShorelinesUpgraded');
  if (shoreText !== null) {
    const trimmed = shoreText.trim().toLowerCase();
    if (trimmed === 'true' || trimmed === '1') result.shorelinesUpgraded = true;
    else if (trimmed === 'false' || trimmed === '0') result.shorelinesUpgraded = false;
  }

  result.waterTransparency = extractXmlSimpleFloat(propsXml, 'WaterTransparency');
  result.waterReflectance = extractXmlSimpleFloat(propsXml, 'WaterReflectance');
  result.waterWaveSize = extractXmlSimpleFloat(propsXml, 'WaterWaveSize');
  result.waterWaveSpeed = extractXmlSimpleFloat(propsXml, 'WaterWaveSpeed');
  result.grassLength = extractXmlSimpleFloat(propsXml, 'GrassLength');

  const c3Text = extractXmlTagText(propsXml, 'Color3', 'WaterColor');
  if (c3Text !== null) {
    const rMatch = /<R>\s*([^<]+)\s*<\/R>/i.exec(c3Text);
    const gMatch = /<G>\s*([^<]+)\s*<\/G>/i.exec(c3Text);
    const bMatch = /<B>\s*([^<]+)\s*<\/B>/i.exec(c3Text);
    if (rMatch && gMatch && bMatch) {
      const r = Number(rMatch[1]);
      const g = Number(gMatch[1]);
      const b = Number(bMatch[1]);
      if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
        result.waterColor = [clampUnit(r), clampUnit(g), clampUnit(b)];
      }
    }
  } else {
    const c3u8Text = extractXmlTagText(propsXml, 'Color3uint8', 'WaterColor');
    if (c3u8Text !== null) {
      const packed = Number(c3u8Text.trim());
      if (Number.isInteger(packed) && packed >= 0) {
        const u = packed >>> 0;
        result.waterColor = [
          ((u >>> 16) & 0xff) / 255,
          ((u >>> 8) & 0xff) / 255,
          (u & 0xff) / 255,
        ];
      }
    }
  }

  return result;
}

/**
 * Serializes a volumetric SmoothGrid (raw bytes, DecodedSmoothGrid, or SmoothGridChunk[])
 * directly into an XML .rbxlx document without heightfield flattening.
 */
export function encodeSmoothGridToRbxlx(
  source: Uint8Array | DecodedSmoothGrid | readonly SmoothGridChunk[],
  options?: EncodeSmoothGridPlaceOptions,
): string {
  const sgBytes = source instanceof Uint8Array
    ? source
    : Array.isArray(source)
      ? encodeSmoothGrid(source, options?.version ?? 5)
      : encodeSmoothGrid((source as DecodedSmoothGrid).chunks, options?.version ?? 5);
  const sgB64 = encodeBase64(sgBytes);
  const mcB64 = options?.materialColors instanceof Uint8Array
    ? encodeBase64(normalizeMaterialColorsBytes(options.materialColors))
    : encodeMaterialColorsBase64(options?.materialColors);
  const waterColor: [number, number, number] = options?.waterColor ?? [12 / 255, 84 / 255, 92 / 255];
  const waterTransparency = options?.waterTransparency ?? 0.3;
  const waterReflectance = options?.waterReflectance ?? 1.0;
  const waterWaveSize = options?.waterWaveSize ?? 0.15;
  const waterWaveSpeed = options?.waterWaveSpeed ?? 10;
  const decoration = options?.decoration ?? false;
  const grassLength = options?.grassLength ?? 0.7;
  const shorelinesUpgraded = options?.shorelinesUpgraded !== false;
  const fmtF = (v: number): string => (Number.isFinite(v) ? Number(v.toFixed(6)).toString() : '0');

  return [
    '<roblox xmlns:xmime="http://www.w3.org/2005/05/xmlmime" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:noNamespaceSchemaLocation="http://www.roblox.com/roblox.xsd" version="4">',
    '  <Item class="Workspace" referent="RBX0">',
    '    <Properties><string name="Name">Workspace</string></Properties>',
    '    <Item class="Terrain" referent="RBX1">',
    '      <Properties>',
    '        <string name="Name">Terrain</string>',
    `        <bool name="Decoration">${decoration ? 'true' : 'false'}</bool>`,
    `        <float name="GrassLength">${fmtF(grassLength)}</float>`,
    `        <BinaryString name="MaterialColors"><![CDATA[${mcB64}]]></BinaryString>`,
    `        <bool name="ShorelinesUpgraded">${shorelinesUpgraded ? 'true' : 'false'}</bool>`,
    `        <BinaryString name="SmoothGrid"><![CDATA[${sgB64}]]></BinaryString>`,
    `        <Color3 name="WaterColor"><R>${fmtF(waterColor[0])}</R><G>${fmtF(waterColor[1])}</G><B>${fmtF(waterColor[2])}</B></Color3>`,
    `        <float name="WaterReflectance">${fmtF(waterReflectance)}</float>`,
    `        <float name="WaterTransparency">${fmtF(waterTransparency)}</float>`,
    `        <float name="WaterWaveSize">${fmtF(waterWaveSize)}</float>`,
    `        <float name="WaterWaveSpeed">${fmtF(waterWaveSpeed)}</float>`,
    '      </Properties>',
    '    </Item>',
    '  </Item>',
    '</roblox>',
  ].join('\n');
}

/**
 * Serializes a StudioTerrainEngine into a standalone XML .rbxlx document containing
 * Workspace > Terrain with SmoothGrid, MaterialColors, and water/grass properties.
 */
export function encodeTerrainToRbxlx(
  terrainEngine: StudioTerrainEngine,
  options?: EncodeTerrainSmoothGridOptions,
): string {
  const snap = terrainEngine.snapshot();
  const sgBytes = encodeTerrainToSmoothGrid(terrainEngine, options);
  const water = terrainEngine.getWaterProperties();
  return encodeSmoothGridToRbxlx(sgBytes, {
    materialColors: snap.materialColors,
    waterColor: water.waterColor,
    waterTransparency: water.waterTransparency,
    waterReflectance: water.waterReflectance,
    waterWaveSize: water.waterWaveSize,
    waterWaveSpeed: water.waterWaveSpeed,
    decoration: water.decoration,
    grassLength: water.grassLength,
    shorelinesUpgraded: true,
  });
}

/**
 * Loads Terrain SmoothGrid, MaterialColors, and water/grass properties from an XML .rbxlx string
 * directly into a StudioTerrainEngine.
 */
export function loadTerrainFromRbxlx(
  xml: string,
  terrainEngine: StudioTerrainEngine,
  options?: { maxChunks?: number },
): TerrainRbxlResult {
  const extracted = extractTerrainFromRbxlx(xml);
  return loadTerrainFromSmoothGrid(extracted.smoothGrid, terrainEngine, {
    maxChunks: options?.maxChunks,
    materialColors: extracted.materialColors,
    waterColor: extracted.waterColor,
    waterTransparency: extracted.waterTransparency,
    waterReflectance: extracted.waterReflectance,
    waterWaveSize: extracted.waterWaveSize,
    waterWaveSpeed: extracted.waterWaveSpeed,
    decoration: extracted.decoration,
    grassLength: extracted.grassLength,
  });
}

/**
 * Auto-detects binary <roblox!> (.rbxl) vs XML <roblox (.rbxlx) place bytes and loads
 * Terrain SmoothGrid, MaterialColors, and water/grass properties into StudioTerrainEngine.
 */
export function loadTerrainFromPlaceBytes(
  bytes: Uint8Array,
  terrainEngine: StudioTerrainEngine,
  options?: LoadTerrainFromRbxlOptions,
): TerrainRbxlResult {
  if (!(bytes instanceof Uint8Array) || bytes.length < 8) {
    return { regions: 0, voxels: 0, seaLevel: null };
  }
  if (matchesMagic(bytes)) {
    return loadTerrainFromRbxl(bytes, terrainEngine, options);
  }
  // Skip optional UTF-8 BOM and leading ASCII whitespace to check for XML <roblox.
  let start = 0;
  if (bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) {
    start = 3;
  }
  while (
    start < bytes.length &&
    (bytes[start] === 0x20 || bytes[start] === 0x09 || bytes[start] === 0x0a || bytes[start] === 0x0d)
  ) {
    start++;
  }
  if (asciiEquals(bytes, start, 7, '<roblox') || asciiEquals(bytes, start, 5, '<?xml')) {
    const decoder = new TextDecoder('utf-8');
    const xml = decoder.decode(start > 0 ? bytes.subarray(start) : bytes);
    return loadTerrainFromRbxlx(xml, terrainEngine, { maxChunks: options?.maxChunks });
  }
  return { regions: 0, voxels: 0, seaLevel: null };
}

export interface VoxelRegion3Data {
  /** Grid-aligned minimum voxel coordinate (studs = minVx * 4) */
  minVx: number;
  minVy: number;
  minVz: number;
  sizeX: number;
  sizeY: number;
  sizeZ: number;
  /** Flat [x][y][z] Enum.Material IDs (index = (x * sizeY + y) * sizeZ + z) */
  materials: Uint16Array;
  /** Flat [x][y][z] normalized occupancies [0..1] (same indexing) */
  occupancies: Float32Array;
}

const MAX_READ_VOXELS = 4 * 1024 * 1024; // Roblox Studio 4,194,304 voxel Region3 limit

/**
 * Reads a 4x4x4-aligned Region3 of voxels from a DecodedSmoothGrid (matching Terrain:ReadVoxels).
 */
export function readVoxelsRegion(
  grid: DecodedSmoothGrid,
  minWorld: readonly [number, number, number],
  maxWorld: readonly [number, number, number],
  maxVoxels = MAX_READ_VOXELS,
): VoxelRegion3Data | null {
  if (!grid || !Array.isArray(grid.chunks)) return null;
  const x0 = Math.min(minWorld[0], maxWorld[0]);
  const x1 = Math.max(minWorld[0], maxWorld[0]);
  const y0 = Math.min(minWorld[1], maxWorld[1]);
  const y1 = Math.max(minWorld[1], maxWorld[1]);
  const z0 = Math.min(minWorld[2], maxWorld[2]);
  const z1 = Math.max(minWorld[2], maxWorld[2]);
  if (!Number.isFinite(x0) || !Number.isFinite(x1) || !Number.isFinite(y0) || !Number.isFinite(y1) || !Number.isFinite(z0) || !Number.isFinite(z1)) {
    return null;
  }

  const minVx = Math.floor(x0 / VOXEL_SIZE);
  const maxVx = Math.ceil(x1 / VOXEL_SIZE);
  const minVy = Math.floor(y0 / VOXEL_SIZE);
  const maxVy = Math.ceil(y1 / VOXEL_SIZE);
  const minVz = Math.floor(z0 / VOXEL_SIZE);
  const maxVz = Math.ceil(z1 / VOXEL_SIZE);

  const sizeX = Math.max(0, maxVx - minVx);
  const sizeY = Math.max(0, maxVy - minVy);
  const sizeZ = Math.max(0, maxVz - minVz);
  const cap = Number.isInteger(maxVoxels) && maxVoxels > 0 ? Math.min(maxVoxels, MAX_READ_VOXELS) : MAX_READ_VOXELS;
  const total = sizeX * sizeY * sizeZ;
  if (!Number.isSafeInteger(total) || total <= 0 || total > cap) return null;

  const materials = new Uint16Array(total);
  materials.fill(ROBLOX_ENUM_MATERIAL_BY_NAME.Air);
  const occupancies = new Float32Array(total);

  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  const minCx = Math.floor(minVx / CHUNK_DIM);
  const maxCx = Math.floor((maxVx - 1) / CHUNK_DIM);
  const minCy = Math.floor(minVy / CHUNK_DIM);
  const maxCy = Math.floor((maxVy - 1) / CHUNK_DIM);
  const minCz = Math.floor(minVz / CHUNK_DIM);
  const maxCz = Math.floor((maxVz - 1) / CHUNK_DIM);

  for (let cx = minCx; cx <= maxCx; cx++) {
    const baseVx = cx * CHUNK_DIM;
    const vxStart = Math.max(minVx, baseVx);
    const vxEnd = Math.min(maxVx, baseVx + CHUNK_DIM);
    for (let cy = minCy; cy <= maxCy; cy++) {
      const baseVy = cy * CHUNK_DIM;
      const vyStart = Math.max(minVy, baseVy);
      const vyEnd = Math.min(maxVy, baseVy + CHUNK_DIM);
      for (let cz = minCz; cz <= maxCz; cz++) {
        const ch = chunkIndex.get(`${cx},${cy},${cz}`);
        if (!ch) continue;
        const baseVz = cz * CHUNK_DIM;
        const vzStart = Math.max(minVz, baseVz);
        const vzEnd = Math.min(maxVz, baseVz + CHUNK_DIM);

        for (let vx = vxStart; vx < vxEnd; vx++) {
          const lx = vx - baseVx;
          const rx = vx - minVx;
          for (let vy = vyStart; vy < vyEnd; vy++) {
            const ly = vy - baseVy;
            const ry = vy - minVy;
            const outRow = (rx * sizeY + ry) * sizeZ;
            const chRowBase = (ly << 10) | lx;
            for (let vz = vzStart; vz < vzEnd; vz++) {
              const lz = vz - baseVz;
              const cIdx = chRowBase | (lz << 5);
              const occ = ch.occupancies[cIdx];
              const mat = ch.materials[cIdx];
              if (mat !== 0 && occ > 0) {
                const oIdx = outRow + (vz - minVz);
                materials[oIdx] = smoothGridMaterialToEnumId(mat);
                occupancies[oIdx] = occ / 255;
              }
            }
          }
        }
      }
    }
  }

  return { minVx, minVy, minVz, sizeX, sizeY, sizeZ, materials, occupancies };
}

/**
 * Writes a 4x4x4 Region3 voxel array (Enum.Material + [0..1] occupancies) into a DecodedSmoothGrid
 * (matching Terrain:WriteVoxels). Returns the number of voxels written.
 */
export function writeVoxelsRegion(
  grid: DecodedSmoothGrid,
  region: VoxelRegion3Data,
  maxChunks = MAX_DECODED_CHUNKS_FULL,
): number {
  if (!grid || !region) return 0;
  const { minVx, minVy, minVz, sizeX, sizeY, sizeZ, materials, occupancies } = region;
  if (
    !Number.isInteger(minVx) || !Number.isInteger(minVy) || !Number.isInteger(minVz) ||
    !Number.isInteger(sizeX) || !Number.isInteger(sizeY) || !Number.isInteger(sizeZ)
  ) {
    return 0;
  }
  const total = sizeX * sizeY * sizeZ;
  if (
    sizeX <= 0 || sizeY <= 0 || sizeZ <= 0 ||
    !Number.isSafeInteger(total) ||
    total > MAX_READ_VOXELS ||
    materials.length < total ||
    occupancies.length < total
  ) {
    return 0;
  }

  const chunkCap = Number.isInteger(maxChunks) && maxChunks > 0
    ? Math.min(maxChunks, MAX_DECODED_CHUNKS_FULL)
    : MAX_DECODED_CHUNKS_FULL;

  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  let written = 0;
  for (let rx = 0; rx < sizeX; rx++) {
    const vx = minVx + rx;
    const cx = Math.floor(vx / CHUNK_DIM);
    const lx = vx - cx * CHUNK_DIM;
    for (let ry = 0; ry < sizeY; ry++) {
      const vy = minVy + ry;
      const cy = Math.floor(vy / CHUNK_DIM);
      const ly = vy - cy * CHUNK_DIM;
      const rowBase = (rx * sizeY + ry) * sizeZ;
      for (let rz = 0; rz < sizeZ; rz++) {
        const vz = minVz + rz;
        const cz = Math.floor(vz / CHUNK_DIM);
        const lz = vz - cz * CHUNK_DIM;
        const iIdx = rowBase + rz;
        const enumMat = materials[iIdx];
        const smoothMat = enumIdToSmoothGridMaterial(enumMat);
        const occByte = smoothMat === 0 ? 0 : Math.round(clampUnit(occupancies[iIdx]) * 255);

        const key = `${cx},${cy},${cz}`;
        let ch = chunkIndex.get(key);
        if (!ch) {
          if (occByte === 0) {
            written++;
            continue; // Already Air in unallocated chunk
          }
          if (chunkIndex.size >= chunkCap) continue;
          ch = {
            cx,
            cy,
            cz,
            materials: new Uint8Array(CHUNK_VOLUME),
            occupancies: new Uint8Array(CHUNK_VOLUME),
          };
          chunkIndex.set(key, ch);
          grid.chunks.push(ch);
        }

        const cIdx = (ly << 10) | (lz << 5) | lx;
        const prevSolid = ch.materials[cIdx] !== 0 && ch.occupancies[cIdx] > 0;
        const nextSolid = smoothMat !== 0 && occByte > 0;
        ch.materials[cIdx] = nextSolid ? smoothMat : 0;
        ch.occupancies[cIdx] = nextSolid ? occByte : 0;
        if (!prevSolid && nextSolid) grid.voxelCount++;
        else if (prevSolid && !nextSolid) grid.voxelCount = Math.max(0, grid.voxelCount - 1);
        written++;
      }
    }
  }

  grid.bounds = computeSmoothGridBounds(grid.chunks);
  return written;
}

/**
 * Computes exact world-space stud bounds of all non-empty voxels in a chunk list.
 */
export function computeSmoothGridBounds(
  chunks: readonly SmoothGridChunk[],
): TerrainRbxlBounds | undefined {
  let minVx = Infinity;
  let maxVx = -Infinity;
  let minVy = Infinity;
  let maxVy = -Infinity;
  let minVz = Infinity;
  let maxVz = -Infinity;

  for (let c = 0; c < chunks.length; c++) {
    const ch = chunks[c];
    const baseVx = ch.cx * CHUNK_DIM;
    const baseVy = ch.cy * CHUNK_DIM;
    const baseVz = ch.cz * CHUNK_DIM;
    const mats = ch.materials;
    const occs = ch.occupancies;
    for (let idx = 0; idx < CHUNK_VOLUME; idx++) {
      if (mats[idx] === 0 || occs[idx] === 0) continue;
      const ly = idx >>> 10;
      const rem = idx & (CHUNK_LAYER - 1);
      const lz = rem >>> 5;
      const lx = rem & (CHUNK_DIM - 1);
      const vx = baseVx + lx;
      const vy = baseVy + ly;
      const vz = baseVz + lz;
      if (vx < minVx) minVx = vx;
      if (vx > maxVx) maxVx = vx;
      if (vy < minVy) minVy = vy;
      if (vy > maxVy) maxVy = vy;
      if (vz < minVz) minVz = vz;
      if (vz > maxVz) maxVz = vz;
    }
  }

  if (!Number.isFinite(minVx)) return undefined;
  return {
    minX: minVx * VOXEL_SIZE,
    maxX: (maxVx + 1) * VOXEL_SIZE,
    minY: minVy * VOXEL_SIZE,
    maxY: (maxVy + 1) * VOXEL_SIZE,
    minZ: minVz * VOXEL_SIZE,
    maxZ: (maxVz + 1) * VOXEL_SIZE,
  };
}

/**
 * Removes completely empty (all-Air) chunks from a DecodedSmoothGrid and refreshes voxelCount/bounds.
 * Returns the number of empty chunks removed.
 */
export function pruneEmptySmoothGridChunks(grid: DecodedSmoothGrid): number {
  if (!grid || !Array.isArray(grid.chunks)) return 0;
  const kept: SmoothGridChunk[] = [];
  let totalVoxels = 0;
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    let count = 0;
    for (let j = 0; j < CHUNK_VOLUME; j++) {
      if (ch.materials[j] !== 0 && ch.occupancies[j] > 0) count++;
    }
    if (count > 0) {
      kept.push(ch);
      totalVoxels += count;
    }
  }
  const removed = grid.chunks.length - kept.length;
  grid.chunks = kept;
  grid.voxelCount = totalVoxels;
  grid.bounds = computeSmoothGridBounds(kept);
  return removed;
}

function resolveSmoothMaterialArg(material: number | string): number {
  if (typeof material === 'number') {
    if (ENUM_MATERIAL_TO_SMOOTH_GRID.has(material)) {
      return ENUM_MATERIAL_TO_SMOOTH_GRID.get(material) ?? 0;
    }
    if (Number.isInteger(material) && material >= 0 && material < MATERIAL_COLORS_COUNT) {
      return material;
    }
    return 0;
  }
  const key = String(material || '').trim().toLowerCase();
  for (let i = 0; i < RBXL_TERRAIN_MATERIAL_NAMES.length; i++) {
    if (RBXL_TERRAIN_MATERIAL_NAMES[i].toLowerCase() === key) return i;
  }
  return 0;
}

function setGridVoxelWithIndex(
  grid: DecodedSmoothGrid,
  chunkIndex: Map<string, SmoothGridChunk>,
  vx: number,
  vy: number,
  vz: number,
  smoothMat: number,
  occByte: number,
  chunkCap: number,
): boolean {
  const cx = Math.floor(vx / CHUNK_DIM);
  const cy = Math.floor(vy / CHUNK_DIM);
  const cz = Math.floor(vz / CHUNK_DIM);
  const key = `${cx},${cy},${cz}`;
  let ch = chunkIndex.get(key);
  if (!ch) {
    if (smoothMat === 0 || occByte === 0) return false;
    if (chunkIndex.size >= chunkCap) return false;
    ch = {
      cx,
      cy,
      cz,
      materials: new Uint8Array(CHUNK_VOLUME),
      occupancies: new Uint8Array(CHUNK_VOLUME),
    };
    chunkIndex.set(key, ch);
    grid.chunks.push(ch);
  }
  const lx = vx - cx * CHUNK_DIM;
  const ly = vy - cy * CHUNK_DIM;
  const lz = vz - cz * CHUNK_DIM;
  const cIdx = (ly << 10) | (lz << 5) | lx;
  const prevSolid = ch.materials[cIdx] !== 0 && ch.occupancies[cIdx] > 0;
  const nextSolid = smoothMat !== 0 && occByte > 0;
  if (nextSolid) {
    ch.materials[cIdx] = smoothMat;
    ch.occupancies[cIdx] = occByte;
  } else {
    ch.materials[cIdx] = 0;
    ch.occupancies[cIdx] = 0;
  }
  if (!prevSolid && nextSolid) grid.voxelCount++;
  else if (prevSolid && !nextSolid) grid.voxelCount = Math.max(0, grid.voxelCount - 1);
  return true;
}

/**
 * Volumetric 3D Terrain:FillBall on a DecodedSmoothGrid (4x4x4 voxel grid with anti-aliased surface occupancy).
 * Accepts Enum.Material ID, SmoothGrid ID, or material name (including 'Air' to carve caves).
 */
export function fillBallVoxels(
  grid: DecodedSmoothGrid,
  center: readonly [number, number, number],
  radius: number,
  material: number | string,
  maxChunks = MAX_DECODED_CHUNKS_FULL,
): number {
  if (
    !grid ||
    !Number.isFinite(center[0]) || !Number.isFinite(center[1]) || !Number.isFinite(center[2]) ||
    !Number.isFinite(radius) || radius <= 0
  ) {
    return 0;
  }
  const smoothMat = resolveSmoothMaterialArg(material);
  const pad = radius + VOXEL_SIZE * 0.5;
  const minVx = Math.floor((center[0] - pad) / VOXEL_SIZE);
  const maxVx = Math.floor((center[0] + pad) / VOXEL_SIZE);
  const minVy = Math.floor((center[1] - pad) / VOXEL_SIZE);
  const maxVy = Math.floor((center[1] + pad) / VOXEL_SIZE);
  const minVz = Math.floor((center[2] - pad) / VOXEL_SIZE);
  const maxVz = Math.floor((center[2] + pad) / VOXEL_SIZE);
  const estTotal = (maxVx - minVx + 1) * (maxVy - minVy + 1) * (maxVz - minVz + 1);
  if (!Number.isSafeInteger(estTotal) || estTotal > MAX_READ_VOXELS) return 0;

  const chunkCap = Number.isInteger(maxChunks) && maxChunks > 0
    ? Math.min(maxChunks, MAX_DECODED_CHUNKS_FULL)
    : MAX_DECODED_CHUNKS_FULL;
  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  let modified = 0;
  for (let vx = minVx; vx <= maxVx; vx++) {
    const dx = (vx + 0.5) * VOXEL_SIZE - center[0];
    for (let vy = minVy; vy <= maxVy; vy++) {
      const dy = (vy + 0.5) * VOXEL_SIZE - center[1];
      for (let vz = minVz; vz <= maxVz; vz++) {
        const dz = (vz + 0.5) * VOXEL_SIZE - center[2];
        const dist = Math.hypot(dx, dy, dz);
        // Smooth SDF transition across 1 voxel width centered at radius.
        const occ = clampUnit((radius - dist) / VOXEL_SIZE + 0.5);
        if (occ <= 0) continue;
        const occByte = smoothMat === 0 ? 0 : Math.max(1, Math.round(occ * 255));
        if (setGridVoxelWithIndex(grid, chunkIndex, vx, vy, vz, smoothMat, occByte, chunkCap)) {
          modified++;
        }
      }
    }
  }
  grid.bounds = computeSmoothGridBounds(grid.chunks);
  return modified;
}

/**
 * Volumetric 3D Terrain:FillBlock (axis-aligned box) on a DecodedSmoothGrid.
 */
export function fillBlockVoxels(
  grid: DecodedSmoothGrid,
  center: readonly [number, number, number],
  size: readonly [number, number, number],
  material: number | string,
  maxChunks = MAX_DECODED_CHUNKS_FULL,
): number {
  if (
    !grid ||
    !Number.isFinite(center[0]) || !Number.isFinite(center[1]) || !Number.isFinite(center[2]) ||
    !Number.isFinite(size[0]) || !Number.isFinite(size[1]) || !Number.isFinite(size[2]) ||
    size[0] <= 0 || size[1] <= 0 || size[2] <= 0
  ) {
    return 0;
  }
  const smoothMat = resolveSmoothMaterialArg(material);
  const hx = size[0] * 0.5;
  const hy = size[1] * 0.5;
  const hz = size[2] * 0.5;
  const minVx = Math.floor((center[0] - hx) / VOXEL_SIZE);
  const maxVx = Math.ceil((center[0] + hx) / VOXEL_SIZE) - 1;
  const minVy = Math.floor((center[1] - hy) / VOXEL_SIZE);
  const maxVy = Math.ceil((center[1] + hy) / VOXEL_SIZE) - 1;
  const minVz = Math.floor((center[2] - hz) / VOXEL_SIZE);
  const maxVz = Math.ceil((center[2] + hz) / VOXEL_SIZE) - 1;
  const estTotal = (maxVx - minVx + 1) * (maxVy - minVy + 1) * (maxVz - minVz + 1);
  if (!Number.isSafeInteger(estTotal) || estTotal <= 0 || estTotal > MAX_READ_VOXELS) return 0;

  const chunkCap = Number.isInteger(maxChunks) && maxChunks > 0
    ? Math.min(maxChunks, MAX_DECODED_CHUNKS_FULL)
    : MAX_DECODED_CHUNKS_FULL;
  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  let modified = 0;
  for (let vx = minVx; vx <= maxVx; vx++) {
    const ox = Math.min((vx + 1) * VOXEL_SIZE, center[0] + hx) - Math.max(vx * VOXEL_SIZE, center[0] - hx);
    const fx = clampUnit(ox / VOXEL_SIZE);
    if (fx <= 0) continue;
    for (let vy = minVy; vy <= maxVy; vy++) {
      const oy = Math.min((vy + 1) * VOXEL_SIZE, center[1] + hy) - Math.max(vy * VOXEL_SIZE, center[1] - hy);
      const fy = clampUnit(oy / VOXEL_SIZE);
      if (fy <= 0) continue;
      for (let vz = minVz; vz <= maxVz; vz++) {
        const oz = Math.min((vz + 1) * VOXEL_SIZE, center[2] + hz) - Math.max(vz * VOXEL_SIZE, center[2] - hz);
        const fz = clampUnit(oz / VOXEL_SIZE);
        const occ = fx * fy * fz;
        if (occ <= 0) continue;
        const occByte = smoothMat === 0 ? 0 : Math.max(1, Math.round(occ * 255));
        if (setGridVoxelWithIndex(grid, chunkIndex, vx, vy, vz, smoothMat, occByte, chunkCap)) {
          modified++;
        }
      }
    }
  }
  grid.bounds = computeSmoothGridBounds(grid.chunks);
  return modified;
}

/**
 * Volumetric 3D Terrain:FillCylinder (Y-axis aligned) on a DecodedSmoothGrid.
 */
export function fillCylinderVoxels(
  grid: DecodedSmoothGrid,
  center: readonly [number, number, number],
  height: number,
  radius: number,
  material: number | string,
  maxChunks = MAX_DECODED_CHUNKS_FULL,
): number {
  if (
    !grid ||
    !Number.isFinite(center[0]) || !Number.isFinite(center[1]) || !Number.isFinite(center[2]) ||
    !Number.isFinite(height) || !Number.isFinite(radius) ||
    height <= 0 || radius <= 0
  ) {
    return 0;
  }
  const smoothMat = resolveSmoothMaterialArg(material);
  const hy = height * 0.5;
  const rPad = radius + VOXEL_SIZE * 0.5;
  const minVx = Math.floor((center[0] - rPad) / VOXEL_SIZE);
  const maxVx = Math.floor((center[0] + rPad) / VOXEL_SIZE);
  const minVy = Math.floor((center[1] - hy) / VOXEL_SIZE);
  const maxVy = Math.ceil((center[1] + hy) / VOXEL_SIZE) - 1;
  const minVz = Math.floor((center[2] - rPad) / VOXEL_SIZE);
  const maxVz = Math.floor((center[2] + rPad) / VOXEL_SIZE);
  const estTotal = (maxVx - minVx + 1) * (maxVy - minVy + 1) * (maxVz - minVz + 1);
  if (!Number.isSafeInteger(estTotal) || estTotal <= 0 || estTotal > MAX_READ_VOXELS) return 0;

  const chunkCap = Number.isInteger(maxChunks) && maxChunks > 0
    ? Math.min(maxChunks, MAX_DECODED_CHUNKS_FULL)
    : MAX_DECODED_CHUNKS_FULL;
  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  let modified = 0;
  for (let vx = minVx; vx <= maxVx; vx++) {
    const dx = (vx + 0.5) * VOXEL_SIZE - center[0];
    for (let vz = minVz; vz <= maxVz; vz++) {
      const dz = (vz + 0.5) * VOXEL_SIZE - center[2];
      const rOcc = clampUnit((radius - Math.hypot(dx, dz)) / VOXEL_SIZE + 0.5);
      if (rOcc <= 0) continue;
      for (let vy = minVy; vy <= maxVy; vy++) {
        const oy = Math.min((vy + 1) * VOXEL_SIZE, center[1] + hy) - Math.max(vy * VOXEL_SIZE, center[1] - hy);
        const yOcc = clampUnit(oy / VOXEL_SIZE);
        const occ = rOcc * yOcc;
        if (occ <= 0) continue;
        const occByte = smoothMat === 0 ? 0 : Math.max(1, Math.round(occ * 255));
        if (setGridVoxelWithIndex(grid, chunkIndex, vx, vy, vz, smoothMat, occByte, chunkCap)) {
          modified++;
        }
      }
    }
  }
  grid.bounds = computeSmoothGridBounds(grid.chunks);
  return modified;
}

/**
 * Volumetric 3D Terrain:ReplaceMaterial on a DecodedSmoothGrid (optionally bounded to a Region3).
 */
export function replaceMaterialVoxels(
  grid: DecodedSmoothGrid,
  sourceMaterial: number | string,
  targetMaterial: number | string,
  bounds?: { min: readonly [number, number, number]; max: readonly [number, number, number] },
): number {
  if (!grid || !Array.isArray(grid.chunks)) return 0;
  const srcSmooth = resolveSmoothMaterialArg(sourceMaterial);
  const dstSmooth = resolveSmoothMaterialArg(targetMaterial);
  if (srcSmooth === 0 || srcSmooth === dstSmooth) return 0;

  let minVx = -Infinity;
  let maxVx = Infinity;
  let minVy = -Infinity;
  let maxVy = Infinity;
  let minVz = -Infinity;
  let maxVz = Infinity;
  if (bounds) {
    minVx = Math.floor(Math.min(bounds.min[0], bounds.max[0]) / VOXEL_SIZE);
    maxVx = Math.ceil(Math.max(bounds.min[0], bounds.max[0]) / VOXEL_SIZE) - 1;
    minVy = Math.floor(Math.min(bounds.min[1], bounds.max[1]) / VOXEL_SIZE);
    maxVy = Math.ceil(Math.max(bounds.min[1], bounds.max[1]) / VOXEL_SIZE) - 1;
    minVz = Math.floor(Math.min(bounds.min[2], bounds.max[2]) / VOXEL_SIZE);
    maxVz = Math.ceil(Math.max(bounds.min[2], bounds.max[2]) / VOXEL_SIZE) - 1;
  }

  let replaced = 0;
  for (let c = 0; c < grid.chunks.length; c++) {
    const ch = grid.chunks[c];
    const baseVx = ch.cx * CHUNK_DIM;
    const baseVy = ch.cy * CHUNK_DIM;
    const baseVz = ch.cz * CHUNK_DIM;
    if (
      baseVx + CHUNK_DIM - 1 < minVx || baseVx > maxVx ||
      baseVy + CHUNK_DIM - 1 < minVy || baseVy > maxVy ||
      baseVz + CHUNK_DIM - 1 < minVz || baseVz > maxVz
    ) {
      continue;
    }
    const mats = ch.materials;
    const occs = ch.occupancies;
    for (let idx = 0; idx < CHUNK_VOLUME; idx++) {
      if (mats[idx] !== srcSmooth || occs[idx] === 0) continue;
      if (bounds) {
        const ly = idx >>> 10;
        const rem = idx & (CHUNK_LAYER - 1);
        const lz = rem >>> 5;
        const lx = rem & (CHUNK_DIM - 1);
        const vx = baseVx + lx;
        const vy = baseVy + ly;
        const vz = baseVz + lz;
        if (vx < minVx || vx > maxVx || vy < minVy || vy > maxVy || vz < minVz || vz > maxVz) {
          continue;
        }
      }
      if (dstSmooth === 0) {
        mats[idx] = 0;
        occs[idx] = 0;
        grid.voxelCount = Math.max(0, grid.voxelCount - 1);
      } else {
        mats[idx] = dstSmooth;
      }
      replaced++;
    }
  }
  if (replaced > 0 && dstSmooth === 0) {
    grid.bounds = computeSmoothGridBounds(grid.chunks);
  }
  return replaced;
}

/**
 * Volumetric 3D Terrain:FillWedge (axis-aligned wedge rising along +Z) on a DecodedSmoothGrid.
 */
export function fillWedgeVoxels(
  grid: DecodedSmoothGrid,
  center: readonly [number, number, number],
  size: readonly [number, number, number],
  material: number | string,
  maxChunks = MAX_DECODED_CHUNKS_FULL,
): number {
  if (
    !grid ||
    !Number.isFinite(center[0]) || !Number.isFinite(center[1]) || !Number.isFinite(center[2]) ||
    !Number.isFinite(size[0]) || !Number.isFinite(size[1]) || !Number.isFinite(size[2]) ||
    size[0] <= 0 || size[1] <= 0 || size[2] <= 0
  ) {
    return 0;
  }
  const smoothMat = resolveSmoothMaterialArg(material);
  const hx = size[0] * 0.5;
  const hy = size[1] * 0.5;
  const hz = size[2] * 0.5;
  const minVx = Math.floor((center[0] - hx) / VOXEL_SIZE);
  const maxVx = Math.ceil((center[0] + hx) / VOXEL_SIZE) - 1;
  const minVy = Math.floor((center[1] - hy) / VOXEL_SIZE);
  const maxVy = Math.ceil((center[1] + hy) / VOXEL_SIZE) - 1;
  const minVz = Math.floor((center[2] - hz) / VOXEL_SIZE);
  const maxVz = Math.ceil((center[2] + hz) / VOXEL_SIZE) - 1;
  const estTotal = (maxVx - minVx + 1) * (maxVy - minVy + 1) * (maxVz - minVz + 1);
  if (!Number.isSafeInteger(estTotal) || estTotal <= 0 || estTotal > MAX_READ_VOXELS) return 0;

  const chunkCap = Number.isInteger(maxChunks) && maxChunks > 0
    ? Math.min(maxChunks, MAX_DECODED_CHUNKS_FULL)
    : MAX_DECODED_CHUNKS_FULL;
  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  // Normal to slope plane (y/hy - z/hz <= 0): n = (0, 1/hy, -1/hz), unit length normLen.
  const slopeInvLen = 1 / Math.hypot(1 / hy, 1 / hz);
  let modified = 0;
  for (let vx = minVx; vx <= maxVx; vx++) {
    const ox = Math.min((vx + 1) * VOXEL_SIZE, center[0] + hx) - Math.max(vx * VOXEL_SIZE, center[0] - hx);
    const fx = clampUnit(ox / VOXEL_SIZE);
    if (fx <= 0) continue;
    for (let vy = minVy; vy <= maxVy; vy++) {
      const oy = Math.min((vy + 1) * VOXEL_SIZE, center[1] + hy) - Math.max(vy * VOXEL_SIZE, center[1] - hy);
      const fy = clampUnit(oy / VOXEL_SIZE);
      if (fy <= 0) continue;
      const ly = (vy + 0.5) * VOXEL_SIZE - center[1];
      for (let vz = minVz; vz <= maxVz; vz++) {
        const oz = Math.min((vz + 1) * VOXEL_SIZE, center[2] + hz) - Math.max(vz * VOXEL_SIZE, center[2] - hz);
        const fz = clampUnit(oz / VOXEL_SIZE);
        if (fz <= 0) continue;
        const lz = (vz + 0.5) * VOXEL_SIZE - center[2];
        // Signed distance inside the sloped half-space (positive = inside wedge).
        const signedDist = (lz / hz - ly / hy) * slopeInvLen;
        const slopeOcc = clampUnit(signedDist / VOXEL_SIZE + 0.5);
        const occ = fx * fy * fz * slopeOcc;
        if (occ <= 0) continue;
        const occByte = smoothMat === 0 ? 0 : Math.max(1, Math.round(occ * 255));
        if (setGridVoxelWithIndex(grid, chunkIndex, vx, vy, vz, smoothMat, occByte, chunkCap)) {
          modified++;
        }
      }
    }
  }
  grid.bounds = computeSmoothGridBounds(grid.chunks);
  return modified;
}

/**
 * Copies a voxel-space Region3int16 ([minVx..maxVx), [minVy..maxVy), [minVz..maxVz))
 * from a DecodedSmoothGrid into a standalone origin-shifted TerrainRegion DecodedSmoothGrid
 * (matching Terrain:CopyRegion).
 */
export function copyRegionVoxels(
  grid: DecodedSmoothGrid,
  minVoxel: readonly [number, number, number],
  maxVoxel: readonly [number, number, number],
  maxVoxels = MAX_READ_VOXELS,
): DecodedSmoothGrid | null {
  if (!grid || !Array.isArray(grid.chunks)) return null;
  const x0 = Math.min(minVoxel[0], maxVoxel[0]);
  const x1 = Math.max(minVoxel[0], maxVoxel[0]);
  const y0 = Math.min(minVoxel[1], maxVoxel[1]);
  const y1 = Math.max(minVoxel[1], maxVoxel[1]);
  const z0 = Math.min(minVoxel[2], maxVoxel[2]);
  const z1 = Math.max(minVoxel[2], maxVoxel[2]);
  if (
    !Number.isInteger(x0) || !Number.isInteger(x1) ||
    !Number.isInteger(y0) || !Number.isInteger(y1) ||
    !Number.isInteger(z0) || !Number.isInteger(z1)
  ) {
    return null;
  }
  const sizeX = x1 - x0;
  const sizeY = y1 - y0;
  const sizeZ = z1 - z0;
  const total = sizeX * sizeY * sizeZ;
  const cap = Number.isInteger(maxVoxels) && maxVoxels > 0 ? Math.min(maxVoxels, MAX_READ_VOXELS) : MAX_READ_VOXELS;
  if (!Number.isSafeInteger(total) || total <= 0 || total > cap) return null;

  const out: DecodedSmoothGrid = {
    version: grid.version,
    chunks: [],
    voxelCount: 0,
    truncated: false,
  };
  const srcIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    srcIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }
  const dstIndex = new Map<string, SmoothGridChunk>();

  const minCx = Math.floor(x0 / CHUNK_DIM);
  const maxCx = Math.floor((x1 - 1) / CHUNK_DIM);
  const minCy = Math.floor(y0 / CHUNK_DIM);
  const maxCy = Math.floor((y1 - 1) / CHUNK_DIM);
  const minCz = Math.floor(z0 / CHUNK_DIM);
  const maxCz = Math.floor((z1 - 1) / CHUNK_DIM);

  for (let cx = minCx; cx <= maxCx; cx++) {
    const baseVx = cx * CHUNK_DIM;
    const vxStart = Math.max(x0, baseVx);
    const vxEnd = Math.min(x1, baseVx + CHUNK_DIM);
    for (let cy = minCy; cy <= maxCy; cy++) {
      const baseVy = cy * CHUNK_DIM;
      const vyStart = Math.max(y0, baseVy);
      const vyEnd = Math.min(y1, baseVy + CHUNK_DIM);
      for (let cz = minCz; cz <= maxCz; cz++) {
        const ch = srcIndex.get(`${cx},${cy},${cz}`);
        if (!ch) continue;
        const baseVz = cz * CHUNK_DIM;
        const vzStart = Math.max(z0, baseVz);
        const vzEnd = Math.min(z1, baseVz + CHUNK_DIM);
        for (let vx = vxStart; vx < vxEnd; vx++) {
          const lx = vx - baseVx;
          const dx = vx - x0;
          for (let vy = vyStart; vy < vyEnd; vy++) {
            const ly = vy - baseVy;
            const dy = vy - y0;
            const chRow = (ly << 10) | lx;
            for (let vz = vzStart; vz < vzEnd; vz++) {
              const lz = vz - baseVz;
              const cIdx = chRow | (lz << 5);
              const mat = ch.materials[cIdx];
              const occ = ch.occupancies[cIdx];
              if (mat !== 0 && occ > 0) {
                setGridVoxelWithIndex(out, dstIndex, dx, dy, vz - z0, mat, occ, MAX_DECODED_CHUNKS_FULL);
              }
            }
          }
        }
      }
    }
  }

  out.bounds = computeSmoothGridBounds(out.chunks);
  return out;
}

/**
 * Pastes a source DecodedSmoothGrid (TerrainRegion) into a target DecodedSmoothGrid at voxel offset
 * `cornerVoxel` (matching Terrain:PasteRegion with `pasteEmptyCells` semantics).
 */
export function pasteRegionVoxels(
  target: DecodedSmoothGrid,
  source: DecodedSmoothGrid,
  cornerVoxel: readonly [number, number, number],
  pasteEmptyCells = false,
  maxChunks = MAX_DECODED_CHUNKS_FULL,
  regionSize?: readonly [number, number, number],
): number {
  if (
    !target || !source ||
    !Array.isArray(target.chunks) || !Array.isArray(source.chunks) ||
    !Number.isInteger(cornerVoxel[0]) ||
    !Number.isInteger(cornerVoxel[1]) ||
    !Number.isInteger(cornerVoxel[2])
  ) {
    return 0;
  }

  const chunkCap = Number.isInteger(maxChunks) && maxChunks > 0
    ? Math.min(maxChunks, MAX_DECODED_CHUNKS_FULL)
    : MAX_DECODED_CHUNKS_FULL;
  const dstIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < target.chunks.length; i++) {
    const ch = target.chunks[i];
    dstIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  const ox = cornerVoxel[0];
  const oy = cornerVoxel[1];
  const oz = cornerVoxel[2];
  let pasted = 0;

  if (pasteEmptyCells) {
    let minVx = 0;
    let maxVx = 0;
    let minVy = 0;
    let maxVy = 0;
    let minVz = 0;
    let maxVz = 0;
    if (
      regionSize &&
      Number.isInteger(regionSize[0]) && regionSize[0] > 0 &&
      Number.isInteger(regionSize[1]) && regionSize[1] > 0 &&
      Number.isInteger(regionSize[2]) && regionSize[2] > 0
    ) {
      maxVx = regionSize[0];
      maxVy = regionSize[1];
      maxVz = regionSize[2];
    } else if (source.bounds) {
      minVx = Math.floor(source.bounds.minX / VOXEL_SIZE);
      maxVx = Math.floor(source.bounds.maxX / VOXEL_SIZE);
      minVy = Math.floor(source.bounds.minY / VOXEL_SIZE);
      maxVy = Math.floor(source.bounds.maxY / VOXEL_SIZE);
      minVz = Math.floor(source.bounds.minZ / VOXEL_SIZE);
      maxVz = Math.floor(source.bounds.maxZ / VOXEL_SIZE);
    }
    const total = (maxVx - minVx) * (maxVy - minVy) * (maxVz - minVz);
    if (Number.isSafeInteger(total) && total > 0 && total <= MAX_READ_VOXELS) {
      for (let vx = minVx; vx < maxVx; vx++) {
        for (let vy = minVy; vy < maxVy; vy++) {
          for (let vz = minVz; vz < maxVz; vz++) {
            if (setGridVoxelWithIndex(target, dstIndex, vx + ox, vy + oy, vz + oz, 0, 0, chunkCap)) {
              pasted++;
            }
          }
        }
      }
    }
  }

  for (let c = 0; c < source.chunks.length; c++) {
    const ch = source.chunks[c];
    const baseVx = ch.cx * CHUNK_DIM + ox;
    const baseVy = ch.cy * CHUNK_DIM + oy;
    const baseVz = ch.cz * CHUNK_DIM + oz;
    const mats = ch.materials;
    const occs = ch.occupancies;
    for (let idx = 0; idx < CHUNK_VOLUME; idx++) {
      const mat = mats[idx];
      const occ = occs[idx];
      if (mat === 0 || occ === 0) continue;
      const ly = idx >>> 10;
      const rem = idx & (CHUNK_LAYER - 1);
      const lz = rem >>> 5;
      const lx = rem & (CHUNK_DIM - 1);
      if (setGridVoxelWithIndex(target, dstIndex, baseVx + lx, baseVy + ly, baseVz + lz, mat, occ, chunkCap)) {
        pasted++;
      }
    }
  }

  target.bounds = computeSmoothGridBounds(target.chunks);
  return pasted;
}

/**
 * Counts exact non-empty 4x4x4 voxels in a DecodedSmoothGrid (matching Terrain:CountCells).
 */
export function countCellsVoxels(grid: DecodedSmoothGrid | null | undefined): number {
  if (!grid || !Array.isArray(grid.chunks)) return 0;
  let count = 0;
  for (let c = 0; c < grid.chunks.length; c++) {
    const ch = grid.chunks[c];
    const mats = ch.materials;
    const occs = ch.occupancies;
    for (let i = 0; i < CHUNK_VOLUME; i++) {
      if (mats[i] !== 0 && occs[i] > 0) count++;
    }
  }
  grid.voxelCount = count;
  return count;
}

/**
 * Clears all voxel chunks from a DecodedSmoothGrid (matching Terrain:Clear).
 */
export function clearVoxels(grid: DecodedSmoothGrid | null | undefined): void {
  if (!grid) return;
  grid.chunks = [];
  grid.voxelCount = 0;
  grid.bounds = undefined;
  grid.truncated = false;
}

/**
 * Converts world stud coordinates to 4x4x4 voxel cell indices (matching Terrain:WorldToCell).
 */
export function worldToCell(wx: number, wy: number, wz: number): [number, number, number] {
  return [
    Math.floor((Number.isFinite(wx) ? wx : 0) / VOXEL_SIZE),
    Math.floor((Number.isFinite(wy) ? wy : 0) / VOXEL_SIZE),
    Math.floor((Number.isFinite(wz) ? wz : 0) / VOXEL_SIZE),
  ];
}

/**
 * Converts 4x4x4 voxel cell indices to the world-space center of that cell (matching Terrain:CellCenterToWorld).
 */
export function cellCenterToWorld(vx: number, vy: number, vz: number): [number, number, number] {
  return [
    ((Number.isFinite(vx) ? Math.trunc(vx) : 0) + 0.5) * VOXEL_SIZE,
    ((Number.isFinite(vy) ? Math.trunc(vy) : 0) + 0.5) * VOXEL_SIZE,
    ((Number.isFinite(vz) ? Math.trunc(vz) : 0) + 0.5) * VOXEL_SIZE,
  ];
}

/**
 * Converts 4x4x4 voxel cell indices to the world-space minimum corner of that cell (matching Terrain:CellCornerToWorld).
 */
export function cellCornerToWorld(vx: number, vy: number, vz: number): [number, number, number] {
  return [
    (Number.isFinite(vx) ? Math.trunc(vx) : 0) * VOXEL_SIZE,
    (Number.isFinite(vy) ? Math.trunc(vy) : 0) * VOXEL_SIZE,
    (Number.isFinite(vz) ? Math.trunc(vz) : 0) * VOXEL_SIZE,
  ];
}

function isCellSolid(grid: DecodedSmoothGrid, vx: number, vy: number, vz: number): boolean {
  const cx = Math.floor(vx / CHUNK_DIM);
  const cy = Math.floor(vy / CHUNK_DIM);
  const cz = Math.floor(vz / CHUNK_DIM);
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    if (ch.cx === cx && ch.cy === cy && ch.cz === cz) {
      const lx = vx - cx * CHUNK_DIM;
      const ly = vy - cy * CHUNK_DIM;
      const lz = vz - cz * CHUNK_DIM;
      const idx = (ly << 10) | (lz << 5) | lx;
      return ch.materials[idx] !== 0 && ch.occupancies[idx] > 0;
    }
  }
  return false;
}

function worldToCellWithPreference(
  grid: DecodedSmoothGrid,
  wx: number,
  wy: number,
  wz: number,
  preferSolid: boolean,
): [number, number, number] {
  const base = worldToCell(wx, wy, wz);
  if (!grid || !Array.isArray(grid.chunks)) return base;
  if (isCellSolid(grid, base[0], base[1], base[2]) === preferSolid) {
    return base;
  }
  // Check adjacent cells within 0.5 voxels along each axis, returning the closest matching cell.
  const fx = (Number.isFinite(wx) ? wx : 0) / VOXEL_SIZE;
  const fy = (Number.isFinite(wy) ? wy : 0) / VOXEL_SIZE;
  const fz = (Number.isFinite(wz) ? wz : 0) / VOXEL_SIZE;
  const xCands = [base[0], Math.round(fx) - 1, Math.round(fx)];
  const yCands = [base[1], Math.round(fy) - 1, Math.round(fy)];
  const zCands = [base[2], Math.round(fz) - 1, Math.round(fz)];
  let best: [number, number, number] = base;
  let bestDistSq = Infinity;
  for (const vx of xCands) {
    for (const vy of yCands) {
      for (const vz of zCands) {
        if (isCellSolid(grid, vx, vy, vz) !== preferSolid) continue;
        const dx = vx + 0.5 - fx;
        const dy = vy + 0.5 - fy;
        const dz = vz + 0.5 - fz;
        const dSq = dx * dx + dy * dy + dz * dz;
        if (dSq < bestDistSq) {
          bestDistSq = dSq;
          best = [vx, vy, vz];
        }
      }
    }
  }
  return best;
}

/**
 * Converts world coordinates to the nearest empty 4x4x4 cell (matching Terrain:WorldToCellPreferEmpty).
 */
export function worldToCellPreferEmpty(
  grid: DecodedSmoothGrid,
  wx: number,
  wy: number,
  wz: number,
): [number, number, number] {
  return worldToCellWithPreference(grid, wx, wy, wz, false);
}

/**
 * Converts world coordinates to the nearest solid 4x4x4 cell (matching Terrain:WorldToCellPreferSolid).
 */
export function worldToCellPreferSolid(
  grid: DecodedSmoothGrid,
  wx: number,
  wy: number,
  wz: number,
): [number, number, number] {
  return worldToCellWithPreference(grid, wx, wy, wz, true);
}

export interface SmoothGridMaterialStat {
  smoothMaterial: number;
  enumMaterial: number;
  materialName: string;
  voxels: number;
  fraction: number;
}

/**
 * Computes per-material voxel counts and fractions across all non-empty voxels in a DecodedSmoothGrid.
 */
export function getSmoothGridMaterialStats(
  grid: DecodedSmoothGrid | null | undefined,
): SmoothGridMaterialStat[] {
  if (!grid || !Array.isArray(grid.chunks)) return [];
  const counts = new Uint32Array(MATERIAL_COLORS_COUNT);
  let total = 0;
  for (let c = 0; c < grid.chunks.length; c++) {
    const ch = grid.chunks[c];
    const mats = ch.materials;
    const occs = ch.occupancies;
    for (let i = 0; i < CHUNK_VOLUME; i++) {
      const m = mats[i];
      if (m === 0 || occs[i] === 0) continue;
      const clamped = m < MATERIAL_COLORS_COUNT ? m : 2;
      counts[clamped]++;
      total++;
    }
  }
  if (total === 0) return [];
  const out: SmoothGridMaterialStat[] = [];
  for (let m = 1; m < MATERIAL_COLORS_COUNT; m++) {
    const v = counts[m];
    if (v === 0) continue;
    out.push({
      smoothMaterial: m,
      enumMaterial: smoothGridMaterialToEnumId(m),
      materialName: RBXL_TERRAIN_MATERIAL_NAMES[m] ?? 'Grass',
      voxels: v,
      fraction: v / total,
    });
  }
  out.sort((a, b) => b.voxels - a.voxels || a.smoothMaterial - b.smoothMaterial);
  return out;
}

/**
 * Canonically repacks a SmoothGrid payload (raw bytes, Base64, or DecodedSmoothGrid):
 * decodes if needed, prunes all-Air chunks, sorts chunks deterministically, and re-encodes RLE.
 */
export function repackSmoothGrid(
  input: Uint8Array | string | DecodedSmoothGrid | null | undefined,
  options?: { version?: 3 | 4 | 5 | 6; maxChunks?: number },
): Uint8Array | null {
  if (!input) return null;
  let grid: DecodedSmoothGrid | null;
  if (typeof input === 'string' || input instanceof Uint8Array) {
    grid = decodeSmoothGrid(input, { maxChunks: options?.maxChunks });
    if (!grid) return null;
  } else if (Array.isArray(input.chunks)) {
    grid = {
      version: input.version,
      chunks: input.chunks.slice(),
      voxelCount: input.voxelCount,
      bounds: input.bounds,
      truncated: input.truncated,
    };
  } else {
    return null;
  }
  pruneEmptySmoothGridChunks(grid);
  const ver: 3 | 4 | 5 | 6 =
    options?.version ??
    (grid.version === 3 ? 3 : grid.version === 4 ? 4 : grid.version === 6 ? 6 : 5);
  return encodeSmoothGrid(grid.chunks, ver);
}

export interface TerrainMaxExtents {
  minVx: number;
  minVy: number;
  minVz: number;
  maxVx: number;
  maxVy: number;
  maxVz: number;
  sizeInCells: [number, number, number];
}

/**
 * Returns chunk-aligned voxel extents covering all non-empty chunks in a DecodedSmoothGrid
 * (matching Roblox Studio 0.751 Terrain.MaxExtents Region3int16 semantics).
 */
export function getTerrainMaxExtents(grid: DecodedSmoothGrid | null | undefined): TerrainMaxExtents | null {
  if (!grid || !Array.isArray(grid.chunks) || grid.chunks.length === 0) return null;
  let minCx = Infinity;
  let maxCx = -Infinity;
  let minCy = Infinity;
  let maxCy = -Infinity;
  let minCz = Infinity;
  let maxCz = -Infinity;

  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    if (!ch || !(ch.materials instanceof Uint8Array) || !(ch.occupancies instanceof Uint8Array)) continue;
    let hasSolid = false;
    for (let j = 0; j < CHUNK_VOLUME; j++) {
      if (ch.materials[j] !== 0 && ch.occupancies[j] > 0) {
        hasSolid = true;
        break;
      }
    }
    if (!hasSolid) continue;
    if (ch.cx < minCx) minCx = ch.cx;
    if (ch.cx > maxCx) maxCx = ch.cx;
    if (ch.cy < minCy) minCy = ch.cy;
    if (ch.cy > maxCy) maxCy = ch.cy;
    if (ch.cz < minCz) minCz = ch.cz;
    if (ch.cz > maxCz) maxCz = ch.cz;
  }

  if (!Number.isFinite(minCx)) return null;
  const minVx = minCx * CHUNK_DIM;
  const minVy = minCy * CHUNK_DIM;
  const minVz = minCz * CHUNK_DIM;
  const maxVx = (maxCx + 1) * CHUNK_DIM;
  const maxVy = (maxCy + 1) * CHUNK_DIM;
  const maxVz = (maxCz + 1) * CHUNK_DIM;
  return {
    minVx,
    minVy,
    minVz,
    maxVx,
    maxVy,
    maxVz,
    sizeInCells: [maxVx - minVx, maxVy - minVy, maxVz - minVz],
  };
}

/**
 * Serializes a TerrainRegion SmoothGrid (raw bytes, DecodedSmoothGrid, or SmoothGridChunk[])
 * into a standalone binary <roblox!> RBXM/RBXL buffer with a single TerrainRegion instance.
 */
export function encodeTerrainRegionToRbxl(
  source: Uint8Array | DecodedSmoothGrid | readonly SmoothGridChunk[],
  options?: { compress?: boolean; version?: 3 | 4 | 5 | 6; name?: string },
): Uint8Array {
  const compress = options?.compress !== false;
  const smoothGrid = source instanceof Uint8Array
    ? source
    : Array.isArray(source)
      ? encodeSmoothGrid(source, options?.version ?? 5)
      : encodeSmoothGrid((source as DecodedSmoothGrid).chunks, options?.version ?? 5);
  const name = options?.name && options.name.trim() ? options.name.trim() : 'TerrainRegion';

  const header = new Uint8Array(32);
  for (let i = 0; i < RBXL_MAGIC.length; i++) header[i] = RBXL_MAGIC[i];
  writeU32LE(header, 16, 1); // 1 class: TerrainRegion
  writeU32LE(header, 20, 1); // 1 instance: ref 0

  const prnt = new Uint8Array(1 + 4 + 4 + 4);
  prnt[0] = 0;
  writeU32LE(prnt, 1, 1);
  writeRbxlInt32BE(prnt, 5, 0); // child ref 0
  writeRbxlInt32BE(prnt, 9, -1); // parent root (-1)

  const chunks: Uint8Array[] = [
    header,
    buildRbxlChunk('INST', buildInstChunkPayload(0, 'TerrainRegion', 0, false), compress),
    buildRbxlChunk('PROP', buildBinaryStringProp(0, 'Name', encodeAsciiBytes(name)), compress),
    buildRbxlChunk('PROP', buildBinaryStringProp(0, 'SmoothGrid', smoothGrid), compress),
    buildRbxlChunk('PRNT', prnt, compress),
    buildRbxlChunk('END\0', encodeAsciiBytes('</roblox>'), false),
  ];

  let total = 0;
  for (let i = 0; i < chunks.length; i++) total += chunks[i].length;
  const out = new Uint8Array(total);
  let off = 0;
  for (let i = 0; i < chunks.length; i++) {
    out.set(chunks[i], off);
    off += chunks[i].length;
  }
  return out;
}

/**
 * Serializes a TerrainRegion SmoothGrid into a standalone XML <roblox> .rbxmx/.rbxlx document.
 */
export function encodeTerrainRegionToRbxlx(
  source: Uint8Array | DecodedSmoothGrid | readonly SmoothGridChunk[],
  options?: { version?: 3 | 4 | 5 | 6; name?: string },
): string {
  const sgBytes = source instanceof Uint8Array
    ? source
    : Array.isArray(source)
      ? encodeSmoothGrid(source, options?.version ?? 5)
      : encodeSmoothGrid((source as DecodedSmoothGrid).chunks, options?.version ?? 5);
  const sgB64 = encodeBase64(sgBytes);
  const safeName = (options?.name && options.name.trim() ? options.name.trim() : 'TerrainRegion')
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;');
  return [
    '<roblox xmlns:xmime="http://www.w3.org/2005/05/xmlmime" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:noNamespaceSchemaLocation="http://www.roblox.com/roblox.xsd" version="4">',
    '  <Item class="TerrainRegion" referent="RBX0">',
    '    <Properties>',
    `      <string name="Name">${safeName}</string>`,
    `      <BinaryString name="SmoothGrid"><![CDATA[${sgB64}]]></BinaryString>`,
    '    </Properties>',
    '  </Item>',
    '</roblox>',
  ].join('\n');
}

export interface TerrainWaterCellInfo {
  isWater: boolean;
  occupancy: number;
  force: number;
  direction: number;
}

/**
 * Reads whether voxel (vx, vy, vz) is Water and its occupancy (matching legacy Terrain:GetWaterCell).
 * SmoothGrid v3-v6 does not store per-voxel flow vectors, so force/direction report 0 when present.
 */
export function getWaterCell(
  grid: DecodedSmoothGrid,
  vx: number,
  vy: number,
  vz: number,
): TerrainWaterCellInfo {
  const cell = getCellVoxel(grid, vx, vy, vz);
  const isWater = cell.smoothMaterial === 1 && cell.occupancy > 0;
  return {
    isWater,
    occupancy: isWater ? cell.occupancy : 0,
    force: 0,
    direction: 0,
  };
}

/**
 * Sets voxel (vx, vy, vz) to Water with occupancy derived from legacy force (0=None, 1=Small, 2=Medium,
 * 3=Strong, 4=Max) or clears it when force <= 0 (matching Terrain:SetWaterCell).
 */
export function setWaterCell(
  grid: DecodedSmoothGrid,
  vx: number,
  vy: number,
  vz: number,
  force = 1,
  maxChunks = MAX_DECODED_CHUNKS_FULL,
): boolean {
  const f = Number.isFinite(force) ? Math.trunc(force) : 0;
  if (f <= 0) {
    const existing = getCellVoxel(grid, vx, vy, vz);
    if (existing.smoothMaterial !== 1) return false;
    return setCellVoxel(grid, vx, vy, vz, 'Air', 0, maxChunks);
  }
  const occ = f >= 4 ? 1.0 : Math.min(1.0, Math.max(0.25, f / 4));
  return setCellVoxel(grid, vx, vy, vz, 'Water', occ, maxChunks);
}

export interface VoxelRaycastHit {
  position: [number, number, number];
  normal: [number, number, number];
  distance: number;
  vx: number;
  vy: number;
  vz: number;
  smoothMaterial: number;
  enumMaterial: number;
  materialName: string;
  occupancy: number;
}

export interface VoxelRaycastOptions {
  maxDistance?: number;
  ignoreWater?: boolean;
  /** Minimum occupancy [0..1] required for a voxel to count as a hit (default: 0.01). */
  minOccupancy?: number;
}

/**
 * Performs an exact 3D Amanatides-Woo DDA voxel raycast against a DecodedSmoothGrid (4x4x4 cells).
 * Supports caves, overhangs, negative coordinates, and ignoreWater for Play-Test grounding and tools.
 */
export function raycastVoxels(
  grid: DecodedSmoothGrid | null | undefined,
  origin: readonly [number, number, number],
  direction: readonly [number, number, number],
  options?: VoxelRaycastOptions,
): VoxelRaycastHit | null {
  if (
    !grid || !Array.isArray(grid.chunks) || grid.chunks.length === 0 ||
    !Number.isFinite(origin[0]) || !Number.isFinite(origin[1]) || !Number.isFinite(origin[2]) ||
    !Number.isFinite(direction[0]) || !Number.isFinite(direction[1]) || !Number.isFinite(direction[2])
  ) {
    return null;
  }

  const len = Math.hypot(direction[0], direction[1], direction[2]);
  if (!Number.isFinite(len) || len < 1e-8) return null;
  const dx = direction[0] / len;
  const dy = direction[1] / len;
  const dz = direction[2] / len;

  const rawMaxDist = options?.maxDistance ?? 1024;
  const maxDist = Number.isFinite(rawMaxDist) && rawMaxDist > 0 ? Math.min(rawMaxDist, 16384) : 1024;
  const ignoreWater = Boolean(options?.ignoreWater);
  const minOccByte = Math.max(1, Math.round(clampUnit(options?.minOccupancy ?? 0.01) * 255));

  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  const ox = origin[0] / VOXEL_SIZE;
  const oy = origin[1] / VOXEL_SIZE;
  const oz = origin[2] / VOXEL_SIZE;
  let vx = Math.floor(ox);
  let vy = Math.floor(oy);
  let vz = Math.floor(oz);

  const stepX = dx > 0 ? 1 : dx < 0 ? -1 : 0;
  const stepY = dy > 0 ? 1 : dy < 0 ? -1 : 0;
  const stepZ = dz > 0 ? 1 : dz < 0 ? -1 : 0;

  const tDeltaX = stepX !== 0 ? Math.abs(VOXEL_SIZE / dx) : Infinity;
  const tDeltaY = stepY !== 0 ? Math.abs(VOXEL_SIZE / dy) : Infinity;
  const tDeltaZ = stepZ !== 0 ? Math.abs(VOXEL_SIZE / dz) : Infinity;

  let tMaxX = stepX > 0 ? ((vx + 1) - ox) * tDeltaX : stepX < 0 ? (ox - vx) * tDeltaX : Infinity;
  let tMaxY = stepY > 0 ? ((vy + 1) - oy) * tDeltaY : stepY < 0 ? (oy - vy) * tDeltaY : Infinity;
  let tMaxZ = stepZ > 0 ? ((vz + 1) - oz) * tDeltaZ : stepZ < 0 ? (oz - vz) * tDeltaZ : Infinity;

  let dist = 0;
  let nx = 0;
  let ny = 0;
  let nz = 0;
  const maxSteps = Math.min(8192, Math.ceil(maxDist / VOXEL_SIZE) * 3 + 4);

  for (let step = 0; step < maxSteps && dist <= maxDist; step++) {
    const cx = Math.floor(vx / CHUNK_DIM);
    const cy = Math.floor(vy / CHUNK_DIM);
    const cz = Math.floor(vz / CHUNK_DIM);
    const ch = chunkIndex.get(`${cx},${cy},${cz}`);
    if (ch) {
      const lx = vx - cx * CHUNK_DIM;
      const ly = vy - cy * CHUNK_DIM;
      const lz = vz - cz * CHUNK_DIM;
      const idx = (ly << 10) | (lz << 5) | lx;
      const mat = ch.materials[idx];
      const occ = ch.occupancies[idx];
      if (mat !== 0 && occ >= minOccByte && (!ignoreWater || mat !== 1)) {
        const clampedMat = mat < MATERIAL_COLORS_COUNT ? mat : 2;
        if (step === 0) {
          nx = -dx;
          ny = -dy;
          nz = -dz;
        }
        return {
          position: [origin[0] + dx * dist, origin[1] + dy * dist, origin[2] + dz * dist],
          normal: [nx, ny, nz],
          distance: dist,
          vx,
          vy,
          vz,
          smoothMaterial: clampedMat,
          enumMaterial: smoothGridMaterialToEnumId(clampedMat),
          materialName: RBXL_TERRAIN_MATERIAL_NAMES[clampedMat] ?? 'Grass',
          occupancy: occ / 255,
        };
      }
    }

    if (tMaxX < tMaxY) {
      if (tMaxX < tMaxZ) {
        dist = tMaxX;
        tMaxX += tDeltaX;
        vx += stepX;
        nx = -stepX; ny = 0; nz = 0;
      } else {
        dist = tMaxZ;
        tMaxZ += tDeltaZ;
        vz += stepZ;
        nx = 0; ny = 0; nz = -stepZ;
      }
    } else {
      if (tMaxY < tMaxZ) {
        dist = tMaxY;
        tMaxY += tDeltaY;
        vy += stepY;
        nx = 0; ny = -stepY; nz = 0;
      } else {
        dist = tMaxZ;
        tMaxZ += tDeltaZ;
        vz += stepZ;
        nx = 0; ny = 0; nz = -stepZ;
      }
    }
  }

  return null;
}

export interface SmoothGridMeshData {
  positions: Float32Array;
  normals: Float32Array;
  colors: Float32Array;
  /** Per-face SmoothGrid material ID (length === vertexCount / 6). */
  faceMaterials: Uint8Array;
  vertexCount: number;
  truncated: boolean;
}

export interface BuildSmoothGridMeshOptions {
  materialColors?: Uint8Array | string | null;
  includeWater?: boolean;
  /** Maximum vertex count to emit before stopping cleanly (default: 600000). */
  maxVertices?: number;
  /** Scale top-exposed voxel Y height by occupancy (useful for terraced shorelines/water). */
  useOccupancyHeights?: boolean;
}

// 6 cube faces with outward normals and CCW triangle vertex offsets (2 tris = 6 verts per face).
const VOXEL_FACE_DIRS: ReadonlyArray<{
  dx: number;
  dy: number;
  dz: number;
  shade: number;
  verts: ReadonlyArray<readonly [number, number, number]>;
}> = [
  // +X (East)
  { dx: 1, dy: 0, dz: 0, shade: 0.9, verts: [[1,0,0],[1,1,0],[1,1,1],[1,0,0],[1,1,1],[1,0,1]] },
  // -X (West)
  { dx: -1, dy: 0, dz: 0, shade: 0.85, verts: [[0,0,1],[0,1,1],[0,1,0],[0,0,1],[0,1,0],[0,0,0]] },
  // +Y (Top)
  { dx: 0, dy: 1, dz: 0, shade: 1.0, verts: [[0,1,0],[0,1,1],[1,1,1],[0,1,0],[1,1,1],[1,1,0]] },
  // -Y (Bottom)
  { dx: 0, dy: -1, dz: 0, shade: 0.65, verts: [[0,0,1],[0,0,0],[1,0,0],[0,0,1],[1,0,0],[1,0,1]] },
  // +Z (South)
  { dx: 0, dy: 0, dz: 1, shade: 0.95, verts: [[1,0,1],[1,1,1],[0,1,1],[1,0,1],[0,1,1],[0,0,1]] },
  // -Z (North)
  { dx: 0, dy: 0, dz: -1, shade: 0.8, verts: [[0,0,0],[0,1,0],[1,1,0],[0,0,0],[1,1,0],[1,0,0]] },
];

/**
 * Builds a volumetric CCW outward-wound exposed-face triangle mesh from a DecodedSmoothGrid.
 * Preserves caves, arches, and overhangs with per-face normals and MaterialColors shading.
 */
export function buildSmoothGridSurfaceMesh(
  grid: DecodedSmoothGrid | null | undefined,
  options?: BuildSmoothGridMeshOptions,
): SmoothGridMeshData {
  if (!grid || !Array.isArray(grid.chunks) || grid.chunks.length === 0) {
    return {
      positions: new Float32Array(0),
      normals: new Float32Array(0),
      colors: new Float32Array(0),
      faceMaterials: new Uint8Array(0),
      vertexCount: 0,
      truncated: false,
    };
  }

  const includeWater = Boolean(options?.includeWater);
  const useOccHeights = Boolean(options?.useOccupancyHeights);
  const rawMaxVerts = options?.maxVertices ?? 600000;
  const maxVerts = Number.isInteger(rawMaxVerts) && rawMaxVerts >= 6 ? rawMaxVerts : 600000;
  const mcBytes = options?.materialColors instanceof Uint8Array
    ? normalizeMaterialColorsBytes(options.materialColors)
    : typeof options?.materialColors === 'string'
      ? normalizeMaterialColorsBytes(decodeBase64(options.materialColors, 4096))
      : DEFAULT_MATERIAL_COLORS_BYTES;

  const chunkIndex = new Map<string, SmoothGridChunk>();
  for (let i = 0; i < grid.chunks.length; i++) {
    const ch = grid.chunks[i];
    chunkIndex.set(`${ch.cx},${ch.cy},${ch.cz}`, ch);
  }

  const isOpaqueAt = (vx: number, vy: number, vz: number): boolean => {
    const cx = Math.floor(vx / CHUNK_DIM);
    const cy = Math.floor(vy / CHUNK_DIM);
    const cz = Math.floor(vz / CHUNK_DIM);
    const ch = chunkIndex.get(`${cx},${cy},${cz}`);
    if (!ch) return false;
    const lx = vx - cx * CHUNK_DIM;
    const ly = vy - cy * CHUNK_DIM;
    const lz = vz - cz * CHUNK_DIM;
    const idx = (ly << 10) | (lz << 5) | lx;
    const m = ch.materials[idx];
    const o = ch.occupancies[idx];
    if (m === 0 || o === 0) return false;
    if (!includeWater && m === 1) return false;
    return true;
  };

  const posArr: number[] = [];
  const normArr: number[] = [];
  const colArr: number[] = [];
  const faceMatArr: number[] = [];
  let vertexCount = 0;
  let truncated = false;

  for (let c = 0; c < grid.chunks.length && !truncated; c++) {
    const ch = grid.chunks[c];
    const baseVx = ch.cx * CHUNK_DIM;
    const baseVy = ch.cy * CHUNK_DIM;
    const baseVz = ch.cz * CHUNK_DIM;
    const mats = ch.materials;
    const occs = ch.occupancies;

    for (let idx = 0; idx < CHUNK_VOLUME && !truncated; idx++) {
      const mat = mats[idx];
      const occ = occs[idx];
      if (mat === 0 || occ === 0) continue;
      if (!includeWater && mat === 1) continue;

      const ly = idx >>> 10;
      const rem = idx & (CHUNK_LAYER - 1);
      const lz = rem >>> 5;
      const lx = rem & (CHUNK_DIM - 1);
      const vx = baseVx + lx;
      const vy = baseVy + ly;
      const vz = baseVz + lz;

      let r = 12 / 255;
      let g = 84 / 255;
      let b = 92 / 255;
      if (mat !== 1) {
        const cm = mat < MATERIAL_COLORS_COUNT ? mat : 2;
        const cOff = cm * 3;
        r = mcBytes[cOff] / 255;
        g = mcBytes[cOff + 1] / 255;
        b = mcBytes[cOff + 2] / 255;
      }

      const wx = vx * VOXEL_SIZE;
      const wy = vy * VOXEL_SIZE;
      const wz = vz * VOXEL_SIZE;
      const hScale = useOccHeights && occ < 255 && !isOpaqueAt(vx, vy + 1, vz)
        ? Math.max(0.05, occ / 255)
        : 1.0;
      const clampedMat = mat < MATERIAL_COLORS_COUNT ? mat : 2;

      for (let f = 0; f < VOXEL_FACE_DIRS.length; f++) {
        const face = VOXEL_FACE_DIRS[f];
        if (isOpaqueAt(vx + face.dx, vy + face.dy, vz + face.dz)) continue;
        if (vertexCount + 6 > maxVerts) {
          truncated = true;
          break;
        }
        const cr = r * face.shade;
        const cg = g * face.shade;
        const cb = b * face.shade;
        for (let k = 0; k < 6; k++) {
          const v = face.verts[k];
          posArr.push(
            wx + v[0] * VOXEL_SIZE,
            wy + v[1] * hScale * VOXEL_SIZE,
            wz + v[2] * VOXEL_SIZE,
          );
          normArr.push(face.dx, face.dy, face.dz);
          colArr.push(cr, cg, cb);
        }
        faceMatArr.push(clampedMat);
        vertexCount += 6;
      }
    }
  }

  return {
    positions: new Float32Array(posArr),
    normals: new Float32Array(normArr),
    colors: new Float32Array(colArr),
    faceMaterials: new Uint8Array(faceMatArr),
    vertexCount,
    truncated,
  };
}
