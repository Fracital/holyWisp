// Binary RBXL Terrain.SmoothGrid (v5) voxel decoder for Roblox Studio web shell.
// Decodes <roblox!> INST/PROP chunks (raw, LZ4, or optional Zstd callback) and populates
// StudioTerrainEngine with decoded surface heights, materials, and sea level.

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

// Roblox SmoothGrid v5 material index (0..22) -> material name matching TERRAIN_MATERIALS.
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

const ENGINE_MAT_ID_BY_NAME = new Map<string, number>();
for (const mat of TERRAIN_MATERIALS) {
  ENGINE_MAT_ID_BY_NAME.set(mat.name.toLowerCase(), mat.id);
}

// Map SmoothGrid v5 material ID (0..22) to StudioTerrainEngine material index (0..17).
const SMOOTH_MAT_TO_ENGINE = new Uint8Array(64);
const SMOOTH_MAT_FALLBACKS: ReadonlyArray<readonly [number, string]> = [
  [2, 'Grass'],
  [3, 'Slate'],
  [4, 'Rock'], // Concrete
  [5, 'Sandstone'], // Brick
  [6, 'Sand'],
  [7, 'Ground'], // WoodPlanks
  [8, 'Rock'],
  [9, 'Glacier'],
  [10, 'Snow'],
  [11, 'Sandstone'],
  [12, 'Mud'],
  [13, 'Basalt'],
  [14, 'Ground'],
  [15, 'CrackedLava'],
  [16, 'Asphalt'],
  [17, 'Cobblestone'],
  [18, 'Ice'],
  [19, 'LeafyGrass'],
  [20, 'Snow'], // Salt
  [21, 'Limestone'],
  [22, 'Asphalt'], // Pavement
];
for (const [rbxlId, engineName] of SMOOTH_MAT_FALLBACKS) {
  const id = ENGINE_MAT_ID_BY_NAME.get(engineName.toLowerCase());
  SMOOTH_MAT_TO_ENGINE[rbxlId] = id !== undefined ? id : 0;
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

function matchesMagic(bytes: Uint8Array): boolean {
  if (bytes.length < 32) return false;
  for (let i = 0; i < RBXL_MAGIC.length; i++) {
    if (bytes[i] !== RBXL_MAGIC[i]) return false;
  }
  return true;
}

function asciiEquals(buf: Uint8Array, off: number, len: number, target: string): boolean {
  if (len !== target.length || off + len > buf.length) return false;
  for (let i = 0; i < len; i++) {
    if (buf[off + i] !== target.charCodeAt(i)) return false;
  }
  return true;
}

export function lz4BlockDecompress(src: Uint8Array, uncompressedLength: number): Uint8Array | null {
  if (uncompressedLength < 0 || uncompressedLength > 256 * 1024 * 1024) return null;
  const out = new Uint8Array(uncompressedLength);
  let si = 0;
  let di = 0;
  const sLen = src.length;
  while (si < sLen && di < uncompressedLength) {
    const token = src[si++];
    let litLen = token >>> 4;
    if (litLen === 15) {
      let b = 255;
      while (b === 255 && si < sLen) {
        b = src[si++];
        litLen += b;
      }
    }
    if (si + litLen > sLen || di + litLen > uncompressedLength) {
      return null;
    }
    out.set(src.subarray(si, si + litLen), di);
    si += litLen;
    di += litLen;
    if (di >= uncompressedLength || si >= sLen) break;

    if (si + 2 > sLen) return null;
    const dist = src[si] | (src[si + 1] << 8);
    si += 2;
    if (dist === 0 || dist > di) return null;

    let matchLen = (token & 0x0f) + 4;
    if ((token & 0x0f) === 15) {
      let b = 255;
      while (b === 255 && si < sLen) {
        b = src[si++];
        matchLen += b;
      }
    }
    if (di + matchLen > uncompressedLength) {
      matchLen = uncompressedLength - di;
    }
    let copyPos = di - dist;
    for (let k = 0; k < matchLen; k++) {
      out[di++] = out[copyPos++];
    }
  }
  return di === uncompressedLength ? out : null;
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

/**
 * Extracts the raw Terrain.SmoothGrid byte blob from a binary <roblox!> RBXL file.
 */
export function extractSmoothGridFromRbxl(
  bytes: Uint8Array,
  options?: LoadTerrainFromRbxlOptions,
): Uint8Array | null {
  if (!matchesMagic(bytes)) return null;
  const zstdDecompress = options?.zstdDecompress;
  let off = 32;
  let terrainClassId = -1;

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
      if (!raw || raw.length < 8) continue;
      const cid = readU32LE(raw, 0);
      const nameLen = readU32LE(raw, 4);
      if (asciiEquals(raw, 8, nameLen, 'Terrain')) {
        terrainClassId = cid;
      }
      continue;
    }

    // PROP
    if (c0 === 0x50 && c1 === 0x52 && c2 === 0x4f && c3 === 0x50) {
      // Skip tiny props quickly; SmoothGrid is always > 16 bytes uncompressed.
      if (uncompLen < 20) continue;
      const raw = decompressChunk(bytes, payloadStart, compLen, uncompLen, zstdDecompress);
      if (!raw || raw.length < 13) continue;
      const cid = readU32LE(raw, 0);
      if (terrainClassId >= 0 && cid !== terrainClassId) continue;
      const nameLen = readU32LE(raw, 4);
      if (!asciiEquals(raw, 8, nameLen, 'SmoothGrid')) continue;
      const typeByte = raw[8 + nameLen];
      if (typeByte !== 0x01) continue; // BinaryString
      const strOff = 9 + nameLen;
      if (strOff + 4 > raw.length) continue;
      const strLen = readU32LE(raw, strOff);
      const dataOff = strOff + 4;
      if (dataOff + strLen > raw.length) return null;
      return raw.subarray(dataOff, dataOff + strLen);
    }
  }
  return null;
}

const VOXEL_SIZE = 4;
const CHUNK_DIM = 32;
const CHUNK_VOLUME = CHUNK_DIM * CHUNK_DIM * CHUNK_DIM; // 32768
const CHUNK_LAYER = CHUNK_DIM * CHUNK_DIM; // 1024

/**
 * Decodes Roblox Terrain.SmoothGrid v5 bytes and writes surface heights and materials
 * into a StudioTerrainEngine (97x97 vertices spanning [-192, 192] studs at 4-stud step).
 */
export function loadTerrainFromRbxl(
  bytes: Uint8Array,
  terrainEngine: StudioTerrainEngine,
  options?: LoadTerrainFromRbxlOptions,
): TerrainRbxlResult {
  const sg = extractSmoothGridFromRbxl(bytes, options);
  if (!sg || sg.length < 16 || sg[0] !== 0x01 || sg[1] !== 0x05) {
    return { regions: 0, voxels: 0, seaLevel: null };
  }

  const samples = terrainEngine.samplesPerSide; // 97
  const halfSize = terrainEngine.halfSize; // 192
  const cellSize = terrainEngine.cellSize; // 4
  const maxVoxelIdx = Math.round(halfSize / cellSize); // 48
  const minVoxelIdx = -maxVoxelIdx; // -48
  const maxChunks = options?.maxChunks ?? 2048;

  const totalSamples = samples * samples;
  const heights = new Float32Array(totalSamples);
  const materials = new Uint8Array(totalSamples);
  const filled = new Uint8Array(totalSamples);

  let off = 2;
  let cx = 0;
  let cy = 0;
  let cz = 0;
  let regions = 0;
  let voxels = 0;

  let minX = Infinity;
  let maxX = -Infinity;
  let minY = Infinity;
  let maxY = -Infinity;
  let minZ = Infinity;
  let maxZ = -Infinity;

  let waterCount = 0;
  let maxWaterY = -Infinity;

  while (off + 12 <= sg.length && regions < maxChunks) {
    // 12-byte SOA byte-interleaved signed int32 BE chunk coordinate deltas.
    const dx = readI32BE4(sg[off], sg[off + 3], sg[off + 6], sg[off + 9]);
    const dy = readI32BE4(sg[off + 1], sg[off + 4], sg[off + 7], sg[off + 10]);
    const dz = readI32BE4(sg[off + 2], sg[off + 5], sg[off + 8], sg[off + 11]);
    off += 12;
    cx += dx;
    cy += dy;
    cz += dz;

    const baseVx = cx * CHUNK_DIM;
    const baseVy = cy * CHUNK_DIM;
    const baseVz = cz * CHUNK_DIM;
    const chunkInGrid =
      baseVx + CHUNK_DIM - 1 >= minVoxelIdx &&
      baseVx <= maxVoxelIdx &&
      baseVz + CHUNK_DIM - 1 >= minVoxelIdx &&
      baseVz <= maxVoxelIdx;

    let idx = 0;
    let chunkHasSolid = false;
    while (idx < CHUNK_VOLUME && off < sg.length) {
      const b = sg[off++];
      const mat = b & 0x3f;
      let occ = 255;
      if (b & 0x40) {
        if (off >= sg.length) break;
        occ = sg[off++];
      }
      let run = 1;
      if (b & 0x80) {
        if (off >= sg.length) break;
        const r = sg[off++];
        // SmoothGrid v5: when both hasOcc (0x40) and hasRun (0x80) are set and r == 0,
        // one trailing solid/extra byte follows and the run length is 1 voxel.
        if ((b & 0x40) !== 0 && r === 0) {
          if (off >= sg.length) break;
          off++;
          run = 1;
        } else {
          run = r + 1;
        }
      }

      if (mat !== 0 && occ > 0) {
        chunkHasSolid = true;
        voxels += run;
        if (chunkInGrid) {
          const endIdx = Math.min(CHUNK_VOLUME, idx + run);
          const occFrac = occ / 255;
          let cur = idx;
          while (cur < endIdx) {
            const ly = cur >>> 10;
            const rem = cur & (CHUNK_LAYER - 1);
            const lz = rem >>> 5;
            const lx = rem & (CHUNK_DIM - 1);
            const step = Math.min(CHUNK_DIM - lx, endIdx - cur);
            const vz = baseVz + lz;
            if (vz >= minVoxelIdx && vz <= maxVoxelIdx) {
              const vy = baseVy + ly;
              const topY = (vy + occFrac - 0.5) * VOXEL_SIZE;
              if (mat === 1) {
                if (topY > maxWaterY) maxWaterY = topY;
                waterCount += step;
              } else {
                const gz = vz + maxVoxelIdx;
                const rowBase = gz * samples;
                const engMat = SMOOTH_MAT_TO_ENGINE[mat];
                const startVx = baseVx + lx;
                const kStart = Math.max(0, minVoxelIdx - startVx);
                const kEnd = Math.min(step, maxVoxelIdx - startVx + 1);
                for (let k = kStart; k < kEnd; k++) {
                  const gx = startVx + k + maxVoxelIdx;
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
      }
      idx += run;
    }

    if (idx !== CHUNK_VOLUME) break;
    if (chunkHasSolid) {
      const wx0 = baseVx * VOXEL_SIZE;
      const wx1 = (baseVx + CHUNK_DIM) * VOXEL_SIZE;
      const wy0 = baseVy * VOXEL_SIZE;
      const wy1 = (baseVy + CHUNK_DIM) * VOXEL_SIZE;
      const wz0 = baseVz * VOXEL_SIZE;
      const wz1 = (baseVz + CHUNK_DIM) * VOXEL_SIZE;
      if (wx0 < minX) minX = wx0;
      if (wx1 > maxX) maxX = wx1;
      if (wy0 < minY) minY = wy0;
      if (wy1 > maxY) maxY = wy1;
      if (wz0 < minZ) minZ = wz0;
      if (wz1 > maxZ) maxZ = wz1;
    }
    regions++;
  }

  if (regions === 0 || voxels === 0) {
    return { regions, voxels, seaLevel: null };
  }

  const seaLevel = waterCount > 0 && Number.isFinite(maxWaterY) ? maxWaterY : null;
  terrainEngine.restore({
    heights,
    materials,
    seaLevel,
    hasTerrain: true,
  });

  const bounds: TerrainRbxlBounds | undefined = Number.isFinite(minX)
    ? { minX, maxX, minY, maxY, minZ, maxZ }
    : undefined;
  return { regions, voxels, bounds, seaLevel };
}
