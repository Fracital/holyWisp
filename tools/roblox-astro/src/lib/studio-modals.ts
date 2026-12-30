// Roblox Studio 0.578 modal dialogs, popovers, and context menus.
// Pure DOM rendering driven strictly by studio_decomp.wasm UI state.

import {
  TOOLBOX_CATEGORY_TREE,
  TOOLBOX_TIMINGS,
  type ToolboxCategoryDef,
  type ToolboxCategoryId,
} from './studio-toolbox-catalog';
import {
  STUDIO_GENRES,
  renderGameSettingsDialog,
  renderPublishPlaceAsDialog,
  type AvatarAnimationMode,
  type AvatarCollisionMode,
  type AvatarTypeMode,
  type GameSettingsCategoryId,
  type GameSettingsState,
  type PlayableDeviceId,
  type PlayabilityMode,
  type PublishPlaceAsState,
  type StudioDialogHandle,
  type WorldPresetId,
} from './studio-plugin-game-settings';

export {
  TOOLBOX_CATEGORY_TREE,
  TOOLBOX_DRAG_MIME,
  TOOLBOX_INSTANCE_DRAG_MIME,
  TOOLBOX_TIMINGS,
  ToolboxCatalogRegistry,
  VERIFIED_TOOLBOX_MODELS,
  createToolboxCardElement,
  createToolboxDragController,
  createToolboxTooltipController,
  createViewportInstanceDragController,
  filterAndSortToolboxCatalog,
  formatToolboxCost,
  isAvatarAccessoryRow,
  makeCatalogId,
  normalizeCatalogEntry,
  openToolboxCategoryMenu,
  parseCatalogId,
  serializeToolboxDragPayload,
} from './studio-toolbox-catalog';
export type {
  CatalogItemId,
  ToolboxCatalogEntry,
  ToolboxCategoryDef,
  ToolboxCategoryId,
  ToolboxCategoryMenuHandle,
  ToolboxCategoryMenuOptions,
  ToolboxDragController,
  ToolboxDragControllerOptions,
  ToolboxDragPayload,
  ToolboxSortMode,
  ToolboxSubcategoryDef,
  ToolboxTooltipController,
  ToolboxTooltipOptions,
  ViewportInstanceDragOptions,
} from './studio-toolbox-catalog';

export type StudioUiEventFn = (kind: number, id?: number, arg?: string) => void;

export interface StudioAnchorRect {
  left: number;
  top: number;
  right: number;
  bottom: number;
  width?: number;
  height?: number;
}

export interface StudioModalOpts {
  wasmBytes?: number;
  wasmExports?: number;
  onOpenFile?: () => void;
  onSaveFile?: () => void;
  anchorRect?: StudioAnchorRect | DOMRect | null;
  cursorX?: number;
  cursorY?: number;
}

export interface StudioContextMenuOpts {
  onCopy?: () => void;
  onCut?: () => void;
  onPaste?: () => void;
  onRename?: (id: number) => void;
  onFocusCamera?: () => void;
  onSelectAll?: () => void;
  onOpenScript?: (node: { id: number; name: string; className: string }) => void;
}

export interface StudioContextMenuState {
  open?: boolean;
  target?: string;
  x?: number;
  y?: number;
  targetId?: number;
}

export interface StudioGameItem {
  placeId: number;
  name: string;
  desc?: string;
  creator?: string;
}

export async function fetchPublishableUniverses(opts?: {
  query?: string;
  signal?: AbortSignal;
  fetchFn?: typeof fetch;
}): Promise<StudioGameItem[]> {
  const f = opts?.fetchFn ?? (typeof fetch === 'function' ? fetch : null);
  if (!f) return [];
  const q = (opts?.query || '').trim();
  const url = q
    ? `/universes/v1/search?q=${encodeURIComponent(q)}`
    : '/universes/v1/search';
  try {
    const res = await f(url, {
      method: 'GET',
      credentials: 'include',
      headers: { Accept: 'application/json' },
      signal: opts?.signal,
    });
    if (!res.ok) return [];
    const payload = (await res.json()) as { data?: Array<Record<string, unknown>> };
    const rows = Array.isArray(payload?.data) ? payload.data : [];
    const out: StudioGameItem[] = [];
    for (const row of rows) {
      const placeId = Number(row.rootPlaceId ?? row.id ?? 0);
      const name = typeof row.name === 'string' && row.name.trim() ? row.name.trim() : '';
      if (!Number.isFinite(placeId) || placeId <= 0 || !name) continue;
      out.push({
        placeId,
        name,
        desc: typeof row.description === 'string' ? row.description : undefined,
        creator: typeof row.creatorName === 'string' ? row.creatorName : undefined,
      });
    }
    return out;
  } catch {
    return [];
  }
}

export async function uploadPlaceToRoblox(params: {
  assetId?: number;
  name: string;
  description?: string;
  body?: string | Blob;
  fetchFn?: typeof fetch;
}): Promise<{ ok: boolean; assetId: number }> {
  const f = params.fetchFn ?? (typeof fetch === 'function' ? fetch : null);
  const targetId = Number.isFinite(params.assetId) && (params.assetId || 0) > 0 ? Math.floor(params.assetId!) : 0;
  if (!f) return { ok: false, assetId: targetId };
  const qs = new URLSearchParams();
  if (targetId > 0) qs.set('assetid', String(targetId));
  qs.set('type', 'Place');
  qs.set('name', params.name || 'Untitled Place');
  if (params.description) qs.set('description', params.description);
  try {
    const res = await f(`/Data/Upload.ashx?${qs.toString()}`, {
      method: 'POST',
      credentials: 'include',
      headers: { 'Content-Type': 'application/xml' },
      body: params.body ?? '',
    });
    if (!res.ok) return { ok: false, assetId: targetId };
    const text = (await res.text()).trim();
    const parsed = Number(text);
    const assetId = Number.isFinite(parsed) && parsed > 0 ? Math.floor(parsed) : targetId;
    return { ok: true, assetId };
  } catch {
    return { ok: false, assetId: targetId };
  }
}

export interface StudioSettingItem {
  key?: string;
  label?: string;
  name?: string;
  category?: string;
  value?: boolean | string | number;
  enabled?: boolean;
  type?: string;
  options?: string[];
  desc?: string;
}

export interface StudioPluginItem {
  id?: string | number;
  name: string;
  version?: string;
  author?: string;
  enabled?: boolean;
  uninstalled?: boolean;
  desc?: string;
  permissions?: {
    scriptInjection?: boolean;
    httpRequests?: boolean;
  };
}

export interface StudioPartItem {
  id: number;
  name: string;
  className?: string;
  x?: number;
  y?: number;
  z?: number;
  sx?: number;
  sy?: number;
  sz?: number;
  r?: number;
  g?: number;
  b?: number;
  material?: string;
  anchored?: boolean;
  canCollide?: boolean;
}

export type StudioModalId =
  | 'studio_settings'
  | 'beta_features'
  | 'fast_flags'
  | 'game_settings'
  | 'publish_to_roblox'
  | 'save_to_roblox'
  | 'export_place'
  | 'open_from_roblox'
  | 'customize_shortcuts'
  | 'manage_plugins'
  | 'about_studio'
  | 'insert_object'
  | 'color_picker'
  | 'material_picker'
  | 'insert_service'
  | 'rig_builder'
  | 'collision_groups'
  | 'align_tool'
  | 'toolbox_category_menu';

export interface StudioModalState {
  activeModal?: StudioModalId | (string & {});
  contextMenu?: StudioContextMenuState;
  selectedId?: number;
  selectedIds?: number[];
  placeTitle?: string;
  user?: string;
  games?: StudioGameItem[];
  recent?: string[];
  parts?: StudioPartItem[];
  explorer?: Array<{ id: number; name: string; className?: string }>;
  studioSettings?: StudioSettingItem[] | Record<string, unknown>;
  settings?: StudioSettingItem[] | Record<string, unknown>;
  gameSettings?: Record<string, unknown> | StudioSettingItem[];
  betaFeatures?: StudioSettingItem[] | Record<string, unknown>;
  customShortcuts?: Record<string, string>;
  plugins?: StudioPluginItem[];
  stats?: Record<string, unknown>;
  toolboxCategory?: ToolboxCategoryId;
  toolboxSubcategory?: string;
}

interface BrickColorSwatch {
  number: number;
  name: string;
  rgb: readonly [number, number, number];
}

// 64 canonical Roblox BrickColor swatches (names + exact RGB values).
const BRICK_COLORS: readonly BrickColorSwatch[] = [
  { number: 1, name: 'White', rgb: [242, 243, 243] },
  { number: 208, name: 'Light stone grey', rgb: [229, 228, 223] },
  { number: 194, name: 'Medium stone grey', rgb: [163, 162, 165] },
  { number: 199, name: 'Dark stone grey', rgb: [99, 95, 98] },
  { number: 26, name: 'Black', rgb: [27, 42, 53] },
  { number: 1003, name: 'Really black', rgb: [17, 17, 17] },
  { number: 1001, name: 'Institutional white', rgb: [248, 248, 248] },
  { number: 1002, name: 'Mid gray', rgb: [205, 205, 205] },
  { number: 21, name: 'Bright red', rgb: [196, 40, 28] },
  { number: 1004, name: 'Really red', rgb: [255, 0, 0] },
  { number: 101, name: 'Medium red', rgb: [218, 134, 122] },
  { number: 154, name: 'Dark red', rgb: [123, 46, 47] },
  { number: 221, name: 'Bright bluish violet', rgb: [67, 84, 147] },
  { number: 23, name: 'Bright blue', rgb: [13, 105, 172] },
  { number: 1010, name: 'Really blue', rgb: [0, 0, 255] },
  { number: 102, name: 'Medium blue', rgb: [110, 153, 202] },
  { number: 11, name: 'Pastel Blue', rgb: [128, 187, 219] },
  { number: 45, name: 'Light blue', rgb: [180, 210, 228] },
  { number: 1013, name: 'Cyan', rgb: [4, 175, 236] },
  { number: 107, name: 'Bright bluish green', rgb: [0, 143, 156] },
  { number: 1018, name: 'Teal', rgb: [18, 238, 212] },
  { number: 1019, name: 'Toothpaste', rgb: [0, 255, 255] },
  { number: 1020, name: 'Lime green', rgb: [0, 255, 0] },
  { number: 37, name: 'Bright green', rgb: [75, 151, 75] },
  { number: 28, name: 'Dark green', rgb: [40, 127, 71] },
  { number: 141, name: 'Earth green', rgb: [39, 70, 45] },
  { number: 119, name: 'Br. yellowish green', rgb: [164, 189, 71] },
  { number: 1022, name: 'Camo', rgb: [58, 125, 21] },
  { number: 1021, name: 'Shamrock', rgb: [91, 154, 76] },
  { number: 1023, name: 'Moss', rgb: [124, 156, 107] },
  { number: 24, name: 'Bright yellow', rgb: [245, 205, 48] },
  { number: 1009, name: 'New Yeller', rgb: [255, 255, 0] },
  { number: 105, name: 'Br. yellowish orange', rgb: [226, 155, 64] },
  { number: 106, name: 'Bright orange', rgb: [218, 133, 65] },
  { number: 1017, name: 'Deep orange', rgb: [255, 176, 0] },
  { number: 133, name: 'Neon orange', rgb: [213, 115, 61] },
  { number: 192, name: 'Reddish brown', rgb: [105, 64, 40] },
  { number: 217, name: 'Brown', rgb: [124, 92, 70] },
  { number: 18, name: 'Nougat', rgb: [204, 142, 105] },
  { number: 125, name: 'Light orange', rgb: [234, 184, 146] },
  { number: 5, name: 'Brick yellow', rgb: [215, 197, 154] },
  { number: 153, name: 'Sand red', rgb: [149, 121, 119] },
  { number: 135, name: 'Sand blue', rgb: [116, 134, 157] },
  { number: 136, name: 'Sand violet', rgb: [135, 124, 144] },
  { number: 151, name: 'Sand green', rgb: [120, 144, 130] },
  { number: 1016, name: 'Hot pink', rgb: [255, 0, 191] },
  { number: 1032, name: 'Magenta', rgb: [170, 0, 170] },
  { number: 222, name: 'Light reddish violet', rgb: [232, 186, 200] },
  { number: 104, name: 'Bright violet', rgb: [107, 50, 124] },
  { number: 1031, name: 'Royal purple', rgb: [98, 37, 209] },
  { number: 1025, name: 'Pastel orange', rgb: [255, 201, 201] },
  { number: 1026, name: 'Pastel violet', rgb: [177, 167, 255] },
  { number: 1027, name: 'Pastel blue-green', rgb: [159, 243, 233] },
  { number: 1028, name: 'Pastel green', rgb: [204, 255, 204] },
  { number: 1029, name: 'Pastel yellow', rgb: [255, 255, 204] },
  { number: 1030, name: 'Pastel brown', rgb: [255, 204, 153] },
  { number: 140, name: 'Earth blue', rgb: [32, 58, 86] },
  { number: 29, name: 'Medium green', rgb: [161, 196, 140] },
  { number: 38, name: 'Dark orange', rgb: [160, 95, 53] },
  { number: 127, name: 'Gold', rgb: [220, 188, 129] },
  { number: 1014, name: 'CGA brown', rgb: [170, 85, 0] },
  { number: 1015, name: 'Alder', rgb: [180, 128, 255] },
  { number: 1005, name: 'Bright bluish orange', rgb: [255, 102, 0] },
  { number: 1012, name: 'Deep blue', rgb: [33, 84, 185] },
];

interface MaterialDef {
  name: string;
  swatch: string;
  pattern: string;
  textureUrl?: string;
}

const MATERIALS: readonly MaterialDef[] = [
  { name: 'Plastic', swatch: '#b8bcc4', pattern: 'linear-gradient(135deg, #c6cad2 0%, #9ea4ae 100%)' },
  { name: 'SmoothPlastic', swatch: '#cfd5dd', pattern: 'linear-gradient(145deg, #e4e8ee 0%, #b5bcc6 100%)' },
  { name: 'Neon', swatch: '#59e5ff', pattern: 'radial-gradient(circle at 35% 35%, #b8f6ff 0%, #19c3e6 70%, #0d8fb0 100%)' },
  { name: 'Glass', swatch: '#bfe4f5', pattern: 'linear-gradient(135deg, rgba(255,255,255,0.85) 0%, rgba(155,212,238,0.55) 55%, rgba(110,175,210,0.75) 100%)' },
  { name: 'ForceField', swatch: '#4f7cff', pattern: 'linear-gradient(135deg, rgba(98,148,255,0.85) 0%, rgba(164,92,255,0.75) 50%, rgba(56,214,255,0.85) 100%)' },
  { name: 'Metal', swatch: '#8f98a3', pattern: '#8f98a3', textureUrl: '/studio-textures/materials/metal.png' },
  { name: 'CorrodedMetal', swatch: '#8a624a', pattern: '#8a624a', textureUrl: '/studio-textures/materials/corrodedmetal.png' },
  { name: 'DiamondPlate', swatch: '#7c858f', pattern: '#7c858f', textureUrl: '/studio-textures/materials/diamondplate.png' },
  { name: 'Foil', swatch: '#c5ccd4', pattern: '#c5ccd4', textureUrl: '/studio-textures/materials/foil.png' },
  { name: 'Wood', swatch: '#9c6e44', pattern: '#9c6e44', textureUrl: '/studio-textures/materials/wood.png' },
  { name: 'WoodPlanks', swatch: '#8a5d36', pattern: '#8a5d36', textureUrl: '/studio-textures/materials/woodplanks.png' },
  { name: 'Brick', swatch: '#a95843', pattern: '#a95843', textureUrl: '/studio-textures/materials/brick.png' },
  { name: 'Cobblestone', swatch: '#86847f', pattern: '#86847f', textureUrl: '/studio-textures/materials/cobblestone.png' },
  { name: 'Concrete', swatch: '#9ea0a2', pattern: '#9ea0a2', textureUrl: '/studio-textures/materials/concrete.png' },
  { name: 'Granite', swatch: '#7f7872', pattern: '#7f7872', textureUrl: '/studio-textures/materials/granite.png' },
  { name: 'Marble', swatch: '#e5e3de', pattern: '#e5e3de', textureUrl: '/studio-textures/materials/marble.png' },
  { name: 'Pebble', swatch: '#8f8b84', pattern: '#8f8b84', textureUrl: '/studio-textures/materials/pebble.png' },
  { name: 'Slate', swatch: '#5f656e', pattern: '#5f656e', textureUrl: '/studio-textures/materials/slate.png' },
  { name: 'Fabric', swatch: '#9a7e9e', pattern: '#9a7e9e', textureUrl: '/studio-textures/materials/fabric.png' },
  { name: 'Sand', swatch: '#d9c28e', pattern: '#d9c28e', textureUrl: '/studio-textures/materials/sand.png' },
  { name: 'Grass', swatch: '#5b9445', pattern: '#5b9445', textureUrl: '/studio-textures/materials/grass.png' },
  { name: 'Ice', swatch: '#a9def5', pattern: '#a9def5', textureUrl: '/studio-textures/materials/ice.png' },
  { name: 'Asphalt', swatch: '#4a4d52', pattern: 'linear-gradient(135deg, #565a60 0%, #3d4045 100%)' },
  { name: 'Basalt', swatch: '#3d3e42', pattern: 'linear-gradient(135deg, #4b4d52 0%, #2f3034 100%)' },
  { name: 'Cardboard', swatch: '#b99364', pattern: 'linear-gradient(135deg, #c7a274 0%, #a57f50 100%)' },
  { name: 'Carpet', swatch: '#8b7e74', pattern: 'linear-gradient(135deg, #9b8e84 0%, #786c62 100%)' },
  { name: 'CeramicTiles', swatch: '#d7dde2', pattern: 'linear-gradient(135deg, #e7ecef 0%, #bfc7ce 100%)' },
  { name: 'ClayRoofTiles', swatch: '#a85a44', pattern: 'linear-gradient(135deg, #bc6b54 0%, #8f4835 100%)' },
  { name: 'CrackedLava', swatch: '#d94e1f', pattern: 'radial-gradient(circle at 40% 40%, #ff8533 0%, #b83214 60%, #3b2622 100%)' },
  { name: 'Glacier', swatch: '#8ecbe8', pattern: 'linear-gradient(135deg, #b8e4f7 0%, #68aed1 100%)' },
  { name: 'Ground', swatch: '#7c654d', pattern: 'linear-gradient(135deg, #8f775d 0%, #66513c 100%)' },
  { name: 'LeafyGrass', swatch: '#4e7e3c', pattern: 'linear-gradient(135deg, #62984d 0%, #3d682d 100%)' },
  { name: 'Leather', swatch: '#6d4c3b', pattern: 'linear-gradient(135deg, #805c49 0%, #573b2c 100%)' },
  { name: 'Limestone', swatch: '#cfc6b4', pattern: 'linear-gradient(135deg, #ddd5c5 0%, #b9af9b 100%)' },
  { name: 'Mud', swatch: '#59473a', pattern: 'linear-gradient(135deg, #695546 0%, #48382c 100%)' },
  { name: 'Pavement', swatch: '#8d8f91', pattern: 'linear-gradient(135deg, #9fa1a3 0%, #76787a 100%)' },
  { name: 'Plaster', swatch: '#ded9cf', pattern: 'linear-gradient(135deg, #ebe7df 0%, #cbc5b9 100%)' },
  { name: 'Rock', swatch: '#6f6c68', pattern: 'linear-gradient(135deg, #827e79 0%, #5b5854 100%)' },
  { name: 'RoofShingles', swatch: '#5a5450', pattern: 'linear-gradient(135deg, #6b6460 0%, #47423e 100%)' },
  { name: 'Rubber', swatch: '#35373b', pattern: 'linear-gradient(135deg, #45484d 0%, #27292c 100%)' },
  { name: 'Salt', swatch: '#eef0f2', pattern: 'linear-gradient(135deg, #ffffff 0%, #d8dce0 100%)' },
  { name: 'Sandstone', swatch: '#c4a478', pattern: 'linear-gradient(135deg, #d4b589 0%, #b08f63 100%)' },
  { name: 'Snow', swatch: '#edf3f8', pattern: 'linear-gradient(135deg, #ffffff 0%, #d9e6f0 100%)' },
];

const CLASS_IMAGES_URL = '/studio-icons/ClassImages.PNG';
const CLASS_IMAGES_DARK_URL = '/studio-icons/ClassImages_dark.PNG';
const CLASS_IMAGES_WIDTH = 2352;
const CLASS_IMAGES_TILE = 16;

// All 206 per-class 0.578 Refresh PNGs present in /studio-icons/class-icons/{light,dark}/.
const CLASS_ICON_NAMES = new Set<string>([
  'Accessory', 'Actor', 'AdGui', 'AdPortal', 'AirController', 'AlignOrientation',
  'AlignPosition', 'AngularVelocity', 'Animation', 'AnimationConstraint',
  'AnimationController', 'Animator', 'ArcHandles', 'Atmosphere', 'Attachment', 'Backpack',
  'BallSocketConstraint', 'Beam', 'BillboardGui', 'BindableEvent', 'BindableFunction',
  'BlockMesh', 'BloomEffect', 'BlurEffect', 'BodyAngularVelocity', 'BodyColors', 'BodyForce',
  'BodyGyro', 'BodyPosition', 'BodyThrust', 'BodyVelocity', 'Bone', 'BoolValue',
  'BoxHandleAdornment', 'BrickColorValue', 'BubbleChatConfiguration', 'CFrameValue', 'Camera',
  'CanvasGroup', 'CharacterMesh', 'Chat', 'ChatInputBarConfiguration',
  'ChatWindowConfiguration', 'ChorusSoundEffect', 'ClickDetector', 'Client', 'ClimbController',
  'Clouds', 'ColorCorrectionEffect', 'CompressorSoundEffect', 'ConeHandleAdornment',
  'Configuration', 'CoreGui', 'CornerWedgePart', 'CylinderHandleAdornment',
  'CylindricalConstraint', 'Decal', 'DepthOfFieldEffect', 'Dialog', 'DialogChoice',
  'DistortionSoundEffect', 'EchoSoundEffect', 'EqualizerSoundEffect', 'Explosion',
  'FaceControls', 'Fire', 'FlangeSoundEffect', 'Folder', 'ForceField', 'Frame', 'GameSettings',
  'GroundController', 'Handles', 'Highlight', 'HingeConstraint', 'Humanoid',
  'HumanoidDescription', 'ImageButton', 'ImageHandleAdornment', 'ImageLabel', 'Lighting',
  'LineForce', 'LineHandleAdornment', 'LinearVelocity', 'LocalScript', 'LocalizationService',
  'LocalizationTable', 'MaterialService', 'MaterialVariant', 'MeshPart', 'Model',
  'ModuleScript', 'Motor6D', 'NegateOperation', 'NetworkClient', 'NoCollisionConstraint',
  'Package', 'PackageLink', 'Pants', 'Part', 'ParticleEmitter', 'PathfindingLink',
  'PathfindingModifier', 'PitchShiftSoundEffect', 'Plane', 'PlaneConstraint', 'Player',
  'Players', 'PluginGuiService', 'PointLight', 'PrismaticConstraint', 'ProximityPrompt',
  'RemoteEvent', 'RemoteFunction', 'RenderingTest', 'ReplicatedFirst', 'ReplicatedStorage',
  'ReverbSoundEffect', 'RigidConstraint', 'RobloxPluginGuiService', 'RocketPropulsion',
  'RodConstraint', 'RopeConstraint', 'ScreenGui', 'Script', 'ScrollingFrame', 'Seat',
  'SelectionBox', 'SelectionSphere', 'Server', 'ServerScriptService', 'ServerStorage',
  'Service', 'Shirt', 'ShirtGraphic', 'Sky', 'Smoke', 'Snap', 'Sound', 'SoundGroup',
  'SoundService', 'Sparkles', 'SpawnLocation', 'SpecialMesh', 'SphereHandleAdornment',
  'SpotLight', 'SpringConstraint', 'StandalonePluginScripts', 'StarterCharacterScripts',
  'StarterGui', 'StarterPack', 'StarterPlayer', 'StarterPlayerScripts', 'SunRaysEffect',
  'SurfaceAppearance', 'SurfaceGui', 'SurfaceLight', 'SurfaceSelection', 'SwimController',
  'TaskScheduler', 'Team', 'Teams', 'Terrain', 'TerrainDetail', 'TestService', 'TextBox',
  'TextButton', 'TextChannel', 'TextChatCommand', 'TextChatService', 'TextLabel', 'Texture',
  'Tool', 'Torque', 'TorsionSpringConstraint', 'Trail', 'TremoloSoundEffect', 'TrussPart',
  'UI', 'UIAspectRatioConstraint', 'UICorner', 'UIGradient', 'UIGridLayout', 'UIListLayout',
  'UIPadding', 'UIPageLayout', 'UIScale', 'UISizeConstraint', 'UIStroke', 'UITableLayout',
  'UITextSizeConstraint', 'UnionOperation', 'UniversalConstraint', 'Value', 'VectorForce',
  'VehicleSeat', 'VideoFrame', 'ViewportFrame', 'VoiceChatService', 'WedgePart', 'Weld',
  'WeldConstraint', 'Workspace', 'WorldModel', 'WrapLayer', 'WrapTarget',
]);

interface InsertableClass {
  name: string;
  category: string;
  spriteIdx: number;
  frequent?: boolean;
}

// Tile indices verified from docs/studio-0578-icon-map.json (ReflectionMetadata.xml + ClassImages.PNG).
const INSERT_CLASSES: readonly InsertableClass[] = [
  { name: 'Part', category: '3D Objects', spriteIdx: 1, frequent: true },
  { name: 'WedgePart', category: '3D Objects', spriteIdx: 1 },
  { name: 'CornerWedgePart', category: '3D Objects', spriteIdx: 1 },
  { name: 'Sphere', category: '3D Objects', spriteIdx: 1 },
  { name: 'Cylinder', category: '3D Objects', spriteIdx: 1 },
  { name: 'TrussPart', category: '3D Objects', spriteIdx: 1 },
  { name: 'MeshPart', category: '3D Objects', spriteIdx: 73 },
  { name: 'UnionOperation', category: '3D Objects', spriteIdx: 73 },
  { name: 'PartOperation', category: '3D Objects', spriteIdx: 73 },
  { name: 'IntersectOperation', category: '3D Objects', spriteIdx: 73 },
  { name: 'NegateOperation', category: '3D Objects', spriteIdx: 72 },
  { name: 'SpecialMesh', category: '3D Objects', spriteIdx: 8 },
  { name: 'FileMesh', category: '3D Objects', spriteIdx: 8 },
  { name: 'BlockMesh', category: '3D Objects', spriteIdx: 8 },
  { name: 'CylinderMesh', category: '3D Objects', spriteIdx: 8 },
  { name: 'Model', category: 'Containers', spriteIdx: 2, frequent: true },
  { name: 'Folder', category: 'Containers', spriteIdx: 77, frequent: true },
  { name: 'Configuration', category: 'Containers', spriteIdx: 58 },
  { name: 'WorldModel', category: 'Containers', spriteIdx: 19 },
  { name: 'Actor', category: 'Scripting', spriteIdx: 113 },
  { name: 'Script', category: 'Scripting', spriteIdx: 6, frequent: true },
  { name: 'LocalScript', category: 'Scripting', spriteIdx: 18, frequent: true },
  { name: 'ModuleScript', category: 'Scripting', spriteIdx: 76 },
  { name: 'RemoteEvent', category: 'Scripting', spriteIdx: 75 },
  { name: 'UnreliableRemoteEvent', category: 'Scripting', spriteIdx: 75 },
  { name: 'RemoteFunction', category: 'Scripting', spriteIdx: 74 },
  { name: 'BindableEvent', category: 'Scripting', spriteIdx: 67 },
  { name: 'BindableFunction', category: 'Scripting', spriteIdx: 66 },
  { name: 'SpawnLocation', category: 'Gameplay', spriteIdx: 25, frequent: true },
  { name: 'Seat', category: 'Gameplay', spriteIdx: 35 },
  { name: 'VehicleSeat', category: 'Gameplay', spriteIdx: 35 },
  { name: 'Tool', category: 'Gameplay', spriteIdx: 17 },
  { name: 'HopperBin', category: 'Gameplay', spriteIdx: 22 },
  { name: 'Backpack', category: 'Gameplay', spriteIdx: 20 },
  { name: 'StarterGear', category: 'Gameplay', spriteIdx: 20 },
  { name: 'Team', category: 'Gameplay', spriteIdx: 24 },
  { name: 'Accessory', category: 'Gameplay', spriteIdx: 32 },
  { name: 'Shirt', category: 'Gameplay', spriteIdx: 43 },
  { name: 'Pants', category: 'Gameplay', spriteIdx: 44 },
  { name: 'ShirtGraphic', category: 'Gameplay', spriteIdx: 40 },
  { name: 'CharacterMesh', category: 'Gameplay', spriteIdx: 60 },
  { name: 'ClickDetector', category: 'Gameplay', spriteIdx: 41 },
  { name: 'DragDetector', category: 'Gameplay', spriteIdx: 41 },
  { name: 'ProximityPrompt', category: 'Gameplay', spriteIdx: 124 },
  { name: 'Dialog', category: 'Gameplay', spriteIdx: 62 },
  { name: 'DialogChoice', category: 'Gameplay', spriteIdx: 63 },
  { name: 'TextChannel', category: 'Gameplay', spriteIdx: 140 },
  { name: 'TextChatCommand', category: 'Gameplay', spriteIdx: 138 },
  { name: 'Humanoid', category: 'Gameplay', spriteIdx: 9 },
  { name: 'HumanoidDescription', category: 'Gameplay', spriteIdx: 104 },
  { name: 'Animation', category: 'Gameplay', spriteIdx: 60 },
  { name: 'Animator', category: 'Gameplay', spriteIdx: 60 },
  { name: 'AnimationController', category: 'Gameplay', spriteIdx: 60 },
  { name: 'KeyframeSequence', category: 'Gameplay', spriteIdx: 60 },
  { name: 'Bone', category: 'Gameplay', spriteIdx: 114 },
  { name: 'Motor6D', category: 'Gameplay', spriteIdx: 106 },
  { name: 'Weld', category: 'Constraints', spriteIdx: 34 },
  { name: 'Snap', category: 'Constraints', spriteIdx: 34 },
  { name: 'Glue', category: 'Constraints', spriteIdx: 34 },
  { name: 'Motor', category: 'Constraints', spriteIdx: 106 },
  { name: 'ManualWeld', category: 'Constraints', spriteIdx: 34 },
  { name: 'ManualGlue', category: 'Constraints', spriteIdx: 34 },
  { name: 'PointLight', category: 'Lighting', spriteIdx: 13, frequent: true },
  { name: 'SpotLight', category: 'Lighting', spriteIdx: 13 },
  { name: 'SurfaceLight', category: 'Lighting', spriteIdx: 13 },
  { name: 'Sky', category: 'Lighting', spriteIdx: 28 },
  { name: 'Atmosphere', category: 'Lighting', spriteIdx: 28 },
  { name: 'Clouds', category: 'Lighting', spriteIdx: 28 },
  { name: 'BloomEffect', category: 'Lighting', spriteIdx: 83 },
  { name: 'BlurEffect', category: 'Lighting', spriteIdx: 83 },
  { name: 'ColorCorrectionEffect', category: 'Lighting', spriteIdx: 83 },
  { name: 'ColorGradingEffect', category: 'Lighting', spriteIdx: 83 },
  { name: 'DepthOfFieldEffect', category: 'Lighting', spriteIdx: 83 },
  { name: 'SunRaysEffect', category: 'Lighting', spriteIdx: 83 },
  { name: 'Decal', category: 'Effects', spriteIdx: 7, frequent: true },
  { name: 'Texture', category: 'Effects', spriteIdx: 10 },
  { name: 'SurfaceAppearance', category: 'Effects', spriteIdx: 10 },
  { name: 'MaterialVariant', category: 'Effects', spriteIdx: 130 },
  { name: 'Highlight', category: 'Effects', spriteIdx: 133 },
  { name: 'SelectionBox', category: 'Effects', spriteIdx: 54 },
  { name: 'SelectionSphere', category: 'Effects', spriteIdx: 54 },
  { name: 'SurfaceSelection', category: 'Effects', spriteIdx: 55 },
  { name: 'Handles', category: 'Effects', spriteIdx: 53 },
  { name: 'ArcHandles', category: 'Effects', spriteIdx: 56 },
  { name: 'BoxHandleAdornment', category: 'Effects', spriteIdx: 111 },
  { name: 'SphereHandleAdornment', category: 'Effects', spriteIdx: 112 },
  { name: 'CylinderHandleAdornment', category: 'Effects', spriteIdx: 109 },
  { name: 'ConeHandleAdornment', category: 'Effects', spriteIdx: 110 },
  { name: 'LineHandleAdornment', category: 'Effects', spriteIdx: 107 },
  { name: 'ImageHandleAdornment', category: 'Effects', spriteIdx: 108 },
  { name: 'WireframeHandleAdornment', category: 'Effects', spriteIdx: 113 },
  { name: 'PathfindingModifier', category: 'Effects', spriteIdx: 128 },
  { name: 'PathfindingLink', category: 'Effects', spriteIdx: 137 },
  { name: 'WrapLayer', category: 'Effects', spriteIdx: 126 },
  { name: 'WrapTarget', category: 'Effects', spriteIdx: 127 },
  { name: 'WrapDeformer', category: 'Effects', spriteIdx: 127 },
  { name: 'ParticleEmitter', category: 'Effects', spriteIdx: 80 },
  { name: 'Explosion', category: 'Effects', spriteIdx: 36 },
  { name: 'Fire', category: 'Effects', spriteIdx: 61 },
  { name: 'Smoke', category: 'Effects', spriteIdx: 59 },
  { name: 'Sparkles', category: 'Effects', spriteIdx: 42 },
  { name: 'Beam', category: 'Effects', spriteIdx: 96 },
  { name: 'Trail', category: 'Effects', spriteIdx: 93 },
  { name: 'Sound', category: 'Audio', spriteIdx: 11, frequent: true },
  { name: 'SoundGroup', category: 'Audio', spriteIdx: 85 },
  { name: 'AudioPlayer', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioEmitter', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioListener', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioDeviceOutput', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioDeviceInput', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioFader', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioEqualizer', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioCompressor', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioReverb', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioChorus', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioDistortion', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioEcho', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioFlanger', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioPitchShifter', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioAnalyzer', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioFilter', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioLimiter', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioGate', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioChannelSplitter', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioChannelMixer', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioWindSynthesizer', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioRecorder', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioTextToSpeech', category: 'Audio', spriteIdx: 11 },
  { name: 'AudioSpeechToText', category: 'Audio', spriteIdx: 11 },
  { name: 'Wire', category: 'Audio', spriteIdx: 11 },
  { name: 'Attachment', category: 'Constraints', spriteIdx: 81 },
  { name: 'WeldConstraint', category: 'Constraints', spriteIdx: 94 },
  { name: 'HingeConstraint', category: 'Constraints', spriteIdx: 87 },
  { name: 'BallSocketConstraint', category: 'Constraints', spriteIdx: 86 },
  { name: 'RopeConstraint', category: 'Constraints', spriteIdx: 89 },
  { name: 'RodConstraint', category: 'Constraints', spriteIdx: 90 },
  { name: 'SpringConstraint', category: 'Constraints', spriteIdx: 91 },
  { name: 'PrismaticConstraint', category: 'Constraints', spriteIdx: 88 },
  { name: 'CylindricalConstraint', category: 'Constraints', spriteIdx: 95 },
  { name: 'RigidConstraint', category: 'Constraints', spriteIdx: 135 },
  { name: 'AlignPosition', category: 'Constraints', spriteIdx: 99 },
  { name: 'AlignOrientation', category: 'Constraints', spriteIdx: 100 },
  { name: 'LinearVelocity', category: 'Constraints', spriteIdx: 132 },
  { name: 'AngularVelocity', category: 'Constraints', spriteIdx: 103 },
  { name: 'VectorForce', category: 'Constraints', spriteIdx: 102 },
  { name: 'LineForce', category: 'Constraints', spriteIdx: 101 },
  { name: 'Torque', category: 'Constraints', spriteIdx: 103 },
  { name: 'NoCollisionConstraint', category: 'Constraints', spriteIdx: 105 },
  { name: 'UniversalConstraint', category: 'Constraints', spriteIdx: 123 },
  { name: 'PlaneConstraint', category: 'Constraints', spriteIdx: 134 },
  { name: 'TorsionSpringConstraint', category: 'Constraints', spriteIdx: 125 },
  { name: 'ScreenGui', category: 'GUI', spriteIdx: 47, frequent: true },
  { name: 'BillboardGui', category: 'GUI', spriteIdx: 64 },
  { name: 'SurfaceGui', category: 'GUI', spriteIdx: 64 },
  { name: 'Frame', category: 'GUI', spriteIdx: 48 },
  { name: 'ScrollingFrame', category: 'GUI', spriteIdx: 48 },
  { name: 'CanvasGroup', category: 'GUI', spriteIdx: 48 },
  { name: 'ViewportFrame', category: 'GUI', spriteIdx: 52 },
  { name: 'TextLabel', category: 'GUI', spriteIdx: 50 },
  { name: 'TextButton', category: 'GUI', spriteIdx: 51 },
  { name: 'TextBox', category: 'GUI', spriteIdx: 51 },
  { name: 'ImageLabel', category: 'GUI', spriteIdx: 49 },
  { name: 'ImageButton', category: 'GUI', spriteIdx: 52 },
  { name: 'UICorner', category: 'GUI', spriteIdx: 26 },
  { name: 'UIStroke', category: 'GUI', spriteIdx: 26 },
  { name: 'UIPadding', category: 'GUI', spriteIdx: 26 },
  { name: 'UIGradient', category: 'GUI', spriteIdx: 26 },
  { name: 'UIListLayout', category: 'GUI', spriteIdx: 26 },
  { name: 'UIGridLayout', category: 'GUI', spriteIdx: 26 },
  { name: 'UIPageLayout', category: 'GUI', spriteIdx: 26 },
  { name: 'UITableLayout', category: 'GUI', spriteIdx: 26 },
  { name: 'UIAspectRatioConstraint', category: 'GUI', spriteIdx: 26 },
  { name: 'UISizeConstraint', category: 'GUI', spriteIdx: 26 },
  { name: 'UITextSizeConstraint', category: 'GUI', spriteIdx: 26 },
  { name: 'UIScale', category: 'GUI', spriteIdx: 26 },
  { name: 'UIFlexItem', category: 'GUI', spriteIdx: 26 },
  { name: 'UIDragDetector', category: 'GUI', spriteIdx: 41 },
  { name: 'UIBlur', category: 'GUI', spriteIdx: 26 },
  { name: 'Path2D', category: 'GUI', spriteIdx: 0 },
  { name: 'ParticleEmitter2D', category: 'GUI', spriteIdx: 80 },
  { name: 'StyleSheet', category: 'GUI', spriteIdx: 0 },
  { name: 'StyleRule', category: 'GUI', spriteIdx: 0 },
  { name: 'StyleDerive', category: 'GUI', spriteIdx: 0 },
  { name: 'StyleLink', category: 'GUI', spriteIdx: 0 },
  { name: 'IntValue', category: 'Values', spriteIdx: 4 },
  { name: 'NumberValue', category: 'Values', spriteIdx: 4 },
  { name: 'StringValue', category: 'Values', spriteIdx: 4 },
  { name: 'BoolValue', category: 'Values', spriteIdx: 4 },
  { name: 'ObjectValue', category: 'Values', spriteIdx: 4 },
  { name: 'Color3Value', category: 'Values', spriteIdx: 4 },
  { name: 'Vector3Value', category: 'Values', spriteIdx: 4 },
  { name: 'BrickColorValue', category: 'Values', spriteIdx: 4 },
  { name: 'CFrameValue', category: 'Values', spriteIdx: 4 },
];

const INSERT_CATEGORY_ORDER = [
  '3D Objects',
  'Containers',
  'Scripting',
  'Gameplay',
  'Lighting',
  'Effects',
  'Audio',
  'Constraints',
  'GUI',
  'Values',
] as const;

function createClassSprite(spriteIdx: number): HTMLSpanElement {
  const sp = el('span');
  const spriteUrl = isDarkStudioTheme() ? CLASS_IMAGES_DARK_URL : CLASS_IMAGES_URL;
  sp.setAttribute('aria-hidden', 'true');
  sp.style.display = 'inline-block';
  sp.style.width = `${CLASS_IMAGES_TILE}px`;
  sp.style.height = `${CLASS_IMAGES_TILE}px`;
  sp.style.flexShrink = '0';
  sp.style.backgroundImage = `url('${spriteUrl}')`;
  sp.style.backgroundRepeat = 'no-repeat';
  sp.style.backgroundSize = `${CLASS_IMAGES_WIDTH}px ${CLASS_IMAGES_TILE}px`;
  sp.style.backgroundPosition = `-${spriteIdx * CLASS_IMAGES_TILE}px 0px`;
  return sp;
}

function createClassIcon(className: string, spriteIdx: number): HTMLElement {
  if (!CLASS_ICON_NAMES.has(className)) {
    return createClassSprite(spriteIdx);
  }
  const theme = isDarkStudioTheme() ? 'dark' : 'light';
  const img = document.createElement('img');
  img.src = `/studio-icons/class-icons/${theme}/${className}.png`;
  img.alt = '';
  img.width = CLASS_IMAGES_TILE;
  img.height = CLASS_IMAGES_TILE;
  img.draggable = false;
  img.setAttribute('aria-hidden', 'true');
  img.style.display = 'inline-block';
  img.style.width = `${CLASS_IMAGES_TILE}px`;
  img.style.height = `${CLASS_IMAGES_TILE}px`;
  img.style.flexShrink = '0';
  img.style.objectFit = 'contain';
  img.addEventListener('error', () => {
    img.replaceWith(createClassSprite(spriteIdx));
  }, { once: true });
  return img;
}

interface ShortcutRow {
  action: string;
  category: string;
  shortcut: string;
}

const SHORTCUTS: readonly ShortcutRow[] = [
  { action: 'New Place / Start Page', category: 'File', shortcut: 'Ctrl+N' },
  { action: 'Open from File...', category: 'File', shortcut: 'Ctrl+O' },
  { action: 'Save to File', category: 'File', shortcut: 'Ctrl+S' },
  { action: 'Save to File As...', category: 'File', shortcut: 'Ctrl+Shift+S' },
  { action: 'Publish to Roblox', category: 'File', shortcut: 'Alt+P' },
  { action: 'Studio Settings', category: 'File', shortcut: 'Alt+S' },
  { action: 'Close Place', category: 'File', shortcut: 'Ctrl+W' },
  { action: 'Undo', category: 'Edit', shortcut: 'Ctrl+Z' },
  { action: 'Redo', category: 'Edit', shortcut: 'Ctrl+Y' },
  { action: 'Copy', category: 'Edit', shortcut: 'Ctrl+C' },
  { action: 'Cut', category: 'Edit', shortcut: 'Ctrl+X' },
  { action: 'Paste', category: 'Edit', shortcut: 'Ctrl+V' },
  { action: 'Paste Into', category: 'Edit', shortcut: 'Ctrl+Shift+V' },
  { action: 'Paste at Original Location', category: 'Edit', shortcut: 'Ctrl+Alt+V' },
  { action: 'Duplicate', category: 'Edit', shortcut: 'Ctrl+D' },
  { action: 'Delete Selected', category: 'Edit', shortcut: 'Delete' },
  { action: 'Rename', category: 'Edit', shortcut: 'F2' },
  { action: 'Select All', category: 'Edit', shortcut: 'Ctrl+A' },
  { action: 'Deselect', category: 'Edit', shortcut: 'Ctrl+Shift+A' },
  { action: 'Group', category: 'Model', shortcut: 'Ctrl+G' },
  { action: 'Group as Folder', category: 'Model', shortcut: 'Alt+Ctrl+G' },
  { action: 'Ungroup', category: 'Model', shortcut: 'Ctrl+U' },
  { action: 'Toggle Lock', category: 'Model', shortcut: 'Alt+L' },
  { action: 'Toggle Anchor', category: 'Model', shortcut: 'Alt+A' },
  { action: 'Rotate 90°', category: 'Model', shortcut: 'Ctrl+R' },
  { action: 'Rotate -90°', category: 'Model', shortcut: 'Ctrl+Shift+R' },
  { action: 'Tilt 90°', category: 'Model', shortcut: 'Ctrl+T' },
  { action: 'Tilt -90°', category: 'Model', shortcut: 'Ctrl+Shift+T' },
  { action: 'Insert Object...', category: 'Model', shortcut: 'Ctrl+I' },
  { action: 'Select Tool', category: 'Tools', shortcut: '1' },
  { action: 'Move Tool', category: 'Tools', shortcut: '2' },
  { action: 'Scale Tool', category: 'Tools', shortcut: '3' },
  { action: 'Rotate Tool', category: 'Tools', shortcut: '4' },
  { action: 'Focus Camera', category: 'Camera', shortcut: 'F' },
  { action: 'Fly Forward / Back', category: 'Camera', shortcut: 'W / S' },
  { action: 'Fly Left / Right', category: 'Camera', shortcut: 'A / D' },
  { action: 'Fly Down / Up', category: 'Camera', shortcut: 'Q / E' },
  { action: 'Orbit Camera', category: 'Camera', shortcut: 'Right-Drag' },
  { action: 'Pan Camera', category: 'Camera', shortcut: 'Middle-Drag' },
  { action: 'Toggle Comment', category: 'Script', shortcut: 'Ctrl+/' },
  { action: 'Format Document', category: 'Script', shortcut: 'Alt+Shift+F' },
  { action: 'Play / Stop Test', category: 'Test', shortcut: 'F5' },
  { action: 'Run Simulation', category: 'Test', shortcut: 'F8' },
  { action: 'Stop Simulation', category: 'Test', shortcut: 'Shift+F5' },
  { action: 'Close Modal / Menu', category: 'UI', shortcut: 'Escape' },
];

const STUDIO_SETTINGS_CATS = [
  'Studio',
  'Rendering',
  'Physics',
  'Script Editor',
  'Audio',
  'Network',
  'Diagnostics',
  'Beta Features',
] as const;

const STUDIO_SETTINGS_CAT_SET = new Set<string>(STUDIO_SETTINGS_CATS);

const STUDIO_SETTING_CATEGORY_ALIAS: Record<string, (typeof STUDIO_SETTINGS_CATS)[number]> = {
  Grid: 'Studio',
  Camera: 'Rendering',
  Beta: 'Beta Features',
};

const STUDIO_SETTING_CATEGORY_MAP: Record<string, (typeof STUDIO_SETTINGS_CATS)[number]> = {
  darkTheme: 'Studio',
  autoSave: 'Studio',
  autoSaveEnabled: 'Studio',
  autoSaveInterval: 'Studio',
  showGrid: 'Studio',
  snapToGrid: 'Studio',
  snapRotate: 'Studio',
  gridMaterial: 'Studio',
  showPivotIndicator: 'Studio',
  deviceEmulator: 'Studio',
  playerEmulator: 'Studio',
  moveIncrement: 'Studio',
  rotateIncrement: 'Studio',
  showOutputTimestamps: 'Studio',
  clearOutputOnPlay: 'Studio',
  cameraSpeed: 'Rendering',
  showViewSelector: 'Rendering',
  graphicsMode: 'Rendering',
  qualityLevel: 'Rendering',
  showShadows: 'Rendering',
  wireframeRendering: 'Rendering',
  uiVisibility: 'Rendering',
  showBoundingBoxes: 'Rendering',
  newMaterialService: 'Rendering',
  collisionCheck: 'Physics',
  collisionsEnabled: 'Physics',
  joinSurfaces: 'Physics',
  showConstraintDetails: 'Physics',
  showWelds: 'Physics',
  constraintDrawOnTop: 'Physics',
  constraintGizmoScale: 'Physics',
  showGlobalWind: 'Physics',
  adaptiveTimestepping: 'Physics',
  uiDragDetectors: 'Physics',
  fontSize: 'Script Editor',
  autoIndent: 'Script Editor',
  lineNumbers: 'Script Editor',
  luauTypeSolver: 'Script Editor',
  audioApiBeta: 'Audio',
  audioMuted: 'Audio',
  httpEnabled: 'Network',
  replicationLag: 'Network',
  serverAuthoritative: 'Network',
  showPerfStats: 'Diagnostics',
};

const DEFAULT_STUDIO_SETTINGS: StudioSettingItem[] = [
  { key: 'darkTheme', label: 'Dark Theme', category: 'Studio', value: false, type: 'bool' },
  { key: 'showGrid', label: 'Show Grid', category: 'Studio', value: true, type: 'bool' },
  { key: 'snapToGrid', label: 'Snap to Grid', category: 'Studio', value: true, type: 'bool' },
  { key: 'snapRotate', label: 'Snap Rotate', category: 'Studio', value: true, type: 'bool' },
  { key: 'gridMaterial', label: 'Grid Material', category: 'Studio', value: false, type: 'bool' },
  { key: 'showPivotIndicator', label: 'Show Pivot Indicator', category: 'Studio', value: false, type: 'bool' },
  { key: 'deviceEmulator', label: 'Device Emulator', category: 'Studio', value: false, type: 'bool' },
  { key: 'playerEmulator', label: 'Player Emulator', category: 'Studio', value: false, type: 'bool' },
  { key: 'moveIncrement', label: 'Move Increment (Studs)', category: 'Studio', value: 1, type: 'number' },
  { key: 'rotateIncrement', label: 'Rotate Increment (Degrees)', category: 'Studio', value: 45, type: 'number' },
  { key: 'autoSave', label: 'Auto-Recovery Enabled', category: 'Studio', value: true, type: 'bool' },
  { key: 'autoSaveInterval', label: 'Auto-Recovery Interval (Minutes)', category: 'Studio', value: 5, type: 'number' },
  { key: 'showOutputTimestamps', label: 'Show Output Timestamps', category: 'Studio', value: true, type: 'bool' },
  { key: 'cameraSpeed', label: 'Camera Speed', category: 'Rendering', value: 1.5, type: 'number' },
  { key: 'showViewSelector', label: 'Show View Selector', category: 'Rendering', value: true, type: 'bool' },
  { key: 'graphicsMode', label: 'Graphics Mode', category: 'Rendering', value: 'Automatic', type: 'select', options: ['Automatic', 'Direct3D11', 'Vulkan', 'OpenGL', 'Metal'] },
  { key: 'qualityLevel', label: 'Editor Quality Level', category: 'Rendering', value: 'Automatic', type: 'select', options: ['Automatic', 'Level 1', 'Level 5', 'Level 10', 'Level 21'] },
  { key: 'showShadows', label: 'Render Shadows', category: 'Rendering', value: true, type: 'bool' },
  { key: 'wireframeRendering', label: 'Wireframe Rendering', category: 'Rendering', value: false, type: 'bool' },
  { key: 'uiVisibility', label: 'UI Visibility', category: 'Rendering', value: true, type: 'bool' },
  { key: 'showBoundingBoxes', label: 'Show Bounding Boxes', category: 'Rendering', value: false, type: 'bool' },
  { key: 'newMaterialService', label: 'Material Variants', category: 'Rendering', value: true, type: 'bool', desc: 'Custom PBR surface overrides in MaterialService' },
  { key: 'collisionCheck', label: 'Collisions', category: 'Physics', value: false, type: 'bool' },
  { key: 'joinSurfaces', label: 'Join Surfaces', category: 'Physics', value: false, type: 'bool' },
  { key: 'showConstraintDetails', label: 'Show Constraint Details', category: 'Physics', value: false, type: 'bool' },
  { key: 'showWelds', label: 'Show Welds', category: 'Physics', value: false, type: 'bool' },
  { key: 'constraintDrawOnTop', label: 'Draw Constraints On Top', category: 'Physics', value: false, type: 'bool' },
  { key: 'constraintGizmoScale', label: 'Constraint Gizmo Scale', category: 'Physics', value: 1, type: 'number' },
  { key: 'showGlobalWind', label: 'Global Wind', category: 'Physics', value: false, type: 'bool' },
  { key: 'adaptiveTimestepping', label: 'Adaptive Physics Timestepping', category: 'Physics', value: true, type: 'bool', desc: 'Variable step solver for idle assemblies' },
  { key: 'uiDragDetectors', label: 'DragDetectors', category: 'Physics', value: true, type: 'bool', desc: 'Interactive 3D drag handles on BaseParts' },
  { key: 'fontSize', label: 'Font Size', category: 'Script Editor', value: '12pt', type: 'select', options: ['10pt', '11pt', '12pt', '14pt', '16pt'] },
  { key: 'autoIndent', label: 'Auto-Indent', category: 'Script Editor', value: true, type: 'bool' },
  { key: 'lineNumbers', label: 'Show Line Numbers', category: 'Script Editor', value: true, type: 'bool' },
  { key: 'luauTypeSolver', label: 'New Luau Type Solver', category: 'Script Editor', value: true, type: 'bool', desc: 'Strict type inference across scripts' },
  { key: 'audioApiBeta', label: 'New Audio API', category: 'Audio', value: true, type: 'bool', desc: 'Graph-based AudioPlayer and AudioEmitter nodes' },
  { key: 'audioMuted', label: 'Mute Audio', category: 'Audio', value: false, type: 'bool' },
  { key: 'httpEnabled', label: 'Allow HTTP Requests', category: 'Network', value: false, type: 'bool' },
  { key: 'replicationLag', label: 'Incoming Replication Lag (ms)', category: 'Network', value: '0', type: 'select', options: ['0', '50', '100', '250'] },
  { key: 'serverAuthoritative', label: 'Server Authority', category: 'Network', value: true, type: 'bool', desc: 'Client prediction hooks for local testing' },
  { key: 'showPerfStats', label: 'Show Performance Stats', category: 'Diagnostics', value: false, type: 'bool' },
];

// Transient modal view state preserved across WASM re-renders of the same modal.
const viewState = {
  lastModal: '',
  studioCat: STUDIO_SETTINGS_CATS[0] as string,
  gameCategoryId: 'basic_info' as GameSettingsCategoryId,
  search: '',
  selectedGameId: 0,
  selectedRecent: '',
  insertIndex: 0,
  insertTab: 'objects' as 'objects' | 'recommended',
  insertRecommendedOnly: false,
  capturingShortcutAction: '' as string,
  modalCleanup: null as (() => void) | null,
  previousFocus: null as HTMLElement | null,
  publishName: '',
  publishDesc: '',
  publishCreator: '',
  publishGenre: 'N/A',
  publishPlayability: 'Public' as PlayabilityMode,
  publishMode: 'create' as 'create' | 'overwrite',
  publishTeamCreate: false,
  publishSelectedTargetId: null as string | null,
  publishDevices: {
    Computer: true,
    Phone: true,
    Tablet: true,
    Console: false,
    VR: false,
  } as Record<PlayableDeviceId, boolean>,
  activePluginDialog: null as StudioDialogHandle | null,
  alignAxis: 'X' as 'X' | 'Y' | 'Z',
  alignMode: 'Center' as 'Min' | 'Center' | 'Max',
  escapeInstalled: false,
  lastDispatch: null as StudioUiEventFn | null,
};

function el<K extends keyof HTMLElementTagNameMap>(
  tag: K,
  className?: string,
  text?: string,
): HTMLElementTagNameMap[K] {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function closeModal(dispatchEvent: StudioUiEventFn): void {
  dispatchEvent(14, 0, '');
}

function closeContextMenu(dispatchEvent: StudioUiEventFn): void {
  dispatchEvent(15, 0, '');
}

function ensureEscapeListener(dispatchEvent: StudioUiEventFn): void {
  viewState.lastDispatch = dispatchEvent;
  if (viewState.escapeInstalled) return;
  viewState.escapeInstalled = true;
  document.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.isComposing || ev.keyCode === 229) return;
    if (ev.key !== 'Escape' || !viewState.lastDispatch) return;
    const tbTooltip = document.querySelector('.st-tb-tooltip.is-open') as HTMLElement | null;
    if (tbTooltip) {
      tbTooltip.classList.remove('is-open');
      tbTooltip.setAttribute('aria-hidden', 'true');
    }
    const modalRoot = document.querySelector('.st-modal-backdrop, .st-popover-backdrop') as HTMLElement | null;
    const ctxRoot = document.querySelector('.st-ctx-menu:not(.st-tb-cat-menu)') as HTMLElement | null;
    if (ctxRoot && !ctxRoot.hidden) {
      ev.preventDefault();
      closeContextMenu(viewState.lastDispatch);
      return;
    }
    if (modalRoot && !modalRoot.hidden) {
      if (viewState.capturingShortcutAction) return;
      ev.preventDefault();
      closeModal(viewState.lastDispatch);
    }
  });
}

function asBool(v: unknown): boolean {
  if (typeof v === 'boolean') return v;
  if (typeof v === 'number') return v !== 0;
  if (typeof v === 'string') {
    const s = v.trim().toLowerCase();
    return s === 'true' || s === '1' || s === 'yes' || s === 'on';
  }
  return false;
}

function inferSettingType(item: StudioSettingItem): 'bool' | 'number' | 'select' | 'string' {
  const raw = (item.type || '').trim().toLowerCase();
  if (raw === 'number' || raw === 'int' || raw === 'float' || raw === 'double') return 'number';
  if (raw === 'select' || raw === 'enum') return 'select';
  if (raw === 'string' || raw === 'text') return 'string';
  if (raw === 'bool' || raw === 'boolean') return 'bool';
  if (item.options && item.options.length > 0) return 'select';
  if (typeof item.value === 'number') return 'number';
  if (typeof item.value === 'boolean') return 'bool';
  if (typeof item.value === 'string') {
    const s = item.value.trim().toLowerCase();
    if (s === 'true' || s === 'false') return 'bool';
    if (s !== '' && !Number.isNaN(Number(s))) return 'number';
    return 'string';
  }
  return 'bool';
}

function resolveStudioSettingCategory(key: string, rawCategory?: string): string {
  if (rawCategory && STUDIO_SETTINGS_CAT_SET.has(rawCategory)) return rawCategory;
  if (rawCategory && STUDIO_SETTING_CATEGORY_ALIAS[rawCategory]) {
    return STUDIO_SETTING_CATEGORY_ALIAS[rawCategory];
  }
  return STUDIO_SETTING_CATEGORY_MAP[key] || 'Studio';
}

function normalizeBetaFeatures(
  state: StudioModalState,
): Array<StudioSettingItem & { idx: number; inputType: 'bool'; isBeta: true }> {
  const raw = state.betaFeatures;
  if (Array.isArray(raw) && raw.length > 0) {
    return raw.map((item, idx) => {
      const key = item.key || item.name || `beta_${idx}`;
      const enabled = item.enabled !== undefined ? asBool(item.enabled) : asBool(item.value);
      return {
        idx: 100 + idx,
        key,
        label: item.label || item.name || item.key || `Beta Feature ${idx + 1}`,
        category: 'Beta Features',
        value: enabled,
        enabled,
        type: 'bool',
        inputType: 'bool',
        desc: item.desc,
        isBeta: true,
      };
    });
  }
  if (raw && typeof raw === 'object') {
    return Object.entries(raw as Record<string, unknown>).map(([key, val], idx) => {
      const enabled = asBool(val);
      return {
        idx: 100 + idx,
        key,
        label: key,
        category: 'Beta Features',
        value: enabled,
        enabled,
        type: 'bool',
        inputType: 'bool',
        isBeta: true,
      };
    });
  }
  return [];
}

function extractSettingsOverrideMap(
  raw: StudioSettingItem[] | Record<string, unknown> | undefined,
): Record<string, boolean | string | number> {
  const out: Record<string, boolean | string | number> = {};
  if (!raw) return out;
  if (Array.isArray(raw)) {
    for (const item of raw) {
      const k = item.key || item.name;
      if (!k) continue;
      if (item.value !== undefined) out[k] = item.value;
      else if (item.enabled !== undefined) out[k] = item.enabled;
    }
    return out;
  }
  if (typeof raw === 'object') {
    for (const [k, v] of Object.entries(raw)) {
      if (typeof v === 'boolean' || typeof v === 'string' || typeof v === 'number') {
        out[k] = v;
      }
    }
  }
  return out;
}

function normalizeStudioSettings(state: StudioModalState): Array<StudioSettingItem & { idx: number; inputType: 'bool' | 'number' | 'select' | 'string' }> {
  const raw = state.studioSettings ?? state.settings;
  const overrides = state.studioSettings && state.settings ? extractSettingsOverrideMap(state.settings) : {};
  const betas = normalizeBetaFeatures(state);
  if (Array.isArray(raw) && raw.length > 0) {
    const base = raw.map((item, idx) => {
      const key = item.key || item.name || `setting_${idx}`;
      const hasOverride = Object.prototype.hasOwnProperty.call(overrides, key);
      const val = hasOverride
        ? overrides[key]
        : item.value !== undefined
          ? item.value
          : Boolean(item.enabled);
      const inputType = inferSettingType({ ...item, value: val });
      const category = resolveStudioSettingCategory(key, item.category);
      return {
        idx,
        key,
        label: item.label || item.name || item.key || `Setting ${idx + 1}`,
        category,
        value: val,
        enabled: hasOverride ? asBool(val) : item.enabled !== undefined ? asBool(item.enabled) : asBool(val),
        type: inputType,
        inputType,
        options: item.options,
        desc: item.desc,
      };
    });
    return [...base, ...betas];
  }
  if (raw && typeof raw === 'object') {
    const rec = { ...(raw as Record<string, unknown>), ...overrides };
    const base = DEFAULT_STUDIO_SETTINGS.map((def, idx) => {
      const k = def.key || `setting_${idx}`;
      const v = k in rec ? rec[k] : def.value;
      const inputType = inferSettingType({ ...def, value: v as boolean | string | number });
      return { ...def, idx, inputType, value: v as boolean | string | number, enabled: asBool(v) };
    });
    return [...base, ...betas];
  }
  const base = DEFAULT_STUDIO_SETTINGS.map((def, idx) => ({ ...def, idx, inputType: inferSettingType(def) }));
  return [...base, ...betas];
}

function getGameSetting(state: StudioModalState, key: string, fallback: string): string {
  const raw = state.gameSettings;
  if (raw && !Array.isArray(raw) && typeof raw === 'object') {
    const v = (raw as Record<string, unknown>)[key];
    if (v !== undefined && v !== null) return String(v);
  }
  if (Array.isArray(raw)) {
    const hit = raw.find((r) => r.key === key || r.name === key);
    if (hit && hit.value !== undefined) return String(hit.value);
  }
  return fallback;
}

function createCloseSvg(): SVGSVGElement {
  const ns = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('viewBox', '0 0 10 10');
  svg.setAttribute('width', '10');
  svg.setAttribute('height', '10');
  svg.setAttribute('aria-hidden', 'true');
  const path = document.createElementNS(ns, 'path');
  path.setAttribute('d', 'M1 1 L9 9 M9 1 L1 9');
  path.setAttribute('stroke', 'currentColor');
  path.setAttribute('stroke-width', '1.3');
  path.setAttribute('stroke-linecap', 'round');
  svg.append(path);
  return svg;
}

function styleSectionHeading(node: HTMLElement): HTMLElement {
  node.style.fontSize = '13px';
  node.style.fontWeight = '600';
  node.style.color = 'var(--st-fg)';
  node.style.paddingBottom = '6px';
  node.style.borderBottom = '1px solid var(--st-ribbon-border)';
  return node;
}

function attachDialogContextMenuGuard(root: HTMLElement): void {
  root.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
  });
}

function isDarkStudioTheme(doc?: Document): boolean {
  const d = doc ?? (typeof document !== 'undefined' ? document : null);
  if (!d) return false;
  return d.documentElement.getAttribute('data-studio-theme') === 'dark';
}

function buildDialogShell(
  title: string,
  dispatchEvent: StudioUiEventFn,
  widthPx: number,
  heightPx?: number,
  iconSrc?: string,
): {
  backdrop: HTMLDivElement;
  dialog: HTMLDivElement;
  body: HTMLDivElement;
  footer: HTMLDivElement;
} {
  const backdrop = el('div', 'st-modal-backdrop');
  attachDialogContextMenuGuard(backdrop);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) closeModal(dispatchEvent);
  });

  const dialog = el('div', 'st-modal');
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.setAttribute('aria-label', title);
  dialog.style.width = `${widthPx}px`;
  dialog.style.maxWidth = 'calc(100vw - 24px)';
  dialog.style.borderRadius = '2px';
  if (heightPx) {
    dialog.style.height = `${heightPx}px`;
    dialog.style.maxHeight = 'calc(100vh - 24px)';
  }

  const header = el('div', 'st-modal-header');
  header.style.flex = '0 0 30px';
  header.style.height = '30px';
  header.style.padding = '0 4px 0 10px';

  const titleEl = el('div', 'st-modal-title');
  titleEl.style.display = 'inline-flex';
  titleEl.style.alignItems = 'center';
  titleEl.style.gap = '6px';
  titleEl.style.fontSize = '12px';
  titleEl.style.fontWeight = '600';
  if (iconSrc) {
    const ico = document.createElement('img');
    ico.src = iconSrc;
    ico.alt = '';
    ico.width = 16;
    ico.height = 16;
    ico.style.display = 'block';
    ico.style.flexShrink = '0';
    titleEl.append(ico);
  }
  titleEl.append(document.createTextNode(title));

  const closeBtn = el('button', 'st-modal-close');
  closeBtn.type = 'button';
  closeBtn.title = 'Close (Esc)';
  closeBtn.setAttribute('aria-label', 'Close');
  closeBtn.append(createCloseSvg());
  closeBtn.addEventListener('click', () => closeModal(dispatchEvent));
  header.append(titleEl, closeBtn);

  const body = el('div', 'st-modal-body');
  const footer = el('div', 'st-modal-footer');
  footer.style.flex = '0 0 40px';
  footer.style.height = '40px';
  footer.style.padding = '0 12px';
  dialog.append(header, body, footer);
  backdrop.append(dialog);
  return { backdrop, dialog, body, footer };
}

function isValidAnchorRect(
  r: StudioAnchorRect | DOMRect | null | undefined,
): r is StudioAnchorRect | DOMRect {
  if (!r) return false;
  const w = typeof r.width === 'number' ? r.width : r.right - r.left;
  const h = typeof r.height === 'number' ? r.height : r.bottom - r.top;
  return (
    Number.isFinite(r.left) &&
    Number.isFinite(r.top) &&
    Number.isFinite(r.right) &&
    Number.isFinite(r.bottom) &&
    w > 0 &&
    h > 0
  );
}

function applyAcrylicSurface(node: HTMLElement, dark = isDarkStudioTheme()): void {
  node.style.background = dark
    ? 'var(--st-acrylic-bg, rgba(46, 46, 46, 0.92))'
    : 'var(--st-acrylic-bg, rgba(249, 249, 249, 0.92))';
  node.style.backdropFilter = 'blur(30px) saturate(150%)';
  node.style.setProperty('-webkit-backdrop-filter', 'blur(30px) saturate(150%)');
  node.style.border = dark
    ? '1px solid var(--st-acrylic-border, rgba(255, 255, 255, 0.09))'
    : '1px solid var(--st-acrylic-border, rgba(0, 0, 0, 0.08))';
  node.style.boxShadow = dark
    ? 'var(--st-acrylic-shadow, 0 10px 28px rgba(0, 0, 0, 0.44))'
    : 'var(--st-acrylic-shadow, 0 8px 20px rgba(0, 0, 0, 0.14))';
}

function buildPopoverShell(
  ariaLabel: string,
  popoverClass: string,
  dispatchEvent: StudioUiEventFn,
  widthPx: number,
  maxHeightPx: number,
  opts: StudioModalOpts | undefined,
  defaultPos: { left: number; top: number },
  side: 'below' | 'left' = 'below',
): {
  backdrop: HTMLDivElement;
  popover: HTMLDivElement;
} {
  // Transparent click-outside backdrop with zero screen dim.
  const backdrop = el('div', 'st-popover-backdrop');
  attachDialogContextMenuGuard(backdrop);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) closeModal(dispatchEvent);
  });

  const win = backdrop.ownerDocument?.defaultView || window;
  const popover = el('div', popoverClass);
  popover.setAttribute('role', 'dialog');
  popover.setAttribute('aria-label', ariaLabel);
  popover.style.width = `${widthPx}px`;
  popover.style.maxHeight = `${Math.min(maxHeightPx, Math.max(160, win.innerHeight - 16))}px`;

  const pad = 6;
  const effH = Math.min(maxHeightPx, Math.max(160, win.innerHeight - 16));
  let left = defaultPos.left;
  let top = defaultPos.top;

  if (isValidAnchorRect(opts?.anchorRect)) {
    const r = opts.anchorRect;
    if (side === 'left') {
      left = r.left - widthPx - 4;
      if (left < pad && r.right + 4 + widthPx <= win.innerWidth - pad) {
        left = r.right + 4;
      }
      top = r.top;
    } else {
      left = r.left;
      top = r.bottom + 2;
      if (top + effH > win.innerHeight - pad && r.top - effH - 2 >= pad) {
        top = r.top - effH - 2;
      }
    }
  } else if (
    typeof opts?.cursorX === 'number' &&
    typeof opts?.cursorY === 'number' &&
    Number.isFinite(opts.cursorX) &&
    Number.isFinite(opts.cursorY)
  ) {
    left = opts.cursorX + 4;
    top = opts.cursorY + 4;
  }

  left = Math.max(pad, Math.min(left, win.innerWidth - widthPx - pad));
  top = Math.max(pad, Math.min(top, win.innerHeight - effH - pad));
  popover.style.left = `${Math.round(left)}px`;
  popover.style.top = `${Math.round(top)}px`;
  applyAcrylicSurface(popover);

  popover.addEventListener('mousedown', (ev) => ev.stopPropagation());
  backdrop.append(popover);
  return { backdrop, popover };
}

function bindSearchClearOnEscape(input: HTMLInputElement, onClear: () => void): void {
  input.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Escape' && input.value !== '') {
      ev.preventDefault();
      ev.stopPropagation();
      input.value = '';
      onClear();
    }
  });
}

function makeButton(
  label: string,
  primary: boolean,
  onClick: () => void,
): HTMLButtonElement {
  const b = el('button', primary ? 'st-modal-btn st-modal-btn-primary' : 'st-modal-btn', label);
  b.type = 'button';
  b.addEventListener('click', onClick);
  return b;
}

function renderStudioSettings(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Studio Settings',
    dispatchEvent,
    680,
    480,
    '/studio-icons/file_studiosettings.png',
  );
  const sidebar = el('div', 'st-modal-sidebar');
  sidebar.setAttribute('role', 'tablist');
  sidebar.style.flex = '0 0 172px';
  sidebar.style.width = '172px';
  const content = el('div', 'st-modal-content');
  content.style.padding = '12px 16px';
  const items = normalizeStudioSettings(state);

  for (let i = 0; i < STUDIO_SETTINGS_CATS.length; i++) {
    const cat = STUDIO_SETTINGS_CATS[i];
    const nav = el('button', 'st-modal-nav-item', cat);
    nav.type = 'button';
    nav.setAttribute('role', 'tab');
    const isActive = viewState.studioCat === cat;
    if (isActive) nav.classList.add('is-active');
    nav.style.borderLeft = isActive ? '2px solid var(--st-accent, #2f6fbf)' : '2px solid transparent';
    nav.style.padding = '7px 12px';
    nav.setAttribute('aria-selected', isActive ? 'true' : 'false');
    nav.addEventListener('click', () => {
      viewState.studioCat = cat;
      rerender();
    });
    nav.addEventListener('keydown', (ev: KeyboardEvent) => {
      let nextIdx = -1;
      if (ev.key === 'ArrowDown') nextIdx = (i + 1) % STUDIO_SETTINGS_CATS.length;
      else if (ev.key === 'ArrowUp') nextIdx = (i - 1 + STUDIO_SETTINGS_CATS.length) % STUDIO_SETTINGS_CATS.length;
      else if (ev.key === 'Home') nextIdx = 0;
      else if (ev.key === 'End') nextIdx = STUDIO_SETTINGS_CATS.length - 1;
      if (nextIdx >= 0) {
        ev.preventDefault();
        viewState.studioCat = STUDIO_SETTINGS_CATS[nextIdx];
        rerender();
        const activeTab = document.querySelector('.st-modal-sidebar .st-modal-nav-item.is-active') as HTMLButtonElement | null;
        activeTab?.focus();
      }
    });
    sidebar.append(nav);
  }

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Search settings...';
  search.setAttribute('aria-label', 'Search settings');
  search.value = viewState.search;
  search.style.marginBottom = '10px';
  content.append(search);

  const headingEl = styleSectionHeading(el('div', 'st-modal-section', viewState.studioCat));
  headingEl.setAttribute('aria-live', 'polite');
  const listWrap = el('div');

  const renderRows = (query: string) => {
    const q = query.trim().toLowerCase();
    listWrap.innerHTML = '';

    const shown = q
      ? items.filter(
          (it) =>
            (it.label || '').toLowerCase().includes(q) ||
            (it.key || '').toLowerCase().includes(q) ||
            (it.category || '').toLowerCase().includes(q),
        )
      : items.filter((it) => it.category === viewState.studioCat);
    headingEl.textContent = q
      ? `Search Results (${shown.length} match${shown.length === 1 ? '' : 'es'})`
      : viewState.studioCat;

    if (shown.length === 0) {
      const empty = el('div', 'st-modal-row');
      empty.style.color = 'var(--st-muted)';
      empty.append(el('span', undefined, q ? 'No matching settings.' : 'No settings in this category.'));
      listWrap.append(empty);
      return;
    }

    for (const item of shown) {
      const row = el('div', 'st-modal-row');
      row.style.display = 'grid';
      row.style.gridTemplateColumns = 'minmax(0, 1fr) 210px';
      row.style.alignItems = 'center';
      row.style.gap = '12px';
      row.style.padding = '6px 4px';

      const lblWrap = el('div');
      lblWrap.style.minWidth = '0';
      const ctrlId = `st-setting-${item.idx}`;
      const lbl = el('label', undefined, item.label || item.key || 'Setting');
      lbl.htmlFor = ctrlId;
      lbl.style.fontWeight = '400';
      lbl.style.display = 'block';
      lblWrap.append(lbl);
      if (item.desc) {
        const desc = el('div', undefined, item.desc);
        desc.style.fontSize = '11px';
        desc.style.color = 'var(--st-muted)';
        desc.style.marginTop = '2px';
        lblWrap.append(desc);
      }

      const key = item.key || `setting_${item.idx}`;
      const ctrlWrap = el('div');
      ctrlWrap.style.display = 'flex';
      ctrlWrap.style.alignItems = 'center';
      ctrlWrap.style.justifyContent = 'flex-end';

      if (item.inputType === 'select' && item.options && item.options.length > 0) {
        const sel = el('select', 'st-modal-select');
        sel.id = ctrlId;
        sel.style.width = '100%';
        sel.style.height = '24px';
        for (const opt of item.options) {
          const o = el('option', undefined, opt);
          o.value = opt;
          if (String(item.value) === opt) o.selected = true;
          sel.append(o);
        }
        sel.addEventListener('change', () => {
          dispatchEvent(22, item.idx, `${key}=${sel.value}`);
        });
        ctrlWrap.append(sel);
      } else if (item.inputType === 'number') {
        const inp = el('input', 'st-modal-input');
        inp.id = ctrlId;
        inp.type = 'number';
        inp.step = 'any';
        inp.min = '0';
        inp.style.width = '110px';
        inp.style.height = '24px';
        const fallbackNum = item.value !== undefined && item.value !== null ? String(item.value) : '0';
        inp.value = fallbackNum;
        inp.addEventListener('change', () => {
          const parsed = Number(inp.value);
          if (inp.value.trim() === '' || !Number.isFinite(parsed) || parsed < 0) {
            inp.value = fallbackNum;
            return;
          }
          dispatchEvent(22, item.idx, `${key}=${parsed}`);
        });
        ctrlWrap.append(inp);
      } else if (item.inputType === 'string') {
        const inp = el('input', 'st-modal-input');
        inp.id = ctrlId;
        inp.type = 'text';
        inp.style.width = '100%';
        inp.style.height = '24px';
        inp.value = item.value !== undefined && item.value !== null ? String(item.value) : '';
        inp.addEventListener('change', () => {
          dispatchEvent(22, item.idx, `${key}=${inp.value}`);
        });
        ctrlWrap.append(inp);
      } else {
        const chk = el('input');
        chk.id = ctrlId;
        chk.type = 'checkbox';
        chk.style.width = '15px';
        chk.style.height = '15px';
        chk.style.margin = '0';
        chk.style.cursor = 'pointer';
        chk.checked = asBool(item.value);
        chk.addEventListener('change', () => {
          dispatchEvent(22, item.idx, `${key}=${chk.checked ? '1' : '0'}`);
        });
        ctrlWrap.append(chk);
      }
      row.append(lblWrap, ctrlWrap);
      listWrap.append(row);
    }
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    renderRows(viewState.search);
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    renderRows('');
  });

  renderRows(viewState.search);
  content.append(headingEl, listWrap);
  body.append(sidebar, content);
  footer.append(
    makeButton('Reset All Settings', false, () => {
      for (const def of DEFAULT_STUDIO_SETTINGS) {
        if (!def.key) continue;
        const val = typeof def.value === 'boolean' ? (def.value ? '1' : '0') : String(def.value ?? '');
        dispatchEvent(22, 0, `${def.key}=${val}`);
      }
    }),
    makeButton('Close', true, () => closeModal(dispatchEvent)),
  );
  return backdrop;
}

function renderBetaFeaturesModal(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Beta Features',
    dispatchEvent,
    620,
    460,
    '/studio-icons/file_studiosettings.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.padding = '12px 16px';
  const betas = normalizeBetaFeatures(state);

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Search beta features...';
  search.setAttribute('aria-label', 'Search beta features');
  search.value = viewState.search;
  search.style.marginBottom = '10px';
  content.append(search);

  const headingEl = styleSectionHeading(el('div', 'st-modal-section', `Beta Features (${betas.length})`));
  headingEl.setAttribute('aria-live', 'polite');
  const listWrap = el('div');

  const renderRows = (query: string) => {
    const q = query.trim().toLowerCase();
    listWrap.innerHTML = '';
    const shown = q
      ? betas.filter(
          (b) =>
            (b.label || '').toLowerCase().includes(q) ||
            (b.key || '').toLowerCase().includes(q) ||
            (b.desc || '').toLowerCase().includes(q),
        )
      : betas;
    headingEl.textContent = q
      ? `Beta Features (${shown.length} match${shown.length === 1 ? '' : 'es'})`
      : `Beta Features (${betas.length})`;

    if (shown.length === 0) {
      const empty = el('div', 'st-modal-row', q ? 'No matching beta features.' : 'No beta features available.');
      empty.style.color = 'var(--st-muted)';
      listWrap.append(empty);
      return;
    }

    for (const item of shown) {
      const row = el('div', 'st-modal-row');
      row.style.display = 'flex';
      row.style.alignItems = 'center';
      row.style.justifyContent = 'space-between';
      row.style.gap = '12px';
      row.style.padding = '6px 4px';

      const ctrlId = `st-beta-${item.idx}`;
      const lblWrap = el('div');
      lblWrap.style.minWidth = '0';
      const lbl = el('label', undefined, item.label || item.key || 'Beta Feature');
      lbl.htmlFor = ctrlId;
      lbl.style.display = 'block';
      lblWrap.append(lbl);
      if (item.desc) {
        const desc = el('div', undefined, item.desc);
        desc.style.fontSize = '11px';
        desc.style.color = 'var(--st-muted)';
        lblWrap.append(desc);
      }

      const chk = el('input');
      chk.id = ctrlId;
      chk.type = 'checkbox';
      chk.checked = asBool(item.value);
      chk.style.width = '15px';
      chk.style.height = '15px';
      chk.style.margin = '0';
      chk.style.cursor = 'pointer';
      const key = item.key || `beta_${item.idx}`;
      chk.addEventListener('change', () => {
        dispatchEvent(22, item.idx, `${key}=${chk.checked ? '1' : '0'}`);
      });

      row.append(lblWrap, chk);
      listWrap.append(row);
    }
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    renderRows(viewState.search);
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    renderRows('');
  });

  renderRows(viewState.search);
  content.append(headingEl, listWrap);
  body.append(content);
  footer.append(makeButton('Save', true, () => closeModal(dispatchEvent)));
  return backdrop;
}

const FAST_FLAGS_STORAGE_KEY = 'rbx-studio-fast-flags-v1';

interface FastFlagEntry {
  name: string;
  value: string;
}

const DEFAULT_FAST_FLAGS: readonly FastFlagEntry[] = [
  { name: 'FFlagDebugStudioAllowFlagEditor', value: 'True' },
  { name: 'FFlagStudioUnifiedPublishAction', value: 'True' },
  { name: 'FFlagDevAssetExport', value: 'True' },
  { name: 'FFlagEnableAudioActivityMonitorCpp', value: 'True' },
  { name: 'FFlagStudioEnableTerrainPalette4', value: 'True' },
  { name: 'FFlagStudioRaiseAssistantVisibility', value: 'True' },
  { name: 'DFFlagDebugRenderForceTechnologyVoxel', value: 'False' },
  { name: 'FIntTaskSchedulerThreadMin', value: '3' },
];

function readFastFlagOverrides(): Record<string, string> {
  if (typeof window === 'undefined') return {};
  try {
    const raw = window.localStorage.getItem(FAST_FLAGS_STORAGE_KEY);
    if (!raw) return {};
    const parsed = JSON.parse(raw);
    if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) return {};
    const out: Record<string, string> = {};
    for (const [k, v] of Object.entries(parsed)) {
      if (typeof v === 'string') out[k] = v;
    }
    return out;
  } catch {
    return {};
  }
}

function writeFastFlagOverrides(map: Record<string, string>): void {
  try {
    window.localStorage.setItem(FAST_FLAGS_STORAGE_KEY, JSON.stringify(map));
  } catch {
    // ignore storage quota errors
  }
}

function renderFastFlagsModal(
  dispatchEvent: StudioUiEventFn,
  rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Fast Flag Editor',
    dispatchEvent,
    640,
    480,
    '/studio-icons/file_studiosettings.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.padding = '12px 16px';
  content.style.display = 'flex';
  content.style.flexDirection = 'column';
  content.style.gap = '8px';

  const overrides = readFastFlagOverrides();

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Filter FastFlags (FFlag / DFFlag / FInt)...';
  search.setAttribute('aria-label', 'Filter FastFlags');
  search.value = viewState.search;
  content.append(search);

  const addBar = el('div');
  addBar.style.display = 'flex';
  addBar.style.gap = '6px';
  const nameInp = el('input', 'st-modal-input');
  nameInp.type = 'text';
  nameInp.placeholder = 'FFlagName...';
  nameInp.setAttribute('aria-label', 'New FastFlag name');
  nameInp.style.flex = '1';
  const valInp = el('input', 'st-modal-input');
  valInp.type = 'text';
  valInp.placeholder = 'True / False / value';
  valInp.setAttribute('aria-label', 'New FastFlag value');
  valInp.style.width = '140px';
  const doAddFlag = () => {
    const k = nameInp.value.trim();
    const v = valInp.value.trim();
    if (!k || !v) return;
    if (!/^(D?FFlag|S?FFlag|D?FInt|S?FInt|D?FString|S?FString|D?FLog|S?FLog)[A-Za-z0-9_]+$/.test(k)) {
      flagStatus.textContent = 'Invalid flag name (expected FFlag/DFFlag/FInt/FString/FLog prefix).';
      flagStatus.style.color = '#d97706';
      return;
    }
    overrides[k] = v;
    writeFastFlagOverrides(overrides);
    nameInp.value = '';
    valInp.value = '';
    flagStatus.textContent = `Set ${k} = ${v}`;
    flagStatus.style.color = 'var(--st-muted)';
    renderList(viewState.search);
  };
  const onAddKeydown = (ev: KeyboardEvent) => {
    if (ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Enter') {
      ev.preventDefault();
      doAddFlag();
    }
  };
  nameInp.addEventListener('keydown', onAddKeydown);
  valInp.addEventListener('keydown', onAddKeydown);
  addBar.append(nameInp, valInp, makeButton('Set Flag', false, doAddFlag));
  content.append(addBar);

  const flagStatus = el('div');
  flagStatus.setAttribute('role', 'status');
  flagStatus.setAttribute('aria-live', 'polite');
  flagStatus.style.fontSize = '11px';
  flagStatus.style.color = 'var(--st-muted)';
  flagStatus.textContent = `${Object.keys(overrides).length} override(s) saved`;
  content.append(flagStatus);

  const listWrap = el('div', 'st-modal-list');
  const renderList = (query: string) => {
    const q = query.trim().toLowerCase();
    listWrap.innerHTML = '';
    const merged = new Map<string, string>();
    for (const f of DEFAULT_FAST_FLAGS) merged.set(f.name, f.value);
    for (const [k, v] of Object.entries(overrides)) merged.set(k, v);
    const entries = [...merged.entries()].filter(
      ([k, v]) => !q || k.toLowerCase().includes(q) || v.toLowerCase().includes(q),
    );
    if (entries.length === 0) {
      const empty = el('div', 'st-modal-row', 'No matching FastFlags.');
      empty.style.color = 'var(--st-muted)';
      listWrap.append(empty);
      return;
    }
    for (const [name, value] of entries) {
      const row = el('div', 'st-modal-row');
      row.style.display = 'grid';
      row.style.gridTemplateColumns = 'minmax(0, 1fr) 140px';
      row.style.alignItems = 'center';
      row.style.gap = '10px';
      row.style.padding = '5px 4px';
      const lbl = el('span', undefined, name);
      lbl.style.fontFamily = 'monospace';
      lbl.style.fontSize = '11.5px';
      lbl.style.overflow = 'hidden';
      lbl.style.textOverflow = 'ellipsis';
      const inp = el('input', 'st-modal-input');
      inp.type = 'text';
      inp.value = value;
      inp.setAttribute('aria-label', `Value for ${name}`);
      inp.style.height = '24px';
      inp.addEventListener('change', () => {
        const nextVal = inp.value.trim();
        if (nextVal === '') {
          delete overrides[name];
          writeFastFlagOverrides(overrides);
          flagStatus.textContent = `Cleared override for ${name}`;
          renderList(viewState.search);
          return;
        }
        overrides[name] = nextVal;
        writeFastFlagOverrides(overrides);
        flagStatus.textContent = `Updated ${name} = ${nextVal}`;
      });
      row.append(lbl, inp);
      listWrap.append(row);
    }
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    renderList(viewState.search);
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    renderList('');
  });

  renderList(viewState.search);
  content.append(listWrap);
  body.append(content);
  footer.append(
    makeButton('Reset Overrides', false, () => {
      for (const k of Object.keys(overrides)) delete overrides[k];
      writeFastFlagOverrides(overrides);
      rerender();
    }),
    makeButton('Close', true, () => closeModal(dispatchEvent)),
  );
  return backdrop;
}

function renderExportPlaceModal(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Export Place',
    dispatchEvent,
    460,
    250,
    '/studio-icons/file_saveas.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.padding = '14px 16px';
  content.style.display = 'flex';
  content.style.flexDirection = 'column';
  content.style.gap = '10px';

  const titleSlug = (state.placeTitle || 'UntitledPlace').replace(/[^a-zA-Z0-9_-]+/g, '_');
  const formatSel = el('select', 'st-modal-select');
  formatSel.setAttribute('aria-label', 'Export format');
  const formats: ReadonlyArray<{ id: string; label: string }> = [
    { id: 'rbxlx', label: 'Roblox XML Place File (*.rbxlx)' },
    { id: 'obj', label: 'Wavefront 3D Object (*.obj)' },
    { id: 'gltf', label: 'glTF 2.0 Scene (*.gltf)' },
  ];
  for (const f of formats) {
    const o = el('option', undefined, f.label);
    o.value = f.id;
    formatSel.append(o);
  }

  const nameInput = el('input', 'st-modal-input');
  nameInput.type = 'text';
  nameInput.value = `${titleSlug}.rbxlx`;
  nameInput.setAttribute('aria-label', 'Export filename');

  formatSel.addEventListener('change', () => {
    const base = nameInput.value.replace(/\.(rbxlx|obj|gltf)$/i, '') || titleSlug;
    nameInput.value = `${base}.${formatSel.value}`;
  });

  const fmtRow = el('div', 'st-modal-row');
  fmtRow.append(el('span', undefined, 'Format'), formatSel);
  const fileRow = el('div', 'st-modal-row');
  fileRow.append(el('span', undefined, 'File Name'), nameInput);
  content.append(fmtRow, fileRow);
  body.append(content);

  const doExport = () => {
    const fmt = formatSel.value;
    const rawName = nameInput.value.trim() || `${titleSlug}.${fmt}`;
    const ext = `.${fmt}`;
    const filename = rawName.toLowerCase().endsWith(ext) ? rawName : `${rawName}${ext}`;
    if (fmt === 'rbxlx' && opts?.onSaveFile) {
      opts.onSaveFile();
    } else {
      window.dispatchEvent(
        new CustomEvent('rbx-studio-action', {
          detail: { type: 'export_place', format: fmt, filename },
        }),
      );
    }
    dispatchEvent(26, 0, `export:${filename}`);
    closeModal(dispatchEvent);
  };
  nameInput.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Enter') {
      ev.preventDefault();
      doExport();
    }
  });

  footer.append(
    makeButton('Cancel', false, () => closeModal(dispatchEvent)),
    makeButton('Export', true, doExport),
  );
  return backdrop;
}

function normalizePlayability(raw: string): PlayabilityMode {
  const s = raw.trim().toLowerCase();
  if (s === 'public') return 'Public';
  if (s === 'friends') return 'Friends';
  return 'Private';
}

function normalizeAvatarType(raw: string): AvatarTypeMode {
  const s = raw.trim().toLowerCase();
  if (s === 'r6') return 'R6';
  if (s === 'player choice' || s === 'playerchoice') return 'PlayerChoice';
  return 'R15';
}

function normalizeAvatarCollision(raw: string): AvatarCollisionMode {
  const s = raw.trim().toLowerCase();
  if (s === 'inner box' || s === 'innerbox') return 'InnerBox';
  return 'OuterBox';
}

function normalizeAvatarAnimation(raw: string): AvatarAnimationMode {
  const s = raw.trim().toLowerCase();
  if (s === 'player choice' || s === 'playerchoice') return 'PlayerChoice';
  return 'Standard';
}

function renderGameSettings(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  _rerender: () => void,
): HTMLElement {
  const backdrop = el('div', 'st-modal-backdrop');
  attachDialogContextMenuGuard(backdrop);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) closeModal(dispatchEvent);
  });

  const dialog = el('div', 'st-modal');
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.setAttribute('aria-label', 'Game Settings');
  dialog.style.width = '820px';
  dialog.style.maxWidth = 'calc(100vw - 24px)';
  dialog.style.height = '600px';
  dialog.style.maxHeight = 'calc(100vh - 24px)';
  dialog.style.padding = '0';
  dialog.style.borderRadius = '2px';
  dialog.style.overflow = 'hidden';

  const presetRaw = getGameSetting(state, 'worldPreset', 'classic').trim().toLowerCase();
  const worldPreset: WorldPresetId | null =
    presetRaw === 'classic' || presetRaw === 'realistic' || presetRaw === 'action'
      ? presetRaw
      : null;

  const gsState: GameSettingsState = {
    activeCategory: viewState.gameCategoryId,
    title: 'Game Settings',
    basicInfo: {
      name: getGameSetting(state, 'name', state.placeTitle || 'Untitled Place'),
      description: getGameSetting(state, 'description', ''),
      creator: getGameSetting(state, 'creator', state.user || 'Me'),
      genre: getGameSetting(state, 'genre', 'N/A'),
      playableDevices: {
        Computer: asBool(getGameSetting(state, 'deviceComputer', '1')),
        Phone: asBool(getGameSetting(state, 'devicePhone', '1')),
        Tablet: asBool(getGameSetting(state, 'deviceTablet', '1')),
        Console: asBool(getGameSetting(state, 'deviceConsole', '0')),
        VR: asBool(getGameSetting(state, 'deviceVR', '0')),
      },
    },
    permissions: {
      playability: normalizePlayability(getGameSetting(state, 'playability', 'Private')),
      collaborators: [],
    },
    monetization: {
      paidAccessEnabled: asBool(getGameSetting(state, 'paidAccessEnabled', '0')),
      paidAccessPrice: Number(getGameSetting(state, 'paidAccessPrice', '25')) || 25,
      privateServersEnabled: asBool(
        getGameSetting(
          state,
          'allowPrivateServers',
          getGameSetting(state, 'privateServersEnabled', '1'),
        ),
      ),
      privateServerPrice: Number(getGameSetting(state, 'privateServerPrice', '100')) || 100,
      subscriptionsEnabled: asBool(getGameSetting(state, 'subscriptionsEnabled', '0')),
    },
    security: {
      allowHttpRequests: asBool(getGameSetting(state, 'httpEnabled', '0')),
      enableStudioAccessToApiServices: asBool(getGameSetting(state, 'apiAccess', '1')),
      allowThirdPartySales: asBool(getGameSetting(state, 'thirdPartySales', '0')),
      allowThirdPartyTeleports: asBool(getGameSetting(state, 'thirdPartyTeleports', '0')),
    },
    places: [
      {
        id: String(state.games?.[0]?.placeId || 0),
        name: state.placeTitle || 'Start Place',
        isStartPlace: true,
        maxPlayers: Number(getGameSetting(state, 'maxPlayers', '50')) || 50,
      },
    ],
    localization: {
      sourceLocale: getGameSetting(state, 'sourceLocale', 'en-us'),
      autoTextCapture: asBool(getGameSetting(state, 'autoTextCapture', '0')),
      autoTranslate: asBool(getGameSetting(state, 'autoTranslate', '0')),
    },
    avatar: {
      avatarType: normalizeAvatarType(getGameSetting(state, 'avatarType', 'R15')),
      animation: normalizeAvatarAnimation(getGameSetting(state, 'avatarAnimation', 'Standard')),
      collision: normalizeAvatarCollision(getGameSetting(state, 'avatarCollision', 'OuterBox')),
      scale: { height: 100, width: 100, head: 100, bodyType: 0, proportions: 0 },
    },
    world: {
      preset: worldPreset,
      gravity: Number(getGameSetting(state, 'gravity', '196.2')) || 196.2,
      useJumpPower: asBool(getGameSetting(state, 'useJumpPower', '1')),
      jumpHeight: Number(getGameSetting(state, 'jumpHeight', '7.2')) || 7.2,
      jumpPower: Number(getGameSetting(state, 'jumpPower', '50')) || 50,
      walkSpeed: Number(getGameSetting(state, 'walkSpeed', '16')) || 16,
      maxSlopeAngle: Number(getGameSetting(state, 'maxSlopeAngle', '89')) || 89,
    },
    other: {
      allowCopying: asBool(getGameSetting(state, 'allowCopying', '0')),
      collaborativeEditing: asBool(
        getGameSetting(
          state,
          'teamCreateEnabled',
          getGameSetting(state, 'collaborativeEditing', '0'),
        ),
      ),
      draftsMode: asBool(getGameSetting(state, 'draftsMode', '0')),
    },
  };

  viewState.activePluginDialog = renderGameSettingsDialog(dialog, gsState, {
    iconSrc: '/studio-icons/file_gamesettings.png',
    onClose: () => closeModal(dispatchEvent),
    onSelectCategory: (cat) => {
      viewState.gameCategoryId = cat;
    },
    onApplyWorldPreset: (preset) => {
      dispatchEvent(23, 0, `gravity=${preset.gravity}`);
      dispatchEvent(23, 0, `jumpHeight=${preset.jumpHeight}`);
      dispatchEvent(23, 0, `jumpPower=${preset.jumpPower}`);
      dispatchEvent(23, 0, `walkSpeed=${preset.walkSpeed}`);
      dispatchEvent(23, 0, `maxSlopeAngle=${preset.maxSlopeAngle}`);
    },
    onSave: (next) => {
      dispatchEvent(23, 0, `name=${next.basicInfo.name}`);
      dispatchEvent(23, 0, `description=${next.basicInfo.description}`);
      dispatchEvent(23, 0, `genre=${next.basicInfo.genre}`);
      dispatchEvent(23, 0, `playability=${next.permissions.playability}`);
      dispatchEvent(23, 0, `allowCopying=${next.other.allowCopying ? '1' : '0'}`);
      dispatchEvent(23, 0, `apiAccess=${next.security.enableStudioAccessToApiServices ? '1' : '0'}`);
      dispatchEvent(23, 0, `thirdPartySales=${next.security.allowThirdPartySales ? '1' : '0'}`);
      dispatchEvent(23, 0, `thirdPartyTeleports=${next.security.allowThirdPartyTeleports ? '1' : '0'}`);
      dispatchEvent(23, 0, `httpEnabled=${next.security.allowHttpRequests ? '1' : '0'}`);
      dispatchEvent(23, 0, `avatarType=${next.avatar.avatarType}`);
      dispatchEvent(23, 0, `avatarCollision=${next.avatar.collision}`);
      dispatchEvent(23, 0, `avatarAnimation=${next.avatar.animation}`);
      dispatchEvent(23, 0, `gravity=${next.world.gravity}`);
      dispatchEvent(23, 0, `jumpHeight=${next.world.jumpHeight}`);
      dispatchEvent(23, 0, `jumpPower=${next.world.jumpPower}`);
      dispatchEvent(23, 0, `walkSpeed=${next.world.walkSpeed}`);
      dispatchEvent(23, 0, `maxSlopeAngle=${next.world.maxSlopeAngle}`);
      dispatchEvent(23, 0, `maxPlayers=${next.places[0]?.maxPlayers ?? 50}`);
      dispatchEvent(23, 0, `allowPrivateServers=${next.monetization.privateServersEnabled ? '1' : '0'}`);
      dispatchEvent(23, 0, `teamCreateEnabled=${next.other.collaborativeEditing ? '1' : '0'}`);
      dispatchEvent(23, 0, `useJumpPower=${next.world.useJumpPower ? '1' : '0'}`);
      dispatchEvent(26, 0, 'game_settings_saved');
      closeModal(dispatchEvent);
    },
    onCancel: () => closeModal(dispatchEvent),
  });

  backdrop.append(dialog);
  return backdrop;
}

function renderPublishModal(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const backdrop = el('div', 'st-modal-backdrop');
  attachDialogContextMenuGuard(backdrop);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) closeModal(dispatchEvent);
  });

  const dialog = el('div', 'st-modal');
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.setAttribute('aria-label', 'Publish Place As');
  dialog.style.width = '640px';
  dialog.style.maxWidth = 'calc(100vw - 24px)';
  dialog.style.height = '560px';
  dialog.style.maxHeight = 'calc(100vh - 24px)';
  dialog.style.padding = '0';
  dialog.style.borderRadius = '2px';
  dialog.style.overflow = 'hidden';

  if (!viewState.publishName) viewState.publishName = state.placeTitle || 'Untitled Place';
  if (!viewState.publishCreator) viewState.publishCreator = state.user || 'Me';

  const pubGenre = (STUDIO_GENRES as readonly string[]).includes(viewState.publishGenre)
    ? viewState.publishGenre
    : 'N/A';

  const pubState: PublishPlaceAsState = {
    mode: viewState.publishMode,
    name: viewState.publishName,
    description: viewState.publishDesc,
    creator: viewState.publishCreator,
    creators: [viewState.publishCreator],
    genre: pubGenre,
    genres: [...STUDIO_GENRES],
    playableDevices: { ...viewState.publishDevices },
    teamCreate: viewState.publishTeamCreate,
    playability: viewState.publishPlayability,
    existingPlaces: (state.games || []).map((g) => ({
      id: String(g.placeId),
      name: g.name,
      creator: state.user || 'Me',
    })),
    selectedTargetId: viewState.publishSelectedTargetId,
  };

  const publishHandle = renderPublishPlaceAsDialog(dialog, pubState, {
    iconSrc: '/studio-icons/file_publishas.png',
    onClose: () => closeModal(dispatchEvent),
    onModeChange: (mode) => {
      viewState.publishMode = mode;
    },
    onChange: (next) => {
      viewState.publishName = next.name;
      viewState.publishDesc = next.description;
      viewState.publishCreator = next.creator;
      viewState.publishGenre = next.genre;
      viewState.publishTeamCreate = next.teamCreate;
      if (next.playability) viewState.publishPlayability = next.playability;
      viewState.publishDevices = { ...next.playableDevices };
      viewState.publishSelectedTargetId = next.selectedTargetId ?? null;
    },
    onCreate: (next) => {
      dispatchEvent(23, 0, `name=${next.name}`);
      dispatchEvent(23, 0, `description=${next.description}`);
      dispatchEvent(23, 0, `genre=${next.genre}`);
      dispatchEvent(23, 0, `playability=${next.playability ?? 'Public'}`);
      dispatchEvent(23, 0, `teamCreateEnabled=${next.teamCreate ? '1' : '0'}`);
      dispatchEvent(26, 0, `publish:${next.name}`);
      void uploadPlaceToRoblox({ name: next.name, description: next.description }).then((res) => {
        if (res.ok && typeof window !== 'undefined') {
          window.dispatchEvent(
            new CustomEvent('rbx-studio-action', {
              detail: { type: 'place_published', assetId: res.assetId, name: next.name },
            }),
          );
        }
      });
      closeModal(dispatchEvent);
    },
    onOverwrite: (next, targetId) => {
      const numericId = Number(targetId) || 0;
      dispatchEvent(23, 0, `name=${next.name}`);
      dispatchEvent(6, numericId, next.name);
      dispatchEvent(26, 0, `publish:${next.name}`);
      void uploadPlaceToRoblox({
        assetId: numericId,
        name: next.name,
        description: next.description,
      }).then((res) => {
        if (res.ok && typeof window !== 'undefined') {
          window.dispatchEvent(
            new CustomEvent('rbx-studio-action', {
              detail: { type: 'place_published', assetId: res.assetId, name: next.name },
            }),
          );
        }
      });
      closeModal(dispatchEvent);
    },
    onSaveToFile: opts?.onSaveFile
      ? () => {
          opts.onSaveFile?.();
          closeModal(dispatchEvent);
        }
      : undefined,
    onCancel: () => closeModal(dispatchEvent),
  });
  viewState.activePluginDialog = publishHandle;

  let pubDisposed = false;
  const pubAc = typeof AbortController === 'function' ? new AbortController() : null;
  viewState.modalCleanup = () => {
    pubDisposed = true;
    pubAc?.abort();
  };
  void fetchPublishableUniverses({ signal: pubAc?.signal }).then((loaded) => {
    if (pubDisposed || loaded.length === 0) return;
    const merged = new Map<string, { id: string; name: string; creator: string }>();
    for (const p of pubState.existingPlaces) merged.set(p.id, p);
    for (const u of loaded) {
      const id = String(u.placeId);
      if (!merged.has(id)) {
        merged.set(id, { id, name: u.name, creator: u.creator || state.user || 'Me' });
      }
    }
    publishHandle.update({ existingPlaces: [...merged.values()] });
  });

  backdrop.append(dialog);
  return backdrop;
}

function renderOpenFromRoblox(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  _rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Open from Roblox',
    dispatchEvent,
    638,
    410,
    '/studio-icons/file_openroblox.png',
  );
  const content = el('div', 'st-modal-content');

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Search My Games and Recent...';
  search.value = viewState.search;
  content.append(search);

  const gamesHeading = styleSectionHeading(el('div', 'st-modal-section', 'My Games'));
  const list = el('div', 'st-modal-list');

  const doOpenSelected = () => {
    if (viewState.selectedGameId > 0) {
      dispatchEvent(6, viewState.selectedGameId, '');
      closeModal(dispatchEvent);
    } else if (viewState.selectedRecent) {
      dispatchEvent(6, 0, viewState.selectedRecent);
      closeModal(dispatchEvent);
    }
  };

  const openBtn = makeButton('Open', true, doOpenSelected);
  const syncOpenBtn = () => {
    const visibleHasGame =
      viewState.selectedGameId > 0 &&
      visibleEntries.some((e) => e.kind === 'game' && e.placeId === viewState.selectedGameId);
    const visibleHasRecent =
      Boolean(viewState.selectedRecent) &&
      visibleEntries.some((e) => e.kind === 'recent' && e.name === viewState.selectedRecent);
    if (!visibleHasGame && viewState.selectedGameId > 0) viewState.selectedGameId = 0;
    if (!visibleHasRecent && viewState.selectedRecent) viewState.selectedRecent = '';
    openBtn.disabled = !(visibleHasGame || visibleHasRecent);
  };

  type OpenEntry = { kind: 'game'; placeId: number; name: string } | { kind: 'recent'; name: string };
  let visibleEntries: OpenEntry[] = [];
  let remoteGames: StudioGameItem[] = [];
  const mergeGames = (): StudioGameItem[] => {
    const byId = new Map<number, StudioGameItem>();
    for (const g of state.games || []) byId.set(g.placeId, g);
    for (const g of remoteGames) {
      if (!byId.has(g.placeId)) byId.set(g.placeId, g);
    }
    return [...byId.values()];
  };

  const populateList = () => {
    const q = viewState.search.trim().toLowerCase();
    const games = mergeGames().filter((g) => !q || g.name.toLowerCase().includes(q) || (g.desc || '').toLowerCase().includes(q));
    const recent = (state.recent || []).filter((r) => !q || r.toLowerCase().includes(q));
    gamesHeading.hidden = games.length === 0;
    list.innerHTML = '';
    visibleEntries = [];

    for (const g of games) {
      visibleEntries.push({ kind: 'game', placeId: g.placeId, name: g.name });
      const item = el('button', 'st-modal-list-item');
      item.type = 'button';
      item.style.display = 'flex';
      item.style.alignItems = 'center';
      item.style.justifyContent = 'space-between';
      item.style.gap = '8px';
      const nameSpan = el('span', undefined, g.name);
      nameSpan.style.overflow = 'hidden';
      nameSpan.style.textOverflow = 'ellipsis';
      nameSpan.style.whiteSpace = 'nowrap';
      item.append(nameSpan);
      const metaText = g.creator ? `by ${g.creator} · #${g.placeId}` : `#${g.placeId}`;
      const metaSpan = el('span', undefined, metaText);
      metaSpan.style.fontSize = '11px';
      metaSpan.style.color = 'var(--st-muted)';
      metaSpan.style.flexShrink = '0';
      item.append(metaSpan);
      if (viewState.selectedGameId === g.placeId) item.classList.add('is-selected');
      item.title = g.desc ? `${g.desc} (PlaceId: ${g.placeId})` : `PlaceId: ${g.placeId}`;
      item.addEventListener('click', () => {
        viewState.selectedGameId = g.placeId;
        viewState.selectedRecent = '';
        populateList();
      });
      item.addEventListener('dblclick', () => {
        dispatchEvent(6, g.placeId, g.name);
        closeModal(dispatchEvent);
      });
      list.append(item);
    }

    for (const r of recent) {
      visibleEntries.push({ kind: 'recent', name: r });
      const item = el('button', 'st-modal-list-item', `Recent: ${r}`);
      item.type = 'button';
      if (viewState.selectedRecent === r) item.classList.add('is-selected');
      item.addEventListener('click', () => {
        viewState.selectedRecent = r;
        viewState.selectedGameId = 0;
        populateList();
      });
      item.addEventListener('dblclick', () => {
        dispatchEvent(6, 0, r);
        closeModal(dispatchEvent);
      });
      list.append(item);
    }

    if (list.children.length === 0) {
      list.append(el('div', 'st-modal-list-item', 'No matching places found.'));
    }
    syncOpenBtn();
  };

  let disposed = false;
  const ac = typeof AbortController === 'function' ? new AbortController() : null;
  viewState.modalCleanup = () => {
    disposed = true;
    ac?.abort();
  };
  void fetchPublishableUniverses({ signal: ac?.signal }).then((loaded) => {
    if (disposed || loaded.length === 0) return;
    remoteGames = loaded;
    populateList();
  });

  backdrop.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'ArrowDown' || ev.key === 'ArrowUp') {
      if (visibleEntries.length === 0) return;
      ev.preventDefault();
      const curIdx = visibleEntries.findIndex((e) =>
        e.kind === 'game' ? e.placeId === viewState.selectedGameId : e.name === viewState.selectedRecent,
      );
      const delta = ev.key === 'ArrowDown' ? 1 : -1;
      const nextIdx =
        curIdx < 0
          ? delta > 0
            ? 0
            : visibleEntries.length - 1
          : (curIdx + delta + visibleEntries.length) % visibleEntries.length;
      const next = visibleEntries[nextIdx];
      if (next.kind === 'game') {
        viewState.selectedGameId = next.placeId;
        viewState.selectedRecent = '';
      } else {
        viewState.selectedRecent = next.name;
        viewState.selectedGameId = 0;
      }
      populateList();
      return;
    }
    if (ev.key === 'Enter' && !openBtn.disabled) {
      ev.preventDefault();
      doOpenSelected();
    }
  });

  search.addEventListener('input', () => {
    viewState.search = search.value;
    populateList();
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    populateList();
  });

  populateList();
  content.append(gamesHeading, list);
  body.append(content);
  footer.append(
    makeButton('Cancel', false, () => closeModal(dispatchEvent)),
    openBtn,
  );
  return backdrop;
}

const SHORTCUT_STORAGE_KEY = 'rbx-studio-shortcuts-v1';

export function getCustomShortcutsMap(): Record<string, string> {
  if (typeof window === 'undefined') return {};
  try {
    const raw = window.localStorage.getItem(SHORTCUT_STORAGE_KEY);
    if (!raw) return {};
    const parsed = JSON.parse(raw);
    if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) return {};
    const out: Record<string, string> = {};
    for (const [k, v] of Object.entries(parsed)) {
      if (typeof v === 'string' && v.length > 0) {
        out[k] = v;
      }
    }
    return out;
  } catch {
    return {};
  }
}

export function getShortcutForAction(id: string, fallback: string): string {
  const map = getCustomShortcutsMap();
  return map[id] || fallback;
}

function readShortcutOverrides(): Record<string, string> {
  return getCustomShortcutsMap();
}

function writeShortcutOverrides(map: Record<string, string>): void {
  try {
    window.localStorage.setItem(SHORTCUT_STORAGE_KEY, JSON.stringify(map));
  } catch {
    // ignore storage quota errors
  }
}

function formatKeyChord(ev: KeyboardEvent): string | null {
  if (ev.key === 'Control' || ev.key === 'Shift' || ev.key === 'Alt' || ev.key === 'Meta') {
    return null;
  }
  const parts: string[] = [];
  if (ev.ctrlKey || ev.metaKey) parts.push('Ctrl');
  if (ev.altKey) parts.push('Alt');
  if (ev.shiftKey) parts.push('Shift');
  const keyName =
    ev.key === ' '
      ? 'Space'
      : ev.key.length === 1
        ? ev.key.toUpperCase()
        : ev.key;
  parts.push(keyName);
  return parts.join('+');
}

function renderCustomizeShortcuts(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Customize Shortcuts',
    dispatchEvent,
    680,
    520,
    '/studio-icons/file_shortcuts.png',
  );
  const content = el('div', 'st-modal-content');
  const overrides: Record<string, string> = {
    ...(state.customShortcuts || {}),
    ...readShortcutOverrides(),
  };

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Filter actions or shortcuts...';
  search.value = viewState.search;
  content.append(search);

  const hint = el(
    'div',
    undefined,
    'Click a row and press a key chord to rebind. Press Backspace to reset to default, or Escape to cancel.',
  );
  hint.style.fontSize = '11px';
  hint.style.color = 'var(--st-muted)';
  hint.style.margin = '4px 0 6px';
  content.append(hint);

  const list = el('div', 'st-modal-list');
  const populateList = () => {
    const q = viewState.search.trim().toLowerCase();
    const chordCounts = new Map<string, number>();
    for (const s of SHORTCUTS) {
      const bound = (overrides[s.action] ?? s.shortcut).toLowerCase();
      chordCounts.set(bound, (chordCounts.get(bound) || 0) + 1);
    }
    list.innerHTML = '';
    for (const s of SHORTCUTS) {
      const bound = overrides[s.action] ?? s.shortcut;
      const isCustom = Boolean(overrides[s.action] && overrides[s.action] !== s.shortcut);
      const isConflict = (chordCounts.get(bound.toLowerCase()) || 0) > 1;
      if (
        q &&
        !s.action.toLowerCase().includes(q) &&
        !bound.toLowerCase().includes(q) &&
        !s.category.toLowerCase().includes(q)
      ) {
        continue;
      }
      const isCapturing = viewState.capturingShortcutAction === s.action;
      const row = el('div', 'st-modal-row');
      row.tabIndex = 0;
      row.setAttribute('role', 'button');
      row.style.cursor = 'pointer';
      if (isCapturing) {
        row.style.outline = '1px solid var(--st-accent, #0078d4)';
        row.style.background = 'var(--st-dock-row-hover, rgba(0,120,212,0.12))';
      }
      const left = el('span', undefined, `[${s.category}] ${s.action}`);
      const rightWrap = el('span');
      rightWrap.style.display = 'inline-flex';
      rightWrap.style.alignItems = 'center';
      rightWrap.style.gap = '6px';
      const right = el('span', 'st-ctx-shortcut', isCapturing ? 'Press key chord...' : bound);
      if (!isCapturing && isConflict) {
        right.style.color = '#d97706';
        right.style.fontWeight = '600';
        right.title = `Shortcut conflict: ${bound} is bound to multiple actions`;
      } else if (isCustom && !isCapturing) {
        right.style.color = 'var(--st-accent, #0078d4)';
        right.style.fontWeight = '600';
      }
      rightWrap.append(right);
      if (isCustom && !isCapturing) {
        const resetOne = el('button', 'st-modal-btn', 'Reset');
        resetOne.type = 'button';
        resetOne.style.padding = '1px 6px';
        resetOne.style.fontSize = '10px';
        resetOne.setAttribute('aria-label', `Reset shortcut for ${s.action}`);
        resetOne.addEventListener('click', (ev) => {
          ev.stopPropagation();
          delete overrides[s.action];
          writeShortcutOverrides(overrides);
          window.dispatchEvent(new CustomEvent('studio-shortcuts-changed'));
          dispatchEvent(22, 0, `shortcut:${s.action}=`);
          populateList();
        });
        rightWrap.append(resetOne);
      }
      row.append(left, rightWrap);
      row.addEventListener('click', () => {
        viewState.capturingShortcutAction = isCapturing ? '' : s.action;
        populateList();
      });
      list.append(row);
    }
  };

  const onCaptureKeydown = (ev: KeyboardEvent) => {
    if (!viewState.capturingShortcutAction) return;
    if (ev.isComposing || ev.keyCode === 229) return;
    ev.preventDefault();
    ev.stopPropagation();
    if (ev.key === 'Escape') {
      viewState.capturingShortcutAction = '';
      populateList();
      return;
    }
    if (ev.key === 'Backspace' && !ev.ctrlKey && !ev.altKey && !ev.metaKey && !ev.shiftKey) {
      const action = viewState.capturingShortcutAction;
      delete overrides[action];
      writeShortcutOverrides(overrides);
      window.dispatchEvent(new CustomEvent('studio-shortcuts-changed'));
      viewState.capturingShortcutAction = '';
      dispatchEvent(22, 0, `shortcut:${action}=`);
      populateList();
      return;
    }
    const chord = formatKeyChord(ev);
    if (!chord) return;
    const action = viewState.capturingShortcutAction;
    overrides[action] = chord;
    writeShortcutOverrides(overrides);
    window.dispatchEvent(new CustomEvent('studio-shortcuts-changed'));
    viewState.capturingShortcutAction = '';
    dispatchEvent(22, 0, `shortcut:${action}=${chord}`);
    populateList();
  };

  if (viewState.modalCleanup) {
    viewState.modalCleanup();
    viewState.modalCleanup = null;
  }
  document.addEventListener('keydown', onCaptureKeydown, true);
  viewState.modalCleanup = () => {
    document.removeEventListener('keydown', onCaptureKeydown, true);
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    populateList();
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    populateList();
  });

  populateList();
  content.append(list);
  body.append(content);
  footer.append(
    makeButton('Reset All', false, () => {
      viewState.capturingShortcutAction = '';
      for (const k of Object.keys(overrides)) delete overrides[k];
      writeShortcutOverrides(overrides);
      window.dispatchEvent(new CustomEvent('studio-shortcuts-changed'));
      dispatchEvent(22, 0, 'shortcut:reset_all=1');
      rerender();
    }),
    makeButton('Close', true, () => {
      viewState.capturingShortcutAction = '';
      closeModal(dispatchEvent);
    }),
  );
  return backdrop;
}

function renderManagePlugins(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
): HTMLElement {
  const dark = isDarkStudioTheme();
  const { backdrop, body, footer } = buildDialogShell(
    'Manage Plugins',
    dispatchEvent,
    560,
    408,
    '/studio-icons/file_plugins.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.display = 'flex';
  content.style.flexDirection = 'column';
  content.style.gap = '10px';
  const plugins = (state.plugins || [])
    .map((plugin, origIdx) => ({ plugin, origIdx }))
    .filter(({ plugin }) => !plugin.uninstalled);
  let enabledCount = plugins.filter(({ plugin }) => plugin.enabled !== false).length;
  let installedCount = plugins.length;

  const headingRow = styleSectionHeading(el('div', 'st-modal-section'));
  headingRow.style.display = 'flex';
  headingRow.style.alignItems = 'center';
  headingRow.style.justifyContent = 'space-between';
  headingRow.style.gap = '8px';
  const headingLabel = el('span', undefined, `Installed Plugins (${installedCount})`);
  headingRow.append(headingLabel);
  const summary = el(
    'span',
    undefined,
    installedCount > 0 ? `${enabledCount} enabled` : 'None active',
  );
  const syncPluginCounts = () => {
    headingLabel.textContent = `Installed Plugins (${installedCount})`;
    summary.textContent = installedCount > 0 ? `${enabledCount} enabled` : 'None active';
  };
  summary.style.fontSize = '11px';
  summary.style.fontWeight = '400';
  summary.style.color = 'var(--st-muted)';
  headingRow.append(summary);
  content.append(headingRow);

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Filter installed plugins...';
  search.setAttribute('aria-label', 'Filter installed plugins');
  search.value = viewState.search;
  content.append(search);

  const listHost = el('div');
  listHost.style.display = 'flex';
  listHost.style.flexDirection = 'column';
  listHost.style.gap = '4px';
  content.append(listHost);

  const renderPluginList = (query: string) => {
    const q = query.trim().toLowerCase();
    listHost.innerHTML = '';
    const shown = q
      ? plugins.filter(
          ({ plugin: p }) =>
            p.name.toLowerCase().includes(q) ||
            (p.author || '').toLowerCase().includes(q) ||
            (p.desc || '').toLowerCase().includes(q),
        )
      : plugins;

    if (shown.length === 0) {
      const empty = el('div');
      empty.style.display = 'flex';
      empty.style.flexDirection = 'column';
      empty.style.alignItems = 'center';
      empty.style.justifyContent = 'center';
      empty.style.gap = '6px';
      empty.style.padding = '36px 16px';
      empty.style.textAlign = 'center';
      empty.style.color = 'var(--st-muted)';
      empty.style.fontSize = '12px';
      empty.style.border = '1px dashed var(--st-ribbon-border)';
      empty.style.borderRadius = '4px';
      empty.style.background = dark ? 'rgba(255,255,255,0.02)' : 'rgba(0,0,0,0.015)';
      const emptyIco = document.createElement('img');
      emptyIco.src = '/studio-icons/file_plugins.png';
      emptyIco.alt = '';
      emptyIco.width = 24;
      emptyIco.height = 24;
      emptyIco.style.opacity = '0.55';
      if (dark) emptyIco.style.filter = 'brightness(0) invert(0.8)';
      empty.append(
        emptyIco,
        el('div', undefined, plugins.length === 0 ? 'No plugins installed.' : 'No matching plugins.'),
      );
      listHost.append(empty);
      return;
    }

    const list = el('div', 'st-modal-list');
    list.style.display = 'flex';
    list.style.flexDirection = 'column';
    list.style.gap = '4px';
    shown.forEach(({ plugin: p, origIdx: idx }) => {
      let isEnabled = p.enabled !== false;
      const row = el('div', 'st-modal-row');
      row.style.padding = '8px 10px';
      row.style.border = '1px solid var(--st-ribbon-border)';
      row.style.borderRadius = '4px';
      row.style.background = dark ? 'rgba(255,255,255,0.025)' : 'rgba(0,0,0,0.015)';
      row.style.display = 'flex';
      row.style.alignItems = 'center';
      row.style.gap = '10px';
      row.style.transition = 'background 100ms ease, border-color 100ms ease';

      const left = el('div');
      left.style.display = 'flex';
      left.style.alignItems = 'center';
      left.style.gap = '8px';
      left.style.flex = '1 1 auto';
      left.style.minWidth = '0';

      const icoWrap = el('span');
      icoWrap.style.display = 'inline-flex';
      icoWrap.style.alignItems = 'center';
      icoWrap.style.justifyContent = 'center';
      icoWrap.style.width = '26px';
      icoWrap.style.height = '26px';
      icoWrap.style.borderRadius = '4px';
      icoWrap.style.flexShrink = '0';
      icoWrap.style.background = dark ? 'rgba(255,255,255,0.06)' : 'rgba(0,0,0,0.04)';
      icoWrap.style.border = '1px solid var(--st-ribbon-border)';
      const ico = document.createElement('img');
      ico.src = '/studio-icons/file_plugins.png';
      ico.alt = '';
      ico.width = 16;
      ico.height = 16;
      ico.style.flexShrink = '0';
      if (dark) ico.style.filter = 'brightness(1.15)';
      icoWrap.append(ico);

      const textWrap = el('div');
      textWrap.style.minWidth = '0';
      textWrap.style.flex = '1 1 auto';
      const labelText = p.version ? `${p.name} (v${p.version})` : p.name;
      const lbl = el('label', undefined, labelText);
      lbl.style.display = 'block';
      lbl.style.fontWeight = '600';
      lbl.style.fontSize = '12px';
      lbl.style.color = 'var(--st-fg)';
      lbl.style.overflow = 'hidden';
      lbl.style.textOverflow = 'ellipsis';
      lbl.style.whiteSpace = 'nowrap';
      if (p.desc) lbl.title = p.desc;
      textWrap.append(lbl);
      if (p.author || p.desc) {
        const sub = el('div', undefined, p.desc || `By ${p.author}`);
        sub.style.fontSize = '11px';
        sub.style.color = 'var(--st-muted)';
        sub.style.overflow = 'hidden';
        sub.style.textOverflow = 'ellipsis';
        sub.style.whiteSpace = 'nowrap';
        textWrap.append(sub);
      }

      left.append(icoWrap, textWrap);

      const status = el('span', undefined, isEnabled ? 'Enabled' : 'Disabled');
      status.style.fontSize = '10px';
      status.style.fontWeight = '600';
      status.style.padding = '2px 6px';
      status.style.borderRadius = '3px';
      status.style.flexShrink = '0';
      status.style.border = '1px solid var(--st-ribbon-border)';
      status.style.color = isEnabled ? (dark ? '#7ee08f' : '#1f7a34') : 'var(--st-muted)';
      status.style.background = isEnabled
        ? (dark ? 'rgba(61,168,85,0.16)' : 'rgba(61,168,85,0.10)')
        : 'transparent';

      const chk = el('input');
      chk.type = 'checkbox';
      chk.style.width = '15px';
      chk.style.height = '15px';
      chk.style.margin = '0';
      chk.style.flexShrink = '0';
      chk.style.cursor = 'pointer';
      chk.style.accentColor = 'var(--st-accent, #0078d4)';
      chk.checked = isEnabled;
      chk.title = isEnabled ? 'Enabled' : 'Disabled';
      chk.setAttribute('aria-label', `Enable ${p.name}`);
      const pid = String(p.id ?? p.name);
      chk.addEventListener('change', () => {
        const next = chk.checked;
        if (next !== isEnabled) {
          enabledCount += next ? 1 : -1;
          isEnabled = next;
          syncPluginCounts();
        }
        status.textContent = next ? 'Enabled' : 'Disabled';
        status.style.color = next ? (dark ? '#7ee08f' : '#1f7a34') : 'var(--st-muted)';
        status.style.background = next
          ? (dark ? 'rgba(61,168,85,0.16)' : 'rgba(61,168,85,0.10)')
          : 'transparent';
        chk.title = next ? 'Enabled' : 'Disabled';
        dispatchEvent(22, 200 + idx, `${pid}=${next ? '1' : '0'}`);
      });
      row.append(left, status, chk);

      const permsRow = el('div');
      permsRow.style.display = 'flex';
      permsRow.style.alignItems = 'center';
      permsRow.style.justifyContent = 'space-between';
      permsRow.style.gap = '8px';
      permsRow.style.marginTop = '6px';
      permsRow.style.paddingTop = '6px';
      permsRow.style.borderTop = '1px solid var(--st-ribbon-border)';
      permsRow.style.fontSize = '11px';
      permsRow.style.color = 'var(--st-muted)';

      const permsGroup = el('div');
      permsGroup.style.display = 'flex';
      permsGroup.style.alignItems = 'center';
      permsGroup.style.gap = '10px';

      const makePermToggle = (
        labelText: string,
        permKey: 'scriptInjection' | 'httpRequests',
        initial: boolean,
      ) => {
        const lbl = el('label');
        lbl.style.display = 'inline-flex';
        lbl.style.alignItems = 'center';
        lbl.style.gap = '4px';
        lbl.style.cursor = 'pointer';
        const cb = el('input');
        cb.type = 'checkbox';
        cb.checked = initial;
        cb.style.margin = '0';
        cb.style.cursor = 'pointer';
        cb.setAttribute('aria-label', `${labelText} permission for ${p.name}`);
        cb.addEventListener('change', () => {
          dispatchEvent(22, 200 + idx, `${pid}:${permKey}=${cb.checked ? '1' : '0'}`);
        });
        lbl.append(cb, el('span', undefined, labelText));
        return lbl;
      };

      const scriptPerm = Boolean(p.permissions?.scriptInjection ?? true);
      const httpPerm = Boolean(p.permissions?.httpRequests ?? false);
      permsGroup.append(
        makePermToggle('Script Injection', 'scriptInjection', scriptPerm),
        makePermToggle('HTTP Requests', 'httpRequests', httpPerm),
      );

      const uninstallBtn = makeButton('Uninstall', false, () => {
        if (isEnabled) {
          enabledCount = Math.max(0, enabledCount - 1);
          isEnabled = false;
        }
        installedCount = Math.max(0, installedCount - 1);
        syncPluginCounts();
        dispatchEvent(22, 200 + idx, `${pid}:uninstall=1`);
        wrapper.remove();
      });
      uninstallBtn.style.fontSize = '10.5px';
      uninstallBtn.style.padding = '2px 8px';
      uninstallBtn.setAttribute('aria-label', `Uninstall ${p.name}`);

      permsRow.append(permsGroup, uninstallBtn);

      const wrapper = el('div');
      wrapper.style.display = 'flex';
      wrapper.style.flexDirection = 'column';
      wrapper.style.padding = '8px 10px';
      wrapper.style.border = '1px solid var(--st-ribbon-border)';
      wrapper.style.borderRadius = '4px';
      wrapper.style.background = dark ? 'rgba(255,255,255,0.025)' : 'rgba(0,0,0,0.015)';
      row.style.padding = '0';
      row.style.border = '0';
      row.style.background = 'transparent';
      wrapper.append(row, permsRow);
      list.append(wrapper);
    });
    listHost.append(list);
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    renderPluginList(viewState.search);
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    renderPluginList('');
  });
  renderPluginList(viewState.search);

  body.append(content);
  footer.append(makeButton('Close', true, () => closeModal(dispatchEvent)));
  return backdrop;
}

function renderAboutStudio(
  _state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  _opts?: StudioModalOpts,
): HTMLElement {
  const dark = isDarkStudioTheme();
  const { backdrop, body, footer } = buildDialogShell(
    'About Roblox Studio',
    dispatchEvent,
    430,
    296,
    '/studio-icons/file_about.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.display = 'flex';
  content.style.flexDirection = 'column';
  content.style.alignItems = 'center';
  content.style.justifyContent = 'center';
  content.style.textAlign = 'center';
  content.style.gap = '8px';
  content.style.padding = '20px 24px';

  const logoWrap = el('div');
  logoWrap.style.display = 'inline-flex';
  logoWrap.style.alignItems = 'center';
  logoWrap.style.justifyContent = 'center';
  logoWrap.style.width = '64px';
  logoWrap.style.height = '64px';
  logoWrap.style.borderRadius = '12px';
  logoWrap.style.background = dark ? 'rgba(255,255,255,0.06)' : 'rgba(0,0,0,0.035)';
  logoWrap.style.border = '1px solid var(--st-ribbon-border)';
  logoWrap.style.marginBottom = '2px';

  const logo = document.createElement('img');
  logo.src = '/studio-icons/studio_logo_128.png';
  logo.alt = 'Roblox Studio';
  logo.width = 48;
  logo.height = 48;
  logo.style.display = 'block';
  logoWrap.append(logo);

  const heading = el('div', undefined, 'Roblox Studio');
  heading.style.fontSize = '18px';
  heading.style.fontWeight = '600';
  heading.style.color = 'var(--st-fg)';
  heading.style.letterSpacing = '-0.01em';

  const versionBadge = el('div', undefined, 'Version 0.751.0.7510000 (64-bit)');
  versionBadge.style.fontSize = '11px';
  versionBadge.style.fontWeight = '600';
  versionBadge.style.fontVariantNumeric = 'tabular-nums';
  versionBadge.style.color = 'var(--st-fg)';
  versionBadge.style.background = dark ? 'rgba(255,255,255,0.07)' : 'rgba(0,0,0,0.045)';
  versionBadge.style.border = '1px solid var(--st-ribbon-border)';
  versionBadge.style.borderRadius = '3px';
  versionBadge.style.padding = '3px 10px';

  const portalOrigin =
    typeof window !== 'undefined' && window.location?.origin
      ? window.location.origin
      : 'https://roblox.int.eli.gift';
  const link = el('a', undefined, portalOrigin);
  link.href = portalOrigin;
  link.target = '_blank';
  link.rel = 'noopener noreferrer';
  link.style.color = 'var(--st-input-focus, var(--st-accent, #0078d4))';
  link.style.fontSize = '12px';
  link.style.textDecoration = 'none';
  link.addEventListener('mouseenter', () => {
    link.style.textDecoration = 'underline';
  });
  link.addEventListener('mouseleave', () => {
    link.style.textDecoration = 'none';
  });

  const divider = el('div');
  divider.style.width = '100%';
  divider.style.maxWidth = '280px';
  divider.style.height = '1px';
  divider.style.background = 'var(--st-ribbon-border)';
  divider.style.margin = '4px 0 2px';

  const copyright = el(
    'div',
    undefined,
    'Copyright (c) 2026 Roblox Corporation. All rights reserved.',
  );
  copyright.style.fontSize = '11px';
  copyright.style.color = 'var(--st-muted)';

  content.append(logoWrap, heading, versionBadge, link, divider, copyright);
  body.append(content);
  footer.append(makeButton('OK', true, () => closeModal(dispatchEvent)));
  return backdrop;
}

function renderInsertObject(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const targetId = state.selectedId || 0;
  const popoverW = 320;
  const popoverMaxH = 460;

  let defaultLeft = Math.max(6, window.innerWidth - popoverW - 296);
  let defaultTop = 136;
  const rightDock = document.querySelector('.st-right-col') as HTMLElement | null;
  if (rightDock) {
    const r = rightDock.getBoundingClientRect();
    if (r.width > 0) {
      defaultLeft = Math.max(6, r.left - popoverW - 4);
      defaultTop = Math.max(76, r.top + 28);
    }
  }

  const { backdrop, popover } = buildPopoverShell(
    'Insert Object',
    'st-insert-popover',
    dispatchEvent,
    popoverW,
    popoverMaxH,
    opts,
    { left: defaultLeft, top: defaultTop },
    'left',
  );

  const tabBar = el('div');
  tabBar.setAttribute('role', 'tablist');
  tabBar.style.display = 'grid';
  tabBar.style.gridTemplateColumns = '1fr 1fr';
  tabBar.style.borderBottom = '1px solid var(--st-ribbon-border)';
  tabBar.style.background = 'var(--st-tabstrip-bg, transparent)';

  const makeTabBtn = (id: 'objects' | 'recommended', label: string) => {
    const btn = el('button', undefined, label);
    btn.type = 'button';
    btn.setAttribute('role', 'tab');
    btn.style.height = '28px';
    btn.style.border = '0';
    btn.style.borderBottom = '2px solid transparent';
    btn.style.background = 'transparent';
    btn.style.fontSize = '11.5px';
    btn.style.cursor = 'pointer';
    btn.dataset.insertTab = id;
    return btn;
  };
  const objectsTabBtn = makeTabBtn('objects', 'Objects');
  const recommendedTabBtn = makeTabBtn('recommended', 'Recommended');
  tabBar.append(objectsTabBtn, recommendedTabBtn);

  const syncTabUi = () => {
    const onRec = viewState.insertTab === 'recommended';
    objectsTabBtn.setAttribute('aria-selected', onRec ? 'false' : 'true');
    objectsTabBtn.style.fontWeight = onRec ? '400' : '600';
    objectsTabBtn.style.color = onRec ? 'var(--st-muted)' : 'var(--st-fg)';
    objectsTabBtn.style.borderBottomColor = onRec ? 'transparent' : 'var(--st-accent, #0078d4)';

    recommendedTabBtn.setAttribute('aria-selected', onRec ? 'true' : 'false');
    recommendedTabBtn.style.fontWeight = onRec ? '600' : '400';
    recommendedTabBtn.style.color = onRec ? 'var(--st-fg)' : 'var(--st-muted)';
    recommendedTabBtn.style.borderBottomColor = onRec ? 'var(--st-accent, #0078d4)' : 'transparent';
    recFilterRow.hidden = onRec;
  };

  const searchWrap = el('div', 'st-insert-popover-header');
  searchWrap.style.position = 'relative';

  const searchIcon = document.createElement('img');
  searchIcon.src = '/studio-icons/shared_search.png';
  searchIcon.alt = '';
  searchIcon.width = 13;
  searchIcon.height = 13;
  searchIcon.style.position = 'absolute';
  searchIcon.style.left = '12px';
  searchIcon.style.top = '50%';
  searchIcon.style.transform = 'translateY(-50%)';
  searchIcon.style.pointerEvents = 'none';
  searchIcon.style.opacity = '0.7';
  if (isDarkStudioTheme()) {
    searchIcon.style.filter = 'brightness(0) invert(0.85)';
  }

  const search = el('input', 'st-insert-search st-insert-popover-search');
  search.type = 'search';
  search.placeholder = 'Search Object';
  search.setAttribute('aria-label', 'Search Object');
  search.style.paddingLeft = '24px';
  search.value = viewState.search;
  searchWrap.append(searchIcon, search);

  const recFilterRow = el('label');
  recFilterRow.style.display = 'flex';
  recFilterRow.style.alignItems = 'center';
  recFilterRow.style.gap = '6px';
  recFilterRow.style.padding = '4px 10px';
  recFilterRow.style.fontSize = '11px';
  recFilterRow.style.color = 'var(--st-muted)';
  recFilterRow.style.borderBottom = '1px solid var(--st-ribbon-border)';
  recFilterRow.style.cursor = 'pointer';
  const recCheckbox = el('input');
  recCheckbox.type = 'checkbox';
  recCheckbox.checked = viewState.insertRecommendedOnly;
  recCheckbox.style.margin = '0';
  recCheckbox.setAttribute('aria-label', 'Show recommended only');
  recFilterRow.append(recCheckbox, el('span', undefined, 'Show recommended only'));

  const list = el('div', 'st-insert-popover-list');
  list.setAttribute('role', 'listbox');

  const footerBar = el('div');
  footerBar.style.display = 'flex';
  footerBar.style.alignItems = 'center';
  footerBar.style.justifyContent = 'flex-end';
  footerBar.style.gap = '6px';
  footerBar.style.padding = '6px 8px';
  footerBar.style.borderTop = '1px solid var(--st-ribbon-border)';

  const insertBtn = makeButton('Insert', true, () => {
    const chosen = rowClasses[viewState.insertIndex];
    if (!chosen) return;
    dispatchEvent(24, targetId, chosen.name);
    closeModal(dispatchEvent);
  });
  const closeBtn = makeButton('Close', false, () => closeModal(dispatchEvent));
  footerBar.append(insertBtn, closeBtn);

  let rowButtons: HTMLButtonElement[] = [];
  let rowClasses: InsertableClass[] = [];

  const applyHighlight = (idx: number, scrollIntoView: boolean) => {
    const count = rowButtons.length;
    if (count === 0) {
      viewState.insertIndex = 0;
      return;
    }
    const clamped = Math.max(0, Math.min(idx, count - 1));
    viewState.insertIndex = clamped;
    for (let i = 0; i < count; i++) {
      const btn = rowButtons[i];
      if (i === clamped) {
        btn.classList.add('is-active');
        btn.setAttribute('aria-selected', 'true');
        if (scrollIntoView) btn.scrollIntoView({ block: 'nearest' });
      } else {
        btn.classList.remove('is-active');
        btn.setAttribute('aria-selected', 'false');
      }
    }
  };

  const makeCategoryHeader = (label: string): HTMLDivElement => {
    return el('div', 'st-insert-popover-cat', label);
  };

  const makeRow = (cls: InsertableClass, idx: number): HTMLButtonElement => {
    const btn = el('button', 'st-insert-popover-item');
    btn.type = 'button';
    btn.setAttribute('role', 'option');

    const label = el('span', undefined, cls.name);
    label.style.whiteSpace = 'nowrap';
    label.style.overflow = 'hidden';
    label.style.textOverflow = 'ellipsis';
    btn.append(createClassIcon(cls.name, cls.spriteIdx), label);

    btn.addEventListener('mouseenter', () => applyHighlight(idx, false));
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      dispatchEvent(24, targetId, cls.name);
      closeModal(dispatchEvent);
    });
    return btn;
  };

  const rebuildList = (query: string) => {
    const q = query.trim().toLowerCase();
    const recOnly = viewState.insertTab === 'recommended' || viewState.insertRecommendedOnly;
    const pool = recOnly ? INSERT_CLASSES.filter((c) => c.frequent) : INSERT_CLASSES;
    list.innerHTML = '';
    rowButtons = [];
    rowClasses = [];

    if (!q) {
      if (recOnly) {
        if (pool.length > 0) {
          list.append(makeCategoryHeader('Recommended'));
          for (const cls of pool) {
            const idx = rowButtons.length;
            const btn = makeRow(cls, idx);
            rowButtons.push(btn);
            rowClasses.push(cls);
            list.append(btn);
          }
        }
      } else {
        const freq = pool.filter((c) => c.frequent);
        if (freq.length > 0) {
          list.append(makeCategoryHeader('Frequently Used'));
          for (const cls of freq) {
            const idx = rowButtons.length;
            const btn = makeRow(cls, idx);
            rowButtons.push(btn);
            rowClasses.push(cls);
            list.append(btn);
          }
        }
        for (const cat of INSERT_CATEGORY_ORDER) {
          const items = pool.filter((c) => c.category === cat);
          if (items.length === 0) continue;
          list.append(makeCategoryHeader(cat));
          for (const cls of items) {
            const idx = rowButtons.length;
            const btn = makeRow(cls, idx);
            rowButtons.push(btn);
            rowClasses.push(cls);
            list.append(btn);
          }
        }
      }
    } else {
      const matched = pool.filter(
        (c) => c.name.toLowerCase().includes(q) || c.category.toLowerCase().includes(q),
      ).sort((a, b) => {
        const aPre = a.name.toLowerCase().startsWith(q) ? 0 : 1;
        const bPre = b.name.toLowerCase().startsWith(q) ? 0 : 1;
        if (aPre !== bPre) return aPre - bPre;
        return a.name.localeCompare(b.name);
      });
      for (const cls of matched) {
        const idx = rowButtons.length;
        const btn = makeRow(cls, idx);
        rowButtons.push(btn);
        rowClasses.push(cls);
        list.append(btn);
      }
      if (matched.length === 0) {
        list.append(el('div', 'st-insert-popover-empty', 'No matching objects'));
      }
    }

    syncTabUi();
    insertBtn.disabled = rowClasses.length === 0;
    applyHighlight(Math.min(viewState.insertIndex, Math.max(0, rowButtons.length - 1)), false);
  };

  rebuildList(viewState.search);

  objectsTabBtn.addEventListener('click', () => {
    viewState.insertTab = 'objects';
    viewState.insertIndex = 0;
    rebuildList(viewState.search);
  });
  recommendedTabBtn.addEventListener('click', () => {
    viewState.insertTab = 'recommended';
    viewState.insertIndex = 0;
    rebuildList(viewState.search);
  });
  recCheckbox.addEventListener('change', () => {
    viewState.insertRecommendedOnly = recCheckbox.checked;
    viewState.insertIndex = 0;
    rebuildList(viewState.search);
  });

  search.addEventListener('input', () => {
    viewState.search = search.value;
    viewState.insertIndex = 0;
    rebuildList(viewState.search);
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    viewState.insertIndex = 0;
    rebuildList('');
  });

  popover.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      if (rowButtons.length > 0) {
        applyHighlight((viewState.insertIndex + 1) % rowButtons.length, true);
      }
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      if (rowButtons.length > 0) {
        applyHighlight((viewState.insertIndex - 1 + rowButtons.length) % rowButtons.length, true);
      }
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      ev.stopPropagation();
      if (rowButtons.length > 0) applyHighlight(0, true);
    } else if (ev.key === 'End') {
      ev.preventDefault();
      ev.stopPropagation();
      if (rowButtons.length > 0) applyHighlight(rowButtons.length - 1, true);
    } else if (ev.key === 'Enter') {
      ev.preventDefault();
      ev.stopPropagation();
      const chosen = rowClasses[viewState.insertIndex];
      if (chosen) {
        dispatchEvent(24, targetId, chosen.name);
        closeModal(dispatchEvent);
      }
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      closeModal(dispatchEvent);
    }
  });

  popover.append(tabBar, searchWrap, recFilterRow, list, footerBar);
  return backdrop;
}

function renderColorPicker(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'BrickColor',
    'st-color-popover',
    dispatchEvent,
    248,
    280,
    opts,
    { left: 320, top: 118 },
  );

  const targetId = state.selectedId || 0;
  const isMultiSelect = (state.selectedIds?.length || 0) > 1;
  const dispatchTargetId = isMultiSelect ? 0 : targetId;
  const activePart = (state.parts || []).find((p) => p.id === targetId);
  const curRgb = activePart && activePart.r !== undefined && activePart.g !== undefined && activePart.b !== undefined
    ? activePart.r <= 1 && activePart.g <= 1 && activePart.b <= 1
      ? [Math.round(activePart.r * 255), Math.round(activePart.g * 255), Math.round(activePart.b * 255)]
      : [Math.round(activePart.r), Math.round(activePart.g), Math.round(activePart.b)]
    : null;

  let activeColorName = 'BrickColor';
  const grid = el('div', 'st-color-popover-grid');

  const statusBar = el('div', 'st-color-popover-name', activeColorName);
  statusBar.style.borderTop = '1px solid var(--st-menu-divider)';
  statusBar.style.paddingTop = '5px';

  const swatchButtons: HTMLButtonElement[] = [];
  for (let i = 0; i < BRICK_COLORS.length; i++) {
    const bc = BRICK_COLORS[i];
    const isMatch =
      curRgb !== null &&
      Math.abs(curRgb[0] - bc.rgb[0]) <= 2 &&
      Math.abs(curRgb[1] - bc.rgb[1]) <= 2 &&
      Math.abs(curRgb[2] - bc.rgb[2]) <= 2;
    if (isMatch) {
      activeColorName = bc.name;
      statusBar.textContent = bc.name;
    }

    const sw = el('button', isMatch ? 'st-color-popover-swatch is-selected' : 'st-color-popover-swatch');
    sw.type = 'button';
    sw.title = `${bc.name} (#${bc.number})`;
    sw.setAttribute('aria-label', bc.name);
    sw.setAttribute('aria-pressed', isMatch ? 'true' : 'false');
    sw.style.backgroundColor = `rgb(${bc.rgb[0]}, ${bc.rgb[1]}, ${bc.rgb[2]})`;

    sw.addEventListener('mouseenter', () => {
      statusBar.textContent = bc.name;
    });
    sw.addEventListener('mouseleave', () => {
      statusBar.textContent = activeColorName;
    });
    sw.addEventListener('focus', () => {
      statusBar.textContent = bc.name;
    });
    sw.addEventListener('blur', () => {
      statusBar.textContent = activeColorName;
    });
    sw.addEventListener('keydown', (ev: KeyboardEvent) => {
      const cols = 8;
      let nextIdx = -1;
      if (ev.key === 'ArrowRight') nextIdx = (i + 1) % BRICK_COLORS.length;
      else if (ev.key === 'ArrowLeft') nextIdx = (i - 1 + BRICK_COLORS.length) % BRICK_COLORS.length;
      else if (ev.key === 'ArrowDown') nextIdx = (i + cols) % BRICK_COLORS.length;
      else if (ev.key === 'ArrowUp') nextIdx = (i - cols + BRICK_COLORS.length) % BRICK_COLORS.length;
      else if (ev.key === 'Home') nextIdx = 0;
      else if (ev.key === 'End') nextIdx = BRICK_COLORS.length - 1;
      if (nextIdx >= 0) {
        ev.preventDefault();
        swatchButtons[nextIdx]?.focus();
      }
    });
    sw.addEventListener('click', (ev) => {
      ev.stopPropagation();
      dispatchEvent(17, dispatchTargetId, `${bc.rgb[0]},${bc.rgb[1]},${bc.rgb[2]}`);
      closeModal(dispatchEvent);
    });
    swatchButtons.push(sw);
    grid.append(sw);
  }

  popover.append(grid, statusBar);
  return backdrop;
}

function renderMaterialPicker(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'Material',
    'st-material-popover',
    dispatchEvent,
    292,
    420,
    opts,
    { left: 376, top: 118 },
  );

  const searchWrap = el('div');
  searchWrap.style.padding = '6px 6px 4px';
  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Filter materials...';
  search.setAttribute('aria-label', 'Filter materials');
  search.value = viewState.search;
  search.style.width = '100%';
  searchWrap.append(search);

  const grid = el('div', 'st-material-popover-grid');
  grid.style.overflow = 'auto';

  const targetId = state.selectedId || 0;
  const isMultiSelect = (state.selectedIds?.length || 0) > 1;
  const dispatchTargetId = isMultiSelect ? 0 : targetId;
  const activePart = (state.parts || []).find((p) => p.id === targetId);
  const activeMat = activePart?.material || '';

  let visibleMaterials: MaterialDef[] = [...MATERIALS];
  const populateMaterials = (query: string) => {
    const q = query.trim().toLowerCase();
    grid.innerHTML = '';
    const filtered = q
      ? MATERIALS.filter((m) => m.name.toLowerCase().includes(q))
      : [...MATERIALS];
    visibleMaterials = filtered;

    for (const mat of filtered) {
      const isActive = activeMat === mat.name;
      const card = el('button', isActive ? 'st-material-popover-item is-selected' : 'st-material-popover-item');
      card.type = 'button';
      card.title = mat.name;
      card.setAttribute('aria-pressed', isActive ? 'true' : 'false');

      const preview = el('span');
      preview.setAttribute('aria-hidden', 'true');
      preview.style.display = 'inline-block';
      preview.style.width = '20px';
      preview.style.height = '20px';
      preview.style.flex = '0 0 20px';
      preview.style.borderRadius = '2px';
      preview.style.border = '1px solid var(--st-input-border)';
      if (mat.textureUrl) {
        preview.style.backgroundImage = `url('${mat.textureUrl}')`;
        preview.style.backgroundSize = 'cover';
        preview.style.backgroundPosition = 'center';
      } else {
        preview.style.background = mat.pattern;
      }

      const label = el('span', undefined, mat.name);
      label.style.whiteSpace = 'nowrap';
      label.style.overflow = 'hidden';
      label.style.textOverflow = 'ellipsis';

      card.append(preview, label);

      card.addEventListener('click', (ev) => {
        ev.stopPropagation();
        dispatchEvent(18, dispatchTargetId, mat.name);
        closeModal(dispatchEvent);
      });
      grid.append(card);
    }

    if (filtered.length === 0) {
      grid.append(el('div', 'st-insert-popover-empty', 'No matching materials'));
    }
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    populateMaterials(viewState.search);
  });
  search.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Enter' && visibleMaterials.length > 0) {
      ev.preventDefault();
      ev.stopPropagation();
      dispatchEvent(18, dispatchTargetId, visibleMaterials[0].name);
      closeModal(dispatchEvent);
    }
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    populateMaterials('');
  });

  populateMaterials(viewState.search);
  popover.append(searchWrap, grid);
  return backdrop;
}

const INSERT_SERVICES: ReadonlyArray<{ name: string; spriteIdx: number }> = [
  { name: 'Lighting', spriteIdx: 13 },
  { name: 'ReplicatedFirst', spriteIdx: 70 },
  { name: 'ReplicatedStorage', spriteIdx: 70 },
  { name: 'ServerScriptService', spriteIdx: 71 },
  { name: 'ServerStorage', spriteIdx: 69 },
  { name: 'StarterGui', spriteIdx: 46 },
  { name: 'StarterPack', spriteIdx: 20 },
  { name: 'StarterPlayer', spriteIdx: 79 },
  { name: 'StarterCharacterScripts', spriteIdx: 78 },
  { name: 'StarterPlayerScripts', spriteIdx: 78 },
  { name: 'SoundService', spriteIdx: 31 },
  { name: 'Teams', spriteIdx: 23 },
  { name: 'TextChatService', spriteIdx: 143 },
  { name: 'Chat', spriteIdx: 33 },
  { name: 'LocalizationService', spriteIdx: 92 },
  { name: 'MaterialService', spriteIdx: 131 },
  { name: 'TestService', spriteIdx: 68 },
  { name: 'VoiceChatService', spriteIdx: 136 },
  { name: 'BadgeService', spriteIdx: 0 },
  { name: 'CollectionService', spriteIdx: 0 },
  { name: 'ContextActionService', spriteIdx: 0 },
  { name: 'DataStoreService', spriteIdx: 0 },
  { name: 'Debris', spriteIdx: 30 },
  { name: 'GroupService', spriteIdx: 0 },
  { name: 'GuiService', spriteIdx: 0 },
  { name: 'HapticService', spriteIdx: 0 },
  { name: 'HttpService', spriteIdx: 0 },
  { name: 'InsertService', spriteIdx: 0 },
  { name: 'MarketplaceService', spriteIdx: 46 },
  { name: 'MemoryStoreService', spriteIdx: 0 },
  { name: 'MessagingService', spriteIdx: 0 },
  { name: 'PathfindingService', spriteIdx: 0 },
  { name: 'PhysicsService', spriteIdx: 0 },
  { name: 'PolicyService', spriteIdx: 0 },
  { name: 'ProximityPromptService', spriteIdx: 0 },
  { name: 'RunService', spriteIdx: 0 },
  { name: 'SocialService', spriteIdx: 0 },
  { name: 'Stats', spriteIdx: 0 },
  { name: 'TeleportService', spriteIdx: 0 },
  { name: 'TweenService', spriteIdx: 0 },
  { name: 'UserInputService', spriteIdx: 0 },
  { name: 'VRService', spriteIdx: 0 },
];

function renderInsertService(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'Insert Service',
    'st-insert-popover st-service-popover',
    dispatchEvent,
    256,
    400,
    opts,
    { left: 320, top: 118 },
  );

  const header = el('div', 'st-insert-popover-header');
  header.style.display = 'flex';
  header.style.flexDirection = 'column';
  header.style.gap = '6px';
  header.style.padding = '6px 8px';
  header.style.borderBottom = '1px solid var(--st-menu-divider)';

  const titleEl = el('div', undefined, 'Insert Service');
  titleEl.style.fontSize = '12px';
  titleEl.style.fontWeight = '600';
  titleEl.style.color = 'var(--st-fg)';

  const search = el('input', 'st-insert-search st-insert-popover-search');
  search.type = 'search';
  search.placeholder = 'Filter services...';
  search.setAttribute('aria-label', 'Filter services');
  search.value = viewState.search;
  header.append(titleEl, search);

  const existingServices = new Set<string>();
  for (const node of state.explorer || []) {
    if (node.className) existingServices.add(node.className);
    if (node.name) existingServices.add(node.name);
  }

  const list = el('div', 'st-insert-popover-list');
  list.setAttribute('role', 'listbox');

  let svcButtons: HTMLButtonElement[] = [];
  let svcEntries: Array<{ name: string; spriteIdx: number }> = [];
  let activeIdx = 0;

  const applyHighlight = (idx: number, scrollIntoView: boolean) => {
    if (svcButtons.length === 0) {
      activeIdx = 0;
      return;
    }
    activeIdx = Math.max(0, Math.min(idx, svcButtons.length - 1));
    svcButtons.forEach((btn, i) => {
      const sel = i === activeIdx;
      btn.classList.toggle('is-active', sel);
      btn.setAttribute('aria-selected', sel ? 'true' : 'false');
      if (sel && scrollIntoView) btn.scrollIntoView({ block: 'nearest' });
    });
  };

  const commitService = (svcName: string) => {
    dispatchEvent(24, 0, svcName);
    window.dispatchEvent(
      new CustomEvent('rbx-studio-action', {
        detail: { type: 'insert_service', className: svcName },
      }),
    );
    closeModal(dispatchEvent);
  };

  const rebuildList = (query: string) => {
    const q = query.trim().toLowerCase();
    list.innerHTML = '';
    svcButtons = [];
    svcEntries = INSERT_SERVICES.filter((svc) => !q || svc.name.toLowerCase().includes(q));

    for (let i = 0; i < svcEntries.length; i++) {
      const svc = svcEntries[i];
      const btn = el('button', 'st-insert-popover-item');
      btn.type = 'button';
      btn.setAttribute('role', 'option');
      btn.style.justifyContent = 'space-between';

      const left = el('span');
      left.style.display = 'inline-flex';
      left.style.alignItems = 'center';
      left.style.gap = '6px';
      left.style.minWidth = '0';
      const label = el('span', undefined, svc.name);
      label.style.whiteSpace = 'nowrap';
      label.style.overflow = 'hidden';
      label.style.textOverflow = 'ellipsis';
      left.append(createClassIcon(svc.name, svc.spriteIdx), label);
      btn.append(left);

      if (existingServices.has(svc.name)) {
        const badge = el('span', undefined, 'Added');
        badge.style.fontSize = '10px';
        badge.style.color = 'var(--st-muted)';
        badge.style.flexShrink = '0';
        btn.append(badge);
      }

      btn.addEventListener('mouseenter', () => applyHighlight(i, false));
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        commitService(svc.name);
      });
      svcButtons.push(btn);
      list.append(btn);
    }

    if (svcEntries.length === 0) {
      list.append(el('div', 'st-insert-popover-empty', 'No matching services'));
    }
    applyHighlight(0, false);
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    rebuildList(viewState.search);
  });
  bindSearchClearOnEscape(search, () => {
    viewState.search = '';
    rebuildList('');
  });

  popover.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      if (svcButtons.length > 0) applyHighlight((activeIdx + 1) % svcButtons.length, true);
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      if (svcButtons.length > 0) applyHighlight((activeIdx - 1 + svcButtons.length) % svcButtons.length, true);
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      ev.stopPropagation();
      if (svcButtons.length > 0) applyHighlight(0, true);
    } else if (ev.key === 'End') {
      ev.preventDefault();
      ev.stopPropagation();
      if (svcButtons.length > 0) applyHighlight(svcButtons.length - 1, true);
    } else if (ev.key === 'Enter') {
      ev.preventDefault();
      ev.stopPropagation();
      const chosen = svcEntries[activeIdx];
      if (chosen) commitService(chosen.name);
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      closeModal(dispatchEvent);
    }
  });

  rebuildList(viewState.search);
  popover.append(header, list);
  return backdrop;
}

const RIG_PRESETS: ReadonlyArray<{ kind: string; label: string; desc: string }> = [
  { kind: 'r15_block', label: 'R15 Block Avatar', desc: '15-joint articulated blocky character rig' },
  { kind: 'r15_mesh', label: 'R15 Mesh Avatar', desc: '15-joint articulated mesh character rig' },
  { kind: 'r6_block', label: 'R6 Block Avatar', desc: 'Classic 6-part blocky character rig' },
  { kind: 'r6_mesh', label: 'R6 Mesh Avatar', desc: 'Classic 6-part mesh character rig' },
];

function renderRigBuilder(
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'Rig Builder',
    'st-insert-popover st-rig-popover',
    dispatchEvent,
    272,
    280,
    opts,
    { left: 360, top: 118 },
  );

  const header = el('div', 'st-insert-popover-header', 'Rig Builder');
  header.style.fontSize = '12px';
  header.style.fontWeight = '600';
  header.style.color = 'var(--st-fg)';
  header.style.padding = '6px 8px';
  header.style.borderBottom = '1px solid var(--st-menu-divider)';

  const list = el('div', 'st-insert-popover-list');
  list.setAttribute('role', 'listbox');

  const buttons: HTMLButtonElement[] = [];
  let activeIdx = 0;
  const applyHighlight = (idx: number, focusBtn = false) => {
    activeIdx = Math.max(0, Math.min(idx, buttons.length - 1));
    buttons.forEach((b, i) => {
      const sel = i === activeIdx;
      b.classList.toggle('is-active', sel);
      b.setAttribute('aria-selected', sel ? 'true' : 'false');
      if (sel && focusBtn) b.focus();
    });
  };
  const commitPreset = (kind: string) => {
    window.dispatchEvent(
      new CustomEvent('rbx-studio-action', {
        detail: { type: 'rig', kind },
      }),
    );
    closeModal(dispatchEvent);
  };

  RIG_PRESETS.forEach((preset, idx) => {
    const btn = el('button', 'st-insert-popover-item');
    btn.type = 'button';
    btn.setAttribute('role', 'option');
    btn.style.flexDirection = 'column';
    btn.style.alignItems = 'flex-start';
    btn.style.gap = '2px';
    btn.style.padding = '6px 8px';
    const title = el('span', undefined, preset.label);
    title.style.fontWeight = '600';
    title.style.fontSize = '12px';
    const sub = el('span', undefined, preset.desc);
    sub.style.fontSize = '10.5px';
    sub.style.color = 'var(--st-muted)';
    btn.append(title, sub);
    btn.addEventListener('mouseenter', () => applyHighlight(idx, false));
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      commitPreset(preset.kind);
    });
    buttons.push(btn);
    list.append(btn);
  });

  popover.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      applyHighlight((activeIdx + 1) % buttons.length, true);
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      applyHighlight((activeIdx - 1 + buttons.length) % buttons.length, true);
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      ev.stopPropagation();
      applyHighlight(0, true);
    } else if (ev.key === 'End') {
      ev.preventDefault();
      ev.stopPropagation();
      applyHighlight(buttons.length - 1, true);
    } else if (ev.key === 'Enter') {
      ev.preventDefault();
      ev.stopPropagation();
      const chosen = RIG_PRESETS[activeIdx];
      if (chosen) commitPreset(chosen.kind);
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      closeModal(dispatchEvent);
    }
  });

  applyHighlight(0, false);
  popover.append(header, list);
  return backdrop;
}

const COLLISION_GROUPS_KEY = 'rbx-studio-collision-groups';

interface CollisionGroupsData {
  groups: string[];
  matrix: Record<string, boolean>;
}

function collisionPairKey(a: string, b: string): string {
  return a <= b ? `${a}\0${b}` : `${b}\0${a}`;
}

function loadCollisionGroups(): CollisionGroupsData {
  try {
    const raw = window.localStorage.getItem(COLLISION_GROUPS_KEY);
    if (raw) {
      const parsed = JSON.parse(raw) as Partial<CollisionGroupsData>;
      const groups = Array.isArray(parsed.groups)
        ? parsed.groups.filter((g): g is string => typeof g === 'string' && g.trim().length > 0)
        : [];
      if (!groups.includes('Default')) groups.unshift('Default');
      const matrix: Record<string, boolean> = {};
      if (parsed.matrix && typeof parsed.matrix === 'object') {
        for (const [k, v] of Object.entries(parsed.matrix)) {
          matrix[k] = Boolean(v);
        }
      }
      return { groups, matrix };
    }
  } catch {
    // Ignore storage errors or invalid JSON and fall back to default.
  }
  return { groups: ['Default'], matrix: {} };
}

function saveCollisionGroups(data: CollisionGroupsData): void {
  try {
    window.localStorage.setItem(COLLISION_GROUPS_KEY, JSON.stringify(data));
  } catch {
    // Ignore storage quota or access errors.
  }
}

function renderCollisionGroups(
  dispatchEvent: StudioUiEventFn,
  rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Collision Groups',
    dispatchEvent,
    580,
    420,
    '/studio-icons/ribbon_collisiongroups_16.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.display = 'flex';
  content.style.flexDirection = 'column';
  content.style.gap = '10px';
  content.style.padding = '12px 14px';
  content.style.overflow = 'auto';

  const data = loadCollisionGroups();

  const addBar = el('div', 'st-cg-add-bar');
  addBar.style.display = 'flex';
  addBar.style.alignItems = 'center';
  addBar.style.gap = '8px';

  const nameInput = el('input', 'st-modal-input st-cg-input');
  nameInput.type = 'text';
  nameInput.maxLength = 100;
  nameInput.placeholder = 'New group name...';
  nameInput.setAttribute('aria-label', 'New collision group name');
  nameInput.style.flex = '1';

  const emitCollisionGroupsChanged = () => {
    window.dispatchEvent(
      new CustomEvent('rbx-studio-action', {
        detail: {
          type: 'collision_groups_changed',
          groups: [...data.groups],
          matrix: { ...data.matrix },
        },
      }),
    );
  };

  const statusNote = el('div');
  statusNote.setAttribute('role', 'status');
  statusNote.setAttribute('aria-live', 'polite');
  statusNote.style.fontSize = '11px';
  statusNote.style.color = 'var(--st-muted)';
  statusNote.textContent = `${data.groups.length} / 32 collision groups`;

  const doAddGroup = () => {
    const trimmed = nameInput.value.trim();
    if (!trimmed) return;
    if (data.groups.length >= 32) {
      statusNote.textContent = 'Maximum of 32 collision groups reached.';
      statusNote.style.color = '#d97706';
      return;
    }
    if (data.groups.some((g) => g.toLowerCase() === trimmed.toLowerCase())) {
      statusNote.textContent = `Group "${trimmed}" already exists.`;
      statusNote.style.color = '#d97706';
      return;
    }
    data.groups.push(trimmed);
    saveCollisionGroups(data);
    emitCollisionGroupsChanged();
    nameInput.value = '';
    rerender();
  };

  const addBtn = makeButton('Add Group', true, doAddGroup);
  addBtn.disabled = data.groups.length >= 32;
  nameInput.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      doAddGroup();
    }
  });

  addBar.append(nameInput, addBtn);

  const tableWrap = el('div', 'st-cg-table-wrap');
  tableWrap.style.overflow = 'auto';
  tableWrap.style.border = '1px solid var(--st-ribbon-border, #d0d0d0)';
  tableWrap.style.borderRadius = '3px';

  const table = el('table', 'st-cg-table');
  table.style.width = '100%';
  table.style.borderCollapse = 'collapse';
  table.style.fontSize = '12px';

  const thead = el('thead');
  thead.style.background = 'var(--st-dock-title-bg, #e3e3e3)';
  thead.style.color = 'var(--st-fg, #1f1f1f)';
  const headRow = el('tr');
  const cornerTh = el('th', undefined, 'Group');
  cornerTh.setAttribute('scope', 'col');
  cornerTh.style.textAlign = 'left';
  cornerTh.style.padding = '6px 8px';
  cornerTh.style.borderBottom = '1px solid var(--st-ribbon-border, #d0d0d0)';
  headRow.append(cornerTh);

  for (const colGroup of data.groups) {
    const th = el('th', undefined, colGroup);
    th.setAttribute('scope', 'col');
    th.style.padding = '6px 8px';
    th.style.textAlign = 'center';
    th.style.borderBottom = '1px solid var(--st-ribbon-border, #d0d0d0)';
    th.style.whiteSpace = 'nowrap';
    headRow.append(th);
  }
  const actTh = el('th', undefined, '');
  actTh.setAttribute('scope', 'col');
  actTh.style.borderBottom = '1px solid var(--st-ribbon-border, #d0d0d0)';
  headRow.append(actTh);
  thead.append(headRow);
  table.append(thead);

  const tbody = el('tbody');
  for (const rowGroup of data.groups) {
    const tr = el('tr');
    const rowTh = el('th', undefined, rowGroup);
    rowTh.setAttribute('scope', 'row');
    rowTh.style.textAlign = 'left';
    rowTh.style.padding = '6px 8px';
    rowTh.style.fontWeight = '500';
    rowTh.style.borderBottom = '1px solid var(--st-menu-divider, #e4e4e4)';
    rowTh.style.whiteSpace = 'nowrap';
    tr.append(rowTh);

    for (const colGroup of data.groups) {
      const td = el('td');
      td.style.padding = '6px 8px';
      td.style.textAlign = 'center';
      td.style.borderBottom = '1px solid var(--st-menu-divider, #e4e4e4)';

      const key = collisionPairKey(rowGroup, colGroup);
      const cb = el('input', 'st-cg-cb');
      cb.type = 'checkbox';
      cb.checked = data.matrix[key] !== false;
      cb.title = `${rowGroup} <-> ${colGroup}`;
      cb.setAttribute('aria-label', `Collide ${rowGroup} with ${colGroup}`);
      cb.addEventListener('change', () => {
        data.matrix[key] = cb.checked;
        saveCollisionGroups(data);
        emitCollisionGroupsChanged();
        rerender();
      });
      td.append(cb);
      tr.append(td);
    }

    const delTd = el('td');
    delTd.style.padding = '4px 6px';
    delTd.style.textAlign = 'right';
    delTd.style.borderBottom = '1px solid var(--st-menu-divider, #e4e4e4)';
    if (rowGroup !== 'Default') {
      const delBtn = el('button', 'st-modal-btn', 'Remove');
      delBtn.type = 'button';
      delBtn.style.padding = '2px 6px';
      delBtn.style.fontSize = '11px';
      delBtn.addEventListener('click', () => {
        data.groups = data.groups.filter((g) => g !== rowGroup);
        for (const k of Object.keys(data.matrix)) {
          const [ga, gb] = k.split('\0');
          if (ga === rowGroup || gb === rowGroup) delete data.matrix[k];
        }
        saveCollisionGroups(data);
        emitCollisionGroupsChanged();
        rerender();
      });
      delTd.append(delBtn);
    }
    tr.append(delTd);
    tbody.append(tr);
  }
  table.append(tbody);
  tableWrap.append(table);

  content.append(addBar, statusNote, tableWrap);
  body.append(content);
  footer.append(makeButton('Close', true, () => closeModal(dispatchEvent)));
  return backdrop;
}

const ALIGN_AXES: ReadonlyArray<'X' | 'Y' | 'Z'> = ['X', 'Y', 'Z'];
const ALIGN_MODES: ReadonlyArray<'Min' | 'Center' | 'Max'> = ['Min', 'Center', 'Max'];

function renderAlignTool(
  dispatchEvent: StudioUiEventFn,
  _rerender: () => void,
  opts?: StudioModalOpts,
): HTMLElement {
  const dark = isDarkStudioTheme();
  const { backdrop, popover } = buildPopoverShell(
    'Align Tool',
    'st-align-popover',
    dispatchEvent,
    256,
    240,
    opts,
    { left: 420, top: 118 },
  );

  popover.style.padding = '10px 12px';
  popover.style.display = 'flex';
  popover.style.flexDirection = 'column';
  popover.style.gap = '10px';
  applyAcrylicSurface(popover, dark);
  popover.style.borderRadius = '4px';

  const headerRow = el('div');
  headerRow.style.display = 'flex';
  headerRow.style.alignItems = 'center';
  headerRow.style.justifyContent = 'space-between';
  headerRow.style.paddingBottom = '6px';
  headerRow.style.borderBottom = '1px solid var(--st-ribbon-border)';

  const heading = el('div', undefined, 'Align Tool');
  heading.style.fontSize = '12px';
  heading.style.fontWeight = '600';
  heading.style.color = 'var(--st-fg)';

  const closeBtn = el('button', 'st-modal-close');
  closeBtn.type = 'button';
  closeBtn.title = 'Close (Esc)';
  closeBtn.setAttribute('aria-label', 'Close Align Tool');
  closeBtn.append(createCloseSvg());
  closeBtn.addEventListener('click', (ev) => {
    ev.stopPropagation();
    closeModal(dispatchEvent);
  });
  headerRow.append(heading, closeBtn);

  const axisColorMap: Record<'X' | 'Y' | 'Z', string> = dark
    ? { X: '#ff6b6b', Y: '#5cd673', Z: '#5da3ff' }
    : { X: '#b91c1c', Y: '#1b7f4d', Z: '#2464a6' };
  const axisActiveBgMap: Record<'X' | 'Y' | 'Z', string> = {
    X: '#df281f',
    Y: '#1b7f4d',
    Z: '#2464a6',
  };

  const grid = el('div', 'st-align-grid');
  grid.style.display = 'grid';
  grid.style.gridTemplateColumns = '42px repeat(3, minmax(0, 1fr))';
  grid.style.gap = '6px';
  grid.style.alignItems = 'center';

  const axisLabel = el('span', undefined, 'Axis');
  axisLabel.style.fontSize = '11px';
  axisLabel.style.fontWeight = '600';
  axisLabel.style.color = 'var(--st-muted)';
  grid.append(axisLabel);

  const styleAxisBtn = (btn: HTMLButtonElement, axis: 'X' | 'Y' | 'Z', isAct: boolean) => {
    btn.className = isAct ? 'st-modal-btn st-modal-btn-primary' : 'st-modal-btn';
    btn.setAttribute('aria-pressed', isAct ? 'true' : 'false');
    btn.style.fontWeight = '600';
    btn.style.color = isAct ? '#fff' : axisColorMap[axis];
    btn.style.borderColor = isAct ? axisActiveBgMap[axis] : 'var(--st-input-border)';
    btn.style.background = isAct ? axisActiveBgMap[axis] : '';
  };

  const axisButtons = new Map<typeof ALIGN_AXES[number], HTMLButtonElement>();
  for (const axis of ALIGN_AXES) {
    const active = viewState.alignAxis === axis;
    const btn = el('button', 'st-modal-btn', axis);
    btn.type = 'button';
    btn.style.padding = '4px 0';
    btn.style.fontSize = '11px';
    styleAxisBtn(btn, axis, active);
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      viewState.alignAxis = axis;
      for (const [k, b] of axisButtons) {
        styleAxisBtn(b, k, k === axis);
      }
    });
    axisButtons.set(axis, btn);
    grid.append(btn);
  }

  const modeLabel = el('span', undefined, 'Mode');
  modeLabel.style.fontSize = '11px';
  modeLabel.style.fontWeight = '600';
  modeLabel.style.color = 'var(--st-muted)';
  grid.append(modeLabel);

  const modeButtons = new Map<typeof ALIGN_MODES[number], HTMLButtonElement>();
  for (const mode of ALIGN_MODES) {
    const active = viewState.alignMode === mode;
    const btn = el('button', active ? 'st-modal-btn st-modal-btn-primary' : 'st-modal-btn', mode);
    btn.type = 'button';
    btn.style.padding = '4px 0';
    btn.style.fontSize = '11px';
    btn.setAttribute('aria-pressed', active ? 'true' : 'false');
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      viewState.alignMode = mode;
      for (const [k, b] of modeButtons) {
        const isAct = k === mode;
        b.className = isAct ? 'st-modal-btn st-modal-btn-primary' : 'st-modal-btn';
        b.setAttribute('aria-pressed', isAct ? 'true' : 'false');
      }
    });
    modeButtons.set(mode, btn);
    grid.append(btn);
  }

  const actions = el('div');
  actions.style.display = 'flex';
  actions.style.justifyContent = 'flex-end';
  actions.style.gap = '6px';
  actions.style.paddingTop = '6px';
  actions.style.borderTop = '1px solid var(--st-ribbon-border)';

  const applyAlign = () => {
    window.dispatchEvent(
      new CustomEvent('rbx-studio-action', {
        detail: {
          type: 'align',
          axis: viewState.alignAxis,
          mode: viewState.alignMode,
        },
      }),
    );
    closeModal(dispatchEvent);
  };
  const applyBtn = makeButton('Apply', true, applyAlign);
  const cancelBtn = makeButton('Cancel', false, () => closeModal(dispatchEvent));
  actions.append(cancelBtn, applyBtn);

  popover.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      ev.stopPropagation();
      applyAlign();
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      closeModal(dispatchEvent);
    }
  });

  popover.append(headerRow, grid, actions);
  return backdrop;
}

function renderToolboxCategoryModal(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'Toolbox Categories',
    'st-tb-cat-menu st-ctx-menu',
    dispatchEvent,
    184,
    280,
    opts,
    { left: 16, top: 152 },
  );
  popover.setAttribute('role', 'menu');

  const activeCategory: ToolboxCategoryId = state.toolboxCategory || 'models';
  const activeSubcategory = state.toolboxSubcategory || 'all';

  let submenuEl: HTMLElement | null = null;
  let openSubTimer: number | null = null;
  let closeSubTimer: number | null = null;
  let activeCatIdx = Math.max(
    0,
    TOOLBOX_CATEGORY_TREE.findIndex((c) => c.id === activeCategory),
  );
  let activeSubIdx = -1;
  const catButtons: HTMLButtonElement[] = [];
  let subButtons: HTMLButtonElement[] = [];

  const clearTimers = () => {
    if (openSubTimer !== null) {
      window.clearTimeout(openSubTimer);
      openSubTimer = null;
    }
    if (closeSubTimer !== null) {
      window.clearTimeout(closeSubTimer);
      closeSubTimer = null;
    }
  };

  const closeSubmenu = () => {
    if (submenuEl) {
      submenuEl.remove();
      submenuEl = null;
    }
    activeSubIdx = -1;
  };

  const selectCategory = (catId: ToolboxCategoryId, subId: string) => {
    clearTimers();
    closeSubmenu();
    window.dispatchEvent(
      new CustomEvent('rbx-studio-action', {
        detail: { type: 'toolbox_category', category: catId, subcategory: subId },
      }),
    );
    closeModal(dispatchEvent);
  };

  const highlightCat = (idx: number) => {
    activeCatIdx = (idx + catButtons.length) % catButtons.length;
    catButtons.forEach((btn, i) => {
      const sel = i === activeCatIdx;
      btn.classList.toggle('is-active', sel);
      btn.setAttribute('aria-expanded', sel && submenuEl !== null ? 'true' : 'false');
    });
  };

  const highlightSub = (idx: number) => {
    if (subButtons.length === 0) return;
    activeSubIdx = (idx + subButtons.length) % subButtons.length;
    subButtons.forEach((btn, i) => btn.classList.toggle('is-active', i === activeSubIdx));
  };

  const showSubmenu = (cat: ToolboxCategoryDef, anchorBtn: HTMLElement, focusFirst = false) => {
    clearTimers();
    closeSubmenu();
    const sub = el('div', 'st-tb-cat-submenu st-ctx-submenu');
    sub.setAttribute('role', 'menu');
    sub.setAttribute('aria-label', `${cat.label} Subcategories`);
    attachDialogContextMenuGuard(sub);
    subButtons = [];

    cat.subcategories.forEach((sc, i) => {
      const item = el('button', 'st-ctx-item st-tb-cat-subitem', sc.label);
      item.type = 'button';
      item.setAttribute('role', 'menuitem');
      if (cat.id === activeCategory && activeSubcategory === sc.id) {
        item.classList.add('is-selected');
      }
      item.addEventListener('mouseenter', () => {
        clearTimers();
        highlightSub(i);
      });
      item.addEventListener('click', (ev) => {
        ev.stopPropagation();
        selectCategory(cat.id, sc.id);
      });
      subButtons.push(item);
      sub.append(item);
    });

    sub.addEventListener('mouseenter', () => clearTimers());
    sub.addEventListener('mouseleave', () => {
      clearTimers();
      closeSubTimer = window.setTimeout(() => {
        closeSubTimer = null;
        closeSubmenu();
      }, TOOLBOX_TIMINGS.SUBMENU_CLOSE_DELAY_MS);
    });
    sub.addEventListener('mousedown', (ev) => ev.stopPropagation());

    backdrop.append(sub);
    submenuEl = sub;

    const pad = TOOLBOX_TIMINGS.POPUP_VIEWPORT_MARGIN_PX;
    const win = backdrop.ownerDocument?.defaultView || window;
    const rect = anchorBtn.getBoundingClientRect();
    const measured = sub.getBoundingClientRect();
    const subW = measured.width > 0 ? measured.width : 176;
    const subH = Math.min(measured.height > 0 ? measured.height : 260, win.innerHeight - pad * 2);
    let left = rect.right - 1;
    if (left + subW > win.innerWidth - pad) {
      left = rect.left - subW + 1;
    }
    left = Math.max(pad, Math.min(left, Math.max(pad, win.innerWidth - subW - pad)));
    let top = rect.top - 4;
    if (top + subH > win.innerHeight - pad) {
      top = win.innerHeight - subH - pad;
    }
    top = Math.max(pad, Math.min(top, Math.max(pad, win.innerHeight - subH - pad)));
    sub.style.left = `${Math.round(left)}px`;
    sub.style.top = `${Math.round(top)}px`;
    sub.style.maxHeight = `${Math.round(win.innerHeight - pad * 2)}px`;
    anchorBtn.setAttribute('aria-expanded', 'true');
    if (focusFirst && subButtons.length > 0) highlightSub(0);
  };

  TOOLBOX_CATEGORY_TREE.forEach((cat, idx) => {
    const btn = el('button', 'st-ctx-item st-tb-cat-item has-submenu');
    btn.type = 'button';
    btn.setAttribute('role', 'menuitem');
    btn.setAttribute('aria-haspopup', 'menu');
    btn.setAttribute('aria-expanded', 'false');
    if (cat.id === activeCategory) btn.classList.add('is-selected');
    btn.append(el('span', 'st-ctx-label', cat.label), el('span', 'st-ctx-arrow', '>'));

    btn.addEventListener('mouseenter', () => {
      clearTimers();
      highlightCat(idx);
      openSubTimer = window.setTimeout(() => {
        openSubTimer = null;
        showSubmenu(cat, btn, false);
      }, TOOLBOX_TIMINGS.SUBMENU_OPEN_DELAY_MS);
    });
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      highlightCat(idx);
      showSubmenu(cat, btn, true);
    });
    catButtons.push(btn);
    popover.append(btn);
  });

  popover.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      if (submenuEl && subButtons.length > 0) highlightSub(activeSubIdx + 1);
      else highlightCat(activeCatIdx + 1);
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      if (submenuEl && subButtons.length > 0) highlightSub(activeSubIdx - 1);
      else highlightCat(activeCatIdx - 1);
    } else if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      ev.stopPropagation();
      const cat = TOOLBOX_CATEGORY_TREE[activeCatIdx];
      const btn = catButtons[activeCatIdx];
      if (cat && btn) showSubmenu(cat, btn, true);
    } else if (ev.key === 'ArrowLeft') {
      if (submenuEl) {
        ev.preventDefault();
        ev.stopPropagation();
        closeSubmenu();
      }
    } else if (ev.key === 'Enter' || ev.key === ' ') {
      ev.preventDefault();
      ev.stopPropagation();
      const cat = TOOLBOX_CATEGORY_TREE[activeCatIdx];
      if (!cat) return;
      if (submenuEl && activeSubIdx >= 0 && cat.subcategories[activeSubIdx]) {
        selectCategory(cat.id, cat.subcategories[activeSubIdx].id);
      } else {
        const btn = catButtons[activeCatIdx];
        if (btn) showSubmenu(cat, btn, true);
      }
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTimers();
      closeSubmenu();
      closeModal(dispatchEvent);
    }
  });

  viewState.modalCleanup = () => {
    clearTimers();
    closeSubmenu();
  };
  highlightCat(activeCatIdx);
  return backdrop;
}

export function renderStudioModal(
  container: HTMLElement,
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): void {
  ensureEscapeListener(dispatchEvent);

  const modal = (state.activeModal || '').trim();
  if (viewState.modalCleanup) {
    viewState.modalCleanup();
    viewState.modalCleanup = null;
  }
  if (!modal) {
    if (viewState.activePluginDialog) {
      viewState.activePluginDialog.destroy();
      viewState.activePluginDialog = null;
    }
    const prevFocus = viewState.previousFocus;
    viewState.previousFocus = null;
    viewState.capturingShortcutAction = '';
    viewState.lastModal = '';
    container.innerHTML = '';
    container.hidden = true;
    if (prevFocus && prevFocus.isConnected && typeof prevFocus.focus === 'function') {
      try {
        prevFocus.focus({ preventScroll: true });
      } catch {
        // Ignore focus restoration errors on non-focusable elements.
      }
    }
    return;
  }

  const isNewModal = modal !== viewState.lastModal;
  if (isNewModal) {
    if (!viewState.lastModal) {
      const doc = container.ownerDocument || document;
      const active = doc.activeElement as HTMLElement | null;
      viewState.previousFocus = active && active !== doc.body ? active : null;
    }
    viewState.lastModal = modal;
    viewState.search = '';
    viewState.insertIndex = 0;
    viewState.capturingShortcutAction = '';
    viewState.selectedGameId = 0;
    viewState.selectedRecent = '';
    if (modal === 'publish_to_roblox' || modal === 'save_to_roblox') {
      viewState.publishName = state.placeTitle || 'Untitled Place';
      viewState.publishCreator = state.user || 'Me';
    }
  }

  if (viewState.activePluginDialog) {
    viewState.activePluginDialog.destroy();
    viewState.activePluginDialog = null;
  }

  const rerender = () => renderStudioModal(container, state, dispatchEvent, opts);
  let node: HTMLElement | null = null;

  switch (modal) {
    case 'studio_settings':
      node = renderStudioSettings(state, dispatchEvent, rerender);
      break;
    case 'beta_features':
      node = renderBetaFeaturesModal(state, dispatchEvent);
      break;
    case 'fast_flags':
      node = renderFastFlagsModal(dispatchEvent, rerender);
      break;
    case 'game_settings':
      node = renderGameSettings(state, dispatchEvent, rerender);
      break;
    case 'publish_to_roblox':
    case 'save_to_roblox':
      node = renderPublishModal(state, dispatchEvent, opts);
      break;
    case 'export_place':
      node = renderExportPlaceModal(state, dispatchEvent, opts);
      break;
    case 'open_from_roblox':
      node = renderOpenFromRoblox(state, dispatchEvent, rerender);
      break;
    case 'customize_shortcuts':
      node = renderCustomizeShortcuts(state, dispatchEvent, rerender);
      break;
    case 'manage_plugins':
      node = renderManagePlugins(state, dispatchEvent);
      break;
    case 'about_studio':
      node = renderAboutStudio(state, dispatchEvent, opts);
      break;
    case 'insert_object':
      node = renderInsertObject(state, dispatchEvent, opts);
      break;
    case 'color_picker':
      node = renderColorPicker(state, dispatchEvent, opts);
      break;
    case 'material_picker':
      node = renderMaterialPicker(state, dispatchEvent, opts);
      break;
    case 'insert_service':
      node = renderInsertService(state, dispatchEvent, opts);
      break;
    case 'rig_builder':
      node = renderRigBuilder(dispatchEvent, opts);
      break;
    case 'collision_groups':
      node = renderCollisionGroups(dispatchEvent, rerender);
      break;
    case 'align_tool':
      node = renderAlignTool(dispatchEvent, rerender, opts);
      break;
    case 'toolbox_category_menu':
      node = renderToolboxCategoryModal(state, dispatchEvent, opts);
      break;
    default:
      container.innerHTML = '';
      container.hidden = true;
      return;
  }

  const prevSearch = container.querySelector('.st-modal-search, .st-insert-search') as HTMLInputElement | null;
  const restoreFocus = prevSearch !== null && document.activeElement === prevSearch;
  const selStart = restoreFocus ? prevSearch.selectionStart : null;
  const selEnd = restoreFocus ? prevSearch.selectionEnd : null;

  container.innerHTML = '';
  container.append(node);
  container.hidden = false;

  if (
    restoreFocus ||
    (isNewModal && (modal === 'insert_object' || modal === 'insert_service' || modal === 'material_picker'))
  ) {
    const nextSearch = container.querySelector('.st-modal-search, .st-insert-search') as HTMLInputElement | null;
    if (nextSearch) {
      nextSearch.focus();
      if (restoreFocus && selStart !== null && selEnd !== null) {
        try {
          nextSearch.setSelectionRange(selStart, selEnd);
        } catch {
          // Some input types do not support setSelectionRange.
        }
      }
    }
  }
}

interface CtxMenuItemDef {
  label?: string;
  shortcut?: string;
  icon?: string;
  sep?: boolean;
  hasSubmenu?: boolean;
  disabled?: boolean;
  action?: () => void;
}

const SUBMENU_INSERT_ORDER = [
  'Part',
  'WedgePart',
  'Sphere',
  'Cylinder',
  'SpawnLocation',
  'Model',
  'Folder',
  'Script',
  'LocalScript',
  'ModuleScript',
  'PointLight',
  'SpotLight',
  'SurfaceLight',
  'Decal',
  'Texture',
  'Sound',
  'Seat',
  'Tool',
  'RemoteEvent',
  'RemoteFunction',
  'ScreenGui',
  'Frame',
  'TextLabel',
  'TextButton',
  'Sky',
  'Atmosphere',
];

let activeCtxOutsideCleanup: (() => void) | null = null;

export function renderContextMenu(
  container: HTMLElement,
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioContextMenuOpts,
): void {
  ensureEscapeListener(dispatchEvent);

  if (activeCtxOutsideCleanup) {
    activeCtxOutsideCleanup();
    activeCtxOutsideCleanup = null;
  }

  const cm = state.contextMenu;
  if (!cm || !cm.open) {
    container.innerHTML = '';
    container.hidden = true;
    return;
  }

  const targetId = cm.targetId || state.selectedId || 0;
  const isExplorer = cm.target === 'explorer';
  const targetNode = (state.explorer || []).find((n) => n.id === targetId);
  const hasTarget = targetId > 0;
  const hasInstanceTarget = targetId >= 100;
  const isScriptNode =
    isExplorer &&
    Boolean(targetNode) &&
    (targetNode!.className === 'Script' ||
      targetNode!.className === 'LocalScript' ||
      targetNode!.className === 'ModuleScript');

  const items: CtxMenuItemDef[] = isExplorer
    ? [
        ...(isScriptNode && targetNode
          ? [
              { label: 'Open', action: () => opts?.onOpenScript?.(targetNode) },
              { sep: true },
            ]
          : []),
        { label: 'Insert Object', shortcut: getShortcutForAction('Insert Object...', 'Ctrl+I'), icon: '/studio-icons/ribbon_part_block_16.png', hasSubmenu: true },
        { sep: true },
        { label: 'Copy', shortcut: getShortcutForAction('Copy', 'Ctrl+C'), icon: '/studio-icons/ribbon_copy_16.png', disabled: !hasInstanceTarget, action: () => (opts?.onCopy ? opts.onCopy() : dispatchEvent(9, 1, '')) },
        { label: 'Cut', shortcut: getShortcutForAction('Cut', 'Ctrl+X'), icon: '/studio-icons/ribbon_cut_16.png', disabled: !hasInstanceTarget, action: () => (opts?.onCut ? opts.onCut() : dispatchEvent(9, 2, '')) },
        { label: 'Paste', shortcut: getShortcutForAction('Paste', 'Ctrl+V'), icon: '/studio-icons/ribbon_paste_16.png', action: () => (opts?.onPaste ? opts.onPaste() : dispatchEvent(9, 30, '')) },
        { label: 'Paste Into', shortcut: getShortcutForAction('Paste Into', 'Ctrl+Shift+V'), icon: '/studio-icons/ribbon_paste_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 31, '') },
        { label: 'Paste Into at Original Location', icon: '/studio-icons/ribbon_paste_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 38, '') },
        { label: 'Duplicate', shortcut: getShortcutForAction('Duplicate', 'Ctrl+D'), icon: '/studio-icons/ribbon_duplicate_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 27, '') },
        { label: 'Delete', shortcut: getShortcutForAction('Delete Selected', 'Del'), disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 26, '') },
        { sep: true },
        {
          label: 'Rename',
          shortcut: getShortcutForAction('Rename', 'F2'),
          disabled: !hasInstanceTarget,
          action: () => {
            if (opts?.onRename) {
              opts.onRename(targetId);
              return;
            }
            const cur = (state.explorer || []).find((n) => n.id === targetId)?.name || 'Part';
            const next = window.prompt('Rename instance:', cur);
            if (next && next.trim()) dispatchEvent(16, targetId, next.trim());
          },
        },
        { label: 'Select Children', icon: '/studio-icons/ribbon_selectchildren_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 33, '') },
        { sep: true },
        { label: 'Group', shortcut: getShortcutForAction('Group', 'Ctrl+G'), icon: '/studio-icons/ribbon_group_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 5, '') },
        { label: 'Group as Folder', shortcut: getShortcutForAction('Group as Folder', 'Alt+Ctrl+G'), icon: '/studio-icons/ribbon_group_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 32, '') },
        { label: 'Ungroup', shortcut: getShortcutForAction('Ungroup', 'Ctrl+U'), icon: '/studio-icons/ribbon_ungroup_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 6, '') },
        { sep: true },
        { label: 'Toggle Lock', shortcut: getShortcutForAction('Toggle Lock', 'Alt+L'), icon: '/studio-icons/ribbon_lock_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 34, '') },
        { label: 'Unlock All', icon: '/studio-icons/ribbon_lock_16.png', action: () => dispatchEvent(9, 39, '') },
        { label: 'Toggle Anchor', shortcut: getShortcutForAction('Toggle Anchor', 'Alt+A'), icon: '/studio-icons/ribbon_anchor_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 35, '') },
      ]
    : [
        { label: 'Insert Part Here', icon: '/studio-icons/ribbon_part_block_16.png', action: () => dispatchEvent(24, 0, 'Part') },
        { label: 'Paste', shortcut: getShortcutForAction('Paste', 'Ctrl+V'), icon: '/studio-icons/ribbon_paste_16.png', action: () => (opts?.onPaste ? opts.onPaste() : dispatchEvent(9, 30, '')) },
        { label: 'Paste at Original Location', shortcut: getShortcutForAction('Paste at Original Location', 'Ctrl+Alt+V'), icon: '/studio-icons/ribbon_paste_16.png', action: () => dispatchEvent(9, 37, '') },
        { label: 'Paste Into', shortcut: getShortcutForAction('Paste Into', 'Ctrl+Shift+V'), icon: '/studio-icons/ribbon_paste_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 31, '') },
        { sep: true },
        { label: 'Focus Camera', shortcut: getShortcutForAction('Focus Camera', 'F'), icon: '/studio-icons/ctx_zoomto.png', action: () => opts?.onFocusCamera?.() },
        { label: 'Select All', shortcut: getShortcutForAction('Select All', 'Ctrl+A'), icon: '/studio-icons/ribbon_selectall_16.png', action: () => (opts?.onSelectAll ? opts.onSelectAll() : dispatchEvent(9, 36, '')) },
        { label: 'Invert Selection', action: () => dispatchEvent(9, 42, '') },
        { label: 'Deselect', shortcut: getShortcutForAction('Deselect', 'Ctrl+Shift+A'), disabled: !hasTarget, action: () => dispatchEvent(9, 43, '') },
        { label: 'Select Children', icon: '/studio-icons/ribbon_selectchildren_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 33, '') },
        { sep: true },
        { label: 'Toggle Lock', shortcut: getShortcutForAction('Toggle Lock', 'Alt+L'), icon: '/studio-icons/ribbon_lock_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 34, '') },
        { label: 'Unlock All', icon: '/studio-icons/ribbon_lock_16.png', action: () => dispatchEvent(9, 39, '') },
        { label: 'Toggle Anchor', shortcut: getShortcutForAction('Toggle Anchor', 'Alt+A'), icon: '/studio-icons/ribbon_anchor_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 35, '') },
        { sep: true },
        { label: 'Rotate 90°', shortcut: getShortcutForAction('Rotate 90°', 'Ctrl+R'), disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 56, '') },
        { label: 'Tilt 90°', shortcut: getShortcutForAction('Tilt 90°', 'Ctrl+T'), disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 58, '') },
        { sep: true },
        { label: 'Delete Selected', shortcut: getShortcutForAction('Delete Selected', 'Del'), icon: '/studio-icons/ctx_delete.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 26, '') },
      ];

  const doc = container.ownerDocument || document;
  const win = doc.defaultView || window;
  const menu = el('div', 'st-ctx-menu');
  menu.setAttribute('role', 'menu');
  menu.tabIndex = -1;
  attachDialogContextMenuGuard(menu);
  const maxX = Math.max(8, win.innerWidth - 220);
  const maxY = Math.max(8, win.innerHeight - 280);
  menu.style.left = `${Math.min(Math.max(4, cm.x || 0), maxX)}px`;
  menu.style.top = `${Math.min(Math.max(4, cm.y || 0), maxY)}px`;

  let activeSubmenu: HTMLElement | null = null;
  const closeSubmenu = () => {
    if (activeSubmenu) {
      activeSubmenu.remove();
      activeSubmenu = null;
    }
  };

  const openInsertSubmenu = (anchorBtn: HTMLElement, focusFilter = false) => {
    closeSubmenu();
    const sub = el('div', 'st-ctx-submenu');
    sub.setAttribute('role', 'menu');
    sub.setAttribute('aria-label', 'Insert Object');
    attachDialogContextMenuGuard(sub);

    const filterWrap = el('div', 'st-ctx-submenu-filter');
    const filterInput = el('input', 'st-ctx-submenu-input');
    filterInput.type = 'search';
    filterInput.placeholder = 'Filter objects...';
    filterInput.setAttribute('aria-label', 'Filter objects');
    filterWrap.append(filterInput);
    sub.append(filterWrap);

    const listEl = el('div', 'st-ctx-submenu-list');
    sub.append(listEl);

    const classByName = new Map(INSERT_CLASSES.map((c) => [c.name, c]));
    const defaultClasses = SUBMENU_INSERT_ORDER.map((name) => ({
      name,
      spriteIdx: classByName.get(name)?.spriteIdx ?? 0,
    }));
    let visibleClasses: Array<{ name: string; spriteIdx: number }> = defaultClasses;

    const renderList = (query: string) => {
      const q = query.trim().toLowerCase();
      listEl.innerHTML = '';
      visibleClasses = q
        ? INSERT_CLASSES.filter(
            (c) => c.name.toLowerCase().includes(q) || c.category.toLowerCase().includes(q),
          ).sort((a, b) => {
            const aPre = a.name.toLowerCase().startsWith(q) ? 0 : 1;
            const bPre = b.name.toLowerCase().startsWith(q) ? 0 : 1;
            if (aPre !== bPre) return aPre - bPre;
            return a.name.localeCompare(b.name);
          })
        : defaultClasses;
      for (const cls of visibleClasses) {
        const row = el('button', 'st-ctx-item');
        row.type = 'button';
        row.setAttribute('role', 'menuitem');
        const iconWrap = el('span', 'st-ctx-icon');
        iconWrap.append(createClassIcon(cls.name, cls.spriteIdx));
        row.append(iconWrap, el('span', 'st-ctx-label', cls.name));
        row.addEventListener('click', (ev) => {
          ev.stopPropagation();
          closeSubmenu();
          closeContextMenu(dispatchEvent);
          dispatchEvent(24, targetId, cls.name);
        });
        listEl.append(row);
      }
      if (!listEl.childElementCount) {
        const empty = el('div', 'st-ctx-empty', 'No matching objects');
        listEl.append(empty);
      }
    };

    renderList('');
    filterInput.addEventListener('input', () => renderList(filterInput.value));
    filterInput.addEventListener('keydown', (ev) => {
      ev.stopPropagation();
      if (ev.key === 'Enter' && visibleClasses.length > 0) {
        ev.preventDefault();
        const chosen = visibleClasses[0];
        closeSubmenu();
        closeContextMenu(dispatchEvent);
        dispatchEvent(24, targetId, chosen.name);
        return;
      }
      if (ev.key === 'Escape') {
        closeSubmenu();
        closeContextMenu(dispatchEvent);
      }
    });
    sub.addEventListener('mousedown', (ev) => ev.stopPropagation());

    const pad = 6;
    const maxSubH = Math.min(340, Math.max(120, window.innerHeight - pad * 2));
    sub.style.maxHeight = `${Math.round(maxSubH)}px`;
    container.append(sub);
    activeSubmenu = sub;

    const rect = anchorBtn.getBoundingClientRect();
    const measured = sub.getBoundingClientRect();
    const subW = measured.width > 0 ? measured.width : 220;
    const subH = Math.min(measured.height > 0 ? measured.height : maxSubH, maxSubH);
    let left = rect.right - 1;
    if (left + subW > window.innerWidth - pad) {
      left = rect.left - subW + 1;
    }
    left = Math.max(pad, Math.min(left, Math.max(pad, window.innerWidth - subW - pad)));
    let top = rect.top - 4;
    if (top + subH > window.innerHeight - pad) {
      top = window.innerHeight - subH - pad;
    }
    top = Math.max(pad, Math.min(top, Math.max(pad, window.innerHeight - subH - pad)));
    sub.style.left = `${Math.round(left)}px`;
    sub.style.top = `${Math.round(top)}px`;
    if (focusFilter) filterInput.focus();
  };

  const menuButtons: Array<{ btn: HTMLButtonElement; item: CtxMenuItemDef }> = [];
  let activeMenuIdx = -1;
  const focusMenuIdx = (nextIdx: number) => {
    const enabled = menuButtons
      .map((entry, idx) => ({ entry, idx }))
      .filter(({ entry }) => !entry.btn.disabled);
    if (enabled.length === 0) return;
    const clamped = ((nextIdx % enabled.length) + enabled.length) % enabled.length;
    activeMenuIdx = clamped;
    enabled[clamped].entry.btn.focus();
  };

  for (const item of items) {
    if (item.sep) {
      menu.append(el('div', 'st-ctx-sep'));
      continue;
    }
    const btn = el('button', 'st-ctx-item');
    btn.type = 'button';
    btn.setAttribute('role', 'menuitem');
    if (item.disabled) {
      btn.disabled = true;
      btn.style.cursor = 'default';
    }
    if (item.hasSubmenu) {
      btn.setAttribute('aria-haspopup', 'menu');
      btn.classList.add('has-submenu');
    }
    const iconWrap = el('span', 'st-ctx-icon');
    if (item.icon) {
      const ico = document.createElement('img');
      ico.src = item.icon;
      ico.alt = '';
      ico.width = 16;
      ico.height = 16;
      iconWrap.append(ico);
    }
    btn.append(iconWrap);
    btn.append(el('span', 'st-ctx-label', item.label || ''));
    if (item.shortcut) btn.append(el('span', 'st-ctx-shortcut', item.shortcut));
    if (item.hasSubmenu) {
      btn.append(el('span', 'st-ctx-arrow', '>'));
      btn.addEventListener('mouseenter', () => openInsertSubmenu(btn, false));
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        openInsertSubmenu(btn, true);
      });
    } else if (!item.disabled) {
      btn.addEventListener('mouseenter', () => closeSubmenu());
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        closeSubmenu();
        closeContextMenu(dispatchEvent);
        item.action?.();
      });
    }
    menuButtons.push({ btn, item });
    menu.append(btn);
  }

  menu.addEventListener('keydown', (ev: KeyboardEvent) => {
    const enabled = menuButtons.filter((entry) => !entry.btn.disabled);
    if (enabled.length === 0) return;
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      focusMenuIdx(activeMenuIdx < 0 ? 0 : activeMenuIdx + 1);
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      focusMenuIdx(activeMenuIdx < 0 ? enabled.length - 1 : activeMenuIdx - 1);
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      ev.stopPropagation();
      focusMenuIdx(0);
    } else if (ev.key === 'End') {
      ev.preventDefault();
      ev.stopPropagation();
      focusMenuIdx(enabled.length - 1);
    } else if (ev.key === 'ArrowRight') {
      const cur = activeMenuIdx >= 0 ? enabled[activeMenuIdx] : null;
      if (cur?.item.hasSubmenu) {
        ev.preventDefault();
        ev.stopPropagation();
        openInsertSubmenu(cur.btn, true);
      }
    } else if (ev.key === 'ArrowLeft') {
      if (activeSubmenu) {
        ev.preventDefault();
        ev.stopPropagation();
        closeSubmenu();
      }
    }
  });

  const dismissCtx = () => {
    closeSubmenu();
    closeContextMenu(dispatchEvent);
    if (activeCtxOutsideCleanup) {
      activeCtxOutsideCleanup();
      activeCtxOutsideCleanup = null;
    }
  };
  const onOutside = (ev: MouseEvent) => {
    const t = ev.target as Node;
    if (!menu.contains(t) && (!activeSubmenu || !activeSubmenu.contains(t))) {
      dismissCtx();
    }
  };
  const onOutsideWheel = (ev: Event) => {
    const t = ev.target as Node;
    if (!menu.contains(t) && (!activeSubmenu || !activeSubmenu.contains(t))) {
      dismissCtx();
    }
  };
  const cleanupOutside = () => {
    doc.removeEventListener('mousedown', onOutside, true);
    doc.removeEventListener('wheel', onOutsideWheel, true);
    win.removeEventListener('resize', dismissCtx);
    win.removeEventListener('blur', dismissCtx);
  };
  activeCtxOutsideCleanup = cleanupOutside;
  doc.addEventListener('mousedown', onOutside, true);
  doc.addEventListener('wheel', onOutsideWheel, true);
  win.addEventListener('resize', dismissCtx);
  win.addEventListener('blur', dismissCtx);

  container.innerHTML = '';
  container.append(menu);
  container.hidden = false;

  const menuRect = menu.getBoundingClientRect();
  const clampedX = Math.max(4, Math.min(cm.x || 0, Math.max(4, win.innerWidth - menuRect.width - 4)));
  const clampedY = Math.max(4, Math.min(cm.y || 0, Math.max(4, win.innerHeight - menuRect.height - 4)));
  menu.style.left = `${Math.round(clampedX)}px`;
  menu.style.top = `${Math.round(clampedY)}px`;
  menu.focus({ preventScroll: true });
}
