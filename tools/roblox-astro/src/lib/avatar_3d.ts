/**
 * Zero-dependency WebGL1 Interactive 3D Avatar Renderer (strict TypeScript)
 * with canonical WebGL PNG snapshot rendering for 2D mode.
 *
 * Features:
 *  - Articulated R6 (6-part) and R15 (15-part) rigs with subtle idle animation
 *  - Per-part skin colors, height/width/head/depth scales
 *  - Equipped hats, crowns, helmets, valkyries, glasses, shirts, pants, capes/wings, gear
 *  - Pure WebGL1 shader pipeline (hemisphere ambient + directional key + cool rim + soft floor shadow disc)
 *  - Smooth damped drag-to-orbit, scroll-zoom, auto-rotate toggle, 2D/3D toggle, reset
 *  - HiDPI devicePixelRatio sizing via ResizeObserver + leak-free dispose()
 */

import type { AvatarState } from './api';
import {
  STARTER_ACCESSORY_SPECS,
  STARTER_CLOTHING_SPECS,
  getCachedAccessory,
  getCachedClothingTemplate,
  getCachedFaceImage,
  getCachedRobloxMeshes,
  loadAllRobloxBodyMeshes,
  loadClothingTemplate,
  loadRobloxFaceTexture,
  loadStarterAccessory,
  parseRobloxMesh,
} from './roblox_mesh';
import type { ParsedRobloxMesh, RobloxBodyMeshKey } from './roblox_mesh';

/* ============================================================================
 * Public Types
 * ========================================================================== */

export type RenderMode = '3d' | '2d';

export type AccessoryAttachmentName =
  | 'HatAttachment'
  | 'HairAttachment'
  | 'FaceFrontAttachment'
  | 'FaceCenterAttachment'
  | 'NeckAttachment'
  | 'BodyFrontAttachment'
  | 'BodyBackAttachment'
  | 'WaistCenterAttachment'
  | 'WaistFrontAttachment'
  | 'WaistBackAttachment'
  | 'LeftShoulderAttachment'
  | 'RightShoulderAttachment'
  | 'LeftFootAttachment'
  | 'RightFootAttachment'
  | 'RightGripAttachment';

export interface WearingItemInput {
  id?: number;
  itemKey?: string;
  name?: string;
  title?: string;
  category?: string;
  subcategory?: string;
  color?: string;
  attachment?: AccessoryAttachmentName;
  meshId?: string | number;
  textureId?: string | number;
  offset?: Vec3;
  scale?: Vec3;
  rotation?: Vec3;
  layerOrder?: number;
}

export type AvatarPose = 'idle' | 'tpose' | 'apose' | 'walk' | 'run' | 'jump' | 'fall' | 'sit';

export interface Avatar3DOptions {
  rigType?: 'R6' | 'R15';
  pose?: AvatarPose;
  headColor?: string;
  torsoColor?: string;
  leftArmColor?: string;
  rightArmColor?: string;
  leftLegColor?: string;
  rightLegColor?: string;
  bodyColors?: Record<string, string | number | { r?: number; g?: number; b?: number; R?: number; G?: number; B?: number }>;
  heightScale?: number;
  widthScale?: number;
  headScale?: number;
  depthScale?: number;
  proportionScale?: number;
  bodyTypeScale?: number;
  scales?: Record<string, number>;
  wearing?: Array<string | WearingItemInput>;
  faceId?: string | number;
  tshirtId?: string | number;
  autoRotate?: boolean;
  idleAnimation?: boolean;
  initialMode?: RenderMode;
  showControls?: boolean;
  defaultYaw?: number;
  background?: string;
  transparent?: boolean;
  onModeChange?: (mode: RenderMode) => void;
}

export interface Avatar3DHandle {
  update(opts: Partial<Avatar3DOptions>): void;
  setMode(mode: RenderMode): void;
  getMode(): RenderMode;
  setAutoRotate(enabled: boolean): void;
  setPose(pose: AvatarPose): void;
  resetCamera(): void;
  isWebGLSupported(): boolean;
  captureHeadshotDataUrl(size?: number, opts?: { transparent?: boolean; bgTop?: string; bgBottom?: string }): string | null;
  captureFullBodyDataUrl(size?: number, opts?: { transparent?: boolean; bgTop?: string; bgBottom?: string; yaw?: number; pitch?: number }): string | null;
  dispose(): void;
}

/* ============================================================================
 * Shared WebGL1 Math, Color & Primitive Engine (reused by preview_3d.ts)
 * ========================================================================== */

export type Vec3 = [number, number, number];
export type RgbColor = [number, number, number];

export type PrimitiveKind =
  | 'box'
  | 'bevelBox'
  | 'cylinder'
  | 'head'
  | 'sphere'
  | 'cone'
  | 'torus'
  | 'disc'
  | 'quad'
  | 'rbxHead'
  | 'rbxTorso'
  | 'rbxLeftArm'
  | 'rbxRightArm'
  | 'rbxLeftLeg'
  | 'rbxRightLeg';

export interface PartDrawCall {
  primitive: PrimitiveKind;
  pos: Vec3;
  rot?: Vec3;
  scale: Vec3;
  color: RgbColor;
  spec?: number;
  shininess?: number;
  alpha?: number;
  mode?: 0 | 1 | 2 | 3; // 0 = lit plastic/skin-blend, 1 = soft shadow disc, 2 = unlit/emissive, 3 = lit alpha-cutout decal
  useTex?: boolean;
  customPrim?: string;
  texKey?: string;
  matrix?: Float32Array;
}

export interface CameraConfig {
  defaultYaw: number;
  defaultPitch: number;
  defaultDist: number;
  targetY: number;
  minDist: number;
  maxDist: number;
  fovDeg?: number;
}

const BRICK_COLOR_MAP: Record<number, string> = {
  1: '#f2f3f3', // White
  2: '#a1a5a2', // Grey
  3: '#f9e999', // Light yellow
  5: '#d7c59a', // Brick yellow
  6: '#c2dab8', // Light green (Mint)
  9: '#e8bac8', // Light reddish violet
  11: '#80bbdb', // Pastel Blue
  12: '#cb8442', // Light orange brown
  18: '#cc8e69', // Nougat
  21: '#c4281c', // Bright red
  22: '#c470a0', // Med. reddish violet
  23: '#0d69ac', // Bright blue
  24: '#f5cd30', // Bright yellow
  25: '#624732', // Earth orange
  26: '#1b2a35', // Black
  27: '#6d6e6c', // Dark grey
  28: '#287f47', // Dark green
  29: '#a1c48c', // Medium green
  36: '#f3cf9b', // Lig. Yellowich orange
  37: '#4b974b', // Bright green
  38: '#a05f35', // Dark orange
  39: '#c1cade', // Light bluish violet
  40: '#ececec', // Transparent
  41: '#cd544b', // Tr. Red
  42: '#c1dff0', // Tr. Lg blue
  43: '#7bb6e8', // Tr. Blue
  44: '#f7f18d', // Tr. Yellow
  45: '#b4d2e4', // Light blue
  47: '#d9856c', // Tr. Flu. Reddish orange
  48: '#84b68d', // Tr. Green
  49: '#f8f184', // Tr. Flu. Green
  50: '#ece8de', // Phosph. White
  100: '#eec4b6', // Light red
  101: '#da867a', // Medium red
  102: '#6e99ca', // Medium blue
  103: '#c7c1b7', // Light grey
  104: '#6b327c', // Bright violet
  105: '#e29b40', // Br. yellowish orange
  106: '#da8541', // Bright orange
  107: '#008f9c', // Bright bluish green
  108: '#685c43', // Earth yellow
  110: '#435493', // Bright bluish violet
  111: '#bfb7b1', // Tr. Brown
  112: '#6874ac', // Medium bluish violet
  113: '#e5adc8', // Tr. Medi. reddish violet
  115: '#c7d23c', // Med. yellowish green
  116: '#55a5af', // Med. bluish green
  118: '#b7d7d5', // Light bluish green
  119: '#a4bd47', // Br. yellowish green
  120: '#d9e4a7', // Lig. yellowish green
  121: '#e7ac58', // Med. yellowish orange
  123: '#d36f4c', // Br. reddish orange
  124: '#923978', // Bright reddish violet
  125: '#eab892', // Light orange
  126: '#a5a5cb', // Tr. Bright bluish violet
  127: '#dc9095', // Gold
  128: '#ae7a59', // Dark nougat
  131: '#9ca3a8', // Silver
  133: '#d5733d', // Neon orange
  134: '#d8dd56', // Neon green
  135: '#74869d', // Sand blue
  136: '#877c90', // Sand violet
  137: '#e09864', // Medium orange
  138: '#958a73', // Sand yellow
  140: '#203a56', // Earth blue
  141: '#27462d', // Earth green
  143: '#cfe2f7', // Tr. Flu. Blue
  145: '#7988a1', // Sand blue metallic
  146: '#958ea3', // Sand violet metallic
  147: '#938767', // Sand yellow metallic
  148: '#575857', // Dark grey metallic
  149: '#161d32', // Black metallic
  150: '#abadac', // Light grey metallic
  151: '#789082', // Sand green
  153: '#957977', // Sand red
  154: '#7b2e2f', // Dark red
  157: '#fff67b', // Tr. Flu. Yellow
  158: '#e1a4c2', // Tr. Flu. Red
  168: '#756c62', // Gun metallic
  176: '#97695b', // Red flip/flop
  178: '#b48455', // Yellow flip/flop
  179: '#898788', // Silver flip/flop
  180: '#d7a94b', // Curry
  190: '#f9d62e', // Fire Yellow
  191: '#e8ab2d', // Flame yellowish orange
  192: '#694028', // Reddish brown
  193: '#cf6024', // Flame reddish orange
  194: '#a3a2a5', // Medium stone grey
  195: '#4667a4', // Royal blue
  196: '#23478b', // Dark Royal blue
  198: '#8e4285', // Bright reddish lilac
  199: '#635f62', // Dark stone grey
  200: '#828a5d', // Lemon metalic
  208: '#e5e4df', // Light stone grey
  209: '#b08e44', // Dark Curry
  210: '#709578', // Faded green
  211: '#79b5b5', // Turquoise
  212: '#9fc3e9', // Light Royal blue
  213: '#6c81b7', // Medium Royal blue
  216: '#904c2a', // Rust
  217: '#7c5c46', // Brown
  218: '#96709f', // Reddish lilac
  219: '#6b629b', // Lilac
  220: '#a7a9ce', // Light lilac
  221: '#cd6298', // Bright purple
  222: '#e4adc8', // Light purple
  223: '#dc9095', // Light pink
  224: '#f0d5a0', // Light brick yellow
  225: '#ebb87f', // Warm yellowish orange
  226: '#fdea8d', // Cool yellow
  232: '#7dbbdd', // Dove blue
  268: '#342b75', // Medium lilac
  301: '#506d54', // Slates
  302: '#5b5d69', // Teal
  303: '#0010b0', // Deep blue
  304: '#2c651d', // Dark green
  305: '#527cae', // Steel blue
  306: '#335882', // Storm blue
  307: '#102adc', // Lapis
  308: '#3d1585', // Dark indigo
  309: '#348e40', // Camo
  310: '#5b9a4c', // Sea green
  311: '#9fa1ac', // Shamrock
  312: '#592259', // Plum
  313: '#1f801d', // Parsley green
  314: '#9fadc0', // Ghost grey
  315: '#0989cf', // Electric blue
  316: '#7b007b', // Eggplant
  317: '#7c9c6b', // Moss
  318: '#8aab85', // Artichoke
  319: '#b9c4b1', // Sage green
  320: '#cacbd1', // Pastel light blue
  321: '#a75e9b', // Magenta
  322: '#7b2f7b', // Royal purple
  323: '#94be81', // Mint
  324: '#a8bd99', // Pastel green
  325: '#dfdfde', // Lily white
  327: '#970000', // Crimson
  328: '#b1e5a6', // Mint
  329: '#98c2db', // Baby blue
  330: '#ff98dc', // Carnation pink
  331: '#ff5959', // Persimmon
  332: '#750000', // Maroon
  333: '#efb838', // Gold
  334: '#f8d96d', // Daisy orange
  335: '#e7e7ec', // Pearl
  336: '#c7d4e4', // Fog
  337: '#ff9494', // Salmon
  338: '#be6862', // Terra Cotta
  339: '#562424', // Cocoa
  340: '#f1e7c7', // Wheat
  341: '#fef3bb', // Buttermilk
  342: '#e0b2d0', // Mauve
  343: '#d490bd', // Sunrise
  344: '#965555', // Tawny
  345: '#8f4c2a', // Rust
  346: '#d3be96', // Cashmere
  347: '#e2dcbc', // Khaki
  348: '#edeae2', // Lily white
  349: '#e9dada', // Seashell
  350: '#883e3e', // Burgundy
  351: '#bc9b5d', // Cork
  352: '#c7ac78', // Burlap
  353: '#cabfa3', // Beige
  354: '#bbb3b2', // Oyster
  355: '#6c584b', // Pine Cone
  356: '#a0844f', // Fawn brown
  357: '#958988', // Hurricane grey
  358: '#aba89e', // Cloudy grey
  359: '#af9483', // Linen
  360: '#966766', // Copper
  361: '#564236', // Dirt brown
  362: '#7e683f', // Bronze
  363: '#69665c', // Flint
  364: '#5a4c42', // Dark taupe
  365: '#6a3909', // Burnt Sienna
  1001: '#f8f8f8', // Institutional white
  1002: '#cdcdcd', // Mid gray
  1003: '#111111', // Really black
  1004: '#ff0000', // Really red
  1005: '#ffb000', // Deep orange
  1006: '#b480ff', // Alder
  1007: '#a34b4b', // Dusty Rose
  1008: '#c1be42', // Olive
  1009: '#ffff00', // New Yeller
  1010: '#0000ff', // Really blue
  1011: '#002060', // Navy blue
  1012: '#2154b9', // Deep blue
  1013: '#04afec', // Cyan
  1014: '#aa5500', // CGA brown
  1015: '#aa00aa', // Magenta
  1016: '#ff66cc', // Pink
  1017: '#ffaf00', // Deep orange
  1018: '#12eed4', // Teal
  1019: '#00ffff', // Toothpaste
  1020: '#00ff00', // Lime green
  1021: '#3a7d15', // Camo
  1022: '#7f8e64', // Grime
  1023: '#8c5b9f', // Lavender
  1024: '#afddff', // Pastel light blue
  1025: '#ffc9c9', // Pastel orange
  1026: '#b1a7ff', // Pastel violet
  1027: '#9ff3e9', // Pastel blue-green
  1028: '#ccffcc', // Pastel green
  1029: '#ffffcc', // Pastel yellow
  1030: '#ffcc99', // Pastel brown
  1031: '#6225d1', // Royal purple
  1032: '#ff00bf', // Hot pink
};

const BRICK_COLOR_NAME_MAP: Record<string, string> = {
  'white': '#f2f3f3',
  'institutional white': '#f8f8f8',
  'grey': '#a1a5a2',
  'light stone grey': '#e5e4df',
  'medium stone grey': '#a3a2a5',
  'dark stone grey': '#635f62',
  'black': '#1b2a35',
  'really black': '#111111',
  'brick yellow': '#d7c59a',
  'bright yellow': '#f5cd30',
  'cool yellow': '#fdea8d',
  'new yeller': '#ffff00',
  'bright blue': '#0d69ac',
  'medium blue': '#6e99ca',
  'light blue': '#b4d2e4',
  'pastel blue': '#80bbdb',
  'earth blue': '#203a56',
  'navy blue': '#002060',
  'really blue': '#0000ff',
  'bright red': '#c4281c',
  'really red': '#ff0000',
  'crimson': '#970000',
  'maroon': '#750000',
  'bright green': '#4b974b',
  'dark green': '#287f47',
  'earth green': '#27462d',
  'lime green': '#00ff00',
  'sand green': '#789082',
  'sand blue': '#74869d',
  'bright orange': '#da8541',
  'dark orange': '#a05f35',
  'light orange': '#eab892',
  'nougat': '#cc8e69',
  'dark nougat': '#ae7a59',
  'reddish brown': '#694028',
  'brown': '#7c5c46',
  'pastel brown': '#ffcc99',
  'cocoa': '#562424',
  'linen': '#af9483',
  'cashmere': '#d3be96',
  'khaki': '#e2dcbc',
  'bright violet': '#6b327c',
  'royal purple': '#6225d1',
  'hot pink': '#ff00bf',
  'pink': '#ff66cc',
  'cyan': '#04afec',
  'teal': '#12eed4',
  'gold': '#efb838',
};

function clamp(v: number, lo: number, hi: number): number {
  if (!Number.isFinite(v)) {
    return v === Infinity ? hi : lo;
  }
  return v < lo ? lo : v > hi ? hi : v;
}

function finiteOr(v: unknown, fallback: number): number {
  return typeof v === 'number' && Number.isFinite(v) ? v : fallback;
}

export function hashString(key: string): number {
  let h = 2166136261;
  for (let i = 0; i < key.length; i++) {
    h ^= key.charCodeAt(i);
    h = Math.imul(h, 16777619);
  }
  return h >>> 0;
}

export function hslToRgb(hDeg: number, sPct: number, lPct: number): RgbColor {
  const h = (((hDeg % 360) + 360) % 360) / 360;
  const s = clamp(sPct / 100, 0, 1);
  const l = clamp(lPct / 100, 0, 1);
  if (s === 0) return [l, l, l];
  const q = l < 0.5 ? l * (1 + s) : l + s - l * s;
  const p = 2 * l - q;
  const hue2rgb = (t: number): number => {
    let tt = t;
    if (tt < 0) tt += 1;
    if (tt > 1) tt -= 1;
    if (tt < 1 / 6) return p + (q - p) * 6 * tt;
    if (tt < 1 / 2) return q;
    if (tt < 2 / 3) return p + (q - p) * (2 / 3 - tt) * 6;
    return p;
  };
  return [hue2rgb(h + 1 / 3), hue2rgb(h), hue2rgb(h - 1 / 3)];
}

export function hashColorRgb(key: string, sat = 66, light = 48): RgbColor {
  const hue = hashString(key) % 360;
  return hslToRgb(hue, sat, light);
}

export function hashColorCss(key: string, sat = 66, light = 48): string {
  const hue = hashString(key) % 360;
  return `hsl(${hue}, ${sat}%, ${light}%)`;
}

export function parseColorToRgb(
  input:
    | string
    | number
    | { r?: number; g?: number; b?: number; R?: number; G?: number; B?: number }
    | undefined,
  fallback: RgbColor = [0.96, 0.8, 0.19],
): RgbColor {
  if (typeof input === 'number') {
    const mapped = BRICK_COLOR_MAP[input];
    return mapped ? parseColorToRgb(mapped, fallback) : hashColorRgb(`brick:${input}`);
  }
  if (input && typeof input === 'object') {
    const r = input.r ?? input.R;
    const g = input.g ?? input.G;
    const b = input.b ?? input.B;
    if (typeof r === 'number' && typeof g === 'number' && typeof b === 'number' &&
        Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
      const scale = r > 1 || g > 1 || b > 1 ? 1 / 255 : 1;
      return [clamp(r * scale, 0, 1), clamp(g * scale, 0, 1), clamp(b * scale, 0, 1)];
    }
    return fallback;
  }
  if (!input || typeof input !== 'string') return fallback;
  const s = input.trim();

  const namedBrick = BRICK_COLOR_NAME_MAP[s.toLowerCase()];
  if (namedBrick) {
    return parseColorToRgb(namedBrick, fallback);
  }

  if (s.startsWith('#') || /^[0-9a-f]{3}$|^[0-9a-f]{6}$/i.test(s)) {
    const hex = s.startsWith('#') ? s.slice(1) : s;
    if (hex.length === 3) {
      const r = parseInt(hex[0] + hex[0], 16);
      const g = parseInt(hex[1] + hex[1], 16);
      const b = parseInt(hex[2] + hex[2], 16);
      if (!Number.isNaN(r) && !Number.isNaN(g) && !Number.isNaN(b)) {
        return [r / 255, g / 255, b / 255];
      }
    } else if (hex.length >= 6) {
      const r = parseInt(hex.slice(0, 2), 16);
      const g = parseInt(hex.slice(2, 4), 16);
      const b = parseInt(hex.slice(4, 6), 16);
      if (!Number.isNaN(r) && !Number.isNaN(g) && !Number.isNaN(b)) {
        return [r / 255, g / 255, b / 255];
      }
    }
  }

  const rgbMatch = /^rgba?\(\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)/i.exec(s);
  if (rgbMatch) {
    return [
      clamp(Number(rgbMatch[1]) / 255, 0, 1),
      clamp(Number(rgbMatch[2]) / 255, 0, 1),
      clamp(Number(rgbMatch[3]) / 255, 0, 1),
    ];
  }

  const hslMatch = /^hsla?\(\s*([\d.-]+)\s*,\s*([\d.]+)%\s*,\s*([\d.]+)%/i.exec(s);
  if (hslMatch) {
    return hslToRgb(Number(hslMatch[1]), Number(hslMatch[2]), Number(hslMatch[3]));
  }

  return fallback;
}

export function shadeRgb(c: RgbColor, factor: number): RgbColor {
  return [
    clamp(c[0] * factor, 0, 1),
    clamp(c[1] * factor, 0, 1),
    clamp(c[2] * factor, 0, 1),
  ];
}

export function mixRgb(a: RgbColor, b: RgbColor, t: number): RgbColor {
  const k = clamp(t, 0, 1);
  return [
    a[0] + (b[0] - a[0]) * k,
    a[1] + (b[1] - a[1]) * k,
    a[2] + (b[2] - a[2]) * k,
  ];
}

/* ---- Column-major 4x4 & 3x3 Matrix Helpers ---- */

function mat4Perspective(out: Float32Array, fovRad: number, aspect: number, near: number, far: number): void {
  const f = 1.0 / Math.tan(fovRad * 0.5);
  const nf = 1.0 / (near - far);
  out.fill(0);
  out[0] = f / Math.max(aspect, 0.01);
  out[5] = f;
  out[10] = (far + near) * nf;
  out[11] = -1;
  out[14] = 2 * far * near * nf;
}

function mat4LookAt(out: Float32Array, eye: Vec3, target: Vec3, up: Vec3): void {
  let zx = eye[0] - target[0];
  let zy = eye[1] - target[1];
  let zz = eye[2] - target[2];
  let len = Math.hypot(zx, zy, zz) || 1;
  zx /= len;
  zy /= len;
  zz /= len;

  let xx = up[1] * zz - up[2] * zy;
  let xy = up[2] * zx - up[0] * zz;
  let xz = up[0] * zy - up[1] * zx;
  len = Math.hypot(xx, xy, xz) || 1;
  xx /= len;
  xy /= len;
  xz /= len;

  const yx = zy * xz - zz * xy;
  const yy = zz * xx - zx * xz;
  const yz = zx * xy - zy * xx;

  out[0] = xx;
  out[1] = yx;
  out[2] = zx;
  out[3] = 0;
  out[4] = xy;
  out[5] = yy;
  out[6] = zy;
  out[7] = 0;
  out[8] = xz;
  out[9] = yz;
  out[10] = zz;
  out[11] = 0;
  out[12] = -(xx * eye[0] + xy * eye[1] + xz * eye[2]);
  out[13] = -(yx * eye[0] + yy * eye[1] + yz * eye[2]);
  out[14] = -(zx * eye[0] + zy * eye[1] + zz * eye[2]);
  out[15] = 1;
}

function mat4Multiply(out: Float32Array, a: Float32Array, b: Float32Array): void {
  for (let col = 0; col < 4; col++) {
    const b0 = b[col * 4];
    const b1 = b[col * 4 + 1];
    const b2 = b[col * 4 + 2];
    const b3 = b[col * 4 + 3];
    out[col * 4] = a[0] * b0 + a[4] * b1 + a[8] * b2 + a[12] * b3;
    out[col * 4 + 1] = a[1] * b0 + a[5] * b1 + a[9] * b2 + a[13] * b3;
    out[col * 4 + 2] = a[2] * b0 + a[6] * b1 + a[10] * b2 + a[14] * b3;
    out[col * 4 + 3] = a[3] * b0 + a[7] * b1 + a[11] * b2 + a[15] * b3;
  }
}

function mat4ScaleCopy(out: Float32Array, m: Float32Array, sx: number, sy: number, sz: number): Float32Array {
  out[0] = m[0] * sx; out[1] = m[1] * sx; out[2] = m[2] * sx; out[3] = m[3] * sx;
  out[4] = m[4] * sy; out[5] = m[5] * sy; out[6] = m[6] * sy; out[7] = m[7] * sy;
  out[8] = m[8] * sz; out[9] = m[9] * sz; out[10] = m[10] * sz; out[11] = m[11] * sz;
  out[12] = m[12]; out[13] = m[13]; out[14] = m[14]; out[15] = m[15];
  return out;
}

function mat4Child(
  parent: Float32Array,
  pos: Vec3,
  rot: Vec3 | undefined,
  scale: Vec3 = [1, 1, 1],
): Float32Array {
  const local = new Float32Array(16);
  const out = new Float32Array(16);
  mat4Compose(local, pos, rot, scale);
  mat4Multiply(out, parent, local);
  return out;
}

function mat4Motor6D(
  parent: Float32Array,
  c0: Vec3,
  animRot: Vec3,
  c1: Vec3,
  animPos?: Vec3,
): Float32Array {
  const tc0 = new Float32Array(16);
  const tr = new Float32Array(16);
  const tc1 = new Float32Array(16);
  const m1 = new Float32Array(16);
  const m2 = new Float32Array(16);
  const out = new Float32Array(16);

  mat4Compose(
    tc0,
    [c0[0] + (animPos ? animPos[0] : 0), c0[1] + (animPos ? animPos[1] : 0), c0[2] + (animPos ? animPos[2] : 0)],
    undefined,
    [1, 1, 1],
  );
  mat4Compose(tr, [0, 0, 0], animRot, [1, 1, 1]);
  mat4Compose(tc1, [-c1[0], -c1[1], -c1[2]], undefined, [1, 1, 1]);

  mat4Multiply(m1, parent, tc0);
  mat4Multiply(m2, m1, tr);
  mat4Multiply(out, m2, tc1);
  return out;
}

function mat4WithScale(parent: Float32Array, scale: Vec3): Float32Array {
  return mat4ScaleCopy(new Float32Array(16), parent, scale[0], scale[1], scale[2]);
}

function mat4Compose(out: Float32Array, pos: Vec3, rot: Vec3 | undefined, scale: Vec3): void {
  const rx = rot ? rot[0] : 0;
  const ry = rot ? rot[1] : 0;
  const rz = rot ? rot[2] : 0;

  const cx = Math.cos(rx);
  const sx = Math.sin(rx);
  const cy = Math.cos(ry);
  const sy = Math.sin(ry);
  const cz = Math.cos(rz);
  const sz = Math.sin(rz);

  // Rotation order Y * X * Z (natural for character limbs & turntable items)
  const r00 = cy * cz + sy * sx * sz;
  const r10 = cx * sz;
  const r20 = -sy * cz + cy * sx * sz;

  const r01 = -cy * sz + sy * sx * cz;
  const r11 = cx * cz;
  const r21 = sy * sz + cy * sx * cz;

  const r02 = sy * cx;
  const r12 = -sx;
  const r22 = cy * cx;

  out[0] = r00 * scale[0];
  out[1] = r10 * scale[0];
  out[2] = r20 * scale[0];
  out[3] = 0;

  out[4] = r01 * scale[1];
  out[5] = r11 * scale[1];
  out[6] = r21 * scale[1];
  out[7] = 0;

  out[8] = r02 * scale[2];
  out[9] = r12 * scale[2];
  out[10] = r22 * scale[2];
  out[11] = 0;

  out[12] = pos[0];
  out[13] = pos[1];
  out[14] = pos[2];
  out[15] = 1;
}

function mat3NormalFromMat4(out: Float32Array, m: Float32Array): void {
  const a00 = m[0], a01 = m[1], a02 = m[2];
  const a10 = m[4], a11 = m[5], a12 = m[6];
  const a20 = m[8], a21 = m[9], a22 = m[10];

  const b01 = a22 * a11 - a12 * a21;
  const b11 = -a22 * a10 + a12 * a20;
  const b21 = a21 * a10 - a11 * a20;

  let det = a00 * b01 + a01 * b11 + a02 * b21;
  if (Math.abs(det) < 1e-8) {
    out[0] = 1; out[1] = 0; out[2] = 0;
    out[3] = 0; out[4] = 1; out[5] = 0;
    out[6] = 0; out[7] = 0; out[8] = 1;
    return;
  }
  det = 1.0 / det;

  out[0] = b01 * det;
  out[1] = (-a22 * a01 + a02 * a21) * det;
  out[2] = (a12 * a01 - a02 * a11) * det;
  out[3] = b11 * det;
  out[4] = (a22 * a00 - a02 * a20) * det;
  out[5] = (-a12 * a00 + a02 * a10) * det;
  out[6] = b21 * det;
  out[7] = (-a21 * a00 + a01 * a20) * det;
  out[8] = (a11 * a00 - a01 * a10) * det;
}

/* ---- Procedural Unit Geometry Builders ---- */

interface RawGeometry {
  // Interleaved: pos(3), norm(3), uv(2) => stride 8 floats
  vertices: Float32Array;
  indices: Uint16Array;
}

function buildBoxGeometry(): RawGeometry {
  const verts: number[] = [];
  const idx: number[] = [];
  const faces: Array<{ n: Vec3; corners: Vec3[] }> = [
    { n: [0, 0, 1], corners: [[-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [0.5, 0.5, 0.5], [-0.5, 0.5, 0.5]] },
    { n: [0, 0, -1], corners: [[0.5, -0.5, -0.5], [-0.5, -0.5, -0.5], [-0.5, 0.5, -0.5], [0.5, 0.5, -0.5]] },
    { n: [0, 1, 0], corners: [[-0.5, 0.5, 0.5], [0.5, 0.5, 0.5], [0.5, 0.5, -0.5], [-0.5, 0.5, -0.5]] },
    { n: [0, -1, 0], corners: [[-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [0.5, -0.5, 0.5], [-0.5, -0.5, 0.5]] },
    { n: [1, 0, 0], corners: [[0.5, -0.5, 0.5], [0.5, -0.5, -0.5], [0.5, 0.5, -0.5], [0.5, 0.5, 0.5]] },
    { n: [-1, 0, 0], corners: [[-0.5, -0.5, -0.5], [-0.5, -0.5, 0.5], [-0.5, 0.5, 0.5], [-0.5, 0.5, -0.5]] },
  ];
  // Top-to-bottom V coordinates matching UNPACK_FLIP_Y_WEBGL = 0 (consistent with bevelBox & quad)
  const uvs: Array<[number, number]> = [[0, 1], [1, 1], [1, 0], [0, 0]];

  let base = 0;
  for (const f of faces) {
    for (let i = 0; i < 4; i++) {
      const c = f.corners[i];
      verts.push(c[0], c[1], c[2], f.n[0], f.n[1], f.n[2], uvs[i][0], uvs[i][1]);
    }
    idx.push(base, base + 1, base + 2, base, base + 2, base + 3);
    base += 4;
  }
  return { vertices: new Float32Array(verts), indices: new Uint16Array(idx) };
}

function buildBevelBoxGeometry(): RawGeometry {
  // Subtle rounded-normal box: subdivides each face slightly so edges catch specular rim highlights.
  const verts: number[] = [];
  const idx: number[] = [];
  const faces: Array<{ n: Vec3; u: Vec3; v: Vec3 }> = [
    { n: [0, 0, 1], u: [1, 0, 0], v: [0, 1, 0] },
    { n: [0, 0, -1], u: [-1, 0, 0], v: [0, 1, 0] },
    { n: [0, 1, 0], u: [1, 0, 0], v: [0, 0, -1] },
    { n: [0, -1, 0], u: [1, 0, 0], v: [0, 0, 1] },
    { n: [1, 0, 0], u: [0, 0, -1], v: [0, 1, 0] },
    { n: [-1, 0, 0], u: [0, 0, 1], v: [0, 1, 0] },
  ];

  const steps = [-0.5, -0.42, 0.42, 0.5];
  const nGrid = steps.length;
  let base = 0;

  for (const f of faces) {
    for (let iy = 0; iy < nGrid; iy++) {
      for (let ix = 0; ix < nGrid; ix++) {
        const su = steps[ix];
        const sv = steps[iy];
        const edgeU = Math.abs(su) > 0.45 ? Math.sign(su) * 0.22 : 0;
        const edgeV = Math.abs(sv) > 0.45 ? Math.sign(sv) * 0.22 : 0;
        const inset = (edgeU !== 0 || edgeV !== 0) ? 0.96 : 1.0;

        const px = (f.n[0] * 0.5 * inset) + f.u[0] * su + f.v[0] * sv;
        const py = (f.n[1] * 0.5 * inset) + f.u[1] * su + f.v[1] * sv;
        const pz = (f.n[2] * 0.5 * inset) + f.u[2] * su + f.v[2] * sv;

        let nx = f.n[0] + f.u[0] * edgeU + f.v[0] * edgeV;
        let ny = f.n[1] + f.u[1] * edgeU + f.v[1] * edgeV;
        let nz = f.n[2] + f.u[2] * edgeU + f.v[2] * edgeV;
        const nl = Math.hypot(nx, ny, nz) || 1;
        nx /= nl; ny /= nl; nz /= nl;

        verts.push(px, py, pz, nx, ny, nz, su + 0.5, 0.5 - sv);
      }
    }
    for (let iy = 0; iy < nGrid - 1; iy++) {
      for (let ix = 0; ix < nGrid - 1; ix++) {
        const a = base + iy * nGrid + ix;
        const b = a + 1;
        const c = a + nGrid;
        const d = c + 1;
        idx.push(a, b, d, a, d, c);
      }
    }
    base += nGrid * nGrid;
  }
  return { vertices: new Float32Array(verts), indices: new Uint16Array(idx) };
}

function buildLatheGeometry(profile: Array<[number, number, number, number]>, segs: number): RawGeometry {
  // profile entries: [radius, y, normalR, normalY]
  const verts: number[] = [];
  const idx: number[] = [];
  const rings = profile.length;

  for (let r = 0; r < rings; r++) {
    const [rad, y, nr, ny] = profile[r];
    const nLen = Math.hypot(nr, ny) || 1;
    const unr = nr / nLen;
    const uny = ny / nLen;
    const vCoord = r / Math.max(1, rings - 1);

    for (let s = 0; s <= segs; s++) {
      const a = (s / segs) * Math.PI * 2;
      const ca = Math.cos(a);
      const sa = Math.sin(a);
      verts.push(rad * ca, y, rad * sa, unr * ca, uny, unr * sa, s / segs, vCoord);
    }
  }

  const stride = segs + 1;
  for (let r = 0; r < rings - 1; r++) {
    for (let s = 0; s < segs; s++) {
      const a = r * stride + s;
      const b = a + 1;
      const c = a + stride;
      const d = c + 1;
      idx.push(a, c, b, b, c, d);
    }
  }
  return { vertices: new Float32Array(verts), indices: new Uint16Array(idx) };
}

function buildCylinderGeometry(segs = 20): RawGeometry {
  return buildLatheGeometry(
    [
      [0.0, -0.5, 0, -1],
      [0.5, -0.5, 0, -1],
      [0.5, -0.5, 1, 0],
      [0.5, 0.5, 1, 0],
      [0.5, 0.5, 0, 1],
      [0.0, 0.5, 0, 1],
    ],
    segs,
  );
}

function buildRobloxHeadGeometry(segs = 24): RawGeometry {
  // Iconic rounded-cap Roblox cylinder head
  return buildLatheGeometry(
    [
      [0.0, -0.5, 0, -1],
      [0.34, -0.5, 0, -1],
      [0.44, -0.45, 0.55, -0.83],
      [0.5, -0.34, 0.92, -0.38],
      [0.5, 0.34, 0.92, 0.38],
      [0.44, 0.45, 0.55, 0.83],
      [0.34, 0.5, 0, 1],
      [0.0, 0.5, 0, 1],
    ],
    segs,
  );
}

function buildConeGeometry(segs = 20): RawGeometry {
  return buildLatheGeometry(
    [
      [0.0, -0.5, 0, -1],
      [0.5, -0.5, 0, -1],
      [0.5, -0.5, 0.894, 0.447],
      [0.001, 0.5, 0.894, 0.447],
    ],
    segs,
  );
}

function buildSphereGeometry(latSegs = 12, lonSegs = 18): RawGeometry {
  const verts: number[] = [];
  const idx: number[] = [];

  for (let lat = 0; lat <= latSegs; lat++) {
    const theta = (lat / latSegs) * Math.PI;
    const st = Math.sin(theta);
    const ct = Math.cos(theta);
    for (let lon = 0; lon <= lonSegs; lon++) {
      const phi = (lon / lonSegs) * Math.PI * 2;
      const sp = Math.sin(phi);
      const cp = Math.cos(phi);
      const nx = st * cp;
      const ny = ct;
      const nz = st * sp;
      verts.push(nx * 0.5, ny * 0.5, nz * 0.5, nx, ny, nz, lon / lonSegs, lat / latSegs);
    }
  }

  const stride = lonSegs + 1;
  for (let lat = 0; lat < latSegs; lat++) {
    for (let lon = 0; lon < lonSegs; lon++) {
      const a = lat * stride + lon;
      const b = a + 1;
      const c = a + stride;
      const d = c + 1;
      idx.push(a, c, b, b, c, d);
    }
  }
  return { vertices: new Float32Array(verts), indices: new Uint16Array(idx) };
}

function buildTorusGeometry(majorSegs = 24, minorSegs = 10, majorR = 0.5, minorR = 0.14): RawGeometry {
  const verts: number[] = [];
  const idx: number[] = [];

  for (let i = 0; i <= majorSegs; i++) {
    const u = (i / majorSegs) * Math.PI * 2;
    const cu = Math.cos(u);
    const su = Math.sin(u);
    for (let j = 0; j <= minorSegs; j++) {
      const v = (j / minorSegs) * Math.PI * 2;
      const cv = Math.cos(v);
      const sv = Math.sin(v);
      const r = majorR + minorR * cv;
      const px = r * cu;
      const py = minorR * sv;
      const pz = r * su;
      const nx = cv * cu;
      const ny = sv;
      const nz = cv * su;
      verts.push(px, py, pz, nx, ny, nz, i / majorSegs, j / minorSegs);
    }
  }

  const stride = minorSegs + 1;
  for (let i = 0; i < majorSegs; i++) {
    for (let j = 0; j < minorSegs; j++) {
      const a = i * stride + j;
      const b = a + 1;
      const c = a + stride;
      const d = c + 1;
      idx.push(a, c, b, b, c, d);
    }
  }
  return { vertices: new Float32Array(verts), indices: new Uint16Array(idx) };
}

function buildDiscGeometry(): RawGeometry {
  // Quad on XZ plane with UVs [0..1] for soft radial shadow disc shader
  const vertices = new Float32Array([
    -1, 0, -1, 0, 1, 0, 0, 0,
     1, 0, -1, 0, 1, 0, 1, 0,
     1, 0,  1, 0, 1, 0, 1, 1,
    -1, 0,  1, 0, 1, 0, 0, 1,
  ]);
  const indices = new Uint16Array([0, 2, 1, 0, 3, 2]);
  return { vertices, indices };
}

function buildQuadGeometry(): RawGeometry {
  // Front-facing (+Z) unit quad with top-to-bottom UVs matching UNPACK_FLIP_Y_WEBGL = 0
  const vertices = new Float32Array([
    -0.5, -0.5, 0, 0, 0, 1, 0, 1,
     0.5, -0.5, 0, 0, 0, 1, 1, 1,
     0.5,  0.5, 0, 0, 0, 1, 1, 0,
    -0.5,  0.5, 0, 0, 0, 1, 0, 0,
  ]);
  const indices = new Uint16Array([0, 1, 2, 0, 2, 3]);
  return { vertices, indices };
}

/* ---- WebGL1 Shader Sources ---- */

const VERT_SHADER = `
attribute vec3 aPos;
attribute vec3 aNorm;
attribute vec2 aUv;

uniform mat4 uMVP;
uniform mat4 uModel;
uniform mat3 uNormalMat;

varying vec3 vWorldPos;
varying vec3 vNormal;
varying vec2 vUv;

void main() {
  vec4 wp = uModel * vec4(aPos, 1.0);
  vWorldPos = wp.xyz;
  vec3 n = uNormalMat * aNorm;
  vNormal = length(n) > 1e-5 ? normalize(n) : vec3(0.0, 1.0, 0.0);
  vUv = aUv;
  gl_Position = uMVP * vec4(aPos, 1.0);
}
`;

const FRAG_SHADER = `
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif

varying vec3 vWorldPos;
varying vec3 vNormal;
varying vec2 vUv;

uniform vec3 uColor;
uniform vec3 uEyePos;
uniform float uSpec;
uniform float uShininess;
uniform float uAlpha;
uniform float uMode;
uniform float uUseTex;
uniform sampler2D uTex;

void main() {
  if (uMode > 1.5 && uMode < 2.5) {
    // Unlit / emissive accent (eyes, smile, glowing visor/gems)
    gl_FragColor = vec4(uColor, uAlpha);
    return;
  }

  if (uMode > 0.5 && uMode < 1.5) {
    // Soft radial floor shadow disc
    vec2 d = vUv * 2.0 - 1.0;
    float r = length(d);
    float falloff = smoothstep(1.0, 0.06, r);
    float a = falloff * falloff * uAlpha;
    if (a < 0.004) discard;
    gl_FragColor = vec4(uColor, a);
    return;
  }

  vec3 baseColor = uColor;
  float outAlpha = uAlpha;
  if (uMode > 2.5) {
    // Lit alpha-cutout / alpha-blended decal (T-Shirt / ShirtGraphic / layered decals)
    if (uUseTex > 0.5) {
      vec4 tex = texture2D(uTex, vUv);
      outAlpha = uAlpha * tex.a;
      if (outAlpha < 0.01) discard;
      baseColor = tex.rgb * uColor;
    }
  } else if (uUseTex > 0.5) {
    vec4 tex = texture2D(uTex, vUv);
    baseColor = mix(uColor, tex.rgb, tex.a);
  }

  vec3 N = normalize(vNormal);
  vec3 V = normalize(uEyePos - vWorldPos);

  // Studio 3-point hemisphere ambient (bright neutral Roblox 3D Thumbnailer lighting)
  float hemi = N.y * 0.5 + 0.5;
  vec3 skyCol = vec3(0.98, 0.99, 1.0);
  vec3 gndCol = vec3(0.72, 0.75, 0.80);
  vec3 ambient = mix(gndCol, skyCol, hemi) * 0.50;

  // Crisp neutral key light (front-top-right)
  vec3 Lkey = normalize(vec3(0.45, 0.80, 0.68));
  float ndlKey = max(dot(N, Lkey), 0.0);
  float wrapKey = max((dot(N, Lkey) + 0.38) / 1.38, 0.0);
  vec3 keyDiff = vec3(1.0, 0.99, 0.97) * (wrapKey * 0.58);

  // Soft PBR-like plastic sheen (Blinn-Phong + grazing Fresnel env reflection hint)
  vec3 Hkey = normalize(Lkey + V);
  float ndv = max(dot(N, V), 0.0);
  float fresnel = pow(1.0 - ndv, 3.2);
  float specMask = uUseTex > 0.5 ? 0.52 : 0.82;
  float specKey = pow(max(dot(N, Hkey), 0.0), uShininess) * uSpec * ndlKey * specMask;
  vec3 envHint = mix(gndCol, skyCol, reflect(-V, N).y * 0.5 + 0.5) * (fresnel * 0.08 * uSpec);

  // Soft cool rim light (back-left)
  vec3 Lrim = normalize(vec3(-0.72, 0.50, -0.58));
  float ndlRim = max(dot(N, Lrim), 0.0);
  vec3 rimCol = vec3(0.84, 0.90, 1.0);
  vec3 rimLight = rimCol * (ndlRim * 0.18 + fresnel * 0.14);

  // Gentle lower fill so undersides stay clean and never muddy
  vec3 Lfill = normalize(vec3(-0.34, -0.32, 0.88));
  float ndlFill = max(dot(N, Lfill), 0.0) * 0.17;

  vec3 lit = baseColor * (ambient + keyDiff + vec3(ndlFill))
           + rimLight * (0.40 + 0.60 * baseColor)
           + envHint
           + vec3(specKey);
  gl_FragColor = vec4(clamp(lit, 0.0, 1.0), outAlpha);
}
`;

/* ---- Reusable WebGL1 Stage + Orbit Controller ---- */

interface GpuPrimitive {
  vbo: WebGLBuffer;
  ibo: WebGLBuffer;
  count: number;
}

export interface StageOptions {
  container: HTMLElement;
  camera: CameraConfig;
  initialMode?: RenderMode;
  autoRotate?: boolean;
  showControls?: boolean;
  background?: string;
  transparent?: boolean;
  badgeText?: string;
  onModeChange?: (mode: RenderMode) => void;
  getDrawCalls: (timeSec: number) => PartDrawCall[];
  render2D?: (canvas: HTMLCanvasElement) => void;
}

export interface StageController {
  setMode(mode: RenderMode): void;
  getMode(): RenderMode;
  setAutoRotate(enabled: boolean): void;
  setBadge(text: string): void;
  setBackground(background: string | undefined, transparent?: boolean): void;
  resetCamera(): void;
  requestRender(): void;
  isWebGLSupported(): boolean;
  captureSnapshotDataUrl(opts: {
    size?: number;
    yaw: number;
    pitch: number;
    dist: number;
    targetY: number;
    timeSec?: number;
    transparent?: boolean;
    bgTop?: string;
    bgBottom?: string;
  }): string | null;
  hasFaceTexture(): boolean;
  hasMesh(key: RobloxBodyMeshKey): boolean;
  hasCustomPrim(key: string): boolean;
  hasCustomTex(key: string): boolean;
  ensureAccessoryLoaded(assetId: string): void;
  ensureCustomAccessoryLoaded(assetId: string, meshId?: string, textureId?: string): void;
  ensureClothingLoaded(assetId: string, kind?: 'shirt' | 'pants'): void;
  ensureCompositeTorsoLoaded(shirtId: string, pantsId: string): void;
  ensureFaceDecalLoaded(assetId: string): void;
  ensureTShirtLoaded(assetId: string): void;
  ensureBodyPartMeshLoaded(slot: RobloxBodyMeshKey, assetId: string): void;
  clearAccessories(): void;
  syncCachedAssets(): void;
  dispose(): void;
}

const DEFAULT_STUDIO_BG =
  'radial-gradient(circle at 50% 34%, #f7f9fc 0%, #e4e9f2 60%, #cfd7e4 100%)';

export function createInteractiveStage(stageOpts: StageOptions): StageController {
  const { container, camera } = stageOpts;
  const doc: Document | null =
    container?.ownerDocument || (typeof document !== 'undefined' ? document : null);
  const win: (Window & typeof globalThis) | null =
    (doc?.defaultView as (Window & typeof globalThis) | null) ||
    (typeof window !== 'undefined' ? window : null);

  if (!container || !doc) {
    let headlessMode: RenderMode = '2d';
    return {
      setMode(m: RenderMode) {
        headlessMode = m === '3d' ? '2d' : m;
        stageOpts.onModeChange?.(headlessMode);
      },
      getMode: () => headlessMode,
      setAutoRotate() {},
      setBadge() {},
      setBackground() {},
      resetCamera() {},
      requestRender() {},
      isWebGLSupported: () => false,
      captureSnapshotDataUrl: () => null,
      hasFaceTexture: () => false,
      hasMesh: () => false,
      hasCustomPrim: () => false,
      hasCustomTex: () => false,
      ensureAccessoryLoaded() {},
      ensureCustomAccessoryLoaded() {},
      ensureClothingLoaded() {},
      ensureCompositeTorsoLoaded() {},
      ensureFaceDecalLoaded() {},
      ensureTShirtLoaded() {},
      ensureBodyPartMeshLoaded() {},
      clearAccessories() {},
      syncCachedAssets() {},
      dispose() {},
    };
  }

  const getDevicePixelRatio = (): number => {
    const raw = win?.devicePixelRatio ?? (typeof devicePixelRatio === 'number' ? devicePixelRatio : 1);
    return clamp(finiteOr(raw, 1), 1, 2);
  };

  const scheduleFrame = (cb: FrameRequestCallback): number => {
    if (win && typeof win.requestAnimationFrame === 'function') {
      return win.requestAnimationFrame(cb);
    }
    if (typeof requestAnimationFrame === 'function') {
      return requestAnimationFrame(cb);
    }
    return 0;
  };

  const cancelFrame = (id: number): void => {
    if (!id) return;
    if (win && typeof win.cancelAnimationFrame === 'function') {
      win.cancelAnimationFrame(id);
    } else if (typeof cancelAnimationFrame === 'function') {
      cancelAnimationFrame(id);
    }
  };

  // Build isolated root wrapper inside container
  const root = doc.createElement('div');
  root.style.position = 'relative';
  root.style.width = '100%';
  root.style.height = '100%';
  root.style.minHeight = '180px';
  root.style.overflow = 'hidden';
  root.style.borderRadius = 'inherit';
  root.style.background = stageOpts.transparent
    ? 'transparent'
    : stageOpts.background || DEFAULT_STUDIO_BG;
  root.style.userSelect = 'none';
  root.style.touchAction = 'none';
  root.style.fontFamily =
    "'Builder Sans', 'Source Sans Pro', -apple-system, BlinkMacSystemFont, sans-serif";
  root.tabIndex = 0;
  root.setAttribute('role', 'region');
  root.setAttribute('aria-label', 'Interactive 3D preview');

  const glCanvas = doc.createElement('canvas');
  glCanvas.style.position = 'absolute';
  glCanvas.style.inset = '0';
  glCanvas.style.width = '100%';
  glCanvas.style.height = '100%';
  glCanvas.style.display = 'block';
  glCanvas.style.background = 'transparent';
  glCanvas.style.cursor = 'grab';

  const snapshotImg = doc.createElement('img');
  snapshotImg.alt = 'Avatar 2D snapshot';
  snapshotImg.src = 'data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7';
  snapshotImg.draggable = false;
  snapshotImg.style.position = 'absolute';
  snapshotImg.style.inset = '0';
  snapshotImg.style.width = '100%';
  snapshotImg.style.height = '100%';
  snapshotImg.style.objectFit = 'contain';
  snapshotImg.style.background = 'transparent';
  snapshotImg.style.display = 'none';
  snapshotImg.style.pointerEvents = 'none';

  root.appendChild(glCanvas);
  root.appendChild(snapshotImg);

  // Single authentic Roblox bottom-right 2D/3D toggle button (no invented pills)
  const showControls = stageOpts.showControls !== false;
  const controlsBar = doc.createElement('div');
  controlsBar.style.position = 'absolute';
  controlsBar.style.right = '12px';
  controlsBar.style.bottom = '12px';
  controlsBar.style.display = 'flex';
  controlsBar.style.zIndex = '2';

  const modeBtn = doc.createElement('button');
  modeBtn.type = 'button';
  modeBtn.textContent = '2D';
  modeBtn.title = 'Switch between 3D and 2D view';
  modeBtn.className = 'enable-three-dee';
  modeBtn.style.height = '32px';
  modeBtn.style.minWidth = '44px';
  modeBtn.style.padding = '0 10px';
  modeBtn.style.border = '1px solid rgba(0, 0, 0, 0.16)';
  modeBtn.style.borderRadius = '8px';
  modeBtn.style.background = '#ffffff';
  modeBtn.style.color = '#202227';
  modeBtn.style.fontSize = '13px';
  modeBtn.style.fontWeight = '600';
  modeBtn.style.lineHeight = '1';
  modeBtn.style.cursor = 'pointer';
  modeBtn.style.boxShadow = '0 1px 3px rgba(0, 0, 0, 0.08)';
  modeBtn.style.transition = 'background 120ms ease, border-color 120ms ease';

  controlsBar.appendChild(modeBtn);

  if (showControls) {
    root.appendChild(controlsBar);
  }

  if (typeof container.replaceChildren === 'function') {
    container.replaceChildren(root);
  } else {
    while (container.firstChild) container.removeChild(container.firstChild);
    container.appendChild(root);
  }

  /* ---- WebGL1 Initialization ---- */

  let gl: WebGLRenderingContext | null = null;
  let program: WebGLProgram | null = null;
  let primitives: Partial<Record<PrimitiveKind, GpuPrimitive>> | null = null;
  const customPrimitives = new Map<string, GpuPrimitive>();
  const customTextures = new Map<string, WebGLTexture>();
  const pendingAssets = new Set<string>();
  let faceTex: WebGLTexture | null = null;
  let faceTexReady = false;
  let fallbackTex: WebGLTexture | null = null;
  let aPosLoc = -1;
  let aNormLoc = -1;
  let aUvLoc = -1;
  let uMVPLoc: WebGLUniformLocation | null = null;
  let uModelLoc: WebGLUniformLocation | null = null;
  let uNormalMatLoc: WebGLUniformLocation | null = null;
  let uColorLoc: WebGLUniformLocation | null = null;
  let uEyePosLoc: WebGLUniformLocation | null = null;
  let uSpecLoc: WebGLUniformLocation | null = null;
  let uShininessLoc: WebGLUniformLocation | null = null;
  let uAlphaLoc: WebGLUniformLocation | null = null;
  let uModeLoc: WebGLUniformLocation | null = null;
  let uUseTexLoc: WebGLUniformLocation | null = null;
  let uTexLoc: WebGLUniformLocation | null = null;
  let webglAvailable = false;

  const RBX_PRIM_BY_KEY: Record<RobloxBodyMeshKey, PrimitiveKind> = {
    head: 'rbxHead',
    torso: 'rbxTorso',
    leftArm: 'rbxLeftArm',
    rightArm: 'rbxRightArm',
    leftLeg: 'rbxLeftLeg',
    rightLeg: 'rbxRightLeg',
  };

  const RBX_FALLBACK_KIND: Partial<Record<PrimitiveKind, PrimitiveKind>> = {
    rbxHead: 'head',
    rbxTorso: 'bevelBox',
    rbxLeftArm: 'bevelBox',
    rbxRightArm: 'bevelBox',
    rbxLeftLeg: 'bevelBox',
    rbxRightLeg: 'bevelBox',
  };

  const compileShader = (
    ctx: WebGLRenderingContext,
    type: number,
    src: string,
  ): WebGLShader | null => {
    const sh = ctx.createShader(type);
    if (!sh) return null;
    ctx.shaderSource(sh, src);
    ctx.compileShader(sh);
    if (!ctx.getShaderParameter(sh, ctx.COMPILE_STATUS)) {
      ctx.deleteShader(sh);
      return null;
    }
    return sh;
  };

  const uploadPrimitive = (
    ctx: WebGLRenderingContext,
    geo: { vertices: Float32Array; indices: Uint16Array },
  ): GpuPrimitive | null => {
    if (typeof ctx.isContextLost === 'function' && ctx.isContextLost()) return null;
    const vbo = ctx.createBuffer();
    const ibo = ctx.createBuffer();
    if (!vbo || !ibo) {
      if (vbo) ctx.deleteBuffer(vbo);
      if (ibo) ctx.deleteBuffer(ibo);
      return null;
    }
    ctx.bindBuffer(ctx.ARRAY_BUFFER, vbo);
    ctx.bufferData(ctx.ARRAY_BUFFER, geo.vertices, ctx.STATIC_DRAW);
    ctx.bindBuffer(ctx.ELEMENT_ARRAY_BUFFER, ibo);
    ctx.bufferData(ctx.ELEMENT_ARRAY_BUFFER, geo.indices, ctx.STATIC_DRAW);
    return { vbo, ibo, count: geo.indices.length };
  };

  const uploadRobloxMesh = (
    ctx: WebGLRenderingContext,
    key: RobloxBodyMeshKey,
    mesh: ParsedRobloxMesh,
  ): void => {
    if (!primitives) return;
    const primKind = RBX_PRIM_BY_KEY[key];
    if (primitives[primKind]) return;
    const uploaded = uploadPrimitive(ctx, mesh);
    if (uploaded) primitives[primKind] = uploaded;
  };

  const applyTextureFilters = (ctx: WebGLRenderingContext): void => {
    ctx.texParameteri(ctx.TEXTURE_2D, ctx.TEXTURE_WRAP_S, ctx.CLAMP_TO_EDGE);
    ctx.texParameteri(ctx.TEXTURE_2D, ctx.TEXTURE_WRAP_T, ctx.CLAMP_TO_EDGE);
    ctx.texParameteri(ctx.TEXTURE_2D, ctx.TEXTURE_MIN_FILTER, ctx.LINEAR);
    ctx.texParameteri(ctx.TEXTURE_2D, ctx.TEXTURE_MAG_FILTER, ctx.LINEAR);
    const anisoExt =
      ctx.getExtension('EXT_texture_filter_anisotropic') ||
      ctx.getExtension('WEBKIT_EXT_texture_filter_anisotropic') ||
      ctx.getExtension('MOZ_EXT_texture_filter_anisotropic');
    if (anisoExt) {
      const maxAniso = ctx.getParameter(anisoExt.MAX_TEXTURE_MAX_ANISOTROPY_EXT) as number;
      if (maxAniso > 1) {
        ctx.texParameterf(
          ctx.TEXTURE_2D,
          anisoExt.TEXTURE_MAX_ANISOTROPY_EXT,
          Math.min(4, maxAniso),
        );
      }
    }
  };

  const uploadFaceImage = (ctx: WebGLRenderingContext, img: HTMLImageElement): void => {
    if (faceTexReady) return;
    if (typeof ctx.isContextLost === 'function' && ctx.isContextLost()) return;
    const imgW = img.naturalWidth || img.width || 0;
    const imgH = img.naturalHeight || img.height || 0;
    if (imgW <= 0 || imgH <= 0) return;
    const tex = ctx.createTexture();
    if (!tex) return;
    try {
      ctx.bindTexture(ctx.TEXTURE_2D, tex);
      ctx.pixelStorei(ctx.UNPACK_FLIP_Y_WEBGL, 0);
      applyTextureFilters(ctx);
      ctx.texImage2D(ctx.TEXTURE_2D, 0, ctx.RGBA, ctx.RGBA, ctx.UNSIGNED_BYTE, img);
      faceTex = tex;
      faceTexReady = true;
    } catch {
      ctx.deleteTexture(tex);
    }
  };

  const initWebGL = (): boolean => {
    try {
      const ctx =
        (glCanvas.getContext('webgl', {
          antialias: true,
          alpha: true,
          depth: true,
          premultipliedAlpha: false,
          powerPreference: 'default',
        }) as WebGLRenderingContext | null) ||
        (glCanvas.getContext('experimental-webgl', {
          antialias: true,
          alpha: true,
          depth: true,
          premultipliedAlpha: false,
        }) as WebGLRenderingContext | null);

      if (!ctx) return false;

      const vs = compileShader(ctx, ctx.VERTEX_SHADER, VERT_SHADER);
      const fs = compileShader(ctx, ctx.FRAGMENT_SHADER, FRAG_SHADER);
      if (!vs || !fs) {
        if (vs) ctx.deleteShader(vs);
        if (fs) ctx.deleteShader(fs);
        return false;
      }

      const prog = ctx.createProgram();
      if (!prog) {
        ctx.deleteShader(vs);
        ctx.deleteShader(fs);
        return false;
      }
      ctx.attachShader(prog, vs);
      ctx.attachShader(prog, fs);
      ctx.linkProgram(prog);
      ctx.deleteShader(vs);
      ctx.deleteShader(fs);

      if (!ctx.getProgramParameter(prog, ctx.LINK_STATUS)) {
        ctx.deleteProgram(prog);
        return false;
      }

      const box = uploadPrimitive(ctx, buildBoxGeometry());
      const bevelBox = uploadPrimitive(ctx, buildBevelBoxGeometry());
      const cylinder = uploadPrimitive(ctx, buildCylinderGeometry());
      const head = uploadPrimitive(ctx, buildRobloxHeadGeometry());
      const sphere = uploadPrimitive(ctx, buildSphereGeometry());
      const cone = uploadPrimitive(ctx, buildConeGeometry());
      const torus = uploadPrimitive(ctx, buildTorusGeometry());
      const disc = uploadPrimitive(ctx, buildDiscGeometry());
      const quad = uploadPrimitive(ctx, buildQuadGeometry());

      if (!box || !bevelBox || !cylinder || !head || !sphere || !cone || !torus || !disc || !quad) {
        const list = [box, bevelBox, cylinder, head, sphere, cone, torus, disc, quad];
        for (const p of list) {
          if (p) {
            ctx.deleteBuffer(p.vbo);
            ctx.deleteBuffer(p.ibo);
          }
        }
        ctx.deleteProgram(prog);
        return false;
      }

      gl = ctx;
      program = prog;
      primitives = { box, bevelBox, cylinder, head, sphere, cone, torus, disc, quad };

      aPosLoc = ctx.getAttribLocation(prog, 'aPos');
      aNormLoc = ctx.getAttribLocation(prog, 'aNorm');
      aUvLoc = ctx.getAttribLocation(prog, 'aUv');

      uMVPLoc = ctx.getUniformLocation(prog, 'uMVP');
      uModelLoc = ctx.getUniformLocation(prog, 'uModel');
      uNormalMatLoc = ctx.getUniformLocation(prog, 'uNormalMat');
      uColorLoc = ctx.getUniformLocation(prog, 'uColor');
      uEyePosLoc = ctx.getUniformLocation(prog, 'uEyePos');
      uSpecLoc = ctx.getUniformLocation(prog, 'uSpec');
      uShininessLoc = ctx.getUniformLocation(prog, 'uShininess');
      uAlphaLoc = ctx.getUniformLocation(prog, 'uAlpha');
      uModeLoc = ctx.getUniformLocation(prog, 'uMode');
      uUseTexLoc = ctx.getUniformLocation(prog, 'uUseTex');
      uTexLoc = ctx.getUniformLocation(prog, 'uTex');

      // 1x1 white fallback texture so sampler unit 0 is always complete
      const fbTex = ctx.createTexture();
      if (fbTex) {
        ctx.bindTexture(ctx.TEXTURE_2D, fbTex);
        ctx.texImage2D(
          ctx.TEXTURE_2D,
          0,
          ctx.RGBA,
          1,
          1,
          0,
          ctx.RGBA,
          ctx.UNSIGNED_BYTE,
          new Uint8Array([255, 255, 255, 0]),
        );
        ctx.texParameteri(ctx.TEXTURE_2D, ctx.TEXTURE_WRAP_S, ctx.CLAMP_TO_EDGE);
        ctx.texParameteri(ctx.TEXTURE_2D, ctx.TEXTURE_WRAP_T, ctx.CLAMP_TO_EDGE);
        ctx.texParameteri(ctx.TEXTURE_2D, ctx.TEXTURE_MIN_FILTER, ctx.NEAREST);
        ctx.texParameteri(ctx.TEXTURE_2D, ctx.TEXTURE_MAG_FILTER, ctx.NEAREST);
        fallbackTex = fbTex;
      }

      // Immediately upload any already-memoized Roblox meshes & face texture
      const cachedMeshes = getCachedRobloxMeshes();
      (Object.keys(RBX_PRIM_BY_KEY) as RobloxBodyMeshKey[]).forEach((k) => {
        const m = cachedMeshes[k];
        if (m) uploadRobloxMesh(ctx, k, m);
      });
      const cachedFace = getCachedFaceImage();
      if (cachedFace) uploadFaceImage(ctx, cachedFace);

      ctx.enable(ctx.DEPTH_TEST);
      ctx.depthFunc(ctx.LEQUAL);
      ctx.enable(ctx.CULL_FACE);
      ctx.cullFace(ctx.BACK);
      ctx.enable(ctx.BLEND);
      ctx.blendFunc(ctx.SRC_ALPHA, ctx.ONE_MINUS_SRC_ALPHA);
      ctx.clearColor(0, 0, 0, 0);

      return true;
    } catch {
      return false;
    }
  };

  webglAvailable = initWebGL();

  /* ---- Interactive Orbit State ---- */

  let mode: RenderMode =
    stageOpts.initialMode === '2d' || !webglAvailable ? '2d' : '3d';
  let autoRotate = stageOpts.autoRotate === true;
  let badgeBase = stageOpts.badgeText || '';
  if (badgeBase && root.dataset) root.dataset.rigType = badgeBase;
  let disposed = false;

  const defaultYaw = finiteOr(camera.defaultYaw, 0);
  const defaultPitch = clamp(finiteOr(camera.defaultPitch, 0.09), -0.62, 0.92);
  const minDist = Math.max(0.5, finiteOr(camera.minDist, 3.0));
  const maxDist = Math.max(minDist + 0.5, finiteOr(camera.maxDist, 20.0));
  const defaultDist = clamp(finiteOr(camera.defaultDist, 10.0), minDist, maxDist);
  const defaultTargetY = finiteOr(camera.targetY, 2.5);
  const defaultFovDeg = clamp(finiteOr(camera.fovDeg, 34), 10, 110);

  let yaw = defaultYaw;
  let pitch = defaultPitch;
  let dist = defaultDist;
  let targetYaw = defaultYaw;
  let targetPitch = defaultPitch;
  let targetDist = defaultDist;

  let dragging = false;
  let activePointerId: number | null = null;
  let lastX = 0;
  let lastY = 0;
  const activePointers = new Map<number, { x: number; y: number }>();
  let pinchStartDist = 0;
  let pinchStartCamDist = camera.defaultDist;

  let rafId = 0;
  let lastFrameMs = 0;
  let animTimeSec = 0;
  let cssWidth = 300;
  let cssHeight = 320;

  // Reusable scratch matrices (zero per-frame allocations)
  const projMat = new Float32Array(16);
  const viewMat = new Float32Array(16);
  const vpMat = new Float32Array(16);
  const modelMat = new Float32Array(16);
  const mvpMat = new Float32Array(16);
  const normalMat = new Float32Array(9);

  const syncHud = (): void => {
    modeBtn.textContent = mode === '3d' ? '2D' : '3D';
    modeBtn.disabled = !webglAvailable;
    modeBtn.style.opacity = webglAvailable ? '1' : '0.45';
    modeBtn.title = webglAvailable
      ? `Switch to ${mode === '3d' ? '2D' : '3D'} view`
      : 'WebGL unavailable - 2D fallback active';

    glCanvas.style.display = mode === '3d' ? 'block' : 'none';
    snapshotImg.style.display = mode === '2d' ? 'block' : 'none';
  };

  const updateCanonical2DSnapshot = (): void => {
    if (webglAvailable && gl && program && primitives) {
      const prevW = glCanvas.width;
      const prevH = glCanvas.height;
      const dpr = getDevicePixelRatio();
      const snapW = Math.max(1, Math.round(cssWidth * dpr));
      const snapH = Math.max(1, Math.round(cssHeight * dpr));
      const resized = prevW !== snapW || prevH !== snapH;
      if (resized) {
        glCanvas.width = snapW;
        glCanvas.height = snapH;
      }
      draw3DFrameWithCamera(0, defaultYaw, defaultPitch, defaultDist, defaultTargetY);
      try {
        snapshotImg.src = glCanvas.toDataURL('image/png');
      } catch {
        // ignore
      }
      if (resized) {
        glCanvas.width = prevW;
        glCanvas.height = prevH;
      }
      return;
    }
    if (stageOpts.render2D) {
      const tmp = doc.createElement('canvas');
      tmp.width = Math.max(1, glCanvas.width || cssWidth);
      tmp.height = Math.max(1, glCanvas.height || cssHeight);
      stageOpts.render2D(tmp);
      try {
        snapshotImg.src = tmp.toDataURL('image/png');
      } catch {
        // ignore
      }
    }
  };

  const resizeCanvases = (): void => {
    const rect = root.getBoundingClientRect();
    cssWidth = Math.max(1, Math.round(rect.width || container.clientWidth || 300));
    cssHeight = Math.max(1, Math.round(rect.height || container.clientHeight || 320));
    const dpr = getDevicePixelRatio();
    const pw = Math.max(1, Math.round(cssWidth * dpr));
    const ph = Math.max(1, Math.round(cssHeight * dpr));

    if (glCanvas.width !== pw || glCanvas.height !== ph) {
      glCanvas.width = pw;
      glCanvas.height = ph;
    }
    if (mode === '2d') {
      updateCanonical2DSnapshot();
    }
  };

  const draw3DFrameWithCamera = (
    timeSec: number,
    camYaw: number,
    camPitch: number,
    camDist: number,
    camTargetY: number,
  ): void => {
    if (!gl || !program || !primitives) return;
    const ctx = gl;
    if (typeof ctx.isContextLost === 'function' && ctx.isContextLost()) return;

    const w = glCanvas.width;
    const h = glCanvas.height;
    if (w <= 0 || h <= 0) return;

    ctx.viewport(0, 0, w, h);
    ctx.clearColor(0, 0, 0, 0);
    ctx.clear(ctx.COLOR_BUFFER_BIT | ctx.DEPTH_BUFFER_BIT);
    ctx.useProgram(program);

    const aspect = w / h;
    const fovRad = (defaultFovDeg * Math.PI) / 180;
    mat4Perspective(projMat, fovRad, aspect, 0.1, 60.0);

    const cp = Math.cos(camPitch);
    const sp = Math.sin(camPitch);
    const eye: Vec3 = [
      Math.sin(camYaw) * cp * camDist,
      camTargetY + sp * camDist,
      Math.cos(camYaw) * cp * camDist,
    ];
    mat4LookAt(viewMat, eye, [0, camTargetY, 0], [0, 1, 0]);
    mat4Multiply(vpMat, projMat, viewMat);

    ctx.uniform3f(uEyePosLoc, eye[0], eye[1], eye[2]);
    ctx.activeTexture(ctx.TEXTURE0);
    let activeTex: WebGLTexture | null = faceTexReady && faceTex ? faceTex : fallbackTex;
    ctx.bindTexture(ctx.TEXTURE_2D, activeTex);
    ctx.uniform1i(uTexLoc, 0);

    const calls = stageOpts.getDrawCalls(timeSec);
    // Draw opaque geometry first, then transparent (shadow disc / translucent accents)
    let boundKey: string | null = null;
    const strideBytes = 8 * 4;

    const drawPass = (transparentPass: boolean): void => {
      ctx.depthMask(!transparentPass);
      for (let i = 0; i < calls.length; i++) {
        const c = calls[i];
        const alpha = c.alpha ?? 1.0;
        const isTransparent = alpha < 0.999 || c.mode === 1 || c.mode === 3;
        if (isTransparent !== transparentPass) continue;

        if (c.mode === 1 || c.mode === 3) {
          ctx.disable(ctx.CULL_FACE);
        } else {
          ctx.enable(ctx.CULL_FACE);
        }

        let prim: GpuPrimitive | undefined;
        let primKey: string;
        if (c.customPrim) {
          prim = customPrimitives.get(c.customPrim);
          if (!prim) continue;
          primKey = `custom:${c.customPrim}`;
        } else {
          const resolvedKind = primitives![c.primitive]
            ? c.primitive
            : RBX_FALLBACK_KIND[c.primitive] || 'box';
          prim = primitives![resolvedKind];
          if (!prim) continue;
          primKey = resolvedKind;
        }

        if (boundKey !== primKey) {
          ctx.bindBuffer(ctx.ARRAY_BUFFER, prim.vbo);
          ctx.bindBuffer(ctx.ELEMENT_ARRAY_BUFFER, prim.ibo);
          if (aPosLoc >= 0) {
            ctx.enableVertexAttribArray(aPosLoc);
            ctx.vertexAttribPointer(aPosLoc, 3, ctx.FLOAT, false, strideBytes, 0);
          }
          if (aNormLoc >= 0) {
            ctx.enableVertexAttribArray(aNormLoc);
            ctx.vertexAttribPointer(aNormLoc, 3, ctx.FLOAT, false, strideBytes, 3 * 4);
          }
          if (aUvLoc >= 0) {
            ctx.enableVertexAttribArray(aUvLoc);
            ctx.vertexAttribPointer(aUvLoc, 2, ctx.FLOAT, false, strideBytes, 6 * 4);
          }
          boundKey = primKey;
        }

        let desiredTex: WebGLTexture | null = fallbackTex;
        let useTexFlag = 0.0;
        if (c.texKey) {
          const ct = customTextures.get(c.texKey);
          if (ct) {
            desiredTex = ct;
            useTexFlag = 1.0;
          }
        } else if (c.useTex && faceTexReady && faceTex) {
          desiredTex = faceTex;
          useTexFlag = 1.0;
        }
        if (desiredTex !== activeTex) {
          ctx.bindTexture(ctx.TEXTURE_2D, desiredTex);
          activeTex = desiredTex;
        }

        if (c.matrix) {
          modelMat.set(c.matrix);
        } else {
          mat4Compose(modelMat, c.pos, c.rot, c.scale);
        }
        mat4Multiply(mvpMat, vpMat, modelMat);
        mat3NormalFromMat4(normalMat, modelMat);

        ctx.uniformMatrix4fv(uModelLoc, false, modelMat);
        ctx.uniformMatrix4fv(uMVPLoc, false, mvpMat);
        ctx.uniformMatrix3fv(uNormalMatLoc, false, normalMat);
        ctx.uniform3f(uColorLoc, c.color[0], c.color[1], c.color[2]);
        ctx.uniform1f(uSpecLoc, c.spec ?? 0.34);
        ctx.uniform1f(uShininessLoc, c.shininess ?? 36.0);
        ctx.uniform1f(uAlphaLoc, alpha);
        ctx.uniform1f(uModeLoc, c.mode ?? 0);
        ctx.uniform1f(uUseTexLoc, useTexFlag);

        ctx.drawElements(ctx.TRIANGLES, prim.count, ctx.UNSIGNED_SHORT, 0);
      }
    };

    drawPass(false);
    drawPass(true);
    ctx.depthMask(true);
    ctx.enable(ctx.CULL_FACE);
  };

  const draw3DFrame = (timeSec: number): void => {
    if (mode !== '3d') return;
    draw3DFrameWithCamera(timeSec, yaw, pitch, dist, defaultTargetY);
  };

  const tick = (nowMs: number): void => {
    if (disposed || mode !== '3d') {
      rafId = 0;
      return;
    }
    const safeNow = Number.isFinite(nowMs) ? nowMs : lastFrameMs + 16;
    const dt =
      lastFrameMs > 0 ? clamp((safeNow - lastFrameMs) / 1000, 0.001, 0.05) : 0.016;
    lastFrameMs = safeNow;
    animTimeSec += dt;

    if (autoRotate && !dragging) {
      targetYaw += dt * 0.48;
    }

    const damp = 1 - Math.exp(-dt * 12);
    yaw += (targetYaw - yaw) * damp;
    pitch += (targetPitch - pitch) * damp;
    dist += (targetDist - dist) * damp;

    draw3DFrame(animTimeSec);
    rafId = scheduleFrame(tick);
  };

  const startLoop = (): void => {
    if (disposed || mode !== '3d' || rafId !== 0) return;
    lastFrameMs = 0;
    rafId = scheduleFrame(tick);
  };

  const stopLoop = (): void => {
    if (rafId !== 0) {
      cancelFrame(rafId);
      rafId = 0;
    }
  };

  /* ---- Event Handlers ---- */

  const onPointerDown = (e: PointerEvent): void => {
    if (mode !== '3d' || e.button !== 0) return;
    activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
    if (activePointers.size === 2) {
      const pts = Array.from(activePointers.values());
      pinchStartDist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y);
      pinchStartCamDist = targetDist;
      dragging = false;
      activePointerId = null;
      glCanvas.style.cursor = 'grab';
    } else if (activePointers.size === 1) {
      dragging = true;
      activePointerId = e.pointerId;
      lastX = e.clientX;
      lastY = e.clientY;
      glCanvas.style.cursor = 'grabbing';
    }
    try {
      glCanvas.setPointerCapture(e.pointerId);
    } catch {
      // Ignore synthetic events without active pointer
    }
  };

  const onPointerMove = (e: PointerEvent): void => {
    if (activePointers.has(e.pointerId)) {
      activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
      if (activePointers.size === 2 && pinchStartDist > 4) {
        const pts = Array.from(activePointers.values());
        const curDist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y);
        if (Number.isFinite(curDist) && curDist > 4) {
          targetDist = clamp(
            pinchStartCamDist * (pinchStartDist / curDist),
            minDist,
            maxDist,
          );
        }
        return;
      }
    }
    if (!dragging || activePointerId !== e.pointerId) return;
    const dx = e.clientX - lastX;
    const dy = e.clientY - lastY;
    if (!Number.isFinite(dx) || !Number.isFinite(dy)) return;
    lastX = e.clientX;
    lastY = e.clientY;
    targetYaw -= dx * 0.011;
    targetPitch = clamp(targetPitch + dy * 0.0085, -0.62, 0.92);
  };

  const onPointerUp = (e: PointerEvent): void => {
    activePointers.delete(e.pointerId);
    if (activePointers.size < 2) {
      pinchStartDist = 0;
    }
    if (activePointerId === e.pointerId) {
      dragging = false;
      activePointerId = null;
      glCanvas.style.cursor = 'grab';
    }
    try {
      if (glCanvas.hasPointerCapture(e.pointerId)) {
        glCanvas.releasePointerCapture(e.pointerId);
      }
    } catch {
      // Ignore
    }
  };

  const onVisibilityChange = (): void => {
    if (disposed || mode !== '3d') return;
    if (doc.visibilityState === 'hidden') {
      stopLoop();
    } else {
      startLoop();
    }
  };

  const onWheel = (e: WheelEvent): void => {
    if (mode !== '3d') return;
    if (!Number.isFinite(e.deltaY) || e.deltaY === 0) return;
    e.preventDefault();
    const factor = e.deltaY > 0 ? 1.08 : 0.92;
    targetDist = clamp(targetDist * factor, minDist, maxDist);
  };

  const onDblClick = (): void => {
    if (mode !== '3d') return;
    resetCamera();
  };

  const onKeyDown = (e: KeyboardEvent): void => {
    if (mode !== '3d' || e.ctrlKey || e.metaKey || e.altKey) return;
    if (e.key === 'ArrowLeft') {
      targetYaw -= 0.25;
    } else if (e.key === 'ArrowRight') {
      targetYaw += 0.25;
    } else if (e.key === 'ArrowUp') {
      targetPitch = clamp(targetPitch + 0.14, -0.62, 0.92);
    } else if (e.key === 'ArrowDown') {
      targetPitch = clamp(targetPitch - 0.14, -0.62, 0.92);
    } else if (e.key === '+' || e.key === '=') {
      targetDist = clamp(targetDist * 0.9, minDist, maxDist);
    } else if (e.key === '-') {
      targetDist = clamp(targetDist * 1.1, minDist, maxDist);
    } else if (e.key === 'r' || e.key === 'R') {
      resetCamera();
    } else {
      return;
    }
    e.preventDefault();
  };

  let restoreTo3DOnContextRestored = false;

  const onContextLost = (e: Event): void => {
    e.preventDefault();
    stopLoop();
    restoreTo3DOnContextRestored = mode === '3d';
    webglAvailable = false;
    // Clear invalidated GPU handles without calling gl.delete* on a lost context
    gl = null;
    program = null;
    primitives = null;
    faceTex = null;
    faceTexReady = false;
    fallbackTex = null;
    customPrimitives.clear();
    customTextures.clear();
    pendingAssets.clear();
    setMode('2d');
  };

  const onContextRestored = (): void => {
    if (disposed) return;
    webglAvailable = initWebGL();
    if (!webglAvailable) return;
    if (restoreTo3DOnContextRestored) {
      restoreTo3DOnContextRestored = false;
      setMode('3d');
    } else {
      syncHud();
      updateCanonical2DSnapshot();
    }
  };

  const onModeBtnClick = (): void => {
    if (!webglAvailable) return;
    restoreTo3DOnContextRestored = false;
    setMode(mode === '3d' ? '2d' : '3d');
  };

  const setMode = (next: RenderMode): void => {
    const resolved: RenderMode = next === '3d' && webglAvailable ? '3d' : '2d';
    mode = resolved;
    syncHud();
    if (mode === '3d') {
      resizeCanvases();
      startLoop();
    } else {
      stopLoop();
      resizeCanvases();
      updateCanonical2DSnapshot();
    }
    stageOpts.onModeChange?.(mode);
  };

  const setAutoRotate = (enabled: boolean): void => {
    autoRotate = enabled;
    syncHud();
  };

  const resetCamera = (): void => {
    targetYaw = defaultYaw;
    targetPitch = defaultPitch;
    targetDist = defaultDist;
  };

  glCanvas.addEventListener('pointerdown', onPointerDown);
  glCanvas.addEventListener('pointermove', onPointerMove);
  glCanvas.addEventListener('pointerup', onPointerUp);
  glCanvas.addEventListener('pointercancel', onPointerUp);
  glCanvas.addEventListener('wheel', onWheel, { passive: false });
  glCanvas.addEventListener('dblclick', onDblClick);
  glCanvas.addEventListener('webglcontextlost', onContextLost);
  glCanvas.addEventListener('webglcontextrestored', onContextRestored);
  root.addEventListener('keydown', onKeyDown);
  modeBtn.addEventListener('click', onModeBtnClick);
  if (typeof doc.addEventListener === 'function') {
    doc.addEventListener('visibilitychange', onVisibilityChange);
  }

  let resizeObserver: ResizeObserver | null = null;
  const onWindowResize = (): void => resizeCanvases();
  const RO = win?.ResizeObserver ?? (typeof ResizeObserver !== 'undefined' ? ResizeObserver : null);
  if (RO) {
    resizeObserver = new RO(() => resizeCanvases());
    resizeObserver.observe(root);
  } else if (win) {
    win.addEventListener('resize', onWindowResize);
  }

  // Watch HiDPI devicePixelRatio changes (monitor move / browser zoom)
  let dprMediaQuery: MediaQueryList | null = null;
  const detachDprWatcher = (): void => {
    if (!dprMediaQuery) return;
    if (typeof dprMediaQuery.removeEventListener === 'function') {
      dprMediaQuery.removeEventListener('change', onDprChange);
    } else if (typeof dprMediaQuery.removeListener === 'function') {
      dprMediaQuery.removeListener(onDprChange);
    }
    dprMediaQuery = null;
  };
  const attachDprWatcher = (): void => {
    detachDprWatcher();
    if (disposed || !win || typeof win.matchMedia !== 'function') return;
    const rawDpr = finiteOr(win.devicePixelRatio, 1);
    try {
      const mq = win.matchMedia(`(resolution: ${rawDpr}dppx)`);
      if (typeof mq.addEventListener === 'function') {
        mq.addEventListener('change', onDprChange);
      } else if (typeof mq.addListener === 'function') {
        mq.addListener(onDprChange);
      }
      dprMediaQuery = mq;
    } catch {
      // ignore unsupported media query environments
    }
  };
  function onDprChange(): void {
    if (disposed) return;
    resizeCanvases();
    attachDprWatcher();
  }
  attachDprWatcher();

  // Initial layout & start
  syncHud();
  resizeCanvases();
  if (mode === '3d') {
    startLoop();
  } else {
    updateCanonical2DSnapshot();
  }

  // Trigger lazy fetch of authentic Roblox body meshes and face decal
  if (webglAvailable) {
    void loadAllRobloxBodyMeshes().then((meshes) => {
      if (disposed || !gl || !primitives) return;
      let updated = false;
      (Object.keys(RBX_PRIM_BY_KEY) as RobloxBodyMeshKey[]).forEach((k) => {
        const m = meshes[k];
        if (m && !primitives![RBX_PRIM_BY_KEY[k]]) {
          uploadRobloxMesh(gl!, k, m);
          updated = true;
        }
      });
      if (updated) {
        if (mode === '3d') draw3DFrame(animTimeSec);
        else updateCanonical2DSnapshot();
      }
    });
    void loadRobloxFaceTexture().then((img) => {
      if (disposed || !gl || !img || faceTexReady) return;
      uploadFaceImage(gl, img);
      if (mode === '3d') draw3DFrame(animTimeSec);
      else updateCanonical2DSnapshot();
    });
  }

  const captureSnapshotDataUrl: StageController['captureSnapshotDataUrl'] = (snap) => {
    const outSize = clamp(Math.round(snap.size ?? 180), 48, 512);
    const out = doc.createElement('canvas');
    out.width = outSize;
    out.height = outSize;
    const ctx2d = out.getContext('2d');
    if (!ctx2d) return null;

    ctx2d.clearRect(0, 0, outSize, outSize);
    if (!snap.transparent && (snap.bgTop || snap.bgBottom)) {
      const grad = ctx2d.createRadialGradient(
        outSize * 0.5,
        outSize * 0.34,
        outSize * 0.08,
        outSize * 0.5,
        outSize * 0.5,
        outSize * 0.72,
      );
      grad.addColorStop(0, snap.bgTop || '#f4f6fa');
      grad.addColorStop(1, snap.bgBottom || '#d3dae6');
      ctx2d.fillStyle = grad;
      ctx2d.fillRect(0, 0, outSize, outSize);
    }

    if (webglAvailable && gl && program && primitives) {
      const prevW = glCanvas.width;
      const prevH = glCanvas.height;
      const resized = prevW !== outSize || prevH !== outSize;
      if (resized) {
        glCanvas.width = outSize;
        glCanvas.height = outSize;
      }
      draw3DFrameWithCamera(
        finiteOr(snap.timeSec, 0),
        finiteOr(snap.yaw, defaultYaw),
        clamp(finiteOr(snap.pitch, defaultPitch), -1.45, 1.45),
        Math.max(0.5, finiteOr(snap.dist, defaultDist)),
        finiteOr(snap.targetY, defaultTargetY),
      );
      ctx2d.drawImage(glCanvas, 0, 0, outSize, outSize);
      if (resized) {
        glCanvas.width = prevW;
        glCanvas.height = prevH;
      }
      if (mode === '3d') {
        draw3DFrame(animTimeSec);
      }
      try {
        return out.toDataURL('image/png');
      } catch {
        return null;
      }
    }

    if (stageOpts.render2D) {
      const temp = doc.createElement('canvas');
      temp.width = outSize;
      temp.height = outSize;
      stageOpts.render2D(temp);
      ctx2d.drawImage(temp, 0, 0, outSize, outSize);
      try {
        return out.toDataURL('image/png');
      } catch {
        return null;
      }
    }
    return null;
  };

  const uploadCanvasOrImageTex = (
    ctx: WebGLRenderingContext,
    key: string,
    src: HTMLImageElement | HTMLCanvasElement,
  ): void => {
    if (customTextures.has(key)) return;
    if (typeof ctx.isContextLost === 'function' && ctx.isContextLost()) return;
    const srcW = 'naturalWidth' in src ? src.naturalWidth || src.width : src.width;
    const srcH = 'naturalHeight' in src ? src.naturalHeight || src.height : src.height;
    if (!srcW || !srcH || srcW <= 0 || srcH <= 0) return;
    const tex = ctx.createTexture();
    if (!tex) return;
    try {
      ctx.bindTexture(ctx.TEXTURE_2D, tex);
      ctx.pixelStorei(ctx.UNPACK_FLIP_Y_WEBGL, 0);
      applyTextureFilters(ctx);
      ctx.texImage2D(ctx.TEXTURE_2D, 0, ctx.RGBA, ctx.RGBA, ctx.UNSIGNED_BYTE, src);
      customTextures.set(key, tex);
    } catch {
      ctx.deleteTexture(tex);
    }
  };

  const ensureAccessoryLoaded = (assetId: string): void => {
    if (!webglAvailable || !gl || !STARTER_ACCESSORY_SPECS[assetId]) return;
    const primKey = `acc:${assetId}`;
    if (customPrimitives.has(primKey)) return;
    const cached = getCachedAccessory(assetId);
    if (cached) {
      const up = uploadPrimitive(gl, cached.mesh);
      if (up) customPrimitives.set(primKey, up);
      if (cached.texture) uploadCanvasOrImageTex(gl, primKey, cached.texture);
      return;
    }
    const pKey = `acc:${assetId}`;
    if (pendingAssets.has(pKey)) return;
    pendingAssets.add(pKey);
    void loadStarterAccessory(assetId).then((loaded) => {
      pendingAssets.delete(pKey);
      if (disposed || !gl || !loaded) return;
      if (!customPrimitives.has(primKey)) {
        const up = uploadPrimitive(gl, loaded.mesh);
        if (up) customPrimitives.set(primKey, up);
      }
      if (loaded.texture) uploadCanvasOrImageTex(gl, primKey, loaded.texture);
      if (mode === '3d') draw3DFrame(animTimeSec);
      else updateCanonical2DSnapshot();
    });
  };

  const ensureClothingLoaded = (assetId: string, kind?: 'shirt' | 'pants'): void => {
    if (!webglAvailable || !gl || !assetId) return;
    const spec = STARTER_CLOTHING_SPECS[assetId];
    const resolvedKind = spec ? spec.kind : kind;
    if (!resolvedKind) return;
    const utKey = `${resolvedKind}:${assetId}:upperTorso`;
    const ltKey = `${resolvedKind}:${assetId}:lowerTorso`;
    const ulKey = `${resolvedKind}:${assetId}:upperLimb`;
    const llKey = `${resolvedKind}:${assetId}:lowerLimb`;
    const ftKey = `${resolvedKind}:${assetId}:foot`;
    if (
      customTextures.has(utKey) &&
      customTextures.has(ltKey) &&
      customTextures.has(ulKey) &&
      customTextures.has(llKey) &&
      customTextures.has(ftKey)
    ) {
      return;
    }
    const cached = spec
      ? getCachedClothingTemplate(assetId)
      : getCachedCustomClothingTemplate(assetId, resolvedKind);
    if (cached) {
      uploadCanvasOrImageTex(gl, utKey, cached.upperTorso);
      uploadCanvasOrImageTex(gl, ltKey, cached.lowerTorso);
      uploadCanvasOrImageTex(gl, ulKey, cached.upperLimb);
      uploadCanvasOrImageTex(gl, llKey, cached.lowerLimb);
      uploadCanvasOrImageTex(gl, ftKey, cached.foot);
      return;
    }
    const pKey = `cloth:${resolvedKind}:${assetId}`;
    if (pendingAssets.has(pKey)) return;
    pendingAssets.add(pKey);
    const loader = spec
      ? loadClothingTemplate(assetId)
      : loadCustomClothingTemplate(assetId, resolvedKind, doc);
    void loader.then((loaded) => {
      pendingAssets.delete(pKey);
      if (disposed || !gl || !loaded) return;
      uploadCanvasOrImageTex(gl, utKey, loaded.upperTorso);
      uploadCanvasOrImageTex(gl, ltKey, loaded.lowerTorso);
      uploadCanvasOrImageTex(gl, ulKey, loaded.upperLimb);
      uploadCanvasOrImageTex(gl, llKey, loaded.lowerLimb);
      uploadCanvasOrImageTex(gl, ftKey, loaded.foot);
      if (mode === '3d') draw3DFrame(animTimeSec);
      else updateCanonical2DSnapshot();
    });
  };

  const ensureCompositeTorsoLoaded = (shirtId: string, pantsId: string): void => {
    if (!webglAvailable || !gl || !shirtId || !pantsId) return;
    const utKey = `comp:torso:${shirtId}:${pantsId}:upperTorso`;
    const ltKey = `comp:torso:${shirtId}:${pantsId}:lowerTorso`;
    if (customTextures.has(utKey) && customTextures.has(ltKey)) return;
    const shirt =
      getCachedClothingTemplate(shirtId) ?? getCachedCustomClothingTemplate(shirtId, 'shirt');
    const pants =
      getCachedClothingTemplate(pantsId) ?? getCachedCustomClothingTemplate(pantsId, 'pants');
    if (!shirt || !pants) return;

    const compositeTwo = (
      bottom: HTMLCanvasElement,
      top: HTMLCanvasElement,
    ): HTMLCanvasElement | null => {
      const w = Math.max(bottom.width || 0, top.width || 0);
      const h = Math.max(bottom.height || 0, top.height || 0);
      if (w <= 0 || h <= 0) return null;
      const c = doc.createElement('canvas');
      c.width = w;
      c.height = h;
      const ctx2d = c.getContext('2d');
      if (!ctx2d) return null;
      ctx2d.clearRect(0, 0, w, h);
      ctx2d.drawImage(bottom, 0, 0, w, h);
      ctx2d.drawImage(top, 0, 0, w, h);
      return c;
    };

    if (!customTextures.has(utKey)) {
      const mergedUt = compositeTwo(pants.upperTorso, shirt.upperTorso);
      if (mergedUt) uploadCanvasOrImageTex(gl, utKey, mergedUt);
    }
    if (!customTextures.has(ltKey)) {
      const mergedLt = compositeTwo(pants.lowerTorso, shirt.lowerTorso);
      if (mergedLt) uploadCanvasOrImageTex(gl, ltKey, mergedLt);
    }
  };

  const ensureAssetImageTexLoaded = (prefix: string, assetId: string): void => {
    if (!webglAvailable || !gl || !assetId) return;
    const texKey = `${prefix}:${assetId}`;
    if (customTextures.has(texKey)) return;
    const cached = getCachedAssetImage(assetId);
    if (cached) {
      uploadCanvasOrImageTex(gl, texKey, cached);
      return;
    }
    if (pendingAssets.has(texKey)) return;
    pendingAssets.add(texKey);
    void loadAssetImage(assetId).then((img) => {
      pendingAssets.delete(texKey);
      if (disposed || !gl || !img) return;
      uploadCanvasOrImageTex(gl, texKey, img);
      if (mode === '3d') draw3DFrame(animTimeSec);
      else updateCanonical2DSnapshot();
    });
  };

  const ensureFaceDecalLoaded = (assetId: string): void => {
    ensureAssetImageTexLoaded('face', assetId);
  };

  const ensureTShirtLoaded = (assetId: string): void => {
    ensureAssetImageTexLoaded('tshirt', assetId);
  };

  const ensureCustomAccessoryLoaded = (
    assetId: string,
    meshId?: string,
    textureId?: string,
  ): void => {
    if (!webglAvailable || !gl || !assetId) return;
    if (STARTER_ACCESSORY_SPECS[assetId]) {
      ensureAccessoryLoaded(assetId);
      return;
    }
    const primKey = `acc:${assetId}`;
    if (customPrimitives.has(primKey) && (!textureId || customTextures.has(primKey))) return;
    const pKey = `customacc:${assetId}:${meshId || ''}:${textureId || ''}`;
    if (pendingAssets.has(pKey)) return;
    pendingAssets.add(pKey);
    void loadCustomAccessoryAssets(assetId, meshId, textureId).then((loaded) => {
      pendingAssets.delete(pKey);
      if (disposed || !gl || !loaded) return;
      if (loaded.mesh && !customPrimitives.has(primKey)) {
        const up = uploadPrimitive(gl, loaded.mesh);
        if (up) customPrimitives.set(primKey, up);
      }
      if (loaded.texture && !customTextures.has(primKey)) {
        uploadCanvasOrImageTex(gl, primKey, loaded.texture);
      }
      if (mode === '3d') draw3DFrame(animTimeSec);
      else updateCanonical2DSnapshot();
    });
  };

  return {
    setMode,
    getMode: () => mode,
    setAutoRotate,
    setBadge(text: string): void {
      badgeBase = text;
      if (root.dataset) {
        if (badgeBase) {
          root.dataset.rigType = badgeBase;
        } else {
          delete root.dataset.rigType;
        }
      }
      syncHud();
    },
    setBackground(background: string | undefined, transparent?: boolean): void {
      if (disposed) return;
      root.style.background = transparent
        ? 'transparent'
        : background || DEFAULT_STUDIO_BG;
    },
    resetCamera,
    requestRender(): void {
      if (disposed) return;
      if (mode === '2d') {
        updateCanonical2DSnapshot();
      } else {
        draw3DFrame(animTimeSec);
      }
    },
    isWebGLSupported: () => webglAvailable,
    captureSnapshotDataUrl,
    hasFaceTexture: () => faceTexReady,
    hasMesh: (key: RobloxBodyMeshKey) => Boolean(primitives && primitives[RBX_PRIM_BY_KEY[key]]),
    hasCustomPrim: (key: string) => customPrimitives.has(key),
    hasCustomTex: (key: string) => customTextures.has(key),
    ensureAccessoryLoaded,
    ensureCustomAccessoryLoaded,
    ensureClothingLoaded,
    ensureCompositeTorsoLoaded,
    ensureFaceDecalLoaded,
    ensureTShirtLoaded,
    ensureBodyPartMeshLoaded(slot: RobloxBodyMeshKey, assetId: string): void {
      if (!webglAvailable || !gl || !assetId) return;
      const primKey = `pkg:${slot}:${assetId}`;
      if (customPrimitives.has(primKey)) return;
      const cached = getCachedBodyPartMesh(assetId);
      if (cached) {
        const up = uploadPrimitive(gl, cached);
        if (up) customPrimitives.set(primKey, up);
        return;
      }
      if (pendingAssets.has(primKey)) return;
      pendingAssets.add(primKey);
      void loadBodyPartMesh(assetId).then((loaded) => {
        pendingAssets.delete(primKey);
        if (disposed || !gl || !loaded) return;
        if (!customPrimitives.has(primKey)) {
          const up = uploadPrimitive(gl, loaded);
          if (up) customPrimitives.set(primKey, up);
        }
        if (mode === '3d') draw3DFrame(animTimeSec);
        else updateCanonical2DSnapshot();
      });
    },
    clearAccessories(): void {
      if (!gl) return;
      const lost = typeof gl.isContextLost === 'function' && gl.isContextLost();
      const accPrimKeys: string[] = [];
      customPrimitives.forEach((p, k) => {
        if (k.startsWith('acc:')) {
          if (!lost) {
            gl!.deleteBuffer(p.vbo);
            gl!.deleteBuffer(p.ibo);
          }
          accPrimKeys.push(k);
        }
      });
      for (const k of accPrimKeys) customPrimitives.delete(k);

      const dynamicTexKeys: string[] = [];
      customTextures.forEach((t, k) => {
        if (
          k.startsWith('acc:') ||
          k.startsWith('face:') ||
          k.startsWith('tshirt:') ||
          k.startsWith('comp:torso:')
        ) {
          if (!lost) gl!.deleteTexture(t);
          dynamicTexKeys.push(k);
        }
      });
      for (const k of dynamicTexKeys) customTextures.delete(k);
    },
    syncCachedAssets(): void {
      if (!gl || !primitives) return;
      const cachedMeshes = getCachedRobloxMeshes();
      (Object.keys(RBX_PRIM_BY_KEY) as RobloxBodyMeshKey[]).forEach((k) => {
        const m = cachedMeshes[k];
        if (m && !primitives![RBX_PRIM_BY_KEY[k]]) {
          uploadRobloxMesh(gl!, k, m);
        }
      });
      const cachedFace = getCachedFaceImage();
      if (cachedFace && !faceTexReady) {
        uploadFaceImage(gl, cachedFace);
      }
    },
    dispose(): void {
      if (disposed) return;
      disposed = true;
      stopLoop();
      if (activePointerId !== null) {
        try {
          if (glCanvas.hasPointerCapture(activePointerId)) {
            glCanvas.releasePointerCapture(activePointerId);
          }
        } catch {
          // ignore
        }
        activePointerId = null;
      }
      for (const pid of activePointers.keys()) {
        try {
          if (glCanvas.hasPointerCapture(pid)) {
            glCanvas.releasePointerCapture(pid);
          }
        } catch {
          // ignore
        }
      }
      activePointers.clear();
      dragging = false;
      pendingAssets.clear();

      if (resizeObserver) {
        resizeObserver.disconnect();
        resizeObserver = null;
      } else if (win) {
        win.removeEventListener('resize', onWindowResize);
      }
      detachDprWatcher();
      if (typeof doc.removeEventListener === 'function') {
        doc.removeEventListener('visibilitychange', onVisibilityChange);
      }

      glCanvas.removeEventListener('pointerdown', onPointerDown);
      glCanvas.removeEventListener('pointermove', onPointerMove);
      glCanvas.removeEventListener('pointerup', onPointerUp);
      glCanvas.removeEventListener('pointercancel', onPointerUp);
      glCanvas.removeEventListener('wheel', onWheel);
      glCanvas.removeEventListener('dblclick', onDblClick);
      glCanvas.removeEventListener('webglcontextlost', onContextLost);
      glCanvas.removeEventListener('webglcontextrestored', onContextRestored);
      root.removeEventListener('keydown', onKeyDown);
      modeBtn.removeEventListener('click', onModeBtnClick);

      if (gl) {
        const lost = typeof gl.isContextLost === 'function' && gl.isContextLost();
        if (!lost) {
          if (primitives) {
            const kinds = Object.keys(primitives) as PrimitiveKind[];
            for (const k of kinds) {
              const p = primitives[k];
              if (p) {
                gl.deleteBuffer(p.vbo);
                gl.deleteBuffer(p.ibo);
              }
            }
          }
          if (faceTex) gl.deleteTexture(faceTex);
          if (fallbackTex) gl.deleteTexture(fallbackTex);
          customPrimitives.forEach((p) => {
            gl!.deleteBuffer(p.vbo);
            gl!.deleteBuffer(p.ibo);
          });
          customTextures.forEach((t) => gl!.deleteTexture(t));
          if (program) gl.deleteProgram(program);
        }
        primitives = null;
        faceTex = null;
        faceTexReady = false;
        fallbackTex = null;
        customPrimitives.clear();
        customTextures.clear();
        program = null;
        gl = null;
      }

      if (root.parentElement === container) {
        container.removeChild(root);
      }
    },
  };
}

/* ============================================================================
 * Avatar Normalization & Articulated R6 / R15 Rig Builder
 * ========================================================================== */

interface NormalizedWearing {
  key: string;
  label: string;
  category: string;
  color: RgbColor;
  attachment?: AccessoryAttachmentName;
  meshId?: string;
  textureId?: string;
  offset?: Vec3;
  scale?: Vec3;
  rotation?: Vec3;
  layerOrder?: number;
}

export interface ResolvedAvatar {
  rigType: 'R6' | 'R15';
  pose: AvatarPose;
  headColor: RgbColor;
  torsoColor: RgbColor;
  leftArmColor: RgbColor;
  rightArmColor: RgbColor;
  leftLegColor: RgbColor;
  rightLegColor: RgbColor;
  headColorCss: string;
  torsoColorCss: string;
  leftArmColorCss: string;
  rightArmColorCss: string;
  leftLegColorCss: string;
  rightLegColorCss: string;
  heightScale: number;
  widthScale: number;
  headScale: number;
  depthScale: number;
  proportionScale: number;
  bodyTypeScale: number;
  faceId: string | null;
  tshirtId: string | null;
  wearing: NormalizedWearing[];
  wearingKeys: string[];
  idleAnimation: boolean;
}

function rgbToHexCss(rgb: RgbColor): string {
  const toHex = (n: number): string =>
    clamp(Math.round(n * 255), 0, 255).toString(16).padStart(2, '0');
  return `#${toHex(rgb[0])}${toHex(rgb[1])}${toHex(rgb[2])}`;
}

function normalizeCssColor(s: string): string {
  const t = s.trim();
  const named = BRICK_COLOR_NAME_MAP[t.toLowerCase()];
  if (named) return named;
  return /^[0-9a-f]{3}$|^[0-9a-f]{6}$/i.test(t) ? `#${t}` : t;
}

function resolveColorField(
  direct: string | undefined,
  bodyColors: Avatar3DOptions['bodyColors'],
  keys: string[],
  fallbackCss: string,
): { css: string; rgb: RgbColor } {
  if (direct && direct.trim()) {
    const rgb = parseColorToRgb(direct);
    return { css: normalizeCssColor(direct), rgb };
  }
  if (bodyColors) {
    for (const k of keys) {
      const val = bodyColors[k];
      if (typeof val === 'string' && val.trim()) {
        return { css: normalizeCssColor(val), rgb: parseColorToRgb(val) };
      }
      if (typeof val === 'number') {
        const mapped = BRICK_COLOR_MAP[val] || hashColorCss(`brick:${val}`);
        return { css: mapped, rgb: parseColorToRgb(val) };
      }
      if (val && typeof val === 'object') {
        const rgb = parseColorToRgb(val);
        return { css: rgbToHexCss(rgb), rgb };
      }
    }
  }
  return { css: fallbackCss, rgb: parseColorToRgb(fallbackCss) };
}

function normalizeWearing(raw: Avatar3DOptions['wearing']): NormalizedWearing[] {
  if (!Array.isArray(raw)) return [];
  const out: NormalizedWearing[] = [];
  for (const entry of raw) {
    if (typeof entry === 'string') {
      const key = entry.trim();
      if (!key) continue;
      out.push({ key, label: key, category: '', color: hashColorRgb(key) });
    } else if (entry && typeof entry === 'object') {
      const key = String(entry.itemKey || entry.name || entry.title || entry.id || '').trim();
      if (!key) continue;
      const label = String(entry.title || entry.name || entry.itemKey || key);
      const category = String(entry.category || entry.subcategory || '');
      const color = entry.color ? parseColorToRgb(entry.color) : hashColorRgb(key);
      out.push({
        key,
        label,
        category,
        color,
        attachment: entry.attachment,
        meshId: entry.meshId !== undefined ? String(entry.meshId) : undefined,
        textureId: entry.textureId !== undefined ? String(entry.textureId) : undefined,
        offset: entry.offset,
        scale: entry.scale,
        rotation: entry.rotation,
        layerOrder: typeof entry.layerOrder === 'number' && Number.isFinite(entry.layerOrder)
          ? entry.layerOrder
          : undefined,
      });
    }
  }
  return out;
}

const VALID_POSES = new Set<AvatarPose>(['idle', 'tpose', 'apose', 'walk', 'run', 'jump', 'fall', 'sit']);

export function resolveAvatar(opts: Avatar3DOptions): ResolvedAvatar {
  const rigType: 'R6' | 'R15' = opts.rigType === 'R6' ? 'R6' : 'R15';
  const pose: AvatarPose = opts.pose && VALID_POSES.has(opts.pose) ? opts.pose : 'idle';
  const bc = opts.bodyColors;
  const sc = opts.scales;

  const head = resolveColorField(
    opts.headColor,
    bc,
    ['headColor', 'headColor3', 'headColorId', 'HeadColor3', 'HeadColor'],
    '#f5cd30',
  );
  const torso = resolveColorField(
    opts.torsoColor,
    bc,
    ['torsoColor', 'torsoColor3', 'torsoColorId', 'TorsoColor3', 'TorsoColor'],
    '#0d69ac',
  );
  const leftArm = resolveColorField(
    opts.leftArmColor,
    bc,
    ['leftArmColor', 'leftArmColor3', 'leftArmColorId', 'LeftArmColor3', 'LeftArmColor'],
    head.css,
  );
  const rightArm = resolveColorField(
    opts.rightArmColor,
    bc,
    ['rightArmColor', 'rightArmColor3', 'rightArmColorId', 'RightArmColor3', 'RightArmColor'],
    head.css,
  );
  const leftLeg = resolveColorField(
    opts.leftLegColor,
    bc,
    ['leftLegColor', 'leftLegColor3', 'leftLegColorId', 'LeftLegColor3', 'LeftLegColor'],
    '#4b974b',
  );
  const rightLeg = resolveColorField(
    opts.rightLegColor,
    bc,
    ['rightLegColor', 'rightLegColor3', 'rightLegColorId', 'RightLegColor3', 'RightLegColor'],
    '#4b974b',
  );

  const heightScale = clamp(finiteOr(opts.heightScale ?? sc?.height, 1.0), 0.85, 1.15);
  const widthScale = clamp(finiteOr(opts.widthScale ?? sc?.width, 1.0), 0.70, 1.15);
  const headScale = clamp(finiteOr(opts.headScale ?? sc?.head, 1.0), 0.75, 1.25);
  const depthScale = clamp(finiteOr(opts.depthScale ?? sc?.depth, 1.0), 0.70, 1.15);
  const proportionScale = clamp(finiteOr(opts.proportionScale ?? sc?.proportion, 0.0), 0.0, 1.0);
  const bodyTypeScale = clamp(finiteOr(opts.bodyTypeScale ?? sc?.bodyType, 0.0), 0.0, 1.0);
  const faceId =
    opts.faceId !== undefined && opts.faceId !== null && String(opts.faceId).trim() !== ''
      ? String(opts.faceId).trim()
      : null;
  const tshirtId =
    opts.tshirtId !== undefined && opts.tshirtId !== null && String(opts.tshirtId).trim() !== ''
      ? String(opts.tshirtId).trim()
      : null;

  const wearing = normalizeWearing(opts.wearing);

  return {
    rigType,
    pose,
    headColor: head.rgb,
    torsoColor: torso.rgb,
    leftArmColor: leftArm.rgb,
    rightArmColor: rightArm.rgb,
    leftLegColor: leftLeg.rgb,
    rightLegColor: rightLeg.rgb,
    headColorCss: head.css,
    torsoColorCss: torso.css,
    leftArmColorCss: leftArm.css,
    rightArmColorCss: rightArm.css,
    leftLegColorCss: leftLeg.css,
    rightLegColorCss: rightLeg.css,
    heightScale,
    widthScale,
    headScale,
    depthScale,
    proportionScale,
    bodyTypeScale,
    faceId,
    tshirtId,
    wearing,
    wearingKeys: wearing.map((w) => w.key),
    idleAnimation: opts.idleAnimation !== false,
  };
}

export interface HumanoidDescriptionInput {
  RigType?: 'R6' | 'R15';
  rigType?: 'R6' | 'R15';
  HeadColor?: string | number | { r?: number; g?: number; b?: number; R?: number; G?: number; B?: number };
  TorsoColor?: string | number | { r?: number; g?: number; b?: number; R?: number; G?: number; B?: number };
  LeftArmColor?: string | number | { r?: number; g?: number; b?: number; R?: number; G?: number; B?: number };
  RightArmColor?: string | number | { r?: number; g?: number; b?: number; R?: number; G?: number; B?: number };
  LeftLegColor?: string | number | { r?: number; g?: number; b?: number; R?: number; G?: number; B?: number };
  RightLegColor?: string | number | { r?: number; g?: number; b?: number; R?: number; G?: number; B?: number };
  HeightScale?: number;
  WidthScale?: number;
  HeadScale?: number;
  DepthScale?: number;
  ProportionScale?: number;
  BodyTypeScale?: number;
  Shirt?: number | string;
  Pants?: number | string;
  GraphicTShirt?: number | string;
  Face?: number | string;
  Head?: number | string;
  Torso?: number | string;
  LeftArm?: number | string;
  RightArm?: number | string;
  LeftLeg?: number | string;
  RightLeg?: number | string;
  HatAccessory?: string;
  HairAccessory?: string;
  FaceAccessory?: string;
  NeckAccessory?: string;
  ShouldersAccessory?: string;
  FrontAccessory?: string;
  BackAccessory?: string;
  WaistAccessory?: string;
}

/**
 * Adapter from Roblox Studio 0.751 `HumanoidDescription` properties to `Avatar3DOptions`.
 */
export function humanoidDescriptionTo3DOptions(desc: HumanoidDescriptionInput): Avatar3DOptions {
  const bodyColors: NonNullable<Avatar3DOptions['bodyColors']> = {};
  if (desc.HeadColor !== undefined) bodyColors.HeadColor = desc.HeadColor;
  if (desc.TorsoColor !== undefined) bodyColors.TorsoColor = desc.TorsoColor;
  if (desc.LeftArmColor !== undefined) bodyColors.LeftArmColor = desc.LeftArmColor;
  if (desc.RightArmColor !== undefined) bodyColors.RightArmColor = desc.RightArmColor;
  if (desc.LeftLegColor !== undefined) bodyColors.LeftLegColor = desc.LeftLegColor;
  if (desc.RightLegColor !== undefined) bodyColors.RightLegColor = desc.RightLegColor;

  const wearing: WearingItemInput[] = [];
  const pushId = (raw: number | string | undefined, category: string): void => {
    if (raw === undefined || raw === null) return;
    const s = String(raw).trim();
    if (!s || s === '0') return;
    wearing.push({ itemKey: s, category });
  };
  const pushCsv = (csv: string | undefined, category: string): void => {
    if (!csv) return;
    for (const part of csv.split(',')) {
      const s = part.trim();
      if (s && s !== '0') wearing.push({ itemKey: s, category });
    }
  };

  pushId(desc.Shirt, 'Shirt');
  pushId(desc.Pants, 'Pants');
  pushId(desc.Head, 'Head');
  pushId(desc.Torso, 'Torso');
  pushId(desc.LeftArm, 'LeftArm');
  pushId(desc.RightArm, 'RightArm');
  pushId(desc.LeftLeg, 'LeftLeg');
  pushId(desc.RightLeg, 'RightLeg');

  pushCsv(desc.HatAccessory, 'HatAccessory');
  pushCsv(desc.HairAccessory, 'HairAccessory');
  pushCsv(desc.FaceAccessory, 'FaceAccessory');
  pushCsv(desc.NeckAccessory, 'NeckAccessory');
  pushCsv(desc.ShouldersAccessory, 'ShoulderAccessory');
  pushCsv(desc.FrontAccessory, 'FrontAccessory');
  pushCsv(desc.BackAccessory, 'BackAccessory');
  pushCsv(desc.WaistAccessory, 'WaistAccessory');

  const faceId = desc.Face && String(desc.Face) !== '0' ? String(desc.Face) : undefined;
  const tshirtId =
    desc.GraphicTShirt && String(desc.GraphicTShirt) !== '0'
      ? String(desc.GraphicTShirt)
      : undefined;

  return {
    rigType: (desc.RigType || desc.rigType) === 'R6' ? 'R6' : 'R15',
    bodyColors,
    heightScale: desc.HeightScale,
    widthScale: desc.WidthScale,
    headScale: desc.HeadScale,
    depthScale: desc.DepthScale,
    proportionScale: desc.ProportionScale,
    bodyTypeScale: desc.BodyTypeScale,
    faceId,
    tshirtId,
    wearing,
  };
}

/**
 * Convenience adapter from `AvatarState` (returned by `AvatarApi.getMe()` / `getUser()`)
 * to `Avatar3DOptions`.
 */
export function avatarStateTo3DOptions(state: AvatarState): Avatar3DOptions {
  const rig = state.playerAvatarType || state.rigType || 'R15';
  const rawWearing = state.wearing || state.assets || [];
  const sc = state.scales;
  return {
    rigType: rig === 'R6' ? 'R6' : 'R15',
    bodyColors: state.bodyColors,
    scales: sc,
    proportionScale: sc?.proportion,
    bodyTypeScale: sc?.bodyType,
    wearing: rawWearing,
  };
}

interface BodyMeshFlags {
  head: boolean;
  torso: boolean;
  leftArm: boolean;
  rightArm: boolean;
  leftLeg: boolean;
  rightLeg: boolean;
  face: boolean;
}

const NO_MESH_FLAGS: BodyMeshFlags = {
  head: false,
  torso: false,
  leftArm: false,
  rightArm: false,
  leftLeg: false,
  rightLeg: false,
  face: false,
};

function computeEffectiveR15Scales(av: ResolvedAvatar): { w: number; h: number; d: number } {
  // Studio 0.751 R15 HumanoidDescription: proportion (0..1) slims torso/limbs slightly,
  // bodyType (0..1) subtly elongates vertical stature while keeping feet grounded at y=0.
  const prop = av.proportionScale;
  const bt = av.bodyTypeScale;
  return {
    w: av.widthScale * (1 - 0.1 * prop) * (1 - 0.05 * bt),
    h: av.heightScale * (1 + 0.06 * bt),
    d: av.depthScale * (1 - 0.08 * prop) * (1 - 0.04 * bt),
  };
}

export function computeHeadCenterY(av: ResolvedAvatar): number {
  const isR15 = av.rigType === 'R15';
  const hs = av.headScale;
  if (isR15) {
    const { h } = computeEffectiveR15Scales(av);
    // Exact R15 morpherEditorR15.rbxmx height from grounded foot bottom (y=0) to head center
    return 3.92 * h + 0.47 * hs;
  }
  const h = av.heightScale;
  // Exact R6 rig height: legH (2.0*h) + torsoH (2.0*h) + headH * 0.47 (1.12*hs*0.47)
  const legH = 2.0 * h;
  const torsoH = 2.0 * h;
  const headH = 1.12 * hs;
  return legH + torsoH + headH * 0.47;
}

/* Official Roblox R15 dimensions & Motor6D C0/C1 from morpherEditorR15.rbxmx */
export const R15_SIZES = {
  lowerTorso: [2.0, 0.3921, 1.0] as Vec3,
  upperTorso: [2.0, 1.568, 1.0] as Vec3,
  head: [1.14, 1.12, 1.14] as Vec3,
  upperArm: [1.0, 1.1453, 1.0] as Vec3,
  lowerArm: [1.0, 1.0309, 1.0] as Vec3,
  hand: [1.0, 0.294, 1.0] as Vec3,
  upperLeg: [1.0, 1.1922, 1.0] as Vec3,
  lowerLeg: [1.0, 1.1692, 1.0] as Vec3,
  foot: [1.0, 0.294, 1.0] as Vec3,
};

export const R15_MOTOR6D = {
  waist: { c0: [0.0, 0.196, 0.0] as Vec3, c1: [0.0, -0.784, 0.0] as Vec3 },
  neck: { c0: [0.0, 0.784, 0.0] as Vec3, c1: [0.0, -0.58, 0.0] as Vec3 },
  leftShoulder: { c0: [-0.97, 0.5518, 0.0] as Vec3, c1: [0.5, 0.3864, 0.0] as Vec3 },
  leftElbow: { c0: [0.0005, -0.3274, 0.0] as Vec3, c1: [0.0005, 0.2535, 0.0] as Vec3 },
  leftWrist: { c0: [0.0005, -0.4909, 0.0] as Vec3, c1: [0.0005, 0.1225, 0.0] as Vec3 },
  rightShoulder: { c0: [0.97, 0.5518, 0.0] as Vec3, c1: [-0.5, 0.3864, 0.0] as Vec3 },
  rightElbow: { c0: [0.0, -0.3275, 0.0] as Vec3, c1: [0.0, 0.2534, 0.0] as Vec3 },
  rightWrist: { c0: [0.0, -0.4909, 0.0] as Vec3, c1: [0.0, 0.1225, 0.0] as Vec3 },
  leftHip: { c0: [-0.5, -0.196, 0.0] as Vec3, c1: [0.0, 0.4124, 0.0] as Vec3 },
  leftKnee: { c0: [0.0, -0.3931, 0.0] as Vec3, c1: [0.0, 0.3714, 0.0] as Vec3 },
  leftAnkle: { c0: [0.0, -0.5362, 0.0] as Vec3, c1: [0.0, 0.0999, 0.0] as Vec3 },
  rightHip: { c0: [0.5, -0.196, 0.0] as Vec3, c1: [0.0, 0.4124, 0.0] as Vec3 },
  rightKnee: { c0: [0.0, -0.3929, 0.0] as Vec3, c1: [0.0, 0.3716, 0.0] as Vec3 },
  rightAnkle: { c0: [0.0, -0.5362, 0.0] as Vec3, c1: [0.0, 0.0999, 0.0] as Vec3 },
};

function sv3(v: Vec3, w: number, h: number, d: number): Vec3 {
  return [v[0] * w, v[1] * h, v[2] * d];
}

interface ResolvedAccessoryAttachment {
  assetId: string;
  attachment: AccessoryAttachmentName;
  meshId?: string;
  textureId?: string;
  offset: Vec3;
  scale: Vec3;
  rotation: Vec3;
  layerOrder: number;
}

interface RealWearingIds {
  accessoryIds: string[];
  accessories: ResolvedAccessoryAttachment[];
  shirtId: string | null;
  pantsId: string | null;
  faceId: string | null;
  tshirtId: string | null;
  bodyParts: Partial<Record<RobloxBodyMeshKey, string>>;
}

const LAYERED_CLOTHING_DEFAULTS: Record<string, { attachment: AccessoryAttachmentName; order: number }> = {
  tshirtaccessory: { attachment: 'BodyFrontAttachment', order: 1 },
  shirtaccessory: { attachment: 'BodyFrontAttachment', order: 2 },
  pantsaccessory: { attachment: 'WaistCenterAttachment', order: 2 },
  shortsaccessory: { attachment: 'WaistCenterAttachment', order: 3 },
  dressskirtaccessory: { attachment: 'WaistCenterAttachment', order: 4 },
  sweateraccessory: { attachment: 'BodyFrontAttachment', order: 4 },
  jacketaccessory: { attachment: 'BodyFrontAttachment', order: 5 },
  leftshoeaccessory: { attachment: 'LeftFootAttachment', order: 6 },
  rightshoeaccessory: { attachment: 'RightFootAttachment', order: 6 },
};

function inferAttachmentFromCategory(cat: string): { attachment: AccessoryAttachmentName; order: number } | null {
  const norm = cat.toLowerCase().replace(/[\s_-]+/g, '');
  if (LAYERED_CLOTHING_DEFAULTS[norm]) return LAYERED_CLOTHING_DEFAULTS[norm];
  if (norm === 'hat' || norm === 'hataccessory') return { attachment: 'HatAttachment', order: 10 };
  if (norm === 'hair' || norm === 'hairaccessory') return { attachment: 'HairAttachment', order: 9 };
  if (norm === 'faceaccessory') return { attachment: 'FaceFrontAttachment', order: 10 };
  if (norm === 'neckaccessory') return { attachment: 'NeckAttachment', order: 8 };
  if (norm === 'shoulderaccessory' || norm === 'leftshoulderaccessory') {
    return { attachment: 'LeftShoulderAttachment', order: 8 };
  }
  if (norm === 'rightshoulderaccessory') return { attachment: 'RightShoulderAttachment', order: 8 };
  if (norm === 'frontaccessory') return { attachment: 'BodyFrontAttachment', order: 8 };
  if (norm === 'backaccessory') return { attachment: 'BodyBackAttachment', order: 8 };
  if (norm === 'waistaccessory') return { attachment: 'WaistCenterAttachment', order: 8 };
  if (norm === 'tool' || norm === 'gear') return { attachment: 'RightGripAttachment', order: 12 };
  return null;
}

const R15_RIG_ATTACHMENT_OFFSETS: Record<AccessoryAttachmentName, Vec3> = {
  HatAttachment: [0, 0.56, 0],
  HairAttachment: [0, 0.56, 0],
  FaceFrontAttachment: [0, 0, 0.56],
  FaceCenterAttachment: [0, 0, 0],
  NeckAttachment: [0, 0.78, 0],
  BodyFrontAttachment: [0, 0, 0.5],
  BodyBackAttachment: [0, 0, -0.5],
  WaistCenterAttachment: [0, 0, 0],
  WaistFrontAttachment: [0, 0, 0.5],
  WaistBackAttachment: [0, 0, -0.5],
  LeftShoulderAttachment: [-0.5, 0.5, 0],
  RightShoulderAttachment: [0.5, 0.5, 0],
  LeftFootAttachment: [0, 0, 0],
  RightFootAttachment: [0, 0, 0],
  RightGripAttachment: [0, -0.1, 0.25],
};

const R6_RIG_ATTACHMENT_OFFSETS: Record<AccessoryAttachmentName, Vec3> = {
  ...R15_RIG_ATTACHMENT_OFFSETS,
  NeckAttachment: [0, 1.0, 0],
  WaistCenterAttachment: [0, -0.85, 0],
  WaistFrontAttachment: [0, -0.85, 0.5],
  WaistBackAttachment: [0, -0.85, -0.5],
  LeftShoulderAttachment: [0, 0.85, 0],
  RightShoulderAttachment: [0, 0.85, 0],
  RightGripAttachment: [0, -1.0, 0.25],
};

function getAttachmentOffset(rigType: 'R6' | 'R15', att: AccessoryAttachmentName): Vec3 {
  return rigType === 'R6' ? R6_RIG_ATTACHMENT_OFFSETS[att] : R15_RIG_ATTACHMENT_OFFSETS[att];
}

interface BodyPackageSpec {
  torso?: string;
  leftArm?: string;
  rightArm?: string;
  leftLeg?: string;
  rightLeg?: string;
  head?: string;
}

const BODY_PACKAGE_SPECS: Record<string, BodyPackageSpec> = {
  woman: {
    torso: '86499666',
    rightArm: '86499698',
    leftArm: '86499716',
    rightLeg: '86499753',
    leftLeg: '86499793',
  },
  'roblox-girl': {
    torso: '48474356',
    rightArm: '48474375',
    leftArm: '48474392',
    rightLeg: '48474410',
    leftLeg: '48474434',
  },
  man: {
    torso: '86500008',
    rightArm: '86500036',
    leftArm: '86500054',
    rightLeg: '86500064',
    leftLeg: '86500078',
  },
  boy: {
    torso: '376530220',
    rightArm: '376531012',
    leftArm: '376531300',
    rightLeg: '376531703',
    leftLeg: '376532000',
  },
  'robloxian-2-0': {
    torso: '27112025',
    rightArm: '27112039',
    leftArm: '27112052',
    rightLeg: '27112056',
    leftLeg: '27112068',
  },
};

const BODY_PART_ID_TO_SLOT: Record<string, RobloxBodyMeshKey> = {};
for (const spec of Object.values(BODY_PACKAGE_SPECS)) {
  if (spec.torso) BODY_PART_ID_TO_SLOT[spec.torso] = 'torso';
  if (spec.leftArm) BODY_PART_ID_TO_SLOT[spec.leftArm] = 'leftArm';
  if (spec.rightArm) BODY_PART_ID_TO_SLOT[spec.rightArm] = 'rightArm';
  if (spec.leftLeg) BODY_PART_ID_TO_SLOT[spec.leftLeg] = 'leftLeg';
  if (spec.rightLeg) BODY_PART_ID_TO_SLOT[spec.rightLeg] = 'rightLeg';
  if (spec.head) BODY_PART_ID_TO_SLOT[spec.head] = 'head';
}

const bodyPartMeshCache = new Map<string, ParsedRobloxMesh | null>();
const bodyPartMeshPromises = new Map<string, Promise<ParsedRobloxMesh | null>>();
const assetImageCache = new Map<string, HTMLImageElement | null>();
const assetImagePromises = new Map<string, Promise<HTMLImageElement | null>>();

interface CustomClothingTemplate {
  assetId: string;
  kind: 'shirt' | 'pants';
  upperTorso: HTMLCanvasElement;
  lowerTorso: HTMLCanvasElement;
  upperLimb: HTMLCanvasElement;
  lowerLimb: HTMLCanvasElement;
  foot: HTMLCanvasElement;
}

const customClothingCache = new Map<string, CustomClothingTemplate | null>();
const customClothingPromises = new Map<string, Promise<CustomClothingTemplate | null>>();

function getCachedCustomClothingTemplate(
  assetId: string,
  kind: 'shirt' | 'pants',
): CustomClothingTemplate | null {
  return customClothingCache.get(`${kind}:${assetId}`) ?? null;
}

function cropClothingCanvas(
  doc: Document,
  img: HTMLImageElement,
  sx: number,
  sy: number,
  sw: number,
  sh: number,
): HTMLCanvasElement {
  const scaleX = (img.naturalWidth || 585) / 585;
  const scaleY = (img.naturalHeight || 559) / 559;
  const c = doc.createElement('canvas');
  c.width = sw;
  c.height = sh;
  const ctx = c.getContext('2d');
  if (ctx) {
    ctx.drawImage(
      img,
      Math.round(sx * scaleX),
      Math.round(sy * scaleY),
      Math.round(sw * scaleX),
      Math.round(sh * scaleY),
      0,
      0,
      sw,
      sh,
    );
  }
  return c;
}

function loadCustomClothingTemplate(
  assetId: string,
  kind: 'shirt' | 'pants',
  doc: Document | null = typeof document !== 'undefined' ? document : null,
  depth = 0,
): Promise<CustomClothingTemplate | null> {
  const key = `${kind}:${assetId}`;
  if (customClothingCache.has(key)) return Promise.resolve(customClothingCache.get(key) ?? null);
  const inflight = customClothingPromises.get(key);
  if (inflight) return inflight;
  if (!doc || depth > 2) return Promise.resolve(null);

  const cropFromImg = (img: HTMLImageElement): CustomClothingTemplate => ({
    assetId,
    kind,
    upperTorso: cropClothingCanvas(doc, img, 231, 74, 128, 102),
    lowerTorso: cropClothingCanvas(doc, img, 231, 176, 128, 26),
    upperLimb: cropClothingCanvas(doc, img, 217, 355, 64, 58),
    lowerLimb: cropClothingCanvas(doc, img, 217, 413, 64, 52),
    foot: cropClothingCanvas(doc, img, 217, 465, 64, 18),
  });

  const p = loadAssetImage(assetId)
    .then(async (img) => {
      if (img && img.naturalWidth >= 256 && img.naturalHeight >= 256) {
        const result = cropFromImg(img);
        customClothingCache.set(key, result);
        return result;
      }
      // Catalog Shirt/Pants assets are often XML/RBXM wrappers referencing the PNG template ID
      if (typeof fetch === 'function' && depth < 2) {
        const res = await fetch(`/v1/asset/?id=${encodeURIComponent(assetId)}`, {
          credentials: 'same-origin',
        });
        if (res.ok) {
          const buf = await res.arrayBuffer();
          const nestedId = extractMeshIdFromBytes(new Uint8Array(buf));
          if (nestedId && nestedId !== assetId) {
            const nested = await loadCustomClothingTemplate(nestedId, kind, doc, depth + 1);
            if (nested) customClothingCache.set(key, nested);
            else customClothingPromises.delete(key);
            return nested;
          }
        }
      }
      customClothingPromises.delete(key);
      return null;
    })
    .catch(() => {
      customClothingPromises.delete(key);
      return null;
    });

  customClothingPromises.set(key, p);
  return p;
}

function getCachedAssetImage(assetId: string): HTMLImageElement | null {
  return assetImageCache.get(assetId) ?? null;
}

function loadAssetImage(assetId: string): Promise<HTMLImageElement | null> {
  if (assetImageCache.has(assetId)) return Promise.resolve(assetImageCache.get(assetId) ?? null);
  const inflight = assetImagePromises.get(assetId);
  if (inflight) return inflight;
  if (typeof Image === 'undefined') return Promise.resolve(null);
  const p = new Promise<HTMLImageElement | null>((resolve) => {
    const img = new Image();
    img.crossOrigin = 'anonymous';
    img.decoding = 'async';
    img.onload = () => {
      assetImageCache.set(assetId, img);
      resolve(img);
    };
    img.onerror = () => {
      assetImagePromises.delete(assetId);
      resolve(null);
    };
    img.src = `/v1/asset/?id=${encodeURIComponent(assetId)}`;
  });
  assetImagePromises.set(assetId, p);
  return p;
}

function getCachedBodyPartMesh(assetId: string): ParsedRobloxMesh | null {
  return bodyPartMeshCache.get(assetId) ?? null;
}

function extractMeshIdFromBytes(bytes: Uint8Array): string | null {
  // Handle XML or RBXM containers referencing rbxassetid://<id> or ?id=<id>
  try {
    const sample = new TextDecoder('latin1').decode(bytes.subarray(0, Math.min(bytes.length, 8192)));
    const m1 = /rbxassetid:\/\/(\d{5,})/i.exec(sample);
    if (m1) return m1[1];
    const m2 = /asset\/\?id=(\d{5,})/i.exec(sample);
    if (m2) return m2[1];
  } catch {
    // ignore decode failure
  }
  return null;
}

export function extractAccessoryIdsFromBytes(bytes: Uint8Array): {
  meshId: string | null;
  textureId: string | null;
} {
  try {
    const sample = new TextDecoder('latin1').decode(bytes.subarray(0, Math.min(bytes.length, 16384)));
    const meshTag =
      /name=["']MeshId["'][^>]*>[\s\S]{0,160}?(?:rbxassetid:\/\/|asset\/\?id=)(\d{5,})/i.exec(sample);
    const texTag =
      /name=["']TextureId["'][^>]*>[\s\S]{0,160}?(?:rbxassetid:\/\/|asset\/\?id=)(\d{5,})/i.exec(sample);
    return {
      meshId: meshTag ? meshTag[1] : extractMeshIdFromBytes(bytes),
      textureId: texTag ? texTag[1] : null,
    };
  } catch {
    return { meshId: null, textureId: null };
  }
}

interface LoadedCustomAccessory {
  mesh: ParsedRobloxMesh | null;
  texture: HTMLImageElement | null;
}

const customAccessoryCache = new Map<string, LoadedCustomAccessory>();
const customAccessoryPromises = new Map<string, Promise<LoadedCustomAccessory | null>>();

function loadCustomAccessoryAssets(
  assetId: string,
  explicitMeshId?: string,
  explicitTextureId?: string,
): Promise<LoadedCustomAccessory | null> {
  const key = `${assetId}:${explicitMeshId || ''}:${explicitTextureId || ''}`;
  if (customAccessoryCache.has(key)) return Promise.resolve(customAccessoryCache.get(key)!);
  const inflight = customAccessoryPromises.get(key);
  if (inflight) return inflight;

  const p = (async (): Promise<LoadedCustomAccessory | null> => {
    let meshId = explicitMeshId || null;
    let textureId = explicitTextureId || null;
    let directMesh: ParsedRobloxMesh | null = null;

    if (!meshId && typeof fetch === 'function') {
      try {
        const res = await fetch(`/v1/asset/?id=${encodeURIComponent(assetId)}`, {
          credentials: 'same-origin',
        });
        if (res.ok) {
          const buf = await res.arrayBuffer();
          directMesh = parseRobloxMesh(buf, false);
          if (!directMesh) {
            const parsed = extractAccessoryIdsFromBytes(new Uint8Array(buf));
            meshId = parsed.meshId;
            if (!textureId) textureId = parsed.textureId;
          }
        }
      } catch {
        // ignore
      }
    }

    const [mesh, texture] = await Promise.all([
      directMesh ? Promise.resolve(directMesh) : meshId ? loadBodyPartMesh(meshId) : Promise.resolve(null),
      textureId ? loadAssetImage(textureId) : Promise.resolve(null),
    ]);
    const result: LoadedCustomAccessory = { mesh, texture };
    if (mesh) {
      customAccessoryCache.set(key, result);
    } else {
      customAccessoryPromises.delete(key);
    }
    return mesh ? result : null;
  })().catch(() => {
    customAccessoryPromises.delete(key);
    return null;
  });

  customAccessoryPromises.set(key, p);
  return p;
}

function loadBodyPartMesh(assetId: string, depth = 0): Promise<ParsedRobloxMesh | null> {
  if (bodyPartMeshCache.has(assetId)) return Promise.resolve(bodyPartMeshCache.get(assetId) ?? null);
  const inflight = bodyPartMeshPromises.get(assetId);
  if (inflight) return inflight;
  if (depth > 2 || typeof fetch !== 'function') return Promise.resolve(null);

  const p = fetch(`/v1/asset/?id=${encodeURIComponent(assetId)}`, { credentials: 'same-origin' })
    .then((r) => (r.ok ? r.arrayBuffer() : null))
    .then(async (buf) => {
      if (!buf || buf.byteLength < 16) {
        bodyPartMeshPromises.delete(assetId);
        return null;
      }
      const direct = parseRobloxMesh(buf, true);
      if (direct) {
        bodyPartMeshCache.set(assetId, direct);
        return direct;
      }
      const nestedId = extractMeshIdFromBytes(new Uint8Array(buf));
      if (nestedId && nestedId !== assetId) {
        const nested = await loadBodyPartMesh(nestedId, depth + 1);
        if (nested) bodyPartMeshCache.set(assetId, nested);
        else bodyPartMeshPromises.delete(assetId);
        return nested;
      }
      bodyPartMeshPromises.delete(assetId);
      return null;
    })
    .catch(() => {
      bodyPartMeshPromises.delete(assetId);
      return null;
    });

  bodyPartMeshPromises.set(assetId, p);
  return p;
}

function applyPackageSpec(bodyParts: Partial<Record<RobloxBodyMeshKey, string>>, spec: BodyPackageSpec): void {
  if (spec.torso && !bodyParts.torso) bodyParts.torso = spec.torso;
  if (spec.leftArm && !bodyParts.leftArm) bodyParts.leftArm = spec.leftArm;
  if (spec.rightArm && !bodyParts.rightArm) bodyParts.rightArm = spec.rightArm;
  if (spec.leftLeg && !bodyParts.leftLeg) bodyParts.leftLeg = spec.leftLeg;
  if (spec.rightLeg && !bodyParts.rightLeg) bodyParts.rightLeg = spec.rightLeg;
  if (spec.head && !bodyParts.head) bodyParts.head = spec.head;
}

function resolveWearingAssetIds(av: ResolvedAvatar): RealWearingIds {
  const accessoryIds: string[] = [];
  const accessories: ResolvedAccessoryAttachment[] = [];
  const seenAcc = new Set<string>();
  let shirtId: string | null = null;
  let pantsId: string | null = null;
  let faceId: string | null = av.faceId;
  let tshirtId: string | null = av.tshirtId;
  const bodyParts: Partial<Record<RobloxBodyMeshKey, string>> = {};

  const pushAccessory = (
    assetId: string,
    attachment: AccessoryAttachmentName,
    opts?: {
      meshId?: string;
      textureId?: string;
      offset?: Vec3;
      scale?: Vec3;
      rotation?: Vec3;
      layerOrder?: number;
    },
  ): void => {
    if (seenAcc.has(assetId)) return;
    seenAcc.add(assetId);
    accessoryIds.push(assetId);
    const starter = STARTER_ACCESSORY_SPECS[assetId];
    accessories.push({
      assetId,
      attachment,
      meshId: opts?.meshId,
      textureId: opts?.textureId,
      offset: opts?.offset ?? (starter ? starter.offset : getAttachmentOffset(av.rigType, attachment)),
      scale: opts?.scale ?? (starter ? starter.scale : [1, 1, 1]),
      rotation: opts?.rotation ?? [0, 0, 0],
      layerOrder: opts?.layerOrder ?? 10,
    });
  };

  for (const item of av.wearing) {
    const raw = `${item.key} ${item.label}`;
    const cat = item.category.toLowerCase();
    const numMatch = /\b(\d{6,})\b/.exec(raw);
    const id = numMatch ? numMatch[1] : null;
    const inferred = inferAttachmentFromCategory(item.category);
    if (id && STARTER_ACCESSORY_SPECS[id]) {
      pushAccessory(id, item.attachment ?? 'HairAttachment', item);
    } else if (/chestnut\s*bun/i.test(raw)) {
      pushAccessory('62724852', item.attachment ?? 'HairAttachment', item);
    } else if (/pal\s*hair/i.test(raw)) {
      pushAccessory('63690008', item.attachment ?? 'HairAttachment', item);
    } else if (id && (item.attachment || item.meshId || inferred)) {
      pushAccessory(id, item.attachment ?? inferred?.attachment ?? 'HatAttachment', {
        ...item,
        layerOrder: item.layerOrder ?? inferred?.order ?? 10,
      });
    }

    if (!faceId && id && (cat === 'face' || /\bface\b/i.test(cat))) {
      faceId = id;
    }
    if (!tshirtId && id && (/t-?shirt|shirtgraphic/i.test(cat)) && !inferred) {
      tshirtId = id;
    }

    if (!shirtId) {
      if (id && STARTER_CLOTHING_SPECS[id]?.kind === 'shirt') shirtId = id;
      else if (id && /^shirt$/i.test(cat.trim())) shirtId = id;
      else if (/jean\s*jacket|lavender|pink.*shirt|girl.*shirt/i.test(raw)) shirtId = '144076436';
      else if (/motorcycle|blue.*black.*shirt|boy.*shirt/i.test(raw)) shirtId = '144076358';
    }
    if (!pantsId) {
      if (id && STARTER_CLOTHING_SPECS[id]?.kind === 'pants') pantsId = id;
      else if (id && /^pants$/i.test(cat.trim())) pantsId = id;
      else if (/dark\s*green\s*jeans/i.test(raw)) pantsId = '144076760';
      else if (/\bjeans\b|girl.*pants/i.test(raw)) pantsId = '144076512';
    }

    if (id && BODY_PART_ID_TO_SLOT[id]) {
      const slot = BODY_PART_ID_TO_SLOT[id];
      if (!bodyParts[slot]) bodyParts[slot] = id;
    } else if (/\broblox\s*girl\b/i.test(raw)) {
      applyPackageSpec(bodyParts, BODY_PACKAGE_SPECS['roblox-girl']);
    } else if (/\bwoman\b/i.test(raw)) {
      applyPackageSpec(bodyParts, BODY_PACKAGE_SPECS.woman);
    } else if (/\brobloxian\s*2\.?0\b/i.test(raw)) {
      applyPackageSpec(bodyParts, BODY_PACKAGE_SPECS['robloxian-2-0']);
    } else if (/\bboy\b/i.test(raw)) {
      applyPackageSpec(bodyParts, BODY_PACKAGE_SPECS.boy);
    } else if (/\bman\b/i.test(raw)) {
      applyPackageSpec(bodyParts, BODY_PACKAGE_SPECS.man);
    }
  }
  accessories.sort((a, b) => a.layerOrder - b.layerOrder);
  return { accessoryIds, accessories, shirtId, pantsId, faceId, tshirtId, bodyParts };
}

export function buildAvatarDrawCalls(
  av: ResolvedAvatar,
  t: number,
  meshFlags: BodyMeshFlags = NO_MESH_FLAGS,
  stage?: StageController | null,
): PartDrawCall[] {
  const calls: PartDrawCall[] = [];
  const isR15 = av.rigType === 'R15';
  const r15Scales = isR15 ? computeEffectiveR15Scales(av) : null;
  const h = r15Scales ? r15Scales.h : av.heightScale;
  const w = r15Scales ? r15Scales.w : av.widthScale;
  const d = r15Scales ? r15Scales.d : av.depthScale;
  const hs = av.headScale;

  // Built-in Roblox R15/R6 Pose & Motor6D Joint Angles (idle / tpose / apose / walk / run / jump / fall / sit)
  const isTPose = av.pose === 'tpose';
  const isAPose = av.pose === 'apose';
  const isWalk = av.pose === 'walk';
  const isRun = av.pose === 'run';
  const isJump = av.pose === 'jump';
  const isFall = av.pose === 'fall';
  const isSit = av.pose === 'sit';
  const isLoco = isWalk || isRun;
  const breath = av.idleAnimation && av.pose === 'idle' ? Math.sin(t * 1.9) : 0;
  const locoFreq = isRun ? 10.5 : 6.0;
  const locoAmp = isRun ? 0.92 : 0.55;
  const walkPhase = isLoco ? (av.idleAnimation ? t * locoFreq : 0.75) : 0;
  const walkSwing = isLoco ? Math.sin(walkPhase) * locoAmp : 0;
  const walkKneeL = isLoco ? Math.max(0, -Math.cos(walkPhase)) * (isRun ? 0.75 : 0.42) : 0;
  const walkKneeR = isLoco ? Math.max(0, Math.cos(walkPhase)) * (isRun ? 0.75 : 0.42) : 0;
  const headGlance = 0;
  const torsoTurn = isLoco ? Math.sin(walkPhase) * (isRun ? 0.14 : 0.08) : 0;
  const torsoPitch = isRun ? -0.14 : isJump ? -0.06 : isFall ? 0.08 : 0;
  const rootYOffset = isLoco
    ? Math.abs(Math.sin(walkPhase)) * (isRun ? 0.12 : 0.05) * h
    : isSit
      ? -0.92 * h
      : 0;

  const lShoulderRot: Vec3 = isTPose
    ? [0, 0, -Math.PI * 0.5]
    : isAPose
      ? [0, 0, -0.52]
      : isJump
        ? [-2.65, 0, -0.18]
        : isFall
          ? [-2.15, 0, -0.35]
          : isSit
            ? [0.45, 0, 0.08]
            : isLoco
              ? [-walkSwing, 0, 0.04]
              : [breath * 0.018, 0, 0.032];
  const hasEquippedTool = av.wearing.some((item) => {
    const norm = item.category.toLowerCase().replace(/[\s_-]+/g, '');
    return item.attachment === 'RightGripAttachment' || norm === 'tool' || norm === 'gear';
  });
  const rShoulderRot: Vec3 = hasEquippedTool && av.pose !== 'tpose' && av.pose !== 'apose'
    ? [-Math.PI * 0.48, 0, 0.04]
    : isTPose
    ? [0, 0, Math.PI * 0.5]
    : isAPose
      ? [0, 0, 0.52]
      : isJump
        ? [-2.65, 0, 0.18]
        : isFall
          ? [-2.15, 0, 0.35]
          : isSit
            ? [0.45, 0, -0.08]
            : isLoco
              ? [walkSwing, 0, -0.04]
              : [-breath * 0.018, 0, -0.032];
  const lElbowRot: Vec3 = isTPose || isAPose
    ? [0, 0, 0]
    : isJump
      ? [-0.35, 0, 0]
      : isFall
        ? [-0.55, 0, 0]
        : isSit
          ? [-0.85, 0, 0]
          : isLoco
            ? [-(isRun ? 0.72 : 0.22) - Math.max(0, -walkSwing) * 0.35, 0, 0]
            : [-0.08 - breath * 0.012, 0, 0];
  const rElbowRot: Vec3 = isTPose || isAPose
    ? [0, 0, 0]
    : isJump
      ? [-0.35, 0, 0]
      : isFall
        ? [-0.55, 0, 0]
        : isSit
          ? [-0.85, 0, 0]
          : isLoco
            ? [-(isRun ? 0.72 : 0.22) - Math.max(0, walkSwing) * 0.35, 0, 0]
            : [-0.08 - breath * 0.012, 0, 0];
  const lHipRot: Vec3 = isSit
    ? [-Math.PI * 0.48, 0, 0]
    : isJump
      ? [0.18, 0, 0]
      : isFall
        ? [-0.25, 0, -0.08]
        : isLoco
          ? [walkSwing, 0, 0]
          : [0, 0, 0];
  const rHipRot: Vec3 = isSit
    ? [-Math.PI * 0.48, 0, 0]
    : isJump
      ? [-0.42, 0, 0]
      : isFall
        ? [0.22, 0, 0.08]
        : isLoco
          ? [-walkSwing, 0, 0]
          : [0, 0, 0];
  const lKneeRot: Vec3 = isSit
    ? [Math.PI * 0.48, 0, 0]
    : isJump
      ? [0.35, 0, 0]
      : isFall
        ? [0.55, 0, 0]
        : isLoco
          ? [walkKneeL, 0, 0]
          : [0, 0, 0];
  const rKneeRot: Vec3 = isSit
    ? [Math.PI * 0.48, 0, 0]
    : isJump
      ? [0.65, 0, 0]
      : isFall
        ? [0.25, 0, 0]
        : isLoco
          ? [walkKneeR, 0, 0]
          : [0, 0, 0];

  // Resolve real Roblox asset IDs (never invent fake procedural hats or hash-colored clothing)
  const { accessories, shirtId, pantsId, faceId, tshirtId, bodyParts } = resolveWearingAssetIds(av);
  if (stage) {
    for (const acc of accessories) {
      if (STARTER_ACCESSORY_SPECS[acc.assetId]) {
        stage.ensureAccessoryLoaded(acc.assetId);
      } else {
        stage.ensureCustomAccessoryLoaded(acc.assetId, acc.meshId, acc.textureId);
      }
    }
    if (shirtId) stage.ensureClothingLoaded(shirtId, 'shirt');
    if (pantsId) stage.ensureClothingLoaded(pantsId, 'pants');
    if (shirtId && pantsId) stage.ensureCompositeTorsoLoaded(shirtId, pantsId);
    if (faceId) stage.ensureFaceDecalLoaded(faceId);
    if (tshirtId) stage.ensureTShirtLoaded(tshirtId);
    (Object.keys(bodyParts) as RobloxBodyMeshKey[]).forEach((slot) => {
      const bid = bodyParts[slot];
      if (bid) stage.ensureBodyPartMeshLoaded(slot, bid);
    });
  }

  const compUpperTorsoTex =
    shirtId && pantsId && stage?.hasCustomTex(`comp:torso:${shirtId}:${pantsId}:upperTorso`)
      ? `comp:torso:${shirtId}:${pantsId}:upperTorso`
      : undefined;
  const compLowerTorsoTex =
    shirtId && pantsId && stage?.hasCustomTex(`comp:torso:${shirtId}:${pantsId}:lowerTorso`)
      ? `comp:torso:${shirtId}:${pantsId}:lowerTorso`
      : undefined;
  const shirtUpperTorsoTex =
    shirtId && stage?.hasCustomTex(`shirt:${shirtId}:upperTorso`)
      ? `shirt:${shirtId}:upperTorso`
      : undefined;
  const shirtLowerTorsoTex =
    shirtId && stage?.hasCustomTex(`shirt:${shirtId}:lowerTorso`)
      ? `shirt:${shirtId}:lowerTorso`
      : undefined;
  const shirtUpperLimbTex =
    shirtId && stage?.hasCustomTex(`shirt:${shirtId}:upperLimb`)
      ? `shirt:${shirtId}:upperLimb`
      : undefined;
  const shirtLowerLimbTex =
    shirtId && stage?.hasCustomTex(`shirt:${shirtId}:lowerLimb`)
      ? `shirt:${shirtId}:lowerLimb`
      : undefined;
  const pantsUpperTorsoTex =
    pantsId && stage?.hasCustomTex(`pants:${pantsId}:upperTorso`)
      ? `pants:${pantsId}:upperTorso`
      : undefined;
  const pantsLowerTorsoTex =
    pantsId && stage?.hasCustomTex(`pants:${pantsId}:lowerTorso`)
      ? `pants:${pantsId}:lowerTorso`
      : undefined;
  const pantsUpperLimbTex =
    pantsId && stage?.hasCustomTex(`pants:${pantsId}:upperLimb`)
      ? `pants:${pantsId}:upperLimb`
      : undefined;
  const pantsLowerLimbTex =
    pantsId && stage?.hasCustomTex(`pants:${pantsId}:lowerLimb`)
      ? `pants:${pantsId}:lowerLimb`
      : undefined;
  const pantsFootTex =
    pantsId && stage?.hasCustomTex(`pants:${pantsId}:foot`)
      ? `pants:${pantsId}:foot`
      : undefined;
  const customFaceTex =
    faceId && stage?.hasCustomTex(`face:${faceId}`) ? `face:${faceId}` : undefined;
  const tshirtTex =
    tshirtId && stage?.hasCustomTex(`tshirt:${tshirtId}`) ? `tshirt:${tshirtId}` : undefined;
  const resolvedLowerTorsoTex = compLowerTorsoTex ?? shirtLowerTorsoTex ?? pantsLowerTorsoTex;
  const resolvedUpperTorsoTex = compUpperTorsoTex ?? shirtUpperTorsoTex ?? pantsUpperTorsoTex;

  // Soft studio floor contact shadow + ambient bounce shadow disc at y = 0
  calls.push({
    primitive: 'disc',
    pos: [0, 0.002, 0],
    scale: [1.62 * w, 1, 1.30 * d],
    color: [0.08, 0.10, 0.15],
    alpha: 0.17,
    mode: 1,
  });
  calls.push({
    primitive: 'disc',
    pos: [0, 0.004, 0],
    scale: [0.96 * w, 1, 0.72 * d],
    color: [0.05, 0.06, 0.11],
    alpha: 0.28,
    mode: 1,
  });

  const pkgKey = (slot: RobloxBodyMeshKey): string | undefined => {
    const bid = bodyParts[slot];
    if (!bid || !stage) return undefined;
    const key = `pkg:${slot}:${bid}`;
    return stage.hasCustomPrim(key) ? key : undefined;
  };
  const torsoCustomPrim = pkgKey('torso');
  const armLCustomPrim = pkgKey('leftArm');
  const armRCustomPrim = pkgKey('rightArm');
  const legLCustomPrim = pkgKey('leftLeg');
  const legRCustomPrim = pkgKey('rightLeg');
  const headCustomPrim = pkgKey('head');

  const legPrimL: PrimitiveKind = meshFlags.leftLeg ? 'rbxLeftLeg' : isR15 ? 'bevelBox' : 'box';
  const legPrimR: PrimitiveKind = meshFlags.rightLeg ? 'rbxRightLeg' : isR15 ? 'bevelBox' : 'box';
  const torsoPrim: PrimitiveKind = meshFlags.torso ? 'rbxTorso' : isR15 ? 'bevelBox' : 'box';
  const armPrimL: PrimitiveKind = meshFlags.leftArm ? 'rbxLeftArm' : isR15 ? 'bevelBox' : 'box';
  const armPrimR: PrimitiveKind = meshFlags.rightArm ? 'rbxRightArm' : isR15 ? 'bevelBox' : 'box';
  const headPrim: PrimitiveKind = meshFlags.head ? 'rbxHead' : 'head';
  const useFaceDecal = Boolean(customFaceTex) || (meshFlags.head && meshFlags.face);
  const headYawOffset = meshFlags.head || headCustomPrim ? Math.PI : 0;

  // Real skin colors only (real Shirt/Pants template PNGs composite via texKey)
  const legColL = av.leftLegColor;
  const legColR = av.rightLegColor;
  const torsoCol = av.torsoColor;
  const sleeveColL = av.leftArmColor;
  const sleeveColR = av.rightArmColor;

  let headMat: Float32Array;
  let upperTorsoMat: Float32Array;
  let lowerTorsoMatRef: Float32Array;
  let leftShoulderBoneMat: Float32Array;
  let rightShoulderBoneMat: Float32Array;
  let rightHandBoneMat: Float32Array;
  let leftFootBoneMat: Float32Array;
  let rightFootBoneMat: Float32Array;
  let headH = 1.08 * hs;
  let headW = 1.12 * hs;
  let torsoH = 1.92 * h;
  let torsoW = 1.88 * w;
  let torsoD = 0.94 * d;

  if (isR15) {
    // Hierarchical Motor6D R15 skeleton rooted at grounded LowerTorso (feet flush at y = 0)
    const rootY = 2.156 * h + rootYOffset;
    const lowerTorsoMat = new Float32Array(16);
    mat4Compose(lowerTorsoMat, [0, rootY, 0], [torsoPitch * 0.4, torsoTurn * 0.4, 0], [1, 1, 1]);
    lowerTorsoMatRef = lowerTorsoMat;

    calls.push({
      primitive: !torsoCustomPrim && resolvedLowerTorsoTex ? 'bevelBox' : torsoPrim,
      customPrim: torsoCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lowerTorsoMat, sv3(R15_SIZES.lowerTorso, w, h, d)),
      color: torsoCol,
      texKey: resolvedLowerTorsoTex,
    });

    const lUpperLegMat = mat4Motor6D(
      lowerTorsoMat,
      sv3(R15_MOTOR6D.leftHip.c0, w, h, d),
      lHipRot,
      sv3(R15_MOTOR6D.leftHip.c1, w, h, d),
    );
    const lLowerLegMat = mat4Motor6D(
      lUpperLegMat,
      sv3(R15_MOTOR6D.leftKnee.c0, w, h, d),
      lKneeRot,
      sv3(R15_MOTOR6D.leftKnee.c1, w, h, d),
    );
    const lFootMat = mat4Motor6D(
      lLowerLegMat,
      sv3(R15_MOTOR6D.leftAnkle.c0, w, h, d),
      [0, 0, 0],
      sv3(R15_MOTOR6D.leftAnkle.c1, w, h, d),
    );
    leftFootBoneMat = lFootMat;
    calls.push({
      primitive: !legLCustomPrim && pantsUpperLimbTex ? 'bevelBox' : legPrimL,
      customPrim: legLCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lUpperLegMat, sv3(R15_SIZES.upperLeg, w * 0.94, h, d * 0.96)),
      color: legColL,
      texKey: pantsUpperLimbTex,
    });
    calls.push({
      primitive: !legLCustomPrim && pantsLowerLimbTex ? 'bevelBox' : legPrimL,
      customPrim: legLCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lLowerLegMat, sv3(R15_SIZES.lowerLeg, w * 0.94, h, d * 0.96)),
      color: legColL,
      texKey: pantsLowerLimbTex,
    });
    calls.push({
      primitive: !legLCustomPrim && pantsFootTex ? 'bevelBox' : legPrimL,
      customPrim: legLCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lFootMat, sv3(R15_SIZES.foot, w * 0.94, h, d * 0.96)),
      color: legColL,
      texKey: pantsFootTex,
    });

    const rUpperLegMat = mat4Motor6D(
      lowerTorsoMat,
      sv3(R15_MOTOR6D.rightHip.c0, w, h, d),
      rHipRot,
      sv3(R15_MOTOR6D.rightHip.c1, w, h, d),
    );
    const rLowerLegMat = mat4Motor6D(
      rUpperLegMat,
      sv3(R15_MOTOR6D.rightKnee.c0, w, h, d),
      rKneeRot,
      sv3(R15_MOTOR6D.rightKnee.c1, w, h, d),
    );
    const rFootMat = mat4Motor6D(
      rLowerLegMat,
      sv3(R15_MOTOR6D.rightAnkle.c0, w, h, d),
      [0, 0, 0],
      sv3(R15_MOTOR6D.rightAnkle.c1, w, h, d),
    );
    rightFootBoneMat = rFootMat;
    calls.push({
      primitive: !legRCustomPrim && pantsUpperLimbTex ? 'bevelBox' : legPrimR,
      customPrim: legRCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(rUpperLegMat, sv3(R15_SIZES.upperLeg, w * 0.94, h, d * 0.96)),
      color: legColR,
      texKey: pantsUpperLimbTex,
    });
    calls.push({
      primitive: !legRCustomPrim && pantsLowerLimbTex ? 'bevelBox' : legPrimR,
      customPrim: legRCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(rLowerLegMat, sv3(R15_SIZES.lowerLeg, w * 0.94, h, d * 0.96)),
      color: legColR,
      texKey: pantsLowerLimbTex,
    });
    calls.push({
      primitive: !legRCustomPrim && pantsFootTex ? 'bevelBox' : legPrimR,
      customPrim: legRCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(rFootMat, sv3(R15_SIZES.foot, w * 0.94, h, d * 0.96)),
      color: legColR,
      texKey: pantsFootTex,
    });

    // Waist -> UpperTorso (subtle breathing lift)
    upperTorsoMat = mat4Motor6D(
      lowerTorsoMat,
      sv3(R15_MOTOR6D.waist.c0, w, h, d),
      [breath * 0.014 + torsoPitch * 0.6, torsoTurn * 0.6, 0],
      sv3(R15_MOTOR6D.waist.c1, w, h, d),
      [0, breath * 0.008, 0],
    );
    calls.push({
      primitive: !torsoCustomPrim && resolvedUpperTorsoTex ? 'bevelBox' : torsoPrim,
      customPrim: torsoCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(upperTorsoMat, sv3(R15_SIZES.upperTorso, w, h, d)),
      color: torsoCol,
      texKey: resolvedUpperTorsoTex,
    });
    torsoW = R15_SIZES.upperTorso[0] * w;
    torsoH = R15_SIZES.upperTorso[1] * h;
    torsoD = R15_SIZES.upperTorso[2] * d;

    // Left Arm (Motor6D pose)
    const lUpperArmMat = mat4Motor6D(
      upperTorsoMat,
      sv3(R15_MOTOR6D.leftShoulder.c0, w, h, d),
      lShoulderRot,
      sv3(R15_MOTOR6D.leftShoulder.c1, w, h, d),
    );
    leftShoulderBoneMat = lUpperArmMat;
    const lLowerArmMat = mat4Motor6D(
      lUpperArmMat,
      sv3(R15_MOTOR6D.leftElbow.c0, w, h, d),
      lElbowRot,
      sv3(R15_MOTOR6D.leftElbow.c1, w, h, d),
    );
    const lHandMat = mat4Motor6D(
      lLowerArmMat,
      sv3(R15_MOTOR6D.leftWrist.c0, w, h, d),
      [0, 0, 0],
      sv3(R15_MOTOR6D.leftWrist.c1, w, h, d),
    );
    calls.push({
      primitive: !armLCustomPrim && shirtUpperLimbTex ? 'bevelBox' : armPrimL,
      customPrim: armLCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lUpperArmMat, sv3(R15_SIZES.upperArm, w, h, d)),
      color: sleeveColL,
      texKey: shirtUpperLimbTex,
    });
    calls.push({
      primitive: !armLCustomPrim && shirtLowerLimbTex ? 'bevelBox' : armPrimL,
      customPrim: armLCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lLowerArmMat, sv3(R15_SIZES.lowerArm, w, h, d)),
      color: av.leftArmColor,
      texKey: shirtLowerLimbTex,
    });
    calls.push({
      primitive: armLCustomPrim ? armPrimL : 'bevelBox',
      customPrim: armLCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lHandMat, sv3(R15_SIZES.hand, w, h, d)),
      color: av.leftArmColor,
    });

    // Right Arm (Motor6D pose)
    const rUpperArmMat = mat4Motor6D(
      upperTorsoMat,
      sv3(R15_MOTOR6D.rightShoulder.c0, w, h, d),
      rShoulderRot,
      sv3(R15_MOTOR6D.rightShoulder.c1, w, h, d),
    );
    rightShoulderBoneMat = rUpperArmMat;
    const rLowerArmMat = mat4Motor6D(
      rUpperArmMat,
      sv3(R15_MOTOR6D.rightElbow.c0, w, h, d),
      rElbowRot,
      sv3(R15_MOTOR6D.rightElbow.c1, w, h, d),
    );
    const rHandMat = mat4Motor6D(
      rLowerArmMat,
      sv3(R15_MOTOR6D.rightWrist.c0, w, h, d),
      [0, 0, 0],
      sv3(R15_MOTOR6D.rightWrist.c1, w, h, d),
    );
    rightHandBoneMat = rHandMat;
    calls.push({
      primitive: !armRCustomPrim && shirtUpperLimbTex ? 'bevelBox' : armPrimR,
      customPrim: armRCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(rUpperArmMat, sv3(R15_SIZES.upperArm, w, h, d)),
      color: sleeveColR,
      texKey: shirtUpperLimbTex,
    });
    calls.push({
      primitive: !armRCustomPrim && shirtLowerLimbTex ? 'bevelBox' : armPrimR,
      customPrim: armRCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(rLowerArmMat, sv3(R15_SIZES.lowerArm, w, h, d)),
      color: av.rightArmColor,
      texKey: shirtLowerLimbTex,
    });
    calls.push({
      primitive: armRCustomPrim ? armPrimR : 'bevelBox',
      customPrim: armRCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(rHandMat, sv3(R15_SIZES.hand, w, h, d)),
      color: av.rightArmColor,
    });

    // Neck -> Head
    headW = R15_SIZES.head[0] * hs;
    headH = R15_SIZES.head[1] * hs;
    headMat = mat4Motor6D(
      upperTorsoMat,
      sv3(R15_MOTOR6D.neck.c0, w, h, d),
      [-breath * 0.01, headGlance, 0],
      [0, -0.47 * hs, 0],
    );
    calls.push({
      primitive: headPrim,
      customPrim: headCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(headMat, [0, 0, 0], [0, headYawOffset, 0], [headW, headH, headW]),
      color: av.headColor,
      spec: 0.44,
      shininess: 52,
      useTex: useFaceDecal,
      texKey: customFaceTex,
    });
  } else {
    // Classic R6 6-part Motor6D rig (Torso -> Left/Right Hip, Left/Right Shoulder, Neck)
    const legH = 2.0 * h;
    const legW = 0.94 * w;
    const legD = 0.96 * d;
    const legX = legW * 0.5 + 0.03 * w;

    torsoH = 2.0 * h;
    torsoW = 2.0 * w;
    torsoD = 1.0 * d;
    const torsoCenterY = legH + torsoH * 0.5 + rootYOffset;
    upperTorsoMat = new Float32Array(16);
    mat4Compose(upperTorsoMat, [0, torsoCenterY, 0], [torsoPitch, torsoTurn * 0.5, 0], [1, 1, 1]);
    lowerTorsoMatRef = upperTorsoMat;

    const lLegMat = mat4Motor6D(
      upperTorsoMat,
      [-legX, -torsoH * 0.5, 0],
      lHipRot,
      [0, legH * 0.5, 0],
    );
    const rLegMat = mat4Motor6D(
      upperTorsoMat,
      [legX, -torsoH * 0.5, 0],
      rHipRot,
      [0, legH * 0.5, 0],
    );
    leftFootBoneMat = mat4Child(lLegMat, [0, -legH * 0.5 + 0.15 * h, 0], undefined, [1, 1, 1]);
    rightFootBoneMat = mat4Child(rLegMat, [0, -legH * 0.5 + 0.15 * h, 0], undefined, [1, 1, 1]);

    calls.push({
      primitive: !legLCustomPrim && pantsUpperLimbTex ? 'bevelBox' : legPrimL,
      customPrim: legLCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lLegMat, [legW, legH, legD]),
      color: legColL,
      texKey: pantsUpperLimbTex,
    });
    calls.push({
      primitive: !legRCustomPrim && pantsUpperLimbTex ? 'bevelBox' : legPrimR,
      customPrim: legRCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(rLegMat, [legW, legH, legD]),
      color: legColR,
      texKey: pantsUpperLimbTex,
    });

    calls.push({
      primitive: !torsoCustomPrim && resolvedUpperTorsoTex ? 'bevelBox' : torsoPrim,
      customPrim: torsoCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(upperTorsoMat, [torsoW, torsoH, torsoD]),
      color: torsoCol,
      texKey: resolvedUpperTorsoTex,
    });

    const armH = 2.0 * h;
    const armW = 0.98 * w;
    const armD = 0.98 * d;
    const armX = torsoW * 0.5 + armW * 0.5 - 0.02 * w;

    const lArmMat = mat4Motor6D(upperTorsoMat, [-armX, torsoH * 0.5, 0], lShoulderRot, [0, armH * 0.5, 0]);
    const rArmMat = mat4Motor6D(upperTorsoMat, [armX, torsoH * 0.5, 0], rShoulderRot, [0, armH * 0.5, 0]);
    leftShoulderBoneMat = lArmMat;
    rightShoulderBoneMat = rArmMat;
    rightHandBoneMat = rArmMat;

    calls.push({
      primitive: !armLCustomPrim && shirtUpperLimbTex ? 'bevelBox' : armPrimL,
      customPrim: armLCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(lArmMat, [armW, armH, armD]),
      color: av.leftArmColor,
      texKey: shirtUpperLimbTex,
    });
    calls.push({
      primitive: !armRCustomPrim && shirtUpperLimbTex ? 'bevelBox' : armPrimR,
      customPrim: armRCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4WithScale(rArmMat, [armW, armH, armD]),
      color: av.rightArmColor,
      texKey: shirtUpperLimbTex,
    });

    headW = 1.14 * hs;
    headH = 1.12 * hs;
    headMat = mat4Motor6D(upperTorsoMat, [0, torsoH * 0.5, 0], [0, headGlance, 0], [0, -headH * 0.47, 0]);
    calls.push({
      primitive: headPrim,
      customPrim: headCustomPrim,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(headMat, [0, 0, 0], [0, headYawOffset, 0], [headW, headH, headW]),
      color: av.headColor,
      spec: 0.44,
      shininess: 52,
      useTex: useFaceDecal,
      texKey: customFaceTex,
    });
  }

  // Front-chest T-Shirt (ShirtGraphic) alpha-cutout quad composited slightly proud of UpperTorso / Torso
  if (tshirtTex) {
    const graphicSize = Math.min(torsoW * 0.72, torsoH * 0.82);
    calls.push({
      primitive: 'quad',
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(
        upperTorsoMat,
        [0, 0, torsoD * 0.506],
        undefined,
        [graphicSize, graphicSize, 1],
      ),
      color: [1, 1, 1],
      texKey: tshirtTex,
      alpha: 1.0,
      mode: 3,
      spec: 0.18,
      shininess: 22,
    });
  }

  // Classic procedural face only while face.png decal is loading
  const faceZ = headW * 0.53;
  const eyeX = headW * 0.17;
  const eyeY = headH * 0.09;
  const faceDark: RgbColor = [0.09, 0.1, 0.12];

  if (!useFaceDecal) {
    calls.push({
      primitive: 'sphere',
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(headMat, [-eyeX, eyeY, faceZ], undefined, [0.12 * hs, 0.15 * hs, 0.04 * hs]),
      color: faceDark,
      mode: 2,
    });
    calls.push({
      primitive: 'sphere',
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(headMat, [eyeX, eyeY, faceZ], undefined, [0.12 * hs, 0.15 * hs, 0.04 * hs]),
      color: faceDark,
      mode: 2,
    });
    const smileY = -headH * 0.16;
    calls.push({
      primitive: 'box',
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(headMat, [0, smileY - 0.02 * hs, faceZ], undefined, [0.22 * hs, 0.055 * hs, 0.04 * hs]),
      color: faceDark,
      mode: 2,
    });
    calls.push({
      primitive: 'box',
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(headMat, [-0.14 * hs, smileY + 0.015 * hs, faceZ - 0.015 * hs], [0, 0, -0.45], [0.11 * hs, 0.05 * hs, 0.04 * hs]),
      color: faceDark,
      mode: 2,
    });
    calls.push({
      primitive: 'box',
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(headMat, [0.14 * hs, smileY + 0.015 * hs, faceZ - 0.015 * hs], [0, 0, 0.45], [0.11 * hs, 0.05 * hs, 0.04 * hs]),
      color: faceDark,
      mode: 2,
    });
  }

  // Real parsed Roblox accessory `.mesh` + textures parented to canonical Studio 0.751 Attachment bone
  const boneForAttachment = (att: AccessoryAttachmentName): { mat: Float32Array; sx: number; sy: number; sz: number; yawOff: number } => {
    switch (att) {
      case 'HatAttachment':
      case 'HairAttachment':
      case 'FaceFrontAttachment':
      case 'FaceCenterAttachment':
        return { mat: headMat, sx: hs, sy: hs, sz: hs, yawOff: headYawOffset };
      case 'NeckAttachment':
      case 'BodyFrontAttachment':
      case 'BodyBackAttachment':
        return { mat: upperTorsoMat, sx: w, sy: h, sz: d, yawOff: 0 };
      case 'WaistCenterAttachment':
      case 'WaistFrontAttachment':
      case 'WaistBackAttachment':
        return { mat: lowerTorsoMatRef, sx: w, sy: h, sz: d, yawOff: 0 };
      case 'LeftShoulderAttachment':
        return { mat: leftShoulderBoneMat, sx: w, sy: h, sz: d, yawOff: 0 };
      case 'RightShoulderAttachment':
        return { mat: rightShoulderBoneMat, sx: w, sy: h, sz: d, yawOff: 0 };
      case 'LeftFootAttachment':
        return { mat: leftFootBoneMat, sx: w, sy: h, sz: d, yawOff: 0 };
      case 'RightFootAttachment':
        return { mat: rightFootBoneMat, sx: w, sy: h, sz: d, yawOff: 0 };
      case 'RightGripAttachment':
        return { mat: rightHandBoneMat, sx: w, sy: h, sz: d, yawOff: 0 };
    }
  };

  for (const acc of accessories) {
    const primKey = `acc:${acc.assetId}`;
    if (!stage?.hasCustomPrim(primKey)) continue;
    const hasTex = stage.hasCustomTex(primKey);
    const bone = boneForAttachment(acc.attachment);
    calls.push({
      primitive: 'box',
      customPrim: primKey,
      texKey: hasTex ? primKey : undefined,
      pos: [0, 0, 0],
      scale: [1, 1, 1],
      matrix: mat4Child(
        bone.mat,
        [acc.offset[0] * bone.sx, acc.offset[1] * bone.sy, acc.offset[2] * bone.sz],
        [acc.rotation[0], acc.rotation[1] + bone.yawOff, acc.rotation[2]],
        [acc.scale[0] * bone.sx, acc.scale[1] * bone.sy, acc.scale[2] * bone.sz],
      ),
      color: hasTex ? [1, 1, 1] : [0.36, 0.24, 0.16],
      spec: 0.2,
      shininess: 24,
    });
  }

  return calls;
}

/* ============================================================================
 * Public Entrypoint: mountAvatar3D
 * ========================================================================== */

/**
 * 2D front-orthographic fallback renderer used ONLY when WebGL is unavailable or lost.
 * Projects the exact R6/R15 rig draw calls onto a 2D canvas with studio shading.
 */
function renderAvatar2DFallback(canvas: HTMLCanvasElement, av: ResolvedAvatar): void {
  const ctx = canvas.getContext('2d');
  if (!ctx) return;
  const w = canvas.width || 180;
  const h = canvas.height || 180;
  ctx.clearRect(0, 0, w, h);

  const calls = buildAvatarDrawCalls(av, 0);
  const scale = Math.min(w, h) / 6.2;
  const cx = w * 0.5;
  const baseY = h * 0.9;

  for (const c of calls) {
    if (c.mode === 1) {
      // Soft floor shadow ellipse
      ctx.save();
      ctx.fillStyle = `rgba(18, 24, 38, ${clamp((c.alpha ?? 0.2) * 0.8, 0, 0.5)})`;
      ctx.beginPath();
      ctx.ellipse(cx, baseY, Math.max(4, c.scale[0] * scale * 0.45), Math.max(2, scale * 0.14), 0, 0, Math.PI * 2);
      ctx.fill();
      ctx.restore();
      continue;
    }
    const px = c.matrix ? c.matrix[12] : c.pos[0];
    const py = c.matrix ? c.matrix[13] : c.pos[1];
    const sx = c.matrix ? Math.hypot(c.matrix[0], c.matrix[1], c.matrix[2]) : c.scale[0];
    const sy = c.matrix ? Math.hypot(c.matrix[4], c.matrix[5], c.matrix[6]) : c.scale[1];
    if (!Number.isFinite(px) || !Number.isFinite(py) || sx <= 0 || sy <= 0) continue;

    const rw = sx * scale;
    const rh = sy * scale;
    const rx = cx + px * scale - rw * 0.5;
    const ry = baseY - py * scale - rh * 0.5;
    const r = clamp(Math.round(c.color[0] * 255), 0, 255);
    const g = clamp(Math.round(c.color[1] * 255), 0, 255);
    const b = clamp(Math.round(c.color[2] * 255), 0, 255);

    ctx.fillStyle = `rgb(${r}, ${g}, ${b})`;
    if (c.primitive === 'head' || c.primitive === 'rbxHead' || c.primitive === 'sphere') {
      const rad = Math.min(rw, rh) * 0.34;
      ctx.beginPath();
      if (typeof ctx.roundRect === 'function') {
        ctx.roundRect(rx, ry, rw, rh, rad);
      } else {
        ctx.rect(rx, ry, rw, rh);
      }
      ctx.fill();
    } else {
      ctx.fillRect(rx, ry, rw, rh);
    }
  }
}

export function mountAvatar3D(
  container: HTMLElement,
  opts: Avatar3DOptions = {},
): Avatar3DHandle {
  let currentOpts: Avatar3DOptions = { ...opts };
  let resolved = resolveAvatar(currentOpts);

  let stageRef: StageController | null = null;
  const stage = createInteractiveStage({
    container,
    camera: {
      defaultYaw: finiteOr(currentOpts.defaultYaw, 0.16),
      defaultPitch: 0.09,
      defaultDist: 10.4,
      targetY: 2.58,
      minDist: 5.0,
      maxDist: 17.5,
      fovDeg: 35,
    },
    initialMode: currentOpts.initialMode,
    autoRotate: currentOpts.autoRotate === true,
    showControls: currentOpts.showControls,
    background: currentOpts.background,
    transparent: currentOpts.transparent,
    badgeText: resolved.rigType,
    onModeChange: currentOpts.onModeChange,
    render2D: (canvas) => renderAvatar2DFallback(canvas, resolved),
    getDrawCalls: (timeSec) => {
      const meshFlags: BodyMeshFlags = stageRef
        ? {
            head: stageRef.hasMesh('head'),
            torso: stageRef.hasMesh('torso'),
            leftArm: stageRef.hasMesh('leftArm'),
            rightArm: stageRef.hasMesh('rightArm'),
            leftLeg: stageRef.hasMesh('leftLeg'),
            rightLeg: stageRef.hasMesh('rightLeg'),
            face: stageRef.hasFaceTexture(),
          }
        : NO_MESH_FLAGS;
      return buildAvatarDrawCalls(resolved, timeSec, meshFlags, stageRef);
    },
  });
  stageRef = stage;

  const handle: Avatar3DHandle = {
    update(next: Partial<Avatar3DOptions>): void {
      currentOpts = { ...currentOpts, ...next };
      resolved = resolveAvatar(currentOpts);
      stage.setBadge(resolved.rigType);
      if (typeof next.autoRotate === 'boolean') {
        stage.setAutoRotate(next.autoRotate);
      }
      if ('background' in next || 'transparent' in next) {
        stage.setBackground(currentOpts.background, currentOpts.transparent);
      }
      stage.requestRender();
    },
    setMode: (m) => stage.setMode(m),
    getMode: () => stage.getMode(),
    setAutoRotate: (en) => stage.setAutoRotate(en),
    setPose(pose: AvatarPose): void {
      currentOpts = { ...currentOpts, pose };
      resolved = resolveAvatar(currentOpts);
      stage.requestRender();
    },
    resetCamera: () => stage.resetCamera(),
    isWebGLSupported: () => stage.isWebGLSupported(),
    captureHeadshotDataUrl(
      size = 180,
      snapOpts?: { transparent?: boolean; bgTop?: string; bgBottom?: string },
    ): string | null {
      const headY = computeHeadCenterY(resolved);
      const transparent = snapOpts?.transparent !== false;
      return stage.captureSnapshotDataUrl({
        size,
        yaw: 0,
        pitch: 0.06,
        dist: 4.1 * resolved.headScale,
        targetY: headY - 0.2,
        timeSec: 0,
        transparent,
        bgTop: transparent ? undefined : snapOpts?.bgTop,
        bgBottom: transparent ? undefined : snapOpts?.bgBottom,
      });
    },
    captureFullBodyDataUrl(
      size = 352,
      snapOpts?: { transparent?: boolean; bgTop?: string; bgBottom?: string; yaw?: number; pitch?: number },
    ): string | null {
      const transparent = snapOpts?.transparent !== false;
      return stage.captureSnapshotDataUrl({
        size,
        yaw: finiteOr(snapOpts?.yaw, currentOpts.defaultYaw ?? 0.16),
        pitch: finiteOr(snapOpts?.pitch, 0.09),
        dist: 10.4,
        targetY: 2.58,
        timeSec: 0,
        transparent,
        bgTop: transparent ? undefined : snapOpts?.bgTop,
        bgBottom: transparent ? undefined : snapOpts?.bgBottom,
      });
    },
    dispose: () => {
      headshotStageByHandle.delete(handle);
      stage.dispose();
    },
  };
  headshotStageByHandle.set(handle, stage);
  return handle;
}

/* ============================================================================
 * Offscreen Headshot Renderer (reuses a single hidden WebGL context)
 * ========================================================================== */

const headshotStageByHandle = new WeakMap<Avatar3DHandle, StageController>();
let headshotHost: HTMLDivElement | null = null;
let headshotHandle: Avatar3DHandle | null = null;
let headshotQueue: Promise<unknown> = Promise.resolve();

function ensureHeadshotHandle(): Avatar3DHandle | null {
  if (typeof document === 'undefined' || !document.body) return null;
  if (headshotHandle && headshotHost && headshotHost.isConnected) return headshotHandle;
  if (headshotHandle) {
    headshotHandle.dispose();
    headshotHandle = null;
  }
  if (headshotHost && headshotHost.parentElement) {
    headshotHost.parentElement.removeChild(headshotHost);
  }
  const host = document.createElement('div');
  host.style.position = 'fixed';
  host.style.left = '-9999px';
  host.style.top = '-9999px';
  host.style.width = '180px';
  host.style.height = '180px';
  host.style.pointerEvents = 'none';
  host.style.visibility = 'hidden';
  host.setAttribute('aria-hidden', 'true');
  document.body.appendChild(host);
  headshotHost = host;
  headshotHandle = mountAvatar3D(host, {
    autoRotate: false,
    idleAnimation: false,
    showControls: false,
  });
  return headshotHandle;
}

export function disposeHeadshotRenderer(): void {
  if (headshotHandle) {
    headshotHandle.dispose();
    headshotHandle = null;
  }
  if (headshotHost && headshotHost.parentElement) {
    headshotHost.parentElement.removeChild(headshotHost);
  }
  headshotHost = null;
}

export function clearAvatarAssetCaches(): void {
  bodyPartMeshCache.clear();
  bodyPartMeshPromises.clear();
  customClothingCache.clear();
  customClothingPromises.clear();
  assetImageCache.clear();
  assetImagePromises.clear();
  customAccessoryCache.clear();
  customAccessoryPromises.clear();
}

async function renderOffscreenAvatarSnapshot(
  avatar: Partial<Avatar3DOptions>,
  size: number,
  kind: 'headshot' | 'fullbody',
): Promise<string | null> {
  if (typeof document === 'undefined') return null;

  const task = async (): Promise<string | null> => {
    const withTimeout = <T>(p: Promise<T>, ms: number): Promise<T | null> =>
      new Promise<T | null>((resolve) => {
        const timer = globalThis.setTimeout(() => resolve(null), ms);
        p.then(
          (val) => {
            globalThis.clearTimeout(timer);
            resolve(val);
          },
          () => {
            globalThis.clearTimeout(timer);
            resolve(null);
          },
        );
      });

    const tmpResolved = resolveAvatar(avatar);
    const { accessories, shirtId, pantsId, faceId, tshirtId, bodyParts } = resolveWearingAssetIds(tmpResolved);
    const assetLoads: Array<Promise<unknown>> = [
      loadAllRobloxBodyMeshes(),
      loadRobloxFaceTexture(),
    ];
    for (const acc of accessories) {
      if (STARTER_ACCESSORY_SPECS[acc.assetId]) {
        assetLoads.push(loadStarterAccessory(acc.assetId));
      } else {
        assetLoads.push(loadCustomAccessoryAssets(acc.assetId, acc.meshId, acc.textureId));
      }
    }
    if (shirtId) {
      assetLoads.push(
        STARTER_CLOTHING_SPECS[shirtId]
          ? loadClothingTemplate(shirtId)
          : loadCustomClothingTemplate(shirtId, 'shirt'),
      );
    }
    if (pantsId) {
      assetLoads.push(
        STARTER_CLOTHING_SPECS[pantsId]
          ? loadClothingTemplate(pantsId)
          : loadCustomClothingTemplate(pantsId, 'pants'),
      );
    }
    if (faceId) assetLoads.push(loadAssetImage(faceId));
    if (tshirtId) assetLoads.push(loadAssetImage(tshirtId));
    (Object.keys(bodyParts) as RobloxBodyMeshKey[]).forEach((slot) => {
      const bid = bodyParts[slot];
      if (bid) assetLoads.push(loadBodyPartMesh(bid));
    });

    await withTimeout(Promise.all(assetLoads), 5000);

    const handle = ensureHeadshotHandle();
    if (!handle) return null;
    if (headshotHost) {
      const clampedSize = clamp(Math.round(finiteOr(size, 180)), 48, 512);
      headshotHost.style.width = `${clampedSize}px`;
      headshotHost.style.height = `${clampedSize}px`;
    }
    // Always clear previous avatar's accessory meshes/textures before rendering a new avatar.
    const stage = headshotStageByHandle.get(handle);
    if (stage) {
      stage.clearAccessories();
      stage.syncCachedAssets();
    }
    handle.update({
      rigType: avatar.rigType || 'R15',
      pose: avatar.pose,
      headColor: avatar.headColor,
      torsoColor: avatar.torsoColor,
      leftArmColor: avatar.leftArmColor,
      rightArmColor: avatar.rightArmColor,
      leftLegColor: avatar.leftLegColor,
      rightLegColor: avatar.rightLegColor,
      bodyColors: avatar.bodyColors,
      heightScale: avatar.heightScale,
      widthScale: avatar.widthScale,
      headScale: avatar.headScale,
      depthScale: avatar.depthScale,
      proportionScale: avatar.proportionScale,
      bodyTypeScale: avatar.bodyTypeScale,
      scales: avatar.scales,
      faceId: avatar.faceId,
      tshirtId: avatar.tshirtId,
      wearing: avatar.wearing || [],
      autoRotate: false,
      idleAnimation: false,
    });
    if (kind === 'fullbody') {
      return handle.captureFullBodyDataUrl(size);
    }
    return handle.captureHeadshotDataUrl(size);
  };

  const next = headshotQueue.then(task, task);
  headshotQueue = next.then(
    () => undefined,
    () => undefined,
  );
  return next;
}

export function renderAvatarHeadshotDataUrl(
  avatar: Partial<Avatar3DOptions>,
  size = 180,
): Promise<string | null> {
  return renderOffscreenAvatarSnapshot(avatar, size, 'headshot');
}

export function renderAvatarFullBodyDataUrl(
  avatar: Partial<Avatar3DOptions>,
  size = 352,
): Promise<string | null> {
  return renderOffscreenAvatarSnapshot(avatar, size, 'fullbody');
}
