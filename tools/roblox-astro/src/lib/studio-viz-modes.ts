// Modern Studio VisualizationModeService overlays, CollectionService tag editor,
// AnnotationsService / WorkspaceAnnotation store, and real-time Scene Analysis.
// Class and member names follow Roblox-Client-Tracker Full-API-Dump.json.

export type Vec3Tuple = [number, number, number];
export type RgbaColor = [number, number, number, number];

export type VisualizationCategoryId =
  | 'geometry'
  | 'physics'
  | 'lighting'
  | 'audio'
  | 'navigation'
  | 'ui-world';

export type VisualizationModeId =
  | 'Wireframe'
  | 'BoundingBoxes'
  | 'GridMaterial'
  | 'CollisionGeometry'
  | 'Collisions'
  | 'DecompositionGeometry'
  | 'PartHeatmap'
  | 'AnchoredParts'
  | 'NetworkOwnership'
  | 'ContactPoints'
  | 'AreContactPointsShown'
  | 'AreMechanismsShown'
  | 'AreRegionsShown'
  | 'AreUnalignedPartsShown'
  | 'AreAssembliesShown'
  | 'AreAwakePartsHighlighted'
  | 'AreContactIslandsShown'
  | 'AreSolverIslandsShown'
  | 'AreAssemblyCentersOfMassShown'
  | 'AreJointCoordinatesShown'
  | 'AreTimestepsShown'
  | 'AreNonAnchorsShown'
  | 'AreBodyTypesShown'
  | 'AreCollisionCostsShown'
  | 'AreWorldCoordsShown'
  | 'AreModelCoordsShown'
  | 'ArePartCoordsShown'
  | 'IsReceiveAgeShown'
  | 'IsInterpolationThrottleShown'
  | 'IsTreeShown'
  | 'ShowFluidForcesForSelectedOrHoveredMechanisms'
  | 'ConstraintDetails'
  | 'ConstraintDrawOnTop'
  | 'Welds'
  | 'PivotIndicator'
  | 'GlobalWind'
  | 'Lighting'
  | 'LightInfluence'
  | 'ShadowCasters'
  | 'AudioEmitters'
  | 'NavigationMesh'
  | 'GUI'
  | 'UI'
  | 'PlaceAnnotations';

export interface VisualizationLegendEntry {
  readonly label: string;
  readonly color: RgbaColor;
}

export interface VisualizationMode {
  readonly id: VisualizationModeId;
  readonly categoryId: VisualizationCategoryId;
  readonly title: string;
  readonly tooltip: string;
  readonly shortcut?: string;
  readonly physicsSetting?: string;
  readonly studioSetting?: string;
  readonly verbId?: number;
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
  size?: Vec3Tuple | { x: number; y: number; z: number } | string;
  position?: Vec3Tuple | { x: number; y: number; z: number } | string;
  rotation?: Vec3Tuple | { x: number; y: number; z: number } | string;
  cf?: { x?: number; y?: number; z?: number; rx?: number; ry?: number; rz?: number };
  anchored?: boolean;
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  collisionFidelity?: string;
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
  mechanismId?: string | number | null;
  islandId?: string | number | null;
  isAwake?: boolean;
  isAssemblyRoot?: boolean;
  timestepHz?: number;
  inContact?: boolean;
  hasConstraint?: boolean;
  constraintCount?: number;
  hasWeld?: boolean;
  weldCount?: number;
  isLightSource?: boolean;
  lightCount?: number;
  hasAudioEmitter?: boolean;
  hasAudioListener?: boolean;
  audioCount?: number;
  isNavigable?: boolean;
  pathfindingModifier?: string;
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

export interface VizStorageLike {
  getItem(key: string): string | null;
  setItem(key: string, value: string): void;
  removeItem?(key: string): void;
}

export interface VisualizationModeSnapshot {
  readonly version: 1;
  readonly categories: Record<string, boolean>;
  readonly modes: Record<string, boolean>;
  readonly shortcuts?: Record<string, string | null>;
  readonly overlayOpacity?: number;
}

export interface VisualizationModeManagerOptions {
  readonly storage?: VizStorageLike | null;
  readonly storageKey?: string;
  readonly autoPersist?: boolean;
}

export interface ShortcutKeyEventLike {
  readonly key?: string;
  readonly code?: string;
  readonly altKey?: boolean;
  readonly ctrlKey?: boolean;
  readonly metaKey?: boolean;
  readonly shiftKey?: boolean;
  readonly isComposing?: boolean;
  readonly keyCode?: number;
  readonly target?: unknown;
  preventDefault?: () => void;
}

export interface ParsedShortcut {
  readonly alt: boolean;
  readonly ctrl: boolean;
  readonly meta: boolean;
  readonly shift: boolean;
  readonly key: string;
}

export interface BindShortcutsOptions {
  readonly allowInInputs?: boolean;
  readonly onToggle?: (mode: VisualizationMode, enabled: boolean) => void;
}

export interface CustomVisualizationModeSpec {
  readonly id: string;
  readonly categoryId: VisualizationCategoryId;
  readonly title: string;
  readonly tooltip?: string;
  readonly shortcut?: string;
  readonly physicsSetting?: string;
  readonly studioSetting?: string;
  readonly verbId?: number;
  readonly enabled?: boolean;
  readonly getOverlayColor?: (part: VizPartLike) => RgbaColor | null;
}

export interface VisualizationModesPopoverOptions {
  readonly title?: string;
  readonly initialQuery?: string;
  readonly showLegends?: boolean;
  readonly showOpacitySlider?: boolean;
  readonly onToggleMode?: (mode: VisualizationMode, enabled: boolean) => void;
  readonly onToggleCategory?: (category: VisualizationModeCategory, enabled: boolean) => void;
  readonly onReset?: () => void;
  readonly onClose?: () => void;
}

export interface MountedVisualizationModesPopover {
  readonly refresh: () => void;
  readonly setQuery: (query: string) => void;
  readonly setActiveOnly: (activeOnly: boolean) => void;
  readonly dispose: () => void;
}

export const DEFAULT_VIZ_STORAGE_KEY = 'rbx-studio-viz-modes-v1';

export function parseVisualizationShortcut(spec: string): ParsedShortcut | null {
  if (typeof spec !== 'string') return null;
  const parts = spec
    .split('+')
    .map((p) => p.trim())
    .filter(Boolean);
  if (parts.length === 0) return null;
  let alt = false;
  let ctrl = false;
  let meta = false;
  let shift = false;
  let key = '';
  for (const part of parts) {
    const low = part.toLowerCase();
    if (low === 'alt' || low === 'option') alt = true;
    else if (low === 'ctrl' || low === 'control') ctrl = true;
    else if (low === 'meta' || low === 'cmd' || low === 'command') meta = true;
    else if (low === 'shift') shift = true;
    else key = low;
  }
  if (!key) return null;
  return { alt, ctrl, meta, shift, key };
}

export function normalizeVisualizationShortcut(spec: string): string | null {
  const parsed = parseVisualizationShortcut(spec);
  if (!parsed) return null;
  const parts: string[] = [];
  if (parsed.ctrl) parts.push('Ctrl');
  if (parsed.alt) parts.push('Alt');
  if (parsed.shift) parts.push('Shift');
  if (parsed.meta) parts.push('Meta');
  const keyLabel =
    parsed.key.length === 1
      ? parsed.key.toUpperCase()
      : parsed.key[0].toUpperCase() + parsed.key.slice(1);
  parts.push(keyLabel);
  return parts.join('+');
}

export function matchesVisualizationShortcut(ev: ShortcutKeyEventLike, spec: string): boolean {
  if (!ev || ev.isComposing || ev.keyCode === 229) return false;
  const parsed = parseVisualizationShortcut(spec);
  if (!parsed) return false;
  if (Boolean(ev.altKey) !== parsed.alt) return false;
  if (Boolean(ev.ctrlKey) !== parsed.ctrl) return false;
  if (Boolean(ev.metaKey) !== parsed.meta) return false;
  if (Boolean(ev.shiftKey) !== parsed.shift) return false;
  const rawKey = typeof ev.key === 'string' ? ev.key.toLowerCase() : '';
  if (rawKey === parsed.key) return true;
  if (typeof ev.code === 'string' && parsed.key.length === 1) {
    const code = ev.code.toLowerCase();
    if (code === `key${parsed.key}` || code === `digit${parsed.key}`) return true;
  }
  return false;
}

export function isEditableEventTarget(target: unknown): boolean {
  if (!target || typeof target !== 'object') return false;
  const el = target as Record<string, unknown>;
  const tag = typeof el.tagName === 'string'
    ? el.tagName.toUpperCase()
    : typeof el.nodeName === 'string'
      ? el.nodeName.toUpperCase()
      : '';
  if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') return true;
  if (el.isContentEditable === true) return true;
  if (typeof el.contentEditable === 'string' && el.contentEditable.toLowerCase() === 'true') {
    return true;
  }
  return false;
}

function resolveDefaultStorage(): VizStorageLike | null {
  try {
    const g = globalThis as { localStorage?: VizStorageLike };
    if (g && g.localStorage && typeof g.localStorage.getItem === 'function') {
      return g.localStorage;
    }
  } catch {
    // Restricted storage environment (e.g. sandboxed iframe / SSR)
  }
  return null;
}

interface BuiltinModeSpec {
  readonly id: VisualizationModeId;
  readonly title: string;
  readonly tooltip: string;
  readonly shortcut?: string;
  readonly physicsSetting?: string;
  readonly studioSetting?: string;
  readonly verbId?: number;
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
        shortcut: 'Alt+Shift+W',
        studioSetting: 'wireframeRendering',
        verbId: 51,
      },
      {
        id: 'BoundingBoxes',
        title: 'Bounding Boxes',
        tooltip: 'Display oriented and axis-aligned bounding boxes around parts',
        studioSetting: 'showBoundingBoxes',
        verbId: 54,
      },
      {
        id: 'GridMaterial',
        title: 'Grid Material',
        tooltip: 'Overlay stud-grid alignment texture onto part surfaces',
        studioSetting: 'gridMaterial',
        verbId: 53,
      },
      {
        id: 'CollisionGeometry',
        title: 'Collision Geometry',
        tooltip: 'Highlight collidable vs non-collidable geometry and shape primitives',
      },
      {
        id: 'Collisions',
        title: 'Collisions',
        tooltip: 'Highlight collidable, touchable, and queryable collision volumes',
        studioSetting: 'collisionCheck',
      },
      {
        id: 'DecompositionGeometry',
        title: 'Decomposition Geometry',
        tooltip: 'Show convex decomposition hulls for MeshParts and CSG unions',
        physicsSetting: 'ShowDecompositionGeometry',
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
        physicsSetting: 'AreAnchorsShown',
      },
      {
        id: 'NetworkOwnership',
        title: 'Network Ownership',
        tooltip: 'Color parts by deterministic physics network owner bucket',
        physicsSetting: 'AreOwnersShown',
      },
      {
        id: 'ContactPoints',
        title: 'Contact Points',
        tooltip: 'Highlight active or potential physics contact parts',
      },
      {
        id: 'AreContactPointsShown',
        title: 'Are Contact Points Shown',
        tooltip: 'Display physics solver contact points between colliding assemblies',
        physicsSetting: 'AreContactPointsShown',
      },
      {
        id: 'AreMechanismsShown',
        title: 'Are Mechanisms Shown',
        tooltip: 'Color connected rigid mechanisms and assembly roots',
        physicsSetting: 'AreMechanismsShown',
      },
      {
        id: 'AreRegionsShown',
        title: 'Are Regions Shown',
        tooltip: 'Visualize physics broadphase spatial simulation regions',
        physicsSetting: 'AreRegionsShown',
      },
      {
        id: 'AreUnalignedPartsShown',
        title: 'Are Unaligned Parts Shown',
        tooltip: 'Highlight parts whose position or orientation is off-grid',
        physicsSetting: 'AreUnalignedPartsShown',
      },
      {
        id: 'AreAssembliesShown',
        title: 'Are Assemblies Shown',
        tooltip: 'Color parts by their rigid physics assembly root',
        physicsSetting: 'AreAssembliesShown',
      },
      {
        id: 'AreAwakePartsHighlighted',
        title: 'Are Awake Parts Highlighted',
        tooltip: 'Highlight active awake dynamic parts vs sleeping parts',
        physicsSetting: 'AreAwakePartsHighlighted',
      },
      {
        id: 'AreContactIslandsShown',
        title: 'Are Contact Islands Shown',
        tooltip: 'Color parts grouped into the same physics contact island',
        physicsSetting: 'AreContactIslandsShown',
      },
      {
        id: 'AreSolverIslandsShown',
        title: 'Are Solver Islands Shown',
        tooltip: 'Color parts solved together in the same physics solver island',
        physicsSetting: 'AreSolverIslandsShown',
      },
      {
        id: 'AreAssemblyCentersOfMassShown',
        title: 'Are Assembly Centers of Mass Shown',
        tooltip: 'Highlight rigid assembly roots and center-of-mass markers',
        physicsSetting: 'AreAssemblyCentersOfMassShown',
      },
      {
        id: 'AreJointCoordinatesShown',
        title: 'Are Joint Coordinates Shown',
        tooltip: 'Highlight joints, welds, and attachments with local coordinate axes',
        physicsSetting: 'AreJointCoordinatesShown',
      },
      {
        id: 'AreTimestepsShown',
        title: 'Are Timesteps Shown',
        tooltip: 'Color dynamic parts by adaptive physics timestep rate (60Hz / 120Hz / 240Hz)',
        physicsSetting: 'AreTimestepsShown',
      },
      {
        id: 'AreNonAnchorsShown',
        title: 'Are Non-Anchors Shown',
        tooltip: 'Highlight unanchored dynamic parts while dimming anchored geometry',
        physicsSetting: 'AreNonAnchorsShown',
      },
      {
        id: 'AreBodyTypesShown',
        title: 'Are Body Types Shown',
        tooltip: 'Color parts by physics body type (static anchored, awake dynamic, sleeping)',
        physicsSetting: 'AreBodyTypesShown',
      },
      {
        id: 'AreCollisionCostsShown',
        title: 'Are Collision Costs Shown',
        tooltip: 'Heatmap parts by estimated narrowphase collision fidelity and complexity cost',
        physicsSetting: 'AreCollisionCostsShown',
      },
      {
        id: 'AreWorldCoordsShown',
        title: 'Are World Coords Shown',
        tooltip: 'Display world-space XYZ coordinate axes on parts and origin',
        physicsSetting: 'AreWorldCoordsShown',
      },
      {
        id: 'AreModelCoordsShown',
        title: 'Are Model Coords Shown',
        tooltip: 'Display local coordinate axes for Model primary parts and pivots',
        physicsSetting: 'AreModelCoordsShown',
      },
      {
        id: 'ArePartCoordsShown',
        title: 'Are Part Coords Shown',
        tooltip: 'Display local object-space XYZ axes for each BasePart',
        physicsSetting: 'ArePartCoordsShown',
      },
      {
        id: 'IsReceiveAgeShown',
        title: 'Is Receive Age Shown',
        tooltip: 'Color replicated unanchored parts by network receive age',
        physicsSetting: 'IsReceiveAgeShown',
      },
      {
        id: 'IsInterpolationThrottleShown',
        title: 'Is Interpolation Throttle Shown',
        tooltip: 'Highlight parts throttled by physics network interpolation',
        physicsSetting: 'IsInterpolationThrottleShown',
      },
      {
        id: 'IsTreeShown',
        title: 'Is Tree Shown',
        tooltip: 'Visualize rigid joint spanning-tree hierarchy from assembly roots',
        physicsSetting: 'IsTreeShown',
      },
      {
        id: 'ShowFluidForcesForSelectedOrHoveredMechanisms',
        title: 'Fluid Forces',
        tooltip: 'Display aerodynamic and fluid force overlays on selected mechanisms',
        physicsSetting: 'ShowFluidForcesForSelectedOrHoveredMechanisms',
      },
      {
        id: 'ConstraintDetails',
        title: 'Constraint Details',
        tooltip: 'Display physics constraint gizmos, attachments, and limits',
        shortcut: 'Alt+D',
        studioSetting: 'showConstraintDetails',
        verbId: 45,
      },
      {
        id: 'ConstraintDrawOnTop',
        title: 'Constraint Draw On Top',
        tooltip: 'Render physics constraints and attachments on top of occluding geometry',
        studioSetting: 'constraintDrawOnTop',
        verbId: 80,
      },
      {
        id: 'Welds',
        title: 'Welds',
        tooltip: 'Display Weld, WeldConstraint, Motor6D, and joint connections',
        shortcut: 'Alt+W',
        studioSetting: 'showWelds',
        verbId: 44,
      },
      {
        id: 'PivotIndicator',
        title: 'Pivot Indicator',
        tooltip: 'Display the local PivotOffset indicator for parts and models',
        studioSetting: 'showPivotIndicator',
        verbId: 77,
      },
      {
        id: 'GlobalWind',
        title: 'Global Wind',
        tooltip: 'Display Workspace GlobalWind direction and strength field overlay',
        studioSetting: 'showGlobalWind',
        verbId: 97,
      },
    ],
  },
  {
    id: 'lighting',
    title: 'Lighting',
    modes: [
      {
        id: 'Lighting',
        title: 'Lighting',
        tooltip: 'Visualize global lighting emitters, shadow casters, and ambient response',
      },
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
    id: 'audio',
    title: 'Audio',
    modes: [
      {
        id: 'AudioEmitters',
        title: 'Audio Emitters',
        tooltip: 'Highlight AudioEmitter, AudioListener, and Sound spatial sources',
      },
    ],
  },
  {
    id: 'navigation',
    title: 'Navigation',
    modes: [
      {
        id: 'NavigationMesh',
        title: 'Navigation Mesh',
        tooltip: 'Visualize PathfindingService walkable surfaces, modifiers, and links',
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
        studioSetting: 'uiVisibility',
        verbId: 52,
      },
      {
        id: 'UI',
        title: 'UI',
        tooltip: 'Toggle viewport ScreenGui, SurfaceGui, and BillboardGui overlay visibility',
        shortcut: 'Alt+Shift+U',
        studioSetting: 'uiVisibility',
        verbId: 52,
      },
      {
        id: 'PlaceAnnotations',
        title: 'Place Annotations',
        tooltip: 'Highlight parts linked to unresolved or active place annotations',
      },
    ],
  },
]);

const MODE_ALIASES: Readonly<Record<string, VisualizationModeId>> = Object.freeze({
  wireframeRendering: 'Wireframe',
  WireframeRendering: 'Wireframe',
  toggleWireframeRenderingAction: 'Wireframe',
  ViewWireframe: 'Wireframe',
  showBoundingBoxes: 'BoundingBoxes',
  ShowBoundingBoxes: 'BoundingBoxes',
  DEPRECATED_toggleBoundingBoxVisibilityAction: 'BoundingBoxes',
  gridMaterial: 'GridMaterial',
  GridMaterial: 'GridMaterial',
  toggleGridMaterialAction: 'GridMaterial',
  ShowDecompositionGeometry: 'DecompositionGeometry',
  showDecompositionGeometry: 'DecompositionGeometry',
  collisionCheck: 'Collisions',
  AreAnchorsShown: 'AnchoredParts',
  AreOwnersShown: 'NetworkOwnership',
  showConstraintDetails: 'ConstraintDetails',
  ShowConstraintDetails: 'ConstraintDetails',
  showConstraintDetailsAction: 'ConstraintDetails',
  AreConstraintForcesShownForSelectedOrHoveredInstances: 'ConstraintDetails',
  AreConstraintTorquesShownForSelectedOrHoveredInstances: 'ConstraintDetails',
  AreGravityForcesShownForSelectedOrHoveredAssemblies: 'ConstraintDetails',
  AreMagnitudesShownForDrawnForcesAndTorques: 'ConstraintDetails',
  ShowInstanceNamesForDrawnForcesAndTorques: 'ConstraintDetails',
  AreContactForcesShownForSelectedOrHoveredAssemblies: 'AreContactPointsShown',
  AreTerrainReplicationRegionsShown: 'AreRegionsShown',
  showWelds: 'Welds',
  ShowWelds: 'Welds',
  showWeldsAction: 'Welds',
  constraintDrawOnTop: 'ConstraintDrawOnTop',
  constraintDrawOnTopAction: 'ConstraintDrawOnTop',
  showPivotIndicator: 'PivotIndicator',
  showPivotIndicatorAction: 'PivotIndicator',
  showGlobalWind: 'GlobalWind',
  showGlobalWindAction: 'GlobalWind',
  ShowNavigationMesh: 'NavigationMesh',
  showNavigationMesh: 'NavigationMesh',
  ShowAudioEmitters: 'AudioEmitters',
  showAudioEmitters: 'AudioEmitters',
  uiVisibility: 'UI',
  toggleUIVisibilityAction: 'UI',
  toggleUIMenuAction: 'UI',
});

const DEFAULT_PART_SIZE: Vec3Tuple = [4, 1, 2];

const ROBLOX_PROP_ALIASES: Readonly<Record<string, readonly string[]>> = Object.freeze({
  textureId: ['TextureID', 'TextureId', 'Texture'],
  meshId: ['MeshId', 'MeshID'],
  color: ['Color', 'Color3', 'BrickColor'],
  className: ['ClassName'],
});

function readProp(part: VizPartLike | VizInstanceLike, key: string): unknown {
  const direct = part[key];
  if (direct !== undefined) return direct;
  if (part.properties && part.properties[key] !== undefined) return part.properties[key];
  if (part.props && part.props[key] !== undefined) return part.props[key];

  const pascal = key.length > 0 ? key[0].toUpperCase() + key.slice(1) : key;
  if (pascal !== key) {
    if (part[pascal] !== undefined) return part[pascal];
    if (part.properties && part.properties[pascal] !== undefined) return part.properties[pascal];
    if (part.props && part.props[pascal] !== undefined) return part.props[pascal];
  }

  const aliases = ROBLOX_PROP_ALIASES[key];
  if (aliases) {
    for (const alias of aliases) {
      if (part[alias] !== undefined) return part[alias];
      if (part.properties && part.properties[alias] !== undefined) return part.properties[alias];
      if (part.props && part.props[alias] !== undefined) return part.props[alias];
    }
  }
  return undefined;
}

function readVec3(value: unknown, fallback: Vec3Tuple): Vec3Tuple {
  if (typeof value === 'string') {
    const parts = value.split(',').map((s) => Number(s.trim()));
    if (
      parts.length >= 3 &&
      Number.isFinite(parts[0]) &&
      Number.isFinite(parts[1]) &&
      Number.isFinite(parts[2])
    ) {
      return [parts[0], parts[1], parts[2]];
    }
  }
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

function readPartPosition(part: VizPartLike): Vec3Tuple {
  const direct = readProp(part, 'position');
  if (direct !== undefined) return readVec3(direct, [0, 0, 0]);
  if (part.cf && typeof part.cf === 'object') {
    const x = Number(part.cf.x ?? 0);
    const y = Number(part.cf.y ?? 0);
    const z = Number(part.cf.z ?? 0);
    if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return [x, y, z];
  }
  return [0, 0, 0];
}

function readPartRotation(part: VizPartLike): Vec3Tuple {
  const direct = readProp(part, 'rotation') ?? readProp(part, 'orientation');
  if (direct !== undefined) return readVec3(direct, [0, 0, 0]);
  if (part.cf && typeof part.cf === 'object') {
    const rx = Number(part.cf.rx ?? 0);
    const ry = Number(part.cf.ry ?? 0);
    const rz = Number(part.cf.rz ?? 0);
    if (Number.isFinite(rx) && Number.isFinite(ry) && Number.isFinite(rz)) return [rx, ry, rz];
  }
  return [0, 0, 0];
}

function readBool(value: unknown, fallback: boolean): boolean {
  if (typeof value === 'boolean') return value;
  if (typeof value === 'string') {
    const low = value.trim().toLowerCase();
    if (low === 'true' || low === '1') return true;
    if (low === 'false' || low === '0') return false;
  }
  return fallback;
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

export function rgbaToCss(color: RgbaColor): string {
  const r = Math.round(clamp01(color[0]) * 255);
  const g = Math.round(clamp01(color[1]) * 255);
  const b = Math.round(clamp01(color[2]) * 255);
  const a = Number(clamp01(color[3]).toFixed(3));
  return `rgba(${r}, ${g}, ${b}, ${a})`;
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
  if (cls === 'WedgePart' || shape === 'Wedge') return 8;
  if (cls === 'CornerWedgePart' || shape === 'CornerWedge') return 10;
  if (cls === 'TrussPart') return 96;
  if (cls === 'MeshPart') return 256;
  if (
    cls === 'UnionOperation' ||
    cls === 'NegateOperation' ||
    cls === 'IntersectOperation' ||
    cls === 'PartOperation'
  ) {
    return 192;
  }
  if (shape === 'Capsule') return 160;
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
    const r0 = Number(raw[0]);
    const g0 = Number(raw[1]);
    const b0 = Number(raw[2]);
    if (Number.isFinite(r0) && Number.isFinite(g0) && Number.isFinite(b0)) {
      const maxVal = Math.max(Math.abs(r0), Math.abs(g0), Math.abs(b0));
      const scale = maxVal > 1.001 ? 1 : 255;
      const r = Math.min(255, Math.max(0, Math.round(r0 * scale)));
      const g = Math.min(255, Math.max(0, Math.round(g0 * scale)));
      const b = Math.min(255, Math.max(0, Math.round(b0 * scale)));
      return `${r},${g},${b}`;
    }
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
  private readonly defaultShortcuts = new Map<string, string>();
  private readonly shortcutOverrides = new Map<string, string | null>();
  private readonly builtinModeIds = new Set<string>();
  private readonly customOverlayFns = new Map<string, (part: VizPartLike) => RgbaColor | null>();
  private readonly listeners = new Set<VisualizationChangeListener>();
  private readonly storage: VizStorageLike | null;
  private readonly storageKey: string;
  private readonly autoPersist: boolean;
  private overlayOpacity = 1;

  constructor(options: VisualizationModeManagerOptions = {}) {
    this.storageKey =
      typeof options.storageKey === 'string' && options.storageKey.trim()
        ? options.storageKey.trim()
        : DEFAULT_VIZ_STORAGE_KEY;
    this.autoPersist = Boolean(options.autoPersist || options.storage);
    this.storage =
      options.storage !== undefined
        ? options.storage
        : options.autoPersist
          ? resolveDefaultStorage()
          : null;

    this.categories = BUILTIN_CATEGORIES.map((cat) => {
      const modes: VisualizationMode[] = cat.modes.map((m) => ({
        id: m.id,
        categoryId: cat.id,
        title: m.title,
        tooltip: m.tooltip,
        ...(m.shortcut ? { shortcut: m.shortcut } : {}),
        ...(m.physicsSetting ? { physicsSetting: m.physicsSetting } : {}),
        ...(m.studioSetting ? { studioSetting: m.studioSetting } : {}),
        ...(m.verbId !== undefined ? { verbId: m.verbId } : {}),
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
        this.builtinModeIds.add(mode.id);
        if (mode.shortcut) this.defaultShortcuts.set(mode.id, mode.shortcut);
      }
      return category;
    });

    if (this.storage) {
      this.restore(this.storage, this.storageKey);
    }
  }

  resolveModeId(id: string): VisualizationModeId | null {
    const trimmed = typeof id === 'string' ? id.trim() : '';
    if (!trimmed) return null;
    if (this.modeMap.has(trimmed)) return trimmed as VisualizationModeId;
    const aliased = MODE_ALIASES[trimmed];
    return aliased && this.modeMap.has(aliased) ? aliased : null;
  }

  private cloneMode(mode: VisualizationMode): VisualizationMode {
    const activeShortcut = this.getShortcut(mode.id);
    const out: VisualizationMode = {
      id: mode.id,
      categoryId: mode.categoryId,
      title: mode.title,
      tooltip: mode.tooltip,
      ...(activeShortcut ? { shortcut: activeShortcut } : {}),
      ...(mode.physicsSetting ? { physicsSetting: mode.physicsSetting } : {}),
      ...(mode.studioSetting ? { studioSetting: mode.studioSetting } : {}),
      ...(mode.verbId !== undefined ? { verbId: mode.verbId } : {}),
      enabled: mode.enabled,
    };
    return out;
  }

  getShortcut(id: string): string | null {
    const resolved = this.resolveModeId(id);
    if (!resolved) return null;
    if (this.shortcutOverrides.has(resolved)) {
      return this.shortcutOverrides.get(resolved) ?? null;
    }
    const mode = this.modeMap.get(resolved);
    return mode?.shortcut ?? this.defaultShortcuts.get(resolved) ?? null;
  }

  setShortcut(id: string, shortcut: string | null): boolean {
    const resolved = this.resolveModeId(id);
    if (!resolved) return false;
    if (shortcut === null || shortcut.trim() === '') {
      this.shortcutOverrides.set(resolved, null);
      this.emit();
      return true;
    }
    const normalized = normalizeVisualizationShortcut(shortcut);
    if (!normalized) return false;
    this.shortcutOverrides.set(resolved, normalized);
    this.emit();
    return true;
  }

  findShortcutConflict(shortcut: string, excludeModeId?: string): VisualizationMode | null {
    const target = normalizeVisualizationShortcut(shortcut);
    if (!target) return null;
    const excluded = excludeModeId ? this.resolveModeId(excludeModeId) : null;
    for (const cat of this.categories) {
      for (const m of cat.modes) {
        if (excluded && m.id === excluded) continue;
        const current = this.getShortcut(m.id);
        if (current && normalizeVisualizationShortcut(current) === target) {
          return this.cloneMode(m);
        }
      }
    }
    return null;
  }

  resetShortcuts(): void {
    if (this.shortcutOverrides.size === 0) return;
    this.shortcutOverrides.clear();
    this.emit();
  }

  applyCustomShortcuts(map: Record<string, string | null>): number {
    if (!map || typeof map !== 'object') return 0;
    let applied = 0;
    for (const [key, spec] of Object.entries(map)) {
      const resolved = this.resolveModeId(key);
      if (!resolved) continue;
      if (spec === null || (typeof spec === 'string' && spec.trim() === '')) {
        this.shortcutOverrides.set(resolved, null);
        applied += 1;
      } else if (typeof spec === 'string') {
        const normalized = normalizeVisualizationShortcut(spec);
        if (normalized) {
          this.shortcutOverrides.set(resolved, normalized);
          applied += 1;
        }
      }
    }
    if (applied > 0) this.emit();
    return applied;
  }

  getCategory(idOrTitle: string): VisualizationModeCategory | null {
    const clean = typeof idOrTitle === 'string' ? idOrTitle.trim() : '';
    if (!clean) return null;
    const direct = this.categoryMap.get(clean as VisualizationCategoryId);
    if (direct) {
      return { ...direct, modes: direct.modes.map((m) => this.cloneMode(m)) };
    }
    const low = clean.toLowerCase();
    for (const cat of this.categories) {
      if (cat.title.toLowerCase() === low) {
        return { ...cat, modes: cat.modes.map((m) => this.cloneMode(m)) };
      }
    }
    return null;
  }

  findModes(query: string): VisualizationMode[] {
    const q = typeof query === 'string' ? query.trim().toLowerCase() : '';
    if (!q) return this.getModes();
    const out: VisualizationMode[] = [];
    for (const cat of this.categories) {
      const catMatch = cat.title.toLowerCase().includes(q) || cat.id.toLowerCase().includes(q);
      for (const m of cat.modes) {
        const cloned = this.cloneMode(m);
        if (
          catMatch ||
          cloned.title.toLowerCase().includes(q) ||
          cloned.id.toLowerCase().includes(q) ||
          cloned.tooltip.toLowerCase().includes(q) ||
          (cloned.shortcut && cloned.shortcut.toLowerCase().includes(q)) ||
          (cloned.physicsSetting && cloned.physicsSetting.toLowerCase().includes(q)) ||
          (cloned.studioSetting && cloned.studioSetting.toLowerCase().includes(q))
        ) {
          out.push(cloned);
        }
      }
    }
    return out;
  }

  getCategories(): VisualizationModeCategory[] {
    return this.categories.map((cat) => ({
      ...cat,
      modes: cat.modes.map((m) => this.cloneMode(m)),
    }));
  }

  getModes(categoryId?: VisualizationCategoryId): VisualizationMode[] {
    if (categoryId) {
      const cat = this.categoryMap.get(categoryId);
      return cat ? cat.modes.map((m) => this.cloneMode(m)) : [];
    }
    const out: VisualizationMode[] = [];
    for (const cat of this.categories) {
      for (const m of cat.modes) out.push(this.cloneMode(m));
    }
    return out;
  }

  getMode(id: string): VisualizationMode | null {
    const resolved = this.resolveModeId(id);
    if (!resolved) return null;
    const mode = this.modeMap.get(resolved);
    return mode ? this.cloneMode(mode) : null;
  }

  isModeActive(id: string): boolean {
    const resolved = this.resolveModeId(id);
    if (!resolved) return false;
    const mode = this.modeMap.get(resolved);
    if (!mode || !mode.enabled) return false;
    const cat = this.categoryMap.get(mode.categoryId);
    return Boolean(cat && cat.enabled);
  }

  toggleMode(id: string): boolean {
    const resolved = this.resolveModeId(id);
    if (!resolved) return false;
    const mode = this.modeMap.get(resolved);
    if (!mode) return false;
    mode.enabled = !mode.enabled;
    this.emit();
    return mode.enabled;
  }

  setMode(id: string, enabled: boolean): boolean {
    const resolved = this.resolveModeId(id);
    if (!resolved) return false;
    const mode = this.modeMap.get(resolved);
    if (!mode) return false;
    const next = Boolean(enabled);
    if (mode.enabled !== next) {
      mode.enabled = next;
      this.emit();
    }
    return true;
  }

  setModeEnabled(id: string, enabled: boolean): boolean {
    return this.setMode(id, enabled);
  }

  setModes(patch: Record<string, boolean>): number {
    if (!patch || typeof patch !== 'object') return 0;
    let changed = 0;
    for (const [key, val] of Object.entries(patch)) {
      if (typeof val !== 'boolean') continue;
      const resolved = this.resolveModeId(key);
      if (!resolved) continue;
      const mode = this.modeMap.get(resolved);
      if (mode && mode.enabled !== val) {
        mode.enabled = val;
        changed += 1;
      }
    }
    if (changed > 0) this.emit();
    return changed;
  }

  applyStudioSettings(settings: Record<string, boolean | string>): number {
    if (!settings || typeof settings !== 'object') return 0;
    let changed = 0;
    for (const [rawKey, rawVal] of Object.entries(settings)) {
      const clean = typeof rawKey === 'string' ? rawKey.trim() : '';
      if (!clean) continue;
      const next =
        typeof rawVal === 'boolean'
          ? rawVal
          : rawVal === 'true' || rawVal === '1' || rawVal === 'on';
      let matchedAny = false;
      for (const cat of this.categories) {
        for (const m of cat.modes) {
          if (m.studioSetting === clean || m.physicsSetting === clean) {
            matchedAny = true;
            if (m.enabled !== next) {
              m.enabled = next;
              changed += 1;
            }
          }
        }
      }
      if (!matchedAny) {
        const resolved = this.resolveModeId(clean);
        if (resolved) {
          const mode = this.modeMap.get(resolved);
          if (mode && mode.enabled !== next) {
            mode.enabled = next;
            changed += 1;
          }
        }
      }
    }
    if (changed > 0) this.emit();
    return changed;
  }

  isCategoryEnabled(categoryId: VisualizationCategoryId): boolean {
    return Boolean(this.categoryMap.get(categoryId)?.enabled);
  }

  toggleCategory(categoryId: VisualizationCategoryId): boolean {
    const cat = this.categoryMap.get(categoryId);
    if (!cat) return false;
    cat.enabled = !cat.enabled;
    this.emit();
    return cat.enabled;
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

  registerMode(spec: CustomVisualizationModeSpec): VisualizationMode | null {
    const id = typeof spec.id === 'string' ? spec.id.trim() : '';
    if (!id || this.modeMap.has(id)) return null;
    const cat = this.categoryMap.get(spec.categoryId);
    if (!cat) return null;
    const normalizedShortcut = spec.shortcut ? normalizeVisualizationShortcut(spec.shortcut) : null;
    const mode: VisualizationMode = {
      id: id as VisualizationModeId,
      categoryId: spec.categoryId,
      title: (spec.title || id).trim(),
      tooltip: (spec.tooltip || '').trim(),
      ...(normalizedShortcut ? { shortcut: normalizedShortcut } : {}),
      ...(spec.physicsSetting ? { physicsSetting: spec.physicsSetting } : {}),
      ...(spec.studioSetting ? { studioSetting: spec.studioSetting } : {}),
      ...(spec.verbId !== undefined ? { verbId: spec.verbId } : {}),
      enabled: Boolean(spec.enabled),
    };
    cat.modes.push(mode);
    this.modeMap.set(id, mode);
    if (normalizedShortcut) this.defaultShortcuts.set(id, normalizedShortcut);
    if (typeof spec.getOverlayColor === 'function') {
      this.customOverlayFns.set(id, spec.getOverlayColor);
    }
    this.emit();
    return this.cloneMode(mode);
  }

  unregisterMode(id: string): boolean {
    const clean = typeof id === 'string' ? id.trim() : '';
    if (!clean || this.builtinModeIds.has(clean)) return false;
    const mode = this.modeMap.get(clean);
    if (!mode) return false;
    const cat = this.categoryMap.get(mode.categoryId);
    if (cat) {
      const idx = cat.modes.findIndex((m) => m.id === clean);
      if (idx >= 0) cat.modes.splice(idx, 1);
    }
    this.modeMap.delete(clean);
    this.customOverlayFns.delete(clean);
    this.defaultShortcuts.delete(clean);
    this.shortcutOverrides.delete(clean);
    this.emit();
    return true;
  }

  getModesByVerbId(verbId: number): VisualizationMode[] {
    if (!Number.isFinite(verbId)) return [];
    const out: VisualizationMode[] = [];
    for (const cat of this.categories) {
      for (const m of cat.modes) {
        if (m.verbId === verbId) out.push({ ...m });
      }
    }
    return out;
  }

  applyVerbToggle(verbId: number, enabled?: boolean): VisualizationMode[] {
    if (!Number.isFinite(verbId)) return [];
    const targets: VisualizationMode[] = [];
    for (const cat of this.categories) {
      for (const m of cat.modes) {
        if (m.verbId === verbId) targets.push(m);
      }
    }
    if (targets.length === 0) return [];
    const next = enabled !== undefined ? Boolean(enabled) : !targets.some((m) => this.isModeActive(m.id));
    let changed = false;
    for (const m of targets) {
      if (next) {
        const cat = this.categoryMap.get(m.categoryId);
        if (cat && !cat.enabled) {
          cat.enabled = true;
          changed = true;
        }
      }
      if (m.enabled !== next) {
        m.enabled = next;
        changed = true;
      }
    }
    if (changed) this.emit();
    return targets.map((m) => this.cloneMode(m));
  }

  applyStudioSetting(key: string, value: boolean | string): VisualizationModeId | null {
    const clean = typeof key === 'string' ? key.trim() : '';
    if (!clean) return null;
    const next =
      typeof value === 'boolean'
        ? value
        : value === 'true' || value === '1' || value === 'on';
    const matched: VisualizationMode[] = [];
    for (const cat of this.categories) {
      for (const m of cat.modes) {
        if (m.studioSetting === clean || m.physicsSetting === clean) {
          matched.push(m);
        }
      }
    }
    if (matched.length > 0) {
      let changed = false;
      for (const m of matched) {
        if (m.enabled !== next) {
          m.enabled = next;
          changed = true;
        }
      }
      if (changed) this.emit();
      return matched[0].id;
    }
    const resolved = this.resolveModeId(clean);
    if (!resolved) return null;
    this.setMode(resolved, next);
    return resolved;
  }

  getStudioSettingsSnapshot(): Record<string, boolean> {
    const out: Record<string, boolean> = {};
    for (const cat of this.categories) {
      for (const m of cat.modes) {
        const active = cat.enabled && m.enabled;
        if (m.studioSetting) out[m.studioSetting] = Boolean(out[m.studioSetting]) || active;
        if (m.physicsSetting) out[m.physicsSetting] = Boolean(out[m.physicsSetting]) || active;
      }
    }
    return out;
  }

  getActiveModes(): VisualizationMode[] {
    const out: VisualizationMode[] = [];
    for (const cat of this.categories) {
      if (!cat.enabled) continue;
      for (const m of cat.modes) {
        if (m.enabled) out.push(this.cloneMode(m));
      }
    }
    return out;
  }

  getActiveModeIds(): VisualizationModeId[] {
    return this.getActiveModes().map((m) => m.id);
  }

  hasActiveModes(): boolean {
    for (const cat of this.categories) {
      if (!cat.enabled) continue;
      for (const m of cat.modes) {
        if (m.enabled) return true;
      }
    }
    return false;
  }

  getSummary(): {
    totalCategories: number;
    enabledCategories: number;
    totalModes: number;
    activeModes: number;
    activeByCategory: Record<VisualizationCategoryId, number>;
  } {
    let enabledCategories = 0;
    let totalModes = 0;
    let activeModes = 0;
    const activeByCategory: Record<VisualizationCategoryId, number> = {
      geometry: 0,
      physics: 0,
      lighting: 0,
      audio: 0,
      navigation: 0,
      'ui-world': 0,
    };
    for (const cat of this.categories) {
      if (cat.enabled) enabledCategories += 1;
      totalModes += cat.modes.length;
      let catActive = 0;
      if (cat.enabled) {
        for (const m of cat.modes) {
          if (m.enabled) catActive += 1;
        }
      }
      activeByCategory[cat.id] = catActive;
      activeModes += catActive;
    }
    return {
      totalCategories: this.categories.length,
      enabledCategories,
      totalModes,
      activeModes,
      activeByCategory,
    };
  }

  enableAllInCategory(categoryId: VisualizationCategoryId): number {
    const cat = this.categoryMap.get(categoryId);
    if (!cat) return 0;
    let changed = 0;
    if (!cat.enabled) {
      cat.enabled = true;
      changed += 1;
    }
    for (const m of cat.modes) {
      if (!m.enabled) {
        m.enabled = true;
        changed += 1;
      }
    }
    if (changed > 0) this.emit();
    return cat.modes.length;
  }

  disableAllInCategory(categoryId: VisualizationCategoryId): number {
    const cat = this.categoryMap.get(categoryId);
    if (!cat) return 0;
    let disabled = 0;
    for (const m of cat.modes) {
      if (m.enabled) {
        m.enabled = false;
        disabled += 1;
      }
    }
    if (disabled > 0) this.emit();
    return disabled;
  }

  getOverlayOpacity(): number {
    return this.overlayOpacity;
  }

  setOverlayOpacity(alpha: number): number {
    const clamped = Number.isFinite(alpha) ? Math.min(1, Math.max(0.05, alpha)) : 1;
    if (Math.abs(clamped - this.overlayOpacity) > 1e-6) {
      this.overlayOpacity = clamped;
      this.emit();
    }
    return this.overlayOpacity;
  }

  reset(): void {
    let changed = false;
    if (this.overlayOpacity !== 1) {
      this.overlayOpacity = 1;
      changed = true;
    }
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

  subscribeMode(
    id: string,
    listener: (active: boolean, mode: VisualizationMode) => void,
  ): () => void {
    const resolved = this.resolveModeId(id);
    if (!resolved) return () => {};
    let prev = this.isModeActive(resolved);
    return this.subscribe(() => {
      const next = this.isModeActive(resolved);
      if (next !== prev) {
        prev = next;
        const mode = this.getMode(resolved);
        if (mode) listener(next, mode);
      }
    });
  }

  clearPersisted(
    storage: VizStorageLike | null = this.storage ?? resolveDefaultStorage(),
    key = this.storageKey,
  ): boolean {
    if (!storage || typeof storage.removeItem !== 'function') return false;
    try {
      storage.removeItem(key);
      return true;
    } catch {
      return false;
    }
  }

  serialize(): VisualizationModeSnapshot {
    const categories: Record<string, boolean> = {};
    const modes: Record<string, boolean> = {};
    for (const cat of this.categories) {
      categories[cat.id] = cat.enabled;
      for (const m of cat.modes) {
        if (m.enabled) modes[m.id] = true;
      }
    }
    const shortcuts: Record<string, string | null> = {};
    for (const [id, spec] of this.shortcutOverrides.entries()) {
      shortcuts[id] = spec;
    }
    const snap: {
      version: 1;
      categories: Record<string, boolean>;
      modes: Record<string, boolean>;
      shortcuts?: Record<string, string | null>;
      overlayOpacity?: number;
    } = { version: 1, categories, modes };
    if (Object.keys(shortcuts).length > 0) snap.shortcuts = shortcuts;
    if (this.overlayOpacity !== 1) snap.overlayOpacity = this.overlayOpacity;
    return snap;
  }

  hydrate(raw: unknown): boolean {
    if (!raw || typeof raw !== 'object') return false;
    const obj = raw as Record<string, unknown>;
    const rawCats = obj.categories && typeof obj.categories === 'object'
      ? (obj.categories as Record<string, unknown>)
      : null;
    const rawModes = obj.modes && typeof obj.modes === 'object'
      ? (obj.modes as Record<string, unknown>)
      : null;
    const rawShortcuts = obj.shortcuts && typeof obj.shortcuts === 'object'
      ? (obj.shortcuts as Record<string, unknown>)
      : null;
    if (!rawCats && !rawModes && !rawShortcuts) return false;

    let changed = false;
    if (rawCats) {
      const seenCats = new Set<VisualizationCategoryId>();
      for (const [catId, val] of Object.entries(rawCats)) {
        const cat = this.categoryMap.get(catId as VisualizationCategoryId);
        if (cat && typeof val === 'boolean') {
          seenCats.add(cat.id);
          if (cat.enabled !== val) {
            cat.enabled = val;
            changed = true;
          }
        }
      }
      for (const cat of this.categories) {
        if (!seenCats.has(cat.id) && !cat.enabled) {
          cat.enabled = true;
          changed = true;
        }
      }
    }
    if (rawModes) {
      const nextStates = new Map<VisualizationModeId, boolean>();
      for (const [modeKey, val] of Object.entries(rawModes)) {
        if (typeof val !== 'boolean') continue;
        const resolved = this.resolveModeId(modeKey);
        if (!resolved) continue;
        nextStates.set(resolved, val);
      }
      for (const mode of this.modeMap.values()) {
        const nextVal = nextStates.get(mode.id) ?? false;
        if (mode.enabled !== nextVal) {
          mode.enabled = nextVal;
          changed = true;
        }
      }
    }
    if (rawShortcuts) {
      if (this.shortcutOverrides.size > 0) {
        this.shortcutOverrides.clear();
        changed = true;
      }
      for (const [modeKey, val] of Object.entries(rawShortcuts)) {
        const resolved = this.resolveModeId(modeKey);
        if (!resolved) continue;
        if (val === null) {
          this.shortcutOverrides.set(resolved, null);
          changed = true;
        } else if (typeof val === 'string') {
          const normalized = normalizeVisualizationShortcut(val);
          if (normalized) {
            this.shortcutOverrides.set(resolved, normalized);
            changed = true;
          }
        }
      }
    }
    if (typeof obj.overlayOpacity === 'number' && Number.isFinite(obj.overlayOpacity)) {
      const clamped = Math.min(1, Math.max(0.05, obj.overlayOpacity));
      if (Math.abs(clamped - this.overlayOpacity) > 1e-6) {
        this.overlayOpacity = clamped;
        changed = true;
      }
    } else if (this.overlayOpacity !== 1) {
      this.overlayOpacity = 1;
      changed = true;
    }
    if (changed) this.emit();
    return true;
  }

  persist(storage: VizStorageLike | null = this.storage ?? resolveDefaultStorage(), key = this.storageKey): boolean {
    if (!storage) return false;
    try {
      storage.setItem(key, JSON.stringify(this.serialize()));
      return true;
    } catch {
      return false;
    }
  }

  restore(storage: VizStorageLike | null = this.storage ?? resolveDefaultStorage(), key = this.storageKey): boolean {
    if (!storage) return false;
    try {
      const raw = storage.getItem(key);
      if (!raw) return false;
      const parsed: unknown = JSON.parse(raw);
      return this.hydrate(parsed);
    } catch {
      return false;
    }
  }

  findModeByShortcut(ev: ShortcutKeyEventLike): VisualizationMode | null {
    if (!ev || ev.isComposing || ev.keyCode === 229) return null;
    for (const cat of this.categories) {
      for (const m of cat.modes) {
        const activeShortcut = this.getShortcut(m.id);
        if (activeShortcut && matchesVisualizationShortcut(ev, activeShortcut)) {
          return this.cloneMode(m);
        }
      }
    }
    return null;
  }

  handleShortcutEvent(ev: ShortcutKeyEventLike, opts: BindShortcutsOptions = {}): VisualizationMode | null {
    if (!ev || ev.isComposing || ev.keyCode === 229) return null;
    if (!opts.allowInInputs && isEditableEventTarget(ev.target)) return null;
    const match = this.findModeByShortcut(ev);
    if (!match) return null;
    ev.preventDefault?.();
    if (!this.isCategoryEnabled(match.categoryId)) {
      this.setCategoryEnabled(match.categoryId, true);
      if (!match.enabled) this.setMode(match.id, true);
    } else {
      this.toggleMode(match.id);
    }
    const next = this.isModeActive(match.id);
    const updated = this.getMode(match.id);
    if (updated && opts.onToggle) {
      opts.onToggle(updated, next);
    }
    return updated;
  }

  // Attaches a keydown listener to the target's ownerDocument (safe for popout windows).
  bindShortcuts(
    target: {
      ownerDocument?: { addEventListener: Function; removeEventListener: Function } | null;
      addEventListener?: Function;
      removeEventListener?: Function;
    } | null,
    opts: BindShortcutsOptions = {},
  ): () => void {
    if (!target) return () => {};
    const doc =
      'ownerDocument' in target && target.ownerDocument
        ? target.ownerDocument
        : target;
    if (typeof doc.addEventListener !== 'function' || typeof doc.removeEventListener !== 'function') {
      return () => {};
    }
    const handler = (ev: ShortcutKeyEventLike) => {
      this.handleShortcutEvent(ev, opts);
    };
    doc.addEventListener('keydown', handler);
    let disposed = false;
    return () => {
      if (disposed) return;
      disposed = true;
      doc.removeEventListener?.('keydown', handler);
    };
  }

  // Composites all active visualization modes for a part via Porter-Duff source-over blending.
  getCombinedPartOverlayColor(part: VizPartLike): RgbaColor | null {
    let outR = 0;
    let outG = 0;
    let outB = 0;
    let outA = 0;
    for (const cat of this.categories) {
      if (!cat.enabled) continue;
      for (const m of cat.modes) {
        if (!m.enabled) continue;
        const col = this.getPartOverlayColor(m.id, part);
        if (!col) continue;
        const [sr, sg, sb, sa] = col;
        const a = clamp01(sa);
        if (a <= 0) continue;
        const nextA = a + outA * (1 - a);
        if (nextA > 0) {
          outR = (sr * a + outR * outA * (1 - a)) / nextA;
          outG = (sg * a + outG * outA * (1 - a)) / nextA;
          outB = (sb * a + outB * outA * (1 - a)) / nextA;
          outA = nextA;
        }
      }
    }
    return outA > 0 ? [clamp01(outR), clamp01(outG), clamp01(outB), clamp01(outA)] : null;
  }

  getPartOverlayColorCss(modeId: string, part: VizPartLike): string | null {
    const col = this.getPartOverlayColor(modeId, part);
    return col ? rgbaToCss(col) : null;
  }

  getCombinedPartOverlayColorCss(part: VizPartLike): string | null {
    const col = this.getCombinedPartOverlayColor(part);
    return col ? rgbaToCss(col) : null;
  }

  // Returns a deterministic RGBA tint in [0, 1] for WebGL2 overlay rendering,
  // or null when the mode has no overlay for the given part or is unknown.
  getPartOverlayColor(modeId: string, part: VizPartLike): RgbaColor | null {
    const raw = this.computePartOverlayColor(modeId, part);
    if (!raw) return null;
    if (this.overlayOpacity >= 1 - 1e-6) return raw;
    return [raw[0], raw[1], raw[2], clamp01(raw[3] * this.overlayOpacity)];
  }

  private computePartOverlayColor(modeId: string, part: VizPartLike): RgbaColor | null {
    const resolved = this.resolveModeId(modeId) ?? modeId;
    const customFn = this.customOverlayFns.get(resolved);
    if (customFn) return customFn(part);
    switch (resolved) {
      case 'Wireframe':
        return [0.24, 0.72, 1.0, 0.85];

      case 'BoundingBoxes':
        return [0.18, 0.84, 0.96, 0.65];

      case 'GridMaterial':
        return [0.56, 0.72, 0.88, 0.45];

      case 'CollisionGeometry': {
        const canCollide = readBool(readProp(part, 'canCollide'), true);
        if (!canCollide) return [0.78, 0.62, 0.25, 0.28];
        const cls = readString(readProp(part, 'className'), 'Part');
        const shape = readString(readProp(part, 'shape'), '');
        if (
          cls === 'MeshPart' ||
          cls === 'UnionOperation' ||
          cls === 'NegateOperation' ||
          cls === 'IntersectOperation' ||
          cls === 'PartOperation'
        ) {
          return [0.18, 0.88, 0.56, 0.62];
        }
        if (
          shape === 'Ball' ||
          shape === 'Sphere' ||
          shape === 'Cylinder' ||
          shape === 'Capsule' ||
          shape === 'Wedge' ||
          shape === 'CornerWedge'
        ) {
          return [0.22, 0.78, 0.92, 0.58];
        }
        return [0.24, 0.85, 0.36, 0.52];
      }

      case 'Collisions': {
        const canCollide = readBool(readProp(part, 'canCollide'), true);
        const canTouch = readBool(readProp(part, 'canTouch'), true);
        const canQuery = readBool(readProp(part, 'canQuery'), true);
        if (canCollide) return [0.16, 0.86, 0.42, 0.62];
        if (canTouch || canQuery) return [0.95, 0.72, 0.18, 0.42];
        return [0.5, 0.52, 0.58, 0.18];
      }

      case 'DecompositionGeometry': {
        const cls = readString(readProp(part, 'className'), 'Part');
        const fidelity = readString(readProp(part, 'collisionFidelity'), 'Default');
        const isComplex =
          cls === 'MeshPart' ||
          cls === 'UnionOperation' ||
          cls === 'NegateOperation' ||
          cls === 'IntersectOperation' ||
          cls === 'PartOperation';
        if (!isComplex) return [0.35, 0.55, 0.75, 0.24];
        if (fidelity === 'PreciseConvexDecomposition') return [0.92, 0.36, 0.78, 0.74];
        if (fidelity === 'Hull') return [0.24, 0.82, 0.94, 0.66];
        if (fidelity === 'Box') return [0.96, 0.68, 0.22, 0.58];
        const key = String(readProp(part, 'id') ?? readProp(part, 'name') ?? cls);
        const h = (hashString(key) % 360) / 360;
        const [r, g, b] = hslToRgb(h, 0.78, 0.56);
        return [r, g, b, 0.7];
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
        if (
          ownerRaw === null ||
          ownerRaw === undefined ||
          ownerRaw === '' ||
          ownerRaw === 0 ||
          ownerRaw === 'server'
        ) {
          return [0.32, 0.46, 0.92, 0.65];
        }
        const h = (hashString(String(ownerRaw)) % 360) / 360;
        const [r, g, b] = hslToRgb(h, 0.75, 0.54);
        return [r, g, b, 0.68];
      }

      case 'ContactPoints':
      case 'AreContactPointsShown': {
        const inContact = readBool(readProp(part, 'inContact'), false);
        if (inContact) return [1.0, 0.16, 0.42, 0.82];
        const anchored = readBool(readProp(part, 'anchored'), false);
        const canCollide = readBool(readProp(part, 'canCollide'), true);
        if (!anchored && canCollide) return [0.98, 0.64, 0.12, 0.56];
        return [0.38, 0.42, 0.48, 0.2];
      }

      case 'AreMechanismsShown': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        const mechKey =
          readProp(part, 'mechanismId') ??
          readProp(part, 'assemblyRootId') ??
          readProp(part, 'id') ??
          readProp(part, 'name');
        if (anchored && mechKey === undefined) return [0.42, 0.46, 0.52, 0.3];
        const h = (hashString(String(mechKey ?? 'mechanism')) % 360) / 360;
        const [r, g, b] = hslToRgb(h, anchored ? 0.42 : 0.82, anchored ? 0.48 : 0.56);
        return [r, g, b, anchored ? 0.44 : 0.72];
      }

      case 'AreRegionsShown': {
        const [px, py, pz] = readPartPosition(part);
        const rx = Math.floor(px / 32);
        const ry = Math.floor(py / 32);
        const rz = Math.floor(pz / 32);
        const h = (hashString(`${rx},${ry},${rz}`) % 360) / 360;
        const [r, g, b] = hslToRgb(h, 0.68, 0.52);
        return [r, g, b, 0.54];
      }

      case 'AreUnalignedPartsShown': {
        const [px, py, pz] = readPartPosition(part);
        const [rx, ry, rz] = readPartRotation(part);
        const offGrid = (v: number): boolean => Math.abs(v - Math.round(v)) > 1e-3;
        const offAngle = (deg: number): boolean => Math.abs(deg / 90 - Math.round(deg / 90)) > 1e-3;
        const unaligned =
          offGrid(px) || offGrid(py) || offGrid(pz) || offAngle(rx) || offAngle(ry) || offAngle(rz);
        return unaligned ? [1.0, 0.24, 0.24, 0.78] : [0.24, 0.76, 0.44, 0.22];
      }

      case 'AreAssembliesShown': {
        const rootKey =
          readProp(part, 'assemblyRootId') ??
          readProp(part, 'id') ??
          readProp(part, 'name') ??
          'assembly';
        const anchored = readBool(readProp(part, 'anchored'), false);
        const h = (hashString(`asm:${String(rootKey)}`) % 360) / 360;
        const [r, g, b] = hslToRgb(h, anchored ? 0.35 : 0.8, 0.54);
        return [r, g, b, anchored ? 0.42 : 0.72];
      }

      case 'AreAwakePartsHighlighted': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return [0.42, 0.45, 0.5, 0.2];
        const isAwake = readBool(readProp(part, 'isAwake'), true);
        return isAwake ? [1.0, 0.32, 0.18, 0.82] : [0.28, 0.56, 0.88, 0.38];
      }

      case 'AreContactIslandsShown':
      case 'AreSolverIslandsShown': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return [0.4, 0.44, 0.5, 0.24];
        const islandKey =
          readProp(part, 'islandId') ??
          readProp(part, 'assemblyRootId') ??
          readProp(part, 'id') ??
          'island';
        const prefix = resolved === 'AreSolverIslandsShown' ? 'solver:' : 'contact:';
        const h = (hashString(`${prefix}${String(islandKey)}`) % 360) / 360;
        const [r, g, b] = hslToRgb(h, 0.78, 0.55);
        return [r, g, b, 0.72];
      }

      case 'AreAssemblyCentersOfMassShown': {
        const isRoot =
          readBool(readProp(part, 'isAssemblyRoot'), false) ||
          (readProp(part, 'assemblyRootId') !== undefined &&
            String(readProp(part, 'assemblyRootId')) === String(readProp(part, 'id')));
        if (isRoot) return [1.0, 0.84, 0.14, 0.86];
        const anchored = readBool(readProp(part, 'anchored'), false);
        return anchored ? [0.42, 0.45, 0.5, 0.2] : [0.92, 0.58, 0.22, 0.48];
      }

      case 'AreJointCoordinatesShown': {
        const cls = readString(readProp(part, 'className'), '');
        const hasJoint =
          readBool(readProp(part, 'hasWeld'), false) ||
          readBool(readProp(part, 'hasConstraint'), false) ||
          cls === 'Weld' ||
          cls === 'WeldConstraint' ||
          cls === 'Motor6D' ||
          cls === 'Snap' ||
          cls === 'ManualWeld' ||
          cls === 'ManualGlue' ||
          cls === 'Glue' ||
          cls === 'Rotate' ||
          cls === 'RotateP' ||
          cls === 'RotateV' ||
          cls === 'Attachment' ||
          cls.endsWith('Constraint');
        if (!hasJoint) return null;
        return [0.24, 0.88, 0.76, 0.8];
      }

      case 'AreTimestepsShown': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return [0.42, 0.45, 0.5, 0.2];
        const hz = readNumber(readProp(part, 'timestepHz'), 60);
        if (hz >= 240) return [0.96, 0.22, 0.22, 0.8];
        if (hz >= 120) return [0.98, 0.76, 0.16, 0.76];
        return [0.22, 0.86, 0.42, 0.72];
      }

      case 'AreNonAnchorsShown': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return null;
        return [0.98, 0.36, 0.2, 0.76];
      }

      case 'AreBodyTypesShown': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return [0.26, 0.54, 0.92, 0.52];
        const isAwake = readBool(readProp(part, 'isAwake'), true);
        return isAwake ? [0.96, 0.42, 0.18, 0.76] : [0.58, 0.42, 0.88, 0.54];
      }

      case 'AreCollisionCostsShown': {
        const canCollide = readBool(readProp(part, 'canCollide'), true);
        if (!canCollide) return [0.38, 0.42, 0.48, 0.16];
        const cls = readString(readProp(part, 'className'), 'Part');
        const fidelity = readString(readProp(part, 'collisionFidelity'), 'Default');
        const tris = estimatePartTriangles(part);
        let cost = 0.15;
        if (
          cls === 'MeshPart' ||
          cls === 'UnionOperation' ||
          cls === 'NegateOperation' ||
          cls === 'IntersectOperation' ||
          cls === 'PartOperation'
        ) {
          cost = fidelity === 'PreciseConvexDecomposition' ? 0.95 : fidelity === 'Hull' ? 0.45 : 0.72;
        } else if (tris > 64) {
          cost = 0.55;
        }
        const [r, g, b] = heatmapGradient(cost);
        return [r, g, b, 0.74];
      }

      case 'AreWorldCoordsShown':
        return [0.22, 0.68, 0.96, 0.48];

      case 'AreModelCoordsShown': {
        const cls = readString(readProp(part, 'className'), '');
        if (cls === 'Model' || readBool(readProp(part, 'isAssemblyRoot'), false)) {
          return [0.96, 0.72, 0.18, 0.76];
        }
        return [0.46, 0.54, 0.66, 0.24];
      }

      case 'ArePartCoordsShown':
        return [0.34, 0.86, 0.64, 0.52];

      case 'IsReceiveAgeShown': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return [0.42, 0.45, 0.5, 0.18];
        const age = clamp01(readNumber(readProp(part, 'receiveAge'), 0) / 0.25);
        const [r, g, b] = heatmapGradient(age);
        return [r, g, b, 0.72];
      }

      case 'IsInterpolationThrottleShown': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return [0.42, 0.45, 0.5, 0.18];
        const throttled = readBool(readProp(part, 'isThrottled'), false);
        return throttled ? [0.98, 0.48, 0.14, 0.78] : [0.24, 0.78, 0.46, 0.34];
      }

      case 'IsTreeShown': {
        const isRoot = readBool(readProp(part, 'isAssemblyRoot'), false);
        if (isRoot) return [0.98, 0.82, 0.16, 0.84];
        const hasJoint =
          readBool(readProp(part, 'hasWeld'), false) ||
          readBool(readProp(part, 'hasConstraint'), false);
        return hasJoint ? [0.28, 0.84, 0.68, 0.72] : [0.46, 0.52, 0.62, 0.22];
      }

      case 'ShowFluidForcesForSelectedOrHoveredMechanisms': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return null;
        return [0.18, 0.76, 0.98, 0.68];
      }

      case 'ConstraintDetails':
      case 'ConstraintDrawOnTop': {
        const cls = readString(readProp(part, 'className'), '');
        const count = Math.max(0, readNumber(readProp(part, 'constraintCount'), 0));
        const hasConstraint =
          readBool(readProp(part, 'hasConstraint'), false) ||
          count > 0 ||
          cls.endsWith('Constraint') ||
          cls === 'Attachment';
        if (!hasConstraint) return null;
        return resolved === 'ConstraintDrawOnTop'
          ? [1.0, 0.72, 0.12, 0.92]
          : [0.96, 0.62, 0.14, 0.78];
      }

      case 'PivotIndicator': {
        const isRoot =
          readBool(readProp(part, 'isAssemblyRoot'), false) ||
          readString(readProp(part, 'className'), '') === 'Model' ||
          readProp(part, 'pivotOffset') !== undefined;
        return isRoot ? [0.98, 0.84, 0.22, 0.84] : [0.46, 0.72, 0.96, 0.44];
      }

      case 'GlobalWind': {
        const anchored = readBool(readProp(part, 'anchored'), false);
        if (anchored) return null;
        return [0.24, 0.86, 0.98, 0.54];
      }

      case 'Welds': {
        const cls = readString(readProp(part, 'className'), '');
        const count = Math.max(0, readNumber(readProp(part, 'weldCount'), 0));
        const hasWeld =
          readBool(readProp(part, 'hasWeld'), false) ||
          count > 0 ||
          cls === 'Weld' ||
          cls === 'WeldConstraint' ||
          cls === 'Motor6D' ||
          cls === 'Snap' ||
          cls === 'ManualWeld' ||
          cls === 'ManualGlue' ||
          cls === 'Glue' ||
          cls === 'Rotate' ||
          cls === 'RotateP' ||
          cls === 'RotateV';
        if (!hasWeld) return null;
        return [0.2, 0.9, 0.42, 0.78];
      }

      case 'Lighting':
      case 'LightInfluence': {
        const cls = readString(readProp(part, 'className'), '');
        const material = readString(readProp(part, 'material'), 'Plastic');
        const isLightClass =
          cls === 'PointLight' || cls === 'SpotLight' || cls === 'SurfaceLight';
        const isLightSource =
          readBool(readProp(part, 'isLightSource'), false) ||
          isLightClass ||
          material === 'Neon';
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

      case 'AudioEmitters': {
        const cls = readString(readProp(part, 'className'), '');
        const hasEmitter =
          readBool(readProp(part, 'hasAudioEmitter'), false) ||
          readNumber(readProp(part, 'audioCount'), 0) > 0 ||
          cls === 'AudioEmitter' ||
          cls === 'Sound';
        const hasListener =
          readBool(readProp(part, 'hasAudioListener'), false) || cls === 'AudioListener';
        if (hasEmitter) return [0.18, 0.78, 0.98, 0.78];
        if (hasListener) return [0.64, 0.38, 0.98, 0.78];
        return null;
      }

      case 'NavigationMesh': {
        const modifier = readString(readProp(part, 'pathfindingModifier'), '').trim();
        if (modifier) return [0.96, 0.54, 0.16, 0.72];
        const explicitNav = readProp(part, 'isNavigable');
        const canCollide = readBool(readProp(part, 'canCollide'), true);
        const anchored = readBool(readProp(part, 'anchored'), false);
        const navigable = typeof explicitNav === 'boolean' ? explicitNav : anchored && canCollide;
        return navigable ? [0.22, 0.72, 0.96, 0.56] : [0.46, 0.48, 0.52, 0.16];
      }

      case 'GUI':
      case 'UI': {
        const hasGui = readBool(readProp(part, 'hasGui'), false);
        const cls = readString(readProp(part, 'className'), '');
        if (
          hasGui ||
          cls === 'SurfaceGui' ||
          cls === 'BillboardGui' ||
          cls === 'ScreenGui' ||
          cls === 'AdGui'
        ) {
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

  getOverlayLegend(modeId: string): VisualizationLegendEntry[] {
    const resolved = this.resolveModeId(modeId) ?? modeId;
    switch (resolved) {
      case 'AnchoredParts':
        return [
          { label: 'Anchored (Static)', color: [0.22, 0.52, 0.96, 0.58] },
          { label: 'Unanchored (Dynamic)', color: [0.95, 0.32, 0.22, 0.72] },
        ];
      case 'Collisions':
        return [
          { label: 'CanCollide', color: [0.16, 0.86, 0.42, 0.62] },
          { label: 'CanTouch / CanQuery Only', color: [0.95, 0.72, 0.18, 0.42] },
          { label: 'Non-Collidable', color: [0.5, 0.52, 0.58, 0.18] },
        ];
      case 'DecompositionGeometry':
        return [
          { label: 'PreciseConvexDecomposition', color: [0.92, 0.36, 0.78, 0.74] },
          { label: 'Hull', color: [0.24, 0.82, 0.94, 0.66] },
          { label: 'Box', color: [0.96, 0.68, 0.22, 0.58] },
        ];
      case 'AreTimestepsShown':
        return [
          { label: '60 Hz', color: [0.22, 0.86, 0.42, 0.72] },
          { label: '120 Hz', color: [0.98, 0.76, 0.16, 0.76] },
          { label: '240 Hz', color: [0.96, 0.22, 0.22, 0.8] },
        ];
      case 'AreBodyTypesShown':
        return [
          { label: 'Static (Anchored)', color: [0.26, 0.54, 0.92, 0.52] },
          { label: 'Awake Dynamic', color: [0.96, 0.42, 0.18, 0.76] },
          { label: 'Sleeping Dynamic', color: [0.58, 0.42, 0.88, 0.54] },
        ];
      case 'AreAwakePartsHighlighted':
        return [
          { label: 'Awake', color: [1.0, 0.32, 0.18, 0.82] },
          { label: 'Sleeping', color: [0.28, 0.56, 0.88, 0.38] },
        ];
      case 'AreUnalignedPartsShown':
        return [
          { label: 'Off-Grid / Unaligned', color: [1.0, 0.24, 0.24, 0.78] },
          { label: 'Grid-Aligned', color: [0.24, 0.76, 0.44, 0.22] },
        ];
      case 'AudioEmitters':
        return [
          { label: 'AudioEmitter / Sound', color: [0.18, 0.78, 0.98, 0.78] },
          { label: 'AudioListener', color: [0.64, 0.38, 0.98, 0.78] },
        ];
      case 'NavigationMesh':
        return [
          { label: 'Walkable Surface', color: [0.22, 0.72, 0.96, 0.56] },
          { label: 'PathfindingModifier', color: [0.96, 0.54, 0.16, 0.72] },
        ];
      case 'ContactPoints':
      case 'AreContactPointsShown':
        return [
          { label: 'Active Contact', color: [1.0, 0.16, 0.42, 0.82] },
          { label: 'Dynamic Collidable', color: [0.98, 0.64, 0.12, 0.56] },
        ];
      case 'ShadowCasters':
        return [
          { label: 'Casts Shadow', color: [0.68, 0.32, 0.92, 0.6] },
          { label: 'No Shadow / Transparent', color: [0.55, 0.58, 0.62, 0.22] },
        ];
      case 'Lighting':
      case 'LightInfluence':
        return [
          { label: 'Light Emitter / Neon', color: [1.0, 0.92, 0.32, 0.8] },
          { label: 'Lit Surface', color: [0.98, 0.86, 0.28, 0.65] },
        ];
      case 'PartHeatmap':
        return [
          { label: 'Low Complexity', color: [0.1, 0.35, 0.95, 0.68] },
          { label: 'Medium Complexity', color: [0.1, 0.9, 0.2, 0.68] },
          { label: 'High Complexity', color: [0.95, 0.15, 0.1, 0.68] },
        ];
      case 'CollisionGeometry':
        return [
          { label: 'Block / Primitive', color: [0.24, 0.85, 0.36, 0.52] },
          { label: 'Mesh / Union', color: [0.18, 0.88, 0.56, 0.62] },
          { label: 'Non-Collidable', color: [0.78, 0.62, 0.25, 0.28] },
        ];
      case 'ConstraintDetails':
      case 'ConstraintDrawOnTop':
        return [{ label: 'Constraint / Attachment', color: [0.96, 0.62, 0.14, 0.78] }];
      case 'PivotIndicator':
        return [
          { label: 'Model / Assembly Pivot', color: [0.98, 0.84, 0.22, 0.84] },
          { label: 'Part Pivot', color: [0.46, 0.72, 0.96, 0.44] },
        ];
      case 'GlobalWind':
        return [{ label: 'Wind-Affected Dynamic Part', color: [0.24, 0.86, 0.98, 0.54] }];
      case 'Welds':
        return [{ label: 'Weld / Motor6D / Joint', color: [0.2, 0.9, 0.42, 0.78] }];
      case 'GUI':
      case 'UI':
        return [{ label: 'SurfaceGui / BillboardGui / ScreenGui', color: [0.14, 0.84, 0.82, 0.68] }];
      case 'PlaceAnnotations':
        return [
          { label: 'Single Annotation', color: [0.98, 0.76, 0.18, 0.72] },
          { label: 'Multiple Annotations', color: [0.98, 0.48, 0.12, 0.82] },
        ];
      case 'IsReceiveAgeShown':
        return [
          { label: 'Fresh (0ms)', color: [0.1, 0.35, 0.95, 0.72] },
          { label: 'Delayed (~125ms)', color: [0.1, 0.9, 0.2, 0.72] },
          { label: 'Stale (>=250ms)', color: [0.95, 0.15, 0.1, 0.72] },
        ];
      case 'IsInterpolationThrottleShown':
        return [
          { label: 'Throttled', color: [0.98, 0.48, 0.14, 0.78] },
          { label: 'Unthrottled', color: [0.24, 0.78, 0.46, 0.34] },
        ];
      case 'IsTreeShown':
        return [
          { label: 'Assembly Root', color: [0.98, 0.82, 0.16, 0.84] },
          { label: 'Connected Joint', color: [0.28, 0.84, 0.68, 0.72] },
        ];
      case 'ShowFluidForcesForSelectedOrHoveredMechanisms':
        return [{ label: 'Dynamic Fluid Force', color: [0.18, 0.76, 0.98, 0.68] }];
      case 'AreJointCoordinatesShown':
        return [{ label: 'Joint / Attachment Axes', color: [0.24, 0.88, 0.76, 0.8] }];
      case 'AreNonAnchorsShown':
        return [{ label: 'Unanchored Part', color: [0.98, 0.36, 0.2, 0.76] }];
      case 'AreAssemblyCentersOfMassShown':
        return [
          { label: 'Assembly Root CoM', color: [1.0, 0.84, 0.14, 0.86] },
          { label: 'Member Part', color: [0.92, 0.58, 0.22, 0.48] },
        ];
      case 'AreCollisionCostsShown':
        return [
          { label: 'Low Cost', color: [0.1, 0.35, 0.95, 0.74] },
          { label: 'Moderate Cost', color: [0.96, 0.68, 0.22, 0.74] },
          { label: 'High Cost (Precise)', color: [0.95, 0.15, 0.1, 0.74] },
        ];
      default:
        return [];
    }
  }

  private emit(): void {
    if (this.autoPersist && this.storage) {
      this.persist(this.storage, this.storageKey);
    }
    const active = this.getActiveModes();
    for (const listener of Array.from(this.listeners)) {
      try {
        listener(active);
      } catch {
        // Isolate subscriber errors so remaining listeners still receive updates
      }
    }
  }
}

function resolveClickElement(target: EventTarget | null): HTMLElement | null {
  if (!target || typeof target !== 'object') return null;
  const candidate = target as { closest?: unknown; parentElement?: HTMLElement | null };
  if (typeof candidate.closest === 'function') return candidate as unknown as HTMLElement;
  return candidate.parentElement ?? null;
}

export function mountVisualizationModesPopover(
  container: HTMLElement | null,
  manager: VisualizationModeManager,
  opts: VisualizationModesPopoverOptions = {},
): MountedVisualizationModesPopover {
  if (!container) {
    return { refresh: () => {}, setQuery: () => {}, setActiveOnly: () => {}, dispose: () => {} };
  }
  const doc = container.ownerDocument;
  if (!doc || typeof doc.createElement !== 'function') {
    return { refresh: () => {}, setQuery: () => {}, setActiveOnly: () => {}, dispose: () => {} };
  }

  let query = typeof opts.initialQuery === 'string' ? opts.initialQuery : '';
  let activeOnly = false;
  let disposed = false;

  const root = doc.createElement('div');
  root.className = 'st-viz-popover';
  root.setAttribute('role', 'dialog');
  root.setAttribute('aria-label', opts.title || 'Visualization Modes');

  const header = doc.createElement('div');
  header.className = 'st-viz-popover-header';
  const titleEl = doc.createElement('span');
  titleEl.className = 'st-viz-popover-title';
  const activeOnlyBtn = doc.createElement('button');
  activeOnlyBtn.type = 'button';
  activeOnlyBtn.className = 'st-modal-btn st-viz-active-only-btn';
  activeOnlyBtn.setAttribute('role', 'switch');
  activeOnlyBtn.setAttribute('aria-checked', 'false');
  activeOnlyBtn.textContent = 'Active Only';
  const resetBtn = doc.createElement('button');
  resetBtn.type = 'button';
  resetBtn.className = 'st-modal-btn st-viz-reset-btn';
  resetBtn.textContent = 'Reset';
  resetBtn.setAttribute('aria-label', 'Reset all visualization modes');
  header.appendChild(titleEl);
  header.appendChild(activeOnlyBtn);
  header.appendChild(resetBtn);

  const searchInput = doc.createElement('input');
  searchInput.type = 'search';
  searchInput.className = 'st-exp-filter st-viz-search';
  searchInput.placeholder = 'Filter visualization modes...';
  searchInput.setAttribute('aria-label', 'Filter visualization modes');
  searchInput.value = query;

  let opacityInput: HTMLInputElement | null = null;
  let opacityValEl: HTMLElement | null = null;
  let opacityRow: HTMLElement | null = null;
  if (opts.showOpacitySlider !== false) {
    opacityRow = doc.createElement('div');
    opacityRow.className = 'st-viz-opacity-row';
    const opacityLabel = doc.createElement('span');
    opacityLabel.className = 'st-viz-opacity-label';
    opacityLabel.textContent = 'Opacity';
    opacityInput = doc.createElement('input');
    opacityInput.type = 'range';
    opacityInput.className = 'st-viz-opacity-slider';
    opacityInput.min = '5';
    opacityInput.max = '100';
    opacityInput.step = '5';
    opacityInput.setAttribute('aria-label', 'Overlay opacity');
    opacityInput.setAttribute('aria-valuemin', '5');
    opacityInput.setAttribute('aria-valuemax', '100');
    opacityValEl = doc.createElement('span');
    opacityValEl.className = 'st-viz-opacity-value';
    opacityRow.appendChild(opacityLabel);
    opacityRow.appendChild(opacityInput);
    opacityRow.appendChild(opacityValEl);
  }

  const listEl = doc.createElement('div');
  listEl.className = 'st-viz-popover-list';
  listEl.setAttribute('role', 'menu');

  root.appendChild(header);
  root.appendChild(searchInput);
  if (opacityRow) root.appendChild(opacityRow);
  root.appendChild(listEl);
  container.textContent = '';
  container.appendChild(root);

  const renderList = () => {
    if (disposed) return;
    const prevActive = doc.activeElement as HTMLElement | null;
    const prevFocusMode = prevActive?.dataset?.vizMode || '';
    const prevFocusCat = prevActive?.dataset?.vizCatToggle || '';

    const activeModes = manager.getActiveModes();
    const cats = manager.getCategories();
    const anyDisabledCat = cats.some((c) => !c.enabled);
    const opacityPct = Math.round(manager.getOverlayOpacity() * 100);
    root.dataset.vizActiveCount = String(activeModes.length);
    root.dataset.vizOverlayOpacity = String(opacityPct);
    titleEl.textContent = `${opts.title || 'Visualization Modes'} (${activeModes.length})`;
    activeOnlyBtn.setAttribute('aria-checked', activeOnly ? 'true' : 'false');
    resetBtn.disabled = activeModes.length === 0 && !anyDisabledCat && opacityPct === 100;
    if (opacityInput) {
      opacityInput.value = String(opacityPct);
      opacityInput.setAttribute('aria-valuenow', String(opacityPct));
      opacityInput.setAttribute('aria-valuetext', `${opacityPct}%`);
    }
    if (opacityValEl) opacityValEl.textContent = `${opacityPct}%`;

    const q = query.trim();
    const matchedIdSet = q ? new Set(manager.findModes(q).map((m) => m.id)) : null;
    listEl.textContent = '';
    let renderedCount = 0;
    let focusTarget: HTMLElement | null = null;

    for (const cat of cats) {
      const matchedModes = cat.modes.filter((m) => {
        if (matchedIdSet && !matchedIdSet.has(m.id)) return false;
        if (activeOnly && !(cat.enabled && m.enabled)) return false;
        return true;
      });
      if (matchedModes.length === 0) continue;

      const section = doc.createElement('div');
      section.className = 'st-viz-cat';
      section.setAttribute('role', 'group');
      section.setAttribute('aria-label', cat.title);
      section.dataset.vizCategory = cat.id;

      const catHeader = doc.createElement('div');
      catHeader.className = 'st-viz-cat-header';

      const catBtn = doc.createElement('button');
      catBtn.type = 'button';
      catBtn.className = 'st-viz-cat-toggle';
      catBtn.setAttribute('role', 'switch');
      catBtn.setAttribute('aria-checked', cat.enabled ? 'true' : 'false');
      catBtn.dataset.vizCatToggle = cat.id;
      const catActiveCount = cat.modes.filter((m) => cat.enabled && m.enabled).length;
      catBtn.textContent =
        catActiveCount > 0 ? `${cat.title} (${catActiveCount})` : cat.title;
      if (prevFocusCat && prevFocusCat === cat.id) focusTarget = catBtn;
      catHeader.appendChild(catBtn);
      section.appendChild(catHeader);

      const groupSize = matchedModes.length;
      for (let modeIdx = 0; modeIdx < groupSize; modeIdx += 1) {
        const mode = matchedModes[modeIdx];
        const active = cat.enabled && mode.enabled;
        const row = doc.createElement('button');
        row.type = 'button';
        row.className = active ? 'st-viz-mode-row is-active' : 'st-viz-mode-row';
        row.setAttribute('role', 'menuitemcheckbox');
        row.setAttribute('aria-checked', active ? 'true' : 'false');
        row.setAttribute('aria-posinset', String(modeIdx + 1));
        row.setAttribute('aria-setsize', String(groupSize));
        row.dataset.vizMode = mode.id;
        if (mode.tooltip) row.title = mode.tooltip;
        if (!cat.enabled) row.setAttribute('aria-disabled', 'true');
        if (prevFocusMode && prevFocusMode === mode.id) focusTarget = row;

        const labelSpan = doc.createElement('span');
        labelSpan.className = 'st-viz-mode-label';
        labelSpan.textContent = mode.title;
        row.appendChild(labelSpan);

        if (mode.shortcut) {
          row.setAttribute('aria-keyshortcuts', mode.shortcut);
          const kbd = doc.createElement('kbd');
          kbd.className = 'st-viz-mode-shortcut';
          kbd.textContent = mode.shortcut;
          row.appendChild(kbd);
        }

        section.appendChild(row);
        if (active && opts.showLegends !== false) {
          const legend = manager.getOverlayLegend(mode.id);
          if (legend.length > 0) {
            const legendBar = doc.createElement('div');
            legendBar.className = 'st-viz-legend';
            for (const entry of legend) {
              const chip = doc.createElement('span');
              chip.className = 'st-viz-legend-item';
              const swatch = doc.createElement('span');
              swatch.className = 'st-viz-legend-swatch';
              const r = Math.round(clamp01(entry.color[0]) * 255);
              const g = Math.round(clamp01(entry.color[1]) * 255);
              const b = Math.round(clamp01(entry.color[2]) * 255);
              if (swatch.style) swatch.style.backgroundColor = `rgb(${r}, ${g}, ${b})`;
              const text = doc.createElement('span');
              text.textContent = entry.label;
              chip.appendChild(swatch);
              chip.appendChild(text);
              legendBar.appendChild(chip);
            }
            section.appendChild(legendBar);
          }
        }
        renderedCount += 1;
      }

      listEl.appendChild(section);
    }

    if (renderedCount === 0) {
      const empty = doc.createElement('div');
      empty.className = 'st-viz-empty';
      empty.textContent = 'No matching visualization modes.';
      listEl.appendChild(empty);
    }

    if (focusTarget && typeof focusTarget.focus === 'function') {
      focusTarget.focus();
    }
  };

  const onActiveOnlyClick = () => {
    activeOnly = !activeOnly;
    renderList();
  };

  const onResetClick = () => {
    manager.reset();
    opts.onReset?.();
  };

  const onSearchInput = () => {
    query = searchInput.value;
    renderList();
  };

  const onOpacityInput = () => {
    if (!opacityInput) return;
    const pct = Number(opacityInput.value);
    if (Number.isFinite(pct)) {
      manager.setOverlayOpacity(pct / 100);
    }
  };

  const onListClick = (ev: Event) => {
    const target = resolveClickElement(ev.target);
    if (!target || typeof target.closest !== 'function') return;
    const modeBtn = target.closest('[data-viz-mode]') as HTMLElement | null;
    if (modeBtn && modeBtn.dataset.vizMode) {
      const modeId = modeBtn.dataset.vizMode;
      const before = manager.getMode(modeId);
      if (before && !manager.isCategoryEnabled(before.categoryId)) {
        manager.setCategoryEnabled(before.categoryId, true);
        if (!before.enabled) manager.setMode(modeId, true);
      } else {
        manager.toggleMode(modeId);
      }
      const next = manager.isModeActive(modeId);
      const updated = manager.getMode(modeId);
      if (updated) opts.onToggleMode?.(updated, next);
      return;
    }
    const catBtn = target.closest('[data-viz-cat-toggle]') as HTMLElement | null;
    if (catBtn && catBtn.dataset.vizCatToggle) {
      const catId = catBtn.dataset.vizCatToggle as VisualizationCategoryId;
      const next = manager.toggleCategory(catId);
      const updated = manager.getCategories().find((c) => c.id === catId);
      if (updated) opts.onToggleCategory?.(updated, next);
    }
  };

  const onRootKeyDown = (ev: KeyboardEvent) => {
    if (ev.isComposing || ev.keyCode === 229) return;
    if (
      ((ev.ctrlKey || ev.metaKey) && typeof ev.key === 'string' && ev.key.toLowerCase() === 'f') ||
      (ev.key === '/' && !isEditableEventTarget(ev.target))
    ) {
      ev.preventDefault();
      searchInput.focus?.();
      return;
    }
    if (ev.key === 'Escape') {
      if (ev.target === searchInput && searchInput.value) {
        ev.preventDefault();
        query = '';
        searchInput.value = '';
        renderList();
        return;
      }
      ev.preventDefault();
      opts.onClose?.();
      return;
    }
    if (
      ev.key === 'ArrowDown' ||
      ev.key === 'ArrowUp' ||
      ev.key === 'PageDown' ||
      ev.key === 'PageUp' ||
      ev.key === 'Home' ||
      ev.key === 'End'
    ) {
      const items = Array.from(
        listEl.querySelectorAll<HTMLElement>('[role="menuitemcheckbox"], [role="switch"]'),
      );
      if (items.length === 0) return;
      const idx = items.indexOf(doc.activeElement as HTMLElement);
      let nextIdx = 0;
      if (ev.key === 'ArrowDown') nextIdx = idx < 0 ? 0 : (idx + 1) % items.length;
      else if (ev.key === 'ArrowUp') nextIdx = idx <= 0 ? items.length - 1 : idx - 1;
      else if (ev.key === 'PageDown') nextIdx = idx < 0 ? 0 : Math.min(items.length - 1, idx + 5);
      else if (ev.key === 'PageUp') nextIdx = idx < 0 ? 0 : Math.max(0, idx - 5);
      else if (ev.key === 'Home') nextIdx = 0;
      else if (ev.key === 'End') nextIdx = items.length - 1;
      ev.preventDefault();
      items[nextIdx]?.focus?.();
    }
  };

  activeOnlyBtn.addEventListener('click', onActiveOnlyClick);
  resetBtn.addEventListener('click', onResetClick);
  searchInput.addEventListener('input', onSearchInput);
  opacityInput?.addEventListener('input', onOpacityInput);
  listEl.addEventListener('click', onListClick);
  root.addEventListener('keydown', onRootKeyDown);
  const unsubscribe = manager.subscribe(() => renderList());

  renderList();

  return {
    refresh: () => renderList(),
    setQuery: (nextQuery: string) => {
      if (disposed) return;
      query = typeof nextQuery === 'string' ? nextQuery : '';
      searchInput.value = query;
      renderList();
    },
    setActiveOnly: (nextActiveOnly: boolean) => {
      if (disposed) return;
      activeOnly = Boolean(nextActiveOnly);
      renderList();
    },
    dispose: () => {
      if (disposed) return;
      disposed = true;
      unsubscribe();
      activeOnlyBtn.removeEventListener('click', onActiveOnlyClick);
      resetBtn.removeEventListener('click', onResetClick);
      searchInput.removeEventListener('input', onSearchInput);
      opacityInput?.removeEventListener('input', onOpacityInput);
      listEl.removeEventListener('click', onListClick);
      root.removeEventListener('keydown', onRootKeyDown);
    },
  };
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
  private readonly tagColors = new Map<string, Vec3Tuple>();
  private readonly listeners = new Set<TagChangeListener>();

  addTag(instanceId: string, tag: string): boolean {
    const id = typeof instanceId === 'string' ? instanceId.trim() : '';
    const cleanTag = typeof tag === 'string' ? tag.trim() : '';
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
    const id = typeof instanceId === 'string' ? instanceId.trim() : '';
    const cleanTag = typeof tag === 'string' ? tag.trim() : '';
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
    const id = typeof instanceId === 'string' ? instanceId.trim() : '';
    const cleanTag = typeof tag === 'string' ? tag.trim() : '';
    if (!id || !cleanTag) return false;
    return this.instanceToTags.get(id)?.has(cleanTag) ?? false;
  }

  toggleTag(instanceId: string, tag: string): boolean {
    if (this.hasTag(instanceId, tag)) {
      this.removeTag(instanceId, tag);
      return false;
    }
    return this.addTag(instanceId, tag);
  }

  addTagToInstances(instanceIds: readonly string[], tag: string): number {
    const cleanTag = typeof tag === 'string' ? tag.trim() : '';
    if (!cleanTag || !Array.isArray(instanceIds) || instanceIds.length === 0) return 0;
    const addedIds: string[] = [];
    for (const rawId of instanceIds) {
      const id = typeof rawId === 'string' ? rawId.trim() : '';
      if (!id) continue;
      let tags = this.instanceToTags.get(id);
      if (!tags) {
        tags = new Set<string>();
        this.instanceToTags.set(id, tags);
      }
      if (tags.has(cleanTag)) continue;
      tags.add(cleanTag);
      let instances = this.tagToInstances.get(cleanTag);
      if (!instances) {
        instances = new Set<string>();
        this.tagToInstances.set(cleanTag, instances);
      }
      instances.add(id);
      addedIds.push(id);
    }
    if (addedIds.length > 0) {
      this.emit({ type: 'add', tag: cleanTag, instanceIds: addedIds });
    }
    return addedIds.length;
  }

  removeTagFromInstances(instanceIds: readonly string[], tag: string): number {
    const cleanTag = typeof tag === 'string' ? tag.trim() : '';
    if (!cleanTag || !Array.isArray(instanceIds) || instanceIds.length === 0) return 0;
    const removedIds: string[] = [];
    const instances = this.tagToInstances.get(cleanTag);
    for (const rawId of instanceIds) {
      const id = typeof rawId === 'string' ? rawId.trim() : '';
      if (!id) continue;
      const tags = this.instanceToTags.get(id);
      if (!tags || !tags.has(cleanTag)) continue;
      tags.delete(cleanTag);
      if (tags.size === 0) this.instanceToTags.delete(id);
      if (instances) instances.delete(id);
      removedIds.push(id);
    }
    if (instances && instances.size === 0) {
      this.tagToInstances.delete(cleanTag);
    }
    if (removedIds.length > 0) {
      this.emit({ type: 'remove', tag: cleanTag, instanceIds: removedIds });
    }
    return removedIds.length;
  }

  getTagsForInstances(instanceIds: readonly string[]): {
    all: string[];
    some: string[];
    counts: Record<string, number>;
  } {
    const uniqueIds = new Set<string>();
    if (Array.isArray(instanceIds)) {
      for (const rawId of instanceIds) {
        const id = typeof rawId === 'string' ? rawId.trim() : '';
        if (id) uniqueIds.add(id);
      }
    }
    if (uniqueIds.size === 0) return { all: [], some: [], counts: {} };
    const counts: Record<string, number> = {};
    for (const id of uniqueIds) {
      const tags = this.instanceToTags.get(id);
      if (!tags) continue;
      for (const tag of tags) {
        counts[tag] = (counts[tag] ?? 0) + 1;
      }
    }
    const all: string[] = [];
    const some: string[] = [];
    const sortedTags = Object.keys(counts).sort();
    for (const tag of sortedTags) {
      if (counts[tag] === uniqueIds.size) all.push(tag);
      else some.push(tag);
    }
    return { all, some, counts };
  }

  getTags(instanceId: string): string[] {
    const id = typeof instanceId === 'string' ? instanceId.trim() : '';
    const tags = this.instanceToTags.get(id);
    if (!tags) return [];
    return Array.from(tags).sort();
  }

  getTagged(tag: string): string[] {
    const cleanTag = typeof tag === 'string' ? tag.trim() : '';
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
    const from = typeof oldTag === 'string' ? oldTag.trim() : '';
    const to = typeof newTag === 'string' ? newTag.trim() : '';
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
    if (this.tagColors.has(from)) {
      const col = this.tagColors.get(from)!;
      this.tagColors.delete(from);
      if (!this.tagColors.has(to)) this.tagColors.set(to, col);
    }

    this.emit({ type: 'rename', tag: from, newTag: to, instanceIds: movedIds });
    return movedIds.length;
  }

  deleteTag(tag: string): number {
    const cleanTag = typeof tag === 'string' ? tag.trim() : '';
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
    this.tagColors.delete(cleanTag);

    this.emit({ type: 'delete', tag: cleanTag, instanceIds: affectedIds });
    return affectedIds.length;
  }

  clearInstance(instanceId: string): number {
    const id = typeof instanceId === 'string' ? instanceId.trim() : '';
    const tags = this.instanceToTags.get(id);
    if (!tags || tags.size === 0) return 0;
    const removed = Array.from(tags);
    for (const tag of removed) {
      this.removeTag(id, tag);
    }
    return removed.length;
  }

  clear(): number {
    const allTags = this.getAllTags();
    if (allTags.length === 0 && this.tagColors.size === 0) return 0;
    for (const tag of allTags) {
      this.deleteTag(tag);
    }
    this.tagColors.clear();
    return allTags.length;
  }

  getTagColor(tag: string): Vec3Tuple {
    const clean = typeof tag === 'string' ? tag.trim() : '';
    const custom = this.tagColors.get(clean);
    if (custom) return [custom[0], custom[1], custom[2]];
    const hue = (hashString(clean || 'tag') % 360) / 360;
    return hslToRgb(hue, 0.68, 0.54);
  }

  setTagColor(tag: string, color: Vec3Tuple): boolean {
    const clean = typeof tag === 'string' ? tag.trim() : '';
    if (!clean || !Array.isArray(color) || color.length < 3) return false;
    this.tagColors.set(clean, [clamp01(color[0]), clamp01(color[1]), clamp01(color[2])]);
    return true;
  }

  serialize(): { tags: Record<string, string[]>; colors: Record<string, Vec3Tuple> } {
    const tags: Record<string, string[]> = {};
    for (const tag of this.getAllTags()) {
      tags[tag] = this.getTagged(tag);
    }
    const colors: Record<string, Vec3Tuple> = {};
    for (const [tag, col] of this.tagColors.entries()) {
      colors[tag] = [col[0], col[1], col[2]];
    }
    return { tags, colors };
  }

  hydrate(raw: unknown): boolean {
    if (!raw || typeof raw !== 'object') return false;
    const obj = raw as Record<string, unknown>;
    const rawTags = obj.tags && typeof obj.tags === 'object' ? (obj.tags as Record<string, unknown>) : null;
    if (!rawTags) return false;
    this.instanceToTags.clear();
    this.tagToInstances.clear();
    this.tagColors.clear();
    for (const [rawTag, ids] of Object.entries(rawTags)) {
      const cleanTag = rawTag.trim();
      if (!cleanTag || !Array.isArray(ids)) continue;
      for (const rawId of ids) {
        if (typeof rawId !== 'string') continue;
        const id = rawId.trim();
        if (!id) continue;
        let instTags = this.instanceToTags.get(id);
        if (!instTags) {
          instTags = new Set<string>();
          this.instanceToTags.set(id, instTags);
        }
        instTags.add(cleanTag);
        let tagInsts = this.tagToInstances.get(cleanTag);
        if (!tagInsts) {
          tagInsts = new Set<string>();
          this.tagToInstances.set(cleanTag, tagInsts);
        }
        tagInsts.add(id);
      }
    }
    if (obj.colors && typeof obj.colors === 'object') {
      for (const [tag, col] of Object.entries(obj.colors as Record<string, unknown>)) {
        if (Array.isArray(col) && col.length >= 3) {
          this.setTagColor(tag, [Number(col[0]), Number(col[1]), Number(col[2])]);
        }
      }
    }
    return true;
  }

  subscribe(listener: TagChangeListener): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  subscribeTag(tag: string, listener: TagChangeListener): () => void {
    const cleanTag = typeof tag === 'string' ? tag.trim() : '';
    if (!cleanTag) return () => {};
    return this.subscribe((event) => {
      if (event.tag === cleanTag || event.newTag === cleanTag) {
        listener(event);
      }
    });
  }

  private emit(event: {
    type: 'add' | 'remove' | 'rename' | 'delete';
    tag: string;
    newTag?: string;
    instanceIds: string[];
  }): void {
    for (const listener of Array.from(this.listeners)) {
      try {
        listener(event);
      } catch {
        // Isolate subscriber errors
      }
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
  adorneeOffset?: Vec3Tuple;
  title: string;
  body: string;
  author: string;
  instanceId?: string;
  channelId: string;
  taggedUsers?: string;
  authorColor3: Vec3Tuple;
  replies: AnnotationReply[];
  resolved: boolean;
  createdAt: number;
  updatedAt: number;
}

export interface CreateAnnotationInput {
  position: Vec3Tuple;
  adorneeOffset?: Vec3Tuple;
  title: string;
  body: string;
  author: string;
  instanceId?: string;
  channelId?: string;
  taggedUsers?: string;
}

export interface ListAnnotationsOptions {
  includeResolved?: boolean;
  resolvedOnly?: boolean;
  instanceId?: string;
  channelId?: string;
  query?: string;
}

export type AnnotationChangeListener = (annotations: PlaceAnnotation[]) => void;

function finiteVec3(input: unknown, fallback: Vec3Tuple = [0, 0, 0]): Vec3Tuple {
  return readVec3(input, fallback);
}

function cloneAnnotation(a: PlaceAnnotation): PlaceAnnotation {
  return {
    ...a,
    position: [a.position[0], a.position[1], a.position[2]],
    ...(a.adorneeOffset
      ? { adorneeOffset: [a.adorneeOffset[0], a.adorneeOffset[1], a.adorneeOffset[2]] as Vec3Tuple }
      : {}),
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
    const author = (typeof input.author === 'string' ? input.author.trim() : '') || 'Unknown';
    const hue = (hashString(author) % 360) / 360;
    const authorColor3 = hslToRgb(hue, 0.72, 0.56);
    const annotation: PlaceAnnotation = {
      id,
      position: finiteVec3(input.position, [0, 0, 0]),
      ...(input.adorneeOffset ? { adorneeOffset: finiteVec3(input.adorneeOffset, [0, 0, 0]) } : {}),
      title: typeof input.title === 'string' ? input.title.trim() : '',
      body: typeof input.body === 'string' ? input.body : '',
      author,
      instanceId: input.instanceId,
      channelId: input.channelId ?? 'default',
      ...(typeof input.taggedUsers === 'string' ? { taggedUsers: input.taggedUsers } : {}),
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
      author: (typeof author === 'string' ? author.trim() : '') || 'Unknown',
      body: typeof body === 'string' ? body : '',
      createdAt: now,
    };
    item.replies.push(reply);
    item.updatedAt = now;
    this.emit();
    return { ...reply };
  }

  deleteReply(annotationId: string, replyId: string): boolean {
    const item = this.items.get(annotationId);
    if (!item) return false;
    const idx = item.replies.findIndex((r) => r.id === replyId);
    if (idx < 0) return false;
    item.replies.splice(idx, 1);
    item.updatedAt = Date.now();
    this.emit();
    return true;
  }

  resolve(id: string, resolved: boolean): PlaceAnnotation | null {
    const item = this.items.get(id);
    if (!item) return null;
    const next = Boolean(resolved);
    if (item.resolved === next) return cloneAnnotation(item);
    item.resolved = next;
    item.updatedAt = Date.now();
    this.emit();
    return cloneAnnotation(item);
  }

  edit(
    id: string,
    patch: {
      title?: string;
      body?: string;
      channelId?: string;
      taggedUsers?: string;
      adorneeOffset?: Vec3Tuple;
    },
  ): PlaceAnnotation | null {
    const item = this.items.get(id);
    if (!item) return null;
    if (typeof patch.title === 'string') item.title = patch.title.trim();
    if (typeof patch.body === 'string') item.body = patch.body;
    if (typeof patch.channelId === 'string' && patch.channelId.trim()) {
      item.channelId = patch.channelId.trim();
    }
    if (typeof patch.taggedUsers === 'string') item.taggedUsers = patch.taggedUsers;
    if (patch.adorneeOffset !== undefined) {
      item.adorneeOffset = finiteVec3(patch.adorneeOffset, [0, 0, 0]);
    }
    item.updatedAt = Date.now();
    this.emit();
    return cloneAnnotation(item);
  }

  setPosition(id: string, position: Vec3Tuple): PlaceAnnotation | null {
    const item = this.items.get(id);
    if (!item) return null;
    item.position = finiteVec3(position, item.position);
    item.updatedAt = Date.now();
    this.emit();
    return cloneAnnotation(item);
  }

  getAbsolutePosition(id: string, adorneePosition?: Vec3Tuple): Vec3Tuple | null {
    const item = this.items.get(id);
    if (!item) return null;
    if (adorneePosition && item.adorneeOffset) {
      const base = finiteVec3(adorneePosition, [0, 0, 0]);
      return [
        base[0] + item.adorneeOffset[0],
        base[1] + item.adorneeOffset[1],
        base[2] + item.adorneeOffset[2],
      ];
    }
    return [item.position[0], item.position[1], item.position[2]];
  }

  setAdorneeOffsetFromAbsolutePosition(
    id: string,
    absolutePosition: Vec3Tuple,
    adorneePosition: Vec3Tuple = [0, 0, 0],
  ): PlaceAnnotation | null {
    const item = this.items.get(id);
    if (!item) return null;
    const abs = finiteVec3(absolutePosition, item.position);
    const base = finiteVec3(adorneePosition, [0, 0, 0]);
    item.position = abs;
    item.adorneeOffset = [abs[0] - base[0], abs[1] - base[1], abs[2] - base[2]];
    item.updatedAt = Date.now();
    this.emit();
    return cloneAnnotation(item);
  }

  delete(id: string): boolean {
    const deleted = this.items.delete(id);
    if (deleted) this.emit();
    return deleted;
  }

  deleteByInstance(instanceId: string): number {
    const clean = typeof instanceId === 'string' ? instanceId.trim() : '';
    if (!clean) return 0;
    let removed = 0;
    for (const [id, item] of this.items.entries()) {
      if (item.instanceId === clean) {
        this.items.delete(id);
        removed += 1;
      }
    }
    if (removed > 0) this.emit();
    return removed;
  }

  clearResolved(): number {
    let removed = 0;
    for (const [id, item] of this.items.entries()) {
      if (item.resolved) {
        this.items.delete(id);
        removed += 1;
      }
    }
    if (removed > 0) this.emit();
    return removed;
  }

  clear(): number {
    const count = this.items.size;
    if (count === 0) return 0;
    this.items.clear();
    this.emit();
    return count;
  }

  get(id: string): PlaceAnnotation | null {
    const item = this.items.get(id);
    return item ? cloneAnnotation(item) : null;
  }

  getCounts(): { total: number; open: number; resolved: number } {
    let resolved = 0;
    for (const item of this.items.values()) {
      if (item.resolved) resolved += 1;
    }
    const total = this.items.size;
    return { total, open: total - resolved, resolved };
  }

  list(options: ListAnnotationsOptions = {}): PlaceAnnotation[] {
    const includeResolved = options.includeResolved ?? false;
    const resolvedOnly = options.resolvedOnly ?? false;
    const instanceFilter = options.instanceId;
    const channelFilter = options.channelId;
    const q = typeof options.query === 'string' ? options.query.trim().toLowerCase() : '';
    const out: PlaceAnnotation[] = [];
    for (const item of this.items.values()) {
      if (resolvedOnly && !item.resolved) continue;
      if (!resolvedOnly && !includeResolved && item.resolved) continue;
      if (instanceFilter !== undefined && item.instanceId !== instanceFilter) continue;
      if (channelFilter !== undefined && item.channelId !== channelFilter) continue;
      if (
        q &&
        !item.title.toLowerCase().includes(q) &&
        !item.body.toLowerCase().includes(q) &&
        !item.author.toLowerCase().includes(q) &&
        !item.channelId.toLowerCase().includes(q)
      ) {
        continue;
      }
      out.push(cloneAnnotation(item));
    }
    return out;
  }

  serialize(): PlaceAnnotation[] {
    return this.list({ includeResolved: true });
  }

  hydrate(raw: unknown): boolean {
    if (!Array.isArray(raw)) return false;
    this.items.clear();
    let maxId = 0;
    let maxReplyId = 0;
    for (const entry of raw) {
      if (!entry || typeof entry !== 'object') continue;
      const e = entry as Record<string, unknown>;
      const id = typeof e.id === 'string' && e.id.trim() ? e.id.trim() : `ann-${++maxId}`;
      const idMatch = /^ann-(\d+)$/.exec(id);
      if (idMatch) maxId = Math.max(maxId, Number(idMatch[1]));
      const author = (typeof e.author === 'string' ? e.author.trim() : '') || 'Unknown';
      const hue = (hashString(author) % 360) / 360;
      const replies: AnnotationReply[] = [];
      if (Array.isArray(e.replies)) {
        for (const r of e.replies) {
          if (!r || typeof r !== 'object') continue;
          const ro = r as Record<string, unknown>;
          const rid = typeof ro.id === 'string' && ro.id.trim() ? ro.id.trim() : `rep-${++maxReplyId}`;
          const rMatch = /^rep-(\d+)$/.exec(rid);
          if (rMatch) maxReplyId = Math.max(maxReplyId, Number(rMatch[1]));
          replies.push({
            id: rid,
            author: (typeof ro.author === 'string' ? ro.author.trim() : '') || 'Unknown',
            body: typeof ro.body === 'string' ? ro.body : '',
            createdAt: readNumber(ro.createdAt, Date.now()),
          });
        }
      }
      const ann: PlaceAnnotation = {
        id,
        position: finiteVec3(e.position, [0, 0, 0]),
        ...(e.adorneeOffset ? { adorneeOffset: finiteVec3(e.adorneeOffset, [0, 0, 0]) } : {}),
        title: typeof e.title === 'string' ? e.title.trim() : '',
        body: typeof e.body === 'string' ? e.body : '',
        author,
        ...(typeof e.instanceId === 'string' ? { instanceId: e.instanceId } : {}),
        channelId: typeof e.channelId === 'string' && e.channelId ? e.channelId : 'default',
        ...(typeof e.taggedUsers === 'string' ? { taggedUsers: e.taggedUsers } : {}),
        authorColor3: finiteVec3(e.authorColor3, hslToRgb(hue, 0.72, 0.56)),
        replies,
        resolved: Boolean(e.resolved),
        createdAt: readNumber(e.createdAt, Date.now()),
        updatedAt: readNumber(e.updatedAt, Date.now()),
      };
      this.items.set(id, ann);
    }
    this.nextId = Math.max(this.nextId, maxId + 1);
    this.nextReplyId = Math.max(this.nextReplyId, maxReplyId + 1);
    this.emit();
    return true;
  }

  subscribe(listener: AnnotationChangeListener): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  private emit(): void {
    const snapshot = this.list({ includeResolved: true });
    for (const listener of Array.from(this.listeners)) {
      try {
        listener(snapshot);
      } catch {
        // Isolate subscriber errors
      }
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
  const preciseConvexIds: string[] = [];

  for (let i = 0; i < safeParts.length; i += 1) {
    const part = safeParts[i];
    if (!part || typeof part !== 'object') continue;
    const partId = part.id !== undefined ? String(part.id) : `part-${i}`;
    const anchored = readBool(readProp(part, 'anchored'), false);
    if (anchored) anchoredCount += 1;
    else unanchoredCount += 1;

    const fidelity = readString(readProp(part, 'collisionFidelity'), '');
    if (fidelity === 'PreciseConvexDecomposition') {
      preciseConvexIds.push(partId);
    }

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

  let validInstances = 0;
  for (const inst of safeInstances) {
    if (!inst || typeof inst !== 'object') continue;
    validInstances += 1;
    const tex = readString(readProp(inst, 'textureId'), '').trim();
    if (tex) textures.add(tex);
    const mesh = readString(readProp(inst, 'meshId'), '').trim();
    if (mesh) textures.add(mesh);
  }

  const totalParts = anchoredCount + unanchoredCount;
  const totalInstances = validInstances > 0 ? validInstances : totalParts;
  const drawCallBuckets = Array.from(bucketMap.values()).sort(
    (a, b) => b.partCount - a.partCount || a.key.localeCompare(b.key),
  );

  const memoryEstimateBytes =
    totalInstances * BYTES_PER_INSTANCE +
    totalParts * BYTES_PER_PART +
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

  if (preciseConvexIds.length > 8) {
    warnings.push({
      code: 'precise-convex-meshes',
      severity: 'warning',
      message: `${preciseConvexIds.length} part(s) use PreciseConvexDecomposition collision fidelity.`,
      instanceIds: preciseConvexIds,
    });
  }

  return {
    totalInstances,
    totalParts,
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
