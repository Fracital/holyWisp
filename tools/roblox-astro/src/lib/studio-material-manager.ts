export type MaterialPatternName = 'Regular' | 'Organic';

export type MaterialAlphaModeName = 'Overlay' | 'Transparency' | 'TintMask' | 'Opaque';

export type SurfaceTypeName =
  | 'Smooth'
  | 'Glue'
  | 'Weld'
  | 'Studs'
  | 'Inlet'
  | 'Universal'
  | 'Hinge'
  | 'Motor'
  | 'SteppingMotor'
  | 'SmoothNoOutlines';

export const ENUM_MATERIAL_PATTERN: readonly MaterialPatternName[] = ['Regular', 'Organic'] as const;

export const ENUM_MATERIAL_PATTERN_VALUES: Readonly<Record<MaterialPatternName, number>> = {
  Regular: 0,
  Organic: 1,
};

export const ENUM_ALPHA_MODE: readonly MaterialAlphaModeName[] = [
  'Overlay',
  'Transparency',
  'TintMask',
  'Opaque',
] as const;

export const ENUM_ALPHA_MODE_VALUES: Readonly<Record<MaterialAlphaModeName, number>> = {
  Overlay: 0,
  Transparency: 1,
  TintMask: 2,
  Opaque: 3,
};

export const ENUM_SURFACE_TYPE: readonly SurfaceTypeName[] = [
  'Smooth',
  'Glue',
  'Weld',
  'Studs',
  'Inlet',
  'Universal',
  'Hinge',
  'Motor',
  'SteppingMotor',
  'SmoothNoOutlines',
] as const;

export const ENUM_SURFACE_TYPE_VALUES: Readonly<Record<SurfaceTypeName, number>> = {
  Smooth: 0,
  Glue: 1,
  Weld: 2,
  Studs: 3,
  Inlet: 4,
  Universal: 5,
  Hinge: 6,
  Motor: 7,
  SteppingMotor: 8,
  SmoothNoOutlines: 10,
};

export const MATERIAL_VARIANT_LIMITS = {
  studsPerTile: { min: 0.1, max: 20, default: 10, ticks: 200 },
  emissiveStrength: { min: 0, max: 40, default: 1, ticks: 2000 },
  density: { min: 0.01, max: 100 },
  friction: { min: 0, max: 2 },
  elasticity: { min: 0, max: 1 },
  frictionWeight: { min: 0, max: 100, default: 1 },
  elasticityWeight: { min: 0, max: 100, default: 1 },
} as const;

export interface RobloxMaterialEntry {
  name: string;
  category: string;
  color: [number, number, number];
  roughness: number;
  metalness: number;
  enumValue?: number;
  browsable?: boolean;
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
  materialPattern: MaterialPatternName;
  studsPerTile: number;
  colorMap: string;
  metalnessMap: string;
  normalMap: string;
  roughnessMap: string;
  emissiveMaskContent?: string;
  emissiveStrength?: number;
  emissiveTint?: [number, number, number];
  alphaMode?: MaterialAlphaModeName;
  texturePack?: string;
  density: number;
  friction: number;
  elasticity: number;
  frictionWeight?: number;
  elasticityWeight?: number;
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
] as const;

export type MmTreeCategory = (typeof MM_TREE_CATEGORIES)[number];

export const ROBLOX_MATERIALS: RobloxMaterialEntry[] = [
  { name: 'Plastic', category: 'Plastic', enumValue: 256, color: [0.64, 0.64, 0.65], roughness: 0.52, metalness: 0.0, density: 0.7, friction: 0.3, elasticity: 0.5 },
  { name: 'SmoothPlastic', category: 'Plastic', enumValue: 272, color: [0.76, 0.76, 0.78], roughness: 0.18, metalness: 0.0, density: 0.7, friction: 0.2, elasticity: 0.5 },
  { name: 'Neon', category: 'Plastic', enumValue: 288, color: [0.22, 0.88, 1.0], roughness: 0.12, metalness: 0.0, density: 0.7, friction: 0.3, elasticity: 0.5, emissive: 0.85 },
  { name: 'Wood', category: 'Wood', enumValue: 512, color: [0.49, 0.34, 0.21], roughness: 0.76, metalness: 0.0, density: 0.35, friction: 0.48, elasticity: 0.2 },
  { name: 'WoodPlanks', category: 'Wood', enumValue: 528, color: [0.56, 0.4, 0.24], roughness: 0.72, metalness: 0.0, density: 0.35, friction: 0.48, elasticity: 0.2 },
  { name: 'Marble', category: 'Rock', enumValue: 784, color: [0.87, 0.86, 0.84], roughness: 0.22, metalness: 0.0, density: 2.55, friction: 0.22, elasticity: 0.2 },
  { name: 'Slate', category: 'Rock', enumValue: 800, color: [0.35, 0.37, 0.4], roughness: 0.82, metalness: 0.0, density: 2.7, friction: 0.4, elasticity: 0.15 },
  { name: 'Concrete', category: 'Concrete', enumValue: 816, color: [0.58, 0.59, 0.58], roughness: 0.88, metalness: 0.0, density: 2.38, friction: 0.7, elasticity: 0.2 },
  { name: 'Granite', category: 'Rock', enumValue: 832, color: [0.48, 0.44, 0.42], roughness: 0.64, metalness: 0.0, density: 2.75, friction: 0.4, elasticity: 0.2 },
  { name: 'Brick', category: 'Brick', enumValue: 848, color: [0.61, 0.3, 0.24], roughness: 0.85, metalness: 0.0, density: 2.4, friction: 0.8, elasticity: 0.15 },
  { name: 'Pebble', category: 'Rock', enumValue: 864, color: [0.52, 0.5, 0.47], roughness: 0.8, metalness: 0.0, density: 2.4, friction: 0.4, elasticity: 0.15 },
  { name: 'Cobblestone', category: 'Rock', enumValue: 880, color: [0.47, 0.46, 0.43], roughness: 0.86, metalness: 0.0, density: 2.5, friction: 0.45, elasticity: 0.2 },
  { name: 'CorrodedMetal', category: 'Metal', enumValue: 1040, color: [0.48, 0.34, 0.26], roughness: 0.78, metalness: 0.62, density: 7.8, friction: 0.4, elasticity: 0.25 },
  { name: 'DiamondPlate', category: 'Metal', enumValue: 1056, color: [0.55, 0.58, 0.62], roughness: 0.36, metalness: 0.88, density: 7.8, friction: 0.35, elasticity: 0.25 },
  { name: 'Foil', category: 'Metal', enumValue: 1072, color: [0.82, 0.84, 0.87], roughness: 0.16, metalness: 0.96, density: 2.7, friction: 0.3, elasticity: 0.25 },
  { name: 'Metal', category: 'Metal', enumValue: 1088, color: [0.63, 0.65, 0.68], roughness: 0.28, metalness: 0.92, density: 7.8, friction: 0.4, elasticity: 0.25 },
  { name: 'Grass', category: 'Organic', enumValue: 1280, color: [0.29, 0.55, 0.24], roughness: 0.88, metalness: 0.0, density: 0.9, friction: 0.8, elasticity: 0.1 },
  { name: 'LeafyGrass', category: 'Organic', enumValue: 1284, color: [0.24, 0.49, 0.2], roughness: 0.9, metalness: 0.0, density: 0.85, friction: 0.82, elasticity: 0.1 },
  { name: 'Sand', category: 'Ground', enumValue: 1296, color: [0.85, 0.78, 0.58], roughness: 0.91, metalness: 0.0, density: 1.5, friction: 0.8, elasticity: 0.05 },
  { name: 'Fabric', category: 'Fabric', enumValue: 1312, color: [0.58, 0.42, 0.55], roughness: 0.93, metalness: 0.0, density: 0.7, friction: 0.85, elasticity: 0.15 },
  { name: 'Snow', category: 'Ice', enumValue: 1328, color: [0.94, 0.96, 0.99], roughness: 0.84, metalness: 0.0, density: 0.35, friction: 0.25, elasticity: 0.05 },
  { name: 'Mud', category: 'Ground', enumValue: 1344, color: [0.33, 0.24, 0.16], roughness: 0.68, metalness: 0.0, density: 1.6, friction: 0.65, elasticity: 0.05 },
  { name: 'Ground', category: 'Ground', enumValue: 1360, color: [0.42, 0.33, 0.22], roughness: 0.92, metalness: 0.0, density: 1.5, friction: 0.75, elasticity: 0.1 },
  { name: 'Asphalt', category: 'Ground', enumValue: 1376, color: [0.22, 0.23, 0.25], roughness: 0.91, metalness: 0.0, density: 2.3, friction: 0.85, elasticity: 0.15 },
  { name: 'Salt', category: 'Ground', enumValue: 1392, color: [0.91, 0.9, 0.88], roughness: 0.86, metalness: 0.0, density: 2.1, friction: 0.6, elasticity: 0.1 },
  { name: 'Ice', category: 'Ice', enumValue: 1536, color: [0.67, 0.86, 0.95], roughness: 0.12, metalness: 0.0, density: 0.92, friction: 0.02, elasticity: 0.15, transparent: 0.2 },
  { name: 'Glacier', category: 'Ice', enumValue: 1552, color: [0.56, 0.78, 0.9], roughness: 0.24, metalness: 0.0, density: 0.92, friction: 0.05, elasticity: 0.15 },
  { name: 'Glass', category: 'Glass', enumValue: 1568, color: [0.78, 0.89, 0.94], roughness: 0.05, metalness: 0.0, density: 2.4, friction: 0.2, elasticity: 0.2, transparent: 0.48 },
  { name: 'ForceField', category: 'Glass', enumValue: 1584, color: [0.38, 0.72, 1.0], roughness: 0.08, metalness: 0.0, density: 0.7, friction: 0.3, elasticity: 0.5, emissive: 0.45, transparent: 0.5 },
  { name: 'CrackedLava', category: 'Rock', enumValue: 804, color: [0.95, 0.34, 0.12], roughness: 0.6, metalness: 0.0, density: 2.6, friction: 0.6, elasticity: 0.15, emissive: 0.55 },
  { name: 'Basalt', category: 'Rock', enumValue: 788, color: [0.23, 0.24, 0.26], roughness: 0.88, metalness: 0.0, density: 2.9, friction: 0.55, elasticity: 0.15 },
  { name: 'Limestone', category: 'Rock', enumValue: 820, color: [0.79, 0.75, 0.66], roughness: 0.83, metalness: 0.0, density: 2.5, friction: 0.55, elasticity: 0.15 },
  { name: 'Pavement', category: 'Concrete', enumValue: 836, color: [0.53, 0.53, 0.51], roughness: 0.84, metalness: 0.0, density: 2.35, friction: 0.65, elasticity: 0.2 },
  { name: 'Sandstone', category: 'Rock', enumValue: 912, color: [0.76, 0.57, 0.39], roughness: 0.87, metalness: 0.0, density: 2.3, friction: 0.6, elasticity: 0.15 },
  { name: 'Rock', category: 'Rock', enumValue: 896, color: [0.43, 0.42, 0.4], roughness: 0.9, metalness: 0.0, density: 2.6, friction: 0.65, elasticity: 0.15 },
  { name: 'Cardboard', category: 'Wood', enumValue: 2304, color: [0.68, 0.54, 0.38], roughness: 0.89, metalness: 0.0, density: 0.4, friction: 0.5, elasticity: 0.15 },
  { name: 'Carpet', category: 'Fabric', enumValue: 2305, color: [0.56, 0.48, 0.44], roughness: 0.95, metalness: 0.0, density: 0.55, friction: 0.85, elasticity: 0.1 },
  { name: 'CeramicTiles', category: 'Brick', enumValue: 2306, color: [0.85, 0.84, 0.81], roughness: 0.24, metalness: 0.0, density: 2.4, friction: 0.35, elasticity: 0.2 },
  { name: 'ClayRoofTiles', category: 'Brick', enumValue: 2307, color: [0.72, 0.36, 0.24], roughness: 0.78, metalness: 0.0, density: 2.2, friction: 0.65, elasticity: 0.18 },
  { name: 'RoofShingles', category: 'Wood', enumValue: 2308, color: [0.34, 0.33, 0.34], roughness: 0.84, metalness: 0.0, density: 1.3, friction: 0.7, elasticity: 0.15 },
  { name: 'Leather', category: 'Fabric', enumValue: 2309, color: [0.44, 0.27, 0.18], roughness: 0.54, metalness: 0.0, density: 0.86, friction: 0.6, elasticity: 0.25 },
  { name: 'Plaster', category: 'Concrete', enumValue: 2310, color: [0.88, 0.86, 0.82], roughness: 0.82, metalness: 0.0, density: 1.8, friction: 0.6, elasticity: 0.15 },
  { name: 'Rubber', category: 'Plastic', enumValue: 2311, color: [0.19, 0.2, 0.22], roughness: 0.66, metalness: 0.0, density: 1.1, friction: 0.95, elasticity: 0.75 },
];

export const NON_BROWSABLE_MATERIALS: readonly RobloxMaterialEntry[] = [
  { name: 'Air', category: 'Ground', enumValue: 1792, browsable: false, color: [0.85, 0.92, 0.98], roughness: 0.0, metalness: 0.0, density: 0.01, friction: 0.0, elasticity: 0.0, transparent: 1.0 },
  { name: 'Water', category: 'Ground', enumValue: 2048, browsable: false, color: [0.16, 0.52, 0.74], roughness: 0.06, metalness: 0.0, density: 1.0, friction: 0.02, elasticity: 0.0, transparent: 0.55 },
] as const;

export const ALL_ENUM_MATERIALS: readonly RobloxMaterialEntry[] = [
  ...ROBLOX_MATERIALS,
  ...NON_BROWSABLE_MATERIALS,
];

export interface GeneratedMaterialTexture {
  dataUrl: string;
  avgColor: [number, number, number];
  baseMaterial: string;
}

export interface GeneratedMaterialPbrMaps {
  colorMapDataUrl: string;
  normalMapDataUrl: string;
  roughnessMapDataUrl: string;
  metalnessMapDataUrl: string;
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
  studsPerTile?: number;
  materialPattern?: MaterialPatternName;
  colorMapUrl?: string;
  metalnessMapUrl?: string;
  normalMapUrl?: string;
  roughnessMapUrl?: string;
  emissiveMaskUrl?: string;
  emissiveStrength?: number;
  emissiveTint?: [number, number, number];
  alphaMode?: MaterialAlphaModeName;
  ownerDocument?: Document | null;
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
  if (lower.includes('cardboard') || lower.includes('kraft') || lower.includes('corrugat')) return { kind: 'cardboard', baseMaterial: 'Cardboard' };
  if (lower.includes('carpet') || lower.includes('rug')) return { kind: 'carpet', baseMaterial: 'Carpet' };
  if (lower.includes('ceramic') || lower.includes('porcelain') || lower.includes('terrazzo')) return { kind: 'ceramictiles', baseMaterial: 'CeramicTiles' };
  if (lower.includes('clay') || lower.includes('terracotta')) return { kind: 'clayrooftiles', baseMaterial: 'ClayRoofTiles' };
  if (lower.includes('shingle') || lower.includes('roof')) return { kind: 'roofshingles', baseMaterial: 'RoofShingles' };
  if (lower.includes('tile')) return { kind: 'ceramictiles', baseMaterial: 'CeramicTiles' };
  if (lower.includes('leather') || lower.includes('hide') || lower.includes('suede')) return { kind: 'leather', baseMaterial: 'Leather' };
  if (lower.includes('plaster') || lower.includes('stucco') || lower.includes('drywall')) return { kind: 'plaster', baseMaterial: 'Plaster' };
  if (lower.includes('rubber') || lower.includes('elastomer') || lower.includes('tire')) return { kind: 'rubber', baseMaterial: 'Rubber' };
  if (lower.includes('brick')) return { kind: 'brick', baseMaterial: 'Brick' };
  if (lower.includes('plank') || lower.includes('boardwalk') || lower.includes('decking')) return { kind: 'plank', baseMaterial: 'WoodPlanks' };
  if (lower.includes('wood') || lower.includes('oak') || lower.includes('pine') || lower.includes('timber') || lower.includes('bark') || lower.includes('birch') || lower.includes('mahogany')) return { kind: 'wood', baseMaterial: 'Wood' };
  if (lower.includes('granite')) return { kind: 'granite', baseMaterial: 'Granite' };
  if (lower.includes('marble')) return { kind: 'marble', baseMaterial: 'Marble' };
  if (lower.includes('diamond')) return { kind: 'diamond', baseMaterial: 'DiamondPlate' };
  if (lower.includes('corrod') || lower.includes('rust') || lower.includes('patina')) return { kind: 'corroded', baseMaterial: 'CorrodedMetal' };
  if (lower.includes('foil')) return { kind: 'foil', baseMaterial: 'Foil' };
  if (lower.includes('metal') || lower.includes('steel') || lower.includes('iron') || lower.includes('copper') || lower.includes('gold') || lower.includes('silver') || lower.includes('chrome') || lower.includes('bronze') || lower.includes('aluminum')) return { kind: 'metal', baseMaterial: 'Metal' };
  if (lower.includes('leaf') || lower.includes('moss')) return { kind: 'leaf', baseMaterial: 'LeafyGrass' };
  if (lower.includes('grass') || lower.includes('turf') || lower.includes('lawn')) return { kind: 'grass', baseMaterial: 'Grass' };
  if (lower.includes('sandstone')) return { kind: 'sandstone', baseMaterial: 'Sandstone' };
  if (lower.includes('sand')) return { kind: 'sand', baseMaterial: 'Sand' };
  if (lower.includes('lava') || lower.includes('magma')) return { kind: 'lava', baseMaterial: 'CrackedLava' };
  if (lower.includes('glacier')) return { kind: 'glacier', baseMaterial: 'Glacier' };
  if (lower.includes('ice')) return { kind: 'ice', baseMaterial: 'Ice' };
  if (lower.includes('snow')) return { kind: 'snow', baseMaterial: 'Snow' };
  if (lower.includes('fabric') || lower.includes('cloth')) return { kind: 'fabric', baseMaterial: 'Fabric' };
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
  Carpet: '/studio-textures/materials/fabric.png',
  CeramicTiles: '/studio-textures/materials/marble.png',
  ClayRoofTiles: '/studio-textures/materials/brick.png',
  RoofShingles: '/studio-textures/materials/slate.png',
  Leather: '/studio-textures/materials/fabric.png',
  Plaster: '/studio-textures/materials/concrete.png',
  Rubber: '',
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
const FAILED_TEXTURE_URLS = new Set<string>();
const SPHERE_URL_CACHE = new Map<string, string>();
const TEXTURE_LISTENERS = new Set<(url: string) => void>();

const FLAT_PBR_MATERIALS = new Set<string>([
  'Plastic',
  'SmoothPlastic',
  'Neon',
  'Glass',
  'ForceField',
  'Air',
  'Water',
]);

export function onMaterialTextureLoaded(listener: (url: string) => void): () => void {
  TEXTURE_LISTENERS.add(listener);
  return () => {
    TEXTURE_LISTENERS.delete(listener);
  };
}

function buildTileFromImage(img: HTMLImageElement, ownerDoc?: Document | null): RealTextureTile | null {
  const doc = ownerDoc || img.ownerDocument || (typeof document !== 'undefined' ? document : null);
  if (!doc) return null;
  const size = 128;
  const off = doc.createElement('canvas');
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

const PROCEDURAL_TILE_CACHE = new Map<string, RealTextureTile>();

function buildProceduralTile(entry: RobloxMaterialEntry, size = 64): RealTextureTile {
  const key = `${entry.name}|${size}`;
  const cached = PROCEDURAL_TILE_CACHE.get(key);
  if (cached) return cached;
  const count = size * size;
  const rgba = new Uint8ClampedArray(count * 4);
  const height = new Float32Array(count);
  const seed = hashString(entry.name.toLowerCase());
  let sumR = 0;
  let sumG = 0;
  let sumB = 0;
  for (let y = 0; y < size; y++) {
    const v = y / size;
    for (let x = 0; x < size; x++) {
      const u = x / size;
      const [r, g, b, h] = sampleMaterialPixel(entry.name, u, v, seed, entry.color);
      const i = y * size + x;
      const p = i * 4;
      rgba[p] = r;
      rgba[p + 1] = g;
      rgba[p + 2] = b;
      rgba[p + 3] = 255;
      height[i] = h;
      sumR += r;
      sumG += g;
      sumB += b;
    }
  }
  const tile: RealTextureTile = {
    size,
    rgba,
    height,
    avgR: Math.max(0.08, sumR / (count * 255)),
    avgG: Math.max(0.08, sumG / (count * 255)),
    avgB: Math.max(0.08, sumB / (count * 255)),
  };
  if (PROCEDURAL_TILE_CACHE.size < 64) {
    PROCEDURAL_TILE_CACHE.set(key, tile);
  }
  return tile;
}

function isLoadableBrowserImageUrl(url: string): boolean {
  if (!url) return false;
  const trimmed = url.trim();
  if (!trimmed || /[\x00-\x1f\x7f\s]/.test(trimmed)) return false;
  if (trimmed.startsWith('//')) return false;
  return (
    trimmed.startsWith('/') ||
    /^https?:\/\//i.test(trimmed) ||
    /^data:image\/(?:png|jpe?g|webp|gif|bmp|avif);base64,/i.test(trimmed) ||
    /^blob:/i.test(trimmed)
  );
}

function loadRealTextureTile(url: string, ownerDoc?: Document | null): Promise<RealTextureTile | null> {
  if (!url || !isLoadableBrowserImageUrl(url) || FAILED_TEXTURE_URLS.has(url)) {
    return Promise.resolve(null);
  }
  const doc = ownerDoc || (typeof document !== 'undefined' ? document : null);
  const win = doc?.defaultView || (typeof window !== 'undefined' ? window : null);
  const ImageCtor = (win && typeof win.Image === 'function' ? win.Image : typeof Image !== 'undefined' ? Image : null);
  if (!doc || !ImageCtor) {
    return Promise.resolve(null);
  }
  const cached = REAL_TEXTURE_CACHE.get(url);
  if (cached) return Promise.resolve(cached);
  const pending = PENDING_TEXTURE_LOADS.get(url);
  if (pending) return pending;

  const p = new Promise<RealTextureTile | null>((resolve) => {
    const img = new ImageCtor();
    img.crossOrigin = 'anonymous';
    img.decoding = 'async';
    img.onload = () => {
      const tile = buildTileFromImage(img, doc);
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
      } else {
        FAILED_TEXTURE_URLS.add(url);
      }
      resolve(tile);
    };
    img.onerror = () => {
      PENDING_TEXTURE_LOADS.delete(url);
      FAILED_TEXTURE_URLS.add(url);
      resolve(null);
    };
    img.src = url;
  });
  PENDING_TEXTURE_LOADS.set(url, p);
  return p;
}

export async function preloadMaterialTextures(ownerDoc?: Document | null): Promise<void> {
  await Promise.all(REAL_MATERIAL_TEXTURE_URLS.map((u) => loadRealTextureTile(u, ownerDoc)));
}

export function clearMaterialTextureCache(): void {
  REAL_TEXTURE_CACHE.clear();
  PENDING_TEXTURE_LOADS.clear();
  FAILED_TEXTURE_URLS.clear();
  PROCEDURAL_TILE_CACHE.clear();
  SPHERE_URL_CACHE.clear();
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
      const flute = Math.sin(u * 24 * Math.PI * 2) * 0.5 + 0.5;
      const fiber = fbmPeriodic(u, v, 12, 3, seed);
      const speck = valueNoisePeriodic(u * 64, v * 64, 64, seed + 29);
      const t = flute * 0.28 + fiber * 0.54 + speck * 0.18;
      r = lerp(144, 198, t);
      g = lerp(112, 162, t);
      b = lerp(74, 114, t);
      h = 0.35 + flute * 0.25 + fiber * 0.25;
      break;
    }
    case 'carpet': {
      const tuftX = Math.sin(u * 40 * Math.PI * 2) * 0.5 + 0.5;
      const tuftY = Math.sin(v * 40 * Math.PI * 2) * 0.5 + 0.5;
      const pile = valueNoisePeriodic(u * 64, v * 64, 64, seed + 11);
      const heather = fbmPeriodic(u, v, 8, 3, seed);
      const t = tuftX * tuftY * 0.35 + pile * 0.4 + heather * 0.25;
      r = lerp(112, 166, t);
      g = lerp(96, 146, t);
      b = lerp(88, 134, t);
      h = 0.22 + pile * 0.55 + tuftX * tuftY * 0.2;
      break;
    }
    case 'ceramictiles': {
      const cols = 4;
      const rows = 4;
      const tx = (u * cols) % 1;
      const ty = (v * rows) % 1;
      const grout = tx < 0.055 || ty < 0.055;
      const cid = hash2Periodic(Math.floor(u * cols), Math.floor(v * rows), cols, seed);
      const glaze = fbmPeriodic(u, v, 8, 2, seed + 13);
      if (grout) {
        const gm = 148 + glaze * 18;
        r = gm;
        g = gm - 2;
        b = gm - 5;
        h = 0.14;
      } else {
        const shade = 0.92 + cid * 0.14;
        const base = (206 + glaze * 24) * shade;
        r = base;
        g = base - 2;
        b = base - 6;
        h = 0.78 + glaze * 0.08;
      }
      break;
    }
    case 'clayrooftiles': {
      const cols = 6;
      const rows = 4;
      const row = Math.floor(v * rows);
      const rx = (u * cols) % 1;
      const ry = (v * rows) % 1;
      const arch = Math.sin(rx * Math.PI);
      const overlap = ry < 0.09;
      const tid = hash2Periodic(Math.floor(u * cols), row, 12, seed);
      const n = fbmPeriodic(u, v, 10, 3, seed + 7);
      const tint = (0.82 + tid * 0.32) * (overlap ? 0.58 : 0.72 + arch * 0.38);
      r = (176 + n * 42) * tint;
      g = (84 + n * 28) * tint;
      b = (52 + n * 18) * tint;
      h = overlap ? 0.15 : 0.32 + arch * 0.62;
      break;
    }
    case 'roofshingles': {
      const rows = 6;
      const cols = 4;
      const row = Math.floor(v * rows);
      const off = (row & 1) * 0.5;
      const sx = (u * cols + off) % 1;
      const sy = (v * rows) % 1;
      const slit = sx < 0.04 && sy > 0.35;
      const lip = sy < 0.09;
      const sid = hash2Periodic(Math.floor(u * cols + off), row, 16, seed);
      const grit = valueNoisePeriodic(u * 64, v * 64, 64, seed + 37);
      const shade = (lip || slit ? 0.52 : 0.8 + sid * 0.3) * (0.88 + grit * 0.24);
      const base = 88 * shade;
      r = base + 2;
      g = base;
      b = base + 3;
      h = lip || slit ? 0.16 : 0.55 + grit * 0.28;
      break;
    }
    case 'leather': {
      const gx = u * 10;
      const gy = v * 10;
      const ix = Math.floor(gx);
      const iy = Math.floor(gy);
      let d1 = 9;
      let d2 = 9;
      for (let oy = -1; oy <= 1; oy++) {
        for (let ox = -1; ox <= 1; ox++) {
          const cx = ix + ox;
          const cy = iy + oy;
          const dx = cx + 0.18 + hash2Periodic(cx, cy, 10, seed + 3) * 0.64 - gx;
          const dy = cy + 0.18 + hash2Periodic(cx, cy, 10, seed + 19) * 0.64 - gy;
          const d = Math.hypot(dx, dy);
          if (d < d1) {
            d2 = d1;
            d1 = d;
          } else if (d < d2) {
            d2 = d;
          }
        }
      }
      const crease = clamp01((d2 - d1) * 5.5);
      const macro = fbmPeriodic(u, v, 6, 3, seed);
      const t = crease * 0.45 + macro * 0.55;
      r = lerp(82, 138, t);
      g = lerp(48, 86, t);
      b = lerp(30, 56, t);
      h = 0.28 + crease * 0.58 + macro * 0.14;
      break;
    }
    case 'plaster': {
      const trowel = fbmPeriodic(u, v, 6, 4, seed);
      const swirl = Math.sin((u * 4 + trowel * 2.4) * Math.PI * 2) * 0.5 + 0.5;
      const chalk = valueNoisePeriodic(u * 48, v * 48, 48, seed + 23);
      const base = 204 + trowel * 26 + swirl * 10 + (chalk - 0.5) * 12;
      r = base;
      g = base - 3;
      b = base - 9;
      h = 0.42 + trowel * 0.34 + swirl * 0.12;
      break;
    }
    case 'rubber': {
      const stipple = valueNoisePeriodic(u * 64, v * 64, 64, seed + 5);
      const micro = fbmPeriodic(u, v, 12, 2, seed + 41);
      const base = 40 + micro * 16 + stipple * 12;
      r = base;
      g = base + 2;
      b = base + 5;
      h = 0.44 + stipple * 0.22;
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
  customColorMapUrl?: string,
  ownerDoc?: Document | null,
): { tile: RealTextureTile; tint: [number, number, number]; hasRealTexture: boolean } {
  const customUrl = customColorMapUrl && isLoadableBrowserImageUrl(customColorMapUrl) ? customColorMapUrl.trim() : '';
  if (customUrl) {
    const customTile = REAL_TEXTURE_CACHE.get(customUrl);
    if (customTile) {
      if (!overrideColor) {
        return { tile: customTile, tint: [1, 1, 1], hasRealTexture: true };
      }
      return {
        tile: customTile,
        tint: [
          Math.min(2.2, Math.max(0.12, overrideColor[0] / customTile.avgR)),
          Math.min(2.2, Math.max(0.12, overrideColor[1] / customTile.avgG)),
          Math.min(2.2, Math.max(0.12, overrideColor[2] / customTile.avgB)),
        ],
        hasRealTexture: true,
      };
    }
    if (!FAILED_TEXTURE_URLS.has(customUrl)) {
      void loadRealTextureTile(customUrl, ownerDoc).then((loaded) => {
        if (loaded && onReady) onReady();
      });
    }
  }

  if (FLAT_PBR_MATERIALS.has(entry.name)) {
    return {
      tile: buildUniformTile(overrideColor || entry.color),
      tint: [1, 1, 1],
      hasRealTexture: false,
    };
  }

  const texUrl = DIRECT_TEXTURE_MATERIALS.has(entry.name) ? getMaterialTextureUrl(entry.name) : '';
  if (texUrl) {
    const realTile = REAL_TEXTURE_CACHE.get(texUrl);
    if (realTile) {
      if (!overrideColor) {
        return { tile: realTile, tint: [1, 1, 1], hasRealTexture: true };
      }
      return {
        tile: realTile,
        tint: [
          Math.min(2.2, Math.max(0.12, overrideColor[0] / realTile.avgR)),
          Math.min(2.2, Math.max(0.12, overrideColor[1] / realTile.avgG)),
          Math.min(2.2, Math.max(0.12, overrideColor[2] / realTile.avgB)),
        ],
        hasRealTexture: true,
      };
    }
    if (!FAILED_TEXTURE_URLS.has(texUrl)) {
      void loadRealTextureTile(texUrl, ownerDoc).then((loaded) => {
        if (loaded && onReady) onReady();
      });
    }
  }

  const procTile = buildProceduralTile(entry);
  if (!overrideColor) {
    return { tile: procTile, tint: [1, 1, 1], hasRealTexture: true };
  }
  return {
    tile: procTile,
    tint: [
      Math.min(2.2, Math.max(0.12, overrideColor[0] / procTile.avgR)),
      Math.min(2.2, Math.max(0.12, overrideColor[1] / procTile.avgG)),
      Math.min(2.2, Math.max(0.12, overrideColor[2] / procTile.avgB)),
    ],
    hasRealTexture: true,
  };
}

function sampleTileBilinear(
  tile: RealTextureTile,
  u: number,
  v: number,
): [number, number, number, number, number, number, number] {
  const s = tile.size;
  if (s <= 1) {
    return [tile.rgba[0] / 255, tile.rgba[1] / 255, tile.rgba[2] / 255, tile.height[0], 0, 0, tile.rgba[3] / 255];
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
  const a = tile.rgba[i00 * 4 + 3] * w00 + tile.rgba[i10 * 4 + 3] * w10 + tile.rgba[i01 * 4 + 3] * w01 + tile.rgba[i11 * 4 + 3] * w11;

  const xm = (x0 - 1 + s) % s;
  const ym = (y0 - 1 + s) % s;
  const dHx = tile.height[y0 * s + x1] - tile.height[y0 * s + xm];
  const dHy = tile.height[y1 * s + x0] - tile.height[ym * s + x0];
  const h = tile.height[i00] * w00 + tile.height[i10] * w10 + tile.height[i01] * w01 + tile.height[i11] * w11;

  return [r / 255, g / 255, b / 255, h, dHx, dHy, a / 255];
}

function normalize3(x: number, y: number, z: number): [number, number, number] {
  const len = Math.hypot(x, y, z) || 1;
  return [x / len, y / len, z / len];
}

interface PbrMapTiles {
  normalTile: RealTextureTile | null;
  roughnessTile: RealTextureTile | null;
  metalnessTile: RealTextureTile | null;
  emissiveMaskTile: RealTextureTile | null;
  emissiveStrength?: number;
  emissiveTint?: [number, number, number];
  alphaMode?: MaterialAlphaModeName;
  overrideColor?: [number, number, number];
}

function resolveOptionalPbrTile(
  url: string | undefined,
  onReady?: () => void,
  ownerDoc?: Document | null,
): RealTextureTile | null {
  if (!url || !isLoadableBrowserImageUrl(url)) return null;
  const trimmed = url.trim();
  const cached = REAL_TEXTURE_CACHE.get(trimmed);
  if (cached) return cached;
  if (!FAILED_TEXTURE_URLS.has(trimmed)) {
    void loadRealTextureTile(trimmed, ownerDoc).then((loaded) => {
      if (loaded && onReady) onReady();
    });
  }
  return null;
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
  pbrMaps?: PbrMapTiles,
): [number, number, number, number] {
  const su = u * scale;
  const sv = v * scale;
  const [rawR, rawG, rawB, h, dHx, dHy, rawA] = sampleTileBilinear(tile, su, sv);
  let ar = clamp01(rawR * tint[0]);
  let ag = clamp01(rawG * tint[1]);
  let ab = clamp01(rawB * tint[2]);
  if (pbrMaps?.alphaMode === 'TintMask' && pbrMaps.overrideColor) {
    const mask = clamp01(rawA < 0.99 ? rawA : h);
    ar = lerp(rawR, rawR * pbrMaps.overrideColor[0], mask);
    ag = lerp(rawG, rawG * pbrMaps.overrideColor[1], mask);
    ab = lerp(rawB, rawB * pbrMaps.overrideColor[2], mask);
  } else if (pbrMaps?.alphaMode === 'Overlay' && pbrMaps.overrideColor && rawA < 0.99) {
    ar = lerp(pbrMaps.overrideColor[0], rawR, rawA);
    ag = lerp(pbrMaps.overrideColor[1], rawG, rawA);
    ab = lerp(pbrMaps.overrideColor[2], rawB, rawA);
  }

  // Perturb normal from tangent-space NormalMap (when provided) or height map derivatives
  let pnx = nx - dHx * bumpStrength;
  let pny = ny - dHy * bumpStrength;
  let pnz = nz;
  if (pbrMaps?.normalTile) {
    const [nr, ng, nb] = sampleTileBilinear(pbrMaps.normalTile, su, sv);
    const tx = nr * 2 - 1;
    const ty = ng * 2 - 1;
    const tz = Math.max(0.05, nb * 2 - 1);
    pnx = nx + tx * 0.65;
    pny = ny + ty * 0.65;
    pnz = nz * tz;
  }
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

  const rough = pbrMaps?.roughnessTile
    ? clamp01(sampleTileBilinear(pbrMaps.roughnessTile, su, sv)[0])
    : clamp01(entry.roughness);
  const metal = pbrMaps?.metalnessTile
    ? clamp01(sampleTileBilinear(pbrMaps.metalnessTile, su, sv)[0])
    : clamp01(entry.metalness);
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
  let emR = ar * emissive;
  let emG = ag * emissive;
  let emB = ab * emissive;
  if (pbrMaps?.emissiveMaskTile) {
    const [mr, mg, mb] = sampleTileBilinear(pbrMaps.emissiveMaskTile, su, sv);
    const str = clamp01((pbrMaps.emissiveStrength ?? 1) * 0.25);
    const et = pbrMaps.emissiveTint || [1, 1, 1];
    emR += mr * et[0] * str;
    emG += mg * et[1] * str;
    emB += mb * et[2] * str;
  } else if (pbrMaps?.emissiveTint && pbrMaps.emissiveStrength && pbrMaps.emissiveStrength > 0) {
    const str = clamp01(pbrMaps.emissiveStrength * 0.05);
    emR += ar * pbrMaps.emissiveTint[0] * str;
    emG += ag * pbrMaps.emissiveTint[1] * str;
    emB += ab * pbrMaps.emissiveTint[2] * str;
  }
  let r = ar * (ambient + diffuse) + specR * specPower * specIntensity + specR * fresnel * 0.42 + emR;
  let g = ag * (ambient + diffuse) + specG * specPower * specIntensity + specG * fresnel * 0.45 + emG;
  let b = ab * (ambient + diffuse) + specB * specPower * specIntensity + specB * fresnel * 0.52 + emB;

  // Soft environment reflection band on glossy/metallic surfaces
  if (metal > 0.4 || rough < 0.25) {
    const sky = clamp01(0.5 - pny * 0.6 + pnx * 0.25);
    const reflAmt = (metal * 0.48 + (1 - rough) * 0.28) * (0.35 + fresnel);
    r = lerp(r, r * 0.4 + lerp(0.28, 0.92, sky) * specR, reflAmt);
    g = lerp(g, g * 0.4 + lerp(0.32, 0.96, sky) * specG, reflAmt);
    b = lerp(b, b * 0.4 + lerp(0.4, 1.0, sky) * specB, reflAmt);
  }

  let alpha = 1;
  if (pbrMaps?.alphaMode === 'Transparency') {
    alpha = clamp01(rawA);
  }
  if (entry.transparent && entry.transparent > 0) {
    alpha *= clamp01(1 - entry.transparent * (1 - fresnel * 1.15 - specPower * 0.9));
  }

  return [clampByte(r * 255), clampByte(g * 255), clampByte(b * 255), clampByte(alpha * 255)];
}

function sanitizeRgb(color?: [number, number, number]): [number, number, number] | undefined {
  if (!color || color.length !== 3) return undefined;
  return [
    clamp01(Number.isFinite(color[0]) ? color[0] : 0.5),
    clamp01(Number.isFinite(color[1]) ? color[1] : 0.5),
    clamp01(Number.isFinite(color[2]) ? color[2] : 0.5),
  ];
}

export function renderMaterialPreviewToCanvas(
  canvas: HTMLCanvasElement,
  entry: RobloxMaterialEntry,
  opts: MaterialPreviewOptions = {},
): void {
  const rawSize = typeof opts.size === 'number' && Number.isFinite(opts.size) ? opts.size : canvas.width || 96;
  const size = Math.max(40, Math.min(256, Math.round(rawSize)));
  if (canvas.width !== size) canvas.width = size;
  if (canvas.height !== size) canvas.height = size;
  const ctx = canvas.getContext('2d');
  if (!ctx) return;

  const shape: MaterialPreviewShape = opts.shape || 'sphere';
  const yaw = typeof opts.yaw === 'number' && Number.isFinite(opts.yaw) ? opts.yaw : 0.35;
  const pitch = typeof opts.pitch === 'number' && Number.isFinite(opts.pitch) ? opts.pitch : 0.22;
  const safeOverrideColor = sanitizeRgb(opts.overrideColor);
  const baseTileScale =
    typeof opts.tileScale === 'number' && Number.isFinite(opts.tileScale) && opts.tileScale > 0
      ? Math.max(0.25, Math.min(16, opts.tileScale))
      : typeof opts.studsPerTile === 'number' && Number.isFinite(opts.studsPerTile) && opts.studsPerTile > 0
        ? Math.max(0.4, Math.min(8, 16.5 / opts.studsPerTile))
        : 1.65;
  const organicPattern = opts.materialPattern === 'Organic';
  const effectiveEntry: RobloxMaterialEntry =
    opts.emissiveStrength !== undefined || opts.alphaMode !== undefined
      ? {
          ...entry,
          emissive:
            opts.emissiveStrength !== undefined && Number.isFinite(opts.emissiveStrength)
              ? Math.max(0, Math.min(2, (entry.emissive ?? 0) + opts.emissiveStrength * 0.05))
              : entry.emissive,
          transparent:
            opts.alphaMode === 'Opaque'
              ? 0
              : opts.alphaMode === 'Transparency'
                ? Math.max(entry.transparent ?? 0, 0.35)
                : entry.transparent,
        }
      : entry;
  const ownerDoc = opts.ownerDocument || canvas.ownerDocument;
  const rerender = () => {
    if (canvas.isConnected !== false) {
      renderMaterialPreviewToCanvas(canvas, entry, opts);
    }
  };
  const { tile, tint, hasRealTexture } = resolvePreviewTile(
    effectiveEntry,
    safeOverrideColor,
    rerender,
    opts.colorMapUrl,
    ownerDoc,
  );
  const pbrMaps: PbrMapTiles | undefined =
    opts.normalMapUrl ||
    opts.roughnessMapUrl ||
    opts.metalnessMapUrl ||
    opts.emissiveMaskUrl ||
    opts.emissiveTint ||
    opts.alphaMode === 'TintMask'
      ? {
          normalTile: resolveOptionalPbrTile(opts.normalMapUrl, rerender, ownerDoc),
          roughnessTile: resolveOptionalPbrTile(opts.roughnessMapUrl, rerender, ownerDoc),
          metalnessTile: resolveOptionalPbrTile(opts.metalnessMapUrl, rerender, ownerDoc),
          emissiveMaskTile: resolveOptionalPbrTile(opts.emissiveMaskUrl, rerender, ownerDoc),
          emissiveStrength: opts.emissiveStrength,
          emissiveTint: sanitizeRgb(opts.emissiveTint),
          alphaMode: opts.alphaMode,
          overrideColor: safeOverrideColor,
        }
      : undefined;
  const bumpStrength = !hasRealTexture
    ? 0
    : entry.roughness < 0.2
      ? 0.35
      : entry.name === 'DiamondPlate'
        ? 2.4
        : 1.35;
  const patternSeed = hashString(entry.name);
  const mapUv = (u: number, v: number): [number, number] => {
    if (!organicPattern) return [u, v];
    const cu = Math.floor(u * baseTileScale);
    const cv = Math.floor(v * baseTileScale);
    const rotIdx = Math.floor(hash2Periodic(cu, cv, 16, patternSeed) * 4) & 3;
    const ox = hash2Periodic(cu, cv, 16, patternSeed + 17) * 0.5;
    const oy = hash2Periodic(cu, cv, 16, patternSeed + 31) * 0.5;
    const lu = u + ox;
    const lv = v + oy;
    if (rotIdx === 1) return [lv, -lu];
    if (rotIdx === 2) return [-lu, -lv];
    if (rotIdx === 3) return [-lv, lu];
    return [lu, lv];
  };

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
        const [mu, mv] = mapUv(u, v);
        const [r, g, b, a] = shadeSurface(effectiveEntry, tile, tint, mu, mv, nx, ny, nz, bumpStrength, baseTileScale, pbrMaps);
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
        const [mu, mv] = mapUv(u, v);
        const [r, g, b, a] = shadeSurface(effectiveEntry, tile, tint, mu, mv, nx, ny, nz, bumpStrength, baseTileScale * 0.9, pbrMaps);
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
        const [mu, mv] = mapUv(u, v);
        const [r, g, b, a] = shadeSurface(effectiveEntry, tile, tint, mu, mv, nx, ny, nz, bumpStrength, baseTileScale * 0.85, pbrMaps);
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
  const doc = opts.ownerDocument || (typeof document !== 'undefined' ? document : null);
  if (!doc) return getMaterialTextureUrl(entry.name);
  const rawSize = typeof opts.size === 'number' && Number.isFinite(opts.size) ? opts.size : 96;
  const size = Math.max(40, Math.min(256, Math.round(rawSize)));
  const shape = opts.shape || 'sphere';
  const yaw = typeof opts.yaw === 'number' && Number.isFinite(opts.yaw) ? opts.yaw : 0.35;
  const pitch = typeof opts.pitch === 'number' && Number.isFinite(opts.pitch) ? opts.pitch : 0.22;
  const tileScale =
    typeof opts.tileScale === 'number' && Number.isFinite(opts.tileScale) && opts.tileScale > 0
      ? Math.max(0.25, Math.min(16, opts.tileScale))
      : typeof opts.studsPerTile === 'number' && Number.isFinite(opts.studsPerTile) && opts.studsPerTile > 0
        ? Math.max(0.4, Math.min(8, 16.5 / opts.studsPerTile))
        : 1.65;
  const pattern = opts.materialPattern || 'Regular';
  const col = sanitizeRgb(opts.overrideColor) || entry.color;
  const customUrl = opts.colorMapUrl && isLoadableBrowserImageUrl(opts.colorMapUrl) ? opts.colorMapUrl.trim() : '';
  const texUrl = customUrl || (DIRECT_TEXTURE_MATERIALS.has(entry.name) ? getMaterialTextureUrl(entry.name) : '');
  const realLoaded = texUrl ? REAL_TEXTURE_CACHE.has(texUrl) : true;
  if (texUrl && !realLoaded && !FAILED_TEXTURE_URLS.has(texUrl)) {
    void loadRealTextureTile(texUrl, doc);
    if (!customUrl && shape === 'sphere' && !opts.overrideColor && DIRECT_TEXTURE_MATERIALS.has(entry.name)) {
      return texUrl;
    }
  }
  const emKey = opts.emissiveStrength !== undefined ? opts.emissiveStrength.toFixed(2) : '';
  const etKey = opts.emissiveTint
    ? `${opts.emissiveTint[0].toFixed(2)},${opts.emissiveTint[1].toFixed(2)},${opts.emissiveTint[2].toFixed(2)}`
    : '';
  const amKey = opts.alphaMode || '';
  const pbrKey = [opts.normalMapUrl, opts.roughnessMapUrl, opts.metalnessMapUrl, opts.emissiveMaskUrl]
    .map((u) => {
      const t = u && isLoadableBrowserImageUrl(u) ? u.trim() : '';
      return t ? `${t}:${REAL_TEXTURE_CACHE.has(t) ? 1 : 0}` : '';
    })
    .join(',');
  const cacheKey = `${entry.name}|${texUrl}|${realLoaded ? 1 : 0}|${size}|${shape}|${pattern}|${emKey}|${etKey}|${amKey}|${pbrKey}|${yaw.toFixed(2)}|${pitch.toFixed(2)}|${tileScale.toFixed(2)}|${col[0].toFixed(2)},${col[1].toFixed(2)},${col[2].toFixed(2)}`;
  const cached = SPHERE_URL_CACHE.get(cacheKey);
  if (cached) return cached;

  const canvas = doc.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  renderMaterialPreviewToCanvas(canvas, entry, opts);
  const url = canvas.toDataURL('image/png');
  if (realLoaded) {
    if (SPHERE_URL_CACHE.size >= 256) {
      const oldest = SPHERE_URL_CACHE.keys().next().value;
      if (oldest !== undefined) SPHERE_URL_CACHE.delete(oldest);
    }
    SPHERE_URL_CACHE.set(cacheKey, url);
  }
  return url;
}

export function previewOptionsFromVariant(
  variant: MaterialVariantRecord,
  baseOpts: MaterialPreviewOptions = {},
): MaterialPreviewOptions {
  return {
    ...baseOpts,
    studsPerTile: variant.studsPerTile,
    materialPattern: variant.materialPattern,
    colorMapUrl: variant.colorMap || baseOpts.colorMapUrl,
    metalnessMapUrl: variant.metalnessMap || baseOpts.metalnessMapUrl,
    normalMapUrl: variant.normalMap || baseOpts.normalMapUrl,
    roughnessMapUrl: variant.roughnessMap || baseOpts.roughnessMapUrl,
    emissiveMaskUrl: variant.emissiveMaskContent || baseOpts.emissiveMaskUrl,
    emissiveStrength: variant.emissiveStrength ?? baseOpts.emissiveStrength,
    emissiveTint: variant.emissiveTint ?? baseOpts.emissiveTint,
    alphaMode: variant.alphaMode ?? baseOpts.alphaMode,
    overrideColor: variant.customColor ?? baseOpts.overrideColor,
  };
}

export function generateProceduralMaterialTexture(
  prompt: string,
  seed: number,
  ownerDocument?: Document | null,
): GeneratedMaterialTexture {
  const size = 256;
  const lower = (prompt || '').toLowerCase();
  const resolved = resolveBaseMaterial(lower);
  const fullSeed = (hashString(lower) ^ Math.imul(Math.floor(seed) | 0, 2654435761)) >>> 0;
  const baseEntry = ROBLOX_MATERIALS.find((m) => m.name === resolved.baseMaterial);
  const baseColor: [number, number, number] = baseEntry ? baseEntry.color : [0.5, 0.5, 0.5];

  const doc = ownerDocument || (typeof document !== 'undefined' ? document : null);
  if (!doc) {
    return {
      dataUrl: '',
      avgColor: [...baseColor] as [number, number, number],
      baseMaterial: resolved.baseMaterial,
    };
  }

  const canvas = doc.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  if (!ctx) {
    return {
      dataUrl: '',
      avgColor: [...baseColor] as [number, number, number],
      baseMaterial: resolved.baseMaterial,
    };
  }

  const imageData = ctx.createImageData(size, size);
  const data = imageData.data;

  let sumR = 0;
  let sumG = 0;
  let sumB = 0;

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

export function generateProceduralPbrMaps(
  prompt: string,
  seed: number,
  ownerDocument?: Document | null,
): GeneratedMaterialPbrMaps {
  const size = 256;
  const lower = (prompt || '').toLowerCase();
  const resolved = resolveBaseMaterial(lower);
  const fullSeed = (hashString(lower) ^ Math.imul(Math.floor(seed) | 0, 2654435761)) >>> 0;
  const baseEntry = ROBLOX_MATERIALS.find((m) => m.name === resolved.baseMaterial);
  const baseColor: [number, number, number] = baseEntry ? baseEntry.color : [0.5, 0.5, 0.5];
  const baseRough = baseEntry ? baseEntry.roughness : 0.5;
  const baseMetal = baseEntry ? baseEntry.metalness : 0.0;

  const doc = ownerDocument || (typeof document !== 'undefined' ? document : null);
  if (!doc) {
    return {
      colorMapDataUrl: '',
      normalMapDataUrl: '',
      roughnessMapDataUrl: '',
      metalnessMapDataUrl: '',
      avgColor: [...baseColor] as [number, number, number],
      baseMaterial: resolved.baseMaterial,
    };
  }

  const mkCanvas = () => {
    const c = doc.createElement('canvas');
    c.width = size;
    c.height = size;
    return c;
  };
  const colorCanvas = mkCanvas();
  const normalCanvas = mkCanvas();
  const roughCanvas = mkCanvas();
  const metalCanvas = mkCanvas();
  const cCtx = colorCanvas.getContext('2d');
  const nCtx = normalCanvas.getContext('2d');
  const rCtx = roughCanvas.getContext('2d');
  const mCtx = metalCanvas.getContext('2d');
  if (!cCtx || !nCtx || !rCtx || !mCtx) {
    return {
      colorMapDataUrl: '',
      normalMapDataUrl: '',
      roughnessMapDataUrl: '',
      metalnessMapDataUrl: '',
      avgColor: [...baseColor] as [number, number, number],
      baseMaterial: resolved.baseMaterial,
    };
  }

  const cImg = cCtx.createImageData(size, size);
  const nImg = nCtx.createImageData(size, size);
  const rImg = rCtx.createImageData(size, size);
  const mImg = mCtx.createImageData(size, size);
  const heights = new Float32Array(size * size);

  let sumR = 0;
  let sumG = 0;
  let sumB = 0;

  for (let y = 0; y < size; y++) {
    const v = y / size;
    for (let x = 0; x < size; x++) {
      const u = x / size;
      const [cr, cg, cb, h] = sampleMaterialPixel(resolved.baseMaterial, u, v, fullSeed, baseColor);
      const i = y * size + x;
      const idx = i * 4;
      cImg.data[idx] = cr;
      cImg.data[idx + 1] = cg;
      cImg.data[idx + 2] = cb;
      cImg.data[idx + 3] = 255;
      heights[i] = h;
      sumR += cr;
      sumG += cg;
      sumB += cb;

      const roughVal = clampByte(clamp01(baseRough + (0.5 - h) * 0.28) * 255);
      rImg.data[idx] = roughVal;
      rImg.data[idx + 1] = roughVal;
      rImg.data[idx + 2] = roughVal;
      rImg.data[idx + 3] = 255;

      const metalVal = clampByte(clamp01(baseMetal > 0.1 ? baseMetal * (0.7 + h * 0.35) : 0) * 255);
      mImg.data[idx] = metalVal;
      mImg.data[idx + 1] = metalVal;
      mImg.data[idx + 2] = metalVal;
      mImg.data[idx + 3] = 255;
    }
  }

  // Derive tangent-space NormalMap from periodic height field finite differences
  const strength = 2.4;
  for (let y = 0; y < size; y++) {
    const ym = (y - 1 + size) % size;
    const yp = (y + 1) % size;
    for (let x = 0; x < size; x++) {
      const xm = (x - 1 + size) % size;
      const xp = (x + 1) % size;
      const dX = (heights[y * size + xp] - heights[y * size + xm]) * strength;
      const dY = (heights[yp * size + x] - heights[ym * size + x]) * strength;
      const [nx, ny, nz] = normalize3(-dX, -dY, 1);
      const idx = (y * size + x) * 4;
      nImg.data[idx] = clampByte((nx * 0.5 + 0.5) * 255);
      nImg.data[idx + 1] = clampByte((ny * 0.5 + 0.5) * 255);
      nImg.data[idx + 2] = clampByte((nz * 0.5 + 0.5) * 255);
      nImg.data[idx + 3] = 255;
    }
  }

  cCtx.putImageData(cImg, 0, 0);
  nCtx.putImageData(nImg, 0, 0);
  rCtx.putImageData(rImg, 0, 0);
  mCtx.putImageData(mImg, 0, 0);
  const pixelCount = size * size;
  return {
    colorMapDataUrl: colorCanvas.toDataURL('image/png'),
    normalMapDataUrl: normalCanvas.toDataURL('image/png'),
    roughnessMapDataUrl: roughCanvas.toDataURL('image/png'),
    metalnessMapDataUrl: metalCanvas.toDataURL('image/png'),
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
  onToggleFavorite?: () => void;
  onShowInExplorer?: () => void;
  onCopyName: () => void;
  onRename?: () => void;
  onDelete?: () => void;
}

export interface MaterialContextMenuOptions {
  name: string;
  baseMaterial?: string;
  isVariant: boolean;
  isOverridden: boolean;
  isFavorite?: boolean;
  dark?: boolean;
  callbacks: MaterialContextMenuCallbacks;
}

export function buildMaterialContextMenuItems(
  opts: MaterialContextMenuOptions,
): MaterialContextMenuItem[] {
  const dark = Boolean(opts.dark);
  const fillIcon = dark ? '/studio-icons/material/Fill.png' : '/studio-icons/material/Fill-lighttheme.png';
  const targetBase = opts.baseMaterial || (!opts.isVariant ? opts.name : '');
  const canOverride = targetBase ? isOverridableBaseMaterial(targetBase) : true;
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
      disabled: !canOverride && !opts.isOverridden,
      action: opts.callbacks.onToggleOverride,
    },
    ...(opts.callbacks.onToggleFavorite
      ? [
          {
            id: 'favorite',
            label: opts.isFavorite ? 'Remove from Favorites' : 'Add to Favorites',
            icon: opts.isFavorite
              ? '/studio-icons/material/Favorite-Filled.png'
              : '/studio-icons/material/Favorite.png',
            action: opts.callbacks.onToggleFavorite,
          },
        ]
      : []),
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

const ACTIVE_MATERIAL_CTX_MENUS = new WeakMap<Document, (restoreFocus?: boolean) => void>();

export function openMaterialContextMenu(
  ev: MouseEvent,
  opts: MaterialContextMenuOptions,
): () => void {
  ev.preventDefault();
  ev.stopPropagation();
  const targetNode = (ev.target || ev.currentTarget) as Node | null;
  const doc =
    targetNode?.ownerDocument ||
    (typeof document !== 'undefined' ? document : null);
  if (!doc || !doc.body) return () => {};
  const win = doc.defaultView || (typeof window !== 'undefined' ? window : null);

  const prevClose = ACTIVE_MATERIAL_CTX_MENUS.get(doc);
  if (prevClose) {
    prevClose(true);
  }
  const existing = doc.querySelector<HTMLElement>('.st-ctx-menu[data-mm-ctx="1"]');
  if (existing) existing.remove();

  const items = buildMaterialContextMenuItems(opts);
  const menu = doc.createElement('div');
  menu.className = 'st-ctx-menu';
  menu.setAttribute('role', 'menu');
  menu.setAttribute('aria-label', `${opts.name} actions`);
  menu.dataset.mmCtx = '1';

  let closed = false;
  const buttons: HTMLButtonElement[] = [];
  const rawActive = doc.activeElement as HTMLElement | null;
  const fallbackTarget = (ev.currentTarget || ev.target) as HTMLElement | null;
  const prevFocus =
    rawActive && rawActive.isConnected
      ? rawActive
      : fallbackTarget && fallbackTarget.isConnected
        ? fallbackTarget
        : null;

  const close = (restoreFocus = false) => {
    if (closed) return;
    closed = true;
    if (ACTIVE_MATERIAL_CTX_MENUS.get(doc) === close) {
      ACTIVE_MATERIAL_CTX_MENUS.delete(doc);
    }
    if (win) {
      win.removeEventListener('pointerdown', onOutside, true);
      win.removeEventListener('keydown', onKeyDown, true);
      win.removeEventListener('resize', onDismiss);
      win.removeEventListener('blur', onDismiss);
    }
    doc.removeEventListener('scroll', onScroll, true);
    menu.remove();
    if (restoreFocus && prevFocus && prevFocus.isConnected && typeof prevFocus.focus === 'function') {
      try {
        prevFocus.focus({ preventScroll: true });
      } catch {
        // ignore focus errors
      }
    }
  };

  const onDismiss = () => close(false);
  const onOutside = (pe: PointerEvent) => {
    if (!menu.contains(pe.target as Node)) close(false);
  };
  const onScroll = (se: Event) => {
    if (!menu.contains(se.target as Node)) close(false);
  };
  const onKeyDown = (ke: KeyboardEvent) => {
    if (ke.isComposing || ke.keyCode === 229) return;
    if (ke.key === 'Escape') {
      ke.preventDefault();
      close(true);
      return;
    }
    const enabled = buttons.filter((b) => !b.disabled);
    if (enabled.length === 0) return;
    const activeIdx = enabled.indexOf(doc.activeElement as HTMLButtonElement);
    if (ke.key === 'ArrowDown') {
      ke.preventDefault();
      enabled[(activeIdx + 1 + enabled.length) % enabled.length].focus();
    } else if (ke.key === 'ArrowUp') {
      ke.preventDefault();
      enabled[(activeIdx - 1 + enabled.length) % enabled.length].focus();
    } else if (ke.key === 'Home') {
      ke.preventDefault();
      enabled[0].focus();
    } else if (ke.key === 'End') {
      ke.preventDefault();
      enabled[enabled.length - 1].focus();
    }
  };

  for (const item of items) {
    if (item.separator) {
      const sep = doc.createElement('div');
      sep.className = 'st-ctx-sep';
      sep.setAttribute('role', 'separator');
      menu.appendChild(sep);
      continue;
    }
    const btn = doc.createElement('button');
    btn.type = 'button';
    btn.className = 'st-ctx-item';
    btn.setAttribute('role', 'menuitem');
    if (item.disabled) {
      btn.disabled = true;
      btn.setAttribute('aria-disabled', 'true');
    }
    const ico = doc.createElement('span');
    ico.className = 'st-ctx-icon';
    if (item.icon) {
      const img = doc.createElement('img');
      img.src = item.icon;
      img.alt = '';
      img.width = 16;
      img.height = 16;
      img.draggable = false;
      ico.appendChild(img);
    }
    const label = doc.createElement('span');
    label.className = 'st-ctx-label';
    label.textContent = item.label;
    btn.appendChild(ico);
    btn.appendChild(label);
    if (item.shortcut) {
      const sc = doc.createElement('span');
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
    buttons.push(btn);
    menu.appendChild(btn);
  }

  menu.addEventListener('contextmenu', (ce) => {
    ce.preventDefault();
    ce.stopPropagation();
  });

  doc.body.appendChild(menu);
  const rect = menu.getBoundingClientRect();
  const viewW = win ? win.innerWidth : doc.documentElement?.clientWidth || 1024;
  const viewH = win ? win.innerHeight : doc.documentElement?.clientHeight || 768;
  const maxX = Math.max(4, viewW - rect.width - 4);
  const maxY = Math.max(4, viewH - rect.height - 4);
  const rawX = Number.isFinite(ev.clientX) ? ev.clientX : 4;
  const rawY = Number.isFinite(ev.clientY) ? ev.clientY : 4;
  menu.style.left = `${Math.min(Math.max(4, rawX), maxX)}px`;
  menu.style.top = `${Math.min(Math.max(4, rawY), maxY)}px`;

  ACTIVE_MATERIAL_CTX_MENUS.set(doc, close);
  if (win) {
    win.addEventListener('pointerdown', onOutside, true);
    win.addEventListener('keydown', onKeyDown, true);
    win.addEventListener('resize', onDismiss);
    win.addEventListener('blur', onDismiss);
  }
  doc.addEventListener('scroll', onScroll, true);
  const firstEnabled = buttons.find((b) => !b.disabled);
  if (firstEnabled && typeof firstEnabled.focus === 'function') {
    try {
      firstEnabled.focus({ preventScroll: true });
    } catch {
      // ignore focus errors
    }
  }
  return () => close(false);
}

// ============================================================================
// Studio 0.751 MaterialService & MaterialVariant Parity Helpers
// ============================================================================

export const NON_OVERRIDABLE_MATERIALS: ReadonlySet<string> = new Set<string>([
  'Neon',
  'Glass',
  'ForceField',
  'Air',
  'Water',
]);

export function isOverridableBaseMaterial(name: string): boolean {
  const entry = findMaterialEntry(name);
  if (!entry || entry.browsable === false) return false;
  return !NON_OVERRIDABLE_MATERIALS.has(entry.name);
}

export function findMaterialEntry(nameOrEnum: string | number): RobloxMaterialEntry | null {
  if (typeof nameOrEnum === 'number') {
    return ALL_ENUM_MATERIALS.find((m) => m.enumValue === nameOrEnum) || null;
  }
  const raw = (nameOrEnum || '').trim();
  if (!raw) return null;
  if (/^\d+$/.test(raw)) {
    const num = Number(raw);
    const byNum = ALL_ENUM_MATERIALS.find((m) => m.enumValue === num);
    if (byNum) return byNum;
  }
  const exact = ALL_ENUM_MATERIALS.find((m) => m.name === raw);
  if (exact) return exact;
  const lower = raw.toLowerCase();
  return ALL_ENUM_MATERIALS.find((m) => m.name.toLowerCase() === lower) || null;
}

export function validateMaterialAssetUri(uri: string): boolean {
  const s = (uri || '').trim();
  if (!s) return true;
  if (/[\x00-\x1f\x7f]/.test(s)) return false;
  if (/^rbxassetid:\/\/\d+$/.test(s)) return true;
  if (/^rbxasset:\/\/[^\s]+$/.test(s)) return true;
  if (/^https?:\/\/[^\s]+$/i.test(s)) return true;
  if (/^\/(?!\/)[^\s]*$/.test(s)) return true;
  if (/^data:image\/(?:png|jpe?g|webp|gif|bmp|avif);base64,[a-z0-9+/=]+$/i.test(s)) return true;
  if (/^blob:[^\s]+$/i.test(s)) return true;
  return false;
}

function clampFinite(val: unknown, min: number, max: number, fallback: number): number {
  const n = typeof val === 'number' ? val : Number(val);
  if (!Number.isFinite(n)) return fallback;
  return Math.max(min, Math.min(max, n));
}

export function getMaterialCategoryCounts(
  variants: readonly MaterialVariantRecord[] = [],
  overrides?: ReadonlyMap<string, string> | Record<string, string>,
  favorites?: ReadonlySet<string>,
  recents?: readonly string[],
): Record<string, number> {
  const counts: Record<string, number> = {
    All: ROBLOX_MATERIALS.length + variants.length,
    Materials: ROBLOX_MATERIALS.length,
    'Custom Variants': variants.length,
    Overrides: 0,
    Favorites: 0,
    Recents: 0,
  };
  for (const cat of MM_TREE_CATEGORIES) {
    counts[cat] = 0;
  }
  const validKeys = new Set<string>();
  for (const m of ROBLOX_MATERIALS) {
    counts[m.category] = (counts[m.category] || 0) + 1;
    validKeys.add(m.name);
  }
  const variantByBaseAndName = new Set<string>();
  for (const v of variants) {
    const base = findMaterialEntry(v.baseMaterial);
    if (base && base.browsable !== false) {
      counts[base.category] = (counts[base.category] || 0) + 1;
      variantByBaseAndName.add(`${base.name}\0${v.name}`);
    }
    validKeys.add(v.id);
    validKeys.add(v.name);
  }
  if (favorites) {
    for (const f of favorites) {
      if (validKeys.has(f)) counts.Favorites += 1;
    }
  }
  if (recents) {
    const seenRecents = new Set<string>();
    for (const r of recents) {
      if (validKeys.has(r) && !seenRecents.has(r)) {
        seenRecents.add(r);
        counts.Recents += 1;
      }
    }
  }
  if (overrides instanceof Map) {
    for (const [rawBase, rawTarget] of overrides.entries()) {
      const target = typeof rawTarget === 'string' ? rawTarget.trim() : '';
      if (!target) continue;
      const baseEntry = findMaterialEntry(rawBase);
      if (baseEntry && variantByBaseAndName.has(`${baseEntry.name}\0${target}`)) {
        counts.Overrides += 1;
      }
    }
  } else if (overrides && typeof overrides === 'object') {
    for (const [k, rawTarget] of Object.entries(overrides)) {
      const target = typeof rawTarget === 'string' ? rawTarget.trim() : '';
      if (!target) continue;
      const rawBase = k.endsWith('Name') ? k.slice(0, -4) : k;
      const baseEntry = findMaterialEntry(rawBase);
      if (baseEntry && variantByBaseAndName.has(`${baseEntry.name}\0${target}`)) {
        counts.Overrides += 1;
      }
    }
  } else {
    counts.Overrides = variants.filter((v) => v.isOverride).length;
  }
  return counts;
}

export function resolveSurfaceType(val: unknown, fallback: SurfaceTypeName = 'Smooth'): SurfaceTypeName {
  if (typeof val === 'string') {
    const trimmed = val.trim();
    if (ENUM_SURFACE_TYPE.includes(trimmed as SurfaceTypeName)) {
      return trimmed as SurfaceTypeName;
    }
    const lower = trimmed.toLowerCase();
    const ci = ENUM_SURFACE_TYPE.find((s) => s.toLowerCase() === lower);
    if (ci) return ci;
    if (/^\d+$/.test(trimmed)) {
      const n = Number(trimmed);
      const byNum = ENUM_SURFACE_TYPE.find((s) => ENUM_SURFACE_TYPE_VALUES[s] === n);
      if (byNum) return byNum;
    }
  } else if (typeof val === 'number' && Number.isFinite(val)) {
    const byNum = ENUM_SURFACE_TYPE.find((s) => ENUM_SURFACE_TYPE_VALUES[s] === val);
    if (byNum) return byNum;
  }
  return fallback;
}

export interface MaterialVariantValidationIssue {
  field: string;
  message: string;
}

export function validateMaterialVariant(
  variant: Partial<MaterialVariantRecord>,
): MaterialVariantValidationIssue[] {
  const issues: MaterialVariantValidationIssue[] = [];
  if (!variant.name || !variant.name.trim()) {
    issues.push({ field: 'name', message: 'MaterialVariant Name cannot be empty.' });
  }
  const base = variant.baseMaterial ? findMaterialEntry(variant.baseMaterial) : null;
  if (!base || base.browsable === false) {
    issues.push({ field: 'baseMaterial', message: 'BaseMaterial must be a browsable Enum.Material.' });
  } else if (variant.isOverride && !isOverridableBaseMaterial(base.name)) {
    issues.push({ field: 'isOverride', message: `${base.name} cannot be overridden via MaterialService.` });
  }
  if (
    variant.studsPerTile !== undefined &&
    (!Number.isFinite(variant.studsPerTile) ||
      variant.studsPerTile < MATERIAL_VARIANT_LIMITS.studsPerTile.min ||
      variant.studsPerTile > MATERIAL_VARIANT_LIMITS.studsPerTile.max)
  ) {
    issues.push({
      field: 'studsPerTile',
      message: `StudsPerTile must be between ${MATERIAL_VARIANT_LIMITS.studsPerTile.min} and ${MATERIAL_VARIANT_LIMITS.studsPerTile.max}.`,
    });
  }
  if (
    variant.emissiveStrength !== undefined &&
    (!Number.isFinite(variant.emissiveStrength) ||
      variant.emissiveStrength < MATERIAL_VARIANT_LIMITS.emissiveStrength.min ||
      variant.emissiveStrength > MATERIAL_VARIANT_LIMITS.emissiveStrength.max)
  ) {
    issues.push({
      field: 'emissiveStrength',
      message: `EmissiveStrength must be between ${MATERIAL_VARIANT_LIMITS.emissiveStrength.min} and ${MATERIAL_VARIANT_LIMITS.emissiveStrength.max}.`,
    });
  }
  if (
    variant.materialPattern !== undefined &&
    !ENUM_MATERIAL_PATTERN.includes(variant.materialPattern)
  ) {
    issues.push({
      field: 'materialPattern',
      message: `MaterialPattern must be one of: ${ENUM_MATERIAL_PATTERN.join(', ')}.`,
    });
  }
  if (variant.alphaMode !== undefined && !ENUM_ALPHA_MODE.includes(variant.alphaMode)) {
    issues.push({
      field: 'alphaMode',
      message: `AlphaMode must be one of: ${ENUM_ALPHA_MODE.join(', ')}.`,
    });
  }
  const physChecks: Array<[keyof MaterialVariantRecord, string, number, number]> = [
    ['density', 'Density', MATERIAL_VARIANT_LIMITS.density.min, MATERIAL_VARIANT_LIMITS.density.max],
    ['friction', 'Friction', MATERIAL_VARIANT_LIMITS.friction.min, MATERIAL_VARIANT_LIMITS.friction.max],
    ['elasticity', 'Elasticity', MATERIAL_VARIANT_LIMITS.elasticity.min, MATERIAL_VARIANT_LIMITS.elasticity.max],
    ['frictionWeight', 'FrictionWeight', MATERIAL_VARIANT_LIMITS.frictionWeight.min, MATERIAL_VARIANT_LIMITS.frictionWeight.max],
    ['elasticityWeight', 'ElasticityWeight', MATERIAL_VARIANT_LIMITS.elasticityWeight.min, MATERIAL_VARIANT_LIMITS.elasticityWeight.max],
  ];
  for (const [key, label, min, max] of physChecks) {
    const val = variant[key];
    if (val !== undefined && (typeof val !== 'number' || !Number.isFinite(val) || val < min || val > max)) {
      issues.push({ field: key, message: `${label} must be between ${min} and ${max}.` });
    }
  }
  const mapFields: Array<[keyof MaterialVariantRecord, string]> = [
    ['colorMap', 'ColorMap'],
    ['metalnessMap', 'MetalnessMap'],
    ['normalMap', 'NormalMap'],
    ['roughnessMap', 'RoughnessMap'],
    ['emissiveMaskContent', 'EmissiveMaskContent'],
    ['texturePack', 'TexturePack'],
  ];
  for (const [key, label] of mapFields) {
    const val = variant[key];
    if (typeof val === 'string' && val.trim() && !validateMaterialAssetUri(val)) {
      issues.push({ field: key, message: `${label} must be a valid rbxassetid://, rbxasset://, https://, or relative URL.` });
    }
  }
  return issues;
}

export function getDefaultMaterialOverridesMap(): Record<string, string> {
  const out: Record<string, string> = {};
  for (const m of ROBLOX_MATERIALS) {
    if (isOverridableBaseMaterial(m.name)) {
      out[`${m.name}Name`] = m.name;
    }
  }
  return out;
}

export function normalizeMaterialVariant(
  input: Partial<MaterialVariantRecord> & { id: string; name: string; baseMaterial: string },
): MaterialVariantRecord {
  const baseEntry = findMaterialEntry(input.baseMaterial) || ROBLOX_MATERIALS[0];
  const baseName = baseEntry.browsable === false ? 'Plastic' : baseEntry.name;
  const pattern: MaterialPatternName = input.materialPattern === 'Organic' ? 'Organic' : 'Regular';
  const alphaMode: MaterialAlphaModeName =
    input.alphaMode && ENUM_ALPHA_MODE.includes(input.alphaMode) ? input.alphaMode : 'Overlay';
  const sanitizeMap = (v: unknown): string => {
    const s = typeof v === 'string' ? v.trim() : '';
    return validateMaterialAssetUri(s) ? s : '';
  };
  return {
    id: String(input.id),
    name: (input.name || `${baseName}Variant`).trim() || `${baseName}Variant`,
    baseMaterial: baseName,
    materialPattern: pattern,
    studsPerTile: clampFinite(
      input.studsPerTile,
      MATERIAL_VARIANT_LIMITS.studsPerTile.min,
      MATERIAL_VARIANT_LIMITS.studsPerTile.max,
      MATERIAL_VARIANT_LIMITS.studsPerTile.default,
    ),
    colorMap: sanitizeMap(input.colorMap),
    metalnessMap: sanitizeMap(input.metalnessMap),
    normalMap: sanitizeMap(input.normalMap),
    roughnessMap: sanitizeMap(input.roughnessMap),
    emissiveMaskContent: sanitizeMap(input.emissiveMaskContent),
    emissiveStrength: clampFinite(
      input.emissiveStrength,
      MATERIAL_VARIANT_LIMITS.emissiveStrength.min,
      MATERIAL_VARIANT_LIMITS.emissiveStrength.max,
      MATERIAL_VARIANT_LIMITS.emissiveStrength.default,
    ),
    emissiveTint:
      Array.isArray(input.emissiveTint) && input.emissiveTint.length === 3
        ? ([
            clampFinite(input.emissiveTint[0], 0, 1, 1),
            clampFinite(input.emissiveTint[1], 0, 1, 1),
            clampFinite(input.emissiveTint[2], 0, 1, 1),
          ] as [number, number, number])
        : [1, 1, 1],
    alphaMode,
    texturePack: sanitizeMap(input.texturePack),
    density: clampFinite(
      input.density,
      MATERIAL_VARIANT_LIMITS.density.min,
      MATERIAL_VARIANT_LIMITS.density.max,
      baseEntry.density ?? 0.7,
    ),
    friction: clampFinite(
      input.friction,
      MATERIAL_VARIANT_LIMITS.friction.min,
      MATERIAL_VARIANT_LIMITS.friction.max,
      baseEntry.friction ?? 0.3,
    ),
    elasticity: clampFinite(
      input.elasticity,
      MATERIAL_VARIANT_LIMITS.elasticity.min,
      MATERIAL_VARIANT_LIMITS.elasticity.max,
      baseEntry.elasticity ?? 0.5,
    ),
    frictionWeight: clampFinite(
      input.frictionWeight,
      MATERIAL_VARIANT_LIMITS.frictionWeight.min,
      MATERIAL_VARIANT_LIMITS.frictionWeight.max,
      MATERIAL_VARIANT_LIMITS.frictionWeight.default,
    ),
    elasticityWeight: clampFinite(
      input.elasticityWeight,
      MATERIAL_VARIANT_LIMITS.elasticityWeight.min,
      MATERIAL_VARIANT_LIMITS.elasticityWeight.max,
      MATERIAL_VARIANT_LIMITS.elasticityWeight.default,
    ),
    isOverride: Boolean(input.isOverride),
    ...(Array.isArray(input.customColor) && input.customColor.length === 3
      ? {
          customColor: [
            clampFinite(input.customColor[0], 0, 1, baseEntry.color[0]),
            clampFinite(input.customColor[1], 0, 1, baseEntry.color[1]),
            clampFinite(input.customColor[2], 0, 1, baseEntry.color[2]),
          ] as [number, number, number],
        }
      : {}),
  };
}

export interface MaterialCatalogFilterOptions {
  query?: string;
  category?: string;
  favorites?: ReadonlySet<string>;
  recents?: readonly string[];
}

export function filterMaterialCatalog<
  T extends {
    id?: string;
    name: string;
    baseMaterial: string;
    category: string;
    enumValue?: number;
    isVariant?: boolean;
    isOverridden?: boolean;
  },
>(items: readonly T[], opts: MaterialCatalogFilterOptions = {}): T[] {
  const cat = (opts.category || 'All').trim();
  const q = (opts.query || '').trim().toLowerCase();
  const favs = opts.favorites;
  const recentOrder = new Map<string, number>();
  if (opts.recents) {
    for (let i = 0; i < opts.recents.length; i++) {
      if (!recentOrder.has(opts.recents[i])) recentOrder.set(opts.recents[i], i);
    }
  }
  const keyOf = (item: T): string => item.id || item.name;

  const matchesCategory = (item: T): boolean => {
    if (!cat || cat === 'All') return true;
    if (cat === 'Overrides') return Boolean(item.isOverridden);
    if (cat === 'Custom Variants') return Boolean(item.isVariant);
    if (cat === 'Materials') return !item.isVariant;
    if (cat === 'Favorites') return Boolean(favs && (favs.has(keyOf(item)) || favs.has(item.name)));
    if (cat === 'Recents') return recentOrder.has(keyOf(item)) || recentOrder.has(item.name);
    return item.category.toLowerCase() === cat.toLowerCase();
  };

  const scoreItem = (item: T): number => {
    if (!q) return 0;
    const nameL = item.name.toLowerCase();
    const baseL = item.baseMaterial.toLowerCase();
    const catL = item.category.toLowerCase();
    if (nameL === q) return 100;
    if (nameL.startsWith(q)) return 80;
    if (nameL.includes(q)) return 60;
    if (baseL === q) return 50;
    if (baseL.startsWith(q)) return 40;
    if (baseL.includes(q)) return 30;
    if (item.enumValue !== undefined && String(item.enumValue) === q) return 25;
    if (catL.includes(q)) return 15;
    return -1;
  };

  const scored: Array<{ item: T; score: number; index: number; recentRank: number }> = [];
  for (let i = 0; i < items.length; i++) {
    const item = items[i];
    if (!matchesCategory(item)) continue;
    const score = scoreItem(item);
    if (score < 0) continue;
    const rRank = recentOrder.get(keyOf(item)) ?? recentOrder.get(item.name) ?? Number.MAX_SAFE_INTEGER;
    scored.push({ item, score, index: i, recentRank: rRank });
  }
  if (q) {
    scored.sort((a, b) => b.score - a.score || a.index - b.index);
  } else if (cat === 'Recents') {
    scored.sort((a, b) => a.recentRank - b.recentRank || a.index - b.index);
  }
  return scored.map((s) => s.item);
}

export type OverrideStatusListener = (baseMaterial: string, overrideName: string) => void;
export type MaterialOverrideStatus = 'None' | 'Overridden' | 'Invalid';

export class MaterialServiceStore {
  use2022Materials = true;
  materialFillToolEnabled = false;
  currentMaterial = 'Plastic';
  private readonly variants = new Map<string, MaterialVariantRecord>();
  private readonly overrides = new Map<string, string>();
  private readonly favorites = new Set<string>();
  private recents: string[] = [];
  private readonly listeners = new Set<OverrideStatusListener>();
  private readonly fillToolListeners = new Set<(enabled: boolean) => void>();
  private readonly changeListeners = new Set<() => void>();

  onChanged(listener: () => void): () => void {
    this.changeListeners.add(listener);
    return () => {
      this.changeListeners.delete(listener);
    };
  }

  private emitChanged(): void {
    for (const fn of this.changeListeners) {
      try {
        fn();
      } catch {
        // ignore listener errors
      }
    }
  }

  toggleFavorite(id: string): boolean {
    const key = (id || '').trim();
    if (!key) return false;
    let added = false;
    if (this.favorites.has(key)) {
      this.favorites.delete(key);
    } else {
      this.favorites.add(key);
      added = true;
    }
    this.emitChanged();
    return added;
  }

  isFavorite(id: string): boolean {
    return this.favorites.has((id || '').trim());
  }

  listFavorites(): string[] {
    return Array.from(this.favorites);
  }

  recordRecent(id: string, maxItems = 16): void {
    const key = (id || '').trim();
    if (!key) return;
    const cap = Math.max(1, Math.min(64, Math.floor(maxItems)));
    this.recents = [key, ...this.recents.filter((x) => x !== key)].slice(0, cap);
    this.emitChanged();
  }

  listRecents(): string[] {
    return [...this.recents];
  }

  onOverrideStatusChanged(listener: OverrideStatusListener): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  getMaterialOverrideChanged(
    baseMaterial: string,
    listener: (overrideName: string) => void,
  ): () => void {
    const entry = findMaterialEntry(baseMaterial);
    const canonBase = entry ? entry.name : baseMaterial;
    const wrapped: OverrideStatusListener = (base, name) => {
      if (base === canonBase) listener(name);
    };
    return this.onOverrideStatusChanged(wrapped);
  }

  onMaterialFillToolEnabledChanged(listener: (enabled: boolean) => void): () => void {
    this.fillToolListeners.add(listener);
    return () => {
      this.fillToolListeners.delete(listener);
    };
  }

  getIsMaterialActionAsToolEnabled(): boolean {
    return this.materialFillToolEnabled;
  }

  toggleMaterialFillToolEnabled(): boolean {
    this.materialFillToolEnabled = !this.materialFillToolEnabled;
    for (const fn of this.fillToolListeners) {
      try {
        fn(this.materialFillToolEnabled);
      } catch {
        // ignore listener errors
      }
    }
    this.emitChanged();
    return this.materialFillToolEnabled;
  }

  setCurrentMaterial(material: string): boolean {
    const entry = findMaterialEntry(material);
    if (!entry || entry.browsable === false) return false;
    if (this.currentMaterial !== entry.name) {
      this.currentMaterial = entry.name;
      this.emitChanged();
    }
    return true;
  }

  setUse2022Materials(enabled: boolean): void {
    const next = Boolean(enabled);
    if (this.use2022Materials !== next) {
      this.use2022Materials = next;
      this.emitChanged();
    }
  }

  getOverrideStatus(baseMaterial: string): MaterialOverrideStatus {
    const entry = findMaterialEntry(baseMaterial);
    if (!entry) return 'None';
    const name = this.overrides.get(entry.name);
    if (!name) return 'None';
    return this.getMaterialVariant(entry.name, name) ? 'Overridden' : 'Invalid';
  }

  private emitOverrideChange(baseMaterial: string, overrideName: string): void {
    for (const fn of this.listeners) {
      try {
        fn(baseMaterial, overrideName);
      } catch {
        // ignore listener errors
      }
    }
  }

  private syncOverrideFlags(): void {
    for (const v of this.variants.values()) {
      v.isOverride = this.overrides.get(v.baseMaterial) === v.name;
    }
  }

  registerVariant(
    input: Partial<MaterialVariantRecord> & { id: string; name: string; baseMaterial: string },
  ): MaterialVariantRecord {
    const norm = normalizeMaterialVariant(input);
    this.variants.set(norm.id, norm);
    if (norm.isOverride && isOverridableBaseMaterial(norm.baseMaterial)) {
      const prevOverride = this.overrides.get(norm.baseMaterial) || '';
      this.setBaseMaterialOverride(norm.baseMaterial, norm.name);
      if (prevOverride === norm.name) {
        this.syncOverrideFlags();
        this.emitChanged();
      }
    } else {
      this.syncOverrideFlags();
      this.emitChanged();
    }
    return norm;
  }

  updateVariant(id: string, patch: Partial<MaterialVariantRecord>): MaterialVariantRecord | null {
    const existing = this.variants.get(id);
    if (!existing) return null;
    const prevBase = existing.baseMaterial;
    const prevName = existing.name;
    const wasOverriding = this.overrides.get(prevBase) === prevName;

    const updated = normalizeMaterialVariant({
      ...existing,
      ...patch,
      id: existing.id,
      name: patch.name ?? existing.name,
      baseMaterial: patch.baseMaterial ?? existing.baseMaterial,
    });
    this.variants.set(id, updated);

    if (patch.isOverride === false && wasOverriding) {
      this.overrides.delete(prevBase);
      this.emitOverrideChange(prevBase, '');
    } else if (patch.isOverride === true && isOverridableBaseMaterial(updated.baseMaterial)) {
      if (wasOverriding && updated.baseMaterial !== prevBase) {
        this.overrides.delete(prevBase);
        this.emitOverrideChange(prevBase, '');
      }
      if (this.overrides.get(updated.baseMaterial) !== updated.name) {
        this.overrides.set(updated.baseMaterial, updated.name);
        this.emitOverrideChange(updated.baseMaterial, updated.name);
      }
    } else if (wasOverriding && (updated.baseMaterial !== prevBase || updated.name !== prevName)) {
      if (updated.baseMaterial === prevBase) {
        this.overrides.set(prevBase, updated.name);
        this.emitOverrideChange(prevBase, updated.name);
      } else {
        this.overrides.delete(prevBase);
        this.emitOverrideChange(prevBase, '');
        if (updated.isOverride && isOverridableBaseMaterial(updated.baseMaterial)) {
          this.overrides.set(updated.baseMaterial, updated.name);
          this.emitOverrideChange(updated.baseMaterial, updated.name);
        }
      }
    }
    this.syncOverrideFlags();
    this.emitChanged();
    return updated;
  }

  renameVariant(id: string, newName: string): MaterialVariantRecord | null {
    const existing = this.variants.get(id);
    if (!existing) return null;
    const unique = this.ensureUniqueVariantName(existing.baseMaterial, newName, id);
    return this.updateVariant(id, { name: unique });
  }

  ensureUniqueVariantName(baseMaterial: string, desiredName: string, excludeId?: string): string {
    const entry = findMaterialEntry(baseMaterial);
    const canonBase = entry ? entry.name : baseMaterial;
    const base = (desiredName || `${canonBase}Variant`).trim() || `${canonBase}Variant`;
    const used = new Set<string>();
    for (const v of this.variants.values()) {
      if (v.baseMaterial === canonBase && v.id !== excludeId) {
        used.add(v.name.toLowerCase());
      }
    }
    if (!used.has(base.toLowerCase())) return base;
    let suffix = 2;
    while (used.has(`${base}${suffix}`.toLowerCase())) {
      suffix++;
    }
    return `${base}${suffix}`;
  }

  removeVariant(id: string): boolean {
    const existing = this.variants.get(id);
    if (!existing) return false;
    this.variants.delete(id);
    this.favorites.delete(id);
    this.recents = this.recents.filter((r) => r !== id);
    if (this.overrides.get(existing.baseMaterial) === existing.name) {
      this.overrides.delete(existing.baseMaterial);
      this.emitOverrideChange(existing.baseMaterial, '');
    }
    this.syncOverrideFlags();
    this.emitChanged();
    return true;
  }

  getVariantById(id: string): MaterialVariantRecord | null {
    return this.variants.get(id) || null;
  }

  getMaterialVariant(baseMaterial: string, name: string): MaterialVariantRecord | null {
    const entry = findMaterialEntry(baseMaterial);
    const canonBase = entry ? entry.name : baseMaterial;
    for (const v of this.variants.values()) {
      if (v.baseMaterial === canonBase && v.name === name) return v;
    }
    return null;
  }

  listVariants(baseMaterial?: string): MaterialVariantRecord[] {
    if (!baseMaterial) return Array.from(this.variants.values());
    const entry = findMaterialEntry(baseMaterial);
    const canonBase = entry ? entry.name : baseMaterial;
    return Array.from(this.variants.values()).filter((v) => v.baseMaterial === canonBase);
  }

  getBaseMaterialOverride(baseMaterial: string): string {
    const entry = findMaterialEntry(baseMaterial);
    if (!entry) return '';
    return this.overrides.get(entry.name) || '';
  }

  setBaseMaterialOverride(baseMaterial: string, variantName: string): boolean {
    const entry = findMaterialEntry(baseMaterial);
    if (!entry || !isOverridableBaseMaterial(entry.name)) return false;
    const trimmed = (variantName || '').trim();
    const prev = this.overrides.get(entry.name) || '';
    if (!trimmed) {
      if (prev) {
        this.overrides.delete(entry.name);
        this.syncOverrideFlags();
        this.emitOverrideChange(entry.name, '');
        this.emitChanged();
      }
      return true;
    }
    if (prev !== trimmed) {
      this.overrides.set(entry.name, trimmed);
      this.syncOverrideFlags();
      this.emitOverrideChange(entry.name, trimmed);
      this.emitChanged();
    }
    return true;
  }

  private variantSeq = 0;

  createVariant(
    baseMaterial: string,
    partial: Partial<Omit<MaterialVariantRecord, 'id' | 'baseMaterial'>> = {},
  ): MaterialVariantRecord {
    const entry = findMaterialEntry(baseMaterial) || ROBLOX_MATERIALS[0];
    const canonBase = entry.browsable === false ? 'Plastic' : entry.name;
    let id = `mv-${++this.variantSeq}`;
    while (this.variants.has(id)) {
      id = `mv-${++this.variantSeq}`;
    }
    const name = this.ensureUniqueVariantName(canonBase, partial.name || `${canonBase}Variant`);
    return this.registerVariant({
      ...partial,
      id,
      name,
      baseMaterial: canonBase,
    });
  }

  duplicateVariant(id: string): MaterialVariantRecord | null {
    const src = this.variants.get(id);
    if (!src) return null;
    const { id: _oldId, isOverride: _oldOvr, ...rest } = src;
    return this.createVariant(src.baseMaterial, {
      ...rest,
      name: this.ensureUniqueVariantName(src.baseMaterial, `${src.name}Copy`),
      isOverride: false,
      ...(src.customColor ? { customColor: [...src.customColor] as [number, number, number] } : {}),
      ...(src.emissiveTint ? { emissiveTint: [...src.emissiveTint] as [number, number, number] } : {}),
    });
  }

  resetAllOverrides(): string[] {
    const cleared = Array.from(this.overrides.keys());
    if (cleared.length === 0) return cleared;
    this.overrides.clear();
    this.syncOverrideFlags();
    for (const base of cleared) {
      this.emitOverrideChange(base, '');
    }
    this.emitChanged();
    return cleared;
  }

  clearVariants(): void {
    const hadVariants = this.variants.size > 0;
    const clearedOverrides = Array.from(this.overrides.keys());
    for (const id of this.variants.keys()) {
      this.favorites.delete(id);
    }
    const variantIds = new Set(this.variants.keys());
    this.recents = this.recents.filter((r) => !variantIds.has(r));
    this.variants.clear();
    this.overrides.clear();
    for (const base of clearedOverrides) {
      this.emitOverrideChange(base, '');
    }
    if (hadVariants || clearedOverrides.length > 0) {
      this.emitChanged();
    }
  }

  resolveEffectiveMaterial(
    baseMaterial: string,
    explicitVariantName?: string,
  ): {
    baseMaterial: string;
    entry: RobloxMaterialEntry;
    variant: MaterialVariantRecord | null;
    source: 'explicit' | 'override' | 'builtin';
  } {
    const entry = findMaterialEntry(baseMaterial) || ROBLOX_MATERIALS[0];
    const trimmed = (explicitVariantName || '').trim();
    if (trimmed) {
      const explicit = this.getMaterialVariant(entry.name, trimmed);
      if (explicit) {
        return { baseMaterial: entry.name, entry, variant: explicit, source: 'explicit' };
      }
    }
    const overrideName = this.overrides.get(entry.name);
    if (overrideName) {
      const overridden = this.getMaterialVariant(entry.name, overrideName);
      if (overridden) {
        return { baseMaterial: entry.name, entry, variant: overridden, source: 'override' };
      }
    }
    return { baseMaterial: entry.name, entry, variant: null, source: 'builtin' };
  }

  getOverrideMap(): Record<string, string> {
    const out: Record<string, string> = {};
    for (const [base, name] of this.overrides.entries()) {
      out[`${base}Name`] = name;
    }
    return out;
  }

  getFullOverrideMap(): Record<string, string> {
    return {
      ...getDefaultMaterialOverridesMap(),
      ...this.getOverrideMap(),
    };
  }

  exportSnapshot(): MaterialServiceSnapshot {
    return {
      use2022Materials: this.use2022Materials,
      overrides: this.getOverrideMap(),
      variants: this.listVariants().map((v) => ({
        ...v,
        ...(v.customColor ? { customColor: [...v.customColor] as [number, number, number] } : {}),
        ...(v.emissiveTint ? { emissiveTint: [...v.emissiveTint] as [number, number, number] } : {}),
      })),
      favorites: this.listFavorites(),
      recents: this.listRecents(),
    };
  }

  importSnapshot(snapshot: Partial<MaterialServiceSnapshot>): void {
    this.variants.clear();
    this.overrides.clear();
    this.favorites.clear();
    this.recents = [];
    if (typeof snapshot.use2022Materials === 'boolean') {
      this.use2022Materials = snapshot.use2022Materials;
    }
    if (Array.isArray(snapshot.variants)) {
      for (const raw of snapshot.variants) {
        if (!raw || typeof raw.id !== 'string' || typeof raw.baseMaterial !== 'string') continue;
        const norm = normalizeMaterialVariant({
          ...raw,
          id: raw.id,
          name: raw.name || `${raw.baseMaterial}Variant`,
          baseMaterial: raw.baseMaterial,
        });
        this.variants.set(norm.id, norm);
      }
    }
    if (snapshot.overrides && typeof snapshot.overrides === 'object') {
      for (const [k, v] of Object.entries(snapshot.overrides)) {
        if (typeof v !== 'string' || !v.trim()) continue;
        const trimmed = v.trim();
        const base = k.endsWith('Name') ? k.slice(0, -4) : k;
        if (isOverridableBaseMaterial(base)) {
          const entry = findMaterialEntry(base);
          if (entry && (trimmed !== entry.name || this.getMaterialVariant(entry.name, trimmed))) {
            this.overrides.set(entry.name, trimmed);
          }
        }
      }
    }
    for (const v of this.variants.values()) {
      if (v.isOverride && isOverridableBaseMaterial(v.baseMaterial) && !this.overrides.has(v.baseMaterial)) {
        this.overrides.set(v.baseMaterial, v.name);
      }
    }
    if (Array.isArray(snapshot.favorites)) {
      for (const f of snapshot.favorites) {
        if (typeof f === 'string' && f.trim()) this.favorites.add(f.trim());
      }
    }
    if (Array.isArray(snapshot.recents)) {
      for (const r of snapshot.recents) {
        if (typeof r === 'string' && r.trim() && !this.recents.includes(r.trim()) && this.recents.length < 16) {
          this.recents.push(r.trim());
        }
      }
    }
    this.syncOverrideFlags();
    this.emitChanged();
  }
}

export interface MaterialServiceSnapshot {
  use2022Materials: boolean;
  overrides: Record<string, string>;
  variants: MaterialVariantRecord[];
  favorites?: string[];
  recents?: string[];
}

export interface MaterialCatalogDisplayItem {
  id: string;
  name: string;
  baseMaterial: string;
  category: string;
  enumValue?: number;
  entry: RobloxMaterialEntry;
  isVariant: boolean;
  variant?: MaterialVariantRecord;
  isOverridden: boolean;
  isFavorite: boolean;
}

export function buildMaterialDisplayCatalog(
  store: MaterialServiceStore,
): MaterialCatalogDisplayItem[] {
  const variantItems: MaterialCatalogDisplayItem[] = store.listVariants().map((v) => {
    const base = findMaterialEntry(v.baseMaterial) || ROBLOX_MATERIALS[0];
    return {
      id: v.id,
      name: v.name,
      baseMaterial: v.baseMaterial,
      category: base.category,
      enumValue: base.enumValue,
      entry: v.customColor ? { ...base, color: v.customColor } : base,
      isVariant: true,
      variant: v,
      isOverridden: store.getBaseMaterialOverride(v.baseMaterial) === v.name,
      isFavorite: store.isFavorite(v.id),
    };
  });
  const builtinItems: MaterialCatalogDisplayItem[] = ROBLOX_MATERIALS.map((entry) => ({
    id: entry.name,
    name: entry.name,
    baseMaterial: entry.name,
    category: entry.category,
    enumValue: entry.enumValue,
    entry,
    isVariant: false,
    isOverridden: store.getOverrideStatus(entry.name) === 'Overridden',
    isFavorite: store.isFavorite(entry.name),
  }));
  return [...variantItems, ...builtinItems];
}

export interface ApplyMaterialPayload {
  material: string;
  materialVariant: string;
  topSurface?: SurfaceTypeName;
  bottomSurface?: SurfaceTypeName;
  customPhysicalProperties: {
    density: number;
    friction: number;
    elasticity: number;
    frictionWeight: number;
    elasticityWeight: number;
  };
}

export function buildApplyMaterialPayload(
  target: RobloxMaterialEntry | MaterialVariantRecord,
  surfaces?: { topSurface?: SurfaceTypeName; bottomSurface?: SurfaceTypeName },
): ApplyMaterialPayload {
  const isVariant = 'baseMaterial' in target;
  const baseEntry = isVariant
    ? findMaterialEntry(target.baseMaterial) || ROBLOX_MATERIALS[0]
    : target;
  const top = surfaces?.topSurface && ENUM_SURFACE_TYPE.includes(surfaces.topSurface) ? surfaces.topSurface : undefined;
  const bot =
    surfaces?.bottomSurface && ENUM_SURFACE_TYPE.includes(surfaces.bottomSurface) ? surfaces.bottomSurface : undefined;
  return {
    material: baseEntry.name,
    materialVariant: isVariant ? target.name : '',
    ...(top ? { topSurface: top } : {}),
    ...(bot ? { bottomSurface: bot } : {}),
    customPhysicalProperties: {
      density: isVariant ? target.density : (baseEntry.density ?? 0.7),
      friction: isVariant ? target.friction : (baseEntry.friction ?? 0.3),
      elasticity: isVariant ? target.elasticity : (baseEntry.elasticity ?? 0.5),
      frictionWeight: isVariant ? (target.frictionWeight ?? 1) : 1,
      elasticityWeight: isVariant ? (target.elasticityWeight ?? 1) : 1,
    },
  };
}

export interface VariantAvgPbr {
  avgRoughness: number;
  avgMetalness: number;
}

export function computeVariantAvgPbr(variant: MaterialVariantRecord): VariantAvgPbr {
  const base = findMaterialEntry(variant.baseMaterial) || ROBLOX_MATERIALS[0];
  let avgRoughness = base.roughness;
  let avgMetalness = base.metalness;
  if (variant.roughnessMap) {
    const rTile = REAL_TEXTURE_CACHE.get(variant.roughnessMap.trim());
    if (rTile) avgRoughness = clamp01(rTile.avgR);
  }
  if (variant.metalnessMap) {
    const mTile = REAL_TEXTURE_CACHE.get(variant.metalnessMap.trim());
    if (mTile) avgMetalness = clamp01(mTile.avgR);
  }
  return { avgRoughness, avgMetalness };
}

export interface SerializedMaterialVariantProps {
  Name: string;
  BaseMaterial: number;
  BaseMaterialName: string;
  AvgMetalness: number;
  AvgRoughness: number;
  ColorMap: string;
  MetalnessMap: string;
  NormalMap: string;
  RoughnessMap: string;
  EmissiveMaskContent: string;
  EmissiveStrength: number;
  EmissiveTint: [number, number, number];
  AlphaMode: number;
  AlphaModeName: MaterialAlphaModeName;
  MaterialPattern: number;
  MaterialPatternName: MaterialPatternName;
  StudsPerTile: number;
  TexturePack: string;
  CustomPhysicalProperties: {
    Density: number;
    Friction: number;
    Elasticity: number;
    FrictionWeight: number;
    ElasticityWeight: number;
  };
}

export function serializeMaterialVariantProps(
  variant: MaterialVariantRecord,
): SerializedMaterialVariantProps {
  const norm = normalizeMaterialVariant(variant);
  const baseEntry = findMaterialEntry(norm.baseMaterial) || ROBLOX_MATERIALS[0];
  const alphaMode = norm.alphaMode || 'Overlay';
  const avgPbr = computeVariantAvgPbr(norm);
  return {
    Name: norm.name,
    BaseMaterial: baseEntry.enumValue ?? 256,
    BaseMaterialName: baseEntry.name,
    AvgMetalness: avgPbr.avgMetalness,
    AvgRoughness: avgPbr.avgRoughness,
    ColorMap: norm.colorMap,
    MetalnessMap: norm.metalnessMap,
    NormalMap: norm.normalMap,
    RoughnessMap: norm.roughnessMap,
    EmissiveMaskContent: norm.emissiveMaskContent || '',
    EmissiveStrength: norm.emissiveStrength ?? 1,
    EmissiveTint: norm.emissiveTint ? [...norm.emissiveTint] as [number, number, number] : [1, 1, 1],
    AlphaMode: ENUM_ALPHA_MODE_VALUES[alphaMode],
    AlphaModeName: alphaMode,
    MaterialPattern: ENUM_MATERIAL_PATTERN_VALUES[norm.materialPattern],
    MaterialPatternName: norm.materialPattern,
    StudsPerTile: norm.studsPerTile,
    TexturePack: norm.texturePack || '',
    CustomPhysicalProperties: {
      Density: norm.density,
      Friction: norm.friction,
      Elasticity: norm.elasticity,
      FrictionWeight: norm.frictionWeight ?? 1,
      ElasticityWeight: norm.elasticityWeight ?? 1,
    },
  };
}

function extractContentString(primary: unknown, contentObj?: unknown): string {
  for (const cand of [primary, contentObj]) {
    if (typeof cand === 'string' && cand.trim()) return cand.trim();
    if (cand && typeof cand === 'object') {
      const rec = cand as Record<string, unknown>;
      const uri = rec.uri ?? rec.Uri ?? rec.url ?? rec.Url;
      if (typeof uri === 'string' && uri.trim()) return uri.trim();
    }
  }
  return '';
}

function extractColor3Tuple(val: unknown): [number, number, number] | undefined {
  if (Array.isArray(val) && val.length === 3) {
    return [Number(val[0]), Number(val[1]), Number(val[2])];
  }
  if (val && typeof val === 'object') {
    const rec = val as Record<string, unknown>;
    const r = rec.r ?? rec.R;
    const g = rec.g ?? rec.G;
    const b = rec.b ?? rec.B;
    if (r !== undefined && g !== undefined && b !== undefined) {
      return [Number(r), Number(g), Number(b)];
    }
  }
  return undefined;
}

function extractOptionalNumber(val: unknown): number | undefined {
  if (typeof val === 'number') return val;
  if (typeof val === 'string' && val.trim() !== '') {
    const n = Number(val);
    if (Number.isFinite(n)) return n;
  }
  return undefined;
}

export function deserializeMaterialVariantProps(
  id: string,
  props: Record<string, unknown>,
): MaterialVariantRecord {
  const rawBase = props.BaseMaterialName ?? props.BaseMaterial;
  const baseEntry =
    typeof rawBase === 'number' || typeof rawBase === 'string'
      ? findMaterialEntry(rawBase) || ROBLOX_MATERIALS[0]
      : ROBLOX_MATERIALS[0];

  const rawPattern = props.MaterialPatternName ?? props.MaterialPattern;
  const materialPattern: MaterialPatternName =
    rawPattern === 'Organic' || rawPattern === 1 || rawPattern === '1' ? 'Organic' : 'Regular';

  const rawAlpha = props.AlphaModeName ?? props.AlphaMode;
  let alphaMode: MaterialAlphaModeName = 'Overlay';
  if (typeof rawAlpha === 'string' && ENUM_ALPHA_MODE.includes(rawAlpha as MaterialAlphaModeName)) {
    alphaMode = rawAlpha as MaterialAlphaModeName;
  } else {
    const alphaNum = extractOptionalNumber(rawAlpha);
    if (alphaNum !== undefined) {
      const match = ENUM_ALPHA_MODE.find((k) => ENUM_ALPHA_MODE_VALUES[k] === alphaNum);
      if (match) alphaMode = match;
    }
  }

  const cpp =
    props.CustomPhysicalProperties && typeof props.CustomPhysicalProperties === 'object'
      ? (props.CustomPhysicalProperties as Record<string, unknown>)
      : {};

  return normalizeMaterialVariant({
    id,
    name: typeof props.Name === 'string' ? props.Name : `${baseEntry.name}Variant`,
    baseMaterial: baseEntry.name,
    materialPattern,
    studsPerTile: extractOptionalNumber(props.StudsPerTile),
    colorMap: extractContentString(props.ColorMap, props.ColorMapContent),
    metalnessMap: extractContentString(props.MetalnessMap, props.MetalnessMapContent),
    normalMap: extractContentString(props.NormalMap, props.NormalMapContent),
    roughnessMap: extractContentString(props.RoughnessMap, props.RoughnessMapContent),
    emissiveMaskContent: extractContentString(props.EmissiveMaskContent, props.EmissiveMask),
    emissiveStrength: extractOptionalNumber(props.EmissiveStrength),
    emissiveTint: extractColor3Tuple(props.EmissiveTint),
    alphaMode,
    texturePack: extractContentString(props.TexturePack, props.TexturePackContent),
    density: extractOptionalNumber(cpp.Density ?? cpp.density),
    friction: extractOptionalNumber(cpp.Friction ?? cpp.friction),
    elasticity: extractOptionalNumber(cpp.Elasticity ?? cpp.elasticity),
    frictionWeight: extractOptionalNumber(cpp.FrictionWeight ?? cpp.frictionWeight),
    elasticityWeight: extractOptionalNumber(cpp.ElasticityWeight ?? cpp.elasticityWeight),
    isOverride: false,
  });
}

export interface MaterialPhysicalProperties {
  density: number;
  friction: number;
  elasticity: number;
  frictionWeight: number;
  elasticityWeight: number;
}

export interface MaterialRenderParams {
  baseMaterial: string;
  variantName: string;
  color: [number, number, number];
  roughness: number;
  metalness: number;
  emissive: number;
  emissiveStrength: number;
  emissiveTint: [number, number, number];
  transparent: number;
  studsPerTile: number;
  materialPattern: MaterialPatternName;
  alphaMode: MaterialAlphaModeName;
  colorMapUrl: string;
  normalMapUrl: string;
  roughnessMapUrl: string;
  metalnessMapUrl: string;
  emissiveMaskUrl: string;
  source: 'explicit' | 'override' | 'builtin';
}

export interface ResolvedPartMaterial extends MaterialRenderParams {
  physicalProperties: MaterialPhysicalProperties;
  variant: MaterialVariantRecord | null;
}

export function getMaterialPhysicalProperties(
  materialNameOrEnum: string | number,
  variant?: MaterialVariantRecord | null,
): MaterialPhysicalProperties {
  const entry = findMaterialEntry(materialNameOrEnum) || ROBLOX_MATERIALS[0];
  return {
    density: variant ? variant.density : (entry.density ?? 0.7),
    friction: variant ? variant.friction : (entry.friction ?? 0.3),
    elasticity: variant ? variant.elasticity : (entry.elasticity ?? 0.5),
    frictionWeight: variant ? (variant.frictionWeight ?? 1) : 1,
    elasticityWeight: variant ? (variant.elasticityWeight ?? 1) : 1,
  };
}

export function getMaterialRenderParams(
  baseMaterial: string | number,
  variant?: MaterialVariantRecord | null,
  overrideColor?: [number, number, number],
  source: 'explicit' | 'override' | 'builtin' = variant ? 'explicit' : 'builtin',
): MaterialRenderParams {
  const entry = findMaterialEntry(baseMaterial) || ROBLOX_MATERIALS[0];
  const avgPbr = variant ? computeVariantAvgPbr(variant) : null;
  const safeColor = sanitizeRgb(overrideColor) || sanitizeRgb(variant?.customColor) || [...entry.color] as [number, number, number];
  const alphaMode: MaterialAlphaModeName = variant?.alphaMode || 'Overlay';
  const emissiveStrength = variant?.emissiveStrength ?? 1;
  const emissiveTint: [number, number, number] = variant?.emissiveTint
    ? [...variant.emissiveTint] as [number, number, number]
    : [1, 1, 1];
  const baseTexUrl = DIRECT_TEXTURE_MATERIALS.has(entry.name) ? getMaterialTextureUrl(entry.name) : '';
  return {
    baseMaterial: entry.name,
    variantName: variant?.name || '',
    color: safeColor,
    roughness: avgPbr ? avgPbr.avgRoughness : entry.roughness,
    metalness: avgPbr ? avgPbr.avgMetalness : entry.metalness,
    emissive: entry.emissive ?? 0,
    emissiveStrength,
    emissiveTint,
    transparent:
      alphaMode === 'Opaque'
        ? 0
        : alphaMode === 'Transparency'
          ? Math.max(entry.transparent ?? 0, 0.35)
          : (entry.transparent ?? 0),
    studsPerTile: variant?.studsPerTile ?? MATERIAL_VARIANT_LIMITS.studsPerTile.default,
    materialPattern: variant?.materialPattern || 'Regular',
    alphaMode,
    colorMapUrl: variant?.colorMap || baseTexUrl,
    normalMapUrl: variant?.normalMap || '',
    roughnessMapUrl: variant?.roughnessMap || '',
    metalnessMapUrl: variant?.metalnessMap || '',
    emissiveMaskUrl: variant?.emissiveMaskContent || '',
    source,
  };
}

export function resolvePartMaterial(
  store: MaterialServiceStore,
  baseMaterial: string | number,
  explicitVariantName?: string,
  overrideColor?: [number, number, number],
): ResolvedPartMaterial {
  const entry = findMaterialEntry(baseMaterial) || ROBLOX_MATERIALS[0];
  const resolved = store.resolveEffectiveMaterial(entry.name, explicitVariantName);
  const renderParams = getMaterialRenderParams(
    resolved.baseMaterial,
    resolved.variant,
    overrideColor,
    resolved.source,
  );
  return {
    ...renderParams,
    physicalProperties: getMaterialPhysicalProperties(resolved.baseMaterial, resolved.variant),
    variant: resolved.variant,
  };
}

export function computePartMass(
  volume: number,
  materialNameOrEnum: string | number,
  variant?: MaterialVariantRecord | null,
  massless = false,
): number {
  if (massless || !Number.isFinite(volume) || volume <= 0) return 0;
  const props = getMaterialPhysicalProperties(materialNameOrEnum, variant);
  return volume * props.density;
}
