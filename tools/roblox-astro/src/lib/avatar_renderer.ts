/**
 * Fast, snappy, exploit-proof Roblox R6/R15 Avatar Preview Renderer.
 *
 * Features:
 *  - High-DPI Canvas 2D software-3D shaded articulated R6 & R15 rig
 *  - Real 3D turntable yaw/pitch rotation with smooth damping & zoom
 *  - Head/torso/arms/legs BrickColors + height/width/head/proportion/bodyType scales
 *  - Equipped shirts, t-shirts, pants, jackets, hats, hair, faces & accessories preview
 *  - Pauses requestAnimationFrame immediately when idle (0% background CPU)
 *  - LRU-cached renderAvatarThumbnail(config, size) for instant UI thumbnails
 *  - Strict client-side sanitization: #RRGGBB only, clamped scales, positive int IDs
 */

export type AvatarRigType = 'R6' | 'R15';
export type AvatarRenderMode = '3d' | '2d';
export type AvatarPartKey =
  | 'head'
  | 'torso'
  | 'leftArm'
  | 'rightArm'
  | 'leftLeg'
  | 'rightLeg';
export type AvatarScaleKey =
  | 'height'
  | 'width'
  | 'head'
  | 'proportion'
  | 'bodyType'
  | 'depth';

export interface BrickColorEntry {
  id: number;
  hex: string;
  name: string;
}

export interface ScaleRule {
  min: number;
  max: number;
  increment: number;
}

export interface AvatarRules {
  playerAvatarTypes: AvatarRigType[];
  scales: Record<AvatarScaleKey, ScaleRule>;
  bodyColorsPalette: BrickColorEntry[];
  maxOutfits: number;
}

export interface AvatarAssetRef {
  id?: number;
  itemKey: string;
  name: string;
  category?: string;
  subcategory?: string;
  color?: string;
}

export interface AvatarBodyColors {
  headColor: string;
  torsoColor: string;
  leftArmColor: string;
  rightArmColor: string;
  leftLegColor: string;
  rightLegColor: string;
}

export interface AvatarScales {
  height: number;
  width: number;
  head: number;
  proportion: number;
  bodyType: number;
  depth: number;
}

export interface AvatarConfig {
  rigType: AvatarRigType;
  bodyColors: AvatarBodyColors;
  scales: AvatarScales;
  wearing: AvatarAssetRef[];
  animation?: string;
}

export interface AvatarRendererOptions {
  initialMode?: AvatarRenderMode;
  onModeChange?: (mode: AvatarRenderMode) => void;
  onRigChange?: (rig: AvatarRigType) => void;
  background?: 'light' | 'dark' | 'transparent';
}

export interface AvatarRendererHandle {
  update(partial: Partial<AvatarConfig> & { bodyColors?: Partial<AvatarBodyColors>; scales?: Partial<AvatarScales> }): void;
  getConfig(): AvatarConfig;
  setMode(mode: AvatarRenderMode): void;
  getMode(): AvatarRenderMode;
  setRig(rig: AvatarRigType): void;
  resetCamera(): void;
  zoomBy(delta: number): void;
  renderNow(): void;
  dispose(): void;
}

/* ============================================================================
 * Authentic Roblox 32-Swatch BrickColor Palette & Default Rules
 * ========================================================================== */

export const BRICK_COLOR_PALETTE: readonly BrickColorEntry[] = [
  { id: 1, hex: '#F2F3F3', name: 'White' },
  { id: 1001, hex: '#F8F8F8', name: 'Institutional white' },
  { id: 194, hex: '#A3A2A5', name: 'Medium stone grey' },
  { id: 199, hex: '#635F62', name: 'Dark stone grey' },
  { id: 26, hex: '#1B2A35', name: 'Black' },
  { id: 1003, hex: '#111111', name: 'Really black' },
  { id: 5, hex: '#D7C59A', name: 'Brick yellow' },
  { id: 125, hex: '#EAB892', name: 'Light orange' },

  { id: 18, hex: '#CC8E69', name: 'Nougat' },
  { id: 38, hex: '#A05F35', name: 'Dark orange' },
  { id: 217, hex: '#7C5C46', name: 'Brown' },
  { id: 192, hex: '#694028', name: 'Reddish brown' },
  { id: 24, hex: '#F5CD30', name: 'Bright yellow' },
  { id: 226, hex: '#FDEA8D', name: 'Cool yellow' },
  { id: 106, hex: '#DA8541', name: 'Bright orange' },
  { id: 21, hex: '#C4281C', name: 'Bright red' },

  { id: 1004, hex: '#FF0000', name: 'Really red' },
  { id: 1016, hex: '#FF66CC', name: 'Pink' },
  { id: 104, hex: '#6B327C', name: 'Bright violet' },
  { id: 1006, hex: '#B480FF', name: 'Alder' },
  { id: 1011, hex: '#002060', name: 'Navy blue' },
  { id: 23, hex: '#0D69AC', name: 'Bright blue' },
  { id: 102, hex: '#6E99CA', name: 'Medium blue' },
  { id: 11, hex: '#80BBDB', name: 'Pastel Blue' },

  { id: 45, hex: '#B4D2E4', name: 'Light blue' },
  { id: 107, hex: '#008F9C', name: 'Bright bluish green' },
  { id: 151, hex: '#789082', name: 'Sand green' },
  { id: 119, hex: '#A4BD47', name: 'Br. yellowish green' },
  { id: 37, hex: '#4B974B', name: 'Bright green' },
  { id: 28, hex: '#287F47', name: 'Dark green' },
  { id: 141, hex: '#27462D', name: 'Earth green' },
  { id: 135, hex: '#74869D', name: 'Sand blue' },
];

const BRICK_ID_TO_HEX = new Map<number, string>(
  BRICK_COLOR_PALETTE.map((c) => [c.id, c.hex]),
);

const BRICK_HEX_TO_ID = new Map<string, number>(
  BRICK_COLOR_PALETTE.map((c) => [c.hex.toUpperCase(), c.id]),
);

export const AVATAR_RULES_DEFAULT: AvatarRules = {
  playerAvatarTypes: ['R6', 'R15'],
  scales: {
    height: { min: 0.9, max: 1.05, increment: 0.01 },
    width: { min: 0.7, max: 1.0, increment: 0.01 },
    head: { min: 0.95, max: 1.0, increment: 0.01 },
    depth: { min: 0.7, max: 1.0, increment: 0.01 },
    proportion: { min: 0.0, max: 1.0, increment: 0.01 },
    bodyType: { min: 0.0, max: 1.0, increment: 0.01 },
  },
  bodyColorsPalette: [...BRICK_COLOR_PALETTE],
  maxOutfits: 50,
};

export const DEFAULT_AVATAR_CONFIG: AvatarConfig = {
  rigType: 'R15',
  bodyColors: {
    headColor: '#F5CD30',
    torsoColor: '#0D69AC',
    leftArmColor: '#F5CD30',
    rightArmColor: '#F5CD30',
    leftLegColor: '#A4BD47',
    rightLegColor: '#A4BD47',
  },
  scales: {
    height: 1.0,
    width: 1.0,
    head: 1.0,
    proportion: 0.0,
    bodyType: 0.0,
    depth: 1.0,
  },
  wearing: [],
  animation: 'default',
};

export const MAX_OUTFIT_NAME_LEN = 40;
const MAX_ITEM_KEY_LEN = 128;
const MAX_ITEM_NAME_LEN = 80;
const HEX_RE = /^#([0-9a-fA-F]{6})$/;
const HEX3_RE = /^#([0-9a-fA-F]{3})$/;

/* ============================================================================
 * Strict Client-Side Sanitization & Validation
 * ========================================================================== */

function stripControlChars(s: string): string {
  let out = '';
  for (let i = 0; i < s.length; i++) {
    const code = s.charCodeAt(i);
    if (code >= 32 && code !== 127) {
      out += s[i];
    }
  }
  return out;
}

export function sanitizeHexColor(value: unknown, fallback = '#F5CD30'): string {
  if (typeof value === 'number' && Number.isInteger(value)) {
    const mapped = BRICK_ID_TO_HEX.get(value);
    if (mapped) return mapped;
  }
  if (typeof value === 'string') {
    const trimmed = value.trim();
    const m6 = HEX_RE.exec(trimmed);
    if (m6) return `#${m6[1].toUpperCase()}`;
    const m3 = HEX3_RE.exec(trimmed);
    if (m3) {
      const h = m3[1].toUpperCase();
      return `#${h[0]}${h[0]}${h[1]}${h[1]}${h[2]}${h[2]}`;
    }
    if (/^\d+$/.test(trimmed)) {
      const id = Number(trimmed);
      const mapped = BRICK_ID_TO_HEX.get(id);
      if (mapped) return mapped;
    }
  }
  const fbMatch = HEX_RE.exec(fallback);
  return fbMatch ? `#${fbMatch[1].toUpperCase()}` : '#F5CD30';
}

export function hexToBrickColorId(hex: string): number {
  const clean = sanitizeHexColor(hex, '#F5CD30');
  const exact = BRICK_HEX_TO_ID.get(clean);
  if (exact !== undefined) return exact;
  const target = hexToRgb(clean);
  let bestId = 24;
  let bestDist = Infinity;
  for (const entry of BRICK_COLOR_PALETTE) {
    const rgb = hexToRgb(entry.hex);
    const dr = rgb[0] - target[0];
    const dg = rgb[1] - target[1];
    const db = rgb[2] - target[2];
    const d = dr * dr + dg * dg + db * db;
    if (d < bestDist) {
      bestDist = d;
      bestId = entry.id;
    }
  }
  return bestId;
}

export function sanitizeScale(
  key: AvatarScaleKey,
  value: unknown,
  rules: AvatarRules = AVATAR_RULES_DEFAULT,
): number {
  const rule = rules.scales[key] || AVATAR_RULES_DEFAULT.scales[key];
  const fallback = key === 'proportion' || key === 'bodyType' ? 0.0 : 1.0;
  const num = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (!Number.isFinite(num)) return fallback;
  const clamped = Math.max(rule.min, Math.min(rule.max, num));
  const step = rule.increment > 0 ? rule.increment : 0.01;
  const rounded = Math.round(clamped / step) * step;
  return Number(Math.max(rule.min, Math.min(rule.max, rounded)).toFixed(2));
}

export function sanitizeAssetId(value: unknown): number | null {
  if (typeof value === 'number') {
    return Number.isSafeInteger(value) && value > 0 ? value : null;
  }
  if (typeof value === 'string' && /^\d+$/.test(value.trim())) {
    const n = Number(value.trim());
    return Number.isSafeInteger(n) && n > 0 ? n : null;
  }
  return null;
}

export function sanitizeItemKey(value: unknown): string {
  if (typeof value !== 'string') return '';
  return stripControlChars(value).trim().slice(0, MAX_ITEM_KEY_LEN);
}

export function sanitizeOutfitName(value: unknown): string {
  if (typeof value !== 'string') return '';
  return stripControlChars(value).trim().slice(0, MAX_OUTFIT_NAME_LEN);
}

export function sanitizeRigType(value: unknown): AvatarRigType {
  return value === 'R6' ? 'R6' : 'R15';
}

export function sanitizeAvatarRules(raw: unknown): AvatarRules {
  if (!raw || typeof raw !== 'object') return AVATAR_RULES_DEFAULT;
  const obj = raw as Record<string, unknown>;
  const scalesOut: Record<AvatarScaleKey, ScaleRule> = { ...AVATAR_RULES_DEFAULT.scales };
  const rawScales = obj.scales && typeof obj.scales === 'object' ? (obj.scales as Record<string, unknown>) : null;
  if (rawScales) {
    (['height', 'width', 'head', 'depth', 'proportion', 'bodyType'] as AvatarScaleKey[]).forEach((k) => {
      const s = rawScales[k];
      if (s && typeof s === 'object') {
        const sr = s as Record<string, unknown>;
        const min = typeof sr.min === 'number' && Number.isFinite(sr.min) ? sr.min : scalesOut[k].min;
        const max = typeof sr.max === 'number' && Number.isFinite(sr.max) ? sr.max : scalesOut[k].max;
        const inc =
          typeof sr.increment === 'number' && Number.isFinite(sr.increment) && sr.increment > 0
            ? sr.increment
            : scalesOut[k].increment;
        if (max >= min) scalesOut[k] = { min, max, increment: inc };
      }
    });
  }
  const maxOutfits =
    typeof obj.maxOutfits === 'number' && Number.isInteger(obj.maxOutfits) && obj.maxOutfits > 0
      ? Math.min(200, obj.maxOutfits)
      : AVATAR_RULES_DEFAULT.maxOutfits;
  return {
    playerAvatarTypes: ['R6', 'R15'],
    scales: scalesOut,
    bodyColorsPalette: [...BRICK_COLOR_PALETTE],
    maxOutfits,
  };
}

export function normalizeWearingList(raw: unknown): AvatarAssetRef[] {
  if (!Array.isArray(raw)) return [];
  const out: AvatarAssetRef[] = [];
  const seen = new Set<string>();
  for (const entry of raw) {
    if (out.length >= 32) break;
    if (typeof entry === 'string') {
      const key = sanitizeItemKey(entry);
      if (!key || seen.has(key)) continue;
      seen.add(key);
      out.push({ itemKey: key, name: key.slice(0, MAX_ITEM_NAME_LEN) });
    } else if (typeof entry === 'number') {
      const id = sanitizeAssetId(entry);
      if (!id) continue;
      const key = String(id);
      if (seen.has(key)) continue;
      seen.add(key);
      out.push({ id, itemKey: key, name: `Item #${id}` });
    } else if (entry && typeof entry === 'object') {
      const e = entry as Record<string, unknown>;
      const id = sanitizeAssetId(e.id);
      const rawKey = sanitizeItemKey(e.itemKey);
      const itemKey = rawKey || (id ? String(id) : '');
      if (!itemKey || seen.has(itemKey)) continue;
      seen.add(itemKey);
      const name = stripControlChars(String(e.name || e.title || itemKey)).trim().slice(0, MAX_ITEM_NAME_LEN);
      const category = typeof e.category === 'string' ? stripControlChars(e.category).trim().slice(0, 40) : undefined;
      const subcategory =
        typeof e.subcategory === 'string' ? stripControlChars(e.subcategory).trim().slice(0, 40) : undefined;
      const color = e.color ? sanitizeHexColor(e.color, '#494D5A') : undefined;
      out.push({
        id: id ?? undefined,
        itemKey,
        name: name || itemKey,
        category,
        subcategory,
        color,
      });
    }
  }
  return out;
}

export function sanitizeAvatarConfig(
  raw: unknown,
  rules: AvatarRules = AVATAR_RULES_DEFAULT,
): AvatarConfig {
  if (!raw || typeof raw !== 'object') {
    return {
      rigType: DEFAULT_AVATAR_CONFIG.rigType,
      bodyColors: { ...DEFAULT_AVATAR_CONFIG.bodyColors },
      scales: { ...DEFAULT_AVATAR_CONFIG.scales },
      wearing: [],
      animation: 'default',
    };
  }
  const obj = raw as Record<string, unknown>;
  const bc =
    obj.bodyColors && typeof obj.bodyColors === 'object'
      ? (obj.bodyColors as Record<string, unknown>)
      : {};
  const sc =
    obj.scales && typeof obj.scales === 'object' ? (obj.scales as Record<string, unknown>) : {};

  return {
    rigType: sanitizeRigType(obj.rigType ?? obj.playerAvatarType),
    bodyColors: {
      headColor: sanitizeHexColor(
        bc.headColor ?? bc.headColorId,
        DEFAULT_AVATAR_CONFIG.bodyColors.headColor,
      ),
      torsoColor: sanitizeHexColor(
        bc.torsoColor ?? bc.torsoColorId,
        DEFAULT_AVATAR_CONFIG.bodyColors.torsoColor,
      ),
      leftArmColor: sanitizeHexColor(
        bc.leftArmColor ?? bc.leftArmColorId,
        DEFAULT_AVATAR_CONFIG.bodyColors.leftArmColor,
      ),
      rightArmColor: sanitizeHexColor(
        bc.rightArmColor ?? bc.rightArmColorId,
        DEFAULT_AVATAR_CONFIG.bodyColors.rightArmColor,
      ),
      leftLegColor: sanitizeHexColor(
        bc.leftLegColor ?? bc.leftLegColorId,
        DEFAULT_AVATAR_CONFIG.bodyColors.leftLegColor,
      ),
      rightLegColor: sanitizeHexColor(
        bc.rightLegColor ?? bc.rightLegColorId,
        DEFAULT_AVATAR_CONFIG.bodyColors.rightLegColor,
      ),
    },
    scales: {
      height: sanitizeScale('height', sc.height, rules),
      width: sanitizeScale('width', sc.width, rules),
      head: sanitizeScale('head', sc.head, rules),
      proportion: sanitizeScale('proportion', sc.proportion, rules),
      bodyType: sanitizeScale('bodyType', sc.bodyType, rules),
      depth: sanitizeScale('depth', sc.depth, rules),
    },
    wearing: normalizeWearingList(obj.wearing ?? obj.assets),
    animation: typeof obj.animation === 'string' ? stripControlChars(obj.animation).slice(0, 32) : 'default',
  };
}

export function buildBackendBodyColorsPayload(colors: AvatarBodyColors): Record<string, string | number> {
  return {
    headColorId: hexToBrickColorId(colors.headColor),
    torsoColorId: hexToBrickColorId(colors.torsoColor),
    leftArmColorId: hexToBrickColorId(colors.leftArmColor),
    rightArmColorId: hexToBrickColorId(colors.rightArmColor),
    leftLegColorId: hexToBrickColorId(colors.leftLegColor),
    rightLegColorId: hexToBrickColorId(colors.rightLegColor),
    headColor: sanitizeHexColor(colors.headColor),
    torsoColor: sanitizeHexColor(colors.torsoColor),
    leftArmColor: sanitizeHexColor(colors.leftArmColor),
    rightArmColor: sanitizeHexColor(colors.rightArmColor),
    leftLegColor: sanitizeHexColor(colors.leftLegColor),
    rightLegColor: sanitizeHexColor(colors.rightLegColor),
  };
}

/* ============================================================================
 * Color & Lightweight 3D Math Engine
 * ========================================================================== */

type Vec3 = [number, number, number];
type Rgb = [number, number, number];

function hexToRgb(hex: string): Rgb {
  const clean = sanitizeHexColor(hex, '#808080');
  const n = parseInt(clean.slice(1), 16);
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
}

function hashString(str: string): number {
  let h = 2166136261;
  for (let i = 0; i < str.length; i++) {
    h ^= str.charCodeAt(i);
    h = Math.imul(h, 16777619);
  }
  return h >>> 0;
}

function hashHexColor(key: string): string {
  const hue = hashString(key) % 360;
  const s = 0.62;
  const l = 0.44;
  const c = (1 - Math.abs(2 * l - 1)) * s;
  const x = c * (1 - Math.abs(((hue / 60) % 2) - 1));
  const m = l - c / 2;
  let r = 0;
  let g = 0;
  let b = 0;
  if (hue < 60) [r, g, b] = [c, x, 0];
  else if (hue < 120) [r, g, b] = [x, c, 0];
  else if (hue < 180) [r, g, b] = [0, c, x];
  else if (hue < 240) [r, g, b] = [0, x, c];
  else if (hue < 300) [r, g, b] = [x, 0, c];
  else [r, g, b] = [c, 0, x];
  const toHex = (v: number) =>
    Math.max(0, Math.min(255, Math.round((v + m) * 255)))
      .toString(16)
      .padStart(2, '0');
  return `#${toHex(r)}${toHex(g)}${toHex(b)}`.toUpperCase();
}

function shadeHex(rgb: Rgb, intensity: number, rimBoost = 0): string {
  const r = Math.max(0, Math.min(255, Math.round(rgb[0] * intensity + rimBoost * 18)));
  const g = Math.max(0, Math.min(255, Math.round(rgb[1] * intensity + rimBoost * 24)));
  const b = Math.max(0, Math.min(255, Math.round(rgb[2] * intensity + rimBoost * 36)));
  return `rgb(${r},${g},${b})`;
}

interface BoxPart {
  cx: number;
  cy: number;
  cz: number;
  sx: number;
  sy: number;
  sz: number;
  color: Rgb;
  isHead?: boolean;
  isFrontFace?: boolean;
  isShiny?: boolean;
  edgeAlpha?: number;
}

interface ProjectedFace {
  pts: Array<[number, number]>;
  depth: number;
  fill: string;
  stroke: string;
  isHeadFront?: boolean;
  headCenter?: [number, number];
  headRadius?: number;
}

const LIGHT_KEY: Vec3 = [0.46, 0.72, 0.52];
const LIGHT_RIM: Vec3 = [-0.66, 0.36, -0.66];

function dot3(a: Vec3, b: Vec3): number {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

function rotatePoint(p: Vec3, yaw: number, pitch: number): Vec3 {
  const cy = Math.cos(yaw);
  const sy = Math.sin(yaw);
  const x1 = p[0] * cy + p[2] * sy;
  const z1 = -p[0] * sy + p[2] * cy;
  const cp = Math.cos(pitch);
  const sp = Math.sin(pitch);
  const y2 = p[1] * cp - z1 * sp;
  const z2 = p[1] * sp + z1 * cp;
  return [x1, y2, z2];
}

function rotateNormal(n: Vec3, yaw: number, pitch: number): Vec3 {
  return rotatePoint(n, yaw, pitch);
}

function matchItem(items: AvatarAssetRef[], rx: RegExp): AvatarAssetRef | undefined {
  return items.find(
    (it) =>
      rx.test(it.itemKey) ||
      rx.test(it.name) ||
      (it.category ? rx.test(it.category) : false) ||
      (it.subcategory ? rx.test(it.subcategory) : false),
  );
}

function buildAvatarParts(cfg: AvatarConfig): BoxPart[] {
  const parts: BoxPart[] = [];
  const isR15 = cfg.rigType === 'R15';
  const hScale = cfg.scales.height;
  const wScale = cfg.scales.width;
  const headScale = cfg.scales.head;
  const prop = cfg.scales.proportion;
  const bType = cfg.scales.bodyType;
  const dScale = cfg.scales.depth;

  // Authentic Roblox R15 proportion interpolation
  const sleek = isR15 ? prop * 0.14 + bType * 0.1 : 0;
  const torsoW = 2.0 * wScale * (1 - sleek * 0.18);
  const torsoH = 2.0 * hScale * (1 + sleek * 0.08);
  const torsoD = 1.0 * dScale * (1 - sleek * 0.14);

  const armW = 0.94 * wScale * (1 - sleek * 0.22);
  const armH = 2.0 * hScale * (1 + sleek * 0.05);
  const armD = 0.94 * dScale * (1 - sleek * 0.2);

  const legW = 0.96 * wScale * (1 - sleek * 0.12);
  const legH = 2.0 * hScale * (1 + sleek * 0.1);
  const legD = 0.96 * dScale * (1 - sleek * 0.12);

  const headSize = 1.24 * headScale;
  const jointGap = isR15 ? 0.065 : 0.01;

  // Colors with clothing overrides
  const shirtItem = matchItem(cfg.wearing, /shirt|tee|tshirt|t-shirt|hoodie|jacket|sweater|coat|vest|armor/i);
  const pantsItem = matchItem(cfg.wearing, /pant|jean|short|trouser|skirt|bottom/i);
  const jacketItem = matchItem(cfg.wearing, /jacket|coat|sweater|hoodie|vest/i);
  const hatItem = matchItem(cfg.wearing, /hat|cap|crown|helm|valk|fedora|hood|beanie|tophat/i);
  const hairItem = matchItem(cfg.wearing, /hair|wig|ponytail|braid|afro|mohawk/i);
  const faceAccItem = matchItem(cfg.wearing, /glass|visor|shades|mask|goggle|bandana|monocle/i);
  const backItem = matchItem(cfg.wearing, /wing|cape|backpack|pack|jetpack|swordpack|shield|back/i);
  const neckItem = matchItem(cfg.wearing, /scarf|necklace|collar|tie|chain|neck/i);
  const shoulderItem = matchItem(cfg.wearing, /shoulder|pauldron|parrot|pet/i);
  const waistItem = matchItem(cfg.wearing, /belt|waist|sash|holster/i);

  const headRgb = hexToRgb(cfg.bodyColors.headColor);
  const torsoRgb = shirtItem
    ? hexToRgb(shirtItem.color || hashHexColor(shirtItem.itemKey))
    : hexToRgb(cfg.bodyColors.torsoColor);
  const armLRgb = shirtItem && !/t-?shirt/i.test(`${shirtItem.itemKey} ${shirtItem.category ?? ''}`)
    ? torsoRgb
    : hexToRgb(cfg.bodyColors.leftArmColor);
  const armRRgb = shirtItem && !/t-?shirt/i.test(`${shirtItem.itemKey} ${shirtItem.category ?? ''}`)
    ? torsoRgb
    : hexToRgb(cfg.bodyColors.rightArmColor);
  const legLRgb = pantsItem
    ? hexToRgb(pantsItem.color || hashHexColor(pantsItem.itemKey))
    : hexToRgb(cfg.bodyColors.leftLegColor);
  const legRRgb = pantsItem
    ? hexToRgb(pantsItem.color || hashHexColor(pantsItem.itemKey))
    : hexToRgb(cfg.bodyColors.rightLegColor);

  // Vertical layout centered around y = 0
  const totalH = legH + torsoH + headSize + jointGap * 3;
  const footY = -totalH * 0.5;
  const legCenterY = footY + legH * 0.5;
  const torsoCenterY = footY + legH + jointGap + torsoH * 0.5;
  const headCenterY = footY + legH + jointGap + torsoH + jointGap + headSize * 0.5;
  const legX = legW * 0.5 + (isR15 ? 0.04 : 0.015);
  const armX = torsoW * 0.5 + armW * 0.5 + (isR15 ? 0.08 : 0.02);

  // Legs
  if (isR15) {
    const upperH = legH * 0.46;
    const lowerH = legH * 0.42;
    const footH = legH * 0.1;
    parts.push({ cx: -legX, cy: footY + footH * 0.5, cz: 0.03, sx: legW, sy: footH, sz: legD + 0.06, color: legLRgb });
    parts.push({ cx: -legX, cy: footY + footH + lowerH * 0.5 + 0.01, cz: 0, sx: legW * 0.96, sy: lowerH, sz: legD * 0.96, color: legLRgb });
    parts.push({ cx: -legX, cy: footY + footH + lowerH + upperH * 0.5 + 0.03, cz: 0, sx: legW, sy: upperH, sz: legD, color: legLRgb });

    parts.push({ cx: legX, cy: footY + footH * 0.5, cz: 0.03, sx: legW, sy: footH, sz: legD + 0.06, color: legRRgb });
    parts.push({ cx: legX, cy: footY + footH + lowerH * 0.5 + 0.01, cz: 0, sx: legW * 0.96, sy: lowerH, sz: legD * 0.96, color: legRRgb });
    parts.push({ cx: legX, cy: footY + footH + lowerH + upperH * 0.5 + 0.03, cz: 0, sx: legW, sy: upperH, sz: legD, color: legRRgb });
  } else {
    parts.push({ cx: -legX, cy: legCenterY, cz: 0, sx: legW, sy: legH, sz: legD, color: legLRgb });
    parts.push({ cx: legX, cy: legCenterY, cz: 0, sx: legW, sy: legH, sz: legD, color: legRRgb });
  }

  // Torso
  if (isR15) {
    const lowH = torsoH * 0.3;
    const upH = torsoH * 0.66;
    parts.push({ cx: 0, cy: torsoCenterY - torsoH * 0.5 + lowH * 0.5, cz: 0, sx: torsoW * 0.94, sy: lowH, sz: torsoD * 0.95, color: torsoRgb });
    parts.push({ cx: 0, cy: torsoCenterY + torsoH * 0.5 - upH * 0.5, cz: 0, sx: torsoW, sy: upH, sz: torsoD, color: torsoRgb });
  } else {
    parts.push({ cx: 0, cy: torsoCenterY, cz: 0, sx: torsoW, sy: torsoH, sz: torsoD, color: torsoRgb });
  }

  // Layered jacket overlay
  if (jacketItem) {
    const jc = hexToRgb(jacketItem.color || hashHexColor(jacketItem.itemKey));
    parts.push({
      cx: 0,
      cy: torsoCenterY + torsoH * 0.02,
      cz: 0,
      sx: torsoW * 1.07,
      sy: torsoH * 0.96,
      sz: torsoD * 1.12,
      color: jc,
    });
  }

  // Arms
  if (isR15) {
    const upperH = armH * 0.44;
    const lowerH = armH * 0.38;
    const handH = armH * 0.14;
    const armTop = torsoCenterY + torsoH * 0.5;
    const handL = shirtItem ? hexToRgb(cfg.bodyColors.leftArmColor) : armLRgb;
    const handR = shirtItem ? hexToRgb(cfg.bodyColors.rightArmColor) : armRRgb;

    parts.push({ cx: -armX, cy: armTop - upperH * 0.5, cz: 0, sx: armW, sy: upperH, sz: armD, color: armLRgb });
    parts.push({ cx: -armX, cy: armTop - upperH - lowerH * 0.5 - 0.02, cz: 0, sx: armW * 0.95, sy: lowerH, sz: armD * 0.95, color: armLRgb });
    parts.push({ cx: -armX, cy: armTop - upperH - lowerH - handH * 0.5 - 0.04, cz: 0, sx: armW * 0.9, sy: handH, sz: armD * 0.9, color: handL });

    parts.push({ cx: armX, cy: armTop - upperH * 0.5, cz: 0, sx: armW, sy: upperH, sz: armD, color: armRRgb });
    parts.push({ cx: armX, cy: armTop - upperH - lowerH * 0.5 - 0.02, cz: 0, sx: armW * 0.95, sy: lowerH, sz: armD * 0.95, color: armRRgb });
    parts.push({ cx: armX, cy: armTop - upperH - lowerH - handH * 0.5 - 0.04, cz: 0, sx: armW * 0.9, sy: handH, sz: armD * 0.9, color: handR });
  } else {
    parts.push({ cx: -armX, cy: torsoCenterY, cz: 0, sx: armW, sy: armH, sz: armD, color: armLRgb });
    parts.push({ cx: armX, cy: torsoCenterY, cz: 0, sx: armW, sy: armH, sz: armD, color: armRRgb });
  }

  // Head (with front face marker)
  parts.push({
    cx: 0,
    cy: headCenterY,
    cz: 0,
    sx: headSize,
    sy: headSize * 0.96,
    sz: headSize,
    color: headRgb,
    isHead: true,
    isFrontFace: true,
    edgeAlpha: 0.16,
  });

  // Hair accessory
  if (hairItem) {
    const hc = hexToRgb(hairItem.color || hashHexColor(hairItem.itemKey));
    parts.push({ cx: 0, cy: headCenterY + headSize * 0.48, cz: -0.02, sx: headSize * 1.14, sy: headSize * 0.28, sz: headSize * 1.14, color: hc });
    parts.push({ cx: 0, cy: headCenterY + headSize * 0.1, cz: -headSize * 0.52, sx: headSize * 1.08, sy: headSize * 0.72, sz: headSize * 0.22, color: hc });
  }

  // Hat / crown / helmet
  if (hatItem) {
    const hc = hexToRgb(hatItem.color || hashHexColor(hatItem.itemKey));
    const isCrown = /crown|tiara/i.test(`${hatItem.itemKey} ${hatItem.name}`);
    if (isCrown) {
      parts.push({ cx: 0, cy: headCenterY + headSize * 0.58, cz: 0, sx: headSize * 1.06, sy: headSize * 0.34, sz: headSize * 1.06, color: [245, 205, 48], isShiny: true });
    } else {
      parts.push({ cx: 0, cy: headCenterY + headSize * 0.5, cz: 0.03, sx: headSize * 1.38, sy: headSize * 0.16, sz: headSize * 1.38, color: hc });
      parts.push({ cx: 0, cy: headCenterY + headSize * 0.78, cz: 0, sx: headSize * 0.96, sy: headSize * 0.46, sz: headSize * 0.96, color: hc });
    }
  }

  // Face accessory (glasses / visor / shades)
  if (faceAccItem) {
    const fc = hexToRgb(faceAccItem.color || hashHexColor(faceAccItem.itemKey));
    parts.push({ cx: 0, cy: headCenterY + headSize * 0.06, cz: headSize * 0.56, sx: headSize * 0.92, sy: headSize * 0.22, sz: 0.12, color: fc, isShiny: true });
  }

  // Neck accessory
  if (neckItem) {
    const nc = hexToRgb(neckItem.color || hashHexColor(neckItem.itemKey));
    parts.push({ cx: 0, cy: torsoCenterY + torsoH * 0.51, cz: 0.02, sx: torsoW * 0.76, sy: 0.22, sz: torsoD * 1.16, color: nc });
  }

  // Shoulder accessory
  if (shoulderItem) {
    const sc = hexToRgb(shoulderItem.color || hashHexColor(shoulderItem.itemKey));
    parts.push({ cx: -torsoW * 0.55, cy: torsoCenterY + torsoH * 0.62, cz: 0.08, sx: 0.48, sy: 0.42, sz: 0.48, color: sc });
  }

  // Waist accessory
  if (waistItem) {
    const wc = hexToRgb(waistItem.color || hashHexColor(waistItem.itemKey));
    parts.push({ cx: 0, cy: torsoCenterY - torsoH * 0.44, cz: 0, sx: torsoW * 1.09, sy: 0.2, sz: torsoD * 1.14, color: wc });
  }

  // Back accessory (cape / wings / backpack)
  if (backItem) {
    const bc = hexToRgb(backItem.color || hashHexColor(backItem.itemKey));
    const isWings = /wing/i.test(`${backItem.itemKey} ${backItem.name}`);
    if (isWings) {
      parts.push({ cx: -torsoW * 0.95, cy: torsoCenterY + torsoH * 0.22, cz: -torsoD * 0.66, sx: 1.35, sy: 1.5, sz: 0.16, color: bc, isShiny: true });
      parts.push({ cx: torsoW * 0.95, cy: torsoCenterY + torsoH * 0.22, cz: -torsoD * 0.66, sx: 1.35, sy: 1.5, sz: 0.16, color: bc, isShiny: true });
    } else {
      parts.push({ cx: 0, cy: torsoCenterY - torsoH * 0.04, cz: -torsoD * 0.68, sx: torsoW * 0.88, sy: torsoH * 1.05, sz: 0.34, color: bc });
    }
  }

  return parts;
}

const BOX_FACE_DEFS: Array<{ verts: Vec3[]; normal: Vec3; tag: string }> = [
  { verts: [[-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [0.5, 0.5, 0.5], [-0.5, 0.5, 0.5]], normal: [0, 0, 1], tag: 'front' },
  { verts: [[0.5, -0.5, -0.5], [-0.5, -0.5, -0.5], [-0.5, 0.5, -0.5], [0.5, 0.5, -0.5]], normal: [0, 0, -1], tag: 'back' },
  { verts: [[-0.5, 0.5, 0.5], [0.5, 0.5, 0.5], [0.5, 0.5, -0.5], [-0.5, 0.5, -0.5]], normal: [0, 1, 0], tag: 'top' },
  { verts: [[-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [0.5, -0.5, 0.5], [-0.5, -0.5, 0.5]], normal: [0, -1, 0], tag: 'bottom' },
  { verts: [[0.5, -0.5, 0.5], [0.5, -0.5, -0.5], [0.5, 0.5, -0.5], [0.5, 0.5, 0.5]], normal: [1, 0, 0], tag: 'right' },
  { verts: [[-0.5, -0.5, -0.5], [-0.5, -0.5, 0.5], [-0.5, 0.5, 0.5], [-0.5, 0.5, -0.5]], normal: [-1, 0, 0], tag: 'left' },
];

function drawStudioBackdrop(
  ctx: CanvasRenderingContext2D,
  w: number,
  h: number,
  theme: 'light' | 'dark' | 'transparent',
): void {
  ctx.clearRect(0, 0, w, h);
  if (theme === 'transparent') return;
  const g = ctx.createRadialGradient(w * 0.5, h * 0.34, Math.min(w, h) * 0.08, w * 0.5, h * 0.5, Math.max(w, h) * 0.78);
  if (theme === 'dark') {
    g.addColorStop(0, '#363a42');
    g.addColorStop(0.58, '#262930');
    g.addColorStop(1, '#1b1d22');
  } else {
    g.addColorStop(0, '#f8f9fb');
    g.addColorStop(0.58, '#e8ecf2');
    g.addColorStop(1, '#d6dce6');
  }
  ctx.fillStyle = g;
  ctx.fillRect(0, 0, w, h);
}

function drawProjectedAvatar(
  ctx: CanvasRenderingContext2D,
  width: number,
  height: number,
  cfg: AvatarConfig,
  yaw: number,
  pitch: number,
  zoom: number,
  theme: 'light' | 'dark' | 'transparent',
): void {
  drawStudioBackdrop(ctx, width, height, theme);

  const cx = width * 0.5;
  const cy = height * 0.52;
  const camDist = 11.5 / Math.max(0.55, Math.min(1.85, zoom));
  const focal = Math.min(width, height) * 1.42;

  // Soft studio ground shadow ellipse
  const shadowY = cy + (height * 0.34) * Math.min(1.25, Math.max(0.75, zoom * 0.92));
  const shadowRx = width * 0.22 * zoom * cfg.scales.width;
  const shadowRy = height * 0.042 * zoom;
  const sg = ctx.createRadialGradient(cx, shadowY, shadowRx * 0.05, cx, shadowY, shadowRx);
  const shadowBase = theme === 'dark' ? 'rgba(0,0,0,0.42)' : 'rgba(25,27,29,0.18)';
  sg.addColorStop(0, shadowBase);
  sg.addColorStop(1, 'rgba(0,0,0,0)');
  ctx.fillStyle = sg;
  ctx.beginPath();
  ctx.ellipse(cx, shadowY, shadowRx, shadowRy, 0, 0, Math.PI * 2);
  ctx.fill();

  const parts = buildAvatarParts(cfg);
  const faces: ProjectedFace[] = [];

  for (const part of parts) {
    for (const def of BOX_FACE_DEFS) {
      const rn = rotateNormal(def.normal, yaw, pitch);
      // Backface culling (camera looks down -Z toward origin)
      if (rn[2] <= -0.02) continue;

      const pts: Array<[number, number]> = [];
      let sumZ = 0;
      for (const v of def.verts) {
        const wx = part.cx + v[0] * part.sx;
        const wy = part.cy + v[1] * part.sy;
        const wz = part.cz + v[2] * part.sz;
        const rp = rotatePoint([wx, wy, wz], yaw, pitch);
        const denom = Math.max(1.0, camDist - rp[2]);
        const scale = focal / denom;
        pts.push([cx + rp[0] * scale, cy - rp[1] * scale]);
        sumZ += rp[2];
      }

      const keyDiff = Math.max(0, dot3(rn, LIGHT_KEY));
      const rimDiff = Math.max(0, dot3(rn, LIGHT_RIM));
      const hemi = rn[1] * 0.5 + 0.5;
      const intensity = 0.56 + hemi * 0.18 + keyDiff * 0.42 + (part.isShiny ? Math.pow(keyDiff, 4) * 0.25 : 0);
      const fill = shadeHex(part.color, intensity, rimDiff * 0.85);
      const stroke = theme === 'dark' ? 'rgba(0,0,0,0.28)' : `rgba(25,27,29,${part.edgeAlpha ?? 0.14})`;

      let isHeadFront = false;
      let headCenter: [number, number] | undefined;
      let headRadius: number | undefined;
      if (part.isHead && part.isFrontFace && def.tag === 'front') {
        isHeadFront = true;
        const centerX = (pts[0][0] + pts[1][0] + pts[2][0] + pts[3][0]) * 0.25;
        const centerY = (pts[0][1] + pts[1][1] + pts[2][1] + pts[3][1]) * 0.25;
        headCenter = [centerX, centerY];
        headRadius = Math.hypot(pts[1][0] - pts[0][0], pts[1][1] - pts[0][1]) * 0.5;
      }

      faces.push({
        pts,
        depth: sumZ * 0.25,
        fill,
        stroke,
        isHeadFront,
        headCenter,
        headRadius,
      });
    }
  }

  // Painter's algorithm sort (far -> near)
  faces.sort((a, b) => a.depth - b.depth);

  ctx.lineJoin = 'round';
  for (const f of faces) {
    ctx.beginPath();
    ctx.moveTo(f.pts[0][0], f.pts[0][1]);
    ctx.lineTo(f.pts[1][0], f.pts[1][1]);
    ctx.lineTo(f.pts[2][0], f.pts[2][1]);
    ctx.lineTo(f.pts[3][0], f.pts[3][1]);
    ctx.closePath();
    ctx.fillStyle = f.fill;
    ctx.fill();
    ctx.strokeStyle = f.stroke;
    ctx.lineWidth = Math.max(0.75, width / 380);
    ctx.stroke();

    if (f.isHeadFront && f.headCenter && f.headRadius && f.headRadius > 8) {
      // Classic Roblox smile face projected cleanly onto front head quad
      const p0 = f.pts[0]; // bottom-left
      const p1 = f.pts[1]; // bottom-right
      const p2 = f.pts[2]; // top-right
      const p3 = f.pts[3]; // top-left
      const bilerp = (u: number, v: number): [number, number] => [
        (1 - u) * (1 - v) * p0[0] + u * (1 - v) * p1[0] + u * v * p2[0] + (1 - u) * v * p3[0],
        (1 - u) * (1 - v) * p0[1] + u * (1 - v) * p1[1] + u * v * p2[1] + (1 - u) * v * p3[1],
      ];

      const eyeR = Math.max(1.5, f.headRadius * 0.095);
      const lEye = bilerp(0.32, 0.6);
      const rEye = bilerp(0.68, 0.6);
      ctx.fillStyle = '#191B1D';
      ctx.beginPath();
      ctx.arc(lEye[0], lEye[1], eyeR, 0, Math.PI * 2);
      ctx.arc(rEye[0], rEye[1], eyeR, 0, Math.PI * 2);
      ctx.fill();

      const m0 = bilerp(0.3, 0.34);
      const mc = bilerp(0.5, 0.18);
      const m1 = bilerp(0.7, 0.34);
      ctx.strokeStyle = '#191B1D';
      ctx.lineWidth = Math.max(1.3, f.headRadius * 0.085);
      ctx.lineCap = 'round';
      ctx.beginPath();
      ctx.moveTo(m0[0], m0[1]);
      ctx.quadraticCurveTo(mc[0], mc[1], m1[0], m1[1]);
      ctx.stroke();
    }
  }
}

/* ============================================================================
 * LRU Thumbnail Cache & Public renderAvatarThumbnail(config, size)
 * ========================================================================== */

const THUMB_CACHE_MAX = 96;
const thumbCache = new Map<string, string>();

function configCacheKey(cfg: AvatarConfig, size: number): string {
  const c = cfg.bodyColors;
  const s = cfg.scales;
  const items = cfg.wearing.map((w) => `${w.itemKey}:${w.color || ''}`).join(',');
  return `${size}|${cfg.rigType}|${c.headColor}|${c.torsoColor}|${c.leftArmColor}|${c.rightArmColor}|${c.leftLegColor}|${c.rightLegColor}|${s.height}|${s.width}|${s.head}|${s.proportion}|${s.bodyType}|${items}`;
}

export function renderAvatarThumbnail(
  config: Partial<AvatarConfig> | AvatarConfig,
  size = 128,
): string {
  if (typeof document === 'undefined') return '';
  const safeSize = Math.max(32, Math.min(512, Math.round(size)));
  const clean = sanitizeAvatarConfig(config);
  const key = configCacheKey(clean, safeSize);

  const hit = thumbCache.get(key);
  if (hit) {
    // Refresh LRU order
    thumbCache.delete(key);
    thumbCache.set(key, hit);
    return hit;
  }

  const canvas = document.createElement('canvas');
  canvas.width = safeSize;
  canvas.height = safeSize;
  const ctx = canvas.getContext('2d');
  if (!ctx) return '';

  drawProjectedAvatar(ctx, safeSize, safeSize, clean, -0.34, 0.14, 1.02, 'light');
  const url = canvas.toDataURL('image/png');

  if (thumbCache.size >= THUMB_CACHE_MAX) {
    const oldest = thumbCache.keys().next().value;
    if (oldest !== undefined) thumbCache.delete(oldest);
  }
  thumbCache.set(key, url);
  return url;
}

export function clearAvatarThumbnailCache(): void {
  thumbCache.clear();
}

/* ============================================================================
 * Interactive High-DPI Turntable Avatar Renderer (0% Idle CPU)
 * ========================================================================== */

function detectTheme(): 'light' | 'dark' {
  if (typeof document === 'undefined') return 'light';
  return document.documentElement.getAttribute('data-theme') === 'dark' ? 'dark' : 'light';
}

export function mountAvatarRenderer(
  container: HTMLElement,
  initialConfig: Partial<AvatarConfig> = DEFAULT_AVATAR_CONFIG,
  opts: AvatarRendererOptions = {},
): AvatarRendererHandle {
  let config = sanitizeAvatarConfig(initialConfig);
  let mode: AvatarRenderMode = opts.initialMode === '2d' ? '2d' : '3d';
  let theme: 'light' | 'dark' | 'transparent' = opts.background ?? detectTheme();

  const DEFAULT_YAW = -0.36;
  const DEFAULT_PITCH = 0.14;
  const DEFAULT_ZOOM = 1.02;

  let yaw = DEFAULT_YAW;
  let pitch = DEFAULT_PITCH;
  let zoom = DEFAULT_ZOOM;
  let targetYaw = DEFAULT_YAW;
  let targetPitch = DEFAULT_PITCH;
  let targetZoom = DEFAULT_ZOOM;

  let dragging = false;
  let lastX = 0;
  let lastY = 0;
  let rafId = 0;
  let disposed = false;

  const canvas = document.createElement('canvas');
  canvas.className = 'rbx-av-canvas';
  canvas.style.width = '100%';
  canvas.style.height = '100%';
  canvas.style.display = 'block';
  canvas.style.cursor = mode === '3d' ? 'grab' : 'default';
  canvas.style.touchAction = 'none';
  canvas.setAttribute('aria-label', 'Interactive avatar preview canvas');

  // Clear safely without innerHTML
  while (container.firstChild) {
    container.removeChild(container.firstChild);
  }
  container.appendChild(canvas);

  const ctx = canvas.getContext('2d');
  let logicalW = Math.max(120, container.clientWidth || 340);
  let logicalH = Math.max(120, container.clientHeight || 380);

  function syncCanvasSize(): void {
    const rect = container.getBoundingClientRect();
    logicalW = Math.max(120, Math.round(rect.width || container.clientWidth || 340));
    logicalH = Math.max(120, Math.round(rect.height || container.clientHeight || 380));
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    const pw = Math.round(logicalW * dpr);
    const ph = Math.round(logicalH * dpr);
    if (canvas.width !== pw || canvas.height !== ph) {
      canvas.width = pw;
      canvas.height = ph;
    }
    if (ctx) {
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    }
  }

  function renderFrame(): void {
    if (!ctx || disposed) return;
    if (mode === '2d') {
      drawProjectedAvatar(ctx, logicalW, logicalH, config, -0.06, 0.05, 1.04, theme);
    } else {
      drawProjectedAvatar(ctx, logicalW, logicalH, config, yaw, pitch, zoom, theme);
    }
  }

  function tick(): void {
    rafId = 0;
    if (disposed) return;

    const dyaw = targetYaw - yaw;
    const dpitch = targetPitch - pitch;
    const dzoom = targetZoom - zoom;

    yaw += dyaw * 0.22;
    pitch += dpitch * 0.22;
    zoom += dzoom * 0.22;

    renderFrame();

    const moving =
      Math.abs(dyaw) > 0.0015 || Math.abs(dpitch) > 0.0015 || Math.abs(dzoom) > 0.0015;
    if (moving || dragging) {
      rafId = window.requestAnimationFrame(tick);
    } else {
      yaw = targetYaw;
      pitch = targetPitch;
      zoom = targetZoom;
      renderFrame();
    }
  }

  function schedule(): void {
    if (disposed || rafId) return;
    rafId = window.requestAnimationFrame(tick);
  }

  function onPointerDown(e: PointerEvent): void {
    if (mode !== '3d' || e.button !== 0) return;
    dragging = true;
    lastX = e.clientX;
    lastY = e.clientY;
    canvas.style.cursor = 'grabbing';
    try {
      canvas.setPointerCapture(e.pointerId);
    } catch {
      // ignore synthetic events
    }
    schedule();
  }

  function onPointerMove(e: PointerEvent): void {
    if (!dragging || mode !== '3d') return;
    const dx = e.clientX - lastX;
    const dy = e.clientY - lastY;
    lastX = e.clientX;
    lastY = e.clientY;
    targetYaw += dx * 0.011;
    targetPitch = Math.max(-0.55, Math.min(0.65, targetPitch + dy * 0.008));
    schedule();
  }

  function onPointerUp(e: PointerEvent): void {
    if (!dragging) return;
    dragging = false;
    canvas.style.cursor = mode === '3d' ? 'grab' : 'default';
    try {
      canvas.releasePointerCapture(e.pointerId);
    } catch {
      // ignore
    }
    schedule();
  }

  function onWheel(e: WheelEvent): void {
    if (mode !== '3d') return;
    e.preventDefault();
    const factor = e.deltaY > 0 ? -0.08 : 0.08;
    targetZoom = Math.max(0.65, Math.min(1.65, targetZoom + factor));
    schedule();
  }

  canvas.addEventListener('pointerdown', onPointerDown);
  window.addEventListener('pointermove', onPointerMove);
  window.addEventListener('pointerup', onPointerUp);
  window.addEventListener('pointercancel', onPointerUp);
  canvas.addEventListener('wheel', onWheel, { passive: false });

  let resizeObserver: ResizeObserver | null = null;
  let resizeRaf = 0;
  if (typeof ResizeObserver !== 'undefined') {
    resizeObserver = new ResizeObserver(() => {
      if (disposed || resizeRaf) return;
      resizeRaf = window.requestAnimationFrame(() => {
        resizeRaf = 0;
        if (disposed) return;
        syncCanvasSize();
        renderFrame();
      });
    });
    resizeObserver.observe(container);
  }

  let themeObserver: MutationObserver | null = null;
  if (!opts.background && typeof MutationObserver !== 'undefined') {
    themeObserver = new MutationObserver(() => {
      theme = detectTheme();
      renderFrame();
    });
    themeObserver.observe(document.documentElement, {
      attributes: true,
      attributeFilter: ['data-theme'],
    });
  }

  syncCanvasSize();
  renderFrame();

  return {
    update(partial) {
      const merged: Partial<AvatarConfig> = {
        ...config,
        ...partial,
        bodyColors: {
          ...config.bodyColors,
          ...(partial.bodyColors || {}),
        },
        scales: {
          ...config.scales,
          ...(partial.scales || {}),
        },
        wearing: partial.wearing !== undefined ? partial.wearing : config.wearing,
      };
      config = sanitizeAvatarConfig(merged);
      renderFrame();
    },
    getConfig() {
      return {
        rigType: config.rigType,
        bodyColors: { ...config.bodyColors },
        scales: { ...config.scales },
        wearing: config.wearing.map((w) => ({ ...w })),
        animation: config.animation,
      };
    },
    setMode(next) {
      mode = next === '2d' ? '2d' : '3d';
      canvas.style.cursor = mode === '3d' ? 'grab' : 'default';
      renderFrame();
      opts.onModeChange?.(mode);
    },
    getMode() {
      return mode;
    },
    setRig(rig) {
      config.rigType = sanitizeRigType(rig);
      renderFrame();
      opts.onRigChange?.(config.rigType);
    },
    resetCamera() {
      targetYaw = DEFAULT_YAW;
      targetPitch = DEFAULT_PITCH;
      targetZoom = DEFAULT_ZOOM;
      schedule();
    },
    zoomBy(delta) {
      targetZoom = Math.max(0.65, Math.min(1.65, targetZoom + delta));
      schedule();
    },
    renderNow() {
      renderFrame();
    },
    dispose() {
      disposed = true;
      if (rafId) {
        window.cancelAnimationFrame(rafId);
        rafId = 0;
      }
      if (resizeRaf) {
        window.cancelAnimationFrame(resizeRaf);
        resizeRaf = 0;
      }
      canvas.removeEventListener('pointerdown', onPointerDown);
      window.removeEventListener('pointermove', onPointerMove);
      window.removeEventListener('pointerup', onPointerUp);
      window.removeEventListener('pointercancel', onPointerUp);
      canvas.removeEventListener('wheel', onWheel);
      resizeObserver?.disconnect();
      themeObserver?.disconnect();
      if (canvas.parentElement === container) {
        container.removeChild(canvas);
      }
    },
  };
}
