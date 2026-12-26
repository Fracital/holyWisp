// Heightfield terrain engine for Roblox Studio 0.578 (/studio).
// Manages a 96x96 cell grid (97x97 vertices) at 4-stud spacing (384x384 studs centered at 0, 0).

export type TerrainBrushTool =
  | 'add'
  | 'subtract'
  | 'grow'
  | 'erode'
  | 'smooth'
  | 'flatten'
  | 'paint'
  | 'seaLevel';

export type TerrainBrushShape = 'sphere' | 'box' | 'cylinder';

export interface TerrainMaterialDef {
  id: number;
  name: string;
  color: [number, number, number];
}

// 23 authentic Roblox Studio 0.578 terrain materials (normalized RGB [0..1]).
// Existing valid IDs (0..9, 11..17) are preserved so SmoothGrid decoding stays consistent.
export const TERRAIN_MATERIALS: TerrainMaterialDef[] = [
  { id: 0, name: 'Grass', color: [106 / 255, 127 / 255, 63 / 255] },
  { id: 1, name: 'LeafyGrass', color: [115 / 255, 132 / 255, 74 / 255] },
  { id: 2, name: 'Ground', color: [102 / 255, 92 / 255, 59 / 255] },
  { id: 3, name: 'Mud', color: [58 / 255, 46 / 255, 36 / 255] },
  { id: 4, name: 'Sand', color: [143 / 255, 126 / 255, 95 / 255] },
  { id: 5, name: 'Sandstone', color: [137 / 255, 90 / 255, 71 / 255] },
  { id: 6, name: 'Rock', color: [102 / 255, 108 / 255, 111 / 255] },
  { id: 7, name: 'Slate', color: [69 / 255, 76 / 255, 82 / 255] },
  { id: 8, name: 'Basalt', color: [46 / 255, 46 / 255, 54 / 255] },
  { id: 9, name: 'Limestone', color: [206 / 255, 173 / 255, 148 / 255] },
  { id: 10, name: 'Brick', color: [138 / 255, 86 / 255, 62 / 255] },
  { id: 11, name: 'Asphalt', color: [80 / 255, 84 / 255, 84 / 255] },
  { id: 12, name: 'Snow', color: [195 / 255, 199 / 255, 218 / 255] },
  { id: 13, name: 'Glacier', color: [101 / 255, 176 / 255, 234 / 255] },
  { id: 14, name: 'Ice', color: [129 / 255, 194 / 255, 224 / 255] },
  { id: 15, name: 'CrackedLava', color: [232 / 255, 156 / 255, 74 / 255] },
  { id: 16, name: 'Water', color: [12 / 255, 84 / 255, 92 / 255] },
  { id: 17, name: 'Cobblestone', color: [136 / 255, 132 / 255, 124 / 255] },
  { id: 18, name: 'Concrete', color: [127 / 255, 132 / 255, 130 / 255] },
  { id: 19, name: 'WoodPlanks', color: [139 / 255, 109 / 255, 79 / 255] },
  { id: 20, name: 'Pavement', color: [148 / 255, 148 / 255, 140 / 255] },
  { id: 21, name: 'Salt', color: [198 / 255, 189 / 255, 181 / 255] },
  { id: 22, name: 'Air', color: [0, 0, 0] },
];

export interface TerrainGenerateOpts {
  seed: number;
  size?: number;
  posX?: number;
  posY?: number;
  posZ?: number;
  sizeX?: number;
  sizeY?: number;
  sizeZ?: number;
  biomeSize?: number;
  caves?: boolean;
  biomes: string[];
  amplitude?: number;
  seaLevel?: number;
}

export interface TerrainHeightmapPixels {
  width: number;
  height: number;
  data: Uint8ClampedArray | Uint8Array;
}

export interface TerrainImportHeightmapOpts {
  posX?: number;
  posY?: number;
  posZ?: number;
  sizeX?: number;
  sizeY?: number;
  sizeZ?: number;
  material?: string;
  colormap?: File | Blob | ArrayBuffer | TerrainHeightmapPixels;
  heightData?: TerrainHeightmapPixels;
  minHeight?: number;
  maxHeight?: number;
}

export interface TerrainSnapshot {
  heights: Float32Array;
  materials: Uint8Array;
  seaLevel: number | null;
  hasTerrain: boolean;
  mask?: Uint8Array;
  originX?: number;
  originZ?: number;
  cellSize?: number;
}

export interface TerrainExportBlock {
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
  r: number;
  g: number;
  b: number;
  canCollide: boolean;
  transparency: number;
}

export interface TerrainApplyBrushOpts {
  tool: TerrainBrushTool;
  wx: number;
  wz: number;
  radius: number;
  strength: number;
  shape: TerrainBrushShape;
  material: string;
  targetY?: number;
}

export interface TerrainMeshData {
  positions: Float32Array;
  normals: Float32Array;
  colors: Float32Array;
  vertexCount: number;
}

function clamp(v: number, lo: number, hi: number): number {
  return Math.max(lo, Math.min(hi, v));
}

function smoothstep(t: number): number {
  return t * t * (3 - 2 * t);
}

function lerp(a: number, b: number, t: number): number {
  return a + (b - a) * t;
}

function hash2i(ix: number, iz: number, seed: number): number {
  let h = (Math.imul(ix, 374761393) + Math.imul(iz, 668265263) + Math.imul(seed | 0, 1442695041)) | 0;
  h = Math.imul(h ^ (h >>> 13), 1274126177) | 0;
  h = h ^ (h >>> 16);
  return (h >>> 0) / 4294967296;
}

function valueNoise2D(x: number, z: number, seed: number): number {
  const ix = Math.floor(x);
  const iz = Math.floor(z);
  const fx = smoothstep(x - ix);
  const fz = smoothstep(z - iz);
  const n00 = hash2i(ix, iz, seed);
  const n10 = hash2i(ix + 1, iz, seed);
  const n01 = hash2i(ix, iz + 1, seed);
  const n11 = hash2i(ix + 1, iz + 1, seed);
  return lerp(lerp(n00, n10, fx), lerp(n01, n11, fx), fz);
}

function fbm2D(x: number, z: number, seed: number, octaves = 4): number {
  let sum = 0;
  let amp = 0.5;
  let freq = 1;
  let norm = 0;
  for (let i = 0; i < octaves; i++) {
    sum += amp * valueNoise2D(x * freq, z * freq, seed + i * 1013);
    norm += amp;
    amp *= 0.5;
    freq *= 2.02;
  }
  return norm > 0 ? sum / norm : 0;
}

function ridgedFbm2D(x: number, z: number, seed: number, octaves = 4): number {
  let sum = 0;
  let amp = 0.5;
  let freq = 1;
  let norm = 0;
  for (let i = 0; i < octaves; i++) {
    const n = valueNoise2D(x * freq, z * freq, seed + i * 1973);
    const r = 1 - Math.abs(n * 2 - 1);
    sum += amp * r * r;
    norm += amp;
    amp *= 0.5;
    freq *= 2.05;
  }
  return norm > 0 ? sum / norm : 0;
}

function hash3i(ix: number, iy: number, iz: number, seed: number): number {
  let h = (
    Math.imul(ix, 374761393) +
    Math.imul(iy, 2246822519) +
    Math.imul(iz, 668265263) +
    Math.imul(seed | 0, 1442695041)
  ) | 0;
  h = Math.imul(h ^ (h >>> 13), 1274126177) | 0;
  h = h ^ (h >>> 16);
  return (h >>> 0) / 4294967296;
}

function valueNoise3D(x: number, y: number, z: number, seed: number): number {
  const ix = Math.floor(x);
  const iy = Math.floor(y);
  const iz = Math.floor(z);
  const fx = smoothstep(x - ix);
  const fy = smoothstep(y - iy);
  const fz = smoothstep(z - iz);
  const c000 = hash3i(ix, iy, iz, seed);
  const c100 = hash3i(ix + 1, iy, iz, seed);
  const c010 = hash3i(ix, iy + 1, iz, seed);
  const c110 = hash3i(ix + 1, iy + 1, iz, seed);
  const c001 = hash3i(ix, iy, iz + 1, seed);
  const c101 = hash3i(ix + 1, iy, iz + 1, seed);
  const c011 = hash3i(ix, iy + 1, iz + 1, seed);
  const c111 = hash3i(ix + 1, iy + 1, iz + 1, seed);
  const x00 = lerp(c000, c100, fx);
  const x10 = lerp(c010, c110, fx);
  const x01 = lerp(c001, c101, fx);
  const x11 = lerp(c011, c111, fx);
  const y0 = lerp(x00, x10, fy);
  const y1 = lerp(x01, x11, fy);
  return lerp(y0, y1, fz);
}

function fbm3D(x: number, y: number, z: number, seed: number, octaves = 3): number {
  let sum = 0;
  let amp = 0.5;
  let freq = 1;
  let norm = 0;
  for (let i = 0; i < octaves; i++) {
    sum += amp * valueNoise3D(x * freq, y * freq, z * freq, seed + i * 1307);
    norm += amp;
    amp *= 0.5;
    freq *= 2.03;
  }
  return norm > 0 ? sum / norm : 0;
}

function closestMaterialId(r: number, g: number, b: number): number {
  const rn = r / 255;
  const gn = g / 255;
  const bn = b / 255;
  let bestId = 0;
  let bestDist = Infinity;
  for (const mat of TERRAIN_MATERIALS) {
    if (mat.id === MAT_AIR) continue;
    const dr = rn - mat.color[0];
    const dg = gn - mat.color[1];
    const db = bn - mat.color[2];
    const d = dr * dr + dg * dg + db * db;
    if (d < bestDist) {
      bestDist = d;
      bestId = mat.id;
    }
  }
  return bestId;
}

async function decodeImagePixels(
  input: File | Blob | ArrayBuffer | TerrainHeightmapPixels,
): Promise<TerrainHeightmapPixels | null> {
  if (
    input &&
    typeof input === 'object' &&
    'width' in input &&
    'height' in input &&
    'data' in input
  ) {
    const px = input as TerrainHeightmapPixels;
    if (px.width > 0 && px.height > 0 && px.data && px.data.length >= px.width * px.height * 4) {
      return px;
    }
    return null;
  }

  let blob: Blob;
  if (input instanceof ArrayBuffer) {
    blob = new Blob([input]);
  } else if (typeof Blob !== 'undefined' && input instanceof Blob) {
    blob = input;
  } else {
    return null;
  }

  if (typeof createImageBitmap === 'function' && typeof OffscreenCanvas === 'function') {
    const bitmap = await createImageBitmap(blob);
    try {
      const w = bitmap.width;
      const h = bitmap.height;
      const canvas = new OffscreenCanvas(w, h);
      const ctx = canvas.getContext('2d');
      if (!ctx) return null;
      ctx.drawImage(bitmap, 0, 0);
      const img = ctx.getImageData(0, 0, w, h);
      return { width: w, height: h, data: img.data };
    } finally {
      bitmap.close?.();
    }
  }

  if (typeof document !== 'undefined' && typeof Image !== 'undefined' && typeof URL !== 'undefined') {
    const url = URL.createObjectURL(blob);
    try {
      const img = await new Promise<HTMLImageElement>((resolve, reject) => {
        const el = new Image();
        el.onload = () => resolve(el);
        el.onerror = () => reject(new Error('Failed to decode heightmap image'));
        el.src = url;
      });
      const w = img.naturalWidth || img.width;
      const h = img.naturalHeight || img.height;
      const canvas = document.createElement('canvas');
      canvas.width = w;
      canvas.height = h;
      const ctx = canvas.getContext('2d');
      if (!ctx) return null;
      ctx.drawImage(img, 0, 0);
      const data = ctx.getImageData(0, 0, w, h);
      return { width: w, height: h, data: data.data };
    } finally {
      URL.revokeObjectURL(url);
    }
  }

  return null;
}

function pickHeightmapFile(): Promise<File | null> {
  if (typeof document === 'undefined') return Promise.resolve(null);
  return new Promise((resolve) => {
    const input = document.createElement('input');
    input.type = 'file';
    input.accept = 'image/png,image/jpeg,image/webp,image/bmp';
    input.style.display = 'none';
    const cleanup = () => {
      input.remove();
    };
    input.addEventListener('change', () => {
      const file = input.files && input.files.length > 0 ? input.files[0] : null;
      cleanup();
      resolve(file);
    });
    input.addEventListener('cancel', () => {
      cleanup();
      resolve(null);
    });
    document.body.appendChild(input);
    input.click();
  });
}

const MATERIAL_BY_NAME = new Map<string, number>();
for (const mat of TERRAIN_MATERIALS) {
  MATERIAL_BY_NAME.set(mat.name.toLowerCase(), mat.id);
}

const MAT_GRASS = 0;
const MAT_LEAFY_GRASS = 1;
const MAT_GROUND = 2;
const MAT_MUD = 3;
const MAT_SAND = 4;
const MAT_SANDSTONE = 5;
const MAT_ROCK = 6;
const MAT_SLATE = 7;
const MAT_BASALT = 8;
const MAT_LIMESTONE = 9;
const MAT_SNOW = 12;
const MAT_GLACIER = 13;
const MAT_ICE = 14;
const MAT_CRACKED_LAVA = 15;
const MAT_AIR = 22;

export class StudioTerrainEngine {
  readonly gridSize = 96;
  cellSize = 4;
  worldSize = 384;
  halfSize = 192;
  originX = -192;
  originZ = -192;
  readonly samplesPerSide = 97;

  hasTerrain = false;
  version = 0;
  seaLevel: number | null = null;

  private heights: Float32Array;
  private materials: Uint8Array;
  private mask: Uint8Array;
  private scratchHeights: Float32Array;

  constructor() {
    const total = this.samplesPerSide * this.samplesPerSide;
    this.heights = new Float32Array(total);
    this.materials = new Uint8Array(total);
    this.mask = new Uint8Array(total);
    this.scratchHeights = new Float32Array(total);
  }

  private idx(gx: number, gz: number): number {
    return gz * this.samplesPerSide + gx;
  }

  private getMaterialIndex(name: string): number {
    const key = String(name || 'Grass').trim().toLowerCase();
    const id = MATERIAL_BY_NAME.get(key);
    return id !== undefined ? id : MAT_GRASS;
  }

  private worldToGrid(wx: number, wz: number): { gx: number; gz: number } {
    return {
      gx: (wx - this.originX) / this.cellSize,
      gz: (wz - this.originZ) / this.cellSize,
    };
  }

  private gridToWorld(gx: number, gz: number): { wx: number; wz: number } {
    return {
      wx: this.originX + gx * this.cellSize,
      wz: this.originZ + gz * this.cellSize,
    };
  }

  getHeightAtWorld(wx: number, wz: number): number {
    if (!this.hasTerrain) return 0;
    const { gx, gz } = this.worldToGrid(wx, wz);
    const maxI = this.gridSize;
    const cx = clamp(gx, 0, maxI);
    const cz = clamp(gz, 0, maxI);
    const x0 = Math.min(maxI - 1, Math.floor(cx));
    const z0 = Math.min(maxI - 1, Math.floor(cz));
    const tx = cx - x0;
    const tz = cz - z0;
    const h00 = this.heights[this.idx(x0, z0)];
    const h10 = this.heights[this.idx(x0 + 1, z0)];
    const h01 = this.heights[this.idx(x0, z0 + 1)];
    const h11 = this.heights[this.idx(x0 + 1, z0 + 1)];
    return lerp(lerp(h00, h10, tx), lerp(h01, h11, tx), tz);
  }

  generate(opts: TerrainGenerateOpts): void {
    this.cellSize = 4;
    this.worldSize = this.gridSize * this.cellSize;
    this.halfSize = this.worldSize * 0.5;

    const posX = Number.isFinite(opts.posX) ? (opts.posX as number) : 0;
    const posY = Number.isFinite(opts.posY) ? (opts.posY as number) : 0;
    const posZ = Number.isFinite(opts.posZ) ? (opts.posZ as number) : 0;
    this.originX = posX - this.halfSize;
    this.originZ = posZ - this.halfSize;

    const seed = Number.isFinite(opts.seed) ? Math.floor(opts.seed) : 1337;
    const hasSizeX = Number.isFinite(opts.sizeX) && (opts.sizeX as number) > 0;
    const hasSizeZ = Number.isFinite(opts.sizeZ) && (opts.sizeZ as number) > 0;
    const fallbackSize =
      Number.isFinite(opts.size) && (opts.size as number) > 0
        ? clamp(opts.size as number, 32, this.worldSize)
        : this.worldSize;
    const activeSizeX = hasSizeX ? clamp(opts.sizeX as number, 32, this.worldSize) : fallbackSize;
    const activeSizeZ = hasSizeZ ? clamp(opts.sizeZ as number, 32, this.worldSize) : fallbackSize;
    const activeHalfX = activeSizeX * 0.5;
    const activeHalfZ = activeSizeZ * 0.5;

    const amplitude =
      Number.isFinite(opts.amplitude) && (opts.amplitude as number) > 0
        ? (opts.amplitude as number)
        : Number.isFinite(opts.sizeY) && (opts.sizeY as number) > 0
          ? Math.max(8, (opts.sizeY as number) * 0.45)
          : 28;
    const biomeSize =
      Number.isFinite(opts.biomeSize) && (opts.biomeSize as number) > 0
        ? clamp(opts.biomeSize as number, 16, 512)
        : 100;
    const biomeFreqScale = 100 / biomeSize;
    const featureFreqScale = clamp(biomeFreqScale, 0.25, 4.0);
    const carveCaves = Boolean(opts.caves);

    const rawBiomes = Array.isArray(opts.biomes) && opts.biomes.length > 0 ? opts.biomes : ['Plains', 'Hills'];
    const biomeSet = new Set(rawBiomes.map((b) => b.trim().toLowerCase()));

    const hasWater = biomeSet.has('water');
    const selected = rawBiomes.map((b) => b.trim().toLowerCase()).filter((b) => b !== 'water');
    const effectiveBiomes = selected.length > 0 ? selected : ['plains'];
    const waterLevel = Number.isFinite(opts.seaLevel) ? (opts.seaLevel as number) : posY;

    const sampleBiome = (biome: string, wx: number, wz: number): { h: number; mat: number } => {
      const nx = wx * 0.01 * featureFreqScale;
      const nz = wz * 0.01 * featureFreqScale;
      switch (biome) {
        case 'plains': {
          const n = fbm2D(nx * 0.9, nz * 0.9, seed + 11, 3);
          const h = (n - 0.35) * amplitude * 0.32 + 1.5;
          const mat = n > 0.62 ? MAT_LEAFY_GRASS : MAT_GRASS;
          return { h, mat };
        }
        case 'dunes': {
          const warp = fbm2D(nx * 0.8, nz * 0.8, seed + 23, 2) * 1.4;
          const wave = Math.sin((wx * 0.045 * featureFreqScale + warp) * 1.6) * 0.5 + 0.5;
          const n = fbm2D(nx * 1.2, nz * 1.2, seed + 29, 3);
          const h = (wave * 0.65 + n * 0.35) * amplitude * 0.55;
          const mat = n > 0.72 ? MAT_SANDSTONE : MAT_SAND;
          return { h, mat };
        }
        case 'hills': {
          const n = fbm2D(nx * 1.35, nz * 1.35, seed + 41, 4);
          const h = (n - 0.25) * amplitude * 0.85;
          const mat = h > amplitude * 0.42 ? MAT_ROCK : n > 0.56 ? MAT_LEAFY_GRASS : MAT_GRASS;
          return { h, mat };
        }
        case 'mountains': {
          const r = ridgedFbm2D(nx * 1.25, nz * 1.25, seed + 59, 4);
          const n = fbm2D(nx * 0.9, nz * 0.9, seed + 67, 3);
          const h = (r * 0.78 + n * 0.22) * amplitude * 1.65 - 2;
          let mat = MAT_ROCK;
          if (h > amplitude * 0.95) mat = MAT_SNOW;
          else if (h > amplitude * 0.52) mat = MAT_SLATE;
          else if (h < amplitude * 0.16) mat = MAT_GRASS;
          return { h, mat };
        }
        case 'canyons': {
          const base = fbm2D(nx * 1.15, nz * 1.15, seed + 83, 4);
          const terrace = Math.floor(base * 5.0) / 5.0;
          const blend = lerp(base, terrace, 0.7);
          const channel = ridgedFbm2D(nx * 0.85, nz * 0.85, seed + 89, 3);
          const h = (blend * 0.8 - channel * 0.45) * amplitude * 1.15 + 6;
          const mat = h > amplitude * 0.48 ? MAT_SANDSTONE : h > amplitude * 0.2 ? MAT_LIMESTONE : MAT_GROUND;
          return { h, mat };
        }
        case 'lavascape': {
          const r = ridgedFbm2D(nx * 1.3, nz * 1.3, seed + 101, 4);
          const crack = fbm2D(nx * 2.2, nz * 2.2, seed + 109, 3);
          const h = (r * 0.85 - 0.15) * amplitude * 1.05;
          let mat = MAT_BASALT;
          if (h < amplitude * 0.08 && crack > 0.42) mat = MAT_CRACKED_LAVA;
          else if (h > amplitude * 0.45) mat = MAT_SLATE;
          return { h, mat };
        }
        case 'arctic': {
          const r = ridgedFbm2D(nx * 1.05, nz * 1.05, seed + 127, 4);
          const n = fbm2D(nx * 0.8, nz * 0.8, seed + 131, 3);
          const h = (r * 0.55 + n * 0.45) * amplitude * 0.9;
          let mat = MAT_SNOW;
          if (h < amplitude * 0.18) mat = MAT_ICE;
          else if (h > amplitude * 0.58) mat = MAT_GLACIER;
          return { h, mat };
        }
        default: {
          const n = fbm2D(nx, nz, seed + 151, 3);
          return { h: n * amplitude * 0.4, mat: MAT_GRASS };
        }
      }
    };

    const s = this.samplesPerSide;
    for (let gz = 0; gz < s; gz++) {
      for (let gx = 0; gx < s; gx++) {
        const { wx, wz } = this.gridToWorld(gx, gz);
        const rx = wx - posX;
        const rz = wz - posZ;
        const i = this.idx(gx, gz);
        if (Math.abs(rx) > activeHalfX || Math.abs(rz) > activeHalfZ) {
          this.heights[i] = posY;
          this.materials[i] = MAT_GRASS;
          this.mask[i] = 0;
          continue;
        }
        let h = 0;
        let mat = MAT_GRASS;
        if (effectiveBiomes.length === 1) {
          const res = sampleBiome(effectiveBiomes[0], wx, wz);
          h = res.h;
          mat = res.mat;
        } else {
          // Smoothly blend across multiple selected biomes using low-frequency selector noise.
          const sel = fbm2D(wx * 0.0055 * biomeFreqScale, wz * 0.0055 * biomeFreqScale, seed + 997, 2);
          const pos = clamp(sel, 0, 0.9999) * effectiveBiomes.length;
          const b0 = Math.floor(pos);
          const b1 = Math.min(effectiveBiomes.length - 1, b0 + 1);
          const t = smoothstep(pos - b0);
          const r0 = sampleBiome(effectiveBiomes[b0], wx, wz);
          const r1 = sampleBiome(effectiveBiomes[b1], wx, wz);
          h = lerp(r0.h, r1.h, t);
          mat = t < 0.5 ? r0.mat : r1.mat;
        }

        h += posY;

        // Taper edges down into a water basin when Water biome is enabled.
        if (hasWater) {
          const edgeDist = Math.max(
            Math.abs(rx) / Math.max(1, activeHalfX),
            Math.abs(rz) / Math.max(1, activeHalfZ),
          );
          if (edgeDist > 0.72) {
            const sink = smoothstep((edgeDist - 0.72) / 0.28);
            h = lerp(h, posY - 10, sink * 0.85);
          } else {
            h -= 3.5;
          }
          if (h < waterLevel + 1.2 && mat !== MAT_CRACKED_LAVA && mat !== MAT_ICE) {
            mat = h < waterLevel - 2.5 ? MAT_MUD : MAT_SAND;
          }
        }

        // Smoothly flatten a clearing around spawn/camera (0, 0) so the Baseplate
        // and default camera view never sit inside a dark terrain underside.
        const distFromOrigin = Math.hypot(wx, wz);
        if (distFromOrigin < 34) {
          const tClear = smoothstep(clamp((distFromOrigin - 18) / 16, 0, 1));
          const clearingH = posY - 1.2;
          h = lerp(clearingH, h, tClear);
          if (tClear < 0.35 && mat !== MAT_SAND) {
            mat = MAT_GRASS;
          }
        }

        let cellMask = 1;
        // Carve 3D cavern tunnels using two orthogonal 3D noise fields.
        if (carveCaves && distFromOrigin > 28) {
          const cx = wx * 0.032;
          const cz = wz * 0.032;
          let minTunnel = 1.0;
          let bestDepth = 0;
          const probeCount = 3;
          for (let p = 0; p < probeCount; p++) {
            const depthFrac = (p + 1) / (probeCount + 1);
            const py = (h - depthFrac * amplitude * 0.65) * 0.045;
            const c1 = Math.abs(fbm3D(cx, py, cz, seed + 2011, 3) * 2 - 1);
            const c2 = Math.abs(fbm3D(cx + 31.7, py + 17.3, cz + 53.1, seed + 3019, 3) * 2 - 1);
            const tunnel = c1 + c2;
            if (tunnel < minTunnel) {
              minTunnel = tunnel;
              bestDepth = depthFrac;
            }
          }
          if (minTunnel < 0.16) {
            const strength = (0.16 - minTunnel) / 0.16;
            const carve = strength * amplitude * (0.45 + bestDepth * 0.55);
            h -= carve;
            mat = strength > 0.55 ? MAT_SLATE : MAT_ROCK;
            if (minTunnel < 0.065) {
              cellMask = 0;
            }
          }
        }

        // Keep generated terrain above the baseplate underside when caves are disabled.
        const floorY = posY - 2.0;
        if (!hasWater && !carveCaves && h < floorY) {
          h = floorY;
        }

        this.heights[i] = h;
        this.materials[i] = mat;
        this.mask[i] = cellMask;
      }
    }

    if (Number.isFinite(opts.seaLevel)) {
      this.seaLevel = opts.seaLevel as number;
    } else if (hasWater) {
      this.seaLevel = posY;
    } else {
      this.seaLevel = null;
    }

    this.hasTerrain = true;
    this.version++;
  }

  async importHeightmap(
    file?: File | Blob | ArrayBuffer,
    opts?: TerrainImportHeightmapOpts,
  ): Promise<boolean> {
    let source: File | Blob | ArrayBuffer | TerrainHeightmapPixels | null = null;
    if (opts?.heightData) {
      source = opts.heightData;
    } else if (file !== undefined) {
      source = file;
    } else {
      source = await pickHeightmapFile();
    }
    if (!source) return false;

    const hm = await decodeImagePixels(source);
    if (!hm || hm.width <= 0 || hm.height <= 0) return false;

    const cm = opts?.colormap ? await decodeImagePixels(opts.colormap) : null;

    this.cellSize = 4;
    this.worldSize = this.gridSize * this.cellSize;
    this.halfSize = this.worldSize * 0.5;

    const posX = Number.isFinite(opts?.posX) ? (opts!.posX as number) : 0;
    const posY = Number.isFinite(opts?.posY) ? (opts!.posY as number) : 0;
    const posZ = Number.isFinite(opts?.posZ) ? (opts!.posZ as number) : 0;
    this.originX = posX - this.halfSize;
    this.originZ = posZ - this.halfSize;

    const activeSizeX =
      Number.isFinite(opts?.sizeX) && (opts!.sizeX as number) > 0
        ? clamp(opts!.sizeX as number, 32, this.worldSize)
        : this.worldSize;
    const activeSizeZ =
      Number.isFinite(opts?.sizeZ) && (opts!.sizeZ as number) > 0
        ? clamp(opts!.sizeZ as number, 32, this.worldSize)
        : this.worldSize;
    const sizeY =
      Number.isFinite(opts?.sizeY) && (opts!.sizeY as number) > 0
        ? (opts!.sizeY as number)
        : 64;
    const minHeight = Number.isFinite(opts?.minHeight) ? (opts!.minHeight as number) : 0;
    const maxHeight = Number.isFinite(opts?.maxHeight) ? (opts!.maxHeight as number) : sizeY;
    const heightRange = maxHeight - minHeight;
    const activeHalfX = activeSizeX * 0.5;
    const activeHalfZ = activeSizeZ * 0.5;
    const defaultMat = this.getMaterialIndex(opts?.material ?? 'Grass');

    const sampleLuma = (u: number, v: number): { luma: number; alpha: number } => {
      const fx = clamp(u, 0, 1) * (hm.width - 1);
      const fy = clamp(v, 0, 1) * (hm.height - 1);
      const x0 = Math.floor(fx);
      const y0 = Math.floor(fy);
      const x1 = Math.min(hm.width - 1, x0 + 1);
      const y1 = Math.min(hm.height - 1, y0 + 1);
      const tx = fx - x0;
      const ty = fy - y0;
      const lumaAt = (px: number, py: number): number => {
        const o = (py * hm.width + px) * 4;
        return (0.299 * hm.data[o] + 0.587 * hm.data[o + 1] + 0.114 * hm.data[o + 2]) / 255;
      };
      const top = lerp(lumaAt(x0, y0), lumaAt(x1, y0), tx);
      const bot = lerp(lumaAt(x0, y1), lumaAt(x1, y1), tx);
      const ao = (Math.round(fy) * hm.width + Math.round(fx)) * 4 + 3;
      return { luma: lerp(top, bot, ty), alpha: hm.data[ao] };
    };

    const s = this.samplesPerSide;
    for (let gz = 0; gz < s; gz++) {
      for (let gx = 0; gx < s; gx++) {
        const { wx, wz } = this.gridToWorld(gx, gz);
        const rx = wx - posX;
        const rz = wz - posZ;
        const i = this.idx(gx, gz);
        if (Math.abs(rx) > activeHalfX || Math.abs(rz) > activeHalfZ) {
          this.heights[i] = posY;
          this.materials[i] = defaultMat;
          this.mask[i] = 0;
          continue;
        }
        const u = activeSizeX > 0 ? (rx + activeHalfX) / activeSizeX : 0;
        const v = activeSizeZ > 0 ? (rz + activeHalfZ) / activeSizeZ : 0;
        const sample = sampleLuma(u, v);
        if (sample.alpha < 16) {
          this.heights[i] = posY;
          this.materials[i] = MAT_AIR;
          this.mask[i] = 0;
          continue;
        }
        this.heights[i] = posY + minHeight + sample.luma * heightRange;
        if (cm) {
          const cx = Math.min(cm.width - 1, Math.round(clamp(u, 0, 1) * (cm.width - 1)));
          const cy = Math.min(cm.height - 1, Math.round(clamp(v, 0, 1) * (cm.height - 1)));
          const co = (cy * cm.width + cx) * 4;
          if (cm.data[co + 3] < 16) {
            this.materials[i] = MAT_AIR;
            this.mask[i] = 0;
            continue;
          }
          this.materials[i] = closestMaterialId(cm.data[co], cm.data[co + 1], cm.data[co + 2]);
        } else {
          this.materials[i] = defaultMat;
        }
        this.mask[i] = 1;
      }
    }

    this.hasTerrain = true;
    this.version++;
    return true;
  }

  applyBrush(opts: TerrainApplyBrushOpts): void {
    const radius = Math.max(this.cellSize, Number.isFinite(opts.radius) ? opts.radius : 12);
    const strength = clamp(Number.isFinite(opts.strength) ? opts.strength : 0.6, 0.01, 2.0);
    const matIdx = this.getMaterialIndex(opts.material);

    if (opts.tool === 'seaLevel') {
      this.seaLevel = Number.isFinite(opts.targetY)
        ? (opts.targetY as number)
        : this.getHeightAtWorld(opts.wx, opts.wz);
      this.hasTerrain = true;
      this.version++;
      return;
    }

    const minG = this.worldToGrid(opts.wx - radius, opts.wz - radius);
    const maxG = this.worldToGrid(opts.wx + radius, opts.wz + radius);
    const ix0 = Math.max(0, Math.floor(minG.gx));
    const ix1 = Math.min(this.gridSize, Math.ceil(maxG.gx));
    const iz0 = Math.max(0, Math.floor(minG.gz));
    const iz1 = Math.min(this.gridSize, Math.ceil(maxG.gz));
    if (ix0 > ix1 || iz0 > iz1) return;

    const flattenTarget = Number.isFinite(opts.targetY)
      ? (opts.targetY as number)
      : this.getHeightAtWorld(opts.wx, opts.wz);

    if (opts.tool === 'smooth' || opts.tool === 'erode') {
      this.scratchHeights.set(this.heights);
    }

    const heightStep = strength * 2.4;
    let changed = false;

    for (let gz = iz0; gz <= iz1; gz++) {
      for (let gx = ix0; gx <= ix1; gx++) {
        const { wx, wz } = this.gridToWorld(gx, gz);
        const dx = wx - opts.wx;
        const dz = wz - opts.wz;
        let normDist = 0;
        if (opts.shape === 'box') {
          normDist = Math.max(Math.abs(dx), Math.abs(dz)) / radius;
        } else {
          normDist = Math.hypot(dx, dz) / radius;
        }
        if (normDist > 1) continue;

        let falloff = 1;
        if (opts.shape === 'sphere') {
          falloff = Math.sqrt(Math.max(0, 1 - normDist * normDist));
        } else if (opts.shape === 'cylinder') {
          falloff = normDist < 0.85 ? 1 : (1 - normDist) / 0.15;
        } else {
          falloff = normDist < 0.8 ? 1 : (1 - normDist) / 0.2;
        }
        if (falloff <= 0) continue;

        const i = this.idx(gx, gz);
        const curH = this.heights[i];

        switch (opts.tool) {
          case 'add':
            this.heights[i] = curH + heightStep * falloff;
            this.materials[i] = matIdx;
            this.mask[i] = 1;
            changed = true;
            break;
          case 'subtract':
            this.heights[i] = curH - heightStep * falloff;
            changed = true;
            break;
          case 'grow': {
            const peak = Math.pow(falloff, 1.35);
            this.heights[i] = curH + heightStep * 0.72 * peak;
            if (falloff > 0.35) this.materials[i] = matIdx;
            this.mask[i] = 1;
            changed = true;
            break;
          }
          case 'erode': {
            const hL = this.scratchHeights[this.idx(Math.max(0, gx - 1), gz)];
            const hR = this.scratchHeights[this.idx(Math.min(this.gridSize, gx + 1), gz)];
            const hD = this.scratchHeights[this.idx(gx, Math.max(0, gz - 1))];
            const hU = this.scratchHeights[this.idx(gx, Math.min(this.gridSize, gz + 1))];
            const avg = (hL + hR + hD + hU) * 0.25;
            const localDiff = Math.max(0, curH - avg);
            this.heights[i] = curH - (heightStep * 0.4 + localDiff * 0.5 * strength) * falloff;
            changed = true;
            break;
          }
          case 'smooth': {
            let sum = 0;
            let count = 0;
            for (let oz = -1; oz <= 1; oz++) {
              const nz = clamp(gz + oz, 0, this.gridSize);
              for (let ox = -1; ox <= 1; ox++) {
                const nx = clamp(gx + ox, 0, this.gridSize);
                sum += this.scratchHeights[this.idx(nx, nz)];
                count++;
              }
            }
            const avg = count > 0 ? sum / count : curH;
            this.heights[i] = lerp(curH, avg, clamp(strength * falloff * 0.65, 0, 1));
            changed = true;
            break;
          }
          case 'flatten': {
            const blend = clamp(strength * falloff * 0.65, 0, 1);
            this.heights[i] = lerp(curH, flattenTarget, blend);
            if (falloff > 0.4) this.materials[i] = matIdx;
            this.mask[i] = 1;
            changed = true;
            break;
          }
          case 'paint':
            this.materials[i] = matIdx;
            changed = true;
            break;
        }
      }
    }

    if (changed) {
      this.hasTerrain = true;
      this.version++;
    }
  }

  fillRegion(minX: number, minZ: number, maxX: number, maxZ: number, height: number, material: string): void {
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const minG = this.worldToGrid(loX, loZ);
    const maxG = this.worldToGrid(hiX, hiZ);
    const ix0 = Math.max(0, Math.floor(minG.gx));
    const ix1 = Math.min(this.gridSize, Math.ceil(maxG.gx));
    const iz0 = Math.max(0, Math.floor(minG.gz));
    const iz1 = Math.min(this.gridSize, Math.ceil(maxG.gz));
    const matIdx = this.getMaterialIndex(material);
    const h = Number.isFinite(height) ? height : 0;

    for (let gz = iz0; gz <= iz1; gz++) {
      for (let gx = ix0; gx <= ix1; gx++) {
        const i = this.idx(gx, gz);
        this.heights[i] = h;
        this.materials[i] = matIdx;
        this.mask[i] = 1;
      }
    }
    this.hasTerrain = true;
    this.version++;
  }

  clearRegion(minX: number, minZ: number, maxX: number, maxZ: number): void {
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const minG = this.worldToGrid(loX, loZ);
    const maxG = this.worldToGrid(hiX, hiZ);
    const ix0 = Math.max(0, Math.floor(minG.gx));
    const ix1 = Math.min(this.gridSize, Math.ceil(maxG.gx));
    const iz0 = Math.max(0, Math.floor(minG.gz));
    const iz1 = Math.min(this.gridSize, Math.ceil(maxG.gz));
    if (ix0 > ix1 || iz0 > iz1) return;

    for (let gz = iz0; gz <= iz1; gz++) {
      for (let gx = ix0; gx <= ix1; gx++) {
        const i = this.idx(gx, gz);
        this.heights[i] = 0;
        this.mask[i] = 0;
      }
    }
    this.version++;
  }

  snapshot(): TerrainSnapshot {
    return {
      heights: new Float32Array(this.heights),
      materials: new Uint8Array(this.materials),
      seaLevel: this.seaLevel,
      hasTerrain: this.hasTerrain,
      mask: new Uint8Array(this.mask),
      originX: this.originX,
      originZ: this.originZ,
      cellSize: this.cellSize,
    };
  }

  restore(snap: TerrainSnapshot): void {
    this.heights.set(snap.heights);
    this.materials.set(snap.materials);
    if (snap.mask && snap.mask.length === this.mask.length) {
      this.mask.set(snap.mask);
    } else {
      this.mask.fill(snap.hasTerrain ? 1 : 0);
    }
    if (Number.isFinite(snap.cellSize) && (snap.cellSize as number) > 0) {
      this.cellSize = snap.cellSize as number;
    } else {
      this.cellSize = 4;
    }
    this.worldSize = this.gridSize * this.cellSize;
    this.halfSize = this.worldSize * 0.5;
    this.originX = Number.isFinite(snap.originX) ? (snap.originX as number) : -this.halfSize;
    this.originZ = Number.isFinite(snap.originZ) ? (snap.originZ as number) : -this.halfSize;
    this.seaLevel = snap.seaLevel;
    this.hasTerrain = snap.hasTerrain;
    this.version++;
  }

  exportTerrainBlocks(maxBlocks = 384): TerrainExportBlock[] {
    if (!this.hasTerrain) return [];
    const safeMax = Math.max(1, Math.floor(maxBlocks));
    const terrainCap = this.seaLevel !== null ? Math.max(0, safeMax - 1) : safeMax;
    const blocks: TerrainExportBlock[] = [];

    if (terrainCap > 0) {
      let stride = Math.max(1, Math.ceil(this.gridSize / Math.sqrt(terrainCap)));
      while (stride <= this.gridSize) {
        blocks.length = 0;
        let overflow = false;
        for (let gz0 = 0; gz0 < this.gridSize && !overflow; gz0 += stride) {
          const gz1 = Math.min(this.gridSize, gz0 + stride);
          const cellCountZ = gz1 - gz0;
          for (let gx0 = 0; gx0 < this.gridSize; gx0 += stride) {
            const gx1 = Math.min(this.gridSize, gx0 + stride);
            const cellCountX = gx1 - gx0;
            let sumH = 0;
            let count = 0;
            for (let gz = gz0; gz <= gz1; gz++) {
              for (let gx = gx0; gx <= gx1; gx++) {
                const i = this.idx(gx, gz);
                if (!this.mask[i]) continue;
                sumH += this.heights[i];
                count++;
              }
            }
            if (count === 0) continue;
            const avgH = sumH / count;
            // Skip flat zero and spawn clearing cells so exported parts never bury the Baseplate.
            if (avgH <= 0.25) continue;
            const cx = Math.min(this.gridSize, Math.floor((gx0 + gx1) * 0.5));
            const cz = Math.min(this.gridSize, Math.floor((gz0 + gz1) * 0.5));
            const mat = TERRAIN_MATERIALS[this.materials[this.idx(cx, cz)]] || TERRAIN_MATERIALS[0];
            const sx = cellCountX * this.cellSize;
            const sz = cellCountZ * this.cellSize;
            const sy = Math.max(1, avgH);
            blocks.push({
              x: this.originX + gx0 * this.cellSize + sx * 0.5,
              y: sy * 0.5,
              z: this.originZ + gz0 * this.cellSize + sz * 0.5,
              sx,
              sy,
              sz,
              r: Math.round(mat.color[0] * 255),
              g: Math.round(mat.color[1] * 255),
              b: Math.round(mat.color[2] * 255),
              canCollide: true,
              transparency: 0,
            });
            if (blocks.length > terrainCap) {
              overflow = true;
              break;
            }
          }
        }
        if (!overflow) break;
        stride += 1;
      }
      if (blocks.length > terrainCap) {
        blocks.length = terrainCap;
      }
    }

    if (this.seaLevel !== null && blocks.length < safeMax) {
      blocks.push({
        x: this.originX + this.worldSize * 0.5,
        y: this.seaLevel - 0.5,
        z: this.originZ + this.worldSize * 0.5,
        sx: this.worldSize,
        sy: 1,
        sz: this.worldSize,
        r: 12,
        g: 84,
        b: 92,
        canCollide: false,
        transparency: 0.45,
      });
    }

    return blocks;
  }

  clear(): void {
    this.heights.fill(0);
    this.materials.fill(MAT_GRASS);
    this.mask.fill(0);
    this.cellSize = 4;
    this.worldSize = this.gridSize * this.cellSize;
    this.halfSize = this.worldSize * 0.5;
    this.originX = -this.halfSize;
    this.originZ = -this.halfSize;
    this.hasTerrain = false;
    this.seaLevel = null;
    this.version++;
  }

  buildMeshData(): TerrainMeshData {
    const nCells = this.gridSize;
    const s = this.samplesPerSide;
    const maxVertexCount = nCells * nCells * 6;
    const positions = new Float32Array(maxVertexCount * 3);
    const normals = new Float32Array(maxVertexCount * 3);
    const colors = new Float32Array(maxVertexCount * 3);

    // Precompute smooth central-difference normals for every grid vertex.
    const vNorm = new Float32Array(s * s * 3);
    const twoStep = this.cellSize * 2;
    for (let gz = 0; gz < s; gz++) {
      const zPrev = Math.max(0, gz - 1);
      const zNext = Math.min(nCells, gz + 1);
      for (let gx = 0; gx < s; gx++) {
        const xPrev = Math.max(0, gx - 1);
        const xNext = Math.min(nCells, gx + 1);
        const cIdx = this.idx(gx, gz);
        const hC = this.heights[cIdx];
        const iL = this.idx(xPrev, gz);
        const iR = this.idx(xNext, gz);
        const iD = this.idx(gx, zPrev);
        const iU = this.idx(gx, zNext);
        const hL = this.mask[iL] ? this.heights[iL] : hC;
        const hR = this.mask[iR] ? this.heights[iR] : hC;
        const hD = this.mask[iD] ? this.heights[iD] : hC;
        const hU = this.mask[iU] ? this.heights[iU] : hC;
        const nx = (hL - hR) / Math.max(this.cellSize, (xNext - xPrev) * this.cellSize || twoStep);
        const nz = (hD - hU) / Math.max(this.cellSize, (zNext - zPrev) * this.cellSize || twoStep);
        const ny = 1.0;
        const invLen = 1 / Math.hypot(nx, ny, nz);
        const o = cIdx * 3;
        vNorm[o] = nx * invLen;
        vNorm[o + 1] = ny * invLen;
        vNorm[o + 2] = nz * invLen;
      }
    }

    let vi = 0;
    const emit = (gx: number, gz: number) => {
      const idx = this.idx(gx, gz);
      const wx = this.originX + gx * this.cellSize;
      const wy = this.heights[idx];
      const wz = this.originZ + gz * this.cellSize;
      positions[vi] = wx;
      positions[vi + 1] = wy;
      positions[vi + 2] = wz;

      const no = idx * 3;
      normals[vi] = vNorm[no];
      normals[vi + 1] = vNorm[no + 1];
      normals[vi + 2] = vNorm[no + 2];

      const mat = TERRAIN_MATERIALS[this.materials[idx]] || TERRAIN_MATERIALS[0];
      colors[vi] = mat.color[0];
      colors[vi + 1] = mat.color[1];
      colors[vi + 2] = mat.color[2];
      vi += 3;
    };

    for (let gz = 0; gz < nCells; gz++) {
      for (let gx = 0; gx < nCells; gx++) {
        // Skip empty/air quads so no flat y=0 grass slab renders in air regions.
        if (
          !this.mask[this.idx(gx, gz)] ||
          !this.mask[this.idx(gx, gz + 1)] ||
          !this.mask[this.idx(gx + 1, gz + 1)] ||
          !this.mask[this.idx(gx + 1, gz)]
        ) {
          continue;
        }
        // Counter-clockwise winding facing +Y.
        emit(gx, gz);
        emit(gx, gz + 1);
        emit(gx + 1, gz + 1);

        emit(gx, gz);
        emit(gx + 1, gz + 1);
        emit(gx + 1, gz);
      }
    }

    const vertexCount = vi / 3;
    return {
      positions: vi < positions.length ? positions.subarray(0, vi) : positions,
      normals: vi < normals.length ? normals.subarray(0, vi) : normals,
      colors: vi < colors.length ? colors.subarray(0, vi) : colors,
      vertexCount,
    };
  }

  raycast(
    origin: { x: number; y: number; z: number },
    dir: { x: number; y: number; z: number },
  ): { x: number; y: number; z: number } | null {
    const len = Math.hypot(dir.x, dir.y, dir.z);
    if (len < 1e-6) return null;
    const dx = dir.x / len;
    const dy = dir.y / len;
    const dz = dir.z / len;

    if (!this.hasTerrain) {
      if (Math.abs(dy) < 1e-4) return null;
      const t = -origin.y / dy;
      if (t <= 0 || t > 800) return null;
      return {
        x: origin.x + dx * t,
        y: 0,
        z: origin.z + dz * t,
      };
    }

    const maxDist = 600;
    const step = 2.0;
    let prevT = 0;
    let prevDiff = origin.y - this.getHeightAtWorld(origin.x, origin.z);

    for (let t = step; t <= maxDist; t += step) {
      const px = origin.x + dx * t;
      const py = origin.y + dy * t;
      const pz = origin.z + dz * t;
      if (
        px < this.originX - 8 ||
        px > this.originX + this.worldSize + 8 ||
        pz < this.originZ - 8 ||
        pz > this.originZ + this.worldSize + 8
      ) {
        prevT = t;
        prevDiff = py;
        continue;
      }
      const th = this.getHeightAtWorld(px, pz);
      const diff = py - th;
      if (diff <= 0 && prevDiff > 0) {
        // Binary refine crossing point.
        let lo = prevT;
        let hi = t;
        for (let k = 0; k < 6; k++) {
          const mid = (lo + hi) * 0.5;
          const mx = origin.x + dx * mid;
          const my = origin.y + dy * mid;
          const mz = origin.z + dz * mid;
          if (my - this.getHeightAtWorld(mx, mz) <= 0) hi = mid;
          else lo = mid;
        }
        const hitT = (lo + hi) * 0.5;
        const hx = origin.x + dx * hitT;
        const hz = origin.z + dz * hitT;
        return { x: hx, y: this.getHeightAtWorld(hx, hz), z: hz };
      }
      prevT = t;
      prevDiff = diff;
    }

    if (Math.abs(dy) > 1e-4) {
      const t = -origin.y / dy;
      if (t > 0 && t < maxDist) {
        return { x: origin.x + dx * t, y: 0, z: origin.z + dz * t };
      }
    }
    return null;
  }
}

export async function importHeightmap(
  file?: File | Blob | ArrayBuffer,
  engine?: StudioTerrainEngine,
  opts?: TerrainImportHeightmapOpts,
): Promise<boolean> {
  if (!engine) return false;
  return engine.importHeightmap(file, opts);
}
