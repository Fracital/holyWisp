export interface RobloxMaterialEntry {
  name: string;
  category: string;
  color: [number, number, number];
  roughness: number;
  metalness: number;
  density?: number;
  friction?: number;
  elasticity?: number;
  emissive?: number;
  transparent?: number;
}

export type MaterialPreviewShape = 'sphere' | 'cube' | 'cylinder';

export interface MaterialVariantRecord {
  id: string;
  name: string;
  baseMaterial: string;
  materialPattern: 'Regular' | 'Organic';
  studsPerTile: number;
  colorMap: string;
  metalnessMap: string;
  normalMap: string;
  roughnessMap: string;
  density: number;
  friction: number;
  elasticity: number;
  isOverride: boolean;
  customColor?: [number, number, number];
}

export const MM_TREE_CATEGORIES = [
  'Brick',
  'Concrete',
  'Fabric',
  'Glass',
  'Ground',
  'Ice',
  'Metal',
  'Organic',
  'Plastic',
  'Rock',
  'Wood',
  'Synthetic',
] as const;

export type MmTreeCategory = (typeof MM_TREE_CATEGORIES)[number];

export const ROBLOX_MATERIALS: RobloxMaterialEntry[] = [
  { name: 'Plastic', category: 'Plastic', color: [0.64, 0.64, 0.65], roughness: 0.52, metalness: 0.0, density: 0.7, friction: 0.3, elasticity: 0.5 },
  { name: 'SmoothPlastic', category: 'Plastic', color: [0.76, 0.76, 0.78], roughness: 0.18, metalness: 0.0, density: 0.7, friction: 0.2, elasticity: 0.5 },
  { name: 'Neon', category: 'Plastic', color: [0.22, 0.88, 1.0], roughness: 0.12, metalness: 0.0, density: 0.7, friction: 0.3, elasticity: 0.5, emissive: 0.85 },
  { name: 'Wood', category: 'Wood', color: [0.49, 0.34, 0.21], roughness: 0.76, metalness: 0.0, density: 0.35, friction: 0.48, elasticity: 0.2 },
  { name: 'WoodPlanks', category: 'Wood', color: [0.56, 0.4, 0.24], roughness: 0.72, metalness: 0.0, density: 0.35, friction: 0.48, elasticity: 0.2 },
  { name: 'Marble', category: 'Rock', color: [0.87, 0.86, 0.84], roughness: 0.22, metalness: 0.0, density: 2.55, friction: 0.22, elasticity: 0.2 },
  { name: 'Slate', category: 'Rock', color: [0.35, 0.37, 0.4], roughness: 0.82, metalness: 0.0, density: 2.7, friction: 0.4, elasticity: 0.15 },
  { name: 'Concrete', category: 'Concrete', color: [0.58, 0.59, 0.58], roughness: 0.88, metalness: 0.0, density: 2.38, friction: 0.7, elasticity: 0.2 },
  { name: 'Granite', category: 'Rock', color: [0.48, 0.44, 0.42], roughness: 0.64, metalness: 0.0, density: 2.75, friction: 0.4, elasticity: 0.2 },
  { name: 'Brick', category: 'Brick', color: [0.61, 0.3, 0.24], roughness: 0.85, metalness: 0.0, density: 2.4, friction: 0.8, elasticity: 0.15 },
  { name: 'Pebble', category: 'Rock', color: [0.52, 0.5, 0.47], roughness: 0.8, metalness: 0.0, density: 2.4, friction: 0.4, elasticity: 0.15 },
  { name: 'Cobblestone', category: 'Rock', color: [0.47, 0.46, 0.43], roughness: 0.86, metalness: 0.0, density: 2.5, friction: 0.45, elasticity: 0.2 },
  { name: 'CorrodedMetal', category: 'Metal', color: [0.48, 0.34, 0.26], roughness: 0.78, metalness: 0.62, density: 7.8, friction: 0.4, elasticity: 0.25 },
  { name: 'DiamondPlate', category: 'Metal', color: [0.55, 0.58, 0.62], roughness: 0.36, metalness: 0.88, density: 7.8, friction: 0.35, elasticity: 0.25 },
  { name: 'Foil', category: 'Metal', color: [0.82, 0.84, 0.87], roughness: 0.16, metalness: 0.96, density: 2.7, friction: 0.3, elasticity: 0.25 },
  { name: 'Metal', category: 'Metal', color: [0.63, 0.65, 0.68], roughness: 0.28, metalness: 0.92, density: 7.8, friction: 0.4, elasticity: 0.25 },
  { name: 'Grass', category: 'Organic', color: [0.29, 0.55, 0.24], roughness: 0.88, metalness: 0.0, density: 0.9, friction: 0.8, elasticity: 0.1 },
  { name: 'LeafyGrass', category: 'Organic', color: [0.24, 0.49, 0.2], roughness: 0.9, metalness: 0.0, density: 0.85, friction: 0.82, elasticity: 0.1 },
  { name: 'Sand', category: 'Ground', color: [0.85, 0.78, 0.58], roughness: 0.91, metalness: 0.0, density: 1.5, friction: 0.8, elasticity: 0.05 },
  { name: 'Fabric', category: 'Fabric', color: [0.58, 0.42, 0.55], roughness: 0.93, metalness: 0.0, density: 0.7, friction: 0.85, elasticity: 0.15 },
  { name: 'Snow', category: 'Ice', color: [0.94, 0.96, 0.99], roughness: 0.84, metalness: 0.0, density: 0.35, friction: 0.25, elasticity: 0.05 },
  { name: 'Mud', category: 'Ground', color: [0.33, 0.24, 0.16], roughness: 0.68, metalness: 0.0, density: 1.6, friction: 0.65, elasticity: 0.05 },
  { name: 'Ground', category: 'Ground', color: [0.42, 0.33, 0.22], roughness: 0.92, metalness: 0.0, density: 1.5, friction: 0.75, elasticity: 0.1 },
  { name: 'Asphalt', category: 'Ground', color: [0.22, 0.23, 0.25], roughness: 0.91, metalness: 0.0, density: 2.3, friction: 0.85, elasticity: 0.15 },
  { name: 'Salt', category: 'Ground', color: [0.91, 0.9, 0.88], roughness: 0.86, metalness: 0.0, density: 2.1, friction: 0.6, elasticity: 0.1 },
  { name: 'Ice', category: 'Ice', color: [0.67, 0.86, 0.95], roughness: 0.12, metalness: 0.0, density: 0.92, friction: 0.02, elasticity: 0.15, transparent: 0.2 },
  { name: 'Glacier', category: 'Ice', color: [0.56, 0.78, 0.9], roughness: 0.24, metalness: 0.0, density: 0.92, friction: 0.05, elasticity: 0.15 },
  { name: 'Glass', category: 'Glass', color: [0.78, 0.89, 0.94], roughness: 0.05, metalness: 0.0, density: 2.4, friction: 0.2, elasticity: 0.2, transparent: 0.48 },
  { name: 'ForceField', category: 'Glass', color: [0.38, 0.72, 1.0], roughness: 0.08, metalness: 0.0, density: 0.7, friction: 0.3, elasticity: 0.5, emissive: 0.45, transparent: 0.5 },
  { name: 'CrackedLava', category: 'Rock', color: [0.95, 0.34, 0.12], roughness: 0.6, metalness: 0.0, density: 2.6, friction: 0.6, elasticity: 0.15, emissive: 0.55 },
  { name: 'Basalt', category: 'Rock', color: [0.23, 0.24, 0.26], roughness: 0.88, metalness: 0.0, density: 2.9, friction: 0.55, elasticity: 0.15 },
  { name: 'Limestone', category: 'Rock', color: [0.79, 0.75, 0.66], roughness: 0.83, metalness: 0.0, density: 2.5, friction: 0.55, elasticity: 0.15 },
  { name: 'Pavement', category: 'Concrete', color: [0.53, 0.53, 0.51], roughness: 0.84, metalness: 0.0, density: 2.35, friction: 0.65, elasticity: 0.2 },
  { name: 'Sandstone', category: 'Rock', color: [0.76, 0.57, 0.39], roughness: 0.87, metalness: 0.0, density: 2.3, friction: 0.6, elasticity: 0.15 },
  { name: 'Rock', category: 'Rock', color: [0.43, 0.42, 0.4], roughness: 0.9, metalness: 0.0, density: 2.6, friction: 0.65, elasticity: 0.15 },
  { name: 'Cardboard', category: 'Synthetic', color: [0.65, 0.51, 0.34], roughness: 0.91, metalness: 0.0, density: 0.4, friction: 0.55, elasticity: 0.15 },
];

export interface GeneratedMaterialTexture {
  dataUrl: string;
  avgColor: [number, number, number];
  baseMaterial: string;
}

export interface MaterialPreviewOptions {
  size?: number;
  shape?: MaterialPreviewShape;
  yaw?: number;
  pitch?: number;
  overrideColor?: [number, number, number];
  tileScale?: number;
}

function hashString(s: string): number {
  let h = 2166136261 >>> 0;
  for (let i = 0; i < s.length; i++) {
    h ^= s.charCodeAt(i);
    h = Math.imul(h, 16777619) >>> 0;
  }
  return h >>> 0;
}

function hash2Periodic(ix: number, iy: number, period: number, seed: number): number {
  const x = ((ix % period) + period) % period;
  const y = ((iy % period) + period) % period;
  let h = (Math.imul(x, 374761393) + Math.imul(y, 668265263) + Math.imul(seed, 1442695041)) >>> 0;
  h = Math.imul(h ^ (h >>> 13), 1274126177) >>> 0;
  return ((h ^ (h >>> 16)) >>> 0) / 4294967295;
}

function valueNoisePeriodic(x: number, y: number, period: number, seed: number): number {
  const fx = Math.floor(x);
  const fy = Math.floor(y);
  const tx = x - fx;
  const ty = y - fy;
  const ux = tx * tx * (3 - 2 * tx);
  const uy = ty * ty * (3 - 2 * ty);
  const a = hash2Periodic(fx, fy, period, seed);
  const b = hash2Periodic(fx + 1, fy, period, seed);
  const c = hash2Periodic(fx, fy + 1, period, seed);
  const d = hash2Periodic(fx + 1, fy + 1, period, seed);
  const ab = a + (b - a) * ux;
  const cd = c + (d - c) * ux;
  return ab + (cd - ab) * uy;
}

function fbmPeriodic(u: number, v: number, baseFreq: number, octaves: number, seed: number): number {
  let sum = 0;
  let amp = 0.5;
  let norm = 0;
  let freq = baseFreq;
  for (let i = 0; i < octaves; i++) {
    sum += valueNoisePeriodic(u * freq, v * freq, freq, seed + i * 97) * amp;
    norm += amp;
    amp *= 0.5;
    freq *= 2;
  }
  return norm > 0 ? sum / norm : 0;
}

function clampByte(v: number): number {
  if (v <= 0) return 0;
  if (v >= 255) return 255;
  return Math.round(v);
}

function clamp01(v: number): number {
  if (v <= 0) return 0;
  if (v >= 1) return 1;
  return v;
}

function lerp(a: number, b: number, t: number): number {
  return a + (b - a) * t;
}

function resolveBaseMaterial(lower: string): { kind: string; baseMaterial: string } {
  if (lower.includes('brick')) return { kind: 'brick', baseMaterial: 'Brick' };
  if (lower.includes('plank')) return { kind: 'plank', baseMaterial: 'WoodPlanks' };
  if (lower.includes('wood')) return { kind: 'wood', baseMaterial: 'Wood' };
  if (lower.includes('granite')) return { kind: 'granite', baseMaterial: 'Granite' };
  if (lower.includes('marble')) return { kind: 'marble', baseMaterial: 'Marble' };
  if (lower.includes('diamond')) return { kind: 'diamond', baseMaterial: 'DiamondPlate' };
  if (lower.includes('corrod') || lower.includes('rust')) return { kind: 'corroded', baseMaterial: 'CorrodedMetal' };
  if (lower.includes('foil')) return { kind: 'foil', baseMaterial: 'Foil' };
  if (lower.includes('metal')) return { kind: 'metal', baseMaterial: 'Metal' };
  if (lower.includes('leaf')) return { kind: 'leaf', baseMaterial: 'LeafyGrass' };
  if (lower.includes('grass')) return { kind: 'grass', baseMaterial: 'Grass' };
  if (lower.includes('sandstone')) return { kind: 'sandstone', baseMaterial: 'Sandstone' };
  if (lower.includes('sand')) return { kind: 'sand', baseMaterial: 'Sand' };
  if (lower.includes('lava') || lower.includes('magma')) return { kind: 'lava', baseMaterial: 'CrackedLava' };
  if (lower.includes('glacier')) return { kind: 'glacier', baseMaterial: 'Glacier' };
  if (lower.includes('ice')) return { kind: 'ice', baseMaterial: 'Ice' };
  if (lower.includes('snow')) return { kind: 'snow', baseMaterial: 'Snow' };
  if (lower.includes('fabric') || lower.includes('carpet') || lower.includes('cloth')) return { kind: 'fabric', baseMaterial: 'Fabric' };
  if (lower.includes('asphalt')) return { kind: 'asphalt', baseMaterial: 'Asphalt' };
  if (lower.includes('pavement')) return { kind: 'pavement', baseMaterial: 'Pavement' };
  if (lower.includes('concrete')) return { kind: 'concrete', baseMaterial: 'Concrete' };
  if (lower.includes('cobble')) return { kind: 'cobblestone', baseMaterial: 'Cobblestone' };
  if (lower.includes('pebble')) return { kind: 'pebble', baseMaterial: 'Pebble' };
  if (lower.includes('basalt')) return { kind: 'basalt', baseMaterial: 'Basalt' };
  if (lower.includes('limestone')) return { kind: 'limestone', baseMaterial: 'Limestone' };
  if (lower.includes('mud')) return { kind: 'mud', baseMaterial: 'Mud' };
  if (lower.includes('ground') || lower.includes('dirt')) return { kind: 'ground', baseMaterial: 'Ground' };
  if (lower.includes('salt')) return { kind: 'salt', baseMaterial: 'Salt' };
  if (lower.includes('cardboard')) return { kind: 'cardboard', baseMaterial: 'Cardboard' };
  if (lower.includes('glass')) return { kind: 'glass', baseMaterial: 'Glass' };
  if (lower.includes('force')) return { kind: 'forcefield', baseMaterial: 'ForceField' };
  if (lower.includes('neon')) return { kind: 'neon', baseMaterial: 'Neon' };
  if (lower.includes('smooth')) return { kind: 'smoothplastic', baseMaterial: 'SmoothPlastic' };
  if (lower.includes('plastic')) return { kind: 'plastic', baseMaterial: 'Plastic' };
  if (lower.includes('slate')) return { kind: 'slate', baseMaterial: 'Slate' };
  if (lower.includes('rock') || lower.includes('stone')) return { kind: 'rock', baseMaterial: 'Rock' };
  return { kind: 'fbm', baseMaterial: 'SmoothPlastic' };
}

export const REAL_MATERIAL_TEXTURE_URLS: readonly string[] = [
  '/studio-textures/materials/brick.png',
  '/studio-textures/materials/cobblestone.png',
  '/studio-textures/materials/concrete.png',
  '/studio-textures/materials/corrodedmetal.png',
  '/studio-textures/materials/diamondplate.png',
  '/studio-textures/materials/fabric.png',
  '/studio-textures/materials/foil.png',
  '/studio-textures/materials/granite.png',
  '/studio-textures/materials/grass.png',
  '/studio-textures/materials/ice.png',
  '/studio-textures/materials/marble.png',
  '/studio-textures/materials/metal.png',
  '/studio-textures/materials/pebble.png',
  '/studio-textures/materials/sand.png',
  '/studio-textures/materials/slate.png',
  '/studio-textures/materials/wood.png',
  '/studio-textures/materials/woodplanks.png',
];

// Maps each Roblox built-in material to its authentic /studio-textures/materials/*.png texture.
// Smooth untextured solids (Plastic, SmoothPlastic, Neon, Glass, ForceField) use '' (flat PBR).
export const MATERIAL_TEXTURE_MAP: Record<string, string> = {
  Plastic: '',
  SmoothPlastic: '',
  Neon: '',
  Wood: '/studio-textures/materials/wood.png',
  WoodPlanks: '/studio-textures/materials/woodplanks.png',
  Marble: '/studio-textures/materials/marble.png',
  Slate: '/studio-textures/materials/slate.png',
  Concrete: '/studio-textures/materials/concrete.png',
  Granite: '/studio-textures/materials/granite.png',
  Brick: '/studio-textures/materials/brick.png',
  Pebble: '/studio-textures/materials/pebble.png',
  Cobblestone: '/studio-textures/materials/cobblestone.png',
  CorrodedMetal: '/studio-textures/materials/corrodedmetal.png',
  DiamondPlate: '/studio-textures/materials/diamondplate.png',
  Foil: '/studio-textures/materials/foil.png',
  Metal: '/studio-textures/materials/metal.png',
  Grass: '/studio-textures/materials/grass.png',
  LeafyGrass: '/studio-textures/materials/grass.png',
  Sand: '/studio-textures/materials/sand.png',
  Fabric: '/studio-textures/materials/fabric.png',
  Snow: '/studio-textures/materials/sand.png',
  Mud: '/studio-textures/materials/concrete.png',
  Ground: '/studio-textures/materials/concrete.png',
  Asphalt: '/studio-textures/materials/concrete.png',
  Salt: '/studio-textures/materials/sand.png',
  Ice: '/studio-textures/materials/ice.png',
  Glacier: '/studio-textures/materials/ice.png',
  Glass: '',
  ForceField: '',
  CrackedLava: '/studio-textures/materials/slate.png',
  Basalt: '/studio-textures/materials/slate.png',
  Limestone: '/studio-textures/materials/concrete.png',
  Pavement: '/studio-textures/materials/concrete.png',
  Sandstone: '/studio-textures/materials/sand.png',
  Rock: '/studio-textures/materials/granite.png',
  Cardboard: '/studio-textures/materials/wood.png',
};

// Materials whose PNG is an exact 1:1 Studio texture (used untinted unless overrideColor is set).
const DIRECT_TEXTURE_MATERIALS = new Set<string>([
  'Wood',
  'WoodPlanks',
  'Marble',
  'Slate',
  'Concrete',
  'Granite',
  'Brick',
  'Pebble',
  'Cobblestone',
  'CorrodedMetal',
  'DiamondPlate',
  'Foil',
  'Metal',
  'Grass',
  'Sand',
  'Fabric',
  'Ice',
]);

export function getMaterialTextureUrl(name: string): string {
  if (!name) return '';
  if (Object.prototype.hasOwnProperty.call(MATERIAL_TEXTURE_MAP, name)) {
    return MATERIAL_TEXTURE_MAP[name];
  }
  const lower = name.toLowerCase();
  const match = ROBLOX_MATERIALS.find((m) => m.name.toLowerCase() === lower);
  return match ? (MATERIAL_TEXTURE_MAP[match.name] || '') : '';
}

interface RealTextureTile {
  size: number;
  rgba: Uint8ClampedArray;
  height: Float32Array;
  avgR: number;
  avgG: number;
  avgB: number;
}

const REAL_TEXTURE_CACHE = new Map<string, RealTextureTile>();
const PENDING_TEXTURE_LOADS = new Map<string, Promise<RealTextureTile | null>>();
const SPHERE_URL_CACHE = new Map<string, string>();
const TEXTURE_LISTENERS = new Set<(url: string) => void>();

export function onMaterialTextureLoaded(listener: (url: string) => void): () => void {
  TEXTURE_LISTENERS.add(listener);
  return () => {
    TEXTURE_LISTENERS.delete(listener);
  };
}

function buildTileFromImage(img: HTMLImageElement): RealTextureTile | null {
  const size = 128;
  const off = document.createElement('canvas');
  off.width = size;
  off.height = size;
  const ctx = off.getContext('2d');
  if (!ctx) return null;
  ctx.drawImage(img, 0, 0, size, size);
  let imageData: ImageData;
  try {
    imageData = ctx.getImageData(0, 0, size, size);
  } catch {
    return null;
  }
  const rgba = imageData.data;
  const count = size * size;
  const height = new Float32Array(count);
  let sumR = 0;
  let sumG = 0;
  let sumB = 0;
  for (let i = 0; i < count; i++) {
    const p = i * 4;
    const r = rgba[p];
    const g = rgba[p + 1];
    const b = rgba[p + 2];
    sumR += r;
    sumG += g;
    sumB += b;
    height[i] = (0.299 * r + 0.587 * g + 0.114 * b) / 255;
  }
  return {
    size,
    rgba,
    height,
    avgR: Math.max(0.08, sumR / (count * 255)),
    avgG: Math.max(0.08, sumG / (count * 255)),
    avgB: Math.max(0.08, sumB / (count * 255)),
  };
}

function loadRealTextureTile(url: string): Promise<RealTextureTile | null> {
  if (!url || typeof document === 'undefined' || typeof Image === 'undefined') {
    return Promise.resolve(null);
  }
  const cached = REAL_TEXTURE_CACHE.get(url);
  if (cached) return Promise.resolve(cached);
  const pending = PENDING_TEXTURE_LOADS.get(url);
  if (pending) return pending;

  const p = new Promise<RealTextureTile | null>((resolve) => {
    const img = new Image();
    img.crossOrigin = 'anonymous';
    img.decoding = 'async';
    img.onload = () => {
      const tile = buildTileFromImage(img);
      PENDING_TEXTURE_LOADS.delete(url);
      if (tile) {
        REAL_TEXTURE_CACHE.set(url, tile);
        SPHERE_URL_CACHE.clear();
        for (const fn of TEXTURE_LISTENERS) {
          try {
            fn(url);
          } catch {
            // ignore listener errors
          }
        }
      }
      resolve(tile);
    };
    img.onerror = () => {
      PENDING_TEXTURE_LOADS.delete(url);
      resolve(null);
    };
    img.src = url;
  });
  PENDING_TEXTURE_LOADS.set(url, p);
  return p;
}

export async function preloadMaterialTextures(): Promise<void> {
  await Promise.all(REAL_MATERIAL_TEXTURE_URLS.map((u) => loadRealTextureTile(u)));
}

function buildUniformTile(color: [number, number, number]): RealTextureTile {
  const size = 1;
  const r = clampByte(color[0] * 255);
  const g = clampByte(color[1] * 255);
  const b = clampByte(color[2] * 255);
  return {
    size,
    rgba: new Uint8ClampedArray([r, g, b, 255]),
    height: new Float32Array([0.5]),
    avgR: Math.max(0.08, color[0]),
    avgG: Math.max(0.08, color[1]),
    avgB: Math.max(0.08, color[2]),
  };
}

function sampleMaterialPixel(
  name: string,
  u: number,
  v: number,
  seed: number,
  baseColor: [number, number, number],
): [number, number, number, number] {
  const k = name.toLowerCase();
  let r = baseColor[0] * 255;
  let g = baseColor[1] * 255;
  let b = baseColor[2] * 255;
  let h = 0.5;

  switch (k) {
    case 'brick': {
      const rows = 8;
      const cols = 4;
      const row = Math.floor(v * rows);
      const off = (row & 1) * 0.5;
      const bx = (u * cols + off) % cols;
      const by = (v * rows) % 1;
      const mortar = bx % 1 < 0.065 || by < 0.11;
      const n = fbmPeriodic(u, v, 8, 3, seed);
      if (mortar) {
        const m = 166 + n * 24;
        r = m;
        g = m - 4;
        b = m - 9;
        h = 0.12 + n * 0.1;
      } else {
        const id = hash2Periodic(Math.floor(bx), row, 16, seed);
        const tint = 0.8 + id * 0.36;
        r = (146 + n * 42) * tint;
        g = (68 + n * 26) * tint;
        b = (50 + n * 20) * tint;
        h = 0.72 + n * 0.25;
      }
      break;
    }
    case 'woodplanks':
    case 'wood': {
      const isPlank = k === 'woodplanks';
      const plankCount = isPlank ? 4 : 1;
      const py = (v * plankCount) % 1;
      const pid = Math.floor(v * plankCount);
      const seam = isPlank && (py < 0.04 || py > 0.96);
      const warp = fbmPeriodic(u, v, 4, 3, seed + pid * 31) * 0.14;
      const ring = Math.sin((v * 20 + warp * 8 + pid * 1.9) * Math.PI * 2) * 0.5 + 0.5;
      const detail = fbmPeriodic(u, v, 8, 3, seed + 17);
      const t = ring * 0.62 + detail * 0.38;
      if (seam) {
        r = 52;
        g = 34;
        b = 18;
        h = 0.1;
      } else {
        const shade = 0.85 + hash2Periodic(pid, 3, 16, seed) * 0.25;
        r = lerp(88, 168, t) * shade;
        g = lerp(58, 120, t) * shade;
        b = lerp(34, 76, t) * shade;
        h = 0.45 + t * 0.38;
      }
      break;
    }
    case 'marble': {
      const n = fbmPeriodic(u, v, 4, 4, seed);
      const vein = Math.pow(Math.abs(Math.sin((u * 3 + v * 2 + n * 2.5) * Math.PI * 2)), 0.32);
      const fine = fbmPeriodic(u, v, 12, 2, seed + 11) * 14;
      r = lerp(128, 232, vein) + fine * 0.4;
      g = lerp(126, 230, vein) + fine * 0.4;
      b = lerp(134, 228, vein) + fine * 0.4;
      h = 0.48 + vein * 0.18;
      break;
    }
    case 'granite': {
      const macro = fbmPeriodic(u, v, 8, 3, seed);
      const speck = valueNoisePeriodic(u * 48, v * 48, 48, seed + 51);
      const fleck = speck > 0.72 ? 1.28 : speck < 0.24 ? 0.52 : 0.92;
      r = (122 + macro * 38) * fleck;
      g = (112 + macro * 34) * fleck;
      b = (106 + macro * 32) * fleck;
      h = 0.38 + speck * 0.45;
      break;
    }
    case 'cobblestone': {
      const gx = u * 5;
      const gy = v * 5;
      const ix = Math.floor(gx);
      const iy = Math.floor(gy);
      let d1 = 9;
      let d2 = 9;
      let cellId = 0;
      for (let oy = -1; oy <= 1; oy++) {
        for (let ox = -1; ox <= 1; ox++) {
          const cx = ix + ox;
          const cy = iy + oy;
          const jx = 0.15 + hash2Periodic(cx, cy, 5, seed + 3) * 0.7;
          const jy = 0.15 + hash2Periodic(cx, cy, 5, seed + 19) * 0.7;
          const dx = cx + jx - gx;
          const dy = cy + jy - gy;
          const d = Math.hypot(dx, dy);
          if (d < d1) {
            d2 = d1;
            d1 = d;
            cellId = hash2Periodic(cx, cy, 5, seed + 41);
          } else if (d < d2) {
            d2 = d;
          }
        }
      }
      const edge = clamp01((d2 - d1) * 5.2);
      const n = fbmPeriodic(u, v, 8, 3, seed);
      const shade = (0.76 + cellId * 0.38) * (0.55 + edge * 0.45);
      r = (118 + n * 42) * shade;
      g = (115 + n * 40) * shade;
      b = (108 + n * 38) * shade;
      h = edge * 0.8 + n * 0.2;
      break;
    }
    case 'pebble': {
      const gx = u * 7;
      const gy = v * 7;
      const ix = Math.floor(gx);
      const iy = Math.floor(gy);
      let d1 = 9;
      let d2 = 9;
      let cid = 0;
      for (let oy = -1; oy <= 1; oy++) {
        for (let ox = -1; ox <= 1; ox++) {
          const cx = ix + ox;
          const cy = iy + oy;
          const dx = cx + 0.2 + hash2Periodic(cx, cy, 7, seed + 5) * 0.6 - gx;
          const dy = cy + 0.2 + hash2Periodic(cx, cy, 7, seed + 13) * 0.6 - gy;
          const d = Math.hypot(dx, dy);
          if (d < d1) {
            d2 = d1;
            d1 = d;
            cid = hash2Periodic(cx, cy, 7, seed + 29);
          } else if (d < d2) {
            d2 = d;
          }
        }
      }
      const dome = clamp01(1 - d1 * 1.45);
      const rim = clamp01((d2 - d1) * 4.5);
      const tint = 0.78 + cid * 0.35;
      r = (118 + dome * 44) * tint * (0.55 + rim * 0.45);
      g = (112 + dome * 42) * tint * (0.55 + rim * 0.45);
      b = (104 + dome * 40) * tint * (0.55 + rim * 0.45);
      h = dome * rim;
      break;
    }
    case 'diamondplate': {
      const cell = 8;
      const cu = (u * cell) % 1;
      const cv = (v * cell) % 1;
      const ix = Math.floor(u * cell);
      const iy = Math.floor(v * cell);
      const flip = ((ix + iy) & 1) === 1;
      const dx = flip ? Math.abs(cu - 0.5) : Math.abs(cv - 0.5);
      const dy = flip ? Math.abs(cv - 0.5) : Math.abs(cu - 0.5);
      const lug = dx < 0.14 && dy < 0.34 ? clamp01(1 - dx * 5.2) : 0;
      const brush = fbmPeriodic(u, v, 16, 2, seed) * 20;
      const base = 128 + brush + lug * 78;
      r = base - 2;
      g = base + 3;
      b = base + 9;
      h = 0.32 + lug * 0.65;
      break;
    }
    case 'corrodedmetal': {
      const rust = fbmPeriodic(u, v, 6, 4, seed);
      const pit = valueNoisePeriodic(u * 32, v * 32, 32, seed + 17);
      const mask = clamp01((rust - 0.36) * 2.6);
      r = lerp(128, 152, mask) + (pit - 0.5) * 32;
      g = lerp(132, 82, mask) + (pit - 0.5) * 24;
      b = lerp(138, 52, mask) + (pit - 0.5) * 18;
      h = 0.55 - mask * 0.25 + pit * 0.25;
      break;
    }
    case 'foil': {
      const n1 = fbmPeriodic(u, v, 8, 3, seed);
      const n2 = fbmPeriodic(u, v, 16, 2, seed + 31);
      const crinkle = Math.abs(n1 - 0.5) * 2;
      const vBase = 178 + n2 * 44 + crinkle * 26;
      r = vBase;
      g = vBase + 3;
      b = vBase + 8;
      h = crinkle * 0.65 + n2 * 0.35;
      break;
    }
    case 'metal': {
      const brush = fbmPeriodic(u, v * 4, 8, 3, seed);
      const micro = valueNoisePeriodic(u * 24, v * 64, 64, seed + 7);
      const base = 136 + brush * 52 + micro * 16;
      r = base - 2;
      g = base + 2;
      b = base + 8;
      h = 0.45 + micro * 0.16;
      break;
    }
    case 'grass':
    case 'leafygrass': {
      const leafy = k === 'leafygrass';
      const n = fbmPeriodic(u, v, 8, 4, seed);
      const blades = valueNoisePeriodic(u * 32, v * 32, 32, seed + 17);
      const t = n * 0.58 + blades * 0.42;
      if (leafy) {
        r = lerp(34, 86, t);
        g = lerp(78, 148, t);
        b = lerp(26, 58, t);
      } else {
        r = lerp(48, 114, t);
        g = lerp(102, 172, t);
        b = lerp(36, 72, t);
      }
      h = 0.25 + t * 0.72;
      break;
    }
    case 'sand': {
      const rip = Math.sin((v * 6 + fbmPeriodic(u, v, 4, 2, seed) * 1.4) * Math.PI * 2) * 0.5 + 0.5;
      const grain = valueNoisePeriodic(u * 48, v * 48, 48, seed + 23);
      const t = rip * 0.45 + grain * 0.55;
      r = lerp(196, 234, t);
      g = lerp(176, 214, t);
      b = lerp(124, 162, t);
      h = rip * 0.6 + grain * 0.25;
      break;
    }
    case 'snow': {
      const n = fbmPeriodic(u, v, 6, 3, seed);
      const sparkle = valueNoisePeriodic(u * 48, v * 48, 48, seed + 43) > 0.9 ? 20 : 0;
      r = 224 + n * 24 + sparkle;
      g = 230 + n * 20 + sparkle;
      b = 240 + n * 15 + sparkle;
      h = 0.45 + n * 0.35;
      break;
    }
    case 'mud': {
      const n = fbmPeriodic(u, v, 6, 4, seed);
      const lump = fbmPeriodic(u, v, 12, 2, seed + 9);
      r = lerp(58, 108, n * 0.7 + lump * 0.3);
      g = lerp(42, 78, n * 0.7 + lump * 0.3);
      b = lerp(28, 52, n * 0.7 + lump * 0.3);
      h = n * 0.6 + lump * 0.4;
      break;
    }
    case 'ground': {
      const n = fbmPeriodic(u, v, 8, 4, seed);
      const grit = valueNoisePeriodic(u * 48, v * 48, 48, seed + 33);
      const t = n * 0.65 + grit * 0.35;
      r = lerp(74, 136, t);
      g = lerp(58, 106, t);
      b = lerp(38, 72, t);
      h = t;
      break;
    }
    case 'asphalt': {
      const n = fbmPeriodic(u, v, 12, 3, seed);
      const grit = valueNoisePeriodic(u * 64, v * 64, 64, seed + 29);
      const t = n * 0.45 + grit * 0.55;
      const base = 36 + t * 56;
      r = base;
      g = base + 2;
      b = base + 5;
      h = grit * 0.7;
      break;
    }
    case 'salt': {
      const n = fbmPeriodic(u, v, 8, 3, seed);
      const crystal = valueNoisePeriodic(u * 40, v * 40, 40, seed + 13);
      const base = 212 + n * 24 + (crystal > 0.78 ? 18 : 0);
      r = base;
      g = base - 2;
      b = base - 6;
      h = 0.4 + crystal * 0.45;
      break;
    }
    case 'ice':
    case 'glacier': {
      const isGlacier = k === 'glacier';
      const n = fbmPeriodic(u, v, 6, 4, seed);
      const crack = Math.pow(Math.max(0, 1 - Math.abs(n - 0.5) * 8), 1.6);
      const loR = isGlacier ? 106 : 148;
      const loG = isGlacier ? 168 : 206;
      const loB = isGlacier ? 210 : 232;
      r = lerp(loR, 232, n * 0.55 + crack * 0.45);
      g = lerp(loG, 246, n * 0.55 + crack * 0.45);
      b = lerp(loB, 255, n * 0.5 + crack * 0.5);
      h = 0.45 + n * 0.25 - crack * 0.2;
      break;
    }
    case 'glass': {
      const n = fbmPeriodic(u, v, 4, 2, seed);
      r = 188 + n * 34;
      g = 218 + n * 28;
      b = 234 + n * 20;
      h = 0.5 + n * 0.05;
      break;
    }
    case 'forcefield': {
      const hx = u * 8;
      const hy = v * 8;
      const hex = Math.abs(Math.sin(hx * Math.PI) * Math.sin(hy * Math.PI));
      const grid = hex < 0.14 ? 1 : 0;
      const n = fbmPeriodic(u, v, 6, 2, seed);
      r = lerp(58, 165, grid * 0.75 + n * 0.25);
      g = lerp(148, 226, grid * 0.75 + n * 0.25);
      b = 255;
      h = 0.5 + grid * 0.12;
      break;
    }
    case 'crackedlava': {
      const n = fbmPeriodic(u, v, 6, 4, seed);
      const crack = Math.max(0, 1 - Math.abs(n - 0.5) * 9.5);
      const glow = Math.pow(crack, 1.35);
      r = lerp(44, 255, glow);
      g = lerp(34, 158, Math.pow(glow, 1.2));
      b = lerp(32, 26, Math.pow(glow, 2.2));
      h = 0.75 - glow * 0.58;
      break;
    }
    case 'fabric': {
      const wx = Math.sin(u * 48 * Math.PI) * 0.5 + 0.5;
      const wy = Math.sin(v * 48 * Math.PI) * 0.5 + 0.5;
      const weave = ((Math.floor(u * 24) + Math.floor(v * 24)) & 1) === 0 ? wx : wy;
      const n = fbmPeriodic(u, v, 8, 2, seed);
      const t = weave * 0.65 + n * 0.35;
      r = lerp(98, 164, t);
      g = lerp(74, 130, t);
      b = lerp(114, 178, t);
      h = 0.3 + weave * 0.55;
      break;
    }
    case 'neon': {
      const pulse = fbmPeriodic(u, v, 4, 2, seed);
      r = lerp(46, 135, pulse);
      g = lerp(218, 255, pulse);
      b = 255;
      h = 0.5;
      break;
    }
    case 'smoothplastic': {
      const micro = fbmPeriodic(u, v, 6, 2, seed);
      const base = 186 + micro * 16;
      r = base;
      g = base;
      b = base + 4;
      h = 0.5 + micro * 0.04;
      break;
    }
    case 'plastic': {
      const micro = valueNoisePeriodic(u * 40, v * 40, 40, seed);
      const base = 154 + micro * 20;
      r = base;
      g = base;
      b = base + 2;
      h = 0.48 + micro * 0.1;
      break;
    }
    case 'slate': {
      const strata = Math.sin((v * 8 + fbmPeriodic(u, v, 4, 3, seed) * 2.2) * Math.PI) * 0.5 + 0.5;
      const n = fbmPeriodic(u, v, 8, 3, seed + 19);
      const t = strata * 0.55 + n * 0.45;
      r = lerp(66, 114, t);
      g = lerp(72, 120, t);
      b = lerp(80, 130, t);
      h = 0.3 + t * 0.55;
      break;
    }
    case 'concrete': {
      const n = fbmPeriodic(u, v, 8, 4, seed);
      const grit = valueNoisePeriodic(u * 48, v * 48, 48, seed + 37);
      const base = 128 + n * 42 + grit * 14;
      r = base;
      g = base + 1;
      b = base - 1;
      h = 0.35 + n * 0.35 + grit * 0.2;
      break;
    }
    case 'pavement': {
      const px = (u * 4) % 1;
      const py = (v * 4) % 1;
      const joint = px < 0.045 || py < 0.045;
      const n = fbmPeriodic(u, v, 8, 3, seed);
      const base = joint ? 86 + n * 18 : 126 + n * 34;
      r = base;
      g = base;
      b = base - 3;
      h = joint ? 0.18 : 0.6 + n * 0.22;
      break;
    }
    case 'basalt': {
      const n = fbmPeriodic(u, v, 8, 4, seed);
      const col = Math.abs(Math.sin((u * 6 + n * 0.6) * Math.PI));
      const base = 44 + n * 28 + col * 18;
      r = base;
      g = base + 2;
      b = base + 6;
      h = 0.3 + col * 0.45 + n * 0.25;
      break;
    }
    case 'limestone': {
      const band = Math.sin((v * 5 + fbmPeriodic(u, v, 4, 3, seed) * 1.2) * Math.PI * 2) * 0.5 + 0.5;
      const n = fbmPeriodic(u, v, 10, 3, seed + 17);
      const t = band * 0.45 + n * 0.55;
      r = lerp(176, 222, t);
      g = lerp(166, 212, t);
      b = lerp(142, 186, t);
      h = 0.35 + t * 0.42;
      break;
    }
    case 'sandstone': {
      const strata = Math.sin((v * 9 + fbmPeriodic(u, v, 4, 3, seed) * 1.5) * Math.PI * 2) * 0.5 + 0.5;
      const grit = valueNoisePeriodic(u * 40, v * 40, 40, seed + 23);
      const t = strata * 0.62 + grit * 0.38;
      r = lerp(162, 222, t);
      g = lerp(114, 168, t);
      b = lerp(74, 118, t);
      h = 0.3 + t * 0.5;
      break;
    }
    case 'rock': {
      const n = fbmPeriodic(u, v, 6, 4, seed);
      const ridge = Math.abs(n - 0.5) * 2;
      const base = 84 + n * 64 - ridge * 18;
      r = base;
      g = base - 2;
      b = base - 6;
      h = 0.25 + n * 0.65;
      break;
    }
    case 'cardboard': {
      const flute = Math.sin(v * 34 * Math.PI * 2) * 0.5 + 0.5;
      const fiber = fbmPeriodic(u * 2, v, 10, 3, seed);
      const t = flute * 0.35 + fiber * 0.65;
      r = lerp(138, 188, t);
      g = lerp(104, 148, t);
      b = lerp(66, 100, t);
      h = 0.38 + flute * 0.32;
      break;
    }
    default: {
      const n = fbmPeriodic(u, v, 8, 3, seed);
      r = lerp(baseColor[0] * 180, Math.min(255, baseColor[0] * 285), n);
      g = lerp(baseColor[1] * 180, Math.min(255, baseColor[1] * 285), n);
      b = lerp(baseColor[2] * 180, Math.min(255, baseColor[2] * 285), n);
      h = 0.35 + n * 0.35;
      break;
    }
  }

  return [clampByte(r), clampByte(g), clampByte(b), clamp01(h)];
}

function resolvePreviewTile(
  entry: RobloxMaterialEntry,
  overrideColor?: [number, number, number],
  onReady?: () => void,
): { tile: RealTextureTile; tint: [number, number, number]; hasRealTexture: boolean } {
  const texUrl = getMaterialTextureUrl(entry.name);
  if (!texUrl) {
    return {
      tile: buildUniformTile(overrideColor || entry.color),
      tint: [1, 1, 1],
      hasRealTexture: false,
    };
  }
  const realTile = REAL_TEXTURE_CACHE.get(texUrl);
  if (!realTile) {
    void loadRealTextureTile(texUrl).then((loaded) => {
      if (loaded && onReady) onReady();
    });
    return {
      tile: buildUniformTile(overrideColor || entry.color),
      tint: [1, 1, 1],
      hasRealTexture: false,
    };
  }
  const shouldTint = Boolean(overrideColor) || !DIRECT_TEXTURE_MATERIALS.has(entry.name);
  if (!shouldTint) {
    return { tile: realTile, tint: [1, 1, 1], hasRealTexture: true };
  }
  const target = overrideColor || entry.color;
  return {
    tile: realTile,
    tint: [
      Math.min(2.2, Math.max(0.12, target[0] / realTile.avgR)),
      Math.min(2.2, Math.max(0.12, target[1] / realTile.avgG)),
      Math.min(2.2, Math.max(0.12, target[2] / realTile.avgB)),
    ],
    hasRealTexture: true,
  };
}

function sampleTileBilinear(
  tile: RealTextureTile,
  u: number,
  v: number,
): [number, number, number, number, number, number] {
  const s = tile.size;
  if (s <= 1) {
    return [tile.rgba[0] / 255, tile.rgba[1] / 255, tile.rgba[2] / 255, tile.height[0], 0, 0];
  }
  const uu = (((u % 1) + 1) % 1) * s;
  const vv = (((v % 1) + 1) % 1) * s;
  const x0 = Math.floor(uu) % s;
  const y0 = Math.floor(vv) % s;
  const x1 = (x0 + 1) % s;
  const y1 = (y0 + 1) % s;
  const fx = uu - Math.floor(uu);
  const fy = vv - Math.floor(vv);

  const i00 = y0 * s + x0;
  const i10 = y0 * s + x1;
  const i01 = y1 * s + x0;
  const i11 = y1 * s + x1;

  const w00 = (1 - fx) * (1 - fy);
  const w10 = fx * (1 - fy);
  const w01 = (1 - fx) * fy;
  const w11 = fx * fy;

  const r = tile.rgba[i00 * 4] * w00 + tile.rgba[i10 * 4] * w10 + tile.rgba[i01 * 4] * w01 + tile.rgba[i11 * 4] * w11;
  const g = tile.rgba[i00 * 4 + 1] * w00 + tile.rgba[i10 * 4 + 1] * w10 + tile.rgba[i01 * 4 + 1] * w01 + tile.rgba[i11 * 4 + 1] * w11;
  const b = tile.rgba[i00 * 4 + 2] * w00 + tile.rgba[i10 * 4 + 2] * w10 + tile.rgba[i01 * 4 + 2] * w01 + tile.rgba[i11 * 4 + 2] * w11;

  const xm = (x0 - 1 + s) % s;
  const ym = (y0 - 1 + s) % s;
  const dHx = tile.height[y0 * s + x1] - tile.height[y0 * s + xm];
  const dHy = tile.height[y1 * s + x0] - tile.height[ym * s + x0];
  const h = tile.height[i00] * w00 + tile.height[i10] * w10 + tile.height[i01] * w01 + tile.height[i11] * w11;

  return [r / 255, g / 255, b / 255, h, dHx, dHy];
}

function normalize3(x: number, y: number, z: number): [number, number, number] {
  const len = Math.hypot(x, y, z) || 1;
  return [x / len, y / len, z / len];
}

function shadeSurface(
  entry: RobloxMaterialEntry,
  tile: RealTextureTile,
  tint: [number, number, number],
  u: number,
  v: number,
  nx: number,
  ny: number,
  nz: number,
  bumpStrength: number,
  scale: number,
): [number, number, number, number] {
  const [rawR, rawG, rawB, h, dHx, dHy] = sampleTileBilinear(tile, u * scale, v * scale);
  const ar = clamp01(rawR * tint[0]);
  const ag = clamp01(rawG * tint[1]);
  const ab = clamp01(rawB * tint[2]);

  // Perturb normal slightly from procedural height map
  let pnx = nx - dHx * bumpStrength;
  let pny = ny - dHy * bumpStrength;
  let pnz = nz;
  [pnx, pny, pnz] = normalize3(pnx, pny, pnz);

  // Key directional light (top-left-front), cool fill light (bottom-right)
  const [kx, ky, kz] = normalize3(-0.55, -0.58, 0.6);
  const [fx, fy, fz] = normalize3(0.65, 0.45, 0.35);

  const ndl = Math.max(0, pnx * kx + pny * ky + pnz * kz);
  const fill = Math.max(0, pnx * fx + pny * fy + pnz * fz);

  // Halfway vector with view = (0, 0, 1)
  const [hx, hy, hz] = normalize3(kx, ky, kz + 1);
  const ndh = Math.max(0, pnx * hx + pny * hy + pnz * hz);
  const ndv = Math.max(0, pnz);

  const rough = clamp01(entry.roughness);
  const metal = clamp01(entry.metalness);
  const shininess = Math.pow(2, (1 - rough) * 8.5 + 1.5);
  const specPower = Math.pow(ndh, shininess);
  const specIntensity = (1 - rough * 0.85) * (metal > 0.3 ? 1.35 : 0.72);
  const fresnel = Math.pow(1 - ndv, 3.2) * (0.28 + (1 - rough) * 0.45);

  // Ambient occlusion driven by cavity height and edge curvature
  const ao = 0.68 + h * 0.32;
  const ambient = 0.28 * ao;
  const diffuse = (ndl * 0.92 + fill * 0.28) * (1 - metal * 0.65);

  const specR = lerp(1, ar, metal);
  const specG = lerp(1, ag, metal);
  const specB = lerp(1, ab, metal);

  const emissive = entry.emissive ?? 0;
  let r = ar * (ambient + diffuse) + specR * specPower * specIntensity + specR * fresnel * 0.42 + ar * emissive;
  let g = ag * (ambient + diffuse) + specG * specPower * specIntensity + specG * fresnel * 0.45 + ag * emissive;
  let b = ab * (ambient + diffuse) + specB * specPower * specIntensity + specB * fresnel * 0.52 + ab * emissive;

  // Soft environment reflection band on glossy/metallic surfaces
  if (metal > 0.4 || rough < 0.25) {
    const sky = clamp01(0.5 - pny * 0.6 + pnx * 0.25);
    const reflAmt = (metal * 0.48 + (1 - rough) * 0.28) * (0.35 + fresnel);
    r = lerp(r, r * 0.4 + lerp(0.28, 0.92, sky) * specR, reflAmt);
    g = lerp(g, g * 0.4 + lerp(0.32, 0.96, sky) * specG, reflAmt);
    b = lerp(b, b * 0.4 + lerp(0.4, 1.0, sky) * specB, reflAmt);
  }

  let alpha = 1;
  if (entry.transparent && entry.transparent > 0) {
    alpha = clamp01(1 - entry.transparent * (1 - fresnel * 1.15 - specPower * 0.9));
  }

  return [clampByte(r * 255), clampByte(g * 255), clampByte(b * 255), clampByte(alpha * 255)];
}

export function renderMaterialPreviewToCanvas(
  canvas: HTMLCanvasElement,
  entry: RobloxMaterialEntry,
  opts: MaterialPreviewOptions = {},
): void {
  const size = Math.max(40, Math.min(256, Math.round(opts.size || canvas.width || 96)));
  if (canvas.width !== size) canvas.width = size;
  if (canvas.height !== size) canvas.height = size;
  const ctx = canvas.getContext('2d');
  if (!ctx) return;

  const shape: MaterialPreviewShape = opts.shape || 'sphere';
  const yaw = opts.yaw ?? 0.35;
  const pitch = opts.pitch ?? 0.22;
  const tileScale = opts.tileScale ?? 1.65;
  const { tile, tint, hasRealTexture } = resolvePreviewTile(entry, opts.overrideColor, () => {
    if (canvas.isConnected !== false) {
      renderMaterialPreviewToCanvas(canvas, entry, opts);
    }
  });
  const bumpStrength = !hasRealTexture
    ? 0
    : entry.roughness < 0.2
      ? 0.35
      : entry.name === 'DiamondPlate'
        ? 2.4
        : 1.35;

  const img = ctx.createImageData(size, size);
  const data = img.data;
  const cosY = Math.cos(yaw);
  const sinY = Math.sin(yaw);
  const cosP = Math.cos(pitch);
  const sinP = Math.sin(pitch);

  const rotateVec = (x: number, y: number, z: number): [number, number, number] => {
    const x1 = x * cosY + z * sinY;
    const z1 = -x * sinY + z * cosY;
    const y2 = y * cosP - z1 * sinP;
    const z2 = y * sinP + z1 * cosP;
    return [x1, y2, z2];
  };

  for (let py = 0; py < size; py++) {
    const sy = ((py + 0.5) / size) * 2 - 1;
    for (let px = 0; px < size; px++) {
      const sx = ((px + 0.5) / size) * 2 - 1;
      const outIdx = (py * size + px) * 4;

      if (shape === 'sphere') {
        const radius = 0.88;
        const rr = sx * sx + sy * sy;
        if (rr > radius * radius) {
          // Subtle soft ground shadow below sphere
          const shX = sx / 0.72;
          const shY = (sy - 0.82) / 0.16;
          const sh = shX * shX + shY * shY;
          if (sh < 1 && sy > 0.6) {
            data[outIdx] = 0;
            data[outIdx + 1] = 0;
            data[outIdx + 2] = 0;
            data[outIdx + 3] = clampByte((1 - sh) * 62);
          }
          continue;
        }
        const nx = sx / radius;
        const ny = sy / radius;
        const nz = Math.sqrt(Math.max(0, 1 - nx * nx - ny * ny));
        const [rx, ry, rz] = rotateVec(nx, ny, nz);
        const u = Math.atan2(rx, rz) / (Math.PI * 2) + 0.5;
        const v = Math.acos(Math.max(-1, Math.min(1, ry))) / Math.PI;
        const [r, g, b, a] = shadeSurface(entry, tile, tint, u, v, nx, ny, nz, bumpStrength, tileScale);
        // Antialias outer rim
        const edgeDist = radius - Math.sqrt(rr);
        const aa = clamp01(edgeDist * size * 0.5);
        data[outIdx] = r;
        data[outIdx + 1] = g;
        data[outIdx + 2] = b;
        data[outIdx + 3] = clampByte(a * aa);
      } else if (shape === 'cylinder') {
        const halfW = 0.58;
        const halfH = 0.68;
        const capY = 0.18;
        const topDist = ((sx / halfW) ** 2) + (((sy + halfH - capY * 0.5) / capY) ** 2);
        const inTop = topDist <= 1;
        const inBody = Math.abs(sx) <= halfW && sy >= -halfH + capY * 0.5 && sy <= halfH;
        const botDist = ((sx / halfW) ** 2) + (((sy - halfH) / capY) ** 2);
        const inBot = sy > halfH && botDist <= 1;

        if (!inTop && !inBody && !inBot) {
          continue;
        }

        let u = 0;
        let v = 0;
        let nx = 0;
        let ny = 0;
        let nz = 1;
        if (inTop) {
          nx = 0;
          ny = -0.92;
          nz = 0.39;
          u = (sx / (halfW * 2) + 0.5) + yaw * 0.25;
          v = ((sy + halfH) / (capY * 2)) + pitch * 0.25;
        } else {
          nx = Math.max(-1, Math.min(1, sx / halfW));
          nz = Math.sqrt(Math.max(0.05, 1 - nx * nx));
          ny = 0.08;
          [nx, ny, nz] = normalize3(nx, ny, nz);
          u = Math.atan2(nx, nz) / (Math.PI * 2) + 0.5 + yaw / (Math.PI * 2);
          v = (sy + halfH) / (halfH * 2) + pitch * 0.2;
        }
        const [r, g, b, a] = shadeSurface(entry, tile, tint, u, v, nx, ny, nz, bumpStrength, tileScale * 0.9);
        data[outIdx] = r;
        data[outIdx + 1] = g;
        data[outIdx + 2] = b;
        data[outIdx + 3] = a;
      } else {
        // Isometric cube with 3 visible shaded faces
        const x = sx * 1.15;
        const y = sy * 1.15;
        const ax = Math.abs(x);
        const topFace = y <= ax * 0.55 - 0.1 && y >= -0.82 && ax <= 0.72 && (y + 0.82) >= ax * 0.55;
        const leftFace = !topFace && x <= 0 && x >= -0.72 && y >= ax * 0.55 - 0.1 && y <= 0.82 - ax * 0.55 + 0.08;
        const rightFace = !topFace && x > 0 && x <= 0.72 && y >= ax * 0.55 - 0.1 && y <= 0.82 - ax * 0.55 + 0.08;

        if (!topFace && !leftFace && !rightFace) {
          continue;
        }
        let u = 0;
        let v = 0;
        let nx = 0;
        let ny = 0;
        let nz = 1;
        if (topFace) {
          nx = 0;
          ny = -0.88;
          nz = 0.48;
          u = (x + 0.72) / 1.44 + yaw * 0.22;
          v = (y + 0.82) / 0.82 + pitch * 0.22;
        } else if (leftFace) {
          nx = -0.72;
          ny = 0.22;
          nz = 0.65;
          u = (x + 0.72) / 0.72 + yaw * 0.22;
          v = (y + 0.1) / 0.92 + pitch * 0.22;
        } else {
          nx = 0.72;
          ny = 0.22;
          nz = 0.65;
          u = x / 0.72 + yaw * 0.22;
          v = (y + 0.1) / 0.92 + pitch * 0.22;
        }
        const [r, g, b, a] = shadeSurface(entry, tile, tint, u, v, nx, ny, nz, bumpStrength, tileScale * 0.85);
        data[outIdx] = r;
        data[outIdx + 1] = g;
        data[outIdx + 2] = b;
        data[outIdx + 3] = a;
      }
    }
  }

  ctx.putImageData(img, 0, 0);
}

export function renderMaterialPreviewDataUrl(
  entry: RobloxMaterialEntry,
  opts: MaterialPreviewOptions = {},
): string {
  if (typeof document === 'undefined') return getMaterialTextureUrl(entry.name);
  const size = Math.max(40, Math.min(256, Math.round(opts.size || 96)));
  const shape = opts.shape || 'sphere';
  const yaw = opts.yaw ?? 0.35;
  const pitch = opts.pitch ?? 0.22;
  const tileScale = opts.tileScale ?? 1.65;
  const col = opts.overrideColor || entry.color;
  const texUrl = getMaterialTextureUrl(entry.name);
  const realLoaded = texUrl ? REAL_TEXTURE_CACHE.has(texUrl) : true;
  if (texUrl && !realLoaded) {
    void loadRealTextureTile(texUrl);
    if (shape === 'sphere' && !opts.overrideColor) {
      return texUrl;
    }
  }
  const cacheKey = `${entry.name}|${texUrl}|${realLoaded ? 1 : 0}|${size}|${shape}|${yaw.toFixed(2)}|${pitch.toFixed(2)}|${tileScale.toFixed(2)}|${col[0].toFixed(2)},${col[1].toFixed(2)},${col[2].toFixed(2)}`;
  const cached = SPHERE_URL_CACHE.get(cacheKey);
  if (cached) return cached;

  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  renderMaterialPreviewToCanvas(canvas, entry, opts);
  const url = canvas.toDataURL('image/png');
  if (realLoaded && SPHERE_URL_CACHE.size < 256) {
    SPHERE_URL_CACHE.set(cacheKey, url);
  }
  return url;
}

export function generateProceduralMaterialTexture(
  prompt: string,
  seed: number,
): GeneratedMaterialTexture {
  const size = 256;
  const lower = (prompt || '').toLowerCase();
  const resolved = resolveBaseMaterial(lower);
  const fullSeed = (hashString(lower) ^ Math.imul(Math.floor(seed) | 0, 2654435761)) >>> 0;

  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  if (!ctx) {
    return {
      dataUrl: '',
      avgColor: [0.5, 0.5, 0.5],
      baseMaterial: resolved.baseMaterial,
    };
  }

  const imageData = ctx.createImageData(size, size);
  const data = imageData.data;

  let sumR = 0;
  let sumG = 0;
  let sumB = 0;

  const baseEntry = ROBLOX_MATERIALS.find((m) => m.name === resolved.baseMaterial);
  const baseColor: [number, number, number] = baseEntry ? baseEntry.color : [0.5, 0.5, 0.5];

  for (let y = 0; y < size; y++) {
    const v = y / size;
    for (let x = 0; x < size; x++) {
      const u = x / size;
      const [cr, cg, cb] = sampleMaterialPixel(resolved.baseMaterial, u, v, fullSeed, baseColor);
      const idx = (y * size + x) * 4;
      data[idx] = cr;
      data[idx + 1] = cg;
      data[idx + 2] = cb;
      data[idx + 3] = 255;
      sumR += cr;
      sumG += cg;
      sumB += cb;
    }
  }

  ctx.putImageData(imageData, 0, 0);
  const pixelCount = size * size;
  return {
    dataUrl: canvas.toDataURL('image/png'),
    avgColor: [
      sumR / (pixelCount * 255),
      sumG / (pixelCount * 255),
      sumB / (pixelCount * 255),
    ],
    baseMaterial: resolved.baseMaterial,
  };
}

export interface MaterialContextMenuItem {
  id: string;
  label: string;
  icon: string | null;
  shortcut?: string;
  separator?: boolean;
  disabled?: boolean;
  action?: () => void;
}

export interface MaterialContextMenuCallbacks {
  onApply: () => void;
  onToggleOverride: () => void;
  onCreateVariant: () => void;
  onShowInExplorer?: () => void;
  onCopyName: () => void;
  onRename?: () => void;
  onDelete?: () => void;
}

export interface MaterialContextMenuOptions {
  name: string;
  isVariant: boolean;
  isOverridden: boolean;
  dark?: boolean;
  callbacks: MaterialContextMenuCallbacks;
}

export function buildMaterialContextMenuItems(
  opts: MaterialContextMenuOptions,
): MaterialContextMenuItem[] {
  const dark = Boolean(opts.dark);
  const fillIcon = dark ? '/studio-icons/material/Fill.png' : '/studio-icons/material/Fill-lighttheme.png';
  return [
    {
      id: 'apply',
      label: 'Apply to Selected Parts',
      icon: '/studio-icons/material/Apply_to_Selection.png',
      action: opts.callbacks.onApply,
    },
    {
      id: 'override',
      label: opts.isOverridden ? 'Clear Override' : 'Set as Override',
      icon: fillIcon,
      action: opts.callbacks.onToggleOverride,
    },
    { id: 'sep-1', label: '', icon: null, separator: true },
    {
      id: 'create-variant',
      label: 'Create Material Variant',
      icon: '/studio-icons/material/Create_New_Variant.png',
      action: opts.callbacks.onCreateVariant,
    },
    ...(opts.callbacks.onShowInExplorer
      ? [
          {
            id: 'show-in-explorer',
            label: 'Show in Explorer',
            icon: '/studio-icons/material/Show_in_Explorer.png',
            action: opts.callbacks.onShowInExplorer,
          },
        ]
      : []),
    {
      id: 'copy-name',
      label: 'Copy Material Name',
      icon: '/studio-icons/ribbon_copy_16.png',
      action: opts.callbacks.onCopyName,
    },
    { id: 'sep-2', label: '', icon: null, separator: true },
    {
      id: 'rename',
      label: 'Rename',
      icon: '/studio-icons/material/Edit.png',
      shortcut: 'F2',
      disabled: !opts.isVariant || !opts.callbacks.onRename,
      action: opts.callbacks.onRename,
    },
    {
      id: 'delete',
      label: 'Delete',
      icon: '/studio-icons/ctx_delete.png',
      shortcut: 'Del',
      disabled: !opts.isVariant || !opts.callbacks.onDelete,
      action: opts.callbacks.onDelete,
    },
  ];
}

export function openMaterialContextMenu(
  ev: MouseEvent,
  opts: MaterialContextMenuOptions,
): () => void {
  ev.preventDefault();
  ev.stopPropagation();
  if (typeof document === 'undefined') return () => {};

  const existing = document.querySelector<HTMLElement>('.st-ctx-menu[data-mm-ctx="1"]');
  if (existing) existing.remove();

  const items = buildMaterialContextMenuItems(opts);
  const menu = document.createElement('div');
  menu.className = 'st-ctx-menu';
  menu.setAttribute('role', 'menu');
  menu.setAttribute('aria-label', `${opts.name} actions`);
  menu.dataset.mmCtx = '1';

  const close = () => {
    window.removeEventListener('pointerdown', onOutside, true);
    window.removeEventListener('keydown', onKeyDown, true);
    window.removeEventListener('resize', close);
    menu.remove();
  };

  const onOutside = (pe: PointerEvent) => {
    if (!menu.contains(pe.target as Node)) close();
  };
  const onKeyDown = (ke: KeyboardEvent) => {
    if (ke.key === 'Escape') {
      ke.preventDefault();
      close();
    }
  };

  for (const item of items) {
    if (item.separator) {
      const sep = document.createElement('div');
      sep.className = 'st-ctx-sep';
      sep.setAttribute('role', 'separator');
      menu.appendChild(sep);
      continue;
    }
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'st-ctx-item';
    btn.setAttribute('role', 'menuitem');
    if (item.disabled) {
      btn.disabled = true;
      btn.setAttribute('aria-disabled', 'true');
    }
    const ico = document.createElement('span');
    ico.className = 'st-ctx-icon';
    if (item.icon) {
      const img = document.createElement('img');
      img.src = item.icon;
      img.alt = '';
      img.width = 16;
      img.height = 16;
      img.draggable = false;
      ico.appendChild(img);
    }
    const label = document.createElement('span');
    label.className = 'st-ctx-label';
    label.textContent = item.label;
    btn.appendChild(ico);
    btn.appendChild(label);
    if (item.shortcut) {
      const sc = document.createElement('span');
      sc.className = 'st-ctx-shortcut';
      sc.textContent = item.shortcut;
      btn.appendChild(sc);
    }
    btn.addEventListener('click', (ce) => {
      ce.stopPropagation();
      if (item.disabled) return;
      close();
      item.action?.();
    });
    menu.appendChild(btn);
  }

  menu.addEventListener('contextmenu', (ce) => {
    ce.preventDefault();
    ce.stopPropagation();
  });

  document.body.appendChild(menu);
  const rect = menu.getBoundingClientRect();
  const maxX = Math.max(4, window.innerWidth - rect.width - 4);
  const maxY = Math.max(4, window.innerHeight - rect.height - 4);
  menu.style.left = `${Math.min(Math.max(4, ev.clientX), maxX)}px`;
  menu.style.top = `${Math.min(Math.max(4, ev.clientY), maxY)}px`;

  window.addEventListener('pointerdown', onOutside, true);
  window.addEventListener('keydown', onKeyDown, true);
  window.addEventListener('resize', close);
  return close;
}
