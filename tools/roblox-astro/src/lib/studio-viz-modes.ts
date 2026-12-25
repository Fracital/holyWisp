// Modern Studio VisualizationModeService overlays, CollectionService tag editor,
// AnnotationsService / WorkspaceAnnotation store, and real-time Scene Analysis.
// Class and member names follow Roblox-Client-Tracker Full-API-Dump.json.

export type Vec3Tuple = [number, number, number];
export type RgbaColor = [number, number, number, number];

export type VisualizationCategoryId = 'geometry' | 'physics' | 'lighting' | 'ui-world';

export type VisualizationModeId =
  | 'Wireframe'
  | 'CollisionGeometry'
  | 'PartHeatmap'
  | 'AnchoredParts'
  | 'NetworkOwnership'
  | 'ContactPoints'
  | 'LightInfluence'
  | 'ShadowCasters'
  | 'GUI'
  | 'PlaceAnnotations';

export interface VisualizationMode {
  readonly id: VisualizationModeId;
  readonly categoryId: VisualizationCategoryId;
  readonly title: string;
  readonly tooltip: string;
  enabled: boolean;
}

export interface VisualizationModeCategory {
  readonly id: VisualizationCategoryId;
  readonly title: string;
  enabled: boolean;
  readonly modes: VisualizationMode[];
}

export interface VizPartLike {
  id?: string | number;
  name?: string;
  className?: string;
  shape?: string;
  size?: Vec3Tuple | { x: number; y: number; z: number };
  position?: Vec3Tuple | { x: number; y: number; z: number };
  anchored?: boolean;
  canCollide?: boolean;
  castShadow?: boolean;
  transparency?: number;
  reflectance?: number;
  material?: string;
  color?: Vec3Tuple | string | { r: number; g: number; b: number };
  textureId?: string;
  meshId?: string;
  triangleCount?: number;
  networkOwner?: string | number | null;
  assemblyRootId?: string | number | null;
  inContact?: boolean;
  isLightSource?: boolean;
  lightCount?: number;
  hasGui?: boolean;
  hasAnnotation?: boolean;
  annotationCount?: number;
  properties?: Record<string, unknown>;
  props?: Record<string, unknown>;
  [key: string]: unknown;
}

export interface VizInstanceLike {
  id?: string | number;
  parentId?: string | number | null;
  name?: string;
  className?: string;
  textureId?: string;
  meshId?: string;
  properties?: Record<string, unknown>;
  props?: Record<string, unknown>;
  [key: string]: unknown;
}

export type VisualizationChangeListener = (activeModes: VisualizationMode[]) => void;

interface BuiltinModeSpec {
  readonly id: VisualizationModeId;
  readonly title: string;
  readonly tooltip: string;
}

interface BuiltinCategorySpec {
  readonly id: VisualizationCategoryId;
  readonly title: string;
  readonly modes: readonly BuiltinModeSpec[];
}

const BUILTIN_CATEGORIES: readonly BuiltinCategorySpec[] = Object.freeze([
  {
    id: 'geometry',
    title: 'Geometry',
    modes: [
      {
        id: 'Wireframe',
        title: 'Wireframe',
        tooltip: 'Tint part meshes for wireframe edge inspection',
      },
      {
        id: 'CollisionGeometry',
        title: 'Collision Geometry',
        tooltip: 'Highlight collidable vs non-collidable geometry and shape primitives',
      },
      {
        id: 'PartHeatmap',
        title: 'Part Heatmap',
        tooltip: 'Color parts by estimated volume and geometric complexity',
      },
    ],
  },
  {
    id: 'physics',
    title: 'Physics',
    modes: [
      {
        id: 'AnchoredParts',
        title: 'Anchored Parts',
        tooltip: 'Distinguish anchored static parts from unanchored dynamic parts',
      },
      {
        id: 'NetworkOwnership',
        title: 'Network Ownership',
        tooltip: 'Color parts by deterministic physics network owner bucket',
      },
      {
        id: 'ContactPoints',
        title: 'Contact Points',
        tooltip: 'Highlight active or potential physics contact parts',
      },
    ],
  },
  {
    id: 'lighting',
    title: 'Lighting',
    modes: [
      {
        id: 'LightInfluence',
        title: 'Light Influence',
        tooltip: 'Visualize light emitters and estimated lighting influence per part',
      },
      {
        id: 'ShadowCasters',
        title: 'Shadow Casters',
        tooltip: 'Highlight opaque parts configured to cast shadows',
      },
    ],
  },
  {
    id: 'ui-world',
    title: 'UI & World',
    modes: [
      {
        id: 'GUI',
        title: 'GUI',
        tooltip: 'Highlight parts hosting SurfaceGui or BillboardGui elements',
      },
      {
        id: 'PlaceAnnotations',
        title: 'Place Annotations',
        tooltip: 'Highlight parts linked to unresolved or active place annotations',
      },
    ],
  },
]);

const DEFAULT_PART_SIZE: Vec3Tuple = [4, 1, 2];

function readProp(part: VizPartLike | VizInstanceLike, key: string): unknown {
  const direct = part[key];
  if (direct !== undefined) return direct;
  if (part.properties && part.properties[key] !== undefined) return part.properties[key];
  if (part.props && part.props[key] !== undefined) return part.props[key];
  return undefined;
}

function readVec3(value: unknown, fallback: Vec3Tuple): Vec3Tuple {
  if (Array.isArray(value) && value.length >= 3) {
    const x = Number(value[0]);
    const y = Number(value[1]);
    const z = Number(value[2]);
    if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return [x, y, z];
  }
  if (value && typeof value === 'object') {
    const obj = value as Record<string, unknown>;
    const x = Number(obj.x ?? obj.X);
    const y = Number(obj.y ?? obj.Y);
    const z = Number(obj.z ?? obj.Z);
    if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return [x, y, z];
  }
  return fallback;
}

function readBool(value: unknown, fallback: boolean): boolean {
  return typeof value === 'boolean' ? value : fallback;
}

function readNumber(value: unknown, fallback: number): number {
  const n = Number(value);
  return Number.isFinite(n) ? n : fallback;
}

function readString(value: unknown, fallback = ''): string {
  return typeof value === 'string' ? value : fallback;
}

function clamp01(v: number): number {
  if (!Number.isFinite(v)) return 0;
  if (v < 0) return 0;
  if (v > 1) return 1;
  return v;
}

// FNV-1a 32-bit hash for deterministic owner/author colors across runtimes.
function hashString(input: string): number {
  let hash = 0x811c9dc5;
  for (let i = 0; i < input.length; i += 1) {
    hash ^= input.charCodeAt(i);
    hash = Math.imul(hash, 0x01000193);
  }
  return hash >>> 0;
}

function hslToRgb(h: number, s: number, l: number): Vec3Tuple {
  const hue = ((h % 1) + 1) % 1;
  const sat = clamp01(s);
  const lit = clamp01(l);
  if (sat === 0) return [lit, lit, lit];
  const q = lit < 0.5 ? lit * (1 + sat) : lit + sat - lit * sat;
  const p = 2 * lit - q;
  const channel = (tRaw: number): number => {
    let t = tRaw;
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1 / 6) return p + (q - p) * 6 * t;
    if (t < 1 / 2) return q;
    if (t < 2 / 3) return p + (q - p) * (2 / 3 - t) * 6;
    return p;
  };
  return [channel(hue + 1 / 3), channel(hue), channel(hue - 1 / 3)];
}

function heatmapGradient(tRaw: number): Vec3Tuple {
  const t = clamp01(tRaw);
  // Blue -> Cyan -> Green -> Yellow -> Red
  if (t < 0.25) {
    const k = t / 0.25;
    return [0.1, 0.35 + 0.55 * k, 0.95];
  }
  if (t < 0.5) {
    const k = (t - 0.25) / 0.25;
    return [0.1, 0.9, 0.95 - 0.75 * k];
  }
  if (t < 0.75) {
    const k = (t - 0.5) / 0.25;
    return [0.1 + 0.85 * k, 0.9 - 0.08 * k, 0.2 - 0.1 * k];
  }
  const k = (t - 0.75) / 0.25;
  return [0.95, 0.82 - 0.67 * k, 0.1];
}

function estimatePartTriangles(part: VizPartLike): number {
  const explicit = readProp(part, 'triangleCount');
  if (typeof explicit === 'number' && Number.isFinite(explicit) && explicit >= 0) {
    return Math.round(explicit);
  }
  const cls = readString(readProp(part, 'className'), 'Part');
  const shape = readString(readProp(part, 'shape'), '');
  if (cls === 'WedgePart') return 8;
  if (cls === 'CornerWedgePart') return 10;
  if (cls === 'TrussPart') return 96;
  if (cls === 'MeshPart') return 256;
  if (cls === 'UnionOperation' || cls === 'NegateOperation' || cls === 'IntersectOperation') {
    return 192;
  }
  if (shape === 'Ball' || shape === 'Sphere') return 128;
  if (shape === 'Cylinder') return 64;
  return 12;
}

function partVolume(part: VizPartLike): number {
  const [sx, sy, sz] = readVec3(readProp(part, 'size'), DEFAULT_PART_SIZE);
  return Math.max(0, Math.abs(sx) * Math.abs(sy) * Math.abs(sz));
}

function colorToKey(raw: unknown): string {
  if (typeof raw === 'string') {
    return raw.trim().toLowerCase() || 'default';
  }
  if (Array.isArray(raw) && raw.length >= 3) {
    const maxVal = Math.max(Math.abs(Number(raw[0])), Math.abs(Number(raw[1])), Math.abs(Number(raw[2])));
    const scale = maxVal > 1.001 ? 1 : 255;
    const r = Math.min(255, Math.max(0, Math.round(Number(raw[0]) * scale)));
    const g = Math.min(255, Math.max(0, Math.round(Number(raw[1]) * scale)));
    const b = Math.min(255, Math.max(0, Math.round(Number(raw[2]) * scale)));
    return `${r},${g},${b}`;
  }
  if (raw && typeof raw === 'object') {
    const obj = raw as Record<string, unknown>;
    const r0 = Number(obj.r ?? obj.R ?? 0.64);
    const g0 = Number(obj.g ?? obj.G ?? 0.64);
    const b0 = Number(obj.b ?? obj.B ?? 0.64);
    if (Number.isFinite(r0) && Number.isFinite(g0) && Number.isFinite(b0)) {
      const maxVal = Math.max(Math.abs(r0), Math.abs(g0), Math.abs(b0));
      const scale = maxVal > 1.001 ? 1 : 255;
      const r = Math.min(255, Math.max(0, Math.round(r0 * scale)));
      const g = Math.min(255, Math.max(0, Math.round(g0 * scale)));
      const b = Math.min(255, Math.max(0, Math.round(b0 * scale)));
      return `${r},${g},${b}`;
    }
  }
  return '163,162,165';
}

export class VisualizationModeManager {
  private readonly categories: VisualizationModeCategory[];
  private readonly categoryMap = new Map<VisualizationCategoryId, VisualizationModeCategory>();
  private readonly modeMap = new Map<string, VisualizationMode>();
  private readonly listeners = new Set<VisualizationChangeListener>();

  constructor() {
    this.categories = BUILTIN_CATEGORIES.map((cat) => {
      const modes: VisualizationMode[] = cat.modes.map((m) => ({
        id: m.id,
        categoryId: cat.id,
        title: m.title,
        tooltip: m.tooltip,
        enabled: false,
      }));
      const category: VisualizationModeCategory = {
        id: cat.id,
        title: cat.title,
        enabled: true,
        modes,
      };
      this.categoryMap.set(cat.id, category);
      for (const mode of modes) {
        this.modeMap.set(mode.id, mode);
      }
      return category;
    });
  }

  getCategories(): VisualizationModeCategory[] {
    return this.categories.map((cat) => ({
      ...cat,
      modes: cat.modes.map((m) => ({ ...m })),
    }));
  }

  getModes(categoryId?: VisualizationCategoryId): VisualizationMode[] {
    if (categoryId) {
      const cat = this.categoryMap.get(categoryId);
      return cat ? cat.modes.map((m) => ({ ...m })) : [];
    }
    const out: VisualizationMode[] = [];
    for (const cat of this.categories) {
      for (const m of cat.modes) out.push({ ...m });
    }
    return out;
  }

  getMode(id: string): VisualizationMode | null {
    const mode = this.modeMap.get(id);
    return mode ? { ...mode } : null;
  }

  isModeActive(id: string): boolean {
    const mode = this.modeMap.get(id);
    if (!mode || !mode.enabled) return false;
    const cat = this.categoryMap.get(mode.categoryId);
    return Boolean(cat && cat.enabled);
  }

  toggleMode(id: string): boolean {
    const mode = this.modeMap.get(id);
    if (!mode) return false;
    mode.enabled = !mode.enabled;
    this.emit();
    return mode.enabled;
  }

  setMode(id: string, enabled: boolean): boolean {
    const mode = this.modeMap.get(id);
    if (!mode) return false;
    const next = Boolean(enabled);
    if (mode.enabled !== next) {
      mode.enabled = next;
      this.emit();
    }
    return true;
  }

  setCategoryEnabled(categoryId: VisualizationCategoryId, enabled: boolean): boolean {
    const cat = this.categoryMap.get(categoryId);
    if (!cat) return false;
    const next = Boolean(enabled);
    if (cat.enabled !== next) {
      cat.enabled = next;
      this.emit();
    }
    return true;
  }

  getActiveModes(): VisualizationMode[] {
    const out: VisualizationMode[] = [];
    for (const cat of this.categories) {
      if (!cat.enabled) continue;
      for (const m of cat.modes) {
        if (m.enabled) out.push({ ...m });
      }
    }
    return out;
  }

  reset(): void {
    let changed = false;
    for (const cat of this.categories) {
      if (!cat.enabled) {
        cat.enabled = true;
        changed = true;
      }
      for (const m of cat.modes) {
        if (m.enabled) {
          m.enabled = false;
          changed = true;
        }
      }
    }
    if (changed) this.emit();
  }

  subscribe(listener: VisualizationChangeListener): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  // Returns a deterministic RGBA tint in [0, 1] for WebGL2 overlay rendering,
  // or null when the mode has no overlay for the given part or is unknown.
  getPartOverlayColor(modeId: string, part: VizPartLike): RgbaColor | null {
    switch (modeId) {
      case 'Wireframe':
        return [0.24, 0.72, 1.0, 0.85];

      case 'CollisionGeometry': {
        const canCollide = readBool(readProp(part, 'canCollide'), true);
        if (!canCollide) return [0.78, 0.62, 0.25, 0.28];
        const cls = readString(readProp(part, 'className'), 'Part');
        const shape = readString(readProp(part, 'shape'), '');
        if (cls === 'MeshPart' || cls === 'UnionOperation') {
          return [0.18, 0.88, 0.56, 0.62];
        }
        if (shape === 'Ball' || shape === 'Sphere' || shape === 'Cylinder') {
          return [0.22, 0.78, 0.92, 0.58];
        }
        return [0.24, 0.85, 0.36, 0.52];
      }

      case 'PartHeatmap': {
        const vol = partVolume(part);
        const tris = estimatePartTriangles(part);
        const score = Math.log10(1 + vol * 0.25 + tris * 0.5) / 3.0;
        const [r, g, b] = heatmapGradient(score);
        return [r, g, b, 0.68];
      }

      case 'AnchoredParts': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        return anchored ? [0.22, 0.52, 0.96, 0.58] : [0.95, 0.32, 0.22, 0.72];
      }

      case 'NetworkOwnership': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return [0.45, 0.48, 0.54, 0.32];
        const ownerRaw = readProp(part, 'networkOwner') ?? readProp(part, 'assemblyRootId');
        if (ownerRaw === null || ownerRaw === undefined || ownerRaw === '' || ownerRaw === 'server') {
          return [0.32, 0.46, 0.92, 0.65];
        }
        const h = (hashString(String(ownerRaw)) % 360) / 360;
        const [r, g, b] = hslToRgb(h, 0.75, 0.54);
        return [r, g, b, 0.68];
      }

      case 'ContactPoints': {
        const inContact = readBool(readProp(part, 'inContact'), false);
        if (inContact) return [1.0, 0.16, 0.42, 0.82];
        const anchored = readBool(readProp(part, 'anchored'), false);
        const canCollide = readBool(readProp(part, 'canCollide'), true);
        if (!anchored && canCollide) return [0.98, 0.64, 0.12, 0.56];
        return [0.38, 0.42, 0.48, 0.2];
      }

      case 'LightInfluence': {
        const material = readString(readProp(part, 'material'), 'Plastic');
        const isLightSource =
          readBool(readProp(part, 'isLightSource'), false) || material === 'Neon';
        const lightCount = Math.max(0, readNumber(readProp(part, 'lightCount'), 0));
        if (isLightSource) return [1.0, 0.92, 0.32, 0.8];
        if (lightCount > 0) {
          const k = clamp01(lightCount / 4);
          return [0.98, 0.78 + 0.18 * k, 0.28, 0.35 + 0.4 * k];
        }
        const refl = clamp01(readNumber(readProp(part, 'reflectance'), 0));
        return [0.22 + 0.35 * refl, 0.28 + 0.42 * refl, 0.62 + 0.25 * refl, 0.42];
      }

      case 'ShadowCasters': {
        const castShadow = readBool(readProp(part, 'castShadow'), true);
        const transparency = clamp01(readNumber(readProp(part, 'transparency'), 0));
        if (castShadow && transparency < 0.99) {
          return [0.68, 0.32, 0.92, 0.6];
        }
        return [0.55, 0.58, 0.62, 0.22];
      }

      case 'GUI': {
        const hasGui = readBool(readProp(part, 'hasGui'), false);
        const cls = readString(readProp(part, 'className'), '');
        if (hasGui || cls === 'SurfaceGui' || cls === 'BillboardGui') {
          return [0.14, 0.84, 0.82, 0.68];
        }
        return null;
      }

      case 'PlaceAnnotations': {
        const count = readNumber(readProp(part, 'annotationCount'), 0);
        const hasAnnotation = readBool(readProp(part, 'hasAnnotation'), false) || count > 0;
        if (!hasAnnotation) return null;
        return count > 1 ? [0.98, 0.48, 0.12, 0.82] : [0.98, 0.76, 0.18, 0.72];
      }

      default:
        return null;
    }
  }

  private emit(): void {
    const active = this.getActiveModes();
    for (const listener of this.listeners) {
      listener(active);
    }
  }
}

export type TagChangeListener = (event: {
  type: 'add' | 'remove' | 'rename' | 'delete';
  tag: string;
  newTag?: string;
  instanceIds: string[];
}) => void;

export class TagEditorStore {
  private readonly instanceToTags = new Map<string, Set<string>>();
  private readonly tagToInstances = new Map<string, Set<string>>();
  private readonly listeners = new Set<TagChangeListener>();

  addTag(instanceId: string, tag: string): boolean {
    const id = instanceId.trim();
    const cleanTag = tag.trim();
    if (!id || !cleanTag) return false;

    let tags = this.instanceToTags.get(id);
    if (!tags) {
      tags = new Set<string>();
      this.instanceToTags.set(id, tags);
    }
    if (tags.has(cleanTag)) return false;

    tags.add(cleanTag);
    let instances = this.tagToInstances.get(cleanTag);
    if (!instances) {
      instances = new Set<string>();
      this.tagToInstances.set(cleanTag, instances);
    }
    instances.add(id);

    this.emit({ type: 'add', tag: cleanTag, instanceIds: [id] });
    return true;
  }

  removeTag(instanceId: string, tag: string): boolean {
    const id = instanceId.trim();
    const cleanTag = tag.trim();
    if (!id || !cleanTag) return false;

    const tags = this.instanceToTags.get(id);
    if (!tags || !tags.has(cleanTag)) return false;

    tags.delete(cleanTag);
    if (tags.size === 0) this.instanceToTags.delete(id);

    const instances = this.tagToInstances.get(cleanTag);
    if (instances) {
      instances.delete(id);
      if (instances.size === 0) this.tagToInstances.delete(cleanTag);
    }

    this.emit({ type: 'remove', tag: cleanTag, instanceIds: [id] });
    return true;
  }

  hasTag(instanceId: string, tag: string): boolean {
    const id = instanceId.trim();
    const cleanTag = tag.trim();
    if (!id || !cleanTag) return false;
    return this.instanceToTags.get(id)?.has(cleanTag) ?? false;
  }

  getTags(instanceId: string): string[] {
    const id = instanceId.trim();
    const tags = this.instanceToTags.get(id);
    if (!tags) return [];
    return Array.from(tags).sort();
  }

  getTagged(tag: string): string[] {
    const cleanTag = tag.trim();
    const instances = this.tagToInstances.get(cleanTag);
    if (!instances) return [];
    return Array.from(instances).sort();
  }

  getAllTags(): string[] {
    return Array.from(this.tagToInstances.keys()).sort();
  }

  getTagCounts(): Record<string, number> {
    const counts: Record<string, number> = {};
    for (const tag of this.getAllTags()) {
      counts[tag] = this.tagToInstances.get(tag)?.size ?? 0;
    }
    return counts;
  }

  renameTag(oldTag: string, newTag: string): number {
    const from = oldTag.trim();
    const to = newTag.trim();
    if (!from || !to || from === to) return 0;

    const oldInstances = this.tagToInstances.get(from);
    if (!oldInstances || oldInstances.size === 0) return 0;

    const movedIds = Array.from(oldInstances).sort();
    let targetInstances = this.tagToInstances.get(to);
    if (!targetInstances) {
      targetInstances = new Set<string>();
      this.tagToInstances.set(to, targetInstances);
    }

    for (const id of movedIds) {
      const tags = this.instanceToTags.get(id);
      if (tags) {
        tags.delete(from);
        tags.add(to);
      }
      targetInstances.add(id);
    }
    this.tagToInstances.delete(from);

    this.emit({ type: 'rename', tag: from, newTag: to, instanceIds: movedIds });
    return movedIds.length;
  }

  deleteTag(tag: string): number {
    const cleanTag = tag.trim();
    if (!cleanTag) return 0;

    const instances = this.tagToInstances.get(cleanTag);
    if (!instances || instances.size === 0) return 0;

    const affectedIds = Array.from(instances).sort();
    for (const id of affectedIds) {
      const tags = this.instanceToTags.get(id);
      if (tags) {
        tags.delete(cleanTag);
        if (tags.size === 0) this.instanceToTags.delete(id);
      }
    }
    this.tagToInstances.delete(cleanTag);

    this.emit({ type: 'delete', tag: cleanTag, instanceIds: affectedIds });
    return affectedIds.length;
  }

  clearInstance(instanceId: string): number {
    const id = instanceId.trim();
    const tags = this.instanceToTags.get(id);
    if (!tags || tags.size === 0) return 0;
    const removed = Array.from(tags);
    for (const tag of removed) {
      this.removeTag(id, tag);
    }
    return removed.length;
  }

  subscribe(listener: TagChangeListener): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  private emit(event: {
    type: 'add' | 'remove' | 'rename' | 'delete';
    tag: string;
    newTag?: string;
    instanceIds: string[];
  }): void {
    for (const listener of this.listeners) {
      listener(event);
    }
  }
}

export interface AnnotationReply {
  id: string;
  author: string;
  body: string;
  createdAt: number;
}

export interface PlaceAnnotation {
  id: string;
  position: Vec3Tuple;
  title: string;
  body: string;
  author: string;
  instanceId?: string;
  channelId: string;
  authorColor3: Vec3Tuple;
  replies: AnnotationReply[];
  resolved: boolean;
  createdAt: number;
  updatedAt: number;
}

export interface CreateAnnotationInput {
  position: Vec3Tuple;
  title: string;
  body: string;
  author: string;
  instanceId?: string;
  channelId?: string;
}

export interface ListAnnotationsOptions {
  includeResolved?: boolean;
  instanceId?: string;
}

export type AnnotationChangeListener = (annotations: PlaceAnnotation[]) => void;

function cloneAnnotation(a: PlaceAnnotation): PlaceAnnotation {
  return {
    ...a,
    position: [a.position[0], a.position[1], a.position[2]],
    authorColor3: [a.authorColor3[0], a.authorColor3[1], a.authorColor3[2]],
    replies: a.replies.map((r) => ({ ...r })),
  };
}

export class AnnotationsStore {
  private readonly items = new Map<string, PlaceAnnotation>();
  private readonly listeners = new Set<AnnotationChangeListener>();
  private nextId = 1;
  private nextReplyId = 1;

  createAnnotation(input: CreateAnnotationInput): PlaceAnnotation {
    const now = Date.now();
    const id = `ann-${this.nextId++}`;
    const author = input.author.trim() || 'Unknown';
    const hue = (hashString(author) % 360) / 360;
    const authorColor3 = hslToRgb(hue, 0.72, 0.56);
    const annotation: PlaceAnnotation = {
      id,
      position: [
        Number(input.position[0]) || 0,
        Number(input.position[1]) || 0,
        Number(input.position[2]) || 0,
      ],
      title: input.title.trim(),
      body: input.body,
      author,
      instanceId: input.instanceId,
      channelId: input.channelId ?? 'default',
      authorColor3,
      replies: [],
      resolved: false,
      createdAt: now,
      updatedAt: now,
    };
    this.items.set(id, annotation);
    this.emit();
    return cloneAnnotation(annotation);
  }

  reply(id: string, author: string, body: string): AnnotationReply | null {
    const item = this.items.get(id);
    if (!item) return null;
    const now = Date.now();
    const reply: AnnotationReply = {
      id: `rep-${this.nextReplyId++}`,
      author: author.trim() || 'Unknown',
      body,
      createdAt: now,
    };
    item.replies.push(reply);
    item.updatedAt = now;
    this.emit();
    return { ...reply };
  }

  resolve(id: string, resolved: boolean): PlaceAnnotation | null {
    const item = this.items.get(id);
    if (!item) return null;
    item.resolved = Boolean(resolved);
    item.updatedAt = Date.now();
    this.emit();
    return cloneAnnotation(item);
  }

  edit(id: string, patch: { title?: string; body?: string }): PlaceAnnotation | null {
    const item = this.items.get(id);
    if (!item) return null;
    if (patch.title !== undefined) item.title = patch.title.trim();
    if (patch.body !== undefined) item.body = patch.body;
    item.updatedAt = Date.now();
    this.emit();
    return cloneAnnotation(item);
  }

  setPosition(id: string, position: Vec3Tuple): PlaceAnnotation | null {
    const item = this.items.get(id);
    if (!item) return null;
    item.position = [
      Number(position[0]) || 0,
      Number(position[1]) || 0,
      Number(position[2]) || 0,
    ];
    item.updatedAt = Date.now();
    this.emit();
    return cloneAnnotation(item);
  }

  delete(id: string): boolean {
    const deleted = this.items.delete(id);
    if (deleted) this.emit();
    return deleted;
  }

  get(id: string): PlaceAnnotation | null {
    const item = this.items.get(id);
    return item ? cloneAnnotation(item) : null;
  }

  list(options: ListAnnotationsOptions = {}): PlaceAnnotation[] {
    const includeResolved = options.includeResolved ?? false;
    const instanceFilter = options.instanceId;
    const out: PlaceAnnotation[] = [];
    for (const item of this.items.values()) {
      if (!includeResolved && item.resolved) continue;
      if (instanceFilter !== undefined && item.instanceId !== instanceFilter) continue;
      out.push(cloneAnnotation(item));
    }
    return out;
  }

  subscribe(listener: AnnotationChangeListener): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  private emit(): void {
    const snapshot = this.list({ includeResolved: true });
    for (const listener of this.listeners) {
      listener(snapshot);
    }
  }
}

export interface DrawCallBucket {
  key: string;
  material: string;
  colorKey: string;
  partCount: number;
  estimatedTriangles: number;
}

export type SceneWarningSeverity = 'info' | 'warning' | 'error';

export interface SceneWarning {
  code: string;
  severity: SceneWarningSeverity;
  message: string;
  instanceIds?: string[];
}

export interface SceneAnalysisReport {
  totalInstances: number;
  totalParts: number;
  anchoredCount: number;
  unanchoredCount: number;
  estimatedTriangles: number;
  drawCallBuckets: DrawCallBucket[];
  uniqueMaterialCount: number;
  uniqueTextureCount: number;
  memoryEstimateBytes: number;
  warnings: SceneWarning[];
}

const BYTES_PER_INSTANCE = 256;
const BYTES_PER_PART = 512;
const BYTES_PER_TRIANGLE = 48;
const BYTES_PER_TEXTURE = 128 * 1024;
const BYTES_PER_MATERIAL = 16 * 1024;

export function analyzeScene(
  parts: readonly VizPartLike[],
  instances: readonly VizInstanceLike[] = [],
): SceneAnalysisReport {
  const safeParts = Array.isArray(parts) ? parts : [];
  const safeInstances = Array.isArray(instances) ? instances : [];

  let anchoredCount = 0;
  let unanchoredCount = 0;
  let estimatedTriangles = 0;
  let transparentCount = 0;

  const bucketMap = new Map<string, DrawCallBucket>();
  const materials = new Set<string>();
  const textures = new Set<string>();
  const largeUnanchoredIds: string[] = [];
  const degenerateIds: string[] = [];

  for (let i = 0; i < safeParts.length; i += 1) {
    const part = safeParts[i];
    const partId = part.id !== undefined ? String(part.id) : `part-${i}`;
    const anchored = readBool(readProp(part, 'anchored'), false);
    if (anchored) anchoredCount += 1;
    else unanchoredCount += 1;

    const [sx, sy, sz] = readVec3(readProp(part, 'size'), DEFAULT_PART_SIZE);
    const vol = Math.abs(sx) * Math.abs(sy) * Math.abs(sz);
    const maxDim = Math.max(Math.abs(sx), Math.abs(sy), Math.abs(sz));
    if (sx <= 0 || sy <= 0 || sz <= 0) {
      degenerateIds.push(partId);
    }
    if (!anchored && (vol >= 64 || maxDim >= 16)) {
      largeUnanchoredIds.push(partId);
    }

    const transparency = clamp01(readNumber(readProp(part, 'transparency'), 0));
    if (transparency > 0 && transparency < 1) {
      transparentCount += 1;
    }

    const tris = estimatePartTriangles(part);
    estimatedTriangles += tris;

    const material = readString(readProp(part, 'material'), 'Plastic') || 'Plastic';
    materials.add(material);

    const tex = readString(readProp(part, 'textureId'), '').trim();
    if (tex) textures.add(tex);
    const meshTex = readString(readProp(part, 'meshId'), '').trim();
    if (meshTex) textures.add(meshTex);

    const colorKey = colorToKey(readProp(part, 'color'));
    const key = `${material}|${colorKey}`;
    let bucket = bucketMap.get(key);
    if (!bucket) {
      bucket = {
        key,
        material,
        colorKey,
        partCount: 0,
        estimatedTriangles: 0,
      };
      bucketMap.set(key, bucket);
    }
    bucket.partCount += 1;
    bucket.estimatedTriangles += tris;
  }

  for (const inst of safeInstances) {
    const tex = readString(readProp(inst, 'textureId'), '').trim();
    if (tex) textures.add(tex);
    const mesh = readString(readProp(inst, 'meshId'), '').trim();
    if (mesh) textures.add(mesh);
  }

  const totalInstances = safeInstances.length > 0 ? safeInstances.length : safeParts.length;
  const drawCallBuckets = Array.from(bucketMap.values()).sort(
    (a, b) => b.partCount - a.partCount || a.key.localeCompare(b.key),
  );

  const memoryEstimateBytes =
    totalInstances * BYTES_PER_INSTANCE +
    safeParts.length * BYTES_PER_PART +
    estimatedTriangles * BYTES_PER_TRIANGLE +
    materials.size * BYTES_PER_MATERIAL +
    textures.size * BYTES_PER_TEXTURE;

  const warnings: SceneWarning[] = [];

  if (largeUnanchoredIds.length > 0) {
    warnings.push({
      code: 'unanchored-large-parts',
      severity: 'warning',
      message: `${largeUnanchoredIds.length} large part(s) are unanchored (volume >= 64 or max side >= 16).`,
      instanceIds: largeUnanchoredIds,
    });
  }

  if (unanchoredCount > 250) {
    warnings.push({
      code: 'high-unanchored-count',
      severity: 'warning',
      message: `${unanchoredCount} unanchored parts may increase physics solver cost.`,
    });
  }

  if (materials.size > 12) {
    warnings.push({
      code: 'excessive-unique-materials',
      severity: 'warning',
      message: `${materials.size} unique materials increase shader and draw-call switching.`,
    });
  }

  if (textures.size > 16) {
    warnings.push({
      code: 'excessive-unique-textures',
      severity: 'warning',
      message: `${textures.size} unique textures/meshes increase GPU memory usage.`,
    });
  }

  if (drawCallBuckets.length > 32) {
    warnings.push({
      code: 'high-draw-call-buckets',
      severity: 'warning',
      message: `${drawCallBuckets.length} material/color draw-call buckets detected.`,
    });
  }

  if (estimatedTriangles > 100_000) {
    warnings.push({
      code: 'high-triangle-count',
      severity: 'warning',
      message: `Estimated triangle count (${estimatedTriangles}) exceeds 100000.`,
    });
  }

  if (transparentCount > 64) {
    warnings.push({
      code: 'high-transparency-overdraw',
      severity: 'info',
      message: `${transparentCount} semi-transparent parts may cause overdraw.`,
    });
  }

  if (degenerateIds.length > 0) {
    warnings.push({
      code: 'degenerate-part-size',
      severity: 'error',
      message: `${degenerateIds.length} part(s) have zero or negative dimensions.`,
      instanceIds: degenerateIds,
    });
  }

  return {
    totalInstances,
    totalParts: safeParts.length,
    anchoredCount,
    unanchoredCount,
    estimatedTriangles,
    drawCallBuckets,
    uniqueMaterialCount: materials.size,
    uniqueTextureCount: textures.size,
    memoryEstimateBytes,
    warnings,
  };
}
