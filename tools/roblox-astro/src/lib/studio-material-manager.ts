export interface RobloxMaterialEntry {
  name: string;
  category: string;
  color: [number, number, number];
  roughness: number;
  metalness: number;
}

export const ROBLOX_MATERIALS: RobloxMaterialEntry[] = [
  { name: 'Plastic', category: 'Plastics', color: [0.64, 0.64, 0.65], roughness: 0.55, metalness: 0.0 },
  { name: 'SmoothPlastic', category: 'Plastics', color: [0.76, 0.76, 0.78], roughness: 0.2, metalness: 0.0 },
  { name: 'Neon', category: 'Emissive', color: [0.22, 0.88, 1.0], roughness: 0.15, metalness: 0.0 },
  { name: 'Wood', category: 'Wood', color: [0.49, 0.34, 0.21], roughness: 0.78, metalness: 0.0 },
  { name: 'WoodPlanks', category: 'Wood', color: [0.56, 0.4, 0.24], roughness: 0.72, metalness: 0.0 },
  { name: 'Marble', category: 'Stone', color: [0.87, 0.86, 0.84], roughness: 0.22, metalness: 0.0 },
  { name: 'Slate', category: 'Stone', color: [0.35, 0.37, 0.4], roughness: 0.84, metalness: 0.0 },
  { name: 'Concrete', category: 'Stone', color: [0.58, 0.59, 0.58], roughness: 0.9, metalness: 0.0 },
  { name: 'Granite', category: 'Stone', color: [0.48, 0.44, 0.42], roughness: 0.68, metalness: 0.0 },
  { name: 'Brick', category: 'Stone', color: [0.61, 0.3, 0.24], roughness: 0.86, metalness: 0.0 },
  { name: 'Pebble', category: 'Stone', color: [0.52, 0.5, 0.47], roughness: 0.82, metalness: 0.0 },
  { name: 'Cobblestone', category: 'Stone', color: [0.47, 0.46, 0.43], roughness: 0.88, metalness: 0.0 },
  { name: 'CorrodedMetal', category: 'Metal', color: [0.48, 0.34, 0.26], roughness: 0.82, metalness: 0.62 },
  { name: 'DiamondPlate', category: 'Metal', color: [0.55, 0.58, 0.62], roughness: 0.42, metalness: 0.88 },
  { name: 'Foil', category: 'Metal', color: [0.82, 0.84, 0.87], roughness: 0.16, metalness: 0.96 },
  { name: 'Metal', category: 'Metal', color: [0.63, 0.65, 0.68], roughness: 0.32, metalness: 0.92 },
  { name: 'Grass', category: 'Organic', color: [0.29, 0.55, 0.24], roughness: 0.88, metalness: 0.0 },
  { name: 'LeafyGrass', category: 'Organic', color: [0.24, 0.49, 0.2], roughness: 0.9, metalness: 0.0 },
  { name: 'Sand', category: 'Ground', color: [0.85, 0.78, 0.58], roughness: 0.92, metalness: 0.0 },
  { name: 'Fabric', category: 'Synthetic', color: [0.58, 0.42, 0.55], roughness: 0.94, metalness: 0.0 },
  { name: 'Snow', category: 'Ice', color: [0.94, 0.96, 0.99], roughness: 0.85, metalness: 0.0 },
  { name: 'Mud', category: 'Ground', color: [0.33, 0.24, 0.16], roughness: 0.76, metalness: 0.0 },
  { name: 'Ground', category: 'Ground', color: [0.42, 0.33, 0.22], roughness: 0.92, metalness: 0.0 },
  { name: 'Asphalt', category: 'Ground', color: [0.22, 0.23, 0.25], roughness: 0.93, metalness: 0.0 },
  { name: 'Salt', category: 'Ground', color: [0.91, 0.9, 0.88], roughness: 0.87, metalness: 0.0 },
  { name: 'Ice', category: 'Ice', color: [0.67, 0.86, 0.95], roughness: 0.14, metalness: 0.0 },
  { name: 'Glacier', category: 'Ice', color: [0.56, 0.78, 0.9], roughness: 0.28, metalness: 0.0 },
  { name: 'Glass', category: 'Glass', color: [0.78, 0.89, 0.94], roughness: 0.06, metalness: 0.0 },
  { name: 'ForceField', category: 'Emissive', color: [0.38, 0.72, 1.0], roughness: 0.1, metalness: 0.0 },
  { name: 'CrackedLava', category: 'Emissive', color: [0.95, 0.34, 0.12], roughness: 0.64, metalness: 0.0 },
  { name: 'Basalt', category: 'Stone', color: [0.23, 0.24, 0.26], roughness: 0.89, metalness: 0.0 },
  { name: 'Limestone', category: 'Stone', color: [0.79, 0.75, 0.66], roughness: 0.84, metalness: 0.0 },
  { name: 'Pavement', category: 'Stone', color: [0.53, 0.53, 0.51], roughness: 0.85, metalness: 0.0 },
  { name: 'Sandstone', category: 'Stone', color: [0.76, 0.57, 0.39], roughness: 0.88, metalness: 0.0 },
  { name: 'Rock', category: 'Stone', color: [0.43, 0.42, 0.4], roughness: 0.9, metalness: 0.0 },
  { name: 'Cardboard', category: 'Paper', color: [0.65, 0.51, 0.34], roughness: 0.91, metalness: 0.0 },
];

export interface GeneratedMaterialTexture {
  dataUrl: string;
  avgColor: [number, number, number];
  baseMaterial: string;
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
  if (lower.includes('metal')) return { kind: 'metal', baseMaterial: 'Metal' };
  if (lower.includes('leaf')) return { kind: 'leaf', baseMaterial: 'LeafyGrass' };
  if (lower.includes('grass')) return { kind: 'grass', baseMaterial: 'Grass' };
  if (lower.includes('sand')) return { kind: 'sand', baseMaterial: 'Sand' };
  if (lower.includes('lava') || lower.includes('magma')) return { kind: 'lava', baseMaterial: 'CrackedLava' };
  if (lower.includes('ice')) return { kind: 'ice', baseMaterial: 'Ice' };
  if (lower.includes('snow')) return { kind: 'snow', baseMaterial: 'Snow' };
  if (lower.includes('fabric') || lower.includes('carpet')) return { kind: 'fabric', baseMaterial: 'Fabric' };
  if (lower.includes('asphalt')) return { kind: 'asphalt', baseMaterial: 'Asphalt' };
  if (lower.includes('concrete')) return { kind: 'concrete', baseMaterial: 'Concrete' };
  if (lower.includes('stone')) return { kind: 'stone', baseMaterial: 'Slate' };
  return { kind: 'fbm', baseMaterial: 'SmoothPlastic' };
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

  for (let y = 0; y < size; y++) {
    const v = y / size;
    for (let x = 0; x < size; x++) {
      const u = x / size;
      let r = 128;
      let g = 128;
      let b = 128;

      switch (resolved.kind) {
        case 'brick': {
          const rows = 8;
          const cols = 4;
          const row = Math.floor(v * rows);
          const rowOffset = (row & 1) * 0.5;
          const bx = (u * cols + rowOffset) % cols;
          const by = (v * rows) % 1;
          const mortar = bx % 1 < 0.06 || by < 0.1;
          const n = fbmPeriodic(u, v, 8, 3, fullSeed);
          if (mortar) {
            const m = 158 + n * 28;
            r = m;
            g = m - 4;
            b = m - 8;
          } else {
            const brickId = hash2Periodic(Math.floor(bx), row, 16, fullSeed);
            const tint = 0.8 + brickId * 0.35;
            r = (146 + n * 38) * tint;
            g = (66 + n * 26) * tint;
            b = (50 + n * 22) * tint;
          }
          break;
        }
        case 'plank':
        case 'wood': {
          const plankCount = resolved.kind === 'plank' ? 4 : 1;
          const py = (v * plankCount) % 1;
          const plankId = Math.floor(v * plankCount);
          const seam = resolved.kind === 'plank' && (py < 0.035 || py > 0.965);
          const warp = fbmPeriodic(u, v, 4, 3, fullSeed + plankId * 31) * 0.12;
          const grain = Math.sin((v * 18 + warp * 8 + plankId * 1.7) * Math.PI * 2) * 0.5 + 0.5;
          const detail = fbmPeriodic(u, v, 8, 3, fullSeed + 19);
          const t = grain * 0.65 + detail * 0.35;
          if (seam) {
            r = 58;
            g = 38;
            b = 22;
          } else {
            const shade = 0.86 + hash2Periodic(plankId, 3, 16, fullSeed) * 0.24;
            r = lerp(96, 162, t) * shade;
            g = lerp(64, 114, t) * shade;
            b = lerp(38, 72, t) * shade;
          }
          break;
        }
        case 'marble': {
          const n = fbmPeriodic(u, v, 4, 4, fullSeed);
          const vein = Math.pow(Math.abs(Math.sin((u * 3 + v * 2 + n * 2.4) * Math.PI * 2)), 0.35);
          r = lerp(118, 232, vein);
          g = lerp(116, 230, vein);
          b = lerp(124, 228, vein);
          break;
        }
        case 'granite': {
          const macro = fbmPeriodic(u, v, 8, 3, fullSeed);
          const speck = valueNoisePeriodic(u * 64, v * 64, 64, fullSeed + 51);
          const fleck = speck > 0.72 ? 1.25 : speck < 0.22 ? 0.55 : 0.92;
          r = (118 + macro * 38) * fleck;
          g = (110 + macro * 36) * fleck;
          b = (106 + macro * 34) * fleck;
          break;
        }
        case 'stone': {
          const n = fbmPeriodic(u, v, 8, 4, fullSeed);
          const ridge = Math.abs(n - 0.5) * 2;
          const vBase = 86 + n * 68 - ridge * 18;
          r = vBase;
          g = vBase + 2;
          b = vBase + 6;
          break;
        }
        case 'diamond': {
          const cell = 8;
          const cu = (u * cell) % 1;
          const cv = (v * cell) % 1;
          const ix = Math.floor(u * cell);
          const iy = Math.floor(v * cell);
          const flip = ((ix + iy) & 1) === 1;
          const dx = flip ? Math.abs(cu - 0.5) : Math.abs(cv - 0.5);
          const dy = flip ? Math.abs(cv - 0.5) : Math.abs(cu - 0.5);
          const lug = dx < 0.14 && dy < 0.34 ? 1.0 - dx * 4.5 : 0;
          const brush = fbmPeriodic(u, v, 16, 2, fullSeed) * 22;
          const base = 118 + brush + lug * 78;
          r = base;
          g = base + 4;
          b = base + 10;
          break;
        }
        case 'metal': {
          const brush = fbmPeriodic(u, v * 4, 8, 3, fullSeed);
          const micro = valueNoisePeriodic(u * 32, v * 64, 64, fullSeed + 7);
          const base = 128 + brush * 52 + micro * 16;
          r = base - 2;
          g = base + 2;
          b = base + 8;
          break;
        }
        case 'grass':
        case 'leaf': {
          const n = fbmPeriodic(u, v, 8, 4, fullSeed);
          const blades = valueNoisePeriodic(u * 32, v * 32, 32, fullSeed + 17);
          const t = n * 0.6 + blades * 0.4;
          if (resolved.kind === 'leaf') {
            r = lerp(38, 92, t);
            g = lerp(84, 152, t);
            b = lerp(30, 62, t);
          } else {
            r = lerp(52, 114, t);
            g = lerp(104, 168, t);
            b = lerp(38, 72, t);
          }
          break;
        }
        case 'sand': {
          const ripples = Math.sin((v * 6 + fbmPeriodic(u, v, 4, 2, fullSeed) * 1.4) * Math.PI * 2) * 0.5 + 0.5;
          const grain = valueNoisePeriodic(u * 64, v * 64, 64, fullSeed + 23);
          const t = ripples * 0.45 + grain * 0.55;
          r = lerp(196, 232, t);
          g = lerp(176, 212, t);
          b = lerp(124, 164, t);
          break;
        }
        case 'lava': {
          const n = fbmPeriodic(u, v, 6, 4, fullSeed);
          const crack = Math.max(0, 1 - Math.abs(n - 0.5) * 9.5);
          const glow = Math.pow(crack, 1.4);
          r = lerp(42, 255, glow);
          g = lerp(32, 156, Math.pow(glow, 1.25));
          b = lerp(30, 28, Math.pow(glow, 2.2));
          break;
        }
        case 'ice': {
          const n = fbmPeriodic(u, v, 6, 4, fullSeed);
          const sheen = Math.pow(Math.max(0, 1 - Math.abs(n - 0.52) * 6), 1.5);
          r = lerp(138, 224, n * 0.65 + sheen * 0.35);
          g = lerp(194, 244, n * 0.65 + sheen * 0.35);
          b = lerp(224, 255, n * 0.55 + sheen * 0.45);
          break;
        }
        case 'snow': {
          const n = fbmPeriodic(u, v, 6, 3, fullSeed);
          const sparkle = valueNoisePeriodic(u * 64, v * 64, 64, fullSeed + 43) > 0.92 ? 22 : 0;
          r = 222 + n * 24 + sparkle;
          g = 228 + n * 22 + sparkle;
          b = 236 + n * 18 + sparkle;
          break;
        }
        case 'fabric': {
          const warpX = Math.sin(u * 64 * Math.PI) * 0.5 + 0.5;
          const weftY = Math.sin(v * 64 * Math.PI) * 0.5 + 0.5;
          const weave = ((Math.floor(u * 32) + Math.floor(v * 32)) & 1) === 0 ? warpX : weftY;
          const n = fbmPeriodic(u, v, 8, 2, fullSeed);
          const t = weave * 0.6 + n * 0.4;
          r = lerp(96, 158, t);
          g = lerp(74, 126, t);
          b = lerp(112, 174, t);
          break;
        }
        case 'asphalt': {
          const n = fbmPeriodic(u, v, 12, 3, fullSeed);
          const grit = valueNoisePeriodic(u * 64, v * 64, 64, fullSeed + 29);
          const t = n * 0.5 + grit * 0.5;
          const base = 38 + t * 52;
          r = base;
          g = base + 2;
          b = base + 5;
          break;
        }
        case 'concrete': {
          const n = fbmPeriodic(u, v, 8, 4, fullSeed);
          const grit = valueNoisePeriodic(u * 48, v * 48, 48, fullSeed + 37);
          const base = 128 + n * 44 + grit * 14;
          r = base;
          g = base + 1;
          b = base - 1;
          break;
        }
        default: {
          const n1 = fbmPeriodic(u, v, 6, 4, fullSeed);
          const n2 = fbmPeriodic(u, v, 12, 3, fullSeed + 101);
          const baseR = 90 + (fullSeed & 0x7f);
          const baseG = 90 + ((fullSeed >>> 8) & 0x7f);
          const baseB = 90 + ((fullSeed >>> 16) & 0x7f);
          r = lerp(baseR * 0.65, Math.min(245, baseR * 1.25), n1);
          g = lerp(baseG * 0.65, Math.min(245, baseG * 1.25), n1 * 0.5 + n2 * 0.5);
          b = lerp(baseB * 0.65, Math.min(245, baseB * 1.25), n2);
          break;
        }
      }

      const cr = clampByte(r);
      const cg = clampByte(g);
      const cb = clampByte(b);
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
