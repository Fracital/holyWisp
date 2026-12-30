// Heightfield terrain engine for Roblox Studio 0.751 (/studio).
// Manages a 96x96 cell grid (97x97 vertices) at 4-stud spacing (384x384 studs centered at 0, 0).

export type TerrainBrushTool =
  | 'add'
  | 'subtract'
  | 'grow'
  | 'erode'
  | 'smooth'
  | 'flatten'
  | 'paint'
  | 'replace'
  | 'seaLevel';

export type TerrainBrushShape = 'sphere' | 'box' | 'cylinder';
export type TerrainFlattenMode = 'both' | 'grow' | 'erode';
export type TerrainBrushPivot = 'center' | 'bottom' | 'top';
export type TerrainPlaneLock = 'off' | 'auto' | 'manual' | boolean;

export interface TerrainWaterProperties {
  waterColor: [number, number, number];
  waterTransparency: number;
  waterReflectance: number;
  waterWaveSize: number;
  waterWaveSpeed: number;
  decoration: boolean;
  grassLength: number;
}

export interface TerrainMaterialDef {
  id: number;
  name: string;
  enumValue: number;
  color: [number, number, number];
}

// 23 authentic Roblox Studio 0.751 terrain materials (22 solid/water + Air, normalized RGB [0..1]).
// Existing valid IDs (0..22) are preserved so SmoothGrid decoding stays consistent.
export const TERRAIN_MATERIALS: TerrainMaterialDef[] = [
  { id: 0, name: 'Grass', enumValue: 1280, color: [106 / 255, 127 / 255, 63 / 255] },
  { id: 1, name: 'LeafyGrass', enumValue: 1284, color: [115 / 255, 132 / 255, 74 / 255] },
  { id: 2, name: 'Ground', enumValue: 1360, color: [102 / 255, 92 / 255, 59 / 255] },
  { id: 3, name: 'Mud', enumValue: 1344, color: [58 / 255, 46 / 255, 36 / 255] },
  { id: 4, name: 'Sand', enumValue: 1296, color: [143 / 255, 126 / 255, 95 / 255] },
  { id: 5, name: 'Sandstone', enumValue: 912, color: [137 / 255, 90 / 255, 71 / 255] },
  { id: 6, name: 'Rock', enumValue: 896, color: [102 / 255, 108 / 255, 111 / 255] },
  { id: 7, name: 'Slate', enumValue: 800, color: [69 / 255, 76 / 255, 82 / 255] },
  { id: 8, name: 'Basalt', enumValue: 788, color: [46 / 255, 46 / 255, 54 / 255] },
  { id: 9, name: 'Limestone', enumValue: 820, color: [206 / 255, 173 / 255, 148 / 255] },
  { id: 10, name: 'Brick', enumValue: 848, color: [138 / 255, 86 / 255, 62 / 255] },
  { id: 11, name: 'Asphalt', enumValue: 1376, color: [80 / 255, 84 / 255, 84 / 255] },
  { id: 12, name: 'Snow', enumValue: 1328, color: [195 / 255, 199 / 255, 218 / 255] },
  { id: 13, name: 'Glacier', enumValue: 1552, color: [101 / 255, 176 / 255, 234 / 255] },
  { id: 14, name: 'Ice', enumValue: 1536, color: [129 / 255, 194 / 255, 224 / 255] },
  { id: 15, name: 'CrackedLava', enumValue: 804, color: [232 / 255, 156 / 255, 74 / 255] },
  { id: 16, name: 'Water', enumValue: 2048, color: [12 / 255, 84 / 255, 92 / 255] },
  { id: 17, name: 'Cobblestone', enumValue: 880, color: [136 / 255, 132 / 255, 124 / 255] },
  { id: 18, name: 'Concrete', enumValue: 816, color: [127 / 255, 132 / 255, 130 / 255] },
  { id: 19, name: 'WoodPlanks', enumValue: 528, color: [139 / 255, 109 / 255, 79 / 255] },
  { id: 20, name: 'Pavement', enumValue: 836, color: [148 / 255, 148 / 255, 140 / 255] },
  { id: 21, name: 'Salt', enumValue: 1392, color: [198 / 255, 189 / 255, 181 / 255] },
  { id: 22, name: 'Air', enumValue: 1792, color: [0, 0, 0] },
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
  waterColor?: [number, number, number];
  waterTransparency?: number;
  waterReflectance?: number;
  waterWaveSize?: number;
  waterWaveSpeed?: number;
  decoration?: boolean;
  grassLength?: number;
  materialColors?: Record<number, [number, number, number]>;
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
  sourceMaterial?: string;
  flattenMode?: TerrainFlattenMode;
  pivot?: TerrainBrushPivot;
  planeLock?: TerrainPlaneLock;
  planeY?: number;
  planeOrigin?: { x: number; y: number; z: number };
  planeNormal?: { x: number; y: number; z: number };
  ignoreWater?: boolean;
  autoMaterial?: boolean;
  snapToVoxel?: boolean;
  brushHeight?: number;
  carveToAirThreshold?: number;
}

export interface TerrainRegionClipboard {
  width: number;
  depth: number;
  cellSize: number;
  heights: Float32Array;
  materials: Uint8Array;
  mask: Uint8Array;
}

export interface TerrainPasteRegionOpts {
  targetYOffset?: number;
  mergeEmpty?: boolean;
  rotationDeg?: 0 | 90 | 180 | 270;
}

export interface TerrainBounds {
  minX: number;
  maxX: number;
  minY: number;
  maxY: number;
  minZ: number;
  maxZ: number;
}

export interface TerrainVoxelBlock {
  sizeX: number;
  sizeY: number;
  sizeZ: number;
  cellSize: number;
  /** Material IDs indexed as (x * sizeY * sizeZ + y * sizeZ + z), matching Roblox ReadVoxels layout. */
  materials: Uint8Array;
  /** Per-voxel occupancy in [0..1] indexed identically to materials. */
  occupancies: Float32Array;
}

export interface TerrainRaycastOpts {
  includeWater?: boolean;
  maxDist?: number;
}

export interface TerrainMeshData {
  positions: Float32Array;
  normals: Float32Array;
  colors: Float32Array;
  vertexCount: number;
}

export interface TerrainIndexedMeshData {
  positions: Float32Array;
  normals: Float32Array;
  colors: Float32Array;
  indices: Uint16Array;
  vertexCount: number;
  indexCount: number;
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
    if (
      Number.isInteger(px.width) &&
      Number.isInteger(px.height) &&
      px.width > 0 &&
      px.height > 0 &&
      px.width <= 16384 &&
      px.height <= 16384 &&
      px.data &&
      px.data.length >= px.width * px.height * 4
    ) {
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
const MATERIAL_BY_ENUM_VALUE = new Map<number, TerrainMaterialDef>();
for (const mat of TERRAIN_MATERIALS) {
  MATERIAL_BY_NAME.set(mat.name.toLowerCase(), mat.id);
  MATERIAL_BY_ENUM_VALUE.set(mat.enumValue, mat);
}

export function getTerrainMaterialByEnumValue(enumValue: number): TerrainMaterialDef | null {
  return MATERIAL_BY_ENUM_VALUE.get(enumValue) ?? null;
}

export function getTerrainMaterialByName(name: string): TerrainMaterialDef | null {
  const id = MATERIAL_BY_NAME.get(String(name || '').trim().toLowerCase());
  return id !== undefined ? (TERRAIN_MATERIALS[id] ?? null) : null;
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
const MAT_WATER = 16;
const MAT_AIR = 22;

const DEFAULT_WATER_COLOR: [number, number, number] = [12 / 255, 84 / 255, 92 / 255];
const TERRAIN_MIN_Y = -2048;
const TERRAIN_MAX_Y = 2048;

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

  // Roblox Studio 0.751 Terrain water & decoration properties.
  waterColor: [number, number, number] = [
    DEFAULT_WATER_COLOR[0],
    DEFAULT_WATER_COLOR[1],
    DEFAULT_WATER_COLOR[2],
  ];
  waterTransparency = 0.3;
  waterReflectance = 1.0;
  waterWaveSize = 0.15;
  waterWaveSpeed = 10;
  decoration = false;
  grassLength = 0.7;

  private heights: Float32Array;
  private materials: Uint8Array;
  private mask: Uint8Array;
  private scratchHeights: Float32Array;
  private vNorm: Float32Array;
  private matR: Float32Array;
  private matG: Float32Array;
  private matB: Float32Array;
  private materialColorOverrides = new Map<number, [number, number, number]>();
  private undoStack: TerrainSnapshot[] = [];
  private redoStack: TerrainSnapshot[] = [];
  private maxHistory = 32;
  private strokePendingSnapshot: TerrainSnapshot | null = null;

  constructor() {
    const total = this.samplesPerSide * this.samplesPerSide;
    this.heights = new Float32Array(total);
    this.materials = new Uint8Array(total);
    this.mask = new Uint8Array(total);
    this.scratchHeights = new Float32Array(total);
    this.vNorm = new Float32Array(total * 3);
    const matCount = TERRAIN_MATERIALS.length;
    this.matR = new Float32Array(matCount);
    this.matG = new Float32Array(matCount);
    this.matB = new Float32Array(matCount);
  }

  private getMaterialIndex(name: string): number {
    const key = String(name || 'Grass').trim().toLowerCase();
    const id = MATERIAL_BY_NAME.get(key);
    return id !== undefined ? id : MAT_GRASS;
  }

  private getMaterialRgb(matId: number): [number, number, number] {
    if (matId === MAT_WATER) {
      return this.waterColor;
    }
    const override = this.materialColorOverrides.get(matId);
    if (override) return override;
    const mat = TERRAIN_MATERIALS[matId] || TERRAIN_MATERIALS[0];
    return mat.color;
  }

  getMaterialColor(material: string | number): [number, number, number] {
    const id = typeof material === 'number' ? material : this.getMaterialIndex(material);
    const rgb = this.getMaterialRgb(id);
    return [rgb[0], rgb[1], rgb[2]];
  }

  setMaterialColor(material: string | number, color: [number, number, number]): void {
    const id = typeof material === 'number' ? material : this.getMaterialIndex(material);
    if (id === MAT_AIR || id < 0 || id >= TERRAIN_MATERIALS.length) return;
    const r = Number.isFinite(color[0]) ? clamp(color[0], 0, 1) : 0;
    const g = Number.isFinite(color[1]) ? clamp(color[1], 0, 1) : 0;
    const b = Number.isFinite(color[2]) ? clamp(color[2], 0, 1) : 0;
    if (id === MAT_WATER) {
      this.waterColor = [r, g, b];
    } else {
      this.materialColorOverrides.set(id, [r, g, b]);
    }
    this.version++;
  }

  getMaterialColor255(material: string | number): [number, number, number] {
    const rgb = this.getMaterialColor(material);
    return [Math.round(rgb[0] * 255), Math.round(rgb[1] * 255), Math.round(rgb[2] * 255)];
  }

  setMaterialColor255(material: string | number, r: number, g: number, b: number): void {
    this.setMaterialColor(material, [
      Number.isFinite(r) ? clamp(r, 0, 255) / 255 : 0,
      Number.isFinite(g) ? clamp(g, 0, 255) / 255 : 0,
      Number.isFinite(b) ? clamp(b, 0, 255) / 255 : 0,
    ]);
  }

  resetMaterialColors(): void {
    this.materialColorOverrides.clear();
    this.waterColor = [DEFAULT_WATER_COLOR[0], DEFAULT_WATER_COLOR[1], DEFAULT_WATER_COLOR[2]];
    this.version++;
  }

  getWaterProperties(): TerrainWaterProperties {
    return {
      waterColor: [this.waterColor[0], this.waterColor[1], this.waterColor[2]],
      waterTransparency: this.waterTransparency,
      waterReflectance: this.waterReflectance,
      waterWaveSize: this.waterWaveSize,
      waterWaveSpeed: this.waterWaveSpeed,
      decoration: this.decoration,
      grassLength: this.grassLength,
    };
  }

  setWaterProperties(props: Partial<TerrainWaterProperties>): void {
    let changed = false;
    if (props.waterColor && props.waterColor.length >= 3) {
      const r = Number.isFinite(props.waterColor[0]) ? clamp(props.waterColor[0], 0, 1) : this.waterColor[0];
      const g = Number.isFinite(props.waterColor[1]) ? clamp(props.waterColor[1], 0, 1) : this.waterColor[1];
      const b = Number.isFinite(props.waterColor[2]) ? clamp(props.waterColor[2], 0, 1) : this.waterColor[2];
      this.waterColor = [r, g, b];
      changed = true;
    }
    if (Number.isFinite(props.waterTransparency)) {
      this.waterTransparency = clamp(props.waterTransparency as number, 0, 1);
      changed = true;
    }
    if (Number.isFinite(props.waterReflectance)) {
      this.waterReflectance = clamp(props.waterReflectance as number, 0, 1);
      changed = true;
    }
    if (Number.isFinite(props.waterWaveSize)) {
      this.waterWaveSize = clamp(props.waterWaveSize as number, 0, 1);
      changed = true;
    }
    if (Number.isFinite(props.waterWaveSpeed)) {
      this.waterWaveSpeed = clamp(props.waterWaveSpeed as number, 0, 100);
      changed = true;
    }
    if (typeof props.decoration === 'boolean') {
      this.decoration = props.decoration;
      changed = true;
    }
    if (Number.isFinite(props.grassLength)) {
      this.grassLength = clamp(props.grassLength as number, 0.1, 1.0);
      changed = true;
    }
    if (changed) {
      this.version++;
    }
  }

  setSeaLevel(y: number | null): void {
    if (y === null) {
      this.evaporateSeaLevel();
      return;
    }
    if (!Number.isFinite(y)) return;
    this.seaLevel = clamp(y, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
    this.hasTerrain = true;
    this.version++;
  }

  evaporateSeaLevel(): void {
    if (this.seaLevel === null) return;
    this.seaLevel = null;
    this.recomputeHasTerrain();
    this.version++;
  }

  /**
   * Computes deterministic animated water surface Y at (wx, wz, timeSec) using
   * Roblox Studio 0.751 WaterWaveSize [0..1] and WaterWaveSpeed [0..100].
   */
  getWaterWaveHeightAt(wx: number, wz: number, timeSec: number): number | null {
    if (this.seaLevel === null) return null;
    if (!Number.isFinite(wx) || !Number.isFinite(wz) || !Number.isFinite(timeSec)) {
      return this.seaLevel;
    }
    const amp = this.waterWaveSize * 1.5;
    if (amp <= 1e-6) return this.seaLevel;
    const speed = this.waterWaveSpeed * 0.12;
    const w1 = Math.sin(wx * 0.085 + timeSec * speed) * 0.6;
    const w2 = Math.cos(wz * 0.095 - timeSec * speed * 0.82) * 0.4;
    const w3 = Math.sin((wx + wz) * 0.055 + timeSec * speed * 1.15) * 0.25;
    return this.seaLevel + ((w1 + w2 + w3) / 1.25) * amp;
  }

  private recomputeHasTerrain(): void {
    if (this.seaLevel !== null) {
      this.hasTerrain = true;
      return;
    }
    const mask = this.mask;
    for (let i = 0; i < mask.length; i++) {
      if (mask[i]) {
        this.hasTerrain = true;
        return;
      }
    }
    this.hasTerrain = false;
  }

  setMaxHistory(limit: number): void {
    const safe = Number.isFinite(limit) ? clamp(Math.floor(limit), 1, 256) : 32;
    this.maxHistory = safe;
    while (this.undoStack.length > this.maxHistory) {
      this.undoStack.shift();
    }
    while (this.redoStack.length > this.maxHistory) {
      this.redoStack.shift();
    }
  }

  pushHistory(snap?: TerrainSnapshot): void {
    const entry = snap ?? this.snapshot();
    this.undoStack.push(entry);
    if (this.undoStack.length > this.maxHistory) {
      this.undoStack.shift();
    }
    this.redoStack.length = 0;
  }

  beginStroke(): void {
    if (!this.strokePendingSnapshot) {
      this.strokePendingSnapshot = this.snapshot();
    }
  }

  endStroke(): boolean {
    const pending = this.strokePendingSnapshot;
    this.strokePendingSnapshot = null;
    if (!pending) return false;
    this.pushHistory(pending);
    return true;
  }

  canUndo(): boolean {
    return this.undoStack.length > 0;
  }

  canRedo(): boolean {
    return this.redoStack.length > 0;
  }

  getHistoryState(): { undoCount: number; redoCount: number; maxHistory: number } {
    return {
      undoCount: this.undoStack.length,
      redoCount: this.redoStack.length,
      maxHistory: this.maxHistory,
    };
  }

  clearHistory(): void {
    this.undoStack.length = 0;
    this.redoStack.length = 0;
    this.strokePendingSnapshot = null;
  }

  undo(): boolean {
    if (this.undoStack.length === 0) return false;
    this.strokePendingSnapshot = null;
    const prev = this.undoStack.pop()!;
    this.redoStack.push(this.snapshot());
    if (this.redoStack.length > this.maxHistory) {
      this.redoStack.shift();
    }
    this.restore(prev);
    return true;
  }

  redo(): boolean {
    if (this.redoStack.length === 0) return false;
    this.strokePendingSnapshot = null;
    const next = this.redoStack.pop()!;
    this.undoStack.push(this.snapshot());
    if (this.undoStack.length > this.maxHistory) {
      this.undoStack.shift();
    }
    this.restore(next);
    return true;
  }

  private worldToGrid(wx: number, wz: number): { gx: number; gz: number } {
    return {
      gx: (wx - this.originX) / this.cellSize,
      gz: (wz - this.originZ) / this.cellSize,
    };
  }

  getHeightAtWorld(wx: number, wz: number): number {
    if (!this.hasTerrain || !Number.isFinite(wx) || !Number.isFinite(wz)) return 0;
    const gx = (wx - this.originX) / this.cellSize;
    const gz = (wz - this.originZ) / this.cellSize;
    const maxI = this.gridSize;
    const cx = clamp(gx, 0, maxI);
    const cz = clamp(gz, 0, maxI);
    const x0 = Math.min(maxI - 1, Math.floor(cx));
    const z0 = Math.min(maxI - 1, Math.floor(cz));
    const tx = cx - x0;
    const tz = cz - z0;
    const s = this.samplesPerSide;
    const row0 = z0 * s;
    const row1 = row0 + s;
    const h00 = this.heights[row0 + x0];
    const h10 = this.heights[row0 + x0 + 1];
    const h01 = this.heights[row1 + x0];
    const h11 = this.heights[row1 + x0 + 1];
    return lerp(lerp(h00, h10, tx), lerp(h01, h11, tx), tz);
  }

  getMaterialAtWorld(wx: number, wz: number): string {
    if (!this.hasTerrain || !Number.isFinite(wx) || !Number.isFinite(wz)) return 'Air';
    const gx = Math.round((wx - this.originX) / this.cellSize);
    const gz = Math.round((wz - this.originZ) / this.cellSize);
    if (gx < 0 || gx > this.gridSize || gz < 0 || gz > this.gridSize) return 'Air';
    const i = gz * this.samplesPerSide + gx;
    if (!this.mask[i]) return 'Air';
    const mat = TERRAIN_MATERIALS[this.materials[i]];
    return mat ? mat.name : 'Grass';
  }

  isMaskedAtWorld(wx: number, wz: number): boolean {
    if (!this.hasTerrain || !Number.isFinite(wx) || !Number.isFinite(wz)) return false;
    const gx = Math.round((wx - this.originX) / this.cellSize);
    const gz = Math.round((wz - this.originZ) / this.cellSize);
    if (gx < 0 || gx > this.gridSize || gz < 0 || gz > this.gridSize) return false;
    return this.mask[gz * this.samplesPerSide + gx] !== 0;
  }

  getNormalAtWorld(wx: number, wz: number): { x: number; y: number; z: number } {
    if (!this.hasTerrain || !Number.isFinite(wx) || !Number.isFinite(wz)) {
      return { x: 0, y: 1, z: 0 };
    }
    const cellSize = this.cellSize;
    const gx = clamp(Math.round((wx - this.originX) / cellSize), 0, this.gridSize);
    const gz = clamp(Math.round((wz - this.originZ) / cellSize), 0, this.gridSize);
    const s = this.samplesPerSide;
    const cIdx = gz * s + gx;
    if (!this.mask[cIdx]) return { x: 0, y: 1, z: 0 };

    const xPrev = gx > 0 ? gx - 1 : 0;
    const xNext = gx < this.gridSize ? gx + 1 : this.gridSize;
    const zPrev = gz > 0 ? gz - 1 : 0;
    const zNext = gz < this.gridSize ? gz + 1 : this.gridSize;
    const hC = this.heights[cIdx];
    const iL = gz * s + xPrev;
    const iR = gz * s + xNext;
    const iD = zPrev * s + gx;
    const iU = zNext * s + gx;
    const hL = this.mask[iL] ? this.heights[iL] : hC;
    const hR = this.mask[iR] ? this.heights[iR] : hC;
    const hD = this.mask[iD] ? this.heights[iD] : hC;
    const hU = this.mask[iU] ? this.heights[iU] : hC;
    const xDiv = Math.max(cellSize, (xNext - xPrev) * cellSize);
    const zDiv = Math.max(cellSize, (zNext - zPrev) * cellSize);
    const nx = (hL - hR) / xDiv;
    const nz = (hD - hU) / zDiv;
    const invLen = 1 / Math.sqrt(nx * nx + 1.0 + nz * nz);
    return { x: nx * invLen, y: invLen, z: nz * invLen };
  }

  /** Returns terrain surface slope angle in degrees [0..90] at (wx, wz). */
  getSlopeAtWorld(wx: number, wz: number): number {
    const n = this.getNormalAtWorld(wx, wz);
    return Math.acos(clamp(n.y, 0, 1)) * (180 / Math.PI);
  }

  /**
   * Returns a single Play-Test physics/character query sample at (wx, wy, wz):
   * ground height, unit normal, slope in degrees, surface material, water surface Y,
   * whether the point is submerged in water, and whether the ground is walkable (<= maxSlopeDeg).
   */
  sampleCharacterGround(
    wx: number,
    wy: number,
    wz: number,
    maxSlopeDeg = 89,
  ): {
    hasGround: boolean;
    groundY: number;
    material: string;
    normal: { x: number; y: number; z: number };
    slopeDeg: number;
    walkable: boolean;
    waterY: number | null;
    inWater: boolean;
    submergedDepth: number;
  } {
    const waterY = this.seaLevel;
    const inWater = waterY !== null && Number.isFinite(wy) && wy < waterY;
    const submergedDepth = inWater && waterY !== null ? waterY - wy : 0;
    if (!this.hasTerrain || !Number.isFinite(wx) || !Number.isFinite(wz)) {
      return {
        hasGround: false,
        groundY: 0,
        material: 'Air',
        normal: { x: 0, y: 1, z: 0 },
        slopeDeg: 0,
        walkable: false,
        waterY,
        inWater,
        submergedDepth,
      };
    }
    const isSolid = this.isMaskedAtWorld(wx, wz);
    if (!isSolid) {
      return {
        hasGround: false,
        groundY: 0,
        material: inWater ? 'Water' : 'Air',
        normal: { x: 0, y: 1, z: 0 },
        slopeDeg: 0,
        walkable: false,
        waterY,
        inWater,
        submergedDepth,
      };
    }
    const groundY = this.getHeightAtWorld(wx, wz);
    const normal = this.getNormalAtWorld(wx, wz);
    const slopeDeg = Math.acos(clamp(normal.y, 0, 1)) * (180 / Math.PI);
    const slopeLimit = Number.isFinite(maxSlopeDeg) ? clamp(maxSlopeDeg, 0, 90) : 89;
    return {
      hasGround: true,
      groundY,
      material: this.getMaterialAtWorld(wx, wz),
      normal,
      slopeDeg,
      walkable: slopeDeg <= slopeLimit,
      waterY,
      inWater,
      submergedDepth,
    };
  }

  /**
   * Roblox Play-Test raycast returning full RaycastResult fields (position, normal, distance, material).
   */
  raycastDetailed(
    origin: { x: number; y: number; z: number },
    dir: { x: number; y: number; z: number },
    opts?: TerrainRaycastOpts,
  ): {
    position: { x: number; y: number; z: number };
    normal: { x: number; y: number; z: number };
    distance: number;
    material: string;
    isWater: boolean;
  } | null {
    const hit = this.raycast(origin, dir, opts);
    if (!hit) return null;
    const dx = hit.x - origin.x;
    const dy = hit.y - origin.y;
    const dz = hit.z - origin.z;
    const distance = Math.sqrt(dx * dx + dy * dy + dz * dz);
    const isWater =
      Boolean(opts?.includeWater) &&
      this.seaLevel !== null &&
      Math.abs(hit.y - this.seaLevel) < 1e-3 &&
      (!this.isMaskedAtWorld(hit.x, hit.z) || this.getHeightAtWorld(hit.x, hit.z) < this.seaLevel - 1e-3);
    return {
      position: hit,
      normal: isWater ? { x: 0, y: 1, z: 0 } : this.getNormalAtWorld(hit.x, hit.z),
      distance,
      material: isWater ? 'Water' : this.isMaskedAtWorld(hit.x, hit.z) ? this.getMaterialAtWorld(hit.x, hit.z) : 'Plastic',
      isWater,
    };
  }

  /**
   * Returns deterministic water buoyancy factor [0..1] and surface Y at (wx, wy, wz, timeSec)
   * for Play-Test swimming physics.
   */
  computeWaterBuoyancy(
    wx: number,
    wy: number,
    wz: number,
    timeSec = 0,
    objectHeight = 4,
  ): { inWater: boolean; surfaceY: number | null; submersion: number; upwardFactor: number } {
    const surfaceY = this.getWaterWaveHeightAt(wx, wz, timeSec);
    if (surfaceY === null || !Number.isFinite(wy)) {
      return { inWater: false, surfaceY: null, submersion: 0, upwardFactor: 0 };
    }
    const h = Number.isFinite(objectHeight) && objectHeight > 0 ? objectHeight : 4;
    const bottomY = wy - h * 0.5;
    const topY = wy + h * 0.5;
    if (bottomY >= surfaceY) {
      return { inWater: false, surfaceY, submersion: 0, upwardFactor: 0 };
    }
    const submersion = clamp((surfaceY - bottomY) / Math.max(0.01, topY - bottomY), 0, 1);
    return {
      inWater: submersion > 0,
      surfaceY,
      submersion,
      upwardFactor: submersion,
    };
  }

  /** Returns default friction coefficient for a terrain material (matching Roblox MaterialService defaults). */
  getMaterialFriction(material: string): number {
    const key = String(material || 'Grass').trim().toLowerCase();
    switch (key) {
      case 'ice': return 0.02;
      case 'glacier': return 0.05;
      case 'snow': return 0.25;
      case 'sand':
      case 'grass':
      case 'leafygrass': return 0.8;
      case 'asphalt': return 0.85;
      case 'mud':
      case 'rock':
      case 'sandstone': return 0.65;
      case 'cobblestone': return 0.45;
      case 'slate': return 0.4;
      case 'water': return 0.02;
      default: return 0.6;
    }
  }

  /** Roblox Terrain:WorldToCell(position) - converts world studs to 4-stud voxel cell coordinates. */
  worldToCell(wx: number, wy: number, wz: number): { x: number; y: number; z: number } {
    const cs = this.cellSize;
    return {
      x: Number.isFinite(wx) ? Math.floor(wx / cs) : 0,
      y: Number.isFinite(wy) ? Math.floor(wy / cs) : 0,
      z: Number.isFinite(wz) ? Math.floor(wz / cs) : 0,
    };
  }

  /** Roblox Terrain:CellCenterToWorld(x, y, z) - returns world position of a voxel cell's center. */
  cellCenterToWorld(cx: number, cy: number, cz: number): { x: number; y: number; z: number } {
    const cs = this.cellSize;
    return {
      x: ((Number.isFinite(cx) ? Math.floor(cx) : 0) + 0.5) * cs,
      y: ((Number.isFinite(cy) ? Math.floor(cy) : 0) + 0.5) * cs,
      z: ((Number.isFinite(cz) ? Math.floor(cz) : 0) + 0.5) * cs,
    };
  }

  /** Roblox Terrain:CellCornerToWorld(x, y, z) - returns world position of a voxel cell's min corner. */
  cellCornerToWorld(cx: number, cy: number, cz: number): { x: number; y: number; z: number } {
    const cs = this.cellSize;
    return {
      x: (Number.isFinite(cx) ? Math.floor(cx) : 0) * cs,
      y: (Number.isFinite(cy) ? Math.floor(cy) : 0) * cs,
      z: (Number.isFinite(cz) ? Math.floor(cz) : 0) * cs,
    };
  }

  /** Roblox Terrain:GetCell(x, y, z) parity - returns material name & occupancy [0..1] at cell coords. */
  getCell(cx: number, cy: number, cz: number): { material: string; occupancy: number } {
    if (!Number.isFinite(cx) || !Number.isFinite(cy) || !Number.isFinite(cz)) {
      return { material: 'Air', occupancy: 0 };
    }
    const cs = this.cellSize;
    const wx = Math.floor(cx) * cs;
    const wz = Math.floor(cz) * cs;
    const yBot = Math.floor(cy) * cs;
    const gx = Math.round((wx - this.originX) / cs);
    const gz = Math.round((wz - this.originZ) / cs);
    if (gx >= 0 && gx <= this.gridSize && gz >= 0 && gz <= this.gridSize) {
      const i = gz * this.samplesPerSide + gx;
      if (this.mask[i]) {
        const h = this.heights[i];
        if (h > yBot) {
          const occ = clamp((h - yBot) / cs, 0, 1);
          const mat = TERRAIN_MATERIALS[this.materials[i]] || TERRAIN_MATERIALS[0];
          return { material: mat.name, occupancy: occ };
        }
      }
    }
    if (this.seaLevel !== null && this.seaLevel > yBot) {
      const wOcc = clamp((this.seaLevel - yBot) / cs, 0, 1);
      if (wOcc > 0) return { material: 'Water', occupancy: wOcc };
    }
    return { material: 'Air', occupancy: 0 };
  }

  /** Roblox Terrain:GetWaterCell(x, y, z) parity. */
  getWaterCell(cx: number, cy: number, cz: number): { isWater: boolean; force: number; direction: number } {
    const cell = this.getCell(cx, cy, cz);
    return {
      isWater: cell.material === 'Water' && cell.occupancy > 0,
      force: 0,
      direction: 0,
    };
  }

  /** Roblox Terrain:SetCell(x, y, z, material, occupancy?) parity. */
  setCell(cx: number, cy: number, cz: number, material: string, occupancy = 1): boolean {
    if (!Number.isFinite(cx) || !Number.isFinite(cy) || !Number.isFinite(cz)) return false;
    const cs = this.cellSize;
    const wx = Math.floor(cx) * cs;
    const wz = Math.floor(cz) * cs;
    const yBot = Math.floor(cy) * cs;
    const gx = Math.round((wx - this.originX) / cs);
    const gz = Math.round((wz - this.originZ) / cs);
    if (gx < 0 || gx > this.gridSize || gz < 0 || gz > this.gridSize) return false;

    const matIdx = this.getMaterialIndex(material);
    const occ = Number.isFinite(occupancy) ? clamp(occupancy, 0, 1) : 1;
    const i = gz * this.samplesPerSide + gx;

    if (matIdx === MAT_AIR || occ <= 0) {
      if (!this.mask[i]) return false;
      this.heights[i] = 0;
      this.materials[i] = MAT_AIR;
      this.mask[i] = 0;
      this.recomputeHasTerrain();
      this.version++;
      return true;
    }

    const nextH = clamp(yBot + occ * cs, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
    this.heights[i] = nextH;
    this.materials[i] = matIdx;
    this.mask[i] = 1;
    this.hasTerrain = true;
    this.version++;
    return true;
  }

  /** Roblox Terrain:SetWaterCell(x, y, z, force, direction) parity. */
  setWaterCell(cx: number, cy: number, cz: number, _force = 0, _direction = 0): boolean {
    return this.setCell(cx, cy, cz, 'Water', 1);
  }

  /** Roblox Terrain.MaxExtents parity - returns occupied cell-space min/max bounding box (Region3int16 equivalent). */
  getMaxExtents(): { minX: number; minY: number; minZ: number; maxX: number; maxY: number; maxZ: number } | null {
    const b = this.getBounds();
    if (!b) return null;
    const cs = this.cellSize;
    return {
      minX: Math.floor(b.minX / cs),
      minY: Math.floor(b.minY / cs),
      minZ: Math.floor(b.minZ / cs),
      maxX: Math.ceil(b.maxX / cs),
      maxY: Math.ceil(b.maxY / cs),
      maxZ: Math.ceil(b.maxZ / cs),
    };
  }

  /** Replaces all occurrences of sourceMaterial across the entire terrain grid. */
  replaceMaterial(sourceMaterial: string, targetMaterial: string): number {
    return this.replaceMaterialRegion(
      this.originX,
      this.originZ,
      this.originX + this.worldSize,
      this.originZ + this.worldSize,
      sourceMaterial,
      targetMaterial,
    );
  }

  /** Roblox Terrain:WorldToCellPreferSolid(position) - prefers solid cell among center or 6-neighbors. */
  worldToCellPreferSolid(wx: number, wy: number, wz: number): { x: number; y: number; z: number } {
    const base = this.worldToCell(wx, wy, wz);
    const c0 = this.getCell(base.x, base.y, base.z);
    if (c0.material !== 'Air' && c0.occupancy > 0) return base;
    const offsets: readonly [number, number, number][] = [
      [0, -1, 0],
      [0, 1, 0],
      [1, 0, 0],
      [-1, 0, 0],
      [0, 0, 1],
      [0, 0, -1],
    ];
    let best = base;
    let bestDist2 = Infinity;
    for (const [ox, oy, oz] of offsets) {
      const nx = base.x + ox;
      const ny = base.y + oy;
      const nz = base.z + oz;
      const c = this.getCell(nx, ny, nz);
      if (c.material !== 'Air' && c.occupancy > 0) {
        const ctr = this.cellCenterToWorld(nx, ny, nz);
        const d2 = (ctr.x - wx) ** 2 + (ctr.y - wy) ** 2 + (ctr.z - wz) ** 2;
        if (d2 < bestDist2) {
          bestDist2 = d2;
          best = { x: nx, y: ny, z: nz };
        }
      }
    }
    return best;
  }

  /** Roblox Terrain:WorldToCellPreferEmpty(position) - prefers empty/Air cell among center or 6-neighbors. */
  worldToCellPreferEmpty(wx: number, wy: number, wz: number): { x: number; y: number; z: number } {
    const base = this.worldToCell(wx, wy, wz);
    const c0 = this.getCell(base.x, base.y, base.z);
    if (c0.material === 'Air' || c0.occupancy <= 0) return base;
    const offsets: readonly [number, number, number][] = [
      [0, 1, 0],
      [0, -1, 0],
      [1, 0, 0],
      [-1, 0, 0],
      [0, 0, 1],
      [0, 0, -1],
    ];
    let best = base;
    let bestDist2 = Infinity;
    for (const [ox, oy, oz] of offsets) {
      const nx = base.x + ox;
      const ny = base.y + oy;
      const nz = base.z + oz;
      const c = this.getCell(nx, ny, nz);
      if (c.material === 'Air' || c.occupancy <= 0) {
        const ctr = this.cellCenterToWorld(nx, ny, nz);
        const d2 = (ctr.x - wx) ** 2 + (ctr.y - wy) ** 2 + (ctr.z - wz) ** 2;
        if (d2 < bestDist2) {
          bestDist2 = d2;
          best = { x: nx, y: ny, z: nz };
        }
      }
    }
    return best;
  }

  readVoxels(
    minX: number,
    minY: number,
    minZ: number,
    maxX: number,
    maxY: number,
    maxZ: number,
  ): TerrainVoxelBlock {
    const cellSize = this.cellSize;
    if (
      !Number.isFinite(minX) ||
      !Number.isFinite(minY) ||
      !Number.isFinite(minZ) ||
      !Number.isFinite(maxX) ||
      !Number.isFinite(maxY) ||
      !Number.isFinite(maxZ)
    ) {
      return {
        sizeX: 0,
        sizeY: 0,
        sizeZ: 0,
        cellSize,
        materials: new Uint8Array(0),
        occupancies: new Float32Array(0),
      };
    }
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loY = Math.min(minY, maxY);
    const hiY = Math.max(minY, maxY);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);

    const sizeX = Math.max(1, Math.min(this.samplesPerSide, Math.ceil((hiX - loX) / cellSize)));
    const sizeY = Math.max(1, Math.min(128, Math.ceil((hiY - loY) / cellSize)));
    const sizeZ = Math.max(1, Math.min(this.samplesPerSide, Math.ceil((hiZ - loZ) / cellSize)));
    const total = sizeX * sizeY * sizeZ;
    const materials = new Uint8Array(total);
    const occupancies = new Float32Array(total);
    materials.fill(MAT_AIR);

    const s = this.samplesPerSide;
    const sea = this.seaLevel;

    for (let vx = 0; vx < sizeX; vx++) {
      const wx = loX + vx * cellSize;
      const gx = Math.round((wx - this.originX) / cellSize);
      const inX = gx >= 0 && gx <= this.gridSize;
      for (let vz = 0; vz < sizeZ; vz++) {
        const wz = loZ + vz * cellSize;
        const gz = Math.round((wz - this.originZ) / cellSize);
        const inZ = gz >= 0 && gz <= this.gridSize;
        const colIdx = inX && inZ ? gz * s + gx : -1;
        const isSolid = colIdx >= 0 && this.mask[colIdx] !== 0;
        const colH = isSolid ? this.heights[colIdx] : -Infinity;
        const colMat = isSolid ? this.materials[colIdx] : MAT_AIR;

        for (let vy = 0; vy < sizeY; vy++) {
          const yBot = loY + vy * cellSize;
          const outIdx = (vx * sizeY + vy) * sizeZ + vz;
          if (isSolid && colH > yBot) {
            const occ = clamp((colH - yBot) / cellSize, 0, 1);
            occupancies[outIdx] = occ;
            materials[outIdx] = occ > 0 ? colMat : MAT_AIR;
          } else if (sea !== null && sea > yBot) {
            const wOcc = clamp((sea - yBot) / cellSize, 0, 1);
            occupancies[outIdx] = wOcc;
            materials[outIdx] = wOcc > 0 ? MAT_WATER : MAT_AIR;
          }
        }
      }
    }

    return { sizeX, sizeY, sizeZ, cellSize, materials, occupancies };
  }

  writeVoxels(
    minX: number,
    minY: number,
    minZ: number,
    sizeX: number,
    sizeY: number,
    sizeZ: number,
    materials: Uint8Array,
    occupancies: Float32Array,
  ): void {
    if (
      !Number.isFinite(minX) ||
      !Number.isFinite(minY) ||
      !Number.isFinite(minZ) ||
      sizeX <= 0 ||
      sizeY <= 0 ||
      sizeZ <= 0
    ) {
      return;
    }
    const needed = sizeX * sizeY * sizeZ;
    if (!materials || !occupancies || materials.length < needed || occupancies.length < needed) {
      return;
    }

    const cellSize = this.cellSize;
    const s = this.samplesPerSide;
    let changed = false;
    let clearedAny = false;

    for (let vx = 0; vx < sizeX; vx++) {
      const wx = minX + vx * cellSize;
      const gx = Math.round((wx - this.originX) / cellSize);
      if (gx < 0 || gx > this.gridSize) continue;
      for (let vz = 0; vz < sizeZ; vz++) {
        const wz = minZ + vz * cellSize;
        const gz = Math.round((wz - this.originZ) / cellSize);
        if (gz < 0 || gz > this.gridSize) continue;

        let topY = -Infinity;
        let topMat = MAT_AIR;
        for (let vy = sizeY - 1; vy >= 0; vy--) {
          const idx = (vx * sizeY + vy) * sizeZ + vz;
          const occ = Number.isFinite(occupancies[idx]) ? clamp(occupancies[idx], 0, 1) : 0;
          const mat = materials[idx];
          if (occ > 0 && mat !== MAT_AIR) {
            topY = clamp(minY + (vy + occ) * cellSize, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
            topMat = mat < TERRAIN_MATERIALS.length ? mat : MAT_GRASS;
            break;
          }
        }

        const colIdx = gz * s + gx;
        if (topMat === MAT_AIR || !Number.isFinite(topY)) {
          if (this.mask[colIdx]) {
            this.heights[colIdx] = 0;
            this.materials[colIdx] = MAT_AIR;
            this.mask[colIdx] = 0;
            changed = true;
            clearedAny = true;
          }
        } else {
          this.heights[colIdx] = topY;
          this.materials[colIdx] = topMat;
          this.mask[colIdx] = 1;
          changed = true;
        }
      }
    }

    if (changed) {
      if (clearedAny) this.recomputeHasTerrain();
      else this.hasTerrain = true;
      this.version++;
    }
  }

  generate(opts: TerrainGenerateOpts): void {
    this.cellSize = 4;
    this.worldSize = this.gridSize * this.cellSize;
    this.halfSize = this.worldSize * 0.5;

    const posX = Number.isFinite(opts.posX) ? clamp(opts.posX as number, -65536, 65536) : 0;
    const posY = Number.isFinite(opts.posY) ? clamp(opts.posY as number, TERRAIN_MIN_Y, TERRAIN_MAX_Y) : 0;
    const posZ = Number.isFinite(opts.posZ) ? clamp(opts.posZ as number, -65536, 65536) : 0;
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

    const amplitude = clamp(
      Number.isFinite(opts.amplitude) && (opts.amplitude as number) > 0
        ? (opts.amplitude as number)
        : Number.isFinite(opts.sizeY) && (opts.sizeY as number) > 0
          ? Math.max(8, (opts.sizeY as number) * 0.45)
          : 28,
      1,
      512,
    );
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
        case 'marsh': {
          const n = fbm2D(nx * 1.1, nz * 1.1, seed + 139, 4);
          const puddle = fbm2D(nx * 2.1, nz * 2.1, seed + 149, 2);
          const h = (n - 0.52) * amplitude * 0.36 + (puddle - 0.5) * 2.5;
          let mat = MAT_LEAFY_GRASS;
          if (h < -0.5) mat = MAT_MUD;
          else if (n < 0.45) mat = MAT_GROUND;
          else if (n > 0.65) mat = MAT_GRASS;
          return { h, mat };
        }
        default: {
          const n = fbm2D(nx, nz, seed + 151, 3);
          return { h: n * amplitude * 0.4, mat: MAT_GRASS };
        }
      }
    };

    const s = this.samplesPerSide;
    const originX = this.originX;
    const originZ = this.originZ;
    const cellSize = this.cellSize;
    for (let gz = 0; gz < s; gz++) {
      const wz = originZ + gz * cellSize;
      const rz = wz - posZ;
      const rowBase = gz * s;
      for (let gx = 0; gx < s; gx++) {
        const wx = originX + gx * cellSize;
        const rx = wx - posX;
        const i = rowBase + gx;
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
          if (b0 === b1 || t <= 0.001) {
            const r0 = sampleBiome(effectiveBiomes[b0], wx, wz);
            h = r0.h;
            mat = r0.mat;
          } else if (t >= 0.999) {
            const r1 = sampleBiome(effectiveBiomes[b1], wx, wz);
            h = r1.h;
            mat = r1.mat;
          } else {
            const r0 = sampleBiome(effectiveBiomes[b0], wx, wz);
            const r1 = sampleBiome(effectiveBiomes[b1], wx, wz);
            h = lerp(r0.h, r1.h, t);
            mat = t < 0.5 ? r0.mat : r1.mat;
          }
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
        const distSqOrigin = wx * wx + wz * wz;
        if (distSqOrigin < 1156) {
          const distFromOrigin = Math.sqrt(distSqOrigin);
          const tClear = smoothstep(clamp((distFromOrigin - 18) / 16, 0, 1));
          const clearingH = posY - 1.2;
          h = lerp(clearingH, h, tClear);
          if (tClear < 0.35 && mat !== MAT_SAND) {
            mat = MAT_GRASS;
          }
        }

        let cellMask = 1;
        // Carve 3D cavern tunnels using two orthogonal 3D noise fields.
        if (carveCaves && distSqOrigin > 784) {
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

        this.heights[i] = clamp(h, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
        this.materials[i] = mat;
        this.mask[i] = cellMask;
      }
    }

    if (Number.isFinite(opts.seaLevel)) {
      this.seaLevel = clamp(opts.seaLevel as number, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
    } else if (hasWater) {
      this.seaLevel = posY;
    } else {
      this.seaLevel = null;
    }

    this.recomputeHasTerrain();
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

    const posX = Number.isFinite(opts?.posX) ? clamp(opts!.posX as number, -65536, 65536) : 0;
    const posY = Number.isFinite(opts?.posY) ? clamp(opts!.posY as number, TERRAIN_MIN_Y, TERRAIN_MAX_Y) : 0;
    const posZ = Number.isFinite(opts?.posZ) ? clamp(opts!.posZ as number, -65536, 65536) : 0;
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
    const rawMinH = Number.isFinite(opts?.minHeight) ? (opts!.minHeight as number) : 0;
    const rawMaxH = Number.isFinite(opts?.maxHeight) ? (opts!.maxHeight as number) : sizeY;
    const minHeight = Math.min(rawMinH, rawMaxH);
    const maxHeight = Math.max(rawMinH, rawMaxH);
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
    const originX = this.originX;
    const originZ = this.originZ;
    const cellSize = this.cellSize;
    for (let gz = 0; gz < s; gz++) {
      const wz = originZ + gz * cellSize;
      const rz = wz - posZ;
      const rowBase = gz * s;
      for (let gx = 0; gx < s; gx++) {
        const wx = originX + gx * cellSize;
        const rx = wx - posX;
        const i = rowBase + gx;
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
        this.heights[i] = clamp(posY + minHeight + sample.luma * heightRange, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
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

    this.recomputeHasTerrain();
    this.version++;
    return true;
  }

  applyBrush(opts: TerrainApplyBrushOpts): void {
    if (!Number.isFinite(opts.wx) || !Number.isFinite(opts.wz)) return;

    const cellSize = this.cellSize;
    const rawWx = opts.snapToVoxel
      ? Math.round((opts.wx - this.originX) / cellSize) * cellSize + this.originX
      : opts.wx;
    const rawWz = opts.snapToVoxel
      ? Math.round((opts.wz - this.originZ) / cellSize) * cellSize + this.originZ
      : opts.wz;

    const radius = Math.max(cellSize, Number.isFinite(opts.radius) ? opts.radius : 12);
    const strength = clamp(Number.isFinite(opts.strength) ? opts.strength : 0.6, 0.01, 2.0);
    const brushHeight = Number.isFinite(opts.brushHeight) && (opts.brushHeight as number) > 0
      ? (opts.brushHeight as number)
      : radius * 2;
    const pivotOffset =
      opts.pivot === 'bottom' ? brushHeight * 0.5 : opts.pivot === 'top' ? -brushHeight * 0.5 : 0;

    if (opts.tool === 'seaLevel') {
      const nextSea = Number.isFinite(opts.targetY)
        ? (opts.targetY as number)
        : this.getHeightAtWorld(rawWx, rawWz);
      if (!Number.isFinite(nextSea)) return;
      this.seaLevel = nextSea;
      this.hasTerrain = true;
      this.version++;
      return;
    }

    let matIdx = this.getMaterialIndex(opts.material);
    if (opts.autoMaterial && this.hasTerrain) {
      const sampled = this.getMaterialAtWorld(rawWx, rawWz);
      if (sampled !== 'Air') {
        matIdx = this.getMaterialIndex(sampled);
      }
    }
    const sourceMatIdx = opts.sourceMaterial ? this.getMaterialIndex(opts.sourceMaterial) : -1;
    const flattenMode: TerrainFlattenMode = opts.flattenMode ?? 'both';
    const ignoreWater = Boolean(opts.ignoreWater);
    const usePlaneLock = opts.planeLock === true || opts.planeLock === 'auto' || opts.planeLock === 'manual';
    const isAutoPlaneLock = opts.planeLock === true || opts.planeLock === 'auto';

    const minGx = (rawWx - radius - this.originX) / cellSize;
    const minGz = (rawWz - radius - this.originZ) / cellSize;
    const maxGx = (rawWx + radius - this.originX) / cellSize;
    const maxGz = (rawWz + radius - this.originZ) / cellSize;
    const ix0 = Math.max(0, Math.floor(minGx));
    const ix1 = Math.min(this.gridSize, Math.ceil(maxGx));
    const iz0 = Math.max(0, Math.floor(minGz));
    const iz1 = Math.min(this.gridSize, Math.ceil(maxGz));
    if (ix0 > ix1 || iz0 > iz1) return;

    const baseTargetY = Number.isFinite(opts.targetY)
      ? (opts.targetY as number)
      : this.getHeightAtWorld(rawWx, rawWz);
    const planeTargetY =
      usePlaneLock && Number.isFinite(opts.planeY) ? (opts.planeY as number) : baseTargetY;

    // Optional tilted 3D plane lock: n . (P - P0) = 0 => y = P0.y - (nx*(x - P0.x) + nz*(z - P0.z)) / ny.
    // In 'auto' (or boolean true) mode without explicit planeNormal, sample the surface normal at the brush center.
    let effPlaneOrigin = opts.planeOrigin;
    let effPlaneNormal = opts.planeNormal;
    if (isAutoPlaneLock && !effPlaneNormal && this.hasTerrain) {
      effPlaneNormal = this.getNormalAtWorld(rawWx, rawWz);
      effPlaneOrigin = effPlaneOrigin ?? { x: rawWx, y: baseTargetY, z: rawWz };
    }
    const hasTiltedPlane =
      usePlaneLock &&
      effPlaneOrigin !== undefined &&
      effPlaneNormal !== undefined &&
      Number.isFinite(effPlaneOrigin.x) &&
      Number.isFinite(effPlaneOrigin.y) &&
      Number.isFinite(effPlaneOrigin.z) &&
      Number.isFinite(effPlaneNormal.x) &&
      Number.isFinite(effPlaneNormal.y) &&
      Number.isFinite(effPlaneNormal.z) &&
      Math.abs(effPlaneNormal.y) > 1e-4;
    const pOx = hasTiltedPlane ? effPlaneOrigin!.x : 0;
    const pOy = hasTiltedPlane ? effPlaneOrigin!.y : 0;
    const pOz = hasTiltedPlane ? effPlaneOrigin!.z : 0;
    const pSlopeX = hasTiltedPlane ? -effPlaneNormal!.x / effPlaneNormal!.y : 0;
    const pSlopeZ = hasTiltedPlane ? -effPlaneNormal!.z / effPlaneNormal!.y : 0;

    const carveThreshold =
      Number.isFinite(opts.carveToAirThreshold) ? (opts.carveToAirThreshold as number) : null;
    const isAirMat = matIdx === MAT_AIR;

    const s = this.samplesPerSide;
    const heights = this.heights;
    const materials = this.materials;
    const mask = this.mask;

    // Copy only the affected bounding box + 1-cell border into scratchHeights.
    if (opts.tool === 'smooth' || opts.tool === 'erode') {
      const cX0 = Math.max(0, ix0 - 1);
      const cX1 = Math.min(this.gridSize, ix1 + 1);
      const cZ0 = Math.max(0, iz0 - 1);
      const cZ1 = Math.min(this.gridSize, iz1 + 1);
      for (let gz = cZ0; gz <= cZ1; gz++) {
        const row = gz * s;
        for (let gx = cX0; gx <= cX1; gx++) {
          this.scratchHeights[row + gx] = heights[row + gx];
        }
      }
    }

    const heightStep = strength * 2.4;
    const originX = this.originX;
    const originZ = this.originZ;
    const invRadius = 1 / radius;
    const invRadiusSq = invRadius * invRadius;
    const shape = opts.shape;
    const tool = opts.tool;
    const sea = this.seaLevel;
    let changed = false;
    let clearedAny = false;

    for (let gz = iz0; gz <= iz1; gz++) {
      const wz = originZ + gz * cellSize;
      const dz = wz - rawWz;
      const absDz = Math.abs(dz);
      const dz2 = dz * dz;
      const rowBase = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const wx = originX + gx * cellSize;
        const dx = wx - rawWx;

        let falloff = 1;
        if (shape === 'sphere') {
          const normDistSq = (dx * dx + dz2) * invRadiusSq;
          if (normDistSq >= 1) continue;
          falloff = Math.sqrt(1 - normDistSq);
        } else if (shape === 'cylinder') {
          const normDistSq = (dx * dx + dz2) * invRadiusSq;
          if (normDistSq > 1) continue;
          if (normDistSq < 0.7225) {
            falloff = 1;
          } else {
            falloff = (1 - Math.sqrt(normDistSq)) / 0.15;
          }
        } else {
          const normDist = Math.max(Math.abs(dx), absDz) * invRadius;
          if (normDist > 1) continue;
          falloff = normDist < 0.8 ? 1 : (1 - normDist) / 0.2;
        }
        if (falloff <= 0) continue;

        const i = rowBase + gx;
        const curH = heights[i];
        const isSolid = mask[i] !== 0;

        if (ignoreWater && (materials[i] === MAT_WATER || (sea !== null && curH < sea && !isSolid))) {
          continue;
        }

        const cellPlaneY = hasTiltedPlane
          ? pOy + pSlopeX * (wx - pOx) + pSlopeZ * (wz - pOz)
          : planeTargetY;
        const cellFlattenTarget = (usePlaneLock ? cellPlaneY : baseTargetY) + pivotOffset;

        switch (tool) {
          case 'add': {
            if (isAirMat) {
              if (isSolid) {
                heights[i] = 0;
                materials[i] = MAT_AIR;
                mask[i] = 0;
                changed = true;
                clearedAny = true;
              }
              break;
            }
            let nextH = curH + heightStep * falloff;
            if (usePlaneLock) {
              nextH = Math.min(nextH, cellPlaneY + pivotOffset + brushHeight * 0.5);
            }
            heights[i] = clamp(nextH, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
            materials[i] = matIdx;
            mask[i] = 1;
            changed = true;
            break;
          }
          case 'subtract': {
            if (!isSolid) break;
            let nextH = curH - heightStep * falloff;
            if (usePlaneLock) {
              nextH = Math.max(nextH, cellPlaneY + pivotOffset - brushHeight * 0.5);
            }
            nextH = clamp(nextH, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
            if (carveThreshold !== null && nextH <= carveThreshold) {
              heights[i] = 0;
              materials[i] = MAT_AIR;
              mask[i] = 0;
              clearedAny = true;
            } else {
              heights[i] = nextH;
            }
            changed = true;
            break;
          }
          case 'grow': {
            if (isAirMat) break;
            const peak = Math.pow(falloff, 1.35);
            let nextH = curH + heightStep * 0.72 * peak;
            if (usePlaneLock) {
              nextH = Math.min(nextH, cellPlaneY + pivotOffset + brushHeight * 0.5);
            }
            heights[i] = clamp(nextH, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
            if (falloff > 0.35 || !isSolid) materials[i] = matIdx;
            mask[i] = 1;
            changed = true;
            break;
          }
          case 'erode': {
            if (!isSolid) break;
            const iL = rowBase + Math.max(0, gx - 1);
            const iR = rowBase + Math.min(this.gridSize, gx + 1);
            const iD = Math.max(0, gz - 1) * s + gx;
            const iU = Math.min(this.gridSize, gz + 1) * s + gx;
            const hL = mask[iL] ? this.scratchHeights[iL] : curH;
            const hR = mask[iR] ? this.scratchHeights[iR] : curH;
            const hD = mask[iD] ? this.scratchHeights[iD] : curH;
            const hU = mask[iU] ? this.scratchHeights[iU] : curH;
            const avg = (hL + hR + hD + hU) * 0.25;
            const localDiff = Math.max(0, curH - avg);
            const nextH = clamp(
              curH - (heightStep * 0.4 + localDiff * 0.5 * strength) * falloff,
              TERRAIN_MIN_Y,
              TERRAIN_MAX_Y,
            );
            if (carveThreshold !== null && nextH <= carveThreshold) {
              heights[i] = 0;
              materials[i] = MAT_AIR;
              mask[i] = 0;
              clearedAny = true;
            } else {
              heights[i] = nextH;
            }
            changed = true;
            break;
          }
          case 'smooth': {
            if (!isSolid) break;
            let sum = 0;
            let count = 0;
            const nz0 = Math.max(0, gz - 1);
            const nz1 = Math.min(this.gridSize, gz + 1);
            const nx0 = Math.max(0, gx - 1);
            const nx1 = Math.min(this.gridSize, gx + 1);
            for (let nz = nz0; nz <= nz1; nz++) {
              const nRow = nz * s;
              for (let nx = nx0; nx <= nx1; nx++) {
                const ni = nRow + nx;
                if (mask[ni]) {
                  sum += this.scratchHeights[ni];
                  count++;
                }
              }
            }
            const avg = count > 0 ? sum / count : curH;
            heights[i] = clamp(
              lerp(curH, avg, clamp(strength * falloff * 0.65, 0, 1)),
              TERRAIN_MIN_Y,
              TERRAIN_MAX_Y,
            );
            changed = true;
            break;
          }
          case 'flatten': {
            if (isAirMat) break;
            const blend = clamp(strength * falloff * 0.65, 0, 1);
            if (flattenMode === 'grow' && curH >= cellFlattenTarget) {
              break;
            }
            if (flattenMode === 'erode' && (!isSolid || curH <= cellFlattenTarget)) {
              break;
            }
            heights[i] = clamp(lerp(curH, cellFlattenTarget, blend), TERRAIN_MIN_Y, TERRAIN_MAX_Y);
            if (falloff > 0.4 || !isSolid) materials[i] = matIdx;
            mask[i] = 1;
            changed = true;
            break;
          }
          case 'paint': {
            if (!isSolid) break;
            if (isAirMat) {
              heights[i] = 0;
              materials[i] = MAT_AIR;
              mask[i] = 0;
              clearedAny = true;
            } else {
              materials[i] = matIdx;
            }
            changed = true;
            break;
          }
          case 'replace': {
            if (!isSolid) break;
            if (sourceMatIdx < 0 || materials[i] === sourceMatIdx) {
              if (isAirMat) {
                heights[i] = 0;
                materials[i] = MAT_AIR;
                mask[i] = 0;
                changed = true;
                clearedAny = true;
              } else if (materials[i] !== matIdx) {
                materials[i] = matIdx;
                changed = true;
              }
            }
            break;
          }
        }
      }
    }

    if (changed) {
      if (clearedAny) {
        this.recomputeHasTerrain();
      } else {
        this.hasTerrain = true;
      }
      this.version++;
    }
  }

  /**
   * Interpolates brush dabs continuously along a world-space drag segment (fromX, fromZ) -> (toX, toZ)
   * so fast pointer drags produce smooth strokes without dot gaps. Returns number of dabs applied.
   */
  applyBrushStroke(
    fromX: number,
    fromZ: number,
    toX: number,
    toZ: number,
    opts: Omit<TerrainApplyBrushOpts, 'wx' | 'wz'> & { spacing?: number },
  ): number {
    if (!Number.isFinite(fromX) || !Number.isFinite(fromZ) || !Number.isFinite(toX) || !Number.isFinite(toZ)) {
      return 0;
    }
    const radius = Math.max(this.cellSize, Number.isFinite(opts.radius) ? opts.radius : 12);
    const step =
      Number.isFinite(opts.spacing) && (opts.spacing as number) > 0
        ? Math.max(this.cellSize * 0.25, opts.spacing as number)
        : Math.max(this.cellSize * 0.5, radius * 0.35);
    const dx = toX - fromX;
    const dz = toZ - fromZ;
    const dist = Math.sqrt(dx * dx + dz * dz);
    const steps = dist < 1e-4 ? 1 : Math.min(128, Math.max(1, Math.ceil(dist / step)));

    // Lock auto-plane-lock to the stroke start point and normal for the entire drag (Studio 0.751 parity).
    let strokeOpts = opts;
    if ((opts.planeLock === true || opts.planeLock === 'auto') && !opts.planeNormal && this.hasTerrain) {
      const startY = Number.isFinite(opts.targetY)
        ? (opts.targetY as number)
        : this.getHeightAtWorld(fromX, fromZ);
      strokeOpts = {
        ...opts,
        planeOrigin: opts.planeOrigin ?? { x: fromX, y: startY, z: fromZ },
        planeNormal: this.getNormalAtWorld(fromX, fromZ),
      };
    }

    for (let k = 0; k <= steps; k++) {
      const t = steps > 0 ? k / steps : 1;
      this.applyBrush({
        ...strokeOpts,
        wx: fromX + dx * t,
        wz: fromZ + dz * t,
      });
    }
    return steps + 1;
  }

  /**
   * Computes the world-space ring/footprint of cells covered by a brush for viewport gizmo previews
   * without mutating terrain state.
   */
  getBrushPreviewCells(opts: {
    wx: number;
    wz: number;
    radius: number;
    shape: TerrainBrushShape;
    snapToVoxel?: boolean;
  }): Array<{ wx: number; wy: number; wz: number; falloff: number }> {
    if (!Number.isFinite(opts.wx) || !Number.isFinite(opts.wz)) return [];
    const cellSize = this.cellSize;
    const rawWx = opts.snapToVoxel
      ? Math.round((opts.wx - this.originX) / cellSize) * cellSize + this.originX
      : opts.wx;
    const rawWz = opts.snapToVoxel
      ? Math.round((opts.wz - this.originZ) / cellSize) * cellSize + this.originZ
      : opts.wz;
    const radius = Math.max(cellSize, Number.isFinite(opts.radius) ? opts.radius : 12);
    const invRadius = 1 / radius;
    const invRadiusSq = invRadius * invRadius;
    const ix0 = Math.max(0, Math.floor((rawWx - radius - this.originX) / cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((rawWx + radius - this.originX) / cellSize));
    const iz0 = Math.max(0, Math.floor((rawWz - radius - this.originZ) / cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((rawWz + radius - this.originZ) / cellSize));
    if (ix0 > ix1 || iz0 > iz1) return [];

    const out: Array<{ wx: number; wy: number; wz: number; falloff: number }> = [];
    const s = this.samplesPerSide;
    for (let gz = iz0; gz <= iz1; gz++) {
      const wz = this.originZ + gz * cellSize;
      const dz = wz - rawWz;
      const absDz = Math.abs(dz);
      const dz2 = dz * dz;
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const wx = this.originX + gx * cellSize;
        const dx = wx - rawWx;
        let falloff = 1;
        if (opts.shape === 'sphere') {
          const d2 = (dx * dx + dz2) * invRadiusSq;
          if (d2 >= 1) continue;
          falloff = Math.sqrt(1 - d2);
        } else if (opts.shape === 'cylinder') {
          const d2 = (dx * dx + dz2) * invRadiusSq;
          if (d2 > 1) continue;
          falloff = d2 < 0.7225 ? 1 : (1 - Math.sqrt(d2)) / 0.15;
        } else {
          const nd = Math.max(Math.abs(dx), absDz) * invRadius;
          if (nd > 1) continue;
          falloff = nd < 0.8 ? 1 : (1 - nd) / 0.2;
        }
        if (falloff <= 0) continue;
        const i = row + gx;
        out.push({ wx, wy: this.mask[i] ? this.heights[i] : 0, wz, falloff });
      }
    }
    return out;
  }

  replaceMaterialRegion(
    minX: number,
    minZ: number,
    maxX: number,
    maxZ: number,
    sourceMaterial: string,
    targetMaterial: string,
  ): number {
    if (!this.hasTerrain) return 0;
    if (!Number.isFinite(minX) || !Number.isFinite(minZ) || !Number.isFinite(maxX) || !Number.isFinite(maxZ)) {
      return 0;
    }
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
    if (ix0 > ix1 || iz0 > iz1) return 0;

    const srcIdx = this.getMaterialIndex(sourceMaterial);
    const dstIdx = this.getMaterialIndex(targetMaterial);
    if (srcIdx === dstIdx) return 0;

    let replaced = 0;
    const isAirDst = dstIdx === MAT_AIR;
    const s = this.samplesPerSide;
    for (let gz = iz0; gz <= iz1; gz++) {
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const i = row + gx;
        if (this.mask[i] && this.materials[i] === srcIdx) {
          if (isAirDst) {
            this.heights[i] = 0;
            this.materials[i] = MAT_AIR;
            this.mask[i] = 0;
          } else {
            this.materials[i] = dstIdx;
          }
          replaced++;
        }
      }
    }
    if (replaced > 0) {
      if (isAirDst) this.recomputeHasTerrain();
      this.version++;
    }
    return replaced;
  }

  fillRegion(minX: number, minZ: number, maxX: number, maxZ: number, height: number, material: string): void {
    if (!Number.isFinite(minX) || !Number.isFinite(minZ) || !Number.isFinite(maxX) || !Number.isFinite(maxZ)) {
      return;
    }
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

    const matIdx = this.getMaterialIndex(material);
    const h = Number.isFinite(height) ? clamp(height, TERRAIN_MIN_Y, TERRAIN_MAX_Y) : 0;
    const isAir = matIdx === MAT_AIR;
    const s = this.samplesPerSide;

    for (let gz = iz0; gz <= iz1; gz++) {
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const i = row + gx;
        this.heights[i] = isAir ? 0 : h;
        this.materials[i] = matIdx;
        this.mask[i] = isAir ? 0 : 1;
      }
    }
    if (isAir) {
      this.recomputeHasTerrain();
    } else {
      this.hasTerrain = true;
    }
    this.version++;
  }

  copyRegion(minX: number, minZ: number, maxX: number, maxZ: number): TerrainRegionClipboard | null {
    if (!Number.isFinite(minX) || !Number.isFinite(minZ) || !Number.isFinite(maxX) || !Number.isFinite(maxZ)) {
      return null;
    }
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const ix0 = Math.max(0, Math.floor((loX - this.originX) / this.cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((hiX - this.originX) / this.cellSize));
    const iz0 = Math.max(0, Math.floor((loZ - this.originZ) / this.cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((hiZ - this.originZ) / this.cellSize));
    if (ix0 > ix1 || iz0 > iz1) return null;

    const width = ix1 - ix0 + 1;
    const depth = iz1 - iz0 + 1;
    const total = width * depth;
    const heights = new Float32Array(total);
    const materials = new Uint8Array(total);
    const mask = new Uint8Array(total);
    const s = this.samplesPerSide;

    for (let dz = 0; dz < depth; dz++) {
      const srcRow = (iz0 + dz) * s;
      const dstRow = dz * width;
      for (let dx = 0; dx < width; dx++) {
        const si = srcRow + ix0 + dx;
        const di = dstRow + dx;
        heights[di] = this.heights[si];
        materials[di] = this.materials[si];
        mask[di] = this.mask[si];
      }
    }
    return { width, depth, cellSize: this.cellSize, heights, materials, mask };
  }

  pasteRegion(
    clip: TerrainRegionClipboard,
    targetX: number,
    targetZ: number,
    opts?: TerrainPasteRegionOpts,
  ): boolean {
    if (!clip || clip.width <= 0 || clip.depth <= 0) return false;
    if (!Number.isFinite(targetX) || !Number.isFinite(targetZ)) return false;

    const yOff = Number.isFinite(opts?.targetYOffset) ? (opts!.targetYOffset as number) : 0;
    const mergeEmpty = opts?.mergeEmpty !== undefined ? Boolean(opts.mergeEmpty) : true;
    const rot = opts?.rotationDeg ?? 0;
    const outW = rot === 90 || rot === 270 ? clip.depth : clip.width;
    const outD = rot === 90 || rot === 270 ? clip.width : clip.depth;

    const startGx = Math.round((targetX - this.originX) / this.cellSize);
    const startGz = Math.round((targetZ - this.originZ) / this.cellSize);
    const s = this.samplesPerSide;
    let changed = false;

    for (let dz = 0; dz < outD; dz++) {
      const gz = startGz + dz;
      if (gz < 0 || gz > this.gridSize) continue;
      const dstRow = gz * s;
      for (let dx = 0; dx < outW; dx++) {
        const gx = startGx + dx;
        if (gx < 0 || gx > this.gridSize) continue;

        let sx = dx;
        let sz = dz;
        if (rot === 90) {
          sx = dz;
          sz = clip.depth - 1 - dx;
        } else if (rot === 180) {
          sx = clip.width - 1 - dx;
          sz = clip.depth - 1 - dz;
        } else if (rot === 270) {
          sx = clip.width - 1 - dz;
          sz = dx;
        }

        const si = sz * clip.width + sx;
        const sm = clip.mask[si];
        if (!sm && mergeEmpty) continue;

        const di = dstRow + gx;
        if (!sm) {
          this.heights[di] = 0;
          this.materials[di] = MAT_AIR;
          this.mask[di] = 0;
        } else {
          this.heights[di] = clamp(clip.heights[si] + yOff, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
          this.materials[di] = clip.materials[si];
          this.mask[di] = 1;
        }
        changed = true;
      }
    }

    if (changed) {
      this.recomputeHasTerrain();
      this.version++;
    }
    return changed;
  }

  moveRegion(
    minX: number,
    minZ: number,
    maxX: number,
    maxZ: number,
    deltaX: number,
    deltaY: number,
    deltaZ: number,
    mergeEmpty = true,
  ): boolean {
    if (!Number.isFinite(deltaX) || !Number.isFinite(deltaY) || !Number.isFinite(deltaZ)) return false;
    const clip = this.copyRegion(minX, minZ, maxX, maxZ);
    if (!clip) return false;
    const loX = Math.min(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    this.clearRegion(minX, minZ, maxX, maxZ);
    return this.pasteRegion(clip, loX + deltaX, loZ + deltaZ, {
      targetYOffset: deltaY,
      mergeEmpty,
    });
  }

  rotateRegion(
    minX: number,
    minZ: number,
    maxX: number,
    maxZ: number,
    rotationDeg: 0 | 90 | 180 | 270,
  ): boolean {
    const clip = this.copyRegion(minX, minZ, maxX, maxZ);
    if (!clip) return false;
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const centerX = (loX + hiX) * 0.5;
    const centerZ = (loZ + hiZ) * 0.5;
    const outW = rotationDeg === 90 || rotationDeg === 270 ? clip.depth : clip.width;
    const outD = rotationDeg === 90 || rotationDeg === 270 ? clip.width : clip.depth;
    const targetX = centerX - ((outW - 1) * this.cellSize) * 0.5;
    const targetZ = centerZ - ((outD - 1) * this.cellSize) * 0.5;
    this.clearRegion(minX, minZ, maxX, maxZ);
    return this.pasteRegion(clip, targetX, targetZ, { rotationDeg, mergeEmpty: false });
  }

  resizeRegion(
    minX: number,
    minZ: number,
    maxX: number,
    maxZ: number,
    newSizeX: number,
    newSizeZ: number,
    scaleY = 1,
  ): boolean {
    if (
      !Number.isFinite(newSizeX) ||
      !Number.isFinite(newSizeZ) ||
      newSizeX <= 0 ||
      newSizeZ <= 0
    ) {
      return false;
    }
    const clip = this.copyRegion(minX, minZ, maxX, maxZ);
    if (!clip) return false;

    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const centerX = (loX + hiX) * 0.5;
    const centerZ = (loZ + hiZ) * 0.5;
    const yScale = Number.isFinite(scaleY) ? clamp(scaleY, 0.05, 16) : 1;

    const dstMinX = centerX - newSizeX * 0.5;
    const dstMaxX = centerX + newSizeX * 0.5;
    const dstMinZ = centerZ - newSizeZ * 0.5;
    const dstMaxZ = centerZ + newSizeZ * 0.5;

    const ix0 = Math.max(0, Math.floor((dstMinX - this.originX) / this.cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((dstMaxX - this.originX) / this.cellSize));
    const iz0 = Math.max(0, Math.floor((dstMinZ - this.originZ) / this.cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((dstMaxZ - this.originZ) / this.cellSize));
    if (ix0 > ix1 || iz0 > iz1) return false;

    this.clearRegion(minX, minZ, maxX, maxZ);

    const outW = Math.max(1, ix1 - ix0);
    const outD = Math.max(1, iz1 - iz0);
    const s = this.samplesPerSide;
    let changed = false;

    for (let gz = iz0; gz <= iz1; gz++) {
      const v = outD > 0 ? (gz - iz0) / outD : 0;
      const fz = clamp(v, 0, 1) * (clip.depth - 1);
      const z0 = Math.floor(fz);
      const z1 = Math.min(clip.depth - 1, z0 + 1);
      const tz = fz - z0;
      const nz = Math.round(fz);
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const u = outW > 0 ? (gx - ix0) / outW : 0;
        const fx = clamp(u, 0, 1) * (clip.width - 1);
        const x0 = Math.floor(fx);
        const x1 = Math.min(clip.width - 1, x0 + 1);
        const tx = fx - x0;
        const nx = Math.round(fx);

        const ni = nz * clip.width + nx;
        const di = row + gx;
        if (!clip.mask[ni]) {
          this.heights[di] = 0;
          this.materials[di] = MAT_AIR;
          this.mask[di] = 0;
          changed = true;
          continue;
        }

        const i00 = z0 * clip.width + x0;
        const i10 = z0 * clip.width + x1;
        const i01 = z1 * clip.width + x0;
        const i11 = z1 * clip.width + x1;
        const hRef = clip.heights[ni];
        const h00 = clip.mask[i00] ? clip.heights[i00] : hRef;
        const h10 = clip.mask[i10] ? clip.heights[i10] : hRef;
        const h01 = clip.mask[i01] ? clip.heights[i01] : hRef;
        const h11 = clip.mask[i11] ? clip.heights[i11] : hRef;
        const h = lerp(lerp(h00, h10, tx), lerp(h01, h11, tx), tz) * yScale;

        this.heights[di] = clamp(h, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
        this.materials[di] = clip.materials[ni];
        this.mask[di] = 1;
        changed = true;
      }
    }

    if (changed) {
      this.recomputeHasTerrain();
      this.version++;
    }
    return changed;
  }

  fillBlock(
    centerX: number,
    centerY: number,
    centerZ: number,
    sizeX: number,
    sizeY: number,
    sizeZ: number,
    material: string,
  ): void {
    if (
      !Number.isFinite(centerX) ||
      !Number.isFinite(centerY) ||
      !Number.isFinite(centerZ) ||
      !Number.isFinite(sizeX) ||
      !Number.isFinite(sizeY) ||
      !Number.isFinite(sizeZ) ||
      sizeX <= 0 ||
      sizeY <= 0 ||
      sizeZ <= 0
    ) {
      return;
    }
    const halfX = sizeX * 0.5;
    const halfZ = sizeZ * 0.5;
    const topY = clamp(centerY + sizeY * 0.5, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
    this.fillRegion(centerX - halfX, centerZ - halfZ, centerX + halfX, centerZ + halfZ, topY, material);
  }

  fillBall(centerX: number, centerY: number, centerZ: number, radius: number, material: string): void {
    if (
      !Number.isFinite(centerX) ||
      !Number.isFinite(centerY) ||
      !Number.isFinite(centerZ) ||
      !Number.isFinite(radius) ||
      radius <= 0
    ) {
      return;
    }
    const cellSize = this.cellSize;
    const ix0 = Math.max(0, Math.floor((centerX - radius - this.originX) / cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((centerX + radius - this.originX) / cellSize));
    const iz0 = Math.max(0, Math.floor((centerZ - radius - this.originZ) / cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((centerZ + radius - this.originZ) / cellSize));
    if (ix0 > ix1 || iz0 > iz1) return;

    const matIdx = this.getMaterialIndex(material);
    const isAir = matIdx === MAT_AIR;
    const r2 = radius * radius;
    const s = this.samplesPerSide;
    let changed = false;

    for (let gz = iz0; gz <= iz1; gz++) {
      const dz = this.originZ + gz * cellSize - centerZ;
      const dz2 = dz * dz;
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const dx = this.originX + gx * cellSize - centerX;
        const d2 = dx * dx + dz2;
        if (d2 > r2) continue;
        const i = row + gx;
        if (isAir) {
          if (this.mask[i]) {
            this.heights[i] = 0;
            this.materials[i] = MAT_AIR;
            this.mask[i] = 0;
            changed = true;
          }
        } else {
          const domeY = clamp(centerY + Math.sqrt(r2 - d2), TERRAIN_MIN_Y, TERRAIN_MAX_Y);
          if (!this.mask[i] || domeY >= this.heights[i]) {
            this.heights[i] = domeY;
            this.materials[i] = matIdx;
            this.mask[i] = 1;
            changed = true;
          }
        }
      }
    }

    if (changed) {
      if (isAir) this.recomputeHasTerrain();
      else this.hasTerrain = true;
      this.version++;
    }
  }

  fillCylinder(
    centerX: number,
    centerY: number,
    centerZ: number,
    height: number,
    radius: number,
    material: string,
  ): void {
    if (
      !Number.isFinite(centerX) ||
      !Number.isFinite(centerY) ||
      !Number.isFinite(centerZ) ||
      !Number.isFinite(height) ||
      !Number.isFinite(radius) ||
      height <= 0 ||
      radius <= 0
    ) {
      return;
    }
    const cellSize = this.cellSize;
    const ix0 = Math.max(0, Math.floor((centerX - radius - this.originX) / cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((centerX + radius - this.originX) / cellSize));
    const iz0 = Math.max(0, Math.floor((centerZ - radius - this.originZ) / cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((centerZ + radius - this.originZ) / cellSize));
    if (ix0 > ix1 || iz0 > iz1) return;

    const matIdx = this.getMaterialIndex(material);
    const isAir = matIdx === MAT_AIR;
    const topY = clamp(centerY + height * 0.5, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
    const r2 = radius * radius;
    const s = this.samplesPerSide;
    let changed = false;

    for (let gz = iz0; gz <= iz1; gz++) {
      const dz = this.originZ + gz * cellSize - centerZ;
      const dz2 = dz * dz;
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const dx = this.originX + gx * cellSize - centerX;
        if (dx * dx + dz2 > r2) continue;
        const i = row + gx;
        if (isAir) {
          if (this.mask[i]) {
            this.heights[i] = 0;
            this.materials[i] = MAT_AIR;
            this.mask[i] = 0;
            changed = true;
          }
        } else {
          this.heights[i] = topY;
          this.materials[i] = matIdx;
          this.mask[i] = 1;
          changed = true;
        }
      }
    }

    if (changed) {
      if (isAir) this.recomputeHasTerrain();
      else this.hasTerrain = true;
      this.version++;
    }
  }

  fillWedge(
    centerX: number,
    centerY: number,
    centerZ: number,
    sizeX: number,
    sizeY: number,
    sizeZ: number,
    material: string,
    yawDeg = 0,
  ): void {
    if (
      !Number.isFinite(centerX) ||
      !Number.isFinite(centerY) ||
      !Number.isFinite(centerZ) ||
      !Number.isFinite(sizeX) ||
      !Number.isFinite(sizeY) ||
      !Number.isFinite(sizeZ) ||
      sizeX <= 0 ||
      sizeY <= 0 ||
      sizeZ <= 0
    ) {
      return;
    }
    const rad = (Number.isFinite(yawDeg) ? yawDeg : 0) * (Math.PI / 180);
    const cosY = Math.cos(rad);
    const sinY = Math.sin(rad);
    const halfX = sizeX * 0.5;
    const halfZ = sizeZ * 0.5;
    const boundR = Math.hypot(halfX, halfZ);
    const cellSize = this.cellSize;
    const ix0 = Math.max(0, Math.floor((centerX - boundR - this.originX) / cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((centerX + boundR - this.originX) / cellSize));
    const iz0 = Math.max(0, Math.floor((centerZ - boundR - this.originZ) / cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((centerZ + boundR - this.originZ) / cellSize));
    if (ix0 > ix1 || iz0 > iz1) return;

    const matIdx = this.getMaterialIndex(material);
    const isAir = matIdx === MAT_AIR;
    const baseY = centerY - sizeY * 0.5;
    const s = this.samplesPerSide;
    let changed = false;

    for (let gz = iz0; gz <= iz1; gz++) {
      const dz = this.originZ + gz * cellSize - centerZ;
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const dx = this.originX + gx * cellSize - centerX;
        // Transform world offset into wedge local XZ.
        const lx = dx * cosY + dz * sinY;
        const lz = -dx * sinY + dz * cosY;
        if (Math.abs(lx) > halfX || Math.abs(lz) > halfZ) continue;
        const tSlope = clamp((lz + halfZ) / sizeZ, 0, 1);
        const wedgeY = clamp(baseY + tSlope * sizeY, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
        const i = row + gx;
        if (isAir) {
          if (this.mask[i]) {
            this.heights[i] = 0;
            this.materials[i] = MAT_AIR;
            this.mask[i] = 0;
            changed = true;
          }
        } else {
          this.heights[i] = wedgeY;
          this.materials[i] = matIdx;
          this.mask[i] = 1;
          changed = true;
        }
      }
    }

    if (changed) {
      if (isAir) this.recomputeHasTerrain();
      else this.hasTerrain = true;
      this.version++;
    }
  }

  /** Converts a Roblox BasePart primitive (Block/Ball/Cylinder/Wedge) into Terrain voxels. */
  fillPart(
    part: {
      shape?: string;
      x: number;
      y: number;
      z: number;
      sx: number;
      sy: number;
      sz: number;
      yawDeg?: number;
    },
    material: string,
  ): void {
    if (!part) return;
    const shape = String(part.shape || 'Block').trim().toLowerCase();
    if (shape === 'ball' || shape === 'sphere') {
      const r = Math.min(part.sx, part.sy, part.sz) * 0.5;
      this.fillBall(part.x, part.y, part.z, r, material);
    } else if (shape === 'cylinder') {
      const r = Math.min(part.sx, part.sz) * 0.5;
      this.fillCylinder(part.x, part.y, part.z, part.sy, r, material);
    } else if (shape === 'wedge') {
      this.fillWedge(part.x, part.y, part.z, part.sx, part.sy, part.sz, material, part.yawDeg ?? 0);
    } else {
      this.fillBlock(part.x, part.y, part.z, part.sx, part.sy, part.sz, material);
    }
  }

  countCells(): number {
    if (!this.hasTerrain) return 0;
    let count = 0;
    const mask = this.mask;
    for (let i = 0; i < mask.length; i++) {
      if (mask[i]) count++;
    }
    return count;
  }

  getBounds(): TerrainBounds | null {
    if (!this.hasTerrain) return null;
    const s = this.samplesPerSide;
    let minGx = s;
    let maxGx = -1;
    let minGz = s;
    let maxGz = -1;
    let minY = Infinity;
    let maxY = -Infinity;

    for (let gz = 0; gz < s; gz++) {
      const row = gz * s;
      for (let gx = 0; gx < s; gx++) {
        const i = row + gx;
        if (!this.mask[i]) continue;
        if (gx < minGx) minGx = gx;
        if (gx > maxGx) maxGx = gx;
        if (gz < minGz) minGz = gz;
        if (gz > maxGz) maxGz = gz;
        const h = this.heights[i];
        if (h < minY) minY = h;
        if (h > maxY) maxY = h;
      }
    }
    if (maxGx < minGx) return null;
    return {
      minX: this.originX + minGx * this.cellSize,
      maxX: this.originX + maxGx * this.cellSize,
      minY,
      maxY,
      minZ: this.originZ + minGz * this.cellSize,
      maxZ: this.originZ + maxGz * this.cellSize,
    };
  }

  applySeaLevelRegion(
    minX: number,
    minZ: number,
    maxX: number,
    maxZ: number,
    targetY: number,
  ): number {
    if (
      !Number.isFinite(minX) ||
      !Number.isFinite(minZ) ||
      !Number.isFinite(maxX) ||
      !Number.isFinite(maxZ) ||
      !Number.isFinite(targetY)
    ) {
      return 0;
    }
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const ix0 = Math.max(0, Math.floor((loX - this.originX) / this.cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((hiX - this.originX) / this.cellSize));
    const iz0 = Math.max(0, Math.floor((loZ - this.originZ) / this.cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((hiZ - this.originZ) / this.cellSize));
    if (ix0 > ix1 || iz0 > iz1) return 0;

    const clampedY = clamp(targetY, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
    const s = this.samplesPerSide;
    let filled = 0;

    for (let gz = iz0; gz <= iz1; gz++) {
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const i = row + gx;
        if (!this.mask[i] || (this.materials[i] === MAT_WATER && this.heights[i] < clampedY)) {
          this.heights[i] = clampedY;
          this.materials[i] = MAT_WATER;
          this.mask[i] = 1;
          filled++;
        }
      }
    }

    this.seaLevel = clampedY;
    this.hasTerrain = true;
    this.version++;
    return filled;
  }

  evaporateWaterRegion(minX: number, minZ: number, maxX: number, maxZ: number): number {
    if (!Number.isFinite(minX) || !Number.isFinite(minZ) || !Number.isFinite(maxX) || !Number.isFinite(maxZ)) {
      return 0;
    }
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const ix0 = Math.max(0, Math.floor((loX - this.originX) / this.cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((hiX - this.originX) / this.cellSize));
    const iz0 = Math.max(0, Math.floor((loZ - this.originZ) / this.cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((hiZ - this.originZ) / this.cellSize));
    if (ix0 > ix1 || iz0 > iz1) return 0;

    const s = this.samplesPerSide;
    let removed = 0;
    for (let gz = iz0; gz <= iz1; gz++) {
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const i = row + gx;
        if (this.mask[i] && this.materials[i] === MAT_WATER) {
          this.heights[i] = 0;
          this.materials[i] = MAT_AIR;
          this.mask[i] = 0;
          removed++;
        }
      }
    }
    const coversAll = ix0 === 0 && ix1 === this.gridSize && iz0 === 0 && iz1 === this.gridSize;
    if (this.seaLevel !== null) {
      let anyWaterLeft = false;
      if (!coversAll) {
        const total = this.mask.length;
        for (let i = 0; i < total; i++) {
          if (this.mask[i] && this.materials[i] === MAT_WATER) {
            anyWaterLeft = true;
            break;
          }
        }
      }
      if (coversAll || !anyWaterLeft) {
        this.seaLevel = null;
        if (removed === 0) removed = 1;
      }
    }
    if (removed > 0) {
      this.recomputeHasTerrain();
      this.version++;
    }
    return removed;
  }

  smoothRegion(
    minX: number,
    minZ: number,
    maxX: number,
    maxZ: number,
    iterations = 1,
    strength = 0.65,
  ): boolean {
    if (!this.hasTerrain) return false;
    if (!Number.isFinite(minX) || !Number.isFinite(minZ) || !Number.isFinite(maxX) || !Number.isFinite(maxZ)) {
      return false;
    }
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const ix0 = Math.max(0, Math.floor((loX - this.originX) / this.cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((hiX - this.originX) / this.cellSize));
    const iz0 = Math.max(0, Math.floor((loZ - this.originZ) / this.cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((hiZ - this.originZ) / this.cellSize));
    if (ix0 > ix1 || iz0 > iz1) return false;

    const iters = Number.isFinite(iterations) ? clamp(Math.floor(iterations), 1, 16) : 1;
    const blend = Number.isFinite(strength) ? clamp(strength, 0.01, 1.0) : 0.65;
    const s = this.samplesPerSide;
    const cX0 = Math.max(0, ix0 - 1);
    const cX1 = Math.min(this.gridSize, ix1 + 1);
    const cZ0 = Math.max(0, iz0 - 1);
    const cZ1 = Math.min(this.gridSize, iz1 + 1);
    let changed = false;

    for (let it = 0; it < iters; it++) {
      for (let gz = cZ0; gz <= cZ1; gz++) {
        const row = gz * s;
        for (let gx = cX0; gx <= cX1; gx++) {
          this.scratchHeights[row + gx] = this.heights[row + gx];
        }
      }
      for (let gz = iz0; gz <= iz1; gz++) {
        const row = gz * s;
        const nz0 = Math.max(0, gz - 1);
        const nz1 = Math.min(this.gridSize, gz + 1);
        for (let gx = ix0; gx <= ix1; gx++) {
          const i = row + gx;
          if (!this.mask[i]) continue;
          const nx0 = Math.max(0, gx - 1);
          const nx1 = Math.min(this.gridSize, gx + 1);
          let sum = 0;
          let count = 0;
          for (let nz = nz0; nz <= nz1; nz++) {
            const nRow = nz * s;
            for (let nx = nx0; nx <= nx1; nx++) {
              const ni = nRow + nx;
              if (this.mask[ni]) {
                sum += this.scratchHeights[ni];
                count++;
              }
            }
          }
          if (count > 0) {
            this.heights[i] = lerp(this.scratchHeights[i], sum / count, blend);
            changed = true;
          }
        }
      }
    }

    if (changed) {
      this.version++;
    }
    return changed;
  }

  erodeRegion(
    minX: number,
    minZ: number,
    maxX: number,
    maxZ: number,
    iterations = 1,
    strength = 0.6,
  ): boolean {
    if (!this.hasTerrain) return false;
    if (!Number.isFinite(minX) || !Number.isFinite(minZ) || !Number.isFinite(maxX) || !Number.isFinite(maxZ)) {
      return false;
    }
    const loX = Math.min(minX, maxX);
    const hiX = Math.max(minX, maxX);
    const loZ = Math.min(minZ, maxZ);
    const hiZ = Math.max(minZ, maxZ);
    const ix0 = Math.max(0, Math.floor((loX - this.originX) / this.cellSize));
    const ix1 = Math.min(this.gridSize, Math.ceil((hiX - this.originX) / this.cellSize));
    const iz0 = Math.max(0, Math.floor((loZ - this.originZ) / this.cellSize));
    const iz1 = Math.min(this.gridSize, Math.ceil((hiZ - this.originZ) / this.cellSize));
    if (ix0 > ix1 || iz0 > iz1) return false;

    const iters = Number.isFinite(iterations) ? clamp(Math.floor(iterations), 1, 16) : 1;
    const str = Number.isFinite(strength) ? clamp(strength, 0.01, 2.0) : 0.6;
    const baseDrop = str * 2.4 * 0.4;
    const s = this.samplesPerSide;
    const cX0 = Math.max(0, ix0 - 1);
    const cX1 = Math.min(this.gridSize, ix1 + 1);
    const cZ0 = Math.max(0, iz0 - 1);
    const cZ1 = Math.min(this.gridSize, iz1 + 1);
    let changed = false;

    for (let it = 0; it < iters; it++) {
      for (let gz = cZ0; gz <= cZ1; gz++) {
        const row = gz * s;
        for (let gx = cX0; gx <= cX1; gx++) {
          this.scratchHeights[row + gx] = this.heights[row + gx];
        }
      }
      for (let gz = iz0; gz <= iz1; gz++) {
        const row = gz * s;
        const zPrev = gz > 0 ? gz - 1 : 0;
        const zNext = gz < this.gridSize ? gz + 1 : this.gridSize;
        for (let gx = ix0; gx <= ix1; gx++) {
          const i = row + gx;
          if (!this.mask[i]) continue;
          const curH = this.scratchHeights[i];
          const iL = row + (gx > 0 ? gx - 1 : 0);
          const iR = row + (gx < this.gridSize ? gx + 1 : this.gridSize);
          const iD = zPrev * s + gx;
          const iU = zNext * s + gx;
          const hL = this.mask[iL] ? this.scratchHeights[iL] : curH;
          const hR = this.mask[iR] ? this.scratchHeights[iR] : curH;
          const hD = this.mask[iD] ? this.scratchHeights[iD] : curH;
          const hU = this.mask[iU] ? this.scratchHeights[iU] : curH;
          const avg = (hL + hR + hD + hU) * 0.25;
          const localDiff = Math.max(0, curH - avg);
          this.heights[i] = clamp(curH - (baseDrop + localDiff * 0.5 * str), TERRAIN_MIN_Y, TERRAIN_MAX_Y);
          changed = true;
        }
      }
    }

    if (changed) {
      this.version++;
    }
    return changed;
  }

  exportHeightmap(opts?: { minHeight?: number; maxHeight?: number }): TerrainHeightmapPixels {
    const s = this.samplesPerSide;
    const data = new Uint8ClampedArray(s * s * 4);
    const bounds = this.getBounds();
    const minH = Number.isFinite(opts?.minHeight)
      ? (opts!.minHeight as number)
      : bounds
        ? bounds.minY
        : 0;
    const maxH = Number.isFinite(opts?.maxHeight)
      ? (opts!.maxHeight as number)
      : bounds
        ? Math.max(bounds.maxY, minH + 1)
        : 64;
    const span = Math.max(1e-5, maxH - minH);

    for (let i = 0; i < s * s; i++) {
      const o = i * 4;
      if (!this.mask[i]) {
        data[o] = 0;
        data[o + 1] = 0;
        data[o + 2] = 0;
        data[o + 3] = 0;
        continue;
      }
      const v = Math.round(clamp((this.heights[i] - minH) / span, 0, 1) * 255);
      data[o] = v;
      data[o + 1] = v;
      data[o + 2] = v;
      data[o + 3] = 255;
    }
    return { width: s, height: s, data };
  }

  exportColormap(): TerrainHeightmapPixels {
    const s = this.samplesPerSide;
    const data = new Uint8ClampedArray(s * s * 4);
    for (let i = 0; i < s * s; i++) {
      const o = i * 4;
      if (!this.mask[i]) {
        data[o] = 0;
        data[o + 1] = 0;
        data[o + 2] = 0;
        data[o + 3] = 0;
        continue;
      }
      const rgb = this.getMaterialRgb(this.materials[i]);
      data[o] = Math.round(rgb[0] * 255);
      data[o + 1] = Math.round(rgb[1] * 255);
      data[o + 2] = Math.round(rgb[2] * 255);
      data[o + 3] = 255;
    }
    return { width: s, height: s, data };
  }

  getMaterialStats(): Record<string, number> {
    const stats: Record<string, number> = {};
    if (!this.hasTerrain) return stats;
    const total = this.mask.length;
    for (let i = 0; i < total; i++) {
      if (!this.mask[i]) continue;
      const mat = TERRAIN_MATERIALS[this.materials[i]] || TERRAIN_MATERIALS[0];
      stats[mat.name] = (stats[mat.name] || 0) + 1;
    }
    return stats;
  }

  getStats(): {
    hasTerrain: boolean;
    version: number;
    cellCount: number;
    quadCount: number;
    seaLevel: number | null;
    bounds: TerrainBounds | null;
    history: { undoCount: number; redoCount: number; maxHistory: number };
  } {
    const nCells = this.gridSize;
    const s = this.samplesPerSide;
    const mask = this.mask;
    let quadCount = 0;
    if (this.hasTerrain) {
      for (let gz = 0; gz < nCells; gz++) {
        const row0 = gz * s;
        const row1 = row0 + s;
        for (let gx = 0; gx < nCells; gx++) {
          if (mask[row0 + gx] && mask[row1 + gx] && mask[row1 + gx + 1] && mask[row0 + gx + 1]) {
            quadCount++;
          }
        }
      }
    }
    return {
      hasTerrain: this.hasTerrain,
      version: this.version,
      cellCount: this.countCells(),
      quadCount,
      seaLevel: this.seaLevel,
      bounds: this.getBounds(),
      history: this.getHistoryState(),
    };
  }

  clone(): StudioTerrainEngine {
    const copy = new StudioTerrainEngine();
    copy.restore(this.snapshot());
    return copy;
  }

  mergeTerrain(other: StudioTerrainEngine, offsetX = 0, offsetY = 0, offsetZ = 0): number {
    if (!other || !other.hasTerrain) return 0;
    const ox = Number.isFinite(offsetX) ? offsetX : 0;
    const oy = Number.isFinite(offsetY) ? offsetY : 0;
    const oz = Number.isFinite(offsetZ) ? offsetZ : 0;
    const s = other.samplesPerSide;
    const cs = this.cellSize;
    let merged = 0;

    for (let gz = 0; gz < s; gz++) {
      const srcWz = other.originZ + gz * other.cellSize + oz;
      const dstGz = Math.round((srcWz - this.originZ) / cs);
      if (dstGz < 0 || dstGz > this.gridSize) continue;
      const srcRow = gz * s;
      const dstRow = dstGz * this.samplesPerSide;
      for (let gx = 0; gx < s; gx++) {
        const si = srcRow + gx;
        if (!other.mask[si]) continue;
        const srcWx = other.originX + gx * other.cellSize + ox;
        const dstGx = Math.round((srcWx - this.originX) / cs);
        if (dstGx < 0 || dstGx > this.gridSize) continue;
        const di = dstRow + dstGx;
        const h = clamp(other.heights[si] + oy, TERRAIN_MIN_Y, TERRAIN_MAX_Y);
        if (!this.mask[di] || h >= this.heights[di]) {
          this.heights[di] = h;
          this.materials[di] = other.materials[si];
          this.mask[di] = 1;
          merged++;
        }
      }
    }

    if (merged > 0) {
      this.hasTerrain = true;
      this.version++;
    }
    return merged;
  }

  clearRegion(minX: number, minZ: number, maxX: number, maxZ: number): void {
    if (!Number.isFinite(minX) || !Number.isFinite(minZ) || !Number.isFinite(maxX) || !Number.isFinite(maxZ)) {
      return;
    }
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

    const s = this.samplesPerSide;
    for (let gz = iz0; gz <= iz1; gz++) {
      const row = gz * s;
      for (let gx = ix0; gx <= ix1; gx++) {
        const i = row + gx;
        this.heights[i] = 0;
        this.mask[i] = 0;
      }
    }
    this.recomputeHasTerrain();
    this.version++;
  }

  snapshot(): TerrainSnapshot {
    let materialColors: Record<number, [number, number, number]> | undefined;
    if (this.materialColorOverrides.size > 0) {
      materialColors = {};
      for (const [id, rgb] of this.materialColorOverrides) {
        materialColors[id] = [rgb[0], rgb[1], rgb[2]];
      }
    }
    return {
      heights: new Float32Array(this.heights),
      materials: new Uint8Array(this.materials),
      seaLevel: this.seaLevel,
      hasTerrain: this.hasTerrain,
      mask: new Uint8Array(this.mask),
      originX: this.originX,
      originZ: this.originZ,
      cellSize: this.cellSize,
      waterColor: [this.waterColor[0], this.waterColor[1], this.waterColor[2]],
      waterTransparency: this.waterTransparency,
      waterReflectance: this.waterReflectance,
      waterWaveSize: this.waterWaveSize,
      waterWaveSpeed: this.waterWaveSpeed,
      decoration: this.decoration,
      grassLength: this.grassLength,
      materialColors,
    };
  }

  restore(snap: TerrainSnapshot): void {
    if (!snap || !snap.heights || !snap.materials) return;
    const total = this.heights.length;
    if (snap.heights.length === total) {
      this.heights.set(snap.heights);
    } else {
      this.heights.fill(0);
      this.heights.set(snap.heights.subarray(0, Math.min(total, snap.heights.length)));
    }
    if (snap.materials.length === total) {
      this.materials.set(snap.materials);
    } else {
      this.materials.fill(MAT_GRASS);
      this.materials.set(snap.materials.subarray(0, Math.min(total, snap.materials.length)));
    }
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
    this.seaLevel = snap.seaLevel !== null && Number.isFinite(snap.seaLevel) ? snap.seaLevel : null;
    this.hasTerrain = Boolean(snap.hasTerrain);
    if (snap.waterColor && snap.waterColor.length >= 3) {
      this.waterColor = [
        clamp(Number.isFinite(snap.waterColor[0]) ? snap.waterColor[0] : DEFAULT_WATER_COLOR[0], 0, 1),
        clamp(Number.isFinite(snap.waterColor[1]) ? snap.waterColor[1] : DEFAULT_WATER_COLOR[1], 0, 1),
        clamp(Number.isFinite(snap.waterColor[2]) ? snap.waterColor[2] : DEFAULT_WATER_COLOR[2], 0, 1),
      ];
    }
    if (Number.isFinite(snap.waterTransparency)) {
      this.waterTransparency = clamp(snap.waterTransparency as number, 0, 1);
    }
    if (Number.isFinite(snap.waterReflectance)) {
      this.waterReflectance = clamp(snap.waterReflectance as number, 0, 1);
    }
    if (Number.isFinite(snap.waterWaveSize)) {
      this.waterWaveSize = clamp(snap.waterWaveSize as number, 0, 1);
    }
    if (Number.isFinite(snap.waterWaveSpeed)) {
      this.waterWaveSpeed = clamp(snap.waterWaveSpeed as number, 0, 100);
    }
    if (typeof snap.decoration === 'boolean') {
      this.decoration = snap.decoration;
    }
    if (Number.isFinite(snap.grassLength)) {
      this.grassLength = clamp(snap.grassLength as number, 0.1, 1.0);
    }
    this.materialColorOverrides.clear();
    if (snap.materialColors) {
      for (const [k, rgb] of Object.entries(snap.materialColors)) {
        const id = Number(k);
        if (Number.isInteger(id) && id >= 0 && id < TERRAIN_MATERIALS.length && id !== MAT_AIR && rgb && rgb.length >= 3) {
          this.materialColorOverrides.set(id, [
            clamp(Number.isFinite(rgb[0]) ? rgb[0] : 0, 0, 1),
            clamp(Number.isFinite(rgb[1]) ? rgb[1] : 0, 0, 1),
            clamp(Number.isFinite(rgb[2]) ? rgb[2] : 0, 0, 1),
          ]);
        }
      }
    }
    this.version++;
  }

  serializeToJSON(): string {
    const snap = this.snapshot();
    // Run-length encode mask and materials for compact JSON persistence; store heights only for masked cells.
    const maskRle: number[] = [];
    const matRle: number[] = [];
    const maskedHeights: number[] = [];
    const mask = snap.mask!;
    const mats = snap.materials;
    const heights = snap.heights;
    const total = mask.length;

    let i = 0;
    while (i < total) {
      const mVal = mask[i];
      let run = 1;
      while (i + run < total && mask[i + run] === mVal) run++;
      maskRle.push(mVal, run);
      i += run;
    }

    i = 0;
    while (i < total) {
      const matVal = mats[i];
      let run = 1;
      while (i + run < total && mats[i + run] === matVal) run++;
      matRle.push(matVal, run);
      i += run;
    }

    for (let k = 0; k < total; k++) {
      if (mask[k]) {
        maskedHeights.push(Math.round(heights[k] * 1000) / 1000);
      }
    }

    return JSON.stringify({
      v: 1,
      gridSize: this.gridSize,
      cellSize: snap.cellSize,
      originX: snap.originX,
      originZ: snap.originZ,
      hasTerrain: snap.hasTerrain,
      seaLevel: snap.seaLevel,
      waterColor: snap.waterColor,
      waterTransparency: snap.waterTransparency,
      waterReflectance: snap.waterReflectance,
      waterWaveSize: snap.waterWaveSize,
      waterWaveSpeed: snap.waterWaveSpeed,
      decoration: snap.decoration,
      grassLength: snap.grassLength,
      materialColors: snap.materialColors,
      maskRle,
      matRle,
      maskedHeights,
    });
  }

  deserializeFromJSON(json: string): boolean {
    if (typeof json !== 'string' || !json.trim()) return false;
    let parsed: Record<string, unknown>;
    try {
      parsed = JSON.parse(json) as Record<string, unknown>;
    } catch {
      return false;
    }
    if (!parsed || typeof parsed !== 'object' || parsed.v !== 1) return false;
    if (!Array.isArray(parsed.maskRle) || !Array.isArray(parsed.matRle) || !Array.isArray(parsed.maskedHeights)) {
      return false;
    }

    const total = this.samplesPerSide * this.samplesPerSide;
    const mask = new Uint8Array(total);
    const materials = new Uint8Array(total);
    const heights = new Float32Array(total);

    let pos = 0;
    const maskRle = parsed.maskRle as number[];
    for (let r = 0; r + 1 < maskRle.length && pos < total; r += 2) {
      const val = maskRle[r] ? 1 : 0;
      const run = Math.max(0, Math.floor(Number(maskRle[r + 1]) || 0));
      const end = Math.min(total, pos + run);
      mask.fill(val, pos, end);
      pos = end;
    }

    pos = 0;
    const matRle = parsed.matRle as number[];
    for (let r = 0; r + 1 < matRle.length && pos < total; r += 2) {
      const rawMat = Math.floor(Number(matRle[r]) || 0);
      const matVal = rawMat >= 0 && rawMat < TERRAIN_MATERIALS.length ? rawMat : MAT_GRASS;
      const run = Math.max(0, Math.floor(Number(matRle[r + 1]) || 0));
      const end = Math.min(total, pos + run);
      materials.fill(matVal, pos, end);
      pos = end;
    }

    const maskedHeights = parsed.maskedHeights as number[];
    let hi = 0;
    for (let k = 0; k < total; k++) {
      if (mask[k]) {
        const hv = hi < maskedHeights.length ? Number(maskedHeights[hi++]) : 0;
        heights[k] = Number.isFinite(hv) ? clamp(hv, TERRAIN_MIN_Y, TERRAIN_MAX_Y) : 0;
      }
    }

    this.restore({
      heights,
      materials,
      mask,
      seaLevel: typeof parsed.seaLevel === 'number' && Number.isFinite(parsed.seaLevel) ? parsed.seaLevel : null,
      hasTerrain: Boolean(parsed.hasTerrain),
      originX: typeof parsed.originX === 'number' ? parsed.originX : undefined,
      originZ: typeof parsed.originZ === 'number' ? parsed.originZ : undefined,
      cellSize: typeof parsed.cellSize === 'number' ? parsed.cellSize : undefined,
      waterColor: Array.isArray(parsed.waterColor) ? (parsed.waterColor as [number, number, number]) : undefined,
      waterTransparency: typeof parsed.waterTransparency === 'number' ? parsed.waterTransparency : undefined,
      waterReflectance: typeof parsed.waterReflectance === 'number' ? parsed.waterReflectance : undefined,
      waterWaveSize: typeof parsed.waterWaveSize === 'number' ? parsed.waterWaveSize : undefined,
      waterWaveSpeed: typeof parsed.waterWaveSpeed === 'number' ? parsed.waterWaveSpeed : undefined,
      decoration: typeof parsed.decoration === 'boolean' ? parsed.decoration : undefined,
      grassLength: typeof parsed.grassLength === 'number' ? parsed.grassLength : undefined,
      materialColors:
        parsed.materialColors && typeof parsed.materialColors === 'object'
          ? (parsed.materialColors as Record<number, [number, number, number]>)
          : undefined,
    });
    this.recomputeHasTerrain();
    return true;
  }

  exportTerrainBlocks(maxBlocks = 384): TerrainExportBlock[] {
    if (!this.hasTerrain) return [];
    const safeMax = Number.isFinite(maxBlocks) ? Math.max(1, Math.floor(maxBlocks)) : 384;
    const terrainCap = this.seaLevel !== null ? Math.max(0, safeMax - 1) : safeMax;
    const blocks: TerrainExportBlock[] = [];

    if (terrainCap > 0) {
      const s = this.samplesPerSide;
      const heights = this.heights;
      const mask = this.mask;
      const materials = this.materials;
      const cellSize = this.cellSize;
      const originX = this.originX;
      const originZ = this.originZ;
      const gridSize = this.gridSize;
      let stride = Math.max(1, Math.ceil(gridSize / Math.sqrt(terrainCap)));
      while (stride <= gridSize) {
        blocks.length = 0;
        let overflow = false;
        for (let gz0 = 0; gz0 < gridSize && !overflow; gz0 += stride) {
          const gz1 = Math.min(gridSize, gz0 + stride);
          const cellCountZ = gz1 - gz0;
          for (let gx0 = 0; gx0 < gridSize; gx0 += stride) {
            const gx1 = Math.min(gridSize, gx0 + stride);
            const cellCountX = gx1 - gx0;
            let sumH = 0;
            let count = 0;
            for (let gz = gz0; gz <= gz1; gz++) {
              const row = gz * s;
              for (let gx = gx0; gx <= gx1; gx++) {
                const i = row + gx;
                if (!mask[i]) continue;
                sumH += heights[i];
                count++;
              }
            }
            if (count === 0) continue;
            const avgH = sumH / count;
            // Skip flat zero and spawn clearing cells so exported parts never bury the Baseplate.
            if (avgH <= 0.25) continue;
            const cx = Math.min(gridSize, (gx0 + gx1) >> 1);
            const cz = Math.min(gridSize, (gz0 + gz1) >> 1);
            const matColor = this.getMaterialRgb(materials[cz * s + cx]);
            const sx = cellCountX * cellSize;
            const sz = cellCountZ * cellSize;
            const sy = Math.max(1, avgH);
            blocks.push({
              x: originX + gx0 * cellSize + sx * 0.5,
              y: sy * 0.5,
              z: originZ + gz0 * cellSize + sz * 0.5,
              sx,
              sy,
              sz,
              r: Math.round(matColor[0] * 255),
              g: Math.round(matColor[1] * 255),
              b: Math.round(matColor[2] * 255),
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
        r: Math.round(this.waterColor[0] * 255),
        g: Math.round(this.waterColor[1] * 255),
        b: Math.round(this.waterColor[2] * 255),
        canCollide: false,
        transparency: this.waterTransparency,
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
    const heights = this.heights;
    const mask = this.mask;
    const materials = this.materials;

    // Pass 1: count solid quads so vertex buffers are exact-sized (zero wasted memory / subarray pinning).
    let quadCount = 0;
    for (let gz = 0; gz < nCells; gz++) {
      const row0 = gz * s;
      const row1 = row0 + s;
      for (let gx = 0; gx < nCells; gx++) {
        if (mask[row0 + gx] && mask[row1 + gx] && mask[row1 + gx + 1] && mask[row0 + gx + 1]) {
          quadCount++;
        }
      }
    }

    if (quadCount === 0) {
      return {
        positions: new Float32Array(0),
        normals: new Float32Array(0),
        colors: new Float32Array(0),
        vertexCount: 0,
      };
    }

    const vertexCount = quadCount * 6;
    const floatCount = vertexCount * 3;
    const positions = new Float32Array(floatCount);
    const normals = new Float32Array(floatCount);
    const colors = new Float32Array(floatCount);

    // Precompute smooth central-difference normals for every grid vertex (reuses preallocated vNorm).
    const vNorm = this.vNorm;
    const cellSize = this.cellSize;
    const twoStep = cellSize * 2;
    for (let gz = 0; gz < s; gz++) {
      const zPrev = gz > 0 ? gz - 1 : 0;
      const zNext = gz < nCells ? gz + 1 : nCells;
      const zSpan = (zNext - zPrev) * cellSize;
      const zDiv = zSpan > cellSize ? zSpan : cellSize || twoStep;
      const row = gz * s;
      const rowPrev = zPrev * s;
      const rowNext = zNext * s;
      for (let gx = 0; gx < s; gx++) {
        const xPrev = gx > 0 ? gx - 1 : 0;
        const xNext = gx < nCells ? gx + 1 : nCells;
        const cIdx = row + gx;
        const hC = heights[cIdx];
        const iL = row + xPrev;
        const iR = row + xNext;
        const iD = rowPrev + gx;
        const iU = rowNext + gx;
        const hL = mask[iL] ? heights[iL] : hC;
        const hR = mask[iR] ? heights[iR] : hC;
        const hD = mask[iD] ? heights[iD] : hC;
        const hU = mask[iU] ? heights[iU] : hC;
        const xSpan = (xNext - xPrev) * cellSize;
        const xDiv = xSpan > cellSize ? xSpan : cellSize || twoStep;
        const nx = (hL - hR) / xDiv;
        const nz = (hD - hU) / zDiv;
        const invLen = 1 / Math.sqrt(nx * nx + 1.0 + nz * nz);
        const o = cIdx * 3;
        vNorm[o] = nx * invLen;
        vNorm[o + 1] = invLen;
        vNorm[o + 2] = nz * invLen;
      }
    }

    // Refresh preallocated flat lookup table of effective material RGBs once per mesh build.
    const matCount = TERRAIN_MATERIALS.length;
    const matR = this.matR;
    const matG = this.matG;
    const matB = this.matB;
    for (let m = 0; m < matCount; m++) {
      const rgb = this.getMaterialRgb(m);
      matR[m] = rgb[0];
      matG[m] = rgb[1];
      matB[m] = rgb[2];
    }

    const originX = this.originX;
    const originZ = this.originZ;
    let vi = 0;

    for (let gz = 0; gz < nCells; gz++) {
      const row0 = gz * s;
      const row1 = row0 + s;
      const wz0 = originZ + gz * cellSize;
      const wz1 = wz0 + cellSize;
      for (let gx = 0; gx < nCells; gx++) {
        const i00 = row0 + gx;
        const i01 = row1 + gx;
        const i11 = i01 + 1;
        const i10 = i00 + 1;
        if (!mask[i00] || !mask[i01] || !mask[i11] || !mask[i10]) {
          continue;
        }
        const wx0 = originX + gx * cellSize;
        const wx1 = wx0 + cellSize;

        const n00 = i00 * 3;
        const n01 = i01 * 3;
        const n11 = i11 * 3;
        const n10 = i10 * 3;

        const m00 = materials[i00] < matCount ? materials[i00] : 0;
        const m01 = materials[i01] < matCount ? materials[i01] : 0;
        const m11 = materials[i11] < matCount ? materials[i11] : 0;
        const m10 = materials[i10] < matCount ? materials[i10] : 0;

        // Triangle 1: (00, 01, 11) CCW facing +Y
        positions[vi] = wx0; positions[vi + 1] = heights[i00]; positions[vi + 2] = wz0;
        normals[vi] = vNorm[n00]; normals[vi + 1] = vNorm[n00 + 1]; normals[vi + 2] = vNorm[n00 + 2];
        colors[vi] = matR[m00]; colors[vi + 1] = matG[m00]; colors[vi + 2] = matB[m00];
        vi += 3;

        positions[vi] = wx0; positions[vi + 1] = heights[i01]; positions[vi + 2] = wz1;
        normals[vi] = vNorm[n01]; normals[vi + 1] = vNorm[n01 + 1]; normals[vi + 2] = vNorm[n01 + 2];
        colors[vi] = matR[m01]; colors[vi + 1] = matG[m01]; colors[vi + 2] = matB[m01];
        vi += 3;

        positions[vi] = wx1; positions[vi + 1] = heights[i11]; positions[vi + 2] = wz1;
        normals[vi] = vNorm[n11]; normals[vi + 1] = vNorm[n11 + 1]; normals[vi + 2] = vNorm[n11 + 2];
        colors[vi] = matR[m11]; colors[vi + 1] = matG[m11]; colors[vi + 2] = matB[m11];
        vi += 3;

        // Triangle 2: (00, 11, 10) CCW facing +Y
        positions[vi] = wx0; positions[vi + 1] = heights[i00]; positions[vi + 2] = wz0;
        normals[vi] = vNorm[n00]; normals[vi + 1] = vNorm[n00 + 1]; normals[vi + 2] = vNorm[n00 + 2];
        colors[vi] = matR[m00]; colors[vi + 1] = matG[m00]; colors[vi + 2] = matB[m00];
        vi += 3;

        positions[vi] = wx1; positions[vi + 1] = heights[i11]; positions[vi + 2] = wz1;
        normals[vi] = vNorm[n11]; normals[vi + 1] = vNorm[n11 + 1]; normals[vi + 2] = vNorm[n11 + 2];
        colors[vi] = matR[m11]; colors[vi + 1] = matG[m11]; colors[vi + 2] = matB[m11];
        vi += 3;

        positions[vi] = wx1; positions[vi + 1] = heights[i10]; positions[vi + 2] = wz0;
        normals[vi] = vNorm[n10]; normals[vi + 1] = vNorm[n10 + 1]; normals[vi + 2] = vNorm[n10 + 2];
        colors[vi] = matR[m10]; colors[vi + 1] = matG[m10]; colors[vi + 2] = matB[m10];
        vi += 3;
      }
    }

    return { positions, normals, colors, vertexCount };
  }

  /**
   * Builds a compact indexed triangle mesh (shared vertices + Uint16Array indices).
   * Uses up to 6x fewer vertices than buildMeshData() while preserving identical CCW +Y winding.
   */
  buildIndexedMeshData(): TerrainIndexedMeshData {
    const nCells = this.gridSize;
    const s = this.samplesPerSide;
    const heights = this.heights;
    const mask = this.mask;
    const materials = this.materials;

    let quadCount = 0;
    for (let gz = 0; gz < nCells; gz++) {
      const row0 = gz * s;
      const row1 = row0 + s;
      for (let gx = 0; gx < nCells; gx++) {
        if (mask[row0 + gx] && mask[row1 + gx] && mask[row1 + gx + 1] && mask[row0 + gx + 1]) {
          quadCount++;
        }
      }
    }

    if (quadCount === 0) {
      return {
        positions: new Float32Array(0),
        normals: new Float32Array(0),
        colors: new Float32Array(0),
        indices: new Uint16Array(0),
        vertexCount: 0,
        indexCount: 0,
      };
    }

    // Mark vertices referenced by at least one solid quad and assign compact indices.
    const totalGrid = s * s;
    const remap = new Int32Array(totalGrid);
    remap.fill(-1);
    let vertexCount = 0;
    for (let gz = 0; gz < nCells; gz++) {
      const row0 = gz * s;
      const row1 = row0 + s;
      for (let gx = 0; gx < nCells; gx++) {
        const i00 = row0 + gx;
        const i01 = row1 + gx;
        const i11 = i01 + 1;
        const i10 = i00 + 1;
        if (!mask[i00] || !mask[i01] || !mask[i11] || !mask[i10]) continue;
        if (remap[i00] < 0) remap[i00] = vertexCount++;
        if (remap[i01] < 0) remap[i01] = vertexCount++;
        if (remap[i11] < 0) remap[i11] = vertexCount++;
        if (remap[i10] < 0) remap[i10] = vertexCount++;
      }
    }

    const positions = new Float32Array(vertexCount * 3);
    const normals = new Float32Array(vertexCount * 3);
    const colors = new Float32Array(vertexCount * 3);
    const indexCount = quadCount * 6;
    const indices = new Uint16Array(indexCount);

    const cellSize = this.cellSize;
    const twoStep = cellSize * 2;
    const originX = this.originX;
    const originZ = this.originZ;
    const matCount = TERRAIN_MATERIALS.length;
    const matR = this.matR;
    const matG = this.matG;
    const matB = this.matB;
    for (let m = 0; m < matCount; m++) {
      const rgb = this.getMaterialRgb(m);
      matR[m] = rgb[0];
      matG[m] = rgb[1];
      matB[m] = rgb[2];
    }

    for (let gz = 0; gz < s; gz++) {
      const zPrev = gz > 0 ? gz - 1 : 0;
      const zNext = gz < nCells ? gz + 1 : nCells;
      const zSpan = (zNext - zPrev) * cellSize;
      const zDiv = zSpan > cellSize ? zSpan : cellSize || twoStep;
      const row = gz * s;
      const rowPrev = zPrev * s;
      const rowNext = zNext * s;
      const wz = originZ + gz * cellSize;
      for (let gx = 0; gx < s; gx++) {
        const cIdx = row + gx;
        const vOut = remap[cIdx];
        if (vOut < 0) continue;

        const xPrev = gx > 0 ? gx - 1 : 0;
        const xNext = gx < nCells ? gx + 1 : nCells;
        const hC = heights[cIdx];
        const iL = row + xPrev;
        const iR = row + xNext;
        const iD = rowPrev + gx;
        const iU = rowNext + gx;
        const hL = mask[iL] ? heights[iL] : hC;
        const hR = mask[iR] ? heights[iR] : hC;
        const hD = mask[iD] ? heights[iD] : hC;
        const hU = mask[iU] ? heights[iU] : hC;
        const xSpan = (xNext - xPrev) * cellSize;
        const xDiv = xSpan > cellSize ? xSpan : cellSize || twoStep;
        const nx = (hL - hR) / xDiv;
        const nz = (hD - hU) / zDiv;
        const invLen = 1 / Math.sqrt(nx * nx + 1.0 + nz * nz);

        const o = vOut * 3;
        positions[o] = originX + gx * cellSize;
        positions[o + 1] = hC;
        positions[o + 2] = wz;
        normals[o] = nx * invLen;
        normals[o + 1] = invLen;
        normals[o + 2] = nz * invLen;
        const m = materials[cIdx] < matCount ? materials[cIdx] : 0;
        colors[o] = matR[m];
        colors[o + 1] = matG[m];
        colors[o + 2] = matB[m];
      }
    }

    let ii = 0;
    for (let gz = 0; gz < nCells; gz++) {
      const row0 = gz * s;
      const row1 = row0 + s;
      for (let gx = 0; gx < nCells; gx++) {
        const i00 = row0 + gx;
        const i01 = row1 + gx;
        const i11 = i01 + 1;
        const i10 = i00 + 1;
        if (!mask[i00] || !mask[i01] || !mask[i11] || !mask[i10]) continue;
        const v00 = remap[i00];
        const v01 = remap[i01];
        const v11 = remap[i11];
        const v10 = remap[i10];
        indices[ii++] = v00;
        indices[ii++] = v01;
        indices[ii++] = v11;
        indices[ii++] = v00;
        indices[ii++] = v11;
        indices[ii++] = v10;
      }
    }

    return { positions, normals, colors, indices, vertexCount, indexCount };
  }

  raycast(
    origin: { x: number; y: number; z: number },
    dir: { x: number; y: number; z: number },
    opts?: TerrainRaycastOpts,
  ): { x: number; y: number; z: number } | null {
    if (
      !origin ||
      !dir ||
      !Number.isFinite(origin.x) ||
      !Number.isFinite(origin.y) ||
      !Number.isFinite(origin.z) ||
      !Number.isFinite(dir.x) ||
      !Number.isFinite(dir.y) ||
      !Number.isFinite(dir.z)
    ) {
      return null;
    }
    const len = Math.hypot(dir.x, dir.y, dir.z);
    if (!Number.isFinite(len) || len < 1e-6) return null;
    const dx = dir.x / len;
    const dy = dir.y / len;
    const dz = dir.z / len;
    const maxDist = Number.isFinite(opts?.maxDist) && (opts!.maxDist as number) > 0
      ? (opts!.maxDist as number)
      : 600;

    if (!this.hasTerrain) {
      if (Math.abs(dy) < 1e-4) return null;
      const t = -origin.y / dy;
      if (t <= 0 || t > Math.max(800, maxDist)) return null;
      return {
        x: origin.x + dx * t,
        y: 0,
        z: origin.z + dz * t,
      };
    }

    const minX = this.originX - 8;
    const maxX = this.originX + this.worldSize + 8;
    const minZ = this.originZ - 8;
    const maxZ = this.originZ + this.worldSize + 8;

    // Optional water plane intersection candidate (Studio 0.751 includeWater raycast).
    let waterHitT = Infinity;
    let waterHit: { x: number; y: number; z: number } | null = null;
    if (opts?.includeWater && this.seaLevel !== null && Math.abs(dy) > 1e-4) {
      const tw = (this.seaLevel - origin.y) / dy;
      if (tw > 0 && tw <= maxDist) {
        const wx = origin.x + dx * tw;
        const wz = origin.z + dz * tw;
        if (wx >= this.originX && wx <= this.originX + this.worldSize && wz >= this.originZ && wz <= this.originZ + this.worldSize) {
          waterHitT = tw;
          waterHit = { x: wx, y: this.seaLevel, z: wz };
        }
      }
    }

    // 2D XZ slab intersection to skip empty air outside terrain bounds in O(1).
    let tEnter = 0;
    let tExit = maxDist;
    if (Math.abs(dx) < 1e-7) {
      if (origin.x < minX || origin.x > maxX) tExit = -1;
    } else {
      const tx1 = (minX - origin.x) / dx;
      const tx2 = (maxX - origin.x) / dx;
      tEnter = Math.max(tEnter, Math.min(tx1, tx2));
      tExit = Math.min(tExit, Math.max(tx1, tx2));
    }
    if (Math.abs(dz) < 1e-7) {
      if (origin.z < minZ || origin.z > maxZ) tExit = -1;
    } else {
      const tz1 = (minZ - origin.z) / dz;
      const tz2 = (maxZ - origin.z) / dz;
      tEnter = Math.max(tEnter, Math.min(tz1, tz2));
      tExit = Math.min(tExit, Math.max(tz1, tz2));
    }

    const step = 2.0;
    if (tExit >= tEnter) {
      let prevT = tEnter;
      const sx = origin.x + dx * prevT;
      const sy = origin.y + dy * prevT;
      const sz = origin.z + dz * prevT;
      let prevInside = this.isMaskedAtWorld(sx, sz);
      let prevDiff = prevInside ? sy - this.getHeightAtWorld(sx, sz) : 0;

      for (let t = tEnter + step; t <= tExit + step; t += step) {
        const clampedT = t > tExit ? tExit : t;
        if (clampedT > waterHitT && waterHit) {
          return waterHit;
        }
        const px = origin.x + dx * clampedT;
        const py = origin.y + dy * clampedT;
        const pz = origin.z + dz * clampedT;
        if (!this.isMaskedAtWorld(px, pz)) {
          prevT = clampedT;
          prevInside = false;
          prevDiff = 0;
          if (clampedT >= tExit) break;
          continue;
        }
        const th = this.getHeightAtWorld(px, pz);
        const diff = py - th;
        if (diff <= 0 && (!prevInside || prevDiff > 0)) {
          if (!prevInside) {
            return clampedT < waterHitT ? { x: px, y: th, z: pz } : (waterHit ?? { x: px, y: th, z: pz });
          }
          // Binary refine crossing point.
          let lo = prevT;
          let hi = clampedT;
          for (let k = 0; k < 6; k++) {
            const mid = (lo + hi) * 0.5;
            const mx = origin.x + dx * mid;
            const my = origin.y + dy * mid;
            const mz = origin.z + dz * mid;
            if (my - this.getHeightAtWorld(mx, mz) <= 0) hi = mid;
            else lo = mid;
          }
          const hitT = (lo + hi) * 0.5;
          if (waterHit && waterHitT < hitT) {
            return waterHit;
          }
          const hx = origin.x + dx * hitT;
          const hz = origin.z + dz * hitT;
          return { x: hx, y: this.getHeightAtWorld(hx, hz), z: hz };
        }
        prevT = clampedT;
        prevInside = true;
        prevDiff = diff;
        if (clampedT >= tExit) break;
      }
    }

    if (waterHit) {
      return waterHit;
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
