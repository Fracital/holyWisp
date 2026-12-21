/**
 * Zero-dependency WebGL1 Interactive 3D Catalog-Item Turntable Preview (strict TypeScript)
 * with graceful 2D <canvas> fallback.
 *
 * Supports stylized 3D geometry for:
 *  - Hats (Crown, Valkyrie, Dominus/Hood, Fedora/Top Hat, Wizard, Helmet, Cap)
 *  - Accessories (Wings, Cape, Glasses/Visor, Headphones, Halo, Shoulder/Neck)
 *  - Gear (Sword/Blade, Staff/Wand, Blaster, Shield)
 *  - Heads & Faces (Sculpted Roblox Head on pedestal)
 *  - Bundles & Clothing (Miniature R15 figure / display mannequin)
 */

import {
  createInteractiveStage,
  hashColorCss,
  hashColorRgb,
  mixRgb,
  parseColorToRgb,
  shadeRgb,
} from './avatar_3d';
import type { PartDrawCall, RenderMode, RgbColor } from './avatar_3d';

/* ============================================================================
 * Public Types
 * ========================================================================== */

export type ItemPreviewArchetype =
  | 'crown'
  | 'valkyrie'
  | 'dominus'
  | 'wizard'
  | 'fedora'
  | 'helmet'
  | 'wings'
  | 'cape'
  | 'glasses'
  | 'headphones'
  | 'halo'
  | 'sword'
  | 'staff'
  | 'blaster'
  | 'shield'
  | 'head'
  | 'bundle'
  | 'shirt'
  | 'pants'
  | 'accessory';

export interface ItemPreviewSpec {
  itemKey?: string;
  title?: string;
  name?: string;
  category?: string;
  subcategory?: string;
  itemType?: string;
  color?: string;
  accentColor?: string;
  isLimited?: boolean;
}

export interface ItemPreview3DOptions {
  autoRotate?: boolean;
  initialMode?: RenderMode;
  showControls?: boolean;
  background?: string;
  onModeChange?: (mode: RenderMode) => void;
}

export interface ItemPreview3DHandle {
  update(item: ItemPreviewSpec, opts?: Partial<ItemPreview3DOptions>): void;
  setMode(mode: RenderMode): void;
  getMode(): RenderMode;
  setAutoRotate(enabled: boolean): void;
  resetCamera(): void;
  getArchetype(): ItemPreviewArchetype;
  isWebGLSupported(): boolean;
  dispose(): void;
}

/* ============================================================================
 * Archetype Classification & Color Resolution
 * ========================================================================== */

interface ResolvedItem {
  key: string;
  title: string;
  badge: string;
  archetype: ItemPreviewArchetype;
  primary: RgbColor;
  accent: RgbColor;
  primaryCss: string;
  accentCss: string;
  isLimited: boolean;
}

export function classifyItemArchetype(item: ItemPreviewSpec): ItemPreviewArchetype {
  const text = `${item.itemKey || ''} ${item.title || ''} ${item.name || ''} ${item.category || ''} ${item.subcategory || ''} ${item.itemType || ''}`.toLowerCase();

  if (/crown|tiara|diadem/.test(text)) return 'crown';
  if (/valk/.test(text)) return 'valkyrie';
  if (/dominus|cowl|hood/.test(text)) return 'dominus';
  if (/wizard|witch|mage|cone/.test(text)) return 'wizard';
  if (/fedora|tophat|top hat|bowler|cap|hat|beanie/.test(text)) return 'fedora';
  if (/helm|knight|visor helm/.test(text)) return 'helmet';
  if (/wing/.test(text)) return 'wings';
  if (/cape|cloak|scarf/.test(text)) return 'cape';
  if (/glass|shade|visor|goggle|monocle/.test(text)) return 'glasses';
  if (/headphone|earphone|headset/.test(text)) return 'headphones';
  if (/halo|aura|ring/.test(text)) return 'halo';
  if (/sword|blade|katana|dagger|saber|claymore/.test(text)) return 'sword';
  if (/staff|wand|scepter|rod/.test(text)) return 'staff';
  if (/blaster|gun|laser|cannon|launcher|ray/.test(text)) return 'blaster';
  if (/shield|buckler|aegis/.test(text)) return 'shield';
  if (/bundle|package|character|korblox|headless|avatar/.test(text)) return 'bundle';
  if (/head|face|smile|expression/.test(text)) return 'head';
  if (/shirt|hoodie|jacket|coat|vest|sweater|tee|tshirt|armor/.test(text)) return 'shirt';
  if (/pant|jean|short|trouser/.test(text)) return 'pants';
  if (/gear|tool|weapon/.test(text)) return 'sword';
  return 'accessory';
}

function archetypeBadge(arch: ItemPreviewArchetype, isLimited: boolean): string {
  const labels: Record<ItemPreviewArchetype, string> = {
    crown: 'Hat',
    valkyrie: 'Hat',
    dominus: 'Hat',
    wizard: 'Hat',
    fedora: 'Hat',
    helmet: 'Hat',
    wings: 'Back',
    cape: 'Back',
    glasses: 'Face',
    headphones: 'Accessory',
    halo: 'Accessory',
    sword: 'Gear',
    staff: 'Gear',
    blaster: 'Gear',
    shield: 'Gear',
    head: 'Head',
    bundle: 'Bundle',
    shirt: 'Clothing',
    pants: 'Clothing',
    accessory: 'Accessory',
  };
  return isLimited ? `${labels[arch]} · LTD` : labels[arch];
}

function resolveItem(item: ItemPreviewSpec): ResolvedItem {
  const key = String(item.itemKey || item.title || item.name || 'catalog-item').trim();
  const title = String(item.title || item.name || item.itemKey || 'Catalog Item').trim();
  const archetype = classifyItemArchetype(item);

  const primary = item.color ? parseColorToRgb(item.color) : hashColorRgb(key, 66, 48);
  const accent = item.accentColor
    ? parseColorToRgb(item.accentColor)
    : hashColorRgb(`${key}:accent`, 72, 60);
  const primaryCss = item.color || hashColorCss(key, 66, 48);
  const accentCss = item.accentColor || hashColorCss(`${key}:accent`, 72, 60);
  const isLimited = Boolean(item.isLimited);

  return {
    key,
    title,
    badge: archetypeBadge(archetype, isLimited),
    archetype,
    primary,
    accent,
    primaryCss,
    accentCss,
    isLimited,
  };
}

/* ============================================================================
 * 3D Turntable Geometry Builders per Archetype
 * ========================================================================== */

function buildItemDrawCalls(item: ResolvedItem, t: number): PartDrawCall[] {
  const calls: PartDrawCall[] = [];
  const bob = Math.sin(t * 2.0) * 0.06;
  const c = item.primary;
  const a = item.accent;
  const gold: RgbColor = [0.96, 0.78, 0.24];
  const silver: RgbColor = [0.82, 0.86, 0.92];
  const dark: RgbColor = [0.16, 0.18, 0.22];

  // Soft floor shadow disc
  calls.push({
    primitive: 'disc',
    pos: [0, 0.002, 0],
    scale: [1.55, 1, 1.55],
    color: [0.09, 0.11, 0.16],
    alpha: 0.22,
    mode: 1,
  });

  // Subtle studio turntable plinth for limited items or bundles/heads
  if (item.isLimited || item.archetype === 'bundle' || item.archetype === 'head') {
    calls.push({
      primitive: 'cylinder',
      pos: [0, 0.08, 0],
      scale: [2.1, 0.14, 2.1],
      color: item.isLimited ? [0.22, 0.24, 0.29] : [0.85, 0.88, 0.92],
      spec: 0.65,
      shininess: 64,
    });
    if (item.isLimited) {
      calls.push({
        primitive: 'torus',
        pos: [0, 0.14, 0],
        scale: [2.05, 0.35, 2.05],
        color: gold,
        spec: 0.85,
        shininess: 96,
      });
    }
  }

  const cy = 1.25 + bob;

  switch (item.archetype) {
    case 'crown': {
      calls.push({
        primitive: 'cylinder',
        pos: [0, cy - 0.12, 0],
        scale: [1.75, 0.45, 1.75],
        color: gold,
        spec: 0.82,
        shininess: 84,
      });
      calls.push({
        primitive: 'torus',
        pos: [0, cy - 0.32, 0],
        scale: [1.72, 0.55, 1.72],
        color: shadeRgb(gold, 0.88),
        spec: 0.82,
      });
      for (let i = 0; i < 6; i++) {
        const ang = (i / 6) * Math.PI * 2;
        calls.push({
          primitive: 'cone',
          pos: [Math.sin(ang) * 0.72, cy + 0.32, Math.cos(ang) * 0.72],
          scale: [0.36, 0.62, 0.36],
          color: gold,
          spec: 0.85,
          shininess: 90,
        });
        calls.push({
          primitive: 'sphere',
          pos: [Math.sin(ang) * 0.88, cy - 0.1, Math.cos(ang) * 0.88],
          scale: [0.22, 0.22, 0.14],
          color: i % 2 === 0 ? c : a,
          spec: 0.92,
          shininess: 96,
        });
      }
      break;
    }

    case 'valkyrie': {
      const wingCol = mixRgb(c, [0.97, 0.92, 0.76], 0.52);
      calls.push({
        primitive: 'sphere',
        pos: [0, cy, 0],
        scale: [1.55, 1.22, 1.55],
        color: c,
        spec: 0.72,
        shininess: 72,
      });
      calls.push({
        primitive: 'torus',
        pos: [0, cy - 0.28, 0],
        scale: [1.56, 0.52, 1.56],
        color: gold,
        spec: 0.8,
      });
      for (const side of [-1, 1]) {
        calls.push({
          primitive: 'bevelBox',
          pos: [side * 1.05, cy + 0.34, -0.08],
          rot: [0.22, side * -0.24, side * -0.52],
          scale: [1.18, 0.24, 0.52],
          color: wingCol,
          spec: 0.78,
        });
        calls.push({
          primitive: 'bevelBox',
          pos: [side * 1.25, cy + 0.66, -0.18],
          rot: [0.28, side * -0.32, side * -0.74],
          scale: [1.05, 0.2, 0.42],
          color: wingCol,
          spec: 0.78,
        });
      }
      break;
    }

    case 'dominus': {
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy + 0.05, -0.06],
        scale: [1.65, 1.58, 1.58],
        color: c,
        spec: 0.55,
      });
      // Deep shadowed face cavity
      calls.push({
        primitive: 'box',
        pos: [0, cy + 0.02, 0.52],
        scale: [1.04, 1.12, 0.62],
        color: [0.05, 0.05, 0.07],
        mode: 2,
      });
      calls.push({
        primitive: 'cone',
        pos: [0, cy + 1.04, -0.14],
        rot: [-0.26, 0, 0],
        scale: [1.58, 0.72, 1.58],
        color: shadeRgb(c, 0.86),
      });
      // Twin gold collar clasps + subtle side wings
      for (const side of [-1, 1]) {
        calls.push({
          primitive: 'sphere',
          pos: [side * 0.66, cy - 0.66, 0.54],
          scale: [0.28, 0.28, 0.28],
          color: gold,
          spec: 0.85,
        });
        calls.push({
          primitive: 'bevelBox',
          pos: [side * 1.08, cy + 0.2, -0.16],
          rot: [0.1, side * -0.2, side * -0.35],
          scale: [0.72, 0.22, 0.46],
          color: a,
          spec: 0.65,
        });
      }
      break;
    }

    case 'wizard': {
      calls.push({
        primitive: 'cylinder',
        pos: [0, cy - 0.36, 0],
        scale: [2.4, 0.14, 2.4],
        color: c,
      });
      calls.push({
        primitive: 'cone',
        pos: [0, cy + 0.46, -0.06],
        rot: [-0.14, 0, 0.08],
        scale: [1.42, 1.65, 1.42],
        color: c,
      });
      calls.push({
        primitive: 'cylinder',
        pos: [0, cy - 0.2, 0],
        scale: [1.46, 0.2, 1.46],
        color: gold,
        spec: 0.8,
      });
      break;
    }

    case 'fedora': {
      calls.push({
        primitive: 'cylinder',
        pos: [0, cy - 0.28, 0],
        scale: [2.25, 0.15, 2.25],
        color: c,
      });
      calls.push({
        primitive: 'cylinder',
        pos: [0, cy + 0.18, 0],
        scale: [1.45, 0.84, 1.45],
        color: c,
      });
      calls.push({
        primitive: 'cylinder',
        pos: [0, cy - 0.08, 0],
        scale: [1.5, 0.2, 1.5],
        color: shadeRgb(a, 0.6),
        spec: 0.55,
      });
      break;
    }

    case 'helmet': {
      calls.push({
        primitive: 'sphere',
        pos: [0, cy + 0.08, 0],
        scale: [1.62, 1.48, 1.62],
        color: c,
        spec: 0.72,
        shininess: 76,
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy - 0.02, 0.62],
        scale: [1.14, 0.44, 0.48],
        color: dark,
        spec: 0.9,
        shininess: 96,
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy + 0.82, -0.04],
        scale: [0.22, 0.34, 1.38],
        color: a,
        spec: 0.75,
      });
      break;
    }

    case 'wings': {
      for (const side of [-1, 1]) {
        calls.push({
          primitive: 'bevelBox',
          pos: [side * 0.92, cy + 0.26, 0],
          rot: [0.12, side * 0.32, side * 0.26],
          scale: [1.55, 0.62, 0.14],
          color: c,
          spec: 0.6,
        });
        calls.push({
          primitive: 'bevelBox',
          pos: [side * 0.76, cy - 0.22, 0.04],
          rot: [0.14, side * 0.26, side * -0.18],
          scale: [1.22, 0.46, 0.12],
          color: mixRgb(c, a, 0.45),
        });
      }
      calls.push({
        primitive: 'sphere',
        pos: [0, cy + 0.06, 0.08],
        scale: [0.42, 0.42, 0.28],
        color: gold,
        spec: 0.8,
      });
      break;
    }

    case 'cape': {
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy - 0.06, 0],
        rot: [0.16, 0, 0],
        scale: [1.58, 1.95, 0.14],
        color: c,
        spec: 0.25,
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy + 0.88, 0.12],
        scale: [1.66, 0.24, 0.34],
        color: shadeRgb(c, 0.72),
      });
      calls.push({
        primitive: 'sphere',
        pos: [0, cy + 0.86, 0.3],
        scale: [0.26, 0.26, 0.18],
        color: gold,
        spec: 0.85,
      });
      break;
    }

    case 'glasses': {
      for (const side of [-1, 1]) {
        calls.push({
          primitive: 'bevelBox',
          pos: [side * 0.56, cy, 0.45],
          scale: [0.84, 0.48, 0.12],
          color: dark,
          spec: 0.92,
          shininess: 96,
        });
        calls.push({
          primitive: 'bevelBox',
          pos: [side * 0.98, cy + 0.06, -0.15],
          scale: [0.1, 0.12, 1.25],
          color: c,
        });
      }
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy + 0.14, 0.46],
        scale: [1.96, 0.12, 0.14],
        color: c,
        spec: 0.7,
      });
      break;
    }

    case 'headphones': {
      calls.push({
        primitive: 'torus',
        pos: [0, cy + 0.22, 0],
        rot: [Math.PI * 0.5, 0, 0],
        scale: [1.55, 0.5, 1.55],
        color: c,
        spec: 0.6,
      });
      for (const side of [-1, 1]) {
        calls.push({
          primitive: 'cylinder',
          pos: [side * 0.84, cy - 0.12, 0],
          rot: [0, 0, Math.PI * 0.5],
          scale: [0.78, 0.34, 0.78],
          color: dark,
          spec: 0.5,
        });
        calls.push({
          primitive: 'cylinder',
          pos: [side * 0.96, cy - 0.12, 0],
          rot: [0, 0, Math.PI * 0.5],
          scale: [0.56, 0.18, 0.56],
          color: a,
          spec: 0.8,
        });
      }
      break;
    }

    case 'halo': {
      calls.push({
        primitive: 'torus',
        pos: [0, cy + 0.1, 0],
        rot: [0.22, 0, 0],
        scale: [1.85, 0.9, 1.85],
        color: mixRgb(c, [1.0, 0.94, 0.6], 0.5),
        mode: 2,
      });
      break;
    }

    case 'sword': {
      const tilt = 0.45;
      // Pommel + grip
      calls.push({
        primitive: 'sphere',
        pos: [-0.52, cy - 0.78, 0],
        scale: [0.28, 0.28, 0.28],
        color: gold,
        spec: 0.85,
      });
      calls.push({
        primitive: 'cylinder',
        pos: [-0.36, cy - 0.54, 0],
        rot: [0, 0, -tilt],
        scale: [0.16, 0.58, 0.16],
        color: dark,
      });
      // Crossguard
      calls.push({
        primitive: 'bevelBox',
        pos: [-0.18, cy - 0.26, 0],
        rot: [0, 0, -tilt],
        scale: [0.92, 0.16, 0.26],
        color: c,
        spec: 0.78,
      });
      // Blade
      calls.push({
        primitive: 'bevelBox',
        pos: [0.34, cy + 0.52, 0],
        rot: [0, 0, -tilt],
        scale: [0.24, 1.86, 0.08],
        color: silver,
        spec: 0.95,
        shininess: 100,
      });
      break;
    }

    case 'staff': {
      calls.push({
        primitive: 'cylinder',
        pos: [0, cy - 0.05, 0],
        rot: [0, 0, -0.18],
        scale: [0.16, 2.35, 0.16],
        color: [0.42, 0.28, 0.18],
      });
      calls.push({
        primitive: 'torus',
        pos: [0.2, cy + 0.95, 0],
        rot: [Math.PI * 0.5, 0, -0.18],
        scale: [0.58, 0.45, 0.58],
        color: gold,
        spec: 0.85,
      });
      calls.push({
        primitive: 'sphere',
        pos: [0.2, cy + 0.95, 0],
        scale: [0.48, 0.48, 0.48],
        color: c,
        mode: 2,
      });
      break;
    }

    case 'blaster': {
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy + 0.1, 0],
        scale: [0.44, 0.52, 1.56],
        color: c,
        spec: 0.72,
      });
      calls.push({
        primitive: 'cylinder',
        pos: [0, cy + 0.18, 0.96],
        rot: [Math.PI * 0.5, 0, 0],
        scale: [0.26, 0.65, 0.26],
        color: dark,
        spec: 0.85,
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy - 0.36, -0.34],
        rot: [0.28, 0, 0],
        scale: [0.3, 0.66, 0.36],
        color: dark,
      });
      calls.push({
        primitive: 'sphere',
        pos: [0, cy + 0.18, 1.3],
        scale: [0.2, 0.2, 0.2],
        color: a,
        mode: 2,
      });
      break;
    }

    case 'shield': {
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy, 0],
        scale: [1.56, 1.82, 0.18],
        color: c,
        spec: 0.65,
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy, 0.08],
        scale: [1.18, 1.44, 0.1],
        color: shadeRgb(c, 0.75),
      });
      calls.push({
        primitive: 'sphere',
        pos: [0, cy + 0.06, 0.16],
        scale: [0.46, 0.46, 0.24],
        color: gold,
        spec: 0.9,
      });
      break;
    }

    case 'head': {
      const hy = cy - 0.05;
      calls.push({
        primitive: 'head',
        pos: [0, hy, 0],
        scale: [1.45, 1.38, 1.45],
        color: c,
        spec: 0.48,
        shininess: 56,
      });
      // Classic eyes + smile
      calls.push({
        primitive: 'sphere',
        pos: [-0.25, hy + 0.12, 0.73],
        scale: [0.16, 0.2, 0.06],
        color: [0.09, 0.1, 0.12],
        mode: 2,
      });
      calls.push({
        primitive: 'sphere',
        pos: [0.25, hy + 0.12, 0.73],
        scale: [0.16, 0.2, 0.06],
        color: [0.09, 0.1, 0.12],
        mode: 2,
      });
      calls.push({
        primitive: 'box',
        pos: [0, hy - 0.22, 0.73],
        scale: [0.34, 0.08, 0.06],
        color: [0.09, 0.1, 0.12],
        mode: 2,
      });
      break;
    }

    case 'bundle': {
      // Stylized miniature R15 figure on plinth
      const base = 0.16;
      const skin: RgbColor = [0.88, 0.9, 0.94];
      calls.push({ primitive: 'bevelBox', pos: [-0.24, base + 0.42, 0], scale: [0.38, 0.82, 0.38], color: shadeRgb(c, 0.76) });
      calls.push({ primitive: 'bevelBox', pos: [0.24, base + 0.42, 0], scale: [0.38, 0.82, 0.38], color: shadeRgb(c, 0.76) });
      calls.push({ primitive: 'bevelBox', pos: [0, base + 1.24, 0], scale: [0.88, 0.82, 0.46], color: c });
      calls.push({ primitive: 'bevelBox', pos: [-0.66, base + 1.22, 0], scale: [0.36, 0.8, 0.36], color: a });
      calls.push({ primitive: 'bevelBox', pos: [0.66, base + 1.22, 0], scale: [0.36, 0.8, 0.36], color: a });
      calls.push({ primitive: 'head', pos: [0, base + 1.94, 0], scale: [0.54, 0.52, 0.54], color: skin });
      break;
    }

    case 'shirt': {
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy, 0],
        scale: [1.34, 1.38, 0.66],
        color: c,
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [-0.94, cy + 0.16, 0],
        rot: [0, 0, 0.18],
        scale: [0.54, 0.96, 0.54],
        color: shadeRgb(c, 0.94),
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [0.94, cy + 0.16, 0],
        rot: [0, 0, -0.18],
        scale: [0.54, 0.96, 0.54],
        color: shadeRgb(c, 0.94),
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy + 0.68, 0],
        scale: [0.58, 0.18, 0.46],
        color: a,
      });
      break;
    }

    case 'pants': {
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy + 0.48, 0],
        scale: [1.28, 0.42, 0.64],
        color: c,
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [-0.34, cy - 0.28, 0],
        scale: [0.56, 1.24, 0.58],
        color: c,
      });
      calls.push({
        primitive: 'bevelBox',
        pos: [0.34, cy - 0.28, 0],
        scale: [0.56, 1.24, 0.58],
        color: c,
      });
      calls.push({
        primitive: 'box',
        pos: [0, cy + 0.62, 0],
        scale: [1.32, 0.14, 0.68],
        color: dark,
        spec: 0.65,
      });
      break;
    }

    default: {
      // Stylized geometric emblem / crate accessory
      calls.push({
        primitive: 'bevelBox',
        pos: [0, cy, 0],
        rot: [0.25, 0.4, 0.15],
        scale: [1.26, 1.26, 1.26],
        color: c,
        spec: 0.62,
      });
      calls.push({
        primitive: 'torus',
        pos: [0, cy, 0],
        rot: [0.65, 0.2, 0.3],
        scale: [1.75, 0.45, 1.75],
        color: a,
        spec: 0.8,
      });
      break;
    }
  }

  return calls;
}

/* ============================================================================
 * 2D <canvas> Fallback Renderer for Catalog Items
 * ========================================================================== */

function renderItem2DFallback(canvas: HTMLCanvasElement, item: ResolvedItem): void {
  const ctx = canvas.getContext('2d');
  if (!ctx) return;

  const W = canvas.width;
  const H = canvas.height;
  ctx.clearRect(0, 0, W, H);

  const bg = ctx.createLinearGradient(0, 0, 0, H);
  bg.addColorStop(0, '#f2f4f8');
  bg.addColorStop(1, '#d8dfe9');
  ctx.fillStyle = bg;
  ctx.fillRect(0, 0, W, H);

  const cx = W * 0.5;
  const cy = H * 0.5;
  const u = Math.min(W, H) / 240;

  // Soft floor shadow
  ctx.fillStyle = 'rgba(25, 27, 29, 0.14)';
  ctx.beginPath();
  ctx.ellipse(cx, cy + 68 * u, 54 * u, 11 * u, 0, 0, Math.PI * 2);
  ctx.fill();

  ctx.save();
  ctx.translate(cx, cy - 4 * u);
  ctx.strokeStyle = 'rgba(25, 27, 29, 0.28)';
  ctx.lineWidth = Math.max(1.5, 2 * u);

  if (item.archetype === 'crown') {
    ctx.fillStyle = '#f5c738';
    ctx.beginPath();
    ctx.moveTo(-48 * u, 28 * u);
    ctx.lineTo(-56 * u, -24 * u);
    ctx.lineTo(-20 * u, 2 * u);
    ctx.lineTo(0, -38 * u);
    ctx.lineTo(20 * u, 2 * u);
    ctx.lineTo(56 * u, -24 * u);
    ctx.lineTo(48 * u, 28 * u);
    ctx.closePath();
    ctx.fill();
    ctx.stroke();
  } else if (item.archetype === 'sword' || item.archetype === 'staff') {
    ctx.rotate(-0.45);
    ctx.fillStyle = '#3c4049';
    ctx.fillRect(-7 * u, 16 * u, 14 * u, 30 * u);
    ctx.fillStyle = item.primaryCss;
    ctx.fillRect(-26 * u, 8 * u, 52 * u, 11 * u);
    ctx.fillStyle = item.archetype === 'sword' ? '#d4dbe6' : item.accentCss;
    ctx.fillRect(-8 * u, -66 * u, 16 * u, 74 * u);
    ctx.strokeRect(-8 * u, -66 * u, 16 * u, 74 * u);
  } else if (item.archetype === 'head') {
    ctx.fillStyle = item.primaryCss;
    ctx.beginPath();
    ctx.roundRect(-42 * u, -42 * u, 84 * u, 84 * u, 24 * u);
    ctx.fill();
    ctx.stroke();
    ctx.fillStyle = '#191b1d';
    ctx.beginPath();
    ctx.arc(-15 * u, -8 * u, 5 * u, 0, Math.PI * 2);
    ctx.arc(15 * u, -8 * u, 5 * u, 0, Math.PI * 2);
    ctx.fill();
    ctx.beginPath();
    ctx.lineWidth = 3 * u;
    ctx.arc(0, 8 * u, 15 * u, 0.15 * Math.PI, 0.85 * Math.PI);
    ctx.stroke();
  } else {
    // Stylized rounded silhouette for hats, accessories, clothing, bundles
    ctx.fillStyle = item.primaryCss;
    ctx.beginPath();
    ctx.roundRect(-48 * u, -34 * u, 96 * u, 68 * u, 16 * u);
    ctx.fill();
    ctx.stroke();

    ctx.fillStyle = item.accentCss;
    ctx.beginPath();
    ctx.roundRect(-34 * u, -10 * u, 68 * u, 16 * u, 8 * u);
    ctx.fill();
  }

  ctx.restore();

  // Subtle title caption at bottom
  ctx.fillStyle = '#191b1d';
  ctx.font = `700 ${Math.max(10, Math.round(12 * u))}px "Builder Sans", sans-serif`;
  ctx.textAlign = 'center';
  ctx.textBaseline = 'bottom';
  const label = item.title.length > 26 ? `${item.title.slice(0, 25)}…` : item.title;
  ctx.fillText(label, cx, H - 12 * u);
}

/* ============================================================================
 * Public Entrypoint: mountItemPreview3D
 * ========================================================================== */

export function mountItemPreview3D(
  container: HTMLElement,
  item: ItemPreviewSpec,
  opts: ItemPreview3DOptions = {},
): ItemPreview3DHandle {
  let resolved = resolveItem(item);

  const stage = createInteractiveStage({
    container,
    camera: {
      defaultYaw: 0.45,
      defaultPitch: 0.24,
      defaultDist: 6.2,
      targetY: 1.18,
      minDist: 3.1,
      maxDist: 11.5,
      fovDeg: 35,
    },
    initialMode: opts.initialMode,
    autoRotate: opts.autoRotate !== false,
    showControls: opts.showControls,
    background: opts.background,
    badgeText: resolved.badge,
    onModeChange: opts.onModeChange,
    getDrawCalls: (timeSec) => buildItemDrawCalls(resolved, timeSec),
    render2D: (canvas) => renderItem2DFallback(canvas, resolved),
  });

  return {
    update(nextItem: ItemPreviewSpec, nextOpts?: Partial<ItemPreview3DOptions>): void {
      resolved = resolveItem(nextItem);
      stage.setBadge(resolved.badge);
      if (nextOpts && typeof nextOpts.autoRotate === 'boolean') {
        stage.setAutoRotate(nextOpts.autoRotate);
      }
      if (nextOpts && nextOpts.initialMode) {
        stage.setMode(nextOpts.initialMode);
      }
      stage.requestRender();
    },
    setMode: (m) => stage.setMode(m),
    getMode: () => stage.getMode(),
    setAutoRotate: (en) => stage.setAutoRotate(en),
    resetCamera: () => stage.resetCamera(),
    getArchetype: () => resolved.archetype,
    isWebGLSupported: () => stage.isWebGLSupported(),
    dispose: () => stage.dispose(),
  };
}
